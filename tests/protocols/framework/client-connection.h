// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wayland-client.h>

// Reports a client failure with the source location that detected it. The
// QTest entry turns the recorded reports into its failure message, so a failed
// target names the failing check instead of only the client's exit code.
// Reporting already prints the line; do not printf() it a second time.
#define TEST_ERROR(...) test_failure_record(__FILE__, __LINE__, __VA_ARGS__)

// Prints a progress or diagnostic line without recording it as a failure.
#define TEST_LOG(...) test_failure_log(__VA_ARGS__)

// Evaluates to the truth of the expression and reports it as a failure when it
// does not hold: if (!TEST_CHECK(state.mapped)) goto cleanup;
#define TEST_CHECK(expression) \
    ((expression) ? 1 \
                  : (test_failure_record(__FILE__, __LINE__, "check failed: %s\n", #expression), 0))

// A skip ends the client with 77: CTest reports SKIP instead of a failure, and
// the QTest entry passes the code on unchanged. Never report it with TEST_ERROR.
#define TEST_SKIP(...) \
    (TEST_LOG(__VA_ARGS__), 77)

#define TEST_READ_SERVER(callback, state, message) \
    (memset((state), 0, sizeof(*(state))), \
     invoke_on_server_thread((callback), (state)) ? 0 : (TEST_ERROR("%s\\n", (message)), 1))

#ifdef __cplusplus
extern "C" {
#endif

enum { CLIENT_CONNECTION_MAX_GLOBALS = 256 };
enum { CLIENT_CONNECTION_MAX_INTERFACE_NAME = 128 };

struct client_global {
    uint32_t name;
    uint32_t version;
    char interface[CLIENT_CONNECTION_MAX_INTERFACE_NAME];
};

struct client_connection {
    struct wl_display *display;
    struct wl_registry *registry;
    struct client_global globals[CLIENT_CONNECTION_MAX_GLOBALS];
    uint32_t global_count;
};

struct client_pointer_seat {
    struct wl_seat *seat;
    struct wl_pointer *pointer;
};

struct client_seat {
    struct wl_seat *seat;
    uint32_t capabilities;
};

// file may be NULL for a report that has no meaningful source location.
void test_failure_record(const char *file, int line, const char *format, ...)
    __attribute__((format(printf, 3, 4)));
// Prints one diagnostic line without recording it; use it for progress and skip
// messages, which must not turn a passing or skipped run into a failure.
void test_failure_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
// All reports recorded so far, one per line; empty when nothing failed.
const char *test_failure_message(void);

int client_connect(struct client_connection *connection, const char *socket_name);
void *client_bind(struct client_connection *connection, const char *interface,
                  const struct wl_interface *wl_interface, uint32_t version);
void *client_bind_global(struct client_connection *connection, uint32_t name,
                         const struct wl_interface *wl_interface, uint32_t version);
void *client_bind_last(struct client_connection *connection, const char *interface,
                       const struct wl_interface *wl_interface, uint32_t version);
int client_bind_seat(struct client_connection *connection, uint32_t version,
                     struct client_seat *seat);
void client_seat_destroy(struct client_seat *seat);
int client_bind_pointer_seat(struct client_connection *connection, uint32_t version,
                             struct client_pointer_seat *pointer_seat);
void client_pointer_seat_destroy(struct client_pointer_seat *pointer_seat);
void client_disconnect(struct client_connection *connection);

#ifdef __cplusplus
}
#endif
