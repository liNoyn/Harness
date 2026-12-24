/* SPDX-License-Identifier: MIT */
#include "core/Host.h"
#include "core/Hub.h"
#include "harness/harness.h"

#include <exception>
#include <string>

namespace {

using harness::core::Hub;

/* Guarantee that no C++ exception ever crosses the extern "C" ABI boundary. */
template <typename Fn>
HarnessStatus guardStatus(char const* where, Fn&& fn) noexcept {
    try {
        return fn();
    } catch (std::exception const& ex) {
        try {
            harness::core::hostLog(HARNESS_LOG_ERROR, std::string("[Harness] Internal exception in ") + where + ": " + ex.what());
        } catch (...) {}
        return HARNESS_E_INTERNAL;
    } catch (...) {
        try {
            harness::core::hostLog(HARNESS_LOG_ERROR, std::string("[Harness] Unknown internal exception in ") + where);
        } catch (...) {}
        return HARNESS_E_INTERNAL;
    }
}

template <typename R, typename Fn>
R guardValue(char const* where, R fallback, Fn&& fn) noexcept {
    try {
        return fn();
    } catch (std::exception const& ex) {
        try {
            harness::core::hostLog(HARNESS_LOG_ERROR, std::string("[Harness] Internal exception in ") + where + ": " + ex.what());
        } catch (...) {}
        return fallback;
    } catch (...) {
        try {
            harness::core::hostLog(HARNESS_LOG_ERROR, std::string("[Harness] Unknown internal exception in ") + where);
        } catch (...) {}
        return fallback;
    }
}

template <typename Fn>
void guardVoid(char const* where, Fn&& fn) noexcept {
    try {
        fn();
    } catch (std::exception const& ex) {
        try {
            harness::core::hostLog(HARNESS_LOG_ERROR, std::string("[Harness] Internal exception in ") + where + ": " + ex.what());
        } catch (...) {}
    } catch (...) {
        try {
            harness::core::hostLog(HARNESS_LOG_ERROR, std::string("[Harness] Unknown internal exception in ") + where);
        } catch (...) {}
    }
}

HarnessStatus api_open(char const* name, char const* version, HarnessMod* out) {
    return guardStatus("open", [&]() { return Hub::instance().open(name, version, out); });
}
HarnessStatus api_close(HarnessMod mod) {
    return guardStatus("close", [&]() { return Hub::instance().close(mod); });
}
HarnessStatus api_remove(HarnessMod mod, HarnessId id) {
    return guardStatus("remove", [&]() { return Hub::instance().remove(mod, id); });
}
HarnessStatus api_log(HarnessMod mod, int32_t level, char const* text) {
    return guardStatus("log", [&]() { return Hub::instance().log(mod, level, text); });
}
HarnessStatus api_readMods(HarnessReadModFn read, void* user) {
    return guardStatus("readMods", [&]() { return Hub::instance().readMods(read, user); });
}
HarnessStatus api_getModInfo(char const* nameOrNamespace, HarnessReadModFn read, void* user) {
    return guardStatus("getModInfo", [&]() { return Hub::instance().getModInfo(nameOrNamespace, read, user); });
}
HarnessStatus api_getStats(HarnessStats* out) {
    return guardStatus("getStats", [&]() { return Hub::instance().getStats(out); });
}
HarnessStatus api_runOnMainThread(HarnessMod mod, HarnessTaskFn fn, void* user) {
    return guardStatus("runOnMainThread", [&]() { return Hub::instance().runOnMainThread(mod, fn, user); });
}
int32_t api_isMainThread(void) {
    return guardValue<int32_t>("isMainThread", 0, [&]() { return Hub::instance().isMainThread(); });
}

HarnessStatus api_subscribe(HarnessMod mod, HarnessSubscribeDesc const* desc, HarnessId* out) {
    return guardStatus("subscribe", [&]() { return Hub::instance().subscribe(mod, desc, out); });
}
HarnessStatus api_publish(HarnessMod mod, char const* event, void const* data, uint32_t size) {
    return guardStatus("publish", [&]() { return Hub::instance().publish(mod, event, data, size); });
}
HarnessStatus api_dispatchEvent(HarnessMod mod, HarnessDispatchReq const* req, HarnessDispatchResult* result) {
    return guardStatus("dispatchEvent", [&]() { return Hub::instance().dispatchEvent(mod, req, result); });
}
void api_releaseDispatchResult(HarnessDispatchResult* result) {
    guardVoid("releaseDispatchResult", [&]() { Hub::instance().releaseDispatchResult(result); });
}
HarnessStatus api_cancelEvent(HarnessEventCtx* ctx) {
    return guardStatus("cancelEvent", [&]() { return Hub::instance().cancelEvent(ctx); });
}
HarnessStatus api_rewriteEvent(HarnessEventCtx* ctx, void const* data, uint32_t size) {
    return guardStatus("rewriteEvent", [&]() { return Hub::instance().rewriteEvent(ctx, data, size); });
}

HarnessStatus api_setResource(HarnessMod mod, char const* name, char const* type, void const* data, uint64_t size) {
    return guardStatus("setResource", [&]() { return Hub::instance().setResource(mod, name, type, data, size); });
}
HarnessStatus api_clearResource(HarnessMod mod, char const* name) {
    return guardStatus("clearResource", [&]() { return Hub::instance().clearResource(mod, name); });
}
HarnessStatus api_provideResources(HarnessMod mod, char const* prefix, HarnessProvideFn fn, void* user, HarnessId* out) {
    return guardStatus("provideResources", [&]() { return Hub::instance().provideResources(mod, prefix, fn, user, out); });
}
HarnessStatus api_replyResource(HarnessReply* reply, char const* type, void const* data, uint64_t size) {
    return guardStatus("replyResource", [&]() { return Hub::instance().replyResource(reply, type, data, size); });
}
HarnessStatus api_replyResourceVersioned(
    HarnessReply* reply,
    char const*   type,
    void const*   data,
    uint64_t      size,
    uint64_t      revision
) {
    return guardStatus("replyResourceVersioned", [&]() {
        return Hub::instance().replyResourceVersioned(reply, type, data, size, revision);
    });
}
HarnessStatus api_acquireResource(char const* name, HarnessResource* out) {
    return guardStatus("acquireResource", [&]() { return Hub::instance().acquireResource(name, out); });
}
void api_releaseResource(HarnessResource* resource) {
    guardVoid("releaseResource", [&]() { Hub::instance().releaseResource(resource); });
}
HarnessStatus api_readResources(char const* prefix, HarnessReadResourceFn read, void* user) {
    return guardStatus("readResources", [&]() { return Hub::instance().readResources(prefix, read, user); });
}
uint64_t api_resourceRevision(char const* name) {
    return guardValue<uint64_t>("resourceRevision", 0, [&]() { return Hub::instance().resourceRevision(name); });
}

HarnessStatus api_addService(HarnessMod mod, char const* name, uint32_t version, void const* table, HarnessId* out) {
    return guardStatus("addService", [&]() { return Hub::instance().addService(mod, name, version, table, out); });
}
HarnessStatus api_getService(char const* name, uint32_t minVersion, void const** table, uint32_t* outVersion) {
    return guardStatus("getService", [&]() { return Hub::instance().getService(name, minVersion, table, outVersion); });
}
HarnessStatus api_acquireService(char const* name, uint32_t minVersion, HarnessServiceLease* out) {
    return guardStatus("acquireService", [&]() { return Hub::instance().acquireService(name, minVersion, out); });
}
void api_releaseService(HarnessServiceLease* lease) {
    guardVoid("releaseService", [&]() { Hub::instance().releaseService(lease); });
}
HarnessStatus api_readServices(char const* prefix, HarnessReadServiceFn read, void* user) {
    return guardStatus("readServices", [&]() { return Hub::instance().readServices(prefix, read, user); });
}

HarnessStatus api_setHudLine(HarnessMod mod, HarnessHudLine const* line) {
    return guardStatus("setHudLine", [&]() { return Hub::instance().setHudLine(mod, line); });
}
HarnessStatus api_clearHudLine(HarnessMod mod, char const* name) {
    return guardStatus("clearHudLine", [&]() { return Hub::instance().clearHudLine(mod, name); });
}
HarnessStatus api_readHud(HarnessReadHudFn read, void* user) {
    return guardStatus("readHud", [&]() { return Hub::instance().readHud(read, user); });
}
uint64_t api_hudRevision(void) {
    return guardValue<uint64_t>("hudRevision", 0, [&]() { return Hub::instance().hudRevision(); });
}

HarnessStatus api_addKey(HarnessMod mod, HarnessKey const* key, HarnessId* out) {
    return guardStatus("addKey", [&]() { return Hub::instance().addKey(mod, key, out); });
}
HarnessStatus api_updateKey(HarnessMod mod, char const* name, char const* keys) {
    return guardStatus("updateKey", [&]() { return Hub::instance().updateKey(mod, name, keys); });
}
HarnessStatus api_bindKey(char const* name, char const* keys) {
    return guardStatus("bindKey", [&]() { return Hub::instance().bindKey(name, keys); });
}
HarnessStatus api_pressKey(char const* name) {
    return guardStatus("pressKey", [&]() { return Hub::instance().pressKey(name); });
}
HarnessStatus api_readKeys(HarnessReadKeyFn read, void* user) {
    return guardStatus("readKeys", [&]() { return Hub::instance().readKeys(read, user); });
}

HarnessStatus api_readKeyConflicts(char const* name, HarnessReadKeyFn read, void* user) {
    return guardStatus("readKeyConflicts", [&]() { return Hub::instance().readKeyConflicts(name, read, user); });
}

HarnessStatus api_addSetting(HarnessMod mod, HarnessSetting const* setting, HarnessId* out) {
    return guardStatus("addSetting", [&]() { return Hub::instance().addSetting(mod, setting, out); });
}
HarnessStatus api_setOnSave(HarnessMod mod, HarnessTaskFn fn, void* user) {
    return guardStatus("setOnSave", [&]() { return Hub::instance().setOnSave(mod, fn, user); });
}
HarnessStatus api_notifySettingsSaved(char const* modNameOrNull) {
    return guardStatus("notifySettingsSaved", [&]() { return Hub::instance().notifySettingsSaved(modNameOrNull); });
}
HarnessStatus api_getSetting(char const* name, HarnessValue* value) {
    return guardStatus("getSetting", [&]() { return Hub::instance().getSetting(name, value); });
}
HarnessStatus api_setSetting(char const* name, HarnessValue const* value) {
    return guardStatus("setSetting", [&]() { return Hub::instance().setSetting(name, value); });
}
HarnessStatus api_readSettings(char const* prefix, HarnessReadSettingFn read, void* user) {
    return guardStatus("readSettings", [&]() { return Hub::instance().readSettings(prefix, read, user); });
}

/* Lock down ABI struct sizes on x64 to prevent accidental layout breaks. */
static_assert(sizeof(HarnessModInfo) == 32);
static_assert(sizeof(HarnessStats) == 56);
static_assert(sizeof(HarnessEvent) == 40);
static_assert(sizeof(HarnessSubscribeDesc) == 40);
static_assert(sizeof(HarnessDispatchReq) == 32);
static_assert(sizeof(HarnessDispatchResult) == 32);
static_assert(sizeof(HarnessResource) == 48);
static_assert(sizeof(HarnessResourceInfo) == 40);
static_assert(sizeof(HarnessServiceInfo) == 24);
static_assert(sizeof(HarnessServiceLease) == 24);
static_assert(sizeof(HarnessHudLine) == 40);
static_assert(sizeof(HarnessKey) == 64);
static_assert(sizeof(HarnessValue) == 40);
static_assert(sizeof(HarnessSetting) == 104);

HarnessApi const gApi = {
    HARNESS_API_VERSION,
    sizeof(HarnessApi),

    api_open,
    api_close,
    api_remove,
    api_log,
    api_readMods,
    api_getModInfo,
    api_getStats,
    api_runOnMainThread,
    api_isMainThread,

    api_subscribe,
    api_publish,
    api_dispatchEvent,
    api_releaseDispatchResult,
    api_cancelEvent,
    api_rewriteEvent,

    api_setResource,
    api_clearResource,
    api_provideResources,
    api_replyResource,
    api_replyResourceVersioned,
    api_acquireResource,
    api_releaseResource,
    api_readResources,
    api_resourceRevision,

    api_addService,
    api_getService,
    api_acquireService,
    api_releaseService,
    api_readServices,

    api_setHudLine,
    api_clearHudLine,
    api_readHud,
    api_hudRevision,

    api_addKey,
    api_updateKey,
    api_bindKey,
    api_pressKey,
    api_readKeys,

    api_addSetting,
    api_setOnSave,
    api_notifySettingsSaved,
    api_getSetting,
    api_setSetting,
    api_readSettings,

    api_readKeyConflicts,
};

} // namespace

extern "C" __declspec(dllexport) HarnessApi const* Harness_GetApi(uint32_t minVersion) {
    try {
        if (minVersion == 0 || minVersion > HARNESS_API_VERSION) return nullptr;
        /* Mods keep the table, so from now on this DLL stays loaded even if
         * LeviLamina unloads the mod. */
        static bool const pinned = []() {
            HMODULE self = nullptr;
            return GetModuleHandleExW(
                       GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                       reinterpret_cast<LPCWSTR>(&gApi),
                       &self
                   ) != 0;
        }();
        if (!pinned) return nullptr;
        return &gApi;
    } catch (...) {
        return nullptr;
    }
}
