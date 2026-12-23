// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "core/rootsurfacecontainer.h"
#include "output/output.h"
#include "core/waylandserver.h"
#include "wlr-output-power-management-unstable-v1.h"

#include <woutput.h>
#include <woutputlayout.h>

void protocol_test_setup(WaylandServer *)
{
}

extern "C" void output_power_read_server_state(void *data)
{
    output_power_server_state state {};
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    auto *layout = root->outputLayout();
    const auto outputs = root->outputs();
    state.output_count = outputs.size();
    if (!outputs.isEmpty()) {
        Output *output = outputs.constFirst();
        state.enabled = output->isEnabled();
        // DPMS is a power operation, not a topology one: the head keeps its place
        // in the desktop, so the request must leave both of these alone.
        state.active = output->isActive();
        state.in_layout = layout && layout->outputs().contains(output->output());
    }
    *static_cast<output_power_server_state *>(data) = state;
}
