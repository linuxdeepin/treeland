// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wlr_fwd.h>
#include <wglobal.h>
#include <wpixmanregion.h>
#include <wpointer.h>
#include <wresourcedestroylistener.h>
#include <wscoplistener.h>
#include <wlr_all.h>

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QSize>

#include <list>
#include <memory>
#include <optional>

QT_BEGIN_NAMESPACE
class QQuickItem;
QT_END_NAMESPACE

WAYLIB_SERVER_BEGIN_NAMESPACE

class WBufferRenderer;
class WSGViewport;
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
    void copy_frame(wlr_ext_image_copy_capture_frame_v1 *dst_frame);
    void renderShm(wlr_ext_image_copy_capture_frame_v1 *frame, wlr_buffer *buffer,
                   const WDamageRegion &bufferAgeDamage);
    void renderShmGpu(wlr_ext_image_copy_capture_frame_v1 *frame, wlr_buffer *buffer,
                      const WDamageRegion &bufferAgeDamage);
    bool beginRender(wlr_ext_image_copy_capture_frame_v1 *frame, wlr_buffer *buffer,
                     const WDamageRegion &bufferAgeDamage);
    void finishRender(wlr_ext_image_copy_capture_frame_v1 *frame,
                      const WDamageRegion &bufferAgeDamage);
    void enqueueFrame(wlr_ext_image_copy_capture_frame_v1 *frame);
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
    bool ensureCaptureBuffer(const QSize &pixelSize);
    void updateConstraints(const QSize &pixelSize);
    void handleResourceDestroy();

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
    std::optional<WResourceDestroyListener<WExtImageCaptureSourceV1Impl>> m_resourceDestroyListener;
    unsigned m_sessionCount = 0;
    QMetaObject::Connection m_renderEndConnection;
    QMetaObject::Connection m_frameConnection;

    QPointer<WBufferRenderer> m_renderer;
    // The capture renderer's damage/mapping state. An offscreen target has no
    // output behind it, so the source owns it (the renderer only borrows it).
    std::shared_ptr<WSGViewport> m_captureViewport;
    // The client buffer while beginRender()…endRender() runs; enqueueFrame()
    // moves it into the pending frame.
    WBufferUnlockPtr m_lockedCaptureBuffer;
    // Hardware-rendered backing buffer for SHM capture clients.
    WBufferDropPtr m_captureBuffer;
    WDamageRegion m_captureDamage{true};
    QByteArray m_readback;
    std::list<PendingFrame> m_pendingFrames;
};

WAYLIB_SERVER_END_NAMESPACE
