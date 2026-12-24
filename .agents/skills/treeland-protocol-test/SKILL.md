---
name: treeland-protocol-test
description: "在 `tests/protocols` 下新增、扩展、重构或调试 Wayland 协议测试：C 版客户端与 fixture 契约、`treeland_add_protocol_test` CMake 注册、可观察证据的断言写法、CTest 执行与 skip 处理。在创建协议测试目录与 `setup.cpp`、实现 `protocol_test_run()`、用 `client_connect`/`client_bind`/`invoke_on_server_thread`、排查 ctest 超时或残留后台进程时使用。协议实现见 `treeland-protocol` 或 `treeland-protocol-upstream`。"
---

# Wayland 协议测试

> **铁律**：断言必须来自真实 C 客户端事件或可观察的生产对象状态。mock、换成 C++ 客户端、"没崩溃" 都不算证据。

## 目标
用 C 版 Wayland 客户端跑通真实的 Treeland 服务端路径。不要用 mock、也不要换成等价的 C++ 客户端，去替代协议请求、客户端事件或生产状态。

## 先读
1. `tests/protocols/README.md`
2. `tests/protocols/framework/README.md`
3. 目标协议的 `README.md`、XML、`CMakeLists.txt`、`setup.cpp` 与 C 客户端
4. `tests/protocols/framework/ProtocolTest.cmake`

若属于协议实现工作，再按需选一个实现类 skill：

- Treeland 自有 `treeland_*` XML 或 `QtWaylandServer::*`：`treeland-protocol`
- standard/ext/unstable/wlroots 协议封装：`treeland-protocol-upstream`

## 新增测试

- [ ] 建目录 `tests/protocols/<protocol-name>/`，含 `CMakeLists.txt`、`setup.cpp`、`<protocol-name>.c`（C 客户端）
- [ ] 写 `treeland_add_protocol_test(...)`（模板见下）
- [ ] 在 `tests/protocols/CMakeLists.txt` 里 `add_subdirectory(<protocol-name>)`
- [ ] 在 C 客户端实现 `protocol_test_run()`，并断言真实客户端事件或可观察的生产结果（见「Fixture 与客户端契约」「测试形态与证据」）
- [ ] 覆盖或剩余边界有变化时，更新该协议目录的 `README.md` 与 `tests/protocols/INDEX.md`
- [ ] `cmake --preset default` 后跑 `ctest --test-dir build -R '^test_<name>$' -V`

目录结构：

```text
<protocol-name>/
├── CMakeLists.txt
├── setup.cpp
└── <protocol-name>.c             # C Wayland 客户端
```

在 `tests/protocols/CMakeLists.txt` 中注册该目录，然后使用共享的 CMake helper：

```cmake
treeland_add_protocol_test(
    NAME example_v1
    XML "${TREELAND_PROTOCOLS_DATA_DIR}/example-v1.xml"
    SETUP "${CMAKE_CURRENT_SOURCE_DIR}/setup.cpp"
    CLIENT "${CMAKE_CURRENT_SOURCE_DIR}/example-v1.c"
)
```

`NAME` 用下划线分隔；CMake target 是 `test_<name>`（`-` 会转成 `_`，见 `ProtocolTest.cmake`）。生成的客户端头文件名由 `XML` 推导；include `<xml-basename>-client-protocol.h`，不要猜或复制别的生成文件名。需要依赖其他协议 XML 时用 `EXTRA_XMLS`，helper 会为 `XML` 和每个额外 XML 都生成客户端绑定。

## Fixture 与客户端契约
用现有生产对象实现 fixture 钩子：

```cpp
void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);
}
```

- 不要重复注册 Treeland 启动路径已经提供的 global。
- Accounts fixture 中的 UID 必须在 NSS 中实际存在；真实 DConfig 服务会独立校验目标 UID，仅在 Accounts mock 中声明用户无法通过该校验。配置 setter 异步执行时，发送依赖该配置的协议请求前应确认服务端读回值及生成类属性均已同步。
- 只有在 fixture 需要检查已存在的服务端接口时才用 `find_server_interface<T>(server)`；并断言该生产对象确实存在。
- 请求需要客户端可绑定的 `wl_output` 时，添加 headless output。
- 在 C 客户端中实现 `int protocol_test_run(const char *socket_name);`。
- registry 与连接使用 `client_connect()`、`client_bind()`、`client_disconnect()`。
- 客户端代码只允许 C、`wayland-client` 与 scanner 生成的 C API；不要 include Qt 或 Treeland 的 C++ API。
- 客户端失败一律经 `client-connection.h` 报告：条件用 `TEST_CHECK(expr)`（失败时记录 `file:line: check failed: expr` 并返回 0），自由文本用 `TEST_ERROR(fmt, ...)`（同样带 `file:line`）；各 client 的 `test_fail()` 内部就是 `TEST_ERROR("[FAIL] %s -- %s", name, message)`，所以登记到 `ctx->results` 的用例失败会自动带位置。报告同时会打印到 stderr，同一行诊断不要再 `printf()` 一次；纯打印（`[PASS]` 等进度行）用 `TEST_LOG(fmt, ...)`。环境不具备而跳过时用 `TEST_SKIP(fmt, ...)`：打印原因并返回 77，CTest 报 `SKIP`；禁止先 `TEST_ERROR()` 再 `return 77`，那会同时留下失败报告和跳过结果。不要直接 `fprintf(stderr, ...)` 后静默 `return 1`：入口 `protocol()` 用 `QFAIL` 把记录下的报告作为失败信息，没有报告时只能输出 `protocol client returned N without a report`，CI 日志中 `***Failed` 之后（`--output-on-failure`）能看到的失败原因也只有这些行。
- `invoke_on_server_thread()` 只用于读取生产状态，或注入没有对应客户端请求的定向 fixture 激励。绝不用它伪造请求结果。

## 测试形态与证据
- 每个语义用例都要有名字。发出请求后用 roundtrip、指定事件、信号、模型变化或 future 完成来同步；不要用随意 sleep 或跨用例的状态机。
- 命名为 `dispatch` 的用例只能证明可分发，不能证明业务语义覆盖。
- 有依赖关系的步骤放在同一个 `protocol()` 用例和同一条 Wayland 连接里。只有能从新连接重新开始的场景才拆分。
- 断言客户端事件载荷或可观察的生产结果。“没崩溃”不算成功，headless 输入与渲染用例尤其如此。
- 覆盖范围或剩余边界变化时，更新该协议目录的 `README.md` 与 `tests/protocols/INDEX.md`。

## 验证
`tests/protocols/` 整棵树只在 `BUILD_TESTING`（默认 `ON`）时构建。`debian/rules` 不再传这个选项，所以 deb 构建会在 `dh_auto_test` 阶段串行跑整套测试（`DEB_BUILD_OPTIONS=nocheck` 仍可跳过）；测试依赖因此必须是无条件 `Build-Depends`，`apt-get build-dep` 不带 build profile 就能装齐（`debian/control` 里没有任何 `<pkg.*>` profile 标记）。CI 侧：`.github/workflows/treeland-deepin-build.yml` 在容器里跑 `dpkg-buildpackage -uc -us -b`，因此同样会跑测试（容器 `--shm-size=256m`，实测峰值约 39 MB）；`.github/workflows/treeland-archlinux-build.yml` 用 `ci` preset 配置构建后跑 `ctest --preset ci`（该 test preset 已设 `outputOnFailure: true`，等价于显式 `--output-on-failure`）。两者失败用例的输出都紧跟在 `***Failed` 行之后，失败原因只看控制台日志，不上传 artifact。不开 `--repeat`，避免重跑通过掩盖 flaky。测试日志默认只保留 warning 及以上，排查时在本地设 `TREELAND_TEST_VERBOSE=1` 重跑以获得完整日志。`TREELAND_ENABLE_GPU_PROTOCOL_TESTS`（DMA-BUF 渲染器）和 `TREELAND_ENABLE_UINPUT_PROTOCOL_TESTS` 默认 `OFF`，对应可选用例不注册到 CTest；开启 uinput 测试后，没有 `/dev/uinput` 写权限或可用 `dde-seatd` 时运行时 skip。`DISABLE_XWAYLAND=ON` 时不构建或注册 xwindow-control 测试。

新增目录或修改 preset 后重新 configure：

```bash
cmake --preset default
```

通过 CTest 构建并运行指定目标，例如：

```bash
cmake --build --preset default --target test_treeland_keyboard_state_notify_unstable_v1
ctest --test-dir build --output-on-failure \
  -R '^test_treeland_keyboard_state_notify_unstable_v1$'
```

测试入口默认设置 `QT_LOGGING_RULES="*.debug=false;*.info=false"`，并把 `dbus-daemon`、`dde-dconfig-daemon` 的输出丢到 `/dev/null`，只留 warning 以上。需要完整日志时设 `TREELAND_TEST_VERBOSE=1`（或自己设 `QT_LOGGING_RULES`），再加 `-V` 查看合成器与 Wayland 日志。`main()` 在 `QTest::qExec` 之前失败时必须用 `TestEnvironment::reportSetupFailure()`（`tests/protocols/framework/test-environment.h`）打印 `SETUP FAIL: <步骤>`，不要静默 `return 1`。运行整组：

```bash
ctest --test-dir build --output-on-failure -L protocols
```

部分用例按设计会 skip（没有 `/dev/uinput`、没有 GPU、没有 D-Bus 服务）。CTest 把这种情况记为退出码 `77` 或 `SKIP   :` 行，二者都在 `tests/protocols/framework/ProtocolTest.cmake` 中配置；skip 不算覆盖。报告某个场景通过之前，先看 `-V` 输出。

优先用 CTest 而不是直接启动测试可执行文件，因为 CTest 会提供 headless 后端、渲染器、超时与 skip 环境。

`ProtocolTest.cmake` 通过 `ENVIRONMENT_MODIFICATION` 设置 `QT_NO_XDG_DESKTOP_PORTAL=1`，禁用 Qt 的 portal 集成；fixture 覆盖 `ENVIRONMENT` 不影响该设置。修改后需重新 configure，更新 CTest 配置。

保留 `test-dconfig-service` 的独立进程组和 `stop()` 整组终止逻辑，不要改回只终止单个 PID 或只按 PPID 回收；机制见 `tests/protocols/framework/README.md`。

排查残留：

```bash
# 1. 隔离总线与 DConfig 进程
ps -eo pid,ppid,pgid,etimes,args | grep -E 'unix:abstract=treeland-protocol-test|dde-dconfig-daemon -p /tmp/treeland-protocol-dconfig'

# 2. DConfig 临时目录（调用 stop() 后应被清理）
find /tmp -maxdepth 1 -name 'treeland-protocol-dconfig-*'
```

若 QTest 全部 PASS、测试进程已退出，但 CTest 仍超时，先确认生成的 CTest 配置包含上述设置，再检查是否有后台服务持有输出管道。不要将这种后台进程残留误判为协议失败，或用增加 timeout、标记 skip 掩盖问题。
