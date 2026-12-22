// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "core/rootsurfacecontainer.h"
#include "core/treeland.h"
#include "core/treelandinit.h"
#include "core/waylandserver.h"
#include "dconfig/dconfigmanager.h"
#include "output/output.h"
#include "test-accounts-service.h"
#include "test-dconfig-service.h"

#include <QEventLoop>
#include <QTimer>
#include <QtTest>
#include <wcursor.h>

#include <wlr_all.h>

#include <cstdio>

// The compositor window shows its own cursor: wlr_cursor starts at (100,100),
// so without an explicit placement the initial pointer sits near the top-left
// corner. These checks run the production WaylandServer on a headless backend
// with two outputs (WLR_HEADLESS_OUTPUTS=2, see CMakeLists.txt). The configured
// primary output comes from TREELAND_TEST_PRIMARY_OUTPUT: the same test is run
// once for each output, because the placement has to survive both the case where
// the configured primary is reported first and the case where it is not.
class CursorCenterTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void cursorIsCenteredOnlyAtStartup()
    {
        const QString expectedPrimary = qEnvironmentVariable("TREELAND_TEST_PRIMARY_OUTPUT");
        QVERIFY2(!expectedPrimary.isEmpty(), "TREELAND_TEST_PRIMARY_OUTPUT is not set");

        RootSurfaceContainer *root = rootContainer();
        QVERIFY(root);

        // The configured primary can already be resolved while the other output
        // is still being added, so wait for both outputs before looking the
        // second one up.
        QTRY_VERIFY_WITH_TIMEOUT(root->primaryOutput()
                                     && root->primaryOutput()->getOutputId()
                                         == expectedPrimary,
                                 20s);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 2, 20s);

        Output *configured = root->primaryOutput();
        Output *other = otherOutput(root, configured);
        QVERIFY(other);
        QTRY_VERIFY_WITH_TIMEOUT(!configured->geometry().isEmpty(), 20s);
        QTRY_VERIFY_WITH_TIMEOUT(!other->geometry().isEmpty(), 20s);
        QVERIFY(configured->geometry().center() != other->geometry().center());
        QTRY_COMPARE_WITH_TIMEOUT(root->cursor()->position(), configured->geometry().center(), 20s);

        // Startup is the only time the pointer is placed: a primary switch
        // leaves it where it is, no matter whether the user moved it.
        const QPointF placed = root->cursor()->position();
        root->setPrimaryOutput(other);
        QCOMPARE(root->cursor()->position(), placed);
        root->setPrimaryOutput(configured);
        QCOMPARE(root->cursor()->position(), placed);

        // A geometry change of the primary output does not recenter it either.
        wlr_output_state state;
        wlr_output_state_init(&state);
        wlr_output_state_set_enabled(&state, true);
        wlr_output_state_set_custom_mode(&state, 1600, 900, 0);
        const bool committed = wlr_output_commit_state(configured->output()->handle(), &state);
        wlr_output_state_finish(&state);
        QVERIFY(committed);
        QTRY_COMPARE_WITH_TIMEOUT(configured->geometry().size(), QSizeF(1600, 900), 5s);
        QCOMPARE(root->cursor()->position(), placed);

        // The one output change that still moves the pointer is the removal of
        // the output it sits on. It has to land centered on the remaining
        // output instead of on the edge of the remaining layout.
        QVERIFY(configured->geometry().contains(placed));
        wlr_output_destroy(configured->output()->handle());
        QTRY_COMPARE_WITH_TIMEOUT(root->primaryOutput(), other, 5s);
        QTRY_VERIFY_WITH_TIMEOUT(!other->geometry().isEmpty(), 5s);
        QTRY_COMPARE_WITH_TIMEOUT(root->cursor()->position(), other->geometry().center(), 5s);
    }

private:
    static RootSurfaceContainer *rootContainer()
    {
        auto *server = WaylandServer::instance();
        return server ? server->rootSurfaceContainer() : nullptr;
    }

    static Output *otherOutput(RootSurfaceContainer *root, Output *notThis)
    {
        for (auto *output : root->outputs()) {
            if (output != notThis)
                return output;
        }
        return nullptr;
    }
};

int main(int argc, char *argv[])
{
    // The headless outputs only exist once the backend starts, and a stale QML
    // disk cache would make the test load plugin QML from an older build.
    qputenv("QML_DISABLE_DISK_CACHE", "1");
    qputenv("TREELAND_DISABLE_WALLPAPER", "1");

    TestDConfigService dconfigService;
    if (!dconfigService.start())
        return 1;
    auto application = Treeland::preInit(argc, argv);
    Treeland::postInit();
    if (!dconfigService.waitForService())
        return 1;
    TestAccountsService accountsService;
    if (!accountsService.registerObjects())
        return 1;

    DConfigManager dConfigManager(application.get());
    Treeland::Treeland treeland;

    // WaylandServer is created once the initial user DConfig objects are ready.
    if (!WaylandServer::instance()) {
        QEventLoop loop;
        QTimer poller;
        QObject::connect(&poller, &QTimer::timeout, &loop, [&loop] {
            if (WaylandServer::instance())
                loop.quit();
        });
        poller.start(50);
        QTimer::singleShot(15000, &loop, &QEventLoop::quit);
        loop.exec();
    }
    if (!WaylandServer::instance())
        return 1;

    CursorCenterTest test;
    const int result = QTest::qExec(&test, argc, argv);
    dconfigService.stop();
    std::fflush(nullptr);
    std::_Exit(result);
}

#include "main.moc"
