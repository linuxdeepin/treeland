// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "backlight.h"

#include "lightness.h"

#include "woutput.h"

#include "common/treelandlogging.h"

Backlight::Backlight(const QString &name, const QString &directory)
    : m_path(directory + QLatin1Char('/') + name)
{
    QFile maxBrightnessFile(m_path + "/max_brightness");
    Q_ASSERT(maxBrightnessFile.open(QIODevice::ReadOnly));

    bool ok = false;
    m_maxBrightness = maxBrightnessFile.readLine().trimmed().toLongLong(&ok);
    maxBrightnessFile.close();
    Q_ASSERT(ok);
    Q_ASSERT(m_maxBrightness > 0);

    QFile brightnessFile(m_path + "/brightness");
    Q_ASSERT(brightnessFile.open(QIODevice::ReadOnly));

    m_brightnessLevel = brightnessFile.readLine().trimmed().toLongLong(&ok);
    brightnessFile.close();
    Q_ASSERT(ok);

    QFile scaleFile(m_path + "/scale");
    if (scaleFile.open(QIODevice::ReadOnly))
        m_linearScale = scaleFile.readLine().trimmed() == "linear";
}

Backlight::~Backlight()
{

}

qreal Backlight::brightness() const
{
    const qreal fraction = m_brightnessLevel / static_cast<qreal>(m_maxBrightness);
    return m_linearScale ? luminanceToLightness(fraction) : fraction;
}

bool Backlight::setBrightness(qreal brightness)
{
    const qreal fraction = m_linearScale ? lightnessToLuminance(qBound(0.0, brightness, 1.0)) : brightness;
    qlonglong brightnessLevel = qMin(qCeil(fraction * m_maxBrightness), m_maxBrightness);

    if (brightnessLevel == m_brightnessLevel)
        return true;

    // Unbuffered, so that write() reports an error of the driver.
    QFile brightnessFile(m_path + "/brightness");
    const QByteArray brightnessStr = QByteArray::number(brightnessLevel);
    if (!brightnessFile.open(QIODevice::WriteOnly | QIODevice::Unbuffered)
        || brightnessFile.write(brightnessStr) != brightnessStr.size()) {
        qCWarning(lcTlOutput) << "Failed to write backlight brightness to" << brightnessFile.fileName()
                              << ":" << brightnessFile.errorString();
        return false;
    }

    m_brightnessLevel = brightnessLevel;
    return true;
}


Backlight* Backlight::createForOutput(WOutput* output)
{
    // query backlight driver through drm connector id
    if (wlr_output_is_drm(output->handle())) {
        QDirIterator backlightIter("/sys/class/backlight", QDir::Dirs | QDir::NoDotAndDotDot);
        uint connectorId = wlr_drm_connector_get_id(output->handle());
        QString dirname;
        uint backlightCount = 0;
        while (backlightIter.hasNext()) {
            backlightCount++;
            backlightIter.next();
            dirname = backlightIter.fileName();
            auto idFile = QFile("/sys/class/backlight/" + dirname + "/device/connector_id");
            if (!idFile.exists() || !idFile.open(QIODevice::ReadOnly))
                continue;
            bool ok = false;
            uint id = idFile.readLine().toUInt(&ok);
            idFile.close();
            if (!ok)
                continue;
            if (connectorId == id)
                return new Backlight(dirname);
        }

        // heuristic: map the only backlight driver to internal panel
        if (output->name() == "eDP-1" && backlightCount == 1) {
            return new Backlight(dirname);
        }
    }
    return nullptr;
}
