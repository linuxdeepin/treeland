// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include "dconfig/effectlevel.h"
#include "framegeometry.h"
#include "core/stackingorder.h"

#include <wlr_fwd.h>
#include <wpointer.h>
#include <wsurfaceitem.h>
#include <wtoplevelsurface.h>

#include <QColor>
#include <QLatin1StringView>
#include <QList>
#include <QPointer>
#include <QQuickItem>
#include <QString>
#include <QVariant>

#include <memory>
#include <optional>

Q_MOC_INCLUDE(<woutput.h>)
Q_MOC_INCLUDE(<output / output.h>)

WAYLIB_SERVER_USE_NAMESPACE

WAYLIB_SERVER_BEGIN_NAMESPACE
class WSeat;
class WSocket;
WAYLIB_SERVER_END_NAMESPACE

class QmlEngine;
class Output;
class Session;
class DesktopEnvironment;
Q_MOC_INCLUDE("desktop/desktopenvironment.h")
Q_MOC_INCLUDE("session/session.h")

class RootSurfaceContainer;
class SurfaceWindowTransition;
class WindowTransitionTarget;
class SurfaceWrapper : public QQuickItem
{
    friend class WaylandServer;
    friend class FocusController;
    friend class ShowDesktop;
    friend class SurfaceProtocolController;
    friend class SurfaceProxy;
    friend class ShellHandler;
    friend class SessionPrelaunch;
    friend class SessionScene;
    friend class SurfacePolicyCoordinator;
    friend class LockScreen;
    friend class SurfaceWindowTransition;
    friend class RootSurfaceContainer;
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("SurfaceWrapper objects are created by c++")
    Q_PROPERTY(Type type READ type NOTIFY typeChanged)
    Q_PROPERTY(bool renderingEnabled READ renderingEnabled NOTIFY renderingEnabledChanged FINAL)
    Q_PROPERTY(QString appId READ appId NOTIFY appIdChanged)
    // make to read only
    Q_PROPERTY(qreal implicitWidth READ implicitWidth NOTIFY implicitWidthChanged FINAL)
    Q_PROPERTY(qreal implicitHeight READ implicitHeight NOTIFY implicitHeightChanged FINAL)
    Q_PROPERTY(WAYLIB_SERVER_NAMESPACE::WSurface* surface READ surface CONSTANT)
    Q_PROPERTY(WAYLIB_SERVER_NAMESPACE::WToplevelSurface* shellSurface READ shellSurface CONSTANT)
    Q_PROPERTY(WAYLIB_SERVER_NAMESPACE::WSurfaceItem* surfaceItem READ surfaceItem NOTIFY surfaceItemCreated)
    Q_PROPERTY(QQuickItem* prelaunchSplash READ prelaunchSplash NOTIFY prelaunchSplashChanged)
    // AM-provided app icon, kept alive for the whole window lifetime.
    Q_PROPERTY(QVariant appIcon READ appIcon CONSTANT)
    Q_PROPERTY(QRectF boundingRect READ boundingRect NOTIFY boundingRectChanged)
    Q_PROPERTY(QRectF geometry READ geometry NOTIFY geometryChanged FINAL)
    Q_PROPERTY(QRectF normalGeometry READ normalGeometry NOTIFY normalGeometryChanged FINAL)
    Q_PROPERTY(QRectF maximizedGeometry READ maximizedGeometry NOTIFY maximizedGeometryChanged FINAL)
    Q_PROPERTY(QRectF fullscreenGeometry READ fullscreenGeometry NOTIFY fullscreenGeometryChanged FINAL)
    Q_PROPERTY(QRectF tilingGeometry READ tilingGeometry NOTIFY tilingGeometryChanged FINAL)
    Q_PROPERTY(Output* ownsOutput READ ownsOutput NOTIFY ownsOutputChanged FINAL)
    Q_PROPERTY(bool positionAutomatic READ positionAutomatic NOTIFY positionAutomaticChanged FINAL)
    Q_PROPERTY(State previousSurfaceState READ previousSurfaceState NOTIFY previousSurfaceStateChanged FINAL)
    Q_PROPERTY(State surfaceState READ surfaceState NOTIFY surfaceStateChanged BINDABLE bindableSurfaceState FINAL)
    Q_PROPERTY(qreal radius READ radius NOTIFY radiusChanged FINAL)
    Q_PROPERTY(FrameGeometry frameGeometry READ frameGeometry NOTIFY frameGeometryChanged FINAL)
    Q_PROPERTY(FrameGeometry presentationFrameGeometry READ presentationFrameGeometry NOTIFY presentationFrameGeometryChanged FINAL)
    Q_PROPERTY(QQuickItem* frameItem READ frameItem NOTIFY frameGeometryChanged FINAL)
    Q_PROPERTY(qreal shadowBlurRadius READ shadowBlurRadius NOTIFY shadowChanged FINAL)
    Q_PROPERTY(qreal shadowOffsetX READ shadowOffsetX NOTIFY shadowChanged FINAL)
    Q_PROPERTY(qreal shadowOffsetY READ shadowOffsetY NOTIFY shadowChanged FINAL)
    Q_PROPERTY(QColor shadowColor READ shadowColor NOTIFY shadowChanged FINAL)
    Q_PROPERTY(bool shadowVisible READ shadowVisible NOTIFY shadowChanged FINAL)
    Q_PROPERTY(qreal borderWidth READ borderWidth NOTIFY borderChanged FINAL)
    Q_PROPERTY(QColor borderColor READ borderColor NOTIFY borderChanged FINAL)
    Q_PROPERTY(bool borderVisible READ borderVisible NOTIFY borderChanged FINAL)
    Q_PROPERTY(DesktopEnvironment *desktop READ desktop NOTIFY desktopChanged FINAL)
    Q_PROPERTY(QQuickItem* titleBar READ titleBar NOTIFY noTitleBarChanged FINAL)
    Q_PROPERTY(QQuickItem* decoration READ decoration NOTIFY noDecorationChanged FINAL)
    Q_PROPERTY(bool visibleDecoration READ visibleDecoration NOTIFY visibleDecorationChanged FINAL)
    Q_PROPERTY(bool clipInOutput READ clipInOutput NOTIFY clipInOutputChanged FINAL)
    Q_PROPERTY(bool noTitleBar READ noTitleBar NOTIFY noTitleBarChanged FINAL)
    Q_PROPERTY(bool noCornerRadius READ noCornerRadius NOTIFY noCornerRadiusChanged FINAL)
    Q_PROPERTY(int workspaceId READ workspaceId NOTIFY workspaceIdChanged FINAL)
    Q_PROPERTY(bool alwaysOnTop READ alwaysOnTop WRITE setAlwaysOnTop NOTIFY alwaysOnTopChanged FINAL)
    Q_PROPERTY(bool showOnAllWorkspace READ showOnAllWorkspace NOTIFY showOnAllWorkspaceChanged FINAL)
    Q_PROPERTY(bool skipSwitcher READ skipSwitcher NOTIFY skipSwitcherChanged FINAL)
    Q_PROPERTY(bool skipDockPreView READ skipDockPreView NOTIFY skipDockPreViewChanged FINAL)
    Q_PROPERTY(bool skipMutiTaskView READ skipMutiTaskView NOTIFY skipMutiTaskViewChanged FINAL)
    Q_PROPERTY(bool isDDEShellSurface READ isDDEShellSurface NOTIFY isDDEShellSurfaceChanged FINAL)
    Q_PROPERTY(SurfaceWrapper::SurfaceRole surfaceRole READ surfaceRole NOTIFY surfaceRoleChanged FINAL)
    Q_PROPERTY(bool blur READ blur NOTIFY blurChanged FINAL)
    Q_PROPERTY(bool isWindowAnimationRunning READ isWindowAnimationRunning NOTIFY windowAnimationRunningChanged FINAL)
    Q_PROPERTY(bool coverEnabled READ coverEnabled NOTIFY coverEnabledChanged FINAL)
    Q_PROPERTY(bool acceptKeyboardFocus READ acceptKeyboardFocus FINAL)
    Q_PROPERTY(bool isActivated READ isActivated NOTIFY isActivatedChanged FINAL)
    Q_PROPERTY(bool isIMCandidatePanel READ isIMCandidatePanel NOTIFY isIMCandidatePanelChanged FINAL)
    Q_PROPERTY(bool isSnapMask READ isSnapMask NOTIFY snapMaskChanged FINAL)
    Q_PROPERTY(bool isCaptureMask READ isCaptureMask NOTIFY captureMaskChanged FINAL)
    Q_PROPERTY(bool isResizable READ isResizable NOTIFY resizableChanged FINAL)
    Q_PROPERTY(bool isMaximizable READ isMaximizable NOTIFY maximizableChanged FINAL)
    Q_PROPERTY(bool modal READ modal NOTIFY modalChanged FINAL)
    Q_PROPERTY(bool minimized READ isMinimized NOTIFY minimizedChanged FINAL)

public:
    enum class Type
    {
        XdgToplevel,
        XdgPopup,
        XWayland,
        Layer,
        InputPopup,
        LockScreen,
        SplashScreen, // Used for pre-launch splash screen
    };
    Q_ENUM(Type)

    enum class State
    {
        Normal,
        Maximized,
        Fullscreen,
        Tiling,
    };
    Q_ENUM(State)

    // Quick-tile direction; None means "no tiling" (i.e. Normal state).
    enum class TileMode
    {
        None,
        Left,
        Right,
        Maximize,
        TopLeft,
        TopRight,
        BottomLeft,
        BottomRight,
    };
    Q_ENUM(TileMode)

    enum class ActiveControlState : quint16
    {
        MappedOrSplash = 1 << 0,
        UnMinimized = 1 << 1,
        Initialized = 1 << 2, // when not initialized, we can't stackToLast
        HasActivateCapability = 1 << 3,  // shellSurface supports Activate capability
        Full = ((1 << 4) - 1),
    };
    Q_ENUM(ActiveControlState);
    Q_DECLARE_FLAGS(ActiveControlStates, ActiveControlState)

    enum class FocusControlState : quint16
    {
        Mapped = 1 << 0,
        UnMinimized = 1 << 1,
        AcceptKeyboardFocus = 1 << 2, // set by treeland-dde-shell
        HasFocusCapability = 1 << 3,  // shellSurface supports Focus capability
        Full = ((1 << 4) - 1),
    };
    Q_ENUM(FocusControlState);
    Q_DECLARE_FLAGS(FocusControlStates, FocusControlState)

    enum class SurfaceRole
    {
        Normal = 0,
        Overlay = 1,
        AlwaysOnTop = 2,
        PrivilegedOverlay, // Privileged overlay, exempt from lock-screen hiding
    };
    Q_ENUM(SurfaceRole)

    explicit SurfaceWrapper(QmlEngine *qmlEngine,
                            WToplevelSurface *shellSurface,
                            Type type,
                            const QString &appId = QString(),
                            QQuickItem *parent = nullptr);

    // For proxy surface
    explicit SurfaceWrapper(SurfaceWrapper *original, QQuickItem *parent = nullptr);

    // Constructor for pre-launch splash; allows passing an initial window size to stabilize UI
    // early
    explicit SurfaceWrapper(QmlEngine *qmlEngine,
                            QQuickItem *parent,
                            const QSize &initialSize,
                            const QString &appId,
                            wlr_buffer *iconBuffer = nullptr,
                            const QColor &backgroundColor = QColor("#ffffff"));

    void setFocus(bool focus, Qt::FocusReason reason);

    WSurface *surface() const;
    WToplevelSurface *shellSurface() const;
    WSurfaceItem *surfaceItem() const;
    QQuickItem *prelaunchSplash() const;
    QVariant appIcon() const;
    QString appId() const;
    bool resize(const QSizeF &size, bool tryExec = false);
    void close();

    QRectF titlebarGeometry() const;
    QRectF boundingRect() const override;

    Type type() const;
    SurfaceWrapper *parentSurface() const;

    Output *ownsOutput() const;
    void setOwnsOutput(Output *newOwnsOutput);
    // `recordDiagnostics` is set by RootSurfaceContainer::updateSurfaceOutputs()
    // only: a layer container re-homes its surface straight through this call and
    // the prelaunch splash path applies its outputs through it too, and neither
    // leave must be reported as an output recompute.
    void setOutputs(const QList<WOutput *> &outputs, bool recordDiagnostics = false);
    const QList<WOutput *> &outputs() const;

    // Why this window is on no output at all, exposed by treeland-debug: the
    // last leave caused by a RootSurfaceContainer output recompute, and the last
    // RootSurfaceContainer::updateSurfaceOutputs() call that rebuilt the list.
    // A bool has no "never happened" value: read lastLeaveOutput /
    // updateReason Unknown as "nothing recorded yet" and ignore the rest.
    enum class OutputsUpdateReason {
        Unknown,
        GeometryChanged,
        SurfaceAdded,
        AddOutput,
        EnabledChanged,
    };
    struct OutputsDiagnostics
    {
        QString lastLeaveOutput;
        bool lastLeaveOutputEnabled = false;
        bool lastLeaveEmptiedOutputs = false;
        OutputsUpdateReason updateReason = OutputsUpdateReason::Unknown;
        int updateEnabledOutputs = -1;
        int updateTotalOutputs = -1;
        int updateComputedOutputs = -1;
        bool updateAutomatic = false;
    };
    void noteOutputsUpdate(OutputsUpdateReason reason,
                           int enabledOutputs,
                           int totalOutputs,
                           int computedOutputs);
    const OutputsDiagnostics &outputsDiagnostics() const { return m_outputsDiagnostics; }

    QRectF geometry() const;
    QRectF normalGeometry() const;
    // Work area normalGeometry() is expressed in: the validGeometry() of the
    // output this surface belongs to, recorded by the arrange pass whenever it
    // owns this surface's geometry. Together with the rect this is the whole
    // migration state -- a restore rect only has to be mapped when this area is
    // not the current one, so no arrange pass can migrate the same rect twice.
    // It is recorded by the arrange and never derived from normalGeometry()
    // itself: writing the rect happens inside geometryChange(), and asking the
    // output for its work area from there would create output state from inside
    // a geometry change.
    QRectF normalGeometryArea() const;
    void setNormalGeometryArea(const QRectF &area);
    // Window size every placement calculation should assume. The wrapper
    // geometry lags one commit behind the client, so at the first placement
    // normalGeometry() can still be titlebar-high (e.g. 700x40 for a client that
    // already committed 700x500) while the surface item still reports the real
    // size. Prefer the item's implicit size and fall back to normalGeometry().
    QSizeF placementSize() const;
    void moveNormalGeometryInOutput(const QPointF &position);
    // Migrate the remembered restore rect after the work area it was expressed
    // in moved: output hotplug, or a mode/transform change of its own output. A
    // scale change keeps the logical layout (window sizes stay, as in kwin) and
    // does not migrate.
    // Follows kwin's Window::moveToArea(): the offset from the old area's center
    // is scaled by the ratio of the areas' sizes, and a window that used to fit
    // the old area is fitted into the new one (shrunk when it no longer fits).
    //
    // A Normal window is the restore rect, so it is moved (and resized through
    // the client when needed) right away. For maximized/fullscreen/tiled windows
    // only the hidden normalGeometry() is rewritten: their visible geometry is
    // recomputed by the arrange that follows the topology change, and touching
    // it here would apply the transform twice.
    //
    // The old area is normalGeometryArea() itself (read and written here), so
    // callers only say where the surface should live now: two callers asking for
    // the same change, or a second pass over the same arrange, resolve to
    // std::nullopt instead of mapping the rect twice. Returns the rect that was
    // applied, std::nullopt when the surface is not migratable or its recorded
    // area already is newArea.
    std::optional<QRectF> moveToArea(const QRectF &newArea);
    QPointF alignToPixelGrid(const QPointF &pos) const;

    // Maps a point from this surface's buffer/surface-local coordinate space to
    // the wrapper's coordinate space: applies the surface item's position within
    // the wrapper plus the item's content offset (window geometry + paddings).
    QPointF mapFromSurface(const QPointF &surfacePoint) const;
    QRectF alignGeometryToPixelGrid(const QRectF &geometry) const;
    qreal getOutputDevicePixelRatio(const QPointF &pos) const;

    QRectF maximizedGeometry() const;
    void setMaximizedGeometry(const QRectF &newMaximizedGeometry);

    QRectF fullscreenGeometry() const;
    void setFullscreenGeometry(const QRectF &newFullscreenGeometry);

    QRectF tilingGeometry() const;
    void setTilingGeometry(const QRectF &newTilingGeometry);

    bool positionAutomatic() const;
    void setPositionAutomatic(bool newPositionAutomatic);

    void resetWidth();
    void resetHeight();

    State previousSurfaceState() const;
    State surfaceState() const;
    void setSurfaceState(State newSurfaceState);
    void setSurfaceStateDirectly(State newSurfaceState);
    QBindable<State> bindableSurfaceState();
    bool isNormal() const;
    bool isMaximized() const;
    bool isMinimized() const;
    bool isTiling() const;
    bool isAnimationRunning() const;
    bool isWindowAnimationRunning() const;

    bool supportsTileMode(TileMode mode) const;
    TileMode tileMode() const;
    void applyTileMode(TileMode mode, Output *output);
    // Instantly restore `this` to Normal
    void cancelTileMode();

    quint64 interactiveMoveResizeCount() const;
    void incrementInteractiveMoveResizeCount();
    void restorePlacement(Output *targetOutput,
                          State targetState,
                          TileMode targetTileMode,
                          const QRectF &targetGeometry,
                          const QRectF &targetNormalGeometry,
                          const QRectF &targetNormalArea,
                          const QRectF &targetTilingGeometry,
                          bool allowClearNormalGeometry = false);

    bool cornerRadiusEnabled() const;
    qreal radius() const;
    FrameGeometry frameGeometry() const { return m_frameGeometry; }
    FrameGeometry presentationFrameGeometry() const
    {
        const auto geometry = m_prelaunchFrameGeometry.value_or(m_frameGeometry);
        return cornerRadiusEnabled() ? geometry : FrameGeometry(geometry.rect(), 0);
    }
    QQuickItem *frameItem() const { return m_frameItem; }
    void setRadius(qreal newRadius);

    // Per-window SSD customization (treeland-decoration-unstable-v1).
    // Values equal to the compositor defaults (set by WaylandServer when no
    // per-window override is active) so the rendering picks them up via
    // Decoration.qml without extra conditionals.
    qreal shadowBlurRadius() const;
    qreal shadowOffsetX() const;
    qreal shadowOffsetY() const;
    QColor shadowColor() const;
    bool shadowVisible() const;
    void setShadowValues(qreal blur, qreal offsetX, qreal offsetY, const QColor &color);
    void setShadowVisible(bool visible);

    qreal borderWidth() const;
    QColor borderColor() const;
    bool borderVisible() const;
    void setBorderValues(qreal width, const QColor &color);
    void setBorderVisible(bool visible);

    bool renderingEnabled() const;
    Session *session() const;
    DesktopEnvironment *desktop() const;
    void setSession(Session *session);

    void addSubSurface(SurfaceWrapper *surface);
    void removeSubSurface(SurfaceWrapper *surface);
    const QList<SurfaceWrapper *> &subSurfaces() const;
    bool hasChild(SurfaceWrapper *child) const;

    QQuickItem *titleBar() const;
    QQuickItem *decoration() const;

    bool noDecoration() const;
    bool visibleDecoration() const;
    void setNoDecoration(bool newNoDecoration);

    bool clipInOutput() const;
    void setClipInOutput(bool newClipInOutput);
    QRectF clipRect() const override;

    bool noTitleBar() const;
    void setNoTitleBar(bool newNoTitleBar);

    bool noCornerRadius() const;
    void setNoCornerRadius(bool newNoCornerRadius);

    QRect iconGeometry() const;
    void setIconGeometry(QRect newIconGeometry);

    int workspaceId() const;
    void setWorkspaceId(int newWorkspaceId);
    void setHideByWorkspace(bool hide);
    // Pure visibility flag used to hide non-exempt windows while the lock
    // screen is up. Unlike setHideByLockScreen() it does not touch mapped/
    // focus state, so activation history and unlock focus restore survive.
    void setHiddenByLockScreen(bool hide);
    bool isHiddenByLockScreen() const { return m_hiddenByLockScreen; }
    bool isLockScreenExempt() const;
    // Taskbar hover preview: bypass only the minimized / show-desktop terms in
    // expectedVisible(). Callers must set it explicitly rather than relying on a
    // coordinator refresh: setHideByWorkspace() early-returns on an unchanged
    // value, so a previewed window in the current workspace would never be
    // re-evaluated. Never touches m_minimized or the protocol minimize state, so
    // leaving the preview cannot disturb focus fallback or show-desktop state.
    void setPreviewing(bool previewing);
    bool isPreviewing() const { return m_previewing; }
    // Whether any auxiliary item (window/geometry/minimize/show-desktop
    // animation, launchpad cover) is currently alive as a sibling of this
    // wrapper under root. Exposed for regression tests: these items are not
    // children of the wrapper, so hiding the wrapper does not hide them.
    bool hasLiveAuxiliaryItems() const { return hasAuxiliaryItems(); }

    bool alwaysOnTop() const;
    bool effectiveAlwaysOnTop() const;
    void setAlwaysOnTop(bool alwaysOnTop);
    void setAlwaysOnBottom(bool alwaysOnBottom);

    bool showOnAllWorkspace() const;
    bool showOnWorkspace(int workspaceIndex) const;
    bool isXWaylandPopupLike() const;

    // Keep this policy on SurfaceWrapper so future window rules can override it
    // without pushing policy into waylib or QML.
    bool isResizable() const;
    bool isMaximizable() const;
    bool modal() const;
    SurfaceWrapper *findModal() const;

    bool hasActiveCapability() const;
    bool hasFocusCapability() const;
    bool hasCapability(WToplevelSurface::Capability cap) const;

    bool skipSwitcher() const;
    bool skipDockPreView() const;
    bool skipMutiTaskView() const;

    bool isDDEShellSurface() const;
    void setIsDDEShellSurface(bool value);

    enum SurfaceRole surfaceRole() const;
    void setSurfaceRole(enum SurfaceRole role);

    std::optional<QPoint> autoPlaceCursorOffset() const;
    void setAutoPlaceCursorOffset(QPoint offset);

    // Kept fractional on purpose: an X11 position is in device pixels, and at a
    // fractional output scale it maps to a fractional logical coordinate. Rounding
    // it to a QPoint would snap the window by up to one device pixel once the
    // placement converts it back to X coordinates.
    std::optional<QPointF> clientRequstPos() const;
    void setClientRequstPos(QPointF pos);
    // Placement hints only affect the initial placement, so the position
    // request is taken (returned and cleared) by the one arrange pass that
    // applies it. Making the consumption atomic is what keeps a later arrange
    // from re-applying the hint and snapping a window the user has dragged
    // elsewhere back to its initial position.
    std::optional<QPointF> takeClientRequstPos();

    bool blur() const;
    // Personalization-driven blur (deprecated treeland-personalization-manager-v1 path).
    void setBlurPersonalization(bool blur);
    // ext-background-effect-v1 blur. Either source can request blur.
    void setBlurBackgroundEffect(bool blur);

    bool coverEnabled() const;
    void setCoverEnabled(bool enabled);

    bool socketEnabled() const;
    void setXwaylandPositionFromSurface(bool value);

    // True for an override-redirect X11 surface (menus, tooltips, dropdown menus,
    // DND icons ...). X11 leaves both position and size to the client for those:
    // there is no ConfigureRequest to answer and no WM role to play, so the
    // placement path neither places nor clamps them and applies the one-shot
    // initial request verbatim. What it does not suppress is the ordinary
    // position synchronisation: a compositor-driven move is still written back
    // to the X window, exactly as for a managed surface.
    bool isXWaylandBypassManager() const;
    // Rewrites the pending X11 position request with the surface size ratio that
    // is current now, for the case where it settled after setup() recorded it.
    void resyncXWaylandClientRequstPos();
    // Applies the capability and position updates that follow a bypass-manager
    // change: an override-redirect window is positioned by its client alone.
    void handleXWaylandBypassManagerChanged();
    // Takes over the position the window has in X, dropping any pending request.
    void adoptXWaylandClientPosition();
    // Feeds the window types of the X11 surface into the dock, switcher and
    // multi-task-view filters.
    void updateXWaylandSkipFlags();
    // Re-derives everything that depends on the X11 window types. popup-like is
    // computed on demand from them, so the switcher and multi-task-view
    // properties have to be re-notified here.
    void onXWaylandWindowTypesChanged();

    bool hasInitialized() const;
    void setInitialized(bool value);
    void disableWindowAnimation(bool disable = true);
    WindowTransitionTarget *windowTransition() const;
    bool isHiddenByShowDesk() const;
    void setHiddenByShowDesk(bool hidden);
    void setHideByLockScreen(bool hide);

    void destroy();
    bool isAboutToRemove() const;

    bool acceptKeyboardFocus() const; // set by treeland-dde-shell
    void setAcceptKeyboardFocus(bool accept);

    bool isActivated() const;
    bool isIMCandidatePanel() const;
    void setIMCandidatePanel(bool isIMCandidatePanel);
    bool isSnapMask() const;
    void setSnapMask(bool snapMask);
    bool isInputPopupLike() const;
 
    static constexpr QLatin1StringView DesktopScope{"dde-shell/desktop"};
    static constexpr QLatin1StringView LaunchpadScope{"dde-shell/launchpad"};
    static constexpr QLatin1StringView QuickLaunchpadScope{"dde-shell/quick-launchpad"};
    // Scope of a Type::Layer wrapper, or an empty string when the wrapper is not a
    // layer surface
    QString layerScope() const;
    bool isLaunchpad() const;
    bool isQuickLaunchpad() const;
    bool isDesktop() const;

    bool attention() const;
    bool setAttention(bool attention);

    void setPendingActivation(WSeat *seat);
    bool takePendingActivation(WSeat *&seat);
#ifndef DISABLE_XWAYLAND
    void raiseXWaylandStacking();
#endif

public Q_SLOTS:
    void minimize(bool onAnimation = true);
    void restoreFromMinimized(bool onAnimation = true);
    void restoreFromMinimizedSilently(bool onAnimation = true);
    void maximize();
    void unmaximize();
    void toggleMaximized();
    void enterFullscreen(WOutput *targetOutput = nullptr);
    void leaveFullscreen();
    void closeSurface();
    void onMappedChanged();
    void onSocketEnabledChanged();

    bool stackBefore(QQuickItem *item);
    bool stackAfter(QQuickItem *item);
    void stackToLast();
    void stackToFirst();

    // Visual band this wrapper belongs to, derived from orthogonal state:
    // source base + role modifiers + temporary scene overrides.
    StackingLayer stackingLayer() const;
    // Temporary scene overrides: clear the flag to fall back to the derived
    // role/state layer without losing always-on-top/bottom/overlay.
    void setCaptureMask(bool captureMask);
    bool isCaptureMask() const;

    void updateSurfaceSizeRatio();

Q_SIGNALS:
    void initializedChanged();
    void boundingRectChanged();
    void ownsOutputChanged();
    void appIdChanged();
    void normalGeometryChanged();
    void maximizedGeometryChanged();
    void fullscreenGeometryChanged();
    void tilingGeometryChanged();
    void positionAutomaticChanged();
    void previousSurfaceStateChanged();
    void surfaceStateChanged();
    void tileModeChanged();
    void interactiveMoveResizeCountChanged();
    void minimizedChanged();
    void radiusChanged();
    void frameGeometryChanged();
    void presentationFrameGeometryChanged();
    void shadowChanged();
    void borderChanged();
    void desktopChanged();
    void moveRequested();
    void resizeRequested(Qt::Edges edges, bool overrideCursor);
    void windowMenuRequested(QPointF pos);
    void geometryChanged();
    void visibleDecorationChanged();
    void clipInOutputChanged();
    void noDecorationChanged();
    void noTitleBarChanged();
    void noCornerRadiusChanged();
    void iconGeometryChanged();
    void workspaceIdChanged();
    void alwaysOnTopChanged(bool alwaysOnTop);
    void showOnAllWorkspaceChanged();
    void activationRequested();
    void inactivationRequested();
    void splashCloseRequested();
    void skipSwitcherChanged();
    void skipDockPreViewChanged();
    void skipMutiTaskViewChanged();
    void isDDEShellSurfaceChanged();
    void surfaceRoleChanged();
    void blurChanged();
    void windowAnimationRunningChanged();
    void coverEnabledChanged();
    void aboutToBeInvalidated();
    void isActivatedChanged();
    void isIMCandidatePanelChanged();
    void snapMaskChanged();
    void captureMaskChanged();
    void resizableChanged();
    void maximizableChanged();
    void modalChanged();
    void attentionChanged();
    void surfaceItemCreated(); // Emitted once after surfaceItem is constructed
    void hasFocusCapabilityChanged();
    void prelaunchSplashChanged();
    void typeChanged();
    void renderingEnabledChanged();

private:
    ~SurfaceWrapper() override;
    using QObject::deleteLater;
    using QQuickItem::setParentItem;
    using QQuickItem::setVisible;
    using QQuickItem::stackAfter;
    using QQuickItem::stackBefore;
    void setParent(QQuickItem *item);
    void setActivate(bool activate);
    void updateActiveState();
    void setNormalGeometry(const QRectF &newNormalGeometry);
    void updateTitleBar();
    void syncTitleBarPadding();
    void updateDecoration();
    void initializeFrameGeometry();
    void bindWindowEffectsConfig();
    void applyEffectMask(EffectMask nextMask);
    void onEffectConfigValueChanged(const QString &key, const QVariant &value);
    void onEffectConfigInitialized();
    void updateCornerRadius();
    void updateFrameGeometry();
    void setBoundedRect(const QRectF &newBoundedRect);
    void setVisibleDecoration(bool newVisibleDecoration);

    void invalidate();
    void setup(); // Initialize m_surfaceItem related features
    void syncBlurBackgroundEffect();
    void convertToNormalSurface(WToplevelSurface *shellSurface,
                                Type type); // Transition from pre-launch mode to normal mode
    void updateBoundingRect();
    bool expectedVisible() const;
    void updateVisible();
    void updateEffectiveEnabled();
    void setRenderingEnabled(bool enabled);
    void setInputAllowed(bool allowed);
    void syncRenderingState();
    void suspendAnimations();
    void retireAnimation(QPointer<QQuickItem> &animation);
    // True while an auxiliary item must not be created: rendering is off, a
    // session-wide visibility change is in flight, or the lock screen hides this
    // wrapper through the pure flag (its aux items are root children and would
    // keep painting above the lock screen).
    bool auxiliaryItemsSuppressed() const;
    void bindVisibilitySocket(WAYLIB_SERVER_NAMESPACE::WSocket *socket);
    void restackAuxiliaryItemAbove(QQuickItem *item);
    void restackAuxiliaryItemBelow(QQuickItem *item);
    // Restack the window animation item and the other auxiliary items above or
    // below this wrapper.
    void restackWindowAnimationAbove();
    void restackAuxiliaryItems();
    bool hasAuxiliaryItems() const;
    RootSurfaceContainer *rootContainer() const;
    StackingLayer sourceStackingLayer() const;
    bool inCaptureMaskSubtree() const;
    int expectedStackingZ(StackingLayer layer) const;
    void applyStackingLayer();
    void propagateStackingLayerToSubSurfaces();
    void updateClipRect();
    void geometryChange(const QRectF &newGeo, const QRectF &oldGeometry) override;
    void createNewOrClose(uint direction);
    void beginWindowTransition(int direction, const QRectF &fromGeometry, const QRectF &toGeometry);
    void updateWindowTransitionAnimationSource();
    void startWindowTransition();
    void finishWindowTransitionOpen();
    void startWindowCloseTransition();
    void tryFlushPendingActivation();
    void itemChange(ItemChange change, const ItemChangeData &data) override;

    QRectF targetGeometryForState(State state) const;
    bool applyGeometry(const QRectF &targetGeometry);
    bool applySurfaceState();
    bool checkSetSurfaceState(State newSurfaceState, bool allowRetarget = false);
    void requestSurfaceState(State newSurfaceState, bool animate);
    bool shouldUpdateNormalGeometry() const;
    void abortGeometryAnimation();
    void resetXdgToplevelSize();
    void setSurfaceStateValue(State newSurfaceState);
    void applyShellSurfaceState();
    void syncXWaylandShellState();
    Q_SLOT void onAnimationReady();
    Q_SLOT void onAnimationFinished();
    void syncPrelaunchMappedState();
    void startPrelaunchSplashHideSequence();
    Q_SLOT void onPrelaunchGeometryAnimationReady();
    Q_SLOT void onPrelaunchGeometryAnimationFinished();
    bool startStateChangeAnimation(const QRectF &targetGeometry);
    void onWindowAnimationFinished();
    Q_SLOT void onShowAnimationFinished();
    Q_SLOT void onHideAnimationFinished();
    void updateStackingLayer();
#ifndef DISABLE_XWAYLAND
    void updateXWaylandStackingState();
    void onXWaylandRequestActivate();
    void scheduleActiveXWaylandRaise();
    void raiseActiveXWaylandStacking();
    SurfaceWrapper *lowestXWaylandSurfaceAbove() const;
#endif
    void updateSizeCapabilities();
    void setModal(bool modal);
    void startMinimizeAnimation(const QRectF &iconGeometry, uint direction);
    Q_SLOT void onMinimizeAnimationFinished();
    void startShowDesktopAnimation(bool show);
    Q_SLOT void onShowDesktopAnimationFinished();

    bool isEffectEnabled(EffectLevel::Feature feature) const;
    bool windowAnimationEnabled(uint direction) const;
    bool geometryAnimationEnabled(State state) const;
    void doRestoreMinimized(bool onAnimation, bool requestActivation);
    void setActiveCapabilitySilently(ActiveControlState state, bool value);
    bool computeShowOnAllWorkspace() const;
    void updateShowOnAllWorkspace();
    void updateHasActiveCapability(ActiveControlState state, bool value);
    void updateFocusControlState(FocusControlState state, bool value);
    void updateActivateCapability();
    void updateFocusCapability();
    void completeSplashTransition(const QSizeF &targetImplicitSize, bool hideDecoration = false);

    // wayland set by treeland-dde-shell, x11 set by bypassManager/windowTypes
    void setSkipDockPreView(bool skip);
    void setSkipSwitcher(bool skip);
    void setSkipMutiTaskView(bool skip);

    QmlEngine *m_engine;
    QPointer<Session> m_session;
    QPointer<WAYLIB_SERVER_NAMESPACE::WSocket> m_visibilitySocket;
    QList<SurfaceWrapper *> m_subSurfaces;
    SurfaceWrapper *m_parentSurface = nullptr;

    QPointer<WToplevelSurface> m_shellSurface;
    WSurfaceItem *m_surfaceItem = nullptr;
    QPointer<QQuickItem> m_frameItem;
    FrameGeometry m_frameGeometry;
    std::optional<FrameGeometry> m_prelaunchFrameGeometry;
    QPointer<QObject> m_effectsConfig;
    QList<QMetaObject::Connection> m_effectsConfigConnections;
    EffectMask m_effectMask = kHighEffectMask;
    bool m_effectMaskInitialized = false;
    QPointer<QQuickItem> m_titleBar;
    QPointer<QQuickItem> m_decoration;
    QPointer<QQuickItem> m_geometryAnimation;
    QPointer<QQuickItem> m_coverContent;
    bool m_coverVisibleBeforeLock = false;
    QPointer<QQuickItem> m_prelaunchSplash; // Pre-launch splash item
    QList<WOutput *> m_prelaunchOutputs;    // Outputs for pre-launch splash
    OutputsDiagnostics m_outputsDiagnostics;
    QRectF m_boundedRect;
    QRectF m_normalGeometry;
    // Work area m_normalGeometry is expressed in, see normalGeometryArea().
    QRectF m_normalGeometryArea;
    QRectF m_maximizedGeometry;
    QRectF m_fullscreenGeometry;
    QRectF m_tilingGeometry;
    Type m_type;
    QPointer<Output> m_ownsOutput;
    QPointF m_positionInOwnsOutput;
    // State already propagated to m_shellSurface. It lags m_surfaceState while a
    // geometry animation is in flight: the shell surface is only notified at the
    // animation's first frame, so the two are intentionally allowed to differ.
    State m_appliedSurfaceState = State::Normal;
    TileMode m_tileMode = TileMode::None;
    quint64 m_interactiveMoveResizeCount = 0;
    QPointer<QQuickItem> m_windowAnimation;
    QPointer<QQuickItem> m_minimizeAnimation;
    QPointer<QQuickItem> m_showDesktopAnimation;
    QMetaObject::Connection m_xdgToplevelCommitConnection;
    Q_OBJECT_BINDABLE_PROPERTY_WITH_ARGS(SurfaceWrapper,
                                         SurfaceWrapper::State,
                                         m_previousSurfaceState,
                                         State::Normal,
                                         &SurfaceWrapper::previousSurfaceStateChanged)
    Q_OBJECT_BINDABLE_PROPERTY_WITH_ARGS(SurfaceWrapper,
                                         SurfaceWrapper::State,
                                         m_surfaceState,
                                         State::Normal,
                                         &SurfaceWrapper::surfaceStateChanged)
    Q_OBJECT_BINDABLE_PROPERTY_WITH_ARGS(SurfaceWrapper,
                                         bool,
                                         m_minimized,
                                         false,
                                         &SurfaceWrapper::minimizedChanged)
    int m_workspaceId = -1;
    int m_explicitAlwaysOnTop = 0;
    bool m_explicitAlwaysOnBottom = false;
    // Negative = no per-window radius override, fall back to DConfig; any
    // non-negative value is applied as sent (0 = square corners).
    qreal m_radius = -1.0;
    // Per-window SSD customization state (treeland-decoration-unstable-v1).
    // Defaults mirror Decoration.qml (XdgShadow / Border) rendering so that
    // windows without a decoration context look unchanged.
    qreal m_shadowBlurRadius = 40.0;
    qreal m_shadowOffsetX = 0.0;
    qreal m_shadowOffsetY = 10.0;
    QColor m_shadowColor = QColor(0, 0, 0, 102); // rgba(0,0,0,0.4)
    bool m_shadowVisible = true;
    qreal m_borderWidth = 1.0;
    QColor m_borderColor = QColor(0, 0, 0, 26); // rgba(0,0,0,0.1)
    bool m_borderVisible = true;
    QRect m_iconGeometry;
    ActiveControlStates m_hasActiveCapability =
        ActiveControlStates(ActiveControlState::UnMinimized);
    FocusControlStates m_focusControlStates =
        FocusControlStates(FocusControlState::AcceptKeyboardFocus)
        | FocusControlStates(FocusControlState::UnMinimized);

    uint m_positionAutomatic : 1;
    uint m_visibleDecoration : 1;
    uint m_clipInOutput : 1;
    uint m_noDecoration : 1;
    uint m_noTitleBar : 1;
    uint m_noCornerRadius : 1;
    uint m_alwaysOnBottom : 1;
    uint m_showOnAllWorkspace : 1;
    uint m_skipSwitcher : 1;
    // Skip flags forced by the IM candidate panel role before it was applied;
    // restoring them on un-promotion must not erase a client-set skip flag.
    uint m_skipSwitcherByIMCandidatePanel : 1;
    uint m_skipMutiTaskViewByIMCandidatePanel : 1;
    uint m_skipDockPreView : 1;
    uint m_skipMutiTaskView : 1;
    uint m_isDdeShellSurface : 1;
    // Inbound gate: when true, honor XWayland client implicitPositionChanged updates
    // (disabled during interactive move/resize, state animations, and IM candidate panels).
    uint m_xwaylandPositionFromSurface : 1;
    uint m_wrapperAboutToRemove : 1;
    uint m_isProxy : 1;
    uint m_hideByWorkspace : 1;
    uint m_hiddenByShowDesk : 1;
    uint m_previewing : 1;
    uint m_hideByLockScreen : 1;
    uint m_hiddenByLockScreen : 1;
    uint m_confirmHideByLockScreen : 1;
    uint m_blurPersonalization : 1;
    uint m_blurBackgroundEffect : 1;
    uint m_isActivated : 1;
    uint m_attention : 1;
    uint m_isIMCandidatePanel : 1;
    uint m_isSnapMask : 1;
    uint m_isCaptureMask : 1;
    uint m_resizable : 1;
    uint m_maximizable : 1;
    uint m_modal : 1;
    uint m_pendingActivation : 1 = 0; // activation requested before the surface mapped
    uint m_windowTransitionPending : 1 = 0;

    SurfaceRole m_surfaceRole = SurfaceRole::Normal;
    StackingLayer m_appliedStackingLayer = StackingLayer::Unset;
    std::optional<QPoint> m_autoPlaceCursorOffset;
    std::optional<QPointF> m_clientRequstPos;

    bool m_socketEnabled{ false };
    bool m_renderingEnabled{ false };
    bool m_inputAllowed{ true };
    bool m_sessionVisibilityChanging{ false };
    bool m_liveSuppressed{ false };
    bool m_windowAnimationEnabled{ true };
#ifndef DISABLE_XWAYLAND
    // Outbound gate: true while applying client-driven implicitPosition so xChanged/yChanged
    // updates WXWaylandSurfaceItem::surfacePosition without echoing configure back to X11.
    bool m_applyingXwaylandImplicitPosition{ false };
    // A map-time raise is queued for this activation and not yet run.
    bool m_xwaylandRaisePending{ false };
#endif

    QPointer<WSeat> m_pendingActivationSeat;
    std::unique_ptr<SurfaceWindowTransition> m_windowTransition;
    const QString m_appId;
    // App icon buffer from the prelaunch splash request, owned (locked) by this wrapper.
    WAYLIB_SERVER_NAMESPACE::WBufferUnlockPtr m_appIcon;
};

Q_DECLARE_OPERATORS_FOR_FLAGS(SurfaceWrapper::ActiveControlStates)
Q_DECLARE_OPERATORS_FOR_FLAGS(SurfaceWrapper::FocusControlStates)
