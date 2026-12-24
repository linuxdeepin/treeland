// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QColor>
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointF>
#include <QRectF>
#include <QRegion>
#include <QString>
#include <QStringList>

// Maps a window state enum to a human-readable name.
QString stateName(int state);

// Maps a window's shell-surface type (WindowInfo::type, i.e.
// SurfaceWrapper::Type) to a name: xdg-toplevel, xdg-popup, xwayland,
// layer-shell, input-popup, lock-screen, splash-screen. This is the `TYPE`
// column of the window lists: it tells an xdg client's window apart from a
// layer-shell panel or an XWayland window.
QString shellTypeName(int type);

// Formats a rect the way the x11 tools do (xwininfo -geometry, xdotool
// getwindowgeometry): "WxH+X+Y", a negative coordinate keeping its sign
// ("800x600-10+50"). Unlike x11, the sign is the coordinate's own value, not
// an offset from the right/bottom edge: a window can sit left of the layout
// origin on a multi-output desktop.
QString formatGeometry(const QRectF &rect);

// Formats a millisecond duration compactly for the live views: "12.3s" under a
// minute, "2m03s" under an hour, "1h02m" above. Rounded to the nearest 100ms
// first, so 59.99s renders as "1m00s" rather than "60.0s".
QString formatDuration(quint64 ms);

// Maps a friendly button name to a Linux input button code; raw codes pass
// through. Sets *ok=false for unknown names.
int buttonCode(const QString &name, bool *ok);

// Maps a key name to a Qt::Key enum value using Qt's meta-object system.
// Accepts the enum name with or without the "Key_" prefix, case-insensitively
// (e.g. "Escape", "escape", "Key_Escape" all resolve to Qt::Key_Escape).
// Raw integer values pass through unchanged. Sets *ok=false for unknown names.
int keyCode(const QString &name, bool *ok);

// Writes captured image bytes to @p userPath (or a generated /tmp path when
// empty), ensuring a .png suffix. Returns the path written, or empty on
// failure.
QString saveCapture(const QByteArray &data, const QString &userPath);

// JSON helpers for geometry primitives.
QJsonObject pointToJson(const QPointF &point);
QJsonObject rectToJson(const QRectF &rect);
// A region is a set of boxes, so it serialises as an array of rects.
QJsonArray rectsToJson(const QRegion &region);

// Formats a region's boxes as "[x,y wxh],[...]" for the human-readable views.
// A client can commit a region with thousands of boxes, so only the first
// @p maxBoxes are printed and the rest is summarised as "(+N more)"; an empty
// region prints as "(empty)".
QString formatRegion(const QRegion &region, int maxBoxes = 8);

// Pure value representation of a RootUiItemInfo entry so formatting and JSON
// serialization can be unit-tested without Qt RemoteObjects codegen.
struct RootUiItemFields
{
    QString role;
    QString layerName;
    int layer = -1;
    int subOffset = 0;
    int z = 0;
    bool dynamic = false;
    QString anchorNote;
    bool visible = false;
    QRectF geometry;
    QString tag;
};

QJsonObject rootUiItemFieldsToJson(const RootUiItemFields &item);
QString formatRootUiItemLine(const RootUiItemFields &item);

// Joins the outputs a window is on for the one-line views, marking the
// frame-pacing one with '+' ('*' already means "active window" on those
// lines). Falls back to @p owner when @p outputs is empty.
QString outputsLabel(const QStringList &outputs, const QString &pacing, const QString &owner);

// Identifies which treeland-debug command was recognised by parseCommand().
enum class DebugCommand {
    Tree,
    Cursor,
    Windows,
    Window,
    Clients,
    Idle,
    Shortcuts,
    Help,
    Shell,
    Activate,
    Close,
    Minimize,
    Maximize,
    Fullscreen,
    Move,
    Resize,
    Workspace,
    MoveCursor,
    EventMotion,
    EventButton,
    EventScroll,
    EventKey,
    ScreenshotOutput,
    ScreenshotWindow,
    Top,
    Events,
    Watch,
    Scene,
    DamageHighlight,
    DamageHighlightColor,
    DamageHighlightOutlineColor,
    DamageHighlightFadeMs,
    DamageTracking,
    DamageRecord,
    DamageStop,
    BufferNodes,
    NoAuth,
    Log,
    Login,
    Unlock,
    Listen,
    Unknown,
};

// Outcome of parsing a treeland-debug command line.  When @p ok is false,
// @p error carries the user-facing message (matching the original inline
// messages from main.cpp).  When @p ok is true, @p command identifies the
// command and the remaining fields hold the parsed parameters ready for
// execution against a live Session.
struct ParseResult
{
    bool ok = false;
    QString error;
    DebugCommand command = DebugCommand::Unknown;

    // Window target token (for resolveTarget): activate/close/minimize/
    // maximize/fullscreen/move/resize/workspace/screenshot-window/watch.
    QString target;

    // scene: optional item selector inside the target window's scene tree
    // (objectName, or a '/'-separated child index path).
    QString item;

    // Integer coordinates/size for move/resize/workspace.
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int workspaceId = 0;

    // Floating-point coordinates for move-cursor / event motion.
    double dx = 0.0;
    double dy = 0.0;

    // Event injection: resolved button/key code and action string. For `log`,
    // action is show/set/reset and rules holds the rule string to apply.
    int code = 0;
    QString action;
    int steps = 0;
    QString rules;
    // For `log`: rules replaces the whole rule set unless this is set, in which
    // case it only replaces the entries of the categories it names.
    bool mergeRules = false;

    // Screenshot: output name and file path.
    QString outputName;
    QString filePath;
    // Damage tools: record output name, destination directory, or on/off.
    // Highlight appearance: fill/outline color and fade-out time.
    QColor color;
    int fadeMs = 0;

    // Screenshot output: capture the layer of scene item layerItemId (0 = the
    // output's own buffer), or composite every layer onto the primary buffer.
    qint64 layerItemId = 0;
    bool compose = false;

    // Live commands: polling interval in milliseconds.
    int intervalMs = 0;

    // Listen command: HTTP/WebSocket server bind address.
    int port = 8080;
    QString host = QStringLiteral("0.0.0.0");
};

// Verbosity of the client's own stderr diagnostics, selected by --log-level.
// Ordered from quietest to loudest, so `level <= threshold` decides whether a
// message is shown.  The default, Info, hides the client's discovery details
// (which candidate socket a connection came from) that only matter while
// debugging the client itself.
enum class LogLevel {
    Error,
    Warning,
    Info,
    Debug,
};

// Parses a --log-level value: error, warning, info or debug (and `warn` for
// warning), case-insensitively. Sets *ok=false (and returns the default Info)
// for anything else.
LogLevel parseLogLevel(const QString &name, bool *ok);

// The names parseLogLevel() accepts, loudest first, i.e. what
// `log <category> <level>` completes.
QStringList logLevelCandidates();

// The compositor logging categories `log <category> <level>` offers: the
// treeland.* and waylib.* categories listed in
// completions/treeland-debug-categories.txt, which the shell completion scripts
// read too. Only suggestions - parseCommand() still accepts a category that is
// not in the list.
QStringList logCategoryCandidates();

// What can still be added to one word of a single rule: a rule such as
// `log treeland.input.debug=true` is typed as one word, so the type and then the
// value are completed inside it rather than offered as the next word. Empty for a
// prefix that cannot hold a rule.
QStringList logRuleCandidates(const QString &prefix);

// Where polkit should ask for the password: on this terminal (a text agent), or
// through the desktop agent.  NoTerminal means a terminal was the right place
// but there is none, which the caller turns into an error instead of silently
// prompting where nobody can see it.
enum class PolkitPrompt {
    Terminal,
    Graphical,
    NoTerminal,
};

// Picks the polkit prompt for this run from the two independent facts that decide
// it: whether a controlling terminal can be opened to prompt on, and whether the
// session itself is graphical.  @p sessionType is $XDG_SESSION_TYPE ("wayland",
// "x11", "tty", empty when unset), which pam_systemd exports for the logind
// session, so a VT login and an ssh session both count as tty.  @p remote only
// chooses the error when a remote caller has no terminal at all.
// --tui/--gui force either side.
PolkitPrompt polkitPromptMode(bool forceTui, bool forceGui, bool hasTty,
                              const QString &sessionType, bool remoteSession);

// Maps a category and one of the parseLogLevel() names to the Qt logging rules
// that hold that category at the level: Qt switches every message type on or off
// on its own, so a level means "on at this type and above, off below". Returns
// an empty string when the level name is unknown or the category is empty.
QString loggingRulesForLevel(const QString &category, const QString &level);

// Folds @p added into the rule set @p current the way `log <category> <level>` and
// a single `log <rule>` behave: every entry of the categories @p added names is
// dropped from @p current and @p added is appended after the rest, so the new
// rules win over anything already in effect for those categories while the other
// categories keep their rules. Both arguments are rule sets, one rule per line.
QString mergeLogRules(const QString &current, const QString &added);

// The command verbs the REPL accepts and completes: every parseCommand() verb,
// plus the REPL-only `debug` (one-shot only, it may escalate through polkit),
// `exit` and `quit`. Kept in the order the help text groups them, and mirrored
// by the shell completion scripts in completions/; adding or renaming a verb
// means editing those three files too, and testCompletionScriptsMatchCommandTable()
// (tests/test_treeland_debug) fails until they agree.
QStringList debugCommandNames();

// The fixed words that may follow @p typedWords: the command verb plus every
// argument already typed, without the word being completed. Empty when the next
// word is free-form (window id, coordinate, key name, path, color, duration) or
// the command takes no further argument. `log` adds its category list on top,
// see logCategoryCandidates(). The shell completion scripts spell these words out,
// so testCompletionScriptsMatchCommandTable() compares them with this function.
QStringList fixedArgumentCandidates(const QStringList &typedWords);

// The fixed first argument of the commands that have one (a category list, a
// level or a window id is free-form and left alone). Equivalent to
// fixedArgumentCandidates({ command }).
QStringList firstArgumentCandidates(const QString &command);

// Completes the last word of a REPL line. @p words holds every word already
// typed, the partial one included ("event " passes {"event", ""}). Only the
// verb and a command's fixed words are completed; free-form arguments stay alone
// because they are window ids, key names, paths or logging rules - the one
// exception is a single `log` rule, whose type and value are completed inside
// the word being typed.
QStringList completionCandidates(const QStringList &words);

// Outcome of applying completion to one REPL line.
struct CompletionEdit
{
    QString line;
    int cursor = 0;
    // Candidates to print on their own line: what is available when nothing new
    // could be inserted (a shared prefix the line already has). Empty when the
    // line was completed, so there is nothing to show.
    QStringList list;
};

// Completes the word before @p cursor in @p line and returns the resulting line,
// cursor and the candidates to show. A single candidate is inserted whole and
// followed by a space; several candidates insert their common prefix.
CompletionEdit completeLine(const QString &line, int cursor);

// Parses a command verb and its argument list into a ParseResult.  Performs
// every validation step that does not require a live Session connection
// (missing arguments, unknown button/key names, unknown subcommands).  On
// failure result.ok is false and result.error holds the message; on
// success result.ok is true and the struct fields are populated.
ParseResult parseCommand(const QString &command, const QStringList &args);

