/* SPDX-License-Identifier: MIT */
#include "core/Host.h"
#include "core/Hub.h"
#include "harness/harness.h"

#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/mod/RegisterHelper.h"
#include "ll/api/thread/ClientThreadExecutor.h"
#include "mc/client/game/MinecraftGame.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace harness::host {

namespace {

constexpr size_t kMaxPendingMainThreadTasks = 4096;
constexpr size_t kMaxTasksPerFrame          = 256;

std::atomic<ll::mod::NativeMod*>  gSelf{nullptr};
std::atomic<bool>                 gAccepting{false};
std::atomic<bool>                 gFrameHookActive{false};
std::atomic<bool>                 gUseFallback{false};
std::atomic<std::thread::id>      gMainThreadId{};
std::mutex                        gQueueMutex;
std::deque<std::function<void()>> gQueue;
std::atomic<bool>                 gDraining{false};
std::mutex                        gDrainMutex;
std::condition_variable           gDrainCv;

void drainMainThreadQueue() {
    gMainThreadId.store(std::this_thread::get_id(), std::memory_order_release);

    std::vector<std::function<void()>> batch;
    {
        std::lock_guard lock(gQueueMutex);
        if (gQueue.empty()) return;
        gDraining.store(true, std::memory_order_release); /* before the queue looks empty to disable() */
        size_t count = gQueue.size() < kMaxTasksPerFrame ? gQueue.size() : kMaxTasksPerFrame;
        batch.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            batch.push_back(std::move(gQueue.front()));
            gQueue.pop_front();
        }
    }

    for (auto& fn : batch) {
        if (gAccepting.load(std::memory_order_acquire) && fn) {
            fn();
        }
    }
    gDraining.store(false, std::memory_order_release);
    {
        std::lock_guard lock(gDrainMutex);
        gDrainCv.notify_all();
    }
}

LL_TYPE_INSTANCE_HOOK(
    MainUpdateHook,
    ll::memory::HookPriority::Normal,
    MinecraftGame,
    &MinecraftGame::$update,
    void
) {
    origin();
    drainMainThreadQueue();
}

class HarnessMod {
public:
    static HarnessMod& getInstance() {
        static HarnessMod instance;
        return instance;
    }

    bool load() {
        auto* self = ll::mod::NativeMod::current().get();
        gSelf.store(self, std::memory_order_release);
        if (self) {
            self->getLogger().setFlushLevel(ll::io::LogLevel::Info);
        }
        /* Accept tasks as soon as Harness loads so early peers never lose events. */
        gAccepting.store(true, std::memory_order_release);
        return true;
    }

    bool enable() {
        gAccepting.store(true, std::memory_order_release);
        if (!gFrameHookActive.load(std::memory_order_acquire)) {
            if (MainUpdateHook::hook() == 0) {
                gUseFallback.store(false, std::memory_order_release);
                gFrameHookActive.store(true, std::memory_order_release);
            } else {
                gUseFallback.store(true, std::memory_order_release);
                if (auto* self = gSelf.load(std::memory_order_acquire)) {
                    self->getLogger().warn(
                        "Harness: MinecraftGame::update hook failed; falling back to ClientThreadExecutor."
                    );
                }
                /* Move any tasks queued between load() and enable() to the fallback executor. */
                std::deque<std::function<void()>> early;
                {
                    std::lock_guard lock(gQueueMutex);
                    early.swap(gQueue);
                }
                for (auto& fn : early) {
                    ll::thread::ClientThreadExecutor::getDefault().execute([f = std::move(fn)]() mutable {
                        gMainThreadId.store(std::this_thread::get_id(), std::memory_order_release);
                        if (gAccepting.load(std::memory_order_acquire) && f) f();
                    });
                }
            }
        }
        if (auto* self = gSelf.load(std::memory_order_acquire)) {
            self->getLogger().info(
                "Harness C API v{} enabled (per-frame client pump={}).",
                HARNESS_API_VERSION,
                gFrameHookActive.load(std::memory_order_acquire) ? "on" : "fallback"
            );
        }
        return true;
    }

    bool disable() {
        gAccepting.store(false, std::memory_order_release);
        harness::core::Hub::instance().notifyShuttingDown();

        if (gFrameHookActive.exchange(false, std::memory_order_acq_rel)) {
            MainUpdateHook::unhook();
        }

        /* Drop any remaining queued tasks outside the queue lock. */
        std::deque<std::function<void()>> dropped;
        {
            std::lock_guard lock(gQueueMutex);
            dropped.swap(gQueue);
        }
        dropped.clear();

        if (!harness::core::hostIsMainThread()) {
            std::unique_lock lock(gDrainMutex);
            gDrainCv.wait_for(lock, std::chrono::seconds(2), []() {
                return !gDraining.load(std::memory_order_acquire);
            });
        }
        return true;
    }

    bool unload() {
        (void)disable();
        gSelf.store(nullptr, std::memory_order_release);
        return true;
    }
};

} // namespace

} // namespace harness::host

namespace harness::core {

void hostLog(int32_t level, std::string_view message) {
    auto* self = harness::host::gSelf.load(std::memory_order_acquire);
    if (!self) return;
    auto& logger = self->getLogger();
    switch (level) {
    case HARNESS_LOG_ERROR:
        logger.error("{}", message);
        break;
    case HARNESS_LOG_WARN:
        logger.warn("{}", message);
        break;
    case HARNESS_LOG_DEBUG:
        logger.debug("{}", message);
        break;
    case HARNESS_LOG_INFO:
    default:
        logger.info("{}", message);
        break;
    }
}

bool hostIsMainThread() {
    auto id = harness::host::gMainThreadId.load(std::memory_order_acquire);
    return id != std::thread::id{} && std::this_thread::get_id() == id;
}

bool hostPostMainThread(std::function<void()> task) {
    if (!harness::host::gAccepting.load(std::memory_order_acquire)) return false;

    if (!harness::host::gUseFallback.load(std::memory_order_acquire)) {
        std::lock_guard lock(harness::host::gQueueMutex);
        if (harness::host::gQueue.size() >= harness::host::kMaxPendingMainThreadTasks) {
            return false;
        }
        harness::host::gQueue.push_back(std::move(task));
        return true;
    }

    /* Fallback if MainUpdateHook ever fails to install. */
    ll::thread::ClientThreadExecutor::getDefault().execute([fn = std::move(task)]() mutable {
        harness::host::gMainThreadId.store(std::this_thread::get_id(), std::memory_order_release);
        if (harness::host::gAccepting.load(std::memory_order_acquire) && fn) {
            fn();
        }
    });
    return true;
}

} // namespace harness::core

LL_REGISTER_MOD(harness::host::HarnessMod, harness::host::HarnessMod::getInstance());
