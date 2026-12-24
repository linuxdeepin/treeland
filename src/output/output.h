// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include "surface/surfacecontainer.h"
#include "backlight.h"

#include <wglobal.h>
#include <woutput.h>
#include <woutputhelper.h>
#include <woutputviewport.h>

#include <QJSValue>
#include <QMargins>
#include <QObject>
#include <QQmlComponent>
#include <QSet>
#include <QString>

#include <optional>

Q_MOC_INCLUDE(<woutputitem.h>)
Q_MOC_INCLUDE("outputconfig.hpp")

struct wlr_output;

WAYLIB_SERVER_BEGIN_NAMESPACE
class WOutput;
class WOutputItem;
class WOutputViewport;
class WOutputLayout;
class WOutputLayer;
class WQuickTextureProxy;
class WSeat;
WAYLIB_SERVER_END_NAMESPACE

WAYLIB_SERVER_USE_NAMESPACE

class SurfaceWrapper;
class OutputConfig;
class RootSurfaceContainer;

class Output : public SurfaceListModel
{
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(QMargins exclusiveZone READ exclusiveZone NOTIFY exclusiveZoneChanged FINAL)
    Q_PROPERTY(QRectF validRect READ validRect NOTIFY exclusiveZoneChanged FINAL)
    Q_PROPERTY(WOutputItem* outputItem MEMBER m_item CONSTANT)
    Q_PROPERTY(SurfaceListModel* minimizedSurfaces READ minimizedSurfaces NOTIFY minimizedSurfacesChanged FINAL)
    Q_PROPERTY(WOutputViewport* screenViewport MEMBER m_outputViewport CONSTANT)
    Q_PROPERTY(OutputConfig* config READ config NOTIFY configChanged FINAL)
    Q_PROPERTY(bool source READ isSource CONSTANT FINAL)

public:
    enum class Type
    {
        Source,
        Mirror
    };

    enum class ArrangeReason
    {
        InitialPlacement,
        SurfaceGeometryChanged,
        ExclusiveZoneChanged,
        LayerSurfaceRemoved,
        OutputGeometryChanged,
    };

    // Result of an Output::setOutputColor() apply, reported to the optional
    // result callback. Lets the caller distinguish a hardware capability gap
    // (unsupported) from a transient failure (failed).
    enum class CommitColorResult
    {
        Success,     // settings were applied
        Unsupported, // hardware cannot apply the requested adjustment
                     // (e.g. no gamma LUT when changing color temperature)
        Failed,      // the commit could not be applied for a transient or
                     // unknown reason; settings remain unchanged
    };

    static Output *create(WOutput *output, QQmlEngine *engine, QObject *parent = nullptr);
    static Output *createCopy(WOutput *output,
                              Output *proxy,
                              QQmlEngine *engine,
                              QObject *parent = nullptr);
    static QString getOutputId(wlr_output *output);
    QString getOutputId();

    explicit Output(WOutput *output, QObject *parent = nullptr);
    // Bind the QML item created for this output. Called once, right after the
    // item exists and before anything else touches the output.
    void setOutputItem(WOutputItem *item);
    ~Output() override;

    bool isSource() const;

    // The two states this class publishes about the output it wraps. They are
    // kept apart on purpose: DPMS and single-output display both switch the
    // native output off, but only the latter takes the output out of the desktop.
    //
    //  isActive(): treeland considers this output part of the desktop. It is in
    //              the layout, publishes a wl_output and takes part in workspace
    //              geometry and copy-mode groups. Only OutputManager drives it,
    //              through activate()/deactivate().
    //  isEnabled(): plain forward of the native wlr_output enabled flag, never
    //              cached, so it cannot drift from the hardware.
    //  isLit(): isEnabled() and at least one frame has been committed since the
    //           output was last enabled. Enabling the panel alone does not make
    //           it show anything: until the first frame lands it is still dark,
    //           so input must not be treated as going to a visible screen yet.
    //
    // Invariants:
    //  - both are false once output() is null (see invalidate());
    //  - !isActive() implies !isEnabled();
    //  - isActive() && !isEnabled() is exactly "switched off by DPMS", the one
    //    state that must not be read as "disabled by the user".
    bool isActive() const;
    bool isEnabled() const;
    bool isLit() const;

    // Bring the output into the desktop (active, powered on when the backend left
    // it off) or take it out of the desktop and power it off. Named instead of
    // setActive(bool) so a call site says which direction it means. The policy of
    // when to call them lives in OutputManager; outside of it they exist for the
    // code that has to bring a known-off output up (the startup tests).
    void activate();
    void deactivate();

    // Power-only transition: commits the native enable flag and nothing else.
    // The single entry point for DPMS, because DPMS is a power operation and must
    // never move the output in or out of the desktop. isActive() is untouched, so
    // an output switched off this way stays in the layout, keeps its wl_output and
    // is simply dark: isActive() && !isEnabled() is exactly that state.
    // No-op when the flag already has the requested value; false on commit failure.
    bool setPoweredOn(bool on);

    void addSurface(SurfaceWrapper *surface) override;
    void removeSurface(SurfaceWrapper *surface) override;

    WOutput *output() const;
    WOutputItem *outputItem() const;

    // Detaches every surface that still owns this output, after which output()
    // returns null. Called from ~Output() and from WOutput::beforeDestroy() (for a
    // wrapper that outlives its native output).
    void invalidate();

    void onBufferCommitted();
    void onEnabledChanged();

    SurfaceListModel *minimizedSurfaces() const;
    QMargins exclusiveZone() const;
    QRectF rect() const;
    QRectF geometry() const;
    QRectF validRect() const;
    QRectF validGeometry() const;
    QRectF tileGeometry(SurfaceWrapper::TileMode mode, SurfaceWrapper *surface = nullptr) const;
    WOutputViewport *screenViewport() const;
    void updatePositionFromLayout();
    void applyOutputColorConfig();
    QQuickItem *debugMenuBar() const;

    static double calcPreferredScale(double widthPx,
                                     double heightPx,
                                     double widthMm,
                                     double heightMm);
    qreal preferredScaleFactor(const QSize &pixelSize) const;
    // Sync the QML item and viewport to this geometry. Does not touch
    // wlr_output_state. Viewport size is the unrotated mode. Item size is the
    // logical size after transform and scale.
    void applyGeometry(const QSize &modePixels, WOutput::Transform transform, qreal scale);
    // Request a rotation of this output. The output QML registers a handler
    // (rotationOutputHandler) that animates the viewport and commits the
    // transform at its halfway point; without a handler the rotation is
    // applied immediately.
    Q_INVOKABLE void rotationOutput(WOutput::Transform transform);
    // QML only: called by the rotation animation at its halfway point. C++
    // callers must use rotationOutput() instead, so the visual and the state
    // stay in sync. (QML cannot invoke a private Q_INVOKABLE.)
    Q_INVOKABLE bool setTransform(WOutput::Transform transform);
    Q_PROPERTY(QJSValue rotationOutputHandler READ rotationOutputHandler
                   WRITE setRotationOutputHandler NOTIFY rotationOutputHandlerChanged)
    QJSValue rotationOutputHandler() const;
    void setRotationOutputHandler(const QJSValue &handler);
    // Resync item/viewport from the pending output state, falling back to the
    // committed mode/orientation/scale for fields that are not staged.
    // rotateViewport is false only for the animated rotation, which owns the
    // viewport rotation itself and commits at its halfway point.
    void applyPendingGeometry(bool rotateViewport = true);
    bool setExtraState(WOutputHelper::ExtraState state);
    WOutputHelper::ExtraState extraState() const;

    OutputConfig* config() const;
    QString uuid() const;
    Output *proxyOutput() const;

    void adjustToOutputBounds(QPointF &pos,
                              const QRectF &normalGeo,
                              const QRectF &outputRect) const;

Q_SIGNALS:
    void activeChanged();
    void rotationOutputHandlerChanged();
    void configChanged();
    void exclusiveZoneChanged();
    void minimizedSurfacesChanged();
    void moveResizeFinised();
    void brightnessChanged();
    void colorTemperatureChanged();

public Q_SLOTS:
    void updateOutputHardwareLayers();
    void setOutputColor(qreal brightness,
                        uint32_t colorTemperature,
                        std::function<void(CommitColorResult)> resultCallback = nullptr);

private:
    friend class SurfaceWrapper;
    friend class SessionOutput;
    // Only the manager owns the desktop policy of an output, so it is the only
    // one allowed to take the state-only transition below.
    friend class OutputManager;
    // validGeometryForSurface(): moving surfaces to this output has to record the
    // same work area the arrange that follows will compare against.
    friend class RootSurfaceContainer;

    // State-only transition, for the paths whose hardware commit lands later (a
    // wlr-output-management apply answers its client in handleOutputCommit()).
    // Private on purpose: a second writer of the desktop state would desync it.
    void setActive(bool active);

    QMargins compositorExclusiveZone() const;
    QRectF validGeometryForSurface(SurfaceWrapper *surface) const;
    // Layer surfaces react to their own layer properties and to the exclusive
    // zone; this pass also arranges the non-layer surfaces for
    // ArrangeReason::ExclusiveZoneChanged, because a changed zone moves the work
    // area they are clamped into.
    void arrangeLayerSurfaces();
    // outputGeometryChanged tells that the work area the restore rects are
    // expressed in moved (see Placement::shouldMigrateRestoreRects()), so this
    // pass has to migrate them instead of only re-clamping. It is a parameter and
    // not output state: the arrange runs this function twice per geometry change
    // (once for the exclusive zone, once for everything else) and both passes
    // have to look at the same answer.
    void arrangeNonLayerSurface(SurfaceWrapper *surface,
                                ArrangeReason reason,
                                bool outputGeometryChanged = false);
    // Single entry point for the placement policy of a non-layer surface: place
    // it on its first placement, only clamp it on later geometry changes.
    void layoutSurface(SurfaceWrapper *surface, ArrangeReason reason);
    void handleSurfaceSizeChanged();
    void handleSurfaceContainerReady();
    void arrangePopupSurface(SurfaceWrapper *surface);
    void arrangeNonLayerSurfaces(ArrangeReason reason, bool outputGeometryChanged = false);
    // Whether the work area the surfaces' restore rects are expressed in moved
    // since the last arrangeAllSurfaces(), i.e. whether that arrange has to migrate
    // them instead of only re-clamping (see
    // Placement::shouldMigrateRestoreRects()). Derived from the applied
    // mode/transform and from the item geometry, so no change can be left pending
    // in a flag: an arrange that never runs cannot turn a later, unrelated arrange
    // into a work-area change.
    bool outputGeometryChangedSinceLastArrange() const;
    void arrangeAllSurfaces();
    std::pair<WOutputViewport *, QQuickItem *> getOutputItemProperty();
    void placeUnderCursor(SurfaceWrapper *surface);
    void placeClientRequstPos(SurfaceWrapper *surface, QPointF clientRequstPos);
    // windowSize is the size all placement math has to use, normally
    // surface->placementSize(). It is a parameter instead of something these
    // helpers read themselves because the initial placement clamps the size and
    // has to place with the clamped value: surface->resize() only requests a
    // configure, so placementSize() keeps reporting the pre-clamp size until the
    // client commits.
    void placeCentered(SurfaceWrapper *surface, const QSizeF &windowSize);
    void placeSmartCascaded(SurfaceWrapper *surface, const QSizeF &windowSize);
    // Move surface to pos and clamp its titlebar into this output's
    // validGeometry. Single-output placement/arrange only; multi-output drag
    // release must use Placement::recoverVisibility().
    //
    // windowSize is the size pos was computed for, when the caller placed the
    // window for a size the wrapper does not report yet (a migrated restore rect,
    // or a clamp applied while a client resize is still pending); pass it, or the
    // titlebar checks below run against the stale, larger rect and shift the
    // position the caller just bounded. Empty means "use normalGeometry().size()".
    void moveSurfaceWithTitlebarClamp(SurfaceWrapper *surface,
                                      const QPointF &pos,
                                      const QSizeF &windowSize = QSizeF());
    qreal preferredScaleFactor() const;
    // Rotate the QML viewport to match an output transform. The buffer is
    // rotated at scanout, so the viewport carries the opposing rotation.
    void setViewportRotation(WOutput::Transform transform);

    std::optional<QPointF> calculateBasePosition(SurfaceWrapper *surface, const QPointF &dPos) const;
    void unconstrainPopupSurface(SurfaceWrapper *surface);
    void handleLayerShellPopup(SurfaceWrapper *surface, const QRectF &normalGeo);
    void handleRegularPopup(SurfaceWrapper *surface, const QRectF &normalGeo, WOutputItem *targetOutput);
    void clearPopupCache(SurfaceWrapper *surface);

    QJSValue m_rotationOutputHandler;
    Type m_type;
    WOutputItem *m_item = nullptr;
    Output *m_proxy = nullptr;
    QPointer<QQuickItem> m_debugMenuBar;
    WOutputViewport *m_outputViewport = nullptr;

    QMargins m_exclusiveZone;

    QList<WOutputLayer *> m_hardwareLayersOfSourceOutput;

    QMap<SurfaceWrapper*, QPair<QPointF, QRectF>> m_positionCache;
    // Mode and transform of the last applyGeometry() call, i.e. the content
    // mapping that is currently applied or queued.
    QSize m_lastAppliedModePixels;
    WOutput::Transform m_lastAppliedTransform = WOutput::Transform::Normal;
    // The same mapping as it was when the last arrangeAllSurfaces() laid the
    // surfaces out, plus the item geometry that arrange saw. Together they let an
    // arrange tell from its own inputs whether the work area the restore rects are
    // expressed in moved (see Placement::shouldMigrateRestoreRects()), so nothing
    // has to be "consumed" and a change cannot be left pending: a mode/transform
    // change that ends up not resizing the item (e.g. a 180 degree flip) is taken
    // into account by applyGeometry() itself.
    QSize m_arrangedModePixels;
    WOutput::Transform m_arrangedTransform = WOutput::Transform::Normal;
    QRectF m_arrangedItemGeometry;
    // Surfaces that already got their initial placement on this output.
    QSet<SurfaceWrapper *> m_initialPlacementDone;

    std::unique_ptr<Backlight> m_backlight = nullptr;
    OutputConfig *m_config;
    bool m_invalidated = false;
    // Desktop membership, as opposed to the hardware power state that
    // isEnabled() forwards. Diverges from the native flag only while an active
    // output is switched off by DPMS.
    bool m_active = false;
    // True once a buffer frame has been committed while enabled; cleared when
    // the output is disabled. See isLit().
    bool m_frameCommitted = false;
    // Only kept while waiting for a frame: once one lands the signal is
    // disconnected and reconnected when the enabled state changes again.
    QMetaObject::Connection m_bufferCommittedConnection;
    // Values last applied to the hardware, as opposed to config() which holds
    // the persisted value that still has to be restored on start and hotplug.
    // The negative / zero defaults mean "never applied".
    qreal m_appliedBrightness = -1;
    uint32_t m_appliedColorTemperature = 0;
};

Q_DECLARE_OPAQUE_POINTER(WAYLIB_SERVER_NAMESPACE::WOutputItem *)
