// The internals of the Civ module (civ.cpp) that its other files share: civ_tables.cpp (the vehicle tables and
// the snapshot receiver, C1 / C4 of 0.7.15) and civ_debug.cpp (the coop.civ console command). Included only by
// mods/coop/civ*.cpp. C8 of 0.7.15 (BUG-1164): moved out of civ.cpp without edits;
// docs/01-architecture.md#arch-civ-registry.
#pragma once

#include "civ.h"
#include "call_guard.h"
#include "civ_logic.h"
#include "squadron.h"
#include "lifecycle.h"
#include "busy_model.h"
#include "world_id.h"
#include "mirror_registry.h"
#include "player_life.h"
#include "census.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include "game.h"
#include "gamefixes.h"
#include "shared.h"
#include "stage_epoch.h"
#include "modes.h"
#include "net/held_cmds.h"
#include "net/ids.h"
#include "net/interp.h"
#include "net/validate.h"
#include "net/snapshot_rx.h"
#include "sporekit_game.hpp"
#include "fixes.h"
#include "settings.h"
#include "fields.h"
#include "creations.h"
#include "savestrip.h"
#include "world.h"
#include "owner_claims.h"
#include "autosave_glue.h"
#include "store.h"

using skg::thiscall;
using skg::vcall;

namespace tribe {
extern bool g_cycle_order_fix; // net.cycle_order (BUG-0612)
}

namespace civ {

extern const SkHost* H;
extern SkMod* M;
extern Ctx C;
extern bool g_ok;

// ---- layout (docs/re/civ.md) ----
// the city planner (docs/re/civ.md#civ-planner-sell-back, BUG-1532): the object in the hand, the plot under it (-1:
// none), the hand's "Sell For" flag (dropped so, the planner sells it back)
constexpr uintptr_t kEdHand = 0xC0, kEdHover = 0xFC, kSpSell = 0x6E;
constexpr uintptr_t kVSpatial = 0x34, kVPos = 0x38, kVRot = 0x44, kVSelected = 0xA0, kVVel = kVSpatial + 0x1C8,
                    kVHp = 0x540, kVLoco = 0xB1C, kVPurpose = 0xB20, kVUnderAttack = 0xBCC, kVDead = 0xBCD,
                    kPol = 0x30, kVOrders = 0xB68;
constexpr uintptr_t kCityPos = 0x124, kCitySpecialty = 0x540, kCitySlots = 0x43C, kCityCiv = 0x590,
                    kCityCapture = 0x748, // + 4: capturing political id
                    kCityBuildings = 0x340, kBuildingState = 0x120 + 0x34; // combatant state, 2 = destroyed
constexpr uint8_t kShared = 0xFD; // a city everybody may use (the capital while cities < players)
constexpr uintptr_t kCivCities = 0x9C;
constexpr uint32_t kMsgActivated = 0x287259F6, kBtnLand = 0x62D6902, kBtnWater = 0x62D6908, kBtnAir = 0x62D690F,
                   kBtnPlanner = 0x62D5618, kBuildingType = 0x0E9CB8BA, kCityNoun = 0x018C43E8u;

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }

// the diagnostic counters (coop.civ, coop.civ tables / status lines, the tests read them; never reset by a session
// or world change, as before C8 of 0.7.15, BUG-1164)
struct Counters {
    uint32_t away_orders = 0;
    uint32_t planner_held = 0, planner_kills_held = 0, planner_picks_refused = 0;
    uint32_t planner_stale_refused = 0;
    uint32_t probe_frames = 0, probe_stale_reads = 0, probe_stale_cities = 0, probe_seen = 0;
    uint32_t cards_skipped = 0, owner_unknown = 0;
    uint32_t kept_restored = 0, kept_saved = 0; // tests
    uint32_t gifts = 0;
    uint32_t claim_cities = 0, claim_vehs = 0, claims_held = 0, claims_back = 0;
    uint32_t world_resets = 0;
    uint32_t cmd_gone = 0;
    uint32_t cmds_done = 0, cmds_rejected = 0, builds_sent = 0, unselected = 0, buys_refused = 0;
    uint32_t orphans_given = 0;
    uint32_t veh_stale = 0;
    uint32_t last_chunks = 0, max_chunk = 0; // host: chunks per cycle, largest chunk (bytes)
    uint32_t mirror_place_skipped = 0, away_ground_checks = 0;
    unsigned creature_near = 0, creature_moves = 0; // BUG-0970: guest creature orders mapped to a near one / a move
    uint32_t turret_shots_seen = 0, turret_fired = 0, bad_comb = 0; // host: turret shots noted; guest: copies fired, bad combatants
    uint32_t shots_tgt_wanted = 0, shots_tgt_found = 0;
    uint32_t shots_notarget = 0; // guest: shots not fired, their target is not in this game (BUG-0534)
    uint32_t shots_tried = 0, shots_refused = 0; // host: FireTool calls that made no shot; guest: FireTool false
    uint32_t shot_stops_seen = 0, shot_released = 0;
    uint32_t tribes_tx = 0, tribes_rx = 0, tribes_removed = 0;
    uint32_t hits_guest = 0, hits_noatt = 0; // guest: TakeDamage calls in Civ seen by the hooks, without an attacker
    uint32_t removed_local = 0; // the guest's own vehicles removed (civ_ai_spawn: not the host's departed ones)
    uint32_t created = 0, removed = 0, cmds_sent = 0, builds_in = 0, captures_in = 0, orders_dropped = 0, growth_blocked = 0, nodes_in = 0;
    unsigned build_skipped = 0;
    uint32_t space_builds_sent = 0, space_builds_in = 0, space_builds_away = 0, space_builds_failed = 0;
    uint32_t space_planner_dropped = 0; // planner buildings taken away again before the planner closed (not sent)
    uint32_t space_planner_sync_sent = 0, space_planner_sync_in = 0, space_planner_sync_applied = 0,
             space_planner_sync_persisted = 0;
    uint32_t space_city_written = 0;
    uint32_t cities_founded = 0, cities_in = 0, cities_blocked = 0, cities_caught_up = 0;
    uint32_t roads_sent = 0, roads_in = 0, roads_added = 0, roads_failed = 0;
    uint32_t income_blocked = 0;
    uint32_t world_cmds_dropped = 0; // host: BUG-1478 superweapon / city purchase / capture of a guest elsewhere
    uint32_t ai_spawns_blocked = 0;
    uint32_t credit_by[4] = {}; // host: captures credited by command, hit, siege, nearest vehicle
    uint32_t away_captures_sent = 0;
    uint32_t joint_hits = 0, military_hits = 0, religious_boosts = 0, alarms = 0, votes = 0;
    uint32_t siege_npc = 0;
    uint32_t city_buys_sent = 0, city_buys_done = 0, city_buys_refused = 0;
    uint32_t spec_asked = 0, spec_shown = 0, spec_answered = 0, spec_applied = 0, spec_rejected = 0,
             spec_unpaused = 0; // BUG-1175
    uint32_t boost_restored = 0; // tests: boosts put back on a living vehicle that left the tables (BUG-0773)
    uint32_t sw_refused = 0;
    unsigned sw_unvoted = 0; // superweapons fired without a vote (civ.superweapon_vote off; coop.civ sw_unvoted)
    uint32_t turrets_blocked = 0, turrets_added = 0, turrets_removed = 0, turret_tx = 0, turret_rx = 0;
    unsigned probe_hits = 0;
    uint32_t captions_closed = 0;
    uint32_t caption_arms = 0; // tests
    uint32_t build_refunds = 0;
    unsigned bfix_logged = 0, host_offslot_logged = 0;
    uint32_t bfix_off_slot = 0; // BUG-0602: rebuilt here more than 4 m from the host's spot
    uint32_t bfix_moved = 0;
    uint32_t hp_tx = 0, hp_rx = 0, hp_lowered = 0, hp_raised = 0, hp_nomatch = 0;
    uint32_t build_orphans = 0;
    uint32_t bfix_added = 0, bfix_removed = 0, ruins_differ = 0, ruins_in = 0;
    uint32_t save_stripped = 0;
    unsigned veh_design_checked = 0, veh_design_fallback = 0;
    unsigned bound_redesigned = 0;
    unsigned wait_design = 0, wait_design_spared = 0; // BUG-1481: candidates waiting for the design answer, spared
    unsigned bld_rekeys = 0, bld_pending = 0, bld_restored = 0;
    uint32_t founds_outside = 0; // BUG-0319 diagnostics: city foundings received outside the Civ mode
    uint32_t space_held_built = 0, space_relayed = 0, space_relay_in = 0;
    uint32_t space_place_seen = 0;
    uint32_t world_checks_fired = 0;
    uint32_t kin_tx = 0, kin_rx = 0, burst_arms = 0; // BUG-0438: 20 Hz vehicle kinematics and loss-burst windows
    uint32_t ff_orders = 0, ff_hits = 0, ff_blocked = 0; // BUG-0899: Civ friendly fire
};
extern Counters g_n;

struct HV {
    uint8_t owner;
    uint32_t pol; // the vehicle's political id when it was listed (BUG-0059: a reused address)
    // BUG-0438: host-side previous sample for finite-difference fallback & moving/stop-tail detection
    net::Vec3 prev_pos{}, last_kin_pos{};
    double prev_t = 0.0, last_moving_at = 0.0;
    bool have_prev = false, have_kin = false;
};
// host: an entry of the table (id: its net id, v: its vehicle, serial: v's cGameData::mID when it was listed (BUG-0951:
// a reused address of the same nation too), h: its data)
struct HvRef {
    uint16_t id = 0;
    void* v = nullptr;
    uint32_t serial = 0;
    HV* h = nullptr;
    explicit operator bool() const { return h != nullptr; }
};
constexpr uint32_t kVehicleNoun = 0x18C6DE8;
struct GV { // (its vehicle and the vehicle's serial are the registry entry's ref)
    uint8_t owner = 0xFE, purpose = 0, loco = 0;
    uint32_t pol = 0;
    net::Vec3 pos;
    net::Quat rot;
    float hp = 0;
    double seen = 0;
    net::VelocityEstimate est; // vehicles snapshots carry no velocity
    bool listed = false;       // seen in the game's vehicle list (a new one joins it a little later)
    // BUG-0186 diagnostics (coop.civ on the guest): how far the vehicle was from where guest_tick put
    // it one frame before (the game moved it: collision, its own locomotion), the largest of that in
    // the last 5 s, and how far it was from where it should be
    net::Vec3 put{};
    bool has_put = false;
    float pushed = 0, pushed_max = 0, err = 0;
    double pushed_at = 0;
    float host_top = -1.f; // BUG-0787: the host vehicle's top speed from the last snapshot, -1 = not sent
    double kin_at = -100.0; // BUG-0438: last local time kVehKinChunk updated this vehicle's velocity
    double rollover_at = -100.0; // BUG-2045: last local time Combatant_ShowRollover triggered for this mirror
};
constexpr uint32_t kCreatureNoun = 0x018EB45E; // cCreatureAnimal: the wild creatures (not synced in Civ, BUG-0970)
constexpr uint32_t kBuildingModelType = 0x2399BE55;

struct Target {
    uint8_t kind = 0; // 0 none, 1 vehicle id, 2 host city index, 3 object by noun + position
    uint16_t id = 0;
    uint32_t noun = 0;
    net::Vec3 pos;
};
enum : uint8_t { CMD_ORDER = civlogic::kCmdOrder, CMD_MOVE = civlogic::kCmdMove,
                 CMD_BUY = civlogic::kCmdBuy, CMD_BUILD = 3, CMD_GIVE = civlogic::kCmdGive, CMD_SPACE_BUILD = 5 };
// (also 5 the superweapon request, 6 CMD_BUYCITY (BUG-0877) and 7 CMD_CAPTURE (BUG-0878), written as numbers
// where they are sent above this line)
struct LastOrder {
    int type = -1;
    uint8_t kind = 0;
    uint16_t id = 0;
    uint32_t noun = 0;
};
struct Route {
    void* partner;
    void* obj;
    int type;
};
struct SpecialtyAsk {
    uint8_t ci;
    int type;
};
struct Boost {
    float orig;
    double until;
    uint32_t pol = 0; // the vehicle's nation when it was boosted (BUG-0773: restore only on that vehicle)
    float mult = 1.5f; // GD-60: 1.5x for teammates/shared capital, 1.25x for defending city owner's own vehicles
};
struct KeptCity {
    net::Vec3 pos;
    std::string owner; // the player's name; "" = the shared capital
    bool gifted, captured;
};
// tests (BUG-0951, class BUG-0426): mirror <id>'s vehicle is removed by the game (the disband path, kill_local: no
// bookkeeping of ours, the mirror still names it), then once a frame a vehicle of the same purpose and locomotion is
// made for this guest's own civilization (the game's own design), 40 m away, removed again unless it is at the freed
// address, until the game gives it that block
struct VehHunt {
    uint8_t* target = nullptr;
    uint16_t id = 0;
    int left = 0, tries = 0, purpose = 0, loco = 0;
    net::Vec3 at{};
    void* hit = nullptr;
    uint32_t hit_serial = 0;
};
// BUG-0766 / BUG-0884: a colony building for a planet this game is not on yet (host: a guest's; guest: the host's)
struct SpaceBuild {
    int from;
    uint32_t place, noun, world;
    net::Vec3 cp, p;
    double tried = 0;    // the first time it found no free plot here (0 = not yet)
    double next_try = 0; // then the next try
    bool relayed = false; // BUG-1733: already relayed to other guests while host was away
};
using AddTurret_t = bool(__fastcall*)(void*); // BUG-1722: City_AddTurret returns bool in AL (upper 24 bits of EAX dirty)

using ToolMouseUp_t = int(SK_THISCALL*)(void*, void*);

using VTakeDamage_t = int(SK_THISCALL*)(void*, float, uint32_t, int, const void*, void*);

struct LocalFire {
    uint32_t calls = 0, fired = 0;
    uintptr_t owner_vt = 0;
};

struct Shot {
    uint8_t kind = 0;   // 1 vehicle (host net id), 3 turret (its position)
    uint16_t id = 0;
    net::Vec3 at{};     // turret: where it stands
    net::Vec3 aim{};
    uint8_t tkind = 0;  // its target (FireTool's, a spatial: object + 0x34): 0 none, 1 vehicle id, 3 noun + position
    uint16_t tid = 0;
    uint32_t tnoun = 0;
    net::Vec3 tpos{};
    double seen = -100; // host: the last FireTool; guest: until when it fires
    double tried = -100; // guest: the last FireTool of the mirror
    uint8_t count = 0;   // BUG-0530: host: the shots that left (FireTool true); guest: the host's count
    uint8_t done = 0;    // guest: the host's shots this game fired (FireTool true)
    bool counted = false; // guest: a list of the host's fired shots (chunk kShotChunkFired)
    bool stopped = false; // BUG-0530: the host's game stopped this weapon (cToolManager::OnMouseUp)
    bool released = false; // guest: this game's copy of the weapon was stopped too
};

using SpawnNextCity_t = bool(SK_THISCALL*)(void*, int, void*);

struct BldRekey {
    uint32_t orig[3];
    uint32_t ours;
    uint32_t serial = 0; // BUG-1727: cGameData::mID serial to prevent raw-pointer ABA reuse
};

using AddMoney_t = void(SK_THISCALL*)(void*, float, int);

using CityBuy_t = void(SK_THISCALL*)(void*, uint32_t, float);

using SetMoveOrder_t = int(SK_THISCALL*)(void*, float, float, float, int);

using SetOrder_t = int(SK_THISCALL*)(void*, void*, int, int);

struct HeldBuild {
    uint8_t from;
    void* city;
    uint32_t noun;
    net::Vec3 pos;
    float paid = 0; // BUG-0807: what the guest paid for it in its planner
};

struct PendingCapture {
    uint8_t owner;
    double at;
};

// ---- the vehicle tables (civ_tables.cpp) ----
extern mirror::Registry<uint16_t, HV> g_hvr;
extern mirror::Registry<uint16_t, GV> g_gvr;
extern net::SnapshotReceiver<uint16_t> g_rx;

// guest: a mirror (v: its local vehicle or null, serial: v's cGameData::mID when it was bound)
struct GvRef {
    uint16_t id = 0;
    GV* g = nullptr;
    void* v = nullptr;
    uint32_t serial = 0;
    explicit operator bool() const { return g != nullptr; }
};

HvRef hv_find(void* v);
std::string shot_probe();          // civ_shots.cpp: tests (BUG-1322)
std::string shot_listed_status(); // civ_shots.cpp (BUG-1322)
HvRef hv_by_id(uint16_t id);
size_t hv_count();
uint16_t hv_add(void* v, uint8_t owner);
void hv_drop(uint16_t id);
void hv_clear();
GvRef gv_find(uint16_t id);
GvRef gv_at(uint16_t id);
bool gv_id_of(void* v, uint16_t& id);
GvRef gv_of(void* v);
bool gv_bound(void* v);
bool gv_ok(const GvRef& x);
void* gv_live(uint16_t id);
size_t gv_count();
void gv_bind(uint16_t id, void* v, bool made);
void gv_unbind(uint16_t id);
void gv_clear();
bool kill_waiting(void* v);
void kill_wait(void* v, uint32_t serial);
size_t kill_waiting_count();

template <class Fn>
static void hv_each(Fn&& fn)
{
    g_hvr.for_each([&](auto& e) {
        if (e.ref.p)
            fn(HvRef{e.id, e.ref.p, e.ref.serial, &e.data});
    });
}

template <class Fn>
static void gv_each(Fn&& fn)
{
    g_gvr.for_each([&](auto& e) { fn(GvRef{e.id, &e.data, e.ref.p, e.ref.serial}); });
}

// ---- civ.cpp's state and functions the other files use ----
extern uintptr_t a_CivByPol;
extern uintptr_t a_GetAllCivs;
extern uintptr_t a_GetMoney;
extern uintptr_t a_EditorPickUp;
extern uintptr_t a_VehicleRemove;
extern uintptr_t a_DestroyInst;
extern uintptr_t a_AddTradeRoute;
extern uintptr_t a_AddTurret;
extern uintptr_t a_CombatantDamage;
extern uintptr_t a_DesignId;
extern uintptr_t a_DesignKey;
extern uintptr_t a_DestroyBuilding;
extern uintptr_t a_Die;
extern uintptr_t a_OrderStamp;
extern uintptr_t a_PushEvent;
extern uintptr_t a_SetMoveOrder;
extern uintptr_t a_SetOrder;
extern uintptr_t a_SetSelected;
extern uintptr_t a_SlotsLeft;
extern uintptr_t a_SpawnVehicle;
extern AddTurret_t o_AddTurret;
extern bool g_fix_away;
extern uint64_t g_exist_frame;
extern void* g_editor;
extern bool g_fix_planner_stale;
extern bool g_planner_probe;
extern int g_met;
extern std::unordered_map<void*, uint8_t> g_city_owner;
extern std::vector<void*> g_host_cities;
extern std::unordered_set<void*> g_city_gifted;
extern std::unordered_set<void*> g_city_captured;
extern bool g_fix_owners_kept;
extern std::map<std::string, std::vector<KeptCity>> g_kept_cities;
extern std::string g_kept_key;
extern bool g_store_fix;
extern std::unordered_map<void*, std::string> g_city_claim;
extern std::unordered_map<void*, std::string> g_veh_claim;
extern uint32_t g_claims_serial;
extern bool g_cities_matched;
extern bool g_vehs_matched;
extern uint16_t g_next_id;
extern bool g_veh_hold;
extern size_t g_chunk_budget;
extern bool g_applying;
extern LastOrder g_last_order;
extern bool g_fix_cities;
extern std::map<uintptr_t, uint32_t> g_local_spawns;
extern bool g_fix_aispawn;
extern uint8_t g_hit_by;
extern std::unordered_map<void*, std::unordered_map<uint8_t, double>> g_siege;
extern std::unordered_set<void*> g_joint_told;
extern bool g_fix_specialty_buyer;
extern std::deque<SpecialtyAsk> g_spec_queue;
extern int g_spec_open;
extern void* g_spec_took_at; // BUG-1479 (tests)
extern std::unordered_map<void*, Boost> g_boost;
extern std::unordered_map<void*, double> g_alarm_at;
extern int g_sw_last_req;
extern int g_sw_fired;
extern bool g_fix_caption;
extern double g_caption_wait;
extern double g_caption_armed;
extern const char* g_build_fail;
extern bool g_fix_build_money;
extern std::unordered_map<void*, int> g_bfix_seen;
extern bool g_veh_force;
extern uint32_t g_veh_force_key[3];
extern VehHunt g_vh;
extern bool g_veh_lifetime_fix;

std::vector<void*> all_cities();
std::vector<void*> all_vehicles();
void boost_tick(double now);
void* build_in_city(void* city, uint32_t noun, const net::Vec3& pos, bool pay);
uint32_t building_design_id(uint32_t type);
bool city_listed(void* c);
net::Vec3 city_pos(void* c);
bool exists(void* v);
void guest_tick(double now);
void SK_CDECL h_AddCapture(void* ctx, void* city, void* meter, uint32_t owner, float dmg, uint32_t att, bool f);
int SK_THISCALL h_Capture(void* city, uint32_t pol, int type, int a3, int a4, int a5);
bool SK_THISCALL h_FireSW(void* civ, int type, const float* target);
void SK_THISCALL h_OnAttacked(void* city, int kind, uint32_t att);
bool has_route(void* a, void* b);
std::string host_buildings_list();
void* host_buy(void* city, int loco);
void queue_spec_pick(uint8_t from);
void restore_spec_pick(uint8_t from);
void clear_spec_picks();
void post_spec_pick(uint8_t from);
bool host_city_transfer_pending(void* city);
void host_command(uint8_t from, net::Reader& r, net::HeldCommands* pending = nullptr);
int host_index_of_city(void* c);
bool is_guest();
bool is_host();
uint8_t player_of_combatant(void* att); // the player whose vehicle a combatant is, 0xFF none (civ.cpp)
void kill_local(void* v);
bool local_play();
bool guest_holds();                // BUG-1478 (CIV-5): a guest in the host's Civ world (civlogic::guest_holds)
extern bool g_local_play_gate_fix; // civ.local_play_gate
extern bool g_income_cause_fix;    // civ.income_cause (BUG-1236)
void* local_vehicle(uint16_t id);
bool movie_playing();
void* nm();
uint8_t owner_of_city(void* c);
void* planner_city();
void planner_moved(std::vector<void*>& out);
bool planner_pick_ok(void* ed, void* sp);
void* player_civ();
// civ_species.cpp (WP-C1, BUG-1273): the citizens of a city of its owner's species
bool species_init();
void species_tick(double now);
std::string species_debug();
uint32_t pol_of(void* o);
std::string push_probe();
void request_buy(void* city, int loco);
std::vector<Route> routes_of(void* city);
void send_cmd(net::Writer& w);
void* space_build_here(const SpaceBuild& sb, bool quiet = false);
void space_write_city(void* city);
std::vector<std::pair<void*, net::Vec3>> tribes_here();
std::vector<std::pair<void*, net::Vec3>> turrets_of(void* city);
uint32_t type_for_noun(uint32_t noun);
std::vector<void*> vec_of(void* v);
std::string veh_hunt_status();
void* veh_mirror(uint16_t id);
net::Vec3 veh_pos(void* v);
void write_target(net::Writer& w, const Target& t);

extern uintptr_t a_FireTool;
extern uintptr_t a_ToolMgrGet;
extern uintptr_t a_ToolMouseUp;
bool cosmetic_hit(void* att);
extern bool g_fix_creature_target;
extern bool g_fix_shot_fired;
extern bool g_fix_turret_weapon;
extern uintptr_t g_hit_att_vt;
extern uint32_t g_hits_dropped;
extern std::map<uintptr_t, LocalFire> g_local_fire;
extern std::map<uint32_t, uint32_t> g_shot_tools;
extern std::map<std::pair<uint16_t, uint32_t>, Shot> g_shots;
extern uint32_t g_shots_fired;
extern std::map<std::pair<uint16_t, uint32_t>, Shot> g_shots_in;
extern uint32_t g_shots_nomirror;
extern uint32_t g_shots_notool;
extern uint32_t g_shots_rx;
extern uint32_t g_shots_seen;
extern uint32_t g_shots_tx;
extern std::unordered_map<void*, int> g_tribe_extra_seen;
extern std::unordered_set<void*> g_turret_shooters;
void guest_fire(double now);
void guest_tribes(net::Reader& r);
int SK_THISCALL h_ToolMouseUp(void* mgr, void* tool);
int SK_THISCALL h_VTakeDamage(void* s, float d, uint32_t pol, int t, const void* dir, void* a);
void host_send_shots(double now);
void host_send_tribes(double now);
constexpr float kCreatureReach = 40.f;
constexpr uint8_t kShotChunk = 0xFE;     // MSG_CIV_STATE chunk index of a shot list (chunks 0)
constexpr uint8_t kShotChunkFired = 0xFC;  // MSG_CIV_STATE chunk index of a counted shot list (chunks 0)
constexpr uint8_t kTribeChunk = 0xFA;
constexpr uintptr_t kVModelKey = 0xC4;
extern ToolMouseUp_t o_ToolMouseUp;
extern VTakeDamage_t o_VTakeDamage;
void on_destroy_instance(void* obj, uintptr_t ra);
uint32_t pos_key(const net::Vec3& p);
void guest_shots(net::Reader& r, bool counted);
bool vtable_in_game(const void* obj);
extern uintptr_t a_ChangeOwner;
extern uintptr_t a_CreateVehicle;
extern uintptr_t a_ExpansionGet;
extern uintptr_t a_NodeClaim;
extern uintptr_t a_NodeUnclaim;
extern uintptr_t a_SetCapture;
void drop_foreign_selection();
extern std::unordered_map<void*, BldRekey> g_bld_rekeyed;
constexpr uintptr_t kBModelKey = 0x34 + 0x90;
void set_building_key(void* b, const uint32_t* k);
extern size_t g_cities_waiting_told;
extern double g_city_short_since;
extern bool& g_cycle_order_fix;
extern bool g_extrap_fix;
extern bool g_instant_found_fix;
extern double g_last_city_spawn;
extern bool g_place_now_fix;
extern bool g_veh_burst_fix;
extern bool g_vel_cap_fix;
extern bool g_vel_cap_host_fix;
void guest_build(net::Reader& r);
void guest_building_hp(net::Reader& r);
void guest_roads(net::Reader& r);
void guest_state(net::Reader& r);
void guest_veh_kin(net::Reader& r);
void reset_veh_kin();
constexpr uint8_t kVehKinChunk = 0xF8; // MSG_CIV_STATE chunk index of 20 Hz moving-vehicle kinematics (chunks 0, civ 1.3+)
constexpr uint8_t kSwFxChunk = 0xF7;   // BUG-1664: host -> guests superweapon visual FX replay (chunks 0)
constexpr uint8_t kOrnamentChunk = 0xF6; // BUG-1664: host -> guests city ornaments & wall style sync (chunks 0)
constexpr uint8_t kSpecialtyChunk = 0xF4; // BUG-1726: host -> guests all-city specialty sync (chunks 0, backward-compat)
constexpr uint8_t kNodeCaptureChunk = 0xF3; // BUG-2043: host -> guests spice geyser capture & hostile takeover bars (chunks 0)
constexpr uint8_t kVehRosterChunk = 0xF2; // BUG-2044: host -> guests vehicle roster order badge & under-attack pulse (chunks 0)
constexpr uint8_t kTradeCashVfxChunk = 0xF1; // BUG-2045: host -> guests trade delivery floating +Sporebucks VFX (chunks 0)
extern bool g_in_guest_sw_fx;
bool guest_sw_fx_recent(double now); // BUG-1726: delayed local SW detonation/heal/debuff suppression window
void sw_fx_init();
void guest_sw_fx(net::Reader& r);
void note_planner_wall_style(uint32_t style_id);
void host_buildings_session_end();
void clear_guest_wait_design(); // BUG-1727: clear g_wait_design on session/world reset
void clear_host_offslot_seen(); // BUG-1727: clear g_host_offslot_seen on session/world reset
constexpr uint32_t kFoundInstant = 1; // MSG_CIV_BUILD kNextCitySite noun: the host founded it instantly
constexpr uint8_t kNextCitySite = 0xFF; // MSG_CIV_BUILD city index: "found the next city site", noun 0
constexpr uint32_t kNodeNoun = 0x403DF5C;
constexpr uint8_t kRoadList = 0xFE; // MSG_CIV_BUILD city index: the host's trade routes follow
constexpr double kVehAhead = 0.15;
constexpr double kVehLead = 0.3; // BUG-0425
extern SpawnNextCity_t o_SpawnNextCity;
bool host_spawn_next_city_instant();
bool planner_holds(void* city);
bool planner_moves(void* v);
void prune_gone();
int slot_of(void* city, void* b, const net::Vec3& p, float* nearest, void** occ);
void to_host_spot(void* b, const net::Vec3& p);
void veh_hunt_tick();

void* local_city_near(const net::Vec3& p);
void save_end();
bool save_filter(void* o, uint32_t noun);
void save_start();
void took_clear();          // BUG-1416: the world or session ended between a save's start and end
std::string took_status();  // BUG-1416 (coop.civ tables)
void took_debug_kill(bool on); // BUG-1416 tests (coop.civ savekill)
bool planner_send_holds(void* city); // BUG-1417: its planner building went to the host a moment ago
bool planner_snap_pending();         // BUG-1625: guest planner close diff pending on this frame (hold mWealth until diff runs)
void planner_out_clear();
std::string planner_out_status();   // BUG-1417 (coop.civ tables)
std::string solo_status();          // BUG-1418 (coop.civ tables)
std::string claims_forget(void* city); // BUG-1418 tests
extern uintptr_t a_AddBuilding;
extern uintptr_t a_CinematicMgr;
extern uintptr_t a_CreateInstance;
extern uintptr_t a_DestroyInstance;
extern uintptr_t a_SetBuildingModel;
extern uintptr_t a_SnapToSlot;
extern uintptr_t a_LayoutClearObject;
extern uintptr_t a_CitySetPartsOwner;
extern uintptr_t a_PlaceTurretSlot;
extern uintptr_t a_ClearOrders;
extern uintptr_t a_CityAddOrnament;
extern uintptr_t a_CityPlaceInLayout;
extern uintptr_t a_OrnamentSetModel;
extern uintptr_t a_CityRebuildWalls;
extern uintptr_t a_SpendMoney;
extern uintptr_t a_VehicleCost;
extern uintptr_t a_CanBuyCity;
extern uintptr_t a_GetBuyPrice;
extern uintptr_t a_NodeStartClaiming;
extern uintptr_t a_NodeCancelClaiming;
extern uintptr_t a_CivUIAddVehicle;
extern uintptr_t a_CivUIUpdateOrderIcon;
extern uintptr_t a_CombatantShowRollover;
extern uintptr_t a_ShowRolloverForDuration;
extern uintptr_t a_GameCivGet;
extern uintptr_t a_GameCivShowPlanetWon;
extern uintptr_t a_GameCivIsPlanetOwned;
extern uintptr_t a_VehGetTarget;
extern uint8_t g_roster_spawning_owner;
extern bool g_fix_geyser_capture_ui;
extern bool g_fix_roster_order_badges;
extern bool g_fix_trade_cash_vfx;
extern bool g_suppress_sw_camera;
void add_vehicle_to_civ_ui_roster(void* veh);
void remove_vehicle_from_civ_ui_roster(void* veh);
void sync_vehicle_roster_owner_change(void* veh, uint8_t old_owner, uint8_t new_owner);
void guest_cancel_claiming_nodes(bool on_disconnect = false);
void rivals_rebuild_guest_roster(uint32_t my_pol);
void host_send_node_captures(double now);
void guest_node_captures(net::Reader& r);
void host_send_veh_roster_status(double now);
void guest_veh_roster_status(net::Reader& r);
uint8_t guest_veh_roster_packed(uint16_t id, bool* found = nullptr);
void host_broadcast_trade_cash_vfx(const net::Vec3& pos, uint32_t trader_pol, uint32_t city_pol);
void guest_trade_cash_vfx(net::Reader& r);
void check_guest_planet_won();
bool building_model_ok(void* city, uint32_t type, uint32_t noun, uint32_t out_key[3] = nullptr,
                       uint32_t out_orig[3] = nullptr);
void caption_disarm();
extern int g_build_from;
extern float g_build_refunded;
extern std::unordered_map<void*, PendingCapture> g_capture_by;
extern int g_capture_for;
extern bool g_capture_for_active; // BUG-1728: CALL_GUARD-registered bool paired with g_capture_for for SEH recovery
struct CaptureForHold {
    int prev;
    bool prev_active;
    explicit CaptureForHold(int who) : prev(g_capture_for), prev_active(g_capture_for_active)
    {
        g_capture_for = who;
        g_capture_for_active = true;
    }
    ~CaptureForHold()
    {
        if (!callguard::unwound(&g_capture_for_active)) {
            g_capture_for = prev;
            g_capture_for_active = prev_active;
        }
    }
    CaptureForHold(const CaptureForHold&) = delete;
    CaptureForHold& operator=(const CaptureForHold&) = delete;
};
bool host_away_capture_window(double now); // BUG-1723: active Host-away handover window for CMD_CAPTURE
extern std::vector<claims::Spot> g_city_spots;
extern uint16_t g_cycle;
extern bool g_fix_away_capture;
extern bool g_fix_buy_city;
extern bool g_fix_capture_keeps;
extern std::vector<HeldBuild> g_held_builds;
extern std::unordered_map<void*, std::pair<uint32_t, double>> g_hp_sent;
extern double g_kept_at;
extern bool g_kept_tried;
extern double g_last_send;
extern int g_pending_owner;
extern std::map<std::string, uint8_t> g_present;
extern std::vector<uint8_t> g_split_for;
extern int g_trade_pairs;
extern int g_trade_total;
extern std::vector<claims::Spot> g_veh_spots;
void* host_city(size_t i);
void host_send_roads(double now);
void host_send_turrets(size_t ci, void* city, double now);
void host_specialty_answer(uint8_t from, net::Reader& r);
void host_superweapon_request(uint8_t from, net::Reader& r);
void host_tick(double now);
bool hv_live(const HvRef& x);
constexpr uint8_t kCmdSpecialty = 8; // host -> owner: u8 city, u32 capture type; guest -> host: u8 city, u8 take, u32 type
constexpr uint8_t kHpChunk = 0xFD;
void* nearest_player_city(const net::Vec3& p, uint8_t* owner = nullptr);
extern AddMoney_t o_AddMoney;
extern CityBuy_t o_CityBuy;
extern SetMoveOrder_t o_SetMoveOrder;
extern SetOrder_t o_SetOrder;
uint8_t owner_of_vehicle(void* v);
int present_id(const std::string& key);
Target read_target(net::Reader& r);
uint8_t role(uint8_t p);
net::Quat veh_rot(void* v);

void caption_arm();
// WP-C2 (BUG-1274, civ_own_designs.cpp): the players' own vehicle and building designs
void own_designs_init();
void own_designs_tick(double now);
void own_designs_now();
void own_designs_save(bool start);
void own_designs_session_end();
void own_designs_invalidate_city(void* city);
bool own_designs_holds(void* o);
std::string own_designs_debug(const std::vector<std::string>& a);
// WP-F2 (civ_influence.cpp, BUG-1285 / BUG-1286 / BUG-1287): the cities' religious and economic standing on the guests
constexpr uint8_t kInfluenceChunk = 0xF9; // MSG_CIV_STATE chunk index (chunks 0)
void influence_init();
void influence_host_tick(double now);
void guest_influence(net::Reader& r);
bool guest_converts_blocked(); // guest: the host's world decides the conversions (its follower maps come)
bool remove_route(void* a, void* b); // guest: a route the host does not have any more, at both ends
std::string influence_debug(const std::vector<std::string>& a);

// BUG-0899: Civ friendly fire
extern bool g_fix_civ_ff;
bool ff_on();
void ff_clear_orders();
void ff_cancel_vehicle(uint16_t id);
bool ff_try_order(uint16_t vid, void* v, uint8_t owner, void* target, int type);
void ff_host_tick(double now);
void ff_deal_vehicle_hit(void* target_veh, void* attacker_veh, float dmg);
void ff_deal_hall_hit(void* hall, void* attacker_veh, float dmg);
std::string ff_status();
// GD-39 / GD-59: internal cross-TU helpers within civ
std::vector<net::Vec3> player_spice_positions(uint32_t pol);
int together_reserved_slots(void* civ, int purpose, int raw_slots_left, uint8_t buyer);
extern bool g_in_host_buy;
} // namespace civ

namespace civ_wallet {
bool host_paying_as();
double host_windfall(void* civ, double gain);
} // namespace civ_wallet

namespace civ_rivals {
void note_vehicle_spawned(void* city);
bool is_city_sw_fx_protected(void* city, uint32_t attacker_pol);
bool guest_swap_applied();
uint32_t guest_my_pol();
bool block_advance_to_space();
void on_guest_diplo_dervish(void* city, uint32_t caster_pol, float duration_s);
bool is_pos_in_protected_capital(const net::Vec3& pos, uint8_t victim_pid, uint32_t victim_pol,
                                 bool* out_reserved = nullptr);
bool block_geyser_takeover(uint32_t attacker_pol, void* node);
void apply_buy_city_diplo(uint32_t owner_pol, uint32_t buyer_pol, uint32_t event_id, float scale);
} // namespace civ_rivals
