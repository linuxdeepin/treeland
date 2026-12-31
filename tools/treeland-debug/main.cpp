// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointF>
#include <QProcessEnvironment>
#include <QLocalSocket>
#include <QProcess>
#include <QRemoteObjectNode>
#include <QRemoteObjectReplica>
#include <QUuid>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <csignal>
#include <fcntl.h>
#include <iterator>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <utility>

#include "debughelpers.h"

#include "debugsession.h"
#include "debugswitch.h"
#include "shellline.h"
#include <QSaveFile>
#ifdef TREELAND_DEBUG_LISTEN
#include "debugserver.h"
#endif

#include "terminationsignals.h"
#include "treelanddebugsocket.h"

#include "rep_treeland_windowtree_replica.h"

namespace {

// Ctrl+C has to end the process even when SIGINT arrived ignored: an ignored
// disposition survives execve, so a launcher that ignores it (the pkexec
// re-exec below, a background job, some terminals) would leave a stalled
// connect phase uninterruptible -- the tool never looked at SIGINT before the
// shell ran.  Take the signal over at startup instead of trusting what we
// inherited, and terminate the way the default disposition would.
void terminateOnSigint(int)
{
    struct sigaction sa {};
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    ::sigaction(SIGINT, &sa, nullptr);
    ::raise(SIGINT);
}

void ownSigintDisposition()
{
    struct sigaction sa {};
    sa.sa_handler = &terminateOnSigint;
    sigemptyset(&sa.sa_mask);
    ::sigaction(SIGINT, &sa, nullptr);
}

// Verbosity of this client's own stderr diagnostics; --log-level selects it.
// Info (the default) already hides the discovery noise, so a run says only what
// the user asked for plus where the data came from.
LogLevel g_logLevel = LogLevel::Info;

bool logEnabled(LogLevel level)
{
    return static_cast<int>(level) <= static_cast<int>(g_logLevel);
}

int fail(const QString &message)
{
    QTextStream(stderr) << "treeland-debug: " << message << Qt::endl;
    return EXIT_FAILURE;
}

void printJson(const QJsonDocument &document)
{
    QTextStream(stdout) << QString::fromUtf8(document.toJson(QJsonDocument::Indented));
}

// Every human-readable view follows the x11 tools' conventions, so fingers used
// to xwininfo/xprop/xdotool read them the same way:
//
//  * lists (windows, clients, top, shortcuts) are a header row plus exactly one
//    line per object -- no continuation lines; geometry is "WxH+X+Y";
//  * one object's detail (`window`, `idle`) is "Key: value" lines with the keys
//    padded, one field per line (xwininfo);
//  * nested structure (`tree`, `scene`) keeps tree branches;
//  * machine output is always --json (and the same JSON the HTTP API returns).

// Pads a field key so the values of a `Key: value` block line up.
QString fieldLine(const QString &key, const QString &value)
{
    return QStringLiteral("  %1 %2\n").arg((key + QLatin1Char(':')).leftJustified(21), value);
}

QString yesNo(bool value)
{
    return value ? QStringLiteral("yes") : QStringLiteral("no");
}

// Outputs a window is drawn on, for the one-line views; '+' marks the output
// driving its frame callbacks, which those views' own '*' (active window)
// must not be confused with.
QString windowOutputsLabel(const WindowInfo &window)
{
    return outputsLabel(window.outputs(), window.framePacingOutput(), window.output());
}

// Column widths shared by every window table's header and rows, so the two
// cannot drift apart; kGap is the separator between two columns and is part of
// each cell's padded width, so header and rows only ever add widths.  The
// `shortcuts` widths below are already whole column widths, separator included.
constexpr int kGap = 2;
constexpr int kIdWidth = 16;
constexpr int kTypeWidth = 13;
constexpr int kAppIdWidth = 22;
constexpr int kStateWidth = 10;
constexpr int kActiveWidth = 6;
constexpr int kMinWidth = 5;
constexpr int kOutputWidth = 16;
constexpr int kGeometryWidth = 18;

// `top`'s per-interval frame delta column, right-aligned because it is a number.
constexpr int kFramesWidth = 7;

// `shortcuts` columns.
constexpr int kShortcutNameWidth = 28;
constexpr int kShortcutTriggerWidth = 24;
constexpr int kShortcutActionWidth = 28;

void printWindowHeader(QTextStream &out, const QString &indent)
{
    // Same widths (separator included) as printWindowRows(), so the columns
    // cannot drift apart.
    out << indent << QStringLiteral("ID").leftJustified(kIdWidth)
        << QStringLiteral("TYPE").leftJustified(kTypeWidth + kGap)
        << QStringLiteral("APP-ID").leftJustified(kAppIdWidth + kGap)
        << QStringLiteral("STATE").leftJustified(kStateWidth + kGap)
        << QStringLiteral("ACTIVE").leftJustified(kActiveWidth + kGap)
        << QStringLiteral("MIN").leftJustified(kMinWidth + kGap)
        << QStringLiteral("OUTPUT").leftJustified(kOutputWidth + kGap)
        << QStringLiteral("GEOMETRY").leftJustified(kGeometryWidth + kGap)
        << "TITLE\n";
}

// One line per window, nothing else: a list stays greppable. Everything else
// about a window (regions, SSD rects, workspace, z) lives in `window <id>`.
void printWindowRows(QTextStream &out, const QList<WindowInfo> &windows, const QString &indent)
{
    for (const auto &window : windows) {
        out << indent
            << QString::number(window.id()).leftJustified(kIdWidth)
            << shellTypeName(window.type()).leftJustified(kTypeWidth + kGap)
            << window.appId().leftJustified(kAppIdWidth + kGap)
            << stateName(window.state()).leftJustified(kStateWidth + kGap)
            << yesNo(window.active()).leftJustified(kActiveWidth + kGap)
            << yesNo(window.minimized()).leftJustified(kMinWidth + kGap)
            << windowOutputsLabel(window).leftJustified(kOutputWidth + kGap)
            << formatGeometry(window.geometry()).leftJustified(kGeometryWidth + kGap)
            << window.title() << '\n';
    }
}

void printWindowsTable(const QList<WindowInfo> &windows)
{
    QTextStream out(stdout);
    printWindowHeader(out, QString());
    printWindowRows(out, windows, QString());
    // Last, so the table itself stays a contiguous block that head/tail cut
    // cleanly; the legend explains the two shorthands it uses.
    out << QStringLiteral("  (TYPE = shell surface type; '+' in OUTPUT marks the frame-pacing "
                          "output;\n   GEOMETRY is WxH+X+Y; `treeland-debug window <id>` shows one "
                          "window in full)\n");
}

// xwininfo-style detail view of a single window: `Key: value` lines, one field
// per line. Empty fields are omitted rather than printed blank.
void printWindowDetail(const WindowInfo &w)
{
    QTextStream out(stdout);
    out << QStringLiteral("Window id: %1%2\n")
               .arg(w.id())
               .arg(w.title().isEmpty() ? QString()
                                        : QStringLiteral(" \"%1\"").arg(w.title()));
    out << fieldLine(QStringLiteral("App ID"),
                     w.appId().isEmpty() ? QStringLiteral("(none)") : w.appId());
    out << fieldLine(QStringLiteral("Shell type"), shellTypeName(w.type()));
    if (!w.layerName().isEmpty())
        out << fieldLine(QStringLiteral("Layer"),
                         QStringLiteral("%1 (%2)  Z: %3")
                             .arg(w.layerName())
                             .arg(w.layer())
                             .arg(w.z()));
    else
        out << fieldLine(QStringLiteral("Layer"),
                         QStringLiteral("%1  Z: %2").arg(w.layer()).arg(w.z()));
    if (!w.session().isEmpty())
        out << fieldLine(QStringLiteral("Session"), w.session());
    out << fieldLine(QStringLiteral("Workspace"), QString::number(w.workspace()));
    out << fieldLine(QStringLiteral("State"), stateName(w.state()));
    out << fieldLine(QStringLiteral("Visible"), yesNo(w.visible()));
    out << fieldLine(QStringLiteral("Active"), yesNo(w.active()));
    out << fieldLine(QStringLiteral("Minimized"), yesNo(w.minimized()));
    out << fieldLine(QStringLiteral("Output"),
                     w.output().isEmpty() ? QStringLiteral("(none)") : w.output());
    // Every output, unmarked: "Frame pacing" is a field of its own here, so the
    // tables' '+' legend does not apply.
    out << fieldLine(QStringLiteral("Outputs"),
                     w.outputs().isEmpty() ? QStringLiteral("(none)")
                                           : w.outputs().join(QLatin1Char(',')));
    out << fieldLine(QStringLiteral("Frame pacing"),
                     w.framePacingOutput().isEmpty() ? QStringLiteral("(none)")
                                                     : w.framePacingOutput());
    out << fieldLine(QStringLiteral("Geometry"), formatGeometry(w.geometry()));
    out << fieldLine(QStringLiteral("Position"),
                     QStringLiteral("%1,%2").arg(w.position().x()).arg(w.position().y()));
    if (!w.boundingRect().isEmpty())
        out << fieldLine(QStringLiteral("Bounding rect"), formatGeometry(w.boundingRect()));
    if (!w.titlebarGeometry().isEmpty())
        out << fieldLine(QStringLiteral("Titlebar"), formatGeometry(w.titlebarGeometry()));
    if (!w.iconGeometry().isEmpty())
        out << fieldLine(QStringLiteral("Icon"), formatGeometry(w.iconGeometry()));
    out << fieldLine(QStringLiteral("Frames"), QString::number(w.frames()));
    if (!w.damage().isEmpty())
        out << fieldLine(QStringLiteral("Damage"), formatGeometry(w.damage()));
    out << fieldLine(QStringLiteral("Input region"), formatRegion(w.inputRegion()));
    out << fieldLine(QStringLiteral("Opaque region"), formatRegion(w.opaqueRegion()));
    // Why the window is on no output at all -- the question this view exists
    // for. Empty means "nothing recorded", so those lines are omitted.
    if (!w.lastLeaveOutput().isEmpty()) {
        out << fieldLine(QStringLiteral("Last leave"),
                         QStringLiteral("%1 (enabled: %2, emptied outputs: %3)")
                             .arg(w.lastLeaveOutput(), yesNo(w.lastLeaveOutputEnabled()),
                                  yesNo(w.lastLeaveEmptiedOutputs())));
    }
    if (!w.lastOutputsUpdateReason().isEmpty()) {
        out << fieldLine(QStringLiteral("Last outputs update"),
                         QStringLiteral("%1 (enabled: %2/%3, computed: %4, automatic: %5)")
                             .arg(w.lastOutputsUpdateReason())
                             .arg(w.lastOutputsUpdateEnabled())
                             .arg(w.lastOutputsUpdateTotal())
                             .arg(w.lastOutputsUpdateComputed())
                             .arg(yesNo(w.lastOutputsUpdateAutomatic())));
    }
    // Last line, like xwininfo: a single token to copy into a bug report.
    out << "-geometry " << formatGeometry(w.geometry()) << Qt::endl;
}

void printClientsTable(const QList<ClientInfo> &clients)
{
    QTextStream out(stdout);
    if (clients.isEmpty())
        out << "No connected clients.\n";
    for (const auto &client : clients) {
        out << QStringLiteral("client 0x%1  pid=%2%3  windows=%4\n")
                   .arg(client.id(), 0, 16)
                   .arg(client.pid())
                   .arg(client.appId().isEmpty() ? QString()
                                                 : QStringLiteral("  appId=%1").arg(client.appId()))
                   .arg(client.windows().size());
        out << QStringLiteral("  exe: %1\n")
                   .arg(client.executable().isEmpty() ? QStringLiteral("(unknown)")
                                                      : client.executable());
        if (!client.command().isEmpty())
            out << QStringLiteral("  cmd: %1\n").arg(client.command());
        printWindowHeader(out, QStringLiteral("  "));
        printWindowRows(out, client.windows(), QStringLiteral("  "));
        out << '\n';
    }
}

// `idle` is a `Key: value` block like `window`, followed by one line per
// inhibitor (the list part), so it follows the same two conventions.
void printIdle(const IdleInfo &info)
{
    QTextStream out(stdout);
    const auto inhibitors = info.inhibitors();

    out << fieldLine(QStringLiteral("Idle"),
                     QStringLiteral("%1 since last input").arg(formatDuration(info.idleMs())));
    out << fieldLine(QStringLiteral("Inhibited"), yesNo(info.inhibited()));
    out << fieldLine(QStringLiteral("Screensaver"), yesNo(info.screensaverInhibited()));
    out << fieldLine(QStringLiteral("Inhibitors"), QString::number(inhibitors.size()));

    if (inhibitors.isEmpty())
        return;

    for (const auto &inhibitor : inhibitors) {
        out << "  [" << inhibitor.kind() << "]"
            << " pid=" << inhibitor.pid()
            << " appId=" << (inhibitor.appId().isEmpty() ? QStringLiteral("(unknown)") : inhibitor.appId());
        if (inhibitor.surfaceId() != 0)
            out << " window=" << inhibitor.surfaceId();
        if (!inhibitor.title().isEmpty())
            out << " \"" << inhibitor.title() << "\"";
        if (!inhibitor.appName().isEmpty())
            out << " app=\"" << inhibitor.appName() << "\"";
        if (!inhibitor.reason().isEmpty())
            out << " reason=\"" << inhibitor.reason() << "\"";
        out << " active=" << (inhibitor.active() ? "yes" : "no")
            << " held=" << formatDuration(inhibitor.heldMs());
        if (!inhibitor.executable().isEmpty())
            out << " exe=" << inhibitor.executable();
        out << "\n";
    }
}

QString shortcutFlagsText(quint32 flags)
{
    QStringList parts;
    if (flags & 0x1) parts << QStringLiteral("press");
    if (flags & 0x2) parts << QStringLiteral("release");
    if (flags & 0x4) parts << QStringLiteral("repeat");
    if (parts.isEmpty()) parts << QStringLiteral("none");
    return parts.join('|');
}

void printShortcutsTable(const QList<ShortcutInfo> &shortcuts)
{
    QTextStream out(stdout);
    if (shortcuts.isEmpty()) {
        out << "No shortcuts registered.\n";
        return;
    }
    // A list, so it starts with a header row like the window tables.
    out << QStringLiteral("NAME").leftJustified(kShortcutNameWidth)
        << QStringLiteral("TRIGGER").leftJustified(kShortcutTriggerWidth)
        << QStringLiteral("ACTION").leftJustified(kShortcutActionWidth)
        << "FLAGS\n";
    for (const auto &shortcut : shortcuts) {
        QString binding;
        switch (shortcut.type()) {
        case 0: // key
            binding = shortcut.key();
            break;
        case 1: // swipe
            binding = QStringLiteral("swipe %1-finger %2")
                          .arg(shortcut.fingers())
                          .arg(shortcut.direction());
            break;
        default: // hold
            binding = QStringLiteral("hold %1-finger").arg(shortcut.fingers());
            break;
        }
        out << shortcut.name().leftJustified(kShortcutNameWidth)
            << binding.leftJustified(kShortcutTriggerWidth)
            << shortcut.action().leftJustified(kShortcutActionWidth)
            // Flags are a key-binding concept; a gesture row leaves the column
            // empty rather than inventing one.
            << (shortcut.type() == 0 ? shortcutFlagsText(shortcut.flags()) : QString()) << '\n';
    }
}

// One window of the layout tree: the same fields as a table row, plus the
// active marker, laid out after the tree's branch characters.
QString treeWindowLine(const WindowInfo &w)
{
    // Wider than the table's STATE column: the tree marks a minimized window
    // with a suffix instead of a column of its own.
    constexpr int kTreeStateWidth = 14;
    return QStringLiteral("%1%2  %3  %4  %5  %6  [%7]%8")
        .arg(w.active() ? QStringLiteral("* ") : QStringLiteral("  "),
             QString::number(w.id()).leftJustified(kIdWidth),
             shellTypeName(w.type()).leftJustified(kTypeWidth),
             w.appId().leftJustified(kAppIdWidth),
             (stateName(w.state()) + (w.minimized() ? QStringLiteral("+Min") : QString()))
                 .leftJustified(kTreeStateWidth),
             formatGeometry(w.geometry()).leftJustified(kGeometryWidth),
             windowOutputsLabel(w),
             w.title().isEmpty() ? QString() : QStringLiteral("  ") + w.title());
}

void printTree(const TreelandInfo &info, const QList<RootUiItemInfo> &rootUiItems = {})
{
    QTextStream out(stdout);
    out << "Mode: " << info.currentMode() << "\n";
    out << "  (per window: active id type app-id state geometry [outputs] title)\n";
    const auto layers = info.layers();
    for (int li = 0; li < layers.size(); ++li) {
        const auto &layer = layers[li];
        const QString branch = (li == layers.size() - 1) ? QStringLiteral("└─ ") : QStringLiteral("├─ ");
        out << branch << "Layer: " << layer.name() << " (" << layer.layer() << ")\n";
        // Print standalone windows on this layer (not in any workspace).
        bool hasWorkspaces = !layer.workspaces().isEmpty();
        if (hasWorkspaces) {
            const auto workspaces = layer.workspaces();
            for (int wi = 0; wi < workspaces.size(); ++wi) {
                const auto &ws = workspaces[wi];
                const QString wsBranch = (li == layers.size() - 1) ? QStringLiteral("   ") : QStringLiteral("│  ");
                const QString wsConn = (wi == workspaces.size() - 1) ? QStringLiteral("└─ ") : QStringLiteral("├─ ");
                out << wsBranch << wsConn << "Workspace " << ws.id()
                    << (ws.isActive() ? " (active)" : "") << "\n";
                const auto windows = ws.windows();
                if (windows.isEmpty()) {
                    out << wsBranch << "   └─  (no windows)\n";
                } else {
                    for (int i = 0; i < windows.size(); ++i) {
                        const QString conn = (i == windows.size() - 1) ? QStringLiteral("└─ ") : QStringLiteral("├─ ");
                        out << wsBranch << "   " << conn << treeWindowLine(windows[i]) << "\n";
                    }
                }
            }
        }
        // Print standalone windows on this layer (no workspace grouping).
        const auto windows = layer.windows();
        for (int i = 0; i < windows.size(); ++i) {
            const QString branch2 = (li == layers.size() - 1) ? QStringLiteral("   ") : QStringLiteral("│  ");
            const QString conn = (i == windows.size() - 1) ? QStringLiteral("└─ ") : QStringLiteral("├─ ");
            out << branch2 << conn << treeWindowLine(windows[i]) << "\n";
        }
    }
    if (!rootUiItems.isEmpty()) {
        out << "Root UI:\n";
        for (int i = 0; i < rootUiItems.size(); ++i) {
            const auto &item = rootUiItems[i];
            const QString conn = (i == rootUiItems.size() - 1) ? QStringLiteral("└─ ") : QStringLiteral("├─ ");
            out << "  " << conn
                << formatRootUiItemLine(RootUiItemFields {
                       .role = item.role(),
                       .layerName = item.layerName(),
                       .layer = item.layer(),
                       .subOffset = item.subOffset(),
                       .z = item.z(),
                       .dynamic = item.dynamic(),
                       .anchorNote = item.anchorNote(),
                       .visible = item.visible(),
                       .geometry = item.geometry(),
                       .tag = item.tag(),
                   })
                << "\n";
        }
    }
}

// Emit a terminal inline image preview using the kitty graphics or iTerm2 OSC
// 1337 protocol. force=true always emits (best-effort iTerm2 fallback for
// unknown terminals); force=false only emits when the terminal is detected.
bool previewImage(const QByteArray &data, bool force)
{
    if (data.isEmpty())
        return false;

    const QByteArray b64 = data.toBase64();
    QTextStream out(stdout);

    const QByteArray term = qgetenv("TERM");
    const QByteArray prog = qgetenv("TERM_PROGRAM");
    const bool isKitty = term.contains("kitty");
    const bool isItermStyle = prog == "iTerm.app" || prog == "WezTerm"
        || prog == "ghostty" || prog == "konsole" || force;

    if (isKitty) {
        // kitty graphics protocol — chunked transmission.
        // ponytail: 4K chunk size; single-chunk is fine for most screenshots.
        const int chunkSize = 4096;
        for (int offset = 0; offset < b64.size(); offset += chunkSize) {
            const QByteArray chunk = b64.mid(offset, chunkSize);
            const bool first = (offset == 0);
            const bool last = (offset + chunkSize >= b64.size());
            if (first)
                out << QStringLiteral("\033_Ga=T,f=100,m=%1;").arg(last ? 0 : 1);
            else
                out << QStringLiteral("\033_Gm=%1;").arg(last ? 0 : 1);
            out << QString::fromLatin1(chunk) << QStringLiteral("\033\\");
        }
        out << "\n";
        return true;
    }

    if (isItermStyle) {
        // iTerm2 inline image protocol (OSC 1337).
        out << QStringLiteral("\033]1337;File=inline=1;preserveAspectRatio=1:")
            << QString::fromLatin1(b64) << "\a\n";
        return true;
    }

    return false;
}

QString helpText()
{
    return QStringLiteral(
        "Usage: treeland-debug [global-options] <command> [args]\n"
        "\n"
        "An adb-style inspector and controller for the Treeland compositor. Runs in\n"
        "one-shot (non-shell) mode by default; use the `shell` command for an\n"
        "interactive REPL.\n"
        "\n"
        "Global options:\n"
        "  --url <url>          Remote object host URL (default: $TREELAND_DEBUG_SOCKET,\n"
        "                       else the build-specific socket found by probing)\n"        "  --name <name>        Remote object name (default: WindowTree)\n"
        "  --timeout-ms <n>     Request timeout in milliseconds (default: 30000)\n"
        "  --connect-timeout-ms <n>\n"
        "                       How long to wait for the compositor on startup, in\n"
        "                       milliseconds (default: 25000)\n"
        "  --json               Emit machine-readable JSON for every inspection command\n"
        "                       (the same JSON the `listen` API returns)\n"
        "  --preview            Force inline image preview in terminal (auto-detected by default)\n"
        "  --no-preview         Disable inline image preview\n"
        "  --no-escalate        Do not attempt polkit privilege escalation; report the\n"
        "                       requirement instead (scripts, CI)\n"
        "  --tui                Ask polkit for the password on this terminal instead of\n"
        "                       through the desktop agent (the default in a tty or ssh\n"
        "                       session)\n"
        "  --gui                Ask polkit through the desktop agent (the default in a\n"
        "                       wayland or x11 session)\n"
        "  --log-level <level>  Verbosity of this client's own stderr diagnostics:\n"
        "                       error, warning, info (default) or debug.  Only info\n"
        "                       and debug differ today; debug also names the socket\n"
        "                       a fallback connection came from\n"
        "\n"
        "Output conventions (the same as the x11 tools, in one command):\n"
        "  lists are a header row plus one line per window; geometry is WxH+X+Y as in\n"
        "  `xwininfo -geometry`/`xdotool getwindowgeometry`; `window <id>` is a\n"
        "  `Key: value` block like `xwininfo -id`; --json (and the `listen` API) is\n"
        "  the machine-readable form of the same data.\n"
        "\n"
        "Inspection:\n"
        "  tree                       Print the complete window tree (human-readable, use --json for JSON)\n"
        "  cursor                     Print the cursor position, xdotool-style (x:N y:N window:N,\n"
        "                             window 0 = none under the cursor)\n"
        "  windows                    List all toplevel windows, with their shell type\n"
        "  window <id|appId>          Show one window in full (regions, SSD rects, frames, ...)\n"
        "  clients                    List connected Wayland clients and their windows\n"
        "  idle                       Show the idle state (time since last input) and who holds idle off\n"
        "  shortcuts                  List registered key shortcuts and gestures\n"
        "  top [interval-ms]          Live, top-like refreshing view (default 1000ms)\n"
        "  events [interval-ms]      Real-time input event stream (default 50ms)\n"
        "  watch <id> [interval-ms]  Monitor a window's changes (default 250ms)\n"
        "  scene [id] [item]         Dump the QtQuick scene tree (a window id, or the whole scene);\n"
        "                             with item (objectName or 0/2/1 child index path), print its properties\n"
        "Window control (target by numeric id or appId):\n"
        "  activate <id>              Activate (focus) a window\n"
        "  close <id>                 Close a window\n"
        "  minimize <id>              Minimize a window\n"
        "  maximize <id>              Toggle maximized state\n"
        "  fullscreen <id>            Toggle fullscreen state\n"
        "  move <id> <x> <y>          Move a window to (x, y)\n"
        "  resize <id> <w> <h>        Resize a window to (w, h)\n"
        "  workspace <id> <ws-id>     Move a window to a workspace\n"
        "\n"
        "Input / event injection:\n"
        "  move-cursor <x> <y>        Move the cursor to (x, y)\n"
        "  event motion <x> <y>       Move the cursor to (x, y)\n"
        "  event button <btn> [act]   Send a pointer button; btn = left|right|middle|<code>,\n"
        "                             act = press|release|click (default click)\n"
        "  event scroll <steps>       Scroll vertically (positive up, negative down)\n"
        "  event key <key> [act]      Send a keyboard event; key = name|<code>,\n"
        "                             name = Qt::Key enum (Escape, Return, Space, ...),\n"
        "                             act = press|release|tap (default tap)\n"
        "\n"
        "Image capture:\n"
        "  screenshot output [name] [file]   Grab an output's last committed primary buffer\n"
        "                                    (name optional, primary by default)\n"
        "  screenshot output [name] [file] --layer #<id>\n"
        "                                    Grab one output layer's own buffer; the id is the\n"
        "                                    scene item the layer hangs on, as the scene dump\n"
        "                                    prints it\n"
        "  screenshot output [name] [file] --compose\n"
        "                                    Composite every layer onto the primary buffer first\n"
        "  screenshot window <id> [file]     Grab a single window\n"
        "Damage diagnostics:\n"
        "  damage highlight on|off     Toggle the compositor's damage-region overlay\n"
        "  damage highlight color <c>  Solid fill = content (flush) damage; default red\n"
        "  damage highlight outline-color <c>  Hollow outline = GPU redraw (render) damage;\n"
        "                                      default blue (#aarrggbb, #rrggbb or a name)\n"
        "  damage highlight fade <ms>  How long a damage rectangle stays visible (default 500)\n"
        "  damage tracking on|off      Enable/disable damage tracking for this session\n"
        "  damage record <output> <dir> Save each committed output frame as PNG plus per-frame damage JSON\n"
        "                             Stop with Ctrl+C; existing non-empty directories are refused\n"
        "  damage stop                Stop an active recorder (also auto-stops if its client disappears)\n"
        "  buffernodes <dir> [win] [item]  Dump each backdrop blitter's cached texture (PNG) plus\n"
        "                             the framebuffer region it copied (nodes.jsonl), written after\n"
        "                             the next rendered frame; [win] and [item] scope it to one\n"
        "                             window and one scene item (as in `scene`)\n"
        "\n"
        "Compositor logging (the running process only, nothing is persisted):\n"
        "  log                        Show the rules treeland-debug applied to the\n"
        "                             compositor, and the compositor's startup rules\n"
        "  log <category> <level>     Hold one category at a level: debug, info, warning\n"
        "                             or error, e.g. `log treeland.input debug`. The\n"
        "                             name matches exactly; use `treeland.input.*` for a\n"
        "                             whole subtree. Other categories keep their rules\n"
        "  log <rule>                 Apply one Qt rule to its category, e.g.\n"
        "                             `log treeland.input.debug=false`. Other categories\n"
        "                             keep their rules\n"
        "  log <rules>                Apply a whole rule set, e.g.\n"
        "                             'treeland.*.debug=true;treeland.input.debug=true'.\n"
        "                             Any ';'-separated or multi-argument list, and any\n"
        "                             rule with a '*', replaces the rules in effect; a\n"
        "                             rule the compositor cannot read fails the call\n"
        "                             instead of being dropped\n"
        "  log reset                  Drop the rules and go back to the compositor's\n"
        "                             startup rules (QT_LOGGING_RULES, QT_LOGGING_CONF)\n"
        "  log show <category>        Stream log messages of a category in real time,\n"
        "                             temporarily enabling it at debug level if needed.\n"
        "                             Ctrl+C restores the original logging rules and exits.\n"
        "                             e.g. `log show treeland.input`\n"
        "\n"
#ifdef TREELAND_DEBUG_LISTEN
        "Server:\n"
        "  listen [--port <port>] [--host <addr>]   Start HTTP/WebSocket server (default 0.0.0.0:8080)\n"
        "                             Most CLI capabilities are available as JSON over HTTP,\n"
        "                             WebSocket and MCP; screenshots return raw PNG bytes.\n"
        "                             Damage frame recording is CLI-only.\n"
        "                             `debug` writes without escalating: a switch that needs\n"
        "                             root is reported as an error instead of prompting.\n"
        "\n"
#endif
        "Access:\n"
        "  no-auth                    Ask the compositor to let any local user connect for\n"
        "                             30 minutes (needs the connection this command arrives\n"
        "                             on, and in a release build that is root alone); every later\n"
        "                             call extends the window, an idle half hour closes it.\n"
        "                             Where that root prompt appears follows --tui/--gui.\n"
        "\n"
        "Session control (one-shot only):\n"
        "  unlock                       Clear the Treeland lock state without authentication\n"
        "  login <user> --password-stdin  Log in as a user with the selected session\n"
        "  unlock is an explicit debug bypass; it does not contact DDM/PAM.\n"
        "  Anyone with socket access can unlock; a `no-auth` window grants it to every local user.\n"
        "  Login passwords come from one piped or redirected stdin line, never an argument.\n"
        "  Login exit 0 means DDM accepted the asynchronous request, not that it succeeded.\n"
        "\n"
        "Switch (no connection needed):\n"
        "  debug [on|off|status]      Read or write treeland's `remoteDebug` switch\n"
        "                             (default: status). The switch belongs to the user\n"
        "                             treeland runs as, so writing it escalates via polkit\n"
        "                             when that is not you. Takes effect immediately;\n"
        "                             a debug-build compositor ignores it and is always on.\n"
        "\n"
        "Interactive:\n"
        "  shell                      Start an interactive REPL (shell mode)\n"
        "                             All commands above (including top/events/watch)\n"
        "                             work inside the REPL; Ctrl+C interrupts a live\n"
        "                             view and returns to the prompt. Tab completes a\n"
        "                             command and its fixed words (event, screenshot,\n"
        "                             damage, debug, log, listen, login), Up/Down recall\n"
        "                             earlier lines, and Ctrl+C discards the line.\n"
        "  help                       Show this help\n"
        "\n"
        "Backward compatibility: `--tree` and `--cursor` are accepted as aliases for\n"
        "the `tree` and `cursor` commands.\n");
}

// Re-executes this program as root through @p pkexec, forwarding the original
// arguments so the elevated copy runs the same command.  A terminal prompt first
// registers pkttyagent for our own pid: polkit prefers an agent bound to the
// exact subject over the session-wide desktop agent, so the password is asked
// for in this terminal even while a desktop agent is running.
int escalateThroughPkexec(const QString &pkexec, const QStringList &selfArgs,
                          PolkitPrompt prompt)
{
    // Only the escalation paths end up here, so --no-escalate, help and listen
    // keep working without a terminal.
    if (prompt == PolkitPrompt::NoTerminal)
        return fail(QStringLiteral("a polkit prompt needs a terminal here, but there is none; "
                                   "use --gui, or run it from a terminal (ssh -t for a "
                                   "remote shell)"));

    QProcess agent;
    if (prompt == PolkitPrompt::Terminal) {
        const QString ttyAgent = QStandardPaths::findExecutable(QStringLiteral("pkttyagent"));
        if (ttyAgent.isEmpty())
            return fail(QStringLiteral("the terminal polkit prompt needs pkttyagent, but it was "
                                       "not found — install polkit or use --gui"));
        // stdin is forwarded so the agent inherits our terminal; its stdout
        // stays a pipe because --notify-fd closes it once polkitd knows the agent.
        agent.setInputChannelMode(QProcess::ForwardedInputChannel);
        agent.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        agent.start(ttyAgent,
                    { QStringLiteral("--notify-fd=1"), QStringLiteral("-p"),
                      QString::number(::getpid()) });
        // Waiting for that EOF keeps pkexec from racing ahead and handing the
        // challenge to a desktop agent already registered for the session.
        QEventLoop registered;
        QTimer::singleShot(3000, &registered, &QEventLoop::quit);
        QObject::connect(&agent, &QProcess::readChannelFinished, &registered,
                         &QEventLoop::quit);
        registered.exec();
        if (agent.state() == QProcess::NotRunning)
            return fail(QStringLiteral("the terminal polkit prompt is unavailable here; "
                                       "use --gui"));
    }

    QStringList pkArgs;
    pkArgs << QCoreApplication::applicationFilePath() << selfArgs;
    const int rc = QProcess::execute(pkexec, pkArgs);

    if (agent.state() != QProcess::NotRunning) {
        agent.terminate();
        agent.waitForFinished(1000);
    }
    return rc;
}

// `debug [on|off|status]`: the only command that does not go through the debug
// socket, because it is what makes a socket exist at all.  The switch is a
// per-user DConfig key that treeland reads for its own user, so the uid of the
// running compositor decides which key matters, and another user's key can only
// be written as root.  The key access itself lives in debugswitch.cpp, shared
// with the `listen` HTTP API.
int runDebugSwitch(const QStringList &args, const QStringList &selfArgs, bool noEscalate,
                   PolkitPrompt prompt)
{
    const QString action = args.isEmpty() ? QStringLiteral("status") : args.first().toLower();
    const bool on = action == QLatin1String("on") || action == QLatin1String("true");
    const bool off = action == QLatin1String("off") || action == QLatin1String("false");
    if ((!on && !off && action != QLatin1String("status")) || args.size() > 1)
        return fail(QStringLiteral("usage: treeland-debug debug [on|off|status]"));

    uid_t uid = ::geteuid();
    QString error;
    if (!treelandDebugTargetUid(&uid, &error))
        return fail(error);

    const uid_t self = ::geteuid();
    // DConfig keeps app-scoped keys per user.  The check is the daemon's own uid
    // comparison (the system bus policy lets every local caller through): a plain
    // user only reaches its own keys, while root may name the target with `-u`,
    // so another user's key needs root.
    if (uid != self && self != 0) {
        if (noEscalate) {
            return fail(QStringLiteral("the compositor runs as %1 (uid %2), so its switch can "
                                       "only be written as that user or as root; remove "
                                       "--no-escalate to escalate via polkit")
                            .arg(treelandUserName(uid))
                            .arg(uid));
        }
        const QString pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
        if (pkexec.isEmpty()) {
            return fail(QStringLiteral("root privileges are required to write the switch of %1 "
                                       "(uid %2), but pkexec was not found — install polkit")
                            .arg(treelandUserName(uid))
                            .arg(uid));
        }
        return escalateThroughPkexec(pkexec, selfArgs, prompt);
    }

    bool enabled = false;
    const int want = on ? 1 : (off ? 0 : -1);
    if (!treelandRemoteDebugSwitch(uid, want, &enabled, &error))
        return fail(error);

    if (on)
        QTextStream(stdout) << "remoteDebug is on; treeland publishes its debug socket now\n";
    else if (off)
        QTextStream(stdout) << "remoteDebug is off; treeland drops its debug socket now\n";
    else
        QTextStream(stdout) << "remoteDebug is " << (enabled ? "on" : "off") << " (uid " << uid
                            << ")\n";
    if (treelandCompositorUids().isEmpty())
        QTextStream(stderr) << "treeland-debug: no treeland is running; the switch takes effect "
                               "when it starts\n";
    return EXIT_SUCCESS;
}

#ifndef TREELAND_DEBUG_DEV_BUILD
// The switch is off by default, so a release user's first run finds no socket at
// all -- a case where a polkit prompt only asks for a password that cannot help.
// Returns a hint when the switch of the compositor this caller would target reads
// back as off, and nothing when it is on or unreadable (another user's key needs
// root, which the escalation then provides).
QString remoteDebugOffHint()
{
    uid_t uid = ::geteuid();
    QString error;
    if (!treelandDebugTargetUid(&uid, &error))
        return {};
    if (uid != ::geteuid() && ::geteuid() != 0)
        return {};
    bool enabled = false;
    if (!treelandRemoteDebugSwitch(uid, -1, &enabled, &error))
        return {};
    if (enabled)
        return {};
    return QStringLiteral("treeland's `remoteDebug` switch is off, so it publishes no debug "
                          "socket; turn it on with `treeland-debug debug on`");
}
#endif

} // namespace

// Executes a single one-shot command. Returns a process exit code.
static int runCommand(Session &session, int timeoutMs, bool json, int previewOpt,
                      const QString &command, const QStringList &args);

// `top` runs its own event loop.
static int runTop(Session &session, int timeoutMs, int intervalMs);

// `events` streams the compositor's real-time event stream.
static int runEvents(Session &session, int timeoutMs, int intervalMs);

// `watch` monitors a single window's changes.
static int runWatch(Session &session, int timeoutMs, qint64 id, int intervalMs);
static int runDamageRecord(Session &session, int timeoutMs,
                           const QString &outputName, const QString &directory);
// `log show <category>` streams compositor log messages of a category.
static int runLogShow(Session &session, int timeoutMs, const QString &category);
// `shell` reads commands from stdin.
static int runShell(Session &session, int timeoutMs, bool json, int previewOpt,
                    const QString &connectedUrl, const QStringList &candidateUrls);
// Dispatches the live/refreshing commands (top, events, watch). Returns true
// if @p command was recognized and run (in which case *rc holds the exit
// code); returns false otherwise.
static bool dispatchLiveCommand(Session &session, int timeoutMs,
                                const QString &command, const QStringList &commandArgs,
                                int *rc);

// One socket's answer to "who is behind this name", asked before any wording is
// chosen: a live listener accepts at once, a socket left behind by a crashed
// instance refuses, and a release instance rejects a non-root caller with EACCES
// because its socket is mode 0000.
struct SocketProbe
{
    QString path;
    bool accepted = false;
    QLocalSocket::LocalSocketError error = QLocalSocket::UnknownSocketError;
    QString errorString;

    bool inaccessible() const { return error == QLocalSocket::SocketAccessError; }

    // Only these two say the file outlived its listener.  A timeout or an unknown
    // failure can belong to a live process, so it is never offered for removal.
    bool leftover() const
    {
        return error == QLocalSocket::ConnectionRefusedError
            || error == QLocalSocket::ServerNotFoundError;
    }
};

SocketProbe probeSocket(const QString &path)
{
    SocketProbe probe;
    probe.path = path;
    QLocalSocket socket;
    socket.connectToServer(path);
    probe.accepted = socket.waitForConnected(1000);
    probe.error = socket.error();
    probe.errorString = socket.errorString();
    return probe;
}

// The part of the diagnosis that is the same whichever socket is explained: what
// the other sockets of that group are, each in the terms that let the reader act.
static void printSocketNotes(const QStringList &leftover, const QStringList &inaccessible,
                             const QStringList &unanswered)
{
    if (!leftover.isEmpty())
        QTextStream(stderr) << "treeland-debug: note that nothing listens on "
                            << leftover.join(QStringLiteral(", "))
                            << "; those files can be removed\n";
    if (!inaccessible.isEmpty())
        QTextStream(stderr) << "treeland-debug: note that "
                            << inaccessible.join(QStringLiteral(", "))
                            << " is a release instance, whose socket only root may connect to; "
                               "`treeland-debug no-auth`, run as root, opens it to every user "
                               "for 30 minutes\n";
    if (!unanswered.isEmpty())
        QTextStream(stderr) << "treeland-debug: note that " << unanswered.join(QStringLiteral(", "))
                            << " did not answer the probe; it may be a live but unresponsive "
                               "process, so it is not reported as removable\n";
}

static QStringList clientSocketDirs()
{
#ifdef TREELAND_DEBUG_DEV_BUILD
    if (::geteuid() == 0 && qEnvironmentVariableIsEmpty("TREELAND_DEBUG_DIR"))
        return treelandDebugSocketDirs(treelandCompositorUids());
#endif
    return treelandDebugSocketDirs();
}

#ifndef TREELAND_DEBUG_DEV_BUILD
// Without root, a release socket that is switched off is not merely "slower to
// answer": it is mode 0000 inside a directory we may not traverse, so
// `geteuid() != 0` can neither stat() it nor connect to it -- a probe on it just
// burns the whole --connect-timeout-ms (25 s by default) before the password
// prompt that would make it reachable.  Keep only the candidates our own credentials can
// reach.  The mode is a sufficient test because the only socket modes here are
// 0000 (root only) and 0666 (open to every user, either the no-auth window or a
// debug build) -- see treelandDebugSetSocketAccess().
// Only a release build can be restricted, so only a release build calls this;
// the definition is guarded too because the presets build with -Werror.
static QStringList reachableWithoutRoot(const QStringList &urls)
{
    QStringList reachable;
    for (const QString &url : urls) {
        const QString path = treelandDebugSocketPathForUrl(url);
        struct stat st {};
        if (!path.isEmpty() && ::stat(QFile::encodeName(path).constData(), &st) == 0
            && (st.st_mode & S_IWOTH)) {
            reachable << url;
        }
    }
    return reachable;
}
#endif

// Explains the failures a bare "failed to connect" cannot tell apart. It inspects
// the socket filesystem after the attempt, so the wording stays a hint about the
// state now, never a claim about what the attempt hit.
//
// Every candidate was already tried, so the socket explained is the one that is
// listening when there is one: a stale file on an earlier candidate must not hide
// the instance that answered, and an instance that only asks for root is still
// more useful to report than a stale file.
static void explainConnectFailure(const QStringList &candidateUrls,
                                  const QStringList &attemptedUrls)
{
    struct Published
    {
        QString url;
        QStringList paths;
    };

    // Compare the socket files behind the URLs that were actually probed, since a
    // bare name and its absolute path are the same socket.  Candidates skipped as
    // absent do not count: a socket that appeared after the filter was applied was
    // never tried, so pointing at it is still new advice.
    QStringList attemptedPaths;
    for (const QString &url : attemptedUrls) {
        const QString path = treelandDebugSocketPathForUrl(url);
        if (!path.isEmpty())
            attemptedPaths << path;
    }

    QList<Published> published;
    QString occupiedNonSocket;
    for (const QString &candidate : candidateUrls) {
        const QStringList paths = treelandDebugPublishedSocketPaths(candidate);
        if (!paths.isEmpty()) {
            published.append({ candidate, paths });
        } else if (occupiedNonSocket.isEmpty()) {
            const QString base = treelandDebugSocketPathForUrl(candidate);
            if (!base.isEmpty() && QFileInfo::exists(base))
                occupiedNonSocket = base;
        }
    }

    if (published.isEmpty()) {
        QTextStream(stderr) << "treeland-debug: treeland published no debug socket in "
                            << clientSocketDirs().join(QStringLiteral(" or "))
                            << "; is it running, and is its "
                               "`remoteDebug` switch on? `treeland-debug debug on` turns it "
                               "on, escalating to root when the compositor runs as another "
                               "user\n";
        if (!occupiedNonSocket.isEmpty())
            QTextStream(stderr) << "treeland-debug: note that " << occupiedNonSocket
                                << " exists but is not a socket; something else owns that "
                                   "name, so the compositor would have published a "
                                   "`-<N>` suffix instead\n";
        return;
    }

    QList<QList<SocketProbe>> groups;
    for (const Published &group : std::as_const(published)) {
        QList<SocketProbe> probes;
        for (const QString &path : group.paths)
            probes << probeSocket(path);
        groups << probes;
    }

    // Explain the group that answers; failing that, one that names a root-only
    // instance, which is the actionable answer; only then the first, which is left
    // with stale or unanswered files.
    int chosen = -1;
    for (int i = 0; i < groups.size() && chosen < 0; ++i) {
        for (const SocketProbe &probe : groups.at(i)) {
            if (probe.accepted) {
                chosen = i;
                break;
            }
        }
    }
    for (int i = 0; i < groups.size() && chosen < 0; ++i) {
        for (const SocketProbe &probe : groups.at(i)) {
            if (probe.inaccessible()) {
                chosen = i;
                break;
            }
        }
    }
    if (chosen < 0)
        chosen = 0;

    const QString publishedUrl = published.at(chosen).url;
    const QList<SocketProbe> probes = groups.at(chosen);
    QStringList live;
    QStringList leftover;
    QStringList inaccessible;
    QStringList unanswered;
    for (const SocketProbe &probe : probes) {
        if (probe.accepted)
            live << probe.path;
        else if (probe.inaccessible())
            inaccessible << probe.path;
        else if (probe.leftover())
            leftover << probe.path;
        else
            unanswered << probe.path;
    }

    if (live.size() > 1) {
        QTextStream(stderr) << "treeland-debug: more than one instance answers for "
                            << publishedUrl << ": " << live.join(QStringLiteral(", "))
                            << "; point at the one you mean with `--url local:<one of those "
                               "paths>`\n";
        printSocketNotes(leftover, inaccessible, unanswered);
        return;
    }

    if (live.isEmpty()) {
        QTextStream(stderr) << "treeland-debug: ";
        if (probes.size() == 1) {
            QTextStream(stderr) << probes.first().path << " exists but the connection failed: "
                                << (probes.first().errorString.isEmpty()
                                        ? QStringLiteral("no answer")
                                        : probes.first().errorString);
        } else {
            QStringList paths;
            for (const SocketProbe &probe : probes)
                paths << probe.path;
            QTextStream(stderr) << paths.join(QStringLiteral(", ")) << " are published for "
                                << publishedUrl << " but none of them answers";
        }
        QTextStream(stderr) << "\n";
        printSocketNotes(leftover, inaccessible, unanswered);
        return;
    }

    // Exactly one socket answers. Keep that connection: SO_PEERCRED is read off
    // it, so the message can name the process instead of guessing.
    const QString path = live.first();
    QLocalSocket peer;
    peer.connectToServer(path);
    if (!peer.waitForConnected(1000)) {
        // Answered a moment ago and is gone now; nothing useful left to say.
        QTextStream(stderr) << "treeland-debug: " << path
                            << " stopped answering while this report was written\n";
        return;
    }

    const QString owner = treelandDebugSocketPeerText(peer);
    // The candidates are absolute paths, so the hint must be one too: a bare name
    // would be resolved under QDir::tempPath() instead.
    const QString answeringUrl = QStringLiteral("local:") + path;
    QTextStream(stderr) << "treeland-debug: " << path
                        << " accepts connections but no `WindowTree` source answered"
                        << (owner.isEmpty() ? QString()
                                            : QStringLiteral(" (the listener is %1)").arg(owner))
                        << ". A socket file left behind by a crashed instance refuses "
                           "connections instead, so a live process holds this one and "
                           "either does not serve this build's `WindowTree` at all "
                           "(another program, or a treeland build that never published a "
                           "source), or serves a `WindowTree` whose signature differs from "
                           "this client's -- `Signature mismatch for "
                           "WindowTreeRemoteReplica` above means the compositor and this "
                           "client were built from different revisions";
    if (attemptedPaths.contains(path)) {
        // This run already probed that socket, so suggesting --url for it would just
        // repeat the same failure with even less explanation.
        QTextStream(stderr) << "; this run already tried that address, so the source is what "
                               "is wrong, not the name: restart that process with this build, or "
                               "stop it so this build publishes its own\n";
    } else {
        QTextStream(stderr) << "; an instance published after this run started: "
                            << "`--url " << answeringUrl << "`\n";
    }
    printSocketNotes(leftover, inaccessible, unanswered);
}

// Names the socket the data came from, so a pasted output says whose it is.
// A one-shot run prints it when it is done, and the shell prints it on entry
// like a login banner (a REPL has no end of output).  It goes to stderr, which
// keeps piped and --json stdout parseable; the "(fallback from ...)" detail is
// client-side discovery noise and stays a --log-level debug message.
void printSourceNotice(const QString &connectedUrl, const QStringList &candidateUrls, bool login)
{
    QTextStream out(stderr);
    out << "treeland-debug: " << (login ? "logged in to " : "connected to ") << connectedUrl;
    if (logEnabled(LogLevel::Debug) && !candidateUrls.isEmpty()
        && connectedUrl != candidateUrls.first()) {
        out << " (fallback from " << candidateUrls.first() << ")";
    }
    out << Qt::endl;
}

int main(int argc, char *argv[])
{
    ownSigintDisposition();
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("treeland-debug"));
    QCoreApplication::setApplicationVersion(QStringLiteral("1.0"));

    // URL resolution: an explicit --url is used verbatim with no implicit
    // processing.  When --url is absent, a debug build prefers the debug
    // socket and falls back to the release socket; a release build uses the
    // release socket directly.  See treelandDebugCandidateSocketUrls().
    QString url;
    bool urlExplicit = false;
    QString name = QStringLiteral("WindowTree");
    int timeoutMs = 30000;
    bool timeoutOk = true;
    int connectTimeoutMs = 25000;
    bool connectTimeoutOk = true;
    bool json = false;
    bool previewOpt = 0; // 0=auto-detect, 1=force on, 2=force off
    bool compatTree = false;
    bool compatCursor = false;
    bool noEscalate = false;
    bool forceTui = false;
    bool forceGui = false;
    bool logLevelOk = true;
    QStringList rest;

    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromUtf8(argv[i]);
        const auto next = [&]() -> QString {
            if (i + 1 < argc)
                return QString::fromUtf8(argv[++i]);
            return {};
        };
        if (arg == QLatin1String("--url")) {
            url = next();
            urlExplicit = true;
        } else if (arg.startsWith(QLatin1String("--url="))) {
            url = arg.mid(6);
            urlExplicit = true;
        } else if (arg == QLatin1String("--name"))
            name = next();
        else if (arg.startsWith(QLatin1String("--name=")))
            name = arg.mid(7);
        else if (arg == QLatin1String("--timeout-ms")) {
            bool ok = false;
            timeoutMs = next().toInt(&ok);
            if (!ok)
                timeoutOk = false;
        } else if (arg.startsWith(QLatin1String("--timeout-ms="))) {
            bool ok = false;
            timeoutMs = arg.mid(13).toInt(&ok);
            if (!ok)
                timeoutOk = false;
        } else if (arg == QLatin1String("--connect-timeout-ms")) {
            bool ok = false;
            connectTimeoutMs = next().toInt(&ok);
            if (!ok)
                connectTimeoutOk = false;
        } else if (arg.startsWith(QLatin1String("--connect-timeout-ms="))) {
            bool ok = false;
            connectTimeoutMs = arg.mid(21).toInt(&ok);
            if (!ok)
                connectTimeoutOk = false;
        }
        else if (arg == QLatin1String("--preview"))
            previewOpt = 1;
        else if (arg == QLatin1String("--no-preview"))
            previewOpt = 2;
        else if (arg == QLatin1String("--json"))
            json = true;
        else if (arg == QLatin1String("--no-escalate"))
            noEscalate = true;
        else if (arg == QLatin1String("--tui"))
            forceTui = true;
        else if (arg == QLatin1String("--gui"))
            forceGui = true;
        else if (arg == QLatin1String("--log-level")) {
            bool ok = false;
            g_logLevel = parseLogLevel(next(), &ok);
            if (!ok)
                logLevelOk = false;
        } else if (arg.startsWith(QLatin1String("--log-level="))) {
            bool ok = false;
            g_logLevel = parseLogLevel(arg.mid(12), &ok);
            if (!ok)
                logLevelOk = false;
        }
        else if (arg == QLatin1String("--tree"))
            compatTree = true;
        else if (arg == QLatin1String("--cursor"))
            compatCursor = true;
        else if (arg == QLatin1String("-h") || arg == QLatin1String("--help")) {
            QTextStream(stdout) << helpText();
            return EXIT_SUCCESS;
        } else if (arg == QLatin1String("-v") || arg == QLatin1String("--version")) {
            QTextStream(stdout) << QCoreApplication::applicationVersion() << Qt::endl;
            return EXIT_SUCCESS;
        } else {
            rest.append(arg);
        }
    }

    if (!timeoutOk || timeoutMs < 0)
        return fail("--timeout-ms must be a non-negative integer");

    if (!connectTimeoutOk || connectTimeoutMs < 0)
        return fail("--connect-timeout-ms must be a non-negative integer");

    if (!logLevelOk)
        return fail("--log-level must be one of error, warning, info, debug");

    if (urlExplicit && url.isEmpty())
        return fail("--url requires a non-empty value");

    if (forceTui && forceGui)
        return fail("--tui and --gui are mutually exclusive");

    // Where a polkit prompt can reach the caller: a text agent needs a
    // controlling terminal, and a graphical session has its own agent.  The
    // session type comes from logind via pam_systemd, so a VT login counts like
    // an ssh session does.  --tui/--gui override the result.
    bool hasTty = false;
    {
        QFile tty(QStringLiteral("/dev/tty"));
        hasTty = tty.open(QIODevice::ReadWrite);
    }
    const PolkitPrompt prompt = polkitPromptMode(
        forceTui, forceGui, hasTty,
        qEnvironmentVariable("XDG_SESSION_TYPE").toLower(),
        qEnvironmentVariableIsSet("SSH_CONNECTION") || qEnvironmentVariableIsSet("SSH_TTY"));
    QStringList originalArgs;
    for (int i = 1; i < argc; ++i)
        originalArgs.append(QString::fromUtf8(argv[i]));

    // Resolution order: `--url` (already in `url`), then $TREELAND_DEBUG_SOCKET,
    // then the built-in probing below.  The variable is read only when the flag
    // was not given, so a script can override an exported default.
    if (!urlExplicit)
        url = treelandDebugSocketUrlFromEnv();
    const bool urlConfigured = urlExplicit || !url.isEmpty();

    registerNamedMetatypes();

    QString command;
    QStringList commandArgs;
    if (compatTree)
        command = QStringLiteral("tree");
    else if (compatCursor)
        command = QStringLiteral("cursor");
    else if (!rest.isEmpty()) {
        command = rest.takeFirst();
        commandArgs = rest;
    } else {
        command = QStringLiteral("tree");
    }

    if (command == QLatin1String("help")) {
        QTextStream(stdout) << helpText();
        return EXIT_SUCCESS;
    }

    // The switch command runs without the socket -- it is what makes one exist --
    // so it is dispatched before any connection or escalation below.
    if (command == QLatin1String("debug")) {
        return runDebugSwitch(commandArgs, originalArgs, noEscalate, prompt);
    }

#ifndef TREELAND_DEBUG_DEV_BUILD
    // Release builds: the server-side socket is chmod'd to 0000 inside a runtime
    // directory only its owner may enter, so only root can connect -- unless a
    // no-auth window was requested over the protocol, which opens the socket to
    // every local user for 30 call-free minutes.  The connect attempt below
    // therefore comes first: escalating up front would prompt for a password
    // even while that window makes root unnecessary.  A re-executed (root) copy
    // sees geteuid() == 0 and never escalates again.
    const bool mayEscalate = ::geteuid() != 0;
#else
    // Debug builds allow all users unconditionally.
#endif

    // Resolve the URL to connect to.  An explicit --url or $TREELAND_DEBUG_SOCKET
    // is used verbatim; otherwise the build-default candidate list (debug →
    // release fallback in debug builds) is probed, each candidate followed by the
    // instances published under a "<name>-<N>" suffix when another instance
    // holds the base name.
    const QStringList candidateUrls = urlConfigured
        ? QStringList{url}
        : treelandDebugInstanceSocketUrls(treelandDebugCandidateSocketUrls(clientSocketDirs()));

    // Treeland publishes its debug socket whenever its `remoteDebug` master
    // switch is on, so the client never touches DConfig: a missing socket means
    // the switch is off (it is off by default) or treeland is not running, and
    // the hint below points at `treeland-debug debug on`.

#ifdef TREELAND_DEBUG_LISTEN
    if (command == QLatin1String("listen")) {
        const ParseResult parsed = parseCommand(command, commandArgs);
        if (!parsed.ok)
            return fail(parsed.error);
        DebugServer server(candidateUrls, name, timeoutMs, connectTimeoutMs);
        if (!server.listen(parsed.host, parsed.port))
            return fail(QStringLiteral("listen: failed to bind to %1:%2").arg(parsed.host).arg(parsed.port));
        QTextStream(stdout) << "treeland-debug listening on " << parsed.host << ":" << parsed.port << "\n";
        return QCoreApplication::exec();
    }
#endif

    // A local candidate whose socket file is absent cannot connect, so skip it
    // instead of spending a probe timeout on it: with several runtime
    // directories a short --connect-timeout-ms would otherwise be exhausted before a
    // live socket later in the list is reached.  If none exists, keep the full
    // list so the diagnostics below still name every place that was searched.
    const QStringList connectUrls = treelandDebugExistingSocketUrls(candidateUrls);
    // A root-only socket is not worth probing from here (see
    // reachableWithoutRoot()); an empty result falls straight through to the
    // escalation below.
    const QStringList probeUrls =
#ifdef TREELAND_DEBUG_DEV_BUILD
        connectUrls;
#else
        mayEscalate ? reachableWithoutRoot(connectUrls) : connectUrls;
#endif

    Session session;
    QString connectedUrl;
    if (!connectSession(session, probeUrls, name, connectTimeoutMs, &connectedUrl)) {
#ifndef TREELAND_DEBUG_DEV_BUILD
        // Only now, with the socket proven unreachable as ourselves, is a polkit
        // password prompt worth asking for.  --no-escalate never prompts: it
        // reports the root requirement instead.
        if (mayEscalate) {
            if (!urlConfigured && connectUrls.isEmpty()) {
                const QString hint = remoteDebugOffHint();
                if (!hint.isEmpty())
                    return fail(hint);
            }
            if (noEscalate) {
                return fail(QStringLiteral("root privileges required (release build); "
                                            "remove --no-escalate to escalate via polkit"));
            }
            const QString pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
            if (pkexec.isEmpty()) {
                return fail(QStringLiteral("root privileges required (release build), "
                                            "but pkexec was not found — install polkit "
                                            "or run as root"));
            }
            // Re-exec ourselves through pkexec (or the terminal agent it needs),
            // forwarding every original argument so the elevated copy runs the
            // same command.
            return escalateThroughPkexec(pkexec, originalArgs, prompt);
        }
#endif
        if (!urlConfigured)
            explainConnectFailure(candidateUrls, probeUrls);
        return fail(QStringLiteral("failed to connect to remote object node (tried: %1)")
                        .arg(candidateUrls.join(" or ")));
    }

    // The source notice closes every run: a shell prints it on entry instead
    // (see runShell), because a REPL has no end of output.
    if (command == QLatin1String("shell"))
        return runShell(session, timeoutMs, json, previewOpt, connectedUrl, candidateUrls);

    int rc = EXIT_SUCCESS;
    if (!dispatchLiveCommand(session, timeoutMs, command, commandArgs, &rc))
        rc = runCommand(session, timeoutMs, json, previewOpt, command, commandArgs);
    printSourceNotice(connectedUrl, candidateUrls, false);
    return rc;
}

static bool readPasswordFromStdin(QString *password, QString *error)
{
    if (::isatty(STDIN_FILENO)) {
        *error = QStringLiteral("password input must be piped or redirected, not read from a terminal");
        return false;
    }

    QFile input;
    if (!input.open(STDIN_FILENO, QIODevice::ReadOnly, QFileDevice::DontCloseHandle)) {
        *error = QStringLiteral("could not read password from stdin");
        return false;
    }

    QByteArray secret = input.readAll();
    if (secret.endsWith('\n'))
        secret.chop(1);
    if (secret.endsWith('\r'))
        secret.chop(1);
    if (secret.contains('\n') || secret.contains('\r')) {
        secret.fill('\0');
        *error = QStringLiteral("password input must contain exactly one line");
        return false;
    }

    *password = QString::fromUtf8(secret);
    secret.fill('\0');
    return true;
}

static int runCommand(Session &session, int timeoutMs, bool json, int previewOpt,
                      const QString &command, const QStringList &args)
{
    const ParseResult parsed = parseCommand(command, args);
    if (!parsed.ok)
        return fail(parsed.error);

    auto *replica = session.replica;

    switch (parsed.command) {
    case DebugCommand::Tree: {
        TreelandInfo info;
        if (!waitSlot(replica->getTreelandInfo(), timeoutMs, &info))
            return fail("getTreelandInfo() failed");
        QList<RootUiItemInfo> rootUiItems;
        // Omit rootUiItems on RPC failure/timeout (or older compositors) so
        // callers can distinguish failure from an empty list.
        const bool hasRootUi = waitSlot(replica->getRootUiItems(), timeoutMs, &rootUiItems);
        if (json) {
            QJsonObject obj = treelandInfoToJson(info);
            if (hasRootUi)
                obj.insert(QStringLiteral("rootUiItems"), rootUiItemsToJson(rootUiItems));
            printJson(QJsonDocument(obj));
        } else {
            printTree(info, hasRootUi ? rootUiItems : QList<RootUiItemInfo>());
        }
        return EXIT_SUCCESS;
    }
    case DebugCommand::Cursor: {
        const QPointF pos = replica->cursorPosition();
        // 0 means "no window under the cursor", exactly like `xdotool
        // getmouselocation`; an unanswered query leaves it at 0 too rather than
        // hiding the field, so the output shape never changes.
        qint64 cursorWindow = 0;
        waitSlot(replica->windowUnderCursor(), timeoutMs, &cursorWindow);
        if (json) {
            QJsonObject obj = pointToJson(pos);
            obj.insert(QStringLiteral("window"), cursorWindow);
            printJson(QJsonDocument(obj));
            return EXIT_SUCCESS;
        }
        // xdotool getmouselocation layout: the fields are already labelled for
        // whoever is reading, quotes or not.
        QTextStream out(stdout);
        out << "x:" << pos.x() << " y:" << pos.y() << " window:" << cursorWindow << Qt::endl;
        return EXIT_SUCCESS;
    }
    case DebugCommand::Window: {
        WindowInfo window;
        int matches = 0;
        if (!lookupWindow(session, timeoutMs, parsed.target, &window, &matches))
            return fail(QStringLiteral("no window matches '%1'").arg(parsed.target));
        if (matches > 1) {
            QTextStream(stderr) << "treeland-debug: " << matches << " windows match '"
                                << parsed.target << "'; showing id " << window.id() << "\n";
        }
        if (json)
            printJson(QJsonDocument(windowToJson(window)));
        else
            printWindowDetail(window);
        return EXIT_SUCCESS;
    }
    case DebugCommand::Windows: {
        QList<WindowInfo> windows;
        if (!waitSlot(replica->getWindows(), timeoutMs, &windows))
            return fail("getWindows() failed");
        if (json)
            printJson(QJsonDocument(windowsToJson(windows)));
        else
            printWindowsTable(windows);
        return EXIT_SUCCESS;
    }
    case DebugCommand::Clients: {
        QList<ClientInfo> clients;
        if (!waitSlot(replica->getClients(), timeoutMs, &clients))
            return fail("getClients() failed");
        if (json)
            printJson(QJsonDocument(clientsToJson(clients)));
        else
            printClientsTable(clients);
        return EXIT_SUCCESS;
    }
    case DebugCommand::Idle: {
        IdleInfo info;
        if (!waitSlot(replica->getIdleInfo(), timeoutMs, &info))
            return fail("getIdleInfo() failed");
        if (json)
            printJson(QJsonDocument(idleToJson(info)));
        else
            printIdle(info);
        return EXIT_SUCCESS;
    }
    case DebugCommand::Login: {
        QString password;
        QString inputError;
        if (!readPasswordFromStdin(&password, &inputError))
            return fail(inputError);

        bool accepted = false;
        const bool responded =
            waitSlot(replica->requestLogin(parsed.target, password), timeoutMs, &accepted);
        password.fill(QChar{});
        if (!responded)
            return fail("login request failed or timed out");
        if (!accepted)
            return fail("Treeland rejected the login request; the greeter or session may be unavailable");

        if (json) {
            printJson(QJsonDocument(QJsonObject{
                { "requestSubmitted", true },
                { "user", parsed.target },
                { "authenticationIsAsynchronous", true },
            }));
        } else {
            QTextStream(stdout) << "login request submitted to DDM; success is asynchronous\n";
        }
        return EXIT_SUCCESS;
    }
    case DebugCommand::Unlock: {
        bool unlocked = false;
        if (!waitSlot(replica->requestUnlock(), timeoutMs, &unlocked))
            return fail("unlock request failed or timed out");
        if (!unlocked)
            return fail("Treeland refused: not locked, authentication pending, or greeter unavailable");

        if (json) {
            printJson(QJsonDocument(QJsonObject{
                { "unlocked", true },
                { "authenticationBypassed", true },
            }));
        } else {
            QTextStream(stdout) << "Treeland lock state cleared without DDM/PAM authentication\n";
        }
        return EXIT_SUCCESS;
    }
    case DebugCommand::NoAuth: {
        bool result = false;
        if (!waitSlot(replica->requestNoAuth(), timeoutMs, &result))
            return fail("requestNoAuth() failed");
        if (!result) {
            return fail(QStringLiteral("the compositor refused: it can only open a runtime "
                                       "directory of its own, so a session instance keeps "
                                       "requiring root"));
        }
        if (json)
            printJson(QJsonDocument(QJsonObject{ { "noAuth", true } }));
        else
            QTextStream(stdout) << "the debug socket is open to every user for 30 minutes\n";
        return EXIT_SUCCESS;
    }
    case DebugCommand::Shortcuts: {
        QList<ShortcutInfo> shortcuts;
        if (!waitSlot(replica->getShortcuts(), timeoutMs, &shortcuts))
            return fail("getShortcuts() failed");
        if (json)
            printJson(QJsonDocument(shortcutsToJson(shortcuts)));
        else
            printShortcutsTable(shortcuts);
        return EXIT_SUCCESS;
    }
    // ---- runtime logging ----
    case DebugCommand::Log: {
        if (parsed.action != QLatin1String("show")) {
            QString rules = parsed.rules;
            if (parsed.mergeRules) {
                // Incremental form: the compositor owns the rules in effect, so
                // read them back and fold this change into them.
                QString current;
                if (!waitSlot(replica->getLogRules(), timeoutMs, &current))
                    return fail(QStringLiteral("getLogRules() failed"));
                rules = mergeLogRules(current, rules);
            }
            bool result = false;
            if (!waitSlot(replica->setLogRules(rules), timeoutMs, &result))
                return fail(QStringLiteral("setLogRules() failed"));
            if (!result) {
                qWarning().noquote()
                    << "the compositor rejected the rules; each line must read "
                       "category[.type]=true|false (types: debug, info, warning, "
                       "critical); the previous rules are still in effect, run "
                       "`treeland-debug log` to see them";
            }
            QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
            return result ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        QString rules, startupRules;
        if (!waitSlot(replica->getLogRules(), timeoutMs, &rules))
            return fail(QStringLiteral("getLogRules() failed"));
        if (!waitSlot(replica->getStartupLogRules(), timeoutMs, &startupRules))
            return fail(QStringLiteral("getStartupLogRules() failed"));
        if (json) {
            printJson(QJsonDocument(QJsonObject{
                { QStringLiteral("rules"), rules },
                { QStringLiteral("startupRules"), startupRules },
            }));
            return EXIT_SUCCESS;
        }
        QTextStream out(stdout);
        out << fieldLine(QStringLiteral("Rules"),
                         rules.isEmpty() ? QStringLiteral("(startup rules)")
                                         : QString(rules).replace(QLatin1Char('\n'),
                                                                  QStringLiteral("; ")));
        out << fieldLine(QStringLiteral("Startup"),
                         startupRules.isEmpty()
                             ? QStringLiteral("(none; QT_LOGGING_RULES unset)")
                             : startupRules);
        return EXIT_SUCCESS;
    }
    // ---- window control ----
    case DebugCommand::Activate:
    case DebugCommand::Close:
    case DebugCommand::Minimize:
    case DebugCommand::Maximize:
    case DebugCommand::Fullscreen:
    case DebugCommand::Move:
    case DebugCommand::Resize:
    case DebugCommand::Workspace: {
        bool ok = false;
        const qint64 id = resolveTarget(session, timeoutMs, parsed.target, &ok);
        if (!ok)
            return fail(QStringLiteral("no window matches '%1'").arg(parsed.target));

        bool result = false;
        switch (parsed.command) {
        case DebugCommand::Activate:
            if (!waitSlot(replica->activateWindow(id), timeoutMs, &result))
                return fail("activateWindow() failed");
            break;
        case DebugCommand::Close:
            if (!waitSlot(replica->closeWindow(id), timeoutMs, &result))
                return fail("closeWindow() failed");
            break;
        case DebugCommand::Minimize:
            if (!waitSlot(replica->minimizeWindow(id), timeoutMs, &result))
                return fail("minimizeWindow() failed");
            break;
        case DebugCommand::Maximize:
            if (!waitSlot(replica->toggleMaximized(id), timeoutMs, &result))
                return fail("toggleMaximized() failed");
            break;
        case DebugCommand::Fullscreen:
            if (!waitSlot(replica->toggleFullscreen(id), timeoutMs, &result))
                return fail("toggleFullscreen() failed");
            break;
        case DebugCommand::Move:
            if (!waitSlot(replica->moveWindow(id, parsed.x, parsed.y), timeoutMs, &result))
                return fail("moveWindow() failed");
            break;
        case DebugCommand::Resize:
            if (!waitSlot(replica->resizeWindow(id, parsed.width, parsed.height), timeoutMs, &result))
                return fail("resizeWindow() failed");
            break;
        case DebugCommand::Workspace:
            if (!waitSlot(replica->setWindowWorkspace(id, parsed.workspaceId), timeoutMs, &result))
                return fail("setWindowWorkspace() failed");
            break;
        default:
            break;
        }
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    // ---- cursor move ----
    case DebugCommand::MoveCursor: {
        bool result = false;
        if (!waitSlot(replica->moveCursor(QPointF(parsed.dx, parsed.dy)), timeoutMs, &result))
            return fail("moveCursor() failed");
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    // ---- event injection ----
    case DebugCommand::EventMotion: {
        bool result = false;
        if (!waitSlot(replica->moveCursor(QPointF(parsed.dx, parsed.dy)), timeoutMs, &result))
            return fail("moveCursor() failed");
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    case DebugCommand::EventButton: {
        bool result = false;
        const int code = parsed.code;
        const QString act = parsed.action;
        if (act == QLatin1String("press")) {
            if (!waitSlot(replica->sendPointerButton(code, true), timeoutMs, &result))
                return fail("sendPointerButton() failed");
        } else if (act == QLatin1String("release")) {
            if (!waitSlot(replica->sendPointerButton(code, false), timeoutMs, &result))
                return fail("sendPointerButton() failed");
        } else { // click
            bool r1 = false, r2 = false;
            if (!waitSlot(replica->sendPointerButton(code, true), timeoutMs, &r1))
                return fail("sendPointerButton() failed");
            if (!waitSlot(replica->sendPointerButton(code, false), timeoutMs, &r2))
                return fail("sendPointerButton() failed");
            result = r1 && r2;
        }
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    case DebugCommand::EventScroll: {
        bool result = false;
        if (!waitSlot(replica->sendPointerScroll(parsed.steps), timeoutMs, &result))
            return fail("sendPointerScroll() failed");
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    case DebugCommand::EventKey: {
        bool result = false;
        const int code = parsed.code;
        const QString act = parsed.action;
        if (act == QLatin1String("press")) {
            if (!waitSlot(replica->sendKey(code, true), timeoutMs, &result))
                return fail("sendKey() failed");
        } else if (act == QLatin1String("release")) {
            if (!waitSlot(replica->sendKey(code, false), timeoutMs, &result))
                return fail("sendKey() failed");
        } else { // tap
            bool r1 = false, r2 = false;
            auto press = replica->sendKey(code, true);
            auto release = replica->sendKey(code, false);
            const bool pressReplied = waitSlot(press, timeoutMs, &r1);
            if (!pressReplied || !waitSlot(release, timeoutMs, &r2))
                return fail("sendKey() failed");
            result = r1 && r2;
        }
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    // ---- image capture ----
    case DebugCommand::ScreenshotOutput: {
        QByteArray data;
        replica->captureOutput(parsed.outputName, parsed.layerItemId, parsed.compose);
        if (!waitCaptureResult(replica, timeoutMs, &data))
            return fail("captureOutput() failed");
        if (data.isEmpty())
            return fail("captureOutput: no image produced (output not found or grab failed)");
        const QString saved = saveCapture(data, parsed.filePath);
        if (saved.isEmpty())
            return fail("captureOutput: failed to save image");
        QTextStream(stdout) << saved << Qt::endl;
        if (previewOpt != 2)
            previewImage(data, previewOpt == 1);
        return EXIT_SUCCESS;
    }
    case DebugCommand::ScreenshotWindow: {
        bool ok = false;
        const qint64 id = resolveTarget(session, timeoutMs, parsed.target, &ok);
        if (!ok)
            return fail(QStringLiteral("no window matches '%1'").arg(parsed.target));
        QByteArray data;
        replica->captureWindow(id);
        if (!waitCaptureResult(replica, timeoutMs, &data))
            return fail("captureWindow() failed");
        if (data.isEmpty())
            return fail("captureWindow: no image produced (window not found, has no scene item, or grab failed)");
        const QString saved = saveCapture(data, parsed.filePath);
        if (saved.isEmpty())
            return fail("captureWindow: failed to save image");
        QTextStream(stdout) << saved << Qt::endl;
        if (previewOpt != 2)
            previewImage(data, previewOpt == 1);
        return EXIT_SUCCESS;
    }
    case DebugCommand::DamageHighlight: {
        const bool enabled = parsed.action == QLatin1String("on");
        bool result = false;
        if (!waitSlot(replica->setDamageHighlight(enabled), timeoutMs, &result))
            return fail("setDamageHighlight() failed");
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    case DebugCommand::DamageHighlightColor: {
        bool result = false;
        if (!waitSlot(replica->setDamageHighlightColor(parsed.color), timeoutMs, &result))
            return fail("setDamageHighlightColor() failed");
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    case DebugCommand::DamageHighlightOutlineColor: {
        bool result = false;
        if (!waitSlot(replica->setDamageHighlightOutlineColor(parsed.color), timeoutMs, &result))
            return fail("setDamageHighlightOutlineColor() failed");
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    case DebugCommand::DamageHighlightFadeMs: {
        bool result = false;
        if (!waitSlot(replica->setDamageHighlightFadeMs(parsed.fadeMs), timeoutMs, &result))
            return fail("setDamageHighlightFadeMs() failed");
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    case DebugCommand::DamageTracking: {
        const bool enabled = parsed.action == QLatin1String("on");
        bool result = false;
        if (!waitSlot(replica->setDamageTrackingEnabled(enabled), timeoutMs, &result))
            return fail("setDamageTrackingEnabled() failed");
        QTextStream(stdout) << (result ? "ok" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    case DebugCommand::BufferNodes: {
        qint64 id = 0;
        if (!parsed.target.isEmpty()) {
            bool ok = false;
            id = resolveTarget(session, timeoutMs, parsed.target, &ok);
            if (!ok)
                return fail(QStringLiteral("no window matches '%1'").arg(parsed.target));
        }
        bool result = false;
        if (!waitSlot(replica->dumpBufferNodes(parsed.filePath, id, parsed.item),
                      timeoutMs, &result))
            return fail("dumpBufferNodes() failed");
        if (!result)
            return fail("dumpBufferNodes: request rejected (window or item not found)");
        QTextStream(stdout) << "dumped into " << parsed.filePath
                            << " after the next frame" << Qt::endl;
        return EXIT_SUCCESS;
    }
    case DebugCommand::DamageStop: {
        bool result = false;
        if (!waitSlot(replica->stopDamageRecording(), timeoutMs, &result))
            return fail("stopDamageRecording() failed");
        QTextStream(stdout) << (result ? "damage recording stopped" : "failed") << Qt::endl;
        return result ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    case DebugCommand::Scene: {
        qint64 id = 0;
        if (!parsed.target.isEmpty()) {
            bool ok = false;
            id = resolveTarget(session, timeoutMs, parsed.target, &ok);
            if (!ok)
                return fail(QStringLiteral("no window matches '%1'").arg(parsed.target));
        }
        QString tree;
        if (!waitSlot(replica->getSceneTree(id, parsed.item), timeoutMs, &tree))
            return fail("getSceneTree() failed");
        if (json)
            printJson(QJsonDocument(QJsonObject{{"sceneTree", tree}}));
        else
            QTextStream(stdout) << tree;
        return EXIT_SUCCESS;
    }
    default:
        return fail(QStringLiteral("unknown command '%1' (try --help)").arg(command));
    }
}

static int runTop(Session &session, int timeoutMs, int intervalMs)
{
    QTextStream out(stdout);
    out << "treeland-debug top — refreshing every " << intervalMs << "ms (Ctrl+C to quit)\n";
    out.flush();
    // Keep previous frames to compute per-interval deltas for sorting.
    QHash<qint64, qint64> prevFrames;

    int rc = EXIT_SUCCESS;
    QObject context;
    QTimer timer;
    timer.setInterval(intervalMs);

    auto refresh = [&]() {
        // Fetch current status.
        QList<ClientInfo> clients;
        if (!waitSlot(session.replica->getClients(), timeoutMs, &clients)) {
            if (!g_debugInterrupted) {
                QTextStream(stderr) << "treeland-debug: getClients() failed\n";
                rc = EXIT_FAILURE;
            }
            QCoreApplication::quit();
            return;
        }
        qint64 focusId = 0, cursorId = 0;
        waitSlot(session.replica->focusedWindowId(), timeoutMs, &focusId);
        waitSlot(session.replica->windowUnderCursor(), timeoutMs, &cursorId);
        IdleInfo idle;
        const bool haveIdle = waitSlot(session.replica->getIdleInfo(), timeoutMs, &idle);

        // Collect all windows with their frame deltas.
        struct WinRow {
            qint64 id; QString appId; QString title; QString shellType; int state;
            QRectF geo; bool minimized;
            qint64 frames; QRectF damage;
            int64_t framesDelta;
        };
        QList<WinRow> rows;
        for (const auto &cl : clients) {
            for (const auto &w : cl.windows()) {
                WinRow r;
                r.id = w.id(); r.appId = w.appId(); r.title = w.title();
                r.shellType = shellTypeName(w.type());
                r.state = w.state(); r.minimized = w.minimized();
                r.geo = w.geometry(); r.frames = w.frames(); r.damage = w.damage();
                const auto prev = prevFrames.value(w.id());
                r.framesDelta = (prev > 0) ? (w.frames() - prev) : 0;
                rows.append(r);
            }
        }
        // Update prevFrames for next cycle.
        for (const auto &r : std::as_const(rows))
            prevFrames[r.id] = r.frames;

        // Sort by framesDelta descending (most active first).
        std::sort(rows.begin(), rows.end(),
                  [](const WinRow &a, const WinRow &b) { return a.framesDelta > b.framesDelta; });

        // Clear and print.
        out << QStringLiteral("\033[2J\033[H");
        out << "treeland-debug top — "
            << QDateTime::currentDateTime().toString(Qt::ISODate)
            << "  (clients: " << clients.size() << "  windows: " << rows.size() << ")\n";
        if (haveIdle) {
            int active = 0;
            for (const auto &source : idle.inhibitors())
                active += source.active() ? 1 : 0;
            out << "  idle: " << formatDuration(idle.idleMs())
                << "  inhibited: " << (idle.inhibited() ? "yes" : "no")
                << "  sources: " << idle.inhibitors().size() << " (" << active << " active)\n";
        }
        out << "  " << QStringLiteral("ID").leftJustified(kIdWidth)
            << QStringLiteral("TYPE").leftJustified(kTypeWidth + kGap)
            << QStringLiteral("APP-ID").leftJustified(kAppIdWidth + kGap)
            << QStringLiteral("STATE").leftJustified(kStateWidth + kGap)
            << QStringLiteral("MIN").leftJustified(kMinWidth + kGap)
            << QStringLiteral("FRAMES").rightJustified(kFramesWidth)
            << QStringLiteral("  ")
            << QStringLiteral("GEOMETRY").leftJustified(kGeometryWidth + kGap)
            << "MARKER\n";
        for (const auto &r : rows) {
            QString marker;
            if (r.id == focusId) marker = QStringLiteral("F (focus)");
            else if (r.id == cursorId) marker = QStringLiteral("C (under cursor)");
            else marker = QStringLiteral(" ");
            // A numeric column, so it is right-aligned and the separator has to
            // follow it rather than be part of its width.
            out << QStringLiteral("  %1%2%3%4%5%6  %7  %8\n")
                .arg(QString::number(r.id).leftJustified(kIdWidth),
                     r.shellType.leftJustified(kTypeWidth + kGap),
                     r.appId.leftJustified(kAppIdWidth + kGap),
                     stateName(r.state).leftJustified(kStateWidth + kGap),
                     (r.minimized ? QStringLiteral("yes") : QStringLiteral("no"))
                         .leftJustified(kMinWidth + kGap),
                     QString::number(r.framesDelta).rightJustified(kFramesWidth),
                     formatGeometry(r.geo).leftJustified(kGeometryWidth),
                     marker);
        }
        out.flush();
    };

    QObject::connect(&timer, &QTimer::timeout, &context, refresh);
    refresh();
    timer.start();

    QCoreApplication::exec();
    return rc;
}
static int runDamageRecord(Session &session, int timeoutMs,
                           const QString &outputName, const QString &directory)
{
    QDir outputDir(directory);
    if (outputDir.exists()
        && !outputDir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()) {
        return fail(QStringLiteral("damage record: refusing to overwrite non-empty directory '%1'")
                        .arg(directory));
    }
    if (!QDir().mkpath(directory))
        return fail(QStringLiteral("damage record: cannot create directory '%1'").arg(directory));

    QObject context;
    quint64 framesSaved = 0;
    bool writeFailed = false;
    QObject::connect(session.replica, &WindowTreeRemoteReplica::damageFrame, &context,
                     [&](const QString &, quint64 sequence, const QByteArray &png,
                         const QByteArray &metadata) {
        const QString stem = QStringLiteral("frame-%1").arg(
            QString::number(sequence).rightJustified(8, QLatin1Char('0')));
        const auto save = [&](const QString &name, const QByteArray &bytes) {
            QSaveFile file(outputDir.filePath(name));
            if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()
                || !file.commit()) {
                writeFailed = true;
                QTextStream(stderr) << "treeland-debug: damage record: failed to write "
                                    << file.fileName() << Qt::endl;
                QCoreApplication::quit();
                return false;
            }
            return true;
        };
        if (!png.isEmpty() && !save(stem + QStringLiteral(".png"), png))
            return;
        if (!save(stem + QStringLiteral(".json"), metadata))
            return;
        ++framesSaved;
    });

    bool started = false;
    if (!waitSlot(session.replica->startDamageRecording(outputName), timeoutMs, &started))
        return fail("startDamageRecording() failed");
    if (!started)
        return fail(QStringLiteral("damage record: output '%1' not found").arg(outputName));

    SigIntInterrupt interrupt;
    if (!interrupt.install()) {
        bool stopped = false;
        waitSlot(session.replica->stopDamageRecording(), timeoutMs, &stopped);
        return fail("damage record: cannot install Ctrl+C handler");
    }
    QTimer keepAlive;
    QObject::connect(&keepAlive, &QTimer::timeout, &context,
                     [replica = session.replica] { replica->keepDamageRecordingAlive(); });
    keepAlive.start(1000);
    // Another client may stop the recording (or the idle timeout may fire).
    // Leave instead of waiting for frames that will never arrive; the final
    // stop below is a no-op in that case.
    QObject::connect(session.replica, &WindowTreeRemoteReplica::damageRecordingStopped,
                     &context, [&keepAlive](const QString &) {
                         keepAlive.stop();
                         QCoreApplication::quit();
                     });
    QTextStream(stdout) << "Recording committed frames from " << outputName << " to "
                        << outputDir.absolutePath() << " (Ctrl+C to stop)" << Qt::endl;
    QCoreApplication::exec();
    keepAlive.stop();
    // The signal that stopped the loop must not abort the stop RPC below:
    // waitSlot() treats g_debugInterrupted as "user wants out now".
    g_debugInterrupted = 0;

    bool stopped = false;
    if (!waitSlot(session.replica->stopDamageRecording(), timeoutMs, &stopped) || !stopped)
        return fail("stopDamageRecording() failed");
    QTextStream(stdout) << "Saved " << framesSaved << " frames in "
                        << outputDir.absolutePath() << Qt::endl;
    return writeFailed ? EXIT_FAILURE : EXIT_SUCCESS;
}

static bool dispatchLiveCommand(Session &session, int timeoutMs,
                                const QString &command, const QStringList &commandArgs,
                                int *rc)
{
    const ParseResult parsed = parseCommand(command, commandArgs);

    // Only the live commands (top/events/watch/log show) are handled here;
    // everything else falls through to runCommand(). `log show <category>`
    // streams until Ctrl+C and must restore logging rules on exit.
    const bool isLogStream = parsed.command == DebugCommand::Log
                             && parsed.action == QLatin1String("stream");
    if (parsed.command != DebugCommand::Top && parsed.command != DebugCommand::Events
        && parsed.command != DebugCommand::Watch
        && parsed.command != DebugCommand::DamageRecord && !isLogStream) {
        return false;
    }

    if (!parsed.ok) {
        *rc = fail(parsed.error);
        return true;
    }

    switch (parsed.command) {
    case DebugCommand::Top:
        *rc = runTop(session, timeoutMs, parsed.intervalMs);
        return true;
    case DebugCommand::Events:
        *rc = runEvents(session, timeoutMs, parsed.intervalMs);
        return true;
    case DebugCommand::Watch: {
        bool ok = false;
        const qint64 id = resolveTarget(session, timeoutMs, parsed.target, &ok);
        if (!ok) {
            *rc = fail(QStringLiteral("no window matches '%1'").arg(parsed.target));
            return true;
        }
        *rc = runWatch(session, timeoutMs, id, parsed.intervalMs);
        return true;
    }
    case DebugCommand::DamageRecord:
        *rc = runDamageRecord(session, timeoutMs, parsed.outputName, parsed.filePath);
        return true;
    case DebugCommand::Log:
        *rc = runLogShow(session, timeoutMs, parsed.target);
        return true;
    default:
        return false;
    }
}

static int runShell(Session &session, int timeoutMs, bool json, int previewOpt,
                    const QString &connectedUrl, const QStringList &candidateUrls)
{
    QTextStream out(stdout);
    out << "treeland-debug shell — type 'help' for commands, 'exit' to quit\n"
        << "Tab completes a command, ↑/↓ recall what was typed\n";
    out.flush();
    // Like an ssh login banner: say up front which socket this session reads, so
    // nobody mistakes another instance's windows for their own.
    printSourceNotice(connectedUrl, candidateUrls, true);

    // A pipe cannot deliver a Tab before the line ends, so only a terminal gets
    // the line editor; a script keeps reading plain lines from stdin.
    const bool interactive = ::isatty(STDIN_FILENO) && ::isatty(STDOUT_FILENO);
    ShellLineEditor editor;
    QTextStream in(stdin);
    while (true) {
        // The prompt is written straight to the terminal by the line editor, so
        // anything buffered here (help text, the live-view newline, the debug
        // hint) has to reach stdout first or it would show up after the prompt.
        out.flush();
        QString line;
        if (interactive) {
            if (!editor.readLine(QStringLiteral("treeland> "), &line))
                break;
        } else {
            out << "treeland> ";
            out.flush();
            line = in.readLine();
            if (line.isNull()) // EOF
                break;
        }
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;
        if (trimmed == QLatin1String("exit") || trimmed == QLatin1String("quit"))
            break;
        if (trimmed == QLatin1String("help")) {
            out << helpText();
            continue;
        }

        QStringList parts = trimmed.split(' ', Qt::SkipEmptyParts);
        if (parts.isEmpty())
            continue;

        const QString command = parts.takeFirst();
        // Live commands (top/events/watch) run their own event loop. Install a
        // SIGINT guard so Ctrl+C interrupts the live view and returns to the
        // REPL instead of killing the process. For non-live commands the guard
        // is installed only briefly (dispatchLiveCommand returns immediately).
        {
            SigIntInterrupt guard;
            guard.install();
            int liveRc = 0;
            if (dispatchLiveCommand(session, timeoutMs, command, parts, &liveRc)) {
                out << "\n"; // newline after the interrupted live view
                continue;
            }
        }
        if (command == QLatin1String("login") || command == QLatin1String("unlock")) {
            out << command << ": password-stdin is supported only by one-shot commands\n";
            continue;
        }
        if (command == QLatin1String("debug")) {
            // The switch is per user and may need polkit, which this REPL cannot
            // forward an escalation through: it is a pre-connection command.
            out << "debug: run `treeland-debug debug on|off|status` as a one-shot command\n";
            continue;
        }
        runCommand(session, timeoutMs, json, previewOpt, command, parts);
    }
    return EXIT_SUCCESS;
}

// Event types reported by WindowTreeRemote::getEvents(); see
// src/modules/resource/treelandwindowtree.rep.
static QString debugEventTypeName(int type)
{
    switch (type) {
    case 1: return QStringLiteral("motion");
    case 2: return QStringLiteral("button");
    case 3: return QStringLiteral("key");
    case 4: return QStringLiteral("focus");
    case 5: return QStringLiteral("cursor-window");
    case 6: return QStringLiteral("shortcut-registered");
    case 7: return QStringLiteral("shortcut-unregistered");
    case 8: return QStringLiteral("shortcut-triggered");
    default: return QStringLiteral("event-%1").arg(type);
    }
}

static int runEvents(Session &session, int timeoutMs, int intervalMs)
{
    QTextStream out(stdout);
    out << "treeland-debug events — streaming every " << intervalMs << "ms (Ctrl+C to quit)\n\n";
    out.flush();

    int rc = EXIT_SUCCESS;
    quint64 lastSeq = 0;
    QObject context;
    QTimer timer;
    timer.setInterval(intervalMs);

    auto refresh = [&]() {
        QList<DebugEvent> events;
        if (!waitSlot(session.replica->getEvents(lastSeq), timeoutMs, &events)) {
            if (!g_debugInterrupted) {
                QTextStream(stderr) << "treeland-debug: getEvents() failed\n";
                rc = EXIT_FAILURE;
            }
            QCoreApplication::quit();
            return;
        }
        for (const auto &e : std::as_const(events)) {
            lastSeq = std::max(lastSeq, e.seq());
            const QString time = QDateTime::fromMSecsSinceEpoch(e.timestampMs()).toString("HH:mm:ss.zzz");
            QString targetName;
            if (e.target() != 0)
                targetName = QStringLiteral(" -> %1").arg(e.target());
            out << time << "  " << debugEventTypeName(e.type()).leftJustified(21) << "  "
                << e.detail() << targetName << "\n";
        }
        out.flush();
    };

    QObject::connect(&timer, &QTimer::timeout, &context, refresh);
    refresh();
    timer.start();

    QCoreApplication::exec();
    return rc;
}

static int runWatch(Session &session, int timeoutMs, qint64 id, int intervalMs)
{
    QTextStream out(stdout);
    out << "treeland-debug watch " << id << " — every " << intervalMs << "ms (Ctrl+C to quit)\n\n";
    out.flush();

    int rc = EXIT_SUCCESS;
    WindowInfo prev;
    bool havePrev = false;
    qint64 prevFrames = 0;
    QObject context;
    QTimer timer;
    timer.setInterval(intervalMs);

    auto refresh = [&]() {
        QList<WindowInfo> windows;
        if (!waitSlot(session.replica->getWindows(), timeoutMs, &windows)) {
            if (!g_debugInterrupted) {
                QTextStream(stderr) << "treeland-debug: getWindows() failed\n";
                rc = EXIT_FAILURE;
            }
            QCoreApplication::quit();
            return;
        }
        WindowInfo cur;
        bool found = false;
        for (const auto &w : windows) {
            if (w.id() == id) { cur = w; found = true; break; }
        }
        if (!found) {
            QTextStream(stderr) << "treeland-debug: window " << id << " no longer exists\n";
            rc = EXIT_FAILURE;
            QCoreApplication::quit();
            return;
        }

        // Print a header on the first sample, then one event-style line per
        // change on subsequent samples.
        const bool firstSample = !havePrev;
        if (firstSample) {
            out << "Window " << id << " " << cur.appId()
                << (cur.title().isEmpty() ? QString() : QStringLiteral(" (%1)").arg(cur.title()))
                << "\n  type=" << shellTypeName(cur.type())
                << " state=" << stateName(cur.state())
                << " geometry=" << formatGeometry(cur.geometry())
                << "\n";
            havePrev = true;
        }
        QStringList changes;
        if (!firstSample) {
            if (cur.geometry() != prev.geometry())
                changes << QStringLiteral("geometry %1").arg(formatGeometry(cur.geometry()));
            if (cur.workspace() != prev.workspace())
                changes << QStringLiteral("workspace %1").arg(cur.workspace());
            if (cur.state() != prev.state())
                changes << QStringLiteral("state %1 -> %2")
                    .arg(stateName(prev.state())).arg(stateName(cur.state()));
            if (cur.active() != prev.active())
                changes << (cur.active() ? QStringLiteral("activated") : QStringLiteral("deactivated"));
            if (cur.minimized() != prev.minimized())
                changes << (cur.minimized() ? QStringLiteral("minimized") : QStringLiteral("unminimized"));
        }
        const qint64 frames = cur.frames();
        if (frames != prevFrames)
            changes << QStringLiteral("frames %1 (+%2)").arg(frames).arg(frames - prevFrames);
        if (!cur.damage().isEmpty())
            changes << QStringLiteral("damage %1").arg(formatGeometry(cur.damage()));
        prevFrames = frames;

        // Always print one line per refresh (like `top`); changes are prefixed
        // with `*` when they differ from the previous snapshot.
        const QString time = QDateTime::currentDateTime().toString("HH:mm:ss");
        out << time << "  ";
        if (changes.isEmpty())
            out << "(no change)\n";
        else
            out << "  * " << changes.join("; ") << "\n";
        prev = cur;
        out.flush();
    };

    QObject::connect(&timer, &QTimer::timeout, &context, refresh);
    refresh();
    timer.start();

    QCoreApplication::exec();
    return rc;
}

static int runLogShow(Session &session, int timeoutMs, const QString &category)
{
    QTextStream out(stdout);
    out << "treeland-debug log show " << category << " — streaming (Ctrl+C to quit)\n\n";
    out.flush();

    auto *replica = session.replica;
    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    int rc = EXIT_SUCCESS;
    bool stopping = false;
    QObject context;
    QTimer keepAlive;

    // Print each incoming log message belonging to this stream.
    QObject::connect(replica, &WindowTreeRemoteReplica::logMessage, &context,
                     [&out, token](const QString &msgToken, const QString &cat, int type,
                                   const QString &msg, quint64 timestampMs) {
                         if (msgToken != token)
                             return;
                         const QString time = QDateTime::fromMSecsSinceEpoch(timestampMs)
                                                  .toString("HH:mm:ss.zzz");
                         const char *typeName = "debug";
                         switch (type) {
                         case 0: typeName = "debug"; break;
                         case 1: typeName = "info"; break;
                         case 2: typeName = "warning"; break;
                         case 3: typeName = "critical"; break;
                         case 4: typeName = "fatal"; break;
                         }
                         out << time << "  " << QString(typeName).leftJustified(8)
                             << "  " << cat << ": " << msg << "\n";
                         out.flush();
                     });

    // The compositor may stop the stream on its own (lease timeout, source
    // teardown) or lose the connection entirely.
    QObject::connect(replica, &WindowTreeRemoteReplica::logStreamStopped, &context,
                     [&rc, &keepAlive, &stopping, token](const QString &stoppedToken) {
                         if (stopping || stoppedToken != token)
                             return;
                         QTextStream(stderr)
                             << "treeland-debug: log stream stopped by the compositor\n";
                         rc = EXIT_FAILURE;
                         keepAlive.stop();
                         QCoreApplication::quit();
                     });
    QObject::connect(replica, &QRemoteObjectReplica::stateChanged, &context,
                     [&rc, &keepAlive, &stopping](QRemoteObjectReplica::State state,
                                                  QRemoteObjectReplica::State oldState) {
                         if (stopping || oldState != QRemoteObjectReplica::Valid
                             || state == QRemoteObjectReplica::Valid) {
                             return;
                         }
                         QTextStream(stderr)
                             << "treeland-debug: lost connection to the compositor\n";
                         rc = EXIT_FAILURE;
                         keepAlive.stop();
                         QCoreApplication::quit();
                     });

    // Start streaming from the compositor. It owns the temporary debug rules
    // and restores them on stop or lease timeout.
    bool started = false;
    if (!waitSlot(replica->startLogStream(token, category), timeoutMs, &started))
        return fail(QStringLiteral("startLogStream() failed"));
    if (!started)
        return fail(QStringLiteral("another log stream is already active or logging rules were rejected"));

    // Install the SIGINT guard so Ctrl+C routes to QCoreApplication::quit()
    // instead of terminating — we need the event loop to exit cleanly so the
    // cleanup below runs.
    SigIntInterrupt guard;
    if (!guard.install()) {
        g_debugInterrupted = 0;
        bool stopped = false;
        waitSlot(replica->stopLogStream(token), timeoutMs, &stopped);
        return fail(QStringLiteral("log show: cannot install Ctrl+C handler"));
    }
    QObject::connect(&keepAlive, &QTimer::timeout, &context,
                     [replica, token] { replica->keepLogStreamAlive(token); });
    keepAlive.start(1000);

    QCoreApplication::exec();
    keepAlive.stop();
    stopping = true;
    g_debugInterrupted = 0;

    if (replica->state() == QRemoteObjectReplica::Valid) {
        bool stopped = false;
        if (!waitSlot(replica->stopLogStream(token), timeoutMs, &stopped) || !stopped) {
            QTextStream(stderr) << "treeland-debug: warning: failed to stop log stream\n";
            if (rc == EXIT_SUCCESS)
                rc = EXIT_FAILURE;
        }
    }

    return rc;
}
