// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "input/libinputconfig.h"
#include "seatuserconfig.hpp"

#include <DConfig>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>
#include <QVariantMap>
#include <QXmlStreamReader>

#include <linux/input-event-codes.h>

#include <utility>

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
    void setValue(const QString &key, const QVariant &value) override
    {
        m_values.insert(key, value);
    }
    void reset(const QString &key) override { m_values.remove(key); }
    bool isDefaultValue(const QString &key) const override { return !m_values.contains(key); }
    bool isReadOnly(const QString &) const override { return false; }
    QString name() const override { return m_name; }

private:
    QString m_name;
    QVariantMap m_values;
};

QJsonObject loadSeatMeta()
{
    QFile file(QStringLiteral(TREELAND_DCONFIG_DIR
                              "/org.deepin.dde.treeland.user.seat.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

} // namespace

class MouseScrollSettingsTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void schemaDefaultsAndFlags();
    void generatedPropertiesAndSignals();
    void valueValidation();
    void dbusIntrospection();
};

void MouseScrollSettingsTest::schemaDefaultsAndFlags()
{
    const QJsonObject meta = loadSeatMeta();
    QVERIFY(!meta.isEmpty());
    QCOMPARE(meta.value(QStringLiteral("magic")).toString(), QStringLiteral("dsg.config.meta"));
    QCOMPARE(meta.value(QStringLiteral("version")).toString(), QStringLiteral("1.0"));

    const QJsonObject contents = meta.value(QStringLiteral("contents")).toObject();
    const QJsonArray expectedFlags{ QStringLiteral("user-public") };
    const auto checkEntry = [&contents, &expectedFlags](const QString &key, const QJsonValue &value) {
        const QJsonObject entry = contents.value(key).toObject();
        QCOMPARE(entry.value(QStringLiteral("value")), value);
        QCOMPARE(entry.value(QStringLiteral("serial")).toInt(), 0);
        QCOMPARE(entry.value(QStringLiteral("flags")).toArray(), expectedFlags);
        QVERIFY(!entry.value(QStringLiteral("name")).toString().isEmpty());
        QVERIFY(!entry.value(QStringLiteral("name[zh_CN]")).toString().isEmpty());
        QVERIFY(!entry.value(QStringLiteral("description")).toString().isEmpty());
        QVERIFY(!entry.value(QStringLiteral("description[zh_CN]")).toString().isEmpty());
        QCOMPARE(entry.value(QStringLiteral("permissions")).toString(),
                 QStringLiteral("readwrite"));
        QCOMPARE(entry.value(QStringLiteral("visibility")).toString(),
                 QStringLiteral("public"));
    };

    checkEntry(QStringLiteral("mouseScrollMethod"), QJsonValue(0));
    checkEntry(QStringLiteral("mouseScrollButton"), QJsonValue(BTN_MIDDLE));
    checkEntry(QStringLiteral("mouseScrollButtonLock"), QJsonValue(false));
}

void MouseScrollSettingsTest::generatedPropertiesAndSignals()
{
    auto *backend = new MemoryConfigBackend(QStringLiteral("mouseScroll"));
    auto *config = SeatUserDConfig::create(backend,
                                           QStringLiteral("org.deepin.dde.treeland"),
                                           QStringLiteral("/seat0"),
                                           this);
    QTRY_VERIFY(config->isInitializeSucceeded());

    QCOMPARE(config->mouseScrollMethod(), 0);
    QCOMPARE(config->mouseScrollButton(), BTN_MIDDLE);
    QCOMPARE(config->mouseScrollButtonLock(), false);

    QSignalSpy methodChanged(config, &SeatUserDConfig::mouseScrollMethodChanged);
    QSignalSpy buttonChanged(config, &SeatUserDConfig::mouseScrollButtonChanged);
    QSignalSpy lockChanged(config, &SeatUserDConfig::mouseScrollButtonLockChanged);
    QSignalSpy valueChanged(config, &SeatUserDConfig::valueChanged);

    config->setMouseScrollMethod(LIBINPUT_CONFIG_SCROLL_ON_BUTTON_DOWN);
    config->setMouseScrollButton(BTN_BACK);
    config->setMouseScrollButtonLock(true);

    QCOMPARE(config->mouseScrollMethod(), LIBINPUT_CONFIG_SCROLL_ON_BUTTON_DOWN);
    QCOMPARE(config->mouseScrollButton(), BTN_BACK);
    QCOMPARE(config->mouseScrollButtonLock(), true);
    QCOMPARE(methodChanged.count(), 1);
    QCOMPARE(buttonChanged.count(), 1);
    QCOMPARE(lockChanged.count(), 1);
    QCOMPARE(valueChanged.count(), 3);
    QCOMPARE(valueChanged.at(0).at(0).toString(), QStringLiteral("mouseScrollMethod"));
    QCOMPARE(valueChanged.at(1).at(0).toString(), QStringLiteral("mouseScrollButton"));
    QCOMPARE(valueChanged.at(2).at(0).toString(),
             QStringLiteral("mouseScrollButtonLock"));
}

void MouseScrollSettingsTest::valueValidation()
{
    QVERIFY(isValidMouseScrollMethod(LIBINPUT_CONFIG_SCROLL_NO_SCROLL));
    QVERIFY(isValidMouseScrollMethod(LIBINPUT_CONFIG_SCROLL_2FG));
    QVERIFY(isValidMouseScrollMethod(LIBINPUT_CONFIG_SCROLL_EDGE));
    QVERIFY(isValidMouseScrollMethod(LIBINPUT_CONFIG_SCROLL_ON_BUTTON_DOWN));
    QVERIFY(isValidMouseScrollMethod(LIBINPUT_CONFIG_SCROLL_CIRCULAR));

    QVERIFY(!isValidMouseScrollMethod(3));
    QVERIFY(!isValidMouseScrollMethod(5));
    QVERIFY(!isValidMouseScrollMethod(9));
    QVERIFY(!isValidMouseScrollMethod(16));

    QVERIFY(isValidMouseScrollButton(0));
    QVERIFY(isValidMouseScrollButton(BTN_MISC));
    QVERIFY(isValidMouseScrollButton(BTN_LEFT));
    QVERIFY(isValidMouseScrollButton(BTN_MIDDLE));
    QVERIFY(isValidMouseScrollButton(BTN_TASK));
    QVERIFY(!isValidMouseScrollButton(BTN_MISC - 1));
    QVERIFY(!isValidMouseScrollButton(BTN_JOYSTICK));
    QVERIFY(!isValidMouseScrollButton(BTN_TASK + 1));
}

void MouseScrollSettingsTest::dbusIntrospection()
{
    QFile file(QStringLiteral(TREELAND_DBUS_DIR "/org.deepin.compositor1.xml"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray xml = file.readAll();

    QXmlStreamReader reader(xml);
    QStringList methods;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement() && reader.name() == QLatin1String("method"))
            methods.append(reader.attributes().value(QLatin1String("name")).toString());
    }
    QVERIFY2(!reader.hasError(), qPrintable(reader.errorString()));
    QVERIFY(methods.contains(QStringLiteral("GetMouseScrollSettings")));
    QVERIFY(methods.contains(QStringLiteral("SetMouseScrollSettings")));
    QVERIFY(xml.contains("<arg type=\"a{sv}\" direction=\"out\" name=\"settings\"/>"));
    QVERIFY(xml.contains("<arg type=\"u\" direction=\"in\" name=\"method\"/>"));
    QVERIFY(xml.contains("<arg type=\"b\" direction=\"in\" name=\"buttonLock\"/>"));
}

QTEST_GUILESS_MAIN(MouseScrollSettingsTest)
#include "main.moc"
