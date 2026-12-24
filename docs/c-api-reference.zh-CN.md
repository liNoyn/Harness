# Harness C11 ABI 参考 (v1)

[English](c-api-reference.md) · [日本語](c-api-reference.ja.md) · [简体中文](c-api-reference.zh-CN.md)

头文件：[harness.h](../include/harness/harness.h) / 约定常量：[conventions.h](../include/harness/conventions.h)

## 1. 检测、连接与辅助宏

```c
#include "harness/harness.h"

HarnessApi const* api = Harness_Find(1); /* 指定所需的最低 ABI 版本 */
HarnessMod mod = 0;
if (api && api->open("MyMod", "1.0.0", &mod) == HARNESS_OK) {
    /* 注册、订阅等 */
}
/* 务必在 disable() 中调用 */
if (api && mod) {
    api->close(mod);
    mod = 0;
}
```

- `HARNESS_ZERO_INIT(Type)`：将结构体清零，并把 `structSize` 设为 `sizeof(Type)`（C11 / C++20 通用）。
- `HARNESS_API_HAS(api, field)`：检查 `api->structSize` 和非 NULL，安全判断新函数是否存在。
- `HARNESS_STRUCT_HAS(ptr, Type, field)`：判断 `ptr->structSize` 是否包含该字段。
- `Harness_StatusString(status)`：把 `HarnessStatus` 转成 `"HARNESS_OK"` 等字符串。
- `#define HARNESS_NO_FIND`：包含之前定义，可得到不依赖 `<windows.h>` 的纯 C11 头文件。
- **异常与输出保证**：C++ 异常不会穿过 `HarnessApi` 边界（内部异常返回 `HARNESS_E_INTERNAL`）。`acquireResource` / `acquireService` / `getService` / `dispatchEvent` / `open` 等的输出参数和句柄在失败时会清零，误调用 `release*` 也是安全的。

### 状态码（`HarnessStatus`）

| 常量 | 值 | 含义 |
|---|---|---|
| `HARNESS_OK` | 0 | 成功 |
| `HARNESS_E_ARGUMENT` | 1 | NULL、名称格式错误、`structSize` 不足、未定义标志、类型不符 |
| `HARNESS_E_MOD` | 2 | `HarnessMod` 句柄未连接或已关闭 |
| `HARNESS_E_OWNER` | 3 | 操作了其他 Mod 的命名空间或注册 ID |
| `HARNESS_E_EXISTS` | 4 | 已注册（Mod 名/命名空间重复，服务/按键/设置重复，重复应答） |
| `HARNESS_E_NOT_FOUND` | 5 | 目标不存在，或低于要求的版本 |
| `HARNESS_E_REJECTED` | 6 | 超出范围、只读、事件不可挂钩、回调拒绝或抛出异常 |
| `HARNESS_E_FULL` | 7 | 客户端线程队列已满、宿主停止中，或事件嵌套过深（16 层） |
| `HARNESS_E_CANCELLED` | 8 | `dispatchEvent` 被挂钩取消 |
| `HARNESS_E_INTERNAL` | 9 | 内部错误 |
| `HARNESS_E_BUSY` | 10 | 移除已完成，但调用线程自己仍借用着该服务 |

## 2. 生命周期与诊断

- `open(name, version, &outMod)`：连接 Mod，发布 `harness:mod.opened`。
- `close(mod)`：移除该 Mod 的全部注册，并等待执行中的回调和服务借用结束。不等待调用线程自己的借用：完成移除后返回 `HARNESS_E_BUSY`（归还前保持服务表有效）。
- `remove(mod, id)`：移除单个注册（订阅、资源供给、服务、按键、设置）并等待执行中的调用。`HARNESS_E_BUSY` 的处理同 `close`。
- `log(mod, level, text)`：输出到宿主日志（`HARNESS_LOG_ERROR/WARN/INFO/DEBUG`）。
- `readMods(cb, user)`：按名称顺序列出已连接的 Mod。
- `getModInfo(nameOrNamespace, cb, user)`：按名称或命名空间查询某个 Mod。
- `getStats(&outStats)`：获取各类注册数、事件投递总数和 HUD 版本号。
- `runOnMainThread(mod, fn, user)`：稍后在客户端线程执行（若在 `close` 或 Harness 停止前未执行则丢弃）。
- `isMainThread()`：当前为客户端线程返回 1，否则返回 0。

## 3. 事件总线

### 内置生命周期事件

| 常量 | 事件名 | 载荷 |
|---|---|---|
| `HARNESS_EVENT_MOD_OPENED` | `harness:mod.opened` | Mod 名（NUL 结尾） |
| `HARNESS_EVENT_MOD_CLOSED` | `harness:mod.closed` | Mod 名（NUL 结尾） |
| `HARNESS_EVENT_RESOURCE_CHANGED` | `harness:resource.changed` | 资源名（NUL 结尾） |
| `HARNESS_EVENT_RESOURCE_REMOVED` | `harness:resource.removed` | 资源名（NUL 结尾） |
| `HARNESS_EVENT_SERVICE_ADDED` | `harness:service.added` | 服务名（NUL 结尾） |
| `HARNESS_EVENT_SERVICE_REMOVED` | `harness:service.removed` | 服务名（NUL 结尾） |
| `HARNESS_EVENT_HUD_CHANGED` | `harness:hud.changed` | HUD 行名（NUL 结尾） |
| `HARNESS_EVENT_KEY_ADDED` | `harness:key.added` | 按键名（NUL 结尾） |
| `HARNESS_EVENT_KEY_CHANGED` | `harness:key.changed` | 按键名（NUL 结尾） |
| `HARNESS_EVENT_KEY_REMOVED` | `harness:key.removed` | 按键名（NUL 结尾） |
| `HARNESS_EVENT_SETTING_ADDED` | `harness:setting.added` | 设置名（NUL 结尾） |
| `HARNESS_EVENT_SETTING_CHANGED` | `harness:setting.changed` | 设置名（NUL 结尾） |
| `HARNESS_EVENT_SETTING_REMOVED` | `harness:setting.removed` | 设置名（NUL 结尾） |
| `HARNESS_EVENT_HUB_SHUTTING_DOWN` | `harness:hub.shutting_down` | 无（size = 0） |

### 函数

- `subscribe(mod, &desc, &outId)`
  - `desc.pattern`：完全匹配（`"mymod:pack.changed"`）、前缀匹配（`"mymod:*"`）、接收全部（`"*"`）
  - `desc.priority`：数值大的先执行（相同时按注册顺序）
  - `desc.flags`：`HARNESS_SUB_ON_MAIN_THREAD`（异步投递到客户端线程）、`HARNESS_SUB_RECEIVE_CANCELLED`（取消后仍接收）
- `publish(mod, event, data, size)`：单向通知（无订阅者时不分配堆内存）。
- `dispatchEvent(mod, &req, &result)`：可挂钩的同步分发。`req.flags` 可指定 `HARNESS_EVENT_CANCELLABLE` / `HARNESS_EVENT_MUTABLE`。被取消时返回 `HARNESS_E_CANCELLED`。
- `releaseDispatchResult(&result)`：当 `result.handle != NULL` 时释放。
- `cancelEvent(ctx)` / `rewriteEvent(ctx, data, size)`：仅在同步挂钩内有效。改写结果会立即反映到后续挂钩、`result` 和异步订阅者。

## 4. 共享资源

- `setResource(mod, name, type, data, size)`：保存 16 字节对齐的不可变快照。即使经过 `clearResource`，版本号仍单调递增。每个名称的编号会一直保留，请重复使用同一名称，不要每次新建。
- `clearResource(mod, name)`：删除静态资源（已获取的 `HarnessResource` 在 `releaseResource` 前仍然有效）。
- `provideResources(mod, prefix, fn, user, &outId)`：没有静态资源时按需供给。按最长前缀依次回退。
- `replyResource(reply, type, data, size)`：在 `provideResources` 回调中最多调用一次（`revision = 0` 表示无版本号，使用方不要用 `0` 判断变化）。
- `replyResourceVersioned(reply, type, data, size, revision)`：附带提供方自己管理的版本号（`>= 1`）。内容未变时返回相同编号，使用方才能正确缓存。
- `acquireResource(name, &out)` / `releaseResource(&res)`：带引用计数的获取与释放。
- `readResources(prefix, cb, user)`：列出静态资源。
- `resourceRevision(name)`：当前版本号（未注册为 0）。

## 5. 类型化服务

- `addService(mod, name, version, table, &outId)`：发布函数指针表（不复制：在 `remove`/`close` 返回前保持有效）。
- `getService(name, minVersion, &outTable, &outVersion)`：快速查找（收到 `harness:service.removed` 时丢弃缓存）。
- `acquireService(name, minVersion, &outLease)` / `releaseService(&lease)`：**卸载安全的作用域借用**。推荐用于多线程调用。
- `readServices(prefix, cb, user)`：列出已注册的服务。

## 6. 共享枢纽（HUD、按键、设置）

### HUD
- `setHudLine(mod, &line)` / `clearHudLine(mod, name)` / `readHud(cb, user)` / `hudRevision()`
- 排序为 `(order 升序, name 升序)`。

### 按键绑定
- `addKey(mod, &key, &outId)` / `updateKey(mod, name, keys)` / `bindKey(name, keys)` / `pressKey(name)` / `readKeys(cb, user)`
- `readKeyConflicts(name, cb, user)`：列出与该按键冲突的其他 Mod 的按键。`readKeys` 中的 `conflicts` 是其数量。同一 Mod 内部的重复不计。
- `key.contexts`：按键的使用场景。`HARNESS_KEY_IN_GAME`（未打开界面时）、`HARNESS_KEY_IN_SCREEN`（打开界面时），0 表示两者。场景不重叠时不算冲突。
- 按键用 `harness/keys.h` 中的名称以 `,` 连接（如 `LEFT_CONTROL,C`）。大小写、顺序、`+` 分隔、`LCTRL` 等别名的差异会被忽略。不区分左右的 `CONTROL`、`SHIFT`、`ALT` 与两侧都冲突。
- 可以在 `onBind` 中调用 `updateKey`，改成自己的写法保存，保留的就是该内容。
- `onBind` 在调用 `bindKey` 的线程上运行。若该线程不能操作自己的按键设置，返回 0 拒绝。

### 设置
- 类型：`HARNESS_VAL_BOOL`、`HARNESS_VAL_INT`、`HARNESS_VAL_FLOAT`、`HARNESS_VAL_ENUM`、`HARNESS_VAL_STRING`
- 标志：`HARNESS_SETTING_HIDDEN`、`HARNESS_SETTING_READ_ONLY`
- `addSetting(mod, &setting, &outId)` / `getSetting(name, &val)` / `setSetting(name, &val)` / `readSettings(prefix, cb, user)`
- `get` 把值写入 `out`。字符串要复制到 `out->text` 指向处（`Harness_WriteStringValue`）。替换 `out->text` 指针或 ENUM 超出范围会返回 `HARNESS_E_REJECTED`。
- `setOnSave(mod, fn, user)` / `notifySettingsSaved(modNameOrNull)`：未连接的 Mod 名返回 `HARNESS_E_NOT_FOUND`。
