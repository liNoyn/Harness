# 互不相识也能协作（Offer 与契约）

[English](contracts.md) · [日本語](contracts.ja.md) · [简体中文](contracts.zh-CN.md)

```
MOD A ─┐                        ┌─ LLLayerRidge
MOD B ─┼─「方块图片 v1」────────┼─ World Atlas
MOD C ─┘      (Harness)         └─ Arke
```

（Mod 名称仅为示例。）

提供方发布一个 **Offer**，表示“我有符合这个**契约**的数据”；使用方按契约查找 Offer。双方都不需要知道对方的 Mod 名称，也不需要请 Harness 或对方做任何改动。一个 Mod 可以同时是两方。

Offer 就是普通的资源。Harness 本身不解释其内容。

## 提供方

```cpp
#include "harness/offers.hpp"

// 1. 先放好数据
client.setResource("mymod:tex/textures/blocks/stone.png", HARNESS_TYPE_PNG, png);
// 2. 最后发布 Offer
harness::publishOffer(client, "mymod:offer/block-textures", HARNESS_CONTRACT_BLOCK_TEXTURES,
                      "mymod:tex/", {"textures/blocks/stone.png"}, /*priority*/ 100);
```

- 数据改变后要重新发布 Offer。使用方看到后会重新读取。
- 停止提供时用 `clearResource` 删除 Offer。`close()` 会删除全部内容。
- 数量很多时，把数据分几帧放入，游戏就不会卡顿。

## 使用方

```cpp
harness::OfferFinder finder;
finder.start(client, HARNESS_CONTRACT_BLOCK_TEXTURES, [&] {
    for (auto const& [item, resource] : finder.resolve())
        if (auto png = client.acquireResource(resource.c_str())) use(item, png.asStringView());
}, /*在游戏主线程接收*/ true);
// disable() 中先调用 finder.stop()，再调用 client.close()
```

不用关心加载顺序：之前已发布的和之后发布的 Offer 都能收到。

## Offer 格式

资源的**类型**就是契约名，内容每行一个 `键 值`（UTF-8）。

```
prefix mymod:tex/
priority 100
item textures/blocks/stone.png
item textures/blocks/dirt.png
```

| 键 | 含义 |
|---|---|
| `prefix` | 必填，只能出现一次。必须在自己的命名空间内 |
| `priority` | 省略时为 0 |
| `item` | 数据的资源名为 `prefix + item` |

- 同一个 `item` 重复时，`priority` 大者胜出；相同时，Offer 名称排序靠前者胜出。
- 不认识的键所在行会被忽略，方便以后增加字段。
- 在 C 中可用 `harness/offers.h` 的 `Harness_NextOfferLine` 逐行读取，示例见 `tests/peer_c.c`。

## 契约

### `harness.block-textures.v1`：方块图片

用于替换游戏原有图片。

- `item`：资源包内的位置（含扩展名），例如 `textures/blocks/stone.png`
- 数据类型：`image/png`，任何线程都可读取
- 不要放入与原图相同的图片

## 定义自己的契约

不需要许可，也不需要 PR。把 `<自己的命名空间>.<名称>.v<编号>`（如 `mymod.waypoints.v1`）用作类型，并在自己的 README 中写明三点：

1. `item` 指的是什么
2. 数据的类型和格式
3. 哪些线程可以读取

不兼容的改动要提高编号。过渡期间可以同时发布旧编号和新编号的 Offer。

以 `harness.` 开头的名称用于通用契约。当多个 Mod 使用同一契约时，可将其加入通用契约。

## 不适合用 Offer 的情况

- 需要调用函数：使用服务（`addService`）
- 通知一次性的事件：使用事件（`publish`）
- HUD 行、按键、设置：有专门功能，从一开始就由所有 Mod 共享
