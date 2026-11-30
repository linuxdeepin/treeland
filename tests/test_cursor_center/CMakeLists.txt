# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
# Runs a real WaylandServer on a headless backend (WLR_HEADLESS_OUTPUTS=2) and
# checks where the initial cursor is placed. The same binary is run twice with a
# different configured primary output, so both orderings are covered: the
# configured primary is the output the backend reports first, and the output it
# reports second.
find_package(Qt6 6.8 REQUIRED COMPONENTS Test)

# Copy the packaged DConfig into a test private dir and point primaryOutputId at
# `primary_output_id`, the way a user picks the main screen in the settings.
function(prepare_cursor_center_dsg dsg_dir primary_output_id)
    file(COPY "${PROJECT_SOURCE_DIR}/misc/dconfig/"
        DESTINATION "${dsg_dir}/configs/org.deepin.dde.treeland")
    file(READ "${dsg_dir}/configs/org.deepin.dde.treeland/org.deepin.dde.treeland.json" config)
    string(REGEX REPLACE
        "\"primaryOutputId\"[ \t\r\n]*:[ \t\r\n]*\\{[ \t\r\n]*\"value\"[ \t\r\n]*:[ \t\r\n]*\"\""
        "\"primaryOutputId\": {\"value\": \"${primary_output_id}\""
        config "${config}")
    file(WRITE "${dsg_dir}/configs/org.deepin.dde.treeland/org.deepin.dde.treeland.json" "${config}")
endfunction()

# The compositor boot sequence and the private DConfig/D-Bus services come from
# the protocol test framework.
add_executable(test_cursor_center main.cpp)
target_include_directories(test_cursor_center PRIVATE
    "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/waylib/src/server"
    "${PROJECT_SOURCE_DIR}/waylib/src/server/kernel"
    "${PROJECT_SOURCE_DIR}/waylib/src/server/utils"
)
target_link_libraries(test_cursor_center PRIVATE
    libtreeland
    treeland_protocol_test_framework
    Qt6::Test
)

foreach (test_pair "test_cursor_center;HEADLESS-2" "test_cursor_center_other_primary;HEADLESS-1")
    list(GET test_pair 0 test_name)
    list(GET test_pair 1 primary_output_id)
    set(dsg_dir "${CMAKE_CURRENT_BINARY_DIR}/dsg-${test_name}")
    prepare_cursor_center_dsg("${dsg_dir}" "${primary_output_id}")

    add_test(NAME ${test_name} COMMAND test_cursor_center)
    set_tests_properties(${test_name} PROPERTIES
        ENVIRONMENT "WLR_BACKENDS=headless;WLR_RENDERER=pixman;WLR_HEADLESS_OUTPUTS=2;DSG_DATA_DIRS=${dsg_dir}:/usr/share/dsg;TREELAND_PROTOCOL_TEST_DSG_DIR=${dsg_dir};TREELAND_TEST_PRIMARY_OUTPUT=${primary_output_id}"
        ENVIRONMENT_MODIFICATION "QT_NO_XDG_DESKTOP_PORTAL=set:1"
        TIMEOUT 180
    )
endforeach()
