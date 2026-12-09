// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "modules/output-manager/outputmanagement.h"
#include "server-bridge.h"
#include "core/waylandserver.h"
#include "core/rootsurfacecontainer.h"
#include "output/output.h"
#include "output/outputmanager.h"

#include <QPointer>
#include <woutput.h>
#include <wserver.h>
#include <wlr_all.h>

WAYLIB_SERVER_USE_NAMESPACE

static QPointer<WOutput> testOutput;

void protocol_test_setup(WaylandServer *server)
{
    // v2 addresses outputs by uuid; the client needs real wl_outputs to ask
    // treeland-output-uuid-v1 for each uuid, and copy-mode regression tests
    // require at least two outputs (one source, one mirror).
    testOutput = add_headless_output(server->backend(), false);
    Q_ASSERT(find_server_interface<OutputManagerV2>(server));
}

extern "C" bool protocol_test_ready(WaylandServer *server)
{
    auto *root = server->rootSurfaceContainer();
    auto *om = server->outputHardware();
    if (!root || !om || !testOutput || !server->getOutput(testOutput.data()))
        return false;

    const auto outputs = root->outputs();
    if (outputs.size() < 2 || !root->primaryOutput())
        return false;

    for (Output *output : outputs) {
        if (!output || !output->output() || output->uuid().isEmpty()
            || !output->output()->isEnabled())
            return false;
    }
    return true;
}

// Disables the primary output so a client holding its wl_output can exercise
// the non-fatal primary_output_failed and commit invalid_output paths.
extern "C" void protocol_test_disable_output()
{
    auto *server = WaylandServer::instance();
    auto *root = server->rootSurfaceContainer();
    const auto outputs = root->outputs();
    if (outputs.isEmpty())
        return;

    Output *target = root->primaryOutput() ? root->primaryOutput() : outputs.first();
    if (!target || !target->output())
        return;

    struct wlr_output_state state;
    wlr_output_state_init(&state);
    wlr_output_state_set_enabled(&state, false);
    wlr_output_commit_state(target->output()->handle(), &state);
    wlr_output_state_finish(&state);
}

extern "C" void protocol_test_enter_copy_mode(void *data)
{
    auto *ok = static_cast<int *>(data);
    *ok = 0;

    auto *server = WaylandServer::instance();
    auto *om = server->outputHardware();
    auto *root = server->rootSurfaceContainer();
    if (!om || !root)
        return;

    om->applyMode(OutputManager::Mode::Copy);
    if (om->mode() != OutputManager::Mode::Copy)
        return;

    for (Output *output : root->outputs()) {
        if (output && !output->isSource()) {
            *ok = 1;
            return;
        }
    }
}

extern "C" void protocol_test_leave_copy_mode(void *data)
{
    auto *ok = static_cast<int *>(data);
    *ok = 0;

    auto *server = WaylandServer::instance();
    auto *om = server->outputHardware();
    auto *root = server->rootSurfaceContainer();
    if (!om || !root)
        return;

    om->applyMode(OutputManager::Mode::Extension);
    if (om->mode() != OutputManager::Mode::Extension)
        return;

    const auto outputs = root->outputs();
    if (outputs.size() < 2)
        return;

    for (Output *output : outputs) {
        if (!output || !output->isSource() || !output->output() || !output->output()->isEnabled())
            return;
    }
    *ok = 1;
}
