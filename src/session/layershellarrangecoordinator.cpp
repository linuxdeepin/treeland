// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "layershellarrangecoordinator.h"

#include "common/treelandlogging.h"
#include "core/waylandserver.h"
#include "desktop/desktopenvironment.h"
#include "output/output.h"
#include "session/sessionoutputmanager.h"

LayerShellArrangeCoordinator::ArrangeBlocker::ArrangeBlocker(
    LayerShellArrangeCoordinator *coordinator)
    : m_coordinator(coordinator)
{
    if (m_coordinator)
        m_coordinator->beginBlock();
}

LayerShellArrangeCoordinator::ArrangeBlocker::~ArrangeBlocker()
{
    if (m_coordinator)
        m_coordinator->endBlock();
}

LayerShellArrangeCoordinator::LayerShellArrangeCoordinator(WaylandServer *server)
    : QObject(server)
    , m_server(server)
{
    m_transaction.setFlushCallback([this](const QList<QPointer<QObject>> &dirtySessionOutputs,
                                          const QList<QPointer<QObject>> &dirtyOutputs) {
        onFlush(dirtySessionOutputs, dirtyOutputs);
    });
    // An overflowed flush keeps its dirty entries; re-drive it from the event
    // loop instead of dropping the arrange and leaving the exclusive zone stale.
    m_transaction.setOverflowCallback([this] {
        if (m_flushQueued)
            return;
        m_flushQueued = true;
        QMetaObject::invokeMethod(this,
                                  &LayerShellArrangeCoordinator::flushDeferred,
                                  Qt::QueuedConnection);
    });
}

void LayerShellArrangeCoordinator::shutdown()
{
    m_flushQueued = false;
    m_transaction.setOverflowCallback({});
    m_transaction.shutdown();
}

void LayerShellArrangeCoordinator::flushDeferred()
{
    m_flushQueued = false;
    if (m_transaction.isShutdown())
        return;
    m_transaction.flush();
    warnIfExceededMaxPasses();
}

void LayerShellArrangeCoordinator::scheduleArrange(SessionOutput *sessionOutput)
{
    if (!sessionOutput || m_transaction.isShutdown())
        return;

    m_transaction.begin();
    m_transaction.markSessionOutput(sessionOutput);
    if (auto *out = sessionOutput->output())
        m_transaction.markOutput(out);
    m_transaction.end();
    warnIfExceededMaxPasses();
}

void LayerShellArrangeCoordinator::scheduleArrangeOutput(Output *output)
{
    if (!output || !m_server || m_transaction.isShutdown())
        return;

    m_transaction.begin();
    for (auto *desktop : m_server->desktopEnvironments()) {
        if (desktop && desktop->outputs())
            m_transaction.markSessionOutput(desktop->outputs()->outputState(output));
    }
    m_transaction.markOutput(output);
    m_transaction.end();
    warnIfExceededMaxPasses();
}

void LayerShellArrangeCoordinator::discardOutput(Output *output)
{
    if (!output)
        return;

    m_transaction.removeOutput(output);
    if (!m_server)
        return;

    for (auto *desktop : m_server->desktopEnvironments()) {
        if (!desktop || !desktop->outputs())
            continue;
        if (auto *so = desktop->outputs()->findOutputState(output))
            m_transaction.removeSessionOutput(so);
    }
}

uint64_t LayerShellArrangeCoordinator::flushCount() const
{
    return m_transaction.flushCount();
}

void LayerShellArrangeCoordinator::beginBlock()
{
    m_transaction.begin();
}

void LayerShellArrangeCoordinator::endBlock()
{
    m_transaction.end();
    warnIfExceededMaxPasses();
}

void LayerShellArrangeCoordinator::onFlush(const QList<QPointer<QObject>> &dirtySessionOutputs,
                                           const QList<QPointer<QObject>> &dirtyOutputs)
{
    // Phase 1: per-session deterministic layer arrangement.
    for (const auto &soPtr : dirtySessionOutputs) {
        auto *so = qobject_cast<SessionOutput *>(soPtr.data());
        if (so && so->output() && so->output()->output())
            so->arrangeLayerSurfacesNow();
    }

    // Phase 2: publish active session's exclusive zone and run placement once
    // per physical output against its final work area.
    for (const auto &outPtr : dirtyOutputs) {
        auto *out = qobject_cast<Output *>(outPtr.data());
        if (out && out->output())
            out->finishArrangeLayerSurfaces();
    }
}

void LayerShellArrangeCoordinator::warnIfExceededMaxPasses() const
{
    if (m_transaction.retryBudgetExhausted()) {
        qCCritical(lcTlOutput) << "LayerShellArrangeCoordinator hit consecutive overflow limit ("
                               << LayerArrangeTransaction::kMaxConsecutiveOverflows
                               << "); stopping automatic retries until next arrange trigger";
    } else if (m_transaction.exceededMaxPasses()) {
        qCWarning(lcTlOutput) << "LayerShellArrangeCoordinator exceeded max flush passes ("
                              << LayerArrangeTransaction::kMaxFlushPasses
                              << "); stopping re-entrant arrange";
    }
}
