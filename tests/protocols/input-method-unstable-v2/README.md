# `input-method-unstable-v2` 测试规范

## 范围

- XML / interface：`dde-wlroots/protocol/input-method-unstable-v2.xml` /
  `zwp_input_method_manager_v2`、`zwp_input_method_v2`、popup surface 与 keyboard grab v2
- 测试源码：`tests/protocols/input-method-unstable-v2/`
- Fixture：完整生产 `Treeland` / `WaylandServer`、默认 seat 与 headless output。一个 client 作为 mapped 且
  focused 的 text-input-v2 应用，另一个 client 作为 IM；不依赖系统输入法或物理设备。`ShellHandler`
  创建的 `WInputMethodHelper` 经 `WInputMethodManagerV2` 使用 wlroots 原生 global。
- 覆盖等级：**P / E**；P 覆盖 XML 的资源、生命周期与单 seat 约束，E 覆盖真实 text-input ↔ IM 转发。

## 必须观察到的结果

| XML 语义 | 客户端动作 | 必须观察到的结果 | 证据层级 |
| --- | --- | --- | --- |
| inactive 接受编辑状态 | 首个 input method 在未 `activate` 时依次 `commit_string`、`set_preedit_string`、`delete_surrounding_text`、`commit(0)` | 请求不造成协议错误，也不产生 input-method event；后续 active text-input 的 reset 语义由下一层 E 测试验证 | P |
| popup 角色和销毁顺序 | 为无角色 `wl_surface` 调用 `get_input_popup_surface`，先销毁 popup 再销毁 surface | 创建和销毁均无协议错误 | P |
| focused text-input 的状态快照 | fake app 映射 xdg toplevel，并 enable text-input-v2，设置 surrounding text/content type/cursor rectangle | fake IM 收到 `activate`、`surrounding_text("abc",3,3)`、`text_change_cause(input_method)`、`content_type(auto_completion,email)` 和一个 `done` | E |
| focused text-input 的 disable/再 enable | fake app 在仍 focused 时 `disable`，随后对同一 surface 再 `enable` | fake IM 先收到一次 `deactivate`，再收到第二次 `activate`；生产 helper 不残留旧 text-input | E |
| IM 编辑结果回传应用 | fake IM 设置 delete、commit string、preedit 后 `commit(0)` | fake app 收到正确的 `delete_surrounding_text(1,2)`、`commit_string("committed")`、preedit string/cursor/styling | E |
| 清空 preedit | fake IM 在不发送 `set_preedit_string` 的情况下 `commit`（fcitx5 清空 preedit 时的行为） | fake app 再次收到 `preedit_string` 且文本为空，残留的组合文本被清除（此前只在非空时转发，导致应用永远保留旧 preedit） | E |
| 丢焦点时清 preedit | fake IM 被销毁，focused text-input 因此收到 `leave`（与切窗口时走同一条 `sendLeave()` 路径） | fake app 在 `leave` 前再收到一次空的 `preedit_string`（断言同时校验事件先后顺序），组合文本被清除而不是留给客户端自行处理 | E |
| 输入法重启后只激活一次 | 文本框仍 enabled 且 focused 时销毁 fake IM，再在同一 seat 上重建 fake IM | 新 fake IM 只收到一次 `activate`（`surrounding_text`、`done` 也各 1 次），fake app 收到第二次 `enter`：`resendKeyboardFocus()` 里的 `sendEnter()` 已经通过 `enabled()` 完成激活，`handleNewIMV2()` 不得再补发一次，否则 v2 客户端会看到重复的 activate/surrounding_text/content_type/done 序列 | E |
| 两个 text input 各激活一次 | 一个 fake app 在同一 surface 上启用两个 text input v2，再重建 fake IM | 新 fake IM 收到 2 次 `activate`（每个 text input 一次）：resend 期间已经发生过激活时不得再补发，否则会变成 3 次 | E |
| active popup 定位 | fake IM 为 roleless surface 创建 popup | 收到生产 helper 按 text-input cursor rectangle 发出的 `text_input_rectangle(11,12,13,14)` | E |
| inactive 时创建的 popup 延迟绑定与复用 | 在 text-input disabled 期间创建 `input_popup_surface_v2`，随后 enable、再 disable/re-enable（光标矩形不变） | popup 不被丢弃；首次激活与再次激活均收到 `text_input_rectangle(11,12,13,14)` | E |
| keyboard grab 资源 | `grab_keyboard` 后 roundtrip，再 `release` | 子资源可创建并按 release 生命周期销毁 | P |
| 等价键盘映射复用 | 初次切回键盘组后，应用获取 `wl_keyboard`，随后切换到虚拟键盘、键盘组，再回到虚拟键盘 | 应用收到一次初始 `wl_keyboard.keymap`，切换过程中不再收到该事件 | E |
| 每 seat 唯一 input method | 同一 `wl_seat` 再次 `get_input_method` | 第二对象只收到一次 `unavailable`，没有其他 event | P |
| manager 与子对象生命周期分离 | `zwp_input_method_manager_v2.destroy` 后继续向第一个 IM 提交并 roundtrip | 已创建的 IM 未被 manager destroy 连带销毁，也没有协议错误 | P |

## 生产结果

`WaylandServer::init() → ShellHandler::init() → WInputMethodHelper →
WServer::attach<WInputMethodManagerV2>() → wlr_input_method_manager_v2_create()`。

同一个 seat 的第二个 IM 是由生产 `WInputMethodHelper::handleNewIMV2()` 调用
`wlr_input_method_v2_send_unavailable()`。测试断言这个 event 是其唯一 event，而不是仅检查
client 未崩溃。popup 与 keyboard grab 的 resource 则由
`dde-wlroots/types/wlr_input_method_v2.c` 创建和销毁。

### E 级证据

测试不依赖系统输入法：一个 client 映射真实 xdg toplevel、创建 text-input-v2 并提交状态，
但暂不 enable；另一个 client 先创建 IM 并验证 inactive 编辑，第一个 client 再
enable text-input-v2 触发激活。由
`WInputMethodHelper` 从真实 focused text-input 读取 surrounding text、content type、cursor
rectangle 后发送给 IM。测试断言这些 event 的 payload，而不是 fixture 伪造 event。

IM 的 delete/commit/preedit 随后经同一生产 helper 回传到第一个 client 的 text-input 对象；
该 client 断言收到的删除范围、committed 文本与 preedit 属性。keyboard-grab 的 keymap、按键、
modifier、repeat-info 也由另一 client 的 virtual keyboard 经真实 `WSeat` 转发。因此状态同步、
编辑回传、popup rectangle 与 grab 输入为 E 级；inactive、重复 IM 与资源销毁仍为 P 级。

### 输入法重启只激活一次

销毁 fake IM 会让生产 `notifyLeave()` 对仍聚焦的 text-input-v2 调用 `sendLeave()`，
该 text-input 随即 `disabled()`，`WInputMethodHelper` 因此清空 `enabledTextInput`，但
`WTextInputV2` 自己的 `enabledSurface` 仍然保留。重建 fake IM 时 `resendKeyboardFocus()`
重新 `sendEnter()`，`WTextInputV2::sendEnter()` 又发出 `enabled()`，`handleTIEnabled()`
已经完成一次激活；`handleNewIMV2()` 里“输入法上线后补发激活”的逻辑必须只在 resend 期间
没有发生过激活时才补发，否则会再激活一次。断言 `activate`、`surrounding_text`、`done`
各为 1，去掉“resend 前后比较激活次数”这一判断后该用例失败（`activate` 变成 2）。

同一个客户端在同一 surface 上启用两个 text input 时，`handleTIEnabled()` 会依次经过两个
text input 并最终回到 resend 之前那个，所以不能用“`enabledTextInput()` 是否还是原来那个”
判断 resend 有没有激活过；这里改用 `WInputMethodHelper` 内部的激活计数，该场景断言
`activate` 为 2（每个 text input 一次），回到指针比较则变成 3。

## 已知边界 / 下一项结果

测试客户端直接调用 XML 中全部 **11 / 11 request**（含 `destroy` / `release`）：manager 2、
input method 7、popup 1、keyboard grab 1。

已实际断言 `unavailable` 以及 active 状态链的 `activate`、`surrounding_text`、
`text_change_cause`、`content_type`、`done`、`text_input_rectangle`，并由 fake text-input 断言
IM commit 的文本 event。client 在仍 focused 时 `disable` 会经生产
`WTextInputV2::clearEnabledSurface()` 触发 `disabled()`，再由 `WInputMethodHelper` 向 IM 发
`deactivate`；同一 text-input 再次 `enable` 会重新 `activate`。下列 event 仍未覆盖，不能以
headless 空 seat 的“没有 event”冒充覆盖：

- focus 转移导致的 `deactivate`，以及连续 text-input state update 是否只传递最新快照。

自包含测试已经由另一个 client 的 virtual keyboard 驱动并断言 keyboard-grab 的
`keymap`、`key`、`modifiers`、`repeat_info`；使用另一 client 避免 IM 自己注入的 virtual keyboard
被生产实现按回环规则转交 default grab。下一项 E 级测试应覆盖 focus 转移后的 `deactivate` 和
两次 text-input state update 的最新状态快照。
