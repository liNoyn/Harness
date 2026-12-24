# Harness architecture

[English](architecture.md) · [日本語](architecture.ja.md) · [简体中文](architecture.zh-CN.md)

## Overview

Harness is a two-way hub: **other mod ⇄ Harness.dll (C API) ⇄ other mod**.
There is no fixed split between providers and consumers. Every connected mod can publish, provide, subscribe, hook and read on equal terms.

```mermaid
flowchart LR
    A["Mod A (e.g. Arke)"] <-->|C11 ABI, looked up at run time| H["Harness.dll<br/>(Core Hub + LeviLamina Host)"]
    B["Mod B (e.g. MiniHUD / World Atlas)"] <-->|C11 ABI, looked up at run time| H
    C["Mod C (e.g. Item Scroller / ModMenu)"] <-->|C11 ABI, looked up at run time| H
```

### Layers

| Layer | Path | Responsibility |
|---|---|---|
| Public C11 ABI | `include/harness/harness.h` | The only boundary. Found at run time with `Harness_Find()`, no linking, mods work without Harness |
| Conventions | `include/harness/conventions.h` | Common media/schema types, priorities, HUD groups, string-writing helper |
| C++20 wrapper | `include/harness/harness.hpp` | RAII (`Resource` / `ServiceLease` / `DispatchResult` / `ScopedRegistration`), load-order independent `ServiceTracker` / `ResourceWatcher` |
| Game-independent core | `src/core/` | The hub for events, resources, services, HUD, keys and settings. No LeviLamina dependency, so it can be tested on its own |
| LeviLamina host | `src/host/` | `NativeMod` lifecycle, `Logger`, and the per-frame main-thread pump (a hook on `MinecraftGame::update`, which also runs in menus; `ClientThreadExecutor` if the hook fails) |

## Threads, locks and safe unloading

1. **No hub lock is held while a callback runs**
   - All event, resource-provider, key, setting and save callbacks are called with `mMutex` released.
   - Re-entering from a callback (`publish` / `subscribe` / `remove` / `acquireResource` and so on) is safe.
2. **Safe DLL unloading (draining)**
   - Every callback registration has a `CallbackSlot` (`active` plus an `inFlight` counter).
   - `remove()` / `close()` set the slot to `active = false`, then wait until every call running on another thread has finished.
   - Removing yourself from inside your own callback is detected with a `thread_local` call stack and does not deadlock.
3. **Borrowing services across threads (`ServiceLease`)**
   - `acquireService()` increments `inFlight` on the service's `leaseSlot`.
   - When the owning mod calls `remove()` or `close()`, `harness:service.removed` is fired synchronously, then the call **waits until every `HarnessServiceLease` held by other threads is released** with `releaseService()`.
   - This prevents the providing DLL from being unloaded while another thread is calling into its function table.
   - A lease counts for the thread that acquired it. Waiting for your own lease would hang, so the removal completes and returns `HARNESS_E_BUSY` instead.
4. **Exception boundary**
   - C++ exceptions thrown in a callback are caught and logged by the hub, so they do not affect the caller or other mods.
5. **Event loops**
   - When events raised inside callbacks nest more than 16 deep, further ones are not delivered and one error is logged. `publish` / `dispatchEvent` return `HARNESS_E_FULL`.
6. **Beware of waiting on each other**
   - `remove()` / `close()` wait for callbacks running on other threads. Calling them while holding a lock such a callback needs will hang. So will two callbacks that `remove()` each other.

## Namespaces and ownership

- `open("Item Scroller", "1.0.0", &mod)` gives the namespace `item_scroller` (lower-cased; anything outside `[a-z0-9_.-]` becomes `_`).
- `"harness"` is reserved for the built-in lifecycle events.
- **Register, update, publish**: only in your own namespace (`item_scroller:...`). Writing into another mod's namespace returns `HARNESS_E_OWNER`.
- **Read, subscribe, hook, call**: open to every mod (two-way cooperation).

## Independence from load order

The following make it irrelevant whether A or B loads first.

- **Services**: `harness::ServiceTracker<T>` (checks with `getService` at start and subscribes to `harness:service.added` / `harness:service.removed`). Use `borrow()` to get a `ServiceLease<T>` for each call.
- **Resources**: `harness::ResourceWatcher` (calls `acquireResource` at start and subscribes to `harness:resource.changed` / `harness:resource.removed`).
- **manifest.json**: with `"optionalDependencies": [{ "name": "Harness" }]`, Harness loads first when it is installed.

## ABI compatibility rules

- Every public struct begins with `uint32_t structSize`. Set it to `sizeof(*s)`.
- The receiver accepts any size from the v1 size upward and ignores trailing fields it does not know. Check `structSize` before reading a newer field.
- Once `Harness_GetApi()` has been called, `Harness.dll` stays in memory until the process exits, so function tables held by other mods stay valid even if Harness is unloaded.
- Future versions (v2 and later) **only append** to the function table, structs and enums.
- x64 struct sizes are pinned with `static_assert` in [Api.cpp](../src/core/Api.cpp).
