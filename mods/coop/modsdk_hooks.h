// Ultra-slim, zero-cycle internal hook dispatcher, limit-guard registry, and part-fallback
// hint table included by gameplay translation units (game.cpp, cellsync.cpp, tribe.cpp,
// civ.cpp, spacecoop.cpp, adventure.cpp, creations.cpp, ...).
//
// Architectural invariant: this header MUST depend ONLY on standard C++ headers and
// sdk/include/sporecoop_mod_sdk.h (never coop_state.h, net/*, game.h, etc.) so gameplay TUs
// can dispatch SDK hooks and query modded caps without introducing dependency cycles.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "sporecoop_mod_sdk.h"

namespace modsdk_hooks {

// Atomic listener counts per hook ID for single-branch fast-path idle checks.
extern std::atomic<uint32_t> g_hook_counts[SC_HOOK_COUNT];
extern std::atomic<uint32_t> g_limit_effective[SC_LIMIT_COUNT];
extern std::atomic<uint32_t> g_part_hint_count;

inline bool has_hooks(ScHookId id) noexcept
{
    const uint32_t idx = static_cast<uint32_t>(id);
    if (idx == 0u || idx >= static_cast<uint32_t>(SC_HOOK_COUNT))
        return false;
    return g_hook_counts[idx].load(std::memory_order_relaxed) != 0u;
}

// Dispatch event_data to all listeners registered on `id` in ascending priority order
// (tie-broken by registration order). Snapshot-based so callbacks may safely add/remove
// hooks or re-enter dispatch() without deadlocking or corrupting iteration.
ScHookResult dispatch(ScHookId id, void* event_data);

// Register a hook callback owned by `owner`. Lower `priority` runs first (e.g. -100 pre,
// 0 normal, +100 post). On success (return != SC_HOOK_HANDLE_INVALID), ownership of
// (user, destroy) transfers to the dispatcher and destroy(user) is invoked exactly once
// outside internal locks when the hook is removed or cleared.
ScHookHandle add(ScModHandle owner, ScHookId id, int32_t priority,
                 ScHookFn fn, void* user, ScDestroyFn destroy);

// Remove a single hook by handle. Returns true if found and removed.
bool remove(ScHookHandle h);

// Remove all hooks owned by `owner` (invoking destroy(user) outside locks).
void remove_all_for_mod(ScModHandle owner);

// Remove all hooks, limit requests, part hints, and mod ID attributions (shutdown / tests).
void clear_all();

// Associate a human-readable mod ID string with `owner` for VEH crash attribution.
void set_mod_id(ScModHandle owner, const char* mod_id);
void clear_mod_id(ScModHandle owner);

// Lock-free thread-local crash attribution: returns the canonical mod ID of the callback
// currently executing on this thread, or nullptr when outside any mod hook callback.
const char* active_callback_mod_id() noexcept;

// ---- Limit-Guard Registry (queried by gameplay TUs for modded caps) ----

uint32_t limit_default(ScLimitKind kind) noexcept;
uint32_t limit_ceiling(ScLimitKind kind) noexcept;

// Request a raised cap for `kind` on behalf of `owner` (0 clears this owner's request).
// Effective cap is max(default, max over active mod requests clamped to ceiling).
uint32_t limit_request(ScModHandle owner, ScLimitKind kind, uint32_t requested_cap);

inline uint32_t limit_effective(ScLimitKind kind) noexcept
{
    const uint32_t idx = static_cast<uint32_t>(kind);
    if (idx >= static_cast<uint32_t>(SC_LIMIT_COUNT))
        return 0u;
    return g_limit_effective[idx].load(std::memory_order_relaxed);
}

void limit_clear_for_mod(ScModHandle owner);

// ---- Part-Fallback Hint Registry (queried by creations.cpp / partprops) ----

inline bool part_hint_has_any() noexcept
{
    return g_part_hint_count.load(std::memory_order_relaxed) != 0u;
}

bool part_hint_add(ScModHandle owner, const ScPartFallbackHint& hint);
bool part_hint_lookup(const ScResourceKey& part_key, ScPartFallbackHint* out_hint);
void part_hint_clear_for_mod(ScModHandle owner);

// Convenience teardown removing hooks, limits, part hints, and mod ID for an unloading mod.
void clear_mod(ScModHandle owner);

// ---- Atomic Session Authority, Net-ID Lookup & Entity Despawn Bridge ----
// Allows low-level gameplay TUs (game.cpp, modes.cpp, tribe.cpp, world.cpp) to query
// accurate session host/guest authority and replicated net_id without introducing header cycles.

void set_session_authority(uint32_t role, uint32_t local_peer_id) noexcept;
uint32_t session_role_now() noexcept;
bool is_host_now() noexcept;
uint32_t local_peer_id_now() noexcept;
uint32_t event_peer_id_now() noexcept;

using NetIdLookupFn = uint32_t (*)(void* raw_obj);
void set_net_id_lookup(NetIdLookupFn fn) noexcept;
uint32_t net_id_of(void* raw_obj) noexcept;

using EntityDespawnFn = void (*)(uint32_t net_id);
void set_entity_despawn_cb(EntityDespawnFn fn) noexcept;
void notify_entity_despawn(uint32_t net_id) noexcept;

// ---- SDK v1.1: D3D9 Overlay Depth Flag & Creation Transfer Observer Bridge ----
// Zero-cycle atomic bridges so d3d9/UI overlay and creations.cpp can coordinate with
// modsdk.cpp without introducing header or TU dependency cycles.

void set_d3d_inside_overlay(bool inside) noexcept;
bool is_d3d_inside_overlay() noexcept;

// direction: 0 = outbound send/broadcast, 1 = inbound receive/apply.
using CreationTransferObserverFn = void (*)(uint32_t direction, uint32_t peer_id,
                                            const ScResourceKey& creation_key);
void set_creation_transfer_observer(CreationTransferObserverFn fn) noexcept;
void notify_creation_transfer(uint32_t direction, uint32_t peer_id,
                              const ScResourceKey& creation_key) noexcept;

// ---- SDK v1.1: Peer Puppet Extended State Cache (peers 0..7) ----
// Zero-cycle, thread-safe peer puppet-ext cache with a relaxed atomic fast-path so
// gameplay pose updates incur zero mutex contention when no puppet ext state is active.

void set_peer_puppet_ext(uint32_t peer_id, const ScPuppetExtState& ext) noexcept;
bool get_peer_puppet_ext(uint32_t peer_id, ScPuppetExtState* out_ext) noexcept;
void clear_peer_puppet_ext(uint32_t peer_id) noexcept;
void clear_all_peer_puppet_ext() noexcept;

} // namespace modsdk_hooks
