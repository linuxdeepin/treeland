// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <utility>
#include <QList>
#include <wglobal.h>
#include <wpixmanregion.h>

#include <QMatrix4x4>
#include <type_traits>
#include <QRect>
#include <QRectF>
#include <QSize>
WAYLIB_SERVER_BEGIN_NAMESPACE

// Per-render-target mapping plus that target's accumulated scene damage.
// WSGDamageTracker::commit(WSGViewport&) copies this round's scene damage
// into every viewport; each viewport keeps it until it presents, so outputs
// sharing one scene at different refresh rates never lose damage.
// Mapping changes (matrix / source / target) mark full: the whole
// buffer contents are invalid. Size and DPR are WBufferRenderer's job.
// Damage stays in scene coordinates; whether it hits this output is decided
// with the current mapping and the buffer pixel size at draw time.
class WAYLIB_SERVER_EXPORT WSGViewport
{
public:
    WSGViewport();
    ~WSGViewport();

    template<typename T>
    T *getAttachedData(const void *owner) const {
        int index = indexOfAttachedData(owner);
        if (index < 0)
            return nullptr;
        return reinterpret_cast<T*>(m_attachedDatas.at(index).data);
    }

    template<typename T>
    T *getAttachedData() const {
        return getAttachedData<T>(attachedDataOwner<T>());
    }

    template<typename T>
    void setAttachedData(const void *owner, void *data, void (*deleter)(void*) = nullptr) {
        int index = indexOfAttachedData(owner);
        if (index >= 0) {
            if (m_attachedDatas[index].deleter && m_attachedDatas[index].data != data)
                m_attachedDatas[index].deleter(m_attachedDatas[index].data);
            m_attachedDatas[index].data = data;
            m_attachedDatas[index].deleter = deleter;
        } else {
            m_attachedDatas.append({owner, data, deleter});
        }
    }

    template<typename T>
    void setAttachedData(void *data, void (*deleter)(void*) = nullptr) {
        setAttachedData<T>(attachedDataOwner<T>(), data, deleter);
    }

    template<typename T>
    void removeAttachedData(const void *owner) {
        int index = indexOfAttachedData(owner);
        if (index >= 0) {
            if (m_attachedDatas[index].deleter)
                m_attachedDatas[index].deleter(m_attachedDatas[index].data);
            m_attachedDatas.removeAt(index);
        }
    }

    template<typename T>
    void removeAttachedData() {
        removeAttachedData<T>(attachedDataOwner<T>());
    }

    int indexOfAttachedData(const void *owner) const;

    void setRenderParameters(const QMatrix4x4 &renderMatrix,
                             const QRectF &sourceRect = {},
                             const QRectF &targetRect = {});

    const QMatrix4x4 &renderMatrix() const;
    QRectF sourceRect() const;
    QRectF targetRect() const;

    // True when accumulated scene damage intersects this viewport's source
    // region. Unbounded or unmappable viewports conservatively report dirty.
    bool isDirty() const;

    const WDamageRegion &damageRegion() const
    {
        return m_damageRegion;
    }

    bool isFull() const
    {
        return m_damageRegion.isFull;
    }

    void markFull();
    void addDamage(const WDamageRegion &damage);
    void finishFrame();

    // Monotonic settle generation. WBufferRenderer records it when it consumes
    // this viewport's damage and asserts that the next cycle saw a newer one,
    // so a render without a preceding settle cannot reuse stale damage.
    quint64 frameIndex() const { return m_frameIndex; }
    void advanceFrame() { ++m_frameIndex; }

private:
    template<typename T>
    static const void *attachedDataOwner()
    {
        // typeid() ignored cv-qualifiers and references; normalize so every
        // spelling of T keys the same entry.
        return attachedDataOwnerFor<std::remove_cv_t<std::remove_reference_t<T>>>();
    }

    template<typename Key>
    static const void *attachedDataOwnerFor()
    {
        // One address per Key per linked image; see WObject::attachedDataOwnerFor()
        // for the intended scope. Sharing a slot across a hidden-visibility
        // library boundary is out of scope; pass an explicit owner instead.
        static const char owner = 0;
        return &owner;
    }

    QMatrix4x4 m_renderMatrix;
    QRectF m_sourceRect;
    QRectF m_targetRect;
    WDamageRegion m_damageRegion;
    quint64 m_frameIndex = 0;

    struct AttachedEntry {
        const void *owner = nullptr;
        void *data = nullptr;
        void (*deleter)(void*) = nullptr;
    };
    QList<AttachedEntry> m_attachedDatas;
};

// Scene extent covered by a viewport's buffer, for damage clipping. The
// viewport's own source rect and the buffer's inverse image can describe the
// same region in different coordinate frames (rotation/scale); use their
// union so neither representation drops damage. Empty when neither is
// available: the caller then leaves the damage unclipped.
WAYLIB_SERVER_EXPORT QRect sceneOutputRectFor(const QMatrix4x4 &toBuffer,
                                              const QRectF &sourceRect,
                                              const QSize &pixelSize);

// Grow @p redraw with every backdrop region it touches. A backdrop blit copies
// the whole item region it draws out of the framebuffer, so a partial repaint
// inside one would feed the previous frame back into the effect and it would
// show itself. This is drawing work only: the caller must not treat it as
// content damage (the visible pixels there did not change).
WAYLIB_SERVER_EXPORT WPixmanRegion redrawRegionForBackdropSamples(
    const WPixmanRegion &redraw, const QList<QRect> &samples);

// Maps a scene rectangle through a projection that produces native NDC to
// device pixels, rounding outward. Renderer::sceneRectToNativeScissor() and
// its tests share this mapping.
WAYLIB_SERVER_EXPORT QRect sceneRectToNativeScissor(const QMatrix4x4 &projectionWithNativeNDC,
                                                    const QRect &deviceRect,
                                                    const QRectF &bbox);

WAYLIB_SERVER_END_NAMESPACE
