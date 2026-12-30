/*
 * Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
 *
 * A capture of an output contains the cursor if, and only if, the client asked
 * for it. That also has to hold on an output that has no plane for the cursor,
 * where the compositor paints the cursor into the frame.
 */

#define _GNU_SOURCE
#include "output-capture-cursor.h"
#include "client-connection.h"
#include "server-bridge-api.h"
#include "xdg-toplevel-client.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"

#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

enum { CURSOR = 0xff00ff, WINDOW = 0x00c000, CURSOR_PIXELS = 32 * 32 };

struct image {
	struct wl_shm *shm;
	struct wl_buffer *buffer;
	uint32_t *pixels;
	uint32_t width, height, stride, format;
	int constrained, ready, failed;
};

static int image_allocate(struct image *image) {
	const size_t size = (size_t)image->stride * image->height;
	const int fd = memfd_create("capture", MFD_CLOEXEC);
	if (fd < 0 || size == 0 || ftruncate(fd, (off_t)size) != 0)
		return 0;
	image->pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(image->shm, fd, (int32_t)size);
	image->buffer = wl_shm_pool_create_buffer(pool, 0, (int32_t)image->width,
		(int32_t)image->height, (int32_t)image->stride, image->format);
	wl_shm_pool_destroy(pool);
	close(fd);
	return image->pixels != MAP_FAILED;
}

static void image_release(struct image *image) {
	if (image->buffer)
		wl_buffer_destroy(image->buffer);
	if (image->pixels && image->pixels != MAP_FAILED)
		munmap(image->pixels, (size_t)image->stride * image->height);
	image->buffer = NULL;
	image->pixels = NULL;
}

static int image_count(const struct image *image, uint32_t rgb) {
	// The channel order does not matter for a symmetric magenta and a pure green
	int count = 0;
	for (uint32_t y = 0; y < image->height; ++y) {
		const uint32_t *row = image->pixels + (size_t)y * image->stride / 4;
		for (uint32_t x = 0; x < image->width; ++x)
			count += (row[x] & 0xffffff) == rgb;
	}
	return count;
}

// Where place_cursor() put the cursor last
static int cursor_x, cursor_y;

// Whether the cursor of the image is complete and where it is now.
static int image_cursor_in_place(const struct image *image) {
	for (int y = cursor_y; y < cursor_y + 32; ++y) {
		const uint32_t *row = image->pixels + (size_t)y * image->stride / 4;
		for (int x = cursor_x; x < cursor_x + 32; ++x) {
			if ((row[x] & 0xffffff) != CURSOR)
				return 0;
		}
	}
	return 1;
}

static int wait_for(struct wl_display *display, const struct image *image, const int *flag) {
	while (!*flag && !image->failed) {
		if (wl_display_dispatch(display) < 0)
			return 0;
	}
	return !image->failed;
}

/* wlr-screencopy */

static void screencopy_buffer(void *data, struct zwlr_screencopy_frame_v1 *frame,
		uint32_t format, uint32_t width, uint32_t height, uint32_t stride) {
	(void)frame;
	struct image *image = data;
	image->format = format;
	image->width = width;
	image->height = height;
	image->stride = stride;
}

static void screencopy_flags(void *data, struct zwlr_screencopy_frame_v1 *frame, uint32_t flags) {
	(void)data;
	(void)frame;
	(void)flags;
}

static void screencopy_ready(void *data, struct zwlr_screencopy_frame_v1 *frame,
		uint32_t hi, uint32_t lo, uint32_t ns) {
	(void)frame;
	(void)hi;
	(void)lo;
	(void)ns;
	((struct image *)data)->ready = 1;
}

static void screencopy_failed(void *data, struct zwlr_screencopy_frame_v1 *frame) {
	(void)frame;
	((struct image *)data)->failed = 1;
}

static void screencopy_damage(void *data, struct zwlr_screencopy_frame_v1 *frame,
		uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
	(void)data;
	(void)frame;
	(void)x;
	(void)y;
	(void)width;
	(void)height;
}

static void screencopy_dmabuf(void *data, struct zwlr_screencopy_frame_v1 *frame,
		uint32_t format, uint32_t width, uint32_t height) {
	(void)data;
	(void)frame;
	(void)format;
	(void)width;
	(void)height;
}

static void screencopy_buffer_done(void *data, struct zwlr_screencopy_frame_v1 *frame) {
	(void)frame;
	((struct image *)data)->constrained = 1;
}

static const struct zwlr_screencopy_frame_v1_listener screencopy_events = {
	.buffer = screencopy_buffer, .flags = screencopy_flags, .ready = screencopy_ready,
	.failed = screencopy_failed, .damage = screencopy_damage,
	.linux_dmabuf = screencopy_dmabuf, .buffer_done = screencopy_buffer_done,
};

static int screencopy(struct wl_display *display, struct zwlr_screencopy_manager_v1 *manager,
		struct wl_output *output, int cursor, struct image *image) {
	struct zwlr_screencopy_frame_v1 *frame =
		zwlr_screencopy_manager_v1_capture_output(manager, cursor, output);
	zwlr_screencopy_frame_v1_add_listener(frame, &screencopy_events, image);
	int ok = wait_for(display, image, &image->constrained) && image_allocate(image);
	if (ok) {
		zwlr_screencopy_frame_v1_copy(frame, image->buffer);
		ok = wait_for(display, image, &image->ready);
	}
	zwlr_screencopy_frame_v1_destroy(frame);
	return ok;
}

/* ext-image-copy-capture */

static void session_buffer_size(void *data, struct ext_image_copy_capture_session_v1 *session,
		uint32_t width, uint32_t height) {
	(void)session;
	struct image *image = data;
	image->width = width;
	image->height = height;
	image->stride = width * 4;
}

static void session_shm_format(void *data, struct ext_image_copy_capture_session_v1 *session,
		uint32_t format) {
	(void)session;
	((struct image *)data)->format = format;
}

static void session_dmabuf_device(void *data, struct ext_image_copy_capture_session_v1 *session,
		struct wl_array *device) {
	(void)data;
	(void)session;
	(void)device;
}

static void session_dmabuf_format(void *data, struct ext_image_copy_capture_session_v1 *session,
		uint32_t format, struct wl_array *modifiers) {
	(void)data;
	(void)session;
	(void)format;
	(void)modifiers;
}

static void session_done(void *data, struct ext_image_copy_capture_session_v1 *session) {
	(void)session;
	((struct image *)data)->constrained = 1;
}

static void session_stopped(void *data, struct ext_image_copy_capture_session_v1 *session) {
	(void)session;
	((struct image *)data)->failed = 1;
}

static const struct ext_image_copy_capture_session_v1_listener session_events = {
	.buffer_size = session_buffer_size, .shm_format = session_shm_format,
	.dmabuf_device = session_dmabuf_device, .dmabuf_format = session_dmabuf_format,
	.done = session_done, .stopped = session_stopped,
};

static void frame_transform(void *data, struct ext_image_copy_capture_frame_v1 *frame,
		uint32_t transform) {
	(void)data;
	(void)frame;
	(void)transform;
}

static void frame_damage(void *data, struct ext_image_copy_capture_frame_v1 *frame,
		int32_t x, int32_t y, int32_t width, int32_t height) {
	(void)data;
	(void)frame;
	(void)x;
	(void)y;
	(void)width;
	(void)height;
}

static void frame_time(void *data, struct ext_image_copy_capture_frame_v1 *frame,
		uint32_t hi, uint32_t lo, uint32_t ns) {
	(void)data;
	(void)frame;
	(void)hi;
	(void)lo;
	(void)ns;
}

static void frame_ready(void *data, struct ext_image_copy_capture_frame_v1 *frame) {
	(void)frame;
	((struct image *)data)->ready = 1;
}

static void frame_failed(void *data, struct ext_image_copy_capture_frame_v1 *frame,
		uint32_t reason) {
	(void)frame;
	TEST_LOG("frame failed: %u\n", reason);
	((struct image *)data)->failed = 1;
}

static const struct ext_image_copy_capture_frame_v1_listener frame_events = {
	.transform = frame_transform, .damage = frame_damage, .presentation_time = frame_time,
	.ready = frame_ready, .failed = frame_failed,
};

static struct ext_image_copy_capture_session_v1 *session_create(
		struct ext_image_copy_capture_manager_v1 *manager,
		struct ext_image_capture_source_v1 *source, int cursor, struct image *image) {
	struct ext_image_copy_capture_session_v1 *session =
		ext_image_copy_capture_manager_v1_create_session(manager, source,
			cursor ? EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS : 0);
	ext_image_copy_capture_session_v1_add_listener(session, &session_events, image);
	return session;
}

static int session_capture(struct wl_display *display,
		struct ext_image_copy_capture_session_v1 *session, struct image *image) {
	if (!wait_for(display, image, &image->constrained))
		return 0;
	image_release(image);
	if (!image_allocate(image))
		return 0;
	image->ready = 0;
	struct ext_image_copy_capture_frame_v1 *frame =
		ext_image_copy_capture_session_v1_create_frame(session);
	ext_image_copy_capture_frame_v1_add_listener(frame, &frame_events, image);
	ext_image_copy_capture_frame_v1_attach_buffer(frame, image->buffer);
	ext_image_copy_capture_frame_v1_damage_buffer(frame, 0, 0,
		(int32_t)image->width, (int32_t)image->height);
	ext_image_copy_capture_frame_v1_capture(frame);
	const int ok = wait_for(display, image, &image->ready);
	ext_image_copy_capture_frame_v1_destroy(frame);
	return ok;
}

/* checks */

static int check_image(const char *what, const struct image *image, int cursor, int window) {
	const int cursor_pixels = image_count(image, CURSOR);
	const int window_pixels = image_count(image, WINDOW);
	TEST_LOG("%s: %d cursor pixels, %d window pixels\n", what, cursor_pixels, window_pixels);
	if (cursor_pixels != (cursor ? CURSOR_PIXELS : 0)) {
		TEST_ERROR("%s: %d cursor pixels, the client asked for a capture %s cursors\n",
			what, cursor_pixels, cursor ? "with" : "without");
		return 0;
	}
	if (cursor && !image_cursor_in_place(image)) {
		TEST_ERROR("%s: the cursor is not at %d,%d\n", what, cursor_x, cursor_y);
		return 0;
	}
	// The frame without the cursor must not be older than the committed one.
	if (window && window_pixels == 0) {
		TEST_ERROR("%s: the window is missing\n", what);
		return 0;
	}
	return 1;
}

static int place_cursor(struct wl_display *display, int x, int y, int software) {
	struct capture_cursor_state state = { .x = x, .y = y, .software = software };
	if (!invoke_on_server_thread(capture_cursor_place, &state) || !state.valid) {
		TEST_ERROR("the cursor could not be placed\n");
		return 0;
	}
	cursor_x = x;
	cursor_y = y;
	// Let the output settle on a frame with the cursor at its new position.
	usleep(300000);
	return wl_display_roundtrip(display) >= 0;
}

struct context {
	struct wl_display *display;
	struct wl_shm *shm;
	struct wl_output *output;
	struct zwlr_screencopy_manager_v1 *screencopy;
	struct ext_image_copy_capture_manager_v1 *copy;
	struct ext_image_capture_source_v1 *source;
};

// One capture at a time, through both protocols.
static int check_single(struct context *c, int window) {
	int ok = 1;
	for (int cursor = 0; ok && cursor < 2; ++cursor) {
		struct image image = { .shm = c->shm };
		ok = screencopy(c->display, c->screencopy, c->output, cursor, &image);
		if (!ok)
			TEST_ERROR("screencopy failed\n");
		else
			ok = check_image("screencopy", &image, cursor, window);
		image_release(&image);
		if (!ok)
			break;

		struct image frame = { .shm = c->shm };
		struct ext_image_copy_capture_session_v1 *session =
			session_create(c->copy, c->source, cursor, &frame);
		ok = session_capture(c->display, session, &frame);
		if (!ok)
			TEST_ERROR("image copy capture failed\n");
		else
			ok = check_image("image copy capture", &frame, cursor, window);
		ext_image_copy_capture_session_v1_destroy(session);
		image_release(&frame);
	}
	return ok;
}

// Two sessions on the same output. The one started first must not decide for
// the other one, and both have to follow a cursor that moves.
static int check_pair(struct context *c, int first_with_cursor, int software) {
	struct image images[2] = { { .shm = c->shm }, { .shm = c->shm } };
	struct ext_image_copy_capture_session_v1 *sessions[2];
	for (int i = 0; i < 2; ++i)
		sessions[i] = session_create(c->copy, c->source, first_with_cursor ^ i, &images[i]);
	int ok = 1;
	for (int step = 0; ok && step < 3; ++step) {
		ok = place_cursor(c->display, 900 + 150 * step, 700 - 100 * step, software);
		for (int i = 0; ok && i < 2; ++i) {
			ok = session_capture(c->display, sessions[i], &images[i]);
			if (!ok)
				TEST_ERROR("capture %d of two failed\n", i);
			else
				ok = check_image(i ? "second session" : "first session", &images[i],
					first_with_cursor ^ i, 1);
		}
	}
	// Without a session with cursors the output may use its cursor plane again.
	const int with_cursor = first_with_cursor ? 0 : 1;
	ext_image_copy_capture_session_v1_destroy(sessions[with_cursor]);
	struct capture_cursor_state state = { 0 };
	if (ok && (wl_display_roundtrip(c->display) < 0
			|| !invoke_on_server_thread(capture_cursor_count_locks, &state)
			|| !state.valid || state.locks != software)) {
		TEST_ERROR("%d locks on software cursors after the session with cursors, expected %d\n",
			state.locks, software);
		ok = 0;
	}
	ext_image_copy_capture_session_v1_destroy(sessions[!with_cursor]);
	for (int i = 0; i < 2; ++i)
		image_release(&images[i]);
	return ok;
}

int protocol_test_run(const char *socket_name) {
	struct client_connection conn;
	if (!client_connect(&conn, socket_name)) {
		TEST_ERROR("connect failed\n");
		return 1;
	}
	struct ext_output_image_capture_source_manager_v1 *sources = client_bind(&conn,
		ext_output_image_capture_source_manager_v1_interface.name,
		&ext_output_image_capture_source_manager_v1_interface, 1);
	struct context c = {
		.display = conn.display,
		.shm = client_bind(&conn, wl_shm_interface.name, &wl_shm_interface, 1),
		.output = client_bind_last(&conn, wl_output_interface.name, &wl_output_interface, 1),
		.screencopy = client_bind(&conn, zwlr_screencopy_manager_v1_interface.name,
			&zwlr_screencopy_manager_v1_interface, 3),
		.copy = client_bind(&conn, ext_image_copy_capture_manager_v1_interface.name,
			&ext_image_copy_capture_manager_v1_interface, 1),
	};
	if (!sources || !c.shm || !c.output || !c.screencopy || !c.copy) {
		TEST_ERROR("a global is missing\n");
		client_disconnect(&conn);
		return 1;
	}
	c.source = ext_output_image_capture_source_manager_v1_create_source(sources, c.output);

	struct xdg_toplevel_client window = { 0 };
	int ok = place_cursor(c.display, 200, 150, 1) && check_single(&c, 0);
	if (ok) {
		ok = xdg_toplevel_client_create_with_solid_buffer(&conn, &window, 300, 200,
			0xff000000 | WINDOW);
		if (!ok)
			TEST_ERROR("the window could not be mapped\n");
		usleep(500000);
	}
	ok = ok && place_cursor(c.display, 1500, 800, 1) && check_single(&c, 1);
	// The later sessions reuse the constraints of an output without changes.
	for (int software = 1; ok && software >= 0; --software) {
		ok = place_cursor(c.display, 1500, 800, software) && check_single(&c, 1)
			&& check_pair(&c, 0, software) && check_pair(&c, 1, software);
		if (!ok)
			TEST_ERROR("failed %s a cursor plane\n", software ? "without" : "with");
	}

	if (window.surface)
		xdg_toplevel_client_destroy(&window);
	ext_image_capture_source_v1_destroy(c.source);
	ext_output_image_capture_source_manager_v1_destroy(sources);
	ext_image_copy_capture_manager_v1_destroy(c.copy);
	zwlr_screencopy_manager_v1_destroy(c.screencopy);
	wl_output_destroy(c.output);
	wl_shm_destroy(c.shm);
	client_disconnect(&conn);
	return !ok;
}
