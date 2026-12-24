/* SPDX-License-Identifier: MIT
 * Consumer bridge verifying Kiln -> Harness -> consumer flow while reporting
 * whether lllayerridge.dll is loaded in the process.
 * Note: LLLayerRidge currently exports no public C API, so this bridge only
 * detects module presence rather than feeding data into 3LR internals.
 */
#include "../kiln_bridge/kiln_harness_service.h"
#include "harness/harness.hpp"

#include "ll/api/mod/NativeMod.h"
#include "ll/api/mod/RegisterHelper.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstring>
#include <string>

namespace {

class LLRHarnessBridge {
public:
    static LLRHarnessBridge& getInstance() {
        static LLRHarnessBridge inst;
        return inst;
    }

    bool load() { return true; }

    bool enable() {
        if (!mClient.connect("LLRHarnessBridge", "0.1.0")) return true;
        mClient.logInfo("Connected to Harness. Tracking Kiln service and checking lllayerridge.dll presence.");

        mKilnTracker.start(
            mClient,
            KILN_HARNESS_SERVICE_NAME,
            KILN_HARNESS_SERVICE_VERSION,
            [this](uint32_t ver) {
                bool llrLoaded = GetModuleHandleW(L"lllayerridge.dll") != nullptr;
                int  kilnEn    = 0;
                int  glass     = 0;
                int  stone     = 0;
                int  busy      = 0;
                if (auto kiln = mKilnTracker.borrow()) {
                    kilnEn = kiln->enabled();
                    glass  = kiln->drawsBlock("minecraft:glass");
                    stone  = kiln->drawsBlock("minecraft:stone");
                    busy   = kiln->reloadBusy();
                }
                std::string msg = "Detected lllayerridge.dll=" + std::string(llrLoaded ? "loaded" : "not_loaded") +
                                  " (module presence only; 3LR has no public C API). Kiln via Harness: svc=v" +
                                  std::to_string(ver) +
                                  " enabled=" + std::to_string(kilnEn) +
                                  " draws(glass)=" + std::to_string(glass) +
                                  " draws(stone)=" + std::to_string(stone) +
                                  " busy=" + std::to_string(busy);
                mClient.logInfo(msg.c_str());
                updateHud(llrLoaded, kilnEn != 0);
            },
            [this]() { mClient.clearHudLine("llrharnessbridge:status"); }
        );

        mEnabledWatcher.start(
            mClient,
            KILN_HARNESS_RES_ENABLED,
            [this](harness::Resource&& res) {
                bool llrLoaded = GetModuleHandleW(L"lllayerridge.dll") != nullptr;
                updateHud(llrLoaded, res.asStringView() == "1");
            },
            [this]() { mClient.clearHudLine("llrharnessbridge:status"); }
        );

        mPacksWatcher.start(
            mClient,
            KILN_HARNESS_RES_ACTIVE_PACKS,
            [this](harness::Resource&& res) {
                std::string msg = "ResourceWatcher received Kiln active_packs='" + std::string(res.asStringView()) +
                                  "' rev=" + std::to_string(res.revision());
                mClient.logInfo(msg.c_str());
            }
        );

        /* Pure observer: never mutates the notification payload. */
        mClient.on(
            KILN_HARNESS_EVENT_CHANGED,
            [this](HarnessEvent const& ev, HarnessEventCtx*) {
                std::string packs(ev.data ? static_cast<char const*>(ev.data) : "", ev.size);
                std::string msg = "Observed " + std::string(KILN_HARNESS_EVENT_CHANGED) + " packs='" + packs + "'";
                mClient.logInfo(msg.c_str());
            }
        );

        return true;
    }

    bool disable() {
        mPacksWatcher.stop();
        mEnabledWatcher.stop();
        mKilnTracker.stop();
        mClient.close();
        return true;
    }

    bool unload() { return true; }

private:
    void updateHud(bool llrLoaded, bool kilnEnabled) {
        std::string hud = std::string("Kiln via Harness (3LR DLL ") + (llrLoaded ? "detected" : "absent") +
                          ", Kiln=" + (kilnEnabled ? "ON" : "OFF") + ")";
        mClient.setHudLine("llrharnessbridge:status", hud.c_str(), 16, 0xFF66FFCCu, HARNESS_HUD_GROUP_WORLD);
    }

    harness::Client                               mClient;
    harness::ServiceTracker<KilnHarnessServiceV1> mKilnTracker;
    harness::ResourceWatcher                      mEnabledWatcher;
    harness::ResourceWatcher                      mPacksWatcher;
};

} // namespace

LL_REGISTER_MOD(LLRHarnessBridge, LLRHarnessBridge::getInstance());
