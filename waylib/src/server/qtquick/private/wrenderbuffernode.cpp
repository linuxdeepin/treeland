// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <QDebug>

#include "wrenderhelper.h"
#include "wayliblogging.h"
#include "wrenderbuffernode_p.h"
#include "wbufferrenderer_p.h"
#include "wglobal.h"
#include "wpointer.h"
#include "wqmlhelper_p.h"
#include "platformplugin/types.h"
#include "private/wprivateaccessor_p.h"
#include "wsgbatchrenderer_p.h"
#include "wbufferdumper.h"

#include <wlr_all.h>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRunnable>
#include <QSGImageNode>
#include <QQmlContext>
#include <QRegularExpression>
#include <QSGTransformNode>
#include <QtQml/qqml.h>

#include <private/qquickitem_p.h>
#include <private/qsgplaintexture_p.h>
#include <private/qrhi_p.h>
#include <private/qrhivulkan_p.h>
#include <private/qsgrenderer_p.h>
#include <private/qsgdefaultrendercontext_p.h>
#include <private/qsgrhisupport_p.h>
#include <private/qquickrendercontrol_p.h>
#include <qobjectdefs.h>

#include <algorithm>
#include <memory>

// QSGRenderer: access protected methods preprocess()/render() and private
// bit-field members m_changed_emitted/m_is_rendering.
//
// preprocess() and render() are protected virtual functions — the template
// accessor [temp.explicit]/12 trick legally bypasses access control here too.
//
// m_changed_emitted and m_is_rendering are private bit fields packed into a
// single uint that immediately follows m_nodes_dont_preprocess. Use
// W_DECLARE_PRIVATE_BITFIELD to reach that storage unit via memory arithmetic.
//   Declaration order → bit position (GCC/Clang little-endian LSB-first):
//     m_changed_emitted : 1  → bit 0
//     m_is_rendering    : 1  → bit 1
W_DECLARE_PRIVATE_METHOD(QSGRenderer_preprocess_tag, QSGRenderer, preprocess, void);
W_DECLARE_PRIVATE_METHOD(QSGRenderer_render_tag, QSGRenderer, render, void);
W_DECLARE_PRIVATE_BITFIELD(QSGRenderer_m_nodes_dont_preprocess_tag,
                           QSGRenderer, m_nodes_dont_preprocess,
                           QSet<QSGNode *>, uint);
static constexpr unsigned k_m_changed_emitted_bit = 0;
static constexpr unsigned k_m_is_rendering_bit    = 1;

// Compile-time layout verification.
//
// W_DECLARE_PRIVATE_BITFIELD already checks at compile time that
// m_nodes_dont_preprocess exists in QSGRenderer with the correct type.
// What it cannot verify is whether the bit fields still immediately follow
// that member in the class layout.
//
// Since the bit fields are the last members of QSGRenderer (Qt 6.11.1,
// qsgrenderer_p.h:137–144), any insertion or reordering of members changes
// sizeof(QSGRenderer).  We assert the known size as a layout fingerprint.
// If this fires, diff qsgrenderer_p.h and update the accessor + constant below.
//
// Verified: Qt 6.11.1, x86_64 Linux.
#if defined(Q_PROCESSOR_X86_64) && (defined(Q_OS_LINUX) || defined(Q_OS_FREEBSD))
static_assert(sizeof(QSGRenderer) == 432,
    "QSGRenderer size changed — review qsgrenderer_p.h and update the bit-field accessor");
#endif

static inline WAYLIB_SERVER_NAMESPACE::WSGBatchRenderer::ShaderManager *
rendererShaderManager(WAYLIB_SERVER_NAMESPACE::WSGBatchRenderer::Renderer *r) {
    return r ? r->shaderManager() : nullptr;
}
static inline bool rendererUseDepthBuffer(const WAYLIB_SERVER_NAMESPACE::WSGBatchRenderer::Renderer *r) {
    return r && r->usesDepthBuffer();
}
static inline void rendererPreprocess(QSGRenderer *r) {
    W_PRIVATE_CALL(*r, QSGRenderer_preprocess_tag{});
}
static inline void rendererRender(QSGRenderer *r) {
    W_PRIVATE_CALL(*r, QSGRenderer_render_tag{});
}

WAYLIB_SERVER_BEGIN_NAMESPACE

class Q_DECL_HIDDEN DataManagerBase : public QObject
{
public:
    mutable QAtomicInt ref;

    explicit DataManagerBase(QQuickWindow *owner)
        : QObject(owner)
    {
        Q_ASSERT(owner->isSceneGraphInitialized());
        connect(owner, &QQuickWindow::sceneGraphInvalidated, this, [this]() {
            setParent(nullptr);
            // per request from zccrs.
            // Be Warned: objects may not be expected to be deleted in the rendering thread.
            delete this;
        }, static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
    }
    virtual ~DataManagerBase() {};
};

template <class T>
class Q_DECL_HIDDEN DataManagerPointer
{
    static_assert(std::is_base_of<DataManagerBase, T>::value);
public:
    DataManagerPointer() noexcept = default;
    constexpr DataManagerPointer(std::nullptr_t) noexcept : DataManagerPointer{} {}
    inline DataManagerPointer(T *p) : pointer(p) {
        if (pointer)
            pointer->ref.ref();
    }

    DataManagerPointer(DataManagerPointer<T> &&other) noexcept
        : pointer(std::exchange(other.pointer, nullptr)) {}

    DataManagerPointer(const DataManagerPointer<T> &other) noexcept
        : pointer(other.pointer) {
        ref();
    }

    DataManagerPointer &operator=(const DataManagerPointer<T> &other) noexcept
    {
        deref();
        pointer = other.pointer;
        ref();
        return *this;
    }

    DataManagerPointer &operator=(DataManagerPointer<T> &&other) noexcept
    {
        pointer = std::exchange(other.pointer, nullptr);
        return *this;
    }

    ~DataManagerPointer() {
        deref();
    }

    inline DataManagerPointer<T> &operator=(T* p) {
        deref();
        pointer = p;
        ref();
        return *this;
    }

    T* data() const noexcept
    { return pointer; }
    T* get() const noexcept
    { return data(); }
    T* operator->() const noexcept
    { return data(); }
    T& operator*() const noexcept
    { return *data(); }
    operator T*() const noexcept
    { return data(); }

    bool isNull() const noexcept
    { return pointer.isNull(); }

    bool operator==(T *other) const noexcept
    { return pointer == other; }
    bool operator!=(T *other) const noexcept
    { return pointer != other; }

private:
    void deref() {
        if (!pointer)
            return;
        pointer->ref.deref();
        if (pointer->ref == 0) {
            pointer->DataManagerBase::deleteLater();
            pointer.clear();
        }
    }

    void ref() {
        if (pointer)
            pointer->ref.ref();
    }

    QPointer<T> pointer;
};

template <class Derive, class DataType, typename... DataKeys>
class Q_DECL_HIDDEN DataManager : public DataManagerBase
{
public:
    struct Data {
        int released = 0;
        DataType *data = nullptr;
    };

    static DataManagerPointer<Derive> get(QQuickWindow *owner) {
        return owner->findChild<Derive*>({}, Qt::FindDirectChildrenOnly);
    }

    static DataManagerPointer<Derive> resolveByOwner(const DataManagerPointer<Derive> &other, QQuickWindow *owner) {
        static_assert(QtPrivate::HasQ_OBJECT_Macro<Derive>::Value, "Derive must have Q_OBJECT macro");
        Q_ASSERT(owner);
        if (other && other->owner() == owner)
            return other;
        {
            Derive *other = get(owner);
            if (!other)
                other = new Derive(owner);
            return other;
        }
    }

    inline QQuickWindow *owner() const {
        return static_cast<QQuickWindow*>(parent());
    }

    std::weak_ptr<Data> resolve(std::weak_ptr<Data> data, DataKeys&&... keys) {
        struct TryClean {
            TryClean(DataManager *m)
                : manager(m) {}
            ~TryClean() {
                manager->tryClean();
            }
            DataManager *manager;
        };

        [[maybe_unused]] TryClean cleanJob(this);

        {
            auto d = data.lock();
            if (d && dataList.contains(d)) {
                if (get()->check(d->data, std::forward<DataKeys>(keys)...)) {
                    d->released = 0;
                    return data;
                }
                release(data);
            }
        }

        // release() only bumps a counter and the entry stays in dataList, so
        // released == 0 means another node still uses it: reusing it here
        // would hand the same texture to two nodes.
        for (auto data : std::as_const(dataList)) {
            if (data->released == 0)
                continue;
            if (get()->check(data->data, std::forward<DataKeys>(keys)...)) {
                data->released = 0;
                return data;
            }
        }

        auto newData = std::make_shared<Data>();
        newData->data = get()->create(std::forward<DataKeys>(keys)...);
        if (newData->data) {
            dataList.append(newData);
            return newData;
        }

        return {};
    }

    inline void release(std::weak_ptr<Data> data) {
        auto d = data.lock();
        if (!d)
            return;
        d->released++;
    }

protected:
    struct CleanJob : public QRunnable {
        CleanJob(DataManager *manager)
            : manager(manager) {}

        void run() override {
            if (!manager)
                return;

            manager->cleanJob = nullptr;

            // Collect items to destroy outside the manager's dataList
            // to avoid accessing manager during shared_ptr destruction
            QList<DataType*> itemsToDestroy;
            QList<std::shared_ptr<Data>> tmp;
            tmp.swap(manager->dataList);
            manager->dataList.reserve(tmp.size());

            for (const auto &data : std::as_const(tmp)) {
                if (data->released > 2) {
                    // Collect items to destroy instead of destroying immediately
                    itemsToDestroy.append(data->data);
                } else {
                    manager->dataList << data;

                    if (data->released > 0)
                        ++data->released;
                }
            }

            // Destroy items after we're done accessing manager
            // This prevents crashes from shared_ptr destruction during dataList iteration
            for (auto item : std::as_const(itemsToDestroy)) {
                manager->get()->destroy(item);
            }
        }

        QPointer<DataManager> manager;
    };

    inline void tryClean() {
        if (Q_LIKELY(!cleanJob)) {
            cleanJob = new CleanJob(this);
            owner()->scheduleRenderJob(cleanJob, QQuickWindow::AfterRenderingStage);
        }
    }

    inline const Derive *get() const {
        return static_cast<const Derive*>(this);
    }

    inline Derive *get() {
        return static_cast<Derive*>(this);
    }

    using QObject::deleteLater;
    ~DataManager() override {
        for (auto data : std::as_const(dataList)) {
            Derive::destroy(data->data);
        }
    }

private:
    friend Derive;

    DataManager(QQuickWindow *owner)
        : DataManagerBase(owner) {
        Q_ASSERT(owner->findChildren<Derive*>(Qt::FindDirectChildrenOnly).size() == 0);
    }

protected:

    QList<std::shared_ptr<Data>> dataList;
    QRunnable *cleanJob = nullptr;
};

struct WlrAndRhiTexture {
    // Raw pointers: the resources must be released in a specific order
    // (rhi texture, then wlr texture, then buffer), see RhiTextureManager::destroy.
    struct wlr_buffer *buffer = nullptr;
    wlr_texture *wlrTexture = nullptr;
    QRhiTexture *rhiTexture = nullptr;
};

class Q_DECL_HIDDEN RhiTextureManager : public DataManager<RhiTextureManager, WlrAndRhiTexture, QRhiTexture::Format, uint32_t, uint64_t, const QSize&>
{
    Q_OBJECT

    friend class DataManager;

    RhiTextureManager(QQuickWindow *owner)
        : DataManager<RhiTextureManager, WlrAndRhiTexture, QRhiTexture::Format, uint32_t, uint64_t, const QSize&>(owner) {
        Q_ASSERT(owner->findChildren<RhiTextureManager*>(Qt::FindDirectChildrenOnly).size() == 1);
    }

    static bool check(WlrAndRhiTexture *texture, QRhiTexture::Format, uint32_t drmFormat, uint64_t drmModifier, const QSize &size) {
        auto *buffer = texture->buffer;
        wlr_dmabuf_attributes attribs;
        if (!wlr_buffer_get_dmabuf(buffer, &attribs)) {
                qCWarning(lcWlRenderBuffer) << "Failed to get dmabuf attributes for texture" << texture << "with buffer" << buffer
                       << ", Can't check texture without dmabuf attributes";
            return false;
        }
        return attribs.format == drmFormat && attribs.modifier == drmModifier && texture->rhiTexture->pixelSize() == size;
    }

    WlrAndRhiTexture *create(QRhiTexture::Format format, uint32_t drmFormat, uint64_t drmModifier, const QSize &size) {
        auto ow = qobject_cast<WOutputRenderWindow*>(owner());
        auto texture = WRenderHelper::newTexture(ow->allocator(), ow->renderer(),
                                                 drmFormat, drmModifier, owner()->rhi(),
                                                 size, format, QRhiTexture::RenderTarget);
        if (!texture.rhiTexture)
            return nullptr;

        return new WlrAndRhiTexture{texture.buffer, texture.texture, texture.rhiTexture};
    }

    static void destroy(WlrAndRhiTexture *texture) {
        delete texture->rhiTexture;
        if (texture->wlrTexture)
            wlr_texture_destroy(texture->wlrTexture);
        if (texture->buffer)
            wlr_buffer_drop(texture->buffer);
        delete texture;
    }
};

class Q_DECL_HIDDEN RhiManager : public DataManager<RhiManager, void>
{
    Q_OBJECT
public:
    QRhi *rhi() const {
        return m_rhi->rhi;
    }

    QQuickGraphicsConfiguration graphicsConfiguration() const {
        return m_rhi->gc;
    }

    void sync(const QSize &pixelSize, QSGRootNode *rootNode,
              const QMatrix4x4 &matrix = {}, const QMatrix4x4 &baseProjectionMatrix = {},
              QSGRenderer *base = nullptr, const QVector2D &dpr = {}) {
        Q_ASSERT(!renderer->rootNode());

        if (base) {
            renderer->setDevicePixelRatio(base->devicePixelRatio());
            renderer->setDeviceRect(base->deviceRect());
            renderer->setViewportRect(base->viewportRect());

            // The m22 and m23 is control the z-order for depth test.
            // If have a base QSGRenderer, we should inherit the depth test from
            // baseProjectionMatrix.
            renderer->setProjectionMatrix(baseProjectionMatrix);
            renderer->setProjectionMatrixWithNativeNDC(base->projectionMatrixWithNativeNDC(0));
        } else {
            renderer->setDevicePixelRatio(1.0);
            renderer->setDeviceRect(QRect(QPoint(0, 0), pixelSize));
            renderer->setViewportRect(pixelSize);

            QRectF rect(QPointF(0, 0), QSizeF(pixelSize.width() / dpr.x(),
                                              pixelSize.height() / dpr.y()));
            renderer->setProjectionMatrixToRect(rect, rhi()->isYUpInNDC()
                                                          ? QSGRenderer::MatrixTransformFlipY
                                                          : QSGRenderer::MatrixTransformFlag {});
        }

        if (Q_UNLIKELY(!matrix.isIdentity())) {
            renderer->setProjectionMatrix(renderer->projectionMatrix(0) * matrix);
            renderer->setProjectionMatrixWithNativeNDC(renderer->projectionMatrixWithNativeNDC(0) * matrix);
        }

        renderer->setRootNode(rootNode);
    }

    bool preprocess(QRhiRenderTarget *rt, qreal &oldDPR, QRhiCommandBuffer* &oldCB,
                    const QVector<QRect> &nestedScissors = {}) {
        if (m_batchRenderer)
            m_batchRenderer->setNestedScissors(nestedScissors);
        QRhiCommandBuffer *cb = nullptr;
        if (rhi()->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess) {
            if (m_batchRenderer)
                m_batchRenderer->setNestedScissors({});
            return false;
        }
        Q_ASSERT(cb);

        renderer->setRenderTarget({ rt, rt->renderPassDescriptor(), cb });
        auto dc = static_cast<QSGDefaultRenderContext*>(context);
        oldDPR = dc->currentDevicePixelRatio();
        oldCB = dc->currentFrameCommandBuffer();
        context->prepareSync(renderer->devicePixelRatio(), cb, graphicsConfiguration());

        W_PRIVATE_BF_SET(*renderer, QSGRenderer_m_nodes_dont_preprocess_tag, k_m_is_rendering_bit, true);
        rendererPreprocess(renderer);

        return true;
    }

    bool render(qreal oldDPR, QRhiCommandBuffer* &oldCB, bool forceDepthTest = false) {
        Q_ASSERT(W_PRIVATE_BF_GET(*renderer, QSGRenderer_m_nodes_dont_preprocess_tag, k_m_is_rendering_bit));
        rendererRender(renderer);
        W_PRIVATE_BF_SET(*renderer, QSGRenderer_m_nodes_dont_preprocess_tag, k_m_is_rendering_bit, false);
        W_PRIVATE_BF_SET(*renderer, QSGRenderer_m_nodes_dont_preprocess_tag, k_m_changed_emitted_bit, false);

        context->prepareSync(oldDPR, oldCB, graphicsConfiguration());
        bool ok = false;

        do {
            if (forceDepthTest && Q_LIKELY(m_batchRenderer)) {
                if (auto sm = rendererShaderManager(m_batchRenderer)) {
                    if (Q_LIKELY(!sm->pipelineCache.isEmpty())) {
                        QVector<std::pair<QRhiGraphicsPipeline*, bool>> tmp;
                        tmp.reserve(sm->pipelineCache.size());

                        for (auto pipeline : std::as_const(sm->pipelineCache)) {
                            tmp.append(std::make_pair(pipeline, pipeline->hasDepthTest()));
                            pipeline->setDepthTest(true);
                        }
                        ok = rhi()->endOffscreenFrame() == QRhi::FrameOpSuccess;
                        Q_ASSERT(tmp.size() == sm->pipelineCache.size());
                        for (auto i : std::as_const(tmp))
                            i.first->setDepthTest(i.second);

                        break;
                    }
                }
            }

            ok = rhi()->endOffscreenFrame() == QRhi::FrameOpSuccess;
        } while (false);

        renderer->setRootNode(nullptr);
        if (m_batchRenderer)
            m_batchRenderer->setNestedScissors({});

        return ok;
    }

    inline bool render(QRhiRenderTarget *rt, bool forceDepthTest = false,
                       const QVector<QRect> &nestedScissors = {}) {
        qreal oldDPR;
        QRhiCommandBuffer *oldCB;

        if (!preprocess(rt, oldDPR, oldCB, nestedScissors))
            return false;

        return render(oldDPR, oldCB, forceDepthTest);
    }

private:
    friend class DataManager;

    RhiManager(QQuickWindow *owner)
        : DataManager<RhiManager, void>(owner) {
        Q_ASSERT(owner->findChildren<RhiManager*>(Qt::FindDirectChildrenOnly).size() == 1);
        std::unique_ptr<QOffscreenSurface> fallbackSurface(new QW::OffscreenSurface(nullptr));
        fallbackSurface->create();

        auto rhi = QSGRhiSupport::instance()->createRhi(owner, fallbackSurface.get());
        if (!rhi.rhi)
            return;
        Q_ASSERT(rhi.rhi->backend() == owner->rhi()->backend());
        m_rhi.reset(new Rhi());
        m_rhi->rhi = rhi.rhi;
        m_rhi->own = rhi.own;
        m_rhi->gc = owner->graphicsConfiguration();
        m_rhi->offscreenSurface = fallbackSurface.release();

        context = QQuickWindowPrivate::get(owner)->context;
        // Don't use RenderMode2D, when use this renderer on an exists renderTarget
        // we need to ensure the renderer don't overwrite the depth buffer, because
        // the exists renderTarget is using in the other QSGRenderer, maybe that
        // renderer is using depth test, and the other QSGRenderer is not finished render.
        // For an example: RhiNode to render its content nodes on an exists renderTarget.
        renderer = context->createRenderer(QSGRendererInterface::RenderMode2DNoDepthBuffer);
        m_batchRenderer = dynamic_cast<WSGBatchRenderer::Renderer*>(renderer);
        // This renderer only draws a small content/rotate tree into a known
        // target. Compositor damage belongs on the output pass.
        if (m_batchRenderer)
            m_batchRenderer->setDamageMode(WSGBatchRenderer::Renderer::DamageMode::Off);
    }

    ~RhiManager() override {
        delete renderer;
    }

    static bool check() {
        Q_UNREACHABLE();
        return true;
    }

    static void *create() {
        Q_UNREACHABLE();
        return nullptr;
    }

    static void destroy(void*) {
        Q_UNREACHABLE();
    }

    struct Rhi {
        QRhi *rhi;
        QOffscreenSurface *offscreenSurface;
        bool own;
        QQuickGraphicsConfiguration gc;

        ~Rhi() {
            if (!own)
                return;

            auto rhiSupport = QSGRhiSupport::instance();
            if (rhiSupport)
                rhiSupport->destroyRhi(rhi, gc);
            else
                delete rhi;

            delete offscreenSurface;
        }
    };

    QSGRenderContext *context;
    QSGRenderer *renderer;
    WSGBatchRenderer::Renderer *m_batchRenderer = nullptr;
    QScopedPointer<Rhi> m_rhi;
};

static QSizeF mapSize(const QRectF &source, const QMatrix4x4 &matrix)
{
    auto topLeft = matrix.map(source.topLeft());
    auto bottomLeft = matrix.map(source.bottomLeft());
    auto topRight = matrix.map(source.topRight());
    auto bottomRight = matrix.map(source.bottomRight());

    const qreal width1 = std::sqrt(std::pow(topRight.x() - topLeft.x(), 2)
                                   + std::pow(topRight.y() - topLeft.y(), 2));
    const qreal width2 = std::sqrt(std::pow(bottomRight.x() - bottomLeft.x(), 2)
                                   + std::pow(bottomRight.y() - bottomLeft.y(), 2));
    const qreal height1 = std::sqrt(std::pow(bottomLeft.x() - topLeft.x(), 2)
                                    + std::pow(bottomLeft.y() - topLeft.y(), 2));
    const qreal height2 = std::sqrt(std::pow(bottomRight.x() - topRight.x(), 2)
                                    + std::pow(bottomRight.y() - topRight.y(), 2));

    QSizeF size;
    size.setWidth(std::max(width1, width2));
    size.setHeight(std::max(height1, height2));

    return size;
}

inline static void restoreChildNodesTo(QSGNode *node, QSGNode *realParent) {
    Q_ASSERT(realParent->firstChild() == node->firstChild());
    Q_ASSERT(realParent->lastChild() == node->lastChild());

    WQmlHelper::QSGNode_subtreeRenderableCount(node) = 0;
    WQmlHelper::QSGNode_firstChild(node) = nullptr;
    WQmlHelper::QSGNode_lastChild(node) = nullptr;

    node = realParent->firstChild();
    do {
        WQmlHelper::QSGNode_parent(node) = realParent;
        node = node->nextSibling();
    } while (node);
}

inline static void overrideChildNodesTo(QSGNode *node, QSGNode *newParent) {
    Q_ASSERT(newParent->childCount() == 0);
    Q_ASSERT(node->firstChild());
    WQmlHelper::QSGNode_subtreeRenderableCount(newParent) = 0;
    WQmlHelper::QSGNode_firstChild(newParent) = node->firstChild();
    WQmlHelper::QSGNode_lastChild(newParent) = node->lastChild();

    node = newParent->firstChild();
    do {
        WQmlHelper::QSGNode_parent(node) = newParent;
        node->markDirty(QSGNode::DirtyNodeAdded);
        node = node->nextSibling();
    } while (node);
}

class Q_DECL_HIDDEN RhiNode : public WRenderBufferNode {
public:
    RhiNode(QQuickItem *item)
        : WRenderBufferNode(item, new Texture)
    {

    }

    ~RhiNode() {
        destroy();
    }

    wlr_buffer *debugBuffer() const override {
        auto t = texture.lock();
        return (t && t->data) ? t->data->buffer : nullptr;
    }

    void updateCopyInfo(const QPoint &sourcePos, const QRect &copyRect,
                        const QSize &targetSize, const QSize &textureSize)
    {
        m_copyInfo.sourcePos = sourcePos;
        m_copyInfo.copyRect = copyRect;
        m_copyInfo.targetSize = targetSize;
        m_copyInfo.textureSize = textureSize;
        m_copyInfo.scenePos = m_item ? m_item->mapToScene(QPointF(0, 0)) : QPointF();
        m_copyInfo.itemSize = m_rect.size();
        m_copyInfo.devicePixelRatio = effectiveDevicePixelRatio();
        m_copyInfo.expansion = m_damageExpansion;
        m_copyInfo.hasContent = contentNode != nullptr;
        m_copyInfo.valid = true;
        // The blur samples the item rect grown by the expansion, in target
        // pixels: this is the region a backdrop change has to repaint whole.
        const QRectF sampleLocal = m_rect.marginsAdded(m_damageExpansion);
        const QPointF sampleTopLeft = renderMatrix.map(sampleLocal.topLeft()) * devicePixelRatio;
        const QPointF sampleBottomRight = renderMatrix.map(sampleLocal.bottomRight()) * devicePixelRatio;
        m_copyInfo.sampleRect = QRect(sampleTopLeft.toPoint(), sampleBottomRight.toPoint());
        m_copyInfo.scissors = { };
        if (auto *bufferRenderer = maybeBufferRenderer()) {
            if (auto *batch = bufferRenderer->batchRenderer())
                m_copyInfo.scissors = batch->damageScissors();
        }
    }

    StateFlags changedStates() const override {
        // The nested pass draws into its own target with its own viewport and
        // clip scissor, and the content's pipeline changes blend/depth/cull
        // (and may change the color mask). Report them so the enclosing
        // renderer re-applies its state instead of assuming it is unchanged.
        if (Q_UNLIKELY(renderData && !contentNode))
            return RenderTargetState | ViewportState | ScissorState;

        if (contentNode)
            return ViewportState | ScissorState;

        return {0};
    }

    // This node samples the framebuffer behind it, so it must be drawn in
    // strict painter's order. DepthAwareRendering lets the batch renderer take
    // its optimized path, which draws opaque siblings that are in front of
    // this node first; the copy would then contain content that is above the
    // blitter and the blur would show it. The flag is only a hint, dropping it
    // costs the optimized path and nothing else.
    RenderingFlags flags() const override {
        if (Q_UNLIKELY(!contentNode))
            return BoundedRectRendering;

        return { };
    }

    void releaseResources() override {
        destroy();
    }

    QRhiTexture *currentRenderTexture() const {
        auto rt = renderTarget();
        if (rt->resourceType() != QRhiResource::TextureRenderTarget)
            return nullptr;
        auto rhiRT = static_cast<QRhiTextureRenderTarget*>(rt);
        auto rtDesc = rhiRT->description();
        if (rtDesc.colorAttachmentCount() < 1)
            return nullptr;
        return rtDesc.colorAttachmentAt(0)->texture();
    }

    inline WBufferRenderer *maybeBufferRenderer() const {
        const auto currentRenderer = renderWindow()->currentRenderer();
        if (!currentRenderer || !currentRenderer->renderer())
            return nullptr;
        return renderTarget() == currentRenderer->renderer()->renderTarget().rt
                   ? currentRenderer
                   : nullptr;
    }

    void prepare() override {
        contentNode = nullptr;

        if (Q_UNLIKELY(!m_item || !m_item->window())) {
            reset();
            return;
        }

        auto window = renderWindow();
        auto ct = currentRenderTexture();
        if (!ct) {
            reset();
            return;
        }

        auto buffer = WRenderHelper::lookupBuffer(ct);
        if (!buffer) {
            reset();
            return;
        }

        wlr_dmabuf_attributes attribs;
        if (!wlr_buffer_get_dmabuf(buffer, &attribs)) {
            reset();
            return;
        }

        const auto currentRenderer = maybeBufferRenderer();
        // TODO: Apple viewport to matrix, needs get QSGRenderer
        renderMatrix = currentRenderer
                           ? currentRenderer->currentWorldTransform() * (*this->matrix())
                           : *this->matrix();
        devicePixelRatio = effectiveDevicePixelRatio();
        const auto oldManager = manager;
        manager = RhiTextureManager::resolveByOwner(manager, window);

        if (oldManager != manager) {
            sgTexture()->setTexture(nullptr);
            if (oldManager)
                oldManager->release(texture);
            texture.reset();
        }

        Q_ASSERT(ct->rhi() == window->rhi());
        rhi = rhi->resolveByOwner(rhi, window);
        Q_ASSERT(rhi);

        // QMatrix4x4::optimize() represents a 180-degree rotation as negative scales.
        const auto &matrix = renderMatrix;
        const bool needsTransform = matrix.flags().testAnyFlags(QMatrix4x4::Rotation2D | QMatrix4x4::Rotation)
            || matrix(0, 0) < 0 || matrix(1, 1) < 0;
        QSize pixelSize;

        if (needsTransform) {
            const QSizeF size = mapSize(m_rect, renderMatrix) * devicePixelRatio;
            if (size.isEmpty()) {
                reset();
                return;
            }

            pixelSize = size.toSize();

            if (!renderData) {
                renderData.reset(new RenderData);

                renderData->imageNode = window->createImageNode();
                renderData->imageNode->setFlag(QSGNode::OwnedByParent);
                renderData->imageNode->setOwnsTexture(false);
                renderData->texture.setOwnsTexture(false);
                renderData->imageNode->setTexture(&renderData->texture);
                renderData->rootNode.appendChildNode(renderData->imageNode);
            }
        } else {
            renderData.reset();

            QSizeF size = renderMatrix.mapRect(m_rect).size() * devicePixelRatio;
            if (!size.isValid()) {
                reset();
                return;
            }

            pixelSize = size.toSize();
        }

        {
            auto format = attribs.format;
            auto modifier = attribs.modifier;
            texture = manager->resolve(texture, ct->format(), std::move(format),
                                       std::move(modifier), pixelSize);
        }
        if (Q_UNLIKELY(texture.expired())) {
            reset();
            return;
        }
        auto tex = texture.lock();
        Q_ASSERT(tex->data);

        if (sgTexture()->rhiTexture() != tex->data->rhiTexture) {
            sgTexture()->setTexture(tex->data->rhiTexture);
            doNotifyTextureChanged();
        }

        if (renderData) {
            QRhiTexture *need = tex->data->rhiTexture;
            QRhiTexture *have = nullptr;
            if (renderData->rt) {
                const auto desc = renderData->rt->description();
                if (desc.colorAttachmentCount() > 0)
                    have = desc.colorAttachmentAt(0)->texture();
            }
            if (!renderData->rt || have != need) {
                QRhiTextureRenderTargetDescription rtDesc(need);
                const auto flags = QRhiTextureRenderTarget::PreserveColorContents
                    | QRhiTextureRenderTarget::PreserveDepthStencilContents;
                auto newRT = rhi->rhi()->newTextureRenderTarget(rtDesc, flags);
                newRT->setRenderPassDescriptor(newRT->newCompatibleRenderPassDescriptor());
                if (!newRT->create()) {
                    delete newRT;
                    return;
                }

                renderData->rt.reset(newRT);
            }
        }

        if (m_content) {
            auto rootNode = WQmlHelper::getRootNode(m_content);
            if (rootNode && rootNode->firstChild()) {
                contentNode = rootNode;
            }
        }
    }

    void render([[maybe_unused]] const RenderState *state) override {
        auto tex = texture.lock();
        if (Q_UNLIKELY(!tex))
            return;
        auto rhiTexture = tex->data->rhiTexture;

        auto ct = currentRenderTexture();
        Q_ASSERT(ct);

        // Every draw copies the compositor pixels under this blitter. The
        // damage pass repaints the blur's whole sample region first, so the
        // source is already the backdrop and nothing has to survive across
        // frames.
        qCDebug(lcWlRenderBuffer) << "extra-QRhi"
                                  << (renderData ? "rotate-blit" : "copyTexture")
                                  << rhiTexture->pixelSize()
                                  << "blitter" << debugLabel()
                                  << "rect" << m_rect;
        if (renderData) {
            renderData->texture.setTexture(ct);
            renderData->texture.setTextureSize(ct->pixelSize());

            const QPointF sourcePos = renderMatrix.map(m_rect.topLeft());
            updateCopyInfo(sourcePos.toPoint(), {}, ct->pixelSize(), rhiTexture->pixelSize());
            renderData->imageNode->setRect(QRectF(-(devicePixelRatio - 1) * sourcePos, ct->pixelSize()));

            rhi->sync(rhiTexture->pixelSize(), &renderData->rootNode, renderMatrix.inverted(), {}, nullptr,
                      {rhiTexture->pixelSize().width() / float(m_rect.width() * devicePixelRatio),
                       rhiTexture->pixelSize().height() / float(m_rect.height() * devicePixelRatio)});
            if (!rhi->render(renderData->rt.get())) {
                qCDebug(lcWlRenderBuffer) << "extra-QRhi rotate-blit failed"
                                          << rhiTexture->pixelSize();
                return;
            }
        } else {
            const QPoint sourcePos = (renderMatrix.map(m_rect.topLeft()) * devicePixelRatio).toPoint();
            const QRect sourceTextureRect(sourcePos, rhiTexture->pixelSize());
            const QRect renderTargetRect(QPoint(0, 0), ct->pixelSize());
            const QRect copySourceRect = sourceTextureRect.intersected(renderTargetRect);
            if (copySourceRect.isEmpty()) {
                qCDebug(lcWlRenderBuffer) << "extra-QRhi copy skipped, empty source"
                                          << sourceTextureRect << "rt" << renderTargetRect;
                return;
            }
            updateCopyInfo(sourcePos, copySourceRect, ct->pixelSize(), rhiTexture->pixelSize());

            auto rhi = this->rhi->rhi();
            auto rub = rhi->nextResourceUpdateBatch();
            QRhiTextureCopyDescription desc;
            desc.setPixelSize(copySourceRect.size());
            desc.setSourceTopLeft(copySourceRect.topLeft());
            desc.setDestinationTopLeft(copySourceRect.topLeft() - sourcePos);
            rub->copyTexture(rhiTexture, ct, desc);

            QRhiCommandBuffer *cb = nullptr;
            if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess) {
                qCDebug(lcWlRenderBuffer) << "extra-QRhi beginOffscreenFrame failed"
                                          << rhiTexture->pixelSize();
                return;
            }
            Q_ASSERT(cb);

            // TODO: needs vkCmdPipelineBarrier?
            cb->resourceUpdate(rub);
            if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess) {
                qCDebug(lcWlRenderBuffer) << "extra-QRhi endOffscreenFrame failed"
                                          << rhiTexture->pixelSize();
                return;
            }
        }

        if (sgTexture()->rhiTexture() != rhiTexture)
            sgTexture()->setTexture(rhiTexture);
        doNotifyTextureChanged();

        if (contentNode) {
            Q_ASSERT(renderTarget()->resourceType() == QRhiResource::TextureRenderTarget);
            const QVector<QRect> nestedScissors =
                WSGBatchRenderer::renderStateScissorRects(state);
            auto textureRT = static_cast<QRhiTextureRenderTarget*>(renderTarget());
            auto saveFlags = textureRT->flags();
            textureRT->setFlags(QRhiTextureRenderTarget::PreserveColorContents
                                | QRhiTextureRenderTarget::PreserveDepthStencilContents);
            auto currentRenderer = maybeBufferRenderer();
            // If the source renderer enable depth test, we should enable depth test also,
            // to ensure the contentNode's z order on RenderMode2DNoDepthBuffer render mode.
            const bool forceDepthTest = currentRenderer && currentRenderer->batchRenderer()
                                   && rendererUseDepthBuffer(currentRenderer->batchRenderer());
            if (clipList() || inheritedOpacity() < 1.0) {
                if (!node)
                    node.reset(new Node);

                node->opacityNode.setOpacity(inheritedOpacity());
                node->transformNode.setMatrix(*this->matrix());

                QSGNode *childContainer = &node->opacityNode;
                if (clipList()) {
                    if (!node->clipNode) {
                        node->clipNode = new QQuickDefaultClipNode(QRectF(0, 0, 65535, 65535));
                        node->clipNode->setFlag(QSGNode::OwnedByParent, false);
                        node->clipNode->setClipRect(node->clipNode->rect());
                        node->clipNode->update();

                        node->rootNode.reparentChildNodesTo(node->clipNode);
                        node->rootNode.appendChildNode(node->clipNode);
                    }
                } else {
                    if (node->clipNode)
                        node->clipNode->reparentChildNodesTo(&node->rootNode);

                    delete node->clipNode;
                    node->clipNode = nullptr;
                }

                overrideChildNodesTo(contentNode, childContainer);

                rhi->sync(ct->pixelSize(), &node->rootNode, {}, *projectionMatrix(),
                          currentRenderer ? currentRenderer->renderer() : nullptr);
                qreal oldDPR;
                QRhiCommandBuffer *oldCB;
                if (rhi->preprocess(textureRT, oldDPR, oldCB, nestedScissors)) {
                    if (node->clipNode) {
                        if (!node->clipNode->clipList()) {
                            node->clipNode->setRendererClipList(clipList());
                        } else {
                            auto lastClipNode = node->clipNode->clipList();
                            while (auto cliplist = lastClipNode->clipList())
                                lastClipNode = cliplist;
                            Q_ASSERT(lastClipNode->clipList());
                            const_cast<QSGClipNode*>(lastClipNode)->setRendererClipList(clipList());
                        }
                    }

                    rhi->render(oldDPR, oldCB, forceDepthTest);
                }
                restoreChildNodesTo(childContainer, contentNode);
            } else {
                node.reset();
                rhi->sync(ct->pixelSize(), contentNode, *this->matrix(), *projectionMatrix(),
                          currentRenderer ? currentRenderer->renderer() : nullptr);
                rhi->render(textureRT, forceDepthTest, nestedScissors);
            }

            textureRT->setFlags(saveFlags);
        }
    }

private:
    void reset(bool notifyTexture = true) {
        if (renderData)
            renderData->rt.reset();

        if (!sgTexture()->rhiTexture() && notifyTexture)
            doNotifyTextureChanged();
        sgTexture()->setTexture(nullptr);
        if (!texture.expired() && manager)
            manager->release(texture.lock());
        texture.reset();
    }

    void destroy() {
        reset(false);
        renderData.reset();
        node.reset();
        manager = nullptr;
        texture.reset();
    }

    DataManagerPointer<RhiTextureManager> manager;
    std::weak_ptr<RhiTextureManager::Data> texture;
    DataManagerPointer<RhiManager> rhi;
    QMatrix4x4 renderMatrix;
    qreal devicePixelRatio;

    struct Node {
        Node() {
            transformNode.setFlag(QSGNode::OwnedByParent, false);
            opacityNode.setFlag(QSGNode::OwnedByParent, false);
            rootNode.setFlag(QSGNode::OwnedByParent, false);
            transformNode.appendChildNode(&opacityNode);
            rootNode.appendChildNode(&transformNode);
        }

        QSGRootNode rootNode;
        QSGTransformNode transformNode;
        QSGOpacityNode opacityNode;
        QQuickDefaultClipNode *clipNode = nullptr;
    };

    std::unique_ptr<Node> node;
    QSGRootNode *contentNode = nullptr;

    struct RenderData {
        struct QRhiTextureRenderTargetDeleter {
            inline void operator()(QRhiTextureRenderTarget *pointer) const {
                if (pointer) {
                    delete pointer->renderPassDescriptor();
                    pointer->setRenderPassDescriptor(nullptr);
                    pointer->deleteLater();
                }
            }
        };

        std::unique_ptr<QRhiTextureRenderTarget, QRhiTextureRenderTargetDeleter> rt;
        QSGRootNode rootNode;
        QSGImageNode *imageNode = nullptr;
        QSGPlainTexture texture;
    };

    std::unique_ptr<RenderData> renderData;

    struct Texture : public QSGDynamicTexture {
        void setTexture(QRhiTexture *texture) {
            if (texture)
                m_textureSize = texture->pixelSize();
            m_texture = texture;
        }

        bool updateTexture() override {
            return true;
        }

        qint64 comparisonKey() const override {
            if (m_texture)
                return qint64(m_texture);

            return qint64(this);
        }

        QRhiTexture *rhiTexture() const override {
            return m_texture;
        }

        QSize textureSize() const override {
            return m_textureSize;
        }

        bool hasAlphaChannel() const override {
            return true;
        }

        bool hasMipmaps() const override {
            return mipmapFiltering() != QSGTexture::None;
        }

        QRhiTexture *m_texture = nullptr;
        QSize m_textureSize;
    };

    inline Texture *sgTexture() const {
        return static_cast<Texture*>(m_texture.get());
    }
};

QSGTexture *WRenderBufferNode::texture() const
{
    return m_texture.data();
}

WRenderBufferNode *WRenderBufferNode::createRhiNode(QQuickItem *item)
{
    auto node = new RhiNode(item);
    return node;
}

class Q_DECL_HIDDEN SoftwareNode : public WRenderBufferNode {
public:
    SoftwareNode(QQuickItem *item)
        : WRenderBufferNode(item, new QSGPlainTexture)
    {
        texture()->setOwnsTexture(false);
        // Ensuse always render on software renderer
        texture()->setHasAlphaChannel(true);
    }

    ~SoftwareNode() {
        destroy();
    }

    void releaseResources() override {
        destroy();
    }

    QImage toImage() const override
    {
        return image ? *image : QImage();
    }

    void render([[maybe_unused]] const RenderState *state) override {
        auto window = renderWindow();
        if (!window)
            return;
        QSGRendererInterface *rif = window->rendererInterface();
        QPainter *p = static_cast<QPainter *>(rif->getResource(window,
                                                               QSGRendererInterface::PainterResource));
        Q_ASSERT(p);

        // QSGRenderNode::matrix() is the live item-to-root transform for
        // this render().
        if (const QMatrix4x4 *nodeMatrix = matrix())
            m_sceneMatrix = *nodeMatrix;
        const auto matrix = m_sceneMatrix;

        const bool hasRotation = matrix.flags().testAnyFlags(QMatrix4x4::Rotation2D | QMatrix4x4::Rotation);
        QSizeF size;

        if (hasRotation) {
            size = mapSize(m_rect, matrix);
        } else {
            size = matrix.mapRect(m_rect).size();
        }

        if (size.isEmpty()) {
            reset();
            return;
        }

        const qreal dpr = effectiveDevicePixelRatio();
        size *= dpr;
        const QSize pixelSize = size.toSize();
        const auto device = p->device();

        QImage sourceImage;
        QPixmap sourcePixmap;

        if (Q_LIKELY(device->devType() == QInternal::CustomRaster)) {
            auto rt = static_cast<WImageRenderTarget*>(device);
            sourceImage = rt->operator const QImage &();
        } else if (device->devType() == QInternal::Image) {
            sourceImage = *static_cast<QImage*>(device);
        } else if (device->devType() == QInternal::Pixmap) {
            sourcePixmap = *static_cast<QPixmap*>(device);
        } else {
            return;
        }

        const QImage::Format format = sourceImage.isNull()
            ? QImage::Format_RGB30
            : sourceImage.format();
        if (!image || image->size() != pixelSize || image->format() != format)
            image = std::make_unique<QImage>(pixelSize, format);

        painter.begin(image.get());
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        auto transform = matrix.toTransform().inverted();
        QTransform resetPos;
        resetPos.translate((dpr - 1) * transform.dx(),
                           (dpr - 1) * transform.dy());
        painter.setTransform(transform * resetPos);

        // TODO: copy damage area from the previous frame
        if (Q_UNLIKELY(sourceImage.isNull())) {
            painter.drawPixmap(sourcePixmap.rect(), sourcePixmap, sourcePixmap.rect());
        } else {
            painter.drawImage(sourceImage.rect(), sourceImage, sourceImage.rect());
        }

        painter.end();

        texture()->setImage(*image);
        // Ensuse always render on software renderer
        texture()->setHasAlphaChannel(true);
        doNotifyTextureChanged();
    }

private:
    inline QSGPlainTexture *texture() const {
        return static_cast<QSGPlainTexture*>(m_texture.get());
    }

    void reset(bool notifyTexture = true) {
        if (!texture()->image().isNull() && notifyTexture)
            doNotifyTextureChanged();
        texture()->setTexture(nullptr);
        image.reset();
    }

    void destroy() {
        reset(false);
    }

    friend class WRenderBufferNode;
    std::unique_ptr<QImage> image;
    QPainter painter;
};

WRenderBufferNode *WRenderBufferNode::createSoftwareNode(QQuickItem *item)
{
    auto node = new SoftwareNode(item);
    return node;
}

QRectF WRenderBufferNode::rect() const
{
    if (!m_item)
        return QRectF();
    return QRectF(0, 0, m_item->width(), m_item->height());
}

WRenderBufferNode::RenderingFlags WRenderBufferNode::flags() const
{
    return BoundedRectRendering | DepthAwareRendering;
}

void WRenderBufferNode::resize(const QSizeF &size)
{
    if (m_size == size)
        return;
    m_size = size;
    m_rect = QRectF(QPointF(0, 0), m_size);
    // The damage graph derives this blitter's backdrop bounds from the node
    // geometry; without a geometry mark it keeps the previous size and the
    // area added by a resize is never repainted.
    markDirty(DirtyGeometry);
}

void WRenderBufferNode::setDamageExpansion(const QMargins &margins)
{
    const QMargins clamped(qMax(0, margins.left()), qMax(0, margins.top()),
                           qMax(0, margins.right()), qMax(0, margins.bottom()));
    if (m_damageExpansion == clamped)
        return;
    m_damageExpansion = clamped;
    markDirty(DirtyGeometry);
}

void WRenderBufferNode::setDamageExpansion(int px)
{
    setDamageExpansion(QMargins(px, px, px, px));
}

void WRenderBufferNode::setContentItem(QQuickItem *item)
{
    if (m_content == item)
        return;
    m_content = item;
    markDirty(DirtyMaterial);
}

void WRenderBufferNode::setTextureChangedCallback(TextureChangedNotifer callback, void *data)
{
    m_renderCallback = callback;
    m_callbackData = data;
}

WOutputRenderWindow *WRenderBufferNode::renderWindow() const
{
    Q_ASSERT(m_item);
    auto rw = qobject_cast<WOutputRenderWindow*>(m_item->window());
    Q_ASSERT(rw);
    return rw;
}

qreal WRenderBufferNode::effectiveDevicePixelRatio() const
{
    auto window = renderWindow();
    auto renderer = window->currentRenderer();
    if (!renderer)
        return window->effectiveDevicePixelRatio();
    auto sgRenderer = renderer->renderer();
    if (!sgRenderer || sgRenderer->renderTarget().rt != renderTarget())
        return window->effectiveDevicePixelRatio();

    return renderer->devicePixelRatio();
}

QString WRenderBufferNode::debugLabel() const
{
    if (!m_item)
        return QStringLiteral("(no item)");

    static const QSet<QString> kGeneric{
        QStringLiteral("blitter"),
        QStringLiteral("root"),
        QStringLiteral("content"),
        QStringLiteral("contentLoader"),
        QStringLiteral("background"),
        QStringLiteral("parent"),
    };

    QStringList names;
    for (QQuickItem *it = m_item; it; it = it->parentItem()) {
        if (QQmlContext *ctx = qmlContext(it)) {
            const QString id = ctx->nameForObject(it);
            if (!id.isEmpty() && !kGeneric.contains(id) && !names.contains(id))
                names.append(id);
        }
        const QString objName = it->objectName();
        if (!objName.isEmpty() && !kGeneric.contains(objName) && !names.contains(objName))
            names.append(objName);
        if (names.size() >= 4)
            break;
    }

    QString type = QString::fromUtf8(m_item->metaObject()->className());
    const int qmlType = type.indexOf(QLatin1String("_QMLTYPE_"));
    if (qmlType > 0)
        type.truncate(qmlType);
    const int qmlId = type.indexOf(QLatin1String("_QML_"));
    if (qmlId > 0)
        type.truncate(qmlId);

    const QString size = QStringLiteral("%1x%2")
                                 .arg(qRound(m_item->width()))
                                 .arg(qRound(m_item->height()));
    if (names.isEmpty())
        return type + QLatin1Char(' ') + size;
    return names.join(QLatin1Char('/')) + QLatin1Char(' ') + type + QLatin1Char(' ') + size;
}

void WRenderBufferNode::destroyWindowDataManagers(QQuickWindow *window)
{
    if (!window)
        return;

    // DataManagerBase has no Q_OBJECT. Copy the list: delete mutates children().
    const QObjectList children = window->children();
    for (QObject *child : children) {
        if (dynamic_cast<DataManagerBase*>(child))
            delete child;
    }
}

static QMutex s_liveNodesMutex;
static QList<WRenderBufferNode *> s_liveNodes;

QList<WRenderBufferNode *> WRenderBufferNode::liveNodes()
{
    QMutexLocker locker(&s_liveNodesMutex);
    return s_liveNodes;
}

static bool itemIsInside(QQuickItem *item, QQuickItem *root)
{
    for (auto *it = item; it; it = it->parentItem()) {
        if (it == root)
            return true;
    }
    return false;
}

static QJsonArray scissorsToJson(const QVector<QRect> &scissors)
{
    QJsonArray array;
    for (const QRect &r : scissors)
        array.append(QJsonArray{r.x(), r.y(), r.width(), r.height()});
    return array;
}

int WRenderBufferNode::dumpTextures(QQuickWindow *window, const QString &dir,
                                    QQuickItem *rootItem)
{
    auto *rw = qobject_cast<WOutputRenderWindow *>(window);
    if (!rw || dir.isEmpty() || !QDir().mkpath(dir))
        return 0;

    // Render thread only: the nodes live on the scene-graph thread and their
    // textures are backed by dmabuf buffers that need the renderer's context.
    const auto nodes = liveNodes();
    QFile json(QDir(dir).filePath(QStringLiteral("nodes.jsonl")));
    if (!json.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return 0;

    int index = 0;
    int dumped = 0;
    for (auto *node : nodes) {
        if (!node)
            continue;
        if (rootItem && !itemIsInside(node->debugItem(), rootItem))
            continue;
        const auto info = node->copyInfo();
        const QString label = node->debugLabel();
        QString file;
        if (auto *buffer = node->debugBuffer()) {
            QString name = label;
            name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]+")),
                         QStringLiteral("_"));
            file = QStringLiteral("%1-%2.png").arg(index, 3, 10, QLatin1Char('0')).arg(name);
            const auto result = WBufferDumper::dumpBufferToFile(buffer, rw->renderer(),
                                                                QDir(dir).filePath(file));
            if (result != WBufferDumper::DumpResult::Success)
                file.clear();
        }
        const QJsonObject object {
            {QStringLiteral("index"), index},
            {QStringLiteral("label"), label},
            {QStringLiteral("file"), file},
            {QStringLiteral("rendered"), info.valid},
            {QStringLiteral("hasEffectContent"), info.hasContent},
            {QStringLiteral("scenePos"), QJsonArray{info.scenePos.x(), info.scenePos.y()}},
            {QStringLiteral("itemSize"), QJsonArray{info.itemSize.width(), info.itemSize.height()}},
            {QStringLiteral("devicePixelRatio"), info.devicePixelRatio},
            {QStringLiteral("textureSize"), QJsonArray{info.textureSize.width(), info.textureSize.height()}},
            {QStringLiteral("targetSize"), QJsonArray{info.targetSize.width(), info.targetSize.height()}},
            {QStringLiteral("copyRect"), QJsonArray{info.copyRect.x(), info.copyRect.y(),
                                                    info.copyRect.width(), info.copyRect.height()}},
            {QStringLiteral("sourcePos"), QJsonArray{info.sourcePos.x(), info.sourcePos.y()}},
            {QStringLiteral("damageExpansion"), QJsonArray{info.expansion.left(), info.expansion.top(),
                                                           info.expansion.right(), info.expansion.bottom()}},
            {QStringLiteral("sampleRect"), QJsonArray{info.sampleRect.x(), info.sampleRect.y(),
                                                      info.sampleRect.width(), info.sampleRect.height()}},
            {QStringLiteral("scissors"), scissorsToJson(info.scissors)},
        };
        json.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
        json.write("\n");
        ++index;
        if (!file.isEmpty())
            ++dumped;
    }
    return dumped;
}

WRenderBufferNode::WRenderBufferNode(QQuickItem *item, QSGTexture *texture)
    : m_item(item)
    , m_texture(texture)
{
    QMutexLocker locker(&s_liveNodesMutex);
    s_liveNodes.append(this);
}

WRenderBufferNode::~WRenderBufferNode()
{
    QMutexLocker locker(&s_liveNodesMutex);
    s_liveNodes.removeOne(this);
}

WAYLIB_SERVER_END_NAMESPACE

#include "wrenderbuffernode.moc"
