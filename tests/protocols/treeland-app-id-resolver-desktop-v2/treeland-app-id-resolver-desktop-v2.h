// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

struct app_id_resolver_desktop_state {
    int output_ready;
    int splash_created;
    int wrapper_in_workspace;
    int wrapper_converted_to_xdg;
    int wrapper_app_id_matches;
    int workspace_surface_count;
    int splash_focus_capable;
    int focus_disabled_count;
    int focus_enabled_count;
    int native_focus_matches;
    int mapped_handoff_notified;
    int mapped_handoff_qt_focus;
    int mapped_probe_removed;
    int transition_qt_focus;
    int splash_minimize_roundtrip;
};

int protocol_test_run(const char *socket_name);

#ifdef __cplusplus
}
#endif
