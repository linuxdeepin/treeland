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
            , hasCommittedPresentation(false)
            , lastCommittedEnabled(false)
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

        // Overlay presentation. Snapshot only after a successful commit.
        uint hasCommittedPresentation : 1; // false until enable/rect have been committed once
        uint lastCommittedEnabled : 1;     // isEnabled() at the last successful commit

        QRectF mapRect;
        QRectF noClipMapRect;
        QRect mapToOutput;
        QRect lastCommittedMapToOutput;
        QSize pixelSize;
        QMatrix4x4 renderMatrix;
        std::shared_ptr<WSGViewport> viewport = std::make_shared<WSGViewport>();
        QPointer<QQuickItem> debugRectangle;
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

    inline bool damageDebugNeedsFrame() const {
        return m_highlight && m_highlight->overlay()
            && m_highlight->overlay()->needsAnotherFrame();
    }

    inline const QList<LayerData*> &layers() const {
        return m_layers;
    }

    inline void invalidate() {
        delete m_highlight;
        m_highlight = nullptr;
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
    void ensureHighlight();

    wlr_buffer *render(WOutputBufferRenderer *renderer,
                       const QSize &pixelSize, uint32_t format,
                       WOutputBufferRenderer::RenderFlags flags,
                       WGlobal::ColorLoadPolicy mode,
                       const QMatrix4x4 &renderMatrix,
                       const QRectF &sourceRect = {},
                       const QRectF &targetRect = {},
                       qreal dpr = 0);
    wlr_buffer *render(WOutputBufferRenderer *renderer, uint32_t format,
                       WOutputBufferRenderer::RenderFlags flags = {},
                       WGlobal::ColorLoadPolicy mode = WGlobal::ColorLoadPolicy::DontCare);
    // Feeds the settled cycle flush to the damage highlight overlay. Call
    // after the output renderer's endRender(). Flush is pure scene damage;
    // the render region additionally covers buffer-age repaints, which did
    // not change and must not light up.
    inline void addHighlightFrame(WBufferRenderer *renderer) {
        if (m_highlight) {
            m_highlight->addFrame(renderer->lastFlushRegion(),
                                  renderer->lastRenderRegion());
        }
    }
    static bool visualizeLayers() {
        static bool on = qEnvironmentVariableIsSet("WAYLIB_VISUALIZE_LAYERS");
        return on;
    }

    wlr_buffer *renderLayer(LayerData *layer, bool *dontEndRenderAndReturnNeedsEndRender);
    bool ensureLayerRenderer(LayerData *layer);
    bool updateLayerGeometry(LayerData *layer, qreal *dpr);
    bool layerPresentationChanged(const LayerData *layer) const;
    // True when what the plane should show differs from what was last
    // committed: a layer added/removed (layerStateDirty) or a surviving
    // layer's enabled state or placement changed.
    bool layerPresentationDirty() const;
    void snapshotLayerPresentation();
    bool inspectNeedsFrame();
    bool primaryNeedsFrame();
    bool layerNeedsFrame(LayerData *layer);
    WOutputBufferRenderer *afterRender();
    WOutputBufferRenderer *compositeLayers(const QList<LayerData*> layers);
    bool commit(WOutputBufferRenderer *buffer, bool presentLastBuffer = false);
    bool tryToHardwareCursor(const LayerData *layer);

    WOutputViewport *m_output = nullptr;
    QPointer<WRegionHighlightItem> m_highlight;
    std::shared_ptr<WSGViewport> m_cursorViewport = std::make_shared<WSGViewport>();
    QList<LayerData*> m_layers;
    WOutputBufferRenderer *m_lastCommitBuffer = nullptr;
    // only for render cursor
    QPointer<WOutputBufferRenderer> m_cursorRenderer;
    BufferRendererProxy *m_cursorLayerProxy = nullptr;
    bool m_cursorDirty = false;
    bool m_hardwareCursorRenderComplete = false;
    // A layer was added or removed since the last committed frame. A removed
    // layer's LayerData is deleted, so this cannot be derived from m_layers;
    // it is a state-only output transaction and has to be committed even
    // while another frame is pending, otherwise the plane keeps the last
    // committed layer buffer (a dropped highlight stays on screen).
    bool layerStateDirty = false;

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
        // QML animations are otherwise advanced by Qt's fixed-interval
        // QUnifiedTimer, which is decoupled from output frames. Advancing them
        // from doRender() ties every animation to the rendered frame instead.
        animationDriver.reset(new QAnimationDriver());
        // The driver replaces Qt's fixed-interval timer, so the frame it is
        // advanced on has to be requested here as well: an animation that
        // starts while nothing repaints the scene (e.g. started by a timer or
        // by a state change that has not changed any visible property yet)
        // would otherwise never get a frame and stay frozen forever.
        QObject::connect(animationDriver.data(), &QAnimationDriver::started,
                         animationDriver.data(), [this] {
            scheduleDoRender();
        });
        animationDriver->install();
    }
    ~WOutputRenderWindowPrivate() {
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

    void doRender(OutputHelper *helper, bool forceRender, bool doCommit);
    void requestSceneInspect();
    void inspectSceneAndScheduleFrames();

    inline void pushRenderer(WBufferRenderer *renderer) {
        rendererList.push(renderer);
    }

    inline void scheduleDoRender() {
        if (!isInitialized())
            return; // Not initialized

        // advance()/beforeNodeSync call update() from inside doRender.
        // Latch it; the frame callback cannot be nested.
        if (inRendering) {
            renderScheduleNeeded = true;
            return;
        }

        renderScheduleNeeded = false;

        Q_Q(WOutputRenderWindow);
        q->update();
    }

    Q_DECLARE_PUBLIC(WOutputRenderWindow)

    // Drive flags. Packed; do not take addresses.
    uint componentCompleted : 1 = true;   // QML componentComplete has run
    uint inRendering : 1 = false;         // inside doRender
    uint inInspect : 1 = false;           // inside inspectSceneAndScheduleFrames
    uint inspectPosted : 1 = false;       // a queued inspect slot is already posted
    uint sceneInspectNeeded : 1 = false;  // sceneChanged still owes an inspect pass
    uint sceneGraphNeedsSync : 1 = false; // QML changed; next inspect/doRender must sync
    uint renderEnabled : 1 = true;        // doRender/inspect no-op while false
    uint disableLayers : 1 = false;       // skip output layers unless a layer forces itself
    uint renderScheduleNeeded : 1 = false; // update() arrived during doRender; schedule after it returns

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

void OutputHelper::ensureHighlight()
{
    if (!m_output)
        return;
    if (renderWindow()->damageVisual() != WOutputRenderWindow::DamageVisual::Highlight) {
        WSGDamageLog::debug() << "highlight: damage visual is"
                              << int(renderWindow()->damageVisual())
                              << "- skipping overlay";
        return;
    }
    if (WOutputViewportPrivate::get(m_output)->offscreen) {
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
        if (!primary->lastBuffer()) {
            if (auto viewport = primary->viewport().lock())
                viewport->markFull();
        }
    }

    if (m_cursorLayerProxy && m_cursorLayerProxy->sourceItem() == l->renderer) {
        // Clear hardware cursor
        tryToHardwareCursor(nullptr);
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
        if (m_lastCommitBuffer == m_layerCompositor)
            m_lastCommitBuffer = nullptr;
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

wlr_buffer *OutputHelper::render(WOutputBufferRenderer *renderer,
                                      const QSize &pixelSize, uint32_t format,
                                      WOutputBufferRenderer::RenderFlags flags,
                                      WGlobal::ColorLoadPolicy mode,
                                      const QMatrix4x4 &renderMatrix,
                                      const QRectF &sourceRect,
                                      const QRectF &targetRect,
                                      qreal dpr)
{
    renderer->setPixelSize(pixelSize);
    renderer->setDevicePixelRatio(dpr > 0 ? dpr : devicePixelRatio());
    if (auto viewport = renderer->viewport().lock())
        viewport->setRenderParameters(renderMatrix, sourceRect, targetRect);
    renderWindowD()->pushRenderer(renderer);
    // The frame consumes the damage committed for this mapping; settle after
    // the pixel size and viewport parameters above and before the cycle. The
    // inspection pass settles for scheduling, but damage can arrive between it
    // and this render, and render() asserts a settle happened.
    renderer->settleDamage();
    return renderer->render(format, flags, mode);
}
wlr_buffer *OutputHelper::render(WOutputBufferRenderer *renderer, uint32_t format,
                                 WOutputBufferRenderer::RenderFlags flags,
                                 WGlobal::ColorLoadPolicy mode)
{
    return render(renderer, outputViewport()->output()->size(), format, flags, mode,
                  m_output->renderMatrix(),
                  m_output->effectiveSourceRect(),
                  m_output->targetRect());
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

bool OutputHelper::ensureLayerRenderer(LayerData *layer)
{
    auto source = layer->layer->layer->parent();
    if (!source->parentItem() || source->window() != renderWindow())
        return false;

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

bool OutputHelper::updateLayerGeometry(LayerData *layer, qreal *dprOut)
{
    auto source = layer->layer->layer->parent();
    if (!source->parentItem() || source->window() != renderWindow()) {
        layer->mapToOutput = {};
        return false;
    }

    qreal dpr = devicePixelRatio();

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
        dpr = layer->mapFrom->devicePixelRatio();
    }

    // clip to WOutputViewport
    mapRect = mapRect & QRectF(QPointF(0, 0), outputViewport()->size());

    QSize pixelSize;
    const auto tmpSize = mapRect.size() * dpr;

    if (layerFlags & WOutputLayer::DontClip) {
        pixelSize.rwidth() = qCeil(tmpSize.width());
        pixelSize.rheight() = qCeil(tmpSize.height());
    } else {
        // Limitation max buffer
        const auto maxSize = qMax(source->width(), source->height()) * dpr;
        pixelSize.rwidth() = qCeil(qMin(tmpSize.width(), maxSize));
        pixelSize.rheight() = qCeil(qMin(tmpSize.height(), maxSize));
    }

    if (mapRect.isEmpty()) {
        layer->mapRect = {};
        layer->mapToOutput = {};
        if (dprOut)
            *dprOut = dpr;
        return false;
    }
    Q_ASSERT(!pixelSize.isEmpty());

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

    layer->mapToOutput = QRect((layer->mapRect.topLeft() * dpr).toPoint(), layer->pixelSize);
    if (dprOut)
        *dprOut = dpr;
    return true;
}

bool OutputHelper::layerPresentationChanged(const LayerData *layer) const
{
    if (!layer->hasCommittedPresentation)
        return true;
    if (bool(layer->lastCommittedEnabled) != layer->layer->isEnabled())
        return true;
    return layer->lastCommittedMapToOutput != layer->mapToOutput;
}

bool OutputHelper::layerPresentationDirty() const
{
    if (layerStateDirty)
        return true;
    for (const auto *layer : m_layers) {
        if (layerPresentationChanged(layer))
            return true;
    }
    return false;
}

void OutputHelper::snapshotLayerPresentation()
{
    layerStateDirty = false;
    for (auto *layer : std::as_const(m_layers)) {
        layer->hasCommittedPresentation = true;
        layer->lastCommittedEnabled = layer->layer->isEnabled();
        layer->lastCommittedMapToOutput = layer->mapToOutput;
    }
}

bool OutputHelper::inspectNeedsFrame()
{
    if (extraState() || output()->attach_render_locks > 0)
        return true;

    if (layerStateDirty)
        return true;

    if (primaryNeedsFrame())
        return true;

    for (auto *layer : std::as_const(m_layers)) {
        if (layerNeedsFrame(layer))
            return true;
    }

    return false;
}

// Syncs the primary renderer's size and mapping and says whether it has to
// redraw.
bool OutputHelper::primaryNeedsFrame()
{
    auto *primary = bufferRenderer();
    primary->setPixelSize(outputViewport()->output()->size());
    primary->setDevicePixelRatio(devicePixelRatio());
    if (auto viewport = primary->viewport().lock()) {
        viewport->setRenderParameters(m_output->renderMatrix(),
                                      m_output->effectiveSourceRect(),
                                      m_output->targetRect());
    }
    return primary->settleDamage();
}

// Syncs one layer's renderer (creating it and its geometry when needed) and
// says whether it has to redraw. A disabled or unmappable layer still counts
// when its presentation changed, because the committed layer set has to follow.
bool OutputHelper::layerNeedsFrame(LayerData *layer)
{
    if (!layer->layer->isEnabled() || !ensureLayerRenderer(layer))
        return layerPresentationChanged(layer);

    qreal dpr = devicePixelRatio();
    if (!updateLayerGeometry(layer, &dpr))
        return layerPresentationChanged(layer);

    const QRectF sourceRect(layer->mapRect.topLeft() - layer->noClipMapRect.topLeft(),
                            layer->mapRect.size());
    const QRectF targetRect(QPointF(0, 0), layer->mapRect.size());
    layer->renderer->setPixelSize(layer->pixelSize);
    layer->renderer->setDevicePixelRatio(dpr);
    if (auto viewport = layer->renderer->viewport().lock())
        viewport->setRenderParameters(layer->renderMatrix, sourceRect, targetRect);

    return layerPresentationChanged(layer) || layer->renderer->settleDamage();
}

wlr_buffer *OutputHelper::renderLayer(LayerData *layer, bool *dontEndRenderAndReturnNeedsEndRender)
{
    if (!ensureLayerRenderer(layer))
        return nullptr;

    qreal dpr = devicePixelRatio();
    if (!updateLayerGeometry(layer, &dpr))
        return nullptr;

    auto buffer = layer->renderer->lastBuffer();

    const QRectF sr = QRectF(layer->mapRect.topLeft() - layer->noClipMapRect.topLeft(), layer->mapRect.size());
    const QRectF tr(QPointF(0, 0), layer->mapRect.size());
    layer->renderer->setPixelSize(layer->pixelSize);
    layer->renderer->setDevicePixelRatio(dpr);
    if (auto viewport = layer->renderer->viewport().lock())
        viewport->setRenderParameters(layer->renderMatrix, sr, tr);

    // Settle even when there is no previous buffer: the cycle about to start
    // consumes the damage this settle commits, and render() asserts it.
    const bool layerDirty = layer->renderer->settleDamage();
    const bool redrawLayer = !buffer || layerDirty;
    if (redrawLayer) {
        layer->renderer->setSize(layer->pixelSize / dpr);

        const bool alpha = !layer->layer->layer->flags().testFlag(WOutputLayer::NoAlpha);
        auto mode = layer->layer->layer->colorLoadPolicy();
        if (visualizeLayers()) {
            if (mode == WGlobal::ColorLoadPolicy::Clear) {
                qCWarning(lcWlRenderer) << "Layer" << layer->layer->layer
                    << "requires Clear but visualizeLayers forces Preserve";
            }
            mode = WGlobal::ColorLoadPolicy::Preserve;
        }
        buffer = render(layer->renderer, layer->pixelSize,
                             // TODO: Allows control format by WOutputLayer
                             alpha ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888,
                             WOutputBufferRenderer::DontConfigureSwapchain, mode,
                             layer->renderMatrix, sr, tr, dpr);
        if (buffer) {
            if (dontEndRenderAndReturnNeedsEndRender) {
                *dontEndRenderAndReturnNeedsEndRender = true;
            } else {
                layer->renderer->endRender();
            }
        } else if (dontEndRenderAndReturnNeedsEndRender) {
            *dontEndRenderAndReturnNeedsEndRender = false;
        }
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

WOutputBufferRenderer *OutputHelper::afterRender()
{
    ensureHighlight();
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
        if (m_hardwareCursorRenderComplete) {
            tryToHardwareCursor(nullptr);
        }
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
        // A capture reads only the primary buffer, so no other layer may stay
        // on a hardware plane while it is locked.
        const bool pinToPrimary = isSoftwareCursor || (captureLocked && !cursor);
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

    if (!hasHardwareCursor && m_cursorRenderer) {
        // Clear hardware cursor
        tryToHardwareCursor(nullptr);
        // Don't cleanCursorRender(), maybe will use in next frame
    }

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

    return compositeLayers(needsCompositeLayers);
}

WOutputBufferRenderer *OutputHelper::compositeLayers(const QList<LayerData*> layers)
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
    for (int i = layers.count() + 1; i < m_layerProxys.count(); ++i) {
        auto proxy = m_layerProxys.takeAt(i);
        proxy->setVisible(false);
        proxy->deleteLater();
    }

    // for the new QQuickItem
    renderWindowD()->updateDirtyNodes();

    // The compositor is rebuilt from scratch every frame: ignore whatever
    // damage it still tracks and paint it whole.
    m_layerCompositor->markFullDamage();
    const bool ok = render(m_layerCompositor, m_output->output()->size(),
                                this->output()->render_format, {},
                                WGlobal::ColorLoadPolicy::Preserve,
                                {}, m_output->effectiveSourceRect(),
                                m_output->targetRect());

    if (ok) {
        // stop primary render
        if (bufferRenderer()->currentBuffer())
            bufferRenderer()->endRender();
        return m_layerCompositor;
    }

    return bufferRenderer();
}

bool OutputHelper::commit(WOutputBufferRenderer *buffer, bool presentLastBuffer)
{
    if (outputViewport()->offscreen())
        return true;

    bool ok = false;
    if (!buffer || !buffer->currentBuffer()) {
        Q_ASSERT(!this->buffer());
        // A state-only commit leaves the plane on whatever buffer it scanned
        // last. After a software-composited layer was dropped that is the
        // layer compositor's buffer, which still carries the layer; the plane
        // would keep it until this output renders again. Present the
        // renderer's last buffer again instead, so the plane shows this
        // renderer's content without a full re-render.
        if (buffer && presentLastBuffer && buffer->lastBuffer())
            setBuffer(buffer->lastBuffer());
        ok = WOutputHelper::commit();
    } else {
        setBuffer(buffer->currentBuffer());

        if (m_lastCommitBuffer == buffer) {
            const WDamageRegion &damageRegion = buffer->lastFlushRegion();
            if (!damageRegion.isFull) {
                WPixmanRegion bufferDamage =
                    damageRegion.region.mappedOuter(buffer->sceneToBufferTransform());
                bufferDamage &= QRect(QPoint(), buffer->pixelSize());
                setDamage(bufferDamage);
            }
        }

        m_lastCommitBuffer = buffer;
        ok = WOutputHelper::commit();
    }
    if (ok)
        snapshotLayerPresentation();
    return ok;
}

bool OutputHelper::tryToHardwareCursor(const LayerData *layer)
{
    do {
        auto set_cursor = output()->impl->set_cursor;
        auto buffer = layer && layer->renderer->lastBuffer()
                          ? layer->renderer->lastBuffer()
                          : nullptr;
        if (!buffer) {
            if (!m_hardwareCursorRenderComplete)
                return true;

            if (set_cursor)
                set_cursor(output(), buffer, 0, 0);
            m_hardwareCursorRenderComplete = false;
            return true;
        }

        if (output()->software_cursor_locks > 0)
            break;

        auto move_cursor = output()->impl->move_cursor;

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

                connect(m_cursorRenderer, &WBufferRenderer::sceneGraphChanged, this, [this] {
                    m_cursorDirty = true;
                });
            }
            m_cursorLayerProxy->setRenderer(layer->renderer);
            // Ensure render size same as source buffer size
            m_cursorLayerProxy->setWidth(buffer->width);
            m_cursorLayerProxy->setHeight(buffer->height);

            auto newBuffer = m_cursorRenderer->lastBuffer();

            // When the cursor moves to the edge of the screen, it will be truncated by default,
            // and the part beyond the screen will not be included in the pixelSize. In this case,
            // the pixelSize is inconsistent with the newBuffer size, and it needs to be redrawn.
            if (m_cursorDirty || !newBuffer ||
                (pixelSize.width() != newBuffer->width) ||
                (pixelSize.height() != newBuffer->height)) {
                // Collect the damage this renderer recorded (the proxy item's
                // texture change marks the image node) before drawing. Every
                // other renderer settles through settleDamage(); this one used
                // to render without it, so the tracker's damage never reached
                // viewport->damageRegion(). A recycled swapchain buffer keeps
                // its previous pixels and DontCare resolves to Preserve, so an
                // empty damage scissors the draw away entirely and the plane
                // kept the previous sprite: a shape change or an edge-clipped
                // frame stayed on screen.
                m_cursorRenderer->settleDamage();
                newBuffer = render(m_cursorRenderer, pixelSize, DRM_FORMAT_ARGB8888,
                                   WOutputBufferRenderer::UseCursorFormats,
                                   WGlobal::ColorLoadPolicy::DontCare,
                                   {}, {}, {}, 1.0);
                if (newBuffer)
                    m_cursorRenderer->endRender();

                m_cursorDirty = false;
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
        if (!set_cursor(output(), buffer, hotSpot.x(), hotSpot.y())) {
            break;
        } else {
            m_hardwareCursorRenderComplete = true;
            resetGlState();
        }

        const auto pos = layer->mapToOutput.topLeft() + hotSpot;
        wlr_box cleanTransform {.x = pos.x(), .y = pos.y(), .width = 0, .height = 0};
        const auto outputSize = outputViewport()->output()->size();
        // the layer->mapRect has been transform in renderLayer, but
        // wlroot's move_cursor also will transform the cursor's position.
        // so revert transform here.
        wlr_box_transform(&cleanTransform, &cleanTransform,
                          output()->transform,
                          outputSize.width(), outputSize.height());
        if (!move_cursor(output(), cleanTransform.x, cleanTransform.y)) {
            break;
        }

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
    QObject::connect(rc(), &QQuickRenderControl::renderRequested,
                     q, [this] {
        scheduleDoRender();
    });
    QObject::connect(rc(), &QQuickRenderControl::sceneChanged,
                     q, [this] {
        sceneGraphNeedsSync = true;
        requestSceneInspect();
    });

    // for WSeat::filterUnacceptedEvent
    auto eventJunkman = new WEventJunkman(contentItem);
    QQuickItemPrivate::get(eventJunkman)->anchors()->setFill(contentItem);
    eventJunkman->setZ(std::numeric_limits<qreal>::lowest());

    Q_EMIT q->initialized();
}

void WOutputRenderWindowPrivate::init(OutputHelper *helper)
{
    QMetaObject::invokeMethod(helper, &WOutputHelper::update, Qt::QueuedConnection);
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

// ###: QQuickAnimatorController::advance symbol not export
static void QQuickAnimatorController_advance(QQuickAnimatorController *ac)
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

    if (running)
        W_PRIVATE_MEMBER(*ac, QQuickAnimCtrl_m_window_tag{})->update();
}

void WOutputRenderWindowPrivate::requestSceneInspect()
{
    sceneInspectNeeded = true;
    if (inRendering || inInspect)
        return;
    if (inspectPosted)
        return;
    inspectPosted = true;
    QMetaObject::invokeMethod(q_func(), [this] {
        inspectPosted = false;
        if (sceneInspectNeeded)
            inspectSceneAndScheduleFrames();
    }, Qt::QueuedConnection);
}

void WOutputRenderWindowPrivate::inspectSceneAndScheduleFrames()
{
    if (!isInitialized())
        return;
    // A nested event loop can deliver this queued inspection during rendering.
    // Keep it pending; doRender() posts it again after the current frame.
    if (inRendering) {
        sceneInspectNeeded = true;
        qCWarning(lcWlRenderer) << "inspectSceneAndScheduleFrames re-entered during doRender; deferring";
        return;
    }

    sceneInspectNeeded = false;
    inInspect = true;

    W_Q(WOutputRenderWindow);
    for (OutputLayer *layer : std::as_const(layers))
        layer->beforeRender(q);

    const bool rhi = QSGRendererInterface::isApiRhiBased(WRenderHelper::getGraphicsApi());
    if (sceneGraphNeedsSync) {
        rc()->polishItems();
        if (rhi)
            rc()->beginFrame();
        rc()->sync();
        sceneGraphNeedsSync = false;
        if (rhi)
            rc()->endFrame();
        resetGlState();
        if (glContext)
            glContext->doneCurrent();
    }

    for (auto *helper : std::as_const(outputs)) {
        auto *outputPrivate = WOutputViewportPrivate::get(helper->outputViewport());
        if (!helper->extraState()) {
            if (Q_UNLIKELY(!outputPrivate->renderable()) || !helper->willBeEnabled())
                continue;
        }
        if (helper->inspectNeedsFrame())
            helper->update();
    }

    inInspect = false;
    if (sceneInspectNeeded)
        requestSceneInspect();
}

void WOutputRenderWindowPrivate::doRender(OutputHelper *helper, bool forceRender, bool doCommit)
{
    Q_ASSERT(helper);
    Q_ASSERT(rendererList.isEmpty());
    Q_ASSERT(!inRendering);
    if (!renderEnabled)
        return;

    auto *outputPrivate = WOutputViewportPrivate::get(helper->outputViewport());
    const bool captureLocked = helper->output()->attach_render_locks > 0;

    if (Q_LIKELY(!forceRender)) {
        if (helper->framePending())
            return;

        // Render if output will be enabled OR has extraState to commit
        // Note: Even when disabling, we need to render once to commit the disabled state
        // (extraState will contain the ENABLED=false change)
        const bool shouldRender = helper->willBeEnabled() || helper->extraState();
        if (Q_UNLIKELY(!outputPrivate->renderable()) || !shouldRender)
            return;

        // Capture sessions (ext-image-copy-capture etc.) lock the output
        // via wlr_output_lock_attach_render() and need a buffer commit to
        // complete, even if the content didn't change.
        if (!helper->needsFrame() && !helper->extraState() && !captureLocked)
            return;
    }

    inRendering = true;

    W_Q(WOutputRenderWindow);
    for (OutputLayer *layer : std::as_const(layers)) {
        layer->beforeRender(q);
    }

    // Drive plain QML animations from the frame itself, so their values for
    // this frame are taken before the scene is polished and synced. The
    // driver is thread-local, so rendering has to happen on the thread that
    // installed it.
    if (animationDriver->isRunning())
        animationDriver->advance();

    rc()->polishItems();

    if (QSGRendererInterface::isApiRhiBased(WRenderHelper::getGraphicsApi()))
        rc()->beginFrame();
    rc()->sync();

    sceneGraphNeedsSync = false;
    // Commit animator values after sync, before damage settle, so updatePaintNode
    // cannot clobber them and settleDamage still sees the matrix change.
    // Inspect does not need this: beforeNodeSync already update()s while jobs run.
    QQuickAnimatorController_advance(animationController.get());
    Q_EMIT q->beforeRendering();
    runAndClearJobs(&beforeRenderingJobs);

    Q_ASSERT(helper->outputViewport()->output()->scale() <= helper->outputViewport()->devicePixelRatio());
    const auto &format = helper->output()->render_format;
    // maybe using the other WOutputViewport's QSGTextureProvider
    if (!helper->outputViewport()->depends().isEmpty())
        updateDirtyNodes();

    auto *primary = helper->bufferRenderer();
    primary->setPixelSize(helper->outputViewport()->output()->size());
    primary->setDevicePixelRatio(helper->devicePixelRatio());
    if (auto viewport = primary->viewport().lock()) {
        viewport->setRenderParameters(helper->outputViewport()->renderMatrix(),
                                      helper->outputViewport()->effectiveSourceRect(),
                                      helper->outputViewport()->targetRect());
    }
    const bool primaryDirty = primary->settleDamage();
    const bool redrawPrimary = forceRender || captureLocked || primaryDirty;
    wlr_buffer *primaryBuffer = nullptr;
    if (redrawPrimary) {
        primaryBuffer = helper->render(primary, format, {},
                                       helper->outputViewport()->colorLoadPolicy());
        Q_ASSERT(primaryBuffer == primary->currentBuffer());
    }

    // Record this frame's repaint before afterRender()/sync() reads the
    // overlay: entries added post-commit would only show on the next frame.
    // ensureHighlight() runs here (instead of only inside afterRender()) so
    // the very first frame already has an item to record into.
    if (primaryBuffer
        && q->damageVisual() == WOutputRenderWindow::DamageVisual::Highlight) {
        helper->ensureHighlight();
        WSGDamageLog::debug() << "highlight: add frame"
                              << WSGDamageLog::describe(primary->lastFlushRegion().region,
                                                        primary->lastFlushRegion().isFull);
        helper->addHighlightFrame(primary);
    }

    WOutputBufferRenderer *bufferRenderer = helper->afterRender();
    rendererList.clear();

    Q_EMIT q->afterRendering();
    runAndClearJobs(&afterRenderingJobs);

    if (QSGRendererInterface::isApiRhiBased(WRenderHelper::getGraphicsApi()))
        rc()->endFrame();

    // prevent gles2-render exception in wlroots.
    // wlroots may have render operations after commit, so do
    // not move the location during the reset operation.
    // eg: screencopy ext-image-capture
    resetGlState();

    QList<QPointer<WOutput>> committedOutputs;
    // A forced render may not acquire a new buffer, while an external
    // output state transaction is still pending. WOutputHelper::commit()
    // handles a null renderer by committing that state-only update.
    if (bufferRenderer || helper->extraState()) {
        bool didCommit = false;
        if (doCommit) {
            // A layer set change is a state-only transaction, but finishing it
            // may need a buffer (the primary's last one, see commit()). Never
            // commit a buffer while a page flip is still pending: the DRM
            // backend tracks the pending state pointer and a second commit
            // here loses the flip completion, freezing the output. The change
            // is not lost: attach/detach schedules a frame, so the next flip
            // completion lands here with framePending() false.
            const bool presentationDirty = helper->layerPresentationDirty();
            const bool framePending = helper->framePending();
            if (forceRender || Q_UNLIKELY(!framePending)) {
                didCommit = helper->commit(bufferRenderer, presentationDirty);
                if (didCommit)
                    committedOutputs.append(helper->outputViewport()->output());
            }
            const bool didRender = bufferRenderer && bufferRenderer->currentBuffer() != nullptr;
            if (bufferRenderer)
                bufferRenderer->endRender(didRender && didCommit);
            // The layer compositor is an internal pass that is not damage
            // tracked, so its lastFlushRegion() is always full: feeding it to
            // the highlight overlay painted the whole output solid and kept
            // doing so on every frame. The primary pass already carries the
            // scene damage that drives the layers, and is recorded above.
            helper->resetState();
        } else {
            if (bufferRenderer)
                bufferRenderer->endRender(false);
            helper->resetState();
        }
    }

    resetGlState();

    // On Intel&Nvidia multi-GPU environment, wlroots using Intel card do render for all
    // outputs, and blit nvidia's output buffer in drm_connector_state_update_primary_fb,
    // the 'blit' behavior will make EGL context to Nvidia renderer. So must done current
    // OpenGL context here in order to ensure QtQuick always make EGL context to Intel
    // renderer before next frame.
    if (glContext)
        glContext->doneCurrent();

    inRendering = false;

    // Since the animation clock is advanced by the frame itself, the frame loop
    // has to be kept running for as long as animations are alive: an animation
    // that changes no rendered property would otherwise stop the repaint loop
    // and freeze itself. QUnifiedTimer stops the driver once the last
    // animation finishes, which ends the loop.
    if (animationDriver->isRunning())
        q->update();

    if (renderScheduleNeeded)
        scheduleDoRender();
    // sceneChanged during this draw only latched the flag. Queue inspect so
    // other outputs can schedule_frame. sceneGraphNeedsSync stays clear if
    // this draw already synced that change.
    if (sceneInspectNeeded)
        requestSceneInspect();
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
        // Only render the output whose frame event fired. detach() drops
        // this helper's listener, so the callback never runs on a helper
        // that is already scheduled for deletion.
        woutput->listeners(owner)->add(&wlrOut->events.frame, newOutput, [d, newOutput] {
            d->doRender(newOutput, false, true);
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
            outputHelper, &WOutputHelper::update);
    connect(layer, &WOutputLayer::colorLoadPolicyChanged,
            outputHelper, &WOutputHelper::update);
    connect(layer, &WOutputLayer::zChanged,
            outputHelper, &WOutputHelper::update);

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
    update();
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
    d->renderEnabled = enabled;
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
    d->scheduleDoRender();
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
    // WRegionHighlightItem::sync() reads this switch in doRender's
    // afterRender(), so the overlay only notices the change when this output
    // actually renders. update() alone does not request a frame from the
    // outputs: an idle screen would keep the overlay (and its layer) on
    // screen until something else repaints.
    for (auto *helper : std::as_const(d->outputs))
        helper->update();
    d->scheduleDoRender();
    Q_EMIT damageVisualChanged();
}

void WOutputRenderWindow::render()
{
    Q_D(WOutputRenderWindow);
    for (auto *helper : std::as_const(d->outputs))
        d->doRender(helper, false, true);
}

void WOutputRenderWindow::render(WOutputViewport *output, bool doCommit)
{
    Q_D(WOutputRenderWindow);
    int index = d->indexOfOutputHelper(output);
    Q_ASSERT(index >= 0);

    d->doRender(d->outputs.at(index), true, doCommit);
}

void WOutputRenderWindow::update()
{
    Q_D(WOutputRenderWindow);
    for (auto o : std::as_const(d->outputs))
        o->update();
}

void WOutputRenderWindow::update(WOutputViewport *output)
{
    Q_D(WOutputRenderWindow);
    int index = d->indexOfOutputHelper(output);
    Q_ASSERT(index >= 0);
    d->outputs.at(index)->update();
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
