// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <optional>
#include <utility>
#include "wallpapermanager.h"
#include "wallpaperlauncher.h"
#include "dconfig/dconfigmanager.h"
#include "workspace.h"
#include "modules/wallpaper/wallpapernotifierinterfacev1.h"
#include "treelanduserconfig.hpp"
#include "common/treelandlogging.h"
#include "modules/wallpaper/wallpapershellinterfacev1.h"

#include <QMimeDatabase>
#include <QMimeType>
#include <QFileInfo>
#include <QSet>

#define DEFAULT_WALLPAPER "/usr/share/wallpapers/deepin/deepin-default.jpg"

enum class WallpaperType {
    Image,
    Video,
    Unknown
};

static WallpaperType detectWallpaperType(const QString &path)
{
    if (path.isEmpty())
        return WallpaperType::Unknown;

    static QMimeDatabase db;
    const QMimeType mime = db.mimeTypeForFile(path, QMimeDatabase::MatchContent);
    if (mime.isValid() && mime.name().startsWith("image/")) {
        return WallpaperType::Image;
    }

    if (mime.isValid() && mime.name().startsWith("video/")) {
        return WallpaperType::Video;
    }

    return WallpaperType::Unknown;
}

static void applyDefaultWallpaper(const QString &defaultBackground,
                                  QString &path,
                                  TreelandWallpaperInterfaceV1::WallpaperType &type)
{
    path = defaultBackground;
    const WallpaperType detectedType = detectWallpaperType(path);
    if (detectedType == WallpaperType::Unknown) {
        path = DEFAULT_WALLPAPER;
        type = TreelandWallpaperInterfaceV1::Image;
    } else {
        type = static_cast<TreelandWallpaperInterfaceV1::WallpaperType>(detectedType);
    }
}

static bool validShaderManifest(const QString &source, uint ownerUid)
{
    const QFileInfo manifest(source);
    return manifest.isAbsolute() && manifest.isFile() && manifest.isReadable()
        && manifest.ownerId() == ownerUid;
}

static std::optional<QList<WallpaperOutputConfig>> parseWallpaperConfig(const QString &json, uint ownerUid)
{
    const auto document = QJsonDocument::fromJson(json.toUtf8());
    if (!document.isArray())
        return std::nullopt;

    const auto entries = document.array();
    QList<WallpaperOutputConfig> outputs;
    outputs.reserve(entries.size());
    const auto validate = [ownerUid](QString &source, TreelandWallpaperInterfaceV1::WallpaperType &type) {
        if (type == TreelandWallpaperInterfaceV1::Shader && !validShaderManifest(source, ownerUid)) {
            source = DEFAULT_WALLPAPER;
            type = TreelandWallpaperInterfaceV1::Image;
        }
    };
    for (const auto &entry : entries) {
        auto output = WallpaperOutputConfig::fromJson(entry.toObject());
        validate(output.lockscreenWallpaper, output.lockScreenWallpapertype);
        for (auto &workspace : output.workspaces)
            validate(workspace.desktopWallpaper, workspace.desktopWallpapertype);
        outputs.append(std::move(output));
    }
    return outputs;
}

WallpaperManager::WallpaperManager(TreelandUserConfig *config, Workspace *workspace,
                                   Services services, QObject *parent)
    : QObject(parent)
    , m_config(config)
    , m_workspace(workspace)
    , m_services(std::move(services))
{
    connect(m_workspace, &Workspace::countChanged, this, &WallpaperManager::syncWorkspaceCount);
    connect(m_workspace, &Workspace::workspaceRemoved, this, &WallpaperManager::removeWorkspaceConfig);
    connect(m_workspace, &Workspace::workspaceMoved, this, &WallpaperManager::moveWorkspaceConfig);
    connect(m_config, &TreelandUserConfig::wallpaperConfigChanged,
            this, &WallpaperManager::loadWallpaperConfig);
    connect(m_config, &TreelandUserConfig::configInitializeSucceed,
            this, &WallpaperManager::loadWallpaperConfig);
    connect(m_config, &TreelandUserConfig::configInitializeFailed,
            this, &WallpaperManager::loadWallpaperConfig);
    connect(m_services.factory, &TreelandWallpaperShellInterfaceV1::wallpaperSurfaceAdded,
            this, &WallpaperManager::watchShaderSurface);
}

void WallpaperManager::refresh()
{
    if (!configurationReady(m_config))
        return;
    if (!m_wallpaperConfigUpdated)
        loadWallpaperConfig();
    else
        Q_EMIT updateWallpaper();
}

WallpaperManager::~WallpaperManager()
{

}

WallpaperOutputConfig WallpaperManager::getOutputConfig(Output *output)
{
    return getOutputConfig(output->getOutputId());
}

WallpaperOutputConfig WallpaperManager::getOutputConfig(wlr_output *output)
{
    return getOutputConfig(Output::getOutputId(output));
}

WallpaperOutputConfig WallpaperManager::getOutputConfig(const QString &id)
{
    for (WallpaperOutputConfig output : std::as_const(m_wallpaperConfig)) {
        if (output.outputName == id) {
            return output;
        }
    }

    return WallpaperOutputConfig{};
}

void WallpaperManager::loadWallpaperConfig()
{
    m_wallpaperConfig.clear();
    const auto json = m_config->wallpaperConfig();
    if (json.isEmpty()) {
        defaultWallpaperConfig();
    } else if (auto outputs = parseWallpaperConfig(json, m_services.ownerUid)) {
        m_wallpaperConfig = std::move(*outputs);
        for (auto &outputConfig : m_wallpaperConfig)
            ensureWorkspaceConfigs(outputConfig, resolveWallpaperInfo(outputConfig));
    } else {
        qCCritical(lcTlWallpaper) << "wallpapers config value error: Expected a JSON array, but got something else.";
    }
    m_wallpaperConfigUpdated = true;

    const auto wallpapers = globalValidWallpaper();
    if (auto *notifier = m_services.notifier()) {
        for (auto it = wallpapers.cbegin(); it != wallpapers.cend(); ++it) {
            notifier->sendAdd(it.value(), it.key());
        }
    }

    Q_EMIT updateWallpaper();
}

void WallpaperManager::defaultWallpaperConfig()
{
    Q_ASSERT(m_workspace);
    const QString defaultBackground = m_config->defaultBackground();
    for (Output *output : std::as_const(m_services.outputs())) {
        WallpaperOutputConfig outputConfig;
        applyDefaultWallpaper(defaultBackground,
                              outputConfig.lockscreenWallpaper,
                              outputConfig.lockScreenWallpapertype);
        outputConfig.outputName = output->getOutputId();

        WallpaperInfo defaultWallpaper;
        applyDefaultWallpaper(defaultBackground,
                              defaultWallpaper.source,
                              defaultWallpaper.type);
        ensureWorkspaceConfigs(outputConfig, defaultWallpaper);
        m_wallpaperConfig.append(outputConfig);
    }

    QString json = wallpaperConfigToJsonString();
    m_config->setWallpaperConfig(json);
}

void WallpaperManager::ensureWallpaperConfigForOutput(Output *output)
{
    if (!m_wallpaperConfigUpdated) {
        return;
    }

    bool configChanged = false;
    if (!configContainsOutput(output)) {
        Q_ASSERT(m_workspace);
        const QString defaultBackground = m_config->defaultBackground();

        WallpaperOutputConfig outputConfig;
        const WallpaperOutputConfig *refConfig = m_wallpaperConfig.isEmpty()
            ? nullptr
            : &m_wallpaperConfig.constLast();
        if (refConfig) {
            outputConfig.lockscreenWallpaper = refConfig->lockscreenWallpaper;
            outputConfig.lockScreenWallpapertype = refConfig->lockScreenWallpapertype;
        } else {
            applyDefaultWallpaper(defaultBackground,
                                  outputConfig.lockscreenWallpaper,
                                  outputConfig.lockScreenWallpapertype);
        }
        outputConfig.outputName = output->getOutputId();
        const WallpaperInfo workspaceWallpaper = refConfig
            ? resolveWallpaperInfo(*refConfig)
            : resolveWallpaperInfo(WallpaperOutputConfig{});
        ensureWorkspaceConfigs(outputConfig, workspaceWallpaper);
        m_wallpaperConfig.append(outputConfig);
        configChanged = true;
    } else {
        QString outputId = output->getOutputId();
        Q_ASSERT(m_workspace);

        for (WallpaperOutputConfig &outputConfig : m_wallpaperConfig) {
            if (outputConfig.outputName == outputId) {
                const WallpaperInfo workspaceWallpaper = resolveWallpaperInfo(outputConfig);
                configChanged = ensureWorkspaceConfigs(outputConfig, workspaceWallpaper);
                break;
            }
        }
    }

    if (configChanged) {
        QString json = wallpaperConfigToJsonString();
        m_config->setWallpaperConfig(json);
    }

    WallpaperOutputConfig outputConfig = getOutputConfig(output);
    for (auto &workspaceConfig : std::as_const(outputConfig.workspaces)) {
        m_services.notifier()->sendAdd(workspaceConfig.desktopWallpapertype,
                                                                    workspaceConfig.desktopWallpaper);
    }

    m_services.notifier()->sendAdd(outputConfig.lockScreenWallpapertype,
                                                                outputConfig.lockscreenWallpaper);

    Q_EMIT updateWallpaper();
}

bool WallpaperManager::configContainsOutput(Output *output)
{
    if (m_wallpaperConfig.isEmpty()) {
        return false;
    }

    QString outputId = output->getOutputId();
    for (const WallpaperOutputConfig& output : std::as_const(m_wallpaperConfig)) {
        if (output.outputName == outputId) {
            return true;
        }
    }

    return false;
}

QString WallpaperManager::wallpaperConfigToJsonString()
{
    QJsonArray array;
    for (const auto &cfg : std::as_const(m_wallpaperConfig)) {
        array.append(cfg.toJson());
    }

    QJsonDocument doc(array);
    return QString::fromUtf8(
        doc.toJson(QJsonDocument::Indented));
}

void WallpaperManager::setOutputWallpaper(wlr_output *output, int workspaceIndex, const QString &fileSource, TreelandWallpaperInterfaceV1::WallpaperRoles roles, TreelandWallpaperInterfaceV1::WallpaperType type)
{
    bool update = false;
    for (WallpaperOutputConfig &outputConfig : m_wallpaperConfig) {
        if (outputConfig.outputName == Output::getOutputId(output)) {
            if (roles.testFlag(TreelandWallpaperInterfaceV1::Lockscreen)) {
                if (outputConfig.lockscreenWallpaper != fileSource || outputConfig.lockScreenWallpapertype != type) {
                    update = true;
                    outputConfig.lockscreenWallpaper = fileSource;
                    outputConfig.lockScreenWallpapertype = type;
                }
            }

            if (roles.testFlag(TreelandWallpaperInterfaceV1::Desktop)) {
                for (WallpaperWorkspaceConfig &workspaceConfig : outputConfig.workspaces) {
                    if (type == TreelandWallpaperInterfaceV1::Shader && workspaceConfig.workspaceId != workspaceIndex)
                        continue;
                    if (workspaceConfig.desktopWallpaper != fileSource || workspaceConfig.desktopWallpapertype != type) {
                        update = true;
                        workspaceConfig.desktopWallpaper = fileSource;
                        workspaceConfig.desktopWallpapertype = type;
                    }
                }
            }

            break;
        }
    }

    if (update) {
        m_config->setWallpaperConfig(wallpaperConfigToJsonString());
    }
}

QMap<QString, TreelandWallpaperInterfaceV1::WallpaperType> WallpaperManager::globalValidWallpaper(wlr_output *excludedOutput)
{
    QMap<QString, TreelandWallpaperInterfaceV1::WallpaperType> wallpapers;
    for (const WallpaperOutputConfig& output : std::as_const(m_wallpaperConfig)) {
        bool outputConnected = false;
        for (Output *connectedOutput : std::as_const(m_services.outputs())) {
            if (output.outputName == connectedOutput->getOutputId()) {
                outputConnected = true;
                break;
            }
        }
        if (!outputConnected ||
            (excludedOutput && output.outputName == Output::getOutputId(excludedOutput))) {
            continue;
        }

        if (!wallpapers.contains(output.lockscreenWallpaper)) {
            wallpapers.insert(output.lockscreenWallpaper, output.lockScreenWallpapertype);
        }
        for (const WallpaperWorkspaceConfig& workspace : std::as_const(output.workspaces)) {
            if (!wallpapers.contains(workspace.desktopWallpaper)) {
                wallpapers.insert(workspace.desktopWallpaper, workspace.desktopWallpapertype);
            }
        }
    }

    for (const auto &pending : std::as_const(m_pendingShaders)) {
        if (pending.output && pending.output->handle() != excludedOutput
            && (pending.workspace || pending.roles.testFlag(TreelandWallpaperInterfaceV1::Lockscreen)))
            wallpapers.insert(pending.source, TreelandWallpaperInterfaceV1::Shader);
    }
    return wallpapers;
}

void WallpaperManager::syncWorkspaceCount()
{
    if (!m_wallpaperConfigUpdated) {
        return;
    }

    Q_ASSERT(m_workspace);

    bool update = false;
    for (WallpaperOutputConfig &outputConfig : m_wallpaperConfig) {
        const WallpaperInfo workspaceWallpaper = resolveWallpaperInfo(outputConfig);
        if (ensureWorkspaceConfigs(outputConfig, workspaceWallpaper))
            update = true;
    }

    if (update) {
        m_config->setWallpaperConfig(wallpaperConfigToJsonString());
        Q_EMIT updateWallpaper();
    }
}

bool WallpaperManager::removeWorkspaceConfig(int index)
{
    bool changed = false;
    for (WallpaperOutputConfig &outputConfig : m_wallpaperConfig) {
        for (int i = outputConfig.workspaces.size() - 1; i >= 0; --i) {
            auto &workspaceConfig = outputConfig.workspaces[i];
            if (workspaceConfig.workspaceId == index) {
                outputConfig.workspaces.removeAt(i);
                changed = true;
            } else if (workspaceConfig.workspaceId > index) {
                workspaceConfig.workspaceId--;
                changed = true;
            }
        }
    }

    if (changed) {
        m_config->setWallpaperConfig(wallpaperConfigToJsonString());
        Q_EMIT updateWallpaper();
    }
    return changed;
}

bool WallpaperManager::moveWorkspaceConfig(int from, int to)
{
    if (from == to)
        return false;

    bool changed = false;
    for (WallpaperOutputConfig &outputConfig : m_wallpaperConfig) {
        for (auto &workspaceConfig : outputConfig.workspaces) {
            const int oldId = workspaceConfig.workspaceId;
            int newId = oldId;
            if (from < to) {
                if (newId == from)
                    newId = to;
                else if (newId > from && newId <= to)
                    newId--;
            } else {
                if (newId == from)
                    newId = to;
                else if (newId >= to && newId < from)
                    newId++;
            }
            if (newId != oldId) {
                workspaceConfig.workspaceId = newId;
                changed = true;
            }
        }
    }

    if (changed) {
        m_config->setWallpaperConfig(wallpaperConfigToJsonString());
        Q_EMIT updateWallpaper();
    }
    return changed;
}

bool WallpaperManager::ensureWorkspaceConfigs(WallpaperOutputConfig &config,
                                              const WallpaperInfo &wallpaper)
{
    bool changed = false;
    for (int i = config.workspaces.size() - 1; i >= 0; --i) {
        const int id = config.workspaces[i].workspaceId;
        if (id < 0 || id >= m_workspace->count()) {
            config.workspaces.removeAt(i);
            changed = true;
        }
    }

    for (int i = 0; i < m_workspace->count(); i++) {
        if (config.containsWorkspace(i))
            continue;
        WallpaperWorkspaceConfig workspaceConfig;
        workspaceConfig.desktopWallpaper = wallpaper.source;
        workspaceConfig.desktopWallpapertype = wallpaper.type;
        workspaceConfig.workspaceId = i;
        config.workspaces.append(workspaceConfig);
        changed = true;
    }
    return changed;
}

WallpaperManager::WallpaperInfo WallpaperManager::resolveWallpaperInfo(const WallpaperOutputConfig &config) const
{
    for (auto &workspace : std::as_const(config.workspaces)) {
        if (workspace.workspaceId == 0)
            return { workspace.desktopWallpaper, workspace.desktopWallpapertype };
    }

    WallpaperInfo info;
    applyDefaultWallpaper(m_config->defaultBackground(), info.source, info.type);
    return info;
}

WallpaperManager::WallpaperInfo WallpaperManager::newWorkspaceWallpaper(wlr_output *output)
{
    if (!output) {
        WallpaperInfo info;
        applyDefaultWallpaper(m_config->defaultBackground(), info.source, info.type);
        return info;
    }

    const WallpaperOutputConfig config = getOutputConfig(output);
    if (m_workspace) {
        const int nextIndex = m_workspace->count();
        for (const auto &entry : config.workspaces) {
            if (entry.workspaceId == nextIndex)
                return { entry.desktopWallpaper, entry.desktopWallpapertype };
        }
    }
    return resolveWallpaperInfo(config);
}

void WallpaperManager::removeOutputWallpaper(wlr_output *output)
{
    for (int i = 0; i < m_wallpaperConfig.size(); ++i) {
        if (m_wallpaperConfig[i].outputName == Output::getOutputId(output)) {
            WallpaperOutputConfig &outputConfig = m_wallpaperConfig[i];
            QMap<QString, TreelandWallpaperInterfaceV1::WallpaperType> globalWallpapers = m_services.library(output);
            if (!globalWallpapers.contains(outputConfig.lockscreenWallpaper)) {
                m_services.notifier()->sendRemove(outputConfig.lockscreenWallpaper);
            }
            for (const WallpaperWorkspaceConfig &workspace : std::as_const(outputConfig.workspaces)) {
                if (!globalWallpapers.contains(workspace.desktopWallpaper)) {
                    m_services.notifier()->sendRemove(workspace.desktopWallpaper);
                }
            }
            break;
        }
    }
}

QString WallpaperManager::desktopWallpaper(WOutput *output, WorkspaceModel *workspace)
{
    if (!output || !workspace || workspace->workspaceManager() != m_workspace)
        return {};

    for (int index = 0; index < m_workspace->count(); ++index) {
        if (m_workspace->modelAt(index) != workspace)
            continue;
        const auto config = getOutputConfig(output->handle());
        for (const auto &entry : config.workspaces) {
            if (entry.workspaceId == index)
                return entry.desktopWallpaper;
        }
        break;
    }
    return {};
}

QString WallpaperManager::currentWorkspaceWallpaper(WOutput *output)
{
    return desktopWallpaper(output, m_workspace->current());
}

bool WallpaperManager::hasCurrentShader(WOutput *output, const QString &source) const
{
    const auto id = Output::getOutputId(output->handle());
    for (const auto &config : m_wallpaperConfig) {
        if (config.outputName != id)
            continue;
        for (const auto &entry : config.workspaces) {
            if (entry.workspaceId == m_workspace->currentIndex())
                return entry.desktopWallpapertype == TreelandWallpaperInterfaceV1::Shader
                    && entry.desktopWallpaper == source;
        }
        break;
    }
    return false;
}

QString WallpaperManager::currentLockScreenWallpaper(WOutput *output)
{
    return getOutputConfig(output->handle()).lockscreenWallpaper;
}

WallpaperOutputConfig WallpaperManager::currentGreeterWallpaper(const TreelandUserConfig &config, WOutput *output, uint ownerUid)
{
    const auto outputId = Output::getOutputId(output->handle());
    const auto outputs = parseWallpaperConfig(config.wallpaperConfig(), ownerUid).value_or(QList<WallpaperOutputConfig>{});
    WallpaperOutputConfig fallback{};
    for (const auto &wallpaper : outputs) {
        if (!QFileInfo(wallpaper.lockscreenWallpaper).isReadable()) {
            if (wallpaper.outputName == outputId)
                qCDebug(lcTlWallpaper) << "Configured greeter wallpaper is unreadable for output"
                                      << outputId << wallpaper.lockscreenWallpaper;
            continue;
        }
        if (wallpaper.outputName == outputId)
            return wallpaper;
        fallback = wallpaper;
    }
    if (fallback.lockscreenWallpaper.isEmpty())
        applyDefaultWallpaper(config.defaultBackground(), fallback.lockscreenWallpaper, fallback.lockScreenWallpapertype);
    qCDebug(lcTlWallpaper) << "Resolved greeter wallpaper fallback for output" << outputId
                          << "from output" << fallback.outputName << "source" << fallback.lockscreenWallpaper
                          << "configured output count" << outputs.size() << "config failed" << config.isInitializeFailed();
    return fallback;
}

void WallpaperManager::onWallpaperAdded(TreelandWallpaperInterfaceV1 *interface)
{
    auto *output = interface->wOutput();
    if (!output)
        return;

    Q_ASSERT(m_workspace);
    for (int i = 0; i < m_wallpaperConfig.size(); ++i) {
        if (m_wallpaperConfig[i].outputName == Output::getOutputId(output->handle())) {
            WallpaperOutputConfig outputConfig = m_wallpaperConfig[i];
            interface->sendChanged(TreelandWallpaperInterfaceV1::Lockscreen, outputConfig.lockScreenWallpapertype, outputConfig.lockscreenWallpaper);
            for (WallpaperWorkspaceConfig workspaceConfig : std::as_const(outputConfig.workspaces)) {
                if (workspaceConfig.workspaceId == m_workspace->currentIndex()) {
                    interface->sendChanged(TreelandWallpaperInterfaceV1::Desktop, workspaceConfig.desktopWallpapertype, workspaceConfig.desktopWallpaper);
                    break;
                }
            }
            break;
        }
    }
    connect(interface, &TreelandWallpaperInterfaceV1::sourceChanged,
            this, &WallpaperManager::onSourceChanged);
}

void WallpaperManager::onSourceChanged(int workspaceIndex, const QString &fileSource,
                                       TreelandWallpaperInterfaceV1::WallpaperRoles roles,
                                       TreelandWallpaperInterfaceV1::WallpaperType type)
{
    auto *interface = static_cast<TreelandWallpaperInterfaceV1 *>(sender());
    auto *output = interface->wOutput();
    if (!output)
        return;

    if (type == TreelandWallpaperInterfaceV1::Shader && !validShaderManifest(fileSource, m_services.ownerUid)) {
        interface->sendError(fileSource, TreelandWallpaperInterfaceV1::InvalidSource);
        return;
    }
    const auto wallpapers = m_services.library(nullptr);
    const auto existing = wallpapers.constFind(fileSource);
    if (existing != wallpapers.cend() && existing.value() != type) {
        interface->sendError(fileSource, TreelandWallpaperInterfaceV1::InvalidSource);
        return;
    }

    using Wallpaper = TreelandWallpaperInterfaceV1;
    auto *workspace = m_workspace->modelAt(workspaceIndex);
    QSet<QString> superseded;
    for (auto it = m_pendingShaders.begin(); it != m_pendingShaders.end();) {
        if (it->output == output) {
            auto replaced = roles;
            if (type == Wallpaper::Shader && it->workspace != workspace)
                replaced.setFlag(Wallpaper::Desktop, false);
            it->roles &= ~replaced;
        }
        if (!it->roles || !it->output || (!it->workspace && !it->roles.testFlag(Wallpaper::Lockscreen))) {
            superseded.insert(it->source);
            it = m_pendingShaders.erase(it);
        } else {
            ++it;
        }
    }

    if (type == Wallpaper::Shader) {
        m_pendingShaders.append({fileSource, output, workspace, interface, roles});
        auto *surface = TreelandWallpaperSurfaceInterfaceV1::get(fileSource);
        if (surface && WallpaperLauncher::isFactoryClient(surface->client()) && surface->wallpaperReady())
            finishShader(fileSource, true);
        else
            m_services.notifier()->sendAdd(type, fileSource);
    } else {
        setOutputWallpaper(output->handle(), workspaceIndex, fileSource, roles, type);
        if (existing != wallpapers.cend()) {
            interface->sendError(fileSource, Wallpaper::AlreadyUsed);
            Q_EMIT updateWallpaper();
        } else {
            m_services.notifier()->sendAdd(type, fileSource);
        }
    }
    for (const auto &source : std::as_const(superseded))
        removeUnusedSource(source);
}

void WallpaperManager::watchShaderSurface(TreelandWallpaperSurfaceInterfaceV1 *surface)
{
    if (!WallpaperLauncher::isFactoryClient(surface->client()))
        return;
    const auto source = surface->source();
    connect(surface, &TreelandWallpaperSurfaceInterfaceV1::ready, this,
            [this, source] { finishShader(source, true); });
    connect(surface, &TreelandWallpaperSurfaceInterfaceV1::failed, this,
            [this, source] { finishShader(source, false); });
}

void WallpaperManager::finishShader(const QString &source, bool ready)
{
    using Wallpaper = TreelandWallpaperInterfaceV1;
    bool processed = false;
    for (auto it = m_pendingShaders.begin(); it != m_pendingShaders.end();) {
        if (it->source != source) {
            ++it;
            continue;
        }
        processed = true;
        const auto pending = *it;
        it = m_pendingShaders.erase(it);
        if (!ready || !pending.output) {
            if (pending.requester)
                pending.requester->sendError(source, Wallpaper::InvalidSource);
            continue;
        }

        int index = 0;
        while (index < m_workspace->count() && m_workspace->modelAt(index) != pending.workspace)
            ++index;
        auto roles = pending.roles;
        if (index == m_workspace->count())
            roles.setFlag(Wallpaper::Desktop, false);
        if (!roles)
            continue;
        setOutputWallpaper(pending.output->handle(), index, source, roles, Wallpaper::Shader);
        if (pending.requester)
            pending.requester->sendChanged(roles, Wallpaper::Shader, source);
    }
    if (processed)
        removeUnusedSource(source);
}

void WallpaperManager::removeUnusedSource(const QString &source)
{
    if (!m_services.library(nullptr).contains(source))
        m_services.notifier()->sendRemove(source);
}

void WallpaperManager::handleWallpaperSurfaceAdded([[maybe_unused]] TreelandWallpaperSurfaceInterfaceV1 *interface)
{
    QList<QString> wallpapers = m_services.factory->producedWallpapers();
    const auto globalWallpapers = m_services.library(nullptr);
    for (const auto &wallpaper : std::as_const(wallpapers)) {
        if (!globalWallpapers.contains(wallpaper)) {
            m_services.notifier()->sendRemove(wallpaper);
        }
    }
}
