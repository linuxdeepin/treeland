# `treeland-app-id-resolver-v2` 测试规范

## 范围

- 协议/资源级测试：`tests/protocols/treeland-app-id-resolver-v2/`。
- 覆盖等级：**P / E**。

## 必须观察到的结果

| 场景 | 客户端动作 | 必须观察到的结果 |
| --- | --- | --- |
| 创建 resolver | `get_resolver` | 创建可用 resolver 资源 |
| 正常解析 | 对真实 pidfd 的 `identify` 应答 | 生产回调启动、收到应答并记录 app-id |
| 空解析 | 以空 app-id 应答 | 生产回调记录空结果 |
| 无效应答 | 在请求失效后应答 | manager 发送规定的协议错误 |

## 已证明的生产链路（E）

桌面测试启动真实 `WaylandServer`、`ShellHandler`、`Workspace` 和 headless output。它先用
同一 Wayland 客户端创建 app-id 为
`org.deepin.treeland.protocol.app-id-resolver` 的 prelaunch splash，确认生产
`SurfaceWrapper` 已加入 workspace；这满足 `ShellHandler` 对随后 xdg toplevel 走
app-id resolver 异步路径的业务前提。

随后客户端先创建并提交**未配置**的 xdg toplevel。此时生产端从该 xdg 客户端的
credentials 取得 pidfd，并通过 app-id-resolver 向同一客户端发送
`identify_request(request_id, pidfd)`。测试确认收到非零 request id 和有效 pidfd，
再响应：

```text
respond(request_id,
        "org.deepin.treeland.protocol.app-id-resolver",
        "org.deepin.Sandbox")
```

这个两阶段顺序是协议语义的一部分：在 resolver 回包前，`ShellHandler` 有意延后
xdg wrapper 创建，因此测试不会错误地以固定时延或过早的 `xdg_surface.configure`
要求代替 resolver 结果。

生产调用链如下：

```text
xdg toplevel（真实客户端 pidfd）
  → ShellHandler::onXdgToplevelSurfaceAdded
  → AppIdResolverManager::resolvePidfd
  → identify_request / respond
  → ShellHandler::ensureXdgWrapper(surface, appId)
  → 原 SplashScreen SurfaceWrapper::convertToNormalSurface
```

| 阶段 | 客户端动作 | 必须观察到的生产业务结果 |
| --- | --- | --- |
| resolver 请求 | 提交 pending xdg toplevel | 收到针对该真实客户端的 `identify_request` 与 pidfd |
| resolver 应答 | 以测试 app-id 调用 `respond` | 生产端允许 xdg surface 获得 configure，并完成 map |
| wrapper 转换 | 读取先前记录的 splash wrapper | **同一** wrapper 的类型从 `SplashScreen` 变为 `XdgToplevel` |
| app-id 写入 | 查询生产 wrapper | `wrapper.appId()` 等于 responder 返回的 app-id |
| workspace 连续性 | 查询 `Workspace::surfaces()` | 转换后的 wrapper 仍在 workspace，且只有这一个测试窗口对象 |
| 尚未映射时接管 | 对 splash 发起真实 xdg 接管并完成 map | 闪屏初始具备焦点能力；接管发出一次失去能力通知，map 后发出一次恢复通知，seat 的底层焦点指向真实 surface |
| 最小化与恢复 | fixture 调用真实闪屏 wrapper 的最小化/恢复入口 | 最小化后失去焦点及激活能力，恢复后能力与 Qt 焦点恢复 |
| Qt 焦点交接 | 等待生产 `prelaunchSplashChanged` 完成闪屏隐藏 | 真实 `surfaceItem` 可见且持有 Qt 活动焦点 |

桌面测试还对已映射的真实客户端 surface 做定向生产对象检查：客户端创建第二个闪屏，
fixture 通过 `SessionPrelaunch::takeSplash()` 将其接到已有的 mapped surface，断言
能力通知依次为 false、true，且恢复能力时 `surfaceItem` 已存在。该断言只验证转换
方法的已映射分支，不代表第二次完整的 resolver 请求/应答或 XWayland 接管覆盖。
这是白盒探针：同一 shell surface 的重复包装不代表合法的生产窗口拓扑。断言后立即
通过 `destroyForSurface()` 移除 probe，确认原窗口保留且 workspace 数量减少一，并恢复原窗口焦点。
客户端销毁 `mapped_probe` 只释放协议资源，不承担转换后 wrapper 的清理。
最后显式销毁客户端 toplevel 和两个闪屏资源，roundtrip 后确认 workspace 中已无测试
应用或 probe 的 wrapper，避免依赖服务端进程退出回收遗留状态。

闪屏创建和过渡等待均由生产信号唤醒，另设 5 秒失败超时，提前报告未完成状态；不以
固定延时推断成功。resolver 应答前尚无 wrapper 为 xdg 客户端配置初始尺寸，客户端
不能在收到 configure 前 map，因此不能简单将 resolver 应答推迟到 map 之后。

## 生产结果

基础测试证明请求/应答和 pidfd 传输进入生产 resolver 模块。桌面测试进一步证明
resolver 的返回值驱动了实际窗口 wrapper 的创建/转换与 app-id 写入。

## 已知边界 / 下一项结果

当前 resolver client 仍是测试客户端，而非外部真实应用进程；但它使用真实 Wayland
连接、真实 pidfd 和生产 `ShellHandler`。尚未覆盖 sandbox 名称在后续策略中的使用、
resolver 断开时 pending xdg 的空 app-id fallback，以及 XWayland 路径。
