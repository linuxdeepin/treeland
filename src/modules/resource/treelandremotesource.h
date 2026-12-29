// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QColor>
#include "modules/shortcut/shortcutcontroller.h"
#include "rep_treelandwindowtree_source.h"
#include "treelanddebugsocket.h"

#include <wglobal.h>


#include <QPointF>
#include <QPointer>
#include <QMutex>
#include <QTimer>
#include <QElapsedTimer>

class SurfaceWrapper;
class SurfaceContainer;
class TreelandConfig;
class WaylandServer;
class WorkspaceModel;

WAYLIB_SERVER_BEGIN_NAMESPACE
class WOutputRenderWindow;
WAYLIB_SERVER_END_NAMESPACE

WAYLIB_SERVER_USE_NAMESPACE

class TreelandRemoteSource : public WindowTreeRemoteSource
{
    Q_OBJECT

public:
    static void initialize(TreelandConfig *config, WaylandServer *server);

    explicit TreelandRemoteSource(QObject *parent = nullptr);
    ~TreelandRemoteSource() override;

    // False when construction gave up (no free socket name, bind or chmod
    // failed, or the source could not be published), which lets the caller
    // discard the object and retry later instead of caching a dead one.
    bool isPublished() const { return m_published; }

    QPointF cursorPosition() const override;
    TreelandInfo getTreelandInfo() override;

    // ---- access ----
    // The Release no-auth window opens the debug socket to every local user for
    // 30 minutes; every later remote call extends it. Only a caller that already
    // passed the sealed socket can ask, and in a release build that is root alone:
    // mode 0000 blocks the compositor's own user too, only CAP_DAC_OVERRIDE passes.
    bool requestNoAuth() override;
    // Login credentials are sent through the normal DDM/PAM flow.
    bool requestLogin(QString user, QString password) override;
    // Explicit privileged debug bypass; clears the compositor lock state.
    bool requestUnlock() override;

    // ---- inspection ----
    QList<WindowInfo> getWindows() override;
    QList<ClientInfo> getClients() override;
    IdleInfo getIdleInfo() override;

    // ---- runtime logging ----
    // Qt's logging rules are process-wide, so the rule set treeland-debug
    // applied lives in a process-global and outlives this source: toggling
    // remoteDebug recreates the source, and the rules have to survive that.
    QString getLogRules() override;
    QString getStartupLogRules() override;
    bool setLogRules(QString rules) override;

    // ---- window control ----
    bool activateWindow(qint64 id) override;
    bool closeWindow(qint64 id) override;
    bool minimizeWindow(qint64 id) override;
    bool toggleMaximized(qint64 id) override;
    bool toggleFullscreen(qint64 id) override;
    bool moveWindow(qint64 id, int x, int y) override;
    bool resizeWindow(qint64 id, int w, int h) override;
    bool setWindowWorkspace(qint64 id, int workspaceId) override;

    // ---- input / event injection ----
    bool moveCursor(QPointF pos) override;
    bool sendPointerButton(int button, bool pressed) override;
    bool sendPointerScroll(int steps) override;
    bool sendKey(int qtKey, bool pressed) override;

    // ---- image capture (asynchronous) ----
    // Starts an async grab; the encoded PNG bytes are delivered via the
    // captureResult signal. The compositor main thread is never blocked.
    // @p layerItemId is the scene item id printed by getSceneTree(), or 0 to
    // capture the output's last committed buffer.
    void captureOutput(QString outputName, qint64 layerItemId, bool compose) override;
    void captureWindow(qint64 id) override;
    // Image sampling is synchronous on renderEnd and limited to 10 Hz; per-frame
    // damage metadata remains available while image capture is rate-limited.
    bool startDamageRecording(QString outputName) override;
    bool stopDamageRecording() override;
    void keepDamageRecordingAlive() override;
    bool setDamageHighlight(bool enabled) override;
    bool setDamageHighlightColor(QColor color) override;
    bool setDamageHighlightOutlineColor(QColor color) override;
    bool setDamageHighlightFadeMs(int ms) override;
    bool setDamageTrackingEnabled(bool enabled) override;
    bool dumpBufferNodes(QString directory, qint64 windowId, QString item) override;

    // ---- live log streaming ----
    // Installs a Qt message handler that chains to the previous one and
    // emits logMessage() for messages whose category matches the filter.
    // The source saves and restores the logging rules and leases the stream
    // to the token owner; a missing keepalive expires it automatically.
    bool startLogStream(QString token, QString categoryFilter) override;
    void keepLogStreamAlive(QString token) override;
    bool stopLogStream(QString token) override;

    // ---- real-time monitoring ----
    QList<DebugEvent> getEvents(quint64 afterSeq) override;
    // ---- shortcut registry ----
    QList<ShortcutInfo> getShortcuts() override;
    qint64 focusedWindowId() override;
    qint64 windowUnderCursor() override;
    // ---- QtQuick scene inspection ----
    // Dumps the QQuickItem hierarchy of a window (id != 0) or the whole
    // render window (id == 0) as a pre-formatted text tree. With a non-empty
    // @p item (objectName or '/'-separated child index path) prints that
    // item's properties instead.
    QString getSceneTree(qint64 id, QString item) override;

protected:
    // Observes input events delivered to the render window. Installed lazily
    // only while a treeland-debug client is actively polling getEvents(), so
    // there is zero per-event overhead when nobody is monitoring.
    bool eventFilter(QObject *watched, QEvent *event) override;

private Q_SLOTS:
    void bindShortcutController();
    // Feed the shortcut registration/trigger stream into the event ring
    // buffer while capture is armed.
    void onShortcutRegistered(const ShortcutController::Binding &binding);
    void onShortcutUnregistered(const QString &name);
    void onShortcutTriggered(ShortcutAction action, const QString &name, bool isGesture,
                             ShortcutController::KeyFlags keyFlags);
    // Swipe gestures report only actionFinished() — never actionTriggered().
    void onShortcutFinished(ShortcutAction action, const QString &name, bool isTriggered);

private:
    // Static callback installed by startLogStream(): chains to the
    // previous handler, then queues logMessage() onto the active source's
    // thread when the message category matches the filter.
    static void logStreamMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg);
    void endLogStream(bool notifyClient);
    void onLogStreamIdleTimeout();
    void collectSurfaceInfos(QList<WindowInfo> &infos,
                             SurfaceWrapper *surface,
                             int layer,
                             const QString &containerName,
                             int z) const;
    void collectWorkspaceModelWindows(QList<WindowInfo> &infos,
                                      WorkspaceModel *workspaceModel,
                                      int layer,
                                      const QString &containerName) const;
    void collectCurrentWorkspaceModelWindows(QList<WindowInfo> &infos,
                                             WorkspaceModel *workspaceModel,
                                             int layer,
                                             const QString &containerName) const;
    WindowInfo buildWindowInfo(SurfaceWrapper *surface,
                               int layer,
                               const QString &containerName,
                               int z) const;
    LayerInfo buildLayerInfo(SurfaceContainer *container) const;

    // Collects every toplevel SurfaceWrapper (no parent surface) reachable from
    // the root container, in a stable display order. Used by the flat window
    // list, the client grouping and the id -> surface lookup.
    void collectAllToplevelSurfaces(QList<SurfaceWrapper *> &out) const;

    // Resolves a surface id (the wl_surface wl_resource id) to a live
    // SurfaceWrapper, or nullptr if no current surface matches.
    SurfaceWrapper *findSurfaceById(qint64 id) const;

    // Starts/stops capturing input events into m_events. Capturing is gated on
    // a live treeland-debug poller: it is armed on every getEvents() call and
    // torn down after a short idle interval, guaranteeing no overhead when no
    // client is connected.
    void startEventCapture();
    void stopEventCapture();
    void appendEvent(int type, qint64 target, const QString &detail);

    // Closes the no-auth window: the timer expired, or the source is being torn
    // down. Idempotent -- a closed socket and a 0700 directory are the target
    // state, not a transition. Rebinding the host is what revokes the
    // connections a peer opened while the window was open.
    void closeNoAuthWindow();
    // Binds the debug socket and publishes WindowTree on it. Used by the
    // constructor and by closeNoAuthWindow() when it has to drop peers.
    bool bindHost(const QString &socketPath);
    // Called by every remote method: a call is what keeps no-auth mode alive.
    void noteActivity() const;
    void clearDamageRecording();

    // Event ring buffer for real-time monitoring; populated only while a client
    // is actively polling getEvents().
    QList<DebugEvent> m_events;
    quint64 m_nextEventSeq = 1;
    static constexpr int MAX_EVENTS = 2000;
    bool m_eventCaptureActive = false;
    QTimer *m_eventIdleTimer = nullptr;
    // Controller whose shortcut signals feed the event ring buffer while
    // capture is armed (null when capture is off). Guarded: the source can
    // outlive the manager's controller when remoteDebug is toggled.
    QPointer<ShortcutController> m_shortcutController;
    // Active log-stream state (process-global, since qInstallMessageHandler
    // is process-wide and the callback can run on worker threads). The mutex
    // guards the pointer/filter/token snapshots shared with the message
    // handler; source thread access also clears it before the object dies.
    static QMutex s_logStreamMutex;
    static QtMessageHandler s_previousMessageHandler;
    static QString s_logStreamFilter;
    static QString s_logStreamToken;
    static TreelandRemoteSource *s_logStreamSource;
    bool m_logStreamActive = false;
    QString m_logStreamToken;
    QString m_logStreamSavedRules;
    QTimer *m_logStreamIdleTimer = nullptr;
    // Held for the lifetime of the QRemoteObjectHost so the socket name
    // claimed in the constructor stays ours (Wayland-style flock lock file,
    // see TreelandDebugSocketLock).
    TreelandDebugSocketLock m_debugSocketLock;
    QString m_debugSocketPath;
    // Release builds are the only ones that restrict the socket, so they are
    // also the only ones the access policy has to touch.
    bool m_socketRootOnly = false;
    // Turns no-auth mode off after a call-free window, so a forgotten request
    // cannot leave the debug channel open.
    QTimer *m_noAuthIdleTimer = nullptr;
    // True while the socket is open to every local user, so the teardown knows
    // whether peers may be holding a connection that has to be revoked.
    bool m_noAuthWindowOpen = false;
    bool m_damageRecording = false;
    QString m_damageRecordingOutput;
    quint64 m_damageRecordingSequence = 0;
    QTimer *m_damageRecordingIdleTimer = nullptr;
    QElapsedTimer m_damageRecordingCaptureClock;
    qint64 m_damageRecordingLastImageCaptureMs = -1;
    QMetaObject::Connection m_damageRenderConnection;
    bool m_published = false;
    // Mirrors what every output actually committed, fed by per-output
    // scheduleCommitJob callbacks on the current render window. Tracking
    // starts with the source and follows output additions/removals so the
    // first screenshot can read an already displayed frame.
    QPointer<WOutputRenderWindow> m_commitWindow;
    QObject *m_commitTracker = nullptr;
    void syncCommitTracker();
};
