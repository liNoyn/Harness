# Harness C11 クイックスタート

[English](quickstart-c.md) · [日本語](quickstart-c.ja.md) · [简体中文](quickstart-c.zh-CN.md)

純粋な C11（C++ 不要）から `Harness.dll` を利用するための最短ガイドです。
動作する完全サンプルは [examples/PureCStarter.c](../examples/PureCStarter.c) にあります。

## 1. ヘッダーの配置

`include/harness/harness.h`（任意で `conventions.h`）を自分のプロジェクトへコピーします。`.lib` のリンクは不要です。

`manifest.json` に任意依存を追加しておくと、`Harness` 導入環境で読み込み順が安定します。

```json
"optionalDependencies": [{ "name": "Harness" }]
```

## 2. 検出・接続・終了（最小テンプレート）

```c
#include "harness/harness.h"

static HarnessApi const* gApi = NULL;
static HarnessMod        gMod = 0;

void mymod_enable(void) {
    /* 必要な最低 ABI 版 (1) を渡すことで、新しいヘッダーでビルドしても
     * 古い Harness.dll 上で接続でき、HARNESS_API_HAS で新機能を判定できる */
    gApi = Harness_Find(1);
    if (!gApi) return; /* 未導入でもそのまま動作する */

    HarnessStatus st = gApi->open("My Mod", "1.0.0", &gMod);
    if (st != HARNESS_OK) {
        /* Harness_StatusString(st) でエラー名をログ出力可能 */
        return;
    }
}

void mymod_disable(void) {
    if (gApi && gMod) {
        HarnessStatus st = gApi->close(gMod);
        /* HARNESS_E_BUSY の場合は、このスレッドが持つサービス借用が
         * releaseService() されるまで自前のサービス関数表を有効に保つ */
        (void)st;
        gMod = 0;
    }
}
```

## 3. 定番マクロの使い方

### 構造体の安全初期化（`HARNESS_ZERO_INIT`）

すべての公開構造体は先頭に `structSize` を持ちます。`HARNESS_ZERO_INIT(Type)` を使うとゼロ初期化と `structSize` 設定を同時に行えます。

```c
HarnessHudLine hud = HARNESS_ZERO_INIT(HarnessHudLine);
hud.name  = "my_mod:fps";
hud.text  = "FPS: 120";
hud.order = 10;
gApi->setHudLine(gMod, &hud);
```

### 将来バージョン向けプローブ（`HARNESS_API_HAS` / `HARNESS_STRUCT_HAS`）

新しいヘッダーでコンパイルした MOD が古い `Harness.dll` 上で動く場合でも、存在確認してから安全に呼び出せます。

```c
if (HARNESS_API_HAS(gApi, acquireService)) {
    HarnessServiceLease lease = HARNESS_ZERO_INIT(HarnessServiceLease);
    if (gApi->acquireService("mymod:assets", 1, &lease) == HARNESS_OK) {
        /* lease.table を利用 */
        gApi->releaseService(&lease);
    }
}
```

### `<windows.h>` を含めたくない場合（`HARNESS_NO_FIND`）

`#define HARNESS_NO_FIND` を定義してから `harness.h` をインクルードすると、Windows ヘッダーに一切依存しない純粋なポータブル C11 ヘッダーになります（`Harness_GetApi` は独自に解決してください）。
