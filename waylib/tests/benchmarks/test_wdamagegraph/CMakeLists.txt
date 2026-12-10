# Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

find_package(Qt6 REQUIRED COMPONENTS Test Gui)

add_executable(bench_wdamagegraph
    bench_wdamagegraph.cpp
)

target_link_libraries(bench_wdamagegraph
    PRIVATE
        Waylib::WaylibServer
        Qt::Test
        Qt::Gui
)
