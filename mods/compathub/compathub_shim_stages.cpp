// SporeCoop CompatHub - Gameplay Stage Shims (Creature/Tribe/Civ/Space/GA/Cheats/SaveStrip)
//
// 100% standalone 32-bit SDK v1.1 translation unit (ZERO mods/coop/* includes).
// Registers ONLY hooks required by active matched stage bitflags (zero overhead when vanilla).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_set>

#include "compathub_shims.h"

namespace compathub::shim_stages {

namespace {

constexpr float    kMinGaScale         = 0.001f;
constexpr float    kMaxGaScale         = 200.0f;
constexpr uint32_t kGaCheckpointWireSz = 20u; // action, act_index, inst, type, group
constexpr size_t   kMaxCustomResources = 256u;

struct GaCheckpointRecord {
    bool          valid = false;
    ScResourceKey adv_key{};
    uint32_t      act_index = 0u;
};

struct StagesState {
    CompatHubRuntime* rt    = nullptr;
    bool              alive = false;
    uint32_t          mask  = 0u;

    // Registered hooks (every unique ScHookId registered at most once).
    ScHookHandle h_space_badge      = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_adv_editor_op    = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_adv_checkpoint   = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_adv_goal         = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_adv_reward       = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_space_colony     = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_space_terraform  = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_space_tool       = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_resource_reg     = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_diplomacy_delta  = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_space_trade      = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_npc_lifecycle    = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_creature_social  = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_tribe_command    = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_tribe_food       = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_civ_city         = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_civ_vehicle      = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_damage_generic   = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_transaction      = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_cheat_command    = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_save_strip_obj   = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_save_strip_key   = SC_HOOK_HANDLE_INVALID;

    // Per-session state & telemetry.
    GaCheckpointRecord            ga_ckpt{};
    std::unordered_set<uint32_t>  custom_resources;
    uint32_t joker_suppressed   = 0u;
    uint32_t ga_scales_clamped  = 0u;
    uint32_t ga_ckpt_synced     = 0u;
    uint32_t ga_goals_seen      = 0u;
    uint32_t ga_rewards_seen    = 0u;
    uint32_t space_colonies     = 0u;
    uint32_t space_tools        = 0u;
    uint32_t civ_oob_allowed    = 0u;
    uint32_t cheats_blocked     = 0u;
    uint32_t cheats_observed    = 0u;
    uint32_t save_strips_seen   = 0u;
};

StagesState g;

uint32_t read_u32_le(const uint8_t* p) noexcept
{
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void write_u32_le(uint8_t* p, uint32_t v) noexcept
{
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

bool keys_equal(const ScResourceKey& a, const ScResourceKey& b) noexcept
{
    return a.instance == b.instance && a.type == b.type && a.group == b.group;
}

bool iequals_cmd_or_ns(const char* str, const char* stem) noexcept
{
    if (!str || !stem)
        return false;
    while (*stem) {
        char a = *str++;
        char b = *stem++;
        if (a >= 'A' && a <= 'Z')
            a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = static_cast<char>(b - 'A' + 'a');
        if (a != b)
            return false;
    }
    return *str == '\0' || *str == '.';
}

void update_diag(CompatHubRuntime& rt)
{
    char buf[224] = {};
    std::snprintf(
        buf, sizeof(buf),
        "mask=0x%X joker=%u ga(scl=%u,ckpt=%u,goal=%u,rew=%u) sp(col=%u,res=%zu) civ_oob=%u cheat=%u/%u strip=%u",
        static_cast<unsigned>(g.mask),
        static_cast<unsigned>(g.joker_suppressed),
        static_cast<unsigned>(g.ga_scales_clamped),
        static_cast<unsigned>(g.ga_ckpt_synced),
        static_cast<unsigned>(g.ga_goals_seen),
        static_cast<unsigned>(g.ga_rewards_seen),
        static_cast<unsigned>(g.space_colonies),
        g.custom_resources.size(),
        static_cast<unsigned>(g.civ_oob_allowed),
        static_cast<unsigned>(g.cheats_blocked),
        static_cast<unsigned>(g.cheats_observed),
        static_cast<unsigned>(g.save_strips_seen));
    rt.diag_stages = buf;
    rt.notify_diag_changed();
}

// ---- Space Badge (No Joker) ----

ScHookResult SC_CDECL on_space_badge(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvSpaceBadge*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvSpaceBadge))
        return SC_HOOK_CONTINUE;

    // Fallback law (+500): if Joker lock was already cleared by an earlier native mod, leave untouched.
    if (ev->is_joker_lock == 0u)
        return SC_HOOK_CONTINUE;

    // Gate No Joker lock suppression strictly on the active non-yielded #89 no-joker-badge shim.
    if ((g.mask & SHIM_NO_JOKER) != 0u && (g.mask & SHIM_SPACE_BADGE) != 0u && g.rt->opts.allow_no_joker) {
        ev->is_joker_lock = 0u;
        g.joker_suppressed++;
        update_diag(*g.rt);
        return SC_HOOK_MODIFIED;
    }
    return SC_HOOK_CONTINUE;
}

// ---- Galactic Adventures ----

ScHookResult SC_CDECL on_adv_editor_op(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvAdvEditorOp*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvAdvEditorOp))
        return SC_HOOK_CONTINUE;

    if (ev->op_kind == 2u || !std::isfinite(ev->scale) || ev->scale < kMinGaScale || ev->scale > kMaxGaScale) {
        const float orig = ev->scale;
        const float clamped = std::isfinite(orig) ? std::clamp(orig, kMinGaScale, kMaxGaScale) : 1.0f;
        if (clamped != orig || !std::isfinite(orig)) {
            ev->scale = clamped;
            g.ga_scales_clamped++;
            update_diag(*g.rt);
            return SC_HOOK_MODIFIED;
        }
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_adv_checkpoint(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvAdvCheckpoint*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvAdvCheckpoint))
        return SC_HOOK_CONTINUE;

    CompatHubRuntime& rt = *g.rt;
    if (rt.authoritative() || ev->is_host != 0u) {
        g.ga_ckpt.valid = true;
        g.ga_ckpt.adv_key = ev->adventure_key;
        g.ga_ckpt.act_index = ev->act_index;
        if (rt.in_session && rt.is_host) {
            uint8_t pkt[kGaCheckpointWireSz] = {};
            write_u32_le(pkt + 0u, ev->action);
            write_u32_le(pkt + 4u, ev->act_index);
            write_u32_le(pkt + 8u, ev->adventure_key.instance);
            write_u32_le(pkt + 12u, ev->adventure_key.type);
            write_u32_le(pkt + 16u, ev->adventure_key.group);
            rt.broadcast(OP_GA_CHECKPOINT, pkt, kGaCheckpointWireSz, SC_NET_SEND_RELIABLE);
            g.ga_ckpt_synced++;
            update_diag(rt);
        }
        return SC_HOOK_CONTINUE;
    }

    // Guest restore: align act index with Host-authoritative checkpoint if present.
    if (ev->action == 1u && g.ga_ckpt.valid && keys_equal(g.ga_ckpt.adv_key, ev->adventure_key) &&
        ev->act_index != g.ga_ckpt.act_index) {
        ev->act_index = g.ga_ckpt.act_index;
        g.ga_ckpt_synced++;
        update_diag(rt);
        return SC_HOOK_MODIFIED;
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_adv_goal(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvAdvGoal*>(raw_ev);
    if (ev->struct_size >= sizeof(ScEvAdvGoal))
        g.ga_goals_seen++;
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_adv_reward(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvAdvReward*>(raw_ev);
    if (ev->struct_size >= sizeof(ScEvAdvReward))
        g.ga_rewards_seen++;
    return SC_HOOK_CONTINUE;
}

// ---- Space Stage & Economy ----

ScHookResult SC_CDECL on_space_colony(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvSpaceColony*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvSpaceColony))
        return SC_HOOK_CONTINUE;

    g.space_colonies++;
    if (ev->action == 0u && g.rt->summary.effective_limits[SC_LIMIT_COLONIES] > 3u && ev->allow_t0_colony == 0u) {
        ev->allow_t0_colony = 1u;
        update_diag(*g.rt);
        return SC_HOOK_MODIFIED;
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_space_terraform(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvSpaceTerraform*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvSpaceTerraform))
        return SC_HOOK_CONTINUE;

    bool fixed = false;
    if (!std::isfinite(ev->temp_delta)) {
        ev->temp_delta = 0.0f;
        fixed = true;
    }
    if (!std::isfinite(ev->atmo_delta)) {
        ev->atmo_delta = 0.0f;
        fixed = true;
    }
    return fixed ? SC_HOOK_MODIFIED : SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_space_tool_use(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvSpaceToolUse*>(raw_ev);
    if (ev->struct_size >= sizeof(ScEvSpaceToolUse))
        g.space_tools++;
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_resource_register(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvResourceRegister*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvResourceRegister))
        return SC_HOOK_CONTINUE;

    if (ev->resource_id != 0u && g.custom_resources.size() < kMaxCustomResources) {
        if (g.custom_resources.insert(ev->resource_id).second)
            update_diag(*g.rt);
    }
    if (ev->base_value < 0) {
        ev->base_value = 0;
        return SC_HOOK_MODIFIED;
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_diplomacy_delta(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvDiplomacyDelta*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvDiplomacyDelta))
        return SC_HOOK_CONTINUE;
    if (!std::isfinite(ev->delta)) {
        ev->delta = 0.0f;
        return SC_HOOK_MODIFIED;
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_space_trade(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvSpaceTrade*>(raw_ev);
    if (ev->struct_size >= sizeof(ScEvSpaceTrade) && ev->resource_id != 0u &&
        g.custom_resources.size() < kMaxCustomResources) {
        if (g.custom_resources.insert(ev->resource_id).second)
            update_diag(*g.rt);
    }
    return SC_HOOK_CONTINUE;
}

// ---- Creature, Tribe & Civ Stage Overhauls ----

ScHookResult SC_CDECL on_npc_lifecycle(void* /*user*/, ScHookId /*hook_id*/, void* /*raw_ev*/)
{
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_creature_social(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvCreatureSocialResult*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvCreatureSocialResult))
        return SC_HOOK_CONTINUE;
    if (!std::isfinite(ev->dna_reward)) {
        ev->dna_reward = 0.0f;
        return SC_HOOK_MODIFIED;
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_tribe_command(void* /*user*/, ScHookId /*hook_id*/, void* /*raw_ev*/)
{
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_tribe_food(void* /*user*/, ScHookId /*hook_id*/, void* /*raw_ev*/)
{
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_civ_city(void* /*user*/, ScHookId /*hook_id*/, void* /*raw_ev*/)
{
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_civ_vehicle_spawn(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvCivVehicleSpawn*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvCivVehicleSpawn))
        return SC_HOOK_CONTINUE;

    // Fallback law (+500): respect an earlier native SDK mod that already permitted out-of-bounds spawn.
    if (ev->allow_out_of_bounds != 0u)
        return SC_HOOK_CONTINUE;

    // Allow Host-side Civ-Insanity / expanded-city vehicle spawns strictly past vanilla 0..9 bounds
    // while preserving Guest AI suppression (BUG-1478) and Rivals guest-city protection (BUG-1581).
    if (g.rt->summary.effective_limits[SC_LIMIT_CITIES] > 10u &&
        ev->is_host != 0u &&
        ev->city_index >= 10u &&
        ev->city_index != 0xFFFFFFFFu) {
        ev->allow_out_of_bounds = 1u;
        g.civ_oob_allowed++;
        update_diag(*g.rt);
        return SC_HOOK_MODIFIED;
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_damage_generic(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvDamageGeneric*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvDamageGeneric))
        return SC_HOOK_CONTINUE;
    if (!std::isfinite(ev->damage) || ev->damage < 0.0f) {
        ev->damage = 0.0f;
        return SC_HOOK_MODIFIED;
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_transaction(void* /*user*/, ScHookId /*hook_id*/, void* /*raw_ev*/)
{
    return SC_HOOK_CONTINUE;
}

// ---- Cheat Guard ----

ScHookResult SC_CDECL on_cheat_guard(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvCheatCommand*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvCheatCommand) || !ev->command || !*ev->command)
        return SC_HOOK_CONTINUE;

    // Never interfere with SporeCoop's own console commands or CompatHub diagnostics.
    if (iequals_cmd_or_ns(ev->command, "coop") || iequals_cmd_or_ns(ev->command, "compathub") ||
        iequals_cmd_or_ns(ev->command, "sk")) {
        return SC_HOOK_CONTINUE;
    }

    CompatHubRuntime& rt = *g.rt;
    g.cheats_observed++;
    if (!rt.in_session)
        return SC_HOOK_CONTINUE;

    const int32_t policy = rt.opts.cheat_policy;
    if (policy == CHEAT_POLICY_HOST_ONLY) {
        if (!rt.is_host || ev->is_host == 0u || ev->is_remote != 0u) {
            g.cheats_blocked++;
            std::string msg = std::string("CompatHub: cheat '") + ev->command + "' is Host-Only in co-op.";
            rt.notify(SC_NOTIFY_WARN, msg.c_str());
            update_diag(rt);
            return SC_HOOK_BLOCK;
        }
    } else if (policy == CHEAT_POLICY_BLOCK_ALL) {
        g.cheats_blocked++;
        std::string msg = std::string("CompatHub: cheat '") + ev->command + "' blocked by session policy.";
        rt.notify(SC_NOTIFY_WARN, msg.c_str());
        update_diag(rt);
        return SC_HOOK_BLOCK;
    } else if (policy == CHEAT_POLICY_ALLOW_ALL) {
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_INFO, "compathub.stages: allowed mod cheat '%s' (peer=%u)",
                        ev->command, static_cast<unsigned>(ev->peer_id));
        }
    }

    update_diag(rt);
    return SC_HOOK_CONTINUE;
}

// ---- Save Strip Hygiene ----

ScHookResult SC_CDECL on_save_strip_obj(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvSaveStripObj*>(raw_ev);
    if (ev->struct_size >= sizeof(ScEvSaveStripObj))
        g.save_strips_seen++;
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_save_strip_key(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvSaveStripKey*>(raw_ev);
    if (ev->struct_size >= sizeof(ScEvSaveStripKey))
        g.save_strips_seen++;
    return SC_HOOK_CONTINUE;
}

void sync_hook(CompatHubRuntime& rt, ScHookHandle& handle, bool want, ScHookId id,
               int32_t priority, ScHookFn fn)
{
    if (want) {
        if (handle == SC_HOOK_HANDLE_INVALID)
            handle = rt.add_hook(id, priority, fn);
    } else {
        rt.remove_hook(handle);
    }
}

} // namespace

void init(CompatHubRuntime& rt)
{
    g = StagesState{};
    g.rt = &rt;
    g.alive = true;
    rt.diag_stages.clear();
}

void apply_matches(CompatHubRuntime& rt, const MatchSummary& summary)
{
    g.rt = &rt;
    constexpr uint32_t kStageShimMask =
        SHIM_CREATURE_STAGE | SHIM_TRIBE_STAGE | SHIM_CIV_STAGE |
        SHIM_SPACE_STAGE | SHIM_SPACE_ECONOMY | SHIM_SPACE_BADGE |
        SHIM_NO_JOKER | SHIM_GA_STAGE | SHIM_CHEAT_GUARD | SHIM_SAVE_STRIP;

    const uint32_t active_mask = rt.active() ? (summary.active_shims & kStageShimMask) : 0u;
    g.mask = active_mask;

    // Gate SC_HOOK_SPACE_BADGE No Joker suppression strictly on SHIM_NO_JOKER (#89 no-joker-badge)
    // AND non-yielded SHIM_SPACE_BADGE so unrelated profiles (#41 RattlerSPORE, #46 Grox, #49)
    // never suppress Joker lock.
    const bool want_no_joker = (active_mask & SHIM_NO_JOKER) != 0u &&
                               (active_mask & SHIM_SPACE_BADGE) != 0u;
    const bool want_ga       = (active_mask & SHIM_GA_STAGE) != 0u;
    const bool want_space    = (active_mask & SHIM_SPACE_STAGE) != 0u;
    const bool want_econ     = (active_mask & SHIM_SPACE_ECONOMY) != 0u;
    const bool want_creature = (active_mask & SHIM_CREATURE_STAGE) != 0u;
    const bool want_tribe    = (active_mask & SHIM_TRIBE_STAGE) != 0u;
    const bool want_civ      = (active_mask & SHIM_CIV_STAGE) != 0u;
    const bool want_cheat    = (active_mask & SHIM_CHEAT_GUARD) != 0u;
    const bool want_strip    = (active_mask & SHIM_SAVE_STRIP) != 0u;

    sync_hook(rt, g.h_space_badge,     want_no_joker,              SC_HOOK_SPACE_BADGE,            kCompatHubFallbackPriority, &on_space_badge);
    sync_hook(rt, g.h_adv_editor_op,   want_ga,                    SC_HOOK_ADV_EDITOR_OP,          kCompatHubFallbackPriority, &on_adv_editor_op);
    sync_hook(rt, g.h_adv_checkpoint,  want_ga,                    SC_HOOK_ADV_CHECKPOINT,         kCompatHubFallbackPriority, &on_adv_checkpoint);
    sync_hook(rt, g.h_adv_goal,        want_ga,                    SC_HOOK_ADV_GOAL,               kCompatHubFallbackPriority, &on_adv_goal);
    sync_hook(rt, g.h_adv_reward,      want_ga,                    SC_HOOK_ADV_REWARD,             kCompatHubFallbackPriority, &on_adv_reward);
    sync_hook(rt, g.h_space_colony,    want_space,                 SC_HOOK_SPACE_COLONY,           kCompatHubFallbackPriority, &on_space_colony);
    sync_hook(rt, g.h_space_terraform, want_space,                 SC_HOOK_SPACE_TERRAFORM,        kCompatHubFallbackPriority, &on_space_terraform);
    sync_hook(rt, g.h_space_tool,      want_space,                 SC_HOOK_SPACE_TOOL_USE,         kCompatHubFallbackPriority, &on_space_tool_use);
    sync_hook(rt, g.h_resource_reg,    want_econ,                  SC_HOOK_RESOURCE_REGISTER,      kCompatHubFallbackPriority, &on_resource_register);
    sync_hook(rt, g.h_diplomacy_delta, want_econ,                  SC_HOOK_DIPLOMACY_DELTA,        kCompatHubFallbackPriority, &on_diplomacy_delta);
    sync_hook(rt, g.h_space_trade,     want_econ,                  SC_HOOK_SPACE_TRADE,            kCompatHubFallbackPriority, &on_space_trade);
    sync_hook(rt, g.h_npc_lifecycle,   want_creature,              SC_HOOK_NPC_LIFECYCLE,          kCompatHubFallbackPriority, &on_npc_lifecycle);
    sync_hook(rt, g.h_creature_social, want_creature,              SC_HOOK_CREATURE_SOCIAL_RESULT, kCompatHubFallbackPriority, &on_creature_social);
    sync_hook(rt, g.h_tribe_command,   want_tribe,                 SC_HOOK_TRIBE_COMMAND,          kCompatHubFallbackPriority, &on_tribe_command);
    sync_hook(rt, g.h_tribe_food,      want_tribe,                 SC_HOOK_TRIBE_FOOD_DELTA,       kCompatHubFallbackPriority, &on_tribe_food);
    sync_hook(rt, g.h_civ_city,        want_civ,                   SC_HOOK_CIV_CITY_EVENT,         kCompatHubFallbackPriority, &on_civ_city);
    sync_hook(rt, g.h_civ_vehicle,     want_civ,                   SC_HOOK_CIV_VEHICLE_SPAWN,      kCompatHubFallbackPriority, &on_civ_vehicle_spawn);
    sync_hook(rt, g.h_damage_generic,  want_creature || want_tribe || want_civ,
              SC_HOOK_DAMAGE_GENERIC, kCompatHubFallbackPriority, &on_damage_generic);
    sync_hook(rt, g.h_transaction,     want_tribe || want_civ || want_econ,
              SC_HOOK_TRANSACTION, kCompatHubFallbackPriority, &on_transaction);
    sync_hook(rt, g.h_cheat_command,   want_cheat,                 SC_HOOK_CHEAT_COMMAND,          kCompatHubFallbackPriority, &on_cheat_guard);
    sync_hook(rt, g.h_save_strip_obj,  want_strip,                 SC_HOOK_SAVE_STRIP_OBJ,         kCompatHubFallbackPriority, &on_save_strip_obj);
    sync_hook(rt, g.h_save_strip_key,  want_strip,                 SC_HOOK_SAVE_STRIP_KEY,         kCompatHubFallbackPriority, &on_save_strip_key);

    if (active_mask != 0u) {
        update_diag(rt);
    } else {
        rt.diag_stages.clear();
        rt.notify_diag_changed();
    }
}

void on_tick(CompatHubRuntime& /*rt*/, double /*now_seconds*/, float /*dt_seconds*/)
{
}

bool on_net_message(CompatHubRuntime& rt, uint32_t from_peer_id, uint16_t opcode,
                    const uint8_t* data, uint32_t len, uint32_t /*flags*/)
{
    if (!g.alive || opcode != OP_GA_CHECKPOINT)
        return false;
    if (!rt.active() || (g.mask & SHIM_GA_STAGE) == 0u)
        return true;

    if (from_peer_id == SC_PEER_HOST && data && len >= kGaCheckpointWireSz) {
        g.ga_ckpt.valid = true;
        g.ga_ckpt.act_index = read_u32_le(data + 4u);
        g.ga_ckpt.adv_key.instance = read_u32_le(data + 8u);
        g.ga_ckpt.adv_key.type = read_u32_le(data + 12u);
        g.ga_ckpt.adv_key.group = read_u32_le(data + 16u);
        g.ga_ckpt_synced++;
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_INFO,
                        "compathub.stages: synced Host GA checkpoint act=%u adv=0x%08X",
                        static_cast<unsigned>(g.ga_ckpt.act_index),
                        static_cast<unsigned>(g.ga_ckpt.adv_key.instance));
        }
        update_diag(rt);
    }
    return true;
}

void on_session_change(CompatHubRuntime& rt, bool in_session, bool /*is_host*/,
                       uint32_t /*stage*/, uint32_t /*world_id*/)
{
    if (!in_session) {
        g.ga_ckpt = GaCheckpointRecord{};
        g.custom_resources.clear();
        if (g.mask != 0u)
            update_diag(rt);
    }
}

void shutdown(CompatHubRuntime& rt)
{
    g.alive = false;
    rt.remove_hook(g.h_space_badge);
    rt.remove_hook(g.h_adv_editor_op);
    rt.remove_hook(g.h_adv_checkpoint);
    rt.remove_hook(g.h_adv_goal);
    rt.remove_hook(g.h_adv_reward);
    rt.remove_hook(g.h_space_colony);
    rt.remove_hook(g.h_space_terraform);
    rt.remove_hook(g.h_space_tool);
    rt.remove_hook(g.h_resource_reg);
    rt.remove_hook(g.h_diplomacy_delta);
    rt.remove_hook(g.h_space_trade);
    rt.remove_hook(g.h_npc_lifecycle);
    rt.remove_hook(g.h_creature_social);
    rt.remove_hook(g.h_tribe_command);
    rt.remove_hook(g.h_tribe_food);
    rt.remove_hook(g.h_civ_city);
    rt.remove_hook(g.h_civ_vehicle);
    rt.remove_hook(g.h_damage_generic);
    rt.remove_hook(g.h_transaction);
    rt.remove_hook(g.h_cheat_command);
    rt.remove_hook(g.h_save_strip_obj);
    rt.remove_hook(g.h_save_strip_key);
    g.ga_ckpt = GaCheckpointRecord{};
    g.custom_resources.clear();
    g.mask = 0u;
    g.rt = nullptr;
    rt.diag_stages.clear();
}

} // namespace compathub::shim_stages
