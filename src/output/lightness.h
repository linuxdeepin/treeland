// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QtGlobal>

#include <cmath>

// CIE 1931 lightness, both ways, for values in the range 0..1.
inline qreal lightnessToLuminance(qreal lightness)
{
    if (lightness <= 0.08)
        return lightness / 9.033;
    return std::pow((lightness + 0.16) / 1.16, 3.0);
}

inline qreal luminanceToLightness(qreal luminance)
{
    if (luminance <= 0.08 / 9.033)
        return luminance * 9.033;
    return 1.16 * std::cbrt(luminance) - 0.16;
}
