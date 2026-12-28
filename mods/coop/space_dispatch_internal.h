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

// ---------------- Stage E3 split dispatch entry points ----------------
void handle_events_missions_msg(uint8_t kind, uint8_t origin, net::Reader& r, double now);

} // namespace spacecoop
