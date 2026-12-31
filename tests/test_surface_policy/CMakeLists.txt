# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
qt_add_executable(test_surface_policy
    main.cpp
    "${PROJECT_SOURCE_DIR}/src/core/surfacepolicy.h"
)
target_include_directories(test_surface_policy PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(test_surface_policy PRIVATE Qt::Test)
add_test(NAME test_surface_policy COMMAND test_surface_policy)
set_tests_properties(test_surface_policy PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    TIMEOUT 30)
