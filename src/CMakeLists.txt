if(QT_KNOWN_POLICY_QTP0001)
    qt_policy(SET QTP0001 NEW)
    # the RESOURCE_PREFIX argument for qt_add_qml_module() defaults to ":/qt/qml/"
endif()
if(POLICY CMP0071)
    # https://cmake.org/cmake/help/latest/policy/CMP0071.html
    cmake_policy(SET CMP0071 NEW)
endif()

# Include translation utilities
include(${CMAKE_SOURCE_DIR}/cmake/TranslationUtils.cmake)

find_package(Dtk6 REQUIRED COMPONENTS Core Declarative SystemSettings Tools)
if (NOT DISABLE_DDM)
    find_package(DDM 0.5.0 REQUIRED COMPONENTS Common)
endif()
find_package(QT NAMES Qt6 COMPONENTS Core REQUIRED)
find_package(Qt6 CONFIG REQUIRED ShaderTools Concurrent RemoteObjects Network)
find_package(Qt6 COMPONENTS Quick QuickControls2 REQUIRED)
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.10)
    find_package(Qt6 REQUIRED COMPONENTS QuickPrivate QuickTemplates2Private)
endif()
pkg_search_module(PIXMAN REQUIRED IMPORTED_TARGET pixman-1)
pkg_search_module(WAYLAND REQUIRED IMPORTED_TARGET wayland-server)
pkg_search_module(LIBINPUT REQUIRED IMPORTED_TARGET libinput)
pkg_search_module(XCB REQUIRED IMPORTED_TARGET xcb)
if (NOT DISABLE_XWAYLAND)
    pkg_search_module(XCB_RANDR REQUIRED IMPORTED_TARGET xcb-randr)
endif()
pkg_check_modules(PAM REQUIRED IMPORTED_TARGET pam)
pkg_check_modules(Systemd REQUIRED IMPORTED_TARGET libsystemd)
# qt_finalize_target will collect all executable's private dependencies that are CMake targets

configure_file("common/constants.h.in" "common/constants.h" IMMEDIATE @ONLY)

set_source_files_properties("${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.DisplayManager.xml" PROPERTIES
    NO_NAMESPACE ON
    CLASSNAME DisplayManager
)
set_source_files_properties("${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.DisplayManager.Seat.xml" PROPERTIES
    NO_NAMESPACE ON
    CLASSNAME DisplaySeat
)

set_source_files_properties("${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.DisplayManager.Session.xml" PROPERTIES
    NO_NAMESPACE ON
    CLASSNAME DisplaySession
)

set_source_files_properties("${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.login1.Manager.xml" PROPERTIES
   INCLUDE "loginddbustypes.h"
)
set_source_files_properties("${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.login1.Seat.xml" PROPERTIES
   INCLUDE "loginddbustypes.h"
)

set_source_files_properties("${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.login1.Session.xml" PROPERTIES
   INCLUDE "loginddbustypes.h"
)

set_source_files_properties("${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.login1.User.xml" PROPERTIES
   INCLUDE "loginddbustypes.h"
)

qt_add_dbus_interface(DDM_DBUS_SOURCES "${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.DisplayManager.xml"          DisplayManager)
qt_add_dbus_interface(DDM_DBUS_SOURCES "${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.DisplayManager.Seat.xml"     DisplayManagerSeat)
qt_add_dbus_interface(DDM_DBUS_SOURCES "${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.DisplayManager.Session.xml"  DisplayManagerSession)
qt_add_dbus_interface(DDM_DBUS_SOURCES "${CMAKE_SOURCE_DIR}/misc/interfaces/org.deepin.DisplayManager.xml"               DDMDisplayManager)
qt_add_dbus_interface(DBUS_INTERFACE   "${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.login1.Manager.xml"          Login1Manager)
qt_add_dbus_interface(DBUS_INTERFACE   "${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.login1.Seat.xml"             Login1Seat)
qt_add_dbus_interface(DBUS_INTERFACE   "${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.login1.Session.xml"          Login1Session)
qt_add_dbus_interface(DBUS_INTERFACE   "${CMAKE_SOURCE_DIR}/misc/interfaces/org.freedesktop.login1.User.xml"             Login1User)

dtk_add_config_to_cpp(
    TREELAND_CONFIG
    "${PROJECT_SOURCE_DIR}/misc/dconfig/org.deepin.dde.treeland.json"
    OUTPUT_FILE_NAME "treelandconfig.hpp"
    CLASS_NAME "TreelandConfig"
)

dtk_add_config_to_cpp(
    TREELAND_USER_CONFIG
    "${PROJECT_SOURCE_DIR}/misc/dconfig/org.deepin.dde.treeland.user.json"
    OUTPUT_FILE_NAME "treelanduserconfig.hpp"
    CLASS_NAME "TreelandUserConfig"
)

dtk_add_config_to_cpp(
    OUTPUT_CONFIG
    "${PROJECT_SOURCE_DIR}/misc/dconfig/org.deepin.dde.treeland.output.json"
    OUTPUT_FILE_NAME "outputconfig.hpp"
    CLASS_NAME "OutputConfig"
)

dtk_add_config_to_cpp(
    SEAT_USER_CONFIG
    "${PROJECT_SOURCE_DIR}/misc/dconfig/org.deepin.dde.treeland.user.seat.json"
    OUTPUT_FILE_NAME "seatuserconfig.hpp"
    CLASS_NAME "SeatUserDConfig"
)

dtk_add_config_to_cpp(
    APP_USER_CONFIG
    "${PROJECT_SOURCE_DIR}/misc/dconfig/org.deepin.dde.treeland.user.app.json"
    OUTPUT_FILE_NAME "appuserconfig.hpp"
    CLASS_NAME "AppUserConfig"
)

dtk_add_config_to_cpp(
    APP_CONFIG
    "${PROJECT_SOURCE_DIR}/misc/dconfig/org.deepin.dde.treeland.app.json"
    OUTPUT_FILE_NAME "appconfig.hpp"
    CLASS_NAME "AppConfig"
)

qt_add_library(libtreeland SHARED)
target_compile_definitions(libtreeland PUBLIC
    $<$<BOOL:${DISABLE_XWAYLAND}>:DISABLE_XWAYLAND>
)

set_target_properties(libtreeland PROPERTIES
    OUTPUT_NAME "treeland"
    VERSION ${CMAKE_PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)

# PopoverStyle is a singleton
set_source_files_properties(core/qml/PopoverStyle.qml
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE
)

qt_add_qml_module(libtreeland
    URI Treeland
    VERSION "2.0"
    IMPORTS Waylib.Server

    SOURCES
        ${DDM_DBUS_SOURCES}
        ${DBUS_INTERFACE}
        ${TREELAND_CONFIG}
        ${TREELAND_USER_CONFIG}
        ${OUTPUT_CONFIG}
        ${APP_CONFIG}
        ${APP_USER_CONFIG}
        ${SEAT_USER_CONFIG}
        appearance/fontmanager.cpp
        appearance/fontmanager.h
        capture/capturemanager.cpp
        capture/capturemanager.h
        common/treelandlogging.cpp
        common/treelandlogging.h
        common/shellaction.cpp
        common/shellaction.h
        common/windowdecorations.h
        dconfig/dconfigmanager.cpp
        dconfig/dconfigmanager.h
        dconfig/effectlevel.h
        dconfig/userconfigbackend.cpp
        dconfig/userconfigbackend.h
        core/qmlengine.cpp
        core/qmlengine.h
        core/rootsurfacecontainer.cpp
        core/rootsurfacecontainer.h
        core/imcandidatepanelmanager.cpp
        core/imcandidatepanelmanager.h
        core/shellhandler.cpp
        core/shellhandler.h
        core/stackingorder.cpp
        core/stackingorder.h
        core/rootuiregistry.cpp
        core/rootuiregistry.h
        core/surfacepolicy.h
        core/surfacepolicycoordinator.cpp
        core/surfacepolicycoordinator.h
        core/surfacepolicyqueue.h
        core/treelandinit.cpp
        core/waylandserver.cpp
        core/waylandserver.h
        core/focuscontroller.cpp
        core/focuscontroller.h
        lockscreen/lockscreenmanager.cpp
        lockscreen/lockscreenmanager.h
        core/surfaceprotocolcontroller.cpp
        core/surfaceprotocolcontroller.h
        core/treeland.cpp
        core/treeland.h
        core/windowconfigstore.cpp
        core/windowconfigstore.h
        $<$<OR:$<NOT:$<BOOL:${DISABLE_DDM}>>,$<BOOL:${EXT_SESSION_LOCK_V1}>>:lockscreen/lockscreen.h>
        $<$<OR:$<NOT:$<BOOL:${DISABLE_DDM}>>,$<BOOL:${EXT_SESSION_LOCK_V1}>>:lockscreen/lockscreen.cpp>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:greeter/greeterproxy.cpp>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:greeter/greeterproxy.h>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:greeter/loginstatequery.cpp>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:greeter/loginstatequery.h>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:greeter/sessionmodel.cpp>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:greeter/sessionmodel.h>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:greeter/user.cpp>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:greeter/user.h>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:greeter/usermodel.cpp>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:greeter/usermodel.h>
        idle/idlemanager.cpp
        idle/idlemanager.h
        input/gesturemanager.cpp
        input/gesturemanager.h
        input/gestures.cpp
        input/gestures.h
        input/swipegesture.cpp
        input/swipegesture.h
        input/holdgesture.cpp
        input/holdgesture.h
        input/gesturerecognizer.cpp
        input/gesturerecognizer.h
        input/libinputconfig.cpp
        input/libinputconfig.h
        input/togglablegesture.cpp
        input/togglablegesture.h
        input/compositorinputfilter.cpp
        input/inputcontext.h
        input/compositorinputfilter.h
        input/inputmanager.cpp
        input/inputmanager.h
        interfaces/baseplugininterface.h
        interfaces/lockscreeninterface.h
        interfaces/multitaskviewinterface.h
        interfaces/plugininterface.h
        interfaces/proxyinterface.h
        interfaces/windowtransition.h
        modules/resource/treelandremotesource.cpp
        modules/resource/treelandremotesource.h
        modules/resource/treelanddebugsocket.cpp
        modules/resource/treelanddebugsocket.h
        output/output.cpp
        output/output.h
        output/backlight.h
        output/backlight.cpp
        output/outputmanager.cpp
        output/outputmanager.h
        output/placementtracker.cpp
        output/placementtracker.h
        placement/cascadesequencer.cpp
        placement/cascadesequencer.h
        placement/placement.cpp
        placement/placement.h
        seat/dragcontroller.cpp
        seat/dragcontroller.h
        seat/pointerconstraintsmanager.cpp
        seat/pointerconstraintsmanager.h
        seat/seatmanager.cpp
        seat/seatmanager.h
        showdesktop/showdesktop.cpp
        showdesktop/showdesktop.h
        session/sessionseatmanager.cpp
        session/sessionseatmanager.h
        desktop/desktopenvironment.cpp
        desktop/desktopenvironment.h
        session/session.cpp
        session/session.h
        session/sessionmanager.cpp
        session/sessionmanager.h
        session/sessionprotocols.cpp
        session/sessionprelaunch.cpp
        session/sessionprelaunch.h
        session/sessionprotocols.h
        session/sessioncomponent.cpp
        session/sessioncomponent.h
        session/sessionworkspace.cpp
        session/sessionworkspace.h
        session/sessionmultitaskview.cpp
        session/sessionmultitaskview.h
        session/sessionscene.cpp
        session/sessionscene.h
        session/sessionswitcher.cpp
        session/sessionswitcher.h
        session/sessioninputchannel.cpp
        session/sessioninputchannel.h
        session/sessioninputcontext.cpp
        session/sessioninputcontext.h
        session/sessionoutputchannel.cpp
        session/sessionoutputchannel.h
        session/sessionoutputmanager.cpp
        session/sessionoutputmanager.h
        session/layershellarrange.h
        session/layershellarrangecoordinator.cpp
        session/layershellarrangecoordinator.h
        surface/framegeometry.cpp
        surface/framegeometry.h
        surface/frameinputmask.cpp
        surface/frameinputmask.h
        surface/surfacelistmodel.cpp
        surface/surfacelistmodel.h
        surface/seatsurfacemanager.cpp
        surface/seatsurfacemanager.h
        surface/surfacefilterproxymodel.cpp
        surface/surfacefilterproxymodel.h
        surface/surfaceproxy.cpp
        surface/surfaceproxy.h
        surface/surfacewrapper.cpp
        surface/surfacewrapper.h
        surface/surfacewindowtransition.cpp
        surface/surfacewindowtransition.h
        utils/cmdline.cpp
        utils/cmdline.h
        utils/propertymonitor.cpp
        utils/propertymonitor.h
        utils/loginddbustypes.h
        utils/loginddbustypes.cpp
        utils/fpsdisplaymanager.cpp
        utils/fpsdisplaymanager.h
        utils/graphicsplatform.cpp
        utils/graphicsplatform.h
        utils/scriptrunner.cpp
        utils/scriptrunner.h
        wallpaper/wallpapersurface.h
        wallpaper/wallpapersurface.cpp
        wallpaper/wallpaperitem.cpp
        wallpaper/wallpaperitem.h
        wallpaper/wallpapermanager.cpp
        wallpaper/wallpapermanager.h
        wallpaper/wallpaperconfig.h
        wallpaper/wallpaperconfig.cpp
        wallpaper/wallpaperlauncher.h
        wallpaper/wallpaperlauncher.cpp
        wallpaper/wallpaperswitcheritem.cpp
        wallpaper/wallpaperswitcheritem.h
        workspace/workspace.cpp
        workspace/workspace.h
        workspace/workspaceanimationcontroller.cpp
        workspace/workspaceanimationcontroller.h
        workspace/workspacemodel.cpp
        workspace/workspacemodel.h
        $<$<NOT:$<BOOL:${DISABLE_XWAYLAND}>>:xsettings/abstractsettings.h>
        $<$<NOT:$<BOOL:${DISABLE_XWAYLAND}>>:xsettings/abstractsettings.cpp>
        $<$<NOT:$<BOOL:${DISABLE_XWAYLAND}>>:xsettings/xsettings.h>
        $<$<NOT:$<BOOL:${DISABLE_XWAYLAND}>>:xsettings/xsettings.cpp>
        $<$<NOT:$<BOOL:${DISABLE_XWAYLAND}>>:xsettings/xresource.h>
        $<$<NOT:$<BOOL:${DISABLE_XWAYLAND}>>:xsettings/xresource.cpp>
        $<$<NOT:$<BOOL:${DISABLE_XWAYLAND}>>:xsettings/settingmanager.h>
        $<$<NOT:$<BOOL:${DISABLE_XWAYLAND}>>:xsettings/settingmanager.cpp>

    QML_FILES
        core/qml/SourceOutput.qml
        core/qml/MirrorOutput.qml
        core/qml/TitleBar.qml
        core/qml/Decoration.qml
        core/qml/FrameClip.qml
        core/qml/WindowMenu.qml
        core/qml/TaskBar.qml
        core/qml/SurfaceContent.qml
        core/qml/XdgShadow.qml
        core/qml/Border.qml
        core/qml/OutputMenuBar.qml
        core/qml/WorkspaceSwitcher.qml
        core/qml/WorkspaceProxy.qml
        core/qml/FpsDisplay.qml
        core/qml/Animations/GeometryAnimation.qml
        core/qml/Animations/WindowTransition.qml
        core/qml/Animations/NewAnimation.qml
        core/qml/Animations/MinimizeAnimation.qml
        core/qml/Animations/ShowDesktopAnimation.qml
        core/qml/Animations/LaunchpadAnimation.qml
        core/qml/Animations/LayerShellAnimation.qml
        core/qml/Effects/Blur.qml
        core/qml/Effects/+vulkan/Blur.qml
        core/qml/Effects/GlassEffect.qml
        core/qml/Effects/LaunchpadCover.qml
        core/qml/TaskSwitcher.qml
        core/qml/TaskWindowPreview.qml
        core/qml/SwitchViewDelegate.qml
        core/qml/SwitchViewHighlightDelegate.qml
        core/qml/PopoverStyle.qml
        core/qml/DockPreview.qml
        core/qml/DockPreview/DockPreviewCloseButton.qml
        core/qml/DockPreview/DockPreviewListLayer.qml
        core/qml/DockPreview/DockPreviewListPresent.qml
        core/qml/DockPreview/DockPreviewListRow.qml
        core/qml/DockPreview/DockPreviewScrollHint.qml
        core/qml/DockPreview/DockPreviewSlot.qml
        core/qml/DockPreview/DockPreviewSurface.qml
        core/qml/DockPreview/DockPreviewThumbnailPresent.qml
        core/qml/DockPreview/DockPreviewTooltipLayer.qml
        core/qml/DockPreview/DockPreviewTooltipPresent.qml
        core/qml/FadeBehavior.qml
        core/qml/CaptureSelectorLayer.qml
        core/qml/EdgeTilePreview.qml
        core/qml/LockScreenFallback.qml
        core/qml/PrelaunchSplash.qml
    RESOURCE_PREFIX
        /qt/qml
    OUTPUT_DIRECTORY
        ${PROJECT_BINARY_DIR}/qt/qml/Treeland
)

qt_add_repc_sources(libtreeland
    modules/resource/treelandwindowtree.rep
)

target_compile_definitions(libtreeland
    PRIVATE
    WLR_USE_UNSTABLE
    "TREELAND_SYSCONFDIR=\"${TREELAND_SYSCONFDIR}\""
)

if (USE_BUILD_TREE_WALLPAPER_FACTORY)
    target_compile_definitions(libtreeland
        PRIVATE
        TREELAND_USE_BUILD_TREE_WALLPAPER_FACTORY
        "TREELAND_WALLPAPER_FACTORY_OUTPUT_PATH=\"${CMAKE_BINARY_DIR}/wallpaper-factory/treeland-wallpaper-factory\""
    )
endif()


# Liquid Glass shaders are used with ShaderEffect, not custom QSGGeometry,
# so BATCHABLE is unnecessary (it only adds an unused batchable variant).
qt_add_shaders(libtreeland "treeland_liquidglass_shaders"
    PRECOMPILE
    OPTIMIZED
    PREFIX
        "/shaders"
    BASE
        ${PROJECT_RESOURCES_DIR}/shaders
    FILES
        ${PROJECT_RESOURCES_DIR}/shaders/liquidglass.vert
        ${PROJECT_RESOURCES_DIR}/shaders/liquidglass.frag
)

# Lock screen wallpaper dimming shader (used with ShaderEffect in the greeter).
# BT.709 luma-adaptive dimming blended in by u_strength.
qt_add_shaders(libtreeland "treeland_wallpaper_luma_dim_shaders"
    BATCHABLE
    PRECOMPILE
    PREFIX
        "/shaders"
    BASE
        ${PROJECT_RESOURCES_DIR}/shaders
    FILES
        ${PROJECT_RESOURCES_DIR}/shaders/wallpaper_luma_dim.frag
)

# Cross-fades the icon and the window content of a window transition in a
# single pass, so the two layers never let the desktop through.
qt_add_shaders(libtreeland "treeland_window_transition_shaders"
    PRECOMPILE
    OPTIMIZED
    PREFIX
        "/shaders"
    BASE
        ${PROJECT_RESOURCES_DIR}/shaders
    FILES
        ${PROJECT_RESOURCES_DIR}/shaders/window_transition.frag
)

set_source_files_properties(core/qml/overridable/InWindowBlur.qml
    PROPERTIES
        QT_RESOURCE_ALIAS "+treeland/InWindowBlur.qml"
)
qt_add_resources(libtreeland "override_dtkdeclarative_qml"
    PREFIX "/dtk/declarative/qml/overridable"
    FILES
        core/qml/overridable/InWindowBlur.qml
)

qt_add_resources(libtreeland "treeland_assets"
    PREFIX "/dsg/icons"
    BASE ${PROJECT_RESOURCES_DIR}/icons
    FILES
        ${PROJECT_RESOURCES_DIR}/icons/close.dci
        ${PROJECT_RESOURCES_DIR}/icons/add.dci
        ${PROJECT_RESOURCES_DIR}/icons/select_output.dci
        ${PROJECT_RESOURCES_DIR}/icons/select_window.dci
        ${PROJECT_RESOURCES_DIR}/icons/select_region.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_capslock.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_display_password.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_hidden_password.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_keyboard.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_lock.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_open.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_power.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_reboot.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_hibernate.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_user.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_hint.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_logout.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_shutdown.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_suspend.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_switchuser.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_update_reboot.dci
        ${PROJECT_RESOURCES_DIR}/icons/login_update_shutdown.dci
        ${PROJECT_RESOURCES_DIR}/icons/backToLightdm.dci
        ${PROJECT_RESOURCES_DIR}/icons/logo.svg
)

# Use translation utilities to setup main translations
setup_main_translations(libtreeland)

target_include_directories(libtreeland
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/src>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/config>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/core>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/dconfig>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/effects>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/greeter>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/input>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/interfaces>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/lockscreen>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/output>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/seat>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/session>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/surface>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/workspace>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/utils>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/wallpaper>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/treeland>
)

target_link_libraries(libtreeland
    PUBLIC
        Dtk6::Core
        Dtk6::Declarative
        Dtk6::SystemSettings
        Waylib::WaylibServer
    PRIVATE
        Qt6::GuiPrivate
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::QuickPrivate
        Qt6::QuickTemplates2Private
        Qt6::DBus
        Qt6::Concurrent
        Qt6::RemoteObjects
        Qt6::Network
        PkgConfig::PIXMAN
        PkgConfig::WAYLAND
        PkgConfig::LIBINPUT
        PkgConfig::XCB
        $<$<NOT:$<BOOL:${DISABLE_XWAYLAND}>>:PkgConfig::XCB_RANDR>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:DDM::Common>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:PkgConfig::PAM>
        $<$<NOT:$<BOOL:${DISABLE_DDM}>>:PkgConfig::Systemd>
)

add_subdirectory(plugins)
add_subdirectory(modules)
add_subdirectory(treeland-screensaver)

set(BIN_NAME treeland)

qt_add_executable(${BIN_NAME}
    main.cpp
)

target_include_directories(${BIN_NAME} PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/core/>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/interfaces/>
)

target_link_libraries(${BIN_NAME} PRIVATE
    libtreeland
    Qt6::GuiPrivate
    Qt6::QuickControls2
)

install(TARGETS ${BIN_NAME} RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(PROGRAMS treeland.sh DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(TARGETS libtreeland
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    NAMELINK_SKIP
)
if(TREELAND_INSTALL_DEV)
    install(TARGETS libtreeland
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        NAMELINK_ONLY
    )
    install(FILES
        common/shellaction.h
        common/windowdecorations.h
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/treeland/common")
endif()

## systemd socket

qt_add_executable(treeland-sd
    systemd-socket.cpp
)

target_link_libraries(treeland-sd
    PRIVATE
        Qt6::DBus
        PkgConfig::Systemd
)

install(TARGETS treeland-sd RUNTIME DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}")

## XWayland wrapper

if (NOT DISABLE_XWAYLAND)
    pkg_check_modules(LIBXAU REQUIRED IMPORTED_TARGET "xau")

    qt_add_executable(treeland-xwayland
        xwayland.cpp
    )

    target_link_libraries(treeland-xwayland
        PRIVATE
            Qt6::Core
            PkgConfig::LIBXAU
    )

    install(TARGETS treeland-xwayland RUNTIME DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}")
endif()
