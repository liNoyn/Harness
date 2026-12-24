# Harness C++20 集成指南

[English](cpp-guide.md) · [日本語](cpp-guide.ja.md) · [简体中文](cpp-guide.zh-CN.md)

C++20 的 Mod 使用 [harness.hpp](../include/harness/harness.hpp)，可以获得 RAII、类型安全的设置操作，以及不依赖加载顺序的服务/资源跟踪。

## 1. 引入步骤

1. 把 `include/harness/` 中的所有文件复制到自己 Mod 的 `include/`。
2. 在 `manifest.json` 中添加可选依赖（未安装 Harness 时 Mod 仍能启动）。

```json
"optionalDependencies": [{ "name": "Harness" }]
```

## 2. 连接与关闭

```cpp
#include "harness/harness.hpp"

class MyMod {
    harness::Client mHarness;
public:
    bool enable() {
        if (mHarness.connect("MyMod", "1.0.0")) {
            // 在这里进行各种注册
        }
        return true;
    }
    bool disable() {
        mHarness.close(); // 务必在 disable() 中关闭
        return true;
    }
};
```

`ServiceTracker`、`ResourceWatcher`、`OfferFinder` 要声明在 `Client` **之后**，并在 `disable()` 中于 `close()` 之前 `stop()`。

## 3. 不受加载顺序影响的服务协作（`ServiceTracker` + `ServiceLease`）

无论提供方 Mod 先加载还是后加载，或在运行中被禁用，都可以安全调用。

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
    [](uint32_t ver) { /* 已可用 */ },
    []()             { /* 已移除 */ }
);

// 任何时候都可以安全借用并调用
if (auto assets = mAssets.borrow()) {
    int32_t n = assets->packCount();
}
```

## 4. 自动跟随资源（`ResourceWatcher`）

```cpp
harness::ResourceWatcher mShaderState;

mShaderState.start(
    mHarness,
    "arke:shader.state",
    [](harness::Resource&& res) {
        auto text = res.asStringView();
        // 应用最新状态
    },
    []() {
        // 资源被删除时清理
    }
);
```

## 5. 双向事件挂钩（取消、改写）

```cpp
// 挂钩方（例：Peer B）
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

// 发布方（例：Peer A）
auto res = mHarness.dispatchPod("peer_a:damage", int32_t{10});
if (!res.cancelled()) {
    int32_t finalDmg = res.modified() ? res.asPod<int32_t>().value_or(10) : 10;
}
```

## 6. HUD、按键、设置

```cpp
// HUD
mHarness.setHudLine("mymod:fps", "FPS: 120", /*order=*/10, 0xFF00FF00u, HARNESS_HUD_GROUP_PERF);

// 按键绑定
mHarness.addKey("mymod:toggle", "Toggle Overlay", "LEFT_CONTROL,M",
    [this]() { toggleOverlay(); },
    [this](char const* newKeys) { mBind = newKeys; return true; });

// 设置（Bool / Int / Float / Enum / String）
mHarness.addToggle("mymod:enabled", "Enabled", [&]() { return mEnabled; }, [&](bool v) { mEnabled = v; return true; });
mHarness.addInt("mymod:range", "Range", 1, 64, [&]() { return mRange; }, [&](int64_t v) { mRange = v; return true; });
mHarness.addEnum("mymod:quality", "Quality", {"Low", "High"}, [&]() { return mQuality; }, [&](int64_t v) { mQuality = v; return true; });
mHarness.setOnSave([this]() { saveConfigFile(); });
```

## 7. 可运行的示例

- [examples/PeerAMod.cpp](../examples/PeerAMod.cpp)：发布服务、资源、事件、设置和按键
- [examples/PeerBMod.cpp](../examples/PeerBMod.cpp)：使用 `ServiceTracker` / `ResourceWatcher` / 改写事件的挂钩
- [tests/peer_c.c](../tests/peer_c.c)：纯 C11 DLL 的使用示例
