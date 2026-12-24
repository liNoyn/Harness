/* SPDX-License-Identifier: MIT */
#include "core/Hub.h"
#include "core/Host.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <new>

struct HarnessEventCtx {
    uint32_t                      flags{};
    bool                          cancelled{};
    bool                          modified{};
    bool                          valid{};
    harness::core::AlignedBuffer* currentBuf{};
};

struct HarnessReply {
    bool                          valid{};
    bool                          replied{};
    harness::core::AlignedBuffer* result{};
};

namespace harness::core {

namespace {

struct ServiceLeaseHandle {
    std::shared_ptr<CallbackSlot> slot;
    std::thread::id               thread; /* the one that acquired it */
};

/* Sizes of the structs in API version 1. These never change: when a struct
 * grows, older callers keep passing the old size, so read a newer field only
 * if structSize covers it. */
template <class T>
constexpr uint32_t kV1Size = 0;
template <> constexpr uint32_t kV1Size<HarnessStats>          = 56;
template <> constexpr uint32_t kV1Size<HarnessSubscribeDesc>  = 40;
template <> constexpr uint32_t kV1Size<HarnessDispatchReq>    = 32;
template <> constexpr uint32_t kV1Size<HarnessDispatchResult> = 32;
template <> constexpr uint32_t kV1Size<HarnessResource>       = 48;
template <> constexpr uint32_t kV1Size<HarnessServiceLease>   = 24;
template <> constexpr uint32_t kV1Size<HarnessHudLine>        = 40;
template <> constexpr uint32_t kV1Size<HarnessKey>            = 56;
template <> constexpr uint32_t kV1Size<HarnessValue>          = 40;
template <> constexpr uint32_t kV1Size<HarnessSetting>        = 104;

/* Larger structs come from a later header; the extra fields are ignored. */
template <class T>
bool hasV1Size(T const* s) {
    static_assert(kV1Size<T> != 0);
    return s->structSize >= kV1Size<T>;
}

thread_local std::vector<CallbackSlot const*> tActiveSlots;

/* Callbacks that cause their own event again would overflow the stack. */
constexpr uint32_t    kMaxEventDepth = 16;
thread_local uint32_t tEventDepth    = 0;
thread_local bool     tDepthReported = false;

struct EventDepth {
    EventDepth() { ++tEventDepth; }
    ~EventDepth() {
        if (--tEventDepth == 0) tDepthReported = false;
    }
};

uint32_t countCurrentThreadInFlight(CallbackSlot const* slot) {
    uint32_t count = 0;
    for (auto const* active : tActiveSlots) {
        if (active == slot) ++count;
    }
    return count;
}

template <typename Fn>
bool safeInvoke(char const* where, Fn&& fn) {
    try {
        fn();
        return true;
    } catch (std::exception const& ex) {
        std::string msg = std::string("[Harness] Exception in ") + where + ": " + ex.what();
        hostLog(HARNESS_LOG_ERROR, msg);
        return false;
    } catch (...) {
        std::string msg = std::string("[Harness] Unknown exception in ") + where;
        hostLog(HARNESS_LOG_ERROR, msg);
        return false;
    }
}

bool isNsChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
}

bool isPathChar(char c) {
    return isNsChar(c) || c == '/';
}

std::string trimWhitespace(char const* str) {
    if (!str) return {};
    std::string out(str);
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.front()))) out.erase(out.begin());
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back()))) out.pop_back();
    return out;
}

std::string normalizeKeyToken(std::string_view token) {
    std::string up;
    up.reserve(token.size());
    for (unsigned char ch : token) {
        if (!std::isspace(ch)) {
            up.push_back(static_cast<char>(std::toupper(ch)));
        }
    }
    if (up == "CTRL") return "CONTROL";
    if (up == "LCTRL" || up == "LCONTROL") return "LEFT_CONTROL";
    if (up == "RCTRL" || up == "RCONTROL") return "RIGHT_CONTROL";
    if (up == "LSHIFT") return "LEFT_SHIFT";
    if (up == "RSHIFT") return "RIGHT_SHIFT";
    if (up == "LALT") return "LEFT_ALT";
    if (up == "RALT") return "RIGHT_ALT";
    if (up == "ESC") return "ESCAPE";
    if (up == "DEL") return "DELETE";
    if (up == "RET" || up == "RETURN") return "ENTER";
    if (up == "SPACEBAR") return "SPACE";
    return up;
}

bool parseChoices(char const* choices, std::vector<char>& rawOut, uint32_t& countOut) {
    rawOut.clear();
    countOut = 0;
    if (!choices || choices[0] == '\0') return false;
    char const* p = choices;
    while (*p != '\0') {
        size_t len = std::strlen(p);
        rawOut.insert(rawOut.end(), p, p + len + 1);
        ++countOut;
        p += len + 1;
    }
    rawOut.push_back('\0');
    return countOut > 0;
}

} // namespace

/* ---- AlignedBuffer ------------------------------------------------------ */

AlignedBuffer* AlignedBuffer::create(void const* src, uint64_t len, std::string_view mimeType, uint64_t rev) {
    std::unique_ptr<AlignedBuffer> buf(new AlignedBuffer()); /* the copy may not fit in memory */
    buf->size     = len;
    buf->type     = std::string(mimeType);
    buf->revision = rev;
    if (len > 0) {
        buf->data = ::operator new(static_cast<size_t>(len), std::align_val_t{16});
        if (src) {
            std::memcpy(buf->data, src, static_cast<size_t>(len));
        } else {
            std::memset(buf->data, 0, static_cast<size_t>(len));
        }
    }
    return buf.release();
}

AlignedBuffer::~AlignedBuffer() {
    if (data) {
        ::operator delete(data, std::align_val_t{16});
        data = nullptr;
    }
}

void AlignedBuffer::addRef() noexcept {
    refs.fetch_add(1, std::memory_order_relaxed);
}

void AlignedBuffer::release() noexcept {
    if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        delete this;
    }
}

/* ---- Hub static helpers ------------------------------------------------- */

Hub& Hub::instance() {
    static auto* hub = new Hub; /* never destroyed: mods may still call while the process exits */
    return *hub;
}

bool Hub::isValidModName(char const* name) {
    if (!name || name[0] == '\0') return false;
    for (char const* p = name; *p; ++p) {
        if (!std::isspace(static_cast<unsigned char>(*p))) return true;
    }
    return false;
}

std::string Hub::makeNamespace(std::string_view modName) {
    std::string ns;
    ns.reserve(modName.size());
    for (unsigned char ch : modName) {
        char c = static_cast<char>(std::tolower(ch));
        ns.push_back(isNsChar(c) ? c : '_');
    }
    return ns;
}

bool Hub::parseName(char const* fullName, std::string_view& ns, std::string_view& path) {
    if (!fullName || fullName[0] == '\0') return false;
    std::string_view sv(fullName);
    auto             colon = sv.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= sv.size()) return false;
    ns   = sv.substr(0, colon);
    path = sv.substr(colon + 1);
    for (char c : ns) {
        if (!isNsChar(c)) return false;
    }
    for (char c : path) {
        if (!isPathChar(c)) return false;
    }
    return true;
}

bool Hub::parseProviderPrefix(char const* prefix, std::string_view& ns) {
    if (!prefix || prefix[0] == '\0') return false;
    std::string_view sv(prefix);
    auto             colon = sv.find(':');
    if (colon == std::string_view::npos || colon == 0) return false;
    ns = sv.substr(0, colon);
    for (char c : ns) {
        if (!isNsChar(c)) return false;
    }
    std::string_view rest = sv.substr(colon + 1);
    for (char c : rest) {
        if (!isPathChar(c)) return false;
    }
    return true;
}

bool Hub::isValidPattern(char const* pattern, bool& isPrefix, std::string& prefixOut) {
    if (!pattern || pattern[0] == '\0') return false;
    std::string_view sv(pattern);
    if (sv == "*") {
        isPrefix = true;
        prefixOut.clear();
        return true;
    }
    if (sv.back() == '*') {
        isPrefix  = true;
        prefixOut = std::string(sv.substr(0, sv.size() - 1));
        if (prefixOut.empty()) return true;
        auto colon = prefixOut.find(':');
        if (colon == std::string::npos) {
            for (char c : prefixOut) {
                if (!isNsChar(c)) return false;
            }
            return true;
        }
        if (colon == 0) return false;
        std::string_view ns   = std::string_view(prefixOut).substr(0, colon);
        std::string_view rest = std::string_view(prefixOut).substr(colon + 1);
        for (char c : ns) {
            if (!isNsChar(c)) return false;
        }
        for (char c : rest) {
            if (!isPathChar(c)) return false;
        }
        return true;
    }
    isPrefix = false;
    std::string_view ns, path;
    if (!parseName(pattern, ns, path)) return false;
    prefixOut = std::string(sv);
    return true;
}

bool Hub::matchesPattern(SubEntry const& sub, std::string_view eventName) {
    if (sub.isPrefix) {
        return eventName.starts_with(sub.prefix);
    }
    return eventName == sub.pattern;
}

Hub::Chord Hub::parseChord(std::string_view raw) {
    static constexpr std::string_view kModifiers[] = {"CONTROL", "SHIFT", "ALT", "SUPER"};

    std::vector<std::string> tokens;
    size_t                   start = 0;
    while (start <= raw.size()) {
        size_t      pos = std::min(raw.find_first_of(",+", start), raw.size());
        std::string tok = normalizeKeyToken(raw.substr(start, pos - start));
        if (!tok.empty()) tokens.push_back(std::move(tok));
        start = pos + 1;
    }
    auto join = [&]() {
        std::sort(tokens.begin(), tokens.end());
        tokens.erase(std::unique(tokens.begin(), tokens.end()), tokens.end());
        std::string out;
        for (auto const& token : tokens) {
            if (!out.empty()) out.push_back('+');
            out += token;
        }
        return out;
    };

    Chord chord;
    chord.canonical = join();
    for (auto& token : tokens) {
        for (uint32_t i = 0; i < std::size(kModifiers); ++i) {
            if (token == "LEFT_" + std::string(kModifiers[i])) chord.left |= 1u << i, token = kModifiers[i];
            else if (token == "RIGHT_" + std::string(kModifiers[i])) chord.right |= 1u << i, token = kModifiers[i];
        }
    }
    chord.plain = join();
    return chord;
}

bool Hub::keysClash(KeyEntry const& a, KeyEntry const& b) {
    constexpr uint32_t kEverywhere = HARNESS_KEY_IN_GAME | HARNESS_KEY_IN_SCREEN;
    if (a.owner == b.owner || a.chord.plain.empty() || a.chord.plain != b.chord.plain) return false;
    if (((a.contexts ? a.contexts : kEverywhere) & (b.contexts ? b.contexts : kEverywhere)) == 0) return false;
    /* The same keys, unless one wants the left and the other the right side. */
    return a.chord.canonical == b.chord.canonical ||
           ((a.chord.left & b.chord.right) == 0 && (a.chord.right & b.chord.left) == 0);
}

Hub::ModEntry* Hub::findModLocked(HarnessMod mod) {
    auto it = mMods.find(mod);
    return it == mMods.end() ? nullptr : it->second.get();
}

bool Hub::enterSlotLocked(std::shared_ptr<CallbackSlot> const& slot) {
    if (!slot || !slot->active) return false;
    ++slot->inFlight;
    tActiveSlots.push_back(slot.get());
    return true;
}

void Hub::leaveSlot(std::shared_ptr<CallbackSlot> const& slot) {
    if (!tActiveSlots.empty() && tActiveSlots.back() == slot.get()) {
        tActiveSlots.pop_back();
    } else {
        auto it = std::find(tActiveSlots.rbegin(), tActiveSlots.rend(), slot.get());
        if (it != tActiveSlots.rend()) {
            tActiveSlots.erase(std::next(it).base());
        }
    }
    std::lock_guard lock(mMutex);
    --slot->inFlight;
    /* Not only at zero: a waiting thread may have calls of its own in flight. */
    if (!slot->active) mDrainCv.notify_all();
}

bool Hub::drainSlots(std::vector<std::shared_ptr<CallbackSlot>>& slots) {
    if (slots.empty()) return true;
    /* Waiting for what this thread itself holds would never end. */
    auto ownCount = [](CallbackSlot const& slot) -> uint32_t {
        if (!slot.isLease) return countCurrentThreadInFlight(&slot);
        auto it = slot.leaseThreads.find(std::this_thread::get_id());
        return it == slot.leaseThreads.end() ? 0 : it->second;
    };
    std::unique_lock lock(mMutex);
    mDrainCv.wait(lock, [&]() {
        return std::all_of(slots.begin(), slots.end(), [&](auto const& slot) {
            return !slot || slot->inFlight <= ownCount(*slot);
        });
    });
    return std::none_of(slots.begin(), slots.end(), [](auto const& slot) {
        return slot && slot->isLease && slot->inFlight > 0;
    });
}

/* ---- Lifecycle & introspection ------------------------------------------ */

HarnessStatus Hub::open(char const* name, char const* version, HarnessMod* out) {
    if (out) *out = 0;
    if (!isValidModName(name) || !version || !out) return HARNESS_E_ARGUMENT;
    std::string ns = makeNamespace(name);
    if (ns.empty() || ns == "harness") return HARNESS_E_ARGUMENT;

    std::string modName(name);
    HarnessMod  newId = 0;

    {
        std::lock_guard lock(mMutex);
        for (auto const& [id, entry] : mMods) {
            if (entry->nameSpace == ns || entry->name == modName) {
                return HARNESS_E_EXISTS;
            }
        }
        newId            = mNextModId++;
        auto entry       = std::make_unique<ModEntry>();
        entry->id        = newId;
        entry->name      = modName;
        entry->version   = version;
        entry->nameSpace = ns;
        entry->taskSlot  = std::make_shared<CallbackSlot>(CallbackSlot{0, newId, true, false, 0});
        mMods.emplace(newId, std::move(entry));
    }

    *out = newId;
    publishSystemEvent(HARNESS_EVENT_MOD_OPENED, modName);
    return HARNESS_OK;
}

HarnessStatus Hub::close(HarnessMod mod) {
    std::string                                modName;
    std::vector<std::shared_ptr<CallbackSlot>> toDrain;
    std::vector<std::shared_ptr<CallbackSlot>> serviceLeasesToDrain;
    std::vector<std::string>                   removedServices;
    std::vector<std::string>                   removedResources;
    std::vector<std::string>                   removedHud;
    std::vector<std::string>                   removedKeys;
    std::vector<std::string>                   removedSettings;

    std::vector<AlignedBuffer*>                blobsToRelease;

    {
        std::lock_guard lock(mMutex);
        auto            it = mMods.find(mod);
        if (it == mMods.end()) return HARNESS_E_MOD;

        modName = it->second->name;
        if (it->second->saveSlot) {
            it->second->saveSlot->active = false;
            toDrain.push_back(it->second->saveSlot);
        }
        if (it->second->taskSlot) {
            it->second->taskSlot->active = false;
            toDrain.push_back(it->second->taskSlot);
        }
        mMods.erase(it);

        /* Subscriptions */
        std::erase_if(mSubs, [&](SubEntry& s) {
            if (s.owner == mod) {
                s.slot->active = false;
                toDrain.push_back(s.slot);
                return true;
            }
            return false;
        });

        /* Providers */
        std::erase_if(mProviders, [&](ProviderEntry& p) {
            if (p.owner == mod) {
                p.slot->active = false;
                toDrain.push_back(p.slot);
                return true;
            }
            return false;
        });

        /* Resources */
        for (auto rit = mResources.begin(); rit != mResources.end();) {
            if (rit->second.owner == mod) {
                removedResources.push_back(rit->first);
                if (rit->second.blob) blobsToRelease.push_back(rit->second.blob);
                rit = mResources.erase(rit);
            } else {
                ++rit;
            }
        }

        /* Services */
        for (auto sit = mServices.begin(); sit != mServices.end();) {
            if (sit->second.owner == mod) {
                removedServices.push_back(sit->first);
                if (sit->second.leaseSlot) {
                    sit->second.leaseSlot->active = false;
                    serviceLeasesToDrain.push_back(sit->second.leaseSlot);
                }
                sit = mServices.erase(sit);
            } else {
                ++sit;
            }
        }

        /* HUD */
        for (auto hit = mHudLines.begin(); hit != mHudLines.end();) {
            if (hit->second.owner == mod) {
                removedHud.push_back(hit->first);
                hit = mHudLines.erase(hit);
            } else {
                ++hit;
            }
        }
        if (!removedHud.empty()) {
            mHudRevision.fetch_add(1, std::memory_order_acq_rel);
        }

        /* Keys */
        for (auto kit = mKeys.begin(); kit != mKeys.end();) {
            if (kit->second.owner == mod) {
                removedKeys.push_back(kit->first);
                kit->second.slot->active = false;
                toDrain.push_back(kit->second.slot);
                kit = mKeys.erase(kit);
            } else {
                ++kit;
            }
        }

        /* Settings */
        for (auto sit = mSettings.begin(); sit != mSettings.end();) {
            if (sit->second.owner == mod) {
                removedSettings.push_back(sit->first);
                sit->second.slot->active = false;
                toDrain.push_back(sit->second.slot);
                sit = mSettings.erase(sit);
            } else {
                ++sit;
            }
        }
    }

    for (auto* blob : blobsToRelease) blob->release();

    /* 1. Wait for this mod's own in-flight callbacks to finish */
    drainSlots(toDrain);

    /* 2. Notify peers synchronously so cached service pointers & UIs drop references */
    for (auto const& name : removedServices) publishSystemEvent(HARNESS_EVENT_SERVICE_REMOVED, name);
    /* 3. Wait for any active cross-thread service leases to be released before unload */
    bool const leasesReturned = drainSlots(serviceLeasesToDrain);

    for (auto const& name : removedResources) publishSystemEvent(HARNESS_EVENT_RESOURCE_REMOVED, name);
    for (auto const& name : removedHud) publishSystemEvent(HARNESS_EVENT_HUD_CHANGED, name);
    for (auto const& name : removedKeys) publishSystemEvent(HARNESS_EVENT_KEY_REMOVED, name);
    for (auto const& name : removedSettings) publishSystemEvent(HARNESS_EVENT_SETTING_REMOVED, name);
    publishSystemEvent(HARNESS_EVENT_MOD_CLOSED, modName);

    return leasesReturned ? HARNESS_OK : HARNESS_E_BUSY;
}

HarnessStatus Hub::remove(HarnessMod mod, HarnessId id) {
    if (id == 0) return HARNESS_E_ARGUMENT;
    std::vector<std::shared_ptr<CallbackSlot>> toDrain;
    std::vector<std::shared_ptr<CallbackSlot>> leaseToDrain;
    std::string                                removedService;
    std::string                                removedKey;
    std::string                                removedSetting;

    {
        std::lock_guard lock(mMutex);
        if (!findModLocked(mod)) return HARNESS_E_MOD;

        for (auto it = mSubs.begin(); it != mSubs.end(); ++it) {
            if (it->id == id) {
                if (it->owner != mod) return HARNESS_E_OWNER;
                it->slot->active = false;
                toDrain.push_back(it->slot);
                mSubs.erase(it);
                goto done_locked;
            }
        }

        for (auto it = mProviders.begin(); it != mProviders.end(); ++it) {
            if (it->id == id) {
                if (it->owner != mod) return HARNESS_E_OWNER;
                it->slot->active = false;
                toDrain.push_back(it->slot);
                mProviders.erase(it);
                goto done_locked;
            }
        }

        for (auto it = mServices.begin(); it != mServices.end(); ++it) {
            if (it->second.id == id) {
                if (it->second.owner != mod) return HARNESS_E_OWNER;
                removedService = it->first;
                if (it->second.leaseSlot) {
                    it->second.leaseSlot->active = false;
                    leaseToDrain.push_back(it->second.leaseSlot);
                }
                mServices.erase(it);
                goto done_locked;
            }
        }

        for (auto it = mKeys.begin(); it != mKeys.end(); ++it) {
            if (it->second.id == id) {
                if (it->second.owner != mod) return HARNESS_E_OWNER;
                removedKey              = it->first;
                it->second.slot->active = false;
                toDrain.push_back(it->second.slot);
                mKeys.erase(it);
                goto done_locked;
            }
        }

        for (auto it = mSettings.begin(); it != mSettings.end(); ++it) {
            if (it->second.id == id) {
                if (it->second.owner != mod) return HARNESS_E_OWNER;
                removedSetting          = it->first;
                it->second.slot->active = false;
                toDrain.push_back(it->second.slot);
                mSettings.erase(it);
                goto done_locked;
            }
        }

        return HARNESS_E_NOT_FOUND;
    }

done_locked:
    drainSlots(toDrain);
    bool leasesReturned = true;
    if (!removedService.empty()) {
        publishSystemEvent(HARNESS_EVENT_SERVICE_REMOVED, removedService);
        leasesReturned = drainSlots(leaseToDrain);
    }
    if (!removedKey.empty()) publishSystemEvent(HARNESS_EVENT_KEY_REMOVED, removedKey);
    if (!removedSetting.empty()) publishSystemEvent(HARNESS_EVENT_SETTING_REMOVED, removedSetting);
    return leasesReturned ? HARNESS_OK : HARNESS_E_BUSY;
}

HarnessStatus Hub::log(HarnessMod mod, int32_t level, char const* text) {
    if (!text) return HARNESS_E_ARGUMENT;
    std::string prefix;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        prefix = "[" + m->name + "] ";
    }
    hostLog(level, prefix + text);
    return HARNESS_OK;
}

HarnessStatus Hub::readMods(HarnessReadModFn read, void* user) {
    if (!read) return HARNESS_E_ARGUMENT;
    struct Snapshot {
        std::string name;
        std::string version;
        std::string nameSpace;
    };
    std::vector<Snapshot> snap;
    {
        std::lock_guard lock(mMutex);
        snap.reserve(mMods.size());
        for (auto const& [id, m] : mMods) {
            snap.push_back({m->name, m->version, m->nameSpace});
        }
    }
    std::sort(snap.begin(), snap.end(), [](Snapshot const& a, Snapshot const& b) { return a.name < b.name; });
    for (auto const& item : snap) {
        HarnessModInfo info{};
        info.structSize = sizeof(info);
        info.name       = item.name.c_str();
        info.version    = item.version.c_str();
        info.nameSpace  = item.nameSpace.c_str();
        safeInvoke("readMods", [&]() { read(user, &info); });
    }
    return HARNESS_OK;
}

HarnessStatus Hub::getModInfo(char const* nameOrNamespace, HarnessReadModFn read, void* user) {
    if (!nameOrNamespace || nameOrNamespace[0] == '\0' || !read) return HARNESS_E_ARGUMENT;
    std::string_view key(nameOrNamespace);
    std::string      name, version, ns;
    bool             found = false;
    {
        std::lock_guard lock(mMutex);
        for (auto const& [id, m] : mMods) {
            if (m->name == key || m->nameSpace == key) {
                name    = m->name;
                version = m->version;
                ns      = m->nameSpace;
                found   = true;
                break;
            }
        }
    }
    if (!found) return HARNESS_E_NOT_FOUND;
    HarnessModInfo info{};
    info.structSize = sizeof(info);
    info.name       = name.c_str();
    info.version    = version.c_str();
    info.nameSpace  = ns.c_str();
    safeInvoke("getModInfo", [&]() { read(user, &info); });
    return HARNESS_OK;
}

HarnessStatus Hub::getStats(HarnessStats* out) {
    if (!out || !hasV1Size(out)) return HARNESS_E_ARGUMENT;
    std::lock_guard lock(mMutex);
    out->modCount          = static_cast<uint32_t>(mMods.size());
    out->subscriptionCount = static_cast<uint32_t>(mSubs.size());
    out->resourceCount     = static_cast<uint32_t>(mResources.size());
    out->providerCount     = static_cast<uint32_t>(mProviders.size());
    out->serviceCount      = static_cast<uint32_t>(mServices.size());
    out->hudLineCount      = static_cast<uint32_t>(mHudLines.size());
    out->keyCount          = static_cast<uint32_t>(mKeys.size());
    out->settingCount      = static_cast<uint32_t>(mSettings.size());
    out->reserved          = 0;
    out->eventsDispatched  = mEventsDispatched.load(std::memory_order_relaxed);
    out->hudRevision       = mHudRevision.load(std::memory_order_acquire);
    return HARNESS_OK;
}

HarnessStatus Hub::runOnMainThread(HarnessMod mod, HarnessTaskFn fn, void* user) {
    if (!fn) return HARNESS_E_ARGUMENT;
    std::shared_ptr<CallbackSlot> slot;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        slot = m->taskSlot;
    }

    bool posted = hostPostMainThread([this, slot, fn, user]() {
        {
            std::lock_guard lock(mMutex);
            if (!enterSlotLocked(slot)) return;
        }
        safeInvoke("runOnMainThread", [&]() { fn(user); });
        leaveSlot(slot);
    });
    return posted ? HARNESS_OK : HARNESS_E_FULL;
}

int32_t Hub::isMainThread() const {
    return hostIsMainThread() ? 1 : 0;
}

void Hub::notifyShuttingDown() {
    dispatchInternal("Harness", HARNESS_EVENT_HUB_SHUTTING_DOWN, 0, nullptr, nullptr);
}

/* ---- Event bus ---------------------------------------------------------- */

HarnessStatus Hub::subscribe(HarnessMod mod, HarnessSubscribeDesc const* desc, HarnessId* out) {
    if (out) *out = 0;
    if (!desc || !hasV1Size(desc) || !desc->callback) return HARNESS_E_ARGUMENT;
    constexpr uint32_t kValidSubFlags = HARNESS_SUB_ON_MAIN_THREAD | HARNESS_SUB_RECEIVE_CANCELLED;
    if ((desc->flags & ~kValidSubFlags) != 0) return HARNESS_E_ARGUMENT;

    bool        isPrefix = false;
    std::string prefix;
    if (!isValidPattern(desc->pattern, isPrefix, prefix)) return HARNESS_E_ARGUMENT;

    HarnessId id = 0;
    {
        std::lock_guard lock(mMutex);
        if (!findModLocked(mod)) return HARNESS_E_MOD;
        id = mNextRegId++;
        SubEntry sub{};
        sub.id       = id;
        sub.owner    = mod;
        sub.flags    = desc->flags;
        sub.priority = desc->priority;
        sub.pattern  = desc->pattern;
        sub.isPrefix = isPrefix;
        sub.prefix   = std::move(prefix);
        sub.callback = desc->callback;
        sub.user     = desc->user;
        sub.slot     = std::make_shared<CallbackSlot>(CallbackSlot{id, mod, true, false, 0});
        mSubs.push_back(std::move(sub));
    }
    if (out) *out = id;
    return HARNESS_OK;
}

void Hub::publishSystemEvent(char const* eventName, std::string_view subjectName) {
    {
        std::lock_guard lock(mMutex);
        bool            any = false;
        for (auto const& sub : mSubs) {
            if (sub.slot->active && matchesPattern(sub, eventName)) {
                any = true;
                break;
            }
        }
        if (!any) {
            mEventsDispatched.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
    std::string payload(subjectName);
    auto*       buf = AlignedBuffer::create(payload.c_str(), payload.size() + 1);
    dispatchInternal("Harness", eventName, 0, buf, nullptr);
    buf->release();
}

bool Hub::dispatchInternal(
    std::string_view       senderName,
    std::string_view       eventName,
    uint32_t               flags,
    AlignedBuffer*         initialBuf,
    HarnessDispatchResult* outResult
) {
    if (tEventDepth >= kMaxEventDepth) {
        if (!tDepthReported) {
            tDepthReported = true;
            hostLog(
                HARNESS_LOG_ERROR,
                "[Harness] Dropped event '" + std::string(eventName) + "' from " + std::string(senderName) +
                    ": event callbacks keep causing each other"
            );
        }
        return false;
    }
    EventDepth depth;
    mEventsDispatched.fetch_add(1, std::memory_order_relaxed);

    struct Target {
        HarnessId                     id{};
        int32_t                       priority{};
        uint32_t                      flags{};
        HarnessEventFn                callback{};
        void*                         user{};
        std::shared_ptr<CallbackSlot> slot;
    };

    std::vector<Target> syncTargets;
    std::vector<Target> asyncTargets;

    {
        std::lock_guard lock(mMutex);
        for (auto const& sub : mSubs) {
            if (!sub.slot->active) continue;
            if (!matchesPattern(sub, eventName)) continue;
            Target t{sub.id, sub.priority, sub.flags, sub.callback, sub.user, sub.slot};
            if (sub.flags & HARNESS_SUB_ON_MAIN_THREAD) {
                asyncTargets.push_back(std::move(t));
            } else {
                syncTargets.push_back(std::move(t));
            }
        }
    }

    if (syncTargets.empty() && asyncTargets.empty()) {
        if (outResult) {
            outResult->cancelled = 0;
            outResult->modified  = 0;
            outResult->size      = 0;
            outResult->data      = nullptr;
            outResult->handle    = nullptr;
        }
        return true;
    }

    auto orderCmp = [](Target const& a, Target const& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return a.id < b.id;
    };
    std::sort(syncTargets.begin(), syncTargets.end(), orderCmp);
    std::sort(asyncTargets.begin(), asyncTargets.end(), orderCmp);

    HarnessEventCtx ctx{};
    ctx.flags      = flags;
    ctx.cancelled  = false;
    ctx.modified   = false;
    ctx.valid      = false;
    ctx.currentBuf = initialBuf;
    if (ctx.currentBuf) ctx.currentBuf->addRef();

    std::string senderStr(senderName);
    std::string eventStr(eventName);

    /* 1. Synchronous subscribers (hooks) in priority order */
    for (auto const& t : syncTargets) {
        if (ctx.cancelled && !(t.flags & HARNESS_SUB_RECEIVE_CANCELLED)) continue;

        {
            std::lock_guard lock(mMutex);
            if (!enterSlotLocked(t.slot)) continue;
        }

        /* The callback may rewrite the event and still read what it was given. */
        if (ctx.currentBuf) ctx.currentBuf->addRef();
        BufferRef given(ctx.currentBuf);

        HarnessEvent ev{};
        ev.structSize = sizeof(ev);
        ev.flags      = flags;
        ev.name       = eventStr.c_str();
        ev.sender     = senderStr.c_str();
        ev.data       = ctx.currentBuf ? ctx.currentBuf->data : nullptr;
        ev.size       = ctx.currentBuf ? static_cast<uint32_t>(ctx.currentBuf->size) : 0;
        ev.cancelled  = ctx.cancelled ? 1 : 0;

        ctx.valid = true;
        safeInvoke("eventCallback", [&]() { t.callback(t.user, &ev, &ctx); });
        ctx.valid = false;

        leaveSlot(t.slot);
    }

    /* 2. Asynchronous main-thread subscribers receive the final state */
    for (auto const& t : asyncTargets) {
        if (ctx.cancelled && !(t.flags & HARNESS_SUB_RECEIVE_CANCELLED)) continue;
        if (ctx.currentBuf) ctx.currentBuf->addRef();
        std::shared_ptr<AlignedBuffer> asyncBuf(ctx.currentBuf, [](AlignedBuffer* b) { if (b) b->release(); });
        bool finalCancelled = ctx.cancelled;

        bool posted = hostPostMainThread(
            [this, slot = t.slot, cb = t.callback, user = t.user, eventStr, senderStr, flags, finalCancelled, asyncBuf]() {
                bool entered = false;
                {
                    std::lock_guard lock(mMutex);
                    entered = enterSlotLocked(slot);
                }
                if (entered) {
                    HarnessEvent ev{};
                    ev.structSize = sizeof(ev);
                    ev.flags      = flags;
                    ev.name       = eventStr.c_str();
                    ev.sender     = senderStr.c_str();
                    ev.data       = asyncBuf ? asyncBuf->data : nullptr;
                    ev.size       = asyncBuf ? static_cast<uint32_t>(asyncBuf->size) : 0;
                    ev.cancelled  = finalCancelled ? 1 : 0;

                    safeInvoke("eventCallback(mainThread)", [&]() { cb(user, &ev, nullptr); });
                    leaveSlot(slot);
                }
            }
        );
        if (!posted) {
            hostLog(
                HARNESS_LOG_WARN,
                "[Harness] Dropped main-thread event '" + eventStr + "' (main-thread queue full or host unavailable)"
            );
        }
    }

    /* 3. Fill optional dispatch result */
    if (outResult) {
        outResult->cancelled = ctx.cancelled ? 1 : 0;
        outResult->modified  = ctx.modified ? 1 : 0;
        if (ctx.modified && ctx.currentBuf) {
            ctx.currentBuf->addRef();
            outResult->data   = ctx.currentBuf->data;
            outResult->size   = static_cast<uint32_t>(ctx.currentBuf->size);
            outResult->handle = ctx.currentBuf;
        } else {
            outResult->data   = nullptr;
            outResult->size   = 0;
            outResult->handle = nullptr;
        }
    }

    if (ctx.currentBuf) ctx.currentBuf->release();
    return true;
}

HarnessStatus Hub::publish(HarnessMod mod, char const* event, void const* data, uint32_t size) {
    if (!event || (size > 0 && !data)) return HARNESS_E_ARGUMENT;
    std::string_view ns, path;
    if (!parseName(event, ns, path)) return HARNESS_E_ARGUMENT;

    std::string senderName;
    bool        anyMatch = false;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;
        senderName = m->name;
        for (auto const& sub : mSubs) {
            if (sub.slot->active && matchesPattern(sub, event)) {
                anyMatch = true;
                break;
            }
        }
    }

    if (!anyMatch) {
        mEventsDispatched.fetch_add(1, std::memory_order_relaxed);
        return HARNESS_OK;
    }

    AlignedBuffer* buf = size > 0 ? AlignedBuffer::create(data, size) : nullptr;
    bool const sent = dispatchInternal(senderName, event, 0, buf, nullptr);
    if (buf) buf->release();
    return sent ? HARNESS_OK : HARNESS_E_FULL;
}

HarnessStatus Hub::dispatchEvent(HarnessMod mod, HarnessDispatchReq const* req, HarnessDispatchResult* result) {
    if (result) {
        if (!hasV1Size(result)) return HARNESS_E_ARGUMENT;
        result->cancelled = 0;
        result->modified  = 0;
        result->size      = 0;
        result->data      = nullptr;
        result->handle    = nullptr;
    }
    if (!req || !hasV1Size(req) || !req->name || (req->size > 0 && !req->data)) {
        return HARNESS_E_ARGUMENT;
    }
    constexpr uint32_t kValidEventFlags = HARNESS_EVENT_CANCELLABLE | HARNESS_EVENT_MUTABLE;
    if ((req->flags & ~kValidEventFlags) != 0) return HARNESS_E_ARGUMENT;

    std::string_view ns, path;
    if (!parseName(req->name, ns, path)) return HARNESS_E_ARGUMENT;

    std::string senderName;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;
        senderName = m->name;
    }

    AlignedBuffer*        buf = req->size > 0 ? AlignedBuffer::create(req->data, req->size) : nullptr;
    HarnessDispatchResult localRes{};
    localRes.structSize = sizeof(localRes);
    bool const sent = dispatchInternal(senderName, req->name, req->flags, buf, result ? result : &localRes);
    if (buf) buf->release();
    if (!sent) return HARNESS_E_FULL;

    bool cancelled = result ? (result->cancelled != 0) : (localRes.cancelled != 0);
    if (!result && localRes.handle) {
        releaseDispatchResult(&localRes);
    }
    return cancelled ? HARNESS_E_CANCELLED : HARNESS_OK;
}

void Hub::releaseDispatchResult(HarnessDispatchResult* result) {
    if (!result || !result->handle) return;
    auto* buf = static_cast<AlignedBuffer*>(result->handle);
    buf->release();
    result->handle = nullptr;
    result->data   = nullptr;
    result->size   = 0;
}

HarnessStatus Hub::cancelEvent(HarnessEventCtx* ctx) {
    if (!ctx || !ctx->valid) return HARNESS_E_ARGUMENT;
    if (!(ctx->flags & HARNESS_EVENT_CANCELLABLE)) return HARNESS_E_REJECTED;
    ctx->cancelled = true;
    return HARNESS_OK;
}

HarnessStatus Hub::rewriteEvent(HarnessEventCtx* ctx, void const* data, uint32_t size) {
    if (!ctx || !ctx->valid || (size > 0 && !data)) return HARNESS_E_ARGUMENT;
    if (!(ctx->flags & HARNESS_EVENT_MUTABLE)) return HARNESS_E_REJECTED;

    AlignedBuffer* next = AlignedBuffer::create(data, size);
    if (ctx->currentBuf) ctx->currentBuf->release();
    ctx->currentBuf = next;
    ctx->modified   = true;
    return HARNESS_OK;
}

/* ---- Shared resources --------------------------------------------------- */

HarnessStatus Hub::setResource(HarnessMod mod, char const* name, char const* type, void const* data, uint64_t size) {
    if (!name || !type || (size > 0 && !data)) return HARNESS_E_ARGUMENT;
    std::string_view ns, path;
    if (!parseName(name, ns, path)) return HARNESS_E_ARGUMENT;

    /* Fast pre-check before allocating/copying potentially large payloads outside mMutex. */
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;
        auto it = mResources.find(name);
        if (it != mResources.end() && it->second.owner != 0 && it->second.owner != mod) return HARNESS_E_OWNER;
    }

    AlignedBuffer* blob    = AlignedBuffer::create(data, size, type, 0);
    AlignedBuffer* oldBlob = nullptr;

    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) {
            blob->release();
            return HARNESS_E_MOD;
        }
        if (m->nameSpace != ns) {
            blob->release();
            return HARNESS_E_OWNER;
        }
        auto& entry = mResources[name];
        if (entry.owner != 0 && entry.owner != mod) {
            blob->release();
            return HARNESS_E_OWNER;
        }
        uint64_t nextRev = ++mResourceRevisions[name];
        blob->revision   = nextRev;
        oldBlob          = entry.blob;
        entry.owner      = mod;
        entry.name       = name;
        entry.blob       = blob;
        entry.revision   = nextRev;
    }

    if (oldBlob) oldBlob->release();
    publishSystemEvent(HARNESS_EVENT_RESOURCE_CHANGED, name);
    return HARNESS_OK;
}

HarnessStatus Hub::clearResource(HarnessMod mod, char const* name) {
    if (!name) return HARNESS_E_ARGUMENT;
    std::string_view ns, path;
    if (!parseName(name, ns, path)) return HARNESS_E_ARGUMENT;

    AlignedBuffer* oldBlob = nullptr;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;

        auto it = mResources.find(name);
        if (it == mResources.end()) return HARNESS_E_NOT_FOUND;
        if (it->second.owner != mod) return HARNESS_E_OWNER;
        oldBlob = it->second.blob;
        mResources.erase(it);
    }

    if (oldBlob) oldBlob->release();
    publishSystemEvent(HARNESS_EVENT_RESOURCE_REMOVED, name);
    return HARNESS_OK;
}

HarnessStatus Hub::provideResources(HarnessMod mod, char const* prefix, HarnessProvideFn fn, void* user, HarnessId* out) {
    if (out) *out = 0;
    if (!prefix || !fn) return HARNESS_E_ARGUMENT;
    std::string_view ns;
    if (!parseProviderPrefix(prefix, ns)) return HARNESS_E_ARGUMENT;

    HarnessId id = 0;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;

        id = mNextRegId++;
        ProviderEntry p{};
        p.id     = id;
        p.owner  = mod;
        p.prefix = prefix;
        p.fn     = fn;
        p.user   = user;
        p.slot   = std::make_shared<CallbackSlot>(CallbackSlot{id, mod, true, false, 0});
        mProviders.push_back(std::move(p));
    }
    if (out) *out = id;
    return HARNESS_OK;
}

HarnessStatus Hub::replyResource(HarnessReply* reply, char const* type, void const* data, uint64_t size) {
    return replyResourceVersioned(reply, type, data, size, 0);
}

HarnessStatus Hub::replyResourceVersioned(
    HarnessReply* reply,
    char const*   type,
    void const*   data,
    uint64_t      size,
    uint64_t      revision
) {
    if (!reply || !reply->valid || !type || (size > 0 && !data)) return HARNESS_E_ARGUMENT;
    if (reply->replied) return HARNESS_E_EXISTS;
    reply->result  = AlignedBuffer::create(data, size, type, revision);
    reply->replied = true;
    return HARNESS_OK;
}

HarnessStatus Hub::acquireResource(char const* name, HarnessResource* out) {
    if (!out || !hasV1Size(out)) return HARNESS_E_ARGUMENT;
    out->data     = nullptr;
    out->size     = 0;
    out->type     = nullptr;
    out->revision = 0;
    out->handle   = nullptr;
    if (!name || name[0] == '\0') return HARNESS_E_ARGUMENT;

    /* 1. Static resource lookup */
    {
        std::lock_guard lock(mMutex);
        auto            it = mResources.find(name);
        if (it != mResources.end() && it->second.blob) {
            auto* blob = it->second.blob;
            blob->addRef();
            out->data     = blob->data;
            out->size     = blob->size;
            out->type     = blob->type.c_str();
            out->revision = blob->revision;
            out->handle   = blob;
            return HARNESS_OK;
        }
    }

    /* 2. On-demand providers ordered by longest prefix first (fallback chain) */
    struct Candidate {
        HarnessId                     id{};
        size_t                        prefixLen{};
        HarnessProvideFn              fn{};
        void*                         user{};
        std::shared_ptr<CallbackSlot> slot;
    };
    std::string_view       targetName(name);
    std::vector<Candidate> candidates;
    {
        std::lock_guard lock(mMutex);
        for (auto const& p : mProviders) {
            if (!p.slot->active) continue;
            if (targetName.starts_with(p.prefix)) {
                candidates.push_back({p.id, p.prefix.size(), p.fn, p.user, p.slot});
            }
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](Candidate const& a, Candidate const& b) {
        if (a.prefixLen != b.prefixLen) return a.prefixLen > b.prefixLen;
        return a.id < b.id;
    });

    for (auto const& c : candidates) {
        {
            std::lock_guard lock(mMutex);
            if (!enterSlotLocked(c.slot)) continue;
        }

        HarnessReply reply{};
        reply.valid = true;
        bool ok     = safeInvoke("provideResources", [&]() { c.fn(c.user, name, &reply); });
        reply.valid = false;
        leaveSlot(c.slot);

        if (!ok) {
            if (reply.result) reply.result->release();
            return HARNESS_E_REJECTED;
        }
        if (reply.replied && reply.result) {
            auto* blob    = reply.result;
            out->data     = blob->data;
            out->size     = blob->size;
            out->type     = blob->type.c_str();
            out->revision = blob->revision;
            out->handle   = blob;
            return HARNESS_OK;
        }
    }

    return HARNESS_E_NOT_FOUND;
}

void Hub::releaseResource(HarnessResource* resource) {
    if (!resource || !resource->handle) return;
    auto* blob = static_cast<AlignedBuffer*>(resource->handle);
    blob->release();
    resource->handle = nullptr;
    resource->data   = nullptr;
    resource->size   = 0;
    resource->type   = nullptr;
}

HarnessStatus Hub::readResources(char const* prefix, HarnessReadResourceFn read, void* user) {
    if (!read) return HARNESS_E_ARGUMENT;
    std::string_view pfx = prefix ? std::string_view(prefix) : std::string_view{};

    struct Snap {
        std::string name;
        std::string type;
        uint64_t    size;
        uint64_t    revision;
    };
    std::vector<Snap> list;
    {
        std::lock_guard lock(mMutex);
        for (auto const& [k, v] : mResources) {
            if (!pfx.empty() && !std::string_view(k).starts_with(pfx)) continue;
            if (!v.blob) continue;
            list.push_back({k, v.blob->type, v.blob->size, v.revision});
        }
    }
    std::sort(list.begin(), list.end(), [](Snap const& a, Snap const& b) { return a.name < b.name; });
    for (auto const& s : list) {
        HarnessResourceInfo info{};
        info.structSize = sizeof(info);
        info.name       = s.name.c_str();
        info.type       = s.type.c_str();
        info.size       = s.size;
        info.revision   = s.revision;
        safeInvoke("readResources", [&]() { read(user, &info); });
    }
    return HARNESS_OK;
}

uint64_t Hub::resourceRevision(char const* name) const {
    if (!name) return 0;
    std::lock_guard lock(mMutex);
    auto            it = mResources.find(name);
    return it == mResources.end() ? 0 : it->second.revision;
}

/* ---- Typed services ----------------------------------------------------- */

HarnessStatus Hub::addService(HarnessMod mod, char const* name, uint32_t version, void const* table, HarnessId* out) {
    if (out) *out = 0;
    if (!name || version == 0 || !table) return HARNESS_E_ARGUMENT;
    std::string_view ns, path;
    if (!parseName(name, ns, path)) return HARNESS_E_ARGUMENT;

    HarnessId id = 0;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;
        if (mServices.contains(name)) return HARNESS_E_EXISTS;

        id = mNextRegId++;
        ServiceEntry s{};
        s.id        = id;
        s.owner     = mod;
        s.ownerName = m->name;
        s.name      = name;
        s.version   = version;
        s.table     = table;
        s.leaseSlot = std::make_shared<CallbackSlot>(CallbackSlot{id, mod, true, true, 0});
        mServices.emplace(name, std::move(s));
    }

    if (out) *out = id;
    publishSystemEvent(HARNESS_EVENT_SERVICE_ADDED, name);
    return HARNESS_OK;
}

HarnessStatus Hub::getService(char const* name, uint32_t minVersion, void const** table, uint32_t* outVersion) {
    if (table) *table = nullptr;
    if (outVersion) *outVersion = 0;
    if (!name || name[0] == '\0' || !table) return HARNESS_E_ARGUMENT;
    std::lock_guard lock(mMutex);
    auto            it = mServices.find(name);
    if (it == mServices.end() || !it->second.leaseSlot->active) return HARNESS_E_NOT_FOUND;
    if (it->second.version < minVersion) return HARNESS_E_NOT_FOUND;
    *table = it->second.table;
    if (outVersion) *outVersion = it->second.version;
    return HARNESS_OK;
}

HarnessStatus Hub::acquireService(char const* name, uint32_t minVersion, HarnessServiceLease* out) {
    if (!out || !hasV1Size(out)) return HARNESS_E_ARGUMENT;
    out->version = 0;
    out->table   = nullptr;
    out->handle  = nullptr;
    if (!name || name[0] == '\0') return HARNESS_E_ARGUMENT;
    std::lock_guard lock(mMutex);
    auto            it = mServices.find(name);
    if (it == mServices.end() || !it->second.leaseSlot->active) return HARNESS_E_NOT_FOUND;
    if (it->second.version < minVersion) return HARNESS_E_NOT_FOUND;

    auto  thread = std::this_thread::get_id();
    auto* handle = new ServiceLeaseHandle{it->second.leaseSlot, thread};
    ++it->second.leaseSlot->leaseThreads[thread];
    ++it->second.leaseSlot->inFlight;
    out->version = it->second.version;
    out->table   = it->second.table;
    out->handle  = handle;
    return HARNESS_OK;
}

void Hub::releaseService(HarnessServiceLease* lease) {
    if (!lease || !lease->handle) return;
    auto* handle = static_cast<ServiceLeaseHandle*>(lease->handle);
    auto  slot   = std::move(handle->slot);
    auto  thread = handle->thread;
    delete handle;
    lease->handle  = nullptr;
    lease->table   = nullptr;
    lease->version = 0;

    if (slot) {
        std::lock_guard lock(mMutex);
        --slot->inFlight;
        auto it = slot->leaseThreads.find(thread);
        if (it != slot->leaseThreads.end() && --it->second == 0) slot->leaseThreads.erase(it);
        if (!slot->active) mDrainCv.notify_all();
    }
}

HarnessStatus Hub::readServices(char const* prefix, HarnessReadServiceFn read, void* user) {
    if (!read) return HARNESS_E_ARGUMENT;
    std::string_view pfx = prefix ? std::string_view(prefix) : std::string_view{};

    struct Snap {
        std::string name;
        std::string owner;
        uint32_t    version;
    };
    std::vector<Snap> list;
    {
        std::lock_guard lock(mMutex);
        for (auto const& [k, v] : mServices) {
            if (!pfx.empty() && !std::string_view(k).starts_with(pfx)) continue;
            list.push_back({k, v.ownerName, v.version});
        }
    }
    std::sort(list.begin(), list.end(), [](Snap const& a, Snap const& b) { return a.name < b.name; });
    for (auto const& s : list) {
        HarnessServiceInfo info{};
        info.structSize = sizeof(info);
        info.version    = s.version;
        info.name       = s.name.c_str();
        info.owner      = s.owner.c_str();
        safeInvoke("readServices", [&]() { read(user, &info); });
    }
    return HARNESS_OK;
}

/* ---- HUD hub ------------------------------------------------------------ */

HarnessStatus Hub::setHudLine(HarnessMod mod, HarnessHudLine const* line) {
    if (!line || !hasV1Size(line) || !line->name || !line->text) {
        return HARNESS_E_ARGUMENT;
    }
    std::string_view ns, path;
    if (!parseName(line->name, ns, path)) return HARNESS_E_ARGUMENT;

    bool changed = false;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;

        std::string_view newGroup = line->group ? std::string_view(line->group) : std::string_view{};
        auto&            entry    = mHudLines[line->name];
        if (entry.owner != 0 && entry.owner != mod) return HARNESS_E_OWNER;
        if (entry.owner == mod && entry.group == newGroup && entry.text == line->text && entry.color == line->color &&
            entry.order == line->order) {
            return HARNESS_OK;
        }
        entry.owner = mod;
        entry.name  = line->name;
        entry.group = std::string(newGroup);
        entry.text  = line->text;
        entry.color = line->color;
        entry.order = line->order;
        mHudRevision.fetch_add(1, std::memory_order_acq_rel);
        changed = true;
    }

    if (changed) {
        publishSystemEvent(HARNESS_EVENT_HUD_CHANGED, line->name);
    }
    return HARNESS_OK;
}

HarnessStatus Hub::clearHudLine(HarnessMod mod, char const* name) {
    if (!name) return HARNESS_E_ARGUMENT;
    std::string_view ns, path;
    if (!parseName(name, ns, path)) return HARNESS_E_ARGUMENT;

    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;

        auto it = mHudLines.find(name);
        if (it == mHudLines.end()) return HARNESS_E_NOT_FOUND;
        if (it->second.owner != mod) return HARNESS_E_OWNER;
        mHudLines.erase(it);
        mHudRevision.fetch_add(1, std::memory_order_acq_rel);
    }

    publishSystemEvent(HARNESS_EVENT_HUD_CHANGED, name);
    return HARNESS_OK;
}

HarnessStatus Hub::readHud(HarnessReadHudFn read, void* user) {
    if (!read) return HARNESS_E_ARGUMENT;
    std::vector<HudEntry> snap;
    {
        std::lock_guard lock(mMutex);
        snap.reserve(mHudLines.size());
        for (auto const& [k, v] : mHudLines) snap.push_back(v);
    }
    std::sort(snap.begin(), snap.end(), [](HudEntry const& a, HudEntry const& b) {
        if (a.order != b.order) return a.order < b.order;
        return a.name < b.name;
    });
    for (auto const& h : snap) {
        HarnessHudLine line{};
        line.structSize = sizeof(line);
        line.color      = h.color;
        line.order      = h.order;
        line.name       = h.name.c_str();
        line.group      = h.group.empty() ? nullptr : h.group.c_str();
        line.text       = h.text.c_str();
        safeInvoke("readHud", [&]() { read(user, &line); });
    }
    return HARNESS_OK;
}

uint64_t Hub::hudRevision() const noexcept {
    return mHudRevision.load(std::memory_order_acquire);
}

/* ---- Keybind hub -------------------------------------------------------- */

HarnessStatus Hub::addKey(HarnessMod mod, HarnessKey const* key, HarnessId* out) {
    if (out) *out = 0;
    if (!key || !hasV1Size(key) || !key->name) return HARNESS_E_ARGUMENT;
    if (HARNESS_STRUCT_HAS(key, HarnessKey, contexts) && (key->contexts & ~(HARNESS_KEY_IN_GAME | HARNESS_KEY_IN_SCREEN)) != 0) {
        return HARNESS_E_ARGUMENT;
    }
    std::string_view ns, path;
    if (!parseName(key->name, ns, path)) return HARNESS_E_ARGUMENT;

    HarnessId id = 0;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;
        if (mKeys.contains(key->name)) return HARNESS_E_EXISTS;

        id = mNextRegId++;
        KeyEntry e{};
        e.id             = id;
        e.owner          = mod;
        e.name           = key->name;
        e.label          = key->label ? key->label : std::string(path);
        e.keys           = trimWhitespace(key->keys);
        e.chord          = parseChord(e.keys);
        e.onPress        = key->onPress;
        e.onBind         = key->onBind;
        e.user           = key->user;
        e.contexts       = HARNESS_STRUCT_HAS(key, HarnessKey, contexts) ? key->contexts : 0;
        e.slot           = std::make_shared<CallbackSlot>(CallbackSlot{id, mod, true, false, 0});
        mKeys.emplace(key->name, std::move(e));
    }

    if (out) *out = id;
    publishSystemEvent(HARNESS_EVENT_KEY_ADDED, key->name);
    return HARNESS_OK;
}

HarnessStatus Hub::updateKey(HarnessMod mod, char const* name, char const* keys) {
    if (!name || !keys) return HARNESS_E_ARGUMENT;
    std::string_view ns, path;
    if (!parseName(name, ns, path)) return HARNESS_E_ARGUMENT;

    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;

        auto it = mKeys.find(name);
        if (it == mKeys.end()) return HARNESS_E_NOT_FOUND;
        if (it->second.owner != mod) return HARNESS_E_OWNER;
        it->second.keys           = trimWhitespace(keys);
        it->second.chord          = parseChord(it->second.keys);
        ++it->second.changes;
    }

    publishSystemEvent(HARNESS_EVENT_KEY_CHANGED, name);
    return HARNESS_OK;
}

HarnessStatus Hub::bindKey(char const* name, char const* keys) {
    if (!name || !keys) return HARNESS_E_ARGUMENT;
    std::string                   trimmed = trimWhitespace(keys);
    int (*onBind)(void*, char const*)     = nullptr;
    void*                         user    = nullptr;
    uint64_t                      changes = 0;
    std::shared_ptr<CallbackSlot> slot;

    {
        std::lock_guard lock(mMutex);
        auto            it = mKeys.find(name);
        if (it == mKeys.end()) return HARNESS_E_NOT_FOUND;
        if (!it->second.onBind) return HARNESS_E_REJECTED;
        if (!enterSlotLocked(it->second.slot)) return HARNESS_E_NOT_FOUND;
        onBind  = it->second.onBind;
        user    = it->second.user;
        changes = it->second.changes;
        slot    = it->second.slot;
    }

    int  accepted = 0;
    bool ok       = safeInvoke("key.onBind", [&]() { accepted = onBind(user, trimmed.c_str()); });
    leaveSlot(slot);

    if (!ok || !accepted) return HARNESS_E_REJECTED;

    {
        std::lock_guard lock(mMutex);
        auto            it = mKeys.find(name);
        if (it == mKeys.end() || it->second.slot != slot) return HARNESS_OK; /* gone meanwhile */
        /* onBind may already have stored the keys in its own spelling. */
        if (it->second.changes != changes) return HARNESS_OK;
        it->second.keys  = trimmed;
        it->second.chord = parseChord(trimmed);
        ++it->second.changes;
    }
    publishSystemEvent(HARNESS_EVENT_KEY_CHANGED, name);
    return HARNESS_OK;
}

HarnessStatus Hub::pressKey(char const* name) {
    if (!name) return HARNESS_E_ARGUMENT;
    void (*onPress)(void*)        = nullptr;
    void*                         user = nullptr;
    std::shared_ptr<CallbackSlot> slot;

    {
        std::lock_guard lock(mMutex);
        auto            it = mKeys.find(name);
        if (it == mKeys.end()) return HARNESS_E_NOT_FOUND;
        if (!it->second.onPress) return HARNESS_E_REJECTED;
        if (!enterSlotLocked(it->second.slot)) return HARNESS_E_NOT_FOUND;
        onPress = it->second.onPress;
        user    = it->second.user;
        slot    = it->second.slot;
    }

    bool ok = safeInvoke("key.onPress", [&]() { onPress(user); });
    leaveSlot(slot);
    return ok ? HARNESS_OK : HARNESS_E_REJECTED;
}

namespace {

struct KeyRow {
    std::string name;
    std::string label;
    std::string keys;
    uint32_t    contexts{};
    uint32_t    conflicts{};
};

void deliverKeys(std::vector<KeyRow>& rows, HarnessReadKeyFn read, void* user) {
    std::sort(rows.begin(), rows.end(), [](KeyRow const& a, KeyRow const& b) { return a.name < b.name; });
    for (auto const& r : rows) {
        HarnessKey k{};
        k.structSize = sizeof(k);
        k.conflicts  = r.conflicts;
        k.name       = r.name.c_str();
        k.label      = r.label.c_str();
        k.keys       = r.keys.c_str();
        k.contexts   = r.contexts;
        safeInvoke("readKeys", [&]() { read(user, &k); });
    }
}

} // namespace

HarnessStatus Hub::readKeys(HarnessReadKeyFn read, void* user) {
    if (!read) return HARNESS_E_ARGUMENT;
    std::vector<KeyRow> rows;
    {
        std::lock_guard lock(mMutex);
        rows.reserve(mKeys.size());
        std::unordered_map<std::string_view, std::vector<KeyEntry const*>> byChord;
        for (auto const& [name, key] : mKeys) byChord[key.chord.plain].push_back(&key);
        for (auto const& [name, key] : mKeys) {
            uint32_t conflicts = 0;
            if (!key.chord.plain.empty())
                for (auto const* other : byChord[key.chord.plain]) conflicts += keysClash(key, *other);
            rows.push_back({key.name, key.label, key.keys, key.contexts, conflicts});
        }
    }
    deliverKeys(rows, read, user);
    return HARNESS_OK;
}

HarnessStatus Hub::readKeyConflicts(char const* name, HarnessReadKeyFn read, void* user) {
    if (!name || !read) return HARNESS_E_ARGUMENT;
    std::vector<KeyRow> rows;
    {
        std::lock_guard lock(mMutex);
        auto            it = mKeys.find(name);
        if (it == mKeys.end()) return HARNESS_E_NOT_FOUND;
        for (auto const& [otherName, other] : mKeys)
            if (keysClash(it->second, other)) rows.push_back({other.name, other.label, other.keys, other.contexts, 1});
    }
    deliverKeys(rows, read, user);
    return HARNESS_OK;
}

/* ---- Settings hub ------------------------------------------------------- */

HarnessStatus Hub::addSetting(HarnessMod mod, HarnessSetting const* setting, HarnessId* out) {
    if (out) *out = 0;
    if (!setting || !hasV1Size(setting) || !setting->name || !setting->get) {
        return HARNESS_E_ARGUMENT;
    }
    constexpr uint32_t kValidSettingFlags = HARNESS_SETTING_HIDDEN | HARNESS_SETTING_READ_ONLY;
    if ((setting->flags & ~kValidSettingFlags) != 0) return HARNESS_E_ARGUMENT;
    if (setting->type < HARNESS_VAL_BOOL || setting->type > HARNESS_VAL_STRING) {
        return HARNESS_E_ARGUMENT;
    }
    if (setting->type == HARNESS_VAL_INT || setting->type == HARNESS_VAL_FLOAT) {
        if (!std::isfinite(setting->min) || !std::isfinite(setting->max) || setting->min > setting->max) {
            return HARNESS_E_ARGUMENT;
        }
    }
    if (setting->type == HARNESS_VAL_FLOAT && !std::isfinite(setting->step)) {
        return HARNESS_E_ARGUMENT;
    }

    std::string_view ns, path;
    if (!parseName(setting->name, ns, path)) return HARNESS_E_ARGUMENT;

    std::vector<char> choicesRaw;
    uint32_t          choiceCount = 0;
    if (setting->type == HARNESS_VAL_ENUM) {
        if (!parseChoices(setting->choices, choicesRaw, choiceCount)) return HARNESS_E_ARGUMENT;
    }

    HarnessId id = 0;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->nameSpace != ns) return HARNESS_E_OWNER;
        if (mSettings.contains(setting->name)) return HARNESS_E_EXISTS;

        id = mNextRegId++;
        SettingEntry e{};
        e.id          = id;
        e.owner       = mod;
        e.regOrder    = mNextSettingOrder++;
        e.type        = setting->type;
        e.flags       = setting->flags;
        e.name        = setting->name;
        e.tab         = setting->tab ? setting->tab : "General";
        e.label       = setting->label ? setting->label : std::string(path);
        e.tooltip     = setting->tooltip ? setting->tooltip : "";
        e.min         = setting->min;
        e.max         = setting->max;
        e.step        = setting->step;
        e.choicesRaw  = std::move(choicesRaw);
        e.choiceCount = choiceCount;
        e.get         = setting->get;
        e.set         = setting->set;
        e.user        = setting->user;
        e.slot        = std::make_shared<CallbackSlot>(CallbackSlot{id, mod, true, false, 0});
        mSettings.emplace(setting->name, std::move(e));
    }

    if (out) *out = id;
    publishSystemEvent(HARNESS_EVENT_SETTING_ADDED, setting->name);
    return HARNESS_OK;
}

HarnessStatus Hub::setOnSave(HarnessMod mod, HarnessTaskFn fn, void* user) {
    std::vector<std::shared_ptr<CallbackSlot>> toDrain;
    {
        std::lock_guard lock(mMutex);
        auto*           m = findModLocked(mod);
        if (!m) return HARNESS_E_MOD;
        if (m->saveSlot) {
            m->saveSlot->active = false;
            toDrain.push_back(m->saveSlot);
            m->saveSlot.reset();
        }
        m->onSave     = fn;
        m->onSaveUser = user;
        if (fn) {
            m->saveSlot = std::make_shared<CallbackSlot>(CallbackSlot{0, mod, true, false, 0});
        }
    }
    drainSlots(toDrain);
    return HARNESS_OK;
}

HarnessStatus Hub::notifySettingsSaved(char const* modNameOrNull) {
    struct Target {
        HarnessMod                    mod{};
        HarnessTaskFn                 fn{};
        void*                         user{};
        std::shared_ptr<CallbackSlot> slot;
    };
    std::vector<Target> targets;
    bool                found = !modNameOrNull;
    {
        std::lock_guard lock(mMutex);
        for (auto const& [id, m] : mMods) {
            if (modNameOrNull && m->name != modNameOrNull && m->nameSpace != modNameOrNull) continue;
            found = true;
            if (m->onSave && m->saveSlot) targets.push_back({id, m->onSave, m->onSaveUser, m->saveSlot});
        }
    }
    if (!found) return HARNESS_E_NOT_FOUND;
    std::sort(targets.begin(), targets.end(), [](Target const& a, Target const& b) { return a.mod < b.mod; });
    for (auto const& t : targets) {
        {
            /* One at a time: an earlier callback may have closed this mod. */
            std::lock_guard lock(mMutex);
            if (!enterSlotLocked(t.slot)) continue;
        }
        safeInvoke("onSave", [&]() { t.fn(t.user); });
        leaveSlot(t.slot);
    }
    return HARNESS_OK;
}

HarnessStatus Hub::getSetting(char const* name, HarnessValue* value) {
    if (!name || !value || !hasV1Size(value)) return HARNESS_E_ARGUMENT;
    void (*getFn)(void*, HarnessValue*) = nullptr;
    void*                         user  = nullptr;
    uint32_t                      type  = 0;
    uint32_t                      choiceCount = 0;
    std::shared_ptr<CallbackSlot> slot;

    {
        std::lock_guard lock(mMutex);
        auto            it = mSettings.find(name);
        if (it == mSettings.end()) return HARNESS_E_NOT_FOUND;
        if (!enterSlotLocked(it->second.slot)) return HARNESS_E_NOT_FOUND;
        getFn = it->second.get;
        user  = it->second.user;
        type  = it->second.type;
        choiceCount = it->second.choiceCount;
        slot  = it->second.slot;
    }

    if (type == HARNESS_VAL_STRING && (value->capacity == 0 || !value->text)) {
        leaveSlot(slot);
        return HARNESS_E_ARGUMENT;
    }

    /* The owner fills in a copy, so that it cannot redirect the caller's buffer. */
    HarnessValue filled{};
    filled.structSize = sizeof(filled);
    filled.type       = type;
    if (type == HARNESS_VAL_STRING) {
        value->text[0]  = '\0';
        filled.text     = value->text;
        filled.capacity = value->capacity;
    }
    bool ok = safeInvoke("setting.get", [&]() { getFn(user, &filled); });
    leaveSlot(slot);

    value->type = type;
    if (type == HARNESS_VAL_STRING) value->text[value->capacity - 1] = '\0';
    if (!ok) return HARNESS_E_REJECTED;
    if (type == HARNESS_VAL_STRING && filled.text != value->text) {
        hostLog(HARNESS_LOG_ERROR, "[Harness] Setting '" + std::string(name) + "': get() must copy into out->text, not replace it");
        return HARNESS_E_REJECTED;
    }
    if (type == HARNESS_VAL_ENUM && (filled.i < 0 || static_cast<uint64_t>(filled.i) >= choiceCount)) return HARNESS_E_REJECTED;
    value->i = type == HARNESS_VAL_BOOL ? (filled.i != 0) : filled.i;
    value->f = filled.f;
    return HARNESS_OK;
}

HarnessStatus Hub::setSetting(char const* name, HarnessValue const* value) {
    if (!name || !value || !hasV1Size(value)) return HARNESS_E_ARGUMENT;

    int (*setFn)(void*, HarnessValue const*) = nullptr;
    void*                         user       = nullptr;
    std::shared_ptr<CallbackSlot> slot;

    {
        std::lock_guard lock(mMutex);
        auto            it = mSettings.find(name);
        if (it == mSettings.end()) return HARNESS_E_NOT_FOUND;
        auto const& s = it->second;
        if ((s.flags & HARNESS_SETTING_READ_ONLY) || !s.set) return HARNESS_E_REJECTED;
        if (value->type != s.type) return HARNESS_E_ARGUMENT;

        if (s.type == HARNESS_VAL_INT && s.min != s.max) {
            if (static_cast<double>(value->i) < s.min || static_cast<double>(value->i) > s.max) {
                return HARNESS_E_REJECTED;
            }
        } else if (s.type == HARNESS_VAL_FLOAT) {
            if (!std::isfinite(value->f)) return HARNESS_E_REJECTED;
            if (s.min != s.max && (value->f < s.min || value->f > s.max)) {
                return HARNESS_E_REJECTED;
            }
        } else if (s.type == HARNESS_VAL_ENUM) {
            if (value->i < 0 || static_cast<uint64_t>(value->i) >= s.choiceCount) {
                return HARNESS_E_REJECTED;
            }
        } else if (s.type == HARNESS_VAL_STRING) {
            if (!value->text) return HARNESS_E_ARGUMENT;
        }

        if (!enterSlotLocked(s.slot)) return HARNESS_E_NOT_FOUND;
        setFn = s.set;
        user  = s.user;
        slot  = s.slot;
    }

    HarnessValue        normalizedBool{};
    HarnessValue const* valueToPass = value;
    if (value->type == HARNESS_VAL_BOOL && value->i != 0 && value->i != 1) {
        normalizedBool            = *value;
        normalizedBool.structSize = sizeof(normalizedBool);
        normalizedBool.i          = 1;
        valueToPass               = &normalizedBool;
    }

    int  accepted = 0;
    bool ok       = safeInvoke("setting.set", [&]() { accepted = setFn(user, valueToPass); });
    leaveSlot(slot);

    if (!ok || !accepted) return HARNESS_E_REJECTED;
    publishSystemEvent(HARNESS_EVENT_SETTING_CHANGED, name);
    return HARNESS_OK;
}

HarnessStatus Hub::readSettings(char const* prefix, HarnessReadSettingFn read, void* user) {
    if (!read) return HARNESS_E_ARGUMENT;
    std::string_view pfx = prefix ? std::string_view(prefix) : std::string_view{};

    struct Snap {
        uint64_t          regOrder;
        uint32_t          type;
        uint32_t          flags;
        std::string       name;
        std::string       tab;
        std::string       label;
        std::string       tooltip;
        double            min;
        double            max;
        double            step;
        std::vector<char> choicesRaw;
    };
    std::vector<Snap> list;
    {
        std::lock_guard lock(mMutex);
        for (auto const& [k, v] : mSettings) {
            if (!pfx.empty() && !std::string_view(k).starts_with(pfx)) continue;
            list.push_back(
                {v.regOrder, v.type, v.flags, v.name, v.tab, v.label, v.tooltip, v.min, v.max, v.step, v.choicesRaw}
            );
        }
    }
    std::sort(list.begin(), list.end(), [](Snap const& a, Snap const& b) { return a.regOrder < b.regOrder; });
    for (auto const& s : list) {
        HarnessSetting out{};
        out.structSize = sizeof(out);
        out.type       = s.type;
        out.flags      = s.flags;
        out.name       = s.name.c_str();
        out.tab        = s.tab.c_str();
        out.label      = s.label.c_str();
        out.tooltip    = s.tooltip.empty() ? nullptr : s.tooltip.c_str();
        out.min        = s.min;
        out.max        = s.max;
        out.step       = s.step;
        out.choices    = s.choicesRaw.empty() ? nullptr : s.choicesRaw.data();
        safeInvoke("readSettings", [&]() { read(user, &out); });
    }
    return HARNESS_OK;
}

void Hub::resetForTests() {
    std::lock_guard lock(mMutex);
    for (auto& [k, v] : mResources) {
        if (v.blob) v.blob->release();
    }
    mMods.clear();
    mSubs.clear();
    mResources.clear();
    mResourceRevisions.clear();
    mProviders.clear();
    mServices.clear();
    mHudLines.clear();
    mKeys.clear();
    mSettings.clear();
    mNextModId        = 1;
    mNextRegId        = 1;
    mNextSettingOrder = 1;
    mHudRevision.store(0, std::memory_order_release);
    mEventsDispatched.store(0, std::memory_order_release);
}

} // namespace harness::core
