// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "shaderpackage.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QUrl>
#include <rhi/qshader.h>
#include <rhi/qshaderdescription.h>

#include <memory>
#include <unistd.h>
#include <utility>
#include <vector>

static constexpr qint64 manifestLimit = 64 * 1024;
static constexpr qint64 shaderLimit = 16 * 1024 * 1024;
static constexpr auto privateFile = QFile::ReadOwner | QFile::WriteOwner;

static bool readableFile(const QFileInfo &file)
{
    return file.isFile() && file.isReadable() && !file.isSymLink()
        && !(file.permissions() & (QFile::WriteGroup | QFile::WriteOther));
}

static QJsonObject readManifest(const QFileInfo &info)
{
    QFile file(info.filePath());
    if (!info.filePath().startsWith('/') || info.filePath().contains(QChar::Null)
        || !readableFile(info) || info.size() > manifestLimit || !file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.read(info.size())).object();
}

static bool assetName(const QString &name)
{
    return !name.isEmpty() && !name.contains('/') && !name.contains('\\') && !name.contains(':')
        && !name.contains(QChar::Null) && !name.endsWith(".qml", Qt::CaseInsensitive);
}

static QUrl packageAsset(const QDir &dir, uint owner, const QString &name)
{
    if (!assetName(name))
        return {};
    const QFileInfo asset(dir, name);
    if (!readableFile(asset) || asset.ownerId() != owner)
        return {};
    return QUrl::fromLocalFile(asset.absoluteFilePath());
}

std::optional<bool> ShaderPackage::usesTexture(const QString &path, bool *presses)
{
    QFile binary(path);
    if (!path.endsWith(".qsb") || !binary.open(QIODevice::ReadOnly))
        return std::nullopt;
    const auto size = binary.size();
    if (size <= 0 || size > shaderLimit)
        return std::nullopt;
    const auto shader = QShader::fromSerialized(binary.read(size));
    if (!shader.isValid() || shader.stage() != QShader::FragmentStage)
        return std::nullopt;
    const auto description = shader.description();
    const auto samplers = description.combinedImageSamplers();
    if (samplers.size() > 1 || !description.separateImages().isEmpty()
        || !description.separateSamplers().isEmpty() || !description.storageImages().isEmpty()
        || !description.storageBlocks().isEmpty())
        return std::nullopt;
    if (!samplers.isEmpty()) {
        const auto &input = samplers.first();
        if (input.binding != 1 || input.descriptorSet > 0 || input.name != "texture0"
            || input.type != QShaderDescription::Sampler2D || !input.arrayDims.isEmpty())
            return std::nullopt;
    }
    if (presses) {
        *presses = false;
        const auto blocks = description.uniformBlocks();
        for (const auto &block : blocks) {
            for (const auto &field : block.members)
                *presses |= field.name == "press0";
        }
    }
    return !samplers.isEmpty();
}

static QJsonArray legacyLayers(const QJsonObject &json)
{
    if (!json.value("inputs").isArray())
        return {};
    QJsonObject shader { { "type", "shader" }, { "name", "Shader" }, { "source", json.value("shader") } };
    const auto inputs = json.value("inputs").toArray();
    for (const auto &input : inputs) {
        const auto name = input.toString();
        if (name == "time")
            shader.insert("animated", true);
        else if (name == "pointer")
            shader.insert("pointer", true);
        else if (name == "desktopPress")
            shader.insert("presses", true);
        else if (name != "resolution")
            return {};
    }
    if (shader.contains("presses") && !shader.contains("pointer"))
        return {};
    if (json.contains("parameters"))
        shader.insert("parameters", json.value("parameters"));

    QJsonArray layers;
    if (json.contains("textures")) {
        const auto textures = json.value("textures").toObject();
        if (textures.size() != 1 || !textures.contains("texture0"))
            return {};
        layers.append(QJsonObject { { "type", "image" }, { "name", QObject::tr("图片") },
                                    { "source", textures.value("texture0") } });
    }
    // The old clock was part of the sampled plate, or an overlay on procedural shaders.
    if (layers.isEmpty())
        layers.append(shader);
    if (json.value("showClock").toBool()) {
        QJsonObject clock { { "type", "clock" }, { "name", QObject::tr("时钟") } };
        if (json.contains("clockStyle"))
            clock.insert("style", json.value("clockStyle"));
        if (json.contains("clockOpacity"))
            clock.insert("opacity", json.value("clockOpacity"));
        layers.append(clock);
    }
    if (json.contains("textures"))
        layers.append(shader);
    return layers;
}

static bool validSliders(const QJsonArray &sliders)
{
    int used = 0;
    for (const auto &slider : sliders) {
        const auto fields = slider.toArray();
        if (fields.size() != 5 || fields[0].toString().isEmpty())
            return false;
        const int index = fields[4].toInt(-1);
        const double low = fields[1].toDouble(qQNaN());
        const double high = fields[2].toDouble(qQNaN());
        const double value = fields[3].toDouble(qQNaN());
        if (index < 0 || index > 3 || (used & (1 << index)) || !qIsFinite(float(low))
            || !qIsFinite(float(high)) || !(low < high && low <= value && value <= high))
            return false;
        used |= 1 << index;
    }
    return true;
}

static std::optional<ShaderPackage> parseLayers(const QJsonArray &layers, const QDir &dir, uint owner)
{
    if (layers.isEmpty() || layers.size() > 8)
        return std::nullopt;
    ShaderPackage package;
    bool hasInput = false;
    int shaders = 0;
    for (const auto &entry : layers) {
        const auto item = entry.toObject();
        const auto get = [&](const QString &key, const QJsonValue &fallback) {
            const auto value = item.value(key);
            return value.isUndefined() ? fallback : value;
        };
        const auto type = item.value("type").toString();
        const auto name = get("name", type);
        const auto visible = get("visible", true);
        const auto opacity = get("opacity", type == "clock" ? 0.72 : 1.0).toDouble(-1);
        if (!name.isString() || !visible.isBool() || opacity < 0 || opacity > 1)
            return std::nullopt;
        const bool active = visible.toBool() && opacity > 0;
        QVariantMap layer { { "type", type }, { "name", name.toString() },
                            { "visible", visible.toBool() }, { "opacity", opacity } };
        if (type == "color") {
            const auto color = item.value("color").toString();
            if (color.size() != 7 || !color.startsWith('#') || !QColor::isValidColorName(color))
                return std::nullopt;
            layer.insert("color", color);
        } else if (type == "clock") {
            const auto style = get("style", "rolling").toString();
            const double x = get("x", 0.5).toDouble(-1);
            const double y = get("y", 0.115).toDouble(-1);
            const double scale = get("scale", 1).toDouble(-1);
            if ((style != "rolling" && style != "dial" && style != "serif"
                 && style != "flip" && style != "horizon")
                || x < 0 || x > 1 || y < 0 || y > 1 || scale < 0.4 || scale > 2)
                return std::nullopt;
            layer.insert("style", style);
            layer.insert("x", x);
            layer.insert("y", y);
            layer.insert("scale", scale);
        } else if (type == "image") {
            const auto source = packageAsset(dir, owner, item.value("source").toString());
            if (source.isEmpty() || !QImageReader(source.toLocalFile()).canRead())
                return std::nullopt;
            layer.insert("source", source);
        } else if (type == "shader") {
            if (++shaders > 4)
                return std::nullopt;
            const auto source = packageAsset(dir, owner, item.value("source").toString());
            const auto textured = ShaderPackage::usesTexture(source.toLocalFile());
            if (!textured || (active && *textured && !hasInput))
                return std::nullopt;
            layer.insert("source", source);
            layer.insert("textured", *textured);
            for (const auto *key : { "animated", "pointer", "presses" }) {
                const auto flag = get(key, false);
                if (!flag.isBool())
                    return std::nullopt;
                layer.insert(key, flag.toBool());
            }
            if (active && layer.value("pointer").toBool()) {
                package.tracksPointer = true;
                package.tracksPress |= layer.value("presses").toBool();
            }
            const auto parameters = get("parameters", QJsonArray { 0, 0, 0, 0 }).toArray();
            if (parameters.size() != 4)
                return std::nullopt;
            for (const auto &value : parameters) {
                if (!qIsFinite(float(value.toDouble(qQNaN()))))
                    return std::nullopt;
            }
            layer.insert("parameters", parameters.toVariantList());
            const auto sliders = get("sliders", QJsonArray());
            if (!sliders.isArray() || !validSliders(sliders.toArray()))
                return std::nullopt;
            layer.insert("sliders", sliders.toArray().toVariantList());
            const int format = get("format", 0).toInt(-1);
            if (format < 0 || format > 2)
                return std::nullopt;
            layer.insert("format", format);
            if (item.contains("preset")) {
                const auto preset = item.value("preset").toString();
                if (preset != "rain" && preset != "water" && preset != "fireworks" && preset != "tide")
                    return std::nullopt;
                layer.insert("preset", preset);
            }
            if (item.contains("origin")) {
                const auto origin = item.value("origin").toString();
                if (!assetName(origin) || !origin.endsWith(".frag"))
                    return std::nullopt;
                const auto url = packageAsset(dir, owner, origin);
                if (!url.isEmpty())
                    layer.insert("origin", url);
            }
        } else {
            return std::nullopt;
        }
        package.layers.append(layer);
        hasInput |= active;
    }
    if (!hasInput)
        return std::nullopt;
    return package;
}

std::optional<ShaderPackage> ShaderPackage::load(const QString &manifest)
{
    const QFileInfo info(manifest);
    const auto json = readManifest(info);
    if (json.value("version").toInt() != 1)
        return std::nullopt;
    const auto layers = json.contains("layers") ? json.value("layers").toArray() : legacyLayers(json);
    return parseLayers(layers, info.dir(), info.ownerId());
}

QString ShaderPackage::save(const QVariantList &layers, const QString &manifest)
{
    const QFileInfo info(manifest);
    if (!manifest.startsWith('/') || manifest.contains(QChar::Null) || info.isSymLink()
        || (info.exists() && (!info.isFile() || info.ownerId() != geteuid())))
        return QObject::tr("请选择可写入的本地壁纸包文件。");
    if (layers.isEmpty() || layers.size() > 8)
        return QObject::tr("壁纸包需要 1 到 8 个图层。");

    const auto dir = info.dir();
    const auto prefix = info.fileName() + ".layer-";
    QStringList obsolete;
    const auto old = readManifest(info);
    const auto previous = old.value("version").toInt() == 1 ? old.value("layers").toArray() : QJsonArray();
    static const QRegularExpression generated("^[a-zA-Z0-9]{6}\\.(img|qsb|frag|jpe?g|png|bmp|gif|webp|tiff?|avif|heif|heic|svg)$",
                                              QRegularExpression::CaseInsensitiveOption);
    for (const auto &entry : previous) {
        const auto item = entry.toObject();
        const auto type = item.value("type").toString();
        if (type != "image" && type != "shader")
            continue;
        for (const auto *key : { "source", "origin" }) {
            const auto name = item.value(key).toString();
            if (name.startsWith(prefix) && generated.match(name.mid(prefix.size())).hasMatch()
                && !packageAsset(dir, geteuid(), name).isEmpty())
                obsolete.append(dir.filePath(name));
        }
    }

    // Keep all newly created assets under automatic cleanup until the manifest is committed.
    std::vector<std::unique_ptr<QTemporaryFile>> copies;
    const auto copyAsset = [&](const QUrl &url, QString suffix) -> QString {
        if (!url.isValid() || !url.authority().isEmpty() || url.hasQuery() || url.hasFragment()
            || !url.path().startsWith('/') || url.path().contains(QChar::Null))
            return {};
        const QString path = url.scheme() == "qrc" ? ":" + url.path() : url.toLocalFile();
        const QFileInfo source(path);
        if (!source.isFile() || path.endsWith(".qml", Qt::CaseInsensitive))
            return {};
        if (suffix.isEmpty()) {
            auto extension = source.suffix();
            static const QRegularExpression imageExtension("^[a-zA-Z0-9]{1,12}$");
            if (!imageExtension.match(extension).hasMatch() || extension == "img")
                extension = QString::fromLatin1(QImageReader::imageFormat(path));
            if (extension.isEmpty())
                return {};
            suffix = "." + extension;
        } else if (!path.endsWith(suffix) || source.size() > shaderLimit) {
            return {};
        }
        if (obsolete.removeAll(path))
            return source.fileName();
        QFile input(path);
        auto file = std::make_unique<QTemporaryFile>(dir.filePath(prefix + "XXXXXX" + suffix));
        if (!input.open(QIODevice::ReadOnly) || !file->open() || !file->setPermissions(privateFile))
            return {};
        char buffer[64 * 1024];
        while (!input.atEnd()) {
            const auto size = input.read(buffer, sizeof(buffer));
            if (size <= 0 || file->write(buffer, size) != size)
                return {};
        }
        if (!file->flush())
            return {};
        const auto name = QFileInfo(file->fileName()).fileName();
        file->close();
        copies.push_back(std::move(file));
        return name;
    };

    QJsonArray items;
    for (const auto &entry : layers) {
        auto item = QJsonObject::fromVariantMap(entry.toMap());
        const auto type = item.value("type").toString();
        if (type == "image" || type == "shader") {
            const QUrl url(item.value("source").toString());
            const auto name = copyAsset(url, type == "image" ? "" : ".qsb");
            if (name.isEmpty())
                return QObject::tr("无法复制图层文件：%1").arg(url.fileName());
            item.insert("source", name);
        }
        if (type == "shader") {
            const QUrl origin(item.take("origin").toString());
            if (origin.isLocalFile() && origin.path().endsWith(".frag")) {
                const auto name = copyAsset(origin, ".frag");
                if (name.isEmpty())
                    return QObject::tr("无法保存 Shader 源码：%1").arg(origin.fileName());
                item.insert("origin", name);
            }
        }
        items.append(item);
    }
    const auto package = parseLayers(items, dir, geteuid());
    if (!package)
        return QObject::tr("图层无效，请检查图层顺序、可见性、参数和 Shader 输入。");
    QJsonArray saved;
    for (const auto &entry : package->layers) {
        auto layer = entry.toMap();
        for (const auto *key : { "source", "origin" }) {
            if (layer.contains(key))
                layer.insert(key, layer.value(key).toUrl().fileName());
        }
        saved.append(QJsonObject::fromVariantMap(layer));
    }
    const QJsonObject json { { "version", 1 }, { "layers", saved } };
    const auto data = QJsonDocument(json).toJson(QJsonDocument::Compact);
    if (data.size() > manifestLimit)
        return QObject::tr("壁纸包清单过大。");
    QSaveFile output(manifest);
    if (!output.open(QIODevice::WriteOnly) || !output.setPermissions(privateFile)
        || output.write(data) != data.size() || !output.commit())
        return QObject::tr("无法写入壁纸包：%1").arg(output.errorString());
    for (const auto &file : copies)
        file->setAutoRemove(false);
    for (const auto &path : std::as_const(obsolete))
        QFile::remove(path);
    return {};
}
