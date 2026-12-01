// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "dconfig/effectlevel.h"
#include "treelanduserconfig.hpp"

#include <DConfig>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>
#include <QVariantMap>

#include <memory>

namespace {

class MemoryConfigBackend : public DTK_CORE_NAMESPACE::DConfigBackend
{
public:
    explicit MemoryConfigBackend(QString backendName)
        : m_name(std::move(backendName))
    {
    }

    bool load(const QString &) override { return true; }
    bool isValid() const override { return true; }
    QStringList keyList() const override { return m_values.keys(); }
    QVariant value(const QString &key, const QVariant &fallback) const override
    {
        return m_values.contains(key) ? m_values.value(key) : fallback;
    }
    void setValue(const QString &key, const QVariant &value) override { m_values.insert(key, value); }
    void reset(const QString &key) override { m_values.remove(key); }
    bool isDefaultValue(const QString &key) const override { return !m_values.contains(key); }
    bool isReadOnly(const QString &) const override { return false; }
    QString name() const override { return m_name; }

private:
    QString m_name;
    QVariantMap m_values;
};

QJsonObject loadMeta(const QString &fileName)
{
    QFile file(QStringLiteral(TREELAND_DCONFIG_DIR "/") + fileName);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

TreelandUserConfig *createMemoryUserConfig(const QString &name, QObject *parent)
{
    auto *backend = new MemoryConfigBackend(name);
    backend->setValue(QStringLiteral("effectLevelsEnabled"),
                      QVariantList{ QStringLiteral("low"),
                                    QStringLiteral("medium"),
                                    QStringLiteral("high") });
    backend->setValue(QStringLiteral("effectLevelLow"), QVariantList{});
    QVariantList mediumList;
    QVariantList highList;
    for (const auto &[keyword, feature] : kEffectFeatureKeywords) {
        const QString key = keyword.toString();
        highList.append(key);
        if (isEffectBitEnabled(kMediumEffectMask, feature))
            mediumList.append(key);
    }
    backend->setValue(QStringLiteral("effectLevelMedium"), mediumList);
    backend->setValue(QStringLiteral("effectLevelHigh"), highList);
    auto *config = TreelandUserConfig::create(backend,
                                              QStringLiteral("org.deepin.dde.treeland"),
                                              QString(),
                                              parent);
    if (!QTest::qWaitFor([config] { return config->isInitializeSucceeded(); }, 3000))
        qWarning() << "Memory DConfig initialization timed out for" << name;
    return config;
}

} // namespace

class EffectLevelTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void schemaDefaultsAndFlags();
    void bitmaskLookupAndSingleKeyUpdates();
    void independentPerItemAndTierSyncPerUser();
};

void EffectLevelTest::schemaDefaultsAndFlags()
{
    QVERIFY(!QFile::exists(QStringLiteral(TREELAND_DCONFIG_DIR "/org.deepin.dde.treeland.effect.json")));
    QVERIFY(!QFile::exists(QStringLiteral(TREELAND_DCONFIG_DIR "/org.deepin.dde.treeland.animation.json")));

    const QJsonObject globalMeta = loadMeta(QStringLiteral("org.deepin.dde.treeland.json"));
    const QJsonObject userMeta = loadMeta(QStringLiteral("org.deepin.dde.treeland.user.json"));

    QVERIFY(!globalMeta.isEmpty());
    QVERIFY(!userMeta.isEmpty());
    QCOMPARE(globalMeta.value(QStringLiteral("magic")).toString(), QStringLiteral("dsg.config.meta"));
    QCOMPARE(globalMeta.value(QStringLiteral("version")).toString(), QStringLiteral("1.0"));
    QCOMPARE(userMeta.value(QStringLiteral("magic")).toString(), QStringLiteral("dsg.config.meta"));
    QCOMPARE(userMeta.value(QStringLiteral("version")).toString(), QStringLiteral("1.0"));

    const QJsonObject globalContents = globalMeta.value(QStringLiteral("contents")).toObject();
    QVERIFY(!globalContents.contains(QStringLiteral("effectLevel")));
    QVERIFY(!globalContents.contains(QStringLiteral("effectLevelsEnabled")));
    QVERIFY(!globalContents.contains(QStringLiteral("effectLevels")));
    QVERIFY(!globalContents.contains(QStringLiteral("effectOverrides")));

    const QJsonObject userContents = userMeta.value(QStringLiteral("contents")).toObject();
    const QJsonArray expectedFlags{ QStringLiteral("user-public") };

    const QJsonObject levelEntry = userContents.value(QStringLiteral("effectLevel")).toObject();
    QCOMPARE(levelEntry.value(QStringLiteral("value")).toString(), QStringLiteral("high"));
    QCOMPARE(levelEntry.value(QStringLiteral("flags")).toArray(), expectedFlags);
    QCOMPARE(levelEntry.value(QStringLiteral("permissions")).toString(), QStringLiteral("readwrite"));

    const QJsonObject enabledLevelsEntry =
        userContents.value(QStringLiteral("effectLevelsEnabled")).toObject();
    const QJsonArray expectedEnabledLevels{ QStringLiteral("low"),
                                            QStringLiteral("medium"),
                                            QStringLiteral("high") };
    QCOMPARE(enabledLevelsEntry.value(QStringLiteral("value")).toArray(), expectedEnabledLevels);
    QCOMPARE(enabledLevelsEntry.value(QStringLiteral("flags")).toArray(), expectedFlags);
    QCOMPARE(enabledLevelsEntry.value(QStringLiteral("permissions")).toString(), QStringLiteral("readwrite"));

    QJsonArray expectedMediumPreset;
    QJsonArray expectedHighPreset;
    for (const auto &[keyword, feature] : kEffectFeatureKeywords) {
        const QString key = keyword.toString();
        expectedHighPreset.append(key);
        if (isEffectBitEnabled(kMediumEffectMask, feature))
            expectedMediumPreset.append(key);
    }
    const QJsonObject lowPresetEntry = userContents.value(QStringLiteral("effectLevelLow")).toObject();
    QCOMPARE(lowPresetEntry.value(QStringLiteral("value")).toArray(), QJsonArray{});
    QCOMPARE(lowPresetEntry.value(QStringLiteral("flags")).toArray(), expectedFlags);
    QCOMPARE(lowPresetEntry.value(QStringLiteral("permissions")).toString(), QStringLiteral("readwrite"));

    const QJsonObject mediumPresetEntry = userContents.value(QStringLiteral("effectLevelMedium")).toObject();
    QCOMPARE(mediumPresetEntry.value(QStringLiteral("value")).toArray(), expectedMediumPreset);
    QCOMPARE(mediumPresetEntry.value(QStringLiteral("flags")).toArray(), expectedFlags);
    QCOMPARE(mediumPresetEntry.value(QStringLiteral("permissions")).toString(), QStringLiteral("readwrite"));

    const QJsonObject highPresetEntry = userContents.value(QStringLiteral("effectLevelHigh")).toObject();
    QCOMPARE(highPresetEntry.value(QStringLiteral("value")).toArray(), expectedHighPreset);
    QCOMPARE(highPresetEntry.value(QStringLiteral("flags")).toArray(), expectedFlags);
    QCOMPARE(highPresetEntry.value(QStringLiteral("permissions")).toString(), QStringLiteral("readwrite"));

    QVERIFY(!userContents.contains(QStringLiteral("effectLevels")));
    QVERIFY(!userContents.contains(QStringLiteral("effectOverrides")));

    for (const auto &[keyword, feature] : kEffectFeatureKeywords) {
        Q_UNUSED(feature);
        const QString key = keyword.toString();
        QVERIFY2(userContents.contains(key), qPrintable(key));
        const QJsonObject entry = userContents.value(key).toObject();
        QVERIFY2(entry.value(QStringLiteral("value")).isBool(), qPrintable(key));
        QCOMPARE(entry.value(QStringLiteral("value")).toBool(), true);
        QCOMPARE(entry.value(QStringLiteral("flags")).toArray(), expectedFlags);
        QCOMPARE(entry.value(QStringLiteral("permissions")).toString(), QStringLiteral("readwrite"));
    }

    QVERIFY(userContents.value(QStringLiteral("glassEnabled")).toObject().value(QStringLiteral("value")).isBool());
    QVERIFY(userContents.value(QStringLiteral("lockscreenWallpaperDimEnabled"))
                .toObject()
                .value(QStringLiteral("value"))
                .isBool());
}

void EffectLevelTest::bitmaskLookupAndSingleKeyUpdates()
{
    bool matched = false;
    QCOMPARE(effectMaskForLevelName(u"low", &matched), kLowEffectMask);
    QVERIFY(matched);
    QCOMPARE(effectMaskForLevelName(u"medium", &matched), kMediumEffectMask);
    QVERIFY(matched);
    QCOMPARE(effectMaskForLevelName(u"high", &matched), kHighEffectMask);
    QVERIFY(matched);

    QCOMPARE(effectMaskForLevelName(u"none", &matched), kHighEffectMask);
    QVERIFY(!matched);
    QCOMPARE(effectMaskForLevelName(u"invalid-tier", &matched), kHighEffectMask);
    QVERIFY(!matched);

    QVERIFY(!isEffectBitEnabled(kHighEffectMask, -1));
    QVERIFY(!isEffectBitEnabled(kHighEffectMask, EffectLevel::FeatureCount));

    const QVariantList allEnabled = { QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high") };
    const QVariantList lowMedium = { QStringLiteral("low"), QStringLiteral("medium") };
    const QVariantList lowOnly = { QStringLiteral("low") };
    const QVariantList invalidOnly = { QStringLiteral("none"), 42 };

    QVERIFY(isEffectLevelEnabled(u"low", allEnabled));
    QVERIFY(isEffectLevelEnabled(u"medium", allEnabled));
    QVERIFY(isEffectLevelEnabled(u"high", allEnabled));
    QVERIFY(!isEffectLevelEnabled(u"none", allEnabled));
    QVERIFY(!isEffectLevelEnabled(u"invalid-tier", allEnabled));

    QVERIFY(isEffectLevelEnabled(u"low", lowMedium));
    QVERIFY(isEffectLevelEnabled(u"medium", lowMedium));
    QVERIFY(!isEffectLevelEnabled(u"high", lowMedium));

    QVERIFY(isEffectLevelEnabled(u"low", lowOnly));
    QVERIFY(!isEffectLevelEnabled(u"medium", lowOnly));
    QVERIFY(!isEffectLevelEnabled(u"high", lowOnly));

    QVERIFY(!isEffectLevelEnabled(u"low", QVariantList{}));
    QVERIFY(!isEffectLevelEnabled(u"high", invalidOnly));

    QCOMPARE(effectMaskFromFeatureList(QVariantList{}), kLowEffectMask);
    QCOMPARE(effectMaskFromFeatureList(QVariantList{ QStringLiteral("effectWindowShadow"),
                                                     QStringLiteral("animationWindowOpen"),
                                                     QStringLiteral("unknownKey"),
                                                     123 }),
             effectFeatureBit(EffectLevel::WindowShadow)
                 | effectFeatureBit(EffectLevel::WindowOpen));

    bool changed = false;
    EffectMask mask = kMediumEffectMask;
    mask = updateEffectMaskForKey(mask, u"animationTaskSwitcher", true, &changed);
    QVERIFY(changed);
    QVERIFY(isEffectBitEnabled(mask, EffectLevel::TaskSwitcher));

    mask = updateEffectMaskForKey(mask, u"animationTaskSwitcher", true, &changed);
    QVERIFY(!changed);

    mask = updateEffectMaskForKey(mask, u"effectWindowShadow", false, &changed);
    QVERIFY(changed);
    QVERIFY(!isEffectBitEnabled(mask, EffectLevel::WindowShadow));

    mask = updateEffectMaskForKey(mask, u"unknownKey", true, &changed);
    QVERIFY(!changed);
    mask = updateEffectMaskForKey(mask, u"animationWindowOpen", QStringLiteral("true"), &changed);
    QVERIFY(!changed);
    QVERIFY(!isEffectBitEnabled(mask, EffectLevel::WindowOpen));
}

void EffectLevelTest::independentPerItemAndTierSyncPerUser()
{
    QObject scope;
    auto *userA = createMemoryUserConfig(QStringLiteral("userA"), &scope);
    auto *userB = createMemoryUserConfig(QStringLiteral("userB"), &scope);
    QVERIFY(userA->isInitializeSucceeded());
    QVERIFY(userB->isInitializeSucceeded());

    auto bindTierSync = [](TreelandUserConfig *config) {
        auto lastLevel = std::make_shared<QString>(config->effectLevel());
        QObject::connect(config,
                         &TreelandUserConfig::effectLevelChanged,
                         config,
                         [config, lastLevel] {
                             const QString level = config->effectLevel();
                             if (level == *lastLevel)
                                 return;
                             if (!isEffectLevelEnabled(level, config->effectLevelsEnabled())) {
                                 if (!lastLevel->isEmpty())
                                     config->setEffectLevel(*lastLevel);
                                 return;
                             }
                             *lastLevel = level;
                             applyEffectMaskToConfig(config, effectMaskForLevel(config, level));
                         });
    };
    bindTierSync(userA);
    bindTierSync(userB);

    QCOMPARE(userA->effectLevel(), QStringLiteral("high"));
    QCOMPARE(effectMaskForConfig(userA), kHighEffectMask);
    QCOMPARE(effectMaskForConfig(userB), kHighEffectMask);

    QSignalSpy levelSpy(userA, &TreelandUserConfig::effectLevelChanged);
    userA->setEffectLevel(QStringLiteral("medium"));
    QCOMPARE(levelSpy.count(), 1);
    QCOMPARE(effectMaskForConfig(userA), kMediumEffectMask);
    QCOMPARE(userA->effectWindowShadow(), true);
    QCOMPARE(userA->animationTaskSwitcher(), false);
    QCOMPARE(effectMaskForConfig(userB), kHighEffectMask);

    userA->setAnimationTaskSwitcher(true);
    userA->setEffectWindowShadow(false);
    QCOMPARE(userA->effectLevel(), QStringLiteral("medium"));
    QCOMPARE(effectMaskForConfig(userA),
             (kMediumEffectMask | effectFeatureBit(EffectLevel::TaskSwitcher))
                 & ~effectFeatureBit(EffectLevel::WindowShadow));
    QCOMPARE(effectMaskForConfig(userB), kHighEffectMask);

    userA->setEffectLevel(QStringLiteral("low"));
    QCOMPARE(effectMaskForConfig(userA), kLowEffectMask);
    QCOMPARE(userA->animationTaskSwitcher(), false);
    QCOMPARE(userA->effectWindowCornerRadius(), false);

    userA->setEffectLevel(QStringLiteral("medium"));
    QCOMPARE(effectMaskForConfig(userA), kMediumEffectMask);
    QCOMPARE(userA->animationTaskSwitcher(), false);
    QCOMPARE(userA->effectWindowShadow(), true);

    userA->setEffectLevel(QStringLiteral("high"));
    QCOMPARE(effectMaskForConfig(userA), kHighEffectMask);
    QCOMPARE(effectMaskForConfig(userB), kHighEffectMask);

    userA->setEffectLevel(QStringLiteral("medium"));
    QCOMPARE(effectMaskForConfig(userA), kMediumEffectMask);

    // Per-item tweaks must survive a rejected level change and effectLevel itself must revert.
    userA->setEffectWindowShadow(false);
    userA->setAnimationTaskSwitcher(true);
    const EffectMask tweakedMediumMask =
        (kMediumEffectMask | effectFeatureBit(EffectLevel::TaskSwitcher))
        & ~effectFeatureBit(EffectLevel::WindowShadow);

    userA->setEffectLevelsEnabled({ QStringLiteral("low"), QStringLiteral("medium") });
    userA->setEffectLevel(QStringLiteral("high"));
    QCOMPARE(userA->effectLevel(), QStringLiteral("medium"));
    QCOMPARE(effectMaskForConfig(userA), tweakedMediumMask);
    QCOMPARE(effectMaskForConfig(userB), kHighEffectMask);

    // Re-enabling "high" later must allow switching to it again.
    userA->setEffectLevelsEnabled(
        { QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high") });
    userA->setEffectLevel(QStringLiteral("high"));
    QCOMPARE(userA->effectLevel(), QStringLiteral("high"));
    QCOMPARE(effectMaskForConfig(userA), kHighEffectMask);

    userA->setEffectLevel(QStringLiteral("low"));
    QCOMPARE(userA->effectLevel(), QStringLiteral("low"));
    QCOMPARE(effectMaskForConfig(userA), kLowEffectMask);

    // Customizing a level preset list controls which switches activate on switching to that level.
    userA->setEffectLevelMedium(QVariantList{ QStringLiteral("effectWindowCornerRadius"),
                                              QStringLiteral("animationWindowOpen") });
    userA->setEffectLevel(QStringLiteral("medium"));
    QCOMPARE(userA->effectLevel(), QStringLiteral("medium"));
    QCOMPARE(effectMaskForConfig(userA),
             effectFeatureBit(EffectLevel::WindowCornerRadius)
                 | effectFeatureBit(EffectLevel::WindowOpen));
    QCOMPARE(userA->effectWindowShadow(), false);
    QCOMPARE(userA->animationWindowOpen(), true);

    userA->setGlassEnabled(true);
    QVERIFY(userA->glassEnabled());
}

QTEST_GUILESS_MAIN(EffectLevelTest)

#include "main.moc"
