// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "woutputrenderwindow.h"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include "woutput.h"
#include "woutputhelper.h"
#include "wrenderhelper.h"
#include "wbackend.h"
#include "woutputviewport.h"
#include "woutputviewport_p.h"
#include "wqmlhelper_p.h"
#include "woutputlayer.h"
#include "wpresentation.h"
#include "wbufferrenderer_p.h"
#include "wquickcursor.h"
#include "wquicktextureproxy.h"
#include "wsgtextureprovider.h"
#include "wsurface.h"
#include "wpointer.h"
#include "wscoplistener.h"
#include "weventjunkman.h"
#include "winputdevice.h"
#include "wseat.h"
#include "wayliblogging.h"
#include "wsgcontext_p.h"
#include "utils/private/wvulkantrace_p.h"

#include "platformplugin/qwlrootsintegration.h"
#include "platformplugin/qwlrootscreen.h"
#include "platformplugin/qwlrootswindow.h"
#include "platformplugin/types.h"

#include <wlr_all.h>

#include <QAnimationDriver>
#include <QOffscreenSurface>
#include <QElapsedTimer>
#include <QQuickGraphicsConfiguration>
#include <QQuickRenderControl>
#include <QOpenGLFunctions>
#include <QRunnable>
#include <QSet>
#include <QSharedPointer>
#include <algorithm>
#include <memory>
#include <vector>
#include <cstring>

#include <private/qsgrenderer_p.h>
#include <private/qsgsoftwarerenderer_p.h>
#include <private/qquickanimatorcontroller_p.h>
#include "private/wprivateaccessor_p.h"
#include <private/qquickwindow_p.h>
#include <private/qquickrendercontrol_p.h>
#include <private/qquickwindow_p.h>
#include <private/qrhi_p.h>
#include <private/qsgrhisupport_p.h>
#include <private/qquicktranslate_p.h>
#include <private/qquickitem_p.h>
#include <private/qsgabstractrenderer_p.h>
#include <private/qsgrenderer_p.h>
#include <private/qpainter_p.h>
#include <private/qquickitem_p.h>
#include <private/qquickrectangle_p.h>

extern "C" {
#include <wlr/render/gles2.h>
}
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
            , contentsIsDirty(true)
            , invalidGeometryLogged(false)
        {

        }
        ~LayerData() {
            if (renderer) {
                QObject::disconnect(rendererConnection);
                renderer->deleteLater();
            }

            if (wlrLayer) {
                wlr_output_layer_destroy(wlrLayer);
                wlrLayer = nullptr;
            }
        }

        OutputLayer *layer;
        wlr_output_layer * wlrLayer;
        QPointer<WBufferRenderer> renderer;
        QMetaObject::Connection rendererConnection;

        // dirty state
        uint contentsIsDirty:1;
        // Set once a skipped frame reports its invalid geometry, so a client
        // that keeps an empty cursor surface cannot flood the log at frame rate.
        uint invalidGeometryLogged:1;
        // end

        QRectF mapRect;
        QRectF noClipMapRect;
        QRect mapToOutput;
        QSize pixelSize;
        QMatrix4x4 renderMatrix;

        // for proxy
        LayerData *mapFromLayer = nullptr; // check mapFrom before use
        QPointer<OutputHelper> mapFrom;
        QPointer<QQuickItem> mapTo;
    };

    OutputHelper(WOutputViewport *output, WOutputRenderWindow *parent, bool contentIsDirty)
        : WOutputHelper(output->output(), contentIsDirty, parent)
        , m_output(output)
    {

    }

    ~OutputHelper()
    {
        if (!m_layerProxys.isEmpty() || m_output || m_output2 || m_layerPorxyContainer
                || m_cursorRenderer || m_cursorLayerProxy)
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

    inline WBufferRenderer *bufferRenderer() const {
        return WOutputViewportPrivate::get(m_output)->bufferRenderer;
    }

    inline WBufferRenderer *bufferRenderer2() const {
        Q_ASSERT(m_output2);
        return WOutputViewportPrivate::get(m_output2)->bufferRenderer;
    }

    inline const QList<LayerData*> &layers() const {
        return m_layers;
    }

    inline void invalidate() {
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

    inline wlr_buffer *beginRender(WBufferRenderer *renderer,
                                 const QSize &pixelSize, uint32_t format,
                                 WBufferRenderer::RenderFlags flags,
                                 WGlobal::ColorLoadPolicy mode = WGlobal::ColorLoadPolicy::DontCare);
    inline bool render(WBufferRenderer *renderer, int sourceIndex, const QMatrix4x4 &renderMatrix,
                       const QRectF &sourceRect, const QRectF &viewportRect,
                       std::optional<bool> preserveColorContents = std::nullopt);

    static bool visualizeLayers() {
        static bool on = qEnvironmentVariableIsSet("WAYLIB_VISUALIZE_LAYERS");
        return on;
    }

    wlr_buffer *renderLayer(LayerData *layer, bool *dontEndRenderAndReturnNeedsEndRender);
    WBufferRenderer *afterRender();
    WBufferRenderer *compositeLayers(const QList<LayerData*> layers, bool forceShadowRenderer);
    bool commit(WBufferRenderer *buffer);
    bool tryToHardwareCursor(const LayerData *layer);
    bool moveHardwareCursorForPosition(WQuickCursor *cursorItem);
    void deferHardwareCursorCommit(wlr_buffer *buffer, const QPoint &hotSpot);
    wlr_buffer *pendingHardwareCursorBuffer() const {
        return m_pendingCursorBuffer;
    }
    void flushPendingHardwareCursor();
    void flushPendingHardwareCursor(wlr_buffer *expectedBuffer) {
        if (m_pendingCursorBuffer != expectedBuffer)
            return;
        flushPendingHardwareCursor();
    }
    void cancelPendingHardwareCursor();

private:
    WOutputViewport *m_output = nullptr;
    QList<LayerData*> m_layers;
    WBufferRenderer *m_lastCommitBuffer = nullptr;
    // only for render cursor
    QPointer<WBufferRenderer> m_cursorRenderer;
    BufferRendererProxy *m_cursorLayerProxy = nullptr;
    // Vulkan only: the cursor QML item rendered directly into the scanout
    // buffer (instead of sampling the layer buffer released to FOREIGN).
    QPointer<QQuickItem> m_cursorSourceItem;
    bool m_cursorDirty = false;
    bool m_hardwareCursorRenderComplete = false;
    // Vulkan only: the cursor buffer rendered into the current frame's command
    // buffer. set_cursor() must wait until that command buffer has been
    // submitted and completed, or the cursor plane can scan out content that
    // the GPU has not rendered yet.
    wlr_buffer *m_pendingCursorBuffer = nullptr;
    QPoint m_pendingCursorHotSpot;
    // Set when a deferred set_cursor() failed, so later frames keep the cursor
    // on the software canvas path until the cursor content is re-rendered.
    // Retrying the same buffer every frame would otherwise busy-loop the
    // compositor's render loop.
    bool m_hardwareCursorCommitBroken = false;

    // for compositeLayers
    QPointer<WOutputViewport> m_output2;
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

    State state;

    QList<WOutputViewport*> m_outputs;
};

class Q_DECL_HIDDEN RenderControl : public QQuickRenderControl
{
public:
    RenderControl() = default;

    QRhi::FrameOpResult beginFrameChecked()
    {
        QQuickRenderControl::beginFrame();

        auto *d = QQuickRenderControlPrivate::get(this);
        switch (d->frameStatus) {
        case QQuickRenderControlPrivate::RecordingFrame:
#if defined(ENABLE_VULKAN_RENDER) && QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
            WRenderHelper::beginVulkanFrame(d->rhi);
#endif
            return QRhi::FrameOpSuccess;
        case QQuickRenderControlPrivate::DeviceLostInBeginFrame:
            return QRhi::FrameOpDeviceLost;
        case QQuickRenderControlPrivate::ErrorInBeginFrame:
            return d->rhi && d->rhi->isDeviceLost()
                ? QRhi::FrameOpDeviceLost
                : QRhi::FrameOpError;
        case QQuickRenderControlPrivate::NotRecordingFrame:
            break;
        }
        return QRhi::FrameOpError;
    }

    QRhi::FrameOpResult endFrameChecked()
    {
        auto *d = QQuickRenderControlPrivate::get(this);
        if (!d->rhi
            || !d->window
            || d->frameStatus != QQuickRenderControlPrivate::RecordingFrame
            || !d->rhi->isRecordingFrame()) {
            return d->rhi && d->rhi->isDeviceLost()
                ? QRhi::FrameOpDeviceLost
                : QRhi::FrameOpError;
        }

        const auto result = d->rhi->endOffscreenFrame();
#if defined(ENABLE_VULKAN_RENDER) && QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        // Record the slot that was submitted. On 6.12 endOffscreenFrame()
        // already advanced currentFrameSlot, so this must be captured from the
        // queue's current slot, not read back from QRhi.
        WRenderHelper::endVulkanFrame(d->rhi);
#endif
        // Match QQuickRenderControl::endFrame(), while retaining the QRhi
        // submission result which the public void API discards.
        d->frameStatus = QQuickRenderControlPrivate::NotRecordingFrame;
        Q_EMIT d->window->afterFrameEnd();
        return result;
    }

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

    QVector<std::pair<OutputHelper *, WBufferRenderer *>>
    doRenderOutputs(wlr_output *needsFrameOutput, const QList<OutputHelper *> &outputs,
                    bool forceRender);
    bool releaseRenderBuffer(WBufferRenderer *renderer, const char *purpose);
    bool releaseRenderBuffers(QVector<std::pair<OutputHelper *, WBufferRenderer *>> &needsCommit);
    void cleanupRetiredRenderResources(bool force);
    bool prepareTextureSamplingForRenderPass(wlr_buffer *currentBuffer,
                                             const QVector<WSGTextureProvider *> &activeProviders,
                                             const char *purpose,
                                             int sourceIndex,
                                             QVector<wlr_texture *> *preparedTextures);
    bool prepareTextureForCurrentRenderPass(wlr_texture *texture,
                                            wlr_buffer *sampledBuffer,
                                            const char *purpose);
    bool finishTextureSamplingForRenderPass(const QVector<wlr_texture *> &preparedTextures,
                                            const char *purpose,
                                            int sourceIndex);
    void setCurrentPresentationOutput(WOutput *output);
    void markSurfaceTexturedForPresentation(WSurface *surface);
    void submitPresentationFeedbackForOutput(WOutput *output);
    void clearPresentationFeedbackForOutput(WOutput *output);
    void clearPresentationFeedback();
    inline void failCurrentFrame()
    {
        frameFailed = true;
    }
    inline void failCurrentFrameFatally(const QString &message)
    {
        frameFailed = true;
        if (fatalRenderError.isEmpty())
            fatalRenderError = message;
    }
    void doRender(wlr_output *needsFrameOutput, const QList<OutputHelper*> &outputs,
                  bool forceRender, bool doCommit);

    inline void pushRenderer(WBufferRenderer *renderer) {
        rendererList.push(renderer);
    }

    inline void scheduleDoRender() {
        if (!isInitialized())
            return; // Not initialized

        if (inRendering)
            return;

        for (auto o : std::as_const(outputs)) {
            wlr_output_schedule_frame(o->output());
        }
    }

    Q_DECLARE_PUBLIC(WOutputRenderWindow)

    bool componentCompleted = true;
    bool inRendering = false;
    bool renderEnabled = true;
    bool frameFailed = false;
    QString fatalRenderError;
    // Consecutive QRhi beginOffscreenFrame failures without a completed frame.
    // A single Error (not device-lost) failure only skips the frame; repeated
    // failures freeze resource retirement forever, so escalate to fatal.
    int consecutiveBeginFrameFailures = 0;
    static constexpr int FatalBeginFrameFailureThreshold = 3;
    bool textureSyncQueueValidated = false;
    bool textureSyncBatchDisabled = false;

    WPointer<wlr_renderer> m_renderer;
    WPointer<wlr_allocator> m_allocator;
    QPointer<WPresentation> m_presentation;
    QPointer<WOutput> m_currentPresentationOutput;
    QHash<WOutput *, QVector<QPointer<WSurface>>> m_pendingPresentationSurfaces;

    QList<OutputHelper*> outputs;
    QList<OutputLayer*> layers;
    bool disableLayers = false;

    QOpenGLContext *glContext = nullptr;
#ifdef ENABLE_VULKAN_RENDER
    QScopedPointer<QVulkanInstance> vkInstance;
#endif

    QStack<WBufferRenderer*> rendererList;
    QVector<wlr_texture *> *m_currentPreparedTextures = nullptr;
    QSet<wlr_texture *> m_currentPreparedTextureSet;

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
    connect(layer->layer, &WOutputLayer::zChanged, this, &OutputHelper::sortLayers);
    sortLayers();

    return true;
}

void OutputHelper::detachLayer(OutputLayer *layer)
{
    int index = indexOfLayer(layer);
    Q_ASSERT(index >= 0);
    auto l = m_layers.takeAt(index);

    // The cursor render resources reference either the layer's rendered buffer
    // (GLES2 proxy path) or the cursor QML item directly (Vulkan path). Clear
    // the hardware cursor and drop them when that source layer goes away so we
    // never keep a dangling source.
    const bool isCursorSource =
        (m_cursorLayerProxy && m_cursorLayerProxy->sourceItem() == l->renderer)
        || (m_cursorRenderer && m_cursorSourceItem
            && m_cursorSourceItem == l->layer->layer->parent());
    if (isCursorSource) {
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

    if (m_output2) {
        m_output2->deleteLater();
        m_output2 = nullptr;
    }

    if (m_output) {
        auto d = WOutputViewportPrivate::get(m_output);
        if (!d->inDestructor)
            d->setExtraRenderSource(nullptr);
    }

    if (m_layerPorxyContainer) {
        m_layerPorxyContainer->deleteLater();
        m_layerPorxyContainer = nullptr;
    }
}

void OutputHelper::cleanCursorRender()
{
    // A pending commit holds a buffer lock and belongs to the cursor content
    // being torn down here; never leave it for a frame that will not happen.
    cancelPendingHardwareCursor();
    if (m_cursorRenderer) {
        m_cursorRenderer->deleteLater();
        m_cursorRenderer = nullptr;
        m_cursorLayerProxy = nullptr;
        m_cursorSourceItem = nullptr;
    }
}

wlr_buffer *OutputHelper::beginRender(WBufferRenderer *renderer,
                                    const QSize &pixelSize, uint32_t format,
                                    WBufferRenderer::RenderFlags flags,
                                    WGlobal::ColorLoadPolicy mode)
{
    return renderer->beginRender(pixelSize, devicePixelRatio(), format, flags, mode);
}

bool OutputHelper::render(WBufferRenderer *renderer, int sourceIndex, const QMatrix4x4 &renderMatrix,
                          const QRectF &sourceRect, const QRectF &targetRect,
                          std::optional<bool> preserveColorContents)
{
    auto *windowPrivate = renderWindowD();
    if (WRenderHelper::getGraphicsApi(windowPrivate->rc())
        != QSGRendererInterface::Vulkan) {
        windowPrivate->pushRenderer(renderer);
        return renderer->render(sourceIndex, renderMatrix, sourceRect, targetRect,
                                preserveColorContents);
    }

    auto *presentationOutput = m_output ? m_output->output() : nullptr;
    windowPrivate->setCurrentPresentationOutput(presentationOutput);
    windowPrivate->pushRenderer(renderer);
    const bool ok = renderer->render(sourceIndex, renderMatrix, sourceRect, targetRect,
                                     preserveColorContents);
    windowPrivate->setCurrentPresentationOutput(nullptr);
    if (!ok) {
        qCWarning(lcWlBufferRenderer) << "WBufferRenderer render pass failed"
                                      << "renderer" << renderer
                                      << "sourceIndex" << sourceIndex
                                      << "currentBuffer" << renderer->currentBuffer()
                                      << "lastBuffer" << renderer->lastBuffer();
        windowPrivate->clearPresentationFeedbackForOutput(presentationOutput);
    }
    return ok;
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

wlr_buffer *OutputHelper::renderLayer(LayerData *layer, bool *dontEndRenderAndReturnNeedsEndRender)
{
    auto source = layer->layer->layer->parent();
    if (!source->parentItem() || source->window() != renderWindow())
        return nullptr;

    if (!layer->renderer) {
        layer->renderer = new WBufferRenderer(source);
        if (visualizeLayers())
            layer->renderer->setClearColor(Qt::yellow);

        QList<QQuickItem*> sourceList {source};
        if (visualizeLayers()) {
            auto rectangle = createVisualRectangle(source, Qt::green);
            QQuickItemPrivate::get(rectangle)->refFromEffectItem(true);
            sourceList << rectangle;
        }

        layer->renderer->setSourceList(sourceList, false);
        layer->renderer->setOutput(outputViewport()->output());

        // for the new WBufferRenderer and createVisualRectangle
        renderWindowD()->updateDirtyNodes();

        layer->rendererConnection = connect(layer->renderer, &WBufferRenderer::sceneGraphChanged, this, [layer] {
            layer->contentsIsDirty = true;
        });
    }

    qreal dpr = devicePixelRatio();

    {
        QRectF mapRect, noClipMapRect;
        // matrix function: map source to WOutputViewport
        QMatrix4x4 viewportMatrix;

        const auto layerFlags = layer->layer->layer->flags();
        const bool sizeSensitive = layerFlags & WOutputLayer::SizeSensitive;
        const bool isVulkanLayer = WRenderHelper::getGraphicsApi(renderWindowD()->rc())
                                   == QSGRendererInterface::Vulkan;
        // On Vulkan the cursor item is detached from the live pointer position
        // (fixed at (0,0) in PrimaryOutput.qml), so its output placement must be
        // derived from the wlroots cursor/output coordinates rather than the item
        // geometry. GLES2 keeps the geometry-driven path unchanged.
        const bool cursorLayer = (layerFlags & WOutputLayer::Cursor) && isVulkanLayer;
        const bool isRef = layer->mapFrom && layer->mapTo;
        if (cursorLayer) {
            viewportMatrix = outputViewport()->mapToViewport(source->parentItem());
        } else if (isRef) {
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
        if (cursorLayer) {
            auto cursorItem = qobject_cast<WQuickCursor *>(source);
            if (!cursorItem) {
                qCWarning(lcWlCursor)
                    << "Vulkan cursor layer source is not a WQuickCursor; skipping cursor layer"
                    << "output" << outputViewport()
                    << "source" << source;
                return nullptr;
            }
            if (!cursorItem->cursor())
                return nullptr;

            const QPointF outputLocalPosition = cursorItem->cursor()->position()
                                                - QPointF(outputViewport()->output()->position());
            noClipMapRect = QRectF(outputLocalPosition - cursorItem->hotSpot(), source->size());
            mapRect = noClipMapRect;
        } else {
            noClipMapRect = outputMatrix.mapRect(noClipMapRect);
            mapRect = outputMatrix.mapRect(mapRect);
        }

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

        if (mapRect.isEmpty()) {
            return nullptr;
        }

        // Never let a degenerate layer geometry abort the compositor. NaN can
        // reach this point through a zero-size hot spot (an empty client cursor
        // surface) or a collapsed transform; the layer then simply has nothing
        // renderable this frame and is retried by the next one.
        if (Q_UNLIKELY(!std::isfinite(mapRect.x()) || !std::isfinite(mapRect.y())
                       || !std::isfinite(mapRect.width())
                       || !std::isfinite(mapRect.height()))) {
            if (!layer->invalidGeometryLogged) {
                layer->invalidGeometryLogged = true;
                qCDebug(lcWlRenderer) << "Skipping layer with a non-finite geometry"
                                     << "layer" << layer->layer
                                     << "source" << source
                                     << "mapRect" << mapRect
                                     << "sourceSize" << source->size();
            }
            return nullptr;
        }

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

        // Nothing to put in a render buffer: for example a client cursor
        // surface without a committed buffer (zero size), or a layer smaller
        // than one device pixel. WBufferRenderer::beginRender() rejects an
        // empty size as well, so the layer is skipped instead of asserting.
        if (Q_UNLIKELY(pixelSize.isEmpty())) {
            if (!layer->invalidGeometryLogged) {
                layer->invalidGeometryLogged = true;
                qCDebug(lcWlRenderer) << "Skipping layer with an empty pixel size"
                                     << "layer" << layer->layer
                                     << "source" << source
                                     << "mapRect" << mapRect
                                     << "sourceSize" << source->size();
            }
            return nullptr;
        }
        layer->invalidGeometryLogged = false;

        QMatrix4x4 renderMatrix = cursorLayer ? QMatrix4x4() : revertScaleTransform * viewportMatrix;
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
            layer->contentsIsDirty = true;
        }
    }

    layer->mapToOutput = QRect((layer->mapRect.topLeft() * dpr).toPoint(), layer->pixelSize);
    auto buffer = layer->renderer->lastBuffer();

    if (!buffer || layer->contentsIsDirty) {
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
        // Don't use OutputHelper::beginRender, because the dpr maybe is from LayerData::mapFrom
        buffer = layer->renderer->beginRender(layer->pixelSize, dpr,
                                              // TODO: Allows control format by WOutputLayer
                                              alpha ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888,
                                              WBufferRenderer::DontConfigureSwapchain,
                                              mode);
        if (buffer) {
            const QRectF sr = QRectF(layer->mapRect.topLeft() - layer->noClipMapRect.topLeft(), layer->mapRect.size());
            const QRectF tr(QPointF(0, 0), layer->mapRect.size());
            const bool vulkanRenderer =
                WRenderHelper::getGraphicsApi(renderWindowD()->rc())
                == QSGRendererInterface::Vulkan;

            bool renderOk = render(layer->renderer, 0, layer->renderMatrix, sr, tr);
            if (visualizeLayers())
                renderOk = renderOk
                    && render(layer->renderer, 1, layer->renderMatrix, sr, tr);

            if (!renderOk) {
                qCWarning(lcWlBufferRenderer)
                    << "Skipping layer buffer because render pass failed"
                    << "renderer" << layer->renderer
                    << "currentBuffer" << layer->renderer->currentBuffer()
                    << "layer" << layer->layer;
                if (vulkanRenderer) {
                    (void)renderWindowD()->releaseRenderBuffer(
                        layer->renderer, "layer-render-buffer-abort");
                }
                layer->renderer->endRender();
                if (dontEndRenderAndReturnNeedsEndRender)
                    *dontEndRenderAndReturnNeedsEndRender = false;
                return nullptr;
            }

            if (dontEndRenderAndReturnNeedsEndRender) {
                *dontEndRenderAndReturnNeedsEndRender = true;
            } else {
                if (vulkanRenderer
                    && !renderWindowD()->releaseRenderBuffer(
                        layer->renderer, "layer-render-buffer")) {
                        layer->renderer->endRender();
                        return nullptr;
                }
                layer->renderer->endRender();
            }
        } else if (dontEndRenderAndReturnNeedsEndRender) {
            *dontEndRenderAndReturnNeedsEndRender = false;
        }
    }

    layer->contentsIsDirty = false;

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

WBufferRenderer *OutputHelper::afterRender()
{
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
        wlr_buffer *buffer;
        {
            // Instrumentation only: no-op unless VKTRACE is active, and never
            // entered for non-Vulkan renderers.
            WVulkanTrace::ScopedWork layerWork(
                WVulkanTrace::enabled()
                    && WRenderHelper::getGraphicsApi(renderWindowD()->rc())
                        == QSGRendererInterface::Vulkan
                    ? renderWindow()
                    : nullptr,
                WVulkanTrace::Work::Layer);
            buffer = renderLayer(i, &needsEndBuffer);
        }
        if (!buffer)
            continue;

        if (needsEndBuffer
            && WRenderHelper::getGraphicsApi(renderWindowD()->rc())
                == QSGRendererInterface::Vulkan
            && !renderWindowD()->releaseRenderBuffer(i->renderer, "layer-render-buffer")) {
            i->renderer->endRender();
            continue;
        }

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

    return compositeLayers(needsCompositeLayers, forceShadowRender);
}

#define PRIVATE_WOutputViewport "__private_WOutputViewport"
WBufferRenderer *OutputHelper::compositeLayers(const QList<LayerData*> layers, bool forceShadowRenderer)
{
    Q_ASSERT(!layers.isEmpty());

    const bool isVulkan = WRenderHelper::getGraphicsApi(renderWindowD()->rc())
                          == QSGRendererInterface::Vulkan;
    const bool needsShadowRenderer = forceShadowRenderer
                                     || !bufferRenderer()->isColorPreserved();
    const bool usingShadowRenderer = needsShadowRenderer && !isVulkan;
    if (needsShadowRenderer && !usingShadowRenderer) {
        qCDebug(lcWlBufferRenderer) << "Disabled shadow layer compositor on Vulkan; compositing layers into current output buffer"
                                    << "output" << m_output
                                    << "layerCount" << layers.size();
    }

    if (!m_layerPorxyContainer) {
        m_layerPorxyContainer = new QQuickItem(renderWindow()->contentItem());
    }

    WOutputViewport *output;

    if (usingShadowRenderer) {
        if (!m_output2) {
            m_output2 = new WOutputViewport(m_output);
            m_output2->setObjectName(PRIVATE_WOutputViewport);
            m_output2->setOutput(m_output->output());
            bufferRenderer2()->setSourceList({m_layerPorxyContainer.get()}, true);
        }

        m_output2->setSize(m_output->size());
        m_output2->setDevicePixelRatio(m_output->devicePixelRatio());
        output = m_output2;

        if (m_layerProxys.size() <= layers.size())
            m_layerProxys.reserve(layers.size() + 1);

        if (m_layerProxys.isEmpty())
            m_layerProxys.append(new BufferRendererProxy(m_layerPorxyContainer));

        auto outputProxy = m_layerProxys.first();
        outputProxy->setRenderer(bufferRenderer());
        outputProxy->setSize(output->size());
        outputProxy->setPosition({0, 0});
        outputProxy->setZ(0);
    } else {
        output = m_output;

        if (m_layerProxys.size() < layers.size())
            m_layerProxys.reserve(layers.size());

        WOutputViewportPrivate::get(output)->setExtraRenderSource(m_layerPorxyContainer);
    }

    m_layerPorxyContainer->setSize(output->size());

    for (int i = 0; i < layers.count(); ++i) {
        const int j = i + (usingShadowRenderer ? 1 : 0);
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
    for (int i = layers.count() + (usingShadowRenderer ? 1 : 0); i < m_layerProxys.count(); ++i) {
        auto proxy = m_layerProxys.takeAt(i);
        proxy->setVisible(false);
        proxy->deleteLater();
    }

    // for the new QQuickItem
    renderWindowD()->updateDirtyNodes();

    if (usingShadowRenderer) {
        const bool ok = beginRender(bufferRenderer2(), m_output->output()->size(),
                                    this->output()->render_format,
                                    WBufferRenderer::RedirectOpenGLContextDefaultFrameBufferObject,
                                    WGlobal::ColorLoadPolicy::Preserve);

        if (ok) {
            if (WRenderHelper::getGraphicsApi(renderWindowD()->rc())
                != QSGRendererInterface::Vulkan) {
                // stop primary render
                if (bufferRenderer()->currentBuffer())
                    bufferRenderer()->endRender();
                render(bufferRenderer2(), 0, {}, m_output->effectiveSourceRect(),
                       m_output->targetRect(), true);
                return bufferRenderer2();
            }

            // stop primary render
            if (bufferRenderer()->currentBuffer()) {
                if (!renderWindowD()->releaseRenderBuffer(bufferRenderer(), "shadow-source-render-buffer")) {
                    bufferRenderer()->endRender();
                    return nullptr;
                }
                bufferRenderer()->endRender();
            }
            if (!render(bufferRenderer2(), 0, {}, m_output->effectiveSourceRect(), m_output->targetRect(), true)) {
                qCWarning(lcWlBufferRenderer) << "Skipping shadow composite buffer because render pass failed"
                                              << "renderer" << bufferRenderer2()
                                              << "currentBuffer" << bufferRenderer2()->currentBuffer()
                                              << "output" << m_output;
                (void)renderWindowD()->releaseRenderBuffer(bufferRenderer2(), "shadow-composite-render-buffer-abort");
                bufferRenderer2()->endRender();
                return nullptr;
            }

            return bufferRenderer2();
        }
    } else {
        if (bufferRenderer()->currentBuffer()) {
            if (WRenderHelper::getGraphicsApi(renderWindowD()->rc())
                != QSGRendererInterface::Vulkan) {
                render(bufferRenderer(), 1, {}, m_output->effectiveSourceRect(),
                       m_output->targetRect(), true);
                return bufferRenderer();
            }

            if (!render(bufferRenderer(), 1, {}, m_output->effectiveSourceRect(), m_output->targetRect(), true)) {
                qCWarning(lcWlBufferRenderer) << "Skipping layer composite into output because render pass failed"
                                              << "renderer" << bufferRenderer()
                                              << "currentBuffer" << bufferRenderer()->currentBuffer()
                                              << "output" << m_output;
                (void)renderWindowD()->releaseRenderBuffer(bufferRenderer(), "layer-composite-render-buffer-abort");
                bufferRenderer()->endRender();
                return nullptr;
            }
        } else {
            // ###(zccrs): Maybe because contents is not dirty, so not do render
            // in WOutputRenderWindowPrivate::doRenderOutputs, force mark the
            // contents to dirty here to ensure can render layers in the next frame.
            update();
        }
    }

    return bufferRenderer();
}

bool OutputHelper::commit(WBufferRenderer *buffer)
{
    if (outputViewport()->offscreen())
        return true;

    if (!buffer || !buffer->currentBuffer()) {
        Q_ASSERT(!this->buffer());
        return WOutputHelper::commit();
    }

    setBuffer(buffer->currentBuffer());

    if (m_lastCommitBuffer == buffer) {
        if (pixman_region32_not_empty(&buffer->damageRing()->current))
            setDamage(&buffer->damageRing()->current);
    }

    m_lastCommitBuffer = buffer;

    return WOutputHelper::commit();
}

bool OutputHelper::tryToHardwareCursor(const LayerData *layer)
{
    const bool isVulkan = WRenderHelper::getGraphicsApi(renderWindowD()->rc())
                          == QSGRendererInterface::Vulkan;
    do {
        auto set_cursor = output()->impl->set_cursor;
        auto buffer = layer && layer->renderer->lastBuffer()
                          ? layer->renderer->lastBuffer()
                          : nullptr;
        if (!buffer) {
            cancelPendingHardwareCursor();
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

        // On Vulkan the cursor layer buffer uses the renderer's render
        // format/modifier, which is not guaranteed to be scanout-capable for the
        // cursor plane (typically LINEAR only). The cursor must therefore be
        // rendered into a buffer whose format comes from get_cursor_formats()
        // so set_cursor() can import it. m_cursorRenderer is configured with
        // UseCursorFormats, so once it has produced a buffer of the right size
        // that very buffer can be handed to set_cursor() again while the cursor
        // content is unchanged, instead of re-rendering an identical image
        // (a full extra pass every frame).
        if (isVulkan && get_cursor_sizes && get_cursor_formsts) {
            // m_cursorRenderer may not exist yet (first frame for this output).
            const auto cursorBuffer = m_cursorRenderer
                ? m_cursorRenderer->lastBuffer()
                : nullptr;
            const bool reusable = !m_cursorDirty
                && !m_hardwareCursorCommitBroken
                && cursorBuffer
                && QSize(cursorBuffer->width, cursorBuffer->height) == pixelSize;
            needsRepaintCursor = !reusable;
        }

        if (Q_UNLIKELY(lcWlCursor().isDebugEnabled()))
            qCDebug(lcWlCursor)
                << "Attempting hardware cursor"
                << "output" << output()
                << "layerBufferSize" << QSize(buffer->width, buffer->height)
                << "scanoutSize" << pixelSize
                << "devicePixelRatio" << devicePixelRatio()
                << "needsRepaintCursor" << needsRepaintCursor
                << "directQmlRender" << isVulkan;

        if (needsRepaintCursor) {
            // needs render cursor again
            auto *cursorSourceItem = layer->layer->layer->parent();
            if (!m_cursorRenderer) {
                m_cursorRenderer = new WBufferRenderer(renderWindow()->contentItem());
                if (visualizeLayers())
                    m_cursorRenderer->setClearColor(Qt::cyan);
                if (isVulkan) {
                    // Render the cursor QML item directly into the scanout buffer.
                    // Sampling the layer buffer is unsafe on Vulkan: it has already
                    // been released to VK_QUEUE_FAMILY_FOREIGN_EXT, so re-sampling it
                    // without a queue-family re-acquire yields undefined contents
                    // (typically a fully transparent, i.e. invisible, cursor).
                    m_cursorRenderer->setSourceList({cursorSourceItem}, false);
                    m_cursorSourceItem = cursorSourceItem;
                } else {
                    m_cursorLayerProxy = new BufferRendererProxy(m_cursorRenderer);
                    m_cursorRenderer->setSourceList({m_cursorLayerProxy}, false);
                }
                m_cursorRenderer->setOutput(m_output->output());
                m_cursorRenderer->setVisible(false);
                // for the new WBufferRenderer and WQuickTextureProxy
                renderWindowD()->updateDirtyNodes();

                connect(m_cursorRenderer, &WBufferRenderer::sceneGraphChanged, this, [this] {
                    m_cursorDirty = true;
                });
            }

            if (isVulkan) {
                // The cursor item can be recreated; keep the source list current so
                // we never render a stale/dangling item.
                if (m_cursorSourceItem != cursorSourceItem) {
                    m_cursorRenderer->setSourceList({cursorSourceItem}, false);
                    m_cursorSourceItem = cursorSourceItem;
                    renderWindowD()->updateDirtyNodes();
                    m_cursorDirty = true;
                }
            } else {
                m_cursorLayerProxy->setRenderer(layer->renderer);
                // Ensure render size same as source buffer size
                m_cursorLayerProxy->setWidth(buffer->width);
                m_cursorLayerProxy->setHeight(buffer->height);
            }

            auto newBuffer = m_cursorRenderer->lastBuffer();

            // When the cursor moves to the edge of the screen, it will be truncated by default,
            // and the part beyond the screen will not be included in the pixelSize. In this case,
            // the pixelSize is inconsistent with the newBuffer size, and it needs to be redrawn.
            if (m_cursorDirty || !newBuffer ||
                (pixelSize.width() != newBuffer->width) ||
                (pixelSize.height() != newBuffer->height)) {
                newBuffer = m_cursorRenderer->beginRender(pixelSize, 1.0, DRM_FORMAT_ARGB8888,
                                                          WBufferRenderer::UseCursorFormats);
                if (newBuffer) {
                    if (!isVulkan) {
                        m_cursorRenderer->render(0, {});
                    } else {
                        // The cursor QML item is laid out in logical (item)
                        // coordinates, but the hardware cursor plane scans the buffer
                        // out 1:1 in device pixels. Scale the item by the output device
                        // pixel ratio so the cursor is rasterized at its device pixel
                        // size and therefore follows fractional scaling. This matches
                        // the GLES2 proxy path, which renders the already device-sized
                        // layer buffer 1:1. The hotspot (cursorHotSpot * dpr) uses the
                        // same scale, so it stays consistent with the rendered image.
                        QMatrix4x4 cursorScale;
                        cursorScale.scale(devicePixelRatio(), devicePixelRatio());
                        if (!m_cursorRenderer->render(0, cursorScale)) {
                            qCWarning(lcWlBufferRenderer)
                                << "Skipping cursor buffer because render pass failed"
                                << "output" << output()
                                << "renderer" << m_cursorRenderer
                                << "cursorSourceItem" << m_cursorSourceItem.data()
                                << "targetSize" << pixelSize
                                << "currentBuffer" << m_cursorRenderer->currentBuffer();
                            (void)renderWindowD()->releaseRenderBuffer(
                                m_cursorRenderer, "cursor-render-buffer-abort");
                            newBuffer = nullptr;
                        } else if (!renderWindowD()->releaseRenderBuffer(
                                       m_cursorRenderer, "cursor-render-buffer")) {
                            qCWarning(lcWlBufferRenderer)
                                << "Skipping cursor buffer because Vulkan release failed"
                                << "output" << output()
                                << "renderer" << m_cursorRenderer
                                << "targetSize" << pixelSize
                                << "currentBuffer" << m_cursorRenderer->currentBuffer();
                            newBuffer = nullptr;
                        }
                    }
                    m_cursorRenderer->endRender();
                } else {
                    qCWarning(lcWlBufferRenderer)
                        << "Failed to begin cursor buffer render"
                        << "output" << output()
                        << "targetSize" << pixelSize
                        << "directQmlRender" << isVulkan;
                }

                m_cursorDirty = isVulkan ? !newBuffer : false;
                // The cursor content was re-rendered into a fresh buffer, so
                // a previously failed deferred set_cursor() is worth one
                // retry with the new buffer.
                if (newBuffer && isVulkan)
                    m_hardwareCursorCommitBroken = false;
            }

            if (newBuffer) {
                Q_ASSERT(pixelSize.width() == newBuffer->width);
                Q_ASSERT(pixelSize.height() == newBuffer->height);
                buffer = newBuffer;
            } else if (isVulkan) {
                // Never hand a null buffer to set_cursor(): that disables the
                // hardware cursor while the caller simultaneously removes the
                // cursor layer from software compositing, which makes the cursor
                // vanish entirely. Fall back to the software cursor instead.
                qCWarning(lcWlCursor)
                    << "Vulkan hardware cursor buffer unavailable; falling back to software cursor"
                    << "output" << output()
                    << "requestedSize" << pixelSize;
                break;
            } else {
                buffer = nullptr;
            }
        } else if (isVulkan) {
            // Reusing the buffer rendered by an earlier frame: it already comes
            // from m_cursorRenderer's cursor-format swapchain, so hand that to
            // set_cursor() instead of the layer buffer (which carries the
            // compositor's render format/modifier and may not be importable by
            // the cursor plane).
            buffer = m_cursorRenderer ? m_cursorRenderer->lastBuffer() : nullptr;
            if (Q_UNLIKELY(!buffer)) {
                qCWarning(lcWlCursor)
                    << "Vulkan hardware cursor buffer unavailable; falling back to software cursor"
                    << "output" << output()
                    << "requestedSize" << pixelSize;
                break;
            }
        }

        // On Vulkan the cursor item is rendered directly at the top-left of the
        // scanout buffer with an identity transform, so the hotspot is simply the
        // cursor hotspot scaled to device pixels. The GLES2 proxy path keeps the
        // historical renderMatrix-based mapping.
        const QPoint hotSpot = isVulkan
            ? (layer->layer->layer->cursorHotSpot() * devicePixelRatio()).toPoint()
            : layer->renderMatrix.map(layer->layer->layer->cursorHotSpot()
                                      * devicePixelRatio()).toPoint();
        if (isVulkan) {
            if (m_hardwareCursorCommitBroken) {
                // A previous deferred set_cursor() failed for this output;
                // keep the cursor on the software canvas path until the cursor
                // content is re-rendered.
                break;
            }
            // The buffer content is produced by the current frame's command
            // buffer, which is only submitted and awaited at endFrame().
            // Defer set_cursor() until after that point so the cursor plane
            // can never scan out content the GPU has not rendered yet.
            deferHardwareCursorCommit(buffer, hotSpot);
            m_hardwareCursorRenderComplete = true;
        } else if (!set_cursor(output(), buffer, hotSpot.x(), hotSpot.y())) {
            qCWarning(lcWlCursor)
                << "wlr output set_cursor failed; falling back to software cursor"
                << "output" << output()
                << "bufferSize" << QSize(buffer->width, buffer->height)
                << "hotSpot" << hotSpot;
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
            qCWarning(lcWlCursor)
                << "wlr output move_cursor failed; falling back to software cursor"
                << "output" << output()
                << "position" << QPoint(cleanTransform.x, cleanTransform.y);
            // The caller will composite the cursor into the canvas instead, so
            // a deferred set_cursor() for this frame must not run afterwards.
            cancelPendingHardwareCursor();
            break;
        }

        if (Q_UNLIKELY(lcWlCursor().isDebugEnabled()))
            qCDebug(lcWlCursor)
                << "Hardware cursor committed"
                << "output" << output()
                << "bufferSize" << QSize(buffer->width, buffer->height)
                << "hotSpot" << hotSpot
                << "position" << QPoint(cleanTransform.x, cleanTransform.y)
                << "directQmlRender" << isVulkan;

        return true;
    } while (false);

    resetGlState();

    return false;
}

bool OutputHelper::moveHardwareCursorForPosition(WQuickCursor *cursorItem)
{
    WOutputViewport *viewport = outputViewport();
    if (!cursorItem || !viewport)
        return false;

    WOutput *woutput = viewport->output();
    wlr_output *wlrout = output();
    if (!woutput || !wlrout)
        return false;

    const bool isVulkan = WRenderHelper::getGraphicsApi(renderWindowD()->rc())
                          == QSGRendererInterface::Vulkan;
    if (!isVulkan)
        return false;

    auto move_cursor = wlrout->impl->move_cursor;
    if (!move_cursor)
        return false;

    // A full frame is still required until the hardware cursor plane has been
    // set up at least once (and is not in the broken/software fallback state).
    if (!m_hardwareCursorRenderComplete || m_hardwareCursorCommitBroken)
        return false;
    if (wlrout->software_cursor_locks > 0)
        return false;

    auto cursor = cursorItem->cursor();
    if (!cursor)
        return false;

    // Mirror the Vulkan cursor-layer placement used by renderLayer() +
    // tryToHardwareCursor(): on Vulkan the cursor item is detached from the
    // live pointer position, so the plane position is derived from the wlroots
    // cursor/output coordinates. move_cursor() itself inverts the output
    // transform and subtracts the hotspot, so apply the same forward transform
    // tryToHardwareCursor() does to compensate.
    const qreal dpr = devicePixelRatio();
    const QPointF outputLocalPosition =
        cursor->position() - QPointF(woutput->position());
    const QPointF hotSpot = cursorItem->hotSpot();
    QRectF mapRect(QPointF(outputLocalPosition - hotSpot), cursorItem->size());
    mapRect &= QRectF(QPointF(0, 0), viewport->size());
    // Move the plane only with a sane position: a degenerate cursor geometry
    // must fall back to a full frame (the caller schedules one) instead of
    // pushing the plane to a garbage coordinate.
    if (Q_UNLIKELY(!std::isfinite(mapRect.x()) || !std::isfinite(mapRect.y())))
        return false;
    // Bit-identical to tryToHardwareCursor()'s
    //   layer->mapToOutput.topLeft() + cursorHotSpot() * dpr
    // so a pointer move and a frame-driven move never differ by a rounding pixel.
    const QPoint pos = (mapRect.topLeft() * dpr).toPoint()
                       + (hotSpot * dpr).toPoint();

    wlr_box box { .x = pos.x(), .y = pos.y(), .width = 0, .height = 0 };
    const auto outputSize = woutput->size();
    wlr_box_transform(&box, &box, wlrout->transform,
                      outputSize.width(), outputSize.height());

    if (!move_cursor(wlrout, box.x, box.y)) {
        qCWarning(lcWlCursor)
            << "Direct hardware cursor move failed; falling back to a full frame"
            << "output" << wlrout
            << "position" << QPoint(box.x, box.y);
        return false;
    }

    return true;
}

void OutputHelper::deferHardwareCursorCommit(wlr_buffer *buffer, const QPoint &hotSpot)
{
    Q_ASSERT(buffer);
    cancelPendingHardwareCursor();
    // The command buffer rendering into this buffer is only submitted and
    // awaited at endFrame(), and the cursor renderer drops its own reference
    // as soon as endRender() runs. Keep an explicit lock until the deferred
    // set_cursor(): the swapchain does not guarantee the buffer stays
    // allocated for an arbitrary later point in time.
    wlr_buffer_lock(buffer);
    m_pendingCursorBuffer = buffer;
    m_pendingCursorHotSpot = hotSpot;
}

void OutputHelper::cancelPendingHardwareCursor()
{
    if (m_pendingCursorBuffer) {
        wlr_buffer_unlock(m_pendingCursorBuffer);
        m_pendingCursorBuffer = nullptr;
    }
    m_pendingCursorHotSpot = QPoint();
}

void OutputHelper::flushPendingHardwareCursor()
{
    if (!m_pendingCursorBuffer)
        return;

    auto set_cursor = output()->impl->set_cursor;
    wlr_buffer *buffer = m_pendingCursorBuffer;
    const QPoint hotSpot = m_pendingCursorHotSpot;
    // Take the pending slot without unlocking: this is the only reference the
    // deferred commit owns, and it is released once set_cursor() is done.
    m_pendingCursorBuffer = nullptr;
    m_pendingCursorHotSpot = QPoint();

    if (!set_cursor) {
        wlr_buffer_unlock(buffer);
        m_hardwareCursorRenderComplete = false;
        return;
    }

    const QSize bufferSize(buffer->width, buffer->height);
    const bool ok = set_cursor(output(), buffer, hotSpot.x(), hotSpot.y());
    wlr_buffer_unlock(buffer);
    if (!ok) {
        qCWarning(lcWlCursor)
            << "Deferred wlr output set_cursor failed; retrying via a new frame with the software cursor"
            << "output" << output()
            << "bufferSize" << bufferSize
            << "hotSpot" << hotSpot;
        set_cursor(output(), nullptr, 0, 0);
        m_hardwareCursorRenderComplete = false;
        // Arm the breaker: retrying the same buffer every frame would
        // busy-loop the render loop (tryToHardwareCursor() checks this flag
        // before deferring a commit and falls back to the software canvas
        // instead). It is disarmed when the cursor content is re-rendered.
        m_hardwareCursorCommitBroken = true;
        update();
    }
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
    QObject::connect(rc(), &QQuickRenderControl::renderRequested,
                     q, qOverload<>(&WOutputRenderWindow::update));
    QObject::connect(rc(), &QQuickRenderControl::sceneChanged,
                     q, [q, this] {
        if (inRendering)
            return;
        q->update();
    });

    // for WSeat::filterUnacceptedEvent
    auto eventJunkman = new WEventJunkman(contentItem);
    QQuickItemPrivate::get(eventJunkman)->anchors()->setFill(contentItem);
    eventJunkman->setZ(std::numeric_limits<qreal>::lowest());

    Q_EMIT q->initialized();
}

void WOutputRenderWindowPrivate::init(OutputHelper *helper)
{
    if (graphicsApi() == QSGRendererInterface::Vulkan) {
        qCInfo(lcWlCursor) << "Vulkan hardware cursor path enabled for output"
                           << "output" << helper->outputViewport()->output()
                           << "forceSoftwareCursor"
                           << helper->outputViewport()->output()->forceSoftwareCursor();
    }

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

    // Arm the per-QRhi leaked-resource safety sweep on every QRhi we adopt,
    // including windows whose render control never produces any BufferData:
    // client items holding Buffer/Texture/RenderBuffer objects that outlive
    // this QRhi would otherwise trip the VMA "Some allocations were not
    // freed" assertion at teardown (which was the Waydroid crash class).
    WRenderHelper::addVulkanTeardownSweep(rcd->rhi, rcd->rhi);

    WVulkanTrace::activate(rhiSupport->rhiBackend() == QRhi::Vulkan);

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

QVector<std::pair<OutputHelper*, WBufferRenderer*>>
WOutputRenderWindowPrivate::doRenderOutputs(wlr_output *needsFrameOutput, const QList<OutputHelper*> &outputs,
                                            bool forceRender)
{
    if (WRenderHelper::getGraphicsApi(rc()) != QSGRendererInterface::Vulkan) {
        QVector<OutputHelper *> renderResults;
        renderResults.reserve(outputs.size());
        for (OutputHelper *helper : std::as_const(outputs)) {
            if (Q_LIKELY(needsFrameOutput)) {
                if (helper->output() != needsFrameOutput)
                    continue;
                else
                    Q_ASSERT(!helper->framePending());
            }

            if (Q_LIKELY(!forceRender)) {
                if (helper->framePending())
                    continue;

                // Render if output will be enabled OR has extraState to commit
                // Note: Even when disabling, we need to render once to commit the disabled state
                // (extraState will contain the ENABLED=false change)
                bool shouldRender = helper->willBeEnabled() || helper->extraState();
                if (Q_UNLIKELY(!WOutputViewportPrivate::get(helper->outputViewport())->renderable())
                    || !shouldRender)
                    continue;

                if (!(helper->needsFrame() || helper->contentIsDirty()))
                    continue;

                // Capture sessions (ext-image-copy-capture etc.) lock the output
                // via wlr_output_lock_attach_render() and need a buffer commit to
                // complete, even if the content didn't change.
                bool captureLocked = helper->output()->attach_render_locks > 0;
                if (!helper->contentIsDirty() && !captureLocked) {
                    renderResults.append(helper);
                    continue;
                }
            }

            Q_ASSERT(helper->outputViewport()->output()->scale()
                     <= helper->outputViewport()->devicePixelRatio());

            const auto &format = helper->output()->render_format;
            const auto renderMatrix = helper->outputViewport()->renderMatrix();

            // maybe using the other WOutputViewport's QSGTextureProvider
            if (!helper->outputViewport()->depends().isEmpty())
                updateDirtyNodes();

            wlr_buffer *buffer = helper->beginRender(
                helper->bufferRenderer(),
                helper->outputViewport()->output()->size(),
                format,
                WBufferRenderer::RedirectOpenGLContextDefaultFrameBufferObject,
                helper->outputViewport()->colorLoadPolicy());
            Q_ASSERT(buffer == helper->bufferRenderer()->currentBuffer());
            if (buffer) {
                helper->render(helper->bufferRenderer(),
                               0,
                               renderMatrix,
                               helper->outputViewport()->effectiveSourceRect(),
                               helper->outputViewport()->targetRect());
            }
            renderResults.append(helper);
        }

        QVector<std::pair<OutputHelper *, WBufferRenderer *>> needsCommit;
        needsCommit.reserve(renderResults.size());
        for (auto helper : std::as_const(renderResults)) {
            auto bufferRenderer = helper->afterRender();
            // A forced render may not acquire a new buffer, while an external
            // output state transaction is still pending. WOutputHelper::commit()
            // handles a null renderer by committing that state-only update.
            if (bufferRenderer || helper->extraState())
                needsCommit.append({ helper, bufferRenderer });
        }

        rendererList.clear();
        return needsCommit;
    }

    QVector<OutputHelper*> renderResults;
    renderResults.reserve(outputs.size());
    for (OutputHelper *helper : std::as_const(outputs)) {
        if (Q_LIKELY(needsFrameOutput)) {
            if (helper->output() != needsFrameOutput)
                continue;
            else
                Q_ASSERT(!helper->framePending());
        }

        if (Q_LIKELY(!forceRender)) {
            if (helper->framePending())
                continue;

            // Render if output will be enabled OR has extraState to commit
            // Note: Even when disabling, we need to render once to commit the disabled state
            // (extraState will contain the ENABLED=false change)
            bool shouldRender = helper->willBeEnabled() || helper->extraState();
            if (Q_UNLIKELY(!WOutputViewportPrivate::get(helper->outputViewport())->renderable())
                || !shouldRender)
                continue;

            if (!(helper->needsFrame() || helper->contentIsDirty()))
                continue;

            // Capture sessions (ext-image-copy-capture etc.) lock the output
            // via wlr_output_lock_attach_render() and need a buffer commit to
            // complete, even if the content didn't change.
            bool captureLocked = helper->output()->attach_render_locks > 0;
            if (!helper->contentIsDirty() && !captureLocked) {
                renderResults.append(helper);
                continue;
            }
        }

        Q_ASSERT(helper->outputViewport()->output()->scale() <= helper->outputViewport()->devicePixelRatio());

        const auto &format = helper->output()->render_format;
        const auto renderMatrix = helper->outputViewport()->renderMatrix();

        // maybe using the other WOutputViewport's QSGTextureProvider
        if (!helper->outputViewport()->depends().isEmpty())
            updateDirtyNodes();

        wlr_buffer *buffer;
        {
            WVulkanTrace::ScopedWork beginWork(helper->renderWindow(),
                                               WVulkanTrace::Work::BeginRender);
            buffer = helper->beginRender(helper->bufferRenderer(), helper->outputViewport()->output()->size(), format,
                                         WBufferRenderer::RedirectOpenGLContextDefaultFrameBufferObject,
                                         helper->outputViewport()->colorLoadPolicy());
        }
        Q_ASSERT(buffer == helper->bufferRenderer()->currentBuffer());
        if (buffer) {
            if (!helper->render(helper->bufferRenderer(), 0, renderMatrix,
                                helper->outputViewport()->effectiveSourceRect(),
                                helper->outputViewport()->targetRect())) {
                qCWarning(lcWlBufferRenderer) << "Skipping output buffer because render pass failed"
                                              << "renderer" << helper->bufferRenderer()
                                              << "currentBuffer" << helper->bufferRenderer()->currentBuffer()
                                              << "output" << helper->outputViewport();
                if (!releaseRenderBuffer(helper->bufferRenderer(), "compositor-render-buffer-abort")) {
                    failCurrentFrameFatally(QStringLiteral("Failed to release an aborted Vulkan output render buffer"));
                }
                helper->bufferRenderer()->endRender();
                helper->resetState();
                if (frameFailed)
                    break;
                continue;
            }
        }
        renderResults.append(helper);
    }

    QVector<std::pair<OutputHelper*, WBufferRenderer*>> needsCommit;
    needsCommit.reserve(renderResults.size());
    for (auto helper : std::as_const(renderResults)) {
        auto bufferRenderer = helper->afterRender();
        // A forced render may not acquire a new buffer, while an external
        // output state transaction is still pending. WOutputHelper::commit()
        // handles a null renderer by committing that state-only update.
        if (bufferRenderer || helper->extraState())
            needsCommit.append({helper, bufferRenderer});
    }

    rendererList.clear();

    return needsCommit;
}

bool WOutputRenderWindowPrivate::releaseRenderBuffer(WBufferRenderer *renderer, const char *purpose)
{
    if (WRenderHelper::getGraphicsApi(rc()) != QSGRendererInterface::Vulkan)
        return true;

    if (!renderer || !renderer->currentBuffer())
        return true;

    if (!renderer->m_renderHelper) {
        qCWarning(lcWlRenderHelper) << "Vulkan render buffer release failed: missing render helper"
                                    << "purpose" << purpose
                                    << "renderer" << renderer
                                    << "buffer" << renderer->currentBuffer();
        return false;
    }

    const bool ok = renderer->m_renderHelper->releaseRenderBuffer(rc(),
                                                                  renderer->currentBuffer(),
                                                                  renderer->currentRenderTarget(),
                                                                  purpose);
    const bool cacheable = !purpose || !std::strstr(purpose, "abort");
    if (ok && cacheable) {
        renderer->state.renderBufferReleasedForCache = true;
        qCDebug(lcWlRenderHelper) << "Marked Vulkan render buffer released for cache sampling"
                                  << "purpose" << purpose
                                  << "renderer" << renderer
                                  << "buffer" << renderer->currentBuffer()
                                  << "renderTarget" << renderer->currentRenderTarget();
    } else if (ok) {
        qCDebug(lcWlRenderHelper) << "Vulkan render buffer release succeeded but cache update is skipped"
                                  << "purpose" << purpose
                                  << "renderer" << renderer
                                  << "buffer" << renderer->currentBuffer()
                                  << "renderTarget" << renderer->currentRenderTarget();
    }
    return ok;
}

bool WOutputRenderWindowPrivate::releaseRenderBuffers(QVector<std::pair<OutputHelper *, WBufferRenderer *>> &needsCommit)
{
    if (WRenderHelper::getGraphicsApi(rc()) != QSGRendererInterface::Vulkan)
        return true;

    bool ok = true;
    for (qsizetype i = 0; i < needsCommit.size();) {
        auto helper = needsCommit[i].first;
        auto renderer = needsCommit[i].second;
        if (!renderer || !renderer->currentBuffer()) {
            ++i;
            continue;
        }

        if (releaseRenderBuffer(renderer, "compositor-render-buffer")) {
            ++i;
            continue;
        }

        qCCritical(lcWlRenderHelper) << "Vulkan output frame cannot be committed because render buffer release failed"
                                     << "renderer" << renderer
                                     << "buffer" << renderer->currentBuffer();
        ok = false;
        renderer->endRender();
        helper->resetState();
        needsCommit.removeAt(i);
    }
    return ok;
}

void WOutputRenderWindowPrivate::cleanupRetiredRenderResources(bool force)
{
    QSet<WBufferRenderer *> seenRenderers;
    auto cleanupRenderer = [&seenRenderers, force] (WBufferRenderer *renderer) {
        if (!renderer || seenRenderers.contains(renderer))
            return;

        seenRenderers.insert(renderer);
        renderer->cleanupRetiredResources(force);
    };

    for (auto helper : std::as_const(outputs)) {
        if (!helper)
            continue;

        if (helper->m_output)
            cleanupRenderer(helper->bufferRenderer());

        if (helper->m_output2)
            cleanupRenderer(helper->bufferRenderer2());

        if (helper->m_cursorRenderer)
            cleanupRenderer(helper->m_cursorRenderer);

        for (auto layer : std::as_const(helper->m_layers)) {
            if (layer)
                cleanupRenderer(layer->renderer);
        }
    }
}

bool WOutputRenderWindowPrivate::prepareTextureSamplingForRenderPass(wlr_buffer *currentBuffer,
                                                                     const QVector<WSGTextureProvider *> &activeProviders,
                                                                     const char *purpose,
                                                                     int sourceIndex,
                                                                     QVector<wlr_texture *> *preparedTextures)
{
    Q_ASSERT(preparedTextures);
    preparedTextures->clear();
    m_currentPreparedTextures = nullptr;
    m_currentPreparedTextureSet.clear();

    if (WRenderHelper::getGraphicsApi(rc()) != QSGRendererInterface::Vulkan)
        return true;

    m_currentPreparedTextures = preparedTextures;
    W_Q(WOutputRenderWindow);
    // Accumulate the per-texture foreign-acquire barriers and record them as a
    // single vkCmdPipelineBarrier once every provider has been prepared, just
    // before the Qt draw. Mirrors wlroots' own render-pass barrier batching.
    WRenderHelper::beginTextureBarrierBatch(m_renderer, false);
    QSet<wlr_texture *> seenTextures;
    qsizetype skippedCurrentRenderTarget = 0;
    qsizetype invalidProviderCount = 0;
    for (auto provider : activeProviders) {
        if (!provider) {
            ++invalidProviderCount;
            continue;
        }

        auto providerBuffer = provider->wlrBuffer();
        if (currentBuffer && providerBuffer == currentBuffer) {
            ++skippedCurrentRenderTarget;
            WVulkanTrace::sampleDisposition(q, provider, provider->qwTexture(),
                                            WVulkanTrace::SampleDisposition::CurrentRenderTarget);
            continue;
        }

        auto sampleTexture = provider->texture();
        if (sampleTexture && currentBuffer) {
            if (auto rhiTexture = sampleTexture->rhiTexture()) {
                auto renderTargetBuffer = WRenderHelper::lookupBuffer(rhiTexture);
                if (renderTargetBuffer == currentBuffer) {
                    ++skippedCurrentRenderTarget;
                    WVulkanTrace::sampleDisposition(q, provider, provider->qwTexture(),
                                                    WVulkanTrace::SampleDisposition::CurrentRenderTarget);
                    continue;
                }
            }
        }

        auto texture = provider->qwTexture();
        if (!texture || !provider->hasTexture()) {
            ++invalidProviderCount;
            WVulkanTrace::sampleDisposition(q, provider, texture,
                                            WVulkanTrace::SampleDisposition::InvalidProvider);
            continue;
        }

        if (seenTextures.contains(texture)) {
            WVulkanTrace::sampleDisposition(q, provider, texture,
                                            WVulkanTrace::SampleDisposition::DuplicateTexture);
            continue;
        }

        seenTextures.insert(texture);
        QElapsedTimer prepareTimer;
        if (WVulkanTrace::enabled())
            prepareTimer.start();
        const bool prepareOk = WRenderHelper::prepareTextureForSampling(rc(), m_renderer,
                                                                        texture, providerBuffer,
                                                                        purpose);
        const qint64 prepareUsec = prepareTimer.isValid() ? prepareTimer.nsecsElapsed() / 1000 : 0;
        WVulkanTrace::sampleDisposition(q, provider, texture,
                                        prepareOk ? WVulkanTrace::SampleDisposition::Prepared
                                                  : WVulkanTrace::SampleDisposition::PrepareFailed,
                                        prepareUsec);
        if (!prepareOk) {
            qCWarning(lcWlQtQuickTexture) << "Skipping wlroots texture for this Vulkan render pass because sampling prepare failed"
                                          << "purpose" << purpose
                                          << "sourceIndex" << sourceIndex
                                          << "currentBuffer" << currentBuffer
                                          << "provider" << provider
                                          << "providerBuffer" << providerBuffer
                                          << "wlrTexture" << texture
                                          << "qtTextureSize" << (sampleTexture ? sampleTexture->textureSize() : QSize())
                                          << "activeProviderCount" << activeProviders.size()
                                          << "preparedTextureCount" << preparedTextures->size()
                                          << "skippedCurrentRenderTarget" << skippedCurrentRenderTarget
                                          << "invalidProviderCount" << invalidProviderCount;
            failCurrentFrame();
            // Record the acquire barriers deferred so far so they stay matched
            // with the release barriers recorded by the rollback below, then
            // return ownership of every texture acquired earlier in the prepass
            // and keep all providers bound to their previously valid texture.
            {
                WVulkanTrace::ScopedWork flushWork(q, WVulkanTrace::Work::TexFlush);
                (void)WRenderHelper::flushTextureBarrierBatch(rc(), m_renderer, purpose);
            }
            (void)finishTextureSamplingForRenderPass(*preparedTextures,
                                                      purpose,
                                                      sourceIndex);
            return false;
        }

        preparedTextures->append(texture);
        m_currentPreparedTextureSet.insert(texture);
    }

    bool acquireFlushOk;
    {
        WVulkanTrace::ScopedWork flushWork(q, WVulkanTrace::Work::TexFlush);
        acquireFlushOk = WRenderHelper::flushTextureBarrierBatch(rc(), m_renderer, purpose);
    }
    if (!acquireFlushOk) {
        qCWarning(lcWlQtQuickTexture) << "Failed to record batched Vulkan texture acquire barriers; rolling back the render pass"
                                      << "purpose" << purpose
                                      << "sourceIndex" << sourceIndex
                                      << "preparedTextureCount" << preparedTextures->size();
        failCurrentFrame();
        (void)finishTextureSamplingForRenderPass(*preparedTextures,
                                                  purpose,
                                                  sourceIndex);
        return false;
    }

    return true;
}

bool WOutputRenderWindowPrivate::prepareTextureForCurrentRenderPass(wlr_texture *texture,
                                                                    wlr_buffer *sampledBuffer,
                                                                    const char *purpose)
{
    if (WRenderHelper::getGraphicsApi(rc()) != QSGRendererInterface::Vulkan)
        return true;

    W_Q(WOutputRenderWindow);

    if (!texture || !m_currentPreparedTextures) {
        // Wrapped outside any render pass (scene-graph sync, or a render job
        // that ran between passes). Nothing can be acquired here; the next
        // static prepass collects this provider and acquires it. Recorded so a
        // footprint that reports this texture is not mistaken for a hazard.
        if (texture)
            WVulkanTrace::dynamicPrepareSkipped(q, texture);
        return true;
    }

    if (m_currentPreparedTextureSet.contains(texture))
        return true;

    QElapsedTimer prepareTimer;
    if (WVulkanTrace::enabled())
        prepareTimer.start();
    const bool prepareOk = WRenderHelper::prepareTextureForSampling(rc(),
                                                                    m_renderer,
                                                                    texture,
                                                                    sampledBuffer,
                                                                    purpose);
    WVulkanTrace::sampleDynamicDisposition(
        q,
        texture,
        prepareOk ? WVulkanTrace::SampleDisposition::Prepared
                  : WVulkanTrace::SampleDisposition::PrepareFailed,
        prepareTimer.isValid() ? prepareTimer.nsecsElapsed() / 1000 : 0);
    if (!prepareOk) {
        failCurrentFrame();
        return false;
    }

    m_currentPreparedTextureSet.insert(texture);
    m_currentPreparedTextures->append(texture);
    return true;
}

bool WOutputRenderWindowPrivate::finishTextureSamplingForRenderPass(const QVector<wlr_texture *> &preparedTextures,
                                                                    const char *purpose,
                                                                    int sourceIndex)
{
    if (WRenderHelper::getGraphicsApi(rc()) != QSGRendererInterface::Vulkan) {
        m_currentPreparedTextures = nullptr;
        m_currentPreparedTextureSet.clear();
        return true;
    }

    W_Q(WOutputRenderWindow);
    // Accumulate the per-texture foreign-release barriers and record them as a
    // single vkCmdPipelineBarrier once every provider has been released, right
    // after the Qt draw.
    WRenderHelper::beginTextureBarrierBatch(m_renderer, true);
    bool ok = true;
    for (qsizetype i = preparedTextures.size() - 1; i >= 0; --i) {
        auto texture = preparedTextures.at(i);
        if (!texture)
            continue;

        QElapsedTimer finishTimer;
        if (WVulkanTrace::enabled())
            finishTimer.start();
        const bool finishOk = WRenderHelper::finishTextureSampling(rc(), m_renderer,
                                                                   texture, purpose);
        WVulkanTrace::sampleFinished(q, texture, finishOk,
                                     finishTimer.isValid() ? finishTimer.nsecsElapsed() / 1000 : 0);
        if (!finishOk) {
            qCWarning(lcWlQtQuickTexture) << "Vulkan texture sampling finish failed for render pass"
                                          << "purpose" << purpose
                                          << "sourceIndex" << sourceIndex
                                          << "wlrTexture" << texture
                                          << "preparedTextureCount" << preparedTextures.size()
                                          << "releaseIndex" << i;
            ok = false;
        }
    }

    bool releaseFlushOk;
    {
        WVulkanTrace::ScopedWork flushWork(q, WVulkanTrace::Work::TexFlush);
        releaseFlushOk = WRenderHelper::flushTextureBarrierBatch(rc(), m_renderer, purpose);
    }
    if (!releaseFlushOk) {
        qCWarning(lcWlQtQuickTexture) << "Failed to record batched Vulkan texture release barriers"
                                      << "purpose" << purpose
                                      << "sourceIndex" << sourceIndex
                                      << "preparedTextureCount" << preparedTextures.size();
        ok = false;
    }

    m_currentPreparedTextures = nullptr;
    m_currentPreparedTextureSet.clear();
    if (!ok) {
        failCurrentFrameFatally(QStringLiteral("Failed to return one or more sampled Vulkan textures to wlroots"));
    }
    return ok;
}

void WOutputRenderWindowPrivate::setCurrentPresentationOutput(WOutput *output)
{
    m_currentPresentationOutput = output;
}

bool WOutputRenderWindow::needsSurfaceDrawCallback(WSurface *surface) const
{
    W_DC(WOutputRenderWindow);
    // VKTRACE consumes every surface draw. For presentation feedback, only
    // register the callback when the client actually requested feedback for
    // this surface; otherwise ordinary windows never touch the registry.
    return WVulkanTrace::enabled()
        || (d->m_presentation && d->m_presentation->isValid()
            && d->m_presentation->hasFeedbackForSurface(surface));
}

void WOutputRenderWindowPrivate::markSurfaceTexturedForPresentation(WSurface *surface)
{
    auto *output = m_currentPresentationOutput.data();
    if (!m_presentation || !m_presentation->isValid() || !surface || !output)
        return;

    if (surface->framePacingOutput() != output)
        return;

    auto &surfaces = m_pendingPresentationSurfaces[output];
    for (const auto &existing : std::as_const(surfaces)) {
        if (existing == surface)
            return;
    }

    surfaces.append(surface);
}

void WOutputRenderWindowPrivate::submitPresentationFeedbackForOutput(WOutput *output)
{
    if (!output) {
        clearPresentationFeedback();
        return;
    }

    const auto surfaces = m_pendingPresentationSurfaces.take(output);
    if (surfaces.isEmpty() || !m_presentation || !m_presentation->isValid())
        return;

    int submittedCount = 0;
    for (const auto &surface : surfaces) {
        if (!surface || surface->framePacingOutput() != output)
            continue;

        m_presentation->surfaceTexturedOnOutput(surface, output);
        ++submittedCount;
    }

    qCDebug(lcWlPresentation) << "Submitted presentation feedback for output"
                              << "output" << output
                              << "surfaceCount" << submittedCount;
}

void WOutputRenderWindowPrivate::clearPresentationFeedbackForOutput(WOutput *output)
{
    if (output)
        m_pendingPresentationSurfaces.remove(output);
}

void WOutputRenderWindowPrivate::clearPresentationFeedback()
{
    m_pendingPresentationSurfaces.clear();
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

void WOutputRenderWindowPrivate::doRender(wlr_output *needsFrameOutput,
                                          const QList<OutputHelper *> &outputs,
                                          bool forceRender, bool doCommit)
{
    Q_ASSERT(rendererList.isEmpty());
    Q_ASSERT(!inRendering);
    if (!renderEnabled)
        return;

    if (WRenderHelper::getGraphicsApi(rc()) != QSGRendererInterface::Vulkan) {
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

        QQuickAnimatorController_advance(animationController.get());
        Q_EMIT q->beforeRendering();
        runAndClearJobs(&beforeRenderingJobs);

        auto needsCommit = doRenderOutputs(needsFrameOutput, outputs, forceRender);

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
        if (doCommit) {
            committedOutputs.reserve(needsCommit.size());
            for (auto i : std::as_const(needsCommit)) {
                // Explicit render(viewport, true) is used for state-only output
                // transactions. It must not be suppressed merely because the
                // transaction itself scheduled the next frame.
                if (forceRender || Q_UNLIKELY(!i.first->framePending())) {
                    if (Q_LIKELY(i.first->commit(i.second))) {
                        // Make sure the output is still valid after commit
                        auto output = i.first->outputViewport()->output();
                        if (Q_LIKELY(needsFrameOutput)) {
                            Q_ASSERT(output->handle() == needsFrameOutput);
                            if (committedOutputs.isEmpty())
                                committedOutputs.append(output);
                        } else if (!committedOutputs.contains(output)) {
                            committedOutputs.append(output);
                        }
                    }
                }

                if (i.second && i.second->currentBuffer()) {
                    i.second->endRender();
                }

                i.first->resetState();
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

        // Since the animation clock is advanced by the frame itself, the frame
        // loop has to be kept running for as long as animations are alive: an
        // animation that changes no rendered property would otherwise stop the
        // repaint loop and freeze itself. QUnifiedTimer stops the driver once
        // the last animation finishes, which ends the loop.
        if (animationDriver->isRunning())
            q->update();

        Q_EMIT q->renderEnd(committedOutputs);
        return;
    }

    inRendering = true;
    frameFailed = false;
    fatalRenderError.clear();
    W_Q(WOutputRenderWindow);
    WVulkanTrace::beginFrame(q);
    clearPresentationFeedback();

    const auto finishFrame = [this, q] (const QList<QPointer<WOutput>> &committedOutputs) {
        WRenderHelper::abortTextureSyncBatch(m_renderer);
        // An abnormal frame exit can leave a texture barrier batch queued
        // (it is normally flushed before the draw / after the release). Roll
        // it back here so its texture bookkeeping matches the images' real
        // ownership and the next frame starts from a clean batch.
        WRenderHelper::abortTextureBarrierBatch(m_renderer);
        clearPresentationFeedback();
        m_currentPreparedTextures = nullptr;
        m_currentPreparedTextureSet.clear();

        // Drop cursor commits deferred for a frame that did not complete, so
        // they can never outlive the frame whose command buffer produced them.
        for (auto helper : std::as_const(this->outputs)) {
            if (helper)
                helper->cancelPendingHardwareCursor();
        }

        resetGlState();

        // On Intel&Nvidia multi-GPU environment, wlroots using Intel card do render for all
        // outputs, and blit nvidia's output buffer in drm_connector_state_update_primary_fb,
        // the 'blit' behavior will make EGL context to Nvidia renderer. So must done current
        // OpenGL context here in order to ensure QtQuick always make EGL context to Intel
        // renderer before next frame.
        if (glContext)
            glContext->doneCurrent();

        WVulkanTrace::setFrameStage(q, WVulkanTrace::FrameStage::RenderEnd);
        inRendering = false;

        // Since the animation clock is advanced by the frame itself, the frame
        // loop has to be kept running for as long as animations are alive: an
        // animation that changes no rendered property would otherwise stop the
        // repaint loop and freeze itself. QUnifiedTimer stops the driver once
        // the last animation finishes, which ends the loop.
        if (animationDriver->isRunning())
            q->update();

        Q_EMIT q->renderEnd(committedOutputs);
        WVulkanTrace::endFrame(q, committedOutputs.size());

        if (!fatalRenderError.isEmpty()) {
            qCCritical(lcWlRenderer) << "Fatal Vulkan rendering failure; requesting compositor shutdown"
                                     << "reason" << fatalRenderError;
            Q_EMIT q->sceneGraphError(QQuickWindow::ContextNotAvailable,
                                      fatalRenderError);
        }
    };

    WVulkanTrace::setFrameStage(q, WVulkanTrace::FrameStage::Polish);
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

    const auto graphicsApi = WRenderHelper::getGraphicsApi();
    const bool isVulkan = graphicsApi == QSGRendererInterface::Vulkan;
    const bool rhiBased = QSGRendererInterface::isApiRhiBased(graphicsApi);
    if (rhiBased) {
        WVulkanTrace::setFrameStage(q, WVulkanTrace::FrameStage::BeginFrame);
        if (isVulkan) {
            QRhi::FrameOpResult beginResult;
            {
                WVulkanTrace::ScopedWork qtBeginWork(q, WVulkanTrace::Work::QtBeginFrame);
                beginResult = rc()->beginFrameChecked();
            }
            if (beginResult != QRhi::FrameOpSuccess) {
                if (beginResult == QRhi::FrameOpDeviceLost) {
                    failCurrentFrameFatally(QStringLiteral("Vulkan device was lost while beginning the Qt Quick frame"));
                } else {
                    ++consecutiveBeginFrameFailures;
                    if (consecutiveBeginFrameFailures >= FatalBeginFrameFailureThreshold) {
                        // beginFrame errors never reach endFrameChecked(), so
                        // retired resources and after-swap cleanup jobs would
                        // never run again; escalate instead of freezing.
                        failCurrentFrameFatally(QStringLiteral(
                            "Qt Quick Vulkan frame begin failed %1 times in a row")
                            .arg(consecutiveBeginFrameFailures));
                    } else {
                        failCurrentFrame();
                        qCWarning(lcWlRenderer) << "Skipping Vulkan output frame because QRhi beginOffscreenFrame failed"
                                                << "frameResult" << beginResult
                                                << "consecutiveFailures" << consecutiveBeginFrameFailures;
                    }
                }
                finishFrame({});
                return;
            }
            consecutiveBeginFrameFailures = 0;
            if (!textureSyncBatchDisabled) {
                bool batchStarted;
                {
                    WVulkanTrace::ScopedWork syncBatchWork(q, WVulkanTrace::Work::SyncBatch);
                    batchStarted = WRenderHelper::beginTextureSyncBatch(
                        rc(), m_renderer, !textureSyncQueueValidated);
                }
                if (batchStarted) {
                    if (!textureSyncQueueValidated) {
                        // Qt and wlroots share the same VkQueue, so the GPU-side
                        // asynchronous staging-upload path can be chained through
                        // the texture-sync bridge before Qt submits the frame.
                        WRenderHelper::setStageAsyncEnabled(m_renderer, true);
                    }
                    textureSyncQueueValidated = true;
                } else {
                    // The immediate CPU-wait path remains correct, and avoids
                    // retrying queue validation in the frame hot path.
                    textureSyncBatchDisabled = true;
                }
            }
        } else {
            rc()->beginFrame();
        }
    }
    WVulkanTrace::setFrameStage(q, WVulkanTrace::FrameStage::Sync);
    rc()->sync();

    WVulkanTrace::setFrameStage(q, WVulkanTrace::FrameStage::Recording);
    QQuickAnimatorController_advance(animationController.get());
    Q_EMIT q->beforeRendering();
    runAndClearJobs(&beforeRenderingJobs);

    QVector<std::pair<OutputHelper *, WBufferRenderer *>> needsCommit;
    needsCommit = doRenderOutputs(needsFrameOutput, outputs, forceRender);

    WVulkanTrace::setFrameStage(q, WVulkanTrace::FrameStage::AfterRenderingJobs);
    Q_EMIT q->afterRendering();
    runAndClearJobs(&afterRenderingJobs);

    if (rhiBased) {
        WVulkanTrace::setFrameStage(q, WVulkanTrace::FrameStage::ReleaseRenderBuffers);
        if (!releaseRenderBuffers(needsCommit)) {
            failCurrentFrameFatally(QStringLiteral("Failed to release one or more Vulkan output render buffers"));
        }
    }

    bool vulkanFrameCompleted = false;
    if (rhiBased) {
        WVulkanTrace::setFrameStage(q, WVulkanTrace::FrameStage::BeforeEndFrame);
        if (isVulkan) {
            bool flushed;
            {
                WVulkanTrace::ScopedWork syncFlushWork(q, WVulkanTrace::Work::SyncFlush);
                flushed = WRenderHelper::flushTextureSyncBatch(m_renderer);
            }
            if (!flushed) {
                // The recorded frame may sample a texture whose producer has
                // not completed. Never submit it without the required wait.
                failCurrentFrameFatally(QStringLiteral("Failed to synchronize Vulkan textures before submitting the Qt Quick frame"));
            }
            // beginFrameChecked() above succeeded, so QRhi is recording this
            // offscreen frame no matter whether the sync-batch flush failed.
            // A frame that is left open makes every later beginFrame() return
            // early inside QQuickRenderControl (Qt ignores it with
            // "beginFrame() must be followed by endFrame()"), freezing the
            // output on the last good image; and at shutdown the QRhi cleanup
            // callbacks run while QRhi is still inFrame, so a backend flush
            // from such a callback ends the abandoned primary command buffer
            // and aborts Mesa's radv (amdgpu_cs finalize assertion). Always
            // close the frame; its submission result only matters on the
            // flush-ok path.
            const auto endResult = rc()->endFrameChecked();
            if (flushed) {
                vulkanFrameCompleted = endResult == QRhi::FrameOpSuccess;
                if (!vulkanFrameCompleted) {
                    failCurrentFrameFatally(endResult == QRhi::FrameOpDeviceLost
                                                ? QStringLiteral("Vulkan device was lost while submitting the Qt Quick frame")
                                                : QStringLiteral("Failed to submit the Vulkan Qt Quick frame"));
                }
            } else if (endResult != QRhi::FrameOpSuccess) {
                qCWarning(lcWlRenderer) << "Closing the unsynchronized Vulkan frame did not succeed either"
                                        << "frameResult" << endResult;
            }
        } else {
            rc()->endFrame();
        }
        WVulkanTrace::setFrameStage(q, WVulkanTrace::FrameStage::AfterEndFrame);
    }

    if (vulkanFrameCompleted) {
        // On Qt 6.8/6.11 endOffscreenFrame() already waited for the GPU.
        // On 6.12 it only submitted; defer set_cursor() to the retirement
        // point for the slot that just ended, and only for the buffer that
        // was pending now (a newer cursor frame installs its own callback).
        for (auto helper : std::as_const(outputs)) {
            if (!helper)
                continue;
#if defined(ENABLE_VULKAN_RENDER) && QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
            if (wlr_buffer *pendingBuffer = helper->pendingHardwareCursorBuffer()) {
                WRenderHelper::retireVulkanResourceAfterFrame(
                    rc()->rhi(),
                    [helper = QPointer<OutputHelper>(helper), pendingBuffer] {
                        if (helper)
                            helper->flushPendingHardwareCursor(pendingBuffer);
                    });
            }
#else
            helper->flushPendingHardwareCursor();
#endif
        }
    }

    // prevent gles2-render exception in wlroots.
    // wlroots may have render operations after commit, so do
    // not move the location during the reset operation.
    // eg: screencopy ext-image-capture
    resetGlState();

    QList<QPointer<WOutput>> committedOutputs;
    WVulkanTrace::setFrameStage(q, WVulkanTrace::FrameStage::OutputCommit);
    if (doCommit || (isVulkan && frameFailed)) {
        const bool allowCommit = doCommit && !frameFailed;
        committedOutputs.reserve(needsCommit.size());
        for (auto i : std::as_const(needsCommit)) {
            auto output = i.first->outputViewport()->output();
            if (allowCommit && (forceRender || Q_UNLIKELY(!i.first->framePending()))) {
                // Arm the presentation feedback before commit().
                // wlr_presentation_surface_textured_on_output() attaches the
                // feedback to the output's commit/present signals and records
                // output->commit_seq in the first commit signal it observes
                // afterwards, so "presented" is only reported for that commit.
                // Arming after commit() therefore skips this frame's commit:
                // the client is told its frame was presented one refresh later,
                // with that later frame's timestamp.
                submitPresentationFeedbackForOutput(output);
                const quint32 sequenceBefore = output->handle()->commit_seq;
                const bool commitOk = i.first->commit(i.second);
                WVulkanTrace::outputCommitted(q, output->handle(), sequenceBefore, commitOk);
                if (Q_LIKELY(commitOk)) {
                    // Make sure the output is still valid after commit
                    if (Q_LIKELY(needsFrameOutput)) {
                        Q_ASSERT(output->handle() == needsFrameOutput);
                        if (committedOutputs.isEmpty())
                            committedOutputs.append(output);
                    } else if (!committedOutputs.contains(output)) {
                        committedOutputs.append(output);
                    }
                }
            } else {
                clearPresentationFeedbackForOutput(output);
            }

            if (i.second && i.second->currentBuffer()) {
                i.second->endRender();
            }

            i.first->resetState();
        }
    } else {
        // Vulkan only: nothing is committed this frame, but every
        // BufferRenderer that acquired a buffer must still hand it back. The
        // swapchain keeps the wl_buffer alive, and WBufferRenderer::beginRender()
        // asserts that no previous render is still in flight, so without this
        // the locked buffer and the renderer state leaked into the next frame.
        // The GLES2 / software paths keep their original behaviour here.
        if (isVulkan) {
            for (auto i : std::as_const(needsCommit)) {
                if (i.second && i.second->currentBuffer())
                    i.second->endRender();
                if (i.first)
                    i.first->resetState();
            }
        }
        clearPresentationFeedback();
    }

    if (vulkanFrameCompleted) {
        // Run retirement only after output commit/reset has transferred or
        // dropped every buffer reference, so imported QRhi wrappers are
        // destroyed before their wlroots textures and buffer locks are
        // released. On Qt <6.12 this destroys immediately (endFrame waited);
        // on 6.12 it detaches the QRhi wrappers and defers the wlroots-side
        // release to the slot retirement queue.
        cleanupRetiredRenderResources(false);
        // The per-frame alias lists are CPU-only recording state. Their
        // barriers are already in the submitted command buffers, so dropping
        // them now is safe even when the GPU is still executing the frame.
        WRenderHelper::resetVulkanFrameAliasLists(m_renderer);
    }
    finishFrame(committedOutputs);
    if (vulkanFrameCompleted)
        runAndClearJobs(&afterSwapJobs);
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

#if defined(ENABLE_VULKAN_RENDER) && QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
    // Keep the QRhi pipeline cache between compositor runs. Qt stores it in
    // the application cache directory and validates the QRhi/backend/driver/
    // device/UUID header before feeding it to the Vulkan driver, so a stale
    // cache after a Qt or driver update is ignored. Set this before
    // initRCWithRhi() creates the QRhi. The GLES2 backend and Qt 6.8 keep
    // their previous configuration untouched.
    if (QQuickWindow::graphicsApi() == QSGRendererInterface::Vulkan) {
        QQuickGraphicsConfiguration graphicsConfig = graphicsConfiguration();
        graphicsConfig.setAutomaticPipelineCache(true);
        setGraphicsConfiguration(graphicsConfig);
    }
#endif

    qGuiApp->installEventFilter(this);
}

WOutputRenderWindow::~WOutputRenderWindow()
{
    WVulkanTrace::windowDestroyed(this);
    Q_D(WOutputRenderWindow);
    // Drop frame/needs_frame listeners while outputs are still usable;
    // ~WListenerOwner teardowns cross-object groups automatically.
    d->listenerOwner.reset();
    qGuiApp->removeEventFilter(this);

    renderControl()->disconnect(this);
#if defined(ENABLE_VULKAN_RENDER) && QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    // Move every already-retired BufferData/swapchain into the slot queue
    // before the scene graph starts tearing down its QRhi objects.
    d->cleanupRetiredRenderResources(true);
#endif
    renderControl()->invalidate();
#if defined(ENABLE_VULKAN_RENDER) && QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    // invalidate() queued the scene graph's QRhi releases. Wait the device and
    // let QRhi force-execute them before the render control destroys the QRhi,
    // then release every wlroots image/buffer kept by the frame retirement
    // queue.
    if (auto *rhi = renderControl()->rhi())
        WRenderHelper::finishVulkanRetirements(rhi);
#endif
    delete renderControl();
#if defined(ENABLE_VULKAN_RENDER) && QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    // finishVulkanRetirements() parks cleanups when QRhi is inside its own
    // runCleanup(); once the render control released the QRhi, the native
    // image views are gone and the wlroots-side releases are safe.
    WRenderHelper::flushDeferredVulkanCleanups();
#endif
}

QQuickRenderControl *WOutputRenderWindow::renderControl() const
{
    auto wd = QQuickWindowPrivate::get(this);
    return wd->renderControl;
}

void WOutputRenderWindow::attach(WOutputViewport *output)
{
    Q_D(WOutputRenderWindow);

    if (output->objectName() == PRIVATE_WOutputViewport)
        return;

    Q_ASSERT(output->output());
    const bool containsOutput = d->containsOutput(output->output());
    auto newOutput = new OutputHelper(output, this, true);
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
        // Only render the output whose frame event fired. Explicit render()
        // calls still scan all outputs.
        woutput->listeners(owner)->add(&wlrOut->events.frame, this, [d, wlrOut] {
            d->doRender(wlrOut, d->outputs, false, true);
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
    if (output->objectName() == PRIVATE_WOutputViewport)
        return;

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
        if (auto *woutput = output->output(); woutput && !d->containsOutput(woutput))
            woutput->removeListeners(d->listenerOwner.get());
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
        outputHelper->scheduleFrame();

    connect(layer, &WOutputLayer::flagsChanged,
            outputHelper, &WOutputHelper::scheduleFrame);
    connect(layer, &WOutputLayer::colorLoadPolicyChanged,
            outputHelper, &WOutputHelper::scheduleFrame);
    connect(layer, &WOutputLayer::zChanged,
            outputHelper, &WOutputHelper::scheduleFrame);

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
    outputHelper->scheduleFrame();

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

void WOutputRenderWindow::setPresentation(WPresentation *presentation)
{
    Q_D(WOutputRenderWindow);
    d->m_presentation = presentation;
    if (!presentation)
        d->clearPresentationFeedback();
}

void WOutputRenderWindow::markSurfaceTexturedForPresentation(WSurface *surface)
{
    Q_D(WOutputRenderWindow);
    d->markSurfaceTexturedForPresentation(surface);
}

bool WOutputRenderWindow::tryMoveHardwareCursor(WOutput *output, QQuickItem *cursorItem)
{
    Q_D(WOutputRenderWindow);
    if (!output || !cursorItem)
        return false;

    auto *quickCursor = qobject_cast<WQuickCursor *>(cursorItem);
    if (!quickCursor)
        return false;

    for (auto *helper : std::as_const(d->outputs)) {
        if (helper && helper->outputViewport()
            && helper->outputViewport()->output() == output)
            return helper->moveHardwareCursorForPosition(quickCursor);
    }

    return false;
}

bool WOutputRenderWindow::prepareTextureSamplingForRenderPass(wlr_buffer *currentBuffer,
                                                              const QVector<WSGTextureProvider *> &activeProviders,
                                                              const char *purpose,
                                                              int sourceIndex,
                                                              QVector<wlr_texture *> *preparedTextures)
{
    Q_D(WOutputRenderWindow);
    return d->prepareTextureSamplingForRenderPass(currentBuffer,
                                                  activeProviders,
                                                  purpose,
                                                  sourceIndex,
                                                  preparedTextures);
}

bool WOutputRenderWindow::prepareTextureForCurrentRenderPass(wlr_texture *texture,
                                                             wlr_buffer *sampledBuffer,
                                                             const char *purpose)
{
    Q_D(WOutputRenderWindow);
    return d->prepareTextureForCurrentRenderPass(texture, sampledBuffer, purpose);
}

bool WOutputRenderWindow::finishTextureSamplingForRenderPass(const QVector<wlr_texture *> &preparedTextures,
                                                             const char *purpose,
                                                             int sourceIndex)
{
    Q_D(WOutputRenderWindow);
    return d->finishTextureSamplingForRenderPass(preparedTextures, purpose, sourceIndex);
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

void WOutputRenderWindow::render()
{
    Q_D(WOutputRenderWindow);
    d->doRender(nullptr, d->outputs, false, true);
}

void WOutputRenderWindow::render(WOutputViewport *output, bool doCommit)
{
    Q_D(WOutputRenderWindow);
    int index = d->indexOfOutputHelper(output);
    Q_ASSERT(index >= 0);

    d->doRender(nullptr, {d->outputs.at(index)}, true, doCommit);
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
