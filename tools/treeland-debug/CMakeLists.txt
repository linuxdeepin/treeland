# Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

option(BUILD_TREELAND_DEBUG "Build the treeland-debug client" ON)

if (NOT BUILD_TREELAND_DEBUG)
    return()
endif()

set(TREELAND_ZSH_COMPLETION_DIR "${CMAKE_INSTALL_DATADIR}/zsh/site-functions"
    CACHE STRING "Install destination for zsh completion files")

find_package(Qt6 REQUIRED COMPONENTS Core Gui RemoteObjects Network HttpServer WebSockets)
set(windowtree_rep_file
    "${PROJECT_SOURCE_DIR}/src/modules/resource/treelandwindowtree.rep"
)
set(windowtree_generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(windowtree_replica_header
    "${windowtree_generated_dir}/rep_treeland_windowtree_replica.h"
)

add_custom_command(
    OUTPUT "${windowtree_replica_header}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${windowtree_generated_dir}"
    COMMAND "$<TARGET_FILE:Qt6::repc>"
        -i rep
        -o replica
        "${windowtree_rep_file}"
        "${windowtree_replica_header}"
    DEPENDS "${windowtree_rep_file}"
    VERBATIM
)

set(treeland_debug_sources
    main.cpp
    shellline.cpp
    debughelpers.cpp
    debugsession.cpp
    debugswitch.cpp
    "${PROJECT_SOURCE_DIR}/src/modules/resource/treelanddebugsocket.cpp"
    "${windowtree_replica_header}"
)

list(APPEND treeland_debug_sources debugserver.cpp terminationsignals.cpp)

qt_add_executable(treeland-debug
    ${treeland_debug_sources}
)

set_target_properties(treeland-debug PROPERTIES
    AUTOMOC ON
)

target_include_directories(treeland-debug PRIVATE
    "${windowtree_generated_dir}"
    "${PROJECT_SOURCE_DIR}/src/modules/resource"
)

target_link_libraries(treeland-debug PRIVATE
    Qt6::Core
    Qt6::Gui  # QRegion travels in WindowInfo
    Qt6::RemoteObjects
    Qt6::Network
)

# Qt6::HttpServer and Qt6::WebSockets are required dependencies (see
# find_package above), so the `listen` HTTP/WebSocket server is always built.
target_compile_definitions(treeland-debug PRIVATE TREELAND_DEBUG_LISTEN)
target_link_libraries(treeland-debug PRIVATE
    Qt6::HttpServer
    Qt6::WebSockets
)

install(TARGETS treeland-debug
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    COMPONENT treeland-debug
)

# Tab completion for the one-shot command line, one file per shell. dash is not
# listed: it has no programmable completion, so there is nothing to install for
# it (see README.md).
#
# The category list below is read by all three scripts and embedded into the
# binary, so `log <category> <level>` completes the same words everywhere. It is
# installed next to each script instead of in one shared directory: a completion
# script is sourced under an unknown prefix, so only a sibling file needs no path
# lookup of its own.
set(treeland_debug_categories completions/treeland-debug-categories.txt)

qt_add_resources(treeland-debug "log_categories"
    PREFIX "/treeland-debug"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}"
    FILES ${treeland_debug_categories}
)

install(FILES completions/treeland-debug
    DESTINATION "${CMAKE_INSTALL_DATADIR}/bash-completion/completions"
    COMPONENT treeland-debug
)
install(FILES completions/_treeland-debug
    DESTINATION "${TREELAND_ZSH_COMPLETION_DIR}"
    COMPONENT treeland-debug
)
install(FILES completions/treeland-debug.fish
    DESTINATION "${CMAKE_INSTALL_DATADIR}/fish/vendor_completions.d"
    COMPONENT treeland-debug
)

install(FILES ${treeland_debug_categories}
    DESTINATION "${CMAKE_INSTALL_DATADIR}/bash-completion/completions"
    COMPONENT treeland-debug
)
install(FILES ${treeland_debug_categories}
    DESTINATION "${TREELAND_ZSH_COMPLETION_DIR}"
    COMPONENT treeland-debug
)
install(FILES ${treeland_debug_categories}
    DESTINATION "${CMAKE_INSTALL_DATADIR}/fish/vendor_completions.d"
    COMPONENT treeland-debug
)
