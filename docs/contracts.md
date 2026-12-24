# Working together without knowing each other (offers and contracts)

[English](contracts.md) · [日本語](contracts.ja.md) · [简体中文](contracts.zh-CN.md)

```
MOD A ─┐                          ┌─ LLLayerRidge
MOD B ─┼─ "block pictures v1" ────┼─ World Atlas
MOD C ─┘       (Harness)          └─ Arke
```

(Mod names are examples.)

A provider posts an **offer** saying "I have data that follows this **contract**", and a consumer looks for offers by contract. Neither needs the other's mod name, and neither has to ask Harness or the other mod for a change. One mod may be on both sides.

An offer is an ordinary resource. Harness itself does not interpret its contents.

## Providing

```cpp
#include "harness/offers.hpp"

// 1. Put the data in place first
client.setResource("mymod:tex/textures/blocks/stone.png", HARNESS_TYPE_PNG, png);
// 2. Post the offer last
harness::publishOffer(client, "mymod:offer/block-textures", HARNESS_CONTRACT_BLOCK_TEXTURES,
                      "mymod:tex/", {"textures/blocks/stone.png"}, /*priority*/ 100);
```

- When the data changes, post the offer again. Consumers see that and read again.
- To stop, remove the offer with `clearResource`. `close()` removes everything.
- With many items, put the data in place over several frames so the game does not stall.

## Consuming

```cpp
harness::OfferFinder finder;
finder.start(client, HARNESS_CONTRACT_BLOCK_TEXTURES, [&] {
    for (auto const& [item, resource] : finder.resolve())
        if (auto png = client.acquireResource(resource.c_str())) use(item, png.asStringView());
}, /*receive on the game's main thread*/ true);
// in disable(), call finder.stop() before client.close()
```

Load order does not matter: offers posted earlier and offers posted later both arrive.

## Offer format

The resource **type** is the contract name. The content is one `key value` pair per line (UTF-8).

```
prefix mymod:tex/
priority 100
item textures/blocks/stone.png
item textures/blocks/dirt.png
```

| Key | Meaning |
|---|---|
| `prefix` | Required, exactly once. Must be inside your own namespace |
| `priority` | 0 if omitted |
| `item` | The data's resource name is `prefix + item` |

- If the same `item` is offered twice, the larger `priority` wins. With equal priority, the offer whose name sorts first wins.
- Lines with unknown keys are ignored, so fields can be added later.
- In C, read the lines one at a time with `Harness_NextOfferLine` from `harness/offers.h`. See `tests/peer_c.c`.

## Contracts

### `harness.block-textures.v1`: block pictures

Pictures to use in place of the game's own.

- `item`: location inside a resource pack, with extension, e.g. `textures/blocks/stone.png`
- Data type: `image/png`, readable from any thread
- Do not include pictures identical to the original

## Making your own contract

No permission or PR is needed. Use `<your namespace>.<name>.v<number>` (e.g. `mymod.waypoints.v1`) as the type and describe these three things in your README:

1. What an `item` refers to
2. The data's type and format
3. Which threads may read it

Raise the number for incompatible changes. During a transition you may post offers for both the old and the new number.

Names starting with `harness.` are for shared contracts. When several mods use the same contract, it can be added to them.

## When not to use offers

- To call a function: use a service (`addService`)
- To report something that happens once: use an event (`publish`)
- HUD lines, keys and settings: they have their own functions, shared by all mods from the start
