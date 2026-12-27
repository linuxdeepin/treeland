find_package(Qt6 REQUIRED COMPONENTS Gui Qml Quick Test)

add_executable(test_output_layer_composite main.cpp)

target_link_libraries(test_output_layer_composite
    PRIVATE
        Waylib::WaylibServer
        Qt::Gui
        Qt::Qml
        Qt::Quick
        Qt6::QuickPrivate
        Qt::Test
)

add_test(NAME test_output_layer_composite COMMAND test_output_layer_composite)
set_property(TEST test_output_layer_composite PROPERTY TIMEOUT 30)
