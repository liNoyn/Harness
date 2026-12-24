/* SPDX-License-Identifier: MIT
 * Bidirectional example Peer A:
 *  - Publishes a shared resource ("examplepeera:state") and a typed service ("examplepeera:calc")
 *  - Dispatches a cancellable/mutable event ("examplepeera:action") that Peer B can hook
 *  - Exposes a HUD line, a keybind, and typed settings (toggle, int, enum)
 */
#include "harness/harness.hpp"

#include "ll/api/mod/NativeMod.h"
#include "ll/api/mod/RegisterHelper.h"

#include <cstdint>
#include <string>

namespace {

struct PeerACalcV1 {
    int32_t (*scale)(int32_t value);
};

int32_t calcScale(int32_t value) { return value * 2; }
constexpr PeerACalcV1 kCalcTable{calcScale};

class PeerAMod {
public:
    static PeerAMod& getInstance() {
        static PeerAMod inst;
        return inst;
    }

    bool load() { return true; }

    bool enable() {
        if (mClient.connect("ExamplePeerA", "0.1.0")) {
            mClient.logInfo("Connected to Harness.");
            mClient.setResource("examplepeera:state", HARNESS_TYPE_TEXT_PLAIN, "ready");
            mClient.addService("examplepeera:calc", 1, &kCalcTable);
            mClient.setHudLine("examplepeera:status", "PeerA: Ready", 10, 0xFF88CCFFu, HARNESS_HUD_GROUP_GENERAL);

            mClient.addToggle(
                "examplepeera:enabled",
                "Enable Peer A",
                [this]() { return mEnabled; },
                [this](bool v) {
                    mEnabled = v;
                    return true;
                }
            );
            mClient.addInt(
                "examplepeera:factor",
                "Factor",
                1,
                100,
                [this]() { return mFactor; },
                [this](int64_t v) {
                    mFactor = v;
                    return true;
                }
            );
            mClient.addEnum(
                "examplepeera:mode",
                "Mode",
                {"Normal", "Boost"},
                [this]() { return mMode; },
                [this](int64_t v) {
                    mMode = v;
                    return true;
                }
            );
            mClient.setOnSave([this]() { mClient.logInfo("PeerA settings saved."); });

            auto triggerAction = [this]() {
                int32_t payload = static_cast<int32_t>(mFactor);
                auto    res     = mClient.dispatchPod("examplepeera:action", payload);
                int32_t result  = (!res.cancelled() && res.modified()) ? res.asPod<int32_t>().value_or(payload) : payload;
                std::string msg = "Live dispatch examplepeera:action: input=" + std::to_string(payload) +
                                  " output=" + std::to_string(result) +
                                  " modified=" + std::to_string(res.modified() ? 1 : 0) +
                                  " cancelled=" + std::to_string(res.cancelled() ? 1 : 0) +
                                  " isMainThread=" + std::to_string(mClient.isMainThread() ? 1 : 0);
                mClient.logInfo(msg.c_str());
                if (!res.cancelled() && res.modified()) {
                    std::string line = "PeerA: Result=" + std::to_string(result);
                    mClient.setHudLine("examplepeera:status", line.c_str(), 10, 0xFF88CCFFu, HARNESS_HUD_GROUP_GENERAL);
                }
            };

            mClient.addKey("examplepeera:trigger", "Trigger Peer A Action", "F8", triggerAction);
            mClient.runOnMainThread(triggerAction);
        }
        return true;
    }

    bool disable() {
        mClient.close();
        return true;
    }

    bool unload() { return true; }

private:
    harness::Client mClient;
    bool            mEnabled{true};
    int64_t         mFactor{5};
    int64_t         mMode{0};
};

} // namespace

LL_REGISTER_MOD(PeerAMod, PeerAMod::getInstance());
