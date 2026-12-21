// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "sessionseatmanager.h"
#include "session.h"
#include "sessioninputchannel.h"
#include "desktop/desktopenvironment.h"
#include "input/compositorinputfilter.h"
#include "core/waylandserver.h"
#include "core/shellhandler.h"
#include "core/imcandidatepanelmanager.h"
#include "seat/seatmanager.h"

#include <wcursor.h>
#include <winputdevice.h>
#include <wlr_all.h>
#include <woutput.h>
#include <wscoplistener.h>
#include <wseat.h>
#include <wpointergesturesv1.h>
#include <winputmethodhelper.h>
#include <winputmethodv2_p.h>
#include <wtextinputv1_p.h>
#include <wtextinputv2_p.h>
#include <wtextinputv3_p.h>
#include <wtransientseatv1.h>
#include <wvirtualkeyboardv1_p.h>
#include <wvirtualpointerv1.h>

#include <algorithm>

WAYLIB_SERVER_USE_NAMESPACE

SessionSeatManager::SessionSeatManager(Session *session)
    : SessionComponent(session)
{
    m_pointerGestures = new WPointerGesturesV1;
    session->attachInterface(m_pointerGestures);
    createInputMethodProtocols();
    auto *hardware = WaylandServer::instance()->seatManager();
    const auto names = hardware->configuredSeatNames();
    for (const auto &name : names) {
        // Hardware topology survives logout; never derive identity from the
        // lifetime of the previously active user's logical seats.
        auto *bootstrap = hardware->getSeat(name);
        auto *logical = bootstrap && !bootstrap->ownsSocket() ? bootstrap : new WSeat(name);
        addSeat(logical, name == hardware->configuredFallbackName());
    }

    auto *virtualPointer = new WVirtualPointerManagerV1;
    virtualPointer->setFilter(std::bind_front(&Session::ownsClient, session));
    connect(virtualPointer, &WVirtualPointerManagerV1::newVirtualPointer,
            this, &SessionSeatManager::handleNewVirtualPointer, Qt::DirectConnection);
    session->attachInterface(virtualPointer);

    auto *transient = new WTransientSeatManagerV1;
    transient->setFilter(std::bind_front(&Session::ownsClient, session));
    connect(transient, &WTransientSeatManagerV1::createSeat,
            this, &SessionSeatManager::createTransientSeat, Qt::DirectConnection);
    session->attachInterface(transient);
}

SessionSeatManager::~SessionSeatManager()
{
    if (m_candidatePanels)
        delete m_candidatePanels;

    qDeleteAll(m_helpers);
    if (auto *server = WaylandServer::instance())
        server->seatManager()->releaseSessionSeats(this);
}

QList<WSeat *> SessionSeatManager::seats() const
{
    QList<WSeat *> result;
    for (const auto &seat : m_seats) {
        if (seat)
            result.append(seat);
    }

    return result;
}

WInputMethodHelper *SessionSeatManager::inputMethodHelper(WSeat *seat) const
{
    return m_helpers.value(seat);
}

void SessionSeatManager::addSeat(WSeat *seat, bool fallback)
{
    if (m_seats.contains(seat))
        return;

    seat->setPointerGestures(m_pointerGestures);
    seat->setEventFilter(nullptr);
    seat->setEventFilter(session()->desktop()->inputChannel()->filter());
    session()->attachInterface(seat);
    if (!seat->handle())
        return;

    m_seats.append(seat);
    if (fallback || !m_fallback)
        m_fallback = seat;

    auto *helper = new WInputMethodHelper(
        WaylandServer::instance()->server(), seat, m_inputMethodProtocols);
    helper->setParent(this);
    WaylandServer::instance()->shellHandler()->registerInputMethodHelper(helper);
    m_helpers.insert(seat, helper);
    if (!m_candidatePanels) {
        m_candidatePanels = new IMCandidatePanelManager(
            WaylandServer::instance()->shellHandler(), helper, this);
    } else if (fallback) {
        m_candidatePanels->setInputMethodHelper(helper);
    }
}

void SessionSeatManager::removeSeat(WSeat *seat)
{
    delete m_helpers.take(seat);
    m_seats.removeAll(seat);
    if (m_fallback == seat) {
        m_fallback = nullptr;
        for (const auto &candidate : std::as_const(m_seats)) {
            if (candidate && !candidate->isTransient()) {
                m_fallback = candidate;
                break;
            }
        }
        if (m_candidatePanels)
            m_candidatePanels->setInputMethodHelper(m_helpers.value(m_fallback.data()));
    }

    session()->detachInterface(seat);
}

void SessionSeatManager::createInputMethodProtocols()
{
    m_inputMethodProtocols = {
        new WInputMethodManagerV2,
        new WTextInputManagerV1,
        new WTextInputManagerV2,
        new WTextInputManagerV3,
        new WVirtualKeyboardManagerV1,
    };

    session()->attachInterface(m_inputMethodProtocols.inputMethod);
    session()->attachInterface(m_inputMethodProtocols.textInputV1);
    session()->attachInterface(m_inputMethodProtocols.textInputV2);
    session()->attachInterface(m_inputMethodProtocols.textInputV3);
    session()->attachInterface(m_inputMethodProtocols.virtualKeyboard);
}

void SessionSeatManager::createTransientSeat(wlr_transient_seat_v1 *request)
{
    if (session()->isShuttingDown() || !m_fallback) {
        wlr_transient_seat_v1_deny(request);
        return;
    }

    static quint64 nextId = 0;
    QString name;
    do {
        name = QStringLiteral("transient-%1").arg(nextId++, 0, 16);
    } while (std::ranges::any_of(m_seats, [&name](const auto &seat) {
        return seat && seat->name() == name;
    }));

    auto *seat = new WSeat(name);
    seat->setFilter(std::bind_front(&Session::ownsClient, session()));
    addSeat(seat, false);
    if (!seat->handle()) {
        session()->detachInterface(seat);
        wlr_transient_seat_v1_deny(request);
        return;
    }

    seat->listeners()->add(&seat->handle()->events.destroy, this, [this, seat](void *) {
        WaylandServer::instance()->seatManager()->unregisterTransientSeat(seat);
        removeSeat(seat);
    });
    seat->makeTransient(request);
    WaylandServer::instance()->seatManager()->registerTransientSeat(this, seat);
}

void SessionSeatManager::handleNewVirtualPointer(wlr_virtual_pointer_v1_new_pointer_event *event)
{
    auto *seat = event->suggested_seat ? WSeat::fromHandle(event->suggested_seat) : fallbackSeat();
    if (!seat || !m_seats.contains(seat))
        return;

    auto *handle = &event->new_pointer->pointer.base;
    auto *device = new WInputDevice(handle, true);
    device->listeners()->add(&handle->events.destroy, device, [device](void *) {
        delete device;
    });
    seat->attachInputDevice(device);

    auto *output = event->suggested_output ? WOutput::fromHandle(event->suggested_output) : nullptr;
    if (!output)
        return;

    const auto updateMapping = [device, output = QPointer<WOutput>(output)] {
        auto *seat = device->seat();
        if (auto *cursor = seat ? seat->cursor() : nullptr)
            wlr_cursor_map_input_to_output(cursor->handle(), device->handle(),
                                           output ? output->handle() : nullptr);
    };
    updateMapping();
    connect(seat, &WSeat::cursorChanged, device, updateMapping);
    connect(output, &QObject::destroyed, device, updateMapping);
}

WSeat *SessionSeatManager::fallbackSeat() const
{
    return m_fallback;
}
