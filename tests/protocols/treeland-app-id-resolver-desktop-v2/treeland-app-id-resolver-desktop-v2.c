// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "client-connection.h"
#include "server-bridge-api.h"
#include "xdg-toplevel-client.h"
#include "treeland-app-id-resolver-desktop-v2.h"
#include "treeland-app-id-resolver-unstable-v2-client-protocol.h"
#include "treeland-prelaunch-splash-unstable-v2-client-protocol.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

extern void app_id_resolver_desktop_wait_for_splash(void *data);
extern void app_id_resolver_desktop_read_state(void *data);
extern void app_id_resolver_desktop_probe_mapped_handoff(void *data);
extern void app_id_resolver_desktop_wait_for_mapped_splash(void *data);
extern void app_id_resolver_desktop_check_transition_focus(void *data);
extern void app_id_resolver_desktop_check_splash_minimize(void *data);
extern void app_id_resolver_desktop_count_test_wrappers(void *data);

static const char *const test_app_id = "org.deepin.treeland.protocol.app-id-resolver";

struct resolver_client_state {
    int identify_received;
    uint32_t request_id;
    int pidfd;
};

static void identify_request(void *data,
                             struct treeland_app_id_resolver_v2 *resolver,
                             uint32_t request_id,
                             int32_t pidfd)
{
    (void)resolver;
    struct resolver_client_state *state = data;
    state->identify_received = 1;
    state->request_id = request_id;
    state->pidfd = pidfd;
}

static const struct treeland_app_id_resolver_v2_listener resolver_listener = {
    .identify_request = identify_request,
};

static int state_matches(const struct app_id_resolver_desktop_state *state)
{
    return state->output_ready && state->splash_created && state->wrapper_in_workspace
        && state->wrapper_converted_to_xdg && state->wrapper_app_id_matches
        && state->workspace_surface_count == 1 && state->splash_focus_capable
        && state->focus_disabled_count == 2 && state->focus_enabled_count == 2
        && state->native_focus_matches;
}

int protocol_test_run(const char *socket_name)
{
    struct client_connection connection;
    struct xdg_toplevel_client toplevel = { 0 };
    struct resolver_client_state resolver_state = { .pidfd = -1 };
    struct app_id_resolver_desktop_state state = { 0 };
    struct treeland_app_id_resolver_manager_v2 *resolver_manager = NULL;
    struct treeland_app_id_resolver_v2 *resolver = NULL;
    struct treeland_prelaunch_splash_manager_v2 *splash_manager = NULL;
    struct treeland_prelaunch_splash_v2 *splash = NULL;
    struct treeland_prelaunch_splash_v2 *mapped_probe = NULL;
    int splash_created = 0;
    int mapped_probe_created = 0;
    int remaining_wrappers = -1;
    int result = 1;

    if (!client_connect(&connection, socket_name))
        goto done;
    resolver_manager = client_bind(&connection,
                                          "treeland_app_id_resolver_manager_v2",
                                          &treeland_app_id_resolver_manager_v2_interface,
                                          1);
    splash_manager = client_bind(&connection,
                                        "treeland_prelaunch_splash_manager_v2",
                                        &treeland_prelaunch_splash_manager_v2_interface,
                                        2);
    if (!resolver_manager || !splash_manager)
        goto done;

    resolver = treeland_app_id_resolver_manager_v2_get_resolver(resolver_manager);
    if (!resolver
        || treeland_app_id_resolver_v2_add_listener(resolver, &resolver_listener, &resolver_state))
        goto done;

    splash = treeland_prelaunch_splash_manager_v2_create_splash(
        splash_manager, test_app_id, "resolver-instance", "org.deepin.Sandbox", NULL);
    if (!splash || wl_display_roundtrip(connection.display) < 0
        || !invoke_on_server_thread(app_id_resolver_desktop_wait_for_splash, &splash_created)
        || !splash_created)
        goto done;
    if (!invoke_on_server_thread(app_id_resolver_desktop_check_splash_minimize, &state)
        || !state.splash_minimize_roundtrip
        || state.focus_disabled_count != 1 || state.focus_enabled_count != 1)
        goto done;
    printf("[PASS] minimizing a splash revokes focus and activation until restored\n");

    if (!xdg_toplevel_client_create_pending(&connection, &toplevel)
        || wl_display_roundtrip(connection.display) < 0
        || !resolver_state.identify_received || resolver_state.request_id == 0
        || resolver_state.pidfd < 0)
        goto done;

    treeland_app_id_resolver_v2_respond(resolver,
                                        resolver_state.request_id,
                                        test_app_id,
                                        "org.deepin.Sandbox");
    if (!xdg_toplevel_client_complete_map(&connection, &toplevel)
        || !invoke_on_server_thread(app_id_resolver_desktop_read_state, &state)
        || !state_matches(&state))
        goto done;
    printf("[PASS] unmapped handoff notifies focus loss and regain and sets native focus\n");
    if (!invoke_on_server_thread(app_id_resolver_desktop_check_transition_focus, &state)
        || !state.transition_qt_focus || !state.native_focus_matches)
        goto done;
    printf("[PASS] real surface item owns Qt focus after the splash transition\n");
    mapped_probe = treeland_prelaunch_splash_manager_v2_create_splash(
        splash_manager, "org.deepin.treeland.protocol.mapped-focus-probe",
        "mapped-focus-instance", "org.deepin.Sandbox", NULL);
    if (!mapped_probe || wl_display_roundtrip(connection.display) < 0
        || !invoke_on_server_thread(app_id_resolver_desktop_wait_for_mapped_splash, &mapped_probe_created)
        || !mapped_probe_created
        || !invoke_on_server_thread(app_id_resolver_desktop_probe_mapped_handoff, &state)
        || !state.mapped_handoff_notified || !state.mapped_handoff_qt_focus
        || !state.mapped_probe_removed)
        goto done;
    printf("[PASS] mapped white-box probe notifies, gains Qt focus and leaves no wrapper\n");

    xdg_toplevel_client_destroy(&toplevel);
    treeland_prelaunch_splash_v2_destroy(mapped_probe);
    mapped_probe = NULL;
    treeland_prelaunch_splash_v2_destroy(splash);
    splash = NULL;
    if (wl_display_roundtrip(connection.display) < 0
        || !invoke_on_server_thread(app_id_resolver_desktop_count_test_wrappers, &remaining_wrappers)
        || remaining_wrappers != 0)
        goto done;
    printf("[PASS] client resource destruction leaves no test wrappers in workspace\n");

    result = 0;
done:
    if (result != 0) {
        fprintf(stderr, "extra focus checks: minimize=%d transition=%d mapped-created=%d "
                        "mapped-Qt=%d probe-removed=%d remaining-wrappers=%d\n",
                state.splash_minimize_roundtrip, state.transition_qt_focus, mapped_probe_created,
                state.mapped_handoff_qt_focus, state.mapped_probe_removed, remaining_wrappers);
        fprintf(stderr, "focus state: splash=%d lost=%d gained=%d native=%d mapped-handoff=%d\n",
                state.splash_focus_capable, state.focus_disabled_count, state.focus_enabled_count,
                state.native_focus_matches, state.mapped_handoff_notified);
        fprintf(stderr,
                "app-id resolver desktop failed: identify=(received=%d id=%u pidfd=%d) "
                "wrapper=(splash=%d workspace=%d xdg=%d app-id=%d count=%d output=%d)\n",
                resolver_state.identify_received,
                resolver_state.request_id,
                resolver_state.pidfd,
                state.splash_created,
                state.wrapper_in_workspace,
                state.wrapper_converted_to_xdg,
                state.wrapper_app_id_matches,
                state.workspace_surface_count,
                state.output_ready);
    }
    if (resolver_state.pidfd >= 0)
        close(resolver_state.pidfd);
    xdg_toplevel_client_destroy(&toplevel);
    if (mapped_probe)
        treeland_prelaunch_splash_v2_destroy(mapped_probe);
    if (splash)
        treeland_prelaunch_splash_v2_destroy(splash);
    if (resolver)
        treeland_app_id_resolver_v2_destroy(resolver);
    if (splash_manager)
        treeland_prelaunch_splash_manager_v2_destroy(splash_manager);
    if (resolver_manager)
        treeland_app_id_resolver_manager_v2_destroy(resolver_manager);
    client_disconnect(&connection);
    return result;
}
