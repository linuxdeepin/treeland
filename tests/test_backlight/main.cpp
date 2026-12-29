// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "output/backlight.h"
#include "output/lightness.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

// Runs Backlight on a directory that looks like /sys/class/backlight.
class BacklightTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_root;
    int m_devices = 0;

    void write(const QString &file, const QByteArray &value)
    {
        QFile f(m_root.filePath(file));
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(value + '\n'), value.size() + 1);
    }

    QString createDevice(int maxLevel, int level, const QByteArray &scale)
    {
        const QString name = QStringLiteral("backlight%1").arg(m_devices++);
        QDir(m_root.path()).mkdir(name);
        write(name + "/max_brightness", QByteArray::number(maxLevel));
        write(name + "/brightness", QByteArray::number(level));
        if (!scale.isEmpty())
            write(name + "/scale", scale);
        return name;
    }

    int level(const QString &name) const
    {
        QFile f(m_root.filePath(name + "/brightness"));
        return f.open(QIODevice::ReadOnly) ? f.readAll().trimmed().toInt() : -1;
    }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_root.isValid());
    }

    void writtenLevel_data()
    {
        QTest::addColumn<QByteArray>("scale");
        QTest::addColumn<qreal>("brightness");
        QTest::addColumn<int>("expected");

        for (const char *scale : { "", "unknown", "non-linear" }) {
            const QByteArray name = *scale ? scale : "no scale";
            QTest::addRow("%s 0%%", name.constData()) << QByteArray(scale) << 0.0 << 0;
            QTest::addRow("%s 10%%", name.constData()) << QByteArray(scale) << 0.1 << 50;
            QTest::addRow("%s 50%%", name.constData()) << QByteArray(scale) << 0.5 << 250;
            QTest::addRow("%s 75%%", name.constData()) << QByteArray(scale) << 0.75 << 375;
            QTest::addRow("%s 100%%", name.constData()) << QByteArray(scale) << 1.0 << 500;
        }
        QTest::addRow("linear 0%%") << QByteArray("linear") << 0.0 << 0;
        QTest::addRow("linear 10%%") << QByteArray("linear") << 0.1 << 6;
        QTest::addRow("linear 30%%") << QByteArray("linear") << 0.3 << 32;
        QTest::addRow("linear 50%%") << QByteArray("linear") << 0.5 << 93;
        QTest::addRow("linear 75%%") << QByteArray("linear") << 0.75 << 242;
        QTest::addRow("linear 100%%") << QByteArray("linear") << 1.0 << 500;
    }

    void writtenLevel()
    {
        QFETCH(QByteArray, scale);
        QFETCH(qreal, brightness);
        QFETCH(int, expected);

        const QString name = createDevice(500, 400, scale);
        Backlight backlight(name, m_root.path());
        QVERIFY(backlight.setBrightness(brightness));
        QCOMPARE(level(name), expected);

        // What is read back does not depend on what was asked for.
        QCOMPARE(Backlight(name, m_root.path()).brightness(), backlight.brightness());
        QVERIFY(backlight.brightness() >= brightness - 1e-9);
    }

    void everyLevelCanBeSet_data()
    {
        QTest::addColumn<QByteArray>("scale");
        QTest::addColumn<int>("maxLevel");
        for (const char *scale : { "non-linear", "linear" }) {
            for (int maxLevel : { 15, 255, 500, 1023 })
                QTest::addRow("%s %d", scale, maxLevel) << QByteArray(scale) << maxLevel;
        }
    }

    // A higher brightness never gives a lower level, and none is out of reach.
    void everyLevelCanBeSet()
    {
        QFETCH(QByteArray, scale);
        QFETCH(int, maxLevel);

        const QString name = createDevice(maxLevel, 0, scale);
        Backlight backlight(name, m_root.path());
        int previous = 0;
        for (int i = 1; i <= maxLevel * 10; ++i) {
            QVERIFY(backlight.setBrightness(i / qreal(maxLevel * 10)));
            const int current = level(name);
            QVERIFY(current >= qMax(previous, 1));
            previous = current;
        }
        QCOMPARE(previous, maxLevel);
    }

    // The driver refuses the level or the file cannot be opened.
    void failedWrite_data()
    {
        QTest::addColumn<QByteArray>("scale");
        QTest::addRow("non-linear") << QByteArray("non-linear");
        QTest::addRow("linear") << QByteArray("linear");
    }

    void failedWrite()
    {
        QFETCH(QByteArray, scale);

        const QString name = createDevice(500, 100, scale);
        Backlight backlight(name, m_root.path());
        const qreal before = backlight.brightness();
        const QString file = m_root.filePath(name + "/brightness");
        QVERIFY(QFile::remove(file));
        QVERIFY(QDir().mkdir(file)); // not writable for root either

        QVERIFY(!backlight.setBrightness(before + 0.001));
        QCOMPARE(backlight.brightness(), before);
        QVERIFY(!backlight.setBrightness(1.0));
        QCOMPARE(backlight.brightness(), before);

        QVERIFY(QDir().rmdir(file));
        QVERIFY(QFile::link(QStringLiteral("/dev/full"), file));
        QVERIFY(!backlight.setBrightness(1.0));
        QCOMPARE(backlight.brightness(), before);
    }

    void lightnessEndpoints()
    {
        QCOMPARE(lightnessToLuminance(0.0), 0.0);
        QCOMPARE(lightnessToLuminance(1.0), 1.0);
        QCOMPARE(luminanceToLightness(0.0), 0.0);
        QCOMPARE(luminanceToLightness(1.0), 1.0);
    }
};

QTEST_APPLESS_MAIN(BacklightTest)

#include "main.moc"
