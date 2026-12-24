# 协议测试框架架构

## 目的与边界

`tests/protocols/` 不是把协议对象当作孤立 mock 来测。每个 target 都由 QTest 组织用例、纯 C
Wayland client 发起真实线上 request，并由 C++ fixture 启动完整 Treeland；测试再从客户端
event、生产对象状态或渲染读回中取得可观察结果。CTest 负责为每个 target 提供独立进程、环境
变量、超时与 Skip 语义。

框架只有一个启动入口：`framework/protocol-test-entry.cpp`。它为每个 target 启动完整的
`Treeland`、`WaylandServer`、`ShellHandler`、workspace、seat、headless backend 与 QML scene；
`setup.cpp` 只配置 fixture 并取得生产启动路径已经创建的协议对象。

Accounts fixture 使用 NSS 中实际存在的账户：默认优先 UID 1000，不存在时使用运行账户。
`TREELAND_PROTOCOL_TEST_USE_RUNNING_ACCOUNT=1` 始终选择运行账户。UID、用户名、GID 和
home 保持一致，因为真实 DConfig 服务还会独立检查目标 UID 是否存在，不能仅在 Accounts mock 中虚构用户。
账户解析统一在 `TestEnvironment::protocolTestAccount()`，Accounts mock 与下面的 bootstrap 会话共用同一结果。

bootstrap 桌面会话的用户名始终保持字面量 `dde`（greeter、ddm 与 scene 代码用它识别登录前哨兵会话）。
若 NSS 中没有 `dde` 账户（打包容器即如此），把该会话的 uid 替换为 `protocolTestAccount()` 的 uid；
若它恰好等于运行账户 uid 则优先改用 `nobody`，以免与测试自己创建的会话冲突。若两者的 uid 都等于
运行账户 uid（或其中一个账户缺失），仍会用可用的那个账户设置覆盖，保证 bootstrap 会话总能创建，
不会因为找不到“uid 不同的账户”而整个跳过、导致 compositor 启动失败。生产路径仍通过
`getpwnam("dde")` 解析，不受影响。

`TestEnvironment::startServices()` 还会确保每个测试进程有私有的 `XDG_RUNTIME_DIR`：总是在继承值
（若可写）、`TMPDIR` 或 `/tmp` 之下新建一个 0700 的私有临时目录并注入环境变量，而不是直接复用继承
目录本身，避免容器内多个测试进程共享同一个目录、争抢同一把 `wayland-0.lock`。作为前缀的目录若是
相对路径，会先解析为绝对路径再传给 `mkdtemp()`，避免导出一个相对的 `XDG_RUNTIME_DIR`。该目录由
`TestEnvironment::exitProcess()` 在退出前删除。Xwayland 的 X11 socket 仍固定在 `/tmp/.X11-unix`，
因此 Debian 打包时串行运行 ctest。

## 总体数据流

```mermaid
flowchart LR
    CTest[CTest / 测试可执行文件]

    subgraph Process[单个隔离测试进程]
        direction LR
        subgraph QtThread[合成器 Qt 主线程]
            Runner[QTest protocol() + ProtocolTestRunner]
            Entry[protocol-test-entry\nTreeland + WaylandServer]
            Prod[生产模块\nShellHandler / Workspace / Seat / Output / QML]
            Entry --> Prod
        end

        subgraph ClientThread[pthread：纯 C Wayland client]
            Client[protocol_test_run]
            Registry[registry bind / listener]
            Assert[request、event 与结果断言]
            Client --> Registry --> Assert
        end

        Socket[隔离的 Wayland socket]
        Client <-->|真实 Wayland request / event| Socket
        Socket <-->|wl_server dispatch| QtThread
        Client -->|invoke_on_server_thread\nqueued callback + QSemaphore| Runner
        Runner -->|读取真实生产对象| Prod
    end

    CTest --> Process
```

关键点：`invoke_on_server_thread()` 不是伪造协议请求。它只把一个**读取或受控 fixture
动作**排队到合成器 Qt 线程，等 callback 返回后才解除 client thread 的 semaphore。协议
request 本身始终经过 Unix Wayland socket 与生产 resource dispatch。

## 启动与业务路径

```mermaid
sequenceDiagram
    participant M as protocol test entry（Qt 主线程）
    participant H as WaylandServer / 生产桌面栈
    participant F as protocol_test_setup
    participant C as C Wayland client（pthread）

    M->>H: Treeland::preInit(argc, argv) + Treeland()
    H->>H: 启动 session socket、seat、ShellHandler、workspace
    M->>F: 安装协议专用 fixture
    F->>H: 添加 headless output / 连接生产信号
    H-->>M: output model rowsInserted 或 configInitializeSucceed
    M->>C: 仅在 fixture ready 后创建 pthread
    C->>H: registry bind、创建对象、发送 XML request
    H-->>C: configure / 协议 event
    C->>H: ack / buffer commit（需要 mapped surface 时）
    H->>H: ShellHandler 创建 SurfaceWrapper 并加入 Workspace
    C->>M: invoke_on_server_thread(read_state)
    M->>H: queued callback 读取 wrapper/seat/output/QML 状态
    H-->>C: POD 结果
    C->>C: 断言真实生产结果后退出
    M->>M: join pthread，exitProcess(result)
```

入口的 `TestEnvironment::exitProcess(result)`（内部执行 `std::_Exit(result)`）是有意的：
Treeland 的进程级 QML singleton 关闭顺序不属于单协议语义，直接析构会触发与测试无关的
compositor shutdown 路径。退出前它只清理测试进程自己创建的私有 `XDG_RUNTIME_DIR`。
所有测试由独立进程运行，所以这不会污染下一条测试。

## 临时 CI 服务模拟

当前 CI 环境未提供可用的 system D-Bus、`dde-dconfig-daemon` 与
`org.freedesktop.Accounts`，框架暂时以 `test-dconfig-service.*` 创建隔离 D-Bus 和 DConfig
daemon，并以 `test-accounts-service.*` 注册最小 AccountsService/user 对象。这两者仅用于让
完整 Treeland fixture 启动，不是被测协议的 mock，也不应成为长期测试基础设施。

后台服务可能持有测试输出管道，导致 CTest 超时。`test-dconfig-service` 使用
`unix:abstract` 总线地址避免残留 socket 文件，并通过 `PR_SET_PDEATHSIG` 和父 PID 校验
让 helper 随父进程退出。`stop()` 对 helper 的独立进程组先发 `SIGTERM`、再发 `SIGKILL`，
并删除 DConfig 临时目录。重新收养不改变进程组，仍在组内的服务也会被终止。

CI 能提供真实 D-Bus、DConfig 与 AccountsService 后，应删除这两个 helper，并让入口直接连接
CI 提供的服务。

## fixture 层次与断言等级

```mermaid
flowchart TB
    P[P：协议/资源级\n版本、对象创建、错误、event payload]
    I[I：生产集成级\n真实 module 的状态、回调、生命周期]
    E[E：端到端业务级\nmapped SurfaceWrapper、Workspace、Seat、Output 等业务结果]
    V[V：渲染/像素级\n真实 scene / client wl_buffer 的像素读回]

    P --> I --> E --> V

    PF[protocol-test-entry\n完整 Treeland] --> P
```

- 即使是资源/错误路径，也必须经完整启动后的 production global 验证；fixture 直接塞入状态或
  手工发送 event，最高只能是 P/I，不能把它标为 E。

## 同步规则

测试不得用“等待 N 毫秒后应当完成”推测服务端状态。应按下面的生产边界同步：

| 等待对象 | 合法同步点 | 示例 |
| --- | --- | --- |
| 客户端初始配置 | `xdg_surface.configure` 后 ack | mapped xdg toplevel |
| 协议 request 已被 server 处理 | `wl_display_roundtrip()` 或规定的 response event | `source_ready`、`commit_success` |
| fixture 可开始 client | output model `rowsInserted`、`configInitializeSucceed`、或 target 的 `protocol_test_ready()` | 需要一个或多个 headless output |
| C++ 生产对象的同步读取 | `invoke_on_server_thread()` 返回 | wrapper/seat/output 的 POD snapshot |
| 异步业务动作 | 对应生产 signal、Wayland event 或 model change | splash `surfaceAdded`、output model rows change |
| 渲染/图像结果 | `renderEnd`、`QFutureWatcher::finished`、capture `ready/failed` | texture 或 client target buffer |

fixture ready 仍由 output model `rowsInserted`、配置完成 signal 或 target 的
`protocol_test_ready()` 驱动；client 完成则以其线程投递到 QTest 用例的 queued signal 唤醒。
两者都不是固定延时或轮询。协议测试自身不能新增固定延时、重试轮询，或没有明确完成
signal/event 的嵌套 event loop。唯一的例外是协议本身要求证明“timeout 到期后仍未发生 event”
的否定结果：观察窗口必须由该协议的 timeout 语义导出，并在对应规范中明确说明，例如
screensaver 的 ext-idle inhibit 用例。若没有可观察的生产 signal/event，应先补出合适的
可观察边界，而不是加 timeout。

`treeland_add_protocol_test()` 确保 `lockscreen`、`multitaskview` target 先完成构建。runner
完全复用 `Treeland` 的正常插件发现和初始化流程：plugin output 目录可访问时使用该目录，
否则回退安装目录。测试框架不再维护独立的插件加载路径或代理实现。

## 代码组织

```text
tests/protocols/
├── framework/
│   ├── protocol-test-entry.cpp         # 唯一的完整 Treeland 入口
│   ├── test-accounts-service.*         # 临时 AccountsService 模拟
│   ├── client-connection.*          # C ABI、registry/bind、disconnect
│   ├── server-bridge-api.h          # C client 调用 compositor 线程的接口
│   ├── test-dconfig-service.*          # 临时 D-Bus 与 DConfig 模拟（含子进程回收）
│   ├── test-environment.*              # 各 target 共用的启动序列与失败上报
│   └── server-bridge.*          # headless output、wl_shm 等 server helpers
├── INDEX.md                            # 可观察契约、覆盖边界与审计
├── protocol-specification-template.md  # 新协议说明模板
└── treeland-<protocol>/                # 协议的 C client、C++ setup 和契约文档
```

每个协议 target 通常包含：

1. `setup.cpp`：C++ fixture。只连接生产模块、创建必要 headless output，并导出很小的 C ABI
   snapshot/read helper；不得替代被测协议直接写业务结果。
2. `treeland-<protocol>.c`：纯 C client。bind global、创建资源、发 XML request、接 listener
   event，并在 request 后断言 client event 或经 bridge 读到的生产状态。
3. `*.h`：client 与 fixture 共用的 POD 状态结构，避免跨线程共享 Qt 对象。
4. `CMakeLists.txt`：使用 `treeland_add_protocol_test()` 注册独立 CTest target。

每个 target 对应一个 QTest `protocol()` 场景。C client 内的具名步骤可以共享同一个 Wayland
连接、resource 和生产状态；它们不是天然可独立执行的 QTest data row。需要进程隔离的独立
场景应拆为新的 protocol target，而不是依赖 QTest 在同一 compositor 进程中重置状态。

## 新测试的验收清单

1. 先从 XML 列出 request 与 event；区分正常路径、错误路径、`since` 版本边界和 destroy。
2. 所有 case 使用统一入口；按资源、生产集成、端到端或渲染层级选择相应的可观察结果。
3. 客户端必须实际调用被测 request；对 event 断言 payload，不能只安装空 listener。
4. E 级测试必须读取真实生产对象或最终客户端效果；fixture 直接发 event 只能证明 P/I。
5. 只以 configure、roundtrip、signal、event、model change 或 future completion 同步。
6. 在对应协议规范和 `README.md` 的 XML 审计表中记录新增覆盖和剩余边界。
7. 客户端失败用 `TEST_CHECK()`/`TEST_ERROR()` 报告（自动带 `file:line`），入口会把这些报告放进
   `QFAIL` 信息，CI 日志 `***Failed` 之后即可看到；`QTest::qExec` 之前的失败用
   `TestEnvironment::reportSetupFailure()` 输出 `SETUP FAIL:`。报告已经打印过一次，同一行诊断
   不要再 `printf()`，纯打印（进度、`[PASS]` 行）用 `TEST_LOG()`。客户端因环境不具备而跳过时
   用 `TEST_SKIP()`：它打印原因并返回 77，CTest 报 `SKIP`，不要用 `TEST_ERROR()` 记录后 `return 77`
   （那样既是失败报告又要跳过）。默认日志只保留 warning 以上，
   `TREELAND_TEST_VERBOSE=1` 恢复全部日志（含 D-Bus/DConfig 守护进程输出）。
