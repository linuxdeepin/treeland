# Wallpaper manager + shell 桌面联合路径测试规范

## 状态

- 测试源码：`tests/protocols/treeland-wallpaper-desktop-v1/`
- Fixture：完整生产 `WaylandServer` 与默认 headless output。
- 覆盖等级：**P / E**。

这不是新增 XML；它把 `treeland-wallpaper-manager-unstable-v1` 和
`treeland-wallpaper-shell-unstable-v1` 串成一条实际业务链。两份各自的基础测试仍保留其
资源、事件和错误覆盖。

## 输入与顺序

测试先等待真实 `TreelandUserConfig` 初始化完成。该生产信号先驱动
`WallpaperManager::updateWallpaperConfig()`，为现有 output 建立 workspace wallpaper
配置；随后 desktop runner 才启动 client。这样 `set_image_source(DESKTOP)` 进入
`WallpaperManager::setOutputWallpaper()` 时必有可更新的 output 配置，而不是依赖任意延时。

客户端只创建一个无 role 的 `wl_surface`，并按以下严格顺序使用它：

1. 绑定实际存在的 `wl_output`、`treeland_wallpaper_manager_v1` 和 version 1 的
   `treeland_wallpaper_shell_v1`。
2. 调用 `manager.get_treeland_wallpaper(output, surface)`，然后发送
   `wallpaper.set_image_source("/tmp/treeland-protocol-wallpaper-red", DESKTOP)`。
   当前实现把该 source 写进这个 output 当前 workspace 的生产
   `WallpaperManager` 配置。
3. 用**同一个** `wl_surface` 调用
   `shell.get_treeland_wallpaper_surface(surface, source)`，从而创建真正的
   `TreelandWallpaperSurfaceInterfaceV1`，而不是建立独立的测试 surface。
4. 创建 `64×64`、`wl_shm/ARGB8888` buffer，并将其 attach/damage/commit 到该 wallpaper
   surface，最后发送 `wallpaper_surface.ready()`。
5. 通过 `wl_display_roundtrip()` 确认服务端已按请求顺序处理；测试不以时间延迟判断状态。
6. 切换为桌面视频并发送 `ready`，验证默认暂停，开启“一直播放”后收到 `play`。
7. 创建最大化的 XDG 窗口，启用自动暂停，验证切换工作区、还原、再次最大化、最小化和关闭持续播放时的 `play` / `pause` 指令。

这里的路径标识符不是待解码 JPEG 文件。它用于验证 manager 配置与 wallpaper shell 的资源
关联。`TreelandWallpaperSurfaceInterfaceV1` 创建的 surface 没有 xdg/layer shell role，
因此本测试不会把 buffer commit 当成 mapped、ready 或 QML 可见的证据；映射必须由实际的
wallpaper owner 负责，不能由该协议资源补做。

## 必须观察到的生产结果

服务端同步读取生产对象时，以下结果必须同时成立：

| 检查 | 生产对象/结果 |
| --- | --- |
| shell 注册 | `TreelandWallpaperSurfaceInterfaceV1::get(source)` 返回刚创建的对象 |
| manager 关联 | `TreelandWallpaperInterfaceV1::getReferenceWallpaperInterfaceFromSurface(surface)` 返回对象，并能得到同一个真实 `WOutput` |
| 配置写入 | `WaylandServer::currentWorkspaceWallpaper(output)` 等于客户端发送的 source |

因此通过条件是 manager 写入配置、与同一 shell surface/output 建立生产关联，并按桌面播放策略收到播放和暂停指令；不把最终 QML 画面作为该协议的断言。

## Shader 应用

在独立用户会话中用 manager v2 提交有效包和缺少纹理的替换包，启动真实壁纸工厂产生首帧或加载失败。客户端等待 `changed` / `failed`，并新建 manager 壁纸对象读回：替换失败后仍为先前确认的 Shader 壁纸。

## 已知边界

- 不覆盖视频解码、最终 output 像素、锁屏 role 和淡入淡出动画完成。
