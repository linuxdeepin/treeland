# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

include_guard(GLOBAL)

function(treeland_add_headless_integration_test)
    cmake_parse_arguments(ARGS "" "NAME;HEADLESS_OUTPUTS;TIMEOUT"
        "SOURCES;ARGS;ENVIRONMENT" ${ARGN})
    if(NOT ARGS_NAME OR NOT ARGS_SOURCES)
        message(FATAL_ERROR "treeland_add_headless_integration_test requires NAME and SOURCES")
    endif()
    if(NOT ARGS_HEADLESS_OUTPUTS)
        set(ARGS_HEADLESS_OUTPUTS 1)
    endif()
    if(NOT ARGS_TIMEOUT)
        set(ARGS_TIMEOUT 60)
    endif()

    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)

    set(target ${ARGS_NAME})
    add_executable(${target} ${ARGS_SOURCES})
    target_include_directories(${target} PRIVATE
        "${PROJECT_SOURCE_DIR}/src"
        "${PROJECT_SOURCE_DIR}/waylib/src/server"
        "${PROJECT_SOURCE_DIR}/waylib/src/server/kernel"
        "${PROJECT_SOURCE_DIR}/waylib/src/server/utils"
    )
    target_link_libraries(${target} PRIVATE
        libtreeland
        treeland_protocol_test_framework
        Qt6::Test
    )
    add_dependencies(${target} lockscreen multitaskview)

    set(xwayland_env "")
    if(NOT DISABLE_XWAYLAND)
        add_dependencies(${target} treeland-xwayland)
        set(xwayland_env "WLR_XWAYLAND=$<TARGET_FILE:treeland-xwayland>;")
    endif()

    set(dsg_dir "${CMAKE_CURRENT_BINARY_DIR}/dsg-${target}")
    file(COPY "${PROJECT_SOURCE_DIR}/misc/dconfig/"
        DESTINATION "${dsg_dir}/configs/org.deepin.dde.treeland")

    # Extra entries seed a startup input that changes the production init path,
    # so one target binary can back several isolated CTest runs.
    set(extra_env "")
    foreach(entry IN LISTS ARGS_ENVIRONMENT)
        string(APPEND extra_env "${entry};")
    endforeach()

    add_test(NAME ${target} COMMAND ${target} ${ARGS_ARGS})
    set_tests_properties(${target} PROPERTIES
        ENVIRONMENT "WLR_BACKENDS=headless;WLR_RENDERER=pixman;WLR_HEADLESS_OUTPUTS=${ARGS_HEADLESS_OUTPUTS};${xwayland_env}${extra_env}DSG_DATA_DIRS=${dsg_dir}:/usr/share/dsg;TREELAND_PROTOCOL_TEST_DSG_DIR=${dsg_dir}"
        ENVIRONMENT_MODIFICATION "QT_NO_XDG_DESKTOP_PORTAL=set:1"
        SKIP_REGULAR_EXPRESSION "SKIP   :"
        SKIP_RETURN_CODE 77
        TIMEOUT ${ARGS_TIMEOUT}
    )
endfunction()
