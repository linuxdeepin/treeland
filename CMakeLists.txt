cmake_minimum_required(VERSION 3.25.0)

project(Treeland
    VERSION 0.13.0
    LANGUAGES CXX C)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_C_STANDARD 23) # Unnamed parameters in function definition is a C23 extension feature.
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Standard installation paths
include(GNUInstallDirs)
# Macros
include(FeatureSummary)

# Defines the BUILD_TESTING option (ON by default) and enables CTest only when it
# is ON, so an explicit -DBUILD_TESTING=OFF builds nothing under tests/.
include(CTest)
# waylib is vendored and has its own BUILD_TESTS switch; keep it in sync so
# BUILD_TESTING=OFF also stops its tests from building.
if (NOT BUILD_TESTING)
    set(BUILD_TESTS OFF)
endif()

include(cmake/DefineTarget.cmake)

option(WITH_SUBMODULE_WAYLIB "Use the waylib from git submodule" ON)
add_feature_info(submodule_waylib WITH_SUBMODULE_WAYLIB "Use waylib from submodule")

option(TREELAND_FETCH_DDE_WLROOTS "Fetch and build dde-wlroots via FetchContent instead of requiring the installed dde-wlroots-dev package" OFF)
add_feature_info(fetch_dde_wlroots TREELAND_FETCH_DDE_WLROOTS "Fetch and build dde-wlroots from source")

option(ADDRESS_SANITIZER "Enable address sanitizer" OFF)
add_feature_info(ASanSupport ADDRESS_SANITIZER "https://github.com/google/sanitizers/wiki/AddressSanitizer")

option(BUILD_TREELAND_EXAMPLES "Build clients demo to test treeland" OFF)
add_feature_info(DemoClents BUILD_TEST_CLIENTS "clients demo for testing")

option(USE_BUILD_TREE_WALLPAPER_FACTORY
       "Use the wallpaper factory executable from the build tree"
       OFF)
add_feature_info(build_tree_wallpaper_factory
                 USE_BUILD_TREE_WALLPAPER_FACTORY
                 "Use the wallpaper factory executable from the build tree")

option(DISABLE_DDM "Disable DDM and greeter" OFF)

if (DISABLE_DDM)
    add_compile_definitions("DISABLE_DDM")
endif()

option(DISABLE_XWAYLAND "Disable the xwayland support" OFF)
if (DISABLE_XWAYLAND)
    add_compile_definitions("DISABLE_XWAYLAND")
    add_feature_info(xwayland_support OFF "XWayland support")
else()
    add_feature_info(xwayland_support ON "XWayland support")
endif()

# Alternative lock mechanism: Wayland ext-session-lock
option(EXT_SESSION_LOCK_V1 "Enable Wayland ext-session-lock support (alternative to DDM)" ON)
add_feature_info(ext_session_lock_v1 EXT_SESSION_LOCK_V1 "Enable ext-session-lock-v1 protocol support in Treeland")

if (EXT_SESSION_LOCK_V1)
    add_compile_definitions("EXT_SESSION_LOCK_V1")
endif()
# Heads-up if both are enabled: ext-session-lock is intended as an alternative to DDM
if (NOT EXT_SESSION_LOCK_V1 AND DISABLE_DDM)
    message(WARNING "no ext-session-lock support and no DDM, treeland will not have session locking ability.")
endif()

option(TREELAND_INSTALL_DEV "Install development files (headers, CMake config, pkg-config, .so symlinks)" OFF)
add_feature_info(treeland_install_dev TREELAND_INSTALL_DEV "Install development files for external consumers")

if (ADDRESS_SANITIZER)
    add_compile_options(-fsanitize=address -fno-optimize-sibling-calls -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address)
endif()

# Socket base names for the treeland-debug remote-object channel.
# Debug builds use a distinct name so a debug-compiled treeland can run
# alongside a release one in the same runtime directory.  A debug-built
# treeland-debug client prefers the debug instance and falls back to the
# release instance when the debug one is unreachable.
set(TREELAND_DEBUG_SOCKET_RELEASE "org.deepin.dde.treeland.debug")
set(TREELAND_DEBUG_SOCKET_DEV "org.deepin.dde.treeland.debug-dev")
# Use generator expressions so multi-config generators (Ninja Multi-Config,
# Visual Studio) also select the debug socket for Debug configurations.
add_compile_definitions(
    "TREELAND_DEBUG_SOCKET_RELEASE=\"${TREELAND_DEBUG_SOCKET_RELEASE}\""
    "$<$<CONFIG:Debug>:TREELAND_DEBUG_DEV_BUILD>"
    "$<$<CONFIG:Debug>:TREELAND_DEBUG_SOCKET=\"${TREELAND_DEBUG_SOCKET_DEV}\">"
    "$<$<NOT:$<CONFIG:Debug>>:TREELAND_DEBUG_SOCKET=\"${TREELAND_DEBUG_SOCKET_RELEASE}\">"
)

# NOTE: Qt keywords conflict with wlroots. but dtksystemsettings still uses it.
# add_definitions("-DQT_NO_KEYWORDS")

# NOTE: Enable Qt logging with context.
add_definitions("-DQT_MESSAGELOGCONTEXT")

set(LOCAL_QML_IMPORT_PATH "${PROJECT_BINARY_DIR}/qt/qml")

# PKG-CONFIG
find_package(PkgConfig REQUIRED)

# dde-wlroots (static wlroots) is resolved one of two mutually exclusive
# ways: fetched and built from source, or discovered as the installed
# dde-wlroots-dev package via pkg-config.
if(TREELAND_FETCH_DDE_WLROOTS)
    # Build dde-wlroots from source as a subproject. It defines the
    # Wlroots::wlroots target and exports WLR_HAVE_* / WLROOTS_VERSION into
    # this scope, so waylib (below) regenerates wconfig.h without an installed
    # dde-wlroots-dev package.
    include(FetchContent)
    FetchContent_Declare(
        dde_wlroots
        GIT_REPOSITORY https://github.com/linuxdeepin/dde-wlroots.git
        GIT_TAG master
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(dde_wlroots)
else()
    # Installed dde-wlroots-dev package: resolve the static libdde-wlroots.a
    # via its pkg-config module and expose it as Wlroots::wlroots.
    pkg_check_modules(WLR_INSTALLED REQUIRED IMPORTED_TARGET dde-wlroots)
    add_library(Wlroots::wlroots ALIAS PkgConfig::WLR_INSTALLED)
endif()

if(WITH_SUBMODULE_WAYLIB)
    include(${CMAKE_CURRENT_SOURCE_DIR}/waylib/cmake/WaylandScannerHelpers.cmake)
    add_subdirectory(waylib)
    list(APPEND LOCAL_QML_IMPORT_PATH "${PROJECT_BINARY_DIR}/waylib/src/server")
else()
    # Consume the wlroots library exported by the installed Waylib package
    # instead of building a second vendored copy (dual-link/ODR risk).
    if(TREELAND_FETCH_DDE_WLROOTS)
        message(FATAL_ERROR
            "TREELAND_FETCH_DDE_WLROOTS=ON requires WITH_SUBMODULE_WAYLIB=ON "
            "(it builds waylib from source in-tree).")
    endif()
    find_package(Waylib REQUIRED Server)
    if(NOT DISABLE_XWAYLAND)
        # The installed headers can disable Xwayland independently of our
        # cache option. Reject that mismatch before selecting X11 modules.
        include(CMakePushCheckState)
        include(CheckCXXSourceCompiles)
        cmake_push_check_state(RESET)
        set(CMAKE_REQUIRED_LIBRARIES Waylib::WaylibServer)
        unset(TREELAND_SYSTEM_WAYLIB_HAS_XWAYLAND CACHE)
        check_cxx_source_compiles("
#include <wglobal.h>
#ifdef DISABLE_XWAYLAND
#error Installed Waylib has no Xwayland support
#endif
int main() { return 0; }
" TREELAND_SYSTEM_WAYLIB_HAS_XWAYLAND)
        cmake_pop_check_state()
        if(NOT TREELAND_SYSTEM_WAYLIB_HAS_XWAYLAND)
            message(FATAL_ERROR
                "The installed Waylib could not be used with Xwayland enabled. "
                "Configure with -DDISABLE_XWAYLAND=ON for a Waylib without "
                "Xwayland support, or install an Xwayland-enabled Waylib. "
                "See the CMake configure log for the probe error.")
        endif()
    endif()
    if(NOT TARGET Wlroots::wlroots)
        pkg_check_modules(WLR_INSTALLED REQUIRED IMPORTED_TARGET dde-wlroots)
        add_library(Wlroots::wlroots ALIAS PkgConfig::WLR_INSTALLED)
    endif()
    # The capture module generates protocol code with ws_generate(); load
    # the vendored helpers so external builds do not depend on the scanner
    # helpers being exported by the installed Waylib package.
    include(${CMAKE_CURRENT_SOURCE_DIR}/waylib/cmake/WaylandScannerHelpers.cmake)
endif()

# wlr-protocols ships the wlr-private Wayland protocol XMLs (wlr-layer-shell,
# wlr-output-management, wlr-data-control, ...) under its pkgdatadir. A few
# wlroots-only protocols (drm, input-method-v2, virtual-keyboard) are not in
# wlr-protocols; those XMLs are vendored under tests/protocols/xml/.
pkg_search_module(WLR_PROTOCOLS REQUIRED wlr-protocols)
pkg_get_variable(WLR_PROTOCOLS_DATADIR wlr-protocols pkgdatadir)

set(WLROOTS_PROTOCOL_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/protocols/xml"
    CACHE PATH "Directory holding wlroots-private protocol XMLs")

set(QML_IMPORT_PATH "${LOCAL_QML_IMPORT_PATH}" CACHE STRING "For LSP" FORCE)

find_package(TreelandProtocols 0.9.0 CONFIG REQUIRED)
find_package(Qt6 CONFIG REQUIRED Core DBus Gui Qml Quick QuickControls2 LinguistTools Test QuickTest)

qt_standard_project_setup(REQUIRES 6.8)

# Set constants
set(TREELAND_DATA_DIR           "${CMAKE_INSTALL_DATADIR}/treeland/"               CACHE PATH      "treeland data install directory")
set(TREELAND_COMPONENTS_TRANSLATION_DIR  "${TREELAND_DATA_DIR}/translations"                  CACHE PATH      "Components translations directory")
set(TREELAND_PLUGINS_OUTPUT_PATH   "${CMAKE_BINARY_DIR}/lib/plugins"          CACHE PATH      "treeland plugins output directory")
if(NOT DEFINED TREELAND_PLUGINS_INSTALL_PATH)
    set(TREELAND_PLUGINS_INSTALL_PATH "${CMAKE_INSTALL_LIBDIR}/treeland/plugins")
endif()

GNUInstallDirs_get_absolute_install_dir(
    TREELAND_FULL_DATA_DIR
    TREELAND_DATA_DIR
    DATADIR
)

GNUInstallDirs_get_absolute_install_dir(
    TREELAND_FULL_PLUGINS_INSTALL_PATH
    TREELAND_PLUGINS_INSTALL_PATH
    LIBDIR
)

GNUInstallDirs_get_absolute_install_dir(
    TREELAND_FULL_COMPONENTS_TRANSLATION_DIR
    TREELAND_COMPONENTS_TRANSLATION_DIR
    DATADIR
)

if(NOT DEFINED TREELAND_SYSCONFDIR)
    set(TREELAND_SYSCONFDIR "${CMAKE_INSTALL_FULL_SYSCONFDIR}/treeland")
endif()

add_compile_definitions("TREELAND_DATA_DIR=\"${TREELAND_FULL_DATA_DIR}\"")
# NOTE:: remove force assert before stable version
add_compile_definitions("QT_FORCE_ASSERTS")

add_compile_definitions("TREELAND_PLUGINS_INSTALL_PATH=\"${TREELAND_FULL_PLUGINS_INSTALL_PATH}\"")
add_compile_definitions("TREELAND_PLUGINS_OUTPUT_PATH=\"${TREELAND_PLUGINS_OUTPUT_PATH}\"")

add_compile_definitions("TREELAND_COMPONENTS_TRANSLATION_DIR=\"${TREELAND_FULL_COMPONENTS_TRANSLATION_DIR}\"")

set(PROJECT_RESOURCES_DIR "${CMAKE_SOURCE_DIR}/misc")

add_subdirectory(src)
add_subdirectory(tools)
add_subdirectory(misc)
if (BUILD_TESTING)
    add_subdirectory(tests)
endif()
add_subdirectory(wallpaper-factory)

if (BUILD_TREELAND_EXAMPLES)
    add_subdirectory(examples)
endif()

# Display feature summary
feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)
