// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "debugserver.h"

#include "debugswitch.h"
#include "treelanddebugsocket.h"

#include <QHostAddress>
#include <QHttpServerRequest>
#include <QHttpServerResponse>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QWebSocket>
#include <QTimer>

#include <QHttpHeaders>

#include <functional>
#include <algorithm>

DebugServer::DebugServer(const QStringList &urls, const QString &name, int timeoutMs,
                         int connectTimeoutMs, QObject *parent)
    : QObject(parent)
    , m_urls(urls)
    , m_name(name)
    , m_timeoutMs(timeoutMs)
    , m_connectTimeoutMs(connectTimeoutMs)
{
}

bool DebugServer::createSession(Session &session)
{
    // Same rule as the one-shot client: an absent local socket cannot connect, so
    // probing it would only stall this request for a probe timeout.
    return connectSession(session, treelandDebugExistingSocketUrls(m_urls), m_name, m_connectTimeoutMs);
}

QJsonObject DebugServer::sessionRequest(const std::function<QJsonObject(Session &)> &work)
{
    Session session;
    if (!createSession(session))
        return {{"ok", false}, {"error", QStringLiteral("failed to connect to remote object node")}};

    return work(session);
}

// Converts a QJsonValue that may be a string or a number into a target
// token string. MCP clients may send a numeric window id as a JSON number;
// QJsonValue::toString() returns an empty string for numbers, so we handle
// both types here.
static QString targetToString(const QJsonValue &val)
{
    if (val.isString())
        return val.toString();
    if (val.isDouble())
        return QString::number(val.toInteger());
    return {};
}

// Parses the optional "layer"/"compose" fields shared by the JSON (WebSocket and
// MCP) screenshot commands. Returns false and sets *error when a field has the
// wrong type or the two are combined.
static bool parseScreenshotOptions(const QJsonObject &args, qint64 *layerItemId, bool *compose, QString *error)
{
    *layerItemId = 0;
    *compose = false;
    const auto layerValue = args.value("layer");
    if (!layerValue.isUndefined() && !layerValue.isNull()) {
        // Scene ids are whole numbers within qint64: "3" and 1.5 are mistakes,
        // not ids, and out-of-range doubles must not be cast before checking.
        const qint64 id = layerValue.isDouble() ? layerValue.toInteger(-1) : -1;
        if (id < 1) {
            *error = QStringLiteral("layer must be a positive scene item id");
            return false;
        }
        *layerItemId = id;
    }
    const auto composeValue = args.value("compose");
    if (!composeValue.isUndefined() && !composeValue.isNull()) {
        if (!composeValue.isBool()) {
            *error = QStringLiteral("compose must be a boolean");
            return false;
        }
        *compose = composeValue.toBool();
    }
    if (*compose && *layerItemId > 0) {
        *error = QStringLiteral("layer and compose are mutually exclusive");
        return false;
    }
    return true;
}

// Adds CORS headers to a response so a browser-based frontend can call the
// API directly.
static QHttpServerResponse addCorsHeaders(QHttpServerResponse response)
{
    auto headers = response.headers();
    headers.replaceOrAppend(QHttpHeaders::WellKnownHeader::AccessControlAllowOrigin, "*");
    headers.replaceOrAppend(QHttpHeaders::WellKnownHeader::AccessControlAllowMethods,
                            "GET, POST, OPTIONS");
    headers.replaceOrAppend(QHttpHeaders::WellKnownHeader::AccessControlAllowHeaders,
                            "Content-Type");
    response.setHeaders(std::move(headers));
    return response;
}

// Wraps a QJsonObject-producing handler so its response includes CORS headers.
// QHttpServer auto-serializes QJsonObject to application/json.
static QHttpServerResponse jsonCorsResponse(const QJsonObject &obj,
                                            QHttpServerResponse::StatusCode status = QHttpServerResponse::StatusCode::Ok)
{
    return addCorsHeaders(QHttpServerResponse(obj, status));
}

bool DebugServer::listen(const QString &host, int port)
{
    auto *tcpServer = new QTcpServer(this);
    if (!tcpServer->listen(QHostAddress(host), port)) {
        delete tcpServer;
        return false;
    }
    if (!m_httpServer.bind(tcpServer)) {
        delete tcpServer;
        return false;
    }

    // Allow WebSocket upgrades on any path — clients connect to /ws.
    m_httpServer.addWebSocketUpgradeVerifier(this, [](const QHttpServerRequest &) {
        return QHttpServerWebSocketUpgradeResponse::accept();
    });

    // --- Inspection routes ---
    m_httpServer.route("/api/tree", [this]() {
        return jsonCorsResponse(handleTree());
    });
    m_httpServer.route("/api/cursor", [this]() {
        return jsonCorsResponse(handleCursor());
    });
    m_httpServer.route("/api/windows", [this]() {
        return jsonCorsResponse(handleWindows());
    });
    m_httpServer.route("/api/clients", [this]() {
        return jsonCorsResponse(handleClients());
    });
    m_httpServer.route("/api/idle", [this]() {
        return jsonCorsResponse(handleIdle());
    });
    m_httpServer.route("/api/shortcuts", [this]() {
        return jsonCorsResponse(handleShortcuts());
    });
    m_httpServer.route("/api/focused", [this]() {
        return jsonCorsResponse(handleFocused());
    });
    m_httpServer.route("/api/cursor-window", [this]() {
        return jsonCorsResponse(handleCursorWindow());
    });
    m_httpServer.route("/api/window", [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleWindow(request));
    });
    m_httpServer.route("/api/scene", [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleScene(request));
    });
    m_httpServer.route("/api/no-auth", [this]() {
        return jsonCorsResponse(handleNoAuth());
    });
    m_httpServer.route("/api/debug", [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleDebug(request));
    });

    // --- Window control routes ---
    m_httpServer.route("/api/activate", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleActivate(request));
    });
    m_httpServer.route("/api/close", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleClose(request));
    });
    m_httpServer.route("/api/minimize", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleMinimize(request));
    });
    m_httpServer.route("/api/maximize", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleMaximize(request));
    });
    m_httpServer.route("/api/fullscreen", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleFullscreen(request));
    });
    m_httpServer.route("/api/move", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleMove(request));
    });
    m_httpServer.route("/api/resize", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleResize(request));
    });
    m_httpServer.route("/api/workspace", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleWorkspace(request));
    });

    // --- Input / event routes ---
    m_httpServer.route("/api/move-cursor", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleMoveCursor(request));
    });
    m_httpServer.route("/api/event/motion", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleEventMotion(request));
    });
    m_httpServer.route("/api/event/button", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleEventButton(request));
    });
    m_httpServer.route("/api/event/key", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleEventKey(request));
    });
    m_httpServer.route("/api/events", [this](const QHttpServerRequest &request) {
        return jsonCorsResponse(handleEvents(request));
    });

    // --- Image capture routes (return raw PNG bytes) ---
    m_httpServer.route("/api/screenshot/output", [this](const QHttpServerRequest &request) {
        return addCorsHeaders(handleScreenshotOutput(request));
    });
    m_httpServer.route("/api/screenshot/window", [this](const QHttpServerRequest &request) {
        return addCorsHeaders(handleScreenshotWindow(request));
    });

    // --- MCP (Model Context Protocol) Streamable HTTP endpoint ---
    // POST /mcp handles JSON-RPC initialize / tools/list / tools/call.
    m_httpServer.route("/mcp", QHttpServerRequest::Method::Post,
                       [this](const QHttpServerRequest &request) {
        return handleMcpPost(request);
    });

    // --- CORS preflight handler ---
    // Any OPTIONS request returns 204 with CORS headers so browsers can
    // pre-flight before actual API calls.  Other unmatched paths return a
    // 404 JSON body.
    m_httpServer.setMissingHandler(this, [](const QHttpServerRequest &request) {
        if (request.method() == QHttpServerRequest::Method::Options)
            return addCorsHeaders(QHttpServerResponse(QHttpServerResponse::StatusCode::NoContent));
        return addCorsHeaders(QHttpServerResponse(
            QJsonObject{{"ok", false}, {"error", "not found"}},
            QHttpServerResponse::StatusCode::NotFound));
    });

    connect(&m_httpServer, &QAbstractHttpServer::newWebSocketConnection,
            this, &DebugServer::onNewWebSocketConnection);

    return true;
}

// --- Inspection handlers ---

QJsonObject DebugServer::handleTree()
{
    return sessionRequest([this](Session &session) {
        TreelandInfo info;
        if (!waitSlot(session.replica->getTreelandInfo(), m_timeoutMs, &info))
            return QJsonObject{{"ok", false}, {"error", "getTreelandInfo() failed"}};
        QJsonObject data = treelandInfoToJson(info);
        QList<RootUiItemInfo> rootUiItems;
        // Omit rootUiItems on RPC failure/timeout (or older compositors) so
        // callers can distinguish failure from an empty list.
        if (waitSlot(session.replica->getRootUiItems(), m_timeoutMs, &rootUiItems))
            data.insert(QStringLiteral("rootUiItems"), rootUiItemsToJson(rootUiItems));
        return QJsonObject{{"ok", true}, {"data", data}};
    });
}

QJsonObject DebugServer::handleCursor()
{
    return sessionRequest([this](Session &session) {
        const QPointF pos = session.replica->cursorPosition();
        QJsonObject data = pointToJson(pos);
        // The CLI's `cursor` prints the window under the cursor too; 0 when
        // there is none (or the compositor did not answer), as xdotool does.
        qint64 cursorWindow = 0;
        waitSlot(session.replica->windowUnderCursor(), m_timeoutMs, &cursorWindow);
        data.insert(QStringLiteral("window"), cursorWindow);
        return QJsonObject{{"ok", true}, {"data", data}};
    });
}

QJsonObject DebugServer::handleWindows()
{
    return sessionRequest([this](Session &session) {
        QList<WindowInfo> windows;
        if (!waitSlot(session.replica->getWindows(), m_timeoutMs, &windows))
            return QJsonObject{{"ok", false}, {"error", "getWindows() failed"}};
        return QJsonObject{{"ok", true}, {"data", windowsToJson(windows)}};
    });
}

QJsonObject DebugServer::handleClients()
{
    return sessionRequest([this](Session &session) {
        QList<ClientInfo> clients;
        if (!waitSlot(session.replica->getClients(), m_timeoutMs, &clients))
            return QJsonObject{{"ok", false}, {"error", "getClients() failed"}};
        return QJsonObject{{"ok", true}, {"data", clientsToJson(clients)}};
    });
}

QJsonObject DebugServer::handleIdle()
{
    return sessionRequest([this](Session &session) {
        IdleInfo info;
        if (!waitSlot(session.replica->getIdleInfo(), m_timeoutMs, &info))
            return QJsonObject{{"ok", false}, {"error", "getIdleInfo() failed"}};
        return QJsonObject{{"ok", true}, {"data", idleToJson(info)}};
    });
}

QJsonObject DebugServer::handleNoAuth()
{
    return sessionRequest([this](Session &session) {
        bool ok = false;
        if (!waitSlot(session.replica->requestNoAuth(), m_timeoutMs, &ok))
            return QJsonObject{{"ok", false}, {"error", "requestNoAuth() failed"}};
        if (!ok) {
            return QJsonObject{{"ok", false},
                               {"error", "the compositor can only open a runtime directory "
                                         "of its own, so a session instance keeps requiring root"}};
        }
        return QJsonObject{{"ok", true}, {"data", QJsonObject{{"noAuth", true}}}};
    });
}

QJsonObject DebugServer::handleShortcuts()
{
    return sessionRequest([this](Session &session) {
        QList<ShortcutInfo> shortcuts;
        if (!waitSlot(session.replica->getShortcuts(), m_timeoutMs, &shortcuts))
            return QJsonObject{{"ok", false}, {"error", "getShortcuts() failed"}};
        return QJsonObject{{"ok", true}, {"data", shortcutsToJson(shortcuts)}};
    });
}

QJsonObject DebugServer::handleFocused()
{
    return sessionRequest([this](Session &session) {
        qint64 id = 0;
        if (!waitSlot(session.replica->focusedWindowId(), m_timeoutMs, &id))
            return QJsonObject{{"ok", false}, {"error", "focusedWindowId() failed"}};
        return QJsonObject{{"ok", true}, {"data", id}};
    });
}

QJsonObject DebugServer::handleCursorWindow()
{
    return sessionRequest([this](Session &session) {
        qint64 id = 0;
        if (!waitSlot(session.replica->windowUnderCursor(), m_timeoutMs, &id))
            return QJsonObject{{"ok", false}, {"error", "windowUnderCursor() failed"}};
        return QJsonObject{{"ok", true}, {"data", id}};
    });
}

QJsonObject DebugServer::handleScene(const QString &target, const QString &item)
{
    return sessionRequest([this, target, item](Session &session) {
        qint64 id = 0;
        if (!target.isEmpty()) {
            bool ok = false;
            id = resolveTarget(session, m_timeoutMs, target, &ok);
            if (!ok)
                return QJsonObject{{"ok", false}, {"error", QStringLiteral("no window matches '%1'").arg(target)}};
        }
        QString tree;
        if (!waitSlot(session.replica->getSceneTree(id, item), m_timeoutMs, &tree))
            return QJsonObject{{"ok", false}, {"error", "getSceneTree() failed"}};
        return QJsonObject{{"ok", true}, {"data", tree}};
    });
}

QJsonObject DebugServer::handleScene(const QHttpServerRequest &request)
{
    const auto query = request.query();
    return handleScene(query.queryItemValue("target"), query.queryItemValue("item"));
}

QJsonObject DebugServer::handleWindow(const QString &target)
{
    if (target.isEmpty())
        return {{"ok", false}, {"error", "missing 'target'"}};
    return sessionRequest([this, target](Session &session) {
        WindowInfo window;
        if (!lookupWindow(session, m_timeoutMs, target, &window))
            return QJsonObject{{"ok", false},
                               {"error", QStringLiteral("no window matches '%1'").arg(target)}};
        return QJsonObject{{"ok", true}, {"data", windowToJson(window)}};
    });
}

QJsonObject DebugServer::handleWindow(const QHttpServerRequest &request)
{
    return handleWindow(request.query().queryItemValue("target"));
}

// The `debug` switch: the same read/write the CLI performs, minus escalation.
// This server cannot prompt for a password, so a switch that needs root fails
// with the reason instead of hanging the request on a polkit dialog.
QJsonObject DebugServer::handleDebug(int want)
{
    uid_t uid = ::geteuid();
    QString error;
    if (!treelandDebugTargetUid(&uid, &error))
        return {{"ok", false}, {"error", error}};
    const bool rootNeeded = uid != ::geteuid() && ::geteuid() != 0;
    if (want >= 0 && rootNeeded) {
        return {{"ok", false},
                {"error", QStringLiteral("the compositor runs as %1 (uid %2), so its switch can "
                                        "only be written as that user or as root; run "
                                        "`treeland-debug debug %3` there")
                              .arg(treelandUserName(uid))
                              .arg(uid)
                              .arg(want == 1 ? QStringLiteral("on") : QStringLiteral("off"))}};
    }
    bool enabled = false;
    // shortcut: dde-dconfig is called synchronously here, so this request holds
    // the server's single event loop (live subscriptions included); the budget
    // below covers the whole write, which is two dde-dconfig runs (set, then
    // read back), so each gets half of it.  Make it async if it ever needs more.
    constexpr int kSwitchTimeoutMs = 3000;
    if (!treelandRemoteDebugSwitch(uid, want, &enabled, &error, kSwitchTimeoutMs / 2))
        return {{"ok", false}, {"error", error}};
    return {{"ok", true}, {"data", QJsonObject{{"enabled", enabled}, {"uid", static_cast<qint64>(uid)}}}};
}

QJsonObject DebugServer::handleDebug(const QHttpServerRequest &request)
{
    // A switch write is a state change, so GET only reads: a browser tab or a
    // preloader must not be able to turn debugging on by fetching a URL.
    if (request.method() != QHttpServerRequest::Method::Post)
        return handleDebug(-1);
    const QString state =
        QJsonDocument::fromJson(request.body()).object().value("state").toString().toLower();
    if (state.isEmpty())
        return handleDebug(-1);
    if (state != QLatin1String("on") && state != QLatin1String("off"))
        return {{"ok", false}, {"error", "state must be 'on' or 'off'"}};
    return handleDebug(state == QLatin1String("on") ? 1 : 0);
}

// --- Window control handlers ---

// Resolves a target token (numeric id or appId) to a window id inside a
// sessionRequest lambda. Returns {ok, id} or {ok:false, error}.
static QJsonObject resolveAndControl(Session &session, int timeoutMs,
                                     const QString &target,
                                     const std::function<bool(qint64)> &action)
{
    bool ok = false;
    const qint64 id = resolveTarget(session, timeoutMs, target, &ok);
    if (!ok)
        return {{"ok", false}, {"error", QStringLiteral("no window matches '%1'").arg(target)}};
    bool result = action(id);
    return {{"ok", true}, {"data", result}};
}

QJsonObject DebugServer::handleActivate(const QJsonObject &body)
{
    const QString target = targetToString(body.value("target"));
    if (target.isEmpty())
        return {{"ok", false}, {"error", "missing 'target'"}};
    return sessionRequest([this, target](Session &session) {
        return resolveAndControl(session, m_timeoutMs, target, [this, &session](qint64 id) {
            bool result = false;
            waitSlot(session.replica->activateWindow(id), m_timeoutMs, &result);
            return result;
        });
    });
}

QJsonObject DebugServer::handleActivate(const QHttpServerRequest &request)
{
    return handleActivate(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleClose(const QJsonObject &body)
{
    const QString target = targetToString(body.value("target"));
    if (target.isEmpty())
        return {{"ok", false}, {"error", "missing 'target'"}};
    return sessionRequest([this, target](Session &session) {
        return resolveAndControl(session, m_timeoutMs, target, [this, &session](qint64 id) {
            bool result = false;
            waitSlot(session.replica->closeWindow(id), m_timeoutMs, &result);
            return result;
        });
    });
}

QJsonObject DebugServer::handleClose(const QHttpServerRequest &request)
{
    return handleClose(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleMinimize(const QJsonObject &body)
{
    const QString target = targetToString(body.value("target"));
    if (target.isEmpty())
        return {{"ok", false}, {"error", "missing 'target'"}};
    return sessionRequest([this, target](Session &session) {
        return resolveAndControl(session, m_timeoutMs, target, [this, &session](qint64 id) {
            bool result = false;
            waitSlot(session.replica->minimizeWindow(id), m_timeoutMs, &result);
            return result;
        });
    });
}

QJsonObject DebugServer::handleMinimize(const QHttpServerRequest &request)
{
    return handleMinimize(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleMaximize(const QJsonObject &body)
{
    const QString target = targetToString(body.value("target"));
    if (target.isEmpty())
        return {{"ok", false}, {"error", "missing 'target'"}};
    return sessionRequest([this, target](Session &session) {
        return resolveAndControl(session, m_timeoutMs, target, [this, &session](qint64 id) {
            bool result = false;
            waitSlot(session.replica->toggleMaximized(id), m_timeoutMs, &result);
            return result;
        });
    });
}

QJsonObject DebugServer::handleMaximize(const QHttpServerRequest &request)
{
    return handleMaximize(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleFullscreen(const QJsonObject &body)
{
    const QString target = targetToString(body.value("target"));
    if (target.isEmpty())
        return {{"ok", false}, {"error", "missing 'target'"}};
    return sessionRequest([this, target](Session &session) {
        return resolveAndControl(session, m_timeoutMs, target, [this, &session](qint64 id) {
            bool result = false;
            waitSlot(session.replica->toggleFullscreen(id), m_timeoutMs, &result);
            return result;
        });
    });
}

QJsonObject DebugServer::handleFullscreen(const QHttpServerRequest &request)
{
    return handleFullscreen(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleMove(const QJsonObject &body)
{
    const QString target = targetToString(body.value("target"));
    if (target.isEmpty())
        return {{"ok", false}, {"error", "missing 'target'"}};
    const int x = body.value("x").toInt();
    const int y = body.value("y").toInt();
    return sessionRequest([this, target, x, y](Session &session) {
        return resolveAndControl(session, m_timeoutMs, target, [this, &session, x, y](qint64 id) {
            bool result = false;
            waitSlot(session.replica->moveWindow(id, x, y), m_timeoutMs, &result);
            return result;
        });
    });
}

QJsonObject DebugServer::handleMove(const QHttpServerRequest &request)
{
    return handleMove(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleResize(const QJsonObject &body)
{
    const QString target = targetToString(body.value("target"));
    if (target.isEmpty())
        return {{"ok", false}, {"error", "missing 'target'"}};
    const int width = body.value("width").toInt();
    const int height = body.value("height").toInt();
    return sessionRequest([this, target, width, height](Session &session) {
        return resolveAndControl(session, m_timeoutMs, target, [this, &session, width, height](qint64 id) {
            bool result = false;
            waitSlot(session.replica->resizeWindow(id, width, height), m_timeoutMs, &result);
            return result;
        });
    });
}

QJsonObject DebugServer::handleResize(const QHttpServerRequest &request)
{
    return handleResize(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleWorkspace(const QJsonObject &body)
{
    const QString target = targetToString(body.value("target"));
    if (target.isEmpty())
        return {{"ok", false}, {"error", "missing 'target'"}};
    const int workspaceId = body.value("workspaceId").toInt();
    return sessionRequest([this, target, workspaceId](Session &session) {
        return resolveAndControl(session, m_timeoutMs, target, [this, &session, workspaceId](qint64 id) {
            bool result = false;
            waitSlot(session.replica->setWindowWorkspace(id, workspaceId), m_timeoutMs, &result);
            return result;
        });
    });
}

QJsonObject DebugServer::handleWorkspace(const QHttpServerRequest &request)
{
    return handleWorkspace(QJsonDocument::fromJson(request.body()).object());
}

// --- Input / event handlers ---

QJsonObject DebugServer::handleMoveCursor(const QJsonObject &body)
{
    if (!body.contains("x") || !body.contains("y"))
        return {{"ok", false}, {"error", "missing 'x' or 'y'"}};
    const double x = body.value("x").toDouble();
    const double y = body.value("y").toDouble();
    return sessionRequest([this, x, y](Session &session) {
        bool result = false;
        if (!waitSlot(session.replica->moveCursor(QPointF(x, y)), m_timeoutMs, &result))
            return QJsonObject{{"ok", false}, {"error", "moveCursor() failed"}};
        return QJsonObject{{"ok", true}, {"data", result}};
    });
}

QJsonObject DebugServer::handleMoveCursor(const QHttpServerRequest &request)
{
    return handleMoveCursor(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleEventMotion(const QJsonObject &body)
{
    if (!body.contains("x") || !body.contains("y"))
        return {{"ok", false}, {"error", "missing 'x' or 'y'"}};
    const double x = body.value("x").toDouble();
    const double y = body.value("y").toDouble();
    return sessionRequest([this, x, y](Session &session) {
        bool result = false;
        if (!waitSlot(session.replica->moveCursor(QPointF(x, y)), m_timeoutMs, &result))
            return QJsonObject{{"ok", false}, {"error", "moveCursor() failed"}};
        return QJsonObject{{"ok", true}, {"data", result}};
    });
}

QJsonObject DebugServer::handleEventMotion(const QHttpServerRequest &request)
{
    return handleEventMotion(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleEventButton(const QJsonObject &body)
{
    const QString buttonName = body.value("button").toString();
    if (buttonName.isEmpty())
        return {{"ok", false}, {"error", "missing 'button'"}};
    bool buttonOk = false;
    const int code = buttonCode(buttonName, &buttonOk);
    if (!buttonOk)
        return {{"ok", false}, {"error", QStringLiteral("unknown button '%1'").arg(buttonName)}};
    const QString action = body.value("action").toString("click");
    return sessionRequest([this, code, action](Session &session) {
        bool result = false;
        if (action == "press") {
            if (!waitSlot(session.replica->sendPointerButton(code, true), m_timeoutMs, &result))
                return QJsonObject{{"ok", false}, {"error", "sendPointerButton() failed"}};
        } else if (action == "release") {
            if (!waitSlot(session.replica->sendPointerButton(code, false), m_timeoutMs, &result))
                return QJsonObject{{"ok", false}, {"error", "sendPointerButton() failed"}};
        } else {
            bool r1 = false, r2 = false;
            if (!waitSlot(session.replica->sendPointerButton(code, true), m_timeoutMs, &r1))
                return QJsonObject{{"ok", false}, {"error", "sendPointerButton() failed"}};
            if (!waitSlot(session.replica->sendPointerButton(code, false), m_timeoutMs, &r2))
                return QJsonObject{{"ok", false}, {"error", "sendPointerButton() failed"}};
            result = r1 && r2;
        }
        return QJsonObject{{"ok", true}, {"data", result}};
    });
}

QJsonObject DebugServer::handleEventButton(const QHttpServerRequest &request)
{
    return handleEventButton(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleEventKey(const QJsonObject &body)
{
    const QString keyName = body.value("key").toString();
    if (keyName.isEmpty())
        return {{"ok", false}, {"error", "missing 'key'"}};
    bool keyOk = false;
    const int code = keyCode(keyName, &keyOk);
    if (!keyOk)
        return {{"ok", false}, {"error", QStringLiteral("unknown key '%1'").arg(keyName)}};
    const QString action = body.value("action").toString("tap");
    return sessionRequest([this, code, action](Session &session) {
        bool result = false;
        if (action == "press") {
            if (!waitSlot(session.replica->sendKey(code, true), m_timeoutMs, &result))
                return QJsonObject{{"ok", false}, {"error", "sendKey() failed"}};
        } else if (action == "release") {
            if (!waitSlot(session.replica->sendKey(code, false), m_timeoutMs, &result))
                return QJsonObject{{"ok", false}, {"error", "sendKey() failed"}};
        } else {
            bool r1 = false, r2 = false;
            auto press = session.replica->sendKey(code, true);
            auto release = session.replica->sendKey(code, false);
            const bool pressReplied = waitSlot(press, m_timeoutMs, &r1);
            if (!pressReplied || !waitSlot(release, m_timeoutMs, &r2))
                return QJsonObject{{"ok", false}, {"error", "sendKey() failed"}};
            result = r1 && r2;
        }
        return QJsonObject{{"ok", true}, {"data", result}};
    });
}

QJsonObject DebugServer::handleEventKey(const QHttpServerRequest &request)
{
    return handleEventKey(QJsonDocument::fromJson(request.body()).object());
}

QJsonObject DebugServer::handleEvents(quint64 since)
{
    return sessionRequest([this, since](Session &session) {
        QList<DebugEvent> events;
        if (!waitSlot(session.replica->getEvents(since), m_timeoutMs, &events))
            return QJsonObject{{"ok", false}, {"error", "getEvents() failed"}};
        return QJsonObject{{"ok", true}, {"data", debugEventsToJson(events)}};
    });
}

QJsonObject DebugServer::handleEvents(const QHttpServerRequest &request)
{
    const auto query = request.query();
    return handleEvents(query.queryItemValue("since").toULongLong());
}

// --- Screenshot byte helpers ---

DebugServer::ScreenshotBytes DebugServer::captureOutputBytes(const QString &outputName, qint64 layerItemId, bool compose)
{
    ScreenshotBytes result;
    // Every caller (CLI, HTTP, WebSocket, MCP) ends up here, so reject the
    // ambiguous combination once instead of in each entry point.
    if (compose && layerItemId > 0) {
        result.badRequest = true;
        result.error = QStringLiteral("layer and compose are mutually exclusive");
        return result;
    }
    Session session;
    if (!createSession(session)) {
        result.error = QStringLiteral("failed to connect to compositor: %1").arg(m_urls.join(QStringLiteral(", ")));
        return result;
    }
    QByteArray data;
    session.replica->captureOutput(outputName, layerItemId, compose);
    if (!waitCaptureResult(session.replica, m_timeoutMs, &data) || data.isEmpty()) {
        result.error = QStringLiteral("captureOutput: no image produced (output, layer or grab failed)");
        return result;
    }
    result.ok = true;
    result.data = data;
    return result;
}

DebugServer::ScreenshotBytes DebugServer::captureWindowBytes(const QString &target)
{
    ScreenshotBytes result;
    if (target.isEmpty()) {
        result.error = QStringLiteral("missing 'target'");
        return result;
    }
    Session session;
    if (!createSession(session)) {
        result.error = QStringLiteral("failed to connect to compositor: %1").arg(m_urls.join(QStringLiteral(", ")));
        return result;
    }
    bool ok = false;
    const qint64 id = resolveTarget(session, m_timeoutMs, target, &ok);
    if (!ok) {
        result.error = QStringLiteral("no window matches '%1'").arg(target);
        return result;
    }
    QByteArray data;
    session.replica->captureWindow(id);
    if (!waitCaptureResult(session.replica, m_timeoutMs, &data) || data.isEmpty()) {
        result.error = QStringLiteral("captureWindow: no image produced (window not found, has no scene item, or grab failed)");
        return result;
    }
    result.ok = true;
    result.data = data;
    return result;
}

// --- Image capture handlers ---

QHttpServerResponse DebugServer::handleScreenshotOutput(const QHttpServerRequest &request)
{
    const auto query = request.query();
    const QString layerText = query.queryItemValue("layer");
    qint64 layerItemId = 0;
    if (!layerText.isEmpty()) {
        bool ok = false;
        layerItemId = layerText.toLongLong(&ok);
        if (!ok || layerItemId < 1) {
            return QHttpServerResponse(
                QJsonObject{{"ok", false}, {"error", "layer must be a positive scene item id"}},
                QHttpServerResponse::StatusCode::BadRequest);
        }
    }
    bool compose = false;
    if (query.hasQueryItem("compose")) {
        const QString composeText = query.queryItemValue("compose");
        if (composeText == QLatin1String("1") || composeText == QLatin1String("true")) {
            compose = true;
        } else if (composeText == QLatin1String("0") || composeText == QLatin1String("false")) {
            compose = false;
        } else {
            return QHttpServerResponse(
                QJsonObject{{"ok", false}, {"error", "compose must be a boolean"}},
                QHttpServerResponse::StatusCode::BadRequest);
        }
    }
    const auto result = captureOutputBytes(query.queryItemValue("name"), layerItemId, compose);
    if (!result.ok) {
        auto status = QHttpServerResponse::StatusCode::NotFound;
        if (result.badRequest)
            status = QHttpServerResponse::StatusCode::BadRequest;
        else if (result.error.startsWith("failed to connect"))
            status = QHttpServerResponse::StatusCode::ServiceUnavailable;
        return QHttpServerResponse(
            QJsonObject{{"ok", false}, {"error", result.error}}, status);
    }
    return QHttpServerResponse("image/png", result.data);
}

QHttpServerResponse DebugServer::handleScreenshotWindow(const QHttpServerRequest &request)
{
    const auto query = request.query();
    const QString target = query.queryItemValue("target");
    if (target.isEmpty())
        return QHttpServerResponse(
            QJsonObject{{"ok", false}, {"error", "missing 'target' query parameter"}},
            QHttpServerResponse::StatusCode::BadRequest);

    const auto result = captureWindowBytes(target);
    if (!result.ok) {
        const auto status = result.error.startsWith("failed to connect")
            ? QHttpServerResponse::StatusCode::ServiceUnavailable
            : QHttpServerResponse::StatusCode::NotFound;
        return QHttpServerResponse(
            QJsonObject{{"ok", false}, {"error", result.error}}, status);
    }
    return QHttpServerResponse("image/png", result.data);
}

// --- MCP (Model Context Protocol) handlers ---

// Builds a JSON-RPC error object.
static QJsonObject mcpJsonRpcError(const QJsonValue &id, int code, const QString &message)
{
    return {
        {"jsonrpc", "2.0"},
        {"id", id},
        {"error", QJsonObject{{"code", code}, {"message", message}}}
    };
}

// Builds a JSON-RPC success object.
static QJsonObject mcpJsonRpcResult(const QJsonValue &id, const QJsonObject &result)
{
    return {
        {"jsonrpc", "2.0"},
        {"id", id},
        {"result", result}
    };
}

QHttpServerResponse DebugServer::handleMcpPost(const QHttpServerRequest &request)
{
    // --- Accept negotiation (MCP Streamable HTTP) ---
    // The client must accept either application/json or text/event-stream.
    const QByteArray accept = request.headers().combinedValue(
        QHttpHeaders::WellKnownHeader::Accept);
    const bool acceptsJson = accept.isEmpty() || accept.contains("application/json");
    const bool acceptsSse = accept.isEmpty() || accept.contains("text/event-stream");
    if (!acceptsJson && !acceptsSse)
        return addCorsHeaders(QHttpServerResponse(QHttpServerResponse::StatusCode::NotAcceptable));

    // Respond with SSE only when the client does not accept plain JSON.
    const bool useSse = !acceptsJson && acceptsSse;

    auto makeResponse = [useSse](const QJsonObject &obj) -> QHttpServerResponse {
        const QByteArray body = QJsonDocument(obj).toJson(QJsonDocument::Compact);
        if (useSse) {
            QByteArray sse = "event: message\ndata: ";
            sse += body;
            sse += "\n\n";
            return addCorsHeaders(QHttpServerResponse("text/event-stream", sse));
        }
        return addCorsHeaders(QHttpServerResponse("application/json", body));
    };

    // --- Parse JSON-RPC message ---
    const auto doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return makeResponse(mcpJsonRpcError(QJsonValue::Null, -32700, "Parse error"));

    const auto msg = doc.object();
    const QString method = msg.value("method").toString();
    const QJsonValue id = msg.value("id");
    const QJsonObject params = msg.value("params").toObject();

    // Notification (no id) — acknowledge with 202 Accepted, no body.
    if (id.isNull() || id.isUndefined())
        return addCorsHeaders(QHttpServerResponse(QHttpServerResponse::StatusCode::Accepted));

    // Request (has id) — dispatch.
    QJsonObject result;
    if (method == "initialize") {
        result = mcpInitialize(params);
    } else if (method == "tools/list") {
        result = mcpToolsList();
    } else if (method == "tools/call") {
        result = mcpToolsCall(params);
    } else if (method == "ping") {
        result = QJsonObject{};
    } else {
        return makeResponse(mcpJsonRpcError(id, -32601,
            QStringLiteral("Method not found: %1").arg(method)));
    }

    return makeResponse(mcpJsonRpcResult(id, result));
}

QJsonObject DebugServer::mcpInitialize(const QJsonObject &params)
{
    (void)params; // client info available in params; not currently used.
    return {
        {"protocolVersion", "2025-06-18"},
        {"capabilities", QJsonObject{
            {"tools", QJsonObject{{"listChanged", false}}}
        }},
        {"serverInfo", QJsonObject{
            {"name", "treeland-debug"},
            {"version", "1.0"}
        }}
    };
}

// Helper: builds a JSON Schema for a property that accepts string or number
// (used for window target tokens: numeric id or appId string).
static QJsonObject targetSchema(const QString &description)
{
    return QJsonObject{
        {"type", QJsonArray{"string", "number"}},
        {"description", description}
    };
}

QJsonObject DebugServer::mcpToolsList() const
{
    const QJsonObject noArgs = QJsonObject{
        {"type", "object"},
        {"properties", QJsonObject{}},
        {"additionalProperties", false}
    };

    return QJsonObject{
        {"tools", QJsonArray{
            // --- Inspection ---
            QJsonObject{
                {"name", "tree"},
                {"description", "Get the complete Treeland window layout tree: layers, workspaces, and all windows with their geometry, state, and the outputs they are on (plus the output driving their frame callbacks)."},
                {"inputSchema", noArgs}
            },
            QJsonObject{
                {"name", "cursor"},
                {"description", "Get the current cursor position {x, y}."},
                {"inputSchema", noArgs}
            },
            QJsonObject{
                {"name", "windows"},
                {"description", "List all toplevel windows with their id, appId, title, geometry, state, the outputs each window is on, and its framePacingOutput."},
                {"inputSchema", noArgs}
            },
            QJsonObject{
                {"name", "window"},
                {"description", "Get one window in full: the same record `windows` lists, including its shell type, workspace, z-order, every output, server-side decoration rects, frame counter, damage and input/opaque regions."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"target", targetSchema("Window id (number) or appId (string).")}
                    }},
                    {"required", QJsonArray{"target"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "debug"},
                {"description", "Read treeland's remoteDebug switch, or turn it on/off with 'state'. Writing the switch of a compositor running as another user needs root, which this server cannot obtain: it reports the requirement as an error instead of prompting."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"state", QJsonObject{
                            {"type", "string"},
                            {"enum", QJsonArray{"on", "off"}},
                            {"description", "Omit to read the switch."}
                        }}
                    }},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "no-auth"},
                {"description", "Let any local user connect to this debug socket for 30 minutes without authentication; every later call extends the window, an idle half hour closes it. Refused by a session instance, which keeps requiring root."},
                {"inputSchema", noArgs}
            },
            QJsonObject{
                {"name", "clients"},
                {"description", "List all connected Wayland clients and the windows each owns (pid, executable, command line), with each window's outputs and framePacingOutput."},
                {"inputSchema", noArgs}
            },
            QJsonObject{
                {"name", "idle"},
                {"description", "Get the compositor idle state: milliseconds since the last input activity, whether idle notification is currently inhibited, and every idle-inhibit source (zwp_idle_inhibit surface or treeland_screensaver inhibit) with its pid, app id, title and how long it has been held."},
                {"inputSchema", noArgs}
            },
            QJsonObject{
                {"name", "shortcuts"},
                {"description", "List the currently registered shortcuts (key bindings and touchpad gestures) with their name, trigger, action and flags."},
                {"inputSchema", noArgs}
            },
            QJsonObject{
                {"name", "focused"},
                {"description", "Get the id of the currently focused window."},
                {"inputSchema", noArgs}
            },
            QJsonObject{
                {"name", "cursor_window"},
                {"description", "Get the id of the window currently under the cursor."},
                {"inputSchema", noArgs}
            },
            QJsonObject{
                {"name", "scene"},
                {"description", "Dump the QtQuick scene tree of a specific window (by id or appId), or the whole render scene if no target is given. Useful for inspecting menus, popups and decorations. With 'item', print every property of that one item instead of the tree."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"target", targetSchema("Window id (number) or appId (string). Omit for the whole scene.")},
                        {"item", QJsonObject{
                            {"type", "string"},
                            {"description", "Item selector inside the target window: an objectName, or a '/'-separated child index path such as 0/2. Omit to dump the whole tree."}
                        }}
                    }},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "events"},
                {"description", "Get debug events (input, window lifecycle, etc.) since a given sequence number."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"since", QJsonObject{{"type", "integer"}, {"description", "Return events after this sequence number. Use 0 for all recent events."}, {"default", 0}}}
                    }},
                    {"additionalProperties", false}
                }}
            },
            // --- Window control ---
            QJsonObject{
                {"name", "activate"},
                {"description", "Activate (focus) a window."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{{"target", targetSchema("Window id or appId.")}}},
                    {"required", QJsonArray{"target"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "close"},
                {"description", "Close a window."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{{"target", targetSchema("Window id or appId.")}}},
                    {"required", QJsonArray{"target"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "minimize"},
                {"description", "Minimize a window."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{{"target", targetSchema("Window id or appId.")}}},
                    {"required", QJsonArray{"target"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "maximize"},
                {"description", "Toggle the maximized state of a window."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{{"target", targetSchema("Window id or appId.")}}},
                    {"required", QJsonArray{"target"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "fullscreen"},
                {"description", "Toggle the fullscreen state of a window."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{{"target", targetSchema("Window id or appId.")}}},
                    {"required", QJsonArray{"target"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "move"},
                {"description", "Move a window to (x, y)."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"target", targetSchema("Window id or appId.")},
                        {"x", QJsonObject{{"type", "integer"}, {"description", "X coordinate."}}},
                        {"y", QJsonObject{{"type", "integer"}, {"description", "Y coordinate."}}}
                    }},
                    {"required", QJsonArray{"target", "x", "y"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "resize"},
                {"description", "Resize a window to width × height."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"target", targetSchema("Window id or appId.")},
                        {"width", QJsonObject{{"type", "integer"}, {"description", "New width in pixels."}}},
                        {"height", QJsonObject{{"type", "integer"}, {"description", "New height in pixels."}}}
                    }},
                    {"required", QJsonArray{"target", "width", "height"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "workspace"},
                {"description", "Move a window to a different workspace."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"target", targetSchema("Window id or appId.")},
                        {"workspaceId", QJsonObject{{"type", "integer"}, {"description", "Destination workspace id."}}}
                    }},
                    {"required", QJsonArray{"target", "workspaceId"}},
                    {"additionalProperties", false}
                }}
            },
            // --- Input / event injection ---
            QJsonObject{
                {"name", "move_cursor"},
                {"description", "Move the cursor to (x, y)."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"x", QJsonObject{{"type", "number"}, {"description", "X coordinate."}}},
                        {"y", QJsonObject{{"type", "number"}, {"description", "Y coordinate."}}}
                    }},
                    {"required", QJsonArray{"x", "y"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "event_motion"},
                {"description", "Send a pointer motion event (move cursor to x, y)."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"x", QJsonObject{{"type", "number"}, {"description", "X coordinate."}}},
                        {"y", QJsonObject{{"type", "number"}, {"description", "Y coordinate."}}}
                    }},
                    {"required", QJsonArray{"x", "y"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "event_button"},
                {"description", "Send a pointer button event. Button can be 'left', 'right', 'middle' or a raw Linux input code."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"button", QJsonObject{{"type", "string"}, {"description", "left | right | middle | <code>"}}},
                        {"action", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"press", "release", "click"}}, {"default", "click"}}}
                    }},
                    {"required", QJsonArray{"button"}},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "event_key"},
                {"description", "Send a keyboard event. Key can be a Qt::Key name (e.g. 'Escape', 'Return', 'Space', 'a') or a raw code."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"key", QJsonObject{{"type", "string"}, {"description", "Qt::Key name (Escape, Return, Space, ...) or raw code"}}},
                        {"action", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"press", "release", "tap"}}, {"default", "tap"}}}
                    }},
                    {"required", QJsonArray{"key"}},
                    {"additionalProperties", false}
                }}
            },
            // --- Screenshots ---
            QJsonObject{
                {"name", "screenshot_output"},
                {"description", "Capture a screenshot of an output (screen). By default the last committed primary buffer is captured. Returns a PNG image."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"name", QJsonObject{{"type", "string"}, {"description", "Output name. Omit for the primary output."}}},
                        {"layer", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"description", "Capture the layer attached to this scene item instead: the #<id> the scene tool prints for the item that carries the layer."}}},
                        {"compose", QJsonObject{{"type", "boolean"}, {"default", false}, {"description", "Composite every layer onto the primary buffer before capturing it."}}}
                    }},
                    {"additionalProperties", false}
                }}
            },
            QJsonObject{
                {"name", "screenshot_window"},
                {"description", "Capture a screenshot of a single window. Returns a PNG image."},
                {"inputSchema", QJsonObject{
                    {"type", "object"},
                    {"properties", QJsonObject{
                        {"target", targetSchema("Window id or appId.")}
                    }},
                    {"required", QJsonArray{"target"}},
                    {"additionalProperties", false}
                }}
            }
        }}
    };
}

QJsonObject DebugServer::mcpToolsCall(const QJsonObject &params)
{
    const QString name = params.value("name").toString();
    const QJsonObject args = params.value("arguments").toObject();
    bool isError = false;
    QJsonArray content = mcpDispatchTool(name, args, &isError);
    return QJsonObject{
        {"content", content},
        {"isError", isError}
    };
}

QJsonArray DebugServer::mcpDispatchTool(const QString &name, const QJsonObject &args,
                                       bool *isError)
{
    *isError = false;

    // Wraps a handler's {ok, data/error} JSON result as MCP text content.
    auto formatJson = [isError](const QJsonObject &result) -> QJsonArray {
        if (result.value("ok").toBool() == false)
            *isError = true;
        return QJsonArray{QJsonObject{
            {"type", "text"},
            {"text", QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact))}
        }};
    };

    // --- Inspection ---
    if (name == "tree")
        return formatJson(handleTree());
    if (name == "cursor")
        return formatJson(handleCursor());
    if (name == "windows")
        return formatJson(handleWindows());
    if (name == "clients")
        return formatJson(handleClients());
    if (name == "idle")
        return formatJson(handleIdle());
    if (name == "no-auth")
        return formatJson(handleNoAuth());
    if (name == "shortcuts")
        return formatJson(handleShortcuts());
    if (name == "focused")
        return formatJson(handleFocused());
    if (name == "cursor_window")
        return formatJson(handleCursorWindow());
    if (name == "window")
        return formatJson(handleWindow(targetToString(args.value("target"))));
    if (name == "scene")
        return formatJson(handleScene(targetToString(args.value("target")), args.value("item").toString()));
    if (name == "debug") {
        const QString state = args.value("state").toString().toLower();
        if (state.isEmpty())
            return formatJson(handleDebug(-1));
        if (state != QLatin1String("on") && state != QLatin1String("off")) {
            *isError = true;
            return QJsonArray{QJsonObject{{"type", "text"},
                                          {"text", "state must be 'on' or 'off'"}}};
        }
        return formatJson(handleDebug(state == QLatin1String("on") ? 1 : 0));
    }
    if (name == "events")
        return formatJson(handleEvents(static_cast<quint64>(args.value("since").toInteger())));

    // --- Window control ---
    if (name == "activate")
        return formatJson(handleActivate(args));
    if (name == "close")
        return formatJson(handleClose(args));
    if (name == "minimize")
        return formatJson(handleMinimize(args));
    if (name == "maximize")
        return formatJson(handleMaximize(args));
    if (name == "fullscreen")
        return formatJson(handleFullscreen(args));
    if (name == "move")
        return formatJson(handleMove(args));
    if (name == "resize")
        return formatJson(handleResize(args));
    if (name == "workspace")
        return formatJson(handleWorkspace(args));

    // --- Input ---
    if (name == "move_cursor")
        return formatJson(handleMoveCursor(args));
    if (name == "event_motion")
        return formatJson(handleEventMotion(args));
    if (name == "event_button")
        return formatJson(handleEventButton(args));
    if (name == "event_key")
        return formatJson(handleEventKey(args));

    // --- Screenshots (return image content blocks) ---
    if (name == "screenshot_output") {
        qint64 layerItemId = 0;
        bool compose = false;
        QString optionError;
        ScreenshotBytes result;
        if (parseScreenshotOptions(args, &layerItemId, &compose, &optionError))
            result = captureOutputBytes(args.value("name").toString(), layerItemId, compose);
        else
            result.error = optionError;
        if (!result.ok) {
            *isError = true;
            return QJsonArray{QJsonObject{{"type", "text"}, {"text", result.error}}};
        }
        return QJsonArray{QJsonObject{
            {"type", "image"},
            {"data", QString::fromLatin1(result.data.toBase64())},
            {"mimeType", "image/png"}
        }};
    }
    if (name == "screenshot_window") {
        const auto result = captureWindowBytes(targetToString(args.value("target")));
        if (!result.ok) {
            *isError = true;
            return QJsonArray{QJsonObject{{"type", "text"}, {"text", result.error}}};
        }
        return QJsonArray{QJsonObject{
            {"type", "image"},
            {"data", QString::fromLatin1(result.data.toBase64())},
            {"mimeType", "image/png"}
        }};
    }

    // Unknown tool
    *isError = true;
    return QJsonArray{QJsonObject{
        {"type", "text"},
        {"text", QStringLiteral("Unknown tool: %1").arg(name)}
    }};
}

// --- WebSocket handling ---

void DebugServer::onNewWebSocketConnection()
{
    auto socket = m_httpServer.nextPendingWebSocketConnection();
    if (!socket)
        return;

    QWebSocket *ws = socket.release();
    ws->setParent(this);
    connect(ws, &QWebSocket::textMessageReceived, this, [this, ws](const QString &message) {
        handleWebSocketMessage(ws, message);
    });
    connect(ws, &QWebSocket::disconnected, this, [this, ws]() {
        stopLiveSubscription(ws, QString());
        ws->deleteLater();
    });
}

void DebugServer::handleWebSocketMessage(QWebSocket *socket, const QString &message)
{
    const auto doc = QJsonDocument::fromJson(message.toUtf8());
    if (!doc.isObject()) {
        socket->sendTextMessage(QString::fromUtf8(QJsonDocument(
            QJsonObject{{"ok", false}, {"error", "expected a JSON object"}}).toJson()));
        return;
    }

    const auto obj = doc.object();
    const QString command = obj.value("command").toString();
    const QString id = obj.value("id").toString();

    // Live subscriptions: subscribe/unsubscribe
    if (command == "subscribe") {
        const QString sub = obj.value("type").toString();
        int intervalMs = obj.value("intervalMs").toInt(1000);
        if (intervalMs <= 0)
            intervalMs = 1000;

        if (sub == "top") {
            startLiveSubscription(socket, id, DebugCommand::Top, intervalMs);
        } else if (sub == "events") {
            startLiveSubscription(socket, id, DebugCommand::Events, intervalMs);
        } else if (sub == "watch") {
            const QString target = obj.value("target").toString();
            if (target.isEmpty()) {
                socket->sendTextMessage(QString::fromUtf8(QJsonDocument(
                    QJsonObject{{"ok", false}, {"id", id}, {"error", "watch requires 'target'"}}).toJson()));
                return;
            }
            // Resolve target now and store the resolved id for the subscription.
            Session session;
            if (!createSession(session)) {
                socket->sendTextMessage(QString::fromUtf8(QJsonDocument(
                    QJsonObject{{"ok", false}, {"id", id}, {"error", "failed to connect"}}).toJson()));
                return;
            }
            bool ok = false;
            const qint64 windowId = resolveTarget(session, m_timeoutMs, target, &ok);
            if (!ok) {
                socket->sendTextMessage(QString::fromUtf8(QJsonDocument(
                    QJsonObject{{"ok", false}, {"id", id}, {"error", QStringLiteral("no window matches '%1'").arg(target)}}).toJson()));
                return;
            }
            // Use a special subscription type for watch with the resolved id.
            // Store in a property on the socket for the timer to read.
            socket->setProperty("watchId", windowId);
            startLiveSubscription(socket, id, DebugCommand::Watch, intervalMs);
        } else {
            socket->sendTextMessage(QString::fromUtf8(QJsonDocument(
                QJsonObject{{"ok", false}, {"id", id}, {"error", "unknown subscription type"}}).toJson()));
        }
        return;
    }

    if (command == "unsubscribe") {
        stopLiveSubscription(socket, id);
        socket->sendTextMessage(QString::fromUtf8(QJsonDocument(
            QJsonObject{{"ok", true}, {"id", id}, {"data", "unsubscribed"}}).toJson()));
        return;
    }

    // One-shot commands via WebSocket — reuse the same sessionRequest logic.
    QJsonObject result;
    if (command == "tree") {
        result = handleTree();
    } else if (command == "cursor") {
        result = handleCursor();
    } else if (command == "windows") {
        result = handleWindows();
    } else if (command == "clients") {
        result = handleClients();
    } else if (command == "idle") {
        result = handleIdle();
    } else if (command == "no-auth") {
        result = handleNoAuth();
    } else if (command == "shortcuts") {
        result = handleShortcuts();
    } else if (command == "focused") {
        result = handleFocused();
    } else if (command == "cursor-window") {
        result = handleCursorWindow();
    } else if (command == "window") {
        result = handleWindow(obj.value("target").toString());
    } else if (command == "debug") {
        const QString state = obj.value("state").toString().toLower();
        if (state.isEmpty())
            result = handleDebug(-1);
        else if (state == QLatin1String("on") || state == QLatin1String("off"))
            result = handleDebug(state == QLatin1String("on") ? 1 : 0);
        else
            result = QJsonObject{{"ok", false}, {"error", "state must be 'on' or 'off'"}};
    } else if (command == "scene") {
        const QString target = obj.value("target").toString();
        const QString item = obj.value("item").toString();
        result = sessionRequest([this, target, item](Session &session) {
            qint64 id = 0;
            if (!target.isEmpty()) {
                bool ok = false;
                id = resolveTarget(session, m_timeoutMs, target, &ok);
                if (!ok)
                    return QJsonObject{{"ok", false}, {"error", QStringLiteral("no window matches '%1'").arg(target)}};
            }
            QString tree;
            if (!waitSlot(session.replica->getSceneTree(id, item), m_timeoutMs, &tree))
                return QJsonObject{{"ok", false}, {"error", "getSceneTree() failed"}};
            return QJsonObject{{"ok", true}, {"data", tree}};
        });
    } else if (command == "activate" || command == "close" || command == "minimize"
               || command == "maximize" || command == "fullscreen" || command == "move"
               || command == "resize" || command == "workspace") {
        // These need a target and optional params from the message body.
        const QHttpServerRequest *fakeRequest = nullptr;
        (void)fakeRequest;
        // Build a ParseResult-like path: reuse sessionRequest with the params.
        result = sessionRequest([this, command, obj](Session &session) {
            const QString target = obj.value("target").toString();
            if (target.isEmpty())
                return QJsonObject{{"ok", false}, {"error", "missing 'target'"}};
            bool ok = false;
            const qint64 winId = resolveTarget(session, m_timeoutMs, target, &ok);
            if (!ok)
                return QJsonObject{{"ok", false}, {"error", QStringLiteral("no window matches '%1'").arg(target)}};
            bool res = false;
            if (command == "activate")
                waitSlot(session.replica->activateWindow(winId), m_timeoutMs, &res);
            else if (command == "close")
                waitSlot(session.replica->closeWindow(winId), m_timeoutMs, &res);
            else if (command == "minimize")
                waitSlot(session.replica->minimizeWindow(winId), m_timeoutMs, &res);
            else if (command == "maximize")
                waitSlot(session.replica->toggleMaximized(winId), m_timeoutMs, &res);
            else if (command == "fullscreen")
                waitSlot(session.replica->toggleFullscreen(winId), m_timeoutMs, &res);
            else if (command == "move") {
                const int x = obj.value("x").toInt();
                const int y = obj.value("y").toInt();
                waitSlot(session.replica->moveWindow(winId, x, y), m_timeoutMs, &res);
            } else if (command == "resize") {
                const int w = obj.value("width").toInt();
                const int h = obj.value("height").toInt();
                waitSlot(session.replica->resizeWindow(winId, w, h), m_timeoutMs, &res);
            } else if (command == "workspace") {
                const int wsId = obj.value("workspaceId").toInt();
                waitSlot(session.replica->setWindowWorkspace(winId, wsId), m_timeoutMs, &res);
            }
            return QJsonObject{{"ok", true}, {"data", res}};
        });
    } else if (command == "move-cursor" || command == "event-motion") {
        const double x = obj.value("x").toDouble();
        const double y = obj.value("y").toDouble();
        result = sessionRequest([this, x, y](Session &session) {
            bool res = false;
            if (!waitSlot(session.replica->moveCursor(QPointF(x, y)), m_timeoutMs, &res))
                return QJsonObject{{"ok", false}, {"error", "moveCursor() failed"}};
            return QJsonObject{{"ok", true}, {"data", res}};
        });
    } else if (command == "event-button") {
        const QString buttonName = obj.value("button").toString();
        if (buttonName.isEmpty()) {
            result = {{"ok", false}, {"error", "missing 'button'"}};
        } else {
            bool btnOk = false;
            const int code = buttonCode(buttonName, &btnOk);
            if (!btnOk) {
                result = {{"ok", false}, {"error", QStringLiteral("unknown button '%1'").arg(buttonName)}};
            } else {
                const QString action = obj.value("action").toString("click");
                result = sessionRequest([this, code, action](Session &session) {
                    bool res = false;
                    if (action == "press") {
                        waitSlot(session.replica->sendPointerButton(code, true), m_timeoutMs, &res);
                    } else if (action == "release") {
                        waitSlot(session.replica->sendPointerButton(code, false), m_timeoutMs, &res);
                    } else {
                        bool r1 = false, r2 = false;
                        waitSlot(session.replica->sendPointerButton(code, true), m_timeoutMs, &r1);
                        waitSlot(session.replica->sendPointerButton(code, false), m_timeoutMs, &r2);
                        res = r1 && r2;
                    }
                    return QJsonObject{{"ok", true}, {"data", res}};
                });
            }
        }
    } else if (command == "event-key") {
        const QString keyName = obj.value("key").toString();
        if (keyName.isEmpty()) {
            result = {{"ok", false}, {"error", "missing 'key'"}};
        } else {
            bool keyOk = false;
            const int code = keyCode(keyName, &keyOk);
            if (!keyOk) {
                result = {{"ok", false}, {"error", QStringLiteral("unknown key '%1'").arg(keyName)}};
            } else {
                const QString action = obj.value("action").toString("tap");
                result = sessionRequest([this, code, action](Session &session) {
                    bool res = false;
                    if (action == "press") {
                        waitSlot(session.replica->sendKey(code, true), m_timeoutMs, &res);
                    } else if (action == "release") {
                        waitSlot(session.replica->sendKey(code, false), m_timeoutMs, &res);
                    } else {
                        bool r1 = false, r2 = false;
                        auto press = session.replica->sendKey(code, true);
                        auto release = session.replica->sendKey(code, false);
                        const bool pressReplied = waitSlot(press, m_timeoutMs, &r1);
                        const bool releaseReplied = pressReplied && waitSlot(release, m_timeoutMs, &r2);
                        res = pressReplied && releaseReplied && r1 && r2;
                    }
                    return QJsonObject{{"ok", true}, {"data", res}};
                });
            }
        }
    } else if (command == "events") {
        const quint64 since = obj.value("since").toVariant().toULongLong();
        result = sessionRequest([this, since](Session &session) {
            QList<DebugEvent> events;
            if (!waitSlot(session.replica->getEvents(since), m_timeoutMs, &events))
                return QJsonObject{{"ok", false}, {"error", "getEvents() failed"}};
            return QJsonObject{{"ok", true}, {"data", debugEventsToJson(events)}};
        });
    } else if (command == "screenshot-output") {
        qint64 layerItemId = 0;
        bool compose = false;
        QString optionError;
        if (!parseScreenshotOptions(obj, &layerItemId, &compose, &optionError)) {
            result = QJsonObject{{"ok", false}, {"error", optionError}};
        } else {
            const QString outputName = obj.value("name").toString();
            Session session;
            if (!createSession(session)) {
                result = {{"ok", false}, {"error", "failed to connect"}};
            } else {
                QByteArray data;
                session.replica->captureOutput(outputName, layerItemId, compose);
                if (!waitCaptureResult(session.replica, m_timeoutMs, &data) || data.isEmpty()) {
                    result = {{"ok", false}, {"error", "captureOutput: no image produced"}};
                } else {
                    // Send as binary message, then a small JSON ack so the client
                    // can correlate via id.
                    socket->sendBinaryMessage(data);
                    result = {{"ok", true}, {"id", id}, {"data", "image sent as binary"}};
                }
            }
        }
    } else if (command == "screenshot-window") {
        const QString target = obj.value("target").toString();
        if (target.isEmpty()) {
            result = {{"ok", false}, {"error", "missing 'target'"}};
        } else {
            Session session;
            if (!createSession(session)) {
                result = {{"ok", false}, {"error", "failed to connect"}};
            } else {
                bool ok = false;
                const qint64 winId = resolveTarget(session, m_timeoutMs, target, &ok);
                if (!ok) {
                    result = {{"ok", false}, {"error", QStringLiteral("no window matches '%1'").arg(target)}};
                } else {
                    QByteArray data;
                    session.replica->captureWindow(winId);
                    if (!waitCaptureResult(session.replica, m_timeoutMs, &data) || data.isEmpty()) {
                        result = {{"ok", false}, {"error", "captureWindow: no image produced (window not found, has no scene item, or grab failed)"}};
                    } else {
                        socket->sendBinaryMessage(data);
                        result = {{"ok", true}, {"id", id}, {"data", "image sent as binary"}};
                    }
                }
            }
        }
    } else {
        result = {{"ok", false}, {"error", QStringLiteral("unknown command '%1'").arg(command)}};
    }

    if (!id.isEmpty())
        result["id"] = id;
    socket->sendTextMessage(QString::fromUtf8(QJsonDocument(result).toJson()));
}

void DebugServer::startLiveSubscription(QWebSocket *socket, const QString &id,
                                        DebugCommand command, int intervalMs)
{
    // Stop any existing subscription with the same id on this socket.
    stopLiveSubscription(socket, id);

    auto *timer = new QTimer(socket);
    timer->setInterval(intervalMs);

    // Each tick creates a fresh one-shot session — no compositor connection
    // persists between ticks.
    connect(timer, &QTimer::timeout, this, [this, socket, command, id]() {
        QJsonObject result;
        if (command == DebugCommand::Top) {
            result = sessionRequest([this](Session &session) {
                QList<ClientInfo> clients;
                if (!waitSlot(session.replica->getClients(), m_timeoutMs, &clients))
                    return QJsonObject{{"ok", false}, {"error", "getClients() failed"}};
                qint64 focusId = 0, cursorId = 0;
                waitSlot(session.replica->focusedWindowId(), m_timeoutMs, &focusId);
                waitSlot(session.replica->windowUnderCursor(), m_timeoutMs, &cursorId);
                return QJsonObject{
                    {"ok", true},
                    {"data", QJsonObject{
                        {"clients", clientsToJson(clients)},
                        {"focusedWindowId", focusId},
                        {"cursorWindowId", cursorId}
                    }}
                };
            });
        } else if (command == DebugCommand::Events) {
            const quint64 since = socket->property("eventsLastSeq").toULongLong();
            result = sessionRequest([this, since, socket](Session &session) {
                QList<DebugEvent> events;
                if (!waitSlot(session.replica->getEvents(since), m_timeoutMs, &events))
                    return QJsonObject{{"ok", false}, {"error", "getEvents() failed"}};
                quint64 lastSeq = since;
                for (const auto &e : events)
                    lastSeq = std::max(lastSeq, e.seq());
                socket->setProperty("eventsLastSeq", lastSeq);
                return QJsonObject{{"ok", true}, {"data", debugEventsToJson(events)}};
            });
        } else if (command == DebugCommand::Watch) {
            const qint64 windowId = socket->property("watchId").toLongLong();
            result = sessionRequest([this, windowId](Session &session) {
                QList<WindowInfo> windows;
                if (!waitSlot(session.replica->getWindows(), m_timeoutMs, &windows))
                    return QJsonObject{{"ok", false}, {"error", "getWindows() failed"}};
                for (const auto &w : windows) {
                    if (w.id() == windowId)
                        return QJsonObject{{"ok", true}, {"data", windowToJson(w)}};
                }
                return QJsonObject{{"ok", false}, {"error", "window no longer exists"}};
            });
        }

        result["id"] = id;
        result["subscription"] = true;
        socket->sendTextMessage(QString::fromUtf8(QJsonDocument(result).toJson()));
    });

    // Store the timer so we can stop it later.
    const QByteArray key = "sub_" + id.toUtf8();
    socket->setProperty(key.constData(), QVariant::fromValue(timer));

    // Clean up when the socket is destroyed.
    connect(socket, &QWebSocket::destroyed, timer, &QTimer::deleteLater);

    timer->start();
}

void DebugServer::stopLiveSubscription(QWebSocket *socket, const QString &id)
{
    // If id is empty, stop all subscriptions on this socket.
    const auto names = socket->dynamicPropertyNames();
    const QByteArray prefix = id.isEmpty() ? "sub_" : ("sub_" + id.toUtf8());
    for (const QByteArray &name : names) {
        if (!name.startsWith("sub_"))
            continue;
        if (!id.isEmpty() && name != prefix)
            continue;
        auto *timer = socket->property(name.constData()).value<QTimer *>();
        if (timer) {
            timer->stop();
            timer->deleteLater();
        }
        socket->setProperty(name.constData(), QVariant());
    }
}
