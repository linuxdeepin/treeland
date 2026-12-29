// SPDX-FileCopyrightText: 2024-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "logoprovider.h"

#include <DSysInfo>

#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

DCORE_USE_NAMESPACE

namespace {

// Name and logo of a Fedora remix, from os-release(5). Empty on other systems.
struct RemixBranding
{
    QString name;
    QString logo;
};

QString unquoted(QString value)
{
    const QChar quote = value.isEmpty() ? QChar() : value.at(0);
    if (value.size() < 2 || (quote != QLatin1Char('"') && quote != QLatin1Char('\''))
        || !value.endsWith(quote))
        return value;

    value = value.mid(1, value.size() - 2);
    if (quote == QLatin1Char('"'))
        value.replace(QRegularExpression(QStringLiteral("\\\\([\"$`\\\\])")),
                      QStringLiteral("\\1"));
    return value;
}

QHash<QString, QString> readOsRelease()
{
    QFile file(QStringLiteral("/etc/os-release"));
    if (!file.open(QIODevice::ReadOnly)) {
        file.setFileName(QStringLiteral("/usr/lib/os-release"));
        if (!file.open(QIODevice::ReadOnly))
            return {};
    }

    QHash<QString, QString> values;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        const auto equals = line.indexOf(QLatin1Char('='));
        if (equals > 0 && !line.startsWith(QLatin1Char('#')))
            values.insert(line.left(equals), unquoted(line.mid(equals + 1)));
    }
    return values;
}

QString findLogoFile(const QString &iconName)
{
    if (iconName.isEmpty() || iconName.contains(QLatin1Char('/')))
        return {};

    // The sizes and formats of the hicolor theme, largest first.
    QStringList candidates;
    for (const char *size : { "scalable", "512x512", "256x256", "192x192", "128x128", "96x96",
                              "72x72", "64x64", "48x48", "36x36", "32x32", "24x24", "22x22",
                              "16x16" }) {
        for (const char *suffix : { "svg", "png", "xpm" })
            candidates << QStringLiteral("icons/hicolor/%1/apps/%2.%3")
                              .arg(QLatin1String(size), iconName, QLatin1String(suffix));
    }
    for (const char *suffix : { "svg", "png", "xpm" })
        candidates << QStringLiteral("pixmaps/%1.%2").arg(iconName, QLatin1String(suffix));

    for (const QString &candidate : std::as_const(candidates)) {
        const QString file =
            QStandardPaths::locate(QStandardPaths::GenericDataLocation, candidate);
        if (!file.isEmpty())
            return file;
    }
    return {};
}

RemixBranding readRemixBranding()
{
    if (DSysInfo::productType() != DSysInfo::Fedora)
        return {};

    const QHash<QString, QString> osRelease = readOsRelease();
    const QString name = osRelease.value(QStringLiteral("NAME"));
    // A remix has to rename the system. Fedora calls itself "Fedora Linux".
    if (name.isEmpty() || name == QLatin1String("Fedora Linux") || name == QLatin1String("Fedora"))
        return {};

    const QString version = osRelease.value(QStringLiteral("VERSION_ID"));
    return { QStringLiteral("%1 %2").arg(name, version).trimmed(),
             findLogoFile(osRelease.value(QStringLiteral("LOGO"))) };
}

const RemixBranding &remixBranding()
{
    static const RemixBranding branding = readRemixBranding();
    return branding;
}

} // namespace

[[nodiscard]] QString LogoProvider::logo() noexcept
{
    if (!remixBranding().logo.isEmpty())
        return QUrl::fromLocalFile(remixBranding().logo).toString();

    auto url = QUrl::fromUserInput(DSysInfo::distributionOrgLogo(DSysInfo::Distribution,
                                                                 DSysInfo::Transparent,
                                                                 ":/dsg/logo.svg"));
    return url.toString();
}

[[nodiscard]] QString LogoProvider::version() const noexcept
{
    if (!remixBranding().name.isEmpty())
        return remixBranding().name;

    if (DSysInfo::uosEditionType() == DSysInfo::UosEdition::UosEducation) {
        return {};
    }

    QString version;
    if (DSysInfo::uosType() == DSysInfo::UosServer) {
        version = QString("%1").arg(DSysInfo::majorVersion());
    } else if (DSysInfo::isDeepin()) {
        version = QString("%1 %2").arg(DSysInfo::majorVersion(), DSysInfo::uosEditionName(locale));
    } else {
        version = QString("%1 %2").arg(DSysInfo::productVersion(), DSysInfo::productTypeString());
    }

    return version;
}

void LogoProvider::updateLocale(const QLocale &newLocale) noexcept
{
    if (newLocale == locale) {
        return;
    }

    locale = newLocale;
    Q_EMIT versionChanged();
}
