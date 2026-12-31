// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "woutputrenderwindow.h"
#include <chrono>
#include <cstdlib>
#include "woutput.h"
#include "woutputhelper.h"
#include "wrenderhelper.h"
#include "wbackend.h"
#include "woutputviewport.h"
#include "woutputviewport_p.h"
#include "wqmlhelper_p.h"
#include "woutputlayer.h"
#include "wbufferrenderer_p.h"
#include "private/woutputbufferrenderer_p.h"
#include "wquicktextureproxy.h"
#include "wpointer.h"
#include "wscoplistener.h"
#include "weventjunkman.h"
#include "winputdevice.h"
#include "wseat.h"
#include "wayliblogging.h"
#include "wsgcontext_p.h"
#include "private/wregionhighlightitem_p.h"
#include "scenegraph/wsgdamagelog_p.h"
#include "wsgdamagenode_p.h"
#include "wsgdamagetracker_p.h"
#include "wrenderbuffernode_p.h"
#include "wsgbatchrenderer_p.h"
#include "private/wprivateaccessor_p.h"

#include "platformplugin/qwlrootsintegration.h"
#include "platformplugin/qwlrootscreen.h"
#include "platformplugin/qwlrootswindow.h"
#include "platformplugin/types.h"

#include <wlr_all.h>

#include <QAnimationDriver>
#include <QOffscreenSurface>
#include <QSharedPointer>
#include <QQuickRenderControl>
#include <QOpenGLFunctions>
#include <QSGSimpleRectNode>
#include <QRunnable>
#include <algorithm>
#include <memory>
#include <vector>

#include <private/qsgrenderer_p.h>
#include <private/qsgsoftwarerenderer_p.h>
#include <private/qquickanimatorcontroller_p.h>
#include <private/qquickwindow_p.h>
#include <private/qquickrendercontrol_p.h>
#include <private/qrhi_p.h>
#include <private/qsgrhisupport_p.h>
#include <private/qquicktranslate_p.h>
#include <private/qquickitem_p.h>
#include <private/qsgabstractrenderer_p.h>
#include <private/qpainter_p.h>
#include <private/qquickrectangle_p.h>

#include <drm_fourcc.h>
#include <limits>

using QQuickAnimCtrl_AnimRoots_t = QHash<QAbstractAnimationJob *, QSharedPointer<QAbstractAnimationJob>>;
W_DECLARE_PRIVATE_MEMBER(QQuickAnimCtrl_m_animationRoots_tag, QQuickAnimatorController, m_animationRoots, QQuickAnimCtrl_AnimRoots_t);

using QQuickAnimCtrl_RunningAnimators_t = QSet<QQuickAnimatorJob *>;
W_DECLARE_PRIVATE_MEMBER(QQuickAnimCtrl_m_runningAnimators_tag, QQuickAnimatorController, m_runningAnimators, QQuickAnimCtrl_RunningAnimators_t);

W_DECLARE_PRIVATE_MEMBER(QQuickAnimCtrl_m_window_tag, QQuickAnimatorController, m_window, QQuickWindow*);

WAYLIB_SERVER_BEGIN_NAMESPACE

// Call it before any wlroots render to clean up the GL state in Qt.
// If you don't do this, there will be tearing, flickering and other graphics problems
inline static void resetGlState()
{
#ifndef QT_NO_OPENGL
    // Clear OpenGL state for wlroots, the states is set by Qt, But it is will
    // effect to wlroots's gles renderer.
    if (WRenderHelper::getGraphicsApi() == QSGRendererInterface::OpenGL) {
        // If not reset, you will get a warning from Mesa(enable MESA_DEBUG):
        // Mesa: warning: Received negative int32 vertex buffer offset. (driver limitation)
        glBindBuffer(GL_ARRAY_BUFFER, GL_NONE);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, GL_NONE);
        glDisable(GL_DEPTH_TEST);
    }
#endif
}

class Q_DECL_HIDDEN BufferRendererProxy : public WQuickTextureProxy
{
public:
    BufferRendererProxy(QQuickItem *parent = nullptr)
        : WQuickTextureProxy(parent) {}

    inline WBufferRenderer *renderer() const {
        auto r = qobject_cast<WBufferRenderer*>(sourceItem());
        if (sourceItem())
            Q_ASSERT(r);
        return r;
    }

    void setRenderer(WBufferRenderer *renderer) {
        auto oldRenderer = this->renderer();
        if (oldRenderer == renderer)
            return;
        if (oldRenderer)
            oldRenderer->unlockCacheBuffer(this);
        if (renderer)
            renderer->lockCacheBuffer(this);
        setSourceItem(renderer);
    }

private:
    using WQuickTextureProxy::setSourceItem;
};

class OutputLayer;
class Q_DECL_HIDDEN OutputHelper : public WOutputHelper
{
    friend class WOutputRenderWindowPrivate;
public:
    struct Q_DECL_HIDDEN LayerData {
        LayerData(OutputLayer *l, wlr_output_layer *layer)
            : layer(l)
            , wlrLayer(layer)
        {

        }
        ~LayerData() {
            if (debugRectangle)
                delete debugRectangle;

            if (renderer)
                renderer->deleteLater();

            if (wlrLayer) {
                wlr_output_layer_destroy(wlrLayer);
                wlrLayer = nullptr;
            }
        }

        OutputLayer *layer;
        wlr_output_layer * wlrLayer;
        QPointer<WOutputBufferRenderer> renderer;

        QRectF mapRect;
        QRectF noClipMapRect;
        QRect mapToOutput;
        QSize pixelSize;
        QMatrix4x4 renderMatrix;
        qreal dpr = 1.0;
        std::shared_ptr<WSGViewport> viewport = std::make_shared<WSGViewport>();
        QPointer<QQuickItem> debugRectangle;

        inline void clearCachedGeometry() {
            mapRect = QRectF();
            noClipMapRect = QRectF();
            mapToOutput = {};
        }

        // for proxy
        LayerData *mapFromLayer = nullptr; // check mapFrom before use
        QPointer<OutputHelper> mapFrom;
        QPointer<QQuickItem> mapTo;
    };

    OutputHelper(WOutputViewport *output, WOutputRenderWindow *parent)
        : WOutputHelper(output->output(), parent)
        , m_output(output)
    {

    }

    ~OutputHelper()
    {
        if (!m_layerProxys.isEmpty() || m_output || m_layerCompositor || m_layerPorxyContainer
                || m_cursorRenderer || m_cursorLayerProxy || m_highlight)
            qFatal("Before destroying OutputHelper, ensure call invalidate method.");
    }

    inline void init() {
        // TODO: pre update scale after WOutputHelper::setScale
        QObject::connect(outputViewport()->output(), &WOutput::scaleChanged, this, &OutputHelper::updateSceneDPR);
        updateHighlightItem();
    }

    inline wlr_output *output() const {
        return outputViewport()->output()->handle();
    }

    inline WOutputRenderWindow *renderWindow() const {
        return static_cast<WOutputRenderWindow*>(parent());
    }
    inline WOutputRenderWindowPrivate *renderWindowD() const;

    inline WOutputViewport *outputViewport() const {
        return m_output;
    }

    inline WOutputBufferRenderer *bufferRenderer() const {
        return WOutputViewportPrivate::get(m_output)->bufferRenderer;
    }

    inline const QList<LayerData*> &layers() const {
        return m_layers;
    }

    inline void invalidate() {
        delete m_highlight;
        m_highlight = nullptr;
        clearHardwareCursor();
        WOutputHelper::invalidate();
        m_output = nullptr;
        cleanLayerCompositor();
        cleanCursorRender();
        qDeleteAll(m_layers);
    }

    inline qreal devicePixelRatio() const {
        return m_output->devicePixelRatio();
    }

    void updateSceneDPR();

    int indexOfLayer(OutputLayer *layer) const;
    LayerData *getLayer(OutputLayer *layer) const;
    bool attachLayer(OutputLayer *layer);
    void detachLayer(OutputLayer *layer);
    void sortLayers();
    void cleanLayerCompositor();
    void cleanCursorRender();
    void updateHighlightItem();

    wlr_buffer *render(WOutputBufferRenderer *renderer, uint32_t format,
                       WOutputBufferRenderer::RenderFlags flags = {},
                       WGlobal::ColorLoadPolicy mode = WGlobal::ColorLoadPolicy::DontCare);
    // Feeds the settled cycle flush to the damage highlight overlay. Call
    // after the output renderer's endRender(). Flush is pure scene damage;
    // the render region additionally covers buffer-age repaints, which did
    // not change and must not light up.
    inline void addHighlightFrame(WBufferRenderer *renderer) {
        if (m_highlight) {
            WSGDamageLog::debug() << "highlight: add frame"
                                  << WSGDamageLog::describe(renderer->lastFlushRegion().region,
                                                            renderer->lastFlushRegion().isFull)
                                  << WSGDamageLog::describe(renderer->lastRenderRegion().region,
                                                            renderer->lastRenderRegion().isFull);

            m_highlight->addFrame(renderer->lastFlushRegion(),
                                  renderer->lastRenderRegion());
        }
    }
    static bool visualizeLayers() {
        static bool on = qEnvironmentVariableIsSet("WAYLIB_VISUALIZE_LAYERS");
        return on;
    }

    bool isDirty() const;
    void inspectDirty();
    void markFullDamage();
    void update();

    bool ensureLayerRenderer(LayerData *layer);
    bool updateLayerGeometry(LayerData *layer);
    wlr_buffer *renderLayer(LayerData *layer, bool *dontEndRenderAndReturnNeedsEndRender);

    WOutputBufferRenderer *afterRender(bool forceRender);
    WOutputBufferRenderer *compositeLayers(const QList<LayerData*> layers,
                                           bool forceRender);
    bool commit(WOutputBufferRenderer *renderer);
    bool tryToHardwareCursor(const LayerData *layer);
    void clearHardwareCursor();

    WOutputViewport *m_output = nullptr;
    QPointer<WRegionHighlightItem> m_highlight;
    std::shared_ptr<WSGViewport> m_cursorViewport = std::make_shared<WSGViewport>();
    QList<LayerData*> m_layers;
    // only for render cursor
    QPointer<WOutputBufferRenderer> m_cursorRenderer;
    BufferRendererProxy *m_cursorLayerProxy = nullptr;
    wlr_output_cursor *m_hardwareCursor = nullptr;
    const LayerData *m_cursorLayer = nullptr;

    // The layer changes in the main scene
    uint layerStateDirty:1 = false;
    // A rendered buffer was not committed: the next commit must present a
    // buffer with full damage so the backend cannot rely on partial damage
    // that was computed for a frame the output never received.
    uint needsFullCommit:1 = false;
    // maybe animator is running, so needs inspect scene
    uint sceneNeedsInspectWhenFrame : 1 = false;

    // for compositeLayers: own WSGViewport, not shared with the output renderer
    QPointer<WOutputBufferRenderer> m_layerCompositor;
    std::shared_ptr<WSGViewport> m_layerCompositorViewport = std::make_shared<WSGViewport>();
    QPointer<QQuickItem> m_layerPorxyContainer;
    QList<QPointer<BufferRendererProxy>> m_layerProxys;
};

class Q_DECL_HIDDEN OutputLayer
{
    friend class OutputHelper;
public:
    OutputLayer(WOutputLayer *layer)
        : layer(layer) {}

    inline QList<WOutputViewport*> &outputs() {
        return m_outputs;
    }
    inline void beforeRender(WOutputRenderWindow *window) {
        setEnabled(!window->disableLayers() || layer->force());
        state = Normal;
    }
    inline void setEnabled(bool enable) {
        if (enabled == enable)
            return;
        enabled = enable;
        layer->setAccepted(enabled);
    }
    inline bool isEnabled() const {
        return enabled && layer->parent()->isVisible();
    }
    inline bool tryAccept() const {
        return state != Rejected;
    }
    inline bool accept(WOutputViewport *output, bool isHardware) {
        if (state == Rejected)
            return false;
        state = Accepted;
        if (!layer->isAccepted()) {
            layer->setAccepted(true);
            qCInfo(lcWlRenderer) << "Layer" << layer->parent() << "is accepted("
                                << (isHardware ? "hardware" : "software") << ") on"
                                << output;
        }

        if (layer->setInHardware(output, isHardware)) {
            WOutputViewportPrivate::get(output)->notifyHardwareLayersChanged();
        }

        return true;
    }
    inline bool tryReject() const {
        return state != Accepted;
    }
    inline bool reject(WOutputViewport *output) {
        if (state == Accepted)
            return false;
        state = Rejected;
        if (layer->isAccepted()) {
            layer->setAccepted(false);
            qCInfo(lcWlRenderer) << "Layer" << layer->parent() << "is rejected on" << output;
        }

        if (layer->setInHardware(output, false)) {
            WOutputViewportPrivate::get(output)->notifyHardwareLayersChanged();
        }

        return true;
    }
    inline void reset() {
        layer->setAccepted(true);
    }
    inline bool needsComposite() const {
        if (state != Normal)
            Q_ASSERT(layer->isAccepted() == (state == Accepted));
        if (!enabled)
            Q_ASSERT(layer->isAccepted());
        return layer->isAccepted();
    }
    inline bool forceLayer() const {
        return layer->force();
    }
    inline bool keepLayer() const {
        return layer->keepLayer();
    }

private:
    friend class WOutputRenderWindow;
    friend class WOutputRenderWindowPrivate;
    WOutputLayer *layer;
    bool enabled = true;

    enum State {
        Normal,
        Accepted,
        Rejected,
    };

    State state = Normal;
    QList<WOutputViewport*> m_outputs;
};

class Q_DECL_HIDDEN RenderControl : public QQuickRenderControl
{
public:
    RenderControl() = default;

    QWindow *renderWindow(QPoint *) override {
        return m_renderWindow;
    }

    QWindow *m_renderWindow = nullptr;
};

class Q_DECL_HIDDEN WOutputRenderWindowPrivate : public QQuickWindowPrivate
{
public:
    WOutputRenderWindowPrivate(WOutputRenderWindow *)
        : QQuickWindowPrivate()
        , listenerOwner(std::make_unique<WListenerOwner>())
    {

    }
    ~WOutputRenderWindowPrivate() {
        if (animationDriver)
            animationDriver->uninstall();
        qDeleteAll(layers);
    }

    static inline WOutputRenderWindowPrivate *get(WOutputRenderWindow *qq) {
        return qq->d_func();
    }

    int indexOfOutputHelper(const WOutputViewport *output) const;
    inline OutputHelper *getOutputHelper(const WOutputViewport *output) const {
        int index = indexOfOutputHelper(output);
        if (index < 0)
            return nullptr;
        return outputs.at(index);
    }

    int indexOfOutputLayer(const WOutputLayer *layer) const;
    inline OutputLayer *getOutputLayer(WOutputLayer *layer) const {
        int index = indexOfOutputLayer(layer);
        if (index < 0)
            return nullptr;
        return layers.at(index);
    }
    inline OutputLayer *ensureOutputLayer(WOutputLayer *layer) {
        if (auto l = getOutputLayer(layer))
            return l;
        layers.append(new OutputLayer(layer));
        return layers.last();
    }
    inline bool containsOutput(WOutput *o) const {
        for (auto output : std::as_const(outputs)) {
            if (output->outputViewport()->output() == o)
                return true;
        }
        return false;
    }

    inline RenderControl *rc() const {
        return static_cast<RenderControl*>(q_func()->renderControl());
    }

    inline bool isInitialized() const {
        return rc()->m_renderWindow;
    }

    inline void setSceneDevicePixelRatio(qreal ratio) {
        static_cast<QWlrootsRenderWindow*>(platformWindow)->setDevicePixelRatio(ratio);
    }

    QSGRendererInterface::GraphicsApi graphicsApi() const;
    void init();
    void init(OutputHelper *helper);
    bool initRCWithRhi();
    void updateSceneDPR();
    void sortOutputs();

    void requestInspectScene();
    void inspectSceneAndScheduleFrames(OutputHelper *currentFrameOutput = nullptr);
    void render(OutputHelper *helper, bool doCommit);
    void doRender(OutputHelper *helper, bool doCommit, bool forceRender = false);

    inline void pushRenderer(WBufferRenderer *renderer) {
        rendererList.push(renderer);
    }

    Q_DECLARE_PUBLIC(WOutputRenderWindow)

    enum class InspectSceneStage {
        EndInspect,
        RequestPosted,
        BeginInspect,
        BeforePolishItems,
        AfterPolishItems,
        BeforeSync,
        AfterSync,
    };

    InspectSceneStage inspectSceneStage = InspectSceneStage::EndInspect;
    // Drive flags. Packed; do not take addresses.
    uint componentCompleted : 1 = true;   // QML componentComplete has run
    uint inRendering : 1 = false;         // inside doRender
    uint pendingSceneInspectRequestAfterRender : 1 = false; // a sync request is waiting
    uint sceneGraphNeedsSync : 1 = false; // sceneChanged changed; next inspect must sync
    uint animatorRunning : 1 = false;       // QQuickAnimatorController has running animators
    uint renderEnabled : 1 = true;        // doRender/inspect no-op while false
    uint disableLayers : 1 = false;       // skip output layers unless a layer forces itself

    WPointer<wlr_renderer> m_renderer;
    WPointer<wlr_allocator> m_allocator;

    QList<OutputHelper*> outputs;
    QList<OutputLayer*> layers;

    WOutputRenderWindow::DamageVisual damageVisual = WOutputRenderWindow::DamageVisual::Off;

    QOpenGLContext *glContext = nullptr;
#ifdef ENABLE_VULKAN_RENDER
    QScopedPointer<QVulkanInstance> vkInstance;
#endif

    QStack<WBufferRenderer*> rendererList;

    QScopedPointer<QAnimationDriver> animationDriver;

    // Owner token for per-output frame/needs_frame listeners registered on
    // WOutput via WObject::listeners(). ~WListenerOwner/teardown() detaches
    // them; reset early from ~WOutputRenderWindow.
    std::unique_ptr<WListenerOwner> listenerOwner;
};

WOutputRenderWindowPrivate *OutputHelper::renderWindowD() const
{
    return WOutputRenderWindowPrivate::get(renderWindow());
}

void OutputHelper::updateSceneDPR()
{
    WOutputRenderWindowPrivate::get(renderWindow())->updateSceneDPR();
}

void OutputHelper::updateHighlightItem()
{
    if (!m_output)
        return;

    if (renderWindow()->damageVisual() != WOutputRenderWindow::DamageVisual::Highlight) {
        if (m_highlight) {
            m_highlight->deleteLater();
            m_highlight = nullptr;
        }
        WSGDamageLog::debug() << "highlight: damage visual is"
                              << int(renderWindow()->damageVisual())
                              << "- skipping overlay";
        return;
    }

    if (m_output->offscreen()) {
        WSGDamageLog::debug() << "highlight: output viewport is offscreen - skipping overlay";
        return;
    }

    QQuickItem *host = m_output->parentItem();
    if (!host) {
        WSGDamageLog::debug() << "highlight: no host item - skipping overlay";
        return;
    }

    if (m_highlight) {
        if (m_highlight->parentItem() != host)
            m_highlight->setParentItem(host);
        return;
    }

    m_highlight = new WRegionHighlightItem(m_output, host);
    WSGDamageLog::debug() << "highlight: overlay item created for output"
                          << m_output->output()->name();
}

int OutputHelper::indexOfLayer(OutputLayer *layer) const
{
    for (int i = 0; i < m_layers.count(); ++i)
        if (m_layers.at(i)->layer == layer)
            return i;

    return -1;
}

OutputHelper::LayerData *OutputHelper::getLayer(OutputLayer *layer) const
{
    const auto index = indexOfLayer(layer);
    if (index < 0)
        return nullptr;
    return m_layers.at(index);
}

bool OutputHelper::attachLayer(OutputLayer *layer)
{
    Q_ASSERT(indexOfLayer(layer) < 0);
    // wlr_output will destory this layer on wlr_output destroy
    auto qwlayer = wlr_output_layer_create(output());
    if (!qwlayer)
        return false;
    qwlayer->data = layer->layer;
    m_layers.append(new LayerData(layer, qwlayer));
    layerStateDirty = true;
    connect(layer->layer, &WOutputLayer::zChanged, this, &OutputHelper::sortLayers);
    sortLayers();

    return true;
}

void OutputHelper::detachLayer(OutputLayer *layer)
{
    int index = indexOfLayer(layer);
    Q_ASSERT(index >= 0);
    auto l = m_layers.takeAt(index);
    layerStateDirty = true;
    // A rejected (software) layer was composited into the buffer that is now
    // on the plane. Dropping the layer only changes the output state; the
    // commit re-presents the primary's last buffer (see commit()), and a full
    // repaint is only needed when there is no such buffer to present.
    if (auto *primary = bufferRenderer()) {
        if (!primary->lastBuffer())
            primary->markFullDamage();
    }

    if (m_cursorLayer == l)
        clearHardwareCursor();
    if (m_cursorLayerProxy && m_cursorLayerProxy->sourceItem() == l->renderer) {
        cleanCursorRender();
    }

    delete l;
}

void OutputHelper::sortLayers()
{
    if (m_layers.size() < 2)
        return;

    std::sort(m_layers.begin(), m_layers.end(),
              [] (const LayerData *l1,
                  const LayerData *l2) {
        return l2->layer->layer->z() > l1->layer->layer->z();
    });

    layerStateDirty = true;
}

void OutputHelper::cleanLayerCompositor()
{
    QList<QPointer<BufferRendererProxy>> tmpList;
    tmpList.swap(m_layerProxys);

    for (auto proxy : std::as_const(tmpList)) {
        if (!proxy)
            continue;

        proxy->setRenderer(nullptr);
    }

    if (m_layerCompositor) {
        m_layerCompositor->deleteLater();
        m_layerCompositor = nullptr;
    }

    if (m_layerPorxyContainer) {
        m_layerPorxyContainer->deleteLater();
        m_layerPorxyContainer = nullptr;
    }
}

void OutputHelper::cleanCursorRender()
{
    if (m_cursorRenderer) {
        m_cursorRenderer->deleteLater();
        m_cursorRenderer = nullptr;
        m_cursorLayerProxy = nullptr;
    }
}

wlr_buffer *OutputHelper::render(WOutputBufferRenderer *renderer, uint32_t format,
                                 WOutputBufferRenderer::RenderFlags flags,
                                 WGlobal::ColorLoadPolicy mode)
{
    renderWindowD()->pushRenderer(renderer);

    if (!renderer->damageIsSettled())
        renderer->settleDamage();

    return renderer->render(format, flags, mode);
}

bool OutputHelper::isDirty() const
{
    if (bufferRenderer()->isDirty() || layerStateDirty || extraState() != nullptr)
        return true;

    for (auto *layer : std::as_const(m_layers)) {
        if (layer->renderer && layer->renderer->isDirty())
            return true;
    }

    if (m_cursorRenderer && m_cursorRenderer->isDirty())
        return true;

    return false;
}

static QQuickItem *createVisualRectangle(QQuickItem *target, const QColor &color) {
    auto rectangle = new QQuickRectangle(target);
    rectangle->border()->setColor(color);
    rectangle->border()->setWidth(1);
    rectangle->setColor(Qt::transparent);
    QQuickItemPrivate::get(rectangle)->anchors()->setFill(target);

    return rectangle;
}

static inline QRectF scaleRect(const QRectF &r, qreal xScale, qreal yScale) {
    if (xScale == 1 && yScale == 1)
        return r;
    return QRectF(r.x() * xScale, r.y() * yScale, r.width() * xScale, r.height() * yScale);
}

void OutputHelper::inspectDirty()
{
    auto *primary = bufferRenderer();
    const QSize bufferSize = outputViewport()->output()->size();
    const qreal dpr = devicePixelRatio();
    primary->setPixelSize(bufferSize);
    primary->setDevicePixelRatio(dpr);
    if (auto viewport = primary->viewport().lock()) {
        viewport->setRenderParameters(m_output->renderMatrix(),
                                      m_output->effectiveSourceRect(),
                                      m_output->targetRect());
    }

    primary->settleDamage();

    for (auto *layer : std::as_const(m_layers)) {
        if (!ensureLayerRenderer(layer)) {
            if (layer->renderer)
                layerStateDirty = true;
            continue;
        }

        if (updateLayerGeometry(layer))
            layerStateDirty = true;

        const QRectF sourceRect(layer->mapRect.topLeft() - layer->noClipMapRect.topLeft(),
                                layer->mapRect.size());
        const QRectF targetRect(QPointF(0, 0), layer->mapRect.size());
        layer->renderer->setPixelSize(layer->pixelSize);
        layer->renderer->setDevicePixelRatio(layer->dpr);
        if (auto viewport = layer->renderer->viewport().lock())
            viewport->setRenderParameters(layer->renderMatrix, sourceRect, targetRect);

        layer->renderer->settleDamage();
    }
}

void OutputHelper::markFullDamage()
{
    if (auto *primary = bufferRenderer())
        primary->markFullDamage();

    for (auto *layer : std::as_const(m_layers)) {
        if (layer->renderer)
            layer->renderer->markFullDamage();
    }
}

void OutputHelper::update()
{
    sceneNeedsInspectWhenFrame = true;
    scheduleFrame();
}

bool OutputHelper::ensureLayerRenderer(LayerData *layer)
{
    auto source = layer->layer->layer->parent();
    if (!source->parentItem() || source->window() != renderWindow())
        return false;

    // A frame event renders only its own output, so the source layer may not
    // have rendered after its source shrank to zero. Skip it and drop the
    // cached geometry, which a mirror layer mapping from it would read.
    if (source->size().isEmpty()) {
        layer->clearCachedGeometry();
        return false;
    }

    if (!layer->renderer) {
        layer->renderer = new WOutputBufferRenderer(source);
        if (visualizeLayers()) {
            layer->renderer->setClearColor(Qt::yellow);
            layer->debugRectangle = createVisualRectangle(source, Qt::green);
        }

        layer->renderer->attachViewport(layer->viewport, source, false);
        layer->renderer->setOutput(outputViewport()->output());

        // for the new WBufferRenderer and createVisualRectangle
        renderWindowD()->updateDirtyNodes();
    }

    return true;
}

bool OutputHelper::updateLayerGeometry(LayerData *layer)
{
    auto source = layer->layer->layer->parent();
    bool dirty = false;
    layer->dpr = devicePixelRatio();

    {
        QRectF mapRect, noClipMapRect;
        // matrix function: map source to WOutputViewport
        QMatrix4x4 viewportMatrix;

        const auto layerFlags = layer->layer->layer->flags();
        const bool sizeSensitive = layerFlags & WOutputLayer::SizeSensitive;
        const bool isRef = layer->mapFrom && layer->mapTo;
        if (isRef) {
            viewportMatrix = outputViewport()->mapToViewport(layer->mapTo);
            const auto xScale = layer->mapTo->width() / layer->mapFrom->outputViewport()->width();
            const auto yScale = layer->mapTo->height() / layer->mapFrom->outputViewport()->height();

            // geometry relative the other output buffer
            noClipMapRect = scaleRect(layer->mapFromLayer->noClipMapRect, xScale, yScale);
            if (sizeSensitive) {
                mapRect = scaleRect(layer->mapFromLayer->mapRect, xScale, yScale);
            } else {
                mapRect = noClipMapRect;
            }
        } else {
            viewportMatrix = outputViewport()->mapToViewport(source->parentItem());

            // geometry relative source's parent
            noClipMapRect = QRectF(source->position(), source->size());
            mapRect = noClipMapRect;
        }

        // matrix function: map source to output buffer
        const auto outputMatrix = viewportMatrix * outputViewport()->sourceRectToTargetRectTransfrom();
        noClipMapRect = outputMatrix.mapRect(noClipMapRect);
        mapRect = outputMatrix.mapRect(mapRect);

        QTransform revertScaleTransform;
        if (!sizeSensitive) {
            const auto scaledPoint1 = viewportMatrix.map(QPointF(0, 0));
            const auto scaledPoint2 = viewportMatrix.map(QPointF(1, 1)) - scaledPoint1;
            const auto xScale = 1.0 / std::abs(scaledPoint2.x());
            const auto yScale = 1.0 / std::abs(scaledPoint2.y());

            if (xScale != 1 || yScale != 1) {
                revertScaleTransform.scale(xScale, yScale);
                noClipMapRect.setSize(revertScaleTransform.mapRect(noClipMapRect).size());
                mapRect.setSize(revertScaleTransform.mapRect(mapRect).size());
            }
        } else if (layer->mapFrom) {
            // This layer's size is strict mode, needs follow the map source's DPR.
            layer->dpr = layer->mapFrom->devicePixelRatio();
        }

        // clip to WOutputViewport
        mapRect = mapRect & QRectF(QPointF(0, 0), outputViewport()->size());

        QSize pixelSize;
        const auto tmpSize = mapRect.size() * layer->dpr;

        if (layerFlags & WOutputLayer::DontClip) {
            pixelSize.rwidth() = qCeil(tmpSize.width());
            pixelSize.rheight() = qCeil(tmpSize.height());
        } else {
            // Limitation max buffer
            const auto maxSize = qMax(source->width(), source->height()) * layer->dpr;
            pixelSize.rwidth() = qCeil(qMin(tmpSize.width(), maxSize));
            pixelSize.rheight() = qCeil(qMin(tmpSize.height(), maxSize));
        }

        QMatrix4x4 renderMatrix = revertScaleTransform * viewportMatrix;
        if (isRef) {
            renderMatrix = layer->mapFromLayer->renderMatrix * renderMatrix;
        }

        // viewportMatrix is relative of the output buffer, but the layer
        // render buffer's pixelSize is not same as the output buffer, so
        // needs reset the x,y translate relative the render buffer of the layer.
        if (!renderMatrix.isIdentity()) {
            const auto tmp = renderMatrix.mapRect(QRectF(QPointF(0, 0), source->size()));
            renderMatrix(0, 3) -= tmp.x();
            renderMatrix(1, 3) -= tmp.y();
        }

        std::swap(mapRect, layer->mapRect);
        std::swap(noClipMapRect, layer->noClipMapRect);
        std::swap(pixelSize, layer->pixelSize);
        std::swap(renderMatrix, layer->renderMatrix);

        if (layer->pixelSize != pixelSize
            || layer->mapRect.size() != mapRect.size()
            || layer->renderMatrix != renderMatrix) {
            dirty = true;
        }
    }

    QRect mapToOutput((layer->mapRect.topLeft() * layer->dpr).toPoint(), layer->pixelSize);
    std::swap(mapToOutput, layer->mapToOutput);

    if (layer->mapToOutput != mapToOutput)
        dirty = true;

    return dirty;
}

wlr_buffer *OutputHelper::renderLayer(LayerData *layer, bool *dontEndRenderAndReturnNeedsEndRender)
{
    if (layer->mapRect.isEmpty()) {
        layer->clearCachedGeometry();
        return nullptr;
    }
    if (!layer->renderer)
        return nullptr;
    Q_ASSERT(!layer->pixelSize.isEmpty());

    layer->renderer->setSize(layer->pixelSize / layer->dpr);

    const bool alpha = !layer->layer->layer->flags().testFlag(WOutputLayer::NoAlpha);
    auto mode = layer->layer->layer->colorLoadPolicy();
    if (visualizeLayers()) {
        if (mode == WGlobal::ColorLoadPolicy::Clear) {
            qCWarning(lcWlRenderer) << "Layer" << layer->layer->layer
                                    << "requires Clear but visualizeLayers forces Preserve";
        }
        mode = WGlobal::ColorLoadPolicy::Preserve;
    }
    wlr_buffer *buffer = render(layer->renderer,
                                // TODO: Allows control format by WOutputLayer
                                alpha ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888,
                                WOutputBufferRenderer::DontConfigureSwapchain, mode);
    if (buffer) {
        if (dontEndRenderAndReturnNeedsEndRender) {
            *dontEndRenderAndReturnNeedsEndRender = true;
        } else {
            layer->renderer->endRender();
        }
    } else if (dontEndRenderAndReturnNeedsEndRender) {
        *dontEndRenderAndReturnNeedsEndRender = false;
    }

    return buffer;
}

struct Q_DECL_HIDDEN QScopedPointerWlArrayDeleter {
    static inline void cleanup(wl_array *pointer) {
        if (pointer)
            wl_array_release(pointer);
        delete pointer;
    }
};
typedef QScopedPointer<wl_array, QScopedPointerWlArrayDeleter> wl_array_pointer;

WOutputBufferRenderer *OutputHelper::afterRender(bool forceRender)
{
    if (m_highlight)
        m_highlight->sync();

    if (m_layers.isEmpty()) {
        cleanLayerCompositor();
        return bufferRenderer();
    }

    // update layers
    wlr_output_layer_state_array layers;
    QList<LayerData*> needsCompositeLayers;
    layers.reserve(m_layers.size());
    needsCompositeLayers.reserve(m_layers.size());
    int firstCantRejectLayerIndex = m_layers.size();

    for (LayerData *i : std::as_const(m_layers)) {
        if (!i->layer->isEnabled())
            continue;

        // TODO: Should continue if the render format is changed
        if (!i->layer->needsComposite())
            continue;

        bool needsEndBuffer = false;
        auto buffer = renderLayer(i, &needsEndBuffer);
        if (!buffer)
            continue;

        layers.append({
            .layer = i->wlrLayer,
            .buffer = buffer,
            .src_box = {},
            .dst_box = {
                .x = i->mapToOutput.x(),
                .y = i->mapToOutput.y(),
                .width = i->mapToOutput.width(),
                .height = i->mapToOutput.height(),
            },
            .damage = &i->renderer->damageRing()->current,
            .accepted = false
        });

        if (needsEndBuffer) {
            // after get damage(&i->renderer->damageRing()->current)
            i->renderer->endRender();
        }

        Q_ASSERT(!i->renderer->currentBuffer());
        needsCompositeLayers.append(i);

        if (firstCantRejectLayerIndex == m_layers.size() && !i->layer->tryReject())
            firstCantRejectLayerIndex = needsCompositeLayers.size() - 1;
    }

    if (layers.isEmpty()) {
        cleanLayerCompositor();
        cleanCursorRender();
        clearHardwareCursor();
        return bufferRenderer();
    }

    if (outputViewport()->offscreen()) {
        cleanLayerCompositor();
        return bufferRenderer();
    }

    static bool noHardwareLayers = qEnvironmentVariableIsSet("WAYLIB_NO_HARDWARE_LAYERS");
    const bool ok = !noHardwareLayers && WOutputHelper::testCommit(bufferRenderer()->currentBuffer(), layers);
    // Capture reads the primary buffer. Non-cursor layers must be composited
    // into it; cursor planes stay for software_cursor_locks.
    const bool captureLocked = output() && output()->attach_render_locks > 0;
    int needsSoftwareCompositeBeginIndex = -1;
    int needsSoftwareCompositeEndIndex = -1;
    bool forceShadowRender = false;
    bool hasHardwareCursor = false;

    {
        // try fallback to cursor plane for the top layer
        auto topLayer = needsCompositeLayers.last();
        if ((!outputViewport()->disableHardwareLayers() || topLayer->layer->forceLayer())
            && !(ok && layers.last().accepted)
            && (topLayer->layer->layer->flags() & WOutputLayer::Cursor)) {
            if (tryToHardwareCursor(topLayer)) {
                Q_ASSERT(topLayer->renderer->lastBuffer() == layers.last().buffer);
                Q_ASSERT(!hasHardwareCursor);
                hasHardwareCursor = true;
                bool ok = topLayer->layer->accept(outputViewport(), true);
                Q_ASSERT(ok);
                needsCompositeLayers.removeLast();
                layers.removeLast();
            }
        }
    }

    Q_ASSERT(needsCompositeLayers.size() == layers.size());
    for (int i = layers.length() - 1; i >= 0; --i) {
        const auto &state = layers.at(i);
        Q_ASSERT(state.buffer);
        OutputLayer *layer = needsCompositeLayers[i]->layer;

        const bool cursor = layer->layer->flags() & WOutputLayer::Cursor;
        // A software-cursor lock forbids the cursor plane (capture with
        // cursors and WLR_NO_HARDWARE_CURSORS both raise it), so the cursor
        // has to be composited instead of accepted as a layer.
        const bool isSoftwareCursor = cursor && output()->software_cursor_locks > 0;
        // A capture reads only the primary buffer, so regular non-cursor
        // layers have to be composited into it while the output is locked.
        // Forced layers are the damage-highlight debug overlay and stay on
        // their own plane independently of capture.
        const bool pinToPrimary = isSoftwareCursor
            || (captureLocked && !cursor && !layer->forceLayer());
        // If hardware layers is disabled on this output viewport
        // and this layer doesn't want force layer, should fallback
        // to software composite.
        if (needsSoftwareCompositeEndIndex == -1
            && (pinToPrimary
                || (outputViewport()->disableHardwareLayers() && !layer->forceLayer()))) {
            needsSoftwareCompositeEndIndex = i;
        }

        if (needsSoftwareCompositeEndIndex == -1) {
            if (ok && state.accepted) {
                bool ok = layer->accept(outputViewport(), true);
                Q_ASSERT(ok);
                continue;
            } else {
                needsSoftwareCompositeEndIndex = i;
            }
        }

        if (pinToPrimary || layer->forceLayer() || layer->keepLayer()
            // current layer can't reject, because the layes behind current layer
            // requset force composite.
            || i >= firstCantRejectLayerIndex) {
            Q_ASSERT(layer->needsComposite() || pinToPrimary);
            bool ok = layer->accept(outputViewport(), false);
            Q_ASSERT(ok);
            if (layer->forceLayer())
                forceShadowRender = true;
            needsSoftwareCompositeBeginIndex = i;
        } else if (!outputViewport()->ignoreSoftwareLayers()) {
            bool ok = layer->reject(outputViewport());
            Q_ASSERT(ok);
        }
    }

    if (!hasHardwareCursor)
        clearHardwareCursor();

    if (needsSoftwareCompositeEndIndex == -1) // All layers need software composite
        needsSoftwareCompositeEndIndex = needsCompositeLayers.size() - 1;
    const int needsCompositeCount = needsSoftwareCompositeBeginIndex >= 0
                                        ? needsSoftwareCompositeEndIndex - needsSoftwareCompositeBeginIndex + 1
                                        : 0;
    if (needsCompositeCount > 0) {
        Q_ASSERT(layers.size() == needsCompositeLayers.size());
        // Don't use needsCompositeCount, rejected layers also should remove
        layers.remove(0, needsSoftwareCompositeEndIndex + 1);

        needsCompositeLayers = needsCompositeLayers.mid(needsSoftwareCompositeBeginIndex,
                                                        needsCompositeCount);
    } else {
        needsCompositeLayers.clear();
    }

    setLayers(layers);

    if (needsCompositeLayers.isEmpty()
        // Don't do anyting if this output viewport wants ignore software layers
        || (outputViewport()->ignoreSoftwareLayers() && !captureLocked)) {
        Q_ASSERT(!forceShadowRender);
        cleanLayerCompositor();
        return bufferRenderer();
    }

    return compositeLayers(needsCompositeLayers, forceRender);
}

WOutputBufferRenderer *OutputHelper::compositeLayers(const QList<LayerData*> layers,
                                                     bool forceRender)
{
    Q_ASSERT(!layers.isEmpty());

    if (!m_layerPorxyContainer) {
        m_layerPorxyContainer = new QQuickItem(renderWindow()->contentItem());
    }

    if (!m_layerCompositor) {
        m_layerCompositor = new WOutputBufferRenderer(renderWindow()->contentItem());
        m_layerCompositor->attachViewport(m_layerCompositorViewport,
                                          m_layerPorxyContainer.get(), true);
        m_layerCompositor->setOutput(m_output->output());
        m_layerCompositor->setVisible(false);
    }

    const QSizeF outputSize = m_output->size();
    if (m_layerProxys.size() <= layers.size())
        m_layerProxys.reserve(layers.size() + 1);

    if (m_layerProxys.isEmpty())
        m_layerProxys.append(new BufferRendererProxy(m_layerPorxyContainer));

    auto outputProxy = m_layerProxys.first();
    outputProxy->setRenderer(bufferRenderer());
    outputProxy->setSize(outputSize);
    outputProxy->setPosition({0, 0});
    outputProxy->setZ(0);

    m_layerPorxyContainer->setSize(outputSize);

    for (int i = 0; i < layers.count(); ++i) {
        const int j = i + 1;
        BufferRendererProxy *proxy = nullptr;
        if (j < m_layerProxys.size()) {
            proxy = m_layerProxys.at(j);
        } else {
            proxy = new BufferRendererProxy(m_layerPorxyContainer);
            if (visualizeLayers())
                createVisualRectangle(proxy, Qt::red);
            m_layerProxys.append(proxy);
        }

        LayerData *layer = layers.at(i);
        proxy->setRenderer(layer->renderer);
        proxy->setPosition(layer->mapRect.topLeft());
        proxy->setSize(layer->mapRect.size());
        proxy->setZ(layer->layer->layer->z());
    }

    // Clean
    const int usedProxyCount = layers.count() + 1;
    while (m_layerProxys.count() > usedProxyCount) {
        auto proxy = m_layerProxys.takeLast();
        proxy->setVisible(false);
        proxy->deleteLater();
    }

    // for the new QQuickItem
    renderWindowD()->updateDirtyNodes();

    const QSize bufferSize = m_output->output()->size();
    const qreal dpr = devicePixelRatio();
    m_layerCompositor->setPixelSize(bufferSize);
    m_layerCompositor->setDevicePixelRatio(dpr);
    m_layerCompositorViewport->setRenderParameters({}, m_output->effectiveSourceRect(),
                                                   m_output->targetRect());

    const bool ok = render(m_layerCompositor,
                           this->output()->render_format,
                           forceRender ? WOutputBufferRenderer::RenderFlags(
                                             WOutputBufferRenderer::ForceRender)
                                       : WOutputBufferRenderer::RenderFlags(),
                           WGlobal::ColorLoadPolicy::Preserve);

    if (ok) {
        // stop primary render
        if (bufferRenderer()->currentBuffer())
            bufferRenderer()->endRender();
        return m_layerCompositor;
    }

    return bufferRenderer();
}

bool OutputHelper::commit(WOutputBufferRenderer *renderer)
{
    layerStateDirty = false;

    if (outputViewport()->offscreen()) {
        // Nothing is submitted to the output; like an uncommitted render,
        // the next real commit must present a full buffer.
        if (renderer->currentBuffer())
            needsFullCommit = true;
        return true;
    }

    wlr_buffer *buffer = renderer->currentBuffer();
    bool ok = false;
    if (buffer) {
        setBuffer(buffer);

        const WDamageRegion &damageRegion = renderer->lastFlushRegion();
        // Re-committing a buffer from an earlier frame has no damage for this
        // commit; leave the damage state unset so the backend treats it as a
        // full commit instead of replaying that frame's partial damage hint.
        if (!needsFullCommit && !damageRegion.isEmpty() && !damageRegion.isFull) {
            WPixmanRegion bufferDamage =
                damageRegion.region.mappedOuter(renderer->sceneToBufferTransform());
            bufferDamage &= QRect(QPoint(), renderer->pixelSize());
            setDamage(bufferDamage);
        }
        ok = WOutputHelper::commit();
        if (ok)
            needsFullCommit = false;
    } else {
        ok = WOutputHelper::commit();
    }

    return ok;
}

void OutputHelper::clearHardwareCursor()
{
    auto *cursor = m_hardwareCursor;
    m_hardwareCursor = nullptr;
    m_cursorLayer = nullptr;
    // The native output destroys its cursor list during teardown.
    if (cursor && WOutputHelper::output())
        wlr_output_cursor_destroy(cursor);
}

bool OutputHelper::tryToHardwareCursor(const LayerData *layer)
{
    auto *out = output();
    do {
        auto *buffer = layer->renderer->lastBuffer();
        if (!buffer || out->software_cursor_locks > 0
            || (out->hardware_cursor && out->hardware_cursor != m_hardwareCursor))
            break;

        auto set_cursor = out->impl->set_cursor;
        auto move_cursor = out->impl->move_cursor;
        if (!set_cursor || !move_cursor)
            break;

        QSize pixelSize = QSize(buffer->width, buffer->height);
        auto get_cursor_sizes = output()->impl->get_cursor_sizes;
        auto get_cursor_formsts = output()->impl->get_cursor_formats;
        bool needsRepaintCursor = get_cursor_sizes && get_cursor_formsts;

        if (Q_UNLIKELY(lcWlRenderer().isDebugEnabled()))
            qCDebug(lcWlRenderer) << "Request cursor buffer size:" << pixelSize;

        if (get_cursor_sizes) {
            if (Q_UNLIKELY(lcWlRenderer().isDebugEnabled()))
                qCDebug(lcWlRenderer) << "Supported cursor sizes for output" << outputViewport() << ":";

            bool foundTargetSize = false;
            size_t sizes_len = 0;
            const auto sizes = get_cursor_sizes(output(), &sizes_len);
            for (size_t i = 0; i < sizes_len; ++i) {
                if (Q_UNLIKELY(lcWlRenderer().isDebugEnabled()))
                     qCDebug(lcWlRenderer) << "    " << sizes[i].width << "x" << sizes[i].height;

                if (sizes[i].width == pixelSize.width()
                    && sizes[i].height == pixelSize.height()) {
                    foundTargetSize = true;
                    if (Q_UNLIKELY(lcWlRenderer().isDebugEnabled()))
                        qCDebug(lcWlRenderer) << "    " << sizes[i].width << "x" << sizes[i].height << "(matched)";
                    else
                        break; //need continue to print other sizes when find matched size
                }
            }

            if (!foundTargetSize && sizes_len > 0) {
                // Use the wlroots's backend supported size to re-render the cursor
                for (size_t i = 0; i < sizes_len; ++i) {
                    if (sizes[i].width > pixelSize.width()
                        && sizes[i].height > pixelSize.height()) {
                        pixelSize.rwidth() = sizes[i].width;
                        pixelSize.rheight() = sizes[i].height;
                        if (Q_UNLIKELY(lcWlRenderer().isDebugEnabled()))
                            qCDebug(lcWlRenderer) << "Re-render cursor with size" << pixelSize
                                                 << "because the original cursor size"
                                                 << QSize(buffer->width, buffer->height)
                                                 << "is not supported by wlroots backend";
                        needsRepaintCursor = true;
                        break;
                    }
                }

                if (Q_UNLIKELY(!needsRepaintCursor)) {
                    qCWarning(lcWlRenderer) << "Can't find suitable cursor size for" << pixelSize;
                    return false;
                }
            } else {
                needsRepaintCursor = false;
            }
        }

        if (needsRepaintCursor) {
            // needs render cursor again
            if (!m_cursorRenderer) {
                m_cursorRenderer = new WOutputBufferRenderer(renderWindow()->contentItem());
                if (visualizeLayers())
                    m_cursorRenderer->setClearColor(Qt::cyan);
                m_cursorLayerProxy = new BufferRendererProxy(m_cursorRenderer);
                m_cursorRenderer->attachViewport(m_cursorViewport, m_cursorLayerProxy, false);
                m_cursorRenderer->setOutput(m_output->output());
                m_cursorRenderer->setVisible(false);
                // for the new WBufferRenderer and WQuickTextureProxy
                renderWindowD()->updateDirtyNodes();
            }
            m_cursorLayerProxy->setRenderer(layer->renderer);
            // Ensure render size same as source buffer size
            m_cursorLayerProxy->setWidth(buffer->width);
            m_cursorLayerProxy->setHeight(buffer->height);

            m_cursorRenderer->setPixelSize(pixelSize);
            m_cursorRenderer->setDevicePixelRatio(1.0);
            m_cursorViewport->setRenderParameters({});

            auto newBuffer = m_cursorRenderer->lastBuffer();
            // When the cursor moves to the edge of the screen, it will be truncated by default,
            // and the part beyond the screen will not be included in the pixelSize. In this case,
            // the pixelSize is inconsistent with the newBuffer size, and it needs to be redrawn.
            if (m_cursorRenderer->settleDamage()) {
                newBuffer = render(m_cursorRenderer, DRM_FORMAT_ARGB8888,
                                   WOutputBufferRenderer::UseCursorFormats,
                                   WGlobal::ColorLoadPolicy::Clear);
                if (newBuffer)
                    m_cursorRenderer->endRender();
            } else {
                Q_ASSERT(newBuffer);
            }

            if (newBuffer) {
                Q_ASSERT(pixelSize.width() == newBuffer->width);
                Q_ASSERT(pixelSize.height() == newBuffer->height);
                buffer = newBuffer;
            } else {
                buffer = nullptr;
            }
        }

        const auto hotSpot = layer->renderMatrix.map(layer->layer->layer->cursorHotSpot()
                                                     * devicePixelRatio()).toPoint();
        if (!buffer)
            break;

        // A directly submitted layer bypasses UseCursorFormats. Keep capture
        // constraints in sync even when the cursor needs no repaint.
        auto *chain = out->cursor_swapchain;
        if (!chain || chain->width != buffer->width || chain->height != buffer->height) {
            wlr_swapchain *replacement = nullptr;
            if (!m_output->output()->configureCursorSwapchain(
                    QSize(buffer->width, buffer->height), DRM_FORMAT_ARGB8888, &replacement))
                break;
            out->cursor_swapchain = replacement;
            wlr_swapchain_destroy(chain);
        }

        if (!m_hardwareCursor)
            m_hardwareCursor = wlr_output_cursor_create(out);
        if (!m_hardwareCursor || !set_cursor(out, buffer, hotSpot.x(), hotSpot.y()))
            break;

        // The backend hook bypasses wlroots' hardware cursor bookkeeping.
        // Capture reads the front buffer on output commit, after this call.
        out->hardware_cursor = m_hardwareCursor;
        auto *previous = out->cursor_front_buffer;
        out->cursor_front_buffer = wlr_buffer_lock(buffer);
        wlr_buffer_unlock(previous);
        resetGlState();

        const auto pos = layer->mapToOutput.topLeft() + hotSpot;
        wlr_box cleanTransform {.x = pos.x(), .y = pos.y(), .width = 0, .height = 0};
        const auto outputSize = outputViewport()->output()->size();
        // the layer->mapRect has been transform in renderLayer, but
        // wlroot's move_cursor also will transform the cursor's position.
        // so revert transform here.
        wlr_box_transform(&cleanTransform, &cleanTransform,
                          output()->transform,
                          outputSize.width(), outputSize.height());
        if (!move_cursor(out, cleanTransform.x, cleanTransform.y))
            break;

        m_cursorLayer = layer;
        m_hardwareCursor->enabled = true;
        m_hardwareCursor->visible = true;
        m_hardwareCursor->width = buffer->width;
        m_hardwareCursor->height = buffer->height;
        m_hardwareCursor->x = cleanTransform.x;
        m_hardwareCursor->y = cleanTransform.y;
        m_hardwareCursor->hotspot_x = hotSpot.x();
        m_hardwareCursor->hotspot_y = hotSpot.y();
        return true;
    } while (false);

    resetGlState();

    return false;
}

int WOutputRenderWindowPrivate::indexOfOutputHelper(const WOutputViewport *output) const
{
    for (int i = 0; i < outputs.size(); ++i) {
        if (outputs.at(i)->outputViewport() == output) {
            return i;
        }
    }

    return -1;
}

int WOutputRenderWindowPrivate::indexOfOutputLayer(const WOutputLayer *layer) const
{
    for (int i = 0; i < layers.size(); ++i) {
        if (layers.at(i)->layer == layer) {
            return i;
        }
    }

    return -1;
}

QSGRendererInterface::GraphicsApi WOutputRenderWindowPrivate::graphicsApi() const
{
    auto api = WRenderHelper::getGraphicsApi(rc());
    Q_ASSERT(api == WRenderHelper::getGraphicsApi());
    return api;
}

void WOutputRenderWindowPrivate::init()
{
    Q_ASSERT(m_renderer);
    Q_Q(WOutputRenderWindow);

    {
        // QML animations are otherwise advanced by Qt's fixed-interval
        // QUnifiedTimer, which is decoupled from output frames. Advancing them
        // from doRender() ties every animation to the rendered frame instead.
        animationDriver.reset(new QAnimationDriver());
        // The driver replaces Qt's fixed-interval timer, so the frame it is
        // advanced on has to be requested here as well: an animation that
        // starts while nothing repaints the scene (e.g. started by a timer or
        // by a state change that has not changed any visible property yet)
        // would otherwise never get a frame and stay frozen forever.
        bool ok = QObject::connect(animationDriver.data(), SIGNAL(started()),
                                   q, SLOT(requestInspectScene()));
        Q_ASSERT(ok);
        animationDriver->install();
    }

    if (QSGRendererInterface::isApiRhiBased(graphicsApi()))
        initRCWithRhi();
    Q_ASSERT(context);
    q->create();
    rc()->m_renderWindow = q;

    for (auto output : std::as_const(outputs))
        init(output);
    updateSceneDPR();

    /* Ensure call the "requestRender" on later via Qt::QueuedConnection, if not will crash
    at "Q_ASSERT(prevDirtyItem)" in the QQuickItem, because the QQuickRenderControl::render
    will trigger the QQuickWindow::sceneChanged signal that trigger the
    QQuickRenderControl::sceneChanged, this is a endless loop calls.

    Functions call list:
    0. WOutput::requestRender
    1. QQuickRenderControl::render
    2. QQuickWindowPrivate::renderSceneGraph
    3. QQuickItemPrivate::addToDirtyList
    4. QQuickWindowPrivate::dirtyItem
    5. QQuickWindow::maybeUpdate
    6. QQuickRenderControlPrivate::maybeUpdate
    7. QQuickRenderControl::sceneChanged
    */
    // TODO: Get damage regions from the Qt, and use WOutputDamage::add instead of WOutput::update.
    // sceneChanged: polish+sync then inspect which outputs need a frame.
    // renderRequested: SG already in sync, only redraw/present (Qt: no sync()).
    bool ok = QObject::connect(rc(), SIGNAL(renderRequested()),
                               q, SLOT(requestInspectScene()));
    Q_ASSERT(ok);
    QObject::connect(rc(), &QQuickRenderControl::sceneChanged,
                     q, [this] {
        sceneGraphNeedsSync = true;
        requestInspectScene();
    });

    // for WSeat::filterUnacceptedEvent
    auto eventJunkman = new WEventJunkman(contentItem);
    QQuickItemPrivate::get(eventJunkman)->anchors()->setFill(contentItem);
    eventJunkman->setZ(std::numeric_limits<qreal>::lowest());

    Q_EMIT q->initialized();
}

void WOutputRenderWindowPrivate::init(OutputHelper *helper)
{
    QMetaObject::invokeMethod(helper, &WOutputHelper::scheduleFrame, Qt::QueuedConnection);
    helper->init();
    QObject::connect(helper->outputViewport(), &WOutputViewport::dependsChanged, helper, [this] {
        sortOutputs();
    });

    for (auto layer : std::as_const(layers)) {
        if (layer->outputs().contains(helper->outputViewport())) {
            helper->attachLayer(layer);
        }
    }
}

[[maybe_unused]] inline static QByteArrayList fromCStyleList(size_t count, const char **list) {
    QByteArrayList al;
    al.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        al.append(list[i]);
    }
    return al;
}

bool WOutputRenderWindowPrivate::initRCWithRhi()
{
    W_Q(WOutputRenderWindow);

    QQuickRenderControlPrivate *rcd = QQuickRenderControlPrivate::get(rc());
    QSGRhiSupport *rhiSupport = QSGRhiSupport::instance();

// sanity check for Vulkan
#ifdef ENABLE_VULKAN_RENDER
    if (rhiSupport->rhiBackend() == QRhi::Vulkan) {
        vkInstance.reset(new QVulkanInstance());

        auto phdev = wlr_vk_renderer_get_physical_device(m_renderer);
        auto dev = wlr_vk_renderer_get_device(m_renderer);
        auto queue_family = wlr_vk_renderer_get_queue_family(m_renderer);

        auto instance = wlr_vk_renderer_get_instance(m_renderer);
        vkInstance->setVkInstance(instance);
        //        vkInstance->setExtensions(fromCStyleList(vkRendererAttribs.extension_count, vkRendererAttribs.extensions));
        //        vkInstance->setLayers(fromCStyleList(vkRendererAttribs.layer_count, vkRendererAttribs.layers));
        vkInstance->setApiVersion({1, 1, 0});
        vkInstance->create();
        q->setVulkanInstance(vkInstance.data());

        auto gd = QQuickGraphicsDevice::fromDeviceObjects(phdev, dev, queue_family);
        q->setGraphicsDevice(gd);
    } else
#endif
    if (rhiSupport->rhiBackend() == QRhi::OpenGLES2) {
        Q_ASSERT(wlr_renderer_is_gles2(m_renderer));
        auto egl = wlr_gles2_renderer_get_egl(m_renderer);
        auto display = wlr_egl_get_display(egl);
        auto context = wlr_egl_get_context(egl);

        this->glContext = new QW::OpenGLContext(display, context, rc());
        bool ok = this->glContext->create();
        if (!ok)
            return false;

        q->setGraphicsDevice(QQuickGraphicsDevice::fromOpenGLContext(this->glContext));
    } else {
        return false;
    }

    QOffscreenSurface *offscreenSurface = new QW::OffscreenSurface(nullptr, q);
    offscreenSurface->create();

    QSGRhiSupport::RhiCreateResult result = rhiSupport->createRhi(q, offscreenSurface);
    if (!result.rhi) {
        qCWarning(lcWlRenderer, "WOutput::initRhi: Failed to initialize QRhi");
        return false;
    }

    rcd->rhi = result.rhi;
    // Ensure the QQuickRenderControl don't reinit the RHI
    rcd->ownRhi = true;
    if (!rc()->initialize())
        return false;
    rcd->ownRhi = result.own;
    Q_ASSERT(rcd->rhi == result.rhi);
    Q_ASSERT(!swapchain);

    return true;
}

void WOutputRenderWindowPrivate::updateSceneDPR()
{
    W_Q(WOutputRenderWindow);
    if (outputs.isEmpty()
        // Maybe the platform window is destroyed
        || !platformWindow) {
        return;
    }

    qreal maxDPR = 0.0;

    for (auto o : std::as_const(outputs)) {
        if (o->outputViewport()->output()->scale() > maxDPR)
            maxDPR = o->outputViewport()->output()->scale();
    }

    setSceneDevicePixelRatio(maxDPR);
    Q_EMIT q->effectiveDevicePixelRatioChanged(maxDPR);
}

void WOutputRenderWindowPrivate::sortOutputs()
{
    std::stable_sort(outputs.begin(), outputs.end(),
                     [] (const OutputHelper *o1, const OutputHelper *o2) {
        return o2->outputViewport()->depends().contains(o1->outputViewport());
    });
}

void WOutputRenderWindowPrivate::requestInspectScene()
{
    if (!isInitialized())
        return;

    if (!renderEnabled)
        return;

    if (inspectSceneStage != InspectSceneStage::EndInspect)
        return;

    if (inRendering) {
        pendingSceneInspectRequestAfterRender = true;
        return;
    }

    inspectSceneStage = InspectSceneStage::RequestPosted;
    QMetaObject::invokeMethod(q_func(), [this] {
            if (inspectSceneStage != InspectSceneStage::RequestPosted)
                return;
            inspectSceneAndScheduleFrames();
        }, Qt::QueuedConnection);
}

// ###: QQuickAnimatorController::advance symbol not export
static bool QQuickAnimatorController_advance(QQuickAnimatorController *ac)
{
    bool running = false;
    for (const QSharedPointer<QAbstractAnimationJob> &job : std::as_const(W_PRIVATE_MEMBER(*ac, QQuickAnimCtrl_m_animationRoots_tag{}))) {
        if (job->isRunning()) {
            running = true;
            break;
        }
    }

    for (QQuickAnimatorJob *job : std::as_const(W_PRIVATE_MEMBER(*ac, QQuickAnimCtrl_m_runningAnimators_tag{})))
        job->commit();

    return running;
}

void WOutputRenderWindowPrivate::inspectSceneAndScheduleFrames(OutputHelper *currentFrameOutput)
{
    if (!renderEnabled || outputs.isEmpty()) {
        if (inspectSceneStage == InspectSceneStage::RequestPosted)
            inspectSceneStage = InspectSceneStage::EndInspect;
        pendingSceneInspectRequestAfterRender = false;
        return;
    }

    Q_ASSERT(inspectSceneStage == InspectSceneStage::EndInspect
             || inspectSceneStage == InspectSceneStage::RequestPosted);
    Q_ASSERT(!inRendering);

    pendingSceneInspectRequestAfterRender = false;
    inspectSceneStage = InspectSceneStage::BeginInspect;

    W_Q(WOutputRenderWindow);
    for (OutputLayer *layer : std::as_const(layers))
        layer->beforeRender(q);

    // Drive plain QML animations from the frame itself, so their values for
    // this frame are taken before the scene is polished and synced. The
    // driver is thread-local, so rendering has to happen on the thread that
    // installed it.
    if (animationDriver->isRunning())
        animationDriver->advance(); // maybe make sceneGraphNeedsSync to true

    if (sceneGraphNeedsSync) {
        inspectSceneStage = InspectSceneStage::BeforePolishItems;
        rc()->polishItems();
        inspectSceneStage = InspectSceneStage::AfterPolishItems;

        if (rhi)
            rc()->beginFrame();

        inspectSceneStage = InspectSceneStage::BeforeSync;
        rc()->sync();
        inspectSceneStage = InspectSceneStage::AfterSync;

        if (rhi)
            rc()->endFrame();
        resetGlState();
        if (glContext)
            glContext->doneCurrent();

        sceneGraphNeedsSync = false;
    }

    // Commit animator values after sync, before damage settle, so updatePaintNode
    // cannot clobber them and settleDamage still sees the matrix change.
    // Inspect does not need this: beforeNodeSync already update()s while jobs run.
    animatorRunning = QQuickAnimatorController_advance(animationController.get());
    inspectSceneStage = InspectSceneStage::EndInspect;

    for (auto *helper : std::as_const(outputs)) {
        helper->inspectDirty();
        if (helper != currentFrameOutput && helper->isDirty())
            helper->scheduleFrame();
    }
}

void WOutputRenderWindowPrivate::render(OutputHelper *helper, bool doCommit)
{
    if (!renderEnabled)
        return;

    do {
        // Never commit a buffer while a page flip is still pending: the DRM
        // backend tracks the pending state pointer and a second commit here
        // loses the flip completion, freezing the output.
        if (helper->framePending())
            break;

        auto *outputPrivate = WOutputViewportPrivate::get(helper->outputViewport());
        // Render if output will be enabled OR has extraState to commit
        // Note: Even when disabling, we need to render once to commit the disabled state
        // (extraState will contain the ENABLED=false change)
        const bool shouldRender = helper->willBeEnabled() || helper->extraState();
        if (Q_UNLIKELY(!outputPrivate->renderable()) || !shouldRender)
            break;

        // Consume a pending scene inspect before rendering. Some scene graph
        // resources are released by Qt in AfterRenderingStage jobs (for
        // example WSurfaceItemContent's texture provider). Without sync()
        // between two render() calls, the old QSG nodes remain in the graph
        // while their material still points at the released QSGTexture, and
        // the next render crashes in material comparison. Only consume
        // RequestPosted here; sceneChanged() emitted by sync() itself must
        // not retrigger inspection.
        if (inspectSceneStage == InspectSceneStage::RequestPosted)
            inspectSceneAndScheduleFrames(helper);

        const bool dirty = helper->isDirty();
        if (!helper->needsFrame() && Q_UNLIKELY(!dirty))
            break;

        doRender(helper, doCommit && (dirty || helper->needsFrame()));
    } while(false);

    if (pendingSceneInspectRequestAfterRender)
        requestInspectScene();

    if (animatorRunning || animationDriver->isRunning()) {
        // If the frame is idle, calle the schedule frame maybe dead loop
        if (helper->framePending())
            helper->update();
        else
            requestInspectScene();
    }
}

void WOutputRenderWindowPrivate::doRender(OutputHelper *helper, bool doCommit, bool forceRender)
{
    Q_ASSERT(helper);
    Q_ASSERT(rendererList.isEmpty());
    Q_ASSERT(!inRendering);
    Q_ASSERT(inspectSceneStage < InspectSceneStage::BeginInspect);

    inRendering = true;
    [[maybe_unused]] auto cleanup = qScopeGuard([this] { inRendering = false; });

    W_Q(WOutputRenderWindow);

    if (rhi)
        rc()->beginFrame();

    Q_EMIT q->beforeRendering();
    runAndClearJobs(&beforeRenderingJobs);

    Q_ASSERT(helper->outputViewport()->output()->scale() <= helper->outputViewport()->devicePixelRatio());
    const auto &format = helper->output()->render_format;

    auto *primaryRenderer = helper->bufferRenderer();
    helper->render(primaryRenderer, format,
                   forceRender ? WOutputBufferRenderer::RenderFlags(WOutputBufferRenderer::ForceRender)
                               : WOutputBufferRenderer::RenderFlags(),
                   helper->outputViewport()->colorLoadPolicy());

    // A reused buffer has empty flush/render regions; do not feed the
    // previous frame's damage to the highlight overlay a second time.
    if (primaryRenderer->currentBuffer()
        && (!primaryRenderer->lastFlushRegion().isEmpty()
            || !primaryRenderer->lastRenderRegion().isEmpty())) {
        helper->addHighlightFrame(primaryRenderer);
    }

    WOutputBufferRenderer *bufferRenderer = helper->afterRender(forceRender);
    rendererList.clear();

    Q_EMIT q->afterRendering();
    runAndClearJobs(&afterRenderingJobs);

    if (rhi) {
        // WBufferRenderer::render() only submits its commands. The buffers rendered
        // for this frame are about to be used by the backend and capture clients,
        // so wait for the GPU once here. It must be before endFrame(): outside of
        // a frame QRhi::finish() does nothing on OpenGL.
        if (rhi->backend() == QRhi::OpenGLES2)
            rhi->finish();
        rc()->endFrame();
    }

    // prevent gles2-render exception in wlroots.
    // wlroots may have render operations after commit, so do
    // not move the location during the reset operation.
    // eg: screencopy ext-image-capture
    resetGlState();

    QList<QPointer<WOutput>> committedOutputs;

    bool didCommit = false;
    if (Q_LIKELY(doCommit && bufferRenderer)) {
        didCommit = helper->commit(bufferRenderer);
        if (didCommit)
            committedOutputs.append(helper->outputViewport()->output());
    }

    const bool rendered = bufferRenderer && bufferRenderer->currentBuffer();
    if (bufferRenderer)
        bufferRenderer->endRender();

    // endRender() consumes the viewport damage. If the rendered buffer was
    // not committed, the next commit must present a buffer with full damage.
    if (rendered && !didCommit)
        helper->needsFullCommit = true;
    // The layer compositor is an internal pass that is not damage
    // tracked, so its lastFlushRegion() is always full: feeding it to
    // the highlight overlay painted the whole output solid and kept
    // doing so on every frame. The primary pass already carries the
    // scene damage that drives the layers, and is recorded above.
    helper->resetState();

    resetGlState();

    // On Intel&Nvidia multi-GPU environment, wlroots using Intel card do render for all
    // outputs, and blit nvidia's output buffer in drm_connector_state_update_primary_fb,
    // the 'blit' behavior will make EGL context to Nvidia renderer. So must done current
    // OpenGL context here in order to ensure QtQuick always make EGL context to Intel
    // renderer before next frame.
    if (glContext)
        glContext->doneCurrent();

    inRendering = false;
    Q_EMIT q->renderEnd(committedOutputs);
}

static QQuickRenderControl *createOutputRenderControl()
{
    WSGContext::ensureInstalled();
    return new RenderControl();
}

// TODO: Support QWindow::setCursor
WOutputRenderWindow::WOutputRenderWindow(QObject *parent)
    : QQuickWindow(*new WOutputRenderWindowPrivate(this), createOutputRenderControl())
{
    setObjectName(QW::RenderWindow::id());

    if (parent)
        QObject::setParent(parent);

    connect(contentItem(), &QQuickItem::widthChanged, this, &WOutputRenderWindow::widthChanged);
    connect(contentItem(), &QQuickItem::heightChanged, this, &WOutputRenderWindow::heightChanged);
    // renderwindow inherits qquickwindow, default no focusscope-isolation & no focus on contentItem(QQuickRootItem) when startup
    // setFocus(true) to deliver focus to children on startup,
    // set focusscope to persist & restore in-scope focusItem, even after other item takes away the focus
    // see [QQuickApplicationWindow](qt6/qtdeclarative/src/quicktemplates/qquickapplicationwindow.cpp)
    contentItem()->setFlag(QQuickItem::ItemIsFocusScope);
    contentItem()->setFocus(true);

    {
        const QByteArray raw = qgetenv("WAYLIB_DEBUG_DAMAGE").trimmed().toLower();
        DamageVisual visual = DamageVisual::Off;
        if (raw == "highlight" || raw == "1" || raw == "true" || raw == "on")
            visual = DamageVisual::Highlight;
        if (visual != DamageVisual::Off)
            qCInfo(lcWlRenderer) << "WAYLIB_DEBUG_DAMAGE=" << raw.constData();
        d_func()->damageVisual = visual;
    }

    qGuiApp->installEventFilter(this);
}

WOutputRenderWindow::~WOutputRenderWindow()
{
    Q_D(WOutputRenderWindow);
    // Drop frame/needs_frame listeners while outputs are still usable;
    // ~WListenerOwner teardowns cross-object groups automatically.
    d->listenerOwner.reset();

    qGuiApp->removeEventFilter(this);

    renderControl()->disconnect(this);
    renderControl()->invalidate();
    // Blit RHI managers are QObject children of this window and import the
    // RenderControl-owned GL context. Destroy them here, before
    // delete renderControl() frees that context. Otherwise QRhi::~QRhi()
    // makeCurrent() SIGSEGVs during QObject::deleteChildren().
    WRenderBufferNode::destroyWindowDataManagers(this);
    delete renderControl();
}

void WOutputRenderWindow::setDamageTrackingEnabled(bool enabled)
{
    // Each renderer applies the mode in its next settle, so every output
    // picks it up on its next rendered frame. No frame is scheduled here.
    WSGBatchRenderer::Renderer::setDamageTrackingEnabled(enabled);
}

bool WOutputRenderWindow::damageTrackingEnabled()
{
    return WSGBatchRenderer::Renderer::damageTrackingEnabled();
}

QQuickRenderControl *WOutputRenderWindow::renderControl() const
{
    auto wd = QQuickWindowPrivate::get(this);
    return wd->renderControl;
}

void WOutputRenderWindow::attach(WOutputViewport *output)
{
    Q_D(WOutputRenderWindow);

    Q_ASSERT(output->output());
    const bool containsOutput = d->containsOutput(output->output());
    auto newOutput = new OutputHelper(output, this);
    d->outputs << newOutput;
    d->sortOutputs();

    if (d->m_renderer) {
        auto wlrOut = newOutput->output();
        if (wlrOut->renderer != d->m_renderer)
            wlr_output_init_render(wlrOut, d->m_allocator, d->m_renderer);
        Q_EMIT outputViewportInitialized(output);
    }

    if (!containsOutput) {
        auto *wlrOut = newOutput->output();
        auto *woutput = output->output();
        auto *owner = d->listenerOwner.get();
        // On hot-unplug WBackend deletes WOutput from the native destroy
        // callback; ~WOutput::teardown() drops this owner group before
        // wlr_output_finish asserts empty frame/needs_frame lists.
        // One frame listener per WOutput; an output can briefly have more
        // than one viewport helper during replacement, so render every
        // helper currently attached to this output.
        woutput->listeners(owner)->add(&wlrOut->events.frame, this, [d, wlrOut] {
            for (auto *helper : std::as_const(d->outputs)) {
                if (helper->output() != wlrOut)
                    continue;
                // Maybe trigger by animator
                if (helper->sceneNeedsInspectWhenFrame) {
                    helper->sceneNeedsInspectWhenFrame = false;
                    d->inspectSceneAndScheduleFrames(helper);
                }

                d->render(helper, true);
            }
        });
        woutput->listeners(owner)->add(&wlrOut->events.needs_frame, woutput,
                                       &WOutput::scheduleFrame);
    }

    if (!d->isInitialized())
        return;

    d->updateSceneDPR();
    d->init(newOutput);
    newOutput->update();

    if (!newOutput->layers().isEmpty()) {
        if (auto od = WOutputViewportPrivate::get(output)) {
            od->notifyLayersChanged();
            od->notifyHardwareLayersChanged();
        }
    }
}

void WOutputRenderWindow::detach(WOutputViewport *output)
{
    Q_D(WOutputRenderWindow);

    int index = d->indexOfOutputHelper(output);
    Q_ASSERT(index >= 0);

    auto outputHelper = d->outputs.takeAt(index);
    const auto hasLayer = !outputHelper->layers().isEmpty();

    // During destruction, ~WOutputRenderWindow() already reset
    // listenerOwner — teardown() removed all listener groups from every
    // WOutput. Calling removeListeners here is redundant and triggers
    // "no listener group" warnings (or Q_ASSERT on null owner).
    if (!d->inDestructor) {
        if (auto *woutput = output->output()) {
            auto *owner = d->listenerOwner.get();
            woutput->listeners(owner)->disconnectFor(outputHelper);
            if (!d->containsOutput(woutput))
                woutput->removeListeners(owner);
        }
    }

    outputHelper->invalidate();
    outputHelper->deleteLater();

    if (d->inDestructor || !d->isInitialized())
        return;

    d->updateSceneDPR();

    if (hasLayer) {
        if (auto od = WOutputViewportPrivate::get(output)) {
            od->notifyLayersChanged();
            od->notifyHardwareLayersChanged();
        }
    }
}

void WOutputRenderWindow::attach(WOutputLayer *layer, WOutputViewport *output)
{
    Q_D(WOutputRenderWindow);

    auto wapper = d->ensureOutputLayer(layer);
    Q_ASSERT(!wapper->outputs().contains(output));
    wapper->outputs().append(output);

    auto outputHelper = d->getOutputHelper(output);
    if (outputHelper && outputHelper->attachLayer(wapper))
        outputHelper->update();

    connect(layer, &WOutputLayer::flagsChanged,
            outputHelper, &OutputHelper::update);
    connect(layer, &WOutputLayer::colorLoadPolicyChanged,
            outputHelper, &OutputHelper::update);
    connect(layer, &WOutputLayer::zChanged,
            outputHelper, &OutputHelper::update);

    if (auto od = WOutputViewportPrivate::get(output)) {
        od->notifyLayersChanged();
        od->notifyHardwareLayersChanged();
    }
}

void WOutputRenderWindow::attach(WOutputLayer *layer, WOutputViewport *output,
                                 WOutputViewport *mapFrom, QQuickItem *mapTo)
{
    Q_ASSERT(mapTo->window() == this);

    attach(layer, output);
    Q_D(WOutputRenderWindow);

    OutputLayer *wapper = d->getOutputLayer(layer);
    Q_ASSERT(wapper);

    OutputHelper *helper = d->getOutputHelper(output);
    Q_ASSERT(helper);

    auto layerData = helper->getLayer(wapper);
    Q_ASSERT(layerData);

    layerData->mapFrom = d->getOutputHelper(mapFrom);
    Q_ASSERT(layerData->mapFrom);
    layerData->mapFromLayer = layerData->mapFrom->getLayer(wapper);
    Q_ASSERT(layerData->mapFromLayer);
    layerData->mapTo = mapTo;
}

void WOutputRenderWindow::detach(WOutputLayer *layer, WOutputViewport *output)
{
    Q_D(WOutputRenderWindow);

    Q_ASSERT(d->indexOfOutputLayer(layer) >= 0);
    auto wapper = d->ensureOutputLayer(layer);
    Q_ASSERT(wapper->outputs().contains(output));
    wapper->outputs().removeOne(output);

    auto outputHelper = d->getOutputHelper(output);
    if (!outputHelper)
        return;

    bool ok = layer->disconnect(outputHelper);
    Q_ASSERT(ok);

    outputHelper->detachLayer(wapper);
    outputHelper->update();

    if (auto od = WOutputViewportPrivate::get(output)) {
        od->notifyLayersChanged();
        od->notifyHardwareLayersChanged();
    }
}

QList<WOutputLayer *> WOutputRenderWindow::layers(const WOutputViewport *output) const
{
    Q_D(const WOutputRenderWindow);

    QList<WOutputLayer*> list;

    int index = d->indexOfOutputHelper(output);
    Q_ASSERT(index >= 0);
    OutputHelper *helper = d->outputs.at(index);

    for (auto l : std::as_const(helper->layers()))
        list << l->layer->layer;

    return list;
}

QList<WOutputLayer *> WOutputRenderWindow::hardwareLayers(const WOutputViewport *output) const
{
    Q_D(const WOutputRenderWindow);

    QList<WOutputLayer*> list;

    int index = d->indexOfOutputHelper(output);
    Q_ASSERT(index >= 0);
    OutputHelper *helper = d->outputs.at(index);

    for (auto l : std::as_const(helper->layers()))
        if (l->layer->layer->inOutputsByHardware().contains(output))
            list << l->layer->layer;

    return list;
}

WOutputHelper *WOutputRenderWindow::getOutputHelper(WOutputViewport *output) const
{
    Q_D(const WOutputRenderWindow);
    return d->getOutputHelper(output);
}

namespace {
class BufferNodeDumpJob : public QRunnable
{
public:
    BufferNodeDumpJob(QQuickWindow *window, const QString &dir, QQuickItem *rootItem)
        : m_window(window)
        , m_dir(dir)
        , m_rootItem(rootItem)
    {
    }

    void run() override
    {
        if (m_window)
            WRenderBufferNode::dumpTextures(m_window, m_dir, m_rootItem);
    }

private:
    QPointer<QQuickWindow> m_window;
    QString m_dir;
    QQuickItem *m_rootItem = nullptr;
};
}

void WOutputRenderWindow::requestBufferNodeDump(const QString &dir, QQuickItem *rootItem)
{
    if (dir.isEmpty())
        return;
    // The dump reads dmabuf textures, which needs the renderer's context, so it
    // runs after a frame rather than on the caller's thread.
    scheduleRenderJob(new BufferNodeDumpJob(this, dir, rootItem),
                      QQuickWindow::AfterRenderingStage);

    W_D(WOutputRenderWindow);
    d->requestInspectScene();
}

void WOutputRenderWindow::init(wlr_renderer *renderer, wlr_allocator *allocator)
{
    Q_D(WOutputRenderWindow);
    Q_ASSERT(!d->m_renderer);
    Q_ASSERT(!d->m_allocator);
    Q_ASSERT(renderer);
    Q_ASSERT(allocator);

    d->m_renderer = renderer;
    d->m_allocator = allocator;

    for (auto output : std::as_const(d->outputs)) {
        auto wlrOut = output->output();
        if (wlrOut->renderer != d->m_renderer)
            wlr_output_init_render(wlrOut, d->m_allocator, d->m_renderer);
        Q_EMIT outputViewportInitialized(output->outputViewport());
    }

    if (d->componentCompleted) {
        d->init();
    }
}

wlr_renderer *WOutputRenderWindow::renderer() const
{
    Q_D(const WOutputRenderWindow);
    return d->m_renderer;
}

wlr_allocator *WOutputRenderWindow::allocator() const
{
    Q_D(const WOutputRenderWindow);
    return d->m_allocator;
}

WBufferRenderer *WOutputRenderWindow::currentRenderer() const
{
    Q_D(const WOutputRenderWindow);
    return d->rendererList.isEmpty() ? nullptr : d->rendererList.top();
}

bool WOutputRenderWindow::inRendering() const
{
    Q_D(const WOutputRenderWindow);
    return d->inRendering;
}

void WOutputRenderWindow::setRenderEnabled(bool enabled) {
    Q_D(WOutputRenderWindow);

    if (d->renderEnabled == enabled)
        return;
    d->renderEnabled = enabled;
    if (d->renderEnabled)
        d->requestInspectScene();
}

QList<QPointer<QQuickItem>> WOutputRenderWindow::paintOrderItemList(QQuickItem *root, std::function<bool(QQuickItem*)> filter)
{
    QStack<QQuickItem *> nodes;
    QList<QPointer<QQuickItem>> result;
    nodes.push(root);
    while (!nodes.isEmpty()){
        auto node = nodes.pop();
        if (!node)
            continue;
        if (!filter || filter(node)) {
            result.append(node);
        }
        auto childItems = QQuickItemPrivate::get(node)->paintOrderChildItems();
        for (auto child = childItems.crbegin(); child != childItems.crend(); child++) {
            nodes.push(*child);
        }
    }
    return result;
}

bool WOutputRenderWindow::disableLayers() const
{
    Q_D(const WOutputRenderWindow);
    return d->disableLayers;
}

void WOutputRenderWindow::setDisableLayers(bool newDisableLayers)
{
    Q_D(WOutputRenderWindow);
    if (d->disableLayers == newDisableLayers)
        return;
    d->disableLayers = newDisableLayers;
    d->requestInspectScene();

    Q_EMIT disableLayersChanged();
}

QColor WOutputRenderWindow::damageHighlightColor()
{
    return WRegionHighlightItem::highlightColor();
}

void WOutputRenderWindow::setDamageHighlightColor(const QColor &color)
{
    WRegionHighlightItem::setHighlightColor(color);
}

QColor WOutputRenderWindow::damageHighlightOutlineColor()
{
    return WRegionHighlightItem::outlineColor();
}

void WOutputRenderWindow::setDamageHighlightOutlineColor(const QColor &color)
{
    WRegionHighlightItem::setOutlineColor(color);
}

int WOutputRenderWindow::damageHighlightFadeMs()
{
    return WRegionHighlightItem::fadeOutMs();
}

void WOutputRenderWindow::setDamageHighlightFadeMs(int ms)
{
    WRegionHighlightItem::setFadeOutMs(ms);
}

WOutputRenderWindow::DamageVisual WOutputRenderWindow::damageVisual() const
{
    Q_D(const WOutputRenderWindow);
    return d->damageVisual;
}

void WOutputRenderWindow::setDamageVisual(DamageVisual visual)
{
    Q_D(WOutputRenderWindow);
    if (d->damageVisual == visual)
        return;
    d->damageVisual = visual;

    for (OutputHelper *output : std::as_const(d->outputs))
        output->updateHighlightItem();

    Q_EMIT damageVisualChanged();
}

void WOutputRenderWindow::render(WOutputViewport *output, bool doCommit)
{
    Q_D(WOutputRenderWindow);

    if (!d->renderEnabled)
        return;

    int index = d->indexOfOutputHelper(output);
    Q_ASSERT(index >= 0);

    if (d->inRendering)
        return;

    auto outputHelper = d->outputs.at(index);
    // Explicit renders must process pending scene graph work (for example
    // grabToImage) and draw a frame even when the scene is idle.
    d->sceneGraphNeedsSync = true;
    d->inspectSceneAndScheduleFrames(outputHelper);
    d->doRender(outputHelper, doCommit, true);

    if (d->pendingSceneInspectRequestAfterRender)
        d->requestInspectScene();
}

void WOutputRenderWindow::update(WOutputViewport *output)
{
    Q_D(WOutputRenderWindow);
    int index = d->indexOfOutputHelper(output);
    Q_ASSERT(index >= 0);
    auto outputHelper = d->outputs.at(index);
    outputHelper->update();
}

void WOutputRenderWindow::scheduleFrame(WOutputViewport *output)
{
    Q_D(WOutputRenderWindow);
    int index = d->indexOfOutputHelper(output);
    Q_ASSERT(index >= 0);
    d->outputs.at(index)->scheduleFrame();
}

qreal WOutputRenderWindow::width() const
{
    return contentItem()->width();
}

qreal WOutputRenderWindow::height() const
{
    return contentItem()->height();
}

void WOutputRenderWindow::setWidth(qreal arg)
{
    QQuickWindow::setWidth(arg);
    contentItem()->setWidth(arg);
}

void WOutputRenderWindow::setHeight(qreal arg)
{
    QQuickWindow::setHeight(arg);
    contentItem()->setHeight(arg);
}

void WOutputRenderWindow::markItemClipRectDirty(QQuickItem *item)
{
    class MarkItemClipRectDirtyJob : public QRunnable
    {
    public:
        MarkItemClipRectDirtyJob(QQuickItem *item)
            : item(item) { }
        void run() override {
            if (!item)
                return;
            auto d = QQuickItemPrivate::get(item);
            if (auto clip = d->clipNode()) {
                clip->setClipRect(item->clipRect());
                clip->update();
            }
        }
        QPointer<QQuickItem> item;
    };

    // Delay clean the qt rhi textures.
    scheduleRenderJob(new MarkItemClipRectDirtyJob(item),
                      QQuickWindow::AfterSynchronizingStage);
}

void WOutputRenderWindow::classBegin()
{
    Q_D(WOutputRenderWindow);
    d->componentCompleted = false;
}

void WOutputRenderWindow::componentComplete()
{
    Q_D(WOutputRenderWindow);
    d->componentCompleted = true;

    if (d->m_renderer)
        d->init();
}

bool WOutputRenderWindow::event(QEvent *event)
{
    if (QW::RenderWindow::beforeDisposeEventFilter(this, event)) {
        event->accept();
        QW::RenderWindow::afterDisposeEventFilter(this, event);
        return true;
    }

    bool isAccepted = QQuickWindow::event(event);
    if (QW::RenderWindow::afterDisposeEventFilter(this, event))
        return true;

    return isAccepted;
}

bool WOutputRenderWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->isInputEvent() && watched->isQuickItemType()) {
        auto ie = static_cast<QInputEvent*>(event);
        auto seat = WSeat::fromInputEvent(ie);
        if (!seat) return true;
        if (seat->filterEventBeforeDisposeStage(qobject_cast<QQuickItem*>(watched), ie))
            return true;
    }

    return QQuickWindow::eventFilter(watched, event);
}

WAYLIB_SERVER_END_NAMESPACE

#include "moc_woutputrenderwindow.cpp"

