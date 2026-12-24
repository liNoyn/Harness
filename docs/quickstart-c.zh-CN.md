# Harness C11 快速入门

[English](quickstart-c.md) · [日本語](quickstart-c.ja.md) · [简体中文](quickstart-c.zh-CN.md)

这是从纯 C11（无需 C++）使用 `Harness.dll` 的最短指南。
可运行的完整示例见 [examples/PureCStarter.c](../examples/PureCStarter.c)。

## 1. 放置头文件

把 `include/harness/harness.h`（可选 `conventions.h`）复制到自己的项目。无需链接 `.lib`。

在 `manifest.json` 中添加可选依赖，安装了 `Harness` 时加载顺序会保持稳定。

```json
"optionalDependencies": [{ "name": "Harness" }]
```

## 2. 查找、连接、关闭（最小模板）

```c
#include "harness/harness.h"

static HarnessApi const* gApi = NULL;
static HarnessMod        gMod = 0;

void mymod_enable(void) {
    /* 传入所需的最低 ABI 版本 (1)。即使用更新的头文件编译，也能连接旧版
     * Harness.dll，并可用 HARNESS_API_HAS 判断新功能是否存在 */
    gApi = Harness_Find(1);
    if (!gApi) return; /* 未安装时照常运行 */

    HarnessStatus st = gApi->open("My Mod", "1.0.0", &gMod);
    if (st != HARNESS_OK) {
        /* 可用 Harness_StatusString(st) 在日志中输出错误名 */
        return;
    }
}

void mymod_disable(void) {
    if (gApi && gMod) {
        HarnessStatus st = gApi->close(gMod);
        /* 返回 HARNESS_E_BUSY 时，在本线程持有的服务借用通过
         * releaseService() 归还之前，保持自己的服务函数表有效 */
        (void)st;
        gMod = 0;
    }
}
```

## 3. 常用宏

### 安全初始化结构体（`HARNESS_ZERO_INIT`）

所有公开结构体都以 `structSize` 开头。`HARNESS_ZERO_INIT(Type)` 同时完成清零和设置 `structSize`。

```c
HarnessHudLine hud = HARNESS_ZERO_INIT(HarnessHudLine);
hud.name  = "my_mod:fps";
hud.text  = "FPS: 120";
hud.order = 10;
gApi->setHudLine(gMod, &hud);
```

### 探测新版本功能（`HARNESS_API_HAS` / `HARNESS_STRUCT_HAS`）

用新头文件编译的 Mod 运行在旧版 `Harness.dll` 上时，先确认存在再调用即可。

```c
if (HARNESS_API_HAS(gApi, acquireService)) {
    HarnessServiceLease lease = HARNESS_ZERO_INIT(HarnessServiceLease);
    if (gApi->acquireService("mymod:assets", 1, &lease) == HARNESS_OK) {
        /* 使用 lease.table */
        gApi->releaseService(&lease);
    }
}
```

### 不想包含 `<windows.h>` 时（`HARNESS_NO_FIND`）

在包含 `harness.h` 之前定义 `HARNESS_NO_FIND`，即可得到不依赖任何 Windows 头文件的可移植 C11 头文件（此时需自行解析 `Harness_GetApi`）。
