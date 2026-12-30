// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "loggings.h"
#include "treelandwallpapernotifierclient.h"
#include "mpvvideoitem.h"
#include "shaderpackage.h"
#include "wallpaperwindow.h"

#include <private/qquickanimatedimage_p.h>

#define TREELANDWALLPAPERPRODUCEV1VERSION 2
#define WALLPAPERSOURCE "wallpaperSource"

static QSize maxScreenSize()
{
    QSize maxSize;
    int maxArea = 0;

    const auto screens = QGuiApplication::screens();
    for (QScreen *screen : screens) {
        const QSize size = screen->geometry().size();
        const int area = size.width() * size.height();
        if (area > maxArea) {
            maxArea = area;
            maxSize = size;
        }
    }
    return maxSize;
}

static qreal minScreenRefreshIntervalMs()
{
    qreal maxRefreshRate = 0.0;

    const auto screens = QGuiApplication::screens();
    for (QScreen *screen : screens) {
        maxRefreshRate = qMax(maxRefreshRate, screen->refreshRate());
    }

    if (maxRefreshRate <= 0.0)
        return 16; // 60 hz

    return 1000.0 / maxRefreshRate;
}

TreelandWallpaperNotifierClientV1::TreelandWallpaperNotifierClientV1()
    : QWaylandClientExtensionTemplate<TreelandWallpaperNotifierClientV1>(TREELANDWALLPAPERPRODUCEV1VERSION)
{
    connect(qApp, &QGuiApplication::screenAdded,
            this, &TreelandWallpaperNotifierClientV1::onScreenAdded);
    connect(qApp, &QGuiApplication::screenRemoved,
            this, &TreelandWallpaperNotifierClientV1::onScreenRemoved);
    const auto screens = QGuiApplication::screens();
    for (QScreen *screen : screens) {
        connect(screen, &QScreen::geometryChanged,
                this, &TreelandWallpaperNotifierClientV1::updateAllWallpaperViewSizes);
    }
}

TreelandWallpaperNotifierClientV1::~TreelandWallpaperNotifierClientV1()
{
    for (auto window : std::as_const(m_windows)) {
            delete window;
    }
    m_windows.clear();

    destroy();
}

void TreelandWallpaperNotifierClientV1::instantiate()
{
    initialize();
}

static void loadShader(QQuickView *view, WallpaperWindow *window)
{
    const auto package = ShaderPackage::load(window->source());
    if (package) {
        window->setPointerTracking(package->tracksPointer, package->tracksPress);
        view->setInitialProperties({
            { "controls", QVariant::fromValue(window) },
            { "layers", package->layers },
        });
        view->loadFromModule("com.treeland.wallfactory", "Shader");
    }

    QObject::connect(view, &QQuickWindow::frameSwapped, window, [view, window] {
        if (view->rootObject() && view->rootObject()->property("valid").toBool()) {
            window->setLoaded(true);
        } else {
            qCWarning(WALLPAPER) << "Unable to render shader wallpaper package" << window->source();
            Q_EMIT window->loadFailed();
        }
    }, Qt::SingleShotConnection);
}

void TreelandWallpaperNotifierClientV1::treeland_wallpaper_notifier_v1_add(uint32_t source_type, const QString &file_source)
{
    for (auto window : std::as_const(m_windows)) {
        if (window->property(WALLPAPERSOURCE).toString() == file_source) {
            return;
        }
    }

    QQuickView *wallpaperWindow = new QQuickView;
    WallpaperWindow *window = WallpaperWindow::get(wallpaperWindow);
    window->setSource(file_source);
    wallpaperWindow->setResizeMode(QQuickView::SizeRootObjectToView);
    switch (source_type) {

    case QtWayland::treeland_wallpaper_notifier_v1::
        wallpaper_source_type::wallpaper_source_type_image: {
        wallpaperWindow->loadFromModule("com.treeland.wallfactory", "Image");
        QObject *root = wallpaperWindow->rootObject();
        auto *image = qobject_cast<QQuickAnimatedImage *>(root);
        if (!image) {
            qCCritical(WALLPAPER)
            << "Root object is not QQuickAnimatedImage";
            delete wallpaperWindow;
            return;
        }
        connect(image,
                &QQuickAnimatedImage::statusChanged,
                window, [window](QQuickImageBase::Status status) {
                    if (status == QQuickImageBase::Ready)
                        window->setLoaded(true);
                });
        image->setSource(QUrl::fromLocalFile(file_source));
        break;
    }

    case QtWayland::treeland_wallpaper_notifier_v1::
        wallpaper_source_type::wallpaper_source_type_video: {
        wallpaperWindow->loadFromModule("com.treeland.wallfactory", "Video");
        QObject *root = wallpaperWindow->rootObject();
        auto *video = qobject_cast<MpvVideoItem *>(root);
        if (!video) {
            qCCritical(WALLPAPER)
            << "Root object is not MpvVideoItem";
            delete wallpaperWindow;
            return;
        }

        connect(video,
            &MpvVideoItem::fileLoaded,
            window,[window]() {
                window->setLoaded(true);
            },
            Qt::SingleShotConnection);
        video->setSource(file_source);
        break;
    }

    case wallpaper_source_type_shader:
        loadShader(wallpaperWindow, window);
        break;

    default:
        qCCritical(WALLPAPER) << "Unsupported wallpaper source type:"
                              << source_type;
        delete wallpaperWindow;
        return;
    }

    wallpaperWindow->setProperty(WALLPAPERSOURCE, file_source);
    wallpaperWindow->resize(maxScreenSize());
    wallpaperWindow->show();
    m_windows.append(wallpaperWindow);
    if (source_type == wallpaper_source_type_shader)
        return;

    connect(window,
            &WallpaperWindow::playChanged,
            this,
            &TreelandWallpaperNotifierClientV1::onPlayChanged);
    connect(window,
            &WallpaperWindow::slowDownChanged,
            this,
            &TreelandWallpaperNotifierClientV1::onSlowDownChanged);
}

void TreelandWallpaperNotifierClientV1::treeland_wallpaper_notifier_v1_remove(const QString &file_source)
{
    for (auto window : std::as_const(m_windows)) {
        if (window->property(WALLPAPERSOURCE).toString() == file_source) {
            m_windows.removeOne(window);
            delete window;

            return;
        }
    }
}

void TreelandWallpaperNotifierClientV1::updateAllRefreshInterval()
{
    int minRefreshInterval = minScreenRefreshIntervalMs();
    for (auto *window : std::as_const(m_windows)) {
        QObject *root = window->rootObject();
        auto *video = qobject_cast<MpvVideoItem *>(root);
        if (!video) {
            continue;
        }

        video->setRefreshInterval(minRefreshInterval);
    }
}

void TreelandWallpaperNotifierClientV1::updateAllWallpaperViewSizes()
{
    const QSize size = maxScreenSize();
    if (!size.isValid())
        return;

    for (QQuickView *view : std::as_const(m_windows)) {
        if (!view)
            continue;

        view->resize(size);
    }
}

void TreelandWallpaperNotifierClientV1::onScreenAdded(QScreen *screen)
{
    connect(screen, &QScreen::geometryChanged,
            this, &TreelandWallpaperNotifierClientV1::updateAllWallpaperViewSizes);

    updateAllWallpaperViewSizes();
    updateAllRefreshInterval();
}

void TreelandWallpaperNotifierClientV1::onScreenRemoved(QScreen *screen)
{
    disconnect(screen, &QScreen::geometryChanged,
               this, &TreelandWallpaperNotifierClientV1::updateAllWallpaperViewSizes);

    updateAllWallpaperViewSizes();
    updateAllRefreshInterval();
}

void TreelandWallpaperNotifierClientV1::onPlayChanged(bool play)
{
    WallpaperWindow *send = static_cast<WallpaperWindow *>(sender());
    QQuickView *wallpaperWindow = static_cast<QQuickView *>(send->parentWindow());
    QObject *root = wallpaperWindow->rootObject();
    auto *video = qobject_cast<MpvVideoItem *>(root);
    if (video) {
        video->setPause(!play);
    } else {
        if (QQuickAnimatedImage *image = qobject_cast<QQuickAnimatedImage *>(root)) {
            if (image->frameCount() > 1) {
                image->setPaused(!play);
            }
        } else {
            qCCritical(WALLPAPER) << "Unsupported wallpaper Object";
        }
    }
}

void TreelandWallpaperNotifierClientV1::onSlowDownChanged(uint32_t duration)
{
    WallpaperWindow *send = static_cast<WallpaperWindow *>(sender());
    QQuickView *wallpaperWindow = static_cast<QQuickView *>(send->parentWindow());
    QObject *root = wallpaperWindow->rootObject();
    auto *video = qobject_cast<MpvVideoItem *>(root);
    if (video) {
        video->slowDown(duration);
    } else {
        if (QQuickAnimatedImage *image = qobject_cast<QQuickAnimatedImage *>(root)) {
            if (image->frameCount() > 1) {
                image->setPaused(true);
            }
        } else {
            qCCritical(WALLPAPER) << "Unsupported wallpaper Object";
        }
    }
}
