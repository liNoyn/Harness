/* SPDX-License-Identifier: MIT
 * Shows LHolo's hotkeys to other mods and lets them be changed, through the C
 * function LHolo exports for this (lholo_get_hud_control_api_v1). LHolo itself
 * is not modified, linked or needed: without it this mod does nothing.
 */
#include "harness/harness.hpp"
#include "harness/keys.h"

#include "ll/api/mod/NativeMod.h"
#include "ll/api/mod/RegisterHelper.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace {

/* LHolo's ABI, version 1. Every function returns 0 when it is refused. */
struct LHoloHotkey {
    uint32_t size, id, key, modifiers, contexts;
    char     label[128];
};
struct LHoloApi {
    uint32_t size, version;
    uint32_t (*hotkeyCount)(void);
    uint32_t (*readHotkey)(uint32_t id, LHoloHotkey* out);
    uint32_t (*writeHotkey)(uint32_t id, uint32_t key, uint32_t modifiers, uint32_t operation); /* 0 set, 1 clear */
    void* readLayout;
    void* writeLayout;
};
using LHoloGetApi = uint32_t (*)(uint32_t version, LHoloApi* out);

constexpr uint32_t kControl = 1, kAlt = 2, kShift = 4;

/* Asked anew every time: LHolo answers only while it is enabled. */
std::optional<LHoloApi> lholo() {
    HMODULE dll = GetModuleHandleW(L"LHolo.dll");
    auto    get = dll ? reinterpret_cast<LHoloGetApi>(GetProcAddress(dll, "lholo_get_hud_control_api_v1")) : nullptr;
    LHoloApi api{};
    api.size = sizeof(api);
    if (!get || !get(1, &api)) return std::nullopt;
    return api;
}

std::string toKeys(uint32_t key, uint32_t modifiers) {
    char name[16];
    if (!Harness_KeyNameOf(static_cast<int>(key), name, sizeof(name))) return {};
    std::string keys;
    if (modifiers & kControl) keys += "CONTROL,";
    if (modifiers & kShift) keys += "SHIFT,";
    if (modifiers & kAlt) keys += "ALT,";
    return keys + name;
}

/* LHolo takes one key with modifiers, and does not tell their sides apart. */
bool fromKeys(std::string_view keys, uint32_t& key, uint32_t& modifiers) {
    key = modifiers = 0;
    while (!keys.empty()) {
        auto        comma = keys.find(',');
        std::string name;
        for (char c : keys.substr(0, comma))
            if (c != ' ') name += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        keys = comma == keys.npos ? std::string_view{} : keys.substr(comma + 1);
        switch (int code = Harness_KeyCodeOf(name.data(), name.size())) {
        case 0: return false;
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: modifiers |= kControl; break;
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: modifiers |= kShift; break;
        case VK_MENU: case VK_LMENU: case VK_RMENU: modifiers |= kAlt; break;
        default:
            if (key) return false;
            key = static_cast<uint32_t>(code);
        }
    }
    return key != 0;
}

class LHoloHarnessBridge {
public:
    static LHoloHarnessBridge& getInstance() {
        static LHoloHarnessBridge inst;
        return inst;
    }

    bool load() { return true; }

    bool enable() {
        if (!mClient.connect("LHoloHarnessBridge", "0.1.0")) return true;
        mStopping = false;
        mThread   = std::thread([this]() {
            std::unique_lock lock(mMutex);
            do {
                mClient.runOnMainThread([this]() { sync(); });
            } while (!mWake.wait_for(lock, std::chrono::seconds(1), [this]() { return mStopping; }));
        });
        return true;
    }

    bool disable() {
        {
            std::lock_guard lock(mMutex);
            mStopping = true;
        }
        mWake.notify_all();
        if (mThread.joinable()) mThread.join();
        mClient.close();
        mKeys.clear();
        return true;
    }

    bool unload() { return true; }

private:
    struct Known {
        HarnessId   id{};
        std::string keys;
    };

    void sync() {
        auto     api   = lholo();
        uint32_t count = api ? api->hotkeyCount() : 0;
        if (count == 0) {
            if (!mKeys.empty()) mClient.logInfo("LHolo is off; its keys were withdrawn.");
            for (auto const& [index, known] : mKeys) mClient.remove(known.id);
            mKeys.clear();
            return;
        }
        bool first = mKeys.empty();
        for (uint32_t i = 0; i < count; ++i) {
            LHoloHotkey hotkey{};
            hotkey.size = sizeof(hotkey);
            if (!api->readHotkey(i, &hotkey)) continue;
            hotkey.label[sizeof(hotkey.label) - 1] = '\0';
            std::string keys = toKeys(hotkey.key, hotkey.modifiers);
            std::string name = "lholoharnessbridge:hotkey." + std::to_string(i);
            auto        it   = mKeys.find(i);
            if (it == mKeys.end()) {
                std::string label = std::string("LHolo: ") + hotkey.label;
                HarnessId   id    = mClient.addKey(
                    name.c_str(), label.c_str(), keys.c_str(), nullptr, [i](char const* text) { return bind(i, text); },
                    hotkey.contexts & (HARNESS_KEY_IN_GAME | HARNESS_KEY_IN_SCREEN) /* the same two bits */
                );
                if (id) mKeys[i] = {id, keys};
            } else if (it->second.keys != keys) {
                mClient.updateKey(name.c_str(), keys.c_str());
                it->second.keys = keys;
            }
        }
        if (first) mClient.logInfo(("Shared " + std::to_string(mKeys.size()) + " LHolo hotkeys.").c_str());
    }

    static bool bind(uint32_t index, std::string_view keys) {
        auto     api = lholo();
        uint32_t key = 0, modifiers = 0;
        if (!api) return false;
        if (keys.empty()) return api->writeHotkey(index, 0, 0, 1) != 0;
        return fromKeys(keys, key, modifiers) && api->writeHotkey(index, key, modifiers, 0) != 0;
    }

    harness::Client           mClient;
    std::map<uint32_t, Known> mKeys; /* main thread */
    std::mutex                mMutex;
    std::condition_variable   mWake;
    bool                      mStopping{false};
    std::thread               mThread;
};

} // namespace

LL_REGISTER_MOD(LHoloHarnessBridge, LHoloHarnessBridge::getInstance());
