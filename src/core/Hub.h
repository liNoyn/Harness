/* SPDX-License-Identifier: MIT */
#pragma once

#include "harness/harness.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace harness::core {

struct AlignedBuffer {
    std::atomic<uint32_t> refs{1};
    void*                 data{};
    uint64_t              size{};
    std::string           type;
    uint64_t              revision{};

    static AlignedBuffer* create(void const* src, uint64_t len, std::string_view mimeType = {}, uint64_t rev = 0);
    void                  addRef() noexcept;
    void                  release() noexcept;

private:
    friend struct std::default_delete<AlignedBuffer>;
    AlignedBuffer()  = default;
    ~AlignedBuffer();
};

struct ReleaseBuffer {
    void operator()(AlignedBuffer* buffer) const noexcept { buffer->release(); }
};
using BufferRef = std::unique_ptr<AlignedBuffer, ReleaseBuffer>; /* owns one reference */

struct CallbackSlot {
    HarnessId  id{};
    HarnessMod owner{};
    bool       active{true};
    bool       isLease{false};
    uint32_t   inFlight{0};
    std::unordered_map<std::thread::id, uint32_t> leaseThreads{}; /* leases by acquiring thread */
};

class Hub {
public:
    static Hub& instance();

    /* Lifecycle & introspection */
    HarnessStatus open(char const* name, char const* version, HarnessMod* out);
    HarnessStatus close(HarnessMod mod);
    HarnessStatus remove(HarnessMod mod, HarnessId id);
    HarnessStatus log(HarnessMod mod, int32_t level, char const* text);
    HarnessStatus readMods(HarnessReadModFn read, void* user);
    HarnessStatus getModInfo(char const* nameOrNamespace, HarnessReadModFn read, void* user);
    HarnessStatus getStats(HarnessStats* out);
    HarnessStatus runOnMainThread(HarnessMod mod, HarnessTaskFn fn, void* user);
    int32_t       isMainThread() const;
    void          notifyShuttingDown();

    /* Events */
    HarnessStatus subscribe(HarnessMod mod, HarnessSubscribeDesc const* desc, HarnessId* out);
    HarnessStatus publish(HarnessMod mod, char const* event, void const* data, uint32_t size);
    HarnessStatus dispatchEvent(HarnessMod mod, HarnessDispatchReq const* req, HarnessDispatchResult* result);
    void          releaseDispatchResult(HarnessDispatchResult* result);
    HarnessStatus cancelEvent(HarnessEventCtx* ctx);
    HarnessStatus rewriteEvent(HarnessEventCtx* ctx, void const* data, uint32_t size);

    /* Resources */
    HarnessStatus setResource(HarnessMod mod, char const* name, char const* type, void const* data, uint64_t size);
    HarnessStatus clearResource(HarnessMod mod, char const* name);
    HarnessStatus provideResources(HarnessMod mod, char const* prefix, HarnessProvideFn fn, void* user, HarnessId* out);
    HarnessStatus replyResource(HarnessReply* reply, char const* type, void const* data, uint64_t size);
    HarnessStatus replyResourceVersioned(HarnessReply* reply, char const* type, void const* data, uint64_t size,
                                         uint64_t revision);
    HarnessStatus acquireResource(char const* name, HarnessResource* out);
    void          releaseResource(HarnessResource* resource);
    HarnessStatus readResources(char const* prefix, HarnessReadResourceFn read, void* user);
    uint64_t      resourceRevision(char const* name) const;

    /* Services */
    HarnessStatus addService(HarnessMod mod, char const* name, uint32_t version, void const* table, HarnessId* out);
    HarnessStatus getService(char const* name, uint32_t minVersion, void const** table, uint32_t* outVersion);
    HarnessStatus acquireService(char const* name, uint32_t minVersion, HarnessServiceLease* out);
    void          releaseService(HarnessServiceLease* lease);
    HarnessStatus readServices(char const* prefix, HarnessReadServiceFn read, void* user);

    /* HUD */
    HarnessStatus setHudLine(HarnessMod mod, HarnessHudLine const* line);
    HarnessStatus clearHudLine(HarnessMod mod, char const* name);
    HarnessStatus readHud(HarnessReadHudFn read, void* user);
    uint64_t      hudRevision() const noexcept;

    /* Keys */
    HarnessStatus addKey(HarnessMod mod, HarnessKey const* key, HarnessId* out);
    HarnessStatus updateKey(HarnessMod mod, char const* name, char const* keys);
    HarnessStatus bindKey(char const* name, char const* keys);
    HarnessStatus pressKey(char const* name);
    HarnessStatus readKeys(HarnessReadKeyFn read, void* user);
    HarnessStatus readKeyConflicts(char const* name, HarnessReadKeyFn read, void* user);

    /* Settings */
    HarnessStatus addSetting(HarnessMod mod, HarnessSetting const* setting, HarnessId* out);
    HarnessStatus setOnSave(HarnessMod mod, HarnessTaskFn fn, void* user);
    HarnessStatus notifySettingsSaved(char const* modNameOrNull);
    HarnessStatus getSetting(char const* name, HarnessValue* value);
    HarnessStatus setSetting(char const* name, HarnessValue const* value);
    HarnessStatus readSettings(char const* prefix, HarnessReadSettingFn read, void* user);

    /* For standalone tests */
    void resetForTests();

private:
    Hub() = default;

    struct ModEntry {
        HarnessMod                    id{};
        std::string                   name;
        std::string                   version;
        std::string                   nameSpace;
        std::shared_ptr<CallbackSlot> saveSlot;
        HarnessTaskFn                 onSave{};
        void*                         onSaveUser{};
        std::shared_ptr<CallbackSlot> taskSlot;
    };

    struct SubEntry {
        HarnessId                     id{};
        HarnessMod                    owner{};
        uint32_t                      flags{};
        int32_t                       priority{};
        std::string                   pattern;
        bool                          isPrefix{};
        std::string                   prefix;
        HarnessEventFn                callback{};
        void*                         user{};
        std::shared_ptr<CallbackSlot> slot;
    };

    struct ResourceEntry {
        HarnessMod     owner{};
        std::string    name;
        AlignedBuffer* blob{}; /* owned ref */
        uint64_t       revision{};
    };

    struct ProviderEntry {
        HarnessId                     id{};
        HarnessMod                    owner{};
        std::string                   prefix;
        HarnessProvideFn              fn{};
        void*                         user{};
        std::shared_ptr<CallbackSlot> slot;
    };

    struct ServiceEntry {
        HarnessId                     id{};
        HarnessMod                    owner{};
        std::string                   ownerName;
        std::string                   name;
        uint32_t                      version{};
        void const*                   table{};
        std::shared_ptr<CallbackSlot> leaseSlot;
    };

    struct HudEntry {
        HarnessMod  owner{};
        std::string name;
        std::string group;
        std::string text;
        uint32_t    color{};
        int32_t     order{};
    };

    /* "CONTROL" stands for either side: "plain" has no sides, the masks tell them. */
    struct Chord {
        std::string canonical;
        std::string plain;
        uint32_t    left{}, right{};
    };

    struct KeyEntry {
        HarnessId                     id{};
        HarnessMod                    owner{};
        std::string                   name;
        std::string                   label;
        std::string                   keys;
        Chord                         chord;
        uint64_t                      changes{}; /* counts updateKey() and bindKey() */
        uint32_t                      contexts{};
        void (*onPress)(void*){};
        int (*onBind)(void*, char const*){};
        void*                         user{};
        std::shared_ptr<CallbackSlot> slot;
    };

    struct SettingEntry {
        HarnessId                     id{};
        HarnessMod                    owner{};
        uint64_t                      regOrder{};
        uint32_t                      type{};
        uint32_t                      flags{};
        std::string                   name;
        std::string                   tab;
        std::string                   label;
        std::string                   tooltip;
        double                        min{};
        double                        max{};
        double                        step{};
        std::vector<char>             choicesRaw; /* double-NUL terminated */
        uint32_t                      choiceCount{};
        void (*get)(void*, HarnessValue*){};
        int (*set)(void*, HarnessValue const*){};
        void*                         user{};
        std::shared_ptr<CallbackSlot> slot;
    };

    /* Helpers */
    static bool        isValidModName(char const* name);
    static std::string makeNamespace(std::string_view modName);
    static bool        parseName(char const* fullName, std::string_view& ns, std::string_view& path);
    static bool        parseProviderPrefix(char const* prefix, std::string_view& ns);
    static bool        isValidPattern(char const* pattern, bool& isPrefix, std::string& prefixOut);
    static bool        matchesPattern(SubEntry const& sub, std::string_view eventName);
    static Chord       parseChord(std::string_view raw);
    static bool        keysClash(KeyEntry const& a, KeyEntry const& b);

    ModEntry* findModLocked(HarnessMod mod);
    void      publishSystemEvent(char const* eventName, std::string_view subjectName);
    bool      dispatchInternal( /* false: nested too deeply, nobody was called */
             std::string_view       senderName,
             std::string_view       eventName,
             uint32_t               flags,
             AlignedBuffer*         initialBuf,
             HarnessDispatchResult* outResult
         );

    /* False when only leases acquired by this thread are left. */
    bool drainSlots(std::vector<std::shared_ptr<CallbackSlot>>& slots);
    bool enterSlotLocked(std::shared_ptr<CallbackSlot> const& slot);
    void leaveSlot(std::shared_ptr<CallbackSlot> const& slot);

    mutable std::mutex      mMutex;
    std::condition_variable mDrainCv;
    uint64_t                mNextModId{1};
    uint64_t                mNextRegId{1};
    uint64_t                mNextSettingOrder{1};
    std::atomic<uint64_t>   mHudRevision{0};
    std::atomic<uint64_t>   mEventsDispatched{0};

    std::unordered_map<HarnessMod, std::unique_ptr<ModEntry>> mMods;
    std::vector<SubEntry>                                     mSubs;
    std::unordered_map<std::string, ResourceEntry>            mResources;
    std::unordered_map<std::string, uint64_t>                 mResourceRevisions;
    std::vector<ProviderEntry>                                mProviders;
    std::unordered_map<std::string, ServiceEntry>             mServices;
    std::unordered_map<std::string, HudEntry>                 mHudLines;
    std::unordered_map<std::string, KeyEntry>                 mKeys;
    std::unordered_map<std::string, SettingEntry>             mSettings;
};

} // namespace harness::core
