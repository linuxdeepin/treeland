// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "core/rootsurfacecontainer.h"
#include "core/treeland.h"
#include "core/treelandinit.h"
#include "core/waylandserver.h"
#include "dconfig/dconfigmanager.h"
#include "modules/output-group/outputgroupmanagerinterfacev1.h"
#include "output/output.h"
#include "output/outputmanager.h"
#include "outputconfig.hpp"
#include "server-bridge.h"
#include "test-accounts-service.h"
#include "test-dconfig-service.h"
#include "treelandconfig.hpp"

#include <wbackend.h>
#include <wcursor.h>
#include <woutput.h>
#include <woutputlayout.h>
#include <wscopedvalue.h>
#include <wlr_all.h>

#include <QAbstractItemModel>
#include <QDateTime>
#include <QEventLoop>
#include <QList>
#include <QPointer>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

#include <chrono>
#include <cstdio>
#include <cstdlib>

using namespace std::chrono_literals;

namespace {

constexpr const char *kStartupGroupName = "output-group-startup-1";
constexpr const char *kUuid1 = "11111111-1111-1111-1111-111111111111";
constexpr const char *kUuid2 = "22222222-2222-2222-2222-222222222222";
constexpr const char *kUuid3 = "33333333-3333-3333-3333-333333333333";
constexpr const char *kUuid5 = "55555555-5555-5555-5555-555555555555";

struct NextOutputIdentity
{
    QByteArray model;
    QByteArray serial;
    wl_listener listener {};
    bool installed = false;
};

NextOutputIdentity g_nextIdentity;

void onHeadlessNewOutput(wl_listener *listener, void *data)
{
    Q_UNUSED(listener);
    auto *wlrOut = static_cast<wlr_output *>(data);
    if (!wlrOut)
        return;

    if (!g_nextIdentity.model.isEmpty()) {
        std::free(wlrOut->model);
        wlrOut->model = strdup(g_nextIdentity.model.constData());
    }
    if (!g_nextIdentity.serial.isEmpty()) {
        std::free(wlrOut->serial);
        wlrOut->serial = strdup(g_nextIdentity.serial.constData());
    }
}

void installHeadlessIdentityHook(WBackend *backend)
{
    if (g_nextIdentity.installed || !backend)
        return;

    wlr_backend *headless = nullptr;
    wlr_multi_for_each_backend(
        backend->handle(),
        [](wlr_backend *sub, void *data) {
            if (wlr_backend_is_headless(sub))
                *static_cast<wlr_backend **>(data) = sub;
        },
        &headless);
    if (!headless)
        return;

    g_nextIdentity.listener.notify = onHeadlessNewOutput;
    // Insert at the head of listener_list so model/serial are set before
    // wlr_multi_backend forwards new_output to WBackend::outputAdded().
    wl_list_insert(&headless->events.new_output.listener_list, &g_nextIdentity.listener.link);
    g_nextIdentity.installed = true;
}

template<typename ConfigType>
bool waitForConfigReady(ConfigType *config)
{
    if (!config)
        return false;
    if (config->isInitializeSucceeded())
        return true;
    if (config->isInitializeFailed())
        return false;

    QEventLoop loop;
    bool ok = false;
    QObject::connect(config,
                     &ConfigType::configInitializeSucceed,
                     &loop,
                     [&ok, &loop](auto *) {
                         ok = true;
                         loop.quit();
                     },
                     Qt::SingleShotConnection);
    QObject::connect(config,
                     &ConfigType::configInitializeFailed,
                     &loop,
                     [&ok, &loop]() {
                         ok = false;
                         loop.quit();
                     },
                     Qt::SingleShotConnection);
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    return ok;
}

} // namespace

class OutputStartupTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        auto *server = WaylandServer::instance();
        QVERIFY(server);
        auto *outputManager = server->outputHardware();
        QVERIFY(outputManager);
        installHeadlessIdentityHook(server->backend());
        QTRY_VERIFY_WITH_TIMEOUT(outputManager->initialOutputScanFinished()
                                     && outputManager->outputs().size() == 2,
                                 20s);
    }

    void init()
    {
        auto *server = WaylandServer::instance();
        QVERIFY(server && server->outputHardware());
        QCOMPARE(server->outputHardware()->outputs().size(), 2);
    }

    void cleanup()
    {
        auto *server = WaylandServer::instance();
        if (!server)
            return;
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root ? root->outputLayout() : nullptr;
        auto *groupManager = find_server_interface<OutputGroupManagerInterfaceV1>(server);

        for (const auto &wout : std::as_const(m_extraWOutputs)) {
            if (wout && wout->handle())
                wlr_output_destroy(wout->handle());
        }
        m_extraWOutputs.clear();

        if (outputManager) {
            QTRY_VERIFY_WITH_TIMEOUT(outputManager->outputs().size() == 2, 10s);
        }

        server->globalConfig()->setSingleOutputId(QString());

        if (groupManager && outputManager) {
            const auto groups = groupManager->effectiveGroups();
            for (const auto &group : groups)
                groupManager->dissolveGroup(group.name);
            QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        }

        if (outputManager && layout) {
            for (Output *output : std::as_const(outputManager->outputs())) {
                if (!output || !output->output())
                    continue;
                if (!output->output()->isEnabled())
                    output->enable();
                if (!layout->outputs().contains(output->output()))
                    layout->autoAdd(output->output());
            }
        }
    }

    void startupPersistedCopyModeCreatesMirrorDirectly()
    {
        auto *server = WaylandServer::instance();
        QVERIFY(server);
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root ? root->outputLayout() : nullptr;
        QVERIFY(layout);

        Output *out1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        Output *out2 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
        QVERIFY(out1 && out1->output());
        QVERIFY(out2 && out2->output());

        QCOMPARE(out1->getOutputId(), QStringLiteral("HEADLESS-1"));
        QCOMPARE(out2->getOutputId(), QStringLiteral("HEADLESS-2"));
        QVERIFY(out1->isSource());
        QVERIFY(!out2->isSource());
        QCOMPARE(out2->proxyOutput(), out1);
        QVERIFY(layout->outputs().contains(out1->output()));
        QVERIFY(!layout->outputs().contains(out2->output()));
        QCOMPARE(root->primaryOutput(), out1);
        QCOMPARE(outputManager->mode(), OutputManager::Mode::Copy);

        auto *groupManager = find_server_interface<OutputGroupManagerInterfaceV1>(server);
        QVERIFY(groupManager);
        const auto groups = groupManager->effectiveGroups();
        QCOMPARE(groups.size(), 1);
        QCOMPARE(groups.first().name, QString::fromLatin1(kStartupGroupName));
        QCOMPARE(groups.first().sourceUuid, QString::fromLatin1(kUuid1));
        QCOMPARE(groups.first().mirrorUuids, QStringList { QString::fromLatin1(kUuid2) });
    }

    void hotplugMirrorMemberCreatesMirrorDirectly()
    {
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *configManager = DConfigManager::instance();
        auto *groupManager = find_server_interface<OutputGroupManagerInterfaceV1>(server);
        QVERIFY(server && outputManager && root && configManager && groupManager);

        QString groupName;
        if (const auto groups = groupManager->effectiveGroups(); !groups.isEmpty()) {
            groupName = groups.first().name;
        } else {
            groupName = groupManager->createGroup(QString::fromLatin1(kUuid1),
                                                  { QString::fromLatin1(kUuid2) });
            QVERIFY(!groupName.isEmpty());
            QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);
        }

        const QString id = QStringLiteral("StartupMirrorSN-M1");
        auto *cfg = configManager->outputConfig(id);
        QVERIFY(waitForConfigReady(cfg));
        cfg->setUuid(QString::fromLatin1(kUuid3));
        cfg->setGroupName(groupName);
        cfg->setJoinTime(2000);
        cfg->setLastSetSourceTime(0);

        Output *out1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        QVERIFY(out1);

        QSignalSpy rowsInsertedSpy(root->outputModel(), &QAbstractItemModel::rowsInserted);
        QSignalSpy rowsRemovedSpy(root->outputModel(), &QAbstractItemModel::rowsRemoved);

        const int beforeOutputs = outputManager->outputs().size();
        WOutput *wout = addHeadlessOutputWithIdentity("StartupMirror", "SN-M1");
        QVERIFY(wout);

        QTRY_COMPARE_WITH_TIMEOUT(outputManager->outputs().size(), beforeOutputs + 1, 10s);
        Output *added = outputManager->findOutputByUuid(QString::fromLatin1(kUuid3));
        QVERIFY(added);
        QVERIFY(!added->isSource());
        QCOMPARE(added->proxyOutput(), out1);
        QVERIFY(root->outputLayout());
        QVERIFY(!root->outputLayout()->outputs().contains(wout));
        QCOMPARE(rowsInsertedSpy.count(), 1);
        QCOMPARE(rowsRemovedSpy.count(), 0);
        QCOMPARE(outputManager->mode(), OutputManager::Mode::Copy);
    }

    void hotplugNonSelectedSingleOutputStaysDisabled()
    {
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root ? root->outputLayout() : nullptr;
        auto *groupManager = find_server_interface<OutputGroupManagerInterfaceV1>(server);
        QVERIFY(server && outputManager && root && layout && groupManager);

        for (const auto &group : groupManager->effectiveGroups())
            QVERIFY(groupManager->dissolveGroup(group.name));
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);

        Output *out1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        QVERIFY(out1 && out1->output());
        server->globalConfig()->setSingleOutputId(out1->getOutputId());

        for (Output *output : std::as_const(outputManager->outputs())) {
            if (!output || output == out1 || !output->output())
                continue;
            if (output->output()->isEnabled()) {
                WOutputStateGuard state;
                wlr_output_state_set_enabled(state.get(), false);
                QVERIFY(wlr_output_commit_state(output->output()->handle(), state.get()));
            }
            if (layout->outputs().contains(output->output())) {
                layout->remove(output->output());
            }
        }
        QVERIFY(out1->output()->isEnabled());

        QSignalSpy rowsInsertedSpy(root->outputModel(), &QAbstractItemModel::rowsInserted);
        QSignalSpy rowsRemovedSpy(root->outputModel(), &QAbstractItemModel::rowsRemoved);

        const int beforeOutputs = outputManager->outputs().size();
        WOutput *wout = addHeadlessOutputWithIdentity("StartupSingle", "SN-S1");
        QVERIFY(wout);

        QTRY_COMPARE_WITH_TIMEOUT(outputManager->outputs().size(), beforeOutputs + 1, 10s);
        Output *added = outputManager->outputFor(wout);
        QVERIFY(added);
        QVERIFY(root->outputs().contains(added));
        QVERIFY(!wout->isEnabled());
        QVERIFY(!layout->outputs().contains(wout));
        QCOMPARE(rowsInsertedSpy.count(), 1);
        QCOMPARE(rowsRemovedSpy.count(), 0);
    }

    void hotplugPromotedSourceDemotesPreviousSource()
    {
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root ? root->outputLayout() : nullptr;
        auto *configManager = DConfigManager::instance();
        auto *groupManager = find_server_interface<OutputGroupManagerInterfaceV1>(server);
        QVERIFY(server && outputManager && root && layout && configManager && groupManager);

        for (const auto &group : groupManager->effectiveGroups())
            groupManager->dissolveGroup(group.name);
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        server->globalConfig()->setSingleOutputId(QString());

        Output *out2 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
        QVERIFY(out2 && out2->output());
        out2->enable();
        if (!layout->outputs().contains(out2->output())) {
            layout->autoAdd(out2->output());
        }
        QTRY_VERIFY_WITH_TIMEOUT(out2->output()->isEnabled() && !out2->geometry().isEmpty(), 5s);

        const QString groupName = groupManager->createGroup(QString::fromLatin1(kUuid2), {});
        QVERIFY(!groupName.isEmpty());

        const QString id = QStringLiteral("StartupPromotedSN-P1");
        auto *cfg = configManager->outputConfig(id);
        QVERIFY(waitForConfigReady(cfg));
        const qlonglong futureSourceTime = QDateTime::currentMSecsSinceEpoch() + 100000;
        cfg->setUuid(QString::fromLatin1(kUuid5));
        cfg->setGroupName(groupName);
        cfg->setJoinTime(1000);
        cfg->setLastSetSourceTime(futureSourceTime);

        const int beforeOutputs = outputManager->outputs().size();
        WOutput *wout = addHeadlessOutputWithIdentity("StartupPromoted", "SN-P1");
        QVERIFY(wout);

        QTRY_COMPARE_WITH_TIMEOUT(outputManager->outputs().size(), beforeOutputs + 1, 10s);
        QTRY_VERIFY_WITH_TIMEOUT(
            [&]() {
                Output *promoted = outputManager->findOutputByUuid(QString::fromLatin1(kUuid5));
                Output *currentOut2 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
                return promoted && promoted->isSource()
                    && currentOut2 && !currentOut2->isSource()
                    && currentOut2->proxyOutput() == promoted
                    && layout->outputs().contains(promoted->output())
                    && !layout->outputs().contains(currentOut2->output());
            }(),
            10s);
        QCOMPARE(outputManager->mode(), OutputManager::Mode::Copy);
    }

    void hotplugSavedConfigCommitsDirectly()
    {
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *groupManager = find_server_interface<OutputGroupManagerInterfaceV1>(server);
        auto *configManager = DConfigManager::instance();
        QVERIFY(server && outputManager && groupManager && configManager);

        // Leave copy mode so the newly plugged output enters as a normal extension output.
        for (const auto &group : groupManager->effectiveGroups()) {
            groupManager->dissolveGroup(group.name);
        }
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);

        const QString id = QStringLiteral("StartupDirectSN-D1");
        auto *cfg = configManager->outputConfig(id);
        QVERIFY(waitForConfigReady(cfg));
        cfg->setWidth(1920);
        cfg->setHeight(1080);
        cfg->setRefresh(60000);
        cfg->setScale(1.5);
        cfg->setTransform(WL_OUTPUT_TRANSFORM_90);
        cfg->setX(2000);
        cfg->setY(0);

        WOutput *wout = addHeadlessOutputWithIdentity("StartupDirect", "SN-D1", 1920, 1080);
        QVERIFY(wout);

        Output *added = outputManager->outputFor(wout);
        QVERIFY(added);
        QVERIFY(added->isSource());
        QVERIFY(wout->isEnabled());
        // Only a direct initial commit (not staged next-frame extraState) updates
        // physical scale and orientation synchronously during outputAdded.
        QCOMPARE(wout->handle()->width, 1920);
        QCOMPARE(wout->handle()->height, 1080);
        QCOMPARE(wout->scale(), 1.5);
        QCOMPARE(wout->orientation(), WOutput::Transform::R90);
        QCOMPARE(added->geometry().topLeft(), QPointF(2000, 0));
    }

    void extensionToCopyModeRemovesMirrorFromLayoutAndClampsCursor()
    {
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root ? root->outputLayout() : nullptr;
        auto *groupManager = find_server_interface<OutputGroupManagerInterfaceV1>(server);
        QVERIFY(server && outputManager && root && layout && groupManager);

        for (const auto &group : groupManager->effectiveGroups())
            groupManager->dissolveGroup(group.name);
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        server->globalConfig()->setSingleOutputId(QString());
        QTRY_VERIFY_WITH_TIMEOUT(layout->outputs().size() == 2, 5s);

        Output *out1 = root->primaryOutput();
        Output *out2 = nullptr;
        for (Output *candidate : std::as_const(outputManager->outputs())) {
            if (candidate && candidate != out1) {
                out2 = candidate;
                break;
            }
        }
        QVERIFY(out1 && out1->output() && out2 && out2->output());
        QTRY_VERIFY_WITH_TIMEOUT(!out1->geometry().isEmpty() && !out2->geometry().isEmpty(), 5s);

        const QRectF oldMirrorGeo = out2->geometry();
        QVERIFY(!out1->geometry().contains(oldMirrorGeo.center()));
        QCOMPARE(root->outputAt(oldMirrorGeo.center()), out2);

        const QString out1Uuid = out1->uuid();
        const QString out2Uuid = out2->uuid();
        const QString groupName = groupManager->createGroup(out1Uuid, { out2Uuid });
        QVERIFY(!groupName.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);

        Output *source = outputManager->findOutputByUuid(out1Uuid);
        Output *mirror = outputManager->findOutputByUuid(out2Uuid);
        QVERIFY(source && source->isSource() && source->output());
        QVERIFY(mirror && !mirror->isSource() && mirror->output());

        QVERIFY(layout->outputs().contains(source->output()));
        QVERIFY(!layout->outputs().contains(mirror->output()));
        QCOMPARE(root->outputAt(oldMirrorGeo.center()), nullptr);
        QVERIFY(!wlr_output_layout_output_at(layout->handle(),
                                             oldMirrorGeo.center().x(),
                                             oldMirrorGeo.center().y()));

        // Moving cursor past the source boundary must stay clamped inside source.
        QVERIFY(root->cursor() && root->cursor()->handle());
        const QPointF sourceCenter = source->geometry().center();
        wlr_cursor_warp(root->cursor()->handle(), nullptr, sourceCenter.x(), sourceCenter.y());
        wlr_cursor_move(root->cursor()->handle(),
                        nullptr,
                        source->geometry().width() + oldMirrorGeo.width() + 200.0,
                        0.0);
        QVERIFY(source->geometry().contains(root->cursor()->position()));

        // Dissolving copy mode restores both outputs into m_outputLayout.
        QVERIFY(groupManager->dissolveGroup(groupName));
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        Output *restoredOut2 = outputManager->findOutputByUuid(out2Uuid);
        QVERIFY(restoredOut2 && restoredOut2->isSource() && restoredOut2->output());
        QTRY_VERIFY_WITH_TIMEOUT(layout->outputs().contains(restoredOut2->output()), 5s);
    }

private:
    WOutput *addHeadlessOutputWithIdentity(const QByteArray &model,
                                           const QByteArray &serial,
                                           int width = 1920,
                                           int height = 1080)
    {
        auto *server = WaylandServer::instance();
        g_nextIdentity.model = model;
        g_nextIdentity.serial = serial;
        WOutput *wout = add_headless_output(server->backend(), false, width, height);
        g_nextIdentity.model.clear();
        g_nextIdentity.serial.clear();
        if (wout)
            m_extraWOutputs.append(wout);
        return wout;
    }

    QList<QPointer<WOutput>> m_extraWOutputs;
};

int main(int argc, char *argv[])
{
    qputenv("QML_DISABLE_DISK_CACHE", "1");
    qputenv("TREELAND_DISABLE_WALLPAPER", "1");

    TestDConfigService dconfigService;
    const auto stopDConfig = qScopeGuard([&dconfigService] { dconfigService.stop(); });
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

    auto *globalConfig = dConfigManager.globalConfig();
    auto *cfg1 = dConfigManager.outputConfig(QStringLiteral("HEADLESS-1"));
    auto *cfg2 = dConfigManager.outputConfig(QStringLiteral("HEADLESS-2"));
    if (!waitForConfigReady(globalConfig) || !waitForConfigReady(cfg1)
        || !waitForConfigReady(cfg2)) {
        return 1;
    }

    globalConfig->setOutputGroups(QString::fromLatin1(kStartupGroupName));
    cfg1->setUuid(QString::fromLatin1(kUuid1));
    cfg1->setGroupName(QString::fromLatin1(kStartupGroupName));
    cfg1->setJoinTime(1000);
    cfg1->setLastSetSourceTime(2000);

    cfg2->setUuid(QString::fromLatin1(kUuid2));
    cfg2->setGroupName(QString::fromLatin1(kStartupGroupName));
    cfg2->setJoinTime(1500);
    cfg2->setLastSetSourceTime(0);

    Treeland::Treeland treeland;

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

    OutputStartupTest test;
    const int result = QTest::qExec(&test, argc, argv);
    dconfigService.stop();
    std::fflush(nullptr);
    std::_Exit(result);
}

#include "main.moc"
