# XWayland 初始摆放

覆盖 Issue 「Treeland 里面的防呆逻辑有点问题」里 X11 侧的验收点：X11 客户端自己指定的
初始位置越出可用区域时必须被夹回屏幕内。

Fixture 在 headless wlroots + pixman 环境里启动真实的 Xwayland（与其它 protocol test 相同，
`WLR_XWAYLAND=$<TARGET_FILE:treeland-xwayland>`）。客户端在测试进程里用 `/tmp/.xauth_<display>`
授权连上 Xwayland，是真正的 X11 客户端，它的 ConfigureWindow 请求由 wlroots xwm 转给合成器。

| 用例 | 场景 | 断言 |
| --- | --- | --- |
| `x11.initial_position_clamped` | 800x600 窗口映射在 (5000,5000) | 整窗（含标题栏）落在可用区域内，客户区右下角贴齐 `(valid.right, valid.bottom)` |
| `x11.initial_position_kept` | 400x300 窗口映射在 (100,100) | 客户区正好落在 `(valid+100, valid+100)`：请求是客户区坐标，标题栏不能被重复扣除 |
| `x11.override_redirect_move_clamped` | 300x200 override-redirect 窗口映射在 (100,100) 后自行移动到 (5000,5000) | 地图之后的移动同样被夹回可用区域；这是唯一能真正驱动 `implicitPositionChanged` 处理的用例 |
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

- 托管窗口（带标题栏）地图之后的位置请求：本环境里 Xwayland 自己处理这类请求，`SurfaceWrapper`
  收不到 `WXWaylandSurface::requestConfigure`／`WXWaylandSurfaceItem::implicitPositionChanged`
  （在 `setup()`、`implicitPositionChanged`、`requestConfigure` 三处加调试输出跑全量用例，只有
  `setup()` 被触发；override-redirect 的移动会触发 `implicitPositionChanged`，托管窗口不会）。
  因此 `implicitPositionChanged` 里托管窗口那个分支**没有自动化覆盖**，只有 override-redirect
  分支被 `x11.override_redirect_move_clamped` 覆盖；`x11.initial_position_clamped` /
  `x11.initial_position_kept` 覆盖的是 `setup()` 记录请求后的初次摆放。
- 真实桌面下的「拖动标题栏跳动」「拖不回屏幕中间」：拖动期间 `m_xwaylandPositionFromSurface`
  为 `false`，处理器直接返回，这段逻辑无法在 fixture 里构造，需要真机（酷狗音乐等 X11 应用）复测。
- 真实 GPU / 真机桌面下的标题栏高度与动画（headless 下标题栏高度取自 `windowTitlebarHeight` 配置）。
