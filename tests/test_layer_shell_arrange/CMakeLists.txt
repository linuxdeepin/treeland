# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
find_package(Qt6 6.8 REQUIRED COMPONENTS Test Core Gui Quick)
qt_add_executable(test_layer_shell_arrange
    main.cpp
    "${PROJECT_SOURCE_DIR}/src/core/rootuiregistry.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/rootuiregistry.h"
    "${PROJECT_SOURCE_DIR}/src/core/stackingorder.h"
    "${PROJECT_SOURCE_DIR}/src/session/layershellarrange.h"
)
target_include_directories(test_layer_shell_arrange PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(test_layer_shell_arrange PRIVATE Qt6::Test Qt6::Core Qt6::Gui Qt6::Quick)
add_test(NAME test_layer_shell_arrange COMMAND test_layer_shell_arrange)
set_tests_properties(test_layer_shell_arrange PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    TIMEOUT 30)
