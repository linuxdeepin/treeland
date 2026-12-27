# `treeland-workspace-owns-output` 测试规范

## 范围

- 协议：无。测试对象是 `Workspace::updateSurfaceOwnsOutput()` 的跨输出归属策略。
- 测试源码：`tests/protocols/treeland-workspace-owns-output/`
- Fixture：两个 1280×720 headless output + `xdg-toplevel-client`（800×600 solid buffer 映射）
- 覆盖等级：E

## 必须观察到的结果

| 场景 | 客户端动作 | 必须观察到的结果 | 证据层级 |
| --- | --- | --- | --- |
| 双输出 fixture | 创建并映射 toplevel | 两个 output 都有几何；真实 `SurfaceWrapper` 被捕获 | P |
| 完全落在第一个输出 | 把 wrapper 移到第一个输出内并触发几何变化 | `ownsOutput()` 为第一个输出 | E |
| 恰好对半跨屏 | wrapper 一半压第一个输出、一半压第二个 | `ownsOutput()` 保持当前（第一个）输出，不来回跳 | E |
| 紧贴输出边缘的 `xdg_popup` | 窗口与按钮的右边缘恰好等于输出 0 的右边缘（如最大化窗口），以按钮右侧为锚点打开菜单，再以该菜单为父级打开子菜单 | 菜单保持在输出 0 且右对齐，子菜单翻转到左侧；`ownsOutput()` 均为输出 0（回归：锚点矩形的右边缘被当成输出 1 的第一列，菜单跑到输出 1） | E |
| 锚点居中的 `xdg_popup` | 窗口跨输出 0/1，锚点矩形的中点恰好是输出 1 的第一列，以底边中点为锚点打开 | 弹窗约束在输出 1，`ownsOutput()` 为输出 1（中点不因右/下边缘的处理而偏移一个像素） | E |
| 跨屏窗口副屏侧 `xdg_popup` 与跨屏 `reposition` | 窗口跨输出 0/1 且归属输出 0 时，先用 `set_offset` 在输出 1 一侧打开 `xdg_popup`，再经 `xdg_popup.reposition` 依次切回输出 0 与输出 1 | 首次弹出保持在输出 1（不被拉回输出 0）且 `ownsOutput()` 为输出 1；两次跨屏 `reposition` 后几何与 `ownsOutput()` 均同步切换到目标输出 | E |
| 大面积在第二个输出 | wrapper 仍有部分压在第一个输出，但第二个输出面积更大 | `ownsOutput()` 跟随面积更大的第二个输出（回归：旧实现会留在第一个输出） | E |
| 完全移出所有输出 | wrapper 移到输出之外 | 仍有可用的启用输出持有窗口，`ownsOutput()` 不为空 | E |

## 生产结果

测试 fixture 通过 `add_headless_output()` 建立两个真实 headless 输出，客户端映射一个真实
xdg_toplevel。server bridge 在合成器线程上设置 `positionAutomatic(false)` 并移动包装后的
`SurfaceWrapper`，由此触发生产链路 `SurfaceWrapper::geometryChanged` →
`RootSurfaceContainer::updateSurfaceOutputs()` → `Workspace::updateSurfaceOwnsOutput()`；
回读的是生产 `ownsOutput()` 的结果，而不是测试自己计算的输出。面积比较在
`Workspace::updateSurfaceOwnsOutput()` 内完成：完全落在某输出、对半、多数、全屏外四种
场景覆盖了 `current` 优先、严格大于与回退分支。

## 已知边界 / 下一项结果

- 未验证被禁用输出与 copy-mode proxy（镜像输出）不会被选为 owner；fixture 目前只建启用
  的源输出。
- 未验证最大化/全屏后的目标几何：真实最大化路径使用的是调用方传入的输出（光标输出），
  不是这里的 `ownsOutput()`，因此本测试只断言归属选择本身。
