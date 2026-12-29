// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "output-capture-cursor.h"
#include "server-bridge.h"
#include "core/rootsurfacecontainer.h"
#include "core/waylandserver.h"
#include "output/output.h"

#include <wbackend.h>
#include <wcursor.h>
#include <woutput.h>

#include <wlr_all.h>

#include <QCursor>
#include <QPixmap>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
WOutput *g_output = nullptr;
bool g_software = false;
}

void protocol_test_setup(WaylandServer *server)
{
    g_output = add_headless_output(server->backend(), false);
    attach_test_pointer_device(server);
}

void capture_cursor_place(void *data)
{
    auto *state = static_cast<capture_cursor_state *>(data);
    if (!g_output)
        return;

    // The headless backend accepts any cursor plane. The lock makes the
    // compositor paint the cursor, as on an output without such a plane.
    if (bool(state->software) != g_software) {
        g_software = state->software;
        wlr_output_lock_software_cursors(g_output->handle(), g_software);
    }

    QPixmap image(32, 32);
    image.fill(Qt::magenta);
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    root->cursor()->setCursor(QCursor(image, 0, 0));
    for (auto *output : root->outputs()) {
        if (output->output() != g_output || output->geometry().isEmpty())
            continue;
        root->cursor()->setPosition(output->geometry().topLeft() + QPointF(state->x, state->y));
        state->valid = 1;
    }
}

void capture_cursor_count_locks(void *data)
{
    auto *state = static_cast<capture_cursor_state *>(data);
    if (!g_output)
        return;
    state->locks = g_output->handle()->software_cursor_locks;
    state->valid = 1;
}
