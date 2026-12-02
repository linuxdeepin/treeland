// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wlr_fwd.h>
#include <wglobal.h>
#include <wpointer.h>
#include <wscoplistener.h>
#include <wlr_all.h>

#include <QObject>
#include <QPointer>
#include <QSize>

#include <list>
#include <optional>

QT_BEGIN_NAMESPACE
class QQuickItem;
QT_END_NAMESPACE

WAYLIB_SERVER_BEGIN_NAMESPACE

class WBufferRenderer;
class WOutput;
class WOutputRenderWindow;

class WAYLIB_SERVER_EXPORT WExtImageCaptureSourceV1Impl : public QObject
{
    Q_OBJECT
public:
    ~WExtImageCaptureSourceV1Impl() override;

    bool accept(wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request *request);

protected:
    explicit WExtImageCaptureSourceV1Impl(QQuickItem *sourceItem, WOutput *output);
    void setOutput(WOutput *output);

    // The capture source owns the returned item until the last session ends.
    virtual QQuickItem *createRenderRoot(QQuickItem *parent) = 0;

private:
    static const struct wlr_ext_image_capture_source_v1_interface impl;
    void start(bool with_cursors);
    void releaseRendering();
    void schedule_frame(bool schedule_frame);
    void copy_frame(wlr_ext_image_copy_capture_frame_v1 *dst_frame,
                    wlr_ext_image_capture_source_v1_frame_event *frame_event);
    wlr_ext_image_capture_source_v1_cursor *get_pointer_cursor(wlr_seat *seat);
    static void start(struct wlr_ext_image_capture_source_v1 *source, bool with_cursors);
    static void stop(struct wlr_ext_image_capture_source_v1 *source);
    static void request_frame(struct wlr_ext_image_capture_source_v1 *source, bool schedule_frame);
    static void copy_frame(struct wlr_ext_image_capture_source_v1 *source,
                           wlr_ext_image_copy_capture_frame_v1 *dst_frame,
                           wlr_ext_image_capture_source_v1_frame_event *frame_event);
    static wlr_ext_image_capture_source_v1_cursor *get_pointer_cursor(
        struct wlr_ext_image_capture_source_v1 *source, struct wlr_seat *seat);

private Q_SLOTS:
    void handleOutputDestroy();
    void renderFrame();
    void handleRenderEnd();

private:
    bool configureFormats();
    void updateConstraints(const QSize &pixelSize);

    class ResourceListener
    {
    public:
        ResourceListener(wl_resource *resource, WExtImageCaptureSourceV1Impl *owner);
        ~ResourceListener();

        ResourceListener(const ResourceListener &) = delete;
        ResourceListener &operator=(const ResourceListener &) = delete;

    private:
        static void handleDestroy(wl_listener *listener, void *data);

        wl_listener m_listener{};
        WExtImageCaptureSourceV1Impl *const m_owner;
    };

    struct PendingFrame {
        void invalidate()
        {
            destroyListener.disconnect();
            frame = nullptr;
        }

        wlr_ext_image_copy_capture_frame_v1 *frame = nullptr;
        WBufferUnlockPtr buffer;
        WScopedListener destroyListener;
    };

    wlr_ext_image_capture_source_v1 source;

    QPointer<QQuickItem> m_sourceItem;
    QPointer<QQuickItem> m_renderRoot;
    QPointer<WOutputRenderWindow> m_renderWindow;
    QPointer<WOutput> m_output;
    std::optional<ResourceListener> m_resourceListener;
    unsigned m_sessionCount = 0;
    QMetaObject::Connection m_renderEndConnection;
    QMetaObject::Connection m_frameConnection;

    QPointer<WBufferRenderer> m_renderer;
    std::list<PendingFrame> m_pendingFrames;
    QSize m_constraintSize;
};

WAYLIB_SERVER_END_NAMESPACE
