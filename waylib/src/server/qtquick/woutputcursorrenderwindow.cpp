// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "woutputcursorrenderwindow.h"
#include "private/wabstractrenderwindow_p.h"
#include "woutput.h"
#include "private/woutputitem_p.h"
#include "wquickcursor.h"
#include <QQmlComponent>
#include <QQmlEngine>
#include "wimagebuffer.h"
#include "wsurface.h"

#include <QQuickRenderControl>
#include <drm_fourcc.h>
#include <wlr_all.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

class WOutputCursorRenderWindowPrivate final : public WAbstractRenderWindowPrivate
{
public:
    explicit WOutputCursorRenderWindowPrivate(WOutput *target)
        : output(target)
    {
    }

    bool available() const;
    bool syncLayoutCursor(WCursor *input, bool imageChanged);
    bool setBuffer(wlr_buffer *buffer, const QPoint &hotSpot);
    bool prepareAlternateFormat(const QSize &size);
    WBufferDropPtr surfaceBuffer(wlr_surface *surface, const QSize &size);

    QPointer<WOutputCursor> cursor;
    QPointer<WQuickCursor> item;
    QPointer<WOutput> output;
    QPointer<WCursor> layoutCursor;
    wlr_output_cursor *hardwareCursor = nullptr;
};

// wlroots negotiates ARGB8888. Preserve support for ABGR-only planes by
// supplying a compatible chain with the same first-fit sizing as cursor.c.
bool WOutputCursorRenderWindowPrivate::prepareAlternateFormat(const QSize &size)
{
    auto *out = output->handle();
    if (!out->impl->get_cursor_formats)
        return true;
    const auto *formats = out->impl->get_cursor_formats(out, out->allocator->buffer_caps);
    if (!formats || wlr_drm_format_set_get(formats, DRM_FORMAT_ARGB8888))
        return true;

    QSize planeSize = size;
    if (out->impl->get_cursor_sizes) {
        size_t count = 0;
        const auto *sizes = out->impl->get_cursor_sizes(out, &count);
        size_t i = 0;
        for (; i < count; ++i) {
            if (sizes[i].width >= size.width() && sizes[i].height >= size.height())
                break;
        }
        if (i == count)
            return false;
        planeSize = QSize(sizes[i].width, sizes[i].height);
    }
    auto *chain = out->cursor_swapchain;
    if (chain && QSize(chain->width, chain->height) == planeSize
        && chain->format.format == DRM_FORMAT_ABGR8888)
        return true;
    wlr_swapchain *replacement = nullptr;
    if (!output->configureCursorSwapchain(planeSize, DRM_FORMAT_ABGR8888, &replacement))
        return false;
    out->cursor_swapchain = replacement;
    wlr_swapchain_destroy(chain);
    return true;
}

// Apply only the client's viewport and buffer transform. wlroots applies the
// output transform, padding and color conversion when it renders the plane.
WBufferDropPtr WOutputCursorRenderWindowPrivate::surfaceBuffer(wlr_surface *surface,
                                                               const QSize &size)
{
    auto *texture = wlr_surface_get_texture(surface);
    if (!texture || !m_renderer->impl->get_render_formats)
        return {};
    const auto *formats = m_renderer->impl->get_render_formats(m_renderer);
    if (!formats)
        return {};
    const auto *format = wlr_drm_format_set_get(formats, DRM_FORMAT_ARGB8888);
    if (!format)
        format = wlr_drm_format_set_get(formats, DRM_FORMAT_ABGR8888);
    if (!format)
        return {};
    WBufferDropPtr target(wlr_allocator_create_buffer(m_allocator, size.width(), size.height(), format));
    if (!target)
        return {};
    auto *pass = wlr_renderer_begin_buffer_pass(m_renderer, target.get(), nullptr);
    if (!pass)
        return {};
    wlr_render_texture_options draw{};
    draw.texture = texture;
    wlr_surface_get_buffer_source_box(surface, &draw.src_box);
    draw.dst_box = { 0, 0, size.width(), size.height() };
    draw.transform = wlr_output_transform_invert(surface->current.transform);
    draw.blend_mode = WLR_RENDER_BLEND_MODE_NONE;
    wlr_render_pass_add_texture(pass, &draw);
    if (!wlr_render_pass_submit(pass))
        return {};
    return target;
}

WOutputCursorRenderWindow::WOutputCursorRenderWindow(WOutput *output)
    : WAbstractRenderWindow(*new WOutputCursorRenderWindowPrivate(output), new QQuickRenderControl)
{
    initResources(output->renderer(), output->allocator());
    setFlags(Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus);
}

WOutputCursorRenderWindow::~WOutputCursorRenderWindow()
{
    clear();
    delete d_func()->item.data();
    delete renderControl();
}

bool WOutputCursorRenderWindow::loadCursor(WOutputCursor *cursor)
{
    Q_D(WOutputCursorRenderWindow);
    auto *owner = cursor->output();
    auto *object = owner->cursorDelegate()->createWithInitialProperties({
        {"outputCursor", QVariant::fromValue(cursor)},
        {"parent", QVariant::fromValue(contentItem())},
    }, qmlContext(owner));
    d->item = qobject_cast<WQuickCursor *>(object);
    if (!d->item) {
        delete object;
        return false;
    }
    d->cursor = cursor;
    object->setParent(contentItem());
    QQmlEngine::setObjectOwnership(object, QQmlEngine::CppOwnership);
    connect(d->item, &WQuickCursor::cursorImageChanged, this, &WOutputCursorRenderWindow::imageChanged);
    return true;
}

QQuickItem *WOutputCursorRenderWindow::cursorItem() const
{
    return d_func()->item;
}

bool WOutputCursorRenderWindowPrivate::syncLayoutCursor(WCursor *input, bool imageChanged)
{
    auto *out = output->handle();
    if (disableLayers || out->software_cursor_locks || !out->enabled)
        return false;

    // WCursor::setLayout already created one wlroots cursor per output.
    // A warp moves all of them before WCursor emits positionChanged.
    if (imageChanged || !layoutCursor) {
        const auto hotSpot = item->hotSpot().toPoint();
        auto *surface = item->cursorSurface();
        const auto image = item->cursorImage();
        if ((surface && !surface->handle()) || (!surface && image.isNull()))
            return false;
        if (!prepareAlternateFormat((item->size() * out->scale).toSize()))
            return false;

        // Crossing an output boundary can create the new delegate before
        // destroying the old one. Only the current owner may unset the image.
        if (!layoutCursor) {
            if (auto *old = input->getAttachedData<WOutputCursorRenderWindowPrivate>()) {
                old->layoutCursor.clear();
                input->removeAttachedData<WOutputCursorRenderWindowPrivate>();
            }
            layoutCursor = input;
            input->setAttachedData<WOutputCursorRenderWindowPrivate>(this);
        }
        if (surface) {
            wlr_cursor_set_surface(input->handle(), surface->handle(), hotSpot.x(), hotSpot.y());
        } else {
            WBufferDropPtr buffer(WImageBufferImpl::create(image));
            wlr_cursor_set_buffer(input->handle(), buffer.get(), hotSpot.x(), hotSpot.y(),
                                  image.devicePixelRatio());
        }
    }
    return out->hardware_cursor && out->hardware_cursor->enabled && out->cursor_front_buffer;
}

bool WOutputCursorRenderWindow::syncCursor(bool imageChanged)
{
    Q_D(WOutputCursorRenderWindow);
    if (!d->output || !d->cursor || !d->cursor->cursor() || !d->item || !d->item->valid())
        return false;

    auto *input = d->cursor->cursor();
    if (input->layout() && input->layout() == d->output->layout())
        return d->syncLayoutCursor(input, imageChanged);

    auto *owner = d->cursor->output();
    const qreal scale = owner->devicePixelRatio();
    const QPoint position = ((d->cursor->cursor()->position() - owner->globalPosition()) * scale).toPoint();
    if (!imageChanged)
        return moveCursor(position);

    const QSize pixels = (d->item->size() * scale).toSize();
    if (pixels.isEmpty())
        return false;
    const QPoint hotSpot = (d->item->hotSpot() * scale).toPoint();
    if (auto *surface = d->item->cursorSurface()) {
        if (!present(surface, pixels, hotSpot, position))
            return false;
        if (surface->needsFrame())
            surface->notifyFrameDone();
        return true;
    }
    return present(d->item->cursorImage(), pixels, hotSpot, position);
}

bool WOutputCursorRenderWindow::event(QEvent *event)
{
    if (event->isInputEvent()) {
        event->ignore();
        return true;
    }
    return QQuickWindow::event(event);
}

bool WOutputCursorRenderWindow::active() const
{
    const auto *d = d_func();
    auto *out = d->output ? d->output->handle() : nullptr;
    if (d->layoutCursor)
        return out && out->hardware_cursor && out->hardware_cursor->enabled;
    return out && d->hardwareCursor && out->hardware_cursor == d->hardwareCursor;
}

void WOutputCursorRenderWindow::invalidateLayers()
{
    if (disableLayers())
        clear();
}

void WOutputCursorRenderWindow::clear()
{
    Q_D(WOutputCursorRenderWindow);
    if (auto *input = d->layoutCursor.data()) {
        d->layoutCursor.clear();
        input->removeAttachedData<WOutputCursorRenderWindowPrivate>();
        wlr_cursor_unset_image(input->handle());
    }
    auto *out = d->output ? d->output->handle() : nullptr;
    auto *cursor = d->hardwareCursor;
    d->hardwareCursor = nullptr;
    // wlroots disables the plane and releases the front buffer on destruction.
    if (out && cursor)
        wlr_output_cursor_destroy(cursor);
}

bool WOutputCursorRenderWindowPrivate::available() const
{
    auto *out = output ? output->handle() : nullptr;
    return out && m_renderer && m_allocator && !disableLayers && !out->software_cursor_locks
        && (!out->hardware_cursor || out->hardware_cursor == hardwareCursor)
        && out->impl->set_cursor && out->impl->move_cursor;
}

bool WOutputCursorRenderWindowPrivate::setBuffer(wlr_buffer *buffer, const QPoint &hotSpot)
{
    if (!buffer || !prepareAlternateFormat(QSize(buffer->width, buffer->height)))
        return false;
    auto *out = output->handle();
    if (!hardwareCursor)
        hardwareCursor = wlr_output_cursor_create(out);
    // set_buffer can succeed by falling back to software. In that case let
    // WOutputItem restore its Qt software cursor instead.
    return hardwareCursor
        && wlr_output_cursor_set_buffer(hardwareCursor, buffer, hotSpot.x(), hotSpot.y())
        && out->hardware_cursor == hardwareCursor;
}

bool WOutputCursorRenderWindow::present(const QImage &image, const QSize &size,
                                        const QPoint &hotSpot, const QPoint &position)
{
    Q_D(WOutputCursorRenderWindow);
    if (d->available() && !image.isNull() && !size.isEmpty()) {
        const auto pixels = image.size() == size ? image : image.scaled(size, Qt::IgnoreAspectRatio,
                                                                       Qt::SmoothTransformation);
        WBufferDropPtr buffer(WImageBufferImpl::create(pixels));
        if (d->setBuffer(buffer.get(), hotSpot))
            return moveCursor(position);
    }
    clear();
    return false;
}

bool WOutputCursorRenderWindow::present(WSurface *surface, const QSize &size,
                                        const QPoint &hotSpot, const QPoint &position)
{
    Q_D(WOutputCursorRenderWindow);
    if (d->available() && surface && surface->handle() && !size.isEmpty()) {
        auto buffer = d->surfaceBuffer(surface->handle(), size);
        if (d->setBuffer(buffer.get(), hotSpot))
            return moveCursor(position);
    }
    clear();
    return false;
}

bool WOutputCursorRenderWindow::moveCursor(const QPoint &position)
{
    Q_D(WOutputCursorRenderWindow);
    if (active() && d->available()) {
        auto *out = d->output->handle();
        // wlr_output_cursor_move takes logical coordinates, unlike set_buffer.
        if (wlr_output_cursor_move(d->hardwareCursor, double(position.x()) / out->scale,
                                   double(position.y()) / out->scale))
            return true;
    }
    clear();
    return false;
}

WAYLIB_SERVER_END_NAMESPACE
