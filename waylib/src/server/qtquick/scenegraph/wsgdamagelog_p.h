// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QRegion>
#include <QString>

#include <source_location>

#include "wpixmanregion.h"

QT_BEGIN_NAMESPACE
class QDebug;
QT_END_NAMESPACE

// Text helpers for QT_LOGGING_RULES=waylib.renderer.damage.debug=true.
// Not a damage implementation.

namespace WSGDamageLog {

// Every waylib.renderer.damage record must carry the frame tag. Log through
// debug()/warning() instead of qCDebug/qCWarning(lcWlDamage): they prepend
// frameTag() and keep the caller's file/line via source_location. Records are
// dropped when the category is disabled, so no isDebugEnabled() guard is
// needed at the call site.
QDebug debug(const std::source_location &loc = std::source_location::current());
QDebug warning(const std::source_location &loc = std::source_location::current());
bool debugEnabled();

QString describe(const QRegion &region, bool full);
QString describe(const Waylib::Server::WPixmanRegion &region, bool full);
QString frameTag();
void beginOutputFrame(const char *why);
void beginOutputPrepare();
void endOutputPrepare(const QString &flush);
void beginOutputDraw();
void endOutputFrame(const char *why);
void beginNestedPass();
void endNestedPass();
void beginInnerPass();
void endInnerPass();

} // namespace WSGDamageLog
