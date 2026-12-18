# 协议测试规范

本目录记录 `tests/protocols/` 下每个协议测试的可观察契约。XML 规定
Wayland 线上请求与事件；本文档规定发出请求后，测试必须观察到的合成器结果。

## 如何阅读

每份规范都说明 fixture、生产结果、覆盖等级和已知边界：

- `P`：协议/资源级；验证请求、事件和协议错误。
- `I`：生产集成级；验证生产模块的状态、回调或生命周期。
- `E`：端到端业务级；验证真实生产对象产生了业务结果。
- `V`：渲染/像素级；在 `E` 基础上读取渲染结果或像素。

仅创建资源或由测试手工发出事件，不构成端到端验证。`E` 至少需要生产图中的
真实对象，例如 mapped `SurfaceWrapper`、已聚焦 `WSeat` 或 wlroots idle 状态；
`V` 还必须观察渲染或像素。

下表描述测试已实现的断言，而不是缓存的 CI 结果。某一提交是否满足规范，仍以
该提交上的本地或 CI 测试执行结果为准；新测试在其文档中会明确标出尚待执行。

## 当前协议索引

| 协议 | 覆盖等级 | 主要生产结果 |
| --- | --- | --- |
| [Session 窗口隔离](session-isolation/README.md) | E（新增，待执行） | pointer-gestures 每连接单 global（新增待执行）、两个真实 Session 的窗口模型、工作区、三种 foreign-toplevel 枚举、跨 Session 预览及 LayerShell 逻辑输出/专属区域、最小化模型隔离及共享系统缩放（A/B=1.5，切换不恢复）、三个 output head 的身份和账户往返切换稳定性、四个捕获协议 registry 实例隔离（待执行）、xdg-foreign 单 global 接口对象（待执行）、shell 协议实例及 appearance 请求/事件隔离；快捷键后台即时绑定、upsert/解绑及切换保留；同 appId 闪屏关闭及各用户历史尺寸隔离、后台子 socket 窗口激活恢复及协议 socket 归属（待执行），以及停用 Session 全 surface 隐藏/禁用/NonLive（新增待执行）；同账户换 ID 重登、延迟清理旧 Session 后的桌面激活与 registry 隔离 |
| [Session 协议销毁](session-protocol-lifecycle/README.md) | E（新增，待编译、待执行） | 八个原生销毁信号、两个无 destroy 信号的 capture manager global 清理、重复 detach、Session 接口移除、真实客户端连接关闭及其他 Session 连接保留、同账户重建；新增额外共享引用下同步 shutdown、mapped 窗口和子 socket 断连、重复 shutdown 断言（待编译执行） |
| [用户 socket 生命周期](session-isolation/README.md#用户-socket-生命周期) | E（新增，待执行） | 真实 D-Bus 注册、重复注册保留连接、原 owner 注销保留替换连接、当前 owner 注销释放监听器、用户 socket 启停跟随 Session 且不受当前显示用户影响、Session 注销断开该会话的用户 socket 和后代 socket 连接 |
| [测试框架架构](framework/README.md) | 基础设施 | runner、fixture、C client、生产状态桥接与 E/V 断言边界 |
| [app-id-resolver-v2](treeland-app-id-resolver-v2/README.md) | I / E | resolver pidfd 应答；返回 app-id 转换真实 splash wrapper 为 xdg window |
| [capture-unstable-v1](treeland-capture-unstable-v1/README.md) | E / V / P | 真实窗口选择、frame copy 与目标 buffer 像素；无 source 错误 |
| [compositor-action-v1](treeland-compositor-action-v1/README.md) | E / P | trigger 路由到真实 Workspace 切换与 show-desktop 状态；zoom/未知动作被忽略不断连 |
| [active-notify-unstable-v1](treeland-active-notify-unstable-v1/README.md) | P | notifier 创建/重建与无输入不发事件边界 |
| [activation-token-unstable-v1](treeland-activation-token-unstable-v1/README.md) | E / P | 两次 `request_token` 各铸一个非空且互不相同的 token，第一个 token 经 `xdg_activation_v1.activate()` 处置为 `Active`；跨 Session：两 Session 各自 bind 各自的 manager、A 铸的 token 在 B 处置为 `Invalid` |
| [dde-shell-v2](treeland-dde-shell-v2/README.md) | E / P / I | v2 元数据、placement hint、skip 位域、重复创建报错；接口版本 2 的 role 初始与变化通知、always_on_top 真实层级、用户置顶/取消置顶双向同步、Overlay 子窗口层级及旧版本兼容；定位与 skip 的 wrapper 集成仍待补 |
| [ddm-v1](treeland-ddm-v1/README.md) | I | 客户端连接生命周期 |
| [foreign-toplevel-manager-v3](treeland-foreign-toplevel-manager-v3/README.md) | E | 真实 toplevel、dock preview、窗口状态（含最小化与布局正交）、激活/焦点与 icon rectangle |
| [input-manager-unstable-v1](treeland-input-manager-unstable-v1/README.md) | I / E（可选） | 默认空设备 manager 生命周期；uinput 驱动真实 libinput capability 热插拔 |
| [keyboard-state-notify-unstable-v1](treeland-keyboard-state-notify-unstable-v1/README.md) | P | watcher 配置与空键盘/空 modifier 边界 |
| [output-manager-v2](treeland-output-manager-v2/README.md) | I / P | uuid 寻址的 primary-output 与 picture-control 创建/提交/失效链路，含退出 copy mode 后提交 picture control 重新下发初始值 |
| [region-watch-unstable-v1](treeland-region-watch-unstable-v1/README.md) | E / P | 输出边缘区域的全局坐标注册；真实 toplevel 映射/关闭驱动的 enter/leave；输出重绑、output_removed 与惰性语义 |
| [appearance-unstable-v1](treeland-appearance-unstable-v1/README.md) | I / P | 初始 `color_scheme` 与 manager setter 触发的 client 广播 | 其余外观字段、无效值和 DConfig 配置替换 |
| [decoration-unstable-v1](treeland-decoration-unstable-v1/README.md) | E | 圆角回读、DConfig 优先控制圆角/阴影/描边、最大化时 SSD 标题栏 configure | 阴影和描边参数渲染、协议错误路径 |
| [remote-subsurface-unstable-v1](treeland-remote-subsurface-unstable-v1/README.md) | E / P | token 导出、真实 Remote `WSubsurface` 的父子关系、位置与层级、输入上下文查找父窗口、`parent_rejected` / `invalid_sibling` | 跨 client、循环 parent、映射生命周期与 sibling 间排序 |
| [prelaunch-splash-v2](treeland-prelaunch-splash-v2/README.md) | I / E | splash 请求/关闭信号；生产 splash wrapper 创建、加入 workspace 与销毁 |
| [prelaunch splash 桌面集成](treeland-prelaunch-splash-desktop-v2/README.md) | E / V | splash wrapper 创建/销毁；AM 图标在 splash item 与客户端 `wl_buffer` 都销毁后仍由 wrapper 持有；dock preview 标题行图标 item 的 buffer 指针、尺寸与纹理像素；无图标窗口与悬停切换不产生 `WBufferItem` / QML 警告 |
| [screensaver-v2](treeland-screensaver-v2/README.md) | E / P | 真实 ext-idle 抑制生命周期 |
| [shortcut-manager-v3](treeland-shortcut-manager-v3/README.md) | E / P | 聚焦窗口捕获与快捷键激活 |
| [output-group-manager-v1](treeland-output-group-manager-v1/README.md) | P / E | 输出分组创建/镜像/解散；set_source 与 add/remove_output 的 uuid 校验 |
| [wallpaper-color-v1](treeland-wallpaper-color-v1/README.md) | I | 订阅、去重与颜色通知 |
| [wallpaper-manager-unstable-v1](treeland-wallpaper-manager-unstable-v1/README.md) | I / P | 真实输出上的壁纸资源生命周期 |
| [wallpaper-shell-unstable-v1](treeland-wallpaper-shell-unstable-v1/README.md) | I / P | wallpaper shell 与 notifier 生命周期 |
| [wallpaper desktop 联合路径](treeland-wallpaper-desktop-v1/README.md) | P / E | manager 配置、shell surface 与真实 output 的关联 |
| [treeland-xwindow-control-unstable-v1](treeland-xwindow-control-unstable-v1/README.md) | P | 仅 `DISABLE_XWAYLAND=OFF` 注册；`set_xwindow_position_relative` 失败回调；成功路径需 Xwayland，当前环境未覆盖 |
| [wine-window-management-unstable-v1](treeland-wine-window-management-unstable-v1/README.md) | P / E | 真实 wrapper 的位置与置顶层同步 |
| [wine-window-state-unstable-v1](treeland-wine-window-state-unstable-v1/README.md) | P / E | 真实 wrapper 的最小化、attention 与可见性同步 |
| [window-transition-unstable-v1](treeland-window-transition-unstable-v1/README.md) | P / I / E | transition rect 进入生产 pending 集合、同 token 覆盖发一次 `closed`、旧 rect 析构不误删新 rect、销毁回收；map 前激活把**未 map** 的目标 arm 成 40×40 带 source surface（同 token 消费、他 token 不受影响），并跟随几何更新、0×0 禁用/重启用、source 清空/重设；激活迟到与无 originating surface 各发一次 `closed`；`invalid_geometry` / `invalid_surface` 协议错误 |
| [workspace owns-output](treeland-workspace-owns-output/README.md) | E | 双 output 下真实 wrapper 的 `ownsOutput()` 选择：完全落屏跟随所在输出、对半保持当前、多数跟随面积更大的输出、移出后仍有启用输出 |
| [drm (`wl_drm`)](drm/README.md) | P / V（GPU 条件） | wlroots native global、GBM DMA-BUF 与真实纹理 readback |
| [input-method-unstable-v2](input-method-unstable-v2/README.md) | P / E | focused text-input 与 input method 的生产状态和编辑回传；输入法重启后只激活一次；同一 surface 上两个 text input 各激活一次 |
| [virtual-keyboard-unstable-v1](virtual-keyboard-unstable-v1/README.md) | P / E | 有效 keymap 的真实 seat 与 shortcut 链路 |
| [wlr-data-control-unstable-v1](wlr-data-control-unstable-v1/README.md) | P / E | 两个真实 client 间的 seat selection、offer 与 pipe 传输 |
| [wlr-export-dmabuf-unstable-v1](wlr-export-dmabuf-unstable-v1/README.md) | P / V（GPU 条件） | pixman temporary-cancel；GPU DMA-BUF export/readback |
| [wlr-foreign-toplevel-management-unstable-v1](wlr-foreign-toplevel-management-unstable-v1/README.md) | P / E | 标准 foreign manager 的 toplevel 枚举、状态与焦点 |
| [wlr-gamma-control-unstable-v1](wlr-gamma-control-unstable-v1/README.md) | P / I（DRM 条件） | headless failed 边界及可选 hardware LUT 路径 |
| [wlr-layer-shell-unstable-v1](wlr-layer-shell-unstable-v1/README.md) | P / E | layer surface 的状态、container、焦点、独占区扩大对拖拽窗口及 v5 `exclusive_edge` 的影响；`get_popup` 嵌套子菜单的 `xdg_positioner` 约束翻转与 `reposition`；output 移除时的迁移/closed、主屏清空、所有权清理与重新接入 |
| [wlr-output-management-unstable-v1](wlr-output-management-unstable-v1/README.md) | P / E | 真实 output configuration、位置、transform、scale |
| [wlr-output-power-management-unstable-v1](wlr-output-power-management-unstable-v1/README.md) | P / E | output enable/disable 的生产状态回读 |
| [wlr-virtual-pointer-unstable-v1](wlr-virtual-pointer-unstable-v1/README.md) | 接入完成；client 待补 | native virtual pointer 的生产 seat 接入 |

### 标准 wayland-protocols（1.49）由 Treeland 提供的协议

核心 Wayland 剪贴板与拖放协议另见 [wayland-data-device](wayland-data-device/README.md)：
真实 selection pipe 传输、同客户端焦点切换期间的 offer 有效性、跨客户端切换及
source 替换/销毁后的旧 offer 失效，以及 grabbed `xdg_popup` 内拖放释放后的焦点保持、指针重入与 popup grab 恢复（E）。

以下 25 个测试覆盖 Treeland 在运行时通过 wlroots 实际提供的标准 wayland-protocols（wayland-protocols 1.49.0-1）。
xdg-shell 由共享 xdg-toplevel 夹具覆盖（多个 toplevel 测试复用）。input-method-v2 不在 wayland-protocols 包内，故排除。

| 协议 | 覆盖等级 | 主要生产结果 |
| --- | --- | --- |
| [wayland-alpha-modifier-v1](wayland-alpha-modifier-v1/README.md) | E | 映射 toplevel + `set_multiplier`，回读真实 `wlr_alpha_modifier_surface_v1_state::multiplier` 与 `effectWindowTransparency` 驱动的 `SurfaceContent` 透明度 |
| [ext-background-effect-v1](ext-background-effect-v1/README.md) | E / P | bind 下发 blur 能力位；`set_blur_region` 双缓冲流转（set/保持/NULL/重启用/destroy）及 `effectBackground` 开关回读真实 `SurfaceWrapper::blur()`；重复关联触发 `background_effect_exists` |
| [wayland-cursor-shape-v1](wayland-cursor-shape-v1/README.md) | E | 真实 `wl_pointer` 上 `set_shape`，回读真实 `wlr_cursor_shape_manager_v1::events.request_set_shape` 捕获的 shape 值与请求一致 |
| [wayland-ext-data-control-v1](wayland-ext-data-control-v1/README.md) | E | 创建 offer 并 `set_selection` 后回读真实 `wlr_seat::selection_source` 非空 |
| [wayland-ext-foreign-toplevel-list-v1](wayland-ext-foreign-toplevel-list-v1/README.md) | E | 映射 toplevel 后回读真实 `wlr_ext_foreign_toplevel_list_v1::toplevels` 列表非空 |
| [wayland-ext-idle-notify-v1](wayland-ext-idle-notify-v1/README.md) | E | 跨协议验证：创建 idle inhibitor 后 `idled` 不触发，销毁 inhibitor 后 `idled` 触发，证明生产 `wlr_idle_notifier_v1` inhibited 状态被修改 |
| [wayland-ext-image-copy-capture-v1](wayland-ext-image-copy-capture-v1/README.md) | P | 绑定两个 manager，并从真实 headless `wl_output` 创建、销毁非空 capture source |
| [wayland-ext-session-lock-v1](wayland-ext-session-lock-v1/README.md) | E | `lock`→`locked` 后回读真实 `WSessionLock::isLocked()` 为 true；提交 lock surface buffer 后回读生产 wrapper，断言其尺寸 == `Output::geometry()`（全屏，而非去掉 exclusive zone 的工作区）、位置 == 输出原点 |
| [wayland-fractional-scale-v1](wayland-fractional-scale-v1/README.md) | E | 回读真实 `WOutput::scale()`，断言 `preferred_scale` == round(scale×120) |
| [wayland-idle-inhibit-unstable-v1](wayland-idle-inhibit-unstable-v1/README.md) | E | 回读真实 `wlr_idle_inhibitor_v1` 已关联 mapped `WSurface`，销毁后确认 resource 已移除 |
| [wayland-keyboard-shortcuts-inhibit-unstable-v1](wayland-keyboard-shortcuts-inhibit-unstable-v1/README.md) | I / P | mapped toplevel 获取 seat focus 后，inhibitor 收到 `active` | `inactive`、真实快捷键分发和失焦 policy |
| [wayland-pointer-constraints-unstable-v1](wayland-pointer-constraints-unstable-v1/README.md) | E | 真实 `wl_pointer` 上创建 locked 约束，回读真实 `wlr_pointer_constraint_v1::type` == Locked |
| [wayland-pointer-gestures-unstable-v1](wayland-pointer-gestures-unstable-v1/README.md) | E | 真实 `wl_pointer` 上创建 swipe/pinch 手势资源，回读真实 `wlr_pointer_gestures_v1::swipes`/`pinches` 列表非空 |
| [wayland-primary-selection-unstable-v1](wayland-primary-selection-unstable-v1/README.md) | E | 创建 source 并 `set_selection` 后回读真实 `wlr_seat::primary_selection_source` 非空 |
| [wayland-relative-pointer-unstable-v1](wayland-relative-pointer-unstable-v1/README.md) | E | 真实 `wl_pointer` 上创建 relative-pointer，回读真实 `wlr_relative_pointer_manager_v1::relative_pointers` 列表非空 |
| [wayland-security-context-v1](wayland-security-context-v1/README.md) | E | commit 后回读真实 `wlr_security_context_manager_v1::events.commit` 捕获的 app_id 与请求一致；第二连接经套接字建立 |
| [wayland-single-pixel-buffer-v1](wayland-single-pixel-buffer-v1/README.md) | E | 映射 toplevel + 单像素缓冲，回读真实 `wlr_surface::current.buffer_width/height` == 1×1 |
| [wayland-text-input-unstable-v1](wayland-text-input-unstable-v1/README.md) | E | 创建 text_input v1 + `activate`，回读真实 `WTextInputV1::activate` 信号被触发；fake input method commit 后断言空 preedit 被转发、丢焦点只发 `leave` |
| [wayland-text-input-unstable-v3](wayland-text-input-unstable-v3/README.md) | E | 创建 text_input v3 + enable/commit，回读真实 `wlr_text_input_v3::current_enabled` == true；fake input method 流程断言空 preedit/done 早于 `leave`、已 disable 时不发状态更新；文本框先于输入法 enable 时输入法上线补发 `activate`，输入法重启后重新激活，丢焦点后不激活 |
| [wayland-viewporter](wayland-viewporter/README.md) | E | 映射 toplevel + `set_destination(320,240)`，回读真实 `wlr_surface::current.viewport` dst 状态 |
| [wayland-xdg-activation-v1](wayland-xdg-activation-v1/README.md) | E | `get_activation_token` + `activate`，回读真实 `ActivationManagerInterfaceV1::activateRequested` 信号的 disposition == Attention |
| [wayland-xdg-decoration-unstable-v1](wayland-xdg-decoration-unstable-v1/README.md) | E | 映射 toplevel + `set_mode`，回读 Client / Server；软件后端 SSD 的有效圆角为 0、客户区无圆角 input mask；切换 full proxy 不禁止请求的缩略图圆角，代理继承标题栏配置且仅在实际半径变化时通知 |
| [wayland-xdg-dialog-v1](wayland-xdg-dialog-v1/README.md) | E | 回读真实 `SurfaceWrapper::modal()` 在 `set_modal` 后由 false 翻转为 true |
| [wayland-xdg-foreign-unstable-v2](wayland-xdg-foreign-unstable-v2/README.md) | E | 两个 mapped toplevel，`export_toplevel` + `import_toplevel` + `set_parent_of`，回读真实 `WXdgToplevelSurface::parentXdgSurface()` 非空 |
| [wayland-xdg-output-unstable-v1](wayland-xdg-output-unstable-v1/README.md) | E | 客户端 `logical_position`/`logical_size` 事件与回读的真实 `WOutput::position()`/`effectiveSize()` 逐字段一致 |
| [wayland-xdg-toplevel-tag-v1](wayland-xdg-toplevel-tag-v1/README.md) | E | 回读真实 `WXdgToplevelSurface::tag()` 等于客户端设置值 |

## XML request / event / 业务链路盘点

本节是对当前工作树的源码审计，不是某一次 CTest 的通过率。审计读取已安装的
`/usr/share/treeland-protocols/treeland-*.xml`，并只把测试客户端中实际调用的生成
request stub 算作 request 覆盖；生成的 client-protocol 文件本身不计入。`destroy` 也单列，
因为它证明资源生命周期，却通常不承载主要业务语义。

- **已注册并有测试目录的 23 个当前协议**：XML 共 163 条 request，其中测试客户端直接
  调用了 **110 条（67.5%）**。
- 其中 50 条是 `destroy` 生命周期 request，被直接调用的有 47 条；去掉后剩余 113 条工厂、
  配置和业务 request 中有 **63 条（55.8%）** 被直接调用（63 + 47 = 110，113 + 50 = 163）。
- 23 个协议中 **18 个（78.3%）** 至少有一条 E 级生产业务链路；其余 5 个仍停留在 I/P 层，
  具体缺口见下表“主要未覆盖 request / event / 业务结果”列。
- 当前 XML 共有 96 条 server event。这里**不发布“事件百分比”**：listener 中出现一个
  callback、或 fixture 手工发出一次 event，都不能证明事件负载或其业务来源被断言。下表只
  列出已实际断言的关键 event，并明确列出尚未逐项验证的 event。

| 协议 | request（已调用 / XML） | 已断言的 event 或生产结果 | 主要未覆盖 request / event / 业务结果 |
| --- | --- | --- | --- |
| app-id-resolver-v1 | 4 / 4 | `identify_request` 的 id、真实 pidfd；`respond` 转换同一 splash wrapper 并写入 app-id | resolver 断开 fallback、sandbox 后续策略、XWayland |
| capture-unstable-v1 | 8 / 11 | `source_ready/failed`、`buffer/buffer_done/ready/failed`；64×64 红色像素读回 | session 的 `start/frame_done`，及 `frame/object/ready/cancel` 持久流；OUTPUT/REGION、cursor、mask |
| active-notify-unstable-v1 | 2 / 2 | notifier 创建/重建；无真实输入不伪造事件 | 真实输入驱动的 activity/drag 事件（uinput）、null seat 错误、多 notifier/seat、与 v1 并行双发 |
| activation-token-unstable-v1 | 3 / 3 | 两次 `request_token` 拿到两个独立非空 `token`，第一个经 `xdg_activation_v1.activate` 处置为 Active（回读生产 `activateRequested`）；跨 Session 的两条断言（另一用户可 bind、token 不跨 Session 解析） | token 过期；appid 认证与 singleton 恢复后的 `not_privileged` / `binding_rejected` 拒绝路径（见实现 TODO） |
| appearance-unstable-v1 + appearance-manager-unstable-v1 | 3 / 13 | bind 初始 `color_scheme`；manager `set_color_scheme` 广播 Dark | 其余外观字段、无效值、DConfig 配置替换 |
| ddm-v1 | 0 / 7 | 无未请求 VT event；生产连接生命周期 | 所有会话/渲染控制 request 与 `switch_to_vt/acquire_vt` 的实际系统流程 |
| decoration-unstable-v1 | 7 / 7 | 圆角、阴影和描边请求受 DConfig 开关控制；SSD 标题栏影响最大化 configure | 阴影和描边参数渲染、协议错误路径 |
| foreign-toplevel-manager-v3 | 16 / 16 | `toplevel/identifier/closed`；真实最小化、最大化、全屏、焦点与 icon rectangle；最小化与布局状态正交（含取消布局后不卡在最小化）；布局状态请求在几何动画进行中的重定向与取消（最大化中还原、取消全屏后最大化） | `pid/title/app_id/output_enter/output_leave/state/done/parent` payload；指定 `wl_output` 的 fullscreen hint、preview 像素；`Tiling` 组合 |
| input-manager-unstable-v1 | 1 / 22 | 默认测试仅证明空设备 manager 可绑定；uinput target 断言 Keyboard capability 热插拔 | settings/apply、真实 mouse/touchpad 配置生效、无设备 failed；uinput E 层需显式启用并实际执行 |
| keyboard-state-notify-unstable-v1 | 6 / 6 | watcher 配置、`apply` 的空键盘/空 modifier 边界 | `current_state/state_changed`、多 watcher、初始 locked、seat 销毁、重复 apply 与物理键盘对照 |
| output-manager-v2 | 7 / 7 | `primary_output` 初值与 uuid 确认、`primary_output_failed(invalid_output)` 非致命；picture-control 初始 `brightness`/`color_temperature`、`result`（success/invalid_output）与失效后 inert、越界色温致命协议错误、退出 copy mode 后重新下发初始亮度/色温且 commit 返回 `success` | `set_color_temperature/set_brightness` 成功路径及 brightness/color_temperature 事件回读、`invalid_brightness`、`unsupported`、真实像素变化、uuid 热插拔跟随 |
| region-watch-unstable-v1 | 4 / 4 | `set_region` 后的强制评估；真实 toplevel 映射/关闭驱动的 `enter/leave`；输出重绑、`output_removed` 与惰性语义 | `invalid_anchor/invalid_size` 致命错误路径、输出 scale/mode 变化后的重新注册、多 watcher |
| remote-subsurface-unstable-v1 | 8 / 8 | token；真实 Remote `WSubsurface` 的父子关系、位置、Below 层级、输入上下文查找父窗口；`parent_rejected` / `invalid_sibling` | 跨 client、循环 parent、映射生命周期、sibling 间排序 |
| prelaunch-splash-v2 | 3 / 3 | 创建、关闭；真实 splash wrapper 加入/离开 workspace | splash QML 最终可见性、纹理和像素 |
| screensaver-v1 | 2 / 3 | 真实 ext-idle 被 inhibit/uninhibit 改变 | 显式 `destroy` request、实际锁屏 UI |
| shortcut-manager-v3 | 6 / 9 | `bind_failure`、`captured`、`activated`；真实 virtual keyboard 输入链 | swipe、hold、`unbind` 的业务分支；物理键盘 |
| output-group-manager-v1 | 25 / 25 | 分组创建/镜像/解散、`set_source`/`add_output`/`remove_output` 的 uuid 与占用校验、promotion 生命周期 | 跨进程持久化、真实显示器内容一致性 |
| wallpaper-color-v1 | 3 / 3 | `output_color` 订阅与去重 | 真实壁纸分析来源、壁纸应用后的 output 色彩变化 |
| wallpaper-manager-unstable-v1 | 4 / 5 | `failed/changed`；`set_image_source` 与 wallpaper shell/output 关联 | `set_video_source`、实际映射/QML 接入、媒体解码失败、最终 output 像素 |
| wallpaper-shell-unstable-v1 | 5 / 6 | notifier add/remove、play/pause/slow-down；wallpaper shell 资源生命周期 | `ready` 的实际 owner 映射路径、`position/set_playback_rate` event payload、媒体播放和最终 output 像素 |
| layer-shell-extension-unstable-v1 | 4 / 4 | `begin_resize` 的 `resize_rejected(bad_serial)` | 成功 resize、clamp、`resizing` 生命周期 |
| wine-window-management-unstable-v1 | 5 / 5 | `window_id/configure_position/configure_stacking`；真实 QQuickItem 位置/Z 值 | bottom/insert-after、多窗口 sibling、无效 sibling、重复 bind、越界坐标 |
| wine-window-state-unstable-v1 | 6 / 7 | `state_changed`；真实最小化、attention 与可见性 | `activate/activate_denied`、重复 bind、toplevel 销毁后的 inert 状态 |
| window-transition-unstable-v1 | 5 / 5 | `get_window_transition_rect` 进入生产 pending 集合；同 token 覆盖发一次 `closed`，旧 rect 析构不误删当前 rect；销毁后集合移除；map 前激活把未 map 的目标 arm 成 40×40 带 source surface（同 token 消费、他 token 不受影响），并跟随几何更新、0×0 禁用/重启用、source 清空/重设；激活迟到与无 originating surface 各发一次 `closed`；`invalid_geometry` / `invalid_surface` 协议错误 | 目标销毁触发的 `closed`、60 s sweep、跨 client 的 `invalid_surface`、rect 全局位置、source surface 身份 |

### 未纳入上述覆盖率的 XML

以下 4 个 XML 仍由协议包提供，但当前没有对应的已注册生产测试 target，故不混入覆盖率
分母，也不能被视为“已覆盖”：

| XML | request / event | 当前状态与缺口 |
| --- | --- | --- |
| `treeland-prelaunch-splash-v1` | 2 / 0 | 已由 v2 取代；未验证 v1 compatibility global 或迁移策略 |
| `treeland-shortcut-manager-v1` | 3 / 1 | 已由 v2 取代；未验证 v1 compatibility global、`shortcut` event |
| `treeland-dde-shell-v1` | 27 / 7 | 已在 `deprecated/`，实现删除时协议一并移除，测试已删除（删除前 26 / 27 request）。删除到实现移除之间，锁屏 mode 切换、multitask `toggle`、checker/active 资源仍由生产提供但零协议测试；v2 XML 没有对应 request，不能由 `treeland-dde-shell-v2` 接替 |
| `treeland-personalization-manager-v1` | 37 / 12 | 已在 `deprecated/`，实现删除时协议一并移除，测试已删除（删除前 37 / 37 request，含 manager `destroy` 的 `since=2` 兼容性边界）。cursor/font/appearance 的生产回读自此无协议测试 |

### 标准 wayland-protocols 覆盖

以下 25 个标准 wayland-protocols（wayland-protocols 1.49.0-1）测试中，23 个已升至 **E 级**，
1 个为 **I / P 级**，仅 1 个仍为 **P 级**：keyboard-shortcuts-inhibit 验证生产 seat
focus 到 `active` event 的链路；`ext-image-copy-capture-v1` 已验证 output-to-source，
但 headless 下创建捕获会话可能死锁（issue #1407）。

**E 级测试（23 个）**——验证真实生产对象状态：

| 协议 | E 级回读的生产对象 |
| --- | --- |
| `alpha-modifier-v1` | `wlr_alpha_modifier_surface_v1_state::multiplier` |
| `ext-background-effect-v1` | `SurfaceWrapper::blur()` 随客户端 region 非空而启用（含双缓冲保持/NULL 移除/destroy 清除） |
| `cursor-shape-v1` | `wlr_cursor_shape_manager_v1::events.request_set_shape` 捕获的 shape |
| `ext-data-control-v1` | `wlr_seat::selection_source` 非空 |
| `ext-foreign-toplevel-list-v1` | `wlr_ext_foreign_toplevel_list_v1::toplevels` 列表非空 |
| `ext-idle-notify-v1` | 跨协议：inhibitor 创建/销毁后 `idled` 行为变化证明 `wlr_idle_notifier_v1` inhibited 状态被修改 |
| `ext-session-lock-v1` | `WSessionLock::isLocked()` 为 true；锁屏 wrapper 尺寸 == `Output::geometry()` |
| `fractional-scale-v1` | `WOutput::scale()` 与 `preferred_scale` 一致 |
| `idle-inhibit-unstable-v1` | `wlr_idle_inhibitor_v1` 关联 mapped `WSurface`，销毁后 resource 移除 |
| `pointer-constraints-unstable-v1` | `wlr_pointer_constraint_v1::type` == Locked |
| `pointer-gestures-unstable-v1` | `wlr_pointer_gestures_v1::swipes`/`pinches` 列表非空 |
| `primary-selection-unstable-v1` | `wlr_seat::primary_selection_source` 非空 |
| `relative-pointer-unstable-v1` | `wlr_relative_pointer_manager_v1::relative_pointers` 列表非空 |
| `security-context-v1` | `wlr_security_context_manager_v1::events.commit` 捕获的 app_id |
| `single-pixel-buffer-v1` | `wlr_surface::current.buffer_width/height` == 1×1 |
| `text-input-unstable-v1` | `WTextInputV1::activate` 信号被触发；空 preedit 被转发；丢焦点只发 `leave` |
| `text-input-unstable-v3` | `wlr_text_input_v3::current_enabled` == true；空 preedit/done 早于 `leave`；已 disable 时不发 preedit；输入法晚于文本框上线补发 `activate`，输入法重启后重新激活，键盘焦点已在其他客户端时不激活 |
| `viewporter` | `wlr_surface::current.viewport` dst 状态 |
| `xdg-activation-v1` | `ActivationManagerInterfaceV1::activateRequested` 的 disposition == Attention |
| `xdg-decoration-unstable-v1` | `WXdgDecorationManager::modeBySurface` 返回 Client / Server；软件后端真实 `SurfaceWrapper::frameGeometry().radius()` 为 0、客户区无圆角 input mask；真实代理的 fullProxy 切换保留圆角开关、标题栏配置与半径通知去重 |
| `xdg-dialog-v1` | `SurfaceWrapper::modal()` 由 false 翻转为 true |
| `xdg-foreign-unstable-v2` | `WXdgToplevelSurface::parentXdgSurface()` 非空 |
| `xdg-output-unstable-v1` | `WOutput::position()`/`effectiveSize()` 与客户端事件一致 |
| `xdg-toplevel-tag-v1` | `WXdgToplevelSurface::tag()` 等于客户端设置值 |

**P 级测试（1 个）**——验证全局存在、资源创建与事件/错误：
`ext-image-copy-capture-v1`。

`cursor-shape`/`relative-pointer`/`pointer-constraints` 三个 E 级测试需要 seat 指针能力，
在 setup 中通过创建真实 `WInputDevice::Type::Pointer` 设备注入。
`ext-session-lock` 测试在 300ms grace timer 后必须收到 `locked`；收到 `finished` 表示
合成器拒绝锁定，测试失败。锁屏 surface 的尺寸断言需要先由 top layer surface 引入
`exclusive_zone=40`（`EXTRA_XMLS` 引入 wlr-layer-shell），否则工作区与输出相同、断言会平凡通过。
`ext-idle-notify` 通过 idle-inhibit 验证生产 `wlr_idle_notifier_v1` 的跨协议抑制行为，
因此使用 `ProtocolTest.cmake` 的 `EXTRA_XMLS` 参数包含 idle-inhibit XML。

### 如何解读业务覆盖

request 覆盖率回答的是“客户端是否真的把 XML request 发到生产实现”；它不等同于所有业务
分支均已证明。例如 wallpaper 的 image request 已覆盖并有 shell/output 关联路径，视频
request 则没有；foreign 的状态改变已读取真实 wrapper，但 foreign handle 的每一种初始 event
payload 尚未逐项断言。新增或增强测试时，应同时更新该表和对应协议文档的“已知边界”，不要
只提高 request 数字。

## 新增协议

新增 XML 及测试时，请从 [protocol-specification-template.md](protocol-specification-template.md) 复制模板，并在同一变更中：

1. 创建该协议规范；
2. 在本索引添加一行；
3. 使用最低但真实的覆盖等级；
4. 写出尚未验证的下一项生产结果。

这样新增协议时，规范本身就是后续测试增强的待办清单。

## wayland-ext-workspace-v1

- 生产入口：SessionProtocols → SessionWorkspace → 每会话 WExtWorkspaceManagerV1（精确 Session filter）。
- P/I：初始 group/workspace、名称/ID、坐标与能力、active/done、commit 前后激活/创建、重名拒绝与数量上限、
  removed 后待提交请求失效、重排 ID 稳定、stop/finished。
- 隔离：两个真实 socket 各只见一个 manager，创建及激活只改变所属会话的生产 Workspace。
- 待验证：本次环境未运行测试；输出热插拔、urgent 与 display 重启仍无测试覆盖。
- 详情：[README](wayland-ext-workspace-v1/README.md)。

## xwayland-keyboard-grab-unstable-v1

- `xwayland-keyboard-grab-unstable-v1`: C protocol requests and native pointer
  input cover registry denial, outside motion/click/wheel routing to the grab
  client, restoration after destroy, and unmap/dismissal-release cleanup.
  Keyboard focus and manager detach/inert-resource/reattach behavior are checked.
  Controller disable/enable and foreign-seat admission are checked against real
  protocol requests and primary-seat pointer delivery.
  A native pointer grab blocks keyboard takeover; input resumes the protocol
  grab after it ends, and destruction restores the previous keyboard focus.
  Real frame callbacks between motions cover QtQuick's frame-synchronous hover
  path, including focus leakage and event-item ownership assertion regression.
  Unmapping the grab window while a button is held keeps that press's implicit
  grab: no hover reaches the client under the pointer, and the swallowed release
  leaves neither a delivery nor a hover flicker.
  Fixture relaxes XWayland admission after testing denial. Real XWayland menu
  integration and multi-seat/lock/drag/IME transitions remain unverified.
