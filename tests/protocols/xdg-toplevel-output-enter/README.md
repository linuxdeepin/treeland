# `xdg-toplevel-output-enter` 测试规范

## 范围

- XML / interface：核心 Wayland `wl_surface.enter` / `leave`、`xdg_toplevel`、`wp_fractional_scale_v1`（version 1）
- 测试源码：`tests/protocols/xdg-toplevel-output-enter/`
- Fixture：两个 headless output + 未附加 buffer 的真实 `xdg_toplevel`
- 覆盖等级：E

## 必须观察到的结果

| 场景 | 客户端动作 | 必须观察到的结果 | 证据层级 |
| --- | --- | --- | --- |
| 窗口映射之前 | 创建 `xdg_toplevel` 并 `commit`，收到首个 `configure` | 没有 `wl_surface.enter` / `leave`，但已收到 `preferred_scale` | P |
| 窗口映射之后 | `ack_configure` 并附加 buffer | 收到 `wl_surface.enter`，窗口位于一个 output 上 | P |
| 映射之前关闭 | 销毁尚未映射的窗口 | 连接保持可用，后续窗口行为不变 | P |
| 映射之前移除 output | 销毁生产 `WSurface::outputs()` 中的 output | 客户端没有收到 `enter` / `leave`；映射后只进入剩余的 output | E |

## 生产结果

窗口映射之前不在任何 output 上，因此 `wl_surface.enter` 必须等到映射之后。GTK 3 在首个
`configure` 之前收到 `enter` 时，会用未映射窗口的占位尺寸（200x200）覆盖应用请求的尺寸。
首选缩放则必须提前到达，供客户端绘制第一帧。

`invoke_on_server_thread()` 只负责移除 output：它从生产 `SurfaceWrapper` 中找到尚未映射的窗口，
并销毁其 `WSurface::outputs()` 记录的 output。

## 已知边界 / 下一项结果

未覆盖 `xdg_popup`、subsurface 与 layer surface，它们的 `enter` 时机没有改变。未运行真实的 GTK 3 客户端。
