# `pointer-cursor-surface-commit` 测试规范

## 范围

- XML / interface：核心 Wayland `wl_pointer.set_cursor`、`wl_surface.attach` / `commit`（`wl_surface` version 1，由 `attach` 的 x/y 携带 buffer 偏移），无额外协议 XML
- 测试源码：`tests/protocols/pointer-cursor-surface-commit/`
- Fixture：headless output + 虚拟指针设备 + 映射的真实 `xdg_toplevel`
- 覆盖等级：E

## 必须观察到的结果

以下步骤在同一条连接上连续执行 3 轮。

| 场景 | 客户端动作 | 必须观察到的结果 | 证据层级 |
| --- | --- | --- | --- |
| 获得 enter serial | 经 `WaylandServer::setCursorPosition()` 将光标移入窗口 | 客户端收到新的 `wl_pointer.enter` | E |
| 显示客户端光标 | 提交光标 surface，并以该 serial 调用 `set_cursor` | 生产 `WQuickCursor` 中存在显示该 surface 的 `WSurfaceItemContent` | E |
| 合成器改用自身光标 | 光标移出窗口 | `WCursor::cursor()` 不再是客户端资源光标 | E |
| 延迟删除之前的 commit | 返回事件循环之前，提交带 (3, 5) 偏移的光标 surface | 同一 `WSurface` 的 `bufferOffset()` 已改变，说明 commit 已被处理 | E |
| 合成器继续运行 | `wl_display_roundtrip()` | roundtrip 成功，且不再有光标项显示该 surface | E |

## 生产结果

`WQuickCursor` 不再显示客户端光标时，用 `deleteLater()` 释放显示该 surface 的 item，而
`WSurface` 仍然存活。测试在 item 被删除之前，让客户端的真实 commit 经 socket 和
`wl_event_loop_dispatch()` 到达生产 `WSurface`。修复前，`bufferOffsetChanged` 的槽函数会在此时
解引用空的 `cursorSurfaceItem`，合成器以 SIGSEGV 退出（#1929）。

`invoke_on_server_thread()` 只负责固定“光标移出”与“处理 commit”的先后顺序；commit 由 C 客户端通过
自己的连接发出，此时客户端线程正在等待该调用返回。等待 commit 以 `bufferOffset()` 改变为同步点，
20 秒期限仅在 commit 始终未到达时生效，并使测试失败。

## 已知边界 / 下一项结果

未验证光标像素（V 级）与热点位置。未覆盖 `wl_surface.offset`（version 5），以及由其他窗口在指针下方
映射而触发的光标切换；两者在 `WQuickCursor` 中走同一条释放路径。
