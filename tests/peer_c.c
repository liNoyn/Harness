/* SPDX-License-Identifier: MIT
 * Pure C11 peer mod DLL: compiled with /W4 /WX and zero C++ dependencies.
 * Discovers Harness.dll at runtime without linking.
 */
#include "harness/conventions.h"
#include "harness/harness.h"
#include "harness/offers.h"

#include <stdint.h>
#include <string.h>

typedef struct PeerCMathService {
    int32_t (*add)(int32_t a, int32_t b);
} PeerCMathService;

static int32_t math_add(int32_t a, int32_t b) { return a + b; }

static PeerCMathService const gMathTable = {math_add};

static HarnessApi const* gApi        = NULL;
static HarnessMod        gMod        = 0;
static int32_t           gEventCount = 0;
static char              gLabel[64]  = "initial-c";

static void on_any_event(void* user, HarnessEvent const* ev, HarnessEventCtx* ctx) {
    (void)user;
    if (ev->name && strcmp(ev->name, "peer_b:transform") == 0 && ctx != NULL) {
        if (ev->size == sizeof(int32_t)) {
            int32_t val = 0;
            memcpy(&val, ev->data, sizeof(val));
            val *= 10;
            gApi->rewriteEvent(ctx, &val, sizeof(val));
        }
    }
    ++gEventCount;
}

static void provide_specific(void* user, char const* name, HarnessReply* reply) {
    (void)user;
    if (strcmp(name, "peer_c:dyn/hello") == 0) {
        char const msg[] = "hello-from-c";
        gApi->replyResource(reply, HARNESS_TYPE_TEXT_PLAIN, msg, sizeof(msg) - 1);
    }
}

static void provide_fallback(void* user, char const* name, HarnessReply* reply) {
    (void)user;
    if (strcmp(name, "peer_c:dyn/fallback") == 0) {
        char const msg[] = "fallback-from-c";
        gApi->replyResource(reply, HARNESS_TYPE_TEXT_PLAIN, msg, sizeof(msg) - 1);
    }
}

static void get_label(void* user, HarnessValue* out) {
    (void)user;
    Harness_WriteStringValue(out->text, out->capacity, gLabel);
}

static int set_label(void* user, HarnessValue const* value) {
    (void)user;
    if (!value->text) return 0;
    Harness_WriteStringValue(gLabel, (uint32_t)sizeof(gLabel), value->text);
    return 1;
}

__declspec(dllexport) int PeerC_Start(void) {
    gApi = Harness_Find(HARNESS_API_VERSION);
    if (!gApi) return -1;
    if (gApi->open("Peer C", "1.0.0", &gMod) != HARNESS_OK) return -2;

    if (gApi->addService(gMod, "peer_c:math", 2, &gMathTable, NULL) != HARNESS_OK) return -3;

    HarnessSubscribeDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.structSize = sizeof(desc);
    desc.priority   = HARNESS_PRIORITY_HIGH;
    desc.pattern    = "peer_b:*";
    desc.callback   = on_any_event;
    if (gApi->subscribe(gMod, &desc, NULL) != HARNESS_OK) return -4;

    if (gApi->provideResources(gMod, "peer_c:dyn/", provide_specific, NULL, NULL) != HARNESS_OK) return -5;
    if (gApi->provideResources(gMod, "peer_c:", provide_fallback, NULL, NULL) != HARNESS_OK) return -6;

    HarnessHudLine hud;
    memset(&hud, 0, sizeof(hud));
    hud.structSize = sizeof(hud);
    hud.order      = 5;
    hud.color      = 0xFF00FF00u;
    hud.name       = "peer_c:status";
    hud.group      = HARNESS_HUD_GROUP_GENERAL;
    hud.text       = "PeerC Ready";
    if (gApi->setHudLine(gMod, &hud) != HARNESS_OK) return -7;

    HarnessSetting strSet;
    memset(&strSet, 0, sizeof(strSet));
    strSet.structSize = sizeof(strSet);
    strSet.type       = HARNESS_VAL_STRING;
    strSet.name       = "peer_c:label";
    strSet.label      = "Label";
    strSet.get        = get_label;
    strSet.set        = set_label;
    if (gApi->addSetting(gMod, &strSet, NULL) != HARNESS_OK) return -8;

    return 0;
}

__declspec(dllexport) int32_t PeerC_EventCount(void) { return gEventCount; }

extern int           Harness_PortableC11Check(HarnessApi const* api);
extern int           SampleCStarter_Enable(void);
extern HarnessStatus SampleCStarter_Disable(void);

/* A provider and a consumer of offers without any C++. */
static HarnessMod gOfferMod = 0;

__declspec(dllexport) int PeerC_OfferStart(HarnessApi const* api) {
    char const offer[] = "prefix offer_c:t/\npriority 5\nitem textures/blocks/dirt.png\n";
    if (api->open("Offer C", "1.0", &gOfferMod) != HARNESS_OK) return 0;
    return api->setResource(gOfferMod, "offer_c:t/textures/blocks/dirt.png", HARNESS_TYPE_PNG, "dirt-c", 6) == HARNESS_OK
        && api->setResource(gOfferMod, "offer_c:offer/blocks", HARNESS_CONTRACT_BLOCK_TEXTURES, offer, sizeof(offer) - 1)
               == HARNESS_OK;
}
__declspec(dllexport) void PeerC_OfferStop(HarnessApi const* api) { api->close(gOfferMod); }

typedef struct OfferCount {
    HarnessApi const* api;
    int               items;
} OfferCount;
static void count_items(void* user, HarnessResourceInfo const* info) {
    OfferCount*     count = (OfferCount*)user;
    HarnessResource res   = HARNESS_ZERO_INIT(HarnessResource);
    if (strcmp(info->type, HARNESS_CONTRACT_BLOCK_TEXTURES) != 0) return;
    if (count->api->acquireResource(info->name, &res) != HARNESS_OK) return;
    {
        HarnessOfferReader reader;
        HarnessOfferLine   line;
        reader.next = (char const*)res.data;
        reader.end  = reader.next + res.size;
        while (Harness_NextOfferLine(&reader, &line)) count->items += Harness_OfferKeyIs(&line, "item");
    }
    count->api->releaseResource(&res);
}
__declspec(dllexport) int PeerC_OfferCountItems(HarnessApi const* api) {
    OfferCount count;
    count.api   = api;
    count.items = 0;
    api->readResources(NULL, count_items, &count);
    return count.items;
}

__declspec(dllexport) int PeerC_RunStarterAndPortableCheck(void) {
    HarnessApi const* api = Harness_Find(HARNESS_API_VERSION);
    if (!api) return -100;
    int rc = Harness_PortableC11Check(api);
    if (rc != 0) return rc;
    rc = SampleCStarter_Enable();
    if (rc != 0) return -200 - rc;
    HarnessStatus st = SampleCStarter_Disable();
    if (st != HARNESS_OK) return -300 - (int)st;
    return 0;
}

__declspec(dllexport) void PeerC_Stop(void) {
    if (gApi && gMod) {
        gApi->close(gMod);
        gMod = 0;
    }
    gEventCount = 0;
    Harness_WriteStringValue(gLabel, (uint32_t)sizeof(gLabel), "initial-c");
}
