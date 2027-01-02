// SporeCoop CompatHub - Shared Runtime Context & Modular Shim Contract
//
// Pure C++20 portable header: NO Win32 headers, NO coop_state.h, ONLY standard C++
// headers, sdk/include/sporecoop_mod_sdk.h, and compathub_catalog.h.
//
// Shared across compathub_main.cpp and the 4 modular shim translation units:
//   - compathub_shim_sporeeat.cpp  (compathub::shim_sporeeat)
//   - compathub_shim_editor.cpp    (compathub::shim_editor)
//   - compathub_shim_stages.cpp    (compathub::shim_stages)
//   - compathub_shim_d3d_sys.cpp   (compathub::shim_d3d_sys)
//
// Lifecycle invariants for every shim module:
//   1. init(rt) MUST NOT register hot-path hooks unconditionally (zero idle overhead).
//   2. apply_matches(rt, summary) MUST be idempotent: register only hooks required by
//      (rt.opts.enabled && active_shims), and unregister hooks when disabled or unmatched.
//   3. on_session_change(...) MUST clear per-session caches when in_session == false.
//   4. shutdown(rt) MUST release every hook, subscription, hotkey, HUD line, and
//      autosave_inhibit cleanly so hot-reload/unload leaves zero dangling handles.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "sporecoop_mod_sdk.h"
#include "compathub_catalog.h"

namespace compathub {

// =========================================================================
// 1. Canonical Identifiers, Option Keys & Net Opcodes
// =========================================================================

inline constexpr const char* kCompatHubModId       = "sporecoop.compathub";
inline constexpr const char* kCompatHubVersion     = "1.0.0";
inline constexpr const char* kCompatHubChannelName = "compathub";

// Hook priority contract (modsdk_hooks executes LOWER numeric priorities first):
//   - Native SDK / ModAPI bridge mods run at default priority 0 (or negative pre-hooks).
//   - CompatHub interception hooks run at +500 so native mods ALWAYS execute first and
//     CompatHub acts strictly as a fallback when no native mod handled the event.
//   - CompatHub admin console commands (`compathub ...`) run at -100 before cheat guards.
inline constexpr int32_t kCompatHubFallbackPriority = 500;
inline constexpr int32_t kCompatHubAdminCmdPriority = -100;

// F9 declarative option keys (kept 1:1 with mods/compathub/mod.json).
inline constexpr const char* kOptEnabled              = "enabled";
inline constexpr const char* kOptAutoLimits           = "auto_limits";
inline constexpr const char* kOptAllowForceSave       = "allow_force_save";
inline constexpr const char* kOptAllowNoJoker         = "allow_no_joker";
inline constexpr const char* kOptCheatPolicy          = "cheat_policy";
inline constexpr const char* kOptSporeEatSpainterDds  = "sporeeat_spainter_dds";
inline constexpr const char* kOptSporeEatPuppetPose   = "sporeeat_puppet_pose";
inline constexpr const char* kOptSporeEatWorldObjs    = "sporeeat_world_objs";
inline constexpr const char* kOptSporeEatWorldFiles   = "sporeeat_world_files";
inline constexpr const char* kOptAutosaveGuard        = "autosave_guard";
inline constexpr const char* kOptLaaWarn              = "laa_warn";

// Shared opcodes carried over the "compathub" reliable/unreliable SDK net channel.
enum NetOpcode : uint16_t {
    OP_ACTIVE_SLUGS          = 1u, // UTF-8 CSV of local gameplay slugs for peer diffing
    OP_GA_CHECKPOINT         = 2u, // Host-authoritative GA Act checkpoint sync (#48)
    OP_SPOREEAT_STATE        = 3u, // SporeEat world/env/species state sync (#101)
    OP_SPOREEAT_DDS_ANNOUNCE = 4u  // SporeEat Spainter DDS sheet blob hash64 announcement (#101)
};

// Choice values for CompatHubOptions::cheat_policy (matching mod.json choices[]).
enum CheatPolicy : int32_t {
    CHEAT_POLICY_HOST_ONLY = 0,
    CHEAT_POLICY_ALLOW_ALL = 1,
    CHEAT_POLICY_BLOCK_ALL = 2
};

// =========================================================================
// 2. Shared F9 Option State & Runtime Context
// =========================================================================

struct CompatHubOptions {
    bool    enabled               = true;
    bool    auto_limits           = true;
    bool    allow_force_save      = true;
    bool    allow_no_joker        = true;
    int32_t cheat_policy          = CHEAT_POLICY_HOST_ONLY;
    bool    sporeeat_spainter_dds = true;
    bool    sporeeat_puppet_pose  = true;
    bool    sporeeat_world_objs   = true;
    bool    sporeeat_world_files  = true;
    bool    autosave_guard        = true;
    bool    laa_warn              = true;
};

struct CompatHubRuntime {
    const ScModApi*  api     = nullptr;
    ScModHandle      self    = SC_MOD_HANDLE_INVALID;
    ScChannelId      channel = SC_CHANNEL_ID_INVALID;
    CompatHubOptions opts{};
    MatchSummary     summary{};

    // Live session snapshot maintained by compathub_main.cpp before dispatching shims.
    bool        in_session         = false;
    bool        is_host            = false;
    bool        is_solo            = true;
    uint32_t    local_peer_id      = SC_PEER_INVALID;
    uint32_t    current_stage      = SC_STAGE_NONE;
    uint32_t    current_world_id   = 0u;
    std::string current_world_name;

    // Optional per-shim diagnostic status snippets read by compathub_main.cpp diag_set_context.
    std::string diag_sporeeat;
    std::string diag_editor;
    std::string diag_stages;
    std::string diag_d3d_sys;
    void (*on_diag_dirty)() = nullptr;

    void notify_diag_changed() const
    {
        if (on_diag_dirty)
            on_diag_dirty();
    }

    bool ready() const noexcept
    {
        return api != nullptr && self != SC_MOD_HANDLE_INVALID;
    }

    bool active() const noexcept
    {
        return ready() && opts.enabled;
    }

    bool authoritative() const noexcept
    {
        return is_solo || is_host;
    }

    bool shim_enabled(uint32_t shim_flag) const noexcept
    {
        return active() && has_shim(summary, shim_flag);
    }

    ScHookHandle add_hook(ScHookId hook_id, int32_t priority, ScHookFn fn,
                          void* user = nullptr, ScDestroyFn destroy = nullptr) const
    {
        if (!ready() || !SC_SDK_HAS(api, hook_add))
            return SC_HOOK_HANDLE_INVALID;
        return api->hook_add(self, hook_id, priority, fn, user, destroy);
    }

    void remove_hook(ScHookHandle& handle) const
    {
        if (handle != SC_HOOK_HANDLE_INVALID) {
            if (SC_SDK_HAS(api, hook_remove))
                api->hook_remove(handle);
            handle = SC_HOOK_HANDLE_INVALID;
        }
    }

    int32_t send_to_peer(uint32_t peer_id, uint16_t opcode, const void* data, uint32_t len,
                         uint32_t send_flags = SC_NET_SEND_RELIABLE) const
    {
        if (!ready() || channel == SC_CHANNEL_ID_INVALID || !SC_SDK_HAS(api, net_send_to_peer))
            return SC_ERR_UNSUPPORTED;
        return api->net_send_to_peer(self, channel, peer_id, opcode, data, len, send_flags);
    }

    int32_t send_to_host(uint16_t opcode, const void* data, uint32_t len,
                         uint32_t send_flags = SC_NET_SEND_RELIABLE) const
    {
        if (!ready() || channel == SC_CHANNEL_ID_INVALID || !SC_SDK_HAS(api, net_send_to_host))
            return SC_ERR_UNSUPPORTED;
        return api->net_send_to_host(self, channel, opcode, data, len, send_flags);
    }

    int32_t broadcast(uint16_t opcode, const void* data, uint32_t len,
                      uint32_t send_flags = SC_NET_SEND_RELIABLE) const
    {
        if (!ready() || channel == SC_CHANNEL_ID_INVALID || !SC_SDK_HAS(api, net_broadcast))
            return SC_ERR_UNSUPPORTED;
        return api->net_broadcast(self, channel, opcode, data, len, send_flags);
    }

    void notify(uint32_t notify_kind, const char* utf8_text) const
    {
        if (ready() && utf8_text && SC_SDK_HAS(api, ui_notify))
            api->ui_notify(self, notify_kind, utf8_text);
    }

    void log_msg(uint32_t level, const char* utf8_text) const
    {
        if (ready() && utf8_text && SC_SDK_HAS(api, log))
            api->log(self, level, "%s", utf8_text);
    }
};

// =========================================================================
// 3. Modular Shim Lifecycle Contracts (4 Parallel Implementation TUs)
// =========================================================================

// SporeEat / Spainter / No Man's Spore (#101): DDS blob sync, 20 Hz puppet pose ext,
// world object replication, world-file mirroring, and creation sidecar metadata.
namespace shim_sporeeat {
void init(CompatHubRuntime& rt);
void apply_matches(CompatHubRuntime& rt, const MatchSummary& summary);
void on_tick(CompatHubRuntime& rt, double now_seconds, float dt_seconds);
bool on_net_message(CompatHubRuntime& rt, uint32_t from_peer_id, uint16_t opcode,
                    const uint8_t* data, uint32_t len, uint32_t flags);
void on_session_change(CompatHubRuntime& rt, bool in_session, bool is_host,
                       uint32_t stage, uint32_t world_id);
void shutdown(CompatHubRuntime& rt);
} // namespace shim_sporeeat

// Editor, creation validation/serialization & part fallback hints (DI, SRNS, BP1/BP2,
// Force Save, IPS, ACP, Flora Editors, Pandora's Toolbox, Integrated Integument, ...).
namespace shim_editor {
void init(CompatHubRuntime& rt);
void apply_matches(CompatHubRuntime& rt, const MatchSummary& summary);
void on_tick(CompatHubRuntime& rt, double now_seconds, float dt_seconds);
bool on_net_message(CompatHubRuntime& rt, uint32_t from_peer_id, uint16_t opcode,
                    const uint8_t* data, uint32_t len, uint32_t flags);
void on_session_change(CompatHubRuntime& rt, bool in_session, bool is_host,
                       uint32_t stage, uint32_t world_id);
void shutdown(CompatHubRuntime& rt);
} // namespace shim_editor

// Gameplay stage shims: Molecular/Cell (#103), Creature, Tribe, Civ, Space, Economy,
// Badges (No Joker), Galactic Adventures (Checkpoints #48, Rewards #49, Text #50),
// Cheat Guard, and Save Stripping.
namespace shim_stages {
void init(CompatHubRuntime& rt);
void apply_matches(CompatHubRuntime& rt, const MatchSummary& summary);
void on_tick(CompatHubRuntime& rt, double now_seconds, float dt_seconds);
bool on_net_message(CompatHubRuntime& rt, uint32_t from_peer_id, uint16_t opcode,
                    const uint8_t* data, uint32_t len, uint32_t flags);
void on_session_change(CompatHubRuntime& rt, bool in_session, bool is_host,
                       uint32_t stage, uint32_t world_id);
void shutdown(CompatHubRuntime& rt);
} // namespace shim_stages

// D3D9 coexistence (Ribosome #102, ReShade/DXVK, EatDepth), external autosave guard
// (SporeAutoSave #21, MultipleSaveFiles #29), and 32-bit 4GB LAA memory health monitor.
namespace shim_d3d_sys {
void init(CompatHubRuntime& rt);
void apply_matches(CompatHubRuntime& rt, const MatchSummary& summary);
void on_tick(CompatHubRuntime& rt, double now_seconds, float dt_seconds);
bool on_net_message(CompatHubRuntime& rt, uint32_t from_peer_id, uint16_t opcode,
                    const uint8_t* data, uint32_t len, uint32_t flags);
void on_session_change(CompatHubRuntime& rt, bool in_session, bool is_host,
                       uint32_t stage, uint32_t world_id);
void shutdown(CompatHubRuntime& rt);
} // namespace shim_d3d_sys

} // namespace compathub
