// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QObject>
#include <QPointer>
#include <QPoint>
#include <QHash>
#include <QList>
#include <QMap>
#include <QRect>
#include <QSet>
#include <QString>
#include <QStringList>

#include "modules/output-group/outputgroupmanagerinterfacev1.h"

#include <woutputmanagerv1.h>
#include <woutputhelper.h>
#include <wglobal.h>

#include <memory>
#include <optional>

class Output;
class OutputConfig;
class OutputGroupManagerInterfaceV1;
class PlacementTracker;
class RootSurfaceContainer;
class SessionManager;
class SurfaceWrapper;
class TreelandConfig;
class Session;
class WallpaperManager;
class WaylandServer;
class Workspace;
struct wlr_output;
struct wlr_gamma_control_manager_v1;
struct wlr_gamma_control_manager_v1_set_gamma_event;
struct wlr_output_power_manager_v1;
struct wlr_output_power_v1_set_mode_event;

WAYLIB_SERVER_BEGIN_NAMESPACE
class WOutput;
class WBackend;
class WListenerOwner;
class WOutputRenderWindow;
class WOutputViewport;
class WXdgOutputManager;
WAYLIB_SERVER_END_NAMESPACE

class OutputManager
    : public QObject
    , public OutputGroupHost
{
    Q_OBJECT
public:
    enum class Mode
    {
        Extension,
        Copy
    };

    explicit OutputManager(RootSurfaceContainer *rootContainer,
                           TreelandConfig *config,
                           WAYLIB_SERVER_NAMESPACE::WOutputRenderWindow *renderWindow,
                           WaylandServer *server);
    ~OutputManager() override;

    QList<Output *> activeLayoutOutputs() const;
    QString outputLayoutId() const;
    Output *findActiveOutput(const QString &outputId, const QRectF &preferredGeometry = QRectF()) const;

    Mode mode() const;
    // The cursor placement belongs to the startup: before the initial output scan
    // finishes the primary output is only the first one reported, not the
    // configured one.
    bool initialOutputScanFinished() const { return m_initialOutputScanFinished; }
    void setBackend(WAYLIB_SERVER_NAMESPACE::WBackend *backend);
    void setOutputGroupInterface(OutputGroupManagerInterfaceV1 *interface);
    void setGammaControlManager(wlr_gamma_control_manager_v1 *manager);
    void setOutputPowerManager(wlr_output_power_manager_v1 *manager);
    void setXdgOutputManagers(WAYLIB_SERVER_NAMESPACE::WXdgOutputManager *manager,
                              WAYLIB_SERVER_NAMESPACE::WXdgOutputManager *xwaylandManager,
                              SessionManager *sessionManager);
    WAYLIB_SERVER_NAMESPACE::WXdgOutputManager *xwaylandOutputManager() const;

    QList<SurfaceWrapper *> workspaceSurfaces(Output *filterOutput = nullptr) const;
    Output *outputFor(WAYLIB_SERVER_NAMESPACE::WOutput *output) const;
    Output *outputAtCursor() const;
    void setPrimaryOutput(Output *output, bool updateDconfig = false);
    const QList<Output *> &outputs() const;
    void requestAdditionalOutputs();
    void applyMode(Mode mode);
    void wakePoweredOffOutputs();

    void backendStarted();

    // OutputGroupHost
    bool isOutputAvailable(const QString &uuid) const override;
    QList<OutputGroupMemberInfo> outputGroupMembers() const override;
    void writeOutputGroupMembership(const QString &uuid,
                                    const QString &groupName,
                                    qlonglong joinTime,
                                    qlonglong lastSetSourceTime) override;
    void applyOutputGroups() override;

    Output *findOutputByUuid(const QString &uuid) const;

Q_SIGNALS:
    void modeChanged();
    void outputsChanged();
    void configurationChanged();

private Q_SLOTS:
    void continueOutputAdded();

private:
    friend class SessionOutputChannel;
    void selectSession(Session *session);
    void setScale(WAYLIB_SERVER_NAMESPACE::WOutput *output, qreal scale);
    void testOrApplyConfiguration(WAYLIB_SERVER_NAMESPACE::WOutputManagerV1 *protocol,
                                  wlr_output_configuration_v1 *config, bool onlyTest);

    void setGamma(wlr_gamma_control_manager_v1_set_gamma_event *event);
    void setPowerMode(wlr_output_power_v1_set_mode_event *event);
    void outputAdded(WAYLIB_SERVER_NAMESPACE::WOutput *output);
    void outputRemoved(WAYLIB_SERVER_NAMESPACE::WOutput *output);
    void processOutputAdded(WAYLIB_SERVER_NAMESPACE::WOutput *output);
    void onScreenAdded(Output *output, const QList<SurfaceWrapper *> &surfaces);
    bool onScreenRemoved(Output *output, const QList<SurfaceWrapper *> &surfaces);
    void onScreenDisabled(Output *output, const QList<SurfaceWrapper *> &surfaces);
    void onScreenEnabled(Output *output);

    bool restoreConfiguredSingleOutput(const QList<SurfaceWrapper *> &surfaces, bool updatePrimaryOutputConfig = false);
    void storeSingleOutputConfig();
    void clearSingleOutputConfig();
    // Converts the mirror at INDEX back to a normal output. The replacement only
    // enters the layout when the output is enabled, so a disabled output never
    // publishes a wl_output global.
    Output *convertMirrorToNormal(int index);
    void notifyOutputGroupsChanged();

    Output *createNormalOutput(WAYLIB_SERVER_NAMESPACE::WOutput *output);
    Output *createCopyOutput(WAYLIB_SERVER_NAMESPACE::WOutput *output, Output *proxy);
    void registerOutput(Output *output, bool addToLayout);
    Output *createAndRegisterNormalOutput(WAYLIB_SERVER_NAMESPACE::WOutput *output,
                                          bool disabledForSingleOutput,
                                          bool deferEnable = false);
    Output *createAndRegisterMirrorOutput(WAYLIB_SERVER_NAMESPACE::WOutput *output,
                                          Output *source);
    void connectOutputSignals(WAYLIB_SERVER_NAMESPACE::WOutput *output);
    OutputGroupMemberInfo memberInfoFor(OutputConfig *config) const;
    void updateModeFromGroups(const QList<OutputGroupRuntime> &groups);
    // True when uuid is claimed as a mirror by any effective output group right
    // now. Evaluated on demand (not from the pending-config snapshot) so the
    // check stays correct even if the pending configuration was replaced while
    // a hardware commit was still in flight.
    bool isEffectiveMirrorUuid(const QString &uuid) const;
    // Stages into extraState only the fields the submitted state actually
    // changes on a mirror head: mode/scale/transform/adaptive-sync, or the
    // enabled flag when the head is being switched off. Returns true when
    // anything was staged; an unchanged state stages nothing and the head is
    // skipped. The head keeps following its source until the group reconcile
    // reacts to it.
    bool mirrorStatelessState(const WAYLIB_SERVER_NAMESPACE::WOutputState &state,
                              WAYLIB_SERVER_NAMESPACE::WOutputHelper::ExtraState &extraState) const;
    bool ensureInRootContainer(Output *output);
    // Moves the primary output off `output` when it is the current primary.
    // Must run before the per-output surface containers of `output` are torn down.
    void movePrimaryOutputAwayFrom(const Output *output);
    void removeFromRootContainer(Output *output);
    void removeFromRootContainer(WAYLIB_SERVER_NAMESPACE::WOutput *output);
    WAYLIB_SERVER_NAMESPACE::WOutputViewport *ownOutputViewport(
        WAYLIB_SERVER_NAMESPACE::WOutput *output) const;
    // Builds and tests the wlr_output_state for one pending output state without
    // applying anything. Returns false when the state cannot be built or the
    // backend rejects it.
    bool testOutputState(const WAYLIB_SERVER_NAMESPACE::WOutputState &state) const;
    void moveSurfaces(const QList<SurfaceWrapper *> &surfaces,
                      Output *targetOutput,
                      Output *sourceOutput);
    void saveCurrentConfig(Output *output);
    void publishOutput(Output *outputObject);
    void restoreOutputConfig(WAYLIB_SERVER_NAMESPACE::WOutput *output,
                             Output *outputObject);
    void restoreExtensionOutput(Output *outputObject);
    void handleOutputCommit(bool success,
                            WAYLIB_SERVER_NAMESPACE::WOutputHelper::ExtraState committedState,
                            wlr_output_configuration_v1 *pendingConfig,
                            quint64 generation,
                            WAYLIB_SERVER_NAMESPACE::WOutputHelper::ExtraState extraState,
                            WAYLIB_SERVER_NAMESPACE::WOutputRenderWindow *renderWindow,
                            WAYLIB_SERVER_NAMESPACE::WOutputViewport *viewport,
                            QPointer<WAYLIB_SERVER_NAMESPACE::WOutput> output,
                            QPoint outputPosition,
                            bool enabled,
                            bool statelessMirror = false);
    int indexOf(WAYLIB_SERVER_NAMESPACE::WOutput *output) const;
    Output *findOutputByName(const QString &name) const;
    Output *findOutputById(const QString &id) const;
    void allowNonDrmOutputAutoChangeMode(WAYLIB_SERVER_NAMESPACE::WOutput *output);
    void handleModeRequest(WAYLIB_SERVER_NAMESPACE::WOutput *output,
                           const wlr_output_state *state);

    // An output can change its mode list while it stays connected. These pick
    // the mode it uses afterwards, see takeModeForChangedList().
    struct ModeValues {
        int width = 0;
        int height = 0;
        int refresh = 0;
        bool operator==(const ModeValues &) const = default;
    };
    // Layout boxes of all outputs in the layout.
    using LayoutBoxes = QHash<WAYLIB_SERVER_NAMESPACE::WOutput *, QRect>;
    static ModeValues modeValues(const wlr_output_mode *mode);
    LayoutBoxes layoutBoxes() const;
    void reviewChangedModeLists();
    // The mode OUTPUT has to change to, or null to keep the one it has.
    // Settles the pending review of its mode list.
    wlr_output_mode *takeModeForChangedList(WAYLIB_SERVER_NAMESPACE::WOutput *output);
    // OLDDEFAULT is what restoreModeReview() needs if the output refuses MODE.
    bool stageMode(Output *output, wlr_output_mode *mode, const ModeValues &oldDefault);
    void restoreModeReview(WAYLIB_SERVER_NAMESPACE::WOutput *output, const ModeValues &oldDefault);
    void finishModeChange(Output *output, const LayoutBoxes &before);
    bool powerOn(Output *output);
    void enableAllOutputs();
    void restoreExtensionModeFromConfig();
    void finishInitialOutputScanIfReady();
    Output *findFirstAvailableOutput(Output *excludeOutput) const;
    void switchPrimaryOutput(Output *from, Output *to, const QList<SurfaceWrapper *> &surfaces);
    void updateDamageTracking();
    void onPrimaryOutputConfigChanged();
    RootSurfaceContainer *m_rootContainer = nullptr;
    TreelandConfig *const m_config;
    QPointer<Session> m_session;
    quint64 m_sessionGeneration = 0;
    WAYLIB_SERVER_NAMESPACE::WOutputRenderWindow *m_renderWindow = nullptr;
    WAYLIB_SERVER_NAMESPACE::WBackend *m_backend = nullptr;
    WAYLIB_SERVER_NAMESPACE::WXdgOutputManager *m_xwaylandOutputManager = nullptr;
    OutputGroupManagerInterfaceV1 *m_outputGroupManager = nullptr;
    WAYLIB_SERVER_NAMESPACE::WListenerOwner m_gammaControlListenerOwner;
    WAYLIB_SERVER_NAMESPACE::WListenerOwner m_outputPowerListenerOwner;
    WAYLIB_SERVER_NAMESPACE::WListenerOwner m_outputStateListenerOwner;
    Mode m_mode = Mode::Extension;
    // Name of the group created by the menu bar copy-mode toggle, so the
    // toggle only dissolves its own group.
    QString m_menuBarGroupName;
    bool m_applyingOutputGroups = false;
    // A group re-apply was requested while an output-management apply was in
    // flight; it runs once the last commit job finished.
    bool m_groupsDirty = false;
    int m_inFlightOutputCommits = 0;
    // Synchronous view of the output group membership. The generated DConfig
    // wrappers update their cached value immediately on a setter, but the
    // worker thread echoes the stored value back with a queued call that can
    // land out of order and rewind the cache to an older value. Every write
    // goes through here too, so reads observe the last write without waiting
    // for that echo.
    QHash<QString, OutputGroupMemberInfo> m_groupMembership;
    QString m_mirrorDelegatedPrimaryId;
    QList<Output *> m_outputs;
    // Outputs whose mode list changed and whose mode was not reviewed yet, and
    // the preferred mode each output had at its last review.
    QSet<WAYLIB_SERVER_NAMESPACE::WOutput *> m_changedModeLists;
    QHash<WAYLIB_SERVER_NAMESPACE::WOutput *, ModeValues> m_defaultModes;
    QList<WAYLIB_SERVER_NAMESPACE::WOutput *> m_initialOutputs;
    QMap<WAYLIB_SERVER_NAMESPACE::WOutput *, OutputConfig *> m_pendingOutputs;
    bool m_backendStartFinished = false;
    bool m_initialOutputScanFinished = false;
    bool m_finishingInitialScan = false;

    class PlacementInhibitor
    {
    public:
        explicit PlacementInhibitor(OutputManager *owner);
        PlacementInhibitor(const PlacementInhibitor &) = delete;
        PlacementInhibitor &operator=(const PlacementInhibitor &) = delete;
        PlacementInhibitor(PlacementInhibitor &&other) noexcept;
        PlacementInhibitor &operator=(PlacementInhibitor &&other) noexcept;
        ~PlacementInhibitor();

        void release();

    private:
        QPointer<OutputManager> m_owner;
    };

    std::unique_ptr<PlacementTracker> m_placementTracker;

    struct PendingOutputConfig
    {
        wlr_output_configuration_v1 *config = nullptr;
        QPointer<WAYLIB_SERVER_NAMESPACE::WOutputManagerV1> protocol;
        QPointer<Session> owner;
        QList<WAYLIB_SERVER_NAMESPACE::WOutputState> states;
        // Mirror heads whose per-head settings are applied in place while copy
        // mode stays active (stateless apply); their persisted config is
        // rewritten (new mode/scale/transform/adaptive-sync) but the position
        // stays untouched because a mirror is not in the layout.
        QSet<WAYLIB_SERVER_NAMESPACE::WOutput *> statelessMirrors;
        int pendingCommits = 0;
        bool allSuccess = true;
        std::optional<PlacementInhibitor> placementInhibitor;
    };
    PendingOutputConfig m_pendingOutputConfig;

    void onOutputCommitFinished(wlr_output_configuration_v1 *config, bool success);
    // The single exit of an apply: answers the client and stores the applied
    // state. Every path that ends a pending configuration goes through here.
    void answerPendingConfiguration(bool ok);
};
