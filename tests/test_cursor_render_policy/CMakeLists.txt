# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

find_package(Qt6 REQUIRED COMPONENTS Gui Qml Quick Test)
add_executable(test_cursor_render_policy main.cpp)
target_include_directories(test_cursor_render_policy PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(test_cursor_render_policy PRIVATE
    Waylib::WaylibServer Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Test)
add_test(NAME test_cursor_render_policy COMMAND test_cursor_render_policy)
set_tests_properties(test_cursor_render_policy PROPERTIES TIMEOUT 30)
