// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "client-connection.h"
#include "server-bridge-api.h"
#include "xdg-toplevel-client.h"
#include "treeland-wallpaper-desktop-v1.h"
#include "treeland-wallpaper-manager-unstable-v1-client-protocol.h"
#include "treeland-wallpaper-shell-unstable-v1-client-protocol.h"

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

extern void wallpaper_desktop_read_state(void *data);

static const char wallpaper_source[] = "/tmp/treeland-protocol-wallpaper-red";

struct wallpaper_client {
    struct client_connection connection;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_output *output;
    struct treeland_wallpaper_manager_v1 *manager;
    struct treeland_wallpaper_shell_v1 *shell;
    struct treeland_wallpaper_v1 *wallpaper;
    struct treeland_wallpaper_surface_v1 *wallpaper_surface;
    struct wl_surface *surface;
    struct wl_buffer *buffer;
    void *buffer_data;
    size_t buffer_size;
};

static int create_red_buffer(struct wallpaper_client *client)
{
    enum { width = 64, height = 64, stride = width * 4 };
    const size_t size = (size_t)stride * height;
    char name[64];
    snprintf(name, sizeof(name), "/treeland_wallpaper_%d", (int)getpid());
    const int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return 0;
    shm_unlink(name);
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return 0;
    }
    client->buffer_data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (client->buffer_data == MAP_FAILED) {
        client->buffer_data = NULL;
        close(fd);
        return 0;
    }
    for (size_t i = 0; i < size / sizeof(uint32_t); ++i)
        ((uint32_t *)client->buffer_data)[i] = 0xffff0000u;

    struct wl_shm_pool *pool = wl_shm_create_pool(client->shm, fd, (int)size);
    close(fd);
    if (!pool)
        return 0;
    client->buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride,
                                               WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    if (!client->buffer)
        return 0;
    client->buffer_size = size;
    return 1;
}

static void cleanup(struct wallpaper_client *client)
{
    if (client->wallpaper_surface)
        treeland_wallpaper_surface_v1_destroy(client->wallpaper_surface);
    if (client->wallpaper)
        treeland_wallpaper_v1_destroy(client->wallpaper);
    if (client->shell)
        treeland_wallpaper_shell_v1_destroy(client->shell);
    if (client->manager)
        treeland_wallpaper_manager_v1_destroy(client->manager);
    if (client->buffer)
        wl_buffer_destroy(client->buffer);
    if (client->surface)
        wl_surface_destroy(client->surface);
    if (client->buffer_data)
        munmap(client->buffer_data, client->buffer_size);
    client_disconnect(&client->connection);
}

static void on_play(void *data, struct treeland_wallpaper_surface_v1 *surface)
{
    (void)surface;
    *(int *)data = 1;
}

static void on_pause(void *data, struct treeland_wallpaper_surface_v1 *surface)
{
    (void)surface;
    *(int *)data = 0;
}

static const struct treeland_wallpaper_surface_v1_listener playback = {
    .play = on_play,
    .pause = on_pause,
};

struct shader_status {
    char source[512];
    const char *requested;
    int result;
};

static void shader_failed(void *data, struct treeland_wallpaper_v1 *wallpaper,
                          const char *source, uint32_t error)
{
    (void)wallpaper;
    struct shader_status *status = data;
    if (status->requested && strcmp(source, status->requested) == 0)
        status->result = error == TREELAND_WALLPAPER_V1_ERROR_INVALID_SOURCE ? -1 : -2;
}

static void shader_changed(void *data, struct treeland_wallpaper_v1 *wallpaper,
                           uint32_t role, uint32_t type, const char *source)
{
    (void)wallpaper;
    if (!(role & TREELAND_WALLPAPER_V1_WALLPAPER_ROLE_DESKTOP))
        return;
    struct shader_status *status = data;
    snprintf(status->source, sizeof(status->source), "%s", source);
    if (status->requested && strcmp(source, status->requested) == 0
        && type == TREELAND_WALLPAPER_V1_WALLPAPER_SOURCE_TYPE_SHADER)
        status->result = 1;
}

static const struct treeland_wallpaper_v1_listener shader_events = {
    .failed = shader_failed,
    .changed = shader_changed,
};

static int current_source(struct client_connection *connection,
                          struct treeland_wallpaper_manager_v1 *manager, struct wl_output *output,
                          struct shader_status *status)
{
    struct treeland_wallpaper_v1 *wallpaper = treeland_wallpaper_manager_v1_get_treeland_wallpaper(
        manager, output, NULL);
    treeland_wallpaper_v1_add_listener(wallpaper, &shader_events, status);
    const int ok = wl_display_roundtrip(connection->display) >= 0 && status->source[0];
    treeland_wallpaper_v1_destroy(wallpaper);
    return ok;
}

static int request_shader(struct client_connection *connection, struct treeland_wallpaper_v1 *wallpaper,
                          struct shader_status *status, const char *path, int expected)
{
    status->requested = path;
    status->result = 0;
    treeland_wallpaper_v1_set_shader_source(wallpaper, path, TREELAND_WALLPAPER_V1_WALLPAPER_ROLE_DESKTOP);
    if (wl_display_roundtrip(connection->display) < 0)
        return 0;
    struct pollfd fd = { .fd = wl_display_get_fd(connection->display), .events = POLLIN };
    while (!status->result && poll(&fd, 1, 3000) == 1) {
        if (wl_display_dispatch(connection->display) < 0)
            return 0;
    }
    return status->result == expected;
}

static int write_manifest(const char *path, const char *content)
{
    const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return 0;
    FILE *file = fdopen(fd, "w");
    if (!file) {
        close(fd);
        return 0;
    }
    const int written = fputs(content, file);
    return fclose(file) == 0 && written >= 0;
}

static int test_shader_apply(void)
{
    struct wallpaper_shader_socket socket = { 0 };
    struct client_connection connection = { 0 };
    struct shader_status status = { 0 }, readback = { 0 };
    struct treeland_wallpaper_manager_v1 *manager = NULL;
    struct treeland_wallpaper_v1 *wallpaper = NULL;
    char dir[] = "/tmp/treeland-wallpaper-package-XXXXXX";
    char valid[sizeof(dir) + 16], invalid[sizeof(dir) + 16];
    int ok = 0;
    if (!TEST_CHECK(mkdtemp(dir)))
        return 0;
    snprintf(valid, sizeof(valid), "%s/valid.json", dir);
    snprintf(invalid, sizeof(invalid), "%s/invalid.json", dir);
    if (!TEST_CHECK(write_manifest(valid, "{\"version\":1,\"layers\":[{\"type\":\"color\",\"color\":\"#223355\"}]}"))
        || !TEST_CHECK(write_manifest(invalid, "{\"version\":1,\"layers\":[{\"type\":\"image\",\"source\":\"missing.png\"}]}"))
        || !TEST_CHECK(invoke_on_server_thread(wallpaper_desktop_start_factory, &socket))
        || !TEST_CHECK(socket.name[0] && client_connect(&connection, socket.name)))
        goto done;

    manager = client_bind(&connection, "treeland_wallpaper_manager_v1", &treeland_wallpaper_manager_v1_interface, 2);
    struct wl_output *output = client_bind(&connection, "wl_output", &wl_output_interface, 1);
    if (!TEST_CHECK(manager && output))
        goto done;
    wallpaper = treeland_wallpaper_manager_v1_get_treeland_wallpaper(manager, output, NULL);
    treeland_wallpaper_v1_add_listener(wallpaper, &shader_events, &status);
    ok = TEST_CHECK(request_shader(&connection, wallpaper, &status, valid, 1))
      && TEST_CHECK(request_shader(&connection, wallpaper, &status, invalid, -1))
      && TEST_CHECK(current_source(&connection, manager, output, &readback))
      && TEST_CHECK(strcmp(readback.source, valid) == 0);

done:
    if (wallpaper)
        treeland_wallpaper_v1_destroy(wallpaper);
    if (manager)
        treeland_wallpaper_manager_v1_destroy(manager);
    if (connection.display)
        client_disconnect(&connection);
    unlink(valid);
    unlink(invalid);
    rmdir(dir);
    return ok;
}

int protocol_test_run(const char *socket_name)
{
    struct wallpaper_client client = { 0 };
    struct xdg_toplevel_client app = { 0 };
    struct wallpaper_playback_options options = { 1, 0 };
    struct wallpaper_desktop_state state = { 0 };
    int result = 1;
    int playing = -1;
    const char *stage = "connect";

    if (!client_connect(&client.connection, socket_name))
        goto done;
    stage = "bind";
    client.compositor = client_bind(&client.connection, "wl_compositor",
                                           &wl_compositor_interface, 1);
    client.shm = client_bind(&client.connection, "wl_shm", &wl_shm_interface, 1);
    client.output = client_bind(&client.connection, "wl_output", &wl_output_interface, 1);
    client.manager = client_bind(&client.connection, "treeland_wallpaper_manager_v1",
                                        &treeland_wallpaper_manager_v1_interface, 1);
    client.shell = client_bind(&client.connection, "treeland_wallpaper_shell_v1",
                                      &treeland_wallpaper_shell_v1_interface, 1);
    if (!client.compositor || !client.shm || !client.output || !client.manager || !client.shell)
        goto done;

    stage = "create-surface-buffer";
    client.surface = wl_compositor_create_surface(client.compositor);
    if (!client.surface || !create_red_buffer(&client))
        goto done;

    stage = "manager-wallpaper";
    client.wallpaper = treeland_wallpaper_manager_v1_get_treeland_wallpaper(
        client.manager, client.output, client.surface);
    if (!client.wallpaper)
        goto done;
    treeland_wallpaper_v1_set_image_source(
        client.wallpaper, wallpaper_source, TREELAND_WALLPAPER_V1_WALLPAPER_ROLE_DESKTOP);

    stage = "shell-wallpaper";
    client.wallpaper_surface = treeland_wallpaper_shell_v1_get_treeland_wallpaper_surface(
        client.shell, client.surface, wallpaper_source);
    if (!client.wallpaper_surface)
        goto done;
    wl_surface_attach(client.surface, client.buffer, 0, 0);
    // wl_compositor is intentionally bound at v1, so the wl_surface is also
    // v1. damage_buffer is since v4; use the v1 damage request instead.
    wl_surface_damage(client.surface, 0, 0, 64, 64);
    wl_surface_commit(client.surface);
    treeland_wallpaper_surface_v1_ready(client.wallpaper_surface);

    // Wayland roundtrip is the ordering barrier for manager configuration and
    // wallpaper-shell registration. Mapping remains the responsibility of the
    // production wallpaper owner, not this role-less client surface.
    stage = "roundtrip-or-server-state";
    if (wl_display_roundtrip(client.connection.display) < 0
        || !invoke_on_server_thread(wallpaper_desktop_read_state, &state))
        goto done;

    stage = "production-wallpaper-result";
    if (state.shell_surface_registered && state.manager_reference_matched
        && state.output_matched && state.manager_configured) {
        stage = "desktop-video-paused-after-ready";
        const char *video = "/tmp/treeland-protocol-wallpaper-video";
        treeland_wallpaper_surface_v1_destroy(client.wallpaper_surface);
        treeland_wallpaper_v1_set_video_source(
            client.wallpaper, video, TREELAND_WALLPAPER_V1_WALLPAPER_ROLE_DESKTOP);
        client.wallpaper_surface = treeland_wallpaper_shell_v1_get_treeland_wallpaper_surface(
            client.shell, client.surface, video);
        if (!client.wallpaper_surface)
            goto done;
        treeland_wallpaper_surface_v1_add_listener(client.wallpaper_surface, &playback, &playing);
        treeland_wallpaper_surface_v1_ready(client.wallpaper_surface);
        struct wl_display *display = client.connection.display;
        if (wl_display_roundtrip(display) < 0 || playing != 0)
            goto done;

        stage = "enable-continuous-playback";
        if (!invoke_on_server_thread(wallpaper_desktop_set_playback, &options)
            || wl_display_roundtrip(display) < 0 || playing != 1)
            goto done;
        stage = "maximize-without-auto-pause";
        if (!xdg_toplevel_client_create_pending(&client.connection, &app))
            goto done;
        xdg_toplevel_set_maximized(app.toplevel);
        if (!xdg_toplevel_client_complete_map(&client.connection, &app) || playing != 1)
            goto done;

        stage = "enable-auto-pause-while-maximized";
        options.pause_on_maximized = 1;
        if (!invoke_on_server_thread(wallpaper_desktop_set_playback, &options)
            || wl_display_roundtrip(display) < 0 || playing != 0)
            goto done;
        stage = "uncovered-workspace-resumes";
        int workspace = 1;
        if (!invoke_on_server_thread(wallpaper_desktop_switch_workspace, &workspace)
            || wl_display_roundtrip(display) < 0 || playing != 1)
            goto done;
        stage = "return-to-covered-workspace";
        workspace = 0;
        if (!invoke_on_server_thread(wallpaper_desktop_switch_workspace, &workspace)
            || wl_display_roundtrip(display) < 0 || playing != 0)
            goto done;
        stage = "restore-resumes";
        xdg_toplevel_unset_maximized(app.toplevel);
        if (wl_display_roundtrip(display) < 0 || playing != 1)
            goto done;
        stage = "maximize-pauses";
        xdg_toplevel_set_maximized(app.toplevel);
        if (wl_display_roundtrip(display) < 0 || playing != 0)
            goto done;
        stage = "minimize-resumes";
        xdg_toplevel_set_minimized(app.toplevel);
        if (wl_display_roundtrip(display) < 0 || playing != 1)
            goto done;
        stage = "disable-continuous-playback";
        options.always_play = 0;
        if (invoke_on_server_thread(wallpaper_desktop_set_playback, &options)
            && wl_display_roundtrip(display) >= 0 && playing == 0) {
            stage = "shader-first-frame-and-rejected-replacement";
            result = !test_shader_apply();
        }
    }

done:
    if (result != 0) {
        TEST_ERROR(
                "wallpaper desktop failed at %s: shell=(registered=%d) "
                "manager=(reference=%d output=%d configured=%d) "
                "\n",
                stage,
                state.shell_surface_registered,
                state.manager_reference_matched,
                state.output_matched,
                state.manager_configured);
    }
    xdg_toplevel_client_destroy(&app);
    cleanup(&client);
    return result;
}
