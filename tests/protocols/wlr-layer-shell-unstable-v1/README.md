# `wlr-layer-shell-unstable-v1` 测试规范

## 范围

- XML / interface：`dde-wlroots/protocol/wlr-layer-shell-unstable-v1.xml`，
  `zwlr_layer_shell_v1` / `zwlr_layer_surface_v1` v5。
- 测试源码：`tests/protocols/wlr-layer-shell-unstable-v1/`。
- Fixture：完整 Treeland desktop integration fixture、真实 headless `wl_output`、默认 seat。
- 覆盖等级：P / E。

wlroots 提供 native layer-shell；waylib 的 `WLayerShell` / `WLayerSurface` 负责 wrapper 与
native handle 生命周期，`ShellHandler::init()` 通过 `attach<WLayerShell>()` 接入。测试前将
waylib 发布版本由 v4 修正为 v5，故 XML 的 `set_exclusive_edge` 已可由真实 client 请求。

## 必须观察到的结果

| 场景 | 客户端动作 | 必须观察到的结果 | 证据层级 |
| --- | --- | --- | --- |
| 初始 layer 映射 | 创建 roleless `wl_surface`；`get_layer_surface(top)` 后设置 size、top/left/right anchor、exclusive zone、margin、exclusive keyboard 与 exclusive edge；先空 commit | client 收到唯一初始 `configure`，且尚未 attach buffer | P |
| configure 后映射 | 对最新 configure serial 调用 `ack_configure`，再 attach 1920×40 shm buffer 并 commit | 同一 surface 映射为真实 `WLayerSurface` / `SurfaceWrapper`，进入 top-layer 的 output container；其 anchor、exclusive-zone、top margin、keyboard interactivity 与请求一致 | E |
| exclusive keyboard | 映射 top-layer exclusive surface | 默认 seat container 的真实 `keyboardFocusSurface()` 是该 layer wrapper | E |
| layer 变更 | `set_layer(overlay)` 后 commit | 同一 production wrapper 从 top container 迁移到 overlay container，`WLayerSurface::layer()` 为 overlay | E |
| 独占区域扩大与拖拽窗口避让 | 将 CSD xdg-toplevel 拖到顶部 40px 面板内后调用 `ensureSurfaceNormalPositionValid()`；随后通过 `set_size` + `set_exclusive_zone` 把顶部独占区扩到 100px，再切换为角锚定（`TOP|LEFT`）+ v5 `set_exclusive_edge(TOP)` 扩到 140px | 拖拽释放后 CSD 窗口顶部被夹到 `>= 40`；独占区扩到 100px 与 140px 后，output `exclusiveZone().top()` 同步更新，拖拽后的窗口顶部下移至新独占区下方 | E |
| 右侧任务栏嵌套子菜单翻转 | 创建锚定在屏幕右侧的 layer surface；经 `get_popup` 挂载左侧父菜单，再在父菜单右侧创建带 `FLIP_X` 的子菜单并触发 `xdg_popup.reposition` | 子菜单初始 configure 与 `reposition` configure 的 `x` 均被 wlroots 约束翻转为 `-200`（父菜单左侧），服务端真实几何满足 `child.right <= parent.left` 且完整落在 output 内，不覆盖父菜单 | E |
| 底部任务栏一级弹窗 `FLIP_Y` 与 CSD 偏移 | 创建锚定在屏幕底部的 60px layer surface；在 `(300, 12)` 挂载带 `FLIP_Y` 与 `(16, 16)` `window_geometry` 偏移的 `200×240` 一级弹窗，随后 `reposition` 到 `(300, 42)` | 初始与 `reposition` configure 分别向上翻转为 `-227` 与 `-197`（底边紧贴各自光标位置而非贴屏幕底边），且服务端 `normalGeometry()` 精确定位到 `layer + (300, -227/-197)`，不叠加额外 `+16` CSD 阴影偏移 | E |
| output 移除（迁移） | 再创建一个 `get_layer_surface(output=NULL)` 的浮动 layer surface 与一个 mapped xdg-toplevel；compositor 线程 `wlr_output_destroy()` 当前主屏 | 主屏切到剩余 output；带显式 output 的 surface 收到 `closed`；浮动 surface 不被关闭（迁移到新主屏）；toplevel 的 `ownsOutput()` 仍非空且其几何中心落在该 output 内 | E |
| output 移除（全部） | 继续销毁剩下的 output，直到没有 output | `primaryOutput()` 变为 `nullptr`，浮动 layer surface 收到 `closed`；compositor 不 abort（本用例回归 `Q_ASSERT(container)`） | E |
| output 移除后所有权清理 | 全部 output 移除后读取仍然存活的 xdg-toplevel | toplevel 的 `ownsOutput()` 为 `nullptr`：不允许留下指向已删除 `Output` 的悬垂指针 | E |
| output 重新接入 | 全部 output 移除后，compositor 线程再 `add_headless_output()` 一个 headless output | 新 output 成为主屏；toplevel 仍然 mapped，`ownsOutput()` 指向新主屏（只重新归属、不重新摆放位置） | E |
| 确定性排列（多层） | 同一 output 上按不同顺序创建 narrow/full-width 的 `TOP` 面板、未初始化的 surface，以及 `OVERLAY`/`TOP`/`BOTTOM` 三层面板 | `LayerArrangeKey` 排序下，各面板的 `SessionOutput::validGeometry()` 与 `exclusiveZone()` 与协议层顺序 + 全宽权重一致；结果与创建顺序无关（稳定回退） | E |
| Show Desktop | 在 layer 面板与普通窗口同时 mapped 时触发 Show Desktop，再退出 | layer 面板不在 `workspaceSurfaces()` 中且全程可见；普通窗口隐藏，退出后两者恢复 | E |
| 迁移合并 | `moveSurfacesToOutput()` 一次迁移两个 layer surface | `LayerShellArrangeCoordinator::flushCount()` 只增加 1（事务合并），两个 surface 均迁到目标 output | E |
| 多轮热插拔 band 一致性 | 在新主屏上创建浮动（`output=NULL`）layer surface，保持 mapped 的同时反复移除/重新接入 output 3 轮 | 每轮该 surface 的 `stackingLayer()` 仍为 `LayerTop`（900），`ownsOutput()` 指向主屏，`outputs()` 只有 1 个且自洽 | E |
| 生命周期 | `zwlr_layer_surface_v1.destroy`、`zwlr_layer_shell_v1.destroy` | layer resource 与 manager 均可正常销毁，无 protocol error | P |

## 生产结果

测试 client 遵守 XML 的初始映射顺序：先获取 layer role、完成所有双缓冲 state request、空
commit，等待生产 compositor 的 `configure`，ack 后才 attach buffer。fixture 不手工创建
`WLayerSurface` 或发送 configure。

该 buffer commit 进入 wlroots native layer-shell；waylib `WLayerShell` 创建
`WLayerSurface`，`ShellHandler::onLayerSurfaceAdded()` 为同一 surface 创建 `SurfaceWrapper`，
并由 `updateLayerSurfaceBand()` 归入 Treeland 对应的 layer band 与 output 归属。测试通过
compositor-thread bridge 读取此真实 wrapper、其 `WLayerSurface` 属性、`ownsOutput()` 与 stacking band。

top layer 的 exclusive keyboard interactivity 经生产 focus 规则使该 wrapper 成为默认 seat 的
keyboard focus。之后同一 client 的 `set_layer(overlay)` commit 触发 waylib 的 `layerChanged`；
`ShellHandler` 将原 wrapper 的 band 切到 overlay。上述映射、band placement、focus 与
迁移构成 E 级业务链路；configure/ack、exclusive-edge 与 destroy 仅证明协议/生命周期，属于 P。

output 移除用例不伪造事件：compositor 线程直接 `wlr_output_destroy()` 一个 real headless
output，走的是与 DRM 拔出、VT 切换相同的 `WBackend::outputRemoved()` →
`OutputManager::outputRemoved()` → `RootSurfaceContainer::removeOutput()` 链。浮动 surface 的
`WLayerSurface::output()` 恒为 `nullptr`，正是 `RootSurfaceContainer::removeOutput()` 判定的
「迁移到主屏」条件。

同一个用例还盯住主屏移除的另外两个结果：`OutputManager::onScreenRemoved()` 必须把该屏上的
普通窗口迁移到剩余主屏（否则窗口坐标停在已删除屏的坐标系、`ownsOutput` 被置空后不可见），
以及没有剩余 output 时 `primaryOutput()` 必须为 `nullptr` 而不是悬垂的主屏指针。为了让用例
不依赖 fixture 恰好提供几个 output，服务端会回传移除前后的 output 数量，客户端据此选择
「迁移」或「直接关闭」的预期；主屏判定也由服务端回传（wrapper 所在 container 的 output 是否
等于 `primaryOutput()`），不靠 registry 顺序推测。

全部 output 移除之后，用例再读一次仍然存活的 xdg-toplevel：它的 `ownsOutput()` 必须已被清成
`nullptr`，不能留下指向已删除 `Output` 的悬垂指针；随后重新接入一个 headless output，toplevel
必须被重新归属到新的主屏。这两步走的是 `OutputManager::outputRemoved()` 中 `delete o;` 之前的
`Output::invalidate()`，以及 `RootSurfaceContainer::addOutput()` → `updateSurfaceOutputs()` 的恢复
路径，正是 `Workspace::updateSurfaceOwnsOutput()` 读取 `ownsOutput()->output()` 的地方。

需要说明的是，这个 fixture 复现不出现场那次 abort：`wlr_output_destroy()` 会同步跑完
`outputRemoved()` 的全部清理（含 `delete o`），中间没有事件循环让某个 surface 观察到
「`Output` 还活着、原生 output 已经没了」的窗口；上面两步因此是恢复路径的不变量覆盖，
不是该 abort 的复现器。

## 已知边界 / 下一项结果

- 已覆盖 `get_popup` 挂载父菜单与嵌套子菜单的 `xdg_positioner` 约束翻转及 `reposition`；尚未覆盖 `popup_done` 关闭链路。
- 未在独立失败连接覆盖 role、invalid layer、already constructed、invalid size/anchor/keyboard
  interactivity/exclusive edge 等 protocol error。
- 已验证多个 layer surface 的确定性排列（协议层 + 全宽权重 + 稳定回退）与 exclusive-zone 对
  `SessionOutput::validGeometry()` 的影响；未验证其对 maximized toplevel usable area 的最终几何
  影响，或最终 output 像素。
- 确定性排列用例断言的是绝对像素（依赖 headless output 的默认 1920×1080 / scale 1.0），
  output 尺寸或缩放变化需要同步更新期望值。
