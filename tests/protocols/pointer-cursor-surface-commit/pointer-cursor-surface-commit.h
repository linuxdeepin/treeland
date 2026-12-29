/*
 * Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
 */
#ifndef POINTER_CURSOR_SURFACE_COMMIT_TEST_H
#define POINTER_CURSOR_SURFACE_COMMIT_TEST_H

#ifdef __cplusplus
extern "C" {
#endif

/* State of the compositor, read on its thread. */
struct cursor_commit_state {
	int valid; /* a mapped XdgToplevel was found */
	int x; /* the middle of its surface */
	int y;
	int outside_x; /* a point of the output without a surface */
	int outside_y;
	int shows_client_cursor; /* the cursor item displays the client's surface */
};

/*
 * One pass of the race. The compositor thread moves the pointer off the
 * surface, calls send_commit() and dispatches the client's requests before it
 * returns to its event loop. The client thread is blocked meanwhile, so
 * send_commit() can use the client's connection.
 */
struct cursor_commit_race {
	int outside_x;
	int outside_y;
	void (*send_commit)(void *data);
	void *data;
	int had_client_cursor; /* the item displayed the surface before the move */
	int left_client_cursor; /* the move made the compositor show its own cursor */
	int committed; /* the commit reached the surface before the item was deleted */
};

/* Defined in setup.cpp, for invoke_on_server_thread(). */
void cursor_commit_read_state(void *data);
void cursor_commit_warp_outside(void *data);
void cursor_commit_warp_inside(void *data);
void cursor_commit_run_race(void *data);

#ifdef __cplusplus
}
#endif

#endif /* POINTER_CURSOR_SURFACE_COMMIT_TEST_H */
