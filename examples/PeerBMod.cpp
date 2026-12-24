/* SPDX-License-Identifier: MIT
 * Bidirectional example Peer B:
 *  - Uses load-order-independent ServiceTracker + ResourceWatcher for Peer A
 *  - Hooks "examplepeera:action" and rewrites its payload using an unload-safe ServiceLease
 *  - Updates its own HUD line reactively when Peer A's resource changes or disappears
 */
#include "harness/harness.hpp"

#include "ll/api/mod/NativeMod.h"
#include "ll/api/mod/RegisterHelper.h"

#include <cstdint>
#include <cstring>
#include <string>

namespace {

struct PeerACalcV1 {
    int32_t (*scale)(int32_t value);
};

class PeerBMod {
public:
    static PeerBMod& getInstance() {
        static PeerBMod inst;
        return inst;
    }

    bool load() { return true; }

    bool enable() {
        if (mClient.connect("ExamplePeerB", "0.1.0")) {
            mClient.logInfo("Connected to Harness.");
            mCalcTracker.start(
                mClient,
                "examplepeera:calc",
                1,
                [this](uint32_t ver) {
                    std::string msg = "ServiceTracker bound examplepeera:calc v" + std::to_string(ver);
                    mClient.logInfo(msg.c_str());
                },
                [this]() { mClient.logInfo("ServiceTracker unbound examplepeera:calc"); }
            );

            mStateWatcher.start(
                mClient,
                "examplepeera:state",
                [this](harness::Resource&& res) {
                    std::string val(res.asStringView());
                    std::string line = "PeerB: PeerA=" + val;
                    mClient.setHudLine("examplepeerb:linked", line.c_str(), 20, 0xFF88FF88u, HARNESS_HUD_GROUP_GENERAL);
                    std::string msg = "ResourceWatcher got examplepeera:state='" + val +
                                      "' rev=" + std::to_string(res.revision());
                    mClient.logInfo(msg.c_str());
                },
                [this]() { mClient.clearHudLine("examplepeerb:linked"); }
            );

            mClient.on(
                "examplepeera:action",
                [this](HarnessEvent const& ev, HarnessEventCtx* rawCtx) {
                    harness::EventContext ctx(mClient.api(), rawCtx);
                    if (!ctx || ev.size != sizeof(int32_t)) return;

                    int32_t v = 0;
                    std::memcpy(&v, ev.data, sizeof(v));
                    if (auto calc = mCalcTracker.borrow()) {
                        v = calc->scale(v) + 10;
                    }
                    ctx.rewritePod(v);
                },
                HARNESS_PRIORITY_HIGH
            );
        }
        return true;
    }

    bool disable() {
        mStateWatcher.stop();
        mCalcTracker.stop();
        mClient.close();
        return true;
    }

    bool unload() { return true; }

private:
    harness::Client                      mClient;
    harness::ServiceTracker<PeerACalcV1> mCalcTracker;
    harness::ResourceWatcher             mStateWatcher;
};

} // namespace

LL_REGISTER_MOD(PeerBMod, PeerBMod::getInstance());
