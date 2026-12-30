find_package(Qt6 REQUIRED COMPONENTS Gui Quick QuickControls2 ShaderTools WaylandClient)
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.10)
  find_package(Qt6 COMPONENTS GuiPrivate WaylandClientPrivate REQUIRED)
endif()

find_package(TreelandProtocols REQUIRED)
find_package(Dtk6 REQUIRED COMPONENTS Core)

set(BIN_NAME test-set-wallpaper)

qt_add_executable(${BIN_NAME}
    main.cpp
    shaderimport.cpp
    shaderimport.h
    ${PROJECT_SOURCE_DIR}/wallpaper-factory/shaderpackage.cpp
    treelandwallpapermanagerclient.h
    treelandwallpapermanagerclient.cpp
)

target_include_directories(${BIN_NAME} PRIVATE ${PROJECT_SOURCE_DIR}/wallpaper-factory)

set(shader_view ${PROJECT_SOURCE_DIR}/wallpaper-factory/Shader.qml)
set_source_files_properties(${shader_view} PROPERTIES QT_RESOURCE_ALIAS Shader.qml)
set(clock_face ${PROJECT_SOURCE_DIR}/wallpaper-factory/ClockFace.qml)
set_source_files_properties(${clock_face} PROPERTIES QT_RESOURCE_ALIAS ClockFace.qml)
set(scene_pass ${PROJECT_SOURCE_DIR}/wallpaper-factory/ScenePass.qml)
set_source_files_properties(${scene_pass} PROPERTIES QT_RESOURCE_ALIAS ScenePass.qml)
qt_add_resources(${BIN_NAME} editor PREFIX / FILES
    Main.qml LayerEditor.qml LayerPanel.qml LayerProperties.qml Presets.js
    ${shader_view} ${clock_face} ${scene_pass}
)
set(presets water.frag rain.frag tide.frag fireworks.frag)
qt_add_shaders(${BIN_NAME} presets PREFIX /presets FILES ${presets})
qt_add_resources(${BIN_NAME} sources PREFIX /sources FILES ${presets} inputs.glsl)

qt_generate_wayland_protocol_client_sources(${BIN_NAME}
    FILES
        ${TREELAND_PROTOCOLS_DATA_DIR}/treeland-wallpaper-manager-unstable-v1.xml
)

target_link_libraries(${BIN_NAME}
    PRIVATE
        Dtk6::Core
        Qt6::Gui
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::GuiPrivate
        Qt6::WaylandClient
        Qt6::WaylandClientPrivate
)

install(TARGETS ${BIN_NAME} RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES treeland-wallpapers.conf DESTINATION lib/tmpfiles.d)

if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    qt_add_executable(test_wallpaper_layers tst_layers.cpp shaderimport.cpp
        ${PROJECT_SOURCE_DIR}/wallpaper-factory/shaderpackage.cpp)
    target_include_directories(test_wallpaper_layers PRIVATE ${PROJECT_SOURCE_DIR}/wallpaper-factory)
    target_link_libraries(test_wallpaper_layers PRIVATE Qt6::Test Qt6::GuiPrivate)
    qt_add_resources(test_wallpaper_layers layer_inputs PREFIX /sources FILES inputs.glsl)
    add_test(NAME test_wallpaper_layers COMMAND test_wallpaper_layers)
endif()

