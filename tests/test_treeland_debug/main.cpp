// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "debughelpers.h"

#include "imagecapturegrab.h"
#include "terminationsignals.h"
#include "treelanddebugsocket.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QPointF>
#include <QRectF>
#include <QTemporaryDir>
#include <QTest>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLoggingCategory>
#include <QStringList>
#include <QProcess>
#include <QPromise>
#include <QTimer>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <cstring>
#include <stdexcept>

// Unit tests for the pure-logic helpers shared by the treeland-debug tool
// (stateName, buttonCode, keyCode, saveCapture, pointToJson, rectToJson)
// plus exhaustive coverage of parseCommand() — the command recognition and
// parameter validation layer that every subcommand flows through.  These do
// not require a running compositor or a Wayland connection.
class TreelandDebugTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    // --- pure helpers ---
    void testStateNameKnownStates();
    void testFormatDuration();
    void testOutputsLabel();
    void testStateNameUnknown();
    void testShellTypeName();
    void testFormatGeometry();
    void testButtonCodeNamed();
    void testButtonCodeRaw();
    void testButtonCodeUnknown();
    void testKeyCodeNamed();
    void testKeyCodeRaw();
    void testKeyCodeUnknown();
    void testKeyCodeCaseInsensitive();
    void testSaveCaptureExplicitPath();
    void testSaveCaptureAddsPngSuffix();
    void testSaveCaptureEmptyData();
    void testSaveCaptureAutoPath();
    void testPointToJson();
    void testRectToJson();
    void testRectsToJson();
    void testFormatRegionEmpty();
    void testFormatRegionAtLimit();
    void testFormatRegionOverLimit();
    void testRootUiItemToJson();
    void testFormatRootUiItemLine();
    void testParseLogLevel();
    void testPolkitPromptMode();

    // --- REPL completion ---
    void testCompletionCommandWords();
    void testCompletionCommandPrefix();
    void testCompletionFirstArgument();
    void testCompletionFirstArgumentPrefix();
    void testCompletionFreeFormArguments();
    void testCompletionSubcommandArguments();
    void testCompletionLogCategories();
    void testCompletionLogLevels();
    void testCompletionLogRules();
    void testLogCategoryList();
    void testCommandNamesAcceptedByParseCommand();
    void testCompleteLineUnique();
    void testCompleteLineCommonPrefix();
    void testCompleteLineListsCandidates();
    void testCompleteLineMidLine();
    void testCompleteLineInsideWord();
    void testCompleteLineNoCandidates();
    void testCompletionScriptsMatchCommandTable();

    // --- treeland-debug socket naming / conflict avoidance ---
    void testSocketDefaultPath();
    void testDevelopmentSocketDirectoryUsesUidTemp();
    void testSocketDirs();
    void testCompositorSocketDiscovery();
    void testSocketFallsBackWhenGlobalDirectoryIsNotSearchable();
    void testSocketPickFreeName();
    void testSocketPickFreeNameOccupied();
    void testSocketPickFreeNameSkipsLiveOldInstance();
    void testSocketCandidateUrls();
    void testSocketPathMatchesQt();
    void testSocketPathForUrl();
    void testSocketUrlFromEnv();
    void testSocketPublished();
    void testPublishedSocketPaths();
    void testSocketPeerText();
    void testSocketPeerTextSanitized();
    void testInstanceSocketUrls();
    void testExistingSocketUrls();
    void testSocketAccessSwitch();

    // --- parseCommand: no-argument commands ---
    void testParseTree();
    void testParseCursor();
    void testParseWindows();
    void testParseWindowMissingTarget();
    void testParseWindow();
    void testParseClients();
    void testParseIdle();
    void testParseShortcuts();
    void testParseHelp();
    void testParseShell();
    void testParseNoAuth();

    // --- parseCommand: authentication ---
    void testParseLogin();
    void testParseUnlock();
    void testParseLoginRequiresPasswordStdin();
    void testParseUnlockRejectsPasswordArgument();

    // --- parseCommand: window control ---
    void testParseActivateMissingTarget();
    void testParseActivate();
    void testParseCloseMissingTarget();
    void testParseClose();
    void testParseMinimizeMissingTarget();
    void testParseMinimize();
    void testParseMaximizeMissingTarget();
    void testParseMaximize();
    void testParseFullscreenMissingTarget();
    void testParseFullscreen();

    // --- parseCommand: move / resize / workspace ---
    void testParseMoveMissingTarget();
    void testParseMoveTooFewArgs();
    void testParseMove();
    void testParseResizeMissingTarget();
    void testParseResizeTooFewArgs();
    void testParseResize();
    void testParseWorkspaceMissingTarget();
    void testParseWorkspaceTooFewArgs();
    void testParseWorkspace();

    // --- parseCommand: move-cursor ---
    void testParseMoveCursorTooFewArgs();
    void testParseMoveCursor();
    void testParseMoveCursorNegative();

    // --- parseCommand: event ---
    void testParseEventNoSub();
    void testParseEventUnknownSub();
    void testParseEventMotionTooFewArgs();
    void testParseEventMotion();
    void testParseEventScroll();
    void testParseEventButtonTooFewArgs();
    void testParseEventButtonUnknown();
    void testParseEventButtonNamed();
    void testParseEventButtonRaw();
    void testParseEventButtonWithAction();
    void testParseEventButtonDefaultAction();
    void testParseEventKeyTooFewArgs();
    void testParseEventKeyUnknown();
    void testParseEventKeyNamed();
    void testParseEventKeyRaw();
    void testParseEventKeyWithAction();
    void testParseEventKeyDefaultAction();

    // --- parseCommand: screenshot ---
    void testParseScreenshotNoSub();
    void testParseScreenshotUnknownTarget();
    void testParseScreenshotOutputNoArgs();
    void testParseScreenshotOutputWithName();
    void testParseScreenshotOutputWithNameAndFile();
    void testParseScreenshotOutputEmptyName();
    void testParseScreenshotOutputCompose();
    void testParseScreenshotOutputLayer();
    void testParseScreenshotOutputLayerNeedsIndex();
    void testParseScreenshotOutputLayerAndCompose();
    void testParseScreenshotOutputUnknownOption();
    void testParseScreenshotOutputTooManyArgs();
    void testParseScreenshotWindowTooFewArgs();
    void testParseScreenshotWindow();
    void testParseScreenshotWindowWithFile();
    // --- parseCommand: damage diagnostics ---
    void testParseDamageMissingSubcommand();
    void testParseDamageHighlight();
    void testParseDamageHighlightInvalid();
    void testParseDamageHighlightColor();
    void testParseDamageHighlightOutlineColor();
    void testParseDamageHighlightFade();
    void testParseDamageTracking();
    void testParseDamageTrackingInvalid();
    void testParseDamageRecord();
    void testParseDamageRecordRequiresOutputAndDirectory();
    void testParseDamageStop();

    // --- parseCommand: live commands (top/events/watch) ---
    void testParseTopDefault();
    void testParseTopCustomInterval();
    void testParseTopInvalidInterval();
    void testParseEventsDefault();
    void testParseEventsCustomInterval();
    void testParseEventsInvalidInterval();
    void testParseWatchMissingId();
    void testParseWatch();
    void testParseWatchWithInterval();
    void testParseWatchInvalidInterval();
    void testParseSceneNoArgs();
    void testParseSceneWindow();
    void testParseSceneItem();
    void testParseSceneTooManyArgs();

    // --- parseCommand: log (runtime logging rules) ---
    void testParseLogShow();
    void testParseLogShowCategory();
    void testParseLogSet();
    void testParseLogSetSeveralArgs();
    void testParseLogSetNoRules();
    void testParseLogSetEmptyRule();
    void testParseLogEmptyCategory();
    void testParseLogReset();
    void testParseLogResetExtraArg();
    void testParseLogLevelShorthand();
    void testParseLogLevelCaseInsensitive();
    void testParseLogUnknownArgument();
    void testLogRulesForLevel();
    void testLogRulesForLevelUnknown();
    void testLogRulesAcceptedByQt();
    void testParseLogRuleWildcard();
    void testParseLogRuleList();
    void testMergeLogRules();

    // --- parseCommand: unknown command ---
    void testParseUnknownCommand();

    // --- parseCommand: listen (HTTP/WebSocket server) ---
    void testParseListenDefault();
    void testParseListenCustomPort();
    void testParseListenCustomHost();
    void testParseListenCustomBoth();
    void testParseListenInvalidPortLow();
    void testParseListenInvalidPortHigh();
    void testParseListenUnknownArg();
    void testParseListenPortNoValue();
    void captureFailureReportsNoImage();
    void terminationSignalQuitsEventLoop();

private:
    // Only used when the machine's XDG_RUNTIME_DIR is not writable: the socket
    // directory resolution reads it once per process.
    QTemporaryDir m_runtimeDir;
    // The global service's own debug directory; a real one is /run/treeland-debug
    // and needs root, so the tests point $TREELAND_DEBUG_DIR here.
    QTemporaryDir m_debugDir;
};

// ---------------------------------------------------------------------------
// Pure-helper tests (unchanged from original coverage)
// ---------------------------------------------------------------------------

void TreelandDebugTest::testStateNameKnownStates()
{
    QCOMPARE(stateName(0), QStringLiteral("Normal"));
    QCOMPARE(stateName(1), QStringLiteral("Maximized"));
    QCOMPARE(stateName(2), QStringLiteral("Fullscreen"));
    QCOMPARE(stateName(3), QStringLiteral("Tiling"));
}

void TreelandDebugTest::testFormatDuration()
{
    QCOMPARE(formatDuration(0), QStringLiteral("0.0s"));
    QCOMPARE(formatDuration(4200), QStringLiteral("4.2s"));
    // 59.95s+ rounds up into the minute format instead of "60.0s".
    QCOMPARE(formatDuration(59949), QStringLiteral("59.9s"));
    QCOMPARE(formatDuration(59999), QStringLiteral("1m00s"));
    QCOMPARE(formatDuration(61000), QStringLiteral("1m01s"));
    QCOMPARE(formatDuration(3599000), QStringLiteral("59m59s"));
    QCOMPARE(formatDuration(3599999), QStringLiteral("1h00m"));
    QCOMPARE(formatDuration(3661000), QStringLiteral("1h01m"));
}

void TreelandDebugTest::testOutputsLabel()
{
    // The frame-pacing output is marked with '+', which cannot be confused
    // with the '*' these views use for the active window.
    QCOMPARE(outputsLabel({ QStringLiteral("eDP-1") }, QStringLiteral("eDP-1"), QStringLiteral("eDP-1")),
             QStringLiteral("+eDP-1"));
    QCOMPARE(outputsLabel({ QStringLiteral("eDP-1"), QStringLiteral("HDMI-A-1") },
                          QStringLiteral("HDMI-A-1"), QStringLiteral("eDP-1")),
             QStringLiteral("eDP-1,+HDMI-A-1"));
    // No known outputs: fall back to the owner output the compositor picked.
    QCOMPARE(outputsLabel({}, QStringLiteral("HDMI-A-1"), QStringLiteral("eDP-1")),
             QStringLiteral("eDP-1"));
    // Pacing output outside the list: nothing is marked.
    QCOMPARE(outputsLabel({ QStringLiteral("eDP-1"), QStringLiteral("HDMI-A-1") },
                          QStringLiteral("DP-1"), QStringLiteral("eDP-1")),
             QStringLiteral("eDP-1,HDMI-A-1"));
}

void TreelandDebugTest::testStateNameUnknown()
{
    QCOMPARE(stateName(99), QStringLiteral("Unknown(99)"));
    QCOMPARE(stateName(-1), QStringLiteral("Unknown(-1)"));
}

void TreelandDebugTest::testShellTypeName()
{
    // The order is SurfaceWrapper::Type as serialised in WindowInfo::type.
    QCOMPARE(shellTypeName(0), QStringLiteral("xdg-toplevel"));
    QCOMPARE(shellTypeName(1), QStringLiteral("xdg-popup"));
    QCOMPARE(shellTypeName(2), QStringLiteral("xwayland"));
    QCOMPARE(shellTypeName(3), QStringLiteral("layer-shell"));
    QCOMPARE(shellTypeName(4), QStringLiteral("input-popup"));
    QCOMPARE(shellTypeName(5), QStringLiteral("lock-screen"));
    QCOMPARE(shellTypeName(6), QStringLiteral("splash-screen"));
    // A newer compositor may add types; an old client must still print something.
    QCOMPARE(shellTypeName(7), QStringLiteral("unknown(7)"));
}

void TreelandDebugTest::testFormatGeometry()
{
    // x11 -geometry order: WxH+X+Y.
    QCOMPARE(formatGeometry(QRectF(100, 50, 800, 600)), QStringLiteral("800x600+100+50"));
    QCOMPARE(formatGeometry(QRectF(0, 0, 0, 0)), QStringLiteral("0x0+0+0"));
    // A window left of/above the layout origin keeps the coordinate's sign.
    QCOMPARE(formatGeometry(QRectF(-10, -20, 100, 200)), QStringLiteral("100x200-10-20"));
    // Fractional geometry is rounded, not printed with a decimal point.
    QCOMPARE(formatGeometry(QRectF(1.4, 2.6, 10.5, 20.4)), QStringLiteral("11x20+1+3"));
}

void TreelandDebugTest::testButtonCodeNamed()
{
    bool ok = false;
    QCOMPARE(buttonCode(QStringLiteral("left"), &ok), 0x110);
    QVERIFY(ok);
    QCOMPARE(buttonCode(QStringLiteral("right"), &ok), 0x111);
    QVERIFY(ok);
    QCOMPARE(buttonCode(QStringLiteral("middle"), &ok), 0x112);
    QVERIFY(ok);
    // Names are case-insensitive.
    QCOMPARE(buttonCode(QStringLiteral("LEFT"), &ok), 0x110);
    QVERIFY(ok);
}

void TreelandDebugTest::testButtonCodeRaw()
{
    bool ok = false;
    // buttonCode passes raw codes through QString::toInt (base 10), so use
    // decimal values; hex prefixes like "0x113" are not recognized here.
    QCOMPARE(buttonCode(QStringLiteral("275"), &ok), 275); // 0x113 == 275
    QVERIFY(ok);
    QCOMPARE(buttonCode(QStringLiteral("277"), &ok), 277);
    QVERIFY(ok);
}

void TreelandDebugTest::testButtonCodeUnknown()
{
    bool ok = true;
    QCOMPARE(buttonCode(QStringLiteral("foobar"), &ok), 0);
    QVERIFY(!ok);
}

void TreelandDebugTest::testKeyCodeNamed()
{
    bool ok = false;
    // keyCode() now returns Qt::Key enum values resolved via QMetaEnum.
    QCOMPARE(keyCode(QStringLiteral("Escape"), &ok), static_cast<int>(Qt::Key_Escape));
    QVERIFY(ok);
    QCOMPARE(keyCode(QStringLiteral("Return"), &ok), static_cast<int>(Qt::Key_Return));
    QVERIFY(ok);
    QCOMPARE(keyCode(QStringLiteral("Space"), &ok), static_cast<int>(Qt::Key_Space));
    QVERIFY(ok);
    QCOMPARE(keyCode(QStringLiteral("Up"), &ok), static_cast<int>(Qt::Key_Up));
    QVERIFY(ok);
    QCOMPARE(keyCode(QStringLiteral("F12"), &ok), static_cast<int>(Qt::Key_F12));
    QVERIFY(ok);
}

void TreelandDebugTest::testKeyCodeRaw()
{
    bool ok = false;
    QCOMPARE(keyCode(QStringLiteral("200"), &ok), 200);
    QVERIFY(ok);
}

void TreelandDebugTest::testKeyCodeUnknown()
{
    bool ok = true;
    QCOMPARE(keyCode(QStringLiteral("nonexistent"), &ok), 0);
    QVERIFY(!ok);
}

void TreelandDebugTest::testKeyCodeCaseInsensitive()
{
    bool ok = false;
    // Case-insensitive matching: "ESCAPE" and "enter" should also work.
    QCOMPARE(keyCode(QStringLiteral("ESCAPE"), &ok), static_cast<int>(Qt::Key_Escape));
    QVERIFY(ok);
    QCOMPARE(keyCode(QStringLiteral("enter"), &ok), static_cast<int>(Qt::Key_Enter));
    QVERIFY(ok);
}

void TreelandDebugTest::testSaveCaptureExplicitPath()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("capture.png");
    const QByteArray data("PNG-fake-bytes");
    const QString saved = saveCapture(data, path);
    QCOMPARE(saved, path);
    QFile f(path);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), data);
}

void TreelandDebugTest::testSaveCaptureAddsPngSuffix()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString base = dir.filePath("noext");
    const QByteArray data("data");
    const QString saved = saveCapture(data, base);
    QVERIFY(saved.endsWith(QStringLiteral(".png")));
    QVERIFY(QFile::exists(saved));
}

void TreelandDebugTest::testSaveCaptureEmptyData()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("empty.png");
    const QString saved = saveCapture(QByteArray(), path);
    QVERIFY(saved.isEmpty());
    QVERIFY(!QFile::exists(path));
}

void TreelandDebugTest::testSaveCaptureAutoPath()
{
    const QByteArray data("autodata");
    const QString saved = saveCapture(data, QString());
    QVERIFY(!saved.isEmpty());
    QVERIFY(saved.startsWith(QStringLiteral("/tmp/treeland-debug-")));
    QVERIFY(saved.endsWith(QStringLiteral(".png")));
    QVERIFY(QFile::exists(saved));
    QFile::remove(saved);
}

void TreelandDebugTest::testPointToJson()
{
    const auto obj = pointToJson(QPointF(1.5, -2.0));
    QCOMPARE(obj.value("x").toDouble(), 1.5);
    QCOMPARE(obj.value("y").toDouble(), -2.0);
}

void TreelandDebugTest::testRectToJson()
{
    const auto obj = rectToJson(QRectF(10, 20, 300, 400));
    QCOMPARE(obj.value("x").toDouble(), 10.0);
    QCOMPARE(obj.value("y").toDouble(), 20.0);
    QCOMPARE(obj.value("width").toDouble(), 300.0);
    QCOMPARE(obj.value("height").toDouble(), 400.0);
}

void TreelandDebugTest::testRectsToJson()
{
    // A region is a set of boxes, so it must serialise as an array of rects
    // and an empty region as an empty array.
    QVERIFY(rectsToJson(QRegion()).isEmpty());

    const auto array = rectsToJson(QRegion(0, 0, 8, 8) + QRegion(20, 8, 4, 2));
    QCOMPARE(array.size(), 2);
    const auto first = array.at(0).toObject();
    QCOMPARE(first.value("x").toDouble(), 0.0);
    QCOMPARE(first.value("width").toDouble(), 8.0);
    const auto second = array.at(1).toObject();
    QCOMPARE(second.value("x").toDouble(), 20.0);
    QCOMPARE(second.value("y").toDouble(), 8.0);
    QCOMPARE(second.value("height").toDouble(), 2.0);
}

void TreelandDebugTest::testFormatRegionEmpty()
{
    // An empty region is not "no boxes to show", it is a meaningful state
    // (input: accepts nothing; opaque: no opaque area declared), so it must not
    // render as an empty string.
    QCOMPARE(formatRegion(QRegion()), QStringLiteral("(empty)"));
}

void TreelandDebugTest::testFormatRegionAtLimit()
{
    QRegion region;
    for (int i = 0; i < 8; ++i)
        region += QRect(0, i * 2, 10, 1);
    const QString text = formatRegion(region);
    QCOMPARE(text.count(QLatin1Char('[')), 8);
    QVERIFY(!text.contains(QLatin1String("more")));
    QVERIFY(text.startsWith(QLatin1String("[0,0 10x1],[0,2 10x1]")));
}

void TreelandDebugTest::testFormatRegionOverLimit()
{
    QRegion region;
    for (int i = 0; i < 9; ++i)
        region += QRect(0, i * 2, 10, 1);
    const QString text = formatRegion(region);
    QCOMPARE(text.count(QLatin1Char('[')), 8);
    QVERIFY(text.endsWith(QLatin1String("(+1 more)")));
}

void TreelandDebugTest::testParseLogLevel()
{
    bool ok = false;
    QCOMPARE(parseLogLevel(QStringLiteral("debug"), &ok), LogLevel::Debug);
    QVERIFY(ok);
    QCOMPARE(parseLogLevel(QStringLiteral("INFO"), &ok), LogLevel::Info);
    QVERIFY(ok);
    QCOMPARE(parseLogLevel(QStringLiteral("warning"), &ok), LogLevel::Warning);
    QVERIFY(ok);
    QCOMPARE(parseLogLevel(QStringLiteral("error"), &ok), LogLevel::Error);
    QVERIFY(ok);
    // An unknown level is rejected so --log-level can name the alternatives.
    QCOMPARE(parseLogLevel(QStringLiteral("verbose"), &ok), LogLevel::Info);
    QVERIFY(!ok);
    QCOMPARE(parseLogLevel(QString(), &ok), LogLevel::Info);
    QVERIFY(!ok);
}

// ---------------------------------------------------------------------------
// polkit prompt location
// ---------------------------------------------------------------------------

void TreelandDebugTest::testPolkitPromptMode()
{
    const QString wayland = QStringLiteral("wayland");
    const QString x11 = QStringLiteral("x11");
    const QString tty = QStringLiteral("tty");

    // A forced choice wins over what the session looks like.
    QVERIFY(polkitPromptMode(true, false, true, wayland, false) == PolkitPrompt::Terminal);
    QVERIFY(polkitPromptMode(false, true, true, tty, true) == PolkitPrompt::Graphical);
    // ...but --tui cannot prompt without a controlling terminal.
    QVERIFY(polkitPromptMode(true, false, false, tty, true) == PolkitPrompt::NoTerminal);
    QVERIFY(polkitPromptMode(false, true, false, tty, true) == PolkitPrompt::Graphical);

    // A graphical session has its own agent, even when the command came from a
    // terminal window inside it.
    QVERIFY(polkitPromptMode(false, false, true, wayland, false) == PolkitPrompt::Graphical);
    QVERIFY(polkitPromptMode(false, false, true, x11, false) == PolkitPrompt::Graphical);
    // A tty session (VT login, serial console) or an ssh session prompts on its
    // own terminal; the session type is what tells them apart from a desktop.
    QVERIFY(polkitPromptMode(false, false, true, tty, false) == PolkitPrompt::Terminal);
    QVERIFY(polkitPromptMode(false, false, true, tty, true) == PolkitPrompt::Terminal);
    QVERIFY(polkitPromptMode(false, false, true, QString(), false) == PolkitPrompt::Terminal);
    // No terminal at all: a remote caller gets told to use `ssh -t`, a local one
    // keeps the desktop agent.
    QVERIFY(polkitPromptMode(false, false, false, tty, true) == PolkitPrompt::NoTerminal);
    QVERIFY(polkitPromptMode(false, false, false, tty, false) == PolkitPrompt::Graphical);
    QVERIFY(polkitPromptMode(false, false, false, wayland, true) == PolkitPrompt::Graphical);
}

// ---------------------------------------------------------------------------
// REPL completion
// ---------------------------------------------------------------------------

void TreelandDebugTest::testCompletionCommandWords()
{
    // An empty line offers every command the REPL accepts.
    QCOMPARE(completionCandidates({ QString() }), debugCommandNames());
    QVERIFY(debugCommandNames().contains(QStringLiteral("event")));
    QVERIFY(debugCommandNames().contains(QStringLiteral("damage")));
    QVERIFY(debugCommandNames().contains(QStringLiteral("buffernodes")));
    QVERIFY(debugCommandNames().contains(QStringLiteral("quit")));
}

void TreelandDebugTest::testCompletionCommandPrefix()
{
    QCOMPARE(completionCandidates({ QStringLiteral("scr") }),
             QStringList{ QStringLiteral("screenshot") });
    // Prefix matching keeps the declared order.
    QCOMPARE(completionCandidates({ QStringLiteral("e") }),
             (QStringList{ QStringLiteral("event"), QStringLiteral("events"),
                           QStringLiteral("exit") }));
    QVERIFY(completionCandidates({ QStringLiteral("nosuchcommand") }).isEmpty());
}

void TreelandDebugTest::testCompletionFirstArgument()
{
    // A trailing space means the word being completed is empty, which offers
    // the whole set for the command that has one.
    QCOMPARE(completionCandidates({ QStringLiteral("event"), QString() }),
             (QStringList{ QStringLiteral("motion"), QStringLiteral("button"),
                           QStringLiteral("scroll"), QStringLiteral("key") }));
    QCOMPARE(completionCandidates({ QStringLiteral("screenshot"), QString() }),
             (QStringList{ QStringLiteral("output"), QStringLiteral("window") }));
    QCOMPARE(completionCandidates({ QStringLiteral("debug"), QString() }),
             (QStringList{ QStringLiteral("on"), QStringLiteral("off"),
                           QStringLiteral("status") }));
    QCOMPARE(completionCandidates({ QStringLiteral("listen"), QString() }),
             (QStringList{ QStringLiteral("--port"), QStringLiteral("--host") }));
    QCOMPARE(completionCandidates({ QStringLiteral("damage"), QString() }),
             (QStringList{ QStringLiteral("highlight"), QStringLiteral("tracking"),
                           QStringLiteral("record"), QStringLiteral("stop") }));
    // `log` adds the compositor's category list to its own word.
    QVERIFY(!logCategoryCandidates().isEmpty());
    QCOMPARE(completionCandidates({ QStringLiteral("log"), QString() }),
             (QStringList{ QStringLiteral("reset"), QStringLiteral("show") }
              + logCategoryCandidates()));
}

void TreelandDebugTest::testCompletionFirstArgumentPrefix()
{
    QCOMPARE(completionCandidates({ QStringLiteral("event"), QStringLiteral("bu") }),
             QStringList{ QStringLiteral("button") });
    QVERIFY(completionCandidates({ QStringLiteral("event"), QStringLiteral("zz") }).isEmpty());
}

void TreelandDebugTest::testCompletionFreeFormArguments()
{
    // Window ids, coordinates and paths are not guessable, so nothing is
    // offered for them -- and the second word of a command that takes none.
    QVERIFY(completionCandidates({ QStringLiteral("activate"), QString() }).isEmpty());
    QVERIFY(completionCandidates({ QStringLiteral("tree"), QString() }).isEmpty());
    QVERIFY(completionCandidates({ QStringLiteral("buffernodes"), QString() }).isEmpty());
    QVERIFY(completionCandidates({ QStringLiteral("move"), QStringLiteral("42") }).isEmpty());
}

void TreelandDebugTest::testCompletionSubcommandArguments()
{
    // Fixed words are offered past the first argument wherever parseCommand()
    // takes them: the buttons and actions of `event`, the options of
    // `screenshot output`, the actions of `damage` and `login`'s flag.
    QCOMPARE(completionCandidates({ QStringLiteral("event"), QStringLiteral("button"), QString() }),
             (QStringList{ QStringLiteral("left"), QStringLiteral("right"),
                           QStringLiteral("middle") }));
    QCOMPARE(completionCandidates({ QStringLiteral("event"), QStringLiteral("button"),
                                    QStringLiteral("right"), QString() }),
             (QStringList{ QStringLiteral("press"), QStringLiteral("release"),
                           QStringLiteral("click") }));
    QCOMPARE(completionCandidates({ QStringLiteral("event"), QStringLiteral("key"),
                                    QStringLiteral("a"), QString() }),
             (QStringList{ QStringLiteral("press"), QStringLiteral("release"),
                           QStringLiteral("tap") }));
    QCOMPARE(completionCandidates({ QStringLiteral("screenshot"), QStringLiteral("output"),
                                    QString() }),
             (QStringList{ QStringLiteral("--compose"), QStringLiteral("--layer") }));
    QCOMPARE(completionCandidates({ QStringLiteral("damage"), QStringLiteral("highlight"),
                                    QString() }),
             (QStringList{ QStringLiteral("on"), QStringLiteral("off"),
                           QStringLiteral("color"), QStringLiteral("outline-color"),
                           QStringLiteral("fade") }));
    QCOMPARE(completionCandidates({ QStringLiteral("damage"), QStringLiteral("tracking"),
                                    QString() }),
             (QStringList{ QStringLiteral("on"), QStringLiteral("off") }));
    QCOMPARE(completionCandidates({ QStringLiteral("login"), QStringLiteral("bob"), QString() }),
             QStringList{ QStringLiteral("--password-stdin") });
    // A free-form value still offers nothing, and past a fixed word the words
    // parseCommand() no longer takes are not offered either.
    QVERIFY(completionCandidates({ QStringLiteral("listen"), QStringLiteral("--port"),
                                   QStringLiteral("8080"), QString() }).isEmpty());
    QVERIFY(completionCandidates({ QStringLiteral("damage"), QStringLiteral("highlight"),
                                   QStringLiteral("color"), QString() }).isEmpty());
    QVERIFY(completionCandidates({ QStringLiteral("event"), QStringLiteral("button"),
                                   QStringLiteral("left"), QStringLiteral("click"),
                                   QString() }).isEmpty());
}

void TreelandDebugTest::testCompletionLogCategories()
{
    // The categories are suggestions only: parseCommand() still takes an unknown
    // one, so this list can be a snapshot of the two source trees.
    const QStringList categories = logCategoryCandidates();
    QVERIFY(categories.size() > 50);
    for (const QString &category : categories) {
        QVERIFY2(category.startsWith(QStringLiteral("treeland."))
                     || category.startsWith(QStringLiteral("waylib.")),
                 qPrintable(category));
    }

    QCOMPARE(completionCandidates({ QStringLiteral("log"), QStringLiteral("treeland.input") }),
             (QStringList{ QStringLiteral("treeland.input"),
                           QStringLiteral("treeland.input.gestures"),
                           QStringLiteral("treeland.input.keyboard.state.notify"),
                           QStringLiteral("treeland.input.manager") }));
    // Nothing but `reset` is spelled out: everything else is a category or a rule.
    QCOMPARE(completionCandidates({ QStringLiteral("log"), QStringLiteral("res") }),
             QStringList{ QStringLiteral("reset") });
    QVERIFY(completionCandidates({ QStringLiteral("log"), QStringLiteral("zz") }).isEmpty());
}

void TreelandDebugTest::testCompletionLogRules()
{
    // A single rule is one word, so the type and then the value are completed
    // inside it: `log treeland.input.` offers `debug=true` and friends.
    QCOMPARE(logRuleCandidates(QStringLiteral("treeland.input.")),
             (QStringList{ QStringLiteral("treeland.input.debug=true"),
                           QStringLiteral("treeland.input.debug=false"),
                           QStringLiteral("treeland.input.info=true"),
                           QStringLiteral("treeland.input.info=false"),
                           QStringLiteral("treeland.input.warning=true"),
                           QStringLiteral("treeland.input.warning=false"),
                           QStringLiteral("treeland.input.critical=true"),
                           QStringLiteral("treeland.input.critical=false") }));
    QCOMPARE(logRuleCandidates(QStringLiteral("treeland.input.w")),
             (QStringList{ QStringLiteral("treeland.input.warning=true"),
                           QStringLiteral("treeland.input.warning=false") }));
    // Past the `=`, the value is all that is left to type.
    QCOMPARE(logRuleCandidates(QStringLiteral("treeland.input.debug=t")),
             QStringList{ QStringLiteral("treeland.input.debug=true") });
    QCOMPARE(logRuleCandidates(QStringLiteral("treeland.input.debug=")),
             (QStringList{ QStringLiteral("treeland.input.debug=true"),
                           QStringLiteral("treeland.input.debug=false") }));
    // A wildcard category is not on the category list, but its rule still completes.
    QCOMPARE(logRuleCandidates(QStringLiteral("treeland.*.")).size(), 8);
    // completionCandidates() appends those rule words to the category list, so the
    // word being typed can finish either way.
    QVERIFY(completionCandidates({ QStringLiteral("log"),
                                   QStringLiteral("treeland.input.debug=t") })
                .contains(QStringLiteral("treeland.input.debug=true")));
    // A word that cannot hold a rule offers nothing extra.
    QVERIFY(logRuleCandidates(QStringLiteral("treeland")).isEmpty());
    QVERIFY(logRuleCandidates(QStringLiteral("q")).isEmpty());
}

void TreelandDebugTest::testCompletionLogLevels()
{
    // After a category comes the level, from the same table parseLogLevel() reads.
    QCOMPARE(completionCandidates({ QStringLiteral("log"), QStringLiteral("treeland.surface"),
                                    QString() }),
             logLevelCandidates());
    QCOMPARE(completionCandidates({ QStringLiteral("log"), QStringLiteral("treeland.surface"),
                                    QStringLiteral("de") }),
             QStringList{ QStringLiteral("debug") });
    // After reset comes no argument at all.
    QVERIFY(completionCandidates({ QStringLiteral("log"), QStringLiteral("reset"), QString() })
                .isEmpty());
}

void TreelandDebugTest::testLogCategoryList()
{
    // The embedded list is the file the shell scripts read, not a copy of it.
    QFile file(
        QStringLiteral(TREELAND_DEBUG_SOURCE_DIR "/completions/treeland-debug-categories.txt"));
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    QStringList fromFile;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QString name = line.trimmed();
        if (!name.isEmpty() && !name.startsWith(QLatin1Char('#')))
            fromFile.append(name);
    }
    QVERIFY(!fromFile.isEmpty());
    QCOMPARE(logCategoryCandidates(), fromFile);
    // Listed once each: a duplicate would only make the list longer.
    const QSet<QString> unique(fromFile.cbegin(), fromFile.cend());
    QCOMPARE(unique.size(), fromFile.size());
}

void TreelandDebugTest::testCommandNamesAcceptedByParseCommand()
{
    // Keep debugCommandNames() and parseCommand() in sync: every listed word is
    // either a parsed command or one of the three REPL-only words.
    const QStringList replOnly{ QStringLiteral("debug"), QStringLiteral("exit"),
                                QStringLiteral("quit") };
    for (const QString &name : debugCommandNames()) {
        const ParseResult r = parseCommand(name, {});
        if (replOnly.contains(name)) {
            // Not a one-shot command, so parseCommand() rejects it on purpose.
            QVERIFY2(r.error.contains(QLatin1String("unknown command")), qPrintable(name));
        } else {
            QVERIFY2(!r.error.contains(QLatin1String("unknown command")), qPrintable(name));
        }
    }
}

void TreelandDebugTest::testCompleteLineUnique()
{
    // A unique candidate is filled in whole and followed by a space, with the
    // cursor left after it.
    const CompletionEdit edit = completeLine(QStringLiteral("tre"), 3);
    QCOMPARE(edit.line, QStringLiteral("tree "));
    QCOMPARE(edit.cursor, 5);
    QVERIFY(edit.list.isEmpty());
}

void TreelandDebugTest::testCompleteLineCommonPrefix()
{
    // Several candidates insert the part they share, and nothing is listed.
    const CompletionEdit edit = completeLine(QStringLiteral("eve"), 3);
    QCOMPARE(edit.line, QStringLiteral("event"));
    QCOMPARE(edit.cursor, 5);
    QVERIFY(edit.list.isEmpty());
}

void TreelandDebugTest::testCompleteLineListsCandidates()
{
    // Nothing new to insert: the line stays put and the candidates come back
    // for the caller to print.
    const CompletionEdit edit = completeLine(QStringLiteral("e"), 1);
    QCOMPARE(edit.line, QStringLiteral("e"));
    QCOMPARE(edit.cursor, 1);
    QCOMPARE(edit.list, (QStringList{ QStringLiteral("event"), QStringLiteral("events"),
                                      QStringLiteral("exit") }));
}

void TreelandDebugTest::testCompleteLineMidLine()
{
    // The word before the cursor is the one completed; the rest of the line is
    // kept, and no second space is added before it.
    const CompletionEdit edit = completeLine(QStringLiteral("screenshot wi 42"), 13);
    QCOMPARE(edit.line, QStringLiteral("screenshot window 42"));
    QCOMPARE(edit.cursor, 17);
    QVERIFY(edit.list.isEmpty());
}

void TreelandDebugTest::testCompleteLineInsideWord()
{
    // Completing in the middle of a word would insert a longer candidate before
    // the rest of it and split the word in two, so it leaves the line alone.
    const CompletionEdit edit = completeLine(QStringLiteral("eve"), 1);
    QCOMPARE(edit.line, QStringLiteral("eve"));
    QCOMPARE(edit.cursor, 1);
    QVERIFY(edit.list.isEmpty());
}

void TreelandDebugTest::testCompleteLineNoCandidates()
{
    // A free-form argument and an unknown word both leave the line untouched.
    for (const QString &line : { QStringLiteral("activate "), QStringLiteral("zzz") }) {
        const CompletionEdit edit = completeLine(line, int(line.size()));
        QCOMPARE(edit.line, line);
        QCOMPARE(edit.cursor, int(line.size()));
        QVERIFY(edit.list.isEmpty());
    }
}

// ---------------------------------------------------------------------------
// Shell completion scripts vs. the command table
// ---------------------------------------------------------------------------

namespace {

// completions/ spells the command table out once per shell, in that shell's own
// syntax, so each file needs its own reader. The test below compares what they
// list with debugCommandNames()/fixedArgumentCandidates(), so adding a command or
// a fixed argument at any depth without updating the scripts fails here instead of
// drifting silently. The `log` category list is a data file instead (see
// completions/treeland-debug-categories.txt), so the scripts only point at it.
struct ScriptCompletions
{
    QStringList commands;
    QList<QPair<QStringList, QStringList>> fixedTable;
};

QStringList matches(const QRegularExpression &regex, const QString &text, int group)
{
    QStringList found;
    auto it = regex.globalMatch(text);
    while (it.hasNext())
        found.append(it.next().captured(group));
    return found;
}

QStringList words(const QString &text)
{
    return text.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
}

// All three scripts spell the fixed words out the same way: one rule per line
// in `_treeland_debug_fixed_table` as `<typed words>|<next words>`, where `*`
// stands for one free-form argument and a trailing `**` for any tail.
QList<QPair<QStringList, QStringList>> readFixedTable(const QString &script)
{
    QList<QPair<QStringList, QStringList>> table;
    const auto match = QRegularExpression(
        QStringLiteral("_treeland_debug_fixed_table[= ]+'([^']*)'")).match(script);
    if (!match.hasMatch())
        return table;
    const QStringList lines = match.captured(1).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;
        const int bar = trimmed.indexOf(QLatin1Char('|'));
        if (bar <= 0)
            continue;
        table.append({ words(trimmed.left(bar)), words(trimmed.mid(bar + 1)) });
    }
    return table;
}

// What a script would offer for the words already typed, using the same
// single-match rule as the shell helper functions: the first rule whose path
// matches the typed words and whose length is reached wins.
QStringList tableCandidates(const QList<QPair<QStringList, QStringList>> &table,
                            const QStringList &typed)
{
    for (const auto &rule : table) {
        const QStringList &pattern = rule.first;
        const bool tail = !pattern.isEmpty() && pattern.last() == QLatin1String("**");
        const int count = pattern.size() - (tail ? 1 : 0);
        if (!tail && typed.size() != count)
            continue;
        if (typed.size() < count)
            continue;
        bool match = true;
        for (int i = 0; i < count; ++i) {
            if (pattern.at(i) != QLatin1String("*") && pattern.at(i) != typed.at(i)) {
                match = false;
                break;
            }
        }
        if (match)
            return rule.second;
    }
    return {};
}

ScriptCompletions bashCompletions(const QString &script)
{
    ScriptCompletions result;
    // _treeland_debug_commands='tree cursor ...'
    const auto commands = QRegularExpression(QStringLiteral("_treeland_debug_commands='([^']*)'"));
    const auto commandMatch = commands.match(script);
    if (commandMatch.hasMatch())
        result.commands = words(commandMatch.captured(1));
    result.fixedTable = readFixedTable(script);
    return result;
}

ScriptCompletions zshCompletions(const QString &script)
{
    ScriptCompletions result;
    // commands=( 'tree:Print the complete window tree' ... )
    result.commands = matches(QRegularExpression(QStringLiteral("^\\s*'([a-z][a-z-]*):"),
                                                 QRegularExpression::MultilineOption),
                              script, 1);
    result.fixedTable = readFixedTable(script);
    return result;
}

ScriptCompletions fishCompletions(const QString &script)
{
    ScriptCompletions result;
    result.commands = matches(
        QRegularExpression(QStringLiteral("-n '__fish_use_subcommand' -a ([a-z][a-z-]*)")), script, 1);
    result.fixedTable = readFixedTable(script);
    return result;
}

} // namespace

void TreelandDebugTest::testCompletionScriptsMatchCommandTable()
{
    // The REPL-only words are not one-shot commands, so the shell scripts leave
    // them out on purpose (see completions/treeland-debug).
    QStringList expectedCommands = debugCommandNames();
    expectedCommands.removeAll(QStringLiteral("exit"));
    expectedCommands.removeAll(QStringLiteral("quit"));

    struct Script
    {
        const char *file;
        ScriptCompletions (*read)(const QString &);
    };
    const Script scripts[] = {
        { "treeland-debug", &bashCompletions },
        { "_treeland-debug", &zshCompletions },
        { "treeland-debug.fish", &fishCompletions },
    };

    for (const Script &script : scripts) {
        const QString path = QStringLiteral(TREELAND_DEBUG_SOURCE_DIR "/completions/")
            + QString::fromLatin1(script.file);
        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), path.toUtf8().constData());
        const QString text = QString::fromUtf8(file.readAll());
        const ScriptCompletions parsed = script.read(text);
        QVERIFY2(!parsed.commands.isEmpty(), script.file);
        QCOMPARE(parsed.commands, expectedCommands);
        QVERIFY2(!parsed.fixedTable.isEmpty(), script.file);

        // Each script's table must resolve the same words as
        // fixedArgumentCandidates() for every path shape: the command alone,
        // one free-form word after it, and every first word followed by
        // free-form placeholders. `log` is the exception past its first word:
        // the scripts resolve its categories, single rules and levels in their
        // own branch, so only the verb is compared with the table.
        const QString free = QStringLiteral("value");
        auto check = [&](const QStringList &typed) {
            const QStringList expected = fixedArgumentCandidates(typed);
            const QStringList actual = tableCandidates(parsed.fixedTable, typed);
            QVERIFY2(actual == expected,
                     qPrintable(QString::fromLatin1(script.file) + QLatin1String(" `")
                                + typed.join(QLatin1Char(' ')) + QLatin1String("`: ")
                                + actual.join(QLatin1Char(' ')) + QLatin1String(" != ")
                                + expected.join(QLatin1Char(' '))));
        };
        for (const QString &command : debugCommandNames()) {
            check({ command });
            if (command == QLatin1String("log"))
                continue;
            const QStringList seconds = QStringList{ free } + firstArgumentCandidates(command);
            for (const QString &second : seconds) {
                check({ command, second });
                check({ command, second, free });
                check({ command, second, free, free });
            }
            check({ command, free, free });
        }
        check({ QStringLiteral("unknown"), free });

        // The categories are a data file the REPL embeds, so a script must read
        // it instead of keeping a private copy; the level words have no such file
        // and are spelled out, which this keeps honest.
        QVERIFY2(text.contains(QStringLiteral("treeland-debug-categories.txt")), script.file);
        QSet<QString> scriptWords;
        const QStringList rawWords =
            text.split(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]+")), Qt::SkipEmptyParts);
        for (const QString &word : rawWords)
            scriptWords.insert(word);
        for (const QString &level : logLevelCandidates())
            QVERIFY2(scriptWords.contains(level),
                     qPrintable(QString::fromLatin1(script.file) + QLatin1String(": ") + level));
        // So are the types a single rule completes; the category list is the only
        // thing that lives in the data file.
        for (const char *type : { "debug", "info", "warning", "critical" }) {
            QVERIFY2(scriptWords.contains(QString::fromLatin1(type)),
                     qPrintable(QString::fromLatin1(script.file) + QLatin1String(": ")
                                + QLatin1String(type)));
        }

        // What the checks above cannot see, because they only read text: whether
        // the shell resolves the path at completion time. These pin the zsh
        // mistakes that reading alone hides - FUNCTION_ARGZERO makes $0 the
        // function name, not the file, and `reset` takes no further argument, so
        // the level words must sit behind a guard.
        if (QString::fromLatin1(script.file) == QLatin1String("_treeland-debug")) {
            QVERIFY2(!text.contains(QStringLiteral("${0:A")), script.file);
            QVERIFY2(text.contains(QStringLiteral("reset) return 0")), script.file);
        }
    }
}

// ---------------------------------------------------------------------------
// treeland-debug socket naming / conflict avoidance
// ---------------------------------------------------------------------------

void TreelandDebugTest::initTestCase()
{
    // Keep socket tests off the machine's live debug directories.
    QVERIFY(m_debugDir.isValid());
    QVERIFY(qputenv("TREELAND_DEBUG_DIR", m_debugDir.path().toLocal8Bit()));

    if (treelandDebugSocketDir().isEmpty()) {
        QVERIFY(m_runtimeDir.isValid());
        QVERIFY(qputenv("XDG_RUNTIME_DIR", m_runtimeDir.path().toLocal8Bit()));
    }
    QVERIFY(!treelandDebugSocketDir().isEmpty());
}

void TreelandDebugTest::testSocketDefaultPath()
{
    // The socket is an absolute path in its selected dedicated directory, not a
    // bare name resolved against the client's potentially different TMPDIR.
    const QString dir = treelandDebugSocketDir();
    const QString name = treelandDebugDefaultSocketName();
    QVERIFY(!name.isEmpty());
    const QString path = dir + QLatin1Char('/') + name;
    QCOMPARE(QFileInfo(path).absolutePath(), dir);
    QCOMPARE(treelandDebugSocketPath(path), path);
    QCOMPARE(treelandDebugSocketPathForUrl(QStringLiteral("local:") + path), path);
}

void TreelandDebugTest::testDevelopmentSocketDirectoryUsesUidTemp()
{
#ifdef TREELAND_DEBUG_DEV_BUILD
    const QByteArray savedOverride = qgetenv("TREELAND_DEBUG_DIR");
    qunsetenv("TREELAND_DEBUG_DIR");
    const QString expected =
        QStringLiteral("/tmp/treeland-debug-%1").arg(static_cast<qulonglong>(::geteuid()));
    const QString dir = treelandDebugSocketDir();
    const QStringList dirs = treelandDebugSocketDirs();
    const QStringList urls = treelandDebugCandidateSocketUrls();
    struct stat st {};
    const bool statOk = ::lstat(QFile::encodeName(expected).constData(), &st) == 0;
    const QString socketPath =
        expected + QStringLiteral("/dev-access-test-%1").arg(::getpid());
    QFile socket(socketPath);
    const bool fileCreated = socket.open(QIODevice::WriteOnly);
    if (fileCreated)
        socket.close();
    const bool opened = fileCreated && treelandDebugSetSocketAccess(socketPath, true);
    struct stat socketSt {};
    const bool socketStatOk = ::stat(QFile::encodeName(socketPath).constData(), &socketSt) == 0;
    struct stat dirSt {};
    const bool dirStatOk = ::stat(QFile::encodeName(expected).constData(), &dirSt) == 0;
    const bool sealed = opened && treelandDebugSetSocketAccess(socketPath, false);
    QFile::remove(socketPath);
    if (savedOverride.isEmpty())
        qunsetenv("TREELAND_DEBUG_DIR");
    else
        qputenv("TREELAND_DEBUG_DIR", savedOverride);

    QCOMPARE(dir, expected);
    QVERIFY(statOk);
    QVERIFY(S_ISDIR(st.st_mode));
    QCOMPARE(st.st_uid, ::geteuid());
    QCOMPARE(st.st_mode & 0777, 0700);
    QVERIFY(fileCreated);
    QVERIFY(opened);
    QVERIFY(socketStatOk);
    QCOMPARE(socketSt.st_mode & 0777, 0600);
    QVERIFY(dirStatOk);
    QCOMPARE(dirSt.st_mode & 0777, 0700);
    QVERIFY(sealed);
    QCOMPARE(dirs.first(), expected);
    QVERIFY(urls.first().startsWith(QStringLiteral("local:") + expected + QLatin1Char('/')));
    QVERIFY(urls.first().endsWith(treelandDebugDefaultSocketName()));
    QVERIFY(urls.last().endsWith(treelandDebugReleaseSocketName()));
#else
    QSKIP("Development socket path is only used by Debug builds");
#endif
}

void TreelandDebugTest::testSocketFallsBackWhenGlobalDirectoryIsNotSearchable()
{
    const QByteArray savedMode = qgetenv("TREELAND_RUN_MODE");
    const QByteArray savedRuntime = qgetenv("XDG_RUNTIME_DIR");
    const QFile::Permissions originalPermissions = QFileInfo(m_debugDir.path()).permissions();
    QVERIFY(m_runtimeDir.isValid());
    QVERIFY(qputenv("XDG_RUNTIME_DIR", m_runtimeDir.path().toLocal8Bit()));
    QVERIFY(QFile::setPermissions(m_debugDir.path(),
                                  QFile::ReadOwner | QFile::WriteOwner));
    qunsetenv("TREELAND_RUN_MODE");

    // The fixture has owner read/write but no execute bits. Check the mode as
    // well as QFileInfo's effective access result, which differs when run as root.
    const QString selectedDir = treelandDebugSocketDir();

    QVERIFY(QFile::setPermissions(m_debugDir.path(), originalPermissions));
    if (savedRuntime.isEmpty())
        qunsetenv("XDG_RUNTIME_DIR");
    else
        qputenv("XDG_RUNTIME_DIR", savedRuntime);
    if (savedMode.isEmpty())
        qunsetenv("TREELAND_RUN_MODE");
    else
        qputenv("TREELAND_RUN_MODE", savedMode);

    QCOMPARE(selectedDir, m_runtimeDir.path());

    QVERIFY(QFile::setPermissions(m_debugDir.path(), originalPermissions));
    if (savedRuntime.isEmpty())
        qunsetenv("XDG_RUNTIME_DIR");
    else
        qputenv("XDG_RUNTIME_DIR", savedRuntime);
    if (savedMode.isEmpty())
        qunsetenv("TREELAND_RUN_MODE");
    else
        qputenv("TREELAND_RUN_MODE", savedMode);
}
void TreelandDebugTest::testCompositorSocketDiscovery()
{
#ifdef TREELAND_DEBUG_DEV_BUILD
    if (::geteuid() != 0)
        QSKIP("Cross-UID discovery requires root");

    const uid_t uid = 1000000u + static_cast<uid_t>(::getpid());
    const QString dir = QStringLiteral("/tmp/treeland-debug-%1").arg(uid);
    const QByteArray path = QFile::encodeName(dir);
    QVERIFY(::mkdir(path.constData(), 0700) == 0);
    const int fd = ::open(path.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    const QByteArray saved = qgetenv("TREELAND_DEBUG_DIR");
    const auto cleanup = qScopeGuard([&] {
        qputenv("TREELAND_DEBUG_DIR", saved);
        if (fd >= 0)
            ::close(fd);
        ::rmdir(path.constData());
    });
    QVERIFY(fd >= 0);
    qunsetenv("TREELAND_DEBUG_DIR");
    QVERIFY(!treelandDebugSocketDirs({ uid }).contains(dir));
    if (::fchown(fd, uid, static_cast<gid_t>(-1)) != 0)
        QSKIP("Cannot assign a different UID in this namespace");
    const QStringList dirs = treelandDebugSocketDirs({ uid, uid });
    QCOMPARE(dirs.count(dir), 1);
    QCOMPARE(dirs.at(1), dir);
    const auto urls = treelandDebugCandidateSocketUrls(dirs);
    QCOMPARE(urls.at(1), QStringLiteral("local:") + dir + QLatin1Char('/')
                             + treelandDebugDefaultSocketName());
    QVERIFY(::fchmod(fd, 0755) == 0);
    QVERIFY(!treelandDebugSocketDirs({ uid }).contains(dir));
#else
    QSKIP("Development socket discovery is Debug-only");
#endif
}

void TreelandDebugTest::testSocketDirs()
{
    const QByteArray savedRuntime = qgetenv("XDG_RUNTIME_DIR");
    QVERIFY(m_runtimeDir.isValid());
    QVERIFY(qputenv("XDG_RUNTIME_DIR", m_runtimeDir.path().toLocal8Bit()));

    // This process' own dev/runtime directories come first, then the shared
    // global and legacy locations.
    const QStringList dirs = treelandDebugSocketDirs();
    QVERIFY(!dirs.isEmpty());
    QCOMPARE(dirs.first(), treelandDebugSocketDir());
    QCOMPARE(dirs.first(), m_debugDir.path());
    QVERIFY(dirs.contains(treelandDebugGlobalSocketDir()));
    QVERIFY(dirs.contains(QStringLiteral("/run/treeland")));
    QVERIFY(QFileInfo(treelandDebugSocketDir()).isDir());
    QCOMPARE(dirs.size(), QSet<QString>(dirs.begin(), dirs.end()).size());
    for (const QString &dir : dirs)
        QVERIFY(dir.startsWith(QLatin1Char('/')));
#ifdef TREELAND_DEBUG_DEV_BUILD
    QVERIFY(dirs.contains(m_runtimeDir.path()));
    for (const QString &dir : dirs) {
        if (dir.startsWith(QStringLiteral("/run/user/")))
            QVERIFY(dir == m_runtimeDir.path());
    }
#endif

    if (savedRuntime.isEmpty())
        qunsetenv("XDG_RUNTIME_DIR");
    else
        qputenv("XDG_RUNTIME_DIR", savedRuntime);

    // A session instance uses its own runtime directory; Qt's temp fallback is
    // rejected because publishing there would put the socket back in /tmp.
    const QByteArray savedMode = qgetenv("TREELAND_RUN_MODE");
    qputenv("TREELAND_RUN_MODE", "user");
    QCOMPARE(treelandDebugSocketDir(), savedRuntime);
    qunsetenv("XDG_RUNTIME_DIR");
    QVERIFY(treelandDebugSocketDir().isEmpty());
    QVERIFY(qputenv("XDG_RUNTIME_DIR", savedRuntime));
    QCOMPARE(treelandDebugSocketDir(), savedRuntime);
    if (savedMode.isEmpty())
        qunsetenv("TREELAND_RUN_MODE");
    else
        qputenv("TREELAND_RUN_MODE", savedMode);
    QCOMPARE(treelandDebugSocketDir(), m_debugDir.path());
}

void TreelandDebugTest::testSocketPickFreeName()
{
    // Free base → the base path itself, lock held.  Use a PID-qualified name so
    // parallel ctest runs don't collide.
    const QString name = QStringLiteral("test.treeland.debug.socket.free.%1").arg(::getpid());
    const QString base = treelandDebugSocketDir() + QLatin1Char('/') + name;
    QLocalServer::removeServer(base);

    TreelandDebugSocketLock lock;
    QCOMPARE(treelandDebugPickFreeSocketName(lock, base), base);
    QVERIFY(lock.isHeld());
    // Lock released on scope exit → lock file unlinked.

    // A bare name is not a socket path any more; the caller must resolve it.
    TreelandDebugSocketLock bareLock;
    QVERIFY(treelandDebugPickFreeSocketName(bareLock, name).isEmpty());
    QVERIFY(!bareLock.isHeld());
}

void TreelandDebugTest::testSocketPickFreeNameOccupied()
{
    // Occupied base → numeric suffix, and the occupied name is untouched.
    const QString name = QStringLiteral("test.treeland.debug.socket.occupied.%1").arg(::getpid());
    const QString base = treelandDebugSocketDir() + QLatin1Char('/') + name;
    const QString suffix = base + QStringLiteral("-1");
    QLocalServer::removeServer(base);
    QLocalServer::removeServer(suffix);

    // Occupy the base name by holding its lock.
    TreelandDebugSocketLock holder;
    QVERIFY(holder.tryAcquire(base));

    TreelandDebugSocketLock lock;
    QCOMPARE(treelandDebugPickFreeSocketName(lock, base), suffix);
    QVERIFY(lock.isHeld());
    // Both locks released on scope exit → lock files unlinked.
}

void TreelandDebugTest::testSocketPickFreeNameSkipsLiveOldInstance()
{
    // An instance may listen on the base socket WITHOUT holding a flock lock
    // file. The picker must not clobber it (removeServer would delete the live
    // socket path) — it should skip the live name and take a suffix instead.
    const QString name = QStringLiteral("test.treeland.debug.socket.live.%1").arg(::getpid());
    const QString base = treelandDebugSocketDir() + QLatin1Char('/') + name;
    QLocalServer::removeServer(base);

    QLocalServer server;
    server.setSocketOptions(QLocalServer::UserAccessOption);
    QVERIFY(server.listen(base));
    // Discard the brief probe connections so they don't queue up.
    connect(&server, &QLocalServer::newConnection, &server,
            [&server]() { delete server.nextPendingConnection(); });

    TreelandDebugSocketLock lock;
    // base is live (server listening) but has no lock file -> must skip.
    QCOMPARE(treelandDebugPickFreeSocketName(lock, base),
             base + QStringLiteral("-1"));
    QVERIFY(lock.isHeld());

    server.close();
    QLocalServer::removeServer(base);
}

void TreelandDebugTest::testSocketCandidateUrls()
{
    // Debug builds probe the dev socket in every directory first, then preserve
    // the existing release fallback. Release builds only probe release sockets.
    const auto urls = treelandDebugCandidateSocketUrls();
    QVERIFY(!urls.isEmpty());

    // Every candidate must be a local: URL with an absolute path, so it does
    // not depend on the client's temp or runtime directory.
    const QStringList dirs = treelandDebugSocketDirs();
    for (const auto &u : urls) {
        QVERIFY(u.startsWith(QStringLiteral("local:/")));
        bool inKnownDir = false;
        for (const auto &dir : dirs)
            inKnownDir = inKnownDir || u.startsWith(QStringLiteral("local:") + dir + QLatin1Char('/'));
        QVERIFY(inKnownDir);
    }

#ifdef TREELAND_DEBUG_DEV_BUILD
    // Debug build: the dev socket in every directory, then the release socket.
    QCOMPARE(urls.size(), 2 * dirs.size());
    QVERIFY(urls.at(0).endsWith(treelandDebugDefaultSocketName()));
    QVERIFY(urls.at(0).contains(QStringLiteral("debug-dev")));
    QVERIFY(urls.last().endsWith(treelandDebugReleaseSocketName()));
#else
    // Release build: only the release socket.
    QCOMPARE(urls.size(), dirs.size());
    QVERIFY(urls.first().endsWith(treelandDebugReleaseSocketName()));
#endif
}

void TreelandDebugTest::testSocketPathMatchesQt()
{
    // Our own URLs carry the absolute path, which Qt uses as-is -- so the
    // chmod() in release builds hits the socket the host actually bound.
    const QString name = QStringLiteral("test.treeland.debug.socket.path.%1").arg(::getpid());
    const QString path = treelandDebugSocketDir() + QLatin1Char('/') + name;
    QLocalServer::removeServer(path);
    QLocalServer server;
    QVERIFY(server.listen(path));
    QCOMPARE(treelandDebugSocketPath(path), server.fullServerName());
    QVERIFY(treelandDebugSocketPublished(QStringLiteral("local:") + path));
    server.close();
    QLocalServer::removeServer(path);

    // A hand-written bare name keeps Qt's rule (QDir::tempPath()), so the
    // diagnostics inspect the same file Qt would connect to.
    QLocalServer::removeServer(name);
    QLocalServer bareServer;
    QVERIFY(bareServer.listen(name));
    QCOMPARE(treelandDebugSocketPath(name), bareServer.fullServerName());
    QCOMPARE(treelandDebugSocketPath(name),
             QDir::cleanPath(QDir::tempPath()) + QLatin1Char('/') + name);
    bareServer.close();
    QLocalServer::removeServer(name);
}

void TreelandDebugTest::testSocketPathForUrl()
{
    // A bare name resolves like Qt does (temp dir); absolute paths are kept,
    // non-local URLs have no socket file.
    const QString bare = treelandDebugSocketPathForUrl(QStringLiteral("local:foo.debug"));
    QCOMPARE(bare, QDir::cleanPath(QDir::tempPath()) + QStringLiteral("/foo.debug"));
    QCOMPARE(treelandDebugSocketPathForUrl(QStringLiteral("local:/run/foo.debug")),
             QStringLiteral("/run/foo.debug"));
    QVERIFY(treelandDebugSocketPathForUrl(QStringLiteral("tcp://127.0.0.1:1234")).isEmpty());
    QVERIFY(treelandDebugSocketPathForUrl(QStringLiteral("local:")).isEmpty());
}

void TreelandDebugTest::testSocketUrlFromEnv()
{
    // $TREELAND_DEBUG_SOCKET lets a caller name the socket without a flag (the
    // flag itself wins, the probing below is the last resort): a plain path or a
    // bare name means a local socket, anything with a scheme is used verbatim.
    const QByteArray saved = qgetenv("TREELAND_DEBUG_SOCKET");
    qunsetenv("TREELAND_DEBUG_SOCKET");
    QVERIFY(treelandDebugSocketUrlFromEnv().isEmpty());

    const QString path = treelandDebugSocketDir() + QStringLiteral("/env.sock");
    QVERIFY(qputenv("TREELAND_DEBUG_SOCKET", path.toLocal8Bit()));
    QCOMPARE(treelandDebugSocketUrlFromEnv(), QStringLiteral("local:") + path);

    QVERIFY(qputenv("TREELAND_DEBUG_SOCKET", "env.sock"));
    QCOMPARE(treelandDebugSocketUrlFromEnv(), QStringLiteral("local:env.sock"));

    QVERIFY(qputenv("TREELAND_DEBUG_SOCKET", "local:env.sock"));
    QCOMPARE(treelandDebugSocketUrlFromEnv(), QStringLiteral("local:env.sock"));

    QVERIFY(qputenv("TREELAND_DEBUG_SOCKET", "tcp://127.0.0.1:1234"));
    QCOMPARE(treelandDebugSocketUrlFromEnv(), QStringLiteral("tcp://127.0.0.1:1234"));

    if (saved.isEmpty())
        qunsetenv("TREELAND_DEBUG_SOCKET");
    else
        qputenv("TREELAND_DEBUG_SOCKET", saved);
}

void TreelandDebugTest::testSocketPublished()
{
    // A published socket (or its numeric-suffixed variant) is how the client
    // tells that the debug remote source already exists, so it must not report
    // a missing socket as published. Only real sockets count: a plain file at
    // the name is not a debug channel. PID-qualified names keep parallel ctest
    // runs apart.
    const QString name = QStringLiteral("test.treeland.debug.published.%1").arg(::getpid());
    const QString base = treelandDebugSocketDir() + QLatin1Char('/') + name;
    const QString url = QStringLiteral("local:") + base;
    QLocalServer::removeServer(base);
    QVERIFY(!treelandDebugSocketPublished(url));

    QLocalServer server;
    QVERIFY(server.listen(base));
    QVERIFY(treelandDebugSocketPublished(url));
    server.close();
    QLocalServer::removeServer(base);

    QFile plainFile(base);
    QVERIFY(plainFile.open(QIODevice::WriteOnly));
    plainFile.close();
    QVERIFY(!treelandDebugSocketPublished(url));
    QVERIFY(plainFile.remove());

    QLocalServer suffixed;
    QVERIFY(suffixed.listen(base + QStringLiteral("-1")));
    QVERIFY(treelandDebugSocketPublished(url));
    suffixed.close();
    QLocalServer::removeServer(base + QStringLiteral("-1"));
    QVERIFY(!treelandDebugSocketPublished(url));
}

void TreelandDebugTest::testPublishedSocketPaths()
{
    // The client reports *which* sockets it found, so suffix handling matters:
    // only "<name>-<digits>" belongs to this name, only real sockets count, and
    // several hits must all be reported instead of picking one (that is how the
    // error message ends up naming the wrong reason).
    const QString name = QStringLiteral("test.treeland.debug.paths.%1").arg(::getpid());
    const QString base = treelandDebugSocketDir() + QLatin1Char('/') + name;
    const QString url = QStringLiteral("local:") + base;

    QVERIFY(treelandDebugPublishedSocketPaths(url).isEmpty());

    QLocalServer exact;
    QVERIFY(exact.listen(base));
    QCOMPARE(treelandDebugPublishedSocketPaths(url), QStringList{ base });
    exact.close();
    QLocalServer::removeServer(base);
    QVERIFY(treelandDebugPublishedSocketPaths(url).isEmpty());

    // Several numeric siblings are all reported, whatever order the directory
    // returns them in.
    QLocalServer second;
    QLocalServer tenth;
    QVERIFY(second.listen(base + QStringLiteral("-2")));
    QVERIFY(tenth.listen(base + QStringLiteral("-10")));
    QStringList paths = treelandDebugPublishedSocketPaths(url);
    paths.sort();
    QStringList expected{ base + QStringLiteral("-10"), base + QStringLiteral("-2") };
    expected.sort();
    QCOMPARE(paths, expected);

    // The other build type's socket ("<name>-dev"), non-numeric suffixes and
    // plain files are not this name's sockets.
    QLocalServer otherBuild;
    QVERIFY(otherBuild.listen(base + QStringLiteral("-dev")));
    QFile plainFile(base + QStringLiteral("-1.bak"));
    QVERIFY(plainFile.open(QIODevice::WriteOnly));
    plainFile.close();
    QFile trailingGarbage(base + QStringLiteral("-1bak"));
    QVERIFY(trailingGarbage.open(QIODevice::WriteOnly));
    trailingGarbage.close();
    paths = treelandDebugPublishedSocketPaths(url);
    paths.sort();
    QCOMPARE(paths, expected);

    second.close();
    tenth.close();
    otherBuild.close();
    QLocalServer::removeServer(base + QStringLiteral("-2"));
    QLocalServer::removeServer(base + QStringLiteral("-10"));
    QLocalServer::removeServer(base + QStringLiteral("-dev"));
    QVERIFY(QFile::remove(base + QStringLiteral("-1.bak")));
    QVERIFY(QFile::remove(base + QStringLiteral("-1bak")));
    QVERIFY(treelandDebugPublishedSocketPaths(url).isEmpty());
}

void TreelandDebugTest::testSocketPeerText()
{
    // A connect failure that reached the socket names the process on the other
    // end of it, from the kernel's SO_PEERCRED -- not this process's own
    // credentials.  The listener therefore lives in a child process: an
    // implementation that reported its own pid/uid would fail here.
    const QString name = QStringLiteral("test.treeland.debug.peer.%1").arg(::getpid());
    const QByteArray path = QFile::encodeName(treelandDebugSocketPath(name));
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    QVERIFY(path.size() < static_cast<int>(sizeof(address.sun_path)));
    ::memcpy(address.sun_path, path.constData(), size_t(path.size()));

    // fork() rather than a helper binary: the child only makes raw socket calls
    // and _exit()s, so no Qt state is touched on that side of the fork.
    const pid_t child = ::fork();
    QVERIFY(child >= 0);
    if (child == 0) {
        const int listener = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (listener < 0)
            ::_exit(1);
        ::unlink(address.sun_path);
        if (::bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0
            || ::listen(listener, 1) != 0) {
            ::_exit(1);
        }
        ::accept(listener, nullptr, nullptr);   // the parent connects next
        ::_exit(0);
    }

    QLocalSocket client;
    client.connectToServer(name);
    const bool connected = client.waitForConnected(2000);

    const QString text = treelandDebugSocketPeerText(client);
    if (connected) {
        QVERIFY2(text.startsWith(QStringLiteral("pid %1 ").arg(child)), qPrintable(text));
        QVERIFY2(!text.startsWith(QStringLiteral("pid %1 ").arg(::getpid())), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("uid %1").arg(::getuid())), qPrintable(text));
    } else {
        QVERIFY(!treelandDebugSocketPeerText(client).startsWith(
            QStringLiteral("pid %1 ").arg(::getpid())));
    }

    // A socket that is not connected has no peer to report.
    QLocalSocket idle;
    QVERIFY(treelandDebugSocketPeerText(idle).isEmpty());

    client.close();
    ::kill(child, SIGKILL);
    ::waitpid(child, nullptr, 0);
    ::unlink(address.sun_path);
}

void TreelandDebugTest::testSocketPeerTextSanitized()
{
    // The peer names itself: control bytes in /proc/<pid>/comm must not reach the
    // terminal through the diagnostic, or a process owning the socket could
    // rewrite it. This process is a convenient peer to impersonate.
    QFile rename(QStringLiteral("/proc/self/comm"));
    if (!rename.open(QIODevice::ReadOnly))
        QSKIP("cannot read this process's name");
    const QByteArray original = rename.readAll().trimmed();
    rename.close();
    if (!rename.open(QIODevice::WriteOnly))
        QSKIP("cannot rename this process");
    rename.write(QByteArray("ev\x1b[2Jil\x7f\x9b"));
    rename.close();

    const QString name = QStringLiteral("test.treeland.debug.peer.evil.%1").arg(::getpid());
    QLocalServer::removeServer(name);
    QLocalServer server;
    QVERIFY(server.listen(name));
    QLocalSocket client;
    client.connectToServer(name);
    QVERIFY(client.waitForConnected(1000));

    const QString text = treelandDebugSocketPeerText(client);
    QVERIFY2(!text.contains(QChar(0x1b)), qPrintable(text));
    QVERIFY2(!text.contains(QChar(0x7f)), qPrintable(text));
    // The C1 block: a byte 0x9b becomes U+009B through fromLatin1(), which
    // terminals that decode C1 still act on.
    QVERIFY2(!text.contains(QChar(0x9b)), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("(ev?[2Jil\?\?)")), qPrintable(text));

    client.close();
    server.close();
    QLocalServer::removeServer(name);

    QFile restore(QStringLiteral("/proc/self/comm"));
    if (restore.open(QIODevice::WriteOnly))
        restore.write(original);
}

void TreelandDebugTest::testInstanceSocketUrls()
{
    // A treeland that finds its base name taken publishes "<name>-<N>". The
    // client must try those too, keeping the base preference order, or a foreign
    // socket on the base name makes it report a failure while an instance of its
    // own build is answering.
    const QString name = QStringLiteral("test.treeland.debug.urls.%1").arg(::getpid());
    const QString url = QStringLiteral("local:") + name;
    const QString other = QStringLiteral("local:test.treeland.debug.urls.other");

    QLocalServer::removeServer(name);
    QCOMPARE(treelandDebugInstanceSocketUrls({ url, other }), (QStringList{ url, other }));

    // The suffixed instance follows its own candidate, so the candidate order
    // (which build type is preferred) still decides before the base name does.
    QLocalServer suffixed;
    QVERIFY(suffixed.listen(name + QStringLiteral("-2")));
    QCOMPARE(treelandDebugInstanceSocketUrls({ url, other }),
             (QStringList{ url, url + QStringLiteral("-2"), other }));

    suffixed.close();
    QLocalServer::removeServer(name + QStringLiteral("-2"));
    QCOMPARE(treelandDebugInstanceSocketUrls({ url, other }), (QStringList{ url, other }));

    // An absolute candidate keeps its directory: a bare name would be resolved
    // under QDir::tempPath() instead, pointing at a different socket.
    QTemporaryDir absoluteDir;
    QVERIFY(absoluteDir.isValid());
    const QString absoluteBase = absoluteDir.filePath(QStringLiteral("abs.debug"));
    QLocalServer absolute;
    QVERIFY(absolute.listen(absoluteBase));
    QLocalServer absoluteSuffixed;
    QVERIFY(absoluteSuffixed.listen(absoluteBase + QStringLiteral("-3")));
    QCOMPARE(treelandDebugInstanceSocketUrls({ QStringLiteral("local:") + absoluteBase }),
             (QStringList{ QStringLiteral("local:") + absoluteBase,
                          QStringLiteral("local:") + absoluteBase + QStringLiteral("-3") }));
    absoluteSuffixed.close();
    absolute.close();
    QLocalServer::removeServer(absoluteBase + QStringLiteral("-3"));
    QLocalServer::removeServer(absoluteBase);
}

void TreelandDebugTest::testExistingSocketUrls()
{
    // Probing a candidate whose socket file is absent can only spend a probe
    // timeout, so callers filter those out -- unless nothing is left, in which case
    // the full list is kept so the failure can name every place that was searched.
    const QString name = QStringLiteral("test.treeland.debug.existing.%1").arg(::getpid());
    const QString url = QStringLiteral("local:") + name;
    const QString absent = QStringLiteral("local:test.treeland.debug.existing.absent");

    QLocalServer::removeServer(name);
    QCOMPARE(treelandDebugExistingSocketUrls({ url, absent }), (QStringList{ url, absent }));

    QLocalServer server;
    QVERIFY(server.listen(name));
    QCOMPARE(treelandDebugExistingSocketUrls({ absent, url }), QStringList{ url });

    server.close();
    QLocalServer::removeServer(name);
    QCOMPARE(treelandDebugExistingSocketUrls({ url, absent }), (QStringList{ url, absent }));
}

void TreelandDebugTest::testSocketAccessSwitch()
{
#ifdef TREELAND_DEBUG_DEV_BUILD
    // A Debug dev socket is owner-only; same-UID access works without polkit.
#else
    // Release no-auth opens only the global service socket and widens its
    // dedicated directory so other local users can reach it.
#endif
    const QString path = treelandDebugSocketDir() + QStringLiteral("/debug.socket");
    QFile socket(path);
    QVERIFY(socket.open(QIODevice::WriteOnly));
    socket.close();
    QCOMPARE(::chmod(QFile::encodeName(path).constData(), 0), 0);
    const QString neighbour = treelandDebugSocketDir() + QStringLiteral("/neighbour.socket");
    QFile neighbourSocket(neighbour);
    QVERIFY(neighbourSocket.open(QIODevice::WriteOnly));
    neighbourSocket.close();
    QCOMPARE(::chmod(QFile::encodeName(neighbour).constData(), 0755), 0);

    const auto modeOf = [](const QString &file) {
        struct stat st {};
        return ::stat(QFile::encodeName(file).constData(), &st) == 0 ? (st.st_mode & 07777) : 0u;
    };

    QVERIFY(treelandDebugSetSocketAccess(path, true));
#ifdef TREELAND_DEBUG_DEV_BUILD
    QCOMPARE(modeOf(path), 0600u);
    QCOMPARE(modeOf(treelandDebugSocketDir()), 0700u);
#else
    QCOMPARE(modeOf(path), 0666u);
    QCOMPARE(modeOf(treelandDebugSocketDir()), 0711u);
#endif

    QVERIFY(treelandDebugSetSocketAccess(path, true));
#ifdef TREELAND_DEBUG_DEV_BUILD
    QCOMPARE(modeOf(treelandDebugSocketDir()), 0700u);
#else
    QCOMPARE(modeOf(treelandDebugSocketDir()), 0711u);
#endif

    QVERIFY(treelandDebugSetSocketAccess(path, false));
    QCOMPARE(modeOf(path), 0u);
#ifdef TREELAND_DEBUG_DEV_BUILD
    QCOMPARE(modeOf(treelandDebugSocketDir()), 0700u);
#else
    QCOMPARE(modeOf(treelandDebugSocketDir()), 0711u);
#endif
    QCOMPARE(modeOf(neighbour), 0755u);
    QFile::remove(path);
    QFile::remove(neighbour);

    QVERIFY(!treelandDebugSetSocketAccess(QStringLiteral("/run/user/0/treeland/x.socket"), true));
    QTemporaryDir elsewhere;
    QVERIFY(elsewhere.isValid());
    const QString foreign = elsewhere.filePath(QStringLiteral("debug.socket"));
    QFile foreignSocket(foreign);
    QVERIFY(foreignSocket.open(QIODevice::WriteOnly));
    foreignSocket.close();
    QCOMPARE(::chmod(QFile::encodeName(foreign).constData(), 0), 0);
    QVERIFY(!treelandDebugSetSocketAccess(foreign, true));
    QCOMPARE(modeOf(foreign), 0u);
    QCOMPARE(modeOf(elsewhere.path()), 0700u);
    QVERIFY(treelandDebugSetSocketAccess(foreign, false));

    // An unsafe sticky/world-writable directory must not be widened.
    QCOMPARE(::chmod(QFile::encodeName(treelandDebugSocketDir()).constData(), 01777), 0);
    QVERIFY(!treelandDebugSetSocketAccess(path, true));
    QCOMPARE(modeOf(treelandDebugSocketDir()), 01777u);
#ifdef TREELAND_DEBUG_DEV_BUILD
    QCOMPARE(::chmod(QFile::encodeName(treelandDebugSocketDir()).constData(), 0700), 0);
#else
    QCOMPARE(::chmod(QFile::encodeName(treelandDebugSocketDir()).constData(), 0711), 0);
#endif
}

// ---------------------------------------------------------------------------
// parseCommand: no-argument commands
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseTree()
{
    const auto r = parseCommand(QStringLiteral("tree"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Tree);
    QVERIFY(r.error.isEmpty());
}

void TreelandDebugTest::testParseCursor()
{
    const auto r = parseCommand(QStringLiteral("cursor"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Cursor);
}

void TreelandDebugTest::testParseWindows()
{
    const auto r = parseCommand(QStringLiteral("windows"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Windows);
}

void TreelandDebugTest::testParseWindowMissingTarget()
{
    const auto r = parseCommand(QStringLiteral("window"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("window: missing window target (id or appId)"));
    QCOMPARE(r.command, DebugCommand::Unknown);
}

void TreelandDebugTest::testParseWindow()
{
    const auto r = parseCommand(QStringLiteral("window"), { QStringLiteral("93824992268800") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Window);
    QCOMPARE(r.target, QStringLiteral("93824992268800"));
}

void TreelandDebugTest::testParseClients()
{
    const auto r = parseCommand(QStringLiteral("clients"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Clients);
}

void TreelandDebugTest::testParseIdle()
{
    const auto r = parseCommand(QStringLiteral("idle"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Idle);
    QVERIFY(r.error.isEmpty());
}

void TreelandDebugTest::testParseShortcuts()
{
    const auto r = parseCommand(QStringLiteral("shortcuts"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Shortcuts);
    QCOMPARE(r.intervalMs, 0); // one-shot listing, not a live view
}

void TreelandDebugTest::testParseHelp()
{
    const auto r = parseCommand(QStringLiteral("help"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Help);
}

void TreelandDebugTest::testParseShell()
{
    const auto r = parseCommand(QStringLiteral("shell"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Shell);
}

void TreelandDebugTest::testParseNoAuth()
{
    // The no-auth window is requested over the protocol; the command that sends
    // it takes no arguments, like the other inspection commands.
    const auto r = parseCommand(QStringLiteral("no-auth"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::NoAuth);
    QVERIFY(r.error.isEmpty());
}

void TreelandDebugTest::testParseLogin()
{
    const auto r = parseCommand(QStringLiteral("login"),
                                { QStringLiteral("alice"), QStringLiteral("--password-stdin") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Login);
    QCOMPARE(r.target, QStringLiteral("alice"));
}

void TreelandDebugTest::testParseUnlock()
{
    const auto r = parseCommand(QStringLiteral("unlock"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Unlock);
    QVERIFY(r.target.isEmpty());
}

void TreelandDebugTest::testParseLoginRequiresPasswordStdin()
{
    const auto r = parseCommand(QStringLiteral("login"), { QStringLiteral("alice") });
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("--password-stdin")));
}

void TreelandDebugTest::testParseUnlockRejectsPasswordArgument()
{
    const auto r = parseCommand(QStringLiteral("unlock"),
                                { QStringLiteral("alice"), QStringLiteral("secret") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("unlock: takes no arguments"));
}

// ---------------------------------------------------------------------------
// parseCommand: window control (activate/close/minimize/maximize/fullscreen)
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseActivateMissingTarget()
{
    const auto r = parseCommand(QStringLiteral("activate"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("activate: missing window target (id or appId)"));
    QCOMPARE(r.command, DebugCommand::Unknown);
}

void TreelandDebugTest::testParseActivate()
{
    const auto r = parseCommand(QStringLiteral("activate"), { QStringLiteral("42") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Activate);
    QCOMPARE(r.target, QStringLiteral("42"));
}

void TreelandDebugTest::testParseCloseMissingTarget()
{
    const auto r = parseCommand(QStringLiteral("close"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("close: missing window target (id or appId)"));
}

void TreelandDebugTest::testParseClose()
{
    const auto r = parseCommand(QStringLiteral("close"), { QStringLiteral("org.foo.bar") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Close);
    QCOMPARE(r.target, QStringLiteral("org.foo.bar"));
}

void TreelandDebugTest::testParseMinimizeMissingTarget()
{
    const auto r = parseCommand(QStringLiteral("minimize"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("minimize: missing window target (id or appId)"));
}

void TreelandDebugTest::testParseMinimize()
{
    const auto r = parseCommand(QStringLiteral("minimize"), { QStringLiteral("100") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Minimize);
    QCOMPARE(r.target, QStringLiteral("100"));
}

void TreelandDebugTest::testParseMaximizeMissingTarget()
{
    const auto r = parseCommand(QStringLiteral("maximize"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("maximize: missing window target (id or appId)"));
}

void TreelandDebugTest::testParseMaximize()
{
    const auto r = parseCommand(QStringLiteral("maximize"), { QStringLiteral("7") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Maximize);
    QCOMPARE(r.target, QStringLiteral("7"));
}

void TreelandDebugTest::testParseFullscreenMissingTarget()
{
    const auto r = parseCommand(QStringLiteral("fullscreen"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("fullscreen: missing window target (id or appId)"));
}

void TreelandDebugTest::testParseFullscreen()
{
    const auto r = parseCommand(QStringLiteral("fullscreen"), { QStringLiteral("55") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Fullscreen);
    QCOMPARE(r.target, QStringLiteral("55"));
}

// ---------------------------------------------------------------------------
// parseCommand: move / resize / workspace
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseMoveMissingTarget()
{
    const auto r = parseCommand(QStringLiteral("move"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("move: missing window target (id or appId)"));
}

void TreelandDebugTest::testParseMoveTooFewArgs()
{
    const auto r = parseCommand(QStringLiteral("move"), { QStringLiteral("42") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("move: usage: move <id> <x> <y>"));
}

void TreelandDebugTest::testParseMove()
{
    const auto r = parseCommand(QStringLiteral("move"),
                                { QStringLiteral("42"), QStringLiteral("100"), QStringLiteral("-200") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Move);
    QCOMPARE(r.target, QStringLiteral("42"));
    QCOMPARE(r.x, 100);
    QCOMPARE(r.y, -200);
}

void TreelandDebugTest::testParseResizeMissingTarget()
{
    const auto r = parseCommand(QStringLiteral("resize"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("resize: missing window target (id or appId)"));
}

void TreelandDebugTest::testParseResizeTooFewArgs()
{
    const auto r = parseCommand(QStringLiteral("resize"), { QStringLiteral("42") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("resize: usage: resize <id> <w> <h>"));
}

void TreelandDebugTest::testParseResize()
{
    const auto r = parseCommand(QStringLiteral("resize"),
                                { QStringLiteral("42"), QStringLiteral("800"), QStringLiteral("600") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Resize);
    QCOMPARE(r.target, QStringLiteral("42"));
    QCOMPARE(r.width, 800);
    QCOMPARE(r.height, 600);
}

void TreelandDebugTest::testParseWorkspaceMissingTarget()
{
    const auto r = parseCommand(QStringLiteral("workspace"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("workspace: missing window target (id or appId)"));
}

void TreelandDebugTest::testParseWorkspaceTooFewArgs()
{
    const auto r = parseCommand(QStringLiteral("workspace"), { QStringLiteral("42") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("workspace: usage: workspace <id> <workspace-id>"));
}

void TreelandDebugTest::testParseWorkspace()
{
    const auto r = parseCommand(QStringLiteral("workspace"),
                                { QStringLiteral("42"), QStringLiteral("3") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Workspace);
    QCOMPARE(r.target, QStringLiteral("42"));
    QCOMPARE(r.workspaceId, 3);
}

// ---------------------------------------------------------------------------
// parseCommand: move-cursor
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseMoveCursorTooFewArgs()
{
    const auto r = parseCommand(QStringLiteral("move-cursor"), { QStringLiteral("10") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("move-cursor: usage: move-cursor <x> <y>"));
}

void TreelandDebugTest::testParseMoveCursor()
{
    const auto r = parseCommand(QStringLiteral("move-cursor"),
                                { QStringLiteral("12.5"), QStringLiteral("-7.0") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::MoveCursor);
    QCOMPARE(r.dx, 12.5);
    QCOMPARE(r.dy, -7.0);
}

void TreelandDebugTest::testParseMoveCursorNegative()
{
    const auto r = parseCommand(QStringLiteral("move-cursor"),
                                { QStringLiteral("-100"), QStringLiteral("-200") });
    QVERIFY(r.ok);
    QCOMPARE(r.dx, -100.0);
    QCOMPARE(r.dy, -200.0);
}

// ---------------------------------------------------------------------------
// parseCommand: event
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseEventNoSub()
{
    const auto r = parseCommand(QStringLiteral("event"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("event: usage: event motion|button|scroll|key ..."));
}

void TreelandDebugTest::testParseEventUnknownSub()
{
    const auto r = parseCommand(QStringLiteral("event"), { QStringLiteral("foobar") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("event: unknown subcommand 'foobar'"));
}

void TreelandDebugTest::testParseEventMotionTooFewArgs()
{
    const auto r = parseCommand(QStringLiteral("event"), { QStringLiteral("motion"), QStringLiteral("5") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("event motion: usage: event motion <x> <y>"));
}

void TreelandDebugTest::testParseEventMotion()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("motion"), QStringLiteral("3.5"), QStringLiteral("9.0") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::EventMotion);
    QCOMPARE(r.dx, 3.5);
    QCOMPARE(r.dy, 9.0);
}

void TreelandDebugTest::testParseEventScroll()
{
    const auto parse = [](const QString &steps) {
        return parseCommand(QStringLiteral("event"), { QStringLiteral("scroll"), steps });
    };
    const auto r = parse(QStringLiteral("-3"));
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::EventScroll);
    QCOMPARE(r.steps, -3);
    QVERIFY(!parse(QStringLiteral("1.5")).ok);
    QVERIFY(!parse(QStringLiteral("2147483648")).ok);
}

void TreelandDebugTest::testParseEventButtonTooFewArgs()
{
    const auto r = parseCommand(QStringLiteral("event"), { QStringLiteral("button") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error,
             QStringLiteral("event button: usage: event button <left|right|middle|code> [press|release|click]"));
}

void TreelandDebugTest::testParseEventButtonUnknown()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("button"), QStringLiteral("foobar") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("unknown button 'foobar'"));
}

void TreelandDebugTest::testParseEventButtonNamed()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("button"), QStringLiteral("left") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::EventButton);
    QCOMPARE(r.code, 0x110);
    QCOMPARE(r.action, QStringLiteral("click")); // default action
}

void TreelandDebugTest::testParseEventButtonRaw()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("button"), QStringLiteral("275") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::EventButton);
    QCOMPARE(r.code, 275);
    QCOMPARE(r.action, QStringLiteral("click"));
}

void TreelandDebugTest::testParseEventButtonWithAction()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("button"), QStringLiteral("right"), QStringLiteral("press") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::EventButton);
    QCOMPARE(r.code, 0x111);
    QCOMPARE(r.action, QStringLiteral("press"));
}

void TreelandDebugTest::testParseEventButtonDefaultAction()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("button"), QStringLiteral("middle") });
    QVERIFY(r.ok);
    QCOMPARE(r.action, QStringLiteral("click"));
}

void TreelandDebugTest::testParseEventKeyTooFewArgs()
{
    const auto r = parseCommand(QStringLiteral("event"), { QStringLiteral("key") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("event key: usage: event key <name|code> [press|release|tap]"));
}

void TreelandDebugTest::testParseEventKeyUnknown()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("key"), QStringLiteral("nonexistent") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("unknown key 'nonexistent'"));
}

void TreelandDebugTest::testParseEventKeyNamed()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("key"), QStringLiteral("enter") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::EventKey);
    QCOMPARE(r.code, static_cast<int>(Qt::Key_Enter));
    QCOMPARE(r.action, QStringLiteral("tap")); // default action
}

void TreelandDebugTest::testParseEventKeyRaw()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("key"), QStringLiteral("200") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::EventKey);
    QCOMPARE(r.code, 200);
    QCOMPARE(r.action, QStringLiteral("tap"));
}
void TreelandDebugTest::testParseEventKeyWithAction()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("key"), QStringLiteral("Space"), QStringLiteral("release") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::EventKey);
    QCOMPARE(r.code, static_cast<int>(Qt::Key_Space));
    QCOMPARE(r.action, QStringLiteral("release"));
}

void TreelandDebugTest::testParseEventKeyDefaultAction()
{
    const auto r = parseCommand(QStringLiteral("event"),
                                { QStringLiteral("key"), QStringLiteral("Escape") });
    QVERIFY(r.ok);
    QCOMPARE(r.action, QStringLiteral("tap"));
}

// ---------------------------------------------------------------------------
// parseCommand: screenshot output|window
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseScreenshotNoSub()
{
    const auto r = parseCommand(QStringLiteral("screenshot"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("screenshot: usage: screenshot output|window ..."));
}

void TreelandDebugTest::testParseScreenshotUnknownTarget()
{
    const auto r = parseCommand(QStringLiteral("screenshot"), { QStringLiteral("screen") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("screenshot: unknown target 'screen'"));
}

void TreelandDebugTest::testParseScreenshotOutputNoArgs()
{
    const auto r = parseCommand(QStringLiteral("screenshot"), { QStringLiteral("output") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::ScreenshotOutput);
    QVERIFY(r.outputName.isEmpty());
    QVERIFY(r.filePath.isEmpty());
}

void TreelandDebugTest::testParseScreenshotOutputWithName()
{
    const auto r = parseCommand(QStringLiteral("screenshot"),
                                { QStringLiteral("output"), QStringLiteral("eDP-1") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::ScreenshotOutput);
    QCOMPARE(r.outputName, QStringLiteral("eDP-1"));
    QVERIFY(r.filePath.isEmpty());
}

void TreelandDebugTest::testParseScreenshotOutputWithNameAndFile()
{
    const auto r = parseCommand(QStringLiteral("screenshot"),
                                { QStringLiteral("output"), QStringLiteral("eDP-1"),
                                  QStringLiteral("/tmp/cap.png") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::ScreenshotOutput);
    QCOMPARE(r.outputName, QStringLiteral("eDP-1"));
    QCOMPARE(r.filePath, QStringLiteral("/tmp/cap.png"));
}

void TreelandDebugTest::testParseScreenshotOutputEmptyName()
{
    // An explicit empty output name is treated the same as omitting it.
    const auto r = parseCommand(QStringLiteral("screenshot"),
                                { QStringLiteral("output"), QStringLiteral("") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::ScreenshotOutput);
    QVERIFY(r.outputName.isEmpty());
}

void TreelandDebugTest::testParseScreenshotOutputCompose()
{
    const auto r = parseCommand(QStringLiteral("screenshot"),
                                { QStringLiteral("output"), QStringLiteral("eDP-1"),
                                  QStringLiteral("/tmp/cap.png"), QStringLiteral("--compose") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::ScreenshotOutput);
    QCOMPARE(r.outputName, QStringLiteral("eDP-1"));
    QCOMPARE(r.filePath, QStringLiteral("/tmp/cap.png"));
    QVERIFY(r.compose);
    QCOMPARE(r.layerItemId, qint64(0));
}

void TreelandDebugTest::testParseScreenshotOutputLayer()
{
    // Options may come before the positional output name and file. A layer is
    // named by the scene id of the item it hangs on.
    const auto r = parseCommand(QStringLiteral("screenshot"),
                                { QStringLiteral("output"), QStringLiteral("--layer"),
                                  QStringLiteral("#2"), QStringLiteral("eDP-1") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::ScreenshotOutput);
    QCOMPARE(r.layerItemId, qint64(2));
    QCOMPARE(r.outputName, QStringLiteral("eDP-1"));
    QVERIFY(!r.compose);
}

void TreelandDebugTest::testParseScreenshotOutputLayerNeedsIndex()
{
    const QString expected =
        QStringLiteral("screenshot output: --layer needs a scene id like --layer #12");
    auto r = parseCommand(QStringLiteral("screenshot"),
                          { QStringLiteral("output"), QStringLiteral("--layer") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, expected);

    // A bare number, a non-numeric id and a zero id are all rejected: only an
    // id the scene dump printed names a layer.
    r = parseCommand(QStringLiteral("screenshot"),
                     { QStringLiteral("output"), QStringLiteral("--layer"), QStringLiteral("12") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, expected);

    r = parseCommand(QStringLiteral("screenshot"),
                     { QStringLiteral("output"), QStringLiteral("--layer"), QStringLiteral("#x") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, expected);

    r = parseCommand(QStringLiteral("screenshot"),
                     { QStringLiteral("output"), QStringLiteral("--layer"), QStringLiteral("#0") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, expected);
}

void TreelandDebugTest::testParseScreenshotOutputLayerAndCompose()
{
    const auto r = parseCommand(QStringLiteral("screenshot"),
                                { QStringLiteral("output"), QStringLiteral("--layer"),
                                  QStringLiteral("#12"), QStringLiteral("--compose") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("screenshot output: --layer and --compose are mutually exclusive"));
}

void TreelandDebugTest::testParseScreenshotOutputUnknownOption()
{
    const auto r = parseCommand(QStringLiteral("screenshot"),
                                { QStringLiteral("output"), QStringLiteral("--layers") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("screenshot output: unknown option '--layers'"));
}

void TreelandDebugTest::testParseScreenshotOutputTooManyArgs()
{
    const auto r = parseCommand(QStringLiteral("screenshot"),
                                { QStringLiteral("output"), QStringLiteral("eDP-1"),
                                  QStringLiteral("a.png"), QStringLiteral("b.png") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("screenshot output: too many arguments 'b.png'"));
}

void TreelandDebugTest::testParseScreenshotWindowTooFewArgs()
{
    const auto r = parseCommand(QStringLiteral("screenshot"), { QStringLiteral("window") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("screenshot window: usage: screenshot window <id> [file]"));
}

void TreelandDebugTest::testParseScreenshotWindow()
{
    const auto r = parseCommand(QStringLiteral("screenshot"),
                                { QStringLiteral("window"), QStringLiteral("42") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::ScreenshotWindow);
    QCOMPARE(r.target, QStringLiteral("42"));
    QVERIFY(r.filePath.isEmpty());
}

void TreelandDebugTest::testParseScreenshotWindowWithFile()
{
    const auto r = parseCommand(QStringLiteral("screenshot"),
                                { QStringLiteral("window"), QStringLiteral("42"),
                                  QStringLiteral("/tmp/win.png") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::ScreenshotWindow);
    QCOMPARE(r.target, QStringLiteral("42"));
    QCOMPARE(r.filePath, QStringLiteral("/tmp/win.png"));
}

// ---------------------------------------------------------------------------
// parseCommand: damage diagnostics
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseDamageMissingSubcommand()
{
    const auto r = parseCommand(QStringLiteral("damage"), {});
    QVERIFY(!r.ok);
}

void TreelandDebugTest::testParseDamageHighlight()
{
    const auto r = parseCommand(QStringLiteral("damage"),
                                {QStringLiteral("highlight"), QStringLiteral("on")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::DamageHighlight);
    QCOMPARE(r.action, QStringLiteral("on"));
}

void TreelandDebugTest::testParseDamageHighlightInvalid()
{
    const auto r = parseCommand(QStringLiteral("damage"),
                                {QStringLiteral("highlight"), QStringLiteral("sometimes")});
    QVERIFY(!r.ok);
}

void TreelandDebugTest::testParseDamageHighlightColor()
{
    const auto r = parseCommand(QStringLiteral("damage"),
                                {QStringLiteral("highlight"), QStringLiteral("color"),
                                 QStringLiteral("#8000ff00")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::DamageHighlightColor);
    QCOMPARE(r.color, QColor(0, 255, 0, 128));

    const auto named = parseCommand(QStringLiteral("damage"),
                                    {QStringLiteral("highlight"), QStringLiteral("color"),
                                     QStringLiteral("red")});
    QVERIFY(named.ok);
    QCOMPARE(named.color, QColor(Qt::red));

    const auto bad = parseCommand(QStringLiteral("damage"),
                                  {QStringLiteral("highlight"), QStringLiteral("color"),
                                   QStringLiteral("notacolor")});
    QVERIFY(!bad.ok);
    QVERIFY(bad.error.contains(QStringLiteral("invalid color")));
}

void TreelandDebugTest::testParseDamageHighlightOutlineColor()
{
    const auto r = parseCommand(QStringLiteral("damage"),
                                {QStringLiteral("highlight"),
                                 QStringLiteral("outline-color"), QStringLiteral("#ff00ffff")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::DamageHighlightOutlineColor);
    QCOMPARE(r.color, QColor(0, 255, 255, 255));

    const auto bad = parseCommand(QStringLiteral("damage"),
                                  {QStringLiteral("highlight"),
                                   QStringLiteral("outline-color"), QStringLiteral("#gg")});
    QVERIFY(!bad.ok);
}

void TreelandDebugTest::testParseDamageHighlightFade()
{
    const auto r = parseCommand(QStringLiteral("damage"),
                                {QStringLiteral("highlight"), QStringLiteral("fade"),
                                 QStringLiteral("250")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::DamageHighlightFadeMs);
    QCOMPARE(r.fadeMs, 250);

    for (const QString &value : {QStringLiteral("0"), QStringLiteral("-10"),
                                 QStringLiteral("abc")}) {
        const auto bad = parseCommand(QStringLiteral("damage"),
                                      {QStringLiteral("highlight"), QStringLiteral("fade"),
                                       value});
        QVERIFY(!bad.ok);
    }
}

void TreelandDebugTest::testParseDamageTracking()
{
    const auto r = parseCommand(QStringLiteral("damage"),
                                {QStringLiteral("tracking"), QStringLiteral("off")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::DamageTracking);
    QCOMPARE(r.action, QStringLiteral("off"));
}

void TreelandDebugTest::testParseDamageTrackingInvalid()
{
    const auto r = parseCommand(QStringLiteral("damage"),
                                {QStringLiteral("tracking"), QStringLiteral("maybe")});
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("usage")));
}

void TreelandDebugTest::testParseDamageRecord()
{
    const auto r = parseCommand(QStringLiteral("damage"),
                                {QStringLiteral("record"), QStringLiteral("DP-1"),
                                 QStringLiteral("/tmp/damage")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::DamageRecord);
    QCOMPARE(r.outputName, QStringLiteral("DP-1"));
    QCOMPARE(r.filePath, QStringLiteral("/tmp/damage"));
}

void TreelandDebugTest::testParseDamageRecordRequiresOutputAndDirectory()
{
    QVERIFY(!parseCommand(QStringLiteral("damage"),
                          {QStringLiteral("record"), QStringLiteral("DP-1")}).ok);
}

void TreelandDebugTest::testParseDamageStop()
{
    const auto r = parseCommand(QStringLiteral("damage"), {QStringLiteral("stop")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::DamageStop);
}

// ---------------------------------------------------------------------------
// parseCommand: live commands (top/events/watch)
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseTopDefault()
{
    const auto r = parseCommand(QStringLiteral("top"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Top);
    QCOMPARE(r.intervalMs, 1000);
}

void TreelandDebugTest::testParseTopCustomInterval()
{
    const auto r = parseCommand(QStringLiteral("top"), { QStringLiteral("500") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Top);
    QCOMPARE(r.intervalMs, 500);
}

void TreelandDebugTest::testParseTopInvalidInterval()
{
    // A non-positive interval falls back to the default 1000 ms.
    const auto r0 = parseCommand(QStringLiteral("top"), { QStringLiteral("0") });
    QVERIFY(r0.ok);
    QCOMPARE(r0.intervalMs, 1000);

    const auto rNeg = parseCommand(QStringLiteral("top"), { QStringLiteral("-5") });
    QVERIFY(rNeg.ok);
    QCOMPARE(rNeg.intervalMs, 1000);
}

void TreelandDebugTest::testParseEventsDefault()
{
    const auto r = parseCommand(QStringLiteral("events"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Events);
    QCOMPARE(r.intervalMs, 50);
}

void TreelandDebugTest::testParseEventsCustomInterval()
{
    const auto r = parseCommand(QStringLiteral("events"), { QStringLiteral("25") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Events);
    QCOMPARE(r.intervalMs, 25);
}

void TreelandDebugTest::testParseEventsInvalidInterval()
{
    const auto r0 = parseCommand(QStringLiteral("events"), { QStringLiteral("0") });
    QVERIFY(r0.ok);
    QCOMPARE(r0.intervalMs, 50);

    const auto rNeg = parseCommand(QStringLiteral("events"), { QStringLiteral("-1") });
    QVERIFY(rNeg.ok);
    QCOMPARE(rNeg.intervalMs, 50);
}

void TreelandDebugTest::testParseWatchMissingId()
{
    const auto r = parseCommand(QStringLiteral("watch"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("watch: usage: watch <id> [interval-ms]"));
}

void TreelandDebugTest::testParseWatch()
{
    const auto r = parseCommand(QStringLiteral("watch"), { QStringLiteral("42") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Watch);
    QCOMPARE(r.target, QStringLiteral("42"));
    QCOMPARE(r.intervalMs, 250); // default
}

void TreelandDebugTest::testParseWatchWithInterval()
{
    const auto r = parseCommand(QStringLiteral("watch"),
                                { QStringLiteral("42"), QStringLiteral("500") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Watch);
    QCOMPARE(r.target, QStringLiteral("42"));
    QCOMPARE(r.intervalMs, 500);
}

void TreelandDebugTest::testParseWatchInvalidInterval()
{
    const auto r = parseCommand(QStringLiteral("watch"),
                                { QStringLiteral("42"), QStringLiteral("0") });
    QVERIFY(r.ok);
    QCOMPARE(r.target, QStringLiteral("42"));
    QCOMPARE(r.intervalMs, 250); // falls back to default

    const auto rNeg = parseCommand(QStringLiteral("watch"),
                                   { QStringLiteral("42"), QStringLiteral("-100") });
    QVERIFY(rNeg.ok);
    QCOMPARE(rNeg.intervalMs, 250);
}

// ---------------------------------------------------------------------------
// parseCommand: scene
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseSceneNoArgs()
{
    const auto r = parseCommand(QStringLiteral("scene"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Scene);
    QVERIFY(r.target.isEmpty());
    QVERIFY(r.item.isEmpty());
}

void TreelandDebugTest::testParseSceneWindow()
{
    const auto r = parseCommand(QStringLiteral("scene"), { QStringLiteral("42") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Scene);
    QCOMPARE(r.target, QStringLiteral("42"));
    QVERIFY(r.item.isEmpty());
}

void TreelandDebugTest::testParseSceneItem()
{
    const auto r = parseCommand(QStringLiteral("scene"),
                                { QStringLiteral("42"), QStringLiteral("0/2") });
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Scene);
    QCOMPARE(r.target, QStringLiteral("42"));
    QCOMPARE(r.item, QStringLiteral("0/2"));
}

void TreelandDebugTest::testParseSceneTooManyArgs()
{
    const auto r = parseCommand(QStringLiteral("scene"),
                                { QStringLiteral("42"), QStringLiteral("0/2"), QStringLiteral("x") });
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("scene: usage: scene [id] [item]"));
}

// ---------------------------------------------------------------------------
// parseCommand: unknown command
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseUnknownCommand()
{
    const auto r = parseCommand(QStringLiteral("foobar"), {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error, QStringLiteral("unknown command 'foobar' (try --help)"));
    QCOMPARE(r.command, DebugCommand::Unknown);
}

// --- parseCommand: listen ---

void TreelandDebugTest::testParseListenDefault()
{
    const auto r = parseCommand(QStringLiteral("listen"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Listen);
    QCOMPARE(r.port, 8080);
    QCOMPARE(r.host, QStringLiteral("0.0.0.0"));
}

void TreelandDebugTest::testParseListenCustomPort()
{
    const auto r = parseCommand(QStringLiteral("listen"), {QStringLiteral("--port"), QStringLiteral("9090")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Listen);
    QCOMPARE(r.port, 9090);
    QCOMPARE(r.host, QStringLiteral("0.0.0.0"));
}

void TreelandDebugTest::testParseListenCustomHost()
{
    const auto r = parseCommand(QStringLiteral("listen"), {QStringLiteral("--host"), QStringLiteral("127.0.0.1")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Listen);
    QCOMPARE(r.port, 8080);
    QCOMPARE(r.host, QStringLiteral("127.0.0.1"));
}

void TreelandDebugTest::testParseListenCustomBoth()
{
    const auto r = parseCommand(QStringLiteral("listen"),
                                {QStringLiteral("--port"), QStringLiteral("3000"),
                                 QStringLiteral("--host"), QStringLiteral("localhost")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Listen);
    QCOMPARE(r.port, 3000);
    QCOMPARE(r.host, QStringLiteral("localhost"));
}

void TreelandDebugTest::testParseListenInvalidPortLow()
{
    const auto r = parseCommand(QStringLiteral("listen"), {QStringLiteral("--port"), QStringLiteral("0")});
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("port")));
}

void TreelandDebugTest::testParseListenInvalidPortHigh()
{
    const auto r = parseCommand(QStringLiteral("listen"), {QStringLiteral("--port"), QStringLiteral("70000")});
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("port")));
}

void TreelandDebugTest::testParseListenUnknownArg()
{
    const auto r = parseCommand(QStringLiteral("listen"), {QStringLiteral("--foo")});
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("usage")));
}

void TreelandDebugTest::testParseListenPortNoValue()
{
    const auto r = parseCommand(QStringLiteral("listen"), {QStringLiteral("--port")});
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("usage")));
}

// ---------------------------------------------------------------------------
// parseCommand: log (runtime logging rules)
// ---------------------------------------------------------------------------

void TreelandDebugTest::testParseLogShow()
{
    const auto r = parseCommand(QStringLiteral("log"), {});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Log);
    QCOMPARE(r.action, QStringLiteral("show"));
}

void TreelandDebugTest::testParseLogShowCategory()
{
    // `log show <category>` — live streaming.
    const auto r = parseCommand(QStringLiteral("log"),
                                {QStringLiteral("show"),
                                 QStringLiteral("treeland.input")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Log);
    QCOMPARE(r.action, QStringLiteral("stream"));
    QCOMPARE(r.target, QStringLiteral("treeland.input"));
}

void TreelandDebugTest::testParseLogSet()
{
    const auto r = parseCommand(QStringLiteral("log"),
                                {QStringLiteral("treeland.surface.debug=true")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Log);
    QCOMPARE(r.action, QStringLiteral("set"));
    QCOMPARE(r.rules, QStringLiteral("treeland.surface.debug=true"));
    // One plain rule only touches its own category.
    QVERIFY(r.mergeRules);
}

void TreelandDebugTest::testParseLogSetSeveralArgs()
{
    // One rule per argument is one rule set, so a shell-quoted list and separate
    // arguments mean the same thing.
    const auto r = parseCommand(QStringLiteral("log"),
                                {QStringLiteral("treeland.surface.debug=true"),
                                 QStringLiteral("waylib.input.debug=true")});
    QVERIFY(r.ok);
    // Qt parses a rule set one rule per line, so the rules are newline-joined.
    QCOMPARE(r.rules,
             QStringLiteral("treeland.surface.debug=true\nwaylib.input.debug=true"));
    // A list the user spelled out is the whole set they want.
    QVERIFY(!r.mergeRules);
}

void TreelandDebugTest::testParseLogSetNoRules()
{
    // A lone `set` is a category missing its level, not a rule set.
    const auto r = parseCommand(QStringLiteral("log"), {QStringLiteral("set"), QStringLiteral("x")});
    QCOMPARE(r.action, QStringLiteral("set"));
    QVERIFY(r.ok);
    QCOMPARE(r.rules, QStringLiteral("set\nx"));
    QVERIFY(!r.mergeRules);
}

void TreelandDebugTest::testParseLogSetEmptyRule()
{
    // An empty rule set means "reset", so an empty argument must not build one.
    const auto r = parseCommand(QStringLiteral("log"), {QString()});
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("must not be empty")));
}

void TreelandDebugTest::testParseLogEmptyCategory()
{
    const auto r = parseCommand(QStringLiteral("log"),
                                {QString(), QStringLiteral("debug")});
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(QStringLiteral("category")));
}

void TreelandDebugTest::testParseLogReset()
{
    const auto r = parseCommand(QStringLiteral("log"), {QStringLiteral("reset")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Log);
    QCOMPARE(r.action, QStringLiteral("reset"));
    QVERIFY(r.rules.isEmpty());
}

void TreelandDebugTest::testParseLogResetExtraArg()
{
    const auto r = parseCommand(QStringLiteral("log"),
                                {QStringLiteral("reset"), QStringLiteral("now")});
    QVERIFY(!r.ok);
}

void TreelandDebugTest::testParseLogLevelShorthand()
{
    const auto r = parseCommand(QStringLiteral("log"),
                                {QStringLiteral("treeland.surface"), QStringLiteral("warning")});
    QVERIFY(r.ok);
    QCOMPARE(r.command, DebugCommand::Log);
    QCOMPARE(r.action, QStringLiteral("set"));
    QCOMPARE(r.rules,
             QStringLiteral("treeland.surface.debug=false\ntreeland.surface.info=false\n"
                            "treeland.surface.warning=true\ntreeland.surface.critical=true"));
    QVERIFY(r.mergeRules);
}

void TreelandDebugTest::testParseLogLevelCaseInsensitive()
{
    const auto r = parseCommand(QStringLiteral("log"),
                                {QStringLiteral("treeland.surface"), QStringLiteral("DEBUG")});
    QVERIFY(r.ok);
    QCOMPARE(r.rules,
             QStringLiteral("treeland.surface.debug=true\ntreeland.surface.info=true\n"
                            "treeland.surface.warning=true\ntreeland.surface.critical=true"));
}

void TreelandDebugTest::testParseLogUnknownArgument()
{
    // A category without a level is a rule set Qt will complain about, not a
    // parse error: the compositor decides whether it can apply it.
    const auto r = parseCommand(QStringLiteral("log"), {QStringLiteral("treeland.surface")});
    QVERIFY(r.ok);
    QCOMPARE(r.action, QStringLiteral("set"));
    QCOMPARE(r.rules, QStringLiteral("treeland.surface"));
    // No '=', so it is a rule Qt will reject, not an increment.
    QVERIFY(!r.mergeRules);
}

void TreelandDebugTest::testParseLogRuleWildcard()
{
    // A wildcard rule can cover categories the current set says nothing about, so
    // it is applied as written instead of being folded into the set.
    const auto r = parseCommand(QStringLiteral("log"),
                                {QStringLiteral("treeland.*.debug=true")});
    QVERIFY(r.ok);
    QVERIFY(!r.mergeRules);
}

void TreelandDebugTest::testParseLogRuleList()
{
    const auto r = parseCommand(
            QStringLiteral("log"),
            {QStringLiteral("treeland.surface.debug=true;waylib.input.debug=true")});
    QVERIFY(r.ok);
    QVERIFY(!r.mergeRules);
}

void TreelandDebugTest::testMergeLogRules()
{
    // Nothing in effect yet: the rule is all there is.
    QCOMPARE(mergeLogRules(QString(), QStringLiteral("treeland.a.debug=true")),
             QStringLiteral("treeland.a.debug=true"));

    // Another category keeps its rule; the one named by the new rule is replaced.
    QCOMPARE(mergeLogRules(QStringLiteral("treeland.b.debug=true\ntreeland.a.debug=false"),
                           QStringLiteral("treeland.a.debug=true")),
             QStringLiteral("treeland.b.debug=true\ntreeland.a.debug=true"));

    // A rule without a type names the whole category, so it replaces its types too.
    QCOMPARE(mergeLogRules(QStringLiteral("treeland.a.debug=true\ntreeland.b=false"),
                           QStringLiteral("treeland.a=false")),
             QStringLiteral("treeland.b=false\ntreeland.a=false"));

    // A level is four rules and replaces every rule of that category, including a
    // bare one, while a subcategory is a category of its own.
    QCOMPARE(mergeLogRules(QStringLiteral("treeland.a.debug=false\ntreeland.a=false\n"
                                          "treeland.a.material.debug=true"),
                           loggingRulesForLevel(QStringLiteral("treeland.a"),
                                                QStringLiteral("debug"))),
             QStringLiteral("treeland.a.material.debug=true\ntreeland.a.debug=true\n"
                            "treeland.a.info=true\ntreeland.a.warning=true\n"
                            "treeland.a.critical=true"));
}

void TreelandDebugTest::testLogRulesForLevel()
{
    QCOMPARE(loggingRulesForLevel(QStringLiteral("x"), QStringLiteral("error")),
             QStringLiteral("x.debug=false\nx.info=false\nx.warning=false\nx.critical=true"));
    QCOMPARE(loggingRulesForLevel(QStringLiteral("x"), QStringLiteral("info")),
             QStringLiteral("x.debug=false\nx.info=true\nx.warning=true\nx.critical=true"));
}

void TreelandDebugTest::testLogRulesForLevelUnknown()
{
    QVERIFY(loggingRulesForLevel(QStringLiteral("x"), QStringLiteral("loud")).isEmpty());
    QVERIFY(loggingRulesForLevel(QString(), QStringLiteral("debug")).isEmpty());
}

static QStringList g_qtLogWarnings;

static void captureQtWarnings(QtMsgType, const QMessageLogContext &, const QString &message)
{
    g_qtLogWarnings.append(message);
}

// Qt drops a rule line it cannot parse, warning as it goes. That is invisible to
// the CLI unless the rules are checked, so assert the generated rules are read by
// Qt rather than discarded, and that they actually move the category.
void TreelandDebugTest::testLogRulesAcceptedByQt()
{
    const QString rules = loggingRulesForLevel(QStringLiteral("qw.logtest"),
                                               QStringLiteral("info"));
    QVERIFY(!rules.isEmpty());

    g_qtLogWarnings.clear();
    const QtMessageHandler previous = qInstallMessageHandler(captureQtWarnings);
    QLoggingCategory::setFilterRules(rules);
    qInstallMessageHandler(previous);

    const QStringList warnings = g_qtLogWarnings;
    for (const QString &warning : warnings)
        QVERIFY2(!warning.contains(QStringLiteral("malformed")), qPrintable(warning));

    QLoggingCategory category("qw.logtest");
    QVERIFY(category.isInfoEnabled());
    QVERIFY(category.isWarningEnabled());
    QVERIFY(!category.isDebugEnabled());

    QLoggingCategory::setFilterRules(QString());
}

void TreelandDebugTest::captureFailureReportsNoImage()
{
    // A grab can end without a result (the output's texture is not ready yet,
    // the surface went away mid-capture). QFutureWatcher::result() throws on
    // that, and letting it escape the finished slot terminated the compositor.
    QPromise<QImage> promise;
    promise.start();
    promise.finish();

    QFutureWatcher<QImage> watcher;
    watcher.setFuture(promise.future());
    watcher.waitForFinished();
    QVERIFY(watcher.future().resultCount() < 1);
    QVERIFY(takeGrabImage(&watcher).isNull());
}

void TreelandDebugTest::terminationSignalQuitsEventLoop()
{
    // Self-exec: the child installs the guard, raises SIGTERM and must leave
    // its event loop. The regression was a blocking self-pipe whose drain loop
    // blocked in read() after the first byte, so quit() never ran.
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(),
                {QStringLiteral("--termination-signal-check")});
    QVERIFY(child.waitForStarted(5000));
    if (!child.waitForFinished(4000)) {
        child.kill();
        child.waitForFinished(1000);
        QFAIL("termination signal blocked the event loop (self-pipe drain)");
    }
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QCOMPARE(child.exitCode(), 0);
}

void TreelandDebugTest::testRootUiItemToJson()
{
    const RootUiItemFields fixed {
        .role = QStringLiteral("lockScreenLoginView"),
        .layerName = QStringLiteral("lockScreen"),
        .layer = 1300,
        .subOffset = 10,
        .z = 1310,
        .dynamic = false,
        .anchorNote = QString(),
        .visible = true,
        .geometry = QRectF(0, 0, 1920, 1080),
        .tag = QString(),
    };
    const QJsonObject fixedJson = rootUiItemFieldsToJson(fixed);
    QCOMPARE(fixedJson.value(QStringLiteral("role")).toString(), QStringLiteral("lockScreenLoginView"));
    QCOMPARE(fixedJson.value(QStringLiteral("layerName")).toString(), QStringLiteral("lockScreen"));
    QCOMPARE(fixedJson.value(QStringLiteral("layer")).toInt(), 1300);
    QCOMPARE(fixedJson.value(QStringLiteral("subOffset")).toInt(), 10);
    QCOMPARE(fixedJson.value(QStringLiteral("z")).toInt(), 1310);
    QCOMPARE(fixedJson.value(QStringLiteral("dynamic")).toBool(), false);
    QCOMPARE(fixedJson.value(QStringLiteral("visible")).toBool(), true);

    const RootUiItemFields edge {
        .role = QStringLiteral("edgeTilePreview"),
        .layerName = QStringLiteral("dynamic"),
        .layer = -1,
        .subOffset = 0,
        .z = 400,
        .dynamic = true,
        .anchorNote = QStringLiteral("below draggedSurface"),
        .visible = false,
        .geometry = QRectF(0, 0, 960, 1080),
        .tag = QStringLiteral("primary"),
    };
    const QJsonObject edgeJson = rootUiItemFieldsToJson(edge);
    QCOMPARE(edgeJson.value(QStringLiteral("dynamic")).toBool(), true);
    QCOMPARE(edgeJson.value(QStringLiteral("anchorNote")).toString(),
             QStringLiteral("below draggedSurface"));
    QCOMPARE(edgeJson.value(QStringLiteral("tag")).toString(), QStringLiteral("primary"));
}

void TreelandDebugTest::testFormatRootUiItemLine()
{
    const RootUiItemFields fixed {
        .role = QStringLiteral("dockPreview"),
        .layerName = QStringLiteral("popup"),
        .layer = 1100,
        .subOffset = 10,
        .z = 1110,
        .dynamic = false,
        .anchorNote = QString(),
        .visible = true,
        .geometry = QRectF(10, 20, 300, 200),
        .tag = QStringLiteral("sessionA"),
    };
    const QString fixedLine = formatRootUiItemLine(fixed);
    QVERIFY(fixedLine.contains(QStringLiteral("dockPreview")));
    QVERIFY(fixedLine.contains(QStringLiteral("layer=popup(1100+10)")));
    QVERIFY(fixedLine.contains(QStringLiteral("z=1110")));
    QVERIFY(fixedLine.contains(QStringLiteral("visible")));
    QVERIFY(fixedLine.contains(QStringLiteral("tag=sessionA")));

    const RootUiItemFields edge {
        .role = QStringLiteral("edgeTilePreview"),
        .layerName = QStringLiteral("dynamic"),
        .layer = -1,
        .subOffset = 0,
        .z = 400,
        .dynamic = true,
        .anchorNote = QStringLiteral("below draggedSurface"),
        .visible = false,
        .geometry = QRectF(0, 0, 960, 1080),
        .tag = QString(),
    };
    const QString edgeLine = formatRootUiItemLine(edge);
    QVERIFY(edgeLine.contains(QStringLiteral("[dynamic: below draggedSurface]")));
    QVERIFY(edgeLine.contains(QStringLiteral("z=400")));
    QVERIFY(edgeLine.contains(QStringLiteral("hidden")));

    const RootUiItemFields negativeOffset {
        .role = QStringLiteral("lockSurface"),
        .layerName = QStringLiteral("lockScreen"),
        .layer = 1300,
        .subOffset = -10,
        .z = 1290,
        .dynamic = false,
        .anchorNote = QString(),
        .visible = true,
        .geometry = QRectF(0, 0, 1920, 1080),
        .tag = QString(),
    };
    const QString negativeLine = formatRootUiItemLine(negativeOffset);
    QVERIFY(negativeLine.contains(QStringLiteral("layer=lockScreen(1300-10)")));
    QVERIFY(!negativeLine.contains(QStringLiteral("+-")));
}

static int runTerminationSignalCheck()
{
    SigIntInterrupt guard;
    if (!guard.install())
        return 2;
    QTimer::singleShot(0, [] { ::raise(SIGTERM); });
    // Watchdog: never reached if the drain loop blocks, which is how the
    // parent notices. Keep it well below the parent's wait.
    QTimer::singleShot(1500, [] { QCoreApplication::exit(3); });
    return QCoreApplication::exec() == 0 ? 0 : 4;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--termination-signal-check")
        return runTerminationSignalCheck();
    TreelandDebugTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "main.moc"
