// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "treeland-shortcut-manager-desktop-v3.h"
#include "server-bridge-api.h"
#include "xdg-toplevel-client.h"
#include "treeland-shortcut-manager-unstable-v3-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>

#include <xkbcommon/xkbcommon.h>

extern void shortcut_desktop_focus_window(void *data);

struct shortcut_client {
    int bind_failure;
    int activated;
    char activated_name[64];
    unsigned int activated_flags;
    int captured;
    char captured_key[64];
    int capture_failed;
};

struct seat_keyboard_events {
    int modifiers;
    uint32_t depressed;
    uint32_t latched;
    uint32_t locked;
    uint32_t group;
};

struct seat_events {
    uint32_t capabilities;
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t capabilities)
{
    (void)seat;
    ((struct seat_events *)data)->capabilities = capabilities;
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{ (void)data; (void)seat; (void)name; }

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

static void seat_keyboard_keymap(void *data, struct wl_keyboard *keyboard,
                                 uint32_t format, int32_t fd, uint32_t size)
{
    (void)data;
    (void)keyboard;
    (void)format;
    (void)size;
    close(fd);
}

static void seat_keyboard_enter(void *data, struct wl_keyboard *keyboard,
                                uint32_t serial, struct wl_surface *surface, struct wl_array *keys)
{ (void)data; (void)keyboard; (void)serial; (void)surface; (void)keys; }
static void seat_keyboard_leave(void *data, struct wl_keyboard *keyboard,
                                uint32_t serial, struct wl_surface *surface)
{ (void)data; (void)keyboard; (void)serial; (void)surface; }
static void seat_keyboard_key(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                              uint32_t time, uint32_t key, uint32_t state)
{ (void)data; (void)keyboard; (void)serial; (void)time; (void)key; (void)state; }

static void seat_keyboard_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                                    uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group)
{
    (void)keyboard;
    (void)serial;
    struct seat_keyboard_events *events = data;
    ++events->modifiers;
    events->depressed = depressed;
    events->latched = latched;
    events->locked = locked;
    events->group = group;
}

static void seat_keyboard_repeat_info(void *data, struct wl_keyboard *keyboard, int32_t rate, int32_t delay)
{ (void)data; (void)keyboard; (void)rate; (void)delay; }

static const struct wl_keyboard_listener seat_keyboard_listener = {
    .keymap = seat_keyboard_keymap,
    .enter = seat_keyboard_enter,
    .leave = seat_keyboard_leave,
    .key = seat_keyboard_key,
    .modifiers = seat_keyboard_modifiers,
    .repeat_info = seat_keyboard_repeat_info,
};

static void manager_activated(void *data,
                              struct treeland_shortcut_manager_v3 *manager,
                              const char *name,
                              uint32_t flags)
{
    (void)manager;
    struct shortcut_client *client = data;
    ++client->activated;
    client->activated_flags = flags;
    strncpy(client->activated_name, name, sizeof(client->activated_name) - 1);
}

static void manager_bind_failure(void *data,
                                 struct treeland_shortcut_manager_v3 *manager,
                                 const char *name,
                                 uint32_t error)
{
    (void)manager;
    (void)name;
    (void)error;
    ++((struct shortcut_client *)data)->bind_failure;
}

static const struct treeland_shortcut_manager_v3_listener manager_listener = {
    .activated = manager_activated,
    .bind_failure = manager_bind_failure,
};

static void capture_captured(void *data, struct treeland_shortcut_capture_v3 *capture, const char *key)
{
    (void)capture;
    struct shortcut_client *client = data;
    ++client->captured;
    strncpy(client->captured_key, key, sizeof(client->captured_key) - 1);
}

static void capture_failed(void *data, struct treeland_shortcut_capture_v3 *capture, uint32_t reason)
{
    (void)capture;
    (void)reason;
    ++((struct shortcut_client *)data)->capture_failed;
}

static const struct treeland_shortcut_capture_v3_listener capture_listener = {
    .captured = capture_captured,
    .failed = capture_failed,
};

static int send_keymap(struct zwp_virtual_keyboard_v1 *keyboard, const char *options)
{
    const struct xkb_rule_names names = {
        .rules = "evdev",
        .model = "pc105",
        .layout = "us",
        .options = options,
    };
    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_ENVIRONMENT_NAMES);
    struct xkb_keymap *keymap = context
        ? xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS)
        : NULL;
    char *keymap_text = keymap
        ? xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1)
        : NULL;
    if (!keymap_text)
        goto failed;

    char name[64];
    snprintf(name, sizeof(name), "/treeland_shortcut_keymap_%d", (int)getpid());
    const int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    shm_unlink(name);
    if (fd < 0)
        goto failed;
    const size_t size = strlen(keymap_text) + 1;
    if (ftruncate(fd, (off_t)size) < 0 || write(fd, keymap_text, size) != (ssize_t)size) {
        close(fd);
        goto failed;
    }
    zwp_virtual_keyboard_v1_keymap(keyboard,
                                   WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,
                                   fd,
                                   (uint32_t)size);
    close(fd);
    free(keymap_text);
    xkb_keymap_unref(keymap);
    xkb_context_unref(context);
    return 1;

failed:
    if (keymap_text) free(keymap_text);
    if (keymap) xkb_keymap_unref(keymap);
    if (context) xkb_context_unref(context);
    return 0;
}

static void send_key(struct zwp_virtual_keyboard_v1 *keyboard, uint32_t key, uint32_t state)
{
    zwp_virtual_keyboard_v1_key(keyboard, 0, key, state);
}

static int check_shortcuts(struct wl_display *display, struct zwp_virtual_keyboard_v1 *keyboard,
                           const struct shortcut_client *client, const char *kp4, const char *kp6)
{
    const struct {
        uint32_t key;
        const char *name;
    } shortcuts[] = {
        { KEY_KP4, kp4 },
        { KEY_KP6, kp6 },
        { KEY_LEFT, "left" },
        { KEY_RIGHT, "right" },
    };
    for (size_t i = 0; i < sizeof(shortcuts) / sizeof(shortcuts[0]); ++i) {
        const int previous = client->activated;
        send_key(keyboard, shortcuts[i].key, WL_KEYBOARD_KEY_STATE_PRESSED);
        send_key(keyboard, shortcuts[i].key, WL_KEYBOARD_KEY_STATE_RELEASED);
        if (!TEST_CHECK(wl_display_roundtrip(display) >= 0)
            || !TEST_CHECK(client->activated == previous + 1)
            || !TEST_CHECK(strcmp(client->activated_name, shortcuts[i].name) == 0)
            || !TEST_CHECK(client->activated_flags == TREELAND_SHORTCUT_MANAGER_V3_KEYBIND_FLAG_KEY_PRESS)) {
            TEST_LOG("Key %u expected shortcut %s", shortcuts[i].key, shortcuts[i].name);
            return 0;
        }
    }
    return 1;
}

int protocol_test_run(const char *socket_name)
{
    struct client_connection connection;
    struct xdg_toplevel_client toplevel = { 0 };
    struct treeland_shortcut_manager_v3 *manager = NULL;
    struct treeland_shortcut_capture_v3 *capture = NULL;
    struct zwp_virtual_keyboard_manager_v1 *virtual_keyboard_manager = NULL;
    struct zwp_virtual_keyboard_v1 *virtual_keyboard = NULL;
    struct wl_seat *seat = NULL;
    struct wl_keyboard *seat_keyboard = NULL;
    struct shortcut_desktop_state state = { 0 };
    struct shortcut_client client = { 0 };
    struct seat_keyboard_events keyboard_events = { 0 };
    struct seat_events seat_events = { 0 };
    int stage = 0;

    if (!client_connect(&connection, socket_name))
        return 1;
    manager = client_bind(&connection, "treeland_shortcut_manager_v3",
                                 &treeland_shortcut_manager_v3_interface, 1);
    seat = client_bind(&connection, "wl_seat", &wl_seat_interface, 1);
    virtual_keyboard_manager = client_bind(&connection, "zwp_virtual_keyboard_manager_v1",
                                                   &zwp_virtual_keyboard_manager_v1_interface, 1);
    if (!manager || !seat || !virtual_keyboard_manager)
        goto failed;
    wl_seat_add_listener(seat, &seat_listener, &seat_events);
    treeland_shortcut_manager_v3_add_listener(manager, &manager_listener, &client);
    stage = 1;
    if (!xdg_toplevel_client_create(&connection, &toplevel))
        goto failed;
    stage = 2;
    if (!invoke_on_server_thread(shortcut_desktop_focus_window, &state)
        || !state.wrapper_created || !state.wrapper_in_workspace || !state.wrapper_visible
        || !state.keyboard_focused)
        goto failed;

    virtual_keyboard = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(
        virtual_keyboard_manager, seat);
    if (!virtual_keyboard || !send_keymap(virtual_keyboard, "numpad:pc")
        || wl_display_roundtrip(connection.display) < 0
        || !(seat_events.capabilities & WL_SEAT_CAPABILITY_KEYBOARD))
        goto failed;
    seat_keyboard = wl_seat_get_keyboard(seat);
    if (!seat_keyboard)
        goto failed;
    wl_keyboard_add_listener(seat_keyboard, &seat_keyboard_listener, &keyboard_events);
    zwp_virtual_keyboard_v1_modifiers(virtual_keyboard, 1, 0, 0, 0);
    if (wl_display_roundtrip(connection.display) < 0 || keyboard_events.modifiers < 1
        || keyboard_events.depressed != 1 || keyboard_events.latched || keyboard_events.locked
        || keyboard_events.group)
        goto failed;
    zwp_virtual_keyboard_v1_modifiers(virtual_keyboard, 0, 0, 0, 0);
    if (wl_display_roundtrip(connection.display) < 0
        || keyboard_events.depressed || keyboard_events.latched || keyboard_events.locked
        || keyboard_events.group)
        goto failed;

    treeland_shortcut_manager_v3_acquire(manager);
    capture = treeland_shortcut_manager_v3_capture_next_shortcut(manager, toplevel.surface, seat);
    if (!capture)
        goto failed;
    treeland_shortcut_capture_v3_add_listener(capture, &capture_listener, &client);
    if (wl_display_roundtrip(connection.display) < 0 || client.capture_failed)
        goto failed;
    stage = 3;
    send_key(virtual_keyboard, 59, WL_KEYBOARD_KEY_STATE_PRESSED); // KEY_F1
    if (wl_display_roundtrip(connection.display) < 0 || client.captured != 1
        || strcmp(client.captured_key, "F1") != 0)
        goto failed;
    stage = 4;
    send_key(virtual_keyboard, 59, WL_KEYBOARD_KEY_STATE_RELEASED); // KEY_F1
    if (wl_display_roundtrip(connection.display) < 0)
        goto failed;

    // v3: bind_key takes effect immediately — no commit needed.
    treeland_shortcut_manager_v3_bind_key(
        manager, "desktop-shortcut", "F2",
        TREELAND_SHORTCUT_MANAGER_V3_KEYBIND_FLAG_KEY_PRESS,
        TREELAND_SHORTCUT_MANAGER_V3_ACTION_NOTIFY);
    if (wl_display_roundtrip(connection.display) < 0 || client.bind_failure)
        goto failed;
    stage = 5;
    send_key(virtual_keyboard, 60, WL_KEYBOARD_KEY_STATE_PRESSED); // KEY_F2
    if (wl_display_roundtrip(connection.display) < 0 || client.activated != 1
        || strcmp(client.activated_name, "desktop-shortcut") != 0
        || client.activated_flags != TREELAND_SHORTCUT_MANAGER_V3_KEYBIND_FLAG_KEY_PRESS)
        goto failed;
    send_key(virtual_keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED);

    // With PC keypad rules and NumLock on, Shift turns KP4/KP6 into KP_Left/KP_Right.
    // Only the dedicated arrows should activate the non-keypad bindings.
    stage = 6;
    treeland_shortcut_manager_v3_bind_key(
        manager, "left", "Meta+Shift+Left", TREELAND_SHORTCUT_MANAGER_V3_KEYBIND_FLAG_KEY_PRESS,
        TREELAND_SHORTCUT_MANAGER_V3_ACTION_NOTIFY);
    treeland_shortcut_manager_v3_bind_key(
        manager, "right", "Meta+Shift+Right", TREELAND_SHORTCUT_MANAGER_V3_KEYBIND_FLAG_KEY_PRESS,
        TREELAND_SHORTCUT_MANAGER_V3_ACTION_NOTIFY);
    const uint32_t shift_meta = (1u << 0) | (1u << 6); // Shift + Mod4
    const uint32_t num_lock = 1u << 4; // Mod2
    zwp_virtual_keyboard_v1_modifiers(virtual_keyboard, shift_meta, 0, num_lock, 0);
    send_key(virtual_keyboard, KEY_KP4, WL_KEYBOARD_KEY_STATE_PRESSED);
    send_key(virtual_keyboard, KEY_KP4, WL_KEYBOARD_KEY_STATE_RELEASED);
    send_key(virtual_keyboard, KEY_KP6, WL_KEYBOARD_KEY_STATE_PRESSED);
    send_key(virtual_keyboard, KEY_KP6, WL_KEYBOARD_KEY_STATE_RELEASED);
    if (!TEST_CHECK(wl_display_roundtrip(connection.display) >= 0)
        || !TEST_CHECK(client.bind_failure == 0) || !TEST_CHECK(client.activated == 1))
        goto failed;

    stage = 7;
    treeland_shortcut_manager_v3_bind_key(
        manager, "keypad-left", "Meta+Shift+Num+Left",
        TREELAND_SHORTCUT_MANAGER_V3_KEYBIND_FLAG_KEY_PRESS,
        TREELAND_SHORTCUT_MANAGER_V3_ACTION_NOTIFY);
    treeland_shortcut_manager_v3_bind_key(
        manager, "keypad-right", "Meta+Shift+Num+Right",
        TREELAND_SHORTCUT_MANAGER_V3_KEYBIND_FLAG_KEY_PRESS,
        TREELAND_SHORTCUT_MANAGER_V3_ACTION_NOTIFY);
    treeland_shortcut_manager_v3_bind_key(
        manager, "keypad-4", "Meta+Shift+Num+4",
        TREELAND_SHORTCUT_MANAGER_V3_KEYBIND_FLAG_KEY_PRESS,
        TREELAND_SHORTCUT_MANAGER_V3_ACTION_NOTIFY);
    treeland_shortcut_manager_v3_bind_key(
        manager, "keypad-6", "Meta+Shift+Num+6",
        TREELAND_SHORTCUT_MANAGER_V3_KEYBIND_FLAG_KEY_PRESS,
        TREELAND_SHORTCUT_MANAGER_V3_ACTION_NOTIFY);
    if (!TEST_CHECK(wl_display_roundtrip(connection.display) >= 0)
        || !TEST_CHECK(client.bind_failure == 0))
        goto failed;

    stage = 8;
    if (!check_shortcuts(connection.display, virtual_keyboard, &client, "keypad-left", "keypad-right"))
        goto failed;

    // Mac keypad rules keep KP4/KP6 as digits even with Shift held.
    stage = 9;
    if (!TEST_CHECK(send_keymap(virtual_keyboard, "numpad:mac")))
        goto failed;
    zwp_virtual_keyboard_v1_modifiers(virtual_keyboard, shift_meta, 0, num_lock, 0);
    if (!check_shortcuts(connection.display, virtual_keyboard, &client, "keypad-4", "keypad-6"))
        goto failed;

    treeland_shortcut_capture_v3_destroy(capture);
    zwp_virtual_keyboard_v1_destroy(virtual_keyboard);
    wl_keyboard_destroy(seat_keyboard);
    treeland_shortcut_manager_v3_destroy(manager);
    wl_seat_destroy(seat);
    xdg_toplevel_client_destroy(&toplevel);
    client_disconnect(&connection);
    return 0;

failed:
    TEST_ERROR(
            "shortcut desktop failure at stage %d: wrapper=%d workspace=%d visible=%d focus=%d "
            "captured=%d key=%s failed=%d bind_failure=%d activated=%d name=%s flags=%u\n",
            stage, state.wrapper_created, state.wrapper_in_workspace, state.wrapper_visible,
            state.keyboard_focused, client.captured, client.captured_key, client.capture_failed,
            client.bind_failure, client.activated, client.activated_name,
            client.activated_flags);
    if (capture) treeland_shortcut_capture_v3_destroy(capture);
    if (virtual_keyboard) zwp_virtual_keyboard_v1_destroy(virtual_keyboard);
    if (seat_keyboard) wl_keyboard_destroy(seat_keyboard);
    if (manager) treeland_shortcut_manager_v3_destroy(manager);
    if (seat) wl_seat_destroy(seat);
    xdg_toplevel_client_destroy(&toplevel);
    client_disconnect(&connection);
    return 1;
}
