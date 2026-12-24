/* SPDX-License-Identifier: MIT
 * Lightweight adapter exposing Kiln.dll's public C API onto the Harness hub.
 * Does not link against Kiln.lib or modify Kiln in any way.
 * Polls Kiln's thread-safe C API every 1 second and publishes only actual changes.
 * Also offers the block pictures of the active packs to every mod that follows
 * the contract "harness.block-textures.v1" (docs/contracts.ja.md).
 */
#include "kiln_harness_service.h"
#include "harness/harness.hpp"
#include "harness/offers.hpp"

#include "ll/api/mod/NativeMod.h"
#include "ll/api/mod/RegisterHelper.h"
#include "ll/api/service/Bedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/resources/PackInstance.h"
#include "mc/resources/ResourcePack.h"
#include "mc/resources/ResourcePackManager.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <vector>
#include <mutex>
#include <string>
#include <thread>

namespace {

using kiln_api_version_fn    = int (*)(void);
using kiln_enabled_fn        = int (*)(void);
using kiln_active_packs_fn   = int (*)(char* buf, int size);
using kiln_draws_block_fn    = int (*)(char const* bedrockName);
using kiln_request_reload_fn = int (*)(void);
using kiln_reload_busy_fn    = int (*)(void);

struct KilnRawApi {
    std::atomic<bool>      resolved{false};
    HMODULE                module{};
    kiln_api_version_fn    apiVersion{};
    kiln_enabled_fn        enabled{};
    kiln_active_packs_fn   activePacks{};
    kiln_draws_block_fn    drawsBlock{};
    kiln_request_reload_fn requestReload{};
    kiln_reload_busy_fn    reloadBusy{};

    bool tryResolve() {
        if (resolved.load(std::memory_order_acquire)) return true;
        /* Keeps Kiln.dll in memory: any thread may be inside one of its functions. */
        if (!module && !GetModuleHandleExW(0, L"Kiln.dll", &module)) return false;
        HMODULE dll = module;
        auto v  = reinterpret_cast<kiln_api_version_fn>(GetProcAddress(dll, "kiln_api_version"));
        auto en = reinterpret_cast<kiln_enabled_fn>(GetProcAddress(dll, "kiln_enabled"));
        auto ap = reinterpret_cast<kiln_active_packs_fn>(GetProcAddress(dll, "kiln_active_packs"));
        auto db = reinterpret_cast<kiln_draws_block_fn>(GetProcAddress(dll, "kiln_draws_block"));
        auto rr = reinterpret_cast<kiln_request_reload_fn>(GetProcAddress(dll, "kiln_request_reload"));
        auto rb = reinterpret_cast<kiln_reload_busy_fn>(GetProcAddress(dll, "kiln_reload_busy"));
        if (!v || !en || !ap) return false;
        apiVersion    = v;
        enabled       = en;
        activePacks   = ap;
        drawsBlock    = db;
        requestReload = rr;
        reloadBusy    = rb;
        resolved.store(true, std::memory_order_release);
        return true;
    }

    /* Only when no other mod can call the service any more. */
    void release() {
        resolved.store(false, std::memory_order_release);
        if (module) FreeLibrary(module);
        module = nullptr;
    }
};

KilnRawApi gKiln;

int svcApiVersion() { return gKiln.resolved.load(std::memory_order_acquire) && gKiln.apiVersion ? gKiln.apiVersion() : 0; }
int svcEnabled() { return gKiln.resolved.load(std::memory_order_acquire) && gKiln.enabled ? gKiln.enabled() : 0; }
int svcActivePacks(char* buf, int size) {
    return gKiln.resolved.load(std::memory_order_acquire) && gKiln.activePacks ? gKiln.activePacks(buf, size) : 0;
}
int svcDrawsBlock(char const* name) {
    return gKiln.resolved.load(std::memory_order_acquire) && gKiln.drawsBlock ? gKiln.drawsBlock(name) : 0;
}
int svcRequestReload() {
    return gKiln.resolved.load(std::memory_order_acquire) && gKiln.requestReload ? gKiln.requestReload() : 0;
}
int svcReloadBusy() {
    return gKiln.resolved.load(std::memory_order_acquire) && gKiln.reloadBusy ? gKiln.reloadBusy() : 0;
}

constexpr KilnHarnessServiceV1 kKilnService = {
    svcApiVersion,
    svcEnabled,
    svcActivePacks,
    svcDrawsBlock,
    svcRequestReload,
    svcReloadBusy,
};

std::string readActivePacks() {
    int needed = svcActivePacks(nullptr, 0);
    if (needed <= 0) return {};
    std::string packs(static_cast<size_t>(needed) + 1, '\0');
    svcActivePacks(packs.data(), static_cast<int>(packs.size()));
    packs.resize(std::strlen(packs.c_str()));
    return packs;
}

/* Reads a file from Kiln's own mounted pack, through the game, so the pictures
 * Kiln keeps in memory are found too. */
bool readKilnFile(std::string const& path, std::string& bytes) {
    auto client = ll::service::getClientInstance();
    if (!client) return false;
    bool found = false;
    client->getResourcePackManager().iteratePacks([&](PackInstance const& instance) {
        if (found) return;
        auto const& pack = instance.mPack.get();
        std::string mark;
        if (!pack->getResource(Core::PathView("jpb_generated.txt"), mark, -1)) return; /* not Kiln's */
        found = pack->getResource(Core::PathView(path), bytes, -1);
    });
    return found;
}

/* Every block picture that the game's terrain atlas names. */
std::vector<std::string> blockTextureNames() {
    auto file = ll::mod::NativeMod::current()->getModDir() / "../../data/resource_packs/vanilla/textures/terrain_texture.json";
    std::ifstream         in(file, std::ios::binary);
    std::string const     text{std::istreambuf_iterator<char>(in), {}};
    std::regex const      name("\"(textures/blocks/[a-z0-9_./-]+)\"");
    std::set<std::string> names;
    for (std::sregex_iterator it(text.begin(), text.end(), name), end; it != end; ++it) names.insert((*it)[1].str() + ".png");
    return {names.begin(), names.end()};
}

class KilnHarnessBridge {
public:
    static KilnHarnessBridge& getInstance() {
        static KilnHarnessBridge inst;
        return inst;
    }

    bool load() { return true; }

    bool enable() {
        if (!mClient.connect("KilnHarnessBridge", "0.1.0")) return true;
        mClient.logInfo("Connected to Harness. Starting 1s Kiln state poller.");

        mCandidates = blockTextureNames();
        mShared.clear();
        {
            std::lock_guard lock(mStopMutex);
            mStopping = false;
        }
        mPollThread = std::thread([this]() { pollLoop(); });
        return true;
    }

    bool disable() {
        {
            std::lock_guard lock(mStopMutex);
            mStopping = true;
        }
        mStopCv.notify_all();
        if (mPollThread.joinable()) {
            mPollThread.join();
        }
        if (mClient.close() == HARNESS_OK) gKiln.release();
        mServiceRegistered = false;
        mHasSnapshot       = false;
        mHasPublishedPacks = false;
        return true;
    }

    bool unload() { return true; }

private:
    void pollOnce() {
        if (!gKiln.tryResolve()) {
            if (!mLoggedMissing) {
                mLoggedMissing = true;
                mClient.logWarn("Kiln.dll not detected yet; will retry every 1s.");
            }
            return;
        }

        int ver  = svcApiVersion();
        int en   = svcEnabled();
        int busy = svcReloadBusy();

        if (!mServiceRegistered) {
            if (mClient.addService(KILN_HARNESS_SERVICE_NAME, KILN_HARNESS_SERVICE_VERSION, &kKilnService) != 0) {
                mServiceRegistered = true;
            }
        }

        bool first        = !mHasSnapshot;
        bool enabledDiff  = first || (en != mLastEnabled);
        bool busyDiff     = first || (busy != mLastBusy);
        bool packsChanged = false;

        /* Avoid publishing transient empty pack lists while Kiln is mid-reload. */
        std::string packs = mLastPublishedPacks;
        if (busy == 0) {
            packs        = readActivePacks();
            packsChanged = !mHasPublishedPacks || (packs != mLastPublishedPacks);
        }

        if (!enabledDiff && !busyDiff && !packsChanged) {
            return;
        }

        mHasSnapshot = true;
        mLastEnabled = en;
        mLastBusy    = busy;

        if (enabledDiff) {
            mClient.setResource(KILN_HARNESS_RES_ENABLED, HARNESS_TYPE_TEXT_PLAIN, en ? "1" : "0");
        }
        if (busyDiff) {
            mClient.setResource(KILN_HARNESS_RES_RELOAD_BUSY, HARNESS_TYPE_TEXT_PLAIN, busy ? "1" : "0");
        }
        if (packsChanged) {
            mHasPublishedPacks  = true;
            mLastPublishedPacks = packs;
            mClient.setResource(KILN_HARNESS_RES_ACTIVE_PACKS, HARNESS_TYPE_TEXT_PLAIN, packs);
        }

        std::string hudText = "Kiln: v" + std::to_string(ver) + (en ? " ON" : " OFF") +
                              (busy ? " [reloading]" : "") +
                              (mLastPublishedPacks.empty() ? " (no packs)" : (" [" + mLastPublishedPacks + "]"));
        mClient.setHudLine(KILN_HARNESS_HUD_STATUS, hudText.c_str(), 15, 0xFFFFCC66u, HARNESS_HUD_GROUP_PACKS);

        std::string logMsg = std::string(first ? "Initial Kiln state" : "Kiln state changed") +
                             ": api=v" + std::to_string(ver) +
                             " enabled=" + std::to_string(en) +
                             " busy=" + std::to_string(busy) +
                             " packs='" + mLastPublishedPacks + "'";
        mClient.logInfo(logMsg.c_str());

        if (packsChanged || enabledDiff) mClient.runOnMainThread([this, run = ++mRun] { shareTextures(run, {}); });
        if (packsChanged) {
            /* Publish as an immutable notification so no listener can corrupt the
             * payload seen by downstream subscribers. */
            mClient.publish(KILN_HARNESS_EVENT_CHANGED, mLastPublishedPacks);
        }
    }

    struct Share {
        size_t                                next{};
        int                                   frames{};
        long long                             worst{};
        std::vector<std::string>              items;
    };
    /* A few milliseconds of reading per frame; the offer comes last. */
    void shareTextures(uint64_t run, Share share) {
        if (run != mRun) return; /* the packs changed again */
        auto const begin = std::chrono::steady_clock::now();
        auto const spent = [&] {
            return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin).count();
        };
        while (share.next < mCandidates.size() && spent() < 2000) {
            auto const& item = mCandidates[share.next++];
            std::string bytes;
            if (!readKilnFile(item, bytes) || bytes.empty()) continue;
            if (mClient.setResource((KILN_HARNESS_RES_TEXTURE_PREFIX + item).c_str(), HARNESS_TYPE_PNG, bytes) == HARNESS_OK)
                share.items.push_back(item);
        }
        ++share.frames;
        if (spent() > share.worst) share.worst = spent();
        if (share.next < mCandidates.size()) {
            mClient.runOnMainThread([this, run, share] { shareTextures(run, share); });
            return;
        }
        if (share.items.empty()) mClient.clearResource(KILN_HARNESS_OFFER_TEXTURES);
        else harness::publishOffer(mClient, KILN_HARNESS_OFFER_TEXTURES, HARNESS_CONTRACT_BLOCK_TEXTURES,
                                   KILN_HARNESS_RES_TEXTURE_PREFIX, share.items, 100);
        std::set<std::string> now(share.items.begin(), share.items.end());
        for (auto const& item : mShared)
            if (!now.contains(item)) mClient.clearResource((KILN_HARNESS_RES_TEXTURE_PREFIX + item).c_str());
        mShared = std::move(now);
        mClient.logInfo(("Offered " + std::to_string(share.items.size()) + " block textures; frames=" + std::to_string(share.frames)
                         + " worst=" + std::to_string(share.worst) + "us").c_str());
    }

    void pollLoop() {
        for (;;) {
            pollOnce();
            std::unique_lock lock(mStopMutex);
            if (mStopCv.wait_for(lock, std::chrono::seconds(1), [this]() { return mStopping; })) {
                break;
            }
        }
    }

    std::vector<std::string> mCandidates;
    std::set<std::string>    mShared; /* main thread */
    std::atomic<uint64_t>    mRun{0};

    harness::Client         mClient;
    std::mutex              mStopMutex;
    std::condition_variable mStopCv;
    bool                    mStopping{false};
    std::thread             mPollThread;

    bool        mLoggedMissing{false};
    bool        mServiceRegistered{false};
    bool        mHasSnapshot{false};
    bool        mHasPublishedPacks{false};
    int         mLastEnabled{0};
    int         mLastBusy{0};
    std::string mLastPublishedPacks;
};

} // namespace

LL_REGISTER_MOD(KilnHarnessBridge, KilnHarnessBridge::getInstance());
