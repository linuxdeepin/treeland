// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "client-connection.h"
#include "ext-transient-seat-v1-client-protocol.h"

struct state {
    uint32_t global;
    int ready;
    int denied;
    int named;
    int removed;
};

static void ready(void *data, struct ext_transient_seat_v1 *seat, uint32_t global)
{
    (void)seat;
    struct state *state = data;
    state->global = global;
    state->ready++;
}

static void denied(void *data, struct ext_transient_seat_v1 *seat)
{
    (void)seat;
    ((struct state *)data)->denied++;
}

static void capabilities(void *data, struct wl_seat *seat, uint32_t caps)
{
    (void)data;
    (void)seat;
    (void)caps;
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
    (void)seat;
    ((struct state *)data)->named = strncmp(name, "transient-", 10) == 0;
}

static void global(void *data, struct wl_registry *registry, uint32_t name,
                   const char *interface, uint32_t version)
{
    (void)data;
    (void)registry;
    (void)name;
    (void)interface;
    (void)version;
}

static void removed(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)registry;
    struct state *state = data;
    if (name == state->global)
        state->removed++;
}

int protocol_test_run(const char *socket_name)
{
    static const struct ext_transient_seat_v1_listener listener = { ready, denied };
    static const struct wl_seat_listener seat_listener = { capabilities, seat_name };
    static const struct wl_registry_listener registry_listener = { global, removed };
    struct client_connection conn;
    struct state state = { 0 };
    struct wl_registry *observer = NULL;
    struct wl_seat *seat = NULL;
    struct ext_transient_seat_v1 *request = NULL;
    int result = 1;

    if (!client_connect(&conn, socket_name))
        goto out;
    struct ext_transient_seat_manager_v1 *manager =
        client_bind(&conn, ext_transient_seat_manager_v1_interface.name,
                    &ext_transient_seat_manager_v1_interface, 1);
    if (!manager)
        goto out;

    observer = wl_display_get_registry(conn.display);
    wl_registry_add_listener(observer, &registry_listener, &state);
    request = ext_transient_seat_manager_v1_create(manager);
    ext_transient_seat_v1_add_listener(request, &listener, &state);
    ext_transient_seat_manager_v1_destroy(manager);
    if (wl_display_roundtrip(conn.display) < 0 || state.ready != 1 || state.denied)
        goto out;

    seat = client_bind_global(&conn, state.global, &wl_seat_interface, 5);
    if (!seat)
        goto out;
    wl_seat_add_listener(seat, &seat_listener, &state);
    if (wl_display_roundtrip(conn.display) < 0 || !state.named || state.removed)
        goto out;

    ext_transient_seat_v1_destroy(request);
    request = NULL;
    if (wl_display_roundtrip(conn.display) >= 0 && state.removed == 1)
        result = 0;

out:
    if (result)
        TEST_ERROR("transient seat: ready=%d denied=%d global=%u named=%d removed=%d\n",
                   state.ready, state.denied, state.global, state.named, state.removed);
    if (seat)
        wl_seat_destroy(seat);
    if (request)
        ext_transient_seat_v1_destroy(request);
    if (observer)
        wl_registry_destroy(observer);
    client_disconnect(&conn);
    return result;
}
