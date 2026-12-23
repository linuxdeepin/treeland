// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "outputconfig.hpp"

#include <QPoint>

inline bool outputConfigHasPosition(const OutputConfig *config)
{
    return config && (!config->xIsDefaultValue() || !config->yIsDefaultValue());
}

inline QPoint outputConfigPosition(const OutputConfig *config)
{
    if (!config) {
        return {};
    }
    return QPoint(static_cast<int>(config->x()), static_cast<int>(config->y()));
}

inline void setOutputConfigPosition(OutputConfig *config, const QPoint &position)
{
    if (!config) {
        return;
    }
    config->setX(position.x());
    config->setY(position.y());
}
