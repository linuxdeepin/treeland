// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "lockscreen.h"

#include "interfaces/lockscreeninterface.h"
#include "output/output.h"
#include "core/waylandserver.h"
#include "utils/cmdline.h"
#include "common/treelandlogging.h"
#include "greeter/greeterproxy.h"

#include <woutputitem.h>

#ifdef EXT_SESSION_LOCK_V1
#include "core/rootsurfacecontainer.h"
#include "surface/surfacewrapper.h"
#include "workspace/workspace.h"

#include <wsessionlock.h>
#include <wsessionlocksurface.h>
#endif

WAYLIB_SERVER_USE_NAMESPACE

LockScreen::LockScreen(ILockScreen *impl, SurfaceContainer *parent, GreeterProxy *greeterProxy)
    : SurfaceContainer(parent)
    , m_impl(impl)
    , m_greeterProxy(greeterProxy)
    , m_delayTimer(std::make_unique<QTimer>(new QTimer))
{
    connect(m_delayTimer.get(), &QTimer::timeout, this, &LockScreen::unlock);

    m_delayTimer->setSingleShot(true);
    // Display desktop animation after lock screen animation with a delay of 300ms
    m_delayTimer->setInterval(300);

    // The global login view is lazily created when this container becomes
    // visible (locked) and destroyed when it hides (unlocked). Track the
    // output under the cursor so the login UI follows the mouse without
    // recomputing the output on every cursor motion.
    connect(this, &QQuickItem::visibleChanged, this, &LockScreen::onLoginViewVisibleChanged);

    connect(m_greeterProxy, &GreeterProxy::lockChanged, this, &LockScreen::onLockChanged);
    connect(m_greeterProxy, &GreeterProxy::showShutdownViewChanged,
            this, &LockScreen::onShutdownViewChanged);

    connect(rootContainer(),
            &RootSurfaceContainer::cursorOutputChanged,
            this,
            &LockScreen::repositionLoginView);
}

void LockScreen::lock()
{
    m_delayTimer->stop();

    // Do not early-return on isVisible(): the greeter may start in the
    // undecided state (surface visible, not yet locked), so lock() must
    // still flip the lock state afterwards.
    setVisible(true);

    if (!m_greeterProxy->isLocked())
        m_greeterProxy->lock();
}

void LockScreen::shutdown(WaylandServer::ShutdownMenuFocus focus)
{
    // ext_session_lock_v1 does not support shutdown
    if (!m_impl) {
        qCWarning(lcTlShell) << "Attempt to shutdown with no compatible lockscreen implementation!";
        Q_EMIT unlock();
        return;
    }

    // Set before the menu shows: the view picks its initial focus as it loads.
    // A repeat request while the menu is already up only moves that focus.
    m_greeterProxy->setShutdownMenuFocus(focus);

    if (!isVisible())
        setVisible(true);

    if (!m_greeterProxy->showShutdownView()) {
        m_delayTimer->stop();
        setShutdownMenuActive(true);
        m_greeterProxy->setShowShutdownView(true);
    }
}

void LockScreen::setShutdownMenuActive(bool active)
{
    if (m_shutdownMenuActive == active)
        return;

    m_shutdownMenuActive = active;
    if (m_loginView)
        m_loginView->setProperty("shutdownMenuActive", active);
}

void LockScreen::onLockChanged(bool locked)
{
    if (!locked)
        return;

    m_delayTimer->stop();
    setShutdownMenuActive(false);
}

void LockScreen::onShutdownViewChanged(bool show)
{
    // With an output, Greeter signals when its background has finished fading.
    if (!show && m_shutdownMenuActive && m_components.empty())
        onHideAnimationFinished();
}

void LockScreen::switchUser()
{
    // ext_session_lock_v1 does not support user switching
    if (!m_impl) {
        qCWarning(lcTlShell) << "Attempt to switch user with no compatible lockscreen implementation!";
        Q_EMIT unlock();
        return;
    }

    if (isVisible()) {
        return;
    }

    setVisible(true);

    Q_EMIT m_greeterProxy->switchUser();
}

void LockScreen::addOutput(Output *output)
{
    qCDebug(lcTlShell) << "Adding output to lock screen:" << output;

    SurfaceContainer::addOutput(output);
    auto outputItem = output->outputItem();
    connect(outputItem, &WOutputItem::geometryChanged, this, &LockScreen::repositionLoginView);

#if EXT_SESSION_LOCK_V1
    connect(outputItem, &WOutputItem::geometryChanged, this, &LockScreen::onOutputGeometryChanged);
    const auto &[_, ok] = m_lockSurfaces.emplace(outputItem, nullptr);
    Q_ASSERT(ok);
#endif

    if (!m_impl) {
        return;
    }

    auto *item = m_impl->createLockScreen(output, this);
    if (!item) {
        qCWarning(lcTlShell) << "Failed to create lock screen item for output" << output;
        return;
    }
    item->setZ(GreeterZOrder);

    connect(item, SIGNAL(hideAnimationFinished()), this, SLOT(onHideAnimationFinished()));

    m_components.insert(
        { output, std::unique_ptr<QQuickItem, void (*)(QQuickItem *)>(item, [](QQuickItem *item) {
              item->deleteLater();
          }) });

    repositionLoginView();
}

bool LockScreen::isLocked() const
{
    return isVisible();
}

void LockScreen::removeOutput(Output *output)
{
    qCDebug(lcTlShell) << "Removing output from lock screen:" << output;

    SurfaceContainer::removeOutput(output);
    auto outputItem = output->outputItem();
    disconnect(outputItem, &WOutputItem::geometryChanged, this, &LockScreen::repositionLoginView);

#if EXT_SESSION_LOCK_V1
    disconnect(outputItem,
               &WOutputItem::geometryChanged,
               this,
               &LockScreen::onOutputGeometryChanged);
    m_lockSurfaces.erase(outputItem);
    m_fallbackItems.erase(outputItem);

    if (!m_impl) {
        return;
    }
#endif
    const bool removedLastGreeter = m_components.erase(output) != 0 && m_components.empty();
    repositionLoginView();
    if (removedLastGreeter && m_shutdownMenuActive)
        onHideAnimationFinished();
}

void LockScreen::onAnimationPlayed()
{
    if (!m_delayTimer->isActive()) {
        m_delayTimer->start();
    }
}

void LockScreen::onAnimationPlayFinished()
{
    auto *item = qobject_cast<QQuickItem *>(sender());
    Q_ASSERT(item);

    setVisible(false);
}

void LockScreen::onHideAnimationFinished()
{
    if (isVisible() && !m_greeterProxy->isLocked() && !m_greeterProxy->showShutdownView()) {
        setVisible(false);
        setShutdownMenuActive(false);
    }
}

bool LockScreen::available() const
{
    return m_impl != nullptr;
}

void LockScreen::onLoginViewVisibleChanged()
{
    if (isVisible()) {
        createLoginView();
    } else {
        destroyLoginView();
    }
}

void LockScreen::createLoginView()
{
    if (!m_impl || m_loginView) {
        return;
    }

    qCDebug(lcTlShell) << "Creating global login view for lock screen";
    auto *item = m_impl->createLockView(this);
    if (!item) {
        qCWarning(lcTlShell) << "Failed to create global login view";
        return;
    }

    connect(item, SIGNAL(animationPlayed()), this, SLOT(onAnimationPlayed()));
    connect(item, SIGNAL(animationPlayFinished()), this, SLOT(onAnimationPlayFinished()));

    m_loginView = item;
    m_loginView->setProperty("shutdownMenuActive", m_shutdownMenuActive);
    m_loginView->setZ(LoginViewZOrder);
    repositionLoginView();
}

void LockScreen::destroyLoginView()
{
    if (!m_loginView) {
        return;
    }
    qCDebug(lcTlShell) << "Destroying global login view for lock screen";
    m_loginView->deleteLater();
    m_loginView = nullptr;
}

Output *LockScreen::followerOutput() const
{
    auto *root = rootContainer();
    if (auto *out = root->cursorOutput()) {
        return out;
    }
    return root->primaryOutput();
}

void LockScreen::repositionLoginView()
{
    if (!m_loginView) {
        return;
    }

    auto *out = followerOutput();
    const auto greeter = m_components.find(out);
    m_loginView->setProperty("greeter", QVariant::fromValue(
        greeter == m_components.end() ? nullptr : greeter->second.get()));
    if (!out) {
        return;
    }

    const auto pos = out->outputItem()->position();
    const auto size = out->outputItem()->size();

    m_loginView->setX(pos.x());
    m_loginView->setY(pos.y());
    m_loginView->setWidth(size.width());
    m_loginView->setHeight(size.height());
}
#if EXT_SESSION_LOCK_V1
// ext_session_lock_v1 capabilities

void LockScreen::doRemoveLockSurface(WSessionLockSurface *surface)
{
    if (!surface) {
        return;
    }

    auto wrapper = rootContainer()->getSurface(surface);
    if (!wrapper) {
        qCWarning(lcTlShell) << "Removing lock surface with no container attached";
        return;
    }
    rootContainer()->destroyForSurface(wrapper);
}


void LockScreen::onLockSurfaceAdded(WSessionLockSurface *surface)
{
    if (!m_sessionLock) {
        return;
    }
    auto output = WaylandServer::instance()->getOutput(surface->output());

    if (!output) {
        qCWarning(lcTlShell) << "Lock surface added with no output!";
        return;
    }

    auto outputItem = output->outputItem();

    m_fallbackItems.erase(outputItem);
    // protocol error if multiple surfaces for one output
    Q_ASSERT(!m_lockSurfaces[outputItem]);
    m_lockSurfaces[outputItem] = std::unique_ptr<WSessionLockSurface, std::function<void(WSessionLockSurface*)>>(surface, [this](WSessionLockSurface* s) {
        doRemoveLockSurface(s);
    });

    // Configure the lock surface to match the output's full size
    surface->configureSize(outputItem->size().toSize());

    auto wrapper = new SurfaceWrapper(
        WaylandServer::instance()->qmlEngine(), surface, SurfaceWrapper::Type::LockScreen);

    wrapper->setNoDecoration(true);
    wrapper->setSkipMutiTaskView(true);
    wrapper->setSkipSwitcher(true);
    wrapper->setOwnsOutput(output);
    wrapper->setPosition(outputItem->position());

    addSurface(wrapper);

    wrapper->setHasInitializeContainer(true);

    // Lock surfaces have no Activate capability, so ask for focus directly
    // once mapped; its INT_MAX priority keeps lower-priority surfaces from
    // taking it back.
    connect(wrapper, &SurfaceWrapper::hasFocusCapabilityChanged, this, [wrapper] {
        if (wrapper->hasFocusCapability())
            WaylandServer::instance()->requestKeyboardFocus(wrapper);
    });
}

void LockScreen::onLockSurfaceRemoved(WSessionLockSurface *surface)
{
    if (!m_sessionLock) {
        return;
    }
    auto output = WaylandServer::instance()->getOutput(surface->output());
    if (!output) {
        qCWarning(lcTlShell) << "removing lock surface with no output!";
        return;
    }

    auto outputItem = output->outputItem();

    if (m_lockSurfaces[outputItem]) {
        if (isLocked()) {
            // display a solid color for output
            createFallbackItem(outputItem);
        }
        m_lockSurfaces[outputItem].reset();
    }
}

void LockScreen::onOutputGeometryChanged()
{
    WOutputItem *outputItem = qobject_cast<WOutputItem *>(QObject::sender());
    const auto it = m_lockSurfaces.find(outputItem);
    if (it == m_lockSurfaces.end()) {
        return;
    }

    auto *lockSurface = it->second.get();
    if (lockSurface) {
        // Resize the lock surface to match the new output size
        lockSurface->configureSize(outputItem->size().toSize());

        auto wrapper = rootContainer()->getSurface(lockSurface);
        if (wrapper) {
            wrapper->setPosition(outputItem->position());
        }
    }
}

void LockScreen::onExternalLock(WSessionLock *lock)
{
    if (isVisible()) {
        lock->finish();
        return;
    }

    m_sessionLock = lock;

    QObject::connect(lock, &WSessionLock::surfaceAdded, this, &LockScreen::onLockSurfaceAdded);
    QObject::connect(lock, &WSessionLock::surfaceRemoved, this, &LockScreen::onLockSurfaceRemoved);
    QObject::connect(lock, &WSessionLock::unlocked, this, &LockScreen::onExternalUnlock);
    QObject::connect(lock, &WSessionLock::canceled, this, &LockScreen::onExternalUnlock);
    QObject::connect(lock, &WSessionLock::abandoned, this, &LockScreen::onExternalLockAbandoned);

    setVisible(true);

    // Snapshot the focused surface and clear focus until the lock surface maps.
    // primary seat only, upgrade when lock surfaces become per-seat.
    auto *server = WaylandServer::instance();
    m_lockFocusRestoreSurface = server->activatedSurface();
    server->requestKeyboardFocus(nullptr);
}

void LockScreen::onExternalUnlock() {
    if (!m_sessionLock || !isLocked()) {
        qCCritical(lcTlShell) << "Session lock identified as unlocked but screen is not externally locked?";
        return;
    }
    setVisible(false);
    for (auto &[_, surface] : m_lockSurfaces) {
        surface.reset();
    }
    m_fallbackItems.clear();
    m_sessionLock = nullptr;
    Q_EMIT unlock();
    // After finishLockScreenTransition() so the snapshot wins over its generic restore.
    restoreLockedSessionFocus();
}

void LockScreen::restoreLockedSessionFocus()
{
    auto *server = WaylandServer::instance();
    auto *restore = m_lockFocusRestoreSurface.data();

    // Fall back to the latest active window when the snapshot is gone/unfocusable.
    if (!restore || !restore->hasFocusCapability())
        restore = server->workspace()->current()->latestActiveSurface();

    if (restore)
        server->requestKeyboardFocus(restore, Qt::NoFocusReason);

    m_lockFocusRestoreSurface.clear();
}

void LockScreen::onExternalLockAbandoned() {
    if (!m_impl || !m_sessionLock) {
        return;
    }
    if (!isLocked()) {
        qCCritical(lcTlShell) << "Session lock identified as abandoned but screen is not locked?";
        return;
    }

    qCWarning(lcTlShell) << "locking client likely died";

    m_sessionLock = nullptr;

    for (auto &[_, surface] : m_lockSurfaces) {
        surface.reset();
    }
    m_fallbackItems.clear();

    m_greeterProxy->lock();
}

void LockScreen::createFallbackItem(WOutputItem *outputItem)
{
    if (!outputItem || m_fallbackItems.find(outputItem) != m_fallbackItems.end()) {
        return;
    }

    auto *engine = WaylandServer::instance()->qmlEngine();
    Q_ASSERT(engine);

    auto *fallbackItem = engine->createLockScreenFallback(this, {
        {"outputItem", QVariant::fromValue(outputItem)}
    });
    Q_ASSERT(fallbackItem);

    m_fallbackItems[outputItem] = std::unique_ptr<QQuickItem, std::function<void(QQuickItem*)>>(
        fallbackItem, [](QQuickItem *item) {
            if (item) {
                item->deleteLater();
            }
        });
}
#endif
