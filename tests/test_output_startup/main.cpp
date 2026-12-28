// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "core/rootsurfacecontainer.h"
#include "core/treeland.h"
#include "core/waylandserver.h"
#include "dconfig/dconfigmanager.h"
#include "modules/output-group/outputgroupmanagerinterfacev1.h"
#include "output/output.h"
#include "output/outputmanager.h"
#include "outputconfig.hpp"
#include "server-bridge.h"
#include "session/session.h"
#include "session/sessionoutputchannel.h"
#include "session/sessionmanager.h"
#include "session/sessionoutputmanager.h"
#include "test-dconfig-service.h"
#include "test-environment.h"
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
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QEventLoop>
#include <QList>
#include <QMetaObject>
#include <QPointer>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QThread>
#include <QTimer>
#include <QtTest>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>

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
    QByteArray name;
    bool emulateDrm = false;
    wl_listener listener {};
    bool installed = false;
};

NextOutputIdentity g_nextIdentity;
QSet<wlr_output *> g_fakeDrmOutputs;

void onHeadlessNewOutput(wl_listener *listener, void *data)
{
    Q_UNUSED(listener);
    auto *wlrOut = static_cast<wlr_output *>(data);
    if (!wlrOut)
        return;

    if (g_nextIdentity.emulateDrm)
        g_fakeDrmOutputs.insert(wlrOut);

    if (!g_nextIdentity.model.isEmpty()) {
        std::free(wlrOut->model);
        wlrOut->model = strdup(g_nextIdentity.model.constData());
    }
    if (!g_nextIdentity.serial.isEmpty()) {
        std::free(wlrOut->serial);
        wlrOut->serial = strdup(g_nextIdentity.serial.constData());
    }
    if (!g_nextIdentity.name.isEmpty()) {
        std::free(wlrOut->name);
        wlrOut->name = strdup(g_nextIdentity.name.constData());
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

// Writes a value to the DConfig service directly, so a config wrapper later
// created for the same output loads it as an already stored value.
bool storeOutputServiceValue(const QString &outputId, const QString &key, const QVariant &value)
{
    QDBusMessage request = QDBusMessage::createMethodCall(
        QStringLiteral("org.desktopspec.ConfigManager"),
        QStringLiteral("/"),
        QStringLiteral("org.desktopspec.ConfigManager"),
        QStringLiteral("acquireManager"));
    request.setArguments({ QStringLiteral("org.deepin.dde.treeland"),
                           QStringLiteral("org.deepin.dde.treeland.output"),
                           QStringLiteral("/") + outputId });
    const QDBusMessage reply = QDBusConnection::systemBus().call(request);
    const QString path = reply.arguments().value(0).value<QDBusObjectPath>().path();
    if (path.isEmpty())
        return false;

    QDBusInterface manager(QStringLiteral("org.desktopspec.ConfigManager"),
                           path,
                           QStringLiteral("org.desktopspec.ConfigManager.Manager"),
                           QDBusConnection::systemBus());
    if (!manager.isValid())
        return false;
    const QDBusMessage stored = manager.call(QStringLiteral("setValue"),
                                             key,
                                             QVariant::fromValue(QDBusVariant(value)));
    return stored.type() != QDBusMessage::ErrorMessage;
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

// Single-output mode can only be exercised race-free as a startup input: a
// live DConfig setValue() has no ack, so the daemon's asynchronous echo of
// the previous value can briefly overwrite the local cache right after the
// write, and an assertion made immediately afterwards can read that stale
// value. See main() below, which seeds globalConfig's singleOutputId before
// the compositor starts when this is set.
bool singleOutputStartupSeeded()
{
    return qgetenv("TREELAND_TEST_SINGLE_OUTPUT_STARTUP") == "1";
}

class TestLidSwitch
{
public:
    explicit TestLidSwitch(WBackend *backend)
    {
        static const wlr_switch_impl impl { "test-lid-switch" };
        wlr_switch_init(&m_handle, &impl, "test-lid-switch");
        if (backend && backend->handle())
            wl_signal_emit_mutable(&backend->handle()->events.new_input, &m_handle.base);
    }

    ~TestLidSwitch()
    {
        if (m_lidClosed)
            emitToggle(WLR_SWITCH_TYPE_LID, WLR_SWITCH_STATE_OFF);
        wlr_switch_finish(&m_handle);
    }

    void setLidClosed(bool closed)
    {
        m_lidClosed = closed;
        emitToggle(WLR_SWITCH_TYPE_LID,
                   closed ? WLR_SWITCH_STATE_ON : WLR_SWITCH_STATE_OFF);
    }

    void emitToggle(wlr_switch_type type, wlr_switch_state state)
    {
        wlr_switch_toggle_event event {
            .time_msec = 0,
            .switch_type = type,
            .switch_state = state,
        };
        wl_signal_emit_mutable(&m_handle.events.toggle, &event);
    }

private:
    wlr_switch m_handle {};
    bool m_lidClosed = false;
};

} // namespace

// The headless test backend cannot create DRM outputs. Interpose only this
// predicate so the eDP/LVDS/DSI fixtures exercise the real output-manager
// path; all other outputs still use wlroots' implementation.
extern "C" bool wlr_output_is_drm(wlr_output *output)
{
    if (output && g_fakeDrmOutputs.contains(output))
        return true;

    static const auto realFunction =
        reinterpret_cast<bool (*)(wlr_output *)>(dlsym(RTLD_NEXT, "wlr_output_is_drm"));
    Q_ASSERT(realFunction);
    return realFunction ? realFunction(output) : false;
}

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
        // The seeded run executes exactly one case per process and the
        // process exits right after, so there is nothing shared left to
        // reset.
        if (singleOutputStartupSeeded())
            return;
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root ? root->outputLayout() : nullptr;
        auto *groupManager = find_server_interface<OutputGroupManagerInterfaceV1>(server);

        for (const auto &wout : std::as_const(m_extraWOutputs)) {
            if (wout && wout->handle()) {
                auto *handle = wout->handle();
                wlr_output_destroy(handle);
                g_fakeDrmOutputs.remove(handle);
            }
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
                    output->activate();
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

    void storedUuidIsKeptWhenTheConfigIsNotReadyYet()
    {
        const QString outputId = QStringLiteral("StartupStoredSN-ST");
        const QString storedUuid = QStringLiteral("88888888-8888-8888-8888-888888888888");
        // Store the identity before the output appears, so the config wrapper is
        // created by outputAdded() and starts uninitialized.
        QVERIFY(storeOutputServiceValue(outputId, QStringLiteral("uuid"), storedUuid));

        auto *server = WaylandServer::instance();
        QVERIFY(server);
        auto *outputManager = server->outputHardware();
        auto *configManager = DConfigManager::instance();
        QVERIFY(outputManager && configManager);

        WOutput *wout = addHeadlessOutputWithIdentity("StartupStored", "SN-ST");
        QVERIFY(wout);
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->outputs().size(), 3, 10s);

        auto *cfg = configManager->outputConfig(outputId);
        QVERIFY(waitForConfigReady(cfg));
        QCOMPARE(cfg->uuid(), storedUuid);
        QVERIFY(outputManager->findOutputByUuid(storedUuid));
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

    // Single-output mode is seeded as a startup input in the dedicated
    // test_output_startup_single_output run (see main() and
    // singleOutputStartupSeeded()) instead of being written to DConfig here:
    // DConfig's setValue() has no ack, and the daemon's asynchronous echo of
    // the previous value can briefly overwrite the local cache right after a
    // runtime write, racing an assertion made immediately afterwards.
    void hotplugNonSelectedSingleOutputStaysDisabled()
    {
        if (!singleOutputStartupSeeded())
            QSKIP("requires the TREELAND_TEST_SINGLE_OUTPUT_STARTUP seed; see "
                  "test_output_startup_single_output");

        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root ? root->outputLayout() : nullptr;
        QVERIFY(server && outputManager && root && layout);

        // The initial output scan already converged on the seeded
        // single-output selection before this test runs, so these read no
        // runtime write-then-read-back race.
        Output *out1 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        Output *out2 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
        QVERIFY(out1 && out1->output());
        QVERIFY(out2 && out2->output());
        QCOMPARE(server->globalConfig()->singleOutputId(), out1->getOutputId());
        QVERIFY(out1->output()->isEnabled());
        QVERIFY(!out2->output()->isEnabled());
        QVERIFY(layout->outputs().contains(out1->output()));
        QVERIFY(!layout->outputs().contains(out2->output()));
        QCOMPARE(root->primaryOutput(), out1);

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

    // OutputManager only ever reads/writes singleOutputId through its own
    // apply path (an output-management protocol commit that it processes
    // itself); it does not watch DConfig for external edits. A raw DConfig
    // write with no corresponding apply is therefore intentionally not
    // reconciled live (see TASK-390751 design discussion: output state is
    // self write / self read only).
    void singleOutputSelectionIsStoredAndClearedThroughOwnApply()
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
        Output *out2 = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
        QVERIFY(out1 && out1->output() && out2 && out2->output());
        out2->activate();
        if (!layout->outputs().contains(out2->output()))
            layout->autoAdd(out2->output());
        QTRY_VERIFY_WITH_TIMEOUT(out2->output()->isEnabled(), 5s);

        const auto session = server->sessionManager()->globalSession();
        QVERIFY(session && session->outputManager());
        auto *channel = session->findChild<SessionOutputChannel *>();
        auto *protocol = session->outputManager()->protocol();
        QVERIFY(channel && channel->isActive() && protocol);

        // Select out1 as the single output the way a real client does:
        // disable the other output and finish an apply through the
        // output-management path, so OutputManager itself (self write)
        // persists the resulting single-output id.
        out2->deactivate();
        if (layout->outputs().contains(out2->output()))
            layout->remove(out2->output());
        wlr_output_configuration_v1 *selectConfig = wlr_output_configuration_v1_create();
        QVERIFY(selectConfig);
        channel->configure(protocol, selectConfig, false);
        wlr_output_configuration_v1_destroy(selectConfig);
        QTRY_VERIFY_WITH_TIMEOUT(server->globalConfig()->singleOutputId() == out1->getOutputId(), 5s);
        QVERIFY(!out2->output()->isEnabled());

        // Simulate output-management leaving single-output mode: enable the
        // other output, then finish an apply through the output-management
        // path so OutputManager itself stores the new single-output state.
        out2->activate();
        if (!layout->outputs().contains(out2->output()))
            layout->autoAdd(out2->output());
        QTRY_VERIFY_WITH_TIMEOUT(out2->output()->isEnabled(), 5s);
        wlr_output_configuration_v1 *clearConfig = wlr_output_configuration_v1_create();
        QVERIFY(clearConfig);
        channel->configure(protocol, clearConfig, false);
        wlr_output_configuration_v1_destroy(clearConfig);
        QTRY_VERIFY_WITH_TIMEOUT(server->globalConfig()->singleOutputId().isEmpty(), 5s);

        // By design, a raw external DConfig write (no corresponding apply)
        // must NOT be reconciled live. A signal spy (rather than only checking
        // the final state after a fixed wait) also catches a transient
        // disable-then-re-enable within the window, not just the end state.
        QSignalSpy out2EnabledSpy(out2->output(), &WOutput::enabledChanged);
        server->globalConfig()->setSingleOutputId(out1->getOutputId());
        QTest::qWait(200);
        QCOMPARE(out2EnabledSpy.count(), 0);
        QVERIFY(out2->output()->isEnabled());
    }

    void selectingMirrorAsSingleOutputDoesNotAddOtherMirrorsToLayout()
    {
        auto *server = WaylandServer::instance();
        auto *outputManager = server ? server->outputHardware() : nullptr;
        auto *root = server ? server->rootSurfaceContainer() : nullptr;
        auto *layout = root ? root->outputLayout() : nullptr;
        auto *configManager = DConfigManager::instance();
        auto *groupManager = server
            ? find_server_interface<OutputGroupManagerInterfaceV1>(server)
            : nullptr;
        QVERIFY(server && outputManager && root && layout && configManager && groupManager);

        for (const auto &group : groupManager->effectiveGroups())
            QVERIFY(groupManager->dissolveGroup(group.name));
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        server->globalConfig()->setSingleOutputId(QString());
        flushConfig(server->globalConfig());
        QTRY_VERIFY_WITH_TIMEOUT(layout->outputs().size() == 2, 5s);

        const QString out3Id = QStringLiteral("StartupMirrorSingleSN-MS3");
        auto *cfg3 = configManager->outputConfig(out3Id);
        QVERIFY(waitForConfigReady(cfg3));
        const QString out3Uuid = QStringLiteral("00000000-0000-0000-0000-000000000105");
        cfg3->setUuid(out3Uuid);
        WOutput *wout3 = addHeadlessOutputWithIdentity("StartupMirrorSingle", "SN-MS3");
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

        const QString groupName = groupManager->createGroup(
            out3Uuid,
            { QString::fromLatin1(kUuid1), QString::fromLatin1(kUuid2) });
        QVERIFY(!groupName.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);

        Output *source = outputManager->findOutputByUuid(out3Uuid);
        Output *selectedMirror = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        Output *otherMirror = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
        QVERIFY(source && source->isSource() && source->output());
        QVERIFY(selectedMirror && !selectedMirror->isSource() && selectedMirror->output());
        QVERIFY(otherMirror && !otherMirror->isSource() && otherMirror->output());

        WOutput *selectedWOutput = selectedMirror->output();
        WOutput *otherWOutput = otherMirror->output();
        QVERIFY(selectedWOutput->isEnabled());
        QVERIFY(otherWOutput->isEnabled());
        QVERIFY(layout->outputs().contains(source->output()));
        QVERIFY(!layout->outputs().contains(otherWOutput));

        const auto session = server->sessionManager()->globalSession();
        QVERIFY(session && session->outputManager());
        auto *channel = session->findChild<SessionOutputChannel *>();
        auto *protocol = session->outputManager()->protocol();
        QVERIFY(channel && channel->isActive() && protocol);

        QList<WOutput *> addedToLayout;
        const auto layoutAdded = QObject::connect(
            layout,
            &WOutputLayout::outputAdded,
            this,
            [&addedToLayout](WOutput *output) { addedToLayout.append(output); });
        const auto disconnectLayoutAdded =
            qScopeGuard([layoutAdded] { QObject::disconnect(layoutAdded); });

        // Select the mirror the way a real client does: disable the other
        // mirror AND the group's source, then finish an apply through the
        // output-management path. OutputManager only promotes a mirror into
        // a normal, laid-out output once no available source is left for its
        // group (storeSingleOutputConfig/applyOutputGroups self write) --
        // leaving the source enabled would keep the selected head a mirror
        // outside the layout. A raw external DConfig write with no
        // corresponding apply is intentionally not reconciled live
        // (TASK-390751). isOutputAvailable()/storeSingleOutputConfig() key off
        // isActive(), not the raw wlr enabled flag, so disabling through
        // deactivate() (not a bare wlr_output_commit_state) is what actually
        // drops availability for the group.
        otherMirror->deactivate();
        source->deactivate();
        if (layout->outputs().contains(otherWOutput))
            layout->remove(otherWOutput);
        if (layout->outputs().contains(source->output()))
            layout->remove(source->output());
        wlr_output_configuration_v1 *selectConfig = wlr_output_configuration_v1_create();
        QVERIFY(selectConfig);
        channel->configure(protocol, selectConfig, false);
        wlr_output_configuration_v1_destroy(selectConfig);

        QTRY_VERIFY_WITH_TIMEOUT(layout->outputs().contains(selectedWOutput), 5s);
        QTRY_VERIFY_WITH_TIMEOUT(!otherWOutput->isEnabled(), 5s);
        QVERIFY(!layout->outputs().contains(otherWOutput));
        QVERIFY(!source->output()->isEnabled());
        QVERIFY(!layout->outputs().contains(source->output()));
        QVERIFY2(!addedToLayout.contains(otherWOutput),
                 "non-selected mirror was transiently added to the output layout");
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
        out2->activate();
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
        QVERIFY2(added->isActive(), "saved-config restore must mark the output active");
    }

    // DPMS is a power operation, not a topology one: switching the panel off must
    // leave the output in the layout, in the output model, as the primary output
    // and in the published configuration, and switching it back on must not move
    // any of them either.
    void dpmsOffKeepsOutputInDesktop()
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

        Output *output = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        QVERIFY(output && output->output());
        QVERIFY(output->isActive() && output->isEnabled());
        root->setPrimaryOutput(output);
        QCOMPARE(root->primaryOutput(), output);

        QSignalSpy activeSpy(output, &Output::activeChanged);
        QSignalSpy configurationSpy(outputManager, &OutputManager::configurationChanged);

        // The primitive zwlr_output_power_v1 set_mode uses for MODE_OFF.
        QVERIFY(output->setPoweredOn(false));

        QVERIFY2(output->isActive(), "DPMS must not take the output out of the desktop");
        QVERIFY2(!output->isEnabled(), "DPMS must switch the panel off");
        QVERIFY(layout->outputs().contains(output->output()));
        QVERIFY(root->outputs().contains(output));
        QCOMPARE(root->primaryOutput(), output);
        QCOMPARE(activeSpy.count(), 0);
        QCOMPARE(configurationSpy.count(), 0);

        // Waking must not move the desktop either: the output never left it, so
        // nothing may be published. The headless backend clears
        // wlr_output::current_mode on disable and the wake path refuses to commit
        // an enable without a mode, so the panel stays off here and only the
        // desktop side is asserted.
        outputManager->wakePoweredOffOutputs();

        QVERIFY(output->isActive());
        QVERIFY(layout->outputs().contains(output->output()));
        QCOMPARE(root->primaryOutput(), output);
        QCOMPARE(activeSpy.count(), 0);
        QCOMPARE(configurationSpy.count(), 0);
    }

    // A sleeping output has no business being woken by an unrelated hotplug, which
    // is what the desktop-state readers used to cause: they took "panel off" for
    // "output gone" and re-enabled whatever they found inactive.
    void dpmsOffThenHotplugDoesNotWake()
    {
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *groupManager = find_server_interface<OutputGroupManagerInterfaceV1>(server);
        QVERIFY(server && outputManager && root && groupManager);

        for (const auto &group : groupManager->effectiveGroups())
            QVERIFY(groupManager->dissolveGroup(group.name));
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);

        Output *asleep = outputManager->findOutputByUuid(QString::fromLatin1(kUuid1));
        QVERIFY(asleep && asleep->output());
        QVERIFY(asleep->setPoweredOn(false));
        QVERIFY(asleep->isActive() && !asleep->isEnabled());

        const int beforeOutputs = outputManager->outputs().size();
        WOutput *wout = addHeadlessOutputWithIdentity("StartupAsleep", "SN-A1");
        QVERIFY(wout);
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->outputs().size(), beforeOutputs + 1, 10s);

        Output *added = outputManager->outputFor(wout);
        QVERIFY(added && added->isActive());
        QVERIFY2(!asleep->isEnabled(), "hotplug must not wake a sleeping output");
        QVERIFY2(asleep->isActive(), "hotplug must not take a sleeping output out of the desktop");
    }

    // Leaving copy mode rebuilds the mirror into a normal output: the panel goes off
    // while deactivate() detaches the hardware layers and comes back up with
    // activate(), so a mirror that was only asleep ends up awake as a plain desktop
    // output instead of staying dark behind the user's back.
    void copyModeExitWakesAsleepOutput()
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

        const QString groupName = groupManager->createGroup(QString::fromLatin1(kUuid1),
                                                            { QString::fromLatin1(kUuid2) });
        QVERIFY(!groupName.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);

        Output *mirror = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
        QVERIFY(mirror && !mirror->isSource());
        QVERIFY(mirror->setPoweredOn(false));
        QVERIFY(mirror->isActive() && !mirror->isEnabled());

        QVERIFY(groupManager->dissolveGroup(groupName));
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);

        Output *restored = outputManager->findOutputByUuid(QString::fromLatin1(kUuid2));
        QVERIFY(restored && restored->isSource() && restored->output());
        QVERIFY2(restored->isActive(), "leaving copy mode must keep the output in the desktop");
        QVERIFY2(restored->isEnabled(), "leaving copy mode brings the output back up awake");
        QVERIFY(layout->outputs().contains(restored->output()));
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
        out4->deactivate();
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
        out4->activate();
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

    void lidCloseDisablesBuiltInWithoutStealingReopenPrimary()
    {
        QVERIFY(resetToExtensionTopology());
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root->outputLayout();
        QVERIFY(outputManager && root && layout);

        Output *builtin = addBuiltInOutput("eDP-1");
        QVERIFY(builtin && builtin->output());
        const QString builtinId = builtin->getOutputId();
        QCOMPARE(builtinId, QStringLiteral("eDP-1"));
        QTRY_VERIFY_WITH_TIMEOUT(builtin->isActive() && builtin->output()->isEnabled(), 5s);
        QVERIFY(layout->outputs().contains(builtin->output()));

        outputManager->setPrimaryOutput(builtin, true);
        QTRY_COMPARE_WITH_TIMEOUT(server->globalConfig()->primaryOutputId(), builtinId, 5s);
        QCOMPARE(root->primaryOutput(), builtin);

        TestLidSwitch lid(server->backend());
        lid.setLidClosed(true);

        QTRY_VERIFY_WITH_TIMEOUT(!builtin->isActive(), 5s);
        QVERIFY(!builtin->output()->isEnabled());
        QVERIFY(!layout->outputs().contains(builtin->output()));
        QVERIFY(outputManager->outputs().contains(builtin));
        QVERIFY(root->outputs().contains(builtin));

        Output *externalPrimary = root->primaryOutput();
        QVERIFY(externalPrimary && externalPrimary != builtin && externalPrimary->isActive());
        const QString externalPrimaryId = externalPrimary->getOutputId();
        QVERIFY(externalPrimaryId == QStringLiteral("HEADLESS-1")
                || externalPrimaryId == QStringLiteral("HEADLESS-2"));

        lid.setLidClosed(false);

        QTRY_VERIFY_WITH_TIMEOUT(builtin->isActive() && builtin->output()->isEnabled(), 5s);
        QVERIFY(layout->outputs().contains(builtin->output()));
        QCOMPARE(root->primaryOutput(), externalPrimary);
        QCOMPARE(server->globalConfig()->primaryOutputId(), builtinId);
    }

    void lidClosedOutputManagementCannotEnableBuiltIn()
    {
        QVERIFY(resetToExtensionTopology());
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root->outputLayout();
        QVERIFY(outputManager && root && layout);

        Output *builtin = addBuiltInOutput("eDP-2");
        QVERIFY(builtin && builtin->output());
        QTRY_VERIFY_WITH_TIMEOUT(builtin->isActive(), 5s);

        const auto session = server->sessionManager()->globalSession();
        QVERIFY(session && session->outputManager());
        auto *channel = session->findChild<SessionOutputChannel *>();
        auto *protocol = session->outputManager()->protocol();
        QVERIFY(channel && channel->isActive() && protocol && protocol->handle());

        TestLidSwitch lid(server->backend());
        lid.setLidClosed(true);
        QTRY_VERIFY_WITH_TIMEOUT(!builtin->isActive(), 5s);

        wlr_output_configuration_v1 *config = wlr_output_configuration_v1_create();
        QVERIFY(config);
        auto *head = wlr_output_configuration_head_v1_create(
            config, builtin->output()->handle());
        QVERIFY(head);
        head->state.enabled = true;

        bool requested = false;
        const auto requestConnection = QObject::connect(
            protocol, &WOutputManagerV1::requestTestOrApply, this,
            [&requested] { requested = true; });
        wl_signal_emit_mutable(&protocol->handle()->events.apply, config);
        QObject::disconnect(requestConnection);

        QVERIFY(requested);
        QVERIFY(!builtin->isActive());
        QVERIFY(!builtin->output()->isEnabled());
        QVERIFY(!layout->outputs().contains(builtin->output()));
        QVERIFY(server->globalConfig()->singleOutputId().isEmpty());
    }

    void lidClosedHotpluggedBuiltInStaysDisabled()
    {
        QVERIFY(resetToExtensionTopology());
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root->outputLayout();
        QVERIFY(outputManager && root && layout);

        Output *primaryBefore = root->primaryOutput();
        QVERIFY(primaryBefore && primaryBefore->isActive());

        TestLidSwitch lid(server->backend());
        lid.setLidClosed(true);
        QCOMPARE(root->primaryOutput(), primaryBefore);

        Output *builtin = addBuiltInOutput("eDP-3");
        QVERIFY(builtin && builtin->output());
        QVERIFY(outputManager->outputs().contains(builtin));
        QVERIFY(root->outputs().contains(builtin));
        QVERIFY(!builtin->isActive());
        QVERIFY(!builtin->output()->isEnabled());
        QVERIFY(!layout->outputs().contains(builtin->output()));
        QCOMPARE(root->primaryOutput(), primaryBefore);

        lid.setLidClosed(false);
        QTRY_VERIFY_WITH_TIMEOUT(builtin->isActive() && builtin->output()->isEnabled(), 5s);
        QVERIFY(layout->outputs().contains(builtin->output()));
        QCOMPARE(root->primaryOutput(), primaryBefore);
    }

    void lidCloseTemporarilyUsesExternalForSingleOutputBuiltIn()
    {
        QVERIFY(resetToExtensionTopology());
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root->outputLayout();
        QVERIFY(outputManager && root && layout);

        Output *builtin = addBuiltInOutput("eDP-4");
        QVERIFY(builtin && builtin->output());
        QTRY_VERIFY_WITH_TIMEOUT(builtin->isActive(), 5s);
        const QString builtinId = builtin->getOutputId();

        Output *headless1 = findOutputById(QStringLiteral("HEADLESS-1"));
        Output *headless2 = findOutputById(QStringLiteral("HEADLESS-2"));
        QVERIFY(headless1 && headless1->output() && headless2 && headless2->output());

        outputManager->setPrimaryOutput(builtin, true);
        QTRY_COMPARE_WITH_TIMEOUT(server->globalConfig()->primaryOutputId(), builtinId, 5s);
        headless1->deactivate();
        headless2->deactivate();
        if (layout->outputs().contains(headless1->output()))
            layout->remove(headless1->output());
        if (layout->outputs().contains(headless2->output()))
            layout->remove(headless2->output());

        const auto session = server->sessionManager()->globalSession();
        QVERIFY(session && session->outputManager());
        auto *channel = session->findChild<SessionOutputChannel *>();
        auto *protocol = session->outputManager()->protocol();
        QVERIFY(channel && channel->isActive() && protocol);

        wlr_output_configuration_v1 *singleConfig = wlr_output_configuration_v1_create();
        QVERIFY(singleConfig);
        channel->configure(protocol, singleConfig, false);
        wlr_output_configuration_v1_destroy(singleConfig);
        QTRY_COMPARE_WITH_TIMEOUT(server->globalConfig()->singleOutputId(), builtinId, 5s);
        QCOMPARE(root->primaryOutput(), builtin);

        TestLidSwitch lid(server->backend());
        lid.setLidClosed(true);

        QTRY_VERIFY_WITH_TIMEOUT(!builtin->isActive(), 5s);
        QCOMPARE(server->globalConfig()->singleOutputId(), builtinId);
        QTRY_VERIFY_WITH_TIMEOUT(headless1->isActive() && headless1->output()->isEnabled(), 5s);
        QVERIFY(layout->outputs().contains(headless1->output()));
        QCOMPARE(root->primaryOutput(), headless1);
        QVERIFY(!headless2->isActive());
        QVERIFY(!layout->outputs().contains(headless2->output()));

        lid.setLidClosed(false);

        QTRY_VERIFY_WITH_TIMEOUT(builtin->isActive() && builtin->output()->isEnabled(), 5s);
        QVERIFY(layout->outputs().contains(builtin->output()));
        QCOMPARE(root->primaryOutput(), builtin);
        QCOMPARE(server->globalConfig()->singleOutputId(), builtinId);
        QTRY_VERIFY_WITH_TIMEOUT(!headless1->isActive(), 5s);
        QVERIFY(!layout->outputs().contains(headless1->output()));
        QVERIFY(!headless2->isActive());
    }

    void nonLidSwitchDoesNotChangeOutputTopology()
    {
        QVERIFY(resetToExtensionTopology());
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root->outputLayout();
        QVERIFY(outputManager && root && layout);

        const auto outputsBefore = outputManager->outputs();
        const auto layoutBefore = layout->outputs();
        Output *primaryBefore = root->primaryOutput();
        QVERIFY(primaryBefore);

        TestLidSwitch switches(server->backend());
        for (const auto type : { WLR_SWITCH_TYPE_TABLET_MODE,
                                 WLR_SWITCH_TYPE_KEYPAD_SLIDE }) {
            switches.emitToggle(type, WLR_SWITCH_STATE_OFF);
            QVERIFY(outputManager->outputs() == outputsBefore);
            QVERIFY(layout->outputs() == layoutBefore);
            QCOMPARE(root->primaryOutput(), primaryBefore);
        }
    }

    void namedNonDrmOutputIsNotTreatedAsBuiltIn()
    {
        QVERIFY(resetToExtensionTopology());
        auto *server = WaylandServer::instance();
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root->outputLayout();
        QVERIFY(outputManager && root && layout);

        Output *named = addNamedOutput("eDP-5", false);
        QVERIFY(named && named->output());
        QTRY_VERIFY_WITH_TIMEOUT(named->isActive() && named->output()->isEnabled(), 5s);
        QVERIFY(layout->outputs().contains(named->output()));

        outputManager->setPrimaryOutput(named, true);
        QTRY_COMPARE_WITH_TIMEOUT(server->globalConfig()->primaryOutputId(),
                                  named->getOutputId(), 5s);
        QCOMPARE(root->primaryOutput(), named);

        const auto layoutBefore = layout->outputs();
        TestLidSwitch lid(server->backend());
        lid.setLidClosed(true);

        QVERIFY(named->isActive());
        QVERIFY(named->output()->isEnabled());
        QCOMPARE(layout->outputs(), layoutBefore);
        QCOMPARE(root->primaryOutput(), named);
    }

private:
    WOutput *addHeadlessOutputWithIdentity(const QByteArray &model,
                                           const QByteArray &serial,
                                           int width = 1920,
                                           int height = 1080,
                                           const QByteArray &name = QByteArray(),
                                           bool emulateDrm = false)
    {
        auto *server = WaylandServer::instance();
        g_nextIdentity.model = model;
        g_nextIdentity.serial = serial;
        g_nextIdentity.name = name;
        g_nextIdentity.emulateDrm = emulateDrm;
        WOutput *wout = add_headless_output(server->backend(), false, width, height);
        g_nextIdentity.model.clear();
        g_nextIdentity.serial.clear();
        g_nextIdentity.name.clear();
        g_nextIdentity.emulateDrm = false;
        if (wout)
            m_extraWOutputs.append(wout);
        return wout;
    }

    bool resetToExtensionTopology()
    {
        auto *server = WaylandServer::instance();
        if (!server)
            return false;
        auto *outputManager = server->outputHardware();
        auto *root = server->rootSurfaceContainer();
        auto *layout = root ? root->outputLayout() : nullptr;
        auto *groupManager = find_server_interface<OutputGroupManagerInterfaceV1>(server);
        if (!outputManager || !root || !layout || !groupManager)
            return false;

        for (const auto &group : groupManager->effectiveGroups())
            groupManager->dissolveGroup(group.name);
        if (!QTest::qWaitFor([outputManager] {
                return outputManager->mode() == OutputManager::Mode::Extension;
            }, 5000))
            return false;

        server->globalConfig()->setSingleOutputId(QString());
        server->globalConfig()->setPrimaryOutputId(QString());
        flushConfig(server->globalConfig());

        for (Output *output : outputManager->outputs()) {
            if (!output || !output->output())
                continue;
            if (!output->output()->isEnabled())
                output->activate();
            if (!layout->outputs().contains(output->output()))
                layout->autoAdd(output->output());
        }
        if (!root->primaryOutput()) {
            for (Output *output : outputManager->outputs()) {
                if (output && output->isSource() && output->isActive()) {
                    outputManager->setPrimaryOutput(output);
                    break;
                }
            }
        }
        return QTest::qWaitFor([outputManager, layout] {
            return outputManager->outputs().size() == 2 && layout->outputs().size() == 2;
        }, 5000);
    }

    Output *addNamedOutput(const QByteArray &name, bool emulateDrm)
    {
        auto *server = WaylandServer::instance();
        auto *outputManager = server ? server->outputHardware() : nullptr;
        if (!outputManager)
            return nullptr;
        WOutput *wout = addHeadlessOutputWithIdentity(
            QByteArray(), QByteArray(), 1920, 1080, name, emulateDrm);
        if (!wout)
            return nullptr;
        if (!QTest::qWaitFor([outputManager] {
                return outputManager->outputs().size() == 3;
            }, 10000))
            return nullptr;
        return outputManager->outputFor(wout);
    }

    Output *addBuiltInOutput(const QByteArray &name)
    {
        return addNamedOutput(name, true);
    }

    Output *findOutputById(const QString &id) const
    {
        auto *server = WaylandServer::instance();
        auto *outputManager = server ? server->outputHardware() : nullptr;
        if (!outputManager)
            return nullptr;
        for (auto *output : outputManager->outputs()) {
            if (output && output->getOutputId() == id)
                return output;
        }
        return nullptr;
    }

    QList<QPointer<WOutput>> m_extraWOutputs;
};

int main(int argc, char *argv[])
{
    qputenv("QML_DISABLE_DISK_CACHE", "1");
    qputenv("TREELAND_DISABLE_WALLPAPER", "1");
    TestEnvironment::quietLogging();

    TestDConfigService dconfigService;
    const auto stopDConfig = qScopeGuard([&dconfigService] { dconfigService.stop(); });
    auto *application = TestEnvironment::startServices(argc, argv, dconfigService);
    if (!application)
        return 1;
    if (!TestEnvironment::registerServices())
        return 1;

    DConfigManager dConfigManager(application);

    auto *globalConfig = dConfigManager.globalConfig();
    auto *cfg1 = dConfigManager.outputConfig(QStringLiteral("HEADLESS-1"));
    auto *cfg2 = dConfigManager.outputConfig(QStringLiteral("HEADLESS-2"));
    if (!waitForConfigReady(globalConfig) || !waitForConfigReady(cfg1)
        || !waitForConfigReady(cfg2)) {
        TestEnvironment::reportSetupFailure("the output DConfig objects did not become ready");
        return 1;
    }

    cfg1->setUuid(QString::fromLatin1(kUuid1));
    cfg2->setUuid(QString::fromLatin1(kUuid2));

    if (singleOutputStartupSeeded()) {
        // Single-output mode as a startup input: no group, HEADLESS-1
        // selected, HEADLESS-2 disabled by the initial output scan (see
        // singleOutputStartupSeeded() and
        // hotplugNonSelectedSingleOutputStaysDisabled()).
        globalConfig->setSingleOutputId(QStringLiteral("HEADLESS-1"));
    } else {
        globalConfig->setOutputGroups(QString::fromLatin1(kStartupGroupName));
        cfg1->setGroupName(QString::fromLatin1(kStartupGroupName));
        cfg1->setJoinTime(1000);
        cfg1->setLastSetSourceTime(2000);

        cfg2->setGroupName(QString::fromLatin1(kStartupGroupName));
        cfg2->setJoinTime(1500);
        cfg2->setLastSetSourceTime(0);
    }

    Treeland::Treeland treeland;

    if (!TestEnvironment::waitForWaylandServer())
        return 1;

    OutputStartupTest test;
    const int result = QTest::qExec(&test, argc, argv);
    dconfigService.stop();
    std::fflush(nullptr);
    std::_Exit(result);
}

#include "main.moc"
