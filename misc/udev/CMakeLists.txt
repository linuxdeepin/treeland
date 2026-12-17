# Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

find_package(PkgConfig REQUIRED)
pkg_check_modules(UDev REQUIRED udev)
pkg_get_variable(UDEV_DIR udev udevdir)

install(PROGRAMS treeland-backlight-helper DESTINATION "${UDEV_DIR}")
install(FILES 90-treeland-backlight.rules DESTINATION "${UDEV_DIR}/rules.d")
