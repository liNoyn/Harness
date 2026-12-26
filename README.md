<div align="center">

<img src="docs/assets/icon.png" width="128" alt="Harness icon">

# Harness

**Connect LeviLamina client mods without coupling.**

A shared C11 ABI hub for Minecraft Bedrock client mods on LeviLamina (Windows x64) — exchange events, resources, services, HUD lines, keybinds, and settings at run time without linking against each other.

[![release](https://img.shields.io/badge/release-v0.1.0-5596f6?style=flat-square)](https://github.com/liNoyn/Harness/releases)
![Minecraft Bedrock](https://img.shields.io/badge/Minecraft%20Bedrock-Windows%20x64-62b47a?style=flat-square)
[![LeviLamina](https://img.shields.io/badge/LeviLamina-26.60-4f9db8?style=flat-square)](https://github.com/LiteLDev/LeviLamina)
[![license](https://img.shields.io/badge/license-MIT-3b82f6?style=flat-square)](LICENSE)

[Get started](#install-players) · [Mod SDK](#use-it-in-your-mod) · [Releases](https://github.com/liNoyn/Harness/releases) · [Changelog](CHANGELOG.md) · [Report an issue](https://github.com/liNoyn/Harness/issues) · [日本語](README.ja.md) · [简体中文](README.zh-CN.md)

</div>

---

<div align="center">
  <img src="docs/assets/flowchart.svg" alt="Harness Architecture Flowchart" width="100%">
</div>

Harness does nothing visible by itself. Players install it because a mod asks for it. Mods look it up at run time (`Harness_Find(1)`), never link against it, and keep working when it is not installed.

## What it offers

| | |
|---|---|
| **Offers** | "I have block pictures", "I need block pictures": providers and consumers find each other by contract, not by mod name |
| **Events** | publish and subscribe, wildcards, delivery on the game thread, hooks that cancel or rewrite |
| **Resources** | immutable, reference-counted data with revisions; also produced on demand |
| **Services** | versioned function tables that are safe to use while the other mod is being unloaded |
| **HUD lines, keys, settings** | one list for all mods, with key conflicts across mods |

It is a plain C11 interface (`harness.h`), with an optional header-only C++20 wrapper (`harness.hpp`).

## Install (players)

Extract the `Harness` folder from `Harness-0.1.0.zip` into the game's `mods/` folder.

## Use it in your mod

1. Copy `include/harness/` (or `Harness-SDK-0.1.0.zip`) into your project. There is no library to link.
2. Add `"optionalDependencies": [{ "name": "Harness" }]` to your `manifest.json`, so that Harness loads first.
3. Connect in `enable()` and close in `disable()`:

```cpp
#include "harness/offers.hpp"

harness::Client      client; // before everything that uses it
harness::OfferFinder finder;

bool enable() {
    if (!client.connect("MyMod", "1.0.0")) return true; // no Harness: carry on without it

    client.setHudLine("mymod:status", "MyMod: ready");

    // Use the block pictures of whichever mods provide them.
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

You need no permission or change in Harness to connect your mod, or to define your own contract.

## Documentation

The guides are available in English, [Japanese](README.ja.md) and [Chinese](README.zh-CN.md); the headers are documented in English.

- [harness.h](include/harness/harness.h): the whole C API with its rules
- [Offers and contracts](docs/contracts.md) · [C quick start](docs/quickstart-c.md) · [C API reference](docs/c-api-reference.md) · [C++ guide](docs/cpp-guide.md) · [Architecture](docs/architecture.md)
- [examples/](examples/): two C++ mods that work together, and a pure C one

## Compatibility

The API version is 1. Later versions only add functions, fields and values at the end, so a mod built today keeps working with a newer Harness.

## Build

Needs [xmake](https://xmake.io), Visual Studio 2022 Build Tools and LLVM (`clang-cl`).

```powershell
xmake f -y -m release
xmake build Harness      # -> bin/Harness/
.\tools\test.ps1         # tests, without the game
.\tools\package.ps1      # -> dist/*.zip
```

## License

[MIT](LICENSE). Not affiliated with LeviLamina, Mojang or Microsoft.
