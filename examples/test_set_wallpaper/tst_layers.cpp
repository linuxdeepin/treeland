// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "shaderimport.h"
#include "shaderpackage.h"

#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTest>
#include <QUrl>

class LayerTest : public QObject
{
    Q_OBJECT

    QTemporaryDir dir;

    QVariantMap compile(const QByteArray &code)
    {
        QFile source(dir.filePath("input.frag"));
        if (!source.open(QIODevice::WriteOnly) || source.write(code) != code.size())
            return {};
        source.close();
        return previewShader(QUrl::fromLocalFile(source.fileName()), false, false, dir);
    }

private Q_SLOTS:
    void imageSuffix()
    {
        QImage image(4, 4, QImage::Format_RGB32);
        image.fill(Qt::blue);
        const auto source = dir.filePath("wallpaper.png");
        QVERIFY(image.save(source));
        QVERIFY(QFile::setPermissions(source, QFile::ReadOwner | QFile::WriteOwner));
        const QVariantMap layer { { "type", "image" }, { "name", "Background" },
                                  { "source", QUrl::fromLocalFile(source) } };
        const auto manifest = dir.filePath("wallpaper.json");
        QCOMPARE(ShaderPackage::save({ layer }, manifest), QString());
        const auto package = ShaderPackage::load(manifest);
        QVERIFY(package);
        QCOMPARE(QFileInfo(package->layers.first().toMap().value("source").toUrl().toLocalFile()).suffix(),
                 QString("png"));
        const auto oldAsset = dir.filePath("old.img");
        QVERIFY(QFile::copy(source, oldAsset));
        QVERIFY(QFile::setPermissions(oldAsset, QFile::ReadOwner | QFile::WriteOwner));
        const auto oldManifest = dir.filePath("old.json");
        QFile old(oldManifest);
        QVERIFY(old.open(QIODevice::WriteOnly));
        QVERIFY(old.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
        QVERIFY(old.write(R"({"version":1,"layers":[{"type":"image","source":"old.img"}]})") > 0);
        old.close();
        const auto oldPackage = ShaderPackage::load(oldManifest);
        QVERIFY(oldPackage);
        QCOMPARE(ShaderPackage::save(oldPackage->layers, dir.filePath("migrated.json")), QString());
        const auto migrated = ShaderPackage::load(dir.filePath("migrated.json"));
        QVERIFY(migrated);
        QVERIFY(migrated->layers.first().toMap().value("source").toUrl().fileName().endsWith(".png"));
    }

    void shaderOriginIsRequired()
    {
        const auto shader = compile("vec4 render(vec2 uv) { return vec4(uv,0,1); }");
        QVERIFY2(!shader.contains("error"), qPrintable(shader.value("error").toString()));
        auto missing = shader;
        missing.remove("origin");
        QCOMPARE(ShaderPackage::save({ missing }, dir.filePath("missing.json")), QString());
        const auto restored = ShaderPackage::load(dir.filePath("missing.json"));
        QVERIFY(restored && restored->layers.size() == 1);
        QVERIFY(!restored->layers.first().toMap().contains("origin"));

        const auto original = dir.filePath("source.frag");
        QFile file(original);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("vec4 render(vec2 uv) { return vec4(uv,0,1); }") > 0);
        file.close();
        auto editable = shader;
        editable.insert("origin", QUrl::fromLocalFile(original));
        const auto manifest = dir.filePath("editable.json");
        QCOMPARE(ShaderPackage::save({ editable }, manifest), QString());
        const auto package = ShaderPackage::load(manifest);
        QVERIFY(package && package->layers.first().toMap().value("origin").toUrl().isLocalFile());
        QVERIFY(QFile::remove(original));
        QVERIFY(!ShaderPackage::save({ editable }, manifest).isEmpty());
        const auto intact = ShaderPackage::load(manifest);
        QVERIFY(intact && intact->layers == package->layers);
    }

    void sparseParameters()
    {
        const auto layer = compile(R"(// @param z 灰度 0 1 0.8
            vec4 render(vec2 uv) { return texture(texture0, uv) * parameters.z; })");
        QVERIFY2(layer.value("textured").toBool(), qPrintable(layer.value("error").toString()));
        QCOMPARE(layer.value("parameters").toList(), QVariantList({0., 0., 0.8, 0.}));
        QCOMPARE(layer.value("sliders").toList().first().toList().last().toInt(), 2);
        QVERIFY(!layer.value("pointer").toBool());
        QVERIFY(!layer.value("animated").toBool());
        const QByteArray valid = "vec4 render(vec2 uv) { return vec4(uv,0,1); }";
        QVERIFY(compile("// @param x A 0 1 0\n// @param x B 0 1 1\n" + valid).contains("error"));
        QVERIFY(compile("// @param w A 0 1 2\n" + valid).contains("error"));
        QVERIFY(compile("vec4 render(vec2 uv) {return texture(texture1,uv);}").contains("error"));
    }

    void legacyOrder()
    {
        const auto effect = compile("vec4 render(vec2 uv) {return texture(texture0,uv);}");
        const auto binary = effect.value("source").toUrl().toLocalFile();
        const auto path = dir.filePath("old.json");
        QVERIFY(QFile::copy(binary,dir.filePath("rain.qsb")));
        QImage image(4,4,QImage::Format_RGB32);
        image.fill(Qt::blue);
        QVERIFY(image.save(dir.filePath("photo.png")));
        QVERIFY(QFile::setPermissions(dir.filePath("photo.png"), QFile::ReadOwner | QFile::WriteOwner));
        QFile out(path);
        QVERIFY(out.open(QIODevice::WriteOnly));
        QVERIFY(out.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
        QVERIFY(out.write(R"({"version":1,"shader":"rain.qsb","inputs":["resolution","pointer"],
            "textures":{"texture0":"photo.png"},"showClock":true,"clockStyle":"serif"})") > 0);
        out.close();
        auto scene = ShaderPackage::load(path);
        QVERIFY(scene && scene->tracksPointer && !scene->tracksPress);
        QCOMPARE(scene->layers.size(), 3);
        QCOMPARE(scene->layers[0].toMap().value("type").toString(), QString("image"));
        QCOMPARE(scene->layers[1].toMap().value("style").toString(), QString("serif"));
        QVERIFY(scene->layers[2].toMap().value("textured").toBool());
        QVERIFY(QDir(dir.path()).mkdir("sub"));
        QFile escaped(dir.filePath("sub/wallpaper.json"));
        QVERIFY(escaped.open(QIODevice::WriteOnly));
        QVERIFY(escaped.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
        QVERIFY(escaped.write(R"({"version":1,"layers":[{"type":"image","source":"../photo.png"}]})") > 0);
        escaped.close();
        QVERIFY(!ShaderPackage::load(escaped.fileName()));
    }

    void portableScene()
    {
        const auto source = compile("vec4 render(vec2 uv) {return vec4(uv,daytime,1.0);}");
        QVERIFY2(!source.contains("error"), qPrintable(source.value("error").toString()));
        QCOMPARE(source.value("sliders").toList().size(), 4);
        QVERIFY(!source.value("textured").toBool());
        const auto filter = compile("vec4 render(vec2 uv) {return texture(texture0,uv+press0.xy);}");
        const QVariantMap clock { { "type", "clock" }, { "style", "dial" } };
        auto second = filter;
        second.insert("parameters", QVariantList { 1., 0., 0., 0. });
        second.insert("pointer", false);
        QTemporaryDir package;
        const auto path = package.filePath("wallpaper.json");
        const QVariantList layers { source, clock, filter, second };
        QCOMPARE(ShaderPackage::save(layers,path), QString());
        const auto loaded = ShaderPackage::load(path);
        QVERIFY(loaded && loaded->tracksPress && loaded->tracksPointer);
        QCOMPARE(loaded->layers.size(), 4);
        QCOMPARE(loaded->layers[1].toMap().value("style").toString(), QString("dial"));
        QCOMPARE(loaded->layers[2].toMap().value("parameters").toList().first().toDouble(), 0.);
        QCOMPARE(loaded->layers[3].toMap().value("parameters").toList().first().toDouble(), 1.);
        const auto file = loaded->layers[0].toMap().value("source").toUrl().toLocalFile();
        QCOMPARE(QFileInfo(file).absolutePath(),package.path());
        QVERIFY(!ShaderPackage::save({filter},path).isEmpty());
        QVERIFY(!ShaderPackage::save({source,filter,filter,filter,filter},path).isEmpty());
        QVERIFY(!ShaderPackage::save(QVariantList(9,clock),path).isEmpty());
        const auto intact = ShaderPackage::load(path);
        QVERIFY(intact && intact->layers == loaded->layers);
        auto hidden = filter;
        hidden.insert("visible",false);
        auto flip = clock;
        flip.insert("style", "flip");
        auto horizon = clock;
        horizon.insert("style", "horizon");
        const QVariantList full { source, hidden, second, second, clock, flip, horizon, clock };
        QCOMPARE(ShaderPackage::save(full,path), QString());
        const auto quiet = ShaderPackage::load(path);
        QVERIFY(quiet && !quiet->tracksPress && !quiet->tracksPointer);
        QCOMPARE(quiet->layers.size(), 8);
        QCOMPARE(quiet->layers[5].toMap().value("style").toString(), QString("flip"));
        QCOMPARE(quiet->layers[6].toMap().value("style").toString(), QString("horizon"));
    }
};

QTEST_GUILESS_MAIN(LayerTest)
#include "tst_layers.moc"
