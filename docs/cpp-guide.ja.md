# Harness C++20 統合ガイド

[English](cpp-guide.md) · [日本語](cpp-guide.ja.md) · [简体中文](cpp-guide.zh-CN.md)

C++20 の MOD からは [harness.hpp](../include/harness/harness.hpp) を使うと、RAII・型安全な設定操作・ロード順非依存のサービス/リソース追跡を簡潔に書けます。

## 1. 導入手順

1. `include/harness/`のファイルをすべて自分の MOD の `include/` にコピーします。
2. `manifest.json` に任意依存を追加します（Harness 未導入環境でも MOD は起動します）。

```json
"optionalDependencies": [{ "name": "Harness" }]
```

## 2. 接続と終了

```cpp
#include "harness/harness.hpp"

class MyMod {
    harness::Client mHarness;
public:
    bool enable() {
        if (mHarness.connect("MyMod", "1.0.0")) {
            // 各種登録
        }
        return true;
    }
    bool disable() {
        mHarness.close(); // 必ず disable() で閉じる
        return true;
    }
};
```

`ServiceTracker`・`ResourceWatcher`・`OfferFinder` は `Client` より**後に**宣言し、`disable()` では `close()` より先に `stop()` します。

## 3. ロード順を気にしないサービス連携（`ServiceTracker` + `ServiceLease`）

提供側 MOD が先に読まれても後に読まれても、ランタイム中に無効化されても安全に呼び出せます。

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
    [](uint32_t ver) { /* 利用可能になった */ },
    []()             { /* 解除された */ }
);

// 任意のタイミングで安全に借用して呼び出す
if (auto assets = mAssets.borrow()) {
    int32_t n = assets->packCount();
}
```

## 4. リソースの自動追従（`ResourceWatcher`）

```cpp
harness::ResourceWatcher mShaderState;

mShaderState.start(
    mHarness,
    "arke:shader.state",
    [](harness::Resource&& res) {
        auto text = res.asStringView();
        // 最新状態へ反映
    },
    []() {
        // リソース削除時のクリーンアップ
    }
);
```

## 5. 双方向イベントフック（キャンセル・改変）

```cpp
// フック側（例: Peer B）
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

// 発行側（例: Peer A）
auto res = mHarness.dispatchPod("peer_a:damage", int32_t{10});
if (!res.cancelled()) {
    int32_t finalDmg = res.modified() ? res.asPod<int32_t>().value_or(10) : 10;
}
```

## 6. HUD・キー・設定

```cpp
// HUD
mHarness.setHudLine("mymod:fps", "FPS: 120", /*order=*/10, 0xFF00FF00u, HARNESS_HUD_GROUP_PERF);

// キーバインド
mHarness.addKey("mymod:toggle", "Toggle Overlay", "LEFT_CONTROL,M",
    [this]() { toggleOverlay(); },
    [this](char const* newKeys) { mBind = newKeys; return true; });

// 設定（Bool / Int / Float / Enum / String）
mHarness.addToggle("mymod:enabled", "Enabled", [&]() { return mEnabled; }, [&](bool v) { mEnabled = v; return true; });
mHarness.addInt("mymod:range", "Range", 1, 64, [&]() { return mRange; }, [&](int64_t v) { mRange = v; return true; });
mHarness.addEnum("mymod:quality", "Quality", {"Low", "High"}, [&]() { return mQuality; }, [&](int64_t v) { mQuality = v; return true; });
mHarness.setOnSave([this]() { saveConfigFile(); });
```

## 7. 動作するサンプル

- [examples/PeerAMod.cpp](../examples/PeerAMod.cpp) — サービス・リソース・イベント発行・設定・キーの公開例
- [examples/PeerBMod.cpp](../examples/PeerBMod.cpp) — `ServiceTracker` / `ResourceWatcher` / イベント改変フックの利用例
- [tests/peer_c.c](../tests/peer_c.c) — 純粋な C11 DLL からの利用例
