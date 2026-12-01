# XWayland 初始摆放

覆盖 Issue 「Treeland 里面的防呆逻辑有点问题」里 X11 侧的验收点：X11 客户端自己指定的
初始位置越出可用区域时必须被夹回屏幕内。

Fixture 在 headless wlroots + pixman 环境里启动真实的 Xwayland（与其它 protocol test 相同，
`WLR_XWAYLAND=$<TARGET_FILE:treeland-xwayland>`）。客户端在测试进程里用 `/tmp/.xauth_<display>`
授权连上 Xwayland，是真正的 X11 客户端，它的 ConfigureWindow 请求由 wlroots xwm 转给合成器。

| 用例 | 场景 | 断言 |
| --- | --- | --- |
| `x11.initial_position_clamped` | 800x600 窗口映射在 (5000,5000) | 整窗（含标题栏）落在可用区域内，客户区右下角贴齐 `(valid.right, valid.bottom)` |
| `x11.override_redirect_clamped` | 300x200 override-redirect 窗口映射在 (5000,5000) | 同上；override-redirect 窗口不管理、也不带标题栏 |

报告坐标由 fixture 在合成器线程上读取：`SurfaceWrapper::normalGeometry()`（含标题栏的整窗）
换算成客户区坐标，加上 `titlebarGeometry()` 与 `Output::validGeometry()`。

没有 Xwayland 可用时返回 77（ctest `SKIP_RETURN_CODE`）。

```sh
cmake --preset ci
cmake --build --preset ci --target test_xwayland_placement
ctest --preset ci -R xwayland_placement -V
```

尚未覆盖：

- X11 客户端在窗口映射之后再次请求位置。本环境里的 Xwayland 会把 rootless 窗口的左上角
  限制在屏幕内，映射后的位置请求无法稳定构造出「越界」，因此 P3（`implicitPositionChanged`
  旁路的夹紧）没有独立用例，只能由 `Output::placeClientRequstPos()` 的同一个夹紧函数覆盖。
- 真实 GPU / 真机桌面下的标题栏高度与动画（headless 下标题栏高度取自 `windowTitlebarHeight` 配置）。
