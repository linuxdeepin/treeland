find_package(Qt6 REQUIRED COMPONENTS Test)

add_executable(test_shortcut_normalization main.cpp)

target_link_libraries(test_shortcut_normalization
    PRIVATE
        libtreeland
        Qt::Test
)

add_test(NAME test_shortcut_normalization COMMAND test_shortcut_normalization)

set_property(TEST test_shortcut_normalization PROPERTY
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)

set_property(TEST test_shortcut_normalization PROPERTY
    TIMEOUT 3
)
