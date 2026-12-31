// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QVariantList>

#include <optional>

struct ShaderPackage
{
    static std::optional<ShaderPackage> load(const QString &manifest);
    static QString save(const QVariantList &layers, const QString &manifest);
    static std::optional<bool> usesTexture(const QString &path, bool *presses = nullptr);

    QVariantList layers;
    bool tracksPointer = false;
    bool tracksPress = false;
};
