/* SPDX-License-Identifier: MIT
 * Shared C11 service/resource/event contract published by KilnHarnessBridge.
 * Both KilnHarnessBridge and any consumer MOD include this single header.
 */
#ifndef KILN_HARNESS_SERVICE_H
#define KILN_HARNESS_SERVICE_H

#ifdef __cplusplus
extern "C" {
#endif

#define KILN_HARNESS_SERVICE_NAME     "kilnharnessbridge:kiln"
#define KILN_HARNESS_SERVICE_VERSION  1u

#define KILN_HARNESS_RES_ENABLED      "kilnharnessbridge:enabled"
#define KILN_HARNESS_RES_ACTIVE_PACKS "kilnharnessbridge:active_packs"
#define KILN_HARNESS_RES_RELOAD_BUSY  "kilnharnessbridge:reload_busy"

/* The block pictures of the active packs, for the contract "harness.block-textures.v1". */
#define KILN_HARNESS_OFFER_TEXTURES     "kilnharnessbridge:offer/block-textures"
#define KILN_HARNESS_RES_TEXTURE_PREFIX "kilnharnessbridge:texture/"

#define KILN_HARNESS_HUD_STATUS       "kilnharnessbridge:status"
#define KILN_HARNESS_EVENT_CHANGED    "kilnharnessbridge:state.changed"

typedef struct KilnHarnessServiceV1 {
    /* Thread-safe unless noted otherwise. */
    int (*apiVersion)(void);
    int (*enabled)(void);
    int (*activePacks)(char* buf, int size);
    int (*drawsBlock)(char const* bedrockName);
    /* Main thread only. Returns 1 when the reload request was taken. */
    int (*requestReload)(void);
    int (*reloadBusy)(void);
} KilnHarnessServiceV1;

#ifdef __cplusplus
}
#endif

#endif /* KILN_HARNESS_SERVICE_H */
