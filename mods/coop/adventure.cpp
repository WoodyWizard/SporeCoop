// Co-op Galactic Adventures (WP-A of 0.7.99, BUG-1474 / BUG-0793; design inspired by SporeCoop Lineages PR #196 by
// PandizeLive and SporeCoopGA by WoodyWizard, adapted to SporeCoop's verified hooks, LiveRef, CallGuard, Lifecycle,
// and family-minor gates).
//
// E-A (adventure.shared):
//   Hooks ScenarioCreditGoal (0xF1ACF0), ScenarioPlay_SetCurrentAct (0xF1EE70), ScenarioPlay_SetState (0xF1A9C0).
//   Host maintains a monotonic run journal (goal credits, act changes, host win/loss outcome, non-creature scenario
//   object deaths), broadcasts entries on MSG_ADVENTURE (79, creature 1.4), and replays entries on late join / rejoin.
//   Guest forwards non-defeat goal credits to host (defeat credits of named objects stay native), holds its own local
//   SetState(6) while host plays, and replays host commits in strict sequence order.
//
// E-B (adventure.host_actors, adventure.hit_forward, adventure.guest_extras, adventure.body_side):
//   Host streams live scenario creatures at 10 Hz (delta + 1 Hz full refresh) keyed by host serial (+0x24) and
//   (marker +0x18 hash, class +0x1C). Guest keeps its native scenario objects (avoiding the 0xC0714E act-setup fault
//   and preserving class-targeted defeat goals), pairs each host actor with the nearest unpaired local creature of the
//   same (marker, class) within 12 m, suppresses ONLY NPCTickAI on paired creatures while the stream flows, drives
//   them with the puppet/kinematic driver, mirrors host Die, forwards guest captain hits to host, and destroys
//   unpaired guest leftover creatures after 5 s. On host, partner captain puppets receive the captain's political ID
//   (+0x30) each tick so host enemy AI (npc.cpp ai_target) attacks partner captains too.
#include "adventure.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <unordered_set>

#include "adventure_logic.h"
#include "pause_guard_rt.h"
#include "world.h"
#include "call_guard.h"
#include "creations.h"
#include "driver.h"
#include "fixes.h"
#include "game.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/interp.h"
#include "net/protocol.h"
#include "party_difficulty.h"
#include "settings.h"
#include "modsdk_hooks.h"
#include "space_ext.h"
#include "sporekit_game.hpp"

namespace adventure {

// ---------------- COOP_FIX switches ----------------
static bool g_shared_fix = true;
COOP_FIX("adventure.shared", "BUG-0793 BUG-1474", g_shared_fix,
         "adventure: shared Galactic Adventures run journal (goals, acts, win/loss outcome, late-join replay)");

static bool g_host_actors_fix = true;
COOP_FIX("adventure.host_actors", "BUG-1474", g_host_actors_fix,
         "adventure: host simulates adventure creatures; guest pairs by (marker, class) within 12 m, skips NPCTickAI on paired creatures, drives them, and mirrors Die");

static bool g_hit_forward_fix = true;
COOP_FIX("adventure.hit_forward", "BUG-1474", g_hit_forward_fix,
         "adventure: guest captain hits on paired adventure enemies forward to the host for authoritative damage and defeat-goal credit");

static bool g_guest_extras_fix = true;
COOP_FIX("adventure.guest_extras", "BUG-1474", g_guest_extras_fix,
         "adventure: guest removes unpaired leftover adventure creatures after 5 s while the host actor stream runs");

static bool g_body_side_fix = true;
COOP_FIX("adventure.body_side", "BUG-1474", g_body_side_fix,
         "adventure: host sets partner captain puppet political ID (+0x30) so adventure enemies attack partner captains too");

static bool g_quick_join_fix = true;
COOP_FIX("adventure.quick_join", "BUG-1607", g_quick_join_fix,
         "adventure: host announces active Quick Play adventure (title & resource key) so guests see a clear F9 hint and 1-click Join Adventure button");

static bool g_guest_leader_fix = true;
COOP_FIX("adventure.guest_leader", "BUG-1653", g_guest_leader_fix,
         "adventure: deterministic leader election lets guests run shared adventures and receive Quick Play invites even when the host is outside");

static bool g_play_full_fix = true;
COOP_FIX("adventure.play_full", "BUG-1653 BUG-1670", g_play_full_fix,
         "adventure: sync delta goals, UncreditGoal, destructible props/powerups/gates/vehicles, captain abilities/socials/posse, poison DoT, pause/speed, and guest respawn");

static bool g_target_party_captains_fix = true;
COOP_FIX("adventure.target_party_captains", "BUG-1880", g_target_party_captains_fix,
         "adventure: match living partner captain puppets for authored player-team behavior targets on the run leader");

static bool g_hud_dialog_sync_fix = true;
COOP_FIX("adventure.hud_and_dialog_sync", "BUG-2049", g_hud_dialog_sync_fix,
         "adventure: sync follower enemy HP rollovers, act countdown/elapsed timers, defeat fail reason, and Talk-To NPC speech bubbles");

static bool g_downed_hud_fix = true;
COOP_FIX("adventure.downed_hud", "BUG-2050", g_downed_hud_fix,
         "adventure: expose downed captain timer/revive HUD, partner DOWN tags, and shared party lives counter");

constexpr uint8_t kAbTalkBubble = 10; // BUG-2049: backward-compatible ext::K_ABILITY_FX sub-op (dropped by older peers)

// ---------------- Constants & Game Layout ----------------
constexpr uint32_t kCreatureNoun = 0x018EB45Eu;
constexpr uint32_t kBuildingNoun = 0x070703B3u;
constexpr uint32_t kPropNounA = 0x018C88E4u;    // destructible crates, explosive barrels, gates, powerups
constexpr uint32_t kPropNounB = 0x03A2511Eu;    // mines, grenades, carryable scenario props
constexpr uint32_t kVehicleNoun = 0x018C6DE8u;  // Galactic Adventures vehicles
constexpr uint32_t kBuildingType = 0x070704DBu;
constexpr uint32_t kCombatantType = 0x013F94D4u;
constexpr uint32_t kSpatialType = 0x01186577u;
constexpr uint32_t kGameDataType = 0x017F243Bu;    // cGameData::TYPE (via cSpatialObject vt+0xB8 Cast)
constexpr uint32_t kLocomotiveType = 0x0116DD1Bu;  // cLocomotiveObject::TYPE expected by cCreatureBase_ApplyImpulse
constexpr uint32_t kCreatureBaseType = 0xCE9F6639u;
constexpr uint32_t kPowerupTypeA = 0x0175CDC9u;
constexpr uint32_t kPowerupTypeB = 0x03A25119u;
constexpr uint32_t kScenarioPowerupIface = 0x08367427u; // IScenarioPowerup interface expected by Explode/OpenGate (0x00F24910)
constexpr uintptr_t kBuildingCombatOff = 0x120;
constexpr uintptr_t kScenarioMarkerOff = 0x18; // cGameData +0x18: cScenarioMarker*
constexpr uintptr_t kScenarioClassOff = 0x1C;  // cGameData +0x1C: int32 scenario class (-1 = none)
constexpr uintptr_t kGoalStride = 0x1AC;       // cScenarioPlayMode +0x64/+0x68 goal vector stride
constexpr double kActorSendPeriod = 0.1;       // 10 Hz leader actor/vehicle stream
constexpr double kActorFullRefresh = 1.0;      // 1 Hz full refresh for late join / UDP loss recovery
constexpr double kHelloPeriod = 1.0;           // 1 Hz follower hello while syncing
constexpr double kBuildingPollPeriod = 0.25;   // 4 Hz non-creature scenario object damage/death poll

// ---------------- Hook Trampolines & Call Guards ----------------
typedef void(SK_THISCALL* CreditGoal_t)(void* play, void* goal, void* spatial1, void* spatial2);
typedef void(SK_THISCALL* UncreditGoal_t)(void* play, void* goal, void* spatial);
typedef void(__cdecl* DestroyCollectedItem_t)(void* obj, void* spatial);
typedef void(SK_THISCALL* SetCurrentAct_t)(void* play, int act, bool skip_setup);
typedef void(SK_THISCALL* SetState_t)(void* play, int state);
typedef void(SK_THISCALL* RestartPlayMode_t)(void* sm);
typedef void(__cdecl* ReactToPowerup_t)(void* obj1, void* obj2, void* contact);
typedef void(__cdecl* ActivateGate_t)(void* creature, void* key_powerup, void* gate_powerup);
typedef void(__cdecl* PowerupExplode_t)(void* powerup, void* attacker_combatant);
typedef void(SK_THISCALL* OnPickUpDrop_t)(void* play, void* creature, void* item);
typedef bool(SK_THISCALL* CreatureAbilityHit_t)(void* attacker, void* target_combatant, uint32_t ability_idx,
                                                uint32_t arg3);
typedef uint32_t(SK_THISCALL* CreatureSocialSuccess_t)(void* session, void* npc, void* other);
typedef bool(SK_THISCALL* PosseAddMember_t)(void* posse, void* creature);
typedef void(SK_THISCALL* OnLoseAlly_t)(void* play, void* creature);
typedef void(SK_THISCALL* SetSpeed_t)(void* tm, int speed_idx);
typedef bool(SK_CDECL* MatchesBehaviorTarget_t)(void* candidate, const void* target);
typedef void(SK_CDECL* ExplosionDelayExpiry_t)(void* timer);
typedef void(SK_THISCALL* CompleteAct_t)(void* play);
typedef void(SK_CDECL* ShowTalkBubble_t)(void* npc);

static CreditGoal_t o_CreditGoal;
static UncreditGoal_t o_UncreditGoal;
static DestroyCollectedItem_t o_DestroyCollectedItem;
static SetCurrentAct_t o_SetCurrentAct;
static SetState_t o_SetState;
static RestartPlayMode_t o_RestartPlayMode;
static ReactToPowerup_t o_ReactToPowerup;
static ActivateGate_t o_ActivateGate;
static PowerupExplode_t o_PowerupExplode;
static OnPickUpDrop_t o_OnPickUp;
static OnPickUpDrop_t o_OnDrop;
static CreatureAbilityHit_t o_CreatureAbilityHit;
static CreatureSocialSuccess_t o_CreatureSocialSuccess;
static PosseAddMember_t o_PosseAddMember;
static OnLoseAlly_t o_OnLoseAlly;
static SetSpeed_t o_SetSpeed;
static MatchesBehaviorTarget_t o_MatchesBehaviorTarget;
static ExplosionDelayExpiry_t o_ExplosionDelayExpiry;
static ExplosionDelayExpiry_t o_ArmedFuseExpiry;
static CompleteAct_t o_CompleteAct;
static ShowTalkBubble_t o_ShowTalkBubble;
// P1-44 + Guardrail #2: Verified EP1 SporeApp.exe (dc04aee5) return addresses of MatchesBehaviorTarget (0x00C7D230) callers:
// 0x00EC0CF5 (0x00EC0C90 case 1 nearby trigger), 0x00EC0D49 (0x00EC0C90 case 2 attacked-by trigger for Retaliate),
// 0x00EC0E92 (0x00EC0C90 case 5 alert-range trigger), 0x00EC0F70 / 0x00EC0F8F / 0x00EC1032 (0x00EC0F00 Attack),
// 0x00EC14F7 (0x00EC1490 Retaliate, decomp FUN_00ec1500), 0x00EC16BA (0x00EC1600 Follow/Flee/Socialize, decomp FUN_00ec1670),
// 0x00C7D9B7 (0x00C7D9B2 cTargetList::FindTarget). Do NOT add 0x00EC135F (DeliverHeldItem) or 0x00EC0C73 (no-op).
static uintptr_t g_match_ret[9] = {};
// Verified EP1 SporeApp.exe (dc04aee5) armed-fuse timer callback called by FlushPowerupTimers (0x00F20310):
// cdecl void(void* timer) plain ret (0xF20856), reads timer+0x04 (mpObject).
constexpr uintptr_t kEp1ArmedFuseExpiry = 0x00F20810u;
// Verified EP1 SporeApp.exe (dc04aee5) eastl::set<uint32_t>::insert on goal+0x08 (mVisitedObjects for Kind 1/7):
// thiscall void*(void* set_at_goal_plus_8, uint32_t out_pair[2], const uint32_t* object_serial) ret 8 (0xA183DF).
constexpr uintptr_t kEp1GoalVisitedInsert = 0x00A183C0u;
static uintptr_t a_GoalVisitedInsert;
static uintptr_t a_JumpToAct;
static uintptr_t a_CompleteAct;
static uintptr_t a_GetNumActs;
static uintptr_t a_GetClass;
static uintptr_t a_GetObjectType;
static uintptr_t a_CreateObjectInstance;
static uintptr_t a_ScenarioObjectActSetup;
static uintptr_t a_ScenarioModePtr;
static uintptr_t a_ScenarioRequestReset;
static uintptr_t a_StateManagerGet;
static uintptr_t a_DropItem;
static uintptr_t a_HoldObject;
static uintptr_t a_OpenGate;
// Verified EP1 SporeApp.exe (dc04aee5) 0x00F1B140 (SporeBin cScenarioPlayMode::Unlink 0x00F1B260, delta -0x120):
// thiscall void(cScenarioPlayMode* pm, void* gateObj, void* keyObj, void* creature) ret 0xC (0xF1B1C0);
// called by ActivateGate (0x00F23AB0) at 0x00F23B02 to credit Kind 6 and clear goal+0x01 on Kind 6 & Kind 8 goals.
constexpr uintptr_t kEp1ScenarioPlayUnlink = 0x00F1B140u;
static uintptr_t a_ScenarioPlayUnlink;
// P1-43: Verified EP1 SporeApp.exe (dc04aee5) teleporter helpers (delta -0x130 vs decomp FUN_00f21310 / FUN_00f23300):
// FindTeleporterDest (0x00F211E0): cdecl bool(void* pwu, float out_pos[3], float out_orient[4]) plain ret (0xF21279/0xF212BA).
// TeleportCreature (0x00F231D0): cdecl void(void* pwu, void* creature, const float pos[3], const float orient[4], uint32_t is_player)
// plain ret (0xF23271); moves and plays arrival FX for one creature only without iterating GetPosseMembers().
constexpr uintptr_t kEp1FindTeleporterDest = 0x00F211E0u;
constexpr uintptr_t kEp1TeleportCreature = 0x00F231D0u;
static uintptr_t a_FindTeleporterDest;
static uintptr_t a_TeleportCreature;
static uintptr_t a_GameDataScenarioObj;
// P1-45: Verified EP1 SporeApp.exe (dc04aee5) 0x00F1B610 (decomp PB::SetMode 0x00F1B730, delta -0x120):
// thiscall void(cScenarioPlayMode* pm, int32_t goal_slot, void* goal_ptr, int32_t fail_reason) ret 0xC (0xF1B6DE).
// Writes *(int*)(cScenarioMode->f7c + 0x0C) = goal_slot, fills ws54 for fail reasons 0..3, sets f_b0, and calls SetState(6).
constexpr uintptr_t kEp1ScenarioPlaySetFailMode = 0x00F1B610u;
static uintptr_t a_SetFailMode;
// P1-46: Verified EP1 SporeApp.exe (dc04aee5) cScenarioData mTabA (+0x90) / mTabB (+0xB0) helpers:
// FindMarkerObj (0x00F3D620): thiscall void*(void* data, void* marker) ret 4 (0xF3D676).
// MapObjToKeyOp (0x00B475C0): thiscall uint32_t*(void* mTabA, void** pObj) ret 4 (0xB47617).
// MapKeyToObjOp (0x00B70020): thiscall void**(void* mTabB, const uint32_t* pKey) ret 4 (0xB70096).
// IntrusivePtrAssign (0x00B5FAB0): thiscall void**(void** pSlot, void* newObj) ret 4 (0xB5FADF).
constexpr uintptr_t kEp1FindMarkerObj = 0x00F3D620u;
constexpr uintptr_t kEp1MapObjToKeyOp = 0x00B475C0u;
constexpr uintptr_t kEp1MapKeyToObjOp = 0x00B70020u;
constexpr uintptr_t kEp1IntrusivePtrAssign = 0x00B5FAB0u;
static uintptr_t a_FindMarkerObj;
static uintptr_t a_MapObjToKeyOp;
static uintptr_t a_MapKeyToObjOp;
static uintptr_t a_IntrusivePtrAssign;
static uintptr_t a_ApplyImpulse;
static uintptr_t a_CreatureStun;
static uintptr_t a_OnBefriend;
static uintptr_t a_SpeciesRelMgrGet;
static uintptr_t a_SpeciesRelApplyEvent;
static uintptr_t a_PosseGet;
static uintptr_t a_PosseRemove;
static uintptr_t a_OnAlly;
static uintptr_t a_TimeManagerGet;
static uintptr_t a_TimeManagerPause;
static uintptr_t a_TimeManagerResume;
static uintptr_t a_TimeManagerPauseCount;
static uintptr_t a_RolloverParam;
static uintptr_t a_ShowRollover;
static uintptr_t a_SetFailReason;
static uintptr_t a_UpdateTimer;
static uintptr_t a_ShowTalkBubble;
static uintptr_t a_BubbleMgrPtr;
static uintptr_t a_CanShowTalkBubble;
static uint32_t g_lose_ally_calls = 0;
static bool g_scenario_tearing_down = false;

static bool g_adv_applying = false;
CALL_GUARD("adventure.applying", g_adv_applying);
static bool g_adv_applying_outcome = false;
CALL_GUARD("adventure.applying_outcome", g_adv_applying_outcome);
static int g_in_set_act = 0;
CALL_GUARD_DEPTH("adventure.set_act", g_in_set_act);
static bool g_in_damage_mirror = false;
CALL_GUARD("adventure.damage_mirror", g_in_damage_mirror);
static bool g_adv_restarting = false;
CALL_GUARD("adventure.restarting", g_adv_restarting);
static int g_in_restart_playmode = 0;
CALL_GUARD_DEPTH("adventure.in_restart", g_in_restart_playmode);
static FxRecvFn g_fx_recv = nullptr;
static bool g_in_prop_mirror = false;
CALL_GUARD("adventure.prop_mirror", g_in_prop_mirror);
static bool g_in_ability_mirror = false;
CALL_GUARD("adventure.ability_mirror", g_in_ability_mirror);
static bool g_in_time_sync = false;
CALL_GUARD("adventure.time_sync", g_in_time_sync);
static bool g_applying_talk = false;
CALL_GUARD("adventure.applying_talk", g_applying_talk);
static bool g_suppress_goal_credit = false;
CALL_GUARD("adventure.suppress_goal_credit", g_suppress_goal_credit);
static bool g_adv_draining_jobs = false;
CALL_GUARD("adventure.draining_jobs", g_adv_draining_jobs);

// ---------------- Module State ----------------
static const SkHost* H;
static SkMod* M;
static Ctx C;

static uint32_t g_run_nonce = 0;
static uint32_t g_visitor_nonce = 0;
static void* g_last_playmode = nullptr;
static int32_t g_last_completed = -1;
static int32_t g_last_play_state = -1;
static uint32_t g_guest_finished_run = 0;
static uint32_t g_restart_queued_run = 0;
static double g_restart_queued_at = -1e9;

// E-A journals
static HostJournal g_host_journal;
static GuestJournal g_guest_journal;
static RunVisitors g_visitors;
static double g_last_hello_sent = -1e9;
static int32_t g_jump_queued_act = -1;
static double g_jump_queued_at = -1e9;

// Non-creature destructible object tracking (buildings, turrets, crates/barrels/mines/grenades, vehicles)
struct BuildingWatch {
    game::LiveRef ref;
    uint32_t obj_id = 0;
    int32_t class_id = -1;
    uint8_t prop_kind = 0; // 0 building/turret, 1 prop/crate/barrel/mine, 2 vehicle
    float hp = 0.f;
    float max_hp = 0.f;
    bool hurt = false;
    bool dead_counted = false;
};
static std::unordered_map<uint32_t, BuildingWatch> g_buildings; // local serial -> watch
static std::unordered_map<uint32_t, uint8_t> g_local_bldg_deaths; // obj_id -> local deaths seen
static std::unordered_map<uint32_t, uint8_t> g_mirrored_bldg_deaths; // obj_id -> deaths applied from remote
static double g_last_bldg_poll = -1e9;

// Deterministic leader election & guest-to-guest presence (BUG-1653, BUG-2172)
static PeerElection g_host_election; // maintained on Host (peer 0) across all peers even when Host is outside kScenario
static InviteBook g_invite_book;     // per-source active Quick Play invitations (stable selection + deliberate switching)
static std::map<uint8_t, wire::adventure::HostAdventure> g_relayed_adv; // Host: last K_HOST_ADV relayed per guest
static uint8_t g_leader_id = kNoLeader;                            // local peer's current mission leader
static uint8_t g_election_member_count = 0;                        // latest K_LEADER_INFO mission participant count
static bool g_seen_v087_leader = false;                            // true once v0.8.7+ K_LEADER_INFO received this session
static wire::Key3 g_presence_sent_mission;
static bool g_presence_sent_active = false;
static bool g_presence_sent_invite = false;
static double g_last_presence_sent = -1e9;

// Captain downed/respawn, shared party lives, Poison Blade DoT ticks, & GA time/gather state (BUG-1653, BUG-1670, BUG-1816)
static GuestRespawnState g_guest_respawn;
static PartyLivesState g_party_lives;
static bool g_remote_paused = false;
static int g_leader_speed_idx = 0;
static double g_speed_notice_at = -1e9;
static double g_act_gather_until = -1e9;
static bool g_act_gather_has_pos = false;
static net::Vec3 g_act_gather_pos{};
static creations::Key g_last_own_captain{};
static double g_last_vehicle_send = -1e9;
static VehicleStreamRotator g_vehicle_rotator;
static std::unordered_map<uint32_t, game::LiveRef> g_paired_vehicles; // host_key -> local vehicle LiveRef
static std::unordered_map<uint32_t, uint32_t> g_vehicle_local_to_host; // local vehicle serial -> host_key (BUG-1738)
static RetiredVehicleKeys g_retired_vehicles;                          // dead/deleted vehicle host_keys in current run (BUG-2167)
static FollowerProposalDedup g_proposal_dedup;                         // follower goal proposal dedup (BUG-1737)
static Kind6HoldTracker g_kind6_holds;                                 // per-peer Kind 6 hold tracker (prevents ping-pong)
static PoisonDotTracker g_poison_dots;                                 // deduplicated 0.25 s Poison Blade DoTs (damageType 7)
static std::unordered_map<uint32_t, game::LiveRef> g_poison_dot_refs;  // target serial -> LiveRef for active DoTs

// E-B host actor stream
struct HostActorSent {
    float pos[3] = {};
    float rot[4] = {};
    float hp = -1.f;
    uint8_t flags = 0;
    double sent_at = -1e9;
};
static std::unordered_map<uint32_t, HostActorSent> g_host_actors_sent; // host_key -> last sent
static std::vector<wire::adventure::ActorAnim> g_adv_anim_out;         // host: per-frame creature animations to relay
static double g_last_actor_send = -1e9;
static double g_last_actor_full = -1e9;

// E-B guest pairing & driving
struct DrivenActor {
    uint32_t host_key = 0;
    uint32_t marker_hash = 0;
    int32_t class_id = -1;
    game::LiveRef ref;
    net::SnapshotBuffer buf;
    drive::State ds;
    float last_hp = 0.f;
    float last_max_hp = 0.f;
    uint8_t last_flags = 0;
    net::Vec3 last_pos{};
    net::Quat last_rot{0.f, 0.f, 0.f, 1.f};
    double last_rx = -1e9;
    double last_drop_at = -1e9;
    bool host_ever_held = false;
    bool death_mirrored = false;
    bool death_queued = false;
};
static ActorPairing g_pairing;
static std::unordered_map<uint32_t, DrivenActor> g_driven; // host_key -> driven state
static UnpairedHostTracker g_unpaired_hosts;
// P1-46: Tracks SpawnMissingActor creatures by act so unregistered spawns are destroyed cleanly on act changes.
struct SpawnedMissingRef {
    int32_t act = 0;
    uint32_t host_key = 0;
    game::LiveRef ref;
    bool registered_in_tab = false;
};
static std::vector<SpawnedMissingRef> g_spawned_missing;
static double g_now = 0.0;

// Deferred outside-frame native simulation queue (BUG-1740, SGA-05, SGA-22, PRB-08:
// never run spawns/explosions/UTFWin/SetState/apply_damage/play_death/anims/vehicles inside Present)
enum class AdvJobKind : uint8_t {
    CreditGoal = 1,
    UncreditGoal = 2,
    KillBuilding = 3,
    ApplyOutcome = 4,
    PropEvent = 5,
    AbilityFx = 6,
    SpawnMissingActor = 7,
    DestroyExtraCreature = 8,
    DropNpcItem = 9,
    VehicleKill = 10,
    ShowRollover = 11,
    SyncTimers = 12,
    TimeSync = 13,
    ApplyHit = 14,
    MirrorCreatureDeath = 15,
    PlayActorAnim = 16,
    SyncVehicles = 17,
    RestoreGoal = 18,
};
struct DeferredActorAnim {
    game::LiveRef ref;
    uint32_t anim = 0;
    uint8_t how = 0;
    uint8_t a = 0;
    int32_t b = 0;
};
struct AdvNativeJob {
    AdvJobKind kind = AdvJobKind::CreditGoal;
    uint32_t run_id = 0;
    wire::adventure::GoalData goal;
    uint32_t obj_id = 0;
    uint8_t deaths = 0;
    uint32_t death_seq = 0;
    uint8_t outcome_state = 0;
    int32_t outcome_act = -1;
    int32_t fail_reason = 0;
    bool has_fail_reason = false;
    int32_t fail_goal_slot = -1;
    int32_t fail_goal_type = 0;
    int32_t act_timer_ms = 0;
    int32_t elapsed_ms = 0;
    ext::PropEvent prop;
    ext::AbilityFx ability;
    uint8_t ability_from = 0xFF;
    ext::TimeSync time_sync;
    uint8_t time_sync_from = 0xFF;
    UnpairedHostActor spawn_actor;
    int32_t spawn_act = 0;
    game::LiveRef target_ref;
    uint32_t local_id = 0;
    double unpaired_since = 0.0;
    uint8_t hit_from_peer = 0xFF;
    float hit_damage = 0.f;
    int hit_dmg_type = 0;
    bool hit_from_poison = false;
    uint32_t hit_target_serial = 0;
    net::Vec3 vec_pos{};
    net::Quat vec_rot{0.f, 0.f, 0.f, 1.f};
    std::vector<DeferredActorAnim> actor_anims;
    PendingVehicleSync vehicles;
};
constexpr size_t kMaxAdvNativeJobs = 256;
static std::deque<AdvNativeJob> g_adv_jobs;
static bool g_adv_drain_queued = false;
static void drain_adv_jobs_task(void*);
static bool queue_adv_job(AdvNativeJob job)
{
    // SGA-05: Clear stale jobs immediately whenever run_id changes.
    if (job.run_id != 0 && !g_adv_jobs.empty()) {
        for (auto it = g_adv_jobs.begin(); it != g_adv_jobs.end();) {
            if (it->run_id != 0 && it->run_id != job.run_id)
                it = g_adv_jobs.erase(it);
            else
                ++it;
        }
    }

    // Coalesce idempotent/snapshot jobs in place so long Esc pauses (state == 4) never overflow
    // kMaxAdvNativeJobs and drop combat, goal, or outcome jobs.
    bool coalesced = false;
    if (job.kind == AdvJobKind::SyncVehicles) {
        for (auto& existing : g_adv_jobs) {
            if (existing.kind == AdvJobKind::SyncVehicles && existing.run_id == job.run_id) {
                existing.vehicles.merge_from(job.vehicles);
                coalesced = true;
                break;
            }
        }
    } else if (job.kind == AdvJobKind::PlayActorAnim) {
        for (auto& existing : g_adv_jobs) {
            if (existing.kind == AdvJobKind::PlayActorAnim && existing.run_id == job.run_id) {
                existing.actor_anims = std::move(job.actor_anims);
                coalesced = true;
                break;
            }
        }
    } else if (job.kind == AdvJobKind::SyncTimers) {
        for (auto& existing : g_adv_jobs) {
            if (existing.kind == AdvJobKind::SyncTimers && existing.run_id == job.run_id) {
                existing.act_timer_ms = job.act_timer_ms;
                existing.elapsed_ms = job.elapsed_ms;
                coalesced = true;
                break;
            }
        }
    } else if (job.kind == AdvJobKind::ShowRollover) {
        for (const auto& existing : g_adv_jobs) {
            if (existing.kind == AdvJobKind::ShowRollover && existing.run_id == job.run_id &&
                existing.target_ref.serial == job.target_ref.serial) {
                coalesced = true;
                break;
            }
        }
    } else if (job.kind == AdvJobKind::SpawnMissingActor) {
        for (const auto& existing : g_adv_jobs) {
            if (existing.kind == AdvJobKind::SpawnMissingActor && existing.run_id == job.run_id &&
                existing.spawn_actor.host_key == job.spawn_actor.host_key) {
                coalesced = true;
                break;
            }
        }
    } else if (job.kind == AdvJobKind::DestroyExtraCreature) {
        for (const auto& existing : g_adv_jobs) {
            if (existing.kind == AdvJobKind::DestroyExtraCreature && existing.run_id == job.run_id &&
                existing.local_id == job.local_id) {
                coalesced = true;
                break;
            }
        }
    } else if (job.kind == AdvJobKind::DropNpcItem) {
        for (const auto& existing : g_adv_jobs) {
            if (existing.kind == AdvJobKind::DropNpcItem && existing.run_id == job.run_id &&
                existing.target_ref.serial == job.target_ref.serial) {
                coalesced = true;
                break;
            }
        }
    } else if (job.kind == AdvJobKind::TimeSync) {
        for (auto& existing : g_adv_jobs) {
            if (existing.kind == AdvJobKind::TimeSync && existing.run_id == job.run_id &&
                existing.time_sync.op == job.time_sync.op) {
                existing.time_sync = job.time_sync;
                existing.time_sync_from = job.time_sync_from;
                coalesced = true;
                break;
            }
        }
    } else if (job.kind == AdvJobKind::MirrorCreatureDeath) {
        for (const auto& existing : g_adv_jobs) {
            if (existing.kind == AdvJobKind::MirrorCreatureDeath && existing.run_id == job.run_id &&
                existing.obj_id == job.obj_id) {
                coalesced = true;
                break;
            }
        }
    }

    if (!coalesced) {
        if (g_adv_jobs.size() >= kMaxAdvNativeJobs) {
            if (job.kind != AdvJobKind::ApplyOutcome)
                return false;
            g_adv_jobs.pop_front();
        }
        g_adv_jobs.push_back(std::move(job));
    }
    if (!g_adv_drain_queued && H &&
        !should_hold_adv_jobs_queue(play_state_now(), pause_guard::no_mp_pause_enabled())) {
        g_adv_drain_queued = true;
        H->run_outside_frame(drain_adv_jobs_task, nullptr);
    }
    return true;
}

// Diagnostics counters
static uint32_t g_goals_sent = 0, g_goals_applied = 0, g_acts_sent = 0, g_acts_applied = 0;
static uint32_t g_outcomes_sent = 0, g_outcomes_applied = 0, g_guest_fail_held = 0;
static uint32_t g_hits_forwarded = 0, g_hits_applied = 0, g_deaths_mirrored = 0, g_extras_removed = 0;
static uint32_t g_missing_spawned = 0;
static uint32_t g_actor_batches_tx = 0, g_actor_batches_rx = 0;
static uint32_t g_uncredits_sent = 0, g_uncredits_applied = 0;
static uint32_t g_props_tx = 0, g_props_rx = 0, g_abilities_tx = 0, g_abilities_rx = 0;
static uint32_t g_respawns = 0, g_time_syncs = 0, g_vehicle_batches = 0;
static uint32_t g_target_matches = 0, g_stale_explosions_blocked = 0;
[[maybe_unused]] static uint32_t g_talk_bubbles_tx = 0, g_talk_bubbles_rx = 0;
[[maybe_unused]] static uint32_t g_timer_syncs_tx = 0, g_timer_syncs_rx = 0;

// BUG-2049 / BUG-2050 / P1-45: act timer sync, defeat fail reason & goal metadata, and local downed revive progress state.
static double g_last_timer_sync_tx = -1e9;
static int32_t g_host_outcome_fail_reason = 0;
static int32_t g_host_outcome_fail_goal_slot = -1;
static int32_t g_host_outcome_fail_goal_type = 0;
static int32_t g_guest_outcome_fail_reason = 0;
static bool g_guest_has_fail_reason = false;
static int32_t g_guest_outcome_fail_goal_slot = -1;
static int32_t g_guest_outcome_fail_goal_type = 0;
static float g_local_revive_pct = 0.f;

static void reset_hud_dialog_sync_state()
{
    g_last_timer_sync_tx = -1e9;
    g_host_outcome_fail_reason = 0;
    g_host_outcome_fail_goal_slot = -1;
    g_host_outcome_fail_goal_type = 0;
    g_guest_outcome_fail_reason = 0;
    g_guest_has_fail_reason = false;
    g_guest_outcome_fail_goal_slot = -1;
    g_guest_outcome_fail_goal_type = 0;
    g_local_revive_pct = 0.f;
}
LIFECYCLE_STATE("adventure.hud_sync", lifecycle::kSession | lifecycle::kWorld, &g_hud_dialog_sync_fix,
                reset_hud_dialog_sync_state, []() -> size_t {
                    return (g_guest_has_fail_reason ? 1u : 0u) + (g_local_revive_pct > 0.f ? 1u : 0u);
                });
LIFECYCLE_STATE("adventure.spawned_missing", lifecycle::kSession | lifecycle::kWorld, &g_host_actors_fix,
                []() { g_spawned_missing.clear(); }, []() -> size_t { return g_spawned_missing.size(); });

// Quick Play adventure invite state (BUG-1607)
struct HostAdvInvite {
    bool active = false;
    wire::Key3 raw_key;
    wire::Key3 mission;
    std::string title;
    bool have_local = false;
};
static HostAdvInvite g_host_adv_sent; // host: last K_HOST_ADV broadcast
static HostAdvInvite g_host_adv;      // guest: latest K_HOST_ADV received from host
static DeferredAdventureJoin g_adv_join;

static void withdraw_invite()
{
    g_host_adv = {};
    g_adv_join.cancel();
    g_relayed_adv.clear();
}

static void clear_invite_state()
{
    g_host_adv_sent = {};
    g_invite_book.clear();
    withdraw_invite();
}

SESSION_STATE("adventure.invite", nullptr, clear_invite_state, []() -> size_t {
    return (g_host_adv.active ? 1u : 0u) + (g_host_adv_sent.active ? 1u : 0u) + g_invite_book.size() +
           g_relayed_adv.size();
});

static void reset_teardown_state() { g_scenario_tearing_down = false; }
WORLD_STATE("adventure.teardown_world", nullptr, reset_teardown_state,
            []() -> size_t { return g_scenario_tearing_down ? 1u : 0u; });
SESSION_STATE("adventure.teardown_session", nullptr, reset_teardown_state,
              []() -> size_t { return g_scenario_tearing_down ? 1u : 0u; });

// ---------------- Role & Capability Helpers ----------------
static bool connected() { return C.sess && C.sess->connected(); }
static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client; }
static uint8_t my_id() { return C.sess ? C.sess->my_id() : 0; }
static bool in_scenario() { return game::mode_id() == modes::kScenario && modes::adventure_sub_mode() != 1; }

static wire::Key3 current_mission();

static uint8_t run_leader_peer()
{
    if (!g_guest_leader_fix)
        return 0;
    if (g_leader_id != kNoLeader)
        return g_leader_id;
    // Native play hooks can run before the host's first scenario tick.
    if (is_host() && !g_host_election.groups.empty() && in_scenario()) {
        const auto incumbent = g_host_election.leader_of(current_mission());
        if (incumbent != kNoLeader)
            return incumbent;
    }
    return 0;
}

static bool is_run_leader() { return connected() && run_leader_peer() == my_id(); }
static bool is_run_follower() { return connected() && run_leader_peer() != my_id(); }

static bool shared_enabled() { return g_shared_fix && settings::on(settings::kAdventureShared); }
static bool host_actors_enabled() { return shared_enabled() && g_host_actors_fix; }
static bool play_full_enabled() { return shared_enabled() && g_play_full_fix; }

static bool peer_reads_adv(uint8_t id)
{
    if (!C.sess)
        return false;
    bool has = false;
    std::vector<net::FamilyRev> f;
    return C.sess->peer_families(id, has, f) && peer_supports(f, has);
}

// Guests send to the host (possibly as relay). A following host talks directly to the leader.
static bool can_send_adv()
{
    if (is_host())
        return peer_reads_adv(run_leader_peer());
    if (!C.sess)
        return false;
    bool has = false;
    std::vector<net::FamilyRev> f;
    return C.sess->host_families(has, f) && peer_supports(f, has);
}

static bool leader_supports_play_full()
{
    if (!C.sess)
        return false;
    if (is_run_leader())
        return true;
    // Elected Guest leaders only exist in v0.8.7+ sessions.
    if (run_leader_peer() != 0)
        return true;
    bool has = false;
    std::vector<net::FamilyRev> f;
    if (!C.sess->host_families(has, f))
        return g_seen_v087_leader;
    return peer_supports_play_full(f, has, g_seen_v087_leader);
}

static net::Vec3 safe_object_pos(void* obj)
{
    net::Vec3 p{};
    if (obj && game::object_position(obj, p) && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z))
        return p;
    return {};
}

static bool any_guest_reads_adv()
{
    if (!C.sess)
        return false;
    if (is_host()) {
        for (const auto& p : C.sess->players())
            if (p.id != 0 && peer_reads_adv(p.id))
                return true;
        return false;
    }
    // Elected guest leader: any other player besides host & self (relayed through host)
    if (is_run_leader() && can_send_adv())
        return C.sess->players().size() > 1;
    return false;
}

static wire::Key3 current_mission()
{
    wire::Key3 k;
    modes::adventure_mission_key(k.v);
    return k;
}

static wire::Key3 current_raw_key()
{
    wire::Key3 k;
    modes::adventure_raw_key(k.v);
    return k;
}

static bool has_local_adventure(const wire::Key3& raw)
{
    if (!raw.v[0])
        return false;
    uint32_t grp = raw.v[2] ? raw.v[2] : kAdventureGroup;
    return creations::key_known({raw.v[0], kAdventureResourceType, grp}) ||
           creations::key_known({raw.v[0], 0x030BDEE3u, grp});
}

static std::string read_scenario_data_title()
{
    uint8_t* data = (uint8_t*)modes::adventure_data();
    if (!data || !skg::readable(data, 0x58))
        return {};
    // Verified in cScenarioData ctor (0xF3F9DB..0xF3F9EB) & LoadResource (0xF44B2B..0xF44B3D):
    // cScenarioData +0x4C is eastl::string16 mName {begin, end, cap}.
    const uint16_t* beg = *(const uint16_t* const*)(data + 0x4C);
    const uint16_t* end = *(const uint16_t* const*)(data + 0x50);
    if (!beg || !end || end <= beg)
        return {};
    size_t n = (size_t)(end - beg);
    if (n > 128 || !skg::readable(beg, n * 2))
        return {};
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n; i++) {
        uint32_t c = beg[i];
        if (c == 0)
            break;
        if (c < 0x20u || c == 0x7Fu)
            continue;
        if (c < 0x80u) {
            out.push_back((char)c);
        } else if (c < 0x800u) {
            out.push_back((char)(0xC0u | (c >> 6)));
            out.push_back((char)(0x80u | (c & 0x3Fu)));
        } else {
            out.push_back((char)(0xE0u | (c >> 12)));
            out.push_back((char)(0x80u | ((c >> 6) & 0x3Fu)));
            out.push_back((char)(0x80u | (c & 0x3Fu)));
        }
    }
    if (out.size() > wire::adventure::kMaxTitleLen)
        out.resize(wire::adventure::kMaxTitleLen);
    return out;
}

static std::string current_adventure_title(const wire::Key3& raw)
{
    std::string nm = read_scenario_data_title();
    if (!nm.empty())
        return nm;
    if (!raw.v[0])
        return {};
    uint32_t grp = raw.v[2] ? raw.v[2] : kAdventureGroup;
    nm = creations::creation_name({raw.v[0], 0x030BDEE3u, grp});
    if (nm.size() > wire::adventure::kMaxTitleLen)
        nm.resize(wire::adventure::kMaxTitleLen);
    return nm;
}

static bool is_ru() { return C.russian && C.russian(); }

static bool play_info(void*& pm, int32_t& state, int32_t& act, int32_t& completed)
{
    pm = modes::adventure_play_mode();
    if (!pm || !skg::readable(pm, 0xBC)) {
        pm = nullptr;
        state = -1;
        act = -1;
        completed = -1;
        return false;
    }
    state = skg::field<int32_t>(pm, 0x90);
    act = skg::field<int32_t>(pm, 0xB8);
    completed = skg::field<int32_t>(pm, 0x28);
    return true;
}

static bool is_live_play(int32_t state) { return is_live_play_state(state, pause_guard::no_mp_pause_enabled()); }

static bool scenario_active_play()
{
    if (!in_scenario() || g_scenario_tearing_down || g_in_restart_playmode > 0 || game::leaving_stage())
        return false;
    void* pm = nullptr;
    int32_t state = -1, act = -1, completed = -1;
    return play_info(pm, state, act, completed) && is_live_play(state);
}

static bool peer_in_session(uint8_t pid)
{
    if (!C.sess)
        return false;
    for (const auto& p : C.sess->players())
        if (p.id == pid)
            return true;
    return false;
}

static bool peer_in_our_scenario(uint8_t pid, const wire::Key3& m)
{
    if (!peer_in_session(pid))
        return false;
    if (pid == my_id())
        return true;
    if (g_visitors.departed.count(pid))
        return false;
    if (is_host() && g_guest_leader_fix && g_host_election.has_member(m, pid))
        return true;
    if (g_visitors.welcomed.count(pid) != 0)
        return true;
    if (pid < PartyLivesState::kMaxPlayers && (g_party_lives.active_mask & (1u << pid)) != 0)
        return true;
    if (C.puppet_of) {
        void* pup = C.puppet_of(pid);
        if (pup && game::creature_listed(pup))
            return true;
    }
    return false;
}

static bool valid_prop_event(const ext::PropEvent& ev)
{
    if (ev.subtype < ext::PROP_DAMAGE || ev.subtype > ext::PROP_PAD_FX)
        return false;
    if (ev.obj_id == 0u || ev.class_id < 0)
        return false;
    if (!wire::finite3(ev.pos))
        return false;
    for (float c : ev.pos)
        if (std::fabs(c) > 1e6f)
            return false;
    if (!std::isfinite(ev.hp) || !std::isfinite(ev.max_hp) || ev.hp < 0.f || ev.max_hp < 0.f ||
        ev.hp > wire::adventure::kMaxHealth || ev.max_hp > wire::adventure::kMaxHealth)
        return false;
    if (ev.subtype == ext::PROP_DAMAGE && ev.hp <= 0.f)
        return false;
    if (ev.subtype == ext::PROP_POWERUP && (ev.extra < 1u || ev.extra > 8u))
        return false;
    if (ev.subtype == ext::PROP_PAD_FX && ev.extra != 7u && ev.extra != 8u)
        return false;
    return true;
}

// Reads scenario creature/object identity: marker (+0x18) + class (+0x1C).
// Returns false for non-scenario objects (class < 0).
// SGA-25: Optionally reports whether the object is a spawner-created instance (marker == null or
// *(int32_t*)marker != class_id at kMarkerClassOff = 0x00).
static bool read_scenario_identity(void* obj, uint32_t& marker_hash, int32_t& class_id,
                                   bool* out_spawner_created = nullptr)
{
    if (out_spawner_created)
        *out_spawner_created = false;
    if (!obj || !skg::readable(obj, 0x28))
        return false;
    class_id = skg::field<int32_t>(obj, kScenarioClassOff);
    if (class_id < 0)
        return false;
    void* marker = skg::field<void*>(obj, kScenarioMarkerOff);
    const bool has_marker_cls = (marker && skg::readable(marker, 4));
    const int32_t marker_cls = has_marker_cls ? *(const int32_t*)marker : -1;
    if (out_spawner_created)
        *out_spawner_created = is_spawner_created_instance(has_marker_cls, marker_cls, class_id);
    const void* mbytes = (marker && skg::readable(marker, 0x24)) ? marker : nullptr;
    marker_hash = marker_sig(mbytes, class_id);
    return true;
}

static bool is_scenario_creature(void* c, void* av, void* av_herd, uint32_t& marker_hash, int32_t& class_id)
{
    if (!c || c == av || game::is_puppet(c))
        return false;
    if (av_herd && game::herd_of(c) == av_herd)
        return false;
    return read_scenario_identity(c, marker_hash, class_id);
}

// Returns the first non-null held item pointer in cCreatureBase hand slot vector [+0xE40..+0xE44]
// (stride 0x24, held item pointer at slot+0x20), or nullptr if none.
static void* creature_held_item(void* c)
{
    if (!c || !skg::readable(c, 0xE48))
        return nullptr;
    uint8_t* beg = skg::field<uint8_t*>(c, 0xE40);
    uint8_t* end = skg::field<uint8_t*>(c, 0xE44);
    if (!beg || !end || end <= beg)
        return nullptr;
    uintptr_t bytes = (uintptr_t)(end - beg);
    if (bytes % 0x24u != 0 || bytes > 0x24u * 32u || !skg::readable(beg, bytes))
        return nullptr;
    for (uint8_t* slot = beg; slot < end; slot += 0x24u) {
        void* item = skg::field<void*>(slot, 0x20);
        if (item)
            return item;
    }
    return nullptr;
}

static uint32_t next_nonzero_nonce(uint32_t& counter)
{
    uint32_t t = net::now_ms();
    counter = (counter + 1u) ^ (t * 2654435761u);
    if (counter == 0)
        counter = 1u;
    return counter;
}

// ---------------- Wire Senders ----------------
static void send_direct(uint8_t peer, uint8_t kind, const auto& payload, bool reliable = true)
{
    if (!C.sess)
        return;
    net::Writer w;
    w.u8(kind);
    payload.write(w);
    if (reliable)
        C.sess->send_reliable_to(peer, net::MSG_ADVENTURE, w);
    else
        C.sess->send_unreliable_to(peer, net::MSG_ADVENTURE, w);
}

// Sends a run message to `peer` (peer 0 = Host, 1..3 = Guest, 0xFF = broadcast to mission peers).
// When a Guest sends to a non-Host peer or broadcasts as elected Guest leader, wraps inside ext::K_RELAY so Host
// relays it transparently even when Host is outside kScenario (BUG-1653).
static void send_to_peer_u8(uint8_t peer, uint8_t kind, const auto& payload, bool reliable = true)
{
    if (!C.sess)
        return;
    if (is_host()) {
        if (peer != 0 && peer != 0xFF)
            send_direct(peer, kind, payload, reliable);
        return;
    }
    if (peer == 0) {
        send_direct(0, kind, payload, reliable);
        return;
    }
    if (!g_guest_leader_fix || !can_send_adv())
        return;
    net::Writer inner;
    payload.write(inner);
    if (inner.data.size() > ext::kMaxRelayPayload)
        return;
    ext::RelayEnvelope env;
    env.target_peer = peer;
    env.orig_sender = my_id();
    env.inner_kind = kind;
    env.reliable = reliable ? 1u : 0u;
    env.payload = std::move(inner.data);
    send_direct(0, ext::K_RELAY, env, reliable);
}

static void send_to_peer(uint8_t peer, wire::adventure::Kind kind, const auto& payload, bool reliable = true)
{
    send_to_peer_u8(peer, (uint8_t)kind, payload, reliable);
}

static void broadcast_adv_u8(uint8_t kind, const auto& payload, bool reliable = true, uint8_t except = 0xFF)
{
    if (!C.sess || !is_run_leader())
        return;
    if (is_host()) {
        for (const auto& p : C.sess->players()) {
            if (p.id == 0 || p.id == except || !peer_reads_adv(p.id))
                continue;
            send_direct(p.id, kind, payload, reliable);
        }
        return;
    }
    // Elected guest leader: relay via Host; when excluding an author (`except`), send unicast to each other guest
    // so the author never receives a self-echo (BUG-1697).
    if (g_guest_leader_fix && can_send_adv()) {
        if (except == 0xFF) {
            send_to_peer_u8(0xFF, kind, payload, reliable);
        } else {
            if (except != 0 && g_visitors.welcomed.count(0))
                send_direct(0, kind, payload, reliable);
            std::vector<uint8_t> ids;
            const auto& pls = C.sess->players();
            ids.reserve(pls.size());
            for (const auto& p : pls)
                ids.push_back(p.id);
            for (uint8_t pid : guest_leader_relay_targets(ids, my_id(), except))
                send_to_peer_u8(pid, kind, payload, reliable);
        }
    }
}

static void broadcast_adv(wire::adventure::Kind kind, const auto& payload, bool reliable = true, uint8_t except = 0xFF)
{
    broadcast_adv_u8((uint8_t)kind, payload, reliable, except);
}

static void send_journal_entry(uint8_t peer, const JournalEntry& e, bool broadcast = false)
{
    wire::adventure::RunHeader hdr{g_host_journal.mission, g_host_journal.run_id};
    if (broadcast && (e.kind == EntryKind::Goal || e.kind == EntryKind::GoalUncredit) && e.goal.kind == kGoalKindBring)
        g_kind6_holds.changed = false; // the reliable tail below includes all current holders
    switch (e.kind) {
    case EntryKind::Goal: {
        WithBringHolds<wire::adventure::Commit> msg{{hdr, e.seq, e.goal}, g_kind6_holds, g_host_journal.current_act};
        if (broadcast)
            broadcast_adv(wire::adventure::K_COMMIT, msg, true);
        else
            send_to_peer(peer, wire::adventure::K_COMMIT, msg, true);
        break;
    }
    case EntryKind::GoalUncredit: {
        WithBringHolds<ext::Uncredit> msg{{hdr, e.seq, e.goal}, g_kind6_holds, g_host_journal.current_act};
        if (broadcast)
            broadcast_adv_u8(ext::K_UNCREDIT, msg, true);
        else
            send_to_peer_u8(peer, ext::K_UNCREDIT, msg, true);
        break;
    }
    case EntryKind::Act: {
        wire::adventure::ActChange msg{hdr, e.seq, e.act};
        if (broadcast)
            broadcast_adv(wire::adventure::K_ACT, msg, true);
        else
            send_to_peer(peer, wire::adventure::K_ACT, msg, true);
        break;
    }
    case EntryKind::Outcome: {
        struct OutcomeWithReason {
            wire::adventure::Outcome base;
            OutcomeFailDetail detail;
            void write(net::Writer& w) const
            {
                base.write(w);
                write_outcome_fail_tail(w, base.state, detail);
            }
        };
        OutcomeFailDetail detail;
        if (g_hud_dialog_sync_fix && e.outcome_state == 6u) {
            detail.has_reason = true;
            detail.fail_reason = g_host_outcome_fail_reason;
            if (outcome_uses_set_fail_mode(g_host_outcome_fail_reason)) {
                detail.has_goal = true;
                detail.goal_slot = g_host_outcome_fail_goal_slot;
                detail.goal_type = g_host_outcome_fail_goal_type;
            }
        }
        OutcomeWithReason msg{{hdr, e.seq, e.outcome_state}, detail};
        if (broadcast)
            broadcast_adv(wire::adventure::K_OUTCOME, msg, true);
        else
            send_to_peer(peer, wire::adventure::K_OUTCOME, msg, true);
        break;
    }
    case EntryKind::Death: {
        DeathWithAct msg{{hdr, e.seq, e.object_id, e.deaths}, e.act};
        if (broadcast)
            broadcast_adv(wire::adventure::K_DEATH, msg, true);
        else
            send_to_peer(peer, wire::adventure::K_DEATH, msg, true);
        break;
    }
    }
}

static void apply_leader_info(const ext::LeaderInfo& info);

static void host_broadcast_leader_for(const wire::Key3& mission, uint8_t departed_peer = kNoLeader)
{
    if (!is_host() || !C.sess || PeerElection::is_empty_key(mission))
        return;
    auto members = g_host_election.members_of(mission);
    uint8_t ldr = g_host_election.leader_of(mission);
    ext::LeaderInfo info{mission, ldr, (uint8_t)std::min<size_t>(members.size(), 16u), departed_peer};
    for (uint8_t pid : members) {
        if (pid != 0 && peer_reads_adv(pid))
            send_direct(pid, ext::K_LEADER_INFO, info, true);
    }
    // Notify guests before a promoted host sends WELCOME. A host following a guest
    // needs the same HELLO and handoff path as any other captain.
    if (g_host_election.has_member(mission, 0) && g_leader_id != ldr)
        apply_leader_info(info);
}

static void set_remote_time_pause(bool paused)
{
    if (g_remote_paused == paused)
        return;
    g_remote_paused = paused;
    if (!a_TimeManagerGet)
        return;
    void* tm = skg::cdecl_call<void*>(a_TimeManagerGet);
    if (!tm)
        return;
    callguard::Hold sync(g_in_time_sync);
    if (paused && a_TimeManagerPause) {
        skg::thiscall<void>(a_TimeManagerPause, tm, kGaPauseToken);
    } else if (!paused && a_TimeManagerResume) {
        // BUG-1789 (GAW-03): Guard Resume with GetPauseCount > 0 so stage/mode resets never underflow count to -1.
        int cnt = a_TimeManagerPauseCount ? skg::thiscall<int>(a_TimeManagerPauseCount, tm, kGaPauseToken) : 1;
        if (cnt > 0)
            skg::thiscall<void>(a_TimeManagerResume, tm, kGaPauseToken);
    }
}

static void resume_remote_time_pause_task(void*)
{
    if (g_remote_paused || !a_TimeManagerGet || !a_TimeManagerResume)
        return;
    void* tm = skg::cdecl_call<void*>(a_TimeManagerGet);
    if (!tm)
        return;
    callguard::Hold sync(g_in_time_sync);
    int cnt = a_TimeManagerPauseCount ? skg::thiscall<int>(a_TimeManagerPauseCount, tm, kGaPauseToken) : 1;
    if (cnt > 0)
        skg::thiscall<void>(a_TimeManagerResume, tm, kGaPauseToken);
}

static void defer_resume_remote_time_pause()
{
    if (!g_remote_paused)
        return;
    g_remote_paused = false;
    if (H)
        H->run_outside_frame(resume_remote_time_pause_task, nullptr);
}

// ---------------- Reset & Lifecycle ----------------
static std::string peer_display_name(uint8_t pid)
{
    if (C.sess) {
        std::string nm = C.sess->name_of(pid);
        if (!nm.empty())
            return nm;
    }
    return pid == 0 ? "Host" : ("Player " + std::to_string((unsigned)pid));
}

static void refresh_party_active_members()
{
    if (!connected() || !C.sess)
        return;
    const uint8_t me = my_id();
    uint8_t mask = 0;
    if (me < PartyLivesState::kMaxPlayers)
        mask |= (uint8_t)(1u << me);

    std::unordered_set<uint8_t> session_ids;
    for (const auto& p : C.sess->players())
        session_ids.insert(p.id);

    if (is_run_leader()) {
        for (const auto& kv : g_visitors.welcomed) {
            if (kv.first < PartyLivesState::kMaxPlayers && session_ids.count(kv.first))
                mask |= (uint8_t)(1u << kv.first);
        }
        if (is_host()) {
            wire::Key3 mk = current_mission();
            if (!PeerElection::is_empty_key(mk)) {
                for (uint8_t pid : g_host_election.members_of(mk))
                    if (pid < PartyLivesState::kMaxPlayers && session_ids.count(pid) &&
                        !g_visitors.departed.count(pid))
                        mask |= (uint8_t)(1u << pid);
            }
        }
    } else if (is_run_follower()) {
        uint8_t ldr = run_leader_peer();
        if (ldr < PartyLivesState::kMaxPlayers && session_ids.count(ldr) &&
            (g_guest_journal.run_id != 0 || (g_leader_id != kNoLeader && g_leader_id == ldr)))
            mask |= (uint8_t)(1u << ldr);
    }

    if (C.puppet_of) {
        for (const auto& p : C.sess->players()) {
            if (p.id == me || p.id >= PartyLivesState::kMaxPlayers || g_visitors.departed.count(p.id))
                continue;
            void* pup = C.puppet_of(p.id);
            if (pup && game::creature_listed(pup))
                mask |= (uint8_t)(1u << p.id);
        }
    }
    g_party_lives.active_mask = mask;
    g_party_lives.downed_mask &= mask;
}

static void leader_broadcast_party_lives(uint8_t target_peer = 0xFF)
{
    if (!play_full_enabled() || !is_run_leader() || !g_host_journal.active() || !connected())
        return;
    ext::PartyLifeMsg msg;
    msg.hdr = {g_host_journal.mission, g_host_journal.run_id};
    msg.op = ext::LIFE_STATE;
    msg.actor_id = my_id();
    msg.lives_remaining = g_party_lives.lives_remaining;
    msg.downed_mask = g_party_lives.downed_mask;
    if (target_peer != 0xFF)
        send_to_peer_u8(target_peer, ext::K_PARTY_LIVES, msg, true);
    else
        broadcast_adv_u8(ext::K_PARTY_LIVES, msg, true);
}

static void follower_send_party_life(uint8_t op)
{
    if (!play_full_enabled() || !is_run_follower() || g_guest_journal.run_id == 0 || !can_send_adv())
        return;
    ext::PartyLifeMsg msg;
    msg.hdr = {g_guest_journal.mission, g_guest_journal.run_id};
    msg.op = op;
    msg.actor_id = my_id();
    msg.lives_remaining = g_guest_respawn.lives_remaining;
    msg.downed_mask = g_party_lives.downed_mask;
    send_to_peer_u8(run_leader_peer(), ext::K_PARTY_LIVES, msg, true);
}

static uint8_t* goal_slot_ptr(void* pm, uint32_t slot, uint32_t* out_count = nullptr);
static bool read_goal_row(void* pm, void* goal, uint32_t act, wire::adventure::GoalData& out);

// P1-45: Reads cScenarioPlayMode+0xB0 (fail_reason) and, for Defend-Failed (2) / Impossible-Goal (3),
// reads the failed goal slot from *(int*)(cScenarioMode->f7c + 0x0C) and its goal type at slot+0x24.
static void capture_host_fail_details(void* pm)
{
    g_host_outcome_fail_reason = (pm && skg::readable(pm, 0xB4)) ? skg::field<int32_t>(pm, 0xB0) : 0;
    g_host_outcome_fail_goal_slot = -1;
    g_host_outcome_fail_goal_type = 0;
    if (!outcome_uses_set_fail_mode(g_host_outcome_fail_reason))
        return;
    if (a_ScenarioModePtr && skg::readable((void*)a_ScenarioModePtr, 4)) {
        void* sm = *(void**)a_ScenarioModePtr;
        if (sm && skg::readable(sm, 0x80)) {
            void* f7c = skg::field<void*>(sm, 0x7C);
            if (f7c && skg::readable(f7c, 0x10)) {
                int32_t slot = skg::field<int32_t>(f7c, 0x0C);
                if (slot >= 0 && slot <= (int32_t)wire::adventure::kMaxGoalSlot) {
                    g_host_outcome_fail_goal_slot = slot;
                    if (uint8_t* gp = goal_slot_ptr(pm, (uint32_t)slot, nullptr))
                        g_host_outcome_fail_goal_type = skg::field<int32_t>(gp, 0x24);
                }
            }
        }
    }
}

static void trigger_leader_mission_fail(const char* why, bool out_of_lives)
{
    if (!is_run_leader() || !g_host_journal.active() || g_host_journal.outcome != 0)
        return;
    g_guest_respawn.downed = false;
    g_guest_respawn.eliminated = false;
    if (const JournalEntry* e = g_host_journal.commit_outcome(6u)) {
        void* cur_pm = modes::adventure_play_mode();
        capture_host_fail_details(cur_pm);
        g_outcomes_sent++;
        send_journal_entry(0, *e, true);
        if (C.feed) {
            C.feed(out_of_lives
                       ? i18n::tr("No shared party lives remaining - mission failed!")
                       : i18n::tr("All captains downed - mission failed!"));
        }
        AdvNativeJob job;
        job.kind = AdvJobKind::ApplyOutcome;
        job.run_id = g_host_journal.run_id;
        job.outcome_state = 6u;
        job.outcome_act = (int32_t)g_host_journal.current_act;
        job.fail_reason = g_host_outcome_fail_reason;
        job.has_fail_reason = true;
        job.fail_goal_slot = g_host_outcome_fail_goal_slot;
        job.fail_goal_type = g_host_outcome_fail_goal_type;
        queue_adv_job(std::move(job));
        H->log(M, SK_INFO, "adventure: leader failing mission (%s, lives=%u downed_mask=%02X seq=%u)",
               why, (unsigned)g_party_lives.lives_remaining, (unsigned)g_party_lives.downed_mask, e->seq);
    }
}

static bool party_tuning_enabled()
{
    const fix::Info* fi = fix::find("core.party_tuning");
    return !fi || !fi->on || *fi->on;
}

static int active_adventure_players()
{
    refresh_party_active_members();
    int n = (int)g_party_lives.active_count();
    if (n < 1)
        n = 1;
    if (is_host()) {
        wire::Key3 mk = current_mission();
        if (!PeerElection::is_empty_key(mk))
            n = std::max(n, (int)g_host_election.members_of(mk).size());
    } else if (g_election_member_count > 0 && C.sess) {
        int capped = std::min<int>((int)g_election_member_count, std::max<int>(1, (int)C.sess->players().size()));
        n = std::max(n, capped);
    }
    n = std::max(n, 1 + (int)g_visitors.welcomed.size());
    return n;
}

int current_ga_party_percent()
{
    if (!in_scenario() || !connected() || spaceext::rivals())
        return 100;
    const int choice = settings::get(settings::kPartyDifficulty);
    return resolve_ga_party_percent_tuned(party_tuning_enabled(), choice, active_adventure_players(),
                                          spaceext::rivals());
}

static float scale_ga_player_hit_npc(float damage)
{
    if (!std::isfinite(damage) || damage <= 0.f || !connected() || !is_run_leader())
        return damage;
    return scale_player_hit_npc(damage, current_ga_party_percent());
}

static void reset_guest_run_state(void* pm, bool reset_journal, bool preserve_lives = false)
{
    if (reset_journal)
        g_guest_journal.reset();
    g_pairing.reset();
    g_driven.clear();
    g_paired_vehicles.clear();
    g_vehicle_local_to_host.clear();
    g_retired_vehicles.clear();
    g_proposal_dedup.reset();
    g_guest_journal.reset_local_holds(g_kind6_holds, my_id(), preserve_lives);
    g_adv_jobs.clear();
    g_buildings.clear();
    g_local_bldg_deaths.clear();
    g_mirrored_bldg_deaths.clear();
    g_unpaired_hosts.reset();
    g_spawned_missing.clear();
    if (!preserve_lives) {
        g_guest_respawn.reset();
        g_party_lives.reset();
    }
    g_leader_speed_idx = 0;
    g_act_gather_until = -1e9;
    g_act_gather_has_pos = false;
    g_poison_dots.clear();
    g_poison_dot_refs.clear();
    defer_resume_remote_time_pause();
    g_jump_queued_act = -1;
    g_jump_queued_at = -1e9;
    g_last_playmode = pm;
    reset_hud_dialog_sync_state();
}

static void reset_adventure_state(const char* why)
{
    if (g_host_journal.active() || g_guest_journal.run_id != 0 || !g_driven.empty()) {
        if (H)
            H->log(M, SK_INFO, "adventure: reset (%s)", why);
    }
    defer_resume_remote_time_pause();
    g_host_journal.reset();
    g_guest_journal.reset();
    g_visitors.reset();
    g_buildings.clear();
    g_local_bldg_deaths.clear();
    g_mirrored_bldg_deaths.clear();
    g_host_actors_sent.clear();
    g_adv_anim_out.clear();
    g_pairing.reset();
    g_driven.clear();
    g_paired_vehicles.clear();
    g_vehicle_local_to_host.clear();
    g_retired_vehicles.clear();
    g_vehicle_rotator.reset();
    g_proposal_dedup.reset();
    g_kind6_holds.reset();
    g_adv_jobs.clear();
    g_unpaired_hosts.reset();
    g_spawned_missing.clear();
    g_guest_respawn.reset();
    g_party_lives.reset();
    g_leader_speed_idx = 0;
    g_act_gather_until = -1e9;
    g_act_gather_has_pos = false;
    g_poison_dots.clear();
    g_poison_dot_refs.clear();
    g_leader_id = kNoLeader;
    g_election_member_count = 0;
    g_last_playmode = nullptr;
    g_last_completed = -1;
    g_last_play_state = -1;
    g_guest_finished_run = 0;
    g_restart_queued_run = 0;
    g_restart_queued_at = -1e9;
    g_jump_queued_act = -1;
    g_jump_queued_at = -1e9;
    g_scenario_tearing_down = false;
    reset_hud_dialog_sync_state();
}

static void send_guest_hello(const wire::Key3& m, double now)
{
    if (!is_run_follower() || !shared_enabled() || !can_send_adv())
        return;
    if (!m.v[0] && !m.v[1] && !m.v[2])
        return;
    if (g_visitor_nonce == 0)
        next_nonzero_nonce(g_visitor_nonce);
    g_last_hello_sent = now;
    wire::adventure::Hello msg;
    msg.hdr.mission = m;
    msg.hdr.run_id = g_guest_journal.run_id;
    msg.visitor_id = g_visitor_nonce;
    msg.last_seq = g_guest_journal.applied_seq;
    send_to_peer(run_leader_peer(), wire::adventure::K_HELLO, msg, true);
}

static void on_session_end()
{
    g_host_election.reset();
    g_presence_sent_active = false;
    g_presence_sent_invite = false;
    g_presence_sent_mission = {};
    g_election_member_count = 0;
    g_seen_v087_leader = false;
    clear_invite_state();
    reset_adventure_state("session end");
}
LIFECYCLE_HOOK("adventure.session", lifecycle::kSessionEnd, -55, [](const lifecycle::Ctx&) { on_session_end(); }, false);

static void sync_local_invite_from_book()
{
    if (in_scenario()) {
        g_host_adv = {};
        g_adv_join.cancel();
        return;
    }
    const InviteOffer* sel = g_invite_book.selected();
    if (!sel || !sel->active()) {
        g_host_adv = {};
        g_adv_join.cancel();
        return;
    }
    g_host_adv.active = true;
    g_host_adv.raw_key = sel->raw_key;
    g_host_adv.mission = sel->mission;
    g_host_adv.title = sel->title;
    g_host_adv.have_local = has_local_adventure(sel->raw_key);
}

static bool same_relayed_adv(const wire::adventure::HostAdventure& a, const wire::adventure::HostAdventure& b)
{
    if (a.active != b.active)
        return false;
    if (!a.active)
        return true;
    return a.raw_key == b.raw_key && a.mission == b.mission && a.title == b.title;
}

// Sends K_HOST_ADV to each guest only when its effective relayed offer changed (or forced on Host scenario exit).
static void host_sync_relayed_invites(bool force_all = false)
{
    if (!is_host() || !g_quick_join_fix || !C.sess || in_scenario())
        return;
    for (const auto& p : C.sess->players()) {
        if (p.id == 0 || !peer_reads_adv(p.id))
            continue;
        wire::adventure::HostAdventure want;
        if (g_guest_leader_fix) {
            if (const InviteOffer* offer = g_invite_book.offer_for_peer(p.id)) {
                want.active = 1u;
                want.raw_key = offer->raw_key;
                want.mission = offer->mission;
                want.title = offer->title;
            }
        }
        auto it = g_relayed_adv.find(p.id);
        if (!force_all && it != g_relayed_adv.end() && same_relayed_adv(it->second, want))
            continue;
        g_relayed_adv[p.id] = want;
        send_direct(p.id, (uint8_t)wire::adventure::K_HOST_ADV, want, true);
    }
}

// When Host exits kScenario, restores local invite selection and broadcasts current guest offers (BUG-1741, BUG-2172).
static void host_broadcast_fallback_invite()
{
    if (!is_host() || !g_quick_join_fix || !C.sess || in_scenario())
        return;
    sync_local_invite_from_book();
    host_sync_relayed_invites(/*force_all=*/true);
}

// A saturated Bring goal can change owners without a journal entry.
static void host_broadcast_welcome(int32_t state, bool force = true)
{
    if (is_run_leader())
        g_host_journal.broadcast_welcome(g_kind6_holds, state, force, [](const auto& msg) {
            broadcast_adv(wire::adventure::K_WELCOME, msg, true);
        });
}

// Flush before returning, including when another player still holds the goal
// and the normal credit or uncredit broadcast is suppressed.
struct FlushBringHolds {
    int32_t state;
    ~FlushBringHolds() { host_broadcast_welcome(state, false); }
};

static void on_run_leave(uint8_t id)
{
    g_party_lives.set_active(id, false);
    auto dropped_k6 = g_kind6_holds.clear_peer(id);
    if (is_run_leader() && g_host_journal.active() && g_host_journal.outcome == 0 && play_full_enabled()) {
        if (g_kind6_holds.changed) {
            void* pm = nullptr;
            int32_t st = -1, act = -1, comp = -1;
            if (play_info(pm, st, act, comp) && act >= 0) {
                for (const auto& dh : dropped_k6) {
                    uint8_t* gp = goal_slot_ptr(pm, dh.slot);
                    wire::adventure::GoalData gd;
                    if (!gp || !read_goal_row(pm, gp, (uint32_t)act, gd))
                        continue;
                    if (const auto* e = g_host_journal.commit_departure(dh, gd, st, pause_guard::no_mp_pause_enabled())) {
                        g_uncredits_sent++;
                        AdvNativeJob job;
                        job.kind = AdvJobKind::UncreditGoal;
                        job.run_id = g_host_journal.run_id;
                        job.goal = e->goal;
                        queue_adv_job(std::move(job));
                        send_journal_entry(0, *e, true);
                    }
                }
                host_broadcast_welcome(st, false);
            }
        }
        refresh_party_active_members();
        if (g_guest_respawn.downed && g_party_lives.should_fail_mission())
            trigger_leader_mission_fail("last standing teammate left", g_party_lives.lives_remaining == 0);
        else
            leader_broadcast_party_lives();
    }
}

static void on_player_leave(uint8_t id)
{
    g_visitors.welcomed.erase(id);
    g_visitors.departed.erase(id);
    on_run_leave(id);
    if (is_host()) {
        g_relayed_adv.erase(id);
        auto upd = g_invite_book.withdraw(id);
        if (upd.selection_changed)
            g_adv_join.cancel();
        wire::Key3 old_m;
        if (g_host_election.leave(id, &old_m))
            host_broadcast_leader_for(old_m, id);
        // Clear or advance Quick Play "Join Adventure" banner when the announcing guest leaves (BUG-1697, BUG-1741, BUG-2172).
        if (upd.offer_changed && !in_scenario()) {
            sync_local_invite_from_book();
            host_sync_relayed_invites();
        }
    } else if (id == 0 || id == my_id()) {
        clear_invite_state();
    }
}
LIFECYCLE_HOOK("adventure.leave", lifecycle::kPlayerLeave, 0,
               [](const lifecycle::Ctx& c) { on_player_leave(c.player); }, false);

// ---------------- Goal Helpers ----------------
static uint8_t* goal_slot_ptr(void* pm, uint32_t slot, uint32_t* out_count)
{
    if (!pm || !skg::readable(pm, 0x6C))
        return nullptr;
    uint8_t* beg = skg::field<uint8_t*>(pm, 0x64);
    uint8_t* end = skg::field<uint8_t*>(pm, 0x68);
    if (!beg || !end || end < beg)
        return nullptr;
    uint32_t n = (uint32_t)((uintptr_t)(end - beg) / kGoalStride);
    if (out_count)
        *out_count = n;
    if (slot >= n)
        return nullptr;
    uint8_t* g = beg + (uintptr_t)slot * kGoalStride;
    return skg::readable(g, 0x38) ? g : nullptr;
}

static bool read_goal_row(void* pm, void* goal, uint32_t act, wire::adventure::GoalData& out)
{
    if (!pm || !goal || !skg::readable(pm, 0x6C) || !skg::readable(goal, 0x38))
        return false;
    uint8_t* beg = skg::field<uint8_t*>(pm, 0x64);
    uint8_t* end = skg::field<uint8_t*>(pm, 0x68);
    auto* gp = static_cast<uint8_t*>(goal);
    if (!beg || !end || gp < beg || gp >= end)
        return false;
    uintptr_t off = (uintptr_t)(gp - beg);
    if (off % kGoalStride != 0)
        return false;
    uint32_t slot = (uint32_t)(off / kGoalStride);
    if (slot > wire::adventure::kMaxGoalSlot || act > wire::adventure::kMaxAct)
        return false;
    out.act = act;
    out.slot = slot;
    out.kind = skg::field<uint32_t>(gp, 0x24);
    out.target = skg::field<uint32_t>(gp, 0x28);
    out.secondary = skg::field<uint32_t>(gp, 0x2C);
    out.required = std::min(skg::field<uint32_t>(gp, 0x30), wire::adventure::kMaxGoalCount);
    out.object_id = 0;
    out.count = std::min((uint32_t)std::max(0, skg::field<int32_t>(gp, 0x04)), wire::adventure::kMaxGoalCount);
    return true;
}

static uint32_t scenario_object_host_key(void* obj)
{
    uint32_t ser = game::object_serial(obj);
    if (!ser)
        return 0u;
    if (game::listed(obj, kCreatureNoun)) {
        if (is_run_leader())
            return ser;
        if (is_run_follower())
            return g_pairing.host_for_local(ser);
    } else if (game::listed(obj, kVehicleNoun)) {
        if (is_run_leader())
            return ser;
        if (is_run_follower()) {
            auto it = g_vehicle_local_to_host.find(ser);
            return it != g_vehicle_local_to_host.end() ? it->second : 0u;
        }
    }
    return 0u;
}

static uint32_t extract_spatial_object_id(void* spatial)
{
    if (!spatial || !skg::readable(spatial, 0x80))
        return 0u;
    void* gd_obj = skg::vcall<void*>(spatial, 0xB8 / 4, kGameDataType);
    if (!gd_obj)
        gd_obj = spatial;
    uint32_t mh = 0;
    int32_t cls = -1;
    bool spawner_created = false;
    if (!read_scenario_identity(gd_obj, mh, cls, &spawner_created))
        return 0u;
    uint32_t hk = spawner_created ? scenario_object_host_key(gd_obj) : 0u;
    return resolve_goal_visited_object_id(mh, spawner_created, hk);
}

static void* find_any_scenario_object_by_id(uint32_t obj_id, int32_t class_hint)
{
    if (obj_id == 0)
        return nullptr;
    struct Q {
        uint32_t obj_id;
        int32_t class_hint;
        void* exact;
        void* fallback;
    } q{obj_id, class_hint, nullptr, nullptr};
    game::for_each_object(
        [](void* obj, uint32_t /*noun*/, void* u) {
            auto* q = static_cast<Q*>(u);
            uint32_t mh = 0;
            int32_t cls = -1;
            bool spawner_created = false;
            if (!read_scenario_identity(obj, mh, cls, &spawner_created))
                return true;
            uint32_t hk = spawner_created ? scenario_object_host_key(obj) : 0u;
            uint32_t resolved = resolve_goal_visited_object_id(mh, spawner_created, hk);
            if (resolved == 0u || resolved != q->obj_id)
                return true;
            if (q->class_hint >= 0 && cls == q->class_hint) {
                q->exact = obj;
                return false;
            }
            if (!q->fallback)
                q->fallback = obj;
            return true;
        },
        &q);
    return q.exact ? q.exact : q.fallback;
}

static void apply_goal_credit_native(void* pm, const wire::adventure::GoalData& gd)
{
    if (!o_CreditGoal || !pm || !game::avatar())
        return;
    uint8_t* gp = goal_slot_ptr(pm, gd.slot);
    if (!gp)
        return;
    // Sync Goal Kind 1 (Move To / Go To) visited set at goal+0x08 (eastl::set<uint32_t> of object serials,
    // EP1 0x00F1D565..0x00F1D579 -> 0x00A183C0) so walking over an already-visited landmark does not double-credit.
    if (gd.kind == kGoalKindMoveTo && gd.object_id != 0 && a_GoalVisitedInsert && skg::readable(gp, 0x24)) {
        if (void* local_obj = find_any_scenario_object_by_id(gd.object_id, (int32_t)gd.target)) {
            uint32_t local_ser = game::object_serial(local_obj);
            if (local_ser != 0) {
                uint32_t out_pair[2] = {};
                skg::thiscall<void*>(a_GoalVisitedInsert, gp + 0x08, out_pair, &local_ser);
            }
        }
    }
    uint8_t done = skg::field<uint8_t>(gp, 0x00);
    int32_t have = skg::field<int32_t>(gp, 0x04);
    int steps = credit_goal_steps(done, have, gd.count);
    if (steps <= 0)
        return; // already satisfied locally
    callguard::Hold applying(g_adv_applying);
    for (int i = 0; i < steps; i++) {
        if (skg::field<uint8_t>(gp, 0x00) != 0)
            break;
        o_CreditGoal(pm, gp, nullptr, nullptr);
    }
    g_goals_applied++;
}

static void apply_goal_uncredit_native(void* pm, const wire::adventure::GoalData& gd)
{
    if (!o_UncreditGoal || !pm || !game::avatar())
        return;
    uint8_t* gp = goal_slot_ptr(pm, gd.slot);
    if (!gp)
        return;
    int32_t have = skg::field<int32_t>(gp, 0x04);
    int steps = uncredit_goal_steps(have, gd.count);
    if (steps <= 0)
        return;
    callguard::Hold applying(g_adv_applying);
    for (int i = 0; i < steps; i++)
        o_UncreditGoal(pm, gp, nullptr);
    g_uncredits_applied++;
}

static int32_t scenario_num_acts()
{
    void* data = modes::adventure_data();
    if (!data)
        return 0;
    if (a_GetNumActs)
        return skg::thiscall<int32_t>(a_GetNumActs, data);
    if (!skg::readable(data, 0x14))
        return 0;
    uint8_t* res = skg::field<uint8_t*>(data, 0x10);
    if (!res || !skg::readable(res, 0x244))
        return 0;
    uint8_t* ab = *(uint8_t**)(res + 0x23C);
    uint8_t* ae = *(uint8_t**)(res + 0x240);
    if (!ab || !ae || ae < ab)
        return 0;
    return (int32_t)std::min<size_t>((size_t)(ae - ab) / 0x534u, 64u);
}

static void queue_jump_to_act(int32_t act)
{
    if ((!a_CompleteAct && !a_JumpToAct) || act < 0 || act > (int32_t)wire::adventure::kMaxAct)
        return;
    if (g_jump_queued_act == act && g_now - g_jump_queued_at < 3.0)
        return;
    g_jump_queued_act = act;
    g_jump_queued_at = g_now;
    static int s_target_act = 0;
    s_target_act = act;
    H->run_outside_frame(
        [](void*) {
            void* pm = modes::adventure_play_mode();
            if (!pm || !skg::readable(pm, 0xBC))
                return;
            if (skg::field<int32_t>(pm, 0x90) != 3)
                return;
            int32_t cur_act = skg::field<int32_t>(pm, 0xB8);
            if (cur_act >= s_target_act)
                return;
            // GD-63: Capture leader puppet position before SetCurrentAct clears partner puppets.
            if (is_run_follower() && play_full_enabled() && C.puppet_of) {
                void* ldr_pup = C.puppet_of(run_leader_peer());
                if (ldr_pup && game::creature_listed(ldr_pup)) {
                    g_act_gather_pos = game::position(ldr_pup);
                    g_act_gather_has_pos = true;
                }
            }
            int32_t num_acts = scenario_num_acts();
            callguard::Hold applying(g_adv_applying);
            bool advanced = false;
            if (a_CompleteAct && num_acts > 0) {
                // Advance acts cleanly via CompleteAct (avoids JumpToAct's StartMode(2,0,0) actor wipe and avatar teleport).
                constexpr int kMaxIter = 16;
                for (int iter = 0; iter < kMaxIter && cur_act < s_target_act && cur_act + 1 < num_acts; iter++) {
                    int32_t before = cur_act;
                    if (o_CompleteAct)
                        o_CompleteAct(pm);
                    else
                        skg::thiscall<void>(a_CompleteAct, pm);
                    if (!skg::readable(pm, 0xBC))
                        break;
                    cur_act = skg::field<int32_t>(pm, 0xB8);
                    if (cur_act <= before)
                        break;
                    advanced = true;
                    if (skg::field<int32_t>(pm, 0x90) != 3)
                        break;
                }
            }
            if (cur_act < s_target_act && a_JumpToAct && (num_acts <= 0 || s_target_act < num_acts)) {
                skg::thiscall<void>(a_JumpToAct, pm, s_target_act);
                advanced = true;
            }
            if (advanced) {
                g_acts_applied++;
                if (is_run_follower() && play_full_enabled())
                    g_act_gather_until = (H ? H->time_seconds() : g_now) + 3.0;
            }
        },
        nullptr);
}

// ---------------- Native Hooks (E-A) ----------------
static void send_run_prop_event(const ext::PropEvent& ev)
{
    if (!play_full_enabled() || !connected())
        return;
    if (is_run_leader() && g_host_journal.active()) {
        broadcast_adv_u8(ext::K_PROP_EVENT, ev, true);
        g_props_tx++;
    } else if (is_run_follower() && g_guest_journal.run_id != 0 && can_send_adv()) {
        send_to_peer_u8(run_leader_peer(), ext::K_PROP_EVENT, ev, true);
        g_props_tx++;
    }
}

static void send_run_ability_fx(const ext::AbilityFx& ev)
{
    if (!play_full_enabled() || !connected())
        return;
    if (is_run_leader() && g_host_journal.active()) {
        broadcast_adv_u8(ext::K_ABILITY_FX, ev, true);
        g_abilities_tx++;
    } else if (is_run_follower() && g_guest_journal.run_id != 0 && can_send_adv()) {
        send_to_peer_u8(run_leader_peer(), ext::K_ABILITY_FX, ev, true);
        g_abilities_tx++;
    }
}

static bool active_run_hdr(wire::adventure::RunHeader& out)
{
    if (is_run_leader() && g_host_journal.active()) {
        out = {g_host_journal.mission, g_host_journal.run_id};
        return true;
    }
    if (is_run_follower() && g_guest_journal.run_id != 0) {
        out = {g_guest_journal.mission, g_guest_journal.run_id};
        return true;
    }
    return false;
}

static void host_start_fresh_run(void* pm, int32_t act, int32_t state, const char* reason)
{
    wire::Key3 m = current_mission();
    if (!m.v[0] && !m.v[1] && !m.v[2])
        return;
    uint32_t uact = act >= 0 ? (uint32_t)act : 0u;
    g_host_journal.start_run(m, next_nonzero_nonce(g_run_nonce), uact);
    // BUG-1789 (GAW-02): Seed goal_counts from live native act goal slots so mid-act leader handoff
    // continues from actual progress (e.g. 2/3 -> 3/3) instead of starting from 0 and softlocking.
    if (pm && act >= 0 && uact <= wire::adventure::kMaxAct) {
        uint32_t slot_count = 0;
        (void)goal_slot_ptr(pm, 0, &slot_count);
        uint32_t limit = std::min<uint32_t>(slot_count, wire::adventure::kMaxGoalSlot + 1u);
        for (uint32_t slot = 0; slot < limit; ++slot) {
            if (uint8_t* gp = goal_slot_ptr(pm, slot)) {
                int32_t cnt = skg::field<int32_t>(gp, 0x04);
                if (cnt > 0)
                    g_host_journal.seed_goal_count(uact, slot, (uint32_t)cnt);
            }
        }
    }
    g_visitors.reset();
    g_host_actors_sent.clear();
    g_adv_anim_out.clear();
    g_buildings.clear();
    g_local_bldg_deaths.clear();
    g_mirrored_bldg_deaths.clear();
    g_paired_vehicles.clear();
    g_vehicle_local_to_host.clear();
    g_retired_vehicles.clear();
    g_vehicle_rotator.reset();
    g_kind6_holds.reset();
    g_adv_jobs.clear();
    g_poison_dots.clear();
    g_poison_dot_refs.clear();
    g_guest_respawn.reset();
    g_party_lives.reset();
    g_leader_speed_idx = 0;
    refresh_party_active_members();
    g_last_playmode = pm;
    if (H)
        H->log(M, SK_INFO, "adventure: host started run %08X (%s, mission=%08X/%08X act=%d state=%d)",
               g_host_journal.run_id, reason, m.v[0], m.v[2], act, state);
}

static void host_ensure_run(void* pm, int32_t act, int32_t state)
{
    wire::Key3 m = current_mission();
    if (!m.v[0] && !m.v[1] && !m.v[2])
        return;
    const bool outcome_queued = g_host_journal.outcome != 0 &&
        std::any_of(g_adv_jobs.begin(), g_adv_jobs.end(), [](const AdvNativeJob& job) {
            return job.kind == AdvJobKind::ApplyOutcome && job.run_id == g_host_journal.run_id;
        });
    bool restarted = g_host_journal.needs_restart(act, state, outcome_queued);
    if (!g_host_journal.active() || g_host_journal.mission != m || g_last_playmode != pm || restarted) {
        host_start_fresh_run(pm, act, state, restarted ? "ensure_run reset" : "initial");
        if (restarted)
            host_broadcast_welcome(state);
    }
}

static void queue_guest_restart_play_mode(uint32_t run_id)
{
    if (!H || !o_RestartPlayMode || !a_ScenarioModePtr)
        return;
    if (g_restart_queued_run == run_id && (g_now - g_restart_queued_at) < 3.0)
        return;
    g_restart_queued_run = run_id;
    g_restart_queued_at = g_now;
    H->log(M, SK_INFO, "adventure: guest queueing RestartPlayMode for host run %08X", run_id);
    H->run_outside_frame(
        [](void*) {
            if (!in_scenario() || !o_RestartPlayMode || !a_ScenarioModePtr)
                return;
            void* sm = *(void**)a_ScenarioModePtr;
            if (!sm || !skg::readable(sm, 0xD0))
                return;
            if (C.clear_puppets)
                C.clear_puppets();
            g_scenario_tearing_down = true;
            {
                callguard::Hold restarting(g_adv_restarting);
                callguard::Depth in_restart(g_in_restart_playmode);
                o_RestartPlayMode(sm);
            }
            void* pm_after = nullptr;
            int32_t st_after = -1, act_after = -1, comp_after = -1;
            if (play_info(pm_after, st_after, act_after, comp_after) && st_after == 3)
                g_scenario_tearing_down = false;
        },
        nullptr);
}

static void SK_THISCALL h_RestartPlayMode(void* sm)
{
    if (!game::on_main() || !o_RestartPlayMode) {
        if (o_RestartPlayMode)
            o_RestartPlayMode(sm);
        return;
    }

    void* pm_before = nullptr;
    int32_t st_before = -1, act_before = -1, comp_before = -1;
    play_info(pm_before, st_before, act_before, comp_before);
    uint32_t override_act = 0xFFFFFFFFu;
    if (in_scenario() && modsdk_hooks::has_hooks(SC_HOOK_ADV_CHECKPOINT)) {
        const wire::Key3 mk = current_mission();
        ScEvAdvCheckpoint cev{};
        cev.struct_size = static_cast<uint32_t>(sizeof(cev));
        cev.action = 1u; // restore_checkpoint
        cev.act_index = act_before >= 0 ? static_cast<uint32_t>(act_before) : 0u;
        cev.adventure_key = {mk.v[0], mk.v[1], mk.v[2]};
        cev.is_host = is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_ADV_CHECKPOINT, &cev);
        if (rc == SC_HOOK_BLOCK)
            return;
        if (rc == SC_HOOK_MODIFIED && cev.act_index <= wire::adventure::kMaxAct)
            override_act = cev.act_index;
    }
    bool prev_ended = (st_before == 5 || st_before == 6 || g_guest_journal.outcome_applied != 0);
    uint32_t prev_guest_run = g_guest_journal.run_id;

    // Clear partner puppets before native Play Again rebuilds scenario objects so no stale puppets survive.
    if (C.clear_puppets && in_scenario())
        C.clear_puppets();

    g_scenario_tearing_down = true;
    {
        callguard::Depth in_restart(g_in_restart_playmode);
        o_RestartPlayMode(sm);
    }

    void* pm = nullptr;
    int32_t state = -1, act = -1, completed = -1;
    bool have_play = play_info(pm, state, act, completed);
    if (have_play && state == 3)
        g_scenario_tearing_down = false;
    if (override_act != 0xFFFFFFFFu && have_play && pm &&
        (is_run_leader() || !connected()) && static_cast<int32_t>(override_act) != act) {
        queue_jump_to_act(static_cast<int32_t>(override_act));
    }

    if (!shared_enabled() || !connected() || !in_scenario())
        return;
    if (!have_play)
        return;

    if (is_run_leader()) {
        host_start_fresh_run(pm, act >= 0 ? act : 0, state, "RestartPlayMode");
        g_last_completed = completed;
        g_last_play_state = state;
        host_broadcast_welcome(state);
    } else if (is_run_follower() && !g_adv_restarting) {
        if (prev_ended && prev_guest_run != 0)
            g_guest_finished_run = prev_guest_run;
        reset_guest_run_state(pm, true);
        next_nonzero_nonce(g_visitor_nonce);
        send_guest_hello(current_mission(), H ? H->time_seconds() : g_now);
        if (H)
            H->log(M, SK_INFO, "adventure: guest native Play Again (finished_run=%08X), sent K_HELLO",
                   g_guest_finished_run);
    }
}

static void SK_THISCALL h_CreditGoal(void* play, void* goal, void* spatial1, void* spatial2)
{
    if (!game::on_main() || !o_CreditGoal) {
        if (o_CreditGoal)
            o_CreditGoal(play, goal, spatial1, spatial2);
        return;
    }
    if (should_suppress_credit_goal(g_suppress_goal_credit))
        return;
    // JumpToAct (0x00F1F3C0) sets play+0xEC = 1 while re-stepping intermediate acts 0..target-1: pass through natively.
    const bool jumping_to_act = skg::readable(play, 0xED) && skg::field<uint8_t>(play, 0xEC) != 0;
    if (!g_adv_applying && g_in_set_act == 0 && !jumping_to_act && in_scenario() &&
        modsdk_hooks::has_hooks(SC_HOOK_ADV_GOAL)) {
        void* gpm = nullptr;
        int32_t gst = -1, gact = -1, gcomp = -1;
        wire::adventure::GoalData ggd{};
        if (play_info(gpm, gst, gact, gcomp) && gpm == play && gact >= 0 &&
            read_goal_row(gpm, goal, static_cast<uint32_t>(gact), ggd)) {
            ScEvAdvGoal gev{};
            gev.struct_size = static_cast<uint32_t>(sizeof(gev));
            gev.peer_id = static_cast<uint32_t>(my_id());
            gev.act_index = static_cast<uint32_t>(gact);
            gev.goal_index = static_cast<uint32_t>(ggd.slot);
            const int32_t cur_prog = (goal && skg::readable(goal, 8)) ? skg::field<int32_t>(goal, 0x04) : 0;
            gev.progress = cur_prog >= 0 ? static_cast<uint32_t>(cur_prog) : 0u;
            gev.required = static_cast<uint32_t>(ggd.required);
            gev.completed = (gev.required > 0u && gev.progress + 1u >= gev.required) ? 1u : 0u;
            gev.is_host = is_host() ? 1u : 0u;
            const ScHookResult grc = modsdk_hooks::dispatch(SC_HOOK_ADV_GOAL, &gev);
            if (grc == SC_HOOK_BLOCK)
                return;
            if (grc == SC_HOOK_MODIFIED && goal && skg::readable(goal, 8) && !IsBadWritePtr((uint8_t*)goal + 4, 4)) {
                if (gev.completed != 0u && gev.required > 0u) {
                    const int32_t pre = static_cast<int32_t>(gev.required) - 1;
                    if (skg::field<int32_t>(goal, 0x04) < pre)
                        skg::field<int32_t>(goal, 0x04) = pre;
                } else {
                    const uint32_t orig_prog = cur_prog >= 0 ? static_cast<uint32_t>(cur_prog) : 0u;
                    if (gev.progress != orig_prog)
                        skg::field<int32_t>(goal, 0x04) =
                            static_cast<int32_t>(std::min<uint32_t>(gev.progress, 100000u));
                }
            }
        }
    }
    if (g_adv_applying || g_in_set_act > 0 || jumping_to_act || !shared_enabled() || !connected() || !in_scenario()) {
        o_CreditGoal(play, goal, spatial1, spatial2);
        return;
    }
    void* pm = nullptr;
    int32_t state = -1, act = -1, completed = -1;
    if (!play_info(pm, state, act, completed) || pm != play || !is_live_play(state) || act < 0) {
        o_CreditGoal(play, goal, spatial1, spatial2);
        return;
    }

    wire::adventure::GoalData gd;
    if (!read_goal_row(pm, goal, (uint32_t)act, gd)) {
        o_CreditGoal(play, goal, spatial1, spatial2);
        return;
    }
    if (gd.kind == kGoalKindMoveTo || gd.kind == kGoalKindGive)
        gd.object_id = extract_spatial_object_id(spatial1);

    // BUG-1816 (GD-18): Suppress local goal triggers while captain is downed (keep native defeat pass-through safe).
    if (play_full_enabled() && g_guest_respawn.downed && !should_pass_credit_natively(gd.kind, spatial1 != nullptr))
        return;

    if (is_run_leader()) {
        host_ensure_run(pm, act, state);
        FlushBringHolds flush{state};
        int32_t before = skg::field<int32_t>(goal, 0x04);
        if (should_hold_adv_jobs_queue(state, pause_guard::no_mp_pause_enabled())) {
            // SGA-16: Under core.no_mp_pause, Esc menu keeps [pm+0x90] == 4 while native simulation
            // (allies, turrets, barrels, Leader's native Poison Blade DoT) keeps running. Retail EP1
            // ScenarioCreditGoal (0x00F1ACF6) returns immediately unless [pm+0x90] == 3, silently
            // dropping Defeat/native goal credits until CheckGoalProgress fails the adventure.
            // Commit the delta to g_host_journal now and defer native application via g_adv_jobs
            // (drained synchronously on 4 -> 3 right after call_set_state(play, 3)).
            if (gd.kind == kGoalKindBring && !g_kind6_holds.peer_holds(gd.act, gd.slot, my_id()))
                g_kind6_holds.add_hold(gd.act, gd.slot, my_id(), gd.required);
            if (skg::field<uint8_t>(goal, 0x00) != 0)
                return;
            gd.required = std::min(gd.required, wire::adventure::kMaxGoalCount);
            // A pending Bring uncredit may already have reduced the journal below native progress.
            if (gd.kind != kGoalKindBring || !g_host_journal.goal_counts.count(HostJournal::goal_key(gd.act, gd.slot)))
                g_host_journal.seed_goal_count(gd.act, gd.slot, (uint32_t)std::max(0, before));
            if (goal_tracks_visited_objects(gd.kind) && gd.object_id != 0 &&
                g_host_journal.visited.is_visited(gd.act, gd.slot, gd.object_id))
                return;
            if (gd.required == 0) {
                auto it = g_host_journal.goal_counts.find(HostJournal::goal_key(gd.act, gd.slot));
                if (it != g_host_journal.goal_counts.end() && it->second >= 1u)
                    return;
            }
            const JournalEntry* e = g_host_journal.commit_goal_delta(gd, 1);
            if (e) {
                g_goals_sent++;
                send_journal_entry(0, *e, true);
                AdvNativeJob job;
                job.kind = AdvJobKind::CreditGoal;
                job.run_id = g_host_journal.run_id;
                job.goal = e->goal;
                queue_adv_job(std::move(job));
                H->log(M, SK_INFO,
                       "adventure: leader deferred Esc goal credit seq=%u act=%u slot=%u kind=%u count=%u/%u",
                       e->seq, e->goal.act, e->goal.slot, e->goal.kind, e->goal.count, e->goal.required);
            }
            return;
        }
        if (goal_tracks_visited_objects(gd.kind) && gd.object_id != 0 &&
            g_host_journal.visited.is_visited(gd.act, gd.slot, gd.object_id))
            return;
        o_CreditGoal(play, goal, spatial1, spatial2);
        int32_t after = skg::field<int32_t>(goal, 0x04);
        if (gd.kind == kGoalKindBring &&
            (after > before || (gd.required <= 1u && !g_kind6_holds.peer_holds(gd.act, gd.slot, my_id())))) {
            g_kind6_holds.add_hold(gd.act, gd.slot, my_id(), gd.required);
        }
        if (after > before) {
            gd.required = std::min(gd.required, wire::adventure::kMaxGoalCount);
            gd.count = std::min((uint32_t)after, wire::adventure::kMaxGoalCount);
            const JournalEntry* e = play_full_enabled()
                                        ? g_host_journal.commit_goal_delta(gd, after - before)
                                        : g_host_journal.commit_goal(gd);
            if (e) {
                retarget_bring_jobs(g_adv_jobs, g_host_journal.run_id, e->goal);
                g_goals_sent++;
                send_journal_entry(0, *e, true);
                H->log(M, SK_INFO, "adventure: leader committed goal seq=%u act=%u slot=%u kind=%u count=%u/%u",
                       e->seq, e->goal.act, e->goal.slot, e->goal.kind, e->goal.count, e->goal.required);
            }
        }
        return;
    }

    if (is_run_follower() && can_send_adv() && g_guest_journal.run_id != 0) {
        // Defeat goals (kind 3) of a named spatial object must pass natively on the guest so Spore does not fail the
        // mission ("You can no longer complete this goal"). Leader defeat is already authoritative via E-B / Death.
        if (should_pass_credit_natively(gd.kind, spatial1 != nullptr)) {
            o_CreditGoal(play, goal, spatial1, spatial2);
            return;
        }
        // Infinite-loop guard: callers such as ScenarioPlay_JumpToAct loop until goal->done/count advances within a
        // single frame. If the exact same (goal, spatial1, count) is re-entered within the same tick, pass through natively.
        int32_t cur_count = skg::field<int32_t>(goal, 0x04);
        static double s_hold_t = -1.0;
        static void* s_hold_goal = nullptr;
        static void* s_hold_spatial = nullptr;
        static int32_t s_hold_count = -1;
        if (s_hold_goal == goal && s_hold_spatial == spatial1 && s_hold_count == cur_count && s_hold_t == g_now) {
            o_CreditGoal(play, goal, spatial1, spatial2);
            return;
        }
        s_hold_t = g_now;
        s_hold_goal = goal;
        s_hold_spatial = spatial1;
        s_hold_count = cur_count;

        // Hold non-defeat local credit and propose delta (+1) to leader so concurrent multi-count goals never drop
        // (BUG-1653, BUG-1737: dedup by (goal, spatial1) so rapid pickups of distinct items never softlock).
        gd.required = std::min(gd.required, wire::adventure::kMaxGoalCount);
        gd.count = std::min((uint32_t)std::max(0, cur_count + 1), wire::adventure::kMaxGoalCount);
        if (g_proposal_dedup.accept(g_guest_journal.run_id, gd.act, gd.slot, (uintptr_t)spatial1, gd.required, g_now)) {
            if (gd.kind == kGoalKindBring)
                g_kind6_holds.add_hold(gd.act, gd.slot, my_id(), gd.required);
            if (play_full_enabled() && leader_supports_play_full()) {
                ext::ProposeDelta msg{{g_guest_journal.mission, g_guest_journal.run_id}, gd, 1};
                send_to_peer_u8(run_leader_peer(), ext::K_PROPOSE_DELTA, msg, true);
            } else {
                wire::adventure::Propose msg{{g_guest_journal.mission, g_guest_journal.run_id}, gd};
                send_to_peer(run_leader_peer(), wire::adventure::K_PROPOSE, msg, true);
            }
            H->log(M, SK_INFO, "adventure: follower proposed goal delta +1 act=%u slot=%u kind=%u (local %u/%u)",
                   gd.act, gd.slot, gd.kind, gd.count, gd.required);
        }
        return;
    }

    o_CreditGoal(play, goal, spatial1, spatial2);
}

// BUG-1670: UncreditGoal (0x00F199A0) when dropping Pick-Up item, leaving Move-To zone, or losing Ally.
static void SK_THISCALL h_UncreditGoal(void* play, void* goal, void* spatial)
{
    if (!game::on_main() || !o_UncreditGoal) {
        if (o_UncreditGoal)
            o_UncreditGoal(play, goal, spatial);
        return;
    }
    if (g_adv_applying || g_in_set_act > 0 || !play_full_enabled() || !connected() || !in_scenario()) {
        o_UncreditGoal(play, goal, spatial);
        return;
    }
    void* pm = nullptr;
    int32_t state = -1, act = -1, completed = -1;
    if (!play_info(pm, state, act, completed) || pm != play || !is_live_play(state) || act < 0) {
        o_UncreditGoal(play, goal, spatial);
        return;
    }
    wire::adventure::GoalData gd;
    if (!read_goal_row(pm, goal, (uint32_t)act, gd)) {
        o_UncreditGoal(play, goal, spatial);
        return;
    }
    if (is_run_leader()) {
        host_ensure_run(pm, act, state);
        FlushBringHolds flush{state};
        if (gd.kind == kGoalKindBring) {
            const uint8_t me = my_id();
            // Suppress local UncreditGoal when another peer still holds satisfaction for this Kind 6 goal,
            // or when Leader itself did not hold satisfaction while a remote peer does.
            if (!g_kind6_holds.peer_holds(gd.act, gd.slot, me)) {
                if (g_kind6_holds.any_holds(gd.act, gd.slot))
                    return;
            } else if (!g_kind6_holds.remove_hold(gd.act, gd.slot, me, gd.required)) {
                return;
            }
        }
        int32_t before = skg::field<int32_t>(goal, 0x04);
        o_UncreditGoal(play, goal, spatial);
        int32_t after = skg::field<int32_t>(goal, 0x04);
        if (after < before) {
            if (const JournalEntry* e = g_host_journal.commit_goal_delta(gd, after - before)) {
                retarget_bring_jobs(g_adv_jobs, g_host_journal.run_id, e->goal);
                g_uncredits_sent++;
                send_journal_entry(0, *e, true);
                H->log(M, SK_INFO, "adventure: leader uncredited goal seq=%u act=%u slot=%u count=%u",
                       e->seq, e->goal.act, e->goal.slot, e->goal.count);
            }
        }
        return;
    }
    if (is_run_follower() && can_send_adv() && g_guest_journal.run_id != 0 && leader_supports_play_full()) {
        if (gd.kind == kGoalKindBring) {
            if (!g_kind6_holds.remove_hold(gd.act, gd.slot, my_id(), gd.required))
                return;
            g_proposal_dedup.clear_goal(gd.act, gd.slot);
        }
        static uint32_t s_un_run = 0, s_un_act = 0, s_un_slot = 0;
        static double s_un_t = -10.0;
        bool throttled = (gd.kind != kGoalKindBring) && s_un_run == g_guest_journal.run_id && s_un_act == gd.act &&
                         s_un_slot == gd.slot && (g_now - s_un_t) < 0.75;
        if (!throttled) {
            s_un_run = g_guest_journal.run_id;
            s_un_act = gd.act;
            s_un_slot = gd.slot;
            s_un_t = g_now;
            ext::ProposeDelta msg{{g_guest_journal.mission, g_guest_journal.run_id}, gd, -1};
            send_to_peer_u8(run_leader_peer(), ext::K_PROPOSE_DELTA, msg, true);
        }
        return;
    }
    o_UncreditGoal(play, goal, spatial);
}

// BUG-1670: Goal Kind 7 Collect item destruction (0x00F19480) syncs across partners so collected items vanish cleanly.
static void __cdecl h_DestroyCollectedItem(void* obj, void* spatial)
{
    if (game::on_main() && !g_in_prop_mirror && play_full_enabled() && connected() && in_scenario() && obj) {
        uint32_t mh = 0;
        int32_t cls = -1;
        wire::adventure::RunHeader hdr;
        if (read_scenario_identity(obj, mh, cls) && active_run_hdr(hdr)) {
            net::Vec3 p = safe_object_pos(obj);
            ext::PropEvent ev;
            ev.hdr = hdr;
            ev.subtype = ext::PROP_COLLECT_DESTROY;
            ev.obj_id = mh;
            ev.class_id = cls;
            ev.pos[0] = p.x; ev.pos[1] = p.y; ev.pos[2] = p.z;
            ev.actor_id = my_id();
            send_run_prop_event(ev);
        }
    }
    if (o_DestroyCollectedItem)
        o_DestroyCollectedItem(obj, spatial);
}

// BUG-1880 / P1-44: Match living partner captain puppets for authored player-team (kind 1) and
// "The Captain" (kind 8) behavior targets across Attack, Trigger, Retaliate, and Follow/Flee/Socialize.
static bool SK_CDECL h_MatchesBehaviorTarget(void* candidate, const void* target)
{
    const uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    const bool native_res = o_MatchesBehaviorTarget ? o_MatchesBehaviorTarget(candidate, target) : false;
    if (native_res || !g_target_party_captains_fix || !game::on_main())
        return native_res;
    if (!in_scenario() || !host_ai_targets_partners() || !candidate || !target)
        return false;
    bool caller_ok = false;
    for (uintptr_t r : g_match_ret) {
        if (r && caller == r) {
            caller_ok = true;
            break;
        }
    }
    if (!caller_ok)
        return false;
    if (!skg::readable(target, 8))
        return false;
    const auto* twords = static_cast<const uint32_t*>(target);
    const uint32_t kind = twords[0];
    if (kind != 1u && kind != 8u)
        return false;
    if (!game::is_puppet(candidate) || !game::listed(candidate) || !skg::readable(candidate, game::kDeadOff + 1) ||
        game::is_dead(candidate))
        return false;
    bool downed = false;
    if (C.sess && C.puppet_of) {
        const uint8_t me = my_id();
        for (const auto& p : C.sess->players()) {
            if (p.id != me && C.puppet_of(p.id) == candidate) {
                downed = g_party_lives.is_downed(p.id);
                break;
            }
        }
    }
    uint32_t avatar_pol = 0u;
    if (kind == 1u) {
        void* av = game::avatar();
        if (!av || !skg::readable(av, 4))
            return false;
        uintptr_t av_vt = *(const uintptr_t*)av;
        if (!av_vt || !skg::readable(reinterpret_cast<const void*>(av_vt + 0x4Cu), 4))
            return false;
        avatar_pol = game::political_id(av);
    }
    if (!should_match_partner_behavior_target(kind, twords[1], avatar_pol, true, downed))
        return false;
    g_target_matches++;
    return true;
}

// BUG-1880: Guard ExplosionDelayExpiry (0x00F24910) and ArmedFuseExpiry (0x00F20810) so FlushPowerupTimers
// (0x00F20310) during scenario cleanup never detonates stale powerups or broadcasts phantom PROP_EXPLODE events.
static void SK_CDECL h_ExplosionDelayExpiry(void* timer)
{
    if (!o_ExplosionDelayExpiry)
        return;
    if (!game::on_main()) {
        o_ExplosionDelayExpiry(timer);
        return;
    }
    if (!scenario_active_play() || !timer || !skg::readable(timer, 8)) {
        g_stale_explosions_blocked++;
        return;
    }
    void* obj = skg::field<void*>(timer, 0x04);
    if (!obj || !game::listed(obj) || !skg::readable(obj, 0x28)) {
        g_stale_explosions_blocked++;
        return;
    }
    o_ExplosionDelayExpiry(timer);
}

static void SK_CDECL h_ArmedFuseExpiry(void* timer)
{
    if (!o_ArmedFuseExpiry)
        return;
    if (!game::on_main()) {
        o_ArmedFuseExpiry(timer);
        return;
    }
    if (!scenario_active_play() || !timer || !skg::readable(timer, 8)) {
        g_stale_explosions_blocked++;
        return;
    }
    void* obj = skg::field<void*>(timer, 0x04);
    if (!obj || !game::listed(obj) || !skg::readable(obj, 0x28)) {
        g_stale_explosions_blocked++;
        return;
    }
    o_ArmedFuseExpiry(timer);
}

static void* scenario_object_combatant(void* obj, uint32_t noun, uint8_t& out_kind);

// Refreshes g_buildings HP snapshots immediately after an explosion so poll_building_deaths does not echo
// N x PROP_DAMAGE (or duplicate K_DEATH_DELTA on mirrored explosions) for collateral blast splash.
static void sync_building_watches_after_blast(bool mark_mirrored_deaths)
{
    for (auto& kv : g_buildings) {
        auto& w = kv.second;
        void* obj = game::live(w.ref);
        if (!obj)
            continue;
        uint8_t pk = 0;
        void* comb = scenario_object_combatant(obj, game::noun_id(obj), pk);
        if (!comb)
            continue;
        float cur_hp = skg::field<float>(comb, 0x38);
        if (!std::isfinite(cur_hp))
            continue;
        if (cur_hp > 0.f) {
            if (cur_hp < w.hp)
                w.hp = cur_hp;
        } else if (mark_mirrored_deaths && !w.dead_counted) {
            w.dead_counted = true;
            w.hp = 0.f;
            if (w.obj_id != 0) {
                uint8_t& d = g_local_bldg_deaths[w.obj_id];
                if (d < wire::adventure::kMaxDeaths)
                    d++;
            }
        }
    }
}

// BUG-1670, BUG-1880: Destructible crate/barrel/mine/grenade explosion (0x00F24730).
static void __cdecl h_PowerupExplode(void* powerup, void* attacker_combatant)
{
    bool sent_explode = false;
    if (game::on_main() && !g_in_prop_mirror && play_full_enabled() && connected() && scenario_active_play() &&
        powerup && skg::readable(powerup, 4)) {
        uintptr_t pvt = *(const uintptr_t*)powerup;
        void* owner_obj = (pvt && skg::readable(reinterpret_cast<const void*>(pvt + 0x04u), 4))
                              ? skg::vcall<void*>(powerup, 0x04 / 4)
                              : nullptr;
        uint32_t mh = 0;
        int32_t cls = -1;
        wire::adventure::RunHeader hdr;
        bool can_emit = is_run_leader() || is_run_follower();
        if (can_emit && owner_obj && game::listed(owner_obj) && skg::readable(owner_obj, 0x28) &&
            read_scenario_identity(owner_obj, mh, cls) && mh != 0 && active_run_hdr(hdr)) {
            net::Vec3 p{};
            if (game::object_position(owner_obj, p) && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z)) {
                ext::PropEvent ev;
                ev.hdr = hdr;
                ev.subtype = ext::PROP_EXPLODE;
                ev.obj_id = mh;
                ev.class_id = cls;
                ev.pos[0] = p.x; ev.pos[1] = p.y; ev.pos[2] = p.z;
                ev.actor_id = my_id();
                send_run_prop_event(ev);
                sent_explode = true;
            }
        }
    }
    if (o_PowerupExplode)
        o_PowerupExplode(powerup, attacker_combatant);
    if (sent_explode)
        sync_building_watches_after_blast(false);
}

// BUG-1653: Gates & Keys (0x00F23AB0).
static void __cdecl h_ActivateGate(void* creature, void* key_powerup, void* gate_powerup)
{
    if (game::on_main() && !g_in_prop_mirror && play_full_enabled() && connected() && in_scenario() && gate_powerup &&
        skg::readable(gate_powerup, 4)) {
        void* gate_obj = skg::vcall<void*>(gate_powerup, 0x04 / 4);
        void* key_obj = (key_powerup && skg::readable(key_powerup, 4)) ? skg::vcall<void*>(key_powerup, 0x04 / 4) : nullptr;
        uint32_t gmh = 0, kmh = 0;
        int32_t gcls = -1, kcls = -1;
        wire::adventure::RunHeader hdr;
        if (gate_obj && read_scenario_identity(gate_obj, gmh, gcls) && active_run_hdr(hdr)) {
            if (key_obj)
                read_scenario_identity(key_obj, kmh, kcls);
            net::Vec3 p = safe_object_pos(gate_obj);
            ext::PropEvent ev;
            ev.hdr = hdr;
            ev.subtype = ext::PROP_GATE_OPEN;
            ev.obj_id = gmh;
            ev.class_id = gcls;
            ev.pos[0] = p.x; ev.pos[1] = p.y; ev.pos[2] = p.z;
            ev.actor_id = my_id();
            ev.extra = kmh;
            send_run_prop_event(ev);
        }
    }
    if (o_ActivateGate)
        o_ActivateGate(creature, key_powerup, gate_powerup);
}

// BUG-1670 / BUG-1696: All 5 powerup pickups (MedKit, EnergyKit, SpeedBoost, DamageBoost, ArmorBoost) + Jump Pad / Teleporter FX.
static void __cdecl h_ReactToPowerup(void* obj1, void* obj2, void* contact)
{
    if (!o_ReactToPowerup)
        return;
    if (!game::on_main() || g_in_prop_mirror || !play_full_enabled() || !connected() || !in_scenario() || !obj1) {
        o_ReactToPowerup(obj1, obj2, contact);
        return;
    }
    void* p_obj = obj1;
    void* other = obj2;
    if (obj2 && (game::cast(obj2, kPowerupTypeA) || game::cast(obj2, kPowerupTypeB))) {
        p_obj = obj2;
        other = obj1;
    }
    void* pw_a = p_obj ? game::cast(p_obj, kPowerupTypeA) : nullptr;
    uint32_t pkind = (pw_a && skg::readable(pw_a, 0x3C)) ? skg::field<uint32_t>(pw_a, 0x38) : 0u;
    uint32_t mh = 0;
    int32_t cls = -1;
    bool track = (pkind >= 1u && pkind <= 8u && pkind != 6u) && other == game::avatar() &&
                 read_scenario_identity(p_obj, mh, cls);
    net::Vec3 ppos = track ? safe_object_pos(p_obj) : net::Vec3{};
    game::LiveRef pref = track ? game::live_ref(p_obj) : game::LiveRef{};

    o_ReactToPowerup(obj1, obj2, contact);

    if (!track)
        return;
    wire::adventure::RunHeader hdr;
    if (!active_run_hdr(hdr))
        return;
    if (should_sync_powerup_destroy(pkind)) {
        // Powerup pickup consumed if destroyed/gone after ReactToPowerup (MedKit=1 and EnergyKit=2 stay per-captain, GD-63)
        if (!game::live(pref) || game::is_destroyed(p_obj)) {
            ext::PropEvent ev;
            ev.hdr = hdr;
            ev.subtype = ext::PROP_POWERUP;
            ev.obj_id = mh;
            ev.class_id = cls;
            ev.pos[0] = ppos.x; ev.pos[1] = ppos.y; ev.pos[2] = ppos.z;
            ev.actor_id = my_id();
            ev.extra = pkind;
            send_run_prop_event(ev);
        }
    } else if (pkind == 7u || pkind == 8u) {
        static double s_pad_t = -10.0;
        static uint32_t s_pad_id = 0;
        if (s_pad_id != mh || (g_now - s_pad_t) >= 0.4) {
            s_pad_id = mh;
            s_pad_t = g_now;
            ext::PropEvent ev;
            ev.hdr = hdr;
            ev.subtype = ext::PROP_PAD_FX;
            ev.obj_id = mh;
            ev.class_id = cls;
            ev.pos[0] = ppos.x; ev.pos[1] = ppos.y; ev.pos[2] = ppos.z;
            ev.actor_id = my_id();
            ev.extra = pkind;
            send_run_prop_event(ev);
        }
    }
}

// BUG-1653: Captain held items & NPC/vehicle/building item transfers (OnPickUp 0xF1AED0 / OnDrop 0xF1B060).
static void SK_THISCALL h_OnPickUp(void* play, void* creature, void* item)
{
    if (o_OnPickUp)
        o_OnPickUp(play, creature, item);
    if (!game::on_main() || g_in_prop_mirror || !play_full_enabled() || !connected() || !in_scenario() || !item ||
        !creature)
        return;
    void* av = game::avatar();
    uint32_t npc_extra = 0;
    if (!av || creature != av) {
        // Goal Kind 9 (Give/Deliver): relay scenario NPC pickups so peers transfer the item directly to the
        // receiving NPC instead of leaving a ground duplicate that can be delivered again.
        if (game::is_puppet(creature))
            return;
        uint32_t npc_mh = 0;
        int32_t npc_cls = -1;
        if (!read_scenario_identity(creature, npc_mh, npc_cls))
            return;
        uint32_t ser = game::object_serial(creature);
        uint32_t hk = (is_run_follower() && ser) ? g_pairing.host_for_local(ser) : ser;
        npc_extra = hk ? hk : npc_mh;
        if (npc_extra == 0)
            return;
    }
    uint32_t mh = 0;
    int32_t cls = -1;
    wire::adventure::RunHeader hdr;
    if (!read_scenario_identity(item, mh, cls) || !active_run_hdr(hdr))
        return;
    net::Vec3 p = safe_object_pos(item);
    ext::PropEvent ev;
    ev.hdr = hdr;
    ev.subtype = ext::PROP_ITEM_PICKUP;
    ev.obj_id = mh;
    ev.class_id = cls;
    ev.pos[0] = p.x; ev.pos[1] = p.y; ev.pos[2] = p.z;
    ev.actor_id = my_id();
    ev.extra = npc_extra;
    send_run_prop_event(ev);
}

static void SK_THISCALL h_OnDrop(void* play, void* creature, void* item)
{
    if (o_OnDrop)
        o_OnDrop(play, creature, item);
    if (!game::on_main() || g_in_prop_mirror || !play_full_enabled() || !connected() || !in_scenario() || !item)
        return;
    void* av = game::avatar();
    if (!av || creature != av)
        return;
    uint32_t mh = 0;
    int32_t cls = -1;
    wire::adventure::RunHeader hdr;
    if (!read_scenario_identity(item, mh, cls) || !active_run_hdr(hdr))
        return;
    net::Vec3 p = safe_object_pos(item);
    ext::PropEvent ev;
    ev.hdr = hdr;
    ev.subtype = ext::PROP_ITEM_DROP;
    ev.obj_id = mh;
    ev.class_id = cls;
    ev.pos[0] = p.x; ev.pos[1] = p.y; ev.pos[2] = p.z;
    ev.actor_id = my_id();
    send_run_prop_event(ev);
}

// Snapshots a creature's stun stimulus (AI +0xB4C) and timed modifier goal-slot state (+0xB48) so
// h_CreatureAbilityHit only relays Stun/Poison when the proc actually landed (BUG-1737).
static bool snapshot_creature_stun(void* c, uint32_t& out_sig)
{
    out_sig = 0;
    if (!c || !skg::readable(c, 0xB50))
        return false;
    uint8_t* ai = skg::field<uint8_t*>(c, 0xB4C);
    if (!ai || !skg::readable(ai, 0x1C8))
        return false;
    uint32_t h = 2166136261u;
    for (int i = 0; i < 8; i++) {
        uint8_t* s = ai + 8 + i * 0x38;
        uint32_t lo = *(const uint32_t*)s;
        if ((lo & 0x1000u) != 0) {
            uint32_t words[4] = {(uint32_t)i, lo, *(const uint32_t*)(s + 8), *(const uint32_t*)(s + 0x10)};
            h = fnv1a_32(words, sizeof(words), h);
        }
    }
    out_sig = h;
    return true;
}

static bool snapshot_creature_goals(void* c, uint32_t& out_sig)
{
    out_sig = 0;
    if (!c || !skg::readable(c, 0xB50))
        return false;
    uint8_t* g = skg::field<uint8_t*>(c, 0xB48);
    if (!g || !skg::readable(g, 0x230))
        return false;
    uint32_t h = 2166136261u;
    uint32_t mask = *(const uint32_t*)(g + 0x22C);
    h = fnv1a_32(&mask, sizeof(mask), h);
    for (int i = 0; i < 8; i++) {
        uint8_t* sl = g + i * 0x44;
        int32_t tmpl = *(const int32_t*)(sl + 0x24);
        if (tmpl != -1) {
            uint32_t words[4] = {(uint32_t)i, *(const uint32_t*)(sl + 0x20), (uint32_t)tmpl,
                                 *(const uint32_t*)(sl + 0x2C)};
            h = fnv1a_32(words, sizeof(words), h);
        }
    }
    out_sig = h;
    return true;
}

// BUG-1653, BUG-1670, BUG-1737, BUG-1871: Non-damage captain abilities (Stun, Knockback 0x1F, Mind Meld 0x49,
// Raging Roar 0x31, GA Freeze 0x4B, Stunning Dance 0x55) and Poison Blade DoT (0x00C20390 case 2 -> 0x00BCA980).
static bool SK_THISCALL h_CreatureAbilityHit(void* attacker, void* target_combatant, uint32_t ability_idx, uint32_t arg3)
{
    // BUG-1816 (GD-18): Suppress outgoing captain abilities while downed.
    if (game::on_main() && play_full_enabled() && connected() && in_scenario() && g_guest_respawn.downed && attacker &&
        attacker == game::avatar())
        return false;
    bool want_track = game::on_main() && !g_in_ability_mirror && play_full_enabled() && connected() && in_scenario() &&
                      attacker && target_combatant;
    void* pre_target_c = nullptr;
    game::LiveRef pre_target_ref;
    bool had_stun_before = false, had_goals_before = false;
    uint32_t stun_before = 0, goals_before = 0;
    if (want_track && skg::readable(target_combatant, 4)) {
        pre_target_c = skg::vcall<void*>(target_combatant, 0x5C / 4, kCreatureBaseType);
        if (pre_target_c) {
            pre_target_ref = game::live_ref(pre_target_c, kCreatureNoun);
            had_stun_before = snapshot_creature_stun(pre_target_c, stun_before);
            had_goals_before = snapshot_creature_goals(pre_target_c, goals_before);
        }
    }

    struct ConeStunCand {
        game::LiveRef ref;
        uint32_t stun_before = 0;
    };
    std::vector<ConeStunCand> cone_cands;
    if (want_track && skg::readable(attacker, 4)) {
        void* av = game::avatar();
        void* av_herd = game::avatar_herd();
        if ((attacker == av) || (av_herd && game::herd_of(attacker) == av_herd)) {
            uint32_t n_ab = skg::vcall<uint32_t>(attacker, 0xB0 / 4);
            if (ability_idx < n_ab) {
                uint8_t* pre_ab = skg::vcall<uint8_t*>(attacker, 0xB4 / 4, ability_idx);
                if (pre_ab && skg::readable(pre_ab, 0xD4)) {
                    uint32_t* eff_beg = skg::field<uint32_t*>(pre_ab, 0xB8);
                    uint32_t* eff_end = skg::field<uint32_t*>(pre_ab, 0xBC);
                    float* ch_beg = skg::field<float*>(pre_ab, 0xCC);
                    float* ch_end = skg::field<float*>(pre_ab, 0xD0);
                    size_t eff_cnt =
                        (eff_beg && eff_end && eff_end > eff_beg) ? std::min<size_t>((size_t)(eff_end - eff_beg), 8u) : 0u;
                    size_t ch_cnt =
                        (ch_beg && ch_end && ch_end > ch_beg) ? std::min<size_t>((size_t)(ch_end - ch_beg), 8u) : 0u;
                    const float* ch_ptr = (ch_cnt > 0 && skg::readable(ch_beg, ch_cnt * 4u)) ? ch_beg : nullptr;
                    if (eff_cnt > 0 && skg::readable(eff_beg, eff_cnt * 4u) &&
                        ability_has_cone_stun(eff_beg, eff_cnt, ch_ptr, ch_ptr ? ch_cnt : 0u)) {
                        float cone_dist = skg::field<float>(pre_ab, 0x94);
                        float cone_rad = skg::field<float>(pre_ab, 0x98);
                        if (!std::isfinite(cone_dist) || cone_dist < 0.f)
                            cone_dist = 0.f;
                        if (!std::isfinite(cone_rad) || cone_rad < 0.f)
                            cone_rad = 0.f;
                        float max_r = std::clamp(cone_dist + cone_rad + 15.f, 20.f, 120.f);
                        struct ScanCtx {
                            void* attacker;
                            void* pre_target_c;
                            net::Vec3 ap;
                            float max_r2;
                            std::vector<ConeStunCand>* out;
                        } sctx{attacker, pre_target_c, game::position(attacker), max_r * max_r, &cone_cands};
                        game::for_each_object(
                            [](void* obj, uint32_t noun, void* u) {
                                auto* sc = static_cast<ScanCtx*>(u);
                                if (noun != kCreatureNoun || obj == sc->attacker || obj == sc->pre_target_c)
                                    return true;
                                if (sc->out->size() >= 64u || game::is_dead(obj))
                                    return true;
                                net::Vec3 p = game::position(obj);
                                float dx = p.x - sc->ap.x, dy = p.y - sc->ap.y, dz = p.z - sc->ap.z;
                                if (dx * dx + dy * dy + dz * dz > sc->max_r2)
                                    return true;
                                uint32_t sig = 0;
                                if (snapshot_creature_stun(obj, sig))
                                    sc->out->push_back({game::live_ref(obj, kCreatureNoun), sig});
                                return true;
                            },
                            &sctx);
                    }
                }
            }
        }
    }

    bool res = o_CreatureAbilityHit ? o_CreatureAbilityHit(attacker, target_combatant, ability_idx, arg3) : false;
    // P0-23: ApplyAttackEffect (0x00C20390) returns bTargetDead (true ONLY on kill!). Do not early-return on !res;
    // rely on ability_idx < n_ab and the stun/goals state-diff snapshots.
    if (!should_track_ability_hit(want_track, res))
        return res;
    void* av = game::avatar();
    void* av_herd = game::avatar_herd();
    bool from_local = (attacker == av) || (av_herd && game::herd_of(attacker) == av_herd);
    if (!from_local)
        return res;
    wire::adventure::RunHeader hdr;
    if (!active_run_hdr(hdr))
        return res;

    // Query ability descriptor from attacker vtable (+0xB0 count, +0xB4 get)
    if (!skg::readable(attacker, 4))
        return res;
    uint32_t n_ab = skg::vcall<uint32_t>(attacker, 0xB0 / 4);
    if (ability_idx >= n_ab)
        return res;
    uint8_t* ab = skg::vcall<uint8_t*>(attacker, 0xB4 / 4, ability_idx);
    if (!ab || !skg::readable(ab, 0xD4))
        return res;

    uint32_t ab_type = skg::field<uint32_t>(ab, 0x08);
    float duration = skg::field<float>(ab, 0x80);
    float power = skg::field<float>(ab, 0x3C);
    float tick_dmg = skg::field<float>(ab, 0x84);
    if (!std::isfinite(duration) || duration < 0.f)
        duration = 0.f;
    if (!std::isfinite(power) || power < 0.f)
        power = 0.f;
    if (!std::isfinite(tick_dmg) || tick_dmg < 0.f)
        tick_dmg = 0.f;

    // Resolve live target creature after hit
    void* target_c = pre_target_ref ? game::live(pre_target_ref) : nullptr;
    uint32_t target_hk = 0;
    int32_t target_cls = -1;
    if (target_c) {
        uint32_t ser = game::object_serial(target_c);
        uint32_t mh = 0;
        read_scenario_identity(target_c, mh, target_cls);
        if (is_run_follower() && ser)
            target_hk = g_pairing.host_for_local(ser);
        else
            target_hk = ser;
    }

    auto emit = [&](uint8_t op, float dur, float mag, const float dir[3]) {
        ext::AbilityFx fx;
        fx.hdr = hdr;
        fx.op = op;
        fx.target_host_key = target_hk;
        fx.class_id = target_cls;
        fx.ability_type = ab_type;
        fx.duration = std::clamp(dur, 0.f, 600.f);
        fx.magnitude = std::clamp(mag, 0.f, wire::adventure::kMaxHitDamage);
        if (dir) {
            fx.dir[0] = std::isfinite(dir[0]) ? dir[0] : 0.f;
            fx.dir[1] = std::isfinite(dir[1]) ? dir[1] : 0.f;
            fx.dir[2] = std::isfinite(dir[2]) ? dir[2] : 0.f;
        }
        send_run_ability_fx(fx);
    };

    float zero_dir[3] = {0.f, 0.f, 0.f};
    bool emitted_stun = false;
    if (ab_type == 0x1Fu && target_c && target_hk) {
        // Knockback / Charge impulse (0x1F): match EP1 sKnockbackScale (10.0f) and skip avatar/baby targets.
        bool is_av_or_baby =
            (skg::readable(target_c, 0xB5C) && ((skg::field<uint32_t>(target_c, 0xB58) & 0x200u) != 0)) ||
            (skg::readable(target_c, 0xB38) && skg::field<int32_t>(target_c, 0xB34) == 0);
        float strength = charge_knockback_strength(power, is_av_or_baby);
        if (strength > 0.f) {
            net::Vec3 pa = game::position(attacker);
            net::Vec3 pt = game::position(target_c);
            float dx = pt.x - pa.x, dy = pt.y - pa.y, dz = pt.z - pa.z;
            float len = std::sqrt(dx * dx + dy * dy + dz * dz);
            float dir[3] = {len > 1e-4f ? dx / len : 0.f, len > 1e-4f ? dy / len : 0.f, len > 1e-4f ? dz / len : 0.f};
            emit(ext::AB_KNOCKBACK, 0.f, strength, dir);
        }
    } else if (ab_type == 0x20u && target_c && target_hk && had_stun_before) {
        // Spit (0x20) stuns a charging target (EP1 0x00C20880..0x00C208BA): detect via stun snapshot diff.
        uint32_t spit_stun_after = 0;
        if (snapshot_creature_stun(target_c, spit_stun_after) && spit_stun_after != stun_before) {
            emit(ext::AB_STUN, duration > 0.f ? duration : 3.f, 0.f, zero_dir);
            emitted_stun = true;
        }
    } else if (ab_type == 0x49u && target_c && target_hk) {
        // Mind Meld / Charm (0x49)
        emit(ext::AB_CHARM, 15.f, 0.f, zero_dir);
    } else if (ab_type == 0x31u && target_c && target_hk) {
        // Raging Roar / Fear (0x31; note 0x3B is Tribal Stone Axes, NOT Fear; BUG-1871)
        emit(ext::AB_FEAR, duration > 0.f ? duration : 6.f, 0.f, zero_dir);
    } else if ((ab_type == 0x4Bu || ab_type == 0x55u) && target_c && target_hk) {
        // GA Freeze (0x4B) and Stunning Dance (0x55) crowd-control stun (BUG-1871)
        emit(ext::AB_STUN, duration > 0.f ? duration : 6.f, 0.f, zero_dir);
        emitted_stun = true;
    }

    // Inspect ability effect table [+0xB8..+0xBC] and proc probabilities [+0xCC..+0xD0] for Stun (1), Poison DoT (2),
    // and Cone Stun (4, EP1 0x00C20E86..0x00C20FB6).
    uint32_t* eff_beg = skg::field<uint32_t*>(ab, 0xB8);
    uint32_t* eff_end = skg::field<uint32_t*>(ab, 0xBC);
    float* ch_beg = skg::field<float*>(ab, 0xCC);
    float* ch_end = skg::field<float*>(ab, 0xD0);
    size_t ch_cnt = (ch_beg && ch_end && ch_end > ch_beg) ? std::min<size_t>((size_t)(ch_end - ch_beg), 8u) : 0u;
    if (eff_beg && eff_end && eff_end > eff_beg) {
        size_t cnt = std::min<size_t>((size_t)(eff_end - eff_beg), 8u);
        uint32_t stun_after = 0, goals_after = 0;
        bool has_stun_after = target_c && target_hk && had_stun_before && snapshot_creature_stun(target_c, stun_after);
        bool has_goals_after =
            target_c && target_hk && had_goals_before && snapshot_creature_goals(target_c, goals_after);
        bool emitted_cone_stun = false;
        if (skg::readable(eff_beg, cnt * 4u)) {
            for (size_t i = 0; i < cnt; i++) {
                if (i < ch_cnt && skg::readable(ch_beg + i, 4u)) {
                    float chance = ch_beg[i];
                    if (!std::isfinite(chance) || chance <= 0.f)
                        continue;
                }
                uint32_t kind = eff_beg[i];
                if (kind == 1u && target_c && target_hk && duration > 0.f && !emitted_stun) {
                    if (has_stun_after && stun_after == stun_before)
                        continue;
                    emit(ext::AB_STUN, duration, 0.f, zero_dir);
                    emitted_stun = true;
                } else if (kind == 2u && target_c && target_hk) {
                    if (has_goals_after && goals_after == goals_before)
                        continue;
                    emit(ext::AB_POISON_DOT, duration > 0.f ? duration : 6.f, tick_dmg > 0.f ? tick_dmg : 5.f, zero_dir);
                } else if (kind == 4u && duration > 0.f && !emitted_cone_stun && !cone_cands.empty()) {
                    emitted_cone_stun = true;
                    for (const auto& cc : cone_cands) {
                        void* c = game::live(cc.ref);
                        if (!c || game::is_dead(c))
                            continue;
                        uint32_t c_stun_after = 0;
                        if (!snapshot_creature_stun(c, c_stun_after) || c_stun_after == cc.stun_before)
                            continue;
                        uint32_t ser = game::object_serial(c);
                        uint32_t mh = 0;
                        int32_t c_cls = -1;
                        read_scenario_identity(c, mh, c_cls);
                        uint32_t c_hk = (is_run_follower() && ser) ? g_pairing.host_for_local(ser) : ser;
                        if (!c_hk)
                            continue;
                        ext::AbilityFx fx;
                        fx.hdr = hdr;
                        fx.op = ext::AB_STUN;
                        fx.target_host_key = c_hk;
                        fx.class_id = c_cls;
                        fx.ability_type = ab_type;
                        fx.duration = std::clamp(duration, 0.f, 600.f);
                        fx.magnitude = 0.f;
                        send_run_ability_fx(fx);
                    }
                }
            }
        }
    }
    return res;
}

// BUG-1670: Captain social abilities (0x00D9BBD0 -> OnBefriend 0x00F1D310).
static uint32_t SK_THISCALL h_CreatureSocialSuccess(void* session, void* npc, void* other)
{
    uint32_t anim = o_CreatureSocialSuccess ? o_CreatureSocialSuccess(session, npc, other) : 0xFFFFFFFFu;
    if (game::on_main() && !g_in_ability_mirror && play_full_enabled() && connected() && in_scenario() && npc) {
        uint32_t mh = 0;
        int32_t cls = -1;
        wire::adventure::RunHeader hdr;
        if (read_scenario_identity(npc, mh, cls) && active_run_hdr(hdr)) {
            uint32_t ser = game::object_serial(npc);
            uint32_t hk = is_run_follower() ? g_pairing.host_for_local(ser) : ser;
            ext::AbilityFx fx;
            fx.hdr = hdr;
            fx.op = ext::AB_SOCIAL_SUCCESS;
            fx.target_host_key = hk ? hk : mh;
            fx.class_id = cls;
            send_run_ability_fx(fx);
        }
    }
    return anim;
}

// BUG-1670 / BUG-1696: GA Posse recruitment (0x00D542E0, returns bool in AL) and dismissal/loss (OnLoseAlly 0x00F1B470).
static bool SK_THISCALL h_PosseAddMember(void* posse, void* creature)
{
    bool ok = o_PosseAddMember ? o_PosseAddMember(posse, creature) : false;
    if (ok && game::on_main() && !g_in_ability_mirror && play_full_enabled() && connected() && in_scenario() &&
        creature) {
        // Mind Meld (0x49) sets creature+0xE68 != 0 before calling AddMember and is relayed via AB_CHARM;
        // do not also emit AB_POSSE_RECRUIT or receivers will double-apply and underflow mnUncountedMembers.
        bool mind_melded = skg::readable(creature, 0xE69) && skg::field<uint8_t>(creature, 0xE68) != 0;
        if (!should_emit_posse_recruit(mind_melded))
            return ok;
        uint32_t mh = 0;
        int32_t cls = -1;
        wire::adventure::RunHeader hdr;
        if (read_scenario_identity(creature, mh, cls) && active_run_hdr(hdr)) {
            uint32_t ser = game::object_serial(creature);
            uint32_t hk = is_run_follower() ? g_pairing.host_for_local(ser) : ser;
            ext::AbilityFx fx;
            fx.hdr = hdr;
            fx.op = ext::AB_POSSE_RECRUIT;
            fx.target_host_key = hk ? hk : mh;
            fx.class_id = cls;
            send_run_ability_fx(fx);
        }
    }
    return ok;
}

static void SK_THISCALL h_OnLoseAlly(void* play, void* creature)
{
    g_lose_ally_calls++;
    if (o_OnLoseAlly)
        o_OnLoseAlly(play, creature);
    if (game::on_main() && !g_in_ability_mirror && play_full_enabled() && connected() && in_scenario() && creature) {
        uint32_t mh = 0;
        int32_t cls = -1;
        wire::adventure::RunHeader hdr;
        if (read_scenario_identity(creature, mh, cls) && active_run_hdr(hdr)) {
            uint32_t ser = game::object_serial(creature);
            uint32_t hk = is_run_follower() ? g_pairing.host_for_local(ser) : ser;
            ext::AbilityFx fx;
            fx.hdr = hdr;
            fx.op = ext::AB_POSSE_DISMISS;
            fx.target_host_key = hk ? hk : mh;
            fx.class_id = cls;
            send_run_ability_fx(fx);
        }
    }
}

// BUG-1670 / BUG-1816 (GD-63): GA Speed 1x/2x/3x (cGameTimeManager::SetSpeed 0x00B32560) is Run-Leader only.
static void SK_THISCALL h_SetSpeed(void* tm, int speed_idx)
{
    if (game::on_main() && !g_in_time_sync && play_full_enabled() && connected() && in_scenario() &&
        speed_idx >= 0 && speed_idx <= 2) {
        wire::adventure::RunHeader hdr;
        void* pm = nullptr;
        int32_t st = -1, act = -1, comp = -1;
        if (is_run_follower() && active_run_hdr(hdr) && play_info(pm, st, act, comp) && st == 3 &&
            speed_idx != g_leader_speed_idx) {
            if (C.feed && (g_now - g_speed_notice_at) >= 2.0) {
                g_speed_notice_at = g_now;
                C.feed(i18n::tr("Only the Run Leader can change adventure speed"));
            }
            return;
        }
    }
    if (o_SetSpeed)
        o_SetSpeed(tm, speed_idx);
    if (!game::on_main() || g_in_time_sync || !play_full_enabled() || !connected() || !in_scenario())
        return;
    if (speed_idx < 0 || speed_idx > 2)
        return;
    wire::adventure::RunHeader hdr;
    if (!active_run_hdr(hdr))
        return;
    if (is_run_leader()) {
        g_leader_speed_idx = speed_idx;
        ext::TimeSync msg{hdr, ext::TIME_SPEED, speed_idx};
        broadcast_adv_u8(ext::K_TIME_SYNC, msg, true);
        g_time_syncs++;
    }
}

// BUG-2049: backward-compatible reader for ext::K_ABILITY_FX that also accepts Talk-To speech bubble sub-op (10).
static bool read_ability_fx_ext(net::Reader& r, ext::AbilityFx& fx)
{
    if (!fx.hdr.read(r))
        return false;
    fx.op = r.u8();
    fx.target_host_key = r.u32();
    fx.class_id = (int32_t)r.u32();
    fx.ability_type = r.u32();
    fx.duration = r.f32();
    fx.magnitude = r.f32();
    for (float& f : fx.dir)
        f = r.f32();
    bool op_ok = (fx.op >= ext::AB_STUN && fx.op <= ext::AB_POSSE_DISMISS) ||
                 (g_hud_dialog_sync_fix && fx.op == kAbTalkBubble);
    return r.ok() && fx.hdr.run_id != 0 && op_ok &&
           std::isfinite(fx.duration) && fx.duration >= 0.f && fx.duration <= 600.f &&
           std::isfinite(fx.magnitude) && fx.magnitude >= 0.f && fx.magnitude <= wire::adventure::kMaxHitDamage &&
           wire::finite3(fx.dir);
}

// BUG-2049: native floating combat HP bar rollover for Follower hits and HP drops on paired GA creatures.
static void show_creature_rollover(void* creature)
{
    if (!g_hud_dialog_sync_fix || !a_ShowRollover || !creature || !game::creature_listed(creature) ||
        game::is_dead(creature))
        return;
    float param = a_RolloverParam ? skg::cdecl_call<float>(a_RolloverParam, creature, (uint8_t)0) : 0.0f;
    if (!std::isfinite(param))
        param = 0.0f;
    skg::cdecl_call<void>(a_ShowRollover, creature, param, (uint8_t)0);
}

// BUG-2049: leader timer snapshot payload carried as an optional 8-byte tail on ext::K_TIME_SYNC (TIME_SPEED).
static void send_leader_timer_sync(void* pm, uint8_t peer = 0xFF, bool reliable = false)
{
    if (!g_hud_dialog_sync_fix || !play_full_enabled() || !is_run_leader() || !pm || !skg::readable(pm, 0xC4))
        return;
    wire::adventure::RunHeader hdr;
    if (!active_run_hdr(hdr))
        return;
    struct TimeSyncWithTimers {
        ext::TimeSync base;
        int32_t act_timer_ms = 0;
        int32_t elapsed_ms = 0;
        void write(net::Writer& w) const
        {
            base.write(w);
            w.u32((uint32_t)act_timer_ms);
            w.u32((uint32_t)elapsed_ms);
        }
    };
    TimeSyncWithTimers msg{{hdr, ext::TIME_SPEED, (int32_t)g_leader_speed_idx},
                           skg::field<int32_t>(pm, 0xBC), skg::field<int32_t>(pm, 0xC0)};
    if (peer == 0xFF)
        broadcast_adv_u8(ext::K_TIME_SYNC, msg, reliable);
    else
        send_to_peer_u8(peer, ext::K_TIME_SYNC, msg, reliable);
    g_timer_syncs_tx++;
}

// BUG-2049: block premature local timeout-triggered CompleteAct on Follower so Leader's journal advances acts cleanly.
static void SK_THISCALL h_CompleteAct(void* play)
{
    if (!game::on_main() || !o_CompleteAct) {
        if (o_CompleteAct)
            o_CompleteAct(play);
        return;
    }
    if (g_hud_dialog_sync_fix && !g_adv_applying && is_run_follower() && play_full_enabled() && in_scenario() &&
        g_guest_journal.run_id != 0 && g_guest_journal.outcome_applied == 0) {
        return;
    }
    o_CompleteAct(play);
}

// BUG-2049 / P1-47: relay Talk-To speech dialog bubbles for any listed scenario object
// (creatures, buildings, vehicles, gates, props) across GA teammates.
static void SK_CDECL h_ShowTalkBubble(void* npc)
{
    if (o_ShowTalkBubble)
        o_ShowTalkBubble(npc);
    if (!game::on_main() || g_applying_talk || !g_hud_dialog_sync_fix || !play_full_enabled() || !connected() ||
        !scenario_active_play() || !npc || !game::listed(npc))
        return;
    wire::adventure::RunHeader hdr;
    if (!active_run_hdr(hdr))
        return;
    uint32_t mh = 0;
    int32_t cls = -1;
    if (!read_scenario_identity(npc, mh, cls))
        return;
    uint32_t hk = 0;
    if (game::listed(npc, kCreatureNoun)) {
        if (is_run_leader()) {
            hk = game::object_serial(npc);
        } else if (is_run_follower()) {
            uint32_t ser = game::object_serial(npc);
            hk = ser ? g_pairing.host_for_local(ser) : 0u;
        }
    } else if (game::listed(npc, kVehicleNoun)) {
        if (is_run_leader()) {
            hk = game::object_serial(npc);
        } else if (is_run_follower()) {
            uint32_t ser = game::object_serial(npc);
            auto it = ser ? g_vehicle_local_to_host.find(ser) : g_vehicle_local_to_host.end();
            hk = (it != g_vehicle_local_to_host.end()) ? it->second : 0u;
        }
    }
    if (!hk)
        hk = mh;
    if (!hk)
        return;
    ext::AbilityFx ev;
    ev.hdr = hdr;
    ev.op = kAbTalkBubble;
    ev.target_host_key = hk;
    ev.class_id = cls;
    ev.ability_type = mh;
    net::Vec3 p = safe_object_pos(npc);
    ev.dir[0] = p.x;
    ev.dir[1] = p.y;
    ev.dir[2] = p.z;
    if (is_run_leader())
        broadcast_adv_u8(ext::K_ABILITY_FX, ev, true);
    else
        send_to_peer_u8(run_leader_peer(), ext::K_ABILITY_FX, ev, true);
    g_talk_bubbles_tx++;
}

static void SK_THISCALL h_SetCurrentAct(void* play, int act, bool skip_setup)
{
    if (!game::on_main() || !o_SetCurrentAct) {
        if (o_SetCurrentAct)
            o_SetCurrentAct(play, act, skip_setup);
        return;
    }
    int32_t prev_act_sdk = -1;
    if (!skip_setup && in_scenario() &&
        (modsdk_hooks::has_hooks(SC_HOOK_ADV_ACT_CHANGE) || modsdk_hooks::has_hooks(SC_HOOK_ADV_CHECKPOINT))) {
        void* apm = nullptr;
        int32_t ast = -1, acomp = -1;
        play_info(apm, ast, prev_act_sdk, acomp);
        if (modsdk_hooks::has_hooks(SC_HOOK_ADV_ACT_CHANGE)) {
            const wire::Key3 mk = current_mission();
            ScEvAdvActChange aev{};
            aev.struct_size = static_cast<uint32_t>(sizeof(aev));
            aev.prev_act = prev_act_sdk >= 0 ? static_cast<uint32_t>(prev_act_sdk) : 0u;
            aev.new_act = act >= 0 ? static_cast<uint32_t>(act) : 0u;
            aev.adventure_key = {mk.v[0], mk.v[1], mk.v[2]};
            aev.is_host = is_host() ? 1u : 0u;
            if (modsdk_hooks::dispatch(SC_HOOK_ADV_ACT_CHANGE, &aev) == SC_HOOK_BLOCK)
                return;
        }
    }
    // P1-46: Destroy any unregistered SpawnMissingActor creatures from other acts before SetCurrentAct
    // rebuilds the act cast so spawner/overflow creatures never leak across act transitions.
    if (in_scenario() && is_run_follower() && !g_spawned_missing.empty()) {
        for (auto it = g_spawned_missing.begin(); it != g_spawned_missing.end();) {
            void* c = game::live(it->ref);
            if (!c) {
                it = g_spawned_missing.erase(it);
                continue;
            }
            if (should_prune_spawned_missing_for_act(it->act, act, it->registered_in_tab)) {
                game::destroy_creature(c);
                if (it->host_key != 0) {
                    g_driven.erase(it->host_key);
                    g_pairing.unpair_host(it->host_key);
                }
                it = g_spawned_missing.erase(it);
                continue;
            }
            ++it;
        }
    }
    // Despawn partner captain puppets from avatar_herd before SetCurrentAct rebuilds the scenario cast.
    // Leaving a co-op puppet inside avatar_herd across SetCurrentAct causes a pure virtual call (R6025)
    // in cCreatureAnimal::NPCTickAI -> Creature_LocoReset ~2 ms later; puppets::tick respawns cleanly next frame.
    if (C.clear_puppets && in_scenario())
        C.clear_puppets();
    {
        callguard::Depth in_act(g_in_set_act);
        o_SetCurrentAct(play, act, skip_setup);
    }
    if (!skip_setup && in_scenario() && act > 0 && modsdk_hooks::has_hooks(SC_HOOK_ADV_CHECKPOINT)) {
        const wire::Key3 mk = current_mission();
        ScEvAdvCheckpoint cev{};
        cev.struct_size = static_cast<uint32_t>(sizeof(cev));
        cev.action = 0u; // save_checkpoint
        cev.act_index = static_cast<uint32_t>(act);
        cev.adventure_key = {mk.v[0], mk.v[1], mk.v[2]};
        cev.is_host = is_host() ? 1u : 0u;
        modsdk_hooks::dispatch(SC_HOOK_ADV_CHECKPOINT, &cev);
    }

    if (!shared_enabled() || !connected() || !in_scenario())
        return;
    void* pm = nullptr;
    int32_t state = -1, cur_act = -1, completed = -1;
    if (!play_info(pm, state, cur_act, completed) || pm != play || act < 0)
        return;

    if (is_run_leader()) {
        // JumpToAct(act > 0) calls SetCurrentAct(0..target-1, /*skip_setup=*/true) as intermediate steps before the
        // final SetCurrentAct(target, false): ignore intermediate skip_setup calls so they never reset the run.
        if (g_in_restart_playmode > 0 || skip_setup)
            return;
        // Fallback replay detector: native Play Again calls SetCurrentAct(0, false) while state is 0..3.
        if (state >= 0 && state <= 3 && act == 0 && g_host_journal.active() &&
            (g_host_journal.outcome != 0 || g_host_journal.current_act > 0 || g_host_journal.next_seq > 0)) {
            host_start_fresh_run(pm, 0, state, "SetCurrentAct act 0");
            g_last_completed = completed;
            g_last_play_state = state;
            host_broadcast_welcome(state);
            return;
        }
        if (state == 3) {
            host_ensure_run(pm, act, state);
            const JournalEntry* e = nullptr;
            auto res = g_host_journal.commit_act((uint32_t)act, &e);
            if (res == HostJournal::ActResult::ResetNeeded) {
                host_start_fresh_run(pm, act, state, "SetCurrentAct replay");
                g_last_completed = completed;
                g_last_play_state = state;
                host_broadcast_welcome(state);
            } else if (res == HostJournal::ActResult::Committed && e) {
                g_acts_sent++;
                send_journal_entry(0, *e, true);
                H->log(M, SK_INFO, "adventure: leader act -> %u (seq=%u)", e->act, e->seq);
            }
        }
    } else if (is_run_follower()) {
        if (g_jump_queued_act == act) {
            g_jump_queued_act = -1;
            g_retired_vehicles.clear();
        }
        // Give newly activated act creatures a fresh grace window before guest_extras culling or missing-actor spawns.
        g_pairing.reset_unpaired_timers();
        g_unpaired_hosts.reset();
    }
}

static void call_set_state(void* play, int state)
{
    if (state == 0 || state == 5 || state == 6)
        g_scenario_tearing_down = true;
    o_SetState(play, state);
    if (state == 3 && g_in_restart_playmode == 0)
        g_scenario_tearing_down = false;
}

static uint32_t map_adv_state_sdk(int s) noexcept
{
    switch (s) {
    case 0:
    case 1:
    case 2: return 0u; // intro
    case 3:
    case 4: return 1u; // playing
    case 5: return 2u; // won
    case 6: return 3u; // lost
    default: return 4u; // editing/other
    }
}

static void SK_THISCALL h_SetState(void* play, int state)
{
    if (!game::on_main() || !o_SetState) {
        if (o_SetState)
            o_SetState(play, state);
        return;
    }
    if (in_scenario() &&
        (modsdk_hooks::has_hooks(SC_HOOK_ADV_STATE) || (state == 5 && modsdk_hooks::has_hooks(SC_HOOK_ADV_REWARD)))) {
        void* spm = nullptr;
        int32_t old_st = -1, sact = -1, scomp = -1;
        play_info(spm, old_st, sact, scomp);
        const wire::Key3 mk = current_mission();
        if (modsdk_hooks::has_hooks(SC_HOOK_ADV_STATE)) {
            ScEvAdvState sev{};
            sev.struct_size = static_cast<uint32_t>(sizeof(sev));
            sev.old_state = old_st >= 0 ? map_adv_state_sdk(old_st) : 0u;
            sev.new_state = map_adv_state_sdk(state);
            sev.adventure_key = {mk.v[0], mk.v[1], mk.v[2]};
            sev.is_host = is_host() ? 1u : 0u;
            if (modsdk_hooks::dispatch(SC_HOOK_ADV_STATE, &sev) == SC_HOOK_BLOCK)
                return;
        }
        if (state == 5 && modsdk_hooks::has_hooks(SC_HOOK_ADV_REWARD)) {
            ScEvAdvReward rev{};
            rev.struct_size = static_cast<uint32_t>(sizeof(rev));
            rev.peer_id = static_cast<uint32_t>(my_id());
            rev.captain_points = 100;
            rev.adventure_key = {mk.v[0], mk.v[1], mk.v[2]};
            rev.is_host = is_host() ? 1u : 0u;
            modsdk_hooks::dispatch(SC_HOOK_ADV_REWARD, &rev);
        }
    }
    if (g_adv_applying_outcome || !shared_enabled() || !connected() || !in_scenario()) {
        call_set_state(play, state);
        return;
    }
    void* pm = nullptr;
    int32_t prev_state = -1, act = -1, completed = -1;
    if (!play_info(pm, prev_state, act, completed) || pm != play) {
        call_set_state(play, state);
        return;
    }

    if (is_run_leader()) {
        // BUG-1816 (GD-18): Symmetric downed/rescue fallback for Run Leader when a non-damage death bypassed
        // damage_filter while standing teammates and shared lives remain (never holds Pause-menu Abort 4->6).
        if (play_full_enabled() && prev_state == 3 && state == 6 && g_host_journal.active() &&
            g_host_journal.outcome == 0) {
            if (void* av = game::avatar(); av && game::is_dead(av)) {
                refresh_party_active_members();
                if (g_party_lives.has_standing_teammate(my_id()) &&
                    skg::readable((uint8_t*)av + game::kDeadOff, 1)) {
                    *(uint8_t*)((uint8_t*)av + game::kDeadOff) = 0;
                    game::set_health(av, 1.f);
                    game::stop(av);
                    if (g_guest_respawn.downed)
                        return;
                    net::Vec3 p = game::position(av);
                    net::Quat q = game::orientation(av);
                    float pf[3] = {p.x, p.y, p.z};
                    float rf[4] = {q.x, q.y, q.z, q.w};
                    g_guest_respawn.lives_remaining = g_party_lives.lives_remaining;
                    if (g_guest_respawn.on_lethal_hit(g_now, pf, rf, /*allow_zero_lives=*/true)) {
                        g_party_lives.set_downed(my_id(), true);
                        leader_broadcast_party_lives();
                        if (C.feed) {
                            if (g_party_lives.lives_remaining == 0) {
                                C.feed(g_guest_respawn.allow_teammate_revive
                                           ? i18n::tr("Captain downed (0 shared lives left)! A teammate must revive nearby within 5 s")
                                           : i18n::tr("Captain downed (0 shared lives left, revive on cooldown)!"));
                            } else {
                                C.feed(g_guest_respawn.allow_teammate_revive
                                           ? i18n::tr("Captain downed! A teammate can revive nearby or respawn in 5 s")
                                           : i18n::tr("Captain downed (revive on cooldown)! Respawning in 5 s using a shared life"));
                            }
                        }
                        if (g_party_lives.should_fail_mission())
                            trigger_leader_mission_fail("party wipe", g_party_lives.lives_remaining == 0);
                        return;
                    }
                }
            }
        }
        {
            pause_guard::ScopedGameplayUi ga_esc(state == 4 && pause_guard::no_mp_pause_enabled());
            call_set_state(play, state);
        }
        if (play_full_enabled() && g_host_journal.active() && !pause_guard::no_mp_pause_enabled()) {
            if (state == 4 && prev_state != 4) {
                ext::TimeSync ts{{g_host_journal.mission, g_host_journal.run_id}, ext::TIME_PAUSE, 1};
                broadcast_adv_u8(ext::K_TIME_SYNC, ts, true);
                g_time_syncs++;
                if (C.feed && active_adventure_players() > 1)
                    C.feed(i18n::tr("Adventure paused for all teammates"));
            } else if (prev_state == 4 && state != 4) {
                ext::TimeSync ts{{g_host_journal.mission, g_host_journal.run_id}, ext::TIME_PAUSE, 0};
                broadcast_adv_u8(ext::K_TIME_SYNC, ts, true);
                g_time_syncs++;
                if (C.feed && active_adventure_players() > 1)
                    C.feed(i18n::tr("Adventure resumed for all teammates"));
            }
        }
        if (state == 3 && (prev_state == 5 || prev_state == 6)) {
            // Replay from win/loss screen
            host_start_fresh_run(pm, act >= 0 ? act : 0, state, "SetState replay");
            g_last_completed = completed;
            g_last_play_state = state;
            host_broadcast_welcome(state);
        } else if (state == 3 && prev_state != 3 && g_host_journal.active()) {
            host_broadcast_welcome(state);
        } else if (state == 5 || state == 6) {
            host_ensure_run(pm, act, state);
            if (const JournalEntry* e = g_host_journal.commit_outcome((uint8_t)state)) {
                if (state == 6)
                    capture_host_fail_details(pm);
                else {
                    g_host_outcome_fail_reason = 0;
                    g_host_outcome_fail_goal_slot = -1;
                    g_host_outcome_fail_goal_type = 0;
                }
                g_outcomes_sent++;
                send_journal_entry(0, *e, true);
                H->log(M, SK_INFO, "adventure: leader outcome=%u (seq=%u)", e->outcome_state, e->seq);
            }
        }
        // SGA-16: Drain deferred g_adv_jobs (including native Esc goal credits and Follower gate unlinks)
        // synchronously right after 4 -> 3 while [pm+0x90] == 3, before CheckGoalProgress runs.
        if (prev_state == 4 && state == 3 && !g_adv_jobs.empty())
            drain_adv_jobs_task(nullptr);
        return;
    }

    if (is_run_follower() && can_send_adv()) {
        bool in_run = g_guest_journal.run_id != 0;
        bool has_outcome = g_guest_journal.outcome_applied != 0;
        bool hold = play_full_enabled()
                        ? should_hold_guest_state_ex(prev_state, state, in_run, has_outcome)
                        : should_hold_guest_state(state, in_run, has_outcome);
        if (hold) {
            g_guest_fail_held++;
            // BUG-1653 / BUG-1816 (GD-18): Fallback recovery if a lethal non-damage death bypassed damage_filter:
            // trigger shared downed/respawn state so the follower is never stranded dead.
            if (play_full_enabled()) {
                if (void* av = game::avatar()) {
                    if (game::is_dead(av) && skg::readable((uint8_t*)av + game::kDeadOff, 1)) {
                        *(uint8_t*)((uint8_t*)av + game::kDeadOff) = 0;
                        game::set_health(av, 1.f);
                        game::stop(av);
                        if (!g_guest_respawn.downed) {
                            net::Vec3 p = game::position(av);
                            net::Quat q = game::orientation(av);
                            float pf[3] = {p.x, p.y, p.z};
                            float rf[4] = {q.x, q.y, q.z, q.w};
                            g_guest_respawn.lives_remaining = g_party_lives.lives_remaining;
                            if (g_guest_respawn.on_lethal_hit(g_now, pf, rf, /*allow_zero_lives=*/true)) {
                                g_party_lives.set_downed(my_id(), true);
                                follower_send_party_life(ext::LIFE_DOWNED);
                            }
                        }
                    }
                }
            }
            static uint32_t s_held_run = 0;
            static double s_held_log_t = -10.0;
            if (s_held_run != g_guest_journal.run_id || (g_now - s_held_log_t) >= 5.0) {
                s_held_run = g_guest_journal.run_id;
                s_held_log_t = g_now;
                H->log(M, SK_INFO, "adventure: held local guest SetState(6) while run %08X is active", g_guest_journal.run_id);
            }
            return;
        }
    }

    {
        pause_guard::ScopedGameplayUi ga_esc(state == 4 && pause_guard::no_mp_pause_enabled());
        call_set_state(play, state);
    }
    if (prev_state == 4 && state == 3 && !g_adv_jobs.empty())
        drain_adv_jobs_task(nullptr);
}

// ---------------- E-A Non-Creature Scenario Object Damage & Death Mirroring ----------------
// Covers buildings, turrets, destructible crates/barrels/mines/grenades (0x018C88E4/0x03A2511E), and vehicles (0x018C6DE8).
static void* scenario_object_combatant(void* obj, uint32_t noun, uint8_t& out_kind)
{
    if (!obj || noun == kCreatureNoun)
        return nullptr;
    if (noun == kBuildingNoun || game::cast(obj, kBuildingType)) {
        void* b = game::cast(obj, kBuildingType);
        if (b && skg::readable((uint8_t*)b + kBuildingCombatOff, 0x40)) {
            out_kind = 0;
            return (uint8_t*)b + kBuildingCombatOff;
        }
        return nullptr;
    }
    if (play_full_enabled() && (noun == kPropNounA || noun == kPropNounB || noun == kVehicleNoun)) {
        void* comb = game::cast(obj, kCombatantType);
        if (comb && skg::readable(comb, 0x40)) {
            out_kind = (noun == kVehicleNoun) ? 2u : 1u;
            return comb;
        }
    }
    return nullptr;
}

// BUG-1789 (GAW-01): Mark a mirrored kill/destruction in g_buildings & g_local_bldg_deaths before
// applying lethal damage or destroying the object so poll_building_deaths never echoes K_DEATH_DELTA(+1).
static void mark_mirrored_object_dead(void* obj, uint32_t obj_id)
{
    if (obj) {
        uint32_t ser = game::object_serial(obj);
        if (ser) {
            auto it = g_buildings.find(ser);
            if (it != g_buildings.end()) {
                it->second.dead_counted = true;
                it->second.hp = 0.f;
                if (obj_id == 0)
                    obj_id = it->second.obj_id;
            }
            if (auto vit = g_vehicle_local_to_host.find(ser); vit != g_vehicle_local_to_host.end())
                g_retired_vehicles.retire(vit->second);
        }
    }
    if (obj_id != 0) {
        uint8_t& d = g_local_bldg_deaths[obj_id];
        if (d < wire::adventure::kMaxDeaths)
            d++;
    }
}

static bool kill_building_by_id(uint32_t obj_id, uint8_t want_deaths)
{
    uint8_t& done = g_mirrored_bldg_deaths[obj_id];
    if (is_run_follower())
        done = std::max(done, g_guest_journal.death_floor(obj_id, g_local_bldg_deaths[obj_id]));
    while (done < want_deaths) {
        struct Pick {
            uint32_t obj_id;
            void* obj;
            void* comb;
            float hp;
        } pick{obj_id, nullptr, nullptr, 0.f};
        game::for_each_object(
            [](void* obj, uint32_t noun, void* u) {
                auto* p = static_cast<Pick*>(u);
                uint8_t pk = 0;
                void* comb = scenario_object_combatant(obj, noun, pk);
                if (!comb)
                    return true;
                uint32_t mh = 0;
                int32_t cls = -1;
                if (!read_scenario_identity(obj, mh, cls) || mh != p->obj_id)
                    return true;
                float hp = skg::field<float>(comb, 0x38);
                if (hp > 0.f) {
                    p->obj = obj;
                    p->comb = comb;
                    p->hp = hp;
                    return false;
                }
                return true;
            },
            &pick);
        if (!pick.comb)
            break;
        mark_mirrored_object_dead(pick.obj, obj_id);
        callguard::Hold mirroring(g_in_prop_mirror);
        skg::Vector3 zero{0.f, 0.f, 0.f};
        skg::vcall<void>(pick.comb, 0x18 / 4, pick.hp + 100000.f, 0xFFFFFFFFu, 0, &zero, (void*)nullptr);
        done++;
        g_deaths_mirrored++;
    }
    return done >= want_deaths;
}

static void report_local_object_death(uint32_t obj_id)
{
    uint8_t& d = g_local_bldg_deaths[obj_id];
    if (d < wire::adventure::kMaxDeaths)
        d++;
    if (is_run_leader() && g_host_journal.active()) {
        const JournalEntry* e = play_full_enabled() ? g_host_journal.commit_death_delta(obj_id, 1)
                                                    : g_host_journal.commit_death(obj_id, d);
        if (e)
            send_journal_entry(0, *e, true);
    } else if (is_run_follower() && g_guest_journal.run_id != 0 && can_send_adv()) {
        if (play_full_enabled() && leader_supports_play_full()) {
            ext::DeathDelta msg{{g_guest_journal.mission, g_guest_journal.run_id}, obj_id, 1};
            send_to_peer_u8(run_leader_peer(), ext::K_DEATH_DELTA, msg, true);
        } else {
            wire::adventure::Death msg{{g_guest_journal.mission, g_guest_journal.run_id}, 0, obj_id, d};
            send_to_peer(run_leader_peer(), wire::adventure::K_DEATH, msg, true);
        }
    }
}

static void poll_building_deaths(double now, int32_t state)
{
    if (!shared_enabled() || !is_live_play(state) || now - g_last_bldg_poll < kBuildingPollPeriod)
        return;
    g_last_bldg_poll = now;

    std::unordered_set<uint32_t> seen;
    struct Collect {
        std::unordered_set<uint32_t>* seen;
    } col{&seen};

    game::for_each_object(
        [](void* obj, uint32_t noun, void* u) {
            auto* c = static_cast<Collect*>(u);
            uint8_t pk = 0;
            void* comb = scenario_object_combatant(obj, noun, pk);
            if (!comb)
                return true;
            uint32_t mh = 0;
            int32_t cls = -1;
            if (!read_scenario_identity(obj, mh, cls))
                return true;
            uint32_t ser = game::object_serial(obj);
            if (!ser)
                return true;
            c->seen->insert(ser);
            float max_hp = skg::field<float>(comb, 0x2C);
            float hp = skg::field<float>(comb, 0x38);
            auto& w = g_buildings[ser];
            if (!w.ref) {
                w.ref = game::live_ref(obj);
                w.obj_id = mh;
                w.class_id = cls;
                w.prop_kind = pk;
                w.hp = hp;
                w.max_hp = max_hp;
                w.hurt = (max_hp > 0.f && hp < max_hp);
                w.dead_counted = (hp <= 0.f);
            } else {
                if (hp < w.hp)
                    w.hurt = true;
                // BUG-1653: Sync partial non-lethal damage on buildings, turrets, props, and vehicles.
                if (play_full_enabled() && !g_in_prop_mirror && hp > 0.f && w.hp > hp && (w.hp - hp) >= 0.5f) {
                    wire::adventure::RunHeader hdr;
                    if (active_run_hdr(hdr)) {
                        net::Vec3 p = safe_object_pos(obj);
                        ext::PropEvent ev;
                        ev.hdr = hdr;
                        ev.subtype = ext::PROP_DAMAGE;
                        ev.obj_id = w.obj_id;
                        ev.class_id = w.class_id;
                        ev.pos[0] = p.x; ev.pos[1] = p.y; ev.pos[2] = p.z;
                        ev.hp = std::min(w.hp - hp, wire::adventure::kMaxHealth);
                        ev.max_hp = std::min(std::max(0.f, w.max_hp), wire::adventure::kMaxHealth);
                        ev.actor_id = my_id();
                        send_run_prop_event(ev);
                    }
                }
                if (!w.dead_counted && w.hp > 0.f && hp <= 0.f) {
                    w.dead_counted = true;
                    report_local_object_death(w.obj_id);
                }
                w.hp = hp;
                w.max_hp = max_hp;
            }
            return true;
        },
        &col);

    for (auto it = g_buildings.begin(); it != g_buildings.end();) {
        if (!seen.count(it->first)) {
            if (!it->second.dead_counted && it->second.hurt)
                report_local_object_death(it->second.obj_id);
            it = g_buildings.erase(it);
        } else {
            ++it;
        }
    }
}

// ---------------- Native Appliers for Props, Abilities, Time, & Vehicles (BUG-1653 / BUG-1670) ----------------
static void* find_scenario_object_near(uint32_t obj_id, int32_t class_id, const float pos[3], uint32_t want_noun = 0,
                                       const std::unordered_map<uint32_t, uint32_t>* exclude_serials = nullptr)
{
    struct Q {
        uint32_t obj_id;
        int32_t class_id;
        float pos[3];
        uint32_t want_noun;
        bool has_pos;
        const std::unordered_map<uint32_t, uint32_t>* exclude_serials;
        float best_d2;
        void* best;
    } q{obj_id, class_id, {pos[0], pos[1], pos[2]}, want_noun,
        (pos[0] != 0.f || pos[1] != 0.f || pos[2] != 0.f), exclude_serials, 1e30f, nullptr};
    game::for_each_live_object(
        [](void* obj, uint32_t noun, void* u) {
            auto* q = static_cast<Q*>(u);
            if (q->want_noun != 0 && noun != q->want_noun)
                return true;
            if (noun == kCreatureNoun)
                return true;
            if (q->exclude_serials) {
                uint32_t ser = game::object_serial(obj);
                if (ser && q->exclude_serials->count(ser))
                    return true;
            }
            uint32_t mh = 0;
            int32_t cls = -1;
            if (!read_scenario_identity(obj, mh, cls))
                return true;
            if (q->obj_id != 0 && mh != q->obj_id)
                return true;
            if (q->class_id >= 0 && cls != q->class_id)
                return true;
            float d2 = 0.f;
            if (q->has_pos) {
                net::Vec3 p;
                if (game::object_position(obj, p)) {
                    float dx = p.x - q->pos[0], dy = p.y - q->pos[1], dz = p.z - q->pos[2];
                    d2 = dx * dx + dy * dy + dz * dz;
                }
            }
            if (!q->best || d2 < q->best_d2) {
                q->best = obj;
                q->best_d2 = d2;
            }
            return true;
        },
        &q);
    return q.best;
}

static void* find_creature_for_fx(uint32_t host_key, int32_t class_id)
{
    if (!host_key)
        return nullptr;
    if (is_run_follower()) {
        auto dit = g_driven.find(host_key);
        if (dit != g_driven.end()) {
            if (void* c = game::live(dit->second.ref))
                return c;
        }
    }
    void* av = game::avatar();
    void* av_herd = game::avatar_herd();
    struct Q {
        uint32_t key;
        int32_t cls;
        bool leader;
        void* av;
        void* av_herd;
        void* found;
    } q{host_key, class_id, is_run_leader(), av, av_herd, nullptr};
    game::for_each_object(
        [](void* obj, uint32_t noun, void* u) {
            auto* q = static_cast<Q*>(u);
            if (noun != kCreatureNoun)
                return true;
            uint32_t mh = 0;
            int32_t cls = -1;
            if (!is_scenario_creature(obj, q->av, q->av_herd, mh, cls))
                return true;
            if (q->cls >= 0 && cls != q->cls)
                return true;
            uint32_t ser = game::object_serial(obj);
            if ((q->leader && ser == q->key) || mh == q->key) {
                q->found = obj;
                return false;
            }
            return true;
        },
        &q);
    return q.found;
}

// P0-22 fallback: clears goal+0x01 (flag1) on matching Kind 6 & Kind 8 goals when cScenarioPlayMode::Unlink
// cannot be called directly because gate_obj or key_obj is already missing.
static void clear_gate_key_goal_flags(void* pm, int32_t gate_cls, int32_t key_cls)
{
    if (!pm || key_cls < 0 || !skg::readable(pm, 0x94))
        return;
    if (skg::field<int32_t>(pm, 0x90) != 3)
        return;
    uint8_t* beg = skg::field<uint8_t*>(pm, 0x64);
    uint8_t* end = skg::field<uint8_t*>(pm, 0x68);
    if (!beg || !end || end < beg)
        return;
    size_t n = std::min<size_t>((size_t)(end - beg) / kGoalStride, 64u);
    for (size_t i = 0; i < n; i++) {
        uint8_t* g = beg + i * kGoalStride;
        if (!skg::readable(g, 0x34))
            break;
        uint32_t kind = skg::field<uint32_t>(g, 0x24);
        int32_t param_a = skg::field<int32_t>(g, 0x28);
        int32_t param_b = skg::field<int32_t>(g, 0x2C);
        if (should_unlink_goal_on_gate_open(kind, param_a, param_b, gate_cls, key_cls))
            skg::field<uint8_t>(g, 0x01) = 0u;
    }
}

static void apply_prop_event_native(void* pm, const ext::PropEvent& ev)
{
    if (!wire::finite3(ev.pos))
        return;
    callguard::Hold mirroring(g_in_prop_mirror);
    g_props_rx++;
    switch (ev.subtype) {
    case ext::PROP_DAMAGE: {
        void* obj = find_scenario_object_near(ev.obj_id, ev.class_id, ev.pos);
        if (!obj)
            return;
        uint8_t pk = 0;
        void* comb = scenario_object_combatant(obj, game::noun_id(obj), pk);
        if (!comb)
            return;
        float hp = skg::field<float>(comb, 0x38);
        if (hp <= 0.f || ev.hp <= 0.f || !std::isfinite(ev.hp))
            return;
        float dmg = std::min(ev.hp, std::max(0.f, hp - 0.1f));
        if (dmg <= 0.f)
            return;
        skg::Vector3 zero{0.f, 0.f, 0.f};
        skg::vcall<void>(comb, 0x18 / 4, dmg, 0xFFFFFFFFu, 0, &zero, (void*)nullptr);
        uint32_t ser = game::object_serial(obj);
        if (ser) {
            auto it = g_buildings.find(ser);
            if (it != g_buildings.end())
                it->second.hp = skg::field<float>(comb, 0x38);
        }
        break;
    }
    case ext::PROP_EXPLODE: {
        void* obj = find_scenario_object_near(ev.obj_id, ev.class_id, ev.pos);
        if (!obj)
            return;
        mark_mirrored_object_dead(obj, ev.obj_id);
        void* pw = game::cast(obj, kScenarioPowerupIface);
        if (pw && o_PowerupExplode) {
            o_PowerupExplode(pw, nullptr);
            sync_building_watches_after_blast(true);
        } else {
            uint8_t pk = 0;
            void* comb = scenario_object_combatant(obj, game::noun_id(obj), pk);
            if (comb) {
                float hp = skg::field<float>(comb, 0x38);
                skg::Vector3 zero{0.f, 0.f, 0.f};
                skg::vcall<void>(comb, 0x18 / 4, hp + 100000.f, 0xFFFFFFFFu, 0, &zero, (void*)nullptr);
            } else {
                game::destroy_instance(obj);
            }
        }
        break;
    }
    case ext::PROP_POWERUP: {
        // BUG-1816 (GD-63): Never destroy MedKit (1) or EnergyKit (2) remotely so every captain gets their own pickup.
        if (!should_sync_powerup_destroy(ev.extra))
            break;
        void* obj = find_scenario_object_near(ev.obj_id, ev.class_id, ev.pos);
        if (obj) {
            mark_mirrored_object_dead(obj, ev.obj_id);
            game::destroy_instance(obj);
        }
        break;
    }
    case ext::PROP_GATE_OPEN: {
        void* gate_obj = find_scenario_object_near(ev.obj_id, ev.class_id, ev.pos);
        void* pup = (ev.actor_id != my_id() && C.puppet_of) ? C.puppet_of(ev.actor_id) : nullptr;
        if (pup && !game::creature_listed(pup))
            pup = nullptr;

        void* key_obj = (ev.extra != 0) ? find_scenario_object_near(ev.extra, -1, ev.pos) : nullptr;
        if (!key_obj && pup) {
            void* held_sp = creature_held_item(pup);
            void* held_gd = (held_sp && skg::readable(held_sp, 0x80))
                                ? skg::vcall<void*>(held_sp, 0xB8 / 4, kGameDataType)
                                : nullptr;
            if (held_gd) {
                uint32_t kmh = 0;
                int32_t kcls = -1;
                if (ev.extra == 0 || (read_scenario_identity(held_gd, kmh, kcls) && kmh == ev.extra))
                    key_obj = held_gd;
            }
        }

        int32_t gate_cls =
            (gate_obj && skg::readable(gate_obj, 0x20)) ? skg::field<int32_t>(gate_obj, kScenarioClassOff) : ev.class_id;
        int32_t key_cls =
            (key_obj && skg::readable(key_obj, 0x20)) ? skg::field<int32_t>(key_obj, kScenarioClassOff) : -1;
        void* key_sp = key_obj ? game::cast(key_obj, kSpatialType) : nullptr;

        // P0-22 + #278 #28: Unlink matching Kind 6 (Bring Key to Gate) and Kind 8 (Pick Up Key) goals under
        // g_suppress_goal_credit + g_adv_applying BEFORE dropping/destroying key_obj so goal+0x01 is cleared without
        // double-crediting Kind 6 outside the authoritative run journal.
        callguard::Hold suppress_credit(g_suppress_goal_credit);
        if (pm) {
            callguard::Hold applying(g_adv_applying);
            if (gate_obj && key_obj && a_ScenarioPlayUnlink && skg::readable(gate_obj, 0x20) &&
                skg::readable(key_obj, 0x20)) {
                skg::thiscall<void>(a_ScenarioPlayUnlink, pm, gate_obj, key_obj, pup);
            } else {
                clear_gate_key_goal_flags(pm, gate_cls, key_cls);
            }
        }

        if (gate_obj) {
            void* pw = game::cast(gate_obj, kScenarioPowerupIface);
            if (pw && a_OpenGate)
                skg::cdecl_call<void>(a_OpenGate, pw);
            else
                game::destroy_instance(gate_obj);
        }

        if (key_sp && a_DropItem) {
            bool dropped = false;
            if (pup)
                dropped = skg::thiscall<bool>(a_DropItem, pup, key_sp, 1u, 0u);
            if (!dropped && C.sess && C.puppet_of) {
                uint8_t me = my_id();
                for (uint8_t pid = 0; pid < 8u; pid++) {
                    if (pid == me || pid == ev.actor_id)
                        continue;
                    void* other_pup = C.puppet_of(pid);
                    if (other_pup && game::creature_listed(other_pup) &&
                        skg::thiscall<bool>(a_DropItem, other_pup, key_sp, 1u, 0u)) {
                        dropped = true;
                        break;
                    }
                }
            }
            if (!dropped) {
                if (void* av = game::avatar(); av && game::creature_listed(av)) {
                    callguard::Hold applying(g_adv_applying);
                    skg::thiscall<bool>(a_DropItem, av, key_sp, 1u, 0u);
                }
            }
        }

        if (key_obj)
            game::destroy_instance(key_obj);
        break;
    }
    case ext::PROP_COLLECT_DESTROY: {
        void* obj = find_scenario_object_near(ev.obj_id, ev.class_id, ev.pos);
        if (obj) {
            if (o_DestroyCollectedItem)
                o_DestroyCollectedItem(obj, game::cast(obj, kSpatialType));
            else
                game::destroy_instance(obj);
        }
        break;
    }
    case ext::PROP_ITEM_PICKUP: {
        if (!a_HoldObject)
            return;
        if (ev.extra != 0) {
            // Goal Kind 9 (Give/Deliver): transfer the delivered item directly to the receiving scenario NPC
            // and detach it from any partner puppet so no ground duplicate remains to double-credit.
            void* npc = find_creature_for_fx(ev.extra, -1);
            if (!npc || game::is_dead(npc))
                return;
            void* item = find_scenario_object_near(ev.obj_id, ev.class_id, ev.pos);
            void* sp = item ? game::cast(item, kSpatialType) : nullptr;
            if (!sp && ev.actor_id != my_id() && C.puppet_of) {
                void* pup = C.puppet_of(ev.actor_id);
                void* held_sp = (pup && game::creature_listed(pup)) ? creature_held_item(pup) : nullptr;
                if (held_sp && skg::readable(held_sp, 0x80)) {
                    void* held_gd = skg::vcall<void*>(held_sp, 0xB8 / 4, kGameDataType);
                    uint32_t hmh = 0;
                    int32_t hcls = -1;
                    if (held_gd && read_scenario_identity(held_gd, hmh, hcls) && hmh == ev.obj_id)
                        sp = held_sp;
                }
            }
            if (!sp)
                return;
            if (creature_held_item(npc) == sp)
                return;
            callguard::Hold suppress_credit(g_suppress_goal_credit);
            if (a_DropItem && C.sess && C.puppet_of) {
                uint8_t me = my_id();
                for (const auto& pl : C.sess->players()) {
                    if (pl.id == me)
                        continue;
                    void* pup = C.puppet_of(pl.id);
                    if (pup && game::creature_listed(pup) && creature_held_item(pup) == sp)
                        skg::thiscall<bool>(a_DropItem, pup, sp, 0u, 0u);
                }
            }
            skg::thiscall<bool>(a_HoldObject, npc, sp, 0u, true);
            break;
        }
        if (ev.actor_id == my_id() || !C.puppet_of)
            return;
        void* pup = C.puppet_of(ev.actor_id);
        if (!pup || !game::creature_listed(pup))
            return;
        void* item = find_scenario_object_near(ev.obj_id, ev.class_id, ev.pos);
        void* sp = item ? game::cast(item, kSpatialType) : nullptr;
        if (sp)
            skg::thiscall<bool>(a_HoldObject, pup, sp, 0u, true);
        break;
    }
    case ext::PROP_ITEM_DROP: {
        if (ev.actor_id == my_id() || !C.puppet_of)
            return;
        void* pup = C.puppet_of(ev.actor_id);
        // creature_held_item returns cSpatialObject* (0x01186577); convert via vt+0xB8 Cast(cGameData) before set_object_position (BUG-1696).
        void* held_sp = (pup && game::creature_listed(pup)) ? creature_held_item(pup) : nullptr;
        void* held_gd = (held_sp && skg::readable(held_sp, 0x80))
                            ? skg::vcall<void*>(held_sp, 0xB8 / 4, kGameDataType)
                            : nullptr;
        game::LiveRef held_ref = held_gd ? game::live_ref(held_gd) : game::LiveRef{};
        if (held_sp && a_DropItem)
            skg::thiscall<bool>(a_DropItem, pup, held_sp, 0u, 0u);
        void* item = held_ref ? game::live(held_ref) : nullptr;
        if (!item)
            item = find_scenario_object_near(ev.obj_id, ev.class_id, ev.pos);
        if (item) {
            // Do not yank an item back onto the ground if a scenario NPC already picked it up (Give/Deliver).
            void* item_sp = game::cast(item, kSpatialType);
            bool npc_holding = false;
            if (item_sp) {
                struct HoldCheck {
                    void* sp;
                    void* av;
                    bool found;
                } hc{item_sp, game::avatar(), false};
                game::for_each_object(
                    [](void* obj, uint32_t noun, void* u) {
                        auto* h = static_cast<HoldCheck*>(u);
                        if (noun != kCreatureNoun || obj == h->av || game::is_puppet(obj) || game::is_dead(obj))
                            return true;
                        if (creature_held_item(obj) == h->sp) {
                            h->found = true;
                            return false;
                        }
                        return true;
                    },
                    &hc);
                npc_holding = hc.found;
            }
            if (!npc_holding && std::isfinite(ev.pos[0]) && std::isfinite(ev.pos[1]) && std::isfinite(ev.pos[2]))
                game::set_object_position(item, {ev.pos[0], ev.pos[1], ev.pos[2]});
        }
        break;
    }
    case ext::PROP_PAD_FX: {
        if (ev.actor_id == my_id() || !C.puppet_of)
            return;
        void* pup = C.puppet_of(ev.actor_id);
        void* pad = find_scenario_object_near(ev.obj_id, ev.class_id, ev.pos);
        if (pup && pad && game::creature_listed(pup) && !game::is_dead(pup)) {
            void* pw_a = game::cast(pad, kPowerupTypeA);
            uint32_t pkind = (pw_a && skg::readable(pw_a, 0x50)) ? skg::field<uint32_t>(pw_a, 0x38) : 0u;
            if (pkind == 7u && o_ReactToPowerup) {
                uint32_t contact_buf[16] = {};
                o_ReactToPowerup(pad, pup, contact_buf);
            } else if (pkind == 8u && a_FindTeleporterDest && a_TeleportCreature && a_GameDataScenarioObj) {
                // P1-43: Never call o_ReactToPowerup for Teleporters (pkind 8) on partner puppets; ActivateTeleporter
                // (EP1 0x00F23280) unconditionally teleports the local player's entire GetPosseMembers() list.
                // Invoke FindTeleporterDest (0x00F211E0) + TeleportCreature (0x00F231D0, flag=0) on `pup` directly.
                void* pwu = (uint8_t*)pw_a + 0x34;
                void* sc = skg::thiscall<void*>(a_GameDataScenarioObj, pad);
                if (sc && skg::readable(sc, 0x4C) && skg::readable(pwu, 0x1C) && skg::readable(pup, 0x600)) {
                    float dest_pos[3] = {};
                    float dest_orient[4] = {0.f, 0.f, 0.f, 1.f};
                    if (skg::cdecl_call<bool>(a_FindTeleporterDest, pwu, dest_pos, dest_orient))
                        skg::cdecl_call<void>(a_TeleportCreature, pwu, pup, dest_pos, dest_orient, (uint32_t)0);
                }
            }
        }
        break;
    }
    default:
        break;
    }
}

static void apply_ability_fx_native(void* pm, const ext::AbilityFx& fx, uint8_t from_peer = 0xFF)
{
    if (!std::isfinite(fx.duration) || !std::isfinite(fx.magnitude) || !wire::finite3(fx.dir))
        return;
    callguard::Hold mirroring(g_in_ability_mirror);
    g_abilities_rx++;
    switch (fx.op) {
    case ext::AB_ALLY_HEAL: {
        if (fx.magnitude <= 0.f)
            return;
        // BUG-1816 (GD-63): Enforce 35 m radius around caster (fx.dir carries caster pos; fallback to puppet pos for legacy peers).
        float cpos[3] = {fx.dir[0], fx.dir[1], fx.dir[2]};
        bool have_cpos = (cpos[0] * cpos[0] + cpos[1] * cpos[1] + cpos[2] * cpos[2]) > 1e-4f;
        if (!have_cpos && from_peer != 0xFF && C.puppet_of) {
            void* pup = C.puppet_of(from_peer);
            if (pup && game::creature_listed(pup)) {
                net::Vec3 pp = game::position(pup);
                cpos[0] = pp.x; cpos[1] = pp.y; cpos[2] = pp.z;
                have_cpos = true;
            }
        }
        if (void* av = game::avatar()) {
            if (!game::is_dead(av) && !g_guest_respawn.downed) {
                net::Vec3 avp = game::position(av);
                float tp[3] = {avp.x, avp.y, avp.z};
                if (!have_cpos || within_ally_heal_range(cpos, tp, kAllyHealMaxRange)) {
                    float cur = game::health(av);
                    float max_hp = game::max_health(av);
                    if (max_hp > 0.f && cur < max_hp)
                        game::set_health(av, std::min(max_hp, cur + fx.magnitude));
                }
            }
        }
        if (is_run_leader()) {
            struct HealCtx {
                float amt;
                bool have_cpos;
                float cpos[3];
            } hctx{fx.magnitude, have_cpos, {cpos[0], cpos[1], cpos[2]}};
            game::for_each_object(
                [](void* obj, uint32_t noun, void* u) {
                    if (noun != kCreatureNoun || game::is_dead(obj) || !game::pack_member(obj))
                        return true;
                    const auto* h = static_cast<const HealCtx*>(u);
                    if (h->have_cpos) {
                        net::Vec3 op = game::position(obj);
                        float tp[3] = {op.x, op.y, op.z};
                        if (!within_ally_heal_range(h->cpos, tp, kAllyHealMaxRange))
                            return true;
                    }
                    float cur = game::health(obj);
                    float max_hp = game::max_health(obj);
                    if (max_hp > 0.f && cur < max_hp)
                        game::set_health(obj, std::min(max_hp, cur + h->amt));
                    return true;
                },
                &hctx);
        }
        break;
    }
    case ext::AB_STUN: {
        void* target = find_creature_for_fx(fx.target_host_key, fx.class_id);
        if (target && !game::is_dead(target) && a_CreatureStun && fx.duration > 0.f)
            skg::thiscall<void>(a_CreatureStun, target, fx.duration);
        break;
    }
    case ext::AB_KNOCKBACK: {
        void* target = find_creature_for_fx(fx.target_host_key, fx.class_id);
        if (target && !game::is_dead(target) && a_ApplyImpulse && fx.magnitude > 0.f) {
            float imp[3] = {fx.dir[0] * fx.magnitude, fx.dir[1] * fx.magnitude, fx.dir[2] * fx.magnitude};
            if (std::isfinite(imp[0]) && std::isfinite(imp[1]) && std::isfinite(imp[2])) {
                if (void* loco = game::cast(target, kLocomotiveType))
                    skg::thiscall<void>(a_ApplyImpulse, loco, imp, false);
            }
        }
        break;
    }
    case ext::AB_CHARM: {
        void* target = find_creature_for_fx(fx.target_host_key, fx.class_id);
        if (!target || game::is_dead(target))
            return;
        // Never overwrite an already-permanent pack ally (+0xE68 == 0) with a Mind Meld flag or
        // expiry will later underflow cPosseSimulator::mnUncountedMembers.
        bool already_mind_melded = skg::readable(target, 0xE69) && skg::field<uint8_t>(target, 0xE68) != 0;
        if (game::pack_member(target) && !already_mind_melded)
            return;
        callguard::Hold suppress_credit(g_suppress_goal_credit);
        callguard::Hold applying(g_adv_applying);
        // Set mbMindMelded (+0xE68 = 1) and 15000 ms timer (+0xE6C = 0x3A98) BEFORE o_PosseAddMember on
        // BOTH Leader and Followers (matching ApplyAttackEffect case 0x49, EP1 0x00C206F4..0x00C20702).
        // Do NOT fall back to a_OnAlly when AddMember fails (Mind Meld is not a permanent Kind 5 Ally).
        if (skg::readable(target, 0xE70)) {
            skg::field<uint8_t>(target, 0xE68) = 1u;
            skg::field<uint32_t>(target, 0xE6C) = mind_meld_duration_ms(fx.duration);
        }
        game::set_impressed(target, true);
        if (void* av = game::avatar()) {
            uint32_t pol = game::political_id(av);
            if (pol && pol != 0xFFFFFFFFu)
                game::set_political_id(target, pol);
        }
        if (a_PosseGet && o_PosseAddMember) {
            if (void* posse = skg::cdecl_call<void*>(a_PosseGet))
                o_PosseAddMember(posse, target);
        }
        break;
    }
    case ext::AB_FEAR: {
        void* target = find_creature_for_fx(fx.target_host_key, fx.class_id);
        if (target && !game::is_dead(target) && a_CreatureStun)
            skg::thiscall<void>(a_CreatureStun, target, std::clamp(fx.duration, 1.f, 4.f));
        break;
    }
    case ext::AB_POISON_DOT: {
        if (!is_run_leader() || !g_host_journal.active())
            return;
        void* target = find_creature_for_fx(fx.target_host_key, fx.class_id);
        if (!target || game::is_dead(target) || fx.magnitude <= 0.f || fx.duration <= 0.f)
            return;
        uint32_t ser = game::object_serial(target);
        if (!ser)
            return;
        g_poison_dots.apply_or_refresh(g_host_journal.run_id, ser, fx.magnitude, fx.duration, g_now);
        g_poison_dot_refs[ser] = game::live_ref(target, kCreatureNoun);
        break;
    }
    case ext::AB_SOCIAL_SUCCESS: {
        void* target = find_creature_for_fx(fx.target_host_key, fx.class_id);
        if (!target || game::is_dead(target))
            return;
        callguard::Hold suppress_credit(g_suppress_goal_credit);
        callguard::Hold applying(g_adv_applying);
        game::set_impressed(target, true);
        if (a_SpeciesRelMgrGet && a_SpeciesRelApplyEvent &&
            skg::readable(target, game::kSpeciesKeyOff + sizeof(game::Key)) && game::species_profile(target) &&
            game::herd_of(target) != nullptr) {
            game::Key sk = game::species_key(target);
            if (sk.instance != 0) {
                if (void* mgr = skg::cdecl_call<void*>(a_SpeciesRelMgrGet))
                    skg::thiscall<void>(a_SpeciesRelApplyEvent, mgr, 3u, &sk, target);
            }
        }
        if (pm && a_OnBefriend)
            skg::thiscall<void>(a_OnBefriend, pm, target);
        break;
    }
    case ext::AB_POSSE_RECRUIT: {
        void* target = find_creature_for_fx(fx.target_host_key, fx.class_id);
        if (!target || game::is_dead(target))
            return;
        callguard::Hold suppress_credit(g_suppress_goal_credit);
        callguard::Hold applying(g_adv_applying);
        bool added = false;
        if (a_PosseGet && o_PosseAddMember) {
            if (void* posse = skg::cdecl_call<void*>(a_PosseGet))
                added = o_PosseAddMember(posse, target);
        }
        if (!added && pm && a_OnAlly)
            skg::thiscall<void>(a_OnAlly, pm, target);
        break;
    }
    case ext::AB_POSSE_DISMISS: {
        void* target = find_creature_for_fx(fx.target_host_key, fx.class_id);
        if (target) {
            callguard::Hold applying(g_adv_applying);
            // BUG-1789 (GAW-05): Remove target from local cPosseSimulator (posse list, pack flag, UI card)
            // before/alongside OnLoseAlly so the dismissed ally does not leak in the local posse.
            uint32_t before = g_lose_ally_calls;
            if (a_PosseGet && a_PosseRemove && game::pack_member(target)) {
                if (void* posse = skg::cdecl_call<void*>(a_PosseGet))
                    skg::thiscall<void>(a_PosseRemove, posse, target, 1u, 0u);
            }
            if (g_lose_ally_calls == before && pm && o_OnLoseAlly)
                o_OnLoseAlly(pm, target);
        }
        break;
    }
    case kAbTalkBubble: {
        if (!g_hud_dialog_sync_fix || !o_ShowTalkBubble || !scenario_active_play())
            break;
        if (!a_BubbleMgrPtr || !skg::readable((void*)a_BubbleMgrPtr, 4) || *(void**)a_BubbleMgrPtr == nullptr)
            break;
        if (!a_CanShowTalkBubble)
            break;
        void* target = find_creature_for_fx(fx.target_host_key, fx.class_id);
        if (!target && fx.ability_type != 0 && fx.ability_type != fx.target_host_key)
            target = find_creature_for_fx(fx.ability_type, fx.class_id);
        if (!target && is_run_follower() && fx.target_host_key != 0) {
            if (auto vit = g_paired_vehicles.find(fx.target_host_key); vit != g_paired_vehicles.end())
                target = game::live(vit->second);
        }
        // P1-47: Fall back to non-creature scenario objects (buildings, vehicles, gates, props) near fx.dir.
        if (!target) {
            uint32_t obj_mh = fx.ability_type ? fx.ability_type : fx.target_host_key;
            target = find_scenario_object_near(obj_mh, fx.class_id, fx.dir);
            if (!target && fx.target_host_key != 0 && fx.target_host_key != obj_mh)
                target = find_scenario_object_near(fx.target_host_key, fx.class_id, fx.dir);
        }
        if (target) {
            const bool is_cre = game::listed(target, kCreatureNoun);
            const bool is_any = is_cre || game::listed(target);
            const bool cre_dead = is_cre ? game::is_dead(target) : false;
            const bool obj_dest = is_any ? game::is_destroyed(target) : true;
            uint32_t tmh = 0;
            int32_t tcls = -1;
            const bool has_id = is_any && read_scenario_identity(target, tmh, tcls);
            if (talk_bubble_target_allowed(is_any, is_cre, cre_dead, obj_dest, has_id) &&
                skg::cdecl_call<bool>(a_CanShowTalkBubble, target)) {
                callguard::Hold talk_guard(g_applying_talk);
                o_ShowTalkBubble(target);
                g_talk_bubbles_rx++;
            }
        }
        break;
    }
    default:
        break;
    }
}

static void tick_poison_dots(double now, int32_t state)
{
    if (!is_run_leader() || !is_live_play(state) || !g_host_journal.active()) {
        if (!is_live_play(state)) {
            g_poison_dots.clear();
            g_poison_dot_refs.clear();
        }
        return;
    }
    // SGA-05: Freeze DoT timer accumulation while Esc menu (state == 4) is open under core.no_mp_pause
    // so poison ticks neither kill targets while state==3 goal credit gates reject credits nor burst on resume.
    if (should_hold_adv_jobs_queue(state, pause_guard::no_mp_pause_enabled())) {
        g_poison_dots.pause(now);
        return;
    }
    if (g_poison_dots.empty()) {
        g_poison_dots.resume(now);
        return;
    }
    auto due = g_poison_dots.step(g_host_journal.run_id, now);
    for (const auto& t : due) {
        auto rit = g_poison_dot_refs.find(t.target_serial);
        void* c = (rit != g_poison_dot_refs.end()) ? game::live(rit->second) : nullptr;
        if (!c || game::is_dead(c)) {
            g_poison_dots.erase_target(t.target_serial);
            g_poison_dot_refs.erase(t.target_serial);
            continue;
        }
        // SGA-22: Route Poison Blade DoT ticks through g_adv_jobs (run_outside_frame with LiveRef + run_id)
        // instead of calling game::apply_damage synchronously inside D3D9 Present.
        AdvNativeJob job;
        job.kind = AdvJobKind::ApplyHit;
        job.run_id = g_host_journal.run_id;
        job.target_ref = rit->second;
        job.hit_damage = t.damage;
        job.hit_dmg_type = kPoisonDotDamageType;
        job.hit_from_poison = true;
        job.hit_target_serial = t.target_serial;
        queue_adv_job(std::move(job));
    }
    for (auto it = g_poison_dot_refs.begin(); it != g_poison_dot_refs.end();) {
        bool active = false;
        for (const auto& e : g_poison_dots.entries) {
            if (e.target_serial == it->first) {
                active = true;
                break;
            }
        }
        if (!active)
            it = g_poison_dot_refs.erase(it);
        else
            ++it;
    }
}

static void apply_time_sync_native(const ext::TimeSync& ts, uint8_t from_peer = 0xFF)
{
    callguard::Hold syncing(g_in_time_sync);
    g_time_syncs++;
    if (ts.op == ext::TIME_PAUSE) {
        bool want = (ts.value != 0);
        if (want && pause_guard::no_mp_pause_enabled())
            return; // BUG-2034: never freeze GA teammates when leader opens pause menu
        bool changed = (g_remote_paused != want);
        set_remote_time_pause(want);
        if (changed && C.feed) {
            uint8_t who = from_peer != 0xFF ? from_peer : run_leader_peer();
            C.feed(peer_display_name(who) +
                   (want ? i18n::tr(" paused the adventure")
                         : i18n::tr(" resumed the adventure")));
        }
    } else if (ts.op == ext::TIME_SPEED && o_SetSpeed && a_TimeManagerGet && ts.value >= 0 && ts.value <= 2) {
        g_leader_speed_idx = ts.value;
        if (void* tm = skg::cdecl_call<void*>(a_TimeManagerGet))
            o_SetSpeed(tm, ts.value);
    }
}

// ---------------- GA Vehicles Sync (0x018C6DE8, BUG-1653, BUG-2167) ----------------
static void leader_stream_vehicles(double now, int32_t state)
{
    if (!play_full_enabled() || !is_run_leader() || !is_live_play(state) || !g_host_journal.active() ||
        !any_guest_reads_adv())
        return;
    if (now - g_last_vehicle_send < kActorSendPeriod)
        return;
    g_last_vehicle_send = now;

    struct Gather {
        std::vector<ext::VehicleSample> list;
    } g;
    game::for_each_live_object(
        [](void* obj, uint32_t noun, void* u) {
            if (noun != kVehicleNoun)
                return true;
            auto* g = static_cast<Gather*>(u);
            uint32_t mh = 0;
            int32_t cls = -1;
            if (!read_scenario_identity(obj, mh, cls))
                return true;
            uint32_t key = game::object_serial(obj);
            if (!key)
                return true;
            void* sp = game::cast(obj, kSpatialType);
            if (!sp || !skg::readable(sp, 0x20))
                return true;
            net::Vec3 p = skg::field<net::Vec3>(sp, 0x04);
            net::Quat q = skg::field<net::Quat>(sp, 0x10);
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || !std::isfinite(q.x) ||
                !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w))
                return true;
            float hp = 0.f, mhp = 0.f;
            void* comb = game::cast(obj, kCombatantType);
            if (comb && skg::readable(comb, 0x40)) {
                mhp = skg::field<float>(comb, 0x2C);
                hp = skg::field<float>(comb, 0x38);
            }
            ext::VehicleSample s;
            s.host_key = key;
            s.marker_hash = mh;
            s.class_id = cls;
            s.pos[0] = p.x; s.pos[1] = p.y; s.pos[2] = p.z;
            s.rot[0] = q.x; s.rot[1] = q.y; s.rot[2] = q.z; s.rot[3] = q.w;
            s.hp = std::clamp(std::isfinite(hp) ? hp : 0.f, 0.f, wire::adventure::kMaxHealth);
            s.max_hp = std::clamp(std::isfinite(mhp) ? mhp : 0.f, 0.f, wire::adventure::kMaxHealth);
            s.flags = (hp <= 0.f && mhp > 0.f) ? wire::adventure::kActorFlagDead : 0u;
            g->list.push_back(s);
            return true;
        },
        &g);

    auto selected = g_vehicle_rotator.select_batch(std::move(g.list));
    if (selected.empty())
        return;
    ext::VehicleBatch batch;
    batch.hdr = {g_host_journal.mission, g_host_journal.run_id};
    batch.time_ms = net::now_ms();
    batch.vehicles = std::move(selected);
    broadcast_adv_u8(ext::K_VEHICLES, batch, false);
    g_vehicle_batches++;
}

static void follower_apply_vehicles(const PendingVehicleSync& pending)
{
    g_vehicle_batches++;
    // Prune dead paired vehicles so local serials can be reused cleanly and never alias (BUG-1738),
    // and retire their host keys so delayed SyncVehicles cannot re-pair or revive deleted vehicles (BUG-2167).
    for (auto it = g_paired_vehicles.begin(); it != g_paired_vehicles.end();) {
        if (!game::live(it->second)) {
            g_vehicle_local_to_host.erase(it->second.serial);
            g_retired_vehicles.retire(it->first);
            it = g_paired_vehicles.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& [host_key, entry] : pending.by_key) {
        const auto& s = entry.sample;
        if (!wire::finite3(s.pos) || !wire::adventure::finite4(s.rot) || !std::isfinite(s.hp))
            continue;
        if (g_retired_vehicles.contains(s.host_key))
            continue;
        void* obj = nullptr;
        auto it = g_paired_vehicles.find(s.host_key);
        if (it != g_paired_vehicles.end()) {
            obj = game::live(it->second);
            if (!obj) {
                g_vehicle_local_to_host.erase(it->second.serial);
                g_paired_vehicles.erase(it);
                g_retired_vehicles.retire(s.host_key);
                continue;
            }
        }
        if (!obj) {
            obj = find_scenario_object_near(s.marker_hash, s.class_id, s.pos, kVehicleNoun, &g_vehicle_local_to_host);
            if (obj && !game::listed(obj, kVehicleNoun))
                obj = nullptr;
            if (obj) {
                void* c0 = game::cast(obj, kCombatantType);
                if (c0 && skg::readable(c0, 0x40)) {
                    float mhp0 = skg::field<float>(c0, 0x2C);
                    float hp0 = skg::field<float>(c0, 0x38);
                    if (std::isfinite(mhp0) && std::isfinite(hp0) && mhp0 > 0.f && hp0 <= 0.f)
                        obj = nullptr;
                }
            }
            if (obj) {
                game::LiveRef ref = game::live_ref(obj, kVehicleNoun);
                if (ref.p && ref.serial) {
                    g_paired_vehicles[s.host_key] = ref;
                    g_vehicle_local_to_host[ref.serial] = s.host_key;
                } else {
                    obj = nullptr;
                }
            }
            if (!obj && (s.flags & wire::adventure::kActorFlagDead) != 0)
                g_retired_vehicles.retire(s.host_key);
        }
        if (!obj)
            continue;
        void* comb = game::cast(obj, kCombatantType);
        const bool has_comb = comb && skg::readable(comb, 0x40);
        const float cur = has_comb ? skg::field<float>(comb, 0x38) : 0.f;
        const float mhp = has_comb ? skg::field<float>(comb, 0x2C) : 0.f;
        const auto action = decide_vehicle_sample_apply(false, game::listed(obj, kVehicleNoun), has_comb, cur, mhp, s);
        if (action == VehicleApplyAction::Skip) {
            if ((s.flags & wire::adventure::kActorFlagDead) != 0 ||
                (has_comb && std::isfinite(mhp) && std::isfinite(cur) && mhp > 0.f && cur <= 0.f))
                g_retired_vehicles.retire(s.host_key);
            continue;
        }
        void* sp = game::cast(obj, kSpatialType);
        if (sp && skg::readable(sp, 0x20)) {
            skg::Vector3 p{s.pos[0], s.pos[1], s.pos[2]};
            skg::Quaternion q{s.rot[0], s.rot[1], s.rot[2], s.rot[3]};
            skg::vcall<void>(sp, 0x38 / 4, &p);
            skg::vcall<void>(sp, 0x3C / 4, &q);
        }
        if (action == VehicleApplyAction::QueueKill) {
            g_retired_vehicles.retire(s.host_key);
            AdvNativeJob job;
            job.kind = AdvJobKind::VehicleKill;
            job.run_id = pending.hdr.run_id;
            job.target_ref = game::live_ref(obj, kVehicleNoun);
            queue_adv_job(std::move(job));
        } else if (action == VehicleApplyAction::UpdatePoseAndHp && has_comb) {
            skg::field<float>(comb, 0x38) = s.hp;
            // Keep g_buildings in sync with mirrored vehicle HP so poll_building_deaths does not echo
            // PROP_DAMAGE back to Leader in a self-destruction feedback loop.
            uint32_t lser = game::object_serial(obj);
            if (lser) {
                auto bit = g_buildings.find(lser);
                if (bit != g_buildings.end())
                    bit->second.hp = s.hp;
            }
        }
    }
}

// ---------------- E-B Leader Partner Body Side (+0x30) ----------------
static void host_sync_body_sides()
{
    if (!is_run_leader() || !g_body_side_fix || !host_actors_enabled() || !C.sess || !C.puppet_of)
        return;
    void* av = game::avatar();
    if (!av)
        return;
    uint32_t cap_pol = game::political_id(av);
    if (cap_pol == 0 || cap_pol == 0xFFFFFFFFu)
        return;
    uint8_t me = my_id();
    for (const auto& p : C.sess->players()) {
        if (p.id == me)
            continue;
        void* pup = C.puppet_of(p.id);
        if (!pup || !game::creature_listed(pup))
            continue;
        if (game::political_id(pup) != cap_pol)
            game::set_political_id(pup, cap_pol);
    }
}

// ---------------- E-B Leader Actor Stream (10 Hz) ----------------
static void host_stream_actors(double now, int32_t state)
{
    if (!is_run_leader() || !host_actors_enabled() || !is_live_play(state) || !g_host_journal.active())
        return;
    if (!any_guest_reads_adv())
        return;
    if (now - g_last_actor_send < kActorSendPeriod)
        return;
    g_last_actor_send = now;
    bool full = (now - g_last_actor_full >= kActorFullRefresh);
    if (full)
        g_last_actor_full = now;

    void* av = game::avatar();
    void* av_herd = game::avatar_herd();
    struct Gather {
        void* av;
        void* av_herd;
        bool full;
        double now;
        std::vector<wire::adventure::ActorSample> to_send;
        std::unordered_set<uint32_t> alive_keys;
    } g{av, av_herd, full, now, {}, {}};

    game::for_each_object(
        [](void* obj, uint32_t noun, void* u) {
            auto* g = static_cast<Gather*>(u);
            if (noun != kCreatureNoun)
                return true;
            uint32_t mh = 0;
            int32_t cls = -1;
            if (!is_scenario_creature(obj, g->av, g->av_herd, mh, cls))
                return true;
            uint32_t key = game::object_serial(obj);
            if (!key)
                return true;
            g->alive_keys.insert(key);
            net::Vec3 p = game::position(obj);
            net::Quat q = game::orientation(obj);
            net::Vec3 v = game::velocity(obj);
            float hp = game::health(obj);
            float mhp = game::max_health(obj);
            uint8_t flags = game::is_dead(obj) ? wire::adventure::kActorFlagDead : 0;
            if (creature_held_item(obj) != nullptr)
                flags |= wire::adventure::kActorFlagHoldingItem;
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || !std::isfinite(q.x) ||
                !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w) || !std::isfinite(v.x) ||
                !std::isfinite(v.y) || !std::isfinite(v.z))
                return true;
            if (!std::isfinite(hp) || hp < 0.f)
                hp = 0.f;
            if (!std::isfinite(mhp) || mhp < 0.f)
                mhp = 0.f;
            hp = std::min(hp, wire::adventure::kMaxHealth);
            mhp = std::min(mhp, wire::adventure::kMaxHealth);

            auto& prev = g_host_actors_sent[key];
            float dx = p.x - prev.pos[0], dy = p.y - prev.pos[1], dz = p.z - prev.pos[2];
            bool moved = (dx * dx + dy * dy + dz * dz) > 0.0025f; // > 5 cm
            bool hp_changed = std::fabs(hp - prev.hp) > 0.05f;
            bool flag_changed = flags != prev.flags;
            if (!g->full && prev.sent_at > 0 && !moved && !hp_changed && !flag_changed)
                return true;

            wire::adventure::ActorSample s;
            s.host_key = key;
            s.marker_hash = mh;
            s.class_id = cls;
            s.pos[0] = p.x; s.pos[1] = p.y; s.pos[2] = p.z;
            s.rot[0] = q.x; s.rot[1] = q.y; s.rot[2] = q.z; s.rot[3] = q.w;
            s.vel[0] = v.x; s.vel[1] = v.y; s.vel[2] = v.z;
            s.hp = hp;
            s.max_hp = mhp;
            s.flags = flags;
            g->to_send.push_back(s);

            prev.pos[0] = p.x; prev.pos[1] = p.y; prev.pos[2] = p.z;
            prev.rot[0] = q.x; prev.rot[1] = q.y; prev.rot[2] = q.z; prev.rot[3] = q.w;
            prev.hp = hp;
            prev.flags = flags;
            prev.sent_at = g->now;
            return true;
        },
        &g);

    for (auto it = g_host_actors_sent.begin(); it != g_host_actors_sent.end();) {
        if (!g.alive_keys.count(it->first))
            it = g_host_actors_sent.erase(it);
        else
            ++it;
    }

    uint32_t tms = net::now_ms();
    wire::adventure::RunHeader hdr{g_host_journal.mission, g_host_journal.run_id};
    for (size_t i = 0; i < g.to_send.size(); i += wire::adventure::kMaxActorsPerBatch) {
        wire::adventure::ActorBatch batch;
        batch.hdr = hdr;
        batch.time_ms = tms;
        size_t end = std::min(g.to_send.size(), i + (size_t)wire::adventure::kMaxActorsPerBatch);
        batch.actors.assign(g.to_send.begin() + (ptrdiff_t)i, g.to_send.begin() + (ptrdiff_t)end);
        broadcast_adv(wire::adventure::K_ACTORS, batch, false);
        g_actor_batches_tx++;
    }
}

// ---------------- E-B Guest Driving, Pairing & Unpaired Cleanup ----------------
static void gather_local_candidates(std::vector<LocalCandidate>& out, std::unordered_map<uint32_t, game::LiveRef>& refs)
{
    out.clear();
    refs.clear();
    void* av = game::avatar();
    void* av_herd = game::avatar_herd();
    struct U {
        void* av;
        void* av_herd;
        std::vector<LocalCandidate>* out;
        std::unordered_map<uint32_t, game::LiveRef>* refs;
    } u{av, av_herd, &out, &refs};

    game::for_each_object(
        [](void* obj, uint32_t noun, void* p) {
            auto* u = static_cast<U*>(p);
            if (noun != kCreatureNoun)
                return true;
            uint32_t mh = 0;
            int32_t cls = -1;
            if (!is_scenario_creature(obj, u->av, u->av_herd, mh, cls))
                return true;
            uint32_t ser = game::object_serial(obj);
            if (!ser)
                return true;
            net::Vec3 pos = game::position(obj);
            LocalCandidate c;
            c.local_id = ser;
            c.marker_hash = mh;
            c.class_id = cls;
            c.pos[0] = pos.x; c.pos[1] = pos.y; c.pos[2] = pos.z;
            c.dead = game::is_dead(obj);
            u->out->push_back(c);
            (*u->refs)[ser] = game::live_ref(obj, kCreatureNoun);
            return true;
        },
        &u);
}

// Finds the matching cScenarioMarker* in cScenarioResource marker pool (+0x2C10..+0x2C14, stride 0x238,
// slot+0 bit31=free, slot+4=cScenarioMarker). Exact (class_id, marker_hash) match first, then unique
// class_id fallback. Also extracts a valid marker scale when available.
static void* find_scenario_marker(uint32_t marker_hash, int32_t class_id, float& out_scale)
{
    out_scale = 1.0f;
    uint8_t* data = (uint8_t*)modes::adventure_data();
    if (!data || !skg::readable(data, 0x14))
        return nullptr;
    uint8_t* res = *(uint8_t**)(data + 0x10);
    if (!res || !skg::readable(res, 0x2C2C))
        return nullptr;
    uint8_t* mb = *(uint8_t**)(res + 0x2C10);
    uint8_t* me = *(uint8_t**)(res + 0x2C14);
    if (!mb || !me || me < mb)
        return nullptr;
    size_t mrk_slots = std::min<size_t>((size_t)(me - mb) / 0x238u, 1024u);

    void* class_match = nullptr;
    int class_matches = 0;
    float class_scale = 1.0f;

    for (size_t i = 0; i < mrk_slots; i++) {
        uint8_t* slot = mb + i * 0x238u;
        if (!skg::readable(slot, 0x28))
            break;
        if ((*(const uint32_t*)slot & 0x80000000u) != 0)
            continue; // free slot
        uint8_t* mk = slot + 4;
        int32_t cls_id = *(const int32_t*)(mk + 0x00);
        if (cls_id != class_id)
            continue;
        float sc = *(const float*)(mk + 0x20);
        float valid_sc = (std::isfinite(sc) && sc > 0.05f && sc < 50.f) ? sc : 1.0f;
        if (marker_sig(mk, cls_id) == marker_hash) {
            out_scale = valid_sc;
            return mk;
        }
        class_matches++;
        if (class_matches == 1) {
            class_match = mk;
            class_scale = valid_sc;
        }
    }
    if (class_matches == 1) {
        out_scale = class_scale;
        return class_match;
    }
    if (class_matches > 1)
        out_scale = class_scale;
    return nullptr;
}

static bool guest_has_pending_act_ahead(int32_t local_act)
{
    if (local_act < 0)
        return true;
    if ((g_guest_journal.host_state == 3 || g_guest_journal.host_state == 4) &&
        g_guest_journal.host_act > (uint32_t)local_act)
        return true;
    for (const auto& kv : g_guest_journal.pending) {
        if (kv.second.kind == EntryKind::Act && kv.second.act > (uint32_t)local_act)
            return true;
        if (kv.second.kind == EntryKind::Goal && kv.second.goal.act > (uint32_t)local_act)
            return true;
    }
    return false;
}

static void seed_driven_actor(uint32_t host_key, uint32_t marker_hash, int32_t class_id, const game::LiveRef& ref,
                              const float pos[3], const float rot[4], const float vel[3], float hp, float max_hp,
                              uint8_t flags, uint32_t time_ms, double now)
{
    auto& d = g_driven[host_key];
    if (d.host_key != host_key) {
        d.host_key = host_key;
        d.marker_hash = marker_hash;
        d.class_id = class_id;
        d.buf.delay = 0.12;
        d.buf.lead = true;
        d.buf.late_lead = true;
        d.buf.smooth_max = 8.f;
        d.host_ever_held = false;
        d.death_mirrored = false;
        d.death_queued = false;
    }
    if (ref && !game::alive(d.ref))
        d.ref = ref;
    d.last_hp = hp;
    d.last_max_hp = max_hp;
    d.last_flags = flags;
    if ((flags & wire::adventure::kActorFlagHoldingItem) != 0)
        d.host_ever_held = true;
    d.last_pos = {pos[0], pos[1], pos[2]};
    d.last_rot = {rot[0], rot[1], rot[2], rot[3]};
    d.last_rx = now;

    net::PlayerState ps;
    ps.time_ms = time_ms;
    ps.pos = d.last_pos;
    ps.rot = d.last_rot;
    ps.vel = game::finite_vel({vel[0], vel[1], vel[2]});
    ps.health = hp;
    ps.max_health = max_hp;
    ps.flags = (flags & wire::adventure::kActorFlagDead) ? net::PF_DEAD : 0;
    d.buf.push(ps, now);
}

// P1-46: Registers a marker-backed SpawnMissingActor object in cScenarioData::mTabA (+0x90) and
// mTabB (+0xB0) when the marker's mTabB slot is vacant so CollectObjectsForClass (0x00F40BA0)
// goal scans and SetCurrentAct (0x00F1EE70) visibility/cleanup passes see it natively.
static bool register_spawned_marker_obj(void* data, void* mk, void* obj)
{
    if (!data || !mk || !obj || !a_FindMarkerObj || !a_MapObjToKeyOp || !a_MapKeyToObjOp || !a_IntrusivePtrAssign)
        return false;
    if (!skg::readable(data, 0xD0))
        return false;
    uint8_t* res = skg::field<uint8_t*>(data, 0x10);
    if (!res || !skg::readable(res, 0x2C2C))
        return false;
    uint8_t* mb = skg::field<uint8_t*>(res, 0x2C10);
    uint8_t* me = skg::field<uint8_t*>(res, 0x2C14);
    if (!mb || !me || me < mb)
        return false;
    const uintptr_t mk_addr = reinterpret_cast<uintptr_t>(mk);
    const uintptr_t mb_addr = reinterpret_cast<uintptr_t>(mb);
    const uintptr_t me_addr = reinterpret_cast<uintptr_t>(me);
    if (mk_addr < mb_addr + 4u || mk_addr + 0x22Cu > me_addr)
        return false;
    const uintptr_t rel = mk_addr - 4u - mb_addr;
    if (rel % 0x238u != 0)
        return false;
    const uint32_t slot_idx = (uint32_t)(rel / 0x238u);
    if (slot_idx >= 1024u || !skg::readable(reinterpret_cast<void*>(mk_addr - 4u), 0x238u))
        return false;
    if ((*(const uint32_t*)(mk_addr - 4u) & 0x80000000u) != 0)
        return false;
    auto* p_key = reinterpret_cast<uint32_t*>((uint8_t*)mk + 0x228);
    const uint32_t prev_key = *p_key;
    *p_key = slot_idx;
    void* existing = skg::thiscall<void*>(a_FindMarkerObj, data, mk);
    if (existing && game::listed(existing) && !game::is_destroyed(existing)) {
        *p_key = prev_key;
        return false;
    }
    void* obj_key = obj;
    if (uint32_t* p_val = skg::thiscall<uint32_t*>(a_MapObjToKeyOp, (uint8_t*)data + 0x90, &obj_key))
        *p_val = slot_idx;
    if (void** p_slot = skg::thiscall<void**>(a_MapKeyToObjOp, (uint8_t*)data + 0xB0, &slot_idx))
        skg::thiscall<void*>(a_IntrusivePtrAssign, p_slot, obj);
    return true;
}

// Drains deferred GA Play native mutations outside D3D9 Present (BUG-1740, SGA-05, SGA-22, PRB-08).
static void drain_adv_jobs_task(void*)
{
    g_adv_drain_queued = false;
    if (g_adv_draining_jobs)
        return;
    callguard::Hold draining(g_adv_draining_jobs);
    if (!in_scenario() || !connected()) {
        g_adv_jobs.clear();
        return;
    }
    void* pm0 = nullptr;
    int32_t state0 = -1, act0 = -1, comp0 = -1;
    if (!play_info(pm0, state0, act0, comp0)) {
        g_adv_jobs.clear();
        return;
    }
    // Keep departures and outcomes in FIFO order until native state 3, even if Esc pauses the simulation.
    if (should_hold_adv_jobs_queue(state0, pause_guard::no_mp_pause_enabled())) {
        uint32_t cur_run = is_run_leader() ? g_host_journal.run_id : g_guest_journal.run_id;
        for (auto it = g_adv_jobs.begin(); it != g_adv_jobs.end();) {
            if (it->run_id != 0 && it->run_id != cur_run)
                it = g_adv_jobs.erase(it);
            else
                ++it;
        }
        return;
    }
    while (!g_adv_jobs.empty()) {
        if (!in_scenario() || !connected()) {
            g_adv_jobs.clear();
            return;
        }
        void* pm = nullptr;
        int32_t state = -1, act = -1, completed = -1;
        if (!play_info(pm, state, act, completed)) {
            g_adv_jobs.clear();
            return;
        }
        if (should_hold_adv_jobs_queue(state, pause_guard::no_mp_pause_enabled()))
            return;
        AdvNativeJob job = std::move(g_adv_jobs.front());
        g_adv_jobs.pop_front();
        uint32_t cur_run = is_run_leader() ? g_host_journal.run_id : g_guest_journal.run_id;
        if (job.run_id != 0 && job.run_id != cur_run)
            continue;
        const bool live = is_live_play(state);
        switch (job.kind) {
        case AdvJobKind::CreditGoal:
            if (state == 3 && act >= 0 && (uint32_t)act == job.goal.act)
                apply_goal_credit_native(pm, job.goal);
            break;
        case AdvJobKind::UncreditGoal:
        case AdvJobKind::RestoreGoal: {
            if (state != 3 || act < 0 || (uint32_t)act != job.goal.act)
                break;
            wire::adventure::GoalData local;
            if (!read_goal_row(pm, goal_slot_ptr(pm, job.goal.slot), job.goal.act, local) || local.kind != job.goal.kind)
                break;
            auto apply = [&](bool credit) {
                if (credit)
                    apply_goal_credit_native(pm, job.goal);
                else
                    apply_goal_uncredit_native(pm, job.goal);
                wire::adventure::GoalData after;
                if (job.run_id == (is_run_leader() ? g_host_journal.run_id : g_guest_journal.run_id) &&
                    play_info(pm, state, act, completed) && act >= 0 && (uint32_t)act == job.goal.act &&
                    read_goal_row(pm, goal_slot_ptr(pm, job.goal.slot), job.goal.act, after) && after.kind == job.goal.kind)
                    return after.count;
                return local.count;
            };
            if (drain_goal_job(g_adv_jobs, job, job.kind == AdvJobKind::RestoreGoal, local.count, apply))
                return;
            break;
        }
        case AdvJobKind::KillBuilding:
            if (job.death_seq) {
                if (is_run_follower() && state == 3 && act >= 0) {
                    JournalEntry skipped;
                    g_guest_journal.apply_death(job.death_seq, (uint32_t)act, kill_building_by_id, &skipped);
                    if (skipped.seq && H)
                        H->log(M, SK_WARN, "adventure: skipped unresolved death seq=%u act=%u object=%u count=%u",
                               skipped.seq, skipped.act, skipped.object_id, (unsigned)skipped.deaths);
                }
            } else if (live) {
                kill_building_by_id(job.obj_id, job.deaths);
            }
            break;
        case AdvJobKind::ApplyOutcome:
            if (act != job.outcome_act)
                break;
            set_remote_time_pause(false);
            if (state == 3 && o_SetState) {
                if (g_hud_dialog_sync_fix && job.outcome_state == 6u && job.has_fail_reason &&
                    outcome_uses_set_fail_mode(job.fail_reason) && a_SetFailMode) {
                    // P1-45: PB::SetText (0x00F1B520) leaves ws54 blank for fail reasons 2 & 3; invoke
                    // PB::SetMode (EP1 0x00F1B610), which sets f7c+0x0C, fills ws54/f_b0, and calls SetState(6).
                    int32_t gslot = (job.fail_goal_slot >= 0 && job.fail_goal_slot <= (int32_t)wire::adventure::kMaxGoalSlot)
                                        ? job.fail_goal_slot
                                        : 0;
                    uint8_t* gp = (job.fail_goal_slot >= 0) ? goal_slot_ptr(pm, (uint32_t)job.fail_goal_slot) : nullptr;
                    alignas(4) uint8_t synth_goal[0x30] = {};
                    if (!gp) {
                        *(int32_t*)(synth_goal + 0x24) = job.fail_goal_type;
                        gp = synth_goal;
                    }
                    g_scenario_tearing_down = true;
                    callguard::Hold applying_outcome(g_adv_applying_outcome);
                    skg::thiscall<void>(a_SetFailMode, pm, gslot, (void*)gp, job.fail_reason);
                } else {
                    if (g_hud_dialog_sync_fix && job.outcome_state == 6u && job.has_fail_reason && a_SetFailReason)
                        skg::thiscall<void>(a_SetFailReason, pm, job.fail_reason);
                    g_scenario_tearing_down = true;
                    callguard::Hold applying_outcome(g_adv_applying_outcome);
                    o_SetState(pm, (int)job.outcome_state);
                }
                g_outcomes_applied++;
                H->log(M, SK_INFO, "adventure: applied run outcome=%u (leader=%d, reason=%d, goal_slot=%d)",
                       job.outcome_state, (int)is_run_leader(), job.fail_reason, job.fail_goal_slot);
            }
            break;
        case AdvJobKind::PropEvent:
            // SGA-16: ScenarioPlay_Unlink (0x00F1B143) requires [pm+0x90] == 3.
            if (state == 3)
                apply_prop_event_native(pm, job.prop);
            break;
        case AdvJobKind::AbilityFx:
            if (live)
                apply_ability_fx_native(pm, job.ability, job.ability_from);
            break;
        case AdvJobKind::SpawnMissingActor: {
            if (!live || !is_run_follower() || act != job.spawn_act)
                break;
            UnpairedHostActor u;
            const double now = H ? H->time_seconds() : g_now;
            if (!g_unpaired_hosts.resolve_spawn(job.spawn_actor, g_pairing, now, u))
                break;
            if (!a_GetClass || !a_GetObjectType || !a_CreateObjectInstance || !a_ScenarioObjectActSetup)
                break;
            void* data = modes::adventure_data();
            if (!data)
                break;
            void* cls = skg::thiscall<void*>(a_GetClass, data, u.class_id);
            if (!cls)
                break;
            uint32_t obj_type = skg::cdecl_call<uint32_t>(a_GetObjectType, cls);
            if (obj_type != kScenarioObjectTypeCreature) {
                g_unpaired_hosts.mark_dead(u.host_key);
                break;
            }
            if (!std::isfinite(u.pos[0]) || !std::isfinite(u.pos[1]) || !std::isfinite(u.pos[2]))
                break;
            float pos[3] = {u.pos[0], u.pos[1], u.pos[2]};
            float rot[4] = {u.rot[0], u.rot[1], u.rot[2], u.rot[3]};
            float rn2 = rot[0] * rot[0] + rot[1] * rot[1] + rot[2] * rot[2] + rot[3] * rot[3];
            if (!std::isfinite(rn2) || rn2 < 1e-6f) {
                rot[0] = 0.f; rot[1] = 0.f; rot[2] = 0.f; rot[3] = 1.f;
            } else {
                float inv = 1.0f / std::sqrt(rn2);
                for (int i = 0; i < 4; i++)
                    rot[i] *= inv;
            }
            float scale = 1.0f;
            void* mk = find_scenario_marker(u.marker_hash, u.class_id, scale);
            void* obj = skg::cdecl_call<void*>(a_CreateObjectInstance, cls, pos, rot, scale, (uint32_t)0, u.class_id,
                                               mk, (void*)nullptr, act);
            if (!obj)
                break;
            skg::cdecl_call<void>(a_ScenarioObjectActSetup, obj, u.class_id);
            uint32_t lid = game::object_serial(obj);
            if (!lid || game::is_dead(obj))
                break;
            // P1-46: Register marker-backed spawns in cScenarioData mTabA/mTabB when vacant, and track in per-act list.
            bool registered_in_tab = register_spawned_marker_obj(data, mk, obj);
            game::place(obj, {pos[0], pos[1], pos[2]}, {rot[0], rot[1], rot[2], rot[3]});
            if (u.hp > 0.f && std::isfinite(u.hp))
                game::set_health(obj, u.hp);
            g_pairing.force_pair(u.host_key, lid);
            g_unpaired_hosts.mark_paired(u.host_key);
            game::LiveRef ref = game::live_ref(obj, kCreatureNoun);
            g_spawned_missing.push_back({act, u.host_key, ref, registered_in_tab});
            seed_driven_actor(u.host_key, u.marker_hash, u.class_id, ref, pos, rot, u.vel, u.hp, u.max_hp, u.flags,
                              u.time_ms, now);
            g_missing_spawned++;
            H->log(M, SK_INFO,
                   "adventure: spawned missing host creature host_key=%u local=%u class=%d marker=%08X reg=%d pos=(%.1f %.1f %.1f)",
                   u.host_key, lid, u.class_id, u.marker_hash, (int)registered_in_tab, pos[0], pos[1], pos[2]);
            break;
        }
        case AdvJobKind::DestroyExtraCreature: {
            if (!live || !is_run_follower() || !host_actors_enabled() || !g_guest_extras_fix ||
                g_jump_queued_act >= 0 || guest_has_pending_act_ahead(act))
                break;
            const double now = H ? H->time_seconds() : g_now;
            if (!g_pairing.can_destroy_extra(job.local_id, job.unpaired_since, job.spawn_act, act, now))
                break;
            void* c = game::live(job.target_ref);
            if (c && !game::is_dead(c)) {
                game::destroy_creature(c);
                g_pairing.unpaired_since.erase(job.local_id);
                g_extras_removed++;
            }
            break;
        }
        case AdvJobKind::DropNpcItem: {
            if (!live || !a_DropItem)
                break;
            void* c = game::live(job.target_ref);
            if (c && !game::is_dead(c)) {
                if (void* held = creature_held_item(c))
                    skg::thiscall<bool>(a_DropItem, c, held, 0u, 0u);
            }
            break;
        }
        case AdvJobKind::VehicleKill: {
            if (!live)
                break;
            void* obj = game::live(job.target_ref);
            if (!obj)
                break;
            if (auto vit = g_vehicle_local_to_host.find(job.target_ref.serial); vit != g_vehicle_local_to_host.end())
                g_retired_vehicles.retire(vit->second);
            void* comb = game::cast(obj, kCombatantType);
            if (comb && skg::readable(comb, 0x40)) {
                float cur = skg::field<float>(comb, 0x38);
                if (cur > 0.f) {
                    uint32_t mh = 0;
                    int32_t cls = -1;
                    read_scenario_identity(obj, mh, cls);
                    mark_mirrored_object_dead(obj, mh);
                    callguard::Hold mirroring(g_in_prop_mirror);
                    skg::Vector3 zero{0.f, 0.f, 0.f};
                    skg::vcall<void>(comb, 0x18 / 4, cur + 100000.f, 0xFFFFFFFFu, 0, &zero, (void*)nullptr);
                }
            }
            break;
        }
        case AdvJobKind::ShowRollover: {
            if (live) {
                if (void* c = game::live(job.target_ref))
                    show_creature_rollover(c);
            }
            break;
        }
        case AdvJobKind::SyncTimers: {
            if (!g_hud_dialog_sync_fix || state != 3 || !is_run_follower() ||
                g_guest_journal.outcome_applied != 0 || !skg::readable(pm, 0xC4))
                break;
            int32_t clamped_act = job.act_timer_ms;
            if (clamped_act > 0 && clamped_act < 1000)
                clamped_act = 1000;
            else if (clamped_act <= 0 && skg::field<int32_t>(pm, 0xBC) > 0)
                clamped_act = 1000;
            if (clamped_act >= 0)
                skg::field<int32_t>(pm, 0xBC) = clamped_act;
            if (job.elapsed_ms >= 0)
                skg::field<int32_t>(pm, 0xC0) = job.elapsed_ms;
            if (a_UpdateTimer && a_ScenarioModePtr && skg::readable((void*)a_ScenarioModePtr, 4)) {
                void* sm = *(void**)a_ScenarioModePtr;
                if (sm && skg::readable(sm, 0x70)) {
                    void* sui = skg::field<void*>(sm, 0x6C);
                    if (sui && skg::readable(sui, 0x14C)) {
                        void* goals_ui = skg::field<void*>(sui, 0x148);
                        if (goals_ui && skg::readable(goals_ui, 0x28)) {
                            void* win = skg::field<void*>(goals_ui, 0x24);
                            if (win && skg::readable(win, 4))
                                skg::thiscall<void>(a_UpdateTimer, goals_ui, 1);
                        }
                    }
                }
            }
            break;
        }
        case AdvJobKind::TimeSync: {
            if (play_full_enabled() && is_run_follower() && should_accept_time_sync(true, job.time_sync.op))
                apply_time_sync_native(job.time_sync, job.time_sync_from);
            break;
        }
        case AdvJobKind::ApplyHit: {
            if (state != 3 || !is_run_leader() || !g_host_journal.active())
                break;
            void* target = game::live(job.target_ref);
            if (!target || game::is_dead(target)) {
                if (job.hit_from_poison && job.hit_target_serial != 0) {
                    g_poison_dots.erase_target(job.hit_target_serial);
                    g_poison_dot_refs.erase(job.hit_target_serial);
                }
                break;
            }
            void* av = game::avatar();
            float dmg = scale_ga_player_hit_npc(job.hit_damage);
            if (job.hit_from_poison) {
                game::apply_damage(target, dmg, job.hit_dmg_type, av);
                if (game::is_dead(target) && job.hit_target_serial != 0) {
                    g_poison_dots.erase_target(job.hit_target_serial);
                    g_poison_dot_refs.erase(job.hit_target_serial);
                }
            } else {
                void* pup = (C.puppet_of && job.hit_from_peer != 0xFF) ? C.puppet_of(job.hit_from_peer) : nullptr;
                if (pup && !game::creature_listed(pup))
                    pup = nullptr;
                float hp = game::health(target);
                void* attacker = (av && hp > 0.f && hp <= dmg) ? av : (pup ? pup : av);
                game::apply_damage(target, dmg, job.hit_dmg_type, attacker);
                g_hits_applied++;
            }
            break;
        }
        case AdvJobKind::MirrorCreatureDeath: {
            auto dit = g_driven.find(job.obj_id);
            if (dit != g_driven.end())
                dit->second.death_queued = false;
            if (state != 3 || !is_run_follower())
                break;
            void* c = game::live(job.target_ref);
            if (c && !game::is_dead(c)) {
                game::place(c, job.vec_pos, job.vec_rot);
                float hp = game::health(c);
                {
                    callguard::Hold dm(g_in_damage_mirror);
                    if (hp > 0.f)
                        game::apply_damage(c, hp + 100.f, 2, game::avatar());
                }
                if (!game::is_dead(c))
                    game::play_death(c);
                dit = g_driven.find(job.obj_id);
                if (dit != g_driven.end() && !dit->second.death_mirrored) {
                    dit->second.death_mirrored = true;
                    g_deaths_mirrored++;
                }
            }
            break;
        }
        case AdvJobKind::PlayActorAnim: {
            if (!live || !is_run_follower())
                break;
            for (const auto& ea : job.actor_anims) {
                void* c = game::live(ea.ref);
                if (!c || game::is_dead(c))
                    continue;
                game::play_behaviour_anim(c, ea.anim, ea.how, ea.a, ea.b);
            }
            break;
        }
        case AdvJobKind::SyncVehicles: {
            if (!live || !is_run_follower() || !play_full_enabled())
                break;
            follower_apply_vehicles(job.vehicles);
            break;
        }
        }
    }
}

static void guest_drive_actors(double now, int32_t state, int32_t act)
{
    if (!is_run_follower() || !host_actors_enabled() || !is_live_play(state) || g_guest_journal.run_id == 0)
        return;

    std::vector<LocalCandidate> cands;
    std::unordered_map<uint32_t, game::LiveRef> refs;
    gather_local_candidates(cands, refs);

    std::unordered_set<uint32_t> live_ids;
    live_ids.reserve(cands.size());
    for (const auto& c : cands)
        live_ids.insert(c.local_id);
    g_pairing.prune_dead_locals(live_ids);

    // Queue spawns for missing live host creature actors unpaired for >= 1.0 s (max 2 per frame, run outside Present, BUG-1740).
    if (g_pairing.stream_active(now) && act >= 0 && g_jump_queued_act < 0 && !guest_has_pending_act_ahead(act) &&
        a_GetClass && a_GetObjectType && a_CreateObjectInstance && a_ScenarioObjectActSetup &&
        g_unpaired_hosts.size() > 0) {
        auto ready = g_unpaired_hosts.collect_ready(now, 2);
        for (const auto& u : ready) {
            if (g_pairing.local_for_host(u.host_key) != 0) {
                g_unpaired_hosts.mark_paired(u.host_key);
                continue;
            }
            // Final fallback pair check against current live locals before spawning a new creature.
            if (uint32_t lid = g_pairing.pair(u.host_key, u.marker_hash, u.class_id, u.pos, cands, kPairFallbackDist)) {
                g_unpaired_hosts.mark_paired(u.host_key);
                auto rit = refs.find(lid);
                game::LiveRef ref = (rit != refs.end()) ? rit->second : game::LiveRef{};
                seed_driven_actor(u.host_key, u.marker_hash, u.class_id, ref, u.pos, u.rot, u.vel, u.hp, u.max_hp,
                                  u.flags, u.time_ms, now);
                continue;
            }
            AdvNativeJob job;
            job.kind = AdvJobKind::SpawnMissingActor;
            job.run_id = g_guest_journal.run_id;
            job.spawn_actor = u;
            job.spawn_act = act;
            queue_adv_job(std::move(job));
        }
    }

    // Drop stale driven entries whose stream stopped or whose local creature disappeared
    for (auto it = g_driven.begin(); it != g_driven.end();) {
        auto& d = it->second;
        if (now - d.last_rx > kStreamTimeoutSec) {
            g_pairing.unpair_host(it->first);
            it = g_driven.erase(it);
            continue;
        }
        void* c = game::live(d.ref);
        if (!c) {
            uint32_t lid = g_pairing.local_for_host(it->first);
            auto rit = lid ? refs.find(lid) : refs.end();
            if (rit != refs.end()) {
                d.ref = rit->second;
                c = game::live(d.ref);
            }
        }
        if (!c) {
            ++it;
            continue;
        }

        // Mirror host Die (SGA-22: deferred outside D3D9 Present via g_adv_jobs with LiveRef + run_id)
        bool host_dead = (d.last_flags & wire::adventure::kActorFlagDead) != 0 || d.last_hp <= 0.f;
        if (host_dead) {
            if (!game::is_dead(c)) {
                if (!d.death_queued) {
                    AdvNativeJob job;
                    job.kind = AdvJobKind::MirrorCreatureDeath;
                    job.run_id = g_guest_journal.run_id;
                    job.obj_id = d.host_key;
                    job.target_ref = d.ref;
                    job.vec_pos = d.last_pos;
                    job.vec_rot = d.last_rot;
                    if (queue_adv_job(std::move(job)))
                        d.death_queued = true;
                }
            } else {
                // Keep corpse at host's corpse spot if far
                if (net::dist(game::position(c), d.last_pos) > 1.0f)
                    game::place(c, d.last_pos, d.last_rot);
            }
            ++it;
            continue;
        }
        d.death_queued = false;

        // Alive paired creature: sample interpolated state and drive with puppet/kinematic driver
        net::PlayerState s;
        if (d.buf.sample(now, s)) {
            net::Vec3 tgt = drive::out_of_ground(drive::on_own_ground(s.pos), true);
            drive::path_update(d.ds, tgt, now);
            net::Vec3 vel = s.vel;
            if (drive::speed(vel) <= 0.3f)
                vel = drive::path_velocity(d.ds);
            float sp = drive::speed(vel);
            if (sp > 0.3f && net::dist(game::position(c), tgt) < 8.f) {
                drive::walk_place(c, tgt, s.rot, vel, d.ds, now);
            } else {
                drive::walk_end(c, tgt, d.ds, now);
                drive::step(c, tgt, s.rot, vel, d.ds, now, 0, true, 4.f);
            }
            if (d.last_hp > 0.f) {
                float prev_hp = game::health(c);
                if (std::fabs(prev_hp - d.last_hp) > 0.05f) {
                    game::set_health(c, d.last_hp);
                    if (g_hud_dialog_sync_fix && d.last_hp < prev_hp - 0.5f) {
                        AdvNativeJob rjob;
                        rjob.kind = AdvJobKind::ShowRollover;
                        rjob.run_id = g_guest_journal.run_id;
                        rjob.target_ref = d.ref;
                        queue_adv_job(std::move(rjob));
                    }
                }
            }
        }
        // Release held item on guest NPC only after host confirmed holding it and then released/gave it (outside Present).
        if (!game::is_dead(c) && a_DropItem && should_drop_npc_held_item(d.host_ever_held, d.last_flags) &&
            (now - d.last_drop_at) >= 1.0) {
            if (creature_held_item(c)) {
                AdvNativeJob job;
                job.kind = AdvJobKind::DropNpcItem;
                job.run_id = g_guest_journal.run_id;
                job.target_ref = d.ref;
                queue_adv_job(std::move(job));
                d.last_drop_at = now;
            } else {
                d.host_ever_held = false;
            }
        }
        ++it;
    }

    // E-B guest_extras: remove unpaired guest leftover creatures after 5 s (deferred outside Present, BUG-1740).
    if (g_guest_extras_fix) {
        auto expired = g_pairing.collect_expired_unpaired(now, cands, kUnpairedExpirySec);
        for (uint32_t lid : expired) {
            auto rit = refs.find(lid);
            void* c = rit != refs.end() ? game::live(rit->second) : nullptr;
            auto timer = g_pairing.unpaired_since.find(lid);
            if (c && !game::is_dead(c) && timer != g_pairing.unpaired_since.end()) {
                AdvNativeJob job;
                job.kind = AdvJobKind::DestroyExtraCreature;
                job.run_id = g_guest_journal.run_id;
                job.target_ref = rit->second;
                job.local_id = lid;
                job.spawn_act = act;
                job.unpaired_since = timer->second;
                queue_adv_job(std::move(job));
            }
        }
    }
}

// ---------------- Symmetric Downed / Shared Lives Recovery & Act-Jump Gather (BUG-1816 GD-18, GD-63) ----------------
static void tick_captain_respawn(double now, int32_t state)
{
    if (!play_full_enabled() || !is_live_play(state) || !g_guest_respawn.downed) {
        g_local_revive_pct = 0.f;
        return;
    }
    bool active_run = is_run_leader()
                          ? (g_host_journal.active() && g_host_journal.outcome == 0)
                          : (is_run_follower() && g_guest_journal.run_id != 0 && g_guest_journal.outcome_applied == 0);
    if (!active_run)
        return;

    refresh_party_active_members();
    if (is_run_leader() && g_party_lives.should_fail_mission()) {
        bool ool = g_party_lives.exhausted || (g_party_lives.lives_remaining == 0 && g_party_lives.all_downed());
        leader_broadcast_party_lives();
        trigger_leader_mission_fail(ool ? "out of shared lives" : "all captains downed", ool);
        return;
    }

    void* av = game::avatar();
    if (!av)
        return;
    if (game::is_dead(av) && skg::readable((uint8_t*)av + game::kDeadOff, 1))
        *(uint8_t*)((uint8_t*)av + game::kDeadOff) = 0;
    if (game::health(av) < 1.f)
        game::set_health(av, 1.f);
    // Immobilize downed captain in place (stops locomotion and snaps drift back to downed anchor).
    game::stop(av);
    net::Vec3 avp = game::position(av);
    net::Vec3 anc{g_guest_respawn.anchor_pos[0], g_guest_respawn.anchor_pos[1], g_guest_respawn.anchor_pos[2]};
    if (!world::cinematic_playing() && (anc.x * anc.x + anc.y * anc.y + anc.z * anc.z) > 1e-4f &&
        net::dist(avp, anc) > GuestRespawnState::kAnchorSnapDist) {
        net::Quat arot{g_guest_respawn.anchor_rot[0], g_guest_respawn.anchor_rot[1],
                       g_guest_respawn.anchor_rot[2], g_guest_respawn.anchor_rot[3]};
        game::place(av, anc, arot);
        avp = anc;
    }
    if (g_guest_respawn.eliminated) {
        g_local_revive_pct = 0.f;
        return;
    }

    float nearest = 1e9f;
    void* nearest_pup = nullptr;
    if (C.sess && C.puppet_of) {
        uint8_t me = my_id();
        for (const auto& pl : C.sess->players()) {
            if (!is_rescue_candidate(g_party_lives, g_visitors, me, pl.id))
                continue;
            void* pup = C.puppet_of(pl.id);
            if (!pup || !game::creature_listed(pup) || game::is_dead(pup))
                continue;
            float d = net::dist(avp, game::position(pup));
            if (d < nearest) {
                nearest = d;
                nearest_pup = pup;
            }
        }
    }

    if (g_guest_respawn.allow_teammate_revive && std::isfinite(nearest) &&
        nearest <= GuestRespawnState::kTeammateReviveDist) {
        g_local_revive_pct = (float)std::clamp((now - g_guest_respawn.downed_at) / 0.5, 0.0, 1.0);
    } else {
        g_local_revive_pct = 0.f;
    }

    g_guest_respawn.lives_remaining = g_party_lives.lives_remaining;
    auto rev_ev = g_guest_respawn.tick(now, nearest);
    if (rev_ev == GuestRespawnState::Event::None)
        return;
    g_local_revive_pct = 0.f;

    const uint8_t me = my_id();
    if (rev_ev == GuestRespawnState::Event::OutOfLives) {
        g_party_lives.lives_remaining = 0;
        g_party_lives.exhausted = true;
        g_party_lives.set_downed(me, true);
        if (is_run_leader()) {
            leader_broadcast_party_lives();
            trigger_leader_mission_fail("out of shared lives", true);
        } else {
            // Keep Follower immobilized/protected while waiting for Leader's authoritative K_OUTCOME(6).
            g_guest_respawn.downed = true;
            g_guest_respawn.eliminated = true;
            g_guest_respawn.allow_teammate_revive = false;
            // Leader decides mission wipe authoritatively via consume_life() on LIFE_RESPAWNED.
            follower_send_party_life(ext::LIFE_RESPAWNED);
        }
        return;
    }

    bool was_revive = (rev_ev == GuestRespawnState::Event::RevivedByTeammate);
    float full_hp = std::max(10.f, game::max_health(av));
    game::set_health(av, GuestRespawnState::revive_health(full_hp));
    if (!was_revive && nearest_pup && nearest > 12.f) {
        net::Vec3 dst = game::position(nearest_pup);
        dst.x += 1.5f;
        game::place(av, drive::out_of_ground(drive::on_own_ground(dst), true), game::orientation(av));
    }
    g_party_lives.set_downed(me, false);
    if (!was_revive)
        g_party_lives.lives_remaining = g_guest_respawn.lives_remaining;
    if (is_run_leader()) {
        leader_broadcast_party_lives();
    } else {
        follower_send_party_life(was_revive ? ext::LIFE_REVIVED : ext::LIFE_RESPAWNED);
    }
    g_respawns++;
    if (C.feed) {
        if (was_revive) {
            C.feed(i18n::tr("Teammate revived your captain at 50% HP!"));
        } else {
            C.feed(std::string(i18n::tr("Captain respawned at 50% HP (shared lives left: ")) +
                   std::to_string((unsigned)g_party_lives.lives_remaining) + ")");
        }
    }
    H->log(M, SK_INFO, "adventure: captain recovered (leader=%d revive=%d lives=%u count=%u)",
           (int)is_run_leader(), (int)was_revive, (unsigned)g_party_lives.lives_remaining, g_respawns);
}

static bool gather_follower_to_leader_now(bool force)
{
    if (!is_run_follower() || !play_full_enabled())
        return false;
    void* av = game::avatar();
    if (!av || game::is_dead(av))
        return false;
    net::Vec3 target{};
    bool have = false;
    if (C.puppet_of) {
        void* ldr_pup = C.puppet_of(run_leader_peer());
        if (ldr_pup && game::creature_listed(ldr_pup)) {
            target = game::position(ldr_pup);
            have = true;
        }
    }
    if (!have && g_act_gather_has_pos) {
        target = g_act_gather_pos;
        have = true;
    }
    if (!have)
        return false;
    float dist = net::dist(game::position(av), target);
    if (!force && !should_gather_on_act_jump(dist, g_guest_respawn.downed, world::cinematic_playing()))
        return false;
    if (force && (g_guest_respawn.downed || world::cinematic_playing()))
        return false;
    net::Vec3 dst{};
    if (!act_gather_destination(target, my_id(), dst))
        return false;
    game::place(av, drive::out_of_ground(drive::on_own_ground(dst), true), game::orientation(av));
    if (C.feed) {
        C.feed(i18n::tr("Gathered to Run Leader for the new Act"));
    }
    H->log(M, SK_INFO, "adventure: gathered follower near leader (dist=%.1fm force=%d)", dist, (int)force);
    return true;
}

static void try_gather_follower_to_leader(double now)
{
    if (!is_run_follower() || !play_full_enabled() || g_act_gather_until <= now)
        return;
    if (C.puppet_of) {
        void* ldr_pup = C.puppet_of(run_leader_peer());
        if (ldr_pup && game::creature_listed(ldr_pup)) {
            g_act_gather_pos = game::position(ldr_pup);
            g_act_gather_has_pos = true;
        }
    }
    if (!g_act_gather_has_pos || world::cinematic_playing())
        return;
    g_act_gather_until = -1e9;
    gather_follower_to_leader_now(false);
    g_act_gather_has_pos = false;
}

// ---------------- E-A Follower Tick (Hello + Ordered Journal Replay) ----------------
static void guest_journal_tick(double now, void* pm, int32_t state, int32_t act)
{
    if (!is_run_follower() || !shared_enabled() || !can_send_adv())
        return;
    wire::Key3 m = current_mission();
    if (!m.v[0] && !m.v[1] && !m.v[2])
        return;

    if (g_last_playmode != pm || (g_guest_journal.run_id != 0 && g_guest_journal.mission != m)) {
        reset_guest_run_state(pm, true);
        g_guest_finished_run = 0;
        g_restart_queued_run = 0;
        g_restart_queued_at = -1e9;
        next_nonzero_nonce(g_visitor_nonce);
    }
    if (g_visitor_nonce == 0)
        next_nonzero_nonce(g_visitor_nonce);

    bool caught_up = (g_guest_journal.run_id != 0) &&
                     (state != 3 || (g_guest_journal.pending.empty() &&
                                     g_guest_journal.applied_seq >= g_guest_journal.host_seq));
    double hello_period = caught_up ? 5.0 : kHelloPeriod;
    if (now - g_last_hello_sent >= hello_period)
        send_guest_hello(m, now);

    if (state == 3)
        try_gather_follower_to_leader(now);

    if (state != 3 || act < 0)
        return;

    // BUG-2049: clamp local Follower act countdown timer >= 1000 ms while Leader's timed act is still running.
    if (g_hud_dialog_sync_fix && play_full_enabled() && g_guest_journal.run_id != 0 &&
        g_guest_journal.outcome_applied == 0 && pm && skg::readable(pm, 0xC4)) {
        int32_t cur_t = skg::field<int32_t>(pm, 0xBC);
        if (cur_t > 0 && cur_t < 1000)
            skg::field<int32_t>(pm, 0xBC) = 1000;
    }

    if (!g_adv_jobs.empty() && g_adv_jobs.front().kind == AdvJobKind::RestoreGoal)
        return;
    for (int guard = 0; guard < 16 && g_adv_jobs.size() < kMaxAdvNativeJobs; guard++) {
        auto a = g_guest_journal.next_action((uint32_t)act, (uint32_t)state);
        if (a.kind == GuestJournal::ActionKind::None)
            break;
        if (a.kind == GuestJournal::ActionKind::JumpToAct) {
            queue_jump_to_act((int32_t)a.target_act);
            break;
        }
        if (a.kind == GuestJournal::ActionKind::ApplyGoal || a.kind == GuestJournal::ActionKind::ApplyGoalUncredit) {
            AdvNativeJob job;
            // A handoff can move a Bring goal in either direction relative to a paused follower.
            const bool restore = a.seq <= g_guest_journal.evicted_through || a.entry.goal.kind == kGoalKindBring;
            job.kind = restore ? AdvJobKind::RestoreGoal :
                       a.kind == GuestJournal::ActionKind::ApplyGoal ? AdvJobKind::CreditGoal : AdvJobKind::UncreditGoal;
            job.run_id = g_guest_journal.run_id;
            job.goal = a.entry.goal;
            queue_adv_job(std::move(job));
            if (restore)
                break;
        } else if (a.kind == GuestJournal::ActionKind::ApplyDeath) {
            AdvNativeJob job;
            job.kind = AdvJobKind::KillBuilding;
            job.run_id = g_guest_journal.run_id;
            job.death_seq = a.seq;
            queue_adv_job(std::move(job));
            break; // The outside-frame drain resolves or retries this death before a jump.
        } else if (a.kind == GuestJournal::ActionKind::ApplyOutcome) {
            AdvNativeJob job;
            job.kind = AdvJobKind::ApplyOutcome;
            job.run_id = g_guest_journal.run_id;
            job.outcome_state = a.entry.outcome_state;
            job.outcome_act = act;
            job.fail_reason = g_guest_outcome_fail_reason;
            job.has_fail_reason = g_guest_has_fail_reason;
            job.fail_goal_slot = g_guest_outcome_fail_goal_slot;
            job.fail_goal_type = g_guest_outcome_fail_goal_type;
            queue_adv_job(std::move(job));
            break;
        }
    }
}

// ---------------- Quick Play Invite Relay (BUG-1653, BUG-2172) ----------------
static void host_relay_guest_invite(uint8_t origin_peer, const ext::Presence& msg)
{
    if (!is_host() || !g_quick_join_fix || !g_guest_leader_fix || !C.sess)
        return;
    if (msg.offers_invite()) {
        const bool have_local = has_local_adventure(msg.raw_key);
        const InviteUpdate upd = g_invite_book.upsert(origin_peer, msg.raw_key, msg.mission, msg.title, have_local);
        if (upd.selection_changed)
            g_adv_join.cancel();
        if (!in_scenario()) {
            sync_local_invite_from_book();
            if (upd.should_announce && C.feed) {
                std::string partner = C.sess->name_of(origin_peer);
                C.feed(i18n::adventure_invite_text(true, have_local, partner,
                                                   msg.title.empty() ? i18n::tr("Adventure") : msg.title));
                if (H)
                    H->log(M, SK_INFO,
                           "adventure: host received guest(%u) invite raw=%08X/%08X mission=%08X/%08X title='%s' have_local=%d",
                           (unsigned)origin_peer, msg.raw_key.v[0], msg.raw_key.v[2], msg.mission.v[0],
                           msg.mission.v[2], msg.title.c_str(), (int)have_local);
            }
            if (upd.offer_changed)
                host_sync_relayed_invites();
        }
    } else {
        const InviteUpdate upd = g_invite_book.withdraw(origin_peer);
        if (upd.selection_changed)
            g_adv_join.cancel();
        if (upd.offer_changed && !in_scenario()) {
            sync_local_invite_from_book();
            host_sync_relayed_invites();
        }
    }
}

// ---------------- Message Handlers ----------------
static void handle_host_adv(uint8_t from, net::Reader& r)
{
    wire::adventure::HostAdventure msg;
    if (!is_guest() || from != 0 || !msg.read(r) || !g_quick_join_fix)
        return;
    if (!msg.active) {
        g_invite_book.withdraw(0);
        sync_local_invite_from_book();
        g_adv_join.cancel();
        return;
    }
    const bool have_local = has_local_adventure(msg.raw_key);
    const InviteUpdate upd = g_invite_book.upsert(0, msg.raw_key, msg.mission, msg.title, have_local);
    if (upd.selection_changed)
        g_adv_join.cancel();
    sync_local_invite_from_book();
    if (upd.should_announce && !in_scenario() && C.feed) {
        // A host can relay another player's invitation.
        C.feed(i18n::adventure_invite_text(true, g_host_adv.have_local, i18n::tr("Partner"),
                                           g_host_adv.title.empty() ? i18n::tr("Adventure") : g_host_adv.title));
        H->log(M, SK_INFO, "adventure: received adventure invite raw=%08X/%08X mission=%08X/%08X title='%s' have_local=%d",
               g_host_adv.raw_key.v[0], g_host_adv.raw_key.v[2], g_host_adv.mission.v[0], g_host_adv.mission.v[2],
               g_host_adv.title.c_str(), (int)g_host_adv.have_local);
    }
}

static void dispatch_run_message(uint8_t from, uint8_t kind, net::Reader& r)
{
    if (!shared_enabled() || !in_scenario())
        return;
    void* pm = nullptr;
    int32_t state = -1, act = -1, completed = -1;
    if (!play_info(pm, state, act, completed))
        return;
    wire::Key3 m = current_mission();
    const uint8_t me = my_id();
    const uint8_t ldr = run_leader_peer();

    switch (kind) {
    case wire::adventure::K_HELLO: {
        wire::adventure::Hello msg;
        if (!is_run_leader() || from == me || !msg.read(r) || msg.hdr.mission != m)
            return;
        host_ensure_run(pm, act, state);
        if (!g_host_journal.active())
            return;

        bool new_visitor = g_visitors.welcome(from, msg.visitor_id);

        wire::adventure::Welcome w;
        w.hdr = {g_host_journal.mission, g_host_journal.run_id};
        w.visitor_id = msg.visitor_id;
        w.act = g_host_journal.current_act;
        w.state = state >= 0 ? (uint32_t)state : 0u;
        w.seq = g_host_journal.next_seq;
        send_to_peer(from, wire::adventure::K_WELCOME,
                     WithBringHolds{w, g_kind6_holds, w.act, &g_host_journal.visited}, true);

        uint32_t since = (msg.hdr.run_id == g_host_journal.run_id && !new_visitor) ? msg.last_seq : 0u;
        auto replay = g_host_journal.entries_after(since, GuestJournal::kMaxPending);
        for (const auto& e : replay)
            send_journal_entry(from, e, false);
        refresh_party_active_members();
        leader_broadcast_party_lives(from);
        if (g_hud_dialog_sync_fix && play_full_enabled() && is_live_play(state) && pm && skg::readable(pm, 0xC4)) {
            send_leader_timer_sync(pm, from, true);
        } else if (play_full_enabled() && g_leader_speed_idx != 0) {
            ext::TimeSync ts;
            ts.hdr = {g_host_journal.mission, g_host_journal.run_id};
            ts.op = ext::TIME_SPEED;
            ts.value = (int32_t)g_leader_speed_idx;
            send_to_peer_u8(from, ext::K_TIME_SYNC, ts, true);
        }
        if (!replay.empty() || new_visitor)
            H->log(M, SK_INFO, "adventure: leader(%u) welcomed peer %u (run=%08X act=%u state=%u replayed=%zu entries)",
                   me, from, g_host_journal.run_id, w.act, w.state, replay.size());
        break;
    }
    case wire::adventure::K_WELCOME: {
        wire::adventure::Welcome msg;
        if (!is_run_follower() || from != ldr || !msg.read(r) || msg.hdr.mission != m)
            return;
        if (g_guest_finished_run != 0 && msg.hdr.run_id == g_guest_finished_run &&
            (msg.state == 5 || msg.state == 6))
            return;
        bool is_new = g_guest_journal.on_welcome(msg.hdr.mission, msg.hdr.run_id, msg.act, msg.state, msg.seq,
                                                 msg.visitor_id != 0 && msg.visitor_id == g_visitor_nonce);
        if (g_guest_journal.shared_holds.read_tail(r))
            g_guest_journal.visited_objects.read_tail(r);
        if (is_new) {
            g_guest_finished_run = 0;
            bool av_dead = false;
            if (void* av = game::avatar())
                av_dead = game::is_dead(av);
            bool need_restart = should_guest_restart_for_new_run(state, av_dead, act, completed, msg.act);
            // BUG-2016: on mid-run leader handoff (no RestartPlayMode), preserve downed/lives state.
            const bool preserve_lives = play_full_enabled() && !need_restart && (state == 3 || state == 4);
            reset_guest_run_state(pm, false, preserve_lives);
            if (H)
                H->log(M, SK_INFO,
                       "adventure: follower joined leader(%u) run %08X (act=%u state=%u seq=%u local_st=%d act=%d comp=%d dead=%d restart=%d)",
                       from, msg.hdr.run_id, msg.act, msg.state, msg.seq, state, act, completed, (int)av_dead, (int)need_restart);
            if (need_restart)
                queue_guest_restart_play_mode(msg.hdr.run_id);
        }
        break;
    }
    case wire::adventure::K_PROPOSE: {
        wire::adventure::Propose msg;
        if (!is_run_leader() || from == me || !msg.read(r) || !g_host_journal.active())
            return;
        if (msg.hdr.mission != g_host_journal.mission || msg.hdr.run_id != g_host_journal.run_id)
            return;
        if (!is_live_play(state) || act < 0 || msg.goal.act != (uint32_t)act)
            return;
        FlushBringHolds flush{state};
        if (msg.goal.kind == kGoalKindBring)
            g_kind6_holds.add_hold(msg.goal.act, msg.goal.slot, from, msg.goal.required);
        if (const JournalEntry* e = g_host_journal.commit_goal(msg.goal)) {
            g_goals_sent++;
            AdvNativeJob job;
            job.kind = AdvJobKind::CreditGoal;
            job.run_id = g_host_journal.run_id;
            job.goal = e->goal;
            queue_adv_job(std::move(job));
            send_journal_entry(0, *e, true);
            H->log(M, SK_INFO, "adventure: leader accepted peer %u goal act=%u slot=%u count=%u (seq=%u)",
                   from, e->goal.act, e->goal.slot, e->goal.count, e->seq);
        }
        break;
    }
    case ext::K_PROPOSE_DELTA: {
        ext::ProposeDelta msg;
        if (!is_run_leader() || from == me || !play_full_enabled() || !msg.read(r) || !g_host_journal.active())
            return;
        if (msg.hdr.mission != g_host_journal.mission || msg.hdr.run_id != g_host_journal.run_id)
            return;
        if (!is_live_play(state) || act < 0 || msg.goal.act != (uint32_t)act)
            return;
        FlushBringHolds flush{state};
        if (msg.goal.kind == kGoalKindBring) {
            if (msg.delta > 0) {
                g_kind6_holds.add_hold(msg.goal.act, msg.goal.slot, from, msg.goal.required);
            } else if (!g_kind6_holds.remove_hold(msg.goal.act, msg.goal.slot, from, msg.goal.required)) {
                return;
            }
        }
        if (const JournalEntry* e = g_host_journal.commit_goal_delta(msg.goal, msg.delta)) {
            AdvNativeJob job;
            job.run_id = g_host_journal.run_id;
            job.goal = e->goal;
            if (e->kind == EntryKind::GoalUncredit) {
                g_uncredits_sent++;
                job.kind = AdvJobKind::UncreditGoal;
            } else {
                g_goals_sent++;
                job.kind = AdvJobKind::CreditGoal;
            }
            queue_adv_job(std::move(job));
            send_journal_entry(0, *e, true);
            H->log(M, SK_INFO, "adventure: leader accepted peer %u goal delta %+d act=%u slot=%u count=%u (seq=%u)",
                   from, (int)msg.delta, e->goal.act, e->goal.slot, e->goal.count, e->seq);
        }
        break;
    }
    case wire::adventure::K_COMMIT: {
        wire::adventure::Commit msg;
        if (!is_run_follower() || from != ldr || !msg.read(r))
            return;
        if (msg.hdr.mission != m || msg.hdr.run_id != g_guest_journal.run_id)
            return;
        g_guest_journal.host_state = 3;
        g_guest_journal.host_act = std::max(g_guest_journal.host_act, msg.goal.act);
        JournalEntry e;
        e.seq = msg.seq;
        e.kind = EntryKind::Goal;
        e.goal = msg.goal;
        if (e.goal.kind == kGoalKindBring) {
            if (g_guest_journal.shared_holds.read_tail(r))
                g_guest_journal.visited_objects.read_tail(r);
        }
        g_guest_journal.enqueue(e);
        break;
    }
    case ext::K_UNCREDIT: {
        ext::Uncredit msg;
        if (!is_run_follower() || from != ldr || !play_full_enabled() || !msg.read(r))
            return;
        if (msg.hdr.mission != m || msg.hdr.run_id != g_guest_journal.run_id)
            return;
        JournalEntry e;
        e.seq = msg.seq;
        e.kind = EntryKind::GoalUncredit;
        e.goal = msg.goal;
        if (e.goal.kind == kGoalKindBring) {
            if (g_guest_journal.shared_holds.read_tail(r))
                g_guest_journal.visited_objects.read_tail(r);
        }
        g_guest_journal.enqueue(e);
        break;
    }
    case wire::adventure::K_ACT: {
        wire::adventure::ActChange msg;
        if (!is_run_follower() || from != ldr || !msg.read(r))
            return;
        if (msg.hdr.mission != m || msg.hdr.run_id != g_guest_journal.run_id)
            return;
        g_guest_journal.host_state = 3;
        g_guest_journal.host_act = std::max(g_guest_journal.host_act, msg.act);
        JournalEntry e;
        e.seq = msg.seq;
        e.kind = EntryKind::Act;
        e.act = msg.act;
        g_guest_journal.enqueue(e);
        break;
    }
    case wire::adventure::K_OUTCOME: {
        wire::adventure::Outcome msg;
        if (!is_run_follower() || from != ldr || !msg.read(r))
            return;
        if (msg.hdr.mission != m || msg.hdr.run_id != g_guest_journal.run_id)
            return;
        if (g_hud_dialog_sync_fix) {
            OutcomeFailDetail detail;
            read_outcome_fail_tail(r, msg.state, detail);
            g_guest_outcome_fail_reason = detail.fail_reason;
            g_guest_has_fail_reason = detail.has_reason;
            g_guest_outcome_fail_goal_slot = detail.has_goal ? detail.goal_slot : -1;
            g_guest_outcome_fail_goal_type = detail.goal_type;
        } else {
            g_guest_outcome_fail_reason = 0;
            g_guest_has_fail_reason = false;
            g_guest_outcome_fail_goal_slot = -1;
            g_guest_outcome_fail_goal_type = 0;
        }
        g_guest_journal.host_state = msg.state;
        JournalEntry e;
        e.seq = msg.seq;
        e.kind = EntryKind::Outcome;
        e.outcome_state = msg.state;
        g_guest_journal.enqueue(e);
        break;
    }
    case wire::adventure::K_DEATH: {
        DeathWithAct death;
        const auto& msg = death.base;
        if (!death.read(r) || msg.hdr.mission != m)
            return;
        if (is_run_leader() && from != me && g_host_journal.active() && msg.hdr.run_id == g_host_journal.run_id) {
            if (const JournalEntry* e = g_host_journal.commit_death(msg.object_id, msg.deaths)) {
                AdvNativeJob job;
                job.kind = AdvJobKind::KillBuilding;
                job.run_id = g_host_journal.run_id;
                job.obj_id = e->object_id;
                job.deaths = e->deaths;
                queue_adv_job(std::move(job));
                send_journal_entry(0, *e, true);
            }
        } else if (is_run_follower() && from == ldr && msg.hdr.run_id == g_guest_journal.run_id) {
            JournalEntry e;
            e.seq = msg.seq;
            e.kind = EntryKind::Death;
            e.act = death.act;
            e.object_id = msg.object_id;
            e.deaths = msg.deaths;
            g_guest_journal.enqueue(e);
        }
        break;
    }
    case ext::K_DEATH_DELTA: {
        ext::DeathDelta msg;
        if (!is_run_leader() || from == me || !play_full_enabled() || !msg.read(r) || !g_host_journal.active())
            return;
        if (msg.hdr.mission != g_host_journal.mission || msg.hdr.run_id != g_host_journal.run_id)
            return;
        if (const JournalEntry* e = g_host_journal.commit_death_delta(msg.object_id, msg.delta)) {
            AdvNativeJob job;
            job.kind = AdvJobKind::KillBuilding;
            job.run_id = g_host_journal.run_id;
            job.obj_id = e->object_id;
            job.deaths = e->deaths;
            queue_adv_job(std::move(job));
            send_journal_entry(0, *e, true);
        }
        break;
    }
    case ext::K_PROP_EVENT: {
        ext::PropEvent ev;
        if (!play_full_enabled() || !scenario_active_play() || !ev.read(r) || ev.hdr.mission != m ||
            !is_live_play(state) || !valid_prop_event(ev))
            return;
        wire::adventure::RunHeader hdr;
        if (!active_run_hdr(hdr) || ev.hdr.run_id != hdr.run_id)
            return;
        if (is_run_leader() && from != me) {
            if (!peer_in_our_scenario(from, m))
                return;
            ev.actor_id = from;
            broadcast_adv_u8(ext::K_PROP_EVENT, ev, true, from);
            AdvNativeJob job;
            job.kind = AdvJobKind::PropEvent;
            job.run_id = hdr.run_id;
            job.prop = std::move(ev);
            queue_adv_job(std::move(job));
        } else if (is_run_follower() && from == ldr) {
            if (!peer_in_session(from))
                return;
            if (ev.actor_id != 0xFFu && !peer_in_session(ev.actor_id))
                return;
            if (!is_self_echo(me, ev.actor_id)) {
                AdvNativeJob job;
                job.kind = AdvJobKind::PropEvent;
                job.run_id = hdr.run_id;
                job.prop = std::move(ev);
                queue_adv_job(std::move(job));
            }
        }
        break;
    }
    case ext::K_ABILITY_FX: {
        ext::AbilityFx fx;
        if (!play_full_enabled() || !read_ability_fx_ext(r, fx) || fx.hdr.mission != m || !is_live_play(state))
            return;
        wire::adventure::RunHeader hdr;
        if (!active_run_hdr(hdr) || fx.hdr.run_id != hdr.run_id)
            return;
        if (is_run_leader() && from != me) {
            if (fx.op == ext::AB_ALLY_HEAL || fx.op == ext::AB_SOCIAL_SUCCESS ||
                fx.op == ext::AB_POSSE_RECRUIT || fx.op == ext::AB_POSSE_DISMISS || fx.op == ext::AB_CHARM ||
                fx.op == kAbTalkBubble)
                broadcast_adv_u8(ext::K_ABILITY_FX, fx, true, from);
            AdvNativeJob job;
            job.kind = AdvJobKind::AbilityFx;
            job.run_id = hdr.run_id;
            job.ability = std::move(fx);
            job.ability_from = from;
            queue_adv_job(std::move(job));
        } else if (is_run_follower() && from == ldr) {
            AdvNativeJob job;
            job.kind = AdvJobKind::AbilityFx;
            job.run_id = hdr.run_id;
            job.ability = std::move(fx);
            job.ability_from = from;
            queue_adv_job(std::move(job));
        }
        break;
    }
    case ext::K_TIME_SYNC: {
        ext::TimeSync ts;
        if (!play_full_enabled() || !ts.read(r) || ts.hdr.mission != m)
            return;
        wire::adventure::RunHeader hdr;
        if (!active_run_hdr(hdr) || ts.hdr.run_id != hdr.run_id)
            return;
        if (is_run_leader() && from != me) {
            // BUG-1816 (GD-63): Only the Run Leader controls adventure speed (1x/2x/3x) and pause/resume.
            if (!should_accept_time_sync(false, ts.op)) {
                if (ts.op == ext::TIME_SPEED && ts.value != g_leader_speed_idx) {
                    ext::TimeSync snap;
                    snap.hdr = hdr;
                    snap.op = ext::TIME_SPEED;
                    snap.value = (int32_t)g_leader_speed_idx;
                    send_to_peer_u8(from, ext::K_TIME_SYNC, snap, true);
                }
                return;
            }
        } else if (is_run_follower() && from == ldr) {
            bool has_timers = g_hud_dialog_sync_fix && ts.op == ext::TIME_SPEED && r.left() >= 8;
            int32_t act_ms = 0, elap_ms = 0;
            if (has_timers) {
                act_ms = (int32_t)r.u32();
                elap_ms = (int32_t)r.u32();
            }
            if (should_accept_time_sync(true, ts.op)) {
                AdvNativeJob job;
                job.kind = AdvJobKind::TimeSync;
                job.run_id = hdr.run_id;
                job.time_sync = ts;
                job.time_sync_from = from;
                queue_adv_job(std::move(job));
            }
            if (has_timers && state == 3 && g_guest_journal.outcome_applied == 0) {
                AdvNativeJob job;
                job.kind = AdvJobKind::SyncTimers;
                job.run_id = hdr.run_id;
                job.act_timer_ms = act_ms;
                job.elapsed_ms = elap_ms;
                queue_adv_job(std::move(job));
                g_timer_syncs_rx++;
            }
        }
        break;
    }
    case ext::K_PARTY_LIVES: {
        ext::PartyLifeMsg pl;
        if (!play_full_enabled() || !pl.read(r) || pl.hdr.mission != m)
            return;
        wire::adventure::RunHeader hdr;
        if (!active_run_hdr(hdr) || pl.hdr.run_id != hdr.run_id)
            return;
        if (is_run_leader() && from != me && is_live_play(state)) {
            refresh_party_active_members();
            if (pl.op == ext::LIFE_DOWNED) {
                g_party_lives.set_downed(from, true);
                leader_broadcast_party_lives();
                if (g_party_lives.should_fail_mission()) {
                    bool ool = g_party_lives.exhausted || (g_party_lives.lives_remaining == 0 && g_party_lives.all_downed());
                    trigger_leader_mission_fail(ool ? "out of shared lives" : "all captains downed", ool);
                } else if (C.feed) {
                    C.feed(peer_display_name(from) +
                           i18n::tr(" is downed! Move nearby to revive"));
                }
            } else if (pl.op == ext::LIFE_REVIVED) {
                g_party_lives.set_downed(from, false);
                leader_broadcast_party_lives();
            } else if (pl.op == ext::LIFE_RESPAWNED) {
                if (!g_party_lives.is_downed(from))
                    return;
                bool ok = g_party_lives.consume_life();
                if (ok)
                    g_party_lives.set_downed(from, false);
                leader_broadcast_party_lives();
                if (!ok)
                    trigger_leader_mission_fail("out of shared lives", true);
            } else if (pl.op == ext::LIFE_OUT_OF_LIVES) {
                // BUG-2015: ignore client-sent LIFE_OUT_OF_LIVES from non-leaders; only the leader decides
                // mission wipe authoritatively via consume_life() / should_fail_mission().
                return;
            }
        } else if (is_run_follower() && from == ldr && pl.op == ext::LIFE_STATE) {
            uint8_t prev_downed = g_party_lives.downed_mask;
            g_party_lives.lives_remaining = pl.lives_remaining;
            g_party_lives.downed_mask = pl.downed_mask;
            g_guest_respawn.lives_remaining = pl.lives_remaining;
            if (C.feed) {
                uint8_t newly_downed = (uint8_t)(pl.downed_mask & (uint8_t)~prev_downed);
                for (uint8_t pid = 0; pid < PartyLivesState::kMaxPlayers; pid++) {
                    if (pid != me && (newly_downed & (1u << pid))) {
                        C.feed(peer_display_name(pid) +
                               i18n::tr(" is downed! Move nearby to revive"));
                    }
                }
            }
        }
        break;
    }
    case ext::K_VEHICLES: {
        ext::VehicleBatch batch;
        if (!play_full_enabled() || !is_run_follower() || from != ldr || !batch.read(r))
            return;
        if (batch.hdr.mission != m || batch.hdr.run_id != g_guest_journal.run_id || !is_live_play(state))
            return;
        // PRB-08: Defer vehicle SetPosition/SetOrientation/HP updates outside D3D9 Present via g_adv_jobs.
        AdvNativeJob job;
        job.kind = AdvJobKind::SyncVehicles;
        job.run_id = g_guest_journal.run_id;
        job.vehicles.merge(batch);
        queue_adv_job(std::move(job));
        break;
    }
    case wire::adventure::K_HIT: {
        wire::adventure::Hit msg;
        if (!is_run_leader() || from == me || !host_actors_enabled() || !g_hit_forward_fix || !msg.read(r))
            return;
        if (!std::isfinite(msg.damage) || msg.damage <= 0.f)
            return;
        if (!g_host_journal.active() || msg.hdr.mission != g_host_journal.mission ||
            msg.hdr.run_id != g_host_journal.run_id || !is_live_play(state))
            return;

        void* av = game::avatar();
        void* av_herd = av ? game::herd_of(av) : nullptr;
        struct Find {
            uint32_t host_key;
            int32_t class_id;
            void* av;
            void* av_herd;
            void* target;
        } find{msg.host_key, msg.class_id, av, av_herd, nullptr};
        game::for_each_object(
            [](void* obj, uint32_t noun, void* u) {
                auto* f = static_cast<Find*>(u);
                if (noun != kCreatureNoun || game::object_serial(obj) != f->host_key)
                    return true;
                uint32_t mh = 0;
                int32_t cls = -1;
                if (!is_scenario_creature(obj, f->av, f->av_herd, mh, cls) || cls != f->class_id)
                    return true;
                f->target = obj;
                return false;
            },
            &find);
        if (!find.target || game::is_dead(find.target))
            return;

        // SGA-05 + SGA-22 + PRB-08: Route Follower hits through g_adv_jobs (outside Present, held FIFO-intact on Esc state == 4).
        AdvNativeJob job;
        job.kind = AdvJobKind::ApplyHit;
        job.run_id = g_host_journal.run_id;
        job.target_ref = game::live_ref(find.target, kCreatureNoun);
        job.hit_from_peer = from;
        job.hit_damage = msg.damage;
        job.hit_dmg_type = msg.dmg_type;
        job.hit_from_poison = false;
        queue_adv_job(std::move(job));
        break;
    }
    case wire::adventure::K_ACTORS: {
        wire::adventure::ActorBatch batch;
        if (!is_run_follower() || from != ldr || !host_actors_enabled() || !batch.read(r))
            return;
        if (batch.hdr.mission != m || batch.hdr.run_id != g_guest_journal.run_id || !is_live_play(state))
            return;

        double now = H ? H->time_seconds() : g_now;
        g_pairing.note_stream_rx(now);
        g_actor_batches_rx++;

        std::vector<LocalCandidate> cands;
        std::unordered_map<uint32_t, game::LiveRef> refs;
        bool gathered = false;

        bool any_unpaired = false;
        for (const auto& s : batch.actors) {
            if (!g_pairing.local_for_host(s.host_key)) {
                any_unpaired = true;
                break;
            }
        }
        if (any_unpaired) {
            gather_local_candidates(cands, refs);
            gathered = true;
            std::vector<HostCandidate> hosts;
            hosts.reserve(batch.actors.size());
            for (const auto& s : batch.actors) {
                if (!g_pairing.local_for_host(s.host_key))
                    hosts.push_back({s.host_key, s.marker_hash, s.class_id, {s.pos[0], s.pos[1], s.pos[2]}});
            }
            g_pairing.pair_batch(hosts, cands, kPairMaxDist, kPairFallbackDist);
        }

        for (const auto& s : batch.actors) {
            uint32_t lid = g_pairing.local_for_host(s.host_key);
            if (!lid) {
                g_unpaired_hosts.note_unpaired(s, batch.time_ms, now);
                continue;
            }
            g_unpaired_hosts.mark_paired(s.host_key);

            game::LiveRef ref;
            auto dit = g_driven.find(s.host_key);
            if (dit == g_driven.end() || !game::alive(dit->second.ref)) {
                if (!gathered) {
                    gather_local_candidates(cands, refs);
                    gathered = true;
                }
                auto rit = refs.find(lid);
                if (rit != refs.end())
                    ref = rit->second;
            }
            seed_driven_actor(s.host_key, s.marker_hash, s.class_id, ref, s.pos, s.rot, s.vel, s.hp, s.max_hp,
                              s.flags, batch.time_ms, now);
        }
        break;
    }
    case ext::K_MIRROR_FX: {
        ext::ScenarioMirrorFx msg;
        if (!host_actors_enabled() || !is_run_follower() || from != ldr || from == me || !msg.read(r))
            return;
        if (msg.hdr.mission != m || msg.hdr.run_id != g_guest_journal.run_id)
            return;
        if (!fx_accept_from(from))
            return;
        if (g_fx_recv) {
            net::Reader inner(msg.body.data(), msg.body.size());
            g_fx_recv(from, inner);
        }
        break;
    }
    case wire::adventure::K_ACTOR_ANIMS: {
        wire::adventure::ActorAnimBatch batch;
        if (!is_run_follower() || from != ldr || !host_actors_enabled() || !batch.read(r))
            return;
        if (batch.hdr.mission != m || batch.hdr.run_id != g_guest_journal.run_id || !is_live_play(state))
            return;
        // PRB-08: Defer play_behaviour_anim outside D3D9 Present via g_adv_jobs with LiveRef + run_id.
        std::vector<DeferredActorAnim> anims;
        anims.reserve(batch.anims.size());
        for (const auto& e : batch.anims) {
            auto dit = g_driven.find(e.host_key);
            if (dit == g_driven.end() || !dit->second.ref)
                continue;
            anims.push_back({dit->second.ref, e.anim, e.how, e.a, e.b});
        }
        if (!anims.empty()) {
            AdvNativeJob job;
            job.kind = AdvJobKind::PlayActorAnim;
            job.run_id = g_guest_journal.run_id;
            job.actor_anims = std::move(anims);
            queue_adv_job(std::move(job));
        }
        break;
    }
    }
}

static void apply_leader_info(const ext::LeaderInfo& info)
{
    if (!in_scenario() || current_mission() != info.mission)
        return;
    bool was_leader = is_run_leader();
    uint8_t prev_ldr = g_leader_id;
    g_leader_id = info.leader_id;
    g_election_member_count = info.active_count;
    void* pm = nullptr;
    int32_t state = -1, act = -1, completed = -1;
    if (play_info(pm, state, act, completed)) {
        const bool preserve_lives = play_full_enabled() && (state == 3 || state == 4);
        if (!was_leader && is_run_leader()) {
            // BUG-2016: preserve shared party lives and local downed/respawn state across mid-run leader handoff.
            const PartyLivesState saved_lives = g_party_lives;
            const GuestRespawnState saved_respawn = g_guest_respawn;
            const uint32_t old_guest_run = g_guest_journal.run_id;
            auto saved_holds = g_guest_journal.take_handoff_holds(info.mission, preserve_lives);
            auto saved_collect = g_guest_journal.take_handoff_collect(info.mission, preserve_lives);
            auto saved_visited = g_guest_journal.take_handoff_visited(info.mission, preserve_lives);
            if (preserve_lives && old_guest_run != 0)
                merge_queued_collect_jobs(saved_collect, g_adv_jobs, old_guest_run);
            reset_guest_run_state(pm, true, preserve_lives);
            host_ensure_run(pm, act >= 0 ? act : 0, state >= 0 ? state : 0);
            if (preserve_lives) {
                g_kind6_holds = std::move(saved_holds);
                g_host_journal.adopt_visited(saved_visited);
                g_party_lives = saved_lives;
                g_guest_respawn = saved_respawn;
                g_guest_respawn.lives_remaining = g_party_lives.lives_remaining;
                refresh_party_active_members();
                if (g_guest_respawn.downed)
                    g_party_lives.set_downed(my_id(), true);
            }
            const bool departed = info.apply_departure(my_id(), g_host_journal.mission, g_visitors);
            auto welcome = [state] { host_broadcast_welcome(state >= 0 ? state : 0); };
            auto restore = [](const JournalEntry& e) {
                AdvNativeJob job;
                job.kind = AdvJobKind::RestoreGoal;
                job.run_id = g_host_journal.run_id;
                job.goal = e.goal;
                queue_adv_job(std::move(job));
                send_journal_entry(0, e, true);
            };
            g_host_journal.adopt_bring(g_kind6_holds, departed ? info.departed_peer : kNoLeader, welcome, restore);
            if (preserve_lives && pm && act >= 0 && (uint32_t)act <= wire::adventure::kMaxAct) {
                uint32_t slot_count = 0;
                (void)goal_slot_ptr(pm, 0, &slot_count);
                uint32_t limit = std::min<uint32_t>(slot_count, wire::adventure::kMaxGoalSlot + 1u);
                for (uint32_t slot = 0; slot < limit; ++slot) {
                    wire::adventure::GoalData gd;
                    if (uint8_t* gp = goal_slot_ptr(pm, slot); gp && read_goal_row(pm, gp, (uint32_t)act, gd))
                        merge_native_collect_goal(saved_collect, gd);
                }
            }
            auto native_count_of = [pm](uint32_t gact, uint32_t gslot) -> uint32_t {
                if (pm && gact == g_host_journal.current_act) {
                    if (uint8_t* gp = goal_slot_ptr(pm, gslot))
                        return std::min((uint32_t)std::max(0, skg::field<int32_t>(gp, 0x04)),
                                        wire::adventure::kMaxGoalCount);
                }
                return 0u;
            };
            auto publish_collect = [](const JournalEntry& e) { send_journal_entry(0, e, true); };
            auto restore_collect = [](const wire::adventure::GoalData& g) {
                AdvNativeJob job;
                job.kind = AdvJobKind::RestoreGoal;
                job.run_id = g_host_journal.run_id;
                job.goal = g;
                queue_adv_job(std::move(job));
            };
            g_host_journal.adopt_collect(saved_collect, native_count_of, publish_collect, restore_collect);
            // Process any remaining drops before a possible party wipe seals the journal.
            if (departed)
                on_run_leave(info.departed_peer);
            if (preserve_lives) {
                if (!departed)
                    leader_broadcast_party_lives();
                if (state == 3 && g_party_lives.should_fail_mission()) {
                    bool ool = g_party_lives.exhausted ||
                               (g_party_lives.lives_remaining == 0 && g_party_lives.all_downed());
                    trigger_leader_mission_fail(ool ? "out of shared lives" : "all captains downed", ool);
                }
            }
            if (H)
                H->log(M, SK_INFO, "adventure: peer %u elected as mission leader (members=%u)",
                       my_id(), (unsigned)info.active_count);
        } else if (was_leader && !is_run_leader()) {
            g_host_journal.reset();
            g_visitors.reset();
            reset_guest_run_state(pm, true, preserve_lives);
            send_guest_hello(info.mission, H ? H->time_seconds() : g_now);
        } else if (is_run_follower() && prev_ldr != g_leader_id) {
            reset_guest_run_state(pm, true, preserve_lives);
            send_guest_hello(info.mission, H ? H->time_seconds() : g_now);
            if (H)
                H->log(M, SK_INFO, "adventure: follower switched to new mission leader %u", (unsigned)g_leader_id);
        }
    }
    if (info.apply_departure(my_id(), g_host_journal.mission, g_visitors))
        on_run_leave(info.departed_peer);
}

void on_message(uint8_t from, net::Reader& r)
{
    if (!connected())
        return;
    uint8_t kind = r.u8();
    if (!r.ok())
        return;
    if (kind == wire::adventure::K_HOST_ADV) {
        handle_host_adv(from, r);
        return;
    }
    // BUG-1653: Presence, Leader Election, & Guest-to-Guest Relay work even when Host is outside kScenario!
    if (kind == ext::K_PRESENCE) {
        ext::Presence msg;
        if (!is_host() || from == 0 || !g_guest_leader_fix || !msg.read(r))
            return;
        const wire::Key3 next = msg.active ? msg.mission : wire::Key3{};
        const auto change = g_visitors.presence(g_host_election, from, next, g_host_journal.mission);
        if (change.left_run)
            on_run_leave(from);
        if (!PeerElection::is_empty_key(change.previous))
            host_broadcast_leader_for(change.previous, from);
        if (!PeerElection::is_empty_key(next))
            host_broadcast_leader_for(next);
        host_relay_guest_invite(from, msg);
        return;
    }
    if (kind == ext::K_LEADER_INFO) {
        ext::LeaderInfo info;
        if (!is_guest() || from != 0 || !g_guest_leader_fix || !info.read(r))
            return;
        g_seen_v087_leader = true;
        apply_leader_info(info);
        return;
    }
    if (kind == ext::K_RELAY) {
        ext::RelayEnvelope env;
        if (!g_guest_leader_fix || !env.read(r))
            return;
        if (is_host() && from != 0) {
            env.orig_sender = from;
            wire::Key3 m;
            if (!g_host_election.group_of(from, m) || PeerElection::is_empty_key(m))
                return;
            if (env.inner_kind == ext::K_MIRROR_FX && g_host_election.leader_of(m) != from)
                return;
            bool rel = (env.reliable != 0);
            if (env.target_peer == 0xFF) {
                for (uint8_t pid : g_host_election.members_of(m)) {
                    if (pid != 0 && pid != from && peer_reads_adv(pid))
                        send_direct(pid, ext::K_RELAY, env, rel);
                }
                if (g_host_election.has_member(m, 0) && g_host_election.leader_of(m) == from) {
                    net::Reader inner(env.payload.data(), env.payload.size());
                    dispatch_run_message(from, env.inner_kind, inner);
                }
            } else if (env.inner_kind != ext::K_MIRROR_FX && env.target_peer != 0 && env.target_peer != from &&
                       peer_reads_adv(env.target_peer) && g_host_election.has_member(m, env.target_peer)) {
                send_direct(env.target_peer, ext::K_RELAY, env, rel);
            }
            return;
        }
        if (is_guest() && from == 0) {
            if (env.orig_sender == my_id())
                return;
            net::Reader inner(env.payload.data(), env.payload.size());
            dispatch_run_message(env.orig_sender, env.inner_kind, inner);
            return;
        }
        return;
    }

    dispatch_run_message(from, kind, r);
}

// ---------------- Cross-Module Hooks ----------------
void fx_set_recv(FxRecvFn fn) { g_fx_recv = fn; }

bool fx_is_leader() { return connected() && in_scenario() && is_run_leader(); }

uint32_t fx_run_id()
{
    if (!connected() || !in_scenario())
        return 0u;
    return is_run_leader() ? g_host_journal.run_id : g_guest_journal.run_id;
}

wire::Key3 fx_mission()
{
    if (!connected() || !in_scenario())
        return {};
    return current_mission();
}

bool fx_accept_from(uint8_t from)
{
    if (!connected() || !in_scenario() || !host_actors_enabled() || !is_run_follower())
        return false;
    if (from == my_id() || from != run_leader_peer() || !peer_in_session(from))
        return false;
    if (g_guest_journal.run_id == 0 || g_visitors.departed.count(from) != 0)
        return false;
    wire::Key3 m = current_mission();
    if (PeerElection::is_empty_key(m) || g_guest_journal.mission != m)
        return false;
    if (is_host() && g_guest_leader_fix)
        return g_host_election.has_member(m, from) && g_host_election.leader_of(m) == from;
    return true;
}

bool fx_broadcast(const std::vector<uint8_t>& body, bool reliable)
{
    if (!connected() || !in_scenario() || !host_actors_enabled() || !is_run_leader())
        return false;
    if (!g_host_journal.active() || body.size() < ext::ScenarioMirrorFx::kMinBody ||
        body.size() > ext::ScenarioMirrorFx::kMaxBody)
        return false;
    if (!any_guest_reads_adv())
        return false;
    ext::ScenarioMirrorFx msg;
    msg.hdr = {g_host_journal.mission, g_host_journal.run_id};
    msg.body = body;
    if (is_host()) {
        bool sent = false;
        for (const auto& p : C.sess->players()) {
            if (p.id == 0 || !peer_reads_adv(p.id) || !peer_in_our_scenario(p.id, g_host_journal.mission))
                continue;
            send_direct(p.id, ext::K_MIRROR_FX, msg, reliable);
            sent = true;
        }
        return sent;
    }
    if (!g_guest_leader_fix || !can_send_adv())
        return false;
    broadcast_adv_u8(ext::K_MIRROR_FX, msg, reliable);
    return true;
}

bool fx_ident(void* c, uint16_t& id)
{
    id = 0;
    if (!c || !connected() || !in_scenario() || !host_actors_enabled())
        return false;
    void* av = game::avatar();
    void* av_herd = game::avatar_herd();
    uint32_t mh = 0;
    int32_t cls = -1;
    if (!is_scenario_creature(c, av, av_herd, mh, cls))
        return false;
    uint32_t ser = game::object_serial(c);
    if (!ser)
        return false;
    uint32_t full = is_run_leader() ? ser : g_pairing.host_for_local(ser);
    if (!full)
        return false;
    id = (uint16_t)(full & 0xFFFFu);
    return id != 0;
}

void* fx_mirror(uint16_t id)
{
    if (!id || !connected() || !in_scenario() || !host_actors_enabled())
        return nullptr;
    if (is_run_follower()) {
        for (const auto& kv : g_driven) {
            if ((uint16_t)(kv.first & 0xFFFFu) == id)
                return game::live(kv.second.ref);
        }
        return nullptr;
    }
    // Leader: match low 16 bits of scenario creature serial (matching fx_ident's 16-bit ID, BUG-1740).
    void* av = game::avatar();
    void* av_herd = game::avatar_herd();
    struct Q {
        uint16_t id;
        void* av;
        void* av_herd;
        void* found;
    } q{id, av, av_herd, nullptr};
    game::for_each_object(
        [](void* obj, uint32_t noun, void* u) {
            auto* q = static_cast<Q*>(u);
            if (noun != kCreatureNoun)
                return true;
            uint32_t mh = 0;
            int32_t cls = -1;
            if (!is_scenario_creature(obj, q->av, q->av_herd, mh, cls))
                return true;
            uint32_t ser = game::object_serial(obj);
            if (ser && (uint16_t)(ser & 0xFFFFu) == q->id) {
                q->found = obj;
                return false;
            }
            return true;
        },
        &q);
    return q.found;
}

void on_behaviour_anim(void* c, uint32_t anim, int how, int a, int b)
{
    if (!c || anim == 0 || how < 0 || how > 2)
        return;
    if (!is_run_leader() || !host_actors_enabled() || !connected() || !in_scenario() || !g_host_journal.active())
        return;
    if (!any_guest_reads_adv() || game::is_dead(c))
        return;
    void* av = game::avatar();
    void* av_herd = game::avatar_herd();
    uint32_t mh = 0;
    int32_t cls = -1;
    if (!is_scenario_creature(c, av, av_herd, mh, cls))
        return;
    uint32_t hk = game::object_serial(c);
    if (!hk || g_adv_anim_out.size() >= 128)
        return;
    g_adv_anim_out.push_back({hk, anim, (uint8_t)how, (uint8_t)(a & 0xFF), (int32_t)b});
}

static void host_flush_actor_anims(int32_t state)
{
    if (g_adv_anim_out.empty())
        return;
    if (is_run_leader() && host_actors_enabled() && is_live_play(state) && g_host_journal.active() &&
        any_guest_reads_adv()) {
        wire::adventure::RunHeader hdr{g_host_journal.mission, g_host_journal.run_id};
        for (size_t i = 0; i < g_adv_anim_out.size(); i += wire::adventure::kMaxActorAnimsPerBatch) {
            wire::adventure::ActorAnimBatch batch;
            batch.hdr = hdr;
            size_t end = std::min(g_adv_anim_out.size(), i + (size_t)wire::adventure::kMaxActorAnimsPerBatch);
            batch.anims.assign(g_adv_anim_out.begin() + (ptrdiff_t)i, g_adv_anim_out.begin() + (ptrdiff_t)end);
            broadcast_adv(wire::adventure::K_ACTOR_ANIMS, batch, false);
        }
    }
    g_adv_anim_out.clear();
}

bool should_skip_ai(void* creature)
{
    if (!creature || !is_run_follower() || !host_actors_enabled() || !connected() || !in_scenario())
        return false;
    if (g_guest_journal.run_id == 0 || !g_pairing.stream_active(g_now))
        return false;
    uint32_t ser = game::object_serial(creature);
    return ser != 0 && g_pairing.is_local_paired(ser);
}

bool host_ai_targets_partners()
{
    return is_run_leader() && host_actors_enabled() && g_body_side_fix && connected() && in_scenario() &&
           g_host_journal.active();
}

bool is_leader_of(uint8_t from, uint8_t target)
{
    if (!connected() || from == target)
        return false;
    if (is_host()) {
        auto fit = g_host_election.peer_group.find(from);
        auto tit = g_host_election.peer_group.find(target);
        if (fit == g_host_election.peer_group.end() || tit == g_host_election.peer_group.end())
            return false;
        if (!(fit->second == tit->second))
            return false;
        return g_host_election.leader_of(fit->second) == from;
    }
    // SGA-21: Support Guest-side queries while in an active GA scenario so npc.cpp never diverges
    // from adventure::current_ga_party_percent() when partner puppets rebuild across SetCurrentAct.
    if (!in_scenario())
        return false;
    const uint8_t me = my_id();
    if (is_run_leader() && from == me) {
        if (g_visitors.departed.count(target))
            return false;
        if (g_visitors.welcomed.count(target) != 0)
            return true;
        if (target < PartyLivesState::kMaxPlayers && (g_party_lives.active_mask & (1u << target)) != 0)
            return true;
        if (C.puppet_of) {
            void* pup = C.puppet_of(target);
            if (pup && game::creature_listed(pup))
                return true;
        }
        return false;
    }
    if (is_run_follower() && target == me) {
        uint8_t ldr = run_leader_peer();
        return from == ldr && (g_guest_journal.run_id != 0 || (g_leader_id != kNoLeader && g_leader_id == ldr));
    }
    return false;
}

bool damage_filter(void* creature, float& damage, int type, void* attacker)
{
    if (!creature || !in_scenario() || !connected())
        return true;
    if (g_in_damage_mirror)
        return true;

    void* av = game::avatar();
    if (!host_actors_enabled())
        return true;

    // BUG-1816 (GD-18): Suppress outgoing attacks while the local captain is downed.
    if (play_full_enabled() && av && attacker == av && g_guest_respawn.downed)
        return false;

    // BUG-1816 (GD-18): Symmetric downed/rescue + finite shared lives for BOTH Run Leader and Followers.
    bool active_run = is_run_leader()
                          ? (g_host_journal.active() && g_host_journal.outcome == 0)
                          : (is_run_follower() && g_guest_journal.run_id != 0 && g_guest_journal.outcome_applied == 0);
    if (play_full_enabled() && active_run && av && creature == av) {
        if (g_guest_respawn.is_protected(g_now))
            return false;
        if (damage > 0.f && std::isfinite(damage) && (game::health(av) - damage) <= 0.5f) {
            refresh_party_active_members();
            const uint8_t me = my_id();
            g_guest_respawn.lives_remaining = g_party_lives.lives_remaining;
            if (is_run_leader()) {
                if (!g_party_lives.has_standing_teammate(me)) {
                    g_party_lives.set_downed(me, true);
                    leader_broadcast_party_lives();
                    if (g_party_lives.active_count() > 1u)
                        trigger_leader_mission_fail("all captains downed", g_party_lives.lives_remaining == 0);
                    return true;
                }
            }
            game::set_health(av, 1.f);
            game::stop(av);
            net::Vec3 p = game::position(av);
            net::Quat q = game::orientation(av);
            float pf[3] = {p.x, p.y, p.z};
            float qf[4] = {q.x, q.y, q.z, q.w};
            if (g_guest_respawn.on_lethal_hit(g_now, pf, qf, /*allow_zero_lives=*/true)) {
                g_party_lives.set_downed(me, true);
                if (is_run_leader())
                    leader_broadcast_party_lives();
                else
                    follower_send_party_life(ext::LIFE_DOWNED);
                if (C.feed) {
                    if (g_party_lives.lives_remaining == 0) {
                        C.feed(g_guest_respawn.allow_teammate_revive
                                   ? i18n::tr("Captain downed (0 shared lives left)! A teammate must revive nearby within 5 s")
                                   : i18n::tr("Captain downed (0 shared lives left, revive on cooldown)!"));
                    } else if (g_guest_respawn.allow_teammate_revive) {
                        C.feed(i18n::tr("Captain downed! A teammate can revive nearby or respawn in 5 s"));
                    } else {
                        C.feed(i18n::tr("Captain downed (revive on cooldown)! Respawning in 5 s using a shared life"));
                    }
                }
            }
            return false;
        }
        return true;
    }

    if (is_run_leader()) {
        // BUG-1816 (GD-44) + #303 #2: Compensate Run Leader direct hits so Host Leader, Guest Leader, solo-in-GA,
        // Space Rivals, and Followers share the exact same `current_ga_party_percent()` without double-scaling.
        if (av && attacker == av && creature != av && !game::is_puppet(creature) && damage > 0.f &&
            std::isfinite(damage)) {
            uint32_t mh = 0;
            int32_t cls = -1;
            if (read_scenario_identity(creature, mh, cls)) {
                int want_pct = current_ga_party_percent();
                int npc_pct = is_host() ? party::percent_now() : 100;
                damage = scale_leader_direct_hit_compensation(damage, want_pct, npc_pct);
            }
        }
        return true;
    }

    if (is_run_follower()) {
        uint32_t ser = game::object_serial(creature);
        uint32_t host_key = ser ? g_pairing.host_for_local(ser) : 0;
        if (!host_key || !g_pairing.stream_active(g_now))
            return true;

        void* av_herd = game::avatar_herd();
        bool from_player_side = (attacker == av) || (attacker && av_herd && game::herd_of(attacker) == av_herd);
        // SGA-15: Follower Poison Blade already emits AB_POISON_DOT in h_CreatureAbilityHit so Leader
        // owns the authoritative g_poison_dots timer (which pauses cleanly under Esc). Suppress local
        // native DamageOverTime (type == 7) K_HIT forwarding on paired creatures to prevent 2x DoT
        // and Esc pause bypass, while keeping legacy non-play-full Leaders working.
        const bool suppress_poison_dot_hit =
            (type == kPoisonDotDamageType) && play_full_enabled() && leader_supports_play_full();
        if (g_hit_forward_fix && from_player_side && !suppress_poison_dot_hit && damage > 0.f &&
            std::isfinite(damage)) {
            uint32_t mh = 0;
            int32_t cls = -1;
            read_scenario_identity(creature, mh, cls);
            if (cls >= 0) {
                wire::adventure::Hit msg;
                msg.hdr = {g_guest_journal.mission, g_guest_journal.run_id};
                msg.marker_hash = mh;
                msg.class_id = cls;
                msg.host_key = host_key;
                msg.damage = std::min(damage, wire::adventure::kMaxHitDamage);
                msg.dmg_type = type;
                send_to_peer(run_leader_peer(), wire::adventure::K_HIT, msg, true);
                g_hits_forwarded++;
                show_creature_rollover(creature);
            }
        }
        return false;
    }
    return true;
}

static void send_host_adv_to(uint8_t peer, bool active)
{
    if (!g_quick_join_fix || !is_host() || !C.sess)
        return;
    wire::adventure::HostAdventure msg;
    msg.active = active ? 1u : 0u;
    if (active) {
        msg.raw_key = g_host_adv_sent.raw_key;
        msg.mission = g_host_adv_sent.mission;
        msg.title = g_host_adv_sent.title;
    }
    if (peer == 0xFF) {
        for (const auto& p : C.sess->players()) {
            if (p.id != 0 && peer_reads_adv(p.id))
                send_direct(p.id, (uint8_t)wire::adventure::K_HOST_ADV, msg, true);
        }
    } else if (peer != 0 && peer_reads_adv(peer)) {
        send_direct(peer, (uint8_t)wire::adventure::K_HOST_ADV, msg, true);
    }
}

void send_invite_to(uint8_t id)
{
    if (!g_quick_join_fix || !is_host())
        return;
    if (in_scenario()) {
        send_host_adv_to(id, g_host_adv_sent.active);
        return;
    }
    if (g_guest_leader_fix && id != 0 && peer_reads_adv(id)) {
        if (const InviteOffer* inv_src = g_invite_book.offer_for_peer(id)) {
            wire::adventure::HostAdventure msg;
            msg.active = 1u;
            msg.raw_key = inv_src->raw_key;
            msg.mission = inv_src->mission;
            msg.title = inv_src->title;
            g_relayed_adv[id] = msg;
            send_direct(id, (uint8_t)wire::adventure::K_HOST_ADV, msg, true);
        }
    }
}

bool host_invite(std::string& title, bool& can_join)
{
    title.clear();
    can_join = false;
    // BUG-1789 (GAW-04) / BUG-2172: expose the stable selected invitation for Host (outside kScenario) or Guest.
    if (!g_quick_join_fix || !connected() || in_scenario() || !g_host_adv.active)
        return false;
    title = g_host_adv.title;
    can_join = (game::mode_id() == modes::kMenu) && g_host_adv.have_local && a_ScenarioRequestReset && a_StateManagerGet;
    return true;
}

std::vector<InviteChoice> host_invites()
{
    std::vector<InviteChoice> out;
    if (!g_quick_join_fix || !connected() || in_scenario())
        return out;
    const uint8_t sel_src = g_invite_book.selected_source();
    const bool menu_ready = (game::mode_id() == modes::kMenu) && a_ScenarioRequestReset && a_StateManagerGet;
    for (const auto& offer : g_invite_book.list()) {
        InviteChoice c;
        c.source = offer.source;
        c.partner = (C.sess && offer.source != 0) ? C.sess->name_of(offer.source) : i18n::tr("Partner");
        c.title = offer.title;
        c.can_join = menu_ready && offer.have_local;
        c.selected = (offer.source == sel_src);
        out.push_back(std::move(c));
    }
    return out;
}

bool select_host_invite(uint8_t source)
{
    if (!g_quick_join_fix || !connected() || in_scenario())
        return false;
    if (!g_invite_book.select(source))
        return false;
    g_adv_join.cancel();
    sync_local_invite_from_book();
    if (is_host())
        host_sync_relayed_invites();
    return true;
}

bool cycle_host_invite()
{
    if (!g_quick_join_fix || !connected() || in_scenario())
        return false;
    if (!g_invite_book.cycle())
        return false;
    g_adv_join.cancel();
    sync_local_invite_from_book();
    if (is_host())
        host_sync_relayed_invites();
    return true;
}

bool own_invite_active() { return g_quick_join_fix && g_host_adv_sent.active; }

std::string own_title()
{
    if (!in_scenario())
        return {};
    if (is_host() && g_host_adv_sent.active && !g_host_adv_sent.title.empty())
        return g_host_adv_sent.title;
    return current_adventure_title(current_raw_key());
}

static creations::Key pick_local_captain_for_quick_join()
{
    constexpr uint32_t kCrtType = 0x2B978C46u;
    constexpr uint32_t kCrtGroup = 0x40626200u;
    constexpr uint32_t kPropType = 0x00B1B104u;
    auto normalize = [&](const creations::Key& k) -> creations::Key {
        return {k.instance, k.type ? k.type : kCrtType, k.group ? k.group : kCrtGroup};
    };
    auto usable = [&](const creations::Key& k) -> bool {
        if (!is_local_own_captain_key(k.instance))
            return false;
        creations::Key n = normalize(k);
        return n.type == kCrtType && creations::key_known(n);
    };
    auto has_captain_prop = [&](const creations::Key& k) -> bool {
        creations::Key n = normalize(k);
        creations::Key pk{n.instance, kPropType, (n.group & 0xFFFFE5FFu) | 0xE500u};
        return creations::key_known(pk);
    };
    const auto opt = creations::mine(creations::kCreature);
    const auto source = quick_join_captain(creations::one_creature() || opt.from_host,
                                           creations::explicitly_chosen(creations::kCreature), usable(g_last_own_captain));
    // A host's creature key is profile-local. Leave the request empty to keep the mission's own captain.
    if (source == QuickJoinCaptain::Mission)
        return {};
    if (source == QuickJoinCaptain::Previous)
        return normalize(g_last_own_captain);
    creations::Key oh = creations::own_here(creations::kCreature);
    if (source == QuickJoinCaptain::Selected)
        return usable(oh) ? normalize(oh) : creations::Key{};
    if (usable(oh) && has_captain_prop(oh))
        return normalize(oh);
    if (usable(opt.key) && has_captain_prop(opt.key))
        return normalize(opt.key);
    if (!creations::premades_listed(creations::kCreature)) {
        for (const auto& o : creations::options(creations::kCreature)) {
            if (!o.from_host && usable(o.key) && has_captain_prop(o.key))
                return normalize(o.key);
        }
    }
    if (usable(oh))
        return normalize(oh);
    if (usable(opt.key))
        return normalize(opt.key);
    return {};
}

bool join_host_adventure(std::string& err)
{
    err.clear();
    if (!g_quick_join_fix) {
        err = "disabled by adventure.quick_join";
        return false;
    }
    const InviteOffer* sel = g_invite_book.selected();
    if (!connected() || !g_host_adv.active || !sel || !sel->active()) {
        err = is_ru() ? "Никто сейчас не в приключении" : "No partner is currently in an adventure";
        return false;
    }
    if (game::mode_id() != modes::kMenu) {
        err = is_ru() ? "Выйдите в главное меню галактики, чтобы войти в приключение"
                      : "Return to the Galaxy Menu first to join the adventure";
        return false;
    }
    if (!g_host_adv.have_local || !sel->raw_key.v[0]) {
        err = is_ru() ? "Это приключение не найдено локально - откройте его вручную в Быстрой игре"
                      : "Adventure not found locally - open it manually in Quick Play";
        return false;
    }
    if (!a_ScenarioRequestReset || !a_StateManagerGet) {
        err = "ScenarioRequest_Reset or IStateManager unavailable";
        return false;
    }
    if (g_adv_join.queued)
        return true;
    const auto cap = pick_local_captain_for_quick_join();
    void* ticket = g_adv_join.queue_offer(lifecycle::resets(lifecycle::kSession), *sel,
                                          {{cap.instance, cap.type, cap.group}});
    const auto& key = g_adv_join.raw_key.v;
    H->log(M, SK_INFO, "adventure: queued adventure src=%u raw=%08X/%08X/%08X captain=%08X/%08X/%08X title='%s' (BUG-1607 BUG-1816 BUG-2172)",
           (unsigned)sel->source, key[0], key[1], key[2], cap.instance, cap.type, cap.group, sel->title.c_str());
    H->run_outside_frame(
        [](void* token) {
            if (!g_adv_join.take_offer(token, lifecycle::resets(lifecycle::kSession), connected(), g_invite_book))
                return;
            if (game::mode_id() != modes::kMenu || !a_ScenarioRequestReset || !a_StateManagerGet)
                return;
            const auto raw = g_adv_join.raw_key;
            const auto captain = g_adv_join.captain;
            world::end_cinematic("before adventure launch");
            uint32_t* req = skg::cdecl_call<uint32_t*>(a_ScenarioRequestReset);
            if (!req || !skg::readable(req, 0x30))
                return;
            req[0] = raw.v[0];
            req[1] = raw.v[1] ? raw.v[1] : kAdventureResourceType;
            req[2] = raw.v[2] ? raw.v[2] : kAdventureGroup;
            if (captain.v[0] != 0) {
                req[6] = captain.v[0];
                req[7] = captain.v[1];
                req[8] = captain.v[2];
            }
            req[0x24 / 4] = 2u; // subMode = 2 (Play Mode, verified in GAMenu_Play 0xDFBDE9)
            req[0x28 / 4] = 1u; // entryKind = 1 (Play-only entry from Galaxy Menu, 0xDFBDF0)
            void* stm = skg::cdecl_call<void*>(a_StateManagerGet);
            if (!stm || !skg::readable(stm, 4))
                return;
            uintptr_t vt = *(uintptr_t*)stm;
            if (!vt || !skg::readable((void*)(vt + 0x28), 4))
                return;
            uintptr_t fn = *(uintptr_t*)(vt + 0x28);
            skg::thiscall<void>(fn, stm, 0x21851EBEu);
        },
        ticket);
    return true;
}

// ---------------- Frame Tick & Init ----------------
void tick(double now)
{
    g_now = now;
    if (!callguard::state().armed) {
        g_adv_applying = false;
        g_adv_applying_outcome = false;
        g_in_set_act = 0;
        g_in_damage_mirror = false;
        g_adv_restarting = false;
        g_in_restart_playmode = 0;
        g_in_prop_mirror = false;
        g_in_ability_mirror = false;
        g_in_time_sync = false;
        g_applying_talk = false;
        g_suppress_goal_credit = false;
    }
    if (!in_scenario() || game::leaving_stage()) {
        g_scenario_tearing_down = false;
    } else {
        void* tpm = nullptr;
        int32_t tst = -1, tact = -1, tcomp = -1;
        if (play_info(tpm, tst, tact, tcomp)) {
            if (tst == 3 && g_in_restart_playmode == 0)
                g_scenario_tearing_down = false;
            else if (tst == 0 || tst == 5 || tst == 6)
                g_scenario_tearing_down = true;
        }
    }
    if (!connected() || !in_scenario()) {
        if (!connected() &&
            (g_host_adv.active || g_host_adv_sent.raw_key.v[0] || g_adv_join.queued || !g_invite_book.empty()))
            clear_invite_state();
        if (connected() && is_host()) {
            wire::Key3 prev_m;
            if (g_host_election.leave(0, &prev_m))
                host_broadcast_leader_for(prev_m, 0);
            if (g_host_adv_sent.raw_key.v[0]) {
                g_host_adv_sent = {};
                host_broadcast_fallback_invite();
            } else if (!g_invite_book.empty() && g_relayed_adv.empty()) {
                host_sync_relayed_invites();
            }
        } else if (connected() && is_guest() && g_presence_sent_active) {
            g_presence_sent_active = false;
            g_presence_sent_mission = {};
            if (g_guest_leader_fix && can_send_adv()) {
                ext::Presence p;
                p.active = 0u;
                send_direct(0, ext::K_PRESENCE, p, true);
            }
        }
        // BUG-2172: re-materialize any active invite from g_invite_book once the player leaves a scenario.
        if (connected() && !g_host_adv.active && !g_invite_book.empty())
            sync_local_invite_from_book();
        if (g_host_journal.active() || g_guest_journal.run_id != 0 || !g_driven.empty() ||
            g_unpaired_hosts.size() > 0 || g_guest_finished_run != 0 || g_last_playmode != nullptr ||
            g_leader_id != kNoLeader || !g_adv_jobs.empty() || g_remote_paused)
            reset_adventure_state("left scenario");
        return;
    }

    void* pm = nullptr;
    int32_t state = -1, act = -1, completed = -1;
    if (!play_info(pm, state, act, completed))
        return;

    wire::Key3 rk = current_raw_key();
    wire::Key3 mk = current_mission();

    // Maintain mission membership in Host's deterministic PeerElection (BUG-1653).
    if (is_host() && g_guest_leader_fix && !PeerElection::is_empty_key(mk)) {
        wire::Key3 prev_m;
        bool had_prev = g_host_election.group_of(0, prev_m);
        if (!had_prev || prev_m != mk) {
            g_host_election.join_mission(0, mk);
            if (had_prev && prev_m != mk)
                host_broadcast_leader_for(prev_m, 0);
            host_broadcast_leader_for(mk);
        }
    } else if (is_guest() && g_guest_leader_fix && can_send_adv() && !PeerElection::is_empty_key(mk)) {
        if (!g_presence_sent_active || g_presence_sent_mission != mk || g_presence_sent_invite != quick_join_open(state) ||
            (now - g_last_presence_sent) >= 5.0) {
            g_presence_sent_active = true;
            g_presence_sent_invite = quick_join_open(state);
            g_presence_sent_mission = mk;
            g_last_presence_sent = now;
            ext::Presence p;
            p.active = 1u;
            p.state = state >= 0 ? (uint8_t)state : 0u;
            // Legacy hosts gate invites on the raw key, election only on active and mission.
            p.raw_key = g_presence_sent_invite ? rk : wire::Key3{};
            p.mission = mk;
            p.title = current_adventure_title(rk);
            send_direct(0, ext::K_PRESENCE, p, true);
        }
    }

    if (is_host() && g_quick_join_fix) {
        if (g_host_adv.active)
            withdraw_invite();
        if (!quick_join_open(state)) {
            if (g_host_adv_sent.active) {
                g_host_adv_sent.active = false; // keep the key to restore guest invites on exit
                send_host_adv_to(0xFF, false);
            }
        } else if (rk.v[0] && (!g_host_adv_sent.active || g_host_adv_sent.raw_key != rk || g_host_adv_sent.mission != mk)) {
            g_host_adv_sent.active = true;
            g_host_adv_sent.raw_key = rk;
            g_host_adv_sent.mission = mk;
            g_host_adv_sent.title = current_adventure_title(rk);
            send_host_adv_to(0xFF, true);
            if (C.sess && C.sess->players().size() > 1 && C.feed) {
                std::string nm = g_host_adv_sent.title.empty() ? (is_ru() ? "Приключение" : "Adventure")
                                                               : g_host_adv_sent.title;
                C.feed(is_ru() ? ("Приключение \"" + nm + "\": гости в меню могут нажать F9 -> Войти в приключение или открыть его в Быстрой игре")
                               : ("Adventure \"" + nm + "\": guests in the menu can click F9 -> Join Adventure or open it in Quick Play"));
            }
            H->log(M, SK_INFO, "adventure: host announced adventure raw=%08X/%08X/%08X mission=%08X/%08X title='%s' (BUG-1607)",
                   rk.v[0], rk.v[1], rk.v[2], mk.v[0], mk.v[2], g_host_adv_sent.title.c_str());
        }
    }

    if (void* av = game::avatar()) {
        game::Key sk = game::species_key(av);
        if (is_local_own_captain_key(sk.instance) && sk.type == 0x2B978C46u) {
            creations::Key ck{sk.instance, sk.type, sk.group ? sk.group : 0x40626200u};
            if (creations::key_known(ck))
                g_last_own_captain = ck;
        }
    }
    refresh_party_active_members();

    // Re-trigger deferred outside-frame GA jobs (CreditGoal/UncreditGoal/ApplyOutcome/PROP_GATE_OPEN/SyncTimers)
    // as soon as state returns to 3 after closing the Esc menu.
    if (state == 3 && !g_adv_jobs.empty() && !g_adv_drain_queued && H) {
        g_adv_drain_queued = true;
        H->run_outside_frame(drain_adv_jobs_task, nullptr);
    }

    if (is_run_leader() && shared_enabled()) {
        bool state_ok = (state >= 0 && state <= 3);
        bool from_end = (g_last_play_state == 5 || g_last_play_state == 6);
        bool comp_dropped =
            is_completed_drop_replay(act, completed, g_last_completed, g_host_journal.current_act, from_end);
        if (g_last_playmode == pm && state_ok && (comp_dropped || from_end)) {
            host_start_fresh_run(pm, act >= 0 ? act : 0, state,
                                 comp_dropped ? "completed dropped" : "reentered from outcome");
            g_last_completed = completed;
            host_broadcast_welcome(state);
        }
        bool entered_play = (g_last_play_state != 3 && state == 3);
        if (state == 3)
            host_ensure_run(pm, act, state);
        if (entered_play && g_host_journal.active()) {
            host_broadcast_welcome(state);
            leader_broadcast_party_lives();
        }
        if (completed >= 0 && (state_ok || completed > g_last_completed))
            g_last_completed = completed;
        g_last_play_state = state;

        tick_captain_respawn(now, state);
        host_sync_body_sides();
        host_stream_actors(now, state);
        host_flush_actor_anims(state);
        leader_stream_vehicles(now, state);
        tick_poison_dots(now, state);
        poll_building_deaths(now, state);
        if (g_hud_dialog_sync_fix && play_full_enabled() && state == 3 && g_host_journal.active() &&
            g_host_journal.outcome == 0 && (now - g_last_timer_sync_tx) >= 1.0) {
            g_last_timer_sync_tx = now;
            send_leader_timer_sync(pm, 0xFF, false);
        }
    } else if (is_run_follower() && shared_enabled()) {
        guest_journal_tick(now, pm, state, act);
        tick_captain_respawn(now, state);
        guest_drive_actors(now, state, act);
        poll_building_deaths(now, state);
    }
}

void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    a_JumpToAct = H->sym("SporeCoop::ScenarioPlay_JumpToAct");
    a_CompleteAct = H->sym("Simulator::cScenarioPlayMode::CompleteAct");
    a_GetNumActs = H->sym("SporeCoop::ScenarioData_GetNumActs");
    a_GetClass = H->sym("SporeCoop::ScenarioData_GetClass");
    a_GetObjectType = H->sym("Simulator::cScenarioClass::GetObjectType");
    a_CreateObjectInstance = H->sym("Simulator::cScenarioData::CreateObjectInstance");
    a_ScenarioObjectActSetup = H->sym("SporeCoop::ScenarioObject_ActSetup");
    a_ScenarioModePtr = H->sym("App::cScenarioMode::ptr");
    a_ScenarioRequestReset = H->sym("SporeCoop::ScenarioRequest_Reset");
    a_StateManagerGet = H->sym("App::IStateManager::Get");
    a_DropItem = H->sym("SporeCoop::cCreatureBase_DropItem");
    a_HoldObject = H->sym("SporeCoop::Creature_HoldObject");
    a_OpenGate = H->sym("SporeCoop::ScenarioPowerup_OpenGate");
    a_ScenarioPlayUnlink = H->rebase(kEp1ScenarioPlayUnlink);
    a_FindTeleporterDest = H->rebase(kEp1FindTeleporterDest);
    a_TeleportCreature = H->rebase(kEp1TeleportCreature);
    a_GameDataScenarioObj = H->sym("SporeCoop::cGameData_ScenarioObject");
    a_SetFailMode = H->rebase(kEp1ScenarioPlaySetFailMode);
    a_GoalVisitedInsert = H->rebase(kEp1GoalVisitedInsert);
    a_FindMarkerObj = H->rebase(kEp1FindMarkerObj);
    a_MapObjToKeyOp = H->rebase(kEp1MapObjToKeyOp);
    a_MapKeyToObjOp = H->rebase(kEp1MapKeyToObjOp);
    a_IntrusivePtrAssign = H->rebase(kEp1IntrusivePtrAssign);
    a_ApplyImpulse = H->sym("SporeCoop::cCreatureBase_ApplyImpulse");
    a_CreatureStun = H->sym("SporeCoop::CreatureStun");
    a_OnBefriend = H->sym("SporeCoop::ScenarioPlay_OnBefriend");
    a_SpeciesRelMgrGet = H->sym("Simulator::cSpeciesRelationshipManager::Get");
    a_SpeciesRelApplyEvent = H->sym("Simulator::cSpeciesRelationshipManager::ApplyEvent");
    a_PosseGet = H->sym("SporeCoop::cPosseSimulator_Get");
    a_PosseRemove = H->sym("SporeCoop::cPosseSimulator_RemoveMember");
    a_OnAlly = H->sym("SporeCoop::ScenarioPlay_OnAlly");
    a_TimeManagerGet = H->sym("Simulator::cGameTimeManager::Get");
    a_TimeManagerPause = H->sym("Simulator::cGameTimeManager::Pause");
    a_TimeManagerResume = H->sym("Simulator::cGameTimeManager::Resume");
    a_TimeManagerPauseCount = H->sym("Simulator::cGameTimeManager::GetPauseCount");
    a_RolloverParam = H->sym("SporeCoop::Rollover_ComputeParam");
    a_ShowRollover = H->sym("SporeCoop::ShowRolloverForDuration");
    a_SetFailReason = H->sym("SporeCoop::ScenarioPlay_SetFailReason");
    a_UpdateTimer = H->sym("SporeCoop::ScenarioUI_UpdateTimer");
    a_ShowTalkBubble = H->sym("SporeCoop::Scenario_ShowTalkBubble");
    a_BubbleMgrPtr = H->sym("SporeCoop::Scenario_BubbleMgrPtr");
    a_CanShowTalkBubble = H->sym("SporeCoop::Scenario_CanShowTalkBubble");

    if (uintptr_t a = H->sym("SporeCoop::ScenarioCreditGoal"))
        H->hook_create(M, (void*)a, (void*)h_CreditGoal, (void**)&o_CreditGoal);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioPlay_UncreditGoal"))
        H->hook_create(M, (void*)a, (void*)h_UncreditGoal, (void**)&o_UncreditGoal);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioPlay_DestroyCollectedItem"))
        H->hook_create(M, (void*)a, (void*)h_DestroyCollectedItem, (void**)&o_DestroyCollectedItem);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioPlay_SetCurrentAct"))
        H->hook_create(M, (void*)a, (void*)h_SetCurrentAct, (void**)&o_SetCurrentAct);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioPlay_SetState"))
        H->hook_create(M, (void*)a, (void*)h_SetState, (void**)&o_SetState);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioMode_RestartPlayMode"))
        H->hook_create(M, (void*)a, (void*)h_RestartPlayMode, (void**)&o_RestartPlayMode);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioPowerup_ReactToPowerup"))
        H->hook_create(M, (void*)a, (void*)h_ReactToPowerup, (void**)&o_ReactToPowerup);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioPowerup_ActivateGate"))
        H->hook_create(M, (void*)a, (void*)h_ActivateGate, (void**)&o_ActivateGate);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioPowerup_Explode"))
        H->hook_create(M, (void*)a, (void*)h_PowerupExplode, (void**)&o_PowerupExplode);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioPlay_OnPickUp"))
        H->hook_create(M, (void*)a, (void*)h_OnPickUp, (void**)&o_OnPickUp);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioPlay_OnDrop"))
        H->hook_create(M, (void*)a, (void*)h_OnDrop, (void**)&o_OnDrop);
    if (uintptr_t a = H->sym("SporeCoop::CreatureAbilityHit"))
        H->hook_create(M, (void*)a, (void*)h_CreatureAbilityHit, (void**)&o_CreatureAbilityHit);
    if (uintptr_t a = H->sym("SporeCoop::CreatureSocialSuccess"))
        H->hook_create(M, (void*)a, (void*)h_CreatureSocialSuccess, (void**)&o_CreatureSocialSuccess);
    if (uintptr_t a = H->sym("SporeCoop::cPosseSimulator_AddMember"))
        H->hook_create(M, (void*)a, (void*)h_PosseAddMember, (void**)&o_PosseAddMember);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioPlay_OnLoseAlly"))
        H->hook_create(M, (void*)a, (void*)h_OnLoseAlly, (void**)&o_OnLoseAlly);
    if (uintptr_t a = H->sym("SporeCoop::GameTimeManager_SetSpeed"))
        H->hook_create(M, (void*)a, (void*)h_SetSpeed, (void**)&o_SetSpeed);
    if (uintptr_t a = H->sym("SporeCoop::MatchesBehaviorTarget")) {
        g_match_ret[0] = H->rebase(0x00EC0CF5u); // 0x00EC0C90 case 1: nearby trigger
        g_match_ret[1] = H->rebase(0x00EC0D49u); // 0x00EC0C90 case 2: attacked-by trigger (Retaliate precondition)
        g_match_ret[2] = H->rebase(0x00EC0E92u); // 0x00EC0C90 case 5: alert-range trigger
        g_match_ret[3] = H->rebase(0x00EC0F70u); // 0x00EC0F00 Attack: attacker trigger
        g_match_ret[4] = H->rebase(0x00EC0F8Fu); // 0x00EC0F00 Attack: attacker target
        g_match_ret[5] = H->rebase(0x00EC1032u); // 0x00EC0F00 Attack: nearby target
        g_match_ret[6] = H->rebase(0x00EC14F7u); // 0x00EC1490 Retaliate (decomp FUN_00ec1500)
        g_match_ret[7] = H->rebase(0x00EC16BAu); // 0x00EC1600 Follow/Flee/Socialize (decomp FUN_00ec1670)
        g_match_ret[8] = H->rebase(0x00C7D9B7u); // 0x00C7D9B2 cTargetList::FindTarget (Guardrail #2: no 0xEC135F/0xEC0C73)
        H->hook_create(M, (void*)a, (void*)h_MatchesBehaviorTarget, (void**)&o_MatchesBehaviorTarget);
    }
    if (uintptr_t a = H->sym("SporeCoop::ExplosionDelayExpiry"))
        H->hook_create(M, (void*)a, (void*)h_ExplosionDelayExpiry, (void**)&o_ExplosionDelayExpiry);
    if (uintptr_t a = H->rebase(kEp1ArmedFuseExpiry))
        H->hook_create(M, (void*)a, (void*)h_ArmedFuseExpiry, (void**)&o_ArmedFuseExpiry);
    if (a_CompleteAct)
        H->hook_create(M, (void*)a_CompleteAct, (void*)h_CompleteAct, (void**)&o_CompleteAct);
    if (a_ShowTalkBubble)
        H->hook_create(M, (void*)a_ShowTalkBubble, (void*)h_ShowTalkBubble, (void**)&o_ShowTalkBubble);
    game::set_ai_skip(should_skip_ai);
}

// ---------------- Shared Overlay HUD & Downed Queries (BUG-2050, BUG-2051, SGA-36) ----------------
bool local_downed()
{
    return in_scenario() && connected() && play_full_enabled() && g_guest_respawn.downed;
}

bool local_downed_hud(float& rem_secs, float& revive_pct, bool& can_revive)
{
    rem_secs = 0.f;
    revive_pct = 0.f;
    can_revive = false;
    if (!g_downed_hud_fix || !in_scenario() || !connected() || !play_full_enabled() || !g_guest_respawn.downed)
        return false;
    if (g_guest_respawn.eliminated)
        return true;
    double now = H ? H->time_seconds() : g_now;
    double rem = GuestRespawnState::kRespawnDelaySec - (now - g_guest_respawn.downed_at);
    rem_secs = (float)std::clamp(rem, 0.0, GuestRespawnState::kRespawnDelaySec);
    revive_pct = std::clamp(g_local_revive_pct, 0.f, 1.f);
    can_revive = g_guest_respawn.allow_teammate_revive;
    return true;
}

bool partner_downed_tag(uint8_t peer_id, std::string& out)
{
    out.clear();
    if (!g_downed_hud_fix || !in_scenario() || !connected() || !play_full_enabled())
        return false;
    if (!g_party_lives.is_downed(peer_id))
        return false;
    out = i18n::tr("DOWN");
    return true;
}

bool party_lives_hud(int& rem, int& max_lives)
{
    rem = 0;
    max_lives = 0;
    if (!g_downed_hud_fix || !in_scenario() || !connected() || !play_full_enabled())
        return false;
    bool active_run = is_run_leader()
                          ? (g_host_journal.active() && g_host_journal.outcome == 0)
                          : (is_run_follower() && g_guest_journal.run_id != 0 && g_guest_journal.outcome_applied == 0);
    if (!active_run)
        return false;
    rem = (int)g_party_lives.lives_remaining;
    max_lives = (int)PartyLivesState::kDefaultLives;
    return true;
}

int play_state_now()
{
    void* pm = nullptr;
    int32_t st = -1, act = -1, comp = -1;
    return play_info(pm, st, act, comp) ? (int)st : -1;
}

// ---------------- Console Command (`coop.adventure` / `coop.adv`) ----------------
std::string command(const std::vector<std::string>& args)
{
    // `place <hex>` works even before entering an adventure (used by tests)
    if (args.size() >= 2 && args[0] == "place") {
        uint32_t id = (uint32_t)strtoul(args[1].c_str(), nullptr, 16);
        modes::adventure_force_place(id);
        char buf[128];
        snprintf(buf, sizeof buf, "adventure place forced to %08X\n", id);
        return buf;
    }

    // `join` launches host's Quick Play adventure from Galaxy Menu (BUG-1607)
    if (!args.empty() && args[0] == "join") {
        std::string err;
        if (join_host_adventure(err))
            return "joining host adventure...\n";
        return "cannot join adventure: " + err + "\n";
    }

    // `play <inst_hex> [group_hex]` launches any local adventure in Play Mode from Galaxy Menu (GA Lab helper)
    if (args.size() >= 2 && args[0] == "play") {
        if (game::mode_id() != modes::kMenu)
            return "cannot play adventure: must be in Galaxy Menu\n";
        if (!a_ScenarioRequestReset || !a_StateManagerGet)
            return "cannot play adventure: ScenarioRequest_Reset or IStateManager unavailable\n";
        static uint32_t s_play_key[3] = {};
        s_play_key[0] = (uint32_t)strtoul(args[1].c_str(), nullptr, 16);
        s_play_key[1] = kAdventureResourceType;
        s_play_key[2] = args.size() >= 3 ? (uint32_t)strtoul(args[2].c_str(), nullptr, 16) : kAdventureGroup;
        H->run_outside_frame(
            [](void*) {
                if (game::mode_id() != modes::kMenu || !a_ScenarioRequestReset || !a_StateManagerGet)
                    return;
                world::end_cinematic("before adventure launch");
                uint32_t* req = skg::cdecl_call<uint32_t*>(a_ScenarioRequestReset);
                if (!req || !skg::readable(req, 0x30))
                    return;
                req[0] = s_play_key[0];
                req[1] = s_play_key[1];
                req[2] = s_play_key[2];
                req[0x24 / 4] = 2u; // subMode = 2 (Play Mode)
                req[0x28 / 4] = 1u; // entryKind = 1 (Play-only entry from Galaxy Menu)
                void* stm = skg::cdecl_call<void*>(a_StateManagerGet);
                if (!stm || !skg::readable(stm, 4))
                    return;
                uintptr_t vt = *(uintptr_t*)stm;
                if (!vt || !skg::readable((void*)(vt + 0x28), 4))
                    return;
                uintptr_t fn = *(uintptr_t*)(vt + 0x28);
                skg::thiscall<void>(fn, stm, 0x21851EBEu);
            },
            nullptr);
        char buf[128];
        snprintf(buf, sizeof buf, "launching adventure %08X/%08X/%08X...\n", s_play_key[0], s_play_key[1], s_play_key[2]);
        return buf;
    }

    if (!args.empty() && args[0] == "invite") {
        if (args.size() >= 2) {
            if (args[1] == "next") {
                if (!cycle_host_invite())
                    return "no alternate adventure invite to switch to\n";
            } else {
                const int peer = atoi(args[1].c_str());
                if (peer < 0 || peer > 254 || !select_host_invite((uint8_t)peer))
                    return "adventure invite source not active\n";
            }
        }
        auto list = host_invites();
        if (list.empty())
            return "no active adventure invites\n";
        std::string out;
        for (const auto& c : list) {
            char ln[256];
            snprintf(ln, sizeof ln, "%s peer=%u partner='%s' title='%s' can_join=%d\n",
                     c.selected ? "*" : " ", (unsigned)c.source, c.partner.c_str(), c.title.c_str(), (int)c.can_join);
            out += ln;
        }
        return out;
    }

    void* pm = nullptr;
    int32_t state = -1, act = -1, completed = -1;
    if (!play_info(pm, state, act, completed)) {
        if (g_host_adv.active) {
            char buf[256];
            snprintf(buf, sizeof buf, "no adventure (host invite: raw=%08X/%08X mission=%08X/%08X local=%d title='%s')\n",
                     g_host_adv.raw_key.v[0], g_host_adv.raw_key.v[2], g_host_adv.mission.v[0],
                     g_host_adv.mission.v[2], (int)g_host_adv.have_local, g_host_adv.title.c_str());
            return buf;
        }
        return "no adventure";
    }

    uint32_t ki = 0, kg = 0;
    modes::adventure_key(ki, kg);
    uint32_t ck[3] = {};
    modes::adventure_mission_key(ck);
    uint32_t place = modes::current_place(modes::for_mode(modes::kScenario));
    std::string ttl = own_title();

    char head[320];
    snprintf(head, sizeof head, "adventure playmode=%p state=%d act=%d key=%08X/%08X mission=%08X/%08X place=%08X title='%s'\n",
             pm, state, act, ki, kg, ck[0], ck[2], place, ttl.c_str());

    if (args.empty() || args[0] == "status") {
        uint32_t run = is_run_leader() ? g_host_journal.run_id : g_guest_journal.run_id;
        uint32_t seq = is_run_leader() ? g_host_journal.next_seq : g_guest_journal.applied_seq;
        uint32_t ngoals = 0;
        goal_slot_ptr(pm, 0, &ngoals);
        char buf[768];
        snprintf(buf, sizeof buf,
                 "%s  shared=%d play_full=%d guest_ldr=%d host_actors=%d hit_fwd=%d extras=%d body_side=%d "
                 "role=%s leader=%u run=%08X seq=%u completed=%d goals=%u paired=%zu stream=%d tx=%u rx=%u "
                 "gsent=%u gapp=%u unsent=%u unapp=%u asent=%u aapp=%u osent=%u oapp=%u "
                 "hit_fwd=%u hit_app=%u died=%u extra_rm=%u spawned=%u unp_host=%zu fail_held=%u "
                 "props=%u/%u abfx=%u/%u veh=%u time=%u resp=%u lives=%u down_mask=%02X spd=%d tmatch=%u exp_blk=%u\n",
                 head, (int)shared_enabled(), (int)play_full_enabled(), (int)g_guest_leader_fix,
                 (int)g_host_actors_fix, (int)g_hit_forward_fix, (int)g_guest_extras_fix, (int)g_body_side_fix,
                 is_run_leader() ? (is_host() ? "host-leader" : "guest-leader")
                                 : (is_run_follower() ? "follower" : "solo"),
                 (unsigned)run_leader_peer(), run, seq, completed, ngoals, g_pairing.host_to_local.size(),
                 (int)g_pairing.stream_active(g_now), g_actor_batches_tx, g_actor_batches_rx, g_goals_sent,
                 g_goals_applied, g_uncredits_sent, g_uncredits_applied, g_acts_sent, g_acts_applied,
                 g_outcomes_sent, g_outcomes_applied, g_hits_forwarded, g_hits_applied, g_deaths_mirrored,
                 g_extras_removed, g_missing_spawned, g_unpaired_hosts.size(), g_guest_fail_held, g_props_tx,
                 g_props_rx, g_abilities_tx, g_abilities_rx, g_vehicle_batches, g_time_syncs, g_respawns,
                 (unsigned)g_party_lives.lives_remaining, (unsigned)g_party_lives.downed_mask, g_leader_speed_idx,
                 g_target_matches, g_stale_explosions_blocked);
        return buf;
    }

    if (args[0] == "gather") {
        if (!is_run_follower())
            return std::string(head) + "gather is only for followers\n";
        return std::string(head) + (gather_follower_to_leader_now(true) ? "gathered to run leader\n" : "leader position unavailable or cannot gather now\n");
    }

    if (args[0] == "act" && args.size() >= 2 && a_JumpToAct) {
        static int s_act = 0;
        s_act = atoi(args[1].c_str());
        H->run_outside_frame(
            [](void*) {
                void* pm2 = modes::adventure_play_mode();
                if (!pm2)
                    return;
                callguard::Hold applying(g_adv_applying, is_run_follower());
                skg::thiscall<void>(a_JumpToAct, pm2, s_act);
            },
            nullptr);
        return std::string(head) + "jump to act " + std::to_string(s_act) + " queued\n";
    }

    if (args[0] == "goals") {
        std::string out = head;
        uint32_t n = 0;
        goal_slot_ptr(pm, 0, &n);
        for (uint32_t i = 0; i < n && i <= wire::adventure::kMaxGoalSlot; i++) {
            uint8_t* gp = goal_slot_ptr(pm, i);
            if (!gp)
                continue;
            char ln[192];
            snprintf(ln, sizeof ln, "  goal slot=%u done=%u count=%d/%u kind=%u target=%u secondary=%u\n",
                     i, (unsigned)skg::field<uint8_t>(gp, 0x00), skg::field<int32_t>(gp, 0x04),
                     skg::field<uint32_t>(gp, 0x30), skg::field<uint32_t>(gp, 0x24),
                     skg::field<uint32_t>(gp, 0x28), skg::field<uint32_t>(gp, 0x2C));
            out += ln;
        }
        return out;
    }

    if (args[0] == "actors") {
        std::string out = head;
        std::vector<LocalCandidate> cands;
        std::unordered_map<uint32_t, game::LiveRef> refs;
        gather_local_candidates(cands, refs);
        int paired = 0, alive = 0;
        for (const auto& c : cands) {
            void* obj = game::live(refs[c.local_id]);
            if (!obj)
                continue;
            if (!c.dead)
                alive++;
            uint32_t hk = g_pairing.host_for_local(c.local_id);
            if (hk)
                paired++;
            float hp = game::health(obj), mhp = game::max_health(obj);
            bool inv = (skg::readable((uint8_t*)obj + 0x5DC, 4) && *(uint32_t*)((uint8_t*)obj + 0x5DC) == 2u) ||
                       (skg::readable((uint8_t*)obj + 0x628, 1) && *(uint8_t*)((uint8_t*)obj + 0x628) != 0) ||
                       (skg::readable((uint8_t*)obj + 0xB58, 4) && ((*(uint32_t*)((uint8_t*)obj + 0xB58) & 0x200u) != 0));
            uint32_t pol = game::political_id(obj);
            double unp = -1.0;
            auto uit = g_pairing.unpaired_since.find(c.local_id);
            if (uit != g_pairing.unpaired_since.end())
                unp = g_now - uit->second;
            char ln[256];
            snprintf(ln, sizeof ln,
                     "  actor serial=%u marker=%08X class=%d pos=(%.2f %.2f %.2f) hp=%.1f/%.1f dead=%d host_key=%u ai_skip=%d unp=%.1f inv=%d pol=%08X\n",
                     c.local_id, c.marker_hash, c.class_id, c.pos[0], c.pos[1], c.pos[2], hp, mhp, (int)c.dead, hk,
                     (int)should_skip_ai(obj), unp, (int)inv, pol);
            out += ln;
        }
        char sum[128];
        snprintf(sum, sizeof sum, "  total=%zu alive=%d paired=%d\n", cands.size(), alive, paired);
        out += sum;
        return out;
    }

    if (args[0] == "bodies") {
        std::string out = head;
        if (void* av = game::avatar()) {
            net::Vec3 p = game::position(av);
            char ln[192];
            snprintf(ln, sizeof ln, "  avatar serial=%u pol=%08X scale=%.3f hp=%.1f/%.1f pos=(%.2f %.2f %.2f)\n",
                     game::object_serial(av), game::political_id(av), game::scale(av), game::health(av),
                     game::max_health(av), p.x, p.y, p.z);
            out += ln;
        }
        if (C.sess && C.puppet_of) {
            for (const auto& pl : C.sess->players()) {
                if (pl.id == C.sess->my_id())
                    continue;
                void* pup = C.puppet_of(pl.id);
                if (!pup || !game::creature_listed(pup))
                    continue;
                net::Vec3 p = game::position(pup);
                char ln[192];
                snprintf(ln, sizeof ln, "  puppet id=%u serial=%u pol=%08X scale=%.3f hp=%.1f/%.1f pos=(%.2f %.2f %.2f)\n",
                         pl.id, game::object_serial(pup), game::political_id(pup), game::scale(pup), game::health(pup),
                         game::max_health(pup), p.x, p.y, p.z);
                out += ln;
            }
        }
        return out;
    }

    if (args[0] == "credit" && args.size() >= 2 && o_CreditGoal) {
        uint32_t slot = (uint32_t)strtoul(args[1].c_str(), nullptr, 10);
        uint8_t* gp = goal_slot_ptr(pm, slot);
        if (!gp)
            return std::string(head) + "no goal slot " + args[1] + "\n";
        // Calls through our hook so host commits or guest proposes!
        h_CreditGoal(pm, gp, nullptr, nullptr);
        char ln[128];
        snprintf(ln, sizeof ln, "credited slot=%u count=%d/%u done=%u\n", slot, skg::field<int32_t>(gp, 0x04),
                 skg::field<uint32_t>(gp, 0x30), (unsigned)skg::field<uint8_t>(gp, 0x00));
        return std::string(head) + ln;
    }

    if (args[0] == "state" && args.size() >= 2 && o_SetState) {
        int st = atoi(args[1].c_str());
        h_SetState(pm, st);
        char ln[96];
        snprintf(ln, sizeof ln, "requested state=%d actual_state=%d\n", st, skg::field<int32_t>(pm, 0x90));
        return std::string(head) + ln;
    }

    if (args[0] == "vulnerable" && args.size() >= 2) {
        uint32_t id = (uint32_t)strtoul(args[1].c_str(), nullptr, 10);
        std::vector<LocalCandidate> cands;
        std::unordered_map<uint32_t, game::LiveRef> refs;
        gather_local_candidates(cands, refs);
        void* target = nullptr;
        uint32_t ser = 0;
        for (const auto& c : cands) {
            if (c.dead)
                continue;
            uint32_t hk = g_pairing.host_for_local(c.local_id);
            if (c.local_id == id || hk == id) {
                target = game::live(refs[c.local_id]);
                ser = c.local_id;
                if (target)
                    break;
            }
        }
        if (!target)
            return std::string(head) + "no living actor matching " + args[1] + "\n";
        if (skg::readable((uint8_t*)target + 0x628, 1))
            *(uint8_t*)((uint8_t*)target + 0x628) = 0;
        if (skg::readable((uint8_t*)target + 0x5DC, 4) && *(uint32_t*)((uint8_t*)target + 0x5DC) == 2u)
            *(uint32_t*)((uint8_t*)target + 0x5DC) = 0;
        if (skg::readable((uint8_t*)target + 0xB58, 4))
            *(uint32_t*)((uint8_t*)target + 0xB58) &= ~0x200u;
        char ln[128];
        snprintf(ln, sizeof ln, "vulnerable serial=%u hp=%.1f\n", ser, game::health(target));
        return std::string(head) + ln;
    }

    if (args[0] == "hit" && args.size() >= 3) {
        uint32_t id = (uint32_t)strtoul(args[1].c_str(), nullptr, 10);
        float dmg = (float)atof(args[2].c_str());
        std::vector<LocalCandidate> cands;
        std::unordered_map<uint32_t, game::LiveRef> refs;
        gather_local_candidates(cands, refs);
        void* target = nullptr;
        uint32_t hit_serial = 0, hit_host = 0;
        for (const auto& c : cands) {
            if (c.dead)
                continue;
            uint32_t hk = g_pairing.host_for_local(c.local_id);
            if (c.local_id == id || hk == id || (uint32_t)c.class_id == id) {
                target = game::live(refs[c.local_id]);
                hit_serial = c.local_id;
                hit_host = hk;
                if (target)
                    break;
            }
        }
        if (!target)
            return std::string(head) + "no living actor matching " + args[1] + "\n";
        float before = game::health(target);
        game::hit(target, dmg, 0, game::avatar());
        float after = game::health(target);
        char ln[160];
        snprintf(ln, sizeof ln, "hit serial=%u host_key=%u dmg=%.1f hp=%.1f->%.1f\n", hit_serial, hit_host, dmg, before,
                 after);
        return std::string(head) + ln;
    }

    if (args[0] == "kill" && args.size() >= 2) {
        uint32_t id = (uint32_t)strtoul(args[1].c_str(), nullptr, 10);
        std::vector<LocalCandidate> cands;
        std::unordered_map<uint32_t, game::LiveRef> refs;
        gather_local_candidates(cands, refs);
        void* target = nullptr;
        uint32_t ser = 0;
        for (const auto& c : cands) {
            if (c.dead)
                continue;
            uint32_t hk = g_pairing.host_for_local(c.local_id);
            if (c.local_id == id || hk == id || (uint32_t)c.class_id == id) {
                target = game::live(refs[c.local_id]);
                ser = c.local_id;
                if (target)
                    break;
            }
        }
        if (!target)
            return std::string(head) + "no living actor matching " + args[1] + "\n";
        float hp = game::health(target);
        game::apply_damage(target, hp + 1000.f, 2, game::avatar());
        if (!game::is_dead(target))
            game::play_death(target);
        char ln[128];
        snprintf(ln, sizeof ln, "killed serial=%u dead=%d hp=%.1f\n", ser, (int)game::is_dead(target), game::health(target));
        return std::string(head) + ln;
    }

    if (args[0] == "spawn_extra") {
        // Test helper: spawn an unpaired scenario creature with an existing scenario creature's species/class/marker
        // (or avatar's species + class 0 in its own herd) so tests can verify adventure.guest_extras 5 s expiry.
        void* av = game::avatar();
        if (!av)
            return std::string(head) + "no avatar\n";
        std::vector<LocalCandidate> cands;
        std::unordered_map<uint32_t, game::LiveRef> refs;
        gather_local_candidates(cands, refs);
        void* tmpl = nullptr;
        int32_t cls = 0;
        void* marker = nullptr;
        for (const auto& c : cands) {
            if (void* o = game::live(refs[c.local_id])) {
                tmpl = o;
                cls = c.class_id;
                marker = skg::field<void*>(o, kScenarioMarkerOff);
                break;
            }
        }
        void* sp = tmpl ? game::species_profile(tmpl) : game::species_profile(av);
        void* herd = tmpl ? game::herd_of(tmpl) : game::create_herd(game::position(av), sp);
        net::Vec3 p = game::position(av);
        p.x += 20.f; // > 12 m away so it stays unpaired
        void* c = (sp && herd) ? game::spawn_creature(p, sp, herd) : nullptr;
        if (!c)
            return std::string(head) + "spawn_extra failed\n";
        skg::field<void*>(c, kScenarioMarkerOff) = marker;
        skg::field<int32_t>(c, kScenarioClassOff) = cls;
        char ln[128];
        snprintf(ln, sizeof ln, "spawned extra serial=%u class=%d pos=(%.2f %.2f %.2f)\n",
                 game::object_serial(c), cls, p.x, p.y, p.z);
        return std::string(head) + ln;
    }

    return std::string(head) +
           "usage: coop.adventure [status | goals | actors | bodies | act <n> | place <hex> | credit <slot> | "
           "state <5|6> | hit <id> <dmg> | kill <id> | spawn_extra]\n";
}

} // namespace adventure
