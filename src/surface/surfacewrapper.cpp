// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "surface/surfacewrapper.h"
#include "session/sessionmanager.h"
#include "session/session.h"
#include "session/sessionscene.h"
#include "session/sessionoutputmanager.h"

#include "common/treelandlogging.h"
#include "core/qmlengine.h"
#include "core/rootsurfacecontainer.h"
#include "core/surfacepolicy.h"
#include "core/surfacepolicycoordinator.h"
#include "output/output.h"
#include "output/outputmanager.h"
#include "placement/placement.h"
#include "core/waylandserver.h"
#include "surface/surfacewindowtransition.h"
#include "dconfig/effectlevel.h"
#include "treelanduserconfig.hpp"
#include "workspace/workspace.h"
#include "wtoplevelsurface.h"
#include "wxdgtoplevelsurface.h"

#include <winputpopupsurfaceitem.h>
#include <wlayersurface.h>
#include <wlayersurfaceitem.h>
#include <woutput.h>
#include <woutputitem.h>
#include <woutputrenderwindow.h>
#include <wsocket.h>
#include <wxdgpopupsurfaceitem.h>
#include <wxdgtoplevelsurfaceitem.h>
#ifndef DISABLE_XWAYLAND
#include <wxwayland.h>
#include <wxwaylandsurface.h>
#include <wxwaylandsurfaceitem.h>
#endif

#include <QColor>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QVariant>

#define OPEN_ANIMATION 1
#define CLOSE_ANIMATION 2

SurfaceWrapper::SurfaceWrapper(QmlEngine *qmlEngine,
                               WToplevelSurface *shellSurface,
                               Type type,
                               const QString &appId,
                               QQuickItem *parent)
    : QQuickItem(parent)
    , m_engine(qmlEngine)
    , m_shellSurface(shellSurface)
    , m_type(type)
    , m_positionAutomatic(true)
    , m_visibleDecoration(true)
    , m_clipInOutput(false)
    , m_noDecoration(true)
    , m_noTitleBar(true)
    , m_noCornerRadius(false)
    , m_alwaysOnBottom(false)
    , m_showOnAllWorkspace(false)
    , m_isXWaylandPopupLike(false)
    , m_skipSwitcher(false)
    , m_skipSwitcherByIMCandidatePanel(false)
    , m_skipMutiTaskViewByIMCandidatePanel(false)
    , m_skipDockPreView(true)
    , m_skipMutiTaskView(false)
    , m_isDdeShellSurface(false)
    , m_xwaylandPositionFromSurface(true)
    , m_wrapperAboutToRemove(false)
    , m_isProxy(false)
    , m_hideByWorkspace(false)
    , m_hiddenByShowDesk(false)
    , m_previewing(false)
    , m_hideByLockScreen(false)
    , m_hiddenByLockScreen(false)
    , m_confirmHideByLockScreen(false)
    , m_blurPersonalization(false)
    , m_blurBackgroundEffect(false)
    , m_isActivated(false)
    , m_attention(false)
    , m_isIMCandidatePanel(false)
    , m_isSnapMask(false)
    , m_isCaptureMask(false)
    , m_resizable(false)
    , m_maximizable(false)
    , m_modal(false)
    , m_appId(appId)
{
    m_windowTransition = std::make_unique<SurfaceWindowTransition>(this);
    QQmlEngine::setContextForObject(this, qmlEngine->rootContext());
    initializeFrameGeometry();

    setup();
}

SurfaceWrapper::SurfaceWrapper(SurfaceWrapper *original, QQuickItem *parent)
    : QQuickItem(parent)
    , m_engine(original->m_engine)
    , m_session(original->m_session) // Borrow preferences without registering another window.
    , m_shellSurface(original->m_shellSurface)
    , m_type(original->m_type)
    , m_positionAutomatic(true)
    , m_visibleDecoration(true)
    , m_clipInOutput(false)
    , m_noDecoration(true)
    , m_noTitleBar(true)
    , m_noCornerRadius(false)
    , m_alwaysOnBottom(false)
    , m_showOnAllWorkspace(false)
    , m_isXWaylandPopupLike(false)
    , m_skipSwitcher(false)
    , m_skipSwitcherByIMCandidatePanel(false)
    , m_skipMutiTaskViewByIMCandidatePanel(false)
    , m_skipDockPreView(true)
    , m_skipMutiTaskView(false)
    , m_isDdeShellSurface(false)
    , m_xwaylandPositionFromSurface(true)
    , m_wrapperAboutToRemove(false)
    , m_isProxy(true)
    , m_hideByWorkspace(false)
    // Proxies do not mirror the show-desktop flag: preview/capture must keep
    // sampling the source window even while the desktop is shown.
    , m_hiddenByShowDesk(false)
    , m_previewing(false)
    , m_hideByLockScreen(false)
    , m_hiddenByLockScreen(false)
    , m_confirmHideByLockScreen(false)
    , m_blurPersonalization(false)
    , m_blurBackgroundEffect(false)
    , m_isActivated(false)
    , m_attention(false)
    , m_isIMCandidatePanel(false)
    , m_isSnapMask(false)
    , m_isCaptureMask(false)
    , m_resizable(false)
    , m_maximizable(false)
    , m_modal(false)
    , m_appId(original->m_appId)
{
    m_renderingEnabled = original->renderingEnabled();
    connect(original, &SurfaceWrapper::renderingEnabledChanged, this, [this, original] {
        setRenderingEnabled(original->renderingEnabled());
    });
    connect(original, &SurfaceWrapper::desktopChanged, this, [this, original] {
        m_session = original->m_session;
        bindWindowEffectsConfig();
        Q_EMIT desktopChanged();
    });
    m_windowTransition = std::make_unique<SurfaceWindowTransition>(this);
    QQmlEngine::setContextForObject(this, m_engine->rootContext());
    initializeFrameGeometry();

    if (original->m_shellSurface) {
        setup();
    } else {
        setImplicitSize(original->implicitWidth(), original->implicitHeight());
        // Borrowed, not owned: the proxy does not keep an icon reference.
        auto iconVar = original->appIcon();
        QColor bgColor = original->prelaunchSplash()
            ? original->prelaunchSplash()->property("backgroundColor").value<QColor>()
            : QColor("#ffffff");

        m_prelaunchSplash =
            m_engine->createPrelaunchSplash(this,
                                            iconVar.value<wlr_buffer *>(),
                                            bgColor);
        Q_EMIT prelaunchSplashChanged();
        setNoDecoration(false);

        connect(original, &SurfaceWrapper::surfaceItemCreated, this, [this, original]() {
            m_shellSurface = original->m_shellSurface;
            m_type = original->m_type;
            if (m_prelaunchSplash) {
                m_prelaunchSplash->setVisible(false);
                m_prelaunchSplash->deleteLater();
                m_prelaunchSplash = nullptr;
                Q_EMIT prelaunchSplashChanged();
            }
            setup();
        });
    }
}

// Constructor used for the prelaunch splash
SurfaceWrapper::SurfaceWrapper(QmlEngine *qmlEngine,
                               QQuickItem *parent,
                               const QSize &initialSize,
                               const QString &appId,
                               wlr_buffer *iconBuffer,
                               const QColor &backgroundColor)
    : QQuickItem(parent)
    , m_engine(qmlEngine)
    , m_shellSurface(nullptr)
    , m_type(Type::SplashScreen)
    , m_positionAutomatic(true)
    , m_visibleDecoration(true)
    , m_clipInOutput(false)
    , m_noDecoration(true)
    , m_noTitleBar(true)
    , m_noCornerRadius(false)
    , m_alwaysOnBottom(false)
    , m_showOnAllWorkspace(false)
    , m_isXWaylandPopupLike(false)
    , m_skipSwitcher(false)
    , m_skipSwitcherByIMCandidatePanel(false)
    , m_skipMutiTaskViewByIMCandidatePanel(false)
    , m_skipDockPreView(false)
    , m_skipMutiTaskView(false)
    , m_isDdeShellSurface(false)
    , m_xwaylandPositionFromSurface(true)
    , m_wrapperAboutToRemove(false)
    , m_isProxy(false)
    , m_hideByWorkspace(false)
    , m_hiddenByShowDesk(false)
    , m_previewing(false)
    , m_hideByLockScreen(false)
    , m_hiddenByLockScreen(false)
    , m_confirmHideByLockScreen(false)
    , m_blurPersonalization(false)
    , m_blurBackgroundEffect(false)
    , m_isActivated(false)
    , m_attention(false)
    , m_isIMCandidatePanel(false)
    , m_isSnapMask(false)
    , m_isCaptureMask(false)
    , m_resizable(false)
    , m_maximizable(false)
    , m_modal(false)
    , m_appId(appId)
    , m_appIcon(iconBuffer)
{
    m_windowTransition = std::make_unique<SurfaceWindowTransition>(this);
    QQmlEngine::setContextForObject(this, qmlEngine->rootContext());
    initializeFrameGeometry();
    if (initialSize.isValid() && initialSize.width() > 0 && initialSize.height() > 0) {
        // Also set implicit size to keep QML layout consistent
        setImplicitSize(initialSize.width(), initialSize.height());
        qCDebug(lcTlSurface) << "Prelaunch Splash: set initial size to" << initialSize;
    } else {
        setImplicitSize(800, 600);
    }
    m_prelaunchSplash =
        m_engine->createPrelaunchSplash(this, m_appIcon.get(), backgroundColor);
    Q_EMIT prelaunchSplashChanged();

    setNoDecoration(false);
    updateHasActiveCapability(ActiveControlState::HasActivateCapability, true);
    updateHasActiveCapability(ActiveControlState::MappedOrSplash, true); // Splash is true
}

bool SurfaceWrapper::isEffectEnabled(EffectLevel::Feature feature) const
{
    if (desktop())
        return isEffectBitEnabled(m_effectMask, feature);
    if (auto *server = WaylandServer::instance())
        return server->isEffectEnabled(server->config(), feature);
    return isEffectBitEnabled(kHighEffectMask, feature);
}

bool SurfaceWrapper::windowAnimationEnabled(uint direction) const
{
    const bool open = direction == OPEN_ANIMATION;
    switch (m_type) {
    case Type::SplashScreen:
    case Type::XdgToplevel:
    case Type::XWayland:
        return isEffectEnabled(open ? EffectLevel::WindowOpen : EffectLevel::WindowClose);
    case Type::Layer: {
        auto *layerSurface = qobject_cast<WLayerSurface *>(m_shellSurface.data());
        if (!layerSurface)
            return true;
        if (isLaunchpad()) {
            return isEffectEnabled(open ? EffectLevel::LaunchpadOpenFullscreen
                                        : EffectLevel::LaunchpadCloseFullscreen);
        }
        if (layerSurface->getExclusiveZoneEdge() != WLayerSurface::AnchorType::None) {
            return isEffectEnabled(open ? EffectLevel::LayerShellOpen
                                        : EffectLevel::LayerShellClose);
        }
        return true;
    }
    default:
        return true;
    }
}

bool SurfaceWrapper::geometryAnimationEnabled(State state) const
{
    switch (state) {
    case State::Maximized:
        return isEffectEnabled(EffectLevel::Maximize);
    case State::Fullscreen:
        return isEffectEnabled(EffectLevel::Fullscreen);
    case State::Normal:
    case State::Tiling:
        return isEffectEnabled(EffectLevel::RestoreWindow);
    default:
        return true;
    }
}

void SurfaceWrapper::invalidate()
{
    Q_ASSERT_X(!m_wrapperAboutToRemove, Q_FUNC_INFO, "Can't call `invalidate` twice!");
    if (m_session && !m_isProxy)
        m_session->unregisterWindow(this);
    m_wrapperAboutToRemove = true;
    Q_EMIT aboutToBeInvalidated();

    // Drop any pending window transition rect so it cannot be consumed later by
    // a stale mapping path on this wrapper.
    if (m_windowTransitionPending && m_windowAnimation) {
        m_windowAnimation->disconnect(this);
        m_windowAnimation->deleteLater();
        m_windowAnimation = nullptr;
    }
    m_windowTransitionPending = false;
    if (!isWindowAnimationRunning())
        m_windowTransition->resetWindowTransition();
    m_pendingActivation = false;
    m_pendingActivationSeat.clear();

    if (!m_skipDockPreView)
        setSkipDockPreView(true);

    if (auto *root = rootContainer())
        root->removeSurface(this);
    if (m_ownsOutput) {
        m_ownsOutput->removeSurface(this);
        m_ownsOutput = nullptr;
    }
    if (m_parentSurface) {
        m_parentSurface->removeSubSurface(this);
        m_parentSurface = nullptr;
    }
    QList<QPointer<SurfaceWrapper>> subSurfaces;
    subSurfaces.reserve(m_subSurfaces.size());
    for (auto *subS : std::as_const(m_subSurfaces))
        subSurfaces.append(subS);
    m_subSurfaces.clear();
    for (const auto &guard : std::as_const(subSurfaces)) {
        auto *subS = guard.data();
        if (!subS)
            continue;
        subS->m_parentSurface = nullptr;
        if (subS->isAboutToRemove())
            continue;
        subS->updateStackingLayer();
        if (subS->m_type == Type::InputPopup)
            subS->updateVisible();
    }

    updateHasActiveCapability(ActiveControlState::MappedOrSplash, false);
    updateFocusControlState(FocusControlState::Mapped, false);

    m_shellSurface = nullptr;
    if (m_surfaceItem)
        m_surfaceItem->disconnect(this);
}

SurfaceWrapper::~SurfaceWrapper()
{
    if (!m_wrapperAboutToRemove) {
        if (isWindowAnimationRunning()) {
            qCWarning(lcTlSurface)
                << "SurfaceWrapper is being destroyed without destroy(); expected external"
                   " destroy() rather than QObject parent-child destruction";
        }
        invalidate();
    }
    // Safety net for the path above: if a window animation was still running we
    // are destroyed without onWindowAnimationFinished(), so make sure the
    // transition source is not left entered on any output.
    m_windowTransition->abort();
    if (m_titleBar) {
        delete m_titleBar;
        m_titleBar = nullptr;
    }
    if (m_decoration) {
        delete m_decoration;
        m_decoration = nullptr;
    }
    if (m_geometryAnimation) {
        delete m_geometryAnimation;
        m_geometryAnimation = nullptr;
    }
    if (m_windowAnimation) {
        delete m_windowAnimation;
        m_windowAnimation = nullptr;
    }
    if (m_coverContent) {
        delete m_coverContent;
        m_coverContent = nullptr;
    }
    if (m_minimizeAnimation) {
        delete m_minimizeAnimation;
        m_minimizeAnimation = nullptr;
    }
    if (m_showDesktopAnimation) {
        delete m_showDesktopAnimation;
        m_showDesktopAnimation = nullptr;
    }
    // Ensure we do not hold stale connections to shellSurface; QPointer may already be null.
    if (m_shellSurface) {
        QObject::disconnect(m_shellSurface, nullptr, this, nullptr);
        m_shellSurface.clear();
    }
}

void SurfaceWrapper::setup()
{
    Q_ASSERT(m_shellSurface);
    Q_ASSERT(m_type != Type::SplashScreen);

    updateActivateCapability();
    updateFocusCapability();

    // Scene-level surfaces survive workspace switches even though they are
    // created inside a workspace (layer shell, popups).
    updateShowOnAllWorkspace();
    updateXWaylandPopupLike();

    switch (m_type) {
    case Type::XdgToplevel:
        m_surfaceItem = new WXdgToplevelSurfaceItem(this);
        break;
    case Type::XdgPopup:
        m_surfaceItem = new WXdgPopupSurfaceItem(this);
        break;
    case Type::Layer:
        m_surfaceItem = new WLayerSurfaceItem(this);
        break;
    case Type::XWayland: {
#ifndef DISABLE_XWAYLAND
        m_surfaceItem = new WXWaylandSurfaceItem(this);
        connect(m_surfaceItem,
                &WSurfaceItem::bufferScaleChanged,
                this,
                &SurfaceWrapper::updateSurfaceSizeRatio);
#endif
        break;
    }
    case Type::InputPopup:
        m_surfaceItem = new WInputPopupSurfaceItem(this);
        break;
#ifdef EXT_SESSION_LOCK_V1
    case Type::LockScreen:
        m_surfaceItem = new WSurfaceItem(this);
        break;
#endif
    default:
        Q_UNREACHABLE();
    }

    QQmlEngine::setContextForObject(m_surfaceItem, m_engine->rootContext());
    m_surfaceItem->setResizeMode(WSurfaceItem::ManualResize);
    // Must set the shell surface before instantiating the QML delegate.
    m_surfaceItem->setShellSurface(m_shellSurface);
    updateSurfaceSizeRatio();
    m_surfaceItem->setDelegate(m_engine->surfaceContentComponent());
    syncRenderingState();
    // Initialize focus policy even if focus capability state never toggles later.
    m_surfaceItem->setFocusPolicy(hasFocusCapability() ? Qt::StrongFocus : Qt::NoFocus);

    if (!m_isProxy) {
        QObject::connect(m_shellSurface, &WToplevelSurface::requestMinimize, this, [this]() {
            minimize();
        });
        QObject::connect(m_shellSurface, &WToplevelSurface::requestCancelMinimize, this, [this]() {
            restoreFromMinimized();
        });
        QObject::connect(m_shellSurface, &WToplevelSurface::requestMaximize,
                                    this,
                                    &SurfaceWrapper::maximize);
        QObject::connect(m_shellSurface, &WToplevelSurface::requestCancelMaximize,
                                    this,
                                    &SurfaceWrapper::unmaximize);
        QObject::connect(m_shellSurface, &WToplevelSurface::requestMove, this, [this]() {
            Q_EMIT moveRequested();
        });
        QObject::connect(m_shellSurface, &WToplevelSurface::requestResize,
                                    this,
                                    [this](WSeat *, Qt::Edges edge, quint32) {
                                        Q_EMIT resizeRequested(edge, /*overrideCursor=*/false);
                                    });
        QObject::connect(m_shellSurface, &WToplevelSurface::requestFullscreen,
                                    this,
                                    &SurfaceWrapper::enterFullscreen);
        QObject::connect(m_shellSurface, &WToplevelSurface::requestCancelFullscreen,
                                    this,
                                    &SurfaceWrapper::leaveFullscreen);

        if (m_type == Type::XdgToplevel) {
            QObject::connect(m_shellSurface, &WToplevelSurface::requestShowWindowMenu,
                                        this,
                                        [this](WSeat *, QPoint pos, quint32) {
                                            Q_EMIT windowMenuRequested(
                                                m_surfaceItem->mapFromSurface(pos).toPoint());
                                        });
        }
    }
    QObject::connect(m_shellSurface->surface(), &WSurface::mappedChanged,
                                           this,
                                           &SurfaceWrapper::onMappedChanged);
    if (!m_isProxy && m_type == Type::XdgToplevel) {
        m_xdgToplevelCommitConnection = QObject::connect(m_shellSurface->surface(), &WSurface::commit, this, [this] {
            if (!surface())
                return;

            if (surface()->mapped()) {
                QObject::disconnect(m_xdgToplevelCommitConnection);
                return;
            }

            auto *xdgSurface = qobject_cast<WXdgToplevelSurface *>(m_shellSurface.data());
            if (!xdgSurface || !xdgSurface->isInitialized())
                return;
            if (xdgSurface->handle()->requested.fullscreen) {
                setSurfaceStateDirectly(State::Fullscreen);
            } else if (xdgSurface->handle()->requested.maximized && isMaximizable()) {
                setSurfaceStateDirectly(State::Maximized);
            } else if (m_surfaceState == State::Maximized || m_surfaceState == State::Fullscreen) {
                setSurfaceStateDirectly(State::Normal);
            }
            QObject::disconnect(m_xdgToplevelCommitConnection);
        });
    }

    Q_EMIT surfaceItemCreated();

    // ext-background-effect-v1 blur. The surface item caches the committed
    // blur region and only emits when it changes, so this stays in sync even
    // as the region is cleared/restored across commits. XWayland surfaces
    // cannot attach background-effect objects, so their region is always empty.
    connect(m_surfaceItem,
            &WSurfaceItem::backgroundBlurRegionChanged,
            this,
            &SurfaceWrapper::syncBlurBackgroundEffect);
    syncBlurBackgroundEffect();

    // Forward WToplevelSurface appId changes when using fallback mode
    if (m_appId.isEmpty()) {
        QObject::connect(m_shellSurface, &WToplevelSurface::appIdChanged, this, [this]() {
            Q_EMIT appIdChanged();
        });
    }

    if (m_type == Type::XdgToplevel || m_type == Type::XWayland) {
        QObject::connect(m_shellSurface, &WToplevelSurface::minimumSizeChanged,
                                    this,
                                    &SurfaceWrapper::updateSizeCapabilities);
        QObject::connect(m_shellSurface, &WToplevelSurface::maximumSizeChanged,
                                    this,
                                    &SurfaceWrapper::updateSizeCapabilities);
        QObject::connect(m_shellSurface, &WToplevelSurface::fullscreenChanged,
                                    this,
                                    &SurfaceWrapper::updateSizeCapabilities);
    }
    updateSizeCapabilities();

    if (!m_prelaunchSplash) {
        setImplicitSize(m_surfaceItem->implicitWidth(), m_surfaceItem->implicitHeight());
        connect(m_surfaceItem, &WSurfaceItem::implicitWidthChanged, this, [this] {
            setImplicitWidth(m_surfaceItem->implicitWidth());
        });
        connect(m_surfaceItem, &WSurfaceItem::implicitHeightChanged, this, [this] {
            setImplicitHeight(m_surfaceItem->implicitHeight());
        });
        connect(m_surfaceItem,
                &WSurfaceItem::boundingRectChanged,
                this,
                &SurfaceWrapper::updateBoundingRect);
    }

    if (auto client = m_shellSurface->waylandClient()) {
        if (!m_isProxy)
            setSession(WaylandServer::instance()->sessionManager()->sessionForClient(client).get());
        if (!m_visibilitySocket)
            bindVisibilitySocket(client->socket()->rootSocket());
    }

    if (m_type == Type::XdgToplevel && !m_isProxy) // x11 will set later
        setSkipDockPreView(false);

    if (m_type == Type::Layer) {
        if (auto *layerSurface = qobject_cast<WLayerSurface *>(m_shellSurface.data())) {
            connect(layerSurface,
                    &WLayerSurface::keyboardInteractivityChanged,
                    this,
                    &SurfaceWrapper::updateFocusCapability);
        }
    }

#ifndef DISABLE_XWAYLAND
    if (m_type == Type::XWayland && !m_isProxy) {
        auto xwaylandSurface = qobject_cast<WXWaylandSurface *>(m_shellSurface);
        auto xwaylandSurfaceItem = qobject_cast<WXWaylandSurfaceItem *>(m_surfaceItem);

        connect(xwaylandSurfaceItem,
                &WXWaylandSurfaceItem::implicitPositionChanged,
                this,
                [this, xwaylandSurfaceItem]() {
                    if (m_xwaylandPositionFromSurface && m_surfaceState == State::Normal) {
                        QScopedValueRollback<bool> guard(m_applyingXwaylandImplicitPosition, true);
                        moveNormalGeometryInOutput(xwaylandSurfaceItem->implicitPosition());
                    }
                });

        connect(xwaylandSurface,
                &WXWaylandSurface::requestConfigure,
                this,
                [this, xwaylandSurface, xwaylandSurfaceItem]() {
                    if (m_surfaceState != State::Normal || isAnimationRunning())
                        return;

                    const auto flags = xwaylandSurface->requestConfigureFlags();
                    if (!flags.testAnyFlags(WXWaylandSurface::XCB_CONFIG_WINDOW_SIZE))
                        return;

                    const qreal ratio = xwaylandSurfaceItem->surfaceSizeRatio();
                    const QSizeF paddings(xwaylandSurfaceItem->leftPadding()
                                              + xwaylandSurfaceItem->rightPadding(),
                                          xwaylandSurfaceItem->topPadding()
                                              + xwaylandSurfaceItem->bottomPadding());
                    const QSizeF requestedSize = QSizeF(xwaylandSurface->requestConfigureGeometry().size())
                        / ratio + paddings;

                    resize(alignGeometryToPixelGrid(QRectF(position(), requestedSize)).size());
                });

        connect(this, &QQuickItem::xChanged, xwaylandSurface, [this, xwaylandSurfaceItem]() {
            xwaylandSurfaceItem->moveTo(position(), !m_applyingXwaylandImplicitPosition);
        });

        connect(this, &QQuickItem::yChanged, xwaylandSurface, [this, xwaylandSurfaceItem]() {
            xwaylandSurfaceItem->moveTo(position(), !m_applyingXwaylandImplicitPosition);
        });

        auto requestPos = xwaylandSurface->requestConfigureGeometry().topLeft();
        // requestConfigureGeometry() fills every component the client did not
        // request from the window's current geometry, so a null top-left is
        // ambiguous: it is either "no position request" or "the client asked
        // for (0, 0)". Only the configure flags can tell the two apart, and
        // (0, 0) is a legal fixed position, so test the flags first. Keep the
        // non-null check as a fallback: setup() usually runs before the first
        // ConfigureRequest, when the flags are still empty and the window's own
        // position is all there is to go on.
        const auto configureFlags = xwaylandSurface->requestConfigureFlags();
        // An override-redirect surface is positioned by its client by protocol and
        // never sends a ConfigureRequest: its own geometry is the only source of
        // truth, and (0, 0) is a legal position that QPoint::isNull() reports as
        // null. Treating such a window as "no position requested" made
        // Output::arrangeNonLayerSurface() center it (placeCentered()) and then
        // write that position back to X, i.e. a menu mapped at (0, 0) travelled to
        // the middle of the screen.
        const bool hasRequestedPosition = xwaylandSurface->isBypassManager()
            || configureFlags.testAnyFlags(WXWaylandSurface::XCB_CONFIG_WINDOW_POSITION)
            || !requestPos.isNull();
        if (hasRequestedPosition) {
            // NOTE: need a better check whether set positionAutomatic, WindowTypes?
            // Route through setClientRequstPos() instead of placing the surface
            // directly here: that direct placement bypassed
            // Output::arrangeNonLayerSurface's InitialPlacement handling entirely
            // (positionAutomatic=false with no clientRequstPos recorded was dead
            // code there), so an oversized or partially off-screen request was
            // never clamped. Recording the request and letting the normal arrange
            // pass (placeClientRequstPos clamps both size and position) apply it
            // once the surface is added to its output keeps the initial request
            // inside the normal placement path. An override-redirect surface is
            // the one exception: Output::arrangeNonLayerSurface() applies its
            // request verbatim and never clamps it, because X11 leaves such a
            // window to its client. Later ConfigureRequests still follow the X11
            // position path wired up above (m_xwaylandPositionFromSurface is
            // never cleared), so only this initial request is decoded here.
            setClientRequstPos(xwaylandSurfaceItem->implicitPosition());
        }

        connect(xwaylandSurface,
                &WXWaylandSurface::bypassManagerChanged,
                this,
                &SurfaceWrapper::handleXWaylandBypassManagerChanged);
        connect(xwaylandSurface,
                &WXWaylandSurface::windowTypesChanged,
                this,
                [this]() {
                    updateXWaylandSkipFlags();
                    updateSizeCapabilities();
                });
        connect(xwaylandSurface,
                &WXWaylandSurface::aboveChanged,
                this,
                &SurfaceWrapper::updateXWaylandStackingState);
        connect(xwaylandSurface,
                &WXWaylandSurface::requestActivate,
                this,
                &SurfaceWrapper::onXWaylandRequestActivate);
        connect(xwaylandSurface,
                &WXWaylandSurface::demandsAttentionChanged,
                this,
                &SurfaceWrapper::setAttention);
        setAttention(xwaylandSurface->demandsAttention());
        connect(xwaylandSurface,
                &WXWaylandSurface::belowChanged,
                this,
                &SurfaceWrapper::updateXWaylandStackingState);
        updateXWaylandSkipFlags();
        updateXWaylandStackingState();
    }
#endif
    updateActivateCapability();
    updateFocusCapability();
    if (m_prelaunchSplash) {
        m_surfaceItem->setVisible(false);

        // Check if surface is still valid before accessing
        WSurface *surf = surface();
        if (surf && surf->mapped()) {
            updateFocusControlState(FocusControlState::Mapped, true);
            // ActiveControlState::MappedOrSplash is already true
            syncPrelaunchMappedState();
            startPrelaunchSplashHideSequence();
#ifndef DISABLE_XWAYLAND
            scheduleActiveXWaylandRaise();
#endif
        }
    } else {
        updateFocusControlState(FocusControlState::Mapped, surface() && surface()->mapped());
        updateHasActiveCapability(ActiveControlState::MappedOrSplash,
                                  surface() && surface()->mapped());
    }
}

void SurfaceWrapper::convertToNormalSurface(WToplevelSurface *shellSurface, Type type)
{
    // Conversion only allowed from prelaunch (SplashScreen) state
    if (m_type != Type::SplashScreen || m_shellSurface != nullptr) {
        qCCritical(lcTlSurface)
            << "convertToNormalSurface can only be called on prelaunch surfaces";
        return;
    }

    // Assign new shell surface (QPointer auto-detects destruction)
    m_shellSurface = shellSurface;
    m_type = type;
    updateShowOnAllWorkspace();
    Q_EMIT typeChanged();

    // Call setup() to initialize surfaceItem related features
    setup();
    if (auto *server = WaylandServer::instance(); server && server->policyCoordinator())
        server->policyCoordinator()->refreshSurface(this);
}

void SurfaceWrapper::setParent(QQuickItem *item)
{
    QObject::setParent(item);
    setParentItem(item);
}

void SurfaceWrapper::setActivate(bool activate)
{
    if (m_wrapperAboutToRemove)
        return;
    if (m_isActivated == activate)
        return;

    Q_ASSERT(!activate || hasActiveCapability());
    m_isActivated = activate;
#ifndef DISABLE_XWAYLAND
    // A pending map raise belongs to this activation only: a later one may be
    // made without raising, which the pending raise must not override.
    if (!activate)
        m_xwaylandRaisePending = false;
#endif

    if (m_attention && m_isActivated)
        setAttention(false);

    // No shellSurface in prelaunch mode -> early return
    if (m_shellSurface)
        updateActiveState();

    Q_EMIT isActivatedChanged();
}

void SurfaceWrapper::updateActiveState()
{
    if (!m_shellSurface) {
        qCCritical(lcTlSurface) << "updateActiveState called without a valid shellSurface";
        return;
    }
    if (!m_shellSurface->isInitialized()) {
        qCWarning(lcTlSurface)
            << "updateActiveState called with shellSurface not yet initialized";
        return;
    }
    m_shellSurface->setActivate(m_isActivated);
}

void SurfaceWrapper::setFocus(bool focus, Qt::FocusReason reason)
{
    // No surfaceItem in prelaunch mode -> early return
    if (!m_surfaceItem) {
        qCDebug(lcTlSurface) << "setFocus called but m_surfaceItem is null, appId:" << m_appId;
        return;
    }

    if (focus)
        m_surfaceItem->forceActiveFocus(reason);
    else
        m_surfaceItem->setFocus(false, reason);
}

void SurfaceWrapper::syncPrelaunchMappedState()
{
    if (!m_prelaunchOutputs.isEmpty()) {
        setOutputs(m_prelaunchOutputs);
        m_prelaunchOutputs.clear();
    }

    const bool fullscreenRequested = [this] {
#ifndef DISABLE_XWAYLAND
        if (auto *surface = qobject_cast<WXWaylandSurface *>(m_shellSurface.data()))
            return surface->handle()->fullscreen;
#endif
        if (auto *surface = qobject_cast<WXdgToplevelSurface *>(m_shellSurface.data()))
            return surface->handle()->requested.fullscreen;
        return false;
    }();
    const bool maximizeRequested = [this] {
#ifndef DISABLE_XWAYLAND
        if (auto *surface = qobject_cast<WXWaylandSurface *>(m_shellSurface.data()))
            return surface->handle()->maximized_horz && surface->handle()->maximized_vert;
#endif
        if (auto *surface = qobject_cast<WXdgToplevelSurface *>(m_shellSurface.data()))
            return surface->handle()->requested.maximized;
        return false;
    }();

    if (m_type == Type::XWayland || m_type == Type::XdgToplevel) {
        if (fullscreenRequested) {
            setSurfaceStateDirectly(State::Fullscreen);
        } else if (maximizeRequested && isMaximizable()) {
            setSurfaceStateDirectly(State::Maximized);
        }
    }

    if (m_type == Type::XWayland) {
        const QRectF stateGeometry = targetGeometryForState(m_surfaceState);
        if ((m_surfaceState == State::Maximized || m_surfaceState == State::Fullscreen)
            && stateGeometry.isValid()) {
            setPosition(alignToPixelGrid(stateGeometry.topLeft()));
            setSize(stateGeometry.size());
        }
    }

    updateActiveState();
}

void SurfaceWrapper::startPrelaunchSplashHideSequence()
{
    Q_ASSERT(m_surfaceItem != nullptr);
    if (m_windowAnimation) {
        qCDebug(lcTlSurface) << "prelaunch splash transition is starting while window "
                                    "animation is still running,"
                                    "this may cause visual glitches, will delay the transition "
                                    "until window animation finishes";
        return;
    }
    if (m_geometryAnimation) {
        qCDebug(lcTlSurface) << "prelaunch splash transition already prepared or running, skip";
        return;
    }

    // Wait until surfaceItem has computed a valid scene-space implicit size.
    // For XWayland, this happens in updateSurfaceState() after the first surface commit;
    // for other types it may be deferred until componentComplete + first polish.
    if (!m_surfaceItem->isReady()) {
        connect(m_surfaceItem,
                &WSurfaceItem::readyChanged,
                this,
                &SurfaceWrapper::startPrelaunchSplashHideSequence,
                Qt::SingleShotConnection);
        return;
    }

    // Use surfaceItem's scene-space implicit size: for XWayland, surf->size() is
    // buffer-space and differs from scene-space after DPR scaling via surfaceSizeRatio.
    const QRectF stateGeometry = targetGeometryForState(m_surfaceState);
    const bool useStateGeometry = (m_surfaceState == State::Maximized
                                   || m_surfaceState == State::Fullscreen)
        && stateGeometry.isValid();
    const QSizeF targetImplicitSize = useStateGeometry
        ? stateGeometry.size()
        : QSizeF(m_surfaceItem->implicitWidth(), m_surfaceItem->implicitHeight());
    const bool hasValidTargetImplicitSize =
        targetImplicitSize.width() > 0 && targetImplicitSize.height() > 0;
    if (!hasValidTargetImplicitSize) {
        qCCritical(lcTlSurface) << "Invalid target implicit size, skip transition animation"
                                    << "targetImplicit=" << targetImplicitSize;
    }

    const bool needImplicitSizeTransition = !auxiliaryItemsSuppressed()
        && hasValidTargetImplicitSize && (parentItem() != nullptr)
        && (!qFuzzyCompare(implicitWidth() + 1.0, targetImplicitSize.width() + 1.0)
            || !qFuzzyCompare(implicitHeight() + 1.0, targetImplicitSize.height() + 1.0));

    if (needImplicitSizeTransition) {
        const QRectF fromGeometry(position(), size());
        QRectF toGeometry;
        if (useStateGeometry) {
            // Maximized/fullscreen handoff: expand into the state geometry itself, so
            // the wrapper lands exactly on the maximized/fullscreen rect.
            toGeometry = stateGeometry;
        } else {
            // XWayland clients manage their own position; respect it and don't shift.
            // For all other types, keep the center fixed so the window expands from center.
            const QPointF toTopLeft = (m_type == Type::XWayland)
                ? fromGeometry.topLeft()
                : fromGeometry.center()
                    - QPointF(targetImplicitSize.width() / 2.0, targetImplicitSize.height() / 2.0);
            toGeometry = QRectF(toTopLeft, targetImplicitSize);
        }

        m_geometryAnimation =
            m_engine->createGeometryAnimation(this, fromGeometry, toGeometry, rootContainer());
        restackAuxiliaryItemAbove(m_geometryAnimation);

        bool ok = connect(m_geometryAnimation,
                          SIGNAL(ready()),
                          this,
                          SLOT(onPrelaunchGeometryAnimationReady()));
        Q_ASSERT(ok);
        ok = connect(m_geometryAnimation,
                     SIGNAL(finished()),
                     this,
                     SLOT(onPrelaunchGeometryAnimationFinished()));
        Q_ASSERT(ok);

        ok = QMetaObject::invokeMethod(m_geometryAnimation, "start");
        Q_ASSERT(ok);
    } else {
        completeSplashTransition(targetImplicitSize);
    }
}

void SurfaceWrapper::onPrelaunchGeometryAnimationReady()
{
    Q_ASSERT(m_geometryAnimation);
    const QRectF toGeo = m_geometryAnimation->property("toGeometry").toRectF();
    // Move the wrapper to the animation's final position before revealing the real surface,
    // so the window appears exactly where the animation ended (no position jump).
    setPosition(toGeo.topLeft());
    // Only a normal window owns its normalGeometry; maximized/fullscreen states
    // must not overwrite it with the state rect.
    if (m_surfaceState == State::Normal)
        setNormalGeometry(toGeo);

    completeSplashTransition(toGeo.size(), true);
}

void SurfaceWrapper::onPrelaunchGeometryAnimationFinished()
{
    Q_ASSERT(m_geometryAnimation);
    m_geometryAnimation->disconnect(this);
    m_geometryAnimation->deleteLater();
    m_geometryAnimation = nullptr;

    if (m_decoration)
        m_decoration->setVisible(true);
}

void SurfaceWrapper::completeSplashTransition(const QSizeF &targetImplicitSize, bool hideDecoration)
{
    setImplicitSize(targetImplicitSize.width(), targetImplicitSize.height());
    connect(m_surfaceItem, &WSurfaceItem::implicitWidthChanged, this, [this] {
        setImplicitWidth(m_surfaceItem->implicitWidth());
    });
    connect(m_surfaceItem, &WSurfaceItem::implicitHeightChanged, this, [this] {
        setImplicitHeight(m_surfaceItem->implicitHeight());
    });
    connect(m_surfaceItem,
            &WSurfaceItem::boundingRectChanged,
            this,
            &SurfaceWrapper::updateBoundingRect);
    // setNoDecoration not called updateTitleBar when type is SplashScreen
    updateTitleBar();
    if (m_decoration) {
        if (hideDecoration)
            m_decoration->setVisible(false);
        m_decoration->stackBefore(m_surfaceItem);
    }

    if (m_type == Type::XWayland
        && (m_surfaceState == State::Maximized || m_surfaceState == State::Fullscreen)) {
        QMetaObject::invokeMethod(
            this,
            [this] {
                if (m_wrapperAboutToRemove || !m_surfaceItem)
                    return;
                updateSurfaceSizeRatio();
                const QRectF stateGeometry = targetGeometryForState(m_surfaceState);
                if (stateGeometry.isValid()) {
                    setPosition(alignToPixelGrid(stateGeometry.topLeft()));
                    resize(stateGeometry.size());
                }
            },
            Qt::QueuedConnection);
    }
    Q_ASSERT(m_prelaunchSplash);
    m_prelaunchSplash->setVisible(false);
    m_prelaunchSplash->deleteLater();
    m_prelaunchSplash = nullptr;
    m_prelaunchFrameGeometry.reset();
    Q_EMIT prelaunchSplashChanged();
    Q_EMIT presentationFrameGeometryChanged();
    m_surfaceItem->setVisible(true);

    // Now that the splash is hidden and deleted, the surface can be considered active if it's
    // mapped
    updateHasActiveCapability(ActiveControlState::MappedOrSplash, surface() && surface()->mapped());
}

WSurface *SurfaceWrapper::surface() const
{
    if (!m_shellSurface)
        return nullptr;
    auto *surf = m_shellSurface->surface();
    return surf;
}

WToplevelSurface *SurfaceWrapper::shellSurface() const
{
    return m_shellSurface;
}

WSurfaceItem *SurfaceWrapper::surfaceItem() const
{
    return m_surfaceItem;
}

QQuickItem *SurfaceWrapper::prelaunchSplash() const
{
    return m_prelaunchSplash;
}

QVariant SurfaceWrapper::appIcon() const
{
    return m_appIcon ? QVariant::fromValue(m_appIcon.get()) : QVariant();
}

QString SurfaceWrapper::appId() const
{
    // TODO: Need to consider `engineName` to ensure the uniqueness of appid.
    if (!m_appId.isEmpty())
        return m_appId;
    // TODO: consider to use "xdg-shell/" + m_shellSurface->appId(), need dde-shell adaptation
    if (m_shellSurface)
        return m_shellSurface->appId();
    return QString();
}

bool SurfaceWrapper::resize(const QSizeF &size, bool tryExec)
{
    // No surfaceItem in prelaunch mode, and proxy wrappers must not resize the shared surface
    if (!m_surfaceItem || m_isProxy)
        return false;

    return m_surfaceItem->resizeSurface(size, tryExec);
}

void SurfaceWrapper::close()
{
    if (m_type == Type::SplashScreen) {
        // For splash screens, emit a signal to request closure
        Q_EMIT splashCloseRequested();
    } else if (m_shellSurface) {
        // For normal surfaces, call the shell surface's close method
        m_shellSurface->close();
    }
}

QRectF SurfaceWrapper::titlebarGeometry() const
{
    return m_titleBar ? QRectF({ 0, 0 }, m_titleBar->size()) : QRectF();
}

QRectF SurfaceWrapper::boundingRect() const
{
    return m_boundedRect;
}

QRectF SurfaceWrapper::normalGeometry() const
{
    return m_normalGeometry;
}

QRectF SurfaceWrapper::normalGeometryArea() const
{
    return m_normalGeometryArea;
}

QSizeF SurfaceWrapper::placementSize() const
{
    if (const auto *item = surfaceItem();
        item && item->implicitWidth() > 0 && item->implicitHeight() > 0) {
        return QSizeF(item->implicitWidth(), item->implicitHeight());
    }

    return m_normalGeometry.size();
}

QPointF SurfaceWrapper::mapFromSurface(const QPointF &surfacePoint) const
{
    // WSurfaceItem::mapFromSurface() already folds the content geometry offset
    // (CSD margins / window geometry) and paddings (SSD titlebar) into a
    // surface-item-local point. Add the item's position within the wrapper.
    if (!m_surfaceItem)
        return surfacePoint;
    const QPointF itemPos = m_surfaceItem->mapFromSurface(surfacePoint);
    return QPointF(m_surfaceItem->x() + itemPos.x(), m_surfaceItem->y() + itemPos.y());
}

void SurfaceWrapper::moveNormalGeometryInOutput(const QPointF &position)
{
    QPointF alignedPosition = alignToPixelGrid(position);
    setNormalGeometry(QRectF(alignedPosition, m_normalGeometry.size()));
    if (m_surfaceState != State::Normal)
        return;

    if (m_geometryAnimation)
        m_geometryAnimation->setProperty("toGeometry", m_normalGeometry);
    else
        setPosition(alignedPosition);
}

std::optional<QRectF> SurfaceWrapper::moveToArea(const QRectF &newArea)
{
    // m_normalGeometryArea is the area the rect was last arranged for; an empty
    // one means the rect has no area to be mapped from (a surface that was never
    // arranged, or a non-migratable type below), so there is nothing to do.
    if (m_wrapperAboutToRemove || m_normalGeometry.isEmpty() || m_normalGeometryArea.isEmpty()
        || newArea.isEmpty() || m_normalGeometryArea == newArea) {
        return std::nullopt;
    }
    const QRectF oldArea = m_normalGeometryArea;
    // Popups are placed relative to their parent and layer surfaces cover a
    // whole output: neither owns a restore rect that survives the change.
    switch (type()) {
    case Type::Layer:
    case Type::XdgPopup:
    case Type::InputPopup:
    case Type::LockScreen:
        return std::nullopt;
    default:
        break;
    }

    const QRectF migrated = Placement::moveToArea(m_normalGeometry, oldArea, newArea);
    const QRectF aligned(alignToPixelGrid(migrated.topLeft()), migrated.size());

    // From here on the restore rect belongs to newArea, whether or not it is
    // visible: mapping it again from oldArea would apply the change twice, and a
    // rect that happens to map onto its own position cannot be recognized as
    // already migrated.
    if (aligned == m_normalGeometry) {
        m_normalGeometryArea = newArea;
        return aligned;
    }

    if (!isNormal()) {
        // Maximized/fullscreen/tiled: only the hidden restore rect moves, the
        // arrange that follows the topology change recomputes the visible one.
        setNormalGeometry(aligned);
        m_normalGeometryArea = newArea;
        return aligned;
    }

    // Normal: the restore rect is the live geometry, so move and, when it no
    // longer fits, resize the window now. resize() only asks the client for the
    // new size -- synchronous for an X11 client, a configure a Wayland client may
    // answer late (or not at all) -- so the wrapper item keeps its current size
    // until that commit lands. applyGeometry() only reports whether there is a
    // surface item to move at all: it never reports whether the client accepted the
    // size.
    if (!applyGeometry(aligned)) {
        // No surface item (yet), so there is nothing to move: only the restore
        // rect can be written, and it has to be the rect this function reports as
        // applied. Recording the new area below while leaving a size that no
        // longer fits in place would describe a rect that still overflows newArea
        // and, since its area is already the new one, could never be migrated
        // again.
        setNormalGeometry(aligned);
    }

    // applyGeometry() moved the item, and the resulting geometryChange() may
    // have rewritten m_normalGeometry with the item's real (old) size; record the
    // area afterwards so it describes the rect that is actually stored.
    m_normalGeometryArea = newArea;
    return aligned;
}

void SurfaceWrapper::setNormalGeometry(const QRectF &newNormalGeometry)
{
    if (m_normalGeometry == newNormalGeometry)
        return;
    m_normalGeometry = newNormalGeometry;
    Q_EMIT normalGeometryChanged();
}

void SurfaceWrapper::setNormalGeometryArea(const QRectF &area)
{
    if (area.isEmpty() || area == m_normalGeometryArea)
        return;

    m_normalGeometryArea = area;
}

QRectF SurfaceWrapper::maximizedGeometry() const
{
    return m_maximizedGeometry;
}

void SurfaceWrapper::setMaximizedGeometry(const QRectF &newMaximizedGeometry)
{
    if (m_wrapperAboutToRemove)
        return;
    if (m_maximizedGeometry == newMaximizedGeometry)
        return;
    m_maximizedGeometry = newMaximizedGeometry;
    // This geometry change might be caused by a change in the output size due to screen scaling.
    // Ensure that the surfaceSizeRatio is updated before modifying the window size
    // to avoid incorrect sizing of Xwayland windows.
    updateSurfaceSizeRatio();

    if (m_surfaceState == State::Maximized && !m_geometryAnimation) {
        setPosition(newMaximizedGeometry.topLeft());
        resize(newMaximizedGeometry.size());
    } else if (m_surfaceState == State::Maximized && m_geometryAnimation) {
        // Retarget the running animation; GeometryAnimation exposes toGeometry.
        m_geometryAnimation->setProperty("toGeometry", newMaximizedGeometry);
    }

    Q_EMIT maximizedGeometryChanged();
}

QRectF SurfaceWrapper::fullscreenGeometry() const
{
    return m_fullscreenGeometry;
}

void SurfaceWrapper::setFullscreenGeometry(const QRectF &newFullscreenGeometry)
{
    if (m_wrapperAboutToRemove)
        return;
    if (m_fullscreenGeometry == newFullscreenGeometry)
        return;
    m_fullscreenGeometry = newFullscreenGeometry;
    // This geometry change might be caused by a change in the output size due to screen scaling.
    // Ensure that the surfaceSizeRatio is updated before modifying the window size
    // to avoid incorrect sizing of Xwayland windows.
    updateSurfaceSizeRatio();

    if (m_surfaceState == State::Fullscreen && !m_geometryAnimation) {
        setPosition(newFullscreenGeometry.topLeft());
        resize(newFullscreenGeometry.size());
    } else if (m_surfaceState == State::Fullscreen && m_geometryAnimation) {
        // Retarget the running animation; GeometryAnimation exposes toGeometry.
        m_geometryAnimation->setProperty("toGeometry", newFullscreenGeometry);
    }

    Q_EMIT fullscreenGeometryChanged();

    updateClipRect();
}

QRectF SurfaceWrapper::tilingGeometry() const
{
    return m_tilingGeometry;
}

void SurfaceWrapper::setTilingGeometry(const QRectF &newTilingGeometry)
{
    if (m_wrapperAboutToRemove)
        return;
    if (m_tilingGeometry == newTilingGeometry)
        return;
    m_tilingGeometry = newTilingGeometry;
    // This geometry change might be caused by a change in the output size due to screen scaling.
    // Ensure that the surfaceSizeRatio is updated before modifying the window size
    // to avoid incorrect sizing of Xwayland windows.
    updateSurfaceSizeRatio();

    if (m_surfaceState == State::Tiling) {
        setPosition(newTilingGeometry.topLeft());
        resize(newTilingGeometry.size());
    }

    Q_EMIT tilingGeometryChanged();
}

bool SurfaceWrapper::positionAutomatic() const
{
    return m_positionAutomatic;
}

void SurfaceWrapper::setPositionAutomatic(bool newPositionAutomatic)
{
    if (m_positionAutomatic == newPositionAutomatic)
        return;
    m_positionAutomatic = newPositionAutomatic;
    Q_EMIT positionAutomaticChanged();
}

void SurfaceWrapper::resetWidth()
{
    if (m_surfaceItem)
        m_surfaceItem->resetWidth();
    QQuickItem::resetWidth();
}

void SurfaceWrapper::resetHeight()
{
    if (m_surfaceItem)
        m_surfaceItem->resetHeight();
    QQuickItem::resetHeight();
}

SurfaceWrapper::Type SurfaceWrapper::type() const
{
    return m_type;
}

SurfaceWrapper *SurfaceWrapper::parentSurface() const
{
    return m_parentSurface;
}

Output *SurfaceWrapper::ownsOutput() const
{
    return m_ownsOutput;
}

void SurfaceWrapper::setOwnsOutput(Output *newOwnsOutput)
{
    if (m_wrapperAboutToRemove)
        return;

    if (m_ownsOutput == newOwnsOutput)
        return;

    if (m_ownsOutput) {
        m_ownsOutput->removeSurface(this);
    }

    m_ownsOutput = newOwnsOutput;

    if (m_ownsOutput) {
        m_ownsOutput->addSurface(this);
    }

    Q_EMIT ownsOutputChanged();
}

void SurfaceWrapper::setOutputs(const QList<WOutput *> &outputs, bool recordDiagnostics)
{
    if (m_wrapperAboutToRemove)
        return;
    if (m_type == Type::SplashScreen) {
        m_prelaunchOutputs = outputs;
        return;
    }
    if (!surface()) {
        qCDebug(lcTlSurface) << "SurfaceWrapper::setOutputs called but surface() is null!";
        return;
    }
    const auto oldOutputs = surface()->outputs();
    for (auto output : std::as_const(oldOutputs)) {
        if (outputs.contains(output)) {
            continue;
        }
        if (recordDiagnostics) {
            m_outputsDiagnostics.lastLeaveOutput = output->name();
            m_outputsDiagnostics.lastLeaveOutputEnabled = output->isEnabled();
        }
        surface()->leaveOutput(output);
        if (recordDiagnostics)
            m_outputsDiagnostics.lastLeaveEmptiedOutputs = surface()->outputs().isEmpty();
    }

    for (auto output : outputs) {
        if (oldOutputs.contains(output))
            continue;
        surface()->enterOutput(output);
    }
}

void SurfaceWrapper::noteOutputsUpdate(OutputsUpdateReason reason,
                                       int enabledOutputs,
                                       int totalOutputs,
                                       int computedOutputs)
{
    // Every lastOutputsUpdate* field is written here and nowhere else, so the
    // eight values always describe the same updateSurfaceOutputs() call.
    m_outputsDiagnostics.updateReason = reason;
    m_outputsDiagnostics.updateEnabledOutputs = enabledOutputs;
    m_outputsDiagnostics.updateTotalOutputs = totalOutputs;
    m_outputsDiagnostics.updateComputedOutputs = computedOutputs;
    m_outputsDiagnostics.updateAutomatic = positionAutomatic();
}

const QList<WOutput *> &SurfaceWrapper::outputs() const
{
    if (m_type == Type::SplashScreen) {
        return m_prelaunchOutputs;
    }
    if (!surface()) {
        static const QList<WOutput *> empty;
        return empty;
    }
    return surface()->outputs();
}

QRectF SurfaceWrapper::geometry() const
{
    return QRectF(position(), size());
}

SurfaceWrapper::State SurfaceWrapper::previousSurfaceState() const
{
    return m_previousSurfaceState;
}

SurfaceWrapper::State SurfaceWrapper::surfaceState() const
{
    return m_surfaceState;
}

bool SurfaceWrapper::checkSetSurfaceState(State newSurfaceState, bool allowRetarget)
{
    if (m_wrapperAboutToRemove)
        return false;

    if (m_geometryAnimation && !allowRetarget)
        return false;

    if (m_surfaceState == newSurfaceState)
        return false;

    if (m_isSnapMask && (newSurfaceState == State::Maximized || newSurfaceState == State::Tiling))
        return false;

    auto *root = rootContainer();
    if (!root || root->filterSurfaceStateChange(this, newSurfaceState, m_surfaceState))
        return false;

    return true;
}

bool SurfaceWrapper::shouldUpdateNormalGeometry() const
{
    if (!isNormal() || m_geometryAnimation)
        return false;

    auto *xdgSurface = qobject_cast<WXdgToplevelSurface *>(m_shellSurface.data());
    if (!xdgSurface || !surface())
        return true;

    if (!surface()->mapped()) {
        return !xdgSurface->handle()->requested.maximized
            && !xdgSurface->handle()->requested.fullscreen;
    }

    return !xdgSurface->handle()->current.maximized
        && !xdgSurface->handle()->current.fullscreen;
}

void SurfaceWrapper::requestSurfaceState(State newSurfaceState, bool animate)
{
    if (!checkSetSurfaceState(newSurfaceState, animate)) {
        syncXWaylandShellState();
        return;
    }

    if (auto *root = rootContainer())
        root->endInteractiveMoveResize(this);

    // The exposed state changes immediately, but when animating the shell
    // surface is only notified at the animation's first frame: the animation
    // captures its snapshot of the old content there, and notifying earlier
    // makes the client resize before that snapshot, which flickers the first
    // frame.
    abortGeometryAnimation();
    setSurfaceStateValue(newSurfaceState);

    if (animate) {
        const QRectF targetGeometry = targetGeometryForState(newSurfaceState);
        if (targetGeometry.isValid() && isVisible() && !m_sessionVisibilityChanging
            && geometryAnimationEnabled(newSurfaceState)
            && startStateChangeAnimation(targetGeometry)) {
            return;
        }
    }

    applySurfaceState();
}

void SurfaceWrapper::setSurfaceState(State newSurfaceState)
{
    requestSurfaceState(newSurfaceState, true);
}

void SurfaceWrapper::setSurfaceStateDirectly(State newSurfaceState)
{
    requestSurfaceState(newSurfaceState, false);
}

QRectF SurfaceWrapper::targetGeometryForState(State state) const
{
    switch (state) {
    case State::Maximized:
        return m_maximizedGeometry;
    case State::Fullscreen:
        return m_fullscreenGeometry;
    case State::Normal:
        return m_normalGeometry;
    case State::Tiling:
        return m_tilingGeometry;
    default:
        return QRectF();
    }
}

bool SurfaceWrapper::applyGeometry(const QRectF &targetGeometry)
{
    if (!resize(targetGeometry.size(), true))
        return false;

    setPosition(alignToPixelGrid(targetGeometry.topLeft()));
    resize(targetGeometry.size());
    return true;
}

bool SurfaceWrapper::applySurfaceState()
{
    // Single place that lands a state without an animation: shell notification,
    // then geometry. Idempotent, so it is also safe as the animation fallback.
    applyShellSurfaceState();

    const QRectF targetGeometry = targetGeometryForState(m_surfaceState);
    if (targetGeometry.isValid())
        return applyGeometry(targetGeometry);

    if (m_surfaceState == State::Normal)
        resetXdgToplevelSize();
    return true;
}

void SurfaceWrapper::abortGeometryAnimation()
{
    if (m_geometryAnimation) {
        m_geometryAnimation->disconnect(this);
        m_geometryAnimation->deleteLater();
        m_geometryAnimation = nullptr;
    }
}

void SurfaceWrapper::resetXdgToplevelSize()
{
    // XdgToplevel has no stored normal geometry to fall back to, so reset the
    // configured size to let the client re-negotiate it.
    if (m_type == Type::XdgToplevel && m_shellSurface)
        m_shellSurface->resize(QSize(0, 0));
}

QBindable<SurfaceWrapper::State> SurfaceWrapper::bindableSurfaceState()
{
    return &m_surfaceState;
}

bool SurfaceWrapper::isNormal() const
{
    return m_surfaceState == State::Normal;
}

bool SurfaceWrapper::isMaximized() const
{
    return m_surfaceState == State::Maximized;
}

bool SurfaceWrapper::isMinimized() const
{
    return m_minimized;
}

bool SurfaceWrapper::isTiling() const
{
    return m_surfaceState == State::Tiling;
}

bool SurfaceWrapper::isAnimationRunning() const
{
    return m_geometryAnimation;
}

bool SurfaceWrapper::isWindowAnimationRunning() const
{
    return !m_windowAnimation.isNull();
}

void SurfaceWrapper::destroy()
{
    invalidate();
    if (!isWindowAnimationRunning())
        deleteLater();
    // else delete this in Animation(for window close animation) finish
}

bool SurfaceWrapper::isAboutToRemove() const
{
    return m_wrapperAboutToRemove;
}

bool SurfaceWrapper::acceptKeyboardFocus() const
{
    return m_focusControlStates.testFlag(FocusControlState::AcceptKeyboardFocus);
}

void SurfaceWrapper::setAcceptKeyboardFocus(bool accept)
{
    if (acceptKeyboardFocus() == accept)
        return;

    updateFocusControlState(FocusControlState::AcceptKeyboardFocus, accept);
}

bool SurfaceWrapper::isActivated() const
{
    return m_isActivated;
}

bool SurfaceWrapper::attention() const
{
    return m_attention;
}

bool SurfaceWrapper::setAttention(bool attention)
{
    if (m_attention == attention)
        return true;
    if (attention && m_isActivated) {
        qCWarning(lcTlSurface) << "setAttention(true) ignored: surface is already activated";
        return false;
    }
    m_attention = attention;
    Q_EMIT attentionChanged();
    return true;
}

void SurfaceWrapper::setPendingActivation(WSeat *seat)
{
    m_pendingActivation = true;
    m_pendingActivationSeat = seat;
}

bool SurfaceWrapper::takePendingActivation(WSeat *&seat)
{
    if (!m_pendingActivation)
        return false;
    m_pendingActivation = false;
    seat = m_pendingActivationSeat.data();
    m_pendingActivationSeat.clear();
    return true;
}

bool SurfaceWrapper::isInputPopupLike() const
{
    return m_type == Type::InputPopup || m_isIMCandidatePanel;
}

bool SurfaceWrapper::isIMCandidatePanel() const
{
    return m_isIMCandidatePanel;
}

QString SurfaceWrapper::layerScope() const
{
    if (type() != Type::Layer)
        return {};
    auto *layerSurface = qobject_cast<WLayerSurface *>(m_shellSurface);
    if (!layerSurface)
        return {};
    return layerSurface->scope();
}

bool SurfaceWrapper::isLaunchpad() const
{
    return layerScope() == LaunchpadScope;
}

bool SurfaceWrapper::isQuickLaunchpad() const
{
    return layerScope() == QuickLaunchpadScope;
}

bool SurfaceWrapper::isDesktop() const
{
    return layerScope() == DesktopScope;
}

void SurfaceWrapper::setIMCandidatePanel(bool isIMCandidatePanel)
{
    if (m_isIMCandidatePanel == isIMCandidatePanel)
        return;
    m_isIMCandidatePanel = isIMCandidatePanel;
    updateShowOnAllWorkspace();
    if (isIMCandidatePanel) {
        // Forced while promoted; remember what we forced so un-promotion only
        // restores the flags we changed.
        if (!m_skipSwitcher) {
            m_skipSwitcherByIMCandidatePanel = true;
            setSkipSwitcher(true);
        }
        if (!m_skipMutiTaskView) {
            m_skipMutiTaskViewByIMCandidatePanel = true;
            setSkipMutiTaskView(true);
        }
    } else {
        if (m_skipSwitcherByIMCandidatePanel) {
            m_skipSwitcherByIMCandidatePanel = false;
            setSkipSwitcher(false);
        }
        if (m_skipMutiTaskViewByIMCandidatePanel) {
            m_skipMutiTaskViewByIMCandidatePanel = false;
            setSkipMutiTaskView(false);
        }
    }
    applyStackingLayer();
    Q_EMIT isIMCandidatePanelChanged();
}

bool SurfaceWrapper::isSnapMask() const
{
    return m_isSnapMask;
}

void SurfaceWrapper::setSnapMask(bool snapMask)
{
    if (m_isSnapMask == snapMask)
        return;
    m_isSnapMask = snapMask;
    updateShowOnAllWorkspace();
    applyStackingLayer();
    Q_EMIT snapMaskChanged();
    updateSizeCapabilities();
}

void SurfaceWrapper::setNoDecoration(bool newNoDecoration)
{
    if (m_wrapperAboutToRemove)
        return;

    if (m_noDecoration == newNoDecoration)
        return;

    m_noDecoration = newNoDecoration;
    setNoCornerRadius(newNoDecoration);

    updateDecoration();
}

void SurfaceWrapper::updateDecoration()
{
    if (m_type != Type::SplashScreen)
        updateTitleBar();

    if (m_noDecoration) {
        Q_ASSERT(m_decoration);
        m_decoration->disconnect(this);
        m_decoration->deleteLater();
        m_decoration = nullptr;
    } else {
        Q_ASSERT(!m_decoration);
        Q_ASSERT(m_surfaceItem || m_prelaunchSplash);
        m_decoration = m_engine->createDecoration(this, this);
        m_decoration->stackBefore(m_surfaceItem ? m_surfaceItem : m_prelaunchSplash);
        connect(m_decoration, &QQuickItem::xChanged, this, &SurfaceWrapper::updateBoundingRect);
        connect(m_decoration, &QQuickItem::yChanged, this, &SurfaceWrapper::updateBoundingRect);
        connect(m_decoration, &QQuickItem::widthChanged, this, &SurfaceWrapper::updateBoundingRect);
        connect(m_decoration,
                &QQuickItem::heightChanged,
                this,
                &SurfaceWrapper::updateBoundingRect);
    }

    updateBoundingRect();
    Q_EMIT noDecorationChanged();
}

void SurfaceWrapper::updateTitleBar()
{
    if (m_wrapperAboutToRemove)
        return;

    // No surfaceItem in prelaunch mode -> early return
    if (!m_surfaceItem)
        return;

    if (noTitleBar() == !m_titleBar)
        return;

    if (m_titleBar) {
        m_titleBar->disconnect(this);
        m_titleBar->deleteLater();
        m_titleBar = nullptr;
    } else {
        m_titleBar = m_engine->createTitleBar(this, m_surfaceItem);
        m_titleBar->setZ(static_cast<int>(WSurfaceItem::ZOrder::ContentItem));
        connect(m_titleBar, &QQuickItem::heightChanged, this, &SurfaceWrapper::syncTitleBarPadding);
    }

    syncTitleBarPadding();
    Q_EMIT noTitleBarChanged();
}

void SurfaceWrapper::syncTitleBarPadding()
{
    m_surfaceItem->setTopPadding(m_titleBar ? m_titleBar->height() : 0);

    // A maximized/fullscreen/tiled window keeps its frame on the state rect, so a title bar
    // that appears or goes away later must re-apply it; an animation lands the rect itself.
    // applied == state only holds because applyShellSurfaceState()'s single caller lands it.
    const QRectF stateGeometry = targetGeometryForState(m_surfaceState);
    if (!m_isProxy && m_surfaceState != State::Normal && m_appliedSurfaceState == m_surfaceState
        && !m_geometryAnimation && stateGeometry.isValid()) {
        applyGeometry(stateGeometry);
    }
}

void SurfaceWrapper::setBoundedRect(const QRectF &newBoundedRect)
{
    if (m_boundedRect == newBoundedRect)
        return;
    m_boundedRect = newBoundedRect;
    Q_EMIT boundingRectChanged();
}

void SurfaceWrapper::updateBoundingRect()
{
    QRectF rect(QRectF(QPointF(0, 0), size()));
    if (m_surfaceItem)
        rect |= m_surfaceItem->boundingRect();

    if (!m_decoration || !m_visibleDecoration) {
        setBoundedRect(rect);
        return;
    }

    const QRectF dr(m_decoration->position(), m_decoration->size());
    setBoundedRect(dr | rect);
}

bool SurfaceWrapper::renderingEnabled() const { return m_renderingEnabled; }

void SurfaceWrapper::syncRenderingState()
{
    updateEffectiveEnabled();
    if (!m_surfaceItem)
        return;
    auto flags = m_surfaceItem->flags();
    if (!m_renderingEnabled && !flags.testFlag(WSurfaceItem::NonLive)) {
        m_liveSuppressed = true;
        m_surfaceItem->setFlags(flags | WSurfaceItem::NonLive);
    } else if (m_renderingEnabled && m_liveSuppressed) {
        m_liveSuppressed = false;
        m_surfaceItem->setFlags(flags & ~WSurfaceItem::NonLive);
    }
}

void SurfaceWrapper::retireAnimation(QPointer<QQuickItem> &animation)
{
    if (!animation)
        return;
    disconnect(animation, nullptr, this, nullptr);
    animation->setVisible(false);
    animation->setEnabled(false);
    for (auto *content : animation->findChildren<WSurfaceItemContent *>())
        content->setLive(false);
    animation->setParentItem(nullptr);
    animation->deleteLater();
    animation = nullptr;
}

bool SurfaceWrapper::auxiliaryItemsSuppressed() const
{
    return !m_renderingEnabled || m_sessionVisibilityChanging || m_hiddenByLockScreen;
}

void SurfaceWrapper::suspendAnimations()
{
    const bool geometryPending = m_geometryAnimation;
    const bool windowPending = isWindowAnimationRunning();
    retireAnimation(m_geometryAnimation);
    retireAnimation(m_windowAnimation);
    retireAnimation(m_minimizeAnimation);
    retireAnimation(m_showDesktopAnimation);
    m_windowTransitionPending = false;
    m_windowTransition->resetWindowTransition();
    setXwaylandPositionFromSurface(true);
    if (geometryPending && !m_isProxy && !m_wrapperAboutToRemove && WaylandServer::instance()) {
        if (m_prelaunchSplash && surface() && surface()->mapped() && m_surfaceItem->isReady())
            startPrelaunchSplashHideSequence();
        else
            applySurfaceState();
    }
    if (windowPending)
        Q_EMIT windowAnimationRunningChanged();
    if (m_wrapperAboutToRemove)
        deleteLater();
}

void SurfaceWrapper::setInputAllowed(bool allowed)
{
    if (m_inputAllowed == allowed)
        return;
    m_inputAllowed = allowed;
    updateEffectiveEnabled();
}

void SurfaceWrapper::updateEffectiveEnabled()
{
    QQuickItem::setEnabled(computeSurfaceEffectiveEnabled(m_renderingEnabled, m_inputAllowed));
}

void SurfaceWrapper::setRenderingEnabled(bool enabled)
{
    QScopedValueRollback<bool> visibilityChanging(m_sessionVisibilityChanging, true);
    const bool changed = m_renderingEnabled != enabled;
    m_renderingEnabled = enabled;
    syncRenderingState();
    if (!enabled)
        setVisible(false);
    if (changed || !enabled)
        suspendAnimations();
    if (changed)
        Q_EMIT renderingEnabledChanged();
    updateVisible();
}

bool SurfaceWrapper::expectedVisible() const
{
    // A pure splash must not depend on its child's effective visibility:
    // hiding this wrapper also hides that child, preventing later restoration.
    const bool splash = m_prelaunchSplash
        && (m_type == Type::SplashScreen || m_prelaunchSplash->isVisible());
    SurfaceVisibilityInputs in;
    in.aboutToRemove = m_wrapperAboutToRemove;
    in.renderingEnabled = m_renderingEnabled;
    in.mapped = surface() && surface()->mapped();
    in.splashVisible = splash;
    in.minimized = isMinimized();
    in.hiddenByWorkspace = m_hideByWorkspace;
    in.showOnAllWorkspace = showOnAllWorkspace();
    in.hiddenByShowDesk = m_hiddenByShowDesk;
    in.socketEnabled = m_socketEnabled;
    in.confirmHideByLockScreen = m_confirmHideByLockScreen;
    in.hiddenByLockScreen = m_hiddenByLockScreen;
    in.hasInputPopupParent = (m_type != Type::InputPopup || m_parentSurface != nullptr);
    in.previewing = m_previewing;
    return computeSurfaceVisible(in);
}

void SurfaceWrapper::updateVisible()
{
    if (m_wrapperAboutToRemove)
        return;
    setVisible(expectedVisible());
}

void SurfaceWrapper::updateClipRect()
{
    if (!clip() || !window())
        return;
    auto rw = qobject_cast<WOutputRenderWindow *>(window());
    Q_ASSERT(rw);
    rw->markItemClipRectDirty(this);
}

void SurfaceWrapper::geometryChange(const QRectF &newGeo, const QRectF &oldGeometry)
{
    QRectF newGeometry = newGeo;
    if (auto *root = rootContainer()) {
        if (root->filterSurfaceGeometryChanged(this, newGeometry, oldGeometry))
            return;
    }

    if (shouldUpdateNormalGeometry()) {
        setNormalGeometry(newGeometry);
    }

    if (widthValid() && heightValid()) {
        resize(newGeometry.size());
    }

    Q_EMIT geometryChanged();
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size())
        updateBoundingRect();
    updateClipRect();
}

void SurfaceWrapper::tryFlushPendingActivation()
{
    if (!m_pendingActivation)
        return;

    if (!hasInitialized()) {
        connect(this,
                &SurfaceWrapper::initializedChanged,
                this,
                &SurfaceWrapper::tryFlushPendingActivation,
                Qt::SingleShotConnection);
        return;
    }

    WSeat *seat = nullptr;
    if (takePendingActivation(seat))
        WaylandServer::instance()->forceActivateSurface(this, Qt::OtherFocusReason, seat);
}

void SurfaceWrapper::startWindowTransition()
{
    if (auxiliaryItemsSuppressed())
        return;
    if (!m_windowTransition->active()) {
        m_windowTransitionPending = false;
        if (m_windowAnimation) {
            m_windowAnimation->disconnect(this);
            m_windowAnimation->deleteLater();
            m_windowAnimation = nullptr;
            Q_EMIT windowAnimationRunningChanged();
        }
        return;
    }
    m_windowTransitionPending = true;

    if (!m_windowAnimation) {
        auto globalRectOpt = m_windowTransition->globalRect();
        if (!globalRectOpt) {
            // Origin wrapper or its surface item is gone — fall back to default.
            m_windowTransitionPending = false;
            m_windowTransition->resetWindowTransition();
            createNewOrClose(OPEN_ANIMATION);
            return;
        }

        beginWindowTransition(OPEN_ANIMATION, *globalRectOpt,
                              QRectF()); // will update later
    }

    restackWindowAnimationAbove();

    // Wait until the surface item reports ready before computing the target
    // geometry.
    if (!m_surfaceItem->isReady()) {
        connect(m_surfaceItem,
                &WSurfaceItem::readyChanged,
                this,
                &SurfaceWrapper::startWindowTransition,
                Qt::SingleShotConnection);
        return;
    }

    // Defer to the next event-loop iteration so that the window's final
    // position and size has set before we sample them.
    QMetaObject::invokeMethod(this,
                              &SurfaceWrapper::finishWindowTransitionOpen,
                              Qt::QueuedConnection);
}

void SurfaceWrapper::finishWindowTransitionOpen()
{
    m_windowTransitionPending = false;
    if (!m_windowAnimation)
        return;
    // The surface may have unmapped while we were waiting. Drop the
    // component we created above so it does not block a later close path.
    if (!m_renderingEnabled || m_wrapperAboutToRemove || !surface() || !surface()->mapped()) {
        if (m_windowAnimation) {
            m_windowAnimation->deleteLater();
            m_windowAnimation = nullptr;
        }
        m_windowTransition->endAnimation(false);
        return;
    }

    // For maximized/fullscreen the target is the state geometry.
    const QRectF stateGeometry = targetGeometryForState(m_surfaceState);
    const bool useStateGeometry =
        (m_surfaceState == State::Maximized || m_surfaceState == State::Fullscreen)
        && stateGeometry.isValid();
    const QRectF toGeometry = useStateGeometry ? stateGeometry : QRectF(position(), size());

    m_windowAnimation->setProperty("toGeometry", toGeometry);

    if (WaylandServer::instance()->noAnimation()
        || !windowAnimationEnabled(OPEN_ANIMATION)) {
        onShowAnimationFinished();
        return;
    }
    bool ok = connect(m_windowAnimation, SIGNAL(finished()), this, SLOT(onShowAnimationFinished()));
    Q_ASSERT(ok);
    ok = QMetaObject::invokeMethod(m_windowAnimation, "start");
    Q_ASSERT(ok);
    Q_EMIT windowAnimationRunningChanged();
}

void SurfaceWrapper::startWindowCloseTransition()
{
    if (auxiliaryItemsSuppressed())
        return;
    Q_ASSERT(m_windowTransition->active());

    auto globalRectOpt = m_windowTransition->globalRect();
    if (!globalRectOpt) {
        // Origin wrapper or its surface item is gone — fall back to default.
        m_windowTransition->resetWindowTransition();
        createNewOrClose(CLOSE_ANIMATION);
        return;
    }

    beginWindowTransition(CLOSE_ANIMATION, QRectF(position(), size()), *globalRectOpt);

    restackWindowAnimationAbove();

    if (WaylandServer::instance()->noAnimation()
        || !windowAnimationEnabled(CLOSE_ANIMATION)) {
        onHideAnimationFinished();
        return;
    }

    bool ok = connect(m_windowAnimation, SIGNAL(finished()), this, SLOT(onHideAnimationFinished()));
    Q_ASSERT(ok);
    ok = QMetaObject::invokeMethod(m_windowAnimation, "start");
    Q_ASSERT(ok);
    Q_EMIT windowAnimationRunningChanged();
}

void SurfaceWrapper::beginWindowTransition(int direction,
                                           const QRectF &fromGeometry,
                                           const QRectF &toGeometry)
{
    m_windowTransition->begin();

    m_windowAnimation = m_engine->createWindowTransition(this,
                                                         fromGeometry,
                                                         toGeometry,
                                                         rootContainer(),
                                                         m_windowTransition->sourceSurface(),
                                                         direction);
}

void SurfaceWrapper::createNewOrClose(uint direction)
{
    if (auxiliaryItemsSuppressed())
        return;
    if (!m_windowAnimationEnabled)
        return;

    if (m_windowAnimation || m_windowTransitionPending)
        return;

    if (!rootContainer())
        return;

    if (direction == OPEN_ANIMATION && m_windowTransition->active()) {
        startWindowTransition();
        return;
    }

    if (direction == CLOSE_ANIMATION && m_windowTransition->active()) {
        startWindowCloseTransition();
        return;
    }

    switch (m_type) {
    case Type::SplashScreen:
        [[fallthrough]];
    case Type::XdgToplevel:
        [[fallthrough]];
    case Type::XWayland: {
        m_windowAnimation = m_engine->createNewAnimation(this, rootContainer(), direction);
        m_windowAnimation->setProperty("enableBlur", blur());
    } break;
    case Type::Layer: {
        auto *surface = qobject_cast<WLayerSurface *>(m_shellSurface);
        auto anchor = surface->getExclusiveZoneEdge();
        if (isLaunchpad()) {
            m_windowAnimation = m_engine->createLaunchpadAnimation(this, direction, rootContainer());
        } else if (anchor != WLayerSurface::AnchorType::None) {
            m_windowAnimation = m_engine->createLayerShellAnimation(this, rootContainer(), direction);
            m_windowAnimation->setProperty("position", QVariant::fromValue(anchor));
            m_windowAnimation->setProperty("enableBlur", blur());
        } else {
            // NOTE: missing fullscreen window animation, so hide window now.
            if (m_hideByLockScreen) {
                m_confirmHideByLockScreen = true;
                updateVisible();
            }
        }
    }; break;
    case Type::XdgPopup:
        // NOTE: check z order for XdgToplevel parent/child after support popup animation
        [[fallthrough]];
    default:
        break;
    }

    if (m_windowAnimation) {
        restackWindowAnimationAbove();
        // The animation object is created above, so the existing direct-completion
        // path (also used by noAnimation) can finish the business safely.
        if (WaylandServer::instance()->noAnimation()
            || !windowAnimationEnabled(direction)) {
            if (direction == OPEN_ANIMATION) {
                onShowAnimationFinished();
            } else {
                onHideAnimationFinished();
            }
            return;
        }
        bool ok = false;
        if (direction == OPEN_ANIMATION) {
            ok = connect(m_windowAnimation,
                         SIGNAL(finished()),
                         this,
                         SLOT(onShowAnimationFinished()));
        } else {
            ok = connect(m_windowAnimation,
                         SIGNAL(finished()),
                         this,
                         SLOT(onHideAnimationFinished()));
        }
        Q_ASSERT(ok);
        ok = QMetaObject::invokeMethod(m_windowAnimation, "start");
        Q_ASSERT(ok);

        Q_EMIT windowAnimationRunningChanged();
    }
}

void SurfaceWrapper::itemChange(ItemChange change, const ItemChangeData &data)
{
    if (change == ItemSceneChange) {
        updateSurfaceSizeRatio();
    }

    return QQuickItem::itemChange(change, data);
}

void SurfaceWrapper::setSurfaceStateValue(State newSurfaceState)
{
    if (m_wrapperAboutToRemove)
        return;

    const TileMode previousEffectiveTileMode = tileMode();
    m_previousSurfaceState.setValueBypassingBindings(m_surfaceState);
    m_surfaceState.setValueBypassingBindings(newSurfaceState);
    m_previousSurfaceState.notify();
    m_surfaceState.notify();
    // Keep m_tileMode while temporarily fullscreen so leaveFullscreen() can
    // return to State::Tiling with its tile mode intact (like m_tilingGeometry).
    if (newSurfaceState != State::Tiling && newSurfaceState != State::Fullscreen
        && m_tileMode != TileMode::None) {
        m_tileMode = TileMode::None;
    }
    if (tileMode() != previousEffectiveTileMode)
        Q_EMIT tileModeChanged();
}

void SurfaceWrapper::applyShellSurfaceState()
{
    if (m_wrapperAboutToRemove)
        return;

    if (m_appliedSurfaceState == m_surfaceState) {
        syncXWaylandShellState();
        return;
    }

    const State newSurfaceState = m_surfaceState;

    // In prelaunch mode there is no shellSurface; update state only without calling shellSurface
    // methods
    if (!m_shellSurface) {
        m_appliedSurfaceState = newSurfaceState;
        return;
    }

    setVisibleDecoration(newSurfaceState == State::Normal);
    setNoCornerRadius(newSurfaceState == State::Maximized || newSurfaceState == State::Fullscreen
                      || newSurfaceState == State::Tiling);

    switch (m_appliedSurfaceState) {
    case State::Maximized:
        m_shellSurface->setMaximize(false);
        break;
    case State::Fullscreen:
        m_shellSurface->setFullScreen(false);
        break;
    case State::Normal:
        [[fallthrough]];
    case State::Tiling:
        [[fallthrough]];
    default:
        break;
    }

    switch (newSurfaceState) {
    case State::Maximized:
        m_shellSurface->setMaximize(true);
        break;
    case State::Fullscreen:
        m_shellSurface->setFullScreen(true);
        break;
    case State::Normal:
        [[fallthrough]];
    case State::Tiling:
        [[fallthrough]];
    default:
        break;
    }

    // Before recording the state, so a padding change here does not re-apply the geometry.
    updateTitleBar();
    m_appliedSurfaceState = newSurfaceState;
    syncXWaylandShellState();
    updateVisible();
}

void SurfaceWrapper::syncXWaylandShellState()
{
    if (m_type != Type::XWayland || m_isProxy || !m_shellSurface || m_wrapperAboutToRemove)
        return;

    // Skip only the dimension currently in flight (applyShellSurfaceState()
    // will write it at the animation's first frame), while still syncing
    // unchanged dimensions and the orthogonal minimized flag immediately.
    if ((m_surfaceState == State::Maximized) == (m_appliedSurfaceState == State::Maximized))
        m_shellSurface->setMaximize(m_surfaceState == State::Maximized);
    if ((m_surfaceState == State::Fullscreen) == (m_appliedSurfaceState == State::Fullscreen))
        m_shellSurface->setFullScreen(m_surfaceState == State::Fullscreen);
    m_shellSurface->setMinimize(m_minimized);
}

void SurfaceWrapper::onAnimationReady()
{
    // abort change state if cannot resize
    if (!applySurfaceState())
        abortGeometryAnimation();
}

void SurfaceWrapper::onAnimationFinished()
{
    setXwaylandPositionFromSurface(true);
    Q_ASSERT(m_geometryAnimation);
    // The ready signal is driven by ShaderEffectSource's scheduled update.
    // Software renderers may complete the geometry animation without issuing
    // that update, so apply here as an idempotent fallback. Re-applying also
    // settles geometry that was retargeted after the ready frame.
    applySurfaceState();
    abortGeometryAnimation();
}

bool SurfaceWrapper::startStateChangeAnimation(const QRectF &targetGeometry)
{
    if (auxiliaryItemsSuppressed())
        return false;
    if (m_geometryAnimation) // animation running
        return false;

    m_geometryAnimation =
        m_engine->createGeometryAnimation(this, geometry(), targetGeometry, rootContainer());
    m_geometryAnimation->setProperty("enableBlur", blur());
    restackAuxiliaryItemAbove(m_geometryAnimation);
    bool ok = connect(m_geometryAnimation, SIGNAL(ready()), this, SLOT(onAnimationReady()));
    Q_ASSERT(ok);
    ok = connect(m_geometryAnimation, SIGNAL(finished()), this, SLOT(onAnimationFinished()));
    Q_ASSERT(ok);

    setXwaylandPositionFromSurface(false);
    ok = QMetaObject::invokeMethod(m_geometryAnimation, "start");
    Q_ASSERT(ok);
    return ok;
}

void SurfaceWrapper::onWindowAnimationFinished()
{
    Q_ASSERT(m_windowAnimation);
    m_windowAnimation->disconnect(this);
    m_windowAnimation->deleteLater();
    m_windowAnimation = nullptr;

    // Stop pacing the transition source now that the animation is over. The
    // source itself stays referenced until the rect is done with it.
    m_windowTransition->endAnimation(m_wrapperAboutToRemove);

    Q_EMIT windowAnimationRunningChanged();

    if (m_wrapperAboutToRemove) {
        deleteLater();
    }
}

void SurfaceWrapper::onShowAnimationFinished()
{
    onWindowAnimationFinished();

    if (m_prelaunchSplash && surface() && surface()->mapped()) {
        startPrelaunchSplashHideSequence();
    }
}

void SurfaceWrapper::onHideAnimationFinished()
{
    if (m_coverContent) {
        m_coverContent->setVisible(false);
    }

    if (m_hideByLockScreen) {
        m_confirmHideByLockScreen = true;
        updateVisible();
    }

    onWindowAnimationFinished();
}

void SurfaceWrapper::onMappedChanged()
{
    if (m_wrapperAboutToRemove)
        return;

    Q_ASSERT(surface());
    bool mapped = surface()->mapped() && !m_hideByLockScreen;

    if (!m_isProxy) {
        if (mapped) {
            if (!m_prelaunchSplash) {
                createNewOrClose(OPEN_ANIMATION);
            } else {
                m_windowTransition->resetWindowTransition();
                syncPrelaunchMappedState();
                startPrelaunchSplashHideSequence();
            }
            if (m_coverContent && !m_hiddenByLockScreen) {
                m_coverContent->setVisible(true);
            }
        } else {
            createNewOrClose(CLOSE_ANIMATION);
        }
    }

    if (m_coverContent) {
        m_coverContent->setProperty("mapped", mapped);
    }

    // A workspace window that maps while the desktop is shown belongs to the
    // hidden set: setState(Show) only covers windows already mapped. Reuse
    // workspaceSurfaces() so the hidden set matches the show/cancel loops
    // exactly (scene-level surfaces, masks and popups stay visible). Proxies
    // deliberately keep their own visibility so preview/capture can still
    // sample the source window.
    if (!m_isProxy && mapped && WaylandServer::instance()
        && WaylandServer::instance()->showDesktopState() == ShowDesktop::State::Show
        && WaylandServer::instance()->outputHardware()
        && WaylandServer::instance()->outputHardware()->workspaceSurfaces().contains(this)) {
        setHiddenByShowDesk(true);
    }

    // Splash can't call onMappedChanged, just use mapped state to update
    updateHasActiveCapability(ActiveControlState::MappedOrSplash, mapped);
    updateFocusControlState(FocusControlState::Mapped, mapped);

    if (mapped)
        tryFlushPendingActivation();

    updateVisible();

#ifndef DISABLE_XWAYLAND
    if (mapped)
        scheduleActiveXWaylandRaise();
#endif
}

void SurfaceWrapper::bindVisibilitySocket(WSocket *socket)
{
    if (m_visibilitySocket == socket)
        return;
    if (m_visibilitySocket)
        disconnect(m_visibilitySocket, &WSocket::enabledChanged,
                   this, &SurfaceWrapper::onSocketEnabledChanged);
    m_visibilitySocket = socket;
    if (socket)
        connect(socket, &WSocket::enabledChanged, this, &SurfaceWrapper::onSocketEnabledChanged);
    onSocketEnabledChanged();
}

void SurfaceWrapper::onSocketEnabledChanged()
{
    m_socketEnabled = m_visibilitySocket && m_visibilitySocket->isEnabled();
    updateVisible();
}

void SurfaceWrapper::onMinimizeAnimationFinished()
{
    Q_ASSERT(m_minimizeAnimation);
    m_minimizeAnimation->disconnect(this);
    m_minimizeAnimation->deleteLater();
    m_minimizeAnimation = nullptr;
}

void SurfaceWrapper::startMinimizeAnimation(const QRectF &iconGeometry, uint direction)
{
    if (auxiliaryItemsSuppressed())
        return;

    // The minimize/restore state and visibility are already committed by the
    // caller; disabling the animation only skips the shrink/expand transition.
    if (!isEffectEnabled(direction == OPEN_ANIMATION ? EffectLevel::RestoreMinimized
                                                     : EffectLevel::Minimize)) {
        // A transition started by the opposite request would keep its snapshot
        // over the real window (hideSource) until it ends; release it so the
        // committed state shows right away.
        if (m_minimizeAnimation)
            onMinimizeAnimationFinished();
        return;
    }

    if (m_minimizeAnimation) {
        m_minimizeAnimation->setProperty("direction", direction);
        m_minimizeAnimation->setProperty("position", QVariant::fromValue(iconGeometry));
        const bool ok = QMetaObject::invokeMethod(m_minimizeAnimation, "redirect");
        Q_ASSERT(ok);
        return;
    }
    if (!WaylandServer::instance()->surfaceBelongsToCurrentSession(this))
        return;

    m_minimizeAnimation =
        m_engine->createMinimizeAnimation(this, rootContainer(), iconGeometry, direction);
    restackAuxiliaryItemAbove(m_minimizeAnimation);

    bool ok =
        connect(m_minimizeAnimation, SIGNAL(finished()), this, SLOT(onMinimizeAnimationFinished()));
    Q_ASSERT(ok);
    ok = QMetaObject::invokeMethod(m_minimizeAnimation, "start");
    Q_ASSERT(ok);
}

bool SurfaceWrapper::isHiddenByShowDesk() const
{
    return m_hiddenByShowDesk;
}

void SurfaceWrapper::setHiddenByShowDesk(bool hidden)
{
    if (m_hiddenByShowDesk == hidden)
        return;

    m_hiddenByShowDesk = hidden;
    updateVisible();
}

bool SurfaceWrapper::isLockScreenExempt() const
{
    // Shares the predicate with computeLockScreenPolicy()'s channel routing so
    // the two cannot drift; it must not depend on the current lock state, which
    // is why it uses isLockScreenPureFlagExempt() rather than the decision.
    return isLockScreenPureFlagExempt(m_type == Type::Layer,
                                      m_surfaceRole == SurfaceRole::PrivilegedOverlay);
}

void SurfaceWrapper::setHiddenByLockScreen(bool hide)
{
    if (isLockScreenExempt())
        hide = false;
    if (m_hiddenByLockScreen == hide)
        return;
    m_hiddenByLockScreen = hide;
    updateVisible();

    if (hide) {
        // The wrapper is hidden by the pure flag alone, but its auxiliary items
        // (window/geometry/minimize/show-desktop animation, launchpad cover) are
        // direct children of root, so hiding the wrapper leaves them painting at
        // the same z above the lock screen. Retire them like the mapped channel
        // does, and keep auxiliaryItemsSuppressed() true while locked so a client
        // mapping or unmapping during the lock cannot start new ones.
        suspendAnimations();
        if (m_coverContent) {
            m_coverVisibleBeforeLock = m_coverContent->isVisible();
            m_coverContent->setVisible(false);
        }
        return;
    }

    // Unlocking: animations stay retired (their source window may be gone), but
    // the launchpad cover is long-lived, so restore the visibility it had before
    // the lock instead of forcing it visible.
    if (m_coverContent)
        m_coverContent->setVisible(m_coverVisibleBeforeLock);
}

void SurfaceWrapper::setPreviewing(bool previewing)
{
    if (m_previewing == previewing)
        return;

    m_previewing = previewing;
    // Always refresh: the preview flag bypasses the minimized / show-desktop
    // terms, so visibility can change without any other input moving. A
    // coordinator refresh is not enough because setHideByWorkspace()
    // early-returns when the value is unchanged, which is exactly the case for a
    // window in the current workspace.
    updateVisible();
}

void SurfaceWrapper::setHideByLockScreen(bool hide)
{
    if (m_hideByLockScreen == hide) {
        return;
    }

    QScopedValueRollback<bool> visibilityChanging(m_sessionVisibilityChanging, true);
    m_hideByLockScreen = hide;
    m_confirmHideByLockScreen = hide;
    suspendAnimations();
    onMappedChanged();
}

void SurfaceWrapper::onShowDesktopAnimationFinished()
{
    Q_ASSERT(m_showDesktopAnimation);
    m_showDesktopAnimation->disconnect(this);
    m_showDesktopAnimation->deleteLater();
    m_showDesktopAnimation = nullptr;
    updateVisible();
}

void SurfaceWrapper::startShowDesktopAnimation(bool show)
{
    // Unlike the other entries this one commits state in the guarded branch, so
    // suppress only the animation, never the state change.
    if (auxiliaryItemsSuppressed()) {
        setHiddenByShowDesk(!show);
        return;
    }

    if (m_showDesktopAnimation) {
        m_showDesktopAnimation->disconnect(this);
        m_showDesktopAnimation->deleteLater();
        m_showDesktopAnimation = nullptr;
    }

    setHiddenByShowDesk(!show);

    // The final visibility is driven by m_hiddenByShowDesk, so the disabled path
    // finishes exactly like the animation's finished handler.
    if (!isEffectEnabled(show ? EffectLevel::RestoreShowDesktop : EffectLevel::ShowDesktop))
        return;

    m_showDesktopAnimation = m_engine->createShowDesktopAnimation(this, rootContainer(), show);
    restackAuxiliaryItemAbove(m_showDesktopAnimation);
    bool ok = connect(m_showDesktopAnimation,
                      SIGNAL(finished()),
                      this,
                      SLOT(onShowDesktopAnimationFinished()));
    Q_ASSERT(ok);
    ok = QMetaObject::invokeMethod(m_showDesktopAnimation, "start");
    Q_ASSERT(ok);
}

void SurfaceWrapper::initializeFrameGeometry()
{
    connect(this, &SurfaceWrapper::radiusChanged, this, &SurfaceWrapper::updateFrameGeometry);
    connect(this, &SurfaceWrapper::noCornerRadiusChanged, this, &SurfaceWrapper::updateFrameGeometry);
    connect(this, &SurfaceWrapper::noDecorationChanged, this, &SurfaceWrapper::updateFrameGeometry);
    connect(this, &SurfaceWrapper::visibleDecorationChanged, this, &SurfaceWrapper::updateFrameGeometry);
    connect(this, &SurfaceWrapper::surfaceItemCreated, this, &SurfaceWrapper::updateFrameGeometry);
    connect(this, &SurfaceWrapper::prelaunchSplashChanged, this, &SurfaceWrapper::updateFrameGeometry);
    bindWindowEffectsConfig();
}

void SurfaceWrapper::applyEffectMask(EffectMask nextMask)
{
    if (m_effectMaskInitialized && m_effectMask == nextMask)
        return;

    const EffectMask diff = m_effectMaskInitialized ? (m_effectMask ^ nextMask) : ~EffectMask{ 0 };
    m_effectMask = nextMask;
    m_effectMaskInitialized = true;

    if (diff & effectFeatureBit(EffectLevel::WindowCornerRadius))
        updateCornerRadius();
    if (diff & effectFeatureBit(EffectLevel::WindowShadow))
        Q_EMIT shadowChanged();
    if (diff & effectFeatureBit(EffectLevel::WindowBorder))
        Q_EMIT borderChanged();
    if (diff & effectFeatureBit(EffectLevel::BackgroundEffect))
        Q_EMIT blurChanged();
}

void SurfaceWrapper::onEffectConfigValueChanged(const QString &key, const QVariant &value)
{
    bool changed = false;
    const EffectMask next = updateEffectMaskForKey(m_effectMask, key, value, &changed);
    if (changed)
        applyEffectMask(next);
}

void SurfaceWrapper::onEffectConfigInitialized()
{
    const auto *owner = desktop();
    const auto *config = owner ? owner->config() : nullptr;
    applyEffectMask(config ? effectMaskForConfig(config) : kHighEffectMask);
}

void SurfaceWrapper::bindWindowEffectsConfig()
{
    auto *owner = desktop();
    auto *config = owner ? owner->config() : nullptr;
    if (m_effectsConfig == config)
        return;

    for (const auto &connection : std::as_const(m_effectsConfigConnections))
        disconnect(connection);
    m_effectsConfigConnections.clear();
    m_effectsConfig = config;

    if (config) {
        m_effectsConfigConnections.append(
            connect(config, &TreelandUserConfig::windowRadiusChanged,
                    this, &SurfaceWrapper::radiusChanged));
        m_effectsConfigConnections.append(
            connect(config, &TreelandUserConfig::valueChanged,
                    this, &SurfaceWrapper::onEffectConfigValueChanged));
        m_effectsConfigConnections.append(
            connect(config, &TreelandUserConfig::configInitializeSucceed,
                    this, &SurfaceWrapper::onEffectConfigInitialized));
    }

    m_effectMaskInitialized = false;
    onEffectConfigInitialized();
}

void SurfaceWrapper::updateCornerRadius()
{
    Q_EMIT radiusChanged();
    if (m_prelaunchFrameGeometry)
        Q_EMIT presentationFrameGeometryChanged();
}

void SurfaceWrapper::updateFrameGeometry()
{
    QQuickItem *item = m_surfaceItem ? m_surfaceItem : m_prelaunchSplash.data();
    const bool itemChanged = m_frameItem != item;
    if (itemChanged && m_prelaunchSplash && m_frameItem == m_prelaunchSplash && m_surfaceItem) {
        // The visible splash must not inherit the incoming surface's provisional geometry.
        m_prelaunchFrameGeometry = m_frameGeometry;
    }
    if (itemChanged) {
        if (m_frameItem) {
            disconnect(m_frameItem, &QQuickItem::widthChanged, this, &SurfaceWrapper::updateFrameGeometry);
            disconnect(m_frameItem, &QQuickItem::heightChanged, this, &SurfaceWrapper::updateFrameGeometry);
        }
        m_frameItem = item;
        if (item) {
            connect(item, &QQuickItem::widthChanged, this, &SurfaceWrapper::updateFrameGeometry);
            connect(item, &QQuickItem::heightChanged, this, &SurfaceWrapper::updateFrameGeometry);
        }
    }
    // Static QQuickWindow::graphicsApi() can report the RHI API for the software scene graph.
    // Proxies round on the radius alone: a client-side decorated source has no decoration
    // item, but its thumbnail still needs a frame to clip the scaled content.
    const bool rounded = (m_decoration || m_isProxy) && m_visibleDecoration && !m_noCornerRadius
        && QQuickWindow::sceneGraphBackend() != QStringLiteral("software");
    const FrameGeometry geometry(QRectF(QPointF(), item ? item->size() : QSizeF()),
                                 rounded ? radius() : 0);
    if (!itemChanged && geometry == m_frameGeometry)
        return;
    m_frameGeometry = geometry;
    Q_EMIT frameGeometryChanged();
    if (!m_prelaunchFrameGeometry)
        Q_EMIT presentationFrameGeometryChanged();
}

bool SurfaceWrapper::cornerRadiusEnabled() const
{
    return isEffectEnabled(EffectLevel::WindowCornerRadius);
}

qreal SurfaceWrapper::radius() const
{
    if (!cornerRadiusEnabled() || isInputPopupLike())
        return 0;

    qreal radius = m_radius;
    // A negative m_radius means no per-window override, so fall back to DConfig.
    // Every non-negative value is explicit and applied as sent, including 0 which
    // means square corners (treeland-decoration set_corner_radius(0)).
    // Popups and layers have no compositor frame by default, so they never fall
    // back: they only round when a decoration protocol explicitly set a radius.
    if (radius < 0 && m_type != Type::Layer && m_type != Type::XdgPopup && !m_isProxy) {
        const auto *owner = desktop();
        const auto *config = owner ? owner->config() : nullptr;
        radius = config ? config->windowRadius() : 0;
    }

    return radius < 0 ? 0 : radius;
}

void SurfaceWrapper::setRadius(qreal newRadius)
{
    if (qFuzzyCompare(m_radius, newRadius))
        return;
    m_radius = newRadius;
    Q_EMIT radiusChanged();
}

// ---------------------------------------------------------------------------
// Per-window SSD customization (treeland-decoration-unstable-v1)
// ---------------------------------------------------------------------------

qreal SurfaceWrapper::shadowBlurRadius() const
{
    return m_shadowBlurRadius;
}

qreal SurfaceWrapper::shadowOffsetX() const
{
    return m_shadowOffsetX;
}

qreal SurfaceWrapper::shadowOffsetY() const
{
    return m_shadowOffsetY;
}

QColor SurfaceWrapper::shadowColor() const
{
    return m_shadowColor;
}

bool SurfaceWrapper::shadowVisible() const
{
    return m_shadowVisible && isEffectEnabled(EffectLevel::WindowShadow);
}

void SurfaceWrapper::setShadowValues(qreal blur, qreal offsetX, qreal offsetY, const QColor &color)
{
    if (qFuzzyCompare(m_shadowBlurRadius, blur) && qFuzzyCompare(m_shadowOffsetX, offsetX)
        && qFuzzyCompare(m_shadowOffsetY, offsetY) && m_shadowColor == color)
        return;
    m_shadowBlurRadius = blur;
    m_shadowOffsetX = offsetX;
    m_shadowOffsetY = offsetY;
    m_shadowColor = color;
    Q_EMIT shadowChanged();
}

void SurfaceWrapper::setShadowVisible(bool visible)
{
    if (m_shadowVisible == visible)
        return;
    m_shadowVisible = visible;
    Q_EMIT shadowChanged();
}

qreal SurfaceWrapper::borderWidth() const
{
    return m_borderWidth;
}

QColor SurfaceWrapper::borderColor() const
{
    return m_borderColor;
}

bool SurfaceWrapper::borderVisible() const
{
    return m_borderVisible && isEffectEnabled(EffectLevel::WindowBorder);
}

void SurfaceWrapper::setBorderValues(qreal width, const QColor &color)
{
    if (qFuzzyCompare(m_borderWidth, width) && m_borderColor == color)
        return;
    m_borderWidth = width;
    m_borderColor = color;
    Q_EMIT borderChanged();
}

void SurfaceWrapper::setBorderVisible(bool visible)
{
    if (m_borderVisible == visible)
        return;
    m_borderVisible = visible;
    Q_EMIT borderChanged();
}

void SurfaceWrapper::minimize(bool onAnimation)
{
    if (m_wrapperAboutToRemove)
        return;

    if (m_minimized) {
        syncXWaylandShellState();
        return;
    }

    // End any interactive move/resize before minimizing.
    if (auto *root = rootContainer())
        root->endInteractiveMoveResize(this);

    abortGeometryAnimation();

    m_minimized = true;

    if (!m_shellSurface) {
        updateVisible();
        return;
    }

    // Keep modal/parent minimize linkage ahead of this surface's own state change
    // so focus fallback never sees the parent in the old state first.
    if (modal() && m_parentSurface && !m_parentSurface->isMinimized())
        m_parentSurface->minimize(false);

    m_shellSurface->setMinimize(true);
    // Drop the active capability first: it drives the focus fallback, and losing focus
    // capability clears the seat keyboard focus beforehand, which would make the fallback
    // skip this surface and leave no window focused.
    updateHasActiveCapability(ActiveControlState::UnMinimized, false);
    updateFocusControlState(FocusControlState::UnMinimized, false);
    updateVisible();

    for (SurfaceWrapper *child : std::as_const(m_subSurfaces)) {
        if (child->modal())
            continue; // Modal children stay visible when parent is minimized.
        if (!child->isMinimized())
            child->minimize(false);
    }

    if (onAnimation)
        startMinimizeAnimation(iconGeometry(), CLOSE_ANIMATION);
}

void SurfaceWrapper::restoreFromMinimized(bool onAnimation)
{
    doRestoreMinimized(onAnimation, true);
}

void SurfaceWrapper::restoreFromMinimizedSilently(bool onAnimation)
{
    doRestoreMinimized(onAnimation, false);
}

void SurfaceWrapper::doRestoreMinimized(bool onAnimation, bool requestActivation)
{
    if (m_wrapperAboutToRemove)
        return;

    // Restoring while the desktop is shown must leave the mode first, otherwise
    // this surface pops out of the hidden set while the others stay hidden.
    // cancelShowDesktop() excludes this surface and drops the mode, so the
    // restore below cannot re-enter here.
    if (auto *server = WaylandServer::instance();
        server && server->showDesktopState() == ShowDesktop::State::Show) {
        server->cancelShowDesktop(this);
    }

    if (!m_minimized && !m_hiddenByShowDesk) {
        syncXWaylandShellState();
        return;
    }
    if (m_hiddenByShowDesk)
        setHiddenByShowDesk(false);

    m_minimized = false;

    if (!m_shellSurface) {
        updateVisible();
    } else {
        if (modal() && m_parentSurface && m_parentSurface->isMinimized())
            m_parentSurface->doRestoreMinimized(false, requestActivation);

        updateFocusControlState(FocusControlState::UnMinimized, true);
        if (requestActivation)
            updateHasActiveCapability(ActiveControlState::UnMinimized, true);
        else
            setActiveCapabilitySilently(ActiveControlState::UnMinimized, true);

        m_shellSurface->setMinimize(false);
        updateVisible();

        for (SurfaceWrapper *child : std::as_const(m_subSurfaces)) {
            if (child->isMinimized())
                child->doRestoreMinimized(false, requestActivation);
        }
    }

    if (onAnimation)
        startMinimizeAnimation(iconGeometry(), OPEN_ANIMATION);
}

void SurfaceWrapper::maximize()
{
    if (m_type == Type::XdgToplevel && surface() && !surface()->mapped()) {
        auto *xdgSurface = qobject_cast<WXdgToplevelSurface *>(m_shellSurface.data());
        if (xdgSurface->isInitialized())
            setSurfaceStateDirectly(State::Maximized);
        return;
    }

    // A fullscreen window must be un-fullscreened before it can be maximized.
    if (m_surfaceState == State::Fullscreen || !isMaximizable()) {
        syncXWaylandShellState();
        return;
    }

    setSurfaceState(State::Maximized);
}

void SurfaceWrapper::unmaximize()
{
    if (m_type == Type::XdgToplevel && surface() && !surface()->mapped()) {
        auto *xdgSurface = qobject_cast<WXdgToplevelSurface *>(m_shellSurface.data());
        if (xdgSurface->isInitialized())
            setSurfaceStateDirectly(State::Normal);
        return;
    }

    if (m_surfaceState != State::Maximized) {
        syncXWaylandShellState();
        return;
    }

    setSurfaceState(State::Normal);
}

void SurfaceWrapper::toggleMaximized()
{
    if (m_surfaceState == State::Maximized)
        unmaximize();
    else
        maximize();
}

bool SurfaceWrapper::supportsTileMode(TileMode mode) const
{
    switch (mode) {
    case TileMode::None:
        return true;
    case TileMode::Maximize:
        return isMaximizable();
    case TileMode::Left:
    case TileMode::Right:
    case TileMode::TopLeft:
    case TileMode::TopRight:
    case TileMode::BottomLeft:
    case TileMode::BottomRight:
        return isResizable();
    }

    Q_UNREACHABLE_RETURN(false);
}

SurfaceWrapper::TileMode SurfaceWrapper::tileMode() const
{
    return m_surfaceState == State::Tiling ? m_tileMode : TileMode::None;
}

quint64 SurfaceWrapper::interactiveMoveResizeCount() const
{
    return m_interactiveMoveResizeCount;
}

void SurfaceWrapper::incrementInteractiveMoveResizeCount()
{
    ++m_interactiveMoveResizeCount;
    Q_EMIT interactiveMoveResizeCountChanged();
}

void SurfaceWrapper::restorePlacement(Output *targetOutput,
                                      State targetState,
                                      TileMode targetTileMode,
                                      const QRectF &targetGeometry,
                                      const QRectF &targetNormalGeometry,
                                      const QRectF &targetNormalArea,
                                      const QRectF &targetTilingGeometry,
                                      bool allowClearNormalGeometry)
{
    if (m_wrapperAboutToRemove || !targetOutput)
        return;

    abortGeometryAnimation();

    const QRectF workArea = targetOutput->validGeometryForSurface(this);
    const QRectF fullArea = (desktop() && desktop()->outputs())
        ? desktop()->outputs()->outputState(targetOutput)->geometry()
        : targetOutput->geometry();
    const QRectF effectiveNormalArea = !workArea.isEmpty() ? workArea : targetNormalArea;

    if (m_ownsOutput != targetOutput) {
        // Suppress InitialPlacement auto-cascading while attaching to targetOutput;
        // restorePlacement() applies the saved geometry and state explicitly below.
        const bool wasAutomatic = m_positionAutomatic;
        m_positionAutomatic = false;
        const auto restoreAuto = qScopeGuard([this, wasAutomatic] {
            m_positionAutomatic = wasAutomatic;
        });
        setOwnsOutput(targetOutput);
    }

    setFullscreenGeometry(fullArea);
    setMaximizedGeometry(workArea);

    switch (targetState) {
    case State::Normal: {
        const QRectF liveRect = (targetGeometry.isValid() && !targetGeometry.isEmpty())
            ? targetGeometry
            : targetNormalGeometry;
        if (m_surfaceState != State::Normal) {
            if (liveRect.isValid() && !liveRect.isEmpty())
                setNormalGeometry(liveRect);
            setSurfaceStateDirectly(State::Normal);
            if (liveRect.isValid() && !liveRect.isEmpty()) {
                const QPointF alignedPos = alignToPixelGrid(liveRect.topLeft());
                if (position() != alignedPos)
                    setPosition(alignedPos);
            }
        } else if (liveRect.isValid() && !liveRect.isEmpty()) {
            const QPointF alignedPos = alignToPixelGrid(liveRect.topLeft());
            if (position() != alignedPos)
                setPosition(alignedPos);
            if (!liveRect.size().isEmpty() && size() != liveRect.size())
                resize(liveRect.size());
            setNormalGeometry(QRectF(alignedPos, liveRect.size()));
        }
        if (!effectiveNormalArea.isEmpty())
            setNormalGeometryArea(effectiveNormalArea);
        break;
    }
    case State::Maximized: {
        if (m_surfaceState != State::Maximized) {
            setSurfaceStateDirectly(State::Maximized);
        } else if (m_maximizedGeometry.isValid() && !m_maximizedGeometry.isEmpty()) {
            const QPointF alignedPos = alignToPixelGrid(m_maximizedGeometry.topLeft());
            if (position() != alignedPos)
                setPosition(alignedPos);
            if (size() != m_maximizedGeometry.size())
                resize(m_maximizedGeometry.size());
        }
        if (targetNormalGeometry.isValid() && !targetNormalGeometry.isEmpty())
            setNormalGeometry(targetNormalGeometry);
        else if (allowClearNormalGeometry)
            setNormalGeometry(QRectF());
        if (!effectiveNormalArea.isEmpty())
            setNormalGeometryArea(effectiveNormalArea);
        break;
    }
    case State::Fullscreen: {
        if (m_surfaceState != State::Fullscreen) {
            setSurfaceStateDirectly(State::Fullscreen);
        } else if (m_fullscreenGeometry.isValid() && !m_fullscreenGeometry.isEmpty()) {
            const QPointF alignedPos = alignToPixelGrid(m_fullscreenGeometry.topLeft());
            if (position() != alignedPos)
                setPosition(alignedPos);
            if (size() != m_fullscreenGeometry.size())
                resize(m_fullscreenGeometry.size());
        }
        if (targetNormalGeometry.isValid() && !targetNormalGeometry.isEmpty())
            setNormalGeometry(targetNormalGeometry);
        else if (allowClearNormalGeometry)
            setNormalGeometry(QRectF());
        if (!effectiveNormalArea.isEmpty())
            setNormalGeometryArea(effectiveNormalArea);
        break;
    }
    case State::Tiling: {
        const QRectF tileGeo = (targetTileMode != TileMode::None)
            ? targetOutput->tileGeometry(targetTileMode, this)
            : targetTilingGeometry;
        if (tileGeo.isValid() && !tileGeo.isEmpty()) {
            const TileMode previousTileMode = m_tileMode;
            m_tileMode = targetTileMode;
            setTilingGeometry(tileGeo);
            if (m_surfaceState != State::Tiling) {
                setSurfaceStateDirectly(State::Tiling);
                if (m_surfaceState != State::Tiling)
                    m_tileMode = previousTileMode;
            } else {
                const QPointF alignedPos = alignToPixelGrid(tileGeo.topLeft());
                if (position() != alignedPos)
                    setPosition(alignedPos);
                if (size() != tileGeo.size())
                    resize(tileGeo.size());
                if (m_tileMode != previousTileMode)
                    Q_EMIT tileModeChanged();
            }
        }
        if (targetNormalGeometry.isValid() && !targetNormalGeometry.isEmpty())
            setNormalGeometry(targetNormalGeometry);
        else if (allowClearNormalGeometry)
            setNormalGeometry(QRectF());
        if (!effectiveNormalArea.isEmpty())
            setNormalGeometryArea(effectiveNormalArea);
        break;
    }
    }
}

void SurfaceWrapper::applyTileMode(TileMode mode, Output *output)
{
    if (mode == TileMode::None) {
        cancelTileMode();
        return;
    }

    if (!supportsTileMode(mode))
        return;

    if (mode == TileMode::Maximize) {
        // Use the cursor's output geometry, not the surface's current output,
        // so maximize lands on the screen the user dragged to (matches preview).
        if (output)
            setMaximizedGeometry(output->validGeometryForSurface(this));
        maximize();
        return;
    }

    const QRectF geo = output ? output->tileGeometry(mode, this) : QRectF();
    if (!geo.isValid())
        return;

    // Order matters: setTilingGeometry first so that a subsequent
    // setSurfaceState(Tiling) reads the new m_tilingGeometry as its target.
    const TileMode previousTileMode = m_tileMode;
    m_tileMode = mode;
    setTilingGeometry(geo);
    if (m_surfaceState != State::Tiling) {
        setSurfaceState(State::Tiling);
        if (m_surfaceState != State::Tiling) {
            m_tileMode = previousTileMode;
            return;
        }
    } else if (m_tileMode != previousTileMode) {
        Q_EMIT tileModeChanged();
    }
}

void SurfaceWrapper::cancelTileMode()
{
    setSurfaceStateDirectly(State::Normal);
}

void SurfaceWrapper::enterFullscreen(WOutput *targetOutput)
{
    if (targetOutput) {
        auto *server = WaylandServer::instance();
        auto *target = server ? server->getOutput(targetOutput) : nullptr;
        if (target && target->isSource()) {
            if (target != m_ownsOutput)
                setOwnsOutput(target);
        }
    }

    if (m_type == Type::XdgToplevel && surface() && !surface()->mapped()) {
        auto *xdgSurface = qobject_cast<WXdgToplevelSurface *>(m_shellSurface.data());
        if (xdgSurface->isInitialized())
            setSurfaceStateDirectly(State::Fullscreen);
        return;
    }

    setSurfaceState(State::Fullscreen);
}

void SurfaceWrapper::leaveFullscreen()
{
    if (m_type == Type::XdgToplevel && surface() && !surface()->mapped()) {
        auto *xdgSurface = qobject_cast<WXdgToplevelSurface *>(m_shellSurface.data());
        if (xdgSurface->isInitialized())
            setSurfaceStateDirectly(m_previousSurfaceState);
        return;
    }

    if (m_surfaceState != State::Fullscreen) {
        syncXWaylandShellState();
        return;
    }

    setSurfaceState(m_previousSurfaceState);
}

void SurfaceWrapper::closeSurface()
{
    // No shellSurface in prelaunch mode -> early return
    if (!m_shellSurface)
        return;

    m_shellSurface->close();
}

bool SurfaceWrapper::hasChild(SurfaceWrapper *child) const
{
    for (auto s : std::as_const(m_subSurfaces)) {
        if (s == child || s->hasChild(child))
            return true;
    }

    return false;
}

bool SurfaceWrapper::stackBefore(QQuickItem *item)
{
    if (!parentItem() || !item || item->parentItem() != parentItem())
        return false;
    if (this == item)
        return false;

    auto *sibling = qobject_cast<SurfaceWrapper *>(item);
    if (sibling && sibling->hasChild(this))
        return false;

    auto *root = rootContainer();
    if (root && sibling) {
        if (!root->stackingOrder().insertBelow(this, sibling))
            return false;
        root->restackSurface(this);
        return true;
    }

    if (m_parentSurface) {
        if (!m_parentSurface->stackBefore(item))
            return false;
    } else {
        // Raw QtQuick fallback: no root / non-wrapper sibling.
        QQuickItem::stackBefore(item);
    }
    return true;
}

bool SurfaceWrapper::stackAfter(QQuickItem *item)
{
    if (!parentItem() || !item || item->parentItem() != parentItem())
        return false;
    if (this == item)
        return false;

    auto *sibling = qobject_cast<SurfaceWrapper *>(item);
    if (sibling && hasChild(sibling))
        return false;

    auto *root = rootContainer();
    if (root && sibling) {
        if (!root->stackingOrder().insertAbove(this, sibling))
            return false;
        root->restackSurface(this);
        return true;
    }

    if (m_parentSurface) {
        if (!m_parentSurface->stackAfter(item))
            return false;
    } else {
        // Raw QtQuick fallback: no root / non-wrapper sibling.
        QQuickItem::stackAfter(item);
    }
    return true;
}

void SurfaceWrapper::stackToLast()
{
    if (!parentItem())
        return;

    auto *root = rootContainer();
    if (!root)
        return;

    RootSurfaceContainer::StackingUpdateBlocker blocker(root);
    if (m_parentSurface) {
        m_parentSurface->stackToLast();
        root->stackingOrder().raiseChild(this);
    } else {
        root->stackingOrder().raise(this);
    }
    root->restackSurface(this);
}

void SurfaceWrapper::stackToFirst()
{
    if (!parentItem())
        return;

    auto *root = rootContainer();
    if (!root)
        return;

    RootSurfaceContainer::StackingUpdateBlocker blocker(root);
    if (m_parentSurface) {
        m_parentSurface->stackToFirst();
        root->stackingOrder().lowerChild(this);
    } else {
        root->stackingOrder().lower(this);
    }
    root->restackSurface(this);
}

void SurfaceWrapper::restackWindowAnimationAbove()
{
    restackAuxiliaryItemAbove(m_windowAnimation);
}

void SurfaceWrapper::restackAuxiliaryItems()
{
    restackAuxiliaryItemAbove(m_windowAnimation);
    restackAuxiliaryItemAbove(m_geometryAnimation);
    restackAuxiliaryItemAbove(m_minimizeAnimation);
    restackAuxiliaryItemAbove(m_showDesktopAnimation);
    restackAuxiliaryItemBelow(m_coverContent);
}

bool SurfaceWrapper::hasAuxiliaryItems() const
{
    return m_windowAnimation || m_geometryAnimation || m_minimizeAnimation
        || m_showDesktopAnimation || m_coverContent;
}

void SurfaceWrapper::restackAuxiliaryItemAbove(QQuickItem *item)
{
    if (!item || !parentItem() || item->parentItem() != parentItem())
        return;
    item->setZ(z());
    item->QQuickItem::stackAfter(this);
}

void SurfaceWrapper::restackAuxiliaryItemBelow(QQuickItem *item)
{
    if (!item || !parentItem() || item->parentItem() != parentItem())
        return;
    item->setZ(z());
    item->QQuickItem::stackBefore(this);
}

void SurfaceWrapper::addSubSurface(SurfaceWrapper *surface)
{
    Q_ASSERT(!surface->m_parentSurface);
    RootSurfaceContainer::StackingUpdateBlocker blocker(rootContainer());
    surface->m_parentSurface = this;
    m_subSurfaces.append(surface);
    surface->updateStackingLayer();
    if (auto *root = rootContainer()) {
        root->stackingOrder().setParent(surface, this);
        root->restackSurface(surface);
    }
    if (surface->m_type == Type::InputPopup)
        surface->updateVisible();
}

void SurfaceWrapper::removeSubSurface(SurfaceWrapper *surface)
{
    Q_ASSERT(surface->m_parentSurface == this);
    RootSurfaceContainer::StackingUpdateBlocker blocker(rootContainer());
    surface->m_parentSurface = nullptr;
    if (auto *root = rootContainer()) {
        root->stackingOrder().setParent(surface, nullptr);
        root->markSurfaceStackingDirty(surface);
    }
    m_subSurfaces.removeOne(surface);
    surface->updateStackingLayer();
    if (surface->m_type == Type::InputPopup)
        surface->updateVisible();
}

const QList<SurfaceWrapper *> &SurfaceWrapper::subSurfaces() const
{
    return m_subSurfaces;
}

RootSurfaceContainer *SurfaceWrapper::rootContainer() const
{
    if (m_isProxy)
        return nullptr;
    return qobject_cast<RootSurfaceContainer *>(parentItem());
}

QQuickItem *SurfaceWrapper::titleBar() const
{
    return m_titleBar;
}

QQuickItem *SurfaceWrapper::decoration() const
{
    return m_decoration;
}

bool SurfaceWrapper::noDecoration() const
{
    return m_noDecoration;
}

bool SurfaceWrapper::visibleDecoration() const
{
    return m_visibleDecoration;
}

void SurfaceWrapper::setVisibleDecoration(bool newVisibleDecoration)
{
    if (m_wrapperAboutToRemove)
        return;
    if (m_visibleDecoration == newVisibleDecoration)
        return;
    m_visibleDecoration = newVisibleDecoration;
    updateBoundingRect();
    Q_EMIT visibleDecorationChanged();
}

bool SurfaceWrapper::clipInOutput() const
{
    return m_clipInOutput;
}

void SurfaceWrapper::setClipInOutput(bool newClipInOutput)
{
    if (m_wrapperAboutToRemove)
        return;

    if (m_clipInOutput == newClipInOutput)
        return;
    m_clipInOutput = newClipInOutput;
    updateClipRect();
    Q_EMIT clipInOutputChanged();
}

QRectF SurfaceWrapper::clipRect() const
{
    if (m_clipInOutput) {
        return m_fullscreenGeometry & geometry();
    }

    return QQuickItem::clipRect();
}

bool SurfaceWrapper::noTitleBar() const
{
    if (m_surfaceState == State::Fullscreen)
        return true;

    return m_noTitleBar || m_noDecoration;
}

void SurfaceWrapper::setNoTitleBar(bool newNoTitleBar)
{
    if (m_wrapperAboutToRemove)
        return;

    if (m_noTitleBar == newNoTitleBar)
        return;

    m_noTitleBar = newNoTitleBar;

    updateTitleBar();
}

bool SurfaceWrapper::noCornerRadius() const
{
    return m_noCornerRadius;
}

void SurfaceWrapper::setNoCornerRadius(bool newNoCornerRadius)
{
    if (m_wrapperAboutToRemove)
        return;

    if (m_noCornerRadius == newNoCornerRadius)
        return;
    m_noCornerRadius = newNoCornerRadius;
    Q_EMIT noCornerRadiusChanged();
}

QRect SurfaceWrapper::iconGeometry() const
{
    return m_iconGeometry;
}

void SurfaceWrapper::setIconGeometry(QRect newIconGeometry)
{
    if (m_iconGeometry == newIconGeometry)
        return;
    m_iconGeometry = newIconGeometry;
    Q_EMIT iconGeometryChanged();
}

Session *SurfaceWrapper::session() const
{
    return m_session;
}

DesktopEnvironment *SurfaceWrapper::desktop() const
{
    return m_session ? m_session->desktop() : nullptr;
}

void SurfaceWrapper::setSession(Session *session)
{
    Q_ASSERT(!m_session || m_session == session);
    if (m_session || !session)
        return;
    m_session = session;
    if (session) {
        session->desktop()->registerSurface(this);
        bindVisibilitySocket(session->socket()->rootSocket());
        session->scene()->attach(this);
        connect(WaylandServer::instance(), &WaylandServer::activeSessionChanged,
                this, &SurfaceWrapper::updateVisible);
        connect(WaylandServer::instance(), &WaylandServer::activeSessionChanged,
                this, &SurfaceWrapper::updateSurfaceSizeRatio);
    }
    if (session && (type() == Type::XdgToplevel || type() == Type::XWayland || !shellSurface()))
        session->registerWindow(this);
    bindWindowEffectsConfig();
    Q_EMIT desktopChanged();
}

int SurfaceWrapper::workspaceId() const
{
    return m_workspaceId;
}

void SurfaceWrapper::setWorkspaceId(int newWorkspaceId)
{
    if (m_workspaceId == newWorkspaceId)
        return;

    m_workspaceId = newWorkspaceId;
    updateShowOnAllWorkspace();
    Q_EMIT workspaceIdChanged();
}

void SurfaceWrapper::setHideByWorkspace(bool hide)
{
    if (m_hideByWorkspace == hide)
        return;

    m_hideByWorkspace = hide;
    updateVisible();
}

bool SurfaceWrapper::alwaysOnTop() const
{
    return m_surfaceRole == SurfaceRole::AlwaysOnTop;
}

bool SurfaceWrapper::effectiveAlwaysOnTop() const
{
    return m_explicitAlwaysOnTop > 0;
}

void SurfaceWrapper::setAlwaysOnTop(bool alwaysOnTop)
{
    if (this->alwaysOnTop() == alwaysOnTop || m_surfaceRole == SurfaceRole::PrivilegedOverlay)
        return;

    setSurfaceRole(alwaysOnTop ? SurfaceRole::AlwaysOnTop : SurfaceRole::Normal);
}

void SurfaceWrapper::setAlwaysOnBottom(bool alwaysOnBottom)
{
    if (m_alwaysOnBottom == alwaysOnBottom)
        return;

    m_alwaysOnBottom = alwaysOnBottom;
    updateStackingLayer();
}

bool SurfaceWrapper::computeShowOnAllWorkspace() const
{
    return m_workspaceId == Workspace::ShowOnAllWorkspaceId
        || m_type == Type::Layer
        || m_type == Type::XdgPopup
        || m_type == Type::InputPopup
        || m_isIMCandidatePanel
        || m_isSnapMask
        || m_isCaptureMask
        || m_surfaceRole == SurfaceRole::PrivilegedOverlay;
}

bool SurfaceWrapper::showOnAllWorkspace() const
{
    // Read the cached flag: it is refreshed by updateShowOnAllWorkspace() on
    // every input change, so QML bindings do not re-walk the role/type/mask
    // chain on each evaluation.
    return m_showOnAllWorkspace;
}

void SurfaceWrapper::updateShowOnAllWorkspace()
{
    const bool nowOnAll = computeShowOnAllWorkspace();
    if (m_showOnAllWorkspace == nowOnAll)
        return;
    m_showOnAllWorkspace = nowOnAll;
    // expectedVisible() reads showOnAllWorkspace(), so this has to run after the
    // flag is stored.
    updateVisible();
    Q_EMIT showOnAllWorkspaceChanged();
}

bool SurfaceWrapper::isXWaylandPopupLike() const
{
    return m_isXWaylandPopupLike;
}

void SurfaceWrapper::updateXWaylandPopupLike()
{
    bool popupLike = false;
#ifndef DISABLE_XWAYLAND
    if (m_type == Type::XWayland) {
        auto *x11Surface = qobject_cast<WXWaylandSurface *>(m_shellSurface.data());
        popupLike = x11Surface && x11Surface->isPopupLike();
    }
#endif
    if (m_isXWaylandPopupLike == popupLike)
        return;
    const bool prevSkipSwitcher = skipSwitcher();
    const bool prevSkipMultitask = skipMutiTaskView();
    m_isXWaylandPopupLike = popupLike;
    if (prevSkipSwitcher != skipSwitcher())
        Q_EMIT skipSwitcherChanged();
    if (prevSkipMultitask != skipMutiTaskView())
        Q_EMIT skipMutiTaskViewChanged();
}

bool SurfaceWrapper::showOnWorkspace(int workspaceIndex) const
{
    if (m_workspaceId == workspaceIndex)
        return true;
    return showOnAllWorkspace();
}

bool SurfaceWrapper::isResizable() const
{
    return m_resizable;
}

bool SurfaceWrapper::isMaximizable() const
{
    return m_maximizable;
}

bool SurfaceWrapper::modal() const
{
    return m_modal;
}

void SurfaceWrapper::setModal(bool modal)
{
    if (m_modal == modal)
        return;
    m_modal = modal;
    Q_EMIT modalChanged();
}

SurfaceWrapper *SurfaceWrapper::findModal() const
{
    if (m_wrapperAboutToRemove)
        return nullptr;
    for (auto *child : std::as_const(m_subSurfaces)) {
        if (child->m_wrapperAboutToRemove)
            continue;
        if (!child->surface() || !child->surface()->mapped())
            continue;
        if (child->modal()) {
            if (SurfaceWrapper *deepModal = child->findModal())
                return deepModal;
            return child;
        }
        if (SurfaceWrapper *deepModal = child->findModal())
            return deepModal;
    }
    return nullptr;
}

bool SurfaceWrapper::blur() const
{
    return (m_blurPersonalization || m_blurBackgroundEffect)
        && isEffectEnabled(EffectLevel::BackgroundEffect);
}

void SurfaceWrapper::setBlurPersonalization(bool blur)
{
    if (m_blurPersonalization == blur) {
        return;
    }

    m_blurPersonalization = blur;

    Q_EMIT blurChanged();
}

void SurfaceWrapper::setBlurBackgroundEffect(bool blur)
{
    if (m_blurBackgroundEffect == blur) {
        return;
    }

    m_blurBackgroundEffect = blur;

    Q_EMIT blurChanged();
}

void SurfaceWrapper::syncBlurBackgroundEffect()
{
    if (m_surfaceItem)
        setBlurBackgroundEffect(m_surfaceItem->backgroundBlurEnabled());
}

bool SurfaceWrapper::coverEnabled() const
{
    return m_coverContent;
}

void SurfaceWrapper::setCoverEnabled(bool coverEnabled)
{
    if (m_coverContent && !coverEnabled) {
        m_coverContent->setVisible(false);
        m_coverContent->deleteLater();
        m_coverContent = nullptr;
    } else if (coverEnabled && !m_coverContent) {
        m_coverContent = m_engine->createLaunchpadCover(this, m_ownsOutput, rootContainer());
        m_coverContent->setVisible(isVisible());
        restackAuxiliaryItemBelow(m_coverContent);
    }

    Q_EMIT coverEnabledChanged();
}

bool SurfaceWrapper::socketEnabled() const
{
    return m_socketEnabled;
}

void SurfaceWrapper::updateSurfaceSizeRatio()
{
    // Only desktop() is required, not window(): setup() runs while the wrapper is
    // still parentless, and it records the first X11 position through
    // WXWaylandSurfaceItem::implicitPosition(), which divides the X geometry by this
    // ratio. Waiting for a scene made that very first conversion use the 1.0 default,
    // so on a scaled output the position was recorded 1/scale too large and
    // Output::placeClientRequstPos() later moved the X window to position * scale.
    if (m_type != Type::XWayland || !m_surfaceItem || (!desktop() && !window()))
        return;

    // A destroyed wrapper can still be alive in the scene while its close
    // animation runs, and a QPointer can already be nulled by the
    // WToplevelSurface destructor. Neither is a programming error: there is
    // no shell surface left to keep in sync, so skip the update instead of
    // aborting the whole compositor.
    if (!m_shellSurface || m_wrapperAboutToRemove) {
        qCWarning(lcTlSurface) << "Skip surface size ratio update for destroyed surface,"
                               << "aboutToRemove:" << m_wrapperAboutToRemove
                               << "proxy:" << m_isProxy << "type:" << int(m_type);
        return;
    }

    const qreal targetScale = desktop() ? desktop()->outputs()->effectiveScale()
                                       : window()->effectiveDevicePixelRatio();
    const qreal previousRatio = m_surfaceItem->surfaceSizeRatio();
    if (m_surfaceItem->bufferScale() < targetScale)
        m_surfaceItem->setSurfaceSizeRatio(targetScale / m_surfaceItem->bufferScale());
    else
        m_surfaceItem->setSurfaceSizeRatio(1.0);

    // setup() may still run before the session or the output scale is known, in
    // which case the ratio settled now rather than there. The pending X11
    // position was converted with the old ratio, so convert it again from the
    // live X geometry; leaving it would place the window at logical * old ratio.
    if (!qFuzzyCompare(previousRatio, m_surfaceItem->surfaceSizeRatio()))
        resyncXWaylandClientRequstPos();
}

void SurfaceWrapper::resyncXWaylandClientRequstPos()
{
    if (m_type != Type::XWayland || m_isProxy)
        return;

#ifndef DISABLE_XWAYLAND
    auto *item = qobject_cast<WXWaylandSurfaceItem *>(m_surfaceItem);
    if (!item)
        return;

    if (m_clientRequstPos) {
        // Not applied yet: rewrite it from the live X geometry, so the arrange
        // pass converts it with the ratio that is in effect now instead of the
        // one setup() had (see updateSurfaceSizeRatio()).
        setClientRequstPos(item->implicitPosition());
        return;
    }

    // Already applied with the stale ratio. That is only correctable for a
    // client-positioned surface: a managed one is placed by the compositor and
    // implicitPosition() would just report back the position we wrote to X.
    adoptXWaylandClientPosition();
#endif
}

bool SurfaceWrapper::isXWaylandBypassManager() const
{
#ifndef DISABLE_XWAYLAND
    if (m_type != Type::XWayland)
        return false;
    auto surface = qobject_cast<WXWaylandSurface *>(m_shellSurface);
    return surface && surface->isBypassManager();
#else
    return false;
#endif
}

void SurfaceWrapper::updateXWaylandSkipFlags()
{
#ifndef DISABLE_XWAYLAND
    // TODO: support missing type in waylib
    // https://github.com/linuxdeepin/dde-shell/blob/b94a3cec4e01cba64f56e040e74419248985d03d/panels/dock/taskmanager/x11window.cpp#L81-L107
    auto xwaylandSurface = qobject_cast<WXWaylandSurface *>(this->shellSurface());
    if (!xwaylandSurface)
        return;
    auto atoms = xwaylandSurface->windowTypes();
    bool skipDock = false;
    skipDock |= xwaylandSurface->isBypassManager();
    // skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::_NET_WM_WINDOW_TYPE_DIALOG)
    // && !isActionMinimizeAllowed();
    skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_UTILITY);
    skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_COMBO);
    // skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_DESKTOP);
    skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_DND);
    // skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_DOCK);
    skipDock |=
        atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_DROPDOWN_MENU);
    skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_MENU);
    skipDock |=
        atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_NOTIFICATION);
    skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_POPUP_MENU);
    skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_SPLASH);
    // skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_TOOLBAR);
    skipDock |= atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_TOOLTIP);
    setSkipDockPreView(skipDock);

    bool notSkipSwitcher = false;
    notSkipSwitcher |=
        atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_NORMAL);
    notSkipSwitcher |=
        atoms.testFlag(WXWaylandSurface::WindowType::NET_WM_WINDOW_TYPE_DIALOG);
    setSkipSwitcher(!notSkipSwitcher);
    setSkipMutiTaskView(!notSkipSwitcher);
#endif
}

void SurfaceWrapper::handleXWaylandBypassManagerChanged()
{
#ifndef DISABLE_XWAYLAND
    updateXWaylandSkipFlags();
    updateSizeCapabilities();
    updateActivateCapability();
    updateFocusCapability();
    adoptXWaylandClientPosition();
#endif
}

void SurfaceWrapper::adoptXWaylandClientPosition()
{
#ifndef DISABLE_XWAYLAND
    // Only an override-redirect surface is positioned by its client: X11 leaves
    // both position and size to it once it is bypass-managed, so every placement
    // decision taken before that has to be dropped here.
    if (!isXWaylandBypassManager())
        return;

    auto *item = qobject_cast<WXWaylandSurfaceItem *>(m_surfaceItem);
    if (!item)
        return;

    // A request recorded while the window was still managed is a placement
    // decision of the compositor; leaving it pending lets the next arrange pass
    // re-apply it and move the window away from where the client now has it.
    m_clientRequstPos.reset();

    // The client position is not a transition target: an animation would
    // configure every intermediate position back to X through the x/y handlers.
    abortGeometryAnimation();

    // The rollback guard keeps every move below off the X side, exactly like the
    // implicitPositionChanged() handler: the window is already where its client
    // put it, and nothing here may configure it elsewhere.
    QScopedValueRollback<bool> guard(m_applyingXwaylandImplicitPosition, true);

    // A maximized or fullscreen restore rect says nothing about an
    // override-redirect window, and moveNormalGeometryInOutput() would only
    // update that hidden rect, so leave the state first. Only the state value and
    // the shell notification: setSurfaceStateDirectly() would also land the
    // stale restore rect through applyGeometry(), which resizes the X window
    // synchronously and moves it there, so implicitPosition() would afterwards
    // report that rect instead of the client's position. The window's current
    // geometry belongs to the client and becomes the restore rect instead.
    if (!isNormal()) {
        if (!checkSetSurfaceState(State::Normal, false))
            return;
        setSurfaceStateValue(State::Normal);
        applyShellSurfaceState();
        setNormalGeometry(QRectF(m_normalGeometry.topLeft(), size()));
    }

    moveNormalGeometryInOutput(item->implicitPosition());
#endif
}

void SurfaceWrapper::setXwaylandPositionFromSurface(bool value)
{
    m_xwaylandPositionFromSurface = value;
}

bool SurfaceWrapper::hasInitialized() const
{
    return m_hasActiveCapability.testFlag(ActiveControlState::Initialized);
}

bool SurfaceWrapper::hasFocusCapability() const
{
    return m_focusControlStates == FocusControlState::Full;
}

void SurfaceWrapper::setInitialized(bool value)
{
    if (hasInitialized() == value)
        return;
    updateHasActiveCapability(ActiveControlState::Initialized, value);
    Q_EMIT initializedChanged();

    if (m_prelaunchSplash && value) {
        // Start open animation when container initialized
        // m_prelaunchSplash can't get mapped signal
        createNewOrClose(OPEN_ANIMATION);
    }
}

void SurfaceWrapper::disableWindowAnimation(bool disable)
{
    m_windowAnimationEnabled = !disable;
}

WindowTransitionTarget *SurfaceWrapper::windowTransition() const
{
    return m_windowTransition.get();
}

void SurfaceWrapper::updateWindowTransitionAnimationSource()
{
    if (m_windowAnimation)
        m_windowAnimation->setProperty("sourceSurface",
                                       QVariant::fromValue(m_windowTransition->sourceSurface()));
}

StackingLayer SurfaceWrapper::sourceStackingLayer() const
{
    switch (m_type) {
    case Type::XdgPopup:
    case Type::InputPopup:
        return StackingLayer::Popup;
    case Type::LockScreen:
        return StackingLayer::LockScreen;
    case Type::Layer: {
        auto *layerSurface = qobject_cast<WLayerSurface *>(m_shellSurface.data());
        if (layerSurface) {
            switch (layerSurface->layer()) {
            case WLayerSurface::LayerType::Background:
                return StackingLayer::Background;
            case WLayerSurface::LayerType::Bottom:
                return StackingLayer::Bottom;
            case WLayerSurface::LayerType::Top:
                return StackingLayer::LayerTop;
            case WLayerSurface::LayerType::Overlay:
                return StackingLayer::LayerOverlay;
            }
        }
        break;
    }
#ifndef DISABLE_XWAYLAND
    case Type::XWayland: {
        auto *x11Surface = qobject_cast<WXWaylandSurface *>(m_shellSurface.data());
        if (x11Surface && x11Surface->isPopupLike())
            return StackingLayer::Popup;
        break;
    }
#endif
    default:
        break;
    }

    return StackingLayer::Normal;
}

StackingLayer SurfaceWrapper::stackingLayer() const
{
    StackingLayerInputs in;
    in.base = sourceStackingLayer();
    in.isDesktop = isDesktop();
    in.isLaunchpad = isLaunchpad() || isQuickLaunchpad();
    in.privilegedOverlay = m_surfaceRole == SurfaceRole::PrivilegedOverlay;
    in.snapMask = m_isSnapMask;
    in.captureMask = m_isCaptureMask;
    in.imCandidatePanel = m_isIMCandidatePanel;
    in.overlayRole = m_surfaceRole == SurfaceRole::Overlay;
    in.alwaysOnTop = m_surfaceRole == SurfaceRole::AlwaysOnTop || m_explicitAlwaysOnTop > 0;
    in.alwaysOnBottom = m_explicitAlwaysOnBottom;
    for (auto *p = m_parentSurface; p; p = p->m_parentSurface) {
        if (p->m_surfaceRole == SurfaceRole::PrivilegedOverlay) {
            in.parentPrivilegedOverlayRole = true;
            break;
        }
        if (p->m_surfaceRole == SurfaceRole::Overlay)
            in.parentOverlayRole = true;
    }
    if (m_parentSurface)
        in.parent = m_parentSurface->stackingLayer();
    return deriveStackingLayer(in);
}

void SurfaceWrapper::setCaptureMask(bool captureMask)
{
    if (m_isCaptureMask == captureMask)
        return;
    m_isCaptureMask = captureMask;
    updateShowOnAllWorkspace();
    applyStackingLayer();
    Q_EMIT captureMaskChanged();
    // updateShowOnAllWorkspace() only calls updateVisible() when the derived
    // flag flips, and computeShowOnAllWorkspace() is an OR over the workspace id,
    // type, IM/snap/capture masks and role: for a surface that already satisfies
    // another term, toggling the capture mask leaves it true and the early return
    // skips the refresh. expectedVisible() reads showOnAllWorkspace(), so the
    // explicit call keeps this path correct rather than relying on the flip.
    updateVisible();
}

bool SurfaceWrapper::isCaptureMask() const
{
    return m_isCaptureMask;
}

bool SurfaceWrapper::inCaptureMaskSubtree() const
{
    for (const SurfaceWrapper *node = this; node; node = node->m_parentSurface) {
        if (node->m_isCaptureMask)
            return true;
    }
    return false;
}

int SurfaceWrapper::expectedStackingZ(StackingLayer layer) const
{
    // Every descendant of a capture mask (including popups mapped after
    // capture started) stays in the +10 sub-slot above the selector UI.
    if (layer == StackingLayer::Capture && inCaptureMaskSubtree())
        return stackingZ(layer, CaptureMaskZOffset);
    // Every wrapper in the LockScreen band (lock surfaces plus the popups that
    // inherit this band from their parent) sits below the lock-screen root UI
    // host, which occupies the same band at +0. Both being at the same z would
    // leave their relative order to childItems() insertion order, which nothing
    // guarantees, because syncStackingBand() only reorders wrappers.
    if (layer == StackingLayer::LockScreen)
        return stackingZ(layer, LockScreenSurfaceZOffset);
    return stackingZ(layer);
}

void SurfaceWrapper::applyStackingLayer()
{
    const StackingLayer layer = stackingLayer();
    const int zValue = expectedStackingZ(layer);
    auto *root = rootContainer();
    const bool layerUnchanged = root && root->stackingOrder().contains(this)
        && root->stackingOrder().layer(this) == layer;
    if (layerUnchanged && z() == zValue && m_appliedStackingLayer == layer)
        return;

    m_appliedStackingLayer = layer;
    QQuickItem::setZ(zValue);
    if (root) {
        RootSurfaceContainer::StackingUpdateBlocker blocker(root);
        if (root->surfaces().contains(this))
            root->restackSurface(this);
        propagateStackingLayerToSubSurfaces();
        return;
    }
    propagateStackingLayerToSubSurfaces();
}

void SurfaceWrapper::propagateStackingLayerToSubSurfaces()
{
    for (const auto &sub : std::as_const(m_subSurfaces))
        sub->updateStackingLayer();
}

void SurfaceWrapper::updateStackingLayer()
{
    int newExplicitAlwaysOnTop = alwaysOnTop();
    bool newExplicitAlwaysOnBottom = m_alwaysOnBottom;
    if (m_parentSurface) {
        newExplicitAlwaysOnTop += m_parentSurface->m_explicitAlwaysOnTop;
        newExplicitAlwaysOnBottom = newExplicitAlwaysOnBottom
            || m_parentSurface->m_explicitAlwaysOnBottom;
    }

    if (newExplicitAlwaysOnTop)
        newExplicitAlwaysOnBottom = false;

    const bool flagsChanged = m_explicitAlwaysOnTop != newExplicitAlwaysOnTop
        || m_explicitAlwaysOnBottom != newExplicitAlwaysOnBottom;
    m_explicitAlwaysOnTop = newExplicitAlwaysOnTop;
    m_explicitAlwaysOnBottom = newExplicitAlwaysOnBottom;

    // The derived layer can change through the role, state, parent band, or
    // capture mask sub-slot offset even when the explicit always-on-top flags did not.
    const StackingLayer nextLayer = stackingLayer();
    if (!flagsChanged && nextLayer == m_appliedStackingLayer
        && z() == expectedStackingZ(nextLayer))
        return;

    applyStackingLayer();
}

#ifndef DISABLE_XWAYLAND
void SurfaceWrapper::onXWaylandRequestActivate()
{
    auto *server = WaylandServer::instance();
    auto *xwaylandSurface = qobject_cast<WXWaylandSurface *>(m_shellSurface.data());
    if (!server || !xwaylandSurface)
        return;

    if (server->blockActivateSurface()) {
        setAttention(true);
        return;
    }

    WSeat *seat = xwaylandSurface->xwayland() ? xwaylandSurface->xwayland()->seat() : nullptr;
    if (!surface() || !surface()->mapped() || !hasInitialized()) {
        setPendingActivation(seat);
        if (surface() && surface()->mapped())
            tryFlushPendingActivation();
        return;
    }

    server->forceActivateSurface(this, Qt::OtherFocusReason, seat);
}

void SurfaceWrapper::updateXWaylandStackingState()
{
    auto *xwaylandSurface = qobject_cast<WXWaylandSurface *>(m_shellSurface.data());
    if (!xwaylandSurface)
        return;

    const bool above = xwaylandSurface->isAbove();
    const bool below = !above && xwaylandSurface->isBelow();
    setAlwaysOnBottom(below);
    setAlwaysOnTop(above);
    if (above) {
        stackToLast();
    } else if (below) {
        stackToFirst();
    }
}

void SurfaceWrapper::scheduleActiveXWaylandRaise()
{
    // Only a window that is already active when it maps needs this. One that
    // is activated later is raised, or deliberately left in place, by
    // FocusController::setActivatedSurface().
    if (m_type != Type::XWayland || m_isProxy || !m_isActivated || m_xwaylandRaisePending)
        return;

    m_xwaylandRaisePending = true;
    QMetaObject::invokeMethod(this,
                              &SurfaceWrapper::raiseActiveXWaylandStacking,
                              Qt::QueuedConnection);
}

void SurfaceWrapper::raiseActiveXWaylandStacking()
{
    // A prelaunch wrapper is already active when its X11 window maps, so
    // FocusController::setActivatedSurface() returns early and never raises
    // it, while wlroots restacks every newly mapped managed window below in
    // MapNotify. This runs queued so the pending XWM events have been
    // dispatched; raise the active window again to keep X11 input on it.
    if (!m_xwaylandRaisePending)
        return;
    m_xwaylandRaisePending = false;

    if (m_wrapperAboutToRemove || !m_isActivated || !surface() || !surface()->mapped())
        return;

    raiseXWaylandStacking();
}

void SurfaceWrapper::raiseXWaylandStacking()
{
    auto *xwaylandSurface = qobject_cast<WXWaylandSurface *>(m_shellSurface.data());
    if (!xwaylandSurface || xwaylandSurface->isBypassManager())
        return;

    // X11 has no stacking layers, and restacking above without a sibling puts
    // this window above every managed X11 window, including always-on-top ones
    // the compositor still paints above it. Stay below the lowest X11 window of
    // a higher layer so X11 input matches what is painted.
    if (auto *above = lowestXWaylandSurfaceAbove()) {
        xwaylandSurface->restack(qobject_cast<WXWaylandSurface *>(above->m_shellSurface.data()),
                                 WXWaylandSurface::XCB_STACK_MODE_BELOW);
        return;
    }

    xwaylandSurface->restack(nullptr, WXWaylandSurface::XCB_STACK_MODE_ABOVE);
}

SurfaceWrapper *SurfaceWrapper::lowestXWaylandSurfaceAbove() const
{
    if (!parentItem())
        return nullptr;

    auto *root = rootContainer();
    if (!root)
        return nullptr;

    const auto &order = root->stackingOrder();
    const StackingLayer myLayer = stackingLayer();
    SurfaceWrapper *lowest = nullptr;
    int lowestRank = 0;
    // entries() is a const reference; ordered() would allocate a whole QList on
    // every X11 activation just to walk it.
    for (const auto &entry : order.entries()) {
        auto *wrapper = qobject_cast<SurfaceWrapper *>(entry.item.data());
        if (!wrapper || wrapper == this || wrapper->m_isProxy || wrapper->m_type != Type::XWayland
            || !wrapper->surface() || !wrapper->surface()->mapped()) {
            continue;
        }
        if (wrapper->parentItem() != parentItem())
            continue;

        const StackingLayer wrapperLayer = wrapper->stackingLayer();
        const int wrapperRank = StackingOrder::rank(wrapperLayer);
        if (wrapperRank <= StackingOrder::rank(myLayer))
            continue;
        if (lowest && wrapperRank >= lowestRank)
            continue;

        auto *xwaylandSurface = qobject_cast<WXWaylandSurface *>(wrapper->m_shellSurface.data());
        if (xwaylandSurface && !xwaylandSurface->isBypassManager()) {
            lowest = wrapper;
            lowestRank = wrapperRank;
        }
    }

    return lowest;
}
#endif

void SurfaceWrapper::updateSizeCapabilities()
{
    if (!m_shellSurface) {
        return;
    }

    const bool resizable =
        !m_isSnapMask && m_shellSurface->hasCapability(WToplevelSurface::Capability::Resize);
    const bool maximizable =
        !m_isSnapMask && m_shellSurface->hasCapability(WToplevelSurface::Capability::Maximized);

    if (m_resizable != resizable) {
        m_resizable = resizable;
        Q_EMIT resizableChanged();
    }

    if (m_maximizable != maximizable) {
        m_maximizable = maximizable;
        Q_EMIT maximizableChanged();
    }
}

void SurfaceWrapper::updateHasActiveCapability(ActiveControlState state, bool value)
{
    bool oldValue = hasActiveCapability();
    m_hasActiveCapability.setFlag(state, value);
    if (oldValue != hasActiveCapability()) {
        if (hasActiveCapability())
            Q_EMIT activationRequested();
        else
            Q_EMIT inactivationRequested();
    }
}

void SurfaceWrapper::setActiveCapabilitySilently(ActiveControlState state, bool value)
{
    m_hasActiveCapability.setFlag(state, value);
}

void SurfaceWrapper::updateActivateCapability()
{
    updateHasActiveCapability(ActiveControlState::HasActivateCapability,
                                m_shellSurface
                                    && m_shellSurface->hasCapability(WToplevelSurface::Capability::Activate));
}

void SurfaceWrapper::updateFocusCapability()
{
    updateFocusControlState(FocusControlState::HasFocusCapability,
                            m_shellSurface && m_shellSurface->hasCapability(WToplevelSurface::Capability::Focus));
}

void SurfaceWrapper::updateFocusControlState(FocusControlState state, bool value)
{
    auto old = hasFocusCapability();
    m_focusControlStates.setFlag(state, value);
    auto now = hasFocusCapability();
    if (old != now) {
        if (m_surfaceItem)
            m_surfaceItem->setFocusPolicy(now ? Qt::StrongFocus : Qt::NoFocus);
        Q_EMIT hasFocusCapabilityChanged();
    }
}

bool SurfaceWrapper::hasActiveCapability() const
{
    return m_hasActiveCapability == ActiveControlState::Full;
}

bool SurfaceWrapper::hasCapability(WToplevelSurface::Capability cap) const
{
    // SplashScreen doesn't have a real shellSurface
    if (m_type == Type::SplashScreen) {
        if (cap == WToplevelSurface::Capability::Activate)
            return true;
        // Focus, Maximized, FullScreen, Resize
        return false;
    }
    if (m_isSnapMask
        && (cap == WToplevelSurface::Capability::Maximized
            || cap == WToplevelSurface::Capability::Resize))
        return false;
    return m_shellSurface && m_shellSurface->hasCapability(cap);
}

bool SurfaceWrapper::skipSwitcher() const
{
    return m_skipSwitcher || m_isXWaylandPopupLike;
}

void SurfaceWrapper::setSkipSwitcher(bool skip)
{
    if (m_skipSwitcher == skip)
        return;

    m_skipSwitcher = skip;
    Q_EMIT skipSwitcherChanged();
}

bool SurfaceWrapper::skipDockPreView() const
{
    return m_skipDockPreView;
}

void SurfaceWrapper::setSkipDockPreView(bool skip)
{
    if (!skip && (m_type != Type::XdgToplevel && m_type != Type::XWayland)) {
        qCWarning(lcTlSurface) << "Only XdgToplevel or XWayland surfaces are allowed to set "
                                      "`skipDockPreView` to false.";
        return;
    }

    if (m_skipDockPreView == skip)
        return;

    m_skipDockPreView = skip;
    Q_EMIT skipDockPreViewChanged();
}

bool SurfaceWrapper::skipMutiTaskView() const
{
    return m_skipMutiTaskView || m_isXWaylandPopupLike;
}

void SurfaceWrapper::setSkipMutiTaskView(bool skip)
{
    if (m_skipMutiTaskView == skip)
        return;

    m_skipMutiTaskView = skip;
    Q_EMIT skipMutiTaskViewChanged();
}

bool SurfaceWrapper::isDDEShellSurface() const
{
    return m_isDdeShellSurface;
}

void SurfaceWrapper::setIsDDEShellSurface(bool value)
{
    if (m_isDdeShellSurface == value)
        return;

    m_isDdeShellSurface = value;
    Q_EMIT isDDEShellSurfaceChanged();
}

SurfaceWrapper::SurfaceRole SurfaceWrapper::surfaceRole() const
{
    return m_surfaceRole;
}

void SurfaceWrapper::setSurfaceRole(SurfaceRole role)
{
    if (m_surfaceRole == role)
        return;

    const bool wasAlwaysOnTop = alwaysOnTop();
    m_surfaceRole = role;
    // Privileged overlay is exempt from workspace hiding (scene-level window).
    updateShowOnAllWorkspace();
    updateStackingLayer();
    if (auto *server = WaylandServer::instance(); server && server->policyCoordinator())
        server->policyCoordinator()->refreshSurface(this);

    if (wasAlwaysOnTop != alwaysOnTop())
        Q_EMIT alwaysOnTopChanged(alwaysOnTop());
    Q_EMIT surfaceRoleChanged();
}

std::optional<QPoint> SurfaceWrapper::autoPlaceCursorOffset() const
{
    return m_autoPlaceCursorOffset;
}

void SurfaceWrapper::setAutoPlaceCursorOffset(QPoint offset)
{
    if (m_autoPlaceCursorOffset == offset)
        return;

    m_autoPlaceCursorOffset = offset;
    // Cursor placement supersedes a stale fixed-position request; the two
    // modes are mutually exclusive and the later request wins.
    m_clientRequstPos.reset();
    setPositionAutomatic(false);
}

std::optional<QPointF> SurfaceWrapper::clientRequstPos() const
{
    return m_clientRequstPos;
}

void SurfaceWrapper::setClientRequstPos(QPointF pos)
{
    if (m_clientRequstPos == pos)
        return;

    m_clientRequstPos = pos;
    // A fixed position supersedes cursor placement; the two modes are mutually
    // exclusive and the later request wins.
    m_autoPlaceCursorOffset.reset();
    // An explicit position request (including 0,0) always pins the surface.
    setPositionAutomatic(false);
}

std::optional<QPointF> SurfaceWrapper::takeClientRequstPos()
{
    const auto pos = m_clientRequstPos;
    m_clientRequstPos.reset();
    return pos;
}

QPointF SurfaceWrapper::alignToPixelGrid(const QPointF &pos) const
{
    qreal devicePixelRatio = getOutputDevicePixelRatio(pos);
    qreal alignedX = std::round(pos.x() * devicePixelRatio) / devicePixelRatio;
    qreal alignedY = std::round(pos.y() * devicePixelRatio) / devicePixelRatio;
    return QPointF(alignedX, alignedY);
}

QRectF SurfaceWrapper::alignGeometryToPixelGrid(const QRectF &geometry) const
{
    qreal devicePixelRatio = getOutputDevicePixelRatio(geometry.center());
    qreal alignedX = std::round(geometry.x() * devicePixelRatio) / devicePixelRatio;
    qreal alignedY = std::round(geometry.y() * devicePixelRatio) / devicePixelRatio;
    qreal alignedWidth = std::round(geometry.width() * devicePixelRatio) / devicePixelRatio;
    qreal alignedHeight = std::round(geometry.height() * devicePixelRatio) / devicePixelRatio;

    QRectF result(alignedX, alignedY, alignedWidth, alignedHeight);
    return result;
}

qreal SurfaceWrapper::getOutputDevicePixelRatio(const QPointF &pos) const
{
    if (desktop())
        return desktop()->outputs()->scaleAt(pos);
    if (surface() && !surface()->outputs().isEmpty()) {
        const auto &outputs = surface()->outputs();

        if (outputs.size() == 1) {
            return outputs.first()->scale();
        }

        for (auto woutput : outputs) {
            if (woutput && woutput->isEnabled()) {
                QRectF outputGeometry(woutput->position(), woutput->size());
                if (outputGeometry.contains(pos)) {
                    return woutput->scale();
                }
            }
        }
    }

    return window() ? window()->effectiveDevicePixelRatio() : 1.0;
}
