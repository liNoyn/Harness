/* SPDX-License-Identifier: MIT */
#include "core/Host.h"
#include "core/Hub.h"

#include <atomic>
#include <deque>
#include <mutex>
#include <thread>

namespace harness::test_host {

namespace {

std::mutex                        gQueueMutex;
std::deque<std::function<void()>> gMainQueue;
std::atomic<std::thread::id>      gMainThreadId{std::this_thread::get_id()};
std::atomic<uint32_t>             gLogCount{0};
constexpr size_t                  kMaxQueue = 256;

} // namespace

} // namespace harness::test_host

namespace harness::core {

void hostLog(int32_t /*level*/, std::string_view /*message*/) {
    harness::test_host::gLogCount.fetch_add(1, std::memory_order_relaxed);
}

bool hostIsMainThread() {
    return std::this_thread::get_id() == harness::test_host::gMainThreadId.load(std::memory_order_acquire);
}

bool hostPostMainThread(std::function<void()> task) {
    std::lock_guard lock(harness::test_host::gQueueMutex);
    if (harness::test_host::gMainQueue.size() >= harness::test_host::kMaxQueue) return false;
    harness::test_host::gMainQueue.push_back(std::move(task));
    return true;
}

} // namespace harness::core

extern "C" {

__declspec(dllexport) void HarnessTest_SetMainThread(void) {
    harness::test_host::gMainThreadId.store(std::this_thread::get_id(), std::memory_order_release);
}

__declspec(dllexport) uint32_t HarnessTest_PumpMainThread(void) {
    uint32_t ran = 0;
    for (;;) {
        std::function<void()> task;
        {
            std::lock_guard lock(harness::test_host::gQueueMutex);
            if (harness::test_host::gMainQueue.empty()) break;
            task = std::move(harness::test_host::gMainQueue.front());
            harness::test_host::gMainQueue.pop_front();
        }
        if (task) task();
        ++ran;
    }
    return ran;
}

__declspec(dllexport) void HarnessTest_NotifyShuttingDown(void) {
    harness::core::Hub::instance().notifyShuttingDown();
}

__declspec(dllexport) void HarnessTest_Reset(void) {
    {
        std::lock_guard lock(harness::test_host::gQueueMutex);
        harness::test_host::gMainQueue.clear();
    }
    harness::test_host::gLogCount.store(0, std::memory_order_release);
    harness::core::Hub::instance().resetForTests();
}

__declspec(dllexport) uint32_t HarnessTest_LogCount(void) {
    return harness::test_host::gLogCount.load(std::memory_order_acquire);
}

} // extern "C"
