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

static const char *const test_app_id = "org.deepin.treeland.protocol.app-id-resolver";

#define MAX_PENDING_IDENTIFY 8

struct resolver_client_state {
    int identify_received;
    int pending_count;
    uint32_t pending_request_id[MAX_PENDING_IDENTIFY];
    int32_t pending_pidfd[MAX_PENDING_IDENTIFY];
};

static void identify_request(void *data,
                             struct treeland_app_id_resolver_v2 *resolver,
                             uint32_t request_id,
                             int32_t pidfd)
{
    (void)resolver;
    struct resolver_client_state *state = data;
    state->identify_received = 1;
    /* The server routes an identify_request for *any* surface that needs
     * app-id resolution while our splash is pending, not only for the
     * toplevel this test creates (Xwayland starts for every protocol test
     * and may associate its own surface in that same window). Record every
     * request instead of overwriting a single slot, and pick out ours below
     * by matching the pidfd against our own pid -- otherwise a request_id
     * belonging to an unrelated surface can silently replace ours and we
     * end up responding to the wrong pending request. */
    if (state->pending_count < MAX_PENDING_IDENTIFY) {
        state->pending_request_id[state->pending_count] = request_id;
        state->pending_pidfd[state->pending_count] = pidfd;
        state->pending_count++;
    }
}

static const struct treeland_app_id_resolver_v2_listener resolver_listener = {
    .identify_request = identify_request,
};

/* Returns non-zero if pidfd (a process file descriptor, possibly referring to
 * another process entirely) identifies the calling process itself. Uses the
 * "Pid:" field that the kernel exposes for pidfds under /proc/self/fdinfo
 * since Linux 5.13, which every pidfd we can receive here satisfies (the
 * server only ever hands out pidfds it duplicated from a real pidfd). */
static int pidfd_is_self(int32_t pidfd)
{
    char path[64];
    char line[128];
    FILE *f;
    int matches = 0;

    if (pidfd < 0)
        return 0;
    snprintf(path, sizeof(path), "/proc/self/fdinfo/%d", pidfd);
    f = fopen(path, "r");
    if (!f)
        return 0;
    while (fgets(line, sizeof(line), f)) {
        long value;
        if (sscanf(line, "Pid: %ld", &value) == 1) {
            matches = (value == (long)getpid());
            break;
        }
    }
    fclose(f);
    return matches;
}

/* Picks the one pending identify_request (if any) that was issued for our
 * own process, i.e. the toplevel this test created, out of all the requests
 * the server may have routed to us. Closes every other pidfd: they belong to
 * surfaces we have nothing to do with and the test never responds to them. */
static int resolver_find_own_request(struct resolver_client_state *state,
                                     uint32_t *out_request_id,
                                     int32_t *out_pidfd)
{
    int matched = -1;
    int i;

    for (i = 0; i < state->pending_count; i++) {
        if (matched < 0 && pidfd_is_self(state->pending_pidfd[i])) {
            matched = i;
            continue;
        }
        if (state->pending_pidfd[i] >= 0)
            close(state->pending_pidfd[i]);
    }
    if (matched < 0)
        return 0;
    *out_request_id = state->pending_request_id[matched];
    *out_pidfd = state->pending_pidfd[matched];
    return 1;
}

static int state_matches(const struct app_id_resolver_desktop_state *state)
{
    return state->output_ready && state->splash_created && state->wrapper_in_workspace
        && state->wrapper_converted_to_xdg && state->wrapper_app_id_matches
        && state->workspace_surface_count == 1;
}

int protocol_test_run(const char *socket_name)
{
    struct client_connection connection;
    struct xdg_toplevel_client toplevel = { 0 };
    struct resolver_client_state resolver_state = { 0 };
    struct app_id_resolver_desktop_state state = { 0 };
    struct treeland_app_id_resolver_manager_v2 *resolver_manager = NULL;
    struct treeland_app_id_resolver_v2 *resolver = NULL;
    struct treeland_prelaunch_splash_manager_v2 *splash_manager = NULL;
    struct treeland_prelaunch_splash_v2 *splash = NULL;
    int splash_created = 0;
    int result = 1;
    int own_request_found = 0;
    uint32_t own_request_id = 0;
    int32_t own_pidfd = -1;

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

    if (!xdg_toplevel_client_create_pending(&connection, &toplevel)
        || wl_display_roundtrip(connection.display) < 0
        || !resolver_state.identify_received)
        goto done;

    own_request_found = resolver_find_own_request(&resolver_state, &own_request_id, &own_pidfd);
    if (!own_request_found)
        goto done;

    treeland_app_id_resolver_v2_respond(resolver,
                                        own_request_id,
                                        test_app_id,
                                        "org.deepin.Sandbox");
    if (!xdg_toplevel_client_complete_map(&connection, &toplevel)
        || !invoke_on_server_thread(app_id_resolver_desktop_read_state, &state)
        || !state_matches(&state))
        goto done;

    result = 0;
done:
    if (result != 0) {
        TEST_ERROR(
                "app-id resolver desktop failed: identify=(received=%d pending=%d own_found=%d "
                "own_request_id=%u own_pidfd=%d) "
                "wrapper=(splash=%d workspace=%d xdg=%d app-id=%d count=%d output=%d)\n",
                resolver_state.identify_received,
                resolver_state.pending_count,
                own_request_found,
                own_request_id,
                own_pidfd,
                state.splash_created,
                state.wrapper_in_workspace,
                state.wrapper_converted_to_xdg,
                state.wrapper_app_id_matches,
                state.workspace_surface_count,
                state.output_ready);
    }
    if (own_pidfd >= 0)
        close(own_pidfd);
    xdg_toplevel_client_destroy(&toplevel);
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
