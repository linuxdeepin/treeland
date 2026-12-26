// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "core/rootsurfacecontainer.h"
#include "core/treeland.h"
#include "core/waylandserver.h"
#include "dconfig/dconfigmanager.h"
#include "output/output.h"
#include "output/outputmanager.h"
#include "outputconfig.hpp"
#include "test-dconfig-service.h"
#include "test-environment.h"

#include <wbackend.h>
#include <woutput.h>
#include <woutputlayout.h>
#include <wlr_all.h>

extern "C" {
#include <wlr/interfaces/wlr_output.h>
}

#include <QHash>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QtTest>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

using namespace std::chrono_literals;

namespace {

struct Mode
{
    int width;
    int height;
    int refresh;
    bool operator==(const Mode &) const = default;
};

// What an Apple Silicon laptop panel offers with the rows beside the camera
// left out and with them in use, reduced to a few modes.
constexpr Mode kHidden { 3456, 2160, 120000 };
constexpr Mode kHidden60 { 3456, 2160, 60000 };
constexpr Mode kShown { 3456, 2234, 120000 };
constexpr Mode kShown60 { 3456, 2234, 60000 };
constexpr Mode kShared { 1920, 1080, 60000 };

// The headless backend only knows custom modes. This puts a mode list on its
// outputs and changes it the way the DRM backend does: a mode keeps its
// address for the lifetime of the output, also while it is not on the list,
// and request_state carries the preferred mode.
wlr_output_impl g_impl;
const wlr_output_impl *g_headlessImpl = nullptr;
// The size of the frame that came with the last change of the mode
QHash<wlr_output *, QSize> g_firstFrames;
// While set, commits that change the mode fail
bool g_refuseModes = false;
int g_refusedModes = 0;

template<typename Function>
bool withHeadlessImpl(wlr_output *output, const wlr_output_state *state, Function function)
{
    wlr_output_state copy = *state;
    if ((copy.committed & WLR_OUTPUT_STATE_MODE)
        && copy.mode_type == WLR_OUTPUT_STATE_MODE_FIXED) {
        copy.mode_type = WLR_OUTPUT_STATE_MODE_CUSTOM;
        copy.custom_mode.width = state->mode->width;
        copy.custom_mode.height = state->mode->height;
        copy.custom_mode.refresh = state->mode->refresh;
    }
    output->impl = g_headlessImpl;
    const bool ok = function(output, &copy);
    output->impl = &g_impl;
    return ok;
}

class ModeListOutput
{
public:
    void setModes(const QList<Mode> &modes)
    {
        wlr_output_mode *mode = nullptr;
        wlr_output_mode *next = nullptr;
        wl_list_for_each_safe(mode, next, &m_handle->modes, link)
            wl_list_remove(&mode->link);
        wl_list_init(&m_handle->modes);
        for (const Mode &values : modes) {
            auto *entry = find(values);
            entry->preferred = values == modes.first();
            wl_list_insert(m_handle->modes.prev, &entry->link);
        }
    }

    void changeModes(const QList<Mode> &modes)
    {
        setModes(modes);
        wlr_output_state state;
        wlr_output_state_init(&state);
        wlr_output_state_set_mode(&state, wlr_output_preferred_mode(m_handle));
        wlr_output_send_request_state(m_handle, &state);
        wlr_output_state_finish(&state);
    }

    bool useMode(const Mode &mode)
    {
        wlr_output_state state;
        wlr_output_state_init(&state);
        wlr_output_state_set_mode(&state, find(mode));
        const bool ok = wlr_output_commit_state(m_handle, &state);
        wlr_output_state_finish(&state);
        return ok;
    }

    Mode mode() const
    {
        const auto *current = m_handle->current_mode;
        return current ? Mode { current->width, current->height, current->refresh } : Mode {};
    }

    void add(WBackend *backend, const char *model, const QList<Mode> &modes)
    {
        wlr_backend *headless = nullptr;
        wlr_multi_for_each_backend(
            backend->handle(),
            [](wlr_backend *sub, void *data) {
                if (wlr_backend_is_headless(sub))
                    *static_cast<wlr_backend **>(data) = sub;
            },
            &headless);
        QVERIFY(headless);

        // Ahead of the multi backend, so that Treeland sees the complete output
        m_model = model;
        m_initialModes = modes;
        m_newOutput.notify = [](wl_listener *listener, void *data) {
            ModeListOutput *self = wl_container_of(listener, self, m_newOutput);
            self->prepare(static_cast<wlr_output *>(data));
        };
        wl_list_insert(&headless->events.new_output.listener_list, &m_newOutput.link);
        wlr_headless_add_output(headless, 1280, 720);
        wl_list_remove(&m_newOutput.link);
        QVERIFY(m_handle);

        auto *manager = WaylandServer::instance()->outputHardware();
        QTRY_VERIFY_WITH_TIMEOUT(output() && manager->outputFor(output()), 10s);
        m_output = manager->outputFor(output());
        QTRY_VERIFY_WITH_TIMEOUT(m_output->isActive() && m_output->isEnabled(), 10s);
        QTRY_VERIFY_WITH_TIMEOUT(configurationReady(m_output->config()), 10s);
    }

    WOutput *output() const { return WOutput::fromHandle(m_handle); }
    Output *operator->() const { return m_output; }
    wlr_output *handle() const { return m_handle; }

private:
    void prepare(wlr_output *handle)
    {
        m_handle = handle;
        std::free(handle->model);
        handle->model = strdup(m_model);
        std::free(handle->serial);
        handle->serial = strdup("1");
        if (!g_headlessImpl) {
            g_headlessImpl = handle->impl;
            g_impl = *g_headlessImpl;
            g_impl.test = [](wlr_output *output, const wlr_output_state *state) {
                return withHeadlessImpl(output, state, g_headlessImpl->test);
            };
            g_impl.commit = [](wlr_output *output, const wlr_output_state *state) {
                if ((state->committed & WLR_OUTPUT_STATE_MODE) && g_refuseModes) {
                    ++g_refusedModes;
                    return false;
                }
                if (state->committed & WLR_OUTPUT_STATE_MODE) {
                    const bool frame = state->committed & WLR_OUTPUT_STATE_BUFFER;
                    g_firstFrames[output] =
                        frame ? QSize(state->buffer->width, state->buffer->height) : QSize();
                }
                return withHeadlessImpl(output, state, g_headlessImpl->commit);
            };
            g_impl.destroy = [](wlr_output *output) {
                output->impl = g_headlessImpl;
                g_headlessImpl->destroy(output);
            };
        }
        handle->impl = &g_impl;
        setModes(m_initialModes);
    }

    wlr_output_mode *find(const Mode &values)
    {
        for (auto &entry : m_modes) {
            if (Mode { entry->width, entry->height, entry->refresh } == values)
                return entry.get();
        }
        auto entry = std::make_unique<wlr_output_mode>();
        entry->width = values.width;
        entry->height = values.height;
        entry->refresh = values.refresh;
        m_modes.push_back(std::move(entry));
        return m_modes.back().get();
    }

    wl_listener m_newOutput {};
    const char *m_model = nullptr;
    QList<Mode> m_initialModes;
    std::vector<std::unique_ptr<wlr_output_mode>> m_modes;
    wlr_output *m_handle = nullptr;
    Output *m_output = nullptr;
};

} // namespace

class OutputModeListTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        auto *server = WaylandServer::instance();
        m_manager = server->outputHardware();
        m_layout = server->rootSurfaceContainer()->outputLayout();
        QTRY_VERIFY_WITH_TIMEOUT(m_manager->initialOutputScanFinished()
                                     && m_manager->outputs().size() == 1,
                                 20s);
        m_panel.add(server->backend(), "Panel", { kHidden, kHidden60, kShared });
        m_monitor.add(server->backend(), "Monitor", { kShared });
    }

    // Every case starts with the panel in its default mode, the monitor right
    // of it and nothing in flight.
    void init()
    {
        if (!m_panel->isEnabled())
            m_manager->wakePoweredOffOutputs();
        m_panel.changeModes({ kHidden, kHidden60, kShared });
        settle();
        QVERIFY(m_panel.useMode(kHidden));
        QTRY_COMPARE_WITH_TIMEOUT(m_panel->geometry().size(), logicalSize(kHidden), 5s);
        m_layout->move(m_panel.output(), { 0, 0 });
        m_layout->move(m_monitor.output(), { 4000, 0 });
        settle();
        QCOMPARE(m_panel.mode(), kHidden);
        QCOMPARE(m_monitor.mode(), kShared);
    }

    void defaultModeFollowsTheList()
    {
        QSignalSpy monitorSpy(m_monitor.output(), &WOutput::modeChanged);

        m_panel.changeModes({ kShown, kShown60, kShared });
        QTRY_COMPARE_WITH_TIMEOUT(m_panel.mode(), kShown, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(m_panel->geometry().size(), logicalSize(kShown), 5s);
        // No frame of the old size is shown in the new mode
        QCOMPARE(g_firstFrames.value(m_panel.handle()), QSize(kShown.width, kShown.height));

        m_panel.changeModes({ kHidden, kHidden60, kShared });
        QTRY_COMPARE_WITH_TIMEOUT(m_panel.mode(), kHidden, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(m_panel->geometry().size(), logicalSize(kHidden), 5s);

        settle();
        QCOMPARE(monitorSpy.count(), 0);
        QCOMPARE(m_monitor.output()->position(), QPoint(4000, 0));
    }

    void chosenModeIsKeptWhileOffered()
    {
        QVERIFY(m_panel.useMode(kShared));
        settle();

        QSignalSpy spy(m_panel.output(), &WOutput::modeChanged);
        QSignalSpy published(m_manager, &OutputManager::configurationChanged);
        m_panel.changeModes({ kShown, kShown60, kShared });
        settle();
        QCOMPARE(spy.count(), 0);
        QCOMPARE(m_panel.mode(), kShared);
        // Clients still have to hear about the new list
        QVERIFY(published.count() > 0);
    }

    void chosenModeIsReplacedByTheClosestOne()
    {
        QVERIFY(m_panel.useMode(kHidden60));
        settle();

        m_panel.changeModes({ kShown, kShown60, kShared });
        QTRY_COMPARE_WITH_TIMEOUT(m_panel.mode(), kShown60, 5s);
        settle();
        QCOMPARE(m_panel.mode(), kShown60);
    }

    void outputsBelowKeepTheirDistance()
    {
        const int hidden = qRound(logicalSize(kHidden).height());
        const int shown = qRound(logicalSize(kShown).height());
        m_layout->move(m_monitor.output(), { 0, hidden });
        settle();

        m_panel.changeModes({ kShown, kShown60, kShared });
        QTRY_COMPARE_WITH_TIMEOUT(m_monitor.output()->position(), QPoint(0, shown), 5s);
        QCOMPARE(m_panel.output()->position(), QPoint(0, 0));

        m_panel.changeModes({ kHidden, kHidden60, kShared });
        QTRY_COMPARE_WITH_TIMEOUT(m_monitor.output()->position(), QPoint(0, hidden), 5s);
    }

    void poweredOffOutputChangesWhenItWakesUp()
    {
        QVERIFY(m_panel->setPoweredOn(false));
        m_panel.changeModes({ kShown, kShown60, kShared });
        settle();
        QVERIFY(!m_panel->isEnabled());
        QCOMPARE(m_panel.mode(), kHidden);

        m_manager->wakePoweredOffOutputs();
        QVERIFY(m_panel->isEnabled());
        QCOMPARE(m_panel.mode(), kShown);
        QTRY_COMPARE_WITH_TIMEOUT(m_panel->geometry().size(), logicalSize(kShown), 5s);
    }

    void refusedModeIsTriedAgain()
    {
        g_refusedModes = 0;
        g_refuseModes = true;
        const auto allow = qScopeGuard([] { g_refuseModes = false; });
        m_panel.changeModes({ kShown, kShown60, kShared });
        QTRY_VERIFY_WITH_TIMEOUT(g_refusedModes > 0, 5s);
        settle();
        QCOMPARE(m_panel.mode(), kHidden);
        QCOMPARE(m_panel->geometry().size(), logicalSize(kHidden));
        QVERIFY2(g_refusedModes < 5, qPrintable(QString::number(g_refusedModes)));

        g_refuseModes = false;
        Q_EMIT m_manager->configurationChanged();
        QTRY_COMPARE_WITH_TIMEOUT(m_panel.mode(), kShown, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(m_panel->geometry().size(), logicalSize(kShown), 5s);
    }

    // Runs last: from here on the panel has a saved state.
    void savedModeIsUpdated()
    {
        auto *config = m_panel->config();
        QVERIFY(config->widthIsDefaultValue() && config->heightIsDefaultValue());

        config->setWidth(kHidden.width);
        config->setHeight(kHidden.height);
        config->setRefresh(kHidden.refresh);
        config->setScale(m_panel.output()->scale());
        m_panel.changeModes({ kShown, kShown60, kShared });
        QTRY_COMPARE_WITH_TIMEOUT(m_panel.mode(), kShown, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(int(config->height()), kShown.height, 5s);
        QCOMPARE(int(config->width()), kShown.width);
        QCOMPARE(int(config->refresh()), kShown.refresh);
        QCOMPARE(config->scale(), double(m_panel.output()->scale()));
    }

private:
    static void settle() { QTest::qWait(200); }

    QSizeF logicalSize(const Mode &mode) const
    {
        return QSizeF(mode.width, mode.height) / m_panel.output()->scale();
    }

    OutputManager *m_manager = nullptr;
    WOutputLayout *m_layout = nullptr;
    ModeListOutput m_panel;
    ModeListOutput m_monitor;
};

int main(int argc, char *argv[])
{
    qputenv("QML_DISABLE_DISK_CACHE", "1");
    qputenv("TREELAND_DISABLE_WALLPAPER", "1");
    TestEnvironment::quietLogging();

    TestDConfigService dconfigService;
    auto *application = TestEnvironment::startServices(argc, argv, dconfigService);
    if (!application)
        return 1;
    if (!TestEnvironment::registerServices()) {
        dconfigService.stop();
        return 1;
    }

    DConfigManager dConfigManager(application);
    Treeland::Treeland treeland;

    if (!TestEnvironment::waitForWaylandServer()) {
        dconfigService.stop();
        return 1;
    }

    OutputModeListTest test;
    const int result = QTest::qExec(&test, argc, argv);
    dconfigService.stop();
    std::fflush(nullptr);
    std::_Exit(result);
}

#include "main.moc"
