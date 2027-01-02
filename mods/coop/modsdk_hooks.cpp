// Ultra-slim internal SDK hook dispatcher, limit-guard registry, and part-fallback hint table.
// Zero dependencies on coop gameplay/network headers (no dependency cycles).
#include "modsdk_hooks.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace modsdk_hooks {

std::atomic<uint32_t> g_hook_counts[SC_HOOK_COUNT]{};

static_assert(SC_LIMIT_COUNT == 9, "Update kLimitDefaults/kLimitCeilings when adding ScLimitKind values");

namespace {

constexpr uint32_t kLimitDefaults[SC_LIMIT_COUNT] = {
    10u,   // SC_LIMIT_CITIES (vanilla max ~10)
    3u,    // SC_LIMIT_COLONIES (vanilla T3 max 3)
    16u,   // SC_LIMIT_NESTS
    3u,    // SC_LIMIT_PACK_SIZE
    12u,   // SC_LIMIT_TRIBE_POP
    512u,  // SC_LIMIT_GA_PROPS
    192u,  // SC_LIMIT_GA_TEXT_BYTES
    100u,  // SC_LIMIT_PLANET_RADIUS_SCALE (100 = 1.0x)
    6u     // SC_LIMIT_CUSTOM_SPICES (vanilla 6)
};

constexpr uint32_t kLimitCeilings[SC_LIMIT_COUNT] = {
    256u,  // SC_LIMIT_CITIES (civ.cpp trade-route indices are uint8_t: max 256)
    512u,  // SC_LIMIT_COLONIES (spacecoop.cpp colony vector sanity bound)
    128u,  // SC_LIMIT_NESTS
    32u,   // SC_LIMIT_PACK_SIZE
    64u,   // SC_LIMIT_TRIBE_POP
    8192u, // SC_LIMIT_GA_PROPS
    4096u, // SC_LIMIT_GA_TEXT_BYTES
    1600u, // SC_LIMIT_PLANET_RADIUS_SCALE (16.0x)
    256u   // SC_LIMIT_CUSTOM_SPICES
};

} // namespace

std::atomic<uint32_t> g_limit_effective[SC_LIMIT_COUNT] = {
    {kLimitDefaults[0]},
    {kLimitDefaults[1]},
    {kLimitDefaults[2]},
    {kLimitDefaults[3]},
    {kLimitDefaults[4]},
    {kLimitDefaults[5]},
    {kLimitDefaults[6]},
    {kLimitDefaults[7]},
    {kLimitDefaults[8]}
};

std::atomic<uint32_t> g_part_hint_count{0u};

namespace {

std::atomic<uint32_t> g_session_role{SC_ROLE_SOLO};
std::atomic<uint32_t> g_local_peer_id{SC_PEER_INVALID};
std::atomic<NetIdLookupFn> g_net_id_lookup{nullptr};
std::atomic<EntityDespawnFn> g_entity_despawn_cb{nullptr};
std::atomic<bool> g_d3d_overlay_active{false};
std::atomic<CreationTransferObserverFn> g_creation_transfer_observer{nullptr};

constexpr uint32_t kPuppetExtSlots = 8u;
std::mutex g_puppet_ext_mu;
std::array<ScPuppetExtState, kPuppetExtSlots> g_puppet_ext{};
// Bitmask of populated peer slots (bit `peer_id` set iff slot is valid) for lock-free idle fast-path.
std::atomic<uint32_t> g_has_puppet_ext{0u};

struct Listener {
    ScHookHandle      handle = SC_HOOK_HANDLE_INVALID;
    ScModHandle       owner = SC_MOD_HANDLE_INVALID;
    ScHookId          id = SC_HOOK_NONE;
    int32_t           priority = 0;
    ScHookFn          fn = nullptr;
    void*             user = nullptr;
    ScDestroyFn       destroy = nullptr;
    std::atomic<bool> removed{false};

    ~Listener()
    {
        if (destroy) {
            ScDestroyFn d = destroy;
            void* u = user;
            destroy = nullptr;
            user = nullptr;
            d(u);
        }
    }
};

struct SnapshotEntry {
    std::shared_ptr<Listener>          node;
    std::shared_ptr<const std::string> mod_id;
};

struct LimitEntry {
    ScModHandle owner = SC_MOD_HANDLE_INVALID;
    uint32_t    cap = 0u;
};

struct PartHintEntry {
    ScModHandle        owner = SC_MOD_HANDLE_INVALID;
    ScPartFallbackHint hint{};
};

struct Registry {
    std::mutex                                                      mu;
    uint64_t                                                        next_handle = 1ull;
    std::array<std::vector<std::shared_ptr<Listener>>, SC_HOOK_COUNT> hooks;
    std::unordered_map<ScModHandle, std::shared_ptr<const std::string>> mod_ids;
    std::array<std::vector<LimitEntry>, SC_LIMIT_COUNT>             limits;
    std::vector<PartHintEntry>                                      part_hints;
};

Registry& reg()
{
    static Registry r;
    return r;
}

const std::shared_ptr<const std::string>& unknown_mod_id()
{
    static const auto s = std::make_shared<const std::string>("unknown");
    return s;
}

// Lock-free thread-local stack of active callback mod IDs for VEH crash attribution.
thread_local const char* g_active_mod_id = nullptr;

struct ActiveCallbackScope {
    const char* prev;
    explicit ActiveCallbackScope(const char* current) noexcept : prev(g_active_mod_id)
    {
        g_active_mod_id = current;
    }
    ~ActiveCallbackScope() noexcept { g_active_mod_id = prev; }
};

bool valid_hook_id(ScHookId id) noexcept
{
    const uint32_t idx = static_cast<uint32_t>(id);
    return idx > 0u && idx < static_cast<uint32_t>(SC_HOOK_COUNT);
}

bool valid_limit_kind(ScLimitKind kind) noexcept
{
    return static_cast<uint32_t>(kind) < static_cast<uint32_t>(SC_LIMIT_COUNT);
}

void recompute_limit_locked(Registry& r, uint32_t idx) noexcept
{
    uint32_t best = kLimitDefaults[idx];
    for (const auto& entry : r.limits[idx]) {
        if (entry.cap > best)
            best = entry.cap;
    }
    g_limit_effective[idx].store(best, std::memory_order_release);
}

bool keys_equal(const ScResourceKey& a, const ScResourceKey& b) noexcept
{
    return a.instance == b.instance && a.type == b.type && a.group == b.group;
}

bool key_matches_hint(const ScResourceKey& query, const ScResourceKey& pattern) noexcept
{
    if (query.instance != pattern.instance)
        return false;
    if (pattern.type != 0u && pattern.type != query.type)
        return false;
    if (pattern.group != 0u && pattern.group != query.group)
        return false;
    return true;
}

} // namespace

// =========================================================================
// Hook Dispatcher
// =========================================================================

ScHookHandle add(ScModHandle owner, ScHookId id, int32_t priority,
                 ScHookFn fn, void* user, ScDestroyFn destroy)
{
    if (owner == SC_MOD_HANDLE_INVALID || !valid_hook_id(id) || !fn)
        return SC_HOOK_HANDLE_INVALID;

    auto node = std::make_shared<Listener>();
    node->owner = owner;
    node->id = id;
    node->priority = priority;
    node->fn = fn;
    node->user = user;
    node->destroy = destroy;

    auto& r = reg();
    std::lock_guard<std::mutex> lk(r.mu);
    const ScHookHandle handle = r.next_handle++;
    node->handle = handle;

    auto& vec = r.hooks[static_cast<uint32_t>(id)];
    // Insert maintaining ascending priority, FIFO (ascending handle) for equal priority.
    auto it = std::upper_bound(vec.begin(), vec.end(), node,
        [](const std::shared_ptr<Listener>& a, const std::shared_ptr<Listener>& b) {
            if (a->priority != b->priority)
                return a->priority < b->priority;
            return a->handle < b->handle;
        });
    vec.insert(it, std::move(node));
    g_hook_counts[static_cast<uint32_t>(id)].store(static_cast<uint32_t>(vec.size()), std::memory_order_release);
    return handle;
}

bool remove(ScHookHandle h)
{
    if (h == SC_HOOK_HANDLE_INVALID)
        return false;

    std::shared_ptr<Listener> dropped;
    {
        auto& r = reg();
        std::lock_guard<std::mutex> lk(r.mu);
        for (uint32_t idx = 1u; idx < static_cast<uint32_t>(SC_HOOK_COUNT); ++idx) {
            auto& vec = r.hooks[idx];
            for (auto it = vec.begin(); it != vec.end(); ++it) {
                if ((*it)->handle == h) {
                    (*it)->removed.store(true, std::memory_order_release);
                    dropped = std::move(*it);
                    vec.erase(it);
                    g_hook_counts[idx].store(static_cast<uint32_t>(vec.size()), std::memory_order_release);
                    break;
                }
            }
            if (dropped)
                break;
        }
    }
    // `dropped` releases outside the mutex so destroy(user) never runs under lock.
    return dropped != nullptr;
}

void remove_all_for_mod(ScModHandle owner)
{
    std::vector<std::shared_ptr<Listener>> dropped;
    {
        auto& r = reg();
        std::lock_guard<std::mutex> lk(r.mu);
        for (uint32_t idx = 1u; idx < static_cast<uint32_t>(SC_HOOK_COUNT); ++idx) {
            auto& vec = r.hooks[idx];
            auto write = vec.begin();
            for (auto it = vec.begin(); it != vec.end(); ++it) {
                if ((*it)->owner == owner) {
                    (*it)->removed.store(true, std::memory_order_release);
                    dropped.push_back(std::move(*it));
                } else {
                    if (write != it)
                        *write = std::move(*it);
                    ++write;
                }
            }
            if (write != vec.end()) {
                vec.erase(write, vec.end());
                g_hook_counts[idx].store(static_cast<uint32_t>(vec.size()), std::memory_order_release);
            }
        }
    }
    // `dropped` releases outside the mutex.
}

void clear_all()
{
    std::vector<std::shared_ptr<Listener>> dropped;
    {
        auto& r = reg();
        std::lock_guard<std::mutex> lk(r.mu);
        for (uint32_t idx = 1u; idx < static_cast<uint32_t>(SC_HOOK_COUNT); ++idx) {
            auto& vec = r.hooks[idx];
            for (auto& node : vec) {
                node->removed.store(true, std::memory_order_release);
                dropped.push_back(std::move(node));
            }
            vec.clear();
            g_hook_counts[idx].store(0u, std::memory_order_release);
        }
        r.mod_ids.clear();
        for (uint32_t idx = 0u; idx < static_cast<uint32_t>(SC_LIMIT_COUNT); ++idx) {
            r.limits[idx].clear();
            g_limit_effective[idx].store(kLimitDefaults[idx], std::memory_order_release);
        }
        r.part_hints.clear();
        g_part_hint_count.store(0u, std::memory_order_release);
    }
    g_session_role.store(SC_ROLE_SOLO, std::memory_order_release);
    g_local_peer_id.store(SC_PEER_INVALID, std::memory_order_release);
    g_net_id_lookup.store(nullptr, std::memory_order_release);
    g_entity_despawn_cb.store(nullptr, std::memory_order_release);
    g_d3d_overlay_active.store(false, std::memory_order_release);
    g_creation_transfer_observer.store(nullptr, std::memory_order_release);
    clear_all_peer_puppet_ext();
    // `dropped` releases outside the mutex.
}

void set_mod_id(ScModHandle owner, const char* mod_id)
{
    if (owner == SC_MOD_HANDLE_INVALID)
        return;
    auto& r = reg();
    std::lock_guard<std::mutex> lk(r.mu);
    if (!mod_id || !mod_id[0]) {
        r.mod_ids.erase(owner);
        return;
    }
    r.mod_ids[owner] = std::make_shared<const std::string>(mod_id);
}

void clear_mod_id(ScModHandle owner)
{
    if (owner == SC_MOD_HANDLE_INVALID)
        return;
    auto& r = reg();
    std::lock_guard<std::mutex> lk(r.mu);
    r.mod_ids.erase(owner);
}

const char* active_callback_mod_id() noexcept
{
    return g_active_mod_id;
}

ScHookResult dispatch(ScHookId id, void* event_data)
{
    if (!has_hooks(id))
        return SC_HOOK_CONTINUE;

    std::vector<SnapshotEntry> snap;
    {
        auto& r = reg();
        std::lock_guard<std::mutex> lk(r.mu);
        const auto& vec = r.hooks[static_cast<uint32_t>(id)];
        if (vec.empty())
            return SC_HOOK_CONTINUE;
        snap.reserve(vec.size());
        for (const auto& node : vec) {
            auto it = r.mod_ids.find(node->owner);
            const auto& name_ref = (it != r.mod_ids.end() && it->second) ? it->second : unknown_mod_id();
            snap.push_back(SnapshotEntry{node, name_ref});
        }
    }

    ScHookResult aggregate = SC_HOOK_CONTINUE;
    for (const auto& entry : snap) {
        if (entry.node->removed.load(std::memory_order_acquire))
            continue;
        ActiveCallbackScope scope(entry.mod_id->c_str());
        const ScHookResult rc = entry.node->fn(entry.node->user, id, event_data);
        if (rc == SC_HOOK_BLOCK)
            return SC_HOOK_BLOCK;
        if (rc == SC_HOOK_MODIFIED)
            aggregate = SC_HOOK_MODIFIED;
    }
    return aggregate;
}

// =========================================================================
// Limit-Guard Registry
// =========================================================================

uint32_t limit_default(ScLimitKind kind) noexcept
{
    if (!valid_limit_kind(kind))
        return 0u;
    return kLimitDefaults[static_cast<uint32_t>(kind)];
}

uint32_t limit_ceiling(ScLimitKind kind) noexcept
{
    if (!valid_limit_kind(kind))
        return 0u;
    return kLimitCeilings[static_cast<uint32_t>(kind)];
}

uint32_t limit_request(ScModHandle owner, ScLimitKind kind, uint32_t requested_cap)
{
    if (owner == SC_MOD_HANDLE_INVALID || !valid_limit_kind(kind))
        return valid_limit_kind(kind) ? limit_effective(kind) : 0u;

    const uint32_t idx = static_cast<uint32_t>(kind);
    auto& r = reg();
    std::lock_guard<std::mutex> lk(r.mu);
    auto& vec = r.limits[idx];

    if (requested_cap == 0u) {
        vec.erase(std::remove_if(vec.begin(), vec.end(),
            [owner](const LimitEntry& e) { return e.owner == owner; }), vec.end());
    } else {
        const uint32_t clamped = std::clamp(requested_cap, kLimitDefaults[idx], kLimitCeilings[idx]);
        bool updated = false;
        for (auto& e : vec) {
            if (e.owner == owner) {
                e.cap = clamped;
                updated = true;
                break;
            }
        }
        if (!updated)
            vec.push_back(LimitEntry{owner, clamped});
    }

    recompute_limit_locked(r, idx);
    return g_limit_effective[idx].load(std::memory_order_relaxed);
}

void limit_clear_for_mod(ScModHandle owner)
{
    if (owner == SC_MOD_HANDLE_INVALID)
        return;
    auto& r = reg();
    std::lock_guard<std::mutex> lk(r.mu);
    for (uint32_t idx = 0u; idx < static_cast<uint32_t>(SC_LIMIT_COUNT); ++idx) {
        auto& vec = r.limits[idx];
        const size_t before = vec.size();
        vec.erase(std::remove_if(vec.begin(), vec.end(),
            [owner](const LimitEntry& e) { return e.owner == owner; }), vec.end());
        if (vec.size() != before)
            recompute_limit_locked(r, idx);
    }
}

// =========================================================================
// Part-Fallback Hint Registry
// =========================================================================

bool part_hint_add(ScModHandle owner, const ScPartFallbackHint& hint)
{
    if (owner == SC_MOD_HANDLE_INVALID || hint.part_key.instance == 0u)
        return false;

    ScPartFallbackHint normalized = hint;
    normalized.struct_size = static_cast<uint32_t>(sizeof(ScPartFallbackHint));

    auto& r = reg();
    std::lock_guard<std::mutex> lk(r.mu);
    for (auto& entry : r.part_hints) {
        if (entry.owner == owner && keys_equal(entry.hint.part_key, normalized.part_key)) {
            entry.hint = normalized;
            return true;
        }
    }
    r.part_hints.push_back(PartHintEntry{owner, normalized});
    g_part_hint_count.store(static_cast<uint32_t>(r.part_hints.size()), std::memory_order_release);
    return true;
}

bool part_hint_lookup(const ScResourceKey& part_key, ScPartFallbackHint* out_hint)
{
    if (!part_hint_has_any() || part_key.instance == 0u || !out_hint)
        return false;

    auto& r = reg();
    std::lock_guard<std::mutex> lk(r.mu);

    auto is_compathub = [&](ScModHandle owner) -> bool {
        auto it = r.mod_ids.find(owner);
        return it != r.mod_ids.end() && it->second && *it->second == "sporecoop.compathub";
    };

    // Native-first priority: any hint from a native SDK / ModAPI mod beats bundled
    // "sporecoop.compathub" regardless of registration order; exact beats wildcard within each tier.
    const ScPartFallbackHint* native_exact = nullptr;
    const ScPartFallbackHint* native_wild = nullptr;
    const ScPartFallbackHint* hub_exact = nullptr;
    const ScPartFallbackHint* hub_wild = nullptr;

    for (const auto& entry : r.part_hints) {
        const bool from_hub = is_compathub(entry.owner);
        if (keys_equal(entry.hint.part_key, part_key)) {
            if (!from_hub) {
                native_exact = &entry.hint;
                break;
            }
            if (!hub_exact)
                hub_exact = &entry.hint;
        } else if (key_matches_hint(part_key, entry.hint.part_key)) {
            if (!from_hub) {
                if (!native_wild)
                    native_wild = &entry.hint;
            } else {
                if (!hub_wild)
                    hub_wild = &entry.hint;
            }
        }
    }

    const ScPartFallbackHint* winner =
        native_exact ? native_exact : (native_wild ? native_wild : (hub_exact ? hub_exact : hub_wild));
    if (winner) {
        *out_hint = *winner;
        out_hint->struct_size = static_cast<uint32_t>(sizeof(ScPartFallbackHint));
        return true;
    }
    return false;
}

void part_hint_clear_for_mod(ScModHandle owner)
{
    if (owner == SC_MOD_HANDLE_INVALID)
        return;
    auto& r = reg();
    std::lock_guard<std::mutex> lk(r.mu);
    const size_t before = r.part_hints.size();
    r.part_hints.erase(std::remove_if(r.part_hints.begin(), r.part_hints.end(),
        [owner](const PartHintEntry& e) { return e.owner == owner; }), r.part_hints.end());
    if (r.part_hints.size() != before)
        g_part_hint_count.store(static_cast<uint32_t>(r.part_hints.size()), std::memory_order_release);
}

void clear_mod(ScModHandle owner)
{
    remove_all_for_mod(owner);
    limit_clear_for_mod(owner);
    part_hint_clear_for_mod(owner);
    clear_mod_id(owner);
}

// =========================================================================
// Atomic Session Authority, Net-ID Lookup & Entity Despawn Bridge
// =========================================================================

void set_session_authority(uint32_t role, uint32_t local_peer_id) noexcept
{
    g_session_role.store(role, std::memory_order_release);
    g_local_peer_id.store(local_peer_id, std::memory_order_release);
}

uint32_t session_role_now() noexcept
{
    return g_session_role.load(std::memory_order_acquire);
}

bool is_host_now() noexcept
{
    return g_session_role.load(std::memory_order_acquire) == SC_ROLE_HOST;
}

uint32_t local_peer_id_now() noexcept
{
    return g_local_peer_id.load(std::memory_order_acquire);
}

uint32_t event_peer_id_now() noexcept
{
    const uint32_t pid = g_local_peer_id.load(std::memory_order_acquire);
    return pid == SC_PEER_INVALID ? 0u : pid;
}

void set_net_id_lookup(NetIdLookupFn fn) noexcept
{
    g_net_id_lookup.store(fn, std::memory_order_release);
}

uint32_t net_id_of(void* raw_obj) noexcept
{
    if (!raw_obj)
        return 0xFFFFFFFFu;
    NetIdLookupFn fn = g_net_id_lookup.load(std::memory_order_acquire);
    return fn ? fn(raw_obj) : 0xFFFFFFFFu;
}

void set_entity_despawn_cb(EntityDespawnFn fn) noexcept
{
    g_entity_despawn_cb.store(fn, std::memory_order_release);
}

void notify_entity_despawn(uint32_t net_id) noexcept
{
    if (net_id == 0xFFFFFFFFu)
        return;
    EntityDespawnFn fn = g_entity_despawn_cb.load(std::memory_order_acquire);
    if (fn)
        fn(net_id);
}

void set_d3d_inside_overlay(bool inside) noexcept
{
    g_d3d_overlay_active.store(inside, std::memory_order_release);
}

bool is_d3d_inside_overlay() noexcept
{
    return g_d3d_overlay_active.load(std::memory_order_acquire);
}

void set_creation_transfer_observer(CreationTransferObserverFn fn) noexcept
{
    g_creation_transfer_observer.store(fn, std::memory_order_release);
}

void notify_creation_transfer(uint32_t direction, uint32_t peer_id,
                              const ScResourceKey& creation_key) noexcept
{
    if (creation_key.instance == 0u)
        return;
    CreationTransferObserverFn fn = g_creation_transfer_observer.load(std::memory_order_acquire);
    if (fn)
        fn(direction, peer_id, creation_key);
}

void set_peer_puppet_ext(uint32_t peer_id, const ScPuppetExtState& ext) noexcept
{
    if (peer_id >= kPuppetExtSlots)
        return;

    ScPuppetExtState normalized = ext;
    normalized.struct_size = static_cast<uint32_t>(sizeof(ScPuppetExtState));
    normalized.peer_id = peer_id;
    normalized.valid = 1u;
    normalized._pad[0] = 0u;
    normalized._pad[1] = 0u;
    normalized._pad[2] = 0u;

    std::lock_guard<std::mutex> lk(g_puppet_ext_mu);
    g_puppet_ext[peer_id] = normalized;
    const uint32_t mask = g_has_puppet_ext.load(std::memory_order_relaxed);
    g_has_puppet_ext.store(mask | (1u << peer_id), std::memory_order_release);
}

bool get_peer_puppet_ext(uint32_t peer_id, ScPuppetExtState* out_ext) noexcept
{
    if (!out_ext || peer_id >= kPuppetExtSlots)
        return false;

    const uint32_t mask = g_has_puppet_ext.load(std::memory_order_relaxed);
    if ((mask & (1u << peer_id)) == 0u)
        return false;

    std::lock_guard<std::mutex> lk(g_puppet_ext_mu);
    const ScPuppetExtState& slot = g_puppet_ext[peer_id];
    if (!slot.valid)
        return false;

    *out_ext = slot;
    out_ext->struct_size = static_cast<uint32_t>(sizeof(ScPuppetExtState));
    return true;
}

void clear_peer_puppet_ext(uint32_t peer_id) noexcept
{
    if (peer_id >= kPuppetExtSlots)
        return;

    std::lock_guard<std::mutex> lk(g_puppet_ext_mu);
    g_puppet_ext[peer_id] = ScPuppetExtState{};
    const uint32_t mask = g_has_puppet_ext.load(std::memory_order_relaxed);
    g_has_puppet_ext.store(mask & ~(1u << peer_id), std::memory_order_release);
}

void clear_all_peer_puppet_ext() noexcept
{
    std::lock_guard<std::mutex> lk(g_puppet_ext_mu);
    for (auto& slot : g_puppet_ext)
        slot = ScPuppetExtState{};
    g_has_puppet_ext.store(0u, std::memory_order_release);
}

} // namespace modsdk_hooks
