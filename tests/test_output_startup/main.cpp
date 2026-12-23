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
#include <QCoreApplication>
#include <QDateTime>
#include <QEventLoop>
#include <QList>
#include <QMetaObject>
#include <QPointer>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QThread>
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

template<typename ConfigType>
void flushConfig(ConfigType *config)
{
    if (!config || !config->config())
        return;
    if (config->config()->thread() != QThread::currentThread()) {
        auto *raw = config->config();
        // Wait for queued setValue() RPCs and perform a follow-up synchronous
        // D-Bus roundtrip so any valueChanged echoes are queued on
        // DConfig::globalThread() before the second barrier drains them.
        QMetaObject::invokeMethod(raw, [raw] { (void)raw->keyList(); }, Qt::BlockingQueuedConnection);
        QMetaObject::invokeMethod(raw, [] {}, Qt::BlockingQueuedConnection);
    }
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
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
        server->globalConfig()->setPrimaryOutputId(QString());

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

        flushConfig(server->globalConfig());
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
        flushConfig(server->globalConfig());
        QCOMPARE(server->globalConfig()->singleOutputId(), out1->getOutputId());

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
        server->globalConfig()->setPrimaryOutputId(QString());
        flushConfig(server->globalConfig());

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
        server->globalConfig()->setPrimaryOutputId(QString());
        flushConfig(server->globalConfig());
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

    void mirrorPrimaryDelegatesToGroupSourceAndRestoresOnLeave()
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
        flushConfig(server->globalConfig());
        QTRY_VERIFY_WITH_TIMEOUT(layout->outputs().size() == 2, 5s);

        const QString out3Id = QStringLiteral("StartupPrimarySN-P3");
        auto *cfg3 = configManager->outputConfig(out3Id);
        QVERIFY(waitForConfigReady(cfg3));
        const QString out3Uuid = QStringLiteral("00000000-0000-0000-0000-000000000099");
        cfg3->setUuid(out3Uuid);
        WOutput *wout3 = addHeadlessOutputWithIdentity("StartupPrimary", "SN-P3");
        QVERIFY(wout3);
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->outputs().size(), 3, 10s);

        Output *out1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        Output *out2 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
        Output *out3 = outputManager->findOutputByUuid(out3Uuid);
        QVERIFY(out1 && out2 && out3);
        QVERIFY(out1->output() && out2->output() && out3->output());
        QTRY_VERIFY_WITH_TIMEOUT(out1->output()->isEnabled()
                                     && out2->output()->isEnabled()
                                     && out3->output()->isEnabled(),
                                 5s);

        const QString out1Id = out1->getOutputId();
        const QString out3IdActual = out3->getOutputId();
        QCOMPARE(out3IdActual, out3Id);

        // 0. When primaryOutputId is empty (fresh session default primary),
        // temporary delegation and restoration still work without writing config.
        server->globalConfig()->setPrimaryOutputId(QString());
        flushConfig(server->globalConfig());
        QTRY_VERIFY_WITH_TIMEOUT(server->globalConfig()->primaryOutputId().isEmpty(), 5s);
        outputManager->setPrimaryOutput(out1, false);
        QCOMPARE(root->primaryOutput(), out1);

        const QString group0 = groupManager->createGroup(out3Uuid, { QString::fromLatin1(kUuid1) });
        QVERIFY(!group0.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);
        Output *source3 = outputManager->findOutputByUuid(out3Uuid);
        Output *mirror1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        QVERIFY(source3 && source3->isSource());
        QVERIFY(mirror1 && !mirror1->isSource());
        QCOMPARE(root->primaryOutput(), source3);
        QVERIFY(server->globalConfig()->primaryOutputId().isEmpty());

        QVERIFY(groupManager->dissolveGroup(group0));
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        Output *restored1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        QVERIFY(restored1 && restored1->isSource());
        QCOMPARE(root->primaryOutput(), restored1);
        QVERIFY(server->globalConfig()->primaryOutputId().isEmpty());

        // 1. Out1 is persisted primary; out2 sits as an unrelated extension display
        // ahead of out3. Making out1 a mirror of out3 must temporarily delegate
        // primary to out3 (the group's source), never out2, without mutating config.
        outputManager->setPrimaryOutput(restored1, true);
        QTRY_COMPARE_WITH_TIMEOUT(server->globalConfig()->primaryOutputId(), out1Id, 5s);
        QCOMPARE(root->primaryOutput(), restored1);

        const QString groupA = groupManager->createGroup(out3Uuid, { QString::fromLatin1(kUuid1) });
        QVERIFY(!groupA.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);

        source3 = outputManager->findOutputByUuid(out3Uuid);
        mirror1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        QVERIFY(source3 && source3->isSource());
        QVERIFY(mirror1 && !mirror1->isSource());
        QCOMPARE(root->primaryOutput(), source3);
        QCOMPARE(server->globalConfig()->primaryOutputId(), out1Id);

        // Dissolving group restores out1 as primary.
        QVERIFY(groupManager->dissolveGroup(groupA));
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        restored1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        QVERIFY(restored1 && restored1->isSource());
        QCOMPARE(root->primaryOutput(), restored1);
        QCOMPARE(server->globalConfig()->primaryOutputId(), out1Id);

        // 2. Removing only out1 from an active 3-screen copy group {source: out3,
        // mirrors: [out1, out2]} restores out1 as primary while out2 stays mirrored.
        const QString groupB = groupManager->createGroup(
            out3Uuid,
            { QString::fromLatin1(kUuid1), QString::fromLatin1(kUuid2) });
        QVERIFY(!groupB.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);
        source3 = outputManager->findOutputByUuid(out3Uuid);
        QCOMPARE(root->primaryOutput(), source3);
        QCOMPARE(server->globalConfig()->primaryOutputId(), out1Id);

        outputManager->writeOutputGroupMembership(QString::fromLatin1(kUuid1), QString(), 0, 0);
        groupManager->notifyOutputAvailabilityChanged();
        QTRY_VERIFY_WITH_TIMEOUT(
            [&]() {
                Output *curr1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
                Output *curr2 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
                return curr1 && curr1->isSource() && curr2 && !curr2->isSource();
            }(),
            5s);
        QCOMPARE(outputManager->mode(), OutputManager::Mode::Copy);
        restored1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        QCOMPARE(root->primaryOutput(), restored1);
        QCOMPARE(server->globalConfig()->primaryOutputId(), out1Id);

        QVERIFY(groupManager->dissolveGroup(groupB));
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);

        // 3. Explicit primary change to source3 during copy mode persists and
        // stays on out3 after dissolving.
        const QString groupC = groupManager->createGroup(out3Uuid, { QString::fromLatin1(kUuid1) });
        QVERIFY(!groupC.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);
        source3 = outputManager->findOutputByUuid(out3Uuid);
        QCOMPARE(root->primaryOutput(), source3);

        outputManager->setPrimaryOutput(source3, true);
        QTRY_COMPARE_WITH_TIMEOUT(server->globalConfig()->primaryOutputId(), out3Id, 5s);

        QVERIFY(groupManager->dissolveGroup(groupC));
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        QCOMPARE(root->primaryOutput(), source3);
        QCOMPARE(server->globalConfig()->primaryOutputId(), out3Id);
    }

    void mirrorPrimaryFollowsSourceChanges()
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
        flushConfig(server->globalConfig());
        QTRY_VERIFY_WITH_TIMEOUT(layout->outputs().size() == 2, 5s);

        const QString out3Id = QStringLiteral("StartupFollowSN-P3");
        const QString out4Id = QStringLiteral("StartupFollowSN-P4");
        auto *cfg3 = configManager->outputConfig(out3Id);
        auto *cfg4 = configManager->outputConfig(out4Id);
        QVERIFY(waitForConfigReady(cfg3) && waitForConfigReady(cfg4));
        const QString out3Uuid = QStringLiteral("00000000-0000-0000-0000-000000000103");
        const QString out4Uuid = QStringLiteral("00000000-0000-0000-0000-000000000104");
        cfg3->setUuid(out3Uuid);
        cfg4->setUuid(out4Uuid);

        WOutput *wout3 = addHeadlessOutputWithIdentity("StartupFollow", "SN-P3");
        WOutput *wout4 = addHeadlessOutputWithIdentity("StartupFollow", "SN-P4");
        QVERIFY(wout3 && wout4);
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->outputs().size(), 4, 10s);

        Output *out1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        Output *out2 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
        Output *out3 = outputManager->findOutputByUuid(out3Uuid);
        Output *out4 = outputManager->findOutputByUuid(out4Uuid);
        QVERIFY(out1 && out2 && out3 && out4);
        QTRY_VERIFY_WITH_TIMEOUT(out1->output() && out1->output()->isEnabled()
                                     && out2->output() && out2->output()->isEnabled()
                                     && out3->output() && out3->output()->isEnabled()
                                     && out4->output() && out4->output()->isEnabled(),
                                 5s);
        const QString out1Id = out1->getOutputId();

        // Persist out1 as primary; keep out2 outside the copy group so any
        // wrong fallback to an unrelated extension display is caught.
        outputManager->setPrimaryOutput(out1, true);
        QTRY_COMPARE_WITH_TIMEOUT(server->globalConfig()->primaryOutputId(), out1Id, 5s);
        QCOMPARE(root->primaryOutput(), out1);

        const QString groupName = groupManager->createGroup(
            out3Uuid,
            { QString::fromLatin1(kUuid1), out4Uuid });
        QVERIFY(!groupName.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);
        QCOMPARE(root->primaryOutput(), outputManager->findOutputByUuid(out3Uuid));
        QCOMPARE(server->globalConfig()->primaryOutputId(), out1Id);

        // A. set_source from out3 to out4: runtime primary follows out4.
        const qlonglong newerSourceTime = QDateTime::currentMSecsSinceEpoch() + 10000;
        outputManager->writeOutputGroupMembership(
            out4Uuid, groupName, newerSourceTime, newerSourceTime);
        groupManager->notifyOutputAvailabilityChanged();
        QTRY_VERIFY_WITH_TIMEOUT(
            [&]() {
                Output *c1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
                Output *c3 = outputManager->findOutputByUuid(out3Uuid);
                Output *c4 = outputManager->findOutputByUuid(out4Uuid);
                return c4 && c4->isSource()
                    && c1 && !c1->isSource() && c1->proxyOutput() == c4
                    && c3 && !c3->isSource() && c3->proxyOutput() == c4;
            }(),
            5s);
        QCOMPARE(root->primaryOutput(), outputManager->findOutputByUuid(out4Uuid));
        QCOMPARE(server->globalConfig()->primaryOutputId(), out1Id);

        // B. Disable current source (out4): runtime primary moves to promoted
        // source out3 (never unrelated out2), keeping config on out1Id.
        out4 = outputManager->findOutputByUuid(out4Uuid);
        QVERIFY(out4 && out4->output());
        {
            WOutputStateGuard state;
            wlr_output_state_set_enabled(state.get(), false);
            QVERIFY(wlr_output_commit_state(out4->output()->handle(), state.get()));
        }
        groupManager->notifyOutputAvailabilityChanged();
        QTRY_VERIFY_WITH_TIMEOUT(
            [&]() {
                Output *c1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
                Output *c3 = outputManager->findOutputByUuid(out3Uuid);
                return c3 && c3->isSource()
                    && c1 && !c1->isSource() && c1->proxyOutput() == c3;
            }(),
            5s);
        QCOMPARE(root->primaryOutput(), outputManager->findOutputByUuid(out3Uuid));
        QCOMPARE(server->globalConfig()->primaryOutputId(), out1Id);

        // C. Re-enable out4: out4 reclaims source (newer lastSetSourceTime) and
        // runtime primary follows back to out4.
        out4 = outputManager->findOutputByUuid(out4Uuid);
        QVERIFY(out4 && out4->output());
        out4->enable();
        QTRY_VERIFY_WITH_TIMEOUT(out4->output()->isEnabled(), 5s);
        groupManager->notifyOutputAvailabilityChanged();
        QTRY_VERIFY_WITH_TIMEOUT(
            [&]() {
                Output *c1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
                Output *c3 = outputManager->findOutputByUuid(out3Uuid);
                Output *c4 = outputManager->findOutputByUuid(out4Uuid);
                return c4 && c4->isSource()
                    && c1 && !c1->isSource() && c1->proxyOutput() == c4
                    && c3 && !c3->isSource() && c3->proxyOutput() == c4;
            }(),
            5s);
        QCOMPARE(root->primaryOutput(), outputManager->findOutputByUuid(out4Uuid));
        QCOMPARE(server->globalConfig()->primaryOutputId(), out1Id);

        // D. Unplug out4: runtime primary moves to remaining group source out3
        // instead of falling back to unrelated extension output out2.
        m_extraWOutputs.removeOne(wout4);
        wlr_output_destroy(wout4->handle());
        wout4 = nullptr;
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->outputs().size(), 3, 10s);
        QTRY_VERIFY_WITH_TIMEOUT(
            [&]() {
                Output *c1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
                Output *c3 = outputManager->findOutputByUuid(out3Uuid);
                return c3 && c3->isSource()
                    && c1 && !c1->isSource() && c1->proxyOutput() == c3;
            }(),
            5s);
        QCOMPARE(root->primaryOutput(), outputManager->findOutputByUuid(out3Uuid));
        QCOMPARE(server->globalConfig()->primaryOutputId(), out1Id);

        // E. Unplug out3 (only out1 left in group): out1 becomes normal source
        // and immediately reclaims primary instead of leaving it on out2.
        m_extraWOutputs.removeOne(wout3);
        wlr_output_destroy(wout3->handle());
        wout3 = nullptr;
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->outputs().size(), 2, 10s);
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        Output *restored1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        QVERIFY(restored1 && restored1->isSource());
        QCOMPARE(root->primaryOutput(), restored1);
        QCOMPARE(server->globalConfig()->primaryOutputId(), out1Id);
    }

    void singleOutputTopologyNormalizedAndRestored()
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
        server->globalConfig()->setPrimaryOutputId(QString());
        flushConfig(server->globalConfig());

        // Disable and remove the baseline outputs so the layout contains only
        // the two saved outputs under test.
        for (Output *base : std::as_const(outputManager->outputs())) {
            if (!base || !base->output())
                continue;
            if (base->output()->isEnabled()) {
                WOutputStateGuard state;
                wlr_output_state_set_enabled(state.get(), false);
                QVERIFY(wlr_output_commit_state(base->output()->handle(), state.get()));
            }
            if (layout->outputs().contains(base->output()))
                layout->remove(base->output());
        }
        QCOMPARE(layout->outputs().size(), 0);

        const QString topId = QStringLiteral("StartupNormSN-TOP");
        const QString botId = QStringLiteral("StartupNormSN-BOT");
        const QString topUuid = QStringLiteral("00000000-0000-0000-0000-000000000201");
        const QString botUuid = QStringLiteral("00000000-0000-0000-0000-000000000202");

        auto *cfgTop = configManager->outputConfig(topId);
        auto *cfgBot = configManager->outputConfig(botId);
        QVERIFY(waitForConfigReady(cfgTop) && waitForConfigReady(cfgBot));

        cfgTop->setUuid(topUuid);
        cfgTop->setWidth(1920);
        cfgTop->setHeight(1080);
        cfgTop->setRefresh(60000);
        cfgTop->setScale(1.0);
        cfgTop->setTransform(WL_OUTPUT_TRANSFORM_NORMAL);
        cfgTop->setX(0);
        cfgTop->setY(0);

        cfgBot->setUuid(botUuid);
        cfgBot->setWidth(1920);
        cfgBot->setHeight(1080);
        cfgBot->setRefresh(60000);
        cfgBot->setScale(1.0);
        cfgBot->setTransform(WL_OUTPUT_TRANSFORM_NORMAL);
        cfgBot->setX(0);
        cfgBot->setY(1080);
        flushConfig(cfgTop);
        flushConfig(cfgBot);

        WOutput *wtop = addHeadlessOutputWithIdentity("StartupNorm", "SN-TOP", 1920, 1080);
        WOutput *wbot = addHeadlessOutputWithIdentity("StartupNorm", "SN-BOT", 1920, 1080);
        QVERIFY(wtop && wbot);

        Output *top = outputManager->outputFor(wtop);
        Output *bot = outputManager->outputFor(wbot);
        QVERIFY(top && bot);
        QCOMPARE(layout->outputs().size(), 2);
        QCOMPARE(top->geometry().topLeft(), QPointF(0, 0));
        QCOMPARE(bot->geometry().topLeft(), QPointF(0, 1080));

        // 1. Unplug top: sole remaining bot must sit at (0, 0) while keeping its
        // persisted multi-screen (0, 1080) coordinate intact.
        m_extraWOutputs.removeOne(wtop);
        wlr_output_destroy(wtop->handle());
        wtop = nullptr;
        QTRY_COMPARE_WITH_TIMEOUT(layout->outputs().size(), 1, 5s);
        QCOMPARE(bot->geometry().topLeft(), QPointF(0, 0));
        QCOMPARE(cfgBot->x(), 0LL);
        QCOMPARE(cfgBot->y(), 1080LL);

        // 2. Plugging and unplugging an unsaved temporary output must not drift
        // bot away from (0, 0) or overwrite its saved position.
        WOutput *wtmp = addHeadlessOutputWithIdentity("StartupNorm", "SN-TMP", 1920, 1080);
        QVERIFY(wtmp);
        QTRY_COMPARE_WITH_TIMEOUT(layout->outputs().size(), 2, 5s);
        QCOMPARE(bot->geometry().topLeft(), QPointF(0, 0));
        m_extraWOutputs.removeOne(wtmp);
        wlr_output_destroy(wtmp->handle());
        wtmp = nullptr;
        QTRY_COMPARE_WITH_TIMEOUT(layout->outputs().size(), 1, 5s);
        QCOMPARE(bot->geometry().topLeft(), QPointF(0, 0));
        QCOMPARE(cfgBot->x(), 0LL);
        QCOMPARE(cfgBot->y(), 1080LL);

        // 3. Re-plug top: multi-screen (0, 0) / (0, 1080) layout is restored.
        wtop = addHeadlessOutputWithIdentity("StartupNorm", "SN-TOP", 1920, 1080);
        QVERIFY(wtop);
        top = outputManager->outputFor(wtop);
        QVERIFY(top);
        QCOMPARE(layout->outputs().size(), 2);
        QCOMPARE(top->geometry().topLeft(), QPointF(0, 0));
        QCOMPARE(bot->geometry().topLeft(), QPointF(0, 1080));

        // 4. Copy mode with bot as source and top as mirror normalizes bot to
        // (0, 0); dissolving restores (0, 0) and (0, 1080).
        const QString groupName = groupManager->createGroup(botUuid, { topUuid });
        QVERIFY(!groupName.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);
        bot = outputManager->findOutputByUuid(botUuid);
        QVERIFY(bot && bot->isSource());
        QCOMPARE(layout->outputs().size(), 1);
        QCOMPARE(bot->geometry().topLeft(), QPointF(0, 0));
        QCOMPARE(cfgBot->y(), 1080LL);

        QVERIFY(groupManager->dissolveGroup(groupName));
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(layout->outputs().size(), 2, 5s);
        top = outputManager->findOutputByUuid(topUuid);
        bot = outputManager->findOutputByUuid(botUuid);
        QVERIFY(top && top->isSource() && bot && bot->isSource());
        QCOMPARE(top->geometry().topLeft(), QPointF(0, 0));
        QCOMPARE(bot->geometry().topLeft(), QPointF(0, 1080));

        // 5. Configured single-output mode targeting bot: unplugging and
        // re-plugging bot disables top and normalizes bot to (0, 0) while
        // preserving cfgBot->y() == 1080.
        server->globalConfig()->setSingleOutputId(botId);
        flushConfig(server->globalConfig());
        m_extraWOutputs.removeOne(wbot);
        wlr_output_destroy(wbot->handle());
        wbot = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(!outputManager->findOutputByUuid(botUuid), 5s);

        wbot = addHeadlessOutputWithIdentity("StartupNorm", "SN-BOT", 1920, 1080);
        QVERIFY(wbot);
        bot = outputManager->outputFor(wbot);
        top = outputManager->findOutputByUuid(topUuid);
        QVERIFY(bot && bot->output() && top && top->output());
        QTRY_COMPARE_WITH_TIMEOUT(layout->outputs().size(), 1, 5s);
        QVERIFY(bot->output()->isEnabled());
        QVERIFY(!top->output()->isEnabled());
        QVERIFY(!layout->outputs().contains(top->output()));
        QCOMPARE(bot->geometry().topLeft(), QPointF(0, 0));
        QCOMPARE(cfgBot->x(), 0LL);
        QCOMPARE(cfgBot->y(), 1080LL);

        server->globalConfig()->setSingleOutputId(QString());
        flushConfig(server->globalConfig());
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
