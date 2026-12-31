// Creature Rivals runtime module (WP-R3 of 0.8.0, BUG-1547, docs/11-rivals.md 11.3.2, 11.4-11.9).
#ifndef CREATURE_RIVALS_STORE_ONLY
#include "creature_rivals.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "actor_scope.h"
#include "call_guard.h"
#include "creations.h"
#include "drama.h"
#include "fixes.h"
#include "game.h"
#include "history.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/partprops.h"
#include "npc.h"
#include "own_progress.h"
#include "parts.h"
#include "player_life.h"
#include "rivals.h"
#include "savestrip.h"
#include "settings.h"
#include "social.h"
#include "species_line_core.h"
#include "sporekit_game.hpp"
#include "store.h"
#include "wire/rivals_faction.h"
#include "world.h"

namespace creations {
bool part_prop_bytes(uint32_t id, uint32_t group, std::vector<uint8_t>& out);
}
namespace coop_core {
extern int g_home_kill_suppress_count;
extern double g_home_kill_suppress_until;
uint32_t peer_mode(uint8_t id);
}

namespace creature_rivals {

using namespace skg;
using namespace creature_rivals_logic;

static const SkHost* H = nullptr;
static SkMod* M = nullptr;
static Ctx C;

// Master feature switch for WP-R3 (BUG-1547): Creature Rivals mode.
// Off (SPORE_FIX_OFF=rivals.creature): Creature stage behaves as Together even when stage mode is Rivals.
static bool g_creature_rivals_fix = true;
COOP_FIX("rivals.creature", "BUG-1547", g_creature_rivals_fix,
         "rivals: Creature Rivals mode (own nest/herd, perspective swap, per-player NPC relations, influence, war PvP, home nest protection, race & draft)");

static bool g_habitable_nest_fix = true;
COOP_FIX("rivals.creature_habitable_nest", "BUG-1583", g_habitable_nest_fix,
         "rivals: Creature Rivals places guests at populated same-landmass nests with nearby wild species and ensures family members spawn");

static bool g_starter_nest_fix = true;
COOP_FIX("rivals.creature_starter_nest", "BUG-1613", g_starter_nest_fix,
         "rivals: Creature Rivals places guests in neighboring low-tier nests near the host's starter zone unless Base Distance is Far");

static bool g_pvp_symmetry_fix = true;
COOP_FIX("rivals.creature_pvp_symmetry", "BUG-1583", g_pvp_symmetry_fix,
         "rivals: symmetric Creature PvP hostility, cursor targeting, and War / Friendly Fire damage rules for both host and guest");

static bool g_starter_guard_fix = true;
COOP_FIX("rivals.creature_starter_guard", "BUG-1583", g_starter_guard_fix,
         "rivals: prevent Creature Rivals guests from auto-spawning as Civ-armored or outfitted creatures at brain level 0");

static bool g_guest_mate_fix = true;
COOP_FIX("rivals.creature_guest_mate", "BUG-1604", g_guest_mate_fix,
         "rivals: route CreatureGame_NestHerdFor to the guest's assigned rival nest so Mating Call picks/spawns a mate natively");

static bool g_together_own_mate_nest_fix = true;
COOP_FIX("creature.together_own_mate_nest", "BUG-2248", g_together_own_mate_nest_fix,
         "creature: route mate NestHerdFor callers to avatar_herd for own-species Guests in Together during pending migration");

// Resolved game symbols (all verified in data/symbols/overrides_dc04aee5.sym)
static uintptr_t a_JoinNestHerd = 0;
static uintptr_t a_NestHerdFor = 0;
static uintptr_t a_HerdNestPos = 0;
static uintptr_t a_HerdSetEnabled = 0;
static uintptr_t a_HerdSetBestFriends = 0;
static uintptr_t a_CreatureSetSpecies = 0;
static uintptr_t a_CreatureSetSpeciesProfile = 0;
static uintptr_t a_MakeExtinct = 0;
static uintptr_t a_HerdSetExtinct = 0; // BUG-1711 (CRE-05): SporeCoop::cHerd_SetExtinct (0x00C6AED0)
static uintptr_t a_StrategyGet = 0;
static uintptr_t a_StageEndAdvance = 0;
static uintptr_t a_ConsequenceTrait = 0;
static uintptr_t a_MsgMgrGet = 0;
static uintptr_t a_CreatureMinimapPtr = 0;
static uintptr_t a_MinimapAdd = 0;
static uintptr_t a_MinimapMove = 0;
static uintptr_t a_MinimapFind = 0;
static uintptr_t a_MinimapRemove = 0;
static uintptr_t a_AbilityMode = 0;
static uintptr_t a_CursorKind = 0;
static uintptr_t a_SocialMode = 0;
static uintptr_t a_PlayerGetProperty = 0;
static uintptr_t a_LevelHealth = 0;    // BUG-1687: estimate unloaded herd HP from cSpeciesProfile +0x56C
static uintptr_t a_DramaUpdate = 0;    // BUG-1678: return-address split in h_NestHerdFor (mate vs migration)
static uintptr_t a_MatingCallTick = 0;
static uintptr_t a_MateTick = 0;
static uintptr_t a_IsAlliedWith = 0;     // P0-09: EP1 0x00C0EA30 cSPCreatureBase::IsAlliedWith
static uintptr_t a_IsFriendlyNest = 0;   // P1-12: EP1 0x00C6ABF0 cNest::IsFriendlyNest
static uintptr_t a_UpdateAwareness = 0;  // VA-P1-26: EP1 0x00C084B0 cCreatureAnimal::UpdateAwareness
static uintptr_t a_StdMsgCtor = 0;       // P0-10: EP1 0x00421C40 StandardMessage::Ctor
static uintptr_t a_StdMsgDtor = 0;       // P0-10: EP1 0x00421CB0 StandardMessage::Dtor

// Hook trampolines (GetRelationship 0x00BA40E0 is chained through tribe.cpp's h_SpecRelGet)
typedef void(SK_CDECL* MakeExtinct_t)(void*);
static MakeExtinct_t o_MakeExtinct = nullptr;
typedef int(SK_CDECL* CursorKind_t)(void*);
static CursorKind_t o_CursorKind = nullptr;
typedef int(SK_THISCALL* SocialMode_t)(void*);
static SocialMode_t o_SocialMode = nullptr;
typedef void*(SK_CDECL* NestHerdFor_t)(bool);
typedef void(SK_THISCALL* UpdateAwareness_t)(void*);
static UpdateAwareness_t o_UpdateAwareness = nullptr;
static void* g_awareness_creature = nullptr;
LIFECYCLE_STATE(
    "creature_rivals.awareness", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] { g_awareness_creature = nullptr; },
    []() -> size_t { return g_awareness_creature ? 1u : 0u; });
static NestHerdFor_t o_NestHerdFor = nullptr;
typedef uint8_t(SK_THISCALL* IsAlliedWith_t)(void*, void*, int);
static IsAlliedWith_t o_IsAlliedWith = nullptr;
typedef uint8_t(SK_THISCALL* IsFriendlyNest_t)(void*);
static IsFriendlyNest_t o_IsFriendlyNest = nullptr;

// Call guard to avoid re-entrancy inside GetRelationship / MakeExtinct hooks
static bool g_in_rel_hook = false;
CALL_GUARD("creature_rivals.rel_hook", g_in_rel_hook);

// ---------------- State ----------------
#endif // CREATURE_RIVALS_STORE_ONLY
struct PlayerNest {
    bool assigned = false;
    bool species_swapped = false;
    bool perspective_applied = false;
    game::LiveRef herd;
    net::Vec3 nest_pos{};
    bool has_host_assign_pos = false;
    net::Vec3 last_host_assign_pos{};
    uint32_t species_key[3] = {0, 0, 0};
    uint32_t orig_species_inst = 0;
    uint32_t orig_species_key[3] = {0, 0, 0};
    void* orig_species_profile = nullptr;
    bool saved_evo = false;
    uint8_t orig_should_evolve = 0;
    float orig_evo_threshold = 0.0f;
    bool saved_scale = false;
    float orig_herd_scale = 1.0f;
    bool saved_damage = false;
    float orig_herd_damage = 1.0f;
    bool saved_brain = false;
    int32_t orig_min_brain = 0;
    int32_t orig_max_brain = kMaxBrainLevel;
    double last_spawn_at = -1e9;
};

#ifndef CREATURE_RIVALS_STORE_ONLY
struct SavedRivalHerd {
    game::LiveRef herd;
    void* prev_profile = nullptr;
    bool restore_owner_key = false;
    uint32_t prev_owner_key[3] = {0, 0, 0};
    bool restore_evo = false;
    uint8_t prev_should_evolve = 0;
    float prev_evo_threshold = 0.0f;
    bool restore_scale = false;
    float prev_herd_scale = 1.0f;
    bool restore_damage = false;
    float prev_herd_damage = 1.0f;
    bool restore_brain = false;
    int32_t prev_min_brain = 0;
    int32_t prev_max_brain = kMaxBrainLevel;
};

struct SavedRivalMember {
    game::LiveRef creature;
    void* prev_profile = nullptr;
    uint32_t prev_key[3] = {0, 0, 0};
};

struct GuestProgress {
    bool known = false;
    double last_at = -1e9;
    uint8_t brain_level = 0;
    float dna = 0.0f;
    float evo_bar = 0.0f;
    uint16_t parts_total = 0;
    std::vector<PartKey> parts;
};

#endif // CREATURE_RIVALS_STORE_ONLY
struct SavedPlayerState {
    PlayerNest nest;
    std::map<uint32_t, SpeciesEntry> rels;
    std::set<uint32_t> ever_allied;
    std::map<uint32_t, uint32_t> max_impressed;
};

static PlayerNest g_nests[rivals::kMaxPlayers];
static PerPlayerSpeciesTables g_tables;
#ifndef CREATURE_RIVALS_STORE_ONLY
struct PendingGuestCharge {
    float cost = 0.0f;
    uint32_t seq = 0;
};
static std::vector<PendingGuestCharge> g_pending_guest_charges; // BUG-2015: deferred while Guest is outside Creature stage
static std::vector<int32_t> g_pending_draft_payouts;            // BUG-2015: deferred while Guest is outside Creature stage
static std::vector<PartKey> g_pending_draft_parts;              // CC-28: deferred drafted part unlocks (Host & Guest)
static bool g_draft_parts_queued = false;                       // CC-28: dedup run_outside_frame drain
static uint32_t g_draft_parts_gen = 1;                          // CC-28: invalidate queued drain on session/world reset
static std::set<uint32_t> g_applied_charge_seqs;                // BUG-2015: deduplicate kSkChargeDna by seq
static uint32_t g_store_serial = 0;                             // BUG-2015: per-player store serial for creature.rivals
static std::map<uint32_t, std::array<uint32_t, 3>> g_known_wild_keys; // species_inst -> full ResourceKey
static std::map<uint16_t, uint8_t> g_proxy_family_owner;              // guest: proxy_id -> owner player (0..3)
static GuestProgress g_guest_prog[rivals::kMaxPlayers];
static PendingDnaCharges g_dna_charges[rivals::kMaxPlayers];
static std::string g_slot_key[rivals::kMaxPlayers];
static std::map<std::string, SavedPlayerState> g_saved_players; // EARLY-10: preserved by player_key within world
static std::set<uint32_t> g_pending_p0_writes;                    // BUG-1711 (CRE-06): player-0 native table writes queued while Host in Editor
static std::map<uint8_t, net::Vec3> g_pending_migrations;         // BUG-1711 (CRE-06): Guest kSkNestMigrate queued while Host in Editor
static std::vector<PartKey> g_draft_keys; // index (item_id - 1) -> parts::Key
static uint32_t g_last_world_epoch = 0;
static void* g_cached_herd[rivals::kMaxPlayers] = {}; // O(1) per-frame herd pointers for hot h_SpecRelGet/herd_owner
static std::vector<void*> g_cached_saved_herds;      // BUG-1821: O(1) per-frame preserved herd pointers
static bool g_cached_herds_complete = false;         // BUG-1821: true when all assigned & saved nests resolved this frame
static PlayerNest g_guest_mig_target;                // BUG-1824: guest migration destination herd while 0x514A219 is active
static uint32_t g_guest_mig_picks = 0;               // BUG-1824: diagnostic counter
static bool g_guest_migrate_fix = true;
COOP_FIX("rivals.creature_guest_migrate", "BUG-1824", g_guest_migrate_fix,
         "creature rivals: pick a reachable unoccupied migration nest for Guests after Creature Editor evolution so 0x514A219 does not self-cancel");
static rivals::BaseDistance g_last_assigned_dist = rivals::BaseDistance::Middle;

// Timers & transition state
static double g_next_assign_scan = 0.0;
static double g_next_assign_tx = 0.0;
static double g_next_rel_sync = 0.0;
static double g_next_prog_tx = 0.0;
static double g_next_map_sync = 0.0;
static double g_next_hostility_sync = 0.0;
static uint32_t g_starter_checked_epoch = 0;
static double g_world_epoch_entered_at = 0.0;
static std::vector<SavedRivalHerd> g_save_herds;
static std::vector<SavedRivalMember> g_save_members;
static uint32_t g_save_strips = 0;
static std::map<uint32_t, std::string> g_species_names;
static bool g_race_end_handled = false;
static bool g_auto_transition_sent = false;
static bool g_transition_pending = false;
static double g_transition_retry_at = 0.0;
static bool g_stage_ready_notified = false;
static game::LiveRef g_notified_nest_herd;
static uint32_t g_notified_nest_epoch = 0;
static bool g_map_queued = false;
static bool g_map_clear_due = false; // H4-3: one-shot minimap blip cleanup queued on session end
static bool g_host_assign_queued = false;
static bool g_host_assign_force = false;
static bool g_host_mig_queued = false;
static bool g_guest_persp_queued = false;
static bool g_guest_sync_queued = false;
static uint32_t g_map_blip_keys[rivals::kMaxPlayers]; // addresses are unique minimap blip keys
static void* g_last_minimap = nullptr;
static bool g_map_has[rivals::kMaxPlayers] = {};

// Diagnostics counters
static uint32_t g_assigns_tx = 0, g_assigns_rx = 0;
static uint32_t g_rels_tx = 0, g_rels_rx = 0;
static uint32_t g_persp_swaps = 0, g_herd_swaps = 0;
static uint32_t g_inf_earned = 0, g_inf_actions = 0, g_inf_buys = 0;
static uint32_t g_pvp_blocked = 0, g_pvp_allowed = 0;
static uint32_t g_home_extinct_blocked = 0;
static uint32_t g_draft_unlocked = 0, g_draft_payouts = 0;
static uint32_t g_wins_detected = 0, g_transitions_triggered = 0;
static uint32_t g_family_spawns = 0, g_starter_guards = 0, g_cursor_overrides = 0, g_nest_herd_overrides = 0,
                g_is_allied_overrides = 0, g_friendly_nest_overrides = 0;
static std::vector<SpeciesEntry> g_guest_last_table; // guest: last received personal species table

static bool connected() { return C.sess && C.sess->connected(); }
static bool is_host() { return C.sess && C.sess->role() == net::Role::Host && C.sess->connected(); }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }
static uint8_t my_id() { return C.sess ? C.sess->my_id() : 0; }
static bool ru() { return C.russian && C.russian(); }

bool enabled() { return g_creature_rivals_fix; }

bool active()
{
    if (!g_creature_rivals_fix || !connected() || !rivals::stage_is_rivals(rivals::Stage::Creature))
        return false;
    uint32_t m = game::mode_id();
    if (m == modes::kCreature)
        return true;
    // BUG-1651: stay active on Host while Host visits Creature Editor so Guest-vs-Guest War PvP,
    // Draft picks/start, Buy Influence, and NPC Influence continue uninterrupted.
    return is_host() && (m == modes::kEditor || m == modes::kEdit) &&
           (rivals::race_state().stage == rivals::Stage::Creature || g_nests[0].assigned);
}

// WP-081-5 (BUG-1566, consumed by world.cpp): true when rival guest `peer` is currently assigned and
// playing in this Creature Rivals stage (live puppet or recent kSkProgress heartbeat), so post-editor
// host shares can be skipped without hiding real menu/other-stage recovery shares.
bool peer_recently_active(uint8_t peer, double max_age_s)
{
    if (!is_host() || !active() || !rivals::valid_player(peer) || peer == 0)
        return false;
    if (!g_nests[peer].assigned)
        return false;
    if (C.puppet_of && C.puppet_of(peer) != nullptr)
        return true;
    if (g_guest_prog[peer].known && H && (H->time_seconds() - g_guest_prog[peer].last_at) <= max_age_s)
        return true;
    return false;
}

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

static void reset_state()
{
    bool had_map = (g_last_minimap != nullptr);
    for (int i = 0; i < rivals::kMaxPlayers; i++) {
        had_map |= g_map_has[i];
        g_nests[i] = PlayerNest{};
        g_guest_prog[i] = GuestProgress{};
        g_dna_charges[i].clear();
        g_slot_key[i].clear();
        g_map_has[i] = false;
        g_cached_herd[i] = nullptr;
    }
    g_saved_players.clear();
    g_cached_saved_herds.clear();
    g_cached_herds_complete = false;
    g_guest_mig_target = PlayerNest{};
    g_pending_p0_writes.clear(); // BUG-1711 (CRE-06)
    g_pending_migrations.clear();
    g_pending_guest_charges.clear();
    g_pending_draft_payouts.clear();
    g_pending_draft_parts.clear();
    g_draft_parts_queued = false;
    g_draft_parts_gen++;
    g_applied_charge_seqs.clear();
    g_store_serial = 0;
    g_tables.reset();
    g_known_wild_keys.clear();
    g_proxy_family_owner.clear();
    g_draft_keys.clear();
    g_guest_last_table.clear();
    g_last_world_epoch = 0;
    g_starter_checked_epoch = 0;
    g_world_epoch_entered_at = 0.0;
    g_save_herds.clear();
    g_save_members.clear();
    g_species_names.clear();
    g_next_assign_scan = g_next_assign_tx = g_next_rel_sync = g_next_prog_tx = g_next_map_sync = g_next_hostility_sync = 0.0;
    g_race_end_handled = false;
    g_auto_transition_sent = false;
    g_transition_pending = false;
    g_transition_retry_at = 0.0;
    g_stage_ready_notified = false;
    g_notified_nest_herd = {};
    g_notified_nest_epoch = 0;
    g_host_assign_force = false;
    if (had_map)
        g_map_clear_due = true; // H4-3: remove rival nest blips from the live solo minimap on next tick
    g_last_minimap = nullptr;
}

SESSION_STATE(
    "creature_rivals.session", nullptr, [] { reset_state(); },
    []() -> size_t {
        size_t n = g_known_wild_keys.size() + g_proxy_family_owner.size() + g_draft_keys.size() +
                   g_guest_last_table.size() + g_saved_players.size() + g_pending_guest_charges.size() +
                   g_pending_draft_payouts.size() + g_pending_draft_parts.size() + g_applied_charge_seqs.size();
        for (int i = 0; i < rivals::kMaxPlayers; i++)
            n += (g_nests[i].assigned ? 1 : 0) + g_dna_charges[i].size();
        return n;
    });

// EARLY-04: clear per-world Creature Rivals progress, tables, and nests on genuine world/save change
// (world_id never fires on same-stage editor visits, so editor return preserves all state).
LIFECYCLE_HOOK("creature_rivals.world", lifecycle::kWorldChange, 0,
               [](const lifecycle::Ctx&) { reset_state(); }, false);

PLAYER_STATE(
    "creature_rivals.player",
    [](uint8_t id) {
        if (rivals::valid_player(id) && id != 0) {
            // EARLY-10 / ERL-06: preserve leaving player's nest/home_species/species-rels/reward high-water marks
            // by stable player_key so R7 nest protection stays active and rejoins reclaim their state cleanly,
            // while clearing slot `id` completely so a replacement player reusing slot `id` never inherits stale state.
            const bool has_tables = !g_tables.by_player[id].empty() || !g_tables.ever_allied[id].empty() ||
                                    !g_tables.max_impressed[id].empty();
            if (is_host() && (g_nests[id].assigned || has_tables)) {
                std::string pkey = !g_slot_key[id].empty() ? g_slot_key[id] : player_stable_key(id);
                if (!pkey.empty()) {
                    auto& sp = g_saved_players[pkey];
                    if (g_nests[id].assigned)
                        sp.nest = g_nests[id];
                    if (!g_tables.by_player[id].empty())
                        sp.rels = g_tables.by_player[id];
                    if (!g_tables.ever_allied[id].empty())
                        sp.ever_allied = g_tables.ever_allied[id];
                    if (!g_tables.max_impressed[id].empty())
                        sp.max_impressed = g_tables.max_impressed[id];
                    if (H && M)
                        H->log(M, SK_INFO,
                               "creature_rivals: preserved nest/species state for leaving player %u (%s, EARLY-10)",
                               (unsigned)id, pkey.c_str());
                }
            }
            g_nests[id] = PlayerNest{};
            g_guest_prog[id] = GuestProgress{};
            g_dna_charges[id].clear();
            g_slot_key[id].clear();
            g_tables.clear_player(id);
            g_pending_migrations.erase(id); // BUG-1711 (CRE-06)
        }
    },
    [](uint8_t id) -> size_t {
        if (!rivals::valid_player(id))
            return 0;
        return (g_nests[id].assigned ? 1 : 0) + g_tables.player_held_count(id) + g_dna_charges[id].size();
    });

// ---------------- Persistence (BUG-2015 / ERL-06: store.cpp "creature.rivals" v1/v2) ----------------
#endif // CREATURE_RIVALS_STORE_ONLY
static void store_load_if_opened()
{
    pstore::Store* w = store::world();
    uint32_t ser = store::serial();
    if (!w || ser == g_store_serial)
        return;
    g_store_serial = ser;
    const pstore::Record* rec = w->get_world("creature.rivals");
    if (!rec || (rec->ver != 1 && rec->ver != 2))
        return;
    const uint8_t ver = rec->ver;
    pstore::In in(rec->data);
    uint16_t n_ext = in.u16();
    if (!in.ok || n_ext > kMaxSpeciesRecords)
        return;
    for (uint16_t i = 0; i < n_ext && in.ok; i++) {
        uint32_t inst = in.u32();
        if (in.ok && inst != 0) {
            g_tables.extinct_species.insert(inst);
            g_tables.extinct_rewarded.insert(inst);
        }
    }
    uint8_t n_pl = in.u8();
    if (!in.ok || n_pl > 32)
        return;
    for (uint8_t pi = 0; pi < n_pl && in.ok; pi++) {
        std::string pkey = in.str();
        uint8_t has_nest = in.u8();
        SavedPlayerState sp{};
        if (has_nest) {
            float nx = in.f32(), ny = in.f32(), nz = in.f32();
            uint32_t sk0 = in.u32(), sk1 = in.u32(), sk2 = in.u32();
            uint32_t orig_inst = in.u32();
            uint32_t ok0 = in.u32(), ok1 = in.u32(), ok2 = in.u32();
            if (in.ok && finite3(nx, ny, nz)) {
                sp.nest.assigned = true;
                sp.nest.nest_pos = {nx, ny, nz};
                sp.nest.species_key[0] = sk0;
                sp.nest.species_key[1] = sk1;
                sp.nest.species_key[2] = sk2;
                sp.nest.orig_species_inst = orig_inst;
                sp.nest.orig_species_key[0] = ok0;
                sp.nest.orig_species_key[1] = ok1;
                sp.nest.orig_species_key[2] = ok2;
            }
        }
        uint16_t n_rel = in.u16();
        if (!in.ok || n_rel > kMaxSpeciesRecords)
            return;
        for (uint16_t ri = 0; ri < n_rel && in.ok; ri++) {
            SpeciesEntry e{};
            e.key[0] = in.u32();
            e.key[1] = in.u32();
            e.key[2] = in.u32();
            e.relation = in.i32();
            e.x = in.u32();
            e.impressed = in.u32();
            e.killed = in.u32();
            e.extinct = in.u8() != 0;
            if (in.ok && e.key[0] != 0) {
                if (e.extinct) {
                    g_tables.extinct_species.insert(e.key[0]);
                    g_tables.extinct_rewarded.insert(e.key[0]);
                }
                sp.rels[e.key[0]] = e;
            }
        }
        if (ver >= 2 && in.ok) {
            uint16_t n_ea = in.u16();
            if (!in.ok || n_ea > kMaxSpeciesRecords)
                return;
            for (uint16_t ei = 0; ei < n_ea && in.ok; ei++) {
                uint32_t inst = in.u32();
                if (in.ok && inst != 0)
                    sp.ever_allied.insert(inst);
            }
            uint16_t n_mi = in.u16();
            if (!in.ok || n_mi > kMaxSpeciesRecords)
                return;
            for (uint16_t mi = 0; mi < n_mi && in.ok; mi++) {
                uint32_t inst = in.u32();
                uint32_t hi = in.u32();
                if (in.ok && inst != 0 && hi > 0)
                    sp.max_impressed[inst] = hi;
            }
        }
        if (!in.ok || pkey.empty())
            continue;
        if (pkey == "host") {
            if (!g_nests[0].assigned && sp.nest.assigned) {
                g_nests[0] = sp.nest;
                if (g_nests[0].species_key[0] != 0)
                    g_tables.set_home_species(0, g_nests[0].species_key[0]);
            }
            if (g_tables.by_player[0].empty() && !sp.rels.empty()) {
                for (const auto& [inst, e] : sp.rels) {
                    if (is_allied_rel(e.relation))
                        g_tables.ever_allied[0].insert(inst);
                    if (e.impressed > 0)
                        g_tables.max_impressed[0][inst] = std::max(g_tables.max_impressed[0][inst], e.impressed);
                }
                g_tables.by_player[0] = std::move(sp.rels);
            }
            for (uint32_t inst : sp.ever_allied)
                g_tables.ever_allied[0].insert(inst);
            for (const auto& [inst, hi] : sp.max_impressed)
                g_tables.max_impressed[0][inst] = std::max(g_tables.max_impressed[0][inst], hi);
        } else {
            bool live_slot = false;
            for (int p = 1; p < rivals::kMaxPlayers; p++)
                if (g_slot_key[p] == pkey &&
                    (g_nests[p].assigned || g_tables.player_held_count((uint8_t)p) > 0))
                    live_slot = true;
            if (!live_slot && !g_saved_players.count(pkey))
                g_saved_players[pkey] = std::move(sp);
        }
    }
    if (H && M)
        H->log(M, SK_INFO, "creature_rivals: restored persisted nests/relations from store (%zu saved players, %zu extinct)",
               g_saved_players.size(), g_tables.extinct_species.size());
}

static constexpr size_t kMaxPersistedCreaturePlayers = 32;
static size_t g_store_max_record_bytes = pstore::kMaxRecordBytes;

static size_t encoded_player_row_bytes(const std::string& k, const SavedPlayerState& sp)
{
    const size_t key_len = std::min<size_t>(k.size(), 255);
    const bool has_nest = sp.nest.assigned && finite3(sp.nest.nest_pos.x, sp.nest.nest_pos.y, sp.nest.nest_pos.z);
    const size_t n_rel = std::min<size_t>(sp.rels.size(), kMaxSpeciesRecords);
    const size_t n_ea = std::min<size_t>(sp.ever_allied.size(), kMaxSpeciesRecords);
    const size_t n_mi = std::min<size_t>(sp.max_impressed.size(), kMaxSpeciesRecords);
    return (1 + key_len) + 1 + (has_nest ? 40u : 0u) + 2 + n_rel * 29u + 2 + n_ea * 4u + 2 + n_mi * 8u;
}

static void store_save(pstore::Store& st, int64_t now)
{
    // BUG-2005 / BUG-2015: Save & Quit can flush the world store after mode_id() has already left kCreature.
    bool has_state = !g_saved_players.empty() || !g_tables.extinct_species.empty();
    for (int p = 0; !has_state && p < rivals::kMaxPlayers; p++)
        has_state = g_nests[p].assigned || g_tables.player_held_count((uint8_t)p) > 0;
    if (!g_creature_rivals_fix || !is_host() || !rivals::stage_is_rivals(rivals::Stage::Creature) ||
        (!active() && !has_state))
        return;
    if (!g_store_serial || g_store_serial != store::serial() || &st != store::world())
        return;

    // BUG-2233: Reserve active live slots first, then retain offline rows within both the 32-player
    // count limit and the 256-KiB world-record byte limit. Retention order for offline rows is most
    // recently active in the store (`seen` descending), tie-broken deterministically by key ascending.
    std::map<std::string, SavedPlayerState> active_rows;
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        if (!g_nests[p].assigned && g_tables.player_held_count((uint8_t)p) == 0)
            continue;
        std::string k = (p == 0) ? std::string("host")
                                 : (!g_slot_key[p].empty() ? g_slot_key[p] : store::key_of((uint8_t)p));
        if (k.empty() || (k != "host" && k.rfind("s:", 0) != 0))
            continue;
        SavedPlayerState sp{};
        if (g_nests[p].assigned)
            sp.nest = g_nests[p];
        sp.rels = g_tables.by_player[p];
        sp.ever_allied = g_tables.ever_allied[p];
        sp.max_impressed = g_tables.max_impressed[p];
        active_rows[k] = std::move(sp);
    }
    if (active_rows.empty() && g_saved_players.empty() && g_tables.extinct_species.empty())
        return;

    const uint16_t n_ext = (uint16_t)std::min<size_t>(g_tables.extinct_species.size(), kMaxSpeciesRecords);
    const size_t max_bytes = std::min<size_t>(g_store_max_record_bytes, pstore::kMaxRecordBytes);
    size_t total_bytes = 2u + (size_t)n_ext * 4u + 1u; // n_ext + extinct ids + n_pl
    for (const auto& [k, sp] : active_rows)
        total_bytes += encoded_player_row_bytes(k, sp);

    if (active_rows.size() > kMaxPersistedCreaturePlayers || total_bytes > max_bytes) {
        if (H && M)
            H->log(M, SK_WARN,
                   "creature_rivals: active snapshot (%zu players, %zu bytes) exceeds limit (%zu bytes): aborting store save (BUG-2233)",
                   active_rows.size(), total_bytes, max_bytes);
        st.fail_collection("creature.rivals active snapshot exceeds record limit");
        return;
    }

    struct OfflineCand {
        std::string key;
        int64_t seen = 0;
        const SavedPlayerState* sp = nullptr;
    };
    std::vector<OfflineCand> offline;
    offline.reserve(g_saved_players.size());
    for (const auto& [k, sp] : g_saved_players) {
        if (active_rows.count(k) || (k != "host" && k.rfind("s:", 0) != 0))
            continue;
        auto pit = st.players.find(k);
        int64_t seen = (pit == st.players.end()) ? 0 : pit->second.seen;
        offline.push_back({k, seen, &sp});
    }
    std::sort(offline.begin(), offline.end(), [](const OfflineCand& a, const OfflineCand& b) {
        if (a.seen != b.seen)
            return a.seen > b.seen;
        return a.key < b.key;
    });

    std::map<std::string, const SavedPlayerState*> selected;
    for (const auto& [k, sp] : active_rows)
        selected[k] = &sp;
    for (const auto& cand : offline) {
        if (selected.size() >= kMaxPersistedCreaturePlayers)
            break;
        const size_t row_bytes = encoded_player_row_bytes(cand.key, *cand.sp);
        if (total_bytes + row_bytes > max_bytes)
            break;
        selected[cand.key] = cand.sp;
        total_bytes += row_bytes;
    }

    pstore::Out o;
    o.d.reserve(total_bytes);
    o.u16(n_ext);
    uint16_t wrote_ext = 0;
    for (uint32_t inst : g_tables.extinct_species) {
        if (wrote_ext++ >= n_ext)
            break;
        o.u32(inst);
    }
    std::vector<std::string> owners;
    owners.reserve(selected.size());
    o.u8((uint8_t)selected.size());
    for (const auto& [k, sp_ptr] : selected) {
        const SavedPlayerState& sp = *sp_ptr;
        o.str(k);
        if (k != "host")
            owners.push_back(k);
        bool has_nest = sp.nest.assigned && finite3(sp.nest.nest_pos.x, sp.nest.nest_pos.y, sp.nest.nest_pos.z);
        o.u8(has_nest ? 1 : 0);
        if (has_nest) {
            o.f32(sp.nest.nest_pos.x);
            o.f32(sp.nest.nest_pos.y);
            o.f32(sp.nest.nest_pos.z);
            o.u32(sp.nest.species_key[0]);
            o.u32(sp.nest.species_key[1]);
            o.u32(sp.nest.species_key[2]);
            o.u32(sp.nest.orig_species_inst);
            o.u32(sp.nest.orig_species_key[0]);
            o.u32(sp.nest.orig_species_key[1]);
            o.u32(sp.nest.orig_species_key[2]);
        }
        uint16_t n_rel = (uint16_t)std::min<size_t>(sp.rels.size(), kMaxSpeciesRecords);
        o.u16(n_rel);
        uint16_t wrote_rel = 0;
        for (const auto& [inst, e] : sp.rels) {
            (void)inst;
            if (wrote_rel++ >= n_rel)
                break;
            o.u32(e.key[0]);
            o.u32(e.key[1]);
            o.u32(e.key[2]);
            o.i32(e.relation);
            o.u32(e.x);
            o.u32(e.impressed);
            o.u32(e.killed);
            o.u8(e.extinct ? 1 : 0);
        }
        uint16_t n_ea = (uint16_t)std::min<size_t>(sp.ever_allied.size(), kMaxSpeciesRecords);
        o.u16(n_ea);
        uint16_t wrote_ea = 0;
        for (uint32_t inst : sp.ever_allied) {
            if (wrote_ea++ >= n_ea)
                break;
            o.u32(inst);
        }
        uint16_t n_mi = (uint16_t)std::min<size_t>(sp.max_impressed.size(), kMaxSpeciesRecords);
        o.u16(n_mi);
        uint16_t wrote_mi = 0;
        for (const auto& [inst, hi] : sp.max_impressed) {
            if (wrote_mi++ >= n_mi)
                break;
            o.u32(inst);
            o.u32(hi);
        }
    }
    const auto wr = st.put_world_checked("creature.rivals", 2, std::move(o.d));
    if (wr != pstore::Store::PutStatus::Changed && wr != pstore::Store::PutStatus::Unchanged) {
        if (H && M)
            H->log(M, SK_WARN, "creature_rivals: world record write rejected (status=%u): skipping owner markers (BUG-2233)",
                   (unsigned)wr);
        st.fail_collection("creature.rivals world record rejected");
        return;
    }
    store::mark_owners(st, "creature.rivals.owner", owners, now);
}

static void store_adopt(const std::string& from, const std::string& to)
{
    if (auto it = g_saved_players.find(from); it != g_saved_players.end()) {
        g_saved_players[to] = std::move(it->second);
        g_saved_players.erase(it);
    }
    for (int i = 1; i < rivals::kMaxPlayers; i++)
        if (g_slot_key[i] == from)
            g_slot_key[i] = to;
}

#ifndef CREATURE_RIVALS_STORE_ONLY
static bool g_cr_store_reg = store::add({"creature.rivals", store_save, store_adopt, store_load_if_opened});

// ---------------- Helpers: Herds, Species, Ownership ----------------
static bool herd_nest_pos(void* herd, net::Vec3& out)
{
    if (!herd || !a_HerdNestPos || !readable(herd, 0x220))
        return false;
    if (!game::herd_nest(herd))
        return false;
    const float* p = thiscall<const float*>(a_HerdNestPos, herd);
    if (!p || !readable(p, 12) || !finite3(p[0], p[1], p[2]))
        return false;
    out = {p[0], p[1], p[2]};
    return true;
}

static bool species_key_of_profile(void* sp, uint32_t out[3])
{
    if (!sp || !readable((uint8_t*)sp + 0x504, 12))
        return false;
    out[0] = field<uint32_t>(sp, 0x504);
    out[1] = field<uint32_t>(sp, 0x508);
    out[2] = field<uint32_t>(sp, 0x50C);
    return out[0] != 0;
}

// P1-12: Mirror cSpeciesProfile +0x504..+0x50C into cHerd::mOwnerSpeciesKey (+0x98..+0xA0) whenever updating
// or restoring cHerd::mpSpeciesProfile (+0xA4) so cNest::IsFriendlyNest (0x00C6ABF0) and cDramaManager::OnTick
// never read stale displaced wild species keys.
static void set_herd_species_profile(void* herd, void* sp)
{
    if (!herd || !sp || !readable(herd, 0xA8))
        return;
    field<void*>(herd, 0xA4) = sp;
    uint32_t sk[3] = {};
    if (species_key_of_profile(sp, sk) && sk[0] != 0) {
        field<uint32_t>(herd, 0x98) = sk[0];
        field<uint32_t>(herd, 0x9C) = sk[1];
        field<uint32_t>(herd, 0xA0) = sk[2];
    }
}

static bool is_epic_herd(void* herd)
{
    if (!herd || !readable(herd, 0x90))
        return false;
    uint32_t arch = field<uint32_t>(herd, 0x88);
    return arch == 0xFC811218u || arch == 0x95511253u;
}

static void* find_herd_near(const net::Vec3& pos, float max_dist = 8.0f)
{
    struct Q {
        net::Vec3 pos;
        float best;
        void* found;
    } q{pos, max_dist, nullptr};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (noun != game::kHerdNoun || !game::listed(o, game::kHerdNoun) || !readable(o, 0x220))
                return true;
            net::Vec3 np{};
            if (!herd_nest_pos(o, np))
                return true;
            float d = net::dist(np, q->pos);
            if (d < q->best) {
                q->best = d;
                q->found = o;
            }
            return true;
        },
        &q);
    return q.found;
}

uint8_t herd_owner(void* herd)
{
    if (!herd || !active())
        return 255;
    // Fast O(1) pass against frame-refreshed herd pointers (avoids herd_nest_pos + VirtualQuery walks in h_SpecRelGet).
    for (uint8_t i = 0; i < rivals::kMaxPlayers; i++) {
        if (g_nests[i].assigned && g_cached_herd[i] && g_cached_herd[i] == herd)
            return i;
    }
    for (void* sh : g_cached_saved_herds) {
        if (sh == herd)
            return kPreservedNestOwner;
    }
    // BUG-1821: when every assigned player nest and preserved nest already has a live cached pointer this frame,
    // any other herd is guaranteed to be a wild herd; skip herd_nest_pos() completely.
    if (g_cached_herds_complete)
        return 255;
    net::Vec3 np{};
    const bool have_np = herd_nest_pos(herd, np);
    for (uint8_t i = 0; i < rivals::kMaxPlayers; i++) {
        if (!g_nests[i].assigned)
            continue;
        if (have_np && net::dist(np, g_nests[i].nest_pos) < 5.0f) {
            g_cached_herd[i] = herd;
            return i;
        }
    }
    // BUG-1711 (CRE-22): protect disconnected players' preserved nests in g_saved_players (sentinel 254)
    for (const auto& [pkey, sp] : g_saved_players) {
        (void)pkey;
        if (!sp.nest.assigned)
            continue;
        if (game::live(sp.nest.herd) == herd || (have_np && net::dist(np, sp.nest.nest_pos) < 5.0f))
            return kPreservedNestOwner;
    }
    return 255;
}

static bool is_hex8_label(const std::string& s)
{
    if (s.size() != 8)
        return false;
    for (unsigned char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    return true;
}

// cSpeciesProfile +0x51C is eastl::string16 mName {begin, end, cap} (verified in GetSpeciesName 0x004DA390)
static std::string read_profile_name(void* sp)
{
    if (!sp || !readable((const uint8_t*)sp + 0x51C, 12))
        return {};
    const char16_t* b = field<const char16_t*>(sp, 0x51C);
    const char16_t* e = field<const char16_t*>(sp, 0x520);
    if (!b || e <= b || (size_t)(e - b) > 128 || !readable(b, (size_t)(e - b) * 2))
        return {};
    std::string out;
    for (const char16_t* c = b; c < e; c++) {
        uint32_t u = *c;
        if (u == 0)
            break;
        if (u >= 0xD800 && u <= 0xDBFF && c + 1 < e && c[1] >= 0xDC00 && c[1] <= 0xDFFF) {
            u = 0x10000 + ((u - 0xD800) << 10) + ((uint32_t)c[1] - 0xDC00);
            c++;
        } else if (u >= 0xD800 && u <= 0xDFFF) {
            continue;
        }
        if (u < 0x80) {
            out += (char)u;
        } else if (u < 0x800) {
            out += (char)(0xC0 | (u >> 6));
            out += (char)(0x80 | (u & 0x3F));
        } else if (u < 0x10000) {
            out += (char)(0xE0 | (u >> 12));
            out += (char)(0x80 | ((u >> 6) & 0x3F));
            out += (char)(0x80 | (u & 0x3F));
        } else {
            out += (char)(0xF0 | (u >> 18));
            out += (char)(0x80 | ((u >> 12) & 0x3F));
            out += (char)(0x80 | ((u >> 6) & 0x3F));
            out += (char)(0x80 | (u & 0x3F));
        }
    }
    if (out.empty() || is_hex8_label(out) || out.rfind("Species ", 0) == 0)
        return {};
    return out;
}

static bool guest_migration_active()
{
    if (!a_PlayerGetProperty)
        return false;
    void* nm = game::noun_manager();
    if (!nm || !readable((const uint8_t*)nm + 0x74, 4))
        return false;
    void* pl = field<void*>(nm, 0x74);
    if (!pl || !readable(pl, 0x100))
        return false;
    int st = thiscall<int>(a_PlayerGetProperty, pl, 0x514A219u);
    return st == 1 || st == 2;
}

static std::string lookup_species_name(uint32_t inst)
{
    if (inst == 0)
        return {};
    if (auto it = g_species_names.find(inst); it != g_species_names.end())
        return it->second;
    std::string found;
    auto check_profile_key = [&](uint32_t i, uint32_t t, uint32_t g) {
        if (i == 0 || !found.empty())
            return;
        if (void** slot = game::species_slot({i, t, g}); slot && *slot) {
            std::string nm = read_profile_name(*slot);
            if (!nm.empty()) {
                found = std::move(nm);
                return;
            }
        }
        std::string cn = creations::creation_name({i, t, g});
        if (!cn.empty() && !is_hex8_label(cn))
            found = std::move(cn);
    };
    auto check_inst = [&](uint32_t target) {
        if (target == 0 || !found.empty())
            return;
        if (auto it = g_known_wild_keys.find(target); it != g_known_wild_keys.end())
            check_profile_key(it->second[0], it->second[1], it->second[2]);
        check_profile_key(target, 0x2B978C46u, 0x40626200u);
        if (found.empty() && is_guest()) {
            creations::Key lk = creations::local_species({target, 0x2B978C46u, 0x40626200u});
            if (lk.instance && lk.instance != target)
                check_profile_key(lk.instance, lk.type, lk.group);
        }
        if (!found.empty())
            return;
        for (const auto& o : creations::options(creations::kCreature)) {
            if (o.key.instance == target && !o.name.empty() && !is_hex8_label(o.name)) {
                found = o.name;
                return;
            }
        }
    };
    check_inst(inst);
    if (found.empty()) {
        creations::Key hk = creations::host_species({inst, 0x2B978C46u, 0x40626200u});
        if (hk.instance && hk.instance != inst)
            check_inst(hk.instance);
    }
    if (found.empty() && C.sess) {
        for (uint8_t p = 0; p < rivals::kMaxPlayers; p++) {
            creations::Key pk = creations::player_key(p, creations::kCreature);
            creations::Key po = creations::player_orig(p, creations::kCreature);
            if (pk.instance == inst || po.instance == inst) {
                check_inst(po.instance);
                check_inst(pk.instance);
            }
        }
    }
    if (!found.empty())
        g_species_names[inst] = found;
    return found;
}

static bool arc_crosses_water(const net::Vec3& a, const net::Vec3& b)
{
    float water_r = game::water_radius();
    if (!std::isfinite(water_r) || water_r <= 1.0f)
        return false;
    float la = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    float lb = std::sqrt(b.x * b.x + b.y * b.y + b.z * b.z);
    if (la <= 10.0f || lb <= 10.0f)
        return false;
    net::Vec3 ua{a.x / la, a.y / la, a.z / la};
    net::Vec3 ub{b.x / lb, b.y / lb, b.z / lb};
    float r_mid = 0.5f * (la + lb);
    std::vector<float> samples;
    samples.reserve(12);
    for (int i = 1; i <= 12; i++) {
        float t = (float)i / 13.0f;
        net::Vec3 d{ua.x * (1.0f - t) + ub.x * t, ua.y * (1.0f - t) + ub.y * t, ua.z * (1.0f - t) + ub.z * t};
        float dl = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        if (dl <= 1e-4f)
            continue;
        net::Vec3 p{d.x / dl * r_mid, d.y / dl * r_mid, d.z / dl * r_mid};
        samples.push_back(game::ground_radius(p));
    }
    return has_water_on_samples(water_r, samples);
}

static bool species_matches_player_home(uint8_t pid, uint32_t sp_inst)
{
    if (sp_inst == 0 || !rivals::valid_player(pid) || !g_nests[pid].assigned)
        return false;
    if (g_nests[pid].species_key[0] == sp_inst)
        return true;
    if (is_guest() && g_nests[pid].species_key[0] != 0) {
        creations::Key lk = creations::local_species(
            {g_nests[pid].species_key[0], g_nests[pid].species_key[1] ? g_nests[pid].species_key[1] : 0x2B978C46u,
             g_nests[pid].species_key[2] ? g_nests[pid].species_key[2] : 0x40626200u});
        if (lk.instance == sp_inst)
            return true;
    }
    return false;
}

uint8_t creature_family_owner(void* creature)
{
    if (!creature || !active() || !readable(creature, game::kHerdOff + 4))
        return 255;
    if (creature == game::avatar() || game::is_puppet(creature))
        return 255;
    if (is_guest()) {
        int pid = npc::proxy_id(creature);
        if (pid >= 0) {
            auto it = g_proxy_family_owner.find((uint16_t)pid);
            if (it != g_proxy_family_owner.end() && rivals::valid_player(it->second))
                return it->second;
        }
    }
    void* h = game::herd_of(creature);
    if (h) {
        uint8_t ho = herd_owner(h);
        if (ho != 255)
            return ho;
    }
    // BUG-1583 fallback: when a rival's family creature sits in a temporary herd or before proxy trailer arrives,
    // match its species if it uniquely identifies one assigned player's home species.
    if (g_pvp_symmetry_fix) {
        uint32_t sp = game::species_instance(creature);
        if (sp != 0) {
            uint8_t matched = 255;
            int count = 0;
            for (uint8_t p = 0; p < rivals::kMaxPlayers; p++) {
                if (species_matches_player_home(p, sp)) {
                    matched = p;
                    count++;
                }
            }
            // BUG-1711 (CRE-22): also match preserved disconnected players' home species
            for (const auto& [pkey, saved] : g_saved_players) {
                (void)pkey;
                if (saved.nest.assigned && saved.nest.species_key[0] != 0 && saved.nest.species_key[0] == sp) {
                    matched = kPreservedNestOwner;
                    count++;
                }
            }
            if (count == 1)
                return matched;
        }
    }
    return 255;
}

void* player_herd(uint8_t player_id)
{
    if (!active() || !rivals::valid_player(player_id) || !g_nests[player_id].assigned)
        return nullptr;
    void* ah = game::avatar_herd();
    bool is_rival = (player_id != my_id());
    if (void* h = game::live(g_nests[player_id].herd)) {
        if (!is_rival || h != ah)
            return h;
    }
    if (finite3(g_nests[player_id].nest_pos.x, g_nests[player_id].nest_pos.y, g_nests[player_id].nest_pos.z)) {
        if (void* h = find_herd_near(g_nests[player_id].nest_pos, 10.0f)) {
            if (!is_rival || h != ah) {
                g_nests[player_id].herd = game::live_ref(h, game::kHerdNoun);
                return h;
            }
        }
    }
    return nullptr;
}

void note_proxy_family_owner(uint16_t proxy_id, uint8_t owner)
{
    if (rivals::valid_player(owner))
        g_proxy_family_owner[proxy_id] = owner;
    else
        g_proxy_family_owner.erase(proxy_id);
}

void forget_proxy_family_owner(uint16_t proxy_id) { g_proxy_family_owner.erase(proxy_id); }

bool player_allied_with_species(uint8_t player_id, uint32_t species_inst)
{
    if (!active() || !rivals::valid_player(player_id) || species_inst == 0)
        return false;
    if (is_player_home_species(species_inst) || g_tables.is_extinct(species_inst))
        return false;
    return is_allied_rel(g_tables.get_relation(player_id, species_inst));
}

uint32_t player_species_id(uint8_t player_id)
{
    if (!active() || !rivals::valid_player(player_id))
        return 0;
    if (g_nests[player_id].assigned && g_nests[player_id].species_key[0] != 0)
        return g_nests[player_id].species_key[0];
    if (g_tables.home_species[player_id] != 0)
        return g_tables.home_species[player_id];
    if (player_id == my_id()) {
        if (void* av = game::avatar())
            return game::species_instance(av);
    }
    return 0;
}

int32_t player_species_relation(uint8_t player_id, uint32_t species_inst)
{
    if (!active() || !rivals::valid_player(player_id) || species_inst == 0)
        return kRelNone;
    int32_t rel = g_tables.get_relation(player_id, species_inst);
    // CC-15: fall back to cSpeciesArchetype default relation (tuning+0x390) when player has no recorded
    // relation yet (kRelNone == 0), never overriding an explicit non-zero earned relation.
    if (rel == kRelNone && game::in_creature_stage()) {
        struct DefQ {
            uint32_t sp;
            int32_t def_rel;
        } dq{species_inst, kRelNone};
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                auto* q = (DefQ*)u;
                if (noun != 0x18EB45Eu || !o || !readable(o, 0xE88) || game::species_instance(o) != q->sp)
                    return true;
                void* tun = field<void*>(o, 0xE84);
                if (tun && readable(tun, 0x394)) {
                    int32_t dr = field<int32_t>(tun, 0x390);
                    if (dr >= 1 && dr <= 5) {
                        q->def_rel = dr;
                        return false;
                    }
                }
                return true;
            },
            &dq);
        if (dq.def_rel != kRelNone)
            rel = dq.def_rel;
    }
    return rel;
}

bool is_species_extinct(uint32_t species_inst)
{
    return active() && species_inst != 0 && g_tables.is_extinct(species_inst);
}

static uint8_t creature_player_owner(void* creature)
{
    if (!creature || !active())
        return 255;
    void* av = game::avatar();
    if (creature == av)
        return my_id();
    if (C.sess && C.puppet_of) {
        for (const auto& p : C.sess->players()) {
            if (p.id != my_id() && C.puppet_of(p.id) == creature)
                return p.id;
        }
    }
    // BUG-1652: check recruited pack owner before home family herd so War enemy pack members are owned by their leader.
    uint8_t po = npc::pack_owner_of_creature(creature);
    if (po < rivals::kMaxPlayers)
        return po;
    return creature_family_owner(creature);
}

bool is_player_home_species(uint32_t species_inst)
{
    if (!active() || species_inst == 0)
        return false;
    if (g_tables.is_home_species(species_inst))
        return true;
    for (int i = 0; i < rivals::kMaxPlayers; i++) {
        if (!g_nests[i].assigned || g_nests[i].species_key[0] == 0)
            continue;
        if (g_nests[i].species_key[0] == species_inst)
            return true;
        if (is_guest()) {
            uint32_t rk1 = g_nests[i].species_key[1] ? g_nests[i].species_key[1] : 0x2B978C46u;
            uint32_t rk2 = g_nests[i].species_key[2] ? g_nests[i].species_key[2] : 0x40626200u;
            creations::Key lk = creations::local_species({g_nests[i].species_key[0], rk1, rk2});
            if (lk.instance != 0 && lk.instance == species_inst)
                return true;
        }
    }
    // EARLY-10: preserve R7 home-species protection for players who disconnected from this world
    for (const auto& [pkey, sp] : g_saved_players) {
        if (sp.nest.assigned && sp.nest.species_key[0] == species_inst)
            return true;
    }
    void* av = game::avatar();
    if (av && game::species_instance(av) == species_inst)
        return true;
    return false;
}

static void refresh_known_wild_species()
{
    struct Scan {
        std::map<uint32_t, std::array<uint32_t, 3>> keys;
        std::map<uint32_t, bool> any_alive;
        std::map<uint32_t, bool> any_extinct;
    } scan;
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* s = (Scan*)u;
            if (noun != game::kHerdNoun || !game::listed(o, game::kHerdNoun) || !readable(o, 0x220))
                return true;
            if (!game::herd_nest(o) || is_epic_herd(o))
                return true;
            void* sp = game::herd_species(o);
            uint32_t k[3] = {};
            if (!species_key_of_profile(sp, k))
                return true;
            if (!g_species_names.count(k[0])) {
                if (std::string nm = read_profile_name(sp); !nm.empty())
                    g_species_names[k[0]] = std::move(nm);
            }
            if (is_player_home_species(k[0]))
                return true;
            s->keys[k[0]] = {k[0], k[1], k[2]};
            if (field<uint8_t>(o, 0x190) != 0) // cHerd::mbExtinction (+0x190)
                s->any_extinct[k[0]] = true;
            else
                s->any_alive[k[0]] = true;
            return true;
        },
        &scan);
    for (const auto& [inst, arr] : scan.keys) {
        g_known_wild_keys[inst] = arr;
        if (is_host() && scan.any_extinct[inst] && !scan.any_alive[inst] && !g_tables.is_extinct(inst)) {
            uint32_t k[3] = {arr[0], arr[1], arr[2]};
            g_tables.mark_extinct(k);
        }
    }
}

static bool lookup_wild_key(uint32_t inst, uint32_t out[3], bool allow_fallback = true)
{
    if (inst == 0)
        return false;
    if (auto it = g_known_wild_keys.find(inst); it != g_known_wild_keys.end()) {
        out[0] = it->second[0];
        out[1] = it->second[1];
        out[2] = it->second[2];
        return true;
    }
    // Check tables
    for (int p = 0; p < rivals::kMaxPlayers; p++) {
        auto it = g_tables.by_player[p].find(inst);
        if (it != g_tables.by_player[p].end() && it->second.key[0] == inst) {
            out[0] = it->second.key[0];
            out[1] = it->second.key[1];
            out[2] = it->second.key[2];
            return true;
        }
    }
    if (!allow_fallback)
        return false;
    // Fallback: standard Creature ResourceKey (type 0x2B978C46, group 0x40626200)
    out[0] = inst;
    out[1] = 0x2B978C46u;
    out[2] = 0x40626200u;
    return true;
}

// Ensure an assigned rival player herd is never permanently stuck at 0 live members (BUG-1583).
static void ensure_herd_populated(void* herd, void* sp, uint8_t pid)
{
    if (!g_habitable_nest_fix || !is_host() || !herd || !sp || !rivals::valid_player(pid) || !readable(herd, 0x220))
        return;
    double now = H ? H->time_seconds() : 0.0;
    if (now - g_nests[pid].last_spawn_at < 10.0)
        return;
    void** mb = field<void**>(herd, 0x40);
    void** me = field<void**>(herd, 0x44);
    int count = (mb && me > mb && (me - mb) <= 64 && readable(mb, (size_t)(me - mb) * sizeof(void*)))
                    ? (int)(me - mb)
                    : 0;
    int alive_members = 0;
    void* av = game::avatar();
    for (int i = 0; i < count; i++) {
        void* m = mb[i];
        if (m && m != av && !game::is_puppet(m) && game::listed(m, 0x18EB45Eu) && !game::is_dead(m))
            alive_members++;
    }
    if (alive_members > 0)
        return;
    net::Vec3 np{};
    if (!herd_nest_pos(herd, np))
        return;
    // GD-29 (BUG-1809): pause home-nest family respawns while any War rival is camping within 30 m of the nest.
    if (C.sess) {
        for (const auto& p : C.sess->players()) {
            if (p.id == pid || !rivals::valid_player(p.id) || !rivals::at_war(pid, p.id))
                continue;
            void* body = (p.id == 0) ? av : (C.puppet_of ? C.puppet_of(p.id) : nullptr);
            if (!body || game::is_dead(body))
                continue;
            float d = net::dist(game::position(body), np);
            if (should_pause_nest_respawn(d)) {
                g_nests[pid].last_spawn_at = now;
                if (H && M)
                    H->log(M, SK_INFO,
                           "creature_rivals: paused player %u nest respawn while War rival %u is %.1f m away (GD-29)",
                           (unsigned)pid, (unsigned)p.id, d);
                return;
            }
        }
    }
    float rlen = std::sqrt(np.x * np.x + np.y * np.y + np.z * np.z);
    if (rlen <= 10.0f)
        return;
    net::Vec3 up{np.x / rlen, np.y / rlen, np.z / rlen};
    net::Vec3 ref = std::fabs(up.y) < 0.9f ? net::Vec3{0, 1, 0} : net::Vec3{1, 0, 0};
    net::Vec3 tx{up.y * ref.z - up.z * ref.y, up.z * ref.x - up.x * ref.z, up.x * ref.y - up.y * ref.x};
    float tlen = std::sqrt(tx.x * tx.x + tx.y * tx.y + tx.z * tx.z);
    if (tlen <= 1e-4f)
        return;
    tx = {tx.x / tlen, tx.y / tlen, tx.z / tlen};
    net::Vec3 ty{up.y * tx.z - up.z * tx.y, up.z * tx.x - up.x * tx.z, up.x * tx.y - up.y * tx.x};

    g_nests[pid].last_spawn_at = now;
    int spawned = 0;
    for (int i = 0; i < 3; i++) {
        float ang = (float)i * 2.0943951f; // 120 degrees apart around nest
        float ca = std::cos(ang) * 4.5f;
        float sa = std::sin(ang) * 4.5f;
        net::Vec3 dst{np.x + tx.x * ca + ty.x * sa, np.y + tx.y * ca + ty.y * sa, np.z + tx.z * ca + ty.z * sa};
        float gr = game::ground_radius(dst);
        float dl = std::sqrt(dst.x * dst.x + dst.y * dst.y + dst.z * dst.z);
        if (gr > 10.0f && dl > 10.0f) {
            float s = (gr + 0.3f) / dl;
            dst = {dst.x * s, dst.y * s, dst.z * s};
        }
        if (game::spawn_creature(dst, sp, herd)) {
            spawned++;
            g_family_spawns++;
        }
    }
    if (spawned > 0 && H && M)
        H->log(M, SK_INFO, "creature_rivals: populated empty player %u herd %p with %d family member(s) (BUG-1583/GD-29)",
               (unsigned)pid, herd, spawned);
}

// ---------------- R2: Host Nest & Family Herd Takeover ----------------
static void swap_herd_species(void* herd, void* sp, uint8_t pid)
{
    if (!herd || !sp || herd == game::avatar_herd() || !readable(herd, 0x220))
        return;
    // Preserve the original wild herd species before overwriting +0xA4 (needed by host save hooks)
    if (rivals::valid_player(pid) && !g_nests[pid].orig_species_profile) {
        if (void* cur_sp = game::herd_species(herd); cur_sp && cur_sp != sp) {
            g_nests[pid].orig_species_profile = cur_sp;
            uint32_t osk[3] = {};
            if (species_key_of_profile(cur_sp, osk) && osk[0] != 0) {
                g_nests[pid].orig_species_inst = osk[0];
                g_nests[pid].orig_species_key[0] = osk[0];
                g_nests[pid].orig_species_key[1] = osk[1];
                g_nests[pid].orig_species_key[2] = osk[2];
            }
        }
    }
    // Preserve and disable wild herd evolution (wsync.cpp:1106: +0x85 mbShouldEvolve, +0x94 mDNAEvolutionThreshold)
    // so CreatureGame_Update never evolves a guest's assigned nest into a wild species chain.
    if (rivals::valid_player(pid) && !g_nests[pid].saved_evo) {
        g_nests[pid].orig_should_evolve = field<uint8_t>(herd, 0x85);
        g_nests[pid].orig_evo_threshold = field<float>(herd, 0x94);
        g_nests[pid].saved_evo = true;
    }
    field<uint8_t>(herd, 0x85) = 0;
    field<float>(herd, 0x94) = 1.0e9f;
    // Normalize wild herd scale multiplier (+0x150) and damage multiplier (+0x158) so custom-species Guests stay fair.
    if (readable((const uint8_t*)herd + 0x150, 4)) {
        float hs = field<float>(herd, 0x150);
        if (!std::isfinite(hs) || std::fabs(hs - 1.0f) > 1e-4f) {
            if (rivals::valid_player(pid) && !g_nests[pid].saved_scale) {
                g_nests[pid].orig_herd_scale = std::isfinite(hs) && hs > 0.0f ? hs : 1.0f;
                g_nests[pid].saved_scale = true;
            }
            field<float>(herd, 0x150) = 1.0f;
        }
    }
    if (readable((const uint8_t*)herd + 0x158, 4)) {
        float dm = field<float>(herd, 0x158);
        if (!std::isfinite(dm) || std::fabs(dm - 1.0f) > 1e-4f) {
            if (rivals::valid_player(pid) && !g_nests[pid].saved_damage) {
                g_nests[pid].orig_herd_damage = std::isfinite(dm) && dm > 0.0f ? dm : 1.0f;
                g_nests[pid].saved_damage = true;
            }
            field<float>(herd, 0x158) = 1.0f;
        }
    }
    // Set herd's species profile (+0xA4) and mirror mOwnerSpeciesKey (+0x98..+0xA0) (P1-12)
    set_herd_species_profile(herd, sp);
    // Keep herd alive, non-extinct, enabled, with preserved family size >= 3 (R7)
    field<uint8_t>(herd, 0x190) = 0; // mbExtinct = 0
    if (void* ns = game::herd_nest(herd); ns && readable(ns, 0x124))
        field<uint8_t>(ns, 0x120) = 0; // nest not extinct
    if (field<int32_t>(herd, 0xF4) < 3)
        field<int32_t>(herd, 0xF4) = 3;
    if (a_HerdSetEnabled && !field<uint8_t>(herd, 0x218))
        thiscall<void>(a_HerdSetEnabled, herd, true);
    // Swap existing live members in herd+0x40..+0x44 to guest's species
    void** mb = field<void**>(herd, 0x40);
    void** me = field<void**>(herd, 0x44);
    int count = (mb && me > mb && (me - mb) <= 64 && readable(mb, (size_t)(me - mb) * sizeof(void*)))
                    ? (int)(me - mb)
                    : 0;
    void* av = game::avatar();
    for (int i = 0; i < count; i++) {
        void* m = mb[i];
        if (!m || m == av || game::is_puppet(m) || !game::listed(m, 0x18EB45Eu))
            continue;
        if (game::species_profile(m) == sp)
            continue;
        if (a_CreatureSetSpecies) {
            int age = readable((const uint8_t*)m + 0xB34, 4) ? *(const int*)((const uint8_t*)m + 0xB34) : 1;
            thiscall<bool>(a_CreatureSetSpecies, m, sp, age, true);
        } else if (a_CreatureSetSpeciesProfile) {
            thiscall<void>(a_CreatureSetSpeciesProfile, m, sp);
        }
    }
    ensure_herd_populated(herd, sp, pid);
    uint32_t sk[3] = {};
    if (species_key_of_profile(sp, sk)) {
        g_nests[pid].species_key[0] = sk[0];
        g_nests[pid].species_key[1] = sk[1];
        g_nests[pid].species_key[2] = sk[2];
        g_tables.set_home_species(pid, sk[0]);
        // BUG-1687: register Guest's home species in cSpeciesRelationshipManager so Host/Guest never trigger
        // "Met another species" cutscenes or greeting spam on Guest's own nestmates.
        social::write_native_record(sk, kRelAllied, 0, 0, 0);
    }
    g_nests[pid].species_swapped = true;
    g_herd_swaps++;
    if (H && M)
        H->log(M, SK_INFO, "creature_rivals: swapped herd %p (player %u, %d members) to species %08X", herd,
               (unsigned)pid, count, g_nests[pid].species_key[0]);
}

static void host_broadcast_assignments()
{
    if (!is_host() || !active())
        return;
    std::vector<AssignEntry> entries;
    for (uint8_t i = 0; i < rivals::kMaxPlayers; i++) {
        if (!g_nests[i].assigned)
            continue;
        AssignEntry e{};
        e.player_id = i;
        e.nest_x = g_nests[i].nest_pos.x;
        e.nest_y = g_nests[i].nest_pos.y;
        e.nest_z = g_nests[i].nest_pos.z;
        e.species_key[0] = g_nests[i].species_key[0];
        e.species_key[1] = g_nests[i].species_key[1];
        e.species_key[2] = g_nests[i].species_key[2];
        e.flags = 1u | (g_nests[i].species_swapped ? 2u : 0u);
        entries.push_back(e);
    }
    if (entries.empty())
        return;
    net::Writer w;
    write_assign(w, entries);
    rivals::broadcast_faction(rivals::Stage::Creature, kSkAssign, w);
    g_assigns_tx++;
}

static bool host_has_unassigned_player()
{
    if (!C.sess)
        return false;
    void* ah = game::avatar_herd();
    if (!g_nests[0].assigned || (ah && game::live(g_nests[0].herd) != ah))
        return true;
    for (const auto& p : C.sess->players()) {
        if (p.id == 0 || !rivals::valid_player(p.id))
            continue;
        void* gh = game::live(g_nests[p.id].herd);
        if (!g_nests[p.id].assigned || !gh || (ah && gh == ah))
            return true;
    }
    return false;
}

// GD-54 (BUG-1809): true if a nest at `pos` (or its herd) belongs to an assigned or preserved Guest home nest.
// Used by nest.cpp h_JoinNestHerd to symmetrically block Host from migrating onto a Guest's home nest.
bool host_nest_occupied_by_rival(const net::Vec3& pos)
{
    if (!is_host() || !active() || !finite3(pos.x, pos.y, pos.z))
        return false;
    void* nh = find_herd_near(pos, 12.0f);
    for (uint8_t pid = 1; pid < rivals::kMaxPlayers; pid++) {
        if (!g_nests[pid].assigned)
            continue;
        void* gh = game::live(g_nests[pid].herd);
        if ((nh && gh && gh == nh) || net::dist(g_nests[pid].nest_pos, pos) < 10.0f)
            return true;
    }
    for (const auto& [pkey, sp] : g_saved_players) {
        (void)pkey;
        if (!sp.nest.assigned)
            continue;
        void* gh = game::live(sp.nest.herd);
        if ((nh && gh && gh == nh) || net::dist(sp.nest.nest_pos, pos) < 10.0f)
            return true;
    }
    return false;
}

static void host_assign_nests(bool force_reassign = false)
{
    if (!is_host() || !active())
        return;
    void* av = game::avatar();
    void* ah = game::avatar_herd();
    if (!av || !ah)
        return;

    // 1. Record host's home nest (player 0), including species/nest updates after host Creature Editor or migration.
    // GD-54 (BUG-1809): symmetrically block Host from evicting an assigned or preserved Guest home nest.
    net::Vec3 hpos{};
    if (!herd_nest_pos(ah, hpos))
        return;
    bool changed = false;
    if (!force_reassign && g_nests[0].assigned) {
        bool collides_guest = false;
        uint8_t collided_pid = 255;
        for (uint8_t pid = 1; pid < rivals::kMaxPlayers; pid++) {
            if (!g_nests[pid].assigned)
                continue;
            void* gh = game::live(g_nests[pid].herd);
            if (gh == ah || net::dist(g_nests[pid].nest_pos, hpos) < 10.0f) {
                collides_guest = true;
                collided_pid = pid;
                break;
            }
        }
        if (!collides_guest) {
            for (const auto& [pkey, sp] : g_saved_players) {
                (void)pkey;
                if (!sp.nest.assigned)
                    continue;
                void* gh = game::live(sp.nest.herd);
                if (gh == ah || net::dist(sp.nest.nest_pos, hpos) < 10.0f) {
                    collides_guest = true;
                    break;
                }
            }
        }
        if (collides_guest) {
            void* prev_ah = game::live(g_nests[0].herd);
            if (!prev_ah && finite3(g_nests[0].nest_pos.x, g_nests[0].nest_pos.y, g_nests[0].nest_pos.z))
                prev_ah = find_herd_near(g_nests[0].nest_pos, 10.0f);
            void* prev_nest = prev_ah && prev_ah != ah ? game::herd_nest(prev_ah) : nullptr;
            if (prev_nest && a_JoinNestHerd) {
                cdecl_call<bool>(a_JoinNestHerd, prev_nest);
                if (H && M)
                    H->log(M, SK_INFO,
                           "creature_rivals: blocked Host eviction of %s home nest; reverted Host to previous nest herd %p (GD-54)",
                           collided_pid != 255 ? ("player " + std::to_string(collided_pid)).c_str() : "preserved player",
                           prev_ah);
                ah = game::avatar_herd();
                if (!ah || !herd_nest_pos(ah, hpos))
                    return;
            }
        }
    }
    game::Key hk = game::species_key(av);
    bool host_updated = !g_nests[0].assigned || force_reassign || game::live(g_nests[0].herd) != ah ||
                        (hk.instance != 0 && g_nests[0].species_key[0] != hk.instance) ||
                        net::dist(g_nests[0].nest_pos, hpos) > 5.0f;
    if (host_updated) {
        g_nests[0].assigned = true;
        g_nests[0].species_swapped = true;
        g_nests[0].perspective_applied = true;
        g_nests[0].herd = game::live_ref(ah, game::kHerdNoun);
        g_nests[0].nest_pos = hpos;
        g_nests[0].species_key[0] = hk.instance;
        g_nests[0].species_key[1] = hk.type;
        g_nests[0].species_key[2] = hk.group;
        g_tables.set_home_species(0, hk.instance);
        changed = true;
    }

    // 1a. Fallback collision guard (only if Host had no previous nest to revert to, e.g. initial spawn/force_reassign)
    for (uint8_t pid = 1; pid < rivals::kMaxPlayers; pid++) {
        if (!g_nests[pid].assigned)
            continue;
        void* gh = game::live(g_nests[pid].herd);
        if (gh == ah || net::dist(g_nests[pid].nest_pos, hpos) < 10.0f) {
            if (H && M)
                H->log(M, SK_INFO,
                       "creature_rivals: host avatar herd %p collided with player %u nest (no prior host nest); reassigning player %u",
                       ah, (unsigned)pid, (unsigned)pid);
            g_nests[pid] = PlayerNest{};
            changed = true;
        }
    }
    for (auto& [pkey, sp] : g_saved_players) {
        if (!sp.nest.assigned)
            continue;
        void* gh = game::live(sp.nest.herd);
        if (gh == ah || net::dist(sp.nest.nest_pos, hpos) < 10.0f) {
            if (H && M)
                H->log(M, SK_INFO,
                       "creature_rivals: host avatar herd %p collided with saved player %s nest (no prior host nest); clearing for rejoin reassign",
                       ah, pkey.c_str());
            sp.nest = PlayerNest{};
        }
    }

    // 1b. Reclaim saved nests/relations for rejoining guests and re-attach live herds by nest position
    if (!force_reassign) {
        for (const auto& p : C.sess->players()) {
            uint8_t pid = p.id;
            if (pid == 0 || !rivals::valid_player(pid))
                continue;
            std::string pkey = player_stable_key(pid);
            if (!pkey.empty())
                g_slot_key[pid] = pkey;
            if (!g_nests[pid].assigned && !pkey.empty()) {
                auto it = g_saved_players.find(pkey);
                if (it != g_saved_players.end()) {
                    if (it->second.nest.assigned) {
                        g_nests[pid] = it->second.nest;
                        g_nests[pid].perspective_applied = false;
                        if (g_nests[pid].species_key[0] != 0)
                            g_tables.set_home_species(pid, g_nests[pid].species_key[0]);
                    }
                    if (!it->second.rels.empty()) {
                        for (const auto& [inst, e] : it->second.rels) {
                            if (is_allied_rel(e.relation))
                                g_tables.ever_allied[pid].insert(inst);
                            if (e.impressed > 0)
                                g_tables.max_impressed[pid][inst] =
                                    std::max(g_tables.max_impressed[pid][inst], e.impressed);
                        }
                        g_tables.by_player[pid] = std::move(it->second.rels);
                    }
                    for (uint32_t inst : it->second.ever_allied)
                        g_tables.ever_allied[pid].insert(inst);
                    for (const auto& [inst, hi] : it->second.max_impressed)
                        g_tables.max_impressed[pid][inst] = std::max(g_tables.max_impressed[pid][inst], hi);
                    g_saved_players.erase(it);
                    changed = true;
                    if (H && M)
                        H->log(M, SK_INFO,
                               "creature_rivals: reclaimed preserved nest/relations for rejoined player %u (%s, EARLY-10)",
                               (unsigned)pid, pkey.c_str());
                }
            }
            if (!g_nests[pid].assigned || game::live(g_nests[pid].herd))
                continue;
            if (void* existing = find_herd_near(g_nests[pid].nest_pos, 10.0f); existing && existing != ah)
                g_nests[pid].herd = game::live_ref(existing, game::kHerdNoun);
        }
    }

    // 2. Scan all planet nest herds ONLY when force_reassign or at least one connected guest needs a nest pick
    bool need_scan = force_reassign;
    if (!need_scan) {
        for (const auto& p : C.sess->players()) {
            if (p.id != 0 && rivals::valid_player(p.id) &&
                (!g_nests[p.id].assigned || !game::live(g_nests[p.id].herd))) {
                need_scan = true;
                break;
            }
        }
    }

    rivals::BaseDistance pref = rivals::base_distance();
    g_last_assigned_dist = pref;

    if (need_scan) {
        struct CandWrap {
            NestCandidate nc;
            void* ptr;
            void* orig_sp;
            uint32_t orig_key[3];
        };
        struct ScanCtx {
            std::vector<CandWrap>* wraps;
        };
        std::vector<CandWrap> wraps;
        std::vector<NestCandidate> cands;
        ScanCtx sctx{&wraps};
        game::for_each_object(
            [](void* o, uint32_t noun, void* u) {
                auto* ctx = (ScanCtx*)u;
                if (noun != game::kHerdNoun || !game::listed(o, game::kHerdNoun) || !readable(o, 0x220))
                    return true;
                if (!game::herd_nest(o) || !field<uint32_t>(o, 0x88)) // must have real nest & archetype
                    return true;
                net::Vec3 np{};
                if (!herd_nest_pos(o, np))
                    return true;
                void* sp = game::herd_species(o);
                uint32_t sk[3] = {};
                species_key_of_profile(sp, sk);
                void** mb = field<void**>(o, 0x40);
                void** me = field<void**>(o, 0x44);
                int mcnt = (mb && me >= mb && (me - mb) <= 64) ? (int)(me - mb) : 0;
                NestCandidate nc{};
                nc.id = game::object_serial(o);
                if (nc.id == 0)
                    nc.id = (uint32_t)(uintptr_t)o;
                nc.x = np.x;
                nc.y = np.y;
                nc.z = np.z;
                nc.species_inst = sk[0];
                nc.is_avatar_herd = field<uint8_t>(o, 0x84) != 0;
                nc.has_nest = true;
                nc.is_epic = is_epic_herd(o);
                nc.is_extinct = field<uint8_t>(o, 0x190) != 0;
                nc.members = mcnt;
                nc.water_between_host = false;
                if (mcnt > 0 && readable(mb, (size_t)mcnt * sizeof(void*))) {
                    float hp_sum = 0.0f;
                    int hp_n = 0;
                    for (int mi = 0; mi < mcnt; mi++) {
                        void* m = mb[mi];
                        if (m && !game::is_dead(m)) {
                            float mh = game::max_health(m);
                            if (std::isfinite(mh) && mh > 0.0f) {
                                hp_sum += mh;
                                hp_n++;
                            }
                        }
                    }
                    if (hp_n > 0)
                        nc.avg_max_hp = hp_sum / (float)hp_n;
                }
                // BUG-1687: unloaded distant herds (mcnt == 0) previously left avg_max_hp == 0 and bypassed
                // the starter-zone HP filter. Estimate their real HP from cHerd+0x154 or cSpeciesProfile+0x56C.
                if (nc.avg_max_hp <= 0.0f) {
                    float est = readable((const uint8_t*)o + 0x154, 4) ? field<float>(o, 0x154) : 0.0f;
                    if (!std::isfinite(est) || est <= 0.0f) {
                        float sp_bonus = (sp && readable((const uint8_t*)sp + 0x56C, 4))
                                             ? field<float>(sp, 0x56C)
                                             : 0.0f;
                        float lvl0 = a_LevelHealth ? cdecl_call<float>(a_LevelHealth, 0) : 10.0f;
                        if (std::isfinite(sp_bonus) && sp_bonus >= 0.0f && std::isfinite(lvl0) && lvl0 > 0.0f)
                            est = lvl0 + sp_bonus;
                    }
                    if (std::isfinite(est) && est > 0.0f && est <= 500.0f)
                        nc.avg_max_hp = est;
                }
                ctx->wraps->push_back({nc, o, sp, {sk[0], sk[1], sk[2]}});
                return true;
            },
            &sctx);

        // Dry-land hop BFS from Host across non-epic, non-extinct planet nests so curved continents
        // with bays stay connected on Host's landmass while oceans separate foreign continents.
        if (g_habitable_nest_fix && !wraps.empty()) {
            std::vector<bool> dry_reached(wraps.size(), false);
            std::vector<size_t> q;
            for (size_t i = 0; i < wraps.size(); i++) {
                const auto& nc = wraps[i].nc;
                if (nc.is_avatar_herd || nc.is_epic || nc.is_extinct)
                    continue;
                net::Vec3 np{nc.x, nc.y, nc.z};
                if (net::dist(hpos, np) <= kLandClusterRadius && !arc_crosses_water(hpos, np)) {
                    dry_reached[i] = true;
                    q.push_back(i);
                }
            }
            for (size_t qi = 0; qi < q.size(); qi++) {
                const auto& a = wraps[q[qi]].nc;
                net::Vec3 pa{a.x, a.y, a.z};
                for (size_t i = 0; i < wraps.size(); i++) {
                    if (dry_reached[i])
                        continue;
                    const auto& b = wraps[i].nc;
                    if (b.is_avatar_herd || b.is_epic || b.is_extinct)
                        continue;
                    net::Vec3 pb{b.x, b.y, b.z};
                    if (net::dist(pa, pb) <= kLandClusterRadius && !arc_crosses_water(pa, pb)) {
                        dry_reached[i] = true;
                        q.push_back(i);
                    }
                }
            }
            for (size_t i = 0; i < wraps.size(); i++) {
                if (dry_reached[i]) {
                    wraps[i].nc.water_between_host = false;
                } else {
                    const auto& nc = wraps[i].nc;
                    wraps[i].nc.water_between_host = arc_crosses_water(hpos, {nc.x, nc.y, nc.z});
                }
            }
        }

        NestCandidate host_nc{};
        host_nc.id = game::object_serial(ah);
        host_nc.x = hpos.x;
        host_nc.y = hpos.y;
        host_nc.z = hpos.z;
        host_nc.is_avatar_herd = true;
        host_nc.has_nest = true;
        for (const auto& w : wraps)
            cands.push_back(w.nc);

        std::vector<uint32_t> taken;
        if (host_nc.id)
            taken.push_back(host_nc.id);
        if (!force_reassign) {
            for (int i = 1; i < rivals::kMaxPlayers; i++) {
                if (g_nests[i].assigned) {
                    if (void* h = game::live(g_nests[i].herd))
                        taken.push_back(game::object_serial(h));
                }
            }
            // EARLY-10: reserve disconnected players' nests so newly joining guests do not steal them
            for (auto& [pkey, sp] : g_saved_players) {
                if (!sp.nest.assigned)
                    continue;
                void* h = game::live(sp.nest.herd);
                if (!h)
                    h = find_herd_near(sp.nest.nest_pos, 10.0f);
                if (h) {
                    uint32_t ser = game::object_serial(h);
                    taken.push_back(ser ? ser : (uint32_t)(uintptr_t)h);
                }
            }
        }

        float host_hp = 0.0f;
        if (void* hav = game::avatar()) {
            float mh = game::max_health(hav);
            if (std::isfinite(mh) && mh > 0.0f)
                host_hp = mh;
        }
        int host_brain = game::brain_level();
        for (const auto& p : C.sess->players()) {
            uint8_t pid = p.id;
            if (pid == 0 || !rivals::valid_player(pid))
                continue;
            bool need_pick = force_reassign || !g_nests[pid].assigned || !game::live(g_nests[pid].herd);
            if (need_pick) {
                // BUG-1687: evaluate starter-zone protection from Guest's own brain level, not Host's
                // (so a Guest joining after Host leveled up still spawns in a starter-tier zone).
                bool guest_starter = g_starter_nest_fix && (!g_guest_prog[pid].known || g_guest_prog[pid].brain_level == 0);
                float ref_hp = (guest_starter && host_brain > 0) ? 10.0f : host_hp;
                uint32_t chosen_id = select_nest_for_guest(host_nc, cands, taken, pref, guest_starter, ref_hp);
                if (chosen_id != 0) {
                    for (const auto& w : wraps) {
                        if (w.nc.id == chosen_id) {
                            g_nests[pid] = PlayerNest{};
                            g_nests[pid].assigned = true;
                            g_nests[pid].herd = game::live_ref(w.ptr, game::kHerdNoun);
                            g_nests[pid].nest_pos = {w.nc.x, w.nc.y, w.nc.z};
                            g_nests[pid].orig_species_inst = w.nc.species_inst;
                            g_nests[pid].orig_species_profile = w.orig_sp;
                            g_nests[pid].orig_species_key[0] = w.orig_key[0];
                            g_nests[pid].orig_species_key[1] = w.orig_key[1];
                            g_nests[pid].orig_species_key[2] = w.orig_key[2];
                            g_nests[pid].species_key[0] = w.nc.species_inst;
                            taken.push_back(chosen_id);
                            changed = true;
                            if (H && M)
                                H->log(M, SK_INFO,
                                       "creature_rivals: assigned nest herd %p at (%.1f %.1f %.1f, dist=%.1f, members=%d, avg_hp=%.1f, water=%d, pref=%s, starter=%d) to player %u",
                                       w.ptr, w.nc.x, w.nc.y, w.nc.z, net::dist(g_nests[pid].nest_pos, hpos),
                                       w.nc.members, w.nc.avg_max_hp, (int)w.nc.water_between_host,
                                       rivals::distance_name(pref), (int)g_starter_nest_fix, (unsigned)pid);
                            break;
                        }
                    }
                }
            }
        }
    }

    // 3. Lightweight species swap & R7 non-extinction invariant on Host (pid 0, GD-29) and assigned guest herds
    if (ah && readable(ah, 0x220)) {
        if (field<uint8_t>(ah, 0x85) != 0)
            field<uint8_t>(ah, 0x85) = 0;
        if (field<uint8_t>(ah, 0x190) != 0)
            field<uint8_t>(ah, 0x190) = 0;
        if (void* ns = game::herd_nest(ah); ns && readable(ns, 0x124) && field<uint8_t>(ns, 0x120) != 0)
            field<uint8_t>(ns, 0x120) = 0;
        if (field<int32_t>(ah, 0xF4) < 3)
            field<int32_t>(ah, 0xF4) = 3;
        if (void* hsp = game::herd_species(ah))
            ensure_herd_populated(ah, hsp, 0);
    }
    for (const auto& p : C.sess->players()) {
        uint8_t pid = p.id;
        if (pid == 0 || !rivals::valid_player(pid) || !g_nests[pid].assigned)
            continue;
        void* herd = game::live(g_nests[pid].herd);
        if (!herd || herd == ah)
            continue;
        void* gsp = creations::player_species(pid);
        // BUG-2025: inspect EVERY live member in herd+0x40..+0x44 against gsp (not only herd+0xA4 != gsp)
        // so neutral wild species cannot linger or mutate inside Guest's healing nest.
        bool need_swap = (gsp != nullptr) && (game::herd_species(herd) != gsp);
        if (gsp && !need_swap && readable(herd, 0x48)) {
            void** mb = field<void**>(herd, 0x40);
            void** me = field<void**>(herd, 0x44);
            if (mb && me > mb && me - mb <= 64 && readable(mb, (size_t)((uint8_t*)me - (uint8_t*)mb))) {
                void* av = game::avatar();
                for (void** it = mb; it < me; ++it) {
                    void* m = *it;
                    if (!m || m == av || game::is_puppet(m) || !game::creature_listed(m) || game::is_dead(m))
                        continue;
                    if (game::species_profile(m) != gsp) {
                        need_swap = true;
                        break;
                    }
                }
            }
        }
        if (need_swap) {
            swap_herd_species(herd, gsp, pid);
            changed = true;
        } else if (gsp && g_nests[pid].species_key[0] == g_nests[pid].orig_species_inst) {
            uint32_t sk[3] = {};
            if (species_key_of_profile(gsp, sk)) {
                g_nests[pid].species_key[0] = sk[0];
                g_nests[pid].species_key[1] = sk[1];
                g_nests[pid].species_key[2] = sk[2];
                g_nests[pid].species_swapped = true;
                g_tables.set_home_species(pid, sk[0]);
                changed = true;
            }
        }
        // Enforce R7 home nest non-extinction, wild-evolution block, and normalized herd scale
        if (readable(herd, 0x220)) {
            if (field<uint8_t>(herd, 0x85) != 0)
                field<uint8_t>(herd, 0x85) = 0;
            if (field<float>(herd, 0x94) < 1.0e8f)
                field<float>(herd, 0x94) = 1.0e9f;
            if (std::fabs(field<float>(herd, 0x150) - 1.0f) > 1e-4f)
                field<float>(herd, 0x150) = 1.0f;
            // CC-33: also normalize cHerd::mDamageScale (+0x158) = 1.0f (EP1 CreatureAbilityHit 0x00C205F6; covered by readable(herd, 0x220)).
            if (std::fabs(field<float>(herd, 0x158) - 1.0f) > 1e-4f)
                field<float>(herd, 0x158) = 1.0f;
            if (field<uint8_t>(herd, 0x190) != 0)
                field<uint8_t>(herd, 0x190) = 0;
            if (void* ns = game::herd_nest(herd); ns && readable(ns, 0x124) && field<uint8_t>(ns, 0x120) != 0)
                field<uint8_t>(ns, 0x120) = 0;
            if (field<int32_t>(herd, 0xF4) < 3)
                field<int32_t>(herd, 0xF4) = 3;
            // BUG-2025: skip ensure_herd_populated while creations::player_species(pid) == nullptr so wild species never spawn in Guest's home nest.
            if (gsp)
                ensure_herd_populated(herd, gsp, pid);
        }
    }

    // EARLY-10: maintain R7 home-nest non-extinction for disconnected players' preserved nests
    for (auto& [pkey, sp] : g_saved_players) {
        if (!sp.nest.assigned)
            continue;
        void* herd = game::live(sp.nest.herd);
        if (!herd)
            herd = find_herd_near(sp.nest.nest_pos, 10.0f);
        if (herd && herd != ah && readable(herd, 0x220)) {
            sp.nest.herd = game::live_ref(herd, game::kHerdNoun);
            if (field<uint8_t>(herd, 0x85) != 0)
                field<uint8_t>(herd, 0x85) = 0;
            if (field<float>(herd, 0x94) < 1.0e8f)
                field<float>(herd, 0x94) = 1.0e9f;
            if (field<uint8_t>(herd, 0x190) != 0)
                field<uint8_t>(herd, 0x190) = 0;
            if (void* ns = game::herd_nest(herd); ns && readable(ns, 0x124) && field<uint8_t>(ns, 0x120) != 0)
                field<uint8_t>(ns, 0x120) = 0;
            if (field<int32_t>(herd, 0xF4) < 3)
                field<int32_t>(herd, 0xF4) = 3;
        }
    }

    if (changed)
        host_broadcast_assignments();
}

// ---------------- R1: Guest Perspective Swap ----------------
static void guest_apply_perspective()
{
    if (!is_guest() || !active())
        return;
    uint8_t me = my_id();
    if (!rivals::valid_player(me) || !g_nests[me].assigned)
        return;
    void* av = game::avatar();
    if (!av || !a_JoinNestHerd)
        return;

    void* target_herd = game::live(g_nests[me].herd);
    if (!target_herd) {
        target_herd = find_herd_near(g_nests[me].nest_pos, 10.0f);
        if (target_herd)
            g_nests[me].herd = game::live_ref(target_herd, game::kHerdNoun);
    }
    if (!target_herd || !readable(target_herd, 0x220))
        return;
    void* target_nest = game::herd_nest(target_herd);
    if (!target_nest)
        return;

    // Pin brain range [0, 4] so CreatureGame_NestHerdFor(0) ALWAYS picks this herd for minimap & respawn (R1)
    if (!g_nests[me].saved_brain) {
        g_nests[me].orig_min_brain = field<int32_t>(target_herd, 0x120);
        g_nests[me].orig_max_brain = field<int32_t>(target_herd, 0x124);
        g_nests[me].saved_brain = true;
    }
    field<int32_t>(target_herd, 0x120) = 0;
    field<int32_t>(target_herd, 0x124) = kMaxBrainLevel;
    field<uint8_t>(target_herd, 0x85) = 0;
    field<float>(target_herd, 0x94) = 1.0e9f;
    field<uint8_t>(target_herd, 0x190) = 0; // never extinct
    // Normalize wild herd scale (+0x150) and damage (+0x158) multipliers before adopting so Guest avatar is fair.
    bool scale_normalized = false;
    if (readable((const uint8_t*)target_herd + 0x150, 4)) {
        float hs = field<float>(target_herd, 0x150);
        if (!std::isfinite(hs) || std::fabs(hs - 1.0f) > 1e-4f) {
            if (!g_nests[me].saved_scale) {
                g_nests[me].orig_herd_scale = std::isfinite(hs) && hs > 0.0f ? hs : 1.0f;
                g_nests[me].saved_scale = true;
            }
            field<float>(target_herd, 0x150) = 1.0f;
            scale_normalized = true;
            if (H && M)
                H->log(M, SK_INFO, "creature_rivals: normalized guest nest herd %p scale +0x150 (%.3f -> 1.0)",
                       target_herd, hs);
        }
    }
    if (readable((const uint8_t*)target_herd + 0x158, 4)) {
        float dm = field<float>(target_herd, 0x158);
        if (!std::isfinite(dm) || std::fabs(dm - 1.0f) > 1e-4f) {
            if (!g_nests[me].saved_damage) {
                g_nests[me].orig_herd_damage = std::isfinite(dm) && dm > 0.0f ? dm : 1.0f;
                g_nests[me].saved_damage = true;
            }
            field<float>(target_herd, 0x158) = 1.0f;
        }
    }
    if (void* sp = game::species_profile(av); sp && game::herd_species(target_herd) != sp)
        set_herd_species_profile(target_herd, sp);

    creations::Key want = creations::own_here(creations::kCreature);
    bool av_swapped = (want.instance == 0) || (game::species_key(av).instance == want.instance);
    double now = H ? H->time_seconds() : 0.0;
    bool settled = av_swapped || (g_world_epoch_entered_at > 0.0 && now - g_world_epoch_entered_at >= 8.0);

    void* cur_herd = game::avatar_herd();
    if (cur_herd != target_herd || game::herd_of(av) != target_herd) {
        cdecl_call<bool>(a_JoinNestHerd, target_nest);
        if (scale_normalized) {
            float ns = vcall<float>(av, 0x80 / 4, (uint32_t)0);
            if (std::isfinite(ns) && ns > 0.1f && ns < 20.0f)
                game::set_scale(av, ns);
        }
        // Move guest avatar near its own nest on first perspective swap (offset 4 m along tangent, grounded)
        net::Vec3 np = g_nests[me].nest_pos;
        float rlen = std::sqrt(np.x * np.x + np.y * np.y + np.z * np.z);
        if (rlen > 10.0f) {
            net::Vec3 up{np.x / rlen, np.y / rlen, np.z / rlen};
            net::Vec3 ref = std::fabs(up.y) < 0.9f ? net::Vec3{0, 1, 0} : net::Vec3{1, 0, 0};
            net::Vec3 tx{up.y * ref.z - up.z * ref.y, up.z * ref.x - up.x * ref.z, up.x * ref.y - up.y * ref.x};
            float tlen = std::sqrt(tx.x * tx.x + tx.y * tx.y + tx.z * tx.z);
            if (tlen > 1e-4f) {
                net::Vec3 dst{np.x + tx.x / tlen * 5.0f, np.y + tx.y / tlen * 5.0f, np.z + tx.z / tlen * 5.0f};
                float gr = game::ground_radius(dst);
                float dlen = std::sqrt(dst.x * dst.x + dst.y * dst.y + dst.z * dst.z);
                if (gr > 10.0f && dlen > 10.0f) {
                    float s = (gr + 0.5f) / dlen;
                    dst = {dst.x * s, dst.y * s, dst.z * s};
                }
                game::teleport(av, dst, game::orientation(av));
            }
        }
        g_nests[me].perspective_applied = settled;
        g_persp_swaps++;
        if (H && M)
            H->log(M, SK_INFO, "creature_rivals: guest perspective swapped to own nest herd %p at (%.1f %.1f %.1f) (av_swapped=%d)",
                   target_herd, np.x, np.y, np.z, (int)av_swapped);
        uint32_t cur_epoch = game::world_epoch();
        if (game::live(g_notified_nest_herd) != target_herd || g_notified_nest_epoch != cur_epoch) {
            g_notified_nest_herd = game::live_ref(target_herd, game::kHerdNoun);
            g_notified_nest_epoch = cur_epoch;
            if (C.feed)
                C.feed(ru() ? "Ваше гнездо и стая готовы на новом месте!" : "Your rival nest and family are ready!");
        }
    } else {
        if (scale_normalized) {
            float ns = vcall<float>(av, 0x80 / 4, (uint32_t)0);
            if (std::isfinite(ns) && ns > 0.1f && ns < 20.0f)
                game::set_scale(av, ns);
        }
        if (settled)
            g_nests[me].perspective_applied = true;
    }
}

// Keep guest's own rival nest herd species profile (+0xA4) synchronized whenever the avatar's species changes
// (after apply_own_avatar() settles, F9 choice change, or guest Creature Editor evolution).
// BUG-1711 (CRE-07): Permanently restore an abandoned rival nest herd's original wild species, evolution flags,
// and scale before reassigning `nest` to a newly migrated nest (prevents Host/Guest solo save corruption).
static void restore_nest_herd(PlayerNest& nest)
{
    if (nest.assigned && (nest.species_swapped || nest.saved_evo || nest.saved_scale || nest.saved_damage || nest.saved_brain)) {
        void* herd = game::live(nest.herd);
        if (!herd && finite3(nest.nest_pos.x, nest.nest_pos.y, nest.nest_pos.z))
            herd = find_herd_near(nest.nest_pos, 10.0f);
        if (herd && should_strip_rival_herd_on_save(herd == game::avatar_herd()) && readable(herd, 0x220)) {
            uint32_t okey[3] = {
                nest.orig_species_key[0] ? nest.orig_species_key[0] : nest.orig_species_inst,
                nest.orig_species_key[1] ? nest.orig_species_key[1] : 0x2B978C46u,
                nest.orig_species_key[2] ? nest.orig_species_key[2] : 0x40626200u,
            };
            void* orig_sp = nest.orig_species_profile;
            if (!orig_sp && okey[0] != 0)
                orig_sp = game::species_by_key({okey[0], okey[1], okey[2]});
            if (orig_sp && game::herd_species(herd) != orig_sp)
                set_herd_species_profile(herd, orig_sp);
            if (nest.saved_evo) {
                field<uint8_t>(herd, 0x85) = nest.orig_should_evolve;
                field<float>(herd, 0x94) = nest.orig_evo_threshold;
            }
            if (nest.saved_scale && readable((const uint8_t*)herd + 0x150, 4))
                field<float>(herd, 0x150) = nest.orig_herd_scale;
            if (nest.saved_damage && readable((const uint8_t*)herd + 0x158, 4))
                field<float>(herd, 0x158) = nest.orig_herd_damage;
            if (nest.saved_brain) {
                field<int32_t>(herd, 0x120) = nest.orig_min_brain;
                field<int32_t>(herd, 0x124) = nest.orig_max_brain;
            }
            if (okey[0] != 0) {
                void* av = game::avatar_field();
                void** mb = field<void**>(herd, 0x40);
                void** me = field<void**>(herd, 0x44);
                int cnt = (mb && me > mb && (me - mb) <= 64 && readable(mb, (size_t)(me - mb) * sizeof(void*)))
                              ? (int)(me - mb)
                              : 0;
                for (int i = 0; i < cnt; i++) {
                    void* m = mb[i];
                    if (!m || m == av || game::is_puppet(m) || !game::listed(m, 0x18EB45Eu) ||
                        !readable(m, game::kSpeciesKeyOff + 12))
                        continue;
                    uint32_t* mk = &field<uint32_t>(m, game::kSpeciesKeyOff);
                    mk[0] = okey[0];
                    mk[1] = okey[1];
                    mk[2] = okey[2];
                    if (orig_sp)
                        field<void*>(m, game::kSpeciesOff) = orig_sp;
                }
            }
        }
    }
    nest.species_swapped = false;
    nest.orig_species_profile = nullptr;
    nest.orig_species_inst = 0;
    nest.orig_species_key[0] = nest.orig_species_key[1] = nest.orig_species_key[2] = 0;
    nest.saved_evo = false;
    nest.saved_scale = false;
    nest.saved_damage = false;
    nest.saved_brain = false;
}

// BUG-1824: select & prepare an unoccupied, reachable wild nest herd as the Guest's Creature Rivals migration
// destination so AfterEditor (0x00D412B4) keeps 0x514A219 active and JoinNestHerd / waypoint natively resolve it.
static void* prepare_guest_migration_target()
{
    if (!g_guest_migrate_fix || !is_guest() || !active() || !game::in_creature_stage())
        return nullptr;
    uint8_t me = my_id();
    if (!rivals::valid_player(me) || !g_nests[me].assigned)
        return nullptr;
    void* av = game::avatar();
    void* sp = av ? game::species_profile(av) : nullptr;
    if (!av || !sp)
        return nullptr;
    int brain = std::clamp(game::brain_level(), 0, kMaxBrainLevel);
    void* cur_h = game::live(g_nests[me].herd);
    if (!cur_h && finite3(g_nests[me].nest_pos.x, g_nests[me].nest_pos.y, g_nests[me].nest_pos.z))
        cur_h = find_herd_near(g_nests[me].nest_pos, 10.0f);
    net::Vec3 cur_pos = g_nests[me].nest_pos;
    if (cur_h)
        herd_nest_pos(cur_h, cur_pos);

    auto stamp_target = [&](void* h) {
        if (!readable(h, 0x220))
            return;
        set_herd_species_profile(h, sp);
        field<int32_t>(h, 0x120) = brain;
        field<int32_t>(h, 0x124) = kMaxBrainLevel;
        field<uint8_t>(h, 0x85) = 0;
        field<float>(h, 0x94) = 1.0e9f;
        field<uint8_t>(h, 0x190) = 0;
        if (void* ns = game::herd_nest(h); ns && readable(ns, 0x124))
            field<uint8_t>(ns, 0x120) = 0;
        field<float>(h, 0x150) = 1.0f;
        // CC-33: normalize cHerd::mDamageScale (+0x158) = 1.0f on migration destination herd (covered by readable(h, 0x220)).
        field<float>(h, 0x158) = 1.0f;
        if (a_HerdSetEnabled && !field<uint8_t>(h, 0x218))
            thiscall<void>(a_HerdSetEnabled, h, true);
    };

    if (g_guest_mig_target.assigned) {
        void* h = game::live(g_guest_mig_target.herd);
        if (!h && finite3(g_guest_mig_target.nest_pos.x, g_guest_mig_target.nest_pos.y, g_guest_mig_target.nest_pos.z))
            h = find_herd_near(g_guest_mig_target.nest_pos, 10.0f);
        uint8_t ow = h ? herd_owner(h) : 255;
        if (h && h != cur_h && (ow == 255 || ow == me) && readable(h, 0x220) && game::herd_nest(h)) {
            g_guest_mig_target.herd = game::live_ref(h, game::kHerdNoun);
            stamp_target(h);
            return h;
        }
        restore_nest_herd(g_guest_mig_target);
        g_guest_mig_target = PlayerNest{};
    }

    struct MigWrap {
        MigrationCandidate mc;
        void* herd = nullptr;
    };
    struct Scan {
        std::vector<MigWrap> list;
        net::Vec3 cur_pos;
    } scan{{}, cur_pos};

    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* s = (Scan*)u;
            if (noun != game::kHerdNoun || !game::listed(o, game::kHerdNoun) || !readable(o, 0x220))
                return true;
            net::Vec3 np{};
            if (!herd_nest_pos(o, np))
                return true;
            uint32_t serial = game::object_serial(o);
            if (!serial)
                return true;
            MigrationCandidate mc{};
            mc.id = serial;
            mc.x = np.x;
            mc.y = np.y;
            mc.z = np.z;
            mc.min_brain = field<int32_t>(o, 0x120);
            mc.max_brain = field<int32_t>(o, 0x124);
            mc.has_nest = true;
            mc.is_extinct = field<uint8_t>(o, 0x190) != 0;
            float sc = readable((const uint8_t*)o + 0x150, 4) ? field<float>(o, 0x150) : 1.0f;
            mc.is_epic = std::isfinite(sc) && sc > 3.5f;
            if (!mc.is_epic) {
                void** mb = field<void**>(o, 0x40);
                void** me_end = field<void**>(o, 0x44);
                int cnt = (mb && me_end > mb && (me_end - mb) <= 64 &&
                           readable(mb, (size_t)(me_end - mb) * sizeof(void*)))
                              ? (int)(me_end - mb)
                              : 0;
                for (int i = 0; i < cnt; i++) {
                    if (mb[i] && game::listed(mb[i], 0x18EB45Eu) && game::max_health(mb[i]) > 500.0f) {
                        mc.is_epic = true;
                        break;
                    }
                }
            }
            mc.water_between_cur = arc_crosses_water(s->cur_pos, np);
            s->list.push_back({mc, o});
            return true;
        },
        &scan);

    std::vector<MigrationCandidate> cands;
    cands.reserve(scan.list.size());
    for (const auto& w : scan.list)
        cands.push_back(w.mc);

    std::vector<uint32_t> excluded;
    std::vector<std::array<float, 3>> occupied;
    if (cur_h)
        excluded.push_back(game::object_serial(cur_h));
    for (uint8_t p = 0; p < rivals::kMaxPlayers; p++) {
        if (!g_nests[p].assigned)
            continue;
        if (void* h = game::live(g_nests[p].herd))
            excluded.push_back(game::object_serial(h));
        if (p != me && finite3(g_nests[p].nest_pos.x, g_nests[p].nest_pos.y, g_nests[p].nest_pos.z))
            occupied.push_back({g_nests[p].nest_pos.x, g_nests[p].nest_pos.y, g_nests[p].nest_pos.z});
    }
    for (const auto& [pkey, saved] : g_saved_players) {
        (void)pkey;
        if (!saved.nest.assigned)
            continue;
        if (void* h = game::live(saved.nest.herd))
            excluded.push_back(game::object_serial(h));
        if (finite3(saved.nest.nest_pos.x, saved.nest.nest_pos.y, saved.nest.nest_pos.z))
            occupied.push_back({saved.nest.nest_pos.x, saved.nest.nest_pos.y, saved.nest.nest_pos.z});
    }

    uint32_t picked_id = select_migration_nest(cands, cur_pos.x, cur_pos.y, cur_pos.z, brain, excluded, occupied);
    if (!picked_id)
        return nullptr;

    void* dest = nullptr;
    net::Vec3 dpos{};
    for (const auto& w : scan.list) {
        if (w.mc.id == picked_id) {
            dest = w.herd;
            dpos = {w.mc.x, w.mc.y, w.mc.z};
            break;
        }
    }
    if (!dest || !readable(dest, 0x220))
        return nullptr;

    PlayerNest t{};
    t.assigned = true;
    t.species_swapped = true;
    t.herd = game::live_ref(dest, game::kHerdNoun);
    t.nest_pos = dpos;
    if (void* osp = game::herd_species(dest); osp && osp != sp) {
        t.orig_species_profile = osp;
        uint32_t osk[3] = {};
        if (species_key_of_profile(osp, osk) && osk[0] != 0) {
            t.orig_species_inst = osk[0];
            t.orig_species_key[0] = osk[0];
            t.orig_species_key[1] = osk[1];
            t.orig_species_key[2] = osk[2];
        }
    }
    t.orig_should_evolve = field<uint8_t>(dest, 0x85);
    t.orig_evo_threshold = field<float>(dest, 0x94);
    t.saved_evo = true;
    {
        float hs = field<float>(dest, 0x150);
        t.orig_herd_scale = std::isfinite(hs) && hs > 0.0f ? hs : 1.0f;
        t.saved_scale = true;
        if (readable((const uint8_t*)dest + 0x158, 4)) {
            float dm = field<float>(dest, 0x158);
            t.orig_herd_damage = std::isfinite(dm) && dm > 0.0f ? dm : 1.0f;
            t.saved_damage = true;
        }
    }
    t.orig_min_brain = field<int32_t>(dest, 0x120);
    t.orig_max_brain = field<int32_t>(dest, 0x124);
    t.saved_brain = true;
    g_guest_mig_target = t;

    stamp_target(dest);
    ++g_guest_mig_picks;
    if (H && M)
        H->log(M, SK_INFO,
               "creature_rivals: prepared guest migration target herd %p at (%.1f %.1f %.1f) brain=%d dist=%.1f (BUG-1824, #%u)",
               dest, dpos.x, dpos.y, dpos.z, brain, net::dist(cur_pos, dpos), g_guest_mig_picks);
    return dest;
}

static void guest_sync_own_herd_species()
{
    if (!is_guest() || !active())
        return;
    uint8_t me = my_id();
    if (!rivals::valid_player(me) || !g_nests[me].assigned)
        return;
    void* av = game::avatar();
    if (!av)
        return;
    void* sp = game::species_profile(av);
    if (!sp)
        return;
    // If Guest completed a native nest migration (0x514A219 cleared and avatar_herd moved to a new nest),
    // adopt the migrated nest into g_nests[me] and notify Host so Host & Guest 2 update minimap/R7/family spawns.
    if (g_nests[me].perspective_applied && !guest_migration_active()) {
        void* cur_ah = game::avatar_herd();
        void* prev_h = game::live(g_nests[me].herd);
        net::Vec3 ah_pos{};
        if (cur_ah && cur_ah != prev_h && herd_nest_pos(cur_ah, ah_pos) &&
            (!g_nests[0].assigned || net::dist(ah_pos, g_nests[0].nest_pos) > 10.0f)) {
            // BUG-1711 (CRE-07): restore old nest's wild metadata and reset orig_species_profile before adopting Nest 2
            restore_nest_herd(g_nests[me]);
            if (g_guest_mig_target.assigned && game::live(g_guest_mig_target.herd) == cur_ah) {
                // BUG-1824: carry over the destination herd's saved original wild metadata for future save_start/restore.
                g_nests[me].orig_species_profile = g_guest_mig_target.orig_species_profile;
                g_nests[me].orig_species_inst = g_guest_mig_target.orig_species_inst;
                memcpy(g_nests[me].orig_species_key, g_guest_mig_target.orig_species_key, sizeof g_nests[me].orig_species_key);
                g_nests[me].saved_evo = g_guest_mig_target.saved_evo;
                g_nests[me].orig_should_evolve = g_guest_mig_target.orig_should_evolve;
                g_nests[me].orig_evo_threshold = g_guest_mig_target.orig_evo_threshold;
                g_nests[me].saved_scale = g_guest_mig_target.saved_scale;
                g_nests[me].orig_herd_scale = g_guest_mig_target.orig_herd_scale;
                g_nests[me].saved_damage = g_guest_mig_target.saved_damage;
                g_nests[me].orig_herd_damage = g_guest_mig_target.orig_herd_damage;
                g_nests[me].saved_brain = g_guest_mig_target.saved_brain;
                g_nests[me].orig_min_brain = g_guest_mig_target.orig_min_brain;
                g_nests[me].orig_max_brain = g_guest_mig_target.orig_max_brain;
                g_nests[me].species_swapped = true;
                g_guest_mig_target = PlayerNest{};
            } else if (g_guest_mig_target.assigned) {
                restore_nest_herd(g_guest_mig_target);
                g_guest_mig_target = PlayerNest{};
            }
            g_nests[me].herd = game::live_ref(cur_ah, game::kHerdNoun);
            g_nests[me].nest_pos = ah_pos;
            g_cached_herd[me] = cur_ah;
            // BUG-1652: sync Guest nest migration to Host (who updates R7/family & broadcasts kSkAssign to Guest 2).
            net::Writer mw;
            mw.f32(ah_pos.x);
            mw.f32(ah_pos.y);
            mw.f32(ah_pos.z);
            rivals::send_faction_to(0, rivals::Stage::Creature, kSkNestMigrate, mw);
            if (H && M)
                H->log(M, SK_INFO, "creature_rivals: guest migrated to new nest herd %p at (%.1f %.1f %.1f) (sent kSkNestMigrate)",
                       cur_ah, ah_pos.x, ah_pos.y, ah_pos.z);
        } else if (g_guest_mig_target.assigned) {
            // Migration goal cleared without moving (e.g. cancelled/reloaded); restore untouched target herd cleanly.
            restore_nest_herd(g_guest_mig_target);
            g_guest_mig_target = PlayerNest{};
        }
    }
    void* target_herd = game::live(g_nests[me].herd);
    if (!target_herd) {
        target_herd = find_herd_near(g_nests[me].nest_pos, 10.0f);
        if (target_herd)
            g_nests[me].herd = game::live_ref(target_herd, game::kHerdNoun);
    }
    if (target_herd && readable(target_herd, 0x220)) {
        // BUG-1675: record original wild herd metadata on Guest too so save_start can strip Rivals mutations cleanly.
        if (!g_nests[me].orig_species_profile) {
            if (void* cur_sp = game::herd_species(target_herd); cur_sp && cur_sp != sp) {
                g_nests[me].orig_species_profile = cur_sp;
                uint32_t osk[3] = {};
                if (species_key_of_profile(cur_sp, osk) && osk[0] != 0) {
                    g_nests[me].orig_species_inst = osk[0];
                    g_nests[me].orig_species_key[0] = osk[0];
                    g_nests[me].orig_species_key[1] = osk[1];
                    g_nests[me].orig_species_key[2] = osk[2];
                }
            }
        }
        if (!g_nests[me].saved_evo) {
            g_nests[me].orig_should_evolve = field<uint8_t>(target_herd, 0x85);
            g_nests[me].orig_evo_threshold = field<float>(target_herd, 0x94);
            g_nests[me].saved_evo = true;
        }
        if (field<uint8_t>(target_herd, 0x85) != 0)
            field<uint8_t>(target_herd, 0x85) = 0;
        if (field<float>(target_herd, 0x94) < 1.0e8f)
            field<float>(target_herd, 0x94) = 1.0e9f;
        if (readable((const uint8_t*)target_herd + 0x150, 4) &&
            std::fabs(field<float>(target_herd, 0x150) - 1.0f) > 1e-4f) {
            if (!g_nests[me].saved_scale) {
                float hs = field<float>(target_herd, 0x150);
                g_nests[me].orig_herd_scale = std::isfinite(hs) && hs > 0.0f ? hs : 1.0f;
                g_nests[me].saved_scale = true;
            }
            field<float>(target_herd, 0x150) = 1.0f;
            float ns = vcall<float>(av, 0x80 / 4, (uint32_t)0);
            if (std::isfinite(ns) && ns > 0.1f && ns < 20.0f)
                game::set_scale(av, ns);
        }
        if (readable((const uint8_t*)target_herd + 0x158, 4) &&
            std::fabs(field<float>(target_herd, 0x158) - 1.0f) > 1e-4f) {
            if (!g_nests[me].saved_damage) {
                float dm = field<float>(target_herd, 0x158);
                g_nests[me].orig_herd_damage = std::isfinite(dm) && dm > 0.0f ? dm : 1.0f;
                g_nests[me].saved_damage = true;
            }
            field<float>(target_herd, 0x158) = 1.0f;
        }
        if (game::herd_species(target_herd) != sp) {
            set_herd_species_profile(target_herd, sp);
            g_nests[me].species_swapped = true;
            // BUG-1687: register Guest's own species in native table so nestmates never trigger "Met another species".
            uint32_t own_sk[3] = {};
            if (species_key_of_profile(sp, own_sk) && own_sk[0] != 0)
                social::write_native_record(own_sk, kRelAllied, 0, 0, 0);
            if (H && M)
                H->log(M, SK_INFO, "creature_rivals: synced guest nest herd %p species profile to avatar %08X",
                       target_herd, game::species_instance(av));
        }
        // Also update already-live adult local members of target_herd (e.g. during editor_away_play / local play)
        // so Guest's nestmates immediately match Guest's evolved species while Host is in Editor.
        if (!game::cinematic_playing() && (a_CreatureSetSpecies || a_CreatureSetSpeciesProfile)) {
            void** mb = field<void**>(target_herd, 0x40);
            void** me_end = field<void**>(target_herd, 0x44);
            int count = (mb && me_end > mb && (me_end - mb) <= 64 &&
                         readable(mb, (size_t)(me_end - mb) * sizeof(void*)))
                            ? (int)(me_end - mb)
                            : 0;
            int updated = 0;
            for (int i = 0; i < count; i++) {
                void* m = mb[i];
                if (!m || m == av || game::is_puppet(m) || !game::listed(m, 0x18EB45Eu) || game::is_dead(m))
                    continue;
                if (game::species_profile(m) == sp)
                    continue;
                int age = readable((const uint8_t*)m + 0xB34, 4) ? *(const int*)((const uint8_t*)m + 0xB34) : 1;
                if (age != 1)
                    continue;
                if (a_CreatureSetSpecies) {
                    thiscall<bool>(a_CreatureSetSpecies, m, sp, age, true);
                    updated++;
                } else if (a_CreatureSetSpeciesProfile) {
                    thiscall<void>(a_CreatureSetSpeciesProfile, m, sp);
                    updated++;
                }
            }
            if (updated > 0 && H && M)
                H->log(M, SK_INFO,
                       "creature_rivals: updated %d live adult local nestmate(s) in herd %p to avatar species %08X",
                       updated, target_herd, game::species_instance(av));
        }
    }
}

// ---------------- Minimap Rival Nest Blips (outside the frame) ----------------
struct BlipDesc {
    uint32_t argb;
    float pos[3];
    uint32_t flags;
    void* obj;
    uint32_t z[3];
};
static_assert(sizeof(BlipDesc) == 0x24, "BlipDesc");

static uint32_t nest_blip_key(uint8_t pid) { return (uint32_t)(uintptr_t)&g_map_blip_keys[pid]; }

static void* creature_minimap_now()
{
    if (!a_CreatureMinimapPtr || !readable((void*)a_CreatureMinimapPtr, 4))
        return nullptr;
    void* m = *(void**)a_CreatureMinimapPtr;
    return m && readable(m, 0x9A8) ? m : nullptr;
}

static void minimap_task(void*)
{
    g_map_queued = false;
    if (!a_MinimapAdd || !a_MinimapMove || !a_MinimapFind || !a_MinimapRemove)
        return;
    void* m = creature_minimap_now();
    if (m != g_last_minimap) {
        g_last_minimap = m;
        memset(g_map_has, 0, sizeof g_map_has);
    }
    if (!m)
        return;
    bool show = active();
    uint8_t me = my_id();
    for (uint8_t pid = 0; pid < rivals::kMaxPlayers; pid++) {
        uint32_t key = nest_blip_key(pid);
        bool want = show && pid != me && g_nests[pid].assigned &&
                    finite3(g_nests[pid].nest_pos.x, g_nests[pid].nest_pos.y, g_nests[pid].nest_pos.z);
        const BlipDesc* cur = thiscall<const BlipDesc*>(a_MinimapFind, m, key);
        if (!want) {
            if (cur)
                thiscall<void>(a_MinimapRemove, m, key, 1, 0);
            g_map_has[pid] = false;
            continue;
        }
        rivals::Relation rel = rivals::relation(me, pid);
        uint32_t col = rel == rivals::Relation::War ? 0xFFFF3838u
                       : (rel == rivals::Relation::Ally ? 0xFF4CE86Au : 0xFFFFA838u);
        uint32_t flags = 0x20u; // nest marker
        float pos[3] = {g_nests[pid].nest_pos.x, g_nests[pid].nest_pos.y, g_nests[pid].nest_pos.z};
        if (cur && (cur->argb != col || cur->flags != flags)) {
            thiscall<void>(a_MinimapRemove, m, key, 1, 0);
            cur = nullptr;
        }
        if (cur) {
            thiscall<bool>(a_MinimapMove, m, key, (const float*)pos, false);
        } else {
            BlipDesc nd{};
            nd.argb = col;
            nd.pos[0] = pos[0];
            nd.pos[1] = pos[1];
            nd.pos[2] = pos[2];
            nd.flags = flags;
            thiscall<bool>(a_MinimapAdd, m, key, &nd, 0u, false);
        }
        g_map_has[pid] = true;
    }
    if (!show)
        g_last_minimap = nullptr;
}

// ---------------- R4: Per-Player Wild Species Relations Sync ----------------
static void host_send_rels_to(uint8_t pid)
{
    if (!is_host() || !active() || pid == 0 || !rivals::valid_player(pid))
        return;
    auto entries = g_tables.entries_for(pid);
    net::Writer w;
    write_npc_rels(w, entries);
    if (rivals::send_faction_to(pid, rivals::Stage::Creature, kSkNpcRels, w))
        g_rels_tx++;
}

static void host_sync_native_to_player0()
{
    if (!is_host() || !active())
        return;
    auto native = social::read_native_table();
    std::vector<SpeciesEntry> conv;
    conv.reserve(native.size());
    for (const auto& r : native) {
        SpeciesEntry e{};
        e.key[0] = r.key[0];
        e.key[1] = r.key[1];
        e.key[2] = r.key[2];
        e.relation = r.relation;
        e.x = r.x;
        e.impressed = r.impressed;
        e.killed = r.killed;
        e.extinct = g_tables.is_extinct(e.key[0]);
        conv.push_back(e);
        if (e.key[0] && !is_player_home_species(e.key[0]))
            g_known_wild_keys[e.key[0]] = {e.key[0], e.key[1], e.key[2]};
    }
    g_tables.sync_from_host_native(conv);
}

static void host_write_player0_entry(uint32_t inst)
{
    auto it = g_tables.by_player[0].find(inst);
    if (it == g_tables.by_player[0].end())
        return;
    const auto& e = it->second;
    social::write_native_record(e.key, e.relation, e.x, e.impressed, e.killed);
}

// BUG-1687 / CC-24: check if every herd of wild species `sp_inst` has zero remaining live members (ignoring `dying`),
// zero live non-eaten eggs (mEggs +0x54..+0x58, state != 3 && state != 4), and zero unloaded distant active herds
// (mbExtinction +0x190 == 0 && mbEnabled +0x218 == 0 && mHead +0xF4 > 0).
static bool wild_species_nests_empty(uint32_t sp_inst, void* dying)
{
    if (!sp_inst || !game::in_creature_stage())
        return false;
    struct EmptyQ {
        uint32_t sp;
        void* dying;
        bool saw_herd = false;
        bool any_alive = false;
    } eq{sp_inst, dying};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* q = (EmptyQ*)u;
            if (noun != game::kHerdNoun || !game::listed(o, game::kHerdNoun) || !readable(o, 0x220))
                return true;
            void* sp = game::herd_species(o);
            uint32_t sk[3] = {};
            if (!species_key_of_profile(sp, sk) || sk[0] != q->sp)
                return true;
            q->saw_herd = true;
            const bool extinct = (field<uint8_t>(o, 0x190) != 0);
            const bool enabled = (field<uint8_t>(o, 0x218) != 0);
            const int32_t m_head = field<int32_t>(o, 0xF4);
            int alive_members = 0;
            void** mb = field<void**>(o, 0x40);
            void** me = field<void**>(o, 0x44);
            int cnt = (mb && me > mb && (me - mb) <= 64 && readable(mb, (size_t)(me - mb) * sizeof(void*)))
                          ? (int)(me - mb)
                          : 0;
            for (int i = 0; i < cnt; i++) {
                void* m = mb[i];
                if (m && m != q->dying && game::creature_listed(m) && !game::is_dead(m)) {
                    alive_members++;
                    break;
                }
            }
            int live_eggs = 0;
            if (!extinct && alive_members == 0) {
                void** eb = field<void**>(o, 0x54);
                void** ee = field<void**>(o, 0x58);
                int ecnt = (eb && ee > eb && (ee - eb) <= 64 && readable(eb, (size_t)(ee - eb) * sizeof(void*)))
                               ? (int)(ee - eb)
                               : 0;
                for (int i = 0; i < ecnt; i++) {
                    void* egg = eb[i];
                    // cEgg mState (+0x1E8): 3 = hatched/gone, 4 = eaten. Any other live state keeps the nest alive.
                    if (egg && game::listed(egg, 0x02A034CDu) && readable(egg, 0x1EC)) {
                        int st = field<int>(egg, 0x1E8);
                        if (st != 3 && st != 4) {
                            live_eggs++;
                            break;
                        }
                    }
                }
            }
            if (herd_has_remaining_life(extinct, enabled, m_head, alive_members, live_eggs)) {
                q->any_alive = true;
                return false;
            }
            return true;
        },
        &eq);
    return eq.saw_herd && !eq.any_alive;
}

// BUG-1711 (CRE-05): mark every herd of `species_inst` extinct via o_MakeExtinct(creature) when available,
// or cHerd_SetExtinct (0x00C6AED0) on matching herds when creature == nullptr (e.g. social K_SOLO extinction).
static void mark_species_herds_extinct(uint32_t species_inst, void* creature)
{
    if (o_MakeExtinct && creature) {
        o_MakeExtinct(creature);
        return;
    }
    if (!a_HerdSetExtinct || species_inst == 0)
        return;
    struct ExtCtx {
        uint32_t inst;
        std::vector<void*> herds;
    } ctx{species_inst, {}};
    game::for_each_object(
        [](void* o, uint32_t noun, void* u) {
            auto* ctx = (ExtCtx*)u;
            if (noun != game::kHerdNoun || !game::listed(o, game::kHerdNoun) || !readable(o, 0x220))
                return true;
            if (field<uint8_t>(o, 0x190) != 0)
                return true; // already extinct
            void* sp = game::herd_species(o);
            uint32_t k[3] = {};
            if (sp && species_key_of_profile(sp, k) && k[0] == ctx->inst)
                ctx->herds.push_back(o);
            return true;
        },
        &ctx);
    for (void* h : ctx.herds)
        skg::thiscall<void>(a_HerdSetExtinct, h);
}

// GD-08 (BUG-1809): grant symmetric predator extinction Influence (+35) and Chronicle (+15) ONCE per wild species.
static void award_extinct_once(uint8_t killer, uint32_t species_inst)
{
    if (!is_host() || !active() || !rivals::valid_player(killer) || species_inst == 0)
        return;
    if (!g_tables.claim_extinct_reward(species_inst))
        return;
    rivals::grant_influence(killer, kInfPerExtinct, "species extinct");
    g_inf_earned += (uint32_t)kInfPerExtinct;
    rivals::add_chronicle_points(killer, rivals::kPtsNpcFaction, "species extinct");
    if (H && M)
        H->log(M, SK_INFO, "creature_rivals: player %u extinguished wild species %08X (+%d inf, +%d chronicle, GD-08)",
               (unsigned)killer, species_inst, (int)kInfPerExtinct, (int)rivals::kPtsNpcFaction);
}

// Hooked from social.cpp h_RelEvent on host when creature_rivals::active().
// Returns true if creature_rivals handled/swallowed the event (do NOT call o_RelEvent on host's native table).
bool handle_host_rel_event(int event, const uint32_t key[3], void* creature, uint8_t actor)
{
    if (!is_host() || !active() || !key || key[0] == 0)
        return false;
    // R7 / GD-29 / VA-P1-33: home species of ANY player can NEVER go extinct or pay wild-table events (0/1/2/5/7)
    if (is_player_home_species(key[0]) && (event == 0 || event == 1 || event == 2 || event == 5 || event == 7)) {
        if ((event == 0 || event == 5) && H && coop_core::g_home_kill_suppress_count == 0) {
            coop_core::g_home_kill_suppress_count = 1;
            coop_core::g_home_kill_suppress_until = H->time_seconds() + 0.5;
        }
        g_home_extinct_blocked++;
        return true;
    }
    // Host's own native social / combat events (actor == kNone or 0)
    if (actor == actor::kNone || actor == 0) {
        if (event == 0 || event == 5) {
            uint32_t ext_need = 3;
            if (creature && readable(creature, 0xE88)) {
                void* tun = field<void*>(creature, 0xE84);
                if (tun && readable((uint8_t*)tun + 0x400, 4))
                    ext_need = std::max(1u, field<uint32_t>(tun, 0x400));
            }
            auto ko = g_tables.record_kill(0, key, ext_need);
            // BUG-1687 / VA-P1-32: if the nest is now completely empty, finish extinction and bring killer's kill count to ext_need.
            if (!ko.became_extinct && !ko.blocked_home && wild_species_nests_empty(key[0], creature)) {
                g_tables.mark_extinct(key, 0, ext_need);
                ko.became_extinct = true;
            }
            // BUG-1711 (CRE-05) / CC-20: on extinction (including shared-kill extinction), broadcast to Guests and
            // prepare Host's native table so o_RelEvent transitions native.killed cleanly from ext_need - 1 -> ext_need
            // (satisfying EP1 cSPCreatureSpeciesMission::Update 0x00C2F01C `==` check) and fires MakeExtinct ONCE.
            if (ko.became_extinct) {
                award_extinct_once(0, key[0]);
                for (const auto& p : C.sess->players())
                    if (p.id != 0)
                        host_send_rels_to(p.id);
                if (creature) {
                    const uint32_t prep_kills = ext_need > 0u ? (ext_need - 1u) : 0u;
                    uint32_t prep_x = 0u, prep_imp = 0u;
                    if (auto it = g_tables.by_player[0].find(key[0]); it != g_tables.by_player[0].end()) {
                        prep_x = it->second.x;
                        prep_imp = it->second.impressed;
                    }
                    // Ensure native relation != 5 so ApplyEvent writes rec[0]=5 and notifies SpeciesMission/cards.
                    social::write_native_record(key, 1, prep_x, prep_imp, prep_kills);
                    return false;
                }
                host_write_player0_entry(key[0]);
                mark_species_herds_extinct(key[0], nullptr);
                return true;
            }
        }
        return false; // let host's native table apply host's own act
    }
    // Guest's act on host (actor >= 1): update ONLY that guest's table!
    if (!rivals::valid_player(actor))
        return true;
    if (event == 0 || event == 5) {
        uint32_t ext_need = 3;
        if (creature && readable(creature, 0xE88)) {
            void* tun = field<void*>(creature, 0xE84);
            if (tun && readable((uint8_t*)tun + 0x400, 4))
                ext_need = std::max(1u, field<uint32_t>(tun, 0x400));
        }
        auto ko = g_tables.record_kill(actor, key, ext_need);
        if (ko.blocked_home) {
            g_home_extinct_blocked++;
            return true;
        }
        // BUG-1687 / VA-P1-32: if the species' nest is now empty, close out extinction and bring killer's count to ext_need.
        if (!ko.became_extinct && wild_species_nests_empty(key[0], creature)) {
            g_tables.mark_extinct(key, actor, ext_need);
            ko.became_extinct = true;
        }
        host_send_rels_to(actor);
        if (ko.became_extinct) {
            award_extinct_once(actor, key[0]);
            // BUG-1875: o_RelEvent is swallowed for guest kills in Creature Rivals, so credit the species-extinction
            // combat bonus into the guest's own Creature trait progress (mirroring social_win(player, 25.0f) on ally).
            history::combat_win(actor, 25.0f);
            for (const auto& p : C.sess->players())
                if (p.id != 0)
                    host_send_rels_to(p.id);
            host_write_player0_entry(key[0]);
            mark_species_herds_extinct(key[0], creature); // BUG-1711 (CRE-05): handles creature == nullptr too
            return true;
        }
        return true; // do NOT pollute host's own table with guest's non-extinct kill
    }
    if (event == 2 || event == 7) {
        if (is_player_home_species(key[0])) {
            g_home_extinct_blocked++;
            return true;
        }
        // Guest attacked wild creature or ate wild egg: lower guest's own per-player wild relation without polluting host's table
        if (g_tables.record_attack(actor, key))
            host_send_rels_to(actor);
        return true;
    }
    if (event == 3) {
        on_guest_impress(actor, key, creature, 0.0f);
        return true;
    }
    return creature == nullptr;
}

bool on_guest_impress(uint8_t player, const uint32_t key[3], void* npc, float dna)
{
    if (!is_host() || !active() || !rivals::valid_player(player) || !key || key[0] == 0)
        return false;
    if (is_player_home_species(key[0]))
        return true; // R7: never treat a player's home family species as a wild impress target
    uint32_t ally_need = 3, friendly_need = 2;
    if (npc && readable(npc, 0xE88)) {
        void* tun = field<void*>(npc, 0xE84);
        if (tun && readable((uint8_t*)tun + 0x408, 8)) {
            uint32_t a = field<uint32_t>(tun, 0x40C);
            uint32_t f = field<uint32_t>(tun, 0x408);
            if (a >= 1 && a <= 10)
                ally_need = a;
            if (f >= 1 && f <= 10)
                friendly_need = f;
        }
    }
    auto res = g_tables.record_impress(player, key, ally_need, friendly_need);
    if (res.changed) {
        // GD-08 (BUG-1809): award impress & Ally Influence/Chronicle ONCE per (player, species).
        int32_t inf = (res.award_impress ? kInfPerImpress : 0) + (res.award_ally ? kInfPerAlly : 0);
        if (inf > 0) {
            rivals::grant_influence(player, inf, res.award_ally ? "species allied" : "species impressed");
            g_inf_earned += (uint32_t)inf;
        }
        if (res.award_ally) {
            rivals::add_chronicle_points(player, rivals::kPtsNpcFaction, "species allied");
            // BUG-1557: social.cpp skips a_RelEvent(3) in Creature Rivals so credit the species-ally social bonus here
            history::social_win(player, 25.0f);
        }
        host_send_rels_to(player);
    }
    if (dna > 0.0f)
        history::social_win(player, dna);
    return true;
}

void on_host_impress(const uint32_t key[3], bool became_allied)
{
    if (!is_host() || !active() || !key || key[0] == 0 || is_player_home_species(key[0]))
        return;
    // Refresh player 0's table from Spore's live native table immediately so the 1 Hz sync cannot leave
    // by_player[0][key].impressed stale on Host's 2nd/3rd impress and drop +10 Influence.
    if (game::in_creature_stage())
        host_sync_native_to_player0();
    // GD-08 (BUG-1809): enforce one-time Ally Influence/Chronicle and high-water impress guard on Host too.
    if (g_tables.has_ever_allied(0, key[0]))
        return;
    uint32_t cur_imp = 1;
    if (auto it = g_tables.by_player[0].find(key[0]); it != g_tables.by_player[0].end() && it->second.impressed > 0)
        cur_imp = it->second.impressed;
    else
        cur_imp = g_tables.max_impressed[0][key[0]] + 1;
    bool award_imp = g_tables.claim_impress_step(0, key[0], cur_imp);
    bool award_ally = became_allied && g_tables.claim_ally_reward(0, key[0]);
    int32_t inf = (award_imp ? kInfPerImpress : 0) + (award_ally ? kInfPerAlly : 0);
    if (inf > 0) {
        rivals::grant_influence(0, inf, award_ally ? "species allied" : "species impressed");
        g_inf_earned += (uint32_t)inf;
    }
    if (award_ally)
        rivals::add_chronicle_points(0, rivals::kPtsNpcFaction, "species allied");
}

// ---------------- War PvP & R7 Home Protection Hooks ----------------
bool allow_pvp_damage(uint8_t attacker, uint8_t victim, bool is_family)
{
    if (!active())
        return false;
    TargetKind tk = is_family ? TargetKind::PlayerFamily : TargetKind::PlayerAvatar;
    // GD-02 (BUG-1808): Creature Rivals PvP is strictly War-gated (ignore friendly_fire).
    bool ok = allow_creature_damage(true, false, attacker, victim, tk, rivals::at_war(attacker, victim));
    if (ok)
        g_pvp_allowed++;
    else
        g_pvp_blocked++;
    return ok;
}

bool block_shared_parts() { return active(); }
bool use_own_progress()
{
    if (active())
        return true;
    // VA-P1-31: keep own_progress acceptance active while Guests are in Creature Editor so MSG_PROGRESS kGain DNA
    // is queued by take_gain() instead of dropped.
    if (!g_creature_rivals_fix || !connected() || !rivals::stage_is_rivals(rivals::Stage::Creature))
        return false;
    uint32_t m = game::mode_id();
    if (m != modes::kEditor && m != modes::kEdit)
        return false;
    uint8_t me = my_id();
    return rivals::race_state().stage == rivals::Stage::Creature ||
           (rivals::valid_player(me) && g_nests[me].assigned);
}
bool bypass_nest_family_match() { return active(); }
uint8_t local_player_id() { return my_id(); }

// ---------------- Bug #2 (BUG-1583): Guest Starter Creature Tier Guard ----------------
static bool inspect_species_profile_stats(void* sp, uint32_t inst, species::CreatureStageStats& out)
{
    out = species::CreatureStageStats{};
    out.instance = inst;
    if (!sp || !readable((uint8_t*)sp + 0x56C, 4))
        return false;
    float bhp = field<float>(sp, 0x56C);
    if (std::isfinite(bhp) && bhp >= 0.0f && bhp <= 500.0f)
        out.bonus_hp = bhp;
    out.total_hp = 10.0f + out.bonus_hp;
    if (readable((uint8_t*)sp + 0x6D4, 8)) {
        void** a0 = field<void**>(sp, 0x6D4);
        void** a1 = field<void**>(sp, 0x6D8);
        int na = (a0 && a1 > a0 && (a1 - a0) <= 64) ? (int)(a1 - a0) : 0;
        if (na > 0 && readable(a0, (size_t)na * sizeof(void*))) {
            for (int i = 0; i < na; i++) {
                uint8_t* ab = (uint8_t*)a0[i];
                if (!ab || !readable(ab, 0x40))
                    continue;
                uint32_t ab_type = *(uint32_t*)(ab + 8);
                // Bite (0x1E), Charge (0x1F), Spit (0x20), Strike (0x21): map +0x3C magnitude to discrete level 1..5 (BUG-1866).
                if (ab_type == 0x1Eu || ab_type == 0x1Fu || ab_type == 0x20u || ab_type == 0x21u) {
                    float lvl = (float)species::species_ability_level_from_mag(ab_type, *(float*)(ab + 0x3C));
                    if (lvl > out.max_combat_level)
                        out.max_combat_level = lvl;
                }
            }
        }
    }
    return true;
}

static void guest_guard_starter_species(double now)
{
    if (!g_starter_guard_fix || !is_guest() || !active())
        return;
    uint32_t epoch = game::world_epoch();
    if (epoch == 0 || g_starter_checked_epoch == epoch)
        return;
    void* av = game::avatar();
    if (!av)
        return;
    // BUG-1848: Wait until own_progress has synced Guest's real brain level from Host before
    // treating the loaded world as a Brain 0 starter state.
    if (!own_progress::guest_synced())
        return;
    if (game::brain_level() > 0) {
        g_starter_checked_epoch = epoch; // Already evolved past brain level 0: never interfere
        return;
    }

    // Wait for apply_own_avatar() (3 s settle) and host puppet HP to load; never run on frame 1
    double elapsed = g_world_epoch_entered_at > 0.0 ? (now - g_world_epoch_entered_at) : 0.0;
    if (elapsed < 4.0 || creations::avatar_swap_settling(now))
        return;
    creations::Key want = creations::own_here(creations::kCreature);
    if (want.instance != 0 && game::species_key(av).instance != want.instance && elapsed < 10.0)
        return;
    void* host_pup = C.puppet_of ? C.puppet_of(0) : nullptr;
    if (!host_pup && elapsed < 10.0)
        return;

    // Never overwrite a creature the player explicitly chose in F9 / coop.creations choose,
    // a creature already recorded for this world in worlds.ini (BUG-1848),
    // nor a guest already playing the host/world species.
    creations::Option cur_opt = creations::mine(creations::kCreature);
    uint32_t cur_w = modes::current_world();
    if (creations::explicitly_chosen(creations::kCreature) || cur_opt.from_host ||
        (cur_w != 0 && creations::world_record(creations::kCreature, cur_w) != 0)) {
        g_starter_checked_epoch = epoch;
        return;
    }

    float host_hp = 10.0f;
    if (host_pup) {
        float m = game::max_health(host_pup);
        if (std::isfinite(m) && m >= 10.0f && m <= 200.0f)
            host_hp = m;
    }

    // Inspect ONLY the live avatar's already-loaded cSpeciesProfile* (never call species_by_key on EditorSaves)
    void* av_sp = game::species_profile(av);
    uint32_t av_inst = game::species_instance(av);
    species::CreatureStageStats cur_stats{};
    bool have_stats = av_sp && inspect_species_profile_stats(av_sp, av_inst, cur_stats);
    if (have_stats) {
        float live_max = game::max_health(av);
        if (std::isfinite(live_max) && live_max > cur_stats.total_hp && live_max <= 500.0f)
            cur_stats.total_hp = live_max;
    }

    g_starter_checked_epoch = epoch;
    bool core_flagged = have_stats && species::is_overpowered_or_outfitted_starter(cur_stats, host_hp);
    if (!should_replace_rivals_starter(false, cur_stats.total_hp, cur_stats.bonus_hp, cur_stats.is_known_outfit,
                                       cur_stats.has_outfitter_parts, core_flagged))
        return;

    // Auto-inherited creation exceeds starting Creature-stage tier (e.g. Civ-armored 20-26 HP outfit).
    // Fall back to the world's starting species for this session only (BUG-1848: never overwrite global choices.ini).
    creations::reset_session_choice(creations::kCreature);
    g_starter_guards++;
    if (H && M)
        H->log(M, SK_INFO,
               "creature_rivals: filtered unchosen high-tier starter creature %08X (hp=%.1f bonus=%.1f combat=%.1f, host_hp=%.1f) -> world starter (BUG-1583)",
               cur_stats.instance, cur_stats.total_hp, cur_stats.bonus_hp, cur_stats.max_combat_level, host_hp);
    // BUG-1691: personal starter replacement notice goes to local feed only (never broadcast to other players).
    if (C.feed)
        C.feed(ru() ? "Высокоуровневое существо заменено на стартовый вид этапа Существо."
                    : "High-tier outfitted creature replaced with a starting Creature-stage species.");
}

// ---------------- Host & Guest Save Hooks: Restore Original Wild Species During Save ----------------
static void save_end();
static void save_start()
{
    if (!g_save_herds.empty() || !g_save_members.empty())
        save_end();
    // BUG-1675: strip Rivals herd/species mutations on BOTH Host and Guests so solo saves stay clean.
    if (!g_creature_rivals_fix || (!is_host() && !is_guest()))
        return;

    void* av = game::avatar_field();
    auto strip_nest = [&](const PlayerNest& nest) {
        if (!nest.assigned || (!nest.species_swapped && !nest.saved_evo && !nest.saved_scale && !nest.saved_damage && !nest.saved_brain))
            return;
        void* herd = game::live(nest.herd);
        if (!herd && finite3(nest.nest_pos.x, nest.nest_pos.y, nest.nest_pos.z))
            herd = find_herd_near(nest.nest_pos, 10.0f);
        // P1-11: Preserve the active mpAvatarHerd on BOTH Host and Guest so Guest's own saved avatar herd
        // keeps Guest's species (+0xA4/+0x98) and valid brain range [0..4] instead of reverting to wild orig_sp.
        if (!herd || !should_strip_rival_herd_on_save(herd == game::avatar_herd()) || !readable(herd, 0x220))
            return;
        uint32_t okey[3] = {
            nest.orig_species_key[0] ? nest.orig_species_key[0] : nest.orig_species_inst,
            nest.orig_species_key[1] ? nest.orig_species_key[1] : 0x2B978C46u,
            nest.orig_species_key[2] ? nest.orig_species_key[2] : 0x40626200u,
        };
        void* orig_sp = nest.orig_species_profile;
        if (!orig_sp && okey[0] != 0)
            orig_sp = game::species_by_key({okey[0], okey[1], okey[2]});
        SavedRivalHerd sh{};
        sh.herd = game::live_ref(herd, game::kHerdNoun);
        bool touched = false;
        if (orig_sp) {
            void* cur_hsp = game::herd_species(herd);
            if (cur_hsp != orig_sp) {
                sh.prev_profile = cur_hsp;
                sh.restore_owner_key = true;
                sh.prev_owner_key[0] = field<uint32_t>(herd, 0x98);
                sh.prev_owner_key[1] = field<uint32_t>(herd, 0x9C);
                sh.prev_owner_key[2] = field<uint32_t>(herd, 0xA0);
                set_herd_species_profile(herd, orig_sp);
                touched = true;
            }
        }
        if (nest.saved_evo) {
            sh.restore_evo = true;
            sh.prev_should_evolve = field<uint8_t>(herd, 0x85);
            sh.prev_evo_threshold = field<float>(herd, 0x94);
            field<uint8_t>(herd, 0x85) = nest.orig_should_evolve;
            field<float>(herd, 0x94) = nest.orig_evo_threshold;
            touched = true;
        }
        if (nest.saved_scale && readable((const uint8_t*)herd + 0x150, 4)) {
            sh.restore_scale = true;
            sh.prev_herd_scale = field<float>(herd, 0x150);
            field<float>(herd, 0x150) = nest.orig_herd_scale;
            touched = true;
        }
        if (nest.saved_damage && readable((const uint8_t*)herd + 0x158, 4)) {
            sh.restore_damage = true;
            sh.prev_herd_damage = field<float>(herd, 0x158);
            field<float>(herd, 0x158) = nest.orig_herd_damage;
            touched = true;
        }
        if (nest.saved_brain) {
            sh.restore_brain = true;
            sh.prev_min_brain = field<int32_t>(herd, 0x120);
            sh.prev_max_brain = field<int32_t>(herd, 0x124);
            field<int32_t>(herd, 0x120) = nest.orig_min_brain;
            field<int32_t>(herd, 0x124) = nest.orig_max_brain;
            touched = true;
        }
        if (touched)
            g_save_herds.push_back(sh);
        if (okey[0] == 0)
            return;
        void** mb = field<void**>(herd, 0x40);
        void** me = field<void**>(herd, 0x44);
        int cnt = (mb && me > mb && (me - mb) <= 64 && readable(mb, (size_t)(me - mb) * sizeof(void*)))
                      ? (int)(me - mb)
                      : 0;
        for (int i = 0; i < cnt; i++) {
            void* m = mb[i];
            if (!m || m == av || game::is_puppet(m) || !game::listed(m, 0x18EB45Eu) ||
                !readable(m, game::kSpeciesKeyOff + 12))
                continue;
            void* cur_msp = field<void*>(m, game::kSpeciesOff);
            uint32_t* mk = &field<uint32_t>(m, game::kSpeciesKeyOff);
            if (mk[0] == okey[0] && mk[1] == okey[1] && mk[2] == okey[2] && (!orig_sp || cur_msp == orig_sp))
                continue;
            SavedRivalMember sm{};
            sm.creature = game::live_ref(m, 0x18EB45Eu);
            sm.prev_profile = cur_msp;
            sm.prev_key[0] = mk[0];
            sm.prev_key[1] = mk[1];
            sm.prev_key[2] = mk[2];
            g_save_members.push_back(sm);
            mk[0] = okey[0];
            mk[1] = okey[1];
            mk[2] = okey[2];
            if (orig_sp)
                field<void*>(m, game::kSpeciesOff) = orig_sp;
        }
    };

    if (is_guest()) {
        // P1-11 / P1-12: keep Guest's active avatar_herd mOwnerSpeciesKey (+0x98..+0xA0) consistent with +0xA4.
        if (void* ah = game::avatar_herd(); ah && readable(ah, 0x220)) {
            if (void* ah_sp = game::herd_species(ah))
                set_herd_species_profile(ah, ah_sp);
        }
    }
    for (uint8_t p = 1; p < rivals::kMaxPlayers; p++)
        strip_nest(g_nests[p]);
    for (const auto& [pkey, sp] : g_saved_players) {
        (void)pkey;
        strip_nest(sp.nest);
    }
    strip_nest(g_guest_mig_target);
    if (!g_save_herds.empty() || !g_save_members.empty()) {
        g_save_strips++;
        if (H && M)
            H->log(M, SK_INFO,
                   "creature_rivals: temporarily restored %u rival herd(s) and %u member(s) to orig wild species for save",
                   (unsigned)g_save_herds.size(), (unsigned)g_save_members.size());
    }
}

static void save_end()
{
    for (const auto& sh : g_save_herds) {
        if (void* herd = game::live(sh.herd); herd && readable(herd, 0x220)) {
            if (sh.prev_profile)
                set_herd_species_profile(herd, sh.prev_profile);
            if (sh.restore_owner_key && sh.prev_owner_key[0] != 0) {
                field<uint32_t>(herd, 0x98) = sh.prev_owner_key[0];
                field<uint32_t>(herd, 0x9C) = sh.prev_owner_key[1];
                field<uint32_t>(herd, 0xA0) = sh.prev_owner_key[2];
            }
            if (sh.restore_evo) {
                field<uint8_t>(herd, 0x85) = sh.prev_should_evolve;
                field<float>(herd, 0x94) = sh.prev_evo_threshold;
            }
            if (sh.restore_scale && readable((const uint8_t*)herd + 0x150, 4))
                field<float>(herd, 0x150) = sh.prev_herd_scale;
            if (sh.restore_damage && readable((const uint8_t*)herd + 0x158, 4))
                field<float>(herd, 0x158) = sh.prev_herd_damage;
            if (sh.restore_brain) {
                field<int32_t>(herd, 0x120) = sh.prev_min_brain;
                field<int32_t>(herd, 0x124) = sh.prev_max_brain;
            }
        }
    }
    for (const auto& sm : g_save_members) {
        if (void* m = game::live(sm.creature); m && readable(m, game::kSpeciesKeyOff + 12)) {
            uint32_t* mk = &field<uint32_t>(m, game::kSpeciesKeyOff);
            mk[0] = sm.prev_key[0];
            mk[1] = sm.prev_key[1];
            mk[2] = sm.prev_key[2];
            if (sm.prev_profile)
                field<void*>(m, game::kSpeciesOff) = sm.prev_profile;
        }
    }
    g_save_herds.clear();
    g_save_members.clear();
}

// ---------------- Bug #3 (BUG-1583): Symmetric PvP Hostility, Herd Attitude & Cursor Hooks ----------------
static void sync_rival_hostility()
{
    if (!g_pvp_symmetry_fix || !active() || !C.sess)
        return;
    uint8_t me = my_id();
    uint32_t my_sp = player_species_id(me);

    for (uint8_t p = 0; p < rivals::kMaxPlayers; p++) {
        if (p == me || !g_nests[p].assigned)
            continue;
        // GD-02 (BUG-1808): Creature Rivals pair hostility is strictly War-gated.
        int32_t want_rel = resolve_player_pair_relation(me, p, rivals::at_war(me, p), rivals::allied(me, p), false);
        bool hostile = is_hostile_rel(want_rel);
        bool allied = is_allied_rel(want_rel);

        // Update cSpeciesRelationshipManager native table for rival's species (only when distinct from our own species).
        uint32_t sp_inst = g_nests[p].species_key[0];
        if (sp_inst != 0 && sp_inst != my_sp) {
            uint32_t rk[3] = {sp_inst, g_nests[p].species_key[1] ? g_nests[p].species_key[1] : 0x2B978C46u,
                              g_nests[p].species_key[2] ? g_nests[p].species_key[2] : 0x40626200u};
            social::write_native_record(rk, want_rel, 0, 0, 0);
            if (is_guest()) {
                creations::Key lk = creations::local_species({rk[0], rk[1], rk[2]});
                if (lk.instance != 0 && lk.instance != rk[0] && lk.instance != my_sp) {
                    uint32_t lrk[3] = {lk.instance, lk.type, lk.group};
                    social::write_native_record(lrk, want_rel, 0, 0, 0);
                }
            }
        }

        // Keep rival herd's mbBestFriends (+0x191) and members' impressed flag synchronized with War / FF.
        if (void* rh = player_herd(p); rh && readable(rh, 0x220)) {
            bool cur_bf = field<uint8_t>(rh, 0x191) != 0;
            if (cur_bf != allied) {
                if (a_HerdSetBestFriends)
                    thiscall<void>(a_HerdSetBestFriends, rh, (int)allied);
                else
                    field<uint8_t>(rh, 0x191) = allied ? 1 : 0;
            }
            if (hostile) {
                void** mb = field<void**>(rh, 0x40);
                void** me_end = field<void**>(rh, 0x44);
                int cnt = (mb && me_end > mb && (me_end - mb) <= 64 &&
                           readable(mb, (size_t)(me_end - mb) * sizeof(void*)))
                              ? (int)(me_end - mb)
                              : 0;
                for (int i = 0; i < cnt; i++) {
                    void* m = mb[i];
                    if (m && game::listed(m, 0x18EB45Eu) && game::impressed(m))
                        game::set_impressed(m, false);
                }
            }
        }
    }
}

static uint8_t puppet_player_owner(void* obj)
{
    if (!obj || !C.sess || !C.puppet_of)
        return 255;
    uint8_t me = my_id();
    for (const auto& p : C.sess->players()) {
        if (p.id != me && C.puppet_of(p.id) == obj)
            return p.id;
    }
    return 255;
}

static void* SK_CDECL h_NestHerdFor(bool other)
{
    // BUG-1604 / BUG-1678: cDramaManager::Update (0x00D52776), BT_MatingCallTick (0x00D8EF27), and
    // BT_MateTick (0x00D6D8E7) call CreatureGame_NestHerdFor to locate/spawn the player's Mate.
    // Split by return address so mate callers ALWAYS receive Guest's own rival nest even while a
    // migration goal (0x514A219) is pending, while migration callers still get vanilla's destination nest.
    // BUG-2248: extend the same mate-caller routing to own-species Guests in Creature Together so
    // DramaManager_Update / MatingCallTick / MateTick use avatar_herd() when it is closer than the migration target.
    if (is_guest() && game::in_creature_stage() && game::on_main()) {
        const uintptr_t ret = (uintptr_t)__builtin_return_address(0);
        const bool is_mate_caller = (a_DramaUpdate && ret >= a_DramaUpdate && ret < a_DramaUpdate + 0x700) ||
                                    (a_MatingCallTick && ret >= a_MatingCallTick && ret < a_MatingCallTick + 0x500) ||
                                    (a_MateTick && ret >= a_MateTick - 0x180 && ret < a_MateTick + 0x700);
        if (g_guest_mate_fix && active()) {
            if (!is_mate_caller && guest_migration_active()) {
                uint8_t me = my_id();
                void* own_h = (rivals::valid_player(me) && g_nests[me].assigned) ? game::live(g_nests[me].herd) : nullptr;
                void* mig = o_NestHerdFor(other);
                uint8_t mig_ow = mig ? herd_owner(mig) : 255;
                bool need_pick = !mig || mig == own_h || (mig_ow != 255 && mig_ow != me);
                if (need_pick) {
                    if (void* picked = prepare_guest_migration_target())
                        return picked;
                }
                if (mig)
                    return mig;
            }
            uint8_t me = my_id();
            if (rivals::valid_player(me) && g_nests[me].assigned) {
                void* h = game::live(g_nests[me].herd);
                if (!h && finite3(g_nests[me].nest_pos.x, g_nests[me].nest_pos.y, g_nests[me].nest_pos.z)) {
                    h = find_herd_near(g_nests[me].nest_pos, 10.0f);
                    if (h)
                        g_nests[me].herd = game::live_ref(h, game::kHerdNoun);
                }
                if (h && game::herd_nest(h)) {
                    g_nest_herd_overrides++;
                    return h;
                }
            }
        } else if (g_together_own_mate_nest_fix && !active() && is_mate_caller &&
                   creations::plays_own(creations::kCreature)) {
            void* av = game::avatar();
            void* av_h = game::avatar_herd();
            void* av_nest = (av_h && readable(av_h, 0x168)) ? game::herd_nest(av_h) : nullptr;
            net::Vec3 av_nest_pos{};
            const bool av_has_nest = av_nest && game::object_position(av_nest, av_nest_pos);
            if (av_has_nest) {
                void* native_h = o_NestHerdFor(other);
                if (native_h == av_h)
                    return native_h;
                void* native_nest = (native_h && readable(native_h, 0x168)) ? game::herd_nest(native_h) : nullptr;
                net::Vec3 native_nest_pos{};
                const bool native_has_nest = native_nest && game::object_position(native_nest, native_nest_pos);
                const net::Vec3 av_pos = av ? game::position(av) : av_nest_pos;
                const float d_av = dist3(av_pos.x, av_pos.y, av_pos.z, av_nest_pos.x, av_nest_pos.y, av_nest_pos.z);
                const float d_nat = native_has_nest
                                        ? dist3(av_pos.x, av_pos.y, av_pos.z, native_nest_pos.x, native_nest_pos.y,
                                                native_nest_pos.z)
                                        : 1e30f;
                if (select_mate_nest_route(false, g_guest_mate_fix, g_together_own_mate_nest_fix, true, true, true,
                                           av_has_nest, native_has_nest, d_av, d_nat) ==
                    MateNestRoute::TogetherAvatarHerd) {
                    g_nest_herd_overrides++;
                    return av_h;
                }
                return native_h;
            }
        }
    }
    return o_NestHerdFor(other);
}

static int SK_CDECL h_CursorKind(void* obj)
{
    int native = o_CursorKind(obj);
    if (native == 9) // Preserve Mate (Heart) cursor unconditionally (BUG-1604)
        return native;
    if (!g_pvp_symmetry_fix || !connected() || !game::in_creature_stage() || !game::on_main() || !obj)
        return native;
    // VA-P1-13: unwrap cSpatialObject -> cGameData via QueryInterface/Cast(0x17F243B) with obj fallback.
    void* gd = game::cast(obj, 0x17F243Bu);
    if (!gd)
        gd = obj;
    const bool crivals = active();
    const uint8_t me = my_id();
    // VA-P1-33: block Eat Egg cursor (0x15) on own / Neutral / Allied rival home-nest eggs and Together family eggs.
    if (native == 0x15 && game::listed(gd, 0x02A034CDu) && readable(gd, 0x1F8)) {
        void* herd = field<void*>(gd, 0x1F4);
        if (crivals) {
            uint8_t egg_owner = herd ? herd_owner(herd) : 255u;
            if (egg_owner != 255u && (egg_owner == me || !allow_pvp_damage(me, egg_owner, true))) {
                g_cursor_overrides++;
                return 0x1C;
            }
        } else if (is_guest() && herd && readable(herd, 0x88) && field<uint8_t>(herd, 0x84) != 0) {
            g_cursor_overrides++;
            return 0x1C;
        }
        return native;
    }
    if (!game::listed(gd, 0x18EB45Eu) || game::is_dead(gd) || gd == game::avatar())
        return native;

    uint8_t target_owner = 255;
    TargetKind kind = TargetKind::WildNpc;

    uint8_t pup_owner = puppet_player_owner(gd);
    if (pup_owner != 255) {
        target_owner = pup_owner;
        kind = TargetKind::PlayerAvatar;
    } else if (crivals) {
        // BUG-1652: check recruited pack owner before home family herd so War enemy pack members show hostile cursors.
        uint8_t po = npc::pack_owner_of_creature(gd);
        uint8_t fam = (po < rivals::kMaxPlayers) ? po : creature_family_owner(gd);
        if (fam != 255) {
            target_owner = fam;
            kind = TargetKind::PlayerFamily;
        }
    }
    if (target_owner == 255)
        return native;

    bool combat_stance = a_AbilityMode && cdecl_call<int>(a_AbilityMode) == 1;
    // GD-02 (BUG-1808): ignore friendly_fire in Creature Rivals (strictly War-gated).
    bool ff = crivals ? false : settings::on(settings::kFriendlyFire);
    bool at_war = crivals && rivals::at_war(me, target_owner);
    void* av = game::avatar();
    bool is_target = av && readable(av, 0xE80) && field<void*>(av, 0xE7C) == (void*)((uint8_t*)gd + game::kCombatOff);
    // CC-22: detect whether local avatar currently holds a throwable object (rock/ornament/fruit at av+0xE40..0xE44)
    // so native 0x0A (Packmate Interact) on a War rival's packmate converts to 0x0D (Throw At Target).
    // EP1 0x00D2EDEA / 0x00C20F08: cSpatialObject::Cast is at vt+0xB8 (NOT vt+0x0C), and kRockNoun is 0x02A8FB3F.
    bool holding_throwable = false;
    if (native == 0x0A && av && readable(av, 0xE48)) {
        uint8_t* v0 = field<uint8_t*>(av, 0xE40);
        uint8_t* v1 = field<uint8_t*>(av, 0xE44);
        if (v0 && v1 > v0 && ((uintptr_t)(v1 - v0) % 0x24u) == 0u) {
            for (uint8_t* s = v0; s < v1 && (s - v0) < 0x24 * 8 && readable(s, 0x24); s += 0x24) {
                void* held_sp = *(void**)(s + 0x20);
                if (!held_sp || !readable(held_sp, 4))
                    continue;
                void* vt = *(void**)held_sp;
                if (!vt || !readable(vt, 0xBC))
                    continue;
                void* held_gd = skg::vcall<void*>(held_sp, 0xB8 / 4, 0x17F243Bu);
                if (held_gd) {
                    uint32_t hn = game::noun_id(held_gd);
                    if (hn == 0x02A8FB3Fu || hn == 0x03A2511Eu || hn == 0x02C9CC91u) {
                        holding_throwable = true;
                        break;
                    }
                }
            }
        }
    }
    int ov = evaluate_pvp_cursor_override(crivals, ff, me, target_owner, kind, at_war, combat_stance, native, is_target,
                                          holding_throwable);
    if (ov >= 0 && ov != native) {
        g_cursor_overrides++;
        return ov;
    }
    return native;
}

static int SK_THISCALL h_SocialMode(void* c)
{
    if (g_pvp_symmetry_fix && active() && game::in_creature_stage() && game::on_main() && c && c != game::avatar()) {
        uint8_t me = my_id();
        uint8_t owner = creature_player_owner(c);
        if (owner == me) {
            // EARLY-08 (fix BUG-1606 regression): SporeApp 0x00C0E917 returns 4 (pack recruit mode)
            // for own-family creatures when alive, not already in pack, and pack has room; otherwise 0.
            bool alive = !game::is_dead(c);
            bool in_pack = readable(c, game::kFlagsOff + 4) && game::pack_member(c);
            return own_family_social_mode(alive, in_pack, npc::local_posse_count(), npc::local_posse_max());
        }
        if (owner != 255 && owner != me) {
            if (rivals::at_war(me, owner))
                return 0; // No social game with a War rival or War rival's family (GD-02)
        }
    }
    return o_SocialMode(c);
}

// P0-09: Verified EP1 cSPCreatureBase::IsAlliedWith at VA 0x00C0EA30 (SporeBin 0x00C0E8D0 + 0x160;
// __thiscall uint8_t(void* self, void* other, int relation_kind), ret 0x8 at 0x00C0EAA4/0x00C0EAC7).
// Prologue: 56 8B 74 24 08 57 8B F9 8B 87 20 0B 00 00.
static uintptr_t resolve_is_allied_with()
{
    if (!H)
        return 0;
    const uintptr_t a = H->rebase(0x00C0EA30u);
    static constexpr uint8_t kPrologue[14] = {0x56, 0x8B, 0x74, 0x24, 0x08, 0x57, 0x8B,
                                              0xF9, 0x8B, 0x87, 0x20, 0x0B, 0x00, 0x00};
    if (!a || !readable((const void*)a, sizeof kPrologue) ||
        memcmp((const void*)a, kPrologue, sizeof kPrologue) != 0)
        return 0;
    return a;
}

// P0-10: Verified EP1 StandardMessage::Ctor (0x00421C40, __thiscall void*(void*, uint32_t), ret 4)
// and Dtor (0x00421CB0, __thiscall void(void*), ret) used by Timeline Advance button at 0x00D2C7E3..0x00D2C811.
static uintptr_t resolve_std_msg_ctor()
{
    if (!H)
        return 0;
    const uintptr_t a = H->rebase(0x00421C40u);
    static constexpr uint8_t kPrologue[9] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x89, 0x4D, 0xF4};
    if (!a || !readable((const void*)a, sizeof kPrologue) ||
        memcmp((const void*)a, kPrologue, sizeof kPrologue) != 0)
        return 0;
    return a;
}

static uintptr_t resolve_std_msg_dtor()
{
    if (!H)
        return 0;
    const uintptr_t a = H->rebase(0x00421CB0u);
    static constexpr uint8_t kPrologue[9] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x89, 0x4D, 0xF8};
    if (!a || !readable((const void*)a, sizeof kPrologue) ||
        memcmp((const void*)a, kPrologue, sizeof kPrologue) != 0)
        return 0;
    return a;
}

// P1-12: Verified EP1 cNest::IsFriendlyNest at VA 0x00C6ABF0 (SporeBin 0x00C6AA50 + 0x1A0;
// __thiscall uint8_t(void* nest), plain ret at 0x00C6AC45/0x00C6AC4A).
// Prologue: 56 8B F1 57 8B BE 28 01 00 00 E8 91 64 79 FF.
static uintptr_t resolve_is_friendly_nest()
{
    if (!H)
        return 0;
    const uintptr_t a = H->rebase(0x00C6ABF0u);
    static constexpr uint8_t kPrologue[15] = {0x56, 0x8B, 0xF1, 0x57, 0x8B, 0xBE, 0x28, 0x01,
                                              0x00, 0x00, 0xE8, 0x91, 0x64, 0x79, 0xFF};
    if (!a || !readable((const void*)a, sizeof kPrologue) ||
        memcmp((const void*)a, kPrologue, sizeof kPrologue) != 0)
        return 0;
    return a;
}

// VA-P1-26: Verified EP1 cCreatureAnimal::UpdateAwareness at VA 0x00C084B0 (__thiscall void(void* loco), ret).
// Prologue: 55 8B EC 83 E4 F8 81 EC E0 04 00 00 53 55 56 57.
static uintptr_t resolve_update_awareness()
{
    if (!H)
        return 0;
    const uintptr_t a = H->rebase(0x00C084B0u);
    static constexpr uint8_t kPrologue[16] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x81, 0xEC,
                                              0xE0, 0x04, 0x00, 0x00, 0x53, 0x55, 0x56, 0x57};
    if (!a || !readable((const void*)a, sizeof kPrologue) ||
        memcmp((const void*)a, kPrologue, sizeof kPrologue) != 0)
        return 0;
    return a;
}

static void awareness_undo_ptr(void* p, uintptr_t v)
{
    if (p)
        *(void**)p = (void*)v;
}

static void SK_THISCALL h_UpdateAwareness(void* loco)
{
    void* prev = g_awareness_creature;
    const bool use_ledger = game::lend_ledger_on();
    size_t mark = 0;
    if (use_ledger)
        mark = game::swap_open(awareness_undo_ptr, &g_awareness_creature, (uintptr_t)prev,
                               "creature_rivals.awareness");
    g_awareness_creature = loco ? (uint8_t*)loco - 0xC0 : nullptr;
    o_UpdateAwareness(loco);
    g_awareness_creature = prev;
    if (use_ledger)
        game::swap_close(mark, 1);
}

static uint8_t SK_THISCALL h_IsFriendlyNest(void* nest)
{
    if (g_pvp_symmetry_fix && active() && game::in_creature_stage() && game::on_main() && nest &&
        readable(nest, 0x12C)) {
        void* herd = field<void*>(nest, 0x128);
        if (herd && readable(herd, 0x220)) {
            const uint8_t owner = herd_owner(herd);
            if (owner < rivals::kMaxPlayers) {
                uint8_t viewer = my_id();
                if (g_awareness_creature && game::creature_listed(g_awareness_creature)) {
                    const uint8_t ao = creature_player_owner(g_awareness_creature);
                    if (ao < rivals::kMaxPlayers)
                        viewer = ao;
                }
                const bool allied =
                    rivals::valid_player(viewer) && rivals::valid_player(owner) && rivals::allied(viewer, owner);
                const bool war =
                    rivals::valid_player(viewer) && rivals::valid_player(owner) && rivals::at_war(viewer, owner);
                g_friendly_nest_overrides++;
                return is_friendly_player_nest(viewer, owner, allied, war) ? 1u : 0u;
            }
        }
    }
    return o_IsFriendlyNest(nest);
}

static uint8_t SK_THISCALL h_IsAlliedWith(void* self, void* other, int relation_kind)
{
    if (g_pvp_symmetry_fix && active() && game::in_creature_stage() && game::on_main() && self && other &&
        self != other) {
        const uint8_t pa = creature_player_owner(self);
        const uint8_t pb = creature_player_owner(other);
        if (pa != 255 && pb != 255 && pa != pb) {
            const bool war = rivals::valid_player(pa) && rivals::valid_player(pb) && rivals::at_war(pa, pb);
            if (should_force_not_allied(true, pa, pb, war)) {
                g_is_allied_overrides++;
                return 0;
            }
        }
    }
    return o_IsAlliedWith(self, other, relation_kind);
}

// ---------------- Game Hooks: GetRelationship (R4, chained from tribe.cpp) & SpeciesRel_MakeExtinct (R7) ----------------
bool override_relationship(void* a, void* b, int& rel_out)
{
    if (g_in_rel_hook || !active() || !game::on_main())
        return false;
    callguard::Hold hold(g_in_rel_hook);

    // Only substitute game::avatar() when exactly one creature is null and the non-null side is not our own avatar;
    // never substitute for (nullptr, nullptr) species-only lookups (e.g. egg-steal cursor / friendly-nest check).
    void* av = g_pvp_symmetry_fix ? game::avatar() : nullptr;
    void* ea = a;
    void* eb = b;
    if (av && (a == nullptr) != (b == nullptr)) {
        if (!ea && eb != av) {
            ea = av;
        } else if (!eb && ea != av) {
            eb = av;
        }
    }
    if (ea && eb && readable(ea, game::kHerdOff + 4) && readable(eb, game::kHerdOff + 4)) {
        uint8_t pa = creature_player_owner(ea);
        uint8_t pb = creature_player_owner(eb);
        if (pa != 255 && pb != 255) {
            if (pa == pb) {
                rel_out = 6; // Own family / own species is always allied (BUG-1606)
                return true;
            }
            // GD-02 (BUG-1808): Creature Rivals player/family relation is strictly War-gated (ignore friendly_fire).
            rel_out = resolve_player_pair_relation(pa, pb, rivals::at_war(pa, pb), rivals::allied(pa, pb), false);
            // VA-P2-11: during cDramaManager::Update, do not report Neutral (3) for another player's family so
            // Host's DramaManager never pulls Neutral Guest family members into mgr+0x4C.
            if (drama::in_update() && rel_out == kRelNeutral)
                rel_out = kRelHostile;
            return true;
        }
        // Host AI: wild NPC evaluating relation against a guest's puppet uses that guest's own species table!
        if (is_host() && (pa != 255) != (pb != 255)) {
            uint8_t guest_pid = pa != 255 ? pa : pb;
            void* wild_c = pa != 255 ? eb : ea;
            if (guest_pid >= 1 && rivals::valid_player(guest_pid)) {
                uint32_t sp_inst = game::species_instance(wild_c);
                int32_t rel = g_tables.get_relation(guest_pid, sp_inst);
                if (rel != kRelNone) {
                    rel_out = rel;
                    return true;
                }
                // BUG-1678: when Guest has not interacted with this wild species yet (kRelNone), NEVER fall through
                // to Host's native cSpeciesRelationshipManager table (Host angering/allying species X must not leak).
                // Return the wild creature's neutral/archetype baseline attitude (+0xE84 tuning -> +0x390, else Neutral 3).
                int base_rel = kRelNeutral;
                if (readable(wild_c, 0xE88)) {
                    void* tun = field<void*>(wild_c, 0xE84);
                    if (tun && readable((const uint8_t*)tun + 0x390, 4)) {
                        int tr = field<int>(tun, 0x390);
                        if (tr >= 1 && tr <= 6)
                            base_rel = tr;
                    }
                }
                rel_out = base_rel;
                return true;
            }
        }
    }
    return false;
}

static void SK_CDECL h_MakeExtinct(void* creature)
{
    uint32_t key[3] = {0, 0, 0};
    bool have_key = false;
    if (active() && creature && readable(creature, game::kSpeciesKeyOff + 12)) {
        key[0] = field<uint32_t>(creature, game::kSpeciesKeyOff);
        key[1] = field<uint32_t>(creature, game::kSpeciesKeyOff + 4);
        key[2] = field<uint32_t>(creature, game::kSpeciesKeyOff + 8);
        have_key = (key[0] != 0);
        if (have_key && block_extinction(true, is_player_home_species(key[0]))) {
            g_home_extinct_blocked++;
            if (H && M)
                H->log(M, SK_INFO, "creature_rivals: blocked extinction of player home species %08X (R7)", key[0]);
            return;
        }
    }
    o_MakeExtinct(creature);
    if (is_host() && active() && have_key && !is_player_home_species(key[0]) && !g_tables.is_extinct(key[0])) {
        uint8_t killer = (actor::current() != actor::kNone && rivals::valid_player(actor::current())) ? actor::current() : 0;
        g_tables.mark_extinct(key);
        award_extinct_once(killer, key[0]);
        for (const auto& p : C.sess->players())
            if (p.id != 0)
                host_send_rels_to(p.id);
    }
}

// ---------------- Rivals Callbacks (Influence, Draft, Stage End, F9 UI) ----------------
static bool on_npc_influence(rivals::Stage stage, rivals::InfluenceAction action, uint8_t actor, uint32_t npc_id,
                             uint8_t rival_id)
{
    if (stage != rivals::Stage::Creature || !is_host() || !active() || npc_id == 0)
        return false;
    // Authoritatively validate npc_id against ALL live wild species on the planet (not truncated to the 12-row UI list).
    if (game::in_creature_stage()) {
        refresh_known_wild_species();
        host_sync_native_to_player0();
    }
    if (is_player_home_species(npc_id) || g_tables.is_extinct(npc_id))
        return false;
    uint32_t key[3] = {};
    if (!lookup_wild_key(npc_id, key, /*allow_fallback=*/false))
        return false;

    if (action == rivals::InfluenceAction::Protect) {
        if (!rivals::valid_player(actor))
            return false;
        if (!is_allied_rel(g_tables.get_relation(actor, npc_id)))
            return false;
        g_inf_actions++;
        return true;
    }
    if (action == rivals::InfluenceAction::TurnAgainst) {
        if (!rivals::valid_player(rival_id) || rival_id == actor)
            return false;
        if (!g_tables.apply_turn_against(rival_id, key))
            return false;
        g_inf_actions++;
        if (rival_id == 0) {
            if (game::in_creature_stage())
                host_write_player0_entry(key[0]);
            else
                g_pending_p0_writes.insert(key[0]); // BUG-1711 (CRE-06): flush on Editor exit before native sync
        } else
            host_send_rels_to(rival_id);
        return true;
    }
    if (action == rivals::InfluenceAction::SmoothOver) {
        if (!rivals::valid_player(actor))
            return false;
        // GD-41: authoritatively require the target species to be hostile to actor (reject neutral/friendly/allied
        // even for wild species outside the 12-row UI cap in on_npc_ui_list).
        if (!is_hostile_rel(g_tables.get_relation(actor, npc_id)))
            return false;
        if (!g_tables.apply_smooth_over(actor, key))
            return false;
        g_inf_actions++;
        if (actor == 0) {
            if (game::in_creature_stage())
                host_write_player0_entry(key[0]);
            else
                g_pending_p0_writes.insert(key[0]); // BUG-1711 (CRE-06)
        } else
            host_send_rels_to(actor);
        return true;
    }
    return false;
}

static bool on_buy_influence(uint8_t actor, int32_t price, int32_t /*gain*/)
{
    if (!is_host() || !active() || price <= 0)
        return false;
    if (actor == 0) {
        if (!game::in_creature_stage())
            return false; // BUG-1651: Host cannot spend editor DNA budget on Influence
        if (game::dna() + 0.01f < (float)price)
            return false;
        game::dna_add_raw(-(float)price);
        g_inf_buys++;
        return true;
    }
    if (!rivals::valid_player(actor) || !g_guest_prog[actor].known)
        return false;
    // BUG-2015: block Guest Buy Influence when Guest is not actively in Creature stage (e.g. in Creature Editor / menu).
    if (coop_core::peer_mode(actor) != modes::kCreature)
        return false;
    double now = H ? H->time_seconds() : 0.0;
    float avail = g_dna_charges[actor].effective_dna(g_guest_prog[actor].dna, now);
    if (avail + 0.01f < (float)price)
        return false;
    uint32_t seq = g_dna_charges[actor].record_charge((float)price, now);
    net::Writer w;
    write_charge_dna(w, (float)price, seq);
    rivals::send_faction_to(actor, rivals::Stage::Creature, kSkChargeDna, w);
    g_inf_buys++;
    return true;
}

// GD-53 (BUG-1809): resolve real Creature part role/tier/cost metadata from game DBPF packages for Draft labels.
static std::map<PartKey, PartLabelMeta> resolve_draft_part_meta(const std::vector<PartKey>& keys)
{
    std::map<PartKey, PartLabelMeta> out;
    std::vector<uint8_t> raw;
    for (const auto& k : keys) {
        if ((k.first == 0 && k.second == 0) || out.count(k))
            continue;
        uint32_t inst = k.first;
        uint32_t grp = k.second;
        if (inst == 0x40626000u && grp != 0x40626000u)
            std::swap(inst, grp);
        if (grp == 0)
            grp = 0x40626000u;
        raw.clear();
        partprops::Part pp;
        if (creations::part_prop_bytes(inst, grp, raw) && partprops::parse(raw.data(), raw.size(), inst, pp)) {
            PartLabelMeta m{};
            m.roles = std::move(pp.roles);
            m.cost = (pp.cost != partprops::kNone && pp.cost > 0) ? pp.cost : -1;
            for (const auto& [aid, lv] : pp.abil) {
                (void)aid;
                if (lv > m.max_ability && lv <= 5)
                    m.max_ability = lv;
            }
            out.emplace(k, std::move(m));
        }
    }
    return out;
}

static void on_stage_race_end(uint8_t winner)
{
    if (!is_host() || !active() || !rivals::valid_player(winner))
        return;
    g_race_end_handled = true;
    std::vector<PartKey> winner_parts;
    std::vector<std::set<PartKey>> picker_owned;
    if (winner == 0) {
        int u = 0, a = 0;
        uint32_t h = 0;
        parts::census(u, h, a, nullptr, &winner_parts);
        for (const auto& pl : C.sess->players()) {
            if (pl.id == 0 || !rivals::valid_player(pl.id))
                continue;
            picker_owned.emplace_back(g_guest_prog[pl.id].parts.begin(), g_guest_prog[pl.id].parts.end());
        }
    } else {
        winner_parts = g_guest_prog[winner].parts;
        std::vector<PartKey> host_parts;
        int u = 0, a = 0;
        uint32_t h = 0;
        if (parts::census(u, h, a, nullptr, &host_parts))
            picker_owned.emplace_back(host_parts.begin(), host_parts.end());
        for (const auto& pl : C.sess->players()) {
            if (pl.id == 0 || pl.id == winner || !rivals::valid_player(pl.id))
                continue;
            picker_owned.emplace_back(g_guest_prog[pl.id].parts.begin(), g_guest_prog[pl.id].parts.end());
        }
    }
    // GD-53 (BUG-1809): exclude parts already owned by ALL pickers; prioritize parts owned by NO picker first.
    std::set<PartKey> any_picker_owned;
    std::set<PartKey> all_pickers_owned;
    bool first_picker = true;
    for (const auto& s : picker_owned) {
        any_picker_owned.insert(s.begin(), s.end());
        if (first_picker) {
            all_pickers_owned = s;
            first_picker = false;
        } else {
            for (auto it = all_pickers_owned.begin(); it != all_pickers_owned.end();)
                it = s.count(*it) ? std::next(it) : all_pickers_owned.erase(it);
        }
    }
    auto meta = resolve_draft_part_meta(winner_parts);
    std::vector<rivals::Draft::Item> items;
    build_creature_draft_items(winner_parts, any_picker_owned, items, g_draft_keys, &meta, ru(), &all_pickers_owned);
    if (items.empty()) {
        // GD-53: skip Draft gracefully instead of offering an empty {0,0} "Creature Part Bonus" placeholder.
        g_draft_keys.clear();
        if (H && M)
            H->log(M, SK_INFO, "creature_rivals: winner %u has no unowned parts for draft; skipping draft (GD-53)",
                   (unsigned)winner);
        return;
    }
    if (rivals::start_draft(winner, items)) {
        if (H && M)
            H->log(M, SK_INFO, "creature_rivals: started Creature part draft for winner %u (%zu items)",
                   (unsigned)winner, items.size());
    }
}

// CC-28: Drain queued drafted part unlocks outside Present() once in Creature stage with a live avatar and
// collected_parts() available; any key where parts::unlock_key returns false remains queued for retry.
static void drain_pending_draft_parts_task(void* u)
{
    g_draft_parts_queued = false;
    const uint32_t gen = (uint32_t)(uintptr_t)u;
    if (gen != g_draft_parts_gen || !active() || !game::in_creature_stage() || !game::avatar() ||
        g_pending_draft_parts.empty())
        return;
    std::vector<PartKey> keep;
    for (const auto& pk : g_pending_draft_parts) {
        if (parts::unlock_key(pk)) {
            g_draft_unlocked++;
            if (is_guest() && C.feed)
                C.feed(ru() ? "Скопированная часть драфта разблокирована!" : "Copied draft creature part unlocked!");
        } else {
            keep.push_back(pk);
        }
    }
    g_pending_draft_parts = std::move(keep);
}

static void schedule_draft_parts_drain()
{
    if (!H || g_draft_parts_queued || g_pending_draft_parts.empty() || !game::in_creature_stage() || !game::avatar())
        return;
    g_draft_parts_queued = true;
    H->run_outside_frame(drain_pending_draft_parts_task, (void*)(uintptr_t)g_draft_parts_gen);
}

static void queue_draft_part_unlock(PartKey pk)
{
    if (pk.first == 0 && pk.second == 0)
        return;
    if (std::find(g_pending_draft_parts.begin(), g_pending_draft_parts.end(), pk) == g_pending_draft_parts.end() &&
        g_pending_draft_parts.size() < 64) {
        g_pending_draft_parts.push_back(pk);
    }
    schedule_draft_parts_drain();
}

// CC-28: Read-only pre-check invoked BEFORE g_state.draft.pick mutates picks or pays winner DNA (GD-53).
static std::string can_draft_pick(uint8_t actor, uint32_t item_id, uint8_t /*kind*/, const std::string& /*label*/)
{
    if (!is_host() || !active())
        return "draft unavailable";
    if (item_id == 0 || item_id > g_draft_keys.size())
        return "invalid draft item";
    PartKey pk = g_draft_keys[item_id - 1];
    if (pk.first == 0 && pk.second == 0)
        return "invalid draft item";
    if (actor == 0) {
        if (std::find(g_pending_draft_parts.begin(), g_pending_draft_parts.end(), pk) != g_pending_draft_parts.end())
            return "already own this part";
        int u = 0, ul = 0;
        uint32_t h = 0;
        std::vector<PartKey> owned;
        if (parts::census(u, h, ul, nullptr, &owned) &&
            std::find(owned.begin(), owned.end(), pk) != owned.end())
            return "already own this part";
    } else if (rivals::valid_player(actor)) {
        const auto& gp = g_guest_prog[actor].parts;
        if (std::find(gp.begin(), gp.end(), pk) != gp.end())
            return "already own this part";
    }
    return "";
}

static void on_draft_pick(uint8_t actor, uint32_t item_id, uint8_t /*kind*/, const std::string& /*label*/)
{
    if (!is_host() || !active() || item_id == 0 || item_id > g_draft_keys.size())
        return;
    PartKey pk = g_draft_keys[item_id - 1];
    if (pk.first == 0 && pk.second == 0)
        return;
    if (actor == 0) {
        // CC-28: queue unlock outside Present() and retry across Editor / loading screens until collected_parts() exists.
        queue_draft_part_unlock(pk);
    } else if (rivals::valid_player(actor)) {
        // GD-53: skip redundant unlock if picker already owns this part; record unlocked part to prevent duplicates.
        auto& gp = g_guest_prog[actor].parts;
        if (std::find(gp.begin(), gp.end(), pk) != gp.end()) {
            if (H && M)
                H->log(M, SK_INFO, "creature_rivals: player %u already owns drafted part %08X:%08X (GD-53)",
                       (unsigned)actor, pk.first, pk.second);
            return;
        }
        gp.push_back(pk);
        DraftApplyMsg dm{kDraftOpUnlockPart, pk.first, pk.second, 0};
        net::Writer w;
        write_draft_apply(w, dm);
        rivals::send_faction_to(actor, rivals::Stage::Creature, kSkDraftApply, w);
    }
}

static std::vector<rivals::UiRow> on_extra_ui_rows()
{
    std::vector<rivals::UiRow> rows;
    if (!active())
        return rows;
    uint32_t kGold = 0xFFF2D479u, kCyan = 0xFF7BE8F2u;
    uint8_t me = my_id();
    net::Vec3 my_pos{};
    bool have_my_pos = false;
    if (void* av = game::avatar()) {
        my_pos = game::position(av);
        have_my_pos = finite3(my_pos.x, my_pos.y, my_pos.z);
    } else if (g_nests[me].assigned) {
        my_pos = g_nests[me].nest_pos;
        have_my_pos = finite3(my_pos.x, my_pos.y, my_pos.z);
    }
    const auto& race = rivals::race_state();
    rows.push_back({ru() ? "Соперники: Существо (гнёзда и виды)" : "Creature Rivals (nests & wild species)", "",
                    nullptr, kGold});
    for (uint8_t p = 0; p < rivals::kMaxPlayers; p++) {
        if (!g_nests[p].assigned)
            continue;
        std::string nm = C.sess ? C.sess->name_of(p) : ("P" + std::to_string(p));
        std::string sp_name = lookup_species_name(g_nests[p].species_key[0]);
        // BUG-1692: hide exact distance to non-allied rival nests for fog-of-war privacy.
        bool show_dist = (p == me || rivals::allied(me, p));
        float dist_m = (show_dist && have_my_pos) ? net::dist(my_pos, g_nests[p].nest_pos) : -1.0f;
        int brain_lv = -1;
        if (p == me && game::avatar())
            brain_lv = std::max(0, game::brain_level());
        else if (race.players[p].present)
            brain_lv = (int)std::lround(race.players[p].primary);
        std::string text = format_player_nest_row(nm, p == me, sp_name, dist_m, brain_lv, ru());
        rows.push_back({std::move(text), "", nullptr, p == me ? kCyan : 0});
    }
    const auto& draft = rivals::draft_state();
    if (is_host() && race.stage == rivals::Stage::Creature && race.stage_finished && !race.catchup_active &&
        !draft.active && race.winner != 255 && !g_auto_transition_sent) {
        rows.push_back({ru() ? "Этап завершён: готово к переходу в Племя" : "Stage complete: ready to advance to Tribal",
                        ru() ? "В Племя" : "Advance", [] { trigger_native_tribe_transition(); }, 0xFF7BE882u});
    }
    return rows;
}

static std::vector<rivals::NpcUiEntry> on_npc_ui_list(uint8_t viewer)
{
    std::vector<rivals::NpcUiEntry> out;
    if (!active() || !rivals::valid_player(viewer))
        return out;
    if (is_host())
        host_sync_native_to_player0();
    std::vector<uint32_t> discovered;
    discovered.reserve(g_known_wild_keys.size());
    std::map<uint32_t, std::string> names;
    for (const auto& [inst, arr] : g_known_wild_keys) {
        (void)arr;
        discovered.push_back(inst);
        if (std::string nm = lookup_species_name(inst); !nm.empty())
            names[inst] = std::move(nm);
    }
    auto rows = build_wild_npc_ui_list(g_tables, viewer, discovered, names.empty() ? nullptr : &names, ru());
    // BUG-1600: prioritize allied/hostile/interacted species first and cap UI rows to avoid 30-page NPC bloat.
    std::stable_sort(rows.begin(), rows.end(), [&](const WildNpcUiRow& a, const WildNpcUiRow& b) {
        auto pri = [&](const WildNpcUiRow& x) -> int {
            if (x.allied)
                return 0;
            if (x.hostile)
                return 1;
            if (g_tables.get_relation(viewer, x.npc_id) != 0)
                return 2;
            return 3;
        };
        return pri(a) < pri(b);
    });
    constexpr size_t kMaxCreatureUiNpcs = 12;
    if (rows.size() > kMaxCreatureUiNpcs)
        rows.resize(kMaxCreatureUiNpcs);
    out.reserve(rows.size());
    for (auto& r : rows) {
        rivals::NpcUiEntry e{};
        e.npc_id = r.npc_id;
        e.label = std::move(r.label);
        e.allied = r.allied;
        e.hostile = r.hostile;
        e.can_turn = r.can_turn;
        e.can_protect = r.can_protect;
        e.can_smooth = r.can_smooth;
        out.push_back(std::move(e));
    }
    return out;
}

// BUG-1711 (CRE-07): Host validates and applies a Guest's kSkNestMigrate (also used when flushing queued
// migrations after Host exits Creature Editor). Restores old nest herd, rejects epics/extinct/saved-player nests,
// stores canonical herd_nest_pos(nh), and always broadcasts kSkAssign (so rejected Guests revert cleanly).
static bool host_apply_nest_migration(uint8_t from, const net::Vec3& npos)
{
    if (!is_host() || from == 0 || !rivals::valid_player(from) || !game::in_creature_stage())
        return false;
    void* nh = find_herd_near(npos, 18.0f);
    net::Vec3 actual_pos{};
    if (!nh || nh == game::avatar_herd() || !readable(nh, 0x220) || is_epic_herd(nh) ||
        field<uint8_t>(nh, 0x190) != 0 || !herd_nest_pos(nh, actual_pos)) {
        host_broadcast_assignments(); // revert Guest to authoritative nest
        return false;
    }
    for (uint8_t p = 0; p < rivals::kMaxPlayers; p++) {
        if (p != from && g_nests[p].assigned &&
            (game::live(g_nests[p].herd) == nh || net::dist(actual_pos, g_nests[p].nest_pos) < 5.0f)) {
            host_broadcast_assignments();
            return false;
        }
    }
    for (const auto& [pkey, sp] : g_saved_players) {
        (void)pkey;
        if (sp.nest.assigned &&
            (game::live(sp.nest.herd) == nh || net::dist(actual_pos, sp.nest.nest_pos) < 5.0f)) {
            host_broadcast_assignments();
            return false;
        }
    }
    restore_nest_herd(g_nests[from]);
    g_nests[from].herd = game::live_ref(nh, game::kHerdNoun);
    g_nests[from].nest_pos = actual_pos; // canonical herd_nest_pos, never raw wire npos
    g_nests[from].assigned = true;
    g_cached_herd[from] = nh;
    if (void* gsp = creations::player_species(from))
        swap_herd_species(nh, gsp, from);
    host_broadcast_assignments();
    if (H && M)
        H->log(M, SK_INFO, "creature_rivals: synced guest %u nest migration to herd %p at (%.1f %.1f %.1f) (BUG-1652/BUG-1711)",
               (unsigned)from, nh, actual_pos.x, actual_pos.y, actual_pos.z);
    return true;
}

// Defer Simulator/D3D9 herd, spawn, and species-swap mutations outside Present() via H->run_outside_frame.
static void host_assign_nests_task(void*)
{
    g_host_assign_queued = false;
    bool force = g_host_assign_force;
    g_host_assign_force = false;
    if (!g_creature_rivals_fix || !is_host() || !active() || !game::in_creature_stage() || world::save_busy())
        return;
    host_assign_nests(force);
}

static void queue_host_assign_nests(bool force)
{
    if (!H)
        return;
    g_host_assign_force = g_host_assign_force || force;
    if (g_host_assign_queued)
        return;
    g_host_assign_queued = true;
    H->run_outside_frame(host_assign_nests_task, nullptr);
}

static void host_migrations_task(void*)
{
    g_host_mig_queued = false;
    if (!g_creature_rivals_fix || !is_host() || !active() || !game::in_creature_stage() || world::save_busy() ||
        g_pending_migrations.empty())
        return;
    auto pending = std::move(g_pending_migrations);
    g_pending_migrations.clear();
    for (const auto& [pid, npos] : pending)
        host_apply_nest_migration(pid, npos);
}

static void queue_host_migrations()
{
    if (!H || g_host_mig_queued || g_pending_migrations.empty())
        return;
    g_host_mig_queued = true;
    H->run_outside_frame(host_migrations_task, nullptr);
}

static void guest_perspective_task(void*)
{
    g_guest_persp_queued = false;
    if (!g_creature_rivals_fix || !is_guest() || !active() || !game::in_creature_stage() || world::save_busy())
        return;
    guest_apply_perspective();
}

static void queue_guest_perspective()
{
    if (!H || g_guest_persp_queued)
        return;
    g_guest_persp_queued = true;
    H->run_outside_frame(guest_perspective_task, nullptr);
}

static void guest_sync_herd_task(void*)
{
    g_guest_sync_queued = false;
    if (!g_creature_rivals_fix || !is_guest() || !active() || !game::in_creature_stage() || world::save_busy())
        return;
    guest_sync_own_herd_species();
}

static void queue_guest_sync_herd()
{
    if (!H || g_guest_sync_queued)
        return;
    g_guest_sync_queued = true;
    H->run_outside_frame(guest_sync_herd_task, nullptr);
}

// ---------------- MSG_RIVALS_FACTION (Stage::Creature) Handler ----------------
static void on_faction_msg(uint8_t from, uint8_t subkind, net::Reader& r)
{
    if (!g_creature_rivals_fix)
        return;
    if (subkind == kSkAssign && is_guest() && from == 0) {
        std::vector<AssignEntry> entries;
        if (!read_assign(r, entries))
            return;
        g_assigns_rx++;
        uint8_t me = my_id();
        for (const auto& e : entries) {
            net::Vec3 host_pos{e.nest_x, e.nest_y, e.nest_z};
            // BUG-1711 (CRE-07) / BUG-1772 (EARLY-07): compare host_pos against local nest_pos (not stale
            // last_host_assign_pos), so Host confirming Guest's already-migrated nest only updates
            // last_host_assign_pos without reverting, while a rejected migration (host_pos != nest_pos) still reverts.
            bool host_moved = !g_nests[e.player_id].assigned ||
                              net::dist(g_nests[e.player_id].nest_pos, host_pos) > 5.0f;
            if (host_moved && e.player_id == me)
                restore_nest_herd(g_nests[e.player_id]);
            g_nests[e.player_id].assigned = (e.flags & 1u) != 0;
            g_nests[e.player_id].species_swapped = (e.flags & 2u) != 0;
            g_nests[e.player_id].has_host_assign_pos = true;
            g_nests[e.player_id].last_host_assign_pos = host_pos;
            g_nests[e.player_id].species_key[0] = e.species_key[0];
            g_nests[e.player_id].species_key[1] = e.species_key[1];
            g_nests[e.player_id].species_key[2] = e.species_key[2];
            g_tables.set_home_species(e.player_id, e.species_key[0]);
            if (host_moved) {
                g_nests[e.player_id].nest_pos = host_pos;
                g_nests[e.player_id].herd = {};
                g_nests[e.player_id].perspective_applied = false;
            }
        }
        queue_guest_perspective();
        return;
    }
    if (subkind == kSkNpcRels && is_guest() && from == 0) {
        std::vector<SpeciesEntry> entries;
        if (!read_npc_rels(r, entries))
            return;
        g_rels_rx++;
        g_guest_last_table = entries;
        uint8_t me = my_id();
        if (rivals::valid_player(me)) {
            g_tables.by_player[me].clear();
            for (const auto& e : entries) {
                if (e.key[0] == 0)
                    continue;
                if (e.extinct)
                    g_tables.extinct_species.insert(e.key[0]);
                g_tables.by_player[me][e.key[0]] = e;
                if (!is_player_home_species(e.key[0]))
                    g_known_wild_keys[e.key[0]] = {e.key[0], e.key[1], e.key[2]};
            }
        }
        std::vector<social::SpeciesRec> conv;
        conv.reserve(entries.size());
        for (const auto& e : entries)
            conv.push_back({{e.key[0], e.key[1], e.key[2]}, e.relation, e.x, e.impressed, e.killed});
        social::apply_external_table(conv);
        return;
    }
    if (subkind == kSkProgress && is_host() && from != 0 && rivals::valid_player(from)) {
        ProgressMsg pm;
        if (!read_progress(r, pm))
            return;
        g_guest_prog[from].known = true;
        g_guest_prog[from].last_at = H ? H->time_seconds() : 0.0;
        g_guest_prog[from].brain_level = pm.brain_level;
        g_guest_prog[from].dna = pm.dna;
        g_guest_prog[from].evo_bar = pm.evo_bar;
        g_guest_prog[from].parts_total = pm.parts_total;
        g_guest_prog[from].parts = std::move(pm.parts);
        return;
    }
    if (subkind == kSkDraftApply && is_guest() && from == 0) {
        DraftApplyMsg dm;
        if (!read_draft_apply(r, dm))
            return;
        if (dm.op == kDraftOpUnlockPart && (dm.lo != 0 || dm.hi != 0)) {
            // CC-28: queue drafted part unlock outside Present() and retry once Guest returns from Editor/load.
            queue_draft_part_unlock({dm.lo, dm.hi});
        } else if (dm.op == kDraftOpPayoutDna && dm.amount > 0 && dm.amount <= 100000) {
            // BUG-2015: defer payout until Guest is in Creature stage with a live avatar.
            if (game::in_creature_stage() && game::avatar()) {
                game::dna_add_raw((float)dm.amount);
                g_draft_payouts++;
            } else if (g_pending_draft_payouts.size() < 64) {
                g_pending_draft_payouts.push_back(dm.amount);
            }
        }
        return;
    }
    if (subkind == kSkChargeDna && is_guest() && from == 0) {
        float cost = 0.0f;
        uint32_t seq = 0;
        if (read_charge_dna(r, cost, seq) && std::isfinite(cost) && cost > 0.0f && cost <= 100000.0f) {
            // BUG-2015: deduplicate by seq and defer while Guest is outside Creature stage / without avatar.
            if (seq != 0 && g_applied_charge_seqs.count(seq)) {
                if (game::in_creature_stage() && game::avatar()) {
                    net::Writer aw;
                    write_charge_dna_ack(aw, seq, game::dna());
                    rivals::send_faction_to(0, rivals::Stage::Creature, kSkChargeDnaAck, aw);
                }
                return;
            }
            if (game::in_creature_stage() && game::avatar()) {
                if (seq != 0) {
                    if (g_applied_charge_seqs.size() >= 512)
                        g_applied_charge_seqs.erase(g_applied_charge_seqs.begin());
                    g_applied_charge_seqs.insert(seq);
                }
                game::dna_add_raw(-cost);
                g_inf_buys++;
                if (seq != 0) {
                    net::Writer aw;
                    write_charge_dna_ack(aw, seq, game::dna());
                    rivals::send_faction_to(0, rivals::Stage::Creature, kSkChargeDnaAck, aw);
                }
            } else {
                bool dup = false;
                if (seq != 0)
                    for (const auto& pc : g_pending_guest_charges)
                        if (pc.seq == seq) {
                            dup = true;
                            break;
                        }
                if (!dup && g_pending_guest_charges.size() < 64)
                    g_pending_guest_charges.push_back({cost, seq});
            }
        }
        return;
    }
    if (subkind == kSkChargeDnaAck && is_host() && from != 0 && rivals::valid_player(from)) {
        uint32_t seq = 0;
        float post_dna = 0.0f;
        if (read_charge_dna_ack(r, seq, post_dna)) {
            g_dna_charges[from].ack(seq);
            g_guest_prog[from].dna = post_dna;
            g_guest_prog[from].known = true;
            g_guest_prog[from].last_at = H ? H->time_seconds() : 0.0;
        }
        return;
    }
    // BUG-1652 / BUG-1711 (CRE-06, CRE-07): Guest migrated to a new nest in Creature Rivals; queue while Host is in Editor
    if (subkind == kSkNestMigrate && is_host() && from != 0 && rivals::valid_player(from)) {
        float nx = r.f32(), ny = r.f32(), nz = r.f32();
        if (!r.ok() || !finite3(nx, ny, nz))
            return;
        net::Vec3 npos{nx, ny, nz};
        g_pending_migrations[from] = npos;
        if (!game::in_creature_stage()) {
            if (H && M)
                H->log(M, SK_INFO, "creature_rivals: queued guest %u nest migration while Host in Editor (BUG-1711)",
                       (unsigned)from);
            return;
        }
        queue_host_migrations();
        return;
    }
}

// ---------------- R3 Native Creature -> Tribe Transition ----------------
static void native_transition_task(void*)
{
    double now = H ? H->time_seconds() : 0.0;
    void* av = game::in_creature_stage() ? game::avatar() : nullptr;
    if (!av) {
        g_auto_transition_sent = false; // EARLY-14: allow retry once host returns from editor / has avatar
        return;
    }
    // BUG-1851: Never force native Tribe transition while saving, playing a cinematic, swapping avatar, or dead.
    if (world::save_busy() || world::cinematic_playing() || creations::avatar_swap_settling(now) ||
        game::is_dead(av)) {
        g_auto_transition_sent = false;
        g_transition_pending = true; // clean re-arming from tick() once clear
        g_transition_retry_at = now + 0.5;
        if (H && M)
            H->log(M, SK_INFO,
                   "creature_rivals: deferred native Creature -> Tribe transition (save=%d cine=%d swap=%d dead=%d, BUG-1851)",
                   (int)world::save_busy(), (int)world::cinematic_playing(),
                   (int)creations::avatar_swap_settling(now), (int)game::is_dead(av));
        return;
    }
    void* st = a_StrategyGet ? cdecl_call<void*>(a_StrategyGet) : nullptr;
    if (!st || !readable((uint8_t*)st + 0xDE, 6)) {
        g_auto_transition_sent = false;
        return;
    }
    // BUG-1851: If Guest won the Creature race while Host is still at Brain 0-3, bump Host's brain level
    // and evolution bar cleanly to Brain 4 before calling a_StageEndAdvance so cCreatureGame/cPlayer are prepared.
    if (game::brain_level() < kMaxBrainLevel) {
        float target_bar = 500.0f;
        if (void* nm = game::noun_manager(); nm && readable((uint8_t*)nm + 0x74, 4)) {
            void* pl = field<void*>(nm, 0x74);
            if (pl && readable((uint8_t*)pl + 0x10F4, 4)) {
                float need = field<float>(pl, 0x10F4);
                if (std::isfinite(need) && need >= 100.0f && need <= 100000.0f)
                    target_bar = need;
            }
        }
        float cur_bar = game::evolution_bar();
        if (!std::isfinite(cur_bar) || cur_bar < target_bar)
            game::set_evolution_bar(target_bar);
        if (!game::set_brain_level(kMaxBrainLevel, game::BrainRefresh::Immediate)) {
            g_auto_transition_sent = false;
            return;
        }
        if (H && M)
            H->log(M, SK_INFO,
                   "creature_rivals: bumped Host brain level to %d (bar %.0f) before native Tribe transition (BUG-1851)",
                   kMaxBrainLevel, target_bar);
    }
    // Verified sequence from Timeline Advance button (0x00D2C703, button 0x06455B55)
    field<uint8_t>(st, 0xDE) = 1;
    game::set_health(av, game::max_health(av));
    if (a_ConsequenceTrait) {
        uint32_t trait = cdecl_call<uint32_t>(a_ConsequenceTrait);
        if (void* nm = game::noun_manager(); nm && readable((uint8_t*)nm + 0x74, 4)) {
            void* pl = field<void*>(nm, 0x74);
            if (pl && readable((uint8_t*)pl + 0x1100, 4)) {
                field<uint32_t>(pl, 0x1100) = trait;
                history::host_sync_now(); // BUG-1557: decide guests' own Creature cards before Tribe loads
            }
        }
    }
    if (a_StageEndAdvance)
        cdecl_call<void>(a_StageEndAdvance);
    bool msg_sent = false;
    if (a_MsgMgrGet) {
        if (void* mm = cdecl_call<void*>(a_MsgMgrGet)) {
            // P0-10: Verified EP1 0x00D2C7E3..0x00D2C811 and receiver 0x00E015F0 (0x00E01617):
            // 0x05120262 checks *(uint32_t*)(msg + 0x08) == 1 for stage-end consequence reveal and
            // Tribal Stage transition (0 opens read-only History Timeline), and +0x10 == 0.
            if (a_StdMsgCtor && a_StdMsgDtor) {
                alignas(8) uint8_t std_msg[0x40] = {};
                thiscall<void*>(a_StdMsgCtor, std_msg, 0u);
                *(uint32_t*)(std_msg + 0x08) = 1u;
                *(uint32_t*)(std_msg + 0x10) = 0u;
                vcall<void>(mm, 0x14 / 4, 0x05120262u, (void*)std_msg, (void*)nullptr);
                thiscall<void>(a_StdMsgDtor, std_msg);
            } else {
                TimelineAdvanceMsg msg = make_timeline_advance_msg(true, 0u);
                vcall<void>(mm, 0x14 / 4, 0x05120262u, (void*)&msg, (void*)nullptr);
            }
            msg_sent = true;
        }
    }
    if (!msg_sent) {
        g_auto_transition_sent = false;
        g_transition_pending = true;
        g_transition_retry_at = now + 0.5;
        return;
    }
    g_transition_pending = false;
    g_auto_transition_sent = true;
    g_transitions_triggered++;
    if (H && M)
        H->log(M, SK_INFO, "creature_rivals: triggered native Creature -> Tribe stage-end transition (R3)");
}

bool trigger_native_tribe_transition()
{
    if (!g_creature_rivals_fix || !is_host() || !game::in_creature_stage() || !game::avatar())
        return false;
    g_transition_pending = true;
    g_transition_retry_at = 0.0;
    H->run_outside_frame(native_transition_task, nullptr);
    return true;
}

// BUG-1711 (CRE-06): keep Guest Brain-4 Race win detection and Draft start running while Host is in Creature Editor
static void host_tick_guest_race_progress(double now)
{
    if (!C.sess)
        return;
    for (const auto& p : C.sess->players()) {
        if (p.id == 0 || !rivals::valid_player(p.id) || !g_guest_prog[p.id].known)
            continue;
        const auto& gp = g_guest_prog[p.id];
        rivals::PlayerProgress pp{};
        pp.player_id = p.id;
        pp.present = true;
        pp.primary = (float)gp.brain_level;
        pp.secondary = g_dna_charges[p.id].effective_dna(gp.dna, now);
        g_tables.count_stats(p.id, pp.stat_a, pp.stat_b);
        pp.extra = (float)kMaxBrainLevel;
        rivals::set_player_progress(p.id, pp);
        if (reached_tribe_threshold((int)gp.brain_level) && rivals::race_state().players[p.id].finish_rank == 0) {
            if (rivals::report_stage_complete(p.id) > 0)
                g_wins_detected++;
        }
    }
}

// ---------------- Frame Tick ----------------
void tick(double now)
{
    if (!g_creature_rivals_fix)
        return;
    if (!connected()) {
        if (g_map_clear_due && !g_map_queued) {
            g_map_clear_due = false;
            g_map_queued = true;
            H->run_outside_frame(minimap_task, nullptr);
        }
        return;
    }
    if (!active()) {
        if ((g_last_minimap || g_map_clear_due) && !g_map_queued && (g_map_clear_due || now >= g_next_map_sync)) {
            g_map_clear_due = false;
            g_next_map_sync = now + 1.0;
            g_map_queued = true;
            H->run_outside_frame(minimap_task, nullptr);
        }
        return;
    }
    if (!game::in_creature_stage()) {
        // BUG-1711 (CRE-06): Host in Creature Editor must still detect Guest Brain-4 Race wins and start Draft
        if (is_host() && now >= g_next_prog_tx) {
            g_next_prog_tx = now + 1.0;
            host_tick_guest_race_progress(now);
        }
        return; // BUG-1651: Host in Creature Editor keeps active() true for PvP/Draft/Influence, skips world tick
    }
    g_map_clear_due = false;
    bool all_cached = true;
    for (int i = 0; i < rivals::kMaxPlayers; i++) {
        g_cached_herd[i] = g_nests[i].assigned ? game::live(g_nests[i].herd) : nullptr;
        if (g_nests[i].assigned && !g_cached_herd[i])
            all_cached = false;
    }
    g_cached_saved_herds.clear();
    for (const auto& [pkey, sp] : g_saved_players) {
        (void)pkey;
        if (!sp.nest.assigned)
            continue;
        void* sh = game::live(sp.nest.herd);
        if (sh)
            g_cached_saved_herds.push_back(sh);
        else
            all_cached = false;
    }
    g_cached_herds_complete = all_cached;

    uint32_t epoch = game::world_epoch();
    if (epoch != g_last_world_epoch) {
        g_last_world_epoch = epoch;
        g_world_epoch_entered_at = now;
        g_next_assign_scan = 0.0;
        g_guest_mig_target = PlayerNest{};
        for (int i = 0; i < rivals::kMaxPlayers; i++) {
            g_nests[i].herd = {};
            g_nests[i].perspective_applied = false;
        }
    }

    // CC-28: drain queued drafted part unlocks on both Host and Guest once Creature stage + avatar are live.
    if (!g_pending_draft_parts.empty() && game::avatar())
        schedule_draft_parts_drain();

    // Minimap rival nest blips (1 Hz outside the frame)
    if (!g_map_queued && now >= g_next_map_sync) {
        g_next_map_sync = now + 1.0;
        g_map_queued = true;
        H->run_outside_frame(minimap_task, nullptr);
    }

    // Symmetric War / Friendly Fire hostility sync on both host and guest (1 Hz, BUG-1583)
    if (now >= g_next_hostility_sync) {
        g_next_hostility_sync = now + 1.0;
        sync_rival_hostility();
    }

    if (is_host()) {
        // BUG-2015: load persisted nests/species tables as soon as the world store opens, before assigning nests.
        store_load_if_opened();
        // BUG-1711 (CRE-06): flush player-0 native table writes & Guest nest migrations queued while Host was in Editor
        if (!g_pending_p0_writes.empty()) {
            for (uint32_t sp_inst : g_pending_p0_writes)
                host_write_player0_entry(sp_inst);
            g_pending_p0_writes.clear();
        }
        if (!g_pending_migrations.empty())
            queue_host_migrations();
        // R2: Assign nests & swap herd species (throttled: scan immediately on distance change or first unassigned,
        // otherwise >= 1.0 s cooldown; lightweight maintenance when all connected players already have live nests).
        bool dist_changed = (g_last_assigned_dist != rivals::base_distance());
        if (dist_changed || now >= g_next_assign_scan) {
            bool any_unassigned = dist_changed || host_has_unassigned_player();
            if (any_unassigned || now >= g_next_assign_scan) {
                queue_host_assign_nests(dist_changed);
                g_next_assign_scan = now + 1.0;
            }
        }
        if (now >= g_next_assign_tx) {
            g_next_assign_tx = now + 5.0;
            host_broadcast_assignments();
        }

        // R4: Sync host native species table & push per-player tables to guests (every 1.0 s)
        if (now >= g_next_rel_sync) {
            g_next_rel_sync = now + 1.0;
            refresh_known_wild_species();
            host_sync_native_to_player0();
            for (const auto& p : C.sess->players())
                if (p.id != 0)
                    host_send_rels_to(p.id);
        }

        // R3: Update Race progress & check brain-level win condition (1 Hz)
        if (now >= g_next_prog_tx) {
            g_next_prog_tx = now + 1.0;
            // Host (player 0)
            int h_brain = std::max(0, game::brain_level());
            rivals::PlayerProgress hp{};
            hp.player_id = 0;
            hp.present = true;
            hp.primary = (float)h_brain;
            hp.secondary = game::dna();
            g_tables.count_stats(0, hp.stat_a, hp.stat_b);
            hp.extra = (float)kMaxBrainLevel;
            rivals::set_player_progress(0, hp);
            if (reached_tribe_threshold(h_brain) && rivals::race_state().players[0].finish_rank == 0) {
                if (rivals::report_stage_complete(0) > 0)
                    g_wins_detected++;
            }
            // Guests
            host_tick_guest_race_progress(now);
        }

        // R3: Notify host once catch-up and draft have both finished (never forcibly yank into Tribal Stage;
        // Host clicks the native Advance button or the F9 -> Rivals "Advance" button when ready).
        const auto& race = rivals::race_state();
        const auto& draft = rivals::draft_state();
        if (race.winner == 255 || race.stage != rivals::Stage::Creature) {
            g_race_end_handled = false;
            g_auto_transition_sent = false;
            g_transition_pending = false;
            g_stage_ready_notified = false;
        } else if (g_race_end_handled && race.stage_finished && !race.catchup_active && !draft.active &&
                   !g_stage_ready_notified) {
            g_stage_ready_notified = true;
            if (C.feed)
                C.feed(ru() ? "Гонка и драфт завершены! Перейдите в этап Племя (F9 -> Соперники), когда будете готовы."
                            : "Race and draft finished! Advance to Tribal Stage (F9 -> Rivals) when ready.");
        }
        // BUG-1851: Cleanly re-arm a deferred native Tribe transition once save/cinematic/swap/death settles.
        if (g_transition_pending && !g_auto_transition_sent && now >= g_transition_retry_at) {
            void* av = game::avatar();
            if (av && !world::save_busy() && !world::cinematic_playing() &&
                !creations::avatar_swap_settling(now) && !game::is_dead(av)) {
                g_transition_retry_at = now + 0.5;
                H->run_outside_frame(native_transition_task, nullptr);
            }
        }
    } else if (is_guest()) {
        // BUG-2015: flush deferred DNA charges and draft payouts once Guest is back in Creature stage with an avatar.
        if (game::avatar()) {
            if (!g_pending_guest_charges.empty()) {
                auto q = std::move(g_pending_guest_charges);
                g_pending_guest_charges.clear();
                for (const auto& pc : q) {
                    if (pc.seq != 0) {
                        if (g_applied_charge_seqs.count(pc.seq)) {
                            net::Writer aw;
                            write_charge_dna_ack(aw, pc.seq, game::dna());
                            rivals::send_faction_to(0, rivals::Stage::Creature, kSkChargeDnaAck, aw);
                            continue;
                        }
                        if (g_applied_charge_seqs.size() >= 512)
                            g_applied_charge_seqs.erase(g_applied_charge_seqs.begin());
                        g_applied_charge_seqs.insert(pc.seq);
                    }
                    game::dna_add_raw(-pc.cost);
                    g_inf_buys++;
                    if (pc.seq != 0) {
                        net::Writer aw;
                        write_charge_dna_ack(aw, pc.seq, game::dna());
                        rivals::send_faction_to(0, rivals::Stage::Creature, kSkChargeDnaAck, aw);
                    }
                }
            }
            if (!g_pending_draft_payouts.empty()) {
                auto q = std::move(g_pending_draft_payouts);
                g_pending_draft_payouts.clear();
                for (int32_t amt : q) {
                    game::dna_add_raw((float)amt);
                    g_draft_payouts++;
                }
            }
        }
        // Guard against auto-spawning as a Civ-armored / outfitted creature at brain level 0 (BUG-1583)
        guest_guard_starter_species(now);

        // R1: Ensure guest perspective is applied once avatar & assignment exist (outside Present())
        if (!g_nests[my_id()].perspective_applied && g_nests[my_id()].assigned)
            queue_guest_perspective();
        else if (g_nests[my_id()].assigned)
            queue_guest_sync_herd();

        // Discover wild species on guest planet for F9 Influence UI (1 Hz)
        if (now >= g_next_rel_sync) {
            g_next_rel_sync = now + 1.0;
            refresh_known_wild_species();
        }

        // R3: Send local brain level, own DNA, and collected parts to host (1 Hz),
        // waiting until own_progress restores Guest's real values after loading Host's world save.
        if (now >= g_next_prog_tx && game::avatar() && own_progress::guest_synced()) {
            g_next_prog_tx = now + 1.0;
            ProgressMsg pm{};
            pm.brain_level = (uint8_t)std::clamp(game::brain_level(), 0, 10);
            pm.dna = game::dna();
            float bar = game::evolution_bar();
            pm.evo_bar = std::isfinite(bar) ? bar : 0.0f;
            int u = 0, a = 0;
            uint32_t h = 0;
            std::vector<PartKey> mine;
            if (parts::census(u, h, a, nullptr, &mine)) {
                pm.parts_total = (uint16_t)std::min(u, 65535);
                std::sort(mine.begin(), mine.end());
                if (mine.size() > kMaxReportedParts)
                    mine.resize(kMaxReportedParts);
                pm.parts = std::move(mine);
            }
            net::Writer w;
            write_progress(w, pm);
            rivals::send_faction_to(0, rivals::Stage::Creature, kSkProgress, w);
        }
    }
}

// ---------------- Diagnostics & Console Command: coop.crivals ----------------
std::string status_summary()
{
    char b[600];
    uint8_t me = my_id();
    void* av = game::avatar();
    void* ah = game::avatar_herd();
    net::Vec3 ah_pos{};
    bool has_ah = ah && herd_nest_pos(ah, ah_pos);
    snprintf(b, sizeof b,
             "crivals: fix=%d active=%d role=%s me=%u dist=%s assign_tx=%u assign_rx=%u rel_tx=%u rel_rx=%u "
             "persp_swaps=%u herd_swaps=%u fam_spawns=%u starter_guards=%u cursor_ov=%u allied_ov=%u nest_ov=%u mate_nest_ov=%u inf_earned=%u inf_acts=%u inf_buys=%u pvp_allow=%u pvp_block=%u "
             "home_ext_block=%u wins=%u draft_unlock=%u draft_pay=%u trans=%u save_strips=%u\n"
             "own_nest: assigned=%d swapped=%d persp=%d target=(%.1f %.1f %.1f) avatar_herd=%p avatar_nest=(%.1f %.1f %.1f) "
             "brain=%d dna=%.0f\n",
             (int)g_creature_rivals_fix, (int)active(), is_host() ? "host" : (is_guest() ? "guest" : "none"),
             (unsigned)me, rivals::distance_name(rivals::base_distance()), g_assigns_tx, g_assigns_rx, g_rels_tx,
             g_rels_rx, g_persp_swaps, g_herd_swaps, g_family_spawns, g_starter_guards, g_cursor_overrides,
             g_is_allied_overrides, g_friendly_nest_overrides, g_nest_herd_overrides, g_inf_earned, g_inf_actions, g_inf_buys, g_pvp_allowed, g_pvp_blocked,
             g_home_extinct_blocked,
             g_wins_detected, g_draft_unlocked, g_draft_payouts, g_transitions_triggered, g_save_strips,
             (int)g_nests[me].assigned,
             (int)g_nests[me].species_swapped, (int)g_nests[me].perspective_applied, g_nests[me].nest_pos.x,
             g_nests[me].nest_pos.y, g_nests[me].nest_pos.z, ah, has_ah ? ah_pos.x : 0.f, has_ah ? ah_pos.y : 0.f,
             has_ah ? ah_pos.z : 0.f, av ? game::brain_level() : -1, av ? game::dna() : 0.f);
    return b;
}

int command(void*, int argc, const char* const* argv, SkOut* out)
{
    auto say = [&](const std::string& s) {
        if (H && out)
            H->out_printf(out, "%s", s.c_str());
    };
    if (!g_creature_rivals_fix) {
        say("crivals: disabled (rivals.creature is off)\n");
        return 0;
    }
    std::string sub = argc >= 2 ? argv[1] : "status";
    if (sub == "status") {
        say(status_summary());
        return 0;
    }
    if (sub == "nests") {
        char b[256];
        net::Vec3 h0 = g_nests[0].nest_pos;
        for (uint8_t p = 0; p < rivals::kMaxPlayers; p++) {
            if (!g_nests[p].assigned)
                continue;
            void* h = game::live(g_nests[p].herd);
            int mcnt = 0;
            int extinct = 0;
            int av_own = 0;
            if (h && readable(h, 0x220)) {
                void** mb = field<void**>(h, 0x40);
                void** me = field<void**>(h, 0x44);
                mcnt = (mb && me >= mb && (me - mb) <= 64) ? (int)(me - mb) : 0;
                extinct = field<uint8_t>(h, 0x190);
                av_own = field<uint8_t>(h, 0x84);
            }
            snprintf(b, sizeof b,
                     "nest p=%u pos=(%.1f %.1f %.1f) dist_from_host=%.1f sp=%08X orig=%08X swapped=%d herd=%p members=%d av_own=%d extinct=%d\n",
                     (unsigned)p, g_nests[p].nest_pos.x, g_nests[p].nest_pos.y, g_nests[p].nest_pos.z,
                     net::dist(g_nests[p].nest_pos, h0), g_nests[p].species_key[0], g_nests[p].orig_species_inst,
                     (int)g_nests[p].species_swapped, h, mcnt, av_own, extinct);
            say(b);
        }
        return 0;
    }
    if (sub == "rels") {
        uint8_t pid = argc >= 3 ? (uint8_t)atoi(argv[2]) : my_id();
        char b[160];
        if (is_host() && rivals::valid_player(pid)) {
            host_sync_native_to_player0();
            auto list = g_tables.entries_for(pid);
            snprintf(b, sizeof b, "crivals rels p=%u count=%zu extinct_global=%zu\n", (unsigned)pid, list.size(),
                     g_tables.extinct_species.size());
            say(b);
            for (const auto& e : list) {
                snprintf(b, sizeof b, "  sp=%08X rel=%d imp=%u kill=%u ext=%d\n", e.key[0], (int)e.relation, e.impressed,
                         e.killed, (int)e.extinct);
                say(b);
            }
        } else {
            auto native = social::read_native_table();
            snprintf(b, sizeof b, "crivals rels local count=%zu rx_count=%zu\n", native.size(),
                     g_guest_last_table.size());
            say(b);
            for (const auto& r : native) {
                snprintf(b, sizeof b, "  sp=%08X rel=%d imp=%u kill=%u ext=%d\n", r.key[0], (int)r.relation, r.impressed,
                         r.killed, (int)g_tables.is_extinct(r.key[0]));
                say(b);
            }
        }
        return 0;
    }
    if (sub == "reassign" && is_host()) {
        host_assign_nests(true);
        say("reassigned\n");
        return 0;
    }
    if (sub == "impress" && argc >= 4 && is_host()) {
        uint8_t pid = (uint8_t)atoi(argv[2]);
        uint32_t inst = (uint32_t)strtoul(argv[3], nullptr, 16);
        uint32_t k[3] = {};
        lookup_wild_key(inst, k);
        if (pid == 0) {
            if (game::in_creature_stage())
                host_sync_native_to_player0();
            auto res = g_tables.record_impress(0, k);
            if (res.changed) {
                host_write_player0_entry(k[0]);
                // Award directly from res (record_impress already claimed high-water impress and ally flags;
                // calling on_host_impress afterward would see them already claimed and grant 0 Influence).
                int32_t inf = (res.award_impress ? kInfPerImpress : 0) + (res.award_ally ? kInfPerAlly : 0);
                if (inf > 0) {
                    rivals::grant_influence(0, inf, res.award_ally ? "species allied" : "species impressed");
                    g_inf_earned += (uint32_t)inf;
                }
                if (res.award_ally)
                    rivals::add_chronicle_points(0, rivals::kPtsNpcFaction, "species allied");
            }
            say(res.changed ? "ok\n" : "no change\n");
        } else {
            bool ok = on_guest_impress(pid, k, nullptr, 10.0f);
            say(ok ? "ok\n" : "error\n");
        }
        return 0;
    }
    if (sub == "kill" && argc >= 4 && is_host()) {
        uint8_t pid = (uint8_t)atoi(argv[2]);
        uint32_t inst = (uint32_t)strtoul(argv[3], nullptr, 16);
        uint32_t k[3] = {};
        lookup_wild_key(inst, k);
        auto ko = g_tables.record_kill(pid, k);
        if (ko.blocked_home) {
            g_home_extinct_blocked++;
            say("blocked: home species protected\n");
            return 0;
        }
        if (pid == 0)
            host_write_player0_entry(k[0]);
        else
            host_send_rels_to(pid);
        if (ko.became_extinct) {
            award_extinct_once(pid, k[0]);
            host_write_player0_entry(k[0]);
            for (const auto& p : C.sess->players())
                if (p.id != 0)
                    host_send_rels_to(p.id);
            say("extinct (shared)\n");
        } else {
            say(ko.changed ? "ok\n" : "no change\n");
        }
        return 0;
    }
    if (sub == "brain" && argc >= 3) {
        int lv = atoi(argv[2]);
        bool ok = game::set_brain_level(lv, game::BrainRefresh::Immediate);
        say(ok ? ("brain=" + std::to_string(game::brain_level()) + "\n") : "error\n");
        return ok ? 0 : 1;
    }
    if (sub == "dna" && argc >= 3) {
        float v = (float)atof(argv[2]);
        game::dna_set_raw(v);
        say("dna=" + std::to_string((int)game::dna()) + "\n");
        return 0;
    }
    if (sub == "familyhit" && argc >= 4 && is_host()) {
        uint8_t target_pid = (uint8_t)atoi(argv[2]);
        float dmg = (float)atof(argv[3]);
        if (!rivals::valid_player(target_pid) || !g_nests[target_pid].assigned) {
            say("error: no assigned nest\n");
            return 0;
        }
        void* herd = game::live(g_nests[target_pid].herd);
        void* member = nullptr;
        if (herd && readable(herd, 0x220)) {
            void** mb = field<void**>(herd, 0x40);
            void** me = field<void**>(herd, 0x44);
            int cnt = (mb && me > mb && (me - mb) <= 64 && readable(mb, (size_t)(me - mb) * sizeof(void*)))
                          ? (int)(me - mb)
                          : 0;
            for (int i = 0; i < cnt; i++) {
                if (mb[i] && game::listed(mb[i], 0x18EB45Eu) && !game::is_dead(mb[i]) && mb[i] != game::avatar()) {
                    member = mb[i];
                    break;
                }
            }
        }
        if (!member) {
            say("error: no live family member\n");
            return 0;
        }
        float hp0 = game::health(member);
        game::hit(member, dmg, 2, game::avatar());
        float hp1 = game::health(member);
        char b[128];
        snprintf(b, sizeof b, "familyhit p=%u member=%p hp %.1f -> %.1f\n", (unsigned)target_pid, member, hp0, hp1);
        say(b);
        return 0;
    }
    if (sub == "transition" && is_host()) {
        say(trigger_native_tribe_transition() ? "transition queued\n" : "error\n");
        return 0;
    }
    say("usage: coop.crivals [status | nests | rels [pid] | reassign | impress <pid> <hex> | kill <pid> <hex> | "
        "brain <0..4> | dna <val> | familyhit <pid> <dmg> | transition]\n");
    return 0;
}

void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    reset_state();

    a_JoinNestHerd = H->sym("SporeCoop::CreatureGame_JoinNestHerd");
    a_NestHerdFor = H->sym("SporeCoop::CreatureGame_NestHerdFor");
    a_HerdNestPos = H->sym("SporeCoop::Herd_NestPosition");
    a_HerdSetEnabled = H->sym("Simulator::cHerd::SetEnabled");
    a_HerdSetBestFriends = H->sym("SporeCoop::cHerd_SetBestFriends");
    a_CreatureSetSpecies = H->sym("Simulator::cCreatureAnimal::SetSpecies");
    a_CreatureSetSpeciesProfile = H->sym("SporeCoop::CreatureBase_SetSpeciesProfile");
    a_MakeExtinct = H->sym("SporeCoop::SpeciesRel_MakeExtinct");
    a_HerdSetExtinct = H->sym("SporeCoop::cHerd_SetExtinct"); // BUG-1711 (CRE-05)
    a_StrategyGet = H->sym("App::cCreatureModeStrategy::Get");
    a_StageEndAdvance = H->sym("SporeCoop::Creature_StageEndAdvance");
    a_ConsequenceTrait = H->sym("SporeCoop::Creature_GetConsequenceTrait");
    a_MsgMgrGet = H->sym("App::IMessageManager::Get");
    a_CreatureMinimapPtr = H->sym("SporeCoop::CreatureMinimap_Ptr");
    a_MinimapAdd = H->sym("SporeCoop::Minimap_AddBlip");
    a_MinimapMove = H->sym("SporeCoop::Minimap_MoveBlip");
    a_MinimapFind = H->sym("SporeCoop::Minimap_FindBlip");
    a_MinimapRemove = H->sym("SporeCoop::Minimap_RemoveBlip");
    a_AbilityMode = H->sym("Simulator::cCreatureGameData::GetAbilityMode");
    a_CursorKind = H->sym("SporeCoop::CreatureCursorKind");
    a_SocialMode = H->sym("SporeCoop::CreatureSocialMode");
    a_PlayerGetProperty = H->sym("SporeCoop::Player_GetProperty");
    a_LevelHealth = H->sym("SporeCoop::CreatureLevelHealth"); // BUG-1687
    a_DramaUpdate = H->sym("SporeCoop::DramaManager_Update"); // BUG-1678
    a_MatingCallTick = H->sym("SporeCoop::BT_MatingCallTick");
    a_MateTick = H->sym("SporeCoop::BT_MateTick");
    a_IsAlliedWith = resolve_is_allied_with();
    a_IsFriendlyNest = resolve_is_friendly_nest();
    a_UpdateAwareness = resolve_update_awareness();
    a_StdMsgCtor = resolve_std_msg_ctor();
    a_StdMsgDtor = resolve_std_msg_dtor();

    if (a_MakeExtinct)
        H->hook_create(M, (void*)a_MakeExtinct, (void*)h_MakeExtinct, (void**)&o_MakeExtinct);
    if (a_CursorKind)
        H->hook_create(M, (void*)a_CursorKind, (void*)h_CursorKind, (void**)&o_CursorKind);
    if (a_SocialMode)
        H->hook_create(M, (void*)a_SocialMode, (void*)h_SocialMode, (void**)&o_SocialMode);
    if (a_NestHerdFor)
        H->hook_create(M, (void*)a_NestHerdFor, (void*)h_NestHerdFor, (void**)&o_NestHerdFor);
    if (a_IsAlliedWith)
        H->hook_create(M, (void*)a_IsAlliedWith, (void*)h_IsAlliedWith, (void**)&o_IsAlliedWith);
    if (a_IsFriendlyNest)
        H->hook_create(M, (void*)a_IsFriendlyNest, (void*)h_IsFriendlyNest, (void**)&o_IsFriendlyNest);
    if (a_UpdateAwareness)
        H->hook_create(M, (void*)a_UpdateAwareness, (void*)h_UpdateAwareness, (void**)&o_UpdateAwareness);

    rivals::register_faction_handler(rivals::Stage::Creature, on_faction_msg);
    rivals::register_npc_influence_callback(rivals::Stage::Creature, on_npc_influence);
    rivals::StageHooks hk;
    hk.on_buy_influence = on_buy_influence;
    hk.can_draft_pick = can_draft_pick;
    hk.on_draft_pick = on_draft_pick;
    hk.on_stage_race_end = on_stage_race_end;
    hk.on_extra_ui_rows = on_extra_ui_rows;
    hk.on_npc_ui_list = on_npc_ui_list;
    rivals::register_stage_hooks(rivals::Stage::Creature, std::move(hk));
    savestrip::add_save_hooks(save_start, save_end);

    H->command_add(M, "coop.crivals",
                   "coop.crivals [status | nests | rels [pid] | reassign | impress <pid> <hex> | kill <pid> <hex> | "
                   "brain <0..4> | dna <val> | familyhit <pid> <dmg> | transition] - Creature Rivals diagnostics and controls (BUG-1547)",
                   command, nullptr, SK_CMD_OUTSIDE_FRAME);
    H->log(M, SK_INFO, "creature_rivals: initialized (rivals.creature=%d)", (int)g_creature_rivals_fix);
}

} // namespace creature_rivals
#endif // CREATURE_RIVALS_STORE_ONLY
