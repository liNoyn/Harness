# 相手を知らずに連携する（オファーと規格）

[English](contracts.md) · [日本語](contracts.ja.md) · [简体中文](contracts.zh-CN.md)

```
MOD A ─┐                       ┌─ LLLayerRidge
MOD B ─┼─「ブロック画像 v1」─┼─ World Atlas
MOD C ─┘      (Harness)       └─ Arke
```

（MOD 名は例です。）

出す側は「この**規格**のデータがあります」という**オファー**（案内）を置き、使う側は規格でオファーを探します。お互いの MOD 名は要りません。Harness や相手の MOD に変更を頼む必要もありません。1 つの MOD が両方の側になっても構いません。

オファーは普通のリソースです。Harness 本体は中身を解釈しません。

## 出す側

```cpp
#include "harness/offers.hpp"

// 1. データを先に置く
client.setResource("mymod:tex/textures/blocks/stone.png", HARNESS_TYPE_PNG, png);
// 2. 最後にオファーを置く
harness::publishOffer(client, "mymod:offer/block-textures", HARNESS_CONTRACT_BLOCK_TEXTURES,
                      "mymod:tex/", {"textures/blocks/stone.png"}, /*priority*/ 100);
```

- データを変えたら、オファーも置き直します。使う側はそれを見て読み直します。
- やめるときは `clearResource` でオファーを消します。`close()` すれば全部消えます。
- 数が多いときは、データを数フレームに分けて置くと、ゲームが止まりません。

## 使う側

```cpp
harness::OfferFinder finder;
finder.start(client, HARNESS_CONTRACT_BLOCK_TEXTURES, [&] {
    for (auto const& [item, resource] : finder.resolve())
        if (auto png = client.acquireResource(resource.c_str())) use(item, png.asStringView());
}, /*ゲームのメインスレッドで受ける*/ true);
// disable() では client.close() より先に finder.stop()
```

読み込み順は気にしなくて構いません。先にあったオファーも、後から来たオファーも届きます。

## オファーの形式

リソースの**型**が規格名、中身は 1 行に 1 つの「キー 値」です（UTF-8）。

```
prefix mymod:tex/
priority 100
item textures/blocks/stone.png
item textures/blocks/dirt.png
```

| キー | 意味 |
|---|---|
| `prefix` | 必須、1 回だけ。自分の名前空間の中であること |
| `priority` | 省略時は 0 |
| `item` | データのリソース名は「prefix + item」 |

- 同じ `item` が重なったら、`priority` の大きいほうが勝ちます。同じ値なら、オファーの名前順で先のほうです。
- 知らないキーの行は無視します。後から項目を足せるようにするためです。
- C では `harness/offers.h` の `Harness_NextOfferLine` で 1 行ずつ読めます。使用例は `tests/peer_c.c` にあります。

## 規格

### `harness.block-textures.v1` — ブロックの画像

ゲームの元の画像の代わりに使う画像です。

- `item`: リソースパック内の場所（拡張子つき）。例 `textures/blocks/stone.png`
- データの型: `image/png`。どのスレッドからでも読めること
- 元の画像と同じものは入れません

## 自分の規格を作る

許可も PR も要りません。`<自分の名前空間>.<名前>.v<番号>`（例 `mymod.waypoints.v1`）を型に使い、次の 3 つを自分の README に書きます。

1. `item` が何を指すか
2. データの型と形式
3. どのスレッドから読めるか

互換性のない変更をするときは番号を上げます。移行中は、古い番号と新しい番号のオファーを両方置けます。

`harness.` で始まる名前は共通の規格用です。複数の MOD が同じ規格を使うようになったら、共通の規格に加えます。

## オファーを使わないほうがよいもの

- 関数を呼びたいとき: サービス（`addService`）
- 一瞬の出来事を知らせるとき: イベント（`publish`）
- HUD の行・キー・設定: 専用の機能があり、最初から全 MOD 共通です
