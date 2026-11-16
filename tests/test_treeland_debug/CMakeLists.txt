find_package(Qt6 REQUIRED COMPONENTS Test Core Gui Network)

# Reuse the extracted helpers from the treeland-debug tool.
set(debug_helpers_dir "${PROJECT_SOURCE_DIR}/tools/treeland-debug")

add_executable(test_treeland_debug
    main.cpp
    "${debug_helpers_dir}/debughelpers.cpp"
    "${debug_helpers_dir}/terminationsignals.cpp"
    "${PROJECT_SOURCE_DIR}/src/modules/resource/treelanddebugsocket.cpp"
)

target_include_directories(test_treeland_debug PRIVATE
    "${debug_helpers_dir}"
    "${PROJECT_SOURCE_DIR}/src/modules/resource"
)

# The completion scripts are hand-written per shell; the test that compares them
# with the command table reads them from the source tree.
target_compile_definitions(test_treeland_debug PRIVATE
    TREELAND_DEBUG_SOURCE_DIR="${debug_helpers_dir}"
)

# completionCandidates() reads the `log` category list from the resource the tool
# embeds; the test needs the same one.
qt_add_resources(test_treeland_debug "log_categories"
    PREFIX "/treeland-debug"
    BASE "${debug_helpers_dir}"
    FILES "${debug_helpers_dir}/completions/treeland-debug-categories.txt"
)

target_link_libraries(test_treeland_debug
    PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        Qt6::Network
)

add_test(NAME test_treeland_debug COMMAND test_treeland_debug)

set_property(TEST test_treeland_debug PROPERTY
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)

set_property(TEST test_treeland_debug PROPERTY
    TIMEOUT 10
)
