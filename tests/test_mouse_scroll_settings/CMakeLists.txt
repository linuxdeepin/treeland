# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

find_package(Qt6 6.8 REQUIRED COMPONENTS Test)

add_executable(test_mouse_scroll_settings main.cpp)
target_link_libraries(test_mouse_scroll_settings PRIVATE libtreeland Qt6::Test)
target_compile_definitions(test_mouse_scroll_settings PRIVATE
    TREELAND_DCONFIG_DIR="${PROJECT_SOURCE_DIR}/misc/dconfig"
    TREELAND_DBUS_DIR="${PROJECT_SOURCE_DIR}/misc/dbus"
)

add_test(NAME test_mouse_scroll_settings COMMAND "$<TARGET_FILE:test_mouse_scroll_settings>")
set_tests_properties(test_mouse_scroll_settings PROPERTIES TIMEOUT 30)
