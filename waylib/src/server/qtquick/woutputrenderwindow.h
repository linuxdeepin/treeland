// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QColor>
#include <wglobal.h>
#include <woutput.h>

#include <QQuickWindow>
#include <QQmlParserStatus>
#include <QHash>

Q_MOC_INCLUDE(<wquickoutputlayout.h>)

WAYLIB_SERVER_BEGIN_NAMESPACE

class WOutputViewport;
class WOutputLayer;
class WBufferRenderer;
class WOutputHelper;
class WOutputRenderWindowPrivate;

// State of one output at the commit that puts it on screen. Handed to a
// WOutputRenderJob so a handler reads what actually reached the output, without
// walking the scene or asking the window for it afterwards.
struct WAYLIB_SERVER_EXPORT WOutputCommitInfo
{
    WOutputViewport *output = nullptr;
    // The renderer whose buffer reached the screen: the primary buffer renderer,
    // or the shadow renderer that composited the layers onto it.
    WBufferRenderer *buffer = nullptr;
    // This output's layers, bottom to top.
    QList<WOutputLayer *> layers;
    // The renderer that produced each layer's own buffer; it keeps the last
    // buffer that layer rendered. A layer that has not rendered yet is absent.
    QHash<WOutputLayer *, WBufferRenderer *> layerBuffers;
};

// Runs on every committed frame of every output, in the stage it was created
// with. Unlike QQuickWindow::scheduleRenderJob a job stays registered until it is
// removed: a handler that mirrors what went on screen has to keep up with every
// frame, not just the next one. The window holds the pointer only while it is
// registered, so a job can be destroyed at any time.
class WAYLIB_SERVER_EXPORT WOutputRenderJob : public QObject
{
    Q_OBJECT

public:
    enum Stage {
        BeforeCommit, // the buffer is about to be committed
        AfterCommit,  // the commit succeeded and the buffer is on screen
    };
    Q_ENUM(Stage)

    explicit WOutputRenderJob(Stage stage, QObject *parent = nullptr);
    ~WOutputRenderJob() override;

    Stage stage() const;
    virtual void run(const WOutputCommitInfo &info) = 0;

private:
    Stage m_stage;
};

class WAYLIB_SERVER_EXPORT WOutputRenderWindow : public QQuickWindow, public QQmlParserStatus
{
    Q_OBJECT
    Q_DECLARE_PRIVATE(WOutputRenderWindow)
    Q_PROPERTY(qreal width READ width WRITE setWidth NOTIFY widthChanged)
    Q_PROPERTY(qreal height READ height WRITE setHeight NOTIFY heightChanged)
    Q_PROPERTY(bool disableLayers READ disableLayers WRITE setDisableLayers NOTIFY disableLayersChanged FINAL)
    Q_PROPERTY(DamageVisual damageVisual READ damageVisual WRITE setDamageVisual NOTIFY damageVisualChanged FINAL)
    QML_NAMED_ELEMENT(OutputRenderWindow)
    Q_INTERFACES(QQmlParserStatus)

public:
    enum class DamageVisual {
        Off,
        Highlight,
    };
    Q_ENUM(DamageVisual)

    explicit WOutputRenderWindow(QObject *parent = nullptr);
    ~WOutputRenderWindow();

    QQuickRenderControl *renderControl() const;

    // Process-wide damage-tracking switch (treeland's DConfig). Off restores
    // the full-redraw behaviour the renderer had before damage tracking
    // existed. Each renderer picks the value up on its next settle, i.e. the
    // next rendered frame; no frame is scheduled from here.
    static void setDamageTrackingEnabled(bool enabled);
    static bool damageTrackingEnabled();

    void attach(WOutputViewport *output);
    void detach(WOutputViewport *output);

    void attach(WOutputLayer *layer, WOutputViewport *output);
    void attach(WOutputLayer *layer, WOutputViewport *output,
                WOutputViewport *mapFrom, QQuickItem *mapTo);
    void detach(WOutputLayer *layer, WOutputViewport *output);

    WOutputHelper *getOutputHelper(WOutputViewport *output) const;

    // Debug: dump every backdrop blitter's cached texture and the framebuffer
    // region it was copied from into `dir` (PNG plus nodes.jsonl). Runs as an
    // AfterRenderingStage render job, so the files only appear after the next
    // render.
    // When @p rootItem is set, only blitters whose item lies inside it are
    // dumped.
    void requestBufferNodeDump(const QString &dir, QQuickItem *rootItem = nullptr);

    // Registers @p job to run on every committed frame of every output, in the
    // stage it was created with. Keep it registered while the state has to be
    // tracked; the window does not take ownership.
    void addRenderJob(WOutputRenderJob *job);
    void removeRenderJob(WOutputRenderJob *job);

    void init(wlr_renderer *renderer, wlr_allocator *allocator);
    wlr_renderer *renderer() const;
    wlr_allocator *allocator() const;

    qreal width() const;
    qreal height() const;
    WBufferRenderer *currentRenderer() const;
    bool inRendering() const;

    void setRenderEnabled(bool enabled);

    static QList<QPointer<QQuickItem>> paintOrderItemList(QQuickItem *root, std::function<bool(QQuickItem*)> filter);

    bool disableLayers() const;
    void setDisableLayers(bool newDisableLayers);
    DamageVisual damageVisual() const;
    void setDamageVisual(DamageVisual visual);

    // Process-wide damage-highlight overlay appearance (treeland-debug sets
    // it at runtime). The overlay reads these on its next sync, so a change
    // applies to the next rendered frame without forcing one.
    static QColor damageHighlightColor();
    static void setDamageHighlightColor(const QColor &color);
    static QColor damageHighlightOutlineColor();
    static void setDamageHighlightOutlineColor(const QColor &color);
    static int damageHighlightFadeMs();
    static void setDamageHighlightFadeMs(int ms);

public Q_SLOTS:
    void render(WOutputViewport *output, bool doCommit);
    void update(WOutputViewport *output);
    void scheduleFrame(WOutputViewport *output);
    void setWidth(qreal arg);
    void setHeight(qreal arg);
    void markItemClipRectDirty(QQuickItem *item);

Q_SIGNALS:
    void widthChanged();
    void heightChanged();
    void outputViewportInitialized(WAYLIB_SERVER_NAMESPACE::WOutputViewport *output);
    void initialized();
    void disableLayersChanged();
    void damageVisualChanged();
    void renderEnd(QList<QPointer<WOutput>> committedOutputs);
    void effectiveDevicePixelRatioChanged(qreal scale);

private:
    void classBegin() override;
    void componentComplete() override;

    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

    friend class WOutputViewport;
    QList<WOutputLayer*> layers(const WOutputViewport *output) const;
    QList<WOutputLayer*> hardwareLayers(const WOutputViewport *output) const;

    W_PRIVATE_SLOT(void requestInspectScene())
};

WAYLIB_SERVER_END_NAMESPACE
