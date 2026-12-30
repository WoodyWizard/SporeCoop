// Internal shared declarations between spacecoop.cpp, spacecoop_rescue.cpp, spacecoop_jump.cpp,
// and spacecoop_terra.cpp (BUG-2000).
#pragma once

#include "spacecoop.h"
#include "game.h"
#include "sporekit_game.hpp"
#include "wire/space_core.h"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace spacecoop {

extern const SkHost* H;
extern SkMod* M;
extern Ctx C;
extern bool g_ok;
extern float g_repair_dist;

template <typename T>
inline T& F(void* p, uintptr_t off)
{
    return *(T*)((uint8_t*)p + off);
}

constexpr uintptr_t kLoco = 0x34, kCombat = 0x508, kMaxHp = 0x534, kState = 0x53C, kHp = 0x540, kInvincible = 0x588,
                    kNextVel = 0x724, kAtDest = 0x74C, kDest = 0x750, kCinematic = 0x7F0, kPos = 0x38;
constexpr double kDownTime = 20.0, kRepairHold = 2.0;

enum Kind : uint8_t {
    K_DOWN = 1,
    K_RAID = 2,
    K_MISSION = 3,
    K_TERRA = 4,
    K_GIFT = 5,
    K_GIFT_BACK = 6,
    K_SCULPT = 7,
    K_COLOUR = 8,
    K_TERRA_REC = 9,
    K_ADV_MISSION = 95,
    K_MISSION_CLAIM = 96,
    K_SUPERWEAPON = 97,
    K_PLACE_OBJECT = 98,
    K_WORLD_COMBAT = 99,
    K_TOOL_FX = 100,
    K_ENTITY_RENAME = 101,
    K_ESCORT_STATE = 102
};

struct Key {
    uint32_t v[3];
};

struct DownShip {
    game::LiveRef ref;
    uint32_t epoch = 0;
};

struct TerraVals {
    float v[3];
};

using GalaxyEntered_t = void(SK_THISCALL*)(void*);
using Terra_t = void(SK_THISCALL*)(void*, void*, float);

// Shared from spacecoop.cpp
extern uintptr_t a_PlayerUFOGet, a_Context, a_ActivePlanet, a_ActiveStarRec, a_UFOExitToSpace, a_StarMgr,
    a_GetStarRecord, a_ModeSpace, a_EnterSystem,
    a_LeavePlanet, a_TravelSystem, a_PlanetCleanup, a_PlanetCleanupMgr, a_AddHealth, a_SetHealth, a_Destroyed,
    a_SetState, a_TerraA, a_TerraW, a_TerraT, a_TerraMgr, a_SpaceGame, a_AddItemByKey, a_Trading, a_CreateTrading,
    a_AddMoney, a_PlayerEmpire, a_CinematicMgr, a_MessageMgr, a_MissionMgr, a_SetFlightSchool, a_SetMission201,
    a_CreateMission, a_MissionSetTarget, a_MissionAccept,
    a_RequirePlanets, a_GetPlanetRecords, a_EmpireRequireHome, a_HomePlanetRec, a_CommMgrGet, a_CommRemovePtr,
    a_MarkMissionCompleted, a_AdvanceEmpireMission, a_HasMissionsAvail, a_SetTechLevel, a_TScore;

extern std::unordered_map<uint8_t, double> g_partner_down;
extern uint32_t g_rescues, g_lost, g_raids_seen, g_raids_told, g_raid_bonus, g_missions_sent, g_tools_got,
    g_terra_sent, g_terra_got, g_gifts_sent, g_gifts_got, g_jumps, g_jump_rivals_blocked, g_respawns_forced;
extern std::unordered_map<uint8_t, uint32_t> g_last_star;
extern bool g_applying;
extern float g_terra_acc[3];
extern uint32_t g_terra_planet;
extern double g_terra_last;

bool connected();
bool cinematic_playing();
bool in_space();
void* my_ufo();
net::Vec3 ufo_pos(void* u);
float repair_distance(const net::Vec3& a, const net::Vec3& b);
uint32_t star_of(uint32_t place);
bool coop_bonuses_allowed();
std::vector<Partner> partners_here(bool friends = true);
std::vector<Partner> helpers_here();
void send(uint8_t kind, const net::Writer& body);
void send_to(uint8_t peer, uint8_t kind, const net::Writer& body);
std::string name(uint8_t id);
uint32_t player_pol();

// spacecoop_rescue.cpp
extern unsigned g_disable_off;
extern double g_down_until, g_repair_t, g_last_down;
extern bool g_down, g_down_fresh, g_helper_fix, g_repair_fix;
extern DownShip g_down_ship;
extern bool g_down_has_pos, g_invincible_owed;
extern uint32_t g_down_world_ends, g_down_owed_cleared, g_down_owed_dropped;
extern uint32_t g_down_other_ship, g_down_other_cleared;
extern bool g_rescue_button_fix;
void note_down_ship(void* u);
void clear_down_invincible();
void cancel_down_end_on_session_end();
void down_owed_tick();
void down_world_tick(double now);
void down_tick(double now);
void respawn_tick(double now);

// spacecoop_jump.cpp
extern bool g_jump_fix, g_jump_ally_fix, g_down_jump_fix, g_star_fix, g_jump_old;
extern uint32_t g_down_jumps_refused, g_star_oob, g_star_oob_read, g_galaxy_msgs_skipped;
extern GalaxyEntered_t o_GalaxyEntered;
void __fastcall h_GalaxyEntered(void* self, void*);
bool space_rivals_active();
bool partner_is_jump_ally(uint8_t me, uint8_t peer_id);
std::string travel_to(uint32_t star, bool force = false);

// spacecoop_terra.cpp
extern Terra_t o_Terra[3];
extern uint32_t g_terra_rec_place, g_terra_rec_sent, g_terra_rec_got, g_terra_rec_set;
extern double g_terra_rec_until, g_terra_rec_last_send;
extern float g_terra_rec_last[3];
extern bool g_terra_late_fix;
extern std::unordered_map<uint32_t, TerraVals> g_terra_kept, g_terra_pending;
extern std::unordered_map<uint8_t, uint32_t> g_terra_partner_star;
extern uint32_t g_terra_epoch, g_terra_pended, g_terra_pend_applied, g_terra_resent;
extern double g_terra_late_last;
extern uintptr_t a_TerraSetActive;
extern uint32_t g_terra_enabled, g_terra_refused, g_terra_rec_skipped;
bool block_non_owner_homeworld(uint32_t pid);
bool rivals_world_packet_allowed(uint8_t origin, uint32_t pid);
void SK_THISCALL h_TerraA(void* tm, void* p, float d);
void SK_THISCALL h_TerraW(void* tm, void* p, float d);
void SK_THISCALL h_TerraT(void* tm, void* p, float d);
void* active_planet_record();
void terra_tick(double now);
void apply_terra(uint32_t planet_place, const float d_in[3]);
void* planet_record_checked(uint32_t planet);
bool apply_terra_rec(uint32_t planet_place, const float v[3]);
void on_terra_rec(uint32_t planet_place, const float v[3]);
void drain_deferred_terra_recs(bool in_space_now);
void clear_deferred_terra_recs();
void send_terra_rec(uint32_t planet, const TerraVals& t);
void send_terra_rec_to(uint8_t peer, uint32_t planet, const TerraVals& t);
void clear_remote_terra_diplo();
bool is_remote_genesis_active();

} // namespace spacecoop
