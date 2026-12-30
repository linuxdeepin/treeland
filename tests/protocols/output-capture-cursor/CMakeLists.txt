# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
function(add_output_capture_cursor_test name)
    treeland_add_protocol_test(
        NAME ${name}
        XML "${WLR_PROTOCOLS_DATADIR}/unstable/wlr-screencopy-unstable-v1.xml"
        EXTRA_XMLS "${WAYLAND_PROTOCOLS_DATADIR}/staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml"
                   "${WAYLAND_PROTOCOLS_DATADIR}/staging/ext-image-capture-source/ext-image-capture-source-v1.xml"
                   "${WAYLAND_PROTOCOLS_DATADIR}/staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml"
        SETUP "${CMAKE_CURRENT_SOURCE_DIR}/setup.cpp"
        CLIENT "${CMAKE_CURRENT_SOURCE_DIR}/output-capture-cursor.c"
    )
endfunction()

add_output_capture_cursor_test(output_capture_cursor)

# The same captures on the GLES2 renderer, which needs a DRM render node.
if(TREELAND_ENABLE_GPU_PROTOCOL_TESTS)
    get_test_property(test_output_capture_cursor ENVIRONMENT capture_cursor_env)
    add_test(NAME test_output_capture_cursor_gles2 COMMAND test_output_capture_cursor)
    set_tests_properties(test_output_capture_cursor_gles2 PROPERTIES
        ENVIRONMENT "${capture_cursor_env};WLR_RENDERER=gles2"
        ENVIRONMENT_MODIFICATION "QT_NO_XDG_DESKTOP_PORTAL=set:1"
        LABELS "protocols;gpu"
        SKIP_RETURN_CODE 77
        TIMEOUT 30
    )
endif()
