# Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

# Wall-clock benchmarks. They are buildable/runnable by hand and are not part
# of the default CTest run (timing assertions are environment-sensitive), but
# they live next to the tests so they keep compiling.
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)

add_subdirectory(test_wdamagegraph)
