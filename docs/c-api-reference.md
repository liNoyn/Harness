# Harness C11 ABI reference (v1)

[English](c-api-reference.md) · [日本語](c-api-reference.ja.md) · [简体中文](c-api-reference.zh-CN.md)

Header: [harness.h](../include/harness/harness.h) / Conventions: [conventions.h](../include/harness/conventions.h)

## 1. Discovery, connection and helper macros

```c
#include "harness/harness.h"

HarnessApi const* api = Harness_Find(1); /* lowest ABI version you need */
HarnessMod mod = 0;
if (api && api->open("MyMod", "1.0.0", &mod) == HARNESS_OK) {
    /* register, subscribe, ... */
}
/* always in disable() */
if (api && mod) {
    api->close(mod);
    mod = 0;
}
```

- `HARNESS_ZERO_INIT(Type)`: zeroes a struct and sets `structSize` to `sizeof(Type)` (C11 and C++20).
- `HARNESS_API_HAS(api, field)`: checks `api->structSize` and non-NULL to tell whether a newer function exists.
- `HARNESS_STRUCT_HAS(ptr, Type, field)`: tells whether `ptr->structSize` covers the field.
- `Harness_StatusString(status)`: turns a `HarnessStatus` into text such as `"HARNESS_OK"`.
- `#define HARNESS_NO_FIND`: define before including to get a pure C11 header without `<windows.h>`.
- **Exceptions and outputs**: no C++ exception crosses the `HarnessApi` boundary (internal ones become `HARNESS_E_INTERNAL`). Output arguments and handles of `acquireResource` / `acquireService` / `getService` / `dispatchEvent` / `open` are zeroed on failure, so calling `release*` by mistake is safe.

### Status codes (`HarnessStatus`)

| Constant | Value | Meaning |
|---|---|---|
| `HARNESS_OK` | 0 | Success |
| `HARNESS_E_ARGUMENT` | 1 | NULL, malformed name, `structSize` too small, unknown flag, type mismatch |
| `HARNESS_E_MOD` | 2 | `HarnessMod` handle not open or already closed |
| `HARNESS_E_OWNER` | 3 | Operation on another mod's namespace or registration ID |
| `HARNESS_E_EXISTS` | 4 | Already registered (mod name or namespace, service/key/setting, second reply) |
| `HARNESS_E_NOT_FOUND` | 5 | No such target, or older than the requested version |
| `HARNESS_E_REJECTED` | 6 | Out of range, read-only, event not hookable, callback refused or threw |
| `HARNESS_E_FULL` | 7 | Client-thread queue full, host stopping, or events nested too deep (16) |
| `HARNESS_E_CANCELLED` | 8 | A hook cancelled `dispatchEvent` |
| `HARNESS_E_INTERNAL` | 9 | Internal error |
| `HARNESS_E_BUSY` | 10 | Removed, but the calling thread still holds a lease on the service |

## 2. Lifecycle and diagnostics

- `open(name, version, &outMod)`: connects a mod. Publishes `harness:mod.opened`.
- `close(mod)`: removes all of the mod's registrations and waits for running callbacks and service leases. It does not wait for the calling thread's own leases: it completes the removal and returns `HARNESS_E_BUSY` (keep the service table valid until they are released).
- `remove(mod, id)`: removes one registration (subscription, provider, service, key, setting) and waits for running calls. `HARNESS_E_BUSY` as for `close`.
- `log(mod, level, text)`: writes to the host logger (`HARNESS_LOG_ERROR/WARN/INFO/DEBUG`).
- `readMods(cb, user)`: lists connected mods by name.
- `getModInfo(nameOrNamespace, cb, user)`: looks up one mod by name or namespace.
- `getStats(&outStats)`: registration counts, events delivered and HUD revision.
- `runOnMainThread(mod, fn, user)`: runs later on the client thread (discarded if not run before `close` or before Harness stops).
- `isMainThread()`: 1 on the client thread, otherwise 0.

## 3. Event bus

### Built-in lifecycle events

| Constant | Event name | Payload |
|---|---|---|
| `HARNESS_EVENT_MOD_OPENED` | `harness:mod.opened` | Mod name (NUL-terminated) |
| `HARNESS_EVENT_MOD_CLOSED` | `harness:mod.closed` | Mod name (NUL-terminated) |
| `HARNESS_EVENT_RESOURCE_CHANGED` | `harness:resource.changed` | Resource name (NUL-terminated) |
| `HARNESS_EVENT_RESOURCE_REMOVED` | `harness:resource.removed` | Resource name (NUL-terminated) |
| `HARNESS_EVENT_SERVICE_ADDED` | `harness:service.added` | Service name (NUL-terminated) |
| `HARNESS_EVENT_SERVICE_REMOVED` | `harness:service.removed` | Service name (NUL-terminated) |
| `HARNESS_EVENT_HUD_CHANGED` | `harness:hud.changed` | HUD line name (NUL-terminated) |
| `HARNESS_EVENT_KEY_ADDED` | `harness:key.added` | Key name (NUL-terminated) |
| `HARNESS_EVENT_KEY_CHANGED` | `harness:key.changed` | Key name (NUL-terminated) |
| `HARNESS_EVENT_KEY_REMOVED` | `harness:key.removed` | Key name (NUL-terminated) |
| `HARNESS_EVENT_SETTING_ADDED` | `harness:setting.added` | Setting name (NUL-terminated) |
| `HARNESS_EVENT_SETTING_CHANGED` | `harness:setting.changed` | Setting name (NUL-terminated) |
| `HARNESS_EVENT_SETTING_REMOVED` | `harness:setting.removed` | Setting name (NUL-terminated) |
| `HARNESS_EVENT_HUB_SHUTTING_DOWN` | `harness:hub.shutting_down` | None (size = 0) |

### Functions

- `subscribe(mod, &desc, &outId)`
  - `desc.pattern`: exact (`"mymod:pack.changed"`), prefix (`"mymod:*"`), everything (`"*"`)
  - `desc.priority`: higher runs first (equal priority: registration order)
  - `desc.flags`: `HARNESS_SUB_ON_MAIN_THREAD` (delivered later on the client thread), `HARNESS_SUB_RECEIVE_CANCELLED` (also receive cancelled events)
- `publish(mod, event, data, size)`: one-way notification (no heap allocation with no subscribers).
- `dispatchEvent(mod, &req, &result)`: synchronous dispatch that can be hooked. `req.flags` may include `HARNESS_EVENT_CANCELLABLE` / `HARNESS_EVENT_MUTABLE`. Returns `HARNESS_E_CANCELLED` if cancelled.
- `releaseDispatchResult(&result)`: release when `result.handle != NULL`.
- `cancelEvent(ctx)` / `rewriteEvent(ctx, data, size)`: valid only inside a synchronous hook. A rewrite is seen at once by later hooks, `result` and asynchronous subscribers.

## 4. Shared resources

- `setResource(mod, name, type, data, size)`: stores an immutable, 16-byte aligned snapshot. The revision keeps increasing even across `clearResource`. A number is kept per name, so reuse names instead of making a new one each time.
- `clearResource(mod, name)`: removes a static resource (a `HarnessResource` already acquired stays valid until `releaseResource`).
- `provideResources(mod, prefix, fn, user, &outId)`: on-demand supply when there is no static resource. Falls back from the longest prefix.
- `replyResource(reply, type, data, size)`: call at most once inside a `provideResources` callback (`revision = 0` means unversioned; do not use `0` to detect changes).
- `replyResourceVersioned(reply, type, data, size, revision)`: reply with a revision (`>= 1`) the provider manages. Return the same number while the content is unchanged so consumers can cache.
- `acquireResource(name, &out)` / `releaseResource(&res)`: reference-counted acquire and release.
- `readResources(prefix, cb, user)`: lists static resources.
- `resourceRevision(name)`: current revision (0 if not registered).

## 5. Typed services

- `addService(mod, name, version, table, &outId)`: publishes a function table (not copied: keep it valid until `remove`/`close` returns).
- `getService(name, minVersion, &outTable, &outVersion)`: fast lookup (drop your cached pointer on `harness:service.removed`).
- `acquireService(name, minVersion, &outLease)` / `releaseService(&lease)`: **unload-safe scoped borrow**. Recommended for calls from several threads.
- `readServices(prefix, cb, user)`: lists registered services.

## 6. Shared hubs (HUD, keys, settings)

### HUD
- `setHudLine(mod, &line)` / `clearHudLine(mod, name)` / `readHud(cb, user)` / `hudRevision()`
- Sorted by `(order ascending, name ascending)`.

### Key bindings
- `addKey(mod, &key, &outId)` / `updateKey(mod, name, keys)` / `bindKey(name, keys)` / `pressKey(name)` / `readKeys(cb, user)`
- `readKeyConflicts(name, cb, user)`: lists other mods' keys that clash with this one. `conflicts` in `readKeys` is their count. Clashes within one mod are not counted.
- `key.contexts`: where the key is used. `HARNESS_KEY_IN_GAME` (no screen open), `HARNESS_KEY_IN_SCREEN` (a screen is open), 0 for both. Keys whose contexts do not overlap do not clash.
- Write keys with the names in `harness/keys.h`, joined by `,` (e.g. `LEFT_CONTROL,C`). Differences of case, order, `+` separators and aliases such as `LCTRL` are absorbed. `CONTROL`, `SHIFT` and `ALT` without a side clash with either side.
- Inside `onBind` you may call `updateKey` to store your own spelling; that is what remains.
- `onBind` runs on the thread that called `bindKey`. Return 0 to refuse if that thread must not touch your key settings.

### Settings
- Types: `HARNESS_VAL_BOOL`, `HARNESS_VAL_INT`, `HARNESS_VAL_FLOAT`, `HARNESS_VAL_ENUM`, `HARNESS_VAL_STRING`
- Flags: `HARNESS_SETTING_HIDDEN`, `HARNESS_SETTING_READ_ONLY`
- `addSetting(mod, &setting, &outId)` / `getSetting(name, &val)` / `setSetting(name, &val)` / `readSettings(prefix, cb, user)`
- `get` writes the value into `out`. Copy strings into `out->text` (`Harness_WriteStringValue`). Replacing the `out->text` pointer, or an ENUM out of range, gives `HARNESS_E_REJECTED`.
- `setOnSave(mod, fn, user)` / `notifySettingsSaved(modNameOrNull)`: a mod name that is not connected gives `HARNESS_E_NOT_FOUND`.
