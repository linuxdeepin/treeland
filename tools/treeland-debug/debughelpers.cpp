// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "debughelpers.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QMetaEnum>

#include <algorithm>

QString stateName(int state)
{
    switch (state) {
    case 0: return QStringLiteral("Normal");
    case 1: return QStringLiteral("Maximized");
    case 2: return QStringLiteral("Fullscreen");
    case 3: return QStringLiteral("Tiling");
    default: return QStringLiteral("Unknown(%1)").arg(state);
    }
}

// The order is the wire contract: it is SurfaceWrapper::Type as serialised in
// WindowInfo::type, so these names must follow that enum's declaration order.
QString shellTypeName(int type)
{
    switch (type) {
    case 0: return QStringLiteral("xdg-toplevel");
    case 1: return QStringLiteral("xdg-popup");
    case 2: return QStringLiteral("xwayland");
    case 3: return QStringLiteral("layer-shell");
    case 4: return QStringLiteral("input-popup");
    case 5: return QStringLiteral("lock-screen");
    case 6: return QStringLiteral("splash-screen");
    default: return QStringLiteral("unknown(%1)").arg(type);
    }
}

QString formatGeometry(const QRectF &rect)
{
    const int x = qRound(rect.x());
    const int y = qRound(rect.y());
    return QStringLiteral("%1x%2%3%4%5%6")
        .arg(qRound(rect.width()))
        .arg(qRound(rect.height()))
        .arg(x < 0 ? QLatin1Char('-') : QLatin1Char('+'))
        .arg(qAbs(x))
        .arg(y < 0 ? QLatin1Char('-') : QLatin1Char('+'))
        .arg(qAbs(y));
}

QString formatDuration(quint64 ms)
{
    // Round to the nearest 100ms up front: the sub-minute format shoots a
    // decimal, and without this 59.99s would render as "60.0s" instead of
    // rolling over to "1m00s".
    const quint64 rounded = (ms + 50) / 100 * 100;
    if (rounded < 60000)
        return QStringLiteral("%1s").arg(rounded / 1000.0, 0, 'f', 1);
    if (rounded < 3600000)
        return QStringLiteral("%1m%2s")
            .arg(rounded / 60000)
            .arg((rounded % 60000) / 1000, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1h%2m")
        .arg(rounded / 3600000)
        .arg((rounded % 3600000) / 60000, 2, 10, QLatin1Char('0'));
}

QString outputsLabel(const QStringList &outputs, const QString &pacing, const QString &owner)
{
    if (outputs.isEmpty())
        return owner;

    QStringList labels;
    labels.reserve(outputs.size());
    for (const QString &name : outputs)
        labels.append(name == pacing ? QLatin1Char('+') + name : name);
    return labels.join(QLatin1Char(','));
}

int buttonCode(const QString &name, bool *ok)
{
    *ok = true;
    const QString lower = name.toLower();
    if (lower == QLatin1String("left"))
        return 0x110; // BTN_LEFT
    if (lower == QLatin1String("right"))
        return 0x111; // BTN_RIGHT
    if (lower == QLatin1String("middle"))
        return 0x112; // BTN_MIDDLE
    bool parsed = false;
    const int code = name.toInt(&parsed);
    if (parsed)
        return code;
    *ok = false;
    return 0;
}

// Maps a key name to a Qt::Key enum value using Qt's meta-object system.
// Accepts the enum name with or without the "Key_" prefix, case-insensitively
// (e.g. "Escape", "escape", "Key_Escape" all resolve to Qt::Key_Escape).
// Raw integer values pass through unchanged. Sets *ok=false for unknown names.
int keyCode(const QString &name, bool *ok)
{
    *ok = true;
    // Raw integer passthrough (Qt::Key value).
    bool parsed = false;
    const int code = name.toInt(&parsed);
    if (parsed)
        return code;

    // Use QMetaEnum to convert key names to Qt::Key values. The user types
    // "Escape" or "escape"; we match it against "Key_Escape" in the enum.
    static const QMetaEnum meta = QMetaEnum::fromType<Qt::Key>();
    const QString lower = name.toLower();
    const QString lowerWithPrefix = QLatin1String("key_") + lower;

    for (int i = 0; i < meta.keyCount(); ++i) {
        const QString key = QString::fromUtf8(meta.key(i)).toLower();
        if (key == lower || key == lowerWithPrefix)
            return meta.value(i);
    }

    *ok = false;
    return 0;
}

QString saveCapture(const QByteArray &data, const QString &userPath)
{
    if (data.isEmpty())
        return {};
    QString path = userPath;
    if (path.isEmpty())
        path = QStringLiteral("/tmp/treeland-debug-%1.png").arg(QDateTime::currentMSecsSinceEpoch());
    if (QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".png");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return {};
    if (f.write(data) != data.size())
        return {};
    f.close();
    return path;
}

QJsonObject pointToJson(const QPointF &point)
{
    return {
        {"x", point.x()},
        {"y", point.y()},
    };
}

QJsonObject rectToJson(const QRectF &rect)
{
    return {
        {"x", rect.x()},
        {"y", rect.y()},
        {"width", rect.width()},
        {"height", rect.height()},
    };
}

QJsonArray rectsToJson(const QRegion &region)
{
    QJsonArray array;
    for (const auto &rect : region)
        array.append(rectToJson(rect));
    return array;
}

QString formatRegion(const QRegion &region, int maxBoxes)
{
    const auto rects = region.rects();
    if (rects.isEmpty())
        return QStringLiteral("(empty)");
    QStringList boxes;
    const int shown = std::min(static_cast<int>(rects.size()), maxBoxes);
    for (int i = 0; i < shown; ++i) {
        const auto &r = rects[i];
        boxes << QStringLiteral("[%1,%2 %3x%4]")
                     .arg(r.x())
                     .arg(r.y())
                     .arg(r.width())
                     .arg(r.height());
    }
    if (rects.size() > shown)
        boxes << QStringLiteral("(+%1 more)").arg(rects.size() - shown);
    return boxes.join(QLatin1Char(','));
}

LogLevel parseLogLevel(const QString &name, bool *ok)
{
    const QString level = name.toLower();
    if (level == QLatin1String("error")) {
        *ok = true;
        return LogLevel::Error;
    }
    if (level == QLatin1String("warning") || level == QLatin1String("warn")) {
        *ok = true;
        return LogLevel::Warning;
    }
    if (level == QLatin1String("info")) {
        *ok = true;
        return LogLevel::Info;
    }
    if (level == QLatin1String("debug")) {
        *ok = true;
        return LogLevel::Debug;
    }
    *ok = false;
    return LogLevel::Info;
}

PolkitPrompt polkitPromptMode(bool forceTui, bool forceGui, bool hasTty,
                              const QString &sessionType, bool remoteSession)
{
    if (forceGui)
        return PolkitPrompt::Graphical;
    if (forceTui)
        return hasTty ? PolkitPrompt::Terminal : PolkitPrompt::NoTerminal;
    // A graphical session has an agent of its own, even when the command came
    // from a terminal window inside it.
    if (sessionType == QLatin1String("wayland") || sessionType == QLatin1String("x11"))
        return PolkitPrompt::Graphical;
    // A tty session (VT login, serial console) or an ssh session asks for the
    // password on its own terminal.
    if (hasTty)
        return PolkitPrompt::Terminal;
    // Remote without a terminal (`ssh` without -t): the desktop agent's prompt
    // would open on a screen the caller cannot see.
    return remoteSession ? PolkitPrompt::NoTerminal : PolkitPrompt::Graphical;
}

QStringList debugCommandNames()
{
    return {
        QStringLiteral("tree"),
        QStringLiteral("cursor"),
        QStringLiteral("windows"),
        QStringLiteral("window"),
        QStringLiteral("clients"),
        QStringLiteral("idle"),
        QStringLiteral("shortcuts"),
        QStringLiteral("scene"),
        QStringLiteral("activate"),
        QStringLiteral("close"),
        QStringLiteral("minimize"),
        QStringLiteral("maximize"),
        QStringLiteral("fullscreen"),
        QStringLiteral("move"),
        QStringLiteral("resize"),
        QStringLiteral("workspace"),
        QStringLiteral("move-cursor"),
        QStringLiteral("event"),
        QStringLiteral("screenshot"),
        QStringLiteral("top"),
        QStringLiteral("events"),
        QStringLiteral("watch"),
        QStringLiteral("no-auth"),
        QStringLiteral("listen"),
        // REPL-only words: `debug` is a one-shot command (it may need polkit),
        // `exit`/`quit` end the REPL. Neither reaches parseCommand().
        QStringLiteral("debug"),
        QStringLiteral("help"),
        QStringLiteral("shell"),
        QStringLiteral("exit"),
        QStringLiteral("quit"),
    };
}

// The commands whose first argument is a fixed set of words. Every other command
// takes a window id, a coordinate or a path, which completion cannot guess.
static QStringList firstArgumentCandidates(const QString &command)
{
    if (command == QLatin1String("event"))
        return { QStringLiteral("motion"), QStringLiteral("button"),
                 QStringLiteral("scroll"), QStringLiteral("key") };
    if (command == QLatin1String("screenshot"))
        return { QStringLiteral("output"), QStringLiteral("window") };
    if (command == QLatin1String("debug"))
        return { QStringLiteral("on"), QStringLiteral("off"), QStringLiteral("status") };
    if (command == QLatin1String("listen"))
        return { QStringLiteral("--port"), QStringLiteral("--host") };
    return {};
}

QStringList completionCandidates(const QStringList &words)
{
    const QString prefix = words.isEmpty() ? QString() : words.last();
    // Word 0 is the command and word 1 its first argument; anything deeper is a
    // window id, a coordinate or a path, which has nothing to offer.
    QStringList source;
    if (words.size() <= 1)
        source = debugCommandNames();
    else if (words.size() == 2)
        source = firstArgumentCandidates(words.first());
    QStringList result;
    for (const QString &candidate : source) {
        if (candidate.startsWith(prefix))
            result.append(candidate);
    }
    return result;
}

CompletionEdit completeLine(const QString &line, int cursor)
{
    CompletionEdit edit{ line, cursor, {} };
    // Only the end of a word can be completed: with the cursor inside one,
    // inserting a longer candidate would split it into two words.
    if (cursor < line.size() && line.at(cursor) != QLatin1Char(' '))
        return edit;
    const QString head = line.left(cursor);
    const int wordStart = head.lastIndexOf(QLatin1Char(' ')) + 1;
    const QString prefix = head.mid(wordStart);
    QStringList words = head.left(wordStart).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    words.append(prefix);

    const QStringList candidates = completionCandidates(words);
    if (candidates.isEmpty())
        return edit;

    QString common = candidates.first();
    for (const QString &candidate : candidates) {
        int shared = 0;
        while (shared < common.size() && shared < candidate.size()
               && common.at(shared) == candidate.at(shared))
            ++shared;
        common.truncate(shared);
    }

    const bool unique = candidates.size() == 1;
    if (!unique && common.size() <= prefix.size()) {
        edit.list = candidates;
        return edit;
    }

    const QString completed = unique ? candidates.first() : common;
    edit.line.replace(wordStart, prefix.size(), completed);
    edit.cursor = wordStart + int(completed.size());
    if (unique) {
        // Separate the completed word from what follows; a mid-line completion
        // that already has a space after it would otherwise get a second one.
        if (edit.cursor == edit.line.size()
            || edit.line.at(edit.cursor) != QLatin1Char(' ')) {
            edit.line.insert(edit.cursor, QLatin1Char(' '));
            ++edit.cursor;
        }
    }
    return edit;
}

ParseResult parseCommand(const QString &command, const QStringList &args)
{
    ParseResult r;

    // ---- no-argument commands ----
    if (command == QLatin1String("tree")) {
        r.ok = true;
        r.command = DebugCommand::Tree;
        return r;
    }
    if (command == QLatin1String("cursor")) {
        r.ok = true;
        r.command = DebugCommand::Cursor;
        return r;
    }
    if (command == QLatin1String("windows")) {
        r.ok = true;
        r.command = DebugCommand::Windows;
        return r;
    }
    // ---- window <id|appId> (xwininfo-style single-window detail) ----
    if (command == QLatin1String("window")) {
        if (args.isEmpty()) {
            r.error = QStringLiteral("window: missing window target (id or appId)");
            return r;
        }
        r.ok = true;
        r.command = DebugCommand::Window;
        r.target = args.first();
        return r;
    }
    if (command == QLatin1String("clients")) {
        r.ok = true;
        r.command = DebugCommand::Clients;
        return r;
    }
    if (command == QLatin1String("idle")) {
        r.ok = true;
        r.command = DebugCommand::Idle;
        return r;
    }
    if (command == QLatin1String("shortcuts")) {
        r.ok = true;
        r.command = DebugCommand::Shortcuts;
        return r;
    }
    if (command == QLatin1String("help")) {
        r.ok = true;
        r.command = DebugCommand::Help;
        return r;
    }
    if (command == QLatin1String("shell")) {
        r.ok = true;
        r.command = DebugCommand::Shell;
        return r;
    }
    if (command == QLatin1String("no-auth")) {
        r.ok = true;
        r.command = DebugCommand::NoAuth;
        return r;
    }

    // ---- window control (target only) ----
    if (command == QLatin1String("activate") || command == QLatin1String("close")
        || command == QLatin1String("minimize") || command == QLatin1String("maximize")
        || command == QLatin1String("fullscreen")) {
        if (args.isEmpty()) {
            r.error = QStringLiteral("%1: missing window target (id or appId)").arg(command);
            return r;
        }
        r.ok = true;
        r.target = args.first();
        if (command == QLatin1String("activate"))
            r.command = DebugCommand::Activate;
        else if (command == QLatin1String("close"))
            r.command = DebugCommand::Close;
        else if (command == QLatin1String("minimize"))
            r.command = DebugCommand::Minimize;
        else if (command == QLatin1String("maximize"))
            r.command = DebugCommand::Maximize;
        else
            r.command = DebugCommand::Fullscreen;
        return r;
    }

    // ---- move <id> <x> <y> ----
    if (command == QLatin1String("move")) {
        if (args.isEmpty()) {
            r.error = QStringLiteral("move: missing window target (id or appId)");
            return r;
        }
        if (args.size() < 3) {
            r.error = QStringLiteral("move: usage: move <id> <x> <y>");
            return r;
        }
        r.ok = true;
        r.command = DebugCommand::Move;
        r.target = args[0];
        r.x = args[1].toInt();
        r.y = args[2].toInt();
        return r;
    }

    // ---- resize <id> <w> <h> ----
    if (command == QLatin1String("resize")) {
        if (args.isEmpty()) {
            r.error = QStringLiteral("resize: missing window target (id or appId)");
            return r;
        }
        if (args.size() < 3) {
            r.error = QStringLiteral("resize: usage: resize <id> <w> <h>");
            return r;
        }
        r.ok = true;
        r.command = DebugCommand::Resize;
        r.target = args[0];
        r.width = args[1].toInt();
        r.height = args[2].toInt();
        return r;
    }

    // ---- workspace <id> <workspace-id> ----
    if (command == QLatin1String("workspace")) {
        if (args.isEmpty()) {
            r.error = QStringLiteral("workspace: missing window target (id or appId)");
            return r;
        }
        if (args.size() < 2) {
            r.error = QStringLiteral("workspace: usage: workspace <id> <workspace-id>");
            return r;
        }
        r.ok = true;
        r.command = DebugCommand::Workspace;
        r.target = args[0];
        r.workspaceId = args[1].toInt();
        return r;
    }

    // ---- move-cursor <x> <y> ----
    if (command == QLatin1String("move-cursor")) {
        if (args.size() < 2) {
            r.error = QStringLiteral("move-cursor: usage: move-cursor <x> <y>");
            return r;
        }
        r.ok = true;
        r.command = DebugCommand::MoveCursor;
        r.dx = args[0].toDouble();
        r.dy = args[1].toDouble();
        return r;
    }

    if (command == QLatin1String("event")) {
        if (args.isEmpty()) {
            r.error = QStringLiteral("event: usage: event motion|button|scroll|key ...");
            return r;
        }
        const QString sub = args[0];
        if (sub == QLatin1String("motion")) {
            if (args.size() < 3) {
                r.error = QStringLiteral("event motion: usage: event motion <x> <y>");
                return r;
            }
            r.ok = true;
            r.command = DebugCommand::EventMotion;
            r.dx = args[1].toDouble();
            r.dy = args[2].toDouble();
            return r;
        }
        if (sub == QLatin1String("button")) {
            if (args.size() < 2) {
                r.error = QStringLiteral(
                    "event button: usage: event button <left|right|middle|code> [press|release|click]");
                return r;
            }
            bool codeOk = false;
            const int code = buttonCode(args[1], &codeOk);
            if (!codeOk) {
                r.error = QStringLiteral("unknown button '%1'").arg(args[1]);
                return r;
            }
            r.ok = true;
            r.command = DebugCommand::EventButton;
            r.code = code;
            r.action = args.size() > 2 ? args[2] : QStringLiteral("click");
            return r;
        }
        if (sub == QLatin1String("scroll")) {
            if (args.size() != 2) {
                r.error = QStringLiteral("event scroll: usage: event scroll <steps>");
                return r;
            }
            r.steps = args[1].toInt(&r.ok);
            if (r.ok)
                r.command = DebugCommand::EventScroll;
            else
                r.error = QStringLiteral("event scroll: steps must be a signed integer");
            return r;
        }
        if (sub == QLatin1String("key")) {
            if (args.size() < 2) {
                r.error = QStringLiteral("event key: usage: event key <name|code> [press|release|tap]");
                return r;
            }
            bool keyOk = false;
            const int code = keyCode(args[1], &keyOk);
            if (!keyOk) {
                r.error = QStringLiteral("unknown key '%1'").arg(args[1]);
                return r;
            }
            r.ok = true;
            r.command = DebugCommand::EventKey;
            r.code = code;
            r.action = args.size() > 2 ? args[2] : QStringLiteral("tap");
            return r;
        }
        r.error = QStringLiteral("event: unknown subcommand '%1'").arg(sub);
        return r;
    }

    // ---- screenshot output|window ... ----
    if (command == QLatin1String("screenshot")) {
        if (args.isEmpty()) {
            r.error = QStringLiteral("screenshot: usage: screenshot output|window ...");
            return r;
        }
        const QString sub = args[0];
        if (sub == QLatin1String("output")) {
            r.ok = true;
            r.command = DebugCommand::ScreenshotOutput;
            int positional = 0;
            for (int i = 1; i < args.size(); ++i) {
                const QString &arg = args[i];
                if (arg == QLatin1String("--compose")) {
                    r.compose = true;
                } else if (arg == QLatin1String("--layer")) {
                    bool layerOk = false;
                    // Layers are named by the scene item they hang on, as the
                    // scene dump prints it: --layer #12.
                    const QString idText = i + 1 < args.size() ? args[++i] : QString();
                    qint64 id = 0;
                    if (idText.startsWith(QLatin1Char('#')))
                        id = idText.mid(1).toLongLong(&layerOk);
                    if (!layerOk || id <= 0) {
                        r.ok = false;
                        r.error = QStringLiteral(
                            "screenshot output: --layer needs a scene id like --layer #12");
                        return r;
                    }
                    r.layerItemId = id;
                } else if (arg.startsWith(QLatin1String("--"))) {
                    r.ok = false;
                    r.error = QStringLiteral("screenshot output: unknown option '%1'").arg(arg);
                    return r;
                } else if (positional == 0) {
                    r.outputName = arg;
                    ++positional;
                } else if (positional == 1) {
                    r.filePath = arg;
                    ++positional;
                } else {
                    r.ok = false;
                    r.error = QStringLiteral("screenshot output: too many arguments '%1'").arg(arg);
                    return r;
                }
            }
            if (r.compose && r.layerItemId > 0) {
                r.ok = false;
                r.error = QStringLiteral("screenshot output: --layer and --compose are mutually exclusive");
            }
            return r;
        }
        if (sub == QLatin1String("window")) {
            if (args.size() < 2) {
                r.error = QStringLiteral("screenshot window: usage: screenshot window <id> [file]");
                return r;
            }
            r.ok = true;
            r.command = DebugCommand::ScreenshotWindow;
            r.target = args[1];
            if (args.size() >= 3)
                r.filePath = args[2];
            return r;
        }
        r.error = QStringLiteral("screenshot: unknown target '%1'").arg(sub);
        return r;
    }

    // ---- live commands ----
    if (command == QLatin1String("top")) {
        r.ok = true;
        r.command = DebugCommand::Top;
        r.intervalMs = 1000;
        if (!args.isEmpty())
            r.intervalMs = args.first().toInt();
        if (r.intervalMs <= 0)
            r.intervalMs = 1000;
        return r;
    }
    if (command == QLatin1String("events")) {
        r.ok = true;
        r.command = DebugCommand::Events;
        r.intervalMs = 50;
        if (!args.isEmpty())
            r.intervalMs = args.first().toInt();
        if (r.intervalMs <= 0)
            r.intervalMs = 50;
        return r;
    }
    if (command == QLatin1String("watch")) {
        if (args.isEmpty()) {
            r.error = QStringLiteral("watch: usage: watch <id> [interval-ms]");
            return r;
        }
        r.ok = true;
        r.command = DebugCommand::Watch;
        r.target = args.first();
        r.intervalMs = 250;
        if (args.size() >= 2)
            r.intervalMs = args[1].toInt();
        if (r.intervalMs <= 0)
            r.intervalMs = 250;
        return r;
    }

    // ---- scene [id] [item] (QtQuick scene tree dump) ----
    if (command == QLatin1String("scene")) {
        if (args.size() > 2) {
            r.error = QStringLiteral("scene: usage: scene [id] [item]");
            return r;
        }
        r.ok = true;
        r.command = DebugCommand::Scene;
        if (!args.isEmpty())
            r.target = args.first();
        if (args.size() >= 2)
            r.item = args[1];
        return r;
    }

    // ---- listen (HTTP/WebSocket server) ----
    if (command == QLatin1String("listen")) {
        r.ok = true;
        r.command = DebugCommand::Listen;
        for (int i = 0; i < args.size(); ++i) {
            if (args[i] == QLatin1String("--port") && i + 1 < args.size()) {
                r.port = args[++i].toInt();
            } else if (args[i] == QLatin1String("--host") && i + 1 < args.size()) {
                r.host = args[++i];
            } else {
                r.ok = false;
                r.error = QStringLiteral("listen: usage: listen [--port <port>] [--host <addr>]");
                return r;
            }
        }
        if (r.port <= 0 || r.port > 65535) {
            r.ok = false;
            r.error = QStringLiteral("listen: port must be in range 1-65535");
            return r;
        }
        return r;
    }

    r.error = QStringLiteral("unknown command '%1' (try --help)").arg(command);
    return r;
}
