# Treeland 表面堆叠、可见性与根级 UI 架构

> 日期：2026-12-30  
> 状态：当前实现设计说明（描述现有行为与内部模型，不包含迁移计划）  
> 覆盖范围：表面堆叠架构重构与后续策略/排布/生命周期硬化演进（见第 13 节）  
> 第 2 节的设计目标、非目标、约束与取舍合并自原《窗口堆叠与容器解耦设计》。

## 如何阅读本文

- **第一次接触**：先看第 1 节「一页速览」和第 3 节「总体架构」，建立全局图景。
- **要改堆叠/层级**：重点看第 4、5 节，并对照第 10 节「关键不变量」。
- **要改可见性、锁屏或输入**：看第 6 节。
- **要改 layer-shell、输出或热插拔**：看第 7 节。
- **要加根级 UI 或排查线上问题**：看第 8、11 节。
- **想了解各阶段演进脉络**：直接跳到第 13 节。

---

## 1. 一页速览

Treeland 把原先绑在 QQuickItem 父子关系上的几件事拆成了独立维度：

1. **逻辑归属**：窗口属于哪个 session、workspace、output，由普通字段和模型维护，**不再由绘制父项表达**。
2. **绘制层级**：所有顶层 `SurfaceWrapper` 都直接挂在唯一的 `RootSurfaceContainer` 下；跨层顺序由 `StackingLayer` 的全局步长 z 决定，同层顺序由 `StackingOrder` 决定。
3. **堆叠顺序**：`StackingOrder` = 每层请求顺序（`StackingBaseOrder`）+ 声明式父子约束（`StackingConstraints`），最终顺序由纯函数派生并懒缓存。
4. **QtQuick 同步**：堆叠表修改立即生效；真正重排 `QQuickItem::stackAfter()` 与发信号被 `StackingUpdateTransaction` 合并到最外层同步 flush。
5. **可见性与输入**：由 `surfacepolicy.h` 的 `constexpr` 纯函数统一派生，`SurfacePolicyCoordinator` 负责监听状态并写回表面字段。
6. **layer-shell 排列**：每个 `SessionOutput` 独立维护 work area，按确定的 `LayerArrangeKey` 排序，由 `LayerShellArrangeCoordinator` 两阶段 flush。
7. **根级 UI**：`RootUiSpec` 是固定角色 z 值的唯一真源，`RootUiRegistry` 跟踪存活实例并暴露给 `treeland-debug`。

```text
                        ┌─────────────────────────────────────┐
                        │           WaylandServer             │
                        └───────┬─────────────────┬───────────┘
                                │ owns            │ owns
              ┌─────────────────▼──────┐   ┌──────▼────────────────────┐
              │ SurfacePolicyCoordinator│   │ LayerShellArrangeCoordinator│
              │ 可见性 / 锁屏 / 输入门控  │   │ 跨会话排布 + 两阶段 flush   │
              └─────────────┬───────────┘   └──────────────┬────────────┘
                            │ 写策略字段                   │ 调度 SessionOutput/Output
┌───────────────────────────▼──────────────────────────────▼────────────┐
│                    RootSurfaceContainer (QQuickItem)                  │
│  所有顶层 SurfaceWrapper 的唯一绘制父项；场景根                          │
│  ├─ StackingOrder（BaseOrder + Constraints → Derived）                 │
│  ├─ StackingUpdateTransaction（脏 band 合并，最外层同步 flush）          │
│  ├─ RootUiRegistry（根级 UI 规范表 + 存活实例）                         │
│  ├─ SurfaceListModel / SeatSurfaceManager                              │
│  └─ 顶层 SurfaceWrapper / 根级 UI QQuickItem / EdgeTilePreview          │
└────────────────────────────────────────────────────────────────────────┘
```

### 核心概念速查

| 名称 | 一句话职责 | 主要位置 |
|---|---|---|
| `StackingLayer` | 17 个视觉层；枚举值即全局 z（`band * 100`） | `src/core/stackingorder.h` |
| `deriveStackingLayer()` | 从正交状态纯函数派生一个表面的有效层 | `src/core/stackingorder.h` |
| `StackingBaseOrder` | 每个 band 内按请求顺序保存的条目桶 | `src/core/stackingorder.h/.cpp` |
| `StackingConstraints` | 声明式 `parent < child` 约束，支持先登记后入场 | `src/core/stackingorder.h/.cpp` |
| `computeDerivedStackingOrder()` | 按层升序、对每层父子森林做先序遍历的纯函数 | `src/core/stackingorder.cpp` |
| `StackingOrder` | 对外统一门面，持有 base + constraints + 派生缓存 | `src/core/stackingorder.h/.cpp` |
| `StackingUpdateTransaction` | 嵌套事务、脏 band 合并、有界重入、同步 flush | `src/core/stackingorder.h/.cpp` |
| `RootSurfaceContainer` | 唯一场景根；负责表面注册、堆叠、输出归属、根级 UI | `src/core/rootsurfacecontainer.h/.cpp` |
| `SurfacePolicyCoordinator` | 监听模式/会话/锁屏变化，刷新表面策略字段 | `src/core/surfacepolicycoordinator.h/.cpp` |
| `surfacepolicy.h` | 无 QtQuick/Wayland 依赖的纯策略函数 | `src/core/surfacepolicy.h` |
| `RootUiSpec` / `RootUiRegistry` | 根级 UI 的 z 规范表与存活实例表 | `src/core/rootuiregistry.h/.cpp` |
| `LayerArrangeKey` / `LayerArrangeTransaction` | layer-shell 稳定排序键与事务状态机 | `src/session/layershellarrange.h` |
| `LayerShellArrangeCoordinator` | 跨 session/output 的两阶段排列协调器 | `src/session/layershellarrangecoordinator.h/.cpp` |
| `SessionOutput` | 某个 session 在某个物理输出上的表面列表与 work area | `src/session/sessionoutputmanager.h/.cpp` |
| `SurfaceWrapper` | 一个顶层表面的全部状态：归属、可见、输入、层级、动画 | `src/surface/surfacewrapper.h/.cpp` |

---

## 2. 设计动机与关键取舍

旧模型用「`SurfaceContainer` 树 + 每个容器一个 z」同时表达层级与逻辑归属。结果是：窗口想换一层，就得换一个 QQuickItem 父项，而换父项会顺带改变 workspace 归属、焦点历史和输入路径。典型触发场景包括：

- `xdg-toplevel-tag` 把窗口提升为 `privileged-overlay`，但它仍要参与工作区焦点回落；
- 截图/录屏的 capture mask 需要压过普通窗口和 layer-shell；
- X11 的 `above` 窗口必须留在普通窗口体系内，不能脱离工作区逻辑；
- `DockPreview` 要与任务栏同坐标系，但视觉层级要在 `Popup` 层。

因此本次重构围绕以下问题展开：

| 旧问题 | 后果 | 新机制 |
|---|---|---|
| 视觉父项同时决定层级和归属 | 换层 = 换父项，连带改动逻辑归属与焦点 | 场景扁平化 + 逻辑字段解耦 |
| 每个容器各自维护局部 z | 跨容器 z 不可比较，层级语义分散 | 显式 `StackingLayer` + 全局步长 z |
| 同层顺序依赖 `childItems()` 下标和临时覆写 | popup/transient/动画顺序脆弱 | `StackingOrder` 显式顺序 + 声明式父子约束 |
| 每次 restack 改写多个 wrapper 的 z | `zChanged` 信号风暴、绑定重算 | 层间 z 固定；同层只同步插入顺序；事务合并 |
| 可见性/锁屏/输入规则散落在调用点 | 工作区、锁屏、会话切换组合下状态不一致 | 纯策略函数 + `SurfacePolicyCoordinator` |
| layer-shell 排列依赖映射先后 | 同层全宽面板的 work area 不确定 | `LayerArrangeKey` 稳定排序 + 协调器 |
| 根级 UI 各自 `setZ()` | z 值漂移，难以诊断 | `RootUiSpec` 唯一真源 + `RootUiRegistry` |

**关键约束：QtQuick 的绘制顺序先按 `z`，同 `z` 再按 `childItems` 插入顺序。**  
因此模型分成两层：跨 band 用固定 z 保证严格有序；同 band 内所有 wrapper 共享同一 z，靠 `StackingOrder` 派生顺序并通过 `stackAfter()` 调整插入顺序。这样切换焦点只需要重排一个 band，不会让所有窗口的 z 都发生变化。

> 取舍：不采用 KWin 式 `slot * 16` 的全局唯一数值 z。Treeland 使用 QtQuick，重写大量 `z` 会触发 QML 绑定和 `paintOrderChildItems()` 失效；固定 `band * 100 + subOffset` 既保留跨层严格顺序，也给同层辅助项留出子槽位。

### 2.1 目标

- 窗口的堆叠层级由显式数据（层级 + 带内顺序）决定，不再由 QQuickItem 的 parent 决定。
- 改变堆叠层级不改变窗口的 workspace 归属、激活历史、output 归属和焦点能力。
- 普通窗口、layer-shell、popup、特殊 overlay、capture、锁屏进入同一套层级定义，不再为单个场景新增容器。
- 保留用户可感知行为：窗口可见性/焦点/动画/输入命中，多会话隔离，`treeland-debug` 的窗口与层级可诊断性。
- 现有测试断言视为可随新模型改写的校验，不是必须原样通过的契约（见 2.5）。

### 2.2 非目标

- 不改动 Wayland 协议本身（`treeland_dde_shell_surface_v2.role`、`xdg_toplevel_tag` 的取值与语义保持不变）。
- 不重写工作区切换动画的视觉效果；只保证解耦后动画仍能工作。
- 不把 `WorkspaceModel` 的成员模型或 `SurfaceListModel` 数据模型换掉。
- 不处理多 seat 焦点策略的既有 TODO。
- 后续如需调整只做增量修正，不再改变堆叠模型。

### 2.3 反目标

- 不能因为堆叠改造让焦点回落重新依赖「窗口当前在哪个 QQuickItem 下」。
- 不能引入第二套与现有 `SurfaceRole` / `alwaysOnTop` 并行的层级概念而不合并。
- 不能破坏多会话隔离：非活动会话的窗口不能因为扁平化而漏渲染或抢焦点。

### 2.4 约束

- C++20 + Qt6；保持 diff 最小，不做无关重构。
- `src/core/shellhandler.cpp`、`src/surface/surfacewrapper.cpp` 是主要改动面；waylib 的
  `WOutputRenderWindow::paintOrderItemList()` 依赖 QtQuick 的 `paintOrderChildItems()`
  （按 z 再按插入顺序），不能假设它理解新的层级概念。
- 协议测试与单元测试会直接观察 `SurfaceWrapper::z()`、`parentItem()->childItems()`。
  这些断言可以随新模型改写，但要为每条改写后的断言补等价的新证据。

### 2.5 已定的取舍

以下六条是本设计的前提：

1. **测试不是硬约束，`z()` 值整体重构。** 不为旧断言造兼容面；旧断言改为针对新的
   `StackingLayer` + 堆叠序表的等价断言。
2. **会话隔离允许改成逐窗口状态。** 不再要求保留「整组 `setEnabled(false)` /
   `setVisible(false)`」语义等价；改为会话切换时遍历该会话窗口设置
   enabled/visible/rendering。
3. **全局步长 z 取代局部 z。** 旧 `ContainerZOrder` 与每容器局部 z 已删除。
4. **扁平化与逻辑解耦合并推进。** 不保留「容器树还在、只改表内 band 而不搬容器」的中间态——
   未扁平化前跨容器绘制顺序仍由容器 `z()` 决定，单独改 band 不会产生正确的视觉效果。
5. **非视觉逻辑容器改为纯 QObject，UI 视图独立挂到 root。** `Workspace` / `SessionWorkspace` /
   `LockScreen` 等不再充当 wrapper 宿主；所有顶层 `SurfaceWrapper` 的唯一绘制父项是
   `RootSurfaceContainer`。承载 UI 的视图（WorkspaceSwitcher、TaskSwitcher、DockPreview、
   锁屏视图、截图选择器视图等）作为独立 `QQuickItem` 挂到 root，并按需设置显式 band。
6. **统一按 `StackingLayer` 分配全局 z。** 协议测试和 `treeland-debug` 的层级输出改为
   「层名 + 层号 + 逻辑归属（workspace/session/output）」语义，不保留旧契约兼容面。

---

## 3. 总体架构

### 3.1 五类职责

| 职责 | 关注问题 | 主要承担者 |
|---|---|---|
| 逻辑归属 | 属于哪个 session/workspace/output | `Session`、`WorkspaceModel`、`Workspace`、`SessionOutput`、`SurfaceWrapper` 字段 |
| 堆叠层级 | 画在哪一层、同层谁前谁后 | `StackingLayer`、`StackingOrder`、`RootUiRegistry` |
| 可见性与输入 | 是否显示、是否可交互、能否激活 | `surfacepolicy.h`、`SurfacePolicyCoordinator`、`FocusController` |
| 输出排布 | layer-shell 几何与独占区 | `LayerArrangeKey`、`SessionOutput`、`LayerShellArrangeCoordinator` |
| 场景呈现 | 实际挂到 QtQuick 树的父子项与插入顺序 | `RootSurfaceContainer`、`SurfaceWrapper`、各根级 UI QQuickItem |

### 3.2 场景对象树

```text
QQuickWindow::contentItem()
├─ RootSurfaceContainer (QQuickItem，唯一表面根)
│  ├─ SurfaceWrapper                    所有顶层 surface（普通窗口、layer-shell、popup、锁屏等）
│  ├─ QQuickOverlay                     RootUiRole::QuickOverlay
│  ├─ LockScreen 根 UI / 登录视图宿主     RootUiRole::LockScreenRoot / LockScreenLoginView
│  ├─ DockPreview                        RootUiRole::DockPreview（每 session）
│  ├─ WorkspaceSwitcher / TaskSwitcher / MultitaskView
│  ├─ CaptureSourceSelector
│  └─ EdgeTilePreview                   动态 z，紧贴被拖拽窗口下方
├─ m_dragSurfaceItem                    光标拖拽层（contentOverlayZ(DragSurface)，Cursor - 1）
├─ WaylandServer::m_fpsDisplay          FPS 调试浮层（contentOverlayZ(FpsDisplay)，Cursor - 2）
└─ Output 的 WOutputItem / m_debugMenuBar 调试菜单栏（per-Output，contentOverlayZ(DebugMenuBar)，Cursor - 3）
```

`Workspace`、`LockScreen`、`SessionWorkspace` 等已改为纯 `QObject`，不再充当 QQuickItem 容器；`SurfaceContainer` 空壳和 `LayerSurfaceContainer` 均已删除。逻辑归属由 `WorkspaceModel`、`SessionOutput` 与 `SurfaceWrapper` 属性维护。

### 3.3 模块协作关系

```text
协议/状态来源                         协调与模型                             场景/呈现
──────────────────────────────────────────────────────────────────────────────────────
ShellHandler addSurface ────────┐
Workspace 可见性/预览 ───────────┼──> SurfacePolicyCoordinator ──> SurfaceWrapper
LockScreen / currentMode ───────┘       (纯策略函数)                 visible / enabled
                                                                      inputAllowed

SurfaceWrapper::stackToLast ────┐
setLayer / add/remove surface ───┼──> StackingOrder（同步改表）
父窗口/子表面变化 ───────────────┘        │ markBandDirty(old/new)
                                            ▼
                                   StackingUpdateTransaction
                                            │ 最外层同步 flush
                                            ▼
                                   RootSurfaceContainer::syncStackingBand
                                   （只对 dirty band 执行 stackAfter）

WLayerSurface 属性 / Output 增删 ──> LayerShellArrangeCoordinator
Output 配置发布 / 表面迁移 ─────────>   ├─ LayerArrangeTransaction
                                          └─ 两阶段 flush
                                             ├─ Phase 1: SessionOutput 排列
                                             └─ Phase 2: Output work area 发布
```

### 3.4 逻辑归属与视觉父项分离

```text
逻辑归属（普通字段 / 模型边，不参与绘制）        视觉呈现（QtQuick 对象树）
────────────────────────────────────────      ──────────────────────────────────
Session ──owns──> SurfaceWrapper               RootSurfaceContainer   ← parentItem()
Workspace/Model ──lists──> SurfaceWrapper        ├─ SurfaceWrapper   z = band * 100
Output ──ownsOutput()──> SurfaceWrapper          ├─ SurfaceWrapper   z = band * 100
SurfaceWrapper.parentSurface() ──> 父 wrapper    └─ RootUiItem       z = RootUiSpec

改字段 / 换 workspace / 换 session  ──X  不会改变 parentItem()
改 StackingLayer 状态 ──> 重算 z + restackSurface() ──> 换 band 或同 band 重排
```

- 顶层 `SurfaceWrapper` 的 `parentItem()` 永远是 `RootSurfaceContainer`。
- `workspaceId`、`session()`、`ownsOutput()`、`parentSurface()` 等字段只表达逻辑关系，修改它们不会改变视觉父项。
- `SurfaceListModel` 的 `orderIndex` 角色直接查询 `StackingOrder::indexOf()`；wrapper 已离开堆叠表（关闭动画期间或无 server）时返回 `-1`，不再断言。
- 子表面（`m_subSurfaces`）与 `m_parentSurface` 通过 `StackingOrder` 的 parent 约束保持同层分组连续；父窗口升降 band 时通过 `propagateStackingLayerToSubSurfaces()` 级联重算。

---

## 4. 层级体系与全局 Z

### 4.1 `StackingLayer` 全表

`StackingLayer` 的枚举值直接就是 QtQuick 全局 z：`band * 100`。

| # | 层 | z | 典型内容 / 说明 |
|---:|---|---:|---|
| 0 | `Background` | 0 | layer-shell `Background` 层 |
| 1 | `BackgroundDesktop` | 100 | 桌面背景表面（`Background` + `isDesktop`） |
| 2 | `Bottom` | 200 | layer-shell `Bottom` 层 |
| 3 | `NormalAlwaysOnBottom` | 300 | 普通窗口中置底（explicit always-on-bottom） |
| 4 | `Normal` | 400 | 普通窗口 |
| 5 | `NormalAlwaysOnTop` | 500 | 置顶普通窗口（`AlwaysOnTop` 或显式置顶） |
| 6 | `NormalOverlay` | 600 | `Overlay` 角色窗口，或其普通子窗口 |
| 7 | `DesktopUi` | 700 | 根级桌面 UI：工作区/任务切换器、多任务视图 |
| 8 | `LayerTopLaunchpad` | 800 | 启动器（`LayerTop` + `isLaunchpad`） |
| 9 | `LayerTop` | 900 | layer-shell `Top` 层（面板、Dock） |
| 10 | `LayerOverlay` | 1000 | layer-shell `Overlay` 层 |
| 11 | `Popup` | 1100 | xdg/input/X11 popup；`DockPreview` 在 `+10`；IM 候选面板至少在此层 |
| 12 | `Capture` | 1200 | 截图选择器；capture mask 及其子树在 `+10` |
| 13 | `LockScreen` | 1300 | 锁屏 surface / 锁屏根 UI；登录视图宿主在 `+10` |
| 14 | `GlobalOverlay` | 1400 | QtQuick `QQuickOverlay` |
| 15 | `SnapMask` | 1500 | 贴靠/分屏蒙版 |
| 16 | `PrivilegedOverlay` | 1600 | 特权 overlay 窗口（最高层） |

`kAllStackingLayers` 保存 17 个有效层的升序表，并通过两条编译期断言约束：枚举值必须严格等于 `index * 100`，且表必须覆盖每个 `StackingLayer` 值。`stackingLayerIndex()` 从该表派生，避免索引与枚举漂移。

### 4.2 全局 z 与带内子槽位

```cpp
int stackingZ(StackingLayer layer, int subOffset = 0); // Unset 返回 0；其余返回 int(layer) + subOffset
```

同一 band 的辅助项使用 `+10` 子槽位，避免与主层冲突：

| 偏移常量 | 值 | 使用点 |
|---|---:|---|
| `CaptureMaskZOffset` | 10 | capture mask 及其子树（`Capture` 层内，位于 `CaptureSourceSelector` 之上） |
| `LockScreenSurfaceZOffset` | -10 | 锁屏 `WSessionLockSurface` wrapper（`LockScreen` 层内，位于 `LockScreenRoot` 之下） |
| `LockScreenLoginViewZOffset` | 10 | 登录视图宿主，盖住锁屏 wrapper 与 `LockScreenRoot` |
| `DockPreviewZOffset` | 10 | 每 session 的 `DockPreview` |

每个 band 预留 100 个 z 值，子槽位只使用其中很小的偏移；band 之间不会重叠。

```text
同一 band 内的 z 值预算（以 ±10 子槽位为例）：

  Popup     1100 ─┬─ 1100  Popup 主层（xdg / input / X11 popup）
                  ├─ 1110  DockPreview（每个 session，+10）
                  └─ ...
  Capture   1200 ─┬─ 1200  CaptureSourceSelector 主层
                  ├─ 1210  capture mask 及其子树（+10）
                  └─ ...
  LockScreen 1300 ─┬─ 1290  WSessionLockSurface wrapper（-10）
                   ├─ 1300  LockScreenRoot 根宿主（0）
                   └─ 1310  LockScreenLoginView 登录视图宿主（+10）
```

### 4.3 层级派生：`deriveStackingLayer()`

`SurfaceWrapper::stackingLayer()` 不直接读某个容器，而是收集正交状态到 `StackingLayerInputs`，再交给纯函数 `deriveStackingLayer()`。优先级从高到低：

```text
privilegedOverlay ──是──> PrivilegedOverlay (1600)
snapMask          ──是──> SnapMask (1500)
captureMask       ──是──> Capture (1200)
imCandidatePanel  ──是──> max(Popup, parent)       // 不低于 Popup，可继承更高父层
base == Popup     ──是──> max(Popup, parent)       // popup 永远不低于父层
base == Background && isDesktop  ──> BackgroundDesktop
base == LayerTop   && isLaunchpad──> LayerTopLaunchpad
base == Normal    ──是──> 角色修正（见下）
否则              ──> base
```

数据流：来源收集 → 纯函数派生 → 落地到 QtQuick 与堆叠表：

```text
来源字段
  surfaceRole / layer / isDesktop / isLaunchpad / mask 标志 / 父链角色探测
        │
        ▼
StackingLayerInputs（扁平结构体）
  base、overlayRole、alwaysOnTop、alwaysOnBottom、
  isDesktop、isLaunchpad、privilegedOverlay、snapMask、captureMask、
  imCandidatePanel、parent、parentOverlayRole、parentPrivilegedOverlayRole
        │
        ▼
deriveStackingLayer()（纯函数）
        │
        ▼
StackingLayer（缓存于 m_appliedStackingLayer）
        │ 变化时
        ├─> setZ(expectedStackingZ(layer))
        └─> restackSurface() → StackingOrder 换 band
```

`base == Normal` 时的角色修正顺序：

1. 若自身没有 `overlayRole` / `alwaysOnTop` / `alwaysOnBottom`：
   - 祖先链存在 `PrivilegedOverlay` → `PrivilegedOverlay`；
   - 否则祖先链存在 `Overlay` → `NormalOverlay`；
2. 自身 `overlayRole` → `NormalOverlay`；
3. 自身 `alwaysOnTop` → `NormalAlwaysOnTop`；
4. 自身 `alwaysOnBottom` → `NormalAlwaysOnBottom`；
5. 否则保持 `Normal`。

输入来源说明：

| 输入 | 来源 |
|---|---|
| `base` | `sourceStackingLayer()`：xdg/input popup、X11 popup-like → `Popup`；`LockScreen` → `LockScreen`；layer-shell 按协议层映射；其余 `Normal` |
| `isDesktop` / `isLaunchpad` | 桌面背景 / 启动器范围判断 |
| `privilegedOverlay` | `SurfaceRole::PrivilegedOverlay` |
| `snapMask` / `captureMask` / `imCandidatePanel` | 临时场景标志位 |
| `overlayRole` | `SurfaceRole::Overlay` |
| `alwaysOnTop` | `SurfaceRole::AlwaysOnTop`、显式置顶计数或从父窗口继承 |
| `alwaysOnBottom` | 显式置底或从父窗口继承 |
| `parent` | `m_parentSurface->stackingLayer()` |
| `parentOverlayRole` / `parentPrivilegedOverlayRole` | 沿 `m_parentSurface` 祖先链探测 |

派生结果通过 `applyStackingLayer()` 写入两部分：

- `QQuickItem::setZ(expectedStackingZ(layer))`：普通情况就是 `stackingZ(layer)`；capture mask 子树在 `Capture` 层时额外加 `CaptureMaskZOffset`。
- `RootSurfaceContainer::restackSurface(this)`：把 wrapper 插入/移动到对应 band 的堆叠表。

`m_appliedStackingLayer` 缓存上次应用结果，层级和 z 都未变化时直接返回；变化时在 `StackingUpdateBlocker` 中更新表并级联子表面。`ShellHandler` 不再给 xdg popup 写临时 `Popup` 覆写，popup 的层完全由 `deriveStackingLayer()` 的 `max(Popup, parent)` 规则决定。

---

## 5. 堆叠顺序模型

### 5.1 为什么拆成「请求顺序 + 约束 + 派生」

同一 band 内同时存在两类诉求：

- **请求顺序**：用户或代码调用 `raise()`、`lower()`、`insertAbove()`、`insertBelow()` 表达的相对先后；
- **结构约束**：popup/transient 子窗口必须紧跟在父窗口之上，形成连续父子组。

早期版本在每次操作时增量维护父表、下标和子项计数，容易在 `insert`、`setParent`、`setLayer`、跨层回退等路径上出现组不连续、pending 键残留或复用地址继承旧计数的问题。现在把两者分开存储，最终顺序每次由纯函数重算并懒缓存，语义简单且可被随机一致性测试验证。

### 5.2 数据结构

```text
StackingOrder（对外门面）
 ├─ StackingBaseOrder：每 band 一个请求顺序桶 [item, item, ...]
 ├─ StackingConstraints：child -> parent 声明式约束（QPointer 守卫）
 └─ 派生缓存：entries / index / childCounts（懒计算）
        ▲
        └── computeDerivedStackingOrder() 纯函数（按 band 升序 + 父子先序展开）
                │
                │ 表修改后 markBandDirty(old/new)
                ▼
        StackingUpdateTransaction（事务状态机）
                │ 最外层 flush
                ▼
        RootSurfaceContainer::syncStackingBand() ── stackAfter() 写入 QtQuick
```

| 结构 | 职责 | 关键点 |
|---|---|---|
| `StackingBaseOrder` | 每 band 一个 `QList<QPointer<QObject>>` 桶 + 对象到层的哈希 | 只表达请求顺序；`setLayer` 把对象追加到目标 band 尾部 |
| `StackingConstraints` | `child -> parent` 声明式链接，`QPointer` 守卫 | 允许父子早于入表登记；`setParent()` 拒绝成环；`prune()` 清理死亡对象 |
| `computeDerivedStackingOrder()` | 纯派生函数 | 输入 base + constraints，输出升序 `StackingEntry` 列表；可选输出 inversion 列表 |
| `StackingOrder` | 对外门面 | 组合以上两者；懒缓存 `m_derivedEntries`、`m_derivedIndex`、`m_derivedChildCounts`；`m_derivedDirty` 标记失效 |
| `StackingUpdateTransaction` | QtQuick 同步事务状态机 | 脏 band 集合、嵌套计数、flushing 标志、有界重入、`flushCount` |

### 5.3 派生算法

`computeDerivedStackingOrder()` 按 `kAllStackingLayers` 升序处理每个 band：

1. 取该 band 的 base bucket，过滤空 `QPointer` 和重复项；
2. 对每个条目查 `constraints.parentOf(item)`：
   - 若父项也在同一 band，挂到 `childrenOf[parent]`；
   - 否则作为该 band 的根；如果父项已注册在其他 band 且子项层低于父项，记录一条 inversion（实际警告在 `StackingOrder::ensureDerived()` 中按 `child + layer + parent` 去重，只告警一次）；
3. 按 base 顺序遍历根，对每个根做**先序遍历**：先输出父项，再递归输出其子树；子项顺序继承 base 桶中的相对顺序；
4. 遍历使用 `visited` 集合防环；若约束异常成环导致仍有未访问项，防御性地按 base 顺序输出剩余项，保证**不丢项**；
5. 输出完成后填充 `m_derivedIndex` 与 `m_derivedChildCounts`，后续 `indexOf()` / `directChildCount()` 直接查缓存。

**示例**：`Normal` 桶中请求顺序为 `[A, B, C, D]`，约束为 `parent(C)=A`、`parent(D)=A`：

```text
base:        A   B   C   D
constraints: C ──> A
             D ──> A

森林（按 base 顺序）:
A
├─ C
└─ D
B

先序输出: [A, C, D, B]     // 父子组连续，子项在父项之上
```

**跨层约束**：若父项 `P` 在 `Popup`，子项 `C` 在 `Normal`，两者不在同一 band：`C` 作为 `Normal` 的根输出，`P` 在后面的 `Popup` 层输出。跨层顺序由 `StackingLayer` 保证，不因父子约束破坏层序，同时输出一次 inversion 警告提示调用方。

### 5.4 操作语义

所有操作都定义在「层」上：**raise/lower 只在自身 band 内移动，跨 band 请求无效**。

| API | 行为 | 边界 / 说明 |
|---|---|---|
| `insert(item, layer, parent)` | 加入目标 band 尾部；`parent != nullptr` 时登记父约束 | 非法层忽略；重插时 `parent == nullptr` 保留原有父链接，需显式 `setParent(item, nullptr)` 解绑 |
| `remove(item)` | 从 base 移除；清理自身父链接和以它为父的链接 | 子项成为独立项，保留原层与顺序；空指针安全 |
| `setLayer(item, layer)` | 把条目移到目标 band 尾部并更新层 | 层未变化时无操作；变更后旧 band 与新 band 都标记 dirty |
| `setParent(item, parent)` | 登记/替换父约束；`nullptr` 解绑 | 成环（`parent` 是 `item` 的后代）或自身为父时拒绝并返回 false |
| `raise(item)` / `lower(item)` | 在自身 band 的 base 桶中移到最上/最下 | 父项移动会带着其子树作为一个组移动 |
| `raiseChild(item)` / `lowerChild(item)` | 在父项的直接子项组内移到最上/最下 | 父项不在同 band 或未登记父项时退回 `raise/lower` |
| `insertAbove(item, sibling)` / `insertBelow(item, sibling)` | 把 `item` 放到 `sibling` 之后/之前 | 仅同 band 生效；同父时直接 `moveAfter/moveBefore`；不同父时以 `sameLayerGroupRoot(sibling)` 为锚点，尊重 sibling 的整组位置；跨层返回 false |
| `clear()` | 清空 base、约束、派生缓存和告警记录 | 用于销毁/测试 |
| `prune()` | 清理 base 与约束中的空 `QPointer` | 变更入口会按需触发；派生缓存随之失效 |

`moveAfter/moveBefore` 找不到目标时只输出警告并返回 false，不会把 item 从桶中丢掉。

### 5.5 事务与 QtQuick 同步

**核心原则：堆叠表同步修改，查询和递归逻辑立即可见最新结果；只有影响 QtQuick 场景的重排和信号被事务合并。**

```text
业务入口（add/remove/raise/lower/setLayer/setParent/输出移除/锁屏批量刷新…）
        │
        ▼
StackingUpdateBlocker（可嵌套，RAII）
        │  1. StackingOrder 表已同步修改：indexOf()/ordered() 立即看到新结果
        │  2. markBandStackingDirty(oldBand) / markBandStackingDirty(newBand)
        │  3. 若没有未结束的 blocker，立即触发 flush
        ▼  最外层析构 → end() → flush()
StackingUpdateTransaction::flush()
        │  - 最多 8 轮重入 pass；超限后保留 pending 并经溢出回调异步重驱
        │  - 每轮取出脏 band + fullDirty 标志，flushCount++
        ▼
RootSurfaceContainer::onFlushStackingUpdates()
        │  - fullDirty: 按 kAllStackingLayers 顺序同步所有 band
        │  - 否则按 stackingRank 升序同步每个 dirty band
        ▼
syncStackingBand(band)
        │  - desired = orderedInLayer(band) 中 parentItem() == root 的 wrapper
        │  - 与当前 childItems 中的 wrapper 序列比较
        │  - 已一致：只调用 restackAuxiliaryItems()（动画/辅助项相对位置）
        │  - 不一致：按 desired 顺序用 QQuickItem::stackAfter() 串起来
        ▼
与 m_lastFlushedOrder 比较
        │  - 只有最终顺序真正变化才 emit stackingOrderChanged()
```

嵌套 blocker 的合并过程：

```text
时间 ─▶
Outer blocker begin            depth=1   dirty={}                堆叠表已同步修改
  insert(A, Normal)            markBandDirty(Normal)             dirty={Normal}
  setLayer(B, Popup)           markBandDirty(Normal, Popup)      dirty={Normal, Popup}
  Inner blocker begin          depth=2   不 flush
  Inner blocker end            depth=1   仍不 flush
Outer blocker end              depth=0   → flush 一次
  syncStackingBand(Normal) → syncStackingBand(Popup)    // 按 stackingRank 升序
```

关键细节：

- **嵌套合并**：`StackingUpdateBlocker` 在 `RootSurfaceContainer` 的 `addSurface()`、`removeSurface()`、`restackSurface()`、包装器重挂、输出移除、锁屏可见性批量刷新等入口使用；嵌套场景只会在最外层 flush 一次。
- **只同步脏 band**：band 之间的全局 z 由 `StackingLayer` 固定，不需要重写每个 wrapper 的 z。切换焦点或调整同层顺序只影响一个 band 的插入顺序。
- **辅助项不丢**：窗口动画、`LaunchpadCover`、`EdgeTilePreview` 等辅助项可能夹在 wrapper 之间；即使 wrapper 序列已一致，也会刷新辅助项相对目标的位置（动画统一紧贴目标之上，`LaunchpadCover`/`EdgeTilePreview` 紧贴目标之下且同 band）。
- **信号去重**：`m_lastFlushedOrder` 保存上次 flush 后的最终顺序，只有快照不同才发 `stackingOrderChanged`。
- **事务状态机**：`StackingUpdateTransaction` 支持 `begin()/end()`、`markBandDirty()`、`markFullDirty()`、`flush()`、`isBlocked()`、`isFlushing()`、`blockDepth()`、`hasPendingWork()`、`flushCount()`。`RootSurfaceContainer` 的 `beginStackingUpdate()/endStackingUpdate()` 已收为私有，外部统一通过 `StackingUpdateBlocker` 使用。

### 5.6 缓存、清理与查询

- `entries()` / `ordered()` / `orderedInLayer()` / `indexOf()` / `directChildCount()` 首次调用时触发 `ensureDerived()`，之后命中缓存。
- 修改类操作只置脏标记，不立即重算派生列表（除非随后有查询或 flush 读取）。
- 对象销毁通过 `QPointer` 自动置空；`prune()` 清理 base 和 constraints 中的空项并置脏。`StackingOrder::clear()` 同时清空 base、constraints、派生缓存、告警记录和脏标记。
- inversion 警告使用 `m_warnedInversions` 记录当前活跃告警，只在 `child + childLayer + parent` 组合新出现时告警，避免重复刷日志。

---

## 6. 可见性与输入策略

### 6.1 纯函数 + 协调器

`src/core/surfacepolicy.h` 是 header-only 的 `constexpr` 纯策略层，不依赖 QtQuick/Wayland，所有分支可被 `test_surface_policy` 直接枚举验证。`SurfacePolicyCoordinator` 负责三件事：

1. 监听状态变化（当前模式、活动会话、锁屏可用性、锁屏 UI 显隐）；
2. 在显式调用点刷新单个表面、某个 `WorkspaceModel` 或全部根表面；
3. 通过 `RefreshBlocker` 合并批量 `refreshAll()`。

```text
状态输入 ──> SurfacePolicyCoordinator::refreshSurface(surface)
                 │
                 ├─ computeHiddenByWorkspace() ──> setHideByWorkspace()
                 ├─ computeLockScreenPolicy()  ──> setHideByLockScreen() / setHiddenByLockScreen()
                 └─ computeSurfaceModeInputAllowed() ──> setInputAllowed()
```

### 6.2 可见性推导

`SurfaceWrapper::expectedVisible()` 收集 `SurfaceVisibilityInputs` 后调用 `computeSurfaceVisible()`：

```text
visible = !aboutToRemove
       && renderingEnabled
       && !(hiddenByWorkspace && !showOnAllWorkspace && !previewing)
       && !(minimized && !previewing)
       && (mapped || splashVisible)
       && socketEnabled
       && !(hiddenByShowDesk && !previewing)
       && !confirmHideByLockScreen
       && !hiddenByLockScreen
       && hasInputPopupParent
```

所有条件同时为真才可见：

```text
aboutToRemove == false ─────────────────────────────────┐
renderingEnabled == true ───────────────────────────────┤
!(hiddenByWorkspace && !showOnAllWorkspace && !previewing) ┤
!(minimized && !previewing) ────────────────────────────┤
mapped || splashVisible ────────────────────────────────┤
socketEnabled ──────────────────────────────────────────┼── AND ──> expectedVisible()
!(hiddenByShowDesk && !previewing) ─────────────────────┤
!confirmHideByLockScreen ───────────────────────────────┤
!hiddenByLockScreen ────────────────────────────────────┤
hasInputPopupParent ────────────────────────────────────┘
```

| 输入 | 来源 / 说明 |
|---|---|
| `aboutToRemove` | 包装器进入销毁流程 |
| `renderingEnabled` | 会话场景是否渲染该表面 |
| `mapped` / `splashVisible` | 协议 mapped 状态；预启动 splash 的纯可见状态 |
| `minimized` | 最小化状态 |
| `previewing` | 任务栏悬停预览：仅旁路 `hiddenByWorkspace`、`minimized` 与 `hiddenByShowDesk` 三项，绝不旁路锁屏、非活跃会话或禁用 socket |
| `hiddenByWorkspace` | 由 coordinator 按工作区 model 可见性写入的**潜在隐藏状态** |
| `showOnAllWorkspace` | 显式跨工作区标志或 `workspaceId == ShowOnAllWorkspaceId` |
| `hiddenByShowDesk` | 显示桌面隐藏标志（`true` = 被 show-desktop 隐藏） |
| `socketEnabled` | 所属会话 socket 是否启用 |
| `confirmHideByLockScreen` | layer 映射通道的隐藏确认状态 |
| `hiddenByLockScreen` | 纯标志锁屏隐藏 |
| `hasInputPopupParent` | InputPopup 必须有有效父表面（非 InputPopup 恒为 true） |

`expectedVisible()` 与 `updateVisible()` 已分离：前者只计算期望值；后者在 `aboutToRemove` 时直接返回（允许关闭动画继续采样当前 wrapper），否则执行 `setVisible(expectedVisible())`。预启动 splash 有专门处理：纯 splash 不依赖其子项的有效可见性，避免「隐藏父项连带隐藏子项，之后无法恢复」的陷阱。

### 6.3 工作区隐藏与 `showOnAllWorkspace`

`computeHiddenByWorkspace()` 规则：

```text
workspaceId == -1         → false（不归属具体工作区）
!hasWorkspaceModel        → false（无对应 model 不隐藏）
否则                      → !workspaceModelVisible
```

它不接收 `previewing`：`SurfaceVisibilityInputs::previewing` 在 `computeSurfaceVisible()`
里自己旁路工作区隐藏项，因此预览标志的唯一真源是 `SurfaceWrapper::m_previewing`，
`SurfacePolicyCoordinator` 不再参与预览判定。

关键点是：`hiddenByWorkspace` 是**潜在隐藏状态**，`showOnAllWorkspace` 为 true 时不会被清零，只是在可见性公式里被 `!(hiddenByWorkspace && !showOnAllWorkspace)` 覆盖。这样关闭 `showOnAllWorkspace` 后，位于隐藏工作区的表面会立即恢复隐藏，不需要重新计算模型状态。

`showOnAllWorkspace()` 读取缓存标志 `m_showOnAllWorkspace`，由纯函数 `computeShowOnAllWorkspace()` 计算并经 `updateShowOnAllWorkspace()` 在相关输入变化时统一刷新：

```text
m_showOnAllWorkspace = (workspaceId == ShowOnAllWorkspaceId)
                     || m_type == Layer || m_type == XdgPopup || m_type == InputPopup
                     || m_isIMCandidatePanel || m_isSnapMask || m_isCaptureMask
                     || m_surfaceRole == PrivilegedOverlay
```

关键刷新入口：

| 入口 | 行为 |
|---|---|
| `SurfaceWrapper::setup()` / `convertToNormalSurface()` / `setWorkspaceId()` | 调用 `updateShowOnAllWorkspace()` 重算并按需发 `showOnAllWorkspaceChanged()` |
| `setSurfaceRole(role)` | 角色切换后调用 `updateShowOnAllWorkspace()`，不会误覆盖 IM/遮罩/Layer/Popup 共享的跨工作区语义 |
| `setIMCandidatePanel(bool)` | 更新标志并调用 `updateShowOnAllWorkspace()`；提升为 IM 面板时强制 `skipSwitcher` / `skipMutiTaskView`，取消提升时只恢复本次强制修改的 skip 标志 |
| `setSnapMask(bool)` | 更新标志并调用 `updateShowOnAllWorkspace()` |
| `setCaptureMask(bool)` | 更新标志、调用 `updateShowOnAllWorkspace()` 并显式 `updateVisible()` |

其他收尾行为：

- `Workspace` 按 `workspaceId` 查找所属 `WorkspaceModel`，不再依赖 `showOnAllWorkspace()` 反查；
- 激活历史从所有 model 清理；非法 workspace id 的移动/移除操作输出告警；
- 表面从工作区代理视图（`WorkspaceProxy`）中排除截图蒙版；
- 子表面跨父窗口迁移时同步迁移工作区归属。

### 6.4 锁屏隐藏：两条通道

锁屏隐藏按表面类型分成两类通道，避免把不同的生命周期副作用混在一起：

| 表面类型 | 策略结果 | 通道 | 行为 |
|---|---|---|---|
| layer-shell surface | 隐藏 = `lockScreenActive` | `LayerMappedChannel` | `setHideByLockScreen()`：同时影响 mapped/confirm 状态、`suspendAnimations()` 与 `onMappedChanged()` |
| LockScreen surface | 隐藏 = `!lockScreenUiVisible` | `PureFlag` | `setHiddenByLockScreen()`：只改纯可见标志 |
| PrivilegedOverlay | 始终不隐藏 | `PureFlag` | `hide = false`（`isLockScreenExempt()` 还会兜底） |
| 其他表面 | 隐藏 = `lockScreenActive` | `PureFlag` | 只改纯可见标志，不触碰 mapped/焦点历史；但会调用 `suspendAnimations()` 退役根级辅助项，并在锁屏期间通过 `auxiliaryItemsSuppressed()` 抑制新建动画，解锁后按 `m_coverVisibleBeforeLock` 恢复封面显隐 |

```text
锁屏状态变化（策略输入）
   │
   ├─ layer-shell surface ─────────> LayerMappedChannel：setHideByLockScreen()
   │                                  同时影响 mapped/confirm、suspendAnimations()、onMappedChanged()
   ├─ LockScreen surface ──────────> PureFlag：hidden = !lockScreenUiVisible
   ├─ PrivilegedOverlay ───────────> PureFlag：hidden = false（豁免）
   └─ 其他 surface ────────────────> PureFlag：hidden = lockScreenActive
```

其中：

```text
lockScreenActive   = !server->isWorkspaceVisible() || currentMode == LockScreen
lockScreenUiVisible = lockScreenManager && lockScreenManager->isLockScreenUiVisible()
```

`isLockScreenExempt()` 对 `PrivilegedOverlay` 和 `Layer` 返回 true，`setHiddenByLockScreen()` 会强制把 `hide` 置为 false，避免上层误调用破坏豁免语义。锁屏 surface 的显隐由 `LockScreen::setVisible()` 统一联动，不再由工作区可见性切换路径单独处理，避免工作区显隐流程误隐藏已存在的 lock surface。

### 6.5 输入门控与激活准入

`SurfaceWrapper` 分开保存两个正交状态：

- `m_renderingEnabled`：会话场景是否渲染该表面；
- `m_inputAllowed`：当前模式/锁屏策略是否允许输入（由 `computeSurfaceModeInputAllowed()` 写入）。

`QQuickItem::setEnabled()` 只由 `updateEffectiveEnabled()` 写入，值为：

```cpp
computeSurfaceEffectiveEnabled(m_renderingEnabled, m_inputAllowed)
    == m_renderingEnabled && m_inputAllowed
```

```text
renderingEnabled ──────┐
（会话是否渲染该表面）    ├─ AND ──> effectiveEnabled ──> QQuickItem::enabled（能否接收指针/键盘）
m_inputAllowed ────────┘
（模式/锁屏/特权策略写入）

FocusController 激活入口（activate / forceActivate / requestKeyboardFocus）
        │
        ▼
ActivationRefusal refusal = activationRefusal(surface)
  → 纯函数 computeActivationRefusal(inputs) 给出拒绝原因（None 表示允许）
  → canActivateSurface(surface) = (refusal == ActivationRefusal::None)
  → activationRefusalText(refusal) 渲染成日志文案

computeSurfaceActivationAllowed() 是 computeActivationRefusal() 的投影
（== ActivationRefusal::None），不再单独维护一份判定逻辑。
```

`syncRenderingState()` 会调用 `updateEffectiveEnabled()`，因此重新渲染或场景刷新不会错误恢复被策略禁用的表面；`setRenderingEnabled()` 不再重复调用 `updateEffectiveEnabled()`。

`computeSurfaceModeInputAllowed()` 判定顺序：

| 条件 | 结果 |
|---|---|
| `aboutToRemove` | false |
| `isLockScreenSurface` | 跟随 `lockScreenUiVisible` |
| `isPrivilegedOverlay` | true |
| `lockScreenActive` | false（禁止普通表面） |
| 其他 | true |

`computeSurfaceInputAllowed()` 额外叠乘 `renderingEnabled`；`computeActivationRefusal()` 在输入允许的基础上再排除 `isIMCandidatePanel`：**IM 候选面板允许指针输入，但不能成为激活目标**。

`ActivationRefusal` 的判定顺序：`IMCandidatePanel` → `AboutToRemove` → `RenderingDisabled` → `isLockScreenSurface`（跟随 `lockScreenUiVisible`）→ `isPrivilegedOverlay`（允许）→ `LockScreenActive`（拒绝）→ `None`。其中 `ShuttingDown` / `NoServer` 两个值只由 `SurfacePolicyCoordinator::activationRefusal()` 产生，纯函数不会返回它们。

`FocusController` 在 `activateSurface()`、`forceActivateSurface()`、`requestKeyboardFocus()` 路径调用 `activationRefusal()`，把拒绝原因写进 `qCDebug(lcTlShell)`；锁屏、会话切换、销毁中或 IM 面板都因此被一致性拦截且可诊断。`canActivateSurface()` 保留为 `activationRefusal() == None` 的薄包装。

### 6.6 刷新时机与批处理

`SurfacePolicyCoordinator` 由 `WaylandServer` 拥有，构造时连接：

- `WaylandServer::currentModeChanged`
- `WaylandServer::activeSessionChanged`
- `LockScreenManager::lockScreenAvailableChanged`
- `LockScreenManager::lockScreenUiVisibleChanged`

以上任何一个触发都调用 `refreshAll()`。

提供的 API：

| API | 说明 |
|---|---|
| `refreshSurface(surface)` | 刷新单个表面的工作区隐藏、锁屏策略、输入门控 |
| `refreshWorkspaceModel(model)` | 用 `RootSurfaceContainer::StackingUpdateBlocker` 包裹，遍历 model 表面批量刷新，合并堆叠同步 |
| `refreshAll()` | 快照 root 表面后逐个刷新；被 `RefreshBlocker` 阻塞时只记录 pending |
| `activationRefusal(surface)` / `canActivateSurface(surface)` | 激活准入与拒绝原因（`ActivationRefusal`） |
| `RefreshBlocker` | RAII 合并多次 `refreshAll()`：最外层析构时若 pending 且未 shutdown，执行一次 `refreshAll()` |
| `shutdown()` | 标记 shuttingDown，拒绝后续刷新 |

其他显式刷新点：

- `RootSurfaceContainer::addSurface()`
- `WorkspaceModel::addSurface()/removeSurface()/setVisible()`
- `Workspace::startPreviewing()/stopPreviewing()`
- `SurfaceWrapper::setSurfaceRole()`、`convertToNormalSurface()`
- `SurfaceProtocolController::onSurfaceWrapperAdded()`（XWayland / layer）

锁屏切换路径（`ext-session-lock`、DDM、解锁流程）通过 `RefreshBlocker` 包裹 UI 显隐与模式切换，保证一次加解锁只产生一次全量刷新。`WaylandServer` 析构时先调用 `policyCoordinator()->shutdown()`，拆除阶段不再刷新。

---

## 7. Layer-shell 排列

### 7.1 数据归属：`SessionOutput`

每个 `SessionOutput` 对应「某个 session + 某个物理 `Output`」，独立维护：

- `m_layers`：该 session 在该 output 上的 layer surface 列表；
- `m_exclusiveZone`：该会话视角下的 work area 扣减；
- `m_lastValidGeometry`：用于变化检测与信号发射。

物理 `Output::m_exclusiveZone` 只发布**当前 active desktop（active session）**的 `SessionOutput::exclusiveZone()`。其他会话仍各自维护独立 work area，切换会话时独占区不会叠加，也不会互相污染。该发布发生在 `Output::finishArrangeLayerSurfaces()`（见 7.4）。

```text
Output DP-1
 ├─ SessionOutput(Session A, DP-1)   layers=[A 面板, A Dock]   exclusiveZone=40  ─┐
 └─ SessionOutput(Session B, DP-1)   layers=[B 面板]           exclusiveZone=0   ─┤
                                                                                  ▼
                           active desktop = Session A  →  Output::m_exclusiveZone = 40
                           普通表面只按 40 扣减后的 work area 排布；
                           切到 Session B 时重新发布为 0，各会话互不污染
```

### 7.2 确定性排序

`LayerArrangeKey` 的排序优先级：

| 优先级 | 字段 | 规则 | 原因 |
|---:|---|---|---|
| 1 | `protocolLayerRank` | 降序：Overlay(3) > Top(2) > Bottom(1) > Background(0)；未知 -1 最后 | 遵循 Wayland layer-shell 协议层，**不受视觉子层影响** |
| 2 | `anchorWeight` | 降序：同时锚定 Left 和 Right 的横向全宽面板为 1，否则 0 | 全宽面板先占工作区，窄面板后算 |
| 3 | `stackingOrderIndex` | 升序：`StackingOrder::indexOf(surface)`，未注册按 `INT_MAX` 处理 | 与同层视觉顺序保持一致 |
| 4 | `insertionIndex` | 升序：`SessionOutput::m_layers` 中的原始插入序 | 最终稳定回退，保证严格弱序 |

**注意**：排序键使用协议层 `WLayerSurface::layer()`（Overlay=3, Top=2, Bottom=1, Background=0），而不是视觉 `StackingLayer` 的子层号。因此 `LayerTopLaunchpad(800)` 和 `LayerTop(900)` 都按协议 `Top(2)` 参与排序，`BackgroundDesktop(100)` 和 `Background(0)` 都按协议 `Background(0)` 参与排序；启动器、桌面背景等视觉子层不会扭曲独占区顺序。

**示例**：同属协议 `Top` 层：

```text
面板 A：anchors = Left | Right（全宽），stackingOrderIndex = 5，后映射
面板 B：anchors = Left（半宽），       stackingOrderIndex = 1，先映射

layerArrangeKeyLess(A, B):
  protocolLayerRank 相同
  anchorWeight: 1 > 0  → A 排在 B 前
```

无论映射顺序如何，全宽面板先参与排列，work area 结果一致。

### 7.3 两轮排布

`SessionOutput::arrangeLayerSurfacesNow()` 的流程：

```text
1. 快照 m_layers 中仍存活的 layer surface，计算 LayerArrangeKey
2. 按 layerArrangeKeyLess 排序
3. 重置 m_exclusiveZone = output->compositorExclusiveZone()
4. 第一轮：exclusiveZone() > 0 的 layer surface，按排序结果调用 arrangeLayerSurface()
5. 第二轮：exclusiveZone() <= 0 的 layer surface，按排序结果调用 arrangeLayerSurface()
6. exclusiveZone 变化则 emit exclusiveZoneChanged()
7. validGeometry() 变化则更新 m_lastValidGeometry() 并 emit validGeometryChanged()
```

`arrangeLayerSurface()` 跳过 `!layer->handle()->initialized` 的表面，按当前 `validGeometry()`、margins、anchor 计算几何；有 exclusive zone 时按 `getExclusiveZoneEdge()` 累加到对应边。**`exclusiveZone` 不叠加 margins**，保持 Treeland 既有语义。

### 7.4 `LayerShellArrangeCoordinator`

`LayerShellArrangeCoordinator` 由 `WaylandServer` 拥有（`WaylandServer::layerShellArrangeCoordinator()`），内部持有纯状态机 `LayerArrangeTransaction`：

- `markSessionOutput()` / `markOutput()`：用 `QList<QPointer<QObject>>` 去重记录脏对象；没有 blocker 时立即 flush；
- blocker 期间只记录，最外层析构时同步 flush；
- 最多 `kMaxFlushPasses = 8` 轮重入 flush，超限后保留 pending 并经 `Qt::QueuedConnection` 溢出回调异步重驱；连续溢出达 `kMaxConsecutiveOverflows = 8` 后停止自动重试并输出 `qCCritical(lcTlOutput)`，防止事件循环空转（仅在 `!hasPendingWork()` 真正收敛时重置计数）；
- `discardOutput()` 移除即将销毁的 output 及其所有 session 的 `SessionOutput` 脏项；
- `shutdown()` 清空 dirty 并拒绝后续调度（`scheduleArrange()` / `scheduleArrangeOutput()` 直接返回）。

**两阶段 flush**（`onFlush()`）：

1. **Phase 1**：对每个存活且 `output()->output()` 有效的 dirty `SessionOutput` 调用 `arrangeLayerSurfacesNow()`，完成各会话的层表面几何与独占区计算；
2. **Phase 2**：对每个存活 dirty `Output` 调用 `finishArrangeLayerSurfaces()`：
   - 读取 active session 的 `SessionOutput::exclusiveZone()`，更新 `Output::m_exclusiveZone`；
   - 调用一次 `arrangeNonLayerSurfaces(ExclusiveZoneChanged, outputGeometryChangedSinceLastArrange())`；
   - **即使独占区数值未变化也调用该 pass**，变化时额外 `emit exclusiveZoneChanged()`。

这样物理 output 的 work area 只在所有 session 都排布完成后发布一次，非层表面只在该最终 work area 上放置一次。

```text
blocker 内：markSessionOutput(so) / markOutput(out)  ──> 只记录 dirty 集合
最外层析构 ──> onFlush()
   │
   ├─ Phase 1：处理 dirty SessionOutput（各会话独立）
   │    SessionOutput(A, DP-1).arrangeLayerSurfacesNow() → 几何 + exclusiveZone
   │    SessionOutput(B, DP-1).arrangeLayerSurfacesNow()
   │    SessionOutput(A, DP-2).arrangeLayerSurfacesNow()
   │
   └─ Phase 2：处理 dirty Output（取 active session 结果发布）
        DP-1 → m_exclusiveZone = SessionOutput(active, DP-1).exclusiveZone
             → arrangeNonLayerSurfaces(...)   // 普通表面在最终 work area 上排一次
        DP-2 → ...
```

`ArrangeBlocker` 的使用点：

- `Output::addSurface()` / `removeSurface()` / `arrangeLayerSurfaces()`
- `WLayerSurface::layerPropertiesChanged`
- `SessionOutputManager::publishConfiguration()`
- `ShellHandler::updateLayerSurfaceBand()`
- `RootSurfaceContainer::removeOutput()`
- `Output::invalidate()`
- `RootSurfaceContainer::moveSurfacesToOutput()`

### 7.5 输出移除与热插拔

`RootSurfaceContainer::removeOutput(output)` 同时用 `ArrangeBlocker` 和 `StackingUpdateBlocker` 包裹，在一个同步事务中完成：

1. 结束该 output 上正在进行的 move/resize；
2. 遍历属于该 output 的 layer surface：
   - 没有显式请求 output 的（`layerSurface->output()` 为空）：重挂到当前 primary output；
   - 显式请求了被移除 output 的：调用 `layerSurface->closed()`；
3. 调用 `coordinator->discardOutput(output)`，从 dirty 集合中移除即将销毁的旧 output 与其所有 `SessionOutput`，避免 flush 时对已删除对象执行排列；
4. 从输出布局移除该 output；若光标原本在其上，则重新放置光标；
5. 最外层 blocker 析构时执行一次合并后的 flush。

`Output::invalidate()` 同样在 blocker 内清空 owned surfaces 并丢弃该 output 的 dirty 条目，随后才使 `Output::output()` 返回 null。

---

## 8. 根级 UI 注册

### 8.1 静态规范表 `RootUiSpec`

`src/core/rootuiregistry.h` 定义 9 个 `RootUiRole`，`kRootUiSpecs` 是固定角色 z 值的唯一真源：

| Role | 名称 | Layer | subOffset | 实际 z | 注册点 | 说明 |
|---|---|---|---:|---:|---|---|
| `LockScreenRoot` | `lockScreenRoot` | `LockScreen` | 0 | 1300 | `LockScreen` | 锁屏 UI 根宿主 |
| `LockScreenLoginView` | `lockScreenLoginView` | `LockScreen` | 10 | 1310 | `LockScreen` | 登录视图宿主，盖住锁屏 surface |
| `DockPreview` | `dockPreview` | `Popup` | 10 | 1110 | `DesktopEnvironment` | 每 session 一个，tag = desktop `objectName` |
| `WorkspaceSwitcher` | `workspaceSwitcher` | `DesktopUi` | 0 | 700 | `DesktopEnvironment` | 工作区切换器 |
| `TaskSwitcher` | `taskSwitcher` | `DesktopUi` | 0 | 700 | `SessionSwitcher` | 任务切换器 |
| `MultitaskView` | `multitaskView` | `DesktopUi` | 0 | 700 | `SessionMultitaskView` | 多任务视图 |
| `CaptureSourceSelector` | `captureSourceSelector` | `Capture` | 0 | 1200 | `CaptureManager` | 截图选择器；capture mask 在其上方 +10 |
| `QuickOverlay` | `quickOverlay` | `GlobalOverlay` | 0 | 1400 | `ShellHandler` | QtQuick Overlay |
| `EdgeTilePreview` | `edgeTilePreview` | `Unset`（dynamic） | 0 | 动态 | `RootSurfaceContainer::ensureEdgeTilePreview()` | 跟随被拖拽窗口，`below draggedSurface` |

`RootUiRegistry::registerItem()` 的行为：

- 先 `pruneEntries()` 清理已销毁的 `QPointer<QQuickItem>`；
- 对固定角色（`!spec.dynamicZ`）调用 `item->setZ(stackingZ(spec.layer, spec.subOffset))`；
- 对动态角色 `EdgeTilePreview` **不覆写 z**，保留 `RootSurfaceContainer::updateEdgeTilePreview()` 中的动态逻辑（`setZ(dragged->z())` + `stackBefore(dragged)`）；
- 同一 item 重复注册时更新 role 与 tag，不重复追加。

### 8.2 排除项

以下项**故意不进入** `RootUiRegistry`：

- `contentItem()` 下与 `RootSurfaceContainer` 平级的兄弟节点（独立 z 坐标系，由 `src/core/rootsurfacecontainer.h` 的 `contentOverlayZ(ContentOverlayLayer)` 统一按 `WOutputLayout::Layer::Cursor` 偏移排序）：
  - `Output::m_debugMenuBar`（按 Output 多实例，`ContentOverlayLayer::DebugMenuBar = -3`）；
  - `WaylandServer::m_fpsDisplay`（`ContentOverlayLayer::FpsDisplay = -2`）；
  - `RootSurfaceContainer::m_dragSurfaceItem`（光标拖拽层，`ContentOverlayLayer::DragSurface = -1`）；
- 挂在 `RootSurfaceContainer` 下的 per-wrapper 辅助项（窗口/几何/最小化/显示桌面动画与 `LaunchpadCover`）：由 `SurfaceWrapper::restackAuxiliaryItems()` 紧贴目标窗口上下维护 z 与兄弟顺序；
- 非 root 项：`WindowMenu` / `QQuickPopup`（由 `QQuickOverlay` 承载）、`SurfaceProxy`（代理视觉项，不是独立根级 UI 角色）。

### 8.3 存活实例与调试输出

`RootUiRegistry` 保存 `{role, QPointer<QQuickItem>, tag}` 列表，在注册、查询、`liveCount()`、`snapshot()` 时懒清理死亡项（私有 `pruneEntries()`；不再暴露 `unregisterItem()` / `prune()` 公共接口）。`snapshot()` 中每个条目包含：

- `role`、`layerName`、`layer`、`subOffset`、`z`
- `dynamic`、`anchorNote`
- `visible`、`geometry`、`tag`

`treelandwindowtree.rep` 新增 `RootUiItemInfo` POD 与 `getRootUiItems()` RPC。`treeland-debug tree` 的文本输出在层/窗口树之后追加 `Root UI:` 段：

```text
Root UI:
  ├─ quickOverlay layer=globalOverlay(1400) z=1400 <geometry> visible
  ├─ dockPreview layer=popup(1100+10) z=1110 <geometry> visible tag=<desktop>
  └─ edgeTilePreview [dynamic: below draggedSurface] z=<dragged z> <geometry> hidden
```

JSON 输出在 `getRootUiItems()` 成功时插入 `rootUiItems` 数组；RPC 失败或超时则**省略该字段**，避免把失败误报为空列表。

---

## 9. 生命周期与销毁顺序

### 9.1 所有权一览

| 拥有者 | 持有对象 | 关键约束 |
|---|---|---|
| `WaylandServer` | `SurfacePolicyCoordinator`、`LayerShellArrangeCoordinator` | 析构时先 `shutdown()` 两个协调器，再进入 `teardown()` |
| `RootSurfaceContainer` | `StackingOrder`、`StackingUpdateTransaction`、`RootUiRegistry`、`SurfaceListModel`、`SeatSurfaceManager`、顶层 wrapper 的 visual parent 关系 | 唯一表面根；`removeSurface()` 允许保持 `parentItem()` 以完成关闭动画 |
| `LockScreen` | `m_rootItem` / `m_loginViewHost` / greeter proxy 指针 | 析构时先摘除 parentItem 并清空 greeter 指针，避免悬空 root 子项 |
| `LockScreenManager` | 锁屏 UI 生命周期 | 在 `RootSurfaceContainer` 之前销毁，确保锁屏 UI 在 root 存活时摘除 |
| `DesktopEnvironment` | `DockPreview` 等会话 UI 的 QObject 生命周期 | 关闭时先从 root 摘除 `parentItem`，再销毁 QObject |
| `SessionOutputManager` | 每个 `Output` 对应的 `SessionOutput` | output destroyed 时删除；协调器 dirty 集合使用 `QPointer` 防护 |
| `Output` | owned surfaces、`m_debugMenuBar`、`WOutputItem` | `invalidate()` 清空 owned surfaces 与 dirty 项后才让 `output()` 变 null |

### 9.2 关闭顺序

`WaylandServer` 析构的关键步骤：

```text
1. policyCoordinator->shutdown()
2. layerShellArrangeCoordinator->shutdown()
3. teardown()
4. capture / idle / renderWindow / backend 解绑
5. delete lockScreenManager           // 先于 root：让锁屏 UI 在 root 存活时摘除
6. 快照 root->surfaces()，逐个 surface->invalidate()  // WaylandServer::instance() 与 shellHandler 仍存活
7. delete rootSurfaceContainer        // 此时所有 wrapper 已注销
8. delete shellHandler
9. m_instance = nullptr；其余收尾
```

设计要点：

- **先销毁 wrapper，再销毁 server/shellHandler**：`invalidate()` 需要访问 `WaylandServer::instance()` 和所属 workspace 完成注销；若顺序反过来会产生悬空访问。
- **`ShellHandler` 不再被 root 反向依赖**：workspace 清理改由 root 的 `surfaceAboutToRemove` 信号驱动，删除 `m_shellHandler` 后置空指针，`removeSurface()` 在退出路径对空指针安全。
- **`removeSurface()` 故意保留 `parentItem()`**：运行中的关闭动画仍可能通过 `ShaderEffectSource` 采样 wrapper；wrapper 在动画结束后自行 `deleteLater()`。
- **UI 宿主销毁主动摘项**：`DockPreview`、`TaskSwitcher`、`MultitaskView`、`WorkspaceSwitcher` 在宿主销毁时从场景摘除，root 上不残留不可见项。

### 9.3 热插拔与销毁约定

- 协调器与堆叠事务的 dirty 容器统一使用 `QPointer`，销毁后自动置空，不遗留裸指针。
- 输出移除前必须调用 `discardOutput()`，让待 flush 的旧 output / `SessionOutput` 不再参与排列。
- `RootUiRegistry` 无需显式反注册：查询与注册时懒清理死亡 `QPointer`。
- `SurfaceWrapper::removeSubSurface()` / 析构时，子项父链接由 `StackingOrder` 约束清理；子表面成为独立项，不会随父项一起丢失。

---

## 10. 关键不变量

1. 任何顶层 `SurfaceWrapper` 的视觉父项是 `RootSurfaceContainer`；逻辑归属不依赖视觉父项。
2. 跨 band 顺序由全局 `StackingLayer`（`band * 100`）保证；同 band 顺序由 `StackingOrder` 派生。
3. 同 band 父项与其子树在派生顺序中连续，子项位于父项之上；父子约束不跨 band 破坏层序（inversion 只告警不越层）。
4. `StackingOrder` 修改同步生效；QtQuick 重排与 `stackingOrderChanged` 只在事务最外层同步 flush，且只在最终顺序变化时发信号。
5. layer-shell 排布只改变视觉几何与 work area，不改变 session 隔离与 output 归属。
6. 物理输出只发布 active session 的 exclusive zone；每个 session 独立维护 `SessionOutput`。
7. layer-shell 排序使用协议层与稳定排序键，不受视觉子层（Launchpad/Desktop）影响。
8. 可见性由纯策略输入派生；锁屏 layer surface 使用 `LayerMappedChannel`，普通/锁屏/特权 surface 使用 `PureFlag`。
9. `QQuickItem::enabled` 只由 `renderingEnabled && inputAllowed` 决定；`setEnabled()` 只通过 `updateEffectiveEnabled()` 写入。
10. 根级固定 UI 的 z 值只从 `RootUiSpec` 写入；动态项 `EdgeTilePreview` 不被注册表覆写。
11. `showOnAllWorkspace` 是显式标志；`hiddenByWorkspace` 在标志开启期间保留潜在隐藏状态，撤销后立即恢复隐藏。
12. 销毁/热插拔路径必须同步清理 registries、dirty 集合与 `parentItem`，禁止遗留悬空指针；`StackingConstraints` 必须拒绝成环并安全清理死亡对象。

---

## 11. 调试与排障

### 11.1 `treeland-debug tree`

`treeland-debug tree` 展示：

- 当前模式与各 `StackingLayer` 的窗口树（层名、层号、逻辑归属 `Session`/`Workspace`/`Layer`）；
- `Root UI:` 段：每个注册的根级 UI 的 role、layer、z、几何、可见性、tag 与 `[dynamic: ...]` 说明。

`treeland-debug --json tree`（或对应 JSON 模式）包含 `rootUiItems` 数组；若 RPC 超时/失败则省略该字段。

### 11.2 常见症状与排查路径

| 症状 | 优先检查 | 排查入口 |
|---|---|---|
| 窗口层级不对 / 跑到错误 band | `deriveStackingLayer()` 输入：`surfaceRole`、`isSnapMask`/`isCaptureMask`/`isIMCandidatePanel`、父链角色、`alwaysOnTop/Bottom` | `treeland-debug tree` 看 Layer；检查 `stackingLayer()` / `applyStackingLayer()` |
| popup 不在父窗口之上 | 父子约束是否登记、父子是否同 band、是否有 inversion 警告 | 日志搜索 `ignoring parent constraint`；检查 `parentSurface()` 与 `setParent()` |
| 窗口不显示 | `expectedVisible()` 的输入：`hiddenByWorkspace`、锁屏标志、`minimized`、`mapped/splashVisible`、`socketEnabled`、`hasInputPopupParent` | `treeland-debug window` 看状态；检查 `SurfacePolicyCoordinator::refreshSurface()` 是否被调用 |
| 窗口可见但点不动 / 无法聚焦 | `m_inputAllowed`、`lockScreenActive`、`lockScreenUiVisible`、是否为 IM 候选面板 | 打开 `treeland.shell debug` 看 `Refusing ... policy refused:` 的拒绝原因；对照 `activationRefusal()` |
| 关闭动画期间断言 / 顺序索引异常 | `SurfaceListModel::orderIndex` 应返回 `-1` 而不是断言 | 检查 wrapper 是否已离开 `StackingOrder`（关闭动画/无 server） |
| layer panel 的 work area 不对 | 协议层排序、全宽 anchor 权重、`SessionOutput` 是否初始化、active session 的 exclusiveZone | 查看 `arrangeLayerSurfacesNow()` 输入与 `SessionOutput` 所属会话；确认 `LayerShellArrangeCoordinator::flushCount()` |
| 热插拔崩溃 / 残留脏项 | 是否调用 `discardOutput()`、blocker 是否在最外层正确析构 | 检查 `removeOutput()` / `Output::invalidate()` 路径与协调器 `shutdown()` |
| Root UI z 错误或残留 | 是否通过 `registerRootUiItem()` 注册、宿主销毁是否 detach | `treeland-debug tree` 的 `Root UI:` 段；`RootUiRegistry::snapshot()` |
| 批量操作后顺序抖动 / 多次重排 | 是否有未合并的事务入口、是否在循环内反复 flush | 观察 `StackingUpdateTransaction::flushCount()`；确认操作包裹在 `StackingUpdateBlocker` 中 |

### 11.3 关键日志

- `StackingOrder: ignoring parent constraint where child is in a lower band than parent`：父子约束因跨层无法满足，子项被当作本层根；已按组合去重，不会重复刷屏。
- `StackingOrder: detected cycle in band ...`：约束异常成环，剩余项按 base 顺序防御性输出。
- `StackingUpdateTransaction::flush`：单轮重入 flush 超过 8 pass（保留脏项并异步重驱），或 `moveAfter/moveBefore` 找不到目标。
- `LayerShellArrangeCoordinator exceeded max flush passes` / `hit consecutive overflow limit`：排列重入超过 8 pass（保留脏项并异步重驱，连续溢出达 `kMaxConsecutiveOverflows = 8` 时停止自动重试并输出 critical 日志）。

可通过 `treeland-debug log treeland.surface debug` 打开表面日志，`treeland-debug log treeland.output debug` 打开输出/排列日志；运行时日志规则不写盘，重启失效。

---

## 12. 测试矩阵

| 测试目标 | 覆盖重点 |
|---|---|
| `tests/test_stacking_order` | `StackingLayer` 层表与 `stackingLayerIndex` 一致性；`deriveStackingLayer` 优先级与父链继承；`StackingBaseOrder` / `StackingConstraints` 独立 API；派生顺序、pending 约束、跨层 inversion、环拒绝、随机状态一致性；事务立即 flush、嵌套合并、空事务、重入脏 band、批量与逐条顺序一致；160 对象 × 1500 步确定性压力测试（band 单调、父子组连续、无重复、索引一致）；`clear()` 清空全部状态 |
| `tests/test_surface_policy` | 可见性/工作区隐藏/锁屏策略/输入门控/激活准入的纯策略矩阵；`computeSurfaceEffectiveEnabled` 组合 |
| `tests/test_layer_shell_arrange` | `LayerArrangeKey` 排序（协议层、全宽权重、子层不干扰、稳定回退、严格弱序）；`LayerArrangeTransaction` 合并/重入/阻塞延迟/discard/shutdown；`RootUiSpec` 与 `RootUiRegistry` |
| `tests/protocols/wlr-layer-shell-unstable-v1` | 确定性排序、多层 exclusive zone、未初始化表面、多轮热插拔、迁移合并 |
| `tests/protocols/session-isolation` | 多会话独立 work area、workspace 可见性与 `isActive` 一致性 |
| `tests/protocols/wayland-ext-session-lock-v1` | 锁屏可见性通道、输入/激活准入、非 opaque workspace、隐藏工作区下 `showOnAllWorkspace` 恢复、加解锁单次刷新 |
| `tests/protocols/xdg-toplevel-tag` | 特权 overlay 升层与工作区归属保持 |
| `tests/test_treeland_debug` | Root UI 文本/JSON 格式化、`rootUiItems` 输出契约 |

运行方式：

```bash
ctest --preset ci
ctest --preset ci -R "test_stacking_order|test_surface_policy|test_layer_shell_arrange|test_treeland_debug"
```

---

## 13. 演进脉络（按逻辑阶段）

整个表面堆叠架构演进分为五个递进阶段（不硬编码短 hash，避免 rebase 后失效）：

```text
阶段 1：显式层级 + 场景拍平
  ├─ 引入 StackingLayer（band * 100）与 deriveStackingLayer() 派生
  ├─ 移除 SurfaceContainer 空壳、LayerSurfaceContainer 与各类 band 容器
  └─ RootSurfaceContainer 成为唯一绘制父项，Workspace / LockScreen 退回纯 QObject

阶段 2：堆叠派生模型与事务合并
  ├─ 拆分为 StackingBaseOrder + StackingConstraints + computeDerivedStackingOrder()
  ├─ 引入 StackingUpdateTransaction 脏 band 合并与有界重入（溢出保留 pending + 异步重驱）
  └─ 160 对象 × 1500 步压力测试与 pending 约束/成环防御

阶段 3：统一策略引擎与纯函数派生
  ├─ 新增 surfacepolicy.h 纯策略函数与 SurfaceRefreshQueue（pass 预算 + 连续溢出重试封顶）
  ├─ SurfacePolicyCoordinator 集中驱动可见性、锁屏双通道与正交输入门控
  ├─ showOnAllWorkspace 改为 computeShowOnAllWorkspace() 派生缓存
  └─ previewing 收口为单一可见性输入，锁屏 PureFlag 同步退役根级辅助项

阶段 4：确定性 Layer-shell 排布与根级 UI 单点真源
  ├─ LayerArrangeKey（协议层优先 4 级键）+ LayerShellArrangeCoordinator 两阶段同步 flush
  ├─ LayerArrangeTransaction 保留溢出脏项并增加 kMaxConsecutiveOverflows = 8 重试封顶
  └─ RootUiSpec / RootUiRegistry 单点驱动 9 个根级 UI 角色的 z 与 treeland-debug 快照

阶段 5：宿主归属收口、审查硬化与测试文档完备
  ├─ WorkspaceSwitcher 迁入 DesktopEnvironment，并收紧析构期 teardown 顺序
  ├─ CaptureSourceSelector 追踪 m_maskedSurfaces 防止子表面捕获掩码泄漏
  ├─ 多会话隔离、热插拔与锁屏 E 级协议测试全面扩展
  └─ 同步 treeland-debug 线协议（session / layerName / rootUiItems）与架构文档
```

---

## 14. 附录

### 14.1 术语表

| 术语 | 含义 |
|---|---|
| band | 一个 `StackingLayer` 对应的视觉层区间 |
| base order | 每 band 内的请求顺序，不含父子展开 |
| derived order | base + 父子约束派生出的最终线性顺序 |
| inversion | 子项所在 band 低于父项 band，无法满足父子约束的情况（只告警，不破坏层序） |
| dirty band | 事务中记录为需要同步 QtQuick 插入顺序的层 |
| blocker | RAII 对象，析构时结束事务；最外层负责同步 flush |
| flush | 把堆叠表 / 排列事务的中间结果同步到 QtQuick 场景或输出 work area |
| scene-level surface | 跨工作区存在的表面：layer-shell、popup、特权 overlay 等 |
| PureFlag / LayerMappedChannel | 锁屏隐藏的两条通道：纯可见标志 / 影响 mapped 与动画的映射通道 |

### 14.2 源码地图

| 文件 | 职责 |
|---|---|
| `src/core/stackingorder.h/.cpp` | 层枚举、`deriveStackingLayer`、`StackingBaseOrder`、`StackingConstraints`、`computeDerivedStackingOrder`、`StackingOrder`、`StackingUpdateTransaction` |
| `src/core/rootsurfacecontainer.h/.cpp` | 场景根、表面增删、堆叠事务回调、输出归属、根级 UI 注册入口、EdgeTilePreview |
| `src/core/surfacepolicy.h` | 可见性、工作区隐藏、锁屏通道、输入门控、激活准入纯函数 |
| `src/core/surfacepolicycoordinator.h/.cpp` | 策略刷新协调、`RefreshBlocker`、`activationRefusal()` / `canActivateSurface()` |
| `src/core/rootuiregistry.h/.cpp` | `RootUiRole`、`RootUiSpec` 规范表、`RootUiRegistry` 存活实例与快照 |
| `src/session/layershellarrange.h` | `LayerArrangeKey` 排序键、`LayerArrangeTransaction` 事务状态机 |
| `src/session/layershellarrangecoordinator.h/.cpp` | `LayerShellArrangeCoordinator` 两阶段 flush 与 `ArrangeBlocker` |
| `src/session/sessionoutputmanager.h/.cpp` | `SessionOutput`：每会话 layer 列表、exclusive zone、两轮排布 |
| `src/surface/surfacewrapper.h/.cpp` | 表面状态、`stackingLayer()`/`applyStackingLayer()`、可见性/输入字段、堆叠操作入口 |
| `src/surface/surfacelistmodel.h/.cpp` | `SurfaceListModel` 与过滤模型；`orderIndex` 查堆叠表 |
| `src/core/focuscontroller.cpp` | 激活与键盘焦点入口，调用 `activationRefusal()` 准入并记录拒绝原因 |
| `src/core/shellhandler.h/.cpp` | 表面创建注册、QuickOverlay 注册、layer band 更新 |
| `src/lockscreen/` | 锁屏根 UI 创建/销毁、显隐联动 |
| `src/workspace/` | `Workspace` 纯 QObject、工作区模型 |
| `src/desktop/desktopenvironment.h/.cpp` | 每会话 `DockPreview`、`WorkspaceSwitcher` 生命周期管理与桌面 UI 启停 |
| `src/output/output.cpp` | 输出层表面排列入口、`finishArrangeLayerSurfaces()`、调试菜单栏 |
| `src/modules/resource/treelandremotesource.cpp` | `getRootUiItems()` 远程调试源 |
| `tools/treeland-debug/` | `tree` 文本/JSON 输出格式化 |

### 14.3 常见问题

**Q：为什么 `raise()` 不能把窗口提到 layer-shell 之上？**  
A：层级由 `StackingLayer` 决定，`raise()` 只在自身 band 内移动请求顺序；跨层请求是 no-op。要换层必须改变派生层的状态（角色、mask 提升、surface 类型等）。

**Q：修改了 `StackingOrder` 后为什么 `childItems()` 顺序没有立刻变化？**  
A：堆叠表立即生效，`indexOf()`/`ordered()` 等查询立刻看到新结果；QtQuick 的 `stackAfter()` 重排在事务最外层 flush 时执行。如果当前在 blocker 内，需要等最外层析构。

**Q：为什么 `showOnAllWorkspace` 不直接清掉 `hiddenByWorkspace`？**  
A：潜在隐藏状态保留工作区 model 的真实可见性。这样开启跨工作区时表面可见，关闭标志后如果工作区仍隐藏，表面立即重新隐藏，不会出现状态丢失。

**Q：为什么 layer-shell 排序不能用 `StackingLayer` 的 z 来排？**  
A：协议层和视觉子层不是一回事。`LayerTopLaunchpad`/`LayerTop` 同属协议 `Top`，`BackgroundDesktop`/`Background` 同属协议 `Background`；用视觉子层排序会让启动器或桌面背景的视觉分层干扰面板的独占区顺序。

**Q：`RootUiRegistry` 为什么不做显式反注册？**  
A：条目持有 `QPointer<QQuickItem>`，查询、注册、`liveCount()`、`snapshot()` 时懒清理死亡项；这样可以避免宿主销毁顺序不定时出现悬空注册。需要显式清理时直接调用私有 `pruneEntries()` 的路径即可。

**Q：`EdgeTilePreview` 为什么是唯一动态 z 角色？**  
A：它需要紧贴被拖拽窗口下方（`setZ(dragged->z())` + `stackBefore(dragged)`），z 取决于拖拽目标而不是固定规范表。因此 `RootUiRegistry` 对它只记录、不写 z。
