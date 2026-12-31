// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "shaderimport.h"
#include "shaderpackage.h"
#include "treelandwallpapermanagerclient.h"

#include <DConfig>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMimeDatabase>
#include <QMimeType>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QScreen>
#include <QSaveFile>
#include <qguiapplication_platform.h>
#include <qpa/qplatformnativeinterface.h>
#include <wayland-client-core.h>

#include <cstdio>
#include <cstdlib>

static QScreen *findScreenByName(const QString &name)
{
    if (name.isEmpty())
        return nullptr;

    const auto screens = QGuiApplication::screens();
    for (QScreen *screen : screens) {
        if (screen->name() == name)
            return screen;
    }

    return nullptr;
}

static uint32_t parseRole(const QString &role)
{
    using Role = QtWayland::treeland_wallpaper_v1::wallpaper_role;
    if (role == "desktop")
        return Role::wallpaper_role_desktop;
    if (role == "lockscreen")
        return Role::wallpaper_role_lockscreen;
    if (role == "both")
        return Role::wallpaper_role_desktop | Role::wallpaper_role_lockscreen;
    return 0;
}

static int fail(const char *message)
{
    std::fprintf(stderr, "%s\n", message);
    return EXIT_FAILURE;
}

static QString requestWallpaper(const QString &outputName, uint32_t role, const QString &path,
                                QVariantMap *current = nullptr)
{
    auto *screen = findScreenByName(outputName);
    if (!screen) {
        std::fputs("Available outputs:\n", stderr);
        for (auto *output : qGuiApp->screens())
            std::fprintf(stderr, " - %s\n", qPrintable(output->name()));
        return QStringLiteral("Select a connected screen with --output.");
    }
    auto *wayland = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    auto *platform = qGuiApp->platformNativeInterface();
    if (!wayland || !platform)
        return QStringLiteral("This example requires a Wayland connection.");
    auto *output = static_cast<wl_output *>(platform->nativeResourceForScreen("output", screen));
    if (!output)
        return QStringLiteral("Failed to get wl_output for the selected screen.");

    TreelandWallpaperManagerV1 manager;
    manager.instantiate();
    if (!manager.isActive())
        return QStringLiteral("The compositor does not advertise the wallpaper manager.");
    auto *object = manager.get_treeland_wallpaper(output, nullptr);
    if (!object)
        return QStringLiteral("Failed to create a wallpaper object.");
    TreelandWallpaperV1 wallpaper(object);
    if (current) {
        if (wl_display_roundtrip(wayland->display()) < 0)
            return QStringLiteral("Lost connection to Treeland.");
        *current = wallpaper.desktop();
        return {};
    }
    if (path.endsWith(".json")) {
        if (wallpaper.version() < 2)
            return QStringLiteral("Shader wallpapers require wallpaper manager protocol version 2.");
        wallpaper.set_shader_source(path, role);
    } else {
        const auto mime = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent).name();
        if (mime.startsWith("image/"))
            wallpaper.set_image_source(path, role);
        else if (mime.startsWith("video/"))
            wallpaper.set_video_source(path, role);
        else
            return QStringLiteral("Unsupported wallpaper type.");
    }

    if (wl_display_roundtrip(wayland->display()) < 0 || wallpaper.failed())
        return QStringLiteral("Treeland rejected the wallpaper or lost the connection.");
    return {};
}

class WallpaperEditor : public QObject
{
    Q_OBJECT
public:
    WallpaperEditor()
        : m_config(DTK_CORE_NAMESPACE::DConfig::create("org.deepin.dde.treeland",
                                                      "org.deepin.dde.treeland.user", {}, this))
    {
        if (m_config)
            connect(m_config, &DTK_CORE_NAMESPACE::DConfig::valueChanged,
                    this, &WallpaperEditor::settingChanged);
    }

    Q_SIGNAL void settingChanged(const QString &key);

    Q_INVOKABLE bool writable(const QString &key) const
    {
        return m_config && m_config->isValid() && m_config->keyList().contains(key)
            && !m_config->isReadOnly(key);
    }

    Q_INVOKABLE bool setting(const QString &key) const
    {
        if (!m_config || !m_config->isValid())
            return false;
        const auto value = m_config->value(key, false);
        return key == "wallpaperPlayback" ? value.toString() == "loop" : value.toBool();
    }

    Q_INVOKABLE void setSetting(const QString &key, bool enabled)
    {
        if (!writable(key))
            return;
        if (key == "wallpaperPlayback")
            m_config->setValue(key, enabled ? QStringLiteral("loop") : QStringLiteral("unlock-animation"));
        else
            m_config->setValue(key, enabled);
    }

    Q_INVOKABLE QVariantMap currentWallpaper(const QString &outputName) const
    {
        QVariantMap current;
        requestWallpaper(outputName, 0, {}, &current);
        return current;
    }

    Q_INVOKABLE QUrl defaultImage() const
    {
        const QDir dir("/usr/share/wallpapers/deepin");
        const auto files = dir.entryList({ "*.jpg", "*.png" }, QDir::Files | QDir::Readable);
        return files.isEmpty() ? QUrl() : QUrl::fromLocalFile(dir.filePath(files.first()));
    }

    Q_INVOKABLE QString applyMedia(const QString &outputName, const QString &role,
                                   const QUrl &source, bool video)
    {
        const QFileInfo file(source.toLocalFile());
        if (!file.isFile() || !file.isReadable())
            return tr("请选择可以读取的本地文件。");
        const auto path = file.canonicalFilePath();
        const auto type = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent);
        if (!type.name().startsWith(video ? "video/" : "image/"))
            return video ? tr("请选择视频文件。") : tr("请选择图片文件。");

        const auto shared = prepareMedia(path);
        if (shared.isEmpty())
            return tr("无法共享壁纸，请检查磁盘空间和访问权限。");
        const auto error = requestWallpaper(outputName, parseRole(role), shared);
        if (!error.isEmpty() && shared != path)
            QDir(QFileInfo(shared).absolutePath()).removeRecursively();
        return error;
    }

    Q_INVOKABLE QVariantMap importShader(const QUrl &source, bool toy, bool textured)
    {
        return previewShader(source, toy, textured, m_preview);
    }

    Q_INVOKABLE bool saveSource(const QString &preset, const QUrl &destination,
                                const QVariantList &sliders) const
    {
        QFile shader(":/sources/" + preset + ".frag");
        QFile inputs(":/sources/inputs.glsl");
        QSaveFile file(destination.toLocalFile());
        if (!destination.isLocalFile() || !shader.open(QIODevice::ReadOnly)
            || !inputs.open(QIODevice::ReadOnly) || !file.open(QIODevice::WriteOnly))
            return false;
        auto text = shader.readAll();
        text.replace("#include \"inputs.glsl\"", inputs.readAll());
        for (const auto &entry : sliders) {
            const auto spec = entry.toList();
            const int component = spec[4].toInt();
            auto label = spec[0].toString().simplified().replace(' ', '_');
            text += QString("\n// @param %1 %2 %3 %4 %5\n")
                        .arg(QStringLiteral("xyzw")[component]).arg(label)
                        .arg(spec[1].toDouble()).arg(spec[2].toDouble()).arg(spec[3].toDouble())
                        .toUtf8();
        }
        return file.write(text) == text.size() && file.commit();
    }

    Q_INVOKABLE QVariantList openProject(const QUrl &source) const
    {
        const auto package = ShaderPackage::load(source.toLocalFile());
        return package ? package->layers : QVariantList();
    }

    Q_INVOKABLE QString saveProject(const QUrl &destination, const QVariantList &layers) const
    {
        return ShaderPackage::save(layers, destination.toLocalFile());
    }

    Q_INVOKABLE QString apply(const QString &outputName, const QString &role, const QVariantList &layers)
    {
        const auto path = prepareScene(layers);
        if (path.isEmpty())
            return tr("无法生成壁纸包，请检查纹理、着色器和共享权限。");
        const auto error = requestWallpaper(outputName, parseRole(role), path);
        if (!error.isEmpty())
            QDir(QFileInfo(path).absolutePath()).removeRecursively();
        return error;
    }

private:
    DTK_CORE_NAMESPACE::DConfig *const m_config;
    QTemporaryDir m_preview;
};

int main(int argc, char *argv[])
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "wayland");

    if (argc == 1 && !qEnvironmentVariableIsSet("QT_QUICK_CONTROLS_STYLE"))
        QQuickStyle::setStyle("Chameleon");
    QGuiApplication app(argc, argv);

    if (argc == 1) {
        WallpaperEditor editor;
        QQmlApplicationEngine engine;
        engine.setInitialProperties({ { "editor", QVariant::fromValue(&editor) } });
        engine.load(QUrl("qrc:/Main.qml"));
        return engine.rootObjects().isEmpty() ? EXIT_FAILURE : app.exec();
    }

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Treeland Wallpaper Client"));
    parser.addHelpOption();

    QCommandLineOption outputNameOption(
        QStringLiteral("output"),
        QStringLiteral("Wayland output name (e.g. eDP-1, HDMI-1). Same as wlr-randr output name."),
        QStringLiteral("output-name")
        );
    parser.addOption(outputNameOption);
    parser.addOption({ { "path", "shader" },
                       "Image, video, native .frag, .qsb or wallpaper.json path.", "file" });
    parser.addOption({ "texture0", "Bind an image to sampler texture0 (binding 1).", "image" });
    parser.addOption({ "pointer", "Request normalized pointer position when creating a package." });
    parser.addOption({ "parameters", "Four numeric components for the parameters uniform.", "x,y,z,w" });
    parser.addOption({ "shadertoy", "Wrap mainImage with iTime, iResolution, iMouse and optional iChannel0." });

    QCommandLineOption roleOption(
        QStringLiteral("role"),
        QStringLiteral("Wallpaper role: desktop | lockscreen | both."),
        QStringLiteral("role"),
        QStringLiteral("desktop")
        );
    parser.addOption(roleOption);
    parser.process(app);

    const uint32_t role = parseRole(parser.value(roleOption));
    if (!role || parser.value("path").isEmpty())
        return fail("Expected --path and a role of desktop, lockscreen or both.");

    const QFileInfo file(parser.value("path"));
    if (!file.isFile() || !file.isReadable())
        return fail("Wallpaper must be a readable file.");
    const auto path = file.absoluteFilePath();
    const bool importing = path.endsWith(".frag") || path.endsWith(".qsb");
    if (!importing && (parser.isSet("texture0") || parser.isSet("pointer")
                       || parser.isSet("parameters") || parser.isSet("shadertoy")))
        return fail("Package options require a .frag or .qsb source.");
    if (parser.isSet("shadertoy") && !path.endsWith(".frag"))
        return fail("--shadertoy requires a .frag source.");

    const bool shader = importing || path.endsWith(".json");
    const auto input = file.canonicalFilePath();
    const auto source = shader ? prepareShader(path, parser) : prepareMedia(input);
    if (source.isEmpty())
        return fail("Cannot prepare wallpaper. Check the source, storage directory and permissions.");
    const auto error = requestWallpaper(parser.value(outputNameOption), role, source);
    if (!error.isEmpty()) {
        if (source != input)
            QDir(QFileInfo(source).absolutePath()).removeRecursively();
        return fail(qPrintable(error));
    }
    if (source.endsWith(".json"))
        std::printf("Shader package: %s\n", qPrintable(source));
    return EXIT_SUCCESS;
}

#include "main.moc"
