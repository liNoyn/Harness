# Harness 架构设计

[English](architecture.md) · [日本語](architecture.ja.md) · [简体中文](architecture.zh-CN.md)

## 总体结构

Harness 是一个双向枢纽：**其他 Mod ⇄ Harness.dll（C API）⇄ 其他 Mod**。
不固定区分提供方和使用方。所有已连接的 Mod 都可以平等地发布、提供、订阅、挂钩和读取。

```mermaid
flowchart LR
    A["Mod A（例：Arke）"] <-->|运行时解析 C11 ABI| H["Harness.dll<br/>(Core Hub + LeviLamina Host)"]
    B["Mod B（例：MiniHUD / World Atlas）"] <-->|运行时解析 C11 ABI| H
    C["Mod C（例：Item Scroller / ModMenu）"] <-->|运行时解析 C11 ABI| H
```

### 分层

| 层 | 路径 | 职责 |
|---|---|---|
| 公开 C11 ABI | `include/harness/harness.h` | 唯一边界。用 `Harness_Find()` 动态解析，无需链接，未安装时 Mod 也能运行 |
| 约定常量 | `include/harness/conventions.h` | 通用 MIME/模式类型、优先级、HUD 分组常量、字符串写入辅助 |
| C++20 封装 | `include/harness/harness.hpp` | RAII（`Resource` / `ServiceLease` / `DispatchResult` / `ScopedRegistration`），不依赖加载顺序的 `ServiceTracker` / `ResourceWatcher` |
| 与游戏无关的核心 | `src/core/` | 事件、资源、服务、HUD、按键、设置的枢纽本体。不依赖 LeviLamina，可单独测试 |
| LeviLamina 宿主 | `src/host/` | `NativeMod` 生命周期、`Logger`、每帧主线程处理（挂钩 `MinecraftGame::update`，菜单界面也会运行；失败时使用 `ClientThreadExecutor`） |

## 线程、锁与安全卸载

1. **回调执行期间不持有枢纽锁**
   - 所有事件、资源供给、按键、设置和保存回调都在释放 `mMutex` 的状态下调用。
   - 在回调中重入调用 `publish` / `subscribe` / `remove` / `acquireResource` 等是安全的。
2. **DLL 安全卸载（排空保证）**
   - 每个回调注册都有一个 `CallbackSlot`（`active` 加 `inFlight` 计数器）。
   - `remove()` / `close()` 先把对应槽设为 `active = false`，再等待其他线程上正在执行的回调全部结束。
   - 在自己的回调中 `remove()` 自身，会通过 `thread_local` 调用栈识别，不会死锁。
3. **跨线程借用服务（`ServiceLease`）**
   - `acquireService()` 会增加目标服务 `leaseSlot` 的 `inFlight`。
   - 服务所属 Mod 调用 `remove()` 或 `close()` 时，先同步触发 `harness:service.removed`，然后**等待其他线程持有的所有 `HarnessServiceLease` 通过 `releaseService()` 归还**。
   - 这样可避免在其他线程调用其函数表时，提供方 DLL 被卸载。
   - 借用记在获取它的线程上。等待自己持有的借用会卡死，因此移除照常完成并返回 `HARNESS_E_BUSY`。
4. **异常边界**
   - 回调中抛出的 C++ 异常由枢纽捕获并记录日志，不会影响调用方或其他 Mod。
5. **事件循环**
   - 回调中触发的事件嵌套超过 16 层时，不再投递，并记录一次错误。`publish` / `dispatchEvent` 返回 `HARNESS_E_FULL`。
6. **注意互相等待**
   - `remove()` / `close()` 会等待其他线程上正在执行的回调。持有该回调需要的锁时调用会卡死；两个回调互相 `remove()` 对方也一样。

## 命名空间与所有权

- `open("Item Scroller", "1.0.0", &mod)` 得到的命名空间是 `item_scroller`（转为小写，`[a-z0-9_.-]` 以外的字符变为 `_`）。
- `"harness"` 是内置生命周期事件的保留命名空间。
- **注册、更新、发布**：只能在自己的命名空间（`item_scroller:...`）。写入其他 Mod 的命名空间会返回 `HARNESS_E_OWNER`。
- **读取、订阅、挂钩、调用**：对所有 Mod 开放（双向协作）。

## 不依赖加载顺序

借助以下机制，A 和 B 谁先加载都没有关系。

- **服务**：`harness::ServiceTracker<T>`（启动时用 `getService` 检查是否已存在，并订阅 `harness:service.added` / `harness:service.removed`）。调用时用 `borrow()` 取得 `ServiceLease<T>`。
- **资源**：`harness::ResourceWatcher`（启动时调用 `acquireResource`，并订阅 `harness:resource.changed` / `harness:resource.removed`）。
- **manifest.json**：指定 `"optionalDependencies": [{ "name": "Harness" }]` 后，安装了 Harness 时它会先加载。

## ABI 兼容规则

- 所有公开结构体都以 `uint32_t structSize` 开头。请设置为 `sizeof(*s)`。
- 接收方接受不小于 v1 的任意大小，忽略末尾不认识的字段。读取新增字段前先检查 `structSize`。
- 只要调用过一次 `Harness_GetApi()`，`Harness.dll` 就会留在内存中直到进程结束。即使 Harness 被卸载，其他 Mod 持有的函数表仍然有效。
- 未来版本（v2 及以后）**只在末尾追加**函数、结构体字段和枚举值。
- x64 下的结构体大小由 [Api.cpp](../src/core/Api.cpp) 中的 `static_assert` 固定。
