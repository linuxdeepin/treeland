# `output-capture-cursor` 测试规范

## 范围

- XML / interface：`zwlr_screencopy_manager_v1`（version 3）、`ext_image_copy_capture_manager_v1` 与 `ext_output_image_capture_source_manager_v1`（version 1）
- 测试源码：`tests/protocols/output-capture-cursor/`
- Fixture：1920x1080 的 headless output + 虚拟指针设备；光标为 32x32 的品红色方块。`wlr_output_lock_software_cursors()` 用来代表没有光标平面的输出，此时合成器把光标画进主缓冲区
- 覆盖等级：V

## 必须观察到的结果

捕获结果中有光标，当且仅当客户端请求了光标。

| 场景 | 客户端动作 | 必须观察到的结果 | 证据层级 |
| --- | --- | --- | --- |
| 单次捕获 | 通过两个协议各做一次不带光标与带光标的捕获 | 品红色像素分别为 0 与 1024 | V |
| 映射窗口后再次捕获 | 映射纯绿色 `xdg_toplevel`，重复上面的捕获 | 每张图都有该窗口，说明不带光标的画面不是旧帧 | V |
| 同一输出上的两个 session | 分别请求与不请求光标，两种创建顺序各一次，其间光标移动 3 次 | 每个 session 只得到自己请求的内容，且光标位于当前位置 | V |
| 带光标的 session 先结束 | 销毁该 session，保留另一个 | 输出的 `software_cursor_locks` 回到 session 创建之前的值 | I |
| 有光标平面的输出 | 释放软件光标锁后重复单次捕获与两个 session 的场景 | 与上面相同 | V |

## 生产结果

没有光标平面时，`OutputHelper::compositeLayers()` 把光标合成到主画面之上。合成前的主画面经
`wlr_output_set_cursorless_buffer()` 交给 wlroots，未请求光标的捕获从中拷贝。修复前，这些捕获得到
带光标的画面。

`TREELAND_ENABLE_GPU_PROTOCOL_TESTS=ON` 时，另以 GLES2 渲染器运行一次。

## 已知边界 / 下一项结果

只验证拷贝到 `wl_shm` 缓冲区，未覆盖 DMA-BUF 与 Vulkan 渲染器。未覆盖输出缩放、旋转，以及
`Output::forceSoftwareCursor`（光标不作为输出图层，而是直接画在场景中）。
