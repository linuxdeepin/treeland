# `wayland-text-input-unstable-v3` 测试规范

## 范围

- XML / interface：`zwp_text_input_manager_v3` / `zwp_text_input_v3`（version 1）
- 测试源码：`tests/protocols/wayland-text-input-unstable-v3/`
- Fixture：headless output fixture + 映射 xdg-toplevel；第二条连接作为 fake
  `zwp_input_method_v2`（`EXTRA_XMLS` 引入 `input-method-unstable-v2.xml`）
- 覆盖等级：E

## 必须观察到的结果

| 场景 | 客户端动作 | 必须观察到的结果 | 证据层级 |
| --- | --- | --- | --- |
| 绑定全局 | 绑定 `zwp_text_input_manager_v3` | 资源创建成功 | P |
| 创建 text_input | `get_text_input(seat)` | 返回非 NULL `zwp_text_input_v3` | P |
| 启用 + 提交 | `enable` + `commit` | 无协议错误 | P |
| **生产回读** | — | 回读真实 `wlr_text_input_v3::current_enabled` == true | **E** |
| 焦点进入 | 创建 text_input（toplevel 已聚焦） | 收到一次 `enter`；fake IM 收到一次 `activate` | E |
| 转发 preedit | fake IM `set_preedit_string("pre",0,3)` + `commit` | 客户端依次收到 `preedit_string("pre")`、`done` | E |
| 清空 preedit | fake IM 不发送 `set_preedit_string` 直接 `commit`（fcitx5 清空 preedit 时的行为） | 客户端收到一次空的 `preedit_string` 且文本为空（此前只在非空时转发，导致应用永远保留旧 preedit） | E |
| 没有组合文本时不转发空 preedit | 清空之后 fake IM 再次不带 `set_preedit_string` 直接 `commit`（fcitx5 对每个 `done` 都会这样回应） | 只收到 `done`，没有 `preedit_string`：该事件会替换客户端已选中的文本，用户拖动选择时选区会丢失 | E |
| 重新 enable 后不清旧 preedit | 组合过程中 `disable` + `commit`、`enable` + `commit`，随后 fake IM 空 `commit` | 只收到 `done`：`enable` 已重置 preedit 状态 | E |
| 丢焦点时清 preedit | 仍有组合文本时 fake IM 被销毁，focused text-input 因此收到 `leave`（与切窗口时走同一条 `sendLeave()` 路径） | 客户端在 `leave` 之前依次收到空的 `preedit_string` 和 `done`（断言校验完整事件顺序 `epdpddpddpdpdl`），组合文本被清除而不是留给客户端自行处理 | E |
| 已 disable 时不发状态更新 | 客户端 `disable` + `commit`，再销毁 fake IM 触发丢焦点 | 只收到 `leave`，不补发 `preedit_string`/`done`：已经 disable 的客户端不应收到活动输入会话之外的状态更新 | E |
| **输入法晚于文本框上线** | 没有任何 fake IM 时 `enable` + `commit`，之后才创建 fake IM（登录时首个窗口先 enable、fcitx5 后注册） | fake IM 收到一次 `activate`：该文本框不会再次 enable，合成器必须在输入法上线时补发激活 | E |
| **输入法重启** | 文本框仍持有键盘焦点时销毁 fake IM（触发 `leave`），随后重建 fake IM | 新 fake IM 收到一次 `activate`：补发激活必须发生在 `resendKeyboardFocus()` 重新 `enter` 之后，否则重启后输入法失效 | E |
| **失焦后不激活** | 另一个客户端的窗口接管键盘焦点（回读 `WSeat::keyboardFocusSurface()` 确认），再创建 fake IM | 文本框仍 enabled 但已失焦，fake IM 收到 `activate` == 0：否则输入法会处于“激活但收不到 commit”的状态 | E |
| **切走失焦立即停用并可再次激活** | 焦点回到原窗口激活 fake IM，再创建另一客户端窗口抢走焦点（不先发 `disable`），随后再 `disable` 并切回重新 `enable` | 焦点移走时 fake IM 立即收到 `deactivate`（不依赖客户端先发 `disable`），后续客户端补发 `disable` 不重复停用，焦点返回后能再次正常 `activate` | E |
| **未发 cursor_rectangle 时不闪现弹窗** | `enable` + `commit` 时不发 `set_cursor_rectangle`（如 Chromium/Electron/VSCode），fake IM 立即创建并提交 `input_popup_surface_v2`，随后客户端再发 `set_cursor_rectangle(200,120,0,20)` + `commit` | 提交前不向弹窗下发伪造的 `(0,0,0,0)` `text_input_rectangle`，且生产 `InputPopup` `SurfaceWrapper` 保持不可见（避免在左上角闪现）；收到 `set_cursor_rectangle` 后立即下发该矩形并在目标位置显示 | E |

## 生产结果

测试观察 Treeland 通过 `WTextInputManagerV3` 提供的文本输入 v3 服务。
客户端 `enable` + `commit` 后，setup 通过 `WTextInputManagerV3::newTextInput` 信号捕获
`WTextInputV3*`，回读真实 `wlr_text_input_v3::current_enabled` 断言为 true，
证明文本输入启用请求到达生产文本输入管道。

第二条连接作为 fake input method，让 `WInputMethodHelper::handleIMCommitted` 与
`notifyLeave()` 真正跑到 `WTextInputV3`：客户端按顺序记录 `enter` / `preedit_string` /
`commit_string` / `done` / `leave`，断言「空 preedit + done 必须早于 leave」。
去掉 `WTextInputV3::sendLeave()` 中的清空逻辑，或让它只转发非空 preedit，用例都会失败。

最后三个用例覆盖输入法上下线的时序，`WInputMethodHelper::handleNewIMV2()` 必须在
`resendKeyboardFocus()` 之后、且仅当文本框确实持有键盘焦点时补发激活：

1. 没有任何 fake IM 时先 `enable` + `commit`，再创建 fake IM（登录时 fcitx5 晚于首个窗口注册）；
2. 文本框仍聚焦时重建 fake IM（fcitx5 重启）——补发必须晚于重新 `enter`，否则重启后失效；
3. 另一个客户端的窗口接管焦点后再创建 fake IM——已失焦的文本框不得被激活。

把补发放进 `setInputMethod()`（无判空或无聚焦判断）会让第 2 或第 3 个用例失败。

## 已知边界 / 下一项结果

未验证 `surrounding_text`、`content_type` 等状态字段。
