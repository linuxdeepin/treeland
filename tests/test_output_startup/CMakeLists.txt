# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

include("../HeadlessIntegrationTest.cmake")

treeland_add_headless_integration_test(
    NAME test_output_startup
    SOURCES main.cpp
    HEADLESS_OUTPUTS 2
    TIMEOUT 60
)
# The headless fixture interposes wlr_output_is_drm() to model DRM-only
# built-in panels, so libtreeland must resolve that wrapper from the
# executable.
set_target_properties(test_output_startup PROPERTIES ENABLE_EXPORTS ON)
# This target QSKIPs hotplugNonSelectedSingleOutputStaysDisabled() (it only
# runs under the seeded startup below) while every other case in the same
# process still PASSes. SKIP_REGULAR_EXPRESSION is meant for "the whole
# target never ran"; matching it here would also report the cases that did
# run as Skipped, so this target opts out of that classification.
set_tests_properties(test_output_startup PROPERTIES
    SKIP_REGULAR_EXPRESSION "")

# Single-output mode is seeded as a startup input instead of written to
# DConfig during the test: DConfig's setValue() has no ack, so a live write
# can be briefly overwritten by the daemon's asynchronous echo of the old
# value, racing an assertion that reads right after the write. This entry
# only runs the case that depends on single-output startup state.
treeland_add_headless_integration_test(
    NAME test_output_startup_single_output
    SOURCES main.cpp
    HEADLESS_OUTPUTS 2
    TIMEOUT 60
    ARGS hotplugNonSelectedSingleOutputStaysDisabled
    ENVIRONMENT "TREELAND_TEST_SINGLE_OUTPUT_STARTUP=1"
)
