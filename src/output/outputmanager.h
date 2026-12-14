// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QObject>
#include <QPointer>
#include <QPoint>
#include <QList>
#include <QMap>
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
                           QObject *parent = nullptr);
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
    bool onScreenRemoved(Output *output,
                         const QList<SurfaceWrapper *> &surfaces,
                         bool wasPrimary);
    void onScreenDisabled(Output *output, const QList<SurfaceWrapper *> &surfaces);
    void onScreenEnabled(Output *output);

    bool restoreConfiguredSingleOutput(const QList<SurfaceWrapper *> &surfaces, bool updatePrimaryOutputConfig = false);
    void storeSingleOutputConfig();
    void clearSingleOutputConfig();
    // Converts every mirror output back to a normal output; used before the
    // output-management protocol reconfigures the outputs itself.
    void deactivateGroupMirrors();
    // Converts the mirror at INDEX back to a normal output. When addToLayout is
    // false the replacement stays out of m_outputLayout (no wl_output global is
    // published) but is still registered in the root container. Copy mode is
    // torn down this way before an output-management apply so a mirror is never
    // transiently exposed while the commit is in flight.
    Output *convertMirrorToNormal(int index, bool addToLayout = true);
    void notifyOutputGroupsChanged();

    Output *createNormalOutput(WAYLIB_SERVER_NAMESPACE::WOutput *output);
    Output *createCopyOutput(WAYLIB_SERVER_NAMESPACE::WOutput *output, Output *proxy);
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
    // True when the submitted state does not change the physical head of an
    // output that is currently a mirror (mode/scale/transform/adaptive-sync all
    // match the committed hardware state). Such heads are skipped by an
    // output-management apply while copy mode stays active, so changing only the
    // source resolution never tears the copy group down.
    bool mirrorStateUnchanged(const WAYLIB_SERVER_NAMESPACE::WOutputState &state) const;
    // True when enabled/scale/transform/adaptive-sync are untouched but the
    // mode differs from the committed one. A mirror in that case is still not
    // torn down: only its framebuffer mode is committed (mode-only apply)
    // while it keeps following its source.
    bool mirrorModeOnlyChanged(const WAYLIB_SERVER_NAMESPACE::WOutputState &state) const;
    // enabled/scale/transform/adaptive-sync compared against the committed
    // hardware state; shared by mirrorStateUnchanged() and
    // mirrorModeOnlyChanged().
    bool mirrorAuxStateUnchanged(const WAYLIB_SERVER_NAMESPACE::WOutputState &state) const;
    bool ensureInRootContainer(Output *output);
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
                            bool modeOnlyMirror = false);
    int indexOf(WAYLIB_SERVER_NAMESPACE::WOutput *output) const;
    Output *findOutputByName(const QString &name) const;
    Output *findOutputById(const QString &id) const;
    void allowNonDrmOutputAutoChangeMode(WAYLIB_SERVER_NAMESPACE::WOutput *output);
    void enableAllOutputs();
    void restoreExtensionModeFromConfig();
    void finishInitialOutputScanIfReady();
    Output *findFirstAvailableOutput(Output *excludeOutput) const;
    void markScreenAsPrimaryIntent(Output *output);
    void restoreScreenAsPrimary(Output *output);
    void switchPrimaryOutput(Output *from, Output *to, const QList<SurfaceWrapper *> &surfaces);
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
    QMap<QString, bool> m_primaryRestoreIntents;
    QString m_mirrorDelegatedPrimaryId;
    QList<Output *> m_outputs;
    QList<WAYLIB_SERVER_NAMESPACE::WOutput *> m_initialOutputs;
    QMap<WAYLIB_SERVER_NAMESPACE::WOutput *, OutputConfig *> m_pendingOutputs;
    QSet<wlr_output *> m_powerOffOutputs;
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
        // Mirror heads skipped by an apply while copy mode stays active: their
        // physical state was not touched, so their persisted config must not be
        // rewritten either.
        QSet<WAYLIB_SERVER_NAMESPACE::WOutput *> skippedMirrors;
        // Mirror heads whose mode-only change is applied while copy mode stays
        // active; their persisted config is rewritten (new mode) but position/
        // scale/transform/adaptive-sync stay untouched.
        QSet<WAYLIB_SERVER_NAMESPACE::WOutput *> modeOnlyMirrors;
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
