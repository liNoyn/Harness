/* SPDX-License-Identifier: MIT
 * Pure C11 starter template for using the Harness C API directly without C++.
 *
 * Shows every canonical pattern:
 *  - Runtime discovery (Harness_Find) with graceful fallback if absent
 *  - Versioned struct initialization (HARNESS_ZERO_INIT) & ABI probing (HARNESS_API_HAS)
 *  - Bidirectional event hook (rewriteEvent / cancelEvent) + dispatchEvent
 *  - Shared resource set/acquire/release
 *  - Typed service export + unload-safe scoped borrow (acquireService / releaseService)
 *  - HUD line, keybind, and setting registration
 *  - Clean shutdown with HARNESS_E_BUSY awareness
 */
#include "harness/conventions.h"
#include "harness/harness.h"

#include <stdint.h>
#include <string.h>

typedef struct SampleCalcV1 {
    int32_t (*doubleValue)(int32_t x);
} SampleCalcV1;

static int32_t sample_double(int32_t x) { return x * 2; }
static SampleCalcV1 const gCalcTable = {sample_double};

static HarnessApi const* gApi      = NULL;
static HarnessMod        gMod      = 0;
static int               gEnabled  = 1;
static char              gBind[32] = "F9";

static void on_peer_event(void* user, HarnessEvent const* ev, HarnessEventCtx* ctx) {
    (void)user;
    if (!gEnabled) return;
    if (!ctx || !ev->data || ev->size != sizeof(int32_t)) return;
    int32_t value = 0;
    memcpy(&value, ev->data, sizeof(value));
    value += 1;
    gApi->rewriteEvent(ctx, &value, sizeof(value));
}

static void on_key_press(void* user) {
    (void)user;
    if (!gApi || !gMod) return;

    int32_t payload = 10;
    HarnessDispatchReq req = HARNESS_ZERO_INIT(HarnessDispatchReq);
    req.flags = HARNESS_EVENT_CANCELLABLE | HARNESS_EVENT_MUTABLE;
    req.name  = "c_starter:triggered";
    req.data  = &payload;
    req.size  = sizeof(payload);

    HarnessDispatchResult res = HARNESS_ZERO_INIT(HarnessDispatchResult);
    HarnessStatus st = gApi->dispatchEvent(gMod, &req, &res);
    if (st == HARNESS_OK && res.modified && res.data && res.size == sizeof(int32_t)) {
        memcpy(&payload, res.data, sizeof(payload));
    }
    gApi->releaseDispatchResult(&res);
}

static int on_key_bind(void* user, char const* newKeys) {
    (void)user;
    Harness_WriteStringValue(gBind, (uint32_t)sizeof(gBind), newKeys);
    return 1;
}

static void get_enabled(void* user, HarnessValue* out) {
    (void)user;
    out->i = gEnabled ? 1 : 0;
}

static int set_enabled(void* user, HarnessValue const* value) {
    (void)user;
    gEnabled = value->i != 0 ? 1 : 0;
    return 1;
}

/* Call from your mod's enable() */
int SampleCStarter_Enable(void) {
    /* Request the lowest API version this mod requires (1), so it still works
     * on older Harness DLLs even if compiled against a newer header. */
    gApi = Harness_Find(1);
    if (!gApi) {
        /* Harness is optional: keep working normally when absent. */
        return 0;
    }

    HarnessStatus st = gApi->open("C Starter", "1.0.0", &gMod);
    if (st != HARNESS_OK) {
        return (int)st;
    }

    /* Export a typed C service table. */
    gApi->addService(gMod, "c_starter:calc", 1, &gCalcTable, NULL);

    /* Publish a shared resource. */
    char const info[] = "ready";
    gApi->setResource(gMod, "c_starter:state", HARNESS_TYPE_TEXT_PLAIN, info, sizeof(info) - 1);

    /* Subscribe to a peer event with priority. */
    HarnessSubscribeDesc sub = HARNESS_ZERO_INIT(HarnessSubscribeDesc);
    sub.priority             = HARNESS_PRIORITY_NORMAL;
    sub.pattern              = "other_mod:action";
    sub.callback             = on_peer_event;
    gApi->subscribe(gMod, &sub, NULL);

    /* Register a HUD line, a keybind, and a toggle setting. */
    HarnessHudLine hud = HARNESS_ZERO_INIT(HarnessHudLine);
    hud.order          = 50;
    hud.color          = 0xFFFFFFFFu;
    hud.name           = "c_starter:status";
    hud.group          = HARNESS_HUD_GROUP_GENERAL;
    hud.text           = "C Starter Active";
    gApi->setHudLine(gMod, &hud);

    HarnessKey key = HARNESS_ZERO_INIT(HarnessKey);
    key.name       = "c_starter:trigger";
    key.label      = "Trigger C Starter";
    key.keys       = gBind;
    key.onPress    = on_key_press;
    key.onBind     = on_key_bind;
    gApi->addKey(gMod, &key, NULL);

    HarnessSetting setting = HARNESS_ZERO_INIT(HarnessSetting);
    setting.type           = HARNESS_VAL_BOOL;
    setting.name           = "c_starter:enabled";
    setting.label          = "Enable C Starter";
    setting.get            = get_enabled;
    setting.set            = set_enabled;
    gApi->addSetting(gMod, &setting, NULL);

    /* Example of safely borrowing a service (unload-safe across threads). */
    if (HARNESS_API_HAS(gApi, acquireService)) {
        HarnessServiceLease lease = HARNESS_ZERO_INIT(HarnessServiceLease);
        if (gApi->acquireService("c_starter:calc", 1, &lease) == HARNESS_OK) {
            SampleCalcV1 const* calc = (SampleCalcV1 const*)lease.table;
            (void)calc->doubleValue(21);
            gApi->releaseService(&lease);
        }
    }

    gApi->log(gMod, HARNESS_LOG_INFO, Harness_StatusString(HARNESS_OK));
    return 0;
}

/* Call from your mod's disable(). Returns HARNESS_E_BUSY if this thread still
 * holds a lease on c_starter:calc (keep gCalcTable alive until released). */
HarnessStatus SampleCStarter_Disable(void) {
    HarnessStatus st = HARNESS_OK;
    if (gApi && gMod) {
        st   = gApi->close(gMod);
        gMod = 0;
    }
    return st;
}
