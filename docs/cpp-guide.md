# Harness C++20 integration guide

[English](cpp-guide.md) · [日本語](cpp-guide.ja.md) · [简体中文](cpp-guide.zh-CN.md)

From a C++20 mod, [harness.hpp](../include/harness/harness.hpp) gives you RAII, type-safe settings and load-order independent tracking of services and resources.

## 1. Setup

1. Copy all files in `include/harness/` into your mod's `include/`.
2. Add an optional dependency to `manifest.json` (your mod still starts without Harness).

```json
"optionalDependencies": [{ "name": "Harness" }]
```

## 2. Connecting and closing

```cpp
#include "harness/harness.hpp"

class MyMod {
    harness::Client mHarness;
public:
    bool enable() {
        if (mHarness.connect("MyMod", "1.0.0")) {
            // register things here
        }
        return true;
    }
    bool disable() {
        mHarness.close(); // always close in disable()
        return true;
    }
};
```

Declare `ServiceTracker`, `ResourceWatcher` and `OfferFinder` **after** the `Client`, and `stop()` them before `close()` in `disable()`.

## 3. Services regardless of load order (`ServiceTracker` + `ServiceLease`)

Safe whether the providing mod loads before or after you, or is disabled while the game runs.

```cpp
struct AssetsV1 {
    int32_t (*packCount)(void);
};

harness::ServiceTracker<AssetsV1> mAssets;

// enable()
mAssets.start(
    mHarness,
    "mymod:assets",
    /*minVersion=*/1,
    [](uint32_t ver) { /* became available */ },
    []()             { /* was removed */ }
);

// borrow it safely whenever you need it
if (auto assets = mAssets.borrow()) {
    int32_t n = assets->packCount();
}
```

## 4. Following a resource (`ResourceWatcher`)

```cpp
harness::ResourceWatcher mShaderState;

mShaderState.start(
    mHarness,
    "arke:shader.state",
    [](harness::Resource&& res) {
        auto text = res.asStringView();
        // apply the latest state
    },
    []() {
        // clean up when the resource is removed
    }
);
```

## 5. Two-way event hooks (cancel, rewrite)

```cpp
// The hooking side (e.g. Peer B)
mHarness.on("peer_a:damage", [&](HarnessEvent const& ev, HarnessEventCtx* rawCtx) {
    harness::EventContext ctx(mHarness.api(), rawCtx);
    if (!ctx || ev.size != sizeof(int32_t)) return;
    int32_t dmg = 0;
    std::memcpy(&dmg, ev.data, sizeof(dmg));
    if (dmg <= 0) {
        ctx.cancel();
    } else {
        ctx.rewritePod(dmg * 2);
    }
}, HARNESS_PRIORITY_HIGH);

// The publishing side (e.g. Peer A)
auto res = mHarness.dispatchPod("peer_a:damage", int32_t{10});
if (!res.cancelled()) {
    int32_t finalDmg = res.modified() ? res.asPod<int32_t>().value_or(10) : 10;
}
```

## 6. HUD, keys, settings

```cpp
// HUD
mHarness.setHudLine("mymod:fps", "FPS: 120", /*order=*/10, 0xFF00FF00u, HARNESS_HUD_GROUP_PERF);

// Key binding
mHarness.addKey("mymod:toggle", "Toggle Overlay", "LEFT_CONTROL,M",
    [this]() { toggleOverlay(); },
    [this](char const* newKeys) { mBind = newKeys; return true; });

// Settings (Bool / Int / Float / Enum / String)
mHarness.addToggle("mymod:enabled", "Enabled", [&]() { return mEnabled; }, [&](bool v) { mEnabled = v; return true; });
mHarness.addInt("mymod:range", "Range", 1, 64, [&]() { return mRange; }, [&](int64_t v) { mRange = v; return true; });
mHarness.addEnum("mymod:quality", "Quality", {"Low", "High"}, [&]() { return mQuality; }, [&](int64_t v) { mQuality = v; return true; });
mHarness.setOnSave([this]() { saveConfigFile(); });
```

## 7. Working examples

- [examples/PeerAMod.cpp](../examples/PeerAMod.cpp): publishing a service, a resource, events, settings and a key
- [examples/PeerBMod.cpp](../examples/PeerBMod.cpp): using `ServiceTracker`, `ResourceWatcher` and an event-rewriting hook
- [tests/peer_c.c](../tests/peer_c.c): use from a pure C11 DLL
