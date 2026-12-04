# The fixture drives a real X11 client through Xwayland, so it needs the
# Xwayland helper the other protocol tests also use.
pkg_check_modules(XWAYLAND_PLACEMENT_XCB REQUIRED IMPORTED_TARGET xcb)

treeland_add_protocol_test(
    NAME xwayland-placement
    SETUP "${CMAKE_CURRENT_SOURCE_DIR}/setup.cpp"
    CLIENT "${CMAKE_CURRENT_SOURCE_DIR}/xwayland-placement.c"
    EXTRA_LIBRARIES PkgConfig::XWAYLAND_PLACEMENT_XCB
)
