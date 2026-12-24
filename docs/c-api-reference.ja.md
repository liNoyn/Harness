# Harness C11 ABI リファレンス (v1)

[English](c-api-reference.md) · [日本語](c-api-reference.ja.md) · [简体中文](c-api-reference.zh-CN.md)

ヘッダー: [harness.h](../include/harness/harness.h) / 規約定数: [conventions.h](../include/harness/conventions.h)

## 1. 検出と接続・補助マクロ

```c
#include "harness/harness.h"

HarnessApi const* api = Harness_Find(1); /* 必要な最低 ABI 版を指定 */
HarnessMod mod = 0;
if (api && api->open("MyMod", "1.0.0", &mod) == HARNESS_OK) {
    /* 登録・購読など */
}
/* disable() で必ず呼ぶ */
if (api && mod) {
    api->close(mod);
    mod = 0;
}
```

- `HARNESS_ZERO_INIT(Type)` — 構造体をゼロ初期化し、`structSize` に `sizeof(Type)` を設定（C11 / C++20 両対応）。
- `HARNESS_API_HAS(api, field)` — `api->structSize` と非 NULL を検証して新関数の有無を安全に判定。
- `HARNESS_STRUCT_HAS(ptr, Type, field)` — `ptr->structSize` が指定フィールドを含むか判定。
- `Harness_StatusString(status)` — `HarnessStatus` を `"HARNESS_OK"` 等の文字列へ変換。
- `#define HARNESS_NO_FIND` — インクルード前に定義すると `<windows.h>` 依存を外した純粋な C11 ヘッダーとして利用可能。
- **例外・出力保証**: `HarnessApi` 境界から C++ 例外が漏れることはありません（内部例外は `HARNESS_E_INTERNAL`）。`acquireResource` / `acquireService` / `getService` / `dispatchEvent` / `open` 等の出力引数・ハンドルは失敗時にゼロクリアされるため、誤って `release*` を呼んでも安全です。

### ステータスコード (`HarnessStatus`)

| 定数 | 値 | 意味 |
|---|---|---|
| `HARNESS_OK` | 0 | 成功 |
| `HARNESS_E_ARGUMENT` | 1 | NULL、名前書式不正、`structSize` 不足、未定義フラグ、型不一致 |
| `HARNESS_E_MOD` | 2 | 未接続または閉じた `HarnessMod` ハンドル |
| `HARNESS_E_OWNER` | 3 | 他 MOD の名前空間・登録 ID に対する操作 |
| `HARNESS_E_EXISTS` | 4 | 既に登録済み（MOD 名/名前空間重複、サービス/キー/設定の重複、二重応答） |
| `HARNESS_E_NOT_FOUND` | 5 | 対象が存在しない、または要求バージョン未満 |
| `HARNESS_E_REJECTED` | 6 | 範囲外、読み取り専用、フック不可イベント、コールバック拒否または例外 |
| `HARNESS_E_FULL` | 7 | クライアントスレッドキュー満杯、ホスト停止中、またはイベントの重なりすぎ（16 段） |
| `HARNESS_E_CANCELLED` | 8 | `dispatchEvent` がフックによりキャンセルされた |
| `HARNESS_E_INTERNAL` | 9 | 内部エラー |
| `HARNESS_E_BUSY` | 10 | 解除は完了したが、呼び出したスレッド自身がそのサービスをまだ借用中 |

## 2. ライフサイクル・診断

- `open(name, version, &outMod)` — MOD を接続。`harness:mod.opened` を発行。
- `close(mod)` — 当該 MOD の全登録を解除し、実行中コールバックとサービス借用（Lease）の完了を待機。呼び出したスレッド自身の借用は待たず、解除を済ませて `HARNESS_E_BUSY` を返す（返却されるまでサービス表を有効に保つこと）。
- `remove(mod, id)` — 個別登録（購読・リソース供給・サービス・キー・設定）を解除し、実行中完了を待機。`HARNESS_E_BUSY` の扱いは `close` と同じ。
- `log(mod, level, text)` — ホストロガーへ出力（`HARNESS_LOG_ERROR/WARN/INFO/DEBUG`）。
- `readMods(cb, user)` — 接続中 MOD 一覧を名前順で列挙。
- `getModInfo(nameOrNamespace, cb, user)` — 特定 MOD の情報を名前または名前空間で照会。
- `getStats(&outStats)` — 各種登録数・イベント配送総数・HUD リビジョンを取得。
- `runOnMainThread(mod, fn, user)` — クライアントスレッド上で後日実行（`close` または Harness の停止までに実行されなければ破棄）。
- `isMainThread()` — 現在クライアントスレッドなら 1、そうでなければ 0。

## 3. イベントバス

### 組み込みライフサイクルイベント

| 定数 | イベント名 | ペイロード |
|---|---|---|
| `HARNESS_EVENT_MOD_OPENED` | `harness:mod.opened` | MOD 名（NUL 終端） |
| `HARNESS_EVENT_MOD_CLOSED` | `harness:mod.closed` | MOD 名（NUL 終端） |
| `HARNESS_EVENT_RESOURCE_CHANGED` | `harness:resource.changed` | リソース名（NUL 終端） |
| `HARNESS_EVENT_RESOURCE_REMOVED` | `harness:resource.removed` | リソース名（NUL 終端） |
| `HARNESS_EVENT_SERVICE_ADDED` | `harness:service.added` | サービス名（NUL 終端） |
| `HARNESS_EVENT_SERVICE_REMOVED` | `harness:service.removed` | サービス名（NUL 終端） |
| `HARNESS_EVENT_HUD_CHANGED` | `harness:hud.changed` | HUD 行名（NUL 終端） |
| `HARNESS_EVENT_KEY_ADDED` | `harness:key.added` | キー名（NUL 終端） |
| `HARNESS_EVENT_KEY_CHANGED` | `harness:key.changed` | キー名（NUL 終端） |
| `HARNESS_EVENT_KEY_REMOVED` | `harness:key.removed` | キー名（NUL 終端） |
| `HARNESS_EVENT_SETTING_ADDED` | `harness:setting.added` | 設定名（NUL 終端） |
| `HARNESS_EVENT_SETTING_CHANGED` | `harness:setting.changed` | 設定名（NUL 終端） |
| `HARNESS_EVENT_SETTING_REMOVED` | `harness:setting.removed` | 設定名（NUL 終端） |
| `HARNESS_EVENT_HUB_SHUTTING_DOWN` | `harness:hub.shutting_down` | なし（size = 0） |

### 関数

- `subscribe(mod, &desc, &outId)`
  - `desc.pattern`: 完全一致（`"mymod:pack.changed"`）、前方一致（`"mymod:*"`）、全受信（`"*"`）
  - `desc.priority`: 大きい値ほど先に実行（同順位は登録順）
  - `desc.flags`: `HARNESS_SUB_ON_MAIN_THREAD`（非同期クライアントスレッド配送）、`HARNESS_SUB_RECEIVE_CANCELLED`（キャンセル後も受信）
- `publish(mod, event, data, size)` — 片方向通知（購読者ゼロ時はヒープ確保なし）。
- `dispatchEvent(mod, &req, &result)` — フック可能な同期ディスパッチ。`req.flags` に `HARNESS_EVENT_CANCELLABLE` / `HARNESS_EVENT_MUTABLE` を指定可能。キャンセル時は `HARNESS_E_CANCELLED` を返す。
- `releaseDispatchResult(&result)` — `result.handle != NULL` の場合に解放。
- `cancelEvent(ctx)` / `rewriteEvent(ctx, data, size)` — 同期フック内でのみ有効。改変結果は後続フックおよび `result`・非同期購読者へ即座に反映。

## 4. 共有リソース・データストア

- `setResource(mod, name, type, data, size)` — 16 バイト整列の不変スナップショットを保存。リビジョンは `clearResource` を挟んでも単調増加。名前ごとの番号は残り続けるので、毎回違う名前を作らず同じ名前を使い回す。
- `clearResource(mod, name)` — 静的リソースを削除（既存取得済みの `HarnessResource` は `releaseResource` まで有効）。
- `provideResources(mod, prefix, fn, user, &outId)` — 静的リソース未登録時のオンデマンド供給。最長プレフィックス順でフォールバック実行。
- `replyResource(reply, type, data, size)` — `provideResources` コールバック内で最大 1 回呼び出す（`revision = 0`＝更新番号なし。利用側は `0` を変化判定に使わないこと）。
- `replyResourceVersioned(reply, type, data, size, revision)` — 供給側自身が管理する更新番号（`>= 1`）を添えて返す。中身が変わっていない間は同じ番号を返すことで、利用側のキャッシュ判定が正確に機能する。
- `acquireResource(name, &out)` / `releaseResource(&res)` — 参照カウント付き取得と解放。
- `readResources(prefix, cb, user)` — 静的リソース一覧を列挙。
- `resourceRevision(name)` — 現在のリビジョン（未登録は 0）。

## 5. 型付きサービス

- `addService(mod, name, version, table, &outId)` — 関数ポインタ表を公開（コピーされないため `remove`/`close` 完了まで有効に保つ）。
- `getService(name, minVersion, &outTable, &outVersion)` — 高速ルックアップ（`harness:service.removed` でキャッシュ破棄すること）。
- `acquireService(name, minVersion, &outLease)` / `releaseService(&lease)` — **アンロード安全なスコープ借用**。マルチスレッドからの呼び出しに推奨。
- `readServices(prefix, cb, user)` — 登録済みサービス一覧を列挙。

## 6. ドメイン共通ハブ（HUD・キー・設定）

### HUD
- `setHudLine(mod, &line)` / `clearHudLine(mod, name)` / `readHud(cb, user)` / `hudRevision()`
- 並び順は `(order 昇順, name 昇順)`。

### キーバインド
- `addKey(mod, &key, &outId)` / `updateKey(mod, name, keys)` / `bindKey(name, keys)` / `pressKey(name)` / `readKeys(cb, user)`
- `readKeyConflicts(name, cb, user)` — そのキーと重なる、他の MOD のキーを列挙。`readKeys` の `conflicts` はその件数。同じ MOD の中の重なりは数えない。
- `key.contexts` — キーを使う場面。`HARNESS_KEY_IN_GAME`（画面を開いていないとき）、`HARNESS_KEY_IN_SCREEN`（画面を開いているとき）。0 は両方。場面が重ならなければ、同じキーでも重複としない。
- キーの書き方は `harness/keys.h` の名前を `,` でつなぐ（例 `LEFT_CONTROL,C`）。大小文字、順序、`+` 区切り、`LCTRL` などの別名の違いは吸収する。`CONTROL` `SHIFT` `ALT` のように左右を付けない書き方は、左右どちらとも重なる。
- `onBind` の中で `updateKey` を呼び、自分の書き方に直して保存してもよい。その内容が残る。
- `onBind` は `bindKey` を呼んだスレッドで動く。自分のキー設定に触れないスレッドなら 0 を返して断る。

### 設定
- 型: `HARNESS_VAL_BOOL`, `HARNESS_VAL_INT`, `HARNESS_VAL_FLOAT`, `HARNESS_VAL_ENUM`, `HARNESS_VAL_STRING`
- フラグ: `HARNESS_SETTING_HIDDEN`, `HARNESS_SETTING_READ_ONLY`
- `addSetting(mod, &setting, &outId)` / `getSetting(name, &val)` / `setSetting(name, &val)` / `readSettings(prefix, cb, user)`
- `get` は `out` に値を書く。文字列は `out->text` の先へコピーする（`Harness_WriteStringValue`）。`out->text` の付け替えや、範囲外の ENUM は `HARNESS_E_REJECTED` になる。
- `setOnSave(mod, fn, user)` / `notifySettingsSaved(modNameOrNull)` — 接続していない MOD 名は `HARNESS_E_NOT_FOUND`。
