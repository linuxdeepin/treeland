# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
qt_add_executable(test_placement
    main.cpp
    "${PROJECT_SOURCE_DIR}/src/placement/placement.cpp"
    "${PROJECT_SOURCE_DIR}/src/placement/placement.h"
    "${PROJECT_SOURCE_DIR}/src/placement/cascadesequencer.cpp"
    "${PROJECT_SOURCE_DIR}/src/placement/cascadesequencer.h"
)
target_include_directories(test_placement PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(test_placement PRIVATE Qt::Test)
add_test(NAME test_placement COMMAND test_placement)
set_tests_properties(test_placement PROPERTIES TIMEOUT 30)
