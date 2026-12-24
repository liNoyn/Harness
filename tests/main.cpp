/* SPDX-License-Identifier: MIT */
#include "harness/harness.hpp"
#include "harness/keys.h"
#include "harness/offers.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>

namespace {

int gFailures = 0;

#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #expr);                                     \
            ++gFailures;                                                                                               \
        }                                                                                                              \
    } while (0)

using VoidFn  = void (*)();
using PumpFn  = uint32_t (*)();
using IntFn   = int (*)();
using Int32Fn = int32_t (*)();

struct PeerCMathService {
    int32_t (*add)(int32_t a, int32_t b);
};

/* 1. Bidirectional C11 <-> C++20 interop, multi-provider fallback, string settings */
void testBidirectionalWithPureC(HarnessApi const* api, HMODULE peerDll) {
    auto startPeerC = reinterpret_cast<IntFn>(GetProcAddress(peerDll, "PeerC_Start"));
    auto stopPeerC  = reinterpret_cast<VoidFn>(GetProcAddress(peerDll, "PeerC_Stop"));
    auto countPeerC = reinterpret_cast<Int32Fn>(GetProcAddress(peerDll, "PeerC_EventCount"));
    CHECK(startPeerC && stopPeerC && countPeerC);
    CHECK(startPeerC() == 0);

    harness::Client peerB;
    CHECK(peerB.connectWith(api, "Peer B", "2.0.0"));

    /* Introspection: getModInfo by display name and namespace */
    auto infoByName = peerB.getModInfo("Peer C");
    auto infoByNs   = peerB.getModInfo("peer_c");
    CHECK(infoByName && infoByName->nameSpace == "peer_c" && infoByName->version == "1.0.0");
    CHECK(infoByNs && infoByNs->name == "Peer C");
    CHECK(!peerB.getModInfo("nonexistent"));

    /* C++ mod acquires unload-safe lease to service exported by pure C mod */
    {
        auto lease = peerB.acquireService<PeerCMathService>("peer_c:math", 1);
        CHECK(static_cast<bool>(lease));
        CHECK(lease.version() == 2);
        if (lease) {
            CHECK(lease->add(17, 25) == 42);
        }
        CHECK(!peerB.acquireService<PeerCMathService>("peer_c:math", 3));
    }

    /* C++ mod dispatches mutable event -> pure C hook rewrites payload */
    auto res = peerB.dispatchPod("peer_b:transform", int32_t{7});
    CHECK(!res.cancelled());
    CHECK(res.modified());
    CHECK(res.asPod<int32_t>().value_or(0) == 70);
    CHECK(countPeerC() == 1);

    /* Multi-provider fallback: specific "peer_c:dyn/" and fallback "peer_c:" */
    auto dyn1 = peerB.acquireResource("peer_c:dyn/hello");
    CHECK(dyn1 && dyn1.type() == HARNESS_TYPE_TEXT_PLAIN && dyn1.asStringView() == "hello-from-c");
    CHECK((reinterpret_cast<uintptr_t>(dyn1.data()) % 16) == 0);

    auto dyn2 = peerB.acquireResource("peer_c:dyn/fallback");
    CHECK(dyn2 && dyn2.asStringView() == "fallback-from-c");

    CHECK(!peerB.acquireResource("peer_c:dyn/missing"));

    /* C++ reads & writes STRING setting owned by pure C mod */
    CHECK(peerB.getString("peer_c:label").value_or("") == "initial-c");
    CHECK(peerB.setString("peer_c:label", "updated-by-cpp") == HARNESS_OK);
    CHECK(peerB.getString("peer_c:label").value_or("") == "updated-by-cpp");

    /* Truncation safety on tiny buffer */
    CHECK(peerB.getString("peer_c:label", 5).value_or("") == "upda");

    /* Service removal notification when C mod closes */
    std::string removedService;
    peerB.on(HARNESS_EVENT_SERVICE_REMOVED, [&](HarnessEvent const& ev, HarnessEventCtx*) {
        if (ev.data) removedService = static_cast<char const*>(ev.data);
    });
    stopPeerC();
    CHECK(removedService == "peer_c:math");
    CHECK(peerB.getService<PeerCMathService>("peer_c:math", 1) == nullptr);

    peerB.close();
}

/* 2. Validation, ABI error codes, ownership, and stats */
void testValidationAndErrorCodes(HarnessApi const* api) {
    HarnessMod m = 0;
    CHECK(api->open(nullptr, "1.0", &m) == HARNESS_E_ARGUMENT);
    CHECK(api->open("", "1.0", &m) == HARNESS_E_ARGUMENT);
    CHECK(api->open("   ", "1.0", &m) == HARNESS_E_ARGUMENT);
    CHECK(api->open("Harness", "1.0", &m) == HARNESS_E_ARGUMENT); /* reserved namespace */
    CHECK(api->open("harness", "1.0", &m) == HARNESS_E_ARGUMENT);
    CHECK(api->open("ValidMod", nullptr, &m) == HARNESS_E_ARGUMENT);
    CHECK(api->open("ValidMod", "1.0", nullptr) == HARNESS_E_ARGUMENT);
    CHECK(api->open("Valid Mod", "1.0", &m) == HARNESS_OK);

    HarnessMod dup = 0;
    CHECK(api->open("valid_mod", "2.0", &dup) == HARNESS_E_EXISTS); /* namespace collision */

    /* Wrong structSize checks */
    HarnessStats badStats{};
    badStats.structSize = 1;
    CHECK(api->getStats(&badStats) == HARNESS_E_ARGUMENT);

    HarnessSubscribeDesc badSub{};
    badSub.structSize = 4;
    CHECK(api->subscribe(m, &badSub, nullptr) == HARNESS_E_ARGUMENT);

    /* Unknown flags rejected */
    HarnessSubscribeDesc badFlagSub{};
    badFlagSub.structSize = sizeof(badFlagSub);
    badFlagSub.flags      = 0x8000u;
    badFlagSub.pattern    = "*";
    badFlagSub.callback   = [](void*, HarnessEvent const*, HarnessEventCtx*) {};
    CHECK(api->subscribe(m, &badFlagSub, nullptr) == HARNESS_E_ARGUMENT);

    HarnessDispatchReq badFlagReq{};
    badFlagReq.structSize = sizeof(badFlagReq);
    badFlagReq.flags      = 0x100u;
    badFlagReq.name       = "valid_mod:ev";
    CHECK(api->dispatchEvent(m, &badFlagReq, nullptr) == HARNESS_E_ARGUMENT);

    /* Invalid names */
    CHECK(api->publish(m, "nocolon", nullptr, 0) == HARNESS_E_ARGUMENT);
    CHECK(api->publish(m, ":nospace", nullptr, 0) == HARNESS_E_ARGUMENT);
    CHECK(api->publish(m, "valid_mod:", nullptr, 0) == HARNESS_E_ARGUMENT);
    CHECK(api->publish(m, "valid_mod:UPPER", nullptr, 0) == HARNESS_E_ARGUMENT);
    CHECK(api->publish(m, "other_mod:ev", nullptr, 0) == HARNESS_E_OWNER);
    CHECK(api->publish(999999, "valid_mod:ev", nullptr, 0) == HARNESS_E_MOD);

    /* Invalid provider prefix */
    CHECK(api->provideResources(m, "valid_mod:bad*", [](void*, char const*, HarnessReply*) {}, nullptr, nullptr) ==
          HARNESS_E_ARGUMENT);
    CHECK(api->provideResources(m, "other:ok/", [](void*, char const*, HarnessReply*) {}, nullptr, nullptr) ==
          HARNESS_E_OWNER);

    /* Invalid service */
    int dummy = 1;
    CHECK(api->addService(m, "valid_mod:svc", 0, &dummy, nullptr) == HARNESS_E_ARGUMENT);
    CHECK(api->addService(m, "valid_mod:svc", 1, nullptr, nullptr) == HARNESS_E_ARGUMENT);
    HarnessId svcId = 0;
    CHECK(api->addService(m, "valid_mod:svc", 1, &dummy, &svcId) == HARNESS_OK);
    CHECK(api->addService(m, "valid_mod:svc", 1, &dummy, nullptr) == HARNESS_E_EXISTS);

    /* Cannot remove another mod's registration */
    HarnessMod m2 = 0;
    CHECK(api->open("Other", "1.0", &m2) == HARNESS_OK);
    CHECK(api->remove(m2, svcId) == HARNESS_E_OWNER);
    CHECK(api->remove(m, 999999) == HARNESS_E_NOT_FOUND);
    CHECK(api->remove(m, 0) == HARNESS_E_ARGUMENT);

    /* Stats check */
    HarnessStats stats{};
    stats.structSize = sizeof(stats);
    CHECK(api->getStats(&stats) == HARNESS_OK);
    CHECK(stats.modCount == 2);
    CHECK(stats.serviceCount == 1);

    CHECK(api->close(m2) == HARNESS_OK);
    CHECK(api->close(m) == HARNESS_OK);
    CHECK(api->close(m) == HARNESS_E_MOD);

    CHECK(api->getStats(&stats) == HARNESS_OK);
    CHECK(stats.modCount == 0 && stats.serviceCount == 0);
}

/* 3. Event bus: priority, rewrite chain, empty rewrite, cancel, immutable rejection, async, shutdown */
void testEventBusComprehensive(HarnessApi const* api, PumpFn pump, VoidFn notifyShutdown) {
    harness::Client a, b;
    CHECK(a.connectWith(api, "Alpha", "1.0.0"));
    CHECK(b.connectWith(api, "Beta", "1.0.0"));

    /* Non-cancellable / immutable event rejects cancel & rewrite */
    bool sawRejections = false;
    b.on("alpha:ro", [&](HarnessEvent const&, HarnessEventCtx* ctx) {
        CHECK(api->cancelEvent(ctx) == HARNESS_E_REJECTED);
        int x = 1;
        CHECK(api->rewriteEvent(ctx, &x, sizeof(x)) == HARNESS_E_REJECTED);
        sawRejections = true;
    });
    CHECK(a.publish("alpha:ro") == HARNESS_OK);
    CHECK(sawRejections);

    /* Multi-stage rewrite + cancel + RECEIVE_CANCELLED + async main thread */
    std::vector<std::string> order;
    int32_t                  asyncSeen = 0;

    {
        auto s1 = a.onScoped(
            "alpha:chat",
            [&](HarnessEvent const& ev, HarnessEventCtx* rawCtx) {
                order.push_back("high");
                int32_t v = 0;
                std::memcpy(&v, ev.data, sizeof(v));
                harness::EventContext ctx(api, rawCtx);
                CHECK(ctx.rewritePod(v + 1) == HARNESS_OK);
            },
            50
        );

        auto s2 = b.onScoped(
            "alpha:*",
            [&](HarnessEvent const& ev, HarnessEventCtx* rawCtx) {
                order.push_back("mid-cancel");
                int32_t v = 0;
                std::memcpy(&v, ev.data, sizeof(v));
                CHECK(v == 11);
                harness::EventContext ctx(api, rawCtx);
                CHECK(ctx.rewritePod(v * 2) == HARNESS_OK);
                CHECK(ctx.cancel() == HARNESS_OK);
            },
            10
        );

        auto s3 = b.onScoped("alpha:chat", [&](HarnessEvent const&, HarnessEventCtx*) { order.push_back("low-skipped"); }, -10);

        auto s4 = b.onScoped(
            "*",
            [&](HarnessEvent const& ev, HarnessEventCtx*) {
                if (std::string_view(ev.name) == "alpha:chat") {
                    order.push_back("observer");
                    CHECK(ev.cancelled != 0);
                    int32_t v = 0;
                    std::memcpy(&v, ev.data, sizeof(v));
                    CHECK(v == 22);
                }
            },
            -20,
            HARNESS_SUB_RECEIVE_CANCELLED
        );

        auto s5 = b.onScoped(
            "alpha:chat",
            [&](HarnessEvent const& ev, HarnessEventCtx* ctx) {
                CHECK(ctx == nullptr);
                std::memcpy(&asyncSeen, ev.data, sizeof(asyncSeen));
            },
            0,
            HARNESS_SUB_ON_MAIN_THREAD | HARNESS_SUB_RECEIVE_CANCELLED
        );

        auto res = a.dispatchPod("alpha:chat", int32_t{10});
        CHECK(res.cancelled());
        CHECK(res.modified());
        CHECK(res.asPod<int32_t>().value_or(0) == 22);
        CHECK(order.size() == 3 && order[0] == "high" && order[1] == "mid-cancel" && order[2] == "observer");

        CHECK(asyncSeen == 0);
        CHECK(pump() >= 1);
        CHECK(asyncSeen == 22);
    }

    /* Rewriting payload to empty (size == 0) */
    b.on("alpha:clearme", [&](HarnessEvent const&, HarnessEventCtx* ctx) {
        CHECK(api->rewriteEvent(ctx, nullptr, 0) == HARNESS_OK);
    });
    auto cleared = a.dispatch("alpha:clearme", "abc", 3, HARNESS_EVENT_MUTABLE);
    CHECK(!cleared.cancelled() && cleared.modified() && cleared.size() == 0 && cleared.data() == nullptr);

    /* Hub shutting down event */
    bool shutdownSeen = false;
    b.on(HARNESS_EVENT_HUB_SHUTTING_DOWN, [&](HarnessEvent const&, HarnessEventCtx*) { shutdownSeen = true; });
    notifyShutdown();
    CHECK(shutdownSeen);
}

void testDroppedMainThreadEventLogsWarning(HarnessApi const* api, PumpFn pump, PumpFn logCount) {
    harness::Client pub, sub;
    CHECK(pub.connectWith(api, "FloodPub", "1.0"));
    CHECK(sub.connectWith(api, "FloodSub", "1.0"));
    sub.on("floodpub:ev", [](HarnessEvent const&, HarnessEventCtx*) {}, 0, HARNESS_SUB_ON_MAIN_THREAD);
    uint32_t before = logCount();
    for (int i = 0; i < 270; ++i) {
        CHECK(pub.publish("floodpub:ev") == HARNESS_OK);
    }
    CHECK(logCount() > before);
    pump();
}

/* 4. Resources, ResourceWatcher, monotonic revisions, HUD, canonical keys, all 5 setting types */
void testResourcesHudKeysSettings(HarnessApi const* api) {
    harness::Client mymod, hud, menu;
    CHECK(mymod.connectWith(api, "Mymod", "1.0.0"));
    CHECK(hud.connectWith(api, "MiniHUD", "1.0.0"));
    CHECK(menu.connectWith(api, "ModMenu", "1.0.0"));

    /* ResourceWatcher load-order independence (started BEFORE resource exists) */
    std::string watchedVal;
    int         watchRemoved = 0;
    harness::ResourceWatcher watcher;
    watcher.start(
        hud,
        "mymod:lang/ja_jp",
        [&](harness::Resource&& r) { watchedVal = std::string(r.asStringView()); },
        [&]() { ++watchRemoved; }
    );

    CHECK(mymod.resourceRevision("mymod:lang/ja_jp") == 0);
    CHECK(mymod.setResource("mymod:lang/ja_jp", HARNESS_TYPE_JSON, R"({"k":"v1"})") == HARNESS_OK);
    CHECK(watchedVal == R"({"k":"v1"})");
    CHECK(hud.resourceRevision("mymod:lang/ja_jp") == 1);

    auto r1 = hud.acquireResource("mymod:lang/ja_jp");
    CHECK(r1 && r1.revision() == 1);
    CHECK(mymod.clearResource("mymod:lang/ja_jp") == HARNESS_OK);
    CHECK(watchRemoved == 1);
    CHECK(hud.resourceRevision("mymod:lang/ja_jp") == 0);

    /* Re-creating resource continues monotonic revision (rev 2, not 1!) */
    CHECK(mymod.setResource("mymod:lang/ja_jp", HARNESS_TYPE_JSON, R"({"k":"v2"})") == HARNESS_OK);
    auto r2 = hud.acquireResource("mymod:lang/ja_jp");
    CHECK(r2 && r2.revision() == 2);
    CHECK(r1.asStringView() == R"({"k":"v1"})");
    CHECK(r2.asStringView() == R"({"k":"v2"})");
    CHECK(hud.readResources("mymod:").size() == 1);
    watcher.stop();

    /* Provider double-reply rejected, exception caught */
    mymod.provideResources("mymod:dbl/", [&](char const*, HarnessReply* reply) {
        CHECK(api->replyResource(reply, "text/plain", "a", 1) == HARNESS_OK);
        CHECK(api->replyResource(reply, "text/plain", "b", 1) == HARNESS_E_EXISTS);
    });
    auto rdbl = hud.acquireResource("mymod:dbl/x");
    CHECK(rdbl && rdbl.asStringView() == "a");

    mymod.provideResources("mymod:bad/", [](char const*, HarnessReply*) { throw std::runtime_error("provider boom"); });
    HarnessResource badRes{};
    badRes.structSize = sizeof(badRes);
    CHECK(api->acquireResource("mymod:bad/x", &badRes) == HARNESS_E_REJECTED);

    /* HUD ordering & revision */
    uint64_t rev0 = hud.hudRevision();
    CHECK(mymod.setHudLine("mymod:b", "B", 20, 0xFFFFFFFFu, "Mymod") == HARNESS_OK);
    CHECK(mymod.setHudLine("mymod:a", "A", 20, 0xFFFFFFFFu, "Mymod") == HARNESS_OK);
    CHECK(hud.setHudLine("minihud:fps", "FPS: 120", 10, 0xFF00FF00u, "Perf") == HARNESS_OK);
    CHECK(hud.hudRevision() == rev0 + 3);
    auto lines = hud.readHud();
    CHECK(lines.size() == 3 && lines[0].name == "minihud:fps" && lines[1].name == "mymod:a" && lines[2].name == "mymod:b");

    /* Identical HUD line does not bump hudRevision or emit HUD_CHANGED */
    int hudEvents = 0;
    hud.on(HARNESS_EVENT_HUD_CHANGED, [&](HarnessEvent const&, HarnessEventCtx*) { ++hudEvents; });
    uint64_t revBeforeNoop = hud.hudRevision();
    CHECK(hud.setHudLine("minihud:fps", "FPS: 120", 10, 0xFF00FF00u, "Perf") == HARNESS_OK);
    CHECK(hud.hudRevision() == revBeforeNoop);
    CHECK(hudEvents == 0);
    CHECK(hud.setHudLine("minihud:fps", "FPS: 144", 10, 0xFF00FF00u, "Perf") == HARNESS_OK);
    CHECK(hud.hudRevision() == revBeforeNoop + 1);
    CHECK(hudEvents == 1);

    /* Unversioned replyResource returns revision 0 (does not falsely bump on re-acquire) */
    auto rdbl2 = hud.acquireResource("mymod:dbl/x");
    CHECK(rdbl && rdbl.revision() == 0 && rdbl2 && rdbl2.revision() == 0);

    /* Provider-versioned on-demand resource returns exact provider revision */
    uint64_t provGen = 7;
    mymod.provideResources("mymod:ver/", [&](char const*, HarnessReply* reply) {
        CHECK(api->replyResourceVersioned(reply, HARNESS_TYPE_TEXT_PLAIN, "ver-data", 8, provGen) == HARNESS_OK);
    });
    auto rv1 = hud.acquireResource("mymod:ver/a");
    auto rv2 = hud.acquireResource("mymod:ver/a");
    CHECK(rv1 && rv1.revision() == 7 && rv2 && rv2.revision() == 7);
    provGen = 8;
    auto rv3 = hud.acquireResource("mymod:ver/a");
    CHECK(rv3 && rv3.revision() == 8);

    /* Keys: canonical chord normalization across different notations & order */
    int  pressed = 0;
    auto k1      = mymod.addKey("mymod:reload", "Reload", "LEFT_CONTROL, C", [&]() { ++pressed; }, [](char const*) { return true; });
    auto k2      = hud.addKey("minihud:toggle", "Toggle", "c + lctrl");
    auto k3      = menu.addKey("modmenu:open", "Open", "C, left_control");
    CHECK(k1 != 0 && k2 != 0 && k3 != 0);

    auto keys = menu.readKeys();
    CHECK(keys.size() == 3);
    for (auto const& k : keys) {
        CHECK(k.conflicts == 2);
    }

    CHECK(menu.pressKey("mymod:reload") == HARNESS_OK && pressed == 1);
    CHECK(menu.bindKey("mymod:reload", "F7") == HARNESS_OK);
    CHECK(menu.bindKey("minihud:toggle", "F8") == HARNESS_E_REJECTED); /* read-only */
    for (auto const& k : menu.readKeys()) {
        if (k.name == "mymod:reload") CHECK(k.conflicts == 0 && k.keys == "F7");
        else CHECK(k.conflicts == 1);
    }

    /* Settings: BOOL, INT, FLOAT, ENUM, STRING + READ_ONLY + HIDDEN + onSave */
    bool        bVal = true;
    int64_t     iVal = 16;
    double      fVal = 1.5;
    int64_t     eVal = 0;
    std::string sVal = "hello";

    CHECK(hud.addToggle("minihud:enabled", "Enabled", [&]() { return bVal; }, [&](bool v) { bVal = v; return true; }) != 0);
    CHECK(hud.addInt("minihud:radius", "Radius", 1, 64, [&]() { return iVal; }, [&](int64_t v) { iVal = v; return true; }) != 0);
    CHECK(hud.addFloat("minihud:scale", "Scale", 0.5, 4.0, 0.25, [&]() { return fVal; }, [&](double v) { fVal = v; return true; }) != 0);
    CHECK(hud.addEnum("minihud:quality", "Quality", {"Low", "Med", "High"}, [&]() { return eVal; }, [&](int64_t v) { eVal = v; return true; }) != 0);
    CHECK(hud.addString("minihud:prefix", "Prefix", [&]() { return sVal; }, [&](char const* v) { sVal = v; return true; }, "Fmt", "Tip", HARNESS_SETTING_HIDDEN) != 0);
    CHECK(hud.addToggle("minihud:ro", "RO", []() { return true; }, nullptr, nullptr, nullptr, HARNESS_SETTING_READ_ONLY) != 0);

    CHECK(menu.setInt("minihud:radius", 100) == HARNESS_E_REJECTED);
    CHECK(menu.setInt("minihud:radius", 32) == HARNESS_OK && menu.getInt("minihud:radius") == 32);

    CHECK(menu.setFloat("minihud:scale", std::numeric_limits<double>::quiet_NaN()) == HARNESS_E_REJECTED);
    CHECK(menu.setFloat("minihud:scale", 5.0) == HARNESS_E_REJECTED);
    CHECK(menu.setFloat("minihud:scale", 2.5) == HARNESS_OK && std::abs(menu.getFloat("minihud:scale").value_or(0) - 2.5) < 1e-9);

    CHECK(menu.setEnum("minihud:quality", 3) == HARNESS_E_REJECTED);
    CHECK(menu.setEnum("minihud:quality", -1) == HARNESS_E_REJECTED);
    CHECK(menu.setEnum("minihud:quality", 2) == HARNESS_OK && menu.getInt("minihud:quality") == 2);

    CHECK(menu.setString("minihud:prefix", ">>") == HARNESS_OK && menu.getString("minihud:prefix") == ">>");
    CHECK(menu.setBool("minihud:ro", false) == HARNESS_E_REJECTED);
    CHECK(menu.setBool("minihud:enabled", false) == HARNESS_OK && menu.getBool("minihud:enabled") == false);

    auto settings = menu.readSettings("minihud:");
    CHECK(settings.size() == 6);
    CHECK(settings[3].choices.size() == 3 && settings[3].choices[2] == "High");
    CHECK((settings[4].flags & HARNESS_SETTING_HIDDEN) != 0);

    int saved = 0;
    CHECK(hud.setOnSave([&]() { ++saved; }) == HARNESS_OK);
    CHECK(menu.notifySettingsSaved("minihud") == HARNESS_OK && saved == 1);
    CHECK(menu.notifySettingsSaved(nullptr) == HARNESS_OK && saved == 2);
}

/* 5. ServiceTracker load-order independence & ServiceLease cross-thread unload safety */
void testServiceTrackerAndLeaseDrain(HarnessApi const* api) {
    struct EchoSvc {
        int32_t (*echo)(int32_t x);
    };
    static EchoSvc const kEcho{[](int32_t x) { return x + 100; }};

    harness::Client consumer;
    CHECK(consumer.connectWith(api, "Consumer", "1.0.0"));

    std::atomic<int> availCount{0};
    std::atomic<int> removeCount{0};
    harness::ServiceTracker<EchoSvc> tracker;
    /* Consumer starts tracking BEFORE Provider even opens! */
    tracker.start(
        consumer,
        "provider:echo",
        1,
        [&](uint32_t) { availCount.fetch_add(1, std::memory_order_acq_rel); },
        [&]() { removeCount.fetch_add(1, std::memory_order_acq_rel); }
    );
    CHECK(!tracker.available() && availCount.load() == 0);

    harness::Client provider;
    CHECK(provider.connectWith(api, "Provider", "1.0.0"));
    CHECK(provider.addService("provider:echo", 1, &kEcho) != 0);
    CHECK(tracker.available() && availCount.load() == 1);

    /* Hold a ServiceLease on worker thread while Provider calls close() */
    std::atomic<bool> leaseAcquired{false};
    std::atomic<bool> allowRelease{false};
    std::atomic<bool> leaseReleased{false};

    std::thread worker([&]() {
        auto lease = tracker.borrow();
        CHECK(static_cast<bool>(lease));
        if (lease) {
            CHECK(lease->echo(5) == 105);
        }
        leaseAcquired.store(true, std::memory_order_release);
        while (!allowRelease.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        lease.reset();
        leaseReleased.store(true, std::memory_order_release);
    });

    while (!leaseAcquired.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }

    std::atomic<bool> closeDone{false};
    std::thread       closer([&]() {
        provider.close();
        closeDone.store(true, std::memory_order_release);
    });

    /* Wait deterministically until closer has fired service.removed and entered drainSlots. */
    auto removeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (removeCount.load(std::memory_order_acquire) < 1 && std::chrono::steady_clock::now() < removeDeadline) {
        std::this_thread::yield();
    }
    CHECK(removeCount.load(std::memory_order_acquire) == 1); /* service.removed already fired synchronously */

    /* Provider::close() MUST stay blocked while the worker holds the ServiceLease! */
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    CHECK(!closeDone.load(std::memory_order_acquire));

    allowRelease.store(true, std::memory_order_release);
    closer.join();
    worker.join();
    CHECK(leaseReleased.load(std::memory_order_acquire));
    CHECK(closeDone.load(std::memory_order_acquire));

    tracker.stop();
    consumer.close();
}

/* 6. Concurrency, reentrancy, exception safety, and runOnMainThread drop cleanup */
void testConcurrencyAndExceptionSafety(HarnessApi const* api, PumpFn pump) {
    harness::Client sender, receiver;
    CHECK(sender.connectWith(api, "Sender", "1.0.0"));
    CHECK(receiver.connectWith(api, "Receiver", "1.0.0"));

    /* 1. Self-removal from inside callback must not deadlock */
    HarnessId selfId = 0;
    selfId           = receiver.on("sender:self_remove", [&](HarnessEvent const&, HarnessEventCtx*) {
        CHECK(receiver.remove(selfId) == HARNESS_OK);
    });
    CHECK(sender.publish("sender:self_remove") == HARNESS_OK);

    /* 2. Exception thrown in callback is caught safely */
    receiver.on("sender:throw", [](HarnessEvent const&, HarnessEventCtx*) { throw std::runtime_error("boom"); });
    CHECK(sender.publish("sender:throw") == HARNESS_OK);

    /* 3. runOnMainThread task dropped cleanly if mod closes before pump */
    std::atomic<int> taskRan{0};
    auto             canary = std::make_shared<int>(42);
    std::weak_ptr<int> weakCanary = canary;
    CHECK(receiver.runOnMainThread([&taskRan, c = std::move(canary)]() { taskRan.fetch_add(*c); }) == HARNESS_OK);
    canary.reset();

    /* 4. close() waits for in-flight callback on another thread */
    std::atomic<bool> inCallback{false};
    std::atomic<bool> allowExit{false};
    std::atomic<bool> callbackDone{false};

    receiver.on("sender:slow", [&](HarnessEvent const&, HarnessEventCtx*) {
        inCallback.store(true, std::memory_order_release);
        while (!allowExit.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        callbackDone.store(true, std::memory_order_release);
    });

    std::thread pubThread([&]() { sender.publish("sender:slow"); });
    while (!inCallback.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }

    std::atomic<bool> closeReturned{false};
    std::thread       closeThread([&]() {
        receiver.close();
        closeReturned.store(true, std::memory_order_release);
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(!closeReturned.load(std::memory_order_acquire));

    allowExit.store(true, std::memory_order_release);
    closeThread.join();
    pubThread.join();

    CHECK(callbackDone.load(std::memory_order_acquire));
    CHECK(closeReturned.load(std::memory_order_acquire));

    /* Pump main thread: dropped task must NOT run, and its captured closure must already be freed! */
    pump();
    CHECK(taskRan.load() == 0);
    CHECK(weakCanary.expired());
}

/* 7. 8-thread concurrent stress test across all 4 pillars */
void testMultiThreadStress(HarnessApi const* api, PumpFn pump) {
    constexpr int kThreads = 8;
    constexpr int kIters   = 150;

    struct DummySvc {
        int (*id)(void);
    };
    static DummySvc const kDummy{[]() { return 1; }};

    std::atomic<int>         activeWorkers{kThreads};
    std::atomic<uint64_t>    eventsHandled{0};
    std::atomic<uint64_t>    mainThreadTasksRan{0};
    std::vector<std::thread> workers;

    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&, t]() {
            std::string modName = "Worker" + std::to_string(t);
            std::string ns      = "worker" + std::to_string(t);

            for (int i = 0; i < kIters; ++i) {
                harness::Client c;
                if (!c.connectWith(api, modName.c_str(), "1.0")) continue;

                std::string evName  = ns + ":tick";
                std::string resName = ns + ":blob";
                std::string svcName = ns + ":svc";
                std::string hudName = ns + ":hud";
                std::string keyName = ns + ":key";
                std::string setName = ns + ":val";

                c.on("worker*", [&](HarnessEvent const& ev, HarnessEventCtx* ctx) {
                    eventsHandled.fetch_add(1, std::memory_order_relaxed);
                    if (ctx && (ev.flags & HARNESS_EVENT_MUTABLE) && ev.size == sizeof(int32_t)) {
                        int32_t v = 0;
                        std::memcpy(&v, ev.data, sizeof(v));
                        ++v;
                        api->rewriteEvent(ctx, &v, sizeof(v));
                    }
                });

                c.on(
                    evName.c_str(),
                    [&](HarnessEvent const&, HarnessEventCtx* ctx) {
                        CHECK(ctx == nullptr);
                        mainThreadTasksRan.fetch_add(1, std::memory_order_relaxed);
                    },
                    0,
                    HARNESS_SUB_ON_MAIN_THREAD
                );

                (void)c.runOnMainThread([&]() { mainThreadTasksRan.fetch_add(1, std::memory_order_relaxed); });

                c.setResource(resName.c_str(), HARNESS_TYPE_TEXT_PLAIN, "payload");
                c.addService(svcName.c_str(), 1, &kDummy);
                c.setHudLine(hudName.c_str(), "running", t);
                c.addKey(keyName.c_str(), "K", "F10", []() {}, [](char const*) { return true; });
                int64_t val = i;
                c.addInt(setName.c_str(), "V", 0, 1000, [&]() { return val; }, [&](int64_t v) { val = v; return true; });

                (void)c.dispatchPod(evName.c_str(), int32_t{i});

                /* Interact with a peer worker */
                std::string peerNs = "worker" + std::to_string((t + 1) % kThreads);
                if (auto r = c.acquireResource((peerNs + ":blob").c_str())) {
                    CHECK(r.asStringView() == "payload");
                }
                if (auto lease = c.acquireService<DummySvc>((peerNs + ":svc").c_str(), 1)) {
                    CHECK(lease->id() == 1);
                }
                (void)c.readHud();
                (void)c.readKeys();
                (void)c.getInt((peerNs + ":val").c_str());

                /* On a busy machine, earlier tasks may have filled the bounded
                 * main-thread queue with closed-client entries. Retry enqueuing
                 * on the final iteration so at least one task actually runs. */
                if (i == kIters - 1) {
                    auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    while (mainThreadTasksRan.load(std::memory_order_acquire) == 0 &&
                           std::chrono::steady_clock::now() < limit) {
                        if (c.runOnMainThread([&]() { mainThreadTasksRan.fetch_add(1, std::memory_order_relaxed); }) ==
                            HARNESS_OK) {
                            auto waitOne = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
                            while (mainThreadTasksRan.load(std::memory_order_acquire) == 0 &&
                                   std::chrono::steady_clock::now() < waitOne) {
                                std::this_thread::yield();
                            }
                        } else {
                            std::this_thread::yield();
                        }
                    }
                }
                c.close();
            }
            activeWorkers.fetch_sub(1, std::memory_order_release);
        });
    }

    while (activeWorkers.load(std::memory_order_acquire) > 0) {
        pump();
        std::this_thread::yield();
    }
    for (auto& w : workers) w.join();
    pump();

    CHECK(eventsHandled.load() > 0);
    CHECK(mainThreadTasksRan.load() > 0);

    /* Verify ZERO leaked registrations after all workers closed */
    HarnessStats stats{};
    stats.structSize = sizeof(stats);
    CHECK(api->getStats(&stats) == HARNESS_OK);
    CHECK(stats.modCount == 0);
    CHECK(stats.subscriptionCount == 0);
    CHECK(stats.resourceCount == 0);
    CHECK(stats.providerCount == 0);
    CHECK(stats.serviceCount == 0);
    CHECK(stats.hudLineCount == 0);
    CHECK(stats.keyCount == 0);
    CHECK(stats.settingCount == 0);
}

/* 8. Struct growth: callers built against a later header pass larger structs */
template <class T>
struct Grown {
    T        v1{};
    uint64_t added[2]{~0ull, ~0ull}; /* a field this version does not know */

    Grown() { v1.structSize = sizeof(Grown); }
    bool untouched() const { return added[0] == ~0ull && added[1] == ~0ull; }
};

void testStructGrowth(HarnessApi const* api) {
    HarnessMod m = 0;
    CHECK(api->open("Grown", "2.0", &m) == HARNESS_OK);

    Grown<HarnessStats> stats;
    CHECK(api->getStats(&stats.v1) == HARNESS_OK && stats.v1.modCount == 1 && stats.untouched());

    int                         hits = 0;
    Grown<HarnessSubscribeDesc> sub;
    sub.v1.pattern  = "grown:ev";
    sub.v1.user     = &hits;
    sub.v1.callback = [](void* u, HarnessEvent const*, HarnessEventCtx*) { ++*static_cast<int*>(u); };
    CHECK(api->subscribe(m, &sub.v1, nullptr) == HARNESS_OK);

    Grown<HarnessDispatchReq>    req;
    Grown<HarnessDispatchResult> res;
    req.v1.name = "grown:ev";
    CHECK(api->dispatchEvent(m, &req.v1, &res.v1) == HARNESS_OK && hits == 1 && res.untouched());

    CHECK(api->setResource(m, "grown:res", "text/plain", "abc", 3) == HARNESS_OK);
    Grown<HarnessResource> resource;
    CHECK(api->acquireResource("grown:res", &resource.v1) == HARNESS_OK && resource.v1.size == 3 && resource.untouched());
    api->releaseResource(&resource.v1);

    int table = 1;
    CHECK(api->addService(m, "grown:svc", 1, &table, nullptr) == HARNESS_OK);
    Grown<HarnessServiceLease> lease;
    CHECK(api->acquireService("grown:svc", 1, &lease.v1) == HARNESS_OK && lease.v1.table == &table && lease.untouched());
    api->releaseService(&lease.v1);

    Grown<HarnessHudLine> line;
    line.v1.name = "grown:line";
    line.v1.text = "hud";
    CHECK(api->setHudLine(m, &line.v1) == HARNESS_OK);

    Grown<HarnessKey> key;
    key.v1.name = "grown:key";
    key.v1.keys = "K";
    CHECK(api->addKey(m, &key.v1, nullptr) == HARNESS_OK);

    static int64_t          stored = 3;
    Grown<HarnessSetting> setting;
    setting.v1.type = HARNESS_VAL_INT;
    setting.v1.name = "grown:int";
    setting.v1.get  = [](void*, HarnessValue* v) { v->i = stored; };
    setting.v1.set  = [](void*, HarnessValue const* v) { stored = v->i; return 1; };
    CHECK(api->addSetting(m, &setting.v1, nullptr) == HARNESS_OK);
    Grown<HarnessValue> value;
    CHECK(api->getSetting("grown:int", &value.v1) == HARNESS_OK && value.v1.i == 3 && value.untouched());
    value.v1.i = 8;
    CHECK(api->setSetting("grown:int", &value.v1) == HARNESS_OK && stored == 8);

    /* A struct cut short is still refused. */
    HarnessValue cut{};
    cut.structSize = sizeof(cut) - 4;
    CHECK(api->getSetting("grown:int", &cut) == HARNESS_E_ARGUMENT);
    CHECK(api->close(m) == HARNESS_OK);
}

/* 9. The thread that removes a service may itself hold a lease on it */
bool waitFor(std::atomic<bool> const& flag) {
    for (int i = 0; i < 200 && !flag.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return flag.load();
}

void testLeaseOnClosingThread(HarnessApi const* api) {
    static int const table = 1;
    for (bool viaRemove : {false, true}) {
        HarnessMod m  = 0;
        HarnessId  id = 0;
        CHECK(api->open("Owner", "1.0", &m) == HARNESS_OK);
        CHECK(api->addService(m, "owner:svc", 1, &table, &id) == HARNESS_OK);

        HarnessServiceLease mine{}, other{};
        mine.structSize = other.structSize = sizeof(mine);
        CHECK(api->acquireService("owner:svc", 1, &other) == HARNESS_OK); /* held by this thread */

        std::atomic<bool> started{false}, done{false};
        HarnessStatus     status = HARNESS_OK;
        std::thread       closer([&]() {
            CHECK(api->acquireService("owner:svc", 1, &mine) == HARNESS_OK);
            started = true;
            status  = viaRemove ? api->remove(m, id) : api->close(m);
            done    = true;
        });
        CHECK(waitFor(started));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK(!done); /* the other thread's lease is still waited for */
        api->releaseService(&other);
        bool finished = waitFor(done);
        CHECK(finished);
        if (!finished) api->releaseService(&mine); /* lets a stuck closer go on */
        closer.join();
        CHECK(status == HARNESS_E_BUSY);
        void const* found = nullptr;
        CHECK(api->getService("owner:svc", 1, &found, nullptr) == HARNESS_E_NOT_FOUND);
        api->releaseService(&mine);
        if (viaRemove) CHECK(api->close(m) == HARNESS_OK);
        else CHECK(api->close(m) == HARNESS_E_MOD); /* it did close */
    }

    /* A lease dropped in the service.removed handler is not reported. */
    HarnessMod m = 0, user = 0;
    CHECK(api->open("Owner", "1.0", &m) == HARNESS_OK && api->open("User", "1.0", &user) == HARNESS_OK);
    CHECK(api->addService(m, "owner:svc", 1, &table, nullptr) == HARNESS_OK);
    struct Held {
        HarnessApi const*   api;
        HarnessServiceLease lease;
    } held{api, {}};
    held.lease.structSize = sizeof(held.lease);
    CHECK(api->acquireService("owner:svc", 1, &held.lease) == HARNESS_OK);
    HarnessSubscribeDesc sub{};
    sub.structSize = sizeof(sub);
    sub.pattern    = HARNESS_EVENT_SERVICE_REMOVED;
    sub.user       = &held;
    sub.callback   = [](void* u, HarnessEvent const*, HarnessEventCtx*) {
        auto* h = static_cast<Held*>(u);
        h->api->releaseService(&h->lease);
    };
    CHECK(api->subscribe(user, &sub, nullptr) == HARNESS_OK);
    CHECK(api->close(m) == HARNESS_OK);
    CHECK(api->close(user) == HARNESS_OK);
}

/* 10. A callback removes itself while another thread is still inside it */
void testSelfRemovalWhileShared(HarnessApi const* api) {
    struct Shared {
        HarnessApi const* api{};
        HarnessMod        mod{};
        HarnessId         id{};
        std::atomic<int>  inside{0};
        std::atomic<bool> removing{false}, removed{false};
    };
    static Shared s; /* outlives a stuck thread */
    s.api = api;
    CHECK(api->open("Self", "1.0", &s.mod) == HARNESS_OK);
    HarnessSubscribeDesc sub{};
    sub.structSize = sizeof(sub);
    sub.pattern    = "self:ev";
    sub.user       = &s;
    sub.callback   = [](void* u, HarnessEvent const*, HarnessEventCtx*) {
        auto& sh    = *static_cast<Shared*>(u);
        bool  first = sh.inside.fetch_add(1) == 0;
        while (sh.inside.load() < 2) std::this_thread::yield();
        if (first) {
            sh.removing = true;
            sh.api->remove(sh.mod, sh.id);
            sh.removed = true;
        } else {
            while (!sh.removing.load()) std::this_thread::yield();
            std::this_thread::sleep_for(std::chrono::milliseconds(50)); /* let remove() start waiting */
        }
    };
    CHECK(api->subscribe(s.mod, &sub, &s.id) == HARNESS_OK);
    std::thread a([api]() { api->publish(s.mod, "self:ev", nullptr, 0); });
    std::thread b([api]() { api->publish(s.mod, "self:ev", nullptr, 0); });
    if (!waitFor(s.removed)) {
        CHECK(!"remove() inside the callback never returned");
        a.detach();
        b.detach();
        return;
    }
    a.join();
    b.join();
    CHECK(api->close(s.mod) == HARNESS_OK);
}

/* 11. Hardened validation, bool normalization, and output zeroing on error */
void testHardenedValidationAndOutputSafety(HarnessApi const* api) {
    HarnessMod m = 0;
    CHECK(api->open("Harden", "1.0", &m) == HARNESS_OK);

    /* Malformed wildcard patterns rejected */
    auto noop = [](void*, HarnessEvent const*, HarnessEventCtx*) {};
    HarnessSubscribeDesc sub = HARNESS_ZERO_INIT(HarnessSubscribeDesc);
    sub.callback             = noop;
    sub.pattern              = ":*";
    CHECK(api->subscribe(m, &sub, nullptr) == HARNESS_E_ARGUMENT);
    sub.pattern = "a:b:c*";
    CHECK(api->subscribe(m, &sub, nullptr) == HARNESS_E_ARGUMENT);
    sub.pattern = "UPPER*";
    CHECK(api->subscribe(m, &sub, nullptr) == HARNESS_E_ARGUMENT);
    sub.pattern = "valid_ns*";
    HarnessId okSub = 0;
    CHECK(api->subscribe(m, &sub, &okSub) == HARNESS_OK && okSub != 0);

    /* NaN/Inf bounds & step rejected in addSetting */
    HarnessSetting badF = HARNESS_ZERO_INIT(HarnessSetting);
    badF.type           = HARNESS_VAL_FLOAT;
    badF.name           = "harden:f";
    badF.get            = [](void*, HarnessValue* v) { v->f = 1.0; };
    badF.min            = std::numeric_limits<double>::quiet_NaN();
    badF.max            = 10.0;
    CHECK(api->addSetting(m, &badF, nullptr) == HARNESS_E_ARGUMENT);
    badF.min  = 0.0;
    badF.max  = std::numeric_limits<double>::infinity();
    CHECK(api->addSetting(m, &badF, nullptr) == HARNESS_E_ARGUMENT);
    badF.max  = 10.0;
    badF.step = std::numeric_limits<double>::quiet_NaN();
    CHECK(api->addSetting(m, &badF, nullptr) == HARNESS_E_ARGUMENT);

    /* STRING setting rejects capacity == 0 without calling owner get() */
    bool strGetCalled = false;
    HarnessSetting strSet = HARNESS_ZERO_INIT(HarnessSetting);
    strSet.type           = HARNESS_VAL_STRING;
    strSet.name           = "harden:str";
    strSet.user           = &strGetCalled;
    strSet.get            = [](void* u, HarnessValue* out) {
        *static_cast<bool*>(u) = true;
        Harness_WriteStringValue(out->text, out->capacity, "ok");
    };
    CHECK(api->addSetting(m, &strSet, nullptr) == HARNESS_OK);
    HarnessValue zeroCap = HARNESS_ZERO_INIT(HarnessValue);
    zeroCap.capacity     = 0;
    zeroCap.text         = nullptr;
    CHECK(api->getSetting("harden:str", &zeroCap) == HARNESS_E_ARGUMENT);
    CHECK(!strGetCalled);

    /* BOOL setting normalizes non-0/1 values to strictly 1 */
    int64_t seenBool = -1;
    HarnessSetting boolSet = HARNESS_ZERO_INIT(HarnessSetting);
    boolSet.type           = HARNESS_VAL_BOOL;
    boolSet.name           = "harden:flag";
    boolSet.user           = &seenBool;
    boolSet.get            = [](void*, HarnessValue* out) { out->i = 0; };
    boolSet.set            = [](void* u, HarnessValue const* v) -> int {
        *static_cast<int64_t*>(u) = v->i;
        return 1;
    };
    CHECK(api->addSetting(m, &boolSet, nullptr) == HARNESS_OK);
    HarnessValue weirdBool = HARNESS_ZERO_INIT(HarnessValue);
    weirdBool.type         = HARNESS_VAL_BOOL;
    weirdBool.i            = 42;
    CHECK(api->setSetting("harden:flag", &weirdBool) == HARNESS_OK);
    CHECK(seenBool == 1);

    /* Failed acquireResource / acquireService / getService clear garbage output handles */
    HarnessResource dirtyRes = HARNESS_ZERO_INIT(HarnessResource);
    dirtyRes.handle          = reinterpret_cast<void*>(0xDEADBEEF);
    CHECK(api->acquireResource("harden:missing", &dirtyRes) == HARNESS_E_NOT_FOUND);
    CHECK(dirtyRes.handle == nullptr && dirtyRes.data == nullptr);
    api->releaseResource(&dirtyRes); /* safe no-op */

    HarnessServiceLease dirtyLease = HARNESS_ZERO_INIT(HarnessServiceLease);
    dirtyLease.handle              = reinterpret_cast<void*>(0xDEADBEEF);
    CHECK(api->acquireService("harden:missing", 1, &dirtyLease) == HARNESS_E_NOT_FOUND);
    CHECK(dirtyLease.handle == nullptr && dirtyLease.table == nullptr);
    api->releaseService(&dirtyLease); /* safe no-op */

    void const* dirtyTable = reinterpret_cast<void const*>(0xDEADBEEF);
    uint32_t    dirtyVer   = 99;
    CHECK(api->getService("harden:missing", 1, &dirtyTable, &dirtyVer) == HARNESS_E_NOT_FOUND);
    CHECK(dirtyTable == nullptr && dirtyVer == 0);

    CHECK(api->close(m) == HARNESS_OK);
}

/* 12. C++20 wrapper: zero-leak removal, UAF-free self-removal, onSave swap, BUSY close */
void testWrapperZeroLeakAndSelfRemoval(HarnessApi const* api) {
    harness::Client a, b;
    CHECK(a.connectWith(api, "WrapA", "1.0"));
    CHECK(b.connectWith(api, "WrapB", "1.0"));

    /* Normal remove() frees closure immediately */
    auto               canary1 = std::make_shared<int>(1);
    std::weak_ptr<int> weak1   = canary1;
    HarnessId          id1     = b.on("wrapa:e1", [c = std::move(canary1)](HarnessEvent const&, HarnessEventCtx*) {
        (void)c;
    });
    CHECK(id1 != 0 && !weak1.expired());
    CHECK(b.remove(id1) == HARNESS_OK);
    CHECK(weak1.expired());

    /* Failed registration must not leak closure */
    auto               canaryFail = std::make_shared<int>(2);
    std::weak_ptr<int> weakFail   = canaryFail;
    CHECK(b.on(":*", [c = std::move(canaryFail)](HarnessEvent const&, HarnessEventCtx*) { (void)c; }) == 0);
    CHECK(weakFail.expired());

    /* Self-removal inside callback: capture remains valid until callback returns, then freed! */
    auto               canarySelf = std::make_shared<int>(777);
    std::weak_ptr<int> weakSelf   = canarySelf;
    int                readAfter  = 0;
    HarnessId          selfId     = 0;
    selfId                        = b.on("wrapa:self", [&, c = std::move(canarySelf)](HarnessEvent const&, HarnessEventCtx*) {
        CHECK(b.remove(selfId) == HARNESS_OK);
        /* If std::function had been destroyed synchronously inside remove(), this would UAF! */
        readAfter = *c;
    });
    CHECK(selfId != 0 && !weakSelf.expired());
    CHECK(a.publish("wrapa:self") == HARNESS_OK);
    CHECK(readAfter == 777);
    CHECK(weakSelf.expired());

    /* setOnSave replacement frees old closure */
    auto               canarySave = std::make_shared<int>(3);
    std::weak_ptr<int> weakSave   = canarySave;
    CHECK(b.setOnSave([c = std::move(canarySave)]() { (void)c; }) == HARNESS_OK);
    CHECK(!weakSave.expired());
    CHECK(b.setOnSave(nullptr) == HARNESS_OK);
    CHECK(weakSave.expired());

    /* Client::close() propagates HARNESS_E_BUSY on same-thread lease */
    static int const svcTable = 1;
    CHECK(a.addService("wrapa:s", 1, &svcTable) != 0);
    auto lease = b.acquireService<int>("wrapa:s", 1);
    CHECK(static_cast<bool>(lease));
    CHECK(a.close() == HARNESS_E_BUSY);
    lease.reset();
    CHECK(b.close() == HARNESS_OK);
}

/* 13. ServiceTracker & ResourceWatcher deduplication and reload lifecycle */
void testTrackerAndWatcherDedupAndReload(HarnessApi const* api) {
    static int const kSvc = 1;
    harness::Client  prov, cons;
    CHECK(prov.connectWith(api, "ProvR", "1.0"));
    CHECK(cons.connectWith(api, "ConsR", "1.0"));

    /* Pre-existing service + resource before tracker/watcher start */
    HarnessId svcId = prov.addService("provr:svc", 1, &kSvc);
    CHECK(svcId != 0);
    CHECK(prov.setResource("provr:res", HARNESS_TYPE_TEXT_PLAIN, "v1") == HARNESS_OK);

    int avail = 0, removed = 0;
    harness::ServiceTracker<int> tracker;
    tracker.start(cons, "provr:svc", 1, [&](uint32_t) { ++avail; }, [&]() { ++removed; });
    CHECK(avail == 1 && removed == 0);

    /* Reload cycle: remove -> re-add */
    CHECK(prov.remove(svcId) == HARNESS_OK);
    CHECK(avail == 1 && removed == 1);
    CHECK(prov.addService("provr:svc", 2, &kSvc) != 0);
    CHECK(avail == 2 && removed == 1);
    tracker.stop();

    /* ResourceWatcher initial + update + clear + re-set */
    std::vector<std::string> seen;
    int                      resRemoved = 0;
    harness::ResourceWatcher watcher;
    watcher.start(
        cons,
        "provr:res",
        [&](harness::Resource&& r) { seen.emplace_back(r.asStringView()); },
        [&]() { ++resRemoved; }
    );
    CHECK(seen.size() == 1 && seen[0] == "v1");
    CHECK(prov.setResource("provr:res", HARNESS_TYPE_TEXT_PLAIN, "v2") == HARNESS_OK);
    CHECK(seen.size() == 2 && seen[1] == "v2");
    CHECK(prov.clearResource("provr:res") == HARNESS_OK);
    CHECK(resRemoved == 1);
    CHECK(prov.setResource("provr:res", HARNESS_TYPE_TEXT_PLAIN, "v3") == HARNESS_OK);
    CHECK(seen.size() == 3 && seen[2] == "v3");
    watcher.stop();

    /* Unversioned on-demand resource (revision == 0) must still be delivered on start()! */
    prov.provideResources("provr:dyn/", [&](char const*, HarnessReply* reply) {
        api->replyResource(reply, HARNESS_TYPE_TEXT_PLAIN, "dyn-val", 7);
    });
    std::vector<std::string> dynSeen;
    harness::ResourceWatcher dynWatcher;
    dynWatcher.start(cons, "provr:dyn/item", [&](harness::Resource&& r) {
        CHECK(r.revision() == 0);
        dynSeen.emplace_back(r.asStringView());
    });
    CHECK(dynSeen.size() == 1 && dynSeen[0] == "dyn-val");
    dynWatcher.stop();
}

/* 14. Pure C11 starter template + HARNESS_NO_FIND portable C11 verification */
void testPureCStarterAndPortableC11(HMODULE peerDll) {
    auto runCheck = reinterpret_cast<IntFn>(GetProcAddress(peerDll, "PeerC_RunStarterAndPortableCheck"));
    CHECK(runCheck != nullptr);
    if (runCheck) {
        CHECK(runCheck() == 0);
    }
    CHECK(std::string_view(Harness_StatusString(HARNESS_OK)) == "HARNESS_OK");
    CHECK(std::string_view(Harness_StatusString(HARNESS_E_BUSY)) == "HARNESS_E_BUSY");
    CHECK(std::string_view(Harness_StatusString(static_cast<HarnessStatus>(999))) == "HARNESS_E_UNKNOWN");
}

/* 15. Offers: providers and consumers that do not know each other */
void testOffers(HarnessApi const* api, PumpFn pump, HMODULE peerDll) {
    auto peerStart = reinterpret_cast<int (*)(HarnessApi const*)>(GetProcAddress(peerDll, "PeerC_OfferStart"));
    auto peerStop  = reinterpret_cast<void (*)(HarnessApi const*)>(GetProcAddress(peerDll, "PeerC_OfferStop"));
    auto peerCount = reinterpret_cast<int (*)(HarnessApi const*)>(GetProcAddress(peerDll, "PeerC_OfferCountItems"));
    CHECK(peerStart && peerStop && peerCount);
    constexpr auto kContract = HARNESS_CONTRACT_BLOCK_TEXTURES;
    std::string const stone = "textures/blocks/stone.png", dirt = "textures/blocks/dirt.png";

    struct Consumer {
        harness::Client                    client;
        harness::OfferFinder               finder;
        std::map<std::string, std::string> pictures;
        int                                changes = 0;

        Consumer(HarnessApi const* hub, char const* name, char const* contract, bool mainThread = false) {
            CHECK(client.connectWith(hub, name, "1.0"));
            finder.start(client, contract, [this] {
                ++changes;
                pictures.clear();
                for (auto const& [item, resource] : finder.resolve())
                    if (auto r = client.acquireResource(resource.c_str())) pictures[item] = r.asStringView();
            }, mainThread);
        }
    };
    auto put = [](harness::Client& c, std::string const& ns, std::string const& item, std::string const& text) {
        CHECK(c.setResource((ns + ":t/" + item).c_str(), HARNESS_TYPE_PNG, text) == HARNESS_OK);
    };

    harness::Client a;
    CHECK(a.connectWith(api, "Mod A", "1.0"));
    put(a, "mod_a", stone, "stone-a");
    put(a, "mod_a", dirt, "dirt-a");
    CHECK(harness::publishOffer(a, "mod_a:offer/blocks", kContract, "mod_a:t/", {stone, dirt}) == HARNESS_OK);

    /* One consumer after the first provider, one on the main thread, one for another contract. */
    Consumer lod(api, "Lod", kContract), map(api, "Map", kContract, true), other(api, "Other", "somebody.else.v1");
    CHECK(lod.changes == 1 && lod.pictures.size() == 2 && lod.pictures[stone] == "stone-a");
    CHECK(map.changes == 1);

    /* A provider in plain C joins later and wins one picture by its priority. */
    CHECK(peerStart(api) == 1);
    CHECK(lod.changes == 2 && lod.pictures[dirt] == "dirt-c" && lod.pictures[stone] == "stone-a");
    CHECK(map.changes == 1);
    pump();
    CHECK(map.changes == 2 && map.pictures == lod.pictures);
    CHECK(peerCount(api) == 3);

    /* Equal priorities: the first name wins, also when it comes last. */
    harness::Client first;
    CHECK(first.connectWith(api, "Aaa", "1.0"));
    put(first, "aaa", stone, "stone-first");
    CHECK(harness::publishOffer(first, "aaa:offer/blocks", kContract, "aaa:t/", {stone}) == HARNESS_OK);
    CHECK(lod.pictures[stone] == "stone-first");

    /* An update, and mods that leave. Unrelated resources are no change. */
    put(first, "aaa", stone, "stone-new");
    int before = lod.changes;
    CHECK(before == 3);
    CHECK(harness::publishOffer(first, "aaa:offer/blocks", kContract, "aaa:t/", {stone}) == HARNESS_OK);
    CHECK(lod.changes == before + 1 && lod.pictures[stone] == "stone-new");
    first.close();
    CHECK(lod.changes == before + 2 && lod.pictures[stone] == "stone-a");
    peerStop(api);
    CHECK(lod.pictures[dirt] == "dirt-a");

    /* Broken offers are refused by the helper and ignored by the finder. */
    CHECK(harness::publishOffer(a, "mod_a:offer/x", kContract, "mod_b:t/", {stone}) == HARNESS_E_ARGUMENT);
    CHECK(harness::publishOffer(a, "mod_a:offer/x", kContract, "mod_a:t/", {"a\nprefix b:"}) == HARNESS_E_ARGUMENT);
    before = lod.changes;
    CHECK(a.setResource("mod_a:offer/x", kContract, "priority many\nprefix mod_a:t/\n") == HARNESS_OK);
    CHECK(a.setResource("mod_a:offer/x", kContract, "") == HARNESS_OK);
    CHECK(lod.changes == before && lod.finder.offers().size() == 1);
    CHECK(a.setResource("mod_a:offer/x", kContract, "future key\r\nprefix mod_a:t/\r\nitem extra\r\n\r\nitem") == HARNESS_OK);
    CHECK(lod.finder.resolve().contains("extra") && lod.finder.offers().size() == 2);

    /* A mod can be provider and consumer at once; everything is gone after close(). */
    a.close();
    CHECK(lod.pictures.empty() && lod.finder.offers().empty());
    pump();
    CHECK(map.pictures.empty() && other.changes == 0);
    put(lod.client, "lod", stone, "stone-lod");
    CHECK(harness::publishOffer(lod.client, "lod:offer/blocks", kContract, "lod:t/", {stone}) == HARNESS_OK);
    pump();
    CHECK(map.pictures[stone] == "stone-lod");

    /* Providers on several threads: the finder ends with the last state. */
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([api, t] {
            std::string     ns = "many" + std::to_string(t);
            harness::Client c;
            CHECK(c.connectWith(api, ns.c_str(), "1.0"));
            for (int i = 1; i <= 100; ++i) {
                std::vector<std::string> items(static_cast<size_t>(i), "x");
                harness::publishOffer(c, (ns + ":offer").c_str(), "test.many.v1", ns + ":", items);
            }
            while (c.acquireResource("lod:done").size() == 0) std::this_thread::yield();
        });
    {
        harness::OfferFinder many;
        many.start(lod.client, "test.many.v1", nullptr);
        auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        auto full  = [&] {
            auto offers = many.offers();
            size_t ready = 0;
            for (auto const& o : offers) ready += o.items.size() == 100;
            return ready == 4;
        };
        while (!full() && std::chrono::steady_clock::now() < limit) std::this_thread::yield();
        CHECK(full());
        lod.client.setResource("lod:done", HARNESS_TYPE_TEXT_PLAIN, "1");
        for (auto& t : threads) t.join();
        CHECK(many.offers().empty());
    }
}

/* 16. Keys: contexts, sides of the modifiers, who clashes with whom, names */
void testKeyConflicts(HarnessApi const* api) {
    harness::Client a, b;
    CHECK(a.connectWith(api, "KeysA", "1.0") && b.connectWith(api, "KeysB", "1.0"));
    auto yes   = [](char const*) { return true; };
    auto clash = [&](char const* x, uint32_t cx, char const* y, uint32_t cy) {
        auto ida = a.addKey("keysa:k", "A", x, nullptr, yes, cx), idb = b.addKey("keysb:k", "B", y, nullptr, yes, cy);
        CHECK(ida != 0 && idb != 0);
        auto list = a.readKeyConflicts("keysa:k"), back = b.readKeyConflicts("keysb:k");
        CHECK(list.size() == back.size());
        for (auto const& k : a.readKeys()) CHECK(k.conflicts == list.size());
        if (!list.empty()) CHECK(list[0].name == "keysb:k" && list[0].label == "B" && list[0].contexts == cy);
        a.remove(ida);
        b.remove(idb);
        return !list.empty();
    };
    constexpr uint32_t G = HARNESS_KEY_IN_GAME, S = HARNESS_KEY_IN_SCREEN;
    CHECK(clash("C", 0, "c", 0) && clash("C", G, "C", G) && clash("C", G, "C", 0) && clash("C", G | S, "C", S));
    CHECK(!clash("C", G, "C", S));
    CHECK(clash("CONTROL,C", 0, "LEFT_CONTROL,C", 0) && clash("C + rctrl", 0, "CTRL,C", 0));
    CHECK(!clash("LEFT_CONTROL,C", 0, "RIGHT_CONTROL,C", 0));
    CHECK(clash("CONTROL,LEFT_SHIFT,Q", 0, "Q,SHIFT,RIGHT_CONTROL", 0));
    CHECK(!clash("LEFT_CONTROL,SHIFT,Q", 0, "RIGHT_CONTROL,SHIFT,Q", 0));
    CHECK(!clash("C", 0, "LEFT_CONTROL,C", 0) && !clash("", 0, "", 0) && !clash("LEFT", 0, "RIGHT", 0));

    /* Keys of one mod do not count against each other. */
    CHECK(a.addKey("keysa:1", "1", "X") != 0 && a.addKey("keysa:2", "2", "X") != 0);
    CHECK(a.readKeyConflicts("keysa:1").empty());
    CHECK(api->readKeyConflicts("keysa:none", [](void*, HarnessKey const*) {}, nullptr) == HARNESS_E_NOT_FOUND);

    /* The struct as it was before contexts, and an unknown context. */
    HarnessKey old = HARNESS_ZERO_INIT(HarnessKey);
    old.structSize = 56;
    old.contexts   = 0xFFFFFFFFu; /* beyond the old size: not read */
    old.name       = "keysb:old";
    old.keys       = "X";
    CHECK(api->addKey(b.handle(), &old, nullptr) == HARNESS_OK);
    CHECK(a.readKeyConflicts("keysa:1").size() == 1);
    old.structSize = sizeof(old);
    old.name       = "keysb:bad";
    CHECK(api->addKey(b.handle(), &old, nullptr) == HARNESS_E_ARGUMENT);

    /* Every code has a name that leads back to it. */
    for (int code = 1; code <= 255; ++code) {
        char name[16];
        CHECK(Harness_KeyNameOf(code, name, sizeof(name)) == 1);
        CHECK(Harness_KeyCodeOf(name, std::strlen(name)) == code);
    }
    char name[16];
    CHECK(Harness_KeyNameOf(0x7B, name, sizeof(name)) && std::string_view(name) == "F12");
    CHECK(Harness_KeyNameOf('C', name, sizeof(name)) && std::string_view(name) == "C");
    CHECK(!Harness_KeyNameOf(0, name, sizeof(name)) && !Harness_KeyNameOf(256, name, sizeof(name)));
    CHECK(!Harness_KeyNameOf(0xA3, name, 5) && Harness_KeyCodeOf("NOPE", 4) == 0);
}

/* 17. The data an event callback was given stays valid after it rewrites the event */
void testRewriteKeepsEventData(HarnessApi const* api) {
    harness::Client a, b;
    CHECK(a.connectWith(api, "Rw A", "1") && b.connectWith(api, "Rw B", "1"));
    std::string const first(4096, 'x'), second(4096, 'y');
    b.on("rw_a:text", [&](HarnessEvent const&, HarnessEventCtx* ctx) {
        CHECK(harness::EventContext(api, ctx).rewrite(first) == HARNESS_OK);
    }, 10);
    bool same = false;
    b.on("rw_a:text", [&](HarnessEvent const& ev, HarnessEventCtx* ctx) {
        CHECK(harness::EventContext(api, ctx).rewrite(second) == HARNESS_OK);
        std::vector<std::string> reuse(64, second); /* would take over freed memory */
        same = std::string_view(static_cast<char const*>(ev.data), ev.size) == first;
    });
    auto result = a.dispatch("rw_a:text", "z", 1);
    CHECK(same);
    CHECK(result.status() == HARNESS_OK && result.asStringView() == second);
    CHECK(a.dispatch("rw_b:text").status() == HARNESS_E_OWNER);
}

/* 18. A save callback that closes another mod: that mod is not called any more */
void testSaveCallbackClosesOther(HarnessApi const* api) {
    struct State {
        HarnessApi const* api;
        HarnessMod        mods[2];
        bool              closed[2];
        int               calledAfterClose;
    } state{api, {}, {}, 0};
    struct User {
        State* state;
        int    self;
    } users[2]{{&state, 0}, {&state, 1}};
    CHECK(api->open("Save A", "1", &state.mods[0]) == HARNESS_OK);
    CHECK(api->open("Save B", "1", &state.mods[1]) == HARNESS_OK);
    for (int i = 0; i < 2; ++i) {
        CHECK(api->setOnSave(state.mods[i], [](void* u) {
            auto& me = *static_cast<User*>(u);
            if (me.state->closed[me.self]) ++me.state->calledAfterClose;
            int other = 1 - me.self;
            if (!me.state->closed[other]) {
                me.state->closed[other] = true;
                CHECK(me.state->api->close(me.state->mods[other]) == HARNESS_OK);
            }
        }, &users[i]) == HARNESS_OK);
    }
    CHECK(api->notifySettingsSaved(nullptr) == HARNESS_OK);
    CHECK(state.calledAfterClose == 0);
    CHECK(api->notifySettingsSaved("nobody") == HARNESS_E_NOT_FOUND);
    for (auto mod : state.mods) (void)api->close(mod);
}

/* 19. onBind may store the keys in its own spelling */
void testBindKeepsOwnersSpelling(HarnessApi const* api) {
    harness::Client c;
    CHECK(c.connectWith(api, "Binder", "1"));
    c.addKey("binder:a", "A", "A", nullptr, [&](char const*) {
        return c.updateKey("binder:a", "LEFT_CONTROL,B") == HARNESS_OK;
    });
    c.addKey("binder:b", "B", "A", nullptr, [](char const*) { return true; });
    CHECK(c.bindKey("binder:a", "lctrl + b") == HARNESS_OK);
    CHECK(c.bindKey("binder:b", " F4 ") == HARNESS_OK);
    auto keys = c.readKeys();
    CHECK(keys.size() == 2 && keys[0].keys == "LEFT_CONTROL,B" && keys[1].keys == "F4");
}

/* 20. A get() that breaks the rules harms neither Harness nor the reader */
void testSettingGetMisuse(HarnessApi const* api) {
    HarnessMod m = 0;
    CHECK(api->open("Misuse", "1", &m) == HARNESS_OK);
    HarnessSetting s = HARNESS_ZERO_INIT(HarnessSetting);
    s.type           = HARNESS_VAL_STRING;
    s.name           = "misuse:text";
    s.get            = [](void*, HarnessValue* out) { out->text = const_cast<char*>("read-only memory"); };
    CHECK(api->addSetting(m, &s, nullptr) == HARNESS_OK);
    char         buffer[1024] = "old";
    HarnessValue v            = HARNESS_ZERO_INIT(HarnessValue);
    v.text                    = buffer;
    v.capacity                = sizeof(buffer);
    CHECK(api->getSetting("misuse:text", &v) == HARNESS_E_REJECTED);
    CHECK(v.text == buffer && v.capacity == sizeof(buffer) && buffer[0] == '\0');

    s.type    = HARNESS_VAL_ENUM;
    s.name    = "misuse:choice";
    s.choices = "Low\0High\0";
    s.get     = [](void*, HarnessValue* out) { out->i = 7; };
    CHECK(api->addSetting(m, &s, nullptr) == HARNESS_OK);
    HarnessValue e = HARNESS_ZERO_INIT(HarnessValue);
    CHECK(api->getSetting("misuse:choice", &e) == HARNESS_E_REJECTED);
    CHECK(api->close(m) == HARNESS_OK);
}

/* 21. Events that cause each other end in an error, not in a stack overflow */
void testEventLoop(HarnessApi const* api) {
    harness::Client c;
    CHECK(c.connectWith(api, "Looper", "1"));
    int           calls = 0;
    HarnessStatus last  = HARNESS_OK;
    c.on("looper:again", [&](HarnessEvent const&, HarnessEventCtx*) {
        ++calls;
        if (HarnessStatus st = c.publish("looper:again"); st != HARNESS_OK) last = st;
    });
    CHECK(c.publish("looper:again") == HARNESS_OK);
    CHECK(last == HARNESS_E_FULL && calls == 16);
    int log = 0;
    c.on("*", [&](HarnessEvent const&, HarnessEventCtx*) { c.setHudLine("looper:log", std::to_string(++log).c_str()); });
    CHECK(c.setHudLine("looper:log", "start") == HARNESS_OK);
    CHECK(log == 16);
    calls = 0;
    CHECK(c.publish("looper:again") == HARNESS_OK && calls > 0); /* works again afterwards */
}

/* 22. Queued events that never run free their data */
void testDroppedEventsFreeData(HarnessApi const* api, VoidFn reset) {
    harness::Client c;
    CHECK(c.connectWith(api, "Dropper", "1"));
    c.on("dropper:big", [](HarnessEvent const&, HarnessEventCtx*) {}, 0, HARNESS_SUB_ON_MAIN_THREAD);
    auto privateBytes = [] {
        PROCESS_MEMORY_COUNTERS_EX info{};
        K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&info), sizeof(info));
        return info.PrivateUsage;
    };
    std::string const big(4u << 20, 'x');
    auto const        before = privateBytes();
    for (int i = 0; i < 50; ++i) CHECK(c.publish("dropper:big", big) == HARNESS_OK);
    reset(); /* drops the queue, as disabling Harness does */
#if !__has_feature(address_sanitizer) /* keeps freed memory on purpose */
    CHECK(privateBytes() < before + (50u << 20));
#else
    (void)before;
#endif
}

/* 23. Wrapper: broken choices, cut UTF-8, offers after stop() */
void testWrapperDetails(HarnessApi const* api, PumpFn pump) {
    harness::Client c;
    CHECK(c.connectWith(api, "Details", "1"));
    CHECK(c.addEnum("details:bad", "Bad", {"Low", "", "High"}, [] { return int64_t{0}; }) == 0);

    c.addString("details:text", "Text", [] { return std::string("\xE3\x81\x82\xE3\x81\x84"); }); /* two letters of 3 bytes */
    CHECK(c.getString("details:text", 6) == std::string("\xE3\x81\x82"));
    CHECK(c.getString("details:text", 7) == std::string("\xE3\x81\x82\xE3\x81\x84"));

    CHECK(c.setResource("details:t/a", HARNESS_TYPE_TEXT_PLAIN, "1") == HARNESS_OK);
    CHECK(harness::publishOffer(c, "details:offer", "details.test.v1", "details:t/", {"a"}) == HARNESS_OK);
    int  changed = 0;
    auto finder  = std::make_unique<harness::OfferFinder>();
    std::thread([&] { finder->start(c, "details.test.v1", [&] { ++changed; }, true); }).join();
    finder->stop();
    pump();
    CHECK(changed == 0);

    /* A provider is not asked for every resource that goes away. */
    int asked = 0;
    c.provideResources("details:", [&](char const*, HarnessReply*) { ++asked; });
    finder->start(c, "details.test.v1", [&] { ++changed; });
    CHECK(c.clearResource("details:t/a") == HARNESS_OK && asked == 0);
    CHECK(c.clearResource("details:offer") == HARNESS_OK && asked == 0 && finder->offers().empty() && changed == 2);
}

/* 24. Many keys: the list is still fast enough to read while drawing a screen */
void testManyKeys(HarnessApi const* api) {
    harness::Client a, b;
    CHECK(a.connectWith(api, "Many A", "1") && b.connectWith(api, "Many B", "1"));
    for (int i = 0; i < 400; ++i) {
        std::string n = std::to_string(i);
        a.addKey(("many_a:" + n).c_str(), "A", ("LEFT_CONTROL,#" + n).c_str());
        b.addKey(("many_b:" + n).c_str(), "B", ("CONTROL,#" + n).c_str());
    }
    auto begin = std::chrono::steady_clock::now();
    auto keys  = a.readKeys();
    auto took  = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    std::printf("800 keys read in %.2f ms\n", took);
    CHECK(keys.size() == 800 && took < 50);
    for (auto const& key : keys) CHECK(key.conflicts == 1);
}

} // namespace

int main() {
    HMODULE harnessDll = LoadLibraryW(L"Harness.dll");
    HMODULE peerDll    = LoadLibraryW(L"PeerC.dll");
    CHECK(harnessDll != nullptr);
    CHECK(peerDll != nullptr);
    if (!harnessDll || !peerDll) return 1;

    auto setMain        = reinterpret_cast<VoidFn>(GetProcAddress(harnessDll, "HarnessTest_SetMainThread"));
    auto pump           = reinterpret_cast<PumpFn>(GetProcAddress(harnessDll, "HarnessTest_PumpMainThread"));
    auto reset          = reinterpret_cast<VoidFn>(GetProcAddress(harnessDll, "HarnessTest_Reset"));
    auto notifyShutdown = reinterpret_cast<VoidFn>(GetProcAddress(harnessDll, "HarnessTest_NotifyShuttingDown"));
    auto logCount       = reinterpret_cast<PumpFn>(GetProcAddress(harnessDll, "HarnessTest_LogCount"));
    CHECK(setMain && pump && reset && notifyShutdown && logCount);
    setMain();

    HarnessApi const* api = Harness_Find(HARNESS_API_VERSION);
    CHECK(api != nullptr);
    CHECK(Harness_Find(0) == nullptr);
    CHECK(Harness_Find(HARNESS_API_VERSION + 1) == nullptr);
    if (!api) return 1;

    reset();
    testBidirectionalWithPureC(api, peerDll);

    reset();
    testValidationAndErrorCodes(api);

    reset();
    testEventBusComprehensive(api, pump, notifyShutdown);

    reset();
    testDroppedMainThreadEventLogsWarning(api, pump, logCount);

    reset();
    testResourcesHudKeysSettings(api);

    reset();
    testServiceTrackerAndLeaseDrain(api);

    reset();
    testConcurrencyAndExceptionSafety(api, pump);

    reset();
    testMultiThreadStress(api, pump);

    reset();
    testStructGrowth(api);

    reset();
    testLeaseOnClosingThread(api);

    reset();
    testSelfRemovalWhileShared(api);

    reset();
    testHardenedValidationAndOutputSafety(api);

    reset();
    testWrapperZeroLeakAndSelfRemoval(api);

    reset();
    testTrackerAndWatcherDedupAndReload(api);

    reset();
    testPureCStarterAndPortableC11(peerDll);

    reset();
    testOffers(api, pump, peerDll);

    reset();
    testKeyConflicts(api);

    reset();
    testRewriteKeepsEventData(api);

    reset();
    testSaveCallbackClosesOther(api);

    reset();
    testBindKeepsOwnersSpelling(api);

    reset();
    testDroppedEventsFreeData(api, reset);

    reset();
    testWrapperDetails(api, pump);

    reset();
    testManyKeys(api);

    reset();
    testSettingGetMisuse(api);

    reset();
    testEventLoop(api);

    /* Mods keep the table, so it has to survive the unloading of Harness. */
    FreeLibrary(peerDll);
    FreeLibrary(harnessDll);
    bool stillLoaded = GetModuleHandleW(L"Harness.dll") != nullptr;
    CHECK(stillLoaded);
    if (stillLoaded) {
        HarnessMod late = 0;
        CHECK(Harness_Find(1) == api);
        CHECK(api->open("Late", "1.0", &late) == HARNESS_OK && api->close(late) == HARNESS_OK);
    }

    if (gFailures == 0) {
        std::printf("ALL HARNESS TESTS PASSED (24 suites including 8-thread stress & C11 checks)\n");
        return 0;
    }
    std::fprintf(stderr, "HARNESS TESTS FAILED: %d failure(s)\n", gFailures);
    std::fflush(nullptr);
    std::_Exit(1); /* a stuck thread must not keep the process alive */
}
