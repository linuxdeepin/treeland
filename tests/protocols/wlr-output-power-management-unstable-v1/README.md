# `wlr-output-power-management-unstable-v1` 测试规范

## 范围

- XML / interface：`dde-wlroots/protocol/wlr-output-power-management-unstable-v1.xml` /
  `zwlr_output_power_manager_v1` 与 `zwlr_output_power_v1` v1，配合核心 `wl_pointer`。
- 测试源码：`tests/protocols/wlr-output-power-management-unstable-v1/`。
- Fixture：完整 Treeland desktop integration fixture、启动时已有的唯一真实 headless
  output，以及 `attach_test_pointer_device()` 接入的真实 seat 指针设备。
- 覆盖等级：**P / E**；P 覆盖 native resource、排他约束、生命周期与 error，E 覆盖 OFF/ON
  经生产 `WaylandServer` 提交到真实 output enabled state，以及黑屏输入经生产
  `CompositorInputFilter` → `OutputManager` 的唤醒与事件消费行为、首帧提交后输入恢复。

## 必须观察到的结果

| XML 语义 | 客户端动作 | 必须观察到的结果 | 证据层级 |
| --- | --- | --- | --- |
| 初始状态 | 为真实 `wl_output` 调用 `get_output_power` 并 roundtrip | 恰好一次 `mode(on)`，无 `failed` | P |
| 每 output 排他 control | 在第一个 control 有效时再次 `get_output_power` | 第二对象只收到一次 `failed`，没有 `mode` | P |
| manager/child 生命周期分离 | destroy manager 后继续使用第一个 power object | 子对象仍有效；不产生 protocol error | P |
| 关闭 output 的业务结果 | 第一个 object 在 manager destroy 后 `set_mode(off)` | 收到 `mode(off)`；fixture 从真实 production `WOutput` 读取 `enabled=false`，同时读取 `active=true`、仍在 layout 中、desktop output 数量不变，且 `isLit()=false` | E |
| 恢复 output 的业务结果 | 对同一 object 调用 `set_mode(on)` | 收到 `mode(on)`；同一 production `WOutput` 读取 `enabled=true`，`active` 与 layout 成员关系不变；等待后 `isLit()=true` | E |
| 黑屏唤醒输入只唤醒 | 创建 mapped `xdg_toplevel` 并 warp 聚焦，再 `set_mode(off)`；output 关闭时同步注入两次指针 press/release | 第一次点击提交 enable，`enabled=true`、`active=true`，但首帧尚未提交时 `isLit()=false`；后续 roundtrip 后客户端收不到任何 button 事件（唤醒点击与点亮前点击都被消费） | E |
| 首帧后点亮 | 事件驱动等待 `isLit()` | 等待后 `enabled=true`、`active=true`、`isLit()=true`，且之前被消费的点击没有迟到事件 | E |
| 点亮后输入正常 | 再次注入一次指针 press/release | `isLit()` 保持 true；客户端收到 `button(0x110, pressed)` 与 `button(0x110, released)` | E |
| power object 生命周期 | destroy power object 与 `wl_output` | 正常释放，无 use-after-free 或 protocol error | P |
| 非法 mode | 独立连接中发送 `set_mode(2)` | display 因 `zwlr_output_power_v1.error.invalid_mode` 断开 | P |

## 生产结果

wlroots 原生实现 `wlr_output_power_manager_v1`；waylib 当前没有 wrapper。`WaylandServer::init()` 直接创建
native manager，并通过 `OutputManager::setOutputPowerManager()` 把 `set_mode` signal 接到
`OutputManager::setPowerMode()`。manager 由 wlroots 在 `wl_display` 销毁时释放，treeland 只保留
listener pointer，不手动销毁 native manager。

`OutputManager::setPowerMode()` 把 OFF/ON 转成 `Output::setPoweredOn()`：只提交 native `enabled`，
不经过 `activate()`/`deactivate()`，因此 `Output::isActive()`、layout 成员关系、output group 与已发布的
配置都不变——DPMS 是电源操作，不是拓扑操作，也不再需要 `m_powerOffOutputs` 之类的堆外记账。
wlroots 在 output enabled commit 后向 control 发送 `mode`；fixture 再从同一个 production `WOutput`
读取 `isEnabled()`/`isActive()`/layout 成员关系，不以 client event 缓存代替业务结果。

`CompositorInputFilter::beforeDisposeEvent()` 在输入事件进入桌面之前先调用
`OutputManager::wakePoweredOffOutputs()`（返回是否确实唤醒了任一 output），再判断事件
目标 output 是否已点亮：指针类事件按 cursor 所在 output 判定，键盘事件按键盘焦点 surface
所属 output 判定，无法确定目标时回退到 `OutputManager::hasLitOutput()`。目标未点亮时事件
被消费（返回 true），不再分发给客户端或桌面；Ctrl+Alt+Fn 恢复快捷键与 key-release 的
filtered-key 清理在消费之前执行。被消费的 key/button/touch press 会记录到匹配 release
为止，期间即使屏幕点亮，其 auto-repeat 与 release 也继续被消费，避免客户端收到不配对事件。

`Output::isLit()` 的判定为 `isEnabled()` 且自最近一次 enabled 状态提交后成功提交过一帧：
- 构造函数连接 `WOutput::bufferCommitted` 与 `WOutput::enabledChanged`，并以 native
  `WOutput` 上的 `_FrameCommitted` 属性初始化帧状态；
- 每次 enabled 标志提交都重置帧计数与该属性（wlroots 在 enable commit 时自动附加空 buffer
  也会触发 `bufferCommitted`，不能算作已点亮的一帧）；
- 之后真正的渲染帧提交才使 `isLit()` 变为 true 并写回 `_FrameCommitted`；帧提交后断开
  `bufferCommitted` 连接，下次 enabled 状态变化时再重新连接；该属性使 Output wrapper 在
  native 仍显示帧的情况下重建时保留已点亮状态。
- `Output::setPoweredOn(true)` 成功 enable 后调用 `scheduleFrame()`，确保 wlroots 在 enable
  commit 后仍渲染首帧，从而重新进入 `isLit()`。

`wakePoweredOffOutputs()` 只对 `isActive() && !isEnabled()` 的 output 调用
`Output::setPoweredOn(true)`，保持 active/layout 语义不变；并移除了对 `current_mode` 的依赖，
使 custom mode 输出（如 headless）也能被唤醒。

### E 级覆盖流程

1. CI 使用 `WLR_BACKENDS=headless;WLR_RENDERER=pixman` 创建真实 headless `wlr_output`；无需物理
   显示器、GPU 或系统 display manager；
2. client 获取唯一 output 的 power control，确认 wlroots 发送的初始 `mode(on)`；
3. client 销毁 manager 但保留该 control，发送 `set_mode(off)`；native manager signal 进入
   `WaylandServer::onSetOutputPowerMode()`，对真实 output commit disabled state；
4. client 同时断言 `mode(off)`，fixture 读取 production `WOutput::isEnabled()==false`，并读取
   `isActive()==true`、output 仍在 layout 中、desktop output 数量不变，证明关屏没有把输出踢出桌面；
5. 同一 control 发送 `set_mode(on)`，以 `mode(on)`、`WOutput::isEnabled()==true` 及不变的
   `isActive()`/layout 成员关系验证恢复；等待 headless output 提交首帧并确认 `isLit()`；
6. 创建 mapped `xdg_toplevel`，warp 指针使其获得 `wl_pointer.enter`；
7. 经协议再次 `set_mode(off)` 关屏，确认 `enabled=false`、`active=true`、`lit=false`；
8. 通过 `invoke_on_server_thread()` 在合成器线程同步注入两次 press/release：第一次触发
   唤醒 commit，第二次发生在首帧提交之前；断言 `enabled=true`、`active=true`、`lit=false`，
   roundtrip 后客户端 button 事件计数为 0；
9. 等待 `WOutput::bufferCommitted` 驱动的 `isLit()=true`，再次确认没有迟到 button 事件；
10. 点亮后再注入一次点击，客户端收到 press 与 release。

步骤 4、5、7、8、9、10 的状态由 production output 与真实客户端事件提供，不调用 fixture setter，
因此为 E 级。

## 已知边界 / 下一项结果

- headless backend 能证明 enable state commit，但不能证明物理面板实际进入 DPMS/省电状态；该结论需
  DRM/KMS runner、可观测 connector power state 或外部功耗/屏幕 readback 证据。headless backend 的
  enable commit 由 wlroots 自动附加空 buffer，且首帧由帧定时器异步渲染；本测试正是利用该时间窗口
  覆盖“唤醒后、首帧前”的输入消费，真实 DRM/KMS 面板的实际点亮时序仍需硬件环境验证。
- 未覆盖键盘事件与多 output 混合场景（部分点亮、部分关闭）；生产代码已按事件目标 output
  判定点亮状态并跟踪跨首帧的 press/release，但未单独构造多屏 fixture。
- 未构造 output 销毁导致现有 control 收到 `failed`；需要可控 hotplug/output remove fixture。
- 没有生产 trusted-client/authorization hook；任何可连接 client 均可取得 control。测试只记录 native
  wlroots 的排他约束，不将其误报为授权策略。
