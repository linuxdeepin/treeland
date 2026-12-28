// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "session/layershellarrange.h"

#include <QObject>
#include <QPointer>

class Output;
class SessionOutput;
class WaylandServer;

// Cross-session coordinator that coalesces layer-shell arrangement requests
// into a synchronous two-phase flush:
//   Phase 1: arrange every dirty live SessionOutput once.
//   Phase 2: sync active exclusiveZone and run arrangeNonLayerSurfaces once per
//            dirty live physical Output.
class LayerShellArrangeCoordinator : public QObject
{
    Q_OBJECT

public:
    class ArrangeBlocker
    {
    public:
        explicit ArrangeBlocker(LayerShellArrangeCoordinator *coordinator);
        ~ArrangeBlocker();
        ArrangeBlocker(const ArrangeBlocker &) = delete;
        ArrangeBlocker &operator=(const ArrangeBlocker &) = delete;

    private:
        QPointer<LayerShellArrangeCoordinator> m_coordinator;
    };

    explicit LayerShellArrangeCoordinator(WaylandServer *server);

    void shutdown();
    void scheduleArrange(SessionOutput *sessionOutput);
    void scheduleArrangeOutput(Output *output);
    void discardOutput(Output *output);
    uint64_t flushCount() const;

private:
    void beginBlock();
    void endBlock();
    void flushDeferred();
    void onFlush(const QList<QPointer<QObject>> &dirtySessionOutputs,
                 const QList<QPointer<QObject>> &dirtyOutputs);
    void warnIfExceededMaxPasses() const;

    QPointer<WaylandServer> m_server;
    LayerArrangeTransaction m_transaction;
    bool m_flushQueued = false;
};
