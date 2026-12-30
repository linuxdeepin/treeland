// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "shaderimport.h"
#include "shaderpackage.h"

#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLibraryInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <cstdio>
#include <pwd.h>
#include <unistd.h>
#include <utility>

static bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.flush()
        && file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
}

static bool addSlider(QStringView annotation, QVariantList &sliders, int &used)
{
    const auto fields = annotation.toString().simplified().split(' ');
    if (fields.size() != 6 || fields[0] != "@param" || fields[1].size() != 1)
        return false;
    const int index = QStringLiteral("xyzw").indexOf(fields[1]);
    if (index < 0 || (used & (1 << index)))
        return false;
    double numbers[3];
    for (int i = 0; i < 3; ++i) {
        bool ok;
        numbers[i] = fields[i + 3].toDouble(&ok);
        if (!ok || !qIsFinite(float(numbers[i])))
            return false;
    }
    const auto &[low, high, value] = numbers;
    if (low >= high || value < low || value > high)
        return false;
    used |= 1 << index;
    sliders.emplaceBack(QVariantList { fields[2], low, high, value, index });
    return true;
}

static QString bakeShader(const QFileInfo &file, const QTemporaryDir &preview, bool shadertoy,
                          bool textured, QVariantMap &layer, QVariantList &sliders)
{
    QString path = file.absoluteFilePath();
    const auto output = preview.filePath("fragment.qsb");
    if (file.suffix() == "qsb") {
        if (shadertoy || !QFile::copy(path, output))
            return QObject::tr("无法导入 QSB 文件，请选择原生 Shader 格式。");
        return {};
    }

    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return input.errorString();
    auto source = QString::fromUtf8(input.readAll());
    // Match complete comments before identifiers so examples in comments don't request inputs.
    static const QRegularExpression tokens(
        R"(/\*[\s\S]*?\*/|//[^\n]*|\b(?:main|render|texture0|time|pointer|pointerActive|center|press[0-5]|trail(?:[0-9]|1[01]))\b)");
    int used = 0;
    bool main = false, render = false, texture = false;
    bool time = false, pointer = false, presses = false, trails = false;
    for (const auto &match : tokens.globalMatch(source)) {
        const auto token = match.capturedView();
        if (token.startsWith(u"//")) {
            const auto comment = token.sliced(2).trimmed();
            if (comment.startsWith(u"@param") && !addSlider(comment, sliders, used))
                return QObject::tr("第 %1 行参数无效。请使用 // @param x 名称 最小值 最大值 默认值，"
                                   "分量 x/y/z/w 不可重复，默认值须在范围内。")
                    .arg(QStringView(source).left(match.capturedStart()).count('\n') + 1);
        } else if (token == u"main") {
            main = true;
        } else if (token == u"render") {
            render = true;
        } else if (token == u"texture0") {
            texture = true;
        } else if (token == u"time") {
            time = true;
        } else if (token == u"pointer" || token == u"pointerActive" || token == u"center") {
            pointer = true;
        } else if (token.startsWith(u"press")) {
            presses = true;
        } else if (token.startsWith(u"trail")) {
            trails = true;
        }
    }

    if (shadertoy || (render && !main)) {
        QFile inputs(":/sources/inputs.glsl");
        if (!inputs.open(QIODevice::ReadOnly))
            return inputs.errorString();
        QByteArray wrapped = "#version 440\n#define TIDE_INPUTS\n";
        if (presses)
            wrapped += "#define PRESS_INPUTS\n";
        if (trails)
            wrapped += "#define RAIN_INPUTS\n";
        wrapped += inputs.readAll();
        if (shadertoy ? textured : texture)
            wrapped += "\nlayout(binding = 1) uniform sampler2D texture0;\n";
        if (shadertoy) {
            wrapped += R"(
#define iTime time
#define iResolution vec3(resolution, 1.0)
#define iMouse vec4(vec2(pointer.x, 1.0 - pointer.y) * resolution * pointerActive, 0.0, 0.0)
)";
            if (textured)
                wrapped += "#define iChannel0 texture0\n";
        } else {
            layer.insert("pointer", pointer || presses || trails);
            layer.insert("animated", time || presses || trails);
        }
        static const QRegularExpression version(R"((?m)^\h*#\h*version\b[^\n]*)");
        wrapped += "\n#line 1\n";
        wrapped += source.remove(version).toUtf8();
        wrapped += shadertoy ? R"(
void main() {
    mainImage(fragColor, vec2(qt_TexCoord0.x, 1.0 - qt_TexCoord0.y) * resolution);
    fragColor *= qt_Opacity;
}
)" : "\nvoid main() { fragColor = render(qt_TexCoord0) * qt_Opacity; }\n";
        path = preview.filePath("wrapped.frag");
        if (!writeFile(path, wrapped))
            return QObject::tr("无法写入临时 Shader 文件。");
    }

    const auto bin = QLibraryInfo::path(QLibraryInfo::BinariesPath);
    QString qsb = QStandardPaths::findExecutable("qsb", { bin });
    if (qsb.isEmpty())
        qsb = QStandardPaths::findExecutable("qsb");
    if (qsb.isEmpty())
        return QObject::tr("缺少 Qt 6 qsb。请安装 qt6-shader-baker，或导入 .qsb 文件。");
    QProcess compiler;
    compiler.start(qsb, { "--qt6", "-o", output, path });
    if (!compiler.waitForFinished(10000) || compiler.exitStatus() != QProcess::NormalExit
        || compiler.exitCode() != 0) {
        const auto log = compiler.readAllStandardError().trimmed();
        return log.isEmpty() ? QObject::tr("无法编译 Shader。") : QString::fromLocal8Bit(log);
    }
    if (path != file.absoluteFilePath())
        QFile::remove(path);
    return {};
}

QVariantMap previewShader(const QUrl &source, bool shadertoy, bool textured, QTemporaryDir &directory)
{
    const QFileInfo file(source.toLocalFile());
    if (!source.isLocalFile() || !source.authority().isEmpty() || source.hasQuery() || source.hasFragment()
        || !file.isFile() || !file.isReadable() || (file.suffix() != "frag" && file.suffix() != "qsb")
        || file.size() > 16 * 1024 * 1024 || !directory.isValid())
        return { { "error", QObject::tr("请选择可读取的本地 .frag 或 .qsb 文件（最大 16 MiB）。") } };

    QTemporaryDir preview(directory.filePath("preview-XXXXXX"));
    if (!preview.isValid())
        return { { "error", preview.errorString() } };
    const auto binary = preview.filePath("fragment.qsb");
    QVariantMap layer { { "type", "shader" }, { "name", file.completeBaseName() },
                        { "visible", true }, { "opacity", 1.0 }, { "pointer", true }, { "animated", true },
                        { "format", shadertoy ? (textured ? 2 : 1) : 0 }, { "origin", source },
                        { "source", QUrl::fromLocalFile(binary) } };
    QVariantList sliders;
    const auto error = bakeShader(file, preview, shadertoy, textured, layer, sliders);
    if (!error.isEmpty())
        return { { "error", error } };
    bool presses = false;
    const auto sampler = ShaderPackage::usesTexture(binary, &presses);
    if (!sampler || !QFile::setPermissions(binary, QFile::ReadOwner | QFile::WriteOwner))
        return { { "error", QObject::tr("需要有效的片段 Shader，仅支持 binding 1 的 sampler2D texture0。") } };
    layer.insert("textured", *sampler);
    layer.insert("presses", presses);
    QVariantList parameters { 0.0, 0.0, 0.0, 0.0 };
    if (sliders.isEmpty()) {
        for (int i = 0; i < 4; ++i)
            sliders.emplaceBack(QVariantList { QStringLiteral("XYZW").mid(i, 1), -2.0, 2.0, 0.0, i });
    } else {
        for (const auto &slider : std::as_const(sliders)) {
            const auto fields = slider.toList();
            parameters[fields[4].toInt()] = fields[3];
        }
    }
    layer.insert("sliders", sliders);
    layer.insert("parameters", parameters);
    preview.setAutoRemove(false);
    return layer;
}

// The system compositor and its factory run with ProtectHome=yes.
static constexpr auto packageTemplate = "/var/lib/treeland-wallpapers/wallpaper-XXXXXX";

static bool sharePackage(const QTemporaryDir &package)
{
    const auto *service = getpwnam("dde");
    if (!service || service->pw_uid == getuid())
        return true;
    QStringList files { "-m", "u:dde:r--" };
    for (const auto &file : QDir(package.path()).entryList(QDir::Files))
        files.append(package.filePath(file));
    return QProcess::execute("/usr/bin/setfacl", files) == 0
        && QProcess::execute("/usr/bin/setfacl", { "-m", "u:dde:--x", package.path() }) == 0;
}

QString prepareMedia(const QString &source)
{
    const auto *service = getpwnam("dde");
    if (!service || service->pw_uid == getuid())
        return source;

    const QFileInfo file(source);
    bool accessible = !source.startsWith("/home/") && !source.startsWith("/run/user/")
        && !source.startsWith("/root/") && file.permission(QFile::ReadOther);
    auto dir = file.dir();
    while (accessible && !dir.isRoot())
        accessible = QFileInfo(dir.path()).permission(QFile::ExeOther) && dir.cdUp();
    if (accessible)
        return source;

    QTemporaryDir package(packageTemplate);
    if (!package.isValid())
        return {};
    const auto path = package.filePath("media." + file.suffix());
    if (!QFile::copy(source, path) || !QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner)
        || !sharePackage(package))
        return {};
    package.setAutoRemove(false);
    return path;
}

QString prepareScene(const QVariantList &layers)
{
    QTemporaryDir package(packageTemplate);
    if (!package.isValid())
        return {};
    const auto path = package.filePath("wallpaper.json");
    const auto error = ShaderPackage::save(layers, path);
    if (!error.isEmpty()) {
        std::fprintf(stderr, "%s\n", qPrintable(error));
        return {};
    }
    if (!sharePackage(package))
        return {};
    package.setAutoRemove(false);
    return path;
}

QString prepareShader(const QString &source, const QCommandLineParser &parser)
{
    if (source.endsWith(".json")) {
        const auto package = ShaderPackage::load(source);
        return package ? prepareScene(package->layers) : QString();
    }

    QTemporaryDir preview;
    const auto texture = parser.value("texture0");
    auto shader = previewShader(QUrl::fromLocalFile(source), parser.isSet("shadertoy"),
                                !texture.isEmpty(), preview);
    if (shader.contains("error")) {
        std::fprintf(stderr, "%s\n", qPrintable(shader.value("error").toString()));
        return {};
    }
    shader.insert("pointer", parser.isSet("pointer"));
    if (parser.isSet("parameters")) {
        const auto values = QJsonDocument::fromJson("[" + parser.value("parameters").toUtf8() + "]").array();
        if (values.size() != 4)
            return {};
        for (const auto &value : values) {
            if (!qIsFinite(float(value.toDouble(qQNaN()))))
                return {};
        }
        shader.insert("parameters", values.toVariantList());
    }
    QVariantList layers;
    if (!texture.isEmpty()) {
        const QFileInfo image(texture);
        layers.append(QVariantMap { { "type", "image" }, { "name", image.completeBaseName() },
                                    { "visible", true }, { "opacity", 1.0 },
                                    { "source", QUrl::fromLocalFile(image.absoluteFilePath()) } });
    }
    layers.append(shader);
    return prepareScene(layers);
}
