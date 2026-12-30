// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "treelandremotesource.h"

#include "imagecapturegrab.h"

#include "core/rootsurfacecontainer.h"
#include "core/stackingorder.h"
#include "session/session.h"
#include "session/sessionmanager.h"
#include "core/shellhandler.h"
#include "idle/idlemanager.h"
#include "modules/shortcut/shortcutcontroller.h"
#include "output/output.h"
#include "core/waylandserver.h"
#include "greeter/sessionmodel.h"
#include "greeter/greeterproxy.h"
#include "lockscreen/lockscreenmanager.h"
#include "surface/surfacewrapper.h"
#include "treelandconfig.hpp"
#include "workspace/workspace.h"
#include "workspace/workspacemodel.h"

#include <wcursor.h>
#include <winputdevice.h>
#include <woutput.h>
#include <woutputlayer.h>
#include <wsurface.h>
#include <wsurfaceitem.h>
#include <wbufferrenderer.h>
#include <woutputviewport.h>
#include <wbufferdumper.h>
#include <woutputhelper.h>
#include <woutputrenderwindow.h>
#include <wseat.h>
#include <wserver.h>
#include <wsocket.h>
#include <wtextureproviderprovider.h>
#include <wsgtextureprovider.h>

#include <wlr_all.h>
#include <wayland-server-core.h>
#include <xkbcommon/xkbcommon.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>

#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <QBuffer>
#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImage>
#include <QLocalServer>
#include <QMetaEnum>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QLoggingCategory>
#include <QRemoteObjectHost>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "treelanddebugsocket.h"
#include "common/treelandlogging.h"
#include <private/qxkbcommon_p.h>

WAYLIB_SERVER_USE_NAMESPACE

namespace {

// A requested no-auth window closes when it went this long without a single
// call, and every call pushes it out again.
constexpr int NoAuthIdleTimeout = 30 * 60 * 1000;

// The Qt logging rules treeland-debug applied to this process (empty: the
// compositor's startup rules). The rules are process-wide, so the record of
// them is too: it has to outlive the source, which remoteDebug recreates.
QString g_logRules;

// Qt parses a rule set one rule per line and silently drops a line it cannot
// read (QLoggingSettingsParser only warns), so the input is checked here: the
// caller has to learn that nothing was applied. The grammar is the documented
// one: `category[.type]=true|false`, '#' comments and blank lines ignored, the
// type being one of debug/info/warning/critical or absent.
bool loggingRulesAreAcceptable(const QString &rules)
{
    const QStringList lines = rules.split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const qsizetype equal = line.indexOf(QLatin1Char('='));
        if (equal <= 0)
            return false;
        const QString name = line.left(equal).trimmed();
        const QString value = line.mid(equal + 1).trimmed();
        if (name.isEmpty() || name.startsWith(QLatin1Char('.'))
            || name.endsWith(QLatin1Char('.')))
            return false;
        if (value != u"true" && value != u"false")
            return false;
    }
    return true;
}

bool applyLogRules(QString rules)
{
    rules.replace(QLatin1Char(';'), QLatin1Char('\n'));
    rules = rules.trimmed();
    if (!loggingRulesAreAcceptable(rules))
        return false;
    QLoggingCategory::setFilterRules(rules);
    g_logRules = rules;
    return true;
}

QStringList logRuleLines(const QString &rules)
{
    QStringList lines;
    const auto parts = rules.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString line = part.trimmed();
        if (!line.isEmpty() && !line.startsWith(QLatin1Char('#')))
            lines.append(line);
    }
    return lines;
}

QString logRuleCategory(const QString &rule)
{
    const QString name = rule.section(QLatin1Char('='), 0, 0).trimmed();
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    const QString tail = dot > 0 ? name.mid(dot + 1) : QString();
    if (tail == QLatin1String("debug") || tail == QLatin1String("info")
        || tail == QLatin1String("warning") || tail == QLatin1String("critical")) {
        return name.left(dot);
    }
    return name;
}

QString logStreamRulesForCategory(const QString &category)
{
    if (category.trimmed().isEmpty())
        return {};
    const QString name = category.trimmed();
    QStringList categories{name};
    // The stream forwards the category's subtree too, both in the server
    // filter and in the temporary Qt logging rules. Qt matches rules exactly,
    // so a descendant needs its own wildcard rule.
    if (!name.contains(QLatin1Char('*')))
        categories.append(name + QStringLiteral(".*"));

    QStringList lines;
    static constexpr const char *types[] = {"debug", "info", "warning", "critical"};
    for (const QString &cat : std::as_const(categories)) {
        for (const char *type : types) {
            lines.append(QStringLiteral("%1.%2=true")
                             .arg(cat, QLatin1String(type)));
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString mergeLogRules(const QString &current, const QString &added)
{
    const QStringList addedLines = logRuleLines(added);
    QStringList touched;
    for (const QString &line : addedLines) {
        const QString category = logRuleCategory(line);
        if (!category.isEmpty() && !touched.contains(category))
            touched.append(category);
    }
    QStringList merged;
    for (const QString &line : logRuleLines(current)) {
        if (!touched.contains(logRuleCategory(line)))
            merged.append(line);
    }
    merged += addedLines;
    return merged.join(QLatin1Char('\n'));
}

QString executableForPid(int pid)
{
    if (pid <= 0)
        return {};
    // /proc/<pid>/exe is a symlink to the real executable path. Use
    // QFileInfo::symLinkTarget() so the read is cross-platform and returns
    // an empty string when the link is unreadable (e.g. another user's pid).
    return QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).symLinkTarget();
}

QString commandForPid(int pid)
{
    if (pid <= 0)
        return {};
    // /proc/<pid>/cmdline is the full command line with arguments separated
    // by NUL bytes. Join them with spaces for a human/debug-friendly string.
    QFile cmdline(QStringLiteral("/proc/%1/cmdline").arg(pid));
    if (!cmdline.open(QIODevice::ReadOnly))
        return {};
    const QByteArray raw = cmdline.readAll();
    const QList<QByteArray> args = raw.split('\0');
    QStringList parts;
    for (const auto &arg : args) {
        if (!arg.isEmpty())
            parts << QString::fromUtf8(arg);
    }
    return parts.join(' ');
}

// Build the same covered area without assuming that Qt and pixman retain
// the same rectangle decomposition (as WTools::fromPixmanRegion does).
QRegion regionFromPixman(const pixman_region32_t *region)
{
    int count = 0;
    const pixman_box32_t *boxes = pixman_region32_rectangles(region, &count);
    QRegion result;
    for (int i = 0; i < count; ++i) {
        result += QRect(QPoint(boxes[i].x1, boxes[i].y1),
                        QPoint(boxes[i].x2 - 1, boxes[i].y2 - 1));
    }
    return result;
}

// Encodes a grabbed frame as PNG bytes. The server never writes to disk;
// the treeland-debug client owns the file. Returns an empty array on failure.
QByteArray encodeImage(const QImage &image)
{
    if (image.isNull())
        return {};
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly))
        return {};
    if (!image.save(&buffer, "png"))
        return {};
    return bytes;
}
QJsonArray regionRects(const QRegion &region)
{
    QJsonArray result;
    for (const QRect &rect : region)
        result.append(QJsonArray{rect.x(), rect.y(), rect.width(), rect.height()});
    return result;
}

// Recursively searches a QQuickItem subtree for the first surface content
// item (a WTextureProviderProvider). Used as a fallback in captureWindow when
// a surface's own findItemContent() returns null (e.g. menus/popups whose
// content lives in a child item).
WSurfaceItemContent *findContentInSubtree(QQuickItem *item)
{
    if (!item)
        return nullptr;
    if (auto *content = qobject_cast<WSurfaceItemContent *>(item))
        return content;
    const auto children = item->childItems();
    for (auto *child : children) {
        if (auto *content = findContentInSubtree(child))
            return content;
    }
    return nullptr;
}


// Ids for scene items, so a screenshot names a layer by the item it hangs on
// instead of by a position that shifts with the tree and with z. An id is
// allocated the first time its item is dumped, grows monotonically and is never
// reused: an id from an older dump can only ever name the item it was printed
// for, or nothing once that item is gone.
class SceneItemRegistry
{
public:
    qint64 idFor(QQuickItem *item)
    {
        const auto known = m_ids.constFind(item);
        if (known != m_ids.constEnd())
            return *known;

        const qint64 id = m_nextId++;
        m_ids.insert(item, id);
        m_items.insert(id, item);
        // A recycled address must not inherit the id of the item that used to
        // live there.
        QObject::connect(item, &QObject::destroyed, [this, item] {
            m_ids.remove(item);
        });
        return id;
    }

    QQuickItem *itemFor(qint64 id)
    {
        const auto found = m_items.constFind(id);
        if (found == m_items.constEnd())
            return nullptr;
        if (found->isNull()) {
            // Keep the id burnt: reusing it would make an old dump point at a
            // different item.
            m_items.erase(found);
            return nullptr;
        }
        return *found;
    }

private:
    QHash<QQuickItem *, qint64> m_ids;
    QHash<qint64, QPointer<QQuickItem>> m_items;
    qint64 m_nextId = 1;
};

SceneItemRegistry &sceneItemRegistry()
{
    static SceneItemRegistry registry;
    return registry;
}

// Item -> layers, taken from the outputs' own layer lists. Going through the
// attached objects instead would create one for every item the dump touches,
// and only the layers an output renders are worth annotating anyway.
QHash<QQuickItem *, QList<WOutputLayer *>> collectSceneLayers()
{
    QHash<QQuickItem *, QList<WOutputLayer *>> layers;
    auto *server = WaylandServer::instance();
    auto *root = server ? server->rootSurfaceContainer() : nullptr;
    if (!root)
        return layers;

    for (auto *output : root->outputs()) {
        auto *viewport = output ? output->screenViewport() : nullptr;
        if (!viewport)
            continue;
        const auto viewportLayers = viewport->layers();
        for (auto *layer : viewportLayers) {
            auto *item = layer ? layer->parent() : nullptr;
            if (!item)
                continue;
            auto &list = layers[item];
            if (!list.contains(layer))
                list.append(layer);
        }
    }
    return layers;
}

// Layer flags as their QML names, so a dump line reads without the enum.
QString formatLayerFlags(WOutputLayer::Flags flags)
{
    if (!flags)
        return QStringLiteral("none");

    QStringList names;
    if (flags.testFlag(WOutputLayer::SizeSensitive))
        names.append(QStringLiteral("size-sensitive"));
    if (flags.testFlag(WOutputLayer::DontClip))
        names.append(QStringLiteral("dont-clip"));
    if (flags.testFlag(WOutputLayer::NoAlpha))
        names.append(QStringLiteral("no-alpha"));
    if (flags.testFlag(WOutputLayer::Cursor))
        names.append(QStringLiteral("cursor"));
    return names.join(QLatin1Char('|'));
}

// One line describing a scene item: id, type, objectName, geometry,
// visibility, and for an item that carries output layers, what those layers
// are. Shared by the tree dump and the single-item property view so an item
// looks the same however it is reached.
QString formatSceneItem(QQuickItem *item, const QHash<QQuickItem *, QList<WOutputLayer *>> &layers)
{
    QString line = QStringLiteral("#%1 ").arg(sceneItemRegistry().idFor(item));
    line += QString::fromUtf8(item->metaObject()->className());
    const QString name = item->objectName();
    if (!name.isEmpty())
        line += QStringLiteral(" \"%1\"").arg(name);
    line += QStringLiteral(" [%1,%2 %3x%4]")
                .arg(QString::number(item->x(), 'f', 1))
                .arg(QString::number(item->y(), 'f', 1))
                .arg(QString::number(item->width(), 'f', 1))
                .arg(QString::number(item->height(), 'f', 1));
    // Visibility is printed on every line: a bare "hidden" marker made an
    // invisible item and a visible one look the same, and a hidden ancestor
    // hides its whole subtree, so the flag has to be readable per item.
    line += QStringLiteral(" vis=%1 z=%2 op=%3")
                .arg(item->isVisible() ? 1 : 0)
                .arg(QString::number(item->z(), 'f', 1))
                .arg(QString::number(item->opacity(), 'f', 2));

    const auto itemLayers = layers.value(item);
    for (auto *layer : itemLayers) {
        line += QStringLiteral(" layer[z=%1 enabled=%2 flags=%3]")
                    .arg(layer->z())
                    .arg(layer->enabled() ? 1 : 0)
                    .arg(formatLayerFlags(layer->flags()));
    }
    return line;
}

// Appends one line per QQuickItem in the subtree rooted at @p item, indented
// by depth, describing the item's id/type/objectName/geometry/visibility. Used
// by getSceneTree() to expose the live QtQuick scene graph to treeland-debug.
void dumpSceneTree(QQuickItem *item, int depth,
                   const QHash<QQuickItem *, QList<WOutputLayer *>> &layers, QString &out)
{
    if (!item)
        return;
    out += QString(depth * 2, ' ') + formatSceneItem(item, layers) + '\n';
    const auto children = item->childItems();
    for (auto *child : children)
        dumpSceneTree(child, depth + 1, layers, out);
}

// Resolves the item selector of getSceneTree(). A selector made only of
// non-negative numbers separated by '/' walks childItems() by index ("0/2" is
// the third child of the first child), which also reaches items without an
// objectName; anything else is matched against objectName, depth first.
QQuickItem *findSceneItem(QQuickItem *root, const QString &selector)
{
    if (!root || selector.isEmpty())
        return nullptr;
    const auto parts = selector.split(QLatin1Char('/'));
    bool isPath = true;
    for (const auto &part : parts) {
        bool ok = false;
        if (part.toInt(&ok) < 0 || !ok) {
            isPath = false;
            break;
        }
    }
    if (isPath) {
        QQuickItem *item = root;
        for (const auto &part : parts) {
            const auto children = item->childItems();
            const int index = part.toInt();
            if (index >= children.size())
                return nullptr;
            item = children.at(index);
        }
        return item;
    }
    if (root->objectName() == selector)
        return root;
    const auto children = root->childItems();
    for (auto *child : children) {
        if (auto *found = findSceneItem(child, selector))
            return found;
    }
    return nullptr;
}

// Renders one property value for the single-item view. QString stays raw
// (quoting it makes the value awkward to copy); everything else goes through
// QDebug, which prints items, rects, sizes and lists as their own types
// instead of collapsing to an empty QString.
QString formatSceneProperty(const QVariant &value)
{
    if (!value.isValid())
        return QStringLiteral("<invalid>");
    if (value.userType() == QMetaType::QString)
        return value.toString();
    QString out;
    QDebug debug(&out);
    debug << value;
    return out;
}

// Stable window id: the wl_resource pointer of the surface's underlying
// wl_surface. The wl_resource *id* is only unique per wl_client, so two
// windows from different clients can share an id — unsafe for write
// operations (close/move/...) that could target the wrong window. The
// pointer value is unique across the whole server for the lifetime of
// the surface, which is good enough for a single-machine debug tool.
qint64 surfaceId(WSurface *ws)
{
    if (!ws || !ws->handle() || !ws->handle()->resource)
        return 0;
    return reinterpret_cast<qint64>(ws->handle()->resource);
}

// Converts a Qt::Key value to a Linux evdev keycode using the keyboard's
// current xkb keymap. Returns 0 if no keycode produces this key.
// The evdev/keysym conversion lives on the server side (where wlr_seat needs
// the code) while the client talks in portable Qt::Key values.
int qtKeyToEvdev(int qtKey, wlr_keyboard *keyboard)
{
    if (!keyboard || !keyboard->xkb_state)
        return 0;

    // Walk the live keymap and return the first keycode whose level-0 symbol
    // Qt maps back to the requested Qt::Key value, via Qt's own
    // QXkbCommon::keysymToQtKey (the same table used by XWayland), so we never
    // need a hand-maintained Qt::Key name -> keysym alias table.
    xkb_keymap *keymap = xkb_state_get_keymap(keyboard->xkb_state);
    constexpr xkb_keycode_t evdevOffset = 8;
    const xkb_keycode_t min_kc = std::max(xkb_keymap_min_keycode(keymap), evdevOffset + 1);
    const xkb_keycode_t max_kc = xkb_keymap_max_keycode(keymap);
    for (xkb_keycode_t kc = min_kc; kc <= max_kc; ++kc) {
        const xkb_keysym_t *syms = nullptr;
        const int count = xkb_keymap_key_get_syms_by_level(keymap, kc, 0, 0, &syms);
        for (int i = 0; i < count; ++i) {
            if (QXkbCommon::keysymToQtKey(syms[i], Qt::NoModifier, keyboard->xkb_state, kc) == qtKey)
                return kc - evdevOffset;
        }
    }
    return 0;
}

// Keep listening for configuration changes even while the source is disabled.
class RemoteSourceController final : public QObject
{
public:
    RemoteSourceController(TreelandConfig *config, WaylandServer *server)
        : QObject(server)
        , m_config(config)
    {
        connect(config, &TreelandConfig::remoteDebugChanged, this, &RemoteSourceController::sync);
        connect(config, &TreelandConfig::configInitializeSucceed, this, &RemoteSourceController::sync);

        // A failed publication can be retried without toggling the global switch.
        connect(server, &WaylandServer::activeSessionChanged, this, &RemoteSourceController::sync);
        connect(server, &WaylandServer::configChanged, this, &RemoteSourceController::sync);
        sync();
    }

private:
    void sync()
    {
        if (!m_config->isInitializeSucceeded())
            return;

#ifndef TREELAND_DEBUG_DEV_BUILD
        // Development builds always publish their separate developer socket.
        if (!m_config->remoteDebug()) {
            delete std::exchange(m_source, nullptr);
            return;
        }
#endif
        if (m_source)
            return;

        auto *source = new TreelandRemoteSource(this);
        if (!source->isPublished()) {
            delete source;
            return;
        }
        m_source = source;
    }

    TreelandConfig *const m_config;
    TreelandRemoteSource *m_source = nullptr;
};

} // namespace

void TreelandRemoteSource::initialize(TreelandConfig *config, WaylandServer *server)
{
    new RemoteSourceController(config, server);
}

// Process-global log-stream state: qInstallMessageHandler is process-wide, so
// the active source, category filter, owner token and previous handler are
// tracked here under s_logStreamMutex. The message handler can run on any
// thread; it queues delivery onto the source's thread.
QMutex TreelandRemoteSource::s_logStreamMutex;
QtMessageHandler TreelandRemoteSource::s_previousMessageHandler = nullptr;
QString TreelandRemoteSource::s_logStreamFilter;
QString TreelandRemoteSource::s_logStreamToken;
TreelandRemoteSource *TreelandRemoteSource::s_logStreamSource = nullptr;

TreelandRemoteSource::TreelandRemoteSource(QObject *parent)
    : WindowTreeRemoteSource(parent)
{
    // Pick a conflict-free socket path. Release instances bind in their own
    // directory; a Debug development instance uses its UID-private /tmp
    // directory. A concurrent instance takes a numeric suffix, selected with
    // a non-blocking advisory lock.
    const QString socketDir = treelandDebugSocketDir();
    if (socketDir.isEmpty()) {
#ifdef TREELAND_DEBUG_DEV_BUILD
        const QString override = qEnvironmentVariable("TREELAND_DEBUG_DIR");
        const QString expectedDir = override.isEmpty()
            ? QStringLiteral("/tmp/treeland-debug-%1")
                  .arg(static_cast<qulonglong>(::geteuid()))
            : override;
        qCWarning(lcTlDebug) << "No usable development debug socket directory"
                             << expectedDir << "; debug remote source disabled";
#else
        qCWarning(lcTlDebug) << "No usable debug socket directory;"
                                "debug remote source disabled";
#endif
        return;
    }
    const QString socketPath = treelandDebugPickFreeSocketName(
        m_debugSocketLock,
        socketDir + QLatin1Char('/') + treelandDebugDefaultSocketName());
    if (socketPath.isEmpty()) {
        // All 100 candidate names are already locked — extremely unlikely
        // for a debug channel, but don't bind an invalid URL; leave the debug
        // source unpublished.
        qCWarning(lcTlDebug) << "No free debug socket name available; "
                                "debug remote source disabled";
        return;
    }

    if (!bindHost(socketPath)) {
        m_debugSocketLock.release();
        return;
    }

    // Release no-auth mode is a temporary debugging window requested over the
    // debug protocol itself (WindowTreeRemote::requestNoAuth): its socket opens
    // to every local user, and a call-free half hour closes it again.
    m_debugSocketPath = socketPath;
    m_noAuthIdleTimer = new QTimer(this);
    m_noAuthIdleTimer->setSingleShot(true);
    m_noAuthIdleTimer->setInterval(NoAuthIdleTimeout);
    connect(m_noAuthIdleTimer, &QTimer::timeout,
            this, &TreelandRemoteSource::closeNoAuthWindow);

    // Seal the socket here rather than trusting what startup found: a crash
    // during a no-auth window leaves the socket and directory open with no
    // record of it, so the state is written, not restored.
    closeNoAuthWindow();
#ifdef TREELAND_DEBUG_DEV_BUILD
    // Same-UID access is sufficient for local development and needs no polkit.
    // Keep the dev socket owner-only; the global Release no-auth policy is
    // separate and remains explicitly requested over the debug protocol.
    if (!treelandDebugSetSocketAccess(m_debugSocketPath, true)) {
        qCWarning(lcTlDebug) << "Cannot set owner-only access on the debug socket:"
                             << m_debugSocketPath << ':' << qt_error_string();
    }
#endif

    m_published = true;

    if (auto *root = WaylandServer::instance()->rootSurfaceContainer()) {
        if (auto *model = root->outputModel()) {
            connect(model, &QAbstractItemModel::rowsInserted,
                    this, &TreelandRemoteSource::syncCommitTracker);
            connect(model, &QAbstractItemModel::rowsRemoved,
                    this, &TreelandRemoteSource::syncCommitTracker);
            connect(model, &QAbstractItemModel::modelReset,
                    this, &TreelandRemoteSource::syncCommitTracker);
        }
    }
    syncCommitTracker();
}

TreelandRemoteSource::~TreelandRemoteSource()
{
    endLogStream(false);
    stopEventCapture();
    clearDamageRecording();
    // The window may still be open (remoteDebug turned off, or shutdown): seal it
    // now instead of leaving it to the timer.  No rebinding here -- the host is
    // destroyed below, which drops every peer anyway.
    if (m_noAuthIdleTimer)
        m_noAuthIdleTimer->stop();
    if (m_socketRootOnly && !treelandDebugSetSocketAccess(m_debugSocketPath, false))
        qCWarning(lcTlDebug) << "Cannot seal the debug socket again:" << m_debugSocketPath
                             << ':' << qt_error_string();
    // Destroy the host (parent-owned child) before the socket lock member
    // releases, so the socket stops listening while we still hold the lock.
    // Otherwise a concurrent instance could acquire the lock and remove the
    // socket path while the old host is still alive.
    delete findChild<QRemoteObjectHost *>();
}

bool TreelandRemoteSource::bindHost(const QString &socketPath)
{
    auto *host = new QRemoteObjectHost(this);
    // Either way the host must bind the socket itself: enableRemoting() is a
    // no-op until the host has a hostUrl, so an externally managed
    // QLocalServer + addHostSideConnection() advertises nothing (#WM-693).
#ifdef TREELAND_DEBUG_DEV_BUILD
    // Debug builds: allow all users to connect (requirement: debug builds
    // are unrestricted).  WorldAccessOption sets the socket to 0666.
    QRemoteObjectHost::setLocalServerOptions(QLocalServer::WorldAccessOption);
    if (!host->setHostUrl(QUrl(QStringLiteral("local:%1").arg(socketPath)))) {
        qCWarning(lcTlDebug) << "Failed to listen on debug socket" << socketPath;
        delete host;
        return false;
    }
#else
    // Release builds: only root may connect.  The host binds with
    // UserAccessOption (0600, owned by dde) and the socket is then chmod'd to
    // 0000: connect() checks the socket inode's write permission, so dde and
    // every other non-root user get EACCES while root passes via
    // CAP_DAC_OVERRIDE.  Same policy as the previous SO_PEERCRED server, but
    // with the socket owned by the QtRO host, which enableRemoting() needs.
    QRemoteObjectHost::setLocalServerOptions(QLocalServer::UserAccessOption);
    if (!host->setHostUrl(QUrl(QStringLiteral("local:%1").arg(socketPath)))) {
        qCWarning(lcTlDebug) << "Failed to listen on debug socket" << socketPath;
        delete host;
        return false;
    }
    if (::chmod(QFile::encodeName(socketPath).constData(), 0) < 0) {
        qCWarning(lcTlDebug) << "Failed to restrict debug socket" << socketPath << ':'
                             << qt_error_string();
        delete host; // unlinks the socket file, so no reachable-but-deaf socket stays
        return false;
    }
    m_socketRootOnly = true;
#endif
    if (!host->enableRemoting(this, QStringLiteral("WindowTree"))) {
        qCWarning(lcTlDebug) << "Failed to enable remoting for WindowTree on socket"
                             << socketPath;
        delete host;
        return false;
    }
    return true;
}

bool TreelandRemoteSource::requestNoAuth()
{
    // A debug build opens the directory and the socket at startup, so there is
    // nothing left to open -- but the caller asked for the window, and it is
    // there.
    if (!m_socketRootOnly)
        return true;

    if (!treelandDebugSetSocketAccess(m_debugSocketPath, true)) {
        // Only a directory of Treeland's own can be widened, so a session
        // instance lands here and keeps requiring root.
        qCWarning(lcTlDebug) << "Cannot open the debug socket to every user:"
                             << m_debugSocketPath << ':' << qt_error_string()
                             << "(only the global service's own debug directory can be opened)";
        return false;
    }
    m_noAuthWindowOpen = true;
    m_noAuthIdleTimer->start();
    return true;
}

void TreelandRemoteSource::closeNoAuthWindow()
{
    // The constructor creates the timer last, so every early return (no runtime
    // directory, no free socket name, bind/chmod/enableRemoting failure) leaves
    // it null when the controller discards an unpublished source.
    if (!m_noAuthIdleTimer)
        return;
    m_noAuthIdleTimer->stop();
    if (!m_socketRootOnly)
        return; // a debug build opens it at startup, for good; there is no window

    const bool windowWasOpen = std::exchange(m_noAuthWindowOpen, false);
    if (windowWasOpen) {
        // chmod 0000 only refuses *new* connects: a peer that got in during the
        // window keeps its socket and could stay privileged forever.  Rebuilding
        // the host closes every connection that was opened while it was open; the
        // seal below then closes the fresh socket and the directory again.
        if (auto *host = findChild<QRemoteObjectHost *>()) {
            delete host;
            if (!bindHost(m_debugSocketPath))
                qCWarning(lcTlDebug) << "Cannot rebind the debug socket" << m_debugSocketPath
                                     << "; the debug channel stays closed until the next start";
        }
    }

    if (!treelandDebugSetSocketAccess(m_debugSocketPath, false)) {
        qCWarning(lcTlDebug) << "Cannot seal the debug socket again:" << m_debugSocketPath
                             << ':' << qt_error_string();
    }
}

void TreelandRemoteSource::noteActivity() const
{
    // Only a call-free stretch closes the window: every call restarts it, and
    // the timer runs only while the window is open.
    if (m_noAuthIdleTimer && m_noAuthIdleTimer->isActive())
        m_noAuthIdleTimer->start();
}

QPointF TreelandRemoteSource::cursorPosition() const
{
    // The replica fetches this property when it connects, which is a request on
    // the debug socket like any other (treeland-debug cursor opens a connection
    // for every invocation), so it keeps the no-auth window alive too.
    noteActivity();
    // Read the live cursor position on demand. We deliberately do NOT keep a
    // WCursor::positionChanged connection alive between requests, so there is
    // zero per-pointer-motion overhead when no treeland-debug client is
    // connected. The READONLY property is only ever read on replica connect,
    // which is exactly when a client asked for it.
    if (auto *root = WaylandServer::instance()->rootSurfaceContainer(); root && root->cursor())
        return root->cursor()->position();
    return {};
}

static bool belongsToActiveSession(const SurfaceWrapper *surface,
                                   const DesktopEnvironment *activeDesktop)
{
    return !activeDesktop || !surface->desktop() || surface->desktop() == activeDesktop;
}

TreelandInfo TreelandRemoteSource::getTreelandInfo()
{
    noteActivity();
    TreelandInfo info;

    auto mode = WaylandServer::instance()->currentMode();
    info.setCurrentMode(QString::fromUtf8(QMetaEnum::fromType<WaylandServer::CurrentMode>().valueToKey(static_cast<int>(mode))));

    auto *server = WaylandServer::instance();
    if (auto *root = server ? server->rootSurfaceContainer() : nullptr) {
        auto *activeDesktop = server->desktop();
        QList<LayerInfo> layers;
        // One layer entry per band that currently holds at least one wrapper
        // belonging to the active session, in bottom-to-top order.
        const auto &entries = root->stackingOrder().entries();
        QList<StackingLayer> seen;
        for (const auto &entry : entries) {
            auto *surface = qobject_cast<SurfaceWrapper *>(entry.item.data());
            if (!surface || !belongsToActiveSession(surface, activeDesktop))
                continue;
            if (seen.contains(entry.layer))
                continue;
            seen.append(entry.layer);
            layers.append(buildLayerInfo(entry.layer));
        }
        info.setLayers(layers);
    }
    return info;
}

QList<RootUiItemInfo> TreelandRemoteSource::getRootUiItems()
{
    noteActivity();
    QList<RootUiItemInfo> result;
    auto *server = WaylandServer::instance();
    if (auto *root = server ? server->rootSurfaceContainer() : nullptr) {
        QString activeSessionId;
        if (auto *sm = server->sessionManager()) {
            if (auto active = sm->activeSession().lock())
                activeSessionId = active->id();
        }
        const auto snapshots = root->rootUiRegistry().snapshot();
        result.reserve(snapshots.size());
        for (const auto &snap : snapshots) {
            if (!activeSessionId.isEmpty() && !snap.tag.isEmpty()
                && snap.tag != activeSessionId) {
                continue;
            }
            result.append(RootUiItemInfo(snap.role,
                                         snap.layerName,
                                         snap.layer,
                                         snap.subOffset,
                                         snap.z,
                                         snap.dynamic,
                                         snap.anchorNote,
                                         snap.visible,
                                         snap.geometry,
                                         snap.tag));
        }
    }
    return result;
}

// The rep field stays a string: treeland-debug prints it and a name reads better
// than a number in the JSON. This is the only place the enum becomes text, and
// the names below are the wire contract: camelCase on purpose, so
// QMetaEnum::valueToKey() (which would answer GeometryChanged) cannot be used.
static QString outputsUpdateReasonName(SurfaceWrapper::OutputsUpdateReason reason)
{
    switch (reason) {
    case SurfaceWrapper::OutputsUpdateReason::GeometryChanged:
        return QStringLiteral("geometryChanged");
    case SurfaceWrapper::OutputsUpdateReason::SurfaceAdded:
        return QStringLiteral("surfaceAdded");
    case SurfaceWrapper::OutputsUpdateReason::AddOutput:
        return QStringLiteral("addOutput");
    case SurfaceWrapper::OutputsUpdateReason::EnabledChanged:
        return QStringLiteral("enabledChanged");
    case SurfaceWrapper::OutputsUpdateReason::Unknown:
        break;
    }
    return {};
}

WindowInfo TreelandRemoteSource::buildWindowInfo(SurfaceWrapper *surface,
                                                 int layer,
                                                 int z) const
{
    WindowInfo info;
    info.setId(surfaceId(surface->surface()));
    info.setAppId(surface->appId());
    info.setWorkspace(surface->workspaceId());
    // layer/z carry the global step-based band z; layerName names the band.
    info.setLayer(layer);
    info.setZ(z);
    info.setLayerName(QString::fromLatin1(stackingLayerName(surface->stackingLayer())));
    info.setSession(surface->session() ? surface->session()->id() : QString());
    info.setGeometry(surface->geometry());
    info.setTitlebarGeometry(surface->titlebarGeometry());
    info.setBoundingRect(surface->boundingRect());
    info.setIconGeometry(QRectF(surface->iconGeometry()));
    info.setPosition(surface->position());
    info.setVisible(surface->isVisible());
    info.setActive(surface->isActivated());
    info.setMinimized(surface->isMinimized());
    info.setType(static_cast<int>(surface->type()));
    info.setState(static_cast<int>(surface->surfaceState()));

    QString outputName;
    if (auto *output = surface->ownsOutput(); output && output->output()) {
        outputName = output->output()->name();
    }
    info.setOutput(outputName);

    // The outputs the window is on, and the one that drives its frame
    // callbacks.  A window can span several outputs, so the single owner name
    // above is not enough to tell where it is drawn.  Take the wrapper's list,
    // not the wl_surface's: a splash window has no entered outputs yet.
    QStringList outputNames;
    for (auto *output : surface->outputs()) {
        if (output)
            outputNames.append(output->name());
    }
    info.setOutputs(outputNames);

    QString framePacingOutputName;
    if (auto *w = surface->surface()) {
        if (auto *pacingOutput = w->framePacingOutput())
            framePacingOutputName = pacingOutput->name();
    }
    info.setFramePacingOutput(framePacingOutputName);

    const auto &diag = surface->outputsDiagnostics();
    info.setLastLeaveOutput(diag.lastLeaveOutput);
    info.setLastLeaveOutputEnabled(diag.lastLeaveOutputEnabled);
    info.setLastLeaveEmptiedOutputs(diag.lastLeaveEmptiedOutputs);
    info.setLastOutputsUpdateReason(outputsUpdateReasonName(diag.updateReason));
    info.setLastOutputsUpdateEnabled(diag.updateEnabledOutputs);
    info.setLastOutputsUpdateTotal(diag.updateTotalOutputs);
    info.setLastOutputsUpdateComputed(diag.updateComputedOutputs);
    info.setLastOutputsUpdateAutomatic(diag.updateAutomatic);

    QString title;
    if (auto *shellSurface = surface->shellSurface()) {
        title = shellSurface->property("title").toString();
    }
    info.setTitle(title);

    // Frame/damage statistics from the underlying wlr_surface.
    if (auto *w = surface->surface()) {
        if (auto *wlr = w->handle()) {
            info.setFrames(static_cast<qint64>(wlr->current.seq));
            const auto *extents = pixman_region32_extents(&wlr->current.buffer_damage);
            if (extents)
                info.setDamage(QRectF(extents->x1, extents->y1,
                                      extents->x2 - extents->x1,
                                      extents->y2 - extents->y1));
            // wlroots already clipped both regions to the surface size.
            info.setInputRegion(regionFromPixman(&wlr->input_region));
            info.setOpaqueRegion(regionFromPixman(&wlr->opaque_region));
        }
    }
    return info;
}

void TreelandRemoteSource::collectSurfaceInfos(QList<WindowInfo> &infos,
                                               SurfaceWrapper *surface,
                                               StackingLayer band,
                                               int z) const
{
    const int layerZ = stackingZ(band);
    auto *server = WaylandServer::instance();
    auto *activeDesktop = server ? server->desktop() : nullptr;
    infos.append(buildWindowInfo(surface, layerZ, z));
    const auto subSurfaces = surface->subSurfaces();
    for (auto *child : subSurfaces) {
        if (child && belongsToActiveSession(child, activeDesktop)
            && child->stackingLayer() == band) {
            collectSurfaceInfos(infos, child, band, z);
        }
    }
}

LayerInfo TreelandRemoteSource::buildLayerInfo(StackingLayer band) const
{
    LayerInfo layerInfo;
    const int layerZ = stackingZ(band);
    const QString layerName = QString::fromLatin1(stackingLayerName(band));
    layerInfo.setName(layerName);
    layerInfo.setLayer(layerZ);

    auto *server = WaylandServer::instance();
    auto *root = server->rootSurfaceContainer();
    auto *activeDesktop = server->desktop();
    QList<SurfaceWrapper *> bandSurfaces;
    for (QObject *obj : root->stackingOrder().orderedInLayer(band)) {
        auto *surface = qobject_cast<SurfaceWrapper *>(obj);
        if (!surface || !belongsToActiveSession(surface, activeDesktop))
            continue;
        bandSurfaces.append(surface);
    }

    const auto hasSameBandParent = [band, activeDesktop](const SurfaceWrapper *surface) {
        auto *parent = surface->parentSurface();
        return parent && belongsToActiveSession(parent, activeDesktop)
            && parent->stackingLayer() == band;
    };

    // Only Normal groups its members by workspace; the modifier bands
    // (AlwaysOnBottom/AlwaysOnTop/Overlay) and non-workspace bands list flat
    // on the band so no window is dropped from the tree.
    QSet<SurfaceWrapper *> grouped;
    if (band == StackingLayer::Normal && server->workspace()) {
        auto *workspace = server->workspace();
        QList<WorkspaceInfo> workspaces;
        for (auto *workspaceModel : workspace->models()->objects()) {
            WorkspaceInfo workspaceInfo;
            workspaceInfo.setId(workspaceModel->id());
            workspaceInfo.setIsActive(workspaceModel == workspace->current());
            QList<WindowInfo> windows;
            int index = 0;
            for (SurfaceWrapper *surface : bandSurfaces) {
                if (!surface || hasSameBandParent(surface)
                    || surface->stackingLayer() != band
                    || surface->desktop() != activeDesktop
                    || surface->workspaceId() != workspaceModel->id())
                    continue;
                grouped.insert(surface);
                collectSurfaceInfos(windows, surface, band, index++);
            }
            workspaceInfo.setWindows(windows);
            workspaces.append(workspaceInfo);
        }
        layerInfo.setWorkspaces(workspaces);
    }

    QList<WindowInfo> windows;
    for (int index = 0; index < bandSurfaces.size(); ++index) {
        auto *surface = bandSurfaces.at(index);
        if (!surface || hasSameBandParent(surface) || grouped.contains(surface))
            continue;
        collectSurfaceInfos(windows, surface, band, index);
    }
    layerInfo.setWindows(windows);
    return layerInfo;
}

void TreelandRemoteSource::collectAllToplevelSurfaces(QList<SurfaceWrapper *> &out) const
{
    auto *server = WaylandServer::instance();
    auto *root = server ? server->rootSurfaceContainer() : nullptr;
    if (!root)
        return;

    auto *activeDesktop = server->desktop();
    QSet<SurfaceWrapper *> seen;
    const auto appendTop = [&out, &seen, activeDesktop](SurfaceWrapper *surface) {
        if (surface && !surface->parentSurface() && !seen.contains(surface)
            && belongsToActiveSession(surface, activeDesktop)) {
            seen.insert(surface);
            out.append(surface);
        }
    };

    for (auto *surface : root->surfaces())
        appendTop(surface);
}

SurfaceWrapper *TreelandRemoteSource::findSurfaceById(qint64 id) const
{
    QList<SurfaceWrapper *> surfaces;
    collectAllToplevelSurfaces(surfaces);
    for (auto *surface : surfaces) {
        if (surfaceId(surface->surface()) == id)
            return surface;
    }
    return nullptr;
}

QList<WindowInfo> TreelandRemoteSource::getWindows()
{
    noteActivity();
    QList<SurfaceWrapper *> surfaces;
    collectAllToplevelSurfaces(surfaces);

    QList<WindowInfo> infos;
    infos.reserve(surfaces.size());
    for (auto *surface : surfaces) {
        const int layer = stackingZ(surface->stackingLayer());
        infos.append(buildWindowInfo(surface,
                                    layer,
                                    static_cast<int>(surface->z())));
    }
    return infos;
}

namespace {

// Shortcut names come from Wayland clients; keep them from forging extra lines
// or terminal escapes in the debug stream. Covers C0 (incl. \n and ESC), DEL
// and C1, which some terminals still interpret as escape introducers.
QString sanitizedName(const QString &name)
{
    QString safe = name;
    for (auto &ch : safe) {
        const ushort code = ch.unicode();
        if (code < 0x20 || (code >= 0x7f && code <= 0x9f))
            ch = QLatin1Char('?');
    }
    return safe;
}

QString shortcutFlagsText(ShortcutController::KeyFlags flags)
{
    QStringList parts;
    if (flags.testFlag(ShortcutController::KeyPress))
        parts << QStringLiteral("press");
    if (flags.testFlag(ShortcutController::KeyRelease))
        parts << QStringLiteral("release");
    if (flags.testFlag(ShortcutController::Repeat))
        parts << QStringLiteral("repeat");
    if (parts.isEmpty())
        parts << QStringLiteral("none");
    return parts.join('|');
}

QString swipeDirectionName(SwipeGesture::Direction direction)
{
    switch (direction) {
    case SwipeGesture::Direction::Down:
        return QStringLiteral("down");
    case SwipeGesture::Direction::Left:
        return QStringLiteral("left");
    case SwipeGesture::Direction::Up:
        return QStringLiteral("up");
    case SwipeGesture::Direction::Right:
        return QStringLiteral("right");
    default:
        return {};
    }
}

// One-line description of a bound shortcut, shared by the `shortcuts` listing
// and the registration event stream.
QString shortcutDetail(const ShortcutController::Binding &binding)
{
    const QString action = QString::fromUtf8(ShortcutController::actionName(binding.action));
    switch (binding.type) {
    case ShortcutController::Binding::Key:
        return QStringLiteral("\"%1\" = %2 -> %3 [%4]")
            .arg(sanitizedName(binding.name),
                 binding.key,
                 action,
                 shortcutFlagsText(binding.flags));
    // Every placeholder is filled in one arg() pass: a client-provided name
    // containing "%2" must not be substituted by the next chained arg().
    case ShortcutController::Binding::Swipe:
        return QStringLiteral("\"%1\" = swipe %2-finger %3 -> %4")
            .arg(sanitizedName(binding.name),
                 QString::number(binding.fingers),
                 swipeDirectionName(binding.direction),
                 action);
    case ShortcutController::Binding::Hold:
        return QStringLiteral("\"%1\" = hold %2-finger -> %3")
            .arg(sanitizedName(binding.name), QString::number(binding.fingers), action);
    }
    return {};
}

} // namespace

QList<ShortcutInfo> TreelandRemoteSource::getShortcuts()
{
    QList<ShortcutInfo> result;
    auto *server = WaylandServer::instance();
    auto *controller = server ? server->shortcutController() : nullptr;
    if (!controller)
        return result;

    const auto bindings = controller->bindings();
    result.reserve(bindings.size());
    for (const auto &binding : bindings) {
        ShortcutInfo info;
        info.setName(sanitizedName(binding.name));
        info.setType(binding.type);
        info.setKey(binding.key);
        info.setFlags(binding.flags);
        info.setAction(QString::fromUtf8(ShortcutController::actionName(binding.action)));
        info.setFingers(binding.fingers);
        info.setDirection(swipeDirectionName(binding.direction));
        result.append(info);
    }
    return result;
}

QString TreelandRemoteSource::getLogRules()
{
    noteActivity();
    return g_logRules;
}

QString TreelandRemoteSource::getStartupLogRules()
{
    noteActivity();
    // Treeland adds no rules of its own, so the state it starts in is what Qt
    // reads from the environment. Only QT_LOGGING_RULES is reported: Qt also
    // loads the file QT_LOGGING_CONF names and a qtlogging.ini from its data
    // paths, which are not rule sets and are deliberately not echoed back here.
    return qEnvironmentVariable("QT_LOGGING_RULES");
}

bool TreelandRemoteSource::setLogRules(QString rules)
{
    noteActivity();
    // ';' separates rules on the environment-variable path, where Qt rewrites it
    // to a newline before parsing; accept the same spelling here so a rule list
    // copied from QT_LOGGING_RULES works, instead of making the caller know that
    // setFilterRules() itself is line-based.
    if (!applyLogRules(rules)) {
        qCWarning(lcTlDebug) << "Rejected logging rules" << rules;
        return false;
    }
    qCInfo(lcTlDebug) << "Compositor logging rules set to"
                      << (g_logRules.isEmpty() ? QStringLiteral("(startup rules)") : g_logRules);
    return true;
}

void TreelandRemoteSource::logStreamMessageHandler(QtMsgType type,
                                                   const QMessageLogContext &context,
                                                   const QString &msg)
{
    QtMessageHandler previous = nullptr;
    {
        QMutexLocker locker(&s_logStreamMutex);
        previous = s_previousMessageHandler;
    }
    // Chain to the previous handler (DTK's journal/console appender) so
    // existing log output is unaffected.
    if (previous)
        previous(type, context, msg);

    const QString category = QString::fromLatin1(context.category ? context.category : "");
    const quint64 timestampMs = QDateTime::currentMSecsSinceEpoch();

    int typeInt = 0;
    switch (type) {
    case QtDebugMsg:     typeInt = 0; break;
    case QtInfoMsg:      typeInt = 1; break;
    case QtWarningMsg:   typeInt = 2; break;
    case QtCriticalMsg:  typeInt = 3; break;
    case QtFatalMsg:     typeInt = 4; break;
    }

    // Match and queue while holding the same mutex the source uses to clear
    // itself. invokeMethod posts only a queued event, so it neither runs the
    // lambda here nor dereferences the source on this thread. Once the source
    // starts destroying it clears the pointer under the mutex; queued events
    // still posted on it are dropped by QObject's destructor.
    QMutexLocker locker(&s_logStreamMutex);
    TreelandRemoteSource *source = s_logStreamSource;
    if (!source)
        return;
    const QString filter = s_logStreamFilter;
    const bool match = filter.isEmpty()
        || category == filter
        || category.startsWith(filter + QLatin1Char('.'));
    if (!match)
        return;
    const QString token = s_logStreamToken;
    QMetaObject::invokeMethod(source, [source, token, category, typeInt, msg, timestampMs] {
        Q_EMIT source->logMessage(token, category, typeInt, msg, timestampMs);
    }, Qt::QueuedConnection);
}

bool TreelandRemoteSource::startLogStream(QString token, QString categoryFilter)
{
    noteActivity();
    if (token.isEmpty())
        return false;
    if (m_logStreamActive && m_logStreamToken != token)
        return false;

    const QString streamRules = logStreamRulesForCategory(categoryFilter);
    if (streamRules.isEmpty())
        return false;

    const QString savedRules = m_logStreamActive ? m_logStreamSavedRules : g_logRules;
    const QString mergedRules = mergeLogRules(savedRules, streamRules);
    if (!applyLogRules(mergedRules))
        return false;

    if (!m_logStreamActive) {
        m_logStreamSavedRules = savedRules;
        m_logStreamActive = true;
    }
    m_logStreamToken = token;
    if (!m_logStreamIdleTimer) {
        m_logStreamIdleTimer = new QTimer(this);
        m_logStreamIdleTimer->setSingleShot(true);
        connect(m_logStreamIdleTimer, &QTimer::timeout,
                this, &TreelandRemoteSource::onLogStreamIdleTimeout);
    }
    m_logStreamIdleTimer->start(5000);

    {
        QMutexLocker locker(&s_logStreamMutex);
        if (!s_logStreamSource) {
            s_previousMessageHandler = qInstallMessageHandler(logStreamMessageHandler);
            s_logStreamSource = this;
        } else if (s_logStreamSource != this) {
            // Only one published source exists at a time; keep the handler
            // pointed at the current source if it was replaced.
            s_logStreamSource = this;
        }
        s_logStreamToken = token;
        s_logStreamFilter = categoryFilter;
    }
    qCInfo(lcTlDebug) << "Log stream started for category" << categoryFilter;
    return true;
}

void TreelandRemoteSource::keepLogStreamAlive(QString token)
{
    noteActivity();
    if (m_logStreamActive && m_logStreamToken == token && m_logStreamIdleTimer)
        m_logStreamIdleTimer->start(5000);
}

bool TreelandRemoteSource::stopLogStream(QString token)
{
    noteActivity();
    if (!m_logStreamActive)
        return true;
    if (m_logStreamToken != token)
        return false;
    endLogStream(true);
    return true;
}

void TreelandRemoteSource::onLogStreamIdleTimeout()
{
    if (!m_logStreamActive)
        return;
    qCWarning(lcTlDebug) << "Log stream lease expired for token" << m_logStreamToken;
    endLogStream(true);
}

void TreelandRemoteSource::endLogStream(bool notifyClient)
{
    if (!m_logStreamActive)
        return;
    const QString token = m_logStreamToken;
    const QString savedRules = m_logStreamSavedRules;
    m_logStreamActive = false;
    m_logStreamToken.clear();
    m_logStreamSavedRules.clear();
    if (m_logStreamIdleTimer)
        m_logStreamIdleTimer->stop();

    QtMessageHandler restoreHandler = nullptr;
    bool restoreMessageHandler = false;
    {
        QMutexLocker locker(&s_logStreamMutex);
        if (s_logStreamSource == this) {
            restoreHandler = s_previousMessageHandler;
            s_previousMessageHandler = nullptr;
            s_logStreamSource = nullptr;
            s_logStreamToken.clear();
            s_logStreamFilter.clear();
            restoreMessageHandler = true;
        }
    }
    // qInstallMessageHandler(nullptr) restores Qt's default handler, so call it
    // even when the compositor had no previous handler installed.
    if (restoreMessageHandler)
        qInstallMessageHandler(restoreHandler);

    // The stream owns the temporary logging rules: restore the rules that
    // were in effect when it started, even if the client vanished.
    if (!applyLogRules(savedRules))
        qCWarning(lcTlDebug) << "Failed to restore logging rules" << savedRules;
    qCInfo(lcTlDebug) << "Log stream stopped";
    if (notifyClient)
        Q_EMIT logStreamStopped(token);
}

QList<ClientInfo> TreelandRemoteSource::getClients()
{
    noteActivity();
    QList<ClientInfo> result;
    auto *server = WaylandServer::instance();
    auto *nativeServer = server ? server->server() : nullptr;
    auto *display = nativeServer ? nativeServer->handle() : nullptr;

    struct ClientEntry {
        qint64 id = 0;
        QString appId;
        int pid = 0;
        QString executable;
        QString command;
        QList<WindowInfo> windows;
    };
    QList<ClientEntry> entries;
    QHash<wl_client *, int> indexByClient;

    const auto ensureEntry = [&](wl_client *client) -> int {
        if (!client)
            return -1;
        auto it = indexByClient.constFind(client);
        if (it != indexByClient.constEnd())
            return it.value();
        ClientEntry entry;
        entry.id = reinterpret_cast<qint64>(client);
        // Use WClient's own credential/appId accessors instead of reaching
        // into libwayland directly.
        if (auto *wclient = WClient::get(client)) {
            if (auto creds = wclient->credentials())
                entry.pid = creds->pid;
            entry.appId = QString::fromUtf8(wclient->appId());
        } else if (auto creds = WClient::getCredentials(client)) {
            entry.pid = creds->pid;
        }
        entry.executable = executableForPid(entry.pid);
        entry.command = commandForPid(entry.pid);
        indexByClient.insert(client, entries.size());
        entries.append(entry);
        return entries.size() - 1;
    };

    // Group toplevel windows by their owning Wayland client.
    QList<SurfaceWrapper *> surfaces;
    collectAllToplevelSurfaces(surfaces);
    for (auto *surface : surfaces) {
        auto *wsurface = surface->surface();
        if (!wsurface || !wsurface->handle())
            continue;
        wl_client *client = wl_resource_get_client(wsurface->handle()->resource);
        const int index = ensureEntry(client);
        if (index < 0)
            continue;
        const int layer = stackingZ(surface->stackingLayer());
        entries[index].windows.append(
            buildWindowInfo(surface,
                            layer,
                            static_cast<int>(surface->z())));
    }

    // Also include connected clients that own no toplevel window.
    if (display) {
        struct wl_list *clientList = wl_display_get_client_list(display);
        wl_client *client = nullptr;
        wl_client_for_each(client, clientList)
        {
            ensureEntry(client);
        }
    }

    for (const auto &entry : std::as_const(entries)) {
        ClientInfo info;
        info.setId(entry.id);
        info.setAppId(entry.appId);
        info.setPid(entry.pid);
        info.setExecutable(entry.executable);
        info.setCommand(entry.command);
        info.setWindows(entry.windows);
        result.append(info);
    }
    return result;
}

IdleInfo TreelandRemoteSource::getIdleInfo()
{
    noteActivity();
    IdleInfo info;
    auto *server = WaylandServer::instance();
    auto *idle = server ? server->idleManager() : nullptr;
    if (!idle)
        return info;

    info.setInhibited(idle->isIdleInhibited());
    info.setScreensaverInhibited(idle->isScreensaverInhibited());
    info.setIdleMs(static_cast<quint64>(qMax<qint64>(idle->idleMs(), 0)));

    QList<IdleInhibitor> inhibitors;
    for (const auto &source : idle->inhibitors()) {
        IdleInhibitor entry;
        // Same id scheme as the window list, so an inhibitor surface shows up
        // in ``windows``/``top`` and can be used as a control target — but only
        // when the inhibitor is held on a toplevel surface. Layer-shell and
        // subsurface inhibitors (common for video players) report the raw
        // surface id, which the window list does not contain.
        entry.setSurfaceId(source.surface ? reinterpret_cast<qint64>(source.surface->resource) : 0);
        entry.setKind(source.kind);
        entry.setAppId(source.appId);
        entry.setTitle(source.title);
        entry.setPid(source.pid);
        entry.setExecutable(executableForPid(source.pid));
        entry.setCommand(commandForPid(source.pid));
        entry.setAppName(source.appName);
        entry.setReason(source.reason);
        entry.setActive(source.active);
        entry.setHeldMs(source.heldMs);
        inhibitors.append(entry);
    }
    info.setInhibitors(inhibitors);

    return info;
}

bool TreelandRemoteSource::activateWindow(qint64 id)
{
    noteActivity();
    auto *surface = findSurfaceById(id);
    if (!surface)
        return false;
    WaylandServer::instance()->forceActivateSurface(surface);
    return true;
}

bool TreelandRemoteSource::closeWindow(qint64 id)
{
    noteActivity();
    auto *surface = findSurfaceById(id);
    if (!surface)
        return false;
    surface->close();
    return true;
}

bool TreelandRemoteSource::minimizeWindow(qint64 id)
{
    noteActivity();
    auto *surface = findSurfaceById(id);
    if (!surface)
        return false;
    surface->minimize(false);
    return true;
}

bool TreelandRemoteSource::toggleMaximized(qint64 id)
{
    noteActivity();
    auto *surface = findSurfaceById(id);
    if (!surface)
        return false;
    surface->toggleMaximized();
    return true;
}

bool TreelandRemoteSource::toggleFullscreen(qint64 id)
{
    noteActivity();
    auto *surface = findSurfaceById(id);
    if (!surface)
        return false;
    if (surface->surfaceState() == SurfaceWrapper::State::Fullscreen)
        surface->leaveFullscreen();
    else
        surface->enterFullscreen();
    return true;
}

bool TreelandRemoteSource::moveWindow(qint64 id, int x, int y)
{
    noteActivity();
    auto *surface = findSurfaceById(id);
    if (!surface)
        return false;
    surface->moveNormalGeometryInOutput(QPointF(x, y));
    return true;
}

bool TreelandRemoteSource::resizeWindow(qint64 id, int w, int h)
{
    noteActivity();
    auto *surface = findSurfaceById(id);
    if (!surface || w <= 0 || h <= 0)
        return false;
    return surface->resize(QSizeF(w, h));
}

bool TreelandRemoteSource::setWindowWorkspace(qint64 id, int workspaceId)
{
    noteActivity();
    auto *surface = findSurfaceById(id);
    if (!surface)
        return false;
    auto *workspace = WaylandServer::instance()->workspace();
    if (!workspace || !workspace->modelFromId(workspaceId))
        return false;
    // moveSurfaceTo() Q_ASSERTs that the surface already belongs to a workspace
    // model (workspaceId() != -1); layer-shell surfaces (workspaceId == -1)
    // live outside workspaces and must not be moved this way, so reject them
    // up front. ShowOnAllWorkspaceId (-2) is fully supported by moveSurfaceTo.
    if (surface->workspaceId() == -1)
        return false;
    workspace->moveSurfaceTo(surface, workspaceId);
    return true;
}

bool TreelandRemoteSource::moveCursor(QPointF pos)
{
    noteActivity();
    auto *server = WaylandServer::instance();
    if (!server)
        return false;
    // Use the high-level WaylandServer API: it ends any in-progress interactive
    // move/resize for every seat before moving the cursor, so injected motion
    // is never accidentally fed into an active move/resize transaction.
    server->setCursorPosition(pos);
    return true;
}

bool TreelandRemoteSource::sendPointerButton(int button, bool pressed)
{
    noteActivity();
    auto *seat = WaylandServer::instance()->seat();
    if (!seat || !seat->handle())
        return false;

    // wlr_seat_pointer_notify_button() goes to the seat's current pointer
    // focus. A synthetic motion only reaches the compositor scene's hover
    // path (WSurfaceItem::sendEvent), which is what updates that focus, so
    // re-synthesize the motion at the current cursor position first: a click
    // then lands on the surface under the injected position instead of
    // whatever surface the last real input focused. Use the low-level WSeat
    // overload (not WaylandServer::setCursorPosition) so an in-progress
    // interactive move/resize is not cancelled.
    if (auto *cursor = seat->cursor())
        seat->setCursorPosition(cursor->position());

    wlr_seat_pointer_notify_button(seat->handle(), QDateTime::currentMSecsSinceEpoch(),
                                   static_cast<uint32_t>(button),
                                   pressed ? WL_POINTER_BUTTON_STATE_PRESSED
                                           : WL_POINTER_BUTTON_STATE_RELEASED);
    wlr_seat_pointer_notify_frame(seat->handle());
    return true;
}

bool TreelandRemoteSource::sendPointerScroll(int steps)
{
    noteActivity();
    auto *seat = WaylandServer::instance()->seat();
    constexpr int distancePerStep = 10;
    const int maxSteps = wl_fixed_to_int(std::numeric_limits<wl_fixed_t>::max()) / distancePerStep;
    if (!seat || !seat->handle() || steps < -maxSteps || steps > maxSteps)
        return false;
    if (steps == 0)
        return true;
    if (!seat->pointerFocusSurface())
        return false;

    const auto timestamp = QDateTime::currentMSecsSinceEpoch();
    wlr_seat_pointer_notify_axis(seat->handle(), timestamp, WL_POINTER_AXIS_VERTICAL_SCROLL,
                                 -steps * distancePerStep,
                                 -steps * WLR_POINTER_AXIS_DISCRETE_STEP,
                                 WL_POINTER_AXIS_SOURCE_WHEEL,
                                 WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL);
    wlr_seat_pointer_notify_frame(seat->handle());
    return true;
}

bool TreelandRemoteSource::sendKey(int qtKey, bool pressed)
{
    noteActivity();
    auto *seat = WaylandServer::instance()->seat();
    if (!seat || !seat->handle())
        return false;
    auto *device = seat->keyboardGroupKeyboard();
    if (!device || !device->handle() || device->handle()->type != WLR_INPUT_DEVICE_KEYBOARD)
        return false;

    auto *keyboard = wlr_keyboard_from_input_device(device->handle());
    const int evdevCode = qtKeyToEvdev(qtKey, keyboard);
    if (evdevCode == 0)
        return false;
    wlr_keyboard_key_event event{
        .time_msec = static_cast<uint32_t>(QDateTime::currentMSecsSinceEpoch()),
        .keycode = static_cast<uint32_t>(evdevCode),
        .update_state = true,
        .state = pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED,
    };
    wlr_keyboard_notify_key(keyboard, &event);
    return true;
}

// Locked reference to a wlr_buffer. The shared_ptr lets snapshots be copied
// while keeping the buffer alive for as long as a screenshot needs it.
using LockedBuffer = std::shared_ptr<wlr_buffer>;
static LockedBuffer lockBuffer(wlr_buffer *buffer)
{
    if (!buffer)
        return {};
    wlr_buffer *locked = wlr_buffer_lock(buffer);
    if (!locked)
        return {};
    return LockedBuffer(locked, [](wlr_buffer *b) { wlr_buffer_unlock(b); });
}

// Provides a WTextureProviderProvider view of one locked buffer, so callers
// can keep using WTextureCapturer with its normal provider contract.
class SnapshotTextureProvider : public QObject, public WTextureProviderProvider
{
public:
    SnapshotTextureProvider(WOutputRenderWindow *window, LockedBuffer buffer,
                            QObject *parent = nullptr)
        : QObject(parent)
        , m_buffer(std::move(buffer))
        , m_provider(std::make_unique<WSGTextureProvider>(window))
        , m_window(window)
    {
        m_provider->setBuffer(m_buffer.get());
    }

    WOutputRenderWindow *outputRenderWindow() const override { return m_window; }
    WSGTextureProvider *wTextureProvider() const override { return m_provider.get(); }

private:
    LockedBuffer m_buffer;
    std::unique_ptr<WSGTextureProvider> m_provider;
    WOutputRenderWindow *m_window = nullptr;
};

// Remembers, per output, what the last successful commit put on screen: the
// buffer that reached the screen and each layer's own buffer as that frame
// rendered it. A screenshot then reads exactly what was shown instead of
// re-rendering the scene, and a layer that sits on a hardware plane is
// available too. Buffers are retained with their own reference, so a later
// uncommitted render or a destroyed renderer cannot change or invalidate the
// snapshot.
class OutputCommitTracker : public QObject
{
public:
    explicit OutputCommitTracker(QObject *parent)
        : QObject(parent)
    {
    }

    // Register an after-commit callback on the output's helper so the tracker
    // is updated on every committed frame. scheduleCommitJob is one-shot, so
    // the callback re-registers itself for the next frame.
    void registerOutput(WOutputViewport *viewport, WOutputRenderWindow *window)
    {
        if (!viewport || !window)
            return;
        auto *helper = window->getOutputHelper(viewport);
        if (!helper)
            return;

        for (int i = m_entries.size() - 1; i >= 0; --i) {
            const auto &entry = m_entries.at(i);
            if (entry.viewport == viewport && entry.window == window) {
                if (entry.helper == helper)
                    return;
                // The output helper was rebuilt: drop the old registration and
                // register the fresh helper below.
                m_entries.removeAt(i);
            }
        }

        Entry entry;
        entry.viewport = viewport;
        entry.window = window;
        entry.helper = helper;
        m_entries.append(entry);

        scheduleNext(entry);
    }

    // Keep only registrations for outputs that still exist on the current
    // render window.
    void pruneTo(const QList<WOutputViewport *> &viewports,
                 WOutputRenderWindow *currentWindow)
    {
        for (int i = m_entries.size() - 1; i >= 0; --i) {
            const auto &entry = m_entries.at(i);
            if (!entry.viewport || !entry.window || !entry.helper
                || entry.window != currentWindow
                || !viewports.contains(entry.viewport.data())) {
                m_entries.removeAt(i);
            }
        }
        for (int i = m_contents.size() - 1; i >= 0; --i) {
            if (!m_contents.at(i).first || !viewports.contains(m_contents.at(i).first.data()))
                m_contents.removeAt(i);
        }
    }

    void clear()
    {
        m_contents.clear();
    }

    bool hasOutput(WOutputViewport *output) { return indexOf(output) >= 0; }

    LockedBuffer committedBuffer(WOutputViewport *output) const
    {
        const int index = indexOf(output);
        return index < 0 ? LockedBuffer{} : m_contents.at(index).second.buffer;
    }

    LockedBuffer layerBuffer(WOutputViewport *output, WOutputLayer *layer) const
    {
        const int index = indexOf(output);
        if (index < 0)
            return {};
        const auto &layers = m_contents.at(index).second.layers;
        for (const auto &entry : layers) {
            if (entry.layer == layer)
                return entry.buffer;
        }
        return {};
    }

private:
    struct LayerBuffer
    {
        QPointer<WOutputLayer> layer;
        LockedBuffer buffer;
    };

    struct OutputContent
    {
        LockedBuffer buffer;
        QList<LayerBuffer> layers;
    };

    struct Entry {
        QPointer<WOutputViewport> viewport;
        QPointer<WOutputRenderWindow> window;
        QPointer<WOutputHelper> helper;
    };

    void scheduleNext(const Entry &entry)
    {
        auto *helper = entry.helper.data();
        if (!helper)
            return;

        QPointer<OutputCommitTracker> self(this);
        QPointer<WOutputViewport> viewport = entry.viewport;
        helper->scheduleCommitJob(
            [self, viewport, helper](bool success, WOutputHelper::ExtraState,
                                     const wlr_output_state *totalState) {
                if (self && viewport)
                    self->handleCommit(viewport, helper, success, totalState);
            },
            WOutputHelper::AfterCommitStage);
    }

    void handleCommit(WOutputViewport *viewport, WOutputHelper *helper, bool success,
                      const wlr_output_state *totalState)
    {
        if (!isCurrent(viewport, helper))
            return;

        // Re-register for the next frame: scheduleCommitJob is one-shot. Do
        // this before any early return so a failed commit or a state-only
        // commit does not permanently stop the tracker.
        reschedule(viewport);

        if (!success)
            return;

        if (!totalState || !(totalState->committed & WLR_OUTPUT_STATE_BUFFER)
            || !totalState->buffer) {
            return;
        }

        auto &content = contentFor(viewport);
        content.buffer = lockBuffer(totalState->buffer);
        content.layers.clear();
        for (size_t i = 0; totalState->layers && i < totalState->layers_len; ++i) {
            const auto &layerState = totalState->layers[i];
            if (!layerState.layer || !layerState.buffer)
                continue;
            auto *layer = static_cast<WOutputLayer *>(layerState.layer->data);
            if (!layer)
                continue;
            auto layerBuffer = lockBuffer(layerState.buffer);
            if (!layerBuffer)
                continue;
            content.layers.append({ layer, std::move(layerBuffer) });
        }
    }

    bool isCurrent(WOutputViewport *viewport, WOutputHelper *helper) const
    {
        for (const auto &entry : m_entries) {
            if (entry.viewport == viewport && entry.helper == helper)
                return true;
        }
        return false;
    }

    void reschedule(WOutputViewport *viewport)
    {
        for (const auto &entry : m_entries) {
            if (entry.viewport == viewport) {
                scheduleNext(entry);
                return;
            }
        }
    }

    int indexOf(WOutputViewport *output) const
    {
        for (int i = 0; i < m_contents.size(); ++i) {
            if (m_contents.at(i).first == output)
                return i;
        }
        return -1;
    }

    OutputContent &contentFor(WOutputViewport *output)
    {
        int index = indexOf(output);
        if (index < 0) {
            m_contents.append({output, OutputContent{}});
            index = m_contents.size() - 1;
        }
        return m_contents[index].second;
    }

    QList<Entry> m_entries;
    QList<QPair<QPointer<WOutputViewport>, OutputContent>> m_contents;
};

static void forceOutputFrame(WOutputRenderWindow *window, WOutputViewport *viewport)
{
    // Explicit render draws and commits a frame. Mark full damage so the
    // captured buffer is completely refreshed instead of depending on the
    // previous frame's contents and buffer-age damage.
    if (auto *renderer = viewport->bufferRenderer())
        renderer->markFullDamage();
    window->render(viewport, true);
}

void TreelandRemoteSource::syncCommitTracker()
{
    auto *server = WaylandServer::instance();
    auto *root = server ? server->rootSurfaceContainer() : nullptr;
    auto *renderWindow = server ? server->window() : nullptr;
    if (!root || !renderWindow)
        return;

    auto *tracker = static_cast<OutputCommitTracker *>(m_commitTracker);
    if (!tracker) {
        tracker = new OutputCommitTracker(this);
        m_commitTracker = tracker;
    }
    if (m_commitWindow != renderWindow) {
        tracker->clear();
        m_commitWindow = renderWindow;
    }

    QList<WOutputViewport *> viewports;
    for (auto *output : root->outputs()) {
        if (output && output->screenViewport())
            viewports.append(output->screenViewport());
    }
    tracker->pruneTo(viewports, renderWindow);
    for (auto *viewport : viewports)
        tracker->registerOutput(viewport, renderWindow);
}

void TreelandRemoteSource::captureOutput(QString outputName, qint64 layerItemId, bool compose)
{
    noteActivity();
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    if (!root) {
        Q_EMIT captureResult({});
        return;
    }

    WOutputViewport *viewport = nullptr;
    if (outputName.isEmpty()) {
        // No name given: prefer the primary output, else the first available.
        if (auto *primary = root->primaryOutput())
            viewport = primary->screenViewport();
        if (!viewport) {
            for (auto *output : root->outputs()) {
                if (output && output->screenViewport()) {
                    viewport = output->screenViewport();
                    break;
                }
            }
        }
    } else {
        for (auto *output : root->outputs()) {
            if (!output || !output->screenViewport())
                continue;
            if (output->getOutputId() == outputName
                || (output->output() && output->output()->name() == outputName)) {
                viewport = output->screenViewport();
                break;
            }
        }
    }
    if (!viewport) {
        Q_EMIT captureResult({});
        return;
    }

    auto *renderWindow = WaylandServer::instance()->window();
    if (!renderWindow) {
        Q_EMIT captureResult({});
        return;
    }

    // The tracker follows the window and its outputs for the lifetime of the
    // source; sync once more for outputs that appeared after the last call.
    syncCommitTracker();
    auto *tracker = static_cast<OutputCommitTracker *>(m_commitTracker);
    if (!tracker) {
        Q_EMIT captureResult({});
        return;
    }

    WOutputLayer *layer = nullptr;
    if (layerItemId > 0) {
        // The scene item names the layer: it is the layer attached to that item
        // and rendered by this output.
        auto *item = sceneItemRegistry().itemFor(layerItemId);
        const auto layers = viewport->layers();
        for (auto *candidate : layers) {
            if (item && candidate && candidate->parent() == item) {
                layer = candidate;
                break;
            }
        }
        if (!layer) {
            qCWarning(lcTlDebug) << "captureOutput: scene item is not a layer of this output:"
                                 << layerItemId;
            Q_EMIT captureResult({});
            return;
        }
    }

    if (compose) {
        // Force every enabled layer into the primary buffer for one frame.
        // disableHardwareLayers explicitly preserves forced layers, so clear
        // their force flag for this render and restore it immediately after.
        QList<QPointer<WOutputLayer>> forcedLayers;
        for (auto *layer : viewport->layers()) {
            if (layer && layer->force()) {
                forcedLayers.append(layer);
                layer->setForce(false);
            }
        }
        const bool disabled = viewport->disableHardwareLayers();
        viewport->setDisableHardwareLayers(true);
        forceOutputFrame(renderWindow, viewport);
        viewport->setDisableHardwareLayers(disabled);
        for (const auto &layer : forcedLayers) {
            if (layer)
                layer->setForce(true);
        }
    } else if (!tracker->hasOutput(viewport)) {
        // Nothing has been committed since tracking started; render once so
        // the capture has a committed buffer to read.
        forceOutputFrame(renderWindow, viewport);
    }

    const LockedBuffer buffer = layer ? tracker->layerBuffer(viewport, layer)
                                     : tracker->committedBuffer(viewport);
    if (!buffer) {
        Q_EMIT captureResult({});
        return;
    }

    // Async texture grab: start the GPU read-back and return immediately.
    // The server main thread is never blocked; the encoded PNG bytes are
    // delivered via the captureResult signal when the future completes.
    auto *provider = new SnapshotTextureProvider(renderWindow, buffer);
    auto *capturer = new WTextureCapturer(provider, this);
    provider->setParent(capturer);
    auto *watcher = new QFutureWatcher<QImage>(this);
    connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, capturer]() {
        const QByteArray bytes = encodeImage(takeGrabImage(watcher));
        capturer->deleteLater();
        watcher->deleteLater();
        Q_EMIT captureResult(bytes);
    });
    watcher->setFuture(capturer->grabToImage());
}
bool TreelandRemoteSource::startDamageRecording(QString outputName)
{
    noteActivity();
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    if (!root || outputName.isEmpty())
        return false;

    Output *selected = nullptr;
    for (auto *output : root->outputs()) {
        if (output && output->screenViewport()
            && (output->getOutputId() == outputName
                || (output->output() && output->output()->name() == outputName))) {
            selected = output;
            break;
        }
    }
    if (!selected)
        return false;

    clearDamageRecording();
    m_damageRecording = true;
    m_damageRecordingOutput = selected->output()->name();
    m_damageRecordingCaptureClock.start();
    m_damageRecordingLastImageCaptureMs = -1;
    m_damageRecordingSequence = 0;
    if (!m_damageRecordingIdleTimer) {
        m_damageRecordingIdleTimer = new QTimer(this);
        m_damageRecordingIdleTimer->setSingleShot(true);
        connect(m_damageRecordingIdleTimer, &QTimer::timeout, this, [this] {
            const bool wasRecording = m_damageRecording;
            const QString output = m_damageRecordingOutput;
            clearDamageRecording();
            // Tell the recording client to leave: without this it keeps
            // waiting for frames that will never arrive.
            if (wasRecording)
                Q_EMIT damageRecordingStopped(output);
        });
    }
    m_damageRecordingIdleTimer->start(5000);

    auto *window = WaylandServer::instance()->window();
    m_damageRenderConnection = connect(
        window, &WOutputRenderWindow::renderEnd, this,
        [this, window](const QList<QPointer<WOutput>> &committedOutputs) {
            if (!m_damageRecording)
                return;
            auto *root = WaylandServer::instance()->rootSurfaceContainer();
            if (!root)
                return;
            for (auto *output : root->outputs()) {
                if (!output || !output->output()
                    || output->output()->name() != m_damageRecordingOutput)
                    continue;
                bool committed = false;
                for (const auto &candidate : committedOutputs) {
                    if (candidate == output->output()) {
                        committed = true;
                        break;
                    }
                }
                if (!committed)
                    return;

                auto *viewport = output->screenViewport();
                auto *bufferRenderer = viewport ? viewport->bufferRenderer() : nullptr;
                if (!bufferRenderer)
                    return;

                const quint64 sequence = ++m_damageRecordingSequence;
                const qint64 captureNowMs = m_damageRecordingCaptureClock.elapsed();
                const bool captureImage = m_damageRecordingLastImageCaptureMs < 0
                    || captureNowMs - m_damageRecordingLastImageCaptureMs >= 100;
                if (captureImage)
                    m_damageRecordingLastImageCaptureMs = captureNowMs;
                QImage image;
                const auto result = captureImage
                    ? WBufferDumper::dumpBufferToImage(
                        bufferRenderer->lastBuffer(), window->renderer(), image)
                    : WBufferDumper::DumpResult::Success;
                const QByteArray png = captureImage
                        && result == WBufferDumper::DumpResult::Success
                    ? encodeImage(image) : QByteArray();
                const QSize bufferSize = bufferRenderer->lastBufferSize();
                const QRect bufferRect(QPoint(), bufferSize);
                const auto bufferDamageRects = [bufferRenderer, bufferRect](const WDamageRegion &damage) {
                    WPixmanRegion bufferDamage = damage.isFull
                        ? WPixmanRegion(bufferRect)
                        : damage.region.mappedOuter(bufferRenderer->sceneToBufferTransform(bufferRect.size()));
                    bufferDamage &= bufferRect;
                    return regionRects(bufferDamage.toQRegion());
                };
                const auto &flush = bufferRenderer->lastFlushRegion();
                const auto &render = bufferRenderer->lastRenderRegion();
                const QJsonObject metadata {
                    {QStringLiteral("output"), m_damageRecordingOutput},
                    {QStringLiteral("sequence"), static_cast<qint64>(sequence)},
                    {QStringLiteral("timestampMs"), QDateTime::currentMSecsSinceEpoch()},
                    {QStringLiteral("bufferSize"), QJsonArray{bufferSize.width(), bufferSize.height()}},
                    {QStringLiteral("damageCoordinateSpace"), QStringLiteral("bufferPixels")},
                    {QStringLiteral("imageCaptureStatus"),
                     !captureImage ? QStringLiteral("rateLimited")
                         : result == WBufferDumper::DumpResult::Success
                             ? QStringLiteral("captured") : QStringLiteral("failed")},
                    {QStringLiteral("captureError"),
                     captureImage && result != WBufferDumper::DumpResult::Success
                         ? WBufferDumper::dumpResultToString(result) : QString()},
                    {QStringLiteral("flushDamage"),
                     QJsonObject{{QStringLiteral("full"), flush.isFull},
                                 {QStringLiteral("rects"), bufferDamageRects(flush)}}},
                    {QStringLiteral("renderDamage"),
                     QJsonObject{{QStringLiteral("full"), render.isFull},
                                 {QStringLiteral("rects"), bufferDamageRects(render)}}}
                };
                Q_EMIT damageFrame(m_damageRecordingOutput, sequence, png,
                                   QJsonDocument(metadata).toJson(QJsonDocument::Compact));
                return;
            }
        });
    return true;
}

bool TreelandRemoteSource::stopDamageRecording()
{
    noteActivity();
    const bool wasRecording = m_damageRecording;
    const QString output = m_damageRecordingOutput;
    clearDamageRecording();
    // Tell the recording client to leave: without this it keeps waiting
    // for frames that will never arrive.
    if (wasRecording)
        Q_EMIT damageRecordingStopped(output);
    return true;
}

void TreelandRemoteSource::clearDamageRecording()
{
    if (m_damageRecordingIdleTimer)
        m_damageRecordingIdleTimer->stop();
    disconnect(m_damageRenderConnection);
    m_damageRecording = false;
    m_damageRecordingOutput.clear();
    m_damageRecordingCaptureClock.invalidate();
    m_damageRecordingLastImageCaptureMs = -1;
}

void TreelandRemoteSource::keepDamageRecordingAlive()
{
    noteActivity();
    if (m_damageRecording && m_damageRecordingIdleTimer)
        m_damageRecordingIdleTimer->start(5000);
}

bool TreelandRemoteSource::setDamageHighlight(bool enabled)
{
    noteActivity();
    auto *window = WaylandServer::instance()->window();
    if (!window)
        return false;
    window->setDamageVisual(enabled ? WOutputRenderWindow::DamageVisual::Highlight
                                    : WOutputRenderWindow::DamageVisual::Off);
    return true;
}

bool TreelandRemoteSource::setDamageHighlightColor(QColor color)
{
    noteActivity();
    if (!color.isValid())
        return false;
    WOutputRenderWindow::setDamageHighlightColor(color);
    return true;
}

bool TreelandRemoteSource::setDamageHighlightOutlineColor(QColor color)
{
    noteActivity();
    if (!color.isValid())
        return false;
    WOutputRenderWindow::setDamageHighlightOutlineColor(color);
    return true;
}

bool TreelandRemoteSource::setDamageHighlightFadeMs(int ms)
{
    noteActivity();
    if (ms <= 0)
        return false;
    WOutputRenderWindow::setDamageHighlightFadeMs(ms);
    return true;
}

bool TreelandRemoteSource::setDamageTrackingEnabled(bool enabled)
{
    noteActivity();
    // Temporary: only the in-memory switch changes, the stored DConfig value
    // stays untouched. The window schedules a frame so the next render uses it.
    WOutputRenderWindow::setDamageTrackingEnabled(enabled);
    return true;
}

bool TreelandRemoteSource::dumpBufferNodes(QString directory, qint64 windowId, QString item)
{
    noteActivity();
    auto *window = WaylandServer::instance()->window();
    if (!window || directory.isEmpty())
        return false;

    QQuickItem *root = nullptr;
    if (windowId != 0) {
        auto *surface = findSurfaceById(windowId);
        if (!surface)
            return false;
        root = surface->surfaceItem();
        if (!root)
            return false;
    }
    if (root && !item.isEmpty()) {
        auto *target = findSceneItem(root, item);
        if (!target)
            return false;
        root = target;
    }

    window->requestBufferNodeDump(directory, root);
    return true;
}
void TreelandRemoteSource::captureWindow(qint64 id)
{
    noteActivity();
    auto *surface = findSurfaceById(id);
    if (!surface || !surface->surfaceItem()) {
        Q_EMIT captureResult({});
        return;
    }
    auto *surfaceItem = surface->surfaceItem();
    // Prefer the surface's own texture-backed content. Some surfaces
    // (menus/popups) do not expose a content item via findItemContent(), so
    // search the item subtree for any WSurfaceItemContent and grab that.
    WSurfaceItemContent *content = surfaceItem->findItemContent();
    if (!content)
        content = findContentInSubtree(surfaceItem);

    if (content) {
        // Async texture grab — same pattern as captureOutput.
        auto *capturer = new WTextureCapturer(content);
        auto *watcher = new QFutureWatcher<QImage>(this);
        connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, capturer]() {
            const QByteArray bytes = encodeImage(takeGrabImage(watcher));
            capturer->deleteLater();
            watcher->deleteLater();
            Q_EMIT captureResult(bytes);
        });
        watcher->setFuture(capturer->grabToImage());
    } else {
        // Fallback: ask QtQuick to rasterise the whole item subtree into an
        // offscreen texture. This is also async — the ready signal fires
        // when the render is done. The QSharedPointer keeps the grab result
        // alive until the lambda completes.
        QSharedPointer<QQuickItemGrabResult> grab = surfaceItem->grabToImage();
        if (!grab) {
            Q_EMIT captureResult({});
            return;
        }
        connect(grab.data(), &QQuickItemGrabResult::ready, this, [this, grab]() {
            Q_EMIT captureResult(encodeImage(grab->image()));
        });
    }
}

QList<DebugEvent> TreelandRemoteSource::getEvents(quint64 afterSeq)
{
    noteActivity();
    // A live poller keeps the event filter installed; if no poller calls
    // within the idle window the filter is removed and the ring buffer freed,
    // so there is zero per-event overhead when nobody is monitoring.
    startEventCapture();
    if (!m_eventIdleTimer) {
        m_eventIdleTimer = new QTimer(this);
        m_eventIdleTimer->setSingleShot(true);
        connect(m_eventIdleTimer, &QTimer::timeout, this, [this] { stopEventCapture(); });
    }
    constexpr int EventCaptureIdleMs = 5000;
    m_eventIdleTimer->start(EventCaptureIdleMs);

    QList<DebugEvent> result;
    for (const auto &e : std::as_const(m_events)) {
        if (e.seq() > afterSeq)
            result.append(e);
    }
    return result;
}

qint64 TreelandRemoteSource::focusedWindowId()
{
    noteActivity();
    auto *seat = WaylandServer::instance()->seat();
    if (!seat) return 0;
    return surfaceId(seat->keyboardFocusSurface());
}

qint64 TreelandRemoteSource::windowUnderCursor()
{
    noteActivity();
    auto *seat = WaylandServer::instance()->seat();
    if (!seat) return 0;
    return surfaceId(seat->pointerFocusSurface());
}

QString TreelandRemoteSource::getSceneTree(qint64 id, QString item)
{
    noteActivity();
    QQuickItem *root = nullptr;
    if (id != 0) {
        auto *surface = findSurfaceById(id);
        if (!surface)
            return QStringLiteral("No window with id %1.\n").arg(id);
        root = surface->surfaceItem();
        if (!root)
            return QStringLiteral("Window %1 has no scene item.\n").arg(id);
    } else {
        auto *window = WaylandServer::instance() ? WaylandServer::instance()->window() : nullptr;
        if (!window)
            return QStringLiteral("No render window available.\n");
        root = window->contentItem();
        if (!root)
            return QStringLiteral("Render window has no content item.\n");
    }
    // Gathered once: the ids and the layer annotations of one dump then
    // describe the same frame of the tree.
    const auto layers = collectSceneLayers();
    if (!item.isEmpty()) {
        QQuickItem *target = findSceneItem(root, item);
        if (!target) {
            return id != 0 ? QStringLiteral("No item '%1' in window %2.\n").arg(item).arg(id)
                           : QStringLiteral("No item '%1' in the scene.\n").arg(item);
        }
        QString props = formatSceneItem(target, layers) + '\n';
        const QMetaObject *meta = target->metaObject();
        for (int i = 0; i < meta->propertyCount(); ++i) {
            const QMetaProperty property = meta->property(i);
            if (!property.isReadable())
                continue;
            props += QStringLiteral("  %1: %2\n")
                         .arg(QString::fromUtf8(property.name()),
                              formatSceneProperty(property.read(target)));
        }
        const auto dynamicNames = target->dynamicPropertyNames();
        for (const auto &name : dynamicNames) {
            props += QStringLiteral("  %1: %2\n")
                         .arg(QString::fromUtf8(name),
                              formatSceneProperty(target->property(name.constData())));
        }
        return props;
    }
    QString out;
    dumpSceneTree(root, 0, layers, out);
    if (out.isEmpty())
        return QStringLiteral("(empty scene)\n");
    return out;
}

bool TreelandRemoteSource::requestLogin(QString user, QString password)
{
    noteActivity();
    auto *server = WaylandServer::instance();
    auto *lockScreen = server ? server->lockScreenManager() : nullptr;
    auto *greeter = lockScreen ? lockScreen->greeterProxy() : nullptr;
    auto *sessions = server ? server->sessionModel() : nullptr;
    if (user.isEmpty() || !greeter || !sessions || !greeter->isConnected()
        || greeter->authPending()) {
        return false;
    }

    const int sessionIndex = sessions->currentIndex();
    if (sessionIndex < 0 || sessionIndex >= sessions->rowCount())
        return false;

    greeter->login(user, password, sessionIndex);
    return greeter->authPending();
}

bool TreelandRemoteSource::requestUnlock()
{
    noteActivity();
    auto *server = WaylandServer::instance();
    auto *lockScreen = server ? server->lockScreenManager() : nullptr;
    auto *greeter = lockScreen ? lockScreen->greeterProxy() : nullptr;
    if (!greeter || !greeter->isLocked())
        return false;

    return greeter->unlockWithoutAuthentication();
}

void TreelandRemoteSource::startEventCapture()
{
    if (m_eventCaptureActive)
        return;
    auto *window = WaylandServer::instance() ? WaylandServer::instance()->window() : nullptr;
    if (!window)
        return;
    window->installEventFilter(this);
    m_eventCaptureActive = true;

    // Shortcut registrations and triggers are taken from the controller's
    // signals: a bound shortcut may swallow the key before it ever reaches the
    // render window, so the input filter would miss it.
    connect(WaylandServer::instance(), &WaylandServer::desktopChanged,
            this, &TreelandRemoteSource::bindShortcutController);
    bindShortcutController();
}

void TreelandRemoteSource::bindShortcutController()
{
    if (m_shortcutController) {
        m_shortcutController->setTriggerTargetProvider({});
        disconnect(m_shortcutController, nullptr, this, nullptr);
    }
    m_shortcutController = WaylandServer::instance()->shortcutController();
    if (!m_shortcutController)
        return;
    connect(m_shortcutController,
            &ShortcutController::shortcutRegistered,
            this,
            &TreelandRemoteSource::onShortcutRegistered);
    connect(m_shortcutController,
            &ShortcutController::shortcutUnregistered,
            this,
            &TreelandRemoteSource::onShortcutUnregistered);
    connect(m_shortcutController,
            &ShortcutController::actionTriggered,
            this,
            &TreelandRemoteSource::onShortcutTriggered);
    connect(m_shortcutController,
            &ShortcutController::actionFinished,
            this,
            &TreelandRemoteSource::onShortcutFinished);
    // Guarded: the controller outlives this source when remoteDebug is toggled,
    // and a provider left installed must not touch a destroyed source.
    const QPointer<TreelandRemoteSource> guardedThis(this);
    m_shortcutController->setTriggerTargetProvider(
        [guardedThis] { return guardedThis ? guardedThis->focusedWindowId() : 0; });
}

void TreelandRemoteSource::onShortcutRegistered(const ShortcutController::Binding &binding)
{
    appendEvent(6, 0, QStringLiteral("shortcut registered: ") + shortcutDetail(binding));
}

void TreelandRemoteSource::onShortcutUnregistered(const QString &name)
{
    appendEvent(7, 0, QStringLiteral("shortcut unregistered: \"%1\"").arg(sanitizedName(name)));
}

void TreelandRemoteSource::onShortcutTriggered(ShortcutAction action,
                                               const QString &name,
                                               bool isGesture,
                                               ShortcutController::KeyFlags keyFlags)
{
    // Gestures have no keyboard-focus target (a swipe while the lockscreen is
    // up would otherwise blame an unrelated window), so they report 0. For keys
    // the target was sampled before the action ran: a workspace/task switch
    // would otherwise report the destination window instead of the origin.
    const qint64 target = isGesture || !m_shortcutController
        ? 0
        : m_shortcutController->lastTriggerTarget();
    const QString trigger = isGesture
        ? QStringLiteral(" (gesture)")
        : QStringLiteral(" [%1]").arg(shortcutFlagsText(keyFlags));
    appendEvent(8,
                target,
                QStringLiteral("shortcut triggered: \"%1\" -> %2%3")
                    .arg(sanitizedName(name),
                         QString::fromUtf8(ShortcutController::actionName(action)),
                         trigger));
}

void TreelandRemoteSource::onShortcutFinished(ShortcutAction action,
                                              const QString &name,
                                              bool isTriggered)
{
    // Only swipe gestures emit actionFinished(); key and hold triggers arrive
    // through actionTriggered(), so there is no double counting.
    if (!isTriggered)
        return;
    appendEvent(8,
                0,
                QStringLiteral("shortcut triggered: \"%1\" -> %2 (gesture)")
                    .arg(sanitizedName(name),
                         QString::fromUtf8(ShortcutController::actionName(action))));
}

void TreelandRemoteSource::stopEventCapture()
{
    if (!m_eventCaptureActive)
        return;
    if (auto *window = WaylandServer::instance() ? WaylandServer::instance()->window() : nullptr)
        window->removeEventFilter(this);
    if (auto *server = WaylandServer::instance())
        disconnect(server, &WaylandServer::desktopChanged,
                   this, &TreelandRemoteSource::bindShortcutController);
    if (m_shortcutController) {
        m_shortcutController->setTriggerTargetProvider({});
        disconnect(m_shortcutController, nullptr, this, nullptr);
        m_shortcutController = nullptr;
    }
    m_eventCaptureActive = false;
    m_events.clear(); // release the ring buffer while idle
}

void TreelandRemoteSource::appendEvent(int type, qint64 target, const QString &detail)
{
    if (!m_eventCaptureActive)
        return;
    DebugEvent e;
    e.setSeq(m_nextEventSeq++);
    e.setType(type);
    e.setTarget(target);
    e.setDetail(detail);
    e.setTimestampMs(static_cast<quint64>(QDateTime::currentMSecsSinceEpoch()));
    m_events.append(e);
    if (m_events.size() > MAX_EVENTS)
        m_events.removeFirst();
}

bool TreelandRemoteSource::eventFilter(QObject *watched, QEvent *event)
{
    Q_UNUSED(watched)
    // The filter is installed only while a treeland-debug client is actively
    // polling getEvents(). The target surface is read from the seat's current
    // focus, so on a focus transition it may reflect the previous event —
    // acceptable for a debug stream.
    auto *seat = WaylandServer::instance() ? WaylandServer::instance()->seat() : nullptr;
    switch (event->type()) {
    case QEvent::MouseMove: {
        auto *me = static_cast<QMouseEvent *>(event);
        appendEvent(1, surfaceId(seat ? seat->pointerFocusSurface() : nullptr),
                    QStringLiteral("motion %1,%2").arg(me->position().x()).arg(me->position().y()));
        break;
    }
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease: {
        auto *me = static_cast<QMouseEvent *>(event);
        appendEvent(2, surfaceId(seat ? seat->pointerFocusSurface() : nullptr),
                    QStringLiteral("button %1 %2 @%3,%4")
                        .arg(me->button())
                        .arg(event->type() == QEvent::MouseButtonPress ? "press" : "release")
                        .arg(me->position().x()).arg(me->position().y()));
        break;
    }
    case QEvent::KeyPress:
    case QEvent::KeyRelease: {
        auto *ke = static_cast<QKeyEvent *>(event);
        appendEvent(3, surfaceId(seat ? seat->keyboardFocusSurface() : nullptr),
                    QStringLiteral("key %1 %2")
                        .arg(ke->key())
                        .arg(event->type() == QEvent::KeyPress ? "press" : "release"));
        break;
    }
    default:
        break;
    }
    return false; // never consume — only observe
}
