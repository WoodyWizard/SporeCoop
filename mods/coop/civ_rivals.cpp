// Civilization Rivals mode runtime implementation (WP-R5 of 0.8.0, BUG-1549, docs/11-rivals.md 11.3.4, 11.4-11.9).
#include "civ_rivals.h"
#include "pause_guard_rt.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "call_guard.h"
#include "civ_internal.h"
#include "civ_wallet.h"
#include "fixes.h"
#include "game.h"
#include "history.h"
#include "history_logic.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "rivals.h"
#include "savestrip.h"
#include "space_rivals.h"
#include "species_line.h"
#include "sporekit_game.hpp"
#include "tribe.h"
#include "tribe_rivals.h"
#include "wire/rivals_faction.h"

namespace civ {
extern void* g_buy_capture_city;
} // namespace civ
namespace coop_core {
uint32_t peer_mode(uint8_t id);
} // namespace coop_core

namespace civ_rivals {

using namespace civ_rivals_logic;
using civ::C;
using civ::F;
using civ::H;
using civ::M;
using skg::thiscall;
using skg::vcall;

// BUG-1549: master switch for Civilization Rivals mode (own NPC nation takeover, guest perspective swap,
// per-player NPC diplomacy & influence, war PvP & ordinary city capture, capital inviolability & superweapon
// protection, alliance gifts & trade, >50% NPC cities win -> catch-up -> Civ draft).
// Off (SPORE_FIX_OFF=rivals.civ): disables all Civ Rivals mechanics and restores Together behavior.
static bool g_fix_rivals_civ = true;
COOP_FIX("rivals.civ", "BUG-1549", g_fix_rivals_civ,
         "civ: Civilization Rivals mode (own nation takeover, perspective swap, per-player NPC diplomacy, war city capture, inviolable capital, draft)");

// BUG-1563: guarantee that a guest's taken-over NPC nation & capital city specialty matches the player's Tribe
// consequence card when no naturally matching free NPC exists on the planet (host + guest sync).
static bool g_fix_civ_spec_convert = true;
COOP_FIX("rivals.civ_spec_convert", "BUG-1563", g_fix_civ_spec_convert,
         "civ: convert taken-over guest nation and capital city specialty to match the player's Tribe card");

// BUG-1590: allow a Civ Rivals guest to choose or switch their starting nation specialty (Military / Religious /
// Economic) via F9 -> Rivals (or Tribe card mid-game pick / console) while they still own only their starting capital.
static bool g_fix_civ_spec_pick = true;
COOP_FIX("rivals.civ_spec_pick", "BUG-1590", g_fix_civ_spec_pick,
         "civ: allow Civ Rivals guests to choose their starting nation specialty (Military/Religious/Economic) before capturing a second city");

// BUG-1563: validate and deduct guest superweapon costs directly on mWealth (+0x98) in Civ Rivals so guest
// superweapons cannot bypass insufficient funds or trigger NPC budget refill on mIsPlayer == 0 civilizations.
static bool g_fix_civ_sw_spend = true;
COOP_FIX("rivals.civ_sw_spend", "BUG-1563", g_fix_civ_sw_spend,
         "civ: validate and deduct guest superweapon mWealth cost directly in Civ Rivals");

// BUG-1581: protect guest superweapon targeting/firing by borrowing +0x470 tools and +0x490 timers on guest civs.
static bool g_fix_civ_guest_sw = true;
COOP_FIX("rivals.civ_guest_sw", "BUG-1581", g_fix_civ_guest_sw,
         "civ: borrow superweapon tool & timer vectors for guest NPC-origin civilizations so guest superweapons never crash");

// BUG-1581: persist player_key -> pol_id across disconnects/rejoins (and host store) so reconnecting guests keep their nation.
static bool g_fix_civ_rejoin_nation = true;
COOP_FIX("rivals.civ_rejoin_nation", "BUG-1581", g_fix_civ_rejoin_nation,
         "civ: remember each player's rival nation across disconnects and reloads so rejoining guests reclaim their original nation");

// BUG-1581: prefer large (non-small / highest building-slot) free NPC starting cities for guests.
static bool g_fix_civ_large_start = true;
COOP_FIX("rivals.civ_large_start", "BUG-1581", g_fix_civ_large_start,
         "civ: prefer large starting cities for guests in Civ Rivals instead of small coastal cities");

// BUG-1581: credit vanilla diplomatic Sporebucks gifts (event 0x0526E4F2; note 0x0526E4FB is "Took over our Spice derrick") to the recipient rival player's mWealth.
static bool g_fix_civ_diplo_gift = true;
COOP_FIX("rivals.civ_diplo_gift", "BUG-1581", g_fix_civ_diplo_gift,
         "civ: credit vanilla diplomatic gifts of Sporebucks to the recipient player's wealth in Civ Rivals");

// BUG-1581: prevent NPCs from ruining a protected player capital into a permanent softlock.
static bool g_fix_civ_capital_softlock = true;
COOP_FIX("rivals.civ_capital_softlock", "BUG-1581", g_fix_civ_capital_softlock,
         "civ: repel NPC sieges on protected player capitals so capitals are not softlocked in permanent ruins");

// BUG-1592: center the guest camera on their own assigned capital city on entering Civ Rivals.
static bool g_fix_civ_guest_camera = true;
COOP_FIX("rivals.civ_guest_camera", "BUG-1592", g_fix_civ_guest_camera,
         "civ: center guest camera on their own capital city after perspective swap in Civ Rivals");

// BUG-1612: relay guest vanilla diplomacy SpendMoney calls (mercenary hires, tribute demands, peace treaties, NPC gifts)
// to host so guests cannot hire mercenaries or bribe NPCs for free while SK_ASSIGN restores their pre-spend wealth.
static bool g_fix_civ_diplo_spend = true;
COOP_FIX("rivals.civ_diplo_spend", "BUG-1612", g_fix_civ_diplo_spend,
         "civ: relay guest vanilla diplomacy Sporebucks spends (mercenaries, tribute, peace, NPC gifts) to host in Civ Rivals");

// BUG-2046: relay incoming NPC diplomacy comm alerts (war/peace/alliance/hostile/comm events) to Civ Rivals guests.
static bool g_fix_rivals_npc_comm_alerts = true;
COOP_FIX("civ.rivals_npc_comm_alerts", "BUG-2046", g_fix_rivals_npc_comm_alerts,
         "civ: relay incoming NPC diplomacy comm alerts to Civ Rivals guests via CreateCivCommEvent and feed notices");

// ---- Game addresses ----
static uintptr_t a_GetPlayerCiv = 0;
static uintptr_t a_GetPlayerPol = 0;
static uintptr_t a_CityIsPlayerOwned = 0;
static uintptr_t a_CitySetPlayerOwned = 0;
static uintptr_t a_CitySetSpecialty = 0;
static uintptr_t a_CivRefreshUnlocks = 0;
static uintptr_t a_CivAI = 0;
static uintptr_t a_CivIncomeTick = 0;
static uintptr_t a_CivSetSpeciesKey = 0;
static uintptr_t a_CivSetDesign = 0;
static uintptr_t a_CanTargetSW = 0;
static uintptr_t a_LaunchGlobalSW = 0;
static uintptr_t a_LaunchFanaticalFrenzy = 0;
static uintptr_t a_LaunchGlobalMerger = 0;
static uintptr_t a_TerrainCursorGet = 0;
static uintptr_t a_TerrainCursorSetObj = 0;
static uintptr_t a_TradeDelivery = 0;
static uintptr_t a_RelMgrGet = 0;
static uintptr_t a_RelCalc = 0;
static uintptr_t a_RelCalcAbs = 0;
static uintptr_t a_RelApply = 0;
static uintptr_t a_GameCivGet = 0;
static uintptr_t a_GameCivShowWon = 0;
static uintptr_t a_SimCamGet = 0;
static uintptr_t a_SimCamGoTo = 0;
static uintptr_t a_CityCenterPt = 0;
static uintptr_t a_CityChangeOwner = 0;
static uintptr_t a_RelAllyWar = 0;
static uintptr_t a_RelSizeNpc = 0;
static uintptr_t a_RelSpecCompat = 0;
static uintptr_t a_RelNemesis = 0;
static uintptr_t a_RelBorder = 0;
static uintptr_t a_PickAttackTarget = 0;
static uintptr_t a_PickNemesis = 0;
static uintptr_t a_CivCommAction = 0;
static uintptr_t a_CivRespondTrade = 0;
static uintptr_t a_CivDismissComm = 0;
static uintptr_t a_CivSetHiredTarget = 0;
static uintptr_t a_CivRequestTrade = 0;
static uintptr_t a_CityRemoveTradeByPol = 0;
static uintptr_t a_CityCaptureFromTalk = 0;
static uintptr_t a_UpdateHolomessiah = 0; // P0-15: cCity::UpdateHolomessiah (EP1 0x00BEAD00, GOG16 0x00BEACE0 = CaptureFromTalk + 0xF00)
static uintptr_t a_ClockElapsed_riv = 0;  // P0-15: SporeCoop::Clock_Elapsed (EP1 0x00BC3300)
static uintptr_t a_LaunchTargetedSW = 0;  // P1-34: SporeCoop::City_LaunchTargetedSW (EP1 0x00BDC2F0)
static uintptr_t a_CivBuyCities = 0;      // P1-33: cCivilization::BuyCities (EP1 0x00BF12B0)
static uintptr_t a_RelLevel = 0;          // P1-36: Simulator::cRelationshipManager::GetRelationshipLevel (EP1 0x00D008E0)
static uintptr_t a_CityIsMusicActive = 0; // P2-04: cCity::IsMusicActive (EP1 0x00BDA0F0)
static uintptr_t a_RecordFoughtEnemy = 0; // P2-05: cRelationshipManager::RecordFoughtEnemyEvent (EP1 0x00D062B0)
static uintptr_t a_RecordFoughtEnemy_PlayerCiv_Ret = 0; // P2-05: return address inside RecordFoughtEnemyEvent (+0x2D = 0x00D062DD)
static uintptr_t a_PlayerDiff = 0;        // P2-05: SporeCoop::cPlayer_DifficultyLevel (EP1 0x00C755C0)
static uintptr_t a_IsAirUnlocked = 0;
static uintptr_t a_CanBuyCity = 0;
static uintptr_t a_CommMgrGet = 0;
static uintptr_t a_CreateCivCommEvent = 0;
static uintptr_t a_ShowCommEvent = 0;
static uintptr_t a_CommRemovePtr = 0;
static uintptr_t a_CommClose = 0;
static uintptr_t a_MsgMgrGet = 0;
static uintptr_t a_GetActivePlanetRec = 0;
static uintptr_t a_GetPlanetID = 0;
static uintptr_t a_CivGetSwTool_riv = 0;
static uintptr_t a_AssignCommRelPanel = 0;       // pass2 (#303 #3): EP1 0x00E064D0 (ret 8)
static uintptr_t a_AssignFreeCommRelPanel = 0;   // pass2 (#303 #3): EP1 0x00E06610 (ret 4; audit typo 0xE06630 is mid-insn)
static uintptr_t a_GetSuperweaponKind = 0;       // pass2 (#303 #4): EP1 0x00E053A0 (__cdecl int(uint32_t))
static uintptr_t a_EstablishTradeRouteOrder = 0; // pass2 (#302 #26): EP1 0x00DCA090 (__cdecl bool)
static uintptr_t a_StealEnemySpiceGeyser = 0;    // pass2 (#320 #7): EP1 0x00BF9FB0 (plain ret)

constexpr uint32_t kRelDelta = 0x530CF07; // raw delta relationship event (wsync.cpp)
constexpr uintptr_t kCivWealth = 0x98;
constexpr uintptr_t kCivCityMusic = 0x274; // P2-04: cCivilization::mCityMusic (verified EP1 0x00BFC439)
constexpr uintptr_t kCivLevel = 0x298;    // cCivilization city tier: 2=1..3 cities, 3=4+ (Air unlocked), 4=all
constexpr uintptr_t kCivMusicCity = 0x454; // P2-04: cCivilization::mMusicCity (verified EP1 0x00BFC443)
constexpr uintptr_t kCivSwTools = 0x470;  // eastl::vector<intrusive_ptr<cSpaceToolData>> (12 entries on player civ, empty on NPC)
constexpr uintptr_t kCivSwTimers = 0x490; // eastl::vector<cGameTime> (12 entries, stride 0x20)
constexpr uintptr_t kCivDomesticBudget = 0x4AC;
constexpr uintptr_t kCivExpansionBudget = 0x4B0;
constexpr uintptr_t kCivIsPlayer = 0x89;
constexpr uintptr_t kCivIsSmall = 0x8A;
constexpr uintptr_t kCivSelectable = 0xD4;
constexpr uintptr_t kCityHarborPos = 0x32C; // cCity harbor Vec3 (zero iff landlocked, 0x00E2BC14)
constexpr uintptr_t kCityIsPlayer = 0x33C;
constexpr uintptr_t kCitySmallFlag = 0x519; // cCity mbSmallCity (verified at 0x00BF21C3)
constexpr uintptr_t kCitySpatialOff = 0x120;

// ---- Hook originals ----
using GetPlayerCiv_t = void*(SK_THISCALL*)(void*);
using GetPlayerPol_t = uint32_t(SK_THISCALL*)(void*);
using CityIsPlayer_t = bool(SK_THISCALL*)(void*);
using CivAI_t = void(SK_THISCALL*)(void*);
using CanTargetSW_t = bool(SK_CDECL*)(int, const float*);
using LaunchGlobalSW_t = void(SK_THISCALL*)(void*);
using LaunchTargetedSW_t = void(SK_THISCALL*)(void*, int, const float*);
using CivBuyCities_t = void(SK_THISCALL*)(void*);
using RecordFoughtEnemy_t = float(SK_THISCALL*)(void*, uint32_t, uint32_t, uint32_t, float);
using TradeDelivery_t = float(SK_THISCALL*)(void*, uint32_t, float, void*);
using CivDtor_t = void(SK_THISCALL*)(void*);
using CivScalarDtor_t = void*(SK_THISCALL*)(void*, uint32_t);
using CityChangeOwner_t = void(SK_THISCALL*)(void*, uint32_t, bool, bool);
using CivRefreshUnlocks_t = void(SK_THISCALL*)(void*);
using RelCalcFn_t = float(SK_THISCALL*)(void*, void*, void*);
using PickAttackTarget_t = void(SK_THISCALL*)(void*, int);
using PickNemesis_t = void(SK_THISCALL*)(void*);
using CivCommAction_t = void(SK_CDECL*)(const uint32_t*, void*, void*);
using CivRequestTrade_t = void(SK_THISCALL*)(void*, void*);
using IsAirUnlocked_t = bool(SK_THISCALL*)(void*);
using CanBuyCity_t = bool(SK_THISCALL*)(void*, uint32_t);
using CreateCivCommEvent_t = void*(SK_THISCALL*)(void*, void*, void*, uint32_t, uint32_t, uint32_t, uint32_t);
using ShowCommEvent_t = void(SK_THISCALL*)(void*, void*);
using RelCalcAbs_t = float(SK_THISCALL*)(void*, uint32_t, uint32_t, int);
using AssignCommRelPanel_t = void(SK_THISCALL*)(void*, int, void*);
using AssignFreeCommRelPanel_t = void(SK_THISCALL*)(void*, void*);
using GetSuperweaponKind_t = int(SK_CDECL*)(uint32_t);
using EstablishTradeRouteOrder_t = bool(SK_CDECL*)(void*, uint32_t, uint32_t, uint32_t, uint32_t, void*, uint32_t,
                                                   uint32_t);
using StealEnemySpiceGeyser_t = void(SK_THISCALL*)(void*);

static GetPlayerCiv_t o_GetPlayerCiv = nullptr;
static GetPlayerPol_t o_GetPlayerPol = nullptr;
static CityIsPlayer_t o_CityIsPlayer = nullptr;
static CivAI_t o_CivAI = nullptr;
static CanTargetSW_t o_CanTargetSW = nullptr;
static LaunchGlobalSW_t o_LaunchGlobalSW = nullptr;
static LaunchGlobalSW_t o_LaunchFanaticalFrenzy = nullptr;
static LaunchGlobalSW_t o_LaunchGlobalMerger = nullptr;
static LaunchGlobalSW_t o_UpdateHolomessiah = nullptr;
static LaunchTargetedSW_t o_LaunchTargetedSW = nullptr;
static CivBuyCities_t o_CivBuyCities = nullptr;
static RecordFoughtEnemy_t o_RecordFoughtEnemy = nullptr;
static uint32_t g_fought_enemy_pol = 0; // P2-05: scoped Guest pol override inside h_RecordFoughtEnemy
static uint32_t g_sw_caster_pol = 0;    // pass2 (#278 #12): scoped caster pol around Host a_LaunchTargetedSW
static TradeDelivery_t o_TradeDelivery = nullptr;
static CivDtor_t o_CivDtor = nullptr;
static CivScalarDtor_t o_CivScalarDtor = nullptr;
static CityChangeOwner_t o_CityChangeOwner = nullptr;
static CivRefreshUnlocks_t o_CivRefreshUnlocks = nullptr;
static RelCalcFn_t o_RelAllyWar = nullptr;
static RelCalcFn_t o_RelSizeNpc = nullptr;
static RelCalcFn_t o_RelSpecCompat = nullptr;
static RelCalcFn_t o_RelNemesis = nullptr;
static RelCalcFn_t o_RelBorder = nullptr;
static RelCalcAbs_t o_RelCalcAbs = nullptr;
static PickAttackTarget_t o_PickAttackTarget = nullptr;
static PickNemesis_t o_PickNemesis = nullptr;
static CivCommAction_t o_CivCommAction = nullptr;
static CivRequestTrade_t o_CivRequestTrade = nullptr;
static IsAirUnlocked_t o_IsAirUnlocked = nullptr;
static CanBuyCity_t o_CanBuyCity = nullptr;
static CreateCivCommEvent_t o_CreateCivCommEvent = nullptr;
static ShowCommEvent_t o_ShowCommEvent = nullptr;
static AssignCommRelPanel_t o_AssignCommRelPanel = nullptr;
static AssignFreeCommRelPanel_t o_AssignFreeCommRelPanel = nullptr;
static GetSuperweaponKind_t o_GetSuperweaponKind = nullptr;
static EstablishTradeRouteOrder_t o_EstablishTradeRouteOrder = nullptr;
static StealEnemySpiceGeyser_t o_StealEnemySpiceGeyser = nullptr;
static bool g_in_rel_calc_abs = false;
CALL_GUARD("civ_rivals.rel_calc_abs", g_in_rel_calc_abs);
// Pass 3 TC-05: RAII bypass flag for reading true unfloored diplomacy in host_sync_native_diplomacy / rel_set / on_npc_influence
// while keeping apply_diplo_dervish_floor active in h_RelCalcAbs for gameplay, UI, AI, and city turrets.
static bool g_bypass_diplo_dervish_floor = false;
CALL_GUARD("civ_rivals.bypass_dd_floor", g_bypass_diplo_dervish_floor);
static bool g_in_trade_route_tick = false;
CALL_GUARD("civ_rivals.trade_route_tick", g_in_trade_route_tick);
// Pass 2 (#278 #10): Per-(npc_pol, guest_pol) 90 s friendly floor for Guest DiploDervish (SW 11) launches.
static std::map<std::pair<uint32_t, uint32_t>, double> g_diplo_dervish_until;
LIFECYCLE_STATE(
    "civ_rivals.diplo_dervish", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] { g_diplo_dervish_until.clear(); },
    []() -> size_t { return g_diplo_dervish_until.size(); });
static std::unordered_set<void*> g_suppressed_host_comm_events;
LIFECYCLE_STATE(
    "civ_rivals.suppressed_comm_events", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] { g_suppressed_host_comm_events.clear(); },
    []() -> size_t { return g_suppressed_host_comm_events.size(); });
static bool g_civ_dtor_hook_tried = false;
static uint32_t g_guest_unlock_sig[4] = {0, 0, 0, 0};
static size_t g_guest_unlock_cities = 0;
// BUG-1681: Host-in-Editor away-op queues so Rivals gifts, spends, comm actions, influence, draft picks,
// and stage race ends are never dropped while Host visits an editor during an active Civ Rivals session.
static bool g_in_civ_session = false;
static uint8_t g_pending_race_winner = 255;
struct AwaySpecPick { uint8_t from; int spec; };
struct AwayDiploSpend { uint8_t from; float amount; };
struct AwayCommAction { uint8_t from; CommActionMsg ca; };
struct AwayInfCharge { uint8_t actor; float cost; };
struct AwayDraftPick { uint8_t actor; uint32_t item_id; uint8_t kind; std::string label; };
struct AwayNpcInf { rivals::InfluenceAction action; uint8_t actor; uint32_t npc_id; uint8_t rival_id; };
static std::vector<AwayGift> g_away_gifts;
static std::vector<AwayDiploGift> g_away_diplo_gifts;
static std::vector<AwaySpecPick> g_away_spec_picks;
static std::vector<AwayDiploSpend> g_away_diplo_spends;
static std::vector<AwayCommAction> g_away_comm_actions;
static std::vector<AwayInfCharge> g_away_inf_charges;
static std::vector<AwayDraftPick> g_away_draft_picks;
static std::vector<AwayNpcInf> g_away_npc_infs;
static bool g_away_drain_queued = false;
static uint32_t g_away_drain_gen = 0;

// ---- Runtime state ----
static bool g_inited = false;
static bool g_bypass_swap = false;
CALL_GUARD("civ_rivals.bypass_swap", g_bypass_swap);
static bool g_in_save = false;

static std::array<PlayerNation, kMaxPlayers> g_nations{};
static std::string g_slot_key[kMaxPlayers]; // host: stable player key currently assigned to each slot
static NationMemory g_saved_nations;        // host: player_key -> original nation across disconnects/reloads (BUG-1581)
static uint32_t g_saved_store_serial = 0;
static NpcRelationTable g_npc_rels;
static std::map<uint32_t, float> g_guest_npc_rels; // guest's received per-player NPC relations
static bool g_swap_applied = false;
static bool g_spec_hint_shown = false;
static bool g_camera_centered = false;
static uint32_t g_orig_host_pol = 0;
static bool g_assign_dirty = false;
static bool g_npcrel_dirty = false;
static double g_last_assign_tx = -100.0;
static double g_last_npcrel_tx = -100.0;
static double g_last_win_eval = -100.0;
static double g_last_spawn_req = -100.0;
static double g_last_rel_sync = -100.0;
static double g_last_guest_rel_sync = -100.0;
static double g_last_attack_block_notice = -100.0;
static std::array<double, kMaxPlayers> g_next_offline_order_notice{};
PLAYER_STATE("civ_rivals.offline_order_notice",
             [](uint8_t id) { if (id < kMaxPlayers) g_next_offline_order_notice[id] = 0.0; },
             [](uint8_t id) -> size_t { return id < kMaxPlayers && g_next_offline_order_notice[id] > 0.0; });
static std::array<rivals::Relation, rivals::kRelPairs> g_last_synced_rels = {};
static bool g_have_synced_rels = false;
static bool g_race_ended = false;
static bool g_draft_started = false;
static bool g_transition_ready = false;
static bool g_planet_won_shown = false;
static uint8_t g_draft_winner = 255;
static std::map<uint8_t, std::vector<uint32_t>> g_draft_applied_ids; // pid -> applied design_ids
static creations::Key g_species_applied[kMaxPlayers]; // RTS-12: last applied Civ species key per player
static constexpr uint8_t kSkHostSpecies = 21;         // host -> guests: Host's Civ Outfitter species key (mSpeciesKey +0x268)
static constexpr uint8_t kSkNpcCommAlert = 24;        // BUG-2046: host -> guest incoming NPC diplomacy comm alert
static std::map<uint64_t, double> g_npc_alert_sent_at;
LIFECYCLE_STATE(
    "civ_rivals.npc_comm_alerts", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] { g_npc_alert_sent_at.clear(); },
    []() -> size_t { return g_npc_alert_sent_at.size(); });
static constexpr uintptr_t kCivSpeciesKey = 0x268;
static creations::Key g_host_species_sent;            // host: last broadcast Host Civ species key
static double g_last_host_sp_tx = -100.0;
static creations::Key g_host_species_want;            // guest: Host's raw Civ species key received via kSkHostSpecies
static creations::Key g_host_species_orig;            // guest: original orig_player_civ() +0x268 before applying 0x7D key (BUG-1783)
static uint32_t g_host_sp_wait_key = 0;
static double g_host_sp_wait_since = -1.0;
static std::set<std::pair<uint8_t, uint32_t>> g_war_captured_from; // (winner, loser)
static uint16_t g_last_city_counts[kMaxPlayers] = {};

// Guest persistent borrow of orig_player_civ() +0x470 tools and per-civ isolated +0x490 timers while perspective swap
// is active (BUG-1581). Always un-aliased in h_CivDtor before ~cCivilization frees +0x490/+0x470.
struct GuestSwBorrow {
    void* civ = nullptr;
    void* source_civ = nullptr;
    uint32_t saved_tools[3] = {};
    uint32_t saved_timers[3] = {};
    uint32_t borrowed_tools_begin = 0;
    uint32_t borrowed_timers_begin = 0;
    bool tools = false;
    bool timers = false;
};
static GuestSwBorrow g_guest_sw_borrow;

// Per-civilization isolated cGameTime[12] cooldown buffer (stride 0x20, 384 bytes) for any NPC-origin civ whose
// native +0x490 vector is empty, so host and guest cooldowns never alias or cross-contaminate.
struct IsolatedSwTimers {
    alignas(16) uint8_t buf[12 * 32] = {};
};
static std::unordered_map<void*, std::unique_ptr<IsolatedSwTimers>> g_isolated_sw_timers;
static std::vector<std::pair<SwToolsBorrow*, void*>> g_active_sw_borrows; // (guard, source_civ)

// Recent SpendMoney observation for pairing with vanilla diplomacy gift ApplyRelationship (0x0526E4F2, BUG-1581; 0x0526E4FB is "Took over our Spice derrick")
// and relaying unmatched vanilla diplomacy spends (mercenary hires, tribute, peace, NPC gifts) to host (BUG-1612).
struct LocalSpend {
    void* civ = nullptr;
    float amount = 0.0f;
    double at = -100.0;
};
static LocalSpend g_last_local_spend;
static LocalSpend g_pending_diplo_spend;
static double g_suppress_spend_until = -100.0;
static double g_diplo_spend_hold_until = -100.0;

// Host-side & guest-side own design/species sync tracking (BUG-1581: keep player's custom vehicle/building designs
// and species key in their rival cCivilization while restoring originals during saves).
struct AppliedDesign {
    uint32_t orig[3] = {};
    uint32_t applied[3] = {};
};
struct AppliedSpecies {
    uint32_t pol = 0;
    uint32_t orig[3] = {};
    uint32_t applied[3] = {};
};
static std::map<std::pair<uint8_t, uint32_t>, AppliedDesign> g_applied_designs; // (pid, design_id) -> keys
static std::map<uint8_t, AppliedSpecies> g_applied_species;                     // pid (1..3) -> mSpeciesKey (+0x268)
// BUG-1727: deferred species/design restores when a player leaves while local game is in an Editor/Load mode.
struct DeferredRestore {
    uint32_t pol = 0;
    AppliedSpecies species{};
    bool has_species = false;
    std::vector<std::pair<uint32_t, AppliedDesign>> designs;
};
static std::vector<DeferredRestore> g_deferred_restores;
// BUG-1723 / Pass 3 TC-04: Host-side authoritative comm/trade/gift state tracking with LiveRef target_city.
struct PendingTradePrompt {
    uint8_t target_pid = 0xFF;
    uint8_t city_idx = 0xFF;
    game::LiveRef target_city{};
    double created_at = 0.0;
    double expires_at = 0.0;
    bool responded = false;
};
struct PendingNpcOffer {
    uint8_t target_pid = 0xFF;
    uint32_t action_id = 0;
    uint32_t target_pol = 0;
    double expires_at = 0.0;
};
static std::unordered_map<uint32_t, PendingTradePrompt> g_pending_trade_prompts; // speaker_pol -> pending trade prompt
static double g_last_trade_prompt_sweep = -100.0;
static std::unordered_map<uint32_t, PendingNpcOffer> g_pending_npc_offers;       // speaker_pol -> pending NPC offer
static std::map<std::pair<uint8_t, uint32_t>, double> g_npc_offer_cooldown;      // BUG-1780 (CIV-01): (actor, npc_pol) -> last offer time
static double g_last_gift_inf_at[kMaxPlayers] = {-100.0, -100.0, -100.0, -100.0};
static double g_last_gift_pair_at[kMaxPlayers][kMaxPlayers] = {
    {-1000.0, -1000.0, -1000.0, -1000.0},
    {-1000.0, -1000.0, -1000.0, -1000.0},
    {-1000.0, -1000.0, -1000.0, -1000.0},
    {-1000.0, -1000.0, -1000.0, -1000.0},
}; // GD-38: reciprocal Ally gift suppression window (180 s)
static double g_last_allied_trade_inf_at[kMaxPlayers] = {-100.0, -100.0, -100.0, -100.0}; // BUG-1781 (CIV-05)
static double g_last_trade_delivery_inf_at[kMaxPlayers] = {-100.0, -100.0, -100.0, -100.0}; // GD-38: TradeDelivery cap
static bool g_spec_picked_once[kMaxPlayers] = {}; // GD-37: one-time starting specialty pick per Civ match
static bool g_spec_pick_locked[kMaxPlayers] = {}; // BUG-2031: authoritative lock persisted across rejoin/reload
static double g_takeover_at[kMaxPlayers] = {-1.0, -1.0, -1.0, -1.0}; // GD-37: nation assignment timestamp
static int g_extra_spec_vehs[kMaxPlayers] = {}; // GD-37: extra specialty vehicles spawned after takeover
static std::map<std::string, double> g_key_takeover_at; // BUG-2031: preserve original takeover time across rejoin
static std::map<std::string, int> g_key_extra_vehs;     // BUG-2031: preserve extra spec veh count across rejoin
struct PendingTakeoverNotice {
    std::string name;
    uint32_t pol = 0;
    int spec = -1;
    bool reclaimed = false;
    bool pending = false;
};
static PendingTakeoverNotice g_pending_takeover[kMaxPlayers]; // BUG-2031: defer takeover notice until guest enters kCiv
static std::map<std::pair<uint32_t, uint32_t>, std::array<uint32_t, 3>> g_saved_air_designs; // BUG-2032: cleared NPC air keys
static double g_last_sw_cap_notice = -100.0;   // BUG-2033: throttle superweapon capital protection toast
static double g_last_buy_block_notice = -100.0; // BUG-2033: throttle invalid buyout toast
static bool g_in_global_sw_launch = false; // GD-36: suppress 0x05776D99 auto-war during Tier-3 global superweapon
CALL_GUARD("civ_rivals.global_sw", g_in_global_sw_launch);
static double g_last_together_comm_notice = -100.0;                                       // BUG-1781 (CIV-06)
struct PendingDraftApply {
    DraftApplyMsg msg{};
    uint8_t winner = 255;
    double queued_at = 0.0;
};
static std::vector<PendingDraftApply> g_pending_draft_applies; // BUG-1782 (CIV-08): deferred draft design resolution
static bool g_designs_dirty = true; // not a lab switch: dirty flag for periodic design sync
static double g_last_design_sync = -100.0;
// C4: deduplicate "<player> captured a city" feed toasts per (city, owner) for 15 s
static std::map<std::pair<void*, uint8_t>, double> g_capture_toast_at;
// H15-1/2: cached own city ptrs for h_CityIsPlayer (avoids raw VirtualQuery per call) and 4 Hz guest sweep throttle
static std::unordered_set<void*> g_my_city_ptrs;
static double g_last_persp_sweep = -100.0;
static void* g_last_persp_civ = nullptr;
static uint32_t g_last_persp_pol = 0;
static size_t g_last_persp_my_cities = 0;
// H12-C2: track 2p->1p fallback and contestable city history so victory never deadlocks
static bool g_had_rivals_peer = false;
static bool g_ever_had_contestable = false;
static double g_civ_rivals_eval_start = -100.0;

// ---- Diagnostics counters ----
static struct {
    uint32_t takeovers = 0;
    uint32_t reclaimed = 0;
    uint32_t ai_blocked = 0;
    uint32_t swap_hits = 0;
    uint32_t cap_blocked = 0;
    uint32_t conv_blocked = 0;
    uint32_t sw_blocked = 0;
    uint32_t sw_guest_borrows = 0;
    uint32_t pvp_allowed = 0;
    uint32_t pvp_blocked = 0;
    uint32_t war_captures = 0;
    uint32_t gifts_sent = 0;
    uint32_t gifts_done = 0;
    uint32_t gifts_rejected = 0;
    uint32_t spice_gifts = 0;
    uint32_t diplo_gifts = 0;
    uint32_t diplo_spends = 0;
    uint32_t inf_bought = 0;
    uint32_t inf_turned = 0;
    uint32_t inf_protected = 0;
    uint32_t inf_smoothed = 0;
    uint32_t inf_trade = 0;
    uint32_t inf_diplomacy = 0;
    uint32_t rel_readbacks = 0;
    uint32_t draft_payouts = 0;
    uint32_t assign_tx = 0;
    uint32_t assign_rx = 0;
    uint32_t npcrel_tx = 0;
    uint32_t npcrel_rx = 0;
    uint32_t draft_applied = 0;
    uint32_t allied_trades = 0;
    uint32_t spec_converted = 0;
    uint32_t spec_picked = 0;
    uint32_t sw_spent = 0;
    uint32_t sw_refused_funds = 0;
    uint32_t designs_synced = 0;
} g_st;

// ---- Helpers ----
static bool sess_connected() { return C.sess && C.sess->connected(); }
static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }
static bool is_guest() { return C.sess && C.sess->connected() && C.sess->role() == net::Role::Client; }
static uint8_t my_id() { return C.sess ? C.sess->my_id() : 0; }
static double now_s() { return H ? H->time_seconds() : 0.0; }

bool enabled() { return g_fix_rivals_civ; }
bool spec_convert_enabled() { return g_fix_civ_spec_convert; }
bool sw_spend_enabled() { return g_fix_civ_sw_spend; }

bool active()
{
    return g_fix_rivals_civ && rivals::stage_is_rivals(rivals::Stage::Civ) && game::mode_id() == modes::kCiv &&
           sess_connected();
}

static void apply_city_specialty(void* city, void* civ, int target_spec)
{
    if (!city || !valid_native_specialty(target_spec))
        return;
    if (a_CitySetSpecialty)
        thiscall<void>(a_CitySetSpecialty, city, target_spec, 1);
    if (skg::readable(city, civ::kCitySpecialty + 4))
        F<int>(city, civ::kCitySpecialty) = target_spec;
    if (skg::readable(city, 0x29C + 4))
        F<int>(city, 0x29C) = target_spec;
    if (civ && a_CivRefreshUnlocks)
        thiscall<void>(a_CivRefreshUnlocks, civ);
}

static void* orig_player_civ()
{
    void* nm = civ::nm();
    if (!nm)
        return nullptr;
    if (o_GetPlayerCiv)
        return o_GetPlayerCiv(nm);
    return civ::player_civ();
}

const void* orig_player_civ_ptr() { return orig_player_civ(); }

static uint32_t orig_player_pol()
{
    void* nm = civ::nm();
    if (!nm)
        return 0xFFFFFFFFu;
    if (o_GetPlayerPol)
        return o_GetPlayerPol(nm);
    void* pc = orig_player_civ();
    return pc ? civ::pol_of(pc) : 0xFFFFFFFFu;
}

static void* civ_by_pol(uint32_t pol)
{
    void* nm = civ::nm();
    if (!nm || !pol || pol == 0xFFFFFFFFu || !civ::a_CivByPol)
        return nullptr;
    return thiscall<void*>(civ::a_CivByPol, nm, pol);
}

static std::vector<void*> all_civs()
{
    void* nm = civ::nm();
    if (!nm || !civ::a_GetAllCivs)
        return {};
    return civ::vec_of(thiscall<void*>(civ::a_GetAllCivs, nm));
}

static Vec3 to_vec3(const net::Vec3& v) { return {v.x, v.y, v.z}; }

static void* rel_mgr() { return a_RelMgrGet ? skg::cdecl_call<void*>(a_RelMgrGet) : nullptr; }

// Pass 3 TC-05: RAII guard that bypasses both Guest g_diplo_dervish_until floor and Host retail npc+0x4B8 floor
// (under SEH-safe LIFO game::swap_open) so diplomacy sync, rel_set, and Influence actions read/write true underlying
// scores without poisoning g_npc_rels or minting free Influence.
struct ScopedUnflooredRel {
    struct Slot4B8 {
        void* civ = nullptr;
        int prev = 0;
        size_t mark = 0;
    };
    callguard::Hold bypass;
    Slot4B8 slots[2]{};
    int count = 0;

    ScopedUnflooredRel(uint32_t a, uint32_t b) : bypass(g_bypass_diplo_dervish_floor)
    {
        auto maybe_zero = [&](uint32_t pol) {
            void* c = civ_by_pol(pol);
            if (!c || !skg::readable(c, 0x4BC))
                return;
            for (int i = 0; i < count; i++)
                if (slots[i].civ == c)
                    return;
            int prev = F<int>(c, 0x4B8);
            if (prev > 0 && count < 2) {
                size_t m = game::swap_open(game::swap_undo_u32, (uint8_t*)c + 0x4B8, (uint32_t)prev,
                                           "civ.rel_unfloored_4b8");
                F<int>(c, 0x4B8) = 0;
                slots[count++] = {c, prev, m};
            }
        };
        maybe_zero(a);
        if (b != a)
            maybe_zero(b);
    }

    ~ScopedUnflooredRel()
    {
        for (int i = count - 1; i >= 0; i--) {
            if (slots[i].civ && skg::readable(slots[i].civ, 0x4BC))
                F<int>(slots[i].civ, 0x4B8) = slots[i].prev;
            game::swap_close(slots[i].mark);
        }
    }

    bool zeroed_any() const { return count > 0; }
    ScopedUnflooredRel(const ScopedUnflooredRel&) = delete;
    ScopedUnflooredRel& operator=(const ScopedUnflooredRel&) = delete;
};

static float rel_get(uint32_t a, uint32_t b)
{
    void* mgr = rel_mgr();
    if (!mgr || !a_RelCalc || !a || !b || a == 0xFFFFFFFFu || b == 0xFFFFFFFFu)
        return 0.0f;
    float v = thiscall<float>(a_RelCalc, mgr, a, b, 0);
    return std::isfinite(v) ? v : 0.0f;
}

static float rel_get_unfloored(uint32_t a, uint32_t b)
{
    void* mgr = rel_mgr();
    if (!mgr || !a_RelCalc || !a || !b || a == 0xFFFFFFFFu || b == 0xFFFFFFFFu)
        return 0.0f;
    float v = 0.0f;
    bool had_host_dd = false;
    {
        ScopedUnflooredRel unfloor(a, b);
        had_host_dd = unfloor.zeroed_any();
        v = thiscall<float>(a_RelCalc, mgr, a, b, 0);
    }
    // Restore cached *rel_data float to the floored value for cached readers (city turrets) when Host DiploDervish is active.
    if (had_host_dd)
        (void)thiscall<float>(a_RelCalc, mgr, a, b, 0);
    return std::isfinite(v) ? v : 0.0f;
}

static void rel_set(uint32_t a, uint32_t b, float target)
{
    void* mgr = rel_mgr();
    if (!mgr || !a_RelApply || !a_RelCalc || !a || !b || a == b || a == 0xFFFFFFFFu || b == 0xFFFFFFFFu)
        return;
    target = clamp_rel(target);
    bool changed = false;
    bool had_host_dd = false;
    {
        ScopedUnflooredRel unfloor(a, b);
        had_host_dd = unfloor.zeroed_any();
        float cur = thiscall<float>(a_RelCalc, mgr, a, b, 0);
        if (std::isfinite(cur) && std::fabs(cur - target) >= 0.05f) {
            float abs_v = a_RelCalcAbs ? thiscall<float>(a_RelCalcAbs, mgr, a, b, 0) : cur;
            float base = std::isfinite(abs_v) ? abs_v : cur;
            thiscall<float>(a_RelApply, mgr, a, b, kRelDelta, target - base);
            changed = true;
        }
    }
    // Refresh cached cRelationshipData float (*rel_data) WITHOUT bypass so cached readers (city turrets, UI, AI)
    // see the updated score plus any active DiploDervish floor.
    if (changed || had_host_dd)
        (void)thiscall<float>(a_RelCalc, mgr, a, b, 0);
}

// Pass 3 TC-04: Clear sender_civ+0x434/+0x438 ONLY when +0x438 still matches the swept Guest prompt's target city
// (never clobbering a live Host-targeted native cCommEvent).
static void clear_sender_trade_state_if_matching(uint32_t sender_pol, void* expected_city)
{
    if (!sender_pol || !expected_city || game::mode_id() != modes::kCiv || !civ::nm())
        return;
    void* sc = civ_by_pol(sender_pol);
    if (!sc || !skg::readable(sc, 0x43C))
        return;
    if (can_reset_sender_trade_slot(F<void*>(sc, 0x438), expected_city)) {
        F<uint32_t>(sc, 0x434) = 0xFFFFFFFFu;
        F<void*>(sc, 0x438) = nullptr;
    }
}

static bool sender_has_proposing_trade_vehicle(uint32_t sender_pol, void* target_city)
{
    if (!sender_pol || !target_city || !civ::a_VehGetTarget)
        return true; // conservative when symbol missing
    for (void* veh : civ::all_vehicles()) {
        if (!veh || civ::pol_of(veh) != sender_pol)
            continue;
        if (skg::readable((const uint8_t*)veh + civ::kVDead, 1) && F<uint8_t>(veh, civ::kVDead) != 0)
            continue;
        void** tgt_slot = thiscall<void**>(civ::a_VehGetTarget, veh);
        void* tgt = (tgt_slot && skg::readable(tgt_slot, sizeof(void*))) ? *tgt_slot : nullptr;
        if (!tgt || !skg::readable(tgt, 4) || !skg::readable(*(void**)tgt, 0x10))
            continue;
        void* city = vcall<void*>(tgt, 0xC / 4, 0xEE9B2232u);
        if (city == target_city)
            return true;
    }
    return false;
}

// Pass 2 (#302 #25): Mirror (guest_pol, npc_pol) bidirectionally alongside (npc_pol, guest_pol) so
// Guest turrets and Aggressive vehicles attack War NPCs and never fire on Allied/SmoothOver NPCs.
static void rel_set_bidir(uint32_t a, uint32_t b, float target)
{
    rel_set(a, b, target);
    rel_set(b, a, target);
}

uint32_t guest_my_pol()
{
    uint8_t me = my_id();
    if (me < kMaxPlayers && g_nations[me].assigned)
        return g_nations[me].pol_id;
    return 0;
}

bool guest_swap_applied() { return g_swap_applied; }

static bool swap_active_now()
{
    return !g_bypass_swap && !g_in_save && active() && is_guest() && guest_my_pol() != 0;
}

void* civ_of_player(uint8_t pid)
{
    if (pid >= kMaxPlayers || !g_nations[pid].assigned)
        return nullptr;
    return civ_by_pol(g_nations[pid].pol_id);
}

void* my_civ()
{
    if (!active())
        return nullptr;
    return civ_of_player(my_id());
}

int player_of_pol(uint32_t pol)
{
    if (!pol || pol == 0xFFFFFFFFu)
        return -1;
    for (int i = 0; i < kMaxPlayers; i++)
        if (g_nations[i].assigned && g_nations[i].pol_id == pol)
            return i;
    return -1;
}

bool is_guest_nation(void* civ)
{
    if (!civ || !active())
        return false;
    int pid = player_of_pol(civ::pol_of(civ));
    return pid >= 1 && pid < kMaxPlayers;
}

bool is_guest_city(void* city)
{
    if (!city || !active())
        return false;
    int pid = player_of_pol(civ::pol_of(city));
    return pid >= 1 && pid < kMaxPlayers;
}

bool is_reserved_nation(void* civ)
{
    if (!civ || !active() || !g_fix_civ_rejoin_nation)
        return false;
    uint32_t pol = civ::pol_of(civ);
    if (!pol || pol == 0xFFFFFFFFu)
        return false;
    int pid = player_of_pol(pol);
    if (pid == 0)
        return false; // GD-37: host entry in g_saved_nations (for spec_picked persistence) is never an offline reserved nation
    if (pid >= 1 && pid < kMaxPlayers)
        return true;
    return is_host() && g_saved_nations.is_reserved_pol(pol);
}

bool is_reserved_city(void* city)
{
    if (!city || !active() || !g_fix_civ_rejoin_nation)
        return false;
    uint32_t pol = civ::pol_of(city);
    if (!pol || pol == 0xFFFFFFFFu)
        return false;
    int pid = player_of_pol(pol);
    if (pid >= 0 && pid < kMaxPlayers)
        return false;
    if (!is_host() || !g_saved_nations.is_reserved_pol(pol))
        return false;
    // H12-C2: limit RTS-06 offline protection strictly to the disconnected player's capital so
    // non-capital cities remain contestable and never permanently softlock victory.
    bool is_first = false;
    if (void* c = civ_by_pol(pol)) {
        auto cs = civ::vec_of((uint8_t*)c + civ::kCivCities);
        if (!cs.empty() && cs[0] == city)
            is_first = true;
    }
    return g_saved_nations.is_reserved_offline_capital(pol, to_vec3(civ::city_pos(city)), is_first);
}

bool capital_softlock_fix_enabled() { return g_fix_civ_capital_softlock; }

static std::string player_stable_key(uint8_t pid)
{
    std::string k = store::key_of(pid);
    if (!k.empty())
        return k;
    if (C.sess) {
        std::string nm = C.sess->name_of(pid);
        if (!nm.empty())
            return "name:" + nm;
    }
    return "";
}

static int city_building_slot_count(void* city)
{
    if (!city || !skg::readable(city, civ::kCitySlots + 8))
        return 0;
    uint8_t* sb = F<uint8_t*>(city, civ::kCitySlots);
    uint8_t* se = F<uint8_t*>(city, civ::kCitySlots + 4);
    if (!sb || se <= sb)
        return 0;
    ptrdiff_t bytes = se - sb;
    if (bytes < 0 || bytes > 64 * 0x18)
        return 0;
    return (int)(bytes / 0x18);
}

static bool city_is_small(void* city)
{
    if (!city || !skg::readable(city, kCitySmallFlag + 1))
        return false;
    return F<uint8_t>(city, kCitySmallFlag) != 0;
}

bool city_is_coastal(void* city)
{
    if (!city || !skg::readable((uint8_t*)city + kCityHarborPos, 12))
        return false;
    Vec3 h{F<float>(city, kCityHarborPos), F<float>(city, kCityHarborPos + 4), F<float>(city, kCityHarborPos + 8)};
    return harbor_pos_is_coastal(h);
}

static bool civ_air_unlocked(void* civ)
{
    if (!civ || !skg::readable(civ, kCivLevel + 4))
        return false;
    // BUG-2032: require both civ level >= 3 and >= 4 live cities so 1-3 city nations never unlock Air early.
    return civ_air_unlocked_level(F<int>(civ, kCivLevel)) &&
           civ::vec_of((uint8_t*)civ + civ::kCivCities).size() >= 4;
}

bool my_air_unlocked()
{
    void* mc = active() ? my_civ() : civ::player_civ();
    return mc && civ_air_unlocked(mc);
}

// BUG-2032: Save and clear any pre-existing non-zero NPC Air design keys while !civ_air_unlocked(civ),
// restoring them automatically once the nation reaches 4+ cities (civ+0x298 >= 3).
static void enforce_civ_air_designs(void* civ)
{
    if (!civ || g_in_save || !civ::a_DesignKey || !a_CivSetDesign)
        return;
    uint32_t pol = civ::pol_of(civ);
    if (!pol || pol == 0xFFFFFFFFu)
        return;
    static constexpr uint32_t kAirDesignIds[3] = {0x441CD3E6u, 0x449C040Fu, 0x1A4E0708u};
    bool air_ok = civ_air_unlocked(civ);
    if (!air_ok) {
        static const uint32_t kZeroKey[3] = {0, 0, 0};
        for (uint32_t did : kAirDesignIds) {
            uint32_t* cur = thiscall<uint32_t*>(civ::a_DesignKey, civ, (int)did);
            if (cur && skg::readable(cur, 12) && (cur[0] || cur[1] || cur[2])) {
                auto mk = std::make_pair(pol, did);
                if (!g_saved_air_designs.count(mk))
                    g_saved_air_designs[mk] = {cur[0], cur[1], cur[2]};
                thiscall<void>(a_CivSetDesign, civ, did, kZeroKey);
            }
        }
    } else {
        for (uint32_t did : kAirDesignIds) {
            auto mk = std::make_pair(pol, did);
            auto it = g_saved_air_designs.find(mk);
            if (it == g_saved_air_designs.end())
                continue;
            uint32_t* cur = thiscall<uint32_t*>(civ::a_DesignKey, civ, (int)did);
            if (!cur || (!cur[0] && !cur[1] && !cur[2]))
                thiscall<void>(a_CivSetDesign, civ, did, it->second.data());
            g_saved_air_designs.erase(it);
        }
    }
}

static void* cplayer_ptr()
{
    void* n = civ::nm();
    void* p = n && skg::readable((uint8_t*)n + 0x74, 4) ? F<void*>(n, 0x74) : nullptr;
    return p && skg::readable(p, 0x1108) ? p : nullptr;
}

static const char* civ_color_name(void* c)
{
    if (!c || !skg::readable(c, 0x64))
        return "";
    uint32_t cid = F<uint32_t>(c, 0x38);
    float r = F<float>(c, 0x58), g = F<float>(c, 0x5C), b = F<float>(c, 0x60);
    if ((cid >> 8) == 0x053DBC && std::isfinite(r) && std::isfinite(g) && std::isfinite(b) && r >= 0.0f &&
        r <= 1.001f && g >= 0.0f && g <= 1.001f && b >= 0.0f && b <= 1.001f && (r + g + b) > 0.01f)
        return classify_civ_color(r, g, b);
    return "";
}

// BUG-1581: ensure a civilization has non-zero vehicle design keys for every locomotion (land/sea/air) of `specialty`.
// RolloverCivCity (0x00E2BA81) greys out the tank/ship/plane purchase button whenever GetDesignKey(VehicleDesignId) is {0,0,0}.
static void ensure_civ_vehicle_designs(void* civ, uint8_t pid, int specialty)
{
    if (!civ || !valid_native_specialty(specialty) || !civ::a_DesignKey || !civ::a_DesignId || !a_CivSetDesign)
        return;
    enforce_civ_air_designs(civ); // BUG-2032: clear pre-existing NPC air keys before 4 cities, restore at 4+
    bool air_ok = civ_air_unlocked(civ); // BUG-1688: never pre-populate Air vehicle design before 4 cities
    for (int loco = 0; loco <= 2; loco++) {
        if (loco == 2 && !air_ok)
            continue;
        uint32_t did = (uint32_t)skg::cdecl_call<int>(civ::a_DesignId, specialty, loco);
        if (!did)
            continue;
        uint32_t* cur = thiscall<uint32_t*>(civ::a_DesignKey, civ, (int)did);
        // 1. Prefer the player's own design from species line even if the NPC nation already holds a generic key.
        creations::Key sk = species::design(pid, did);
        if (!sk.instance && is_guest() && pid == my_id() && species::own_mode())
            sk = species::own_design(did);
        if (sk.instance) {
            if (cur && cur[0] == sk.instance && cur[1] == sk.type && cur[2] == sk.group)
                continue;
            auto map_key = std::make_pair(pid, did);
            auto it = g_applied_designs.find(map_key);
            AppliedDesign rec;
            if (it != g_applied_designs.end()) {
                rec = it->second;
            } else if (cur) {
                rec.orig[0] = cur[0];
                rec.orig[1] = cur[1];
                rec.orig[2] = cur[2];
            }
            rec.applied[0] = sk.instance;
            rec.applied[1] = sk.type;
            rec.applied[2] = sk.group;
            thiscall<void>(a_CivSetDesign, civ, did, rec.applied);
            g_applied_designs[map_key] = rec;
            g_st.designs_synced++;
            if (H && M)
                H->log(M, SK_INFO,
                       "civ_rivals: applied player %u own vehicle design 0x%08X -> %08X (spec=%d loco=%d, BUG-1581)",
                       (unsigned)pid, (unsigned)did, (unsigned)sk.instance, specialty, loco);
            continue;
        }
        if (cur && (cur[0] || cur[1] || cur[2]))
            continue; // already has a design
        uint32_t pick[3] = {0, 0, 0};
        // 2. Fallback: copy a valid design of the same VehicleDesignId from host/other live civs on the planet
        bool wait_host = false;
        bool copied_remapped_host = false;
        if (!pick[0]) {
            if (void* orig = orig_player_civ(); orig && orig != civ) {
                uint32_t* hk = thiscall<uint32_t*>(civ::a_DesignKey, orig, (int)did);
                if (hk && hk[0] && hk[0] != 0xFFFFFFFFu) {
                    if (is_guest()) {
                        creations::Key resolved =
                            creations::host_design({hk[0], hk[1], hk[2]}, creations::kMkVehicle, &wait_host);
                        if (!wait_host && resolved.instance) {
                            pick[0] = resolved.instance;
                            pick[1] = resolved.type;
                            pick[2] = resolved.group;
                            copied_remapped_host = (resolved.instance != hk[0]);
                        }
                    } else {
                        pick[0] = hk[0];
                        pick[1] = hk[1];
                        pick[2] = hk[2];
                    }
                }
            }
        }
        if (wait_host)
            continue; // wait for host_design to resolve before populating Guest's rival civ with a raw colliding Host key
        if (!pick[0]) {
            for (void* other : all_civs()) {
                if (!other || other == civ)
                    continue;
                uint32_t* ok = thiscall<uint32_t*>(civ::a_DesignKey, other, (int)did);
                if (ok && ok[0] && ok[0] != 0xFFFFFFFFu) {
                    pick[0] = ok[0];
                    pick[1] = ok[1];
                    pick[2] = ok[2];
                    break;
                }
            }
        }
        if (pick[0]) {
            thiscall<void>(a_CivSetDesign, civ, did, pick);
            if (is_guest() && copied_remapped_host) {
                AppliedDesign rec;
                rec.applied[0] = pick[0];
                rec.applied[1] = pick[1];
                rec.applied[2] = pick[2];
                g_applied_designs[{pid, did}] = rec;
            }
            if (H && M)
                H->log(M, SK_INFO,
                       "civ_rivals: populated missing vehicle design 0x%08X -> %08X for player %u (spec=%d loco=%d, BUG-1581)",
                       (unsigned)did, (unsigned)pick[0], (unsigned)pid, specialty, loco);
        }
    }
}

// BUG-1581: apply each guest's own vehicle/building designs (from species_line) into the guest's rival cCivilization
// culture map on the host so host_buy spawns the guest's actual creations instead of reverting to generic NPC vehicles.
static void host_sync_guest_designs(double now)
{
    if (!is_host() || !active() || g_in_save || !a_CivSetDesign || !civ::a_DesignKey)
        return;
    if (!g_designs_dirty && now - g_last_design_sync < 1.0)
        return;
    g_designs_dirty = false;
    g_last_design_sync = now;
    for (uint8_t pid = 1; pid < kMaxPlayers; pid++) {
        if (!g_nations[pid].assigned)
            continue;
        void* gc = civ_by_pol(g_nations[pid].pol_id);
        if (!gc)
            continue;
        enforce_civ_air_designs(gc);
        bool air_ok = civ_air_unlocked(gc);
        for (uint32_t did : species::design_ids(pid)) {
            if (!air_ok && is_air_vehicle_design(did))
                continue; // BUG-1688: do not unlock Air button early before 4 cities
            creations::Key sk = species::design(pid, did);
            if (!sk.instance)
                continue;
            auto map_key = std::make_pair(pid, did);
            auto it = g_applied_designs.find(map_key);
            uint32_t* cur = thiscall<uint32_t*>(civ::a_DesignKey, gc, (int)did);
            if (it != g_applied_designs.end() && it->second.applied[0] == sk.instance && cur && cur[0] == sk.instance)
                continue;
            AppliedDesign rec;
            if (it != g_applied_designs.end()) {
                rec = it->second;
            } else if (cur) {
                rec.orig[0] = cur[0];
                rec.orig[1] = cur[1];
                rec.orig[2] = cur[2];
            }
            rec.applied[0] = sk.instance;
            rec.applied[1] = sk.type;
            rec.applied[2] = sk.group;
            thiscall<void>(a_CivSetDesign, gc, did, rec.applied);
            g_applied_designs[map_key] = rec;
            g_st.designs_synced++;
            if (H && M)
                H->log(M, SK_INFO,
                       "civ_rivals: synced guest %u design 0x%08X -> %08X into rival nation pol=0x%08X (BUG-1581)",
                       (unsigned)pid, (unsigned)did, (unsigned)sk.instance, (unsigned)g_nations[pid].pol_id);
        }
    }
}

static void notify_pair(uint8_t a, uint8_t b, const std::string& msg)
{
    if (!C.sess || msg.empty())
        return;
    uint8_t me = my_id();
    if ((a == me || b == me) && C.feed)
        C.feed(msg);
    if (is_host()) {
        net::Writer nw;
        nw.str8(msg);
        if (a >= 1 && a < kMaxPlayers)
            C.sess->send_reliable_to(a, net::MSG_NOTICE, nw);
        if (b >= 1 && b < kMaxPlayers && b != a)
            C.sess->send_reliable_to(b, net::MSG_NOTICE, nw);
    }
}

static void record_and_apply_species(uint8_t pid, void* gc, uint32_t pol, const creations::Key& want)
{
    if (!gc || !pol || !want.instance || !a_CivSetSpeciesKey || !skg::readable(gc, kCivSpeciesKey + 12))
        return;
    const uint32_t* cur = &F<uint32_t>(gc, kCivSpeciesKey);
    if (cur[0] == want.instance && cur[1] == want.type && cur[2] == want.group) {
        g_species_applied[pid] = want;
        return;
    }
    AppliedSpecies& rec = g_applied_species[pid];
    if (rec.pol != pol) {
        rec = AppliedSpecies{};
        rec.pol = pol;
        rec.orig[0] = cur[0];
        rec.orig[1] = cur[1];
        rec.orig[2] = cur[2];
    }
    skg::ResourceKey rk{want.instance, want.type, want.group};
    thiscall<void>(a_CivSetSpeciesKey, gc, &rk);
    rec.applied[0] = want.instance;
    rec.applied[1] = want.type;
    rec.applied[2] = want.group;
    g_species_applied[pid] = want;
}

static void record_and_apply_design(uint8_t pid, void* gc, uint32_t did, const uint32_t key[3])
{
    if (!gc || !did || !key || !key[0] || !a_CivSetDesign || !civ::a_DesignKey)
        return;
    auto map_key = std::make_pair(pid, did);
    auto it = g_applied_designs.find(map_key);
    uint32_t* cur = thiscall<uint32_t*>(civ::a_DesignKey, gc, (int)did);
    if (it != g_applied_designs.end() && it->second.applied[0] == key[0] && cur && cur[0] == key[0])
        return;
    AppliedDesign rec;
    if (it != g_applied_designs.end()) {
        rec = it->second;
    } else if (cur && skg::readable(cur, 12)) {
        rec.orig[0] = cur[0];
        rec.orig[1] = cur[1];
        rec.orig[2] = cur[2];
    }
    rec.applied[0] = key[0];
    rec.applied[1] = key[1];
    rec.applied[2] = key[2];
    thiscall<void>(a_CivSetDesign, gc, did, rec.applied);
    g_applied_designs[map_key] = rec;
}

static void guest_sync_own_species_and_designs(void* my_civ, uint32_t my_pol, double now)
{
    if (!is_guest() || !active() || g_in_save || !my_civ || !my_pol)
        return;
    uint8_t me = my_id();
    if (me >= kMaxPlayers)
        return;

    // 1. Sync EVERY assigned guest player's (me AND other guests G1<->G2, BUG-1641/1675/1679) Civ/Creature
    // species key onto their rival cCivilization (+0x268), recording originals for save-stripping.
    if (a_CivSetSpeciesKey) {
        for (uint8_t pid = 1; pid < kMaxPlayers; pid++) {
            if (!g_nations[pid].assigned || !g_nations[pid].pol_id)
                continue;
            uint32_t pol = g_nations[pid].pol_id;
            void* gc = (pid == me) ? my_civ : civ_by_pol(pol);
            if (!gc || !skg::readable(gc, kCivSpeciesKey + 12))
                continue;
            creations::Key want{};
            if (pid == me) {
                want = species::own_key(species::Stage::Civ);
                if (!want.instance)
                    want = species::key(me, species::Stage::Civ);
                if (!want.instance)
                    want = creations::own_here(creations::kCreature);
            } else {
                want = species::key(pid, species::Stage::Civ);
                if (!want.instance)
                    want = creations::player_key(pid, creations::kCreature);
            }
            if (want.instance) {
                const uint32_t* cur = &F<uint32_t>(gc, kCivSpeciesKey);
                bool diff = cur[0] != want.instance || cur[1] != want.type || cur[2] != want.group;
                record_and_apply_species(pid, gc, pol, want);
                if (diff && H && M)
                    H->log(M, SK_INFO,
                           "civ_rivals: synced player %u species %08X onto nation pol=0x%08X (BUG-1641)",
                           (unsigned)pid, want.instance, (unsigned)pol);
            }
        }
    }

    // 2. Populate ALL assigned guests' building & vehicle designs (including G1<->G2 and converted-specialty
    // vehicle designs, BUG-1641/1679) into their rival cCultureSet (stripped back to originals during saves).
    if (!a_CivSetDesign || !civ::a_DesignKey)
        return;
    if (!g_designs_dirty && g_swap_applied && now - g_last_design_sync < 1.0)
        return;
    g_designs_dirty = false;
    g_last_design_sync = now;

    std::set<uint32_t> base_dids = {0x99E92F05u, 0x4E3F7777u, 0x47C10953u, 0x72C49181u}; // hall, house, factory, ent
    if (civ::a_DesignId) {
        for (int spec = 0; spec <= 2; spec++)
            for (int loco = 0; loco <= 2; loco++)
                if (uint32_t d = (uint32_t)skg::cdecl_call<int>(civ::a_DesignId, spec, loco))
                    base_dids.insert(d);
    }

    for (uint8_t pid = 1; pid < kMaxPlayers; pid++) {
        if (!g_nations[pid].assigned || !g_nations[pid].pol_id)
            continue;
        void* gc = (pid == me) ? my_civ : civ_by_pol(g_nations[pid].pol_id);
        if (!gc)
            continue;
        enforce_civ_air_designs(gc);
        std::set<uint32_t> dids = base_dids;
        for (uint32_t d : species::design_ids(pid))
            if (d)
                dids.insert(d);
        bool air_ok = civ_air_unlocked(gc);
        for (uint32_t did : dids) {
            if (!air_ok && is_air_vehicle_design(did))
                continue; // BUG-1688: do not unlock Air button early before 4 cities
            creations::Key sk = species::design(pid, did);
            if (!sk.instance && pid == me)
                sk = species::own_design(did);
            if (!sk.instance)
                continue;
            uint32_t want[3] = {sk.instance, sk.type, sk.group};
            auto map_key = std::make_pair(pid, did);
            auto it = g_applied_designs.find(map_key);
            uint32_t* cur = thiscall<uint32_t*>(civ::a_DesignKey, gc, (int)did);
            if (it != g_applied_designs.end() && it->second.applied[0] == sk.instance && cur && cur[0] == sk.instance)
                continue;
            record_and_apply_design(pid, gc, did, want);
            g_st.designs_synced++;
            if (H && M)
                H->log(M, SK_INFO, "civ_rivals: synced player %u design 0x%08X -> %08X into pol=0x%08X (BUG-1641)",
                       (unsigned)pid, (unsigned)did, (unsigned)sk.instance, (unsigned)g_nations[pid].pol_id);
        }
        // BUG-1641: populate converted-specialty vehicle designs for every rival guest nation (not just me)
        if (valid_native_specialty(g_nations[pid].cap_specialty))
            ensure_civ_vehicle_designs(gc, pid, g_nations[pid].cap_specialty);
        for (void* city : civ::vec_of((uint8_t*)gc + civ::kCivCities)) {
            if (city && skg::readable(city, civ::kCitySpecialty + 4))
                ensure_civ_vehicle_designs(gc, pid, F<int>(city, civ::kCitySpecialty));
        }
    }
}

static void save_guest_designs_strip(bool start)
{
    if (!civ::nm())
        return;
    // TCV-02: Strip temporary 0x7D...... Host Civ species key on Guest's orig_player_civ() during save,
    // restoring Guest's original local disk species key (g_host_species_orig, not remote g_host_species_want).
    const creations::Key host_sp_orig = g_host_species_orig.instance ? g_host_species_orig : g_host_species_want;
    if (is_guest() && host_sp_orig.instance && g_species_applied[0].instance &&
        g_species_applied[0].instance != host_sp_orig.instance) {
        if (void* hc = orig_player_civ(); hc && skg::readable(hc, kCivSpeciesKey + 12)) {
            uint32_t* sk = &F<uint32_t>(hc, kCivSpeciesKey);
            if (start && sk[0] == g_species_applied[0].instance) {
                sk[0] = host_sp_orig.instance;
                sk[1] = host_sp_orig.type;
                sk[2] = host_sp_orig.group;
            } else if (!start && sk[0] == host_sp_orig.instance) {
                sk[0] = g_species_applied[0].instance;
                sk[1] = g_species_applied[0].type;
                sk[2] = g_species_applied[0].group;
            }
        }
    }
    // BUG-1675: Strip ALL applied guest species keys (+0x268) on BOTH Host and Guest during save.
    for (const auto& [pid, rec] : g_applied_species) {
        (void)pid;
        if (!rec.pol || !rec.applied[0])
            continue;
        if (void* mc = civ_by_pol(rec.pol); mc && skg::readable(mc, kCivSpeciesKey + 12)) {
            uint32_t* sk = &F<uint32_t>(mc, kCivSpeciesKey);
            if (start && sk[0] == rec.applied[0]) {
                memcpy(sk, rec.orig, 12);
            } else if (!start && sk[0] == rec.orig[0] && sk[1] == rec.orig[1]) {
                memcpy(sk, rec.applied, 12);
            }
        }
    }
    // TCV-03: Do not early-return before restoring g_saved_air_designs when g_applied_designs is empty.
    if (!civ::a_DesignKey)
        return;
    for (const auto& [k, rec] : g_applied_designs) {
        uint8_t pid = k.first;
        uint32_t did = k.second;
        if (pid >= kMaxPlayers || !g_nations[pid].assigned)
            continue;
        void* gc = civ_by_pol(g_nations[pid].pol_id);
        if (!gc)
            continue;
        uint32_t* slot = thiscall<uint32_t*>(civ::a_DesignKey, gc, (int)did);
        if (!slot || !skg::readable(slot, 12))
            continue;
        if (start && slot[0] == rec.applied[0]) {
            memcpy(slot, rec.orig, 12);
        } else if (!start && slot[0] == rec.orig[0] && slot[1] == rec.orig[1]) {
            memcpy(slot, rec.applied, 12);
        }
    }
    // BUG-2032: Temporarily restore cleared NPC air keys during save so savegames stay intact, then re-zero on end.
    if (!g_saved_air_designs.empty() && civ::a_DesignKey) {
        for (const auto& [pk, orig] : g_saved_air_designs) {
            void* gc = civ_by_pol(pk.first);
            if (!gc)
                continue;
            uint32_t* slot = thiscall<uint32_t*>(civ::a_DesignKey, gc, (int)pk.second);
            if (!slot || !skg::readable(slot, 12))
                continue;
            if (start && !slot[0] && !slot[1] && !slot[2]) {
                memcpy(slot, orig.data(), 12);
            } else if (!start && !civ_air_unlocked(gc) && slot[0] == orig[0] && slot[1] == orig[1] &&
                       slot[2] == orig[2]) {
                memset(slot, 0, 12);
            }
        }
    }
}

// BUG-1581: restore guest-borrowed superweapon tools (+0x470) & isolated timers (+0x490) before save, world change,
// or cCivilization teardown. Never gate on mode_id() == kCiv: ~cCivilization runs synchronously during mode transitions
// and exit, where mode_id() may already have changed.
static void restore_guest_sw_tools()
{
    void* civ = g_guest_sw_borrow.civ;
    if (!civ)
        return;
    if (skg::readable(civ, kCivSwTimers + 12)) {
        if (g_guest_sw_borrow.tools && F<uint32_t>(civ, kCivSwTools) == g_guest_sw_borrow.borrowed_tools_begin) {
            F<uint32_t>(civ, kCivSwTools) = g_guest_sw_borrow.saved_tools[0];
            F<uint32_t>(civ, kCivSwTools + 4) = g_guest_sw_borrow.saved_tools[1];
            F<uint32_t>(civ, kCivSwTools + 8) = g_guest_sw_borrow.saved_tools[2];
        }
        if (g_guest_sw_borrow.timers && F<uint32_t>(civ, kCivSwTimers) == g_guest_sw_borrow.borrowed_timers_begin) {
            F<uint32_t>(civ, kCivSwTimers) = g_guest_sw_borrow.saved_timers[0];
            F<uint32_t>(civ, kCivSwTimers + 4) = g_guest_sw_borrow.saved_timers[1];
            F<uint32_t>(civ, kCivSwTimers + 8) = g_guest_sw_borrow.saved_timers[2];
        }
    }
    g_guest_sw_borrow = GuestSwBorrow{};
}

static void unalias_sw_on_dtor(void* civ)
{
    if (!civ)
        return;
    if (g_guest_sw_borrow.civ && (civ == g_guest_sw_borrow.civ || civ == g_guest_sw_borrow.source_civ))
        restore_guest_sw_tools();
    for (auto& [b, src] : g_active_sw_borrows) {
        if (!b || !b->civ)
            continue;
        if (b->civ == civ || src == civ) {
            if (skg::readable(b->civ, kCivSwTimers + 12)) {
                if (b->active_timers_borrow) {
                    F<uint32_t>(b->civ, kCivSwTimers) = b->saved_timers[0];
                    F<uint32_t>(b->civ, kCivSwTimers + 4) = b->saved_timers[1];
                    F<uint32_t>(b->civ, kCivSwTimers + 8) = b->saved_timers[2];
                }
                if (b->active_borrow) {
                    F<uint32_t>(b->civ, kCivSwTools) = b->saved[0];
                    F<uint32_t>(b->civ, kCivSwTools + 4) = b->saved[1];
                    F<uint32_t>(b->civ, kCivSwTools + 8) = b->saved[2];
                }
            }
            b->civ = nullptr;
        }
    }
    g_isolated_sw_timers.erase(civ);
}

static void SK_THISCALL h_CivDtor(void* civ)
{
    unalias_sw_on_dtor(civ);
    o_CivDtor(civ);
}

static void* SK_THISCALL h_CivScalarDtor(void* civ, uint32_t flags)
{
    unalias_sw_on_dtor(civ);
    return o_CivScalarDtor(civ, flags);
}

// Resolve cCivilization::~cCivilization (GOG 2024 0x00BF3830) via the live vtable slot 2 deleting destructor thunk
// (0x00BF4470: push esi; mov esi, ecx; call 0x00BF3830), falling back to hooking slot 2 directly.
static bool ensure_civ_dtor_hook(void* civ)
{
    if (o_CivDtor || o_CivScalarDtor)
        return true;
    if (g_civ_dtor_hook_tried || !H || !M || !civ || !skg::readable(civ, sizeof(uintptr_t)))
        return false;
    uintptr_t vt = F<uintptr_t>(civ, 0);
    if (!vt || !skg::readable((void*)vt, 3 * sizeof(uintptr_t)))
        return false;
    uintptr_t thunk = ((const uintptr_t*)vt)[2];
    if (!thunk || !skg::readable((void*)thunk, 8))
        return false;
    g_civ_dtor_hook_tried = true;
    const uint8_t* p = (const uint8_t*)thunk;
    if (p[0] == 0x56 && p[1] == 0x8B && p[2] == 0xF1 && p[3] == 0xE8) {
        int32_t rel = 0;
        memcpy(&rel, p + 4, 4);
        uintptr_t dtor = thunk + 8 + (uintptr_t)(intptr_t)rel;
        if (skg::readable((void*)dtor, 8) &&
            H->hook_create(M, (void*)dtor, (void*)h_CivDtor, (void**)&o_CivDtor) == 0 && o_CivDtor) {
            H->log(M, SK_INFO, "civ_rivals: hooked cCivilization::~cCivilization at %p via vtable thunk %p",
                   (void*)dtor, (void*)thunk);
            return true;
        }
    }
    if (H->hook_create(M, (void*)thunk, (void*)h_CivScalarDtor, (void**)&o_CivScalarDtor) == 0 && o_CivScalarDtor) {
        H->log(M, SK_INFO, "civ_rivals: hooked cCivilization deleting dtor thunk at %p", (void*)thunk);
        return true;
    }
    H->log(M, SK_WARN, "civ_rivals: failed to hook cCivilization dtor from vtable %p", (void*)vt);
    return false;
}

// Allocate or reuse a per-civ isolated cGameTime[12] buffer initialized from an existing cGameTime template
// (preserving vtable at +0x00 and clock function pointer at +0x1C with idle state: running=0, elapsed=0, start=0).
static uint32_t get_isolated_sw_timers(void* target_civ, void* template_civ)
{
    if (!target_civ || !template_civ)
        return 0;
    auto it = g_isolated_sw_timers.find(target_civ);
    if (it != g_isolated_sw_timers.end() && it->second)
        return (uint32_t)(uintptr_t)it->second->buf;
    if (!skg::readable(template_civ, kCivSwTimers + 12))
        return 0;
    uint32_t hm0 = F<uint32_t>(template_civ, kCivSwTimers);
    uint32_t hm1 = F<uint32_t>(template_civ, kCivSwTimers + 4);
    if (!sw_vec_valid(hm0, hm1, kSwTimersMinBytes) || !skg::readable((void*)(uintptr_t)hm0, 32))
        return 0;
    uint8_t tmpl[32];
    memcpy(tmpl, (const void*)(uintptr_t)hm0, 32);
    // Reset accumulated (+0x08..+0x0F), start (+0x10..+0x17), running (+0x18), and padding (+0x04..+0x07, +0x19..+0x1B).
    memset(tmpl + 4, 0, 24);
    auto entry = std::make_unique<IsolatedSwTimers>();
    for (int i = 0; i < 12; i++)
        memcpy(entry->buf + i * 32, tmpl, 32);
    uint32_t addr = (uint32_t)(uintptr_t)entry->buf;
    g_isolated_sw_timers[target_civ] = std::move(entry);
    return addr;
}

static void ensure_guest_sw_tools(void* my_civ)
{
    if (!g_fix_civ_guest_sw || !my_civ || !is_guest() || !active() || g_in_save)
        return;
    void* orig_pc = orig_player_civ();
    if (!orig_pc || orig_pc == my_civ)
        return;
    if (g_guest_sw_borrow.civ && (g_guest_sw_borrow.civ != my_civ || g_guest_sw_borrow.source_civ != orig_pc))
        restore_guest_sw_tools();
    if (!skg::readable(my_civ, kCivSwTimers + 12) || !skg::readable(orig_pc, kCivSwTimers + 12))
        return;
    // Never alias +0x470/+0x490 persistently without ~cCivilization hooked to un-alias before free/Release.
    if (!ensure_civ_dtor_hook(orig_pc))
        return;
    if (!g_guest_sw_borrow.tools) {
        uint32_t t0 = F<uint32_t>(my_civ, kCivSwTools);
        uint32_t t1 = F<uint32_t>(my_civ, kCivSwTools + 4);
        uint32_t h0 = F<uint32_t>(orig_pc, kCivSwTools);
        uint32_t h1 = F<uint32_t>(orig_pc, kCivSwTools + 4);
        uint32_t h2 = F<uint32_t>(orig_pc, kCivSwTools + 8);
        if (sw_borrow_needed(false, t0, t1, h0, h1, kSwToolsMinBytes)) {
            g_guest_sw_borrow.civ = my_civ;
            g_guest_sw_borrow.source_civ = orig_pc;
            g_guest_sw_borrow.saved_tools[0] = t0;
            g_guest_sw_borrow.saved_tools[1] = t1;
            g_guest_sw_borrow.saved_tools[2] = F<uint32_t>(my_civ, kCivSwTools + 8);
            g_guest_sw_borrow.borrowed_tools_begin = h0;
            F<uint32_t>(my_civ, kCivSwTools) = h0;
            F<uint32_t>(my_civ, kCivSwTools + 4) = h1;
            F<uint32_t>(my_civ, kCivSwTools + 8) = h2;
            g_guest_sw_borrow.tools = true;
            g_st.sw_guest_borrows++;
            if (H && M)
                H->log(M, SK_INFO, "civ_rivals: borrowed superweapon tools (+0x470) onto guest nation %p (BUG-1581)",
                       my_civ);
        }
    }
    if (!g_guest_sw_borrow.timers) {
        uint32_t t0 = F<uint32_t>(my_civ, kCivSwTimers);
        uint32_t t1 = F<uint32_t>(my_civ, kCivSwTimers + 4);
        uint32_t h0 = F<uint32_t>(orig_pc, kCivSwTimers);
        uint32_t h1 = F<uint32_t>(orig_pc, kCivSwTimers + 4);
        if (sw_borrow_needed(false, t0, t1, h0, h1, kSwTimersMinBytes)) {
            if (uint32_t iso = get_isolated_sw_timers(my_civ, orig_pc)) {
                g_guest_sw_borrow.civ = my_civ;
                g_guest_sw_borrow.source_civ = orig_pc;
                g_guest_sw_borrow.saved_timers[0] = t0;
                g_guest_sw_borrow.saved_timers[1] = t1;
                g_guest_sw_borrow.saved_timers[2] = F<uint32_t>(my_civ, kCivSwTimers + 8);
                g_guest_sw_borrow.borrowed_timers_begin = iso;
                F<uint32_t>(my_civ, kCivSwTimers) = iso;
                F<uint32_t>(my_civ, kCivSwTimers + 4) = iso + (uint32_t)kSwTimersMinBytes;
                F<uint32_t>(my_civ, kCivSwTimers + 8) = iso + (uint32_t)kSwTimersMinBytes;
                g_guest_sw_borrow.timers = true;
            }
        }
    }
}

void on_city_specialty_changed(void* city, void* civ, int new_spec)
{
    if (!active() || !city || !valid_native_specialty(new_spec))
        return;
    if (civ && a_CivRefreshUnlocks)
        thiscall<void>(a_CivRefreshUnlocks, civ);
    int pid = civ ? player_of_pol(civ::pol_of(civ)) : player_of_pol(civ::pol_of(city));
    if (pid >= 0 && pid < kMaxPlayers)
        ensure_civ_vehicle_designs(civ ? civ : civ_of_player((uint8_t)pid), (uint8_t)pid, new_spec);
    if (is_host())
        g_assign_dirty = true;
}

void suppress_local_spend()
{
    g_suppress_spend_until = now_s() + 0.08;
}

void note_local_spend(void* civ, float amount)
{
    if (!active() || !civ || civ != my_civ() || !std::isfinite(amount) || amount <= 0.0f)
        return;
    double now = now_s();
    g_last_local_spend = {civ, amount, now};
    if (g_fix_civ_diplo_spend && is_guest() && civ::planner_city() == nullptr && now > g_suppress_spend_until &&
        amount <= kMaxGiftAmount) {
        g_pending_diplo_spend = {civ, amount, now};
        g_diplo_spend_hold_until = now + 0.6;
    }
}

static void guest_flush_diplo_spend(double now)
{
    if (!g_fix_civ_diplo_spend || !is_guest() || !active())
        return;
    if (g_pending_diplo_spend.amount <= 0.0f || now - g_pending_diplo_spend.at < 0.02)
        return;
    float amt = g_pending_diplo_spend.amount;
    g_pending_diplo_spend = LocalSpend{};
    net::Writer w;
    write_diplo_spend(w, {amt});
    if (rivals::send_faction_to(0, rivals::Stage::Civ, kSkDiploSpend, w)) {
        g_diplo_spend_hold_until = now + 0.8;
        if (H && M)
            H->log(M, SK_INFO, "civ_rivals: relayed guest diplomacy spend %.0f Sporebucks to host (BUG-1612)", amt);
    }
}

bool is_player_capital(void* city, uint8_t* owner_out)
{
    if (!city || !active())
        return false;
    Vec3 pos = to_vec3(civ::city_pos(city));
    if (is_capital_city_pos(pos, g_nations, owner_out))
        return true;
    // RTS-06: protect disconnected players' frozen capitals stored in g_saved_nations.
    if (is_host() && g_fix_civ_rejoin_nation && g_saved_nations.is_reserved_capital_pos(pos)) {
        if (owner_out)
            *owner_out = 255;
        return true;
    }
    return false;
}

int my_capital_specialty()
{
    if (!active())
        return -1;
    uint8_t me = my_id();
    if (me < kMaxPlayers && g_nations[me].assigned) {
        if (valid_native_specialty(g_nations[me].cap_specialty))
            return g_nations[me].cap_specialty;
        if (void* mc = civ_by_pol(g_nations[me].pol_id)) {
            auto cs = civ::vec_of((uint8_t*)mc + civ::kCivCities);
            if (!cs.empty() && skg::readable(cs[0], civ::kCitySpecialty + 4)) {
                int sp = F<int>(cs[0], civ::kCitySpecialty);
                if (valid_native_specialty(sp))
                    return sp;
            }
        }
    }
    return -1;
}

int foreign_city_count(void* civ)
{
    if (!civ || !civ::nm())
        return 1;
    int total = (int)civ::all_cities().size();
    int own = (int)civ::vec_of((uint8_t*)civ + civ::kCivCities).size();
    return std::max(1, total - own);
}

static bool is_civ_editor_or_load_mode(uint32_t m);

// ---- BUG-1727: Unconditional applied species & design restore helpers (Host & Guest, kSessionEnd & kPlayerLeave) ----
static void restore_applied_entries(void* gc, const AppliedSpecies* srec,
                                    const std::vector<std::pair<uint32_t, AppliedDesign>>& drecs)
{
    if (!gc)
        return;
    if (srec && srec->applied[0] && srec->orig[0] && skg::readable(gc, kCivSpeciesKey + 12)) {
        uint32_t* sk = &F<uint32_t>(gc, kCivSpeciesKey);
        if (sk[0] == srec->applied[0]) {
            if (a_CivSetSpeciesKey) {
                skg::ResourceKey rk{srec->orig[0], srec->orig[1], srec->orig[2]};
                thiscall<void>(a_CivSetSpeciesKey, gc, &rk);
            } else {
                memcpy(sk, srec->orig, 12);
            }
        }
    }
    if (civ::a_DesignKey) {
        for (const auto& [did, rec] : drecs) {
            if (!rec.applied[0])
                continue;
            uint32_t* slot = thiscall<uint32_t*>(civ::a_DesignKey, gc, (int)did);
            if (slot && skg::readable(slot, 12) && slot[0] == rec.applied[0]) {
                // BUG-1783 (CIV-18): also restore {0,0,0} original slots (write raw zeros when orig[0]==0).
                if (a_CivSetDesign && rec.orig[0])
                    thiscall<void>(a_CivSetDesign, gc, did, rec.orig);
                else
                    memcpy(slot, rec.orig, 12);
            }
        }
    }
}

static void restore_applied_for_player(uint8_t pid, uint32_t pol, void* gc)
{
    AppliedSpecies srec{};
    bool has_s = false;
    if (auto sit = g_applied_species.find(pid); sit != g_applied_species.end()) {
        if (!pol || sit->second.pol == pol) {
            srec = sit->second;
            has_s = true;
            if (!pol)
                pol = srec.pol;
        }
        g_applied_species.erase(sit);
    }
    std::vector<std::pair<uint32_t, AppliedDesign>> drecs;
    for (auto it = g_applied_designs.begin(); it != g_applied_designs.end();) {
        if (it->first.first == pid) {
            drecs.push_back({it->first.second, it->second});
            it = g_applied_designs.erase(it);
        } else {
            ++it;
        }
    }
    if (!has_s && drecs.empty())
        return;
    if (gc) {
        restore_applied_entries(gc, has_s ? &srec : nullptr, drecs);
    } else if (pol && is_civ_editor_or_load_mode(game::mode_id())) {
        if (g_deferred_restores.size() < 16)
            g_deferred_restores.push_back({pol, srec, has_s, std::move(drecs)});
    }
}

static void restore_all_applied()
{
    if (g_in_save || game::mode_id() != modes::kCiv || !civ::nm())
        return;
    std::set<uint8_t> pids;
    for (const auto& [pid, _] : g_applied_species)
        pids.insert(pid);
    for (const auto& [k, _] : g_applied_designs)
        pids.insert(k.first);
    for (uint8_t pid : pids) {
        uint32_t pol = (pid < kMaxPlayers && g_nations[pid].assigned) ? g_nations[pid].pol_id : 0u;
        if (!pol) {
            if (auto sit = g_applied_species.find(pid); sit != g_applied_species.end())
                pol = sit->second.pol;
        }
        void* gc = pol ? civ_by_pol(pol) : nullptr;
        restore_applied_for_player(pid, pol, gc);
    }
    if (!g_saved_air_designs.empty() && civ::a_DesignKey) {
        for (const auto& [pk, orig] : g_saved_air_designs) {
            if (void* gc = civ_by_pol(pk.first)) {
                uint32_t* slot = thiscall<uint32_t*>(civ::a_DesignKey, gc, (int)pk.second);
                if (slot && skg::readable(slot, 12) && !slot[0] && !slot[1] && !slot[2])
                    memcpy(slot, orig.data(), 12);
            }
        }
        g_saved_air_designs.clear();
    }
}

static void drain_deferred_restores()
{
    if (g_deferred_restores.empty() || game::mode_id() != modes::kCiv || !civ::nm())
        return;
    auto list = std::move(g_deferred_restores);
    g_deferred_restores.clear();
    for (const auto& dr : list) {
        if (void* gc = dr.pol ? civ_by_pol(dr.pol) : nullptr)
            restore_applied_entries(gc, dr.has_species ? &dr.species : nullptr, dr.designs);
    }
}

// ---- Perspective swap restore & apply (R1) ----
// Pass 2 (#278 #2): Remove mode_id() == kCiv gate so Save & Quit / Editor-exit saves always restore
// swapped mIsPlayerOwned (+0x89) and mbIsPlayerCity (+0x33C) before serialization; skip UI cursor refresh during saves.
static void restore_perspective(bool for_save = false)
{
    restore_guest_sw_tools();
    g_my_city_ptrs.clear();
    g_last_persp_sweep = -100.0;
    g_last_persp_civ = nullptr;
    g_last_persp_pol = 0;
    g_last_persp_my_cities = 0;
    if (!g_swap_applied)
        return;
    g_swap_applied = false;
    if (!civ::nm())
        return;
    callguard::Hold bypass(g_bypass_swap);
    void* orig_pc = orig_player_civ();
    uint32_t orig_pol = orig_pc ? civ::pol_of(orig_pc) : g_orig_host_pol;
    for (void* c : all_civs()) {
        if (c && skg::readable(c, kCivIsPlayer + 1))
            F<uint8_t>(c, kCivIsPlayer) = (c == orig_pc) ? 1 : 0;
    }
    for (void* city : civ::all_cities()) {
        if (!city)
            continue;
        bool own = orig_pol && civ::pol_of(city) == orig_pol;
        if (a_CitySetPlayerOwned)
            thiscall<void>(a_CitySetPlayerOwned, city, own);
        else if (skg::readable(city, kCityIsPlayer + 1))
            F<uint8_t>(city, kCityIsPlayer) = own ? 1 : 0;
    }
    if (!for_save && game::mode_id() == modes::kCiv && orig_pc && a_TerrainCursorGet && a_TerrainCursorSetObj) {
        if (void* cur = skg::cdecl_call<void*>(a_TerrainCursorGet))
            thiscall<void>(a_TerrainCursorSetObj, cur, (uint8_t*)orig_pc + kCivSelectable);
    }
    // Outside temporary saves (leaving Civ Rivals / session end), restore all applied species & designs.
    if (!g_in_save)
        restore_all_applied();
}

static void apply_guest_perspective(bool force_sweep = false)
{
    if (!active() || !is_guest() || g_in_save)
        return;
    uint32_t my_pol = guest_my_pol();
    if (!my_pol)
        return;
    void* my_civ = civ_by_pol(my_pol);
    if (!my_civ || !skg::readable(my_civ, kCivExpansionBudget + 4))
        return;
    if (!g_orig_host_pol)
        g_orig_host_pol = orig_player_pol();

    double now = now_s();
    auto my_cities = civ::vec_of((uint8_t*)my_civ + civ::kCivCities);

    // H15-1: keep fast cached own-city pointer set fresh every frame inside on_frame's ReadRegionScope
    // so h_CityIsPlayer avoids per-call VirtualQuery.
    g_my_city_ptrs.clear();
    for (void* mc : my_cities)
        if (mc)
            g_my_city_ptrs.insert(mc);

    // BUG-1581: borrow +0x470 superweapon tools & +0x490 timers onto guest's NPC-origin civ so superweapon
    // targeting/HUD/firing never dereferences a null vector at 0x00BF18CA.
    ensure_guest_sw_tools(my_civ);

    // Sync authoritative wealth per-frame for guest's nation (zero NPC budgets so GetMoney == mWealth).
    // BUG-1581 / BUG-1625: NEVER overwrite mWealth while the city planner is open, while a planner
    // close-frame diff is still pending (civ::planner_snap_pending()), or while a planner spend is
    // in flight; otherwise mWealth snaps back before planner_out_tick reads net_spend (losing refunds).
    bool hold_wealth = civ::planner_city() != nullptr || civ::planner_snap_pending() ||
                       g_pending_diplo_spend.amount > 0.0f || now < g_diplo_spend_hold_until;
    if (!hold_wealth) {
        for (void* mc : my_cities)
            if (civ::planner_send_holds(mc)) {
                hold_wealth = true;
                break;
            }
    }
    const auto& me = g_nations[my_id()];
    if (!hold_wealth && std::isfinite(me.wealth) && me.wealth >= 0.0f) {
        F<float>(my_civ, kCivWealth) = me.wealth;
        F<float>(my_civ, kCivDomesticBudget) = 0.0f;
        F<float>(my_civ, kCivExpansionBudget) = 0.0f;
    }

    // H15-2: throttle expensive all_civs() / all_cities() / ensure_civ_vehicle_designs structural sweep
    // to 4 Hz (0.25 s) unless perspective, civ pointer, or owned city count just changed.
    bool do_sweep = force_sweep || !g_swap_applied || my_civ != g_last_persp_civ || my_pol != g_last_persp_pol ||
                    my_cities.size() != g_last_persp_my_cities || (now - g_last_persp_sweep >= 0.25);
    if (do_sweep) {
        g_last_persp_sweep = now;
        g_last_persp_civ = my_civ;
        g_last_persp_pol = my_pol;
        g_last_persp_my_cities = my_cities.size();

        // Update mIsPlayerOwned & mbIsSmallCiv flags so GetMoney / SpendMoney / VehicleSlotsMax / UI match Host
        for (void* c : all_civs()) {
            if (c && skg::readable(c, kCivIsSmall + 1)) {
                F<uint8_t>(c, kCivIsPlayer) = (c == my_civ) ? 1 : 0;
                if (c == my_civ)
                    F<uint8_t>(c, kCivIsSmall) = 0; // BUG-1690: +3 VehicleSlotsMax parity
            }
        }
        // BUG-1688 / pass2 (#303 #4): keep Guest's superweapon unlock flags (+0x484..+0x48F) synced to Guest's
        // own consequence cards (history::guest_card, since history::player_card returns 0 on Guests) and city count.
        if (a_CivRefreshUnlocks) {
            uint32_t c0 = history::guest_card(history::kCell);
            uint32_t c1 = history::guest_card(history::kCreature);
            uint32_t c2 = history::guest_card(history::kTribe);
            uint32_t c3 = history::guest_owns() ? 1u : 0u;
            if (!g_swap_applied || my_cities.size() != g_guest_unlock_cities || c0 != g_guest_unlock_sig[0] ||
                c1 != g_guest_unlock_sig[1] || c2 != g_guest_unlock_sig[2] || c3 != g_guest_unlock_sig[3]) {
                g_guest_unlock_cities = my_cities.size();
                g_guest_unlock_sig[0] = c0;
                g_guest_unlock_sig[1] = c1;
                g_guest_unlock_sig[2] = c2;
                g_guest_unlock_sig[3] = c3;
                thiscall<void>(a_CivRefreshUnlocks, my_civ);
            }
        }
        // Keep Guest's own species (+0x268) and owned building/vehicle designs synced on my_civ for UI/planner/diplomacy.
        enforce_civ_air_designs(my_civ);
        guest_sync_own_species_and_designs(my_civ, my_pol, now);

        // Update city mbIsPlayerCity flags & ensure vehicle designs exist for every owned city specialty (BUG-1581)
        for (void* city : civ::all_cities()) {
            if (!city)
                continue;
            bool own = civ::pol_of(city) == my_pol;
            if (own)
                g_my_city_ptrs.insert(city);
            if (a_CitySetPlayerOwned)
                thiscall<void>(a_CitySetPlayerOwned, city, own);
            else if (skg::readable(city, kCityIsPlayer + 1))
                F<uint8_t>(city, kCityIsPlayer) = own ? 1 : 0;
            if (own && skg::readable(city, civ::kCitySpecialty + 4))
                ensure_civ_vehicle_designs(my_civ, my_id(), F<int>(city, civ::kCitySpecialty));
        }
        // BUG-1563: replicate converted capital specialties from SK_ASSIGN onto the guest's local cities
        if (g_fix_civ_spec_convert) {
            for (int i = 0; i < kMaxPlayers; i++) {
                if (!g_nations[i].assigned || !valid_native_specialty(g_nations[i].cap_specialty))
                    continue;
                void* nc = civ_by_pol(g_nations[i].pol_id);
                void* cap_city = nullptr;
                if (nc) {
                    auto ncs = civ::vec_of((uint8_t*)nc + civ::kCivCities);
                    if (!ncs.empty())
                        cap_city = ncs[0];
                }
                if (!cap_city) {
                    net::Vec3 cp{g_nations[i].cap_pos.x, g_nations[i].cap_pos.y, g_nations[i].cap_pos.z};
                    cap_city = civ::local_city_near(cp);
                }
                if (!cap_city || !skg::readable(cap_city, civ::kCitySpecialty + 4))
                    continue;
                int want = g_nations[i].cap_specialty;
                int cur_spec = F<int>(cap_city, civ::kCitySpecialty);
                int cur_cap = skg::readable(cap_city, 0x29C + 4) ? F<int>(cap_city, 0x29C) : want;
                if (cur_spec != want || cur_cap != want) {
                    apply_city_specialty(cap_city, nc, want);
                    if (i == my_id())
                        ensure_civ_vehicle_designs(my_civ, my_id(), want);
                    if (cur_spec != want) {
                        g_st.spec_converted++;
                        if (H && M)
                            H->log(M, SK_INFO,
                                   "civ_rivals: synced converted capital specialty %d -> %d (%s) for player %d on guest (BUG-1563)",
                                   cur_spec, want, civ_specialty_name(want), i);
                    }
                }
            }
        }
        // Point TerrainCursor selectable objects vector to guest's own nation (+0xD4)
        if (a_TerrainCursorGet && a_TerrainCursorSetObj) {
            if (void* cur = skg::cdecl_call<void*>(a_TerrainCursorGet))
                thiscall<void>(a_TerrainCursorSetObj, cur, (uint8_t*)my_civ + kCivSelectable);
        }
    }
    if (!g_swap_applied) {
        g_swap_applied = true;
        if (H && M)
            H->log(M, SK_INFO, "civ_rivals: guest perspective swapped to nation pol=0x%08X (civ=%p wealth=%.0f, BUG-1549)",
                   (unsigned)my_pol, my_civ, me.wealth);
        civ::rivals_rebuild_guest_roster(my_pol); // BUG-2044: populate right-rail vehicle roster for swapped nation
        // BUG-1592: center the guest's camera on their own assigned capital city once upon entering Civ Rivals.
        if (g_fix_civ_guest_camera && !g_camera_centered && a_SimCamGet && a_SimCamGoTo) {
            float pt[3] = {me.cap_pos.x, me.cap_pos.y, me.cap_pos.z};
            auto my_cities = civ::vec_of((uint8_t*)my_civ + civ::kCivCities);
            if (!my_cities.empty() && my_cities[0] && a_CityCenterPt &&
                skg::readable((uint8_t*)my_cities[0] + 0x324, 4) && F<void*>(my_cities[0], 0x324)) {
                thiscall<float*>(a_CityCenterPt, my_cities[0], pt);
            }
            if (std::isfinite(pt[0]) && std::isfinite(pt[1]) && std::isfinite(pt[2]) &&
                (pt[0] != 0.0f || pt[1] != 0.0f || pt[2] != 0.0f)) {
                void* cam = skg::cdecl_call<void*>(a_SimCamGet);
                if (cam && skg::readable(cam, 0x394)) {
                    thiscall<void>(a_SimCamGoTo, cam, pt, true, true);
                    g_camera_centered = true;
                    if (H && M)
                        H->log(M, SK_INFO, "civ_rivals: centered guest camera on own capital (%.1f, %.1f, %.1f, BUG-1592)",
                               pt[0], pt[1], pt[2]);
                }
            }
        }
        // BUG-1590, BUG-1595: local-only toast via C.feed (never C.notice, which broadcasts to all peers).
        if (g_fix_civ_spec_pick && !g_spec_hint_shown && can_pick_my_specialty() && C.feed) {
            g_spec_hint_shown = true;
            int sp = my_capital_specialty();
            const char* sp_nm = i18n::tr(civ_specialty_name(sp), civ_specialty_name_ru(sp));
            char nb[220];
            snprintf(nb, sizeof nb, "%s: %s. %s",
                     i18n::tr("Starting specialty"),
                     sp_nm[0] ? sp_nm : i18n::tr("Unknown"),
                     i18n::tr("Choose Military / Religious / Economic in F9 -> Rivals (before 2nd city)"));
            C.feed(nb);
        }
    }
}

static void reset_state(bool defer_native = false)
{
    // Pass 3 NET-16 + TC-04: Snapshot pending native restores and clear all mod state immediately, then
    // defer native engine calls outside Present() via H->run_outside_frame (synchronous on EndPath::Unload).
    // Note: kSessionEnd runs AFTER g_sess.leave() has cleared role() to None, so never gate these restores
    // on is_host().
    restore_guest_sw_tools();
    const bool was_swapped = g_swap_applied;
    const uint32_t saved_orig_host_pol = g_orig_host_pol;
    const bool in_save = g_in_save;
    const uint32_t wepoch = game::world_epoch();

    g_swap_applied = false;
    g_my_city_ptrs.clear();
    g_last_persp_sweep = -100.0;
    g_last_persp_civ = nullptr;
    g_last_persp_pol = 0;
    g_last_persp_my_cities = 0;

    std::vector<std::tuple<uint32_t, AppliedSpecies, bool, std::vector<std::pair<uint32_t, AppliedDesign>>>>
        applied_to_restore;
    {
        std::set<uint8_t> pids;
        for (const auto& [pid, _] : g_applied_species)
            pids.insert(pid);
        for (const auto& [k, _] : g_applied_designs)
            pids.insert(k.first);
        for (uint8_t pid : pids) {
            uint32_t pol = (pid < kMaxPlayers && g_nations[pid].assigned) ? g_nations[pid].pol_id : 0u;
            AppliedSpecies srec{};
            bool has_s = false;
            if (auto sit = g_applied_species.find(pid); sit != g_applied_species.end()) {
                if (!pol || sit->second.pol == pol) {
                    srec = sit->second;
                    has_s = true;
                    if (!pol)
                        pol = srec.pol;
                }
            }
            std::vector<std::pair<uint32_t, AppliedDesign>> drecs;
            for (const auto& [k, d] : g_applied_designs)
                if (k.first == pid)
                    drecs.push_back({k.second, d});
            if (pol && (has_s || !drecs.empty()))
                applied_to_restore.push_back({pol, srec, has_s, std::move(drecs)});
        }
    }
    auto saved_air_restore = std::move(g_saved_air_designs);
    g_saved_air_designs.clear();

    const uint32_t host_sp_applied = g_species_applied[0].instance;
    const creations::Key host_sp_orig = g_host_species_orig.instance ? g_host_species_orig : g_host_species_want;

    std::vector<uint32_t> guest_pols_clear;
    if (!was_swapped) {
        for (int i = 1; i < kMaxPlayers; i++) {
            if (g_nations[i].assigned && g_nations[i].pol_id)
                guest_pols_clear.push_back(g_nations[i].pol_id);
        }
    }
    std::vector<std::pair<uint32_t, void*>> trade_clears;
    for (const auto& [sp_pol, pt] : g_pending_trade_prompts)
        if (pt.target_city.p)
            trade_clears.push_back({sp_pol, pt.target_city.p});

    auto do_native_restore = [was_swapped, saved_orig_host_pol, in_save, wepoch,
                              applied_to_restore = std::move(applied_to_restore),
                              saved_air_restore = std::move(saved_air_restore), host_sp_applied, host_sp_orig,
                              guest_pols_clear = std::move(guest_pols_clear),
                              trade_clears = std::move(trade_clears)]() {
        if (game::world_epoch() != wepoch || !civ::nm())
            return;
        if (was_swapped) {
            callguard::Hold bypass(g_bypass_swap);
            void* orig_pc = orig_player_civ();
            uint32_t orig_pol = orig_pc ? civ::pol_of(orig_pc) : saved_orig_host_pol;
            for (void* c : all_civs()) {
                if (c && skg::readable(c, kCivIsPlayer + 1))
                    F<uint8_t>(c, kCivIsPlayer) = (c == orig_pc) ? 1 : 0;
            }
            for (void* city : civ::all_cities()) {
                if (!city)
                    continue;
                bool own = orig_pol && civ::pol_of(city) == orig_pol;
                if (a_CitySetPlayerOwned)
                    thiscall<void>(a_CitySetPlayerOwned, city, own);
                else if (skg::readable(city, kCityIsPlayer + 1))
                    F<uint8_t>(city, kCityIsPlayer) = own ? 1 : 0;
            }
            if (game::mode_id() == modes::kCiv && orig_pc && a_TerrainCursorGet && a_TerrainCursorSetObj) {
                if (void* cur = skg::cdecl_call<void*>(a_TerrainCursorGet))
                    thiscall<void>(a_TerrainCursorSetObj, cur, (uint8_t*)orig_pc + kCivSelectable);
            }
        }
        if (!in_save && game::mode_id() == modes::kCiv) {
            for (const auto& [pol, srec, has_s, drecs] : applied_to_restore) {
                if (void* gc = civ_by_pol(pol))
                    restore_applied_entries(gc, has_s ? &srec : nullptr, drecs);
            }
            if (!saved_air_restore.empty() && civ::a_DesignKey) {
                for (const auto& [pk, orig] : saved_air_restore) {
                    if (void* gc = civ_by_pol(pk.first)) {
                        uint32_t* slot = thiscall<uint32_t*>(civ::a_DesignKey, gc, (int)pk.second);
                        if (slot && skg::readable(slot, 12) && !slot[0] && !slot[1] && !slot[2])
                            memcpy(slot, orig.data(), 12);
                    }
                }
            }
            if (host_sp_applied && host_sp_orig.instance && host_sp_orig.instance != host_sp_applied) {
                if (void* hc = orig_player_civ(); hc && skg::readable(hc, kCivSpeciesKey + 12)) {
                    uint32_t* sk = &F<uint32_t>(hc, kCivSpeciesKey);
                    if (sk[0] == host_sp_applied) {
                        if (a_CivSetSpeciesKey) {
                            skg::ResourceKey rk{host_sp_orig.instance, host_sp_orig.type, host_sp_orig.group};
                            thiscall<void>(a_CivSetSpeciesKey, hc, &rk);
                        } else {
                            sk[0] = host_sp_orig.instance;
                            sk[1] = host_sp_orig.type;
                            sk[2] = host_sp_orig.group;
                        }
                    }
                }
            }
            if (!was_swapped && !guest_pols_clear.empty()) {
                if (void* orig_pc = orig_player_civ()) {
                    for (uint32_t pol : guest_pols_clear) {
                        if (void* gc = civ_by_pol(pol); gc && gc != orig_pc && skg::readable(gc, kCivIsPlayer + 1))
                            F<uint8_t>(gc, kCivIsPlayer) = 0;
                    }
                }
            }
            for (const auto& [sp_pol, cp] : trade_clears)
                clear_sender_trade_state_if_matching(sp_pol, cp);
        }
    };

    g_spec_hint_shown = false;
    g_camera_centered = false;
    for (int i = 0; i < kMaxPlayers; i++) {
        g_nations[i] = PlayerNation{(uint8_t)i, 0, {}, 0.0f, false};
        g_slot_key[i].clear();
        g_last_city_counts[i] = 0;
    }
    g_saved_nations.clear();
    g_saved_store_serial = 0;
    g_npc_rels.clear();
    g_guest_npc_rels.clear();
    g_spec_hint_shown = false;
    g_orig_host_pol = 0;
    g_assign_dirty = false;
    g_npcrel_dirty = false;
    g_race_ended = false;
    g_draft_started = false;
    g_transition_ready = false;
    g_planet_won_shown = false;
    g_last_guest_rel_sync = -100.0;
    g_last_attack_block_notice = -100.0;
    g_next_offline_order_notice.fill(0.0);
    g_last_synced_rels.fill(rivals::Relation::Neutral);
    g_have_synced_rels = false;
    g_draft_winner = 255;
    g_draft_applied_ids.clear();
    for (int i = 0; i < kMaxPlayers; i++)
        g_species_applied[i] = creations::Key{};
    g_host_species_sent = creations::Key{};
    g_last_host_sp_tx = -100.0;
    g_host_species_want = creations::Key{};
    g_host_species_orig = creations::Key{};
    g_host_sp_wait_key = 0;
    g_host_sp_wait_since = -1.0;
    g_war_captured_from.clear();
    g_applied_designs.clear();
    g_applied_species.clear();
    g_deferred_restores.clear();
    g_pending_trade_prompts.clear();
    g_last_trade_prompt_sweep = -100.0;
    g_pending_npc_offers.clear();
    g_npc_offer_cooldown.clear();
    g_pending_draft_applies.clear();
    for (int i = 0; i < kMaxPlayers; i++) {
        g_last_gift_inf_at[i] = -100.0;
        g_last_allied_trade_inf_at[i] = -100.0;
        g_last_trade_delivery_inf_at[i] = -100.0;
        g_spec_picked_once[i] = false;
        g_spec_pick_locked[i] = false;
        g_takeover_at[i] = -1.0;
        g_extra_spec_vehs[i] = 0;
        g_pending_takeover[i] = PendingTakeoverNotice{};
        for (int j = 0; j < kMaxPlayers; j++)
            g_last_gift_pair_at[i][j] = -1000.0;
    }
    g_key_takeover_at.clear();
    g_key_extra_vehs.clear();
    g_diplo_dervish_until.clear();
    g_last_sw_cap_notice = -100.0;
    g_last_buy_block_notice = -100.0;
    g_last_together_comm_notice = -100.0;
    g_designs_dirty = true;
    g_last_local_spend = LocalSpend{};
    g_pending_diplo_spend = LocalSpend{};
    g_suppress_spend_until = -100.0;
    g_diplo_spend_hold_until = -100.0;
    g_isolated_sw_timers.clear();
    g_active_sw_borrows.clear(); // VER-GAME-01: never retain stale borrow guards across world/session reset
    g_capture_toast_at.clear();
    g_had_rivals_peer = false;
    g_ever_had_contestable = false;
    g_civ_rivals_eval_start = -100.0;
    g_guest_unlock_sig[0] = g_guest_unlock_sig[1] = g_guest_unlock_sig[2] = g_guest_unlock_sig[3] = 0;
    g_guest_unlock_cities = 0;
    g_in_civ_session = false;
    g_pending_race_winner = 255;
    g_away_gifts.clear();
    g_away_diplo_gifts.clear();
    g_away_spec_picks.clear();
    g_away_diplo_spends.clear();
    g_away_comm_actions.clear();
    g_away_inf_charges.clear();
    g_away_draft_picks.clear();
    g_away_npc_infs.clear();
    g_away_drain_queued = false;
    g_away_drain_gen++;

    if (defer_native && H && H->run_outside_frame)
        H->run_outside_frame([](void* ud) { auto* fn = (std::function<void()>*)ud; (*fn)(); delete fn; },
                             new std::function<void()>(std::move(do_native_restore)));
    else
        do_native_restore();
}

static void on_lifecycle_event(const lifecycle::Ctx& c)
{
    if (c.event == lifecycle::kPlayerLeave) {
        if (c.player >= 1 && c.player < kMaxPlayers) {
            // BUG-1701 / Pass 3 TC-04 + NET-16: drop queued away ops and sweep leaving player's pending trade
            // prompts, resetting sender_civ+0x434/+0x438 and restoring species/designs safely outside Present().
            uint8_t pid = c.player;
            cancel_away_gifts(g_away_gifts, g_away_diplo_gifts, g_nations, pid);
            std::vector<std::pair<uint32_t, void*>> trade_clears;
            for (auto it = g_pending_trade_prompts.begin(); it != g_pending_trade_prompts.end();) {
                if (it->second.target_pid == pid) {
                    if (it->second.target_city.p)
                        trade_clears.push_back({it->first, it->second.target_city.p});
                    it = g_pending_trade_prompts.erase(it);
                } else {
                    ++it;
                }
            }
            std::erase_if(g_pending_npc_offers, [pid](const auto& it) { return it.second.target_pid == pid; });
            g_last_gift_inf_at[pid] = -100.0;
            g_last_allied_trade_inf_at[pid] = -100.0;
            g_last_trade_delivery_inf_at[pid] = -100.0;
            for (int j = 0; j < kMaxPlayers; j++) {
                g_last_gift_pair_at[pid][j] = -1000.0;
                g_last_gift_pair_at[j][pid] = -1000.0;
            }
            std::erase_if(g_away_spec_picks, [pid](const AwaySpecPick& x) { return x.from == pid; });
            std::erase_if(g_away_diplo_spends, [pid](const AwayDiploSpend& x) { return x.from == pid; });
            std::erase_if(g_away_comm_actions, [pid](const AwayCommAction& x) { return x.from == pid; });
            std::erase_if(g_away_inf_charges, [pid](const AwayInfCharge& x) { return x.actor == pid; });
            std::erase_if(g_away_draft_picks, [pid](const AwayDraftPick& x) { return x.actor == pid; });
            std::erase_if(g_away_npc_infs, [pid](const AwayNpcInf& x) { return x.actor == pid || x.rival_id == pid; });
            std::erase_if(g_pending_draft_applies,
                          [pid](const PendingDraftApply& x) { return x.msg.target_pid == pid; });
            for (auto it = g_npc_offer_cooldown.begin(); it != g_npc_offer_cooldown.end();)
                it = (it->first.first == pid) ? g_npc_offer_cooldown.erase(it) : std::next(it);
            if (g_pending_race_winner == pid)
                g_pending_race_winner = 255;

            uint32_t pol = 0;
            AppliedSpecies srec{};
            bool has_s = false;
            std::vector<std::pair<uint32_t, AppliedDesign>> drecs;
            const bool was_host = is_host();
            const uint32_t wepoch = game::world_epoch();

            if (g_nations[pid].assigned) {
                pol = g_nations[pid].pol_id;
                void* gc = (game::mode_id() == modes::kCiv && civ::nm() && pol) ? civ_by_pol(pol) : nullptr;
                // Extract applied species/designs now so mod tables are clean immediately.
                if (auto sit = g_applied_species.find(pid); sit != g_applied_species.end()) {
                    if (!pol || sit->second.pol == pol) {
                        srec = sit->second;
                        has_s = true;
                        if (!pol)
                            pol = srec.pol;
                    }
                    g_applied_species.erase(sit);
                }
                for (auto it = g_applied_designs.begin(); it != g_applied_designs.end();) {
                    if (it->first.first == pid) {
                        drecs.push_back({it->first.second, it->second});
                        it = g_applied_designs.erase(it);
                    } else {
                        ++it;
                    }
                }
                // BUG-1581 / BUG-2031: persist player_key -> pol_id and spec_pick_locked across disconnect/reconnect!
                if (g_fix_civ_rejoin_nation) {
                    std::string pkey = !g_slot_key[pid].empty() ? g_slot_key[pid] : player_stable_key(pid);
                    if (!pkey.empty() && pol) {
                        double now = now_s();
                        if (g_takeover_at[pid] >= 0.0)
                            g_key_takeover_at[pkey] = g_takeover_at[pid];
                        g_key_extra_vehs[pkey] = g_extra_spec_vehs[pid];
                        int live_cities = gc ? (int)civ::vec_of((uint8_t*)gc + civ::kCivCities).size() : 1;
                        double elapsed = (g_takeover_at[pid] >= 0.0) ? std::max(0.0, now - g_takeover_at[pid]) : 0.0;
                        bool locked = g_spec_pick_locked[pid] || g_spec_picked_once[pid] ||
                                      !can_pick_starting_specialty(true, live_cities, kCitySpecMilitary,
                                                                   g_spec_picked_once[pid], elapsed,
                                                                   g_extra_spec_vehs[pid]);
                        g_saved_nations.remember(pkey, pol, g_nations[pid].cap_pos, g_nations[pid].cap_specialty,
                                                 g_spec_picked_once[pid], locked);
                        if (H && M)
                            H->log(M, SK_INFO,
                                   "civ_rivals: preserved nation pol=0x%08X for disconnected player %u (key=%s, locked=%d, BUG-1581/2031)",
                                   (unsigned)pol, (unsigned)pid, pkey.c_str(), (int)locked);
                    }
                }
                g_nations[pid] = PlayerNation{pid, 0, {}, 0.0f, false};
                g_slot_key[pid].clear();
                g_species_applied[pid] = creations::Key{};
                g_spec_picked_once[pid] = false;
                g_spec_pick_locked[pid] = false;
                g_takeover_at[pid] = -1.0;
                g_extra_spec_vehs[pid] = 0;
                g_pending_takeover[pid] = PendingTakeoverNotice{};
                g_assign_dirty = true;
            }

            if (!trade_clears.empty() || pol != 0) {
                auto do_leave_native = [wepoch, was_host, pol, srec, has_s, drecs = std::move(drecs),
                                        trade_clears = std::move(trade_clears)]() mutable {
                    if (game::world_epoch() != wepoch)
                        return;
                    for (const auto& [sp_pol, cp] : trade_clears)
                        clear_sender_trade_state_if_matching(sp_pol, cp);
                    if (!pol || player_of_pol(pol) >= 0)
                        return;
                    void* gc = (game::mode_id() == modes::kCiv && civ::nm()) ? civ_by_pol(pol) : nullptr;
                    if (was_host && gc && gc != orig_player_civ() && skg::readable(gc, kCivIsPlayer + 1))
                        F<uint8_t>(gc, kCivIsPlayer) = 0;
                    if (has_s || !drecs.empty()) {
                        if (gc)
                            restore_applied_entries(gc, has_s ? &srec : nullptr, drecs);
                        else if (is_civ_editor_or_load_mode(game::mode_id()) && g_deferred_restores.size() < 16)
                            g_deferred_restores.push_back({pol, srec, has_s, std::move(drecs)});
                    }
                };
                if (H && H->run_outside_frame)
                    H->run_outside_frame([](void* ud) { auto* fn = (std::function<void()>*)ud; (*fn)(); delete fn; },
                                         new std::function<void()>(std::move(do_leave_native)));
                else
                    do_leave_native();
            }
        }
        return;
    }
    constexpr uint8_t kEndPathUnload = 1; // EndPath::Unload in coop_state.h
    bool defer_native = !(c.event == lifecycle::kSessionEnd && c.path == kEndPathUnload);
    reset_state(defer_native);
}

LIFECYCLE_HOOK("civ_rivals.lifecycle", lifecycle::kSessionEnd | lifecycle::kWorldChange | lifecycle::kPlayerLeave, -20,
               on_lifecycle_event, true);

// BUG-1581: store persistence for player_key -> rival nation pol_id across host saves/reloads.
static void load_saved_nations_from_store()
{
    if (!g_fix_civ_rejoin_nation || !is_host())
        return;
    pstore::Store* w = store::world();
    if (!w || store::serial() == g_saved_store_serial)
        return;
    g_saved_store_serial = store::serial();
    if (const pstore::Record* r = w->get_world("civ.rivals_nations"); r && r->ver == 1 && !r->data.empty()) {
        net::Reader rd(r->data.data(), r->data.size());
        NationMemory loaded;
        if (read_saved_nations(rd, loaded)) {
            for (const auto& [k, sv] : loaded.by_key)
                if (!g_saved_nations.has(k))
                    g_saved_nations.by_key[k] = sv;
            if (H && M)
                H->log(M, SK_INFO, "civ_rivals: loaded %u persisted rival nation claim(s) from world store (BUG-1581)",
                       (unsigned)loaded.by_key.size());
        }
    }
}

static void save_nations_to_store(pstore::Store& s, int64_t now)
{
    if (!g_fix_civ_rejoin_nation || &s != store::world())
        return;
    // BUG-2005: Save & Quit can flush the world store after mode_id() has already left kCiv.
    if (game::mode_id() != modes::kCiv &&
        (g_saved_nations.by_key.empty() || !g_saved_store_serial || g_saved_store_serial != store::serial()))
        return;
    if (g_saved_nations.by_key.empty() && !s.get_world("civ.rivals_nations"))
        return;
    net::Writer w;
    write_saved_nations(w, g_saved_nations);
    s.put_world("civ.rivals_nations", 1, w.data);
    std::vector<std::string> keys;
    for (const auto& [k, sv] : g_saved_nations.by_key) {
        (void)sv;
        keys.push_back(k);
    }
    store::mark_owners(s, "civ.rivals_nation", keys, now);
}

static bool g_rivals_store_reg = store::add(
    {"civ.rivals_nations", save_nations_to_store,
     [](const std::string& from, const std::string& to) {
         g_saved_nations.adopt(from, to);
         for (int i = 0; i < kMaxPlayers; i++)
             if (g_slot_key[i] == from)
                 g_slot_key[i] = to;
     },
     [] { load_saved_nations_from_store(); }});

static bool g_rivals_designs_reg = species::on_change("civ_rivals.designs", [](uint8_t pid) {
    g_designs_dirty = true;
    if (pid < kMaxPlayers)
        g_species_applied[pid] = creations::Key{};
});

static void on_save_start()
{
    g_in_save = true;
    restore_perspective(true);
    save_guest_designs_strip(true);
}

static void on_save_end()
{
    g_in_save = false;
    save_guest_designs_strip(false);
    if (active() && is_guest())
        apply_guest_perspective(true);
}

// ---- Hooks (R1, R2, R4, R7) ----
static void* SK_THISCALL h_GetPlayerCiv(void* nm)
{
    // P2-05: Scoped Guest political ID match inside cRelationshipManager::RecordFoughtEnemyEvent
    // (EP1 0x00D062D8 -> ret 0x00D062DD) so Guest kills trigger native common-enemy diplomacy bonuses.
    if (g_fought_enemy_pol && a_RecordFoughtEnemy_PlayerCiv_Ret &&
        (uintptr_t)__builtin_return_address(0) == a_RecordFoughtEnemy_PlayerCiv_Ret) {
        if (void* ec = civ_by_pol(g_fought_enemy_pol))
            return ec;
    }
    if (swap_active_now()) {
        if (void* my_civ = civ_by_pol(guest_my_pol())) {
            g_st.swap_hits++;
            return my_civ;
        }
    }
    return o_GetPlayerCiv(nm);
}

static uint32_t SK_THISCALL h_GetPlayerPol(void* nm)
{
    if (uint32_t tp = tribe::spoofed_player_pol_id())
        return tp;
    if (swap_active_now()) {
        uint32_t p = guest_my_pol();
        if (p) {
            g_st.swap_hits++;
            return p;
        }
    }
    return o_GetPlayerPol(nm);
}

static bool SK_THISCALL h_CityIsPlayer(void* spatial)
{
    if (is_host() && active() && spatial) {
        void* city = (uint8_t*)spatial - kCitySpatialOff;
        // Pass 2 (#278 #12): During Host LaunchTargetedSW (SW 4/7/11 City Hall snap), compare against the
        // launching civilization instead of Host's orig_player_civ so Guest Rivals SWs snap properly on Host cities.
        if (g_sw_caster_pol != 0)
            return skg::readable(city, 0x34) && civ::pol_of(city) == g_sw_caster_pol;
        // Pass 2 (#302 #26): During EstablishTradeRouteOrder_Tick (EP1 0x00DCA090), treat Guest cities as
        // player-owned so 0x00DCA23E calls h_CivRequestTrade -> kSkTradePrompt (still gated by BUG-2033 War check).
        if (g_in_trade_route_tick)
            return skg::readable(city, 0x34) && player_of_pol(civ::pol_of(city)) >= 0;
    }
    if (swap_active_now() && spatial) {
        void* city = (uint8_t*)spatial - kCitySpatialOff;
        // H15-1: fast O(1) lookup against tick()-refreshed own-city set avoids per-call VirtualQuery.
        if (!g_my_city_ptrs.empty())
            return g_my_city_ptrs.count(city) != 0;
        if (skg::readable(city, 0x34))
            return civ::pol_of(city) == guest_my_pol();
    }
    return o_CityIsPlayer(spatial);
}

// P2-04: Run the 4-line city music check from the tail of Civilization_AI (EP1 0x00BFC439..0x00BFC4B0):
//   civ+0x274 = mCityMusic (vt[13]=IsPlaying, vt[9]=Start(pos), vt[11]=Pause(bool))
//   civ+0x454 = mMusicCity (spatial at +0x120 vt[11]=GetPosition, cCity::IsMusicActive EP1 0x00BDA0F0)
static void update_civ_city_music(void* civ)
{
    if (!civ || !a_CityIsMusicActive || !skg::readable(civ, kCivMusicCity + 4))
        return;
    void* music = F<void*>(civ, kCivCityMusic);
    void* mcity = F<void*>(civ, kCivMusicCity);
    if (!music || !mcity || civ::vec_of((uint8_t*)civ + civ::kCivCities).empty())
        return;
    if (!skg::readable(music, 4) || !skg::readable(*(void**)music, 0x38))
        return;
    if (!skg::readable(mcity, kCitySpatialOff + 4))
        return;
    void* spatial = (uint8_t*)mcity + kCitySpatialOff;
    if (!skg::readable(*(void**)spatial, 0x30))
        return;
    if (skg::vcall<int>(music, 13) == 0) {
        const float* pos = skg::vcall<const float*>(spatial, 11);
        if (pos)
            skg::vcall<void>(music, 9, pos);
    }
    bool paused = thiscall<bool>(a_CityIsMusicActive, mcity);
    skg::vcall<void>(music, 11, paused);
}

static void SK_THISCALL h_CivAI(void* civ)
{
    if (active() && civ) {
        uint32_t pol = civ::pol_of(civ);
        int pid = player_of_pol(pol);
        if (is_host() && ((pid >= 1 && pid < kMaxPlayers) ||
                          (g_fix_civ_rejoin_nation && g_saved_nations.is_reserved_pol(pol)))) {
            // R2: guest-assigned (or temporarily disconnected) nation on host: skip NPC AI planner/diplomacy/growth/budgets,
            // run only the 6 s passive city + spice derrick income tick into mWealth (+0x98) and city music check (P2-04).
            g_st.ai_blocked++;
            // Pass 2 (#278 #10): Decrement mForceMinDiploCount (+0x4B8) matching cCivilization::FUN_00bf11b0
            // since vanilla AI is skipped for Guest/reserved nations.
            if (skg::readable(civ, 0x4BC) && F<int>(civ, 0x4B8) > 0)
                F<int>(civ, 0x4B8)--;
            if (a_CivIncomeTick)
                thiscall<void>(a_CivIncomeTick, civ);
            update_civ_city_music(civ);
            return;
        }
        if (is_guest()) {
            // BUG-1640 / P2-04: Guest skips NPC AI for all nations, but keeps the 4-line mCityMusic check alive
            // so my_civ (and viewed cities) are not permanently silenced.
            g_st.ai_blocked++;
            update_civ_city_music(civ);
            return;
        }
    }
    o_CivAI(civ);
}

static bool SK_THISCALL h_IsAirUnlocked(void* self)
{
    // BUG-2032: In Civ Rivals (including during g_in_save or pre-SK_ASSIGN when h_GetPlayerCiv falls through
    // to Host's orig_player_civ()), Guest must always evaluate its own assigned nation's city count (>= 4),
    // never Host's orig_player_civ()+0x298.
    if (g_fix_rivals_civ && is_guest() && sess_connected() && game::mode_id() == modes::kCiv &&
        rivals::stage_is_rivals(rivals::Stage::Civ)) {
        uint32_t mp = guest_my_pol();
        void* mc = mp ? civ_by_pol(mp) : nullptr;
        if (!mc)
            return false;
        return civ::vec_of((uint8_t*)mc + civ::kCivCities).size() >= 4;
    }
    return o_IsAirUnlocked ? o_IsAirUnlocked(self) : false;
}

static bool SK_THISCALL h_CanBuyCity(void* city, uint32_t buyer_pol)
{
    // BUG-2033: Disable native CanBuyCity for player capitals, offline reserved capitals, and non-War rival cities
    // so the economic Buy button never enables falsely on protected cities.
    if (active() && city) {
        bool is_cap = is_player_capital(city);
        bool is_res = is_reserved_city(city);
        int bpid = player_of_pol(buyer_pol);
        int opid = player_of_pol(civ::pol_of(city));
        bool war = (bpid >= 0 && bpid < kMaxPlayers && opid >= 0 && opid < kMaxPlayers && bpid != opid)
                       ? rivals::at_war((uint8_t)bpid, (uint8_t)opid)
                       : false;
        if (can_buy_city_blocked(bpid, opid, war, is_cap, is_res)) {
            if (is_host() && (is_cap || is_res) && skg::readable(city, 0x760) && F<float>(city, 0x758) > 0.0f) {
                F<float>(city, 0x758) = 0.0f;
                F<uint32_t>(city, 0x75C) = 0xFFFFFFFFu;
            }
            return false;
        }
    }
    return o_CanBuyCity ? o_CanBuyCity(city, buyer_pol) : false;
}

void notify_buy_city_blocked(void* city)
{
    if (!C.feed)
        return;
    double now = now_s();
    if (now - g_last_buy_block_notice < 2.0)
        return;
    g_last_buy_block_notice = now;
    if (city && (is_player_capital(city) || is_reserved_city(city)))
        C.feed(i18n::tr("Rival capitals cannot be bought out"));
    else
        C.feed(i18n::tr("Cannot buy out a rival city without War"));
}

static void notify_sw_capital_protected(int launcher_pid = -1)
{
    double now = now_s();
    if (now - g_last_sw_cap_notice < 3.5)
        return;
    g_last_sw_cap_notice = now;
    const char* msg = i18n::tr("Rival capital is protected from superweapons");
    if (launcher_pid >= 0 && launcher_pid < kMaxPlayers)
        notify_pair((uint8_t)launcher_pid, (uint8_t)launcher_pid, msg);
    else if (C.feed)
        C.feed(msg);
}

static void notify_global_sw_capital_exempt(void* launcher_city)
{
    if (!active() || !launcher_city)
        return;
    uint32_t lpol = civ::pol_of(launcher_city);
    int lpid = player_of_pol(lpol);
    bool any_exempt_cap = false;
    for (int i = 0; i < kMaxPlayers; i++) {
        if (g_nations[i].assigned && i != lpid) {
            any_exempt_cap = true;
            break;
        }
    }
    if (!any_exempt_cap && is_host() && g_fix_civ_rejoin_nation) {
        for (const auto& [k, sv] : g_saved_nations.by_key) {
            (void)k;
            if (sv.pol_id && sv.pol_id != lpol) {
                any_exempt_cap = true;
                break;
            }
        }
    }
    if (any_exempt_cap)
        notify_sw_capital_protected(lpid);
}

static bool SK_CDECL h_CanTargetSW(int sw_type, const float* target)
{
    if (active() && target) {
        uint8_t me = my_id();
        Vec3 pt{target[0], target[1], target[2]};
        uint32_t my_pol = (me < kMaxPlayers && g_nations[me].assigned) ? g_nations[me].pol_id : 0u;
        if (superweapon_blocked_by_capital(me, sw_type, true, pt, g_nations) ||
            (is_host() && g_fix_civ_rejoin_nation &&
             superweapon_blocked_by_reserved_capital(my_pol, sw_type, true, pt, g_saved_nations))) {
            notify_sw_capital_protected();
            return false;
        }
    }
    if (active() && is_guest() && g_fix_civ_guest_sw) {
        void* mc = civ_of_player(my_id());
        SwToolsBorrow guard(mc);
        return o_CanTargetSW(sw_type, target);
    }
    return o_CanTargetSW(sw_type, target);
}

static void host_broadcast_assign(double now, int only_peer);

// BUG-1581: vanilla Civ diplomacy gift (FUN_00CFF010 -> SpendMoney + ApplyRelationship(target, sender, 0x0526E4F2, scale);
// note 0x0526E4FB is "Took over our Spice derrick", not a diplomatic gift) synced to host/peers. Called from
// tribe_rivals.cpp's shared ApplyRelationship hook to sync recipient wealth across host and guests.
void on_rel_apply(uint32_t polA, uint32_t polB, uint32_t event_id, float /*value*/)
{
    if (!active())
        return;
    // Bridge native Civ comm-screen war/hostility actions into Rivals War so players declaring war
    // through Spore's diplomacy screen do not stay stuck in Neutral with blocked PvP damage.
    if (is_native_civ_war_event(event_id)) {
        // GD-36: Tier-3 global superweapons broadcast 0x05776D99 planet-wide; do not auto-declare War on Neutral
        // rivals during a global launch so non-War rivals stay exempt.
        if (g_in_global_sw_launch && event_id == 0x05776D99u)
            return;
        int pa = player_of_pol(polA);
        int pb = player_of_pol(polB);
        uint8_t me = my_id();
        if (pa >= 0 && pb >= 0 && pa < kMaxPlayers && pb < kMaxPlayers && pa != pb && pb == (int)me) {
            rivals::Relation cur = rivals::relation((uint8_t)pb, (uint8_t)pa);
            if (cur == rivals::Relation::Neutral) {
                std::string err = rivals::request_relation((uint8_t)pa, rivals::RelAction::DeclareWar);
                if (err.empty() && H && M)
                    H->log(M, SK_INFO,
                           "civ_rivals: native Civ diplomacy event 0x%08X promoted P%d -> P%d to Rivals War",
                           event_id, pb, pa);
            } else if (cur == rivals::Relation::Ally && C.feed && C.sess) {
                double now = now_s();
                if (now - g_last_attack_block_notice >= 4.0) {
                    g_last_attack_block_notice = now;
                    std::string nm = C.sess->name_of((uint8_t)pa);
                    char buf[220];
                    snprintf(buf, sizeof buf,
                             i18n::tr("Rivals: you are Allied with %s. Break the alliance (F9 -> Rivals) before attacking."),
                             nm.c_str());
                    C.feed(buf);
                }
            }
        }
        return;
    }
    if (!g_fix_civ_diplo_gift || event_id != kEventCivDiplomaticGift)
        return;
    double now = now_s();
    if (g_last_local_spend.amount <= 0.0f || !g_last_local_spend.civ || now - g_last_local_spend.at > 0.15)
        return;
    // Native FUN_00CFF010 (Give Gift / Pay Tribute) calls SpendMoney(sender), AddMoney(target), then
    // ApplyRelationship(target=polA, sender=polB, 0x0526E4F2, scale).
    int pa = player_of_pol(polA);
    int pb = player_of_pol(polB);
    uint8_t me = my_id();
    if (pb != (int)me || pa < 0 || pa >= kMaxPlayers || pa == (int)me)
        return;
    void* sender_civ = civ_by_pol(polB);
    if (!sender_civ || g_last_local_spend.civ != sender_civ)
        return;
    float amt = g_last_local_spend.amount;
    int target_pid = pa;
    g_last_local_spend = LocalSpend{};    // consume so it cannot double-credit
    g_pending_diplo_spend = LocalSpend{}; // player-to-player gift handled via kSkDiploGift (BUG-1612/1639)
    if (is_host()) {
        // BUG-1639: native FUN_00CFF010 already called AddMoney(target, amt, 1) on host; do NOT double-credit.
        g_st.diplo_gifts++;
        host_broadcast_assign(now, -1);
        if (H && M)
            H->log(M, SK_INFO,
                   "civ_rivals: synced vanilla diplomatic gift of %.0f Sporebucks from host to player %d (BUG-1639)",
                   amt, target_pid);
        if (C.sess) {
            char b[180];
            snprintf(b, sizeof b,
                     i18n::tr("%s gifted %.0f Sporebucks to %s"),
                     C.sess->name_of(0).c_str(), amt, C.sess->name_of((uint8_t)target_pid).c_str());
            notify_pair(0, (uint8_t)target_pid, b);
        }
    } else if (is_guest()) {
        net::Writer w;
        write_diplo_gift(w, {(uint8_t)target_pid, amt});
        if (rivals::send_faction_to(0, rivals::Stage::Civ, kSkDiploGift, w))
            g_st.gifts_sent++;
    }
}

// GD-36 / pass2 (#278 #9): Tier-3 global superweapons (2=ICBM, 5=Fanatical Uprising, 8=Global Merger) are
// allowed to launch in Civ Rivals; filter block_capture cities directly inside h_LaunchGlobalSW /
// h_LaunchGlobalMerger so protected capitals and non-War rival cities are neither bombed nor stranded with
// city+0x762=1, while g_in_global_sw_launch prevents 0x05776D99 from auto-declaring War on Neutral players.
static bool launch_filtered_global_tool_sw(void* caster_city, int sw_type, float radial_lift, bool send_diplo_hostility)
{
    if (!caster_city || !civ::a_FireTool || !civ::a_ToolMgrGet || !a_CivGetSwTool_riv)
        return false;
    void* civ = skg::readable(caster_city, civ::kCityCiv + 4) ? F<void*>(caster_city, civ::kCityCiv) : nullptr;
    if (!civ || !skg::readable((const uint8_t*)civ + kCivSwTools, 8))
        return false;
    void** tb = F<void**>(civ, kCivSwTools);
    void** te = F<void**>(civ, kCivSwTools + 4);
    if (!tb || !te || te <= tb || (size_t)sw_type >= (size_t)(te - tb) || !tb[sw_type])
        return false;
    void* mgr = skg::cdecl_call<void*>(civ::a_ToolMgrGet);
    void* tool = thiscall<void*>(a_CivGetSwTool_riv, civ, sw_type);
    if (!mgr || !tool)
        return false;
    uint32_t src_pol = civ::pol_of(caster_city);
    void* hall = skg::readable(caster_city, 0x324) ? F<void*>(caster_city, 0x320) : nullptr;
    void* owner_sp = hall ? (uint8_t*)hall + civ::kVSpatial : (uint8_t*)caster_city + kCitySpatialOff;
    int launched = 0;
    for (void* fc : civ::all_cities()) {
        if (!fc || fc == caster_city || civ::pol_of(fc) == src_pol)
            continue;
        if (block_capture(fc, src_pol))
            continue;
        net::Vec3 fp = civ::city_pos(fc);
        float len = std::sqrt(fp.x * fp.x + fp.y * fp.y + fp.z * fp.z);
        float inv = len > 1e-4f ? (1.0f / len) : 0.0f;
        float aim[3] = {fp.x + fp.x * inv * radial_lift, fp.y + fp.y * inv * radial_lift,
                        fp.z + fp.z * inv * radial_lift};
        thiscall<int>(civ::a_FireTool, mgr, tool, owner_sp, (const float*)aim, -1, 0, (void*)nullptr, 1);
        if (skg::readable((uint8_t*)fc + 0x762, 1))
            F<uint8_t>(fc, 0x762) = 1;
        launched++;
    }
    if (send_diplo_hostility && launched > 0 && a_RelApply && rel_mgr()) {
        void* rm = rel_mgr();
        for (void* oc : all_civs()) {
            if (!oc)
                continue;
            uint32_t op = civ::pol_of(oc);
            if (!op || op == 0xFFFFFFFFu || op == src_pol)
                continue;
            if (player_of_pol(op) >= 0) {
                int sp = player_of_pol(src_pol);
                int opi = player_of_pol(op);
                if (sp >= 0 && opi >= 0 && !rivals::at_war((uint8_t)sp, (uint8_t)opi))
                    continue;
            }
            thiscall<float>(a_RelApply, rm, op, src_pol, 0x05776D99u, 1.0f);
        }
    }
    return true;
}

static void SK_THISCALL h_LaunchGlobalSW(void* city)
{
    if (active()) {
        notify_global_sw_capital_exempt(city);
        callguard::Hold global_sw(g_in_global_sw_launch);
        if (is_host() && city) {
            uint32_t src_pol = civ::pol_of(city);
            bool any_blocked = false;
            for (void* fc : civ::all_cities()) {
                if (fc && fc != city && civ::pol_of(fc) != src_pol && block_capture(fc, src_pol)) {
                    any_blocked = true;
                    break;
                }
            }
            if (any_blocked && launch_filtered_global_tool_sw(city, 2, 10.0f, true))
                return;
        }
        o_LaunchGlobalSW(city);
        return;
    }
    o_LaunchGlobalSW(city);
}

static void SK_THISCALL h_LaunchFanaticalFrenzy(void* city)
{
    if (active()) {
        notify_global_sw_capital_exempt(city);
        callguard::Hold global_sw(g_in_global_sw_launch);
        o_LaunchFanaticalFrenzy(city);
        return;
    }
    o_LaunchFanaticalFrenzy(city);
}

// P1-34 / pass2 (#278 #12):
// - Hold g_in_global_sw_launch when kind == 1 (Gadget Bomb) so 0x05776D99 does not auto-declare War on Neutral rivals.
// - Scope g_sw_caster_pol around Host o_LaunchTargetedSW so h_CityIsPlayer compares against the launching nation
//   (fixes Guest Rivals SW 4/7/11 City Hall snapping onto Host non-capital cities).
static void SK_THISCALL h_LaunchTargetedSW(void* city, int kind, const float* target)
{
    if (active() && is_host() && city) {
        uint32_t prev_pol = g_sw_caster_pol;
        size_t mark = game::swap_open(game::swap_undo_u32, &g_sw_caster_pol, prev_pol, "civ.sw_caster_pol");
        g_sw_caster_pol = civ::pol_of(city);
        if (kind == 1) {
            callguard::Hold global_sw(g_in_global_sw_launch);
            o_LaunchTargetedSW(city, kind, target);
        } else {
            o_LaunchTargetedSW(city, kind, target);
        }
        g_sw_caster_pol = prev_pol;
        game::swap_close(mark);
        return;
    }
    if (active() && kind == 1) {
        callguard::Hold global_sw(g_in_global_sw_launch);
        o_LaunchTargetedSW(city, kind, target);
        return;
    }
    o_LaunchTargetedSW(city, kind, target);
}

// P0-15: Hook cCity::UpdateHolomessiah (EP1 0x00BEAD00, GOG16 0x00BEACE0, SPCity.cpp:16129-16212).
// During the 20 s Fanatical Uprising (SW 5) wave, vanilla iterates every city with pol != me, sets v->f762 = 1,
// spawns Swarm VFX 0xBBC37988, and calls ForceChange every tick. On protected rival capitals / non-War cities
// (where capture is blocked), pol != me stays true for all 20 s -> 1200 stacked Swarm VFX + f762=1 stranding.
// Skip blocked cities cleanly during the < 20 s wave; delegate >= 20 s finish (ClearCultureState + final pass,
// where h_CityCaptureFromTalk blocks protected cities) to vanilla.
static void SK_THISCALL h_UpdateHolomessiah(void* caster_city)
{
    if (!active() || !is_host() || !caster_city || !a_ClockElapsed_riv || !a_CityCaptureFromTalk) {
        o_UpdateHolomessiah(caster_city);
        return;
    }
    // cSPTimer::IsRunning (EP1 0x00FEB920: mov al, [ecx+0x18]; ret) on caster_city + 0x770
    if (!skg::readable((const uint8_t*)caster_city + 0x770, 0x20) || F<uint8_t>(caster_city, 0x788) == 0) {
        o_UpdateHolomessiah(caster_city);
        return;
    }
    uint64_t ticks = thiscall<uint64_t>(a_ClockElapsed_riv, (uint8_t*)caster_city + 0x770);
    float secs = (float)ticks * 0.001f;
    if (!std::isfinite(secs) || secs >= 20.0f) {
        o_UpdateHolomessiah(caster_city);
        return;
    }
    uint32_t me = civ::pol_of(caster_city);
    auto cities = civ::all_cities();
    bool any_blocked = false;
    for (void* v : cities) {
        if (v && civ::pol_of(v) != me && block_capture(v, me)) {
            any_blocked = true;
            break;
        }
    }
    if (!any_blocked) {
        o_UpdateHolomessiah(caster_city);
        return;
    }
    if (!skg::readable((const uint8_t*)caster_city + kCitySpatialOff, 4))
        return;
    const float* cpos = vcall<const float*>((uint8_t*)caster_city + kCitySpatialOff, 0x2C / 4);
    if (!cpos || !skg::readable(cpos, 12))
        return;
    float cx = cpos[0], cy = cpos[1], cz = cpos[2];
    float min_alt = game::ground_radius({cx, cy, cz});
    if (!std::isfinite(min_alt) || min_alt <= 1.0f)
        min_alt = std::sqrt(cx * cx + cy * cy + cz * cz + 1e-8f);
    void* caster_civ = skg::readable((const uint8_t*)caster_city + 0x590, 4) ? F<void*>(caster_city, 0x590) : nullptr;
    float rgb[3] = {1.0f, 1.0f, 1.0f};
    bool has_rgb = caster_civ && skg::readable((const uint8_t*)caster_civ + 0xC4, 12);
    if (has_rgb) {
        rgb[0] = F<float>(caster_civ, 0xC4);
        rgb[1] = F<float>(caster_civ, 0xC8);
        rgb[2] = F<float>(caster_civ, 0xCC);
    }
    for (void* v : cities) {
        if (!v || !skg::readable((const uint8_t*)v + kCitySpatialOff, 4))
            continue;
        bool same_owner = (civ::pol_of(v) == me);
        bool blocked = !same_owner && block_capture(v, me);
        if (same_owner || blocked)
            continue;
        const float* vpos = vcall<const float*>((uint8_t*)v + kCitySpatialOff, 0x2C / 4);
        if (!vpos || !skg::readable(vpos, 12))
            continue;
        float dot = civ_rivals_logic::holomessiah_wave_dot(cx, cy, cz, min_alt, secs, vpos[0], vpos[1], vpos[2]);
        if (!civ_rivals_logic::holomessiah_should_affect_city(same_owner, blocked, dot))
            continue;
        if (skg::readable((const uint8_t*)v + 0x762, 1))
            F<uint8_t>(v, 0x762) = 1;
        uint8_t xf[0x44] = {};
        *(uint16_t*)xf = 7; // pos | scale | rot
        *(uint16_t*)(xf + 2) = 2;
        float* f = (float*)(xf + 4);
        f[0] = vpos[0];
        f[1] = vpos[1];
        f[2] = vpos[2];
        f[3] = 1.0f;
        const float* vq = vcall<const float*>((uint8_t*)v + kCitySpatialOff, 0x30 / 4);
        if (vq && skg::readable(vq, 16)) {
            // Verified against Spore Matrix3FromQuaternion (EP1 0x0059C190): row-vector RenderWare convention.
            float x = vq[0], y = vq[1], z = vq[2], w = vq[3];
            f[4] = 1.0f - 2.0f * (y * y + z * z);
            f[5] = 2.0f * (x * y + z * w);
            f[6] = 2.0f * (x * z - y * w);
            f[7] = 2.0f * (x * y - z * w);
            f[8] = 1.0f - 2.0f * (x * x + z * z);
            f[9] = 2.0f * (y * z + x * w);
            f[10] = 2.0f * (x * z + y * w);
            f[11] = 2.0f * (y * z - x * w);
            f[12] = 1.0f - 2.0f * (x * x + y * y);
        } else {
            f[4] = 1.0f;
            f[8] = 1.0f;
            f[12] = 1.0f;
        }
        if (void* fx = game::create_world_effect(0xBBC37988u, xf)) {
            if (has_rgb && skg::readable(fx, 4)) {
                void** vt = *(void***)fx;
                if (vt && skg::readable(vt, 0x48))
                    vcall<void>(fx, 0x44 / 4, 5, rgb, 3);
            }
            game::release_world_effect(fx);
        }
        thiscall<void>(a_CityCaptureFromTalk, v, me, 1, 0, 0);
    }
}

static void SK_THISCALL h_LaunchGlobalMerger(void* city)
{
    if (active()) {
        notify_global_sw_capital_exempt(city);
        callguard::Hold global_sw(g_in_global_sw_launch);
        if (is_host() && city) {
            uint32_t src_pol = civ::pol_of(city);
            bool any_blocked = false;
            for (void* fc : civ::all_cities()) {
                if (fc && fc != city && civ::pol_of(fc) != src_pol && block_capture(fc, src_pol)) {
                    any_blocked = true;
                    break;
                }
            }
            if (any_blocked && launch_filtered_global_tool_sw(city, 8, 60.0f, false))
                return;
        }
        o_LaunchGlobalMerger(city);
        return;
    }
    o_LaunchGlobalMerger(city);
}

static void SK_THISCALL h_CityChangeOwner(void* city, uint32_t new_pol, bool a3, bool change_spec)
{
    // BUG-1676: cCity::ChangeOwner (0x00BE8BEA) auto-converts city specialty to the new owner's specialty whenever
    // city+0x33C (mbIsPlayerCity) == 0, which is true for Guests on Host! Preserve pre-capture specialty when
    // change_spec==false so the Keep/Convert specialty dialog works identically for Guests.
    uint32_t old_pol = (active() && is_host() && city) ? civ::pol_of(city) : 0u;
    // GD-36 / pass2 (#278 #9): protect player capitals, reserved offline capitals, and non-War rival cities
    // against any direct ChangeOwner call and clear city+0x762 (global SW in-flight capture flag).
    if (active() && is_host() && city && old_pol && old_pol != new_pol && block_capture(city, new_pol)) {
        if (skg::readable((uint8_t*)city + 0x762, 1))
            F<uint8_t>(city, 0x762) = 0;
        return;
    }
    int prev_spec = -1;
    bool preserve = false;
    if (active() && is_host() && city && !change_spec && player_of_pol(new_pol) >= 1 &&
        skg::readable(city, civ::kCitySpecialty + 4)) {
        prev_spec = F<int>(city, civ::kCitySpecialty);
        preserve = valid_native_specialty(prev_spec);
    }
    if (city)
        pause_guard::before_city_owner_change(city); // BUG-2034: close live Planner/Comm before owner transfer
    o_CityChangeOwner(city, new_pol, a3, change_spec);
    if (city && skg::readable((uint8_t*)city + 0x762, 1))
        F<uint8_t>(city, 0x762) = 0;
    if (preserve && skg::readable(city, civ::kCitySpecialty + 4)) {
        int after = F<int>(city, civ::kCitySpecialty);
        if (after != prev_spec) {
            if (a_CitySetSpecialty)
                thiscall<void>(a_CitySetSpecialty, city, prev_spec, 0);
            else
                F<int>(city, civ::kCitySpecialty) = prev_spec;
            if (H && M)
                H->log(M, SK_INFO,
                       "civ_rivals: preserved city %p specialty %d across ChangeOwner for guest pol=0x%08X (BUG-1676)",
                       city, prev_spec, (unsigned)new_pol);
        }
    }
    // BUG-1781 (CIV-04): refresh superweapon unlocks AFTER ChangeOwner updates pol_of(city) & mCities,
    // and dispatch any deferred Civ Rivals Keep/Convert specialty prompt now that ownership has flipped.
    if (active() && is_host() && city && civ::pol_of(city) == new_pol) {
        if (a_CivRefreshUnlocks) {
            if (player_of_pol(new_pol) >= 0) {
                if (void* nc = civ_by_pol(new_pol))
                    thiscall<void>(a_CivRefreshUnlocks, nc);
            }
            if (old_pol && old_pol != new_pol && player_of_pol(old_pol) >= 0) {
                if (void* oc = civ_by_pol(old_pol))
                    thiscall<void>(a_CivRefreshUnlocks, oc);
            }
        }
        civ::on_rivals_city_owner_changed(city, new_pol);
    }
}

static void SK_THISCALL h_CivRefreshUnlocks(void* civ)
{
    // BUG-1688 / pass2 (#303 #4): Civilization_RefreshUnlocks (0x00BF2510) reads cPlayer +0x10FC/+0x1100/+0x1104
    // (Host's cards). On Host use history::player_card(pid, ...); on Guest use history::guest_card(...) (since
    // history::player_card returns 0 on Guests) and swap even blank/0 cards when history::guest_owns() is true.
    if (active() && civ && o_CivRefreshUnlocks) {
        int pid = player_of_pol(civ::pol_of(civ));
        bool on_host = is_host() && pid >= 1 && pid < kMaxPlayers;
        bool on_guest = is_guest() && pid >= 1 && pid == (int)my_id();
        if (on_host || on_guest) {
            if (void* pl = cplayer_ptr()) {
                uint32_t c0 = on_guest ? history::guest_card(history::kCell)
                                       : history::player_card((uint8_t)pid, history::kCell);
                uint32_t c1 = on_guest ? history::guest_card(history::kCreature)
                                       : history::player_card((uint8_t)pid, history::kCreature);
                uint32_t c2 = on_guest ? history::guest_card(history::kTribe)
                                       : history::player_card((uint8_t)pid, history::kTribe);
                bool owns_cards = on_guest && history::guest_owns();
                uint32_t o0 = F<uint32_t>(pl, 0x10FC);
                uint32_t o1 = F<uint32_t>(pl, 0x1100);
                uint32_t o2 = F<uint32_t>(pl, 0x1104);
                size_t m0 = 0, m1 = 0, m2 = 0;
                bool s0 = false, s1 = false, s2 = false;
                if (should_swap_guest_card(owns_cards, c0, o0)) {
                    m0 = game::swap_open(game::swap_undo_u32, (uint8_t*)pl + 0x10FC, o0, "civ.sw_card_cell");
                    s0 = true;
                    F<uint32_t>(pl, 0x10FC) = c0;
                }
                if (should_swap_guest_card(owns_cards, c1, o1)) {
                    m1 = game::swap_open(game::swap_undo_u32, (uint8_t*)pl + 0x1100, o1, "civ.sw_card_crea");
                    s1 = true;
                    F<uint32_t>(pl, 0x1100) = c1;
                }
                if (should_swap_guest_card(owns_cards, c2, o2)) {
                    m2 = game::swap_open(game::swap_undo_u32, (uint8_t*)pl + 0x1104, o2, "civ.sw_card_tribe");
                    s2 = true;
                    F<uint32_t>(pl, 0x1104) = c2;
                }
                o_CivRefreshUnlocks(civ);
                if (s2) {
                    F<uint32_t>(pl, 0x1104) = o2;
                    game::swap_close(m2);
                }
                if (s1) {
                    F<uint32_t>(pl, 0x1100) = o1;
                    game::swap_close(m1);
                }
                if (s0) {
                    F<uint32_t>(pl, 0x10FC) = o0;
                    game::swap_close(m0);
                }
                return;
            }
        }
    }
    if (o_CivRefreshUnlocks)
        o_CivRefreshUnlocks(civ);
}

// Pass 2 (#303 #4): Hook GetSuperweaponKind (EP1 0x00E053A0, __cdecl int(uint32_t btn_id)) on Civ Rivals Guests
// so Tiers 0/1/2 read Guest's own consequence cards via history::guest_card(...) instead of Host's cPlayer+0x10FC..+0x1104.
static int SK_CDECL h_GetSuperweaponKind(uint32_t btn_id)
{
    if (active() && is_guest() && o_GetSuperweaponKind) {
        uint8_t me = my_id();
        if (me >= 1 && me < kMaxPlayers) {
            if (void* pl = cplayer_ptr()) {
                uint32_t c0 = history::guest_card(history::kCell);
                uint32_t c1 = history::guest_card(history::kCreature);
                uint32_t c2 = history::guest_card(history::kTribe);
                bool owns_cards = history::guest_owns();
                uint32_t o0 = F<uint32_t>(pl, 0x10FC);
                uint32_t o1 = F<uint32_t>(pl, 0x1100);
                uint32_t o2 = F<uint32_t>(pl, 0x1104);
                size_t m0 = 0, m1 = 0, m2 = 0;
                bool s0 = false, s1 = false, s2 = false;
                if (should_swap_guest_card(owns_cards, c0, o0)) {
                    m0 = game::swap_open(game::swap_undo_u32, (uint8_t*)pl + 0x10FC, o0, "civ.sw_kind_cell");
                    s0 = true;
                    F<uint32_t>(pl, 0x10FC) = c0;
                }
                if (should_swap_guest_card(owns_cards, c1, o1)) {
                    m1 = game::swap_open(game::swap_undo_u32, (uint8_t*)pl + 0x1100, o1, "civ.sw_kind_crea");
                    s1 = true;
                    F<uint32_t>(pl, 0x1100) = c1;
                }
                if (should_swap_guest_card(owns_cards, c2, o2)) {
                    m2 = game::swap_open(game::swap_undo_u32, (uint8_t*)pl + 0x1104, o2, "civ.sw_kind_tribe");
                    s2 = true;
                    F<uint32_t>(pl, 0x1104) = c2;
                }
                int r = o_GetSuperweaponKind(btn_id);
                if (s2) {
                    F<uint32_t>(pl, 0x1104) = o2;
                    game::swap_close(m2);
                }
                if (s1) {
                    F<uint32_t>(pl, 0x1100) = o1;
                    game::swap_close(m1);
                }
                if (s0) {
                    F<uint32_t>(pl, 0x10FC) = o0;
                    game::swap_close(m0);
                }
                return r;
            }
        }
    }
    return o_GetSuperweaponKind ? o_GetSuperweaponKind(btn_id) : -1;
}

// Pass 2 (#303 #3): Hook AssignCommRelPanel (EP1 0x00E064D0, ret 8) and AssignFreeCommRelPanel
// (EP1 0x00E06610, ret 4) to prevent OOB writes over mpProgressBarC0 (+0xC0) / mpFieldC4 (+0xC4) when all
// 4 comm relation panel slots are active, and exclude Guest's own civ from InitCommRelPanels / panel slots.
static void SK_THISCALL h_AssignCommRelPanel(void* global_ui, int slot_idx, void* p_civ)
{
    bool guest_riv = active() && is_guest();
    bool is_mine = guest_riv && p_civ && p_civ == my_civ();
    if (!comm_rel_panel_slot_allowed(slot_idx, guest_riv, is_mine))
        return;
    o_AssignCommRelPanel(global_ui, slot_idx, p_civ);
}

static void SK_THISCALL h_AssignFreeCommRelPanel(void* global_ui, void* p_civ)
{
    if (active() && is_guest() && p_civ && p_civ == my_civ())
        return;
    if (global_ui && skg::readable(global_ui, 0xC0)) {
        bool slots[4] = {
            F<uint8_t>(global_ui, 0x90) != 0,
            F<uint8_t>(global_ui, 0x9C) != 0,
            F<uint8_t>(global_ui, 0xA8) != 0,
            F<uint8_t>(global_ui, 0xB4) != 0,
        };
        if (!comm_rel_panel_has_free_slot(slots))
            return;
    }
    o_AssignFreeCommRelPanel(global_ui, p_civ);
}

static float apply_diplo_dervish_floor(void* rm, uint32_t polA, uint32_t polB, float r)
{
    if (g_bypass_diplo_dervish_floor || g_diplo_dervish_until.empty())
        return r;
    auto ddit = g_diplo_dervish_until.find({polA, polB});
    if (ddit == g_diplo_dervish_until.end())
        ddit = g_diplo_dervish_until.find({polB, polA});
    if (ddit == g_diplo_dervish_until.end())
        return r;
    float rm_floor = (rm && skg::readable(rm, 0x1C)) ? F<float>(rm, 0x18) : kNpcAllyThreshold;
    bool expired = false;
    float out = effective_diplo_dervish_score(g_bypass_diplo_dervish_floor, true, now_s(), ddit->second, r, rm_floor,
                                              kNpcAllyThreshold, &expired);
    if (expired)
        g_diplo_dervish_until.erase(ddit);
    return out;
}

// Pass 2 (#278 #10 + Guardrail #4): Hook cRelationshipManager::CalculateRelationshipAbsolute (EP1 0x00D05A60, ret 0xC).
// Strictly obeys Guardrail #4: spoof mIsPlayerOwned (+0x89) = 1 ONLY when exactly ONE side is a Guest/reserved
// nation and the other is an NPC, NEVER on both sides of a PvP pair, with a CALL_GUARD re-entrancy guard.
// Also prevents Host's +0x4B8 DiploDervish from leaking to Guests and enforces Guest's 90 s DiploDervish floor
// on both inner redirected calls and outer returns.
static float SK_THISCALL h_RelCalcAbs(void* rm, uint32_t polA, uint32_t polB, int flag)
{
    float tribe_out = 0.0f;
    if (tribe_rivals::try_rel_calc_abs((uintptr_t)o_RelCalcAbs, rm, polA, polB, flag, tribe_out))
        return tribe_out;
    if (!active() || !is_host() || !polA || !polB || polA == polB || polA == 0xFFFFFFFFu || polB == 0xFFFFFFFFu)
        return o_RelCalcAbs(rm, polA, polB, flag);
    if (g_in_rel_calc_abs) {
        float r = o_RelCalcAbs(rm, polA, polB, flag);
        return apply_diplo_dervish_floor(rm, polA, polB, r);
    }

    int pa = player_of_pol(polA);
    int pb = player_of_pol(polB);
    bool a_res = (pa < 0) && g_fix_civ_rejoin_nation && g_saved_nations.is_reserved_pol(polA);
    bool b_res = (pb < 0) && g_fix_civ_rejoin_nation && g_saved_nations.is_reserved_pol(polB);
    bool a_guest_or_res = (pa >= 1 && pa < kMaxPlayers) || a_res;
    bool b_guest_or_res = (pb >= 1 && pb < kMaxPlayers) || b_res;
    bool a_any_player = (pa >= 0) || a_res;
    bool b_any_player = (pb >= 0) || b_res;

    int spoof_side = rel_calc_abs_spoof_side(a_guest_or_res, a_any_player, b_guest_or_res, b_any_player);
    if (spoof_side == 0)
        return o_RelCalcAbs(rm, polA, polB, flag);

    uint32_t guest_pol = (spoof_side == 1) ? polA : polB;
    uint32_t npc_pol = (spoof_side == 1) ? polB : polA;
    void* guest_civ = civ_by_pol(guest_pol);
    void* npc_civ = civ_by_pol(npc_pol);

    callguard::Hold reentry(g_in_rel_calc_abs);
    uint8_t prev_is_player = 0;
    size_t m_player = 0;
    bool sw_player = false;
    if (guest_civ && skg::readable(guest_civ, kCivIsPlayer + 1) && F<uint8_t>(guest_civ, kCivIsPlayer) == 0) {
        prev_is_player = 0;
        m_player = game::swap_open(game::swap_undo_u8, (uint8_t*)guest_civ + kCivIsPlayer, 0, "civ.rel_abs_guest");
        sw_player = true;
        F<uint8_t>(guest_civ, kCivIsPlayer) = 1;
    }
    int prev_npc_4b8 = 0;
    size_t m_4b8 = 0;
    bool sw_4b8 = false;
    if (npc_civ && skg::readable(npc_civ, 0x4BC) && F<int>(npc_civ, 0x4B8) > 0) {
        prev_npc_4b8 = F<int>(npc_civ, 0x4B8);
        m_4b8 = game::swap_open(game::swap_undo_u32, (uint8_t*)npc_civ + 0x4B8, (uint32_t)prev_npc_4b8,
                                "civ.rel_abs_4b8");
        sw_4b8 = true;
        F<int>(npc_civ, 0x4B8) = 0;
    }

    float r = o_RelCalcAbs(rm, polA, polB, flag);

    if (sw_4b8) {
        F<int>(npc_civ, 0x4B8) = prev_npc_4b8;
        game::swap_close(m_4b8);
    }
    if (sw_player) {
        F<uint8_t>(guest_civ, kCivIsPlayer) = prev_is_player;
        game::swap_close(m_player);
    }

    return apply_diplo_dervish_floor(rm, npc_pol, guest_pol, r);
}

// Pass 2 (#302 #26): Hook EstablishTradeRouteOrder_Tick (EP1 0x00DCA090, __cdecl bool) on Host in Civ Rivals
// so Guest cities return true from h_CityIsPlayer and trigger h_CivRequestTrade -> kSkTradePrompt.
// Also cancel trade-route orders targeting a War rival city up front (cVehicle::GetTarget -> Cast 0xEE9B2232)
// so vehicles do not stall infinitely in state 1 when h_CivRequestTrade blocks War trade requests.
static bool SK_CDECL h_EstablishTradeRouteOrder(void* veh, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4,
                                                void* mem, uint32_t a6, uint32_t a7)
{
    if (active() && is_host()) {
        if (veh && civ::a_VehGetTarget) {
            void** tgt_slot = thiscall<void**>(civ::a_VehGetTarget, veh);
            void* tgt = (tgt_slot && skg::readable(tgt_slot, sizeof(void*))) ? *tgt_slot : nullptr;
            if (tgt && skg::readable(tgt, 4) && skg::readable(*(void**)tgt, 0x10)) {
                void* city = vcall<void*>(tgt, 0xC / 4, 0xEE9B2232u);
                if (city) {
                    int sp_pid = player_of_pol(civ::pol_of(veh));
                    int tc_pid = player_of_pol(civ::pol_of(city));
                    if (sp_pid >= 0 && tc_pid >= 0 && sp_pid != tc_pid &&
                        war_blocks_trade_route(sp_pid, tc_pid, rivals::at_war((uint8_t)sp_pid, (uint8_t)tc_pid))) {
                        if (civ::a_ClearOrders)
                            thiscall<void>(civ::a_ClearOrders, veh);
                        return false;
                    }
                }
            }
        }
        callguard::Hold tr(g_in_trade_route_tick);
        return o_EstablishTradeRouteOrder(veh, a1, a2, a3, a4, mem, a6, a7);
    }
    return o_EstablishTradeRouteOrder(veh, a1, a2, a3, a4, mem, a6, a7);
}

static float call_rel_calc_guest_parity(RelCalcFn_t orig, void* rm, void* civA, void* civB)
{
    if (active() && is_host() && civB && is_guest_nation(civB) && skg::readable(civB, kCivIsPlayer + 1)) {
        uint8_t prev = F<uint8_t>(civB, kCivIsPlayer);
        if (prev == 0) {
            size_t mark = game::swap_open(game::swap_undo_u8, (uint8_t*)civB + kCivIsPlayer, prev, "civ.rel_guest");
            F<uint8_t>(civB, kCivIsPlayer) = 1;
            float r = orig(rm, civA, civB);
            F<uint8_t>(civB, kCivIsPlayer) = prev;
            game::swap_close(mark);
            return r;
        }
    }
    return orig(rm, civA, civB);
}

static float SK_THISCALL h_RelAllyWar(void* rm, void* civA, void* civB)
{
    // BUG-1640: FUN_00D01040 adds -10.0 whenever Host is Allied with civA and at War with civB and both have +0x89==0.
    if (active() && is_host() && ((civA && is_guest_nation(civA)) || (civB && is_guest_nation(civB))))
        return 0.0f;
    return o_RelAllyWar(rm, civA, civB);
}

static float SK_THISCALL h_RelSizeNpc(void* rm, void* civA, void* civB)
{
    // BUG-1676: FUN_00D009B0 subtracts -3.0 when both civA and civB have +0x89==0 and skips Easy/Hard scaling for Guests.
    if (active() && is_host() && civA && civB) {
        bool a_pl = player_of_pol(civ::pol_of(civA)) >= 0;
        bool b_pl = player_of_pol(civ::pol_of(civB)) >= 0;
        if (a_pl && b_pl)
            return 0.0f;
    }
    return call_rel_calc_guest_parity(o_RelSizeNpc, rm, civA, civB);
}

static float SK_THISCALL h_RelSpecCompat(void* rm, void* civA, void* civB)
{
    return call_rel_calc_guest_parity(o_RelSpecCompat, rm, civA, civB);
}

static float SK_THISCALL h_RelNemesis(void* rm, void* civA, void* civB)
{
    return call_rel_calc_guest_parity(o_RelNemesis, rm, civA, civB);
}

static float SK_THISCALL h_RelBorder(void* rm, void* civA, void* civB)
{
    return call_rel_calc_guest_parity(o_RelBorder, rm, civA, civB);
}

// P2-05: Read Host's current difficulty level (0=Easy, 1=Normal, 2=Hard) from cPlayer+0x1248.
static int host_difficulty_level()
{
    void* pl = cplayer_ptr();
    if (!pl || !skg::readable(pl, 0x124C))
        return 1;
    return a_PlayerDiff ? thiscall<int>(a_PlayerDiff, pl) : F<int>(pl, 0x1248);
}

// P1-33 / P2-05 / Pass 3 PRB-03: SEH-safe scoped spoof of Guest and offline-reserved nations' +0x89 (mIsPlayerOwned) = 1,
// plus optional city+0x33C (kCityIsPlayer) = 1 on Easy for the city-count attack shield in PickAttackTarget.
// Stored in one unified vector so swap_close unwinds in strict reverse LIFO order.
struct GuestParitySpoof {
    struct Entry {
        uint8_t* ptr = nullptr;
        size_t mark = 0;
    };
    std::vector<Entry> entries;

    GuestParitySpoof(void* self_civ, const char* civ_tag, bool spoof_easy_cities)
    {
        auto spoof_civ = [&](void* gc) {
            if (!gc || gc == self_civ || !skg::readable(gc, kCivIsPlayer + 1))
                return;
            if (F<uint8_t>(gc, kCivIsPlayer) == 0) {
                uint8_t* p = (uint8_t*)gc + kCivIsPlayer;
                size_t m = game::swap_open(game::swap_undo_u8, p, 0, civ_tag);
                *p = 1;
                entries.push_back({p, m});
            }
            if (spoof_easy_cities) {
                for (void* c : civ::vec_of((uint8_t*)gc + civ::kCivCities)) {
                    if (!c || !skg::readable(c, kCityIsPlayer + 1) || F<uint8_t>(c, kCityIsPlayer) != 0)
                        continue;
                    uint8_t* cp = (uint8_t*)c + kCityIsPlayer;
                    size_t cm = game::swap_open(game::swap_undo_u8, cp, 0, "civ.ai_att_city");
                    *cp = 1;
                    entries.push_back({cp, cm});
                }
            }
        };
        for (int i = 1; i < kMaxPlayers; i++) {
            if (g_nations[i].assigned && g_nations[i].pol_id)
                spoof_civ(civ_by_pol(g_nations[i].pol_id));
        }
        if (g_fix_civ_rejoin_nation) {
            for (const auto& [k, sv] : g_saved_nations.by_key) {
                (void)k;
                if (sv.pol_id)
                    spoof_civ(civ_by_pol(sv.pol_id));
            }
        }
    }

    ~GuestParitySpoof()
    {
        for (int i = (int)entries.size() - 1; i >= 0; i--) {
            if (entries[i].ptr && skg::readable(entries[i].ptr, 1))
                *entries[i].ptr = 0;
            game::swap_close(entries[i].mark);
        }
    }
};

// P1-33: Economic NPC AI BuyCities (EP1 0x00BF12B0) skips only civ+0x89==1 (Host), silently auto-buying
// Guest/reserved nations' non-capital cities. Spoof Guest + reserved nations' +0x89=1 across BuyCities.
static void SK_THISCALL h_CivBuyCities(void* civ)
{
    if (active() && is_host() && civ) {
        if (is_guest_nation(civ) || is_reserved_nation(civ))
            return;
        GuestParitySpoof spoof(civ, "civ.ai_buy_guest", false);
        o_CivBuyCities(civ);
        return;
    }
    o_CivBuyCities(civ);
}

// P2-05: Hook cRelationshipManager::RecordFoughtEnemyEvent (EP1 0x00D062B0, returns float in ST(0)) so
// Guest kills trigger the same common-enemy diplomacy bonuses as Host kills.
static float SK_THISCALL h_RecordFoughtEnemy(void* rm, uint32_t id, uint32_t enemy_id, uint32_t event_id, float value)
{
    if (active() && is_host() && std::isfinite(value) && value > 0.0f && player_of_pol(enemy_id) >= 1) {
        uint32_t prev = g_fought_enemy_pol;
        size_t mark = game::swap_open(game::swap_undo_u32, &g_fought_enemy_pol, prev, "civ.fought_enemy");
        g_fought_enemy_pol = enemy_id;
        float r = o_RecordFoughtEnemy(rm, id, enemy_id, event_id, value);
        g_fought_enemy_pol = prev;
        game::swap_close(mark);
        return r;
    }
    return o_RecordFoughtEnemy(rm, id, enemy_id, event_id, value);
}

static void SK_THISCALL h_PickAttackTarget(void* civ, int purpose)
{
    // BUG-1676 / P2-05: FUN_00BFA7A0 checks city+0x33C (IsPlayerOwned Easy city-count shield at 0x00BFAA4E)
    // and multiplies target score by 16x on Easy when target+0x89==0 (0x00BFACFA).
    // Spoof Guest + offline-reserved nations' +0x89=1 (and city+0x33C=1 on Easy) while an NPC scores targets.
    if (active() && is_host() && civ) {
        if (is_guest_nation(civ) || is_reserved_nation(civ))
            return;
        GuestParitySpoof spoof(civ, "civ.ai_att_guest", host_difficulty_level() <= 0);
        o_PickAttackTarget(civ, purpose);
        return;
    }
    o_PickAttackTarget(civ, purpose);
}

static void SK_THISCALL h_PickNemesis(void* civ)
{
    // BUG-1676 / P2-05: FUN_00BF8580 skips +0x89!=0 when picking an NPC's +0x46C nemesis.
    // Spoof both active Guests and offline-reserved nations to +0x89=1.
    if (active() && is_host() && civ) {
        if (is_guest_nation(civ) || is_reserved_nation(civ))
            return;
        GuestParitySpoof spoof(civ, "civ.ai_nem_guest", false);
        o_PickNemesis(civ);
        return;
    }
    o_PickNemesis(civ);
}

// Pass 2 (#320 #7): Hook StealEnemySpiceGeyser (EP1 0x00BF9FB0, plain ret) on Host in Civ Rivals so Guest and
// reserved nations get full Easy-mode protection (0x00BFA18D / 0x00BFA3BA) and tribal-AI parity (0x00BFA1DA).
static void SK_THISCALL h_StealEnemySpiceGeyser(void* civ)
{
    if (active() && is_host() && civ) {
        if (is_guest_nation(civ) || is_reserved_nation(civ))
            return;
        GuestParitySpoof spoof(civ, "civ.ai_geyser_guest", false);
        o_StealEnemySpiceGeyser(civ);
        return;
    }
    o_StealEnemySpiceGeyser(civ);
}

void note_guest_city_owner(void* city, uint32_t new_pol)
{
    if (!active() || !is_guest() || !city)
        return;
    uint32_t mp = guest_my_pol();
    if (mp && new_pol == mp)
        g_my_city_ptrs.insert(city);
    else
        g_my_city_ptrs.erase(city);
}

bool host_npc_surrender_allowed(void* speaker_civ, void* actor_civ, uint8_t from)
{
    if (!speaker_civ || !actor_civ || speaker_civ == actor_civ || !civ::nm())
        return false;
    uint32_t sp_pol = civ::pol_of(speaker_civ);
    if (!sp_pol || (active() && player_of_pol(sp_pol) >= 0))
        return false;
    bool has_pending = false;
    double now = now_s();
    if (auto it = g_pending_npc_offers.find(sp_pol);
        it != g_pending_npc_offers.end() && it->second.action_id == 0x3EF09234u && it->second.target_pid == from &&
        now <= it->second.expires_at) {
        has_pending = true;
    }
    int actor_cities = (int)civ::vec_of((uint8_t*)actor_civ + civ::kCivCities).size();
    auto npc_city_vec = civ::vec_of((uint8_t*)speaker_civ + civ::kCivCities);
    int npc_cities = (int)npc_city_vec.size();
    int total_cities = (int)civ::all_cities().size();
    uint32_t actor_pol = civ::pol_of(actor_civ);
    float rel = actor_pol ? rel_get(sp_pol, actor_pol) : 0.0f;
    bool under_siege = false;
    for (void* c : npc_city_vec) {
        if (c && skg::readable(c, 0x758) &&
            ((F<float>(c, civ::kCityCapture) > 1.0f && F<uint32_t>(c, civ::kCityCapture + 4) == actor_pol) ||
             (F<float>(c, 0x750) > 1.0f && F<uint32_t>(c, 0x754) == actor_pol))) {
            under_siege = true;
            break;
        }
    }
    return npc_surrender_eligible(actor_cities, npc_cities, total_cities, has_pending, rel, under_siege);
}

static void rel_apply_event(uint32_t polA, uint32_t polB, uint32_t event_id, float scale)
{
    if (!a_RelMgrGet || !a_RelApply || !polA || !polB || polA == polB)
        return;
    void* rm = skg::cdecl_call<void*>(a_RelMgrGet);
    if (!rm)
        return;
    // BUG-1722: ApplyRelationship returns float in ST(0); calling as void leaked an x87 slot on every call.
    (void)thiscall<float>(a_RelApply, rm, polA, polB, event_id, scale);
}

static bool is_civ_editor_or_load_mode(uint32_t m)
{
    return m == modes::kEditor || m == modes::kEdit || m == modes::kLoad;
}

static bool host_civ_rivals_away()
{
    // BUG-1701: keep Host-in-Editor queuing alive across kLoad transitions between Civ and Editors.
    return should_queue_host_away(g_fix_rivals_civ, g_in_civ_session, is_host(), sess_connected(),
                                  rivals::stage_is_rivals(rivals::Stage::Civ),
                                  is_civ_editor_or_load_mode(game::mode_id()));
}

static void host_apply_comm_action(uint8_t from, const CommActionMsg& m)
{
    if (!active() || !is_host() || from == 0 || from >= kMaxPlayers)
        return;
    void* actor_civ = civ_of_player(from);
    if (!actor_civ)
        return;
    uint32_t actor_pol = civ::pol_of(actor_civ);
    void* speaker_civ = m.speaker_pol ? civ_by_pol(m.speaker_pol) : nullptr;
    void* target_civ = m.target_pol ? civ_by_pol(m.target_pol) : nullptr;
    int speaker_pid = m.speaker_pol ? player_of_pol(m.speaker_pol) : -1;
    uint32_t act = m.action_id;

    // 1. Hire Nation to Attack (-0x6EC79294)
    if (act == 0x91386D6Cu) {
        // BUG-1722 / BUG-1723: reject player civs as hired speakers, compute authoritative cost,
        // and pass a live non-capital cCity* (NOT cCivilization*) to Civ_SetHiredAttackTarget.
        if (!speaker_civ || !target_civ || speaker_pid >= 0 || speaker_civ == actor_civ || target_civ == actor_civ)
            return;
        auto target_cities = civ::vec_of((uint8_t*)target_civ + civ::kCivCities);
        void* target_city = nullptr;
        if (m.city_idx != 0xFF) {
            void* cand = civ::host_city(m.city_idx);
            if (cand && civ::pol_of(cand) == m.target_pol && !is_player_capital(cand))
                target_city = cand;
        }
        if (!target_city) {
            for (void* c : target_cities) {
                if (c && !is_player_capital(c)) {
                    target_city = c;
                    break;
                }
            }
        }
        if (!target_city)
            return;
        float cost = authoritative_hire_attack_cost(m.amount, (int)target_cities.size());
        if (!host_charge_player(from, cost))
            return;
        if (civ::o_AddMoney)
            civ::o_AddMoney(speaker_civ, cost, 0);
        if (a_CivSetHiredTarget)
            thiscall<void>(a_CivSetHiredTarget, speaker_civ, target_city);
        rel_apply_event(m.target_pol, m.speaker_pol, 0x0526E512u, 1.0f);
        host_broadcast_assign(now_s(), -1);
        if (H && M)
            H->log(M, SK_INFO, "civ_rivals: P%u hired pol=0x%08X to attack city %p (pol=0x%08X) for %.0f (BUG-1640/1722/1723)",
                   (unsigned)from, (unsigned)m.speaker_pol, target_city, (unsigned)m.target_pol, cost);
        return;
    }

    // 2. Accept NPC offers (-0x186886F9 +4000 cut trade, -0x60F00B35 +2000 ally & attack, -0x2AF5E593, 0x24E1525D)
    if (act == 0xE7977907u || act == 0x9F0FF4CBu || act == 0xD50A1A6Du || act == 0x24E1525Du) {
        if (!speaker_civ || speaker_pid >= 0)
            return; // NPC offers only
        // BUG-1723 / BUG-1780 (CIV-01): validate against live NPC state/relations + per-(actor, npc) 60s cooldown
        // (and accept immediately if g_pending_npc_offers has an explicit Host-tracked entry).
        double now = now_s();
        auto oit = g_pending_npc_offers.find(m.speaker_pol);
        bool has_pending = (oit != g_pending_npc_offers.end() && oit->second.target_pid == from &&
                            oit->second.action_id == act && now <= oit->second.expires_at);
        uint32_t offer_target = (has_pending && oit->second.target_pol) ? oit->second.target_pol : m.target_pol;
        void* offer_target_civ = offer_target ? civ_by_pol(offer_target) : nullptr;
        int speaker_cities = (int)civ::vec_of((uint8_t*)speaker_civ + civ::kCivCities).size();
        bool target_alive = offer_target != 0 && offer_target != m.speaker_pol && offer_target != actor_pol &&
                            offer_target_civ != nullptr &&
                            !civ::vec_of((uint8_t*)offer_target_civ + civ::kCivCities).empty();
        bool actor_has_trade = false;
        if (target_alive && (act == 0xE7977907u || act == 0xD50A1A6Du)) {
            for (void* c : civ::vec_of((uint8_t*)actor_civ + civ::kCivCities)) {
                if (!c)
                    continue;
                for (const auto& rt : civ::routes_of(c)) {
                    if (rt.partner && civ::pol_of(rt.partner) == offer_target) {
                        actor_has_trade = true;
                        break;
                    }
                }
                if (actor_has_trade)
                    break;
            }
        }
        float rel_sa = rel_get(m.speaker_pol, actor_pol);
        float rel_st = target_alive ? rel_get(m.speaker_pol, offer_target) : 0.0f;
        auto ckey = std::make_pair(from, m.speaker_pol);
        auto cit = g_npc_offer_cooldown.find(ckey);
        double last_at = (cit != g_npc_offer_cooldown.end()) ? cit->second : -100.0;
        if (!npc_comm_offer_allowed(act, has_pending, speaker_cities, civ_money(speaker_civ), rel_sa, rel_st,
                                    target_alive, actor_has_trade, now, last_at))
            return;
        if (has_pending)
            g_pending_npc_offers.erase(oit);
        g_npc_offer_cooldown[ckey] = now;
        if ((act == 0xE7977907u || act == 0xD50A1A6Du) && offer_target && a_CityRemoveTradeByPol) {
            // P1-37: Loop up to 32 times until City_RemoveTradeRouteByPol returns nullptr so every route to
            // offer_target is torn down even on builds where RemoveById erases only the first matching entry.
            for (void* c : civ::vec_of((uint8_t*)actor_civ + civ::kCivCities)) {
                if (!c)
                    continue;
                for (int g = 0; g < 32 && thiscall<void*>(a_CityRemoveTradeByPol, c, offer_target) != nullptr; ++g) {
                }
            }
        }
        if (act == 0xE7977907u) {
            host_spend_civ_money(speaker_civ, 4000.0f);
            host_credit_player(from, 4000.0f);
            if (offer_target)
                rel_apply_event(offer_target, actor_pol, 0x05ADB0AAu, 1.0f);
        } else if (act == 0x9F0FF4CBu) {
            host_spend_civ_money(speaker_civ, 2000.0f);
            host_credit_player(from, 2000.0f);
            rel_apply_event(m.speaker_pol, actor_pol, 0x0526E4F8u, 1.0f);
            if (offer_target)
                rel_apply_event(offer_target, actor_pol, 0x0526E512u, 1.0f);
        } else if (act == 0xD50A1A6Du) {
            rel_apply_event(m.speaker_pol, actor_pol, 0x0526E4F8u, 2.0f);
            if (offer_target)
                rel_apply_event(offer_target, actor_pol, 0x05ADB0AAu, 1.0f);
        } else if (act == 0x24E1525Du) {
            rel_apply_event(m.speaker_pol, actor_pol, 0x0526E4F8u, 5.0f);
            if (offer_target)
                rel_apply_event(offer_target, actor_pol, 0x0526E512u, 1.0f);
        }
        host_broadcast_assign(now, -1);
        g_npcrel_dirty = true;
        return;
    }

    // 3. Accept NPC Surrender (0x3EF09234)
    if (act == 0x3EF09234u) {
        // BUG-1723: verify NPC surrender eligibility/offer on Host before annexing.
        if (!speaker_civ || speaker_pid >= 0 || !a_CityCaptureFromTalk ||
            !host_npc_surrender_allowed(speaker_civ, actor_civ, from))
            return;
        g_pending_npc_offers.erase(m.speaker_pol);
        int cap_type = 0;
        auto acs = civ::vec_of((uint8_t*)actor_civ + civ::kCivCities);
        if (!acs.empty() && skg::readable(acs[0], civ::kCitySpecialty + 4))
            cap_type = F<int>(acs[0], civ::kCitySpecialty);
        auto scs = civ::vec_of((uint8_t*)speaker_civ + civ::kCivCities);
        {
            civ::CaptureForHold cap_hold(from); // BUG-1728: SEH-safe g_capture_for guard
            for (void* c : scs) {
                if (c && !block_capture(c, actor_pol))
                    thiscall<void>(a_CityCaptureFromTalk, c, actor_pol, cap_type, 1, 1);
            }
        }
        host_broadcast_assign(now_s(), -1);
        if (H && M)
            H->log(M, SK_INFO, "civ_rivals: P%u accepted surrender of NPC pol=0x%08X (%u cities, BUG-1640/1723)",
                   (unsigned)from, (unsigned)m.speaker_pol, (unsigned)scs.size());
        return;
    }

    // 4. Trade Route Accept / Decline / Dismiss (0xCADAC8A0, 0x1125D6A9, 0x6BA64250)
    if (act == 0xCADAC8A0u || act == 0x1125D6A9u) {
        if (!speaker_civ || !a_CivRespondTrade)
            return;
        void* raw_pending_city = skg::readable(speaker_civ, 0x43C) ? F<void*>(speaker_civ, 0x438) : nullptr;
        void* pending_city = (raw_pending_city && game::listed(raw_pending_city, civ::kCityNoun)) ? raw_pending_city : nullptr;
        void* tcity = (m.city_idx != 0xFF) ? civ::host_city(m.city_idx) : pending_city;
        double now = now_s();
        auto pit = g_pending_trade_prompts.find(m.speaker_pol);
        // Pass 3 TC-04: Validate ownership and clear sender_civ+0x434/+0x438 on early reject if this player's
        // tracked trade prompt is expired or its target city died/changed owner.
        if (!tcity || !game::listed(tcity, civ::kCityNoun) || civ::pol_of(tcity) != actor_pol) {
            if (pit != g_pending_trade_prompts.end() && pit->second.target_pid == from) {
                clear_sender_trade_state_if_matching(m.speaker_pol, pit->second.target_city.p);
                g_pending_trade_prompts.erase(pit);
            }
            return;
        }
        bool tracked_for_from = (pit != g_pending_trade_prompts.end() && pit->second.target_pid == from);
        bool prompt_ok = (tracked_for_from && !pit->second.responded && now <= pit->second.expires_at &&
                          (!pit->second.target_city.p || game::live(pit->second.target_city) == tcity)) ||
                         (pit == g_pending_trade_prompts.end() && pending_city == tcity);
        if (!prompt_ok) {
            if (tracked_for_from && !pit->second.responded) {
                clear_sender_trade_state_if_matching(m.speaker_pol, pit->second.target_city.p);
                g_pending_trade_prompts.erase(pit);
            }
            return;
        }
        bool has_veh = sender_has_proposing_trade_vehicle(m.speaker_pol, tcity);
        thiscall<void>(a_CivRespondTrade, speaker_civ, tcity, act == 0xCADAC8A0u ? 1 : 2);
        if (!has_veh) {
            // No live proposing vehicle will tick EstablishTradeRouteOrder_Tick to consume +0x434=1/2; reset now.
            clear_sender_trade_state_if_matching(m.speaker_pol, tcity);
            if (pit != g_pending_trade_prompts.end())
                g_pending_trade_prompts.erase(pit);
        } else if (pit != g_pending_trade_prompts.end()) {
            // Keep brief grace window so if the proposing vehicle dies before consuming +0x434, 1 Hz sweep clears it.
            pit->second.responded = true;
            pit->second.expires_at = std::min(pit->second.expires_at, now + 5.0);
        }
        if (H && M)
            H->log(M, SK_INFO, "civ_rivals: P%u %s trade route from pol=0x%08X (BUG-1640/1723)", (unsigned)from,
                   act == 0xCADAC8A0u ? "accepted" : "declined", (unsigned)m.speaker_pol);
        return;
    }
    if (act == 0x6BA64250u) {
        if (!speaker_civ || !a_CivDismissComm)
            return;
        // BUG-1723 / Pass 3 TC-04: Validate raw sender_civ+0x438 via game::listed(kCityNoun) before pol_of(),
        // and reset sender_civ+0x434/+0x438 cleanly for dismissed Guest trade prompts.
        void* raw_pending_city = skg::readable(speaker_civ, 0x43C) ? F<void*>(speaker_civ, 0x438) : nullptr;
        void* pending_city = (raw_pending_city && game::listed(raw_pending_city, civ::kCityNoun)) ? raw_pending_city : nullptr;
        auto pit = g_pending_trade_prompts.find(m.speaker_pol);
        bool tracked_for_from = (pit != g_pending_trade_prompts.end() && pit->second.target_pid == from);
        bool owns_comm = tracked_for_from || (pending_city && civ::pol_of(pending_city) == actor_pol);
        if (!owns_comm)
            return;
        void* expected_city = tracked_for_from ? pit->second.target_city.p : pending_city;
        if (tracked_for_from)
            g_pending_trade_prompts.erase(pit);
        thiscall<void>(a_CivDismissComm, speaker_civ);
        if (expected_city)
            clear_sender_trade_state_if_matching(m.speaker_pol, expected_city);
        return;
    }

    // 5. Guest -> NPC comm diplomacy (Compliment, Gift, Tribute, Insult, Threaten, City-Buy)
    if (!speaker_civ || speaker_pid >= 0)
        return;
    if (act == 0x70C14C34u) {
        rel_apply_event(m.speaker_pol, actor_pol, 0x0526E4E5u, 1.0f);
    } else if (act == 0x410C4A65u || act == 0x5EA6D3EDu || act == 0xD648ED4Du || act == 0x23A2D684u) {
        float amt = (act == 0x410C4A65u) ? 1000.0f : (act == 0x5EA6D3EDu ? 2000.0f : (act == 0xD648ED4Du ? 4000.0f : m.amount));
        if (!std::isfinite(amt) || amt <= 0.0f || amt > kMaxGiftAmount || !host_charge_player(from, amt))
            return;
        if (civ::o_AddMoney)
            civ::o_AddMoney(speaker_civ, amt, 0);
        // P1-36: Match SPCivComm::IsAllied (EP1 0x00CFEA90): divide Gift by 3x and Tribute by 2x iff actor is
        // already allied (attitude >= 4) with at least one OTHER civ (other != actor && other != speaker).
        auto is_allied_with_other = [&](uint32_t act_pol, uint32_t spk_pol) -> bool {
            void* mgr = rel_mgr();
            int act_pid = player_of_pol(act_pol);
            std::vector<std::pair<uint32_t, int>> attitudes;
            for (void* oc : all_civs()) {
                if (!oc)
                    continue;
                uint32_t op = civ::pol_of(oc);
                if (!op || op == 0xFFFFFFFFu || op == act_pol || op == spk_pol)
                    continue;
                int op_pid = player_of_pol(op);
                if (act_pid >= 0 && op_pid >= 0 && act_pid < kMaxPlayers && op_pid < kMaxPlayers &&
                    rivals::allied((uint8_t)act_pid, (uint8_t)op_pid)) {
                    attitudes.push_back({op, 4});
                    continue;
                }
                int att = 2;
                if (mgr && a_RelCalc) {
                    float rel = thiscall<float>(a_RelCalc, mgr, op, act_pol, 1);
                    if (std::isfinite(rel))
                        att = a_RelLevel ? thiscall<int>(a_RelLevel, mgr, rel)
                                         : (rel >= kNpcAllyThreshold ? 4 : 2);
                }
                attitudes.push_back({op, att});
            }
            return is_allied_with_other_civ(act_pol, spk_pol, attitudes);
        };
        bool allied_other = is_allied_with_other(actor_pol, m.speaker_pol);
        float rel_scale = comm_gift_rel_scale(act, amt, allied_other);
        rel_apply_event(m.speaker_pol, actor_pol, 0x0526E4F2u, rel_scale);
        host_broadcast_assign(now_s(), -1);
    } else if (act == 0x26B14441u) {
        rel_apply_event(m.speaker_pol, actor_pol, 0x0526E4FEu, 1.0f);
    } else if (act == 0x0764C336u || act == 0x764EA37Cu || act == 0x789418DCu) {
        rel_apply_event(m.speaker_pol, actor_pol, 0x0526E50Eu, 1.0f);
    } else if (act == 0x6668560Eu || act == 0x8650BD5Bu || act == 0xBF3B803Au || act == 0x96508A98u) {
        // BUG-1725: Host executes validated City-Buy directly instead of FinishBuyCity with null +0x440.
        bool ok = (act == 0x6668560Eu || act == 0x8650BD5Bu);
        void* buy_city = (m.city_idx != 0xFF) ? civ::host_city(m.city_idx) : nullptr;
        if (!buy_city || civ::pol_of(buy_city) == actor_pol || block_capture(buy_city, actor_pol))
            return;
        if (ok) {
            if (!civ::a_CanBuyCity || !civ::a_GetBuyPrice || !civ::o_CityBuy ||
                !thiscall<bool>(civ::a_CanBuyCity, buy_city, actor_pol))
                return;
            float min_price = thiscall<float>(civ::a_GetBuyPrice, buy_city, actor_pol);
            if (!std::isfinite(min_price) || min_price <= 0.0f)
                return;
            // Pass 2 (#278 #13): Validate wire offer against discrete bid tiers and acceptance floor.
            BuyCityBidResult bid = validate_buy_city_bid(m.amount, min_price);
            if (!bid.accepted)
                return;
            uint32_t prev_owner_pol = civ::pol_of(buy_city);
            float charge = bid.charge;
            float before = civ_money(actor_civ);
            if (!civlogic::can_pay(before, charge))
                return;
            civ::g_buy_capture_city = nullptr;
            {
                civ::CaptureForHold cap_hold(from);
                civ::o_CityBuy(buy_city, actor_pol, charge);
            }
            bool bought = (civ::pol_of(buy_city) == actor_pol) || (civ::g_buy_capture_city == buy_city);
            civ::g_buy_capture_city = nullptr;
            if (bought) {
                if (civ_money(actor_civ) >= before - 0.5f)
                    host_spend_civ_money(actor_civ, charge);
                if (bid.diplo_event != 0 && prev_owner_pol && prev_owner_pol != 0xFFFFFFFFu)
                    apply_buy_city_diplo(prev_owner_pol, actor_pol, bid.diplo_event, bid.diplo_scale);
            }
            host_broadcast_assign(now_s(), -1);
        } else if (skg::readable(buy_city, 0x760) && F<uint32_t>(buy_city, 0x75C) == actor_pol) {
            F<float>(buy_city, 0x758) = 0.0f;
            F<uint32_t>(buy_city, 0x75C) = 0xFFFFFFFFu;
        }
    }
    g_npcrel_dirty = true;
}

// BUG-2074: Mirror SporeApp 0x00AEA190 (cCommManager::CloseCommScreen + IMessageManager::MessagePost(0x0490D429))
// when blocking a Civ comm button action before o_CivCommAction. Without this, cCommManager's click handler
// (0x00AEBD21 -> 0x00AEA7D0) clears [cm+0x20] = nullptr while leaving the Comm Screen UI stuck open and unclickable.
static void close_comm_screen_ui()
{
    if (a_CommMgrGet && a_CommClose) {
        if (void* cm = skg::cdecl_call<void*>(a_CommMgrGet))
            thiscall<void>(a_CommClose, cm);
    }
    if (a_MsgMgrGet) {
        if (void* mm = skg::cdecl_call<void*>(a_MsgMgrGet))
            skg::vcall<void>(mm, 0x18 / 4, 0x0490D429u, (void*)nullptr, (void*)nullptr, (void*)nullptr);
    }
}

static void SK_CDECL h_CivCommAction(const uint32_t* action_id_ptr, void* speaker, void* target)
{
    uint32_t act = (action_id_ptr && skg::readable(action_id_ptr, 4)) ? *action_id_ptr : 0u;
    // BUG-2033: For BOTH Host and Guest in Civ Rivals, if a City-Buy Accept targets a protected capital or
    // non-War rival city, clear civ+0x440/+0x444 BEFORE o_CivCommAction calls FinishBuyCity (0x00BF0600) so
    // FinishBuyCity exits cleanly at 0xBF060C without running cCity_Buy or the deceptive celebration glow.
    if (active() && (act == 0x6668560Eu || act == 0x8650BD5Bu)) {
        void* mc = my_civ();
        if (mc && skg::readable(mc, 0x44C)) {
            void* bc = F<void*>(mc, 0x440);
            if (bc && block_capture(bc, civ::pol_of(mc))) {
                F<void*>(mc, 0x440) = nullptr;
                F<int>(mc, 0x444) = 0;
                notify_buy_city_blocked(bc);
                o_CivCommAction(action_id_ptr, speaker, target);
                return;
            }
        }
    }
    bool guest_civ = is_guest() && game::mode_id() == modes::kCiv && C.sess && C.sess->connected();
    if (!guest_civ || !act || !is_relayed_civ_comm_action(act)) {
        o_CivCommAction(action_id_ptr, speaker, target);
        return;
    }

    // Together mode: relay Accept NPC Surrender (0x3EF09234) via MSG_CIV_CMD; block other diplomacy actions
    // before o_CivCommAction so Guests never burn Sporebucks with zero Host effect (BUG-1781 / CIV-06),
    // and close the Comm Screen UI cleanly so the caller (0x00AEBD21) does not leave an unclickable modal (BUG-2074).
    if (!active()) {
        if (!civ::local_play() && together_guest_comm_blocked(act)) {
            double now = now_s();
            if (C.feed && now - g_last_together_comm_notice >= 3.0) {
                g_last_together_comm_notice = now;
                C.feed(i18n::tr("Diplomacy is controlled by the Host in Together mode."));
            }
            close_comm_screen_ui();
            return;
        }
        uint32_t sp_pol = speaker ? civ::pol_of(speaker) : 0u;
        o_CivCommAction(action_id_ptr, speaker, target);
        if (act == 0x3EF09234u && sp_pol) {
            net::Writer w;
            w.u8(kCmdCommSurrender);
            w.u32(sp_pol);
            C.sess->send_reliable_to(0, net::MSG_CIV_CMD, w);
        }
        return;
    }

    // Civ Rivals Guest: measure local spend, suppress phantom kSkDiploSpend, let native UI play, relay to Host!
    void* mc = my_civ();
    float before_w = mc ? civ_money(mc) : 0.0f;
    uint32_t sp_pol = speaker ? civ::pol_of(speaker) : 0u;
    uint32_t tg_pol = target ? civ::pol_of(target) : 0u;
    int ci = target ? civ::host_index_of_city(target) : -1;
    // BUG-1725 / BUG-1780 (CIV-02): capture pending City-Buy city (+0x440) and offer price (+0x444) BEFORE o_CivCommAction clears them.
    bool is_city_buy_accept = (act == 0x6668560Eu || act == 0x8650BD5Bu);
    bool is_city_buy = is_city_buy_accept || act == 0xBF3B803Au || act == 0x96508A98u;
    float city_buy_offer = 0.0f;
    if (is_city_buy && mc && skg::readable(mc, 0x44C)) {
        if (void* bc = F<void*>(mc, 0x440)) {
            int bci = civ::host_index_of_city(bc);
            if (bci >= 0)
                ci = bci;
            tg_pol = civ::pol_of(bc);
        }
        city_buy_offer = (float)F<int>(mc, 0x444);
    }
    // Note: player-to-player Give Gift / Tribute is already relayed by on_rel_apply -> kSkDiploGift (BUG-1639)
    bool p2p_gift = (act == 0x410C4A65u || act == 0x5EA6D3EDu || act == 0xD648ED4Du || act == 0x23A2D684u) &&
                    player_of_pol(sp_pol) >= 0;
    if (!p2p_gift)
        suppress_local_spend();
    o_CivCommAction(action_id_ptr, speaker, target);
    if (p2p_gift)
        return;
    g_pending_diplo_spend = LocalSpend{};
    // BUG-1780 (CIV-02): accepted City-Buy is already relayed by h_CityBuy -> CMD_BUYCITY inside o_CivCommAction;
    // skip sending duplicate kSkCommAction (keep kSkCommAction for City-Buy decline/reset).
    if (is_city_buy_accept)
        return;
    float after_w = mc ? civ_money(mc) : before_w;
    float amt = is_city_buy ? std::max(0.0f, city_buy_offer) : std::max(0.0f, before_w - after_w);
    CommActionMsg msg{act, sp_pol, tg_pol, (ci >= 0 && ci < 255) ? (uint8_t)ci : (uint8_t)0xFF, amt};
    net::Writer w;
    write_comm_action(w, msg);
    rivals::send_faction_to(0, rivals::Stage::Civ, kSkCommAction, w);
}

static void SK_THISCALL h_CivRequestTrade(void* sender_civ, void* target_city)
{
    // BUG-2033: Never allow trade route requests between rival players who are at War.
    if (active() && sender_civ && target_city) {
        int sp_pid = player_of_pol(civ::pol_of(sender_civ));
        int tc_pid = player_of_pol(civ::pol_of(target_city));
        if (sp_pid >= 0 && tc_pid >= 0 && sp_pid != tc_pid &&
            war_blocks_trade_route(sp_pid, tc_pid, rivals::at_war((uint8_t)sp_pid, (uint8_t)tc_pid)))
            return;
    }
    // BUG-1640: when an economic vehicle proposes a trade route to a Guest's city on Host, set the native pending
    // request fields (+0x434=0, +0x438=target_city) and forward kSkTradePrompt to that Guest so Guest sees the
    // native Accept/Decline dialog instead of NPC auto-decision.
    if (active() && is_host() && sender_civ && target_city && skg::readable(sender_civ, 0x43C)) {
        int pid = player_of_pol(civ::pol_of(target_city));
        if (pid >= 1 && pid < kMaxPlayers) {
            if (F<uint32_t>(sender_civ, 0x434) > 4 && F<void*>(sender_civ, 0x438) == nullptr) {
                int ci = civ::host_index_of_city(target_city);
                uint32_t sp_pol = civ::pol_of(sender_civ);
                if (ci >= 0 && ci < 255 && sp_pol) {
                    F<uint32_t>(sender_civ, 0x434) = 0;
                    F<void*>(sender_civ, 0x438) = target_city;
                    double now = now_s();
                    g_pending_trade_prompts[sp_pol] = {(uint8_t)pid, (uint8_t)ci,
                                                       game::live_ref(target_city, civ::kCityNoun), now, now + 180.0,
                                                       false};
                    net::Writer w;
                    write_trade_prompt(w, {sp_pol, (uint8_t)ci});
                    rivals::send_faction_to((uint8_t)pid, rivals::Stage::Civ, kSkTradePrompt, w);
                    if (H && M)
                        H->log(M, SK_INFO, "civ_rivals: sent trade route prompt from pol=0x%08X to P%d city %d (BUG-1640)",
                               (unsigned)sp_pol, pid, ci);
                    return;
                }
            }
            return;
        }
    }
    o_CivRequestTrade(sender_civ, target_city);
}

static void host_send_npc_comm_alert(uint8_t target_pid, uint32_t npc_pol, civlogic::NpcAlertKind kind,
                                     uint32_t file_id, uint32_t dialog_id)
{
    if (!g_fix_rivals_npc_comm_alerts || !active() || !is_host())
        return;
    if (target_pid == 0 || target_pid >= kMaxPlayers || !g_nations[target_pid].assigned)
        return;
    if (!npc_pol || npc_pol == 0xFFFFFFFFu || kind == civlogic::NpcAlertKind::None)
        return;
    double now = now_s();
    uint64_t dedup = ((uint64_t)npc_pol << 16) | ((uint64_t)target_pid << 8) | (uint64_t)(uint8_t)kind;
    auto it = g_npc_alert_sent_at.find(dedup);
    if (it != g_npc_alert_sent_at.end() && now - it->second < 15.0)
        return;
    if (g_npc_alert_sent_at.size() >= 256)
        g_npc_alert_sent_at.clear();
    g_npc_alert_sent_at[dedup] = now;
    civlogic::NpcCommAlertMsg msg;
    msg.npc_pol = npc_pol;
    msg.kind = (uint8_t)kind;
    msg.file_id = file_id ? file_id : civlogic::kCivCommDialogFileID;
    msg.dialog_id = dialog_id ? dialog_id : civlogic::npc_alert_dialog_id(kind);
    net::Writer w;
    civlogic::write_npc_comm_alert(w, msg);
    rivals::send_faction_to(target_pid, rivals::Stage::Civ, kSkNpcCommAlert, w);
}

static void* SK_THISCALL h_CreateCivCommEvent(void* cm, void* src, void* target, uint32_t planet_id, uint32_t file_id,
                                              uint32_t dialog_id, uint32_t priority)
{
    // P0-14: CreateCivCommEvent ALWAYS addresses GetPlayerCivilization() (Host); arg2 (`target`) is the discussed
    // topic cCity* (or nullptr for civ-level dialogs), NEVER a recipient player. Do NOT suppress Host dialogs or
    // forward Host-private/city-targeted events to Guests here; Guest NPC alerts are emitted solely from Host-side
    // NPC-vs-Guest relation transitions (host_sync_npc_relations -> host_send_npc_comm_alert).
    void* ev = o_CreateCivCommEvent(cm, src, target, planet_id, file_id, dialog_id, priority);
    // BUG-2074: In Civ Together mode, suppress phantom incoming NPC diplomatic option-picker prompts
    // generated by local Guest NPC AI (declare-war requests, trade-route proposals, tribute demands, favors)
    // via h_ShowCommEvent + cCommManager_RemoveCommEventPtr, while keeping NPC Surrender / City-Buy / player talk.
    if (!active() && is_guest() && game::mode_id() == modes::kCiv && C.sess && C.sess->connected() &&
        !civ::local_play() && ev && together_guest_suppressed_npc_comm_dialog(dialog_id)) {
        uint32_t spol = (src && skg::readable(src, civ::kPol + 4)) ? civ::pol_of(src) : 0u;
        void* pc = civ::player_civ();
        uint32_t ppol = pc ? civ::pol_of(pc) : 0u;
        if (!spol || spol != ppol) {
            if (g_suppressed_host_comm_events.size() >= 128)
                g_suppressed_host_comm_events.clear();
            g_suppressed_host_comm_events.insert(ev);
        }
    }
    return ev;
}

static void SK_THISCALL h_ShowCommEvent(void* cm, void* ev)
{
    if (ev && !g_suppressed_host_comm_events.empty()) {
        auto it = g_suppressed_host_comm_events.find(ev);
        if (it != g_suppressed_host_comm_events.end()) {
            g_suppressed_host_comm_events.erase(it);
            if (cm && a_CommRemovePtr)
                thiscall<void>(a_CommRemovePtr, cm, ev);
            return;
        }
    }
    o_ShowCommEvent(cm, ev);
}

static float SK_THISCALL h_TradeDelivery(void* city, uint32_t trader_pol, float cargo, void* veh)
{
    // BUG-2033: Block trade deliveries and trade influence between rival players at War.
    if (active() && city) {
        int trader_pid = player_of_pol(trader_pol);
        int city_pid = player_of_pol(civ::pol_of(city));
        if (trader_pid >= 0 && city_pid >= 0 && trader_pid != city_pid &&
            war_blocks_trade_route(trader_pid, city_pid, rivals::at_war((uint8_t)trader_pid, (uint8_t)city_pid)))
            return 0.0f;
    }
    float ret = o_TradeDelivery(city, trader_pol, cargo, veh);
    // BUG-2045: Replicate floating +Sporebucks trade cash VFX (0xDBF1AE1F) to guests (Together & Rivals).
    if (civ::g_fix_trade_cash_vfx && civ::active() && is_host() && city && cargo > 0.0f) {
        uint32_t cpol = civ::pol_of(city);
        bool for_player = false;
        if (active()) {
            for_player = (player_of_pol(trader_pol) >= 0) || (player_of_pol(cpol) >= 0);
        } else if (void* pc = civ::player_civ()) {
            uint32_t ppol = civ::pol_of(pc);
            for_player = (cpol == ppol) || (trader_pol == ppol);
        }
        if (for_player) {
            net::Vec3 vfx_pos{};
            if (!(veh && civ::exists(veh) && game::object_position(veh, vfx_pos)))
                vfx_pos = civ::city_pos(city);
            civ::host_broadcast_trade_cash_vfx(vfx_pos, trader_pol, cpol);
        }
    }
    if (active() && is_host() && city && cargo > 0.0f) {
        int trader_pid = player_of_pol(trader_pol);
        int city_pid = player_of_pol(civ::pol_of(city));
        if (trader_pid >= 0 && trader_pid < kMaxPlayers && trader_pid != city_pid) {
            // GD-38: rate-cap TradeDelivery Influence to at most +5 per 30.0 s per player.
            double now = now_s();
            bool granted = false;
            if (trade_delivery_grants_influence(now, g_last_trade_delivery_inf_at[trader_pid])) {
                g_last_trade_delivery_inf_at[trader_pid] = now;
                rivals::grant_influence((uint8_t)trader_pid, kTradeInfluenceGain, "trade route");
                g_st.inf_trade++;
                granted = true;
            }
            if (city_pid >= 0 && city_pid < kMaxPlayers && rivals::allied((uint8_t)trader_pid, (uint8_t)city_pid) &&
                trade_delivery_grants_influence(now, g_last_trade_delivery_inf_at[city_pid])) {
                g_last_trade_delivery_inf_at[city_pid] = now;
                rivals::grant_influence((uint8_t)city_pid, kTradeInfluenceGain, "allied trade");
                g_st.inf_trade++;
                granted = true;
            }
            if (granted)
                g_assign_dirty = true;
        }
    }
    return ret;
}

// BUG-2031: Authoritative Host evaluation of whether `pid` is still allowed to pick starting specialty.
// Locks and persists `spec_pick_locked` in NationMemory as soon as the window closes (pick/time/city/veh).
static bool host_player_can_pick_spec(uint8_t pid, double now)
{
    if (!g_fix_civ_spec_pick || pid >= kMaxPlayers || !g_nations[pid].assigned)
        return false;
    void* gc = civ_by_pol(g_nations[pid].pol_id);
    if (!gc)
        return false;
    std::string pkey = !g_slot_key[pid].empty() ? g_slot_key[pid] : (pid == 0 ? std::string("host") : player_stable_key(pid));
    if (g_spec_pick_locked[pid] || g_spec_picked_once[pid] ||
        (g_fix_civ_rejoin_nation && !pkey.empty() && g_saved_nations.specialty_locked(pkey))) {
        g_spec_pick_locked[pid] = true;
        return false;
    }
    int cities = (int)civ::vec_of((uint8_t*)gc + civ::kCivCities).size();
    double elapsed = (g_takeover_at[pid] >= 0.0) ? std::max(0.0, now - g_takeover_at[pid]) : 0.0;
    bool ok = can_pick_starting_specialty(true, cities, kCitySpecMilitary, false, elapsed, g_extra_spec_vehs[pid]);
    if (!ok) {
        g_spec_pick_locked[pid] = true;
        if (g_fix_civ_rejoin_nation && !pkey.empty())
            g_saved_nations.remember(pkey, g_nations[pid].pol_id, g_nations[pid].cap_pos, g_nations[pid].cap_specialty,
                                     g_spec_picked_once[pid], true);
    }
    return ok;
}

// ---- Host R2 takeover, wealth sync, NPC relations sync & stage end ----
static void host_broadcast_assign(double now, int only_peer = -1)
{
    if (!is_host() || !active())
        return;
    // Refresh live wealths, capital specialties, and authoritative can_pick_spec before sending
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!g_nations[i].assigned)
            continue;
        if (void* c = civ_by_pol(g_nations[i].pol_id)) {
            if (skg::readable(c, kCivWealth + 4))
                g_nations[i].wealth = F<float>(c, kCivWealth);
            auto cs = civ::vec_of((uint8_t*)c + civ::kCivCities);
            if (!cs.empty() && skg::readable(cs[0], civ::kCitySpecialty + 4)) {
                int sp = F<int>(cs[0], civ::kCitySpecialty);
                if (valid_native_specialty(sp))
                    g_nations[i].cap_specialty = (int8_t)sp;
            }
        }
        g_nations[i].can_pick_spec = host_player_can_pick_spec((uint8_t)i, now);
        g_nations[i].has_can_pick_spec = true;
    }
    // BUG-1784 (CIV-12): send per-peer SK_ASSIGN with non-allied enemy wealth zeroed on the wire.
    if (C.sess) {
        for (const auto& p : C.sess->players()) {
            if (p.id == 0 || p.id >= kMaxPlayers)
                continue;
            if (only_peer >= 1 && p.id != (uint8_t)only_peer)
                continue;
            std::array<bool, kMaxPlayers> allied{};
            for (int i = 0; i < kMaxPlayers; i++)
                allied[i] = rivals::allied(p.id, (uint8_t)i);
            auto masked = mask_assign_for_peer(g_nations, p.id, allied);
            net::Writer w;
            write_assign(w, masked);
            rivals::send_faction_to(p.id, rivals::Stage::Civ, wire::rivals_faction::SK_ASSIGN, w);
        }
    }
    g_st.assign_tx++;
    g_last_assign_tx = now;
    g_assign_dirty = false;
}

static void host_send_npc_rels(double now, int only_peer = -1)
{
    if (!is_host() || !active() || !C.sess)
        return;
    for (const auto& p : C.sess->players()) {
        if (p.id == 0 || p.id >= kMaxPlayers)
            continue;
        if (only_peer >= 1 && p.id != (uint8_t)only_peer)
            continue;
        net::Writer w;
        write_npc_rels(w, p.id, g_npc_rels);
        if (rivals::send_faction_to(p.id, rivals::Stage::Civ, wire::rivals_faction::SK_NPC_RELS, w))
            g_st.npcrel_tx++;
    }
    g_last_npcrel_tx = now;
    g_npcrel_dirty = false;
}

static void host_apply_guest_species(uint8_t pid, void* gc)
{
    if (!gc || !a_CivSetSpeciesKey || pid >= kMaxPlayers)
        return;
    creations::Key sk = species::key(pid, species::Stage::Civ);
    if (!sk.instance)
        sk = creations::player_key(pid, creations::kCreature);
    if (!sk.instance)
        return;
    // RTS-12 / BUG-1675 / P1-32: compare against live cCivilization+0x268 in addition to g_species_applied[pid]
    // so any native overwrite (e.g. Civ Outfitter ContinueLoading) is detected and restored immediately.
    bool live_matches = false;
    if (skg::readable(gc, kCivSpeciesKey + 12)) {
        const uint32_t* cur = &F<uint32_t>(gc, kCivSpeciesKey);
        live_matches = (cur[0] == sk.instance && cur[1] == sk.type && cur[2] == sk.group);
    }
    if (live_matches && g_species_applied[pid].instance == sk.instance &&
        g_species_applied[pid].type == sk.type && g_species_applied[pid].group == sk.group)
        return;
    uint32_t pol = civ::pol_of(gc);
    record_and_apply_species(pid, gc, pol, sk);
    if (H && M)
        H->log(M, SK_INFO, "civ_rivals: assigned player %u species %08X to nation pol=0x%08X", (unsigned)pid, sk.instance,
               (unsigned)pol);
}

// Sync Host's (pid == 0) Civ Outfitter species key (orig_player_civ() +0x268) to Guests in Civ Rivals.
static void host_sync_host_species(double now, int only_peer = -1)
{
    if (!is_host() || !active() || g_in_save || !C.sess)
        return;
    void* hc = orig_player_civ();
    if (!hc || !skg::readable(hc, kCivSpeciesKey + 12))
        return;
    const uint32_t* sk = &F<uint32_t>(hc, kCivSpeciesKey);
    if (!sk[0])
        return;
    creations::Key cur{sk[0], sk[1], sk[2]};
    for (const auto& pl : C.sess->players())
        if (pl.id != 0)
            creations::host_species_out(pl.id, cur);
    bool changed = cur.instance != g_host_species_sent.instance || cur.type != g_host_species_sent.type ||
                   cur.group != g_host_species_sent.group;
    if (only_peer < 1 && !changed && now - g_last_host_sp_tx < 5.0)
        return;
    net::Writer w;
    w.u32(cur.instance);
    w.u32(cur.type);
    w.u32(cur.group);
    if (only_peer >= 1)
        rivals::send_faction_to((uint8_t)only_peer, rivals::Stage::Civ, kSkHostSpecies, w);
    else
        rivals::broadcast_faction(rivals::Stage::Civ, kSkHostSpecies, w);
    g_host_species_sent = cur;
    g_last_host_sp_tx = now;
}

static void guest_sync_host_species(double now)
{
    if (!is_guest() || !active() || g_in_save || !a_CivSetSpeciesKey || !g_host_species_want.instance)
        return;
    void* hc = orig_player_civ();
    if (!hc || hc == my_civ() || !skg::readable(hc, kCivSpeciesKey + 12))
        return;
    creations::Key hk = g_host_species_want;
    creations::Key lk = creations::local_species(hk);
    if (lk == hk) {
        if (!creations::key_known(hk)) {
            creations::want_species(hk);
            return;
        }
        if (g_host_sp_wait_key != hk.instance) {
            g_host_sp_wait_key = hk.instance;
            g_host_sp_wait_since = now;
        }
        if (now - g_host_sp_wait_since < 8.0)
            return; // wait for host_species_out 0x7D...... remap if host's own creation
    }
    const uint32_t* cur = &F<uint32_t>(hc, kCivSpeciesKey);
    if (cur[0] == lk.instance && cur[1] == lk.type && cur[2] == lk.group) {
        g_species_applied[0] = lk;
        return;
    }
    if (!g_host_species_orig.instance && cur[0])
        g_host_species_orig = {cur[0], cur[1], cur[2]};
    skg::ResourceKey rk{lk.instance, lk.type, lk.group};
    thiscall<void>(a_CivSetSpeciesKey, hc, &rk);
    g_species_applied[0] = lk;
    if (H && M)
        H->log(M, SK_INFO, "civ_rivals: applied host Civ species %08X (here %08X) to host nation pol=0x%08X",
               hk.instance, lk.instance, (unsigned)civ::pol_of(hc));
}

static void host_ensure_assignments(double now)
{
    void* host_civ = orig_player_civ();
    if (!host_civ || !C.sess)
        return;
    load_saved_nations_from_store();
    auto host_cities = civ::vec_of((uint8_t*)host_civ + civ::kCivCities);
    if (host_cities.empty())
        return;

    uint32_t host_pol = civ::pol_of(host_civ);
    Vec3 host_cap = to_vec3(civ::city_pos(host_cities[0]));
    int host_spec = skg::readable(host_cities[0], civ::kCitySpecialty + 4) ? F<int>(host_cities[0], civ::kCitySpecialty) : -1;
    int8_t host_spec8 = valid_native_specialty(host_spec) ? (int8_t)host_spec : (int8_t)-1;
    if (!g_nations[0].assigned || g_nations[0].pol_id != host_pol) {
        g_nations[0] = {0, host_pol, host_cap, F<float>(host_civ, kCivWealth), true, host_spec8};
        g_slot_key[0] = "host";
        g_takeover_at[0] = now;
        g_extra_spec_vehs[0] = 0;
        if (g_fix_civ_rejoin_nation && g_saved_nations.specialty_picked("host"))
            g_spec_picked_once[0] = true;
        if (g_fix_civ_rejoin_nation && g_saved_nations.specialty_locked("host"))
            g_spec_pick_locked[0] = true;
        g_assign_dirty = true;
    } else {
        g_nations[0].wealth = F<float>(host_civ, kCivWealth);
        g_nations[0].cap_specialty = host_spec8;
    }

    // BUG-2031: Flush deferred takeover notices and start g_takeover_at once the guest actually enters modes::kCiv.
    for (int i = 1; i < kMaxPlayers; i++) {
        if (!g_pending_takeover[i].pending)
            continue;
        if (!g_nations[i].assigned) {
            g_pending_takeover[i] = PendingTakeoverNotice{};
            continue;
        }
        if (coop_core::peer_mode((uint8_t)i) == modes::kCiv) {
            auto pt = g_pending_takeover[i];
            g_pending_takeover[i] = PendingTakeoverNotice{};
            if (!pt.reclaimed && g_takeover_at[i] < 0.0) {
                g_takeover_at[i] = now;
                if (!g_slot_key[i].empty())
                    g_key_takeover_at[g_slot_key[i]] = now;
            }
            if (C.notice) {
                void* gc = civ_by_pol(pt.pol);
                C.notice(format_rival_takeover_notice(pt.name, civ_color_name(gc), pt.spec, pt.reclaimed));
            }
            g_assign_dirty = true;
        }
    }

    // Collect already-taken pols
    std::vector<uint32_t> taken = {host_pol};
    for (int i = 1; i < kMaxPlayers; i++) {
        if (g_nations[i].assigned) {
            if (!civ_by_pol(g_nations[i].pol_id)) {
                g_nations[i].assigned = false;
                g_nations[i].pol_id = 0;
                g_assign_dirty = true;
            } else {
                taken.push_back(g_nations[i].pol_id);
                host_apply_guest_species((uint8_t)i, civ_by_pol(g_nations[i].pol_id));
            }
        }
    }

    // H15-2: early-out before all_civs() / candidate construction when every connected guest already has a live nation.
    bool any_unassigned = false;
    for (const auto& pl : C.sess->players()) {
        if (pl.id == 0 || pl.id >= kMaxPlayers)
            continue;
        if (!g_nations[pl.id].assigned) {
            any_unassigned = true;
            break;
        }
    }
    if (!any_unassigned)
        return;

    // Build candidate list from free NPC civilizations with at least 1 city (including city size & native specialty, BUG-1581/2031)
    std::vector<BaseCandidate> cands;
    auto rebuild_cands = [&]() {
        cands.clear();
        for (void* c : all_civs()) {
            if (!c || c == host_civ)
                continue;
            uint32_t pol = civ::pol_of(c);
            if (!pol || pol == 0xFFFFFFFFu)
                continue;
            if (std::find(taken.begin(), taken.end(), pol) != taken.end())
                continue;
            auto cs = civ::vec_of((uint8_t*)c + civ::kCivCities);
            if (cs.empty())
                continue;
            int slots = city_building_slot_count(cs[0]);
            bool small = city_is_small(cs[0]);
            bool coastal = city_is_coastal(cs[0]);
            int sp = skg::readable(cs[0], civ::kCitySpecialty + 4) ? F<int>(cs[0], civ::kCitySpecialty) : -1;
            int8_t sp8 = valid_native_specialty(sp) ? (int8_t)sp : (int8_t)-1;
            cands.push_back({pol, to_vec3(civ::city_pos(cs[0])), (int)cs.size(), slots, small, coastal, sp8});
        }
    };
    rebuild_cands();

    // BUG-2031: On fresh 2p+ planets where only 1-2 nearby/small NPC sites have spawned so far, pre-spawn remaining
    // cCivExpansion sites (+0xB0 mSitesLeft) BEFORE running filter_best_capital_tier / select_base_nation so
    // BaseDistance::Far and large/coastal capital selection see the full planet!
    bool any_fresh_guest = false;
    for (const auto& pl : C.sess->players()) {
        if (pl.id == 0 || pl.id >= kMaxPlayers || g_nations[pl.id].assigned)
            continue;
        std::string pkey = player_stable_key(pl.id);
        bool can_reclaim = g_fix_civ_rejoin_nation && !pkey.empty() && g_saved_nations.find_reclaim(pkey, cands, taken) != 0;
        if (!can_reclaim) {
            any_fresh_guest = true;
            break;
        }
    }
    if (any_fresh_guest) {
        auto expansion_sites_left = [&]() -> int {
            if (!civ::a_ExpansionGet)
                return 0;
            void* ex = skg::cdecl_call<void*>(civ::a_ExpansionGet);
            if (!ex || !skg::readable(ex, 0xB4))
                return 0;
            int32_t left = F<int32_t>(ex, 0xB0);
            return (left > 0 && left <= 64) ? (int)left : 0;
        };
        auto has_large_coastal_cand = [&]() -> bool {
            for (const auto& bc : cands) {
                if (g_fix_civ_rejoin_nation && g_saved_nations.is_reserved_pol(bc.pol_id))
                    continue;
                if (!bc.is_small && bc.is_coastal)
                    return true;
            }
            return false;
        };
        int pre_spawned = 0;
        while (pre_spawned < 10 && expansion_sites_left() > 0 &&
               (rivals::base_distance() != rivals::BaseDistance::Near || !has_large_coastal_cand())) {
            if (!civ::host_spawn_next_city_instant())
                break;
            pre_spawned++;
            rebuild_cands();
        }
        if (pre_spawned > 0 && H && M)
            H->log(M, SK_INFO,
                   "civ_rivals: pre-spawned %d expansion site(s) before capital assignment (dist=%s, cands=%zu, left=%d, BUG-2031)",
                   pre_spawned, rivals::distance_name(rivals::base_distance()), cands.size(), expansion_sites_left());
    }

    bool need_npc_spawn = false;
    for (const auto& pl : C.sess->players()) {
        if (pl.id == 0 || pl.id >= kMaxPlayers || g_nations[pl.id].assigned)
            continue;
        std::string pkey = player_stable_key(pl.id);
        uint32_t pick = 0;
        bool reclaimed = false;
        // BUG-1581: first reclaim this player's persisted rival nation if they disconnected & rejoined!
        if (g_fix_civ_rejoin_nation && !pkey.empty()) {
            pick = g_saved_nations.find_reclaim(pkey, cands, taken);
            if (pick)
                reclaimed = true;
        }

        // BUG-1557 / BUG-1563 / BUG-2031: determine the guest's desired Civ specialty from its Tribe consequence card
        // (Aggressive->Mil 0, Friendly->Rel 1, Industrious->Eco 2). Select the best capital tier and BaseDistance FIRST,
        // using native specialty only as a tiebreaker inside the chosen distance band; apply_city_specialty converts cleanly.
        int want_native = -1;
        uint32_t tcard = 0;
        if (!reclaimed) {
            bool own_tribe = history::rivals_own_history_enabled() &&
                             (rivals::stage_is_rivals(rivals::Stage::Tribe) || history::player_has_own_tribe(pl.id));
            if (history::rivals_own_history_enabled())
                history::host_sync_now();
            tcard = history::player_card(pl.id, history::kTribe);
            if (!tcard && !own_tribe)
                tcard = history::player_card(0, history::kTribe);
            int pref_h = history::civ_spec_for_tribe_card(tcard);
            if (pref_h >= 0)
                want_native = history::history_spec_to_native_city((uint8_t)(pref_h + 1));

            // Exclude nations reserved for OTHER disconnected players when unreserved NPCs exist (BUG-1581)
            std::vector<BaseCandidate> pool;
            if (g_fix_civ_rejoin_nation) {
                for (const auto& bc : cands)
                    if (!g_saved_nations.is_reserved_for_other(bc.pol_id, pkey))
                        pool.push_back(bc);
            }
            if (pool.empty())
                pool = cands;

            pick = select_base_nation(host_cap, pool, rivals::base_distance(), taken, g_fix_civ_large_start,
                                      own_tribe ? want_native : -1);
        }
        if (!pick) {
            need_npc_spawn = true;
            continue;
        }
        void* gc = civ_by_pol(pick);
        if (!gc || !skg::readable(gc, kCivExpansionBudget + 4))
            continue;
        auto gcities = civ::vec_of((uint8_t*)gc + civ::kCivCities);
        if (gcities.empty())
            continue;
        Vec3 cap = to_vec3(civ::city_pos(gcities[0]));
        int cap_native = skg::readable(gcities[0], civ::kCitySpecialty + 4) ? F<int>(gcities[0], civ::kCitySpecialty) : -1;
        // BUG-1725: populate g_nations[pl.id] BEFORE apply_city_specialty / a_CivRefreshUnlocks so
        // h_CivRefreshUnlocks resolves player_of_pol(pick) == pl.id and swaps to Guest's consequence cards!
        float npc_w = F<float>(gc, kCivWealth) + F<float>(gc, kCivDomesticBudget) + F<float>(gc, kCivExpansionBudget);
        float host_w = F<float>(host_civ, kCivWealth);
        float w = starting_rival_wealth(npc_w, host_w, reclaimed);
        g_nations[pl.id] = {pl.id, pick, cap, w, true, valid_native_specialty(cap_native) ? (int8_t)cap_native : (int8_t)-1};
        g_slot_key[pl.id] = pkey;
        if (!reclaimed && g_fix_civ_spec_convert && needs_specialty_conversion(cap_native, want_native)) {
            int old_native = cap_native;
            apply_city_specialty(gcities[0], gc, want_native);
            cap_native = want_native;
            g_st.spec_converted++;
            if (H && M)
                H->log(M, SK_INFO,
                       "civ_rivals: converted player %u capital city specialty %d -> %d (%s) to match Tribe card 0x%08X (BUG-1563)",
                       (unsigned)pl.id, old_native, want_native, civ_specialty_name(want_native), (unsigned)tcard);
        }
        uint8_t hist_spec = history::native_city_spec_to_history(cap_native);
        if (hist_spec != history::kCivSpecNone)
            history::set_civ_start_specialty(pl.id, hist_spec);

        // R2 takeover / EXP-03: fold NPC domestic/expansion budgets back into mWealth and normalize fresh takeover
        // budget to match host's starting budget (preserving exact saved mWealth on rejoin reclaim).
        // Keep +0x89 (mIsPlayer) == 0 on host to avoid recursive diplomacy crash.
        F<float>(gc, kCivWealth) = w;
        F<float>(gc, kCivDomesticBudget) = 0.0f;
        F<float>(gc, kCivExpansionBudget) = 0.0f;
        if (skg::readable(gc, kCivIsSmall + 1))
            F<uint8_t>(gc, kCivIsSmall) = 0; // BUG-1690: +3 VehicleSlotsMax parity on Host
        int8_t cap_spec8 = valid_native_specialty(cap_native) ? (int8_t)cap_native : (int8_t)-1;
        bool guest_in_civ = coop_core::peer_mode(pl.id) == modes::kCiv;
        g_spec_picked_once[pl.id] =
            g_fix_civ_rejoin_nation && !pkey.empty() && g_saved_nations.specialty_picked(pkey);
        if (reclaimed) {
            // BUG-2031: Never reset takeover timer or extra vehicle count on reclaim; preserve persisted lock state!
            if (auto it = g_key_takeover_at.find(pkey); it != g_key_takeover_at.end())
                g_takeover_at[pl.id] = it->second;
            if (auto it = g_key_extra_vehs.find(pkey); it != g_key_extra_vehs.end())
                g_extra_spec_vehs[pl.id] = it->second;
            int live_vehs = (int)civ::vec_of((uint8_t*)gc + 0xB0).size();
            double elapsed = (g_takeover_at[pl.id] >= 0.0) ? std::max(0.0, now - g_takeover_at[pl.id]) : 0.0;
            g_spec_pick_locked[pl.id] =
                g_spec_picked_once[pl.id] ||
                (g_fix_civ_rejoin_nation && !pkey.empty() && g_saved_nations.specialty_locked(pkey)) ||
                gcities.size() != 1 || live_vehs > 1 || g_extra_spec_vehs[pl.id] > 0 ||
                elapsed > kStartingSpecPickWindow;
        } else {
            g_extra_spec_vehs[pl.id] = 0;
            g_spec_pick_locked[pl.id] = g_spec_picked_once[pl.id];
            if (guest_in_civ) {
                g_takeover_at[pl.id] = now;
                if (!pkey.empty())
                    g_key_takeover_at[pkey] = now;
            } else {
                g_takeover_at[pl.id] = -1.0; // starts once guest actually enters modes::kCiv
            }
        }
        g_nations[pl.id] = {pl.id, pick, cap, w, true, cap_spec8, !g_spec_pick_locked[pl.id], true};
        // BUG-1688 / BUG-1725: populate superweapon unlock flags (+0x484..+0x48F) AFTER g_nations[pl.id] is set
        if (a_CivRefreshUnlocks)
            thiscall<void>(a_CivRefreshUnlocks, gc);
        F<uint8_t>(gc, kCivIsPlayer) = 0;
        if (g_fix_civ_rejoin_nation && !pkey.empty())
            g_saved_nations.remember(pkey, pick, cap, cap_spec8, g_spec_picked_once[pl.id], g_spec_pick_locked[pl.id]);
        taken.push_back(pick);
        g_npc_rels.remove_npc(pick); // no longer an NPC nation
        host_apply_guest_species(pl.id, gc);
        enforce_civ_air_designs(gc); // BUG-2032: clear pre-existing NPC air keys before 4 cities
        ensure_civ_vehicle_designs(gc, pl.id, cap_native);
        g_designs_dirty = true;
        if (reclaimed)
            g_st.reclaimed++;
        else
            g_st.takeovers++;
        g_assign_dirty = true;
        g_npcrel_dirty = true;

        if (H && M)
            H->log(M, SK_INFO,
                   "civ_rivals: player %u (%s) %s NPC nation pol=0x%08X (dist=%s, d=%.1f m, small=%d, slots=%d, wealth=%.0f, %s)",
                   (unsigned)pl.id, pl.name.c_str(), reclaimed ? "reclaimed" : "took over", (unsigned)pick,
                   rivals::distance_name(rivals::base_distance()), dist3(host_cap, cap), (int)city_is_small(gcities[0]),
                   city_building_slot_count(gcities[0]), w, reclaimed ? "BUG-1581" : "BUG-1549");
        if (guest_in_civ) {
            if (C.notice)
                C.notice(format_rival_takeover_notice(pl.name, civ_color_name(gc), cap_native, reclaimed));
        } else {
            g_pending_takeover[pl.id] = {pl.name, pick, cap_native, reclaimed, true};
        }
    }

    // If a guest needs a nation and no free NPC nation exists yet, spawn one instantly through civ::h_SpawnNextCity
    // so kNextCitySite | kFoundInstant is broadcast immediately to all guests (BUG-1612).
    if (need_npc_spawn && now - g_last_spawn_req >= 3.0) {
        g_last_spawn_req = now;
        if (civ::host_spawn_next_city_instant()) {
            if (H && M)
                H->log(M, SK_INFO, "civ_rivals: spawned next NPC city site for unassigned guest (broadcasted, BUG-1612)");
        }
    }
}

static bool player_rels_changed()
{
    if (!g_have_synced_rels)
        return true;
    for (int idx = 0; idx < rivals::kRelPairs; idx++) {
        auto [a, b] = rivals::pair_from_index(idx);
        if (rivals::relation(a, b) != g_last_synced_rels[idx])
            return true;
    }
    return false;
}

static void sync_player_native_diplomacy()
{
    // Keep native player-vs-player relations in cRelationshipManager aligned with rivals::relation on both Host and Guest.
    for (int idx = 0; idx < rivals::kRelPairs; idx++) {
        auto [a, b] = rivals::pair_from_index(idx);
        g_last_synced_rels[idx] = rivals::relation(a, b);
    }
    g_have_synced_rels = true;
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!g_nations[i].assigned)
            continue;
        for (int j = i + 1; j < kMaxPlayers; j++) {
            if (!g_nations[j].assigned)
                continue;
            rivals::Relation r = rivals::relation((uint8_t)i, (uint8_t)j);
            float target = player_relation_native_score(r);
            uint32_t pi = g_nations[i].pol_id;
            uint32_t pj = g_nations[j].pol_id;
            void* ci = civ_by_pol(pi);
            void* cj = civ_by_pol(pj);
            // At War, clear any leftover NPC truce counter (+0x4B8) that forces CalculateRelationshipAbsolute to +3.0
            // whenever the other nation has mIsPlayerOwned == 1 (which would stop city turrets from acquiring targets).
            if (r == rivals::Relation::War) {
                if (ci && skg::readable(ci, 0x4BC) && F<int>(ci, 0x4B8) > 0)
                    F<int>(ci, 0x4B8) = 0;
                if (cj && skg::readable(cj, 0x4BC) && F<int>(cj, 0x4B8) > 0)
                    F<int>(cj, 0x4B8) = 0;
                // BUG-2033: Tear down active trade routes, zero buy meters, and cancel enemy-bound economic
                // vehicle orders whenever rival players are at War.
                if (is_host()) {
                    auto teardown_war_trade = [&](void* civ_a, uint32_t enemy_pol) {
                        if (!civ_a || !enemy_pol)
                            return;
                        for (void* c : civ::vec_of((uint8_t*)civ_a + civ::kCivCities)) {
                            if (!c)
                                continue;
                            if (a_CityRemoveTradeByPol) {
                                // P1-37: Loop up to 32 times until nullptr so all trade routes to enemy_pol are removed.
                                for (int g = 0; g < 32 && thiscall<void*>(a_CityRemoveTradeByPol, c, enemy_pol) != nullptr; ++g) {
                                }
                            }
                            if (skg::readable(c, 0x760) && F<uint32_t>(c, 0x75C) == enemy_pol) {
                                F<float>(c, 0x758) = 0.0f;
                                F<uint32_t>(c, 0x75C) = 0xFFFFFFFFu;
                            }
                        }
                        if (civ::a_ClearOrders) {
                            for (void* v : civ::vec_of((uint8_t*)civ_a + 0xB0)) {
                                if (!v || !skg::readable((const uint8_t*)v + civ::kVOrders + 8, 1))
                                    continue;
                                if (skg::readable((const uint8_t*)v + civ::kVDead, 1) && F<uint8_t>(v, civ::kVDead))
                                    continue;
                                if (F<int>(v, civ::kVPurpose) != 2)
                                    continue;
                                uint8_t* ob = F<uint8_t*>(v, civ::kVOrders);
                                uint8_t* oe = F<uint8_t*>(v, civ::kVOrders + 4);
                                if (!ob || oe <= ob || (oe - ob) > 0x18 * 32)
                                    continue;
                                bool heading_to_enemy = false;
                                for (uint8_t* op = ob; op + 0x18 <= oe; op += 0x18) {
                                    void* ot = *(void**)op;
                                    if (ot && skg::readable((const uint8_t*)ot + civ::kPol, 4) &&
                                        civ::pol_of(ot) == enemy_pol) {
                                        heading_to_enemy = true;
                                        break;
                                    }
                                }
                                if (heading_to_enemy)
                                    thiscall<void>(civ::a_ClearOrders, v);
                            }
                        }
                    };
                    teardown_war_trade(ci, pj);
                    teardown_war_trade(cj, pi);
                }
            }
            // CalculateRelationshipAbsolute(polA, polB) redirects to (polB, polA) whenever civ(polA)+0x89 != 0.
            // Update the non-player -> player direction first so both directions converge cleanly in one pass.
            bool ci_player = ci && skg::readable(ci, kCivIsPlayer + 1) && F<uint8_t>(ci, kCivIsPlayer) != 0;
            if (ci_player) {
                rel_set(pj, pi, target);
                rel_set(pi, pj, target);
            } else {
                rel_set(pi, pj, target);
                rel_set(pj, pi, target);
            }
        }
    }
}

static void guest_sync_player_diplomacy(double now, bool force = false)
{
    if (!force && !player_rels_changed() && now - g_last_guest_rel_sync < 1.0)
        return;
    g_last_guest_rel_sync = now;
    sync_player_native_diplomacy();
}

static void host_sync_native_diplomacy(double now)
{
    if (player_rels_changed()) {
        sync_player_native_diplomacy();
        g_assign_dirty = true; // BUG-1784 (CIV-12): update per-peer masked wealth when alliances change
    }
    if (now - g_last_rel_sync < 1.0)
        return;
    g_last_rel_sync = now;

    // 1. Keep native player-vs-player relations in cRelationshipManager aligned with rivals::relation
    sync_player_native_diplomacy();

    // 2. Bidirectionally sync remaining NPC nations between cRelationshipManager and g_npc_rels (BUG-1555).
    // Never overwrite real in-game diplomacy (gifts, insults, war declarations, alliances): read native deltas
    // back into g_npc_rels, and only push to native when Rivals influence/actions marked a slot dirty.
    std::set<uint32_t> live_npcs;
    for (void* c : all_civs()) {
        if (!c)
            continue;
        uint32_t pol = civ::pol_of(c);
        if (!pol || pol == 0xFFFFFFFFu || player_of_pol(pol) >= 0 || is_reserved_nation(c))
            continue;
        auto cs = civ::vec_of((uint8_t*)c + civ::kCivCities);
        if (cs.empty())
            continue;
        live_npcs.insert(pol);
        if (!g_npc_rels.has_npc(pol)) {
            float init_rel = g_nations[0].assigned ? rel_get_unfloored(pol, g_nations[0].pol_id) : 0.0f;
            g_npc_rels.ensure_npc(pol, init_rel);
            g_npcrel_dirty = true;
        }
        for (int p = 0; p < kMaxPlayers; p++) {
            if (!g_nations[p].assigned)
                continue;
            bool had_native = false;
            if (auto hit = g_npc_rels.has_native.find(pol); hit != g_npc_rels.has_native.end())
                had_native = hit->second[p];
            float prev_rel = g_npc_rels.get(pol, (uint8_t)p);
            float native_val = rel_get_unfloored(pol, g_nations[p].pol_id);
            NativeSyncResult sr = g_npc_rels.sync_native_slot(pol, (uint8_t)p, native_val);
            if (sr.action == NativeSyncAction::PushNative) {
                rel_set_bidir(pol, g_nations[p].pol_id, sr.target_native);
                g_npc_rels.confirm_native_push(pol, (uint8_t)p, rel_get_unfloored(pol, g_nations[p].pol_id));
                if (g_fix_rivals_npc_comm_alerts && p >= 1 && had_native) {
                    civlogic::NpcAlertKind ak = civlogic::detect_npc_comm_alert(prev_rel, sr.target_native);
                    if (ak != civlogic::NpcAlertKind::None)
                        host_send_npc_comm_alert((uint8_t)p, pol, ak, civlogic::kCivCommDialogFileID,
                                                 civlogic::npc_alert_dialog_id(ak));
                }
            } else if (sr.action == NativeSyncAction::ReadInit) {
                if (p >= 1)
                    rel_set(g_nations[p].pol_id, pol, native_val);
                g_npcrel_dirty = true;
            } else if (sr.action == NativeSyncAction::ReadBack) {
                if (p >= 1)
                    rel_set(g_nations[p].pol_id, pol, native_val);
                g_st.rel_readbacks++;
                g_npcrel_dirty = true;
                if (sr.influence_award > 0) {
                    rivals::grant_influence((uint8_t)p, sr.influence_award,
                                            sr.newly_allied ? "npc alliance" : "npc diplomacy");
                    g_st.inf_diplomacy++;
                }
                if (g_fix_rivals_npc_comm_alerts && p >= 1 && had_native) {
                    civlogic::NpcAlertKind ak = civlogic::detect_npc_comm_alert(prev_rel, native_val);
                    if (ak != civlogic::NpcAlertKind::None)
                        host_send_npc_comm_alert((uint8_t)p, pol, ak, civlogic::kCivCommDialogFileID,
                                                 civlogic::npc_alert_dialog_id(ak));
                }
            } else if (p >= 1) {
                // Pass 2 (#302 #25): Keep reverse direction (guest_pol, npc_pol) mirrored for Guest turrets & Aggressive stance.
                rel_set(g_nations[p].pol_id, pol, native_val);
            }
        }
    }
    // Prune conquered/dead NPC nations
    std::vector<uint32_t> gone;
    for (const auto& [pol, arr] : g_npc_rels.scores) {
        (void)arr;
        if (!live_npcs.count(pol))
            gone.push_back(pol);
    }
    for (uint32_t pol : gone) {
        g_npc_rels.remove_npc(pol);
        g_npcrel_dirty = true;
    }
}

static void host_push_guest_civ_cities()
{
    if (!active() || !is_host())
        return;
    for (uint8_t pid = 1; pid < kMaxPlayers; pid++) {
        if (!g_nations[pid].assigned)
            continue;
        void* c = civ_by_pol(g_nations[pid].pol_id);
        if (!c)
            continue;
        int cnt = (int)civ::vec_of((uint8_t*)c + civ::kCivCities).size();
        uint16_t clamped = clamp_space_handoff_cities(cnt);
        g_last_city_counts[pid] = clamped;
        spacerivals::set_guest_civ_cities(pid, clamped);
    }
}

static void hook_stage_race_end(uint8_t winner);

static void host_deliver_tribe_draft_payouts()
{
    // H16-3: deliver pending Tribe-stage draft payouts whenever Host is in Civ stage,
    // even when Civ is configured as Together (not only when civ_rivals::active()).
    if (!is_host() || !sess_connected() || game::mode_id() != modes::kCiv)
        return;
    const auto& dr = rivals::draft_state();
    if (dr.active)
        return;
    bool riv = active();
    for (uint8_t pid = 0; pid < kMaxPlayers; pid++) {
        if (dr.pending_payout[pid] <= 0)
            continue;
        if (dr.pending_payout_stage[pid] != rivals::Stage::None &&
            dr.pending_payout_stage[pid] != rivals::Stage::Tribe)
            continue;
        void* pc = riv ? (g_nations[pid].assigned ? civ_of_player(pid) : nullptr) : orig_player_civ();
        if (!pc || !skg::readable(pc, kCivWealth + 4))
            continue; // wait until player's Civ nation exists on host
        if (!riv && pid != 0 && civ_wallet::active() && C.sess && net::is_player(*C.sess, pid) &&
            !civ_wallet::host_has_wallet(pid))
            continue; // wait until guest's Together wallet is ready when civ.own_money is active
        int32_t raw = rivals::take_pending_draft_payout_for(rivals::Stage::Tribe, pid);
        if (raw <= 0)
            continue;
        float amt = civ_draft_payout_money(raw);
        if (riv) {
            host_credit_player(pid, amt);
        } else if (pid != 0 && civ_wallet::host_refund(pid, amt)) {
            // Credited directly to guest's Together own_money wallet.
        } else {
            float& w = F<float>(pc, kCivWealth);
            w = std::min(999999.0f, w + amt);
        }
        g_st.draft_payouts++;
        if (H && M)
            H->log(M, SK_INFO,
                   "civ_rivals: delivered Tribe draft payout raw=%d (+%.0f Sporebucks) to player %u (rivals=%d)",
                   (int)raw, amt, (unsigned)pid, (int)riv);
        if (C.notice && C.sess) {
            char b[160];
            snprintf(b, sizeof b, "Tribe draft payout: %s received +%.0f Sporebucks",
                     C.sess->name_of(pid).c_str(), amt);
            C.notice(b);
        }
    }
}

static void host_eval_stage_progress(double now)
{
    if (now - g_last_win_eval < 1.0 || !C.sess)
        return;
    g_last_win_eval = now;
    if (g_civ_rivals_eval_start < 0.0)
        g_civ_rivals_eval_start = now;

    CityCounts cc{};
    for (const auto& pl : C.sess->players()) {
        if (pl.id < kMaxPlayers && g_nations[pl.id].assigned) {
            cc.present[pl.id] = true;
            cc.wealth[pl.id] = g_nations[pl.id].wealth;
        }
    }
    int assigned_count = 0;
    for (int i = 0; i < kMaxPlayers; i++)
        assigned_count += cc.present[i] ? 1 : 0;
    bool has_saved_peer = false;
    for (const auto& [k, sv] : g_saved_nations.by_key) {
        (void)sv;
        if (k != "host") {
            has_saved_peer = true;
            break;
        }
    }
    if (assigned_count >= 2 || has_saved_peer)
        g_had_rivals_peer = true;
    // H12-C2: allow 2p->1p evaluation once a rival peer has played or is reserved so sole remaining player cannot softlock.
    if (assigned_count == 0 || (assigned_count < 2 && !g_had_rivals_peer))
        return; // wait until at least host + 1 guest have assigned nations

    for (void* city : civ::all_cities()) {
        if (!city)
            continue;
        int owner = player_of_pol(civ::pol_of(city));
        if (owner >= 0 && owner < kMaxPlayers) {
            cc.total_cities[owner]++;
            if (!is_player_capital(city)) {
                cc.non_cap_cities[owner]++;
                cc.total_contestable++;
            }
        } else if (is_reserved_city(city)) {
            // RTS-06 / H12-C2: only the disconnected player's capital stays out of free NPC / contestable counts.
        } else {
            cc.free_npc_cities++;
            cc.total_contestable++;
        }
    }
    if (civ::a_ExpansionGet) {
        if (void* ex = skg::cdecl_call<void*>(civ::a_ExpansionGet); ex && skg::readable(ex, 0xB4)) {
            int32_t left = F<int32_t>(ex, 0xB0); // cCivExpansion::mSitesLeft (unspawned NPC cities)
            if (left > 0 && left <= 64)
                cc.expansion_sites_left = (int)left;
        }
    }
    if (cc.total_contestable > 0)
        g_ever_had_contestable = true;
    cc.allow_zero_contestable = (cc.expansion_sites_left == 0) &&
                                (g_ever_had_contestable || (now - g_civ_rivals_eval_start >= 45.0));

    // Keep Space Rivals updated with each guest's live Civ city count (clamped 1..3) for Civ -> Space handoff.
    for (uint8_t pid = 1; pid < kMaxPlayers; pid++) {
        if (!cc.present[pid])
            continue;
        uint16_t clamped = clamp_space_handoff_cities(cc.total_cities[pid]);
        g_last_city_counts[pid] = clamped;
        spacerivals::set_guest_civ_cities(pid, clamped);
    }

    int remaining = cc.expansion_sites_left > 0 ? cc.expansion_sites_left : 0;
    int need = cities_needed_to_win(cc.total_contestable + remaining);
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!cc.present[i])
            continue;
        rivals::PlayerProgress pr;
        pr.player_id = (uint8_t)i;
        pr.present = true;
        pr.primary = (float)cc.non_cap_cities[i];
        pr.secondary = cc.wealth[i]; // BUG-1594: money (matches rivals_logic.h PlayerProgress contract)
        pr.stat_a = (uint16_t)cc.total_cities[i];
        pr.stat_b = g_npc_rels.allied_count((uint8_t)i);
        pr.extra = (float)need; // BUG-1594: target non-capital cities needed to win
        rivals::set_player_progress((uint8_t)i, pr);
    }

    auto ev = evaluate_stage_win(cc);
    if (!ev.has_winner)
        return;

    const auto& race = rivals::race_state();
    // Report primary winner first, then any additional qualified players
    if (race.players[ev.winner].finish_rank == 0)
        rivals::report_stage_complete(ev.winner);
    for (int i = 0; i < kMaxPlayers; i++) {
        if (ev.qualified[i] && i != ev.winner && race.players[i].finish_rank == 0)
            rivals::report_stage_complete((uint8_t)i);
    }
    // H12-C2: in 2p->1p with no free NPC cities left (and expansion finished), unlock GameCiv_ShowPlanetWon even if race finish was already reported.
    if (assigned_count == 1 && !g_race_ended && cc.free_npc_cities == 0 && cc.expansion_sites_left == 0)
        hook_stage_race_end(ev.winner);
}

void host_sync_owners()
{
    if (!active() || !is_host())
        return;
    civ::g_city_owner.clear();
    for (void* city : civ::all_cities()) {
        if (!city)
            continue;
        int owner = player_of_pol(civ::pol_of(city));
        if (owner >= 0 && owner < kMaxPlayers)
            civ::g_city_owner[city] = (uint8_t)owner;
    }
}

float civ_money(void* civ)
{
    if (!civ || !skg::readable(civ, kCivWealth + 4))
        return 0.0f;
    float w = F<float>(civ, kCivWealth);
    return std::isfinite(w) && w > 0.0f ? w : 0.0f;
}

bool host_spend_civ_money(void* civ, float cost)
{
    if (!active() || !is_host() || !civ || !skg::readable(civ, kCivExpansionBudget + 4))
        return false;
    spend_direct_wealth(F<float>(civ, kCivWealth), F<float>(civ, kCivDomesticBudget),
                        F<float>(civ, kCivExpansionBudget), cost);
    int pid = player_of_pol(civ::pol_of(civ));
    if (pid >= 0 && pid < kMaxPlayers)
        g_nations[pid].wealth = F<float>(civ, kCivWealth);
    g_assign_dirty = true;
    return true;
}

bool host_charge_player(uint8_t pid, float amount)
{
    if (!active() || !is_host() || !std::isfinite(amount) || amount <= 0.0f)
        return false;
    void* c = civ_of_player(pid);
    if (!c || !skg::readable(c, kCivExpansionBudget + 4))
        return false;
    if (!deduct_direct_wealth(F<float>(c, kCivWealth), F<float>(c, kCivDomesticBudget),
                              F<float>(c, kCivExpansionBudget), amount))
        return false;
    g_nations[pid].wealth = F<float>(c, kCivWealth);
    g_assign_dirty = true;
    return true;
}

void host_credit_player(uint8_t pid, float amount)
{
    if (!active() || !is_host() || !std::isfinite(amount) || amount <= 0.0f)
        return;
    void* c = civ_of_player(pid);
    if (!c || !skg::readable(c, kCivWealth + 4))
        return;
    float& w = F<float>(c, kCivWealth);
    w = std::min(kGiftWealthLimit, w + amount);
    g_nations[pid].wealth = w;
    g_assign_dirty = true;
}

void host_mark_assign_dirty() { g_assign_dirty = true; }

void host_broadcast_assign_now()
{
    if (is_host() && active())
        host_broadcast_assign(now_s());
}

void host_finalize_sw_spend(uint8_t from, void* civ, float before_wealth, float cost)
{
    if (!active() || !is_host() || !civ || !skg::readable(civ, kCivExpansionBudget + 4))
        return;
    float target = finalize_superweapon_wealth(before_wealth, cost, F<float>(civ, kCivDomesticBudget),
                                               F<float>(civ, kCivExpansionBudget));
    F<float>(civ, kCivWealth) = target;
    if (from < kMaxPlayers && g_nations[from].assigned)
        g_nations[from].wealth = target;
    g_st.sw_spent++;
    host_broadcast_assign(now_s());
    if (H && M)
        H->log(M, SK_INFO,
               "civ_rivals: guest %u superweapon spend %.0f -> %.0f (cost=%.0f, sw_spent=%u, BUG-1563)",
               (unsigned)from, before_wealth, target, cost, g_st.sw_spent);
}

void host_notify_sw_fired(uint8_t pid, int sw_type)
{
    if (!active() || !is_host() || pid == 0 || pid >= kMaxPlayers || sw_type < 0 || sw_type > 11)
        return;
    net::Writer w;
    write_sw_ack(w, {(uint8_t)sw_type});
    rivals::send_faction_to(pid, rivals::Stage::Civ, kSkSwAck, w);
}

static void guest_start_sw_cooldown(int sw_type)
{
    if (!active() || !is_guest() || sw_type < 0 || sw_type > 11)
        return;
    void* mc = my_civ();
    if (!mc)
        return;
    ensure_guest_sw_tools(mc);
    if (skg::readable(mc, kCivSwTimers + 8)) {
        uint32_t tb = F<uint32_t>(mc, kCivSwTimers);
        uint32_t te = F<uint32_t>(mc, kCivSwTimers + 4);
        if (sw_vec_valid(tb, te, kSwTimersMinBytes)) {
            void* tp = (void*)(uintptr_t)(tb + (uint32_t)sw_type * 32u);
            if (skg::readable(tp, 32)) {
                uint32_t clock_fn = F<uint32_t>(tp, 0x1C);
                if (clock_fn) {
                    uint64_t now_ticks = skg::cdecl_call<uint64_t>((uintptr_t)clock_fn);
                    F<uint64_t>(tp, 0x08) = 0;
                    F<uint64_t>(tp, 0x10) = now_ticks;
                    F<uint8_t>(tp, 0x18) = 1;
                }
            }
        }
    }
    if (is_global_superweapon(sw_type) && skg::readable(mc, 0x4CD))
        F<uint8_t>(mc, 0x4CC) = 1;
}

void record_sw_refused_funds() { g_st.sw_refused_funds++; }

// VER-GAME-01: Undo callback for game::swap_open on Win32 SEH unwind. Compares pointer identity only
// (never dereferences the unwound stack SwToolsBorrow*) and erases it from g_active_sw_borrows.
static void swap_undo_sw_borrow_entry(void* p, uintptr_t)
{
    auto* target = static_cast<SwToolsBorrow*>(p);
    auto it = std::find_if(g_active_sw_borrows.begin(), g_active_sw_borrows.end(),
                           [target](const auto& entry) { return entry.first == target; });
    if (it != g_active_sw_borrows.end())
        g_active_sw_borrows.erase(it);
}

SwToolsBorrow::SwToolsBorrow(void* target_civ)
{
    if (!target_civ || !active())
        return;
    if (!is_host() && !g_fix_civ_guest_sw)
        return;
    void* host_civ = orig_player_civ();
    if (!host_civ || host_civ == target_civ)
        return;
    if (!skg::readable(target_civ, kCivSwTimers + 12) || !skg::readable(host_civ, kCivSwTimers + 12))
        return;
    ensure_civ_dtor_hook(host_civ);
    civ = target_civ;
    uint32_t t0 = F<uint32_t>(target_civ, kCivSwTools);
    uint32_t t1 = F<uint32_t>(target_civ, kCivSwTools + 4);
    uint32_t h0 = F<uint32_t>(host_civ, kCivSwTools);
    uint32_t h1 = F<uint32_t>(host_civ, kCivSwTools + 4);
    uint32_t h2 = F<uint32_t>(host_civ, kCivSwTools + 8);
    if (sw_borrow_needed(false, t0, t1, h0, h1, kSwToolsMinBytes)) {
        saved[0] = t0;
        saved[1] = t1;
        saved[2] = F<uint32_t>(target_civ, kCivSwTools + 8);
        mark = game::swap_open(game::swap_undo_u32, (uint8_t*)target_civ + kCivSwTools, saved[0], "civ_rivals: sw tools[0]");
        game::swap_open(game::swap_undo_u32, (uint8_t*)target_civ + kCivSwTools + 4, saved[1], "civ_rivals: sw tools[1]");
        game::swap_open(game::swap_undo_u32, (uint8_t*)target_civ + kCivSwTools + 8, saved[2], "civ_rivals: sw tools[2]");
        F<uint32_t>(target_civ, kCivSwTools) = h0;
        F<uint32_t>(target_civ, kCivSwTools + 4) = h1;
        F<uint32_t>(target_civ, kCivSwTools + 8) = h2;
        active_borrow = true;
    }
    uint32_t tm0 = F<uint32_t>(target_civ, kCivSwTimers);
    uint32_t tm1 = F<uint32_t>(target_civ, kCivSwTimers + 4);
    uint32_t hm0 = F<uint32_t>(host_civ, kCivSwTimers);
    uint32_t hm1 = F<uint32_t>(host_civ, kCivSwTimers + 4);
    if (sw_borrow_needed(false, tm0, tm1, hm0, hm1, kSwTimersMinBytes)) {
        if (uint32_t iso = get_isolated_sw_timers(target_civ, host_civ)) {
            saved_timers[0] = tm0;
            saved_timers[1] = tm1;
            saved_timers[2] = F<uint32_t>(target_civ, kCivSwTimers + 8);
            mark_timers = game::swap_open(game::swap_undo_u32, (uint8_t*)target_civ + kCivSwTimers, saved_timers[0],
                                          "civ_rivals: sw timers[0]");
            game::swap_open(game::swap_undo_u32, (uint8_t*)target_civ + kCivSwTimers + 4, saved_timers[1],
                            "civ_rivals: sw timers[1]");
            game::swap_open(game::swap_undo_u32, (uint8_t*)target_civ + kCivSwTimers + 8, saved_timers[2],
                            "civ_rivals: sw timers[2]");
            F<uint32_t>(target_civ, kCivSwTimers) = iso;
            F<uint32_t>(target_civ, kCivSwTimers + 4) = iso + (uint32_t)kSwTimersMinBytes;
            F<uint32_t>(target_civ, kCivSwTimers + 8) = iso + (uint32_t)kSwTimersMinBytes;
            active_timers_borrow = true;
        }
    }
    if (active_borrow || active_timers_borrow) {
        g_active_sw_borrows.push_back({this, host_civ});
        game::swap_open(swap_undo_sw_borrow_entry, this, 0, "civ_rivals: sw borrow reg");
    }
}

SwToolsBorrow::~SwToolsBorrow()
{
    if (active_borrow || active_timers_borrow) {
        auto it = std::find_if(g_active_sw_borrows.begin(), g_active_sw_borrows.end(),
                               [this](const auto& p) { return p.first == this; });
        if (it != g_active_sw_borrows.end())
            g_active_sw_borrows.erase(it);
    }
    if (active_timers_borrow) {
        if (civ && skg::readable(civ, kCivSwTimers + 12)) {
            F<uint32_t>(civ, kCivSwTimers) = saved_timers[0];
            F<uint32_t>(civ, kCivSwTimers + 4) = saved_timers[1];
            F<uint32_t>(civ, kCivSwTimers + 8) = saved_timers[2];
        }
        game::swap_close(mark_timers, 4); // 3 timer slots + 1 g_active_sw_borrows registration
    }
    if (active_borrow) {
        if (civ && skg::readable(civ, kCivSwTools + 12)) {
            F<uint32_t>(civ, kCivSwTools) = saved[0];
            F<uint32_t>(civ, kCivSwTools + 4) = saved[1];
            F<uint32_t>(civ, kCivSwTools + 8) = saved[2];
        }
        game::swap_close(mark, active_timers_borrow ? 3 : 4);
    }
}

// ---- R7 & War/Neutral/Ally enforcement ----
bool block_advance_to_space()
{
    if (!active())
        return false;
    return is_guest() || !g_transition_ready || rivals::is_catchup_active() || rivals::draft_state().active;
}

void on_guest_diplo_dervish(void* city, uint32_t caster_pol, float duration_s)
{
    if (!active() || !is_host() || !city || !caster_pol || caster_pol == 0xFFFFFFFFu)
        return;
    uint32_t target_pol = civ::pol_of(city);
    if (!target_pol || target_pol == 0xFFFFFFFFu || target_pol == caster_pol)
        return;
    if (player_of_pol(target_pol) >= 0)
        return; // PvP relations are governed by rivals::relation
    float dur = (std::isfinite(duration_s) && duration_s > 0.0f) ? std::clamp(duration_s, 1.0f, 300.0f) : 90.0f;
    // Do NOT inject a permanent kRelDelta via rel_set_bidir / g_npc_rels.set(dirty=true): record the timed
    // floor in g_diplo_dervish_until so h_RelCalcAbs floors both directions for `dur` seconds and expires cleanly.
    g_diplo_dervish_until[{target_pol, caster_pol}] = now_s() + (double)dur;
    if (void* mgr = rel_mgr(); mgr && a_RelCalc) {
        (void)thiscall<float>(a_RelCalc, mgr, target_pol, caster_pol, 0);
        (void)thiscall<float>(a_RelCalc, mgr, caster_pol, target_pol, 0);
    }
    g_npcrel_dirty = true;
}

bool is_pos_in_protected_capital(const net::Vec3& pos, uint8_t victim_pid, uint32_t victim_pol, bool* out_reserved)
{
    if (out_reserved)
        *out_reserved = false;
    if (!active())
        return false;
    Vec3 vp = to_vec3(pos);
    if (!finite_vec3(vp))
        return false;
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!g_nations[i].assigned)
            continue;
        if (victim_pid < kMaxPlayers && i != (int)victim_pid)
            continue;
        if (victim_pid >= kMaxPlayers && victim_pol && g_nations[i].pol_id != victim_pol)
            continue;
        if (dist3(vp, g_nations[i].cap_pos) <= kCapitalSwProtectRadius)
            return true;
    }
    if (is_host() && g_fix_civ_rejoin_nation && victim_pol && victim_pol != 0xFFFFFFFFu &&
        g_saved_nations.is_reserved_pol(victim_pol)) {
        for (const auto& [k, sv] : g_saved_nations.by_key) {
            (void)k;
            if (sv.pol_id == victim_pol && dist3(vp, sv.cap_pos) <= kCapitalSwProtectRadius) {
                if (out_reserved)
                    *out_reserved = true;
                return true;
            }
        }
    }
    return false;
}

bool block_geyser_takeover(uint32_t attacker_pol, void* node)
{
    if (!active() || !node || !attacker_pol || attacker_pol == 0xFFFFFFFFu)
        return false;
    uint32_t owner_pol = civ::pol_of(node);
    if (!owner_pol || owner_pol == 0xFFFFFFFFu || owner_pol == attacker_pol)
        return false;
    int apid = player_of_pol(attacker_pol);
    int opid = player_of_pol(owner_pol);
    bool owner_reserved = (opid < 0) && is_host() && g_fix_civ_rejoin_nation && g_saved_nations.is_reserved_pol(owner_pol);
    bool war = (apid >= 0 && apid < kMaxPlayers && opid >= 0 && opid < kMaxPlayers && apid != opid)
                   ? rivals::at_war((uint8_t)apid, (uint8_t)opid)
                   : false;
    if (geyser_hostile_takeover_blocked(apid, opid, war, owner_reserved)) {
        g_st.pvp_blocked++;
        return true;
    }
    return false;
}

void apply_buy_city_diplo(uint32_t owner_pol, uint32_t buyer_pol, uint32_t event_id, float scale)
{
    if (!is_host() || !owner_pol || !buyer_pol || owner_pol == buyer_pol || owner_pol == 0xFFFFFFFFu ||
        buyer_pol == 0xFFFFFFFFu || !event_id || !a_RelApply)
        return;
    if (void* mgr = rel_mgr())
        thiscall<float>(a_RelApply, mgr, owner_pol, buyer_pol, event_id, scale);
}

CombatGate damage_gate(uint8_t attacker_pid, uint8_t victim_pid, bool is_capital, int dmg_type, bool victim_reserved)
{
    if (!active())
        return CombatGate::Pass;
    // RTS-06: protect disconnected players' frozen cities in g_saved_nations from player damage and capital superweapons.
    if (victim_reserved && victim_pid >= kMaxPlayers) {
        if (attacker_pid < kMaxPlayers) {
            g_st.pvp_blocked++;
            return CombatGate::Block;
        }
        if (is_capital && is_capital_blocked_sw_damage_type(dmg_type)) {
            g_st.pvp_blocked++;
            g_st.sw_blocked++;
            return CombatGate::Block;
        }
    }
    bool war = (attacker_pid < kMaxPlayers && victim_pid < kMaxPlayers) ? rivals::at_war(attacker_pid, victim_pid) : false;
    CombatGate g = pvp_damage_gate(attacker_pid, victim_pid, war, is_capital, dmg_type);
    if (g == CombatGate::Allow)
        g_st.pvp_allowed++;
    else if (g == CombatGate::Block) {
        g_st.pvp_blocked++;
        if (is_capital && is_capital_blocked_sw_damage_type(dmg_type))
            g_st.sw_blocked++;
    }
    return g;
}

bool block_attack_order(uint8_t actor_pid, void* target)
{
    if (!active() || !target || actor_pid >= kMaxPlayers)
        return false;
    if (game::noun_id(target) == civ::kNodeNoun) {
        uint32_t apol = g_nations[actor_pid].assigned ? g_nations[actor_pid].pol_id : 0u;
        return apol ? block_geyser_takeover(apol, target) : false;
    }
    uint32_t tpol = civ::pol_of(target);
    int vic_pid = player_of_pol(tpol);
    if (vic_pid < 0) {
        // RTS-06 / H12-C2: block attack orders only against disconnected players' frozen capitals,
        // leaving their non-capital cities contestable.
        if (is_host() && g_fix_civ_rejoin_nation && tpol && tpol != 0xFFFFFFFFu && g_saved_nations.is_reserved_pol(tpol)) {
            net::Vec3 tp{};
            if (is_reserved_city(target) ||
                (game::object_position(target, tp) && g_saved_nations.is_reserved_capital_pos(to_vec3(tp)))) {
                g_st.pvp_blocked++;
                return true;
            }
        }
        return false;
    }
    if (vic_pid >= kMaxPlayers || vic_pid == (int)actor_pid)
        return false;
    if (!rivals::at_war(actor_pid, (uint8_t)vic_pid)) {
        g_st.pvp_blocked++;
        return true;
    }
    return false;
}

void notify_attack_blocked(uint8_t actor_pid, void* target)
{
    if (!active() || !target || !C.sess)
        return;
    double now = now_s();
    int vic_pid = player_of_pol(civ::pol_of(target));
    // Only the host can reject an order against a reserved offline capital or geyser.
    // Its owner has no active player ID, so the guest cannot explain the rejection locally.
    if (vic_pid < 0 && is_host()) {
        if (const char* key = offline_order_notice(g_next_offline_order_notice, actor_pid, now)) {
            if (actor_pid != my_id()) {
                net::Writer w;
                w.str8(key);
                C.sess->send_reliable_to(actor_pid, net::MSG_NOTICE, w);
            } else if (C.feed) {
                C.feed(i18n::tr(key));
            }
        }
        return;
    }
    if (actor_pid != my_id() || !C.feed || now - g_last_attack_block_notice < 4.0 ||
        vic_pid < 0 || vic_pid >= kMaxPlayers || vic_pid == (int)actor_pid)
        return;
    rivals::Relation rel = rivals::relation(actor_pid, (uint8_t)vic_pid);
    if (rel == rivals::Relation::War)
        return;
    g_last_attack_block_notice = now;
    std::string nm = C.sess->name_of((uint8_t)vic_pid);
    char buf[220];
    if (rel == rivals::Relation::Ally) {
        snprintf(buf, sizeof buf,
                 i18n::tr("Rivals: you are Allied with %s. Break the alliance (F9 -> Rivals) before attacking."),
                 nm.c_str());
    } else {
        snprintf(buf, sizeof buf,
                 i18n::tr("Rivals: you are Neutral with %s. Declare war (F9 -> Rivals) to attack."),
                 nm.c_str());
    }
    C.feed(buf);
}

static void clear_pending_capture_flags(void* city)
{
    // Clear cCity +0x2E0..+0x2E6 capture flags (docs/re/civ.md#civ-wsync-owners)
    if (city && skg::readable(city, 0x2E8))
        memset((uint8_t*)city + 0x2E0, 0, 7);
    if (city && civ::a_SetCapture)
        thiscall<void>(civ::a_SetCapture, city, 0xFFFFFFFFu, 0.0f);
}

bool block_capture(void* city, uint32_t new_pol)
{
    if (!active() || !city)
        return false;
    int att_pid = player_of_pol(new_pol);
    int def_pid = player_of_pol(civ::pol_of(city));
    bool is_cap = is_player_capital(city);
    bool reserved_offline = (def_pid < 0) && is_reserved_city(city);
    bool war = (att_pid >= 0 && def_pid >= 0) ? rivals::at_war((uint8_t)att_pid, (uint8_t)def_pid) : false;
    uint8_t a = att_pid >= 0 ? (uint8_t)att_pid : 0xFF;
    uint8_t d = def_pid >= 0 ? (uint8_t)def_pid : 0xFF;
    if (reserved_offline || city_capture_blocked(a, d, war, is_cap)) {
        clear_pending_capture_flags(city);
        g_st.cap_blocked++;
        if (H && M)
            H->log(M, SK_INFO,
                   "civ_rivals: blocked capture of city %p (capital=%d reserved=%d att=%d def=%d war=%d, BUG-1549/RTS-06)",
                   city, (int)is_cap, (int)reserved_offline, att_pid, def_pid, (int)war);
        return true;
    }
    return false;
}

bool block_capture_damage(void* city, uint8_t attacker_pid, uint32_t attacker_pol)
{
    if (!active() || !city)
        return false;
    int ap = attacker_pid < kMaxPlayers ? (int)attacker_pid : player_of_pol(attacker_pol);
    int dp = player_of_pol(civ::pol_of(city));
    bool is_cap = is_player_capital(city);
    bool reserved_offline = (dp < 0) && is_reserved_city(city);
    bool war = (ap >= 0 && dp >= 0) ? rivals::at_war((uint8_t)ap, (uint8_t)dp) : false;
    if (reserved_offline || city_capture_blocked(ap >= 0 ? (uint8_t)ap : 0xFF, dp >= 0 ? (uint8_t)dp : 0xFF, war, is_cap)) {
        if ((is_cap || reserved_offline) && civ::a_SetCapture)
            thiscall<void>(civ::a_SetCapture, city, 0xFFFFFFFFu, 0.0f);
        g_st.cap_blocked++;
        return true;
    }
    return false;
}

bool block_convert(void* city, uint32_t converter_pol)
{
    if (!active() || !city)
        return false;
    int ap = player_of_pol(converter_pol);
    int dp = player_of_pol(civ::pol_of(city));
    bool is_cap = is_player_capital(city);
    bool reserved_offline = (dp < 0) && is_reserved_city(city);
    bool war = (ap >= 0 && dp >= 0) ? rivals::at_war((uint8_t)ap, (uint8_t)dp) : false;
    if (reserved_offline || city_capture_blocked(ap >= 0 ? (uint8_t)ap : 0xFF, dp >= 0 ? (uint8_t)dp : 0xFF, war, is_cap)) {
        g_st.conv_blocked++;
        return true;
    }
    return false;
}

bool is_city_sw_fx_protected(void* city, uint32_t attacker_pol)
{
    if (!active() || !city)
        return false;
    int ap = player_of_pol(attacker_pol);
    int dp = player_of_pol(civ::pol_of(city));
    bool is_cap = is_player_capital(city);
    bool reserved_offline = (dp < 0) && is_reserved_city(city);
    bool war = (ap >= 0 && dp >= 0) ? rivals::at_war((uint8_t)ap, (uint8_t)dp) : false;
    uint8_t a = ap >= 0 ? (uint8_t)ap : 0xFF;
    uint8_t d = dp >= 0 ? (uint8_t)dp : 0xFF;
    return reserved_offline || city_capture_blocked(a, d, war, is_cap);
}

void note_vehicle_spawned(void* city)
{
    if (!active() || !is_host() || !city)
        return;
    int pid = player_of_pol(civ::pol_of(city));
    if (pid >= 0 && pid < kMaxPlayers && g_nations[pid].assigned) {
        g_extra_spec_vehs[pid]++;
        g_spec_pick_locked[pid] = true;
        std::string pkey = !g_slot_key[pid].empty() ? g_slot_key[pid] : (pid == 0 ? std::string("host") : player_stable_key((uint8_t)pid));
        if (!pkey.empty()) {
            g_key_extra_vehs[pkey] = g_extra_spec_vehs[pid];
            if (g_fix_civ_rejoin_nation)
                g_saved_nations.remember(pkey, g_nations[pid].pol_id, g_nations[pid].cap_pos,
                                         g_nations[pid].cap_specialty, g_spec_picked_once[pid], true);
        }
        g_assign_dirty = true;
    }
}

bool block_superweapon(uint8_t attacker_pid, int sw_type, const float* target)
{
    if (!active())
        return false;
    bool has_t = target != nullptr;
    Vec3 pt = has_t ? Vec3{target[0], target[1], target[2]} : Vec3{};
    uint8_t prot_owner = 255;
    uint32_t attacker_pol = (attacker_pid < kMaxPlayers && g_nations[attacker_pid].assigned) ? g_nations[attacker_pid].pol_id : 0u;
    bool blocked = superweapon_blocked_by_capital(attacker_pid, sw_type, has_t, pt, g_nations, &prot_owner);
    if (!blocked && is_host() && g_fix_civ_rejoin_nation)
        blocked = superweapon_blocked_by_reserved_capital(attacker_pol, sw_type, has_t, pt, g_saved_nations);
    if (blocked) {
        g_st.sw_blocked++;
        // RTS-14: local feed notice only (never global C.notice broadcast to all players);
        // host_superweapon_request sends targeted MSG_NOTICE to remote guest callers separately.
        if (attacker_pid == my_id() && C.feed)
            C.feed(i18n::tr("Superweapons cannot target a rival's capital!"));
        if (H && M)
            H->log(M, SK_INFO,
                   "civ_rivals: blocked superweapon type=%d by player %u targeting player %u's capital (BUG-1549/RTS-06)",
                   sw_type, (unsigned)attacker_pid, (unsigned)prot_owner);
        return true;
    }
    return false;
}

void on_city_captured(void* city, uint32_t new_pol)
{
    if (!active() || !is_host() || !city)
        return;
    int old_pid = -1;
    if (auto it = civ::g_city_owner.find(city); it != civ::g_city_owner.end() && it->second < kMaxPlayers)
        old_pid = it->second;
    int new_pid = player_of_pol(new_pol);
    if (new_pid >= 0 && new_pid < kMaxPlayers) {
        civ::g_city_owner[city] = (uint8_t)new_pid;
        if (old_pid >= 0 && old_pid != new_pid) {
            g_st.war_captures++;
            if (g_war_captured_from.insert({(uint8_t)new_pid, (uint8_t)old_pid}).second)
                rivals::add_chronicle_points((uint8_t)new_pid, rivals::kPtsNpcFaction, "war city capture");
        } else if (old_pid < 0) {
            rivals::grant_influence((uint8_t)new_pid, kCaptureInfluenceGain, "city subjugated");
            rivals::add_chronicle_points((uint8_t)new_pid, rivals::kPtsNpcFaction, "npc city subjugated");
        }
        // BUG-1557: record guest's Civ outcome specialty (cCity +0x29C capture type: 0=Mil, 1=Rel, 2=Eco)
        if (new_pid > 0) {
            int cap_type = skg::readable(city, 0x29C + 4) ? F<int>(city, 0x29C) : -1;
            if (cap_type < 0 || cap_type > 2) {
                void* nc = civ_of_player((uint8_t)new_pid);
                auto ncs = nc ? civ::vec_of((uint8_t*)nc + civ::kCivCities) : std::vector<void*>{};
                if (!ncs.empty() && skg::readable(ncs[0], civ::kCitySpecialty + 4))
                    cap_type = F<int>(ncs[0], civ::kCitySpecialty);
                else if (skg::readable(city, civ::kCitySpecialty + 4))
                    cap_type = F<int>(city, civ::kCitySpecialty);
            }
            uint8_t hist_spec = history::native_city_spec_to_history(cap_type);
            if (hist_spec != history::kCivSpecNone)
                history::record_civ_outcome((uint8_t)new_pid, hist_spec);
            if (skg::readable(city, civ::kCitySpecialty + 4))
                ensure_civ_vehicle_designs(civ_of_player((uint8_t)new_pid), (uint8_t)new_pid,
                                           F<int>(city, civ::kCitySpecialty));
            // BUG-1688 / BUG-1781 (CIV-04): refresh Guest superweapon unlocks when pol already flipped (cinematic captures
            // defer refresh to h_CityChangeOwner after mCities is updated).
            if (civ::pol_of(city) == new_pol) {
                if (void* nc = civ_of_player((uint8_t)new_pid); nc && a_CivRefreshUnlocks)
                    thiscall<void>(a_CivRefreshUnlocks, nc);
            }
        }
        double now = now_s();
        auto tkey = std::make_pair(city, (uint8_t)new_pid);
        auto tit = g_capture_toast_at.find(tkey);
        if (tit == g_capture_toast_at.end() || now - tit->second >= 15.0) {
            g_capture_toast_at[tkey] = now;
            if (C.feed && C.sess) {
                char b[160];
                snprintf(b, sizeof b, i18n::tr("%s captured a city"),
                         C.sess->name_of((uint8_t)new_pid).c_str());
                C.feed(b);
            }
        }
    } else {
        civ::g_city_owner.erase(city);
    }
    host_push_guest_civ_cities();
    g_assign_dirty = true;
}

void on_allied_trade(uint8_t a, uint8_t b, int gain)
{
    if (!active() || !is_host() || gain <= 0 || a >= kMaxPlayers || b >= kMaxPlayers || !rivals::allied(a, b))
        return;
    float half = (float)gain * 0.5f;
    host_credit_player(a, half);
    host_credit_player(b, half);
    // BUG-1781 (CIV-05): cap allied trade Influence per player to at most +5 per 30 s window.
    double now = now_s();
    if (allied_trade_grants_influence(now, g_last_allied_trade_inf_at[a])) {
        g_last_allied_trade_inf_at[a] = now;
        rivals::grant_influence(a, kTradeInfluenceGain, "allied trade");
        g_st.inf_trade++;
    }
    if (allied_trade_grants_influence(now, g_last_allied_trade_inf_at[b])) {
        g_last_allied_trade_inf_at[b] = now;
        rivals::grant_influence(b, kTradeInfluenceGain, "allied trade");
        g_st.inf_trade++;
    }
    g_st.allied_trades++;
}

std::vector<void*> all_player_vehicles()
{
    std::vector<void*> out;
    if (!active() || !civ::nm())
        return out;
    std::unordered_set<void*> civ_vehs;
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!g_nations[i].assigned)
            continue;
        if (void* c = civ_by_pol(g_nations[i].pol_id)) {
            for (void* v : civ::vec_of((uint8_t*)c + 0xB0))
                civ_vehs.insert(v);
        }
    }
    for (void* v : civ::all_vehicles())
        if (civ_vehs.count(v))
            out.push_back(v);
    return out;
}

// ---- Alliance gift transfer (SK_GIFT) ----
static bool g_gift_limit_fix = true;
COOP_FIX("rivals.civ_gift_limit", "BUG-1958", g_gift_limit_fix,
         "civ: refuse a gift that cannot be credited to the other nation in full");
static std::string host_apply_gift(uint8_t from, const GiftMsg& g)
{
    if (!active() || !is_host())
        return "not host in Civ Rivals";
    void* src = civ_of_player(from);
    void* dst = civ_of_player(g.target_pid);
    if (!src || !dst) {
        g_st.gifts_rejected++;
        return "player nation not assigned";
    }
    float sw = F<float>(src, kCivWealth);
    if (!can_send_gift(from, g.target_pid, rivals::allied(from, g.target_pid), g.kind, g.amount, sw)) {
        g_st.gifts_rejected++;
        return !rivals::allied(from, g.target_pid) ? "not allied" : "insufficient funds or invalid amount";
    }
    if (g_gift_limit_fix && !gift_credit_fits(F<float>(dst, kCivWealth), g.amount)) {
        g_st.gifts_rejected++;
        return "gift exceeds recipient balance limit";
    }
    F<float>(src, kCivWealth) = sw - g.amount;
    F<float>(dst, kCivWealth) = std::min(kGiftWealthLimit, F<float>(dst, kCivWealth) + g.amount);
    g_nations[from].wealth = F<float>(src, kCivWealth);
    g_nations[g.target_pid].wealth = F<float>(dst, kCivWealth);
    g_st.gifts_done++;
    if (g.kind == GiftKind::Spice)
        g_st.spice_gifts++;
    // BUG-1723 / GD-38: enforce minimum gift size (>= 500), per-sender 30 s cooldown, and 180 s reciprocal suppression.
    double now = now_s();
    if (from < kMaxPlayers && g.target_pid < kMaxPlayers) {
        if (gift_grants_influence(g.amount, now, g_last_gift_inf_at[from],
                                  g_last_gift_pair_at[g.target_pid][from])) {
            g_last_gift_inf_at[from] = now;
            rivals::grant_influence(from, 5, "alliance gift");
        }
        g_last_gift_pair_at[from][g.target_pid] = now;
    }
    host_broadcast_assign(now);
    if (C.sess) {
        char b[180];
        snprintf(b, sizeof b,
                 i18n::tr("%s sent %.0f %s to ally %s"),
                 C.sess->name_of(from).c_str(), g.amount,
                 g.kind == GiftKind::Spice ? i18n::tr("spice value")
                                           : i18n::tr("Sporebucks"),
                 C.sess->name_of(g.target_pid).c_str());
        notify_pair(from, g.target_pid, b);
    }
    return "";
}

static std::string request_gift(uint8_t target_pid, GiftKind kind, float amount)
{
    if (!active())
        return "Civ Rivals not active";
    GiftMsg g{target_pid, kind, amount};
    if (is_host())
        return host_apply_gift(0, g);
    if (is_guest()) {
        net::Writer w;
        write_gift(w, g);
        if (!rivals::send_faction_to(0, rivals::Stage::Civ, wire::rivals_faction::SK_GIFT, w))
            return "host does not support MSG_RIVALS_FACTION";
        g_st.gifts_sent++;
        return "";
    }
    return "not connected";
}

// ---- BUG-1590 / GD-37: One-time Civ Rivals starting specialty choice (Host & Guest, 1 city, <=120 s, 0 extra vehs) ----
bool can_pick_my_specialty()
{
    if (!g_fix_civ_spec_pick || !active())
        return false;
    uint8_t me = my_id();
    if (me >= kMaxPlayers || !g_nations[me].assigned)
        return false;
    // BUG-2031: On Guest, obey authoritative Host can_pick_spec flag synced via SK_ASSIGN tail 0x50.
    if (is_guest() && g_nations[me].has_can_pick_spec && !g_nations[me].can_pick_spec)
        return false;
    if (g_spec_pick_locked[me])
        return false;
    void* mc = civ_by_pol(g_nations[me].pol_id);
    if (!mc)
        return false;
    int cities = (int)civ::vec_of((uint8_t*)mc + civ::kCivCities).size();
    std::string pkey = !g_slot_key[me].empty() ? g_slot_key[me] : (me == 0 ? std::string("host") : player_stable_key(me));
    bool already = g_spec_picked_once[me] ||
                   (is_host() && g_fix_civ_rejoin_nation && !pkey.empty() && g_saved_nations.specialty_locked(pkey));
    double elapsed = (g_takeover_at[me] >= 0.0) ? std::max(0.0, now_s() - g_takeover_at[me]) : 0.0;
    return can_pick_starting_specialty(true, cities, kCitySpecMilitary, already, elapsed, g_extra_spec_vehs[me]);
}

static std::string host_apply_spec_pick(uint8_t pid, int target_spec)
{
    if (!g_fix_civ_spec_pick || !active() || !is_host())
        return "not host in Civ Rivals";
    if (pid >= kMaxPlayers || !g_nations[pid].assigned)
        return "player nation not assigned";
    if (!valid_native_specialty(target_spec))
        return "invalid specialty";
    void* gc = civ_by_pol(g_nations[pid].pol_id);
    if (!gc)
        return "player nation not found";
    auto cs = civ::vec_of((uint8_t*)gc + civ::kCivCities);
    std::string pkey = !g_slot_key[pid].empty() ? g_slot_key[pid] : (pid == 0 ? std::string("host") : player_stable_key(pid));
    bool already = g_spec_picked_once[pid] || g_spec_pick_locked[pid] ||
                   (g_fix_civ_rejoin_nation && !pkey.empty() && g_saved_nations.specialty_locked(pkey));
    double elapsed = (g_takeover_at[pid] >= 0.0) ? std::max(0.0, now_s() - g_takeover_at[pid]) : 0.0;
    if (!can_pick_starting_specialty(true, (int)cs.size(), target_spec, already, elapsed, g_extra_spec_vehs[pid])) {
        if (already)
            return i18n::tr("Starting specialty can only be changed once per Civ match");
        if (cs.size() != 1)
            return i18n::tr("Cannot change starting specialty after capturing another city");
        if (elapsed > kStartingSpecPickWindow)
            return i18n::tr("Starting specialty window (120 s) has expired");
        return i18n::tr("Cannot change starting specialty after buying extra vehicles");
    }
    int old_spec = skg::readable(cs[0], civ::kCitySpecialty + 4) ? F<int>(cs[0], civ::kCitySpecialty) : -1;
    apply_city_specialty(cs[0], gc, target_spec);
    ensure_civ_vehicle_designs(gc, pid, target_spec);
    g_nations[pid].cap_specialty = (int8_t)target_spec;
    g_spec_picked_once[pid] = true;
    g_spec_pick_locked[pid] = true;
    if (g_fix_civ_rejoin_nation && !pkey.empty())
        g_saved_nations.remember(pkey, g_nations[pid].pol_id, g_nations[pid].cap_pos, (int8_t)target_spec, true, true);
    uint8_t hist_spec = history::native_city_spec_to_history(target_spec);
    if (hist_spec != history::kCivSpecNone)
        history::set_civ_start_specialty(pid, hist_spec);
    g_st.spec_picked++;
    if (old_spec != target_spec)
        g_st.spec_converted++;
    g_designs_dirty = true;
    host_broadcast_assign(now_s());
    if (H && M)
        H->log(M, SK_INFO, "civ_rivals: player %u (%s) picked starting specialty %d -> %d (%s, BUG-1590/GD-37)",
               (unsigned)pid, C.sess ? C.sess->name_of(pid).c_str() : "?", old_spec, target_spec,
               civ_specialty_name(target_spec));
    if (C.notice && C.sess) {
        char b[160];
        snprintf(b, sizeof b, "%s: %s (%s)", C.sess->name_of(pid).c_str(),
                 i18n::tr("starting specialty"),
                 i18n::tr(civ_specialty_name(target_spec), civ_specialty_name_ru(target_spec)));
        C.notice(b);
    }
    return "";
}

std::string request_spec_pick(int target_spec)
{
    if (!g_fix_civ_spec_pick)
        return "disabled by rivals.civ_spec_pick";
    if (!active())
        return "Civ Rivals not active";
    if (!valid_native_specialty(target_spec))
        return "invalid specialty";
    if (is_host())
        return host_apply_spec_pick(0, target_spec);
    if (!is_guest())
        return "not connected";
    if (!can_pick_my_specialty()) {
        uint8_t me = my_id();
        if (me < kMaxPlayers && g_spec_picked_once[me])
            return i18n::tr("Starting specialty can only be changed once per Civ match");
        return i18n::tr("Cannot change starting specialty after capturing another city");
    }
    net::Writer w;
    write_spec_pick(w, {(uint8_t)target_spec});
    if (!rivals::send_faction_to(0, rivals::Stage::Civ, kSkSpecPick, w))
        return "host does not support MSG_RIVALS_FACTION";
    uint8_t me = my_id();
    if (me < kMaxPlayers)
        g_spec_picked_once[me] = true;
    return "";
}

bool on_tribe_card_picked(uint8_t pid, uint32_t tribe_card)
{
    if (!g_fix_civ_spec_pick || !active() || !is_host() || pid == 0 || pid >= kMaxPlayers)
        return false;
    int pref_h = history::civ_spec_for_tribe_card(tribe_card);
    if (pref_h < 0)
        return false;
    int want_native = history::history_spec_to_native_city((uint8_t)(pref_h + 1));
    if (!valid_native_specialty(want_native))
        return false;
    return host_apply_spec_pick(pid, want_native).empty();
}

// ---- MSG_RIVALS_FACTION (Stage::Civ) handler ----
static void on_faction_msg(uint8_t from, uint8_t subkind, net::Reader& r)
{
    if (!g_fix_rivals_civ)
        return;
    using namespace wire::rivals_faction;
    if (subkind == SK_ASSIGN) {
        if (!is_guest() || from != 0)
            return;
        std::array<PlayerNation, kMaxPlayers> parsed{};
        if (!read_assign(r, parsed))
            return;
        uint8_t me = my_id();
        if (me < kMaxPlayers && parsed[me].assigned) {
            if (g_takeover_at[me] < 0.0)
                g_takeover_at[me] = now_s();
            if (parsed[me].has_can_pick_spec && !parsed[me].can_pick_spec)
                g_spec_pick_locked[me] = true;
        }
        g_nations = parsed;
        g_st.assign_rx++;
        apply_guest_perspective(true);
        guest_sync_player_diplomacy(now_s(), true);
        return;
    }
    if (subkind == SK_NPC_RELS) {
        if (!is_guest() || from != 0)
            return;
        uint8_t tpid = 255;
        std::vector<std::pair<uint32_t, float>> rows;
        if (!read_npc_rels(r, tpid, rows) || tpid != my_id())
            return;
        g_guest_npc_rels.clear();
        uint32_t my_pol = guest_my_pol();
        for (const auto& [npc_pol, score] : rows) {
            g_guest_npc_rels[npc_pol] = score;
            if (my_pol)
                rel_set_bidir(npc_pol, my_pol, score);
        }
        g_st.npcrel_rx++;
        return;
    }
    if (subkind == SK_GIFT) {
        if (!is_host() || from == 0 || from >= kMaxPlayers)
            return;
        GiftMsg g;
        if (!read_gift(r, g))
            return;
        if (host_civ_rivals_away()) {
            // BUG-1781 (CIV-11): debit cached wealth across away-queued spends so players cannot double-spend.
            if (g_away_gifts.size() < 64 && g_nations[from].assigned && g_nations[g.target_pid].assigned &&
                from != g.target_pid && debit_cached_wealth(g_nations[from].wealth, g.amount))
                g_away_gifts.push_back({from, g});
            return;
        }
        host_apply_gift(from, g);
        return;
    }
    if (subkind == kSkDiploGift) {
        if (!g_fix_civ_diplo_gift || !is_host() || from == 0 || from >= kMaxPlayers)
            return;
        DiploGiftMsg dg;
        if (!read_diplo_gift(r, dg))
            return;
        if (host_civ_rivals_away()) {
            if (g_away_diplo_gifts.size() < 64 && g_nations[from].assigned && g_nations[dg.target_pid].assigned &&
                from != dg.target_pid && debit_cached_wealth(g_nations[from].wealth, dg.amount))
                g_away_diplo_gifts.push_back({from, dg});
            return;
        }
        void* src = civ_of_player(from);
        void* dst = civ_of_player(dg.target_pid);
        if (!src || !dst || !can_apply_diplo_gift(from, dg.target_pid, dg.amount, civ_money(src)) ||
            (g_gift_limit_fix && !gift_credit_fits(F<float>(dst, kCivWealth), dg.amount))) {
            g_st.gifts_rejected++;
            return;
        }
        if (host_charge_player(from, dg.amount)) {
            host_credit_player(dg.target_pid, dg.amount);
            g_st.diplo_gifts++;
            host_broadcast_assign(now_s());
            if (C.sess) {
                char b[180];
                snprintf(b, sizeof b,
                         i18n::tr("%s gifted %.0f Sporebucks to %s"),
                         C.sess->name_of(from).c_str(), dg.amount, C.sess->name_of(dg.target_pid).c_str());
                notify_pair(from, dg.target_pid, b);
            }
        }
        return;
    }
    if (subkind == kSkSpecPick) {
        if (!g_fix_civ_spec_pick || !is_host() || from == 0 || from >= kMaxPlayers)
            return;
        SpecPickMsg sp;
        if (!read_spec_pick(r, sp))
            return;
        if (host_civ_rivals_away()) {
            if (g_away_spec_picks.size() < 16)
                g_away_spec_picks.push_back({from, (int)sp.specialty});
            return;
        }
        host_apply_spec_pick(from, (int)sp.specialty);
        return;
    }
    if (subkind == kSkDiploSpend) {
        if (!g_fix_civ_diplo_spend || !is_host() || from == 0 || from >= kMaxPlayers)
            return;
        DiploSpendMsg ds;
        if (!read_diplo_spend(r, ds))
            return;
        if (host_civ_rivals_away()) {
            if (g_nations[from].assigned && g_away_diplo_spends.size() < 64) {
                if (std::isfinite(ds.amount) && ds.amount > 0.0f)
                    g_nations[from].wealth = std::max(0.0f, g_nations[from].wealth - ds.amount);
                g_away_diplo_spends.push_back({from, ds.amount});
            }
            return;
        }
        void* src = civ_of_player(from);
        if (!src || !can_apply_diplo_spend(from, ds.amount, civ_money(src)))
            return;
        if (host_charge_player(from, ds.amount)) {
            g_st.diplo_spends++;
            host_broadcast_assign(now_s());
            if (H && M)
                H->log(M, SK_INFO, "civ_rivals: charged player %u %.0f Sporebucks for vanilla diplomacy spend (BUG-1612)",
                       (unsigned)from, ds.amount);
        }
        return;
    }
    if (subkind == kSkCommAction) {
        if (!is_host() || from == 0 || from >= kMaxPlayers)
            return;
        CommActionMsg ca;
        if (!read_comm_action(r, ca))
            return;
        if (host_civ_rivals_away()) {
            float est_cost = away_comm_spend_cost(ca.action_id, ca.amount);
            if (est_cost > 0.0f && (!g_nations[from].assigned || !debit_cached_wealth(g_nations[from].wealth, est_cost)))
                return;
            if (g_away_comm_actions.size() < 64)
                g_away_comm_actions.push_back({from, ca});
            return;
        }
        // BUG-1728 / BUG-2013: defer heavy Civ simulator mutations (capture/trade/city-buy/diplo) out of Present via
        // run_outside_frame, capturing drain generation and sender identity so disconnects/slot reuse drop stale ops.
        uint32_t epoch = game::stage_epoch(modes::kCiv);
        uint32_t gen = g_away_drain_gen;
        std::string sender_key = player_stable_key(from);
        auto do_comm = [epoch, gen, from, sender_key = std::move(sender_key), ca]() {
            if (!is_host() || !active() || game::mode_id() != modes::kCiv ||
                game::stage_epoch(modes::kCiv) != epoch || gen != g_away_drain_gen)
                return;
            if (!C.sess || !net::is_player(*C.sess, from))
                return;
            if (!sender_key.empty() && player_stable_key(from) != sender_key)
                return;
            host_apply_comm_action(from, ca);
        };
        if (H && H->run_outside_frame)
            H->run_outside_frame([](void* ud) { auto* fn = (std::function<void()>*)ud; (*fn)(); delete fn; },
                                 new std::function<void()>(std::move(do_comm)));
        else
            do_comm();
        return;
    }
    if (subkind == kSkTradePrompt) {
        if (!is_guest() || from != 0 || !active() || !o_CivRequestTrade)
            return;
        TradePromptMsg tp;
        if (!read_trade_prompt(r, tp))
            return;
        // BUG-2013: defer o_CivRequestTrade outside Present with epoch/gen/player validation.
        uint32_t epoch = game::stage_epoch(modes::kCiv);
        uint32_t gen = g_away_drain_gen;
        uint8_t me = my_id();
        std::string my_key = player_stable_key(me);
        auto do_trade = [epoch, gen, me, my_key = std::move(my_key), tp]() {
            if (!is_guest() || !active() || !o_CivRequestTrade || game::mode_id() != modes::kCiv ||
                game::stage_epoch(modes::kCiv) != epoch || gen != g_away_drain_gen)
                return;
            if (!C.sess || my_id() != me || (!my_key.empty() && player_stable_key(me) != my_key))
                return;
            void* sc = civ_by_pol(tp.sender_pol);
            void* tc = civ::host_city(tp.city_idx);
            if (sc && tc && skg::readable(sc, 0x43C)) {
                F<uint32_t>(sc, 0x434) = 5;
                F<void*>(sc, 0x438) = nullptr;
                o_CivRequestTrade(sc, tc);
            }
        };
        if (H && H->run_outside_frame)
            H->run_outside_frame([](void* ud) { auto* fn = (std::function<void()>*)ud; (*fn)(); delete fn; },
                                 new std::function<void()>(std::move(do_trade)));
        else
            do_trade();
        return;
    }
    if (subkind == kSkNpcCommAlert) {
        if (!g_fix_rivals_npc_comm_alerts || !is_guest() || from != 0 || !active())
            return;
        civlogic::NpcCommAlertMsg alert{};
        if (!civlogic::read_npc_comm_alert(r, alert))
            return;
        uint32_t epoch = game::stage_epoch(modes::kCiv);
        uint32_t gen = g_away_drain_gen;
        uint8_t me = my_id();
        std::string my_key = player_stable_key(me);
        auto do_alert = [epoch, gen, me, my_key = std::move(my_key), alert]() {
            if (!g_fix_rivals_npc_comm_alerts || !is_guest() || !active() || game::mode_id() != modes::kCiv ||
                game::stage_epoch(modes::kCiv) != epoch || gen != g_away_drain_gen)
                return;
            if (!C.sess || my_id() != me || (!my_key.empty() && player_stable_key(me) != my_key))
                return;
            void* npc_civ = civ_by_pol(alert.npc_pol);
            if (!npc_civ)
                return;
            // P0-14: Resolve a live topic cCity* from npc_civ (never passing a cCivilization* or invalid pointer) and
            // coerce relation-transition alerts to the safe non-$city civ greeting dialog (0x942BFB93) so DoCivCommAction
            // can never dereference nullptr city->GetCivilization().
            void* topic_city = nullptr;
            auto npc_cities = civ::vec_of((uint8_t*)npc_civ + civ::kCivCities);
            for (void* c : npc_cities) {
                if (c && skg::readable(c, civ::kCitySpecialty + 4)) {
                    topic_city = c;
                    break;
                }
            }
            uint32_t safe_dialog = civlogic::resolve_guest_npc_alert_dialog(
                (civlogic::NpcAlertKind)alert.kind, alert.dialog_id, topic_city != nullptr);
            if (safe_dialog != 0u && a_CommMgrGet && o_CreateCivCommEvent && o_ShowCommEvent && a_GetActivePlanetRec) {
                void* cm = skg::cdecl_call<void*>(a_CommMgrGet);
                void* prec = skg::cdecl_call<void*>(a_GetActivePlanetRec);
                if (cm && prec && skg::readable(prec, 0x188)) {
                    uint32_t pid = a_GetPlanetID ? thiscall<uint32_t>(a_GetPlanetID, prec) : F<uint32_t>(prec, 0x184);
                    if (pid != 0) {
                        void* ev = o_CreateCivCommEvent(cm, npc_civ, topic_city, pid, alert.file_id, safe_dialog, 0u);
                        if (ev)
                            o_ShowCommEvent(cm, ev);
                    }
                }
            }
            if (C.feed) {
                const char* col = civ_color_name(npc_civ);
                int sp = -1;
                auto cs = civ::vec_of((uint8_t*)npc_civ + civ::kCivCities);
                if (!cs.empty() && cs[0] && skg::readable(cs[0], civ::kCitySpecialty + 4))
                    sp = F<int>(cs[0], civ::kCitySpecialty);
                const char* sp_nm = valid_native_specialty(sp)
                                        ? i18n::tr(civ_specialty_name(sp), civ_specialty_name_ru(sp))
                                        : i18n::tr("NPC");
                char label[96];
                if (col && col[0])
                    snprintf(label, sizeof label, "%s %s", col, sp_nm);
                else
                    snprintf(label, sizeof label, "%s", sp_nm);
                char msg[200];
                auto kind = (civlogic::NpcAlertKind)alert.kind;
                if (kind == civlogic::NpcAlertKind::WarDeclared)
                    snprintf(msg, sizeof msg,
                             i18n::tr("%s nation declared war on you!"), label);
                else if (kind == civlogic::NpcAlertKind::Peace)
                    snprintf(msg, sizeof msg,
                             i18n::tr("%s nation made peace with you"), label);
                else if (kind == civlogic::NpcAlertKind::Allied)
                    snprintf(msg, sizeof msg,
                             i18n::tr("%s nation is now your Ally!"), label);
                else if (kind == civlogic::NpcAlertKind::Hostile)
                    snprintf(msg, sizeof msg,
                             i18n::tr("%s nation is hostile toward you"), label);
                else
                    snprintf(msg, sizeof msg,
                             i18n::tr("Incoming diplomatic message from %s nation"),
                             label);
                C.feed(msg);
            }
        };
        if (H && H->run_outside_frame)
            H->run_outside_frame([](void* ud) { auto* fn = (std::function<void()>*)ud; (*fn)(); delete fn; },
                                 new std::function<void()>(std::move(do_alert)));
        else
            do_alert();
        return;
    }
    if (subkind == kSkSwAck) {
        if (!is_guest() || from != 0)
            return;
        SwAckMsg ack;
        if (!read_sw_ack(r, ack))
            return;
        guest_start_sw_cooldown((int)ack.sw_type);
        return;
    }
    if (subkind == kSkHostSpecies) {
        if (!is_guest() || from != 0)
            return;
        uint32_t inst = r.u32(), type = r.u32(), grp = r.u32();
        if (!r.ok() || !inst)
            return;
        g_host_species_want = {inst, type, grp};
        return;
    }
    if (subkind == SK_DRAFT_APPLY) {
        if (!is_guest() || from != 0)
            return;
        DraftApplyMsg dm;
        if (!read_draft_apply(r, dm) || dm.target_pid >= kMaxPlayers)
            return;
        // BUG-2014: prefer wire winner_pid over local draft_state().winner in case winner disconnected mid-draft.
        uint8_t winner = dm.winner_pid < kMaxPlayers ? dm.winner_pid : rivals::draft_state().winner;
        auto try_apply = [](const DraftApplyMsg& m, uint8_t win) -> bool {
            void* tc = civ_of_player(m.target_pid);
            if (!tc || !a_CivSetDesign || !m.key[0])
                return false;
            bool is_bld = (m.design_id == 0x4E3F7777u || m.design_id == 0x47C10953u || m.design_id == 0x72C49181u ||
                           m.design_id == 0x99E92F05u || m.key[1] == civ::kBuildingModelType);
            creations::ModelKind mk = is_bld ? creations::kMkBuilding : creations::kMkVehicle;
            creations::Key raw{m.key[0], m.key[1], m.key[2]};
            creations::Key resolved{};
            if (win >= 1 && win < kMaxPlayers) {
                creations::Key sk = species::design(win, m.design_id);
                if (!sk.instance && win == my_id())
                    sk = species::own_design(m.design_id);
                if (sk.instance && creations::key_known(sk))
                    resolved = sk;
            }
            if (!resolved.instance) {
                bool wait = false;
                creations::Key hk = creations::host_design(raw, mk, &wait);
                if (wait)
                    return false;
                if (hk.instance && creations::key_known(hk))
                    resolved = hk;
                else if (win >= 1 && creations::key_known(raw))
                    resolved = raw;
            }
            if (!resolved.instance || !creations::key_known(resolved))
                return false;
            creations::Model em = creations::ensure_model(resolved, mk);
            creations::Key final_k = em.key.instance ? em.key : resolved;
            uint32_t k[3] = {final_k.instance, final_k.type, final_k.group};
            record_and_apply_design(m.target_pid, tc, m.design_id, k);
            g_draft_applied_ids[m.target_pid].push_back(m.design_id);
            g_st.draft_applied++;
            if (H && M)
                H->log(M, SK_INFO,
                       "civ_rivals: applied drafted design 0x%08X (raw %08X -> local %08X) to player %u (BUG-1641/1782)",
                       (unsigned)m.design_id, (unsigned)m.key[0], (unsigned)k[0], (unsigned)m.target_pid);
            return true;
        };
        if (!try_apply(dm, winner) && g_pending_draft_applies.size() < 32)
            g_pending_draft_applies.push_back({dm, winner, now_s()});
        return;
    }
}

// ---- R4: NPC Influence callback ----
static float civ_npc_rel_for_player(uint32_t npc_id, uint8_t pid, bool live)
{
    if (pid >= kMaxPlayers || !g_nations[pid].assigned)
        return 0.0f;
    if (live && rel_mgr() && a_RelCalc && !g_npc_rels.is_dirty_native(npc_id, pid))
        return clamp_rel(rel_get_unfloored(npc_id, g_nations[pid].pol_id));
    return clamp_rel(g_npc_rels.get(npc_id, pid));
}

static bool npc_influence_rel_ok(rivals::InfluenceAction action, uint8_t actor, uint32_t npc_id, uint8_t rival_id,
                                 bool live)
{
    if (actor >= kMaxPlayers || !g_nations[actor].assigned)
        return false;
    if (!npc_id || npc_id == 0xFFFFFFFFu || player_of_pol(npc_id) >= 0 || !g_npc_rels.has_npc(npc_id))
        return false;
    if (action == rivals::InfluenceAction::TurnAgainst) {
        if (rival_id >= kMaxPlayers || rival_id == actor || !g_nations[rival_id].assigned)
            return false;
        return civ_npc_rel_for_player(npc_id, rival_id, live) > kNpcRelMin + 0.05f;
    }
    if (action == rivals::InfluenceAction::Protect)
        return civ_npc_rel_for_player(npc_id, actor, live) >= kNpcAllyThreshold;
    if (action == rivals::InfluenceAction::SmoothOver)
        return civ_npc_rel_for_player(npc_id, actor, live) <= kNpcHostileThreshold;
    return false;
}

static bool on_npc_influence(rivals::Stage stage, rivals::InfluenceAction action, uint8_t actor, uint32_t npc_id,
                             uint8_t rival_id)
{
    if (stage != rivals::Stage::Civ || !is_host())
        return false;
    if (!active()) {
        // BUG-1681: queue NPC influence actions while Host is temporarily in an Editor,
        // enforcing cached hostile (SmoothOver GD-41), allied (Protect), and target checks up front.
        if (host_civ_rivals_away() && g_away_npc_infs.size() < 64 &&
            npc_influence_rel_ok(action, actor, npc_id, rival_id, false)) {
            g_away_npc_infs.push_back({action, actor, npc_id, rival_id});
            return true;
        }
        return false;
    }
    if (!npc_influence_rel_ok(action, actor, npc_id, rival_id, true))
        return false;
    void* npc_civ = civ_by_pol(npc_id);
    if (!npc_civ || is_reserved_nation(npc_civ) || civ::vec_of((uint8_t*)npc_civ + civ::kCivCities).empty())
        return false;
    if (action == rivals::InfluenceAction::TurnAgainst) {
        if (rel_mgr() && a_RelCalc && !g_npc_rels.is_dirty_native(npc_id, rival_id))
            g_npc_rels.set(npc_id, rival_id, rel_get_unfloored(npc_id, g_nations[rival_id].pol_id), false);
        float nv = 0.0f;
        if (!g_npc_rels.apply_turn_against(npc_id, rival_id, kNpcRelStep, &nv))
            return false;
        rel_set_bidir(npc_id, g_nations[rival_id].pol_id, nv);
        g_npc_rels.confirm_native_push(npc_id, rival_id, rel_get_unfloored(npc_id, g_nations[rival_id].pol_id));
        g_st.inf_turned++;
        g_npcrel_dirty = true;
        host_send_npc_rels(now_s());
        return true;
    }
    if (action == rivals::InfluenceAction::Protect) {
        g_st.inf_protected++;
        return true;
    }
    if (action == rivals::InfluenceAction::SmoothOver) {
        if (rel_mgr() && a_RelCalc && !g_npc_rels.is_dirty_native(npc_id, actor))
            g_npc_rels.set(npc_id, actor, rel_get_unfloored(npc_id, g_nations[actor].pol_id), false);
        float nv = 0.0f;
        if (!g_npc_rels.apply_smooth_over(npc_id, actor, kNpcRelStep, &nv))
            return false;
        rel_set_bidir(npc_id, g_nations[actor].pol_id, nv);
        g_npc_rels.confirm_native_push(npc_id, actor, rel_get_unfloored(npc_id, g_nations[actor].pol_id));
        g_st.inf_smoothed++;
        g_npcrel_dirty = true;
        host_send_npc_rels(now_s());
        return true;
    }
    return false;
}

// ---- StageHooks: buy influence, draft pick, stage race end, F9 UI rows ----
static bool hook_buy_influence(uint8_t actor, int32_t price, int32_t /*gain*/)
{
    if (!is_host())
        return false;
    float cost = influence_buy_civ_cost(price);
    if (!active()) {
        // BUG-1681: while Host is in Editor, validate against cached nation wealth and queue actual debit
        if (host_civ_rivals_away() && actor < kMaxPlayers && g_nations[actor].assigned &&
            std::isfinite(cost) && cost >= 0.0f && g_nations[actor].wealth >= cost && g_away_inf_charges.size() < 64) {
            g_nations[actor].wealth -= cost;
            g_away_inf_charges.push_back({actor, cost});
            g_st.inf_bought++;
            return true;
        }
        return false; // RTS-11 / BUG-1580: never return true when inactive (would allow free influence in Civ Together)
    }
    if (!host_charge_player(actor, cost))
        return false;
    g_st.inf_bought++;
    host_broadcast_assign(now_s());
    return true;
}

static void hook_draft_pick(uint8_t actor, uint32_t item_id, uint8_t kind, const std::string& label)
{
    if (!is_host())
        return;
    if (!active()) {
        // BUG-1681: queue Guest draft picks arriving while Host is in an Editor
        if (host_civ_rivals_away() && g_away_draft_picks.size() < 32)
            g_away_draft_picks.push_back({actor, item_id, kind, label});
        return;
    }
    uint32_t key[3] = {0, 0, 0};
    if (g_draft_winner < kMaxPlayers) {
        if (void* wc = civ_of_player(g_draft_winner); wc && civ::a_DesignKey) {
            if (uint32_t* k = thiscall<uint32_t*>(civ::a_DesignKey, wc, item_id)) {
                key[0] = k[0];
                key[1] = k[1];
                key[2] = k[2];
            }
        }
    }
    // Apply on host to actor's nation (BUG-1675: record original in g_applied_designs for save-stripping)
    if (void* ac = civ_of_player(actor); ac && a_CivSetDesign && key[0])
        record_and_apply_design(actor, ac, item_id, key);
    g_draft_applied_ids[actor].push_back(item_id);
    g_st.draft_applied++;
    // BUG-1641 / BUG-2014: broadcast draft pick (with winner_pid) to ALL guests so G1<->G2 and Host picks stay in sync everywhere
    if (actor < kMaxPlayers && key[0]) {
        DraftApplyMsg dm{actor, item_id, {key[0], key[1], key[2]}, g_draft_winner};
        net::Writer w;
        write_draft_apply(w, dm);
        rivals::broadcast_faction(rivals::Stage::Civ, wire::rivals_faction::SK_DRAFT_APPLY, w);
    }
    if (H && M)
        H->log(M, SK_INFO, "civ_rivals: draft pick '%s' (0x%08X, key=%08X) copied to player %u", label.c_str(),
               (unsigned)item_id, (unsigned)key[0], (unsigned)actor);
}

static void host_try_show_planet_won()
{
    if (!should_show_planet_won(g_transition_ready, rivals::draft_state().active, g_planet_won_shown))
        return;
    g_planet_won_shown = true;
    if (a_GameCivGet && a_GameCivShowWon) {
        if (void* gc = skg::cdecl_call<void*>(a_GameCivGet))
            thiscall<void>(a_GameCivShowWon, gc);
    }
}

static void hook_stage_race_end(uint8_t winner)
{
    if (!is_host() || g_race_ended)
        return;
    if (!active()) {
        // BUG-1681: defer stage race end until Host exits Editor back into Civ so Civ Draft & ShowPlanetWon run cleanly
        if (host_civ_rivals_away())
            g_pending_race_winner = winner;
        return;
    }
    g_race_ended = true;
    g_draft_winner = winner;
    host_push_guest_civ_cities();

    // Collect available designs from winner's civilization for Civ Draft (11.6)
    std::vector<uint32_t> avail;
    if (void* wc = civ_of_player(winner); wc && civ::a_DesignKey) {
        for (const auto& sp : civ_draft_specs()) {
            uint32_t* k = thiscall<uint32_t*>(civ::a_DesignKey, wc, sp.design_id);
            if (k && k[0] && k[0] != 0xFFFFFFFFu)
                avail.push_back(sp.design_id);
        }
    }
    auto items = build_civ_draft_items(avail);
    if (rivals::start_draft(winner, items))
        g_draft_started = true;

    // R3: defer GameCiv_ShowPlanetWon until any active winner draft ends so the stage-end cinematic
    // does not collide with vote.cpp holding the Space Ship editor during the 60 s draft.
    g_transition_ready = true;
    host_try_show_planet_won();
    if (H && M)
        H->log(M, SK_INFO, "civ_rivals: stage race ended (winner=%u, draft_items=%u, transition_ready=1, shown=%d, BUG-1549)",
               (unsigned)winner, (unsigned)items.size(), (int)g_planet_won_shown);
}

static std::vector<rivals::UiRow> hook_extra_ui_rows()
{
    std::vector<rivals::UiRow> rows;
    if (!active() || !C.sess)
        return rows;
    uint32_t kGold = 0xFFF2D479, kGreen = 0xFF7BE882;
    char buf[192];
    // GD-37: symmetric 1-click starting specialty picker for Host (coop_ui.cpp shows it for Guests only).
    if (is_host() && can_pick_my_specialty()) {
        int cur = my_capital_specialty();
        const char* cur_en = civ_specialty_name(cur);
        const char* cur_ru = civ_specialty_name_ru(cur);
        const char* cur_lbl = cur_en[0] ? i18n::tr(cur_en, cur_ru) : i18n::tr("None");
        std::string hdr = std::string(i18n::tr("Starting Specialty (one-time, before 2nd city): ")) +
                          cur_lbl;
        rows.push_back({hdr, "", nullptr, kGold});
        static const char* const kSpecEn[3] = {
            "  Military (tanks / conquer)",
            "  Religious (convert cities)",
            "  Economic (trade / buy cities)",
        };
        static const char* const kSpecRu[3] = {
            "  Военная (танки / захват)",
            "  Религиозная (обращение городов)",
            "  Торговая (торговля / выкуп)",
        };
        for (int sp = 0; sp <= 2; sp++) {
            bool active_sp = (cur == sp);
            rows.push_back({i18n::tr(kSpecEn[sp], kSpecRu[sp]),
                            active_sp ? "" : i18n::tr("Choose"),
                            active_sp ? std::function<void()>(nullptr) : std::function<void()>([sp] {
                                std::string err = request_spec_pick(sp);
                                if (!err.empty() && C.feed)
                                    C.feed(err);
                            }),
                            active_sp ? kGreen : 0u});
        }
    }
    rows.push_back({i18n::tr("Civ Rivals: Nations & Capitals"), "", nullptr, kGold});
    uint8_t me = my_id();
    for (int i = 0; i < kMaxPlayers; i++) {
        if (!g_nations[i].assigned)
            continue;
        std::string nm = C.sess->name_of((uint8_t)i);
        bool is_ally = (i != me) && rivals::allied(me, (uint8_t)i);
        bool show_wealth = can_see_player_wealth(me, (uint8_t)i, is_ally);
        const char* sp_nm = i18n::tr(civ_specialty_name(g_nations[i].cap_specialty),
                                     civ_specialty_name_ru(g_nations[i].cap_specialty));
        if (show_wealth) {
            if (sp_nm[0])
                snprintf(buf, sizeof buf, "  %s [%s]: $%.0f (%s)", nm.c_str(), sp_nm, g_nations[i].wealth,
                         i18n::tr("capital protected"));
            else
                snprintf(buf, sizeof buf, "  %s: $%.0f (%s)", nm.c_str(), g_nations[i].wealth,
                         i18n::tr("capital protected"));
        } else {
            if (sp_nm[0])
                snprintf(buf, sizeof buf, "  %s [%s]: %s", nm.c_str(), sp_nm,
                         i18n::tr("capital protected"));
            else
                snprintf(buf, sizeof buf, "  %s: %s", nm.c_str(),
                         i18n::tr("capital protected"));
        }
        uint8_t tid = (uint8_t)i;
        bool offer_gift = is_ally && (!g_gift_limit_fix ||
            (me < kMaxPlayers && g_nations[me].wealth >= 500.0f && gift_credit_fits(g_nations[i].wealth, 500.0f)));
        rows.push_back({buf, offer_gift ? i18n::tr("Gift $500") : "",
                        offer_gift ? std::function<void()>([tid] { request_gift(tid, GiftKind::Money, 500.0f); }) : nullptr,
                        i == me ? kGreen : 0});
    }
    return rows;
}

static CivNpcSnapshot snapshot_civ_npc(uint32_t pol, float viewer_rel, bool any_rival_turnable)
{
    CivNpcSnapshot s;
    s.pol_id = pol;
    s.viewer_rel = viewer_rel;
    s.any_rival_turnable = any_rival_turnable;
    if (void* c = civ_by_pol(pol)) {
        auto cs = civ::vec_of((uint8_t*)c + civ::kCivCities);
        s.cities = (int)cs.size();
        if (!cs.empty() && skg::readable(cs[0], civ::kCitySpecialty + 4))
            s.specialty = F<int>(cs[0], civ::kCitySpecialty);
        if (skg::readable(c, 0x64)) {
            uint32_t cid = F<uint32_t>(c, 0x38); // cIdentityColorable::mIDColorID (0x053DBCxx)
            float r = F<float>(c, 0x58), g = F<float>(c, 0x5C), b = F<float>(c, 0x60);
            if ((cid >> 8) == 0x053DBC && std::isfinite(r) && std::isfinite(g) && std::isfinite(b) && r >= 0.0f &&
                r <= 1.001f && g >= 0.0f && g <= 1.001f && b >= 0.0f && b <= 1.001f && (r + g + b) > 0.01f) {
                s.has_color = true;
                s.color_r = r;
                s.color_g = g;
                s.color_b = b;
            }
        }
    }
    return s;
}

static std::vector<rivals::NpcUiEntry> hook_npc_ui_list(uint8_t viewer)
{
    std::vector<rivals::NpcUiEntry> out;
    const bool away_host = !active() && is_host() && host_civ_rivals_away();
    if ((!active() && !away_host) || viewer >= kMaxPlayers)
        return out;
    bool has_rival = false;
    for (int i = 0; i < kMaxPlayers; i++) {
        if (i != viewer && g_nations[i].assigned) {
            has_rival = true;
            break;
        }
    }
    std::vector<CivNpcSnapshot> snaps;
    if (is_host()) {
        for (const auto& [pol, arr] : g_npc_rels.scores) {
            if (!away_host) {
                void* c = civ_by_pol(pol);
                if (!c || civ::vec_of((uint8_t*)c + civ::kCivCities).empty())
                    continue;
            }
            bool rival_turn = false;
            for (int i = 0; i < kMaxPlayers; i++) {
                if (i != viewer && g_nations[i].assigned && arr[i] > kNpcRelMin + 0.05f) {
                    rival_turn = true;
                    break;
                }
            }
            if (away_host) {
                CivNpcSnapshot s;
                s.pol_id = pol;
                s.viewer_rel = arr[viewer];
                s.any_rival_turnable = rival_turn;
                snaps.push_back(s);
            } else {
                snaps.push_back(snapshot_civ_npc(pol, arr[viewer], rival_turn));
            }
        }
    } else {
        for (const auto& [pol, sc] : g_guest_npc_rels) {
            void* c = civ_by_pol(pol);
            if (!c || civ::vec_of((uint8_t*)c + civ::kCivCities).empty())
                continue;
            snaps.push_back(snapshot_civ_npc(pol, sc, has_rival));
        }
    }
    auto built = build_civ_npc_ui_list(std::move(snaps), has_rival, i18n::is_ru());
    out.reserve(built.size());
    for (auto& it : built)
        out.push_back({it.npc_id, std::move(it.label), it.allied, it.hostile, it.can_turn, it.can_protect, it.can_smooth});
    return out;
}

// ---- Init & Tick ----
void init()
{
    if (g_inited || !H || !M)
        return;
    g_inited = true;

    a_GetPlayerCiv = H->sym("Simulator::cGameNounManager::GetPlayerCivilization");
    a_GetPlayerPol = H->sym("SporeCoop::GameNounManager_GetPlayerPoliticalID");
    a_CityIsPlayerOwned = H->sym("SporeCoop::City_IsPlayerOwned");
    a_CitySetPlayerOwned = H->sym("SporeCoop::City_SetIsPlayerOwned");
    a_CitySetSpecialty = H->sym("SporeCoop::cCity_SetSpecialty");
    a_CivRefreshUnlocks = H->sym("SporeCoop::Civilization_RefreshUnlocks");
    a_CivAI = H->sym("SporeCoop::Civilization_AI");
    a_CivIncomeTick = H->sym("SporeCoop::Civ_IncomeTick");
    a_CivSetSpeciesKey = H->sym("SporeCoop::Civ_SetSpeciesKey");
    a_CivSetDesign = H->sym("SporeCoop::Civ_SetDesign");
    a_CanTargetSW = H->sym("SporeCoop::City_CanTargetSuperweapon");
    a_LaunchGlobalSW = H->sym("SporeCoop::City_LaunchGlobalSuperweapon");
    a_LaunchFanaticalFrenzy = H->sym("SporeCoop::City_LaunchFanaticalFrenzy");
    a_LaunchGlobalMerger = H->sym("SporeCoop::City_LaunchGlobalMerger");
    a_TerrainCursorGet = H->sym("SporeCoop::TerrainCursor_Get");
    a_TerrainCursorSetObj = H->sym("SporeCoop::TerrainCursor_SetObjects");
    a_TradeDelivery = H->sym("SporeCoop::City_TradeDelivery");
    a_RelMgrGet = H->sym("Simulator::cRelationshipManager::Get");
    a_RelCalc = H->sym("Simulator::cRelationshipManager::CalculateRelationship");
    a_RelCalcAbs = H->sym("Simulator::cRelationshipManager::CalculateRelationshipAbsolute");
    a_RelApply = H->sym("Simulator::cRelationshipManager::ApplyRelationship");
    a_RelLevel = H->sym("Simulator::cRelationshipManager::GetRelationshipLevel");
    a_PlayerDiff = H->sym("SporeCoop::cPlayer_DifficultyLevel");
    a_LaunchTargetedSW = H->sym("SporeCoop::City_LaunchTargetedSW");
    a_GameCivGet = H->sym("SporeCoop::GameCiv_Get");
    a_GameCivShowWon = H->sym("SporeCoop::GameCiv_ShowPlanetWon");
    a_SimCamGet = H->sym("SporeCoop::SimCamera_Get");
    a_SimCamGoTo = H->sym("SporeCoop::SimCamera_GoToPoint");
    a_CityCenterPt = H->sym("SporeCoop::City_CenterPoint");
    a_CityChangeOwner = H->sym("Simulator::cCity::ChangeOwner");
    a_RelAllyWar = H->sym("SporeCoop::RelCalc_AllyWarPenalty");
    a_RelSizeNpc = H->sym("SporeCoop::RelCalc_SizeAndNpcPenalty");
    a_RelSpecCompat = H->sym("SporeCoop::RelCalc_SpecialtyCompat");
    a_RelNemesis = H->sym("SporeCoop::RelCalc_NemesisPenalty");
    a_RelBorder = H->sym("SporeCoop::RelCalc_BorderTension");
    a_PickAttackTarget = H->sym("SporeCoop::CivAI_PickAttackTarget");
    a_PickNemesis = H->sym("SporeCoop::CivAI_PickNemesis");
    a_CivCommAction = H->sym("SporeCoop::CivCommAction_Apply");
    a_CivRespondTrade = H->sym("SporeCoop::Civ_RespondTradeRoute");
    a_CivDismissComm = H->sym("SporeCoop::Civ_DismissPendingComm");
    a_CivSetHiredTarget = H->sym("SporeCoop::Civ_SetHiredAttackTarget");
    a_CivRequestTrade = H->sym("SporeCoop::Civ_RequestTradeRoute");
    a_CityRemoveTradeByPol = H->sym("SporeCoop::City_RemoveTradeRouteByPol");
    a_CityCaptureFromTalk = H->sym("SporeCoop::cCity_CaptureFromTalk");
    a_ClockElapsed_riv = H->sym("SporeCoop::Clock_Elapsed");
    // P0-15: Derive cCity::UpdateHolomessiah (EP1-2024 0x00BEAD00, GOG-2016 0x00BEACE0 = cCity_CaptureFromTalk + 0xF00)
    // verified against exact 16-byte prologue shared by both EP1-2024 and GOG-2016.
    if (a_CityCaptureFromTalk) {
        static constexpr uint8_t kHoloPrologue[16] = {
            0x81, 0xEC, 0xAC, 0x00, 0x00, 0x00, 0x53, 0x8B, 0xD9, 0x56, 0x8D, 0xB3, 0x70, 0x07, 0x00, 0x00};
        uintptr_t cand = a_CityCaptureFromTalk + 0xF00u;
        if (skg::readable((const void*)cand, sizeof(kHoloPrologue)) &&
            std::memcmp((const void*)cand, kHoloPrologue, sizeof(kHoloPrologue)) == 0) {
            a_UpdateHolomessiah = cand;
        }
    }
    // P1-33: Resolve cCivilization::BuyCities (EP1 dc04aee5 0x00BF12B0, rebased via H->rebase with
    // ASLR-invariant 19-byte prologue verification).
    {
        static constexpr uint8_t kBuyCitiesPrologue[19] = {
            0x83, 0xEC, 0x10, 0x55, 0x8B, 0xE9, 0x80, 0xBD, 0x8A, 0x00,
            0x00, 0x00, 0x00, 0x0F, 0x85, 0xDD, 0x00, 0x00, 0x00};
        uintptr_t cand = H->rebase(0x00BF12B0u);
        if (skg::readable((const void*)cand, sizeof(kBuyCitiesPrologue)) &&
            std::memcmp((const void*)cand, kBuyCitiesPrologue, sizeof(kBuyCitiesPrologue)) == 0) {
            a_CivBuyCities = cand;
        }
    }
    // P2-04: Resolve cCity::IsMusicActive (EP1 dc04aee5 0x00BDA0F0, called from Civilization_AI 0x00BFC4A1),
    // rebased via H->rebase with ASLR-invariant 16-byte prologue verification.
    {
        static constexpr uint8_t kIsMusicPrologue[16] = {
            0x56, 0x8B, 0xF1, 0x8B, 0x86, 0x2C, 0x06, 0x00, 0x00, 0x8B, 0x96, 0x30, 0x06, 0x00, 0x00, 0x32};
        uintptr_t cand = H->rebase(0x00BDA0F0u);
        if (skg::readable((const void*)cand, sizeof(kIsMusicPrologue)) &&
            std::memcmp((const void*)cand, kIsMusicPrologue, sizeof(kIsMusicPrologue)) == 0) {
            a_CityIsMusicActive = cand;
        }
    }
    // P2-05: Resolve cRelationshipManager::RecordFoughtEnemyEvent (EP1 dc04aee5 0x00D062B0, returns float ST(0)),
    // rebased via H->rebase with ASLR-safe opcode, rebased-float, and +0x28 GetPlayerCivilization call verification.
    {
        static constexpr uint8_t kFoughtHead[10] = {
            0x51, 0xF3, 0x0F, 0x10, 0x44, 0x24, 0x14, 0x0F, 0x2F, 0x05};
        static constexpr uint8_t kFoughtMid[13] = {
            0x53, 0x8B, 0x5C, 0x24, 0x10, 0x55, 0x8B, 0x6C, 0x24, 0x10, 0x57, 0x8B, 0xF9};
        static constexpr uint8_t kFoughtCall[5] = {0xE8, 0xB3, 0xFC, 0xE1, 0xFF};
        uintptr_t cand = H->rebase(0x00D062B0u);
        const uint8_t* b = (const uint8_t*)cand;
        if (skg::readable(b, 48) && std::memcmp(b, kFoughtHead, sizeof(kFoughtHead)) == 0 &&
            *(const uint32_t*)(b + 10) == (uint32_t)H->rebase(0x014852B4u) &&
            std::memcmp(b + 14, kFoughtMid, sizeof(kFoughtMid)) == 0 &&
            std::memcmp(b + 40, kFoughtCall, sizeof(kFoughtCall)) == 0) {
            a_RecordFoughtEnemy = cand;
        }
    }
    if (a_RecordFoughtEnemy && skg::readable((const uint8_t*)a_RecordFoughtEnemy + 40, 7)) {
        const uint8_t* cb = (const uint8_t*)a_RecordFoughtEnemy + 40;
        if (cb[0] == 0xE8 && cb[5] == 0x85 && cb[6] == 0xC0)
            a_RecordFoughtEnemy_PlayerCiv_Ret = a_RecordFoughtEnemy + 0x2Du;
    }
    // BUG-2032: Resolve GameCiv_IsAirUnlocked (0x00CF7760) directly or via byte-verified offset from GameCiv_IsPlanetOwned (+0x30).
    a_IsAirUnlocked = H->sym("SporeCoop::GameCiv_IsAirUnlocked");
    if (!a_IsAirUnlocked) {
        if (uintptr_t p = H->sym("SporeCoop::GameCiv_IsPlanetOwned")) {
            uintptr_t cand = p + 0x30;
            const uint8_t* b = (const uint8_t*)cand;
            if (skg::readable(b, 26) && b[0] == 0xE8 && b[5] == 0x8B && b[6] == 0xC8 && b[7] == 0xE8 &&
                b[12] == 0x85 && b[13] == 0xC0 && b[18] == 0x83 && b[19] == 0xB8 && b[20] == 0x98 &&
                b[21] == 0x02 && b[24] == 0x03)
                a_IsAirUnlocked = cand;
        }
    }
    a_CanBuyCity = civ::a_CanBuyCity ? civ::a_CanBuyCity : H->sym("Simulator::cCity::CanBuyCity");
    a_CommMgrGet = H->sym("Simulator::cCommManager::Get");
    a_CreateCivCommEvent = H->sym("Simulator::cCommManager::CreateCivCommEvent");
    a_ShowCommEvent = H->sym("Simulator::cCommManager::ShowCommEvent");
    a_CommRemovePtr = H->sym("SporeCoop::cCommManager_RemoveCommEventPtr");
    a_CommClose = H->sym("SporeCoop::cCommManager_CloseCommScreen");
    a_MsgMgrGet = H->sym("App::IMessageManager::Get");
    a_GetActivePlanetRec = H->sym("Simulator::GetActivePlanetRecord");
    a_GetPlanetID = H->sym("cPlanetRecord_GetPlanetID");
    a_CivGetSwTool_riv = H->sym("SporeCoop::Civ_GetSwTool");
    // Pass 2 (#303 #3): Resolve AssignCommRelPanel (EP1 0x00E064D0, ret 8) & AssignFreeCommRelPanel (EP1 0x00E06610, ret 4).
    {
        static constexpr uint8_t kAssignPanelPrologue[16] = {
            0x53, 0x55, 0x56, 0x57, 0x8B, 0xF9, 0x8D, 0x44, 0x24, 0x18, 0x50, 0x8D, 0x8F, 0xDC, 0x00, 0x00};
        uintptr_t cand = H->rebase(0x00E064D0u);
        if (skg::readable((const void*)cand, sizeof(kAssignPanelPrologue)) &&
            std::memcmp((const void*)cand, kAssignPanelPrologue, sizeof(kAssignPanelPrologue)) == 0) {
            a_AssignCommRelPanel = cand;
        }
    }
    {
        static constexpr uint8_t kAssignFreePanelPrologue[19] = {
            0x51, 0x57, 0x8B, 0xF9, 0x8D, 0x44, 0x24, 0x0C, 0x50, 0x8D,
            0x4C, 0x24, 0x08, 0x51, 0x8D, 0x8F, 0xDC, 0x00, 0x00};
        uintptr_t cand = H->rebase(0x00E06610u);
        if (skg::readable((const void*)cand, sizeof(kAssignFreePanelPrologue)) &&
            std::memcmp((const void*)cand, kAssignFreePanelPrologue, sizeof(kAssignFreePanelPrologue)) == 0) {
            a_AssignFreeCommRelPanel = cand;
        }
    }
    // Pass 2 (#303 #4): Resolve GetSuperweaponKind (EP1 0x00E053A0, __cdecl int(uint32_t)).
    {
        static constexpr uint8_t kGetSwKindPrologue[19] = {
            0x83, 0xEC, 0x14, 0x53, 0x55, 0x57, 0x83, 0xCD, 0xFF, 0xE8,
            0x52, 0x80, 0xD3, 0xFF, 0x8B, 0xC8, 0xE8, 0xDB, 0x0B};
        uintptr_t cand = H->rebase(0x00E053A0u);
        if (skg::readable((const void*)cand, sizeof(kGetSwKindPrologue)) &&
            std::memcmp((const void*)cand, kGetSwKindPrologue, sizeof(kGetSwKindPrologue)) == 0) {
            a_GetSuperweaponKind = cand;
        }
    }
    // Pass 2 (#302 #26): Resolve EstablishTradeRouteOrder_Tick (EP1 0x00DCA090, __cdecl bool).
    {
        static constexpr uint8_t kTradeOrderPrologue[18] = {
            0x83, 0xEC, 0x28, 0x53, 0x8B, 0x5C, 0x24, 0x30, 0xF6, 0x83,
            0xA4, 0x02, 0x00, 0x00, 0x08, 0x55, 0x56, 0x57};
        uintptr_t cand = H->rebase(0x00DCA090u);
        if (skg::readable((const void*)cand, sizeof(kTradeOrderPrologue)) &&
            std::memcmp((const void*)cand, kTradeOrderPrologue, sizeof(kTradeOrderPrologue)) == 0) {
            a_EstablishTradeRouteOrder = cand;
        }
    }
    // Pass 2 (#320 #7): Resolve StealEnemySpiceGeyser (EP1 0x00BF9FB0, plain ret).
    {
        static constexpr uint8_t kStealGeyserPrologue[20] = {
            0x83, 0xEC, 0x1C, 0x53, 0x55, 0x56, 0x8B, 0xF1, 0x8B, 0x86,
            0xA0, 0x00, 0x00, 0x00, 0x2B, 0x86, 0x9C, 0x00, 0x00, 0x00};
        uintptr_t cand = H->rebase(0x00BF9FB0u);
        if (skg::readable((const void*)cand, sizeof(kStealGeyserPrologue)) &&
            std::memcmp((const void*)cand, kStealGeyserPrologue, sizeof(kStealGeyserPrologue)) == 0) {
            a_StealEnemySpiceGeyser = cand;
        }
    }

    if (a_GetPlayerCiv)
        H->hook_create(M, (void*)a_GetPlayerCiv, (void*)h_GetPlayerCiv, (void**)&o_GetPlayerCiv);
    if (a_GetPlayerPol)
        H->hook_create(M, (void*)a_GetPlayerPol, (void*)h_GetPlayerPol, (void**)&o_GetPlayerPol);
    if (a_CityIsPlayerOwned)
        H->hook_create(M, (void*)a_CityIsPlayerOwned, (void*)h_CityIsPlayer, (void**)&o_CityIsPlayer);
    if (a_CivAI)
        H->hook_create(M, (void*)a_CivAI, (void*)h_CivAI, (void**)&o_CivAI);
    if (a_CanTargetSW)
        H->hook_create(M, (void*)a_CanTargetSW, (void*)h_CanTargetSW, (void**)&o_CanTargetSW);
    if (a_LaunchGlobalSW)
        H->hook_create(M, (void*)a_LaunchGlobalSW, (void*)h_LaunchGlobalSW, (void**)&o_LaunchGlobalSW);
    if (a_LaunchFanaticalFrenzy)
        H->hook_create(M, (void*)a_LaunchFanaticalFrenzy, (void*)h_LaunchFanaticalFrenzy,
                       (void**)&o_LaunchFanaticalFrenzy);
    if (a_UpdateHolomessiah) // P0-15: skip blocked cities in 20 s SW 5 wave (no Swarm VFX spam or f762=1 stranding)
        H->hook_create(M, (void*)a_UpdateHolomessiah, (void*)h_UpdateHolomessiah, (void**)&o_UpdateHolomessiah);
    if (a_LaunchGlobalMerger)
        H->hook_create(M, (void*)a_LaunchGlobalMerger, (void*)h_LaunchGlobalMerger, (void**)&o_LaunchGlobalMerger);
    if (a_LaunchTargetedSW) // P1-34: suppress planet-wide 0x05776D99 auto-war on Gadget Bomb (SW 1)
        H->hook_create(M, (void*)a_LaunchTargetedSW, (void*)h_LaunchTargetedSW, (void**)&o_LaunchTargetedSW);
    if (a_CivBuyCities) // P1-33: spoof Guest/reserved +0x89=1 across Economic NPC BuyCities
        H->hook_create(M, (void*)a_CivBuyCities, (void*)h_CivBuyCities, (void**)&o_CivBuyCities);
    if (a_RecordFoughtEnemy && a_RecordFoughtEnemy_PlayerCiv_Ret) // P2-05: Guest parity in RecordFoughtEnemyEvent
        H->hook_create(M, (void*)a_RecordFoughtEnemy, (void*)h_RecordFoughtEnemy, (void**)&o_RecordFoughtEnemy);
    if (a_TradeDelivery)
        H->hook_create(M, (void*)a_TradeDelivery, (void*)h_TradeDelivery, (void**)&o_TradeDelivery);
    if (a_CityChangeOwner)
        H->hook_create(M, (void*)a_CityChangeOwner, (void*)h_CityChangeOwner, (void**)&o_CityChangeOwner);
    if (a_CivRefreshUnlocks)
        H->hook_create(M, (void*)a_CivRefreshUnlocks, (void*)h_CivRefreshUnlocks, (void**)&o_CivRefreshUnlocks);
    if (a_RelAllyWar)
        H->hook_create(M, (void*)a_RelAllyWar, (void*)h_RelAllyWar, (void**)&o_RelAllyWar);
    if (a_RelSizeNpc)
        H->hook_create(M, (void*)a_RelSizeNpc, (void*)h_RelSizeNpc, (void**)&o_RelSizeNpc);
    if (a_RelSpecCompat)
        H->hook_create(M, (void*)a_RelSpecCompat, (void*)h_RelSpecCompat, (void**)&o_RelSpecCompat);
    if (a_RelNemesis)
        H->hook_create(M, (void*)a_RelNemesis, (void*)h_RelNemesis, (void**)&o_RelNemesis);
    if (a_RelBorder)
        H->hook_create(M, (void*)a_RelBorder, (void*)h_RelBorder, (void**)&o_RelBorder);
    if (a_PickAttackTarget)
        H->hook_create(M, (void*)a_PickAttackTarget, (void*)h_PickAttackTarget, (void**)&o_PickAttackTarget);
    if (a_PickNemesis)
        H->hook_create(M, (void*)a_PickNemesis, (void*)h_PickNemesis, (void**)&o_PickNemesis);
    if (a_CivCommAction)
        H->hook_create(M, (void*)a_CivCommAction, (void*)h_CivCommAction, (void**)&o_CivCommAction);
    if (a_CivRequestTrade)
        H->hook_create(M, (void*)a_CivRequestTrade, (void*)h_CivRequestTrade, (void**)&o_CivRequestTrade);
    if (a_IsAirUnlocked)
        H->hook_create(M, (void*)a_IsAirUnlocked, (void*)h_IsAirUnlocked, (void**)&o_IsAirUnlocked);
    if (a_CanBuyCity)
        H->hook_create(M, (void*)a_CanBuyCity, (void*)h_CanBuyCity, (void**)&o_CanBuyCity);
    if (a_CreateCivCommEvent)
        H->hook_create(M, (void*)a_CreateCivCommEvent, (void*)h_CreateCivCommEvent, (void**)&o_CreateCivCommEvent);
    if (a_ShowCommEvent)
        H->hook_create(M, (void*)a_ShowCommEvent, (void*)h_ShowCommEvent, (void**)&o_ShowCommEvent);
    if (a_RelCalcAbs) // pass2 (#278 #10 + Guardrail #4)
        H->hook_create(M, (void*)a_RelCalcAbs, (void*)h_RelCalcAbs, (void**)&o_RelCalcAbs);
    if (a_AssignCommRelPanel) // pass2 (#303 #3)
        H->hook_create(M, (void*)a_AssignCommRelPanel, (void*)h_AssignCommRelPanel, (void**)&o_AssignCommRelPanel);
    if (a_AssignFreeCommRelPanel) // pass2 (#303 #3)
        H->hook_create(M, (void*)a_AssignFreeCommRelPanel, (void*)h_AssignFreeCommRelPanel,
                       (void**)&o_AssignFreeCommRelPanel);
    if (a_GetSuperweaponKind) // pass2 (#303 #4)
        H->hook_create(M, (void*)a_GetSuperweaponKind, (void*)h_GetSuperweaponKind, (void**)&o_GetSuperweaponKind);
    if (a_EstablishTradeRouteOrder) // pass2 (#302 #26)
        H->hook_create(M, (void*)a_EstablishTradeRouteOrder, (void*)h_EstablishTradeRouteOrder,
                       (void**)&o_EstablishTradeRouteOrder);
    if (a_StealEnemySpiceGeyser) // pass2 (#320 #7)
        H->hook_create(M, (void*)a_StealEnemySpiceGeyser, (void*)h_StealEnemySpiceGeyser,
                       (void**)&o_StealEnemySpiceGeyser);

    savestrip::add_save_hooks(on_save_start, on_save_end);

    rivals::register_faction_handler(rivals::Stage::Civ, on_faction_msg);
    rivals::register_npc_influence_callback(rivals::Stage::Civ, on_npc_influence);
    rivals::StageHooks hooks;
    hooks.on_buy_influence = hook_buy_influence;
    hooks.on_draft_pick = hook_draft_pick;
    hooks.on_stage_race_end = hook_stage_race_end;
    hooks.on_extra_ui_rows = hook_extra_ui_rows;
    hooks.on_npc_ui_list = hook_npc_ui_list;
    rivals::register_stage_hooks(rivals::Stage::Civ, std::move(hooks));

    H->log(M, SK_INFO, "civ_rivals: initialized (rivals.civ=%d, hooks=%d/%d/%d/%d/%d/%d/%d)",
           (int)g_fix_rivals_civ, (int)(o_GetPlayerCiv != nullptr), (int)(o_GetPlayerPol != nullptr),
           (int)(o_CityIsPlayer != nullptr), (int)(o_CivAI != nullptr), (int)(o_CanTargetSW != nullptr),
           (int)(o_LaunchGlobalSW != nullptr), (int)(o_TradeDelivery != nullptr));
}

static bool host_has_away_ops()
{
    return !g_away_inf_charges.empty() || !g_away_diplo_spends.empty() || !g_away_diplo_gifts.empty() ||
           !g_away_gifts.empty() || !g_away_spec_picks.empty() || !g_away_comm_actions.empty() ||
           !g_away_npc_infs.empty() || !g_away_draft_picks.empty() || g_pending_race_winner < kMaxPlayers;
}

static void host_drain_away_ops()
{
    if (!active() || !is_host() || civ::planner_open())
        return;
    bool drained = false;
    if (!g_away_inf_charges.empty()) {
        auto q = std::move(g_away_inf_charges);
        g_away_inf_charges.clear();
        for (const auto& c : q) {
            // BUG-1781 (CIV-11): if live wealth dropped below c.cost, deduct remaining wealth cleanly (no $0 freebie).
            if (!host_charge_player(c.actor, c.cost)) {
                if (void* ac = civ_of_player(c.actor)) {
                    float rem = civ_money(ac);
                    if (rem > 0.0f)
                        host_spend_civ_money(ac, rem);
                }
            }
            drained = true;
        }
    }
    if (!g_away_diplo_spends.empty()) {
        auto q = std::move(g_away_diplo_spends);
        g_away_diplo_spends.clear();
        for (const auto& ds : q) {
            if (void* src = civ_of_player(ds.from); src && can_apply_diplo_spend(ds.from, ds.amount, civ_money(src))) {
                if (host_charge_player(ds.from, ds.amount)) {
                    g_st.diplo_spends++;
                    drained = true;
                }
            }
        }
    }
    if (!g_away_diplo_gifts.empty()) {
        auto q = std::move(g_away_diplo_gifts);
        g_away_diplo_gifts.clear();
        for (const auto& dg : q) {
            void* src = civ_of_player(dg.from);
            void* dst = civ_of_player(dg.dg.target_pid);
            if (src && dst && can_apply_diplo_gift(dg.from, dg.dg.target_pid, dg.dg.amount, civ_money(src)) &&
                (!g_gift_limit_fix || gift_credit_fits(F<float>(dst, kCivWealth), dg.dg.amount)) &&
                host_charge_player(dg.from, dg.dg.amount)) {
                host_credit_player(dg.dg.target_pid, dg.dg.amount);
                g_st.diplo_gifts++;
                drained = true;
            }
        }
    }
    if (!g_away_gifts.empty()) {
        auto q = std::move(g_away_gifts);
        g_away_gifts.clear();
        for (const auto& ag : q) {
            host_apply_gift(ag.from, ag.g);
            drained = true;
        }
    }
    if (!g_away_spec_picks.empty()) {
        auto q = std::move(g_away_spec_picks);
        g_away_spec_picks.clear();
        for (const auto& sp : q) {
            host_apply_spec_pick(sp.from, sp.spec);
            drained = true;
        }
    }
    if (!g_away_comm_actions.empty()) {
        auto q = std::move(g_away_comm_actions);
        g_away_comm_actions.clear();
        for (const auto& ca : q) {
            host_apply_comm_action(ca.from, ca.ca);
            drained = true;
        }
    }
    if (!g_away_npc_infs.empty()) {
        auto q = std::move(g_away_npc_infs);
        g_away_npc_infs.clear();
        for (const auto& ni : q) {
            // Re-verifies living NPC civ and hostile/allied relationship inside on_npc_influence().
            if (on_npc_influence(rivals::Stage::Civ, ni.action, ni.actor, ni.npc_id, ni.rival_id))
                drained = true;
        }
    }
    if (!g_away_draft_picks.empty()) {
        auto q = std::move(g_away_draft_picks);
        g_away_draft_picks.clear();
        for (const auto& dp : q) {
            hook_draft_pick(dp.actor, dp.item_id, dp.kind, dp.label);
            drained = true;
        }
    }
    if (g_pending_race_winner < kMaxPlayers) {
        uint8_t w = g_pending_race_winner;
        g_pending_race_winner = 255;
        hook_stage_race_end(w);
        drained = true;
    }
    if (drained) {
        g_assign_dirty = true;
        if (H && M)
            H->log(M, SK_INFO, "civ_rivals: drained queued Host-in-Editor away ops on return to Civ (BUG-1681)");
    }
}

// BUG-1783 (CIV-09): defer heavy away-op mutations (comm/spec/draft/race winner) outside Present with epoch & planner guard.
static void host_schedule_drain_away_ops()
{
    if (g_away_drain_queued || !active() || !is_host() || civ::planner_open() || !host_has_away_ops())
        return;
    uint32_t epoch = game::stage_epoch(modes::kCiv);
    uint32_t gen = g_away_drain_gen;
    auto do_drain = [epoch, gen]() {
        if (gen == g_away_drain_gen)
            g_away_drain_queued = false;
        if (!is_host() || !active() || game::mode_id() != modes::kCiv ||
            game::stage_epoch(modes::kCiv) != epoch || civ::planner_open())
            return;
        host_drain_away_ops();
    };
    if (H && H->run_outside_frame) {
        g_away_drain_queued = true;
        H->run_outside_frame([](void* ud) { auto* fn = (std::function<void()>*)ud; (*fn)(); delete fn; },
                             new std::function<void()>(std::move(do_drain)));
    } else {
        do_drain();
    }
}

static void guest_drain_pending_draft_applies(double now)
{
    if (g_pending_draft_applies.empty() || !active() || !is_guest() || g_in_save || !a_CivSetDesign)
        return;
    for (auto it = g_pending_draft_applies.begin(); it != g_pending_draft_applies.end();) {
        if (now - it->queued_at > 20.0) {
            it = g_pending_draft_applies.erase(it);
            continue;
        }
        const auto& m = it->msg;
        uint8_t win = it->winner;
        void* tc = civ_of_player(m.target_pid);
        if (!tc || !m.key[0]) {
            ++it;
            continue;
        }
        bool is_bld = (m.design_id == 0x4E3F7777u || m.design_id == 0x47C10953u || m.design_id == 0x72C49181u ||
                       m.design_id == 0x99E92F05u || m.key[1] == civ::kBuildingModelType);
        creations::ModelKind mk = is_bld ? creations::kMkBuilding : creations::kMkVehicle;
        creations::Key raw{m.key[0], m.key[1], m.key[2]};
        creations::Key resolved{};
        if (win >= 1 && win < kMaxPlayers) {
            creations::Key sk = species::design(win, m.design_id);
            if (!sk.instance && win == my_id())
                sk = species::own_design(m.design_id);
            if (sk.instance && creations::key_known(sk))
                resolved = sk;
        }
        if (!resolved.instance) {
            bool wait = false;
            creations::Key hk = creations::host_design(raw, mk, &wait);
            if (wait) {
                ++it;
                continue;
            }
            if (hk.instance && creations::key_known(hk))
                resolved = hk;
            else if (win >= 1 && creations::key_known(raw))
                resolved = raw;
        }
        if (!resolved.instance || !creations::key_known(resolved)) {
            ++it;
            continue;
        }
        creations::Model em = creations::ensure_model(resolved, mk);
        creations::Key final_k = em.key.instance ? em.key : resolved;
        uint32_t k[3] = {final_k.instance, final_k.type, final_k.group};
        record_and_apply_design(m.target_pid, tc, m.design_id, k);
        g_draft_applied_ids[m.target_pid].push_back(m.design_id);
        g_st.draft_applied++;
        if (H && M)
            H->log(M, SK_INFO,
                   "civ_rivals: applied deferred drafted design 0x%08X (raw %08X -> local %08X) to player %u (BUG-1782)",
                   (unsigned)m.design_id, (unsigned)m.key[0], (unsigned)k[0], (unsigned)m.target_pid);
        it = g_pending_draft_applies.erase(it);
    }
}

void tick_any_stage(double /*now*/)
{
    // BUG-1701: Preserve g_in_civ_session across kLoad and editor modes so host_civ_rivals_away()
    // remains active for the entire Host editor visit; clear on real non-Civ modes or disconnect.
    uint32_t m = game::mode_id();
    if (!sess_connected() || (m != modes::kCiv && !is_civ_editor_or_load_mode(m)))
        g_in_civ_session = false;
    // RTS-13: mode-exit perspective cleanup must run before civ::active() early return in civ::tick.
    if (!active() && g_swap_applied)
        restore_perspective();
}

// Pass 3 TC-04: 1 Hz sweep of pending Guest trade prompts so expired, disconnected, owner-changed,
// or vehicle-less proposals never strand sender_civ+0x434/+0x438 permanently.
static void host_sweep_trade_prompts(double now)
{
    if (g_pending_trade_prompts.empty() || now - g_last_trade_prompt_sweep < 1.0)
        return;
    g_last_trade_prompt_sweep = now;
    for (auto it = g_pending_trade_prompts.begin(); it != g_pending_trade_prompts.end();) {
        uint32_t sp_pol = it->first;
        const auto& pt = it->second;
        bool player_assigned = pt.target_pid >= 1 && pt.target_pid < kMaxPlayers && g_nations[pt.target_pid].assigned;
        void* live_city = game::live(pt.target_city);
        bool city_live = live_city != nullptr;
        bool owner_matches =
            player_assigned && city_live && civ::pol_of(live_city) == g_nations[pt.target_pid].pol_id;
        // If sender_civ+0x438 was already consumed/cleared by EstablishTradeRouteOrder_Tick, just drop tracking.
        void* sc = civ_by_pol(sp_pol);
        if (!sc || !skg::readable(sc, 0x43C) || !can_reset_sender_trade_slot(F<void*>(sc, 0x438), pt.target_city.p)) {
            it = g_pending_trade_prompts.erase(it);
            continue;
        }
        bool has_veh = city_live && sender_has_proposing_trade_vehicle(sp_pol, live_city);
        if (should_expire_trade_prompt(now, pt.created_at, pt.expires_at, pt.responded, player_assigned, city_live,
                                       owner_matches, has_veh)) {
            clear_sender_trade_state_if_matching(sp_pol, pt.target_city.p);
            it = g_pending_trade_prompts.erase(it);
            continue;
        }
        ++it;
    }
}

void tick(double now)
{
    drain_deferred_restores();
    if (!active()) {
        if (g_swap_applied)
            restore_perspective();
        // H16-3: deliver Tribe-stage draft payouts even when Civ is Together.
        if (is_host() && sess_connected() && game::mode_id() == modes::kCiv)
            host_deliver_tribe_draft_payouts();
        return;
    }
    g_in_civ_session = true;
    if (is_host()) {
        host_ensure_assignments(now);
        host_schedule_drain_away_ops();
        host_sweep_trade_prompts(now);
        host_sync_guest_designs(now);
        host_sync_host_species(now);
        host_deliver_tribe_draft_payouts();
        host_sync_native_diplomacy(now);
        host_eval_stage_progress(now);
        host_try_show_planet_won();
        if (g_assign_dirty || now - g_last_assign_tx >= 2.0)
            host_broadcast_assign(now);
        if (g_npcrel_dirty || now - g_last_npcrel_tx >= 3.0)
            host_send_npc_rels(now);
    } else if (is_guest()) {
        guest_flush_diplo_spend(now);
        apply_guest_perspective();
        guest_sync_player_diplomacy(now);
        guest_sync_host_species(now);
        guest_drain_pending_draft_applies(now);
    }
}

// ---- Console diagnostics (`coop.civ rivals ...`) ----
std::string debug(const std::vector<std::string>& a)
{
    char b[640];
    if (!a.empty() && a[0] == "gift" && a.size() >= 4) {
        uint8_t to = (uint8_t)atoi(a[1].c_str());
        GiftKind k = (a[2] == "spice") ? GiftKind::Spice : GiftKind::Money;
        float amt = (float)atof(a[3].c_str());
        std::string err = request_gift(to, k, amt);
        return err.empty() ? "ok\n" : ("error: " + err + "\n");
    }
    if (!a.empty() && a[0] == "spec" && a.size() >= 2) {
        if (is_guest()) {
            int sp = parse_civ_specialty_arg(a[1].c_str());
            if (!valid_native_specialty(sp))
                return "usage: coop.civ rivals spec <mil|rel|eco>\n";
            std::string err = request_spec_pick(sp);
            return err.empty() ? "ok\n" : ("error: " + err + "\n");
        }
        if (is_host() && a.size() == 2) {
            int sp = parse_civ_specialty_arg(a[1].c_str());
            if (!valid_native_specialty(sp))
                return "usage: coop.civ rivals spec [pid] <mil|rel|eco>\n";
            std::string err = host_apply_spec_pick(0, sp);
            return err.empty() ? "ok\n" : ("error: " + err + "\n");
        }
        if (is_host() && a.size() >= 3) {
            uint8_t pid = (uint8_t)atoi(a[1].c_str());
            int sp = parse_civ_specialty_arg(a[2].c_str());
            if (!valid_native_specialty(sp))
                return "usage: coop.civ rivals spec <pid> <mil|rel|eco>\n";
            std::string err = host_apply_spec_pick(pid, sp);
            return err.empty() ? "ok\n" : ("error: " + err + "\n");
        }
        return "usage: coop.civ rivals spec [pid] <mil|rel|eco>\n";
    }
    if (!a.empty() && a[0] == "assign" && is_host()) {
        if (!active())
            return "error: Civ Rivals not active\n";
        host_ensure_assignments(now_s());
        host_broadcast_assign(now_s());
        return "ok\n";
    }
    if (!a.empty() && a[0] == "addmoney" && a.size() >= 3 && is_host()) {
        uint8_t pid = (uint8_t)atoi(a[1].c_str());
        float delta = (float)atof(a[2].c_str());
        void* c = civ_of_player(pid);
        if (!c || !skg::readable(c, kCivWealth + 4))
            return "error: no nation for player\n";
        float& w = F<float>(c, kCivWealth);
        w = std::max(0.0f, std::min(999999.0f, w + delta));
        g_nations[pid].wealth = w;
        host_broadcast_assign(now_s());
        snprintf(b, sizeof b, "player %u wealth=%.0f\n", (unsigned)pid, w);
        return b;
    }
    if (!a.empty() && a[0] == "capture_test" && a.size() >= 3 && is_host()) {
        int ci = atoi(a[1].c_str());
        uint8_t ap = (uint8_t)atoi(a[2].c_str());
        int cap_type = a.size() >= 4 ? atoi(a[3].c_str()) : 0;
        if (cap_type < 0 || cap_type > 2)
            cap_type = 0;
        void* city = civ::host_city((size_t)ci);
        void* ac = civ_of_player(ap);
        if (!city || !ac)
            return "error: invalid city or player\n";
        uint32_t before = civ::pol_of(city);
        civ::h_Capture(city, civ::pol_of(ac), cap_type, 0, 0, 0);
        uint32_t after = civ::pol_of(city);
        // If capture succeeded synchronously or queued via ChangeOwner, ensure immediate ChangeOwner in instant test
        if (after == before && !block_capture(city, civ::pol_of(ac)) && civ::a_ChangeOwner) {
            if (skg::readable(city, 0x29C + 4))
                F<int>(city, 0x29C) = cap_type;
            thiscall<void>(civ::a_ChangeOwner, city, civ::pol_of(ac), 0, 0);
            after = civ::pol_of(city);
            if (after == civ::pol_of(ac))
                on_city_captured(city, after);
        }
        snprintf(b, sizeof b, "capture_test city=%d pol 0x%08X -> 0x%08X cap_blocked=%u\n", ci, (unsigned)before,
                 (unsigned)after, g_st.cap_blocked);
        return b;
    }
    if (!a.empty() && a[0] == "convert_test" && a.size() >= 3 && is_host()) {
        int ci = atoi(a[1].c_str());
        uint8_t ap = (uint8_t)atoi(a[2].c_str());
        void* city = civ::host_city((size_t)ci);
        void* ac = civ_of_player(ap);
        if (!city || !ac)
            return "error: invalid city or player\n";
        bool blocked = block_convert(city, civ::pol_of(ac));
        snprintf(b, sizeof b, "convert_test city=%d blocked=%d conv_blocked=%u\n", ci, (int)blocked, g_st.conv_blocked);
        return b;
    }
    if (!a.empty() && a[0] == "sw_test" && a.size() >= 3) {
        int sw_type = atoi(a[1].c_str());
        int ci = atoi(a[2].c_str());
        uint8_t ap = a.size() >= 4 ? (uint8_t)atoi(a[3].c_str()) : my_id();
        auto cs = civ::all_cities();
        void* city = (ci >= 0 && ci < (int)cs.size()) ? cs[ci] : nullptr;
        if (!city)
            return "error: invalid city\n";
        net::Vec3 p = civ::city_pos(city);
        float pt[3] = {p.x, p.y, p.z};
        bool blocked = block_superweapon(ap, sw_type, pt);
        bool can_t = a_CanTargetSW ? skg::cdecl_call<bool>(a_CanTargetSW, sw_type, pt) : !blocked;
        snprintf(b, sizeof b, "sw_test type=%d city=%d att=%u blocked=%d can_target=%d sw_blocked=%u\n", sw_type, ci,
                 (unsigned)ap, (int)blocked, (int)can_t, g_st.sw_blocked);
        return b;
    }
    if (!a.empty() && a[0] == "setspec" && a.size() >= 3) {
        int spec = atoi(a[2].c_str());
        if (!valid_native_specialty(spec))
            return "error: specialty must be 0 (mil), 1 (rel), or 2 (eco)\n";
        if (a[1] == "all_npc") {
            void* orig_pc = orig_player_civ();
            uint32_t orig_pol = orig_pc ? civ::pol_of(orig_pc) : 0;
            int n = 0;
            for (void* city : civ::all_cities()) {
                if (!city)
                    continue;
                uint32_t cpol = civ::pol_of(city);
                if (orig_pol && cpol == orig_pol)
                    continue;
                void* cc = skg::readable(city, civ::kCityCiv + 4) ? F<void*>(city, civ::kCityCiv) : nullptr;
                apply_city_specialty(city, cc, spec);
                n++;
            }
            snprintf(b, sizeof b, "setspec all_npc count=%d spec=%d\n", n, spec);
            return b;
        }
        int ci = atoi(a[1].c_str());
        auto cs = civ::all_cities();
        void* city = is_host() ? civ::host_city((size_t)ci)
                               : (ci >= 0 && ci < (int)civ::g_host_cities.size() ? civ::g_host_cities[ci] : nullptr);
        if (!city && ci >= 0 && ci < (int)cs.size())
            city = cs[ci];
        if (!city)
            return "error: invalid city\n";
        void* cc = skg::readable(city, civ::kCityCiv + 4) ? F<void*>(city, civ::kCityCiv) : nullptr;
        apply_city_specialty(city, cc, spec);
        snprintf(b, sizeof b, "setspec city=%d spec=%d cap29c=%d\n", ci, F<int>(city, civ::kCitySpecialty),
                 skg::readable(city, 0x29C + 4) ? F<int>(city, 0x29C) : -1);
        return b;
    }
    if (!a.empty() && a[0] == "pvp_test" && a.size() >= 4 && is_host()) {
        uint16_t avid = (uint16_t)atoi(a[1].c_str());
        uint16_t vvid = (uint16_t)atoi(a[2].c_str());
        float dmg = (float)atof(a[3].c_str());
        auto av = civ::hv_by_id(avid);
        auto vv = civ::hv_by_id(vvid);
        if (!av || !vv || !civ::hv_live(av) || !civ::hv_live(vv))
            return "error: invalid vehicle id\n";
        float before = F<float>(vv.v, civ::kVHp);
        civ::ff_deal_vehicle_hit(vv.v, av.v, dmg);
        float after = F<float>(vv.v, civ::kVHp);
        snprintf(b, sizeof b, "pvp_test %u->%u hp %.1f -> %.1f allowed=%u blocked=%u\n", (unsigned)avid, (unsigned)vvid,
                 before, after, g_st.pvp_allowed, g_st.pvp_blocked);
        return b;
    }
    if (!a.empty() && a[0] == "setrel" && a.size() >= 4 && is_host()) {
        int pid = atoi(a[1].c_str());
        uint32_t npc_pol = (uint32_t)strtoul(a[2].c_str(), nullptr, 16);
        float val = (float)atof(a[3].c_str());
        if (pid < 0 || pid >= kMaxPlayers || !g_nations[pid].assigned || !g_npc_rels.scores.count(npc_pol))
            return "error: invalid player or npc pol\n";
        val = clamp_rel(val);
        g_npc_rels.scores[npc_pol][pid] = val;
        g_npc_rels.dirty_native[npc_pol][pid] = true;
        rel_set_bidir(npc_pol, g_nations[pid].pol_id, val);
        g_npc_rels.confirm_native_push(npc_pol, (uint8_t)pid, rel_get_unfloored(npc_pol, g_nations[pid].pol_id));
        g_npcrel_dirty = true;
        host_send_npc_rels(now_s());
        snprintf(b, sizeof b, "setrel p=%d pol=0x%08X val=%.2f\n", pid, (unsigned)npc_pol, val);
        return b;
    }
    if (!a.empty() && a[0] == "exp_done" && is_host()) {
        int32_t before = -1;
        if (civ::a_ExpansionGet) {
            if (void* ex = skg::cdecl_call<void*>(civ::a_ExpansionGet); ex && skg::readable(ex, 0xB4)) {
                before = F<int32_t>(ex, 0xB0);
                F<int32_t>(ex, 0xB0) = 0;
            }
        }
        g_last_win_eval = 0.0;
        snprintf(b, sizeof b, "exp_done before=%d now=0\n", (int)before);
        return b;
    }

    // Default: comprehensive status summary
    void* cur_pc = civ::nm() ? civ::player_civ() : nullptr;
    uint32_t cur_pol = cur_pc ? civ::pol_of(cur_pc) : 0;
    float cur_money = (cur_pc && civ::a_GetMoney) ? thiscall<float>(civ::a_GetMoney, cur_pc) : 0.0f;
    uint32_t api_pol = (civ::nm() && a_GetPlayerPol) ? thiscall<uint32_t>(a_GetPlayerPol, civ::nm()) : 0;
    int assigned_n = 0;
    for (int i = 0; i < kMaxPlayers; i++)
        assigned_n += g_nations[i].assigned ? 1 : 0;
    int exp_left = 0;
    if (civ::a_ExpansionGet) {
        if (void* ex = skg::cdecl_call<void*>(civ::a_ExpansionGet); ex && skg::readable(ex, 0xB4)) {
            int32_t left = F<int32_t>(ex, 0xB0);
            if (left > 0 && left <= 64)
                exp_left = (int)left;
        }
    }

    snprintf(b, sizeof b,
             "civ_rivals: fix=%d active=%d assigned=%d saved=%u swap=%d player_pol=0x%08X api_pol=0x%08X player_money=%.0f "
             "takeovers=%u reclaimed=%u ai_blocked=%u swap_hits=%u cap_blocked=%u conv_blocked=%u sw_blocked=%u sw_borrow=%u "
             "pvp_allowed=%u pvp_blocked=%u war_captures=%u gifts=%u/%u spice=%u diplo_gifts=%u diplo_spends=%u "
             "inf_buy=%u inf_turn=%u inf_prot=%u inf_smooth=%u inf_trade=%u inf_diplo=%u rel_readbacks=%u "
             "assign_tx=%u assign_rx=%u npcrel_tx=%u npcrel_rx=%u "
             "race_ended=%d draft_started=%d draft_applied=%u draft_payouts=%u transition_ready=%d "
             "spec_converted=%u spec_picked=%u sw_spent=%u sw_refused_funds=%u designs_synced=%u exp_left=%d\n",
             (int)g_fix_rivals_civ, (int)active(), assigned_n, (unsigned)g_saved_nations.by_key.size(), (int)g_swap_applied,
             (unsigned)cur_pol, (unsigned)api_pol, cur_money, g_st.takeovers, g_st.reclaimed, g_st.ai_blocked,
             g_st.swap_hits, g_st.cap_blocked, g_st.conv_blocked, g_st.sw_blocked, g_st.sw_guest_borrows,
             g_st.pvp_allowed, g_st.pvp_blocked, g_st.war_captures, g_st.gifts_done, g_st.gifts_rejected,
             g_st.spice_gifts, g_st.diplo_gifts, g_st.diplo_spends, g_st.inf_bought, g_st.inf_turned, g_st.inf_protected, g_st.inf_smoothed,
             g_st.inf_trade, g_st.inf_diplomacy, g_st.rel_readbacks, g_st.assign_tx, g_st.assign_rx, g_st.npcrel_tx,
             g_st.npcrel_rx, (int)g_race_ended, (int)g_draft_started, g_st.draft_applied, g_st.draft_payouts,
             (int)g_transition_ready, g_st.spec_converted, g_st.spec_picked, g_st.sw_spent, g_st.sw_refused_funds,
             g_st.designs_synced, exp_left);
    std::string out = b;

    for (int i = 0; i < kMaxPlayers; i++) {
        if (!g_nations[i].assigned)
            continue;
        void* c = civ_by_pol(g_nations[i].pol_id);
        auto cs = c ? civ::vec_of((uint8_t*)c + civ::kCivCities) : std::vector<void*>{};
        int nc = (int)cs.size();
        int nv = c ? (int)civ::vec_of((uint8_t*)c + 0xB0).size() : 0;
        float mw = (c && skg::readable(c, kCivWealth + 4)) ? F<float>(c, kCivWealth) : g_nations[i].wealth;
        int cap_sp = (!cs.empty() && skg::readable(cs[0], civ::kCitySpecialty + 4)) ? F<int>(cs[0], civ::kCitySpecialty)
                                                                                   : (int)g_nations[i].cap_specialty;
        int cap_inc = (!cs.empty() && skg::readable(cs[0], 0x67C)) ? F<int>(cs[0], 0x678) : -1;
        snprintf(b, sizeof b, "  nation p=%d pol=0x%08X cities=%d vehs=%d wealth=%.0f cap=(%.1f %.1f %.1f) spec=%d inc=%d\n", i,
                 (unsigned)g_nations[i].pol_id, nc, nv, mw, g_nations[i].cap_pos.x, g_nations[i].cap_pos.y,
                 g_nations[i].cap_pos.z, cap_sp, cap_inc);
        out += b;
    }
    if (is_host()) {
        for (const auto& [pol, arr] : g_npc_rels.scores) {
            snprintf(b, sizeof b, "  npcrel pol=0x%08X p0=%.2f p1=%.2f p2=%.2f p3=%.2f\n", (unsigned)pol, arr[0], arr[1],
                     arr[2], arr[3]);
            out += b;
        }
    } else {
        uint32_t mp = guest_my_pol();
        for (const auto& [pol, sc] : g_guest_npc_rels) {
            float live = mp ? rel_get(pol, mp) : 0.0f;
            snprintf(b, sizeof b, "  npcrel pol=0x%08X synced=%.2f live=%.2f\n", (unsigned)pol, sc, live);
            out += b;
        }
    }
    const auto& dr = rivals::draft_state();
    if (dr.active && !dr.items.empty()) {
        out += "  draft_items:";
        for (const auto& it : dr.items) {
            snprintf(b, sizeof b, " 0x%08X", (unsigned)it.id);
            out += b;
        }
        out += "\n";
    }
    return out;
}

} // namespace civ_rivals
