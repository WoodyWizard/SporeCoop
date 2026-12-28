#include "lifecycle.h"
#include "player_life.h"
#include "squadron.h"
#include "party_difficulty.h"
#include "call_guard.h"
#include "civ.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "game.h"
#include "modes.h"
#include "net/ids.h"
#include "net/interp.h"
#include "net/validate.h"
#include "net/snapshot_rx.h"
#include "own_world.h"
#include "space_rivalry.h"
#include "space_logic.h"
#include "spacecoop.h"
#include "sporekit_game.hpp"
#include "fixes.h"
#include "creations.h"
#include "savestrip.h"
#include "space_allies.h"
#include "space_ext.h"
#include "space_rivals.h"
#include "wire/space_ufo.h"

using skg::thiscall;
using skg::vcall;

namespace squadron {

static_assert(squadron_logic::kSpaceMode == modes::kSpace, "squadron_logic.h: the Space mode id");
static_assert(squadron_logic::kEditMode == modes::kEdit, "squadron_logic.h: the Edit mode id");
static_assert(squadron_logic::kEditorMode == modes::kEditor, "squadron_logic.h: the Editor mode id");

static const SkHost* H;
static SkMod* M;
static Ctx C;
static bool g_ok;
static uintptr_t a_GetAllUFOs, a_TakeDamage, a_FireTool, a_SpawnUFO, a_PlayerUFOGet, a_PlayerEmpireID, a_ToolLoad,
    a_ShowRollover, a_RemovePolID;
// Verified EP1 VA (SporebinEP1/SporeApp.exe dc04aee5, rebased via H->rebase in init):
// cSPSimulatorPlayerUFO::RemovePoliticalID(uint32_t pol, uint8_t silent): thiscall void, ret 8
constexpr uintptr_t kEP1_PlayerUFO_RemovePoliticalID = 0x010015A0u;
constexpr uint32_t kGameDataType = 0x017F243Bu; // cGameData::TYPE via cSpatialObject vt+0xB8 Cast
constexpr uint32_t kSpatialType = 0x01186577u;  // cSpatialObject::TYPE via Object::Cast (game::cast)
static bool g_ufo_rollover_fix = true;
COOP_FIX("space.ufo_combat_rollover", "BUG-2047", g_ufo_rollover_fix,
         "space: show native floating ship combat HP bars when hitting enemy mirror UFOs, rival player ships, and escorts");
static bool g_player_fx_fix = true;
COOP_FIX("fleet.player_fx", "BUG-1668", g_player_fx_fix,
         "space: render partner player weapon and shield visuals on their ship puppet");
static bool g_replaying_player_fx = false;
CALL_GUARD("squadron.replaying_player_fx", g_replaying_player_fx);
struct FxToolEntry {
    void* tool = nullptr;
    double last_fired = -100.0;
    uint32_t strat = 0;
    bool active = false;
};
static std::unordered_map<uint64_t, FxToolEntry> g_fx_tools; // (origin << 32 | tool_inst) -> cached tool
static double g_last_player_fx_at = -100.0;
static uint32_t g_last_player_fx_tool = 0;
static double g_replayed_aoe_until = -100.0;
static double g_local_aoe_at = -100.0;
[[maybe_unused]] static uint32_t g_player_fx_tx, g_player_fx_rx;
static void clear_fx_tools(bool release, bool defer = false);

// ---- cGameDataUFO (docs/re/space.md) ----
// kNextPos / kDest are not read yet: kept as the known layout (A4: [[maybe_unused]])
[[maybe_unused]] constexpr uintptr_t kLoco = 0x34, kPos = 0x38, kRot = 0x44, kCombat = 0x508, kMaxHp = 0x534, kState = 0x53C,
                    kHp = 0x540, kInvincible = 0x588, kType = 0x714, kNextPos = 0x718, kNextVel = 0x724,
                    kMission = 0x800,
                    kNextRot = 0x730, kAtDest = 0x74C, kDest = 0x750, kModel = 0x780, kPol = 0x30;

template <typename T>
static T& F(void* p, uintptr_t off) { return *(T*)((uint8_t*)p + off); }

static bool is_host() { return C.sess && C.sess->role() == net::Role::Host && C.sess->connected(); }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }
static bool in_space() { return g_ok && game::mode_id() == modes::kSpace; }

// ---------------- BUG-1288: a guest leader for a place without the host ----------------
// Two or more guests in a star system or planet the host is not in each played their own game's NPC ships (other ships,
// other fights; their hits on each other's ships went to the host, which does not have them). Now the host names one of
// them the leader of that place (squadron_logic.h step_leads: sticky, the first one there; MSG_UFO_LEAD K_LEADS), the
// leader plays the host's part of 0.7.16 there (its ships' state and shots, its NPC hits on a partner) and the others
// mirror it, every message through the host (K_STATE, K_HIT, K_DAMAGE). The host's place is exactly 0.7.16; so is a
// place with one guest, a peer before space 1.3 (never named, never sent K_*) and Rivals (no leaders: a War between the
// guests is not modelled here). A follower that becomes the leader drops its mirrors (no promotion: the ships pop once).
// Idea and first version: the outside branch fix/agy-open-bugs (review out/research/agy-review-space.md).
// `coop.fix fleet.leader off`: no guest leaders, the host relays nothing (0.7.16.1).
static bool g_leader_fix = true;
COOP_FIX("fleet.leader", "BUG-1288", g_leader_fix,
         "space: two or more guests in a star system or planet without the host see the same NPC ships (one of them leads)");
static squadron_logic::FleetRole g_role = squadron_logic::FleetRole::None;
static uint8_t g_leader = squadron_logic::kNoLeader;
static squadron_logic::Place g_cur_place{};
static squadron_logic::FleetVisit g_visit;
static std::vector<squadron_logic::Lead> g_leads; // host: its table; guest: the rows the host announced
static double g_leads_sent = -100;
static uint32_t g_handovers, g_leads_tx, g_leads_rx, g_lead_state_tx, g_lead_state_rx, g_lead_relayed, g_lead_dropped,
    g_lead_hits_tx, g_lead_hits_rx, g_lead_damage_tx, g_lead_damage_rx;

static squadron_logic::Place current_place() { return C.my_place ? C.my_place() : squadron_logic::Place{}; }
static bool extended_fleet(uint8_t id)
{
    const auto* peer = C.sess->conn_to(id);
    return peer && peer->peer_seq32;
}

static bool guest_leader() { return is_guest() && g_role == squadron_logic::FleetRole::Leader; }
static bool leads_fleet() { return is_host() || guest_leader(); }
static bool guest_led() { return g_leader != squadron_logic::kHostId && g_leader != squadron_logic::kNoLeader; }

static void* player_ufo()
{
    void* mgr = a_PlayerUFOGet ? skg::cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
    return (mgr && skg::readable(mgr, 0x44)) ? F<void*>(mgr, 0x40) : nullptr;
}

static std::vector<void*> all_ufos()
{
    std::vector<void*> r;
    // BUG-1882: guard init, Space stage, null symbol/noun manager, and readable vector/UFO state
    if (!in_space() || !a_GetAllUFOs)
        return r;
    void* nm = game::noun_manager();
    void* v = nm ? thiscall<void*>(a_GetAllUFOs, nm) : nullptr;
    if (!v || !skg::readable(v, 8))
        return r;
    void** b = F<void**>(v, 0);
    void** e = F<void**>(v, 4);
    if (!b || !e || e <= b)
        return r;
    const size_t cap = std::min<size_t>((size_t)(e - b), 256u);
    if (!skg::readable(b, cap * sizeof(void*)))
        return r;
    for (size_t i = 0; i < cap; ++i)
        if (b[i] && game::object_alive(b[i]) && skg::readable((const uint8_t*)b[i] + kState, 4) &&
            F<int>(b[i], kState) != 2)
            r.push_back(b[i]);
    return r;
}

static net::Vec3 pos_of(void* u)
{
    auto& p = F<float[3]>(u, kPos);
    return {p[0], p[1], p[2]};
}

// BUG-1973: the game can replace a UFO at the same address between snapshots.
// An address only locates a binding. Check the listed object's serial before using its id.
static bool g_ship_identity_fix = true;
COOP_FIX("fleet.ship_identity", "BUG-1973", g_ship_identity_fix,
         "space: a replacement UFO cannot inherit an NPC ship's id, hits or mirror");
struct ShipTag {
    uint16_t id;
    uint32_t serial;
};
using ShipIndex = std::unordered_map<void*, ShipTag>;
static uint16_t ship_id(const ShipIndex& ships, void* u)
{
    auto it = ships.find(u);
    if (it == ships.end() ||
        (g_ship_identity_fix && (!game::ufo_listed(u) || game::object_serial(u) != it->second.serial)))
        return 0;
    return it->second.id;
}

// ---------------- host ----------------
static ShipIndex g_hid;
static std::unordered_map<uint16_t, void*> g_hid_rev;
static uint16_t g_next_id = 1;
static double g_last_send;
static uint16_t g_cycle;
static uint8_t g_drop_chunk = 0xFF; // tests (coop.fleet drop <chunk> <n>): skip sending that chunk n times
static int g_drop_left;
static uint32_t g_hits_in, g_damage_out, g_puppet_shots;

// ---------------- guest ----------------
struct Mirror {
    void* u = nullptr;
    net::Vec3 pos;
    net::Quat rot;
    float hp = 0;
    float max_hp = 0;
    double seen = 0;
    net::VelocityEstimate est; // ship snapshots carry no velocity
    uint32_t pol = 0xFFFFFFFFu; // the political id the host's game gives the ship
};
static std::unordered_map<uint16_t, Mirror> g_mirrors;
static ShipIndex g_mirror_of;
static uint16_t mirror_id(void* u) { return ship_id(g_mirror_of, u); }
static uint16_t leader_id(void* u) { return ship_id(g_hid, u); }

// A newer mirror may already own this address when an old snapshot is retired.
static void forget_mirror(uint16_t id, void* u)
{
    auto it = g_mirror_of.find(u);
    if (it != g_mirror_of.end() && it->second.id == id)
        g_mirror_of.erase(it);
}

// fleet.chunk off only (BUG-0037's test twin): the cycle being received and the ids it named
static std::unordered_set<uint16_t> g_cycle_ids;
static uint16_t g_rx_cycle = 0xFFFF;
// BUG-0037: the removal pass (explosion of every mirror missing from the cycle) ran on the last
// chunk even when an earlier chunk of the cycle was lost or late, and a late chunk of an older
// cycle reset the cycle. `coop.fleet chunkfix 0` restores that (tests).
// BUG-0190: a mirror is pinned so the game's controller update draws it where the host's ship is
// (modes::space_pin: its own offset taken out, its zoom altitude set); off: the host position itself
static bool g_mirror_pin_fix = true;
COOP_FIX("fleet.mirror_pin", "BUG-0190", g_mirror_pin_fix,
         "space: a host ship's mirror stays where the mod puts it (its controller update skipped, pinned minus its offset)");
static bool g_chunk_fix = true;
COOP_FIX("fleet.chunk", "BUG-0037", g_chunk_fix, "space: the mirror removal pass runs only on a complete cycle of ship chunks");
// C4 of 0.7.15 (BUG-1143): with fleet.chunk on, the chunked receive is net::SnapshotReceiver (net/snapshot_rx.h,
// docs/01-architecture.md#arch-snapshot-rx) with the squadron's policy: at most 31 chunks (the old mask), a chunk up to
// 99 cycles behind is a late one of an older cycle (farther back: a restarted host's counter, a new cycle), any chunk
// that fills the set completes the cycle (a late chunk 0 after the last one), once. It replaced the hand-made mask
// (switch fleet.snapshot_rx, 0.7.15; run dirs in BUG-1143). fleet.chunk off (`coop.fleet chunkfix 0`, BUG-0037's
// test twin, kept by the B1 rule: no FAIL run on record) keeps its own path: the removal on the last chunk without
// the completeness check.
static net::SnapshotReceiver<uint16_t> g_rx(net::SnapshotPolicy{31, true, 99, true, false});
// BUG-0084: the guest's own escort (posse, type 3 ships) is not the host's to simulate.
// `coop.fleet keepposse 0` restores the old loop that destroyed it (tests).
static bool g_keep_posse = true;
COOP_FIX("fleet.posse", "BUG-0084", g_keep_posse, "space: the guest's own escort is not destroyed as a host mirror (coop.fleet keepposse)");
static bool g_model_fix = true;
COOP_FIX("fleet.model_check", "BUG-0323", g_model_fix, "space: a host ship whose model the guest lacks is mirrored with the default model");
static uint32_t g_unknown_models;
static bool g_fake_model; // tests: the host sends made-up model instances
static uint32_t g_fake_inst; // tests (BUG-0469): the host sends this model instance instead
static bool g_fake_zero;      // tests (BUG-0723): the host sends a model key of zeros
// BUG-0723: a host ship whose model key is all zeros was mirrored with SpawnUFO(type, &pol, {0}): SpawnUFO then takes
// its own default key (0xCB89C3D6, docs/re/space.md#space-npc-model) and the gfx the default UFO 0x9D5DB21A, neither
// of which the GOG 2024 install has: a mirror without a model (the BUG-0546 / BUG-0686 guards only keep it from
// faulting), and that guard then drew it with the last ship model it had (lab 20261108-031320: two pirates as the
// guest's own ship). A zero key is now a model this game does not have: the model of a ship of that empire this game
// made itself, else the model the game gives a raid without an empire (cPlayer +0x1280), else no mirror. A key this game
// does not have (BUG-0323) takes the same last fallback: before, such a ship had no mirror at all when no ship of its
// empire was here (a pirate), and the guest did not see a ship the host had (sync-check "s missing", lab
// 20261108-043549).
// `coop.fix fleet.zero_key off`: SpawnUFO with the zeros (0.7.10).
static bool g_zero_key_fix = true;
COOP_FIX("fleet.zero_key", "BUG-0723", g_zero_key_fix, "space: a host ship with no model key or one this game lacks is mirrored with a local ship model of its empire or the game's raid model, never with SpawnUFO's default and never left out");
// BUG-0724: the host's empire's own ships (escorts, colony defenders) carry the keys of the host's own ship creations
// (My Creations, ids sequential per profile); the guest's game resolved such a key to ITS OWN creation of that id. Each
// key goes through creations::host_design (the BUG-0647 path of civ vehicles): the host's records under a key of ours.
// `coop.fix fleet.host_designs off`: the key as the host sent it (0.7.10).
static bool g_ship_designs_fix = true;
COOP_FIX("fleet.host_designs", "BUG-0724", g_ship_designs_fix, "space: a guest's mirrors of the host's empire's ships show the host's own ship designs, not the guest's creation of the same id");
static uint32_t g_zero_keys, g_design_waits, g_designs_used;
static std::unordered_set<uint32_t> g_unknown_logged;
static std::unordered_map<uint32_t, std::array<uint32_t, 3>> g_seen_models; // pol -> a model it had here (H4-2 / H15-3)
static uint32_t g_posse_kept, g_content_checked;
static bool g_applying;
CALL_GUARD("squadron.applying", g_applying); // BUG-1047
static uint32_t g_created, g_removed, g_hits_sent, g_damage_in, g_local_removed, g_mirror_hits;

// BUG-0420 (class: hits without a relation filter): a hit between the players' empire and a ship of that same empire
// (an escort of the host's, a Defender of its system) was relayed like an enemy's: the host's escort's stray shot on a
// guest's puppet hurt the guest's own ship, a guest's shot at the host's escort mirror hurt the escort. The game does
// not apply friendly fire to the player's own ship; now neither does the relay. Off: as 0.7.10.
static bool g_friendly_fix = true;
COOP_FIX("space.friendly_hits", "BUG-0420", g_friendly_fix, "space: shots between the players' empire and its own escorts are not relayed as hits");
static uint32_t g_friendly_dropped;
static uint16_t mirror_id(void* u);
static bool is_escort_mirror(void* u);

// Pass 3 (SGA-08): Local type == 3 posse UFOs (not gated on g_keep_posse; excluding mirrors,
// escort mirrors, puppets, and retired UFOs).
static bool is_local_posse_ufo(void* u)
{
    return u && game::ufo_listed(u) && skg::readable(u, kType + 4) && F<int>(u, kType) == 3 && !mirror_id(u) &&
           !is_escort_mirror(u) && (!C.puppet_owner || C.puppet_owner(u) < 0) && !modes::space_retired(u);
}

static bool friendly(void* ship)
{
    if (!g_friendly_fix || !ship || !skg::readable((uint8_t*)ship + kPol, 4))
        return false;
    uint32_t mine = a_PlayerEmpireID ? skg::cdecl_call<uint32_t>(a_PlayerEmpireID) : 0xFFFFFFFFu;
    return squadron_logic::is_friendly_ufo(g_friendly_fix, F<uint32_t>(ship, kPol), mine, is_local_posse_ufo(ship));
}
// BUG-1032: the BUG-0420 filter was written for Allies; in Rivals a guest at War with the host is an enemy of the host's
// empire (its puppet has no empire, space_rivalry.cpp puppets_tick), and the host's escorts and Defenders attack it. The
// filter dropped those hits (no MSG_UFO_DAMAGE) and the guest's shots at the escorts (MSG_UFO_HIT), and the hit a guest
// sent was applied with the host's own empire id as the attacker's, which the game ignores within one empire (BUG-0705).
// Now a hit between the host's empire and a player at War with the host counts both ways (owner decision 1, 0.7.14):
// not friendly, applied with no empire (kNoPol) as the attacker's political id on both games.
// `coop.fix space.war_npc_hits off`: dropped as friendly (0.7.13).
static bool g_war_hits_fix = true;
COOP_FIX("space.war_npc_hits", "BUG-1032", g_war_hits_fix,
         "space: in Rivals at War the host's escorts and Defenders and the guest's ship damage each other");
static uint32_t g_war_hits_out, g_war_hits_in, g_war_damage_in;
static bool war_with(uint8_t player) { return g_war_hits_fix && rivalry::at_war(player); }

// ---------------- BUG-0677: the host's NPC ship shots on the guests ----------------
// A guest's mirrors never fire (h_FireTool returns 0 for them: the host's game decides the fights and relays the hits), so
// a guest saw the host's NPC ships fight without a beam (the detector: default_beam_projectile in the host's game only).
// Now the host counts the shots its NPC ships make (FireTool returned true; the weapon's slot in the ship +0x790..+0x7A4,
// its target: a ship of the host's list, a player's ship, or a noun near a place) and sends them in MSG_UFO_STATE with
// chunk kShotChunk / chunks 0 (an older guest drops it: chunks 0 fails guest_state's check). The guest fires its mirror's
// own weapon (the same slot) at the same target with the game's FireTool, so its game makes the projectile, the beam and
// the explosion. Their hits do nothing there: a mirror's hit on the own ship, a puppet, a mirror, a posse ship or (civ.cpp
// cosmetic_hit) a building is dropped; the host's MSG_UFO_DAMAGE brings the real damage. The pattern of civ.shots
// (BUG-0477, BUG-0530, BUG-0534, BUG-0688). `coop.fix space.shots off`: mirrors never fire (0.7.10).
static bool g_shots_fix = true;
COOP_FIX("space.shots", "BUG-0677", g_shots_fix, "space: a guest sees the host's NPC ships fire (the copies hurt nothing there)");
// BUG-1046: the host dropped a shooter 1 s after its last shot and a new shot restarted its count at 1, while the guest
// kept the old entry (its `done`) up to 2.3 s: a shot in between fired 4 copies (or none). The count now lives in its
// own map that outlives the 1 s list (erased with the ship), so the guest's `done` stays comparable.
// `coop.fix space.shot_count off`: the count restarts with the entry (0.7.13).
static bool g_shot_count_fix = true;
COOP_FIX("space.shot_count", "BUG-1046", g_shot_count_fix,
         "space: a host NPC ship that fires again after a pause shows one shot on the guests, not a burst of 4 or none");
static std::unordered_map<uint16_t, uint8_t> g_shot_counts; // host: ship id -> its shots so far (wrapping)
using squadron_logic::kShotChunk;
constexpr uintptr_t kWeapons = 0x790; // mpNPCWeapon and the ground / near / medium / far air / abduct tools: 6 slots
constexpr double kShotSend = 0.2, kShotKeep = 1.0, kShotRetry = 0.1;
struct ShipShot {
    uint8_t count = 0;  // host: the shots that left (FireTool true), wrapping; guest: the host's count
    uint8_t done = 0;   // guest: the host's shots this game fired
    uint8_t slot = 0xFF; // the weapon's slot (0..5), 0xFF: the combatant's weapon (vt 0x14)
    int32_t dp = -1, a5 = 0; // FireTool's damage point and arg 5, as the host's game passed them
    net::Vec3 aim{};
    uint8_t tkind = 0;  // 0 none, 1 a host NPC ship (tid), 2 a player's ship (tid = player), 3 tnoun near tpos, 4 not here
    uint16_t tid = 0;
    uint32_t tnoun = 0;
    net::Vec3 tpos{};   // the target's place in the host's game
    double seen = -100; // host: the last shot; guest: the last list that had it
    double tried = -100; // guest: the last FireTool of the mirror
};
static std::unordered_map<uint16_t, ShipShot> g_ship_shots, g_ship_shots_in; // host / guest: ship id -> its shots
static double g_shots_sent_at = -100;
static bool g_shot_new;
static double g_shot_at_me_until = -100; // guest: a copied shot was aimed at this game's own ship until then
static uintptr_t a_ToolMgrGet, a_ToolMouseUp;
static uint32_t g_shots_seen, g_shots_tx, g_shots_untracked, g_shots_rx, g_shots_fired, g_shots_refused, g_shots_nomirror,
    g_shots_notool, g_shots_notarget, g_shots_released, g_shot_hits_dropped, g_shot_nullhits_dropped;

static bool in_image(uintptr_t a)
{
    static uintptr_t lo, hi;
    if (!hi)
        if (HMODULE exe = GetModuleHandleW(nullptr)) {
            auto* nt = (IMAGE_NT_HEADERS*)((uint8_t*)exe + ((IMAGE_DOS_HEADER*)exe)->e_lfanew);
            lo = (uintptr_t)exe;
            hi = lo + nt->OptionalHeader.SizeOfImage;
        }
    return a >= lo && a < hi;
}
// a game tool (cSpaceToolData) object: readable, its vtable in the game's image
static bool tool_ok(void* t) { return t && !IsBadReadPtr(t, 0x1C0) && in_image(*(uintptr_t*)t); }

static bool readable_vt(const void* obj, size_t obj_sz, size_t vt_sz)
{
    if (!obj || !skg::readable(obj, obj_sz))
        return false;
    uintptr_t vt = *(const uintptr_t*)obj;
    return in_image(vt) && skg::readable((const void*)vt, vt_sz);
}

static void release_fx_tool_entry(FxToolEntry& e, void*& mgr)
{
    if (!tool_ok(e.tool))
        return;
    if (e.active && a_ToolMouseUp && a_ToolMgrGet && F<uint8_t>(e.tool, 0x80)) {
        if (!mgr)
            mgr = skg::cdecl_call<void*>(a_ToolMgrGet);
        if (mgr)
            thiscall<int>(a_ToolMouseUp, mgr, e.tool);
    }
    void* vt = *(void**)e.tool;
    if (vt && skg::readable(vt, 12))
        skg::vcall<uint32_t>(e.tool, 2); // DefaultRefCounted::Release (slot 2; slot 1 is AddRef)
}

static std::vector<FxToolEntry> g_fx_tools_retire;
static bool g_fx_retire_scheduled = false;
static void flush_retired_fx_tools(void*)
{
    g_fx_retire_scheduled = false;
    void* mgr = nullptr;
    auto batch = std::move(g_fx_tools_retire);
    g_fx_tools_retire.clear();
    for (auto& e : batch)
        release_fx_tool_entry(e, mgr);
}

static void evict_fx_tools_for_player(uint8_t id)
{
    bool moved = false;
    for (auto it = g_fx_tools.begin(); it != g_fx_tools.end();) {
        if (squadron_logic::fx_tool_belongs_to(it->first, id)) {
            g_fx_tools_retire.push_back(it->second);
            it = g_fx_tools.erase(it);
            moved = true;
        } else {
            ++it;
        }
    }
    if (moved && H && !g_fx_retire_scheduled) {
        g_fx_retire_scheduled = true;
        H->run_outside_frame(flush_retired_fx_tools, nullptr);
    }
}

// Pass 2 (#320 #3b): Release cached cSpaceToolData entries (and their tool+0x114 puppet refcounts)
// whenever a partner disconnects/leaves the session.
PLAYER_STATE("squadron.fx_tools", [](uint8_t id) { evict_fx_tools_for_player(id); },
             [](uint8_t id) -> size_t {
                 size_t n = 0;
                 for (const auto& kv : g_fx_tools)
                     if (squadron_logic::fx_tool_belongs_to(kv.first, id))
                         n++;
                 return n;
             });

static std::vector<uint64_t> g_pending_fx_mouse_up;
static uint32_t g_fx_mouse_up_epoch = 0;
static bool g_fx_mouse_up_scheduled = false;

static void flush_fx_mouse_up_task(void*)
{
    g_fx_mouse_up_scheduled = false;
    auto keys = std::move(g_pending_fx_mouse_up);
    g_pending_fx_mouse_up.clear();
    if (!a_ToolMouseUp || !a_ToolMgrGet || spaceext::world_epoch() != g_fx_mouse_up_epoch)
        return;
    void* mgr = nullptr;
    for (uint64_t fkey : keys) {
        auto it = g_fx_tools.find(fkey);
        if (it == g_fx_tools.end() || it->second.active)
            continue;
        if (tool_ok(it->second.tool) && F<uint8_t>(it->second.tool, 0x80)) {
            if (!mgr)
                mgr = skg::cdecl_call<void*>(a_ToolMgrGet);
            if (mgr)
                thiscall<int>(a_ToolMouseUp, mgr, it->second.tool);
        }
    }
}

static void clear_fx_tools(bool release, bool defer)
{
    if (release) {
        if (defer && H) {
            for (auto& [k, e] : g_fx_tools)
                g_fx_tools_retire.push_back(e);
            g_fx_tools.clear();
            if (!g_fx_tools_retire.empty() && !g_fx_retire_scheduled) {
                g_fx_retire_scheduled = true;
                H->run_outside_frame(flush_retired_fx_tools, nullptr);
            }
            g_pending_fx_mouse_up.clear();
            g_fx_mouse_up_scheduled = false;
            g_fx_mouse_up_epoch = 0;
            g_replayed_aoe_until = -100.0;
            return;
        }
        void* mgr = nullptr;
        for (auto& [k, e] : g_fx_tools)
            release_fx_tool_entry(e, mgr);
        for (auto& e : g_fx_tools_retire)
            release_fx_tool_entry(e, mgr);
    }
    g_fx_tools.clear();
    g_fx_tools_retire.clear();
    g_fx_retire_scheduled = false;
    g_pending_fx_mouse_up.clear();
    g_fx_mouse_up_scheduled = false;
    g_fx_mouse_up_epoch = 0;
    g_replayed_aoe_until = -100.0;
}

static void fx_tools_tick(double now)
{
    if (g_fx_tools.empty() || !a_ToolMouseUp || !a_ToolMgrGet)
        return;
    bool queued = false;
    for (auto& [k, e] : g_fx_tools) {
        if (!e.active)
            continue;
        if (!in_space() || now - e.last_fired >= 0.3) {
            e.active = false;
            // Pass 3 (SGA-09): Defer a_ToolMouseUp out of Present() via map key lookup (no raw tool pointer).
            if (g_pending_fx_mouse_up.size() < 128)
                g_pending_fx_mouse_up.push_back(k);
            queued = true;
        }
    }
    if (queued && H && !g_fx_mouse_up_scheduled) {
        g_fx_mouse_up_epoch = spaceext::world_epoch();
        g_fx_mouse_up_scheduled = true;
        H->run_outside_frame(flush_fx_mouse_up_task, nullptr);
    }
}

struct EscortMirrorRef {
    uint32_t serial = 0;
    uint32_t mk = 0; // (origin << 16) | eid
};
static std::unordered_map<void*, EscortMirrorRef> g_escort_mirror_of; // BUG-1645 / BUG-1730 / BUG-1769
static bool is_escort_mirror(void* u)
{
    if (!u)
        return false;
    auto it = g_escort_mirror_of.find(u);
    return it != g_escort_mirror_of.end() && it->second.serial != 0 && game::object_serial(u) == it->second.serial;
}

// Serial-checked erase so a retired escort ref never strips a newer escort mirror reusing the same address.
static void forget_escort_mirror(const game::LiveRef& ref)
{
    if (!ref.p)
        return;
    auto it = g_escort_mirror_of.find(ref.p);
    if (it != g_escort_mirror_of.end() && it->second.serial == ref.serial)
        g_escort_mirror_of.erase(it);
}

static void relay_escort_mirror_hit(void* u, void* att_ufo, void* attacker_combat, float dmg, int type,
                                    const float* dir);

// BUG-1729: resolve polymorphic cCombatant* safely via ToGameData (vt +0x0C) instead of blind (attacker - kCombat),
// which reads out of bounds when a turret, building, city, or vehicle damages a UFO.
static void* resolve_attacker_gamedata(void* attacker)
{
    if (!attacker || !readable_vt(attacker, 0x10, 0x14))
        return nullptr;
    void* gd = vcall<void*>(attacker, 3); // cCombatant::ToGameData (vt +0x0C)
    if (!gd || !skg::readable(gd, kPol + 4))
        return nullptr;
    return gd;
}

static void* resolve_attacker_ufo(void* attacker)
{
    void* gd = resolve_attacker_gamedata(attacker);
    if (!gd || !skg::readable(gd, kType + 4))
        return nullptr;
    if (!game::ufo_listed(gd) || game::noun_id(gd) != spacelogic::kUfoNoun)
        return nullptr;
    return gd;
}

static void* weapon_in(void* u, uint8_t slot)
{
    void* t = nullptr;
    if (slot < 6)
        t = F<void*>(u, kWeapons + 4u * slot);
    else {
        void* comb = (uint8_t*)u + kCombat;
        uintptr_t vt = *(uintptr_t*)comb;
        if (in_image(vt) && !IsBadReadPtr((void*)vt, 0x18) && in_image(((uintptr_t*)vt)[0x14 / 4]))
            t = vcall<void*>(comb, 0x14 / 4); // the combatant's weapon, as cCombatSimulator::Update gets it
    }
    return tool_ok(t) ? t : nullptr;
}

bool is_cosmetic_player_fx_hit(void* attacker)
{
    if (g_replaying_player_fx)
        return true;
    // BUG-1769 (LIVE-01): authoritative replays (Host apply_hit / WC_DAMAGE / Rivals K_HIT) pass the
    // shooter's puppet as attacker and call into cGameDataUFO::TakeDamage -> cCombatant::TakeDamage.
    // Never drop those hits as cosmetic partner FX while g_applying or remote_action_depth is active.
    if (g_applying || spaceext::applying_remote_action())
        return false;
    if (!in_space() || !C.sess || !C.sess->connected())
        return false;
    if (attacker) {
        void* att = resolve_attacker_ufo(attacker);
        if (att && ((C.puppet_owner && C.puppet_owner(att) >= 0) || modes::space_retired(att) || is_escort_mirror(att)))
            return true;
        return false;
    }
    if (H) {
        double now = H->time_seconds();
        if (now < g_replayed_aoe_until && now - g_local_aoe_at > 0.5)
            return true;
    }
    return false;
}

bool shot_is_cosmetic(void* att)
{
    if (!in_space())
        return false;
    if (g_shots_fix && att && is_guest() && mirror_id((uint8_t*)att - kCombat)) {
        g_shot_hits_dropped++;
        return true;
    }
    if (!g_applying && !spaceext::applying_remote_action() && is_cosmetic_player_fx_hit(att)) {
        g_shot_hits_dropped++;
        return true;
    }
    return false;
}

// BUG-1288: a follower's hit on a mirror of the guest leader's ship (K_HIT), the guest leader's NPC hit on a follower's
// puppet (K_DAMAGE): to the host, which checks them against its table and passes them on
static void send_lead_hit(uint16_t ship, float dmg, int type, const float* dir)
{
    if (!g_cur_place.valid())
        return;
    wire::space_ufo::LeadHit m;
    m.leader = g_leader;
    m.mode = g_cur_place.mode;
    m.world = g_cur_place.world;
    m.shooter = C.sess->my_id();
    m.ship_id = ship;
    m.dmg = net::sane_damage(dmg, wire::space_ufo::kMaxDamage);
    m.type = type;
    for (int i = 0; i < 3; i++)
        m.dir[i] = dir && std::isfinite(dir[i]) ? dir[i] : 0.f;
    net::Writer w;
    m.write(w);
    C.sess->send_reliable_to(0, net::MSG_UFO_LEAD, w);
    g_lead_hits_tx++;
}

static void send_lead_damage(uint8_t victim, float dmg, int type, const float* dir, uint16_t attacker)
{
    if (!g_cur_place.valid() || victim == squadron_logic::kHostId || victim == C.sess->my_id())
        return;
    squadron_logic::RelayedDamage m;
    m.leader = C.sess->my_id();
    m.mode = g_cur_place.mode;
    m.world = g_cur_place.world;
    m.victim = victim;
    m.dmg = net::sane_damage(dmg, wire::space_ufo::kMaxDamage);
    m.type = type;
    for (int i = 0; i < 3; i++)
        m.dir[i] = dir && std::isfinite(dir[i]) ? dir[i] : 0.f;
    m.attacker = attacker;
    m.pose_ms = C.sess->peer_pose_ms(victim);
    net::Writer w;
    m.write(w, extended_fleet(0), C.sess->pose_generation(0, victim));
    C.sess->send_reliable_to(0, net::MSG_UFO_LEAD, w);
    g_lead_damage_tx++;
}

// ---------------- hooks ----------------
using TakeDamage_t = int(SK_THISCALL*)(void*, float, uint32_t, int, const float*, void*);
static TakeDamage_t o_TakeDamage;
// WP-D1 (BUG-1473) / GD-65 (BUG-1869): all.party_difficulty on the simulating peer (Host, Guest Leader,
// or solo Guest in its own star system). Never re-scale when applying already-scaled leader damage
// (`g_applying`) or on a follower hitting/hit-by a mirrored NPC (`g_mirror_of`, scaled on the leader).
static float party_hit(void* u, void* att, float dmg)
{
    if (!C.sess || !C.sess->connected() || g_applying || party::percent_now() == 100)
        return dmg;
    if (is_guest() && (mirror_id(u) != 0 || (u == player_ufo() && att && mirror_id(att) != 0)))
        return dmg;
    void* me = player_ufo();
    auto side = [&](void* x) {
        return !x ? party::Side::Other
                  : (x == me || (C.puppet_owner && C.puppet_owner(x) >= 0) || friendly(x)) ? party::Side::Player
                                                                                           : party::Side::Npc;
    };
    return party::hit(dmg, side(u), side(att));
}

static bool g_escort_sync_fix = true;
COOP_FIX("fleet.guest_escorts", "BUG-1645", g_escort_sync_fix,
         "space: sync guest allied escort ships (posse + Mini-U) visually and forward their combat hits");

static bool is_own_posse(void* u)
{
    return u && g_keep_posse && skg::readable(u, kType + 4) && F<int>(u, kType) == 3 && !mirror_id(u) &&
           !is_escort_mirror(u) && (!C.puppet_owner || C.puppet_owner(u) < 0) && !modes::space_retired(u);
}

// BUG-2047: trigger native floating ship combat HP rollover when the local player hits an intercepted mirror/rival/escort UFO.
static void show_ufo_combat_rollover(void* victim, void* att, void* me, float dmg)
{
    if (!g_ufo_rollover_fix || !a_ShowRollover || !victim || !me || att != me || victim == me)
        return;
    if (!std::isfinite(dmg) || dmg <= 0.f || !skg::readable(victim, kCombat + 0x40))
        return;
    uint32_t player_pol = a_PlayerEmpireID ? skg::cdecl_call<uint32_t>(a_PlayerEmpireID) : 0xFFFFFFFFu;
    skg::cdecl_call<void>(a_ShowRollover, victim, player_pol, (uint8_t)0);
}

static int SK_THISCALL h_TakeDamage(void* combat, float dmg, uint32_t pol, int type, const float* dir, void* attacker)
{
    if (g_replaying_player_fx)
        return 0;
    const bool solo_guest = in_space() && !is_host() && own_world::space_other();
    void* u = (uint8_t*)combat - kCombat;
    void* att = resolve_attacker_ufo(attacker);
    if (!solo_guest && !g_applying && in_space() && C.sess && C.sess->connected() &&
        is_cosmetic_player_fx_hit(attacker)) {
        g_shot_hits_dropped++;
        return 0; // BUG-1730: drop deferred projectile/beam/AoE hits from cosmetic partner weapon FX
    }
    if (!solo_guest && in_space())
        dmg = party_hit(u, att, dmg);
    void* me = in_space() ? player_ufo() : nullptr;
    if (!solo_guest && in_space() && u == me) // rescue: a lethal hit may only disable us
        dmg = spacecoop::filter_own_damage(u, dmg, type);
    if (!in_space() || g_applying || solo_guest || !C.sess || !C.sess->connected()) {
        if (in_space() && (modes::space_puppet_ok(u) || modes::space_retired(u) || is_escort_mirror(u)))
            return 0; // H6: never let reentrant/disconnect AoE hits damage partner, escort, or retired puppets
        return o_TakeDamage(combat, dmg, pol, type, dir, attacker);
    }
    if (is_escort_mirror(u)) {
        // BUG-1645 / BUG-1769 (SPACE-08): guest escort visual mirror takes damage on its owner's game;
        // relay War hits from our ship / empire back to the escort owner via K_ESCORT_STATE hit sub-packet.
        relay_escort_mirror_hit(u, att, attacker, dmg, type, dir);
        show_ufo_combat_rollover(u, att, me, dmg);
        return 0;
    }
    // BUG-1645: allow mirrored enemy shots to damage guest's local type==3 posse ships (they are simulated locally).
    if (is_guest() && g_shots_fix && att && mirror_id(att) && !mirror_id(u) && u != me &&
        !(g_escort_sync_fix && is_own_posse(u))) {
        g_shot_hits_dropped++; // BUG-0677: a mirror's copied shot hurts nothing here (before the rivalry relay)
        return 0;
    }
    // BUG-1769 (SPACE-08): resolve own-empire non-UFO attackers (colony turrets) too, while letting
    // leads_fleet() below keep handling tracked g_hid friendly UFOs (preserves MSG_UFO_DAMAGE / g_war_hits_out).
    void* riv_att = att;
    if (!riv_att)
        riv_att = resolve_attacker_gamedata(attacker);
    else if (mirror_id(riv_att) || (leads_fleet() && riv_att != me && leader_id(riv_att) && friendly(riv_att)))
        riv_att = nullptr;
    if (rivalry::on_hit(u, riv_att, dmg, type, dir)) {
        show_ufo_combat_rollover(u, att, me, dmg);
        return 0; // our hit on the ship of a player at war with us: its owner takes it (space_rivalry.cpp)
    }
    if (is_guest()) {
        if (uint16_t id = mirror_id(u)) { // a mirror is hit: our own shots and our escort fleet's shots count
            g_mirror_hits++;
            bool from_us = me && (att == me || (g_escort_sync_fix && is_own_posse(att)));
            if (from_us && type != 10) {
                if (g_role == squadron_logic::FleetRole::Mirror && guest_led()) // BUG-1288: to the leader, through the host
                    send_lead_hit(id, dmg, type, dir);
                else {
                    net::Writer w;
                    squadron_logic::HostHit{id, dmg, type, {dir ? dir[0] : 0, dir ? dir[1] : 0, dir ? dir[2] : 0}}
                        .write(w, current_place(), extended_fleet(0));
                    C.sess->send_reliable_to(0, net::MSG_UFO_HIT, w);
                }
                g_hits_sent++;
            }
            show_ufo_combat_rollover(u, att, me, dmg);
            return 0;
        }
        if (u == me && att && mirror_id(att))
            return 0; // the host decides when its ships hit us (MSG_UFO_DAMAGE)
        if (g_shots_fix && att && mirror_id(att) && !(g_escort_sync_fix && is_own_posse(u))) {
            g_shot_hits_dropped++;
            return 0;
        }
        if (g_shots_fix && u == me && !att && H->time_seconds() < g_shot_at_me_until) {
            g_shot_nullhits_dropped++; // BUG-0677: a copied shot's hit without an attacker (an area's tick)
            return 0;
        }
    }
    if (leads_fleet() && C.puppet_owner) { // BUG-1288: a guest leader too (its partners there are guests)
        int owner = C.puppet_owner(u);
        bool own = owner > 0 && att && C.puppet_owner(att) < 0 && att != me && friendly(att) && !war_with((uint8_t)owner);
        if (own)
            g_friendly_dropped++;
        else if (owner > 0 && att && C.puppet_owner(att) < 0 && att != me && friendly(att))
            g_war_hits_out++; // BUG-1032: an escort's hit on a War player's puppet
        if (owner > 0 && att && C.puppet_owner(att) < 0 && att != me && !own) {
            // an NPC ship hit a guest's ship: the guest takes it on its own ship
            uint16_t aid = leader_id(att);
            if (!aid)
                aid = 0xFFFF;
            if (!is_host())
                send_lead_damage((uint8_t)owner, dmg, type, dir, aid); // BUG-1288: through the host
            else {
                net::Writer w;
                squadron_logic::HostDamage{dmg, type, {dir ? dir[0] : 0, dir ? dir[1] : 0, dir ? dir[2] : 0}, aid}
                    .write(w, current_place(), extended_fleet((uint8_t)owner), C.sess->peer_pose_ms((uint8_t)owner));
                C.sess->send_reliable_to((uint8_t)owner, net::MSG_UFO_DAMAGE, w);
            }
            g_damage_out++;
        }
    }
    if ((C.puppet_owner && C.puppet_owner(u) >= 0) || modes::space_puppet_ok(u) || modes::space_retired(u))
        return 0; // partner/retired UFO puppets do not take local damage (avoids mbInvincible=1 shield SFX loop)
    return o_TakeDamage(combat, dmg, pol, type, dir, attacker);
}

// BUG-1673: verify that (target - kLoco) is actually a listed game object before calling virtual methods on it,
// preventing misaligned memory dereferences when a Space NPC fires at a non-UFO target (city, building, turret, creature).
static bool g_shot_target_listed_fix = true;
COOP_FIX("fleet.shot_target_listed", "BUG-1673", g_shot_target_listed_fix,
         "space: verify non-UFO shot targets are listed game objects before calling virtual methods");
static bool shot_target_listed(void* t)
{
    if (!g_shot_target_listed_fix)
        return !IsBadReadPtr(t, 0x40) && in_image(*(uintptr_t*)t);
    static uint64_t frame = ~0ull;
    static std::unordered_map<void*, bool> cache;
    uint64_t f = H ? H->frame_index() : 0;
    if (f != frame) {
        frame = f;
        cache.clear();
    }
    auto it = cache.find(t);
    if (it != cache.end())
        return it->second;
    bool ok = !IsBadReadPtr(t, 0x40) && in_image(*(uintptr_t*)t) && game::listed(t);
    cache[t] = ok;
    return ok;
}

// Pass 2 (#320 #3a): Resolve parent cGameData noun from any cSpatialObject* target via
// cSpatialObject::Cast(kGameDataType = 0x017F243B) at vt+0xB8 (verified EP1 0x01050196..0x010501A5),
// handling cCity (+0x120), cCreatureBase (+0xC0), cOrnament (+0x70), and +0x34 nouns safely.
static void* spatial_to_game_data(void* sp)
{
    if (!sp || !skg::readable(sp, 4))
        return nullptr;
    uintptr_t vt = *(const uintptr_t*)sp;
    if (in_image(vt) && skg::readable((const void*)vt, 0xBC)) {
        if (void* gd = vcall<void*>(sp, 0xB8 / 4, kGameDataType))
            return gd;
    }
    void* fallback = (uint8_t*)sp - kLoco;
    return shot_target_listed(fallback) ? fallback : nullptr;
}

// BUG-0677 (host): a shot one of the listed NPC ships made
static void ship_fired(void* tool, void* u, const float* aim, int dp, int a5, void* target)
{
    if (!g_shots_fix || !leads_fleet() || !in_space() || !aim) // BUG-1288: a guest leader's ships too
        return;
    uint16_t id = leader_id(u);
    if (!id) {
        g_shots_untracked++;
        return;
    }
    ShipShot s;
    s.aim = {aim[0], aim[1], aim[2]};
    if (!std::isfinite(s.aim.x) || !std::isfinite(s.aim.y) || !std::isfinite(s.aim.z))
        return;
    for (uint8_t i = 0; i < 6; i++)
        if (F<void*>(u, kWeapons + 4u * i) == tool)
            s.slot = i;
    s.dp = dp;
    s.a5 = a5;
    if (target) {
        void* t = spatial_to_game_data(target);
        uint16_t tid = t ? leader_id(t) : 0;
        int owner = !t ? -1 : (t == player_ufo() ? (int)C.sess->my_id() : C.puppet_owner ? C.puppet_owner(t) : -1);
        if (tid) {
            s.tkind = 1;
            s.tid = tid;
            s.tpos = pos_of(t);
        } else if (owner >= 0) {
            s.tkind = 2;
            s.tid = (uint16_t)owner;
            s.tpos = pos_of(t);
        } else if (t && shot_target_listed(t) && game::object_alive(t) && game::object_position(t, s.tpos)) {
            s.tkind = 3;
            s.tnoun = game::noun_id(t);
        } else
            s.tkind = 4; // a target the guest cannot find: it does not fire this one (a beam needs its target, BUG-0534)
    }
    s.seen = H->time_seconds();
    auto& e = g_ship_shots[id];
    s.count = g_shot_count_fix ? ++g_shot_counts[id] : (uint8_t)(e.count + 1);
    e = s;
    g_shot_new = true;
    g_shots_seen++;
}

// mirrors never fire on their own (the host's ships shoot on the host); BUG-0677: the guest fires the host's shots
using FireTool_t = int(SK_THISCALL*)(void*, void*, void*, const float*, int, int, void*, int);
static FireTool_t o_FireTool;
static int SK_THISCALL h_FireTool(void* mgr, void* tool, void* owner, const float* aim, int dp, int a5, void* target,
                                  int show)
{
    const bool solo_guest = in_space() && !is_host() && own_world::space_other();
    if (!solo_guest && owner && is_guest() && in_space() && mirror_id((uint8_t*)owner - kLoco))
        return 0;
    if (!solo_guest && owner && spacecoop::disabled() && (uint8_t*)owner - kLoco == player_ufo()) // a disabled ship can't shoot
        return 0;
    // the partners' ships here are Defender UFOs: their AI shot at every hostile ship in range on
    // its own (pirates near the guest's puppet died on the host while the guest did not fire);
    // only the partner's real shots count (MSG_UFO_HIT)
    if (!solo_guest && owner && in_space() && !g_replaying_player_fx &&
        ((C.puppet_owner && C.puppet_owner((uint8_t*)owner - kLoco) >= 0) || modes::space_retired((uint8_t*)owner - kLoco) ||
         is_escort_mirror((uint8_t*)owner - kLoco))) {
        g_puppet_shots++;
        return 0;
    }
    int r = o_FireTool(mgr, tool, owner, aim, dp, a5, target, show);
    if (!solo_guest && (r & 0xFF) && owner) { // BUG-0677 / BUG-1668
        void* u = (uint8_t*)owner - kLoco;
        ship_fired(tool, u, aim, dp, a5, target);
        if (g_player_fx_fix && !g_replaying_player_fx && u == player_ufo() && tool && aim && in_space() && C.sess &&
            C.sess->connected() && skg::readable(tool, 0x180) && skg::readable(*(void**)tool, 0x1C) &&
            skg::readable(aim, 12) && net::finite3(aim)) {
            const uint32_t* key = skg::vcall<const uint32_t*>(tool, 0x18 / 4);
            uint32_t tid = (key && skg::readable(key, 4)) ? key[0] : 0u;
            uint32_t strat = F<uint32_t>(tool, 0x178);
            double now = H->time_seconds();
            if (spacelogic::is_aoe_player_fx_strategy(strat))
                g_local_aoe_at = now;
            uint32_t place = C.my_place ? C.my_place().world : 0u;
            if (spacelogic::is_broadcastable_player_fx_tool(strat, tid) && place &&
                (now - g_last_player_fx_at >= 0.065 || tid != g_last_player_fx_tool)) {
                g_last_player_fx_at = now;
                g_last_player_fx_tool = tid;
                g_player_fx_tx++;
                spaceext::notify_player_fire_fx(place, tid, aim, dp, a5);
            }
        }
    }
    // BUG-0477: the host's Civ shots go to the guests; BUG-0530: FireTool's al tells whether a shot left
    civ::fire_observed(tool, owner, aim, target, (r & 0xFF) != 0);
    civ::fire_local(owner, (uintptr_t)__builtin_return_address(0), (r & 0xFF) != 0);
    return r;
}

// BUG-0378, BUG-0190: the UFO controller update (SporeCoop::UFOController_Update, a virtual
// thiscall(this, ctx) ret 4; ctx +0x14 = the ship's loco, +0x10 = dt, +0..8 = the velocity it asks
// for) runs every frame after our Present and moves each ship to mNextPosition + its offset; in the
// galactic core it also pulls the ship to its own orbit and offset. A puppet or mirror pinned this
// frame (modes::space_pin with its switch on) keeps the pose we gave it: no velocity, original not
// called. Off (space.puppet_pin / fleet.mirror_pin): the original runs for it.
using CtlUpdate_t = void(SK_THISCALL*)(void*, float*);
static CtlUpdate_t o_CtlUpdate;
static uint32_t g_ctl_skipped;
static void SK_THISCALL h_CtlUpdate(void* self, float* ctx)
{
    void* loco = ctx ? *(void**)((uint8_t*)ctx + 0x14) : nullptr;
    if (loco && modes::space_pinned((uint8_t*)loco - kLoco)) {
        ctx[0] = ctx[1] = ctx[2] = 0;
        g_ctl_skipped++;
        return;
    }
    o_CtlUpdate(self, ctx);
}

// BUG-0479: a partner's ship is a Defender NPC UFO here (modes.cpp space_spawn), and the game sizes every
// UFO itself each frame (cModelObject_SetScale 0xC88630 on the ship's loco +0x34, the scale at loco +0x64):
// an NPC ship smaller than the player's own (3.30 vs 4.95 in a star system, 0.84 vs 4.82 seen on a
// planet), so each player saw the other's ship at an NPC's size. A size set by the mod lasts one frame
// (measured: 4.95 set, 3.30 again 2 s later), so this is not a replicated field: the game's own setter
// is hooked and a partner's puppet gets the size the game gives the own ship in this view.
// `coop.fix space.puppet_scale off`: the game's NPC size (0.7.3.6).
static bool g_puppet_scale_fix = true;
COOP_FIX("space.puppet_scale", "BUG-0479", g_puppet_scale_fix,
         "space: a partner's ship is drawn at a player ship's size, not an NPC ship's");
using SetScale_t = void(SK_THISCALL*)(void*, float);
static SetScale_t o_SetScale;
static void* g_loco_vt;                      // the UFO loco's vtable (read from the own ship)
static uint32_t g_scale_puppet_calls, g_scale_replaced;
static uintptr_t g_scale_caller;             // diagnostics: where the game sizes a puppet from
static float g_scale_game = 0, g_scale_own = 0;
// BUG-0485 (diagnostics): who gives an object the scale 10 the detector saw on the host's commodity
// nodes (noun 0x0403DF5C, loco vtable 0x1469A28 -> this setter): caller and the object's vtable, logged
// once per caller
static uintptr_t g_ten_callers[8];
static void SK_THISCALL h_SetScale(void* obj, float s)
{
    if (s > 9.99f && s < 10.01f && obj) {
        uintptr_t ra = (uintptr_t)__builtin_return_address(0) - H->image_base() + 0x400000;
        for (auto& c : g_ten_callers)
            if (c == ra)
                break;
            else if (!c) {
                c = ra;
                H->log(M, SK_INFO, "scale 10 set on an object with vtable %08X from %08X (BUG-0485 diagnostics)",
                       (unsigned)(*(uintptr_t*)obj - H->image_base() + 0x400000), (unsigned)ra);
                break;
            }
    }
    if (g_ok && obj && g_loco_vt && *(void**)obj == g_loco_vt && in_space()) {
        void* u = (uint8_t*)obj - kLoco;
        void* me = player_ufo();
        if (me && u != me && C.puppet_owner && C.puppet_owner(u) >= 0) {
            g_scale_puppet_calls++;
            g_scale_caller = (uintptr_t)__builtin_return_address(0) - H->image_base() + 0x400000;
            g_scale_game = s;
            float own = F<float>(me, kLoco + 0x64); // cModelObject_GetScale: loco +0x64
            g_scale_own = own;
            if (g_puppet_scale_fix && std::isfinite(own) && own > 0.01f && own < 1000.f) {
                s = own;
                g_scale_replaced++;
            }
        }
    }
    o_SetScale(obj, s);
}

// BUG-0522: the ships this game shows for the session (the partners' puppets, Defenders of my empire made
// by modes.cpp space_spawn; a guest's mirrors of the host's NPC ships; a puppet retired to a game mission)
// are not this player's world, but a Space save wrote them like the game's own: a guest that loaded its
// save alone had them back as ordinary Defenders of its empire where they stood (lab 20261104-094503:
// both puppets and the mirror, no longer invincible). A savestrip filter writes a null reference for them
// (both roles: the host's share save holds the guests' puppets too). BUG-0470's null rule: no list was
// found that reads a null back where it wants a ship (cSimulatorSpaceGame +0x78, ModAPI's mNPC_UFOs, was
// an empty vector in a system with 3 NPC ships; the noun list skips nulls; a reload ran with no fault),
// so nothing is taken out of a list while the save is written. `coop.fix space.save_strip off`: saved
// like the game's own (0.7.5).
static bool g_save_strip_fix = true;
COOP_FIX("space.save_strip", "BUG-0522", g_save_strip_fix, "saves: the partners' ships and the host's ship mirrors are kept out of Space saves");
constexpr uint32_t kUfoNoun = 0x018EBADCu;
static std::unordered_set<void*> g_strip_ufos;
static std::unordered_set<uint32_t> g_released_ufos; // BUG-1736: object_serials of mirrors released to local AI
static uint32_t g_released_ufo_epoch = 0;
static double g_released_prune_at = -100.0;
static uint32_t g_ufo_stripped, g_ufo_strip_saves;

static std::vector<void*> listed_ufos() // every listed UFO, the dying ones too (they are written as well)
{
    std::vector<void*> r;
    if (!a_GetAllUFOs)
        return r;
    void* nm = game::noun_manager();
    void* v = nm ? thiscall<void*>(a_GetAllUFOs, nm) : nullptr;
    if (!v || !skg::readable(v, 8))
        return r;
    void** b = F<void**>(v, 0);
    void** e = F<void**>(v, 4);
    if (!b || !e || e <= b)
        return r;
    const size_t cap = std::min<size_t>((size_t)(e - b), 512u);
    if (!skg::readable(b, cap * sizeof(void*)))
        return r;
    for (size_t i = 0; i < cap; ++i)
        if (b[i] && game::object_alive(b[i]))
            r.push_back(b[i]);
    return r;
}

static void prune_released_ufos(const std::vector<void*>& ufos)
{
    uint32_t ep = spaceext::world_epoch();
    if (g_released_ufo_epoch != ep) {
        g_released_ufos.clear();
        g_released_ufo_epoch = ep;
        return;
    }
    if (g_released_ufos.empty())
        return;
    std::unordered_set<uint32_t> live_serials;
    for (void* u : ufos)
        if (uint32_t s = game::object_serial(u))
            live_serials.insert(s);
    for (auto it = g_released_ufos.begin(); it != g_released_ufos.end();)
        it = live_serials.count(*it) ? std::next(it) : g_released_ufos.erase(it);
}

static bool is_deferred_destroy_ufo(void* u, uint32_t ser);

static void ufo_save_start()
{
    g_strip_ufos.clear();
    // BUG-2013: do not skip stripping live Space UFO mirrors solely because mode_id() already left kSpace (Quit-Save).
    if (!g_save_strip_fix || !g_ok || !a_GetAllUFOs)
        return;
    auto ufos = listed_ufos();
    prune_released_ufos(ufos);
    void* me = player_ufo();
    for (void* u : ufos) {
        uint32_t ser = game::object_serial(u);
        if (u != me && (mirror_id(u) || is_escort_mirror(u) || (ser && g_released_ufos.count(ser)) ||
                        is_deferred_destroy_ufo(u, ser) ||
                        (C.puppet_owner && C.puppet_owner(u) >= 0) || modes::space_retired(u)))
            g_strip_ufos.insert(u);
    }
    if (g_strip_ufos.empty())
        return;
    g_ufo_strip_saves++;
    H->log(M, SK_INFO, "space: %u ships of ours leave this save (space.save_strip)", (unsigned)g_strip_ufos.size());
}

static void ufo_save_end() { g_strip_ufos.clear(); }

static bool ufo_save_filter(void* o, uint32_t noun)
{
    if (noun != kUfoNoun || g_strip_ufos.empty() || !g_strip_ufos.count(o))
        return false;
    g_ufo_stripped++;
    return true;
}

bool init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    a_GetAllUFOs = H->sym("Simulator::GetAllUFOs");
    a_TakeDamage = H->sym("Simulator::cGameDataUFO::TakeDamage");
    a_FireTool = H->sym("Simulator::cToolManager::FireTool");
    a_SpawnUFO = H->sym("Simulator::SpawnUFO");
    a_PlayerUFOGet = H->sym("Simulator::cSimulatorPlayerUFO::Get");
    a_PlayerEmpireID = H->sym("Simulator::GetPlayerEmpireID");
    a_ToolMgrGet = H->sym("Simulator::cToolManager::Get");          // BUG-0677
    a_ToolMouseUp = H->sym("Simulator::cToolManager::OnMouseUp");
    a_ToolLoad = H->sym("Simulator::cToolManager::LoadTool");       // BUG-1668
    a_ShowRollover = H->sym("SporeCoop::Combatant_ShowRollover");   // BUG-2047
    a_RemovePolID = H->rebase(kEP1_PlayerUFO_RemovePoliticalID);    // Pass 2 (#278 #14)
    g_ok = a_GetAllUFOs && a_TakeDamage && a_FireTool && a_SpawnUFO && a_PlayerUFOGet && a_PlayerEmpireID;
    if (!g_ok) {
        H->log(M, SK_WARN, "squadron: symbols missing, space co-op disabled");
        return false;
    }
    savestrip::add_filter(ufo_save_filter); // BUG-0522
    savestrip::add_save_hooks(ufo_save_start, ufo_save_end);
    H->hook_create(M, (void*)a_TakeDamage, (void*)h_TakeDamage, (void**)&o_TakeDamage);
    H->hook_create(M, (void*)a_FireTool, (void*)h_FireTool, (void**)&o_FireTool);
    if (uintptr_t a = H->sym("SporeCoop::UFOController_Update")) // GOG 2024 only (BUG-0378)
        H->hook_create(M, (void*)a, (void*)h_CtlUpdate, (void**)&o_CtlUpdate);
    if (uintptr_t a = H->sym("cModelObject_SetScale")) // BUG-0479
        H->hook_create(M, (void*)a, (void*)h_SetScale, (void**)&o_SetScale);
    return true;
}

// ---------------- the leader: the host, or a guest leader (BUG-1288) ----------------
// BUG-1288: a guest leader's MSG_UFO_STATE body goes to the host in K_STATE, which passes it to the followers
static void send_lead_state(const net::Writer& body)
{
    if (!g_cur_place.valid() || body.data.empty() || body.data.size() > wire::space_ufo::kMaxStateBody)
        return;
    wire::space_ufo::LeadState m;
    m.leader = C.sess->my_id();
    m.mode = g_cur_place.mode;
    m.world = g_cur_place.world;
    m.body = body.data;
    net::Writer w;
    m.write(w);
    C.sess->send_unreliable_to(0, net::MSG_UFO_LEAD, w);
    g_lead_state_tx++;
}

static void send_ships(net::Writer& w)
{
    if (!is_host()) {
        send_lead_state(w);
        return;
    }
    const auto source = current_place();
    const size_t body = w.size();
    for (auto& pl : C.sess->players())
        if (pl.id != 0) {
            source.write_suffix(w, extended_fleet(pl.id));
            C.sess->send_unreliable_to(pl.id, net::MSG_UFO_STATE, w);
            w.data.resize(body); // legacy guests require exactly the ship records plus the timestamp
        }
}

static void leader_tick(double now)
{
    if (now - g_last_send < 0.1)
        return;
    g_last_send = now;
    void* me = player_ufo();
    std::vector<void*> ships;
    for (void* u : all_ufos())
        if (u != me && F<int>(u, kType) != 0 && (!C.puppet_owner || C.puppet_owner(u) < 0) &&
            !modes::space_retired(u) && !is_escort_mirror(u)) // BUG-0218 / BUG-1645: skip retired puppets & escort mirrors
            ships.push_back(u);
    std::unordered_set<void*> alive(ships.begin(), ships.end());
    for (auto it = g_hid.begin(); it != g_hid.end();) {
        if (!alive.count(it->first) ||
            (g_ship_identity_fix && game::object_serial(it->first) != it->second.serial)) {
            g_hid_rev.erase(it->second.id);
            g_shot_counts.erase(it->second.id); // BUG-1046
            it = g_hid.erase(it);
        } else
            ++it;
    }
    for (void* u : ships)
        if (!g_hid.count(u)) {
            uint16_t id = net::alloc_id(g_next_id, g_hid_rev); // BUG-0154: never a live id, never 0
            if (!id)
                continue;
            g_hid[u] = {id, game::object_serial(u)};
            g_hid_rev[id] = u;
        }
    g_cycle++;
    size_t per = 18, chunks = std::max<size_t>(1, (ships.size() + per - 1) / per);
    for (size_t k = 0; k < chunks; k++) {
        net::Writer w;
        w.u16(g_cycle);
        w.u8((uint8_t)k);
        w.u8((uint8_t)chunks);
        size_t from = k * per, to = std::min(ships.size(), from + per);
        w.u8((uint8_t)(to - from));
        for (size_t i = from; i < to; i++) {
            void* u = ships[i];
            net::Vec3 p = pos_of(u);
            auto& q = F<float[4]>(u, kRot);
            auto* key = &F<uint32_t>(u, kModel);
            w.u16(g_hid[u].id);
            w.u8((uint8_t)F<int>(u, kType));
            w.u32(F<uint32_t>(u, kPol));
            // tests (BUG-0323): `coop.fleet fakemodel 1` sends a model instance the guest has not got,
            // as a host whose Sporepedia cache holds other creations does
            if (g_fake_zero) { // tests (BUG-0723): a ship without a model key
                w.u32(0); w.u32(0); w.u32(0);
            } else {
                w.u32(g_fake_inst ? g_fake_inst : g_fake_model ? key[0] ^ 0x5A5A5A5Au : key[0]); w.u32(key[1]); w.u32(key[2]);
            }
            w.f32(p.x); w.f32(p.y); w.f32(p.z);
            w.f32(q[0]); w.f32(q[1]); w.f32(q[2]); w.f32(q[3]);
            w.f32(F<float>(u, kHp));
            w.f32(F<float>(u, kMaxHp));
        }
        w.u32(net::now_ms()); // BUG-0122: the host's time of the snapshot (velocity on the guest)
        if (g_drop_left > 0 && k == g_drop_chunk) { // tests: a lost packet
            g_drop_left--;
            continue;
        }
        send_ships(w);
    }
}

// BUG-0677: the shots of the last second, every 0.2 s, a new one at once (at most every 0.05 s)
static void leader_send_shots(double now)
{
    bool soon = g_shot_new && now - g_shots_sent_at >= 0.05;
    if (!g_shots_fix || (now - g_shots_sent_at < kShotSend && !soon))
        return;
    g_shots_sent_at = now;
    g_shot_new = false;
    std::vector<std::pair<uint16_t, const ShipShot*>> list;
    for (auto it = g_ship_shots.begin(); it != g_ship_shots.end();) {
        if (now - it->second.seen > kShotKeep || !g_hid_rev.count(it->first)) {
            it = g_ship_shots.erase(it);
            continue;
        }
        list.emplace_back(it->first, &it->second);
        ++it;
    }
    constexpr size_t kPerMsg = 24; // 43 bytes each: one message stays under kMaxPacket
    for (size_t at = 0; at < list.size() && at < 4 * kPerMsg; at += kPerMsg) {
        size_t n = std::min(kPerMsg, list.size() - at);
        net::Writer w;
        w.u16(0); w.u8(kShotChunk); w.u8(0);
        w.u8((uint8_t)n);
        for (size_t i = at; i < at + n; i++) {
            const ShipShot& s = *list[i].second;
            w.u16(list[i].first); w.u8(s.count); w.u8(s.slot);
            w.u32((uint32_t)s.dp); w.u32((uint32_t)s.a5);
            w.f32(s.aim.x); w.f32(s.aim.y); w.f32(s.aim.z);
            w.u8(s.tkind); w.u16(s.tid); w.u32(s.tnoun);
            w.f32(s.tpos.x); w.f32(s.tpos.y); w.f32(s.tpos.z);
        }
        send_ships(w);
        g_shots_tx++;
    }
}

// ---------------- guest ----------------
// the game frees NPC UFOs on its own (every context switch: DestroyNPCUFOs), the mirrors too:
// a pointer is only used while it is in the UFO noun list
static bool live(void* u)
{
    if (u && game::ufo_listed(u) && game::object_alive(u))
        return true;
    if (u)
        game::g_ufos_freed++;
    return false;
}

static bool live_mirror(uint16_t id, void* u)
{
    return live(u) && (!g_ship_identity_fix || mirror_id(u) == id);
}
static bool live_leader_ship(uint16_t id, void* u)
{
    return live(u) && (!g_ship_identity_fix || leader_id(u) == id);
}

// BUG-0054: a ship handed to the game's TakeDamage as the attacker must still exist. The game frees
// mirrors and puppets on every context switch; a hit message handled in the frame after that (the
// messages run before squadron::tick drops the freed pointers) passed a freed object, which the
// game reads and AddRefs (AddHostileUnit). `coop.fleet hitfix 0` restores the old unchecked path.
static bool g_hit_fix = true;
COOP_FIX_UNSAFE("fleet.hit", "BUG-0054", g_hit_fix, "space: a hit message never passes a freed ship to TakeDamage");
static uint16_t g_hold_mirror = 0xFFFF; // tests (coop.fleet freemirror): this freed mirror stays listed
static void* g_stale_puppet;            // tests (coop.fleet freepuppet): the next MSG_UFO_HIT's attacker
static uint32_t g_att_dropped, g_att_freed;

static void* hit_attacker(void* a)
{
    if (a && g_hit_fix && (!live(a) || F<int>(a, kState) == 2)) {
        g_att_dropped++;
        a = nullptr;
    }
    if (a && !game::ufo_listed(a)) // what the game gets: counted for the tests, with the fix off
        g_att_freed++;
    return a;
}

static void* hit_puppet(uint8_t from)
{
    void* p = C.puppet_of ? C.puppet_of(from) : nullptr;
    if (g_stale_puppet) {
        p = g_stale_puppet;
        g_stale_puppet = nullptr;
    }
    if (p && g_hit_fix && live(p) && !modes::space_puppet_ok(p)) // only the mod's player puppets (BUG-0111)
        p = nullptr, g_att_dropped++;
    return hit_attacker(p);
}

// BUG-0323: the model of a live ship this game made for the empire `pol` (the same type first)
static bool local_model(uint32_t pol, int type, uint32_t* key)
{
    void* best = nullptr;
    for (void* u : all_ufos()) {
        if (u == player_ufo() || mirror_id(u) || F<uint32_t>(u, kPol) != pol)
            continue;
        const uint32_t* k = &F<uint32_t>(u, kModel);
        if (!(k[0] | k[1] | k[2]) || !creations::key_known({k[0], k[1], k[2]}))
            continue;
        if (!best || F<int>(u, kType) == type)
            best = u;
    }
    if (!best) {
        auto it = g_seen_models.find(pol); // the local ships are removed once the host's are mirrored
        if (it == g_seen_models.end() || !creations::key_known({it->second[0], it->second[1], it->second[2]}))
            return false;
        memcpy(key, it->second.data(), 12);
        return true;
    }
    memcpy(key, &F<uint32_t>(best, kModel), 12);
    memcpy(g_seen_models[pol].data(), key, 12);
    return true;
}

// BUG-0723: the model the game itself gives a ship without an empire's design: a raid without an attacker empire copies
// its UFO key from cPlayer +0x1280 (cGameNounManager +0x74; 0xC5C8F3, docs/re/space.md#space-npc-model), a model this
// game has. false: none known here.
static bool pirate_model(uint32_t* key)
{
    static uintptr_t a_nm = H->sym("Simulator::cGameNounManager::Get");
    void* nm = a_nm ? skg::cdecl_call<void*>(a_nm) : nullptr;
    void* pl = nm && skg::readable(nm, 0x78) ? F<void*>(nm, 0x74) : nullptr;
    if (!pl || !skg::readable(pl, 0x128C))
        return false;
    const uint32_t* k = &F<uint32_t>(pl, 0x1280);
    if (!(k[0] | k[2]) || !creations::key_known({k[0], k[1] ? k[1] : 0x476A98C7u, k[2]}))
        return false;
    key[0] = k[0];
    key[1] = k[1] ? k[1] : 0x476A98C7u;
    key[2] = k[2];
    return true;
}

static void destroy_mirror(void* u, bool explode)
{
    if (!live(u))
        return;
    callguard::Hold applying(g_applying);
    if (explode) { // the game's own death: explosion, removal
        F<uint8_t>(u, kInvincible) = 0;
        float dir[3] = {0, 0, 1};
        o_TakeDamage((uint8_t*)u + kCombat, 1e6f, 0xFFFFFFFFu, 0, dir, nullptr);
    } else
        game::destroy_creature(u); // DestroyInstance works for any cGameData
}

static void guest_shots(net::Reader& r, uint8_t n)
{
    if (!g_shots_fix)
        return;
    double now = H->time_seconds();
    for (int i = 0; i < n && r.ok(); i++) {
        ShipShot s;
        uint16_t id = r.u16();
        s.count = r.u8(); s.slot = r.u8();
        s.dp = (int32_t)r.u32(); s.a5 = (int32_t)r.u32();
        s.aim.x = r.f32(); s.aim.y = r.f32(); s.aim.z = r.f32();
        s.tkind = r.u8(); s.tid = r.u16(); s.tnoun = r.u32();
        s.tpos.x = r.f32(); s.tpos.y = r.f32(); s.tpos.z = r.f32();
        if (!r.ok() || !net::finite3(&s.aim.x) || !net::finite3(&s.tpos.x))
            return;
        auto f = g_ship_shots_in.find(id);
        bool fresh = f == g_ship_shots_in.end();
        auto& e = g_ship_shots_in[id];
        uint8_t done = fresh ? (uint8_t)(s.count - 1) : e.done; // a new shooter: its latest shot, not the old ones
        if ((uint8_t)(s.count - done) > 4)
            done = (uint8_t)(s.count - 4); // a burst lost on the way: at most 4 behind
        double tried = fresh ? -100 : e.tried;
        e = s;
        e.done = done;
        e.tried = tried;
        e.seen = now;
        g_shots_rx++;
    }
}

// BUG-0677: this game's copy of a ship's weapon stops when the host's list no longer has the ship (a beam or an area
// left firing stays in this game otherwise, as BUG-0530's AoE did in Civ)
static void release_shot(uint16_t id, const ShipShot& s)
{
    auto m = g_mirrors.find(id);
    void* u = m == g_mirrors.end() ? nullptr : m->second.u;
    if (!a_ToolMouseUp || !a_ToolMgrGet || !u || !live_mirror(id, u))
        return;
    void* tool = weapon_in(u, s.slot);
    if (!tool || !F<uint8_t>(tool, 0x80)) // +0x80: firing (FireTool sets it, OnMouseUp clears it)
        return;
    if (void* mgr = skg::cdecl_call<void*>(a_ToolMgrGet)) {
        thiscall<int>(a_ToolMouseUp, mgr, tool);
        g_shots_released++;
    }
}

static void* shot_target(const ShipShot& s)
{
    if (s.tkind == 1) {
        auto m = g_mirrors.find(s.tid);
        void* t = m == g_mirrors.end() ? nullptr : m->second.u;
        return t && live_mirror(s.tid, t) && F<int>(t, kState) != 2 ? t : nullptr;
    }
    if (s.tkind == 2) {
        void* t = C.sess && s.tid == C.sess->my_id() ? player_ufo() : C.puppet_of ? C.puppet_of((uint8_t)s.tid) : nullptr;
        return t && live(t) ? t : nullptr;
    }
    if (s.tkind == 3) {
        struct Q {
            uint32_t noun;
            net::Vec3 at;
            float best = 6.f;
            void* found = nullptr;
        } q{s.tnoun, s.tpos};
        game::for_each_object(
            [](void* o, uint32_t n, void* u) {
                auto& q = *(Q*)u;
                net::Vec3 p;
                if (n == q.noun && game::object_alive(o) && game::object_position(o, p) && net::dist(p, q.at) < q.best) {
                    q.best = net::dist(p, q.at);
                    q.found = o;
                }
                return true;
            },
            &q);
        return q.found;
    }
    return nullptr;
}

static void guest_fire(double now)
{
    if (!g_shots_fix || !a_ToolMgrGet) {
        g_ship_shots_in.clear();
        return;
    }
    for (auto it = g_ship_shots_in.begin(); it != g_ship_shots_in.end();) {
        ShipShot& s = it->second;
        uint16_t id = it->first;
        if (now - s.seen > kShotKeep + 0.3) {
            release_shot(id, s);
            it = g_ship_shots_in.erase(it);
            continue;
        }
        ++it;
        if (s.done == s.count || now - s.tried < kShotRetry)
            continue;
        s.tried = now;
        auto m = g_mirrors.find(id);
        void* u = m == g_mirrors.end() ? nullptr : m->second.u;
        if (!u || !live_mirror(id, u) || F<int>(u, kState) == 2) {
            g_shots_nomirror++;
            continue;
        }
        void* tool = weapon_in(u, s.slot);
        void* mgr = tool ? skg::cdecl_call<void*>(a_ToolMgrGet) : nullptr;
        if (!mgr) {
            g_shots_notool++;
            continue;
        }
        void* t = shot_target(s);
        if (s.tkind && !t) { // the game's weapon update reads a shot's target without a check (BUG-0534)
            g_shots_notarget++;
            continue;
        }
        // Pass 2 (#320 #3a): Resolve cSpatialObject* dynamically via Object::Cast(kSpatialType)
        // instead of assuming target + 0x34 (prevents crash at EP1 0x01050196 on cCity/cCreature/cOrnament).
        void* target_sp = nullptr;
        if (t) {
            target_sp = game::cast(t, kSpatialType);
            if (!target_sp && (s.tkind == 1 || s.tkind == 2))
                target_sp = (uint8_t*)t + kLoco;
            if (!target_sp) {
                g_shots_notarget++;
                continue;
            }
        }
        net::Vec3 ap = s.aim;
        if (t) { // the host aimed at its copy of the target: the same offset from this game's copy
            net::Vec3 tp;
            bool ship = s.tkind == 1 || s.tkind == 2;
            if (ship)
                tp = pos_of(t);
            if (ship || game::object_position(t, tp))
                ap = {s.aim.x + tp.x - s.tpos.x, s.aim.y + tp.y - s.tpos.y, s.aim.z + tp.z - s.tpos.z};
            if (t == player_ufo())
                g_shot_at_me_until = now + 1.5;
        }
        float aim[3] = {ap.x, ap.y, ap.z};
        int fired = o_FireTool(mgr, tool, (uint8_t*)u + kLoco, aim, s.dp, s.a5, target_sp, 0);
        if (fired & 0xFF) {
            s.done++;
            g_shots_fired++;
        } else
            g_shots_refused++;
    }
}

static bool mirror_here();
static void guest_state(net::Reader& r, bool guest_led_body = false)
{
    uint16_t cycle = r.u16();
    uint8_t chunk = r.u8(), chunks = r.u8(), n = r.u8();
    if (!r.ok() || (guest_led_body ? !mirror_here() : !C.with_host || !C.with_host()))
        return; // the host's ships are mirrored only where the host is (BUG-1288: a guest leader's where it is)
    if (chunk == kShotChunk && chunks == 0) { // BUG-0677: a shot list
        guest_shots(r, n);
        return;
    }
    if (g_chunk_fix) {
        if (!g_rx.begin(cycle, chunk, chunks))
            return; // a bad header, or a late chunk of an older cycle
    } else if (cycle != g_rx_cycle) {
        g_rx_cycle = cycle;
        g_cycle_ids.clear();
    }
    double now = H->time_seconds();
    double sent = net::snapshot_time(r, (size_t)n * 55); // 55 bytes per ship
    for (int i = 0; i < n && r.ok(); i++) {
        uint16_t id = r.u16();
        int type = r.u8();
        uint32_t pol = r.u32(), key[3];
        key[0] = r.u32(); key[1] = r.u32(); key[2] = r.u32();
        net::Vec3 p;
        p.x = r.f32(); p.y = r.f32(); p.z = r.f32();
        net::Quat q;
        q.x = r.f32(); q.y = r.f32(); q.z = r.f32(); q.w = r.f32();
        float hp = r.f32(), mx = r.f32();
        if (!r.ok() || !net::finite3(&p.x) || !std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) ||
            !std::isfinite(q.w) || !std::isfinite(hp))
            return;
        // BUG-2015: reject invalid UFO spawn types (valid NPC UfoType range 1..11; 0 is Player) and non-sane coords.
        if (id == 0 || type < 1 || type > 11 || std::fabs(p.x) > 1e6f || std::fabs(p.y) > 1e6f ||
            std::fabs(p.z) > 1e6f)
            continue;
        float qn2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
        if (std::isfinite(qn2) && qn2 > 1e-8f) {
            float inv = 1.f / std::sqrt(qn2);
            q.x *= inv; q.y *= inv; q.z *= inv; q.w *= inv;
        } else {
            q = {0.f, 0.f, 0.f, 1.f};
        }
        hp = std::clamp(hp, 0.f, 1e7f);
        if (g_chunk_fix)
            g_rx.saw(id);
        else
            g_cycle_ids.insert(id);
        auto& m = g_mirrors[id];
        m.pos = p; m.rot = q; m.hp = hp;
        m.max_hp = std::isfinite(mx) && mx > 0.f && mx <= 1e7f ? mx : 0.f;
        m.seen = now; m.pol = pol;
        m.est.update(p, now, sent);
        if (id == g_hold_mirror)
            continue; // tests: keep the freed pointer until the next MSG_UFO_DAMAGE
        if (m.u && (!live_mirror(id, m.u) || F<int>(m.u, kState) == 2)) {
            forget_mirror(id, m.u);
            m.u = nullptr;
        }
        if (!m.u) {
            // BUG-0323: the host's NPC ships carry its model keys (cGameDataUFO +0x780). An NPC
            // empire's ships are creations of the host's Sporepedia cache (Pollination.package),
            // which differs between profiles: a key the guest's game does not have gave a ship
            // without a model, and the game faulted at 0xE98DD0 (null model in the ship gfx's
            // SetVisible) when the mirror came up. Such a mirror takes the game's default model.
            // `coop.fix fleet.model_check off`: the old spawn with any key.
            // (SpawnUFO with no key faulted the same way: the default model was missing too.) The
            // model of a ship of the same empire that this game made itself is taken instead; with
            // none the mirror waits (no ship rather than a broken one).
            bool zero = !(key[0] | key[1] | key[2]);
            if (zero)
                g_zero_keys++;
            if (!zero && g_ship_designs_fix) { // BUG-0724: the leader's own ship design, under a key of ours
                uint8_t leader_pid = (guest_led_body && guest_led()) ? g_leader : 0;
                bool remapped = false;
                if (leader_pid > 0) {
                    // Guest-led fleet: creations::host_design is Client-only (and only remaps Host designs).
                    // Match leader_pid's (or another player's) own UFO creation first (already remapped to 0x7C......).
                    auto try_player_ufo = [&](uint8_t pid) -> bool {
                        creations::Key orig = creations::player_orig(pid, creations::kUfo);
                        creations::Key pk = creations::player_key(pid, creations::kUfo);
                        if (!pk.instance || !creations::key_known(pk))
                            return false;
                        if (key[0] != orig.instance && key[0] != pk.instance)
                            return false;
                        if (pk.instance != key[0])
                            g_designs_used++;
                        key[0] = pk.instance; key[1] = pk.type; key[2] = pk.group;
                        return true;
                    };
                    remapped = try_player_ufo(leader_pid);
                    if (!remapped && C.sess) {
                        for (const auto& pl : C.sess->players())
                            if (pl.id != leader_pid && try_player_ufo(pl.id)) {
                                remapped = true;
                                break;
                            }
                    }
                    if (!remapped) {
                        uint32_t grp = key[2] ? key[2] : 0x40656200u;
                        uint32_t typ = key[1] ? key[1] : 0x476A98C7u;
                        uint32_t lp = creations::local_preview_instance(key[0], grp);
                        if (lp && lp != key[0] && creations::key_known({lp, typ, grp})) {
                            key[0] = lp; key[1] = typ; key[2] = grp;
                            g_designs_used++;
                            remapped = true;
                        }
                    }
                }
                if (!remapped && !is_host()) {
                    bool pending = false;
                    creations::Key hk = creations::host_design({key[0], key[1], key[2]}, creations::kMkUfo, &pending);
                    if (pending) {
                        g_design_waits++;
                        continue; // asked the host: the mirror comes with its answer (a later cycle)
                    }
                    if (hk.instance != key[0])
                        g_designs_used++;
                    key[0] = hk.instance; key[1] = hk.type; key[2] = hk.group;
                }
            }
            bool have_key = zero ? !g_zero_key_fix : creations::key_known({key[0], key[1], key[2]});
            bool known = have_key;
            // BUG-0469: the model's key alone does not say whether this game can build the model: its
            // parts and paints (a ship design of another player's Sporepedia or of a pack) are checked
            // too. A model with ids this game does not have is built from our copy of it (registered
            // under the model's own key, so the key stays one the game has) with the substitutes; one
            // that cannot be built here is a model this game does not have (below).
            if (known && (key[0] | key[1] | key[2])) {
                creations::Model cm = creations::ensure_model({key[0], key[1], key[2]}, creations::kMkUfo);
                if (cm.key.instance) {
                    key[0] = cm.key.instance; key[1] = cm.key.type; key[2] = cm.key.group;
                    if (creations::content_all_kinds())
                        g_content_checked++;
                } else
                    known = false;
            }
            if (!known) {
                g_unknown_models++;
                bool sub = false;
                if (g_model_fix)
                    sub = local_model(pol, type, key);
                if (!sub && g_zero_key_fix) // (an unknown key too: a ship rather than none, lab 20261108-043549)
                    sub = pirate_model(key);
                if (g_unknown_logged.insert(key[0]).second)
                    H->log(M, SK_INFO, "space: host ship model %08X %s%s", key[0],
                           have_key ? "has parts or paints this game does not have"
                           : zero   ? "is none (a key of zeros, BUG-0723)" : "is not in this game",
                           !g_model_fix ? "" : sub ? ": the mirror takes a local ship's model" : ": no mirror yet");
                if (g_model_fix && !sub)
                    continue;
            }
            void* u = skg::cdecl_call<void*>(a_SpawnUFO, type, &pol, (void*)key);
            if (!u)
                continue;
            m.u = u;
            g_mirror_of[u] = {id, game::object_serial(u)};
            if (m.max_hp > 0.f)
                F<float>(u, kMaxHp) = m.max_hp;
            float pp[3] = {p.x, p.y, p.z}, qq[4] = {q.x, q.y, q.z, q.w};
            vcall<void>((uint8_t*)u + kLoco, 0x44 / 4, (const float*)pp, (const float*)qq); // Teleport
            g_created++;
        }
    }
    bool rx = g_chunk_fix;
    if (rx) { // the removal pass needs every chunk of the cycle, in any order, once
        if (!g_rx.end(r.ok()))
            return;
    } else if (chunk + 1 < chunks)
        return;
    for (auto it = g_mirrors.begin(); it != g_mirrors.end();) {
        if (rx ? !g_rx.seen(it->first) : !g_cycle_ids.count(it->first)) {
            if (void* u = it->second.u) {
                bool ours = live_mirror(it->first, u);
                forget_mirror(it->first, u);
                if (ours) {
                    destroy_mirror(u, true);
                    g_removed++;
                }
            }
            it = g_mirrors.erase(it);
        } else
            ++it;
    }
    // our own NPC ships in the host's place: the host's are the real ones
    void* me = player_ufo();
    uint32_t mine = (spaceext::rivals() && a_PlayerEmpireID) ? skg::cdecl_call<uint32_t>(a_PlayerEmpireID) : 0xFFFFFFFFu;
    uint32_t cur_planet = (g_cur_place.world & 0x40000000u) ? (g_cur_place.world & 0x3FFFFFFFu) : 0;
    // BUG-1645: while leader has 0 mirrored ships yet on our actively raided colony, never wipe our own raid pirates.
    bool protect_own_raid = g_mirrors.empty() && cur_planet != 0 && spaceallies::own_raid_active_on(cur_planet);
    for (void* u : all_ufos()) {
        if (u == me || F<int>(u, kType) == 0 || mirror_id(u) || is_escort_mirror(u))
            continue;
        // the mod's player puppets (Defenders) stay; the game's own Defenders (an empire's system, a
        // colony's) go like the other NPC ships: the host's come as mirrors (BUG-0111: every type 6
        // was kept, and the guest saw each defender twice). coop.fleet typefix 0: the old check
        if (modes::ufo_ident_fix ? (C.puppet_owner && C.puppet_owner(u) >= 0) : F<int>(u, kType) == 6)
            continue;
        if (modes::space_retired(u)) // BUG-0218: a game mission holds it, never freed here
            continue;
        if (g_keep_posse && F<int>(u, kType) == 3) {
            // type 3 is the posse (DestroyNPCUFOs keeps exactly type 3 when keepPosse is set): our
            // own escort, whatever empire its ships came from, not one of the host's NPCs
            g_posse_kept++;
            continue;
        }
        if (protect_own_raid && !IsBadReadPtr(u, 0x808) && F<void*>(u, kMission) != nullptr)
            continue;
        if (mine != 0xFFFFFFFFu && F<uint32_t>(u, kPol) == mine)
            continue; // SP-07: in Space Rivals never destroy the guest's own empire defender/patrol ships
        destroy_mirror(u, false);
        g_local_removed++;
    }
}

// the place's leader is where this game is: the host (0.7.16: Ctx::with_host), or (BUG-1288) the guest leader as this
// game has its latest state (a leader zoomed out to the galaxy or in an editor: its mirrors go, as the host's do)
static bool mirror_here()
{
    if (g_role != squadron_logic::FleetRole::Mirror || !guest_led())
        return C.with_host && C.with_host();
    if (!C.peer_places || !g_cur_place.valid())
        return false;
    for (const auto& p : C.peer_places())
        if (p.id == g_leader)
            return squadron_logic::in_place(p, g_cur_place);
    return false;
}

static bool leader_in_editor()
{
    if (!C.peer_places)
        return false;
    uint8_t ld = (g_role == squadron_logic::FleetRole::Mirror && guest_led()) ? g_leader : squadron_logic::kHostId;
    for (const auto& p : C.peer_places())
        if (p.id == ld)
            return p.has_state && squadron_logic::is_editor_mode(p.mode);
    return false;
}

static void release_all_mirrors_to_ai()
{
    unsigned released = 0;
    g_released_ufo_epoch = spaceext::world_epoch();
    for (auto& [id, m] : g_mirrors)
        if (m.u) {
            bool ours = live_mirror(id, m.u);
            forget_mirror(id, m.u);
            if (ours) {
                F<uint8_t>(m.u, kInvincible) = 0;
                F<uint8_t>(m.u, kAtDest) = 0;
                if (uint32_t ser = game::object_serial(m.u))
                    g_released_ufos.insert(ser);
                released++;
            }
        }
    g_mirrors.clear();
    g_mirror_of.clear();
    g_ship_shots_in.clear();
    g_shot_at_me_until = -100;
    g_hold_mirror = 0xFFFF;
    if (released)
        H->log(M, SK_INFO, "space: leader entered an editor: released %u mirrored ship(s) to local AI", released);
}

struct DeferredMirrorDestroy {
    game::LiveRef ref;
    uint32_t epoch = 0;
    bool explode = false;
};
static std::vector<DeferredMirrorDestroy> g_deferred_destroys;
static bool g_deferred_destroy_scheduled = false;

static bool is_deferred_destroy_ufo(void* u, uint32_t ser)
{
    if (!u || !ser)
        return false;
    for (const auto& d : g_deferred_destroys)
        if (d.ref.p == u && d.ref.serial == ser)
            return true;
    return false;
}

static void flush_deferred_destroys_task(void*)
{
    g_deferred_destroy_scheduled = false;
    auto batch = std::move(g_deferred_destroys);
    g_deferred_destroys.clear();
    uint32_t cur_ep = spaceext::world_epoch();
    if (!in_space() || !cur_ep)
        return;
    for (const auto& d : batch) {
        if (d.epoch != cur_ep)
            continue;
        if (void* u = game::live(d.ref))
            destroy_mirror(u, d.explode);
    }
}

static void defer_destroy_mirror(void* u, bool explode)
{
    if (!u)
        return;
    game::LiveRef ref = game::live_ref(u, kUfoNoun);
    if (!ref)
        return;
    if (ref.serial)
        g_released_ufos.insert(ref.serial); // Keep stripped from SaveGame until deferred destroy completes.
    if (g_deferred_destroys.size() < 256)
        g_deferred_destroys.push_back({ref, spaceext::world_epoch(), explode});
    if (H && !g_deferred_destroy_scheduled) {
        g_deferred_destroy_scheduled = true;
        H->run_outside_frame(flush_deferred_destroys_task, nullptr);
    }
}

static void guest_tick(double now)
{
    bool here = mirror_here();
    for (auto& [id, m] : g_mirrors) {
        if (id == g_hold_mirror)
            continue; // tests: the one frame between the free and this tick, held open
        if (m.u && !live_mirror(id, m.u)) { // freed by the game: spawned again with the next state
            forget_mirror(id, m.u);
            m.u = nullptr;
        }
        if (!m.u)
            continue;
        if (!here || now - m.seen > 3.0)
            continue;
        if (g_war_hits_fix) { // BUG-1032 / BUG-1647: at War with the active fleet leader, its empire's ships are enemies
            uint8_t ld = guest_led() ? g_leader : 0;
            uint32_t mine = a_PlayerEmpireID ? skg::cdecl_call<uint32_t>(a_PlayerEmpireID) : 0xFFFFFFFFu;
            uint32_t want = m.pol == mine && war_with(ld) ? 0xFFFFFFFFu : m.pol;
            if (F<uint32_t>(m.u, kPol) != want)
                F<uint32_t>(m.u, kPol) = want; // cGameData::SetPoliticalID is this store (space_rivalry.cpp)
        }
        net::Vec3 at = m.est.at(now); // moved on with the estimated velocity (fast ships)
        float p[3] = {at.x, at.y, at.z}, q[4] = {m.rot.x, m.rot.y, m.rot.z, m.rot.w};
        vcall<void>((uint8_t*)m.u + kLoco, 0x38 / 4, (const float*)p); // SetPosition
        vcall<void>((uint8_t*)m.u + kLoco, 0x3C / 4, (const float*)q); // SetOrientation
        // the UFO's own controller steers to mNextPosition/mDestination: pin them (BUG-0190: minus the
        // mirror's own offset, with its zoom altitude, as for the puppets, modes::space_pin)
        modes::space_pin(m.u, p, g_mirror_pin_fix);
        auto& nv = F<float[3]>(m.u, kNextVel);
        nv[0] = nv[1] = nv[2] = 0;
        auto& nr = F<float[4]>(m.u, kNextRot);
        for (int i = 0; i < 4; i++)
            nr[i] = q[i];
        F<uint8_t>(m.u, kAtDest) = 1;
        if (m.max_hp > 0.f)
            F<float>(m.u, kMaxHp) = m.max_hp;
        F<float>(m.u, kHp) = m.hp > 0 ? m.hp : 1;
    }
    if (!here && !g_mirrors.empty()) {
        if (leader_in_editor()) {
            // Leader entered a Space editor mid-combat: release mirrored ships cleanly to local AI
            // instead of abruptly deleting the sky (save_strip still keeps released mirrors out of saves).
            release_all_mirrors_to_ai();
        } else { // we left the leader's place: drop the mirrors
            for (auto& [id, m] : g_mirrors)
                if (m.u) {
                    bool ours = live_mirror(id, m.u);
                    forget_mirror(id, m.u);
                    if (ours)
                        defer_destroy_mirror(m.u, false); // Pass 3 (SGA-09): defer RemoveNoun out of Present()
                }
            g_mirrors.clear();
        }
    }
}

// ---------------- BUG-1288: the host's table, the roles ----------------
static std::vector<squadron_logic::PeerPlace> session_peers() // the other players in the session, their places
{
    std::vector<squadron_logic::PeerPlace> out;
    if (!C.sess || !C.peer_places)
        return out;
    auto pls = C.sess->players();
    for (auto p : C.peer_places())
        for (const auto& pl : pls)
            if (pl.id == p.id && p.id != C.sess->my_id()) {
                out.push_back(p);
                break;
            }
    return out;
}

// host: itself and every guest, `capable` from the families its HELLO listed (space 1.3 or newer: BUG-1282's gate)
static std::vector<squadron_logic::PeerPlace> host_peers()
{
    squadron_logic::Place hp = current_place();
    std::vector<squadron_logic::PeerPlace> out{{squadron_logic::kHostId, hp.mode, hp.world, true, true}};
    for (auto p : session_peers()) {
        bool has = false;
        std::vector<net::FamilyRev> fam;
        p.capable = C.sess->peer_families(p.id, has, fam) && wire::space_ufo::supports(has, fam);
        out.push_back(p);
    }
    return out;
}

static bool host_reads_leads() // guest: the host's build names guest leaders (space 1.3 or newer)
{
    bool has = false;
    std::vector<net::FamilyRev> fam;
    return C.sess && C.sess->host_families(has, fam) && wire::space_ufo::supports(has, fam);
}

static void send_leads(const std::vector<squadron_logic::Lead>& rows, const std::vector<squadron_logic::PeerPlace>& peers)
{
    wire::space_ufo::Leads m;
    for (const auto& l : rows)
        m.rows.push_back({l.place.mode, l.place.world, l.leader});
    net::Writer w;
    m.write(w);
    for (const auto& p : peers)
        if (p.id != squadron_logic::kHostId && p.capable) {
            C.sess->send_reliable_to(p.id, net::MSG_UFO_LEAD, w);
            g_leads_tx++;
        }
}

// host, every frame wherever it is (an editor, the galaxy view, another star): the leaders of the places without it;
// told to the capable guests when the announced rows change, and every 2 s while there are any (a rejoin)
static void host_leads_tick(double now)
{
    if (!is_host())
        return;
    auto peers = host_peers();
    squadron_logic::fleet_damage_links(*C.sess, peers);
    // BUG-1647: allow guest fleet leadership in Space Rivals too when Host is not in that place.
    auto next = squadron_logic::step_leads(g_leads, peers, now, g_leader_fix);
    bool changed = !squadron_logic::same_announced(g_leads, next);
    g_leads = std::move(next);
    auto rows = squadron_logic::announced(g_leads);
    if (changed || (!rows.empty() && now - g_leads_sent > 2.0)) {
        if (changed)
            H->log(M, SK_INFO, "space: %u guest-led place(s) (fleet.leader)", (unsigned)rows.size());
        send_leads(rows, peers);
        g_leads_sent = now;
    }
}

static void drop_all_mirrors()
{
    for (auto& [id, m] : g_mirrors)
        if (m.u && live_mirror(id, m.u))
            defer_destroy_mirror(m.u, false); // Pass 3 (SGA-09): defer RemoveNoun out of Present()
    g_mirrors.clear();
    g_mirror_of.clear();
    g_ship_shots_in.clear();
    g_shot_at_me_until = -100;
    g_hold_mirror = 0xFFFF;
}

static void clear_leader_ids()
{
    g_hid.clear();
    g_hid_rev.clear();
    g_ship_shots.clear();
    g_shot_counts.clear();
    g_shot_new = false;
}

static void clear_escort_mirrors(bool destroy, bool defer = false);

// this game's role from the host's table (a guest) and what changes with it (squadron_logic.h step_role: the
// host-led changes of 0.7.16 do nothing here)
static void sync_role()
{
    if (!C.sess || !C.sess->connected())
        return;
    squadron_logic::Place place = current_place();
    g_visit.update(g_cur_place, place, net::now_ms());
    if (!squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other())) {
        if (!g_mirrors.empty())
            drop_all_mirrors();
        clear_leader_ids();
        g_rx.reset();
        g_cycle_ids.clear();
        g_rx_cycle = 0xFFFF;
        clear_escort_mirrors(true, true); // Pass 3 (SGA-09): defer RemoveNoun out of Present()
        g_role = squadron_logic::FleetRole::None;
        g_leader = squadron_logic::kNoLeader;
        g_cur_place = place;
        return;
    }
    bool host_here = is_guest() && C.with_host && C.with_host();
    auto ch = squadron_logic::local_role(is_host(), C.sess->my_id(), place, host_here, g_leader_fix, host_reads_leads(),
                                         g_leads);
    auto tr = squadron_logic::step_role(g_role, g_leader, g_cur_place, ch.role, ch.leader, place);
    if (!tr.changed)
        return;
    // BUG-1769 (SPACE-13): when a Guest Leader enters an editor, sync_role() runs before guest_tick().
    // Release mirrors to local AI instead of destroying them if the previous Guest Leader entered an editor.
    bool release_mirrors = tr.drop_mirrors && !g_mirrors.empty() && g_role == squadron_logic::FleetRole::Mirror &&
                           guest_led() && place == g_cur_place && leader_in_editor();
    if (tr.drop_mirrors || tr.clear_leader || tr.reset_rx) {
        g_handovers++;
        H->log(M, SK_INFO, "space: fleet %s(%d) -> %s(%d) in %08X%s%s", squadron_logic::role_name(g_role),
               g_leader == squadron_logic::kNoLeader ? -1 : (int)g_leader, squadron_logic::role_name(ch.role),
               ch.leader == squadron_logic::kNoLeader ? -1 : (int)ch.leader, (unsigned)place.world,
               release_mirrors ? ", mirrors released" : tr.drop_mirrors ? ", mirrors dropped" : "",
               tr.clear_leader ? ", ship ids new" : "");
    }
    if (release_mirrors)
        release_all_mirrors_to_ai();
    else if (tr.drop_mirrors)
        drop_all_mirrors();
    if (tr.clear_shots)
        g_ship_shots_in.clear();
    if (tr.clear_leader)
        clear_leader_ids();
    if (tr.reset_rx) {
        g_rx.reset();
        g_cycle_ids.clear();
        g_rx_cycle = 0xFFFF;
    }
    g_role = ch.role;
    g_leader = ch.leader;
    g_cur_place = place;
}

// BUG-1645 / BUG-1730 / BUG-1735 / BUG-1736: guest escort fleet (type == 3 posse + Summon Mini-U 0x96531004)
// visual sync over K_ESCORT_STATE (102). Uses game::LiveRef against raw pointer ABA, defers spawn/destroy out
// of Present via run_outside_frame, runs host_design + ensure_model, refreshes kPol on Rivals War transitions,
// suppresses empty heartbeats after one clear, and sends live pose updates unreliably.
struct EscortMirror {
    game::LiveRef ref;
    uint8_t origin = 0;
    uint32_t place = 0;
    net::Vec3 pos;
    net::Quat rot{0, 0, 0, 1};
    double seen = 0;
};
struct PendingEscortItem {
    uint16_t eid = 0;
    uint32_t key[3] = {0, 0, 0};
    net::Vec3 pos;
    net::Quat rot{0, 0, 0, 1};
};
struct PendingEscortBatch {
    uint32_t epoch = 0;
    uint32_t world = 0;
    double rx_at = 0;
    std::vector<PendingEscortItem> items;
};
struct PendingEscortHit {
    uint32_t epoch = 0;
    uint32_t world = 0;
    uint8_t attacker_id = 0;
    uint16_t eid = 0;
    float dmg = 0.f;
    int type = 0;
    float dir[3] = {0.f, 0.f, 1.f};
};
static std::unordered_map<uint32_t, EscortMirror> g_escort_mirrors; // (origin << 16 | local_id) -> mirror
static std::unordered_map<uint32_t, uint16_t> g_own_escort_id;      // BUG-1730: object_serial -> local escort id
static std::unordered_map<uint8_t, PendingEscortBatch> g_pending_escorts;
PLAYER_STATE("squadron.pending_escorts", [](uint8_t id) { g_pending_escorts.erase(id); },
             [](uint8_t id) -> size_t { return g_pending_escorts.count(id); });
static std::vector<PendingEscortHit> g_pending_escort_hits;
static std::unordered_map<uint32_t, double> g_escort_hit_rate;
static bool g_escort_flush_scheduled = false;
static bool g_escort_hit_flush_scheduled = false;
static uint16_t g_next_escort_id = 1;
static double g_escort_last_send = -100;
static bool g_escort_sent_nonempty = false;
static uint32_t g_escort_sent_world = 0;
static constexpr uint8_t kKindEscortState = 102;
static constexpr uint8_t kEscortHitTag = 0xFF;

static void relay_escort_mirror_hit(void* u, void* att_ufo, void* attacker_combat, float dmg, int type, const float* dir)
{
    if (!g_escort_sync_fix || type == 10 || !C.sess || !C.sess->connected() || !is_escort_mirror(u))
        return;
    if (F<int>(u, kState) == 2)
        return;
    auto it = g_escort_mirror_of.find(u);
    if (it == g_escort_mirror_of.end())
        return;
    uint8_t owner = (uint8_t)(it->second.mk >> 16);
    uint16_t eid = (uint16_t)(it->second.mk & 0xFFFFu);
    if (!eid || owner == C.sess->my_id() || !war_with(owner))
        return;
    void* me = player_ufo();
    uint32_t mine = a_PlayerEmpireID ? skg::cdecl_call<uint32_t>(a_PlayerEmpireID) : 0xFFFFFFFFu;
    void* att_gd = att_ufo ? (mirror_id(att_ufo) ? nullptr : att_ufo) : resolve_attacker_gamedata(attacker_combat);
    bool from_me = att_gd && att_gd == me;
    // Pass 3 (SGA-08): Include local type == 3 allied posse UFOs in from_own_emp.
    bool from_own_emp = !from_me && att_gd &&
                        ((mine != 0xFFFFFFFFu && mine != 0 && skg::readable(att_gd, kPol + 4) &&
                          F<uint32_t>(att_gd, kPol) == mine) ||
                         (att_ufo && att_gd == att_ufo && is_local_posse_ufo(att_ufo)));
    if (!from_me && !from_own_emp)
        return;
    dmg = net::sane_damage(dmg, 100000.f);
    if (!(dmg > 0.f))
        return;
    if (from_own_emp) {
        double now = H ? H->time_seconds() : 0.0;
        double& last = g_escort_hit_rate[it->second.mk];
        if (now - last < 0.05)
            return;
        last = now;
        dmg = std::min(dmg, 5000.f);
    }
    squadron_logic::Place pl = current_place();
    if (!pl.valid())
        return;
    net::Writer w;
    w.u32(pl.world);
    w.u8(kEscortHitTag);
    w.u8(owner);
    w.u16(eid);
    w.f32(dmg);
    w.u32((uint32_t)type);
    w.f32(dir && std::isfinite(dir[0]) ? dir[0] : 0.f);
    w.f32(dir && std::isfinite(dir[1]) ? dir[1] : 0.f);
    w.f32(dir && std::isfinite(dir[2]) ? dir[2] : 1.f);
    spaceext::send(kKindEscortState, w);
}

static void apply_pending_escort_hits(void*)
{
    g_escort_hit_flush_scheduled = false;
    auto hits = std::move(g_pending_escort_hits);
    g_pending_escort_hits.clear();
    if (!g_escort_sync_fix || !g_ok || !in_space() || !C.sess || !C.sess->connected() ||
        !squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other()))
        return;
    uint32_t cur_epoch = spaceext::world_epoch();
    squadron_logic::Place pl = current_place();
    if (!pl.valid())
        return;
    auto ufos = all_ufos();
    for (const auto& h : hits) {
        if (h.epoch != cur_epoch || h.world != pl.world || !war_with(h.attacker_id))
            continue;
        uint32_t want_ser = 0;
        for (const auto& [ser, eid] : g_own_escort_id)
            if (eid == h.eid) {
                want_ser = ser;
                break;
            }
        if (!want_ser)
            continue;
        void* target = nullptr;
        for (void* u : ufos)
            if (is_own_posse(u) && F<int>(u, kState) != 2 && game::object_serial(u) == want_ser) {
                target = u;
                break;
            }
        if (!target)
            continue;
        void* pup = C.puppet_of ? C.puppet_of(h.attacker_id) : nullptr;
        if (!modes::space_puppet_ok(pup))
            pup = nullptr;
        callguard::Hold applying(g_applying);
        callguard::Depth ra(spaceext::remote_action_depth());
        o_TakeDamage((uint8_t*)target + kCombat, h.dmg, 0xFFFFFFFFu, h.type, h.dir,
                     pup ? (uint8_t*)pup + kCombat : nullptr);
    }
}

static uint32_t escort_mirror_pol(uint8_t origin, uint32_t mine)
{
    bool war = war_with(origin);
    return spacelogic::rival_puppet_pol(true, spaceext::rivals() || war, war, mine,
                                        spaceallies::mirror_pol_of(origin), 0xFFFFFFFFu);
}

static bool resolve_escort_model(uint8_t origin, uint32_t key[3], bool& pending_out)
{
    pending_out = false;
    bool zero = !(key[0] | key[1] | key[2]);
    if (!zero && g_ship_designs_fix) {
        auto try_player_ufo = [&](uint8_t pid) -> bool {
            creations::Key orig = creations::player_orig(pid, creations::kUfo);
            creations::Key pk = creations::player_key(pid, creations::kUfo);
            if (!pk.instance || !creations::key_known(pk))
                return false;
            if (key[0] != orig.instance && key[0] != pk.instance)
                return false;
            key[0] = pk.instance; key[1] = pk.type; key[2] = pk.group;
            return true;
        };
        bool remapped = try_player_ufo(origin);
        if (!remapped && C.sess) {
            for (const auto& pl : C.sess->players())
                if (pl.id != origin && try_player_ufo(pl.id)) {
                    remapped = true;
                    break;
                }
        }
        if (!remapped) {
            uint32_t grp = key[2] ? key[2] : 0x40656200u;
            uint32_t typ = key[1] ? key[1] : 0x476A98C7u;
            uint32_t lp = creations::local_preview_instance(key[0], grp);
            if (lp && lp != key[0] && creations::key_known({lp, typ, grp})) {
                key[0] = lp; key[1] = typ; key[2] = grp;
                remapped = true;
            }
        }
        if (!remapped && !is_host()) {
            bool pending = false;
            creations::Key hk = creations::host_design({key[0], key[1], key[2]}, creations::kMkUfo, &pending);
            if (pending) {
                pending_out = true;
                return false;
            }
            key[0] = hk.instance; key[1] = hk.type; key[2] = hk.group;
        }
    }
    bool known = !zero && creations::key_known({key[0], key[1], key[2]});
    if (known) {
        creations::Model cm = creations::ensure_model({key[0], key[1], key[2]}, creations::kMkUfo);
        if (cm.key.instance) {
            key[0] = cm.key.instance; key[1] = cm.key.type; key[2] = cm.key.group;
            return true;
        }
        known = false;
    }
    creations::Key pk = creations::player_key(origin, creations::kUfo);
    if (pk.instance && creations::key_known(pk)) {
        creations::Model cm = creations::ensure_model(pk, creations::kMkUfo);
        if (cm.key.instance) {
            key[0] = cm.key.instance; key[1] = cm.key.type; key[2] = cm.key.group;
            return true;
        }
    }
    return pirate_model(key);
}

static void clear_escort_mirrors(bool destroy, bool defer)
{
    if (destroy) {
        for (auto& [k, em] : g_escort_mirrors)
            if (void* u = game::live(em.ref)) {
                if (defer)
                    defer_destroy_mirror(u, false);
                else
                    destroy_mirror(u, false);
            }
    }
    g_escort_mirrors.clear();
    g_escort_mirror_of.clear();
    g_own_escort_id.clear();
    g_pending_escorts.clear();
    g_pending_escort_hits.clear();
    g_escort_hit_rate.clear();
    g_escort_sent_nonempty = false;
    g_escort_sent_world = 0;
}

static void apply_pending_escorts(void*)
{
    g_escort_flush_scheduled = false;
    if (!g_escort_sync_fix || !g_ok || !in_space() || !C.sess || !C.sess->connected() ||
        !squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other())) {
        g_pending_escorts.clear();
        return;
    }
    uint32_t cur_epoch = spaceext::world_epoch();
    squadron_logic::Place pl = current_place();
    auto batches = std::move(g_pending_escorts);
    g_pending_escorts.clear();
    if (!pl.valid())
        return;
    uint32_t mine = a_PlayerEmpireID ? skg::cdecl_call<uint32_t>(a_PlayerEmpireID) : 0xFFFFFFFFu;
    for (auto& [origin, b] : batches) {
        if (origin == C.sess->my_id() || b.epoch != cur_epoch || b.world != pl.world)
            continue;
        std::unordered_set<uint32_t> seen;
        for (auto& item : b.items) {
            uint32_t mk = ((uint32_t)origin << 16) | item.eid;
            seen.insert(mk);
            auto& em = g_escort_mirrors[mk];
            em.origin = origin;
            em.place = b.world;
            em.pos = item.pos;
            em.rot = item.rot;
            em.seen = b.rx_at;
            void* u = game::live(em.ref);
            if (em.ref && !u) {
                forget_escort_mirror(em.ref);
                em.ref = {};
            } else if (em.ref && u && F<int>(u, kState) == 2) {
                // Keep dying mirror in g_escort_mirror_of (and g_released_ufos) until freed so ufo_save_start still strips it.
                if (em.ref.serial)
                    g_released_ufos.insert(em.ref.serial);
                em.ref = {};
                u = nullptr;
            }
            if (!u) {
                uint32_t key[3] = {item.key[0], item.key[1], item.key[2]};
                bool pending_design = false;
                if (!resolve_escort_model(origin, key, pending_design))
                    continue;
                uint32_t epol = escort_mirror_pol(origin, mine);
                u = skg::cdecl_call<void*>(a_SpawnUFO, 6, &epol, (void*)key); // Defender visual mirror (3-arg cdecl)
                if (u) {
                    game::note_created();
                    game::set_object_position(u, item.pos);
                    float pp[3] = {item.pos.x, item.pos.y, item.pos.z};
                    float qq[4] = {item.rot.x, item.rot.y, item.rot.z, item.rot.w};
                    vcall<void>((uint8_t*)u + kLoco, 0x44 / 4, (const float*)pp, (const float*)qq); // Teleport
                    F<uint8_t>(u, kInvincible) = 0;
                    F<uint8_t>(u, kAtDest) = 1;
                    em.ref = game::live_ref(u, kUfoNoun);
                    if (em.ref)
                        g_escort_mirror_of[u] = {em.ref.serial, mk};
                }
            }
        }
        for (auto it = g_escort_mirrors.begin(); it != g_escort_mirrors.end();) {
            if ((it->first >> 16) == origin && !seen.count(it->first)) {
                if (it->second.ref) {
                    void* u = game::live(it->second.ref);
                    forget_escort_mirror(it->second.ref);
                    if (u)
                        destroy_mirror(u, false);
                }
                it = g_escort_mirrors.erase(it);
            } else {
                ++it;
            }
        }
    }
}

// GD-46 (BUG-1814): Cap per-player posse escort count in Space Together (3 for 2p, 2 for 3-4p).
static double g_posse_cap_last = -100.0;
static double g_posse_cap_notice_at = -100.0;
static bool g_posse_cap_queued = false;
static uint32_t g_posse_cap_epoch = 0;

static int current_posse_cap()
{
    if (!C.sess || !C.sess->connected())
        return 0;
    bool riv = spaceext::rivals() || spacerivals::active() || spacerivals::stage_rivals_wanted();
    return squadron_logic::max_posse_per_player(riv, (int)C.sess->players().size());
}

static void enforce_posse_cap_task(void*)
{
    g_posse_cap_queued = false;
    if (!g_ok || !in_space() || !C.sess || !C.sess->connected() || spaceext::world_epoch() != g_posse_cap_epoch)
        return;
    int cap = current_posse_cap();
    if (cap <= 0)
        return;
    std::vector<void*> own;
    for (void* u : all_ufos())
        if (is_own_posse(u) && F<int>(u, kState) != 2)
            own.push_back(u);
    if ((int)own.size() <= cap)
        return;
    std::sort(own.begin(), own.end(),
              [](void* a, void* b) { return game::object_serial(a) < game::object_serial(b); });
    int removed = 0;
    void* ufo_mgr = (a_PlayerUFOGet && a_RemovePolID) ? skg::cdecl_call<void*>(a_PlayerUFOGet) : nullptr;
    for (size_t i = (size_t)cap; i < own.size(); i++) {
        // Pass 2 (#278 #14): Unlink excess posse UFO from cSPSimulatorPlayerUFO::mPosse (+0x70),
        // decrement Mini-U temp cap, and remove its HUD card via RemovePoliticalID(pol, 1) before RemoveNoun.
        if (ufo_mgr && skg::readable(own[i], kPol + 4)) {
            uint32_t pol = F<uint32_t>(own[i], kPol);
            if (pol != 0u && pol != 0xFFFFFFFFu)
                thiscall<void>(a_RemovePolID, ufo_mgr, pol, (uint8_t)1);
        }
        destroy_mirror(own[i], false);
        removed++;
    }
    if (removed > 0 && H) {
        double now = H->time_seconds();
        if (now - g_posse_cap_notice_at >= 30.0) {
            g_posse_cap_notice_at = now;
            spaceext::notice(spaceext::tr("Co-op fleet limit: max ") +
                             std::to_string(cap) +
                             spaceext::tr(" ally ships per player"));
        }
    }
}

static void posse_cap_tick(double now)
{
    if (now - g_posse_cap_last < 1.0 || g_posse_cap_queued || !H)
        return;
    g_posse_cap_last = now;
    int cap = current_posse_cap();
    if (cap <= 0)
        return;
    int count = 0;
    for (void* u : all_ufos())
        if (is_own_posse(u) && F<int>(u, kState) != 2)
            if (++count > cap)
                break;
    if (count > cap) {
        g_posse_cap_epoch = spaceext::world_epoch();
        g_posse_cap_queued = true;
        H->run_outside_frame(enforce_posse_cap_task, nullptr);
    }
}

static void escort_tick(double now)
{
    if (!g_escort_sync_fix || !in_space() || !C.sess || !C.sess->connected())
        return;
    if (!squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other())) {
        clear_escort_mirrors(true, true); // Pass 3 (SGA-09): defer RemoveNoun out of Present()
        return;
    }
    squadron_logic::Place pl = current_place();
    uint32_t cur_w = pl.valid() ? pl.world : 0;
    uint32_t mine = a_PlayerEmpireID ? skg::cdecl_call<uint32_t>(a_PlayerEmpireID) : 0xFFFFFFFFu;
    // Update & prune received guest escort mirrors (LiveRef prevents raw-pointer ABA on unrelated UFOs)
    for (auto it = g_escort_mirrors.begin(); it != g_escort_mirrors.end();) {
        auto& em = it->second;
        void* u = game::live(em.ref);
        if (em.ref && !u) {
            forget_escort_mirror(em.ref);
            em.ref = {};
        }
        if (!cur_w || em.place != cur_w || now - em.seen > 2.5) {
            if (em.ref) {
                forget_escort_mirror(em.ref);
                if (u)
                    defer_destroy_mirror(u, false); // Pass 3 (SGA-09): defer RemoveNoun out of Present()
            }
            it = g_escort_mirrors.erase(it);
            continue;
        }
        if (u) {
            uint32_t want_pol = escort_mirror_pol(em.origin, mine);
            if (F<uint32_t>(u, kPol) != want_pol)
                F<uint32_t>(u, kPol) = want_pol;
            float p[3] = {em.pos.x, em.pos.y, em.pos.z};
            float q[4] = {em.rot.x, em.rot.y, em.rot.z, em.rot.w};
            vcall<void>((uint8_t*)u + kLoco, 0x38 / 4, (const float*)p);
            vcall<void>((uint8_t*)u + kLoco, 0x3C / 4, (const float*)q);
            modes::space_pin(u, p, g_mirror_pin_fix);
            auto& nv = F<float[3]>(u, kNextVel);
            nv[0] = nv[1] = nv[2] = 0;
            F<uint8_t>(u, kAtDest) = 1;
            F<uint8_t>(u, kInvincible) = 0;
        }
        ++it;
    }
    // Prune dead escort mirror entries (e.g. dying mirrors once their death animation finishes and Spore frees them).
    for (auto it = g_escort_mirror_of.begin(); it != g_escort_mirror_of.end();) {
        if (!game::ufo_listed(it->first) || game::object_serial(it->first) != it->second.serial)
            it = g_escort_mirror_of.erase(it);
        else
            ++it;
    }
    if (cur_w != g_escort_sent_world) {
        g_escort_sent_world = cur_w;
        g_escort_sent_nonempty = false;
    }
    // Non-leader guests broadcast their local type==3 posse ships (including Summon Mini-U) when partners are in place
    if (leads_fleet() || !cur_w || now - g_escort_last_send < 0.15)
        return;
    g_escort_last_send = now;
    bool peer_in_place = false;
    if (C.peer_places) {
        for (const auto& p : C.peer_places())
            if (p.id != C.sess->my_id() && squadron_logic::in_place(p, pl)) {
                peer_in_place = true;
                break;
            }
    }
    if (!peer_in_place) {
        g_escort_sent_nonempty = false;
        return;
    }
    int cap = current_posse_cap();
    size_t max_esc = cap > 0 ? (size_t)cap : 8u;
    std::vector<void*> escorts;
    for (void* u : all_ufos())
        if (is_own_posse(u) && F<int>(u, kState) != 2 && escorts.size() < max_esc)
            escorts.push_back(u);
    std::unordered_set<uint32_t> alive_serials;
    for (void* u : escorts)
        if (uint32_t s = game::object_serial(u))
            alive_serials.insert(s);
    for (auto it = g_own_escort_id.begin(); it != g_own_escort_id.end();)
        it = alive_serials.count(it->first) ? std::next(it) : g_own_escort_id.erase(it);
    if (escorts.empty()) {
        if (!g_escort_sent_nonempty)
            return; // BUG-1736: suppress empty escort heartbeats after one clear
        g_escort_sent_nonempty = false;
        net::Writer w;
        w.u32(cur_w);
        w.u8(0);
        spaceext::send(kKindEscortState, w); // one-shot reliable clear
        return;
    }
    g_escort_sent_nonempty = true;
    net::Writer w;
    w.u32(cur_w);
    w.u8((uint8_t)escorts.size());
    for (void* u : escorts) {
        uint32_t ser = game::object_serial(u);
        uint16_t eid = ser ? g_own_escort_id[ser] : 0;
        if (!eid) {
            eid = g_next_escort_id++;
            if (!eid)
                eid = g_next_escort_id++;
            if (ser)
                g_own_escort_id[ser] = eid;
        }
        net::Vec3 p = pos_of(u);
        auto& q = F<float[4]>(u, kRot);
        auto* key = &F<uint32_t>(u, kModel);
        w.u16(eid);
        w.u32(key[0]); w.u32(key[1]); w.u32(key[2]);
        w.f32(p.x); w.f32(p.y); w.f32(p.z);
        w.f32(q[0]); w.f32(q[1]); w.f32(q[2]); w.f32(q[3]);
    }
    spaceext::send_unreliable(kKindEscortState, w); // BUG-1736: unreliable pose updates
}

void on_escort_state(uint8_t origin, net::Reader& r)
{
    if (!g_escort_sync_fix || !g_ok || !in_space() || !C.sess || !C.sess->connected() ||
        origin == C.sess->my_id() || !squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other()))
        return;
    uint32_t world = r.u32();
    uint8_t n = r.u8();
    if (!r.ok() || !world)
        return;
    squadron_logic::Place pl = current_place();
    if (!pl.valid() || pl.world != world)
        return;
    if (n == kEscortHitTag) {
        // BUG-1769 (SPACE-08): War enemy hit on one of our mirrored posse escorts, deferred out of Present.
        uint8_t target_owner = r.u8();
        uint16_t eid = r.u16();
        float dmg = r.f32();
        int type = (int)r.u32();
        float dir[3] = {r.f32(), r.f32(), r.f32()};
        if (!r.ok() || !eid || target_owner != C.sess->my_id() || !war_with(origin) || !(dmg > 0.f) ||
            !std::isfinite(dmg))
            return;
        if (!net::finite3(dir))
            dir[0] = dir[1] = 0.f, dir[2] = 1.f;
        PendingEscortHit h;
        h.epoch = spaceext::world_epoch();
        h.world = world;
        h.attacker_id = origin;
        h.eid = eid;
        h.dmg = net::sane_damage(dmg, 100000.f);
        h.type = type;
        h.dir[0] = dir[0]; h.dir[1] = dir[1]; h.dir[2] = dir[2];
        if (g_pending_escort_hits.size() < 64)
            g_pending_escort_hits.push_back(h);
        if (!g_escort_hit_flush_scheduled && H) {
            g_escort_hit_flush_scheduled = true;
            H->run_outside_frame(apply_pending_escort_hits, nullptr);
        }
        return;
    }
    if (n > 8)
        return;
    PendingEscortBatch batch;
    batch.epoch = spaceext::world_epoch();
    batch.world = world;
    batch.rx_at = H->time_seconds();
    batch.items.reserve(n);
    for (uint8_t i = 0; i < n && r.ok(); i++) {
        PendingEscortItem it;
        it.eid = r.u16();
        it.key[0] = r.u32(); it.key[1] = r.u32(); it.key[2] = r.u32();
        it.pos = {r.f32(), r.f32(), r.f32()};
        it.rot = {r.f32(), r.f32(), r.f32(), r.f32()};
        if (!r.ok() || !net::finite3(&it.pos.x) || !std::isfinite(it.rot.x) || !std::isfinite(it.rot.y) ||
            !std::isfinite(it.rot.z) || !std::isfinite(it.rot.w))
            return;
        batch.items.push_back(it);
    }
    // BUG-1735: defer SpawnUFO / Teleport / destroy_mirror out of Present onto the game's main loop.
    g_pending_escorts[origin] = std::move(batch);
    if (!g_escort_flush_scheduled && H) {
        g_escort_flush_scheduled = true;
        H->run_outside_frame(apply_pending_escorts, nullptr);
    }
}

bool is_mirroring_leader(uint8_t pid)
{
    if (!in_space() || !C.sess || !C.sess->connected() ||
        !squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other()))
        return false;
    if (is_host())
        return false;
    if (g_role == squadron_logic::FleetRole::Mirror && guest_led())
        return g_leader == pid && mirror_here();
    return pid == 0 && C.with_host && C.with_host();
}

// Pass 2 (#320 #3b): Defer guest_state (SpawnUFO / Teleport / RemoveNoun) and guest_fire (FireTool)
// out of D3D9 Present() onto the game's main loop via H->run_outside_frame.
struct PendingGuestState {
    squadron_logic::FleetDelivery fleet{};
    std::vector<uint8_t> body;
};
static std::deque<PendingGuestState> g_pending_guest_states;
static bool g_guest_state_flush_scheduled = false;
static bool g_guest_fire_scheduled = false;
static squadron_logic::FleetDelivery g_guest_fire_fleet{};

static void flush_pending_guest_states(void*)
{
    g_guest_state_flush_scheduled = false;
    auto batch = std::move(g_pending_guest_states);
    g_pending_guest_states.clear();
    if (!g_ok || !in_space() || !player_ufo() || !is_guest() ||
        !squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other()))
        return;
    uint32_t cur_epoch = spaceext::world_epoch();
    sync_role();
    for (auto& item : batch) {
        if (!item.fleet.for_mirror(cur_epoch, g_cur_place, g_role, g_leader, g_visit.serial))
            continue;
        net::Reader body(item.body.data(), item.body.size());
        guest_state(body, item.fleet.leader != squadron_logic::kHostId);
    }
}

static void queue_guest_state(net::Reader& r, uint8_t leader)
{
    if (!H)
        return;
    size_t rem = r.left();
    if (rem == 0 || rem > wire::space_ufo::kMaxStateBody + 64u)
        return;
    PendingGuestState item;
    item.fleet = {spaceext::world_epoch(), g_cur_place, leader, g_visit.serial};
    const uint8_t* cur = r.cur();
    item.body.assign(cur, cur + rem);
    r.skip(rem);
    if (g_pending_guest_states.size() >= 64)
        g_pending_guest_states.pop_front();
    g_pending_guest_states.push_back(std::move(item));
    if (!g_guest_state_flush_scheduled) {
        g_guest_state_flush_scheduled = true;
        H->run_outside_frame(flush_pending_guest_states, nullptr);
    }
}

static void run_guest_fire_task(void*)
{
    g_guest_fire_scheduled = false;
    if (!g_ok || !in_space() || !player_ufo() || !is_guest() ||
        !squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other()))
        return;
    sync_role();
    if (g_guest_fire_fleet.for_mirror(spaceext::world_epoch(), g_cur_place, g_role, g_leader, g_visit.serial) && mirror_here())
        guest_fire(H ? H->time_seconds() : 0.0);
}

void tick(double now)
{
    modes::space_retired_tick(); // BUG-0218 (reads the UFO list only, before it touches a ship)
    if (C.sess && C.sess->connected())
        host_leads_tick(now); // BUG-1288 (the host: in any mode)
    if (!in_space() || !C.sess || !C.sess->connected() || !player_ufo()) {
        if (!in_space()) {
            g_released_ufos.clear();
            g_released_ufo_epoch = 0;
        }
        fx_tools_tick(now);
        return; // (0.7.16: the mirrors and ids stay across an editor; the role changes when this game is back)
    }
    if (!g_released_ufos.empty() && now - g_released_prune_at >= 1.0) {
        g_released_prune_at = now;
        prune_released_ufos(listed_ufos());
    }
    fx_tools_tick(now);
    g_loco_vt = *(void**)((uint8_t*)player_ufo() + kLoco); // BUG-0479 (h_SetScale)
    sync_role();
    if (!squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other()))
        return;
    if (leads_fleet()) {
        leader_tick(now);
        leader_send_shots(now); // BUG-0677
    } else if (is_guest()) {
        guest_tick(now);
        if (mirror_here()) {
            if (!g_ship_shots_in.empty() && !g_guest_fire_scheduled && H) {
                g_guest_fire_fleet = {spaceext::world_epoch(), g_cur_place, g_leader, g_visit.serial};
                g_guest_fire_scheduled = true;
                H->run_outside_frame(run_guest_fire_task, nullptr);
            }
        } else {
            g_ship_shots_in.clear();
        }
    }
    escort_tick(now); // BUG-1645: guest allied escort fleet sync
    posse_cap_tick(now); // GD-46: Space Together per-player posse cap
}

// a partner's hit on one of this game's (the leader's) NPC ships: MSG_UFO_HIT on the host, K_HIT on a guest leader
static void apply_hit(uint8_t from, uint16_t id, float dmg, int t, float dir[3])
{
    auto it = g_hid_rev.find(id);
    if (it == g_hid_rev.end() || !live_leader_ship(id, it->second) || F<int>(it->second, kState) == 2)
        return;
    bool war = war_with(from); // BUG-1032: a guest at War with the host (its shots at the escorts count)
    if (friendly(it->second) && !war) { // BUG-0420: a guest's shot at a ship of the players' own empire (an escort)
        g_friendly_dropped++;
        return;
    }
    if (war && friendly(it->second))
        g_war_hits_in++;
    dmg = net::sane_damage(dmg, 100000.f); // a guest's report: finite and not negative
    // GD-65 (BUG-1869): scale incoming partner hits on our simulated NPC ships on both Host and Guest Leaders
    // (`leads_fleet()`), matching `party_hit()` so all players deal symmetric damage in Guest-led systems.
    if (leads_fleet() && party::percent_now() != 100 && !friendly(it->second))
        dmg = party::player_hits_npc(dmg); // WP-D1 (BUG-1473) / GD-65: a partner's hit on our NPC ship (skip friendly escorts)
    if (!net::finite3(dir))
        dir[0] = dir[1] = dir[2] = 0;
    void* puppet = hit_puppet(from);
    uint32_t mine = skg::cdecl_call<uint32_t>(a_PlayerEmpireID);
    // BUG-1032 / BUG-1730: in Space Rivals never attribute a rival's attack on NPCs to our own empire (`mine`);
    // use their local rival mirror empire ID if known, else 0xFFFFFFFFu (except on pirates whose own pol is -1).
    uint32_t vpol = F<uint32_t>(it->second, kPol);
    uint32_t apol =
        spacelogic::remote_attack_pol(spaceext::rivals(), mine, spaceallies::mirror_pol_of(from), vpol, war);
    {
        callguard::Hold applying(g_applying);
        o_TakeDamage((uint8_t*)it->second + kCombat, dmg, apol, t, dir, puppet ? (uint8_t*)puppet + kCombat : nullptr);
    }
    g_hits_in++;
}

// the leader's NPC ship hit this game's ship there: MSG_UFO_DAMAGE from the host, K_DAMAGE from a guest leader
static void apply_damage(uint8_t leader, float dmg, int t, float dir[3], uint16_t att)
{
    void* me = player_ufo();
    if (!me)
        return;
    // SP-13: sanitize wire damage and direction vector before calling into TakeDamage.
    dmg = net::sane_damage(dmg, 100000.f);
    if (dmg <= 0.f)
        return;
    if (!net::finite3(dir))
        dir[0] = dir[1] = dir[2] = 0;
    auto it = g_mirrors.find(att);
    void* a = hit_attacker(it != g_mirrors.end() ? it->second.u : nullptr);
    if (a && g_ship_identity_fix && mirror_id(a) != att) {
        ++g_att_dropped;
        a = nullptr;
    }
    g_hold_mirror = 0xFFFF;
    // through the hook (g_applying: straight to the game after the own-ship filter): a lethal hit
    // next to a partner only disables the ship (spacecoop rescue). Calling the original here
    // skipped that, and the guest's ship died in real fights with the partner next to it.
    uint32_t apol = a ? F<uint32_t>(a, kPol) : 0xFFFFFFFFu;
    if (war_with(leader)) { // BUG-1032: the host's escort's hit; its empire id is ours in this game (the host's save)
        apol = 0xFFFFFFFFu;
        g_war_damage_in++;
    }
    {
        callguard::Hold applying(g_applying);
        h_TakeDamage((uint8_t*)me + kCombat, dmg, apol, t, dir, a ? (uint8_t*)a + kCombat : nullptr);
    }
    g_damage_in++;
}

// Pass 3 (SGA-09): Defer MSG_UFO_HIT, MSG_UFO_DAMAGE, and MSG_UFO_LEAD K_HIT/K_DAMAGE combat
// application (o_TakeDamage / h_TakeDamage) out of Present() with world_epoch validation.
struct PendingCombatHit {
    squadron_logic::FleetDelivery fleet{};
    uint8_t from = 0;
    uint16_t id = 0;
    float dmg = 0.f;
    int type = 0;
    float dir[3] = {};
};
struct PendingCombatDamage {
    squadron_logic::FleetDelivery fleet{};
    float dmg = 0.f;
    int type = 0;
    float dir[3] = {};
    uint16_t att = 0;
};
static std::vector<PendingCombatHit> g_pending_combat_hits;
static std::vector<PendingCombatDamage> g_pending_combat_damages;
static bool g_combat_flush_scheduled = false;

static void flush_pending_combat_task(void*)
{
    g_combat_flush_scheduled = false;
    auto hits = std::move(g_pending_combat_hits);
    auto dmgs = std::move(g_pending_combat_damages);
    g_pending_combat_hits.clear();
    g_pending_combat_damages.clear();
    if (!g_ok || !in_space() || !C.sess || !C.sess->connected() || !player_ufo() ||
        !squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other()))
        return;
    sync_role(); // The K_LEADS table can change while the outside-frame callback is pending.
    uint32_t cur_ep = spaceext::world_epoch();
    if (leads_fleet()) {
        for (auto& h : hits) {
            if (h.fleet.matches(cur_ep, g_cur_place, g_role, g_leader, g_visit.serial))
                apply_hit(h.from, h.id, h.dmg, h.type, h.dir);
        }
    }
    if (is_guest()) {
        for (auto& d : dmgs) {
            if (d.fleet.for_mirror(cur_ep, g_cur_place, g_role, g_leader, g_visit.serial))
                apply_damage(d.fleet.leader, d.dmg, d.type, d.dir, d.att);
        }
    }
}

static void queue_combat_hit(uint8_t from, uint16_t id, float dmg, int type, const float dir[3])
{
    if (g_pending_combat_hits.size() >= 128)
        g_pending_combat_hits.erase(g_pending_combat_hits.begin());
    squadron_logic::FleetDelivery fleet{spaceext::world_epoch(), g_cur_place, C.sess->my_id(), g_visit.serial};
    g_pending_combat_hits.push_back({fleet, from, id, dmg, type, {dir[0], dir[1], dir[2]}});
    if (H && !g_combat_flush_scheduled) {
        g_combat_flush_scheduled = true;
        H->run_outside_frame(flush_pending_combat_task, nullptr);
    }
}

static void queue_combat_damage(uint8_t leader, float dmg, int type, const float dir[3], uint16_t att)
{
    if (g_pending_combat_damages.size() >= 128)
        g_pending_combat_damages.erase(g_pending_combat_damages.begin());
    squadron_logic::FleetDelivery fleet{spaceext::world_epoch(), g_cur_place, leader, g_visit.serial};
    g_pending_combat_damages.push_back({fleet, dmg, type, {dir[0], dir[1], dir[2]}, att});
    if (H && !g_combat_flush_scheduled) {
        g_combat_flush_scheduled = true;
        H->run_outside_frame(flush_pending_combat_task, nullptr);
    }
}

// BUG-1288, the host: a guest's MSG_UFO_LEAD, checked against the table (a leader of an active row, a follower in that
// place, the victim there; squadron_logic.h can_forward_*) and passed on. Wherever the host is: the guests elsewhere.
static void host_relay(uint8_t from, net::Reader& r)
{
    namespace u = wire::space_ufo;
    uint8_t kind = 0;
    if (!g_leader_fix || from == 0 || !u::peek_kind(r, kind)) {
        g_lead_dropped++;
        return;
    }
    auto peers = host_peers();
    net::Writer w;
    if (kind == u::K_STATE) {
        u::LeadState m;
        if (!m.read(r) || !squadron_logic::can_forward_state(from, m.leader, {m.mode, m.world}, g_leads, peers)) {
            g_lead_dropped++;
            return;
        }
        squadron_logic::Place pl{m.mode, m.world};
        m.write(w);
        for (const auto& p : peers)
            if (squadron_logic::should_forward_state_to(p, pl, from)) {
                C.sess->send_unreliable_to(p.id, net::MSG_UFO_LEAD, w);
                g_lead_relayed++;
            }
    } else if (kind == u::K_HIT) {
        u::LeadHit m;
        if (!m.read(r) || !squadron_logic::can_forward_hit(from, m.leader, {m.mode, m.world}, g_leads, peers)) {
            g_lead_dropped++;
            return;
        }
        m.shooter = from; // who shot is the sender, whatever it wrote
        m.write(w);
        C.sess->send_reliable_to(m.leader, net::MSG_UFO_LEAD, w);
        g_lead_relayed++;
    } else if (kind == u::K_DAMAGE) {
        squadron_logic::RelayedDamage m;
        if (!m.read(r, C.sess) ||
            !squadron_logic::can_forward_damage(from, m.leader, m.victim, {m.mode, m.world}, g_leads, peers)) {
            g_lead_dropped++;
            return;
        }
        m.write(w, extended_fleet(m.victim));
        C.sess->send_reliable_to(m.victim, net::MSG_UFO_LEAD, w);
        g_lead_relayed++;
    } else
        g_lead_dropped++; // (K_LEADS is the host's own)
}

// BUG-1288, a guest: the host's table (in any mode: it is read when this game is in Space again) and the relayed
// state, hits and damage of the place this game is in
static void guest_lead(uint8_t from, net::Reader& r)
{
    namespace u = wire::space_ufo;
    uint8_t kind = 0;
    if (from != 0 || !u::peek_kind(r, kind)) {
        g_lead_dropped++;
        return;
    }
    if (kind == u::K_LEADS) {
        u::Leads m;
        if (!m.read(r)) {
            g_lead_dropped++;
            return;
        }
        g_leads.clear();
        for (const auto& x : m.rows)
            g_leads.push_back({{x.mode, x.world}, x.leader, 2, -1});
        g_leads_rx++;
        return;
    }
    if (!g_leader_fix || !in_space() || !player_ufo() ||
        !squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other())) {
        g_lead_dropped++;
        return;
    }
    sync_role();
    const uint8_t me = C.sess->my_id();
    using squadron_logic::FleetRole;
    if (kind == u::K_STATE) {
        u::LeadState m;
        if (!m.read(r) || g_role != FleetRole::Mirror || g_leader != m.leader || g_cur_place != squadron_logic::Place{m.mode, m.world}) {
            g_lead_dropped++;
            return;
        }
        net::Reader body(m.body.data(), m.body.size());
        queue_guest_state(body, m.leader);
        g_lead_state_rx++;
    } else if (kind == u::K_HIT) {
        u::LeadHit m;
        if (!m.read(r) || g_role != FleetRole::Leader || m.leader != me || g_cur_place != squadron_logic::Place{m.mode, m.world}) {
            g_lead_dropped++;
            return;
        }
        queue_combat_hit(m.shooter, m.ship_id, m.dmg, (int)m.type, m.dir); // Pass 3 (SGA-09)
        g_lead_hits_rx++;
    } else if (kind == u::K_DAMAGE) {
        squadron_logic::RelayedDamage m;
        if (!m.read(r) || g_role != FleetRole::Mirror || g_leader != m.leader || m.victim != me ||
            !m.for_visit(g_visit) || g_cur_place != squadron_logic::Place{m.mode, m.world}) {
            g_lead_dropped++;
            return;
        }
        queue_combat_damage(m.leader, m.dmg, (int)m.type, m.dir, m.attacker); // Pass 3 (SGA-09)
        g_lead_damage_rx++;
    } else
        g_lead_dropped++;
}

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type == net::MSG_UFO_LEAD) { // BUG-1288 (before the Space check: the host relays from anywhere)
        if (is_host())
            host_relay(from, r);
        else if (is_guest())
            guest_lead(from, r);
        return;
    }
    if (!in_space() || !player_ufo() ||
        !squadron_logic::allow_space_fleet_sync(is_host(), own_world::space_other()))
        return;
    if (is_guest() || (type == net::MSG_UFO_HIT && is_host()))
        sync_role(); // Capture the current visit before queuing a hit or a snapshot.
    if (type == net::MSG_UFO_STATE && is_guest()) {
        if (from == squadron_logic::kHostId && squadron_logic::read_host_state(r, g_cur_place))
            queue_guest_state(r, squadron_logic::kHostId);
    } else if (type == net::MSG_UFO_HIT && is_host()) {
        squadron_logic::HostHit m;
        if (m.read(r, g_cur_place))
            queue_combat_hit(from, m.ship, m.damage, m.type, m.dir); // Pass 3 (SGA-09)
    } else if (type == net::MSG_UFO_DAMAGE && is_guest()) {
        squadron_logic::HostDamage m;
        if (from == squadron_logic::kHostId && m.read(r, g_cur_place, g_visit.entered_ms))
            queue_combat_damage(from, m.damage, m.type, m.dir, m.attacker);
    }
}

static std::string status_ships();
void on_session_end(bool defer)
{
    // Pass 3 (SGA-09): Defer mirror/escort/fx-tool teardown out of Present() on in-game session end;
    // run synchronously on EndPath::Unload so FreeLibrary never drops queued cleanup tasks.
    if (!defer) {
        auto batch = std::move(g_deferred_destroys);
        g_deferred_destroys.clear();
        g_deferred_destroy_scheduled = false;
        uint32_t cur_ep = spaceext::world_epoch();
        if (in_space() && cur_ep) {
            for (const auto& d : batch) {
                if (d.epoch == cur_ep)
                    if (void* u = game::live(d.ref))
                        destroy_mirror(u, d.explode);
            }
        }
    }
    for (auto& [id, m] : g_mirrors) {
        if (m.u && live_mirror(id, m.u)) {
            if (defer)
                defer_destroy_mirror(m.u, false);
            else
                destroy_mirror(m.u, false);
        }
    }
    g_mirrors.clear();
    g_mirror_of.clear();
    g_hid.clear();
    g_hid_rev.clear();
    g_ship_shots.clear();    // BUG-0677
    g_shot_counts.clear();   // BUG-1046
    g_ship_shots_in.clear();
    g_hold_mirror = 0xFFFF;
    g_stale_puppet = nullptr;
    modes::space_retired_clear("session end");
    g_cycle_ids.clear();
    g_posse_cap_queued = false;
    g_posse_cap_epoch = 0;
    g_pending_guest_states.clear();
    g_guest_state_flush_scheduled = false;
    g_guest_fire_scheduled = false;
    g_guest_fire_fleet = {};
    g_pending_combat_hits.clear();
    g_pending_combat_damages.clear();
    g_combat_flush_scheduled = false;
    g_rx.reset(); // (its counters stay)
    g_drop_left = 0;
    // BUG-1288: the mirrors of a guest leader went above with the host's, wherever this game is (an editor too: the
    // review of the agy branch); its own ships stay, they are its game's
    g_role = squadron_logic::FleetRole::None;
    g_leader = squadron_logic::kNoLeader;
    g_cur_place = {};
    g_visit = {};
    g_leads.clear();
    g_leads_sent = -100;
    g_seen_models.clear();
    g_unknown_logged.clear();
    clear_escort_mirrors(true, defer);
    clear_fx_tools(true, defer);
}
static void on_world_change()
{
    // BUG-1674: clear raw UFO pointers on genuine world/stage change without calling destroy_mirror
    // (old world objects may already be freed by the game).
    g_mirrors.clear();
    g_mirror_of.clear();
    g_hid.clear();
    g_hid_rev.clear();
    g_ship_shots.clear();
    g_shot_counts.clear();
    g_ship_shots_in.clear();
    g_hold_mirror = 0xFFFF;
    g_stale_puppet = nullptr;
    modes::space_retired_clear("world change");
    g_cycle_ids.clear();
    g_posse_cap_queued = false;
    g_posse_cap_epoch = 0;
    g_pending_guest_states.clear();
    g_guest_state_flush_scheduled = false;
    g_guest_fire_scheduled = false;
    g_guest_fire_fleet = {};
    g_pending_combat_hits.clear();
    g_pending_combat_damages.clear();
    g_combat_flush_scheduled = false;
    g_deferred_destroys.clear();
    g_deferred_destroy_scheduled = false;
    g_rx.reset();
    g_drop_left = 0;
    g_role = squadron_logic::FleetRole::None;
    g_leader = squadron_logic::kNoLeader;
    g_cur_place = {};
    g_released_ufos.clear();
    g_seen_models.clear();
    g_unknown_logged.clear();
    clear_escort_mirrors(false);
    clear_fx_tools(true); // BUG-1736: release cached cSpaceToolData refcounts safely via tool_ok()
}

bool replaying_player_fx() { return g_replaying_player_fx; }
void* puppet_of(uint8_t id) { return C.puppet_of ? C.puppet_of(id) : nullptr; }

void replay_player_fx(uint8_t origin, uint32_t place, uint32_t tool_inst, const float aim[3], int dp, int a5)
{
    if (!g_player_fx_fix || !in_space() || !o_FireTool || !a_ToolMgrGet || !a_ToolLoad || !tool_inst || !aim ||
        !net::finite3(aim))
        return;
    if (!C.my_place || C.my_place().world != place)
        return;
    void* pup = C.puppet_of ? C.puppet_of(origin) : nullptr;
    if (!pup || !live(pup))
        return;
    void* mgr = skg::cdecl_call<void*>(a_ToolMgrGet);
    if (!mgr)
        return;
    uint64_t fkey = squadron_logic::make_fx_tool_key(origin, tool_inst);
    FxToolEntry* entry = nullptr;
    auto it = g_fx_tools.find(fkey);
    if (it != g_fx_tools.end()) {
        if (!tool_ok(it->second.tool)) {
            g_fx_tools.erase(it);
        } else {
            entry = &it->second;
        }
    }
    if (!entry && g_fx_tools.size() < 64) {
        void* tool = nullptr;
        uint32_t key[3] = {tool_inst, 0x00B1B104u, 0x30608F0Bu};
        if (thiscall<uint8_t>(a_ToolLoad, mgr, key, &tool) && tool_ok(tool)) {
            auto& e = g_fx_tools[fkey];
            e.tool = tool;
            entry = &e;
        }
    }
    if (!entry || !tool_ok(entry->tool))
        return;
    uint32_t strat = F<uint32_t>(entry->tool, 0x178);
    if (!spacelogic::is_broadcastable_player_fx_tool(strat, tool_inst))
        return;
    // Pass 2 (#278 P2 #3): Refill cached cSpaceToolData::mCurrentAmmoCount (+0x7C) before firing
    // and pass show = 0 so ammo weapon FX never exhaust and never spam Ui_spg_target_error.
    if (skg::readable(entry->tool, 0x80)) {
        int max_ammo = F<int>(entry->tool, 0x78);
        F<int>(entry->tool, 0x7C) = squadron_logic::fx_tool_refill_ammo(max_ammo);
    }
    double now = H ? H->time_seconds() : 0.0;
    entry->strat = strat;
    entry->last_fired = now;
    entry->active = true;
    if (spacelogic::is_aoe_player_fx_strategy(strat))
        g_replayed_aoe_until = now + 1.5;
    g_player_fx_rx++;
    callguard::Hold fx(g_replaying_player_fx);
    o_FireTool(mgr, entry->tool, (uint8_t*)pup + kLoco, aim, dp, a5, nullptr, 0);
}
// coop_state.h: enum class EndPath { Leave = 0, Unload = 1, Restart = 2, Disconnect = 3 };
LIFECYCLE_HOOK("squadron.session", lifecycle::kSessionEnd, -42,
               [](const lifecycle::Ctx& c) { on_session_end(c.path != 1u); }, true); // C2 (BUG-1141): end_session
LIFECYCLE_HOOK("squadron.world", lifecycle::kWorldChange, -42,
               [](const lifecycle::Ctx& c) {
                   if (c.from_stage >= 0)
                       on_world_change();
               },
               true); // BUG-1674: drop raw UFO/mirror pointers across world loads
SESSION_STATE(
    "squadron.cache", nullptr,
    [] {
        g_released_ufos.clear();
        g_seen_models.clear();
        g_unknown_logged.clear();
    },
    []() -> size_t { return g_released_ufos.size() + g_seen_models.size() + g_unknown_logged.size(); });

std::string status()
{
    char sc[200];
    snprintf(sc, sizeof sc, "space puppet scale: fix=%d sized=%u replaced=%u game=%.3f own=%.3f from=%08X\n",
             g_puppet_scale_fix ? 1 : 0, g_scale_puppet_calls, g_scale_replaced, g_scale_game, g_scale_own,
             (unsigned)g_scale_caller);
    char sh[260];
    snprintf(sh, sizeof sh,
             "space shots: fix=%d seen=%u tx=%u untracked=%u rx=%u fired=%u refused=%u nomirror=%u notool=%u notarget=%u "
             "released=%u hits_dropped=%u nullhits_dropped=%u\n",
             g_shots_fix ? 1 : 0, g_shots_seen, g_shots_tx, g_shots_untracked, g_shots_rx, g_shots_fired, g_shots_refused,
             g_shots_nomirror, g_shots_notool, g_shots_notarget, g_shots_released, g_shot_hits_dropped,
             g_shot_nullhits_dropped);
    char sl[360]; // BUG-1288
    snprintf(sl, sizeof sl,
             "space leader: fix=%d role=%s leader=%d place=%08X leads=%u ships=%u handovers=%u leads_tx=%u leads_rx=%u "
             "state_tx=%u state_rx=%u relayed=%u hits_tx=%u hits_rx=%u dmg_tx=%u dmg_rx=%u dropped=%u\n",
             g_leader_fix ? 1 : 0, squadron_logic::role_name(g_role),
             g_leader == squadron_logic::kNoLeader ? -1 : (int)g_leader, (unsigned)g_cur_place.world,
             (unsigned)squadron_logic::announced(g_leads).size(), (unsigned)g_hid.size(), g_handovers, g_leads_tx,
             g_leads_rx, g_lead_state_tx, g_lead_state_rx, g_lead_relayed, g_lead_hits_tx, g_lead_hits_rx,
             g_lead_damage_tx, g_lead_damage_rx, g_lead_dropped);
    std::string rows;
    for (const auto& l : squadron_logic::announced(g_leads)) {
        char b[80];
        snprintf(b, sizeof b, "space lead %08X %u%s\n", (unsigned)l.place.world, (unsigned)l.leader,
                 l.away_since >= 0 ? " away" : "");
        rows += b;
    }
    return status_ships() + sc + sh + sl + rows;
}

static std::string status_ships()
{
    char b[680];
    if (C.sess && C.sess->role() == net::Role::Host)
        snprintf(b, sizeof b,
                 "space(host): ships=%u hits_in=%u damage_out=%u freed_by_game=%u puppet_shots_blocked=%u "
                 "att_dropped=%u att_freed=%u controller_skips=%u save_stripped=%u/%u friendly_dropped=%u "
                 "war_hits_out=%u war_hits_in=%u\n",
                 (unsigned)g_hid.size(), g_hits_in, g_damage_out, game::g_ufos_freed, g_puppet_shots, g_att_dropped,
                 g_att_freed, g_ctl_skipped, g_ufo_stripped, g_ufo_strip_saves, g_friendly_dropped, g_war_hits_out,
                 g_war_hits_in);
    else
        snprintf(b, sizeof b,
                 "space(guest): mirrors=%u created=%u removed=%u local_removed=%u hits_sent=%u damage_in=%u "
                 "freed_by_game=%u puppet_shots_blocked=%u mirror_hits=%u att_dropped=%u att_freed=%u stale_chunks=%u "
                 "partial_cycles=%u posse_kept=%u unknown_models=%u content_checked=%u controller_skips=%u save_stripped=%u/%u\n",
                 (unsigned)g_mirrors.size(), g_created, g_removed, g_local_removed, g_hits_sent, g_damage_in,
                 game::g_ufos_freed, g_puppet_shots, g_mirror_hits, g_att_dropped, g_att_freed, g_rx.older,
                 g_rx.abandoned, g_posse_kept, g_unknown_models, g_content_checked, g_ctl_skipped, g_ufo_stripped,
                 g_ufo_strip_saves);
    if (!(C.sess && C.sess->role() == net::Role::Host)) { // BUG-0723 / BUG-0724
        size_t n = strlen(b);
        if (n && b[n - 1] == '\n')
            b[--n] = 0;
        snprintf(b + n, sizeof b - n, " zero_keys=%u design_waits=%u designs_used=%u war_damage_in=%u\n", g_zero_keys,
                 g_design_waits, g_designs_used, g_war_damage_in);
    }
    return b;
}

// ---------------- coop.fleet track (BUG-0378) ----------------
// What this game drew of every ship: sampled at the start of the mod's frame, i.e. after the game's
// own update moved the ships and the frame was rendered, before the mod writes any pose. Rows on the
// session clock, so a test compares one game's drawn ship with the other game's own ship at the same
// session time (lag) and at an earlier one (lag taken out: a real offset stays). kind: m = our own
// ship (the truth of this game), p = a partner's puppet, s = a host NPC ship (host: the ship itself,
// guest: its mirror). off = mOffsetFromPosition (+0x740), zoom = mZoomAltitude (+0x768).
// BUG-0388: a puppet's row also has the pose the mod gave it last (sx sy sz: the partner's state as
// sampled, before the game's update), how far that state was extrapolated past the newest snapshot (ex,
// s) and whether it was pinned for the game's update (pin); other rows: their own position, 0, 0.
struct TrackRow {
    float t;
    char kind;
    uint16_t id;
    float x, y, z, ox, oy, oz, zoom;
    float sx, sy, sz, ex;
    uint8_t pin;
};
static std::deque<TrackRow> g_track;
static bool g_track_on;
constexpr size_t kTrackMax = 120000;

static void track_rows(double t, bool clock_ok);
void frame_start(double t, bool clock_ok)
{
    track_rows(t, clock_ok);  // (before the clear: a row tells whether its puppet was pinned)
    modes::space_pin_frame(); // BUG-0378: what was pinned for the game's last update is done
}

static void track_rows(double t, bool clock_ok)
{
    if (!g_track_on || !clock_ok || !in_space() || !C.sess || !C.sess->connected())
        return;
    void* me = player_ufo();
    if (!me)
        return;
    auto row = [&](char kind, uint16_t id, void* u) {
        auto& p = F<float[3]>(u, kPos);
        auto& o = F<float[3]>(u, 0x740);
        float sp[3] = {p[0], p[1], p[2]}, ex = 0;
        bool noted = kind == 'p' && modes::space_drive_note(u, sp, ex);
        g_track.push_back({(float)t, kind, id, p[0], p[1], p[2], o[0], o[1], o[2], F<float>(u, 0x768), sp[0], sp[1], sp[2],
                           ex, (uint8_t)(noted && modes::space_pinned(u))});
    };
    for (void* u : all_ufos()) {
        if (u == me) {
            row('m', C.sess->my_id(), u);
            continue;
        }
        int owner = C.puppet_owner ? C.puppet_owner(u) : -1;
        if (owner >= 0)
            row('p', (uint16_t)owner, u);
        else if (uint16_t id = leads_fleet() ? leader_id(u) : is_guest() ? mirror_id(u) : 0)
            row('s', id, u);
    }
    while (g_track.size() > kTrackMax)
        g_track.pop_front();
}

static std::string track_cmd(const std::vector<std::string>& a)
{
    char b[160];
    if (a.size() >= 2 && (a[1] == "on" || a[1] == "off")) {
        g_track_on = a[1] == "on";
        if (g_track_on)
            g_track.clear();
    } else if (a.size() >= 2 && a[1] == "dump") { // dump [from] [n]: t kind id x y z ox oy oz zoom
        size_t from = a.size() > 2 ? (size_t)atol(a[2].c_str()) : 0, n = a.size() > 3 ? (size_t)atol(a[3].c_str()) : 2000;
        std::string out;
        for (size_t i = from; i < g_track.size() && i < from + n; i++) {
            const auto& r = g_track[i];
            snprintf(b, sizeof b, "%.4f %c %u %.2f %.2f %.2f %.2f %.2f %.2f %.1f %.2f %.2f %.2f %.3f %u\n", r.t, r.kind, r.id,
                     r.x, r.y, r.z, r.ox, r.oy, r.oz, r.zoom, r.sx, r.sy, r.sz, r.ex, (unsigned)r.pin);
            out += b;
        }
        return out;
    }
    snprintf(b, sizeof b, "track %s samples=%u\n", g_track_on ? "on" : "off", (unsigned)g_track.size());
    return b;
}

std::string debug(const std::vector<std::string>& a)
{
    if (!a.empty() && a[0] == "track")
        return track_cmd(a);
    void* me = player_ufo();
    if (!me || !in_space())
        return "not in space";
    // BUG-1973: simulate a recycled address by changing only the mod's cached serial.
    // On the host, deliver a late shot before the next snapshot can retire the old id.
    if (a.size() >= 2 && a[0] == "identity") {
        uint16_t id = (uint16_t)atoi(a[1].c_str());
        bool leader = leads_fleet();
        auto& index = leader ? g_hid : g_mirror_of;
        for (auto& [u, tag] : index) {
            if (tag.id != id || !live(u) || ship_id(index, u) != id)
                continue;
            uint32_t serial = game::object_serial(u);
            float hp = F<float>(u, kHp);
            if (a.size() >= 3 && a[2] == "stale") {
                tag.serial ^= 1;
                if (leader && a.size() >= 4) {
                    float dir[3] = {0, 0, 1};
                    apply_hit((uint8_t)atoi(a[3].c_str()), id, 5.f, 0, dir);
                }
            }
            char b[120];
            snprintf(b, sizeof b, "serial=%u hp=%.2f after=%.2f", serial, hp,
                     live(u) && game::object_serial(u) == serial ? F<float>(u, kHp) : -1.f);
            return b;
        }
        return "no such ship";
    }
    if (!a.empty() && a[0] == "list") {
        std::string out;
        char b[200];
        for (void* u : all_ufos()) {
            net::Vec3 p = pos_of(u);
            int id = leader_id(u);
            if (!id)
                id = mirror_id(u);
            if (!id)
                id = -1;
            // (inv, model, puppet: BUG-0522's save test tells our ships from the game's by them)
            snprintf(b, sizeof b, "  ship #%d %p type=%d pol=%08X hp=%.0f/%.0f%s pos=(%.0f %.0f %.0f) inv=%d model=%08X%s\n",
                     id, u, F<int>(u, kType), F<uint32_t>(u, kPol), F<float>(u, kHp), F<float>(u, kMaxHp),
                     u == me ? " (me)" : "", p.x, p.y, p.z, (int)F<uint8_t>(u, kInvincible), F<uint32_t>(u, kModel),
                     modes::space_puppet_ok(u) ? " puppet" : "");
            out += b;
        }
        return status() + out;
    }
    if (a.size() >= 3 && a[0] == "shoot") { // shoot <id> <dmg>: our ship hits ship #id (through the hook)
        void* t = nullptr;
        uint16_t id = (uint16_t)atoi(a[1].c_str());
        if (is_guest() && !guest_leader()) { // (BUG-1288: a guest leader's own ships are its game's)
            auto it = g_mirrors.find(id);
            t = it == g_mirrors.end() ? nullptr : it->second.u;
        } else {
            auto it = g_hid_rev.find(id);
            t = it == g_hid_rev.end() ? nullptr : it->second;
        }
        if (!t || !(is_guest() && !guest_leader() ? live_mirror(id, t) : live_leader_ship(id, t)))
            return "no such ship";
        float dir[3] = {0, 0, 1};
        h_TakeDamage((uint8_t*)t + kCombat, (float)atof(a[2].c_str()), skg::cdecl_call<uint32_t>(a_PlayerEmpireID), 0,
                     dir, (uint8_t*)me + kCombat);
        return "shot";
    }
    if (a.size() >= 2 && a[0] == "fire") { // tests (BUG-1046, host): ship #id fires its NPC weapon at our ship once
        auto it = g_hid_rev.find((uint16_t)atoi(a[1].c_str()));
        void* u = it == g_hid_rev.end() ? nullptr : it->second;
        if (!leads_fleet() || !u || !live_leader_ship(it->first, u) || !me || !a_ToolMgrGet)
            return "no such ship (the place's leader only)";
        std::string have; // the slots with a weapon (0..5, 255: the combatant's)
        for (uint8_t sl : {(uint8_t)0, (uint8_t)1, (uint8_t)2, (uint8_t)3, (uint8_t)4, (uint8_t)5, (uint8_t)0xFF})
            if (weapon_in(u, sl))
                have += (have.empty() ? "" : ",") + std::to_string(sl);
        void* tool = nullptr;
        if (a.size() >= 3) // fire <id> <slot>
            tool = weapon_in(u, (uint8_t)atoi(a[2].c_str()));
        for (uint8_t sl : {(uint8_t)0, (uint8_t)0xFF, (uint8_t)1, (uint8_t)2, (uint8_t)3, (uint8_t)4})
            if (!tool && a.size() < 3)
                tool = weapon_in(u, sl);
        void* mgr = tool ? skg::cdecl_call<void*>(a_ToolMgrGet) : nullptr;
        if (!mgr)
            return "no weapon (slots " + have + ")";
        net::Vec3 p = pos_of(me);
        float aim[3] = {p.x, p.y, p.z};
        int r = h_FireTool(mgr, tool, (uint8_t*)u + kLoco, aim, -1, 0, (uint8_t*)me + kLoco, 0);
        char b[96];
        snprintf(b, sizeof b, "fired=%d seen=%u slots=%s", r & 0xFF, g_shots_seen, have.c_str());
        return b;
    }
    if (a.size() >= 2 && a[0] == "spawn") { // spawn <type> [own]: a ship without an empire (pirate) next to
        // us, or with our own empire's political id (`own`: type 3 = an escort ship of ours, BUG-0084)
        uint32_t pol = a.size() >= 3 && a[2] == "own" ? skg::cdecl_call<uint32_t>(a_PlayerEmpireID) : 0xFFFFFFFFu;
        void* u = skg::cdecl_call<void*>(a_SpawnUFO, atoi(a[1].c_str()), &pol, (void*)&F<uint32_t>(me, kModel));
        if (!u)
            return "spawn failed";
        net::Vec3 p = pos_of(me);
        float pp[3] = {p.x + 30.f, p.y, p.z + 10.f};
        auto& q = F<float[4]>(me, kRot);
        vcall<void>((uint8_t*)u + kLoco, 0x44 / 4, (const float*)pp, (const float*)q);
        char b[64];
        snprintf(b, sizeof b, "spawned %p type=%d pol=%08X", u, F<int>(u, kType), F<uint32_t>(u, kPol));
        return b;
    }
    if (a.size() >= 3 && a[0] == "hurt") { // host: ship #id hits player <p>'s puppet [with dmg]
        auto it = g_hid_rev.find((uint16_t)atoi(a[1].c_str()));
        void* pup = C.puppet_of ? C.puppet_of((uint8_t)atoi(a[2].c_str())) : nullptr;
        if (it == g_hid_rev.end() || !pup || !live_leader_ship(it->first, it->second) || !live(pup))
            return "no such ship or puppet";
        float dir[3] = {0, 0, 1};
        h_TakeDamage((uint8_t*)pup + kCombat, a.size() > 3 ? (float)atof(a[3].c_str()) : 5.f,
                     F<uint32_t>(it->second, kPol), 0, dir, (uint8_t*)it->second + kCombat);
        return "hit sent";
    }
    if (a.size() >= 2 && a[0] == "fakemodel") { // tests (BUG-0323): 1 = send made-up model instances
        g_fake_zero = a[1] == "zero";              // zero (BUG-0723): send keys of zeros
        if (g_fake_zero)
            return "fakemodel zero";
        g_fake_model = a[1] != "0";                // 2 <hex instance> (BUG-0469): send that model instance
        g_fake_inst = a.size() > 2 ? (uint32_t)strtoul(a[2].c_str(), nullptr, 16) : 0;
        char b[96] = {};
        snprintf(b, sizeof b, "fakemodel %s%s%08X", g_fake_model ? "1" : "0", g_fake_inst ? " instance " : "",
                 g_fake_inst);
        return b;
    }
    if (a.size() >= 2 && a[0] == "chunkfix") { // BUG-0037: 0 = the removal pass on the last chunk (tests)
        g_chunk_fix = a[1] != "0";
        return std::string("chunkfix ") + (g_chunk_fix ? "1" : "0");
    }
    if (a.size() >= 2 && a[0] == "keepposse") { // BUG-0084: 0 = the guest destroys its own escort (tests)
        g_keep_posse = a[1] != "0";
        return std::string("keepposse ") + (g_keep_posse ? "1" : "0");
    }
    if (a.size() >= 3 && a[0] == "drop") { // tests (BUG-0037, host): skip the next n sends of chunk k
        g_drop_chunk = (uint8_t)atoi(a[1].c_str());
        g_drop_left = atoi(a[2].c_str());
        return "dropping";
    }
    if (a.size() >= 2 && (a[0] == "impostor_id" || a[0] == "impostor_mission")) { // tests (BUG-0218)
        void* pup = C.puppet_of ? C.puppet_of((uint8_t)atoi(a[1].c_str())) : nullptr;
        if (a[0] == "impostor_mission" && a.size() >= 4) // impostor_mission <p> 0 <ptr>: a retired ship lets go
            pup = (void*)(uintptr_t)strtoull(a[3].c_str(), nullptr, 16);
        if (!pup)
            return "no puppet";
        std::string r = modes::space_ident_test(pup, a[0], a.size() < 3 || a[2] != "0");
        char b[64];
        snprintf(b, sizeof b, " (%p)", pup);
        return r + b;
    }
    if (a.size() >= 1 && a[0] == "ident") // tests (BUG-0218): the identity counters
        return modes::space_ident_test(nullptr, "", false);
    if (a.size() >= 2 && (a[0] == "puppet" || a[0] == "impostor")) { // tests (BUG-0111): player <p>'s puppet;
        // impostor: make it vulnerable, as a game Defender made at the freed puppet's address is (another
        // model key would do too, but an invalid one costs every mirror of the ship a caught fault)
        void* pup = C.puppet_of ? C.puppet_of((uint8_t)atoi(a[1].c_str())) : nullptr;
        if (!pup || !live(pup))
            return "no puppet";
        if (a[0] == "impostor")
            F<uint8_t>(pup, kInvincible) = 0;
        char b[120];
        snprintf(b, sizeof b, "puppet %p type=%d pol=%08X model=%08X invincible=%d", pup, F<int>(pup, kType),
                 F<uint32_t>(pup, kPol), F<uint32_t>(pup, kModel), (int)F<uint8_t>(pup, kInvincible));
        return b;
    }
    if (a.size() >= 2 && a[0] == "typefix") { // BUG-0111: 0 = any listed Defender is a partner's puppet (tests)
        modes::ufo_ident_fix = a[1] != "0";
        return std::string("typefix ") + (modes::ufo_ident_fix ? "1" : "0");
    }
    if (a.size() >= 2 && a[0] == "hitfix") { // BUG-0054: 0 = the old unchecked attacker (tests)
        g_hit_fix = a[1] != "0";
        return std::string("hitfix ") + (g_hit_fix ? "1" : "0");
    }
    if (a.size() >= 2 && a[0] == "freemirror") { // tests (BUG-0054): free mirror #id as a context switch
        // does, and keep its pointer listed until the next MSG_UFO_DAMAGE (the one-frame window)
        auto it = g_mirrors.find((uint16_t)atoi(a[1].c_str()));
        if (!is_guest() || it == g_mirrors.end() || !it->second.u || !live_mirror(it->first, it->second.u))
            return "no such mirror";
        g_hold_mirror = it->first;
        game::destroy_creature(it->second.u);
        return live(it->second.u) ? "still listed" : "freed";
    }
    if (a.size() >= 2 && a[0] == "freepuppet") { // tests (BUG-0054, host): free player <p>'s puppet; the
        // next MSG_UFO_HIT gets that pointer as its attacker (the frame before drive_puppet notices)
        void* pup = C.puppet_of ? C.puppet_of((uint8_t)atoi(a[1].c_str())) : nullptr;
        if (!is_host() || !pup || !live(pup))
            return "no such puppet";
        g_stale_puppet = pup;
        game::destroy_creature(pup);
        return live(pup) ? "still listed" : "freed";
    }
    return "usage: coop.fleet list | spawn <type> [own] | fire <id> [slot] | shoot <id> <dmg> | hurt <ship id> <player> | hitfix 0|1 | "
           "chunkfix 0|1 | keepposse 0|1 | drop <chunk> <n> | freemirror <id> | freepuppet <player> | "
           "identity <id> [stale [player]]";
}

std::vector<syncdbg::Entry> sync_entries()
{
    std::vector<syncdbg::Entry> v;
    auto rot = [](void* u) {
        auto& r = F<float[4]>(u, kRot);
        return net::Quat{r[0], r[1], r[2], r[3]};
    };
    auto ufos = all_ufos();
    auto live = [&](void* x) { return std::find(ufos.begin(), ufos.end(), x) != ufos.end(); };
    if ((C.sess && C.sess->role() == net::Role::Host) || guest_leader()) { // BUG-1288: a guest leader's ships too
        for (auto& [u, tag] : g_hid)
            if (live(u) && leader_id(u) == tag.id)
                v.push_back({"s" + std::to_string(tag.id), pos_of(u), rot(u)});
    } else {
        for (auto& [id, m] : g_mirrors)
            if (m.u && live(m.u) && mirror_id(m.u) == id)
                v.push_back({"s" + std::to_string(id), pos_of(m.u), rot(m.u)});
    }
    return v;
}

} // namespace squadron
