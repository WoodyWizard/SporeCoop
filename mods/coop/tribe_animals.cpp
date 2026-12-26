#include "tribe.h"
#include "tribe_internal.h"
#include "tribe_rivals.h"
#include "tribe_rivals_logic.h"
#include "party_difficulty.h"
#include "tribe_logic.h"
#include "wire/tribe_cmd.h"
#include "wire/tribe_anim.h"
#include "call_guard.h"
#include "lifecycle.h"
#include "mirror_registry.h"
#include "player_life.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "civ.h"
#include "coop_ui.h"
#include "creations.h"
#include "creature_rivals.h"
#include "effects.h"
#include "fixes.h"
#include "game.h"
#include "gamefixes.h"
#include "history.h"
#include "history_logic.h"
#include "i18n.h"
#include "modes.h"
#include "npc.h"
#include "savestrip.h"
#include "settings.h"
#include "social.h"
#include "sporekit_game.hpp"
#include "wsync.h"
#include "net/validate.h"

using skg::thiscall;
using skg::vcall;

namespace tribe {

struct TrapOwnerRec {
    void* tribe = nullptr;
    uint32_t tribe_serial = 0;
    uint32_t trap_serial = 0;
    double at = 0.0;
};
static std::unordered_map<void*, TrapOwnerRec> g_trap_owners;
static std::vector<game::LiveRef> g_guest_trap_proxies;

std::vector<RecentTribeEvent> g_recent_fireworks;
std::vector<RecentTribeEvent> g_recent_gift_drops;

struct PendingFishSpawn {
    net::Vec3 pos{};
    double trigger_at = 0.0;
    bool spawned = false;
};
static std::vector<PendingFishSpawn> g_pending_fish_spawns;

struct BeastmasterState {
    std::vector<game::LiveRef> animals;
    game::LiveRef chief;
    game::LiveRef tribe;
    double expires_at = 0.0;
};
static BeastmasterState g_beastmaster[8];
struct PendingBmUnenchant {
    game::LiveRef animal;
    game::LiveRef tribe;
};
static std::vector<PendingBmUnenchant> g_pending_bm_unenchant;
static std::vector<game::LiveRef> g_pending_bm_chief_fx;
static bool g_bm_unenchant_queued = false;
static bool g_traps_had_any = false;
static std::vector<net::Vec3> g_pending_fish_tasks;
static bool g_fish_task_queued = false;

static void* g_bm_stashed_ui = nullptr;
static std::vector<void*> g_bm_stashed_host;
static float g_bm_stashed_timer = 0.0f;

// P1-27: Temporary TribeUI+0x94..+0x98 vector swap state for non-Host Rival SOCIAL_BAND_Activate.
struct BmBandSwapState {
    void* ui = nullptr;
    void** orig_begin = nullptr;
    void** orig_end = nullptr;
};
static BmBandSwapState g_bm_band_swap;

static void undo_bm_band_swap(void* ui, uintptr_t)
{
    if (!ui || ui != g_bm_band_swap.ui)
        return;
    if (skg::readable((const uint8_t*)ui + 0x94, 8)) {
        F<void**>(ui, 0x94) = g_bm_band_swap.orig_begin;
        F<void**>(ui, 0x98) = g_bm_band_swap.orig_end;
    }
    g_bm_band_swap = BmBandSwapState{};
}

static void undo_bm_ui_stash(void* ui, uintptr_t)
{
    if (!ui || ui != g_bm_stashed_ui)
        return;
    g_bm_stashed_ui = nullptr;
    if (skg::readable(ui, 0x1A4)) {
        void** new_b = F<void**>(ui, 0x94);
        void** new_e = F<void**>(ui, 0x98);
        if (new_b && new_e && new_e > new_b && (size_t)(new_e - new_b) <= 64 &&
            skg::readable(new_b, (size_t)(new_e - new_b) * sizeof(void*))) {
            for (void** it = new_b; it < new_e; ++it) {
                if (*it && vtable_ok(*it, 0x08))
                    vcall<void>(*it, 1);
                *it = nullptr;
            }
            F<void**>(ui, 0x98) = new_b;
        }
        void** cur_b = F<void**>(ui, 0x94);
        void** cur_cap = F<void**>(ui, 0x9C);
        if (cur_b && cur_cap && (size_t)(cur_cap - cur_b) >= g_bm_stashed_host.size()) {
            for (size_t i = 0; i < g_bm_stashed_host.size(); i++)
                cur_b[i] = g_bm_stashed_host[i];
            F<void**>(ui, 0x98) = cur_b + g_bm_stashed_host.size();
        }
        F<float>(ui, 0x1A0) = g_bm_stashed_timer;
    }
    g_bm_stashed_host.clear();
    g_bm_stashed_timer = 0.0f;
}

LIFECYCLE_STATE(
    "tribe.rivals_abilities_state", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        // BUG-1998: LIFECYCLE_STATE resets must stay pure mod state (no game calls; may run inside g_sess.update()
        // or after world teardown). Live trap proxies are destroyed in on_session_end() (needs_game = true, order -50).
        g_social_snaps.clear();
        g_live_together_soc_idx = tribe_logic::kNoSocialSession;
        g_trap_owners.clear();
        g_guest_trap_proxies.clear();
        g_recent_fireworks.clear();
        g_recent_gift_drops.clear();
        g_pending_fish_spawns.clear();
        g_pending_fish_tasks.clear();
        g_fish_task_queued = false;
        g_traps_had_any = false;
        for (auto& b : g_beastmaster)
            b = BeastmasterState{};
        g_pending_bm_unenchant.clear();
        g_pending_bm_chief_fx.clear();
        g_bm_unenchant_queued = false;
        g_bm_stashed_ui = nullptr;
        g_bm_stashed_host.clear();
        g_bm_stashed_timer = 0.0f;
        g_bm_band_swap = BmBandSwapState{};
    },
    []() -> size_t {
        size_t bm_n = g_pending_bm_unenchant.size() + g_pending_bm_chief_fx.size();
        for (const auto& b : g_beastmaster)
            bm_n += b.animals.size();
        return g_social_snaps.size() + g_trap_owners.size() + g_guest_trap_proxies.size() +
               g_recent_fireworks.size() + g_recent_gift_drops.size() + g_pending_fish_spawns.size() +
               g_pending_fish_tasks.size() + bm_n;
    });

static void flush_bm_unenchant_task(void*);

// Pass 3 TC-12: Pure mod-state drain of a departing player's active Beastmaster animals & chief aura VFX into
// deferred unenchant queues (zero native calls, safe in PLAYER_STATE inside g_sess.update()).
static void drain_beastmaster_state_pure(uint8_t id)
{
    if (id >= 8)
        return;
    auto& bm = g_beastmaster[id];
    (void)tribe_logic::drain_beastmaster_leave_refs(bm.animals, bm.chief, bm.tribe, g_pending_bm_unenchant,
                                                    g_pending_bm_chief_fx);
    bm = BeastmasterState{};
}

LIFECYCLE_HOOK(
    "tribe.beastmaster_leave", lifecycle::kPlayerLeave, -10,
    [](const lifecycle::Ctx& c) {
        drain_beastmaster_state_pure(c.player);
        if (is_host() && H && !g_bm_unenchant_queued &&
            (!g_pending_bm_unenchant.empty() || !g_pending_bm_chief_fx.empty())) {
            g_bm_unenchant_queued = true;
            H->run_outside_frame(flush_bm_unenchant_task, nullptr);
        }
    },
    true);

PLAYER_STATE(
    "tribe.beastmaster",
    [](uint8_t id) { drain_beastmaster_state_pure(id); },
    [](uint8_t id) -> size_t {
        if (id >= 8)
            return 0;
        const auto& b = g_beastmaster[id];
        return b.animals.size() + (b.chief || b.tribe || b.expires_at > 0.0 ? 1u : 0u);
    });

void record_recent_tribe_event(std::vector<RecentTribeEvent>& list, void* tribe, const net::Vec3& pos,
                                      double now, double ttl)
{
    if (!tribe || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return;
    uint32_t ser = game::object_serial(tribe);
    list.erase(std::remove_if(list.begin(), list.end(), [&](const RecentTribeEvent& e) { return now >= e.until; }),
               list.end());
    for (auto& e : list) {
        if (e.tribe == tribe && e.serial == ser && net::dist(e.pos, pos) < 12.0f) {
            e.pos = pos;
            e.until = std::max(e.until, now + ttl);
            return;
        }
    }
    if (list.size() >= 32)
        list.erase(list.begin());
    list.push_back({tribe, ser, pos, now + ttl});
}

static void* find_recent_tribe_event(std::vector<RecentTribeEvent>& list, const net::Vec3& pos, double now,
                                     float max_dist)
{
    void* best = nullptr;
    float best_d = max_dist;
    for (auto it = list.begin(); it != list.end();) {
        if (now >= it->until || !game::alive(game::LiveRef{it->tribe, it->serial, kTribeNoun})) {
            it = list.erase(it);
            continue;
        }
        float d = net::dist(it->pos, pos);
        if (d < best_d) {
            best_d = d;
            best = it->tribe;
        }
        ++it;
    }
    return best;
}

using TribeTrapCreate_t = void*(SK_THISCALL*)(void*);
static TribeTrapCreate_t o_TribeTrapCreate = nullptr;
static void* SK_THISCALL h_TribeTrapCreate(void* nm)
{
    void* trap = o_TribeTrapCreate(nm);
    if (is_host() && trap && g_bt_current_tribe && game::listed(g_bt_current_tribe, kTribeNoun)) {
        g_trap_owners[trap] = {g_bt_current_tribe, game::object_serial(g_bt_current_tribe), game::object_serial(trap),
                               H ? H->time_seconds() : 0.0};
    }
    return trap;
}

using TribeTrapTrigger_t = void(SK_THISCALL*)(void*);
static TribeTrapTrigger_t o_TribeTrapTrigger = nullptr;
static void SK_THISCALL h_TribeTrapTrigger(void* trap)
{
    // BUG-1643: On Guests, trap proxies are purely visual; Host authoritatively triggers and deals damage.
    if (is_guest() && active() && !local_play())
        return;
    void* spoof = nullptr;
    bool had_owner = false;
    uint32_t expected_serial = 0;
    if (is_host() && tribe_rivals::active() && trap) {
        auto it = g_trap_owners.find(trap);
        if (it != g_trap_owners.end()) {
            uint32_t cur_serial = game::object_serial(trap);
            if (cur_serial != 0 && cur_serial == it->second.trap_serial) {
                if (game::alive(game::LiveRef{it->second.tribe, it->second.tribe_serial, kTribeNoun}) &&
                    it->second.tribe != player_tribe())
                    spoof = it->second.tribe;
                had_owner = true;
                expected_serial = cur_serial;
            } else {
                // BUG-1716: Stale ABA pointer entry; discard without spoofing.
                g_trap_owners.erase(it);
            }
        }
    }
    {
        ScopedTribePtr pt_guard(g_spoof_get_player_tribe, spoof, spoof != nullptr, "tribe.trap_pt");
        ScopedTribePtr own_guard(g_spoof_player_tribe, spoof, spoof != nullptr, "tribe.trap_own");
        o_TribeTrapTrigger(trap);
    }
    // Pass 2 #302 P1 #31: Animal traps have 3 charges (mState 2 -> 3 -> 4 -> 5) and no-op while mp114->IsRunning().
    // Keep g_trap_owners[trap] until the trap is destroyed or reaches exhausted state >= 5.
    if (had_owner) {
        bool still_listed = game::listed(trap, 0x061494BEu);
        int state_after = (still_listed && skg::readable((const uint8_t*)trap + 0x108, 4)) ? F<int>(trap, 0x108) : 5;
        if (tribe_logic::should_erase_tribe_trap_owner(still_listed, state_after)) {
            auto it = g_trap_owners.find(trap);
            if (it != g_trap_owners.end() && it->second.trap_serial == expected_serial)
                g_trap_owners.erase(it);
        }
    }
}

using BTCallback_t = int(SK_CDECL*)(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static BTCallback_t o_BTFireworksReaction = nullptr;
static int SK_CDECL h_BTFireworksReaction(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    void* spoof = nullptr;
    void* npc_tribe = nullptr;
    uint8_t guest_owner = 0xFEu;
    bool guard_decay = false;
    float saved_decay = 0.0f;
    if (is_host() && tribe_rivals::active() && is_citizen(c)) {
        double now = H ? H->time_seconds() : 0.0;
        void* caster = find_recent_tribe_event(g_recent_fireworks, game::position(c), now, 90.0f);
        if (caster && caster != player_tribe()) {
            spoof = caster;
            guest_owner = tribe_rivals::owner_of_tribe(caster);
            if (guest_owner >= 1u && guest_owner < 8u && skg::readable((const uint8_t*)c + kOwnerTribeOff, 4)) {
                void* ct = F<void*>(c, kOwnerTribeOff);
                if (ct && game::listed(ct, kTribeNoun) && !tribe_rivals::is_player_owned_tribe(ct) &&
                    skg::readable(ct, 0x2D0)) {
                    npc_tribe = ct;
                    saved_decay = F<float>(npc_tribe, 0x2CC);
                    guard_decay = true;
                }
            }
        }
    }
    int r = 0;
    {
        if (guard_decay)
            F<float>(npc_tribe, 0x2CC) = -1.0f; // sentinel so same-value re-arms are still detected
        ScopedTribePtr pt_guard(g_spoof_get_player_tribe, spoof, spoof != nullptr, "tribe.fw_pt");
        ScopedTribePtr own_guard(g_spoof_player_tribe, spoof, spoof != nullptr, "tribe.fw_own");
        r = o_BTFireworksReaction(c, a1, a2, a3, a4, a5);
    }
    // Pass 2 #278 P1 #5 + #346 #4: Isolate npc_tribe+0x2CC (mGiftRelationshipDecayTimer) from Guest Fireworks.
    if (guard_decay && game::listed(npc_tribe, kTribeNoun) && skg::readable(npc_tribe, 0x2D0)) {
        float armed = tribe_rivals::extract_armed_gift_decay_timer(F<float>(npc_tribe, 0x2CC));
        F<float>(npc_tribe, 0x2CC) = saved_decay;
        if (armed > 0.0f)
            tribe_rivals::note_guest_gift_decay(guest_owner, npc_tribe, armed);
    }
    return r;
}

// Pass 2 #278 P1 #5 + #311 Guardrail B + #346 #4: Hook BT_DeliverGift (EP1 0x00DBB7D0, write at 0x00DBC28F) so Guest
// gift deliveries do not arm Host's shared npc_tribe+0x2CC decay timer.
using BTDeliverGift_t = bool(SK_CDECL*)(void*, uint32_t, uint32_t, uint32_t, uint32_t, void*, uint32_t, float);
static BTDeliverGift_t o_BTDeliverGift = nullptr;
static bool SK_CDECL h_BTDeliverGift(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, void* state,
                                     uint32_t a6, float dt)
{
    void* npc_tribe = nullptr;
    uint8_t guest_owner = 0xFEu;
    bool guard_decay = false;
    float saved_decay = 0.0f;
    if (is_host() && tribe_rivals::active() && is_citizen(c) && state && skg::readable((const uint8_t*)state + 8, 4) &&
        skg::readable((const uint8_t*)c + kOwnerTribeOff, 4)) {
        void* ct = F<void*>(c, kOwnerTribeOff);
        if (ct && ct != player_tribe() && tribe_rivals::is_player_owned_tribe(ct)) {
            guest_owner = tribe_rivals::owner_of_tribe(ct);
            void* target_npc = F<void*>(state, 8);
            if (guest_owner >= 1u && guest_owner < 8u && target_npc && game::listed(target_npc, kTribeNoun) &&
                !tribe_rivals::is_player_owned_tribe(target_npc) && skg::readable(target_npc, 0x2D0)) {
                npc_tribe = target_npc;
                saved_decay = F<float>(npc_tribe, 0x2CC);
                F<float>(npc_tribe, 0x2CC) = -1.0f; // sentinel so same-value re-arms are still detected
                guard_decay = true;
            }
        }
    }
    bool r = o_BTDeliverGift(c, a1, a2, a3, a4, state, a6, dt);
    if (guard_decay && game::listed(npc_tribe, kTribeNoun) && skg::readable(npc_tribe, 0x2D0)) {
        float armed = tribe_rivals::extract_armed_gift_decay_timer(F<float>(npc_tribe, 0x2CC));
        F<float>(npc_tribe, 0x2CC) = saved_decay;
        if (armed > 0.0f)
            tribe_rivals::note_guest_gift_decay(guest_owner, npc_tribe, armed);
    }
    return r;
}

// Pass 2 #278 P1 #6: Hook Fireworks OrderNode dtor (EP1 0x00DB3BA0) to attribute Tribe_AllianceCelebration to the
// exact caster tribe recorded in g_recent_fireworks (including Host's own Fireworks casts).
using FireworksOrderDtor_t = bool(SK_CDECL*)(void*);
static FireworksOrderDtor_t o_FireworksOrderDtor = nullptr;
static bool SK_CDECL h_FireworksOrderDtor(void* order_node)
{
    void* caster = nullptr;
    if (is_host() && tribe_rivals::active() && order_node && skg::readable((const uint8_t*)order_node + 0x1A8, 4)) {
        void* target_tribe = F<void*>(order_node, 0x1A8);
        if (target_tribe && game::listed(target_tribe, kTribeNoun)) {
            double now = H ? H->time_seconds() : 0.0;
            caster = find_recent_tribe_event(g_recent_fireworks, tribe_pos(target_tribe), now, 110.0f);
        }
    }
    ScopedTribePtr end_perf(g_ending_social_perf_tribe, caster, caster != nullptr, "tribe.fw_end_perf");
    return o_FireworksOrderDtor(order_node);
}

static BTCallback_t o_BTBundleNodeTick = nullptr;
static int SK_CDECL h_BTBundleNodeTick(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    // BUG-1644 / BUG-1717: When any other tribe's citizen (NPC, Guest 2, or Host) picks up a dropped gift basket
    // in BT_BundleNodeTick, spoof GetPlayerTribe to the Guest giver (giver != recipient ct && giver != player_tribe()).
    void* spoof = nullptr;
    if (is_host() && tribe_rivals::active() && is_citizen(c) && !g_recent_gift_drops.empty()) {
        void* ct = skg::readable((const uint8_t*)c + kOwnerTribeOff, 4) ? F<void*>(c, kOwnerTribeOff) : nullptr;
        if (ct) {
            double now = H ? H->time_seconds() : 0.0;
            void* giver = find_recent_tribe_event(g_recent_gift_drops, game::position(c), now, 25.0f);
            if (giver && giver != ct && giver != player_tribe())
                spoof = giver;
        }
    }
    ScopedTribePtr pt_guard(g_spoof_get_player_tribe, spoof, spoof != nullptr, "tribe.bundle_pt");
    ScopedTribePtr own_guard(g_spoof_player_tribe, spoof, spoof != nullptr, "tribe.bundle_own");
    return o_BTBundleNodeTick(c, a1, a2, a3, a4, a5);
}

// P0-13: cCreatureBase::ReselectBT (EP1-2024 0x00C04440, GOG-2016 0x00C04400 = Citizen_BTTerminate - 0x90C0),
// called at EP1 0x00CDF884 inside cTribeModeStrategy::HandleSimulationUpdate Beastmaster expiry cleanup.
static uintptr_t a_ReselectBT = 0;

static void unenchant_beastmaster_animal(void* a, void* guest_tribe)
{
    if (!a || !game::listed(a, 0x18EB45Eu) || !skg::readable(a, 0xE40))
        return;
    if (F<uint8_t>(a, 0x135) == 0 || game::is_dead(a))
        return;
    // Replicate cTribeModeStrategy::HandleSimulationUpdate (EP1 0x00CDF840..0x00CDF8A9) expiry cleanup.
    if (a_BTTerminate)
        skg::cdecl_call<void>(a_BTTerminate, a);
    bool is_dom_flag = skg::readable((const uint8_t*)a + 0xB65, 1) && F<uint8_t>(a, 0xB65) != 0;
    void* dom_h = (guest_tribe && skg::readable((const uint8_t*)guest_tribe + 0x19CC, 4))
                      ? F<void*>(guest_tribe, 0x19CC)
                      : nullptr;
    void* ah = game::herd_of(a);
    // BUG-1777 (TRIBE-11): Never wipe a domesticated pet's (+0xB65 != 0 or in tribe dom herd) political ID.
    if (!is_dom_flag && (!dom_h || ah != dom_h))
        game::set_political_id(a, 0xFFFFFFFFu);
    F<uint32_t>(a, 0xB58) &= ~0x4000u;
    if (a_ReselectBT)
        thiscall<void>(a_ReselectBT, a);
    F<int>(a, 0xE3C) = -1;
    game::idle_refresh(a, true);
    game::stop_effect(a, 0x0ADFF412u);
}

static BTCallback_t o_BTBeastmaster = nullptr;
static uintptr_t a_TribeUIGet_early = 0;
bool beastmaster_isolated_ready() { return o_BTBeastmaster != nullptr && a_TribeUIGet_early != 0; }

// Pass 2 #278 P0 #3: Unenchant and clear cTribeUI+0x94 whenever Host's player_tribe()+0x11C is null/dead so
// cTribeModeStrategy::HandleSimulationUpdate (EP1 0x00CDF080) never dereferences mpLeader+0xB5E on a null leader.
void clear_host_tribe_ui_beastmaster()
{
    if (!a_TribeUIGet_early || game::mode_id() != modes::kTribe)
        return;
    void* ui = skg::cdecl_call<void*>(a_TribeUIGet_early);
    if (!ui || !skg::readable((const uint8_t*)ui + 0x94, 12) || !skg::readable((const uint8_t*)ui + 0x1A0, 4))
        return;
    void** vec_b = F<void**>(ui, 0x94);
    void** vec_e = F<void**>(ui, 0x98);
    if (!vec_b || !vec_e || vec_e <= vec_b || (size_t)(vec_e - vec_b) > 64 ||
        !skg::readable(vec_b, (size_t)(vec_e - vec_b) * sizeof(void*)))
        return;
    void* pt = player_tribe();
    for (void** it = vec_b; it < vec_e; ++it) {
        void* a = *it;
        if (a) {
            unenchant_beastmaster_animal(a, pt);
            if (vtable_ok(a, 0x08))
                vcall<void>(a, 1); // Release intrusive_ptr held by cTribeUI+0x94
            *it = nullptr;
        }
    }
    F<void**>(ui, 0x98) = vec_b;
    F<float>(ui, 0x1A0) = 0.0f;
}

using TribeSimUpdate_t = void(SK_THISCALL*)(void*, float, float);
static TribeSimUpdate_t o_TribeSimUpdate = nullptr;
static void SK_THISCALL h_TribeSimUpdate(void* self, float dt, float real_dt)
{
    if (game::mode_id() == modes::kTribe && self && skg::readable((const uint8_t*)self + 0x94, 8)) {
        void** b = F<void**>(self, 0x94);
        void** e = F<void**>(self, 0x98);
        if (b && e && e > b) {
            void* pt = player_tribe();
            void* ldr = (pt && skg::readable(pt, 0x120)) ? F<void*>(pt, 0x11C) : nullptr;
            bool ldr_ok = ldr && game::listed(ldr, kMemberNoun) && !game::is_dead(ldr) && skg::readable(ldr, 0xB60);
            if (!ldr_ok)
                clear_host_tribe_ui_beastmaster();
        }
    }
    o_TribeSimUpdate(self, dt, real_dt);
}

static int SK_CDECL h_BTBeastmaster(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    // BUG-1643 / BUG-1716 / P0-13: Isolate Guest Beastmaster enchanted animal vector (TribeUI+0x94) and timer (+0x1A0)
    // in both Tribe Rivals and Tribe Together so Guest casts never leave cTribeUI+0x94 non-empty while Host's
    // playerTribe+0x11C is null/dead (cTribeModeStrategy::HandleSimulationUpdate NULL+0xB5E crash) and enforce the
    // native 4-animal cap per owner.
    if (!is_host() || !active() || !is_citizen(c) || !a_TribeUIGet_early)
        return o_BTBeastmaster(c, a1, a2, a3, a4, a5);
    const bool rivals_on = tribe_rivals::active();
    void* ct = skg::readable((const uint8_t*)c + kOwnerTribeOff, 4) ? F<void*>(c, kOwnerTribeOff) : nullptr;
    uint8_t owner = rivals_on ? (ct ? tribe_rivals::owner_of_tribe(ct) : 0xFF) : owner_of(c);
    void* pt = player_tribe();
    void* pt_leader = (pt && skg::readable((const uint8_t*)pt + 0x11C, 4)) ? F<void*>(pt, 0x11C) : nullptr;
    bool pt_leader_live = pt_leader && game::listed(pt_leader, kMemberNoun) && !game::is_dead(pt_leader);
    if (!tribe_logic::should_isolate_beastmaster(true, rivals_on, owner, pt_leader_live))
        return o_BTBeastmaster(c, a1, a2, a3, a4, a5);
    void* ui = skg::cdecl_call<void*>(a_TribeUIGet_early);
    if (!ui || !skg::readable((const uint8_t*)ui + 0x94, 12) || !skg::readable((const uint8_t*)ui + 0x1A0, 4))
        return o_BTBeastmaster(c, a1, a2, a3, a4, a5);

    // Prune dead/destroyed animals from this Guest's active Beastmaster list before enforcing cap.
    auto& bm = g_beastmaster[owner];
    bm.animals.erase(
        std::remove_if(bm.animals.begin(), bm.animals.end(),
                       [](const game::LiveRef& ref) { return !game::alive(ref) || game::is_dead(ref.p); }),
        bm.animals.end());

    void** vec_b = F<void**>(ui, 0x94);
    void** vec_e = F<void**>(ui, 0x98);
    g_bm_stashed_host.clear();
    if (vec_b && vec_e && vec_e > vec_b && (size_t)(vec_e - vec_b) <= 64 &&
        skg::readable(vec_b, (size_t)(vec_e - vec_b) * sizeof(void*))) {
        g_bm_stashed_host.assign(vec_b, vec_e);
    }
    g_bm_stashed_timer = F<float>(ui, 0x1A0);
    g_bm_stashed_ui = ui;

    size_t mark = game::swap_open(undo_bm_ui_stash, ui, 0, "tribe.bm_ui");
    struct BmGuard {
        void* ui = nullptr;
        size_t mark = 0;
        bool committed = false;
        ~BmGuard()
        {
            if (!committed)
                undo_bm_ui_stash(ui, 0);
            game::swap_close(mark);
        }
    } bm_guard{ui, mark, false};

    if (!g_bm_stashed_host.empty())
        F<void**>(ui, 0x98) = vec_b; // clear count without freeing Spore's capacity
    F<float>(ui, 0x1A0) = 0.0f;

    int r = 0;
    {
        const bool spoof_rivals = rivals_on && ct && ct != pt;
        ScopedTribePtr pt_guard(g_spoof_get_player_tribe, ct, spoof_rivals, "tribe.bm_pt");
        ScopedTribePtr own_guard(g_spoof_player_tribe, ct, spoof_rivals, "tribe.bm_own");
        r = o_BTBeastmaster(c, a1, a2, a3, a4, a5);
    }

    // Capture newly added animals up to the native 4-animal cap, un-enchanting any overflow immediately.
    void** new_b = F<void**>(ui, 0x94);
    void** new_e = F<void**>(ui, 0x98);
    if (new_b && new_e && new_e > new_b && (size_t)(new_e - new_b) <= 64 &&
        skg::readable(new_b, (size_t)(new_e - new_b) * sizeof(void*))) {
        double now = H ? H->time_seconds() : 0.0;
        bool added_any = false;
        for (void** it = new_b; it < new_e; ++it) {
            void* a = *it;
            if (a) {
                uint32_t ser = game::object_serial(a);
                bool already = false;
                for (const auto& existing : bm.animals) {
                    if (existing.p == a && existing.serial == ser) {
                        already = true;
                        break;
                    }
                }
                if (!already) {
                    if (tribe_logic::beastmaster_cap_room(bm.animals.size()) > 0) {
                        bm.animals.push_back(game::LiveRef{a, ser, 0x18EB45Eu});
                        // Pass 2 #278 P1 #7: Start Beastmaster animal aura VFX immediately when isolated.
                        game::start_effect(a, {0x0ADFF412u, 0x0ADFF412u, 1, false});
                        added_any = true;
                    } else {
                        // BUG-1716: Enforce native 4-animal cap; un-enchant overflow animal immediately.
                        unenchant_beastmaster_animal(a, ct);
                    }
                }
                // BUG-1698: Release each popped intrusive_ptr<cCreatureAnimal> (Object::Release = vt slot 1)
                // before rewinding cTribeUI+0x98 mpEnd so enchanted creatures never leak refs.
                if (vtable_ok(a, 0x08))
                    vcall<void>(a, 1);
                *it = nullptr;
            }
        }
        if (added_any)
            game::start_effect(c, {0x1D491515u, 0x1D491515u, 1, false});
        float nt = F<float>(ui, 0x1A0);
        bm.chief = game::live_ref(c, kMemberNoun);
        bm.tribe = game::live_ref(ct, kTribeNoun);
        bm.expires_at = now + ((std::isfinite(nt) && nt > 1.0f) ? (double)nt : 30.0);
        F<void**>(ui, 0x98) = new_b;
    }

    // Restore Host's saved entries and timer cleanly.
    void** cur_b = F<void**>(ui, 0x94);
    void** cur_cap = F<void**>(ui, 0x9C);
    if (cur_b && cur_cap && (size_t)(cur_cap - cur_b) >= g_bm_stashed_host.size()) {
        for (size_t i = 0; i < g_bm_stashed_host.size(); i++)
            cur_b[i] = g_bm_stashed_host[i];
        F<void**>(ui, 0x98) = cur_b + g_bm_stashed_host.size();
    }
    F<float>(ui, 0x1A0) = g_bm_stashed_timer;
    g_bm_stashed_ui = nullptr;
    g_bm_stashed_host.clear();
    g_bm_stashed_timer = 0.0f;
    bm_guard.committed = true;
    return r;
}

static BTCallback_t o_BTFlyingFish = nullptr;
static int SK_CDECL h_BTFlyingFish(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    int st_before = (a5 && skg::readable((const uint8_t*)a5 + 4, 4)) ? *(const int*)((const uint8_t*)a5 + 4) : -1;
    int r = o_BTFlyingFish(c, a1, a2, a3, a4, a5);
    int st_after = (a5 && skg::readable((const uint8_t*)a5 + 4, 4)) ? *(const int*)((const uint8_t*)a5 + 4) : -1;
    // BUG-1661 / BUG-1716: Only state 3 spawns Swarm effect 0x3F370771; track only when state[1] leaves 3 so
    // walk/windup (states 0..2) and cancelled casts never cause double or phantom fish bundles.
    if (is_host() && active() && is_citizen(c) && st_before == 3 && st_after != 3) {
        double now = H ? H->time_seconds() : 0.0;
        net::Vec3 p = game::position(c);
        if (a5 && skg::readable((const uint8_t*)a5 + 8, 12)) {
            net::Vec3 sp{*(const float*)((const uint8_t*)a5 + 8), *(const float*)((const uint8_t*)a5 + 12),
                         *(const float*)((const uint8_t*)a5 + 16)};
            if (std::isfinite(sp.x) && std::isfinite(sp.y) && std::isfinite(sp.z) &&
                (sp.x * sp.x + sp.y * sp.y + sp.z * sp.z) > 1.0f)
                p = sp;
        }
        bool exists = false;
        for (const auto& pf : g_pending_fish_spawns)
            if (net::dist(pf.pos, p) < 20.0f && now < pf.trigger_at + 10.0) {
                exists = true;
                break;
            }
        if (!exists && g_pending_fish_spawns.size() < 8)
            g_pending_fish_spawns.push_back({p, now + 2.5, false});
    }
    return r;
}

void note_host_flying_fish_drop(const net::Vec3& pos)
{
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return;
    // BUG-1716: Match only the nearest non-spawned entry within 25 m so concurrent rival casts are not cancelled.
    PendingFishSpawn* best = nullptr;
    float best_d = 25.0f;
    for (auto& pf : g_pending_fish_spawns) {
        if (pf.spawned)
            continue;
        float d = net::dist(pf.pos, pos);
        if (d < best_d) {
            best_d = d;
            best = &pf;
        }
    }
    if (best)
        best->spawned = true;
}

using TribeAllianceCelebration_t = void(SK_CDECL*)(void*);
static TribeAllianceCelebration_t o_TribeAllianceCelebration = nullptr;
static void SK_CDECL h_TribeAllianceCelebration(void* target_tribe)
{
    // BUG-1644 / P1-26: In Tribe Rivals, decide from the ending session's performing tribe (session+0x08 from
    // SocialBand_OrderNodeDestroy) rather than g_bt_current_tribe so Host never loses its own alliance celebration,
    // totem segment, or tool unlocks when an NPC audience member exits last.
    if (is_host() && tribe_rivals::active()) {
        void* pt = player_tribe();
        const bool has_perf = (g_ending_social_perf_tribe != nullptr);
        const bool perf_is_host = (has_perf && g_ending_social_perf_tribe == pt);
        const bool has_bt = (g_bt_current_tribe != nullptr);
        const bool bt_is_host = (has_bt && g_bt_current_tribe == pt);
        const bool bt_is_other_player =
            (has_bt && !bt_is_host && tribe_rivals::is_player_owned_tribe(g_bt_current_tribe));
        const bool host_allied = (!has_perf && has_bt && !bt_is_host && !bt_is_other_player)
                                     ? tribe_rivals::is_host_allied_with_npc(target_tribe)
                                     : false;
        if (!tribe_logic::should_allow_alliance_celebration(true, has_perf, perf_is_host, has_bt, bt_is_host,
                                                            bt_is_other_player, host_allied))
            return;
    }
    o_TribeAllianceCelebration(target_tribe);
}

// P1-27: Verified EP1 VA (SporebinEP1/SporeApp.exe dc04aee5, rebased via H->rebase in animals_init()):
// SOCIAL_BAND_Activate (decomp FUN_00da5a40): bool __cdecl(cSPCreatureBase* c) plain ret.
// When a non-Host Rival leader activates a social band, swap TribeUI+0x94..+0x98 to that rival's own
// g_beastmaster[owner].animals (or empty) so Guest socializing uses Guest's enchanted animals and never steals Host's.
// When Guest's enchanted cCreatureAnimal subsequently enters SOCIAL_BAND_Activate (pCitizen == nullptr), spoof
// GetPlayerTribe() to its owning Guest tribe so FindNode matches Guest's active SocialBand.
static constexpr uintptr_t kEP1_SocialBandActivate = 0x00DA59A0u;
using SocialBandActivate_t = bool(SK_CDECL*)(void*);
static SocialBandActivate_t o_SocialBandActivate = nullptr;
static bool SK_CDECL h_SocialBandActivate(void* c)
{
    if (!is_host() || !active() || !c)
        return o_SocialBandActivate(c);
    void* pt = player_tribe();
    // Pass 2 #278 P1 #7: In Together mode, temporarily merge Guest isolated g_beastmaster[1..7].animals into
    // cTribeUI+0x94 so Beastmaster animals enchanted by Guests also join the social band.
    if (!tribe_rivals::active()) {
        if (!is_citizen(c) || !a_TribeUIGet_early || g_bm_band_swap.ui != nullptr)
            return o_SocialBandActivate(c);
        std::vector<void*> guest_animals;
        for (int p = 1; p < 8; p++) {
            for (const auto& ref : g_beastmaster[p].animals) {
                if (game::alive(ref) && !game::is_dead(ref.p) && skg::readable((const uint8_t*)ref.p + 0xB4C, 4) &&
                    F<void*>(ref.p, 0xB4C) != nullptr)
                    guest_animals.push_back(ref.p);
            }
        }
        if (guest_animals.empty())
            return o_SocialBandActivate(c);
        void* ui = skg::cdecl_call<void*>(a_TribeUIGet_early);
        if (!ui || !skg::readable((const uint8_t*)ui + 0x94, 8))
            return o_SocialBandActivate(c);
        void** orig_b = F<void**>(ui, 0x94);
        void** orig_e = F<void**>(ui, 0x98);
        std::vector<void*> host_animals;
        if (orig_b && orig_e && orig_e > orig_b && (size_t)(orig_e - orig_b) <= 64 &&
            skg::readable(orig_b, (size_t)(orig_e - orig_b) * sizeof(void*)))
            host_animals.assign(orig_b, orig_e);
        std::vector<void*> merged = tribe_logic::merge_together_beastmaster_animals(host_animals, guest_animals);
        g_bm_band_swap = {ui, orig_b, orig_e};
        size_t mark = game::swap_open(undo_bm_band_swap, ui, 0, "tribe.soc_bm_together");
        struct BmBandGuard {
            void* ui = nullptr;
            size_t mark = 0;
            ~BmBandGuard()
            {
                undo_bm_band_swap(ui, 0);
                game::swap_close(mark);
            }
        } guard{ui, mark};
        F<void**>(ui, 0x94) = merged.empty() ? nullptr : merged.data();
        F<void**>(ui, 0x98) = merged.empty() ? nullptr : (merged.data() + merged.size());
        return o_SocialBandActivate(c);
    }
    if (!is_citizen(c)) {
        void* bm_tribe = nullptr;
        for (int p = 1; p < 8; p++) {
            const auto& bm = g_beastmaster[p];
            if (!game::alive(bm.tribe) || bm.tribe.p == pt)
                continue;
            for (const auto& ref : bm.animals) {
                if (ref.p == c && game::alive(ref)) {
                    bm_tribe = bm.tribe.p;
                    break;
                }
            }
            if (bm_tribe)
                break;
        }
        if (bm_tribe) {
            ScopedTribePtr pt_guard(g_spoof_get_player_tribe, bm_tribe, true, "tribe.soc_bm_animal_pt");
            return o_SocialBandActivate(c);
        }
        return o_SocialBandActivate(c);
    }
    void* ct = skg::readable((const uint8_t*)c + kOwnerTribeOff, 4) ? F<void*>(c, kOwnerTribeOff) : nullptr;
    if (!ct || ct == pt || !a_TribeUIGet_early || g_bm_band_swap.ui != nullptr)
        return o_SocialBandActivate(c);
    void* ui = skg::cdecl_call<void*>(a_TribeUIGet_early);
    if (!ui || !skg::readable((const uint8_t*)ui + 0x94, 8))
        return o_SocialBandActivate(c);
    uint8_t owner = tribe_rivals::owner_of_tribe(ct);
    std::vector<void*> local_animals;
    if (owner >= 1u && owner < 8u) {
        const auto& bm = g_beastmaster[owner];
        for (const auto& ref : bm.animals) {
            if (game::alive(ref) && !game::is_dead(ref.p) && skg::readable((const uint8_t*)ref.p + 0xB4C, 4) &&
                F<void*>(ref.p, 0xB4C) != nullptr)
                local_animals.push_back(ref.p);
        }
    }
    g_bm_band_swap = {ui, F<void**>(ui, 0x94), F<void**>(ui, 0x98)};
    size_t mark = game::swap_open(undo_bm_band_swap, ui, 0, "tribe.soc_bm_vec");
    struct BmBandGuard {
        void* ui = nullptr;
        size_t mark = 0;
        ~BmBandGuard()
        {
            undo_bm_band_swap(ui, 0);
            game::swap_close(mark);
        }
    } guard{ui, mark};
    F<void**>(ui, 0x94) = local_animals.empty() ? nullptr : local_animals.data();
    F<void**>(ui, 0x98) = local_animals.empty() ? nullptr : (local_animals.data() + local_animals.size());
    return o_SocialBandActivate(c);
}

static uintptr_t a_SetupDomHerd = 0; // BUG-1642 / BUG-1660: cTribe_SetupDomesticatedHerd (0x00C90080)
static uintptr_t a_SpecRelMgrGet_ani = 0; // BUG-2042
static uintptr_t a_SpecRelRecord_ani = 0; // BUG-2042
static bool g_pen_pets_sync_fix = true;
COOP_FIX("tribe.pen_pets_sync", "BUG-2042", g_pen_pets_sync_fix,
         "tribe: sync domesticated animal pen pets (0/3) and Tribal wild-animal taming relations to guests");
static bool g_dom_applying = false;       // BUG-2042: re-entrancy guard for Guest DomesticateAnimal
CALL_GUARD("tribe.dom_applying", g_dom_applying);

// ---------------- BUG-1642 / BUG-1660 / BUG-2042: Domesticated pen, pets (0/3), egg basket (+0x2C0), wild taming rels ----------------
struct PendingPetDom {
    game::LiveRef tribe;
    uint16_t npc_id = 0;
};
struct PendingWildRel {
    uint32_t inst = 0;
    uint32_t type = 0;
    uint32_t group = 0;
    uint8_t rel = 0;
};
static double g_last_pen_eggs_tx = 0.0;
static std::vector<game::LiveRef> g_pending_pen_setups;
static std::vector<PendingPetDom> g_pending_pet_doms;
static std::vector<PendingWildRel> g_pending_wild_rels;
static bool g_pen_setup_queued = false;
LIFECYCLE_STATE(
    "tribe.pen_eggs", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_last_pen_eggs_tx = 0.0;
        g_pending_pen_setups.clear();
        g_pending_pet_doms.clear();
        g_pending_wild_rels.clear();
        g_pen_setup_queued = false;
    },
    []() -> size_t {
        return g_pending_pen_setups.size() + g_pending_pet_doms.size() + g_pending_wild_rels.size();
    });

static void flush_pen_setups_task(void*)
{
    g_pen_setup_queued = false;
    if (game::mode_id() != modes::kTribe) {
        g_pending_pen_setups.clear();
        g_pending_pet_doms.clear();
        g_pending_wild_rels.clear();
        return;
    }
    auto refs = std::move(g_pending_pen_setups);
    auto pets = std::move(g_pending_pet_doms);
    auto rels = std::move(g_pending_wild_rels);
    g_pending_pen_setups.clear();
    g_pending_pet_doms.clear();
    g_pending_wild_rels.clear();

    if (a_SetupDomHerd) {
        for (const auto& ref : refs) {
            if (!game::alive(ref) || !skg::readable(ref.p, 0x19D0))
                continue;
            if (!F<void*>(ref.p, 0x19CC) && F<void*>(ref.p, 0x2D4)) {
                thiscall<void>(a_SetupDomHerd, ref.p);
                H->log(M, SK_INFO, "tribe: created domesticated pen/egg basket on guest tribe %p (BUG-1642/BUG-1660)",
                       ref.p);
            }
        }
    }

    // BUG-2042 + Pass 2 #302 P1 #32: Replicate domesticated pets into Guest tribe+0x19CC herd so pen count
    // (0/3..3/3) stays live while skipping already-full pens, duplicate species, and suppressing Host/Guest
    // EventLog/timeline/achievement spam via IsPlayerOwned() == false inside SP::DomesticateAnimal (0x00DB5E10).
    if (!pets.empty() && !g_dom_applying) {
        callguard::Hold hold(g_dom_applying);
        for (const auto& item : pets) {
            if (!game::alive(item.tribe) || !skg::readable(item.tribe.p, 0x19D0) ||
                !F<void*>(item.tribe.p, kTribeStampPropOff))
                continue;
            void* proxy = npc::proxy(item.npc_id);
            if (!proxy || !game::listed(proxy, 0x18EB45Eu) || game::is_dead(proxy))
                continue;
            void* cur_herd = game::herd_of(proxy);
            void* dom_h = F<void*>(item.tribe.p, 0x19CC);
            if (!cur_herd || (dom_h && cur_herd == dom_h))
                continue;
            if (dom_h && skg::readable((const uint8_t*)dom_h + 0x40, 8)) {
                void** hb = F<void**>(dom_h, 0x40);
                void** he = F<void**>(dom_h, 0x44);
                size_t live_n = 0;
                bool dup_species = false;
                void* proxy_prof = skg::readable((const uint8_t*)proxy + 0xB20, 4) ? F<void*>(proxy, 0xB20) : nullptr;
                if (hb && he > hb && (size_t)(he - hb) <= 16 && skg::readable(hb, (size_t)(he - hb) * sizeof(void*))) {
                    for (void** it = hb; it < he; ++it) {
                        void* a = *it;
                        if (!a || !game::listed(a, 0x18EB45Eu) || game::is_dead(a))
                            continue;
                        live_n++;
                        if (proxy_prof && skg::readable((const uint8_t*)a + 0xB20, 4) &&
                            F<void*>(a, 0xB20) == proxy_prof)
                            dup_species = true;
                    }
                }
                if (!tribe_logic::can_domesticate_with_pen_count(live_n) || dup_species)
                    continue;
            }
            ScopedTribePtr quiet(g_spoof_player_tribe, (void*)(uintptr_t)0x1u, true, "tribe.dom_quiet");
            (void)domesticate_animal(proxy, item.tribe.p);
        }
    }

    // BUG-2042: Apply synced Tribal wild-animal species relationship updates (Neutral -> Friendly -> Allied rollovers).
    // Never overwrite a Tribe Rivals guest's wild-animal relationship table with Host's table.
    if (!tribe_rivals::active() && !rels.empty() && a_SpecRelMgrGet_ani && a_SpecRelRecord_ani) {
        void* mgr = skg::cdecl_call<void*>(a_SpecRelMgrGet_ani);
        if (mgr && skg::readable((const uint8_t*)mgr + 0x20, 0x10)) {
            for (const auto& wr : rels) {
                creations::Key lk = creations::local_species({wr.inst, wr.type, wr.group});
                uint32_t key[3] = {lk.instance, lk.type, lk.group};
                uint32_t* rec = thiscall<uint32_t*>(a_SpecRelRecord_ani, (uint8_t*)mgr + 0x20, key);
                if (rec && rec[0] != (uint32_t)wr.rel)
                    rec[0] = (uint32_t)wr.rel;
            }
        }
    }
}

void pen_eggs_host_tick(double now)
{
    if (!is_host() || !active() || now - g_last_pen_eggs_tx < 0.6)
        return;
    g_last_pen_eggs_tx = now;
    std::vector<void*> tribes;
    if (tribe_rivals::active()) {
        for (uint8_t p = 0; p < 8; p++) {
            if (void* t = tribe_rivals::tribe_of_player(p))
                if (std::find(tribes.begin(), tribes.end(), t) == tribes.end())
                    tribes.push_back(t);
        }
    } else if (void* pt = player_tribe()) {
        tribes.push_back(pt);
    }
    if (tribes.empty())
        return;
    size_t tn = std::min<size_t>(tribes.size(), 8);
    net::Writer w;
    w.u8(tribe_logic::kAnimPenEggs);
    w.u8((uint8_t)tn);
    for (size_t i = 0; i < tn; i++) {
        void* t = tribes[i];
        net::Vec3 p = tribe_pos(t);
        uint8_t has_pen = (skg::readable(t, 0x19D0) && F<void*>(t, 0x19CC) != nullptr) ? 1u : 0u;
        float egg_food = skg::readable(t, 0x2C4) ? tribe_logic::sanitize_pen_egg_food(F<float>(t, 0x2C0)) : 0.0f;
        w.f32(p.x);
        w.f32(p.y);
        w.f32(p.z);
        w.u8(has_pen);
        w.f32(egg_food);
    }
    // BUG-2042: Backward-compatible optional tail #1: up to 3 domesticated pet NPC net IDs per tribe (from tribe+0x19CC).
    if (g_pen_pets_sync_fix) {
        for (size_t i = 0; i < tn; i++) {
            void* t = tribes[i];
            std::vector<uint16_t> pet_ids;
            void* dom_h = skg::readable(t, 0x19D0) ? F<void*>(t, 0x19CC) : nullptr;
            if (dom_h && skg::readable((const uint8_t*)dom_h + 0x40, 8)) {
                void** b = F<void**>(dom_h, 0x40);
                void** e = F<void**>(dom_h, 0x44);
                if (b && e > b && (size_t)(e - b) <= 16 && skg::readable(b, (size_t)(e - b) * sizeof(void*))) {
                    for (void** it = b; it < e && pet_ids.size() < 3; ++it) {
                        void* a = *it;
                        if (!a || !game::listed(a, 0x18EB45Eu) || game::is_dead(a))
                            continue;
                        int nid = npc::host_id(a);
                        if (nid >= 0 && nid <= 0xFFFF)
                            pet_ids.push_back((uint16_t)nid);
                    }
                }
            }
            w.u8((uint8_t)pet_ids.size());
            for (uint16_t pid : pet_ids)
                w.u16(pid);
        }
        // BUG-2042: Backward-compatible optional tail #2: Tribal wild-animal species taming relations (cSpeciesRelationshipManager).
        // Keep empty in Tribe Rivals so Host's wild-animal relationship table never leaks onto Rivals guests.
        std::vector<PendingWildRel> rels;
        if (!tribe_rivals::active() && a_SpecRelMgrGet_ani) {
            void* mgr = skg::cdecl_call<void*>(a_SpecRelMgrGet_ani);
            if (mgr && skg::readable((const uint8_t*)mgr + 0x20, 0x10)) {
                uint8_t* map = (uint8_t*)mgr + 0x20;
                void** buckets = F<void**>(map, 4);
                uint32_t nb = F<uint32_t>(map, 8);
                if (buckets && nb > 0 && nb <= 4096 && skg::readable(buckets, nb * sizeof(void*))) {
                    for (uint32_t bi = 0; bi < nb && rels.size() < 32; bi++) {
                        uint32_t* nd = (uint32_t*)buckets[bi];
                        for (int steps = 0; nd && steps < 256 && rels.size() < 32 && skg::readable(nd, 36); steps++) {
                            int32_t rel = (int32_t)nd[3];
                            if (rel >= 1 && rel <= 6)
                                rels.push_back({nd[0], nd[1], nd[2], (uint8_t)rel});
                            nd = (uint32_t*)nd[8];
                        }
                    }
                }
            }
        }
        w.u8((uint8_t)rels.size());
        for (const auto& wr : rels) {
            w.u32(wr.inst);
            w.u32(wr.type);
            w.u32(wr.group);
            w.u8(wr.rel);
        }
    }
    for (const auto& pl : C.sess->players()) {
        if (pl.id != C.sess->my_id())
            C.sess->send_unreliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
    }
}

void on_pen_eggs_msg(net::Reader& r)
{
    if (!is_guest() || game::mode_id() != modes::kTribe || local_play())
        return;
    uint8_t n = r.u8();
    if (!r.ok() || n > 8)
        return;
    auto local_tribes = all_tribes();
    std::vector<void*> matched_tribes(n, nullptr);
    bool need_flush = false;
    for (uint8_t i = 0; i < n; i++) {
        net::Vec3 hp{r.f32(), r.f32(), r.f32()};
        uint8_t has_pen = r.u8();
        float egg_food = tribe_logic::sanitize_pen_egg_food(r.f32());
        if (!r.ok() || !std::isfinite(hp.x) || !std::isfinite(hp.y) || !std::isfinite(hp.z))
            return;
        void* best = nullptr;
        float best_d = 25.0f;
        for (void* lt : local_tribes) {
            float d = net::dist(tribe_pos(lt), hp);
            if (d < best_d) {
                best_d = d;
                best = lt;
            }
        }
        matched_tribes[i] = best;
        if (!best || !skg::readable(best, 0x19D0))
            continue;
        if (has_pen && !F<void*>(best, 0x19CC) && F<void*>(best, 0x2D4) && a_SetupDomHerd && H) {
            uint32_t ser = game::object_serial(best);
            bool dup = false;
            for (const auto& ref : g_pending_pen_setups)
                if (ref.p == best && ref.serial == ser) {
                    dup = true;
                    break;
                }
            if (!dup)
                g_pending_pen_setups.push_back(game::LiveRef{best, ser, kTribeNoun});
            need_flush = true;
        }
        if (skg::readable(best, 0x2C4))
            F<float>(best, 0x2C0) = egg_food;
    }
    // BUG-2042: Optional tail #1: domesticated pet NPC net IDs per tribe.
    if (g_pen_pets_sync_fix && r.ok() && r.left() >= n) {
        for (uint8_t i = 0; i < n && r.ok(); i++) {
            uint8_t pet_n = r.u8();
            if (!r.ok() || pet_n > 3)
                return;
            void* best = matched_tribes[i];
            void* dom_h = (best && skg::readable(best, 0x19D0)) ? F<void*>(best, 0x19CC) : nullptr;
            for (uint8_t j = 0; j < pet_n && r.ok(); j++) {
                uint16_t pid = r.u16();
                if (!r.ok() || !best)
                    continue;
                void* proxy = npc::proxy(pid);
                if (!proxy || !game::listed(proxy, 0x18EB45Eu) || game::is_dead(proxy))
                    continue;
                if (dom_h && game::herd_of(proxy) == dom_h)
                    continue;
                uint32_t ser = game::object_serial(best);
                bool dup = false;
                for (const auto& e : g_pending_pet_doms) {
                    if (e.tribe.p == best && e.tribe.serial == ser && e.npc_id == pid) {
                        dup = true;
                        break;
                    }
                }
                if (!dup && g_pending_pet_doms.size() < 24) {
                    g_pending_pet_doms.push_back({game::LiveRef{best, ser, kTribeNoun}, pid});
                    need_flush = true;
                }
            }
        }
    }
    // BUG-2042: Optional tail #2: Tribal wild-animal species relationship updates.
    if (g_pen_pets_sync_fix && r.ok() && r.left() >= 1) {
        uint8_t rel_n = r.u8();
        if (!r.ok() || rel_n > 32)
            return;
        std::vector<PendingWildRel> rels;
        rels.reserve(rel_n);
        for (uint8_t i = 0; i < rel_n && r.ok(); i++) {
            PendingWildRel wr;
            wr.inst = r.u32();
            wr.type = r.u32();
            wr.group = r.u32();
            wr.rel = r.u8();
            if (!r.ok())
                return;
            if (wr.rel >= 1 && wr.rel <= 6)
                rels.push_back(wr);
        }
        if (!tribe_rivals::active() && r.ok() && !rels.empty()) {
            g_pending_wild_rels = std::move(rels);
            need_flush = true;
        }
    }
    if (need_flush && H && !g_pen_setup_queued) {
        g_pen_setup_queued = true;
        H->run_outside_frame(flush_pen_setups_task, nullptr);
    }
}

// ---------------- BUG-1661: Off-camera Flying Fish deterministic Host spawn + BUG-1643 Trap sync ----------------
static uintptr_t a_BundleMgrGet = 0;
static uintptr_t a_BundleCreate = 0;
static uintptr_t a_AnimalTrapSetState = 0;
static double g_last_traps_tx = 0.0;
static std::vector<net::Vec3> g_pending_guest_traps;
static bool g_guest_traps_queued = false;
LIFECYCLE_STATE(
    "tribe.traps_sync", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_last_traps_tx = 0.0;
        g_pending_guest_traps.clear();
        g_guest_traps_queued = false;
    },
    []() -> size_t { return g_pending_guest_traps.size(); });

static void flush_bm_unenchant_task(void*)
{
    g_bm_unenchant_queued = false;
    if (!is_host() || game::mode_id() != modes::kTribe) {
        g_pending_bm_unenchant.clear();
        g_pending_bm_chief_fx.clear();
        return;
    }
    auto animals = std::move(g_pending_bm_unenchant);
    auto chiefs = std::move(g_pending_bm_chief_fx);
    g_pending_bm_unenchant.clear();
    g_pending_bm_chief_fx.clear();
    for (const auto& cref : chiefs) {
        if (game::alive(cref))
            game::stop_effect(cref.p, 0x1D491515u);
    }
    // P0-13: Only use the cTribeUI+0x94 expiry fast-path when Host's player_tribe()+0x11C (mpLeader) is non-null and
    // live, because cTribeModeStrategy::HandleSimulationUpdate dereferences mpLeader (+0xB5E / vcall) unconditionally
    // whenever cTribeUI+0x94 is non-empty. Otherwise fall back directly to unenchant_beastmaster_animal + ReselectBT.
    void* pt = player_tribe();
    void* pt_leader = (pt && skg::readable((const uint8_t*)pt + 0x11C, 4)) ? F<void*>(pt, 0x11C) : nullptr;
    bool pt_leader_live = pt_leader && game::listed(pt_leader, kMemberNoun) && !game::is_dead(pt_leader) &&
                          skg::readable(pt_leader, 0xB60);
    void* ui = (pt_leader_live && a_TribeUIGet_early) ? skg::cdecl_call<void*>(a_TribeUIGet_early) : nullptr;
    void** vec_b = (ui && skg::readable((const uint8_t*)ui + 0x94, 12) && skg::readable((const uint8_t*)ui + 0x1A0, 4))
                       ? F<void**>(ui, 0x94)
                       : nullptr;
    void** vec_e = vec_b ? F<void**>(ui, 0x98) : nullptr;
    void** vec_cap = vec_b ? F<void**>(ui, 0x9C) : nullptr;
    size_t ui_cap = (vec_b && vec_e == vec_b && vec_cap && vec_cap > vec_b) ? (size_t)(vec_cap - vec_b) : 0;
    size_t ui_pushed = 0;
    for (const auto& item : animals) {
        const auto& aref = item.animal;
        if (!game::alive(aref) || game::is_dead(aref.p))
            continue;
        bool is_dom = skg::readable((const uint8_t*)aref.p + 0xB65, 1) && F<uint8_t>(aref.p, 0xB65) != 0;
        if (tribe_logic::should_use_tribe_ui_bm_expiry(pt_leader_live, ui_pushed, ui_cap, is_dom) &&
            vtable_ok(aref.p, 0x08)) {
            vcall<void>(aref.p, 0); // AddRef for intrusive_ptr in cTribeUI+0x94
            vec_b[ui_pushed++] = aref.p;
        } else {
            void* live_tribe = game::alive(item.tribe) ? item.tribe.p : nullptr;
            unenchant_beastmaster_animal(aref.p, live_tribe);
        }
    }
    if (ui_pushed > 0 && ui && vec_b) {
        F<void**>(ui, 0x98) = vec_b + ui_pushed;
        F<float>(ui, 0x1A0) = 0.0f; // expires on the very next native cTribeUI::Update tick
    }
}

void beastmaster_host_tick(double now)
{
    if (!is_host() || !active())
        return;
    // Pass 2 #278 P0 #3: Also clear Host's own cTribeUI+0x94 immediately if player_tribe()+0x11C died/became null.
    if (void* pt = player_tribe(); pt && skg::readable(pt, 0x120)) {
        void* ldr = F<void*>(pt, 0x11C);
        if (!ldr || !game::listed(ldr, kMemberNoun) || game::is_dead(ldr))
            clear_host_tribe_ui_beastmaster();
    }
    for (size_t owner = 1; owner < 8; owner++) {
        auto& bm = g_beastmaster[owner];
        if (bm.animals.empty() && bm.expires_at <= 0.0)
            continue;
        bm.animals.erase(
            std::remove_if(bm.animals.begin(), bm.animals.end(),
                           [](const game::LiveRef& r) { return !game::alive(r) || game::is_dead(r.p); }),
            bm.animals.end());
        bool chief_dead = !game::alive(bm.chief) || game::is_dead(bm.chief.p);
        if (now >= bm.expires_at || chief_dead || bm.animals.empty()) {
            for (const auto& r : bm.animals)
                g_pending_bm_unenchant.push_back({r, bm.tribe});
            if (game::alive(bm.chief))
                g_pending_bm_chief_fx.push_back(bm.chief);
            bm = BeastmasterState{};
        }
    }
    if (H && !g_bm_unenchant_queued && (!g_pending_bm_unenchant.empty() || !g_pending_bm_chief_fx.empty())) {
        g_bm_unenchant_queued = true;
        H->run_outside_frame(flush_bm_unenchant_task, nullptr);
    }
}

static void flush_flying_fish_task(void*)
{
    g_fish_task_queued = false;
    if (!is_host() || game::mode_id() != modes::kTribe || !a_BundleMgrGet || !a_BundleCreate) {
        g_pending_fish_tasks.clear();
        return;
    }
    auto centers = std::move(g_pending_fish_tasks);
    g_pending_fish_tasks.clear();
    void* bmgr = skg::cdecl_call<void*>(a_BundleMgrGet);
    void* ground = (bmgr && skg::readable((const uint8_t*)bmgr + 0x1C, 4)) ? F<void*>(bmgr, 0x1C) : nullptr;
    void* cont = ground ? (uint8_t*)ground + 0x34 : nullptr;
    if (!cont)
        return;
    for (const auto& center : centers) {
        // BUG-1716: Project 4 bundle offsets onto planet surface tangent basis and snap to ground_radius.
        auto ring = tribe_logic::flying_fish_ring_positions(center.x, center.y, center.z, 2.5f);
        for (const auto& rp : ring) {
            void* b = thiscall<void*>(a_BundleCreate, bmgr, 5.0f, cont, 1); // type 1 = fish bundle
            if (!b)
                continue;
            net::Vec3 bp{rp.x, rp.y, rp.z};
            float gr = game::ground_radius(bp);
            float blen = std::sqrt(bp.x * bp.x + bp.y * bp.y + bp.z * bp.z);
            if (gr > 1.0f && blen > 1.0f) {
                float s = gr / blen;
                bp = {bp.x * s, bp.y * s, bp.z * s};
            }
            if (void* sp = game::cast(b, 0x1186577u); sp && vtable_ok(sp, 0x40)) {
                float p[3] = {bp.x, bp.y, bp.z};
                vcall<void>(sp, 0x38 / 4, (const float*)p);
            }
        }
        H->log(M, SK_INFO, "tribe: deterministic off-camera Flying Fish spawn at (%.1f,%.1f,%.1f) (BUG-1661/BUG-1716)",
               center.x, center.y, center.z);
    }
}

void flying_fish_host_tick(double now)
{
    if (!is_host() || !active() || g_pending_fish_spawns.empty())
        return;
    bool queued_any = false;
    for (auto it = g_pending_fish_spawns.begin(); it != g_pending_fish_spawns.end();) {
        if (it->spawned) {
            it = g_pending_fish_spawns.erase(it);
            continue;
        }
        if (now < it->trigger_at) {
            ++it;
            continue;
        }
        // BUG-1720: Defer a_BundleCreate outside SK_EV_FRAME (Present thread).
        if (g_pending_fish_tasks.size() < 8) {
            g_pending_fish_tasks.push_back(it->pos);
            queued_any = true;
        }
        it = g_pending_fish_spawns.erase(it);
    }
    if (queued_any && H && !g_fish_task_queued) {
        g_fish_task_queued = true;
        H->run_outside_frame(flush_flying_fish_task, nullptr);
    }
}

void traps_host_tick(double now)
{
    if (!is_host() || !active() || !C.sess || now - g_last_traps_tx < 0.8)
        return;
    g_last_traps_tx = now;
    std::vector<net::Vec3> positions;
    for (auto it = g_trap_owners.begin(); it != g_trap_owners.end();) {
        if (!game::listed(it->first, 0x061494BEu) || game::object_serial(it->first) != it->second.trap_serial) {
            it = g_trap_owners.erase(it);
            continue;
        }
        net::Vec3 p;
        if (game::object_position(it->first, p) && positions.size() < 24)
            positions.push_back(p);
        ++it;
    }
    // BUG-1716: Send n=0 reliably once when transitioning from non-empty to empty so Guests destroy final ghost traps.
    auto dec = tribe_logic::decide_trap_sync(positions.size(), g_traps_had_any);
    if (!dec.send)
        return;
    net::Writer w;
    w.u8(tribe_logic::kAnimTribeTraps);
    w.u8((uint8_t)positions.size());
    for (const auto& p : positions) {
        w.f32(p.x);
        w.f32(p.y);
        w.f32(p.z);
    }
    for (const auto& pl : C.sess->players())
        if (pl.id != C.sess->my_id()) {
            if (dec.reliable)
                C.sess->send_reliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
            else
                C.sess->send_unreliable_to(pl.id, net::MSG_TRIBE_ANIM, w);
        }
}

static void flush_guest_traps_task(void*)
{
    g_guest_traps_queued = false;
    if (!is_guest() || game::mode_id() != modes::kTribe || !o_TribeTrapCreate) {
        g_pending_guest_traps.clear();
        return;
    }
    auto want = std::move(g_pending_guest_traps);
    g_pending_guest_traps.clear();
    // Prune dead proxies and destroy live proxies absent from Host's authoritative `want` list (BUG-1716).
    for (auto it = g_guest_trap_proxies.begin(); it != g_guest_trap_proxies.end();) {
        if (!game::alive(*it)) {
            it = g_guest_trap_proxies.erase(it);
            continue;
        }
        net::Vec3 lp;
        bool matched = false;
        if (game::object_position(it->p, lp)) {
            for (const auto& wp : want) {
                if (net::dist(lp, wp) < 3.0f) {
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) {
            game::destroy_instance(it->p);
            it = g_guest_trap_proxies.erase(it);
            continue;
        }
        ++it;
    }
    for (const auto& wp : want) {
        bool found = false;
        for (const auto& ref : g_guest_trap_proxies) {
            net::Vec3 lp;
            if (game::object_position(ref.p, lp) && net::dist(lp, wp) < 3.0f) {
                found = true;
                break;
            }
        }
        if (found || g_guest_trap_proxies.size() >= 24)
            continue;
        void* nm = game::noun_manager();
        if (nm)
            if (void* trap = o_TribeTrapCreate(nm)) {
                if (void* sp = game::cast(trap, 0x1186577u); sp && vtable_ok(sp, 0x40)) {
                    float p[3] = {wp.x, wp.y, wp.z};
                    vcall<void>(sp, 0x38 / 4, (const float*)p);
                    // Pass 2 #302 P1 #31: Arm visual trap proxy (state 2, active flag +0x110 = 1, armed model).
                    if (vtable_ok(sp, 0x98)) {
                        static const uint32_t kArmedTrapKey[3] = {0x1E42E0C5u, 0u, 0xF37C24E6u};
                        vcall<void>(sp, 0x94 / 4, (const uint32_t*)kArmedTrapKey);
                    }
                }
                if (a_AnimalTrapSetState)
                    thiscall<void>(a_AnimalTrapSetState, trap, 2);
                else if (skg::readable((const uint8_t*)trap + 0x108, 4))
                    F<int>(trap, 0x108) = 2;
                if (skg::readable((const uint8_t*)trap + 0x110, 4))
                    F<uint32_t>(trap, 0x110) = 1u;
                g_guest_trap_proxies.push_back(game::LiveRef{trap, game::object_serial(trap), 0x061494BEu});
            }
    }
}

void on_tribe_traps_msg(net::Reader& r)
{
    if (!is_guest() || game::mode_id() != modes::kTribe || local_play())
        return;
    uint8_t n = r.u8();
    if (!r.ok() || n > 24)
        return;
    std::vector<net::Vec3> pts;
    for (uint8_t i = 0; i < n && r.ok(); i++) {
        net::Vec3 p{r.f32(), r.f32(), r.f32()};
        if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z))
            pts.push_back(p);
    }
    if (!r.ok())
        return;
    g_pending_guest_traps = std::move(pts);
    if (H && !g_guest_traps_queued) {
        g_guest_traps_queued = true;
        H->run_outside_frame(flush_guest_traps_task, nullptr);
    }
}

void animals_init()
{
    if (uintptr_t a = H->sym("SporeCoop::cTribeTrap_Create")) // BUG-1643
        H->hook_create(M, (void*)a, (void*)h_TribeTrapCreate, (void**)&o_TribeTrapCreate);
    if (uintptr_t a = H->sym("SporeCoop::cTribeTrap_Trigger")) // BUG-1643
        H->hook_create(M, (void*)a, (void*)h_TribeTrapTrigger, (void**)&o_TribeTrapTrigger);
    if (uintptr_t a = H->sym("SporeCoop::BT_FireworksReaction")) // BUG-1643
        H->hook_create(M, (void*)a, (void*)h_BTFireworksReaction, (void**)&o_BTFireworksReaction);
    if (uintptr_t a = H->sym("SporeCoop::BT_BundleNodeTick")) // BUG-1644
        H->hook_create(M, (void*)a, (void*)h_BTBundleNodeTick, (void**)&o_BTBundleNodeTick);
    a_TribeUIGet_early = H->sym("SporeCoop::cTribeUI_Get");
    if (uintptr_t a = H->sym("SporeCoop::BT_Beastmaster")) // BUG-1643
        H->hook_create(M, (void*)a, (void*)h_BTBeastmaster, (void**)&o_BTBeastmaster);
    if (uintptr_t a = H->sym("SporeCoop::BT_FlyingFish")) // BUG-1661
        H->hook_create(M, (void*)a, (void*)h_BTFlyingFish, (void**)&o_BTFlyingFish);
    if (uintptr_t a = H->sym("SporeCoop::Tribe_AllianceCelebration")) // BUG-1644
        H->hook_create(M, (void*)a, (void*)h_TribeAllianceCelebration, (void**)&o_TribeAllianceCelebration);
    // P1-27: Hook SOCIAL_BAND_Activate (EP1 0x00DA59A0, rebased via H->rebase) with verified prologue bytes.
    if (uintptr_t a = H->rebase(kEP1_SocialBandActivate); a && skg::readable((const void*)a, 12)) {
        static constexpr uint8_t kSbaPrologue[12] = {0x83, 0xEC, 0x18, 0x53, 0x8B, 0x5C,
                                                     0x24, 0x20, 0x56, 0x57, 0x85, 0xDB};
        if (std::memcmp((const void*)a, kSbaPrologue, sizeof(kSbaPrologue)) == 0)
            H->hook_create(M, (void*)a, (void*)h_SocialBandActivate, (void**)&o_SocialBandActivate);
    }
    // Pass 2 #278 P0 #3: Hook cTribeModeStrategy::HandleSimulationUpdate (EP1 0x00CDF080) to guard null leader +0x94.
    if (uintptr_t a = H->rebase(0x00CDF080u); a && skg::readable((const void*)a, 15)) {
        static constexpr uint8_t kSimSig[15] = {0x81, 0xEC, 0x90, 0x00, 0x00, 0x00, 0xF3, 0x0F,
                                                0x10, 0x8C, 0x24, 0x98, 0x00, 0x00, 0x00};
        if (std::memcmp((const void*)a, kSimSig, sizeof(kSimSig)) == 0)
            H->hook_create(M, (void*)a, (void*)h_TribeSimUpdate, (void**)&o_TribeSimUpdate);
    }
    // Pass 2 #278 P1 #5 + #311 Guardrail B: Hook BT_DeliverGift (EP1 0x00DBB7D0) to isolate npc+0x2CC decay timer.
    if (uintptr_t a = H->rebase(0x00DBB7D0u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kDgSig[16] = {0x83, 0xEC, 0x58, 0x53, 0x55, 0x56, 0x8B, 0x74,
                                               0x24, 0x7C, 0x83, 0x3E, 0x01, 0x57, 0x8B, 0x7C};
        if (std::memcmp((const void*)a, kDgSig, sizeof(kDgSig)) == 0)
            H->hook_create(M, (void*)a, (void*)h_BTDeliverGift, (void**)&o_BTDeliverGift);
    }
    // Pass 2 #278 P1 #6: Hook Fireworks OrderNode dtor (EP1 0x00DB3BA0) to pass exact caster tribe to Celebration.
    if (uintptr_t a = H->rebase(0x00DB3BA0u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kFwSig[16] = {0x56, 0x8B, 0x74, 0x24, 0x08, 0x8B, 0x86, 0xA8,
                                               0x01, 0x00, 0x00, 0x85, 0xC0, 0x74, 0x09, 0x50};
        if (std::memcmp((const void*)a, kFwSig, sizeof(kFwSig)) == 0)
            H->hook_create(M, (void*)a, (void*)h_FireworksOrderDtor, (void**)&o_FireworksOrderDtor);
    }
    // Pass 2 #302 P1 #31: Resolve cAnimalTrap::SetState (EP1 0x00BCBAD0) for armed Guest trap proxy state.
    if (uintptr_t a = H->rebase(0x00BCBAD0u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kTrapSig[16] = {0x8B, 0x44, 0x24, 0x04, 0x89, 0x81, 0x08, 0x01,
                                                 0x00, 0x00, 0x83, 0xF8, 0x05, 0x75, 0x0A, 0xC7};
        if (std::memcmp((const void*)a, kTrapSig, sizeof(kTrapSig)) == 0)
            a_AnimalTrapSetState = a;
    }
}

void animals_coop_init()
{
    a_SetupDomHerd = H->sym("SporeCoop::cTribe_SetupDomesticatedHerd"); // BUG-1642 / BUG-1660
    // P0-13: Derive cCreatureBase::ReselectBT (EP1-2024 0x00C04440, GOG-2016 0x00C04400 = Citizen_BTTerminate - 0x90C0)
    // verified against exact 24-byte prologue shared by both EP1-2024 and GOG-2016.
    if (a_BTTerminate > 0x90C0u) {
        static constexpr uint8_t kReselectPrologue[24] = {
            0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x58, 0x8B, 0x50, 0x14, 0x8D, 0x4E, 0x58,
            0x6A, 0x01, 0xFF, 0xD2, 0x8B, 0x86, 0x58, 0x0B, 0x00, 0x00, 0x8B, 0xC8};
        uintptr_t cand = a_BTTerminate - 0x90C0u;
        if (skg::readable((const void*)cand, sizeof(kReselectPrologue)) &&
            std::memcmp((const void*)cand, kReselectPrologue, sizeof(kReselectPrologue)) == 0) {
            a_ReselectBT = cand;
        }
    }
    a_SpecRelMgrGet_ani = H->sym("Simulator::cSpeciesRelationshipManager::Get"); // BUG-2042
    a_SpecRelRecord_ani = H->sym("SporeCoop::SpeciesRelationMap_Record"); // BUG-2042
    a_BundleMgrGet = H->sym("Simulator::cBundleManager::Get");          // BUG-1661
    a_BundleCreate = H->sym("Simulator::cBundleManager::CreateBundles"); // BUG-1661
}

void animals_save_strip(std::unordered_set<void*>& strip_now)
{
    for (const auto& ref : g_guest_trap_proxies) {
        if (game::alive(ref))
            strip_now.insert(ref.p);
    }
}

void animals_session_end()
{
    for (const auto& ref : g_guest_trap_proxies) {
        if (game::mode_id() == modes::kTribe && game::alive(ref))
            game::destroy_instance(ref.p);
    }
    g_guest_trap_proxies.clear();
}

} // namespace tribe
