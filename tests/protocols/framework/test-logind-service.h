// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <memory>

class TestLogindService
{
public:
    // When hasGraphicalSession is true (the default), ListSessions reports one
    // active wayland session so LoginStateQuery concludes a user is already
    // logged in and Treeland skips the system prestart hooks. Set it to false
    // to report no sessions and exercise the runPrestartScripts() branch.
    explicit TestLogindService(bool hasGraphicalSession = true);
    ~TestLogindService();

    // Registers a mock org.freedesktop.login1 on the private test bus.
    bool registerObjects();

private:
    class Private;
    std::unique_ptr<Private> d;
};
