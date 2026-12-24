# Harness アーキテクチャ設計

[English](architecture.md) · [日本語](architecture.ja.md) · [简体中文](architecture.zh-CN.md)

## 全体構造

Harness は **「他Mod ⇄ Harness.dll (C API 基盤) ⇄ 他Mod」** の双方向ハブです。
プロバイダーとコンシューマーを固定的に分けず、接続したすべての MOD が対等に「公開・提供・購読・フック・参照」を行えます。

```mermaid
flowchart LR
    A["Mod A (例: Arke)"] <-->|C11 ABI 実行時解決| H["Harness.dll<br/>(Core Hub + LeviLamina Host)"]
    B["Mod B (例: MiniHUD / World Atlas)"] <-->|C11 ABI 実行時解決| H
    C["Mod C (例: Item Scroller / ModMenu)"] <-->|C11 ABI 実行時解決| H
```

### レイヤー分離

| レイヤー | パス | 責務 |
|---|---|---|
| 公開 C11 ABI | `include/harness/harness.h` | 唯一の境界。`Harness_Find()` による動的解決、リンク不要、未導入でも動作 |
| 規約定数 | `include/harness/conventions.h` | 共通 MIME/スキーマ型、優先度、HUD グループ定数、文字列書き込み補助 |
| C++20 ラッパー | `include/harness/harness.hpp` | RAII（`Resource` / `ServiceLease` / `DispatchResult` / `ScopedRegistration`）、ロード順非依存の `ServiceTracker` / `ResourceWatcher` |
| ゲーム非依存コア | `src/core/` | イベント・リソース・サービス・HUD・キー・設定のハブ本体。LeviLamina 非依存で単体テスト可能 |
| LeviLamina ホスト | `src/host/` | `NativeMod` ライフサイクル、`Logger`、毎フレームのメインスレッド処理（`MinecraftGame::update` のフック。メニュー画面でも動く。失敗時は `ClientThreadExecutor`） |

## スレッド・ロック・アンロード安全モデル

1. **コールバック実行中にハブロックを保持しない**
   - すべてのイベント・リソース供給・キー・設定・保存コールバックは `mMutex` を解放した状態で呼び出されます。
   - コールバック内から `publish` / `subscribe` / `remove` / `acquireResource` などを呼ぶ再入が安全に動作します。
2. **DLL アンロード安全（ドレイン保証）**
   - 各コールバック登録は `CallbackSlot`（`active` + `inFlight` カウンタ）を持ちます。
   - `remove()` / `close()` は対象スロットを `active = false` にした上で、別スレッドで実行中のコールバックがすべて完了するまで待機します。
   - コールバック自身の中から `remove()` を呼ぶ自己解除は `thread_local` の実行スタックで検出し、デッドロックしません。
3. **スレッド間サービス借用（`ServiceLease`）**
   - `acquireService()` は対象サービスの `leaseSlot` の `inFlight` をインクリメントします。
   - サービス所有 MOD が `remove()` または `close()` を呼ぶと、`harness:service.removed` を同期発火した後、**別スレッドが保持中のすべての `HarnessServiceLease` が `releaseService()` されるまで待機**します。
   - これにより、マルチスレッド環境で他 MOD の関数ポインタ表を呼び出している最中に提供側 DLL がアンロードされる競合を防ぎます。
   - 借用は取得したスレッドのものとして数えます。解除を呼んだスレッド自身の借用は、待つと固まるため待機せず、解除を完了させたうえで `HARNESS_E_BUSY` を返します。
4. **例外境界**
   - コールバック内で投げられた C++ 例外はハブ側で捕捉してログ出力し、呼び出し元や他 MOD を巻き込みません。
5. **イベントの無限ループ**
   - コールバックの中のイベントが 16 段を超えて重なると、それ以上は配送せず、エラーを 1 回記録します。`publish` / `dispatchEvent` は `HARNESS_E_FULL` を返します。
6. **待ち合いに注意**
   - `remove()` / `close()` は、別スレッドで実行中のコールバックを待ちます。そのコールバックが使うロックを持ったまま呼ぶと固まります。2 つのコールバックが互いを `remove()` する場合も同じです。

## 名前空間と所有権

- `open("Item Scroller", "1.0.0", &mod)` を呼ぶと、名前空間は `item_scroller` に正規化されます（小文字化、`[a-z0-9_.-]` 以外は `_`）。
- `"harness"` は組み込みライフサイクルイベント用の予約名前空間です。
- **登録・更新・発行**: 自分の名前空間（`item_scroller:...`）のみ許可。他 MOD の名前空間へ書き込むと `HARNESS_E_OWNER` を返します。
- **読み取り・購読・フック・呼び出し**: 全 MOD に対して自由（双方向連携）。

## ロード順非依存の設計

MOD の読み込み順（A が先か B が先か）に依存しないため、以下の仕組みを組み合わせて使います。

- **サービス**: `harness::ServiceTracker<T>`（起動時に `getService` で既存確認しつつ、`harness:service.added` / `harness:service.removed` を購読）。呼び出し時は `borrow()` で `ServiceLease<T>` を取得。
- **リソース**: `harness::ResourceWatcher`（起動時に `acquireResource` しつつ、`harness:resource.changed` / `harness:resource.removed` を購読）。
- **manifest.json**: `"optionalDependencies": [{ "name": "Harness" }]` を指定すると、Harness 導入時は Harness が先に読み込まれます。

## ABI 互換性ルール

- すべての公開構造体は先頭に `uint32_t structSize` を持ちます。呼び出し側は `sizeof(*s)` を設定してください。
- 受け取り側は v1 のサイズ以上であれば受け付け、知らない末尾のフィールドは無視します。追加フィールドを読む前に `structSize` を確認します。
- `Harness_GetApi()` を一度でも呼ぶと `Harness.dll` はプロセス終了までメモリに残ります。Harness がアンロードされても、他 MOD が持つ関数表は有効です。
- 将来のバージョン（v2 以降）では、関数表・構造体・列挙値の **末尾への追加のみ** を行います。
- x64 における構造体サイズは [Api.cpp](../src/core/Api.cpp) の `static_assert` で固定しています。
