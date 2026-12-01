#!/usr/bin/env python3
# Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

"""Interactively control Treeland's per-user effectLevel and boolean switches.

Switching effectLevel (low / medium / high) updates the 32 effect and animation
boolean switches in org.deepin.dde.treeland.user; individual switches can then
be toggled directly at any time.
Only Python's standard library and the installed dde-dconfig CLI are needed.
Copy this file to the target machine and run: python3 animation-control.py
"""

import argparse
import json
import os
from pathlib import Path
import pwd
import re
import shlex
import shutil
import subprocess
import sys
import time

APP = "org.deepin.dde.treeland"
USER_RESOURCE = APP + ".user"

LEVEL_ORDER = ("low", "medium", "high")

LEVEL_LABELS = {
    "low": "低（全关）",
    "medium": "中（仅 5 项窗口/背景特效）",
    "high": "高（全部特效与动画）",
}

LEVEL_EFFECT_LABELS = {
    'effectWindowCornerRadius': '窗口圆角',
    'effectWindowShadow': '窗口阴影',
    'effectWindowBorder': '窗口描边',
    'effectWindowTransparency': '窗口透明度修饰',
    'effectBackground': '背景特效',
}

ANIMATION_LABELS = {
    'animationLockscreen': '登录与锁屏界面',
    'animationWindowOpen': '窗口打开动画',
    'animationWindowClose': '窗口关闭动画',
    'animationLaunchpadOpenFullscreen': '启动器打开动画',
    'animationLaunchpadCloseFullscreen': '启动器关闭动画',
    'animationLayerShellOpen': '图层窗口打开动画',
    'animationLayerShellClose': '图层窗口关闭动画',
    'animationMaximize': '最大化动画',
    'animationFullscreen': '全屏动画',
    'animationRestoreWindow': '窗口还原动画',
    'animationMinimize': '最小化动画',
    'animationRestoreMinimized': '最小化恢复动画',
    'animationShowDesktop': '显示桌面动画',
    'animationRestoreShowDesktop': '退出显示桌面动画',
    'animationLaunchpadCover': '启动器覆盖动画',
    'animationWallpaperScale': '壁纸缩放动画',
    'animationWorkspaceSwitch': '工作区切换动画',
    'animationWorkspaceVisibility': '工作区显隐动画',
    'animationWorkspaceBounce': '工作区边界回弹动画',
    'animationTaskSwitcher': '任务切换',
    'animationMultitaskview': '多任务视图',
    'animationOutputRotation': '主输出旋转动画',
    'animationMirrorOutputRotation': '镜像输出旋转动画',
    'animationWallpaperCrossFade': '壁纸交叉渐变动画',
    'animationDockPreview': 'Dock 预览',
    'animationCaptureToolbar': '截图工具条',
    'animationEdgeTilePreview': '边缘平铺预览',
}

USER_EFFECT_LABELS = {
    'glassEnabled': '液态玻璃效果',
    'lockscreenWallpaperDimEnabled': '锁屏壁纸压暗',
}

GROUPS = (
    ("窗口与背景特效开关（中/高档开启）", LEVEL_EFFECT_LABELS),
    ("动画开关（高档开启）", ANIMATION_LABELS),
    ("独立布尔开关（不受档位影响）", USER_EFFECT_LABELS),
)

ITEMS = {
    key: label
    for _, mapping in GROUPS
    for key, label in mapping.items()
}


def run(command):
    result = subprocess.run(command, text=True, capture_output=True, timeout=20)
    if result.returncode:
        raise RuntimeError((result.stderr or result.stdout).strip() or
                           f"命令失败：{shlex.join(command)}")
    return result.stdout.strip()


def run_dconfig(command):
    result = subprocess.run(command, text=True, capture_output=True, timeout=20)
    stdout = result.stdout.strip()
    stderr = result.stderr.strip()
    if result.returncode:
        raise RuntimeError(stderr or stdout or f"命令失败：{shlex.join(command)}")
    if stderr and ("value error" in stderr.lower() or "non-existent" in stderr.lower()):
        raise RuntimeError(
            f"{stderr}\n提示：若刚更新了 /usr/share/dsg/configs/ 下的 JSON，"
            "请先重启 dde-dconfig-daemon（sudo systemctl restart dde-dconfig-daemon）再重试。"
        )
    return stdout


def parse_enabled_levels(output):
    raw = output.strip()
    value = None
    candidates = [raw]
    if len(raw) >= 2 and raw[0] == '"' and raw[-1] == '"':
        candidates.append(raw[1:-1].strip())
    for candidate in candidates:
        try:
            value = json.loads(candidate)
            break
        except ValueError:
            continue
    if isinstance(value, dict):
        for name in ("effectLevelsEnabled", "value"):
            if isinstance(value.get(name), list):
                value = value[name]
                break
    if isinstance(value, list):
        valid = {item for item in value if isinstance(item, str) and item in LEVEL_LABELS}
        return [level for level in LEVEL_ORDER if level in valid]
    raise RuntimeError(f"无法解析 effectLevelsEnabled 列表：{output!r}")


def parse_bool(output, key):
    """Accept JSON or a single CLI boolean; never infer false from an error."""
    try:
        value = json.loads(output)
    except ValueError:
        value = None
    if type(value) is bool:
        return value
    if isinstance(value, dict):
        for name in (key, "value"):
            if type(value.get(name)) is bool:
                return value[name]
    words = re.findall(r"\b(true|false)\b", output, re.IGNORECASE)
    if len(words) == 1:
        return words[0].lower() == "true"
    raise RuntimeError(f"无法解析 {key} 的布尔值：{output!r}")


def compositor_owners():
    owners = set()
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            if (entry / "comm").read_text().strip() == "treeland":
                owners.add(pwd.getpwuid(entry.stat().st_uid).pw_name)
        except (OSError, KeyError):
            continue
    return sorted(owners)


def desktop_users():
    if not shutil.which("loginctl"):
        return []
    users = set()
    try:
        sessions = run(["loginctl", "list-sessions", "--no-legend", "--no-pager"])
        for line in sessions.splitlines():
            fields = line.split()
            if not fields:
                continue
            properties = run(["loginctl", "show-session", fields[0],
                              "-p", "Name", "-p", "Type", "-p", "Class", "-p", "Active"])
            values = dict(line.split("=", 1) for line in properties.splitlines()
                          if "=" in line)
            if (values.get("Active") == "yes"
                    and values.get("Type") in ("wayland", "x11")
                    and values.get("Class") in ("user", "user-early")):
                if values.get("Name"):
                    users.add(values["Name"])
    except (RuntimeError, subprocess.TimeoutExpired):
        pass
    return sorted(users)


def choose_user(explicit, candidates, question):
    if explicit:
        pwd.getpwnam(explicit)
        return explicit
    if len(candidates) == 1:
        return candidates[0]
    if not sys.stdin.isatty():
        raise RuntimeError(question + "；请通过命令行参数指定。")
    if candidates:
        print("候选账户：" + "、".join(candidates))
    value = input(question + "：").strip()
    pwd.getpwnam(value)
    return value


class Controller:
    def __init__(self, owner, user):
        self.owner = owner
        self.user = user
        self.uid = pwd.getpwnam(user).pw_uid
        self.prefix = []
        if os.geteuid() != pwd.getpwnam(owner).pw_uid:
            if not shutil.which("sudo"):
                raise RuntimeError(f"需要以 {owner} 身份调用配置工具，请安装 sudo 或切换账户。")
            self.prefix = ["sudo", "-u", owner, "--"]

    def user_command(self, action, key, *extra):
        return self.prefix + ["dde-dconfig", action, "-u", str(self.uid), "-a", APP,
                              "-r", USER_RESOURCE, "-k", key, *extra]

    def get_level(self):
        output = run_dconfig(self.user_command("get", "effectLevel"))
        raw = output.strip()
        try:
            value = json.loads(raw)
        except ValueError:
            value = None
        if isinstance(value, str):
            return value
        if isinstance(value, dict):
            for name in ("effectLevel", "value"):
                if isinstance(value.get(name), str):
                    return value[name]
        return raw

    def get_enabled_levels(self):
        output = run_dconfig(self.user_command("get", "effectLevelsEnabled"))
        return parse_enabled_levels(output)

    def set_enabled_levels(self, levels):
        normalized = [level for level in LEVEL_ORDER if level in set(levels)]
        run_dconfig(self.user_command("set", "effectLevelsEnabled", "-v", json.dumps(normalized)))
        actual = self.get_enabled_levels()
        if actual != normalized:
            raise RuntimeError("effectLevelsEnabled 写入后读回不一致，可能受只读策略限制。")
        print(f"effectLevelsEnabled（允许激活的档位）：{actual}，配置已读回确认。")

    def set_level(self, level):
        if level not in LEVEL_LABELS:
            raise RuntimeError(f"不支持的档位：{level}（可选：low / medium / high）")
        enabled = self.get_enabled_levels()
        if level not in enabled:
            allowed_text = ", ".join(enabled) if enabled else "无"
            raise RuntimeError(f"档位 {level} 未在 effectLevelsEnabled 中启用（当前允许：{allowed_text}）。")
        run_dconfig(self.user_command("set", "effectLevel", "-v", level))
        actual = self.get_level()
        if actual != level:
            raise RuntimeError("effectLevel 写入后读回不一致，可能受只读策略限制。")
        print(f"effectLevel（用户动效与特效档位）：{actual}（{LEVEL_LABELS[actual]}），配置已读回确认。")

    def get_bool(self, key):
        output = run_dconfig(self.user_command("get", key))
        return parse_bool(output, key)

    def set_bool(self, key, value):
        label = ITEMS[key]
        serialized = str(bool(value)).lower()
        run_dconfig(self.user_command("set", key, "-v", serialized))
        actual = self.get_bool(key)
        if actual != bool(value):
            raise RuntimeError(f"{key} 写入后读回不一致，可能受只读策略限制。")
        print(f"{key}（{label}）：{'开启' if actual else '关闭'}，配置已读回确认。")

    def snapshot(self):
        return {
            "level": self.get_level(),
            "enabled_levels": self.get_enabled_levels(),
            "bools": {key: self.get_bool(key) for key in ITEMS},
        }


def show(state):
    level = state["level"]
    enabled_levels = state["enabled_levels"]
    bools = state["bools"]
    label = LEVEL_LABELS.get(level, "未知档位（将被忽略）")
    allowed_text = ", ".join(enabled_levels) if enabled_levels else "无"
    print(f"\n当前用户档位：{level}（{label}）｜允许激活：{allowed_text}")
    index = 1
    for title, mapping in GROUPS:
        print(f"\n[{title}]")
        print(" 编号  状态  配置键                             功能")
        for key, desc in mapping.items():
            print(f" {index:>2}    {'开' if bools[key] else '关'}    {key:<34} {desc}")
            index += 1
    print()


def resolve(token):
    keys = list(ITEMS)
    if token.isdigit() and 1 <= int(token) <= len(keys):
        return keys[int(token) - 1]
    if token in ITEMS:
        return token
    raise RuntimeError(f"未知编号或配置键：{token}")


def resolve_targets(token):
    lowered = token.lower()
    if lowered == "all":
        return list(ITEMS)
    if lowered in ("animation", "animations", "anim"):
        return list(ANIMATION_LABELS)
    if lowered in ("effect", "effects"):
        return list(LEVEL_EFFECT_LABELS) + list(USER_EFFECT_LABELS)
    return [resolve(token)]


HELP = """命令：
  level                      查看当前用户档位与允许激活的档位列表
  level low|medium|high      切换用户档位（仅允许激活 effectLevelsEnabled 中的档位，并同步 32 项布尔开关）
  levels low [medium] [high] 设置 effectLevelsEnabled（允许激活的档位列表，可写 levels empty 置空）
  3                          切换编号 3 的布尔开关
  off 3 / on 3               关闭／打开编号 3
  off all / on all           关闭／打开全部动画与特效
  off anim / on anim         关闭／打开全部动画
  off effect / on effect     关闭／打开全部特效
  list                       刷新当前状态
  restore                    恢复本次启动时记录的档位、允许列表与各项开关值
  help                       查看帮助
  quit                       退出（保留当前设置）
"""


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--user", help="被测试桌面登录用户名，默认自动识别")
    parser.add_argument("--compositor-user", help="treeland 进程属主，默认自动识别")
    args = parser.parse_args(argv)
    if not shutil.which("dde-dconfig"):
        raise RuntimeError("未找到 dde-dconfig；请在已安装本次 Treeland 的目标机器运行。")
    owner = choose_user(args.compositor_user, compositor_owners(), "treeland 进程属主用户名")
    candidates = desktop_users()
    if not candidates and owner != "dde":
        candidates = [owner]
    user = choose_user(args.user, candidates, "被测试的桌面登录用户名（不是 SSH 用户名）")
    controller = Controller(owner, user)
    print(f"进程属主：{owner}；被测桌面用户：{user}（UID {controller.uid}）")
    print("仅修改配置，不重启 Treeland。设置会保存；请输入 restore 恢复本次初始值。")
    print("请在动画结束后修改，再触发功能观察效果；读回成功不代表视觉效果已通过验收。")
    original = controller.snapshot()
    show(original)
    print(HELP)
    while True:
        try:
            parts = shlex.split(input("开关> "))
            if not parts:
                continue
            action = parts[0].lower()
            if action in ("quit", "q", "exit"):
                break
            if action in ("help", "h", "?"):
                print(HELP)
            elif action == "level" and len(parts) == 1:
                current = controller.get_level()
                enabled_levels = controller.get_enabled_levels()
                label = LEVEL_LABELS.get(current, "未知档位（将被忽略）")
                print(f"当前用户档位：{current}（{label}）｜允许激活：{enabled_levels}")
            elif action == "level" and len(parts) == 2:
                controller.set_level(parts[1].lower())
            elif action == "levels" and len(parts) == 1:
                print(f"允许激活的档位：{controller.get_enabled_levels()}")
            elif action == "levels" and len(parts) >= 2:
                tokens = [item.lower() for item in parts[1:]]
                if len(tokens) == 1 and tokens[0] in ("none", "empty"):
                    controller.set_enabled_levels([])
                else:
                    invalid = [item for item in tokens if item not in LEVEL_LABELS]
                    if invalid:
                        raise RuntimeError(f"无效档位：{', '.join(invalid)}（可选：low / medium / high）")
                    controller.set_enabled_levels(tokens)
            elif action in ("list", "ls", "status") and len(parts) == 1:
                show(controller.snapshot())
            elif action == "restore" and len(parts) == 1:
                failures = []
                try:
                    controller.set_enabled_levels(original["enabled_levels"])
                except (RuntimeError, subprocess.TimeoutExpired) as error:
                    failures.append(f"effectLevelsEnabled: {error}")
                if (original["level"] in LEVEL_LABELS
                        and original["level"] in original["enabled_levels"]):
                    try:
                        if controller.get_level() != original["level"]:
                            controller.set_level(original["level"])
                            time.sleep(0.2)
                    except (RuntimeError, subprocess.TimeoutExpired) as error:
                        failures.append(f"effectLevel: {error}")
                for key, value in original["bools"].items():
                    try:
                        if controller.get_bool(key) != value:
                            controller.set_bool(key, value)
                    except (RuntimeError, subprocess.TimeoutExpired) as error:
                        failures.append(f"{key}: {error}")
                if failures:
                    raise RuntimeError("部分配置恢复失败：\n  " + "\n  ".join(failures))
                print("已恢复本次启动时的值。")
            elif action in ("on", "off") and len(parts) == 2:
                enabled = action == "on"
                for key in resolve_targets(parts[1]):
                    controller.set_bool(key, enabled)
            elif len(parts) == 1:
                key = resolve(parts[0])
                controller.set_bool(key, not controller.get_bool(key))
            else:
                raise RuntimeError("命令格式不正确；输入 help 查看用法。")
        except (RuntimeError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
            print(f"错误：{error}", file=sys.stderr)
        except (EOFError, KeyboardInterrupt):
            print()
            break
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, KeyError, ValueError, OSError, subprocess.TimeoutExpired) as error:
        print(f"错误：{error}", file=sys.stderr)
        sys.exit(1)
