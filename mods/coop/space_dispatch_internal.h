// Internal declarations shared between spacecoop.cpp and the split MSG_SPACE handler TUs
// (space_msg_events.cpp, space_msg_world.cpp, space_msg_combat.cpp) for Stage E3.
// Keeps spacecoop_internal.h untouched and preserves all single-entry dispatch invariants.
#pragma once

#include "spacecoop_internal.h"
#include "space_adv_dbpf_logic.h"
#include "space_logic.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace spacecoop {

// ---------------- Events & Missions shared state (space_msg_events.cpp) ----------------
struct MapEventInfo {
    uint8_t origin = 0;
    uint8_t kind = 0; // 0 = raid, 1 = eco_disaster, 2 = partner_mission
    uint32_t star = 0;
    uint32_t planet = 0;
    uint16_t remaining = 0;
};

struct ActiveMapEvent {
    MapEventInfo info;
    uint32_t source_planet = 0;
    double updated_at = 0.0;
    uint32_t eco_species = 0;
};

struct PendingAdvMission {
    uint8_t origin = 0;
    wire::space_core::AdvMission msg;
    uint32_t epoch = 0;
    double queued_at = 0.0;
};

struct PartnerMissionClaim {
    uint8_t origin = 0;
    uint32_t owner_pol = 0;
    uint32_t mission_id = 0;
};

struct PendingMissionMsg {
    uint8_t origin = 0;
    wire::space_core::Mission msg;
};

constexpr size_t kPendingMissionsMax = 64;
constexpr uint8_t kAdvDbpfSubAsk = spaceadv::kSubAsk;
constexpr uint8_t kAdvDbpfSubChunk = spaceadv::kSubChunk;
constexpr size_t kMaxAdvMountedDbs = 32u;

extern bool g_events_eco_ui_fix;
extern bool g_adv_mission_fix;
extern bool g_mission_sync_fix;
extern std::unordered_map<uint64_t, ActiveMapEvent> g_partner_events;
extern std::string g_last_raid_text;
extern uint32_t g_tut_sync_rx;
extern uint8_t g_tut_host_mask;
extern bool g_tut_host_valid;
extern uint32_t g_partner_colonize_tut_epoch;
extern std::unordered_map<uint32_t, double> g_partner_mission_cooldown;
extern std::unordered_map<uint32_t, PartnerMissionClaim> g_partner_mission_claimed;
extern spacelogic::EpochQueue<PendingMissionMsg> g_pending_missions;
extern bool g_missions_flush_queued;
extern spacelogic::AdvDbpfAsm g_adv_dbpf_asm;
extern std::unordered_map<uint32_t, double> g_adv_dbpf_asked;
extern std::unordered_map<uint32_t, void*> g_adv_mounted_dbs;
extern std::vector<PendingAdvMission> g_pending_adv_missions;
extern uint32_t g_adv_missions_rx;
extern uint32_t g_mission_claims_rx;

uint64_t map_event_key(uint8_t origin, uint8_t kind, uint32_t planet);
uint8_t* mission_mgr();
void schedule_tut_sync_apply();
void flush_pending_missions_task(void*);
void defer_world_op(std::function<void()> fn);
void send_adventure_dbpf(uint8_t to_peer, uint32_t scenario_id, uint32_t group_id);
bool mount_adventure_dbpf(uint32_t scenario_id, const std::vector<uint8_t>& pkg_bytes);

// ---------------- World / Terraforming / Superweapon shared state (space_msg_world.cpp) ----------------
enum SuperweaponOp : uint8_t { SW_GENESIS = 1, SW_BUSTER_DET = 2, SW_BUSTER_FIN = 3, SW_MONOLITH = 4 };
enum PlaceObjOp : uint8_t { PO_BUILDING = 1, PO_UBER_TURRET = 2, PO_TERRAIN_STAMP = 3, PO_SANCTUARY = 4 };

constexpr uint32_t kMsgBusterFinish = 0x066605A6u;
constexpr uint32_t kMsgBusterDetonate = 0x0668AF00u;
constexpr uint32_t kMsgSupersizer = 0x06565534u;
constexpr uint32_t kPropWildlifeSanctuary = 0x405DC1DFu;
constexpr size_t kPendingBustersMax = 64;
constexpr size_t kPendingPlanetRenamesMax = 64;

using ToolMsg_t = bool(SK_THISCALL*)(void*, uint32_t, uint32_t*);
using RecordSetName_t = void(SK_THISCALL*)(void*, const void*);

struct QueuedPlaceObj {
    uint8_t origin = 0;
    uint8_t op = 0;
    uint32_t planet = 0;
    uint32_t prop_id = 0;
    float pos[3] = {};
    float health = 1.0f;
    uint8_t xf[0x38] = {};
};

struct PendingMonolith {
    uint8_t origin = 0;
    std::array<float, 3> pos{0.f, 0.f, 0.f};
    std::array<uint32_t, 3> species{0u, 0u, 0u};
};

extern ToolMsg_t o_ToolMsg;
extern RecordSetName_t o_PlanetSetName, o_StarSetName;
extern uintptr_t a_StartGenesis;
extern void* g_tool_listener;
extern bool g_applying_world_tool;
extern bool g_rename_sync_fix;
extern bool g_applying_rename;
extern uint32_t g_sw_rx;
extern uint32_t g_po_rx;
extern uint32_t g_rename_rx;
extern uint32_t g_remote_genesis_pid;
extern double g_remote_genesis_until;
extern spacelogic::EpochSet g_pending_busters;
extern std::unordered_map<uint32_t, std::vector<QueuedPlaceObj>> g_pending_place_objs;
extern std::unordered_map<uint32_t, PendingMonolith> g_pending_monoliths;
extern std::unordered_map<uint32_t, std::u16string> g_pending_planet_renames;
extern uint32_t g_pending_planet_renames_epoch;

void* active_high_lod();
void record_destroyed_planet(uint32_t pid);
void probe_tool_listener();
void apply_monolith_on_planet(uint32_t pid, const PendingMonolith& pm);
void apply_monolith_species(uint8_t origin, uint32_t pid, const uint32_t sp[3]);
void persist_monolith_object(void* rec, const float pos[3]);
void persist_monolith_uplift(uint32_t pid);
void apply_place_obj_now(const QueuedPlaceObj& q);
bool is_embassy_prop_id(uint32_t prop_id);
void persist_planet_tool_object(void* rec, uint32_t prop_id, const float pos[3], bool check_pos,
                                float health = spacelogic::kPoBuildingDefaultHealth);
void apply_sculpt(uint32_t place, uint32_t effect, const uint8_t xf_in[0x38]);
void apply_colour(uint32_t place, int ramp, uint32_t a, uint32_t b);
std::u16string utf8_to_u16(const std::string& s);
void record_custom_rename(uint8_t is_star, uint32_t id, const std::string& name);

// ---------------- Stage E3 split dispatch entry points ----------------
void handle_events_missions_msg(uint8_t kind, uint8_t origin, net::Reader& r, double now);
void handle_world_msg(uint8_t kind, uint8_t origin, net::Reader& r, double now);

} // namespace spacecoop
