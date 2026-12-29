---
name: treeland-dconfig
description: "新增、修改、评审与调试 treeland 的 DConfig 配置：描述文件字段、配置作用域与 subpath、生成的配置封装类、异步初始化、override 与序列号演进、运行时 dde-dconfig 检查。在改动 `misc/dconfig/*.json`、`dtk_add_config_to_cpp` 生成的类（`TreelandConfig`、`TreelandUserConfig`、`OutputConfig`、`SeatUserDConfig`、`AppConfig`、`AppUserConfig`）、把设置迁入 DConfig、排查配置读不到或不生效时使用。"
---

# Treeland DConfig 配置

> **铁律**：用户业务对象通过构造时注入的固定配置访问设置，不查询 Session 或活动用户。Session/DesktopEnvironment 组装边界负责解析配置与按目标 UID 隔离的 provider；仅共享运行时的活动桌面兼容入口使用 `WaylandServer::config()`。不要因为全局模式以 `dde` 运行就把用户偏好写进 `TreelandConfig`。显示模式、主屏、复制/单屏配置为系统级；各 Session 的窗口、协议资源、动效档位（`effectLevel`）与专属区域均按用户独立。

## 范围
本 skill 用于由 Desktop Spec Group 配置元数据描述、并通过 DTK DConfig 生成的 C++ 封装类消费的 treeland 配置。

主要仓库位置：

- `misc/dconfig/*.json`
- `misc/dconfig/CMakeLists.txt`
- `src/CMakeLists.txt` 中的 `dtk_add_config_to_cpp(...)` 调用
- `build/src/` 下的生成头文件，例如 `build/src/treelandconfig.hpp`、`build/src/treelanduserconfig.hpp`、`build/src/outputconfig.hpp`、`build/src/seatuserconfig.hpp`、`build/src/appconfig.hpp`、`build/src/appuserconfig.hpp`
- `src/` 下的消费方

规范参考：

- Desktop Spec Group《配置文件规范》：`https://desktopspec.org/unstable/%E9%85%8D%E7%BD%AE%E6%96%87%E4%BB%B6%E8%A7%84%E8%8C%83.html`。
- 该规范处于 `unstable`，需要确认精确细节时以线上当前版本为准。本 skill 依据 1.0 版（2023.09.01 修订）编写。

## 目标
让 DConfig 改动同时满足 Desktop Spec Group 元数据格式与 treeland 的生成封装用法：

- JSON 描述文件合法且兼容
- 正确的生成 C++ 类暴露类型化 getter、setter 与变更信号
- 读写运行时值之前先处理异步初始化
- 公开设置在非大版本升级间保持兼容
- 安装与构建集成保持同步

## Treeland 运行模式
treeland 有两种运行模式，DConfig 归属必须同时考虑两者：

- 用户模式：用户登录后启动 treeland，行为类似普通窗口管理器，以该用户身份运行。
- 全局模式：首选模式。单个 treeland 进程管理所有用户，用户切换不重启合成器，进程以 `dde` 用户运行。

由于存在全局模式，**绝不要**用 treeland 进程的 uid 推断目标用户的设置。按归属划分：

- 全局配置：与当前登录用户无关的进程/合成器策略。通过 `WaylandServer::globalConfig()` 与 `TreelandConfig` 访问。
- 用户配置：跟随当前选中/登录用户的设置。通过 `WaylandServer::config()` 与 `TreelandUserConfig` 访问；`DConfigManager` 在 `UserModel::currentUserNameChanged` 触发时解析缓存对象；`WaylandServer` 替换当前配置指针并发出 `configChanged()`。

`DConfigManager` 持有生成的配置对象。启动流程等待初始用户的主配置初始化结束，再将 `initialUid` 传给 `WaylandServer::init()`，后者通过 `userConfig(initialUid)` 获取缓存配置。各 seat 的用户配置由 Session 的输入管理器在激活时按实际 seat 名称加载。共享配置通过 `globalConfig()` 获取，不另存初始用户配置指针。

`DConfigManager` 解析用户与 seat 配置对象，并等待两者都初始化完成；用户切换后丢弃过期的完成通知。`startWatchingActiveUserConfig()` 观察用户变化；`stopWatchingActiveUserConfig()` 在桌面销毁时解绑桌面侧监听。其 `configReady` 信号驱动 `WaylandServer::applyCurrentUserConfig`，后者在当前指针变化时发出 `configChanged()`，更新个性化用户 id，并同步光标、输入、壁纸与工作区设置。`WaylandServer::config()` 与 `WaylandServer::globalConfig()` 直接暴露这些配置对象。DesktopEnvironment 所属的 Workspace、WallpaperManager、InputManager 和 SessionOutputManager 使用构造时注入的固定配置或配置 provider；`WaylandServer::config()` 仅作当前桌面的兼容入口，而不是后台用户对象的配置来源。用户级设置不使用 `m_globalConfig`；配置对象由 `DConfigManager` 复用，不由 `WaylandServer` 自己重建。

## 指定 UID 的 D-Bus 后端

`src/dconfig/userconfigbackend.*` 实现 `DConfigBackend`。`DConfigManager` 的用户配置接口显式接收 UID，并按 UID 缓存对象；seat/app 缓存再按 seatName/appId 区分。Session 组装处传递 `Session::uid()`，活动用户兼容路径从目标 `User::UID()` 获取身份。初始配置在 `TreelandPrivate::init` 按编译分支选择身份：启用 DDM 且存在当前 User 时使用其 UID；当前 User 缺失或禁用 DDM 时，使用 `getuid()` 作为初始配置身份（全局服务以 dde 运行），保持启动兜底，不查询 dde 账户或提供通用用户名解析 helper。指定 UID 后 V2 获取失败时不改用其他 UID。

后端在 `DConfig::globalThread()` 访问 system bus；配置对象由 DConfig 持有并销毁。生成类的 `configInitializeSucceed` 连接到后端的 `subscribe`，在配置线程订阅 Manager.valueChanged 并转发给 DConfig，订阅后刷新所有键以覆盖初始化期间的变更。

用户偏好的 subpath 为空，seat 为 `/<seatName>`，应用为 `/<appId>`；用户隔离由 UID 实现。全局和物理输出配置保留默认后端。旧 `dde` UID 下的用户名 subpath 数据不自动迁移。后端的隔离、通知、复杂值、重置及释放通过独立 D-Bus mock 测试验证，不操作系统配置。

## 描述文件格式
DConfig 描述文件是 JSON 元数据文件。treeland 中它们位于 `misc/dconfig/`，顶层结构如下：

```json
{
    "magic": "dsg.config.meta",
    "version": "1.0",
    "contents": {
        "keyName": {
            "value": true,
            "serial": 0,
            "flags": ["global"],
            "name": "Display Name",
            "name[zh_CN]": "中文名称",
            "description": "What this setting controls",
            "description[zh_CN]": "此配置项的用途",
            "permissions": "readwrite",
            "visibility": "public"
        }
    }
}
```

顶层规则：

- 描述文件的 `magic` 恒为 `dsg.config.meta`。
- `version` 使用规范的 `major.minor` 格式；treeland 当前为 `1.0`。
- `contents` 是扁平对象，不要嵌套配置项。
- 配置项顺序无语义，便于评审时把相关设置放在一起。

## 选择文件
先确定该设置属于合成器全局还是当前用户所有。全局模式下这取决于语义归属，而不是 treeland 进程的 uid。

按归属与查找方式选择描述文件：

- `org.deepin.dde.treeland.json` → 不随当前用户变化的合成器全局设置；生成 `TreelandConfig` / `treelandconfig.hpp`；通常通过 `WaylandServer::globalConfig()` 访问。
- `org.deepin.dde.treeland.user.json` → 当前用户会话、个性化、工作区、光标、主题、动效与特效预设档位（`effectLevel`：`low` / `medium` / `high`，默认 `high`）、允许激活的档位列表（`effectLevelsEnabled`，默认 `["low", "medium", "high"]`；只有位于该列表中的档位在切换 `effectLevel` 时才能激活，未列出的档位会回滚到上一次生效档位）、各档位预设清单（`effectLevelLow` 默认 `[]`、`effectLevelMedium` 默认 5 项 `effect*`、`effectLevelHigh` 默认全部 32 项）以及 32 个独立的动效与特效布尔开关（5 项窗口/背景特效 `effectWindowCornerRadius` / `effectWindowShadow` / `effectWindowBorder` / `effectWindowTransparency` / `effectBackground` + 27 项 `animation*` 动画开关，默认均为 `true`）；生成 `TreelandUserConfig` / `treelanduserconfig.hpp`；通过 `DesktopEnvironment::config()`（或活动兼容入口 `WaylandServer::config()`）访问，用户切换时从 DConfigManager 缓存中选取。`DConfigManager` 在用户配置初始化完成后监听 `effectLevelChanged`，仅当新 `effectLevel` 位于 `effectLevelsEnabled` 中时，按对应 `effectLevelLow` / `effectLevelMedium` / `effectLevelHigh` 预设清单同步覆写全部 32 个布尔键，覆盖之前的单项调整；若写入未启用档位则回滚 `effectLevel` 且保留原有单项微调；之后用户仍可直接修改任一独立布尔键。`DConfigManager` 在首次查询某个配置的动效掩码时建立缓存和监听，`WaylandServer` 仅转发查询。`DConfigManager` 与 `SurfaceWrapper` 各自监听单个 `valueChanged(key, value)` 信号增量更新 `uint64_t` 位掩码（`src/dconfig/effectlevel.h`）供 C++ $O(1)$ 查询，QML 侧直接绑定 `TreelandUserConfig` 公开布尔属性；`glassEnabled` 与 `lockscreenWallpaperDimEnabled` 暂不纳入档位，继续作为独立布尔键直读 `TreelandUserConfig`。
- `org.deepin.dde.treeland.output.json` → 按 output 的设置；生成 `OutputConfig` / `outputconfig.hpp`；当前代码使用 `OutputConfig::createByName(...)` 和 `/<outputName>`，保存系统级物理身份、分辨率、刷新率、缩放、位置、旋转、颜色等参数。所有 Session 注入同一个 output 配置对象，不增加用户名 subpath。
- `org.deepin.dde.treeland.user.seat.json` → 当前用户的输入/seat 设置；生成 `SeatUserDConfig` / `seatuserconfig.hpp`；每个 Session 持有独立 InputManager，固定读取所属用户名的 seat 配置；活动 manager 才连接硬件应用路径。`keyboardNumLock` 也位于该用户 seat 配置；旧全局键保留兼容，但新输入管理路径不再读写它。
- `org.deepin.dde.treeland.user.app.json` → 用户的应用窗口尺寸、主题和配色；生成 `AppUserConfig`，由 `appUserConfig(sessionUid, appId)` 访问。
- `org.deepin.dde.treeland.app.json` → 跨用户共享的 `enablePrelaunchSplash` 和 `prelaunchSplashMismatchCount`；生成 `AppConfig`，由 `appConfig(appId)` 使用默认 DConfig 后端访问。复用旧资源名，保留应用包提供的闪屏 override 路径。

新增描述文件前，先确认上述某个作用域已经合适。确实需要新文件时，按下面“新增描述文件”一节执行。

默认选择指引：

- 设置在选定任何用户之前就影响合成器基础设施 → 用 `TreelandConfig`。
- 用户期望设置跟随其账户跨登录/切换 → 用 `TreelandUserConfig` 或 `SeatUserDConfig`。
- 系统显示模式（主屏、单屏、复制组）→ 用 `TreelandConfig`；每块物理输出参数 → 用共享 `OutputConfig`。
- SessionOutput 只隔离窗口、LayerSurface 和专属区域，不能为用户切换恢复一套显示参数。
- 设置绑定应用 id → 共享项用 `AppConfig`，用户项用 `AppUserConfig`。
- 不要因为全局模式以 `dde` 运行就把用户偏好塞进 `TreelandConfig`。

## 配置项字段
每个 treeland 配置项都应包含：

- `value`：默认值。使用常规 JSON 类型。该类型决定生成的 C++ 访问器类型。
- `serial`：单调递增整数，新键通常为 `0`。
- `flags`：数组。用户级键（含动效档位和独立动效开关）使用 `["user-public"]`，允许 `dde` 跨 UID 访问；目标用户由 `acquireManagerV2` 指定。合成器全局配置、物理输出等共享键使用 `global`，仍按资源名和 subpath 区分。`global` 控制缓存归属，跨 UID 权限由后端单独检查：`dde-dconfig-daemon` 的 `hasPermissionByUid()` 对仅标为 `global` 的键仍检查调用方 UID 是否为连接 UID 或 root。混合资源中，用户键继续使用目标 Session UID；共享键可通过调用方自身 UID 的连接访问，或由明确的服务接口提供。禁止 override 时加 `nooverride`。
- `name` 与 `name[zh_CN]`：简短的用户可见名称。
- `description` 与 `description[zh_CN]`：运维含义、有效范围、枚举值、单位与副作用。
- `permissions`：`readonly` 或 `readwrite`。
- `visibility`：`private` 或 `public`。

`flags` 选择对照：

| 场景 | `flags` |
| --- | --- |
| 用户级设置 | `["user-public"]`，通过 V2 指定目标 UID |
| 所有用户共享同一份数据 | `["global"]` |
| 不允许 OEM/域管覆盖 | `["nooverride"]`（可与其他标记组合） |

规范中的兼容性规则：

- `public` 设置属于外部 API。兼容版本中不得删除，也不得改变其含义、`permissions`、`visibility` 或 `flags`。
- `public` 键仅修改 `value`、`name` 或 `description` 不构成兼容性破坏。
- `private` 设置是 treeland 内部实现，可以更自由地演进。
- 当含义、校验或初始化语义变化、需要让旧存储值失效时，递增 `serial`。
- 省略 `serial` 时忽略存储值的 serial 校验。treeland 中保持显式 `serial`。

## 命名
键名使用小驼峰，因为 `dtk_add_config_to_cpp` 会据此生成小驼峰 getter 与 Pascal 风格变更信号：

- 键 `quickSwitchTimeout` → getter `quickSwitchTimeout()`、setter `setQuickSwitchTimeout(...)`、信号 `quickSwitchTimeoutChanged`
- 键 `keyboardNumLock` → getter `keyboardNumLock()`、setter `setKeyboardNumLock(...)`

除非周边协议或库名已在用缩写，否则避免缩写。单位不明显时把单位写进键名，例如 `prelaunchSplashTimeoutMs`。

## 取值与描述
选择在任何运行时服务就绪前都有效的默认值。

对受约束的值，把约束同时写进中英文描述：

- 数值范围与单位，例如毫秒、像素、开尔文，或 `-1.0` 到 `1.0`
- 枚举取值及其含义
- `0`、空字符串或 `false` 是否有特殊行为
- 该设置是仅启动时读取还是实时生效

如果消费方 C++ 路径也需要防御非法运行时值，不要只用文字描述校验规则。当非法 DConfig 值会影响合成器行为时，在消费边界补充或复用校验。

## 生成的 C++ 集成
treeland 在 `src/CMakeLists.txt` 中用 `dtk_add_config_to_cpp(...)` 生成类型化封装。

使用已有描述文件时：

1. 在 `.cpp` 消费方 include 生成头文件，尽量避免放进 public 头文件。需要在 Qt 属性中使用该类型的头文件用 `Q_MOC_INCLUDE`。
2. 使用生成的 getter、setter 与变更信号，不要直接写裸键名字符串。
3. 设置需要实时生效时连接变更信号。
4. 若设置在启动阶段读取，处理 DConfig 异步初始化。
5. 通过 `WaylandServer::config()` 监听当前用户设置时，记住该对象会在用户切换时被替换。连接 `WaylandServer::configChanged()` 并在新的 `TreelandUserConfig` 对象上重新连接各键信号。`WaylandServer::globalConfig()` 是 `CONSTANT`；`WaylandServer::config()` 不是。

### 初始化失败策略

- 只有 `TreelandConfig` 加载失败会中止 Treeland 启动，由 `main()` 监听全局配置的失败结果并退出。
- 其他 DConfig（`TreelandUserConfig`、`SeatUserDConfig`、`OutputConfig`、`AppConfig`、`AppUserConfig`）加载失败后，继续读取生成对象的默认值，并允许通过 setter 修改对象的内存缓存。后续读取应保留这些修改，不因初始化失败重新覆盖为默认值。
- `configurationReady(config)` 表示初始化已经结束，包含成功和失败。需要等待初始化的业务先检查它；仍在初始化时，同时连接成功和失败信号，使两种结果都能继续处理。不要仅因 `isInitializeFailed()` 拒绝设置请求或跳过业务操作。
- `configurationReady(config)` 返回 `true` 后，再检查 `config->isInitializeFailed()`。失败时用 `qCWarning(lcTlConfig)` 记录配置及回退行为，然后走与成功时相同的应用流程。将日志放在初始化完成的处理函数中，避免每次读取或写入时重复打印。
- 默认值由生成代码同步初始化，异步加载完成前也可能已经更新部分属性。需要完整初始化结果时等待 ready；已有明确的先用默认值再刷新的动画、界面路径可以保留。
- 内存缓存写入与持久化分别处理：底层 DConfig 创建失败时，setter 仍可更新对象内存并发出属性变化信号，但无法保存到配置服务，也不会自动重试。不得将内存更新描述为持久化成功。正常的参数校验、配置写权限和会话归属检查仍然适用。

以下是除 `TreelandConfig` 外的单配置初始化示例。同一线程中先连接信号，再立即检查状态，兼容缓存对象已经初始化结束的情况：

```cpp
// config 是当前业务持有的配置对象。
connect(config, &AppUserConfig::configInitializeSucceed,
        this, &Consumer::applyConfigWhenReady, Qt::SingleShotConnection);
connect(config, &AppUserConfig::configInitializeFailed,
        this, &Consumer::applyConfigWhenReady, Qt::SingleShotConnection);
applyConfigWhenReady();

void Consumer::applyConfigWhenReady()
{
    if (!configurationReady(config))
        return;

    if (config->isInitializeFailed())
        qCWarning(lcTlConfig) << "AppUserConfig initialization failed; using in-memory values";

    // 成功时使用加载值；失败时使用默认值或已修改的内存值。
    applyWindowSize(QSize(config->lastWindowWidth(), config->lastWindowHeight()));
}
```

初始化成功和失败只会发生其中一种，`Qt::SingleShotConnection` 限制每条连接只触发一次。运行时属性变更按需另行监听。

同一线程内，反复从缓存取配置的路径先用 `configurationReady()` 检查状态。已就绪就直接执行回调，仍在初始化才用 `Qt::SingleShotConnection` 连接两个信号。`WindowConfigStore` 的闪屏请求为每次等待创建独立的连接上下文，回调返回后断开该配置到此上下文的连接，及时释放回调捕获的资源。

既有代码可能仍保留为兼容旧 DTK 而写的 `#if *_DCONFIG_FILE_VERSION_MINOR > 0` 分支（调用已废弃的 `isInitializeSucceed()`）。不要把该模式复制到新代码。除非任务本身就要改动那段代码，也不要仅为删除它而产生无关改动。

新代码使用当前 DTK API；修改已有代码时保留所需的旧 DTK 兼容分支。

## 生成头文件事实
不要在源码树里搜索生成的配置头文件，它们由 CMake/dconfig2cpp 生成到 `build/src/`。
先配置，再构建生成头文件的目标。例如执行 `cmake --preset default` 后运行
`cmake --build build --target src/treelanduserconfig.hpp`，然后读 `build/src/treelanduserconfig.hpp`。

生成头文件呈现的 API 与约定、`create(...)`/`createByName(...)` 的完整签名见
[references/generated-cpp.md](references/generated-cpp.md)。日常要记住的四条：

- 每个键有 `Q_PROPERTY`（getter、setter、`*Changed` 信号、`reset*`）和键名宏。
- 初始化是异步的：成功和失败通过生成类的两个初始化信号通知；除 `TreelandConfig` 外的配置用 `configurationReady(config)` 判断是否可以结束等待，失败时采用默认值并允许内存读写。
- 已废弃 API 兼容分支只出现在既有代码里，新代码不要复制。

- 类同时发出具体的 `keyChanged()` 信号与通用的 `valueChanged(const QString &key, const QVariant &value)`。

## 新增描述文件
优先扩展已有描述文件。确实需要新的 DConfig 描述文件时：

1. 按标准 `dsg.config.meta` 结构新增 `misc/dconfig/org.deepin.dde.treeland.<scope>.json`。
2. 把该文件加入 `misc/dconfig/CMakeLists.txt`，使安装输出落在 `${CMAKE_INSTALL_DATADIR}/dsg/configs/org.deepin.dde.treeland`。配置后用 `build/misc/dconfig/cmake_install.cmake` 确认。
3. 在 `src/CMakeLists.txt` 增加 `dtk_add_config_to_cpp(...)` 块：

   ```cmake
   dtk_add_config_to_cpp(
       NEW_SCOPE_CONFIG
       "${PROJECT_SOURCE_DIR}/misc/dconfig/org.deepin.dde.treeland.<scope>.json"
       OUTPUT_FILE_NAME "<scope>config.hpp"
       CLASS_NAME "<Scope>Config"
   )
   ```

4. 把生成的变量（例如 `${NEW_SCOPE_CONFIG}`）加入 `qt_add_qml_module(libtreeland SOURCES ...)` 列表。这一步是必需的，否则生成头文件不参与 target sources，moc/autogen 看不到该 `QObject` 类。
5. 执行 `cmake --preset default`，再构建 `src/<scope>config.hpp` 目标以生成头文件。
6. 检查 `build/src/<scope>config.hpp`（不是源码树），确认：
   - `Q_CLASSINFO("DConfigFileName", "...")`
   - `Q_CLASSINFO("DConfigFileVersion", "1.0")`
   - 版本/键宏
   - `Q_PROPERTY` 类型
   - `create(...)` / `createByName(...)` 签名
   - `configInitializeSucceed` / `configInitializeFailed` 信号
7. 使用生成头文件与异步初始化模式新增 C++ 消费方。

## 作用域与 subpath 用法
Desktop Spec 支持 `subpath` 查找。treeland 中保持既有构造方式：

- 按邻近代码同样的方式使用 `create(...)` / `createByName(...)`
- 保持按应用、按 output 的查找名与 subpath 和既有消费方一致
- 未经确认描述文件安装与回退行为，不要自创新的 subpath 方案

规范中描述文件查找可以沿父 subpath 回退，但带 subpath 的运行时存储缓存不回退。处理按 output、按应用的设置时要记住这一差异。

当前 treeland 的 subpath 模式：

- 当前用户偏好（含 `effectLevel` 及 32 个独立动效/特效布尔键）：subpath 为空，V2 显式指定所属 UID
- 用户选定前的初始/默认用户配置：使用初始用户名解析的 UID，subpath 为空
- seat 用户配置：`"/" + seatName`，V2 指定所属 UID（`DConfigManager::userSeatConfig(...)`，由固定 Session 的 `InputManager::seatUserConfig(...)` 进入）
- 系统 output 配置：`"/" + outputName`，保存硬件 UUID 和显示参数；旧 `/<username>/outputs/<outputName>` 路径不再读取或写入
- 应用配置：两份资源都用 `"/" + appId`。用户资源通过 V2 指定所属 Session UID，配置对象按 UID 和 appId 缓存；共享资源使用默认后端，配置对象按 appId 缓存。旧资源和旧 UID 下的运行时值不自动迁移。

QML 与 C++ 的实时监听要注意 `WaylandServer` 上的实际属性：

```cpp
Q_PROPERTY(TreelandUserConfig* config READ config NOTIFY configChanged FINAL)
Q_PROPERTY(TreelandConfig* globalConfig READ globalConfig CONSTANT FINAL)
```

这意味着 `WaylandServer.config` 会在当前用户变化时改变，而 `WaylandServer.globalConfig` 恒定。仅使用活动桌面兼容入口的 QML 绑定通过 `WaylandServer.config` 随 `configChanged()` 重新求值；从该入口保存指针或连接信号的 C++ 代码也必须重新订阅。

属于固定 Desktop 的窗口和组件使用注入的 `DesktopEnvironment::config()`（`CONSTANT`，成员为 `TreelandUserConfig *const`），不监听 `WaylandServer::configChanged()`。例如 `SurfaceWrapper` 在 `setSession()` 后订阅所属 Desktop 的半径变化；活动用户切换不能改变已有窗口的配置归属。不要把活动配置入口的重绑要求套用到这些对象上。

## override 与可变性
规范允许 override 文件修改 `value` 与 `permissions`，除非该项带 `nooverride`。

对 treeland 的含义：

- 代码必须容忍 `permissions: readonly`；setter 可能失败或被忽略，取决于 DConfig 实现。
- 该状态可用时，UI 或协议写入路径不应展示可写控件。
- 不得被 OEM/域管策略覆盖的不变量使用 `nooverride`。
- 不要用 `global` 标志来区分用户。用户级描述文件使用 `flags: ["user-public"]` 并通过 V2 指定所属 UID；`global` 会让存储忽略用户身份。

## 评审清单
评审 DConfig 改动时逐项确认：

1. 描述文件有 `magic: "dsg.config.meta"`、`version: "1.0"`，且 `contents` 扁平。
2. 新键放在与其生命周期、作用域匹配的描述文件中。
3. 每个配置项都有 `value`、显式 `serial`、`flags`、`name`、`name[zh_CN]`、`description`、`description[zh_CN]`、`permissions`、`visibility`。
4. `public` 键没有通过改变含义、`permissions`、`visibility` 或 `flags` 破坏兼容性。
5. 需要让旧存储值失效时递增了 `serial`。
6. 默认值的 JSON 类型与预期的生成 C++ 类型、消费方假设一致。
7. 描述中写明了范围、单位、枚举值与特殊值。
8. 该设置在用户模式与全局模式下行为都正确。
9. 用户级设置通过 V2 指定所属 UID，没有被错误地只存到 `dde` 进程用户名下。
10. 消费方 include 了正确的生成头文件并使用生成的类型化访问器。
11. `TreelandConfig` 初始化失败会中止启动；其他配置初始化结束后记录失败回退日志，再继续读写对象内存，或沿用既有的默认值刷新模式；内存写入不会被误报为持久化成功。
12. 需要实时生效的设置连接了生成的 `*Changed` 信号。
13. 新描述文件已从 `misc/dconfig/CMakeLists.txt` 安装，并通过 `dtk_add_config_to_cpp(...)` 接入。
14. 已构建或至少已执行生成头文件的目标，使生成头文件反映新增键。

## 验证
改动涉及生成封装或消费方时，优先用仓库标准命令：

```bash
cmake --preset default
cmake --build --preset default
ctest --test-dir build --output-on-failure
```

仅改描述文件时，另外执行：

```bash
python3 -m json.tool misc/dconfig/<file>.json >/dev/null
```

若完整构建耗时过高，至少配置并构建对应的生成头文件目标，再检查 `build/src/` 中的生成结果，确认访问器、setter、信号、创建 helper、class info 与版本宏名称。

## 用 dde-dconfig 调试
`dde-dconfig` 读取的是**已安装**的配置元数据；只改源码树里的 `misc/dconfig/*.json` 不够，先安装项目（描述文件由 `misc/dconfig/CMakeLists.txt` 装到 `${CMAKE_INSTALL_DATADIR}/dsg/configs/org.deepin.dde.treeland`）。

最常用的三条：

```bash
dde-dconfig get   -a org.deepin.dde.treeland -r org.deepin.dde.treeland -k <key>
dde-dconfig set   -a org.deepin.dde.treeland -r org.deepin.dde.treeland -k <key> -v <value>
dde-dconfig watch -u <uid> -a org.deepin.dde.treeland -r org.deepin.dde.treeland.user -k <key>
```

参数映射（`-a`/`-r`/`-s`/`-k`/`-v`/`-u`）、按 output/app/seat 作用域的完整命令、`-m` 元数据查询与取值注意事项见 [references/dde-dconfig.md](references/dde-dconfig.md)。

## 参考文件
- [references/generated-cpp.md](references/generated-cpp.md) —— 生成头文件的类结构、键访问器、版本宏与 `create(...)`/`createByName(...)` 签名。
- [references/dde-dconfig.md](references/dde-dconfig.md) —— `dde-dconfig` 命令行参数映射与各作用域的完整命令。
