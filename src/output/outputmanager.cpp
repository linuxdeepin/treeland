// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <wscopedvalue.h>
#include "session/sessionmanager.h"
#include "outputmanager.h"

#include "common/treelandlogging.h"
#include "dconfig/dconfigmanager.h"
#include "core/rootsurfacecontainer.h"
#include "core/waylandserver.h"
#include "utils/graphicsplatform.h"
#include "modules/output-group/outputgroupmanagerinterfacev1.h"
#include "output.h"
#include "outputconfig.hpp"
#include "placement/placement.h"
#include "placementtracker.h"
#include "session/session.h"
#include "session/sessionoutputmanager.h"
#include "surface/surfacewrapper.h"
#include "treelandconfig.hpp"
#include "wallpaper/wallpapermanager.h"
#include "workspace/workspace.h"
#include <QCursor>
#include <QPointer>
#include <QQmlEngine>
#include <QScopeGuard>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <WBackend>
#include <winputdevice.h>
#ifndef DISABLE_XWAYLAND
#include <WXWayland>
#endif
#include <wlr_all.h>
#include <woutputhelper.h>
#include <woutputlayout.h>
#include <woutputitem.h>
#include <woutputrenderwindow.h>
#include <woutputviewport.h>
#include <wxdgoutput.h>

#include <rhi/qrhi.h>

namespace {
// TODO: eDP/LVDS/DSI names are a common convention, not a guaranteed
// indicator of a built-in panel. Replace this heuristic with hardware metadata
// when wlroots exposes it.
bool isBuiltInOutput(const QString &name)
{
    return name.startsWith(QLatin1String("eDP"))
        || name.startsWith(QLatin1String("LVDS"))
        || name.startsWith(QLatin1String("DSI"));
}

bool isBuiltInOutput(const WOutput *output)
{
    return output && output->handle()
        && isBuiltInOutput(output->name())
        && wlr_output_is_drm(output->handle());
}

bool isBuiltInOutput(const Output *output)
{
    return output && isBuiltInOutput(output->output());
}

bool hasSavedOutputState(OutputConfig *config)
{
    return config && (!config->widthIsDefaultValue()
                      || !config->heightIsDefaultValue()
                      || !config->refreshIsDefaultValue()
                      || !config->scaleIsDefaultValue()
                      || !config->transformIsDefaultValue()
                      || !config->adaptiveSyncEnabledIsDefaultValue());
}

bool outputMatchesId(Output *output, const QString &outputId)
{
    return output && output->isActive() && output->getOutputId() == outputId;
}

bool currentPrimaryMatchesId(RootSurfaceContainer *rootContainer, const QString &outputId)
{
    return rootContainer && outputMatchesId(rootContainer->primaryOutput(), outputId);
}

wlr_output_mode *closestOutputMode(WAYLIB_SERVER_NAMESPACE::WOutput *output,
                                   int width,
                                   int height,
                                   int refresh)
{
    if (!output || !output->handle()) {
        return nullptr;
    }

    wlr_output_mode *mode = nullptr;
    wlr_output_mode *closestMode = nullptr;
    qint64 closestResolutionDistance = std::numeric_limits<qint64>::max();
    qint64 closestRefreshDistance = std::numeric_limits<qint64>::max();
    wl_list_for_each(mode, &output->handle()->modes, link) {
        const qint64 resolutionDistance = std::abs(static_cast<qint64>(mode->width) - width)
            + std::abs(static_cast<qint64>(mode->height) - height);
        const qint64 refreshDistance = std::abs(static_cast<qint64>(mode->refresh) - refresh);
        if (resolutionDistance < closestResolutionDistance
            || (resolutionDistance == closestResolutionDistance
                && refreshDistance < closestRefreshDistance)) {
            closestMode = mode;
            closestResolutionDistance = resolutionDistance;
            closestRefreshDistance = refreshDistance;
        }
        if (resolutionDistance == 0 && refreshDistance == 0) {
            break;
        }
    }
    return closestMode;
}

void populateOutputState(WAYLIB_SERVER_NAMESPACE::WOutput *native,
                         wlr_output_state *state,
                         int width,
                         int height,
                         int refresh,
                         qlonglong transform,
                         double scale,
                         bool adaptiveSync)
{
    // Restoring an output means bringing it up: during the initial scan or
    // initial config commit, enabling and setting mode/scale together avoids
    // a redundant preferred-mode commit before applying saved settings.
    wlr_output_state_set_enabled(state, true);
    if (auto *mode = closestOutputMode(native, width, height, refresh))
        wlr_output_state_set_mode(state, mode);
    else
        wlr_output_state_set_custom_mode(state, width, height, refresh);
    wlr_output_state_set_transform(state, static_cast<wl_output_transform>(transform));
    wlr_output_state_set_scale(state, scale);
    wlr_output_state_set_adaptive_sync_enabled(state, adaptiveSync);
}

bool applySavedOutputState(Output *output,
                           int width,
                           int height,
                           int refresh,
                           qlonglong transform,
                           double scale,
                           bool adaptiveSync,
                           bool commitImmediately)
{
    if (!output || !output->output() || width <= 0 || height <= 0 || refresh <= 0
        || scale <= 0.0)
        return false;

    auto *native = output->output();
    qCInfo(lcTlOutput) << (commitImmediately ? "Enabling output with saved config"
                                             : "Restoring output")
                       << native->name()
                       << "mode" << QSize(width, height) << "@" << refresh
                       << "scale" << scale << "transform" << transform;

    if (commitImmediately) {
        WOutputStateGuard state;
        populateOutputState(native,
                            state.get(),
                            width,
                            height,
                            refresh,
                            transform,
                            scale,
                            adaptiveSync);
        if (!wlr_output_commit_state(native->handle(), state.get()))
            return false;

        output->applyPendingGeometry();
        native->setProperty("_Enabled", true);
        return true;
    }

    WOutputHelper::ExtraState extra;
    populateOutputState(native,
                        extra.get(),
                        width,
                        height,
                        refresh,
                        transform,
                        scale,
                        adaptiveSync);
    if (!output->setExtraState(extra))
        return false;

    output->applyPendingGeometry();
    return true;
}

} // namespace

OutputManager::OutputManager(RootSurfaceContainer *rootContainer,
                             TreelandConfig *config,
                             WOutputRenderWindow *renderWindow,
                             QObject *parent)
    : QObject(parent)
    , m_rootContainer(rootContainer)
    , m_config(config)
    , m_renderWindow(renderWindow)
{
    Q_ASSERT(m_rootContainer);
    Q_ASSERT(m_config);
    Q_ASSERT(m_renderWindow);
    connect(m_config, &TreelandConfig::configInitializeSucceed,
            this, &OutputManager::finishInitialOutputScanIfReady);
    connect(m_config, &TreelandConfig::configInitializeFailed,
            this, &OutputManager::finishInitialOutputScanIfReady);
    connect(m_rootContainer, &RootSurfaceContainer::primaryOutputChanged,
            this, &OutputManager::configurationChanged);
    connect(m_config, &TreelandConfig::primaryOutputIdChanged,
            this, &OutputManager::onPrimaryOutputConfigChanged);
    connect(this, &OutputManager::modeChanged, this, &OutputManager::configurationChanged);

    m_placementTracker = std::make_unique<PlacementTracker>(m_rootContainer, this, this);
}

OutputManager::PlacementInhibitor::PlacementInhibitor(OutputManager *owner)
{
    if (owner && owner->m_initialOutputScanFinished && owner->m_placementTracker) {
        m_owner = owner;
        m_owner->m_placementTracker->inhibit();
    }
}

OutputManager::PlacementInhibitor::PlacementInhibitor(PlacementInhibitor &&other) noexcept
    : m_owner(std::exchange(other.m_owner, nullptr))
{
}

OutputManager::PlacementInhibitor &OutputManager::PlacementInhibitor::operator=(
    PlacementInhibitor &&other) noexcept
{
    if (this != &other) {
        release();
        m_owner = std::exchange(other.m_owner, nullptr);
    }
    return *this;
}

OutputManager::PlacementInhibitor::~PlacementInhibitor()
{
    release();
}

void OutputManager::PlacementInhibitor::release()
{
    auto *owner = m_owner.data();
    m_owner.clear();
    if (!owner || !owner->m_placementTracker)
        return;

    owner->m_placementTracker->uninhibit();
    if (!owner->m_placementTracker->isInhibited()) {
        owner->m_placementTracker->restore(owner->outputLayoutId());
    }
}

OutputManager::~OutputManager()
{
    m_lidSwitchListenerOwner.teardown();
    // Clear m_placementTracker before member destruction tears down
    // m_pendingOutputConfig so an in-flight PlacementInhibitor does not run
    // restore() during shutdown.
    m_placementTracker.reset();
}

void OutputManager::setPrimaryOutput(Output *output, bool updateDconfig)
{
    if (updateDconfig && output)
        m_config->setPrimaryOutputId(output->getOutputId());

    if (output && !output->isSource())
        output = output->proxyOutput();
    if (isLidDisabledBuiltIn(output))
        return;

    m_rootContainer->setPrimaryOutput(output);
}

void OutputManager::onPrimaryOutputConfigChanged()
{
    if (!m_mirrorDelegatedPrimaryId.isEmpty()
        && m_config->primaryOutputId() != m_mirrorDelegatedPrimaryId) {
        m_mirrorDelegatedPrimaryId.clear();
    }
}

void OutputManager::setBackend(WBackend *backend)
{
    Q_ASSERT(!m_backend);
    m_backend = backend;
    connect(m_backend, &WBackend::outputAdded, this, &OutputManager::outputAdded);
    connect(m_backend, &WBackend::outputRemoved, this, &OutputManager::outputRemoved);
    connect(m_backend, &WBackend::inputAdded, this, &OutputManager::inputAdded);
    connect(m_backend, &WBackend::inputRemoved, this, &OutputManager::inputRemoved);
    for (auto *device : m_backend->inputDeviceList())
        addLidSwitchDevice(device);
}

void OutputManager::selectSession(Session *session)
{
    ++m_sessionGeneration;
    for (auto *output : std::as_const(m_outputs)) {
        auto *viewport = ownOutputViewport(output->output());
        auto *window = viewport ? viewport->outputRenderWindow() : nullptr;
        if (auto *helper = window ? window->getOutputHelper(viewport) : nullptr)
            helper->setExtraState({});
    }
    if (m_pendingOutputConfig.config && m_pendingOutputConfig.protocol) {
        m_pendingOutputConfig.protocol->sendResult(m_pendingOutputConfig.config, false);
    }
    auto placementInhibitor = std::move(m_pendingOutputConfig.placementInhibitor);
    m_pendingOutputConfig = {};
    m_session = session;
    placementInhibitor.reset();
}

void OutputManager::setScale(WOutput *target, qreal scale)
{
    auto *output = outputFor(target);
    if (!output || !std::isfinite(scale) || scale <= 0
        || !configurationReady(output->config()))
        return;
    auto extra = output->extraState();
    if (!extra)
        extra = WOutputHelper::ExtraState();
    wlr_output_state_set_scale(extra.get(), scale);
    if (!output->setExtraState(extra))
        return;
    {
        PlacementInhibitor placementInhibitor(this);
        output->applyPendingGeometry();
        output->config()->setScale(scale);
    }
    Q_EMIT configurationChanged();
}

void OutputManager::setOutputGroupInterface(OutputGroupManagerInterfaceV1 *interface)
{
    Q_ASSERT(!m_outputGroupManager);
    m_outputGroupManager = interface;
    if (m_outputGroupManager) {
        m_outputGroupManager->setHost(this);
    }
}

void OutputManager::setGammaControlManager(wlr_gamma_control_manager_v1 *manager)
{
    m_gammaControlListenerOwner.teardown();
    m_gammaControlListenerOwner.listeners()->add(
        &manager->events.set_gamma, this, &OutputManager::setGamma);
    m_gammaControlListenerOwner.listeners()->add(
        &manager->events.destroy, this, [this](void *) {
            m_gammaControlListenerOwner.removeListeners(&m_gammaControlListenerOwner);
        });
}

void OutputManager::setOutputPowerManager(wlr_output_power_manager_v1 *manager)
{
    m_outputPowerListenerOwner.teardown();
    m_outputPowerListenerOwner.listeners()->add(
        &manager->events.set_mode, this, &OutputManager::setPowerMode);
    m_outputPowerListenerOwner.listeners()->add(
        &manager->events.destroy, this, [this](void *) {
            m_outputPowerListenerOwner.removeListeners(&m_outputPowerListenerOwner);
        });
}

void OutputManager::setXdgOutputManagers(WXdgOutputManager *manager,
                                         WXdgOutputManager *xwaylandManager,
                                         SessionManager *sessionManager)
{
    Q_ASSERT(!m_xwaylandOutputManager);

#ifndef DISABLE_XWAYLAND
    m_xwaylandOutputManager = xwaylandManager;
    m_xwaylandOutputManager->setScaleOverride(1.0);

    const auto isXWaylandClient = [sessionManager = QPointer(sessionManager)](WClient *client) {
        if (!sessionManager)
            return false;

        for (const auto &session : std::as_const(sessionManager->sessions())) {
            if (session && session->xwayland()
                && session->xwayland()->waylandClient() == client) {
                return true;
            }
        }
        return false;
    };
    manager->setFilter([isXWaylandClient](WClient *client) {
        return !isXWaylandClient(client);
    });
    m_xwaylandOutputManager->setFilter(isXWaylandClient);

    // XWayland perceives screen geometry in physical-pixel space scaled by
    // maxDPR so root-window and xrandr geometry match client coordinates.
    auto updateXWaylandOutputScale = [this] {
        m_xwaylandOutputManager->setScaleOverride(
            m_renderWindow->effectiveDevicePixelRatio());
    };
    connect(m_renderWindow,
            &WOutputRenderWindow::effectiveDevicePixelRatioChanged,
            this,
            updateXWaylandOutputScale);
    updateXWaylandOutputScale();
#else
    Q_UNUSED(manager);
    Q_UNUSED(xwaylandManager);
    Q_UNUSED(sessionManager);
#endif
}

WXdgOutputManager *OutputManager::xwaylandOutputManager() const
{
    return m_xwaylandOutputManager;
}

void OutputManager::connectOutputSignals(WAYLIB_SERVER_NAMESPACE::WOutput *output)
{
    if (!output) {
        return;
    }

    // Publish physical changes through each Session's independent protocol.
    connect(output, &WOutput::modeChanged, this, &OutputManager::configurationChanged, Qt::UniqueConnection);
    connect(output, &WOutput::scaleChanged, this, &OutputManager::configurationChanged, Qt::UniqueConnection);
    connect(output, &WOutput::orientationChanged, this, &OutputManager::configurationChanged, Qt::UniqueConnection);
    connect(output, &WOutput::positionChanged, this, &OutputManager::configurationChanged, Qt::UniqueConnection);
    connect(output, &WOutput::adaptiveSyncEnabledChanged, this, &OutputManager::configurationChanged, Qt::UniqueConnection);
}

OutputGroupMemberInfo OutputManager::memberInfoFor(OutputConfig *config) const
{
    if (!configurationReady(config)) {
        return {};
    }

    const QString uuid = config->uuid();
    if (uuid.isEmpty()) {
        return {};
    }

    if (auto it = m_groupMembership.constFind(uuid); it != m_groupMembership.cend()) {
        return it.value();
    }
    return { uuid, config->groupName(), config->joinTime(), config->lastSetSourceTime() };
}

bool OutputManager::isEffectiveMirrorUuid(const QString &uuid) const
{
    if (uuid.isEmpty() || !m_outputGroupManager) {
        return false;
    }
    if (Output *output = findOutputByUuid(uuid);
        output && isLidDisabledBuiltIn(output)) {
        return false;
    }
    const auto groups = m_outputGroupManager->effectiveGroups();
    return std::any_of(groups.cbegin(), groups.cend(),
                       [&uuid](const OutputGroupRuntime &group) {
                           return group.mirrorUuids.contains(uuid);
                       });
}

bool OutputManager::mirrorStatelessState(const WOutputState &state,
                                         WOutputHelper::ExtraState &extraState) const
{
    auto *handle = state.output->handle();
    if (!handle) {
        return false;
    }

    if (!state.enabled) {
        // Disabling a mirror head is how a client leaves copy mode for that one
        // head; the group reconcile turns just this head into a normal output
        // once the commit lands. Only the enabled flag is staged: a disable
        // state carries no meaningful mode/scale/transform.
        if (!handle->enabled) {
            return false;
        }
        wlr_output_state_set_enabled(extraState.get(), false);
        return true;
    }

    // Only stage the fields the client actually changed. A field that is not
    // staged keeps the committed value, which is what the mirror had before.
    bool changed = false;

    // The head may have been switched off by DPMS and has to be woken up.
    if (!handle->enabled) {
        wlr_output_state_set_enabled(extraState.get(), true);
        changed = true;
    }

    if (state.mode) {
        if (handle->current_mode != state.mode) {
            wlr_output_state_set_mode(extraState.get(), state.mode);
            changed = true;
        }
    } else if (state.customModeSize.width() > 0 && state.customModeSize.height() > 0) {
        if (handle->current_mode
            || handle->width != state.customModeSize.width()
            || handle->height != state.customModeSize.height()) {
            wlr_output_state_set_custom_mode(extraState.get(),
                                             state.customModeSize.width(),
                                             state.customModeSize.height(),
                                             state.customModeRefresh);
            changed = true;
        }
    }

    if (state.scale != handle->scale) {
        wlr_output_state_set_scale(extraState.get(), state.scale);
        changed = true;
    }

    if (static_cast<wl_output_transform>(state.transform) != handle->transform) {
        wlr_output_state_set_transform(extraState.get(),
                                       static_cast<wl_output_transform>(state.transform));
        changed = true;
    }

    const bool adaptivesyncEnabled =
        handle->adaptive_sync_status == WLR_OUTPUT_ADAPTIVE_SYNC_ENABLED;
    if (state.adaptiveSyncEnabled != adaptivesyncEnabled) {
        wlr_output_state_set_adaptive_sync_enabled(extraState.get(),
                                                  state.adaptiveSyncEnabled);
        changed = true;
    }

    return changed;
}

void OutputManager::registerOutput(Output *output, bool addToLayout)
{
    if (addToLayout && !isLidDisabledBuiltIn(output)
        && !m_rootContainer->primaryOutput())
        setPrimaryOutput(output);

    m_rootContainer->addOutput(output, addToLayout);
}

Output *OutputManager::createAndRegisterNormalOutput(WAYLIB_SERVER_NAMESPACE::WOutput *output,
                                                     bool disabledForSingleOutput,
                                                     bool deferEnable)
{
    allowNonDrmOutputAutoChangeMode(output);
    connectOutputSignals(output);

    Output *o = createNormalOutput(output);
    m_outputs.append(o);

    if (disabledForSingleOutput || isLidDisabledBuiltIn(output)) {
        // Not only a hardware switch-off: the output also leaves the desktop, so
        // deactivate() drops it from the layout and keeps it from publishing a
        // wl_output global.
        o->deactivate();
        registerOutput(o, false);
        publishOutput(o);
        return o;
    }

    registerOutput(o, true);
    const bool outputRegistered = ensureInRootContainer(o);
    if (!outputRegistered) {
        qCWarning(lcTlOutput) << "Failed to register output in root container" << output->name();
    }
    if (!deferEnable && outputRegistered && !output->isEnabled()) {
        o->activate();
    }
    return o;
}

Output *OutputManager::createAndRegisterMirrorOutput(WAYLIB_SERVER_NAMESPACE::WOutput *output,
                                                     Output *source)
{
    allowNonDrmOutputAutoChangeMode(output);
    connectOutputSignals(output);

    Output *mirror = createCopyOutput(output, source);
    removeFromRootContainer(output);
    m_outputs.append(mirror);
    // Mirror outputs display a copy of their source output and must not enter
    // m_outputLayout, otherwise cursor and window bounds include a ghost region.
    registerOutput(mirror, false);
    mirror->activate();
    publishOutput(mirror);
    return mirror;
}

void OutputManager::updateModeFromGroups(const QList<OutputGroupRuntime> &groups)
{
    bool copyActive = false;
    for (const auto &group : groups) {
        if (group.sourceUuid.isEmpty() || group.mirrorUuids.isEmpty()) {
            continue;
        }
        for (const auto &mirrorUuid : group.mirrorUuids) {
            Output *mirror = findOutputByUuid(mirrorUuid);
            if (mirror && !mirror->isSource()
                && !isLidDisabledBuiltIn(mirror)) {
                copyActive = true;
                break;
            }
        }
        if (copyActive) {
            break;
        }
    }

    const Mode newMode = copyActive ? Mode::Copy : Mode::Extension;
    if (m_mode != newMode) {
        m_mode = newMode;
        Q_EMIT modeChanged();
    }
}

void OutputManager::inputAdded(WInputDevice *device)
{
    addLidSwitchDevice(device);
}

void OutputManager::inputRemoved(WInputDevice *device)
{
    removeLidSwitchDevice(device);
}

void OutputManager::addLidSwitchDevice(WInputDevice *device)
{
    if (!device || device->type() != WInputDevice::Type::Switch) {
        return;
    }

    auto *switchDevice = wlr_switch_from_input_device(device->handle());
    if (!switchDevice) {
        return;
    }

    device->listeners(&m_lidSwitchListenerOwner)->add(
        &switchDevice->events.toggle, this, &OutputManager::onLidSwitchToggle);
}

void OutputManager::removeLidSwitchDevice(WInputDevice *device)
{
    if (!device || device->type() != WInputDevice::Type::Switch) {
        return;
    }

    device->removeListeners(&m_lidSwitchListenerOwner);
}

void OutputManager::onLidSwitchToggle(wlr_switch_toggle_event *event)
{
    // TODO: A generic switch device is conventionally treated as a lid switch
    // bound to the built-in panel, but hardware does not guarantee that
    // relationship. Revisit this if an explicit switch-to-output association
    // becomes available.
    if (!event || event->switch_type != WLR_SWITCH_TYPE_LID) {
        return;
    }
    if (event->switch_state != WLR_SWITCH_STATE_OFF
        && event->switch_state != WLR_SWITCH_STATE_ON) {
        return;
    }

    const bool lidClosed = event->switch_state == WLR_SWITCH_STATE_ON;
    if (m_lidClosed == lidClosed) {
        return;
    }

    m_lidClosed = lidClosed;
    qCInfo(lcTlOutput) << "Lid" << (lidClosed ? "closed" : "opened")
                       << "- applying built-in output policy";
    if (lidClosed)
        disableLidBuiltInOutputs();
    else
        restoreLidBuiltInOutputs();
}

bool OutputManager::isLidDisabledBuiltIn(Output *output) const
{
    return m_lidClosed && isBuiltInOutput(output);
}

bool OutputManager::isLidDisabledBuiltIn(WOutput *output) const
{
    return m_lidClosed && isBuiltInOutput(output);
}

Output *OutputManager::findLidFallbackOutput() const
{
    for (auto *output : std::as_const(m_outputs)) {
        if (output && output->isSource() && output->isActive()
            && !isBuiltInOutput(output)) {
            return output;
        }
    }

    for (auto *output : std::as_const(m_outputs)) {
        if (output && output->isSource() && output->output()
            && !isBuiltInOutput(output)) {
            return output;
        }
    }
    return nullptr;
}

void OutputManager::disableLidBuiltInOutputs()
{
    QList<SurfaceWrapper *> disabledSurfaces;
    {
        PlacementInhibitor placementInhibitor(this);
        for (auto *output : std::as_const(m_outputs)) {
            if (!output || !output->output() || !output->isActive()
                || !isBuiltInOutput(output)) {
                continue;
            }

            m_lidDisabledOutputIds.insert(output->getOutputId());
            const auto surfaces = workspaceSurfaces(output);
            disabledSurfaces.append(surfaces);
            saveCurrentConfig(output);
            onScreenDisabled(output, surfaces);
            output->deactivate();
            if (!output->isActive()) {
                if (auto *layout = m_rootContainer->outputLayout();
                    layout && layout->outputs().contains(output->output())) {
                    layout->remove(output->output());
                }
            }
        }

        if (!m_rootContainer->primaryOutput()) {
            Output *fallback = findLidFallbackOutput();
            if (fallback) {
                if (!fallback->isActive()) {
                    if (auto *layout = m_rootContainer->outputLayout();
                        layout
                        && fallback->isSource()
                        && !layout->outputs().contains(fallback->output())) {
                        layout->autoAdd(fallback->output());
                    }
                    restoreOutputConfig(fallback->output(), fallback);
                }
                if (fallback->isActive() && fallback->isSource()) {
                    setPrimaryOutput(fallback);
                    if (!disabledSurfaces.isEmpty())
                        moveSurfaces(disabledSurfaces, fallback, nullptr);
                }
            }
        }
    }

    notifyOutputGroupsChanged();
}

void OutputManager::restoreLidBuiltInOutputs()
{
    const auto disabledIds = std::exchange(m_lidDisabledOutputIds, QSet<QString>{});
    if (disabledIds.isEmpty()) {
        notifyOutputGroupsChanged();
        return;
    }

    PlacementInhibitor placementInhibitor(this);
    const auto surfaces = workspaceSurfaces();
    const QString singleOutputId = m_config->singleOutputId();
    bool restoredSelectedSingle = false;
    for (auto *output : std::as_const(m_outputs)) {
        if (!output || !output->output() || !isBuiltInOutput(output)
            || !disabledIds.contains(output->getOutputId())) {
            continue;
        }

        if (output->isSource()) {
            if (auto *layout = m_rootContainer->outputLayout();
                layout && !layout->outputs().contains(output->output())) {
                layout->autoAdd(output->output());
            }
            restoreOutputConfig(output->output(), output);
        } else {
            output->activate();
        }
        restoredSelectedSingle |= output->getOutputId() == singleOutputId;
    }

    if (restoredSelectedSingle) {
        restoreConfiguredSingleOutput(surfaces);
    } else if (!m_rootContainer->primaryOutput()) {
        Output *primary = findOutputById(m_config->primaryOutputId());
        if (!primary || !primary->isSource() || !primary->isActive())
            primary = findFirstAvailableOutput(nullptr);
        if (primary) {
            setPrimaryOutput(primary);
            if (!surfaces.isEmpty())
                moveSurfaces(surfaces, primary, nullptr);
        }
    }

    notifyOutputGroupsChanged();
}

void OutputManager::processOutputAdded(WOutput *output)
{
    if (!output || outputFor(output)) {
        return;
    }

    PlacementInhibitor placementInhibitor(this);

    const QString outputId = Output::getOutputId(output->handle());
    auto *outputConfig = DConfigManager::instance()->outputConfig(outputId);
    if (outputConfig && outputConfig->uuid().isEmpty()) {
        outputConfig->setUuid(QUuid::createUuid().toString(QUuid::WithoutBraces));
    }
    if (outputConfig && outputConfig->isInitializeFailed()) {
        qCWarning(lcTlConfig) << "OutputConfig initialization failed for output" << outputId
                              << "- using in-memory values";
    }

    qCInfo(lcTlOutput) << "Output added" << output->name()
                       << "id:" << outputId
                       << "scan complete:" << m_initialOutputScanFinished
                       << "mode:" << static_cast<int>(m_mode);

    const QString singleOutputId = m_config->singleOutputId();
    if (isLidDisabledBuiltIn(output)) {
        if (singleOutputId.isEmpty() || outputId == singleOutputId)
            m_lidDisabledOutputIds.insert(outputId);
        createAndRegisterNormalOutput(output, true);
        qCInfo(lcTlOutput) << "Added built-in output as disabled while lid is closed"
                           << output->name()
                           << "id:" << outputId;
        Q_EMIT outputsChanged();
        return;
    }

    Output *activeSingle = singleOutputId.isEmpty() ? nullptr : findOutputById(singleOutputId);
    const bool keepDisabledForSingleOutput = !singleOutputId.isEmpty()
        && outputId != singleOutputId
        && activeSingle && activeSingle->isActive();
    if (keepDisabledForSingleOutput) {
        createAndRegisterNormalOutput(output, true);
        qCInfo(lcTlOutput) << "Added non-selected output as disabled in single-output mode"
                           << output->name()
                           << "selected output id:" << singleOutputId;
        Q_EMIT outputsChanged();
        return;
    }

    const OutputGroupMemberInfo newMember = memberInfoFor(outputConfig);
    if (m_outputGroupManager && !m_pendingOutputConfig.config && m_inFlightOutputCommits == 0
        && !newMember.uuid.isEmpty() && !newMember.groupName.isEmpty()
        && (singleOutputId.isEmpty() || outputId != singleOutputId)) {
        auto availableMembers = outputGroupMembers();
        availableMembers.erase(std::remove_if(availableMembers.begin(),
                                              availableMembers.end(),
                                              [this](const OutputGroupMemberInfo &member) {
                                                  return !isOutputAvailable(member.uuid);
                                              }),
                               availableMembers.end());
        availableMembers.append(newMember);

        const auto resolvedGroups = m_outputGroupManager->resolveGroups(availableMembers);
        for (const auto &group : resolvedGroups) {
            if (group.sourceUuid.isEmpty() || !group.mirrorUuids.contains(newMember.uuid)) {
                continue;
            }
            Output *source = findOutputByUuid(group.sourceUuid);
            if (source && source->isSource()) {
                createAndRegisterMirrorOutput(output, source);
                if (configurationReady(m_config)
                    && m_config->primaryOutputId() == outputId
                    && !currentPrimaryMatchesId(m_rootContainer, outputId)) {
                    if (m_mirrorDelegatedPrimaryId.isEmpty()) {
                        m_mirrorDelegatedPrimaryId = outputId;
                    }
                    setPrimaryOutput(source, /*updateDconfig=*/false);
                }
                updateModeFromGroups(resolvedGroups);
                m_outputGroupManager->syncEffectiveState();
                Q_EMIT outputsChanged();
                return;
            }
        }
    }

    const bool configReady = configurationReady(outputConfig);
    Output *o = createAndRegisterNormalOutput(output, false, configReady);
    if (configReady) {
        restoreOutputConfig(output, o);
    } else {
        publishOutput(o);
    }
    onScreenAdded(o, workspaceSurfaces());

    if (m_outputGroupManager) {
        if (!m_pendingOutputConfig.config && m_inFlightOutputCommits == 0) {
            m_outputGroupManager->notifyOutputAvailabilityChanged();
        } else {
            notifyOutputGroupsChanged();
        }
    }

    Q_EMIT outputsChanged();
}

void OutputManager::outputAdded(WOutput *output)
{
    if (!output || outputFor(output) || m_pendingOutputs.contains(output)
        || m_initialOutputs.contains(output)) {
        return;
    }

    auto *configManager = DConfigManager::instance();
    auto *config = configManager->outputConfig(Output::getOutputId(output->handle()));

    if (!m_initialOutputScanFinished) {
        m_initialOutputs.append(output);
        connect(output, &QObject::destroyed, this, [this, output] {
            bool removed = m_initialOutputs.removeOne(output);
            removed |= (m_pendingOutputs.remove(output) > 0);
            if (removed) {
                finishInitialOutputScanIfReady();
            }
        });

        if (!configurationReady(config)) {
            m_pendingOutputs.insert(output, config);
            connect(config,
                    &OutputConfig::configInitializeSucceed,
                    this,
                    &OutputManager::continueOutputAdded,
                    Qt::SingleShotConnection);
            connect(config,
                    &OutputConfig::configInitializeFailed,
                    this,
                    &OutputManager::continueOutputAdded,
                    Qt::SingleShotConnection);
        }

        finishInitialOutputScanIfReady();
        return;
    }

    if (configurationReady(config)) {
        processOutputAdded(output);
        return;
    }

    m_pendingOutputs.insert(output, config);
    connect(output, &QObject::destroyed, this, [this, output] {
        m_pendingOutputs.remove(output);
    });

    connect(config,
            &OutputConfig::configInitializeSucceed,
            this,
            &OutputManager::continueOutputAdded,
            Qt::SingleShotConnection);
    connect(config,
            &OutputConfig::configInitializeFailed,
            this,
            &OutputManager::continueOutputAdded,
            Qt::SingleShotConnection);
}

void OutputManager::continueOutputAdded()
{
    auto *config = qobject_cast<OutputConfig *>(sender());
    if (!config) {
        return;
    }

    const auto outputs = m_pendingOutputs.keys(config);
    for (auto *output : outputs) {
        if (m_pendingOutputs.remove(output) && m_initialOutputScanFinished) {
            processOutputAdded(output);
        }
    }
    finishInitialOutputScanIfReady();
}

void OutputManager::finishInitialOutputScanIfReady()
{
    if (m_initialOutputScanFinished || m_finishingInitialScan || !m_backendStartFinished
        || !m_pendingOutputs.isEmpty() || !configurationReady(m_config)) {
        return;
    }

    m_finishingInitialScan = true;
    const QScopeGuard resetFinishing([this] { m_finishingInitialScan = false; });

    const auto initialOutputs = std::exchange(m_initialOutputs, {});
    auto *configManager = DConfigManager::instance();

    QList<OutputConfig *> outputConfigs;
    outputConfigs.reserve(initialOutputs.size());
    for (auto *woutput : initialOutputs) {
        const QString outputId = Output::getOutputId(woutput->handle());
        auto *outputConfig = configManager->outputConfig(outputId);
        if (outputConfig && outputConfig->uuid().isEmpty()) {
            outputConfig->setUuid(QUuid::createUuid().toString(QUuid::WithoutBraces));
        }
        if (outputConfig && outputConfig->isInitializeFailed()) {
            qCWarning(lcTlConfig) << "OutputConfig initialization failed for output" << outputId
                                  << "- using in-memory values";
        }
        outputConfigs.append(outputConfig);
    }

    QString singleOutputId = m_config->singleOutputId();
    WOutput *singleOutput = nullptr;
    if (!singleOutputId.isEmpty()) {
        for (auto *woutput : std::as_const(initialOutputs)) {
            if (Output::getOutputId(woutput->handle()) == singleOutputId) {
                singleOutput = woutput;
                break;
            }
        }
    }
    const bool hasSingleOutput = singleOutput != nullptr;
    if (!singleOutputId.isEmpty() && !hasSingleOutput) {
        clearSingleOutputConfig();
        singleOutputId.clear();
    }
    const bool singleOutputActive =
        !singleOutputId.isEmpty() && hasSingleOutput
        && !isLidDisabledBuiltIn(singleOutput);

    QList<OutputGroupRuntime> resolvedGroups;
    QHash<QString, QString> desiredMirrors; // mirror uuid -> source uuid
    QStringList desiredSources;
    if (!singleOutputActive && m_outputGroupManager) {
        QList<OutputGroupMemberInfo> availableMembers;
        availableMembers.reserve(initialOutputs.size());
        for (int i = 0; i < initialOutputs.size(); ++i) {
            if (isLidDisabledBuiltIn(initialOutputs.at(i)))
                continue;
            const OutputGroupMemberInfo info = memberInfoFor(outputConfigs.at(i));
            if (!info.uuid.isEmpty()) {
                availableMembers.append(info);
            }
        }
        resolvedGroups = m_outputGroupManager->resolveGroups(availableMembers);
        for (const auto &group : std::as_const(resolvedGroups)) {
            if (group.sourceUuid.isEmpty()) {
                continue;
            }
            desiredSources.append(group.sourceUuid);
            for (const auto &mirrorUuid : std::as_const(group.mirrorUuids)) {
                desiredMirrors.insert(mirrorUuid, group.sourceUuid);
            }
        }
    }

    // Pass 1: create all non-mirror outputs (group sources, extension outputs,
    // or disabled non-selected outputs in single-output mode).
    for (int i = 0; i < initialOutputs.size(); ++i) {
        WOutput *woutput = initialOutputs.at(i);
        OutputConfig *outputConfig = outputConfigs.at(i);
        const QString uuid = outputConfig ? outputConfig->uuid() : QString();
        if (!singleOutputActive && !isLidDisabledBuiltIn(woutput)
            && !uuid.isEmpty() && desiredMirrors.contains(uuid)) {
            continue;
        }

        const QString outputId = Output::getOutputId(woutput->handle());
        const bool lidDisabled = isLidDisabledBuiltIn(woutput);
        const bool disabledForSingle =
            singleOutputActive && outputId != singleOutputId;
        const bool disableOutput = disabledForSingle || lidDisabled;
        const bool configReady = !disableOutput && configurationReady(outputConfig);
        Output *o = createAndRegisterNormalOutput(woutput, disableOutput, configReady);
        if (lidDisabled && (singleOutputId.isEmpty() || outputId == singleOutputId))
            m_lidDisabledOutputIds.insert(outputId);
        if (!disableOutput) {
            if (configReady) {
                restoreOutputConfig(woutput, o);
            } else {
                publishOutput(o);
            }
        }
    }

    // Pass 2: create copy outputs directly once every source output exists.
    if (!singleOutputActive) {
        for (int i = 0; i < initialOutputs.size(); ++i) {
            WOutput *woutput = initialOutputs.at(i);
            OutputConfig *outputConfig = outputConfigs.at(i);
            const QString uuid = outputConfig ? outputConfig->uuid() : QString();
            const auto mirrorIt = desiredMirrors.constFind(uuid);
            if (mirrorIt == desiredMirrors.cend()) {
                continue;
            }
            if (isLidDisabledBuiltIn(woutput))
                continue;

            Output *source = findOutputByUuid(mirrorIt.value());
            if (source && source->isSource()) {
                createAndRegisterMirrorOutput(woutput, source);
            } else {
                const bool configReady = configurationReady(outputConfig);
                Output *o = createAndRegisterNormalOutput(woutput, false, configReady);
                if (configReady) {
                    restoreOutputConfig(woutput, o);
                } else {
                    publishOutput(o);
                }
            }
        }
    }

    Output *primaryOutput = nullptr;
    if (singleOutputActive) {
        primaryOutput = findOutputById(singleOutputId);
    } else {
        Output *configured = findOutputById(m_config->primaryOutputId());
        if (configured && configured->isSource() && configured->isActive()) {
            primaryOutput = configured;
        } else if (configured && !configured->isSource()) {
            Output *proxy = configured->proxyOutput();
            if (proxy && proxy->isSource() && proxy->isActive()) {
                primaryOutput = proxy;
                m_mirrorDelegatedPrimaryId = configured->getOutputId();
            }
        }
        if (!primaryOutput) {
            for (const auto &sourceUuid : std::as_const(desiredSources)) {
                Output *candidate = findOutputByUuid(sourceUuid);
                if (candidate && candidate->isSource() && candidate->isActive()) {
                    primaryOutput = candidate;
                    break;
                }
            }
        }
        if (!primaryOutput) {
            primaryOutput = findFirstAvailableOutput(nullptr);
        }
        if (!primaryOutput) {
            for (auto *candidate : std::as_const(m_outputs)) {
                if (candidate && candidate->isSource() && candidate->isActive()) {
                    primaryOutput = candidate;
                    break;
                }
            }
        }
    }

    if (primaryOutput) {
        setPrimaryOutput(primaryOutput, singleOutputActive);
        const auto surfaces = workspaceSurfaces();
        if (!surfaces.isEmpty()) {
            moveSurfaces(surfaces, primaryOutput, nullptr);
        }
    }

    updateModeFromGroups(resolvedGroups);
    if (m_outputGroupManager) {
        m_outputGroupManager->syncEffectiveState();
    }

    m_initialOutputScanFinished = true;
    // Re-trigger once initialOutputScanFinished is true so cursor placement
    // lands on the resolved primary output even if it was already active.
    if (primaryOutput) {
        setPrimaryOutput(primaryOutput);
    }
    if (m_placementTracker) {
        m_placementTracker->init(outputLayoutId());
    }
    if (!m_outputs.isEmpty()) {
        Q_EMIT outputsChanged();
    }
    Q_EMIT configurationChanged();
}

void OutputManager::backendStarted()
{
    m_backendStartFinished = true;
    finishInitialOutputScanIfReady();
}

void OutputManager::wakePoweredOffOutputs()
{
    for (auto *output : std::as_const(m_outputs)) {
        // Sleeping means exactly "still part of the desktop, panel off". An output
        // that left the desktop is not asleep and must not be woken here; one that
        // is already lit has nothing to do.
        if (!output || !output->isActive() || output->isEnabled())
            continue;
        // A wake commit only carries enabled=true, so the mode has to be there
        // already. current_mode survives a DPMS off and is null only until the
        // output has been driven once; wlroots rejects an enable commit without a
        // mode, and this runs on every input event.
        if (!output->output()->handle()->current_mode)
            continue;

        // Power only: the output stays active, so no activeChanged is emitted and
        // the layout, the surfaces and the published protocol state are untouched.
        output->setPoweredOn(true);
    }
}

void OutputManager::outputRemoved(WOutput *output)
{
    if (!m_initialOutputScanFinished) {
        m_pendingOutputs.remove(output);
        m_initialOutputs.removeOne(output);
        finishInitialOutputScanIfReady();
        return;
    }

    if (m_pendingOutputs.remove(output)) {
        return;
    }

    PlacementInhibitor placementInhibitor(this);

    output->removeListeners(&m_outputStateListenerOwner);
    auto index = indexOf(output);
    Q_ASSERT(index >= 0);
    const auto o = m_outputs.takeAt(index);
    if (o)
        m_lidDisabledOutputIds.remove(o->getOutputId());

    const auto &surfaces = workspaceSurfaces(o);
    if (!m_mirrorDelegatedPrimaryId.isEmpty()
        && o->getOutputId() == m_mirrorDelegatedPrimaryId) {
        m_mirrorDelegatedPrimaryId.clear();
    }
    removeFromRootContainer(o);
    const bool removedConfiguredSingleOutput = onScreenRemoved(o, surfaces);
    // When the seat becomes inactive (e.g. VT switch), wlroots tears down every
    // DRM output synchronously. The restore below re-enables the remaining
    // outputs, but no DRM commit can succeed while the session is inactive, so
    // they stay disabled and off the layout, and layout->move() would assert.
    // Leave them alone here; wlroots rescans and re-adds the connectors when
    // the session becomes active again.
    const bool backendSessionInactive =
        m_backend && m_backend->session() && !m_backend->isSessionActive();
    if (removedConfiguredSingleOutput && !backendSessionInactive) {
        // Keep the unavailable output as the configured single-output target.
        // The remaining outputs are enabled only as a temporary fallback.
        restoreExtensionModeFromConfig();
    }
    // Losing a member output never dissolves its group: the effective state
    // drops the output, and the configured state is kept so copy mode resumes
    // when the output comes back.
    notifyOutputGroupsChanged();

    WaylandServer::instance()->wallpaperManager()->removeOutputWallpaper(output->handle());

    // The windows that still point at this output are detached by ~Output(), which
    // every deletion path runs. It matters here: workspaceSurfaces() only covers the
    // current workspace and onScreenRemoved() re-homes them only while another
    // output is left, so anything else would keep an ownsOutput() that dangles once
    // the wrapper is freed.
    delete o;
    placementInhibitor.release();
    Q_EMIT outputsChanged();
}

QList<Output *> OutputManager::activeLayoutOutputs() const
{
    QList<Output *> active;
    auto *layout = m_rootContainer ? m_rootContainer->outputLayout() : nullptr;
    for (Output *output : m_outputs) {
        if (!output || !output->isSource())
            continue;
        if (isLidDisabledBuiltIn(output))
            continue;
        if (!output->isActive())
            continue;
        auto *native = output->output();
        if (layout && !layout->outputs().contains(native))
            continue;
        if (output->geometry().isEmpty())
            continue;
        active.append(output);
    }
    return active;
}

QString OutputManager::outputLayoutId() const
{
    const auto active = activeLayoutOutputs();
    QList<Placement::OutputLayoutEntry> entries;
    entries.reserve(active.size());
    for (Output *output : active) {
        entries.append({
            .id = output->getOutputId(),
            .geometry = output->geometry(),
        });
    }
    return Placement::outputLayoutId(entries);
}

Output *OutputManager::findActiveOutput(const QString &outputId,
                                        const QRectF &preferredGeometry) const
{
    if (outputId.isEmpty())
        return nullptr;

    Output *firstMatch = nullptr;
    Output *bestMatch = nullptr;
    qreal bestDistSq = std::numeric_limits<qreal>::max();
    const QPointF preferredCenter = preferredGeometry.center();
    const bool hasPreferred = preferredGeometry.isValid() && !preferredGeometry.isEmpty();

    const auto active = activeLayoutOutputs();
    for (Output *output : active) {
        if (output->getOutputId() != outputId)
            continue;
        if (!firstMatch)
            firstMatch = output;
        if (!hasPreferred)
            return output;

        const QRectF geo = output->geometry();
        if (geo.contains(preferredCenter))
            return output;

        const QPointF diff = geo.center() - preferredCenter;
        const qreal distSq = diff.x() * diff.x() + diff.y() * diff.y();
        if (distSq < bestDistSq) {
            bestDistSq = distSq;
            bestMatch = output;
        }
    }

    return bestMatch ? bestMatch : firstMatch;
}

OutputManager::Mode OutputManager::mode() const
{
    return m_mode;
}

const QList<Output *> &OutputManager::outputs() const
{
    return m_outputs;
}

Output *OutputManager::createNormalOutput(WAYLIB_SERVER_NAMESPACE::WOutput *output)
{
    Output *result = Output::create(output, ::qmlEngine(m_renderWindow), parent());
    // Session protocols publish isActive() as head.enabled, so desktop membership
    // is a configuration change. The native enabled flag is not: DPMS flips it
    // without taking the output out of the desktop.
    connect(result, &Output::activeChanged, this, &OutputManager::configurationChanged);
    auto *platform = WaylandServer::instance()->graphicsPlatform();
    if (platform && platform->isNvidia()) {
        result->outputItem()->setProperty("forceSoftwareCursor", true);
    }
    result->outputItem()->stackBefore(m_rootContainer);
    removeFromRootContainer(output);
    return result;
}

Output *OutputManager::createCopyOutput(WAYLIB_SERVER_NAMESPACE::WOutput *output,
                                        Output *proxy)
{
    Output *result = Output::createCopy(output, proxy, ::qmlEngine(m_renderWindow), parent());
    connect(result, &Output::activeChanged, this, &OutputManager::configurationChanged);
    return result;
}

bool OutputManager::ensureInRootContainer(Output *output)
{
    if (!output || !output->output()) {
        return false;
    }

    auto *layout = m_rootContainer->outputLayout();
    if (!layout) {
        return false;
    }

    const bool inRoot = m_rootContainer->outputs().contains(output);
    const bool inLayout = layout->outputs().contains(output->output());
    if (inRoot && inLayout) {
        return true;
    }

    qCInfo(lcTlOutput) << "Re-registering output before applying output configuration"
                       << output->output()->name()
                       << "in root:" << inRoot
                       << "in layout:" << inLayout;

    if (!inRoot && inLayout) {
        removeFromRootContainer(output->output());
    }

    if (!inRoot) {
        registerOutput(output, true);
    } else if (!inLayout) {
        layout->autoAdd(output->output());
    }

    return m_rootContainer->outputs().contains(output)
        && layout->outputs().contains(output->output());
}

void OutputManager::movePrimaryOutputAwayFrom(const Output *output)
{
    if (!output || m_rootContainer->primaryOutput() != output)
        return;

    // Entries of the layout can be in intermediate states (copy mode replacement,
    // pending outputs) where outputFor() cannot resolve them, so skip those instead
    // of giving up on the first one. Without a remaining output the primary becomes
    // null: layer surfaces created without an explicit output are then closed
    // instead of being re-homed to the output being removed.
    for (auto *o : m_rootContainer->outputLayout()->outputs()) {
        if (o == output->output()) {
            continue;
        }
        if (auto *candidate = outputFor(o);
            candidate && candidate->isSource()
            && !isLidDisabledBuiltIn(candidate)) {
            setPrimaryOutput(candidate);
            return;
        }
    }

    setPrimaryOutput(nullptr);
}

void OutputManager::removeFromRootContainer(Output *output)
{
    if (!output || !output->output()) {
        return;
    }

    auto *layout = m_rootContainer->outputLayout();
    const bool inRoot = m_rootContainer->outputs().contains(output);
    const bool inLayout = layout && layout->outputs().contains(output->output());
    if (!inRoot && !inLayout) {
        return;
    }

    const bool layoutExpected = output->isSource() && output->isActive();
    if (!inRoot || inLayout != layoutExpected) {
        qCWarning(lcTlCore) << "Output root/layout registration is inconsistent before removal"
                            << output->output()->name()
                            << "in root:" << inRoot
                            << "in layout:" << inLayout
                            << "expected in layout:" << layoutExpected;
    }

    if (inRoot) {
        // Layer surfaces without an explicit output need the new primary during teardown.
        movePrimaryOutputAwayFrom(output);
        m_rootContainer->removeOutput(output);
    } else if (inLayout) {
        layout->remove(output->output());
    }
}

void OutputManager::removeFromRootContainer(WAYLIB_SERVER_NAMESPACE::WOutput *output)
{
    if (!output) {
        return;
    }

    for (auto *rootOutput : std::as_const(m_rootContainer->outputs())) {
        if (rootOutput && rootOutput->output() == output) {
            removeFromRootContainer(rootOutput);
            return;
        }
    }

    auto *layout = m_rootContainer->outputLayout();
    if (layout && layout->outputs().contains(output)) {
        qCWarning(lcTlCore) << "Removing stale output layout entry before re-registering"
                            << output->name();
        layout->remove(output);
    }
}

WAYLIB_SERVER_NAMESPACE::WOutputViewport *OutputManager::ownOutputViewport(
    WAYLIB_SERVER_NAMESPACE::WOutput *output) const
{
    Output *outputObject = outputFor(output);
    if (!outputObject || !outputObject->outputItem()) {
        qCWarning(lcTlCore) << "Invalid output object for" << output->name();
        return nullptr;
    }

    auto *viewport = outputObject->outputItem()->findChild<
        WAYLIB_SERVER_NAMESPACE::WOutputViewport *>({}, Qt::FindDirectChildrenOnly);
    if (!viewport) {
        qCWarning(lcTlCore) << "No viewport found for output" << output->name()
                            << "- OutputItem may not have been fully initialized";
    }
    return viewport;
}

bool OutputManager::testOutputState(const WAYLIB_SERVER_NAMESPACE::WOutputState &state) const
{
    WOutputViewport *viewport = ownOutputViewport(state.output);
    if (!viewport) {
        return false;
    }

    WOutputRenderWindow *renderWindow = viewport->outputRenderWindow();
    if (!renderWindow) {
        return false;
    }
    WOutputStateGuard newState;
    wlr_output_state_set_enabled(newState.get(), state.enabled);
    if (state.enabled) {
        if (state.mode) {
            wlr_output_state_set_mode(newState.get(), state.mode);
        } else {
            wlr_output_state_set_custom_mode(
                newState.get(),
                state.customModeSize.width(),
                state.customModeSize.height(),
                state.customModeRefresh);
        }
        wlr_output_state_set_adaptive_sync_enabled(
            newState.get(), state.adaptiveSyncEnabled);
        wlr_output_state_set_transform(
            newState.get(), static_cast<wl_output_transform>(state.transform));
        wlr_output_state_set_scale(newState.get(), state.scale);
    }
    return wlr_output_test_state(state.output->handle(), newState.get());
}

QList<SurfaceWrapper *> OutputManager::workspaceSurfaces(Output *filterOutput) const
{
    QList<SurfaceWrapper *> surfaces;
    auto *workspace = WaylandServer::instance()->workspace();
    WAYLIB_SERVER_NAMESPACE::WOutputRenderWindow::paintOrderItemList(
        workspace,
        [&surfaces, filterOutput, workspace](QQuickItem *item) -> bool {
            auto *surfaceWrapper = qobject_cast<SurfaceWrapper *>(item);
            if (surfaceWrapper
                && surfaceWrapper->showOnWorkspace(workspace->current()->id())
                && (!filterOutput || surfaceWrapper->ownsOutput() == filterOutput)) {
                surfaces.append(surfaceWrapper);
                return true;
            }
            return false;
        });
    return surfaces;
}

void OutputManager::moveSurfaces(const QList<SurfaceWrapper *> &surfaces,
                                 Output *targetOutput,
                                 Output *sourceOutput)
{
    m_rootContainer->moveSurfacesToOutput(surfaces, targetOutput, sourceOutput);
}

void OutputManager::saveCurrentConfig(Output *output)
{
    if (!output) {
        return;
    }

    auto *outputConfig = output->config();
    if (!configurationReady(outputConfig)) {
        return;
    }
    if (!output->output() || !output->output()->handle()->current_mode) {
        return;
    }

    auto *wlrOutput = output->output()->handle();
    auto *currentMode = wlrOutput->current_mode;
    outputConfig->setWidth(currentMode->width);
    outputConfig->setHeight(currentMode->height);
    outputConfig->setRefresh(currentMode->refresh);
    outputConfig->setTransform(wlrOutput->transform);
    outputConfig->setScale(wlrOutput->scale);
    outputConfig->setAdaptiveSyncEnabled(
        wlrOutput->adaptive_sync_status == WLR_OUTPUT_ADAPTIVE_SYNC_ENABLED);

    if (auto *layout = output->output()->layout()) {
        if (auto *layoutOutput = wlr_output_layout_get(layout->handle(), wlrOutput)) {
            outputConfig->setX(layoutOutput->x);
            outputConfig->setY(layoutOutput->y);
        }
    }
}

void OutputManager::publishOutput(Output *outputObject)
{
    if (!outputObject) {
        return;
    }

    if (auto *wallpaper = WaylandServer::instance()->wallpaperManager())
        wallpaper->ensureWallpaperConfigForOutput(outputObject);
}

void OutputManager::restoreOutputConfig(WAYLIB_SERVER_NAMESPACE::WOutput *output,
                                        Output *outputObject)
{
    QPointer<Output> guardedOutput(outputObject);
    auto publish = qScopeGuard([this, guardedOutput] {
        publishOutput(guardedOutput);
    });
    if (!outputObject || !outputObject->isSource()) {
        return;
    }
    if (isLidDisabledBuiltIn(outputObject)) {
        return;
    }

    auto finalizeOutput = qScopeGuard([guardedOutput] {
        if (!guardedOutput || !guardedOutput->isActive()) {
            return;
        }
        guardedOutput->applyOutputColorConfig();
    });

    auto *config = outputObject->config();
    if (!hasSavedOutputState(config)) {
        outputObject->activate();
        return;
    }

    const int width = static_cast<int>(config->width());
    const int height = static_cast<int>(config->height());
    int refresh = static_cast<int>(config->refresh());
    // A scale-only protocol change may have persisted a custom mode without a
    // refresh; reuse the rate the output is actually running at.
    if (refresh <= 0) {
        auto *wlrOutput = output->handle();
        if (wlrOutput->current_mode) {
            refresh = wlrOutput->current_mode->refresh;
        } else if (auto *mode = closestOutputMode(output, width, height, 0)) {
            refresh = mode->refresh;
        } else if (wlrOutput->refresh > 0) {
            refresh = wlrOutput->refresh;
        }
    }
    const double scale = config->scale();
    const qlonglong transform = config->transform();
    if (width <= 0 || height <= 0 || refresh <= 0 || scale <= 0.0) {
        qCWarning(lcTlCore) << "Ignoring invalid output dconfig for" << output->name()
                            << "width:" << width
                            << "height:" << height
                            << "refresh:" << refresh
                            << "scale:" << scale;
        outputObject->activate();
        return;
    }
    if (transform < WL_OUTPUT_TRANSFORM_NORMAL || transform > WL_OUTPUT_TRANSFORM_FLIPPED_270) {
        qCWarning(lcTlCore) << "Ignoring invalid output dconfig for" << output->name()
                            << "transform:" << transform;
        outputObject->activate();
        return;
    }

    // Commit synchronously instead of staging for the next frame when the output is
    // dark (no frame loop is running yet) or when treeland has never driven this
    // WOutput (the mode has to land before anything renders). Not isActive(): the
    // never-driven case can have the hardware already lit, and that one still has to
    // commit here rather than a frame later.
    const bool needsInitialEnable = !output->isEnabled() || !output->property("_Enabled").toBool();
    const QPoint targetPos(static_cast<int>(config->x()), static_cast<int>(config->y()));
    if (auto *layout = m_rootContainer->outputLayout()) {
        layout->move(output, targetPos);
    }
    if (needsInitialEnable) {
        if (!applySavedOutputState(outputObject,
                                   width,
                                   height,
                                   refresh,
                                   transform,
                                   scale,
                                   config->adaptiveSyncEnabled(),
                                   true)) {
            qCWarning(lcTlOutput)
                << "Failed to enable output with saved config, falling back to default mode"
                << output->name();
            outputObject->activate();
            return;
        }
        // The saved mode and the enable flag were committed together above, which
        // bypasses activate(); record the desktop membership it would have recorded.
        // The commit also set the _Enabled cache, so activate() sees the output as
        // already driven and does not commit a second time.
        outputObject->activate();
    } else {
        if (!applySavedOutputState(outputObject,
                                   width,
                                   height,
                                   refresh,
                                   transform,
                                   scale,
                                   config->adaptiveSyncEnabled(),
                                   false)) {
            qCCritical(lcTlCore) << "commit failed on output" << output->name();
            return;
        }
    }

    // Store what was staged. Reading the values back from the output here
    // would still see the previous commit, because the helper commits on the
    // next frame, and would overwrite the user's settings with stale ones.
    config->setWidth(width);
    config->setHeight(height);
    config->setRefresh(refresh);
    config->setTransform(static_cast<int>(transform));
    config->setScale(scale);
}

int OutputManager::indexOf(WAYLIB_SERVER_NAMESPACE::WOutput *output) const
{
    for (int i = 0; i < m_outputs.size(); ++i) {
        if (m_outputs.at(i)->output() == output) {
            return i;
        }
    }
    return -1;
}

Output *OutputManager::outputFor(WAYLIB_SERVER_NAMESPACE::WOutput *output) const
{
    for (auto *candidate : std::as_const(m_outputs)) {
        if (candidate->output() == output) {
            return candidate;
        }
    }
    return nullptr;
}

Output *OutputManager::findOutputByName(const QString &name) const
{
    for (auto *output : std::as_const(m_outputs)) {
        if (output && output->output() && output->output()->name() == name) {
            return output;
        }
    }
    return nullptr;
}

Output *OutputManager::findOutputById(const QString &id) const
{
    for (auto *output : std::as_const(m_outputs)) {
        if (output && output->output() && output->getOutputId() == id) {
            return output;
        }
    }
    return nullptr;
}

void OutputManager::requestAdditionalOutputs()
{
    if (wlr_backend_is_multi(m_backend->handle())) {
        wlr_multi_for_each_backend(
            m_backend->handle(),
            [](wlr_backend *backend, void *) {
                if (wlr_backend_is_x11(backend)) {
                    wlr_x11_output_create(backend);
                } else if (wlr_backend_is_wl(backend)) {
                    wlr_wl_output_create(backend);
                }
            },
            nullptr);
    }
}

void OutputManager::applyMode(Mode mode)
{
    if (!m_outputGroupManager) {
        return;
    }

    // The menu bar toggle keeps working, but copy mode is driven by the output
    // group protocol: it creates one group with the primary output as source
    // and every other output as a mirror. Only the group this entry point
    // created is dissolved again, so groups configured by other clients (the
    // display settings panel) are left alone.
    // Read the uuid before dissolving: dissolving may replace output objects.
    const QString primaryUuid = m_rootContainer->primaryOutput()
        ? m_rootContainer->primaryOutput()->uuid()
        : QString();

    if (!m_menuBarGroupName.isEmpty()) {
        m_outputGroupManager->dissolveGroup(m_menuBarGroupName);
        m_menuBarGroupName.clear();
    }

    if (mode != Mode::Copy || primaryUuid.isEmpty()) {
        return;
    }

    QStringList mirrorUuids;
    for (auto *output : std::as_const(m_outputs)) {
        if (output && output->uuid() != primaryUuid && !output->uuid().isEmpty()
            && !isLidDisabledBuiltIn(output)) {
            mirrorUuids.append(output->uuid());
        }
    }
    m_menuBarGroupName = m_outputGroupManager->createGroup(primaryUuid, mirrorUuids);
}

void OutputManager::allowNonDrmOutputAutoChangeMode(
    WAYLIB_SERVER_NAMESPACE::WOutput *output)
{
    output->listeners(&m_outputStateListenerOwner)->add(
        &output->handle()->events.request_state,
        this,
        [output](wlr_output_event_request_state *newState) {
            if (newState->state->committed & WLR_OUTPUT_STATE_MODE) {
                if (!wlr_output_commit_state(output->handle(), newState->state)) {
                    qCCritical(lcTlCore, "commit failed on output %s", output->handle()->name);
                }
            }
        });
}

Output *OutputManager::outputAtCursor() const
{
    const QPoint cursorPosition = QCursor::pos();
    for (auto *output : std::as_const(m_outputs)) {
        if (!output || !output->isSource() || !output->outputItem()
            || isLidDisabledBuiltIn(output)) {
            continue;
        }
        const QRectF geometry(output->outputItem()->position(), output->outputItem()->size());
        if (geometry.contains(cursorPosition)) {
            return output;
        }
    }
    return m_rootContainer->primaryOutput();
}

void OutputManager::enableAllOutputs()
{
    for (auto *output : std::as_const(m_outputs)) {
        if (!output || !output->output() || isLidDisabledBuiltIn(output)) {
            continue;
        }

        // Every output rejoins the desktop, so this goes through activate(): a bare
        // enable commit would light the panel while leaving isActive() false, and
        // every reader would keep treating the output as gone.
        output->activate();
        if (!output->isActive()) {
            qCWarning(lcTlOutput) << "Failed to enable output" << output->output()->name();
            continue;
        }

        if (auto *layout = m_rootContainer->outputLayout();
            output->isSource()
            && layout
            && !layout->outputs().contains(output->output())) {
            layout->autoAdd(output->output());
        }
    }
}

bool OutputManager::isOutputAvailable(const QString &uuid) const
{
    Output *output = findOutputByUuid(uuid);
    return output && output->isActive() && !isLidDisabledBuiltIn(output);
}

QList<OutputGroupMemberInfo> OutputManager::outputGroupMembers() const
{
    QList<OutputGroupMemberInfo> members;
    for (auto *output : std::as_const(m_outputs)) {
        if (!output || !output->output()) {
            continue;
        }
        // Use loaded values or the in-memory defaults once initialization finishes.
        auto *config = output->config();
        if (!configurationReady(config)) {
            continue;
        }
        const QString uuid = config->uuid();
        if (uuid.isEmpty()) {
            // The uuid is assigned from the loaded configuration, so an empty
            // one means the record is not usable yet.
            continue;
        }
        // The overlay carries the last write for this output; the DConfig
        // cache can still hold an older value until the worker echoes it
        // back (which may land out of order).
        if (auto it = m_groupMembership.constFind(uuid); it != m_groupMembership.cend()) {
            members.append(it.value());
        } else {
            members.append({ uuid, config->groupName(), config->joinTime(), config->lastSetSourceTime() });
        }
    }
    return members;
}

void OutputManager::writeOutputGroupMembership(const QString &uuid,
                                               const QString &groupName,
                                               qlonglong joinTime,
                                               qlonglong lastSetSourceTime)
{
    Output *output = findOutputByUuid(uuid);
    if (!output || !output->output()) {
        qCWarning(lcTlOutput) << "Cannot persist output group membership of unknown output" << uuid
                              << "group:" << groupName;
        return;
    }
    auto *config = output->config();
    if (!configurationReady(config)) {
        qCWarning(lcTlOutput) << "Cannot persist output group membership before the output"
                              << "configuration initialization finishes, uuid:" << uuid
                              << "group:" << groupName;
        return;
    }
    config->setGroupName(groupName);
    config->setJoinTime(joinTime);
    config->setLastSetSourceTime(lastSetSourceTime);
    m_groupMembership.insert(uuid, { uuid, groupName, joinTime, lastSetSourceTime });
}

Output *OutputManager::findOutputByUuid(const QString &uuid) const
{
    if (uuid.isEmpty()) {
        return nullptr;
    }

    for (auto *output : std::as_const(m_outputs)) {
        if (output && output->output() && output->uuid() == uuid) {
            return output;
        }
    }
    return nullptr;
}

void OutputManager::notifyOutputGroupsChanged()
{
    if (!m_outputGroupManager) {
        return;
    }

    // Availability changes are reported by the protocol owner, which then asks
    // us to apply the resulting effective group state.
    QMetaObject::invokeMethod(
        this,
        [this] {
            if (m_outputGroupManager) {
                m_outputGroupManager->notifyOutputAvailabilityChanged();
            }
        },
        Qt::QueuedConnection);
}

// Turns the mirror at INDEX back into a normal output. The replacement is
// created synchronously (not deleteLater) on purpose: the mirror and its
// replacement share one WOutputViewport, and the mirror's hardware layers stay
// attached to it until the old object is gone, which makes waylib assert when
// the new item re-attaches them. Disable first, so the layers are detached
// while the mirror still owns the viewport.
Output *OutputManager::convertMirrorToNormal(int index)
{
    if (index < 0 || index >= m_outputs.size()) {
        return nullptr;
    }

    Output *output = m_outputs.at(index);
    if (!output || !output->output() || output->isSource()) {
        return output;
    }

    auto *woutput = output->output();
    const bool wasActive = output->isActive();
    const bool restoreActive = wasActive && !isLidDisabledBuiltIn(output);
    if (wasActive) {
        output->deactivate();
    }

    // Leaving the container drops the layout entry and creating the normal
    // output puts it back at an automatic position. Restore the configured one
    // before the state is saved, otherwise copy mode would rewrite the
    // arrangement the user made for that output.
    auto *config = output->config();
    const bool hasSavedPosition = configurationReady(config)
        && (!config->xIsDefaultValue() || !config->yIsDefaultValue());
    const QPoint savedPosition(static_cast<int>(hasSavedPosition ? config->x() : 0),
                               static_cast<int>(hasSavedPosition ? config->y() : 0));

    m_outputs.removeAt(index);
    removeFromRootContainer(output);
    // The mirror is destroyed synchronously below; its destructor detaches every
    // window that still points at it.
    delete output;

    Output *replacement = createNormalOutput(woutput);
    m_outputs.insert(index, replacement);
    // Only an enabled output enters the layout, matching what the
    // output-management apply does for a disabled head: a disabled output must
    // not publish a wl_output global (layout membership drives it) nor take
    // part in the workspace geometry.
    registerOutput(replacement, restoreActive);
    // Keep the desktop membership the output had. activate() also brings the panel
    // that deactivate() switched off back up, and a mirror that was asleep comes
    // back awake: leaving copy mode is the user turning the screen back into a
    // desktop head, so restoring the off state would only add a second commit
    // whose sole effect is the panel blinking off again.
    if (restoreActive) {
        replacement->activate();
    }
    if (hasSavedPosition) {
        if (auto *layout = m_rootContainer->outputLayout();
            layout && layout->outputs().contains(woutput)) {
            layout->move(woutput, savedPosition);
        }
    }
    saveCurrentConfig(replacement);
    return replacement;
}

// Reconciles the Output objects with the effective state of every output
// group: a group source is a normal output, its effective mirrors are copy
// outputs of that source. Outputs no group claims stay normal extension
// outputs.
//
// Known deviation from the XML: mirror outputs still expose a wl_output while
// copy mode is engaged. The protocol describes the source as the only output
// exposing a wl_output; that behaviour is tracked separately and is not part of
// this change.
void OutputManager::applyOutputGroups()
{
    if (!m_outputGroupManager || !m_initialOutputScanFinished) {
        return;
    }
    if (m_applyingOutputGroups) {
        // A request that arrives while a reconcile is running must not be
        // dropped: it may be based on an effective state this pass did not see.
        m_groupsDirty = true;
        return;
    }
    if (m_pendingOutputConfig.config || m_inFlightOutputCommits > 0) {
        // An output configuration is being applied: its commit jobs hold the
        // viewports of the outputs that were just converted back to normal.
        // Rebuilding them now would destroy those helpers and lose the jobs,
        // so re-apply once the last job finished.
        m_groupsDirty = true;
        return;
    }
    m_applyingOutputGroups = true;
    PlacementInhibitor placementInhibitor(this);
    const QScopeGuard resetGuard([this] {
        m_applyingOutputGroups = false;
    });

    const auto groups = m_outputGroupManager->effectiveGroups();
    QHash<QString, QString> desiredMirrors; // mirror uuid -> source uuid
    QStringList desiredSources;
    for (const auto &group : std::as_const(groups)) {
        if (group.sourceUuid.isEmpty()) {
            continue;
        }
        if (isLidDisabledBuiltIn(findOutputByUuid(group.sourceUuid))) {
            continue;
        }
        desiredSources.append(group.sourceUuid);
        for (const auto &mirrorUuid : std::as_const(group.mirrorUuids)) {
            Output *mirror = findOutputByUuid(mirrorUuid);
            if (mirror && isLidDisabledBuiltIn(mirror)) {
                continue;
            }
            desiredMirrors.insert(mirrorUuid, group.sourceUuid);
        }
    }

    // First turn every output that should not be a mirror into a normal output,
    // so that a mirror can never keep a proxy that is about to be recreated
    // and any promoted source becomes isSource() before entering m_outputLayout.
    QList<QPointer<Output>> convertedFromMirror;
    for (int i = 0; i < m_outputs.size(); ++i) {
        Output *output = m_outputs.at(i);
        if (!output || !output->output()) {
            continue;
        }

        const auto mirrorIt = desiredMirrors.constFind(output->uuid());
        if (!output->isSource()) {
            Output *desiredSource = mirrorIt == desiredMirrors.cend()
                ? nullptr
                : findOutputByUuid(mirrorIt.value());
            if (desiredSource && output->proxyOutput() == desiredSource) {
                continue;
            }

            if (Output *normal = convertMirrorToNormal(i)) {
                convertedFromMirror.append(normal);
            }
        }
    }

    // Group sources are always available (the protocol filtered them), make
    // sure they are enabled and present in the layout.
    for (const auto &uuid : std::as_const(desiredSources)) {
        Output *source = findOutputByUuid(uuid);
        if (!source || !source->output() || isLidDisabledBuiltIn(source)) {
            continue;
        }
        if (!source->isActive()) {
            source->activate();
        }
        if (auto *layout = m_rootContainer->outputLayout();
            source->isSource()
            && source->isActive()
            && layout
            && !layout->outputs().contains(source->output())) {
            layout->autoAdd(source->output());
        }
    }

    // Then create a copy output for every effective mirror. Mirrors that pass A
    // already kept are not touched again.
    for (int i = 0; i < m_outputs.size(); ++i) {
        Output *output = m_outputs.at(i);
        if (!output || !output->output() || !output->isSource()
            || isLidDisabledBuiltIn(output)) {
            continue;
        }

        const auto mirrorIt = desiredMirrors.constFind(output->uuid());
        if (mirrorIt == desiredMirrors.cend()) {
            continue;
        }

        Output *source = findOutputByUuid(mirrorIt.value());
        if (!source || isLidDisabledBuiltIn(source)) {
            continue;
        }

        auto *woutput = output->output();
        if (m_rootContainer->primaryOutput() == output) {
            if (m_mirrorDelegatedPrimaryId.isEmpty()) {
                m_mirrorDelegatedPrimaryId = output->getOutputId();
            }
            // Temporarily delegate primary to this group's source without changing
            // primaryOutputId, before removeFromRootContainer() falls back to an unrelated screen.
            setPrimaryOutput(source, /*updateDconfig=*/false);
        }
        m_outputs.removeAt(i);
        removeFromRootContainer(output);
        // Move the windows before invalidate() clears the wrapper's surface list.
        const auto owned = output->surfaces();
        m_rootContainer->moveSurfacesToOutput(owned, source, output);
        // Detach the old viewport before creating the mirror one, so the render
        // window never holds two viewports for the same WOutput.
        output->invalidate();
        Output *replacement = createCopyOutput(woutput, source);
        // The mirror's viewport may already have re-registered the output in
        // the layout while the QML item was created.
        removeFromRootContainer(woutput);
        m_outputs.insert(i, replacement);
        // Mirror outputs stay out of m_outputLayout so the cursor and windows
        // cannot move into the mirrored screen's former extension region.
        registerOutput(replacement, false);
        replacement->activate();
        output->deleteLater();
    }

    // A mirror can never be the primary output. The pointer is guarded because
    // the loops above replace output objects and the container may still hold
    // the one it removed.
    QPointer<Output> primary = m_rootContainer->primaryOutput();
    if (!primary || !m_outputs.contains(primary) || !primary->isSource()) {
        const auto surfaces = primary ? workspaceSurfaces(primary) : QList<SurfaceWrapper *>();
        Output *fallback = findOutputByUuid(desiredSources.value(0));
        if (!fallback) {
            for (auto *candidate : std::as_const(m_outputs)) {
                if (candidate && candidate->isSource() && candidate->isActive()
                    && !isLidDisabledBuiltIn(candidate)) {
                    fallback = candidate;
                    break;
                }
            }
        }
        if (fallback) {
            setPrimaryOutput(fallback);
            if (!surfaces.isEmpty()) {
                moveSurfaces(surfaces, fallback, primary);
            }
        }
    }

    const QString configuredPrimaryId =
        configurationReady(m_config) ? m_config->primaryOutputId() : QString();
    const QString desiredPrimaryId = !m_mirrorDelegatedPrimaryId.isEmpty()
        ? m_mirrorDelegatedPrimaryId
        : configuredPrimaryId;
    if (!desiredPrimaryId.isEmpty()) {
        Output *desiredPrimary = findOutputById(desiredPrimaryId);
        if (desiredPrimary && desiredPrimary->isActive()) {
            if (!desiredPrimary->isSource()) {
                Output *groupSource = desiredPrimary->proxyOutput();
                if (groupSource && groupSource->isSource() && groupSource->isActive()) {
                    if (m_mirrorDelegatedPrimaryId.isEmpty()) {
                        m_mirrorDelegatedPrimaryId = desiredPrimaryId;
                    }
                    setPrimaryOutput(groupSource, /*updateDconfig=*/false);
                }
            } else if (m_mirrorDelegatedPrimaryId == desiredPrimaryId
                       || convertedFromMirror.contains(QPointer<Output>(desiredPrimary))) {
                setPrimaryOutput(desiredPrimary, /*updateDconfig=*/false);
                if (m_mirrorDelegatedPrimaryId == desiredPrimaryId) {
                    m_mirrorDelegatedPrimaryId.clear();
                }
            }
        }
    }

    if (m_lidClosed && m_rootContainer->primaryOutput()) {
        QList<SurfaceWrapper *> surfaces;
        for (auto *output : std::as_const(m_outputs)) {
            if (isLidDisabledBuiltIn(output))
                surfaces.append(workspaceSurfaces(output));
        }
        if (!surfaces.isEmpty())
            moveSurfaces(surfaces, m_rootContainer->primaryOutput(), nullptr);
    }

    const bool copyActive = !desiredMirrors.isEmpty();

    const Mode newMode = copyActive ? Mode::Copy : Mode::Extension;
    if (m_mode != newMode) {
        m_mode = newMode;
        Q_EMIT modeChanged();
    }

    // A reconcile requested while this pass was running is re-run now instead
    // of being lost. The notification is queued, so the pass flag is already
    // cleared when it arrives.
    if (m_groupsDirty) {
        m_groupsDirty = false;
        notifyOutputGroupsChanged();
    }
}

void OutputManager::restoreExtensionModeFromConfig()
{
    if (m_outputs.isEmpty()) {
        return;
    }

    // Restore the available outputs without changing the saved single-output selection.
    // The connected outputs may only represent a temporary topology.
    m_mode = Mode::Extension;
    Q_EMIT modeChanged();

    for (auto *outputObject : std::as_const(m_outputs)) {
        if (!outputObject || !outputObject->output()
            || isLidDisabledBuiltIn(outputObject)) {
            continue;
        }

        outputObject->activate();
        if (auto *layout = m_rootContainer->outputLayout();
            outputObject->isSource()
            && outputObject->isActive()
            && layout
            && !layout->outputs().contains(outputObject->output())) {
            layout->autoAdd(outputObject->output());
        }

        if (outputObject->isSource() && configurationReady(outputObject->config())) {
            restoreExtensionOutput(outputObject);
        }
    }

    Output *primaryOutput = findOutputById(m_config->primaryOutputId());
    if (!primaryOutput || !primaryOutput->isSource() || !primaryOutput->isActive()
        || isLidDisabledBuiltIn(primaryOutput)) {
        primaryOutput = findFirstAvailableOutput(nullptr);
    }
    setPrimaryOutput(primaryOutput);
    const auto surfaces = workspaceSurfaces();
    if (primaryOutput && !surfaces.isEmpty()) {
        moveSurfaces(surfaces, primaryOutput, nullptr);
    }
}

void OutputManager::restoreExtensionOutput(Output *outputObject)
{
    if (!outputObject || !outputObject->output()
        || !outputObject->isSource()
        || !m_outputs.contains(outputObject)
        || isLidDisabledBuiltIn(outputObject)) {
        return;
    }

    auto *output = outputObject->output();
    auto *config = outputObject->config();
    const bool saved = hasSavedOutputState(config);
    const auto *preferred = wlr_output_preferred_mode(output->handle());
    const int width = saved ? static_cast<int>(config->width())
                            : (preferred ? preferred->width : output->handle()->width);
    const int height = saved ? static_cast<int>(config->height())
                             : (preferred ? preferred->height : output->handle()->height);
    const int refresh = saved ? static_cast<int>(config->refresh())
                              : (preferred ? preferred->refresh : output->handle()->refresh);
    const double scale = config->scale();
    const qlonglong transform = config->transform();
    if (width <= 0 || height <= 0 || refresh <= 0 || scale <= 0.0
        || transform < WL_OUTPUT_TRANSFORM_NORMAL
        || transform > WL_OUTPUT_TRANSFORM_FLIPPED_270) {
        qCWarning(lcTlOutput) << "Ignoring invalid saved extension state for"
                              << output->name();
        return;
    }

    if (auto *layout = m_rootContainer->outputLayout();
        layout && layout->outputs().contains(output)) {
        const QPoint position = saved
            ? QPoint(static_cast<int>(config->x()), static_cast<int>(config->y()))
            : (m_session ? m_session->outputManager()->defaultPosition(outputObject).toPoint() : QPoint());
        layout->move(output, position);
    }

    if (!applySavedOutputState(outputObject,
                               width,
                               height,
                               refresh,
                               transform,
                               scale,
                               config->adaptiveSyncEnabled(),
                               false)) {
        qCCritical(lcTlOutput) << "Failed to restore extension state for"
                               << output->name();
        return;
    }
    // applySavedOutputState() stages the state and resizes the item/viewport,
    // including the viewport rotation, before the commit frame is rendered.
}

void OutputManager::setGamma(wlr_gamma_control_manager_v1_set_gamma_event *event)
{
    auto *output = event->output;
    size_t rampSize = 0;
    uint16_t *red = nullptr;
    uint16_t *green = nullptr;
    uint16_t *blue = nullptr;
    wlr_gamma_control_v1 *gammaControl = event->control;
    if (gammaControl) {
        rampSize = gammaControl->ramp_size;
        red = gammaControl->table;
        green = gammaControl->table + gammaControl->ramp_size;
        blue = gammaControl->table + 2 * gammaControl->ramp_size;
    }

    WOutputStateGuard state;
    wlr_color_transform *colorTransform = nullptr;
    if (gammaControl) {
        colorTransform = wlr_color_transform_init_lut_3x1d(
            rampSize, red, green, blue);
        if (!colorTransform) {
            qCWarning(lcTlCore) << "Failed to create color transform for gamma LUT!";
            wlr_gamma_control_v1_send_failed_and_destroy(gammaControl);
            return;
        }
    }
    wlr_output_state_set_color_transform(state.get(), colorTransform);
    wlr_color_transform_unref(colorTransform);
    if (!wlr_output_commit_state(output, state.get())) {
        qCCritical(lcTlCore, "commit failed on output  %s", output->name);
        qCWarning(lcTlCore) << "Failed to set gamma lut!";
        wlr_gamma_control_v1_send_failed_and_destroy(gammaControl);
    }
}

void OutputManager::setPowerMode(wlr_output_power_v1_set_mode_event *event)
{
    auto *woutput = WOutput::fromHandle(event->output);
    Output *output = woutput ? outputFor(woutput) : nullptr;
    if (!output)
        return;

    // DPMS is a power operation, not a topology one: the output keeps its place in
    // the desktop, so nothing here may go through activate()/deactivate() and the
    // output groups and published configuration stay exactly as they are.
    switch (event->mode) {
    case ZWLR_OUTPUT_POWER_V1_MODE_OFF:
        output->setPoweredOn(false);
        break;
    case ZWLR_OUTPUT_POWER_V1_MODE_ON:
        // Powering an output treeland keeps out of the desktop would light a screen
        // nothing renders to, so only a member of the desktop may be woken.
        if (output->isActive())
            output->setPoweredOn(true);
        break;
    }
}

void OutputManager::testOrApplyConfiguration(WOutputManagerV1 *protocol,
                                             wlr_output_configuration_v1 *config,
                                             bool onlyTest)
{
    QList<WOutputState> states = protocol->stateListPending(config);
    for (auto &state : states) {
        Output *output = outputFor(state.output);
        if (output && isLidDisabledBuiltIn(output))
            state.enabled = false;
    }

    const auto enabledOutputCount = std::count_if(
        states.cbegin(), states.cend(), [](const WOutputState &state) { return state.enabled; });
    const bool allEnabledOutputsOverlap = enabledOutputCount > 1
        && std::all_of(states.cbegin(), states.cend(), [](const WOutputState &state) {
               return !state.enabled || (state.x == 0 && state.y == 0);
           });
    const auto currentlyEnabledOutputCount = std::count_if(
        states.cbegin(), states.cend(), [this](const WOutputState &state) {
            Output *output = outputFor(state.output);
            return output && output->isActive();
        });
    const bool expandingFromSingleOutput =
        currentlyEnabledOutputCount == 1 && enabledOutputCount > 1;

    if (m_mode == Mode::Extension
        && (allEnabledOutputsOverlap || expandingFromSingleOutput)) {
        QList<WOutputState> restoredStates = states;
        bool configsValid = true;
        bool hasNonZeroPosition = false;

        for (auto &state : restoredStates) {
            if (!state.enabled) {
                continue;
            }

            Output *output = outputFor(state.output);
            OutputConfig *outputConfig = output ? output->config() : nullptr;
            if (!configurationReady(outputConfig)
                || !hasSavedOutputState(outputConfig)) {
                configsValid = false;
                break;
            }

            const int width = static_cast<int>(outputConfig->width());
            const int height = static_cast<int>(outputConfig->height());
            const int refresh = static_cast<int>(outputConfig->refresh());
            if (width <= 0 || height <= 0 || refresh <= 0) {
                configsValid = false;
                break;
            }

            state.x = static_cast<int32_t>(outputConfig->x());
            state.y = static_cast<int32_t>(outputConfig->y());
            hasNonZeroPosition |= state.x != 0 || state.y != 0;
            state.mode = closestOutputMode(state.output, width, height, refresh);
            if (!state.mode) {
                configsValid = false;
                break;
            }
        }

        if (configsValid && hasNonZeroPosition) {
            states = std::move(restoredStates);
        }
    }

    if (onlyTest) {
        for (const auto &state : std::as_const(states)) {
            if (!testOutputState(state)) {
                protocol->sendTestResult(config, false);
                return;
            }
        }
        protocol->sendTestResult(config, true);
        return;
    }

    if (m_pendingOutputConfig.config) {
        if (m_pendingOutputConfig.protocol)
            m_pendingOutputConfig.protocol->sendResult(m_pendingOutputConfig.config, false);
    }

    // Pre-check the whole configuration before mutating any output, so a single
    // failure rejects the entire configuration instead of leaving outputs
    // half-applied.
    // TODO: wlr_output_test_state() is a per-head probe and cannot catch
    // cross-head constraints (CRTC/bandwidth). Move to a backend-level atomic
    // multi-head test+commit once waylib exposes an equivalent of
    // wlr_output_swapchain_manager_prepare()/wlr_backend_commit(), mirroring
    // sway's apply_resolved_output_configs().
    for (const auto &state : std::as_const(states)) {
        if (!testOutputState(state)) {
            qCWarning(lcTlOutput)
                << "Rejecting output configuration; pre-apply test failed for output"
                << state.output->name();
            protocol->sendResult(config, false);
            return;
        }
    }

    m_pendingOutputConfig.config = config;
    m_pendingOutputConfig.protocol = protocol;
    m_pendingOutputConfig.owner = m_session;

    // In copy mode a mirror head follows its source and is not an independent
    // extension output: changing the source resolution or any per-head setting
    // of a mirror (mode/scale/transform/adaptive-sync, or disabling it) must
    // not tear the whole copy group down and re-create it after the commit.
    // Every effective mirror head is therefore applied in place below
    // (stateless apply): only the fields that actually changed are committed,
    // the head never enters the layout, and a disabled mirror is turned into a
    // normal output for that one head by the group reconcile that follows.
    QSet<WOutput *> statelessMirrors;
    if (m_mode == Mode::Copy) {
        for (const auto &state : std::as_const(states)) {
            Output *outputObject = outputFor(state.output);
            if (!outputObject || outputObject->isSource()
                || !isEffectiveMirrorUuid(outputObject->uuid())) {
                continue;
            }
            statelessMirrors.insert(state.output);
        }
    }

    m_pendingOutputConfig.states = states;
    m_pendingOutputConfig.statelessMirrors = statelessMirrors;
    m_pendingOutputConfig.pendingCommits = 0;
    m_pendingOutputConfig.allSuccess = true;

    // render(viewport, true) commits the scheduled job right away, so all jobs
    // are registered first (see the render pass at the end of this function):
    // a synchronous finish of the first output would otherwise answer the
    // client while later heads still have no job, swallowing their failures.
    QList<WOutputViewport *> viewportsToRender;

    // Inhibit placement before enableAllOutputs() so intermediate layout
    // transitions never trigger spurious restores. Construct
    // the new guard before moving into m_pendingOutputConfig so an existing
    // in-flight inhibitor keeps the inhibit depth >= 1 without firing early.
    PlacementInhibitor next(this);
    m_pendingOutputConfig.placementInhibitor = std::move(next);

    if (m_initialOutputScanFinished && !m_config->singleOutputId().isEmpty()) {
        const QString singleOutputId = m_config->singleOutputId();
        for (const auto &state : std::as_const(states)) {
            if (state.enabled) {
                Output *output = outputFor(state.output);
                if (output && !output->isActive() && output->getOutputId() != singleOutputId) {
                    clearSingleOutputConfig();
                    enableAllOutputs();
                    break;
                }
            }
        }
    }

    // The reconcile runs on every exit path below, so the protocol state can
    // never claim a mirror that is not rendered anymore: a mirror head the
    // client just disabled leaves the effective groups and is turned back into a
    // normal output on its own.
    const QScopeGuard reconcileOnExit([this] { notifyOutputGroupsChanged(); });

    for (const auto &state : std::as_const(states)) {
        Output *outputObject = outputFor(state.output);
        if (!outputObject) {
            continue;
        }
        if (!state.enabled && outputObject->isActive()) {
            onScreenDisabled(outputObject, workspaceSurfaces(outputObject));
        }
    }

    // Commit in two phases: enable first, then disable, so the layout never
    // passes through a state where no output is enabled mid-transition.
    QList<WOutputState> orderedStates = states;
    std::stable_partition(orderedStates.begin(), orderedStates.end(),
                          [](const WOutputState &state) { return state.enabled; });

    for (const auto &state : std::as_const(orderedStates)) {
        const bool statelessMirror = statelessMirrors.contains(state.output);

        Output *output = outputFor(state.output);
        if (!output) {
            continue;
        }
        if (isLidDisabledBuiltIn(output) && !state.enabled && !output->isActive()) {
            // The closed built-in is already in the policy state. Avoid a dark
            // head commit job that has no frame loop to finish it.
            continue;
        }

        WOutputHelper::ExtraState extraState;
        if (statelessMirror) {
            // A mirror that stays a mirror: commit only the fields the client
            // actually changed (mode/scale/transform/adaptive-sync), so the
            // head keeps rendering the source without leaving copy mode.
            if (!mirrorStatelessState(state, extraState)) {
                // Nothing actually changed for this mirror head: no commit
                // needed (also covers a mirror whose handle is already gone).
                continue;
            }
        }

        WOutputViewport *viewport = ownOutputViewport(state.output);
        if (!viewport) {
            answerPendingConfiguration(false);
            return;
        }

        WOutputRenderWindow *renderWindow = viewport->outputRenderWindow();
        if (!renderWindow) {
            qCWarning(lcTlCore) << "No renderWindow for output" << state.output->name();
            answerPendingConfiguration(false);
            return;
        }

        if (state.enabled && !statelessMirror) {
            auto *layout = m_rootContainer->outputLayout();
            if (!layout || !m_rootContainer->outputs().contains(output)) {
                qCWarning(lcTlCore)
                    << "Cannot apply enabled output configuration; output is not in root container"
                    << state.output->name();
                answerPendingConfiguration(false);
                return;
            }
        }

        auto outputHelper = renderWindow->getOutputHelper(viewport);
        if (!outputHelper) {
            qCWarning(lcTlCore) << "No output helper for viewport" << viewport;
            answerPendingConfiguration(false);
            return;
        }

        if (!statelessMirror) {
            wlr_output_state_set_enabled(extraState.get(), state.enabled);
            if (state.enabled) {
                if (state.mode) {
                    wlr_output_state_set_mode(extraState.get(), state.mode);
                } else {
                    wlr_output_state_set_custom_mode(
                        extraState.get(),
                        state.customModeSize.width(),
                        state.customModeSize.height(),
                        state.customModeRefresh);
                }
                wlr_output_state_set_scale(extraState.get(), state.scale);
                // The transform is committed by the rotation animation at its
                // halfway point, together with the viewport rotation.
                wlr_output_state_set_adaptive_sync_enabled(
                    extraState.get(), state.adaptiveSyncEnabled);
            }
        }

        if (!outputHelper->setExtraState(extraState)) {
            qCWarning(lcTlCore) << "Failed to set extra state for output"
                                << state.output->name();
            answerPendingConfiguration(false);
            return;
        }

        if (!statelessMirror) {
            if (state.enabled) {
                // Resize the QML item/viewport now; the rotation animation
                // stages the transform and rotates the viewport at its halfway
                // point (or applies both at once when animations are off).
                output->applyPendingGeometry(false);
                output->rotationOutput(state.transform);
            } else {
                output->applyPendingGeometry();
            }
        } else {
            // Resize the QML item/viewport to the staged mode/scale/transform
            // without the rotation animation (a mirror has no rotation
            // animation; its transform is a panel orientation applied at
            // once). Besides keeping the frame that commits the new state at
            // the right size, this records the new mapping in the Output,
            // which the placement tracker relies on to decide whether restore
            // rects must migrate.
            output->applyPendingGeometry();
        }

        auto pendingConfig = m_pendingOutputConfig.config;
        const auto generation = m_sessionGeneration;
        const bool enabled = state.enabled;
        const QPoint outputPosition(state.x, state.y);
        outputHelper->scheduleCommitJob(
            [self = QPointer<OutputManager>(this),
             pendingConfig,
             generation,
             extraState,
             renderWindow,
             viewport,
             output = QPointer<WOutput>(state.output),
             outputPosition,
             enabled,
             statelessMirror](bool success, WOutputHelper::ExtraState committedExtraState,
                               const wlr_output_state *) {
                if (self) {
                    self->handleOutputCommit(success,
                                             committedExtraState,
                                             pendingConfig,
                                             generation,
                                             extraState,
                                             renderWindow,
                                             viewport,
                                             output,
                                             outputPosition,
                                             enabled,
                                             statelessMirror);
                }
            },
            WOutputHelper::AfterCommitStage);
        m_pendingOutputConfig.pendingCommits++;
        m_inFlightOutputCommits++;
        renderWindow->scheduleFrame(viewport);

        if (state.enabled && !state.output->isEnabled()) {
            viewportsToRender.append(viewport);
        }
    }

    for (auto *viewport : std::as_const(viewportsToRender)) {
        if (auto *renderWindow = viewport->outputRenderWindow()) {
            renderWindow->render(viewport, true);
        }
    }

    if (m_pendingOutputConfig.config == config && m_pendingOutputConfig.pendingCommits == 0) {
        // Nothing was scheduled (empty configuration or no matching output), so
        // no commit callback will ever finish this apply.
        answerPendingConfiguration(true);
    }
}

void OutputManager::onOutputCommitFinished(wlr_output_configuration_v1 *config,
                                           bool success)
{
    if (!config || config != m_pendingOutputConfig.config || m_pendingOutputConfig.owner != m_session) {
        return;
    }

    if (!success) {
        m_pendingOutputConfig.allSuccess = false;
    }

    m_pendingOutputConfig.pendingCommits--;
    if (m_pendingOutputConfig.pendingCommits != 0) {
        return;
    }

    answerPendingConfiguration(m_pendingOutputConfig.allSuccess);
}

void OutputManager::handleOutputCommit(
    bool success,
    WAYLIB_SERVER_NAMESPACE::WOutputHelper::ExtraState committedState,
    wlr_output_configuration_v1 *pendingConfig,
    quint64 generation,
    WAYLIB_SERVER_NAMESPACE::WOutputHelper::ExtraState extraState,
    WAYLIB_SERVER_NAMESPACE::WOutputRenderWindow *renderWindow,
    WAYLIB_SERVER_NAMESPACE::WOutputViewport *viewport,
    QPointer<WAYLIB_SERVER_NAMESPACE::WOutput> output,
    QPoint outputPosition,
    bool enabled,
    bool statelessMirror)
{
    const bool currentRequest = m_sessionGeneration == generation
        && m_pendingOutputConfig.config == pendingConfig
        && m_pendingOutputConfig.owner == m_session;
    // Hardware commits still finish when their requesting Session
    // changes; always retire the shared output-group bookkeeping.
    const bool lastInFlight = (--m_inFlightOutputCommits <= 0);
    if (committedState == extraState) {
        if (success && output) {
            Output *outputObject = outputFor(output);
            const bool lidDisabled =
                outputObject && isLidDisabledBuiltIn(outputObject);
            // A mirror must not enter the layout while copy mode is still
            // active: adding it would transiently publish a wl_output global
            // and let clients race requests against the global's destruction
            // when the copy group is restored. The membership is evaluated on
            // demand, not gated on the pending configuration still being the
            // current one, because a hardware commit can finish after its
            // request has already been superseded. A stateless mirror commit
            // also never changes layout membership, so it is skipped entirely.
            bool isTransientMirror = statelessMirror;
            if (!isTransientMirror) {
                if (outputObject)
                    isTransientMirror = isEffectiveMirrorUuid(outputObject->uuid());
            }
            // This is where desktop membership follows the protocol: a head the
            // client disabled leaves it, a head it enabled enters it. Done before
            // the layout updates below, so they see the new membership.
            //
            // Only a committed enabled bit may move it: a stateless mirror commit
            // can carry just mode/scale/transform, and the request's enabled value
            // is not the hardware's then. Reading the committed state instead of
            // the captured request also means a superseded apply cannot write a
            // stale value: WOutputHelper::commit() drains its after-commit jobs
            // inside the commit that produced committedState, so the state checked
            // above is the newest one to reach the hardware.
            if (committedState->committed & WLR_OUTPUT_STATE_ENABLED) {
                if (outputObject) {
                    if (lidDisabled && committedState->enabled)
                        outputObject->deactivate();
                    outputObject->setActive(committedState->enabled && !lidDisabled);
                }
            }
            auto *layout = m_rootContainer->outputLayout();
            bool effectiveEnabled = enabled;
            if (committedState->committed & WLR_OUTPUT_STATE_ENABLED)
                effectiveEnabled = committedState->enabled;
            effectiveEnabled &= !lidDisabled;
            if (layout && effectiveEnabled && !isTransientMirror
                && !layout->outputs().contains(output)) {
                layout->add(output, outputPosition);
            } else if (layout && effectiveEnabled && !isTransientMirror
                       && layout->outputs().contains(output)) {
                layout->move(output, outputPosition);
            } else if (layout && !effectiveEnabled
                       && layout->outputs().contains(output)) {
                layout->remove(output);
            }
        }
        if (!success && output) {
            // The staged state was dropped, so the geometry applied before the
            // commit no longer matches the output. extraState is already
            // cleared here, so this reads the committed values. A mode-only
            // mirror staged its geometry too (without rotating the viewport),
            // so it needs the same resync.
            if (auto *outputObject = outputFor(output))
                outputObject->applyPendingGeometry();
        }
        if (currentRequest)
            onOutputCommitFinished(pendingConfig, success);
        if (success && committedState) {
            const bool wasStateOnlyCommit =
                (committedState->committed
                 & (WLR_OUTPUT_STATE_MODE | WLR_OUTPUT_STATE_SCALE
                    | WLR_OUTPUT_STATE_TRANSFORM | WLR_OUTPUT_STATE_ENABLED))
                && !(committedState->committed & WLR_OUTPUT_STATE_BUFFER);
            const bool isDisable =
                (committedState->committed & WLR_OUTPUT_STATE_ENABLED)
                && !committedState->enabled;
            if (wasStateOnlyCommit && !isDisable) {
                renderWindow->scheduleFrame(viewport);
            }
        }
    } else {
        qCWarning(lcTlCore)
            << "Commit callback received unexpected state pointer!"
            << "Expected:" << extraState.get()
            << "Got:" << committedState.get();
        if (currentRequest)
            onOutputCommitFinished(pendingConfig, false);
    }

    if (lastInFlight && m_groupsDirty) {
        // Recompute instead of applying the cached effective state:
        // the commit that just finished may have changed whether an
        // output is available (e.g. the client disabled a mirror
        // through wlr-output-management).
        m_groupsDirty = false;
        notifyOutputGroupsChanged();
    }
}

void OutputManager::answerPendingConfiguration(bool ok)
{
    if (!m_pendingOutputConfig.config) {
        return;
    }
    for (auto &state : m_pendingOutputConfig.states) {
        Output *output = outputFor(state.output);
        if (output && isLidDisabledBuiltIn(output))
            state.enabled = false;
    }

    if (ok) {
        storeSingleOutputConfig();

        const auto enabledOutputCount = std::count_if(
            m_pendingOutputConfig.states.cbegin(),
            m_pendingOutputConfig.states.cend(),
            [](const WOutputState &state) { return state.enabled; });

        for (const WOutputState &state : std::as_const(m_pendingOutputConfig.states)) {
            auto *output = outputFor(state.output);
            if (!output || !output->output()) {
                continue;
            }
            if (state.enabled) {
                onScreenEnabled(output);
            }

            auto *outputConfig = output->config();
            const bool statelessMirror =
                m_pendingOutputConfig.statelessMirrors.contains(state.output);
            const bool preservePosition = state.enabled && enabledOutputCount == 1;
            if (!state.enabled || !outputConfig) {
                continue;
            }
            // A stateless mirror is not in the layout, so its position is
            // meaningless and must not be persisted from the submitted state.
            if (!preservePosition && !statelessMirror) {
                outputConfig->setX(state.x);
                outputConfig->setY(state.y);
            }
            // A pending state may omit the mode (meaning "leave it alone");
            // never persist a zero size in that case.
            if (state.mode
                || (state.customModeSize.width() > 0
                    && state.customModeSize.height() > 0)) {
                outputConfig->setWidth(
                    state.mode ? state.mode->width : state.customModeSize.width());
                outputConfig->setHeight(
                    state.mode ? state.mode->height : state.customModeSize.height());
                const int refresh = state.mode
                    ? state.mode->refresh
                    : (state.customModeRefresh > 0
                           ? state.customModeRefresh
                           : output->output()->handle()->refresh);
                outputConfig->setRefresh(refresh);
            }
            outputConfig->setTransform(static_cast<int>(state.transform));
            outputConfig->setScale(state.scale);
            outputConfig->setAdaptiveSyncEnabled(state.adaptiveSyncEnabled);
        }
    }

    if (m_pendingOutputConfig.protocol)
        m_pendingOutputConfig.protocol->sendResult(m_pendingOutputConfig.config,
                                                   ok,
                                                   m_pendingOutputConfig.states);
    auto placementInhibitor = std::move(m_pendingOutputConfig.placementInhibitor);
    m_pendingOutputConfig = {};
    placementInhibitor.reset();
    Q_EMIT configurationChanged();

    // Even a failed apply may have disabled outputs while copy mode was already
    // torn down; re-applying the groups keeps the reported state truthful.
    notifyOutputGroupsChanged();
}

bool OutputManager::restoreConfiguredSingleOutput(const QList<SurfaceWrapper *> &surfaces, bool updatePrimaryOutputConfig)
{
    if (!m_rootContainer || m_config->singleOutputId().isEmpty()) {
        return false;
    }

    Output *singleOutput = findOutputById(m_config->singleOutputId());
    if (!singleOutput) {
        qCWarning(lcTlOutput) << "Cannot restore single-output display: output is not available"
                              << m_config->singleOutputId();
        return false;
    }
    if (isLidDisabledBuiltIn(singleOutput)) {
        return false;
    }

    for (auto *output : std::as_const(m_rootContainer->outputs())) {
        if (!output || !output->output()) {
            continue;
        }
        if (output == singleOutput) {
            if (!output->isActive()) {
                output->activate();
            }
            if (auto *layout = m_rootContainer->outputLayout();
                output->isActive()
                && layout
                && !layout->outputs().contains(output->output())) {
                layout->autoAdd(output->output());
            }
            continue;
        }
        // A non-selected output leaves the desktop, so deactivate() also drops it
        // from the layout below.
        output->deactivate();
        if (auto *layout = m_rootContainer->outputLayout();
            !output->isActive()
            && layout
            && layout->outputs().contains(output->output())) {
            layout->remove(output->output());
        }
    }

    setPrimaryOutput(singleOutput, updatePrimaryOutputConfig);
    m_rootContainer->moveSurfacesToOutput(surfaces, singleOutput, nullptr);
    return true;
}

void OutputManager::clearSingleOutputConfig()
{
    m_config->setSingleOutputId(QString());
}

void OutputManager::storeSingleOutputConfig()
{
    if (m_lidClosed) {
        return;
    }

    QString singleOutputId;
    int enabledOutputCount = 0;
    if (m_rootContainer) {
        for (auto *output : std::as_const(m_rootContainer->outputs())) {
            if (!output || !output->isActive()) {
                continue;
            }

            enabledOutputCount++;
            if (enabledOutputCount == 1) {
                singleOutputId = output->getOutputId();
            } else {
                singleOutputId.clear();
                break;
            }
        }
    }

    m_config->setSingleOutputId(singleOutputId);
}

Output *OutputManager::findFirstAvailableOutput(Output *excludeOutput) const
{
    if (!m_rootContainer) {
        return nullptr;
    }

    const auto &outputs = m_rootContainer->outputs();
    for (auto *output : std::as_const(outputs)) {
        if (output != excludeOutput && output && output->isSource()
            && output->isActive() && !isLidDisabledBuiltIn(output)) {
            return output;
        }
    }

    return nullptr;
}

void OutputManager::switchPrimaryOutput(Output *from,
                                        Output *to,
                                        const QList<SurfaceWrapper *> &surfaces)
{
    if (!m_rootContainer || !to) {
        return;
    }

    setPrimaryOutput(to);
    m_rootContainer->moveSurfacesToOutput(surfaces, to, from);
}

void OutputManager::onScreenAdded(Output *output, const QList<SurfaceWrapper *> &surfaces)
{
    if (isLidDisabledBuiltIn(output)) {
        return;
    }
    if (output->getOutputId() == m_config->singleOutputId()) {
        restoreConfiguredSingleOutput(surfaces);
        return;
    }

    if (!output->isActive())
        return;

    auto *primary = m_rootContainer->primaryOutput();
    if (output->getOutputId() == m_config->primaryOutputId()
        || (primary && !primary->isActive())) {
        setPrimaryOutput(output);
    }
}

bool OutputManager::onScreenRemoved(Output *output,
                                    const QList<SurfaceWrapper *> &surfaces)
{
    if (!output || !m_rootContainer) {
        return false;
    }

    if (output->getOutputId() == m_config->singleOutputId()) {
        return true;
    }

    // Windows of the removed screen move to the primary that is left. This must not
    // depend on whether the removed screen was the primary: with other outputs still
    // around, the primary has already moved to one of them and the windows have to
    // follow it, or they end up outside every visible screen.
    if (auto *primaryOutput = m_rootContainer->primaryOutput()) {
        m_rootContainer->moveSurfacesToOutput(surfaces, primaryOutput, output);
    }
    return false;
}

void OutputManager::onScreenDisabled(Output *output,
                                     const QList<SurfaceWrapper *> &surfaces)
{
    if (!output || !m_rootContainer) {
        return;
    }

    const bool isCurrentPrimary = (m_rootContainer->primaryOutput() == output);

    if (isCurrentPrimary) {
        if (auto *nextPrimary = findFirstAvailableOutput(output)) {
            switchPrimaryOutput(output, nextPrimary, surfaces);
        } else {
            setPrimaryOutput(nullptr);
        }
    } else if (!isCurrentPrimary) {
        if (auto *primaryOutput = m_rootContainer->primaryOutput()) {
            m_rootContainer->moveSurfacesToOutput(surfaces, primaryOutput, output);
        }
    }

    notifyOutputGroupsChanged();
}

void OutputManager::onScreenEnabled(Output *output)
{
    if (isLidDisabledBuiltIn(output)) {
        return;
    }
    if (m_mode == Mode::Extension && outputMatchesId(output, m_config->primaryOutputId())
        && m_rootContainer->primaryOutput() != output) {
        setPrimaryOutput(output);
    }
}
