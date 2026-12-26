<div align="center">

<img src="docs/assets/icon.png" width="128" alt="Harness icon">

# Harness

**让 LeviLamina 客户端 Mod 无耦合双向协作的共享 C API 基础层。**

面向 Windows x64 Minecraft Bedrock（LeviLamina 客户端）的通用 C11 ABI 枢纽：各 Mod 无需静态链接或互相了解，即可在运行时共享事件、资源、服务、HUD、按键与设置。

[![release](https://img.shields.io/badge/release-v0.1.0-5596f6?style=flat-square)](https://github.com/liNoyn/Harness/releases)
![Minecraft Bedrock](https://img.shields.io/badge/Minecraft%20Bedrock-Windows%20x64-62b47a?style=flat-square)
[![LeviLamina](https://img.shields.io/badge/LeviLamina-26.60-4f9db8?style=flat-square)](https://github.com/LiteLDev/LeviLamina)
[![license](https://img.shields.io/badge/license-MIT-3b82f6?style=flat-square)](LICENSE)

[快速开始](#安装玩家) · [Mod SDK](#在你的-mod-中使用) · [Releases](https://github.com/liNoyn/Harness/releases) · [更新日志](CHANGELOG.md) · [反馈问题](https://github.com/liNoyn/Harness/issues) · [English](README.md) · [日本語](README.ja.md)

</div>

---

<div align="center">
  <img src="docs/assets/flowchart.zh-CN.svg" alt="Harness 架构流程图" width="100%">
</div>

Harness 本身不会在游戏中显示任何内容，玩家通常会在其他 Mod 需要时安装它。接入 Harness 的 Mod 仅在运行时通过 `Harness_Find(1)` 动态查找，不进行静态链接，即使未安装 Harness 也能正常运行。

## 核心功能

| 功能 | 说明 |
|---|---|
| **Offers（契约发现）** | 「我提供方块纹理」「我需要方块纹理」：提供方与使用方按契约自动匹配，不依赖对方 Mod 名称 |
| **事件总线** | 发布/订阅、通配符匹配、游戏主线程派发，以及可取消或改写内容的优先级同步钩子 |
| **共享资源** | 不可变、带引用计数与修订号的数据快照，同时支持按需生成（On-demand） |
| **类型化服务** | 带版本号的 C 函数指针表，通过租约机制确保对方 Mod 卸载时依然安全 |
| **HUD、按键与设置** | 跨 Mod 统一的 HUD 行、按键绑定（含跨 Mod 冲突检测与上下文区分）和设置项 |

核心为纯 C11 接口（`harness.h`），同时提供可选的仅头文件 C++20 封装（`harness.hpp`）。

## 安装（玩家）

将 `Harness-0.1.0.zip` 中的 `Harness` 文件夹解压到游戏的 `mods/` 目录即可。

## 在你的 Mod 中使用

1. 将 `include/harness/`（或 `Harness-SDK-0.1.0.zip`）复制到你的项目中，无需链接任何 `.lib` 库。
2. 在 `manifest.json` 中添加 `"optionalDependencies": [{ "name": "Harness" }]`，确保 Harness 优先加载。
3. 在 `enable()` 中连接，在 `disable()` 中关闭：

```cpp
#include "harness/offers.hpp"

harness::Client      client; // 声明在所有使用它的成员之前
harness::OfferFinder finder;

bool enable() {
    if (!client.connect("MyMod", "1.0.0")) return true; // 未安装 Harness 时继续运行

    client.setHudLine("mymod:status", "MyMod: ready");

    // 无需知道具体来源 Mod，即可获取任意提供方发布的方块纹理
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

接入 Harness 或定义自己的契约均无需修改 Harness 本体。

## 文档

指南提供[英文](README.md)、[日文](README.ja.md)和中文版本；头文件中的 API 注释为英文。

- [harness.h](include/harness/harness.h)：完整 C11 API 定义与规则
- [Offers 与契约](docs/contracts.zh-CN.md) · [C 快速入门](docs/quickstart-c.zh-CN.md) · [C API 参考](docs/c-api-reference.zh-CN.md) · [C++ 指南](docs/cpp-guide.zh-CN.md) · [架构设计](docs/architecture.zh-CN.md)
- [examples/](examples/)：两个互相协作的 C++ 示例 Mod 与一个纯 C 示例

## 兼容性

当前 API 版本为 1。后续版本只会在末尾追加函数、字段和枚举值，今天构建的 Mod 可以直接在新版 Harness 上运行。

## 构建与测试

需要 [xmake](https://xmake.io)、Visual Studio 2022 Build Tools 和 LLVM（`clang-cl`）。

```powershell
xmake f -y -m release
xmake build Harness      # -> bin/Harness/
.\tools\test.ps1         # 无需游戏运行测试
.\tools\package.ps1      # -> dist/*.zip
```

## 许可证

[MIT](LICENSE)。本项目与 LeviLamina、Mojang 或 Microsoft 无关。
