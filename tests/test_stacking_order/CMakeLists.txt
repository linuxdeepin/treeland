# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
qt_add_executable(test_stacking_order
    main.cpp
    "${PROJECT_SOURCE_DIR}/src/core/stackingorder.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/stackingorder.h"
    "${PROJECT_SOURCE_DIR}/src/common/treelandlogging.cpp"
)
target_include_directories(test_stacking_order PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(test_stacking_order PRIVATE Qt::Test)
add_test(NAME test_stacking_order COMMAND test_stacking_order)
set_tests_properties(test_stacking_order PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    TIMEOUT 30)
