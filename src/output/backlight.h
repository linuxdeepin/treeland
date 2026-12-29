// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wglobal.h>

WAYLIB_SERVER_BEGIN_NAMESPACE
class WOutput;
WAYLIB_SERVER_END_NAMESPACE

WAYLIB_SERVER_USE_NAMESPACE

class Backlight
{
public:
    explicit Backlight(const QString &name, const QString &directory = QStringLiteral("/sys/class/backlight"));
    ~Backlight();
    static Backlight* createForOutput(WOutput* output);
    qreal brightness() const;
    // Sets the nearest level that is not darker. Returns false if it could not be written.
    bool setBrightness(qreal brightness);
private:
    qlonglong m_maxBrightness;
    qlonglong m_brightnessLevel;
    bool m_linearScale = false;
    QString m_path;
};
