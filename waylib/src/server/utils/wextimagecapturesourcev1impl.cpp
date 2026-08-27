// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wextimagecapturesourcev1impl.h"
#include "wbufferrenderer_p.h"
#include "woutputrenderwindow.h"
#include "woutput.h"
#include "wqmlhelper_p.h"
#include "wtools.h"
#include "wayliblogging.h"

#include <wlr_all.h>

#include <QQuickItem>
#include <QQuickWindow>

#include <algorithm>

extern "C" {
#include <pixman.h>
#include <drm_fourcc.h>
#include <stdlib.h>
#include <sys/stat.h>
}

WAYLIB_SERVER_BEGIN_NAMESPACE

// The wlr_ext_image_capture_source_v1 has no data field and
// WExtImageCaptureSourceV1Impl is not standard-layout (QObject base), so a
// container_of lookup is not possible; use a registry instead.
static QHash<wlr_ext_image_capture_source_v1 *, WExtImageCaptureSourceV1Impl *> s_captureSourceMap;

const struct wlr_ext_image_capture_source_v1_interface WExtImageCaptureSourceV1Impl::impl = {
    .start = WExtImageCaptureSourceV1Impl::start,
    .stop = WExtImageCaptureSourceV1Impl::stop,
    .request_frame = WExtImageCaptureSourceV1Impl::request_frame,
    .copy_frame = WExtImageCaptureSourceV1Impl::copy_frame,
    .get_pointer_cursor = WExtImageCaptureSourceV1Impl::get_pointer_cursor,
};

void WExtImageCaptureSourceV1Impl::handleResourceDestroy()
{
    m_resourceDestroyListener.reset();
    // Existing sessions may outlive the source resource that created them.
    if (m_sessionCount == 0)
        deleteLater();
}

WExtImageCaptureSourceV1Impl::WExtImageCaptureSourceV1Impl(QQuickItem *sourceItem, WOutput *output)
    : QObject(sourceItem)
    , m_sourceItem(sourceItem)
    , m_output(output)
{
    Q_ASSERT(m_sourceItem);
    Q_ASSERT(output);
    connect(output, &WOutput::beforeDestroy, this, &WExtImageCaptureSourceV1Impl::handleOutputDestroy);

    // Initialize wlr_ext_image_capture_source_v1
    wlr_ext_image_capture_source_v1_init(&source, &impl);
    s_captureSourceMap.insert(&source, this);
}

void WExtImageCaptureSourceV1Impl::setOutput(WOutput *output)
{
    if (!m_output || !output || m_output == output)
        return;

    disconnect(m_output.data(), &WOutput::beforeDestroy,
               this, &WExtImageCaptureSourceV1Impl::handleOutputDestroy);
    m_output = output;
    connect(output, &WOutput::beforeDestroy, this, &WExtImageCaptureSourceV1Impl::handleOutputDestroy);

    if (m_renderer) {
        m_renderer->setOutput(output);
        wlr_output_update_needs_frame(output->handle());
    }
}

bool WExtImageCaptureSourceV1Impl::accept(wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request *request)
{
    const auto *window = qobject_cast<WOutputRenderWindow *>(m_sourceItem->window());
    const qreal devicePixelRatio = window ? window->effectiveDevicePixelRatio() : 1.0;
    const QSize pixelSize = (m_sourceItem->size() * devicePixelRatio).toSize();
    const bool ready = window && !pixelSize.isEmpty() && configureFormats();
    if (ready)
        updateConstraints(pixelSize);

    if (!wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(request, ready ? &source : nullptr) || !ready)
        return false;

    auto *resource = wl_client_get_object(request->client, request->new_id);
    Q_ASSERT(resource);
    m_resourceDestroyListener.emplace(resource, this, &WExtImageCaptureSourceV1Impl::handleResourceDestroy);
    return true;
}

WExtImageCaptureSourceV1Impl::~WExtImageCaptureSourceV1Impl()
{
    m_output.clear();
    m_resourceDestroyListener.reset();
    releaseRendering();
    wlr_ext_image_capture_source_v1_finish(&source);
    s_captureSourceMap.remove(&source);
}

void WExtImageCaptureSourceV1Impl::handleOutputDestroy()
{
    m_output.clear();
    releaseRendering();
    deleteLater();
}

void WExtImageCaptureSourceV1Impl::start(struct wlr_ext_image_capture_source_v1 *source, bool with_cursors)
{
    auto *self = s_captureSourceMap.value(source);
    Q_ASSERT(self);
    self->start(with_cursors);
}

void WExtImageCaptureSourceV1Impl::start(bool with_cursors)
{
    if (++m_sessionCount != 1 || !m_output)
        return;

    // TODO: Implement cursor capture if needed
    qCDebug(lcWlImageCapture) << "WExtImageCaptureSourceV1Impl::start() with_cursors:" << with_cursors;

    // TODO: Optimize multiple clients capturing the same window
    // Currently each client creates its own WExtImageCaptureSourceV1Impl instance,
    // which means multiple render listeners for the same surface. Consider implementing
    // a manager to share render events among multiple capture sources.

    if (!m_sourceItem) {
        qCWarning(lcWlImageCapture) << "No source item available for capture";
        deleteLater();
        return;
    }

    m_renderWindow = qobject_cast<WOutputRenderWindow *>(m_sourceItem->window());
    if (!m_renderWindow) {
        qCWarning(lcWlImageCapture) << "No render window available for start";
        deleteLater();
        return;
    }

    auto *sceneRoot = m_renderWindow->contentItem();
    m_renderRoot = createRenderRoot(sceneRoot);
    if (!m_renderRoot) {
        qCWarning(lcWlImageCapture) << "Cannot create a render root for capture";
        deleteLater();
        return;
    }

    m_renderer = new WBufferRenderer(sceneRoot);
    m_renderer->setCacheBuffer(false);
    m_renderer->setVisible(false);
    m_renderer->setOutput(m_output);
    // Offscreen: the renderer only draws into the buffer the capture client
    // hands us; the viewport carries the capture target's mapping and damage.
    m_captureViewport = std::make_shared<WSGViewport>();
    m_renderer->attachViewport(m_captureViewport, m_renderRoot.data(), true);

    // The native frame event supplies the client targets while QRhi is recording.
    if (!m_frameConnection) {
        m_frameConnection = connect(m_renderWindow,
                                    &QQuickWindow::afterRendering,
                                    this,
                                    &WExtImageCaptureSourceV1Impl::renderFrame,
                                    Qt::DirectConnection);
        if (!m_frameConnection) {
            qCWarning(lcWlImageCapture) << "Cannot connect to after rendering of output render window";
        }
    }

    // Connect to renderEnd signal
    if (!m_renderEndConnection) {
        m_renderEndConnection = connect(m_renderWindow,
                                       &WOutputRenderWindow::renderEnd,
                                       this,
                                       &WExtImageCaptureSourceV1Impl::handleRenderEnd,
                                       Qt::AutoConnection);
        if (!m_renderEndConnection) {
            qCWarning(lcWlImageCapture) << "Cannot connect to render end of output render window";
        }
    }

    // Nothing is being rendered right now, make sure a frame comes.
    if (!m_renderWindow->inRendering() && m_output) {
        wlr_output_update_needs_frame(m_output->handle());
    }
}

void WExtImageCaptureSourceV1Impl::stop(struct wlr_ext_image_capture_source_v1 *source)
{
    auto *self = s_captureSourceMap.value(source);
    Q_ASSERT(self);
    Q_ASSERT(self->m_sessionCount > 0);
    if (--self->m_sessionCount == 0 && self->m_output) {
        self->releaseRendering();
        if (!self->m_resourceDestroyListener)
            self->deleteLater();
    }
}

void WExtImageCaptureSourceV1Impl::releaseRendering()
{
    if (m_frameConnection) {
        disconnect(m_frameConnection);
        m_frameConnection = QMetaObject::Connection();
    }

    // Disconnect render end connection
    if (m_renderEndConnection) {
        disconnect(m_renderEndConnection);
        m_renderEndConnection = QMetaObject::Connection();
    }

    m_pendingFrames.clear();
    delete m_renderer.data();
    m_captureViewport.reset();
    delete m_renderRoot.data();
}

void WExtImageCaptureSourceV1Impl::request_frame(struct wlr_ext_image_capture_source_v1 *source, bool schedule_frame)
{
    auto *self = s_captureSourceMap.value(source);
    Q_ASSERT(self);
    self->schedule_frame(schedule_frame);
}

void WExtImageCaptureSourceV1Impl::schedule_frame(bool schedule_frame)
{
    qCDebug(lcWlImageCapture) << "WExtImageCaptureSourceV1Impl::schedule_frame()";

    if (m_sessionCount == 0) {
        qCWarning(lcWlImageCapture) << "schedule_frame called but not capturing";
        return;
    }

    if (!m_renderRoot || !m_output) {
        qCWarning(lcWlImageCapture) << "No render root available for frame scheduling";
        return;
    }

    if (schedule_frame) {
        // Request output update to ensure next frame will be rendered
        wlr_output_update_needs_frame(m_output->handle());
    }

    qCDebug(lcWlImageCapture) << "Scheduled frame capture";
}

bool WExtImageCaptureSourceV1Impl::configureFormats()
{
    auto *renderer = m_output->renderer();
    if (!renderer)
        return false;

    if (wlr_renderer_is_pixman(renderer)) {
        // wlroots frees shm_formats with free() (ext_image_capture_source_v1),
        // so the allocation must use the C allocator.
        free(source.shm_formats);
        source.shm_formats = static_cast<uint32_t *>(malloc(sizeof(uint32_t)));
        if (!source.shm_formats)
            return false;
        source.shm_formats[0] = DRM_FORMAT_ARGB8888;
        source.shm_formats_len = 1;
        return true;
    }

    if (!renderer->impl->get_render_formats)
        return false;

    const auto *formats = renderer->impl->get_render_formats(renderer);
    if (!formats)
        return false;

    struct stat device;
    const int drmFd = wlr_renderer_get_drm_fd(renderer);
    if (drmFd < 0 || fstat(drmFd, &device) != 0)
        return false;

    const auto *format = wlr_drm_format_set_get(formats, DRM_FORMAT_ARGB8888);
    if (!format)
        return false;

    source.dmabuf_device = device.st_rdev;
    for (size_t i = 0; i < format->len; ++i) {
        if (!wlr_drm_format_set_add(&source.dmabuf_formats, DRM_FORMAT_ARGB8888, format->modifiers[i]))
            return false;
    }
    return source.dmabuf_formats.len > 0;
}

void WExtImageCaptureSourceV1Impl::updateConstraints(const QSize &pixelSize)
{
    source.width = pixelSize.width();
    source.height = pixelSize.height();
    wl_signal_emit_mutable(&source.events.constraints_update, nullptr);
}

void WExtImageCaptureSourceV1Impl::renderFrame()
{
    if (m_sessionCount == 0 || !m_renderer || !m_renderWindow || !m_renderRoot || !m_output)
        return;

    if (!WQmlHelper::getRootNode(m_renderRoot))
        return;

    const qreal devicePixelRatio = m_renderWindow->effectiveDevicePixelRatio();
    const QSize pixelSize = (m_renderRoot->size() * devicePixelRatio).toSize();
    if (pixelSize.isEmpty())
        return;

    const bool dprChanged = devicePixelRatio != m_renderer->devicePixelRatio();
    m_renderer->setPixelSize(pixelSize);
    m_renderer->setDevicePixelRatio(devicePixelRatio);

    const bool sizeChanged = pixelSize != QSize(source.width, source.height);
    if (sizeChanged)
        updateConstraints(pixelSize);

    // The renderer's settle step is the single "should this produce a frame"
    // decision: tracker-committed damage while tracking is on, scene dirtiness
    // otherwise. beginRender()'s forced full paint is a separate concern (the
    // client buffer has no history), so it must not drive this event.
    const bool redraw = m_renderer->settleDamage();

    WPixmanRegion damage;
    if (sizeChanged || redraw || dprChanged) {
        pixman_region32_union_rect(damage, damage, 0, 0, pixelSize.width(), pixelSize.height());
    }

    // Sessions with accumulated damage still need a frame event on an unchanged scene.
    wlr_ext_image_capture_source_v1_frame_event event { .damage = damage.get() };
    wl_signal_emit_mutable(&source.events.frame, &event);
}

void WExtImageCaptureSourceV1Impl::handleRenderEnd()
{
    if (m_pendingFrames.empty())
        return;

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    std::list<PendingFrame> frames;
    frames.swap(m_pendingFrames);
    for (auto &pending : frames) {
        if (!pending.frame)
            continue;

        pending.destroyListener.disconnect();
        wlr_ext_image_copy_capture_frame_v1_ready(pending.frame, WL_OUTPUT_TRANSFORM_NORMAL, &now);
    }
}

void WExtImageCaptureSourceV1Impl::copy_frame(struct wlr_ext_image_capture_source_v1 *source,
                                              wlr_ext_image_copy_capture_frame_v1 *dst_frame,
                                              wlr_ext_image_capture_source_v1_frame_event *frame_event)
{
    auto *self = s_captureSourceMap.value(source);
    Q_ASSERT(self);
    self->copy_frame(dst_frame, frame_event);
}

void WExtImageCaptureSourceV1Impl::copy_frame(wlr_ext_image_copy_capture_frame_v1 *dst_frame,
                                              wlr_ext_image_capture_source_v1_frame_event *frame_event)
{
    Q_ASSERT(dst_frame);

    if (m_sessionCount == 0 || !m_output) {
        wlr_ext_image_copy_capture_frame_v1_fail(dst_frame, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED);
        return;
    }

    Q_ASSERT(m_renderWindow && m_renderWindow->inRendering() && m_renderer);

    auto *buffer = dst_frame->buffer;
    if (!buffer || QSize(buffer->width, buffer->height) != QSize(source.width, source.height)) {
        wlr_ext_image_copy_capture_frame_v1_fail(dst_frame, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
        return;
    }

    if (dst_frame->session->manager->paused) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        wlr_ext_image_copy_capture_frame_v1_ready(dst_frame, WL_OUTPUT_TRANSFORM_NORMAL, &now);
        return;
    }

    // The frame event's damage is the part of the destination buffer the
    // client still needs updated: the client did not draw it, so this is the
    // buffer age for the copy. Without an event, assume the whole buffer.
    WDamageRegion bufferAgeDamage(true);
    if (frame_event && frame_event->damage) {
        const WPixmanRegion damage(frame_event->damage);
        const QRect fullRect(QPoint(0, 0), QSize(source.width, source.height));
        bufferAgeDamage = (WPixmanRegion(fullRect) - damage).isEmpty()
            ? WDamageRegion(true)
            : WDamageRegion(damage, false);
    }

    auto *renderer = m_output->renderer();
    const bool isSoftware = wlr_renderer_is_pixman(renderer);

    wlr_dmabuf_attributes attributes;
    if (wlr_buffer_get_dmabuf(buffer, &attributes)) {
        if (isSoftware
            || !wlr_drm_format_set_has(&source.dmabuf_formats, attributes.format, attributes.modifier)) {
            wlr_ext_image_copy_capture_frame_v1_fail(dst_frame, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
            return;
        }

        if (beginRender(dst_frame, buffer, bufferAgeDamage))
            finishRender(dst_frame, bufferAgeDamage);
        return;
    }

    wlr_shm_attributes shm;
    if (!isSoftware || !source.shm_formats_len || !wlr_buffer_get_shm(buffer, &shm)) {
        wlr_ext_image_copy_capture_frame_v1_fail(dst_frame, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
        return;
    }

    const auto *shmFormats = source.shm_formats;
    const auto *shmFormatsEnd = shmFormats + source.shm_formats_len;
    if (std::find(shmFormats, shmFormatsEnd, shm.format) == shmFormatsEnd) {
        wlr_ext_image_copy_capture_frame_v1_fail(dst_frame, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
        return;
    }

    renderShm(dst_frame, buffer, bufferAgeDamage);
}

void WExtImageCaptureSourceV1Impl::renderShm(wlr_ext_image_copy_capture_frame_v1 *frame,
                                             wlr_buffer *buffer,
                                             const WDamageRegion &bufferAgeDamage)
{
    // The software renderer writes into the shm buffer through its imported
    // pixman image. Importing closed its read access already, so open the write
    // access for the whole paint and release it before reporting the frame.
    if (!beginRender(frame, buffer, bufferAgeDamage))
        return;

    void *data = nullptr;
    uint32_t format = 0;
    size_t stride = 0;
    if (!wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_WRITE,
                                          &data, &format, &stride)) {
        m_renderer->endRender();
        m_lockedCaptureBuffer.reset();
        wlr_ext_image_copy_capture_frame_v1_fail(frame, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
        return;
    }

    m_renderer->render(bufferAgeDamage);
    wlr_buffer_end_data_ptr_access(buffer);
    m_renderer->endRender();

    auto &pending = m_pendingFrames.emplace_back();
    pending.frame = frame;
    pending.buffer = std::move(m_lockedCaptureBuffer);
    pending.destroyListener.init(&frame->events.destroy, &pending, &PendingFrame::invalidate);
}

bool WExtImageCaptureSourceV1Impl::beginRender(wlr_ext_image_copy_capture_frame_v1 *dst_frame,
                                               wlr_buffer *buffer,
                                               const WDamageRegion &bufferAgeDamage)
{
    // The renderer borrows the buffer for the whole beginRender()…endRender()
    // cycle, so hold a lock across it; finishRender() hands it to the pending
    // frame.
    if (!wlr_buffer_lock(buffer)) {
        wlr_ext_image_copy_capture_frame_v1_fail(dst_frame, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_UNKNOWN);
        return false;
    }
    m_lockedCaptureBuffer.reset(buffer);

    m_renderer->setDevicePixelRatio(m_renderWindow->effectiveDevicePixelRatio());
    // The frame event says which buffer areas the client still has to update;
    // everything else already holds the previous frame. A full-damage event
    // means the target content cannot be trusted and is cleared instead.
    const auto mode = bufferAgeDamage.isFull ? WGlobal::ColorLoadPolicy::Clear
                                             : WGlobal::ColorLoadPolicy::Preserve;
    if (!m_renderer->beginRender(buffer, mode)) {
        qCWarning(lcWlImageCapture) << "Cannot render the capture into the client buffer";
        m_lockedCaptureBuffer.reset();
        wlr_ext_image_copy_capture_frame_v1_fail(dst_frame, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_UNKNOWN);
        return false;
    }

    return true;
}

void WExtImageCaptureSourceV1Impl::finishRender(wlr_ext_image_copy_capture_frame_v1 *dst_frame,
                                                const WDamageRegion &bufferAgeDamage)
{
    m_renderer->render(bufferAgeDamage);
    m_renderer->endRender();

    // Keep the client buffer alive until the frame is reported ready, even if
    // the protocol frame dies first.
    auto &pending = m_pendingFrames.emplace_back();
    pending.frame = dst_frame;
    pending.buffer = std::move(m_lockedCaptureBuffer);
    pending.destroyListener.init(&dst_frame->events.destroy, &pending, &PendingFrame::invalidate);
}

wlr_ext_image_capture_source_v1_cursor *WExtImageCaptureSourceV1Impl::get_pointer_cursor(
    [[maybe_unused]] struct wlr_ext_image_capture_source_v1 *source, [[maybe_unused]] struct wlr_seat *seat)
{
    auto *self = s_captureSourceMap.value(source);
    Q_ASSERT(self);
    return self->get_pointer_cursor(seat);
}

wlr_ext_image_capture_source_v1_cursor *WExtImageCaptureSourceV1Impl::get_pointer_cursor([[maybe_unused]] wlr_seat *seat)
{
    qCDebug(lcWlImageCapture) << "WExtImageCaptureSourceV1Impl::get_pointer_cursor()";
    // TODO: Implement cursor retrieval logic
    // This needs to get cursor information from seat and create corresponding cursor structure
    // Currently return nullptr to indicate no cursor information
    return nullptr;
}

WAYLIB_SERVER_END_NAMESPACE
