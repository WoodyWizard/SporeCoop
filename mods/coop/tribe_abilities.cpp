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
#include "own_world.h"
#include "savestrip.h"
#include "settings.h"
#include "social.h"
#include "sporekit_game.hpp"
#include "wsync.h"
#include "net/validate.h"

using skg::thiscall;
using skg::vcall;

namespace tribe {

struct ActiveConsAbility {
    game::LiveRef chief;
    game::LiveRef tribe;
    double until = 0.0;
    bool together = false;
    int ab_type = 0;
};
static ActiveConsAbility g_cons_active[8];
static bool g_in_guest_cons_use = false;
CALL_GUARD("tribe.guest_cons_use", g_in_guest_cons_use);
LIFECYCLE_STATE("tribe.cons_active", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] {
                    for (auto& ac : g_cons_active)
                        ac = ActiveConsAbility{};
                },
                []() -> size_t {
                    size_t n = 0;
                    for (const auto& ac : g_cons_active)
                        if (ac.chief || ac.tribe)
                            n++;
                    return n;
                });

void* active_consequence_caster(int ab_type, void** out_chief)
{
    if (out_chief)
        *out_chief = nullptr;
    if (!is_host())
        return nullptr;
    double now = H ? H->time_seconds() : 0.0;
    const ActiveConsAbility* best = nullptr;
    for (const auto& ac : g_cons_active) {
        if (now >= ac.until || !game::alive(ac.tribe) || !game::alive(ac.chief))
            continue;
        if (ab_type != 0 && ac.ab_type != ab_type)
            continue;
        if (!best || ac.until > best->until)
            best = &ac;
    }
    if (!best)
        return nullptr;
    if (out_chief)
        *out_chief = best->chief.p;
    return best->tribe.p;
}

bool cons_active_match(void* self, void* bt_tribe, double now, bool& out_together)
{
    for (const auto& ac : g_cons_active) {
        if (ac.chief.p == self && ac.tribe.p == bt_tribe && now < ac.until && game::alive(ac.chief) &&
            game::alive(ac.tribe)) {
            out_together = ac.together;
            return true;
        }
    }
    return false;
}

void* cons_spoof_tribe_for_citizen(void* c)
{
    if (!is_host() || !tribe_rivals::active() || !is_citizen(c) || game::is_dead(c))
        return nullptr;
    if (!skg::readable((uint8_t*)c + kOwnerTribeOff, 4) || !skg::readable((uint8_t*)c + 0xB4C, 4))
        return nullptr;
    void* t = F<void*>(c, kOwnerTribeOff);
    if (!t || t == player_tribe() || !tribe_rivals::is_player_owned_tribe(t))
        return nullptr;
    uint8_t* ai = F<uint8_t*>(c, 0xB4C);
    if (!ai || !skg::readable(ai, 0x620))
        return nullptr;
    uint32_t node = *(uint32_t*)(ai + 0x1D8);
    // Never spoof during chieftain knockout (0x05CA7FA7) so Host's HUD doesn't react to Guest's knockout.
    if (node == 0x05CA7FA7u)
        return nullptr;
    int active_action = -1;
    uint8_t* head = ai + 0x60C;
    uint8_t* first = *(uint8_t**)head;
    if (first && first != head && skg::readable(first, 0x10))
        active_action = *(int*)(first + 8);
    // BUG-1644: Record Guest gift basket drop location so BT_BundleNodeTick attributes dropped baskets to Guest.
    if (active_action == 9 || node == 0x0462855Eu)
        record_recent_tribe_event(g_recent_gift_drops, t, game::position(c), H ? H->time_seconds() : 0.0, 120.0);
    if (tribe_logic::should_spoof_rivals_citizen_bt(active_action, node))
        return t;
    double now = H ? H->time_seconds() : 0.0;
    for (const auto& ac : g_cons_active) {
        if (!ac.together && ac.chief.p == c && ac.tribe.p == t && now < ac.until && game::alive(ac.chief) &&
            game::alive(ac.tribe))
            return t;
    }
    return nullptr;
}

// ---------------- BUG-1561: Tribal guest social befriending ----------------
// In Together mode, guests previously could not befriend NPC villages:
// 1. ChooseInputActionID (0xCCF130) returned 0x2B ("Select your Chieftain") whenever playerTribe->mpLeader was not
//    selected (guests cannot select the host's mpLeader).
// 2. AbilityBar_Rebuild (0xD49400) was never called on guests when the host bought/synced instrument racks, leaving
//    row 0 empty (-1) so keys 1/2/3 and HUD instrument buttons did nothing.
// 3. AbilityBar_Status (0xD49220 -> 0xD1FB30) and AbilityBar_Use (0xD49560 -> 0xD1FE00) inspected local mirrors' AI
//    (node 0xB46E8803 + SocialSession), which never runs on guests (h_BTTick skips mirrors).
// 4. The native Tribal social progress meter ([TribeGameUI+0x50]) was never synced or shown on guests.
uintptr_t a_TribeAbilities, a_CreatureAbilityIndex, a_BTPostStimulus, a_BarStatus;
static uintptr_t a_BarPtr, a_BarRebuild, a_BarAbility, a_RemoveProp,
    a_SocialMeterVis, a_PerfSucceeded, a_TribeUIGet, a_RelMgrGet, a_RelCalc, a_RelLevel;
static uintptr_t a_AbilityUse; // BUG-1564

void on_ability_use(void* c, int ab_idx)
{
    if (!g_in_guest_cons_use && is_host() && active() && game::mode_id() == modes::kTribe && c && is_citizen(c) &&
        ab_idx >= 0 && vtable_ok(c, 0xB8) && skg::readable((const uint8_t*)c + kOwnerTribeOff, 4)) {
        void* ct = F<void*>(c, kOwnerTribeOff);
        if (ct && ct == player_tribe()) {
            void* ab = vcall<void*>(c, 0xB4 / 4, ab_idx);
            if (ab && skg::readable(ab, 0x10)) {
                int ab_type = F<int>(ab, 0x08);
                if (tribe_logic::is_consequence_ability_type(ab_type)) {
                    double now = H ? H->time_seconds() : 0.0;
                    g_cons_active[0] = {game::live_ref(c, kMemberNoun), game::live_ref(ct, kTribeNoun), now + 20.0,
                                        false, ab_type};
                    if (ab_type == tribe_logic::kConsAbilityFireworks)
                        record_recent_tribe_event(g_recent_fireworks, ct, game::position(c), now, 25.0);
                }
            }
        }
    }
}
using BarStatus_t = int(SK_CDECL*)(int);
static BarStatus_t o_BarStatus;
using SelectedCD_t = float(SK_CDECL*)(int); // BUG-2038
static SelectedCD_t o_SelectedCD = nullptr;

// ---------------- BUG-2038: Tribal AbilityBar radial cooldown sweeps ----------------
static bool g_ability_cd_sweep_fix = true;
COOP_FIX("tribe.ability_cd_sweep", "BUG-2038", g_ability_cd_sweep_fix,
         "tribe: sync radial AbilityBar cooldown sweeps for consequence (52..57), weapon (1..3), and instrument (4..6) buttons");

// ---------------- BUG-2042: Tribal Social Performance Meter polish ----------------
static bool g_social_ui_polish_fix = true;
COOP_FIX("tribe.social_ui_polish", "BUG-2042", g_social_ui_polish_fix,
         "tribe: gate social meter open on performance state >= 4, filter distant Together sessions, preserve fail drain, and reset on back-to-back sessions");

// ---------------- BUG-1564: Guest Tribe consequence abilities ----------------
static bool g_guest_cons_fix = true;
COOP_FIX("tribe.guest_consequence", "BUG-1564", g_guest_cons_fix,
         "tribe: route guest Tribe consequence abilities (Traps, Refreshing Storm, Flying Fish, Fire Bombs, Fireworks, Beastmaster) to host validated against own cards and tribe");
static uint32_t g_cons_ab_tx = 0, g_cons_ab_rx = 0, g_cons_ab_ran = 0, g_cons_ab_denied = 0;
static tribe_logic::ConsequenceQueue g_cons_pending;
static tribe_logic::ConsCooldowns g_cons_cd;       // host per-player guard cooldown
static tribe_logic::ConsCooldowns g_guest_cons_cd; // guest local HUD feedback cooldown
static double g_guest_cons_cd_total[tribe_logic::kConsAbilitySlots] = {};  // BUG-2038
static double g_host_shared_cd_total[tribe_logic::kConsAbilitySlots] = {}; // BUG-2038
static bool g_host_sweep_owned[tribe_logic::kConsAbilitySlots] = {};       // BUG-2038
// BUG-1674 & GD-13 (BUG-1810): Clear persistent consequence cooldowns ONLY on session/world reset (never on kPlayerLeave);
// clear slot-indexed active spoof pointers and local guest HUD cooldowns on kPlayerLeave.
LIFECYCLE_STATE(
    "tribe.cons_cd", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_cons_pending.clear();
        g_cons_cd.clear();
        g_guest_cons_cd.clear();
        for (int s = 0; s < tribe_logic::kConsAbilitySlots; s++) {
            g_guest_cons_cd_total[s] = 0.0;
            g_host_shared_cd_total[s] = 0.0;
            g_host_sweep_owned[s] = false;
        }
    },
    []() -> size_t { return g_cons_pending.size() + g_cons_cd.active_entries() + g_guest_cons_cd.active_entries(); });
struct HostSocialEdge {
    double sent_at = -100.0;
    bool was_active = false;
    uint8_t last_state = 0;
    uint8_t last_can = 0;
    uint8_t last_out = 0;
    uint32_t last_ss_idx = tribe_logic::kNoSocialSession;
};
static HostSocialEdge g_hsoc_riv[8];
PLAYER_STATE(
    "tribe.cons_cd",
    [](uint8_t id) {
        g_cons_pending.forget(id);
        g_guest_cons_cd.clear_player(id);
        if (id < 8) {
            g_cons_active[id] = ActiveConsAbility{};
            g_hsoc_riv[id] = HostSocialEdge{};
        }
    },
    [](uint8_t id) -> size_t {
        if (id >= 8)
            return 0;
        size_t n = g_cons_pending.held(id) + ((g_cons_active[id].chief || g_cons_active[id].tribe) ? 1 : 0);
        if (g_hsoc_riv[id].was_active || g_hsoc_riv[id].last_ss_idx != tribe_logic::kNoSocialSession)
            n++;
        for (int s = 0; s < tribe_logic::kConsAbilitySlots; s++)
            if (g_guest_cons_cd.ready_at[id][s] > 0.0)
                n++;
        return n;
    });

static uint32_t local_cplayer_card(int stage)
{
    if (stage < 0 || stage >= history::kStages)
        return 0;
    void* nm = game::noun_manager();
    if (!nm || !skg::readable((uint8_t*)nm + 0x74, 4))
        return 0;
    void* p = F<void*>(nm, 0x74);
    if (!p || !skg::readable((uint8_t*)p + history::kCardsOff + 4 * stage, 4))
        return 0;
    uint32_t v = F<uint32_t>(p, history::kCardsOff + 4 * stage);
    return history::valid_card(stage, v) ? v : 0;
}

static int tribe_consequence_ability_type(int bar_idx)
{
    if (game::mode_id() != modes::kTribe || !a_BarAbility || bar_idx < 0)
        return 0;
    void* ab = skg::cdecl_call<void*>(a_BarAbility, bar_idx);
    if (!ab || !skg::readable(ab, 0x10))
        return 0;
    if (F<int>(ab, 0x0C) != 4)
        return 0;
    int t = F<int>(ab, 0x08);
    return tribe_logic::is_consequence_ability_type(t) ? t : 0;
}

static int chieftain_ability_index_for_type(void* chief, int ab_type)
{
    if (!chief || !tribe_logic::is_consequence_ability_type(ab_type) || !skg::readable(chief, 4))
        return -1;
    // BUG-1864: Temporarily grant 0xB staff slot when held tool has 0 tool slots so GetAbilityCount (0x00C24DB0)
    // includes species_count + 6 (Beastmaster type 57) in addition to 52..56.
    int dummy_held = 0;
    bool need_staff = is_citizen(chief) && skg::readable((const uint8_t*)chief + kHeldToolOff, 4) &&
                      tribe_logic::needs_staff_slot_for_consequence(F<int>(chief, kHeldToolOff));
    int& held_slot = need_staff ? F<int>(chief, kHeldToolOff) : dummy_held;
    ScopedTribeInt staff_guard(held_slot, 0xB, need_staff, "tribe.cons_idx_staff");
    int n = vcall<int>(chief, 0xB0 / 4);
    if (n <= 0 || n > 64)
        return -1;
    for (int i = 0; i < n; i++) {
        void* ab = vcall<void*>(chief, 0xB4 / 4, i);
        if (ab && skg::readable(ab, 0x10) && F<int>(ab, 0x08) == ab_type)
            return i;
    }
    return -1;
}

static bool chieftain_ability_on_native_cd(void* chief, int ab_idx)
{
    // BUG-1580: Bounds-check against the +0xC28..+0xC2C vector length and check the playing (+0xBEC) / recharging
    // (+0xBF8) bitmasks so uninitialized/stale 0.0f entries (which cCreatureBase::Update 0xC15540 never recharges)
    // do not cause permanent false OnCooldown denials.
    if (!chief || ab_idx < 0 || ab_idx >= 88 || !skg::readable((uint8_t*)chief + 0xBEC, 0x44))
        return false;
    uint8_t* cd = F<uint8_t*>(chief, 0xC28);
    uint8_t* cd_end = F<uint8_t*>(chief, 0xC2C);
    if (!cd || !cd_end || cd_end < cd)
        return false;
    size_t count = (size_t)(cd_end - cd) / 0x10u;
    if ((size_t)ab_idx >= count || !skg::readable(cd + (size_t)ab_idx * 0x10u, 8))
        return false;
    size_t word = (size_t)ab_idx >> 5;
    uint32_t playing = F<uint32_t>(chief, 0xBEC + word * 4);
    uint32_t recharging = F<uint32_t>(chief, 0xBF8 + word * 4);
    float& pct = *(float*)(cd + (size_t)ab_idx * 0x10u + 4);
    bool on_cd = tribe_logic::native_ability_on_cooldown(ab_idx, count, playing, recharging, pct);
    if (!on_cd && (!std::isfinite(pct) || pct < 1.0f))
        pct = 1.0f; // repair stale 0.0f cooldown slot so PlayAbility (0xC19881) accepts it
    return on_cd;
}

static float chieftain_ability_recharge_sec(void* chief, int ab_idx)
{
    if (!chief || ab_idx < 0 || !skg::readable(chief, 4))
        return 0.0f;
    int dummy_held = 0;
    bool need_staff = is_citizen(chief) && skg::readable((const uint8_t*)chief + kHeldToolOff, 4) &&
                      tribe_logic::needs_staff_slot_for_consequence(F<int>(chief, kHeldToolOff));
    int& held_slot = need_staff ? F<int>(chief, kHeldToolOff) : dummy_held;
    ScopedTribeInt staff_guard(held_slot, 0xB, need_staff, "tribe.cons_rech_staff");
    void* ab = vcall<void*>(chief, 0xB4 / 4, ab_idx);
    if (!ab || !skg::readable((uint8_t*)ab + 0x9C, 4))
        return 0.0f;
    return F<float>(ab, 0x9C);
}

bool guest_request_consequence_ability(int ab_type)
{
    if (!g_guest_cons_fix || !is_guest() || !active() || !tribe_logic::is_consequence_ability_type(ab_type))
        return false;
    void* pt = player_tribe();
    net::Vec3 pos = pt ? tribe_pos(pt) : net::Vec3{};
    net::Writer w;
    w.u8(tribe_logic::kCmdConsequenceAbility);
    w.u8(0); // no member ids needed: host resolves sender's own tribe chieftain
    w.u32((uint32_t)ab_type);
    write_target(w, {});
    w.f32(pos.x);
    w.f32(pos.y);
    w.f32(pos.z);
    C.sess->send_reliable_to(0, net::MSG_TRIBE_CMD, w);
    g_cmds_sent++;
    g_cons_ab_tx++;
    if (H)
        g_guest_cons_cd.mark_used(C.sess ? C.sess->my_id() : 1, ab_type, H->time_seconds(), 2.0);
    return true;
}

static void host_send_combat_and_cd(uint8_t pid, double now);

bool citizen_knocked_out(void* c)
{
    if (!c || !game::listed(c, kMemberNoun))
        return true;
    bool dead = game::is_dead(c);
    float hp = game::health(c);
    uint32_t flags = skg::readable((const uint8_t*)c + 0xB58, 4) ? F<uint32_t>(c, 0xB58) : 0u;
    uint32_t node = 0;
    if (skg::readable((const uint8_t*)c + 0xB4C, 4)) {
        uint8_t* ai = F<uint8_t*>(c, 0xB4C);
        if (ai && skg::readable(ai + 0x1D8, 4))
            node = *(uint32_t*)(ai + 0x1D8);
    }
    return tribe_rivals::is_citizen_knocked_out(dead, hp, flags, node);
}

static size_t citizen_cd_count(void* c)
{
    if (!c || !skg::readable((const uint8_t*)c + 0xC28, 8))
        return 0;
    uint8_t* b = F<uint8_t*>(c, 0xC28);
    uint8_t* e = F<uint8_t*>(c, 0xC2C);
    if (!b || !e || e < b)
        return 0;
    size_t bytes = (size_t)(e - b);
    if (bytes > 128u * 0x10u)
        return 0;
    return bytes / 0x10u;
}

static int citizen_held_tool_safe(void* c)
{
    return (c && skg::readable((const uint8_t*)c + kHeldToolOff, 4)) ? F<int>(c, kHeldToolOff) : 0;
}

static tribe_logic::ConsequenceTarget consequence_target(uint8_t from)
{
    if (!g_guest_cons_fix || !active() || !is_host() || !from || from >= net::kMaxPlayers || game::leaving_stage() ||
        !net::is_player(*C.sess, from) || own_world::peer_elsewhere(from))
        return {};
    const bool rivals = tribe_rivals::active();
    void* t = rivals ? tribe_rivals::tribe_of_player(from) : player_tribe();
    return {game::live_ref(t, kTribeNoun), game::stage_epoch(modes::kTribe), rivals, stable_player_key(from)};
}

static bool run_consequence_ability(uint8_t from, int ab_type, const tribe_logic::ConsequenceTarget& target)
{
    uint32_t cell_card = history::player_card(from, history::kCell);
    uint32_t creat_card = history::player_card(from, history::kCreature);
    // BUG-1778 (TRIBE-16): Fall back Cell and Creature cards independently when one stage has no per-player record.
    if (cell_card == 0)
        cell_card = history::player_card(0, history::kCell);
    if (creat_card == 0)
        creat_card = history::player_card(0, history::kCreature);
    const bool rivals_on = target.rivals;
    void* target_tribe = target.tribe.p;
    void* chief = nullptr;
    void* orig_tribe_chief = nullptr;
    bool temp_swap_chief = false;
    int ab_idx = -1;
    if (target_tribe && skg::readable(target_tribe, 0x120)) {
        orig_tribe_chief = F<void*>(target_tribe, 0x11C);
        if (!rivals_on) {
            // BUG-1643 / BUG-1661 / BUG-1716 / BUG-1775 / BUG-2029: Prefer an unarmed/co-chief Guest member first;
            // if all Guest members hold tools (1..6), fall back to any live adult Guest member using ScopedTribeInt
            // to swap kHeldToolOff -> 0xB (1 tool slot) so GetAbilityCount/GetAbility never query NULL+8.
            auto try_together_cand = [&](void* cand, bool allow_armed) -> bool {
                if (!cand || !game::listed(cand, kMemberNoun) || citizen_knocked_out(cand) ||
                    F<void*>(cand, kOwnerTribeOff) != target_tribe)
                    return false;
                int held = citizen_held_tool_safe(cand);
                if (!allow_armed && held >= 1 && held <= 6)
                    return false;
                int dummy_held = 0;
                bool need_staff = skg::readable((const uint8_t*)cand + kHeldToolOff, 4) &&
                                  tribe_logic::needs_staff_slot_for_consequence(held);
                int& held_slot = need_staff ? F<int>(cand, kHeldToolOff) : dummy_held;
                if (cand == orig_tribe_chief) {
                    int idx = -1;
                    {
                        ScopedTribeInt staff_guard(held_slot, 0xB, need_staff, "tribe.cons_probe_staff");
                        idx = chieftain_ability_index_for_type(cand, ab_type);
                        if (idx >= 0 && (size_t)idx >= citizen_cd_count(cand) && has_body(cand) && vtable_ok(cand, 0xB0))
                            vcall<bool>(cand, 0xAC / 4, 1); // BUG-1857 / BUG-1864: resize +0xC28 via native allocator
                    }
                    if (!tribe_logic::can_temp_lead_for_consequence(held, idx, citizen_cd_count(cand), allow_armed))
                        return false;
                    chief = cand;
                    ab_idx = idx;
                    temp_swap_chief = false;
                    return true;
                }
                int idx = -1;
                {
                    ScopedTribeLeader probe(target_tribe, cand, true, "tribe.cons_probe", true);
                    ScopedTribeInt staff_guard(held_slot, 0xB, need_staff, "tribe.cons_probe_staff");
                    idx = chieftain_ability_index_for_type(cand, ab_type);
                    // BUG-1857 / BUG-1864 / BUG-2029: Grow +0xC28 while cand holds tribe+0x11C + temporary 0xB staff slot
                    // so all 6 consequence slots (including Beastmaster 57) fit cleanly.
                    if (idx >= 0 && (size_t)idx >= citizen_cd_count(cand) && has_body(cand) && vtable_ok(cand, 0xB0))
                        vcall<bool>(cand, 0xAC / 4, 1);
                }
                if (!tribe_logic::can_temp_lead_for_consequence(held, idx, citizen_cd_count(cand), allow_armed))
                    return false;
                chief = cand;
                ab_idx = idx;
                temp_swap_chief = true;
                return true;
            };
            auto pick_pass = [&](bool allow_armed) {
                auto it = g_chief.find(from);
                if (it != g_chief.end())
                    try_together_cand(it->second, allow_armed);
                if (!chief) {
                    for (void* c : members(target_tribe)) {
                        if (c && owner_of(c) == from && skg::readable((const uint8_t*)c + kAgeOff, 1) &&
                            F<uint8_t>(c, kAgeOff) == 1 && try_together_cand(c, allow_armed))
                            break;
                    }
                }
                if (!chief) {
                    // BUG-1864: Shared Chieftain fallback when total living < players and `from` has 0 living members.
                    for (void* c : members(target_tribe)) {
                        if (c && can_share_chieftain(from, owner_of(c)) &&
                            skg::readable((const uint8_t*)c + kAgeOff, 1) && F<uint8_t>(c, kAgeOff) == 1 &&
                            try_together_cand(c, allow_armed))
                            break;
                    }
                }
            };
            pick_pass(false);
            if (!chief)
                pick_pass(true);
        } else {
            chief = orig_tribe_chief;
            if (!chief || !game::listed(chief, kMemberNoun) || game::is_dead(chief)) {
                chief = nullptr;
                for (void* c : members(target_tribe)) {
                    if (c && game::listed(c, kMemberNoun) && !citizen_knocked_out(c) &&
                        skg::readable((const uint8_t*)c + kAgeOff, 1) && F<uint8_t>(c, kAgeOff) == 1) {
                        if (a_SetChieftain) {
                            thiscall<void>(a_SetChieftain, target_tribe, c);
                            chief = F<void*>(target_tribe, 0x11C);
                        }
                        break;
                    }
                }
            } else if (citizen_knocked_out(chief)) {
                chief = nullptr; // BUG-1778 (TRIBE-16): reject KO'd chieftain without replacing them
            }
            if (chief) {
                int held = citizen_held_tool_safe(chief);
                int dummy_held = 0;
                bool need_staff = skg::readable((const uint8_t*)chief + kHeldToolOff, 4) &&
                                  tribe_logic::needs_staff_slot_for_consequence(held);
                int& held_slot = need_staff ? F<int>(chief, kHeldToolOff) : dummy_held;
                ScopedTribeInt staff_guard(held_slot, 0xB, need_staff, "tribe.cons_probe_staff");
                ab_idx = chieftain_ability_index_for_type(chief, ab_type);
                if (ab_idx >= 0 && (size_t)ab_idx >= citizen_cd_count(chief) && has_body(chief) && vtable_ok(chief, 0xB0))
                    vcall<bool>(chief, 0xAC / 4, 1); // BUG-1857 / BUG-1864: ensure +0xC28 covers consequence slot
                if (!tribe_logic::can_temp_lead_for_consequence(held, ab_idx, citizen_cd_count(chief), true))
                    ab_idx = -1;
            }
        }
    }
    // P0-13: In Together mode, if Host's Chieftain (playerTribe+0x11C) is dead/null and BT_Beastmaster isolation
    // hook is unavailable, refuse Guest Beastmaster so cTribeUI+0x94 cannot be left populated with null +0x11C.
    if (!rivals_on && ab_type == tribe_logic::kConsAbilityBeastmaster &&
        (!orig_tribe_chief || game::is_dead(orig_tribe_chief)) && !beastmaster_isolated_ready()) {
        chief = nullptr;
        ab_idx = -1;
    }
    ScopedTribeLeader chief_swap_guard(target_tribe, chief, temp_swap_chief && target_tribe != nullptr,
                                       "tribe.cons_chief", true);
    int dummy_use_held = 0;
    bool chief_need_staff = chief && skg::readable((const uint8_t*)chief + kHeldToolOff, 4) &&
                            tribe_logic::needs_staff_slot_for_consequence(F<int>(chief, kHeldToolOff));
    int& chief_use_held_slot = chief_need_staff ? F<int>(chief, kHeldToolOff) : dummy_use_held;
    ScopedTribeInt chief_staff_guard(chief_use_held_slot, 0xB, chief_need_staff, "tribe.cons_use_staff");
    double now = H ? H->time_seconds() : 0.0;
    // GD-13 (BUG-1810): Key host cooldowns by persistent store::key_of(from) (survives DC-rejoin) and apply
    // a shared party-scaled cooldown across the shared tribe in Together mode to prevent 4x stacking.
    const auto& pkey = target.player;
    bool on_cd = g_cons_cd.on_cooldown_key(pkey, ab_type, now) ||
                 (!rivals_on && g_cons_cd.shared_on_cooldown(ab_type, now)) ||
                 (rivals_on && ab_idx >= 0 && chieftain_ability_on_native_cd(chief, ab_idx));
    auto res = tribe_logic::validate_consequence_ability(g_guest_cons_fix, ab_type, cell_card, creat_card,
                                                         target_tribe != nullptr, chief != nullptr && ab_idx >= 0,
                                                         on_cd);
    if (res != tribe_logic::ConsAbilityResult::Allow || !a_AbilityUse) {
        g_cons_ab_denied++;
        H->log(M, SK_INFO,
               "tribe: denied guest %u consequence ability %d (%s): reason=%u cards=(%08X,%08X) tribe=%p chief=%p idx=%d (BUG-1564)",
               (unsigned)from, ab_type, tribe_logic::consequence_ability_name(ab_type), (unsigned)res, cell_card,
               creat_card, target_tribe, chief, ab_idx);
        return false;
    }
    if (from < 8)
        g_cons_active[from] = {game::live_ref(chief, kMemberNoun), game::live_ref(target_tribe, kTribeNoun),
                               now + 20.0, temp_swap_chief, ab_type};
    if (temp_swap_chief && ab_idx >= 0 && ab_idx < 88 && skg::readable((uint8_t*)chief + 0xBF8, 0x38)) {
        // BUG-1864: Non-leader citizens are not recharged on consequence slots by cCreatureBase::Update (0x00C15540),
        // so clear stale native recharging bit/pct once g_cons_cd already approved this cast.
        size_t word = (size_t)ab_idx >> 5;
        uint32_t bit = 1u << ((size_t)ab_idx & 31u);
        F<uint32_t>(chief, 0xBF8 + word * 4) &= ~bit;
        uint8_t* cd = F<uint8_t*>(chief, 0xC28);
        uint8_t* cd_end = F<uint8_t*>(chief, 0xC2C);
        if (cd && cd_end && cd_end > cd && (size_t)ab_idx < (size_t)(cd_end - cd) / 0x10u &&
            skg::readable(cd + (size_t)ab_idx * 0x10u, 8))
            *(float*)(cd + (size_t)ab_idx * 0x10u + 4) = 1.0f;
    }
    if (ab_type == tribe_logic::kConsAbilityFireworks && target_tribe && chief) // BUG-1643
        record_recent_tribe_event(g_recent_fireworks, target_tribe, game::position(chief), now, 25.0);
    {
        ScopedTribePtr spoof_guard(g_spoof_player_tribe, target_tribe,
                                   rivals_on && target_tribe && target_tribe != player_tribe(), "tribe.cons_spoof");
        callguard::Hold guest_cons_hold(g_in_guest_cons_use);
        skg::cdecl_call<void>(a_AbilityUse, chief, ab_idx);
    }
    double cd_sec = tribe_logic::consequence_guard_cooldown(chieftain_ability_recharge_sec(chief, ab_idx));
    g_cons_cd.mark_used_key(pkey, ab_type, now, cd_sec);
    g_cons_ab_ran++;
    if (!rivals_on) {
        size_t n_players = C.sess ? C.sess->players().size() : 2;
        double shared_cd = cd_sec * tribe_logic::together_shared_cd_factor(n_players);
        g_cons_cd.mark_shared_used(ab_type, now, shared_cd);
        int slot_i = tribe_logic::consequence_ability_slot(ab_type);
        if (slot_i >= 0)
            g_host_shared_cd_total[slot_i] = std::max(g_host_shared_cd_total[slot_i], shared_cd);
        if (C.sess)
            for (const auto& pl : C.sess->players())
                if (pl.id != 0 && pl.id < 8)
                    host_send_combat_and_cd(pl.id, now);
    } else {
        host_send_combat_and_cd(from, now); // BUG-1643 / BUG-1683: sync real cooldown immediately to Guest HUD
    }
    H->log(M, SK_INFO,
           "tribe: ran guest %u consequence ability %d (%s) on tribe %p chief %p ab_idx=%d cd=%.1fs (BUG-1564/BUG-1643)",
           (unsigned)from, ab_type, tribe_logic::consequence_ability_name(ab_type), target_tribe, chief, ab_idx, cd_sec);
    return true;
}

static void drain_consequence(void* ticket)
{
    g_cons_pending.drain(ticket, consequence_target, [](uint8_t from, int type, const auto& target) {
        if (!run_consequence_ability(from, type, target))
            g_cmds_rejected++;
    });
}

bool queue_consequence_ability(uint8_t from, int type)
{
    g_cons_ab_rx++;
    if (g_cons_pending.request(from, type, consequence_target(from), H->run_outside_frame, drain_consequence))
        return true;
    g_cons_ab_denied++;
    return false;
}

std::string guest_consequence_status()
{
    char b[220];
    snprintf(b, sizeof b,
             "tribe consequence: fix=%d cons_ab_tx=%u cons_ab_rx=%u cons_ab_ran=%u cons_ab_denied=%u (BUG-1564)\n",
             (int)g_guest_cons_fix, g_cons_ab_tx, g_cons_ab_rx, g_cons_ab_ran, g_cons_ab_denied);
    return b;
}

static bool g_bar_rebuild_queued = false;
static uint32_t g_bar_rebuilds = 0;
static uint32_t g_guest_social_plays_sent = 0, g_guest_social_plays_host = 0, g_guest_social_tx = 0,
                g_guest_social_rx = 0;

static void bar_rebuild_task(void*)
{
    g_bar_rebuild_queued = false;
    if (!g_guest_social_fix || !a_BarRebuild || !a_BarPtr || game::mode_id() != modes::kTribe)
        return;
    uint8_t* bar = *(uint8_t**)a_BarPtr;
    if (!bar || !skg::readable(bar, 0xD8))
        return;
    if (a_RemoveProp) {
        // BUG-2029: Erase cached Tribal consequence bitmasks (0x05FF7BAF / 0x05FF7BB6) before rebuilding the bar.
        void* nm = game::noun_manager();
        void* p = (nm && skg::readable((const uint8_t*)nm + 0x74, 4)) ? F<void*>(nm, 0x74) : nullptr;
        if (p && skg::readable(p, 0x6A0)) {
            thiscall<void>(a_RemoveProp, p, history::kPropTribeConseqLo);
            thiscall<void>(a_RemoveProp, p, history::kPropTribeConseqHi);
        }
    }
    skg::cdecl_call<void>(a_BarRebuild);
    g_bar_rebuilds++;
}

void queue_bar_rebuild()
{
    if (!g_guest_social_fix || g_bar_rebuild_queued || !a_BarRebuild || !H || game::mode_id() != modes::kTribe)
        return;
    g_bar_rebuild_queued = true;
    H->run_outside_frame(bar_rebuild_task, nullptr);
}

static int tribe_tool_ability_slot(int idx)
{
    if (game::mode_id() != modes::kTribe || !a_BarAbility || !a_TribeAbilities || idx < 0)
        return -1;
    void* ab = skg::cdecl_call<void*>(a_BarAbility, idx);
    if (!ab)
        return -1;
    void** tbl = (void**)a_TribeAbilities;
    if (!skg::readable(tbl, 6 * sizeof(void*)))
        return -1;
    // BUG-1683 / BUG-1873: Slots 0..2 = weapons (1=Flaming Torches, 2=Stone Axes, 3=Throwing Spears),
    // slots 3..5 = instruments (4=Wooden Horns, 5=Maracas, 6=Didgeridoos).
    for (int s = 0; s <= 5; s++)
        if (tbl[s] == ab)
            return s;
    return -1;
}

static bool member_tool_ability_ready(void* c, uint32_t slot, int* out_ab_idx = nullptr)
{
    if (!c || !a_TribeAbilities || !a_CreatureAbilityIndex || slot > 5u)
        return false;
    void** tbl = (void**)a_TribeAbilities;
    if (!skg::readable(tbl, 6 * sizeof(void*)) || !tbl[slot])
        return false;
    int ab_idx = skg::cdecl_call<int>(a_CreatureAbilityIndex, c, tbl[slot]);
    if (ab_idx < 0 || ab_idx >= 64 || !skg::readable((uint8_t*)c + 0xC28, 8))
        return false;
    uint8_t* cd = F<uint8_t*>(c, 0xC28);
    uint8_t* cd_end = F<uint8_t*>(c, 0xC2C);
    if (!cd || !cd_end || cd_end < cd || (size_t)ab_idx >= (size_t)(cd_end - cd) / 0x10u ||
        !skg::readable(cd + (size_t)ab_idx * 0x10u, 8))
        return false;
    if (out_ab_idx)
        *out_ab_idx = ab_idx;
    return *(float*)(cd + (size_t)ab_idx * 0x10u + 4) >= 1.0f;
}

static uint8_t member_tool_ability_cd_pct(void* c, uint32_t slot)
{
    if (!c || !a_TribeAbilities || !a_CreatureAbilityIndex || slot > 5u)
        return 0u;
    void** tbl = (void**)a_TribeAbilities;
    if (!skg::readable(tbl, 6 * sizeof(void*)) || !tbl[slot])
        return 0u;
    int ab_idx = skg::cdecl_call<int>(a_CreatureAbilityIndex, c, tbl[slot]);
    if (ab_idx < 0 || ab_idx >= 64 || !skg::readable((const uint8_t*)c + 0xC28, 8))
        return 0u;
    uint8_t* cd = F<uint8_t*>(c, 0xC28);
    uint8_t* cd_end = F<uint8_t*>(c, 0xC2C);
    if (!cd || !cd_end || cd_end < cd || (size_t)ab_idx >= (size_t)(cd_end - cd) / 0x10u ||
        !skg::readable(cd + (size_t)ab_idx * 0x10u, 8))
        return 0u;
    return tribe_logic::pack_ability_cd_pct(*(float*)(cd + (size_t)ab_idx * 0x10u + 4));
}

static bool g_combatant_alive_fix = true;
COOP_FIX("tribe.combatant_alive", "BUG-1982", g_combatant_alive_fix,
         "tribe: check cCombatant::mState (+0x34 != 2) on combat target +0xE7C instead of creature death flag +0xB5E");

bool member_in_combat(void* c)
{
    if (!c || game::is_dead(c) || !skg::readable((const uint8_t*)c + 0xB4C, 4) ||
        !skg::readable((const uint8_t*)c + 0xE7C, 4))
        return false;
    uint8_t* ai = F<uint8_t*>(c, 0xB4C);
    if (!ai || !skg::readable(ai + 0x1D8, 4) || F<uint32_t>(ai, 0x1D8) != 0x05218BB3u)
        return false;
    void* tgt = F<void*>(c, 0xE7C);
    if (!tgt)
        return false;
    if (!g_combatant_alive_fix)
        return !game::is_dead(tgt);
    return skg::readable((const uint8_t*)tgt + tribe_logic::kCombatantStateOff, 4) &&
           tribe_logic::combatant_state_alive(F<int>(tgt, tribe_logic::kCombatantStateOff));
}

// Host: execute a guest's weapon (slot 0..2 -> tools 1..3, BUG-1683) or instrument (slot 3..5 -> tools 4..6, BUG-1561)
// ability on their matching active members via BT_PostStimulus(ai + 8, 0x10000000, 0, 10.0f, nullptr).
bool host_social_play(uint8_t from, uint32_t slot, const std::vector<uint16_t>& ids)
{
    if (!guest_social_allowed() || from == 0 || !is_host() || game::mode_id() != modes::kTribe)
        return false;
    int want_tool = tribe_logic::tribe_tool_for_ability_slot(slot);
    bool is_weapon = slot <= 2u;
    if (!want_tool || !a_BTPostStimulus || !a_TribeAbilities || !a_CreatureAbilityIndex)
        return false;
    if (!is_weapon && !a_SessionGet)
        return false;
    const bool rivals_on = tribe_rivals::active();
    void* pt = rivals_on ? tribe_rivals::tribe_of_player(from) : player_tribe();
    if (!pt)
        return false;
    std::vector<void*> cands;
    {
        game::LiveScope live;
        cands = tribe_logic::tool_ability_targets(ids, [&](uint16_t id) -> void* {
            HEntry* hm = g_host.members.find(id);
            void* c = hm ? hm->ref.p : nullptr;
            if (c && (hm->data.owner == from || rivals_on || can_share_chieftain(from, hm->data.owner)) &&
                game::alive(game::LiveRef{c, hm->ref.serial, kMemberNoun}) && !game::is_dead(c) &&
                F<void*>(c, kOwnerTribeOff) == pt)
                return c;
            return nullptr;
        });
    }
    int fired = 0;
    for (void* c : cands) {
        uint8_t* ai = F<uint8_t*>(c, 0xB4C);
        if (!ai || !skg::readable(ai, 0x604))
            continue;
        if (is_weapon) {
            if (!member_in_combat(c))
                continue;
        } else {
            if (F<uint32_t>(ai, 0x1D8) != 0xB46E8803u)
                continue;
            uint8_t* blk = F<uint8_t*>(ai, 0x600);
            if (!blk || !skg::readable(blk, 0x1AC))
                continue;
            uint8_t* ss = skg::cdecl_call<uint8_t*>(a_SessionGet, F<int>(blk, 0x1A8));
            if (!ss || !skg::readable(ss, 0xF0) || F<uint8_t>(ss, 0x51) == 0)
                continue;
        }
        if (F<int>(c, kHeldToolOff) != want_tool)
            continue;
        int ab_idx = -1;
        if (!member_tool_ability_ready(c, slot, &ab_idx))
            continue;
        void* stim = thiscall<void*>(a_BTPostStimulus, ai + 8, 0x10000000u, 0u, 10.0f, (void*)nullptr);
        if (!stim || !skg::readable((uint8_t*)stim + 0xC, 4))
            continue;
        F<int>(stim, 0xC) = ab_idx;
        fired++;
        g_guest_social_plays_host++;
    }
    return fired > 0;
}

// Host -> Guest Tribal social session state snapshot (MSG_TRIBE_ANIM sub-kind kAnimTribeSocial = 22)
struct GuestTribePerf {
    uint16_t id = 0;
    uint8_t owner = 0xFE;
    uint8_t tool = 0;
    uint8_t ready = 0;
    uint8_t cd_pct = 255; // BUG-2038: 0..255 cooldown progress (optional wire tail)
};
struct GuestTribeSocial {
    bool active = false;
    uint8_t state = 0;
    uint8_t can_play = 0;
    uint8_t rel_level = 2;
    int8_t req_inst = -1;
    uint8_t outcome = 0; // 0 running, 1 won, 2 failed
    float progress = 0.f;
    double rx_at = -100.0;
    bool has_target_tribe = false; // BUG-2041: social target rings
    net::Vec3 target_tribe_pos{};  // BUG-2041
    std::vector<GuestTribePerf> perfs;
};
static GuestTribeSocial g_gsoc;
static bool g_gsoc_ui_open = false;
static uint8_t g_gsoc_ui_outcome = 0;
static uint8_t g_gsoc_ui_rel_level = 2; // BUG-2042
static double g_gsoc_ui_end_at = -1.0;
static bool g_gsoc_ui_task_queued = false;
struct SessionAudioCounts {
    int horns = 0;
    int maracas = 0;
    int didg = 0;
};
static std::unordered_map<uint32_t, SessionAudioCounts> g_together_audio_counts;
static void* g_guest_bar_tribe = nullptr;
static uint32_t g_guest_bar_tool_mask = 0xFFFFFFFFu;
static uint32_t g_guest_bar_cell_card = 0xFFFFFFFFu;  // BUG-1857: rebuild AbilityBar when Guest cards arrive
static uint32_t g_guest_bar_creat_card = 0xFFFFFFFFu;

void* tribe_social_ui()
{
    if (!a_TribeUIGet || game::mode_id() != modes::kTribe)
        return nullptr;
    void* tui = skg::cdecl_call<void*>(a_TribeUIGet);
    if (!tui || !skg::readable(tui, 4))
        return nullptr;
    void* game_ui = vcall<void*>(tui, 0x6C / 4);
    if (!game_ui || !skg::readable((uint8_t*)game_ui + 0x50, 4))
        return nullptr;
    void* ui = F<void*>(game_ui, 0x50);
    return ui && skg::readable(ui, 0xA8) ? ui : nullptr;
}

int tribe_social_ui_vis(void* ui)
{
    if (!ui || !skg::readable((uint8_t*)ui + 0xC, 4))
        return -1;
    uint8_t* lay = F<uint8_t*>(ui, 0xC);
    if (!lay || !skg::readable(lay + 0x14, 4))
        return -1;
    uint8_t* w = F<uint8_t*>(lay, 0x14);
    return w && skg::readable(w + 0x8C, 1) ? (int)w[0x8C] : -1;
}

void tribe_social_ui_set_visible(void* ui, bool show)
{
    if (!ui || !a_SocialMeterVis || !skg::readable((uint8_t*)ui + 0xC, 4))
        return;
    uint8_t* lay = F<uint8_t*>(ui, 0xC);
    if (!lay)
        return;
    // SocialMeter_SetVisible (0xE319D0) is: ADD ECX, 0xC; JMP UTFWin::UILayout::SetVisible (0x810630)
    thiscall<void>(a_SocialMeterVis, lay - 0xC, show ? 1 : 0);
}

static void tribe_social_ui_reset(void* ui, uint8_t rel_level)
{
    if (!ui || !skg::readable(ui, 0xA8))
        return;
    // Matches 0xE31510 (reset bar & icons) + 0xE31170 (relation faces)
    if (void* w = F<void*>(ui, 0x84); w && skg::readable(w, 4))
        vcall<void>(w, 0x7C / 4, 1, 1);
    for (uintptr_t off : {0x88u, 0x8Cu, 0x90u, 0x94u, 0x98u, 0xA4u})
        if (void* w = F<void*>(ui, off); w && skg::readable(w, 4))
            vcall<void>(w, 0x7C / 4, 1, 0);
    F<float>(ui, 0x68) = 0.f;
    F<uint8_t>(ui, 0x7C) = 0;
    int left_face = rel_level == 3 ? 3 : 2;
    int right_face = left_face + 1;
    if (void* w = F<void*>(ui, 0x9C); w && skg::readable(w, 4))
        vcall<void>(w, 0x14 / 4, left_face);
    if (void* w = F<void*>(ui, 0xA0); w && skg::readable(w, 4))
        vcall<void>(w, 0x14 / 4, right_face);
}

static void tribe_social_ui_apply_task(void*)
{
    g_gsoc_ui_task_queued = false;
    void* ui = tribe_social_ui();
    if (!ui) {
        if (!g_gsoc.active)
            g_gsoc_ui_open = false;
        return;
    }
    double now = H ? H->time_seconds() : 0.0;
    bool want_open = guest_social_allowed() && is_guest() && active() &&
                     tribe_logic::should_open_social_meter(g_social_ui_polish_fix, g_gsoc.active, g_gsoc.state, now,
                                                           g_gsoc_ui_end_at);
    if (want_open) {
        if (!g_gsoc_ui_open) {
            tribe_social_ui_reset(ui, g_gsoc.rel_level);
            tribe_social_ui_set_visible(ui, true);
            g_gsoc_ui_open = true;
            g_gsoc_ui_outcome = 0;
            g_gsoc_ui_rel_level = g_gsoc.rel_level;
        } else if (tribe_logic::should_reset_social_meter_for_new_session(
                       g_social_ui_polish_fix, g_gsoc_ui_open, g_gsoc.active, g_gsoc.state, g_gsoc.outcome,
                       g_gsoc_ui_outcome, g_gsoc.rel_level, g_gsoc_ui_rel_level)) {
            // BUG-2042: Clear stale win checkmark, glow, and faces when a fresh back-to-back session starts
            // during the 1.5 s post-outcome hold or when the relationship tier changes.
            tribe_social_ui_reset(ui, g_gsoc.rel_level);
            g_gsoc_ui_outcome = 0;
            g_gsoc_ui_end_at = -1.0;
            g_gsoc_ui_rel_level = g_gsoc.rel_level;
        }
        if (tribe_logic::should_overwrite_social_progress(g_social_ui_polish_fix, g_gsoc_ui_outcome))
            F<float>(ui, 0x68) = std::clamp(g_gsoc.progress, 0.f, 1.f);
        if (g_gsoc.outcome == 1 && g_gsoc_ui_outcome != 1) {
            F<float>(ui, 0x68) = 1.f;
            if (void* w = F<void*>(ui, 0xA4); w && skg::readable(w, 4))
                vcall<void>(w, 0x7C / 4, 1, 1); // win icon (0xE31150)
            g_gsoc_ui_outcome = 1;
            g_gsoc_ui_end_at = now + 1.5;
        } else if (g_gsoc.outcome == 2 && g_gsoc_ui_outcome != 2) {
            F<uint8_t>(ui, 0x7C) = 1; // fail drain (0xE31610)
            g_gsoc_ui_outcome = 2;
            g_gsoc_ui_end_at = now + 1.5;
        }
    } else if (g_gsoc_ui_open) {
        tribe_social_ui_set_visible(ui, false);
        g_gsoc_ui_open = false;
        g_gsoc_ui_outcome = 0;
        g_gsoc_ui_rel_level = 2;
        g_gsoc_ui_end_at = -1.0;
    }
}

static void queue_tribe_social_ui()
{
    if (g_gsoc_ui_task_queued || !H)
        return;
    g_gsoc_ui_task_queued = true;
    H->run_outside_frame(tribe_social_ui_apply_task, nullptr);
}

void tribe_social_clear(bool hide_ui)
{
    g_gsoc = GuestTribeSocial{};
    g_gsoc_ui_end_at = -1.0;
    g_gsoc_ui_outcome = 0;
    g_gsoc_ui_rel_level = 2;
    for (auto& e : g_hsoc_riv)
        e = HostSocialEdge{};
    g_together_audio_counts.clear();
    g_guest_bar_tribe = nullptr;
    g_guest_bar_tool_mask = 0xFFFFFFFFu;
    g_guest_bar_cell_card = 0xFFFFFFFFu;
    g_guest_bar_creat_card = 0xFFFFFFFFu;
    if (hide_ui && g_gsoc_ui_open)
        queue_tribe_social_ui();
    else if (!hide_ui)
        g_gsoc_ui_open = false;
}
LIFECYCLE_STATE("tribe.guest_social", lifecycle::kSession | lifecycle::kWorld, &g_guest_social_fix,
                [] { tribe_social_clear(true); },
                []() -> size_t { return (g_gsoc.active ? 1u : 0u) + g_together_audio_counts.size(); });

struct ActiveSocialSession {
    uint32_t ss_idx = tribe_logic::kNoSocialSession;
    uint8_t* ss = nullptr;
    void* target_tribe = nullptr;
    std::vector<GuestTribePerf> perfs;
};

static void tribe_social_send_session(double now, void* pt, uint8_t target_pid, bool rivals_on,
                                      const ActiveSocialSession* sess, HostSocialEdge& st)
{
    uint32_t ss_idx = sess ? sess->ss_idx : tribe_logic::kNoSocialSession;
    uint8_t* ss = sess ? sess->ss : nullptr;
    void* target_tribe = sess ? sess->target_tribe : nullptr;
    bool active_now = ss != nullptr && ss_idx != tribe_logic::kNoSocialSession;
    uint8_t state = active_now ? (uint8_t)std::clamp(F<int>(ss, 4), 0, 255) : 0;
    uint8_t can_play = active_now ? F<uint8_t>(ss, 0x51) : 0;
    int8_t req_inst = active_now ? (int8_t)std::clamp(F<int>(ss, 0x1DC), -1, 10) : -1;
    void* ui = active_now ? F<void*>(ss, 0xE8) : nullptr;
    float progress = (ui && skg::readable(ui, 0x80)) ? F<float>(ui, 0x68) : 0.f;
    uint8_t ui_failed = (ui && skg::readable(ui, 0x80)) ? F<uint8_t>(ui, 0x7C) : 0;
    const bool use_snap = active_now && tribe_logic::should_isolate_social_session(
                                            rivals_on, pt == player_tribe(),
                                            g_live_together_soc_idx != tribe_logic::kNoSocialSession,
                                            ss_idx == g_live_together_soc_idx);
    if (use_snap) {
        // BUG-1644 / BUG-1863 / P0-11: Read this isolated session's own progress snapshot by stable pool index.
        if (auto sit = g_social_snaps.find(ss_idx); sit != g_social_snaps.end()) {
            progress = sit->second.progress;
            ui_failed = sit->second.failed;
        } else {
            progress = 0.0f;
            ui_failed = 0;
        }
    }
    uint8_t outcome = 0;
    if (active_now) {
        // Note: SocialSession state 4 is the pre-performance intro before state 5 (playing), NOT win.
        bool won = (progress >= 1.0f) || (!use_snap && ui && a_PerfSucceeded && thiscall<bool>(a_PerfSucceeded, ui));
        bool failed = (state == 6) || (ui_failed != 0);
        outcome = won ? 1 : failed ? 2 : 0;
    }
    uint8_t rel_level = 2;
    if (active_now && target_tribe && pt && a_RelMgrGet && a_RelCalc && a_RelLevel &&
        skg::readable((uint8_t*)pt + 0x30, 4) && skg::readable((uint8_t*)target_tribe + 0x30, 4)) {
        if (void* rm = skg::cdecl_call<void*>(a_RelMgrGet)) {
            uint32_t pa = F<uint32_t>(pt, 0x30), pb = F<uint32_t>(target_tribe, 0x30);
            float rv = thiscall<float>(a_RelCalc, rm, pb, pa, 0);
            int lv = thiscall<int>(a_RelLevel, rm, rv);
            if (lv == 3)
                rel_level = 3;
        }
    }
    bool edge = (active_now != st.was_active) || (can_play != st.last_can) || (outcome != st.last_out) ||
                (ss_idx != st.last_ss_idx) ||
                ((state >= tribe_logic::kSocialMeterMinOpenState) !=
                 (st.last_state >= tribe_logic::kSocialMeterMinOpenState));
    if (!active_now && !st.was_active)
        return;
    if (!edge && now - st.sent_at < 0.1)
        return;
    st.was_active = active_now;
    st.last_state = state;
    st.last_can = can_play;
    st.last_out = outcome;
    st.last_ss_idx = ss_idx;
    st.sent_at = now;
    net::Writer w;
    w.u8(tribe_logic::kAnimTribeSocial);
    w.u8(active_now ? 1 : 0);
    w.u8(state);
    w.u8(can_play);
    w.u8(rel_level);
    w.u8((uint8_t)req_inst);
    w.u8(outcome);
    w.f32(progress);
    if (sess) {
        w.u8((uint8_t)sess->perfs.size());
        for (const auto& p : sess->perfs) {
            w.u16(p.id);
            w.u8(p.owner);
            w.u8(p.tool);
            w.u8(p.ready);
        }
        // BUG-2038: Backward-compatible optional tail: 1-byte cooldown progress (0..255) per performer.
        for (const auto& p : sess->perfs)
            w.u8(p.cd_pct);
    } else {
        w.u8(0);
    }
    // BUG-2041: Backward-compatible optional tail: target NPC tribe position for Guest social target rings (kind 2).
    if (active_now && target_tribe) {
        net::Vec3 tp = tribe_pos(target_tribe);
        w.u8(1u);
        w.f32(tp.x);
        w.f32(tp.y);
        w.f32(tp.z);
    } else {
        w.u8(0u);
    }
    // BUG-1720 & BUG-1778 (TRIBE-09): Always route to target_pid so concurrent Together sessions never lock out a 2nd Guest.
    if (edge)
        C.sess->send_reliable_to(target_pid, net::MSG_TRIBE_ANIM, w);
    else
        C.sess->send_unreliable_to(target_pid, net::MSG_TRIBE_ANIM, w);
    g_guest_social_tx++;
}

static void collect_tribe_social_sessions(void* pt, uint8_t default_owner, bool rivals_on,
                                          std::vector<ActiveSocialSession>& out)
{
    out.clear();
    if (!pt)
        return;
    for (void* c : members(pt)) {
        uint8_t o = owner_of(c);
        if (rivals_on && o >= 0xFE)
            o = default_owner;
        uint8_t* ai = (o < 0xFE && skg::readable((uint8_t*)c + 0xB4C, 4)) ? F<uint8_t*>(c, 0xB4C) : nullptr;
        if (!ai || !skg::readable(ai, 0x604) || F<uint32_t>(ai, 0x1D8) != 0xB46E8803u)
            continue;
        uint8_t* blk = F<uint8_t*>(ai, 0x600);
        if (!blk || !skg::readable(blk, 0x1AC))
            continue;
        uint32_t handle = F<uint32_t>(blk, 0x1A8);
        uint32_t ss_idx = tribe_logic::social_band_index_from_handle(handle);
        uint8_t* s = skg::cdecl_call<uint8_t*>(a_SessionGet, (int)handle);
        if (!s || ss_idx == tribe_logic::kNoSocialSession || !skg::readable(s, 0x1E4))
            continue;
        ActiveSocialSession* slot = nullptr;
        for (auto& e : out) {
            if (e.ss_idx == ss_idx) {
                slot = &e;
                break;
            }
        }
        if (!slot) {
            if (out.size() >= 8)
                continue;
            out.push_back({ss_idx, s, F<void*>(s, 0xC), {}});
            slot = &out.back();
        }
        HEntry* hm = hm_of(c);
        if (!hm || slot->perfs.size() >= 16)
            continue;
        int tool = F<int>(c, kHeldToolOff);
        uint32_t ability_slot = tool == 4 ? 3u : tool == 5 ? 4u : tool == 6 ? 5u : 0u;
        uint8_t ready = ability_slot ? (member_tool_ability_ready(c, ability_slot) ? 1u : 0u) : 0u;
        uint8_t cd_pct = ability_slot ? member_tool_ability_cd_pct(c, ability_slot) : 0u;
        slot->perfs.push_back({hm->id, o, (uint8_t)std::clamp(tool, 0, 255), ready, cd_pct});
    }
}

// BUG-1986: Find an existing active Together SocialSession on the target's enemy tribe and return a target
// villager within <20 m of session->pos so Spore's 0x00D9F000 merges both players into ONE shared SocialSession.
void* find_together_social_merge_target(void* target)
{
    if (!target || !is_host() || !active() || tribe_rivals::active() || !a_SessionGet)
        return nullptr;
    void* pt = player_tribe();
    if (!pt)
        return nullptr;
    void* target_tribe = nullptr;
    if (is_citizen(target))
        target_tribe = F<void*>(target, kOwnerTribeOff);
    else if (game::noun_id(target) == kTribeNoun)
        target_tribe = target;
    else if (game::noun_id(target) == kHutNoun && skg::readable((const uint8_t*)target + 0x230, 4))
        target_tribe = F<void*>(target, 0x230);
    if (!target_tribe || target_tribe == pt)
        return nullptr;
    std::vector<ActiveSocialSession> sessions;
    collect_tribe_social_sessions(pt, 0, false, sessions);
    for (const auto& sess : sessions) {
        if (!sess.ss || sess.target_tribe != target_tribe || !skg::readable((const uint8_t*)sess.ss, 0xEC))
            continue;
        void* tchief = F<void*>(sess.ss, 0xE4);
        if (tchief && is_citizen(tchief) && !game::is_dead(tchief) && F<void*>(tchief, kOwnerTribeOff) == target_tribe)
            return tchief;
        net::Vec3 spos{F<float>(sess.ss, 0x10), F<float>(sess.ss, 0x14), F<float>(sess.ss, 0x18)};
        void* best = nullptr;
        float best_d = 18.0f;
        for (void* m : members(target_tribe)) {
            if (!m || game::is_dead(m))
                continue;
            float d = net::dist(game::position(m), spos);
            if (d < best_d) {
                best_d = d;
                best = m;
            }
        }
        if (best)
            return best;
    }
    return nullptr;
}

void tribe_social_host_tick(double now)
{
    if (!guest_social_allowed() || !is_host() || !C.sess || !C.sess->connected() || !a_SessionGet ||
        game::mode_id() != modes::kTribe)
        return;
    if (tribe_rivals::active()) {
        g_together_audio_counts.clear();
        std::vector<ActiveSocialSession> sessions;
        for (const auto& pl : C.sess->players()) {
            if (pl.id == 0 || pl.id >= 8)
                continue;
            void* gt = tribe_rivals::tribe_of_player(pl.id);
            collect_tribe_social_sessions(gt, pl.id, true, sessions);
            const ActiveSocialSession* pick = sessions.empty() ? nullptr : &sessions[0];
            tribe_social_send_session(now, gt, pl.id, true, pick, g_hsoc_riv[pl.id]);
        }
        return;
    }
    // BUG-1778 (TRIBE-09): Collect all concurrent Together SocialSessions and send each Guest the session
    // containing that Guest's own performers (falling back to the first active session if none match).
    void* pt = player_tribe();
    std::vector<ActiveSocialSession> sessions;
    collect_tribe_social_sessions(pt, 0, false, sessions);
    if (sessions.empty()) {
        g_live_together_soc_idx = tribe_logic::kNoSocialSession; // BUG-1863 / P0-11: release primary HUD slot
        g_together_audio_counts.clear();
    } else {
        // BUG-1986 / P0-11: Key Together instrument stem counts by stable pool index (ss_idx).
        std::unordered_set<uint32_t> seen_ss;
        for (const auto& sess : sessions) {
            if (!sess.ss || sess.ss_idx == tribe_logic::kNoSocialSession || !skg::readable((const uint8_t*)sess.ss + 0x04, 4))
                continue;
            seen_ss.insert(sess.ss_idx);
            int state = F<int>(sess.ss, 0x04);
            if (state < 4)
                continue;
            SessionAudioCounts cur{};
            for (const auto& perf : sess.perfs) {
                if (perf.tool == 4)
                    cur.horns++;
                else if (perf.tool == 5)
                    cur.maracas++;
                else if (perf.tool == 6)
                    cur.didg++;
            }
            auto it = g_together_audio_counts.find(sess.ss_idx);
            if (it == g_together_audio_counts.end()) {
                g_together_audio_counts[sess.ss_idx] = cur;
            } else {
                if (cur.horns > it->second.horns)
                    social_audio_emit_prop(0xE491E7A0u, (float)cur.horns);
                if (cur.maracas > it->second.maracas)
                    social_audio_emit_prop(0x40F3A3B0u, (float)cur.maracas);
                if (cur.didg > it->second.didg)
                    social_audio_emit_prop(0x71D8757Fu, (float)cur.didg);
                it->second = cur;
            }
        }
        for (auto it = g_together_audio_counts.begin(); it != g_together_audio_counts.end();)
            it = seen_ss.count(it->first) ? std::next(it) : g_together_audio_counts.erase(it);
    }
    for (const auto& pl : C.sess->players()) {
        if (pl.id == 0 || pl.id >= 8)
            continue;
        const ActiveSocialSession* pick = nullptr;
        for (const auto& sess : sessions) {
            for (const auto& perf : sess.perfs) {
                if (perf.owner == pl.id || can_share_chieftain(pl.id, perf.owner)) {
                    pick = &sess;
                    break;
                }
            }
            if (pick)
                break;
        }
        if (!pick && !sessions.empty()) {
            if (!g_social_ui_polish_fix) {
                pick = &sessions[0];
            } else if (pt) {
                // BUG-2042: In Together mode, only show a partner's social session to a non-participating Guest
                // if at least one living villager owned by that Guest is within 75 m of the venue.
                constexpr float kTogetherSocialNearDist = 75.0f;
                float best_d = kTogetherSocialNearDist;
                for (const auto& sess : sessions) {
                    net::Vec3 spos{};
                    bool have_pos = false;
                    if (sess.ss && skg::readable((const uint8_t*)sess.ss, 0x1C)) {
                        spos = {F<float>(sess.ss, 0x10), F<float>(sess.ss, 0x14), F<float>(sess.ss, 0x18)};
                        have_pos = std::isfinite(spos.x) && std::isfinite(spos.y) && std::isfinite(spos.z) &&
                                   (spos.x != 0.f || spos.y != 0.f || spos.z != 0.f);
                    }
                    if (!have_pos && sess.target_tribe) {
                        spos = tribe_pos(sess.target_tribe);
                        have_pos = true;
                    }
                    if (!have_pos)
                        continue;
                    for (void* c : members(pt)) {
                        if (!c || game::is_dead(c) || g_detached.count(c) ||
                            !skg::readable((const uint8_t*)c + kAgeOff, 1) || F<uint8_t>(c, kAgeOff) == 0)
                            continue;
                        uint8_t co = owner_of(c);
                        if (co != pl.id && !can_share_chieftain(pl.id, co))
                            continue;
                        float d = net::dist(game::position(c), spos);
                        if (d <= best_d) {
                            best_d = d;
                            pick = &sess;
                        }
                    }
                }
            }
        }
        tribe_social_send_session(now, pt, pl.id, false, pick, g_hsoc_riv[pl.id]);
    }
}

void on_tribe_social_msg(net::Reader& r)
{
    uint8_t act = r.u8(), st = r.u8(), can = r.u8(), rel = r.u8(), req = r.u8(), out = r.u8();
    float prog = r.f32();
    uint8_t n = r.u8();
    std::vector<GuestTribePerf> perfs;
    for (int i = 0; i < n && i < 16 && r.ok(); i++) {
        GuestTribePerf p;
        p.id = r.u16();
        p.owner = r.u8();
        p.tool = r.u8();
        p.ready = r.u8();
        p.cd_pct = p.ready ? 255u : 0u;
        perfs.push_back(p);
    }
    if (!r.ok())
        return;
    // BUG-2038: Optional trailing cd_pct bytes (1 per performer).
    if (n <= 16 && perfs.size() == n && r.left() >= perfs.size()) {
        for (auto& p : perfs)
            p.cd_pct = r.u8();
    }
    // BUG-2041: Optional trailing target NPC tribe position for social target rings.
    bool has_tgt = false;
    net::Vec3 tgt_pos{};
    if (r.ok() && r.left() >= 1) {
        uint8_t ht = r.u8();
        if (ht != 0 && r.left() >= 12) {
            net::Vec3 tp{r.f32(), r.f32(), r.f32()};
            if (r.ok() && std::isfinite(tp.x) && std::isfinite(tp.y) && std::isfinite(tp.z)) {
                has_tgt = true;
                tgt_pos = tp;
            }
        }
    }
    if (!r.ok() || !guest_social_allowed() || game::mode_id() != modes::kTribe)
        return;
    g_guest_social_rx++;
    g_gsoc.active = act != 0;
    g_gsoc.state = st;
    g_gsoc.can_play = can;
    g_gsoc.rel_level = rel;
    g_gsoc.req_inst = (int8_t)req;
    g_gsoc.outcome = out;
    g_gsoc.progress = std::isfinite(prog) ? prog : 0.f;
    g_gsoc.rx_at = H->time_seconds();
    g_gsoc.has_target_tribe = has_tgt;
    g_gsoc.target_tribe_pos = tgt_pos;
    g_gsoc.perfs = std::move(perfs);
    queue_tribe_social_ui();
}

bool guest_social_ring_target(net::Vec3& out_tribe_pos, void*& out_selected_perf)
{
    out_selected_perf = nullptr;
    if (!g_gsoc.active || !g_gsoc.has_target_tribe || !C.sess)
        return false;
    const uint8_t my = C.sess->my_id();
    for (const auto& p : g_gsoc.perfs) {
        if (p.owner != my && !can_share_chieftain(my, p.owner))
            continue;
        void* m = member_mirror(p.id);
        if (m && game::listed(m, kMemberNoun) && !game::is_dead(m) &&
            skg::readable((const uint8_t*)m + kSelectedOff, 1) && F<uint8_t>(m, kSelectedOff) != 0) {
            out_tribe_pos = g_gsoc.target_tribe_pos;
            out_selected_perf = m;
            return true;
        }
    }
    return false;
}

void tribe_social_guest_tick(double now)
{
    if (!guest_social_allowed() || !is_guest() || !active() || game::mode_id() != modes::kTribe)
        return;
    if (g_gsoc.active && now - g_gsoc.rx_at > 2.5) {
        g_gsoc.active = false;
        queue_tribe_social_ui();
    }
    if (g_gsoc_ui_open) {
        if (!tribe_logic::should_open_social_meter(g_social_ui_polish_fix, g_gsoc.active, g_gsoc.state, now,
                                                   g_gsoc_ui_end_at)) {
            queue_tribe_social_ui();
        } else if (tribe_logic::should_overwrite_social_progress(g_social_ui_polish_fix, g_gsoc_ui_outcome)) {
            if (void* ui = tribe_social_ui())
                F<float>(ui, 0x68) = std::clamp(g_gsoc.progress, 0.f, 1.f);
        }
    }
    // BUG-1683 & BUG-1778 (TRIBE-15): Rebuild Guest AbilityBar once whenever (tribe, owned_weap_mask, owned_inst_mask)
    // changes (covering both additions and removals, without churning on misaligned bar + si * 8).
    static double s_bar_check = 0;
    if (now - s_bar_check >= 0.5 && a_BarPtr && a_BarRebuild) {
        s_bar_check = now;
        void* pt = player_tribe();
        if (pt) {
            uint32_t owned_weap_mask = 0;
            uint32_t owned_inst_mask = 0;
            for (void* tool : tribe_tools(pt)) {
                int tt = tool_type(tool);
                if (tt >= 1 && tt <= 3)
                    owned_weap_mask |= (1u << (tt - 1));
                else if (tt >= 4 && tt <= 6)
                    owned_inst_mask |= (1u << (tt - 4));
            }
            uint32_t mask = (owned_weap_mask & 0x7u) | ((owned_inst_mask & 0x7u) << 3);
            uint32_t cell_c = local_cplayer_card(history::kCell);
            uint32_t creat_c = local_cplayer_card(history::kCreature);
            if (pt != g_guest_bar_tribe || mask != g_guest_bar_tool_mask || cell_c != g_guest_bar_cell_card ||
                creat_c != g_guest_bar_creat_card) {
                g_guest_bar_tribe = pt;
                g_guest_bar_tool_mask = mask;
                g_guest_bar_cell_card = cell_c;
                g_guest_bar_creat_card = creat_c;
                queue_bar_rebuild();
            }
        }
    }
}

// ---------------- BUG-1683 / BUG-1643: Guest combat weapon abilities (slots 0..2) & real cooldown sync ----------------
struct GuestCombatState {
    double rx_at = -100.0;
    std::vector<GuestTribePerf> fighters; // tool in 1..3, in_combat implied
};
static GuestCombatState g_gcomb;
static double g_last_combat_cd_tx = 0.0;
LIFECYCLE_STATE(
    "tribe.guest_combat", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_gcomb = GuestCombatState{};
        g_last_combat_cd_tx = 0.0;
    },
    []() -> size_t { return g_gcomb.fighters.size(); });

static float chieftain_native_remaining_cd(void* chief, int ab_type)
{
    int ab_idx = chieftain_ability_index_for_type(chief, ab_type);
    if (ab_idx < 0 || !chieftain_ability_on_native_cd(chief, ab_idx))
        return 0.0f;
    uint8_t* cd = F<uint8_t*>(chief, 0xC28);
    float pct = *(float*)(cd + (size_t)ab_idx * 0x10u + 4);
    float total = chieftain_ability_recharge_sec(chief, ab_idx);
    if (!std::isfinite(pct) || !std::isfinite(total) || total <= 0.0f)
        return 0.0f;
    return std::max(0.0f, (1.0f - std::clamp(pct, 0.0f, 1.0f)) * total);
}

static void host_send_combat_and_cd(uint8_t pid, double now)
{
    if (!is_host() || !active() || pid == 0 || pid >= 8 || !C.sess)
        return;
    const bool rivals_on = tribe_rivals::active();
    void* pt = rivals_on ? tribe_rivals::tribe_of_player(pid) : player_tribe();
    std::vector<GuestTribePerf> fighters;
    if (pt) {
        for (void* c : members(pt)) {
            uint8_t o = owner_of(c);
            if (rivals_on && o >= 0xFE)
                o = pid;
            if (!rivals_on && o != pid && !can_share_chieftain(pid, o))
                continue;
            int tool = F<int>(c, kHeldToolOff);
            if (tool < 1 || tool > 3 || !member_in_combat(c))
                continue;
            HEntry* hm = hm_of(c);
            if (!hm || fighters.size() >= 16)
                continue;
            uint8_t ready = member_tool_ability_ready(c, (uint32_t)(tool - 1)) ? 1u : 0u;
            uint8_t cd_pct = member_tool_ability_cd_pct(c, (uint32_t)(tool - 1));
            fighters.push_back({hm->id, o, (uint8_t)tool, ready, cd_pct});
        }
    }
    void* chief = (rivals_on && pt && skg::readable(pt, 0x120)) ? F<void*>(pt, 0x11C) : nullptr;
    net::Writer w;
    w.u8(tribe_logic::kAnimTribeCombat);
    std::string pkey = stable_player_key(pid);
    for (int s = 0; s < tribe_logic::kConsAbilitySlots; s++) {
        int ab_type = tribe_logic::kConsAbilityMin + s;
        float rem = (float)g_cons_cd.remaining_key(pkey, ab_type, now);
        if (!rivals_on)
            rem = std::max(rem, (float)g_cons_cd.shared_remaining(ab_type, now));
        if (rivals_on && chief)
            rem = std::max(rem, chieftain_native_remaining_cd(chief, ab_type));
        w.f32(rem);
    }
    w.u8((uint8_t)fighters.size());
    for (const auto& f : fighters) {
        w.u16(f.id);
        w.u8(f.owner);
        w.u8(f.tool);
        w.u8(f.ready);
    }
    // BUG-2038: Backward-compatible optional tail: 1-byte cooldown progress (0..255) per fighter.
    for (const auto& f : fighters)
        w.u8(f.cd_pct);
    C.sess->send_unreliable_to(pid, net::MSG_TRIBE_ANIM, w);
}

void tribe_combat_host_tick(double now)
{
    if (!is_host() || !active() || !C.sess || now - g_last_combat_cd_tx < 0.2)
        return;
    g_last_combat_cd_tx = now;
    for (const auto& pl : C.sess->players())
        if (pl.id != 0 && pl.id < 8)
            host_send_combat_and_cd(pl.id, now);
}

void on_tribe_combat_msg(net::Reader& r)
{
    float cds[tribe_logic::kConsAbilitySlots] = {};
    for (int s = 0; s < tribe_logic::kConsAbilitySlots; s++)
        cds[s] = r.f32();
    uint8_t n = r.u8();
    std::vector<GuestTribePerf> fighters;
    for (uint8_t i = 0; i < n && i < 16 && r.ok(); i++) {
        GuestTribePerf f;
        f.id = r.u16();
        f.owner = r.u8();
        f.tool = r.u8();
        f.ready = r.u8();
        f.cd_pct = f.ready ? 255u : 0u;
        fighters.push_back(f);
    }
    if (!r.ok())
        return;
    // BUG-2038: Optional trailing cd_pct bytes (1 per fighter).
    if (n <= 16 && fighters.size() == n && r.left() >= fighters.size()) {
        for (auto& f : fighters)
            f.cd_pct = r.u8();
    }
    if (!r.ok() || !is_guest() || game::mode_id() != modes::kTribe)
        return;
    double now = H ? H->time_seconds() : 0.0;
    uint8_t me = C.sess ? C.sess->my_id() : 1;
    for (int s = 0; s < tribe_logic::kConsAbilitySlots; s++) {
        float rem = std::isfinite(cds[s]) ? std::clamp(cds[s], 0.0f, 300.0f) : 0.0f;
        int ab_type = tribe_logic::kConsAbilityMin + s;
        if (rem > 0.05f) {
            g_guest_cons_cd.mark_used(me, ab_type, now, (double)rem);
            if ((double)rem > g_guest_cons_cd_total[s])
                g_guest_cons_cd_total[s] = (double)rem;
        } else if (me < tribe_logic::ConsCooldowns::kPlayers) {
            g_guest_cons_cd.ready_at[me][s] = 0.0;
            g_guest_cons_cd_total[s] = 0.0;
        }
    }
    g_gcomb.rx_at = now;
    g_gcomb.fighters = std::move(fighters);
}

// BUG-2038: Drive native AbilityBar radial clock-wipe for consequence abilities (52..57) by updating
// the local chieftain's cooldown progress array (+0xC28[ab_idx*0x10 + 4]) on Guest and during Host shared cooldowns.
void tribe_ability_cd_tick(double now)
{
    if (!g_ability_cd_sweep_fix || !g_guest_cons_fix || !active() || local_play() || game::mode_id() != modes::kTribe)
        return;
    void* pt = player_tribe();
    void* chief = (pt && skg::readable((const uint8_t*)pt + 0x11C, 4)) ? F<void*>(pt, 0x11C) : nullptr;
    if (!chief || !game::listed(chief, kMemberNoun) || !skg::readable((const uint8_t*)chief + 0xC28, 8))
        return;
    uint8_t* cd = F<uint8_t*>(chief, 0xC28);
    uint8_t* cd_end = F<uint8_t*>(chief, 0xC2C);
    if (!cd || !cd_end || cd_end < cd)
        return;
    size_t cd_count = (size_t)(cd_end - cd) / 0x10u;
    if (cd_count == 0 || cd_count > 128u)
        return;
    const bool guest = is_guest();
    const bool host_together = is_host() && !tribe_rivals::active();
    if (!guest && !host_together)
        return;
    uint8_t me = C.sess ? C.sess->my_id() : 1;
    for (int s = 0; s < tribe_logic::kConsAbilitySlots; s++) {
        int ab_type = tribe_logic::kConsAbilityMin + s;
        int ab_idx = chieftain_ability_index_for_type(chief, ab_type);
        if (ab_idx < 0 || (size_t)ab_idx >= cd_count || !skg::readable(cd + (size_t)ab_idx * 0x10u, 8))
            continue;
        float& pct_slot = *(float*)(cd + (size_t)ab_idx * 0x10u + 4);
        if (guest) {
            double rem = g_guest_cons_cd.remaining(me, ab_type, now);
            if (rem > 0.0) {
                if (rem > g_guest_cons_cd_total[s])
                    g_guest_cons_cd_total[s] = rem;
                pct_slot = tribe_logic::cooldown_sweep_progress(rem, g_guest_cons_cd_total[s]);
            } else {
                pct_slot = 1.0f;
                g_guest_cons_cd_total[s] = 0.0;
            }
        } else if (host_together) {
            double rem = g_cons_cd.shared_remaining(ab_type, now);
            if (rem > 0.0) {
                if (!chieftain_ability_on_native_cd(chief, ab_idx)) {
                    if (rem > g_host_shared_cd_total[s])
                        g_host_shared_cd_total[s] = rem;
                    pct_slot = tribe_logic::cooldown_sweep_progress(rem, g_host_shared_cd_total[s]);
                    g_host_sweep_owned[s] = true;
                }
            } else if (g_host_sweep_owned[s]) {
                pct_slot = 1.0f;
                g_host_sweep_owned[s] = false;
                g_host_shared_cd_total[s] = 0.0;
            }
        }
    }
}

// BUG-2038: Hook SporeCoop::TribeAbility_SelectedCD (0x00D200A0, cdecl float(int abIdx)) to feed synced
// weapon (1..3) and instrument (4..6) cooldown progress [0..1] into AbilityBar_CooldownProgress / Refresh.
static float SK_CDECL h_SelectedCD(int abIdx)
{
    if (!g_ability_cd_sweep_fix || local_play() || !is_guest() || !active() || game::mode_id() != modes::kTribe)
        return o_SelectedCD(abIdx);
    int slot = tribe_tool_ability_slot(abIdx);
    if (slot < 0 || slot > 5 || !C.sess)
        return o_SelectedCD(abIdx);
    const bool weapon = slot <= 2;
    if (weapon) {
        if (!H || H->time_seconds() - g_gcomb.rx_at > 2.0)
            return o_SelectedCD(abIdx);
    } else if (!g_gsoc.active) {
        return o_SelectedCD(abIdx);
    }
    const uint8_t my = C.sess->my_id();
    int want_tool = weapon ? tribe_logic::weapon_tool_for_slot((uint32_t)slot)
                           : tribe_logic::instrument_tool_for_slot((uint32_t)slot);
    float out_cd = 1.0f;
    bool matched = tribe_logic::selected_tool_ability_cd(
        weapon ? g_gcomb.fighters : g_gsoc.perfs, want_tool,
        [my](uint8_t owner) { return owner == my || can_share_chieftain(my, owner); },
        [](uint16_t id) {
            void* m = member_mirror(id);
            return m && skg::readable((const uint8_t*)m + kSelectedOff, 1) && F<uint8_t>(m, kSelectedOff) != 0;
        },
        out_cd);
    return matched ? out_cd : o_SelectedCD(abIdx);
}

static void guest_matching_tool_users(int want_tool, std::vector<uint16_t>& out_ids, bool& has_match, bool& any_ready)
{
    out_ids.clear();
    has_match = any_ready = false;
    if (!C.sess || want_tool < 1 || want_tool > 6)
        return;
    const bool weapon = want_tool <= 3;
    if (weapon && (!H || H->time_seconds() - g_gcomb.rx_at > 2.0))
        return;
    const uint8_t my = C.sess->my_id();
    has_match = tribe_logic::ready_tool_users(
        weapon ? g_gcomb.fighters : g_gsoc.perfs, want_tool,
        [my](uint8_t owner) { return owner == my || can_share_chieftain(my, owner); },
        [](uint16_t id) {
            void* m = member_mirror(id);
            return m && F<uint8_t>(m, kSelectedOff);
        },
        out_ids);
    any_ready = !out_ids.empty();
}

static int SK_CDECL h_BarStatus(int idx)
{
    if (local_play())
        return o_BarStatus(idx);
    if (g_guest_cons_fix && is_host() && active() && !tribe_rivals::active()) {
        int cons_type = tribe_consequence_ability_type(idx);
        if (cons_type) {
            int st = o_BarStatus(idx);
            double now = H ? H->time_seconds() : 0.0;
            bool in_host_click = (cons_type == g_host_cons_bypass_type && now <= g_host_cons_bypass_until);
            if (st == 0 && !in_host_click && g_cons_cd.shared_on_cooldown(cons_type, now))
                return 0xF; // GD-13: cooling down under shared Together party cooldown
            return st;
        }
    }
    if (g_guest_cons_fix && is_guest() && active()) {
        int cons_type = tribe_consequence_ability_type(idx);
        if (cons_type) {
            uint32_t cell_c = local_cplayer_card(history::kCell);
            uint32_t creat_c = local_cplayer_card(history::kCreature);
            void* pt = player_tribe();
            bool has_ch = false;
            if (pt) {
                if (tribe_rivals::active()) {
                    void* ch = skg::readable(pt, 0x120) ? F<void*>(pt, 0x11C) : nullptr;
                    has_ch = ch && game::listed(ch, kMemberNoun) && !citizen_knocked_out(ch);
                } else {
                    // BUG-1778 / BUG-1857 / BUG-1864 / BUG-2029: Align Guest bar eligibility with Host's actual check
                    // (any living non-KO adult owned by Guest or shared via Shared Chieftain, including armed 1..6).
                    uint8_t my = C.sess ? C.sess->my_id() : 0;
                    for (void* m : members(pt)) {
                        uint8_t mo = m ? owner_of(m) : tribe_logic::kNobody;
                        if (m && game::listed(m, kMemberNoun) && (mo == my || can_share_chieftain(my, mo)) &&
                            skg::readable((const uint8_t*)m + kAgeOff, 1) && F<uint8_t>(m, kAgeOff) == 1 &&
                            !citizen_knocked_out(m)) {
                            has_ch = true;
                            break;
                        }
                    }
                }
            }
            double now = H ? H->time_seconds() : 0.0;
            bool on_cd = g_guest_cons_cd.on_cooldown(C.sess ? C.sess->my_id() : 1, cons_type, now);
            auto res = tribe_logic::validate_consequence_ability(true, cons_type, cell_c, creat_c, pt != nullptr,
                                                                 has_ch, on_cd);
            if (res == tribe_logic::ConsAbilityResult::Allow)
                return 0;
            if (res == tribe_logic::ConsAbilityResult::CardMismatch)
                return 0xA;
            if (res == tribe_logic::ConsAbilityResult::OnCooldown)
                return 0xF;
            return 0xB;
        }
    }
    if (guest_social_allowed() && is_guest() && active()) {
        int slot = tribe_tool_ability_slot(idx);
        if (slot >= 0 && slot <= 2) { // BUG-1683 / BUG-1873: combat weapon abilities (1=Flaming Torches, 2=Stone Axes, 3=Throwing Spears)
            std::vector<uint16_t> ids;
            bool has_match = false, any_ready = false;
            guest_matching_tool_users(tribe_logic::weapon_tool_for_slot((uint32_t)slot), ids, has_match, any_ready);
            return (int)tribe_logic::tribe_weapon_ability_status(true, has_match, any_ready);
        }
        if (g_gsoc.active && slot >= 3 && slot <= 5) {
            std::vector<uint16_t> ids;
            bool has_match = false, any_ready = false;
            guest_matching_tool_users(tribe_logic::instrument_tool_for_slot((uint32_t)slot), ids, has_match, any_ready);
            return (int)tribe_logic::tribe_social_ability_status(true, true, g_gsoc.can_play != 0, has_match, any_ready);
        }
    }
    return o_BarStatus(idx);
}

static bool on_tribe_bar_use(int idx)
{
    if (local_play())
        return false; // while host is away/in editor, execute Consequence abilities and instruments locally
    if (g_guest_cons_fix && is_host() && active() && !tribe_rivals::active()) {
        int cons_type = tribe_consequence_ability_type(idx);
        if (cons_type) {
            double now = H ? H->time_seconds() : 0.0;
            if (g_cons_cd.shared_on_cooldown(cons_type, now))
                return true; // GD-13: block Host activation while shared Together party cooldown is active
            if (o_BarStatus && o_BarStatus(idx) == 0) {
                void* pt = player_tribe();
                void* ch = (pt && skg::readable(pt, 0x120)) ? F<void*>(pt, 0x11C) : nullptr;
                int ab_idx = ch ? chieftain_ability_index_for_type(ch, cons_type) : -1;
                double cd_sec = tribe_logic::consequence_guard_cooldown(chieftain_ability_recharge_sec(ch, ab_idx));
                size_t n_players = C.sess ? C.sess->players().size() : 1;
                double shared_cd = cd_sec * tribe_logic::together_shared_cd_factor(n_players);
                g_cons_cd.mark_used_key(stable_player_key(0), cons_type, now, cd_sec);
                g_cons_cd.mark_shared_used(cons_type, now, shared_cd);
                int slot_i = tribe_logic::consequence_ability_slot(cons_type);
                if (slot_i >= 0)
                    g_host_shared_cd_total[slot_i] = std::max(g_host_shared_cd_total[slot_i], shared_cd);
                g_host_cons_bypass_type = cons_type;
                g_host_cons_bypass_until = now + 0.05;
                if (C.sess)
                    for (const auto& pl : C.sess->players())
                        if (pl.id != 0 && pl.id < 8)
                            host_send_combat_and_cd(pl.id, now);
            }
            return false; // allow native Host activation to proceed
        }
    }
    if (g_guest_cons_fix && is_guest() && active()) {
        int cons_type = tribe_consequence_ability_type(idx);
        if (cons_type) {
            (void)guest_request_consequence_ability(cons_type);
            return true;
        }
    }
    if (!guest_social_allowed() || !is_guest() || !active())
        return false;
    int slot = tribe_tool_ability_slot(idx);
    if (slot >= 0 && slot <= 2) { // BUG-1683: Guest combat weapon ability activation
        std::vector<uint16_t> ids;
        bool has_match = false, any_ready = false;
        guest_matching_tool_users(tribe_logic::weapon_tool_for_slot((uint32_t)slot), ids, has_match, any_ready);
        uint32_t st = tribe_logic::tribe_weapon_ability_status(true, has_match, any_ready);
        if (st == 0 && !ids.empty()) {
            send_cmd(tribe_logic::kCmdSocialPlay, ids, slot, {}, {});
            g_guest_social_plays_sent++;
        }
        return true;
    }
    if (!g_gsoc.active || slot < 3 || slot > 5)
        return false;
    std::vector<uint16_t> ids;
    bool has_match = false, any_ready = false;
    guest_matching_tool_users(tribe_logic::instrument_tool_for_slot((uint32_t)slot), ids, has_match, any_ready);
    uint32_t st = tribe_logic::tribe_social_ability_status(true, true, g_gsoc.can_play != 0, has_match, any_ready);
    if (st == 0 && !ids.empty()) {
        send_cmd(tribe_logic::kCmdSocialPlay, ids, slot, {}, {});
        g_guest_social_plays_sent++;
    }
    return true;
}

std::string guest_social_status()
{
    char b[320];
    void* ui = tribe_social_ui();
    snprintf(b, sizeof b,
             "tribe guest social: fix=%d active=%d state=%u can_play=%u req_inst=%d outcome=%u progress=%.3f "
             "ui_vis=%d perfs=%zu choose_over=%u plays_sent=%u plays_host=%u tx=%u rx=%u bar_rebuilds=%u (BUG-1561)\n",
             (int)g_guest_social_fix, (int)g_gsoc.active, (unsigned)g_gsoc.state, (unsigned)g_gsoc.can_play,
             (int)g_gsoc.req_inst, (unsigned)g_gsoc.outcome, g_gsoc.progress, tribe_social_ui_vis(ui),
             g_gsoc.perfs.size(), g_guest_social_choose_over, g_guest_social_plays_sent, g_guest_social_plays_host,
             g_guest_social_tx, g_guest_social_rx, g_bar_rebuilds);
    return b;
}

void note_together_audio_clear() { g_together_audio_counts.clear(); }

void abilities_init()
{
    a_TribeAbilities = H->sym("SporeCoop::TribeAbilities");
    a_CreatureAbilityIndex = H->sym("SporeCoop::Creature_AbilityIndex");
    a_BTPostStimulus = H->sym("SporeCoop::BT_PostStimulus");
    a_BarPtr = H->sym("SporeCoop::AbilityBar_ptr");
    a_BarRebuild = H->sym("SporeCoop::AbilityBar_Rebuild");
    a_BarAbility = H->sym("SporeCoop::AbilityBar_Ability");
    a_RemoveProp = H->sym("SporeCoop::Player_RemoveProperty"); // BUG-2029
    a_BarStatus = H->sym("SporeCoop::AbilityBar_Status");
    a_AbilityUse = H->sym("SporeCoop::Ability_Use");
    a_SocialMeterVis = H->sym("SporeCoop::SocialMeter_SetVisible");
    a_PerfSucceeded = H->sym("SporeCoop::TribePerformance_Succeeded");
    a_TribeUIGet = H->sym("SporeCoop::cTribeUI_Get");
    a_RelMgrGet = H->sym("Simulator::cRelationshipManager::Get");
    a_RelCalc = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
    a_RelLevel = H->sym("Simulator::cRelationshipManager::GetRelationshipLevel");
    // SporeCoop::Ability_Use (EP1 0x00D1E930) is hooked once by player_rules::h_AbilityUse and delegates here via
    // tribe::on_ability_use for Pass 2 #278 P1 #4/#6 (Host Fireworks & consequence casts).
    if (a_BarStatus) // BUG-1561
        H->hook_create(M, (void*)a_BarStatus, (void*)h_BarStatus, (void**)&o_BarStatus);
    if (uintptr_t a = H->sym("SporeCoop::TribeAbility_SelectedCD")) // BUG-2038
        H->hook_create(M, (void*)a, (void*)h_SelectedCD, (void**)&o_SelectedCD);
    social::set_tribe_bar_use(on_tribe_bar_use); // BUG-1561
}

} // namespace tribe
