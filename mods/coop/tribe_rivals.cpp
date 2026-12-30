// Tribe Rivals runtime module (WP-R4 of 0.8.0, BUG-1548, docs/11-rivals.md 11.3.3, 11.4-11.9).
#ifndef TRIBE_RIVALS_TEST_ONLY
#include "tribe_rivals.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "call_guard.h"
#include "civ_rivals.h"
#include "creations.h"
#include "fixes.h"
#include "game.h"
#include "history.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "npc.h"
#include "party_difficulty.h"
#include "pause_guard_rt.h"
#include "rivals.h"
#include "savestrip.h"
#include "species_line.h"
#include "sporekit_game.hpp"
#include "store.h"
#include "tribe.h"
#include "tribe_internal.h"
#include "tribe_logic.h"
#include "tribe_rivals_logic.h"
#include "wire/rivals_faction.h"
#include "world.h"

using skg::thiscall;
using skg::vcall;

namespace tribe {
bool guest_request_consequence_ability(int ab_type); // BUG-1564: defined in tribe.cpp
bool goal_progress_already_credited(void* stage, void* target_tribe); // BUG-2030: defined in tribe.cpp
}

namespace tribe_rivals {

static const SkHost* H = nullptr;
static SkMod* M = nullptr;
static net::Session* S = nullptr;

static bool g_rivals_tribe_fix = true;
COOP_FIX("rivals.tribe", "BUG-1548", g_rivals_tribe_fix,
         "tribe: Tribe Rivals mode (NPC tribe takeover, guest perspective swap, per-player NPC relations & influence, "
         "war PvP with inviolable main village, alliance gifts, >50% stage end & Tribe draft)");

static bool g_war_stance_fix = true;
COOP_FIX("rivals.tribe_war_stance", "BUG-1949", g_war_stance_fix,
         "tribe: preserve Social mode actions on rival players at war");

static bool g_pack_pets_fix = true;
COOP_FIX("rivals.tribe_pack_pets", "BUG-1564", g_pack_pets_fix,
         "tribe: carry over each player's Creature-stage pack species as domesticated village pets in Tribe Rivals");

static bool g_wipe_recovery_fix = true;
COOP_FIX("rivals.tribe_wipe_recovery", "BUG-1571", g_wipe_recovery_fix,
         "tribe: prevent PopDestroyed Game Over in Tribe Rivals, auto-respawn wiped player tribes, keep Add Baby usable, and grant 5-minute PvP immunity");

static bool g_tribe_polish_fix = true;
COOP_FIX("rivals.tribe_polish", "BUG-1573", g_tribe_polish_fix,
         "tribe: block Neutral/Ally/Shield food-mat stealing, clamp guest starting food to match host, rebuild held staff after species swap, and explain rival main-hut 10% floor");

static bool g_tribe_082_fix = true;
COOP_FIX("rivals.tribe_fixes_082", "BUG-1580", g_tribe_082_fix,
         "tribe: enforce 6/9/12 pop cap, real o_Form growth check, Host+Guest species/diet sync, persisted pol assignment, rival alliance exclusion from NPC victory, guest tool sell, night-sleep/peace aggro guard, and chieftain KO recovery");

static bool g_npc_hut_conquest_fix = true;
COOP_FIX("rivals.tribe_npc_hut_conquest", "BUG-1585", g_npc_hut_conquest_fix,
         "tribe: only block 0x058BADDD HutDestroyed Game Over for player-owned tribes in Tribe Rivals so destroying NPC huts still conquers them and advances Tribe stage");

static bool g_tribe_sell_cast_fix = true;
COOP_FIX("rivals.tribe_sell_cast", "BUG-1586", g_tribe_sell_cast_fix,
         "tribe: cast cSpatialObject via vtable +0xB8 (not +0x0C) in h_CommunityEditorSell so selling a tool hut on Guest never corrupts the tool or crashes");

static bool g_tribe_alliance_sync_fix = true;
COOP_FIX("rivals.tribe_alliance_sync", "BUG-1587", g_tribe_alliance_sync_fix,
         "tribe: track guest NPC alliances in host_eval_tick, sync SK_NPC_RELS immediately on social/gift events, and update guest native Tribe progress bar (+0x10F0/+0x10F4)");

static bool g_fix_tribe_guest_camera = true;
COOP_FIX("rivals.tribe_guest_camera", "BUG-1592", g_fix_tribe_guest_camera,
         "tribe: center guest camera on their own tribe hut after perspective swap in Tribe Rivals");

static bool g_tribe_local_notices_fix = true;
COOP_FIX("rivals.tribe_local_notices", "BUG-1608", g_tribe_local_notices_fix,
         "tribe: route personal Tribe Rivals notices (chieftain KO/recovery, PvP shield, draft payouts, hints) to local feed instead of global broadcast and debounce KO notices");

static bool g_tribe_guest_pop_cap_fix = true;
COOP_FIX("rivals.tribe_guest_pop_cap", "BUG-1620", g_tribe_guest_pop_cap_fix,
         "tribe: override cTribe_MaxPopulation on player-owned rival tribes to 6/9/12 hut-tier cap, upgrade hut tier & HUD cap from subjugated NPCs, and avoid post-deduction guest food double-check in BabyBorn");

static void local_notice(const std::string& msg)
{
    if (should_use_local_feed_for_personal_notice(g_tribe_local_notices_fix)) {
        if (tribe::C.feed)
            tribe::C.feed(msg);
    } else if (tribe::C.notice) {
        tribe::C.notice(msg);
    }
}

// ---- Game addresses (verified GOG 2024 dc04aee5, docs/re/tribe.md#tribe-rivals-re) ----
static uintptr_t a_SetPlayerTribe = 0;
static uintptr_t a_PlannerUpdate = 0;
static uintptr_t a_HutTD = 0;
static uintptr_t a_ToolTD = 0;
static uintptr_t a_SetConquered = 0;
static uintptr_t a_TribeGoalListener = 0;
static uintptr_t a_MissionSetTarget = 0;
static uintptr_t a_MissionComplete = 0;
static uintptr_t a_StageAddGoal = 0;
static uintptr_t a_CommunityEditorSell = 0;
static uintptr_t a_DoAction = 0;
static uintptr_t a_SetValueVector3 = 0;
static uintptr_t a_SpeciesSlot = 0;
static uintptr_t a_SetSpeciesSlot = 0;
static uintptr_t a_IsToolPurchased = 0;
static uintptr_t a_SetToolPurchased = 0;
static uintptr_t a_AddFood = 0;
static uintptr_t a_FoodFx = 0;
static uintptr_t a_GetCursor = 0;
static uintptr_t a_CursorSetObjects = 0;
static uintptr_t a_MinimapRebuild = 0;
static uintptr_t a_TribeUiGet = 0;
static uintptr_t a_RemoveMemberCard = 0; // BUG-1684
static uintptr_t a_AddMemberCard = 0;    // BUG-1684
static uintptr_t a_BarPtr = 0;           // BUG-1684
static uintptr_t a_BarRebuild = 0;       // BUG-1684
static uintptr_t a_UnlockToolNotify = 0;
static uintptr_t a_ToolSetAt = 0;
static uintptr_t a_RelMgrGet = 0;
static uintptr_t a_RelCalc = 0;
static uintptr_t a_RelCalcAbs = 0;
static uintptr_t a_ToolGetRefundMoney = 0;
static uintptr_t a_TotemAddSeg_riv = 0;
static uintptr_t a_ColorLookup_riv = 0;
static uintptr_t a_ChiefRespawnSec_riv = 0;
static uintptr_t a_FloatMapAt_riv = 0;

static bool g_in_rel_calc_abs = false;
CALL_GUARD("tribe_rivals.rel_calc_abs", g_in_rel_calc_abs);

// Pass 2 #278 P1 #5 + #311 Guardrail B: Per-player NPC gift/Fireworks decay timers on Host.
static GuestGiftDecayTable g_guest_gift_decay;
static double g_last_gift_decay_tick = 0.0;

// Pass 2 #320 P1 #5 + Rare Drama Event Parity state.
static TribeDramaParityState g_drama_parity;
static uint8_t g_active_food_raid_pid = kNoOwner;
static uint8_t g_active_ufo_pid = kNoOwner;
static uintptr_t a_RelApply = 0;
static uintptr_t a_RelLevel = 0;
static uintptr_t a_SetSpecies = 0;
static uintptr_t a_SetSpeciesProfile = 0;
static uintptr_t a_SetChieftain = 0;
static uintptr_t a_CreateHerd = 0;
static uintptr_t a_HerdEnable = 0;
static uintptr_t a_CreatureCreate = 0;
static uintptr_t a_GetDomHerd = 0;
static uintptr_t a_SimCamGet = 0;
static uintptr_t a_SimCamGoTo = 0;
static uintptr_t a_MaxPop = 0;
static uintptr_t a_TribeHudPtr = 0;

constexpr uint32_t kTribeNoun = 0x18C6D19u;
constexpr uint32_t kCitizenNoun = 0x18EB4B7u;
constexpr uint32_t kHutNoun = 0x1E4DAAEu;
constexpr uint32_t kToolNoun = 0x18C8F0Cu;
constexpr uint32_t kFoodMatNoun = 0x0629BAFEu; // BUG-1573: cTribe +0x260 mpFoodMat (action 0x21 RaidFood)
constexpr uint32_t kGameBundleNoun = 0x018C431Cu; // cGameBundle food bundle on a tribe's food mat (container at +0x128)
constexpr uint32_t kRelEventSocial = kRelEventIdSocial;     // 0x0530CF07u
constexpr uint32_t kRelEventGift = kRelEventIdGift;         // 0x0530CF06u (BUG-1644: was wrongly 0x0530CF02u RaidFood!)
constexpr uint32_t kMsgFlyingFishDrop = 0x060C7AC7u;        // BUG-1661: Swarm effect 0x3F370771 fish drop callback
constexpr uint32_t kMsgPopDestroyed = 0x05C80207u; // BUG-1571: TribeGame_GoalListener PopDestroyed -> TRG_PRE_PopDestroyed
constexpr uint32_t kMsgHutDestroyed = 0x058BADDDu; // BUG-1571: TribeGame_GoalListener HutDestroyed -> TRG_PRE_HutDestroyed
constexpr uintptr_t kProfKeyOff = 0x504;
constexpr uintptr_t kProfGenOff = 0x53C;
constexpr uintptr_t kSpKeyOff = 0xB28;

template <typename T>
static T& F(void* p, uintptr_t off)
{
    return *(T*)((uint8_t*)p + off);
}

static bool is_host() { return S && S->connected() && S->role() == net::Role::Host; }
static bool is_guest() { return S && S->connected() && S->role() == net::Role::Client; }
static uint8_t my_id() { return S ? S->my_id() : 0; }

static bool in_editor_or_load_mode()
{
    uint32_t m = game::mode_id();
    return m == modes::kEditor || m == modes::kEdit || m == modes::kLoad;
}

bool enabled() { return g_rivals_tribe_fix && rivals::enabled(); }

bool active()
{
    return g_rivals_tribe_fix && rivals::active_in_stage() && game::mode_id() == modes::kTribe && S && S->connected();
}

static bool g_was_active_flag_ref(); // forward declared helper below
bool active_in_mode()
{
    if (active())
        return true;
    return g_rivals_tribe_fix && g_was_active_flag_ref() && S && S->connected() &&
           rivals::stage_is_rivals(rivals::Stage::Tribe) && in_editor_or_load_mode();
}

static uint32_t tribe_pol(void* t)
{
    if (!t || !skg::readable(t, 0x34))
        return 0;
    return F<uint32_t>(t, 0x30);
}

static bool tribe_conquered(void* t)
{
    return t && skg::readable(t, 0x558) && F<uint8_t>(t, 0x556) != 0;
}

static uint32_t tribe_hut_tier(void* t)
{
    if (!t || !skg::readable(t, 0x3C))
        return 0;
    return F<uint32_t>(t, 0x38);
}

static bool tribe_has_live_hut(void* t, float* out_hp = nullptr)
{
    if (out_hp)
        *out_hp = 0.0f;
    if (!t || !skg::readable(t, 0x36C))
        return false;
    void* hut = F<void*>(t, 0x368);
    if (!hut || !game::listed(hut, kHutNoun) || !skg::readable(hut, 0x160))
        return false;
    int comb_state = F<int>(hut, 0x120 + 0x34);
    float hp = F<float>(hut, 0x120 + 0x38);
    if (out_hp)
        *out_hp = std::isfinite(hp) ? hp : 0.0f;
    return comb_state != 2 && std::isfinite(hp) && hp > 0.0f;
}

static bool citizen_knocked_out(void* c)
{
    if (!c || !game::listed(c, kCitizenNoun))
        return true;
    bool dead = game::is_dead(c);
    float hp = game::health(c);
    uint32_t flags = skg::readable((uint8_t*)c + 0xB58, 4) ? F<uint32_t>(c, 0xB58) : 0u;
    uint32_t node = 0;
    if (skg::readable((uint8_t*)c + 0xB4C, 4)) {
        uint8_t* ai = F<uint8_t*>(c, 0xB4C);
        if (ai && skg::readable(ai + 0x1D8, 4))
            node = *(uint32_t*)(ai + 0x1D8);
    }
    return is_citizen_knocked_out(dead, hp, flags, node);
}

static int32_t tribe_food(void* t)
{
    if (!t || !skg::readable(t, 0x230))
        return 0;
    return vcall<int>(t, 0xA4 / 4);
}

static void tribe_add_food(void* t, int32_t delta)
{
    if (!t || !delta || !a_AddFood || !skg::readable(t, 0x230))
        return;
    int32_t cur = tribe_food(t);
    if (delta < 0 && -delta > cur)
        delta = -cur;
    if (!delta)
        return;
    thiscall<void>(a_AddFood, t, (int)delta);
    if (a_FoodFx && t == tribe::player_tribe())
        game::tribe_food_visuals(t, (float)delta);
}

static void tribe_set_food(void* t, int32_t target)
{
    if (!t || target < 0)
        return;
    int32_t cur = tribe_food(t);
    if (target != cur)
        tribe_add_food(t, target - cur);
}

static uint32_t tribe_tools_mask(void* t)
{
    if (!t || !skg::readable(t, 0x19DC))
        return 0;
    uint32_t mask = 0;
    if (a_IsToolPurchased) {
        for (int k = kMinToolKind; k <= kMaxToolKind; k++)
            if (thiscall<bool>(a_IsToolPurchased, t, k))
                mask |= (1u << k);
    } else {
        mask = F<uint32_t>(t, 0x19D8) & 0x3FEu;
    }
    for (void* tool : tribe::tribe_tools(t)) {
        int k = tribe::tool_type(tool);
        if (k >= kMinToolKind && k <= kMaxToolKind)
            mask |= (1u << k);
    }
    return mask;
}

static bool vtable_ok(const void* obj, size_t bytes)
{
    if (!obj || !skg::readable(obj, 4))
        return false;
    uintptr_t vt = *(const uintptr_t*)obj;
    return vt >= 0x10000u && skg::readable((const void*)vt, bytes);
}

static std::vector<int> g_pending_tool_ui_unlocks;
static bool g_tool_ui_unlock_queued = false;
struct PendingRivalsSpecies {
    game::LiveRef ref;
    creations::Key key{};
};
static std::vector<PendingRivalsSpecies> g_pending_rivals_species;
static bool g_rivals_species_queued = false;
static AwayFoodBudget g_away_food_budget;
// Pass 3 TC-09: Deferred outside-Present() queues and dedup flags for Tribe Rivals world mutations.
enum class HostDeferredKind : uint8_t { BuyMember = 0, SellTool = 1, FoodDelta = 2, Gift = 3, RaidFood = 4 };
struct PendingHostFactionOp {
    HostDeferredKind kind = HostDeferredKind::BuyMember;
    uint8_t from = 0;
    uint8_t to = 0;
    GiftKind gift_kind = GiftKind::Food;
    int32_t value = 0;
    double at = 0.0;
    bool away_grace = false;
    uint32_t epoch = 0;
};
struct PendingGuestFoodTotal {
    bool pending = false;
    int32_t value = 0;
    uint32_t tools_mask = 0;
    uint32_t epoch = 0;
};
static std::vector<PendingHostFactionOp> g_pending_host_faction_ops;
static bool g_host_faction_ops_queued = false;
static PendingGuestFoodTotal g_pending_guest_food_total;
static bool g_guest_food_total_queued = false;
static bool g_host_away_drain_queued = false;
static uint32_t g_host_away_drain_epoch = 0;
static bool g_host_wipe_queued = false;
static uint32_t g_host_wipe_epoch = 0;
static bool g_host_unlock_advance_queued = false;
static bool g_host_unlock_advance_pending = false;
static uint32_t g_host_unlock_advance_epoch = 0;

LIFECYCLE_STATE(
    "tribe_rivals.tool_ui_unlocks", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_pending_tool_ui_unlocks.clear();
        g_tool_ui_unlock_queued = false;
        g_pending_rivals_species.clear();
        g_rivals_species_queued = false;
        g_away_food_budget.clear();
        g_pending_host_faction_ops.clear();
        g_host_faction_ops_queued = false;
        g_pending_guest_food_total = PendingGuestFoodTotal{};
        g_guest_food_total_queued = false;
        g_host_away_drain_queued = false;
        g_host_away_drain_epoch = 0;
        g_host_wipe_queued = false;
        g_host_wipe_epoch = 0;
        g_host_unlock_advance_queued = false;
        g_host_unlock_advance_pending = false;
        g_host_unlock_advance_epoch = 0;
    },
    []() -> size_t {
        return g_pending_tool_ui_unlocks.size() + g_pending_rivals_species.size() + g_pending_host_faction_ops.size() +
               (g_pending_guest_food_total.pending ? 1u : 0u) + (g_host_faction_ops_queued ? 1u : 0u) +
               (g_guest_food_total_queued ? 1u : 0u) + (g_host_away_drain_queued ? 1u : 0u) +
               (g_host_wipe_queued ? 1u : 0u) + (g_host_unlock_advance_queued ? 1u : 0u) +
               (g_host_unlock_advance_pending ? 1u : 0u);
    });

static StarterTools g_starter_tools;

uint16_t starter_tool_mask()
{
    if (g_starter_tools.pair)
        return g_starter_tools.pair;
    // Legacy saves have no separate starter record. Keep the unique-pair fallback.
    return tribe::read_unlocked_tool_mask();
}

static void flush_tool_ui_unlocks_task(void*)
{
    g_tool_ui_unlock_queued = false;
    if (game::mode_id() != modes::kTribe || g_pending_tool_ui_unlocks.empty()) {
        g_pending_tool_ui_unlocks.clear();
        return;
    }
    auto kinds = std::move(g_pending_tool_ui_unlocks);
    g_pending_tool_ui_unlocks.clear();
    void* ui = a_TribeUiGet ? skg::cdecl_call<void*>(a_TribeUiGet) : nullptr;
    if (!ui || !a_ToolSetAt || !skg::readable((uint8_t*)ui + 0xA8, 0x18))
        return;
    // P1-23 / P1-21: Skip tools whose key is already present in cTribeUI+0xA8 (even when Planner close zeroed val=0)
    // so repeated FoodTotal / conquest syncs never spam NEW! badges or unlock notifications.
    uint16_t existing = tribe::read_unlocked_tool_mask();
    if (is_host() && active() && !g_starter_tools.pair) {
        if (void* pt = tribe::player_tribe(); pt && !tribe_hut_tier(pt))
            g_starter_tools.observe(existing);
    }
    for (int kind : kinds) {
        if (kind < kMinToolKind || kind > kMaxToolKind)
            continue;
        if ((existing & (1u << (kind - 1))) != 0)
            continue;
        // BUG-1625 / BUG-1674: call Tribe_UnlockToolNotify outside Present before inserting into cTribeUI+0xA8.
        if (a_UnlockToolNotify)
            skg::cdecl_call<void>(a_UnlockToolNotify, kind);
        int k = kind;
        int* slot = thiscall<int*>(a_ToolSetAt, (uint8_t*)ui + 0xA8, &k);
        if (slot)
            *slot = 1;
        existing |= (uint16_t)(1u << (kind - 1));
    }
}

static void unlock_tool_local(int kind, void* t)
{
    if (kind < kMinToolKind || kind > kMaxToolKind)
        return;
    if (t && a_SetToolPurchased && skg::readable(t, 0x19DC))
        thiscall<void>(a_SetToolPurchased, t, kind);
    if (std::find(g_pending_tool_ui_unlocks.begin(), g_pending_tool_ui_unlocks.end(), kind) ==
        g_pending_tool_ui_unlocks.end())
        g_pending_tool_ui_unlocks.push_back(kind);
    if (H && !g_tool_ui_unlock_queued) {
        g_tool_ui_unlock_queued = true;
        H->run_outside_frame(flush_tool_ui_unlocks_task, nullptr);
    }
}

static void* rel_mgr()
{
    void* m = a_RelMgrGet ? skg::cdecl_call<void*>(a_RelMgrGet) : nullptr;
    return m && skg::readable(m, 0x24) ? m : nullptr;
}

static void rel_thresholds(void* mgr, float& t0, float& t1, float& t2, float& t3)
{
    t0 = -6.0f;
    t1 = -2.0f;
    t2 = 2.0f;
    t3 = 6.0f;
    if (mgr && skg::readable(mgr, 0x20)) {
        float a = F<float>(mgr, 0x10), b = F<float>(mgr, 0x14), c = F<float>(mgr, 0x18), d = F<float>(mgr, 0x1C);
        if (std::isfinite(a) && std::isfinite(b) && std::isfinite(c) && std::isfinite(d) && a < b && b < c && c < d) {
            t0 = a;
            t1 = b;
            t2 = c;
            t3 = d;
        }
    }
}

static float rel_value(void* mgr, uint32_t polA, uint32_t polB)
{
    if (!mgr || !a_RelCalc || !polA || !polB)
        return 0.0f;
    return thiscall<float>(a_RelCalc, mgr, polA, polB, 0);
}

static float rel_value_abs(void* mgr, uint32_t polA, uint32_t polB)
{
    if (!mgr || !a_RelCalcAbs || !polA || !polB)
        return rel_value(mgr, polA, polB);
    return thiscall<float>(a_RelCalcAbs, mgr, polA, polB, 0);
}

static int rel_level_of(void* mgr, float val)
{
    if (!mgr || !a_RelLevel)
        return 2;
    return thiscall<int>(a_RelLevel, mgr, val);
}

// ---- Runtime state ----
struct OwnedTribe {
    void* ptr = nullptr;
    uint32_t serial = 0;
    uint32_t pol = 0;
    net::Vec3 pos{};
    creations::Key orig_slot_key{}; // BUG-1775 (TRIBE-05): value key instead of un-refcounted raw cSpeciesProfile*
    uint32_t swapped_key[3] = {};
    bool species_swapped = false;
    bool members_swapped = false;
    int32_t last_sent_food = -1;
    uint32_t last_sent_tools = 0;
};

struct GuestSpeciesState {
    void* ptr = nullptr;
    uint32_t serial = 0;
    uint32_t pol = 0;
    creations::Key orig_slot_key{}; // BUG-1775 (TRIBE-05)
    uint32_t swapped_key[3] = {};
    bool species_swapped = false;
    bool members_swapped = false;
};

static OwnedTribe g_owned[rivals::kMaxPlayers];
static std::string g_slot_key[rivals::kMaxPlayers];
static GuestSpeciesState g_guest_sp[rivals::kMaxPlayers];
static uint32_t g_assign_rev = 0;
static bool g_was_active = false;
static uint32_t g_rivals_world = 0; // BUG-1684: world ID when Tribe Rivals was last active
static bool g_was_active_flag_ref() { return g_was_active; }
static bool g_guest_npc_rels_rx = false;

// Guest perspective swap state (R1)
static std::vector<AssignEntry> g_guest_assign;
static void* g_orig_pt = nullptr;
static uint32_t g_orig_pt_serial = 0;
static void* g_my_tribe = nullptr;
static uint32_t g_my_tribe_serial = 0;
static bool g_swapped = false;
static bool g_camera_centered = false;
static bool g_save_temp_unswapped = false;
static std::vector<NpcRelEntry> g_guest_npc_rels;

// Host R4 per-player NPC relations & stage race state
static NpcRelations g_npc_rels;
static std::set<uint32_t> g_known_living_npcs; // Host: actual living NPC tribe pol IDs (preserved across Outfitter)
static bool g_stage_won_reported = false;
static bool g_race_end_handled = false;
static double g_last_eval_at = 0.0;
static double g_last_guest_pvp_rel = 0.0;
static double g_last_guest_sp_sync = 0.0;
static double g_last_assign_tx = 0.0;
static double g_last_food_tx = 0.0;
static double g_last_rel_tx = 0.0;
static double g_last_auto_form = 0.0;
static uint32_t g_auto_form_count = 0;
static bool g_waiting_village[rivals::kMaxPlayers] = {};
// BUG-2168: set when `coop.store adopt` transfers an authoritative source village to a live guest slot
// currently holding a temporary village; withholds the temporary village from saves/disconnects until live rebind.
static bool g_adopt_rebind_pending[rivals::kMaxPlayers] = {};
static double g_last_raid_at[rivals::kMaxPlayers] = {-100.0, -100.0, -100.0, -100.0};
static NpcInfluenceLimiter g_npc_inf_limiter; // GD-32 (BUG-1811): anti-farming Influence cap & cooldown
static std::set<std::pair<std::string, uint32_t>> g_chronicle_npc_awarded; // GD-43 (BUG-1811): once per (player, npc_pol)
static uint8_t g_last_sub_count[rivals::kMaxPlayers] = {}; // GD-12: track subjugated count transitions
static double g_sub_reached_at[rivals::kMaxPlayers] = {1e18, 1e18, 1e18, 1e18}; // GD-12: fair tie-break timestamp
static std::map<std::pair<uint8_t, uint32_t>, double> g_last_prot_alert; // GD-57: throttled alert per (ally, npc_pol)
static std::vector<RecentPvpTarget> g_recent_pvp_targets; // GD-33: track recently PvP-hit villagers for kill detection
static double g_last_pvp_kill_at[rivals::kMaxPlayers][rivals::kMaxPlayers] = {
    {-1e9, -1e9, -1e9, -1e9},
    {-1e9, -1e9, -1e9, -1e9},
    {-1e9, -1e9, -1e9, -1e9},
    {-1e9, -1e9, -1e9, -1e9},
};
static double g_last_peace_ai_tick = 0.0;
static double g_chief_ko_until[rivals::kMaxPlayers] = {};
static bool g_chief_ko_active[rivals::kMaxPlayers] = {};
static ChiefKoNoticeState g_chief_ko_notice;
static double g_last_chief_ko_tx = 0.0;

// Save-strip temporary backup for host & guest species slots and swapped rival citizens' +0xB28 keys
struct SavedSlot {
    void* tribe = nullptr;
    uint32_t serial = 0;
    creations::Key cur_slot_key{};  // BUG-1775 (TRIBE-05): re-resolved via species_by_key on save_end
    creations::Key orig_slot_key{};
};
static std::vector<SavedSlot> g_saved_slots;
// TCV-04: Retain original disk species keys for tribes whose owning guest disconnected so save_start(),
// save_end(), reconnect swaps, and restore_host_species_slots() never leak 0x7D...... temp keys into .spo saves.
struct LeftSpeciesSlot {
    void* ptr = nullptr;
    uint32_t serial = 0;
    creations::Key orig_slot_key{};
    uint32_t swapped_key[3] = {};
};
static std::unordered_map<uint32_t, LeftSpeciesSlot> g_left_species_slots; // pol -> original slot key
struct SavedCitizenKey {
    void* citizen = nullptr;
    uint32_t serial = 0;
    uint32_t key[3] = {};
    void* prof = nullptr;
};
static std::vector<SavedCitizenKey> g_saved_citizen_keys;

// Away-play preservation while host is temporarily in an editor (kEdit/kEditor/kLoad, BUG-1681):
// queue guest SellTool / BuyMember / FoodDelta / Gift / RaidFood / DraftPick / StageRaceEnd / NpcInfluence ops on host
// and preserve guest local food delta across host absence.
static std::vector<AwayOp> g_away_ops;
static GuestAwayFoodState g_guest_away_food;
static double g_guest_away_food_hold_until = -100.0;
// H13-2: Host post-editor grace window allowing positive FoodDelta only while Host is in an editor
// or within 5.0 s after returning to the same world (prevents live-play food minting).
static double g_host_away_food_until = -100.0;
static uint32_t g_host_away_food_world = 0;

// Persistence (store.cpp "tribe.rivals" v2 & "tribe.rivals.progress" v1): village claims, conquests, Chronicle awards
using StoredAssign = StoredTribeClaim;
static std::vector<StoredAssign> g_stored_assign;
static uint32_t g_store_serial = 0;
static std::string g_progress_world;
static std::set<uint32_t> g_restored_conquests;

static std::string player_stable_key(uint8_t pid)
{
    std::string k = store::key_of(pid);
    if (!k.empty())
        return k;
    if (S) {
        std::string nm = S->name_of(pid);
        if (!nm.empty())
            return "name:" + nm;
    }
    return "";
}

// Diagnostics counters
static uint32_t g_planner_skipped = 0;
static uint32_t g_pvp_hits = 0;
static uint32_t g_pvp_blocked = 0;
static uint32_t g_hut_clamped = 0;
static uint32_t g_tool_pvp_hits = 0;
static uint32_t g_conquer_blocked = 0;
static uint32_t g_gifts_done = 0;
static uint32_t g_raids_done = 0;
static uint32_t g_inf_earned = 0;
static uint32_t g_draft_unlocked = 0;
static uint32_t g_draft_payouts_applied = 0;
static uint32_t g_species_swaps = 0;
static uint32_t g_pack_pets_spawned = 0; // BUG-1564
static uint32_t g_babies_capped = 0;     // BUG-1580
static uint32_t g_rival_mission_blocked = 0;
static uint32_t g_tools_sold = 0;
static uint32_t g_peace_aggro_cleared = 0;
static uint32_t g_sleep_suppressed = 0;
static uint32_t g_pop_cap_overrides = 0; // BUG-1620
static uint32_t g_hut_upgrades = 0;      // BUG-1620
static int g_guest_subjugated = 0;       // BUG-1620
static uint32_t g_last_npc_count = 0;
static int g_last_win_needed = 1;

// BUG-1571: Tribe Rivals wipe recovery, PopDestroyed Game Over guard, and 5-minute PvP immunity
static PlayerWipeState g_wipe[rivals::kMaxPlayers];
static double g_wipe_respawn_delay = kDefaultWipeRespawnDelay;
static double g_wipe_immune_duration = kDefaultWipeImmunityDuration;
static double g_last_wipe_tick = 0.0;
static double g_last_immune_tx = 0.0;
static uint32_t g_pop_gameover_blocked = 0;
static uint32_t g_wipes_detected = 0;
static uint32_t g_wipes_recovered = 0;
static uint32_t g_immune_blocked = 0;
static uint32_t g_immune_broken = 0;
static uint32_t g_foodmat_blocked = 0;
static double g_last_hut_floor_notice[rivals::kMaxPlayers] = {};
static double g_last_pvp_social_hint[rivals::kMaxPlayers] = {};

static void host_send_local_hint(uint8_t pid, int32_t hint_id)
{
    if (!rivals::valid_player(pid))
        return;
    if (pid == 0) {
        if (hint_id == 1)
            local_notice(i18n::tr(
                "To ally with another player in Rivals, use the Rivals Diplomacy panel."));
        else if (hint_id == 2)
            local_notice(i18n::tr("Rival main hut is protected from destruction (attacks raid food instead)."));
        else if (hint_id == 3)
            local_notice(i18n::tr(
                "Your protected NPC tribe is under attack! (50% damage reduction active)"));
        return;
    }
    if (!is_host())
        return;
    net::Writer w;
    write_food_sync(w, {CustomOp::LocalHint, pid, hint_id, 0});
    rivals::send_faction_to(pid, rivals::Stage::Tribe, wire::rivals_faction::SK_STAGE_CUSTOM, w);
}

// GD-43 (BUG-1811): Award Chronicle points ONCE per (player, npc_pol) when subjugating (allied/conquered) an NPC tribe.
static void maybe_award_npc_chronicle_points(uint8_t pid, uint32_t npc_pol, bool conquered)
{
    if (!is_host() || !rivals::valid_player(pid) || npc_pol == 0)
        return;
    std::string key = player_stable_key(pid);
    if (key.empty())
        key = "slot:" + std::to_string((unsigned)pid);
    if (!g_chronicle_npc_awarded.insert({key, npc_pol}).second)
        return;
    rivals::add_chronicle_points(pid, rivals::kPtsNpcFaction,
                                 conquered ? "tribe conquered" : "tribe allied");
}

// GD-12 (BUG-1811): Record timestamp when a player's subjugated NPC count increases for fair tie-breaking.
static void note_subjugation_time(uint8_t pid)
{
    if (!rivals::valid_player(pid))
        return;
    double now = H ? H->time_seconds() : 0.0;
    g_sub_reached_at[pid] = now;
}

// GD-33 (BUG-1811): Track PvP-hit rival villagers and detect whether `att` recently killed a villager of `vic`.
static void note_pvp_target_hit(void* victim, uint8_t att, uint8_t vic, double now)
{
    if (!victim || !rivals::valid_player(att) || !rivals::valid_player(vic) || att == vic)
        return;
    uint32_t ser = game::object_serial(victim);
    for (auto& r : g_recent_pvp_targets) {
        if (r.c == victim && r.serial == ser) {
            r.att = att;
            r.vic = vic;
            r.at = now;
            return;
        }
    }
    if (g_recent_pvp_targets.size() >= 64)
        g_recent_pvp_targets.erase(g_recent_pvp_targets.begin());
    g_recent_pvp_targets.push_back({victim, ser, att, vic, now});
}

static void poll_pvp_kills(double now)
{
    settle_pvp_targets(g_recent_pvp_targets, g_last_pvp_kill_at, now,
                       [](const RecentPvpTarget& hit) {
                           return game::alive(game::LiveRef{hit.c, hit.serial, kCitizenNoun});
                       },
                       [](void* citizen) { return game::is_dead(citizen) || game::health(citizen) <= 0.0f; });
}

static void drop_pending_guest_totems(uint8_t pid);

static void clear_slot_activity(uint8_t pid)
{
    drop_slot_targets(pid, g_away_ops, g_recent_pvp_targets);
    drop_pending_guest_totems(pid);
    g_away_food_budget.clear_player(pid);
    g_guest_gift_decay.clear_player(pid);
    g_drama_parity.clear_player(pid);
    if (g_active_food_raid_pid == pid)
        g_active_food_raid_pid = kNoOwner;
    if (g_active_ufo_pid == pid)
        g_active_ufo_pid = kNoOwner;
    std::erase_if(g_last_prot_alert, [pid](const auto& alert) { return alert.first.first == pid; });
    for (int k = 0; k < rivals::kMaxPlayers; k++) {
        g_last_pvp_kill_at[pid][k] = -1e9;
        g_last_pvp_kill_at[k][pid] = -1e9;
    }
}

void note_guest_gift_decay(uint8_t pid, void* npc_tribe, float duration_sec)
{
    if (!is_host() || !active() || !rivals::valid_player(pid) || pid == 0 || !npc_tribe)
        return;
    uint32_t np = tribe_pol(npc_tribe);
    if (np)
        g_guest_gift_decay.arm(pid, np, duration_sec);
}

void clear_guest_gift_decay(uint8_t pid, void* npc_tribe)
{
    if (!is_host() || !active() || !rivals::valid_player(pid) || pid == 0 || !npc_tribe)
        return;
    uint32_t np = tribe_pol(npc_tribe);
    if (np)
        g_guest_gift_decay.clear_pair(pid, np);
}

static bool has_recent_pvp_kill(uint8_t att, uint8_t vic, double now)
{
    if (!rivals::valid_player(att) || !rivals::valid_player(vic) || att == vic)
        return false;
    poll_pvp_kills(now);
    return (now - g_last_pvp_kill_at[att][vic]) <= 30.0;
}

bool wipe_recovery_active() { return active() && g_wipe_recovery_fix; }

bool is_immune(uint8_t pid)
{
    if (!wipe_recovery_active() || !rivals::valid_player(pid))
        return false;
    double now = H ? H->time_seconds() : 0.0;
    return is_player_immune(g_wipe[pid], now);
}

static std::string fmt_mmss(double secs)
{
    int s = std::max(0, (int)std::ceil(secs));
    char b[24];
    snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}

static void host_broadcast_immunity(uint8_t pid, double now)
{
    if (!is_host() || !active() || !rivals::valid_player(pid))
        return;
    double rem = player_immune_remaining(g_wipe[pid], now);
    int32_t rem_s = rem > 0.0 ? (int32_t)std::ceil(rem) : 0;
    uint32_t flags = g_wipe[pid].wiping ? 1u : 0u;
    net::Writer w;
    write_food_sync(w, {CustomOp::Immunity, pid, rem_s, flags});
    rivals::broadcast_faction(rivals::Stage::Tribe, wire::rivals_faction::SK_STAGE_CUSTOM, w);
}

void note_pvp_aggression(uint8_t sender_pid, uint8_t target_pid)
{
    if (!wipe_recovery_active() || !is_host() || !rivals::valid_player(sender_pid) ||
        !rivals::valid_player(target_pid) || sender_pid == target_pid)
        return;
    double now = H ? H->time_seconds() : 0.0;
    if (!rivals::at_war(sender_pid, target_pid) || is_player_immune(g_wipe[target_pid], now))
        return;
    if (break_immunity_on_attack(g_wipe[sender_pid], now)) {
        g_immune_broken++;
        host_broadcast_immunity(sender_pid, now);
        if (H && M)
            H->log(M, SK_INFO, "tribe_rivals: player %u attacked rival %u: PvP immunity ended early (BUG-1571)",
                   (unsigned)sender_pid, (unsigned)target_pid);
        if (tribe::C.notice && S)
            tribe::C.notice(S->name_of(sender_pid) + i18n::tr(" attacked a rival: PvP shield ended early!"));
    }
}

// BUG-1564: Creature -> Tribe pack pet handoff state (species preserved across Creature -> Tribe world change)
static PackPetPlan g_pack_pets;
static double g_last_pack_snap = 0.0;

static bool tribe_alive(void* t, uint32_t serial)
{
    return t && game::alive(game::LiveRef{t, serial, kTribeNoun});
}

static void* find_tribe_by_pol_or_pos(uint32_t pol, float x, float y, float z)
{
    auto ts = tribe::all_tribes();
    bool has_pos = std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
                   (x != 0.0f || y != 0.0f || z != 0.0f);
    // EXP-01: On guests, locally spawned auto-formed mirror tribes can receive a different local political ID
    // than the host's pol. When a village position is present, match (pol + pos) first, then nearest position
    // within 45 m (positions are invariant across host/guest), falling back to pol-only only when no pos match exists.
    if (has_pos) {
        net::Vec3 want{x, y, z};
        void* best = nullptr;
        float bd = 45.0f;
        for (void* t : ts) {
            float d = net::dist(tribe::tribe_pos(t), want);
            if (pol && tribe_pol(t) == pol && d < 45.0f)
                return t;
            if (d < bd) {
                bd = d;
                best = t;
            }
        }
        if (best)
            return best;
    }
    if (pol) {
        for (void* t : ts)
            if (tribe_pol(t) == pol)
                return t;
    }
    return nullptr;
}

static void* orig_pt_live()
{
    if (g_orig_pt && tribe_alive(g_orig_pt, g_orig_pt_serial))
        return g_orig_pt;
    return nullptr;
}

bool perspective_swapped() { return g_swapped; }
void* orig_player_tribe() { return orig_pt_live(); }

uint8_t owner_of_tribe(void* t)
{
    if (!t || !active())
        return kNoOwner;
    if (is_host()) {
        for (int p = 0; p < rivals::kMaxPlayers; p++) {
            if (g_owned[p].ptr == t && tribe_alive(t, g_owned[p].serial))
                return (uint8_t)p;
        }
        if (t == tribe::player_tribe())
            return 0;
        return kNoOwner;
    }
    if (is_guest()) {
        if (g_swapped && t == g_my_tribe && tribe_alive(g_my_tribe, g_my_tribe_serial))
            return my_id();
        if (g_swapped && t == orig_pt_live())
            return 0;
        net::Vec3 pos = tribe::tribe_pos(t);
        // EXP-01: check invariant village position before local pol (guest mirrors can have shifted local pols).
        for (const auto& e : g_guest_assign) {
            if (net::dist(pos, {e.x, e.y, e.z}) < 25.0f)
                return e.player_id;
        }
        uint32_t tp = tribe_pol(t);
        for (const auto& e : g_guest_assign) {
            if (e.tribe_pol && tp == e.tribe_pol)
                return e.player_id;
        }
    }
    return kNoOwner;
}

void* tribe_of_player(uint8_t pid)
{
    if (!rivals::valid_player(pid) || !active())
        return nullptr;
    if (is_host()) {
        if (g_owned[pid].ptr && tribe_alive(g_owned[pid].ptr, g_owned[pid].serial))
            return g_owned[pid].ptr;
        if (pid == 0)
            return tribe::player_tribe();
        return nullptr;
    }
    if (is_guest()) {
        if (pid == my_id() && g_swapped && tribe_alive(g_my_tribe, g_my_tribe_serial))
            return g_my_tribe;
        for (const auto& e : g_guest_assign) {
            if (e.player_id == pid)
                return find_tribe_by_pol_or_pos(e.tribe_pol, e.x, e.y, e.z);
        }
    }
    return nullptr;
}

bool is_player_owned_tribe(void* t) { return rivals::valid_player(owner_of_tribe(t)); }

static NpcRel local_npc_rel_for_tribe(void* t)
{
    if (!t)
        return NpcRel::Neutral;
    uint32_t np = tribe_pol(t);
    if (is_host())
        return np ? g_npc_rels.get(0, np) : NpcRel::Neutral;
    if (np) {
        for (const auto& e : g_guest_npc_rels)
            if (e.npc_pol == np)
                return e.rel;
    }
    net::Vec3 p = tribe::tribe_pos(t);
    float best_d = 30.0f;
    NpcRel best = NpcRel::Neutral;
    for (const auto& e : g_guest_npc_rels) {
        float d = net::dist(p, {e.x, e.y, e.z});
        if (d < best_d) {
            best_d = d;
            best = e.rel;
        }
    }
    return best;
}

bool is_host_allied_with_npc(void* target_tribe)
{
    if (!is_host() || !active() || !target_tribe || is_player_owned_tribe(target_tribe))
        return false;
    uint32_t np = tribe_pol(target_tribe);
    return np != 0 && g_npc_rels.get(0, np) == NpcRel::Allied;
}

static void host_grant_npc_tools_to_guest(uint8_t pid, void* npc_t)
{
    if (!is_host() || !active() || pid == 0 || !rivals::valid_player(pid) || !npc_t)
        return;
    void* gt = tribe_of_player(pid);
    if (!gt || !skg::readable(gt, 0x19DC))
        return;
    uint32_t already = F<uint32_t>(gt, 0x19D8);
    for (void* tool : tribe::tribe_tools(npc_t)) {
        int kind = tribe::tool_type(tool);
        if (kind < kMinToolKind || kind > kMaxToolKind)
            continue;
        if ((already & (1u << kind)) != 0)
            continue;
        already |= (1u << kind);
        if (a_SetToolPurchased)
            thiscall<void>(a_SetToolPurchased, gt, kind);
        net::Writer w;
        write_draft_apply(w, {pid, DraftApplyKind::ToolUnlock, (uint32_t)kind});
        rivals::send_faction_to(pid, rivals::Stage::Tribe, wire::rivals_faction::SK_DRAFT_APPLY, w);
        if (H && M)
            H->log(M, SK_INFO, "tribe_rivals: unlocked NPC tool kind=%d for guest player %u (P1-23)", kind,
                   (unsigned)pid);
    }
}

static std::unordered_set<void*> g_blocked_npc_missions_logged;

// RTS-03: True on host when `t` is reserved in g_stored_assign for a currently disconnected player.
static bool is_reserved_tribe(void* t)
{
    if (!t || !active() || !is_host() || is_player_owned_tribe(t))
        return false;
    if (t == tribe::player_tribe())
        return false;
    net::Vec3 pos = tribe::tribe_pos(t);
    return is_tribe_reserved_any(tribe_pol(t), pos.x, pos.y, pos.z, g_stored_assign);
}

// EXP-01: True on guest when a host NPC relation entry actually refers to an assigned player tribe
// (checked by host pol, village position, AND resolved local cTribe* pointer).
static bool is_guest_assigned_tribe(uint32_t host_pol, float x, float y, float z)
{
    if (is_assigned_tribe_match(host_pol, x, y, z, g_guest_assign))
        return true;
    void* lt = find_tribe_by_pol_or_pos(host_pol, x, y, z);
    if (!lt)
        return false;
    if (g_swapped && lt == g_my_tribe && tribe_alive(g_my_tribe, g_my_tribe_serial))
        return true;
    if (g_swapped && lt == orig_pt_live())
        return true;
    return is_player_owned_tribe(lt);
}

static uint8_t owner_of_pol(uint32_t pol)
{
    if (!pol || !active())
        return kNoOwner;
    if (is_host()) {
        for (int p = 0; p < rivals::kMaxPlayers; p++)
            if (g_owned[p].ptr && tribe_alive(g_owned[p].ptr, g_owned[p].serial) && g_owned[p].pol == pol)
                return (uint8_t)p;
        if (void* pt = tribe::player_tribe(); pt && tribe_pol(pt) == pol)
            return 0;
    }
    return kNoOwner;
}

// ---- Hooks ----
using MaxPop_t = int(SK_THISCALL*)(void*);
static MaxPop_t o_MaxPop = nullptr;
static int SK_THISCALL h_MaxPop(void* t)
{
    int native = o_MaxPop ? o_MaxPop(t) : 6;
    if (!g_tribe_guest_pop_cap_fix || !t || !active())
        return native;
    bool owned = is_player_owned_tribe(t);
    int cap = override_tribe_max_population(true, true, owned, tribe_hut_tier(t), native);
    if (owned && cap != native)
        g_pop_cap_overrides++;
    return cap;
}

static void sync_hud_pop_cap(void* t)
{
    if (!g_tribe_guest_pop_cap_fix || !t || !a_TribeHudPtr || !skg::readable((void*)a_TribeHudPtr, 4))
        return;
    void* hud = *(void**)a_TribeHudPtr;
    if (hud && skg::readable(hud, 0x14)) {
        int cap = tribe_pop_cap(tribe_hut_tier(t));
        if (F<int>(hud, 0x10) != cap)
            F<int>(hud, 0x10) = cap;
    }
}

// Pass 2 #346 #2 / BUG-2155: Defer hut upgrade visuals and Guest totem pole mutations outside D3D9 Present() via run_outside_frame.
#endif // !TRIBE_RIVALS_TEST_ONLY
#if !defined(TRIBE_RIVALS_TEST_ONLY) || defined(TRIBE_RIVALS_TOTEM_TEST_ONLY)
struct PendingGuestTotem {
    uint8_t pid = kNoOwner;
    std::string owner_key;
    uint32_t world_id = 0;
    uint32_t stage_epoch = 0;
    uint32_t npc_pol = 0;
    game::LiveRef npc;
    game::LiveRef guest_tribe;
    bool conquered = false;
};
static std::vector<PendingGuestTotem> g_pending_guest_totems;
static bool g_guest_totems_queued = false;
#endif // !TRIBE_RIVALS_TEST_ONLY || TRIBE_RIVALS_TOTEM_TEST_ONLY
#ifndef TRIBE_RIVALS_TEST_ONLY
static std::vector<game::LiveRef> g_pending_hut_visuals;
static bool g_hut_visuals_queued = false;
LIFECYCLE_STATE(
    "tribe_rivals.deferred_visuals", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_pending_hut_visuals.clear();
        g_hut_visuals_queued = false;
        g_pending_guest_totems.clear();
        g_guest_totems_queued = false;
    },
    []() -> size_t { return g_pending_hut_visuals.size() + g_pending_guest_totems.size(); });

static void flush_hut_upgrade_visuals_task(void*)
{
    g_hut_visuals_queued = false;
    if (game::mode_id() != modes::kTribe || world::save_busy()) {
        g_pending_hut_visuals.clear();
        return;
    }
    auto refs = std::move(g_pending_hut_visuals);
    g_pending_hut_visuals.clear();
    for (const auto& ref : refs) {
        if (game::alive(ref))
            tribe::apply_tribe_hut_upgrade_visuals(ref.p);
    }
}

static void queue_hut_upgrade_visuals(void* t)
{
    if (!t || !H || game::mode_id() != modes::kTribe)
        return;
    uint32_t ser = game::object_serial(t);
    for (const auto& ref : g_pending_hut_visuals) {
        if (ref.p == t && ref.serial == ser)
            return;
    }
    if (g_pending_hut_visuals.size() < 16)
        g_pending_hut_visuals.push_back(game::LiveRef{t, ser, kTribeNoun});
    if (!g_hut_visuals_queued) {
        g_hut_visuals_queued = true;
        H->run_outside_frame(flush_hut_upgrade_visuals_task, nullptr);
    }
}

static void sync_tribe_hut_tier(void* t, uint8_t pid, int subjugated, bool update_hud, bool allow_downgrade = false)
{
    if (!g_tribe_guest_pop_cap_fix || !t || !skg::readable(t, 0x3C))
        return;
    uint32_t cur = tribe_hut_tier(t);
    uint32_t want = normalize_tribe_hut_tier(cur, subjugated, allow_downgrade);
    bool need_visuals = (want != cur);
    if (!need_visuals && want > 0u && skg::readable((const uint8_t*)t + 0x368, 4)) {
        if (void* hut = F<void*>(t, 0x368); hut && game::listed(hut, kHutNoun) && vtable_ok((const uint8_t*)hut + 0x120, 0x5C)) {
            float max_hp = vcall<float>((uint8_t*)hut + 0x120, 0x58 / 4);
            if (std::isfinite(max_hp) && max_hp < 500.0f)
                need_visuals = true;
        }
    }
    if (want != cur) {
        F<uint32_t>(t, 0x38) = want;
        if (want > cur)
            g_hut_upgrades++;
        if (H && M)
            H->log(M, SK_INFO,
                   "tribe_rivals: synced player %u tribe %p hut tier %u -> %u (pop cap %d, subjugated=%d, BUG-1620/EXP-02)",
                   (unsigned)pid, t, cur, want, tribe_pop_cap(want), subjugated);
    }
    // Pass 2 #302 P1 #28 + #346 #2: Defer ChooseNewHutModel + UpgradeFirepit outside Present() via run_outside_frame.
    if (need_visuals)
        queue_hut_upgrade_visuals(t);
    if (update_hud) {
        sync_hud_pop_cap(t);
        if (want > 0u)
            tribe::sync_outfitter_flags_for_tier(want);
    }
}

static bool read_totem_segment_budget(void* gt, size_t& cur_pieces, size_t& slot_cap)
{
    cur_pieces = 0;
    slot_cap = kMaxGuestTotemSegments;
    if (!gt || !skg::readable((const uint8_t*)gt + 0x19D0, 4))
        return false;
    void* totem = F<void*>(gt, 0x19D0);
    if (!totem || !skg::readable(totem, 0x140))
        return true; // pole not yet created; ensure_tribe_totem_pole creates an empty 5-slot pole
    const uintptr_t p_beg = F<uintptr_t>(totem, 0x11C);
    const uintptr_t p_end = F<uintptr_t>(totem, 0x120);
    const uintptr_t s_beg = F<uintptr_t>(totem, 0x108);
    const uintptr_t s_end = F<uintptr_t>(totem, 0x10C);
    if (p_end >= p_beg && ((p_end - p_beg) % 4u) == 0u)
        cur_pieces = (size_t)(p_end - p_beg) / 4u;
    if (s_end >= s_beg && ((s_end - s_beg) % 4u) == 0u) {
        const size_t raw_slots = (size_t)(s_end - s_beg) / 4u;
        if (raw_slots > 0 && raw_slots < 64)
            slot_cap = std::min(raw_slots, kMaxGuestTotemSegments);
    }
    return true;
}

static void host_add_guest_totem_segment(uint8_t pid, void* npc_t, bool conquered)
{
    if (!is_host() || !active() || !rivals::valid_player(pid) || pid == 0 || !npc_t || !a_TotemAddSeg_riv)
        return;
    void* gt = tribe_of_player(pid);
    if (!gt || !tribe::ensure_tribe_totem_pole(gt) || !skg::readable((const uint8_t*)gt + 0x19D0, 4))
        return;
    size_t cur_pieces = 0, slot_cap = kMaxGuestTotemSegments;
    if (!read_totem_segment_budget(gt, cur_pieces, slot_cap) ||
        cur_pieces >= std::min(slot_cap, kMaxGuestTotemSegments))
        return;
    void* totem = F<void*>(gt, 0x19D0);
    if (!totem || !skg::readable(totem, 0x140))
        return;
    float rgb[3] = {1.0f, 1.0f, 1.0f};
    if (a_ColorLookup_riv && skg::readable((const uint8_t*)npc_t + 0x234, 4)) {
        uint32_t color_idx = F<uint32_t>(npc_t, 0x234);
        const float* c = skg::cdecl_call<const float*>(a_ColorLookup_riv, color_idx);
        if (c && skg::readable(c, 12) && std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2])) {
            rgb[0] = std::clamp(c[0], 0.0f, 1.0f);
            rgb[1] = std::clamp(c[1], 0.0f, 1.0f);
            rgb[2] = std::clamp(c[2], 0.0f, 1.0f);
        }
    }
    thiscall<void>(a_TotemAddSeg_riv, totem, conquered ? 0 : 1, (const void*)rgb);
}

#endif // !TRIBE_RIVALS_TEST_ONLY
#if !defined(TRIBE_RIVALS_TEST_ONLY) || defined(TRIBE_RIVALS_TOTEM_TEST_ONLY)

static void drop_pending_guest_totems(uint8_t pid)
{
    std::erase_if(g_pending_guest_totems, [pid](const PendingGuestTotem& item) { return item.pid == pid; });
}

static void flush_guest_totems_task(void*)
{
    g_guest_totems_queued = false;
    const auto act = decide_guest_totem_flush(is_host(), active(), game::mode_id() == modes::kTribe,
                                              world::save_busy(), world::cinematic_playing());
    if (act == TotemFlushAction::ClearAndAbort) {
        g_pending_guest_totems.clear();
        return;
    }
    if (act == TotemFlushAction::DeferKeep)
        return; // BUG-2155: preserve pending segments across temporary save/cinematic; tick() retries on a safe frame.
    auto items = std::move(g_pending_guest_totems);
    g_pending_guest_totems.clear();
    const uint32_t cur_world = modes::current_world() ? modes::current_world() : g_rivals_world;
    const uint32_t cur_epoch = game::stage_epoch(modes::kTribe);
    for (const auto& item : items) {
        void* gt = tribe_of_player(item.pid);
        const bool tribe_matches = gt != nullptr && gt == item.guest_tribe.p && game::alive(item.guest_tribe);
        const std::string cur_key = (rivals::valid_player(item.pid) && !g_slot_key[item.pid].empty())
                                        ? g_slot_key[item.pid]
                                        : player_stable_key(item.pid);
        const bool npc_alive = game::alive(item.npc);
        const uint32_t cur_npc_pol = npc_alive ? tribe_pol(item.npc.p) : 0u;
        const bool npc_taken =
            npc_alive && (is_player_owned_tribe(item.npc.p) || is_reserved_tribe(item.npc.p));
        size_t cur_pieces = kMaxGuestTotemSegments;
        size_t slot_cap = kMaxGuestTotemSegments;
        if (tribe_matches && !read_totem_segment_budget(gt, cur_pieces, slot_cap))
            cur_pieces = kMaxGuestTotemSegments;
        const auto check = validate_pending_guest_totem(item.pid, item.owner_key, cur_key, tribe_matches,
                                                        item.world_id, cur_world, item.stage_epoch, cur_epoch,
                                                        npc_alive, item.npc_pol, cur_npc_pol, npc_taken,
                                                        cur_pieces, slot_cap);
        if (check.valid)
            host_add_guest_totem_segment(item.pid, item.npc.p, item.conquered);
    }
}

static void schedule_guest_totems_flush_if_ready()
{
    if (g_pending_guest_totems.empty() || g_guest_totems_queued || !H)
        return;
    const auto act = decide_guest_totem_flush(is_host(), active(), game::mode_id() == modes::kTribe,
                                              world::save_busy(), world::cinematic_playing());
    if (act == TotemFlushAction::ClearAndAbort) {
        g_pending_guest_totems.clear();
        return;
    }
    if (act != TotemFlushAction::Drain)
        return;
    g_guest_totems_queued = true;
    H->run_outside_frame(flush_guest_totems_task, nullptr);
}

static void queue_guest_totem_segment(uint8_t pid, void* npc_t, bool conquered)
{
    if (!is_host() || !active() || !H || !rivals::valid_player(pid) || pid == 0 || !npc_t)
        return;
    if (is_player_owned_tribe(npc_t) || is_reserved_tribe(npc_t))
        return;
    void* gt = tribe_of_player(pid);
    const uint32_t npc_pol = tribe_pol(npc_t);
    if (!gt || !npc_pol)
        return;
    const uint32_t npc_ser = game::object_serial(npc_t);
    const uint32_t gt_ser = game::object_serial(gt);
    const std::string owner_key = !g_slot_key[pid].empty() ? g_slot_key[pid] : player_stable_key(pid);
    const uint32_t world_id = modes::current_world() ? modes::current_world() : g_rivals_world;
    const uint32_t stage_epoch = game::stage_epoch(modes::kTribe);
    for (const auto& item : g_pending_guest_totems) {
        if (item.pid == pid && item.conquered == conquered &&
            ((item.owner_key == owner_key && item.npc_pol == npc_pol) ||
             (item.npc.p == npc_t && item.npc.serial == npc_ser)))
            return;
    }
    if (g_pending_guest_totems.size() < kMaxPendingGuestTotems) {
        g_pending_guest_totems.push_back({pid, owner_key, world_id, stage_epoch, npc_pol,
                                          game::LiveRef{npc_t, npc_ser, kTribeNoun},
                                          game::LiveRef{gt, gt_ser, kTribeNoun}, conquered});
    }
    schedule_guest_totems_flush_if_ready();
}

#endif // !TRIBE_RIVALS_TEST_ONLY || TRIBE_RIVALS_TOTEM_TEST_ONLY
#ifndef TRIBE_RIVALS_TEST_ONLY

static int32_t tool_repair_deduction(void* tool)
{
    if (!tool || !a_ToolGetRefundMoney)
        return 0;
    int raw = thiscall<int>(a_ToolGetRefundMoney, tool);
    return raw > 0 ? (int32_t)raw : 0;
}

using PlannerUpdate_t = void(SK_THISCALL*)(void*, uint32_t, uint32_t);
static PlannerUpdate_t o_PlannerUpdate = nullptr;
static void SK_THISCALL h_PlannerUpdate(void* planner, uint32_t dt_lo, uint32_t dt_hi)
{
    if (active() && planner && skg::readable(planner, 0x78)) {
        void* t = F<void*>(planner, 0x74);
        if (t && (is_player_owned_tribe(t) || is_reserved_tribe(t))) {
            g_planner_skipped++;
            return; // R2 / RTS-03: disable NPC planner AI for player-owned and reserved offline tribes
        }
    }
    o_PlannerUpdate(planner, dt_lo, dt_hi);
}

using TakeDamage_t = int(SK_THISCALL*)(void*, float, uint32_t, int, const void*, void*);
static TakeDamage_t o_HutTD = nullptr;
static TakeDamage_t o_ToolTD = nullptr;

static uint8_t attacker_owner_of(void* att_comb, uint32_t att_pol)
{
    // BUG-1719 & BUG-1776 (TRIBE-03): Handle direct cGameData* (citizen/animal/trap from h_CitizenTD) as well as
    // cCombatant* (from h_HutTD/h_ToolTD), and fall back to att_pol so Traps/Fire Bombs/projectiles/Beastmaster resolve owner.
    if (att_comb) {
        void* obj = nullptr;
        if (tribe::is_citizen(att_comb)) {
            obj = att_comb;
        } else if (game::listed(att_comb, 0)) {
            obj = att_comb;
        } else if (vtable_ok(att_comb, 0x10)) {
            obj = vcall<void*>(att_comb, 0x0C / 4);
        }
        if (obj && tribe::is_citizen(obj) && skg::readable((const uint8_t*)obj + 0x1014, 4)) {
            void* at = F<void*>(obj, 0x1014);
            uint8_t o = owner_of_tribe(at);
            if (rivals::valid_player(o))
                return o;
        }
        if (obj && game::listed(obj, 0) && skg::readable((const uint8_t*)obj + 0x30, 4)) {
            uint32_t opol = F<uint32_t>(obj, 0x30);
            if (opol && opol != 0xFFFFFFFFu) {
                uint8_t o = owner_of_pol(opol);
                if (rivals::valid_player(o))
                    return o;
            }
        }
    }
    if (att_pol && att_pol != 0xFFFFFFFFu) {
        uint8_t o = owner_of_pol(att_pol);
        if (rivals::valid_player(o))
            return o;
    }
    return kNoOwner;
}

static void host_try_war_food_raid(uint8_t att, uint8_t vic, int32_t want_amount);
static int host_count_live_citizens_near_hut(uint8_t att, uint8_t vic, float max_dist = kWarFoodRaidRange);

// GD-57 (BUG-1811): Check if an NPC tribe is protected by another player (`ally != att_pid`); if so, send a
// throttled alert to every protecting ally and return true so rival damage is reduced by 50%.
static bool check_protected_npc_attack(void* npc_tribe, uint8_t att_pid, bool send_alert = true)
{
    if (!npc_tribe || !is_host() || !active() || !rivals::valid_player(att_pid))
        return false;
    if (is_player_owned_tribe(npc_tribe) || is_reserved_tribe(npc_tribe))
        return false;
    uint32_t np = tribe_pol(npc_tribe);
    if (!np)
        return false;
    bool protected_by_other = false;
    double now = H ? H->time_seconds() : 0.0;
    for (int ally = 0; ally < rivals::kMaxPlayers; ally++) {
        if ((uint8_t)ally == att_pid)
            continue;
        if (!rivals::is_npc_protected((uint8_t)ally, np))
            continue;
        protected_by_other = true;
        if (send_alert) {
            auto key = std::make_pair((uint8_t)ally, np);
            double last = g_last_prot_alert.count(key) ? g_last_prot_alert[key] : -1e9;
            if (should_alert_protected_npc_attack(now, last)) {
                g_last_prot_alert[key] = now;
                host_send_local_hint((uint8_t)ally, 3);
            }
        }
    }
    return protected_by_other;
}

bool is_protected_npc_hit(void* npc_tribe, void* attacker, uint32_t attacker_pol)
{
    if (!active() || !is_host() || !npc_tribe)
        return false;
    uint8_t ao = attacker_owner_of(attacker, attacker_pol);
    return check_protected_npc_attack(npc_tribe, ao, false);
}

// BUG-2076: Scale Tribe Together Main Hut and Tool Shack damage via all.party_difficulty (both Player -> NPC
// and NPC -> Player, preserving GD-34 1.25x Epic attacker cap).
static float scale_together_tribe_structure_damage(void* vt, void* att, uint32_t pol, float dmg)
{
    if (!vt || !(dmg > 0.0f) || !std::isfinite(dmg) || !is_host() || active() || game::mode_id() != modes::kTribe)
        return dmg;
    void* pt = tribe::player_tribe();
    if (!pt)
        return dmg;
    void* obj = nullptr;
    if (att) {
        if (tribe::is_citizen(att) || game::listed(att, 0))
            obj = att;
        else if (vtable_ok(att, 0x10))
            obj = vcall<void*>(att, 0x0C / 4);
    }
    bool att_is_player = false;
    if (obj && tribe::is_citizen(obj) && skg::readable((const uint8_t*)obj + 0x1014, 4)) {
        att_is_player = (F<void*>(obj, 0x1014) == pt);
    } else if (pol && pol != 0xFFFFFFFFu && pol == tribe_pol(pt)) {
        att_is_player = true;
    }
    bool vic_is_player = (vt == pt);
    party::Side vs = vic_is_player ? party::Side::Player : party::Side::Npc;
    party::Side as = att_is_player ? party::Side::Player
                                   : ((att || (pol && pol != 0xFFFFFFFFu)) ? party::Side::Npc : party::Side::Other);
    float raw_dmg = dmg;
    dmg = party::hit(dmg, vs, as);
    bool epic_att = !att_is_player && obj && (obj == tribe::g_epic || tribe::is_epic_animal(obj));
    dmg = tribe_logic::cap_epic_party_damage(raw_dmg, dmg, epic_att && vs == party::Side::Player && as == party::Side::Npc);
    return dmg;
}

static int SK_THISCALL h_HutTD(void* comb, float dmg, uint32_t pol, int type, const void* pos, void* att)
{
    if (tribe_logic::should_bypass_hut_damage_scaling(tribe::is_felling_hut()))
        return o_HutTD(comb, dmg, pol, type, pos, att);
    if (!active() && is_host() && game::mode_id() == modes::kTribe && comb && skg::readable(comb, 0x114)) {
        dmg = scale_together_tribe_structure_damage(F<void*>(comb, 0x110), att, pol, dmg);
    }
    if (active() && is_host() && comb && skg::readable(comb, 0x114)) {
        void* vt = F<void*>(comb, 0x110); // hut+0x230 = mpTribe
        uint8_t vo = owner_of_tribe(vt);
        if (vo == kNoOwner && is_reserved_tribe(vt)) {
            g_pvp_blocked++;
            return 0; // RTS-03: protect disconnected player's reserved main hut
        }
        uint8_t ao = attacker_owner_of(att, pol);
        // GD-57 (BUG-1811): Protected NPC tribe hut takes 50% reduced rival damage and alerts protecting ally.
        if (vo == kNoOwner && rivals::valid_player(ao) && check_protected_npc_attack(vt, ao, true))
            dmg = scale_protected_npc_damage(dmg, true);
        bool war = rivals::valid_player(ao) && rivals::valid_player(vo) && rivals::at_war(ao, vo);
        bool vic_imm = is_immune(vo);
        auto dec = decide_damage(true, ao, vo, war, true, vic_imm, is_immune(ao));
        if (dec == DamageDecision::Block) {
            g_pvp_blocked++;
            if (war && vic_imm)
                g_immune_blocked++;
            return 0;
        }
        if (dec == DamageDecision::ClampMainHut) {
            double now = H ? H->time_seconds() : 0.0;
            if (war && rivals::valid_player(ao) && rivals::valid_player(vo)) {
                note_pvp_hit_on(g_wipe[vo], now); // GD-10: record rival PvP damage on victim tribe
            }
            float cur_hp = F<float>(comb, 0x38);
            float max_hp = vcall<float>(comb, 0x58 / 4);
            if (!std::isfinite(max_hp) || max_hp <= 0.0f)
                max_hp = std::max(cur_hp, 100.0f);
            float clamped = clamp_main_hut_damage(dmg, cur_hp, max_hp);
            if (clamped < dmg - 1e-4f)
                g_hut_clamped++;
            if (war && rivals::valid_player(ao) && rivals::valid_player(vo)) {
                // GD-33 (BUG-1811): 20s cooldown + require >= 2 nearby attackers or recent villager kill.
                int nearby = host_count_live_citizens_near_hut(ao, vo, kWarFoodRaidRange);
                bool recent_kill = has_recent_pvp_kill(ao, vo, now);
                if (can_trigger_war_food_raid(now, g_last_raid_at[ao], nearby, recent_kill)) {
                    g_last_raid_at[ao] = now;
                    host_try_war_food_raid(ao, vo, 5);
                }
            }
            if (clamped <= 0.0f) {
                if (g_tribe_polish_fix && war && rivals::valid_player(ao) && rivals::valid_player(vo)) { // BUG-1644: guests too
                    if (now - g_last_hut_floor_notice[ao] >= 30.0) {
                        g_last_hut_floor_notice[ao] = now;
                        host_send_local_hint(ao, 2);
                    }
                }
                return 0;
            }
            dmg = clamped;
        }
    }
    return o_HutTD(comb, dmg, pol, type, pos, att);
}

static int SK_THISCALL h_ToolTD(void* comb, float dmg, uint32_t pol, int type, const void* pos, void* att)
{
    if (!active() && is_host() && game::mode_id() == modes::kTribe && comb && skg::readable(comb, 0xE0)) {
        dmg = scale_together_tribe_structure_damage(F<void*>(comb, 0xD8), att, pol, dmg);
    }
    if (active() && is_host() && comb && skg::readable(comb, 0xE0)) {
        void* vt = F<void*>(comb, 0xD8); // tool+0x1F8 = mpTribe
        uint8_t vo = owner_of_tribe(vt);
        if (vo == kNoOwner && is_reserved_tribe(vt)) {
            g_pvp_blocked++;
            return 0; // RTS-03: protect disconnected player's reserved tool huts
        }
        uint8_t ao = attacker_owner_of(att, pol);
        // GD-57 (BUG-1811): Protected NPC tribe tool shacks take 50% reduced rival damage and alert protecting ally.
        if (vo == kNoOwner && rivals::valid_player(ao) && check_protected_npc_attack(vt, ao, true))
            dmg = scale_protected_npc_damage(dmg, true);
        bool war = rivals::valid_player(ao) && rivals::valid_player(vo) && rivals::at_war(ao, vo);
        bool vic_imm = is_immune(vo);
        auto dec = decide_damage(true, ao, vo, war, false, vic_imm, is_immune(ao));
        if (dec == DamageDecision::Block) {
            g_pvp_blocked++;
            if (war && vic_imm)
                g_immune_blocked++;
            return 0;
        }
        if (dec == DamageDecision::AllowPvp) {
            note_pvp_hit_on(g_wipe[vo], H ? H->time_seconds() : 0.0); // GD-10
            g_tool_pvp_hits++;
        }
    }
    return o_ToolTD(comb, dmg, pol, type, pos, att);
}

// BUG-1571 & BUG-1585: Block native TRG_PRE_PopDestroyed Game Over (0x05C80207) and player-only TRG_PRE_HutDestroyed
// Game Over (0x058BADDD) in TribeGame_GoalListener (0x00CD81F0) while Tribe Rivals is active.
// 0x058BADDD carries data+0x08 = victim cTribe* and data+0x18 = attacker cTribe*, and runs cTribe_SetConquered(victim, true)
// for every conquered NPC village before checking victim->IsPlayerOwned(); pass NPC villages through so destroying an NPC
// hut conquers it, awards totem progress, spawns subsequent waves, and advances Tribe stage!
static uint8_t g_conquer_hint_owner = kNoOwner;
struct ScopedConquerHint { // BUG-1719: RAII + lend-ledger guard for g_conquer_hint_owner across o_TribeGoalListener
    uint8_t prev = kNoOwner;
    size_t mark = 0;
    bool active = false;
    ScopedConquerHint(uint8_t next, bool enable)
    {
        if (!enable)
            return;
        prev = g_conquer_hint_owner;
        mark = game::swap_open(game::swap_undo_u8, &g_conquer_hint_owner, (uintptr_t)prev,
                               "tribe_rivals.conquer_hint");
        g_conquer_hint_owner = next;
        active = true;
    }
    ~ScopedConquerHint()
    {
        if (!active)
            return;
        g_conquer_hint_owner = prev;
        game::swap_close(mark);
    }
    ScopedConquerHint(const ScopedConquerHint&) = delete;
    ScopedConquerHint& operator=(const ScopedConquerHint&) = delete;
};
using GoalListener_t = bool(SK_THISCALL*)(void*, uint32_t, void*);
static GoalListener_t o_TribeGoalListener = nullptr;
static bool SK_THISCALL h_TribeGoalListener(void* self, uint32_t msg_id, void* data)
{
    // Pass 2 #278 P1 #4: Handle Swarm consequence messages 0x0628304E (Flying Fish scatter) and
    // 0x060B5320 (Fire Bombs detonation): suppress on Guests and attribute to the active caster tribe on Host.
    if (msg_id == 0x0628304Eu || msg_id == 0x060B5320u) {
        if (is_guest() && tribe::active() && !tribe::local_play())
            return false;
        if (is_host() && tribe::active()) {
            int ab_type = (msg_id == 0x0628304Eu) ? tribe_logic::kConsAbilityFlyingFish
                                                  : tribe_logic::kConsAbilityFireBombs;
            void* chief = nullptr;
            void* caster = tribe::active_consequence_caster(ab_type, &chief);
            if (active() && caster && caster != tribe::player_tribe()) {
                tribe::ScopedTribePtr pt_guard(tribe::g_spoof_get_player_tribe, caster, true, "tribe_rivals.cons_msg_pt");
                tribe::ScopedTribePtr own_guard(tribe::g_spoof_player_tribe, caster, true, "tribe_rivals.cons_msg_own");
                bool swap_chief = (chief != nullptr && skg::readable(caster, 0x120) && F<void*>(caster, 0x11C) != chief);
                tribe::ScopedTribeLeader chief_guard(caster, chief, swap_chief, "tribe_rivals.cons_msg_rivals_chief", true);
                return o_TribeGoalListener(self, msg_id, data);
            }
            if (!active() && caster && chief && caster == tribe::player_tribe() && skg::readable(caster, 0x120) &&
                F<void*>(caster, 0x11C) != chief) {
                tribe::ScopedTribeLeader chief_guard(caster, chief, true, "tribe_rivals.cons_msg_chief", true);
                return o_TribeGoalListener(self, msg_id, data);
            }
        }
    }
    // BUG-1661 / BUG-1716: Suppress Guest-side duplicate Flying Fish bundle spawns from Swarm effect 0x3F370771;
    // on Host extract the effect transform position so note_host_flying_fish_drop only matches the nearest cast.
    if (msg_id == kMsgFlyingFishDrop) {
        if (is_guest() && tribe::active() && !tribe::local_play())
            return false;
        if (is_host() && tribe::active()) {
            net::Vec3 drop_pos{};
            void* fx = (data && skg::readable(data, 0x14)) ? F<void*>(data, 0x10) : nullptr;
            if (fx && vtable_ok(fx, 0x24)) {
                uint8_t xform[0x40] = {};
                vcall<void>(fx, 0x20 / 4, (void*)xform);
                float px = 0.f, py = 0.f, pz = 0.f;
                memcpy(&px, xform + 4, 4);
                memcpy(&py, xform + 8, 4);
                memcpy(&pz, xform + 12, 4);
                if (std::isfinite(px) && std::isfinite(py) && std::isfinite(pz))
                    drop_pos = {px, py, pz};
            }
            tribe::note_host_flying_fish_drop(drop_pos);
        }
    }
    if (wipe_recovery_active() && (msg_id == kMsgPopDestroyed || msg_id == kMsgHutDestroyed)) {
        void* victim = (msg_id == kMsgHutDestroyed && data && skg::readable(data, 0x0C)) ? F<void*>(data, 0x08) : nullptr;
        bool victim_is_player =
            victim && (victim == tribe::player_tribe() || is_player_owned_tribe(victim) || is_reserved_tribe(victim));
        if (should_block_tribe_goal_msg(true, msg_id, victim_is_player, g_npc_hut_conquest_fix)) {
            g_pop_gameover_blocked++;
            if (H && M)
                H->log(M, SK_INFO, "tribe_rivals: blocked native Tribe Game Over msg 0x%08X victim=%p (#%u, BUG-1571/BUG-1585)",
                       msg_id, victim, g_pop_gameover_blocked);
            return false;
        }
        // NPC hut destruction: preserve exact attacker tribe owner for h_SetConquered attribution
        uint8_t hint_owner = kNoOwner;
        if (msg_id == kMsgHutDestroyed && data && skg::readable(data, 0x1C)) {
            void* att_tribe = F<void*>(data, 0x18);
            uint8_t ao = owner_of_tribe(att_tribe);
            if (rivals::valid_player(ao))
                hint_owner = ao;
        }
        ScopedConquerHint hint_guard(hint_owner, hint_owner != kNoOwner);
        return o_TribeGoalListener(self, msg_id, data);
    }
    return o_TribeGoalListener(self, msg_id, data);
}

static void* tribe_of_bundle(void* gd)
{
    if (!gd || !skg::readable((uint8_t*)gd + 0x128, 4))
        return nullptr;
    void* cont = F<void*>(gd, 0x128);
    for (void* t : tribe::all_tribes()) {
        if (!t || !skg::readable((uint8_t*)t + 0x20C, 0x10))
            continue;
        if (cont && cont == (uint8_t*)t + 0x20C)
            return t;
        void** b = F<void**>(t, 0x210);
        void** e = F<void**>(t, 0x214);
        if (b && e > b && (e - b) <= 64 && skg::readable(b, (size_t)(e - b) * sizeof(void*))) {
            for (void** it = b; it < e; ++it)
                if (*it == gd)
                    return t;
        }
    }
    return nullptr;
}

static void* resolve_tribe_from_obj(void* obj)
{
    if (!obj || !skg::readable(obj, 4))
        return nullptr;
    void* gd = obj;
    if (!game::listed(gd, 0)) {
        if (!vtable_ok(obj, 0x10)) // BUG-1673
            return nullptr;
        gd = vcall<void*>(obj, 0xC / 4, (uint32_t)0x17F243Bu);
    }
    if (!gd || !game::listed(gd, 0))
        return nullptr;
    uint32_t noun = game::noun_id(gd);
    if (noun == kTribeNoun)
        return gd;
    if (noun == kCitizenNoun && skg::readable(gd, 0x1018))
        return F<void*>(gd, 0x1014);
    if (noun == kHutNoun && skg::readable(gd, 0x234))
        return F<void*>(gd, 0x230);
    if (noun == kToolNoun && skg::readable(gd, 0x1FC))
        return F<void*>(gd, 0x1F8);
    if (noun == kFoodMatNoun) {
        for (void* t : tribe::all_tribes())
            if (t && skg::readable(t, 0x264) && F<void*>(t, 0x260) == gd)
                return t;
    }
    if (noun == kGameBundleNoun)
        return tribe_of_bundle(gd);
    return nullptr;
}

// BUG-1580: Block player-owned rival tribes from entering vanilla NPC Tribe-to-Tribe missions,
// completing ally/conquer missions, adding totem pole pieces, or advancing the 5-tribe progress bar.
using MissionSetTarget_t = void(SK_THISCALL*)(void*, void*);
static MissionSetTarget_t o_MissionSetTarget = nullptr;
static void SK_THISCALL h_MissionSetTarget(void* mgr, void* obj)
{
    if (g_tribe_082_fix && active() && obj) {
        void* t = resolve_tribe_from_obj(obj);
        if (t && should_block_rival_mission(true, owner_of_tribe(t))) {
            g_rival_mission_blocked++;
            return;
        }
    }
    o_MissionSetTarget(mgr, obj);
}

using MissionComplete_t = bool(SK_THISCALL*)(void*);
static MissionComplete_t o_MissionComplete = nullptr;
static bool SK_THISCALL h_MissionComplete(void* mission)
{
    if (g_tribe_082_fix && active() && mission && skg::readable(mission, 0x84)) {
        void* t = F<void*>(mission, 0x80);
        if (t) {
            uint8_t own = owner_of_tribe(t);
            NpcRel rel = rivals::valid_player(own) ? NpcRel::Neutral : local_npc_rel_for_tribe(t);
            if (should_block_npc_mission_completion(true, own, rel)) {
                g_rival_mission_blocked++;
                if (H && M && g_blocked_npc_missions_logged.insert(t).second)
                    H->log(M, SK_INFO,
                           "tribe_rivals: blocked NPC mission completion for tribe %p (owner=%u rel=%s, BUG-1580/P1-23)",
                           t, (unsigned)own, npc_rel_name(rel));
                return false;
            }
        }
    }
    return o_MissionComplete(mission);
}

using StageAddGoal_t = void(SK_THISCALL*)(void*, int, void*);
static StageAddGoal_t o_StageAddGoal = nullptr;
static void SK_THISCALL h_StageAddGoal(void* self, int kind, void* tribe)
{
    if (g_tribe_082_fix && active() && tribe) {
        uint8_t own = owner_of_tribe(tribe);
        NpcRel rel = rivals::valid_player(own) ? NpcRel::Neutral : local_npc_rel_for_tribe(tribe);
        if (should_block_npc_mission_completion(true, own, rel)) {
            g_rival_mission_blocked++;
            if (H && M && g_blocked_npc_missions_logged.insert(tribe).second)
                H->log(M, SK_INFO,
                       "tribe_rivals: blocked totem/goal progress (kind=%d) for tribe %p (owner=%u rel=%s, BUG-1580/P1-23)",
                       kind, tribe, (unsigned)own, npc_rel_name(rel));
            return;
        }
    }
    if (!active() && tribe::active() && tribe && tribe::goal_progress_already_credited(self, tribe)) {
        if (H && M)
            H->log(M, SK_INFO,
                   "tribe: skipped duplicate TribeStage_AddGoalProgress (kind=%d) for already-credited tribe %p (BUG-2030)",
                   kind, tribe);
        return;
    }
    o_StageAddGoal(self, kind, tribe);
}

// BUG-1580 & BUG-1586: Relay guest Tribe tool-hut sells to host so worldobj sync does not recreate the sold hut and food refunds cleanly.
// spatial is a cSpatialObject* whose Cast(typeId) lives at vtable +0xB8 (verified in CommunityEditor_Sell 0x00D09D70),
// NOT +0x0C (which corrupted/freed the cTribeTool and crashed Guest in CommunityEditor_Drop / GetToolByType).
using CommunityEditorSell_t = void(SK_THISCALL*)(void*, void*);
static CommunityEditorSell_t o_CommunityEditorSell = nullptr;
static void SK_THISCALL h_CommunityEditorSell(void* editor, void* spatial)
{
    pause_guard::ScopedPlannerOp op;
    if (is_guest() && vtable_ok(spatial, g_tribe_sell_cast_fix ? 0xBC : 0x10)) { // BUG-1673
        if (g_tribe_082_fix && active()) {
            void* gd = g_tribe_sell_cast_fix
                           ? vcall<void*>(spatial, kSpatialCastVtableSlot, kTribeToolTypeId)
                           : vcall<void*>(spatial, 0xC / 4, (uint32_t)0x17F243Bu);
            if (gd && game::listed(gd, kToolNoun) && skg::readable(gd, 0x1FC)) {
                void* tt = F<void*>(gd, 0x1F8);
                int kind = tribe::tool_type(gd);
                if (tt == tribe_of_player(my_id()) && kind >= kMinToolKind && kind <= kMaxToolKind) {
                    net::Writer w;
                    write_food_sync(w, {CustomOp::SellTool, my_id(), kind, 0});
                    rivals::send_faction_to(0, rivals::Stage::Tribe, wire::rivals_faction::SK_STAGE_CUSTOM, w);
                    if (tribe::local_play())
                        g_guest_away_food.offset += tool_sell_refund(kind, tool_repair_deduction(gd)); // avoid double-counting refund in FoodDelta
                    g_tools_sold++;
                    if (H && M)
                        H->log(M, SK_INFO, "tribe_rivals: guest requested sell of tool hut kind=%d (BUG-1580/BUG-1586)", kind);
                }
            }
        } else if (!active() && tribe::active()) {
            // BUG-1642 / BUG-1778 (TRIBE-13): Also relay tool shack sells in Tribe Together (including during Host
            // editor visits / local_play(), where Host holds kCmdSellTool in g_held and drains on return) so Host
            // removes the shack instead of respawning it and duping food.
            void* gd = vcall<void*>(spatial, kSpatialCastVtableSlot, kTribeToolTypeId);
            if (gd && game::listed(gd, kToolNoun) && skg::readable(gd, 0x1FC)) {
                void* tt = F<void*>(gd, 0x1F8);
                int kind = tribe::tool_type(gd);
                if (tt == tribe::player_tribe() && kind >= kMinToolKind && kind <= kMaxToolKind)
                    tribe::guest_relay_together_sell(kind);
            }
        }
    }
    o_CommunityEditorSell(editor, spatial);
}

static void host_sync_npc_rels_to_guests();

using SetConquered_t = void(SK_THISCALL*)(void*, bool);
static SetConquered_t o_SetConquered = nullptr;
static void SK_THISCALL h_SetConquered(void* t, bool conquered)
{
    if (conquered && active()) {
        uint8_t o = owner_of_tribe(t);
        if (!can_conquer_tribe(true, o) || (o == kNoOwner && is_reserved_tribe(t))) {
            g_conquer_blocked++;
            if (H && M)
                H->log(M, SK_INFO, "tribe_rivals: blocked conquest of player/reserved main village %p (owner=%u, R7)",
                       t, (unsigned)o);
            return;
        }
        if (is_host() && o == kNoOwner && t) {
            uint32_t np = tribe_pol(t);
            // Attribute conquest to exact 0x058BADDD attacker tribe owner (BUG-1585), falling back to closest player member
            uint8_t best_p = rivals::valid_player(g_conquer_hint_owner) ? g_conquer_hint_owner : 0;
            if (!rivals::valid_player(g_conquer_hint_owner)) {
                net::Vec3 vp = tribe::tribe_pos(t);
                float best_d = 1e9f;
                for (int p = 0; p < rivals::kMaxPlayers; p++) {
                    void* pt = tribe_of_player((uint8_t)p);
                    if (!pt)
                        continue;
                    for (void* m : tribe::members(pt)) {
                        float d = net::dist(game::position(m), vp);
                        if (d < best_d) {
                            best_d = d;
                            best_p = (uint8_t)p;
                        }
                    }
                }
            }
            if (np) {
                bool already = g_npc_rels.get(best_p, np) == NpcRel::Conquered;
                g_npc_rels.mark_conquered(best_p, np);
                g_guest_gift_decay.clear_npc(np);
                g_known_living_npcs.erase(np);
                // GD-10 (BUG-1811): Conquering an NPC tribe while PvP-shielded breaks the shield early.
                if (wipe_recovery_active() && rivals::valid_player(best_p)) {
                    double now = H ? H->time_seconds() : 0.0;
                    if (break_immunity_on_attack(g_wipe[best_p], now)) {
                        g_immune_broken++;
                        host_broadcast_immunity(best_p, now);
                        if (tribe::C.notice && S)
                            tribe::C.notice(S->name_of(best_p) +
                                            i18n::tr(" conquered a tribe: PvP shield ended early!"));
                    }
                }
                if (!already) {
                    note_subjugation_time(best_p);
                    maybe_award_npc_chronicle_points(best_p, np, true); // GD-43
                    if (best_p != 0) {
                        history::record_tribe_outcome(best_p, false);
                        host_grant_npc_tools_to_guest(best_p, t); // P1-23
                        queue_guest_totem_segment(best_p, t, true); // Pass 2 #302 P1 #22 + #346 #2
                    }
                }
                if (g_tribe_alliance_sync_fix)
                    host_sync_npc_rels_to_guests();
            }
        }
    }
    o_SetConquered(t, conquered);
}

// P1-29: Hook cRelationshipManager::NormalizePair (decomp OrderPair 0x00d009a0 -> EP1 0x00D00B60, rebased via
// H->rebase) on Host in Tribe Rivals so (guestPol, npcPol) canonicalizes to (npcPol, guestPol) across all 8
// cRelationshipManager map accessors instead of splitting into two separate relationship entries.
static constexpr uintptr_t kEP1_RelNormalizePair = 0x00D00B60u;
using RelNormalizePair_t = void(SK_CDECL*)(uint32_t*, uint32_t*);
static RelNormalizePair_t o_RelNormalizePair = nullptr;
static void SK_CDECL h_RelNormalizePair(uint32_t* a, uint32_t* b)
{
    if (a && b && active() && is_host() && game::mode_id() == modes::kTribe) {
        uint32_t pa = *a;
        uint32_t pb = *b;
        RelPairNorm act = normalize_tribe_rel_pair(true, true, pa, pb, owner_of_pol(pa), owner_of_pol(pb));
        if (act == RelPairNorm::Swap) {
            *a = pb;
            *b = pa;
            return;
        }
        if (act == RelPairNorm::Keep)
            return;
    }
    o_RelNormalizePair(a, b);
}

// Pass 2 #320 P1 #4: Shared with civ_rivals's single hook on CalculateRelationshipAbsolute (EP1 0x00D05A60)
// so cTribe::mInitialRelationship (+0x2C4) checked at EP1 0x00D05BF5 against GetPlayerTribe() applies
// symmetrically to Rival Guest-vs-NPC pairs without colliding on MinHook creation.
bool try_rel_calc_abs(uintptr_t orig_fn, void* mgr, uint32_t polA, uint32_t polB, int flag, float& out)
{
    if (!orig_fn || g_in_rel_calc_abs || !active() || !is_host() || game::mode_id() != modes::kTribe)
        return false;
    uint8_t spoof_pid = initial_rel_spoof_guest(true, true, owner_of_pol(polA), owner_of_pol(polB));
    if (spoof_pid == kNoOwner)
        return false;
    void* gt = tribe_of_player(spoof_pid);
    if (!gt)
        return false;
    callguard::Hold hold(g_in_rel_calc_abs);
    tribe::ScopedTribePtr pt_guard(tribe::g_spoof_get_player_tribe, gt, true, "tribe_rivals.init_rel");
    out = thiscall<float>(orig_fn, mgr, polA, polB, flag);
    return true;
}

// Pass 2 #302 P1 #29 + #346 #5: Hook BT_ChieftainKO_Start (EP1 0x00DB1A30) so Tribe Rivals Guest chieftains use
// Host's 90s respawn timer ([0x01581228]) instead of NPC's 120-180s timer, without resetting mid-KO reloads.
using BTChieftainKOStart_t = bool(SK_CDECL*)(void*, uint32_t, uint32_t, uint32_t, uint32_t, void*);
static BTChieftainKOStart_t o_BTChieftainKOStart = nullptr;
static bool SK_CDECL h_BTChieftainKOStart(void* c, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, void* mem)
{
    void* ct = nullptr;
    float pre_ko = 0.0f;
    bool is_rivals_guest = false;
    if (is_host() && active() && c && tribe::is_citizen(c) && skg::readable((const uint8_t*)c + 0x1014, 4)) {
        ct = F<void*>(c, 0x1014);
        if (ct && ct != tribe::player_tribe() && is_player_owned_tribe(ct)) {
            is_rivals_guest = true;
            if (skg::readable((const uint8_t*)ct + 0x2C8, 4))
                pre_ko = F<float>(ct, 0x2C8);
        }
    }
    bool r = o_BTChieftainKOStart(c, a1, a2, a3, a4, mem);
    if (is_rivals_guest && ct && skg::readable((uint8_t*)ct + 0x2C8, 4)) {
        float sec = (a_ChiefRespawnSec_riv && skg::readable((const void*)a_ChiefRespawnSec_riv, 4))
                        ? *(const float*)a_ChiefRespawnSec_riv
                        : 90.0f;
        if (!std::isfinite(sec) || sec < 5.0f || sec > 600.0f)
            sec = 90.0f;
        float post_ko = F<float>(ct, 0x2C8);
        if (should_override_guest_ko_timer(pre_ko, post_ko, sec)) {
            if (mem && skg::readable((uint8_t*)mem + 0x14, 4))
                F<float>(mem, 0x14) = sec;
            F<float>(ct, 0x2C8) = sec;
        }
    }
    return r;
}

// Pass 2 #320 P1 #5 + Rare Drama Parity + #346 #1/#3: Fair multi-player targeting across Host + all live Rival Guests
// for cTribeFoodRaidEvent (0x00D4EDD0/0x00D4F050/0x00D4F210), cUFOAbductionEvent (0x00D4F8A0 / 0x00DC26B0), and
// Tribal vignettes (0x00DB60C0 / 0x00DB6530).
static int live_tribe_members(void* t);

static float* food_raid_timer_slot(void* ev)
{
    if (!ev || !a_FloatMapAt_riv || !skg::readable((const uint8_t*)ev + 0x44, 0x18))
        return nullptr;
    int key = 0;
    float* p = thiscall<float*>(a_FloatMapAt_riv, (uint8_t*)ev + 0x44, &key);
    return (p && skg::readable(p, 4)) ? p : nullptr;
}

static uint8_t drama_live_player_mask()
{
    uint8_t mask = 0;
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        void* t = tribe_of_player((uint8_t)p);
        if (t && tribe_has_live_hut(t) && live_tribe_members(t) > 0)
            mask |= (uint8_t)(1u << p);
    }
    return mask;
}

// Match retail EP1 cTribeFoodRaidEvent::ShouldActivate (0x00D4F09A..0x00D4F129): adult (kAgeOff == 1),
// non-busy (+0xB5E == 0), alive citizen strictly inside tribe->GetRadius() (vt +0x60).
static bool drama_has_defender_home(void* t)
{
    if (!t)
        return false;
    net::Vec3 center = tribe::tribe_pos(t);
    float radius = vtable_ok(t, 0x64) ? vcall<float>(t, 0x60 / 4) : 60.0f;
    if (!std::isfinite(radius) || radius <= 0.0f)
        radius = 60.0f;
    for (void* m : tribe::members(t)) {
        if (!m || citizen_knocked_out(m))
            continue;
        if (!skg::readable((const uint8_t*)m + tribe::kAgeOff, 1) || F<uint8_t>(m, tribe::kAgeOff) != 1u)
            continue;
        if (!skg::readable((const uint8_t*)m + 0xB5E, 1) || F<uint8_t>(m, 0xB5E) != 0u)
            continue;
        if (net::dist(game::position(m), center) < radius)
            return true;
    }
    return false;
}

static uint8_t drama_nearest_live_player(const net::Vec3& pos, uint8_t live_mask)
{
    uint8_t best = kNoOwner;
    float best_d = 1e9f;
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        if ((live_mask & (1u << p)) == 0u)
            continue;
        void* t = tribe_of_player((uint8_t)p);
        if (!t)
            continue;
        float d = net::dist(tribe::tribe_pos(t), pos);
        if (d < best_d) {
            best_d = d;
            best = (uint8_t)p;
        }
    }
    return best;
}

using FoodRaidTickInact_t = void(SK_THISCALL*)(void*, float);
static FoodRaidTickInact_t o_FoodRaidTickInact = nullptr;
static void SK_THISCALL h_FoodRaidTickInact(void* ev, float dt)
{
    if (!is_host() || !active()) {
        o_FoodRaidTickInact(ev, dt);
        return;
    }
    uint8_t food_live_mask = 0;
    uint8_t defended_mask = 0;
    void* any_with_food = nullptr;
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        void* t = tribe_of_player((uint8_t)p);
        bool live = t && tribe_has_live_hut(t) && live_tribe_members(t) > 0;
        bool has_food = live && tribe_food(t) > 0;
        bool defended = live && drama_has_defender_home(t);
        g_drama_parity.tick_food_raid_player((uint8_t)p, has_food, defended, dt);
        if (has_food) {
            food_live_mask |= (uint8_t)(1u << p);
            if (!any_with_food)
                any_with_food = t;
        }
        if (defended)
            defended_mask |= (uint8_t)(1u << p);
    }
    if (float* slot = food_raid_timer_slot(ev)) {
        *slot = g_drama_parity.max_unattended_food_raid_sec(food_live_mask, defended_mask);
        return;
    }
    uint8_t cand = g_drama_parity.select_food_raid_candidate(food_live_mask, defended_mask);
    void* spoof = (cand != kNoOwner) ? tribe_of_player(cand) : any_with_food;
    if (spoof && spoof != tribe::player_tribe()) {
        tribe::ScopedTribePtr pt_guard(tribe::g_spoof_get_player_tribe, spoof, true, "tribe_rivals.foodraid_tick");
        o_FoodRaidTickInact(ev, dt);
        return;
    }
    o_FoodRaidTickInact(ev, dt);
}

using FoodRaidShouldAct_t = bool(SK_THISCALL*)(void*);
static FoodRaidShouldAct_t o_FoodRaidShouldAct = nullptr;
static bool SK_THISCALL h_FoodRaidShouldAct(void* ev)
{
    if (!is_host() || !active())
        return o_FoodRaidShouldAct(ev);
    uint8_t food_live_mask = 0;
    uint8_t defended_mask = 0;
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        void* t = tribe_of_player((uint8_t)p);
        if (!t || !tribe_has_live_hut(t) || live_tribe_members(t) <= 0)
            continue;
        if (tribe_food(t) > 0)
            food_live_mask |= (uint8_t)(1u << p);
        if (drama_has_defender_home(t))
            defended_mask |= (uint8_t)(1u << p);
    }
    auto eval_order = g_drama_parity.build_food_raid_eval_order(food_live_mask, defended_mask);
    if (eval_order.empty()) {
        g_active_food_raid_pid = kNoOwner;
        return false;
    }
    float* slot = food_raid_timer_slot(ev);
    float saved_slot = slot ? *slot : 0.0f;
    for (uint8_t pid : eval_order) {
        void* t = tribe_of_player(pid);
        if (!t)
            continue;
        if (slot)
            *slot = g_drama_parity.food_raid_away_sec[pid];
        bool ok = false;
        {
            tribe::ScopedTribePtr pt_guard(tribe::g_spoof_get_player_tribe, t, t != tribe::player_tribe(),
                                           "tribe_rivals.foodraid_should");
            ok = o_FoodRaidShouldAct(ev);
        }
        if (ok) {
            if (slot)
                *slot = g_drama_parity.food_raid_away_sec[pid];
            g_active_food_raid_pid = pid;
            return true;
        }
        if (slot && *slot <= 0.0f)
            g_drama_parity.food_raid_away_sec[pid] = 0.0f;
    }
    if (slot)
        *slot = saved_slot;
    g_active_food_raid_pid = kNoOwner;
    return false;
}

using FoodRaidTrigger_t = void(SK_THISCALL*)(void*);
static FoodRaidTrigger_t o_FoodRaidTrigger = nullptr;
static void SK_THISCALL h_FoodRaidTrigger(void* ev)
{
    if (!is_host() || !active()) {
        o_FoodRaidTrigger(ev);
        return;
    }
    uint8_t pid = g_active_food_raid_pid;
    void* target = rivals::valid_player(pid) ? tribe_of_player(pid) : nullptr;
    if (!target) {
        uint8_t live_mask = drama_live_player_mask();
        pid = g_drama_parity.select_food_raid_candidate(live_mask, 0u);
        target = rivals::valid_player(pid) ? tribe_of_player(pid) : nullptr;
    }
    if (target) {
        bool spoof = (target != tribe::player_tribe());
        tribe::ScopedTribePtr pt_guard(tribe::g_spoof_get_player_tribe, target, spoof, "tribe_rivals.foodraid_trig_pt");
        tribe::ScopedTribePtr own_guard(tribe::g_spoof_player_tribe, target, spoof, "tribe_rivals.foodraid_trig_own");
        o_FoodRaidTrigger(ev);
        g_drama_parity.note_food_raid_triggered(pid);
        g_active_food_raid_pid = kNoOwner;
        return;
    }
    o_FoodRaidTrigger(ev);
}

using UfoTrigger_t = void(SK_THISCALL*)(void*);
static UfoTrigger_t o_UfoTrigger = nullptr;
static void SK_THISCALL h_UfoTrigger(void* ev)
{
    if (!is_host() || !active()) {
        o_UfoTrigger(ev);
        return;
    }
    uint8_t pid = g_drama_parity.next_ufo_target(drama_live_player_mask());
    void* target = rivals::valid_player(pid) ? tribe_of_player(pid) : nullptr;
    g_active_ufo_pid = target ? pid : kNoOwner;
    tribe::ScopedTribePtr pt_guard(tribe::g_spoof_get_player_tribe, target,
                                   target != nullptr && target != tribe::player_tribe(), "tribe_rivals.ufo_trig");
    o_UfoTrigger(ev);
}

using UfoFollowTick_t = bool(SK_CDECL*)(void*, void*, void*, int, int, void*, int, float);
static UfoFollowTick_t o_UfoFollowTick = nullptr;
static bool SK_CDECL h_UfoFollowTick(void* c, void* a1, void* a2, int a3, int a4, void* a5, int a6, float dt)
{
    if (!is_host() || !active())
        return o_UfoFollowTick(c, a1, a2, a3, a4, a5, a6, dt);
    void* target = rivals::valid_player(g_active_ufo_pid) ? tribe_of_player(g_active_ufo_pid) : nullptr;
    if (!target && c) {
        uint8_t near_p = drama_nearest_live_player(game::position(c), drama_live_player_mask());
        target = rivals::valid_player(near_p) ? tribe_of_player(near_p) : nullptr;
    }
    // Pass 2 #346 #3: Scope g_spoof_all_players_owned so UFO_FOLLOW_AVATAR_Tick (0x00DC2B49) protects ALL
    // live Rival Guests' citizens from abduction symmetrically with Host's citizens.
    tribe::ScopedTribeInt all_own(tribe::g_spoof_all_players_owned, 1, true, "tribe_rivals.ufo_all_own");
    tribe::ScopedTribePtr pt_guard(tribe::g_spoof_get_player_tribe, target,
                                   target != nullptr && target != tribe::player_tribe(), "tribe_rivals.ufo_follow");
    return o_UfoFollowTick(c, a1, a2, a3, a4, a5, a6, dt);
}

using TribeVignetteGlobal_t = float(SK_CDECL*)(void*, void*, void*, void*, void*, void*);
static TribeVignetteGlobal_t o_TribeVignetteGlobal = nullptr;
static float SK_CDECL h_TribeVignetteGlobal(void* c, void* a1, void* a2, void* a3, void* a4, void* a5)
{
    void* spoof = nullptr;
    if (is_host() && active() && c && tribe::is_citizen(c) && skg::readable((const uint8_t*)c + 0x1014, 4)) {
        void* ct = F<void*>(c, 0x1014);
        uint8_t c_own = owner_of_tribe(ct);
        uint8_t live_mask = drama_live_player_mask();
        uint8_t near_p = drama_nearest_live_player(game::position(c), live_mask);
        uint8_t pid = g_drama_parity.select_vignette_spoof_owner(c_own, near_p, live_mask);
        if (rivals::valid_player(pid) && pid != 0)
            spoof = tribe_of_player(pid);
    }
    tribe::ScopedTribePtr pt_guard(tribe::g_spoof_get_player_tribe, spoof, spoof != nullptr,
                                   "tribe_rivals.vig_global");
    return o_TribeVignetteGlobal(c, a1, a2, a3, a4, a5);
}

using TribeVignetteSpot_t = float(SK_CDECL*)(void*, void*, void*, uint32_t, void*, void*);
static TribeVignetteSpot_t o_TribeVignetteSpot = nullptr;
static float SK_CDECL h_TribeVignetteSpot(void* c, void* a1, void* a2, uint32_t a3, void* a4, void* a5)
{
    void* spoof = nullptr;
    if (is_host() && active() && c && tribe::is_citizen(c) && skg::readable((const uint8_t*)c + 0x1014, 4)) {
        void* ct = F<void*>(c, 0x1014);
        uint8_t c_own = owner_of_tribe(ct);
        uint8_t live_mask = drama_live_player_mask();
        uint8_t near_p = drama_nearest_live_player(game::position(c), live_mask);
        uint8_t pid = g_drama_parity.select_vignette_spoof_owner(c_own, near_p, live_mask);
        if (rivals::valid_player(pid) && pid != 0)
            spoof = tribe_of_player(pid);
    }
    tribe::ScopedTribePtr pt_guard(tribe::g_spoof_get_player_tribe, spoof, spoof != nullptr, "tribe_rivals.vig_spot");
    return o_TribeVignetteSpot(c, a1, a2, a3, a4, a5);
}

using ApplyRel_t = float(SK_THISCALL*)(void*, uint32_t, uint32_t, uint32_t, float);
static ApplyRel_t o_ApplyRel = nullptr;
static bool g_in_internal_rel = false;
CALL_GUARD("tribe_rivals.internal_rel", g_in_internal_rel);

// Pass 2 #278 P1 #5 + #311 Guardrail B: Tick isolated Guest gift/Fireworks decay timers on Host, matching
// cNpcTribeController::OnTick (EP1 0x00CC6E2A..0x00CC6F14) with 0x0530CF06 against the casting Guest only.
static void host_tick_guest_gift_decay(double now)
{
    double dt = (g_last_gift_decay_tick > 0.0 && now > g_last_gift_decay_tick)
                    ? std::min(1.0, now - g_last_gift_decay_tick)
                    : 0.0;
    g_last_gift_decay_tick = now;
    if (dt <= 0.0 || world::time_paused() || g_guest_gift_decay.entries.empty() || !o_ApplyRel || !H)
        return;
    uintptr_t a_en = H->rebase(0x01581374u);
    if (a_en && skg::readable((const void*)a_en, 1) && *(const uint8_t*)a_en == 0)
        return;
    auto expired = g_guest_gift_decay.tick((float)dt);
    if (expired.empty())
        return;
    void* mgr = rel_mgr();
    if (!mgr)
        return;
    auto read_f = [&](uintptr_t ep1, float def) {
        uintptr_t a = H->rebase(ep1);
        if (a && skg::readable((const void*)a, 4)) {
            float v = *(const float*)a;
            if (std::isfinite(v))
                return v;
        }
        return def;
    };
    const float floor_l1 = read_f(0x0158135Cu, -10.0f);
    const float floor_l2 = read_f(0x01581360u, 0.0f);
    const float floor_l3 = read_f(0x01581364u, 25.0f);
    const float rearm_sec = read_f(0x01581378u, 120.0f);
    for (const auto& [pid, np] : expired) {
        void* gt = tribe_of_player(pid);
        void* npc_t = find_tribe_by_pol_or_pos(np, 0, 0, 0);
        if (!gt || !npc_t || is_player_owned_tribe(npc_t) || is_reserved_tribe(npc_t) || tribe_conquered(npc_t))
            continue;
        uint32_t gpol = tribe_pol(gt);
        if (!gpol)
            continue;
        float rel_abs = rel_value_abs(mgr, np, gpol);
        int lvl = rel_level_of(mgr, rel_abs);
        if (lvl == 4)
            continue; // Pass 2 #346 #4: retail OnTick stops immediately on Allied (0x00CC6E08)
        int init_lvl = skg::readable((const uint8_t*)npc_t + 0x2C4, 4) ? rel_level_of(mgr, F<float>(npc_t, 0x2C4)) : 2;
        auto step = evaluate_guest_gift_decay_step(lvl, rel_abs, floor_l1, floor_l2, floor_l3);
        if (step.apply_decay)
            (void)o_ApplyRel(mgr, np, gpol, 0x0530CF06u, step.delta);
        float after_abs = rel_value_abs(mgr, np, gpol);
        int after_lvl = rel_level_of(mgr, after_abs);
        if (should_rearm_guest_gift_decay(after_lvl, init_lvl) && rearm_sec > 0.0f)
            g_guest_gift_decay.arm(pid, np, rearm_sec);
    }
}

static void apply_rel_internal(void* mgr, uint32_t polA, uint32_t polB, NpcRel want)
{
    if (!mgr || !polA || !polB || !o_ApplyRel)
        return;
    float t0, t1, t2, t3;
    rel_thresholds(mgr, t0, t1, t2, t3);
    float target = rel_target_float(want, t0, t1, t2, t3);
    float cur_abs = rel_value_abs(mgr, polA, polB);
    float cur = rel_value(mgr, polA, polB);
    float base = std::isfinite(cur_abs) ? cur_abs : cur;
    float delta = target - base;
    if (!std::isfinite(delta) || std::fabs(delta) < 0.05f)
        return;
    callguard::Hold hold(g_in_internal_rel);
    (void)o_ApplyRel(mgr, polA, polB, kRelEventSocial, delta);
}

static void host_send_food(uint8_t pid, bool force = false);

static float SK_THISCALL h_ApplyRel(void* mgr, uint32_t polA, uint32_t polB, uint32_t eventId, float scale)
{
    float res = o_ApplyRel(mgr, polA, polB, eventId, scale);
    if (!g_in_internal_rel && active() && is_host()) {
        // BUG-1644 / BUG-1717: Host or Guest food-mat RaidFood (0x0530CF02) against a rival player must break PvP shield
        // and enforce kRaidFoodFloor while conserving food (deducting the restored deficit from the raider's stolen bundle
        // or tribe food so raiding below the floor cannot conjure free food out of thin air).
        if (is_tribe_raid_food_event(eventId)) {
            uint8_t actor = owner_of_pol(polB);
            uint8_t target_owner = owner_of_pol(polA);
            if (rivals::valid_player(actor) && rivals::valid_player(target_owner) && actor != target_owner) {
                note_pvp_aggression(actor, target_owner);
                note_pvp_hit_on(g_wipe[target_owner], H ? H->time_seconds() : 0.0); // GD-10
                if (g_wipe_recovery_fix) {
                    if (void* vt = tribe_of_player(target_owner); vt) {
                        int32_t vf = tribe_food(vt);
                        if (a_AddFood && vf >= 0 && vf < kRaidFoodFloor) {
                            void* at = tribe_of_player(actor);
                            void* best_bundle = nullptr;
                            if (at) {
                                net::Vec3 vpos = tribe::tribe_pos(vt);
                                float best_d = 35.0f;
                                for (void* m : tribe::members(at)) {
                                    if (!m || game::is_dead(m) || !skg::readable((const uint8_t*)m + 0x38, 8))
                                        continue;
                                    float d = net::dist(game::position(m), vpos);
                                    if (d >= best_d)
                                        continue;
                                    void** bb = F<void**>(m, 0x38);
                                    void** be = F<void**>(m, 0x3C);
                                    if (!bb || !be || be <= bb || (be - bb) > 16 ||
                                        !skg::readable(bb, (size_t)(be - bb) * sizeof(void*)))
                                        continue;
                                    for (void** it = bb; it < be; ++it) {
                                        void* b = *it;
                                        if (b && skg::readable((const uint8_t*)b + 0x134, 4)) {
                                            float amt = F<float>(b, 0x134);
                                            if (std::isfinite(amt) && amt >= 1.0f) {
                                                best_d = d;
                                                best_bundle = b;
                                            }
                                        }
                                    }
                                }
                            }
                            int32_t raider_food = at ? tribe_food(at) : 0;
                            // BUG-1897: Only whole units still available at debit time can fund a refund.
                            float held = best_bundle && skg::readable((const uint8_t*)best_bundle + 0x134, 4)
                                             ? F<float>(best_bundle, 0x134)
                                             : 0.f;
                            int32_t units = std::isfinite(held) && held >= 1.f
                                                ? (int32_t)std::min(held, (float)kRaidFoodFloor)
                                                : 0;
                            auto cons = conserve_raid_floor_food(vf, units, raider_food);
                            if (cons.bundle_deduct > 0)
                                F<float>(best_bundle, 0x134) = held - (float)cons.bundle_deduct;
                            if (cons.raider_tribe_deduct > 0 && at) {
                                tribe_add_food(at, -cons.raider_tribe_deduct);
                                if (actor != 0)
                                    host_send_food(actor, true);
                            }
                            if (cons.victim_restore > 0) {
                                tribe_set_food(vt, vf + cons.victim_restore);
                                if (target_owner != 0)
                                    host_send_food(target_owner, true);
                            }
                        }
                    }
                }
            }
        }
        if (scale > 0.0f && is_tribe_gift_or_social_event(eventId)) {
            uint8_t actor = owner_of_pol(polB);
            uint8_t target_owner = owner_of_pol(polA);
            if (rivals::valid_player(actor) && target_owner == kNoOwner && polA != 0) {
                void* npc_t = find_tribe_by_pol_or_pos(polA, 0, 0, 0);
                bool npc_conq = (npc_t && tribe_conquered(npc_t)) || g_npc_rels.is_conquered_by_any(polA);
                if (!npc_conq) {
                    NpcRel prev = g_npc_rels.get(actor, polA);
                    int32_t raw_gain = (eventId == kRelEventSocial) ? kInfluenceMusicGain : kInfluenceGiftGain;
                    double now = H ? H->time_seconds() : 0.0;
                    std::string pkey = player_stable_key(actor);
                    if (pkey.empty())
                        pkey = "slot:" + std::to_string((unsigned)actor);
                    // GD-32 (BUG-1811): Grant social/gift Influence ONLY when prev != Allied, with 60s CD & 30 max per NPC.
                    int32_t gain = g_npc_inf_limiter.try_grant(pkey, polA, prev, raw_gain, now);
                    if (gain > 0) {
                        rivals::grant_influence(actor, gain, eventId == kRelEventSocial ? "tribe music" : "tribe gift");
                        g_inf_earned++;
                    }
                    int lvl = rel_level_of(mgr, rel_value(mgr, polA, polB));
                    NpcRel next = rel_from_game_level(lvl, false);
                    g_npc_rels.set(actor, polA, next);
                    if (prev != NpcRel::Allied && next == NpcRel::Allied) {
                        note_subjugation_time(actor);
                        maybe_award_npc_chronicle_points(actor, polA, false); // GD-43
                        if (actor != 0) {
                            history::record_tribe_outcome(actor, true);
                            host_grant_npc_tools_to_guest(actor, npc_t); // P1-23
                            queue_guest_totem_segment(actor, npc_t, false); // Pass 2 #302 P1 #22 + #346 #2
                        }
                    }
                    if (g_tribe_alliance_sync_fix && next != prev)
                        host_sync_npc_rels_to_guests();
                }
            } else if (g_tribe_alliance_sync_fix && rivals::valid_player(actor) && rivals::valid_player(target_owner) &&
                       actor != target_owner && !rivals::allied(actor, target_owner)) { // BUG-1644: guests too
                double now = H ? H->time_seconds() : 0.0;
                if (now - g_last_pvp_social_hint[actor] >= 8.0) {
                    g_last_pvp_social_hint[actor] = now;
                    host_send_local_hint(actor, 1);
                }
            }
        } else {
            // BUG-1776 (TRIBE-06): Track negative (and other) NPC relationship transitions in h_ApplyRel so Smooth Over
            // stays enabled and periodic SK_NPC_RELS sync does not revert Hostile/Annoyed NPC icons back to Neutral.
            uint8_t pA = owner_of_pol(polA);
            uint8_t pB = owner_of_pol(polB);
            uint8_t actor = kNoOwner;
            uint32_t npc_pol = 0;
            if (rivals::valid_player(pB) && pA == kNoOwner && polA != 0) {
                actor = pB;
                npc_pol = polA;
            } else if (rivals::valid_player(pA) && pB == kNoOwner && polB != 0) {
                actor = pA;
                npc_pol = polB;
            }
            if (rivals::valid_player(actor) && npc_pol != 0 && g_owned[actor].pol != 0) {
                void* npc_t = find_tribe_by_pol_or_pos(npc_pol, 0, 0, 0);
                if (npc_t && !is_player_owned_tribe(npc_t) && !is_reserved_tribe(npc_t) && !tribe_conquered(npc_t) &&
                    !g_npc_rels.is_conquered_by_any(npc_pol)) {
                    int lvl = rel_level_of(mgr, rel_value(mgr, npc_pol, g_owned[actor].pol));
                    NpcRel prev = g_npc_rels.get(actor, npc_pol);
                    NpcRel next = rel_from_game_level(lvl, false);
                    if (should_sync_npc_rel_level(prev, next, false, true)) {
                        g_npc_rels.set(actor, npc_pol, next);
                        if (prev != NpcRel::Allied && next == NpcRel::Allied) {
                            note_subjugation_time(actor);
                            maybe_award_npc_chronicle_points(actor, npc_pol, false); // GD-43
                            if (actor != 0) {
                                history::record_tribe_outcome(actor, true);
                                host_grant_npc_tools_to_guest(actor, npc_t); // P1-23
                                queue_guest_totem_segment(actor, npc_t, false); // Pass 2 #302 P1 #22 + #346 #2
                            }
                        }
                        if (g_tribe_alliance_sync_fix)
                            host_sync_npc_rels_to_guests();
                    }
                }
            }
        }
    }
    if (!g_in_internal_rel)
        civ_rivals::on_rel_apply(polA, polB, eventId, scale);
    return res;
}

// ---- War PvP citizen filter & choose action override ----
bool filter_citizen_damage(void* victim, void* attacker, uint32_t attacker_pol)
{
    if (!active() || !is_host() || !victim)
        return true;
    void* vt = skg::readable((const uint8_t*)victim + 0x1014, 4) ? F<void*>(victim, 0x1014) : nullptr;
    uint8_t vo = owner_of_tribe(vt);
    uint8_t ao = attacker_owner_of(attacker, attacker_pol);
    // GD-57 (BUG-1811): Alert ally when a rival attacks their protected NPC tribe's villagers (50% dmg scaling in tribe.cpp).
    if (vo == kNoOwner && vt && !is_reserved_tribe(vt) && rivals::valid_player(ao))
        (void)check_protected_npc_attack(vt, ao, true);
    bool war = rivals::valid_player(ao) && rivals::valid_player(vo) && rivals::at_war(ao, vo);
    bool vic_imm = is_immune(vo);
    auto dec = decide_damage(true, ao, vo, war, false, vic_imm, is_immune(ao));
    if (dec == DamageDecision::Block) {
        g_pvp_blocked++;
        if (war && vic_imm)
            g_immune_blocked++;
        return false;
    }
    if (dec == DamageDecision::AllowPvp) {
        double now = H ? H->time_seconds() : 0.0;
        note_pvp_hit_on(g_wipe[vo], now);          // GD-10: rival PvP damage on defender villager
        note_pvp_target_hit(victim, ao, vo, now);  // GD-33: track villager kill for war food raid
        g_pvp_hits++;
    }
    return true;
}

int override_choose_action(void* target_obj, int vanilla_action)
{
    if (!active() || !vtable_ok(target_obj, 0x10)) // BUG-1673
        return 0;
    void* gd = vcall<void*>(target_obj, 0xC / 4, (uint32_t)0x17F243Bu);
    if (!gd || !game::listed(gd, 0))
        return 0;
    uint32_t noun = game::noun_id(gd);
    uint8_t me = my_id();
    // BUG-1580 / P1-1: On Guest in Tribe Rivals, if vanilla ChooseInputActionID returned 0 on a wild animal or an
    // unconquered NPC tribe hut/tool/citizen while guest has own living selected members, allow hunt/attack/raid cleanly.
    // Verified: cCreatureCitizen size is 0x1038; IsSelected lives at +0x12C (spatial +0xC0 + 0x6C, tribe::kSelectedOff).
    auto local_has_selected = [&]() -> bool {
        void* mt = tribe_of_player(me);
        if (!mt)
            return false;
        for (void* m : tribe::members(mt))
            if (m && !game::is_dead(m) && !citizen_knocked_out(m) &&
                skg::readable((uint8_t*)m + 0x12C, 1) && F<uint8_t>(m, 0x12C))
                return true;
        return false;
    };
    auto guest_has_selected = [&]() -> bool { return is_guest() && local_has_selected(); };
    auto tribe_ui_mode = [&]() -> int {
        void* tui = a_TribeUiGet ? skg::cdecl_call<void*>(a_TribeUiGet) : nullptr;
        return (tui && skg::readable((uint8_t*)tui + 0x390, 4)) ? F<int>(tui, 0x390) : 1;
    };
    if (g_tribe_082_fix && is_guest() && vanilla_action == 0 && noun == 0x18EB45Eu && !game::is_dead(gd)) {
        void* mt = tribe_of_player(me);
        if (mt && !tribe::is_domesticated_animal(gd, mt) && guest_has_selected()) {
            // Verified ChooseInputActionID (0x00CCFA6C..0x00CCFABA): attack mode -> 0x0B (Hunt), social -> 0x29 (Tame)
            // BUG-1776 (TRIBE-17): Never show Tame (0x29) cursor on Epic animals.
            int mode = tribe_ui_mode();
            if (mode == 0)
                return !tribe::is_epic_animal(gd) ? 0x29 : 0;
            return 0x0B;
        }
        return 0;
    }
    void* target_tribe = nullptr;
    if (noun == kCitizenNoun)
        target_tribe = F<void*>(gd, 0x1014);
    else if (noun == kHutNoun)
        target_tribe = F<void*>(gd, 0x230);
    else if (noun == kToolNoun)
        target_tribe = F<void*>(gd, 0x1F8);
    else if (g_tribe_polish_fix && noun == kFoodMatNoun) {
        for (void* t : tribe::all_tribes()) {
            if (t && skg::readable(t, 0x264) && F<void*>(t, 0x260) == gd) {
                target_tribe = t;
                break;
            }
        }
    } else if (g_tribe_polish_fix && noun == kGameBundleNoun) {
        target_tribe = tribe_of_bundle(gd);
    }
    if (!target_tribe)
        return 0;
    uint8_t to = owner_of_tribe(target_tribe);
    if (!rivals::valid_player(to)) {
        if (g_tribe_082_fix && is_guest() && vanilla_action == 0 && !tribe_conquered(target_tribe) &&
            tribe_ui_mode() == 1 && guest_has_selected()) {
            if (noun == kHutNoun || noun == kToolNoun)
                return 0x0C;
            if (noun == kCitizenNoun && !game::is_dead(gd))
                return 0x0A;
        }
        return 0;
    }
    if (to == me)
        return 0;
    const bool hostile = vanilla_action == 0x0A || vanilla_action == 0x0C || vanilla_action == 0x21;
    if (!rivals::at_war(me, to) || is_immune(to)) {
        // Block hostile actions (0x0A attack, 0x0C raid, 0x21 raid food) on Neutral / Allied / immune rival tribes
        if (hostile) {
            if (noun == kFoodMatNoun || noun == kGameBundleNoun)
                g_foodmat_blocked++;
            return -1;
        }
        return 0;
    }
    // BUG-1949: War permits combat but the player still picks the stance.
    // Keep native social choices, including gifts, without forcing a raid.
    if (g_war_stance_fix && tribe_ui_mode() != 1)
        return hostile ? -1 : 0;
    // At War and target not immune: allow attack on rival citizen, raid on rival hut/tool/food mat/bundle
    // BUG-1776 (TRIBE-17): Gate War hover cursors on having at least one local living selected unit.
    if (!local_has_selected())
        return 0;
    if (noun == kCitizenNoun && !game::is_dead(gd))
        return 0x0A;
    if (noun == kHutNoun || noun == kToolNoun)
        return 0x0C;
    if (g_tribe_polish_fix && (noun == kFoodMatNoun || noun == kGameBundleNoun))
        return 0x21;
    return 0;
}

// ---- R2 & BUG-1580: Species & diet swap for player-owned tribes on BOTH Host AND Guest ----
static void* species_profile_of(const creations::Key& k)
{
    if (!k.instance)
        return nullptr;
    creations::Key lk = creations::local_species(k);
    void* p = game::species_by_key({lk.instance, lk.type, lk.group});
    if (!p)
        p = game::species_by_key({k.instance, k.type, k.group});
    return p && skg::readable(p, kProfGenOff + 4) ? p : nullptr;
}

static void flush_rivals_species_task(void*)
{
    g_rivals_species_queued = false;
    if (game::mode_id() != modes::kTribe || world::cinematic_playing()) {
        g_pending_rivals_species.clear();
        return;
    }
    auto reqs = std::move(g_pending_rivals_species);
    g_pending_rivals_species.clear();
    for (const auto& req : reqs) {
        if (!game::alive(req.ref) || game::is_dead(req.ref.p) || F<int>(req.ref.p, 0xB34) != 1)
            continue;
        if (F<uint32_t>(req.ref.p, kSpKeyOff) == req.key.instance)
            continue;
        void* prof = game::species_by_key({req.key.instance, req.key.type, req.key.group});
        if (!prof)
            continue;
        void* c = req.ref.p;
        float hp0 = game::health(c), max0 = game::max_health(c);
        if (a_SetSpecies)
            thiscall<bool>(a_SetSpecies, c, prof, 1, true);
        else if (a_SetSpeciesProfile)
            thiscall<void>(a_SetSpeciesProfile, c, prof);
        if (g_tribe_polish_fix)
            tribe::rebuild_member_hand(c); // BUG-1573: re-attach chieftain staff/held tool to new species bones
        float max1 = game::max_health(c);
        if (!game::is_dead(c) && hp0 > 0.f && max0 > 0.f && max1 > 0.f && max1 != max0)
            game::set_health(c, std::max(1.f, std::min(1.f, hp0 / max0) * max1));
    }
}

static creations::Key profile_key_of(void* prof)
{
    if (!prof || !skg::readable(prof, kProfKeyOff + 12))
        return {};
    const uint32_t* pk = &F<uint32_t>(prof, kProfKeyOff);
    if (!pk[0])
        return {};
    return {pk[0], pk[1], pk[2]};
}

static void* resolve_species_key(const creations::Key& k)
{
    if (!k.instance)
        return nullptr;
    void* p = game::species_by_key({k.instance, k.type, k.group});
    return (p && skg::readable(p, kProfGenOff + 4)) ? p : nullptr;
}

static bool swap_tribe_species_ex(void* t, uint32_t serial, creations::Key& orig_slot_key, uint32_t swapped_key[3],
                                  bool& species_swapped, bool& members_swapped, void* prof, bool ensure_chief)
{
    if (!t || !prof || !tribe_alive(t, serial))
        return false;
    if (!a_SpeciesSlot || !a_SetSpeciesSlot)
        return false;
    uint32_t* pk = &F<uint32_t>(prof, kProfKeyOff);
    uint32_t want_key = pk[0];
    if (!want_key)
        return false;

    auto ms = tribe::members(t);
    int live_adults = 0;
    bool all_adults_match = true;
    for (void* c : ms) {
        if (!c || game::is_dead(c) || F<int>(c, 0xB34) != 1) // skip babies (BUG-1313)
            continue;
        live_adults++;
        if (F<uint32_t>(c, kSpKeyOff) != want_key)
            all_adults_match = false;
    }
    if (live_adults == 0)
        all_adults_match = false;

    uint32_t cur_slot_key = 0;
    if (void* cur_sp = thiscall<void*>(a_SpeciesSlot, t, 0); cur_sp && skg::readable(cur_sp, kProfKeyOff + 4))
        cur_slot_key = F<uint32_t>(cur_sp, kProfKeyOff);
    if (!species_swapped)
        cur_slot_key = 0;

    auto plan = decide_species_swap(want_key, cur_slot_key, members_swapped, world::cinematic_playing(),
                                    all_adults_match);
    bool did_work = false;
    if (plan.swap_slot) {
        const uint32_t pol = tribe_pol(t);
        if (!orig_slot_key.instance && pol) {
            if (auto lit = g_left_species_slots.find(pol); lit != g_left_species_slots.end()) {
                orig_slot_key = lit->second.orig_slot_key;
                g_left_species_slots.erase(lit);
            }
        }
        if (!orig_slot_key.instance)
            orig_slot_key = profile_key_of(thiscall<void*>(a_SpeciesSlot, t, 0));
        if (pol)
            g_left_species_slots.erase(pol);
        thiscall<void>(a_SetSpeciesSlot, t, prof, 0);
        swapped_key[0] = pk[0];
        swapped_key[1] = pk[1];
        swapped_key[2] = pk[2];
        species_swapped = true;
        members_swapped = false;
        g_species_swaps++;
        did_work = true;
    }
    if (plan.swap_members && !world::cinematic_playing()) {
        // BUG-1720: Defer cCreatureAnimal::SetSpecies / SetSpeciesProfile outside SK_EV_FRAME with LiveRef validation.
        bool queued_any = false;
        creations::Key skey{pk[0], pk[1], pk[2]};
        for (void* c : ms) {
            if (!c || game::is_dead(c) || F<int>(c, 0xB34) != 1) // skip babies (BUG-1313)
                continue;
            if (F<uint32_t>(c, kSpKeyOff) == want_key)
                continue;
            game::LiveRef ref = game::live_ref(c, 0x18EB4B7u);
            if (!ref)
                continue;
            bool dup = false;
            for (const auto& q : g_pending_rivals_species)
                if (q.ref.p == ref.p && q.ref.serial == ref.serial) {
                    dup = true;
                    break;
                }
            if (!dup && g_pending_rivals_species.size() < 64) {
                g_pending_rivals_species.push_back({ref, skey});
                queued_any = true;
            }
            did_work = true;
        }
        if (queued_any && H && !g_rivals_species_queued) {
            g_rivals_species_queued = true;
            H->run_outside_frame(flush_rivals_species_task, nullptr);
        }
    }
    if (plan.mark_members_done && !world::cinematic_playing()) {
        int check_adults = 0;
        bool now_match = true;
        for (void* c : tribe::members(t)) {
            if (!c || game::is_dead(c) || F<int>(c, 0xB34) != 1)
                continue;
            check_adults++;
            if (F<uint32_t>(c, kSpKeyOff) != want_key)
                now_match = false;
        }
        members_swapped = (check_adults > 0 && now_match);
    }
    // Ensure tribe has a chieftain (host only)
    if (ensure_chief && a_SetChieftain && skg::readable(t, 0x120) && !F<void*>(t, 0x11C)) {
        for (void* c : tribe::members(t)) {
            if (c && !game::is_dead(c) && F<int>(c, 0xB34) == 1) {
                thiscall<void>(a_SetChieftain, t, c);
                break;
            }
        }
    }
    return did_work;
}

static bool swap_tribe_species(OwnedTribe& ot, void* prof)
{
    return swap_tribe_species_ex(ot.ptr, ot.serial, ot.orig_slot_key, ot.swapped_key, ot.species_swapped,
                                 ot.members_swapped, prof, true);
}

static void guest_sync_species()
{
    if (!g_tribe_082_fix || !active() || !is_guest() || g_save_temp_unswapped)
        return;
    for (const auto& e : g_guest_assign) {
        if (!rivals::valid_player(e.player_id) || e.player_id == 0)
            continue; // host's own tribe already has host's world species slot
        void* t = find_tribe_by_pol_or_pos(e.tribe_pol, e.x, e.y, e.z);
        if (!t || t == orig_pt_live())
            continue;
        auto& gs = g_guest_sp[e.player_id];
        uint32_t ser = game::object_serial(t);
        if (gs.ptr != t || gs.serial != ser) {
            gs = GuestSpeciesState{};
            gs.ptr = t;
            gs.serial = ser;
            gs.pol = e.tribe_pol;
        } else if (!gs.pol) {
            gs.pol = e.tribe_pol;
        }
        creations::Key lk = species::key(e.player_id, species::Stage::Tribe);
        if (!lk.instance && e.sp_inst)
            lk = {e.sp_inst, e.sp_type, e.sp_group};
        if (void* prof = species_profile_of(lk)) {
            swap_tribe_species_ex(gs.ptr, gs.serial, gs.orig_slot_key, gs.swapped_key, gs.species_swapped,
                                  gs.members_swapped, prof, false);
        }
    }
}

// TCV-04: Restore citizens' +0xB20 (cSpeciesProfile*) and +0xB28..+0xB30 (species ResourceKey) to orig_key.
// When record_for_save_end is true, saves prior values in g_saved_citizen_keys so save_end() can re-apply them.
static void restore_tribe_citizens_species(void* tribe_ptr, const creations::Key& orig_key, void* orig_prof,
                                           bool record_for_save_end)
{
    if (!tribe_ptr || !orig_key.instance)
        return;
    for (void* c : tribe::members(tribe_ptr)) {
        if (!c || !game::listed(c, kCitizenNoun) || !skg::readable((uint8_t*)c + 0xB20, 20))
            continue;
        uint32_t* ck = &F<uint32_t>(c, kSpKeyOff);
        void* cur_prof = F<void*>(c, 0xB20);
        if (ck[0] == orig_key.instance && ck[1] == orig_key.type && ck[2] == orig_key.group &&
            (!orig_prof || cur_prof == orig_prof))
            continue;
        // Pass 2 #278 P1 #1: cSpeciesProfile at c+0xB20 has no vtable and is non-refcounted (EP1 0x00C22450).
        // Swap raw c+0xB20 alongside c+0xB28..+0xB30 so cSPCreatureBase::Write never clobbers c+0xB28 from c+0xB20->+0x504.
        if (record_for_save_end)
            g_saved_citizen_keys.push_back({c, game::object_serial(c), {ck[0], ck[1], ck[2]}, cur_prof});
        ck[0] = orig_key.instance;
        ck[1] = orig_key.type;
        ck[2] = orig_key.group;
        if (orig_prof)
            F<void*>(c, 0xB20) = orig_prof;
    }
}

static void restore_host_species_slots()
{
    if (!a_SetSpeciesSlot)
        return;
    for (int p = 1; p < rivals::kMaxPlayers; p++) {
        auto& ot = g_owned[p];
        if (ot.species_swapped && ot.orig_slot_key.instance && ot.ptr && tribe_alive(ot.ptr, ot.serial)) {
            void* orig_prof = resolve_species_key(ot.orig_slot_key);
            if (orig_prof)
                thiscall<void>(a_SetSpeciesSlot, ot.ptr, orig_prof, 0);
            restore_tribe_citizens_species(ot.ptr, ot.orig_slot_key, orig_prof, false);
            ot.species_swapped = false;
            ot.members_swapped = false;
        }
        auto& gs = g_guest_sp[p];
        if (gs.species_swapped && gs.orig_slot_key.instance && gs.ptr && tribe_alive(gs.ptr, gs.serial)) {
            void* orig_prof = resolve_species_key(gs.orig_slot_key);
            if (orig_prof)
                thiscall<void>(a_SetSpeciesSlot, gs.ptr, orig_prof, 0);
            restore_tribe_citizens_species(gs.ptr, gs.orig_slot_key, orig_prof, false);
            gs.species_swapped = false;
            gs.members_swapped = false;
        }
    }
    for (const auto& [pol, ls] : g_left_species_slots) {
        if (!ls.orig_slot_key.instance)
            continue;
        void* t = (ls.ptr && tribe_alive(ls.ptr, ls.serial)) ? ls.ptr : find_tribe_by_pol_or_pos(pol, 0, 0, 0);
        if (!t)
            continue;
        void* orig_prof = resolve_species_key(ls.orig_slot_key);
        if (orig_prof)
            thiscall<void>(a_SetSpeciesSlot, t, orig_prof, 0);
        restore_tribe_citizens_species(t, ls.orig_slot_key, orig_prof, false);
    }
    g_left_species_slots.clear();
}

// ---- R1: Guest perspective swap & clean restore ----
static void set_cursor_tribe_list(void* t)
{
    if (!t || !a_GetCursor || !a_CursorSetObjects)
        return;
    void* cur = skg::cdecl_call<void*>(a_GetCursor);
    if (cur && skg::readable(cur, 0x168))
        thiscall<void>(a_CursorSetObjects, cur, (uint8_t*)t + 0x354);
}

static bool g_minimap_rebuild_queued = false;
static game::LiveRef g_persp_old_tribe;
static game::LiveRef g_persp_new_tribe;
static bool g_persp_ui_queued = false;
// BUG-1851: Gate Tribe Rivals world/D3D9 mutations on !cinematic_playing + stage settle and run outside Present().
static constexpr double kTribeStageSettleSec = 2.0;
static double g_stage_entered_at = -1.0;
static uint32_t g_stage_epoch = 0;
static bool g_host_assign_queued = false;
static double g_last_assign_q = 0.0;
static bool g_pack_pets_queued = false;
static double g_last_pack_pet_q = 0.0;
static bool g_guest_persp_queued = false;
static bool g_guest_sp_sync_queued = false;
static bool g_guest_hut_sync_queued = false;
static bool g_guest_hut_sync_dirty = false;
static bool g_host_hud_sync_queued = false;

static bool stage_settled(double now)
{
    // BUG-1867: Hold g_stage_entered_at at `now` while the intro cinematic is playing so the 2.0 s settle window
    // runs AFTER the cinematic finishes instead of expiring during the ~10-15 s intro.
    if (world::cinematic_playing()) {
        g_stage_entered_at = now;
        return false;
    }
    if (g_stage_entered_at < 0.0 || now - g_stage_entered_at < kTribeStageSettleSec)
        return false;
    return true;
}

LIFECYCLE_STATE(
    "tribe_rivals.minimap_q", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] {
        g_minimap_rebuild_queued = false;
        g_persp_ui_queued = false;
        g_persp_old_tribe = {};
        g_persp_new_tribe = {};
        g_host_assign_queued = false;
        g_last_assign_q = 0.0;
        g_pack_pets_queued = false;
        g_last_pack_pet_q = 0.0;
        g_guest_persp_queued = false;
        g_guest_sp_sync_queued = false;
        g_guest_hut_sync_queued = false;
        g_guest_hut_sync_dirty = false;
        g_host_hud_sync_queued = false;
    },
    []() -> size_t {
        return (g_minimap_rebuild_queued ? 1 : 0) + (g_persp_ui_queued ? 1 : 0) +
               (g_host_assign_queued ? 1 : 0) + (g_pack_pets_queued ? 1 : 0) +
               (g_guest_persp_queued ? 1 : 0) + (g_guest_sp_sync_queued ? 1 : 0) +
               (g_guest_hut_sync_queued ? 1 : 0) + (g_guest_hut_sync_dirty ? 1 : 0) +
               (g_host_hud_sync_queued ? 1 : 0);
    });

static void clear_tribe_selection(void* t)
{
    if (!t)
        return;
    for (void* m : tribe::members(t)) {
        if (m && skg::readable((uint8_t*)m + 0x12C, 1))
            F<uint8_t>(m, 0x12C) = 0;
    }
}

static void rebuild_perspective_ui_task(void*)
{
    g_persp_ui_queued = false;
    game::LiveRef old_ref = g_persp_old_tribe;
    game::LiveRef new_ref = g_persp_new_tribe;
    g_persp_old_tribe = {};
    g_persp_new_tribe = {};
    if (game::mode_id() != modes::kTribe)
        return;
    void* ui = a_TribeUiGet ? skg::cdecl_call<void*>(a_TribeUiGet) : nullptr;
    if (ui) {
        if (a_RemoveMemberCard && game::alive(old_ref)) {
            for (void* m : tribe::members(old_ref.p))
                if (m && game::listed(m, kCitizenNoun))
                    thiscall<void>(a_RemoveMemberCard, ui, m);
        }
        if (a_AddMemberCard && game::alive(new_ref)) {
            for (void* m : tribe::members(new_ref.p))
                if (m && game::listed(m, kCitizenNoun))
                    thiscall<void>(a_AddMemberCard, ui, m);
        }
        void* game_ui = skg::readable(ui, 0x244) ? F<void*>(ui, 0x240) : nullptr;
        if (a_MinimapRebuild && game_ui && skg::readable(game_ui, 0x100))
            thiscall<void>(a_MinimapRebuild, game_ui);
    }
    if (a_BarRebuild && a_BarPtr && skg::readable((void*)a_BarPtr, 4)) {
        uint8_t* bar = *(uint8_t**)a_BarPtr;
        if (bar && skg::readable(bar, 0xD8))
            skg::cdecl_call<void>(a_BarRebuild);
    }
}

static void queue_perspective_ui_refresh(void* old_tribe, void* new_tribe)
{
    // BUG-1684: Rebuild Tribal roster cards, minimap, and ability bar outside frame after perspective switch.
    g_persp_old_tribe = old_tribe ? game::LiveRef{old_tribe, game::object_serial(old_tribe), kTribeNoun} : game::LiveRef{};
    g_persp_new_tribe = new_tribe ? game::LiveRef{new_tribe, game::object_serial(new_tribe), kTribeNoun} : game::LiveRef{};
    if (H && !g_persp_ui_queued) {
        g_persp_ui_queued = true;
        H->run_outside_frame(rebuild_perspective_ui_task, nullptr);
    }
}

static void rebuild_minimap_task(void*)
{
    g_minimap_rebuild_queued = false;
    if (game::mode_id() != modes::kTribe || !a_TribeUiGet || !a_MinimapRebuild)
        return;
    void* ui = skg::cdecl_call<void*>(a_TribeUiGet);
    void* game_ui = ui && skg::readable(ui, 0x244) ? F<void*>(ui, 0x240) : nullptr;
    if (game_ui && skg::readable(game_ui, 0x100))
        thiscall<void>(a_MinimapRebuild, game_ui);
}

static void rebuild_minimap()
{
    // BUG-1674: Never invoke TribeGameUI_MinimapRebuild synchronously on Present or inside save hooks.
    if (!a_TribeUiGet || !a_MinimapRebuild || !H || g_minimap_rebuild_queued)
        return;
    g_minimap_rebuild_queued = true;
    H->run_outside_frame(rebuild_minimap_task, nullptr);
}

static void restore_guest_perspective(const char* why, bool ui_refresh = true)
{
    if (!g_swapped)
        return;
    void* orig = orig_pt_live();
    void* prev = tribe::player_tribe();
    void* nm = game::noun_manager();
    // Pass 2 #278 P1 #2: During save_start (ui_refresh == false), restore mpPlayerTribe even after mode_id()
    // has already transitioned out of kTribe (Save & Quit / Editor-exit) so the swapped tribe is never baked into saves.
    if (orig && nm && a_SetPlayerTribe && (!ui_refresh || game::mode_id() == modes::kTribe)) {
        if (ui_refresh && prev && prev != orig)
            clear_tribe_selection(prev);
        thiscall<void>(a_SetPlayerTribe, nm, orig);
        if (game::mode_id() == modes::kTribe)
            set_cursor_tribe_list(orig);
        if (ui_refresh) {
            if (prev && prev != orig)
                queue_perspective_ui_refresh(prev, orig);
            else
                rebuild_minimap();
        }
        if (H && M)
            H->log(M, SK_INFO, "tribe_rivals: restored guest perspective to original tribe %p (%s)", orig, why);
    }
    g_swapped = false;
}

static void queue_guest_sync_species();
static void queue_guest_hut_sync();

static void apply_guest_perspective(bool ui_refresh = true)
{
    if (!active() || !is_guest() || !a_SetPlayerTribe || g_save_temp_unswapped)
        return;
    uint8_t me = my_id();
    const AssignEntry* mine = nullptr;
    for (const auto& e : g_guest_assign) {
        if (e.player_id == me) {
            mine = &e;
            break;
        }
    }
    if (!mine)
        return;
    if (!orig_pt_live()) {
        void* pt = tribe::player_tribe();
        if (pt) {
            g_orig_pt = pt;
            g_orig_pt_serial = game::object_serial(pt);
        }
    }
    void* target = find_tribe_by_pol_or_pos(mine->tribe_pol, mine->x, mine->y, mine->z);
    if (!target || target == orig_pt_live())
        return;
    g_my_tribe = target;
    g_my_tribe_serial = game::object_serial(target);
    void* prev = tribe::player_tribe();
    if (prev != target) {
        void* nm = game::noun_manager();
        if (nm) {
            if (ui_refresh && prev)
                clear_tribe_selection(prev); // BUG-1684: drop stale Together selection before swapping perspective
            thiscall<void>(a_SetPlayerTribe, nm, target);
            if (game::mode_id() == modes::kTribe)
                set_cursor_tribe_list(target);
            if (ui_refresh)
                queue_perspective_ui_refresh(prev, target); // BUG-1684: rebuild roster cards + minimap + ability bar
            g_swapped = true;
            if (H && M)
                H->log(M, SK_INFO, "tribe_rivals: guest perspective swapped to tribe %p (pol %08X, orig %p)", target,
                       tribe_pol(target), g_orig_pt);
        }
    } else {
        g_swapped = true;
    }
    // BUG-1592: center the guest's camera on their own assigned tribe hut once upon entering Tribe Rivals.
    // Never mutate camera, species, or HUD synchronously inside Present() (e.g. save_end calls with ui_refresh=false).
    if (ui_refresh && g_fix_tribe_guest_camera && g_swapped && !g_camera_centered && a_SimCamGet && a_SimCamGoTo) {
        float pt[3] = {mine->x, mine->y, mine->z};
        if (std::isfinite(pt[0]) && std::isfinite(pt[1]) && std::isfinite(pt[2]) &&
            (pt[0] != 0.0f || pt[1] != 0.0f || pt[2] != 0.0f)) {
            void* cam = skg::cdecl_call<void*>(a_SimCamGet);
            if (cam && skg::readable(cam, 0x394)) {
                thiscall<void>(a_SimCamGoTo, cam, pt, true, true);
                g_camera_centered = true;
                if (H && M)
                    H->log(M, SK_INFO, "tribe_rivals: centered guest camera on own tribe (%.1f, %.1f, %.1f, BUG-1592)",
                           pt[0], pt[1], pt[2]);
            }
        }
    }
    if (ui_refresh) {
        // BUG-1580: Sync species slot & diet on Guest for own tribe and all rival tribes immediately after perspective swap.
        guest_sync_species();
        // Pass 2 #302 P1 #22: Ensure Guest's assigned village has a 3D totem pole (+0x19D0).
        (void)tribe::ensure_tribe_totem_pole(target);
        // BUG-1620 / EXP-02: Sync guest own tribe hut tier (+0x38) and Tribe HUD cap (+0x10) right after swap.
        sync_tribe_hut_tier(target, me, g_guest_subjugated, true, g_guest_npc_rels_rx);
    } else {
        queue_guest_sync_species();
        queue_guest_hut_sync();
    }
}

static void guest_perspective_task(void*)
{
    g_guest_persp_queued = false;
    if (!active() || !is_guest() || world::cinematic_playing() || world::save_busy())
        return;
    apply_guest_perspective(true);
}

static void queue_guest_perspective()
{
    if (!H || g_guest_persp_queued || !active() || !is_guest())
        return;
    g_guest_persp_queued = true;
    H->run_outside_frame(guest_perspective_task, nullptr);
}

static void guest_sync_species_task(void*)
{
    g_guest_sp_sync_queued = false;
    if (!g_tribe_082_fix || !active() || !is_guest() || world::cinematic_playing() || world::save_busy())
        return;
    guest_sync_species();
}

static void queue_guest_sync_species()
{
    if (!H || g_guest_sp_sync_queued || !g_tribe_082_fix || !active() || !is_guest())
        return;
    g_guest_sp_sync_queued = true;
    H->run_outside_frame(guest_sync_species_task, nullptr);
}

static void guest_hut_sync_task(void*)
{
    g_guest_hut_sync_queued = false;
    if (!active() || !is_guest())
        return;
    if (world::cinematic_playing() || world::save_busy()) {
        g_guest_hut_sync_dirty = true; // BUG-1867: retry from tick() once settled and not saving
        return;
    }
    g_guest_hut_sync_dirty = false;
    if (void* mt = tribe_of_player(my_id()))
        sync_tribe_hut_tier(mt, my_id(), g_guest_subjugated, true, g_guest_npc_rels_rx);
}

static void queue_guest_hut_sync()
{
    if (!H || g_guest_hut_sync_queued || !active() || !is_guest())
        return;
    g_guest_hut_sync_queued = true;
    H->run_outside_frame(guest_hut_sync_task, nullptr);
}

static void host_hud_sync_task(void*)
{
    g_host_hud_sync_queued = false;
    if (!active() || !is_host() || world::save_busy())
        return;
    void* pt = tribe_of_player(0);
    if (!pt || !skg::readable(pt, 0x3C))
        return;
    sync_hud_pop_cap(pt);
    uint32_t tier = tribe_hut_tier(pt);
    if (tier > 0u)
        tribe::sync_outfitter_flags_for_tier(tier);
}

static void queue_host_hud_sync()
{
    if (!H || g_host_hud_sync_queued || !active() || !is_host())
        return;
    g_host_hud_sync_queued = true;
    H->run_outside_frame(host_hud_sync_task, nullptr);
}

static void refresh_known_living_npcs()
{
    if (!is_host() || !active())
        return;
    std::set<uint32_t> live;
    for (void* t : tribe::all_tribes()) {
        if (is_player_owned_tribe(t) || is_reserved_tribe(t) || tribe_conquered(t))
            continue;
        uint32_t np = tribe_pol(t);
        if (np && !g_npc_rels.is_conquered_by_any(np))
            live.insert(np);
    }
    g_known_living_npcs.swap(live);
}

// ---- Wire send helpers (MSG_RIVALS_FACTION = 81, Stage::Tribe) ----
static void host_broadcast_assign()
{
    if (!is_host() || !active())
        return;
    std::vector<AssignEntry> list;
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        auto& ot = g_owned[p];
        if (!ot.ptr || !tribe_alive(ot.ptr, ot.serial))
            continue;
        net::Vec3 pos = tribe::tribe_pos(ot.ptr);
        ot.pos = pos;
        AssignEntry e;
        e.player_id = (uint8_t)p;
        e.tribe_pol = ot.pol;
        e.x = pos.x;
        e.y = pos.y;
        e.z = pos.z;
        e.sp_inst = ot.swapped_key[0];
        e.sp_type = ot.swapped_key[1];
        e.sp_group = ot.swapped_key[2];
        list.push_back(e);
    }
    if (list.empty())
        return;
    g_assign_rev++;
    net::Writer w;
    write_assign(w, g_assign_rev, list);
    rivals::broadcast_faction(rivals::Stage::Tribe, wire::rivals_faction::SK_ASSIGN, w);
}

static void host_send_food(uint8_t pid, bool force)
{
    if (!is_host() || !active() || pid == 0 || !rivals::valid_player(pid))
        return;
    auto& ot = g_owned[pid];
    if (!ot.ptr || !tribe_alive(ot.ptr, ot.serial))
        return;
    int32_t food = tribe_food(ot.ptr);
    uint32_t tools = tribe_tools_mask(ot.ptr);
    if (!force && food == ot.last_sent_food && tools == ot.last_sent_tools)
        return;
    ot.last_sent_food = food;
    ot.last_sent_tools = tools;
    net::Writer w;
    write_food_sync(w, {CustomOp::FoodTotal, pid, food, tools});
    rivals::send_faction_to(pid, rivals::Stage::Tribe, wire::rivals_faction::SK_STAGE_CUSTOM, w);
}

static void host_sync_npc_rels_to_guests()
{
    if (!is_host() || !active() || !S)
        return;
    refresh_known_living_npcs();
    std::vector<void*> npcs;
    for (void* t : tribe::all_tribes())
        if (!is_player_owned_tribe(t) && !is_reserved_tribe(t))
            npcs.push_back(t);
    for (const auto& pl : S->players()) {
        if (pl.id == 0 || !rivals::valid_player(pl.id))
            continue;
        std::vector<NpcRelEntry> list;
        int sub = 0;
        for (void* t : npcs) {
            uint32_t np = tribe_pol(t);
            if (!np)
                continue;
            net::Vec3 p = tribe::tribe_pos(t);
            NpcRel r = g_npc_rels.get(pl.id, np);
            bool dead_ruins = tribe_conquered(t) || g_npc_rels.is_conquered_by_any(np);
            if (dead_ruins && r != NpcRel::Conquered)
                r = NpcRel::Neutral; // BUG-1776 (TRIBE-04): conquered NPC never counts as Allied for non-conquerors
            if (r == NpcRel::Allied || r == NpcRel::Conquered)
                sub++;
            bool prot = rivals::is_npc_protected(pl.id, np);
            list.push_back({np, p.x, p.y, p.z, r, prot});
        }
        // BUG-1620: Upgrade host-side guest tribe tier BEFORE sending SK_NPC_RELS so host is never behind guest.
        if (void* gt = tribe_of_player(pl.id))
            sync_tribe_hut_tier(gt, pl.id, sub, false);
        net::Writer w;
        write_npc_rels(w, pl.id, list);
        rivals::send_faction_to(pl.id, rivals::Stage::Tribe, wire::rivals_faction::SK_NPC_RELS, w);
    }
}

static void host_try_war_food_raid(uint8_t att, uint8_t vic, int32_t want_amount)
{
    if (!is_host() || !active() || !rivals::at_war(att, vic) || want_amount <= 0)
        return;
    bool vic_imm = is_immune(vic);
    if (vic_imm) {
        g_immune_blocked++;
        return;
    }
    void* at = tribe_of_player(att);
    void* vt = tribe_of_player(vic);
    if (!at || !vt)
        return;
    int32_t avail = tribe_food(vt);
    int32_t steal = raid_steal_amount(avail, want_amount, vic_imm, g_wipe_recovery_fix);
    if (steal <= 0)
        return;
    note_pvp_aggression(att, vic);
    note_pvp_hit_on(g_wipe[vic], H ? H->time_seconds() : 0.0); // GD-10
    tribe_add_food(vt, -steal);
    tribe_add_food(at, steal);
    g_raids_done++;
    host_send_food(att, true);
    host_send_food(vic, true);
    net::Writer w;
    write_pvp_hit(w, {att, vic, PvpHitKind::RaidFood, 0, (float)steal});
    rivals::broadcast_faction(rivals::Stage::Tribe, wire::rivals_faction::SK_PVP_HIT, w);
    if (tribe::C.notice && S)
        tribe::C.notice(S->name_of(att) + i18n::tr(" raided ") + std::to_string(steal) + i18n::tr(" food from ") +
                        S->name_of(vic));
}

static std::string host_apply_gift(uint8_t from, uint8_t to, GiftKind kind, int32_t value)
{
    if (!is_host() || !active())
        return "not host or tribe rivals inactive";
    void* ft = tribe_of_player(from);
    void* tt = tribe_of_player(to);
    if (!ft || !tt)
        return "player tribe not found";
    int32_t sf = tribe_food(ft);
    uint32_t st = tribe_tools_mask(ft);
    auto chk = validate_gift(true, rivals::allied(from, to), from, to, kind, value, sf, st);
    if (!chk.ok)
        return chk.err;
    if (kind == GiftKind::Food) {
        tribe_add_food(ft, -value);
        tribe_add_food(tt, value);
        host_send_food(from, true);
        host_send_food(to, true);
    } else if (kind == GiftKind::Tool) {
        if (to == 0)
            unlock_tool_local(value, tt);
        else {
            if (a_SetToolPurchased && skg::readable(tt, 0x19DC))
                thiscall<void>(a_SetToolPurchased, tt, value);
            net::Writer w;
            write_draft_apply(w, {to, DraftApplyKind::ToolUnlock, (uint32_t)value});
            rivals::send_faction_to(to, rivals::Stage::Tribe, wire::rivals_faction::SK_DRAFT_APPLY, w);
        }
    }
    g_gifts_done++;
    if (tribe::C.notice && S)
        tribe::C.notice(gift_notice(S->name_of(from), S->name_of(to), kind, value));
    return "";
}

static std::string request_gift(uint8_t to, GiftKind kind, int32_t value)
{
    if (!active())
        return "tribe rivals inactive";
    if (is_host())
        return host_apply_gift(0, to, kind, value);
    if (is_guest()) {
        net::Writer w;
        write_gift(w, {my_id(), to, kind, value});
        if (!rivals::send_faction_to(0, rivals::Stage::Tribe, wire::rivals_faction::SK_GIFT, w))
            return "failed to send gift request";
        return "";
    }
    return "not connected";
}

// ---- R3 forced transition helper (unlocks host Tribe -> Civ advance button) ----
static void host_unlock_stage_advance_now()
{
    uintptr_t get_mm = H ? H->sym("App::IMessageManager::Get") : 0;
    void* nm = game::noun_manager();
    void* p = nm && skg::readable((uint8_t*)nm + 0x74, 4) ? F<void*>(nm, 0x74) : nullptr;
    void* mm = get_mm ? skg::cdecl_call<void*>(get_mm) : nullptr;
    if (!p || !mm || !skg::readable((uint8_t*)p + 0x10F0, 8))
        return;
    float& done = *(float*)((uint8_t*)p + 0x10F0);
    float& need = *(float*)((uint8_t*)p + 0x10F4);
    if (need < 1.0f)
        need = 1.0f;
    done = need;
    // Pass 2 #278 P0 #3: Ensure player_tribe()+0x11C is live before posting graduation unlock 0x5CC2589.
    (void)tribe::ensure_live_player_leader();
    vcall<void>(mm, 0x18 / 4, 0x5CC2589u, (void*)nullptr, (void*)nullptr, 0);
    if (H && M)
        H->log(M, SK_INFO, "tribe_rivals: unlocked Tribe->Civ advance button (R3 forced transition)");
}

static void host_unlock_stage_advance_task(void*)
{
    g_host_unlock_advance_queued = false;
    if (!is_host() || !active() || game::mode_id() != modes::kTribe ||
        game::stage_epoch(modes::kTribe) != g_host_unlock_advance_epoch)
        return;
    if (world::save_busy()) {
        g_host_unlock_advance_pending = true;
        return;
    }
    g_host_unlock_advance_pending = false;
    host_unlock_stage_advance_now();
}

static void host_unlock_stage_advance()
{
    if (!is_host() || !active() || game::mode_id() != modes::kTribe)
        return;
    // Pass 3 TC-09: Defer ensure_live_player_leader() + MessageSend(0x5CC2589) outside Present().
    if (world::save_busy()) {
        g_host_unlock_advance_pending = true;
        return;
    }
    if (H && H->run_outside_frame) {
        if (g_host_unlock_advance_queued)
            return;
        g_host_unlock_advance_epoch = game::stage_epoch(modes::kTribe);
        g_host_unlock_advance_queued = true;
        H->run_outside_frame(host_unlock_stage_advance_task, nullptr);
    } else {
        host_unlock_stage_advance_now();
    }
}

static bool host_in_editor_tribe_rivals();
static void host_queue_away_op_ex(const AwayOp& op);

// ---- Callbacks registered with rivals.cpp ----
static bool on_npc_influence(rivals::Stage stage, rivals::InfluenceAction action, uint8_t actor, uint32_t npc_id,
                             uint8_t rival_id)
{
    if (stage != rivals::Stage::Tribe || !is_host() || !rivals::valid_player(actor))
        return false;
    // BUG-1681: When Host is temporarily in Tribal Outfitter, validate against known living NPC tribes
    // (never auto-create unknown npc_id) and enforce GD-41 SmoothOver/Protect gates strictly.
    if (!active()) {
        if (!host_in_editor_tribe_rivals() || !npc_id || !g_known_living_npcs.count(npc_id) ||
            g_npc_rels.is_conquered_by_any(npc_id))
            return false;
        bool ok = false;
        if (action == rivals::InfluenceAction::TurnAgainst) {
            ok = g_npc_rels.step_down(rival_id, npc_id);
        } else if (action == rivals::InfluenceAction::Protect) {
            ok = (g_npc_rels.get(actor, npc_id) == NpcRel::Allied);
        } else if (action == rivals::InfluenceAction::SmoothOver) {
            NpcRel prev = g_npc_rels.get(actor, npc_id);
            if (prev != NpcRel::Hostile && prev != NpcRel::Annoyed)
                return false; // GD-41: SmoothOver is strictly for hostile/annoyed NPC tribes
            ok = g_npc_rels.step_up(actor, npc_id);
        }
        if (ok) {
            AwayOp op;
            op.kind = AwayKind::NpcInfluenceSync;
            op.from = actor;
            op.to = rival_id;
            op.inf_action = (uint8_t)action;
            op.u32_arg = npc_id;
            host_queue_away_op_ex(op);
        }
        return ok;
    }
    void* npc = find_tribe_by_pol_or_pos(npc_id, 0, 0, 0);
    if (!npc || is_player_owned_tribe(npc) || is_reserved_tribe(npc) || tribe_conquered(npc))
        return false; // must target a remaining living NPC tribe
    uint32_t np = tribe_pol(npc);
    if (!np || g_npc_rels.is_conquered_by_any(np))
        return false;
    void* mgr = rel_mgr();
    if (action == rivals::InfluenceAction::TurnAgainst) {
        if (!g_npc_rels.step_down(rival_id, np))
            return false;
        void* rt = tribe_of_player(rival_id);
        if (rt && mgr)
            apply_rel_internal(mgr, np, tribe_pol(rt), g_npc_rels.get(rival_id, np));
        host_sync_npc_rels_to_guests();
        return true;
    }
    if (action == rivals::InfluenceAction::Protect) {
        if (g_npc_rels.get(actor, np) != NpcRel::Allied)
            return false; // fail closed: must be allied with NPC tribe to protect
        host_sync_npc_rels_to_guests();
        return true;
    }
    if (action == rivals::InfluenceAction::SmoothOver) {
        NpcRel prev = g_npc_rels.get(actor, np);
        if (prev != NpcRel::Hostile && prev != NpcRel::Annoyed)
            return false; // GD-41: fail closed, SmoothOver is strictly for hostile/annoyed NPC tribes
        if (!g_npc_rels.step_up(actor, np))
            return false;
        void* at = tribe_of_player(actor);
        if (at && mgr)
            apply_rel_internal(mgr, np, tribe_pol(at), g_npc_rels.get(actor, np));
        host_sync_npc_rels_to_guests();
        return true;
    }
    return false;
}

static bool on_buy_influence(uint8_t actor, int32_t price, int32_t /*gain*/)
{
    void* t = (active() && is_host()) ? tribe_of_player(actor) : nullptr;
    int32_t food = t ? tribe_food(t) : 0;
    if (!can_buy_influence(active(), is_host(), t != nullptr, food, price))
        return false; // BUG-1580: never return true when inactive/non-host (allowed free influence buys)
    tribe_add_food(t, -price);
    if (actor != 0)
        host_send_food(actor, true);
    return true;
}

static void on_draft_pick(uint8_t actor, uint32_t item_id, uint8_t /*kind*/, const std::string& /*label*/)
{
    if (!is_host())
        return;
    int tool = (int)item_id;
    if (tool < kMinToolKind || tool > kMaxToolKind)
        return;
    if (!active()) {
        if (host_in_editor_tribe_rivals()) { // BUG-1681: defer draft unlock until Host returns from editor
            AwayOp op;
            op.kind = AwayKind::DraftPick;
            op.from = actor;
            op.value = tool;
            host_queue_away_op_ex(op);
        }
        return;
    }
    void* t = tribe_of_player(actor);
    if (actor == 0) {
        unlock_tool_local(tool, t);
        g_draft_unlocked++;
    } else {
        if (t && a_SetToolPurchased && skg::readable(t, 0x19DC))
            thiscall<void>(a_SetToolPurchased, t, tool);
        net::Writer w;
        write_draft_apply(w, {actor, DraftApplyKind::ToolUnlock, (uint32_t)tool});
        rivals::send_faction_to(actor, rivals::Stage::Tribe, wire::rivals_faction::SK_DRAFT_APPLY, w);
        g_draft_unlocked++;
    }
}

static void on_stage_race_end(uint8_t winner)
{
    if (!is_host() || g_race_end_handled)
        return;
    if (!active()) {
        if (host_in_editor_tribe_rivals()) { // BUG-1681: defer stage-race draft start until Host returns
            AwayOp op;
            op.kind = AwayKind::StageRaceEnd;
            op.from = winner;
            host_queue_away_op_ex(op);
        }
        return;
    }
    g_race_end_handled = true;
    void* wt = tribe_of_player(winner);
    uint32_t mask = wt ? tribe_tools_mask(wt) : 0u;
    auto items = build_tribe_draft_items(mask);
    rivals::start_draft(winner, items);
    host_unlock_stage_advance();
}

static std::vector<rivals::UiRow> on_extra_ui_rows()
{
    std::vector<rivals::UiRow> rows;
    if (!active() || !S)
        return rows;
    uint8_t me = my_id();
    void* mt = tribe_of_player(me);
    char b[180];
    snprintf(b, sizeof b, "%s: %s=%d | NPC=%u (%s: %d, >50%% NPC)",
             i18n::tr("Tribe Rivals"), i18n::tr("own food"),
             mt ? tribe_food(mt) : 0, g_last_npc_count, i18n::tr("goal"), g_last_win_needed);
    rows.push_back({b, "", {}, 0});
    if (wipe_recovery_active()) {
        double now = H ? H->time_seconds() : 0.0;
        if (rivals::valid_player(me) && g_chief_ko_active[me] && g_chief_ko_until[me] > now) {
            rows.push_back({std::string(i18n::tr("  Chieftain reviving: ")) + fmt_mmss(g_chief_ko_until[me] - now), "",
                            {}, 0xFFFFB060u});
        }
        for (const auto& p : S->players()) {
            if (!rivals::valid_player(p.id))
                continue;
            double rem = player_immune_remaining(g_wipe[p.id], now);
            if (rem > 0.0) {
                std::string label =
                    (p.id == me ? std::string(i18n::tr("  Your PvP shield: "))
                                : ("  " + p.name + i18n::tr(" PvP shield: "))) +
                    fmt_mmss(rem) + (g_wipe[p.id].wiping ? i18n::tr(" (respawning...)") : "");
                rows.push_back({label, "", {}, 0xFF60E0FFu});
            }
        }
    }
    for (const auto& p : S->players()) {
        if (p.id == me || !rivals::valid_player(p.id))
            continue;
        if (rivals::allied(me, p.id)) {
            uint8_t to = p.id;
            rows.push_back({std::string(i18n::tr("  Ally gift to ")) + p.name, i18n::tr("Gift 25 food"),
                            [to] { (void)request_gift(to, GiftKind::Food, 25); }, 0});
        }
    }
    return rows;
}

static std::vector<rivals::NpcUiEntry> on_npc_ui_list(uint8_t viewer)
{
    std::vector<rivals::NpcUiEntry> out;
    if (!rivals::valid_player(viewer))
        return out;
    std::vector<NpcUiSource> src;
    if (!active()) {
        if (is_host() && host_in_editor_tribe_rivals()) {
            for (uint32_t np : g_known_living_npcs) {
                if (!np || g_npc_rels.is_conquered_by_any(np))
                    continue;
                src.push_back({np, g_npc_rels.get(viewer, np), false, ""});
            }
        } else {
            return out;
        }
    } else if (is_host()) {
        refresh_known_living_npcs();
        for (void* t : tribe::all_tribes()) {
            if (is_player_owned_tribe(t) || is_reserved_tribe(t))
                continue;
            uint32_t np = tribe_pol(t);
            if (!np)
                continue;
            src.push_back({np, g_npc_rels.get(viewer, np), tribe_conquered(t), ""});
        }
    } else if (is_guest()) {
        for (const auto& e : g_guest_npc_rels) {
            if (!e.npc_pol || is_guest_assigned_tribe(e.npc_pol, e.x, e.y, e.z))
                continue;
            void* nt = find_tribe_by_pol_or_pos(e.npc_pol, e.x, e.y, e.z);
            bool dead = (e.rel == NpcRel::Conquered) || (nt && tribe_conquered(nt));
            src.push_back({e.npc_pol, e.rel, dead, ""});
        }
    }
    auto specs = build_npc_ui_list(src);
    out.reserve(specs.size());
    for (auto& s : specs) {
        rivals::NpcUiEntry ne;
        ne.npc_id = s.npc_id;
        ne.label = std::move(s.label);
        ne.allied = s.allied;
        ne.hostile = s.hostile;
        ne.can_turn = s.can_turn;
        ne.can_protect = s.can_protect;
        ne.can_smooth = s.can_smooth;
        out.push_back(std::move(ne));
    }
    return out;
}

static bool host_in_editor_tribe_rivals()
{
    uint32_t m = game::mode_id();
    return !active() && g_rivals_tribe_fix && is_host() && rivals::stage_is_rivals(rivals::Stage::Tribe) &&
           (m == modes::kEditor || m == modes::kEdit || m == modes::kLoad);
}

static void host_apply_sell_tool(uint8_t from, int kind)
{
    void* gt = tribe_of_player(from);
    if (!gt || kind < kMinToolKind || kind > kMaxToolKind)
        return;
    bool removed = false;
    int32_t repair_cost = 0;
    for (void* tool : tribe::tribe_tools(gt)) {
        if (tribe::tool_type(tool) == kind) {
            repair_cost = tool_repair_deduction(tool);
            if (tribe::remove_tool(tool)) {
                removed = true;
                break;
            }
        }
    }
    if (removed) {
        // Pass 2 #302 P1 #30: Match retail (cost - GetRefundMoney()) * 0.75 refund formula.
        int32_t refund = tool_sell_refund(kind, repair_cost);
        if (refund > 0)
            tribe_add_food(gt, refund);
        g_tools_sold++;
        if (H && M)
            H->log(M, SK_INFO, "tribe_rivals: sold guest %u tool hut kind=%d (+%d food, repair_deduct=%d, BUG-1580)",
                   (unsigned)from, kind, (int)refund, (int)repair_cost);
    }
    host_send_food(from, true);
}

static int host_count_live_citizens_near_hut(uint8_t att, uint8_t vic, float max_dist)
{
    void* at = tribe_of_player(att);
    void* vt = tribe_of_player(vic);
    if (!at || !vt)
        return 0;
    net::Vec3 hut_pos = tribe::tribe_pos(vt);
    // BUG-1775 (TRIBE-01): mpHut lives at cTribe+0x368 (NOT +0x268 float mRSquareSize).
    if (skg::readable((const uint8_t*)vt + 0x368, 4)) {
        void* hut = F<void*>(vt, 0x368);
        net::Vec3 hp{};
        if (hut && game::listed(hut, kHutNoun) && game::object_position(hut, hp))
            hut_pos = hp;
    }
    int count = 0;
    for (void* c : tribe::members(at)) {
        if (c && game::listed(c, 0x18EB4B7u) && !game::is_dead(c) && game::health(c) > 0.0f &&
            net::dist(game::position(c), hut_pos) <= max_dist)
            count++;
    }
    return count;
}

static void host_apply_food_delta(uint8_t from, int32_t delta, double now, bool is_grace_window)
{
    void* gt = tribe_of_player(from);
    if (!gt || !delta)
        return;
    int32_t clamped = std::max<int32_t>(-500, std::min<int32_t>(500, delta));
    // BUG-1717: Enforce cumulative per-player positive FoodDelta budget across editor visits & grace window.
    int32_t allowed = g_away_food_budget.consume(from, clamped, now, is_grace_window);
    if (!allowed) {
        if (H && M)
            H->log(M, SK_WARN,
                   "tribe_rivals: capped guest %u positive FoodDelta (%+d) at away budget limit (BUG-1717)",
                   (unsigned)from, (int)clamped);
        return;
    }
    tribe_add_food(gt, allowed);
    host_send_food(from, true);
    if (H && M)
        H->log(M, SK_INFO, "tribe_rivals: applied guest %u away food delta %+d (requested %+d, food now %d)",
               (unsigned)from, (int)allowed, (int)clamped, (int)tribe_food(gt));
}

static void host_queue_away_op_ex(const AwayOp& in)
{
    AwayOp op = in;
    op.world = modes::current_world();
    if (!op.world)
        op.world = g_rivals_world;
    op.at = H ? H->time_seconds() : 0.0;
    if (g_away_ops.size() >= 64)
        g_away_ops.erase(g_away_ops.begin());
    g_away_ops.push_back(op);
    if (H && M)
        H->log(M, SK_INFO, "tribe_rivals: queued away kind=%u from=%u op=%u val=%d while host is in editor (%zu queued)",
               (unsigned)op.kind, (unsigned)op.from, (unsigned)op.op, (int)op.value, g_away_ops.size());
}

static void host_queue_away_op(uint8_t from, CustomOp op, int32_t value)
{
    AwayOp a;
    a.kind = AwayKind::Custom;
    a.from = from;
    a.op = op;
    a.value = value;
    host_queue_away_op_ex(a);
}

static void host_drain_away_ops(double now)
{
    if (g_away_ops.empty() || !is_host() || !active())
        return;
    uint32_t cur_world = modes::current_world();
    for (auto it = g_away_ops.begin(); it != g_away_ops.end();) {
        if ((it->world && cur_world && it->world != cur_world) || (now - it->at > 600.0)) {
            it = g_away_ops.erase(it);
            continue;
        }
        bool needs_from_tribe =
            (it->kind == AwayKind::Custom || it->kind == AwayKind::Gift || it->kind == AwayKind::RaidFood ||
             it->kind == AwayKind::DraftPick);
        if (needs_from_tribe && !tribe_of_player(it->from)) {
            ++it;
            continue;
        }
        if ((it->kind == AwayKind::Gift || it->kind == AwayKind::RaidFood) && !tribe_of_player(it->to)) {
            ++it;
            continue;
        }
        AwayOp op = *it;
        it = g_away_ops.erase(it);
        g_host_away_food_until = std::max(g_host_away_food_until, now + 5.0);
        if (cur_world)
            g_host_away_food_world = cur_world;
        if (op.kind == AwayKind::Custom) {
            if (op.op == CustomOp::BuyMember)
                handle_guest_baby(op.from, 0.f, 0.f, 0.f);
            else if (op.op == CustomOp::SellTool && g_tribe_082_fix)
                host_apply_sell_tool(op.from, op.value);
            else if (op.op == CustomOp::FoodDelta)
                host_apply_food_delta(op.from, op.value, now, false);
        } else if (op.kind == AwayKind::Gift) {
            (void)host_apply_gift(op.from, op.to, op.gift_kind, op.value);
        } else if (op.kind == AwayKind::RaidFood) {
            int nearby = host_count_live_citizens_near_hut(op.from, op.to, kWarFoodRaidRange);
            bool recent_kill = has_recent_pvp_kill(op.from, op.to, now);
            if (can_trigger_war_food_raid(now, g_last_raid_at[op.from], nearby, recent_kill)) {
                g_last_raid_at[op.from] = now;
                host_try_war_food_raid(op.from, op.to, op.value);
            }
        } else if (op.kind == AwayKind::DraftPick) {
            on_draft_pick(op.from, (uint32_t)op.value, 0, "");
        } else if (op.kind == AwayKind::StageRaceEnd) {
            on_stage_race_end(op.from);
        } else if (op.kind == AwayKind::NpcInfluenceSync) {
            void* mgr = rel_mgr();
            uint8_t subject =
                (op.inf_action == (uint8_t)rivals::InfluenceAction::TurnAgainst) ? op.to : op.from;
            void* st = tribe_of_player(subject);
            if (st && mgr && op.u32_arg)
                apply_rel_internal(mgr, op.u32_arg, tribe_pol(st), g_npc_rels.get(subject, op.u32_arg));
            host_sync_npc_rels_to_guests();
        }
    }
}

static void host_drain_away_ops_task(void*)
{
    g_host_away_drain_queued = false;
    if (!is_host() || !active() || game::mode_id() != modes::kTribe ||
        game::stage_epoch(modes::kTribe) != g_host_away_drain_epoch || world::save_busy() ||
        world::cinematic_playing())
        return;
    host_drain_away_ops(H ? H->time_seconds() : 0.0);
}

static void queue_host_drain_away_ops(uint32_t ep)
{
    if (g_away_ops.empty() || g_host_away_drain_queued || !is_host() || !active() || world::save_busy() || !H)
        return;
    g_host_away_drain_epoch = ep;
    g_host_away_drain_queued = true;
    H->run_outside_frame(host_drain_away_ops_task, nullptr);
}

static void host_faction_ops_task(void*)
{
    g_host_faction_ops_queued = false;
    if (g_pending_host_faction_ops.empty())
        return;
    if (!is_host() || !active() || game::mode_id() != modes::kTribe) {
        g_pending_host_faction_ops.clear();
        return;
    }
    if (world::save_busy() || world::cinematic_playing())
        return; // keep queued until save/cinematic finishes; tick() will reschedule
    uint32_t cur_ep = game::stage_epoch(modes::kTribe);
    auto ops = std::move(g_pending_host_faction_ops);
    g_pending_host_faction_ops.clear();
    for (const auto& op : ops) {
        if (op.epoch != cur_ep)
            continue;
        if (op.kind == HostDeferredKind::BuyMember)
            handle_guest_baby(op.from, 0.f, 0.f, 0.f);
        else if (op.kind == HostDeferredKind::SellTool && g_tribe_082_fix)
            host_apply_sell_tool(op.from, op.value);
        else if (op.kind == HostDeferredKind::FoodDelta)
            host_apply_food_delta(op.from, op.value, op.at, op.away_grace);
        else if (op.kind == HostDeferredKind::Gift)
            (void)host_apply_gift(op.from, op.to, op.gift_kind, op.value);
        else if (op.kind == HostDeferredKind::RaidFood)
            host_try_war_food_raid(op.from, op.to, op.value);
    }
}

static void queue_host_faction_op(const PendingHostFactionOp& op)
{
    if (g_pending_host_faction_ops.size() >= 64)
        g_pending_host_faction_ops.erase(g_pending_host_faction_ops.begin());
    g_pending_host_faction_ops.push_back(op);
    if (H && H->run_outside_frame && !g_host_faction_ops_queued && !world::save_busy() && !world::cinematic_playing()) {
        g_host_faction_ops_queued = true;
        H->run_outside_frame(host_faction_ops_task, nullptr);
    } else if (!H || !H->run_outside_frame) {
        host_faction_ops_task(nullptr);
    }
}

static void guest_food_total_task(void*)
{
    g_guest_food_total_queued = false;
    if (!g_pending_guest_food_total.pending)
        return;
    if (!is_guest() || !active() || game::mode_id() != modes::kTribe) {
        g_pending_guest_food_total = PendingGuestFoodTotal{};
        return;
    }
    if (world::save_busy())
        return; // retry from tick() once save finishes
    PendingGuestFoodTotal st = g_pending_guest_food_total;
    g_pending_guest_food_total = PendingGuestFoodTotal{};
    if (game::stage_epoch(modes::kTribe) != st.epoch)
        return;
    void* mt = tribe_of_player(my_id());
    if (!mt)
        return;
    double now = H ? H->time_seconds() : 0.0;
    g_guest_away_food.prune_pending(now);
    if (!tribe::local_play() && !g_guest_away_food.was_away && now >= g_guest_away_food_hold_until)
        tribe_set_food(mt, std::max<int32_t>(0, st.value - g_guest_away_food.pending_baby_food));
    for (int k = kMinToolKind; k <= kMaxToolKind; k++)
        if (st.tools_mask & (1u << k))
            unlock_tool_local(k, mt);
}

static void queue_guest_food_total(int32_t value, uint32_t tools_mask)
{
    g_pending_guest_food_total = {true, value, tools_mask, game::stage_epoch(modes::kTribe)};
    if (H && H->run_outside_frame && !g_guest_food_total_queued && !world::save_busy()) {
        g_guest_food_total_queued = true;
        H->run_outside_frame(guest_food_total_task, nullptr);
    } else if (!H || !H->run_outside_frame) {
        guest_food_total_task(nullptr);
    }
}

static void on_faction_message(uint8_t from, uint8_t subkind, net::Reader& r)
{
    if (!g_rivals_tribe_fix)
        return;
    using namespace wire::rivals_faction;
    if (subkind == SK_ASSIGN && is_guest() && from == 0) {
        uint32_t rev = 0;
        std::vector<AssignEntry> list;
        if (!read_assign(r, rev, list))
            return;
        g_assign_rev = rev;
        g_guest_assign = std::move(list);
        if (stage_settled(H ? H->time_seconds() : 0.0))
            queue_guest_perspective(); // BUG-1851: never call SetPlayerTribe/SimCamGoTo inside Present/net poll
        // EXP-01: prune any stale NPC relation entry that now matches an assigned player tribe (by pol, pos, or ptr).
        g_guest_npc_rels.erase(
            std::remove_if(g_guest_npc_rels.begin(), g_guest_npc_rels.end(),
                           [](const NpcRelEntry& e) { return is_guest_assigned_tribe(e.npc_pol, e.x, e.y, e.z); }),
            g_guest_npc_rels.end());
        g_last_npc_count = (uint32_t)g_guest_npc_rels.size();
        g_last_win_needed = std::max<int>((int)g_last_npc_count, 2) / 2 + 1;
        return;
    }
    if (subkind == SK_NPC_RELS && is_guest() && from == 0) {
        uint8_t target_pid = 0;
        std::vector<NpcRelEntry> list;
        if (!read_npc_rels(r, target_pid, list) || target_pid != my_id())
            return;
        // EXP-01: filter out any entry matching own or rival assigned tribe (even when local mirror pol differs).
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [](const NpcRelEntry& e) { return is_guest_assigned_tribe(e.npc_pol, e.x, e.y, e.z); }),
                   list.end());
        g_guest_npc_rels = std::move(list);
        g_guest_npc_rels_rx = true;
        g_last_npc_count = (uint32_t)g_guest_npc_rels.size();
        g_last_win_needed = std::max<int>((int)g_last_npc_count, 2) / 2 + 1;
        int my_subjugated = 0;
        void* my_t = tribe_of_player(my_id());
        void* mgr = rel_mgr();
        uint32_t mp = tribe_pol(my_t);
        for (const auto& e : g_guest_npc_rels) {
            if (e.rel == NpcRel::Allied || e.rel == NpcRel::Conquered)
                my_subjugated++;
            if (my_t && mgr && mp) {
                void* nt = find_tribe_by_pol_or_pos(e.npc_pol, e.x, e.y, e.z);
                if (nt && nt != my_t) {
                    uint32_t np = tribe_pol(nt);
                    if (np)
                        apply_rel_internal(mgr, np, mp, e.rel);
                }
            }
        }
        // BUG-1587: Reflect guest's own allied/conquered NPC count on the native Tribe progress bar (+0x10F0/+0x10F4).
        g_guest_subjugated = my_subjugated;
        if (g_tribe_alliance_sync_fix) {
            void* nm = game::noun_manager();
            void* cp = (nm && skg::readable((uint8_t*)nm + 0x74, 4)) ? F<void*>(nm, 0x74) : nullptr;
            if (cp && skg::readable((uint8_t*)cp + 0x10F0, 8)) {
                *(float*)((uint8_t*)cp + 0x10F0) = (float)my_subjugated;
                *(float*)((uint8_t*)cp + 0x10F4) = (float)std::max(1, g_last_win_needed);
            }
        }
        // BUG-1620 / EXP-02 / BUG-1851 / BUG-1867: Gate guest hut tier sync on stage_settled() + !save_busy().
        if (my_t) {
            if (stage_settled(H ? H->time_seconds() : 0.0) && !world::save_busy())
                queue_guest_hut_sync();
            else
                g_guest_hut_sync_dirty = true;
        }
        return;
    }
    if (subkind == SK_GIFT && is_host() && from != 0) {
        GiftMsg m;
        if (!read_gift(r, m))
            return;
        if (host_in_editor_tribe_rivals()) { // BUG-1681
            AwayOp op;
            op.kind = AwayKind::Gift;
            op.from = from;
            op.to = m.to_pid;
            op.gift_kind = m.kind;
            op.value = m.value;
            host_queue_away_op_ex(op);
        } else {
            PendingHostFactionOp op{};
            op.kind = HostDeferredKind::Gift;
            op.from = from;
            op.to = m.to_pid;
            op.gift_kind = m.kind;
            op.value = m.value;
            op.epoch = game::stage_epoch(modes::kTribe);
            queue_host_faction_op(op);
        }
        return;
    }
    if (subkind == SK_PVP_HIT) {
        PvpHitMsg m;
        if (!read_pvp_hit(r, m))
            return;
        if (is_host() && from != 0 && m.kind == PvpHitKind::RaidFood) {
            double now = H ? H->time_seconds() : 0.0;
            int nearby = host_count_live_citizens_near_hut(from, m.victim_pid, kWarFoodRaidRange);
            bool recent_kill = has_recent_pvp_kill(from, m.victim_pid, now);
            // BUG-1717 & GD-33 (BUG-1811): Require >= 2 nearby live attackers (or recent villager kill) & 20s cooldown.
            if (host_in_editor_tribe_rivals() ||
                !can_trigger_war_food_raid(now, g_last_raid_at[from], nearby, recent_kill)) {
                if (H && M)
                    H->log(M, SK_WARN,
                           "tribe_rivals: rejected RaidFood SK_PVP_HIT from player %u against %u (nearby=%d kill=%d, BUG-1717/GD-33)",
                           (unsigned)from, (unsigned)m.victim_pid, nearby, (int)recent_kill);
                return;
            }
            g_last_raid_at[from] = now;
            int32_t want = std::max<int32_t>(1, std::min<int32_t>(10, (int32_t)std::lround(m.amount)));
            PendingHostFactionOp op{};
            op.kind = HostDeferredKind::RaidFood;
            op.from = from;
            op.to = m.victim_pid;
            op.value = want;
            op.epoch = game::stage_epoch(modes::kTribe);
            queue_host_faction_op(op);
        } else if (is_guest() && from == 0 && m.kind == PvpHitKind::RaidFood) {
            g_raids_done++;
        }
        return;
    }
    if (subkind == SK_DRAFT_APPLY && is_guest() && from == 0) {
        DraftApplyMsg m;
        if (!read_draft_apply(r, m) || m.target_pid != my_id())
            return;
        if (m.kind == DraftApplyKind::ToolUnlock) {
            unlock_tool_local((int)m.value, tribe_of_player(my_id()));
            g_draft_unlocked++;
        } else if (m.kind == DraftApplyKind::Payout && m.value > 0) {
            g_draft_payouts_applied++;
            char buf[128];
            snprintf(buf, sizeof buf, i18n::tr("Creature draft payout: +%d food!"), (int)m.value);
            local_notice(buf);
            if (H && M)
                H->log(M, SK_INFO, "tribe_rivals: received +%u Tribe food Creature draft payout", (unsigned)m.value);
        }
        return;
    }
    if (subkind == SK_STAGE_CUSTOM) {
        FoodSyncMsg m;
        if (!read_food_sync(r, m))
            return;
        if (is_guest() && from == 0 && m.op == CustomOp::FoodTotal && m.player_id == my_id()) {
            // Pass 3 TC-09: Defer tribe_set_food / unlock_tool_local outside Present() with coalescing.
            queue_guest_food_total(m.value, m.tools_mask);
        } else if (is_guest() && from == 0 && m.op == CustomOp::Immunity && rivals::valid_player(m.player_id)) {
            double now = H ? H->time_seconds() : 0.0;
            bool was = is_player_immune(g_wipe[m.player_id], now);
            bool was_wiping = g_wipe[m.player_id].wiping;
            g_wipe[m.player_id].wiping = (m.tools_mask & 1u) != 0;
            g_wipe[m.player_id].immune_until = m.value > 0 ? (now + (double)m.value) : 0.0;
            // Pass 2 #303 P2 #2: Silence upbeat Tribal music on Guest when own Rivals tribe wipes.
            if (m.player_id == my_id() && !was_wiping && g_wipe[m.player_id].wiping)
                tribe::defeat_audio_guest_stop();
            // BUG-1608: local feed only (Host already broadcasts wipe/respawn globally; using C.notice here caused
            // every guest to echo "PvP shield for 5:00" back to Host & all other guests 3x).
            if (!was && m.value > 0 && S) {
                std::string who = m.player_id == my_id() ? std::string(i18n::tr("Your tribe"))
                                                         : (S->name_of(m.player_id) + i18n::tr("'s tribe"));
                local_notice(who + i18n::tr(" has a PvP shield for ") + fmt_mmss((double)m.value));
            }
        } else if (is_host() && from != 0 && m.op == CustomOp::BuyMember) {
            if (host_in_editor_tribe_rivals()) {
                host_queue_away_op(from, m.op, m.value);
            } else {
                PendingHostFactionOp op{};
                op.kind = HostDeferredKind::BuyMember;
                op.from = from;
                op.value = m.value;
                op.epoch = game::stage_epoch(modes::kTribe);
                queue_host_faction_op(op);
            }
        } else if (is_host() && from != 0 && m.op == CustomOp::SellTool && g_tribe_082_fix) {
            if (host_in_editor_tribe_rivals()) {
                host_queue_away_op(from, m.op, m.value);
            } else {
                PendingHostFactionOp op{};
                op.kind = HostDeferredKind::SellTool;
                op.from = from;
                op.value = m.value;
                op.epoch = game::stage_epoch(modes::kTribe);
                queue_host_faction_op(op);
            }
        } else if (is_host() && from != 0 && m.op == CustomOp::FoodDelta) {
            double now = H ? H->time_seconds() : 0.0;
            uint32_t cur_world = modes::current_world();
            if (host_in_editor_tribe_rivals()) {
                g_away_food_budget.begin_visit();
                g_host_away_food_until = now + 5.0;
                if (cur_world)
                    g_host_away_food_world = cur_world;
                host_queue_away_op(from, m.op, m.value);
            } else if (m.value < 0) {
                PendingHostFactionOp op{};
                op.kind = HostDeferredKind::FoodDelta;
                op.from = from;
                op.value = m.value;
                op.at = now;
                op.away_grace = false;
                op.epoch = game::stage_epoch(modes::kTribe);
                queue_host_faction_op(op);
            } else if (now <= g_host_away_food_until &&
                       (!g_host_away_food_world || !cur_world || g_host_away_food_world == cur_world)) {
                PendingHostFactionOp op{};
                op.kind = HostDeferredKind::FoodDelta;
                op.from = from;
                op.value = m.value;
                op.at = now;
                op.away_grace = true;
                op.epoch = game::stage_epoch(modes::kTribe);
                queue_host_faction_op(op);
            } else if (H && M) {
                H->log(M, SK_WARN,
                       "tribe_rivals: rejected positive FoodDelta (%+d) from player %u outside editor/grace window (H13-2)",
                       (int)m.value, (unsigned)from);
            }
        } else if (is_guest() && from == 0 && m.op == CustomOp::LocalHint && m.player_id == my_id()) {
            // BUG-1644 & GD-57 (BUG-1811): Per-player local hint sent by Host for PvP social/main-hut/protected-NPC feedback.
            if (m.value == 1)
                local_notice(i18n::tr(
                    "To ally with another player in Rivals, use the Rivals Diplomacy panel."));
            else if (m.value == 2)
                local_notice(i18n::tr("Rival main hut is protected from destruction (attacks raid food instead)."));
            else if (m.value == 3)
                local_notice(i18n::tr(
                    "Your protected NPC tribe is under attack! (50% damage reduction active)"));
        } else if (is_guest() && from == 0 && m.op == CustomOp::ChiefRespawn && rivals::valid_player(m.player_id)) {
            double now = H ? H->time_seconds() : 0.0;
            bool now_ko = (m.tools_mask & 1u) != 0 && m.value > 0;
            g_chief_ko_active[m.player_id] = now_ko;
            g_chief_ko_until[m.player_id] = now_ko ? (now + (double)m.value) : 0.0;
            // BUG-1608: local feed only + cooldown debounce so one guest's chieftain KO never broadcasts
            // "Your Chieftain was knocked out!" to Host/other guests or stacks repeated banners.
            auto act = decide_chief_ko_notice(g_chief_ko_notice, g_tribe_local_notices_fix, m.player_id == my_id(),
                                              now_ko, m.value, now);
            if (act == ChiefKoNoticeAction::KnockedOut)
                local_notice(std::string(i18n::tr("Your Chieftain was knocked out! Reviving in ")) +
                             fmt_mmss((double)m.value) + ".");
            else if (act == ChiefKoNoticeAction::Recovered)
                local_notice(i18n::tr("Your Chieftain has recovered!"));
        }
        return;
    }
}

static int live_tribe_members(void* t);

static int counted_tribe_members(void* t)
{
    if (!t)
        return 0;
    void* ch = skg::readable(t, 0x120) ? F<void*>(t, 0x11C) : nullptr;
    int n = 0;
    for (void* c : tribe::members(t)) {
        if (!c)
            continue;
        if (count_pop_member(game::is_dead(c), game::health(c), c == ch))
            n++;
    }
    return n;
}

// ---- Host guest baby purchase in own tribe (BUG-1580 / BUG-1620: 6/9/12 pop cap without guest food double-check) ----
bool can_local_buy_baby()
{
    if (!active())
        return true;
    void* mt = tribe_of_player(my_id());
    if (!mt)
        return false;
    if (g_tribe_guest_pop_cap_fix) {
        // BUG-1620: h_BabyBorn runs 5-8s AFTER Spore's Add Baby click (0x00CDC871) already deducted 10 food
        // locally; only gate on pop cap here and let host handle_guest_baby authoritatively check & deduct food.
        return can_guest_forward_baby(counted_tribe_members(mt), tribe_hut_tier(mt)).allowed;
    }
    int cur = std::max(live_tribe_members(mt), (int)tribe::members(mt).size());
    return can_spawn_tribe_baby(cur, tribe_hut_tier(mt), tribe_food(mt), 10).allowed;
}

void note_local_baby_click()
{
    if (!active() || !is_guest())
        return;
    double now = H ? H->time_seconds() : 0.0;
    g_guest_away_food.on_baby_click(now);
}

void note_local_baby_born()
{
    if (!active() || !is_guest())
        return;
    double now = H ? H->time_seconds() : 0.0;
    g_guest_away_food.consume_baby_born(now);
}

void request_away_baby_buy()
{
    if (!active() || !is_guest())
        return;
    double now = H ? H->time_seconds() : 0.0;
    if (void* mt = tribe_of_player(my_id())) {
        // H5-1: account for pending_baby_food across the 5-8 s incubation window when flushing positive
        // away food delta ahead of BuyMember so Host's g_away_ops credits gathered food before
        // handle_guest_baby verifies tribe_food(gt) >= 10 without double-charging or granting free babies.
        int32_t clamped = g_guest_away_food.on_away_baby_born(tribe_food(mt), now);
        if (clamped > 0) {
            net::Writer fw;
            write_food_sync(fw, {CustomOp::FoodDelta, my_id(), clamped, 0});
            rivals::send_faction_to(0, rivals::Stage::Tribe, wire::rivals_faction::SK_STAGE_CUSTOM, fw);
        }
    } else {
        g_guest_away_food.consume_baby_born(now);
        g_guest_away_food.away_buy_food += kTribeBabyFoodCost;
    }
    net::Writer w;
    write_food_sync(w, {CustomOp::BuyMember, my_id(), 0, 0});
    rivals::send_faction_to(0, rivals::Stage::Tribe, wire::rivals_faction::SK_STAGE_CUSTOM, w);
    if (H && M)
        H->log(M, SK_INFO,
               "tribe_rivals: guest queued away baby purchase (BuyMember, away_buy_food=%d, pending_baby_food=%d)",
               (int)g_guest_away_food.away_buy_food, (int)g_guest_away_food.pending_baby_food);
}

bool handle_guest_baby(uint8_t from, float /*x*/, float /*y*/, float /*z*/)
{
    if (!active() || !is_host() || from == 0 || !rivals::valid_player(from))
        return false;
    void* gt = tribe_of_player(from);
    if (!gt)
        return true; // swallow in rivals mode if guest tribe not assigned yet
    constexpr int32_t cost = 10;
    int cur_pop = g_tribe_guest_pop_cap_fix ? counted_tribe_members(gt)
                                            : std::max(live_tribe_members(gt), (int)tribe::members(gt).size());
    uint32_t tier = tribe_hut_tier(gt);
    auto chk = can_spawn_tribe_baby(cur_pop, tier, tribe_food(gt), cost);
    if (!chk.allowed) {
        if (std::strcmp(chk.reason, "pop_cap") == 0)
            g_babies_capped++;
        host_send_food(from, true); // sync/refund guest HUD if local deduct occurred
        if (H && M)
            H->log(M, SK_INFO,
                   "tribe_rivals: refused player %u baby in tribe %p (%s: pop=%d/%d tier=%u food=%d, BUG-1580)",
                   (unsigned)from, gt, chk.reason, cur_pop, chk.pop_cap, tier, tribe_food(gt));
        return true;
    }
    void* baby = tribe::spawn_member(gt, 0, from);
    if (baby) {
        tribe_add_food(gt, -cost);
        host_send_food(from, true);
        if (H && M)
            H->log(M, SK_INFO, "tribe_rivals: player %u bought baby in own tribe %p (pop=%d/%d, food now %d)",
                   (unsigned)from, gt, cur_pop + 1, chk.pop_cap, tribe_food(gt));
    } else if (H && M) {
        host_send_food(from, true);
        H->log(M, SK_WARN, "tribe_rivals: player %u baby spawn returned null in tribe %p (food kept at %d)",
               (unsigned)from, gt, tribe_food(gt));
    }
    return true;
}

int32_t player_food(uint8_t pid)
{
    void* t = tribe_of_player(pid);
    return t ? tribe_food(t) : 0;
}

bool spend_player_food(uint8_t pid, int32_t cost)
{
    if (!active() || !is_host() || cost <= 0)
        return true;
    void* t = tribe_of_player(pid);
    if (!t || tribe_food(t) < cost)
        return false;
    tribe_add_food(t, -cost);
    if (pid != 0)
        host_send_food(pid, true);
    return true;
}

void sync_player_food(uint8_t pid)
{
    if (!active() || !is_host() || pid == 0)
        return;
    host_send_food(pid, true);
}

// ---- BUG-1554: Native cRelationshipManager PvP War/Ally sync & Creature draft payout delivery ----
static void sync_pvp_native_relations()
{
    void* mgr = rel_mgr();
    if (!mgr || !o_ApplyRel)
        return;
    uint32_t pols[rivals::kMaxPlayers] = {};
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        void* pt = tribe_of_player((uint8_t)p);
        if (pt)
            pols[p] = tribe_pol(pt);
    }
    for (int i = 0; i < rivals::kMaxPlayers; i++) {
        if (!pols[i])
            continue;
        for (int j = i + 1; j < rivals::kMaxPlayers; j++) {
            if (!pols[j] || pols[i] == pols[j])
                continue;
            NpcRel want = pvp_npc_rel_for(rivals::relation((uint8_t)i, (uint8_t)j));
            apply_rel_internal(mgr, pols[i], pols[j], want);
            apply_rel_internal(mgr, pols[j], pols[i], want);
        }
    }
}

// ---- BUG-1564: Creature -> Tribe pack pet handoff ----
static std::vector<uint32_t> tribe_dom_pet_species(void* t)
{
    std::vector<uint32_t> out;
    if (!t || !skg::readable(t, 0x19D0))
        return out;
    void* dh = a_GetDomHerd ? thiscall<void*>(a_GetDomHerd, t) : F<void*>(t, 0x19CC);
    if (!dh || !skg::readable(dh, 0x48))
        return out;
    void** b = F<void**>(dh, 0x40);
    void** e = F<void**>(dh, 0x44);
    if (!b || e <= b || e - b > 32 || IsBadReadPtr(b, (size_t)((uint8_t*)e - (uint8_t*)b)))
        return out;
    for (void** p = b; p < e; ++p) {
        void* a = *p;
        if (!a || !game::listed(a, 0x18EB45Eu) || game::is_dead(a))
            continue;
        uint32_t sp = game::species_instance(a);
        if (sp != 0)
            out.push_back(sp);
    }
    return out;
}

static void* find_species_profile_for_pet(uint32_t sp_inst)
{
    if (!sp_inst)
        return nullptr;
    void* prof = game::species_by_key({sp_inst, 0x2B978C46u, 0x40626200u});
    if (prof && skg::readable(prof, kProfGenOff + 4))
        return prof;
    struct Q {
        uint32_t want;
        void* found = nullptr;
    } q{sp_inst, nullptr};
    game::for_each_object(
        [](void* a, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (noun != 0x18EB45Eu || !game::listed(a, 0x18EB45Eu))
                return true;
            if (game::species_instance(a) == q->want) {
                void* sp = game::species_profile(a);
                if (sp && skg::readable(sp, kProfGenOff + 4)) {
                    q->found = sp;
                    return false;
                }
            }
            return true;
        },
        &q);
    return q.found;
}

static void* find_wild_herd_of_species(void* prof)
{
    if (!prof)
        return nullptr;
    struct Q {
        void* prof;
        void* found = nullptr;
    } q{prof, nullptr};
    game::for_each_object(
        [](void* h, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (noun != game::kHerdNoun || !game::listed(h, game::kHerdNoun) || !skg::readable(h, 0x160))
                return true;
            if (F<uint32_t>(h, 0x88) == tribe::kDomesticatedArchetype ||
                F<int32_t>(h, 0x15C) == tribe::kDomesticatedPersonality ||
                F<uint32_t>(h, 0x88) == tribe::kEpicArchetype)
                return true;
            if (game::herd_species(h) == q->prof) {
                q->found = h;
                return false;
            }
            return true;
        },
        &q);
    return q.found;
}

static bool spawn_domesticated_pet_at(void* t, void* prof, int slot_idx)
{
    if (!t || !prof || !a_CreateHerd || !a_HerdEnable || !a_CreatureCreate || !skg::readable(t, 0x370))
        return false;
    if (!F<void*>(t, 0x2D4))
        return false; // cTribe_SetupDomesticatedHerd requires tribe+0x2D4
    net::Vec3 tp = tribe::tribe_pos(t);
    float len = std::sqrt(tp.x * tp.x + tp.y * tp.y + tp.z * tp.z);
    net::Vec3 up = len > 1.f ? net::Vec3{tp.x / len, tp.y / len, tp.z / len} : net::Vec3{0.f, 0.f, 1.f};
    net::Vec3 t1 = std::fabs(up.z) < 0.9f ? net::Vec3{up.y, -up.x, 0.f} : net::Vec3{0.f, up.z, -up.y};
    float l1 = std::sqrt(t1.x * t1.x + t1.y * t1.y + t1.z * t1.z);
    if (l1 > 1e-4f) {
        t1.x /= l1;
        t1.y /= l1;
        t1.z /= l1;
    }
    net::Vec3 t2{up.y * t1.z - up.z * t1.y, up.z * t1.x - up.x * t1.z, up.x * t1.y - up.y * t1.x};
    float ang = (float)slot_idx * 2.0943951f; // 120 deg apart around village
    float rad = 11.0f;
    float ca = std::cos(ang), sa = std::sin(ang);
    float pp[3] = {
        tp.x + (t1.x * ca + t2.x * sa) * rad,
        tp.y + (t1.y * ca + t2.y * sa) * rad,
        tp.z + (t1.z * ca + t2.z * sa) * rad,
    };
    void* nmgr = game::noun_manager();
    if (!nmgr)
        return false;
    bool temp_herd = false;
    void* donor = find_wild_herd_of_species(prof);
    if (!donor) {
        donor = thiscall<void*>(a_CreateHerd, nmgr, pp, prof, 0, false, 0, false);
        if (!donor)
            return false;
        temp_herd = true;
        thiscall<void>(a_HerdEnable, donor, true);
    }
    void* c = skg::cdecl_call<void*>(a_CreatureCreate, pp, prof, 1, donor, false, false);
    if (!c) {
        if (temp_herd)
            game::herd_quiet(donor);
        return false;
    }
    bool dom = tribe::domesticate_animal(c, t);
    if (temp_herd)
        game::herd_quiet(donor);
    if (!dom) {
        game::destroy_creature(c);
        return false;
    }
    return true;
}

static void host_spawn_pack_pets_for(uint8_t pid)
{
    if (!is_host() || !active() || !rivals::valid_player(pid) || world::cinematic_playing())
        return;
    std::string pkey = !g_slot_key[pid].empty() ? g_slot_key[pid] : player_stable_key(pid);
    if (!pkey.empty())
        g_pack_pets.restore_player(pid, pkey);
    void* t = tribe_of_player(pid);
    if (!t || g_pack_pets.spawned[pid])
        return;
    if (g_pack_pets.species[pid].empty())
        return; // keep unspawned until species exist or set_pack_pets is called
    auto existing = tribe_dom_pet_species(t);
    auto want = take_pack_pets_to_spawn(g_pack_pets, g_pack_pets_fix, true, pid, true, existing);
    if (want.empty())
        return;
    int slot = (int)existing.size();
    uint32_t made = 0;
    for (uint32_t sp_inst : want) {
        void* prof = find_species_profile_for_pet(sp_inst);
        if (!prof) {
            if (H && M)
                H->log(M, SK_INFO, "tribe_rivals: pack pet species %08X for player %u not loaded; skipping (BUG-1564)",
                       sp_inst, (unsigned)pid);
            continue;
        }
        if (spawn_domesticated_pet_at(t, prof, slot++)) {
            g_pack_pets_spawned++;
            made++;
        }
    }
    if (made && H && M)
        H->log(M, SK_INFO, "tribe_rivals: spawned %u domesticated Creature pack pet(s) for player %u at tribe %p (BUG-1564)",
               made, (unsigned)pid, t);
}

static void host_spawn_pack_pets()
{
    if (!g_pack_pets_fix || !is_host() || !active() || !S)
        return;
    for (const auto& pl : S->players())
        if (rivals::valid_player(pl.id))
            host_spawn_pack_pets_for(pl.id);
}

static void host_spawn_pack_pets_task(void*)
{
    g_pack_pets_queued = false;
    if (!g_pack_pets_fix || !is_host() || !active() || !S || world::cinematic_playing() || world::save_busy())
        return;
    host_spawn_pack_pets();
}

static void queue_host_spawn_pack_pets(double now)
{
    if (!H || g_pack_pets_queued || !g_pack_pets_fix || !is_host() || !active() || !S)
        return;
    if (now - g_last_pack_pet_q < 0.5)
        return;
    bool any_pending = false;
    for (const auto& pl : S->players()) {
        if (rivals::valid_player(pl.id) && !g_pack_pets.spawned[pl.id] && tribe_of_player(pl.id)) {
            any_pending = true;
            break;
        }
    }
    if (!any_pending)
        return;
    g_last_pack_pet_q = now;
    g_pack_pets_queued = true;
    H->run_outside_frame(host_spawn_pack_pets_task, nullptr);
}

static void host_deliver_creature_payouts()
{
    // H16-3: Deliver pending Creature-stage draft payouts whenever Host is in Tribe stage,
    // even if Tribe stage is configured as Together (not only when tribe_rivals::active()).
    if (!is_host() || !S || !S->connected() || game::mode_id() != modes::kTribe ||
        rivals::draft_state().active || world::cinematic_playing())
        return;
    bool riv = active();
    for (uint8_t pid = 0; pid < rivals::kMaxPlayers; pid++) {
        void* pt = riv ? tribe_of_player(pid) : tribe::player_tribe();
        if (!pt)
            continue;
        int32_t raw = rivals::take_pending_draft_payout_for(rivals::Stage::Creature, pid);
        int32_t food = creature_draft_payout_food(raw);
        if (food <= 0)
            continue;
        tribe_add_food(pt, food);
        g_draft_payouts_applied++;
        if (riv) {
            if (pid == 0) {
                char b[160];
                snprintf(b, sizeof b, i18n::tr("Creature draft payout: +%d food!"), (int)food);
                local_notice(b);
            } else {
                host_send_food(pid, true);
                net::Writer w;
                write_draft_apply(w, {pid, DraftApplyKind::Payout, (uint32_t)food});
                rivals::send_faction_to(pid, rivals::Stage::Tribe, wire::rivals_faction::SK_DRAFT_APPLY, w);
            }
        } else if (tribe::C.notice) {
            std::string who = S->name_of(pid);
            char b[200];
            snprintf(b, sizeof b, i18n::tr("Creature draft payout (%s): +%d food!"), who.c_str(), (int)food);
            tribe::C.notice(b);
        }
        if (H && M)
            H->log(M, SK_INFO,
                   "tribe_rivals: delivered +%d Tribe food Creature draft payout to player %u (rivals=%d, food now %d)",
                   (int)food, (unsigned)pid, (int)riv, tribe_food(pt));
    }
}

// ---- Host tick: R2 takeover, species swap, R4 NPC relations, 11.5 stage end ----
static bool host_has_connected_guest()
{
    if (!S)
        return false;
    for (const auto& pl : S->players())
        if (pl.id != 0 && rivals::valid_player(pl.id))
            return true;
    return false;
}

#endif // !TRIBE_RIVALS_TEST_ONLY

static void record_stored_assign(const std::string& pkey, uint32_t pol, const net::Vec3& pos)
{
    if (pkey.empty())
        return;
    bool updated = false;
    for (auto it = g_stored_assign.begin(); it != g_stored_assign.end();) {
        if (it->key == pkey) {
            if (!updated) {
                it->pol = pol;
                it->x = pos.x;
                it->y = pos.y;
                it->z = pos.z;
                updated = true;
                ++it;
            } else {
                it = g_stored_assign.erase(it);
            }
        } else {
            ++it;
        }
    }
    if (!updated)
        g_stored_assign.push_back({pkey, pol, pos.x, pos.y, pos.z});
}

static bool assign_guest_tribe_from_sites(uint8_t pid, const std::string& pkey, void* pt, const net::Vec3& hp,
                                          const std::vector<void*>& ts, const std::vector<TribeSite>& sites,
                                          double now, OwnedTribe& ot, bool& need_guest_tribe, bool& reclaimed)
{
    // BUG-2173: Reclaim by stable key first; otherwise pick strictly from unreserved sites even when
    // g_auto_form_count >= 6, surfacing a waiting state whenever no free village remains.
    const VillagePickResult pick =
        select_guest_tribe_site(sites, g_stored_assign, pkey, hp.x, hp.y, hp.z, rivals::base_distance());
    reclaimed = pick.reclaimed;
    if (pick.site_index < 0 || pick.site_index >= (int)ts.size()) {
        const bool was_waiting = pid < rivals::kMaxPlayers && g_waiting_village[pid];
        if (pid < rivals::kMaxPlayers)
            g_waiting_village[pid] = true;
        need_guest_tribe = true;
        if (!was_waiting && g_auto_form_count >= 6 && H && M)
            H->log(M, SK_INFO,
                   "tribe_rivals: player %u waiting for a free village (auto_form=%u, reserved_blocked=%d, BUG-2173)",
                   (unsigned)pid, g_auto_form_count, (int)pick.reserved_blocked);
        return false;
    }
    void* picked = ts[pick.site_index];
    if (pid < rivals::kMaxPlayers)
        g_waiting_village[pid] = false;
    ot = OwnedTribe{};
    ot.ptr = picked;
    ot.serial = game::object_serial(picked);
    ot.pol = tribe_pol(picked);
    ot.pos = tribe::tribe_pos(picked);
    g_slot_key[pid] = pkey;
    arm_wipe_grace(g_wipe[pid], now); // BUG-1684: 10s grace after assignment / mode-switch / editor return
    // H2-3: restore stashed NPC relations and pack pets by stable key (if rejoining); newcomer gets clean slot.
    g_npc_rels.restore_player(pid, pkey);
    g_pack_pets.restore_player(pid, pkey);
    record_stored_assign(pkey, ot.pol, ot.pos); // BUG-1580: persist immediately on assignment
    // RTS-04: preserve reclaimed tribe's saved food; only normalize food and hut tier on fresh takeover.
    if (!reclaimed) {
        int32_t target_food = starting_rival_food(tribe_food(picked), tribe_food(pt), g_tribe_polish_fix);
        if (target_food != tribe_food(picked))
            tribe_set_food(picked, target_food);
        // EXP-02: normalize fresh NPC takeover hut tier (+0x38) down to initial tier 0 (pop cap 6) so
        // 3rd/4th players do not start at tier 1 / cap 9.
        sync_tribe_hut_tier(picked, pid, 0, false, true);
    }
    return true;
}

static void preserve_leaving_guest_village(uint8_t pid, const std::string& pkey)
{
    if (pid < 1 || pid >= rivals::kMaxPlayers)
        return;
    const bool withhold_temp = g_adopt_rebind_pending[pid];
    g_adopt_rebind_pending[pid] = false;
    auto& ot = g_owned[pid];
    // BUG-2168: if the guest disconnects before rebinding from a temporary village to their adopted source village,
    // withhold the temporary village and temporary live relations/pets so the adopted source claim stays intact.
    if (!withhold_temp && is_host() && ot.ptr && tribe_alive(ot.ptr, ot.serial) && !pkey.empty()) {
        record_stored_assign(pkey, tribe_pol(ot.ptr), tribe::tribe_pos(ot.ptr));
        if (H && M)
            H->log(M, SK_INFO, "tribe_rivals: preserved tribe pol=%08X for disconnected player %u (key=%s, RTS-03)",
                   tribe_pol(ot.ptr), (unsigned)pid, pkey.c_str());
    }
    const std::string stash_key = withhold_temp ? std::string() : pkey;
    g_npc_rels.stash_player(pid, stash_key);
    g_pack_pets.stash_player(pid, stash_key);
}

// BUG-2168: Safely rebind a live guest holding a temporary village onto its adopted source village once that
// source village is eligible. Returns true when rebind completed; returns false (keeping the temporary village
// withheld from saves) if the adopted source village cannot yet be safely assigned.
static bool try_rebind_adopted_village(uint8_t pid, const std::string& pkey, void* pt, const net::Vec3& hp,
                                       const std::vector<void*>& ts, const std::vector<TribeSite>& sites, double now,
                                       OwnedTribe& ot, bool& need_guest_tribe, bool& reclaimed)
{
    if (pid < 1 || pid >= rivals::kMaxPlayers || !g_adopt_rebind_pending[pid])
        return false;
    if (find_eligible_persisted_tribe(sites, g_stored_assign, pkey) < 0)
        return false;
    // Clear temporary slot state without overwriting the adopted offline relations/pets stashed under `pkey`.
    g_npc_rels.stash_player(pid, "");
    g_pack_pets.stash_player(pid, "");
    ot = OwnedTribe{};
    g_adopt_rebind_pending[pid] = false;
    return assign_guest_tribe_from_sites(pid, pkey, pt, hp, ts, sites, now, ot, need_guest_tribe, reclaimed);
}

#ifndef TRIBE_RIVALS_TEST_ONLY

static void stash_left_species_slot(void* ptr, uint32_t serial, uint32_t pol, bool swapped,
                                    const creations::Key& orig_key, const uint32_t swapped_key[3])
{
    if (!swapped || !orig_key.instance || !pol)
        return;
    auto it = g_left_species_slots.find(pol);
    if (it == g_left_species_slots.end()) {
        LeftSpeciesSlot ls;
        ls.ptr = ptr;
        ls.serial = serial;
        ls.orig_slot_key = orig_key;
        memcpy(ls.swapped_key, swapped_key, 12);
        g_left_species_slots[pol] = ls;
    } else {
        it->second.ptr = ptr;
        it->second.serial = serial;
        memcpy(it->second.swapped_key, swapped_key, 12);
    }
}

static void host_try_auto_form_npc(double now, const char* reason)
{
    if (!host_has_connected_guest())
        return; // BUG-1580: never auto-form extra tribes while solo
    if (now - g_last_auto_form < 2.0 || g_auto_form_count >= 6)
        return;
    if (!tribe::a_NpcCtrl || !tribe::o_Form)
        return;
    void* ctrl = skg::cdecl_call<void*>(tribe::a_NpcCtrl);
    if (!ctrl)
        return;
    g_last_auto_form = now;
    // RTS-01 / BUG-1580: route through tribe::form_npc_tribe so species_holds is freshly checked,
    // form_last_species() handles exhausted 4-species planets (4p Tribe Rivals), and the cache is
    // dropped after forming (preventing 0x406EFF OOB crash). Verify real tribe list growth.
    size_t before = tribe::all_tribes().size();
    void* made = tribe::form_npc_tribe(ctrl, 0);
    size_t after = tribe::all_tribes().size();
    bool al = ((uintptr_t)made & 0xFFu) != 0;
    if (npc_tribe_formed(before, after)) {
        g_auto_form_count++;
        if (H && M)
            H->log(M, SK_INFO, "tribe_rivals: auto-formed NPC tribe (%s, al=%d, total_auto=%u, tribes=%u->%u, BUG-1580)",
                   reason, (int)al, g_auto_form_count, (unsigned)before, (unsigned)after);
    } else if (H && M) {
        H->log(M, SK_INFO, "tribe_rivals: o_Form did not grow tribe list (%s, raw=%p al=%d, tribes=%u, BUG-1580)",
               reason, made, (int)al, (unsigned)after);
    }
}

static void host_ensure_assignments(double now)
{
    void* pt = tribe::player_tribe();
    if (!pt || !S)
        return;
    // Host always owns player_tribe()
    if (!g_owned[0].ptr || !tribe_alive(g_owned[0].ptr, g_owned[0].serial))
        arm_wipe_grace(g_wipe[0], now); // BUG-1684: post-assignment / editor-return grace
    g_owned[0].ptr = pt;
    g_owned[0].serial = game::object_serial(pt);
    g_owned[0].pol = tribe_pol(pt);
    g_owned[0].pos = tribe::tribe_pos(pt);

    auto ts = tribe::all_tribes();
    net::Vec3 hp = g_owned[0].pos;
    bool changed = false;
    bool need_guest_tribe = false;
    bool has_guest = false;

    for (const auto& pl : S->players()) {
        uint8_t pid = pl.id;
        if (pid == 0 || !rivals::valid_player(pid))
            continue;
        has_guest = true;
        auto& ot = g_owned[pid];
        std::string pkey = player_stable_key(pid);
        // RTS-03 / H2-3: verify slot key ownership so a newcomer reusing a freed pid never steals a leaving
        // player's tribe, NPC conquered/allied relations, hut tier, or pack pets.
        if (!g_slot_key[pid].empty() && !pkey.empty() && g_slot_key[pid] != pkey) {
            preserve_leaving_guest_village(pid, g_slot_key[pid]);
            ot = OwnedTribe{};
            g_slot_key[pid].clear();
            g_waiting_village[pid] = false;
            g_wipe[pid] = PlayerWipeState{};
            g_chief_ko_active[pid] = false;
            g_chief_ko_until[pid] = 0.0;
            g_last_raid_at[pid] = -100.0;
            g_last_sub_count[pid] = 0;
            g_sub_reached_at[pid] = 1e18;
            clear_slot_activity(pid);
            changed = true;
        }
        auto build_sites = [&]() {
            std::vector<TribeSite> sites;
            sites.reserve(ts.size());
            for (void* t : ts) {
                net::Vec3 p = tribe::tribe_pos(t);
                float hut_hp = 0.0f;
                bool live_hut = tribe_has_live_hut(t, &hut_hp);
                sites.push_back({tribe_pol(t), p.x, p.y, p.z, t == pt, tribe_conquered(t), is_player_owned_tribe(t),
                                 live_hut, hut_hp});
                if (is_eligible_rival_tribe(sites.back()))
                    sites.back().population = counted_tribe_members(t);
            }
            return sites;
        };
        bool reclaimed = false;
        if (g_adopt_rebind_pending[pid]) {
            // BUG-2168: Rebind from temporary village to adopted source village as soon as it is eligible;
            // until then, withhold the temporary village from record_stored_assign / saves.
            std::vector<TribeSite> sites = build_sites();
            if (find_eligible_persisted_tribe(sites, g_stored_assign, pkey) < 0)
                continue;
            stash_left_species_slot(ot.ptr, ot.serial, ot.pol, ot.species_swapped, ot.orig_slot_key, ot.swapped_key);
            if (!try_rebind_adopted_village(pid, pkey, pt, hp, ts, sites, now, ot, need_guest_tribe, reclaimed))
                continue;
        } else {
            if (ot.ptr && tribe_alive(ot.ptr, ot.serial) && !tribe_conquered(ot.ptr) && tribe_has_live_hut(ot.ptr)) {
                g_waiting_village[pid] = false;
                ot.pol = tribe_pol(ot.ptr);
                ot.pos = tribe::tribe_pos(ot.ptr);
                if (g_slot_key[pid].empty() && !pkey.empty()) {
                    g_slot_key[pid] = pkey;
                    if (g_npc_rels.restore_player(pid, pkey))
                        changed = true;
                    g_pack_pets.restore_player(pid, pkey);
                }
                record_stored_assign(pkey, ot.pol, ot.pos);
                // BUG-1580: Always check species sync: retries post-cinematic member swaps AND re-swaps on species change.
                creations::Key lk = species::key(pid, species::Stage::Tribe);
                if (void* prof = species_profile_of(lk)) {
                    if (swap_tribe_species(ot, prof))
                        changed = true;
                }
                continue;
            }
            // Build eligible site list excluding host, conquered, already-taken, and destroyed/dead-hut tribes (BUG-1580).
            std::vector<TribeSite> sites = build_sites();
            if (!assign_guest_tribe_from_sites(pid, pkey, pt, hp, ts, sites, now, ot, need_guest_tribe, reclaimed))
                continue;
        }
        void* picked = ot.ptr;
        creations::Key lk = species::key(pid, species::Stage::Tribe);
        if (void* prof = species_profile_of(lk))
            swap_tribe_species(ot, prof);
        // Pass 2 #302 P1 #22: Spawn 3D cTotemPole (+0x19D0) on assigned Rivals Guest village.
        (void)tribe::ensure_tribe_totem_pole(picked);
        // Remove taken-over tribe from NPC relations table and sync PvP diplomacy immediately
        g_npc_rels.forget_npc(ot.pol);
        g_guest_gift_decay.clear_npc(ot.pol);
        g_known_living_npcs.erase(ot.pol);
        g_npc_inf_limiter.forget_npc(ot.pol);
        sync_pvp_native_relations();
        refresh_known_living_npcs();
        changed = true;
        if (H && M)
            H->log(M, SK_INFO, "tribe_rivals: %s NPC tribe %p (pol %08X) to player %u (dist=%s)",
                   reclaimed ? "reclaimed" : "assigned", picked, ot.pol, (unsigned)pid,
                   rivals::distance_name(rivals::base_distance()));
    }
    // Fresh Tribe planets start with only 1 NPC tribe; once guests take it over (R7 inviolable), spawn extra tribes
    // so 3-4 players each get a village AND at least 2 non-player NPC tribes exist for stage progression.
    int total_npcs = 0;
    for (void* t : ts) {
        if (t && t != pt && !is_player_owned_tribe(t) && !is_reserved_tribe(t) && !tribe_conquered(t) &&
            tribe_has_live_hut(t))
            total_npcs++;
    }
    if (should_auto_form_npc(has_guest, g_auto_form_count, now, g_last_auto_form, need_guest_tribe, total_npcs,
                             g_stage_won_reported, g_race_end_handled)) {
        host_try_auto_form_npc(now, need_guest_tribe ? "guest_tribe" : "free_npc_reserve");
    }
    if (changed || now - g_last_assign_tx >= 3.0) {
        g_last_assign_tx = now;
        host_broadcast_assign();
        if (changed)
            host_sync_npc_rels_to_guests(); // EXP-01: immediately refresh guest NPC lists after assignment change
    }
}

static void host_ensure_assignments_task(void*)
{
    g_host_assign_queued = false;
    if (!H || !is_host() || !active() || world::cinematic_playing() || world::save_busy())
        return;
    host_ensure_assignments(H->time_seconds());
}

static void queue_host_ensure_assignments(double now)
{
    if (!H || g_host_assign_queued || !is_host() || !active() || !S)
        return;
    bool urgent = !g_owned[0].ptr || !tribe_alive(g_owned[0].ptr, g_owned[0].serial);
    if (!urgent) {
        for (const auto& pl : S->players()) {
            if (pl.id != 0 && rivals::valid_player(pl.id)) {
                const auto& ot = g_owned[pl.id];
                if (!ot.ptr || !tribe_alive(ot.ptr, ot.serial)) {
                    urgent = true;
                    break;
                }
            }
        }
    }
    if (!urgent && now - g_last_assign_q < 0.25)
        return;
    g_last_assign_q = now;
    g_host_assign_queued = true;
    H->run_outside_frame(host_ensure_assignments_task, nullptr);
}

static bool scan_npc_conquered_state(uint32_t np, bool is_conquered, bool& rels_changed, bool* credited_host_out);

static void host_eval_tick(double now)
{
    if (now - g_last_eval_at < 1.0)
        return;
    g_last_eval_at = now;
    if (!S)
        return;
    sync_pvp_native_relations();
    bool rels_changed = false;
    // BUG-2152: Restore any offline/persisted NPC relations for connected guests before scanning progress,
    // even if host_ensure_assignments is still waiting for the post-load settle window.
    for (const auto& pl : S->players()) {
        uint8_t pid = pl.id;
        if (pid == 0 || !rivals::valid_player(pid) || g_adopt_rebind_pending[pid])
            continue;
        std::string pkey = player_stable_key(pid);
        if (!pkey.empty() && (g_slot_key[pid].empty() || g_slot_key[pid] == pkey)) {
            if (g_npc_rels.restore_player(pid, pkey)) {
                if (g_slot_key[pid].empty()) {
                    g_slot_key[pid] = pkey;
                    g_pack_pets.restore_player(pid, pkey);
                }
                rels_changed = true;
            }
        }
    }
    void* mgr = rel_mgr();
    auto ts = tribe::all_tribes();
    std::vector<uint32_t> npc_pols;
    std::set<uint32_t> live_npcs;
    for (void* t : ts) {
        if (is_player_owned_tribe(t) || is_reserved_tribe(t))
            continue;
        uint32_t np = tribe_pol(t);
        if (!np)
            continue;
        npc_pols.push_back(np);
        // Sync live game state for all players if conquered or relation changed natively to Allied (BUG-1587 / BUG-2152)
        bool credited_host = false;
        if (scan_npc_conquered_state(np, tribe_conquered(t), rels_changed, &credited_host)) {
            if (credited_host) {
                note_subjugation_time(0);
                maybe_award_npc_chronicle_points(0, np, true); // GD-43
                if (wipe_recovery_active() && break_immunity_on_attack(g_wipe[0], now)) { // GD-10
                    g_immune_broken++;
                    host_broadcast_immunity(0, now);
                    if (tribe::C.notice && S)
                        tribe::C.notice(S->name_of(0) +
                                        i18n::tr(" conquered a tribe: PvP shield ended early!"));
                }
            }
        } else {
            if (!g_npc_rels.is_conquered_by_any(np))
                live_npcs.insert(np);
            if (mgr && !g_in_internal_rel && !g_npc_rels.is_conquered_by_any(np)) {
                int max_p = g_tribe_alliance_sync_fix ? rivals::kMaxPlayers : 1;
                for (int p = 0; p < max_p; p++) {
                    if (!g_owned[p].pol)
                        continue;
                    NpcRel cur = g_npc_rels.get((uint8_t)p, np);
                    if (cur == NpcRel::Conquered)
                        continue;
                    int lvl = rel_level_of(mgr, rel_value(mgr, np, g_owned[p].pol));
                    NpcRel live = rel_from_game_level(lvl, false);
                    // Sync both native Allied promotion and negative relation drops (BUG-1587 / BUG-1776 TRIBE-06)
                    if (should_sync_npc_rel_level(cur, live, false, false)) {
                        g_npc_rels.set((uint8_t)p, np, live);
                        if (cur != NpcRel::Allied && live == NpcRel::Allied) {
                            note_subjugation_time((uint8_t)p);
                            maybe_award_npc_chronicle_points((uint8_t)p, np, false); // GD-43
                            if (p != 0) {
                                history::record_tribe_outcome((uint8_t)p, true);
                                host_grant_npc_tools_to_guest((uint8_t)p, t); // P1-23
                                queue_guest_totem_segment((uint8_t)p, t, false); // Pass 2 #346 #2: defer outside Present()
                            }
                        }
                        rels_changed = true;
                    }
                }
            }
        }
    }
    g_known_living_npcs.swap(live_npcs);
    if (rels_changed && g_tribe_alliance_sync_fix)
        host_sync_npc_rels_to_guests();
    bool present[rivals::kMaxPlayers] = {};
    for (const auto& pl : S->players())
        if (rivals::valid_player(pl.id))
            present[pl.id] = true;

    // GD-12 (BUG-1811): Build fair tie-break metrics (Conquests -> Food -> Population -> earliest timestamp)
    // and prevent premature 1-NPC stage wins while replacement NPCs can still auto-form.
    StageTieMetrics tm;
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        if (!present[p])
            continue;
        void* pt = tribe_of_player((uint8_t)p);
        tm.food[p] = pt ? tribe_food(pt) : 0;
        tm.pop[p] = pt ? (int32_t)tribe::members(pt).size() : 0;
        tm.reached_at[p] = g_sub_reached_at[p];
    }
    int min_npcs = (g_auto_form_count >= 6) ? 1 : 2;
    auto ev = evaluate_stage_end(npc_pols, present, g_npc_rels, &tm, min_npcs);
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        if (!present[p])
            continue;
        if (ev.subjugated[p] > g_last_sub_count[p] && g_sub_reached_at[p] >= 1e17)
            g_sub_reached_at[p] = now;
        else if (ev.subjugated[p] == 0)
            g_sub_reached_at[p] = 1e18;
        g_last_sub_count[p] = ev.subjugated[p];
    }
    g_last_npc_count = (uint32_t)ev.total_npc;
    g_last_win_needed = ev.win_needed;

    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        if (!present[p])
            continue;
        void* pt = tribe_of_player((uint8_t)p);
        if (pt) {
            sync_tribe_hut_tier(pt, (uint8_t)p, ev.subjugated[p], false);
            if (p == 0)
                queue_host_hud_sync(); // defer HUD & Outfitter property mutations outside Present()
        }
        rivals::PlayerProgress prog;
        prog.player_id = (uint8_t)p;
        prog.present = true;
        prog.primary = (float)ev.subjugated[p];
        prog.secondary = (float)(pt ? tribe_food(pt) : 0);
        prog.stat_a = (uint16_t)(pt ? tribe::members(pt).size() : 0);
        prog.stat_b = (uint16_t)ev.total_npc;
        prog.extra = (float)ev.win_needed;
        rivals::set_player_progress((uint8_t)p, prog);
        if (g_stage_won_reported && ev.subjugated[p] >= ev.win_needed)
            rivals::report_stage_complete((uint8_t)p);
    }
    if (ev.winner != 255 && !g_stage_won_reported) {
        g_stage_won_reported = true;
        rivals::report_stage_complete(ev.winner);
    }
}

#endif // !TRIBE_RIVALS_TEST_ONLY

#if !defined(TRIBE_RIVALS_TEST_ONLY) || defined(TRIBE_RIVALS_STORE_TEST_ONLY)

// ---- Persistence (store.cpp "tribe.rivals" v2 & "tribe.rivals.progress" v1; reads legacy v1/v2 cleanly) ----
static void resolve_live_slot_keys(std::string (&keys)[rivals::kMaxPlayers])
{
    keys[0] = store::key_of(0);
    if (keys[0].empty())
        keys[0] = "host";
    for (int p = 1; p < rivals::kMaxPlayers; p++) {
        if (!g_slot_key[p].empty()) {
            keys[p] = g_slot_key[p];
        } else if (g_owned[p].ptr && tribe_alive(g_owned[p].ptr, g_owned[p].serial)) {
            keys[p] = store::key_of((uint8_t)p);
        } else {
            keys[p].clear();
        }
    }
}

// BUG-2152: Reconcile a scanned NPC tribe's conquered flag against restored ownership and prior live observations.
// Returns true if the NPC is conquered (already owned, credited to host via live fallback, or marked unowned ruin).
static bool scan_npc_conquered_state(uint32_t np, bool is_conquered, bool& rels_changed,
                                     bool* credited_host_out = nullptr)
{
    if (credited_host_out)
        *credited_host_out = false;
    if (!np)
        return false;
    if (!is_conquered) {
        if (g_restored_conquests.erase(np) > 0) {
            g_npc_rels.forget_npc(np);
            rels_changed = true;
        }
        return false;
    }
    g_restored_conquests.erase(np);
    const ConqueredScanAction act = classify_conquered_npc_scan(np, g_npc_rels, g_known_living_npcs.count(np) != 0);
    if (act == ConqueredScanAction::CreditHost) {
        g_npc_rels.mark_conquered(0, np);
        rels_changed = true;
        if (credited_host_out)
            *credited_host_out = true;
    } else if (act == ConqueredScanAction::MarkUnownedRuin) {
        g_npc_rels.mark_unowned_conquered(np);
        rels_changed = true;
    }
    return true;
}

static void store_load_if_opened()
{
    pstore::Store* w = store::world();
    uint32_t ser = store::serial();
    if (!w || ser == g_store_serial)
        return;
    g_store_serial = ser;
    g_starter_tools.load(*w);
    g_stored_assign.clear();
    if (const pstore::Record* rec = w->get_world("tribe.rivals"))
        decode_stored_tribe_claims(*rec, g_stored_assign);
    if (!g_progress_world.empty() && g_progress_world != w->world) {
        g_npc_rels.clear();
        g_chronicle_npc_awarded.clear();
        g_restored_conquests.clear();
    }
    g_progress_world = w->world;
    if (const pstore::Record* prec = w->get_world(kTribeProgressRecord)) {
        StoredTribeProgress prog;
        if (decode_stored_tribe_progress(*prec, prog)) {
            std::string slot_keys[rivals::kMaxPlayers];
            resolve_live_slot_keys(slot_keys);
            restore_stored_tribe_progress(prog, g_npc_rels, slot_keys, g_adopt_rebind_pending,
                                          g_chronicle_npc_awarded, &g_restored_conquests);
        }
    }
}

static void store_save(pstore::Store& st, int64_t now)
{
    // BUG-2005: Save & Quit can flush the world store after mode_id() has already transitioned away from kTribe.
    std::string slot_keys[rivals::kMaxPlayers];
    resolve_live_slot_keys(slot_keys);
    StoredTribeProgress progress =
        collect_stored_tribe_progress(g_npc_rels, slot_keys, g_adopt_rebind_pending, g_chronicle_npc_awarded);
    bool has_state = g_starter_tools.pair || !g_stored_assign.empty() || !progress.empty();
    for (int p = 1; !has_state && p < rivals::kMaxPlayers; p++)
        has_state = (g_owned[p].ptr != nullptr);
    if (!g_rivals_tribe_fix || !g_store_serial || g_store_serial != store::serial() || &st != store::world() ||
        !is_host() || !rivals::enabled() || !rivals::stage_is_rivals(rivals::Stage::Tribe) ||
        (!active() && !has_state))
        return;
    g_starter_tools.save(st);
    // Update stored assignments from live owned tribes, while preserving offline players' persisted assignments
    // and withholding any live temporary village pending adopt rebind (BUG-2168).
    for (int p = 1; p < rivals::kMaxPlayers; p++) {
        if (g_adopt_rebind_pending[p])
            continue;
        if (!g_owned[p].ptr || !tribe_alive(g_owned[p].ptr, g_owned[p].serial))
            continue;
        std::string k = store::key_of((uint8_t)p);
        if (k.empty())
            continue;
        net::Vec3 pos = tribe::tribe_pos(g_owned[p].ptr);
        record_stored_assign(k, tribe_pol(g_owned[p].ptr), pos);
    }
    std::vector<std::string> owners;
    if (!g_stored_assign.empty()) {
        auto blob = encode_stored_tribe_claims(g_stored_assign, &owners);
        auto wr = st.put_world_checked("tribe.rivals", 2, std::move(blob));
        if (wr == pstore::Store::PutStatus::Invalid || wr == pstore::Store::PutStatus::TooLarge) {
            st.fail_collection("tribe.rivals world record exceeds store limits");
            return;
        }
    }
    if (!progress.empty()) {
        const pstore::Record* cur_p = st.get_world(kTribeProgressRecord);
        if (!cur_p || cur_p->ver == kTribeProgressVer) {
            auto pblob = encode_stored_tribe_progress(progress, &owners);
            auto pwr = st.put_world_checked(kTribeProgressRecord, kTribeProgressVer, std::move(pblob));
            if (pwr == pstore::Store::PutStatus::Invalid || pwr == pstore::Store::PutStatus::TooLarge) {
                st.fail_collection("tribe.rivals.progress world record exceeds store limits");
                return;
            }
        }
    }
    if (!g_stored_assign.empty() || !progress.empty())
        store::mark_owners(st, "tribe.rivals.owner", owners, now);
}

// BUG-2140 / BUG-2168 / BUG-2152: Pre-commit staging hook that resolves source village precedence and migrates
// persisted conquest ownership and Chronicle NPC awards in the candidate snapshot before disk persistence.
static bool store_stage_adopt(pstore::Store& st, const std::string& from, const std::string& to, int64_t now)
{
    if (!g_rivals_tribe_fix)
        return true;
    std::vector<StoredAssign> staged_claims;
    if (const pstore::Record* rec = st.get_world("tribe.rivals"))
        decode_stored_tribe_claims(*rec, staged_claims);
    else if (g_store_serial && g_store_serial == store::serial() && !g_stored_assign.empty())
        staged_claims = g_stored_assign;
    const bool claims_changed = adopt_stored_tribe_claims(staged_claims, from, to);

    StoredTribeProgress staged_progress;
    const pstore::Record* prec = st.get_world(kTribeProgressRecord);
    const bool can_write_progress = (!prec || prec->ver == kTribeProgressVer);
    if (prec && prec->ver == kTribeProgressVer) {
        decode_stored_tribe_progress(*prec, staged_progress);
    } else if (!prec && g_store_serial && g_store_serial == store::serial()) {
        std::string slot_keys[rivals::kMaxPlayers];
        resolve_live_slot_keys(slot_keys);
        staged_progress =
            collect_stored_tribe_progress(g_npc_rels, slot_keys, g_adopt_rebind_pending, g_chronicle_npc_awarded);
    }
    const bool progress_changed = can_write_progress && adopt_stored_tribe_progress(staged_progress, from, to);
    if (!claims_changed && !progress_changed)
        return true;

    std::vector<std::string> owners;
    if (claims_changed) {
        auto blob = encode_stored_tribe_claims(staged_claims, &owners);
        auto wr = st.put_world_checked("tribe.rivals", 2, std::move(blob));
        if (wr == pstore::Store::PutStatus::Invalid || wr == pstore::Store::PutStatus::TooLarge) {
            st.fail_collection("tribe.rivals world record exceeds store limits during adopt");
            return false;
        }
    } else {
        for (const auto& sa : staged_claims)
            if (!sa.key.empty() && sa.key != "host")
                owners.push_back(sa.key);
    }
    if (progress_changed) {
        auto pblob = encode_stored_tribe_progress(staged_progress, &owners);
        auto pwr = st.put_world_checked(kTribeProgressRecord, kTribeProgressVer, std::move(pblob));
        if (pwr == pstore::Store::PutStatus::Invalid || pwr == pstore::Store::PutStatus::TooLarge) {
            st.fail_collection("tribe.rivals.progress world record exceeds store limits during adopt");
            return false;
        }
    } else {
        for (const auto& c : staged_progress.conquests)
            if (!c.key.empty() && c.key != "host")
                owners.push_back(c.key);
        for (const auto& a : staged_progress.awards)
            if (!a.key.empty() && a.key != "host")
                owners.push_back(a.key);
    }
    store::mark_owners(st, "tribe.rivals.owner", owners, now);
    return true;
}

static void store_adopt(const std::string& from, const std::string& to)
{
    // BUG-2168: Resolve village conflict canonically in both key orders so the source village wins over
    // any provisional target claim and leaves exactly one claim for `to`.
    StoredAssign adopted{};
    const bool moved_claim = adopt_stored_tribe_claims(g_stored_assign, from, to, &adopted);
    for (int i = 0; i < rivals::kMaxPlayers; i++)
        if (g_slot_key[i] == from)
            g_slot_key[i] = to;
    if (moved_claim) {
        for (int p = 1; p < rivals::kMaxPlayers; p++) {
            if (!g_owned[p].ptr || !tribe_alive(g_owned[p].ptr, g_owned[p].serial))
                continue;
            const std::string live_k = store::key_of((uint8_t)p);
            if (g_slot_key[p] != to && live_k != to)
                continue;
            const uint32_t live_pol = tribe_pol(g_owned[p].ptr);
            const net::Vec3 live_pos = tribe::tribe_pos(g_owned[p].ptr);
            g_adopt_rebind_pending[p] =
                !stored_claim_matches_tribe(adopted, live_pol, live_pos.x, live_pos.y, live_pos.z);
        }
    }
    g_npc_rels.adopt_key(from, to);
    // BUG-2152: When the adopting target is already live without a pending village rebind, immediately merge
    // their adopted offline conquests/relations into the active slot.
    for (int p = 1; p < rivals::kMaxPlayers; p++) {
        if (g_adopt_rebind_pending[p])
            continue;
        const bool slot_matches = (g_slot_key[p] == to) ||
                                  (g_owned[p].ptr && tribe_alive(g_owned[p].ptr, g_owned[p].serial) &&
                                   store::key_of((uint8_t)p) == to);
        if (slot_matches)
            g_npc_rels.restore_player((uint8_t)p, to);
    }
    g_pack_pets.adopt_key(from, to);
    g_npc_inf_limiter.adopt_key(from, to);
    {
        std::vector<uint32_t> moved_npcs;
        for (auto it = g_chronicle_npc_awarded.begin(); it != g_chronicle_npc_awarded.end();) {
            if (it->first == from) {
                moved_npcs.push_back(it->second);
                it = g_chronicle_npc_awarded.erase(it);
            } else {
                ++it;
            }
        }
        for (uint32_t np : moved_npcs)
            g_chronicle_npc_awarded.insert({to, np});
    }
}

#endif // !TRIBE_RIVALS_TEST_ONLY || TRIBE_RIVALS_STORE_TEST_ONLY

#ifndef TRIBE_RIVALS_TEST_ONLY
static bool g_tr_store_reg =
    store::add({"tribe.rivals", store_save, store_adopt, store_load_if_opened, store_stage_adopt});

// ---- Save-strip hooks (never corrupt vanilla save!) ----
static void save_strip_tribe_citizens(void* tribe_ptr, const creations::Key& orig_key, void* orig_prof)
{
    restore_tribe_citizens_species(tribe_ptr, orig_key, orig_prof, true);
}

static void save_start()
{
    if (is_host() && active())
        refresh_known_living_npcs();
    g_saved_slots.clear();
    g_saved_citizen_keys.clear();
    if (g_swapped) {
        // Pass 2 #346 #5: Only re-swap in save_end() if still in kTribe; Save & Quit / Editor-exit stays unswapped.
        g_save_temp_unswapped = (game::mode_id() == modes::kTribe);
        restore_guest_perspective("save_start", false); // BUG-1674: never rebuild minimap inside save hooks
    }
    if (a_SpeciesSlot && a_SetSpeciesSlot) {
        for (int p = 1; p < rivals::kMaxPlayers; p++) {
            auto& ot = g_owned[p];
            if (ot.species_swapped && ot.orig_slot_key.instance && ot.ptr && tribe_alive(ot.ptr, ot.serial)) {
                creations::Key cur_key = profile_key_of(thiscall<void*>(a_SpeciesSlot, ot.ptr, 0));
                if (!cur_key.instance && ot.swapped_key[0])
                    cur_key = {ot.swapped_key[0], ot.swapped_key[1], ot.swapped_key[2]};
                if (void* orig_prof = resolve_species_key(ot.orig_slot_key)) {
                    g_saved_slots.push_back({ot.ptr, ot.serial, cur_key, ot.orig_slot_key});
                    thiscall<void>(a_SetSpeciesSlot, ot.ptr, orig_prof, 0);
                    save_strip_tribe_citizens(ot.ptr, ot.orig_slot_key, orig_prof);
                }
            }
            auto& gs = g_guest_sp[p];
            if (gs.species_swapped && gs.orig_slot_key.instance && gs.ptr && tribe_alive(gs.ptr, gs.serial)) {
                creations::Key cur_key = profile_key_of(thiscall<void*>(a_SpeciesSlot, gs.ptr, 0));
                if (!cur_key.instance && gs.swapped_key[0])
                    cur_key = {gs.swapped_key[0], gs.swapped_key[1], gs.swapped_key[2]};
                if (void* orig_prof = resolve_species_key(gs.orig_slot_key)) {
                    g_saved_slots.push_back({gs.ptr, gs.serial, cur_key, gs.orig_slot_key});
                    thiscall<void>(a_SetSpeciesSlot, gs.ptr, orig_prof, 0);
                    save_strip_tribe_citizens(gs.ptr, gs.orig_slot_key, orig_prof);
                }
            }
        }
        // TCV-04: Also strip tribes of disconnected guests retained in g_left_species_slots.
        for (const auto& [pol, ls] : g_left_species_slots) {
            if (!ls.orig_slot_key.instance)
                continue;
            void* t = (ls.ptr && tribe_alive(ls.ptr, ls.serial)) ? ls.ptr : find_tribe_by_pol_or_pos(pol, 0, 0, 0);
            if (!t)
                continue;
            bool already = false;
            for (const auto& ss : g_saved_slots)
                if (ss.tribe == t) {
                    already = true;
                    break;
                }
            if (already)
                continue;
            creations::Key cur_key = profile_key_of(thiscall<void*>(a_SpeciesSlot, t, 0));
            if (!cur_key.instance && ls.swapped_key[0])
                cur_key = {ls.swapped_key[0], ls.swapped_key[1], ls.swapped_key[2]};
            if (void* orig_prof = resolve_species_key(ls.orig_slot_key)) {
                g_saved_slots.push_back({t, game::object_serial(t), cur_key, ls.orig_slot_key});
                thiscall<void>(a_SetSpeciesSlot, t, orig_prof, 0);
                save_strip_tribe_citizens(t, ls.orig_slot_key, orig_prof);
            }
        }
    }
}

static void save_end()
{
    for (const auto& sc : g_saved_citizen_keys) {
        if (sc.citizen && game::alive(game::LiveRef{sc.citizen, sc.serial, kCitizenNoun}) &&
            skg::readable((uint8_t*)sc.citizen + 0xB20, 20)) {
            uint32_t* ck = &F<uint32_t>(sc.citizen, kSpKeyOff);
            ck[0] = sc.key[0];
            ck[1] = sc.key[1];
            ck[2] = sc.key[2];
            if (sc.prof)
                F<void*>(sc.citizen, 0xB20) = sc.prof;
        }
    }
    g_saved_citizen_keys.clear();
    if (a_SetSpeciesSlot) {
        for (const auto& ss : g_saved_slots) {
            if (ss.cur_slot_key.instance && tribe_alive(ss.tribe, ss.serial)) {
                if (void* cur_prof = resolve_species_key(ss.cur_slot_key))
                    thiscall<void>(a_SetSpeciesSlot, ss.tribe, cur_prof, 0);
            }
        }
    }
    g_saved_slots.clear();
    if (g_save_temp_unswapped) {
        g_save_temp_unswapped = false;
        apply_guest_perspective(false); // BUG-1674: never rebuild minimap inside save hooks
    }
}

static int live_tribe_members(void* t)
{
    if (!t)
        return 0;
    int live = 0;
    for (void* c : tribe::members(t))
        if (c && !citizen_knocked_out(c))
            live++;
    return live;
}

static int tribe_up_count(void* t)
{
    if (!t || !skg::readable(t, 0x35C))
        return 0;
    uintptr_t b = F<uintptr_t>(t, 0x354);
    uintptr_t e = F<uintptr_t>(t, 0x358);
    if (!b || e < b || (e - b) > 4096)
        return 0;
    return (int)((e - b) / 4);
}

// cTribe::CreateCitizen (0x00C8E730) passes &zeroVec to Init and only moves age==0 (babies) to tribe_pos();
// age==1 (adults) stay at (0,0,0) (planet core/underwater) and die within ~1 s unless placed on the village surface.
static net::Vec3 village_spawn_spot(void* t, int slot_idx)
{
    net::Vec3 centre = tribe::tribe_pos(t);
    float r = std::sqrt(centre.x * centre.x + centre.y * centre.y + centre.z * centre.z);
    if (r < 1.0f)
        return centre;
    net::Vec3 n{centre.x / r, centre.y / r, centre.z / r};
    net::Vec3 ref = (std::fabs(n.y) < 0.9f) ? net::Vec3{0.f, 1.f, 0.f} : net::Vec3{1.f, 0.f, 0.f};
    net::Vec3 e1{n.y * ref.z - n.z * ref.y, n.z * ref.x - n.x * ref.z, n.x * ref.y - n.y * ref.x};
    float e1l = std::sqrt(e1.x * e1.x + e1.y * e1.y + e1.z * e1.z);
    if (e1l > 1e-4f)
        e1 = {e1.x / e1l, e1.y / e1l, e1.z / e1l};
    net::Vec3 e2{n.y * e1.z - n.z * e1.y, n.z * e1.x - n.x * e1.z, n.x * e1.y - n.y * e1.x};
    float ang = 1.5707963f * (float)(slot_idx & 3) + 0.4f;
    float cs = std::cos(ang) * 6.0f, sn = std::sin(ang) * 6.0f;
    net::Vec3 p{centre.x + e1.x * cs + e2.x * sn, centre.y + e1.y * cs + e2.y * sn, centre.z + e1.z * cs + e2.z * sn};
    float g = game::ground_radius(p);
    float pr = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    if (g > 1.0f && pr > 1.0f)
        p = {p.x * g / pr, p.y * g / pr, p.z * g / pr};
    return p;
}

static void ensure_baby_button_unlocked()
{
    if (!a_TribeUiGet)
        return;
    void* ui = skg::cdecl_call<void*>(a_TribeUiGet);
    if (ui && skg::readable(ui, 0x3A4) && F<uint8_t>(ui, 0x3A3) == 0)
        F<uint8_t>(ui, 0x3A3) = 1;
}

constexpr uintptr_t kTribeChiefKoTimerOff = 0x2C8; // float: cTribe chieftain knockout countdown (BT_CitizenKnockoutEnter 0xDB1A30)

static void ensure_live_chieftain(void* t)
{
    if (!a_SetChieftain || !t || !skg::readable(t, 0x2CC))
        return;
    void* ch = F<void*>(t, 0x11C);
    // Keep vanilla chieftain knockout intact when the chieftain object still exists (even while recovering).
    if (ch && game::listed(ch, kCitizenNoun))
        return;
    // Chieftain pointer is null/gone: clear any stale knockout timer before promoting a living adult.
    if (F<float>(t, kTribeChiefKoTimerOff) > 0.0f)
        F<float>(t, kTribeChiefKoTimerOff) = 0.0f;
    for (void* c : tribe::members(t)) {
        if (c && !game::is_dead(c) && game::health(c) > 0.0f && F<int>(c, 0xB34) == 1) {
            thiscall<void>(a_SetChieftain, t, c);
            return;
        }
    }
}

static void cancel_citizen_action_in_place(void* c)
{
    if (!c || !a_DoAction || !a_SetValueVector3)
        return;
    net::Vec3 p = game::position(c);
    float pos[3] = {p.x, p.y, p.z};
    void* rec = thiscall<void*>(a_DoAction, c, 4, (void*)nullptr, (void*)nullptr);
    if (rec)
        thiscall<void>(a_SetValueVector3, (uint8_t*)rec + 0x39, (const float*)pos);
}

// BUG-1580: Suppress NPC night-sleep-in-hut & panic AI on guest player tribes (set ai+0x5FC bit 0 = IsPlayerOwned
// and wake healthy sleeping rival citizens) and cancel hostile auto-attacks between non-warring / shielded players.
static void host_tribe_ai_and_peace_tick(double now)
{
    if (!g_tribe_082_fix || !active() || !is_host() || !S || now - g_last_peace_ai_tick < 0.5)
        return;
    g_last_peace_ai_tick = now;
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        void* pt = tribe_of_player((uint8_t)p);
        if (!pt)
            continue;
        for (void* c : tribe::members(pt)) {
            if (!c || citizen_knocked_out(c) || !skg::readable((uint8_t*)c + 0xB4C, 4))
                continue;
            uint8_t* ai = F<uint8_t*>(c, 0xB4C);
            if (!ai || !skg::readable(ai, 0x620))
                continue;
            // 1. Mark guest rival citizens as player-owned in their AI flags (bit 0) so NPC night-sleep & panic stay off.
            if (p != 0) {
                uint32_t& flags = *(uint32_t*)(ai + 0x5FC);
                if ((flags & 1u) == 0)
                    flags |= 1u;
                uint32_t node = *(uint32_t*)(ai + 0x1D8);
                if (node == 0x04611FF4u) { // sleep node: allow healing when wounded, suppress healthy NPC night-sleep
                    float hp = game::health(c), mx = game::max_health(c);
                    if (mx > 0.f && hp >= mx * 0.95f) {
                        cancel_citizen_action_in_place(c);
                        g_sleep_suppressed++;
                        continue;
                    }
                }
            }
            // 2. Peace / Shield auto-attack guard for BOTH host and guest tribes: cancel hostile order or combat target
            // pointing at a rival player while not at War or while either side has wipe PvP immunity.
            bool cancel_hostile = false;
            uint8_t* head = ai + 0x60C;
            uint8_t* first = *(uint8_t**)head;
            if (first && first != head && skg::readable(first, 0x50)) {
                int act = *(int*)(first + 8);
                void* tgt = *(void**)(first + 8 + 0x28);
                if (is_hostile_citizen_action(act) && tgt && game::listed(tgt)) {
                    void* tt = resolve_tribe_from_obj(tgt);
                    uint8_t to = owner_of_tribe(tt);
                    if (rivals::valid_player(to) && to != (uint8_t)p &&
                        (!rivals::at_war((uint8_t)p, to) || is_immune(to) || is_immune((uint8_t)p)))
                        cancel_hostile = true;
                }
            }
            if (!cancel_hostile && skg::readable((uint8_t*)c + 0xE7C, 4)) {
                void* comb = F<void*>(c, 0xE7C);
                // BUG-1719: Verify combatant vtable and live target object before dereferencing.
                if (vtable_ok(comb, 0x10)) {
                    void* obj = vcall<void*>(comb, 0x0C / 4);
                    if (obj && game::listed(obj)) {
                        void* tt = resolve_tribe_from_obj(obj);
                        uint8_t to = owner_of_tribe(tt);
                        if (rivals::valid_player(to) && to != (uint8_t)p &&
                            (!rivals::at_war((uint8_t)p, to) || is_immune(to) || is_immune((uint8_t)p)))
                            cancel_hostile = true;
                    }
                }
            }
            if (cancel_hostile) {
                cancel_citizen_action_in_place(c);
                g_peace_aggro_cleared++;
            }
        }
    }
}

static void host_send_chief_respawn(uint8_t pid, int32_t rem_s, bool is_ko)
{
    if (!is_host() || !active() || pid == 0 || !rivals::valid_player(pid))
        return;
    net::Writer w;
    write_food_sync(w, {CustomOp::ChiefRespawn, pid, rem_s, is_ko ? 1u : 0u});
    rivals::send_faction_to(pid, rivals::Stage::Tribe, wire::rivals_faction::SK_STAGE_CUSTOM, w);
}

// BUG-1571 & BUG-1580: Detect full player tribe wipes on host, grant 5-minute PvP immunity, respawn chieftain + villager
// after short delay with >= 15 food, keep Add Baby usable, and send chieftain KO countdown notices to guests.
static void host_wipe_recovery_tick(double now)
{
    if (!wipe_recovery_active() || !is_host() || !S || now - g_last_wipe_tick < 0.5)
        return;
    g_last_wipe_tick = now;
    ensure_baby_button_unlocked();
    bool periodic_tx = (now - g_last_immune_tx >= 3.0);
    if (periodic_tx)
        g_last_immune_tx = now;
    bool periodic_ko_tx = (now - g_last_chief_ko_tx >= 2.0);
    if (periodic_ko_tx)
        g_last_chief_ko_tx = now;
    for (const auto& pl : S->players()) {
        uint8_t p = pl.id;
        if (!rivals::valid_player(p))
            continue;
        void* pt = tribe_of_player(p);
        if (!pt)
            continue;
        int live = live_tribe_members(pt);
        if (live > 0)
            ensure_live_chieftain(pt);
        // BUG-1580 & BUG-1608: Track knocked-out guest chieftain and relay timer without wipe-tick oscillation.
        if (g_tribe_082_fix && p != 0 && skg::readable(pt, kTribeChiefKoTimerOff + 4)) {
            void* ch = F<void*>(pt, 0x11C);
            bool has_chief = ch && game::listed(ch, kCitizenNoun);
            bool chief_ko = has_chief && citizen_knocked_out(ch);
            bool ko_now = host_chief_ko_state(has_chief, chief_ko, live, g_chief_ko_active[p], g_tribe_local_notices_fix);
            if (ko_now) {
                float ko_t = F<float>(pt, kTribeChiefKoTimerOff);
                if (!g_chief_ko_active[p]) {
                    g_chief_ko_active[p] = true;
                    double est = (std::isfinite(ko_t) && ko_t > 1.0f && ko_t < 300.0f) ? (double)ko_t : 90.0;
                    g_chief_ko_until[p] = now + est;
                    host_send_chief_respawn(p, (int32_t)std::ceil(est), true);
                } else {
                    if (std::isfinite(ko_t) && ko_t > 0.5f && ko_t < 300.0f)
                        g_chief_ko_until[p] = now + (double)ko_t;
                    if (periodic_ko_tx) {
                        int32_t rem = std::max<int32_t>(1, (int32_t)std::ceil(g_chief_ko_until[p] - now));
                        host_send_chief_respawn(p, rem, true);
                    }
                }
            } else if (g_chief_ko_active[p]) {
                g_chief_ko_active[p] = false;
                g_chief_ko_until[p] = 0.0;
                host_send_chief_respawn(p, 0, false);
            }
        } else if (p != 0 && g_chief_ko_active[p]) {
            g_chief_ko_active[p] = false;
            g_chief_ko_until[p] = 0.0;
            host_send_chief_respawn(p, 0, false);
        }
        auto dec = step_wipe_recovery(g_wipe[p], g_wipe_recovery_fix, active(), true, live, now, g_wipe_respawn_delay,
                                      g_wipe_immune_duration);
        if (dec.started_wipe) {
            g_wipes_detected++;
            if (H && M)
                H->log(M, SK_INFO,
                       "tribe_rivals: player %u tribe %p wiped (0 live members, pvp=%d); respawn in %.1fs, PvP shield %.0fs (BUG-1571/GD-10)",
                       (unsigned)p, pt, (int)dec.pvp_wipe, g_wipe_respawn_delay, dec.immune_remaining);
            if (tribe::C.notice)
                tribe::C.notice(wipe_notice(pl.name, (int)std::round(g_wipe_respawn_delay),
                                            dec.immune_remaining > 0.0 ? fmt_mmss(dec.immune_remaining) : ""));
        }
        if (dec.do_respawn) {
            // GD-10 (BUG-1811): Only reset cTribe's chieftain knockout timer (+0x2C8) on genuine PvP wipes;
            // non-PvP self-wipes must NOT reset the chieftain's KO timer or swap out a still-recovering chieftain.
            void* old_ch = skg::readable(pt, 0x120) ? F<void*>(pt, 0x11C) : nullptr;
            if (dec.reset_chief_ko && skg::readable(pt, kTribeChiefKoTimerOff + 4))
                F<float>(pt, kTribeChiefKoTimerOff) = 0.0f;
            void* first = nullptr;
            int spawned = 0;
            for (int k = 0; k < kWipeRespawnAdults; k++) {
                if (void* c = tribe::spawn_member(pt, 1, p)) {
                    net::Vec3 spot = village_spawn_spot(pt, spawned);
                    game::teleport(c, spot, game::orientation(c));
                    game::set_grounded(c, true);
                    float mx = game::max_health(c);
                    if (mx > 0.0f && game::health(c) <= 0.0f)
                        game::set_health(c, mx);
                    if (!first)
                        first = c;
                    spawned++;
                }
            }
            bool old_ch_still_ko = old_ch && game::listed(old_ch, kCitizenNoun) && citizen_knocked_out(old_ch);
            if (first && a_SetChieftain && (dec.reset_chief_ko || !old_ch_still_ko)) {
                thiscall<void>(a_SetChieftain, pt, first);
                if (old_ch && old_ch != first && old_ch_still_ko) {
                    vcall<void>(pt, 0x9C / 4, old_ch, 1); // RemoveMember(old_ch, destroy) so knocked-out chief doesn't linger
                }
            }
            if (tribe_food(pt) < kWipeRecoveryMinFood) {
                tribe_set_food(pt, kWipeRecoveryMinFood);
                if (p != 0)
                    host_send_food(p, true);
            }
            ensure_baby_button_unlocked();
            if (spawned > 0) {
                g_wipes_recovered++;
                if (H && M)
                    H->log(M, SK_INFO,
                           "tribe_rivals: respawned %d adult(s) for wiped player %u tribe %p (food=%d, shield=%.0fs, pvp=%d, BUG-1571/GD-10)",
                           spawned, (unsigned)p, pt, tribe_food(pt), dec.immune_remaining, (int)dec.pvp_wipe);
                if (tribe::C.notice) {
                    if (dec.immune_remaining > 0.0)
                        tribe::C.notice(pl.name + i18n::tr("'s tribe respawned! PvP shield active for ") +
                                        fmt_mmss(dec.immune_remaining) + ".");
                    else
                        tribe::C.notice(pl.name + i18n::tr("'s tribe respawned!"));
                }
            } else {
                // Retry next tick if engine refused spawn for one frame
                g_wipe[p].wiping = true;
                g_wipe[p].wipe_at = now - g_wipe_respawn_delay;
            }
        }
        if (dec.immunity_changed || (periodic_tx && (dec.immune_now || g_wipe[p].wiping)))
            host_broadcast_immunity(p, now);
    }
}

// BUG-1684: Soft pointer-only reset across Tribal Outfitter visits on the same planet so assignments,
// NPC relations, wipe shields, and race state survive editor round-trips intact.
static void reset_live_pointers_for_editor()
{
    double now = H ? H->time_seconds() : 0.0;
    g_swapped = false;
    for (int i = 0; i < rivals::kMaxPlayers; i++) {
        g_owned[i].ptr = nullptr;
        g_owned[i].serial = 0;
        g_owned[i].orig_slot_key = {};
        g_owned[i].species_swapped = false;
        g_owned[i].members_swapped = false;
        g_guest_sp[i] = GuestSpeciesState{};
        arm_wipe_grace(g_wipe[i], now);
    }
    g_left_species_slots.clear();
    g_orig_pt = nullptr;
    g_orig_pt_serial = 0;
    g_my_tribe = nullptr;
    g_my_tribe_serial = 0;
    g_save_temp_unswapped = false;
    g_last_assign_tx = 0.0;
    g_last_food_tx = 0.0;
    g_last_rel_tx = 0.0;
    g_stage_entered_at = -1.0;
    g_stage_epoch = 0;
    g_pending_host_faction_ops.clear();
    g_host_faction_ops_queued = false;
    g_pending_guest_totems.clear();
    g_guest_totems_queued = false;
    g_pending_guest_food_total = PendingGuestFoodTotal{};
    g_guest_food_total_queued = false;
    g_host_away_drain_queued = false;
    g_host_away_drain_epoch = 0;
    g_host_wipe_queued = false;
    g_host_wipe_epoch = 0;
    g_host_unlock_advance_queued = false;
    g_host_unlock_advance_pending = false;
    g_host_unlock_advance_epoch = 0;
}

static void host_wipe_recovery_task(void*)
{
    g_host_wipe_queued = false;
    if (!wipe_recovery_active() || !is_host() || !S || game::mode_id() != modes::kTribe ||
        game::stage_epoch(modes::kTribe) != g_host_wipe_epoch || world::save_busy() || world::cinematic_playing())
        return;
    host_wipe_recovery_tick(H ? H->time_seconds() : 0.0);
}

static void queue_host_wipe_recovery(double now, uint32_t ep)
{
    if (!wipe_recovery_active() || !is_host() || !S || now - g_last_wipe_tick < 0.5 || g_host_wipe_queued ||
        world::save_busy() || !H)
        return;
    g_host_wipe_epoch = ep;
    g_host_wipe_queued = true;
    H->run_outside_frame(host_wipe_recovery_task, nullptr);
}

static void reset_runtime(bool restore_game)
{
    if (restore_game) {
        restore_guest_perspective("reset");
        restore_host_species_slots();
    } else {
        g_swapped = false;
    }
    g_camera_centered = false;
    for (int i = 0; i < rivals::kMaxPlayers; i++) {
        g_owned[i] = OwnedTribe{};
        g_slot_key[i].clear();
        g_guest_sp[i] = GuestSpeciesState{};
        g_last_raid_at[i] = -100.0;
        g_wipe[i] = PlayerWipeState{};
        g_chief_ko_until[i] = 0.0;
        g_chief_ko_active[i] = false;
        g_last_sub_count[i] = 0;
        g_sub_reached_at[i] = 1e18;
        for (int j = 0; j < rivals::kMaxPlayers; j++)
            g_last_pvp_kill_at[i][j] = -1e9;
    }
    g_left_species_slots.clear();
    g_npc_inf_limiter.clear();
    g_guest_gift_decay.clear();
    g_last_gift_decay_tick = 0.0;
    g_drama_parity.clear();
    g_active_food_raid_pid = kNoOwner;
    g_active_ufo_pid = kNoOwner;
    g_pending_hut_visuals.clear();
    g_hut_visuals_queued = false;
    g_pending_guest_totems.clear();
    g_guest_totems_queued = false;
    g_chronicle_npc_awarded.clear();
    g_progress_world.clear();
    g_restored_conquests.clear();
    g_last_prot_alert.clear();
    g_recent_pvp_targets.clear();
    g_guest_npc_rels_rx = false;
    g_chief_ko_notice = ChiefKoNoticeState{};
    g_last_wipe_tick = 0.0;
    g_last_immune_tx = 0.0;
    g_last_chief_ko_tx = 0.0;
    g_last_peace_ai_tick = 0.0;
    g_last_guest_sp_sync = 0.0;
    for (int i = 0; i < rivals::kMaxPlayers; i++) {
        g_last_hut_floor_notice[i] = 0.0;
        g_last_pvp_social_hint[i] = 0.0;
    }
    g_guest_assign.clear();
    g_guest_npc_rels.clear();
    g_orig_pt = nullptr;
    g_orig_pt_serial = 0;
    g_my_tribe = nullptr;
    g_my_tribe_serial = 0;
    g_save_temp_unswapped = false;
    g_npc_rels.clear();
    g_blocked_npc_missions_logged.clear();
    g_known_living_npcs.clear();
    g_stage_won_reported = false;
    g_race_end_handled = false;
    g_was_active = false;
    g_rivals_world = 0;
    g_last_guest_pvp_rel = 0.0;
    g_last_auto_form = 0.0;
    g_auto_form_count = 0;
    for (int i = 0; i < rivals::kMaxPlayers; i++) {
        g_waiting_village[i] = false;
        g_adopt_rebind_pending[i] = false;
    }
    g_guest_subjugated = 0;
    g_last_npc_count = 0;
    g_last_win_needed = 1;
    g_guest_away_food.reset();
    g_guest_away_food_hold_until = -100.0;
    g_stage_entered_at = -1.0;
    g_stage_epoch = 0;
    g_pending_host_faction_ops.clear();
    g_host_faction_ops_queued = false;
    g_pending_guest_totems.clear();
    g_guest_totems_queued = false;
    g_pending_guest_food_total = PendingGuestFoodTotal{};
    g_guest_food_total_queued = false;
    g_host_away_drain_queued = false;
    g_host_away_drain_epoch = 0;
    g_host_wipe_queued = false;
    g_host_wipe_epoch = 0;
    g_host_unlock_advance_queued = false;
    g_host_unlock_advance_pending = false;
    g_host_unlock_advance_epoch = 0;
    if (!in_editor_or_load_mode())
        g_away_ops.clear();
}

LIFECYCLE_HOOK("tribe_rivals.session", lifecycle::kSessionEnd, -5,
               [](const lifecycle::Ctx&) {
                   g_pack_pets.clear_all();
                   g_away_ops.clear();
                   g_stored_assign.clear();
                   g_starter_tools = {};
                   g_store_serial = 0;
                   g_host_away_food_until = -100.0;
                   g_host_away_food_world = 0;
                   reset_runtime(true);
               },
               false);
LIFECYCLE_HOOK("tribe_rivals.world", lifecycle::kWorldChange, -5,
               [](const lifecycle::Ctx&) {
                   g_pack_pets.reset_spawned(); // preserve Creature pack species across Creature -> Tribe transition
                   if (should_preserve_editor_world_change(g_was_active, in_editor_or_load_mode(),
                                                           rivals::stage_is_rivals(rivals::Stage::Tribe),
                                                           modes::current_world(), g_rivals_world)) {
                       // BUG-1684: entering/exiting Tribal Outfitter on the same planet; keep stored assign,
                       // NPC relations, wipe state, and slot keys intact.
                       reset_live_pointers_for_editor();
                       return;
                   }
                   g_stored_assign.clear();
                   g_starter_tools = {};
                   g_store_serial = 0;
                   reset_runtime(false);
               },
               false);
LIFECYCLE_HOOK("tribe_rivals.leave", lifecycle::kPlayerLeave, -5,
               [](const lifecycle::Ctx& c) {
                   if (c.player < 1 || c.player >= rivals::kMaxPlayers)
                       return;
                   // RTS-03 / H2-3: preserve leaving player's tribe, NPC relations, and pack pets under their
                   // stable key so newcomers reusing this slot never steal them and the original player reclaims them.
                   auto& ot = g_owned[c.player];
                   std::string pkey = !g_slot_key[c.player].empty() ? g_slot_key[c.player] : player_stable_key(c.player);
                   preserve_leaving_guest_village(c.player, pkey);
                   // TCV-04: Preserve orig_slot_key for swapped tribes across guest leave (no native calls inside kPlayerLeave)
                   // so save_start(), reconnect swaps, and restore_host_species_slots() never bake 0x7D...... temp keys.
                   stash_left_species_slot(ot.ptr, ot.serial, ot.pol, ot.species_swapped, ot.orig_slot_key,
                                           ot.swapped_key);
                   auto& gs = g_guest_sp[c.player];
                   stash_left_species_slot(gs.ptr, gs.serial, gs.pol, gs.species_swapped, gs.orig_slot_key,
                                           gs.swapped_key);
                   gs = GuestSpeciesState{};
                   ot = OwnedTribe{};
                   g_slot_key[c.player].clear();
                   g_waiting_village[c.player] = false;
                   g_wipe[c.player] = PlayerWipeState{};
                   g_chief_ko_active[c.player] = false;
                   g_chief_ko_until[c.player] = 0.0;
                   g_last_raid_at[c.player] = -100.0;
                   g_last_sub_count[c.player] = 0;
                   g_sub_reached_at[c.player] = 1e18;
                   clear_slot_activity(c.player);
                   std::erase_if(g_pending_host_faction_ops,
                                 [pid = c.player](const PendingHostFactionOp& op) { return op.from == pid || op.to == pid; });
                   g_last_assign_tx = 0.0;
               },
               false);

void tick_any_stage(double now)
{
    // H13-2: keep post-editor FoodDelta grace window open while Host is in an editor during Tribe Rivals.
    if (host_in_editor_tribe_rivals()) {
        g_host_away_food_until = now + 5.0;
        if (uint32_t w = modes::current_world())
            g_host_away_food_world = w;
    }
    // RTS-05 / BUG-1564: capture each player's living Creature-stage pack species before transitioning to Tribe
    // (must run before tribe::active() early return in tribe::tick).
    if (g_pack_pets_fix && is_host() && game::in_creature_stage() && S && now - g_last_pack_snap >= 0.5) {
        g_last_pack_snap = now;
        for (const auto& pl : S->players()) {
            if (!rivals::valid_player(pl.id))
                continue;
            std::string pkey = player_stable_key(pl.id);
            if (!pkey.empty()) {
                if (!g_slot_key[pl.id].empty() && g_slot_key[pl.id] != pkey)
                    g_pack_pets.stash_player(pl.id, g_slot_key[pl.id]);
                g_slot_key[pl.id] = pkey;
            }
            auto sps = npc::pack_species_of(pl.id);
            record_pack_pets(g_pack_pets, pl.id, sps);
        }
    }
    if (should_reset_runtime_on_inactive(active(), g_was_active, in_editor_or_load_mode(),
                                         rivals::stage_is_rivals(rivals::Stage::Tribe)))
        reset_runtime(true); // BUG-1684: never wipe Tribe Rivals state while Host/Guest is in Tribal Outfitter
}

void tick(double now)
{
    bool act = active();
    if (!act) {
        if (should_reset_runtime_on_inactive(false, g_was_active, in_editor_or_load_mode(),
                                             rivals::stage_is_rivals(rivals::Stage::Tribe)))
            reset_runtime(true);
        // H16-3: deliver Creature-stage draft payouts even when Tribe is Together.
        if (is_host() && game::mode_id() == modes::kTribe)
            host_deliver_creature_payouts();
        return;
    }
    g_was_active = true;
    if (uint32_t w = modes::current_world())
        g_rivals_world = w;
    uint32_t ep = game::stage_epoch(modes::kTribe);
    const bool settled =
        update_tribe_stage_settle(now, world::cinematic_playing(), ep, g_stage_epoch, g_stage_entered_at,
                                  kTribeStageSettleSec);
    store_load_if_opened();

    if (is_host()) {
        // Observe tier zero even if no guest has opened the planner or placed a rack yet.
        if (!g_starter_tools.pair) {
            if (void* pt = tribe::player_tribe(); pt && !tribe_hut_tier(pt))
                g_starter_tools.observe(tribe::read_unlocked_tool_mask());
        }
        // BUG-1719 / BUG-1717: Top-of-tick safety reset for conquer hint and away food visit budget.
        g_conquer_hint_owner = kNoOwner;
        if (now > g_host_away_food_until)
            g_away_food_budget.end_visit();
        // BUG-1851 / Pass 3 TC-09: Gate tribe formation, species swaps, pack-pet spawns, away-op drain,
        // and wipe recovery on settled && !save_busy(), dispatching all world mutations outside Present().
        if (settled) {
            // Observe deaths while the body is still listed, even if nobody raids immediately.
            if (!g_recent_pvp_targets.empty())
                poll_pvp_kills(now);
            queue_host_ensure_assignments(now);
            queue_host_spawn_pack_pets(now);
            if (!world::save_busy()) {
                queue_host_drain_away_ops(ep);
                queue_host_wipe_recovery(now, ep);
                if (g_host_unlock_advance_pending && !g_host_unlock_advance_queued)
                    host_unlock_stage_advance();
                if (!g_pending_host_faction_ops.empty() && !g_host_faction_ops_queued && H) {
                    g_host_faction_ops_queued = true;
                    H->run_outside_frame(host_faction_ops_task, nullptr);
                }
                schedule_guest_totems_flush_if_ready();
            }
        }
        host_deliver_creature_payouts();
        host_tribe_ai_and_peace_tick(now); // BUG-1580
        host_tick_guest_gift_decay(now);   // Pass 2 #278 P1 #5 + #311 Guardrail B
        host_eval_tick(now);
        if (now - g_last_food_tx >= 0.5) {
            g_last_food_tx = now;
            for (int p = 1; p < rivals::kMaxPlayers; p++)
                host_send_food((uint8_t)p, false);
        }
        if (now - g_last_rel_tx >= 1.5) {
            g_last_rel_tx = now;
            host_sync_npc_rels_to_guests();
        }
    } else if (is_guest()) {
        // BUG-1851: Gate guest perspective swap, species sync, and hut sync on !cinematic + stage settle,
        // dispatching all world/camera/D3D9 mutations outside Present().
        if (settled && (!g_swapped || !g_camera_centered || tribe::player_tribe() != tribe_of_player(my_id())))
            queue_guest_perspective();
        if (g_pending_guest_food_total.pending && !g_guest_food_total_queued && !world::save_busy() && H) {
            g_guest_food_total_queued = true;
            H->run_outside_frame(guest_food_total_task, nullptr);
        }
        // Preserve guest's own tribe food delta accumulated while host was temporarily away/in editor (H5-1).
        bool away_now = tribe::local_play();
        if (void* mt = tribe_of_player(my_id())) {
            if (away_now && !g_guest_away_food.was_away) {
                g_guest_away_food.on_enter_away(tribe_food(mt), now);
            } else if (!away_now && g_guest_away_food.was_away) {
                bool had_away_buy = false;
                int32_t net_delta = g_guest_away_food.on_leave_away(tribe_food(mt), now, &had_away_buy);
                if (net_delta != 0) {
                    net::Writer w;
                    write_food_sync(w, {CustomOp::FoodDelta, my_id(), net_delta, 0});
                    rivals::send_faction_to(0, rivals::Stage::Tribe, wire::rivals_faction::SK_STAGE_CUSTOM, w);
                    g_guest_away_food_hold_until = now + 2.0;
                    if (H && M)
                        H->log(M, SK_INFO, "tribe_rivals: sent away food delta %+d on host return", (int)net_delta);
                } else if (had_away_buy) {
                    g_guest_away_food_hold_until = now + 2.0;
                }
            }
        }
        if (settled && g_tribe_082_fix && now - g_last_guest_sp_sync >= 0.5) {
            g_last_guest_sp_sync = now;
            queue_guest_sync_species();
        }
        if (wipe_recovery_active())
            ensure_baby_button_unlocked();
        if (settled && g_guest_hut_sync_dirty && !world::save_busy()) {
            g_guest_hut_sync_dirty = false;
            queue_guest_hut_sync();
        }
        if (settled && g_swapped && now - g_last_guest_pvp_rel >= 1.0) {
            g_last_guest_pvp_rel = now;
            sync_pvp_native_relations();
            queue_guest_hut_sync();
        }
    }
}

void init(const SkHost* host, SkMod* mod, net::Session* sess)
{
    H = host;
    M = mod;
    S = sess;

    a_SetPlayerTribe = H->sym("Simulator::cGameNounManager::SetPlayerTribe");
    a_PlannerUpdate = H->sym("SporeCoop::cTribePlanner_Update");
    a_HutTD = H->sym("SporeCoop::cTribeHut_TakeDamage");
    a_ToolTD = H->sym("SporeCoop::cTribeTool_TakeDamage");
    a_SetConquered = H->sym("SporeCoop::cTribe_SetConquered");
    a_MissionSetTarget = H->sym("SporeCoop::TribeMission_SetTargetTribe");
    a_MissionComplete = H->sym("SporeCoop::TribeToTribeMission_Complete");
    a_StageAddGoal = H->sym("SporeCoop::TribeStage_AddGoalProgress");
    a_CommunityEditorSell = H->sym("SporeCoop::CommunityEditor_Sell");
    a_DoAction = H->sym("Simulator::cCreatureCitizen::DoAction");
    a_SetValueVector3 = H->sym("App::Property::SetValueVector3");
    a_SpeciesSlot = H->sym("SporeCoop::cTribe_SpeciesSlot");
    a_SetSpeciesSlot = H->sym("SporeCoop::cTribe_SetSpeciesSlot");
    a_IsToolPurchased = H->sym("SporeCoop::cTribe_IsToolPurchased");
    a_SetToolPurchased = H->sym("SporeCoop::cTribe_SetToolPurchased");
    a_AddFood = H->sym("SporeCoop::cTribe_AddFood");
    a_FoodFx = H->sym("Simulator::cTribe::UpdateFoodVisuals");
    a_GetCursor = H->sym("Simulator::cGameTerrainCursor::GetTerrainCursor");
    a_CursorSetObjects = H->sym("SporeCoop::cGameTerrainCursor_SetObjects");
    a_MinimapRebuild = H->sym("SporeCoop::TribeGameUI_MinimapRebuild");
    a_TribeUiGet = H->sym("SporeCoop::cTribeUI_Get");
    a_RemoveMemberCard = H->sym("SporeCoop::TribeStage_RemoveMemberCard");
    a_AddMemberCard = H->sym("SporeCoop::TribeStage_AddMemberCard");
    a_BarPtr = H->sym("SporeCoop::AbilityBar_ptr");
    a_BarRebuild = H->sym("SporeCoop::AbilityBar_Rebuild");
    a_UnlockToolNotify = H->sym("SporeCoop::Tribe_UnlockToolNotify");
    a_ToolSetAt = H->sym("SporeCoop::TribeToolSet_At");
    a_RelMgrGet = H->sym("Simulator::cRelationshipManager::Get");
    a_RelCalc = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
    a_RelCalcAbs = H->sym("Simulator::cRelationshipManager::CalculateRelationshipAbsolute");
    {
        uintptr_t a = H->rebase(0x00C9D160u);
        static constexpr uint8_t kSig[14] = {0x8B, 0x81, 0xFC, 0x01, 0x00, 0x00, 0x8D,
                                             0x50, 0xFF, 0x56, 0x83, 0xFA, 0x0A, 0x77};
        if (a && skg::readable((const void*)a, sizeof(kSig)) && std::memcmp((const void*)a, kSig, sizeof(kSig)) == 0)
            a_ToolGetRefundMoney = a;
    }
    a_TotemAddSeg_riv = H->sym("SporeCoop::Totem_AddSegment");
    a_ChiefRespawnSec_riv = H->rebase(0x01581228u);
    {
        uintptr_t a = H->rebase(0x005649E0u);
        static constexpr uint8_t kMapSig[16] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x24, 0x89, 0x4D,
                                                0xDC, 0x8B, 0x45, 0xDC, 0x8B, 0x48, 0x04, 0x89};
        if (a && skg::readable((const void*)a, sizeof(kMapSig)) &&
            std::memcmp((const void*)a, kMapSig, sizeof(kMapSig)) == 0)
            a_FloatMapAt_riv = a;
    }
    {
        uintptr_t a = H->rebase(0x00B6F1C0u);
        if (a && skg::readable((const void*)a, 16)) {
            const uint8_t* b = (const uint8_t*)a;
            uint32_t imm = 0;
            std::memcpy(&imm, b + 6, sizeof(imm));
            if (b[0] == 0x8D && b[1] == 0x44 && b[2] == 0x24 && b[3] == 0x04 && b[4] == 0x50 && b[5] == 0xB9 &&
                imm == (uint32_t)H->rebase(0x0156B0B8u) && b[10] == 0xE8 && b[15] == 0xC3)
                a_ColorLookup_riv = a;
        }
    }
    a_RelApply = H->sym("Simulator::cRelationshipManager::ApplyRelationship");
    a_RelLevel = H->sym("Simulator::cRelationshipManager::GetRelationshipLevel");
    a_SetSpecies = H->sym("Simulator::cCreatureAnimal::SetSpecies");
    a_SetSpeciesProfile = H->sym("SporeCoop::CreatureBase_SetSpeciesProfile");
    a_SetChieftain = H->sym("SporeCoop::cTribe_SetChieftain");
    a_CreateHerd = H->sym("Simulator::cGameNounManager::CreateHerd");
    a_HerdEnable = H->sym("Simulator::cHerd::SetEnabled");
    a_CreatureCreate = H->sym("Simulator::cCreatureAnimal::Create");
    a_GetDomHerd = H->sym("Simulator::cTribe::GetDomesticatedAnimalsHerd");
    a_TribeGoalListener = H->sym("SporeCoop::TribeGame_GoalListener");
    a_SimCamGet = H->sym("SporeCoop::SimCamera_Get");
    a_SimCamGoTo = H->sym("SporeCoop::SimCamera_GoToPoint");
    a_MaxPop = H->sym("SporeCoop::cTribe_MaxPopulation");
    a_TribeHudPtr = H->sym("SporeCoop::TribeHud_ptr");

    if (a_MaxPop)
        H->hook_create(M, (void*)a_MaxPop, (void*)h_MaxPop, (void**)&o_MaxPop);
    if (a_PlannerUpdate)
        H->hook_create(M, (void*)a_PlannerUpdate, (void*)h_PlannerUpdate, (void**)&o_PlannerUpdate);
    if (a_HutTD)
        H->hook_create(M, (void*)a_HutTD, (void*)h_HutTD, (void**)&o_HutTD);
    if (a_ToolTD)
        H->hook_create(M, (void*)a_ToolTD, (void*)h_ToolTD, (void**)&o_ToolTD);
    if (a_SetConquered)
        H->hook_create(M, (void*)a_SetConquered, (void*)h_SetConquered, (void**)&o_SetConquered);
    if (a_MissionSetTarget)
        H->hook_create(M, (void*)a_MissionSetTarget, (void*)h_MissionSetTarget, (void**)&o_MissionSetTarget);
    if (a_MissionComplete)
        H->hook_create(M, (void*)a_MissionComplete, (void*)h_MissionComplete, (void**)&o_MissionComplete);
    if (a_StageAddGoal)
        H->hook_create(M, (void*)a_StageAddGoal, (void*)h_StageAddGoal, (void**)&o_StageAddGoal);
    if (a_CommunityEditorSell)
        H->hook_create(M, (void*)a_CommunityEditorSell, (void*)h_CommunityEditorSell, (void**)&o_CommunityEditorSell);
    if (a_RelApply)
        H->hook_create(M, (void*)a_RelApply, (void*)h_ApplyRel, (void**)&o_ApplyRel);
    // CalculateRelationshipAbsolute (EP1 0x00D05A60) is hooked once by civ_rivals and delegated here via try_rel_calc_abs.
    // P1-29: Hook cRelationshipManager::NormalizePair (EP1 0x00D00B60, rebased via H->rebase) with prologue check.
    if (uintptr_t a = H->rebase(kEP1_RelNormalizePair); a && skg::readable((const void*)a, 11)) {
        const uint8_t* b = (const uint8_t*)a;
        if (b[0] == 0x56 && b[1] == 0xE8 && b[6] == 0x2D && b[7] == 0x02 && b[8] == 0x4C && b[9] == 0x65 &&
            b[10] == 0x01) {
            H->hook_create(M, (void*)a, (void*)h_RelNormalizePair, (void**)&o_RelNormalizePair);
        }
    }
    // Pass 2 #302 P1 #29: Hook BT_ChieftainKO_Start (EP1 0x00DB1A30) for 90s Guest chieftain respawn parity.
    if (uintptr_t a = H->rebase(0x00DB1A30u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kKoSig[16] = {0x55, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x10, 0x8B,
                                               0xCF, 0xE8, 0x72, 0x16, 0xE7, 0xFF, 0x8B, 0xE8};
        if (std::memcmp((const void*)a, kKoSig, sizeof(kKoSig)) == 0)
            H->hook_create(M, (void*)a, (void*)h_BTChieftainKOStart, (void**)&o_BTChieftainKOStart);
    }
    // Pass 2 #320 P1 #5 + Rare Drama Parity: Hook cTribeFoodRaidEvent, cUFOAbductionEvent, UFO_FOLLOW_AVATAR_Tick,
    // and Tribal vignettes (TribeVignette_Global / TribeVignette_Spot) with verified EP1 prologues.
    if (uintptr_t a = H->rebase(0x00D4F210u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kSig[16] = {0x51, 0x56, 0x8D, 0x71, 0x44, 0x8D, 0x44, 0x24,
                                             0x04, 0x50, 0x8B, 0xCE, 0xC7, 0x44, 0x24, 0x08};
        if (std::memcmp((const void*)a, kSig, sizeof(kSig)) == 0)
            H->hook_create(M, (void*)a, (void*)h_FoodRaidTickInact, (void**)&o_FoodRaidTickInact);
    }
    if (uintptr_t a = H->rebase(0x00D4F050u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kSig[16] = {0x83, 0xEC, 0x0C, 0x55, 0x8B, 0xE9, 0x56, 0x89,
                                             0x6C, 0x24, 0x08, 0xE8, 0xA0, 0xE3, 0xDE, 0xFF};
        if (std::memcmp((const void*)a, kSig, sizeof(kSig)) == 0)
            H->hook_create(M, (void*)a, (void*)h_FoodRaidShouldAct, (void**)&o_FoodRaidShouldAct);
    }
    if (uintptr_t a = H->rebase(0x00D4EDD0u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kSig[16] = {0x83, 0xEC, 0x24, 0x53, 0x55, 0x8B, 0xD9, 0xE8,
                                             0x24, 0xE6, 0xDE, 0xFF, 0x8B, 0xC8, 0xE8, 0x4D};
        if (std::memcmp((const void*)a, kSig, sizeof(kSig)) == 0)
            H->hook_create(M, (void*)a, (void*)h_FoodRaidTrigger, (void**)&o_FoodRaidTrigger);
    }
    if (uintptr_t a = H->rebase(0x00D4F8A0u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kHead[7] = {0x83, 0xEC, 0x18, 0xF3, 0x0F, 0x10, 0x05};
        static constexpr uint8_t kTail[5] = {0xF3, 0x0F, 0x11, 0x44, 0x24};
        if (std::memcmp((const void*)a, kHead, sizeof(kHead)) == 0 &&
            std::memcmp((const void*)(a + 11u), kTail, sizeof(kTail)) == 0)
            H->hook_create(M, (void*)a, (void*)h_UfoTrigger, (void**)&o_UfoTrigger);
    }
    if (uintptr_t a = H->rebase(0x00DC26B0u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kSig[16] = {0x81, 0xEC, 0x00, 0x01, 0x00, 0x00, 0x53, 0x55,
                                             0x56, 0x57, 0xE8, 0x51, 0x92, 0xD9, 0xFF, 0x2D};
        if (std::memcmp((const void*)a, kSig, sizeof(kSig)) == 0)
            H->hook_create(M, (void*)a, (void*)h_UfoFollowTick, (void**)&o_UfoFollowTick);
    }
    if (uintptr_t a = H->rebase(0x00DB60C0u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kSig[16] = {0x83, 0xEC, 0x78, 0x53, 0x8B, 0x9C, 0x24, 0x80,
                                             0x00, 0x00, 0x00, 0x56, 0x8B, 0xCB, 0xE8, 0xDD};
        if (std::memcmp((const void*)a, kSig, sizeof(kSig)) == 0)
            H->hook_create(M, (void*)a, (void*)h_TribeVignetteGlobal, (void**)&o_TribeVignetteGlobal);
    }
    if (uintptr_t a = H->rebase(0x00DB6530u); a && skg::readable((const void*)a, 16)) {
        static constexpr uint8_t kSig[16] = {0x81, 0xEC, 0x80, 0x00, 0x00, 0x00, 0x53, 0x56,
                                             0x8B, 0xB4, 0x24, 0x8C, 0x00, 0x00, 0x00, 0x80};
        if (std::memcmp((const void*)a, kSig, sizeof(kSig)) == 0)
            H->hook_create(M, (void*)a, (void*)h_TribeVignetteSpot, (void**)&o_TribeVignetteSpot);
    }
    if (a_TribeGoalListener)
        H->hook_create(M, (void*)a_TribeGoalListener, (void*)h_TribeGoalListener, (void**)&o_TribeGoalListener);

    rivals::register_faction_handler(rivals::Stage::Tribe, on_faction_message);
    rivals::register_npc_influence_callback(rivals::Stage::Tribe, on_npc_influence);
    rivals::StageHooks hk;
    hk.on_buy_influence = on_buy_influence;
    hk.on_draft_pick = on_draft_pick;
    hk.on_stage_race_end = on_stage_race_end;
    hk.on_extra_ui_rows = on_extra_ui_rows;
    hk.on_npc_ui_list = on_npc_ui_list;
    rivals::register_stage_hooks(rivals::Stage::Tribe, std::move(hk));

    savestrip::add_save_hooks(save_start, save_end);
    H->log(M, SK_INFO,
           "tribe_rivals: initialized (fix=%d setpt=%d planner=%d hut=%d tool=%d conq=%d rel=%d goal=%d)",
           (int)g_rivals_tribe_fix, (int)(a_SetPlayerTribe != 0), (int)(o_PlannerUpdate != nullptr),
           (int)(o_HutTD != nullptr), (int)(o_ToolTD != nullptr), (int)(o_SetConquered != nullptr),
           (int)(o_ApplyRel != nullptr), (int)(o_TribeGoalListener != nullptr));
}

std::string status_summary()
{
    char b[700];
    void* mt = tribe_of_player(my_id());
    int my_max_pop = (mt && a_MaxPop) ? thiscall<int>(a_MaxPop, mt) : 0;
    int hud_cap = -1;
    if (a_TribeHudPtr && skg::readable((void*)a_TribeHudPtr, 4)) {
        void* hud = *(void**)a_TribeHudPtr;
        if (hud && skg::readable(hud, 0x14))
            hud_cap = F<int>(hud, 0x10);
    }
    snprintf(b, sizeof b,
             "tribe_rivals: fix=%d active=%d swapped=%d orig_pt=%p my_tribe=%p my_pol=%08X my_food=%d "
             "my_tier=%u my_max_pop=%d hud_cap=%d pop_cap_fix=%d pop_overrides=%u hut_upgrades=%u "
             "planner_skipped=%u pvp_hits=%u pvp_blocked=%u hut_clamped=%u tool_pvp=%u conquer_blocked=%u "
             "gifts=%u raids=%u inf_earned=%u draft_unlocked=%u draft_payouts=%u species_swaps=%u "
             "pack_pets_spawned=%u pop_go_blocked=%u wipes=%u recovered=%u immune_blocked=%u immune_broken=%u "
             "polish=%d local_notices=%d foodmat_blocked=%u babies_capped=%u mission_blocked=%u tools_sold=%u peace_cleared=%u "
             "sleep_suppressed=%u npcs=%u win_needed=%d\n",
             (int)g_rivals_tribe_fix, (int)active(), (int)g_swapped, g_orig_pt, mt, tribe_pol(mt),
             mt ? tribe_food(mt) : 0, mt ? tribe_hut_tier(mt) : 0u, my_max_pop, hud_cap,
             (int)g_tribe_guest_pop_cap_fix, g_pop_cap_overrides, g_hut_upgrades, g_planner_skipped, g_pvp_hits,
             g_pvp_blocked, g_hut_clamped, g_tool_pvp_hits, g_conquer_blocked, g_gifts_done, g_raids_done,
             g_inf_earned, g_draft_unlocked, g_draft_payouts_applied, g_species_swaps, g_pack_pets_spawned,
             g_pop_gameover_blocked, g_wipes_detected, g_wipes_recovered, g_immune_blocked, g_immune_broken,
             (int)g_tribe_polish_fix, (int)g_tribe_local_notices_fix, g_foodmat_blocked, g_babies_capped,
             g_rival_mission_blocked, g_tools_sold, g_peace_aggro_cleared, g_sleep_suppressed, g_last_npc_count,
             g_last_win_needed);
    std::string out = b;
    double now = H ? H->time_seconds() : 0.0;
    if (is_host() && active()) {
        for (int p = 0; p < rivals::kMaxPlayers; p++) {
            const auto& ot = g_owned[p];
            if (!ot.ptr || !tribe_alive(ot.ptr, ot.serial)) {
                if (p > 0 && g_waiting_village[p]) {
                    snprintf(b, sizeof b, "  waiting pid=%d auto_form=%u\n", p, g_auto_form_count);
                    out += b;
                }
                continue;
            }
            uint32_t sp_key = 0;
            if (a_SpeciesSlot) {
                void* sp = thiscall<void*>(a_SpeciesSlot, ot.ptr, 0);
                if (sp && skg::readable(sp, kProfKeyOff + 4))
                    sp_key = F<uint32_t>(sp, kProfKeyOff);
            }
            int imm_s = (int)std::ceil(player_immune_remaining(g_wipe[p], now));
            snprintf(b, sizeof b,
                     "  assign pid=%d pol=%08X ptr=%p food=%d members=%u tools=0x%X species=%08X swapped=%d live=%d immune=%d planner_disabled=1\n",
                     p, ot.pol, ot.ptr, tribe_food(ot.ptr), (unsigned)tribe::members(ot.ptr).size(),
                     tribe_tools_mask(ot.ptr), sp_key, (int)ot.species_swapped, live_tribe_members(ot.ptr), imm_s);
            out += b;
        }
        for (void* t : tribe::all_tribes()) {
            if (is_player_owned_tribe(t) || is_reserved_tribe(t))
                continue;
            uint32_t np = tribe_pol(t);
            net::Vec3 p = tribe::tribe_pos(t);
            snprintf(b, sizeof b,
                     "  npc pol=%08X pos=(%.1f,%.1f,%.1f) rels=[p0=%s,p1=%s,p2=%s,p3=%s] prot=[p0=%d,p1=%d,p2=%d,p3=%d]\n",
                     np, p.x, p.y, p.z, npc_rel_name(g_npc_rels.get(0, np)), npc_rel_name(g_npc_rels.get(1, np)),
                     npc_rel_name(g_npc_rels.get(2, np)), npc_rel_name(g_npc_rels.get(3, np)),
                     (int)rivals::is_npc_protected(0, np), (int)rivals::is_npc_protected(1, np),
                     (int)rivals::is_npc_protected(2, np), (int)rivals::is_npc_protected(3, np));
            out += b;
        }
    } else if (is_guest() && active()) {
        for (const auto& e : g_guest_assign) {
            void* lt = find_tribe_by_pol_or_pos(e.tribe_pol, e.x, e.y, e.z);
            int imm_s = rivals::valid_player(e.player_id) ? (int)std::ceil(player_immune_remaining(g_wipe[e.player_id], now)) : 0;
            snprintf(b, sizeof b, "  assign pid=%u pol=%08X ptr=%p food=%d members=%u tools=0x%X live=%d immune=%d\n",
                     (unsigned)e.player_id, e.tribe_pol, lt, lt ? tribe_food(lt) : 0,
                     lt ? (unsigned)tribe::members(lt).size() : 0u, lt ? tribe_tools_mask(lt) : 0u,
                     live_tribe_members(lt), imm_s);
            out += b;
        }
        for (const auto& e : g_guest_npc_rels) {
            if (is_guest_assigned_tribe(e.npc_pol, e.x, e.y, e.z))
                continue;
            snprintf(b, sizeof b, "  npc pol=%08X pos=(%.1f,%.1f,%.1f) rel=%s prot=%d\n", e.npc_pol, e.x, e.y, e.z,
                     npc_rel_name(e.rel), (int)e.is_protected);
            out += b;
        }
    }
    return out;
}

// ---- Console & test subcommands (`coop.tribe rivals ...`) ----
std::string debug_cmd(const std::vector<std::string>& a)
{
    // a[0] == "rivals"
    if (a.size() <= 1 || a[1] == "status")
        return status_summary();

    if (a[1] == "gift" && a.size() >= 5) {
        GiftKind kind = a[2] == "food" ? GiftKind::Food : a[2] == "tool" ? GiftKind::Tool : (GiftKind)0;
        uint8_t to = (uint8_t)atoi(a[3].c_str());
        int32_t val = (int32_t)atoi(a[4].c_str());
        std::string err = request_gift(to, kind, val);
        return err.empty() ? "ok: gift sent\n" : ("error: " + err + "\n");
    }

    if (a[1] == "raid" && a.size() >= 3) {
        uint8_t vic = (uint8_t)atoi(a[2].c_str());
        int32_t amt = a.size() >= 4 ? (int32_t)atoi(a[3].c_str()) : kDefaultRaidFoodSteal;
        if (!active())
            return "error: tribe rivals inactive\n";
        if (!rivals::at_war(my_id(), vic))
            return "error: not at war\n";
        if (is_host()) {
            host_try_war_food_raid(0, vic, amt);
            return "ok: raid applied\n";
        }
        net::Writer w;
        write_pvp_hit(w, {my_id(), vic, PvpHitKind::RaidFood, 0, (float)amt});
        rivals::send_faction_to(0, rivals::Stage::Tribe, wire::rivals_faction::SK_PVP_HIT, w);
        return "ok: raid requested\n";
    }

    if (a[1] == "form_npc" && is_host()) {
        if (!tribe::a_NpcCtrl || !tribe::o_Form)
            return "error: NpcTribeController not available\n";
        void* ctrl = skg::cdecl_call<void*>(tribe::a_NpcCtrl);
        if (!ctrl)
            return "error: no controller\n";
        size_t before = tribe::all_tribes().size();
        void* made = tribe::form_npc_tribe(ctrl, 0);
        size_t after = tribe::all_tribes().size();
        char b[120];
        snprintf(b, sizeof b, "%s: formed npc tribe raw=%p al=%d (count=%u->%u)\n",
                 npc_tribe_formed(before, after) ? "ok" : "no_change", made, (int)(((uintptr_t)made & 0xFFu) != 0),
                 (unsigned)before, (unsigned)after);
        return b;
    }

    if (a[1] == "setrel" && a.size() >= 5 && is_host()) {
        uint8_t pid = (uint8_t)atoi(a[2].c_str());
        uint32_t np = (uint32_t)strtoul(a[3].c_str(), nullptr, 0);
        int rv = atoi(a[4].c_str());
        if (!rivals::valid_player(pid) || rv < 0 || rv > (int)NpcRel::Conquered)
            return "error: bad args\n";
        NpcRel prev = g_npc_rels.get(pid, np);
        NpcRel next = (NpcRel)rv;
        g_npc_rels.set(pid, np, next);
        if (next != prev) {
            if (next == NpcRel::Allied) {
                note_subjugation_time(pid);
                maybe_award_npc_chronicle_points(pid, np, false); // GD-43
                if (pid != 0)
                    history::record_tribe_outcome(pid, true);
            } else if (next == NpcRel::Conquered) {
                note_subjugation_time(pid);
                maybe_award_npc_chronicle_points(pid, np, true); // GD-43
                if (pid != 0)
                    history::record_tribe_outcome(pid, false);
            }
        }
        void* pt = tribe_of_player(pid);
        if (pt && rel_mgr())
            apply_rel_internal(rel_mgr(), np, tribe_pol(pt), (NpcRel)rv);
        host_sync_npc_rels_to_guests();
        return "ok: setrel applied\n";
    }

    if (a[1] == "addfood" && a.size() >= 4 && is_host()) {
        uint8_t pid = (uint8_t)atoi(a[2].c_str());
        int32_t delta = (int32_t)atoi(a[3].c_str());
        void* pt = tribe_of_player(pid);
        if (!pt)
            return "error: no tribe for player\n";
        tribe_add_food(pt, delta);
        if (pid != 0)
            host_send_food(pid, true);
        char b[64];
        snprintf(b, sizeof b, "ok: pid=%u food=%d\n", (unsigned)pid, tribe_food(pt));
        return b;
    }

    if (a[1] == "unlock_tool" && a.size() >= 4 && is_host()) {
        uint8_t pid = (uint8_t)atoi(a[2].c_str());
        int kind = atoi(a[3].c_str());
        void* pt = tribe_of_player(pid);
        if (!pt || kind < kMinToolKind || kind > kMaxToolKind)
            return "error: bad args\n";
        if (pid == 0)
            unlock_tool_local(kind, pt);
        else if (a_SetToolPurchased && skg::readable(pt, 0x19DC))
            thiscall<void>(a_SetToolPurchased, pt, kind);
        host_send_food(pid, true);
        char b[64];
        snprintf(b, sizeof b, "ok: pid=%u tools=0x%X\n", (unsigned)pid, tribe_tools_mask(pt));
        return b;
    }

    if (a[1] == "swap_species" && a.size() >= 3 && is_host()) {
        uint8_t pid = (uint8_t)atoi(a[2].c_str());
        if (!rivals::valid_player(pid) || pid == 0 || !g_owned[pid].ptr)
            return "error: no guest tribe\n";
        void* prof = nullptr;
        if (a.size() >= 4) {
            uint32_t inst = (uint32_t)strtoul(a[3].c_str(), nullptr, 0);
            prof = game::species_by_key({inst, 0x2B978C46u, 0x40626200u});
        } else {
            // Pick host's player species or any distinct species profile from existing tribes/animals
            void* cur = a_SpeciesSlot ? thiscall<void*>(a_SpeciesSlot, g_owned[pid].ptr, 0) : nullptr;
            void* hsp = a_SpeciesSlot && g_owned[0].ptr ? thiscall<void*>(a_SpeciesSlot, g_owned[0].ptr, 0) : nullptr;
            if (hsp && hsp != cur)
                prof = hsp;
        }
        if (!prof)
            return "error: no species profile found\n";
        bool ok = swap_tribe_species(g_owned[pid], prof);
        host_broadcast_assign();
        char b[96];
        snprintf(b, sizeof b, "%s: pid=%u species=%08X\n", ok ? "ok" : "error", (unsigned)pid,
                 g_owned[pid].swapped_key[0]);
        return b;
    }

    if (a[1] == "test_sell" && is_guest()) {
        int want_kind = a.size() >= 3 ? atoi(a[2].c_str()) : 1;
        void* mt = tribe_of_player(my_id());
        if (!mt || !o_CommunityEditorSell)
            return "error: no guest tribe or sell hook\n";
        void* tool = nullptr;
        for (void* tl : tribe::tribe_tools(mt)) {
            if (tribe::tool_type(tl) == want_kind) {
                tool = tl;
                break;
            }
        }
        if (!tool) {
            net::Vec3 p = tribe::tribe_pos(mt);
            p.x += 5.0f;
            tool = tribe::make_tool_in(mt, want_kind, p);
        }
        if (!tool)
            return "error: no tool to sell\n";
        void* sp = vcall<void*>(tool, 0x0C / 4, kSpatialObjectTypeId);
        if (!sp)
            return "error: spatial cast failed\n";
        uint8_t dummy_editor[0x80] = {}; // +0x40 == nullptr so o_CommunityEditorSell exits cleanly after hook inspection
        uint32_t before = g_tools_sold;
        h_CommunityEditorSell(dummy_editor, sp);
        bool removed = tribe::remove_tool(tool);
        // Probe cTribe::GetToolByType path (iterate tribe tools & call vt+0x58) to prove zero dangling tool pointers
        int scanned = 0;
        for (void* tl : tribe::tribe_tools(mt)) {
            if (tl) {
                (void)tribe::tool_type(tl);
                scanned++;
            }
        }
        char b[128];
        snprintf(b, sizeof b, "ok: kind=%d sold=%u->%u removed=%d scanned=%d\n", want_kind, before, g_tools_sold,
                 (int)removed, scanned);
        return b;
    }

    if (a[1] == "hit_npc_hut" && a.size() >= 5 && is_host()) {
        uint8_t att_p = (uint8_t)atoi(a[2].c_str());
        uint32_t np = (uint32_t)strtoul(a[3].c_str(), nullptr, 0);
        float dmg = (float)atof(a[4].c_str());
        void* at = tribe_of_player(att_p);
        void* vt = find_tribe_by_pol_or_pos(np, 0.f, 0.f, 0.f);
        if (!at || !vt || is_player_owned_tribe(vt) || !skg::readable(vt, 0x36C))
            return "error: npc tribe missing\n";
        void* hut = F<void*>(vt, 0x368);
        if (!hut || !skg::readable(hut, 0x160))
            return "error: npc hut missing\n";
        auto ams = tribe::members(at);
        void* att_comb = !ams.empty() ? (uint8_t*)ams[0] + 0x5A8 : nullptr;
        float before = F<float>(hut, 0x120 + 0x38);
        static const float zero[3] = {0, 0, 0};
        vcall<int>((uint8_t*)hut + 0x120, 0x18 / 4, dmg, tribe_pol(at), 0, zero, att_comb);
        float after = F<float>(hut, 0x120 + 0x38);
        char b[128];
        snprintf(b, sizeof b, "npc_hut pol=%08X hp %.2f -> %.2f conquered=%d pop_go_blocked=%u rel=%s\n", np, before,
                 after, (int)tribe_conquered(vt), g_pop_gameover_blocked, npc_rel_name(g_npc_rels.get(att_p, np)));
        return b;
    }

    if (a[1] == "hit_hut" && a.size() >= 5 && is_host()) {
        uint8_t att_p = (uint8_t)atoi(a[2].c_str());
        uint8_t vic_p = (uint8_t)atoi(a[3].c_str());
        float dmg = (float)atof(a[4].c_str());
        void* at = tribe_of_player(att_p);
        void* vt = tribe_of_player(vic_p);
        if (!at || !vt || !skg::readable(vt, 0x36C))
            return "error: tribe missing\n";
        void* hut = F<void*>(vt, 0x368);
        if (!hut || !skg::readable(hut, 0x160))
            return "error: hut missing\n";
        auto ams = tribe::members(at);
        void* att_comb = !ams.empty() ? (uint8_t*)ams[0] + 0x5A8 : nullptr;
        float before = F<float>(hut, 0x120 + 0x38);
        static const float zero[3] = {0, 0, 0};
        vcall<int>((uint8_t*)hut + 0x120, 0x18 / 4, dmg, tribe_pol(at), 0, zero, att_comb);
        float after = F<float>(hut, 0x120 + 0x38);
        char b[96];
        snprintf(b, sizeof b, "hut hp %.2f -> %.2f conquered=%d clamped=%u blocked=%u\n", before, after,
                 (int)tribe_conquered(vt), g_hut_clamped, g_pvp_blocked);
        return b;
    }

    if (a[1] == "hit_member" && a.size() >= 5 && is_host()) {
        uint8_t att_p = (uint8_t)atoi(a[2].c_str());
        uint8_t vic_p = (uint8_t)atoi(a[3].c_str());
        float dmg = (float)atof(a[4].c_str());
        void* at = tribe_of_player(att_p);
        void* vt = tribe_of_player(vic_p);
        if (!at || !vt)
            return "error: tribe missing\n";
        auto ams = tribe::members(at);
        auto vms = tribe::members(vt);
        if (ams.empty() || vms.empty())
            return "error: no members\n";
        void* ac = ams[0];
        for (void* c : ams) {
            if (c && !game::is_dead(c) && game::health(c) > 0.0f) {
                ac = c;
                break;
            }
        }
        void* vc = vms[0];
        for (void* c : vms) {
            if (c && !game::is_dead(c) && game::health(c) > 0.0f) {
                vc = c;
                break;
            }
        }
        float before = F<float>(vc, 0x5E0);
        static const float zero[3] = {0, 0, 0};
        vcall<int>((uint8_t*)vc + 0x5A8, 0x18 / 4, dmg, tribe_pol(at), 2, zero, (uint8_t*)ac + 0x5A8);
        float after = F<float>(vc, 0x5E0);
        char b[96];
        snprintf(b, sizeof b, "member hp %.2f -> %.2f pvp_hits=%u blocked=%u\n", before, after, g_pvp_hits, g_pvp_blocked);
        return b;
    }

    if (a[1] == "hit_tool" && a.size() >= 5 && is_host()) {
        uint8_t att_p = (uint8_t)atoi(a[2].c_str());
        uint8_t vic_p = (uint8_t)atoi(a[3].c_str());
        float dmg = (float)atof(a[4].c_str());
        void* at = tribe_of_player(att_p);
        void* vt = tribe_of_player(vic_p);
        if (!at || !vt)
            return "error: tribe missing\n";
        void* tool = nullptr;
        for (void* tl : tribe::tribe_tools(vt))
            if (tribe::tool_type(tl) != 10) { // skip indestructible firepit
                tool = tl;
                break;
            }
        if (!tool) {
            // Create a damageable tool (type 1 = Stone Axe rack) next to village for testing if none exists
            net::Vec3 p = tribe::tribe_pos(vt);
            p.x += 5.0f;
            tool = tribe::make_tool_in(vt, 1, p);
        }
        if (!tool || !skg::readable(tool, 0x160))
            return "error: no tool\n";
        auto ams = tribe::members(at);
        void* att_comb = !ams.empty() ? (uint8_t*)ams[0] + 0x5A8 : nullptr;
        float before = F<float>(tool, 0x120 + 0x38);
        static const float zero[3] = {0, 0, 0};
        vcall<int>((uint8_t*)tool + 0x120, 0x18 / 4, dmg, tribe_pol(at), 2, zero, att_comb);
        float after = F<float>(tool, 0x120 + 0x38);
        char b[96];
        snprintf(b, sizeof b, "tool hp %.2f -> %.2f tool_pvp=%u blocked=%u\n", before, after, g_tool_pvp_hits,
                 g_pvp_blocked);
        return b;
    }

    if ((a[1] == "music_win" || a[1] == "gift_win") && a.size() >= 4 && is_host()) {
        uint8_t pid = (uint8_t)atoi(a[2].c_str());
        uint32_t np = (uint32_t)strtoul(a[3].c_str(), nullptr, 0);
        void* pt = tribe_of_player(pid);
        void* mgr = rel_mgr();
        if (!pt || !mgr || !a_RelApply)
            return "error: missing tribe or rel mgr\n";
        uint32_t ev = (a[1] == "music_win") ? kRelEventSocial : kRelEventGift;
        (void)thiscall<float>(a_RelApply, mgr, np, tribe_pol(pt), ev, 1.0f);
        char b[96];
        snprintf(b, sizeof b, "ok: %s inf_bal=%d inf_earned=%u\n", a[1].c_str(),
                 (int)rivals::influence_balance(pid), g_inf_earned);
        return b;
    }

    if (a[1] == "set_pack_pets" && a.size() >= 4 && is_host()) {
        uint8_t pid = (uint8_t)atoi(a[2].c_str());
        if (!rivals::valid_player(pid))
            return "error: bad pid\n";
        std::vector<uint32_t> sps;
        if (a[3] == "auto") {
            struct Collect {
                std::vector<uint32_t> out;
                void* pt = nullptr;
            } col{{}, tribe::player_tribe()};
            game::for_each_object(
                [](void* o, uint32_t noun, void* u) {
                    auto* c = (Collect*)u;
                    if (noun != 0x18EB45Eu || !game::listed(o, 0x18EB45Eu) || game::is_dead(o))
                        return true;
                    if (tribe::is_domesticated_animal(o, c->pt))
                        return true;
                    uint32_t sp = game::species_instance(o);
                    if (sp && std::find(c->out.begin(), c->out.end(), sp) == c->out.end()) {
                        c->out.push_back(sp);
                        if (c->out.size() >= kMaxPackPets)
                            return false;
                    }
                    return true;
                },
                &col);
            sps = std::move(col.out);
        } else {
            for (size_t i = 3; i < a.size(); i++) {
                uint32_t sp = (uint32_t)strtoul(a[i].c_str(), nullptr, 0);
                if (sp)
                    sps.push_back(sp);
            }
        }
        record_pack_pets(g_pack_pets, pid, sps);
        g_pack_pets.spawned[pid] = false;
        host_spawn_pack_pets_for(pid);
        void* t = tribe_of_player(pid);
        auto dom = tribe_dom_pet_species(t);
        char b[160];
        snprintf(b, sizeof b, "ok: pid=%u recorded=%u dom_pets=%u pack_pets_spawned=%u\n", (unsigned)pid,
                 (unsigned)g_pack_pets.species[pid].size(), (unsigned)dom.size(), g_pack_pets_spawned);
        return b;
    }

    if (a[1] == "pets") {
        uint8_t pid = a.size() >= 3 ? (uint8_t)atoi(a[2].c_str()) : my_id();
        void* t = tribe_of_player(pid);
        auto dom = tribe_dom_pet_species(t);
        char b[160];
        snprintf(b, sizeof b, "pets pid=%u tribe=%p dom_count=%u pack_pets_spawned=%u recorded=%u spawned_flag=%d:",
                 (unsigned)pid, t, (unsigned)dom.size(), g_pack_pets_spawned,
                 rivals::valid_player(pid) ? (unsigned)g_pack_pets.species[pid].size() : 0u,
                 rivals::valid_player(pid) ? (int)g_pack_pets.spawned[pid] : 0);
        std::string out = b;
        for (uint32_t sp : dom) {
            char sb[16];
            snprintf(sb, sizeof sb, " %08X", sp);
            out += sb;
        }
        out += "\n";
        return out;
    }

    if (a[1] == "use_ability" && a.size() >= 3) {
        int ab_type = atoi(a[2].c_str());
        if (!tribe_logic::is_consequence_ability_type(ab_type))
            return "error: ability type must be 52..57\n";
        if (!is_guest())
            return "error: guest only\n";
        bool sent = tribe::guest_request_consequence_ability(ab_type);
        char b[96];
        snprintf(b, sizeof b, "%s: ability=%d (%s)\n", sent ? "ok" : "disabled", ab_type,
                 tribe_logic::consequence_ability_name(ab_type));
        return b;
    }

    if (a[1] == "wipe_timing" && a.size() >= 4) {
        g_wipe_respawn_delay = std::clamp(atof(a[2].c_str()), 0.5, 300.0);
        g_wipe_immune_duration = std::clamp(atof(a[3].c_str()), 0.0, 3600.0);
        char b[96];
        snprintf(b, sizeof b, "ok: respawn_delay=%.1f immune_duration=%.1f\n", g_wipe_respawn_delay,
                 g_wipe_immune_duration);
        return b;
    }

    if (a[1] == "wipe_all" && a.size() >= 4 && is_host()) {
        uint8_t att_p = (uint8_t)atoi(a[2].c_str());
        uint8_t vic_p = (uint8_t)atoi(a[3].c_str());
        void* at = tribe_of_player(att_p);
        void* vt = tribe_of_player(vic_p);
        if (!at || !vt)
            return "error: tribe missing\n";
        auto ams = tribe::members(at);
        void* att_comb = !ams.empty() ? (uint8_t*)ams[0] + 0x5A8 : nullptr;
        auto vms = tribe::members(vt);
        static const float zero[3] = {0, 0, 0};
        int hits = 0;
        for (void* vc : vms) {
            if (!vc || game::is_dead(vc) || game::health(vc) <= 0.0f)
                continue;
            vcall<int>((uint8_t*)vc + 0x5A8, 0x18 / 4, 5000.0f, tribe_pol(at), 2, zero, att_comb);
            // A chieftain knocked to ~0.3 HP while others were still alive takes one more hit once last
            if (!game::is_dead(vc) && game::health(vc) > 0.0f)
                vcall<int>((uint8_t*)vc + 0x5A8, 0x18 / 4, 5000.0f, tribe_pol(at), 2, zero, att_comb);
            hits++;
        }
        // Final pass in case chieftain survived first pass at 0.3 HP before last villager dropped
        for (void* vc : tribe::members(vt)) {
            if (!vc || game::is_dead(vc) || game::health(vc) <= 0.0f)
                continue;
            vcall<int>((uint8_t*)vc + 0x5A8, 0x18 / 4, 5000.0f, tribe_pol(at), 2, zero, att_comb);
        }
        char b[128];
        snprintf(b, sizeof b, "ok: hits=%d live_after=%d up=%d pop_go_blocked=%u\n", hits, live_tribe_members(vt),
                 tribe_up_count(vt), g_pop_gameover_blocked);
        return b;
    }

    if (a[1] == "kill_one" && a.size() >= 4 && is_host()) {
        uint8_t att_p = (uint8_t)atoi(a[2].c_str());
        uint8_t vic_p = (uint8_t)atoi(a[3].c_str());
        void* at = tribe_of_player(att_p);
        void* vt = tribe_of_player(vic_p);
        if (!at || !vt)
            return "error: tribe missing\n";
        auto ams = tribe::members(at);
        void* ac = !ams.empty() ? ams[0] : nullptr;
        for (void* c : ams)
            if (c && !game::is_dead(c) && game::health(c) > 0.0f) {
                ac = c;
                break;
            }
        void* att_comb = ac ? (uint8_t*)ac + 0x5A8 : nullptr;
        int live_before = live_tribe_members(vt);
        int up_before = tribe_up_count(vt);
        void* target = nullptr;
        void* ch = skg::readable(vt, 0x120) ? F<void*>(vt, 0x11C) : nullptr;
        // Prefer killing non-chieftain members first so the chieftain drops last (or alone)
        for (void* vc : tribe::members(vt)) {
            if (!vc || game::is_dead(vc) || game::health(vc) <= 0.0f)
                continue;
            if (!target || (target == ch && vc != ch))
                target = vc;
        }
        static const float zero[3] = {0, 0, 0};
        if (target) {
            vcall<int>((uint8_t*)target + 0x5A8, 0x18 / 4, 5000.0f, tribe_pol(at), 2, zero, att_comb);
            if (!game::is_dead(target) && game::health(target) > 0.0f)
                vcall<int>((uint8_t*)target + 0x5A8, 0x18 / 4, 5000.0f, tribe_pol(at), 2, zero, att_comb);
        }
        char b[160];
        snprintf(b, sizeof b, "ok: killed=%d live=%d->%d up=%d->%d pop_go_blocked=%u\n", target ? 1 : 0, live_before,
                 live_tribe_members(vt), up_before, tribe_up_count(vt), g_pop_gameover_blocked);
        return b;
    }

    if (a[1] == "baby" && a.size() >= 3 && is_host()) {
        uint8_t pid = (uint8_t)atoi(a[2].c_str());
        void* t = tribe_of_player(pid);
        if (!t)
            return "error: tribe missing\n";
        int before = (int)tribe::members(t).size();
        int f_before = tribe_food(t);
        if (pid == 0) {
            auto chk = can_spawn_tribe_baby(std::max(live_tribe_members(t), before), tribe_hut_tier(t), f_before, 10);
            if (!chk.allowed)
                return std::string("error: ") + chk.reason + "\n";
            if (tribe::spawn_member(t, 0, 0))
                tribe_add_food(t, -10);
        } else {
            handle_guest_baby(pid, 0.f, 0.f, 0.f);
        }
        int after = (int)tribe::members(t).size();
        char b[96];
        snprintf(b, sizeof b, "%s: members %d->%d food %d->%d\n", after > before ? "ok" : "failed", before, after,
                 f_before, tribe_food(t));
        return b;
    }

    if (a[1] == "check_foodmat" && a.size() >= 3) {
        uint8_t pid = (uint8_t)atoi(a[2].c_str());
        void* vt = tribe_of_player(pid);
        if (!vt || !skg::readable(vt, 0x264))
            return "error: tribe missing\n";
        void* fm = F<void*>(vt, 0x260);
        if (!fm)
            return "error: foodmat missing\n";
        int res = override_choose_action(fm, 0x21);
        char b[96];
        snprintf(b, sizeof b, "foodmat pid=%u obj=%p action=%d blocked=%u\n", (unsigned)pid, fm, res, g_foodmat_blocked);
        return b;
    }

    return "usage: coop.tribe rivals [status|gift food|tool <pid> <val>|raid <pid> [amt]|form_npc|setrel <pid> <pol> <0..5>|addfood <pid> <d>|unlock_tool <pid> <k>|swap_species <pid> [key]|hit_hut|hit_member|hit_tool|music_win|gift_win|set_pack_pets <pid> <spec...|auto>|pets [pid]|use_ability <52..57>|wipe_timing <respawn_s> <immune_s>|wipe_all <att> <vic>|baby <pid>|check_foodmat <pid>]\n";
}

} // namespace tribe_rivals
#endif // !TRIBE_RIVALS_TEST_ONLY
