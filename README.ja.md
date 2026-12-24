<div align="center">

# Harness

**LeviLamina クライアント MOD 同士を、疎結合につなぐ共通 C API 基盤。**

Minecraft Bedrock（Windows x64 / LeviLamina）向けの共通 C11 ABI ハブです。互いの DLL や静的ライブラリに依存せず、イベント・リソース・サービス・HUD・キー・設定を実行時に双方向連携できます。

[![release](https://img.shields.io/badge/release-v0.1.0-5596f6?style=flat-square)](https://github.com/liNoyn/Harness/releases)
![Minecraft Bedrock](https://img.shields.io/badge/Minecraft%20Bedrock-Windows%20x64-62b47a?style=flat-square)
[![LeviLamina](https://img.shields.io/badge/LeviLamina-26.60-4f9db8?style=flat-square)](https://github.com/LiteLDev/LeviLamina)
[![license](https://img.shields.io/badge/license-MIT-3b82f6?style=flat-square)](LICENSE)

[導入方法](#導入プレイヤー) · [Mod SDK](#クイックスタート) · [Releases](https://github.com/liNoyn/Harness/releases) · [Changelog](CHANGELOG.md) · [不具合報告](https://github.com/liNoyn/Harness/issues) · [English](README.md) · [简体中文](README.zh-CN.md)

</div>

---

<div align="center">
  <img src="docs/assets/flowchart.ja.svg" alt="Harness アーキテクチャ フローチャート" width="100%">
</div>

MOD は互いの DLL や静的インポートライブラリに依存せず、実行時ルックアップ（`Harness_Find(1)`）だけで接続できます。`Harness.dll` が未導入の環境でもそのまま動作します。

Harness だけを入れても、見た目は何も変わりません。Harness を使う MOD と一緒に入れます。

## 導入（プレイヤー）

`Harness-0.1.0.zip` の中の `Harness` フォルダーを、ゲームの `mods/` フォルダーに入れます。

## 主な機能

| 機能 | 概要 | 主な API |
|---|---|---|
| オファー | 「ブロックの画像があります」「使います」を、相手の MOD 名ではなく規格で結びつける | `offers.h` / `offers.hpp` |
| イベントバス | pub/sub、ワイルドカード（`kiln:*`, `*`）、クライアントスレッド配送、優先度付き同期フックによる **キャンセル／ペイロード改変** | `subscribe`, `publish`, `dispatchEvent`, `cancelEvent`, `rewriteEvent` |
| 共有リソース | 16 バイト整列の不変スナップショット、多段フォールバック対応オンデマンド供給、単調増加リビジョン・参照カウント管理 | `setResource`, `provideResources`, `acquireResource`, `releaseResource`, `readResources`, `resourceRevision` |
| 型付きサービス | バージョン付き C 関数ポインタ表の公開、**アンロード安全なスコープ借用 (`ServiceLease`)**、`service.added` / `service.removed` 同期通知 | `addService`, `getService`, `acquireService`, `releaseService`, `readServices` |
| ドメイン共通ハブ | HUD 行（順序・リビジョン）、キーバインド（正規化コードによる競合検出・再バインド・トリガー）、設定（5 型検証・保存通知） | `setHudLine` / `readHud`, `addKey` / `bindKey` / `pressKey`, `addSetting` / `getSetting` / `setSetting` |

## ドキュメント

- [相手を知らずに連携する（オファーと規格）](docs/contracts.ja.md)
- [C11 クイックスタート](docs/quickstart-c.ja.md)
- [C11 ABI リファレンス](docs/c-api-reference.ja.md)
- [C++20 統合ガイド](docs/cpp-guide.ja.md)
- [アーキテクチャ設計](docs/architecture.ja.md)

## クイックスタート

`include/harness/`（または `Harness-SDK-0.1.0.zip`）を自分の MOD にコピーします（C11 なら `harness.h` のみ、C++20 なら `harness.hpp`）。

```cpp
#include "harness/offers.hpp"

harness::Client      client; // これを使う変数より先に宣言する
harness::OfferFinder finder;

bool enable() {
    if (!client.connect("MyMod", "1.0.0")) return true; // Harness 未導入でもそのまま動作

    client.setHudLine("mymod:status", "MyMod: ready");

    // どの MOD が提供しているかを知らなくてもブロック画像を使える
    finder.start(client, HARNESS_CONTRACT_BLOCK_TEXTURES, [this] {
        for (auto const& [item, resource] : finder.resolve())
            if (auto png = client.acquireResource(resource.c_str())) useTexture(item, png.asStringView());
    }, /*onMainThread*/ true);
    return true;
}

bool disable() {
    finder.stop();
    client.close();
    return true;
}
```

`manifest.json` に任意依存を追加します。

```json
"optionalDependencies": [{ "name": "Harness" }]
```

## 構成

- `include/harness/harness.h` — C11 公開 ABI（動的ルックアップ専用、`structSize` による前方互換）
- `include/harness/conventions.h` — 共通メディア型・優先度・HUD グループ定数・文字列コピー補助
- `include/harness/keys.h` — キーの名前と Windows の仮想キーコードの対応（任意）
- `include/harness/offers.h` / `offers.hpp` — 相手の MOD 名を知らずに連携するための共通規格と補助（任意）
- `include/harness/harness.hpp` — C++20 ヘッダーオンリーラッパー（RAII、`ServiceTracker`、`ResourceWatcher`）
- `src/core/` — ゲーム非依存のハブ本体（スレッド安全・再入安全・アンロード安全）
- `src/host/` — LeviLamina Client ホスト接続（ログ、クライアントスレッド配送、安全シャットダウン）
- `adapters/` — Harness 未対応の MOD をつなぐ接続 MOD（Kiln、LHolo）と、LLLayerRidge の検出例
- `examples/` — 双方向連携サンプル（`PeerAMod.cpp` ⇄ `PeerBMod.cpp`）
- `tests/` — ゲーム不要のテストスイート（純粋 C11 ピア DLL `peer_c.c` + 8 スレッド並行ストレステスト含む）

## ビルドとテスト

[xmake](https://xmake.io)、Visual Studio 2022 Build Tools、LLVM（`clang-cl`）が必要です。

```powershell
xmake f -y -m release
xmake build Harness      # -> bin/Harness/
.\tools\test.ps1         # ゲームなしでテスト
.\tools\package.ps1      # -> dist/*.zip
```

## ライセンス

[MIT](LICENSE)。LeviLamina、Mojang、Microsoft とは関係ありません。
