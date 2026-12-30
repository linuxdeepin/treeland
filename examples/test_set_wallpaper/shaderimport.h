// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QString>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

class QCommandLineParser;

QString prepareMedia(const QString &source);
QString prepareShader(const QString &source, const QCommandLineParser &parser);
QString prepareScene(const QVariantList &layers);
QVariantMap previewShader(const QUrl &source, bool shadertoy, bool textured, QTemporaryDir &directory);
