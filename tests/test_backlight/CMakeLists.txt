# Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

find_package(Qt6 6.8 REQUIRED COMPONENTS Test)

qt_add_executable(test_backlight main.cpp)

target_link_libraries(test_backlight PRIVATE libtreeland Qt6::Test)

add_test(NAME test_backlight COMMAND "$<TARGET_FILE:test_backlight>")
set_tests_properties(test_backlight PROPERTIES TIMEOUT 30)
