// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "sessioncomponent.h"

#include <wglobal.h>
#include <winputmethodhelper.h>

#include <QList>
#include <QMap>
#include <QPointer>

class IMCandidatePanelManager;
struct wlr_transient_seat_v1;
struct wlr_virtual_pointer_v1_new_pointer_event;
WAYLIB_SERVER_BEGIN_NAMESPACE
class WSeat;
class WPointerGesturesV1;
WAYLIB_SERVER_END_NAMESPACE

class SessionSeatManager : public SessionComponent
{
    Q_OBJECT
public:
    explicit SessionSeatManager(Session *session);
    ~SessionSeatManager() override;

    QList<WAYLIB_SERVER_NAMESPACE::WSeat *> seats() const;
    WAYLIB_SERVER_NAMESPACE::WSeat *fallbackSeat() const;
    WAYLIB_SERVER_NAMESPACE::WInputMethodHelper *inputMethodHelper(
        WAYLIB_SERVER_NAMESPACE::WSeat *seat) const;
    IMCandidatePanelManager *candidatePanels() const { return m_candidatePanels; };
    void addSeat(WAYLIB_SERVER_NAMESPACE::WSeat *seat, bool fallback);
    void removeSeat(WAYLIB_SERVER_NAMESPACE::WSeat *seat);

private:
    void createInputMethodProtocols();
    void createTransientSeat(wlr_transient_seat_v1 *request);
    void handleNewVirtualPointer(wlr_virtual_pointer_v1_new_pointer_event *event);

private:
    WAYLIB_SERVER_NAMESPACE::WPointerGesturesV1 *m_pointerGestures = nullptr;
    WAYLIB_SERVER_NAMESPACE::WInputMethodHelper::Protocols m_inputMethodProtocols;
    QList<QPointer<WAYLIB_SERVER_NAMESPACE::WSeat>> m_seats;
    QPointer<WAYLIB_SERVER_NAMESPACE::WSeat> m_fallback;
    QMap<WAYLIB_SERVER_NAMESPACE::WSeat *, WAYLIB_SERVER_NAMESPACE::WInputMethodHelper *> m_helpers;
    IMCandidatePanelManager *m_candidatePanels = nullptr;
};
