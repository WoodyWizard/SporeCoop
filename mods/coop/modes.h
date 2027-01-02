// Per game mode adapters: what the local player controls in that mode and how a remote
// player is shown ("puppet"). docs/07-modes.md describes the design of every mode.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "cell_logic.h"
#include "net/protocol.h"

namespace drive { struct State; }
namespace game { void puppet_unregister(void* c); }

namespace modes {

constexpr uint32_t kCell = 0x1654C00, kCreature = 0x1654C01, kTribe = 0x1654C02, kCiv = 0x1654C04,
                   kSpace = 0x1654C05, kEdit = 0x1654C06, kLoad = 0x1654C08, kScenario = 0x1654C10,
                   kEditor = 0x00DBDBA1, kMenu = 0x2CCD1D2;

struct Adapter {
    const char* name;
    uint32_t mode;
    // where the local player is inside this mode: players see each other only when equal.
    // nullptr = the current save (players share the host's world)
    uint32_t (*place)();
    // true: guests keep their own saves (space: the galaxy is the same for everyone)
    bool own_worlds;
    // the entity the local player controls right now (nullptr if none)
    void* (*local)();
    // fill position/orientation/velocity/health/flags from the local entity
    void (*fill)(void* local, net::PlayerState& st);
    // create the visible copy of a remote player; `local` helps to pick a model/herd
    void* (*spawn)(const net::PlayerState& s, void* local);
    // move the puppet towards the remote state
    void (*drive)(void* puppet, const net::PlayerState& s, drive::State& ds, double now);
    void (*despawn)(void* puppet);
    // height of the name tag above the entity origin (nullptr: 3 m)
    float (*tag_height)(void* entity);
    // false when the game removed the puppet on its own (nullptr: always alive)
    bool (*alive)(void* puppet);
    // name tags go "up" along the planet normal; flat worlds (cell) use +z instead
    bool flat;
};

inline bool owns_marker(uint32_t mode) { return mode == kTribe || mode == kCiv; }

// The simulation tears down its own entities. RTS cursor markers are allocated by the mod.
inline void forget_puppet(const Adapter*& adapter, void*& puppet)
{
    if (puppet && adapter && owns_marker(adapter->mode))
        adapter->despawn(puppet);
    puppet = nullptr;
    adapter = nullptr;
}

// A spawn request owns a copy of the sampled pose. Resolve the player, adapter and
// local avatar again at dispatch instead of borrowing them from the frame.
struct PuppetSpawn {
    net::PlayerState pose;
    uint32_t mode, world, epoch, join;

    // Spawn may call back into the simulation. Only drive the binding that survived it.
    template<class Spawn, class Bound, class Drive>
    void spawn_and_drive(Spawn spawn, Bound bound, Drive drive) const
    {
        spawn(pose);
        if (bound())
            drive(pose);
    }

    bool current(uint32_t m, uint32_t w, uint32_t e, uint32_t j) const
    {
        return mode == m && world == w && epoch == e && join == j;
    }
};

class PuppetSpawns {
    using Task = void (*)(void*);
    std::map<uint8_t, PuppetSpawn> pending;

public:
    void request(uint8_t id, PuppetSpawn req, void (*post)(Task, void*), Task drain)
    {
        bool schedule = pending.empty();
        pending[id] = req;
        if (schedule)
            post(drain, nullptr);
    }
    auto take() { return std::exchange(pending, {}); }
    void cancel(uint8_t id) { pending.erase(id); }
    void clear() { pending.clear(); }
    size_t size() const { return pending.size(); }
    size_t count(uint8_t id) const { return pending.count(id); }
};

// position of any entity created/controlled by adapter `a`
net::Vec3 entity_pos(const Adapter* a, void* e);

const Adapter* for_mode(uint32_t mode);
// the species a remote player's creature puppet is built from (its own creation), nullptr = local
extern void* (*g_species_for_player)(uint8_t player);
// the model a remote player's cell (kind 1) / spaceship (kind 2) puppet uses; false = the local one
extern bool (*g_model_for_player)(uint8_t player, int kind, uint32_t key[3]);
const char* mode_name(uint32_t mode);
uint32_t current_world(); // crc32 of the current save name, 0 if none
// Records an observed editor result message (0x30C11C7) for ScEvEditorExit metadata.
void note_editor_result(uint32_t model_type, uint32_t inst, uint32_t type, uint32_t grp, bool cancelled);
// tests (BUG-0223): Tribe's and Civ's local entity is null for the next `frames` frames
// (test_tick() once per frame counts them down)
void test_null_local(int frames);
void test_tick();
// tests (BUG-0280): the local Tribe / Civ pointer stays at `p` (as if the mouse pointed there);
// pin=false: the mouse again
void test_pin_marker(bool pin, const net::Vec3& p);
// tests (BUG-1457): unpinned, at (0 0 0), the last mouse move over the game window forgotten
void test_unplace_marker();
// Tribe / Civ: the pointer marker `e` of adapter `a` (own or a partner's) moved in the last `within` s
// (false for every other adapter); the sync-check leaves a moving pointer out (BUG-0380)
bool rts_marker_moving(const Adapter* a, void* e, double within);
// Tribe / Civ: seconds since the pointer marker `e` of adapter `a` last moved (-1: not a pointer); the trace's
// `ptr_still=` (BUG-0416: the monitor judges a partner's copy only of a pointer that stood still)
double rts_marker_still(const Adapter* a, void* e);
uint32_t current_place(const Adapter* a); // adapter place() or current_world()
// tests (BUG-0845): the adventure's raw resource key (instance, group); a place id forced for every
// adventure (0: off) overrides both place and mission key for legacy tests.
bool adventure_key(uint32_t& instance, uint32_t& group);
// Raw 3-dword DBPF key of the loaded cScenarioResource (+0x08, +0x0C, +0x10), never hashed or forced.
bool adventure_raw_key(uint32_t out[3]);
// Stable content-based 3-dword mission key in Play Mode (BUG-0963); returns false in Edit Mode or if unreadable.
bool adventure_content_key(uint32_t out[3]);
// Full 3-dword adventure mission key (instance, type, group): forced place -> content signature in Play Mode (BUG-0963)
// -> raw DBPF key in Edit Mode or when adventure.content_identity is off.
bool adventure_mission_key(uint32_t out[3]);
// cScenarioPlayMode* (cScenarioMode +0x78) when in kScenario, else nullptr
void* adventure_play_mode();
bool scenario_play_ready();
// cScenarioData* (cScenarioMode +0x74) when in kScenario, else nullptr
void* adventure_data();
// cScenarioMode +0xCC sub-mode when in kScenario (1 = Edit Mode, 2 = Play Mode), else 0
int adventure_sub_mode();
void adventure_force_place(uint32_t id);
std::string current_world_name(); // the planet file being played, UTF-8 ("Name.spo"; "SaveGame" in menus)
std::string raw_world_name(); // the game's CurrentGameName as is (may be "snapshot.spo", BUG-0258)
void world_name_tick(); // once per frame: current_world_name() follows the game (BUG-0258)

// ---- cell stage helpers (pool access, creation with a given model) ----
uint8_t* cell_game();             // cCellGame*
uint8_t* cell_at(uint32_t idx);   // live cell for a pool index, else nullptr
// BUG-0348: false while the cell broadphase's pending list is near full (a cell made now would
// overflow it); counts the refusals (cell_sap_held)
bool cell_sap_room();
uint32_t cell_sap_held();
extern bool cell_at_fix;           // coop.pool fix cellat 0: the old bound (slot == highWater passed, BUG-0083)
bool cell_is_puppet(void* cell);  // a remote player's cell
std::string cell_puppet_anims(); // tests (BUG-1243): the puppet cells and their animation
void own_ground_tick(double now); // BUG-0592: once per frame, before the drives
extern uint32_t g_own_grounded;       // BUG-0592: times the own creature was put onto its ground
extern uint32_t g_puppets_gone_alive; // BUG-0507: Creature puppets found freed by the game
bool cell_usable(void* cell);     // the local cell or a puppet, still live in a mapped pool
// our frame scope (on_frame, on_overlay): no game code runs inside, so the pool check is cached
void cell_scope(bool enter);
struct CellScope {
    CellScope() { cell_scope(true); }
    ~CellScope() { cell_scope(false); }
};
struct CellGoneStats {
    uint32_t checks = 0;    // pool block checks made
    uint32_t outside = 0;   // of them outside a frame scope (commands, the keepalive)
    uint32_t pool_gone = 0; // the block was no longer mapped
    uint32_t refused = 0;   // cell_fill refused a cell
    uint32_t windows = 0;   // frame probe: times the block went away while the mode read Cell
    uint32_t frames_gone = 0; // frames of ours in Cell with the block unmapped
};
void cell_probe_tick(); // once per frame: the diagnostic above (whatever the switch)
const CellGoneStats& cell_gone_stats();
// BUG-0111: a Space puppet is ours only while the UFO at its address still has what space_spawn gave
// it (model key, invincible, no owner mission); any listed Defender (UfoType 6) passed before, so a
// game Defender at a reused address became the partner's ship. coop.fleet typefix 0: the old check
extern bool ufo_ident_fix;
bool space_puppet_ok(void* u); // listed, alive and still our puppet
// BUG-0697: the health a partner's ship puppet shows: the partner's share of its max on the puppet's max (fix off: max)
float space_puppet_health(float puppet_max, float health, float max_health, bool fix);
std::string space_puppet_hp(void* u); // tests: "hp <h> max <m>" of a ship puppet
// BUG-0378: pin a puppet / mirror UFO so the game's controller update draws it at p (its own offset
// taken out, mNextPosition / mDestination / mZoomAltitude, marked for squadron's controller hook);
// fix false: p itself (the old pin)
void space_pin(void* u, const float p[3], bool fix);
extern bool puppet_pin_fix; // coop.fix space.puppet_pin (BUG-0378)
void space_pin_frame();       // every Present, before the drives: nothing pinned yet
bool space_pinned(void* u);
// diagnostics (BUG-0388, coop.fleet track): the pose space_drive gave puppet u last, and how far past the
// partner's newest snapshot that state was extrapolated (s, 0 = interpolated); false = never driven
extern double g_drive_extrap; // set by coop.cpp drive_puppet before the adapter's drive
bool space_drive_note(void* u, float p[3], float& extrap);   // pinned (fix on) since the last Present: its controller update is skipped
// BUG-0218: the identity is the object serial; our puppet taken by a game mission (owner mission
// +0x800) is retired: held still, not sent to the guests, its shots dropped, destroyed (deferred)
// once the mission lets go, left to the game at session end (a log line). fleet.puppet_id
struct Retired {
    void* u;
    uint32_t serial;
};

inline void retire_mission_ship(void* u, uint32_t serial, std::vector<Retired>& retired)
{
    retired.push_back({u, serial});
    game::puppet_unregister(u);
}

extern bool puppet_id_fix;
bool space_retired(void* u);
void space_retired_tick();              // every frame (squadron::tick)
void space_retired_clear(const char* why); // session end, unload
// tests: impostor_id (the recorded serial changes), impostor_mission on|off, else the counters
std::string space_ident_test(void* u, const std::string& what, bool on);
void cell_forget();               // the Cell stage was left: forget the puppets' pool indices
void cell_forget_one(void* c);    // BUG-1686: forget a single orphaned/dead puppet cell before destroying it
uint32_t cell_create(const net::Vec3& pos, void* res_ref, int level, const uint32_t key[3], const net::Quat* rot);
uint32_t cell_unknown_models(); // BUG-0455: cells not made because their model's creation is not here
// A host index or mate owner can be sampled several times in one frame.
// Replace its action in place: the host sends nearby mirrors first and the pool can fill up.
struct CellTasks {
    uintptr_t pool = 0, ticket = 0;
    uint32_t epoch = 0, generation = 0;
    std::unordered_map<uint32_t, size_t> slots;
    std::vector<std::function<void()>> actions;

    void reset()
    {
        ++ticket;
        ++generation;
        slots.clear();
        actions.clear();
    }

    bool pending(uint32_t id, uintptr_t base, uint32_t stage) const
    {
        return pool == base && epoch == stage && slots.contains(id);
    }

    template<class Post, class Task>
    void request(uint32_t id, uintptr_t base, uint32_t stage, std::function<void()> action, Post post, Task drain)
    {
        if (!base)
            return;
        if (pool != base || epoch != stage) {
            reset();
            pool = base;
            epoch = stage;
        }
        auto [it, added] = slots.try_emplace(id, actions.size());
        if (!added) {
            actions[it->second] = std::move(action);
            return;
        }
        actions.push_back(std::move(action));
        if (actions.size() == 1)
            post(drain, (void*)++ticket);
    }

    template<class Lookup, class Kill, class Post, class Task>
    void kill(uint32_t id, uintptr_t base, uint32_t stage, Lookup lookup, Kill apply, Post post, Task drain)
    {
        // The first lethal attack reserves this generation. Resolve it again after Present.
        if (id && !pending(id, base, stage))
            request(id, base, stage, [id, lookup, apply = std::move(apply)] {
                if (auto* victim = lookup(id))
                    apply(victim);
            }, post, drain);
    }

    void drain(void* arg, uintptr_t base, uint32_t stage)
    {
        if ((uintptr_t)arg != ticket)
            return;
        slots.clear();
        auto batch = std::exchange(actions, {});
        if (!base || pool != base || epoch != stage)
            return;
        // A callback can post a new batch. Only a reset invalidates the rest of this one.
        const auto start = generation;
        for (auto& action : batch) {
            if (start != generation)
                break;
            action();
        }
    }
};

void cell_create_later(uint32_t id, std::function<void()> create);
void cell_kill_later(uint32_t idx, std::function<void(uint8_t*)> kill);
uint8_t* cell_action_target(uint32_t idx);
bool cell_destroy_pending(uint32_t idx);
bool cell_in_our_destroy();
void cell_destroy(uint32_t idx, bool loot = false);
void drain_cells_on_unload();
// BUG-0308: the Cell stage is being left (quit posted for a world load or the menu): no mirror creation
// and no pool write of ours until the mode changes
bool cell_leaving();
// C3 (BUG-1142): the Cell step (SimUpdate) stands while on (a guest waiting for the host's pause); steps skipped
void set_cell_hold(bool on);
// BUG-1247: called right after each Cell step (SimUpdate), before the frame is drawn (cellsync: the guest's mirrors)
void set_cell_after_step(void (*fn)());
// BUG-1257: called with the game's own answer of GetModelKeyForCellResource (not a forced key of ours), which the
// filter may replace (cellsync_kin.cpp: a partner's kin); ensure_cell_model_hook puts the hook in (once)
void set_cell_model_filter(void (*fn)(uint32_t key[3], void* res));
void ensure_cell_model_hook();
uint32_t cell_held_steps();
// move a cell exactly (soft-body cells take their position from their particles, docs/re/cell.md §6)
void cell_move(uint8_t* c, const net::Vec3& p, bool still = false);
void mat_to_quat(const float* m, net::Quat& q);
void quat_to_mat(const net::Quat& q, float* m);
// BUG-0499: the speed a partner's states may not be blended over
float puppet_jump_speed();
// BUG-0376, tests: coop.track air <v>
extern int g_puppet_air_variant;
// BUG-0929 (creature.tag_height), tests: the last partner name tag's height and what it came from (coop.find tagh)
std::string tag_info();

} // namespace modes
