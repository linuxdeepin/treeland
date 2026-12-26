# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

include("../HeadlessIntegrationTest.cmake")

# The test adds its own outputs with a list of modes, which the outputs of the
# headless backend do not have.
treeland_add_headless_integration_test(
    NAME test_output_mode_list
    SOURCES main.cpp
    HEADLESS_OUTPUTS 1
    TIMEOUT 60
)
