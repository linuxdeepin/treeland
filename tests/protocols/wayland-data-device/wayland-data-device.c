// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#define _POSIX_C_SOURCE 200809L
#include "wayland-data-device.h"
#include "client-connection.h"
#include "server-bridge-api.h"
#include "xdg-toplevel-client.h"
#include "wlr-data-control-unstable-v1-client-protocol.h"

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

struct source_state {
    const char *payload;
    unsigned sends;
    unsigned cancelled;
    int write_failed;
};

struct selection_offer {
    struct selection_offer *next;
    struct wl_data_offer *proxy;
    int has_text;
};

struct target_state {
    struct selection_offer *offers;
    struct wl_data_offer *selection;
    struct wl_surface *dnd_enter_surface;
    unsigned dnd_enter_count;
    unsigned dnd_leave_count;
};

static void source_send(void *data, struct zwlr_data_control_source_v1 *source,
                        const char *mime, int32_t fd)
{
    (void)source;
    struct source_state *state = data;
    const size_t size = strlen(state->payload);
    if (strcmp(mime, "text/plain") != 0
        || write(fd, state->payload, size) != (ssize_t)size)
        state->write_failed = 1;
    ++state->sends;
    close(fd);
}

static void source_cancelled(void *data, struct zwlr_data_control_source_v1 *source)
{
    (void)source;
    ++((struct source_state *)data)->cancelled;
}

static const struct zwlr_data_control_source_v1_listener source_listener = {
    .send = source_send,
    .cancelled = source_cancelled,
};

static void control_offer_mime(void *data, struct zwlr_data_control_offer_v1 *offer,
                               const char *mime)
{
    (void)data;
    (void)offer;
    (void)mime;
}

static const struct zwlr_data_control_offer_v1_listener control_offer_listener = {
    .offer = control_offer_mime,
};

static void control_offer(void *data, struct zwlr_data_control_device_v1 *device,
                          struct zwlr_data_control_offer_v1 *offer)
{
    (void)data;
    (void)device;
    zwlr_data_control_offer_v1_add_listener(offer, &control_offer_listener, NULL);
}

static void control_selection(void *data, struct zwlr_data_control_device_v1 *device,
                              struct zwlr_data_control_offer_v1 *offer)
{
    (void)data;
    (void)device;
    if (offer)
        zwlr_data_control_offer_v1_destroy(offer);
}

static void control_finished(void *data, struct zwlr_data_control_device_v1 *device)
{
    (void)data;
    (void)device;
}

static const struct zwlr_data_control_device_v1_listener control_listener = {
    .data_offer = control_offer,
    .selection = control_selection,
    .primary_selection = control_selection,
    .finished = control_finished,
};

static void offer_mime(void *data, struct wl_data_offer *offer, const char *mime)
{
    (void)offer;
    if (strcmp(mime, "text/plain") == 0)
        ((struct selection_offer *)data)->has_text = 1;
}

static void offer_source_actions(void *data, struct wl_data_offer *offer, uint32_t source_actions)
{
    (void)data;
    (void)offer;
    (void)source_actions;
}

static void offer_action(void *data, struct wl_data_offer *offer, uint32_t dnd_action)
{
    (void)data;
    (void)offer;
    (void)dnd_action;
}

static const struct wl_data_offer_listener offer_listener = {
    .offer = offer_mime,
    .source_actions = offer_source_actions,
    .action = offer_action,
};

static void device_offer(void *data, struct wl_data_device *device, struct wl_data_offer *offer)
{
    (void)device;
    struct target_state *state = data;
    struct selection_offer *entry = calloc(1, sizeof(*entry));
    if (!entry)
        abort();
    entry->proxy = offer;
    entry->next = state->offers;
    state->offers = entry;
    wl_data_offer_add_listener(offer, &offer_listener, entry);
}

static void device_enter(void *data, struct wl_data_device *device, uint32_t serial,
                         struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y,
                         struct wl_data_offer *id)
{
    (void)device;
    (void)serial;
    (void)x;
    (void)y;
    (void)id;
    struct target_state *state = data;
    state->dnd_enter_surface = surface;
    ++state->dnd_enter_count;
}

static void device_leave(void *data, struct wl_data_device *device)
{
    (void)device;
    struct target_state *state = data;
    state->dnd_enter_surface = NULL;
    ++state->dnd_leave_count;
}

static void device_motion(void *data, struct wl_data_device *device, uint32_t time,
                          wl_fixed_t x, wl_fixed_t y)
{
    (void)data;
    (void)device;
    (void)time;
    (void)x;
    (void)y;
}

static void device_drop(void *data, struct wl_data_device *device)
{
    (void)data;
    (void)device;
}

static void device_selection(void *data, struct wl_data_device *device, struct wl_data_offer *offer)
{
    (void)device;
    // Retain old proxies to verify that focus loss and source replacement
    // make them inert. A receive queued before dispatching this event is valid.
    ((struct target_state *)data)->selection = offer;
}

static const struct wl_data_device_listener device_listener = {
    .data_offer = device_offer,
    .enter = device_enter,
    .leave = device_leave,
    .motion = device_motion,
    .drop = device_drop,
    .selection = device_selection,
};

static int focus(unsigned index, int clear_first);

struct popup_drag_input_state {
    struct wl_surface *main_surface;
    struct wl_surface *keyboard_surface;
    unsigned keyboard_enter_count;
    unsigned main_window_enter_count;
    unsigned keyboard_leave_count;
    struct wl_surface *pointer_surface;
    unsigned pointer_enter_count;
    unsigned pointer_leave_count;
    unsigned pointer_frame_count;
    uint32_t last_press_serial;
    unsigned button_press_count;
    unsigned button_release_count;
    unsigned popup_configured;
    uint32_t popup_configure_serial;
    unsigned popup_done_count;
    unsigned dnd_cancelled_count;
};

static void kb_keymap(void *data, struct wl_keyboard *kb, uint32_t format, int32_t fd, uint32_t size)
{
    (void)data;
    (void)kb;
    (void)format;
    (void)size;
    close(fd);
}

static void kb_enter(void *data, struct wl_keyboard *kb, uint32_t serial,
                     struct wl_surface *surface, struct wl_array *keys)
{
    (void)kb;
    (void)serial;
    (void)keys;
    struct popup_drag_input_state *s = data;
    s->keyboard_surface = surface;
    ++s->keyboard_enter_count;
    if (surface && surface == s->main_surface)
        ++s->main_window_enter_count;
}

static void kb_leave(void *data, struct wl_keyboard *kb, uint32_t serial,
                     struct wl_surface *surface)
{
    (void)kb;
    (void)serial;
    struct popup_drag_input_state *s = data;
    if (s->keyboard_surface == surface)
        s->keyboard_surface = NULL;
    ++s->keyboard_leave_count;
}

static void kb_key(void *data, struct wl_keyboard *kb, uint32_t serial, uint32_t time,
                   uint32_t key, uint32_t state)
{
    (void)data;
    (void)kb;
    (void)serial;
    (void)time;
    (void)key;
    (void)state;
}

static void kb_modifiers(void *data, struct wl_keyboard *kb, uint32_t serial,
                         uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group)
{
    (void)data;
    (void)kb;
    (void)serial;
    (void)depressed;
    (void)latched;
    (void)locked;
    (void)group;
}

static void kb_repeat_info(void *data, struct wl_keyboard *kb, int32_t rate, int32_t delay)
{
    (void)data;
    (void)kb;
    (void)rate;
    (void)delay;
}

static const struct wl_keyboard_listener kb_listener = {
    .keymap = kb_keymap,
    .enter = kb_enter,
    .leave = kb_leave,
    .key = kb_key,
    .modifiers = kb_modifiers,
    .repeat_info = kb_repeat_info,
};

static void ptr_enter(void *data, struct wl_pointer *ptr, uint32_t serial,
                      struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy)
{
    (void)ptr;
    (void)serial;
    (void)sx;
    (void)sy;
    struct popup_drag_input_state *s = data;
    s->pointer_surface = surface;
    ++s->pointer_enter_count;
}

static void ptr_leave(void *data, struct wl_pointer *ptr, uint32_t serial,
                      struct wl_surface *surface)
{
    (void)ptr;
    (void)serial;
    struct popup_drag_input_state *s = data;
    if (s->pointer_surface == surface)
        s->pointer_surface = NULL;
    ++s->pointer_leave_count;
}

static void ptr_motion(void *data, struct wl_pointer *ptr, uint32_t time,
                       wl_fixed_t sx, wl_fixed_t sy)
{
    (void)data;
    (void)ptr;
    (void)time;
    (void)sx;
    (void)sy;
}

static void ptr_button(void *data, struct wl_pointer *ptr, uint32_t serial,
                       uint32_t time, uint32_t button, uint32_t state)
{
    (void)ptr;
    (void)time;
    (void)button;
    struct popup_drag_input_state *s = data;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        s->last_press_serial = serial;
        ++s->button_press_count;
    } else {
        ++s->button_release_count;
    }
}

static void ptr_axis(void *data, struct wl_pointer *ptr, uint32_t time,
                     uint32_t axis, wl_fixed_t value)
{
    (void)data;
    (void)ptr;
    (void)time;
    (void)axis;
    (void)value;
}

static void ptr_frame(void *data, struct wl_pointer *ptr)
{
    (void)ptr;
    ++((struct popup_drag_input_state *)data)->pointer_frame_count;
}

static void ptr_axis_source(void *data, struct wl_pointer *ptr, uint32_t axis_source)
{
    (void)data;
    (void)ptr;
    (void)axis_source;
}

static void ptr_axis_stop(void *data, struct wl_pointer *ptr, uint32_t time, uint32_t axis)
{
    (void)data;
    (void)ptr;
    (void)time;
    (void)axis;
}

static void ptr_axis_discrete(void *data, struct wl_pointer *ptr, uint32_t axis, int32_t discrete)
{
    (void)data;
    (void)ptr;
    (void)axis;
    (void)discrete;
}

static const struct wl_pointer_listener ptr_listener = {
    .enter = ptr_enter,
    .leave = ptr_leave,
    .motion = ptr_motion,
    .button = ptr_button,
    .axis = ptr_axis,
    .frame = ptr_frame,
    .axis_source = ptr_axis_source,
    .axis_stop = ptr_axis_stop,
    .axis_discrete = ptr_axis_discrete,
};

static void popup_xdg_surface_configure(void *data, struct xdg_surface *surface, uint32_t serial)
{
    (void)surface;
    struct popup_drag_input_state *s = data;
    s->popup_configure_serial = serial;
    ++s->popup_configured;
}

static const struct xdg_surface_listener popup_xdg_surface_listener = {
    .configure = popup_xdg_surface_configure,
};

static void popup_configure(void *data, struct xdg_popup *popup,
                            int32_t x, int32_t y, int32_t width, int32_t height)
{
    (void)data;
    (void)popup;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}

static void popup_done(void *data, struct xdg_popup *popup)
{
    (void)popup;
    ++((struct popup_drag_input_state *)data)->popup_done_count;
}

static void popup_repositioned(void *data, struct xdg_popup *popup, uint32_t token)
{
    (void)data;
    (void)popup;
    (void)token;
}

static const struct xdg_popup_listener popup_listener = {
    .configure = popup_configure,
    .popup_done = popup_done,
    .repositioned = popup_repositioned,
};

static void dnd_source_target(void *data, struct wl_data_source *source, const char *mime_type)
{
    (void)data;
    (void)source;
    (void)mime_type;
}

static void dnd_source_send(void *data, struct wl_data_source *source, const char *mime_type, int32_t fd)
{
    (void)data;
    (void)source;
    (void)mime_type;
    close(fd);
}

static void dnd_source_cancelled(void *data, struct wl_data_source *source)
{
    (void)source;
    ++((struct popup_drag_input_state *)data)->dnd_cancelled_count;
}

static void dnd_source_dnd_drop_performed(void *data, struct wl_data_source *source)
{
    (void)data;
    (void)source;
}

static void dnd_source_dnd_finished(void *data, struct wl_data_source *source)
{
    (void)data;
    (void)source;
}

static void dnd_source_action(void *data, struct wl_data_source *source, uint32_t dnd_action)
{
    (void)data;
    (void)source;
    (void)dnd_action;
}

static const struct wl_data_source_listener dnd_source_listener = {
    .target = dnd_source_target,
    .send = dnd_source_send,
    .cancelled = dnd_source_cancelled,
    .dnd_drop_performed = dnd_source_dnd_drop_performed,
    .dnd_finished = dnd_source_dnd_finished,
    .action = dnd_source_action,
};

static struct wl_buffer *create_popup_buffer(struct wl_shm *shm, int width, int height)
{
    char name[64];
    snprintf(name, sizeof(name), "/treeland-dnd-popup-%d", (int)getpid());
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return NULL;
    shm_unlink(name);
    const int stride = width * 4;
    const int size = stride * height;
    if (ftruncate(fd, size) < 0) {
        close(fd);
        return NULL;
    }
    void *mem = mmap(NULL, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        return NULL;
    }
    memset(mem, 0xff, (size_t)size);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    struct wl_buffer *buffer = pool
        ? wl_shm_pool_create_buffer(pool, 0, width, height, stride, WL_SHM_FORMAT_ARGB8888)
        : NULL;
    if (pool)
        wl_shm_pool_destroy(pool);
    munmap(mem, (size_t)size);
    close(fd);
    return buffer;
}

static int warp_pointer(int x, int y)
{
    struct data_device_pointer_pos pos = { .x = x, .y = y };
    return invoke_on_server_thread(data_device_warp_pointer, &pos);
}

static int send_pointer_button(uint32_t button, int pressed)
{
    struct data_device_pointer_button_request req = { .button = button, .pressed = pressed };
    return invoke_on_server_thread(data_device_pointer_button, &req);
}

static int test_drag_inside_grabbed_popup(struct client_connection *target,
                                          struct client_seat *target_seat,
                                          struct xdg_toplevel_client *main_window,
                                          struct wl_data_device_manager *manager,
                                          struct wl_data_device *target_device,
                                          struct target_state *target_state)
{
    struct popup_drag_input_state input = { .main_surface = main_window->surface };
    struct wl_keyboard *keyboard = NULL;
    struct wl_pointer *pointer = NULL;
    struct wl_surface *popup_surface = NULL;
    struct xdg_surface *popup_xdg_surface = NULL;
    struct xdg_positioner *positioner = NULL;
    struct xdg_popup *popup = NULL;
    struct wl_buffer *popup_buffer = NULL;
    struct wl_data_source *drag_source = NULL;
    struct wl_data_source *cancelled_source = NULL;
    int ok = 0;

    keyboard = wl_seat_get_keyboard(target_seat->seat);
    pointer = wl_seat_get_pointer(target_seat->seat);
    if (!keyboard || !pointer)
        goto out;
    wl_keyboard_add_listener(keyboard, &kb_listener, &input);
    wl_pointer_add_listener(pointer, &ptr_listener, &input);

    if (!focus(0, 1) || wl_display_roundtrip(target->display) < 0
        || input.keyboard_surface != main_window->surface) {
        TEST_ERROR("popup-drag: main_window did not receive initial keyboard focus\n");
        goto out;
    }

    // Generate a real pointer press event on main_window so xdg_popup.grab()
    // receives an implicit-grab input serial per xdg-shell specification.
    struct data_device_pointer_pos main_center = {0};
    if (!invoke_on_server_thread(data_device_read_toplevel_center, &main_center)
        || !main_center.valid
        || !warp_pointer(main_center.x, main_center.y)
        || wl_display_roundtrip(target->display) < 0
        || input.pointer_surface != main_window->surface
        || !send_pointer_button(BTN_LEFT, 1) || !send_pointer_button(BTN_LEFT, 0)
        || wl_display_roundtrip(target->display) < 0
        || input.button_press_count != 1) {
        TEST_ERROR("popup-drag: failed to click main_window for popup grab serial "
                   "(valid=%d, pos=%d,%d, ptr=%p, expected=%p, presses=%u)\n",
                   main_center.valid, main_center.x, main_center.y,
                   (void *)input.pointer_surface, (void *)main_window->surface,
                   input.button_press_count);
        goto out;
    }
    const uint32_t grab_serial = input.last_press_serial;

    popup_surface = wl_compositor_create_surface(main_window->compositor);
    popup_xdg_surface = popup_surface
        ? xdg_wm_base_get_xdg_surface(main_window->wm_base, popup_surface)
        : NULL;
    positioner = xdg_wm_base_create_positioner(main_window->wm_base);
    if (!popup_surface || !popup_xdg_surface || !positioner)
        goto out;
    xdg_surface_add_listener(popup_xdg_surface, &popup_xdg_surface_listener, &input);

    xdg_positioner_set_size(positioner, 120, 120);
    xdg_positioner_set_anchor_rect(positioner, 0, 0, 120, 120);
    xdg_positioner_set_anchor(positioner, XDG_POSITIONER_ANCHOR_TOP_LEFT);
    xdg_positioner_set_gravity(positioner, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);

    popup = xdg_surface_get_popup(popup_xdg_surface, main_window->xdg_surface, positioner);
    if (!popup)
        goto out;
    xdg_popup_add_listener(popup, &popup_listener, &input);
    xdg_popup_grab(popup, target_seat->seat, grab_serial);
    wl_surface_commit(popup_surface);

    if (wl_display_roundtrip(target->display) < 0 || !input.popup_configured) {
        TEST_ERROR("popup-drag: popup did not configure\n");
        goto out;
    }

    popup_buffer = create_popup_buffer(main_window->shm, 120, 120);
    if (!popup_buffer)
        goto out;
    xdg_surface_ack_configure(popup_xdg_surface, input.popup_configure_serial);
    wl_surface_attach(popup_surface, popup_buffer, 0, 0);
    wl_surface_damage(popup_surface, 0, 0, 120, 120);
    wl_surface_commit(popup_surface);
    if (wl_display_roundtrip(target->display) < 0
        || input.keyboard_surface != popup_surface
        || input.popup_done_count != 0) {
        TEST_ERROR("popup-drag: grabbed popup did not acquire keyboard focus (kb=%p, done=%u)\n",
                   (void *)input.keyboard_surface, input.popup_done_count);
        goto out;
    }

    struct data_device_popup_geometry geo = {0};
    if (!invoke_on_server_thread(data_device_read_popup_geometry, &geo) || !geo.valid) {
        TEST_ERROR("popup-drag: failed to read popup geometry\n");
        goto out;
    }

    if (!warp_pointer(geo.popup_x, geo.popup_y)
        || wl_display_roundtrip(target->display) < 0
        || input.pointer_surface != popup_surface) {
        TEST_ERROR("popup-drag: pointer did not enter popup (ptr=%p)\n",
                   (void *)input.pointer_surface);
        goto out;
    }

    const unsigned popup_presses_before = input.button_press_count;
    if (!send_pointer_button(BTN_LEFT, 1)
        || wl_display_roundtrip(target->display) < 0
        || input.button_press_count != popup_presses_before + 1) {
        TEST_ERROR("popup-drag: popup did not receive initial button press\n");
        goto out;
    }

    const unsigned kb_leaves_before_drag = input.keyboard_leave_count;
    drag_source = wl_data_device_manager_create_data_source(manager);
    if (!drag_source)
        goto out;
    wl_data_source_add_listener(drag_source, &dnd_source_listener, &input);
    wl_data_source_offer(drag_source, "text/plain");
    wl_data_source_set_actions(drag_source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    wl_data_device_start_drag(target_device, drag_source, popup_surface, NULL,
                              input.last_press_serial);
    if (wl_display_roundtrip(target->display) < 0)
        goto out;

    if (!warp_pointer(geo.popup_drag_x, geo.popup_drag_y)
        || wl_display_roundtrip(target->display) < 0
        || target_state->dnd_enter_count == 0
        || target_state->dnd_enter_surface != popup_surface) {
        TEST_ERROR("popup-drag: drag did not enter popup surface (enter=%u, surface=%p)\n",
                   target_state->dnd_enter_count, (void *)target_state->dnd_enter_surface);
        goto out;
    }

    // Release left button while still inside the popup. Two roundtrips allow
    // the compositor's queued pointer re-enter on drag destroy to flush.
    const unsigned ptr_frames_before_release = input.pointer_frame_count;
    if (!send_pointer_button(BTN_LEFT, 0)
        || wl_display_roundtrip(target->display) < 0
        || wl_display_roundtrip(target->display) < 0) {
        TEST_ERROR("popup-drag: failed to release drag button\n");
        goto out;
    }

    if (input.dnd_cancelled_count != 1 || input.popup_done_count != 0
        || input.keyboard_surface != popup_surface
        || input.keyboard_leave_count != kb_leaves_before_drag) {
        TEST_ERROR("popup-drag: releasing drag inside popup broke popup state "
                   "(cancelled=%u, done=%u, kb_matches_popup=%d, kb_leaves=%u->%u)\n",
                   input.dnd_cancelled_count, input.popup_done_count,
                   input.keyboard_surface == popup_surface,
                   kb_leaves_before_drag, input.keyboard_leave_count);
        goto out;
    }
    fprintf(stderr, "PASS: drag release inside grabbed popup keeps popup keyboard focus\n");

    if (input.pointer_surface != popup_surface
        || input.pointer_frame_count <= ptr_frames_before_release) {
        TEST_ERROR("popup-drag: pointer did not re-enter popup with frame after drag release "
                   "(ptr=%p, frames=%u->%u)\n",
                   (void *)input.pointer_surface,
                   ptr_frames_before_release, input.pointer_frame_count);
        goto out;
    }

    // Clicking again immediately without moving the pointer must hit the popup
    // rather than dismissing it due to stale pointer focus.
    const unsigned presses_before = input.button_press_count;
    if (!send_pointer_button(BTN_LEFT, 1) || !send_pointer_button(BTN_LEFT, 0)
        || wl_display_roundtrip(target->display) < 0
        || input.button_press_count != presses_before + 1
        || input.popup_done_count != 0
        || input.keyboard_surface != popup_surface
        || input.keyboard_leave_count != kb_leaves_before_drag) {
        TEST_ERROR("popup-drag: immediate click inside popup after drag failed "
                   "(presses=%u->%u, done=%u, kb_matches_popup=%d)\n",
                   presses_before, input.button_press_count, input.popup_done_count,
                   input.keyboard_surface == popup_surface);
        goto out;
    }
    fprintf(stderr, "PASS: immediate click inside popup after drag works\n");

    // Non-button drag cancellation (destroying wl_data_source) must also keep
    // popup keyboard focus and re-enter pointer focus.
    if (!send_pointer_button(BTN_LEFT, 1)
        || wl_display_roundtrip(target->display) < 0) {
        TEST_ERROR("popup-drag: failed to start second drag press\n");
        goto out;
    }
    cancelled_source = wl_data_device_manager_create_data_source(manager);
    if (!cancelled_source)
        goto out;
    wl_data_source_add_listener(cancelled_source, &dnd_source_listener, &input);
    wl_data_source_offer(cancelled_source, "text/plain");
    wl_data_source_set_actions(cancelled_source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    wl_data_device_start_drag(target_device, cancelled_source, popup_surface, NULL,
                              input.last_press_serial);
    if (wl_display_roundtrip(target->display) < 0)
        goto out;
    wl_data_source_destroy(cancelled_source);
    cancelled_source = NULL;
    // Two roundtrips allow the compositor's queued fallback re-enter to flush.
    if (wl_display_roundtrip(target->display) < 0
        || wl_display_roundtrip(target->display) < 0
        || !send_pointer_button(BTN_LEFT, 0)
        || wl_display_roundtrip(target->display) < 0
        || input.popup_done_count != 0
        || input.keyboard_surface != popup_surface
        || input.keyboard_leave_count != kb_leaves_before_drag
        || input.pointer_surface != popup_surface) {
        TEST_ERROR("popup-drag: source-cancelled drag broke popup focus/pointer "
                   "(done=%u, kb_matches_popup=%d, kb_leaves=%u->%u, ptr=%p)\n",
                   input.popup_done_count, input.keyboard_surface == popup_surface,
                   kb_leaves_before_drag, input.keyboard_leave_count,
                   (void *)input.pointer_surface);
        goto out;
    }
    fprintf(stderr, "PASS: source-cancelled drag inside popup keeps focus and re-enters pointer\n");

    // Clicking empty background outside the popup after the drag must still
    // dismiss it and restore keyboard focus to main_window (before the
    // unaccepted background press clears focus).
    const unsigned main_enters_before = input.main_window_enter_count;
    if (!warp_pointer(geo.outside_x, geo.outside_y)
        || !send_pointer_button(BTN_LEFT, 1) || !send_pointer_button(BTN_LEFT, 0)
        || wl_display_roundtrip(target->display) < 0
        || input.popup_done_count != 1
        || input.main_window_enter_count != main_enters_before + 1) {
        TEST_ERROR("popup-drag: outside click after drag did not dismiss popup / restore focus "
                   "(done=%u, main_enters=%u->%u)\n",
                   input.popup_done_count, main_enters_before, input.main_window_enter_count);
        goto out;
    }
    fprintf(stderr, "PASS: outside click after drag dismisses popup and restores focus\n");

    ok = 1;
out:
    if (cancelled_source)
        wl_data_source_destroy(cancelled_source);
    if (drag_source)
        wl_data_source_destroy(drag_source);
    if (popup)
        xdg_popup_destroy(popup);
    if (positioner)
        xdg_positioner_destroy(positioner);
    if (popup_xdg_surface)
        xdg_surface_destroy(popup_xdg_surface);
    if (popup_surface)
        wl_surface_destroy(popup_surface);
    if (popup_buffer)
        wl_buffer_destroy(popup_buffer);
    if (pointer)
        wl_pointer_release(pointer);
    if (keyboard)
        wl_keyboard_release(keyboard);
    return ok;
}

static int focus(unsigned index, int clear_first)
{
    struct data_device_focus_request request = { .index = index, .clear_first = clear_first };
    return invoke_on_server_thread(data_device_focus, &request) && request.focused;
}

static int transfer(const char *name, struct client_connection *target,
                    struct client_connection *source, struct wl_data_offer *offer,
                    struct source_state *state, const char *expected)
{
    int fds[2];
    if (!offer || pipe(fds) != 0)
        return 0;
    const unsigned sends = state->sends;
    wl_data_offer_receive(offer, "text/plain", fds[1]);
    close(fds[1]);
    if (wl_display_roundtrip(target->display) < 0
        || wl_display_roundtrip(source->display) < 0) {
        close(fds[0]);
        return 0;
    }
    char buffer[128];
    const ssize_t size = read(fds[0], buffer, sizeof(buffer));
    close(fds[0]);
    const size_t expected_size = strlen(expected);
    if (size != (ssize_t)expected_size || memcmp(buffer, expected, expected_size) != 0
        || state->sends != sends + (expected_size != 0) || state->write_failed) {
        TEST_ERROR("%s: expected %zu bytes, received %zd, source sends %u\n",
                   name, expected_size, size, state->sends - sends);
        return 0;
    }
    fprintf(stderr, "PASS: %s\n", name);
    return 1;
}

int protocol_test_run(const char *socket_name)
{
    struct client_connection source = {0}, target = {0};
    struct xdg_toplevel_client main_window = {0}, peer_window = {0}, other_window = {0};
    struct client_seat source_seat = {0}, target_seat = {0};
    struct target_state target_state = {0};
    struct source_state first = { .payload = "clipboard-focus-中文" };
    struct source_state second = { .payload = "replacement" };
    int result = 1;

    if (!client_connect(&source, socket_name) || !client_connect(&target, socket_name)
        || !client_bind_seat(&source, 1, &source_seat)
        || !client_bind_seat(&target, 5, &target_seat))
        goto cleanup;
    struct zwlr_data_control_manager_v1 *control = client_bind(
        &source, "zwlr_data_control_manager_v1", &zwlr_data_control_manager_v1_interface, 2);
    struct wl_data_device_manager *manager = client_bind(
        &target, "wl_data_device_manager", &wl_data_device_manager_interface, 3);
    if (!control || !manager)
        goto cleanup;
    struct zwlr_data_control_device_v1 *source_device =
        zwlr_data_control_manager_v1_get_data_device(control, source_seat.seat);
    zwlr_data_control_device_v1_add_listener(source_device, &control_listener, NULL);
    struct wl_data_device *target_device = wl_data_device_manager_get_data_device(manager, target_seat.seat);
    wl_data_device_add_listener(target_device, &device_listener, &target_state);

    if (!xdg_toplevel_client_create_with_solid_buffer(&target, &main_window, 200, 200, 0xffffffffu)
        || !xdg_toplevel_client_create(&target, &peer_window)
        || !xdg_toplevel_client_create(&source, &other_window))
        goto cleanup;
    struct zwlr_data_control_source_v1 *first_source = zwlr_data_control_manager_v1_create_data_source(control);
    zwlr_data_control_source_v1_add_listener(first_source, &source_listener, &first);
    zwlr_data_control_source_v1_offer(first_source, "text/plain");
    zwlr_data_control_device_v1_set_selection(source_device, first_source);
    if (wl_display_roundtrip(source.display) < 0 || !focus(0, 0)
        || wl_display_roundtrip(target.display) < 0
        || !target_state.offers || !target_state.offers->has_text
        || !transfer("initial selection", &target, &source, target_state.selection, &first, first.payload))
        goto cleanup;

    struct wl_data_offer *old_offer = target_state.selection;
    if (!focus(1, 0)
        || !transfer("same-client focus before dispatch", &target, &source, old_offer, &first, first.payload))
        goto cleanup;
    old_offer = target_state.selection;
    if (!focus(0, 1)
        || !transfer("same-client focus after temporary clear", &target, &source, old_offer, &first, first.payload))
        goto cleanup;
    old_offer = target_state.selection;
    if (!focus(2, 0)
        || !transfer("other-client focus invalidates old offer", &target, &source, old_offer, &first, ""))
        goto cleanup;
    if (!focus(0, 0) || wl_display_roundtrip(target.display) < 0
        || !transfer("return to client gets valid offer", &target, &source, target_state.selection, &first, first.payload))
        goto cleanup;

    old_offer = target_state.selection;
    struct zwlr_data_control_source_v1 *second_source = zwlr_data_control_manager_v1_create_data_source(control);
    zwlr_data_control_source_v1_add_listener(second_source, &source_listener, &second);
    zwlr_data_control_source_v1_offer(second_source, "text/plain");
    zwlr_data_control_device_v1_set_selection(source_device, second_source);
    if (wl_display_roundtrip(source.display) < 0 || first.cancelled != 1
        || !transfer("replacement invalidates old offer", &target, &source, old_offer, &second, "")
        || !transfer("replacement payload", &target, &source, target_state.selection, &second, second.payload))
        goto cleanup;
    old_offer = target_state.selection;
    zwlr_data_control_source_v1_destroy(second_source);
    if (wl_display_roundtrip(source.display) < 0
        || !transfer("source destruction invalidates old offer", &target, &source, old_offer, &second, "")
        || target_state.selection != NULL)
        goto cleanup;

    // Destroy peer_window and other_window before the popup drag test so they
    // do not overlap main_window's center when warping the pointer onto it.
    xdg_toplevel_client_destroy(&other_window);
    xdg_toplevel_client_destroy(&peer_window);
    if (wl_display_roundtrip(source.display) < 0
        || wl_display_roundtrip(target.display) < 0)
        goto cleanup;

    if (!test_drag_inside_grabbed_popup(&target, &target_seat, &main_window,
                                        manager, target_device, &target_state))
        goto cleanup;

    zwlr_data_control_source_v1_destroy(first_source);
    zwlr_data_control_device_v1_destroy(source_device);
    zwlr_data_control_manager_v1_destroy(control);
    wl_data_device_release(target_device);
    wl_data_device_manager_destroy(manager);
    result = 0;
cleanup:
    while (target_state.offers) {
        struct selection_offer *entry = target_state.offers;
        target_state.offers = entry->next;
        wl_data_offer_destroy(entry->proxy);
        free(entry);
    }
    xdg_toplevel_client_destroy(&other_window);
    xdg_toplevel_client_destroy(&peer_window);
    xdg_toplevel_client_destroy(&main_window);
    client_seat_destroy(&target_seat);
    client_seat_destroy(&source_seat);
    client_disconnect(&target);
    client_disconnect(&source);
    return result;
}
