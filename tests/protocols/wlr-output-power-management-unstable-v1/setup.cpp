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
    const auto outputs = root->outputs();
    state.output_count = outputs.size();
    if (!outputs.isEmpty()) {
        auto *output = outputs.constFirst();
        state.enabled = output->output()->isEnabled();
        state.logically_enabled = output->isEnabled();
        state.in_layout = root->outputLayout()->outputs().contains(output->output());
        state.primary = root->primaryOutput() == output;
    }
    *static_cast<output_power_server_state *>(data) = state;
}
