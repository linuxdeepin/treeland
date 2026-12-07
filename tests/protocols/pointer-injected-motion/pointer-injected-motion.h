/*
 * Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
 */
#ifndef POINTER_INJECTED_MOTION_TEST_H
#define POINTER_INJECTED_MOTION_TEST_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Where to park the cursor, computed on the compositor thread from the real
 * mapped SurfaceWrapper: (x, y) is the middle of the client's surface, and
 * (outside_x, outside_y) is a point of the output with no surface under it.
 */
struct pointer_injected_motion_geometry {
	int valid; /* a mapped XdgToplevel SurfaceWrapper was captured */
	int x;
	int y;
	int x2; /* a second point inside the surface, so the client sees a real move */
	int y2;
	int width;
	int height;
	int outside_x;
	int outside_y;
	int probe_x; /* a point of the output covered by the compositor QML probe item */
	int probe_y;
};

/* Hover counters of a plain compositor QML item: the injected motion has to
 * reach compositor QML hover, not only the clients. */
struct pointer_injected_motion_hover {
	int enter;
	int move;
	int leave;
};

struct pointer_injected_motion_warp {
	int x;
	int y;
};

/* Defined in setup.cpp; both run on the compositor thread through
 * invoke_on_server_thread().  The warp goes through the production entry point
 * WaylandServer::setCursorPosition(), the same one treeland-debug's
 * move-cursor/event motion commands call. */
void pointer_injected_motion_read_geometry(void *data);
void pointer_injected_motion_warp(void *data);
void pointer_injected_motion_read_hover(void *data);
/* Warps the cursor in and out of the surface `count` times, on the compositor
 * thread, as fast as the caller can (no protocol round trip in between). */
void pointer_injected_motion_burst(void *data);

#ifdef __cplusplus
}
#endif

#endif /* POINTER_INJECTED_MOTION_TEST_H */
