# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

include("../HeadlessIntegrationTest.cmake")

treeland_add_headless_integration_test(
    NAME test_placement_tracker
    SOURCES main.cpp
    HEADLESS_OUTPUTS 1
    TIMEOUT 60
)
