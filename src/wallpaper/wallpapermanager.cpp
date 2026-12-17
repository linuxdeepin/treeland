// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <optional>
#include <utility>
#include "wallpapermanager.h"
#include "dconfig/dconfigmanager.h"
#include "workspace.h"
#include "modules/wallpaper/wallpapernotifierinterfacev1.h"
#include "treelanduserconfig.hpp"
#include "common/treelandlogging.h"
#include "modules/wallpaper/wallpapershellinterfacev1.h"

#include <QMimeDatabase>
#include <QMimeType>
#include <QFileInfo>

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

static std::optional<QList<WallpaperOutputConfig>> parseWallpaperConfig(const QString &json)
{
    const auto document = QJsonDocument::fromJson(json.toUtf8());
    if (!document.isArray())
        return std::nullopt;

    const auto entries = document.array();
    QList<WallpaperOutputConfig> outputs;
    outputs.reserve(entries.size());
    for (const auto &entry : entries)
        outputs.append(WallpaperOutputConfig::fromJson(entry.toObject()));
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
    } else if (auto outputs = parseWallpaperConfig(json)) {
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

void WallpaperManager::setOutputWallpaper(wlr_output *output, [[maybe_unused]] int workspaceIndex, const QString &fileSource, TreelandWallpaperInterfaceV1::WallpaperRoles roles, TreelandWallpaperInterfaceV1::WallpaperType type)
{
    bool update = false;
    for (WallpaperOutputConfig &outputConfig : m_wallpaperConfig) {
        if (outputConfig.outputName == Output::getOutputId(output)) {
            if (roles.testFlag(TreelandWallpaperInterfaceV1::Lockscreen)) {
                if (outputConfig.lockscreenWallpaper != fileSource) {
                    update = true;
                    outputConfig.lockscreenWallpaper = fileSource;
                    outputConfig.lockScreenWallpapertype = type;
                }
            }

            if (roles.testFlag(TreelandWallpaperInterfaceV1::Desktop)) {
                for (WallpaperWorkspaceConfig &workspaceConfig : outputConfig.workspaces) {
                    if (workspaceConfig.desktopWallpaper != fileSource) {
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

QString WallpaperManager::currentLockScreenWallpaper(WOutput *output)
{
    return getOutputConfig(output->handle()).lockscreenWallpaper;
}

WallpaperOutputConfig WallpaperManager::currentGreeterWallpaper(const TreelandUserConfig &config, WOutput *output)
{
    const auto outputId = Output::getOutputId(output->handle());
    const auto outputs = parseWallpaperConfig(config.wallpaperConfig()).value_or(QList<WallpaperOutputConfig>{});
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

TreelandWallpaperInterfaceV1::WallpaperType WallpaperManager::getWallpaperType(const QString &wallpaper)
{
    for (WallpaperOutputConfig outputConfig : std::as_const(m_wallpaperConfig)) {
        if (outputConfig.lockscreenWallpaper == wallpaper) {
            return outputConfig.lockScreenWallpapertype;
        }

        for (WallpaperWorkspaceConfig workspaceConfig : std::as_const(outputConfig.workspaces)) {
            if (workspaceConfig.desktopWallpaper == wallpaper) {
                return workspaceConfig.desktopWallpapertype;
            }
        }
    }

    qCCritical(lcTlWallpaper) << "Failed find wallpaper type for" << wallpaper;
    return TreelandWallpaperInterfaceV1::Image;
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
    connect(interface,
            &TreelandWallpaperInterfaceV1::imageSourceChanged,
            this,
            &WallpaperManager::onImageChanged);
    connect(interface,
            &TreelandWallpaperInterfaceV1::videoSourceChanged,
            this,
            &WallpaperManager::onVideoChanged);
}

void WallpaperManager::onImageChanged(int workspaceIndex, const QString &fileSource, TreelandWallpaperInterfaceV1::WallpaperRoles roles)
{
    TreelandWallpaperInterfaceV1 *interface =
        static_cast<TreelandWallpaperInterfaceV1 *>(sender());
    auto *output = interface->wOutput();
    if (!output)
        return;

    QMap<QString, TreelandWallpaperInterfaceV1::WallpaperType> globalWallpapers = globalValidWallpaper();
    setOutputWallpaper(output->handle(),
                       workspaceIndex,
                       fileSource,
                       roles,
                       TreelandWallpaperInterfaceV1::Image);
    if (globalWallpapers.contains(fileSource)) {
        interface->sendError(fileSource, TreelandWallpaperInterfaceV1::AlreadyUsed);
        Q_EMIT updateWallpaper();
    } else {
        m_services.notifier()->sendAdd(TreelandWallpaperInterfaceV1::Image, fileSource);
    }
}

void WallpaperManager::onVideoChanged(int workspaceIndex, const QString &fileSource, TreelandWallpaperInterfaceV1::WallpaperRoles roles)
{
    TreelandWallpaperInterfaceV1 *interface =
        static_cast<TreelandWallpaperInterfaceV1 *>(sender());
    auto *output = interface->wOutput();
    if (!output)
        return;

    QMap<QString, TreelandWallpaperInterfaceV1::WallpaperType> globalWallpapers = globalValidWallpaper();
    setOutputWallpaper(output->handle(),
                       workspaceIndex,
                       fileSource,
                       roles,
                       TreelandWallpaperInterfaceV1::Video);
    if (globalWallpapers.contains(fileSource)) {
        interface->sendError(fileSource, TreelandWallpaperInterfaceV1::AlreadyUsed);
        Q_EMIT updateWallpaper();
    } else {
        m_services.notifier()->sendAdd(TreelandWallpaperInterfaceV1::Video, fileSource);
    }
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
