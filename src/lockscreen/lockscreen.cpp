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

LockScreen::LockScreen(ILockScreen *impl, RootSurfaceContainer *root, GreeterProxy *greeterProxy)
    : QObject(root)
    , m_root(root)
    , m_impl(impl)
    , m_greeterProxy(greeterProxy)
    , m_delayTimer(std::make_unique<QTimer>(new QTimer))
{
    connect(m_delayTimer.get(), &QTimer::timeout, this, &LockScreen::unlock);

    m_delayTimer->setSingleShot(true);
    // Display desktop animation after lock screen animation with a delay of 300ms
    m_delayTimer->setInterval(300);

    // The lock-screen UI host is a root-level sibling of the lock surface
    // wrappers (also in the LockScreen band). It owns the greeter/fallback
    // items and is destroyed together with this object, not left behind on
    // root after LockScreenManager tears the lock screen down.
    m_rootItem = new QQuickItem;
    if (auto *engine = WaylandServer::instance() ? WaylandServer::instance()->qmlEngine() : nullptr)
        QQmlEngine::setContextForObject(m_rootItem, engine->rootContext());
    m_rootItem->setParent(this);
    m_rootItem->setParentItem(m_root);
    m_root->registerRootUiItem(RootUiRole::LockScreenRoot, m_rootItem);
    m_rootItem->setWidth(m_root->width());
    m_rootItem->setHeight(m_root->height());
    m_rootItem->setVisible(false);
    m_rootItem->setEnabled(false);

    // The global login view is lazily created when the lock screen becomes
    // visible (locked) and destroyed when it hides (unlocked). Track the
    // output under the cursor so the login UI follows the mouse without
    // recomputing the output on every cursor motion.
    connect(m_rootItem, &QQuickItem::visibleChanged, this, &LockScreen::onLoginViewVisibleChanged);

    connect(m_greeterProxy, &GreeterProxy::lockChanged, this, &LockScreen::onLockChanged);

    connect(m_root,
            &RootSurfaceContainer::cursorOutputChanged,
            this,
            &LockScreen::repositionLoginView);
    connect(m_root, &QQuickItem::widthChanged, this, [this] {
        m_rootItem->setWidth(m_root->width());
        if (m_loginViewHost)
            m_loginViewHost->setWidth(m_root->width());
    });
    connect(m_root, &QQuickItem::heightChanged, this, [this] {
        m_rootItem->setHeight(m_root->height());
        if (m_loginViewHost)
            m_loginViewHost->setHeight(m_root->height());
    });
}

LockScreen::~LockScreen()
{
    // The greeter proxy keeps a raw pointer; do not leave it dangling after
    // LockScreenManager drops this instance (e.g. implementation teardown).
    if (m_greeterProxy && m_greeterProxy->lockScreen() == this)
        m_greeterProxy->setLockScreen(nullptr);
    // m_rootItem and m_loginViewHost are QObject children of this and are
    // deleted automatically; detach them from the visual scene first so no
    // dangling child item stays parented to root while it is being destroyed.
    if (m_loginViewHost)
        m_loginViewHost->setParentItem(nullptr);
    if (m_rootItem)
        m_rootItem->setParentItem(nullptr);
    m_loginView = nullptr;
}

bool LockScreen::isVisible() const
{
    return m_rootItem && m_rootItem->isVisible();
}

void LockScreen::setVisible(bool visible)
{
    if (!m_rootItem || m_rootItem->isVisible() == visible)
        return;
    m_rootItem->setVisible(visible);
    m_rootItem->setEnabled(visible);
    Q_EMIT visibleChanged(visible);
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
        m_greeterProxy->setShowShutdownView(true);
    }
}

void LockScreen::onLockChanged(bool locked)
{
    // A lock that lands while the hide delay runs must not be undone by it.
    if (locked)
        m_delayTimer->stop();
}

void LockScreen::onSwitchUserRequested()
{
    // The menu lives on the greeter, the user list on the login view.
    if (m_loginView)
        QMetaObject::invokeMethod(m_loginView, "switchUser");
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
    if (!output || !output->outputItem())
        return;

    // Mirror outputs render a copy of their source screen and must not build
    // a greeter: a mirror is not in the layout, so it would land at (0,0).
    if (!output->isSource()) {
        return;
    }

    auto outputItem = output->outputItem();
#if EXT_SESSION_LOCK_V1
    if (m_lockSurfaces.find(outputItem) != m_lockSurfaces.end())
        return;
#else
    if (m_components.find(output) != m_components.end())
        return;
#endif

    qCDebug(lcTlShell) << "Adding output to lock screen:" << output;

    connect(outputItem,
            &WOutputItem::geometryChanged,
            this,
            &LockScreen::repositionLoginView,
            Qt::UniqueConnection);

#if EXT_SESSION_LOCK_V1
    connect(outputItem,
            &WOutputItem::geometryChanged,
            this,
            &LockScreen::onOutputGeometryChanged,
            Qt::UniqueConnection);
    m_lockSurfaces.emplace(outputItem, nullptr);
    if (m_sessionLock && isVisible())
        createFallbackItem(outputItem);
#endif

    if (!m_impl) {
        return;
    }

    auto *item = m_impl->createLockScreen(output, m_rootItem);
    if (!item) {
        qCWarning(lcTlShell) << "Failed to create lock screen item for output" << output;
        return;
    }
    item->setZ(0);

    connect(item, SIGNAL(hideAnimationFinished()), this, SLOT(onHideAnimationFinished()));
    connect(item, SIGNAL(switchUserRequested()), this, SLOT(onSwitchUserRequested()));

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
    if (!output)
        return;

    qCDebug(lcTlShell) << "Removing output from lock screen:" << output;

    auto outputItem = output->outputItem();
    if (outputItem) {
        disconnect(outputItem, &WOutputItem::geometryChanged, this, &LockScreen::repositionLoginView);

#if EXT_SESSION_LOCK_V1
        disconnect(outputItem,
                   &WOutputItem::geometryChanged,
                   this,
                   &LockScreen::onOutputGeometryChanged);
        m_lockSurfaces.erase(outputItem);
        m_fallbackItems.erase(outputItem);
#endif
    }

#if EXT_SESSION_LOCK_V1
    if (!m_impl) {
        return;
    }
#endif
    const bool removedLastGreeter = m_components.erase(output) != 0 && m_components.empty();
    repositionLoginView();
    // The greeter that was fading out is gone: nothing will report the end of
    // its exit animation, so finish the hide it was leading to.
    if (removedLastGreeter)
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
    if (isVisible() && !m_greeterProxy->isLocked() && !m_greeterProxy->showShutdownView())
        setVisible(false);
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
    // The login view must paint above the lock surface wrappers, which are
    // root-level siblings in the LockScreen band. Place it in the +10 sub-slot
    // directly under root so its z always wins over those wrappers.
    if (!m_loginViewHost) {
        m_loginViewHost = new QQuickItem;
        if (auto *engine = WaylandServer::instance() ? WaylandServer::instance()->qmlEngine() : nullptr)
            QQmlEngine::setContextForObject(m_loginViewHost, engine->rootContext());
        m_loginViewHost->setParent(this);
        m_loginViewHost->setParentItem(m_root);
        m_root->registerRootUiItem(RootUiRole::LockScreenLoginView, m_loginViewHost);
        m_loginViewHost->setWidth(m_root->width());
        m_loginViewHost->setHeight(m_root->height());
    }
    auto *item = m_impl->createLockView(m_loginViewHost);
    if (!item) {
        qCWarning(lcTlShell) << "Failed to create global login view";
        m_loginViewHost->setParentItem(nullptr);
        m_loginViewHost->deleteLater();
        m_loginViewHost = nullptr;
        return;
    }

    connect(item, SIGNAL(animationPlayed()), this, SLOT(onAnimationPlayed()));
    connect(item, SIGNAL(animationPlayFinished()), this, SLOT(onAnimationPlayFinished()));

    m_loginView = item;
    m_loginView->setZ(0);
    repositionLoginView();
}

void LockScreen::destroyLoginView()
{
    if (!m_loginView && !m_loginViewHost) {
        return;
    }
    qCDebug(lcTlShell) << "Destroying global login view for lock screen";
    if (m_loginView) {
        m_loginView->deleteLater();
        m_loginView = nullptr;
    }
    if (m_loginViewHost) {
        m_loginViewHost->setParentItem(nullptr);
        m_loginViewHost->deleteLater();
        m_loginViewHost = nullptr;
    }
}

Output *LockScreen::followerOutput() const
{
    auto *root = m_root;
    if (auto *out = root->cursorOutput()) {
        return out;
    }
    return root->primaryOutput();
}

void LockScreen::repositionLoginView()
{
    auto *out = followerOutput();

    // The power menu belongs to the output the login view follows.
    for (auto &[greeterOutput, greeterItem] : m_components) {
        greeterItem->setProperty("isCursorOutput", greeterOutput == out);
    }

    if (!m_loginView) {
        return;
    }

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

    auto wrapper = m_root->getSurface(surface);
    if (!wrapper) {
        qCWarning(lcTlShell) << "Removing lock surface with no container attached";
        return;
    }
    m_root->destroyForSurface(wrapper);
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

    m_root->addSurface(wrapper);
    wrapper->setInitialized(true);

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

    const auto it = m_lockSurfaces.find(outputItem);
    if (it != m_lockSurfaces.end() && it->second) {
        if (isLocked()) {
            // display a solid color for output
            createFallbackItem(outputItem);
        }
        it->second.reset();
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

        auto wrapper = m_root->getSurface(lockSurface);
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
    for (auto &[_, surface] : m_lockSurfaces) {
        surface.reset();
    }
    m_fallbackItems.clear();
    m_sessionLock = nullptr;
    Q_EMIT unlockAndHide();
    // After finishUnlock() so the snapshot wins over its generic restore.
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

    auto *fallbackItem = engine->createLockScreenFallback(m_rootItem, {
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
