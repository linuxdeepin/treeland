// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QHash>
#include <QMetaType>
#include <QString>
#include <QStringView>
#include <QVariant>
#include <QVariantList>

#include <array>
#include <utility>

namespace EffectLevel {
enum Feature : int
{
    WindowCornerRadius = 0,
    WindowShadow,
    WindowBorder,
    WindowTransparency,
    BackgroundEffect,
    Lockscreen,
    WindowOpen,
    WindowClose,
    LaunchpadOpenFullscreen,
    LaunchpadCloseFullscreen,
    LayerShellOpen,
    LayerShellClose,
    Maximize,
    Fullscreen,
    RestoreWindow,
    Minimize,
    RestoreMinimized,
    ShowDesktop,
    RestoreShowDesktop,
    LaunchpadCover,
    WallpaperScale,
    WorkspaceSwitch,
    WorkspaceVisibility,
    WorkspaceBounce,
    TaskSwitcher,
    Multitaskview,
    OutputRotation,
    MirrorOutputRotation,
    WallpaperCrossFade,
    DockPreview,
    CaptureToolbar,
    EdgeTilePreview,
    FeatureCount,
};

static_assert(FeatureCount <= 64, "EffectMask uses a 64-bit bitmask");
} // namespace EffectLevel

using EffectMask = quint64;

constexpr EffectMask effectFeatureBit(int feature)
{
    return (feature >= 0 && feature < EffectLevel::FeatureCount)
        ? (EffectMask{ 1 } << static_cast<unsigned>(feature))
        : EffectMask{ 0 };
}

constexpr EffectMask kLowEffectMask = 0;
constexpr EffectMask kMediumEffectMask = effectFeatureBit(EffectLevel::WindowCornerRadius)
    | effectFeatureBit(EffectLevel::WindowShadow)
    | effectFeatureBit(EffectLevel::WindowBorder)
    | effectFeatureBit(EffectLevel::WindowTransparency)
    | effectFeatureBit(EffectLevel::BackgroundEffect);
constexpr EffectMask kHighEffectMask =
    (EffectMask{ 1 } << static_cast<unsigned>(EffectLevel::FeatureCount)) - 1;

constexpr bool isEffectBitEnabled(EffectMask mask, int feature)
{
    return (mask & effectFeatureBit(feature)) != 0;
}

inline constexpr std::array<std::pair<QStringView, EffectLevel::Feature>,
                            EffectLevel::FeatureCount>
    kEffectFeatureKeywords = { {
        { u"effectWindowCornerRadius", EffectLevel::WindowCornerRadius },
        { u"effectWindowShadow", EffectLevel::WindowShadow },
        { u"effectWindowBorder", EffectLevel::WindowBorder },
        { u"effectWindowTransparency", EffectLevel::WindowTransparency },
        { u"effectBackground", EffectLevel::BackgroundEffect },
        { u"animationLockscreen", EffectLevel::Lockscreen },
        { u"animationWindowOpen", EffectLevel::WindowOpen },
        { u"animationWindowClose", EffectLevel::WindowClose },
        { u"animationLaunchpadOpenFullscreen", EffectLevel::LaunchpadOpenFullscreen },
        { u"animationLaunchpadCloseFullscreen", EffectLevel::LaunchpadCloseFullscreen },
        { u"animationLayerShellOpen", EffectLevel::LayerShellOpen },
        { u"animationLayerShellClose", EffectLevel::LayerShellClose },
        { u"animationMaximize", EffectLevel::Maximize },
        { u"animationFullscreen", EffectLevel::Fullscreen },
        { u"animationRestoreWindow", EffectLevel::RestoreWindow },
        { u"animationMinimize", EffectLevel::Minimize },
        { u"animationRestoreMinimized", EffectLevel::RestoreMinimized },
        { u"animationShowDesktop", EffectLevel::ShowDesktop },
        { u"animationRestoreShowDesktop", EffectLevel::RestoreShowDesktop },
        { u"animationLaunchpadCover", EffectLevel::LaunchpadCover },
        { u"animationWallpaperScale", EffectLevel::WallpaperScale },
        { u"animationWorkspaceSwitch", EffectLevel::WorkspaceSwitch },
        { u"animationWorkspaceVisibility", EffectLevel::WorkspaceVisibility },
        { u"animationWorkspaceBounce", EffectLevel::WorkspaceBounce },
        { u"animationTaskSwitcher", EffectLevel::TaskSwitcher },
        { u"animationMultitaskview", EffectLevel::Multitaskview },
        { u"animationOutputRotation", EffectLevel::OutputRotation },
        { u"animationMirrorOutputRotation", EffectLevel::MirrorOutputRotation },
        { u"animationWallpaperCrossFade", EffectLevel::WallpaperCrossFade },
        { u"animationDockPreview", EffectLevel::DockPreview },
        { u"animationCaptureToolbar", EffectLevel::CaptureToolbar },
        { u"animationEdgeTilePreview", EffectLevel::EdgeTilePreview },
    } };

inline bool parseEffectFeature(QStringView keyword, EffectLevel::Feature *out)
{
    static const QHash<QStringView, EffectLevel::Feature> kKeywordMap = [] {
        QHash<QStringView, EffectLevel::Feature> map;
        map.reserve(EffectLevel::FeatureCount);
        for (const auto &[name, feature] : kEffectFeatureKeywords)
            map.insert(name, feature);
        return map;
    }();
    const auto it = kKeywordMap.constFind(keyword);
    if (it == kKeywordMap.constEnd())
        return false;
    if (out)
        *out = it.value();
    return true;
}

inline int effectLevelRank(QStringView levelName, bool *matched = nullptr)
{
    if (levelName == u"low") {
        if (matched)
            *matched = true;
        return 0;
    }
    if (levelName == u"medium") {
        if (matched)
            *matched = true;
        return 1;
    }
    if (levelName == u"high") {
        if (matched)
            *matched = true;
        return 2;
    }
    if (matched)
        *matched = false;
    return 2;
}

inline EffectMask effectMaskForLevelName(QStringView levelName, bool *matched = nullptr)
{
    switch (effectLevelRank(levelName, matched)) {
    case 0:
        return kLowEffectMask;
    case 1:
        return kMediumEffectMask;
    default:
        return kHighEffectMask;
    }
}

inline EffectMask effectMaskFromFeatureList(const QVariantList &features)
{
    EffectMask mask = 0;
    for (const QVariant &entry : features) {
        if (entry.typeId() != QMetaType::QString)
            continue;
        EffectLevel::Feature feature = EffectLevel::WindowCornerRadius;
        if (parseEffectFeature(entry.toString(), &feature))
            mask |= effectFeatureBit(feature);
    }
    return mask;
}

template<typename UserConfig>
inline EffectMask effectMaskForLevel(const UserConfig *config, QStringView levelName)
{
    if (!config)
        return effectMaskForLevelName(levelName);
    if (levelName == u"low")
        return effectMaskFromFeatureList(config->effectLevelLow());
    if (levelName == u"medium")
        return effectMaskFromFeatureList(config->effectLevelMedium());
    if (levelName == u"high")
        return effectMaskFromFeatureList(config->effectLevelHigh());
    return kHighEffectMask;
}

inline unsigned parseEnabledEffectLevels(const QVariantList &enabledLevels)
{
    unsigned bits = 0;
    for (const QVariant &entry : enabledLevels) {
        if (entry.typeId() != QMetaType::QString)
            continue;
        bool matched = false;
        const int rank = effectLevelRank(entry.toString(), &matched);
        if (matched)
            bits |= (1u << static_cast<unsigned>(rank));
    }
    return bits;
}

inline bool isEffectLevelEnabled(QStringView levelName, const QVariantList &enabledLevels)
{
    bool matched = false;
    const int rank = effectLevelRank(levelName, &matched);
    if (!matched)
        return false;
    return (parseEnabledEffectLevels(enabledLevels) & (1u << static_cast<unsigned>(rank))) != 0;
}

inline EffectMask updateEffectMaskForKey(EffectMask mask,
                                         QStringView key,
                                         const QVariant &value,
                                         bool *changed = nullptr)
{
    EffectLevel::Feature feature = EffectLevel::WindowCornerRadius;
    if (value.typeId() != QMetaType::Bool || !parseEffectFeature(key, &feature)) {
        if (changed)
            *changed = false;
        return mask;
    }
    const EffectMask bit = effectFeatureBit(feature);
    const EffectMask next = value.toBool() ? (mask | bit) : (mask & ~bit);
    if (changed)
        *changed = (next != mask);
    return next;
}

template<typename UserConfig>
inline EffectMask effectMaskForConfig(const UserConfig *config)
{
    if (!config)
        return kHighEffectMask;

    EffectMask mask = 0;
    auto set = [&mask](EffectLevel::Feature feature, bool enabled) {
        if (enabled)
            mask |= effectFeatureBit(feature);
    };
    set(EffectLevel::WindowCornerRadius, config->effectWindowCornerRadius());
    set(EffectLevel::WindowShadow, config->effectWindowShadow());
    set(EffectLevel::WindowBorder, config->effectWindowBorder());
    set(EffectLevel::WindowTransparency, config->effectWindowTransparency());
    set(EffectLevel::BackgroundEffect, config->effectBackground());
    set(EffectLevel::Lockscreen, config->animationLockscreen());
    set(EffectLevel::WindowOpen, config->animationWindowOpen());
    set(EffectLevel::WindowClose, config->animationWindowClose());
    set(EffectLevel::LaunchpadOpenFullscreen, config->animationLaunchpadOpenFullscreen());
    set(EffectLevel::LaunchpadCloseFullscreen, config->animationLaunchpadCloseFullscreen());
    set(EffectLevel::LayerShellOpen, config->animationLayerShellOpen());
    set(EffectLevel::LayerShellClose, config->animationLayerShellClose());
    set(EffectLevel::Maximize, config->animationMaximize());
    set(EffectLevel::Fullscreen, config->animationFullscreen());
    set(EffectLevel::RestoreWindow, config->animationRestoreWindow());
    set(EffectLevel::Minimize, config->animationMinimize());
    set(EffectLevel::RestoreMinimized, config->animationRestoreMinimized());
    set(EffectLevel::ShowDesktop, config->animationShowDesktop());
    set(EffectLevel::RestoreShowDesktop, config->animationRestoreShowDesktop());
    set(EffectLevel::LaunchpadCover, config->animationLaunchpadCover());
    set(EffectLevel::WallpaperScale, config->animationWallpaperScale());
    set(EffectLevel::WorkspaceSwitch, config->animationWorkspaceSwitch());
    set(EffectLevel::WorkspaceVisibility, config->animationWorkspaceVisibility());
    set(EffectLevel::WorkspaceBounce, config->animationWorkspaceBounce());
    set(EffectLevel::TaskSwitcher, config->animationTaskSwitcher());
    set(EffectLevel::Multitaskview, config->animationMultitaskview());
    set(EffectLevel::OutputRotation, config->animationOutputRotation());
    set(EffectLevel::MirrorOutputRotation, config->animationMirrorOutputRotation());
    set(EffectLevel::WallpaperCrossFade, config->animationWallpaperCrossFade());
    set(EffectLevel::DockPreview, config->animationDockPreview());
    set(EffectLevel::CaptureToolbar, config->animationCaptureToolbar());
    set(EffectLevel::EdgeTilePreview, config->animationEdgeTilePreview());
    return mask;
}

template<typename UserConfig, typename SetterArg>
inline void syncEffectBool(UserConfig *config,
                           EffectMask mask,
                           EffectLevel::Feature feature,
                           bool (UserConfig::*getter)() const,
                           void (UserConfig::*setter)(SetterArg))
{
    const bool target = isEffectBitEnabled(mask, feature);
    if ((config->*getter)() != target)
        (config->*setter)(target);
}

template<typename UserConfig>
inline void applyEffectMaskToConfig(UserConfig *config, EffectMask mask)
{
    if (!config)
        return;

    syncEffectBool(config, mask, EffectLevel::WindowCornerRadius,
                   &UserConfig::effectWindowCornerRadius, &UserConfig::setEffectWindowCornerRadius);
    syncEffectBool(config, mask, EffectLevel::WindowShadow,
                   &UserConfig::effectWindowShadow, &UserConfig::setEffectWindowShadow);
    syncEffectBool(config, mask, EffectLevel::WindowBorder,
                   &UserConfig::effectWindowBorder, &UserConfig::setEffectWindowBorder);
    syncEffectBool(config, mask, EffectLevel::WindowTransparency,
                   &UserConfig::effectWindowTransparency, &UserConfig::setEffectWindowTransparency);
    syncEffectBool(config, mask, EffectLevel::BackgroundEffect,
                   &UserConfig::effectBackground, &UserConfig::setEffectBackground);
    syncEffectBool(config, mask, EffectLevel::Lockscreen,
                   &UserConfig::animationLockscreen, &UserConfig::setAnimationLockscreen);
    syncEffectBool(config, mask, EffectLevel::WindowOpen,
                   &UserConfig::animationWindowOpen, &UserConfig::setAnimationWindowOpen);
    syncEffectBool(config, mask, EffectLevel::WindowClose,
                   &UserConfig::animationWindowClose, &UserConfig::setAnimationWindowClose);
    syncEffectBool(config, mask, EffectLevel::LaunchpadOpenFullscreen,
                   &UserConfig::animationLaunchpadOpenFullscreen, &UserConfig::setAnimationLaunchpadOpenFullscreen);
    syncEffectBool(config, mask, EffectLevel::LaunchpadCloseFullscreen,
                   &UserConfig::animationLaunchpadCloseFullscreen, &UserConfig::setAnimationLaunchpadCloseFullscreen);
    syncEffectBool(config, mask, EffectLevel::LayerShellOpen,
                   &UserConfig::animationLayerShellOpen, &UserConfig::setAnimationLayerShellOpen);
    syncEffectBool(config, mask, EffectLevel::LayerShellClose,
                   &UserConfig::animationLayerShellClose, &UserConfig::setAnimationLayerShellClose);
    syncEffectBool(config, mask, EffectLevel::Maximize,
                   &UserConfig::animationMaximize, &UserConfig::setAnimationMaximize);
    syncEffectBool(config, mask, EffectLevel::Fullscreen,
                   &UserConfig::animationFullscreen, &UserConfig::setAnimationFullscreen);
    syncEffectBool(config, mask, EffectLevel::RestoreWindow,
                   &UserConfig::animationRestoreWindow, &UserConfig::setAnimationRestoreWindow);
    syncEffectBool(config, mask, EffectLevel::Minimize,
                   &UserConfig::animationMinimize, &UserConfig::setAnimationMinimize);
    syncEffectBool(config, mask, EffectLevel::RestoreMinimized,
                   &UserConfig::animationRestoreMinimized, &UserConfig::setAnimationRestoreMinimized);
    syncEffectBool(config, mask, EffectLevel::ShowDesktop,
                   &UserConfig::animationShowDesktop, &UserConfig::setAnimationShowDesktop);
    syncEffectBool(config, mask, EffectLevel::RestoreShowDesktop,
                   &UserConfig::animationRestoreShowDesktop, &UserConfig::setAnimationRestoreShowDesktop);
    syncEffectBool(config, mask, EffectLevel::LaunchpadCover,
                   &UserConfig::animationLaunchpadCover, &UserConfig::setAnimationLaunchpadCover);
    syncEffectBool(config, mask, EffectLevel::WallpaperScale,
                   &UserConfig::animationWallpaperScale, &UserConfig::setAnimationWallpaperScale);
    syncEffectBool(config, mask, EffectLevel::WorkspaceSwitch,
                   &UserConfig::animationWorkspaceSwitch, &UserConfig::setAnimationWorkspaceSwitch);
    syncEffectBool(config, mask, EffectLevel::WorkspaceVisibility,
                   &UserConfig::animationWorkspaceVisibility, &UserConfig::setAnimationWorkspaceVisibility);
    syncEffectBool(config, mask, EffectLevel::WorkspaceBounce,
                   &UserConfig::animationWorkspaceBounce, &UserConfig::setAnimationWorkspaceBounce);
    syncEffectBool(config, mask, EffectLevel::TaskSwitcher,
                   &UserConfig::animationTaskSwitcher, &UserConfig::setAnimationTaskSwitcher);
    syncEffectBool(config, mask, EffectLevel::Multitaskview,
                   &UserConfig::animationMultitaskview, &UserConfig::setAnimationMultitaskview);
    syncEffectBool(config, mask, EffectLevel::OutputRotation,
                   &UserConfig::animationOutputRotation, &UserConfig::setAnimationOutputRotation);
    syncEffectBool(config, mask, EffectLevel::MirrorOutputRotation,
                   &UserConfig::animationMirrorOutputRotation, &UserConfig::setAnimationMirrorOutputRotation);
    syncEffectBool(config, mask, EffectLevel::WallpaperCrossFade,
                   &UserConfig::animationWallpaperCrossFade, &UserConfig::setAnimationWallpaperCrossFade);
    syncEffectBool(config, mask, EffectLevel::DockPreview,
                   &UserConfig::animationDockPreview, &UserConfig::setAnimationDockPreview);
    syncEffectBool(config, mask, EffectLevel::CaptureToolbar,
                   &UserConfig::animationCaptureToolbar, &UserConfig::setAnimationCaptureToolbar);
    syncEffectBool(config, mask, EffectLevel::EdgeTilePreview,
                   &UserConfig::animationEdgeTilePreview, &UserConfig::setAnimationEdgeTilePreview);
}
