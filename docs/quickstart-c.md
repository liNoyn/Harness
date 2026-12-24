# Harness C11 quick start

[English](quickstart-c.md) · [日本語](quickstart-c.ja.md) · [简体中文](quickstart-c.zh-CN.md)

The shortest way to use `Harness.dll` from pure C11 (no C++ needed).
A complete working sample is in [examples/PureCStarter.c](../examples/PureCStarter.c).

## 1. Headers

Copy `include/harness/harness.h` (and optionally `conventions.h`) into your project. No `.lib` to link.

An optional dependency in `manifest.json` keeps the load order stable where `Harness` is installed.

```json
"optionalDependencies": [{ "name": "Harness" }]
```

## 2. Find, connect, close (minimal template)

```c
#include "harness/harness.h"

static HarnessApi const* gApi = NULL;
static HarnessMod        gMod = 0;

void mymod_enable(void) {
    /* Ask for the lowest ABI version you need (1). A mod built with newer
     * headers then still connects to an older Harness.dll, and can test for
     * new functions with HARNESS_API_HAS. */
    gApi = Harness_Find(1);
    if (!gApi) return; /* not installed: carry on without it */

    HarnessStatus st = gApi->open("My Mod", "1.0.0", &gMod);
    if (st != HARNESS_OK) {
        /* Harness_StatusString(st) gives the error name for logging */
        return;
    }
}

void mymod_disable(void) {
    if (gApi && gMod) {
        HarnessStatus st = gApi->close(gMod);
        /* On HARNESS_E_BUSY, keep your service function tables valid until
         * this thread has released its leases with releaseService(). */
        (void)st;
        gMod = 0;
    }
}
```

## 3. The usual macros

### Initializing structs (`HARNESS_ZERO_INIT`)

Every public struct begins with `structSize`. `HARNESS_ZERO_INIT(Type)` zeroes the struct and sets it.

```c
HarnessHudLine hud = HARNESS_ZERO_INIT(HarnessHudLine);
hud.name  = "my_mod:fps";
hud.text  = "FPS: 120";
hud.order = 10;
gApi->setHudLine(gMod, &hud);
```

### Probing for newer features (`HARNESS_API_HAS` / `HARNESS_STRUCT_HAS`)

A mod compiled with newer headers can run on an older `Harness.dll` if it checks before calling.

```c
if (HARNESS_API_HAS(gApi, acquireService)) {
    HarnessServiceLease lease = HARNESS_ZERO_INIT(HarnessServiceLease);
    if (gApi->acquireService("mymod:assets", 1, &lease) == HARNESS_OK) {
        /* use lease.table */
        gApi->releaseService(&lease);
    }
}
```

### Without `<windows.h>` (`HARNESS_NO_FIND`)

Define `HARNESS_NO_FIND` before including `harness.h` to get a portable C11 header with no Windows dependency (you then resolve `Harness_GetApi` yourself).
