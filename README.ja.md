<p align="left"><a href="README.md">English</a></p>

# Harness

**Version 0.1.0** · **作者: Noyn** · **Windows x64** · **LeviLamina クライアント 26.60** · **MIT**

LeviLamina（クライアント）の MOD 同士を双方向につなぐ、共通 C11 ABI 基盤です。

```
他Mod  ⇄  Harness.dll (C API 基盤)  ⇄  他Mod
```

MOD は互いの DLL や静的インポートライブラリに依存せず、実行時ルックアップ（`Harness_Find`）だけで接続できます。`Harness.dll` が未導入の環境でもそのまま動作します。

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

`include/harness/` を自分の MOD にコピーします（C11 なら `harness.h` のみ、C++20 なら `harness.hpp`）。

```cpp
#include "harness/harness.hpp"

harness::Client client;

// enable()
if (client.connect("MiniHUD", "0.1.0")) {
    client.on("kiln:pack.changed", [](HarnessEvent const& ev, HarnessEventCtx*) {
        // ...
    }, HARNESS_PRIORITY_NORMAL, HARNESS_SUB_ON_MAIN_THREAD);
}

// disable()
client.close();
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
