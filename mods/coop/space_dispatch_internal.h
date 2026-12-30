// Internal declarations shared between spacecoop.cpp and the split MSG_SPACE handler TUs
// (space_msg_events.cpp, space_msg_world.cpp, space_msg_combat.cpp) for Stage E3.
// Keeps spacecoop_internal.h untouched and preserves all single-entry dispatch invariants.
#pragma once

#ifndef SPACE_DISPATCH_PORTABLE_ONLY
#include "spacecoop_internal.h"
#include "space_adv_dbpf_logic.h"
#endif
#include "game.h"
#include "space_logic.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace spacecoop {

// Portable Space partner UFO flag synchronization state machine (BUG-2136).
// Uses one application path with separated desired, pending, and confirmed state,
// validates player incarnation (session_gen + slot_gen), world epoch, and live ship
// identity (LiveRef ptr + serial + noun) before committing after setter calls.
struct PartnerUfoFlagSync {
    static constexpr uint32_t kFlagBits = 10u;

    struct PeerState {
        bool has_desired = false;
        uint16_t desired_mask = 0;

        bool has_applied = false;
        game::LiveRef applied_ship{};
        uint32_t applied_epoch = 0;
        uint16_t applied_mask = 0;

        bool pending = false;
        uint32_t pending_session_gen = 0;
        uint32_t pending_slot_gen = 0;
        uint32_t pending_epoch = 0;
        game::LiveRef pending_ship{};
        uint16_t pending_mask = 0;
    };

    uint32_t session_gen = 1;
    std::array<uint32_t, 256> slot_gen{};
    std::unordered_map<uint8_t, PeerState> peers;
    bool flush_queued = false;
    uint32_t flush_token = 0;
    uint32_t flush_epoch = 0;

    PartnerUfoFlagSync() { slot_gen.fill(1u); }

    static bool live_valid(const game::LiveRef& r) { return r.p != nullptr && r.serial != 0; }
    static bool same_ship(const game::LiveRef& a, const game::LiveRef& b)
    {
        return a.p == b.p && a.serial == b.serial && a.noun == b.noun;
    }

    static void clear_applied(PeerState& st)
    {
        st.has_applied = false;
        st.applied_ship = {};
        st.applied_epoch = 0;
        st.applied_mask = 0;
    }

    bool on_flag_update(uint8_t peer_id, uint8_t bit, bool on)
    {
        if (bit >= kFlagBits)
            return false;
        PeerState& st = peers[peer_id];
        st.has_desired = true;
        if (on)
            st.desired_mask |= (uint16_t)(1u << bit);
        else
            st.desired_mask &= (uint16_t)~(1u << bit);
        return true;
    }

    template <class ResolveShip, class PostFlush>
    bool sync_peer(uint8_t peer_id, uint32_t cur_epoch, ResolveShip&& resolve_ship, PostFlush&& post_flush)
    {
        if (!cur_epoch)
            return false;
        auto it = peers.find(peer_id);
        if (it == peers.end() || !it->second.has_desired)
            return false;
        PeerState& st = it->second;
        const game::LiveRef cur_ship = resolve_ship(peer_id);
        if (!live_valid(cur_ship)) {
            clear_applied(st);
            st.pending = false;
            return false;
        }
        if (st.has_applied && (st.applied_epoch != cur_epoch || !same_ship(st.applied_ship, cur_ship)))
            clear_applied(st);
        const uint16_t confirmed = st.has_applied ? st.applied_mask : 0u;
        if (confirmed == st.desired_mask) {
            st.pending = false;
            return false;
        }
        const uint32_t cur_slot = slot_gen[peer_id];
        if (st.pending && flush_queued && flush_epoch == cur_epoch && st.pending_session_gen == session_gen &&
            st.pending_slot_gen == cur_slot && st.pending_epoch == cur_epoch &&
            same_ship(st.pending_ship, cur_ship) && st.pending_mask == st.desired_mask) {
            return false;
        }
        st.pending = true;
        st.pending_session_gen = session_gen;
        st.pending_slot_gen = cur_slot;
        st.pending_epoch = cur_epoch;
        st.pending_ship = cur_ship;
        st.pending_mask = st.desired_mask;
        if (!flush_queued || flush_epoch != cur_epoch) {
            flush_queued = true;
            flush_epoch = cur_epoch;
            ++flush_token;
            post_flush(flush_token);
            return true;
        }
        return false;
    }

    template <class ResolveShip, class PostFlush>
    void sync_all(uint32_t cur_epoch, ResolveShip&& resolve_ship, PostFlush&& post_flush)
    {
        if (!cur_epoch || peers.empty())
            return;
        for (auto& [peer_id, _] : peers)
            sync_peer(peer_id, cur_epoch, resolve_ship, post_flush);
    }

    void cancel_pending()
    {
        flush_queued = false;
        flush_epoch = 0;
        ++flush_token;
        for (auto& [_, st] : peers)
            st.pending = false;
    }

    template <class ResolveShip, class ApplyBit>
    size_t flush(uint32_t token, bool ready, uint32_t cur_epoch, ResolveShip&& resolve_ship, ApplyBit&& apply_bit)
    {
        if (token != flush_token)
            return 0;
        flush_queued = false;
        flush_epoch = 0;
        if (!ready || !cur_epoch) {
            cancel_pending();
            return 0;
        }
        std::vector<uint8_t> todo;
        todo.reserve(peers.size());
        for (const auto& [peer_id, st] : peers) {
            if (st.pending)
                todo.push_back(peer_id);
        }
        size_t applied_calls = 0;
        for (uint8_t peer_id : todo) {
            auto it = peers.find(peer_id);
            if (it == peers.end() || !it->second.pending)
                continue;
            PeerState& st = it->second;
            const uint32_t req_sgen = st.pending_session_gen;
            const uint32_t req_pgen = st.pending_slot_gen;
            const uint32_t req_epoch = st.pending_epoch;
            const game::LiveRef req_ship = st.pending_ship;
            st.pending = false;

            if (!st.has_desired || req_sgen != session_gen || req_pgen != slot_gen[peer_id] ||
                req_epoch != cur_epoch) {
                continue;
            }
            const game::LiveRef cur_ship = resolve_ship(peer_id);
            if (!live_valid(cur_ship) || !same_ship(cur_ship, req_ship)) {
                if (st.has_applied && (!live_valid(cur_ship) || st.applied_epoch != cur_epoch ||
                                       !same_ship(st.applied_ship, cur_ship))) {
                    clear_applied(st);
                }
                continue;
            }
            const uint16_t prev =
                (st.has_applied && st.applied_epoch == cur_epoch && same_ship(st.applied_ship, cur_ship))
                    ? st.applied_mask
                    : 0u;
            const uint16_t target = st.desired_mask;
            for (uint32_t b = 0; b < kFlagBits; b++) {
                const uint16_t bit = (uint16_t)(1u << b);
                if ((target & bit) != (prev & bit)) {
                    apply_bit(cur_ship.p, b, (target & bit) ? 1u : 0u);
                    ++applied_calls;
                }
            }
            auto it_after = peers.find(peer_id);
            if (it_after != peers.end() && req_sgen == session_gen && req_pgen == slot_gen[peer_id]) {
                it_after->second.has_applied = true;
                it_after->second.applied_ship = cur_ship;
                it_after->second.applied_epoch = cur_epoch;
                it_after->second.applied_mask = target;
            }
        }
        return applied_calls;
    }

    void on_player_leave(uint8_t id)
    {
        ++slot_gen[id];
        peers.erase(id);
    }

    void on_player_join(uint8_t id)
    {
        ++slot_gen[id];
        peers.erase(id);
    }

    void on_world_change()
    {
        flush_queued = false;
        flush_epoch = 0;
        ++flush_token;
        for (auto& [_, st] : peers) {
            clear_applied(st);
            st.pending = false;
        }
    }

    void on_session_end()
    {
        ++session_gen;
        for (auto& g : slot_gen)
            ++g;
        peers.clear();
        flush_queued = false;
        flush_epoch = 0;
        ++flush_token;
    }

    size_t held(uint8_t id) const { return peers.count(id); }
    bool empty() const { return peers.empty(); }
};

#ifndef SPACE_DISPATCH_PORTABLE_ONLY

// ---------------- Events & Missions shared state (space_msg_events.cpp) ----------------
using MapEventInfo = spacelogic::MapEventInfo;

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
extern std::vector<PendingAdvMission> g_pending_adv_missions;
extern uint32_t g_adv_missions_rx;
extern uint32_t g_mission_claims_rx;

uint64_t map_event_key(uint8_t origin, uint8_t kind, uint32_t planet);
uint8_t* mission_mgr();
void schedule_tut_sync_apply();
void flush_pending_missions_task(void*);
void defer_world_op(std::function<void()> fn);
void send_adventure_dbpf(uint8_t to_peer, uint32_t scenario_id, uint32_t group_id);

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

// ---------------- Combat & Tool-FX shared state (space_msg_combat.cpp) ----------------
enum WorldCombatOp : uint8_t { WC_DAMAGE = 1, WC_DESTROY_CITY = 2, WC_COLONY_OP = 3, WC_PLAYER_FX = 4 };
enum ToolFxOp : uint8_t {
    TFX_UFO_FLAG = 1,
    TFX_SOOTHING_SONG = 2,
    TFX_MIND_ERASE = 3,
    TFX_ABDUCT = 4,
    TFX_DROP_CARGO = 5,
    TFX_AOE_REPAIR = 6,
    TFX_RALLY_CALL = 7,
    TFX_STATIC_CLING = 8,
    TFX_SUPERSIZER = 9,
    TFX_HOLOGRAM = 10,
    TFX_CROP_CIRCLE = 11,
    TFX_BEAM_DOWN = 12,
    TFX_STORE_TRADE = 13,
};

struct QueuedDestroyCity {
    uint32_t epoch = 0;
    uint32_t pid = 0;
    uint32_t apol = 0;
    uint8_t origin = 0;
    uint8_t is_pl = 0;
    net::Vec3 pos{};
};

using UFOSetFlag_t = void(SK_THISCALL*)(void*, uint32_t, uint8_t);
using SoothingSong_t = void(SK_THISCALL*)(void*);

extern bool g_world_combat_fix;
extern bool g_tools_sync_fix;
extern bool g_applying_combat;
extern bool g_applying_tool_fx;
extern uint32_t g_wc_rx;
extern uint32_t g_tfx_rx;
extern uintptr_t a_DestroyCity;
extern uintptr_t a_CityRemoveBuilding, a_CityRemoveTurret, a_CityUpdate;
extern uintptr_t a_NounMgrSpace, a_CityBubblesPush, a_RemoveArtifact, a_AddArtifact;
extern UFOSetFlag_t o_UFOSetFlag;
extern SoothingSong_t o_SoothingSong;
extern std::vector<QueuedDestroyCity> g_pending_destroy_cities;
extern PartnerUfoFlagSync g_partner_ufo_flags;
extern std::unordered_map<uint8_t, double> g_aoe_repair_rx_at;
extern std::unordered_map<uint8_t, double> g_mind_erase_rx_at;
extern double g_rally_flag_until;
extern uint32_t g_rally_flag_epoch;

bool readable_vt(void* obj, size_t obj_bytes, size_t vt_bytes);
void flush_active_planet_city_data(uint32_t pid);
void clear_combatant_last_attacker(void* combat);
void clear_city_combatant_attackers(void* city);
void sync_partner_ufo_flags_peer(uint8_t peer_id);
void sync_partner_ufo_flags();

// ---------------- Stage E3 split dispatch entry points ----------------
void handle_events_missions_msg(uint8_t kind, uint8_t origin, net::Reader& r, double now);
void handle_world_msg(uint8_t kind, uint8_t origin, net::Reader& r, double now);
void handle_combat_tools_msg(uint8_t kind, uint8_t origin, net::Reader& r, double now);

#endif // SPACE_DISPATCH_PORTABLE_ONLY

} // namespace spacecoop
