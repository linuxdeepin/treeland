# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
find_package(Qt6 6.8 REQUIRED COMPONENTS Test Quick)
add_executable(test_input_scroll_focus main.cpp)
target_include_directories(test_input_scroll_focus PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/waylib/src/server/kernel")
target_link_libraries(test_input_scroll_focus PRIVATE libtreeland Waylib::WaylibServer Qt6::Test Qt6::Quick)
add_test(NAME test_input_scroll_focus COMMAND test_input_scroll_focus)
set_tests_properties(test_input_scroll_focus PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QPA_PLATFORMTHEME=generic"
    TIMEOUT 30)
