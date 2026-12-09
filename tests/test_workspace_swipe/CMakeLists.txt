# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
find_package(Qt6 6.8 REQUIRED COMPONENTS Test Quick Qml)
add_executable(test_workspace_swipe main.cpp)
target_include_directories(test_workspace_swipe PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(test_workspace_swipe PRIVATE libtreeland Qt6::Test Qt6::Quick Qt6::Qml)
target_compile_definitions(test_workspace_swipe PRIVATE TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME test_workspace_swipe COMMAND test_workspace_swipe)
set_tests_properties(test_workspace_swipe PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QPA_PLATFORMTHEME=generic"
    TIMEOUT 30)
