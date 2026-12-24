/* SPDX-License-Identifier: MIT
 * Strict portable C11 compile check: verifies harness.h and conventions.h
 * compile cleanly with HARNESS_NO_FIND (zero <windows.h> dependency) under /W4 /WX.
 */
#define HARNESS_NO_FIND
#include "harness/conventions.h"
#include "harness/harness.h"
#include "harness/keys.h"

#include <string.h>

int Harness_PortableC11Check(HarnessApi const* api) {
    HarnessStats          stats   = HARNESS_ZERO_INIT(HarnessStats);
    HarnessSubscribeDesc  sub     = HARNESS_ZERO_INIT(HarnessSubscribeDesc);
    HarnessDispatchReq    req     = HARNESS_ZERO_INIT(HarnessDispatchReq);
    HarnessDispatchResult res     = HARNESS_ZERO_INIT(HarnessDispatchResult);
    HarnessResource       rsrc    = HARNESS_ZERO_INIT(HarnessResource);
    HarnessServiceLease   lease   = HARNESS_ZERO_INIT(HarnessServiceLease);
    HarnessHudLine        hud     = HARNESS_ZERO_INIT(HarnessHudLine);
    HarnessKey            key     = HARNESS_ZERO_INIT(HarnessKey);
    HarnessValue          val     = HARNESS_ZERO_INIT(HarnessValue);
    HarnessSetting        setting = HARNESS_ZERO_INIT(HarnessSetting);

    if (!HARNESS_STRUCT_HAS(&stats, HarnessStats, hudRevision)) return -1;
    if (!HARNESS_STRUCT_HAS(&sub, HarnessSubscribeDesc, user)) return -2;
    if (!HARNESS_STRUCT_HAS(&req, HarnessDispatchReq, size)) return -3;
    if (!HARNESS_STRUCT_HAS(&res, HarnessDispatchResult, handle)) return -4;
    if (!HARNESS_STRUCT_HAS(&rsrc, HarnessResource, handle)) return -5;
    if (!HARNESS_STRUCT_HAS(&lease, HarnessServiceLease, handle)) return -6;
    if (!HARNESS_STRUCT_HAS(&hud, HarnessHudLine, text)) return -7;
    if (!HARNESS_STRUCT_HAS(&key, HarnessKey, user)) return -8;
    if (!HARNESS_STRUCT_HAS(&val, HarnessValue, capacity)) return -9;
    if (!HARNESS_STRUCT_HAS(&setting, HarnessSetting, user)) return -10;

    if (strcmp(Harness_StatusString(HARNESS_OK), "HARNESS_OK") != 0) return -11;
    if (strcmp(Harness_StatusString(HARNESS_E_BUSY), "HARNESS_E_BUSY") != 0) return -12;
    if (strcmp(Harness_StatusString((HarnessStatus)999), "HARNESS_E_UNKNOWN") != 0) return -13;

    if (api != NULL) {
        if (!HARNESS_API_HAS(api, open)) return -14;
        if (!HARNESS_API_HAS(api, readSettings)) return -15;
    }

    char buf[8];
    Harness_WriteStringValue(buf, (uint32_t)sizeof(buf), "0123456789");
    if (strcmp(buf, "0123456") != 0) return -16;

    return 0;
}
