#include <cstdio>

#include "creations_internal.h"
#include "creations_library.h"
#include "call_guard.h"
#include "captain_logic.h"
#include "cellsync.h"
#include "creature_rivals.h"
#include "gamefixes.h"
#include "i18n.h"
#include "lineage_cells.h"
#include "own_progress.h"
#include "rivals.h"
#include "savestrip.h"
#include "share_logic.h"
#include "space_ext.h"
#include "space_rivals.h"
#include "species_line_core.h"
#include "sui.h"
#include "world_name.h"
#include "modsdk_hooks.h"

namespace coop_core {
uint32_t host_save_known();
} // namespace coop_core

namespace creations {

using skg::cdecl_call;
using skg::thiscall;

const SkHost* H;
SkMod* M; // (creations_captain.cpp and lineage_cells.cpp too)
Ctx C;

const KindInfo kInfo[kKinds] = {
    {"creature", 0x2B978C46, 0x40626200}, // crt
    {"cell", 0x3D97A8E4, 0x40616200},     // cll
    {"ufo", 0x476A98C7, 0x40656200},      // ufo
};
constexpr uint32_t kEditorSavesArea = 0x011AC199u;
constexpr uint32_t kPollinationArea = 0x011AC19Cu; // retail EP1 CaptainProps_Save (0x005BF266) fallback DB
constexpr int kPrioSlotCache = 500; // below EditorSaves (1000): fills missing host species/designs without shadowing local creations
constexpr int kPrioPlayer = 1000, kPrioWorld = 2000; // EditorSaves is 1000; the list is searched highest first
// MSG_CREATION kinds after the player creations (older versions drop kind >= kKinds): a species of
// the host's world for a guest that lacks it (owner 0, id = the crt instance), and a guest's request
// and a species of the host's world that is one of the host's own creations (owner 0, id = the crt
// instance): the guest uses it under a key of its own (see creations.h)
constexpr uint8_t kWorldSpecies = 3, kAskSpecies = 4, kOwnSpecies = 5;
// BUG-0647: a design of the host's own My Creations (a civ vehicle): the guest asks (id = the instance,
// total = the model kind), the host sends the records (kOwnDesign) or says it is not one of its own
// (kDesignNotOwn: a premade, the same everywhere)
constexpr uint8_t kAskDesign = 6, kOwnDesign = 7, kDesignNotOwn = 8;
// (kind 9 was WP-C2's player design of an unreleased 0.7.16 build: the species line carries the designs now,
// MSG_SPECIES_LINE, species_line.h; a kind 9 is dropped as any unknown kind)
// BUG-0017: a guest registers the host's own creations of its world (nest species)
// BUG-0010: a guest asks the host for a species of its world it does not have

// BUG-0278: a guest's own editor (the vote's, docs/re/creations.md#creations-own-editor-save) saves
// its creature into My Creations but leaves the avatar on the world's species: the host's creature
// from before the host's editor (the legless one at the start of the Creature stage). The return
// from that editor took the avatar's key as the guest's own creature (choices.ini), and "Save New"
// keeps the edited creation's key, the host's: the host's package answers for it (priority 2000).
// Either way the guest played the host's legless creature from then on, over every world the host
// sent, and its next editor started from it again. Now only an own creation is taken over, a key
// the host's world owns is never the own one (a pinned one is ignored, an own creation under such
// a key is used under its shared remapped key), and the co-op window offers "the world's own".

uintptr_t a_GetDb, a_OpNew, a_DbCtor, a_RmPtr, a_SetSpecies, a_GetEmpire, a_SetSpacecraft, a_CellPreload,
    a_CreatureModeGet, a_BakeMgrGet;

// ---- own creations (My Creations = EditorSaves.package) ----
std::wstring g_es_path, g_dir; // EditorSaves.package and our folder next to it
static std::vector<Option> g_opts[kKinds];
static dbpf::Package g_es;  // My Creations, read every few seconds
static bool g_es_ok;
static double g_opts_read = -100;
bool g_test_hide_own[kKinds]; // tests (BUG-1476, `coop.creations hideown <kind> on|off`): My Creations of a kind read as empty
Key g_choice[kKinds];  // explicit choice ({} = default)
// BUG-0344: on the host a creature or cell choice holds only in the stage world it was made in (a
// choice from choices.ini of another world swapped the host's just evolved species for an old
// creature, and the shared save then named it: BUG-0341), and an editor's result is the host's own
constexpr uint32_t kNoEpoch = 0xFFFFFFFFu;
static uint32_t g_choice_epoch[kKinds] = {kNoEpoch, kNoEpoch, kNoEpoch}; // stage world of the choice (host)
static uint32_t g_session_host_epoch[kKinds] = {kNoEpoch, kNoEpoch, kNoEpoch}; // BUG-1848: session-only starter reset epoch
static uint32_t choice_epoch_now(int k)
{
    return game::stage_epoch(k == 1 ? modes::kCell : k == 2 ? modes::kSpace : modes::kCreature);
}
bool g_chosen[kKinds]; // the player chose (even "none")
bool g_explicit_none[kKinds]; // player explicitly chose "none / world's own" in this run (do not clobber via kStored)
static uint32_t g_replace_gen[kKinds];  // bumped on editor "Save & Replace" (same instanceId, new content)
static uint32_t g_replace_inst[kKinds]; // original instanceId that was replaced in-place
static bool g_replace_pending[kKinds];  // force apply_own_avatar / apply_own_cell to re-apply after Replace
// BUG-0345: a guest without an explicit choice played the newest creation of its My Creations in any
// world, also in a new world of the host's ("the guest spawns with its previous cell creature"). Now a
// guest's default is its own creation only in a world it already played it in (SporeCoop\worlds.ini:
// [creature] / [cell] <world crc> = <creation>; an own editor's result is recorded there, not as a
// choice); else the world's species, as the host since BUG-0344. A choice in the co-op window holds
// everywhere. Off: the newest own creation in any world (0.7.4).
bool g_guest_world_fix = true;
COOP_FIX("creations.guest_world_species", "BUG-0345", g_guest_world_fix,
         "creations: a guest plays its own creation by default only in a world it played it in (or chose it); else the world's species");
// BUG-0638: a guest's explicit choice (choices.ini) held in every world: a guest that missed the host's
// Cell -> Creature editor (it was in its own Cell editor) played a creature it had chosen in another
// world two days before. Now a guest's chosen creation holds only in a world it is recorded for
// (worlds.ini: the choice records the world it is made in, as playing it does); in another world the
// guest plays its default (this world's record, the host's evolved species, the world's species). An
// explicit "the world's own" still holds everywhere. Off: a choice holds in every world (0.7.9).
static bool g_choice_world_fix = true;
COOP_FIX("creations.choice_world", "BUG-0638", g_choice_world_fix,
         "creations: a guest's chosen own creation holds only in a world it chose or played it in");
// BUG-1289 (WP-S1a of the 0.7.16 late joiners): a guest without an own creature in this world (it joined at Tribe or
// Civ, the host loaded a save of a planet it never played, or it chose in the galaxy menu) played the host's species
// in Tribe and Civ with no way to its own: the co-op window showed the creation row only in Cell, Creature and Space,
// and a choice made outside a world (world 0, the galaxy menu) had no record for the next world, so BUG-0638 dropped
// it there. On: (1) in Tribe and Civ the row shows for such a guest (late_row: while it plays no own creature here
// and for 30 s after a click), its choice is recorded for this world as every in-world choice is; (2) a choice made
// outside a world in this session holds for the first stage world the guest plays in the session and is recorded
// for it (BUG-0638 still drops a choice of another world and a choices.ini entry of an earlier run). Its species line
// follows (species_line.cpp own_creature), so its tribe members and city citizens become its species on every game.
// Off: the row in Cell, Creature and Space only, a galaxy-menu choice dropped by BUG-0638 (0.7.15).
static bool g_late_fix = true;
COOP_FIX("creations.late_species", "BUG-1289", g_late_fix,
         "creations: a guest without an own creature in this world picks one in Tribe and Civ (the co-op window's row); a choice made outside a world holds for the next world it joins");
static bool g_choice_unbound[kKinds];     // chosen outside a world in this session: recorded at the first stage world
static bool g_tier_check_pending[kKinds]; // BUG-1866: new unbound/manual pick awaiting Brain-0 tier check (never worlds.ini reloads)
static double g_late_cycled = -1000;  // the guest's last click on the creature row
static unsigned g_late_bound, g_late_told;
static uint32_t g_late_told_world, g_late_seen_world;
static double g_late_seen_at;
static std::map<std::pair<int, uint32_t>, uint32_t> g_world_rec; // (kind, world) -> creation instance (cache)
static std::set<std::pair<int, uint32_t>> g_world_read;           // read from the file already
std::set<std::tuple<int, uint32_t, uint32_t>> g_own_told;  // notices given (kind, world, creation)
unsigned g_world_records;
bool find_paths();
std::wstring wide(const char* s) { return std::wstring(s, s + strlen(s)); }
uint32_t world_record(int k, uint32_t world)
{
    if (!world || !find_paths())
        return 0;
    auto id = std::make_pair(k, world);
    if (!g_world_read.count(id)) {
        g_world_read.insert(id);
        wchar_t key[16], buf[32] = {};
        swprintf(key, 16, L"%08X", world);
        GetPrivateProfileStringW(wide(kInfo[k].name).c_str(), key, L"", buf, 32, (g_dir + L"\\worlds.ini").c_str());
        if (buf[0])
            g_world_rec[id] = (uint32_t)wcstoul(buf, nullptr, 16);
    }
    auto it = g_world_rec.find(id);
    return it == g_world_rec.end() ? 0 : it->second;
}
void world_record_set(int k, uint32_t world, uint32_t inst)
{
    if (!world || !find_paths() || world_record(k, world) == inst)
        return;
    g_world_rec[{k, world}] = inst;
    wchar_t key[16], val[16];
    swprintf(key, 16, L"%08X", world);
    swprintf(val, 16, L"%08X", inst);
    WritePrivateProfileStringW(wide(kInfo[k].name).c_str(), key, inst ? val : nullptr, (g_dir + L"\\worlds.ini").c_str());
    g_world_records++;
    H->log(M, SK_INFO, "creations: own %s %08X recorded for world %08X (BUG-0345)", kInfo[k].name, inst, world);
}
// BUG-1290 (civ_arrival.cpp): a note of this player per world (worlds.ini [section] <world crc> = value; 0 = none)
uint32_t world_note(const char* section, uint32_t world)
{
    if (!world || !find_paths())
        return 0;
    wchar_t key[16], buf[32] = {};
    swprintf(key, 16, L"%08X", world);
    GetPrivateProfileStringW(wide(section).c_str(), key, L"", buf, 32, (g_dir + L"\\worlds.ini").c_str());
    return buf[0] ? (uint32_t)wcstoul(buf, nullptr, 16) : 0;
}
void world_note_set(const char* section, uint32_t world, uint32_t v)
{
    if (!world || !find_paths())
        return;
    wchar_t key[16], val[16];
    swprintf(key, 16, L"%08X", world);
    swprintf(val, 16, L"%08X", v);
    WritePrivateProfileStringW(wide(section).c_str(), key, v ? val : nullptr, (g_dir + L"\\worlds.ini").c_str());
}
// BUG-0508: a guest that plays the host world's species (no creation of its
// own, no choice) takes the host's new creature in place after the host's editor, as the reloaded
// world gave it before: `g_follow` is the host's new creation, valid in the stage world it came in
// (a load gives the avatar the world's species again). g_seen_own: the own key last seen in a stage
// (in the vote's editor the avatar is not there when the host's bundle comes).
// The host's side (no world after the editor) is BUG-0508 (coop.cpp). Off: the guest's
// avatar keeps the species it had until a world load (0.7.3.6).
static bool g_follow_fix = true;
COOP_FIX("creations.follow_evolution", "BUG-0508", g_follow_fix,
         "creations: a guest that plays the world's species takes the host's evolved one in place");
static Key g_follow[kKinds], g_seen_own[kKinds];
static uint32_t g_follow_epoch[kKinds];
static unsigned g_follows;
// The world's player species (cSpeciesManager +0xA4, a ResourceKey read by PlayerSpecies 0x4DF490 on
// every call): a reloaded world had the host's evolved species there. In place the guest's game gets
// it too: from the host's previous creature to the new one (g_ps_from -> g_ps_to), written in a stage
// frame (not in the vote's editor). Every guest, also one playing its own creature (its world's player
// species is the host's then as well).
static uintptr_t a_SpeciesMgr;
static Key g_ps_from, g_ps_to;
static unsigned g_ps_set;
static uint32_t* player_species_slot()
{
    void* mgr = a_SpeciesMgr ? cdecl_call<void*>(a_SpeciesMgr) : nullptr;
    auto* k = mgr ? (uint32_t*)((uint8_t*)mgr + 0xA4) : nullptr;
    return k && skg::readable(k, 12) ? k : nullptr;
}
// BUG-1057: the request was cleared before the species was looked up: a species this game did not know yet in that
// frame (species_by_key null) lost the write for good and the world kept the host's previous species. Now the
// request stays while the species is unknown, for kPsRetry s (BUG-1057).
constexpr double kPsRetry = 10.0;
static double g_ps_since;
unsigned g_ps_retries, g_ps_lost, g_ps_test_null; // (tests: frames species_by_key is taken as null)
static void player_species_tick()
{
    if (!g_ps_to.instance || game::mode_id() != modes::kCreature || !game::avatar())
        return;
    uint32_t* k = player_species_slot();
    Key to = g_ps_to;
    if (!k || k[0] != g_ps_from.instance || k[1] != to.type || k[2] != to.group) {
        g_ps_to = {};
        return; // a load or another species since
    }
    bool known = game::species_by_key({to.instance, to.type, to.group}) != nullptr;
    if (g_ps_test_null) { // tests (BUG-1057): the species is not known to this game yet
        g_ps_test_null--;
        known = false;
    }
    if (!known) {
        double now = H->time_seconds();
        if (!g_ps_since)
            g_ps_since = now;
        if (now - g_ps_since < kPsRetry) {
            g_ps_retries++;
            return; // (kept: tried again next frame)
        }
        g_ps_to = {};
        g_ps_since = 0;
        g_ps_lost++;
        H->log(M, SK_WARN, "creations: the host's species %08X is not known here: the world's player species stays %08X (BUG-1057)",
               to.instance, g_ps_from.instance);
        return;
    }
    g_ps_to = {};
    g_ps_since = 0;
    k[0] = to.instance;
    g_ps_set++;
    H->log(M, SK_INFO, "creations: the world's player species %08X -> %08X (BUG-0508)", g_ps_from.instance, to.instance);
}

// ---- bundles: a creation with its records ----
static std::map<std::pair<uint8_t, uint8_t>, std::vector<uint8_t>> g_store; // host: (owner, kind) -> bundle
static uint32_t g_sent_id[kKinds];                                             // what we sent of our own
double g_last_check;
static std::map<std::pair<uint8_t, uint8_t>, net::ChunkRx> g_rx;
static unsigned g_rx_dropped; // pieces that did not fit the creation they belong to
struct Applied {
    uint32_t id = 0;
    Key key;  // usable here (remapped instance)
    Key orig; // the owner's own key
    void* db = nullptr;
    std::string name;
    bool unusable = false; // no records and an unknown key: not used here
    bool retry = false;    // failed transiently (e.g. IEffectsManager null or host world package not arrived yet)
    std::vector<uint8_t> pending_data; // saved bundle bytes for retry when retry == true
};
static std::map<std::pair<uint8_t, uint8_t>, Applied> g_applied; // (owner, kind)
static unsigned g_bundles_in, g_bundles_out, g_registered, g_swaps;
static unsigned g_waits_on_disk; // own creations not sent yet: saved by the editor, not in the file yet
static unsigned g_unusable;      // received creations without records whose key this game does not know
static unsigned g_world_swaps;   // a newer version of the host's world creation replaced the older one
static std::string g_last_error;
// world species (want_species): guest asks / registers, host answers
static std::map<uint32_t, double> g_asked;        // guest: crt instance -> when asked
static std::map<uint32_t, void*> g_species_db;    // guest: registered packages of world species
static unsigned g_species_asked, g_species_got, g_species_sent, g_species_missing;
// bidirectional peer world species (kKindPeerSpeciesAsk / kKindPeerSpecies)
static std::map<uint32_t, double> g_peer_species_shared; // instance -> last broadcast time
static std::map<uint32_t, double> g_peer_species_asked;  // instance -> last ask time
static unsigned g_peer_species_tx, g_peer_species_rx, g_peer_species_asks;
// the host's own creations among its world's species (kOwnSpecies)
std::map<uint8_t, std::set<uint32_t>> g_own_sent; // host: guest -> crt instances checked / sent
static std::map<uint32_t, uint32_t> g_remap, g_unmap;   // guest: host instance -> ours, and back
static unsigned g_own_out, g_own_in;
static std::unordered_map<uint64_t, uint32_t> g_line_orig_to_shared; // (group<<32)|orig -> shared (BUG-1622)
static std::map<uint32_t, void*> g_line_pkgs;                         // shared instance -> our line package
static std::vector<void*> g_model_pkgs;                               // ensure_model kPrioModel packages (unmounted at session end)
// Process-lifetime reverse map for session-ephemeral instances (0x7A/0x7B/0x7C/0x7D) -> real non-ephemeral Key.
// Never cleared on session end so a later save after disconnect can still strip any residual ephemeral key.
static std::map<uint32_t, Key> g_ephemeral_orig;
static unsigned g_save_eph_stripped;
constexpr size_t kPartDescCacheMax = 1024;
static std::map<std::pair<uint32_t, uint32_t>, std::vector<uint8_t>> g_part_desc_cache; // (group, id) -> prop bytes

void note_ephemeral_orig(uint32_t eph_inst, const Key& orig)
{
    if (!is_ephemeral_instance(eph_inst) || !orig.instance || is_ephemeral_instance(orig.instance))
        return;
    g_ephemeral_orig[eph_inst] = orig;
}

Key ephemeral_orig(const Key& k)
{
    if (!k.instance || !is_ephemeral_instance(k.instance))
        return {};
    if (auto it = g_ephemeral_orig.find(k.instance); it != g_ephemeral_orig.end()) {
        const Key& o = it->second;
        if (o.instance && !is_ephemeral_instance(o.instance))
            return {o.instance, o.type ? o.type : k.type, o.group ? o.group : k.group};
    }
    if (auto it = g_unmap.find(k.instance);
        it != g_unmap.end() && it->second && !is_ephemeral_instance(it->second)) {
        return {it->second, k.type, k.group};
    }
    for (const auto& [ok, ap] : g_applied) {
        if (!is_local_or_host_owner(ok.first, C.sess ? C.sess->my_id() : 0u, C.sess != nullptr))
            continue;
        if (ap.key.instance == k.instance && ap.orig.instance && !is_ephemeral_instance(ap.orig.instance))
            return {ap.orig.instance, ap.orig.type ? ap.orig.type : k.type, ap.orig.group ? ap.orig.group : k.group};
    }
    return {};
}

// CORE-06: Read a single DBPF record directly from a known package file path (bypassing RM FindRecord,
// which can be shadowed by Host's kPrioWorld=2000 \SporeCoop\ packages).
static bool read_record_from_package_file(const std::wstring& path, const Key& rk, std::vector<uint8_t>& out,
                                          size_t max_bytes = (256u << 10))
{
    out.clear();
    if (path.empty())
        return false;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    std::vector<uint8_t> hdr, idx, raw;
    dbpf::IndexInfo info;
    std::vector<dbpf::Entry> all;
    bool ok = read_file_at(f, 0, 96, hdr) && dbpf::index_info(hdr.data(), hdr.size(), info) && info.size < (64u << 20) &&
              read_file_at(f, info.offset, info.size, idx) && dbpf::parse_index(idx.data(), idx.size(), info, all);
    bool found = false;
    if (ok) {
        for (const auto& e : all) {
            if (e.key.instance == rk.instance && e.key.type == rk.type && e.key.group == rk.group &&
                e.size <= max_bytes && read_file_at(f, e.offset, e.size, raw) && dbpf::decode(e, raw.data(), out) &&
                !out.empty()) {
                found = true;
                break;
            }
        }
    }
    CloseHandle(f);
    return found;
}

static bool package_file_has_creation(const std::wstring& path, const Key& k)
{
    if (path.empty() || !k.instance)
        return false;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    std::vector<uint8_t> hdr, idx;
    dbpf::IndexInfo info;
    std::vector<dbpf::Entry> all;
    bool ok = read_file_at(f, 0, 96, hdr) && dbpf::index_info(hdr.data(), hdr.size(), info) && info.size < (64u << 20) &&
              read_file_at(f, info.offset, info.size, idx) && dbpf::parse_index(idx.data(), idx.size(), info, all);
    bool found = false;
    const uint32_t pg = captain::prop_group(k.group);
    if (ok) {
        for (const auto& e : all) {
            if (e.key.instance != k.instance)
                continue;
            const bool model_match =
                (e.key.group == k.group && (e.key.type == kBem || e.key.type == k.type || e.key.type == kMeta));
            const bool prop_match = (e.key.type == captain::kPropType && e.key.group == pg);
            if (model_match || prop_match) {
                found = true;
                break;
            }
        }
    }
    CloseHandle(f);
    return found;
}

// CORE-06: Locate the real owning database (EditorSaves 0x011AC199 or Pollination 0x011AC19C) for a local
// creation directly, without calling RM FindRecord (which hits Host's kPrioWorld=2000 \SporeCoop\ package).
void* find_own_creation_db(const Key& real)
{
    if (!real.instance || !a_GetDb)
        return nullptr;
    const uint32_t pg = captain::prop_group(real.group);
    if (void* es_db = cdecl_call<void*>(a_GetDb, kEditorSavesArea)) {
        if (g_es_ok &&
            (g_es.find({real.instance, kBem, real.group}) || g_es.find({real.instance, real.type, real.group}) ||
             g_es.find({real.instance, kMeta, real.group}) || g_es.find({real.instance, captain::kPropType, pg})))
            return es_db;
        std::wstring es_path;
        if (file_location(es_db, es_path) && package_file_has_creation(es_path, real))
            return es_db;
    }
    if (void* pol_db = cdecl_call<void*>(a_GetDb, kPollinationArea)) {
        std::wstring pol_path;
        if (file_location(pol_db, pol_path) && package_file_has_creation(pol_path, real))
            return pol_db;
    }
    return nullptr;
}

void invalidate_editor_saves_cache() { g_opts_read = -100; }

// CORE-06: Read a local creature/captain's .prop record ({instance, 0x00B1B104, prop_group}) directly from
// EditorSaves.package on disk FIRST (never stale 10 s g_es RAM cache, never Host's \SporeCoop\ packages),
// falling back to g_es only if the EditorSaves file location cannot be queried, then Pollination.package,
// and strip kPropNewer.
bool read_own_captain_prop(const Key& real, std::vector<uint8_t>& clean_out)
{
    clean_out.clear();
    if (!real.instance || !captain::is_creature(real.type, real.group))
        return false;
    const Key pk{real.instance, captain::kPropType, captain::prop_group(real.group)};
    std::vector<uint8_t> raw;
    bool es_loc_ok = false;
    if (a_GetDb) {
        if (void* es_db = cdecl_call<void*>(a_GetDb, kEditorSavesArea)) {
            std::wstring es_path;
            if (file_location(es_db, es_path)) {
                es_loc_ok = true;
                read_record_from_package_file(es_path, pk, raw);
            }
        }
    }
    if (raw.empty() && !es_loc_ok && !g_es_path.empty()) {
        es_loc_ok = true;
        read_record_from_package_file(g_es_path, pk, raw);
    }
    if (raw.empty() && !es_loc_ok && g_es_ok) {
        if (const dbpf::Entry* pe = g_es.find(pk); pe && pe->size <= (256u << 10))
            g_es.read(*pe, raw);
    }
    if (raw.empty() && a_GetDb) {
        if (void* pol_db = cdecl_call<void*>(a_GetDb, kPollinationArea)) {
            std::wstring pol_path;
            if (file_location(pol_db, pol_path))
                read_record_from_package_file(pol_path, pk, raw);
        }
    }
    if (raw.empty())
        return false;
    return captain::strip_prop(raw, captain::kPropNewer, clean_out) && !clean_out.empty();
}

// Patch big-endian self-instance ID at +0x14..+0x17 of pollen_metadata (0x030BDEE3) when remapping an instance.
static void patch_meta_instance(dbpf::Record& r, uint32_t from_inst, uint32_t to_inst)
{
    uint8_t* d = r.data.data();
    if (r.key.type == kMeta && r.data.size() >= 0x18 &&
        ((uint32_t)d[0x14] << 24 | d[0x15] << 16 | d[0x16] << 8 | d[0x17]) == from_inst) {
        for (int i = 0; i < 4; i++)
            d[0x14 + i] = (uint8_t)(to_inst >> (24 - 8 * i));
    }
}

// ---- helpers ----
uint32_t fnv(const void* p, size_t n, uint32_t h)
{
    for (size_t i = 0; i < n; i++)
        h = (h * 0x1000193) ^ ((const uint8_t*)p)[i];
    return h;
}

// BUG-1423 (CORE-11 of the 0.7.15.5 audit): the size was not checked before the buffer was made. GetFileSizeEx's
// result was ignored and the whole file size allocated (out.resize) before the 256 MB limit was looked at: a My
// Creations file of several hundred MB (heavy Sporepedia use) was zero-filled in the 32-bit game for nothing, or threw
// std::bad_alloc where no such block was free (unhandled: the game ended). Now a failed size or one above the limit is
// refused before anything is allocated, said once per size in the log. Off (`coop.fix creations.size_first off`): the
// allocation first (0.7.16).
static bool g_size_first_fix = true;
COOP_FIX("creations.size_first", "BUG-1423", g_size_first_fix,
         "creations: a My Creations file above 256 MB (or of no known size) is refused before its size is allocated (bad_alloc in the 32-bit game)");
constexpr LONGLONG kMaxReadBytes = 256 << 20;
static LONGLONG g_refused_size = -1; // the size last said in the log

static bool read_file(const std::wstring& path, std::vector<uint8_t>& out)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz{};
    bool sized = GetFileSizeEx(f, &sz) != 0;
    if (g_size_first_fix && (!sized || sz.QuadPart < 0 || sz.QuadPart >= kMaxReadBytes)) {
        LONGLONG s = sized ? sz.QuadPart : -2;
        if (s != g_refused_size)
            H->log(M, SK_WARN, "creations: %s is %s: not read, own creations are off (BUG-1423)",
                   slotfs::narrow(path).c_str(),
                   sized ? (std::to_string(s >> 20) + " MB, above the 256 MB the mod reads").c_str() : "of no known size");
        g_refused_size = s;
        CloseHandle(f);
        out.clear();
        return false;
    }
    out.resize((size_t)sz.QuadPart);
    DWORD rd = 0;
    bool ok = sz.QuadPart < (256 << 20) && ReadFile(f, out.data(), (DWORD)out.size(), &rd, nullptr) && rd == out.size();
    CloseHandle(f);
    return ok;
}

static bool write_file(const std::wstring& path, const std::vector<uint8_t>& data)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD wr = 0;
    bool ok = WriteFile(f, data.data(), (DWORD)data.size(), &wr, nullptr) && wr == data.size();
    CloseHandle(f);
    return ok;
}

std::string hex(uint32_t v)
{
    char b[16];
    snprintf(b, sizeof b, "%08X", v);
    return b;
}

// where My Creations live: the game's EditorSaves database location
bool find_paths()
{
    if (!g_es_path.empty())
        return true;
    void* db = a_GetDb ? cdecl_call<void*>(a_GetDb, kEditorSavesArea) : nullptr;
    if (!db)
        return false;
    const wchar_t* loc = vcall<const wchar_t*>(db, 0x28 / 4); // GetLocation
    if (!loc || IsBadReadPtr(loc, 8) || !(loc[1] == L':' || loc[0] == L'\\'))
        return false;
    std::wstring p = loc;
    if (p.size() < 10 || p.size() > 1000)
        return false;
    g_es_path = p;
    g_dir = p.substr(0, p.find_last_of(L"\\/")) + L"\\SporeCoop";
    CreateDirectoryW(g_dir.c_str(), nullptr);
    // the choices belong to this profile (creation ids are per profile): SporeCoop\choices.ini
    for (int k = 0; k < kKinds; k++) {
        wchar_t buf[32] = {};
        GetPrivateProfileStringW(L"creations", std::wstring(kInfo[k].name, kInfo[k].name + strlen(kInfo[k].name)).c_str(),
                                 L"-", buf, 32, (g_dir + L"\\choices.ini").c_str());
        if (buf[0] != L'-') {
            g_chosen[k] = true;
            uint32_t inst = (uint32_t)wcstoul(buf, nullptr, 16);
            g_choice[k] = inst ? Key{inst, kInfo[k].type, kInfo[k].group} : Key{};
        }
    }
    // UTF-8, not %ls: the C library converts %ls in the "C" locale and cut the line at the first
    // letter that is not ASCII (a Cyrillic Windows user name, BUG-0164)
    H->log(M, SK_INFO, "creations: My Creations %s", slotfs::narrow(g_es_path).c_str());
    return true;
}

static bool load_editor_saves(dbpf::Package& pk)
{
    std::vector<uint8_t> f;
    return find_paths() && read_file(g_es_path, f) && pk.load(f);
}

static void refresh_options(double now)
{
    if (now - g_opts_read < 10)
        return;
    g_opts_read = now;
    g_es_ok = load_editor_saves(g_es);
    if (!g_es_ok)
        return;
    const dbpf::Package& pk = g_es;
    for (int k = 0; k < kKinds; k++) {
        g_opts[k].clear();
        for (auto& e : pk.entries()) {
            if (e.key.type != kBem || e.key.group != kInfo[k].group)
                continue;
            Option o;
            o.key = {e.key.instance, kInfo[k].type, kInfo[k].group};
            std::vector<uint8_t> m;
            std::string author;
            if (const dbpf::Entry* me = pk.find({e.key.instance, kMeta, e.key.group}))
                if (pk.read(*me, m))
                    dbpf::metadata_names(m, author, o.name);
            if (o.name.empty())
                o.name = hex(o.key.instance);
            g_opts[k].push_back(o);
        }
        // creation ids are handed out in order: the highest is the newest
        std::sort(g_opts[k].begin(), g_opts[k].end(),
                  [](const Option& a, const Option& b) { return a.key.instance > b.key.instance; });
        if (g_test_hide_own[k])
            g_opts[k].clear(); // tests: as an empty test profile
    }
}

bool is_host() { return C.sess && C.sess->role() == net::Role::Host && C.sess->connected(); }

static uint8_t* cell_S()
{
    uint8_t* g = game::mode_id() == modes::kCell ? modes::cell_game() : nullptr;
    return g ? *(uint8_t**)(g + 0x5190) : nullptr; // cCellSerializableData
}

static Key cell_key()
{
    uint8_t* s = cell_S();
    if (!s)
        return {};
    auto* k = (uint32_t*)(s + 0x10); // the player's cell model
    return {k[0], k[1], k[2]};
}

static uint8_t* player_empire()
{
    uint8_t* emp = game::mode_id() == modes::kSpace && a_GetEmpire ? cdecl_call<uint8_t*>(a_GetEmpire) : nullptr;
    return emp && skg::readable(emp + 0xB8, 12) ? emp : nullptr;
}

static Key ufo_key()
{
    uint8_t* emp = player_empire();
    if (!emp)
        return {};
    auto* k = (uint32_t*)(emp + 0xB8); // cEmpire::mUFOKey
    return {k[0], k[1], k[2]};
}

// a key some registered database has (RM FindRecord)
bool key_exists(const Key& k)
{
    void* rm = a_RmPtr ? *(void**)a_RmPtr : nullptr;
    uint32_t key[3] = {k.instance, k.type, k.group}, real[3] = {};
    return rm && vcall<void*>(rm, 0x30 / 4, (const uint32_t*)key, real, (void*)nullptr) != nullptr;
}

bool key_known(const Key& k) { return key_exists(k); }

std::string creation_name(const Key& k)
{
    if (!k.instance)
        return {};
    static std::map<std::pair<uint32_t, uint32_t>, std::string> s_names;
    auto ck = std::make_pair(k.instance, k.group);
    if (auto it = s_names.find(ck); it != s_names.end())
        return it->second;
    std::string out;
    std::vector<dbpf::Record> recs;
    records_from_game({k.instance, kMeta, k.group}, recs);
    for (const auto& r : recs) {
        if (r.key.type != kMeta || r.data.empty())
            continue;
        std::string author, name;
        if (dbpf::metadata_names(r.data, author, name) && !name.empty()) {
            out = std::move(name);
            break;
        }
        if (species::extract_metadata_name(r.data.data(), r.data.size(), author, name) && !name.empty()) {
            out = std::move(name);
            break;
        }
    }
    if (s_names.size() > 512)
        s_names.clear();
    s_names[ck] = out;
    return out;
}

// ---- BUG-0341: creatures with parts of a pack this game does not have ----
// A Steam player without the "Creepy & Cute" parts pack crashed at 0x441F3B (a model bake with a
// null property list) on every load of a host world whose creature had one of its parts, and on the
// host's puppet built from it. Such a creation is not registered here (its puppet falls back as for
// an unknown creation), and a world that needs one is not loaded (world.cpp asks
// world_missing_parts): the player gets a message instead of a crash.
// BUG-0452: the same for every part id of every creature, cell and UFO model that reaches this game,
// not only the hard-coded Creepy & Cute list. A species of the host's world with a part of another
// parts pack (or of a mod) crashed a guest at the same 0x41F3B: the bake found no property list for
// the id. Each such id is logged; a part this game lacks is shown as a base game part (Creepy &
// Cute's table first) or, when no substitute of the right length is known, the creation is refused
// and the game's fallback shows instead.
// BUG-0469: the same check for every model the mod makes this game build from a key it did not make
// itself (a civ mirror vehicle, a building of a city, a host ship): the key AND every part / paint it
// names, with a substitute in a copy of the model's records or a refusal (docs/re/creations.md
// #creations-content-all-kinds). Off (`coop.fix content.all_kinds off`): 0.7.3.5, these call sites
// pass the key as they get it.
static bool g_all_kinds_fix = true;
COOP_FIX("content.all_kinds", "BUG-0469", g_all_kinds_fix, "civ, space: every model the mod makes the game build (a mirror vehicle, a building, a host ship) is checked with its parts and paints, not only its key");
constexpr uint32_t kCellPartGroup = 0x40616000, kUfoPartGroup = 0x40646000; // parts of a cell / UFO model
static int g_have_cc = -1; // this game has the Creepy & Cute parts (-1: not asked yet)
unsigned g_parts_refused, g_parts_fallback, g_paints_fallback, g_unknown_logged;
static std::map<uint32_t, std::string> g_world_missing; // the host's world creatures this game cannot build
// key_exists is an RM lookup: the packs are mounted for the session, so an id's answer does not change
std::map<std::pair<uint32_t, uint32_t>, bool> g_key_cache; // part id + group -> this game has it

const ModelInfo kModelInfo[kMkKinds] = {
    {kMkCreature, "creature", 0x2B978C46, 0x40626200, kPartGroup, true},
    {kMkCell, "cell", 0x3D97A8E4, 0x40616200, kCellPartGroup, false},
    {kMkUfo, "ufo", 0x476A98C7, 0x40656200, kUfoPartGroup, true},
    {kMkVehicle, "vehicle", 0x24682294, 0x40646200, kUfoPartGroup, true},
    {kMkBuilding, "building", 0x2399BE55, 0x40636200, 0x40636000, true},
};

static ModelKind mk_of(Kind k) { return k == kCell ? kMkCell : k == kUfo ? kMkUfo : kMkCreature; }

// the part property group of a model kind
uint32_t part_group(ModelKind k) { return kModelInfo[k].parts; }
// whether the kind's model header names the three paint effect dwords (creature and the kinds whose
// models are built from the same bem template)
static bool kind_paints(ModelKind k) { return kModelInfo[k].paints; }

// ---- part ids of a model (all kinds: decoded via exact .bem ReadRLE/WriteRLE, P0-24) ----

// P0-24: decode the .bem file via exact Spore ReadRLE (16-byte raw header + 2048-byte chunk framing +
// persistent fill) and enumerate every EditorBlock (0x1D8 bytes) whose mBlockID[0] matches `group`.
// `at` holds the block index (safe = true because substitution re-encodes the decoded .bem with WriteRLE).
std::vector<PartRef> model_part_refs(const std::vector<uint8_t>& m, uint32_t group)
{
    std::vector<PartRef> out;
    model_paint::BemModel bem;
    if (!model_paint::decode_bem(m, bem))
        return out;
    for (const auto& bp : model_paint::bem_parts(bem, group))
        out.push_back({bp.id, bp.block_idx, 4, true});
    return out;
}

bool have_creepy_cute()
{
    if (g_have_cc < 0 && a_RmPtr && *(void**)a_RmPtr) {
        g_have_cc = key_exists({kCreepyCuteParts[0], kPartProp, kPartGroup}) ? 1 : 0;
        H->log(M, SK_INFO, "creations: content: Creepy & Cute parts pack %s", g_have_cc ? "present" : "NOT present");
    }
    return g_have_cc != 0;
}

// the part ids a creature model (bem record) names, for the tests and the support trace
std::vector<uint32_t> model_parts(const std::vector<uint8_t>& m)
{
    std::vector<uint32_t> out;
    for (auto& ref : model_part_refs(m, kPartGroup))
        out.push_back(ref.id);
    return out;
}

bool is_cc_part(uint32_t id)
{
    return std::binary_search(std::begin(kCreepyCuteParts), std::end(kCreepyCuteParts), id);
}

// whether this game has the part (cached: key_exists is an RM lookup)
// tests (K2b, BUG-0725 / BUG-0726 / BUG-0728): `coop.creations lack <hex id>` makes the mod treat a part this game has
// as one it lacks (the checks, the substitutes and the lookalike search), so one lab lane can play a guest without a
// pack: both games of a lane share one install. Never set outside the tests.
std::set<uint32_t> g_lacked;
bool g_objmodels_scan; // tests: objmodels scan
bool part_known(uint32_t id, uint32_t group)
{
    if (!g_lacked.empty() && g_lacked.count(id))
        return false;
    auto k = std::make_pair(id, group);
    auto it = g_key_cache.find(k);
    if (it != g_key_cache.end())
        return it->second;
    bool have = key_exists({id, kPartProp, group});
    g_key_cache[k] = have;
    return have;
}

void clear_negative_key_cache()
{
    for (auto it = g_key_cache.begin(); it != g_key_cache.end();) {
        if (!it->second)
            it = g_key_cache.erase(it);
        else
            ++it;
    }
    if (g_have_cc == 0)
        g_have_cc = -1;
}

// the base game part written in place of a part this game does not have and whose kind is not known
// here (content_packs.h kBasePartFallbacks), for an id of `fe` 0xFE bytes; 0: none
static uint32_t part_fallback(ModelKind k, int fe)
{
    uint32_t group = part_group(k);
    for (auto& f : kBasePartFallbacks)
        if (f.kind == (uint8_t)k && f.fe == fe && part_known(f.base, group))
            return f.base;
    for (auto& f : kBasePartFallbacks)
        if (f.kind == (uint8_t)k && part_known(f.base, group))
            return f.base;
    return 0;
}

// ---- BUG-0559: a part this game lacks shown as the most similar part it has ----
// The fixed tables above were made from one install (GOG 2024) for one pack, and a part of another pack
// became one fixed detail whatever it was (a mouth, a foot). Now the sending game adds the description
// of each part its creation uses (the part's own property list: role, abilities, cost, size; the group
// kPartDescGroup, which no game resource has) and the receiving game picks, among the parts IT has
// (every part prop of the packages registered with its resource manager), the one of the same role
// with the nearest abilities and size (net/partprops). docs/re/creations.md#creations-lookalike.
// (kPartDescGroup 0x7C0DE5C1: creations_internal.h)
constexpr size_t kMaxDescBytes = 256u << 10;      // per bundle
// BUG-0725 (class BUG-0424): the lookalike above ran only for the bundles of a player's creature, cell and UFO: the
// host's vehicle, building and ship designs (BUG-0647 / BUG-0670 / BUG-0724) went out without the descriptions of
// their parts (add_part_descs knew the three creation types only), the guest dropped what came (apply_own_design),
// and ensure_model substituted without any: a part the guest lacked became one fixed base game part of that kind
// (kBasePartFallbacks), whatever it was. Now every bundle carries its parts' descriptions, every received
// description is kept for the session (g_rx_descs, by part id) and ensure_model, the one check of every model the
// mod makes this game build, picks the most similar part from them. `coop.fix content.design_lookalike off`: the
// fixed fallback for the designs (0.7.10).
static bool g_design_descs_fix = true;
COOP_FIX("content.design_lookalike", "BUG-0725", g_design_descs_fix, "creations: a part a host's vehicle, building or ship design names and this game lacks is shown as the most similar part this game has (the design's part descriptions go with it), not as one fixed part");
std::map<uint32_t, std::vector<uint8_t>> g_rx_descs; // part id -> its sender's description (this session)
static size_t g_rx_descs_bytes = 0;                  // BUG-1746: total bytes stored in g_rx_descs
constexpr size_t kMaxPartDescEntry = 16384u;         // BUG-1746: matches sender cap at add_part_descs
constexpr size_t kMaxRxDescBytes = 4u << 20;         // BUG-1746: 4 MiB total cap per session
// BUG-0726: a model with a part this game lacks was refused for a caller that cannot pass another key to the game
// (a building: cCity::SetBuildingModel reads the civ's design key itself) and the host's building was left out of
// the guest's city. Since BUG-0469 (review) the copy with the substitutes answers the model's OWN key (above every
// package of the game), so such a caller builds the copy too (BUG-0726).

// the part prop entries (type kPartProp, the 4 part groups) of one package file of this game, read once
struct PartFile {
    std::wstring path;
    std::vector<dbpf::Entry> parts;
    bool ok = false;
};
static std::map<std::wstring, PartFile> g_part_files;
static std::map<uint32_t, std::vector<partprops::Part>> g_catalogue; // part group -> the parts this game has
std::map<std::pair<uint32_t, uint32_t>, uint32_t> g_lookalike; // (group, id) -> chosen (0: none)
static unsigned g_lookalikes, g_desc_out, g_desc_in;
static double g_catalogue_ms;

static bool is_part_group(uint32_t g)
{
    return g == kPartGroup || g == kOutfitPartGroup || g == kCellPartGroup || g == kUfoPartGroup || g == 0x40636000u;
}

static bool model_has_part_group(ModelKind k, uint32_t g)
{
    return g == part_group(k) || (k == kMkCreature && g == kOutfitPartGroup);
}

bool read_file_at(HANDLE f, uint64_t off, uint32_t n, std::vector<uint8_t>& buf)
{
    buf.resize(n);
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)off;
    DWORD rd = 0;
    return SetFilePointerEx(f, li, nullptr, FILE_BEGIN) && (n == 0 || (ReadFile(f, buf.data(), n, &rd, nullptr) && rd == n));
}

static const PartFile& part_file(const std::wstring& path)
{
    auto it = g_part_files.find(path);
    if (it != g_part_files.end())
        return it->second;
    PartFile& pf = g_part_files[path];
    pf.path = path;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return pf;
    std::vector<uint8_t> hdr, idx;
    dbpf::IndexInfo info;
    std::vector<dbpf::Entry> all;
    pf.ok = read_file_at(f, 0, 96, hdr) && dbpf::index_info(hdr.data(), hdr.size(), info) && info.size < (64u << 20) &&
            read_file_at(f, info.offset, info.size, idx) && dbpf::parse_index(idx.data(), idx.size(), info, all);
    CloseHandle(f);
    for (auto& e : all)
        if (e.key.type == kPartProp && is_part_group(e.key.group) && e.size <= (1u << 20))
            pf.parts.push_back(e);
    return pf;
}

static bool read_entry(const std::wstring& path, const dbpf::Entry& e, std::vector<uint8_t>& out)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    std::vector<uint8_t> raw;
    bool ok = read_file_at(f, e.offset, e.size, raw) && dbpf::decode(e, raw.data(), out);
    CloseHandle(f);
    return ok;
}

bool file_location(void* db, std::wstring& out)
{
    const wchar_t* loc = db ? vcall<const wchar_t*>(db, 0x28 / 4) : nullptr; // GetLocation
    if (!loc || IsBadReadPtr(loc, 8) || !(loc[1] == L':' || loc[0] == L'\\'))
        return false; // not a package file (a folder database)
    out = loc;
    return true;
}

static bool record_db_location(const Key& k, std::wstring& out)
{
    void* rm = a_RmPtr ? *(void**)a_RmPtr : nullptr;
    uint32_t key[3] = {k.instance, k.type, k.group}, real[3] = {};
    void* db = rm ? vcall<void*>(rm, 0x30 / 4, (const uint32_t*)key, real, (void*)nullptr) : nullptr;
    return file_location(db, out);
}

static bool path_has_ci(const std::wstring& path, const wchar_t* sub)
{
    std::wstring low = path;
    for (wchar_t& c : low)
        if (c >= L'A' && c <= L'Z')
            c = (wchar_t)(c - L'A' + L'a');
    std::wstring needle = sub;
    for (wchar_t& c : needle)
        if (c >= L'A' && c <= L'Z')
            c = (wchar_t)(c - L'A' + L'a');
    return low.find(needle) != std::wstring::npos;
}

static bool is_base_game_package(const std::wstring& path)
{
    size_t sl = path.find_last_of(L"\\/");
    std::wstring base = sl == std::wstring::npos ? path : path.substr(sl + 1);
    return path_has_ci(base, L"spore_content") || path_has_ci(base, L"spore_ep1_content") ||
           path_has_ci(base, L"spore_game") || path_has_ci(base, L"bp1_data") || path_has_ci(base, L"bp2_data");
}

// this game's property list of a part (the package that answers for it, as the game reads it)
bool part_prop_bytes(uint32_t id, uint32_t group, std::vector<uint8_t>& out)
{
    void* rm = a_RmPtr ? *(void**)a_RmPtr : nullptr;
    uint32_t key[3] = {id, kPartProp, group}, real[3] = {};
    void* db = rm ? vcall<void*>(rm, 0x30 / 4, (const uint32_t*)key, real, (void*)nullptr) : nullptr; // FindRecord
    std::wstring path;
    if (!file_location(db, path))
        return false;
    for (auto& e : part_file(path).parts)
        if (e.key.instance == id && e.key.group == group)
            return read_entry(path, e, out);
    return false;
}

// Verified EP1 EA::Thread::Mutex::Lock (0x00922440, thiscall(mutex, const uint32_t* timeout) ret 4)
// and Unlock (0x00922500, thiscall(mutex) plain ret) for synchronizing cResourceManager +0x2C DB list access.
constexpr uintptr_t kEaMutexLockVA = 0x00922440u;
constexpr uintptr_t kEaMutexUnlockVA = 0x00922500u;

class RmListLock {
    void* mutex_ = nullptr;
    uintptr_t unlock_ = 0;

public:
    explicit RmListLock(void* rm)
    {
        if (!H || !rm || !skg::readable(rm, 0x30))
            return;
        uint8_t* list = *(uint8_t**)((uint8_t*)rm + 0x2C);
        if (!list || !skg::readable(list, 0x30))
            return;
        uintptr_t lock_fn = H->rebase(kEaMutexLockVA);
        uintptr_t unlock_fn = H->rebase(kEaMutexUnlockVA);
        if (!lock_fn || !unlock_fn || !skg::readable((const void*)lock_fn, 8) ||
            !skg::readable((const void*)unlock_fn, 7))
            return;
        const auto* lb = (const uint8_t*)lock_fn;
        const auto* ub = (const uint8_t*)unlock_fn;
        if (lb[0] != 0x53 || lb[1] != 0x56 || lb[2] != 0x8B || lb[3] != 0xF1 ||
            ub[0] != 0xFF || ub[1] != 0x49 || ub[2] != 0x20)
            return;
        void* m = list + 0x10;
        const uint32_t kInfinite = 0xFFFFFFFFu;
        skg::thiscall<int>(lock_fn, m, &kInfinite);
        mutex_ = m;
        unlock_ = unlock_fn;
    }
    ~RmListLock()
    {
        if (mutex_ && unlock_)
            skg::thiscall<int>(unlock_, mutex_);
    }
    RmListLock(const RmListLock&) = delete;
    RmListLock& operator=(const RmListLock&) = delete;
};

// every part of `group` this game has: the part props of the packages the resource manager searches
// (its list RM+0x2C, highest priority first, as FindDatabase walks it: node {next, Database*}), the
// first package with an id answers for it. Built once per session (the packages do not change).
static const std::vector<partprops::Part>& catalogue(uint32_t group)
{
    auto it = g_catalogue.find(group);
    if (it != g_catalogue.end())
        return it->second;
    std::vector<partprops::Part>& out = g_catalogue[group];
    void* rm = a_RmPtr ? *(void**)a_RmPtr : nullptr;
    if (!rm)
        return out;
    LARGE_INTEGER f0, f1, fq;
    QueryPerformanceCounter(&f0);
    std::set<uint32_t> seen;
    unsigned files = 0, bad = 0;
    std::vector<std::wstring> pkg_paths;
    {
        RmListLock lock(rm);
        void** head = skg::readable(rm, 0x30) ? *(void***)((uint8_t*)rm + 0x2C) : nullptr;
        for (void** node = (head && skg::readable(head, 4)) ? (void**)*head : nullptr;
             node && pkg_paths.size() < 512; node = (void**)node[0]) {
            if (IsBadReadPtr(node, 8))
                break;
            std::wstring path;
            if (!file_location(node[1], path))
                continue;
            if (path.find(L"\\SporeCoop\\") != std::wstring::npos)
                continue; // our own packages (received creations, model copies): no parts
            pkg_paths.push_back(std::move(path));
        }
    }
    for (const auto& path : pkg_paths) {
        files++;
        const PartFile& pf = part_file(path);
        std::vector<const dbpf::Entry*> want;
        for (auto& e : pf.parts)
            if (e.key.group == group && !seen.count(e.key.instance))
                want.push_back(&e);
        if (want.empty())
            continue;
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            continue;
        std::vector<uint8_t> raw, data;
        for (auto* e : want) {
            seen.insert(e->key.instance);
            partprops::Part p;
            if (read_file_at(f, e->offset, e->size, raw) && dbpf::decode(*e, raw.data(), data) &&
                partprops::parse(data.data(), data.size(), e->key.instance, p))
                out.push_back(std::move(p));
            else
                bad++;
        }
        CloseHandle(f);
    }
    QueryPerformanceCounter(&f1);
    QueryPerformanceFrequency(&fq);
    g_catalogue_ms += 1000.0 * (double)(f1.QuadPart - f0.QuadPart) / (double)fq.QuadPart;
    H->log(M, SK_INFO, "creations: content: this game has %u parts of group %08X (%u packages, %u unreadable, %.0f ms)",
           (unsigned)out.size(), group, files, bad, g_catalogue_ms);
    return out;
}

static uint32_t outfit_part_fallback()
{
    for (const auto& p : catalogue(kOutfitPartGroup)) {
        if (p.id && part_known(p.id, kOutfitPartGroup))
            return p.id;
    }
    return 0;
}

// the descriptions of the parts the bundle's models use, from this game's part props (the sender has them)
static void add_part_descs(const Key& key, std::vector<dbpf::Record>& recs)
{
    uint32_t group = key.type == kInfo[kCell].type ? kCellPartGroup : key.type == kInfo[kUfo].type ? kUfoPartGroup
                     : key.type == kInfo[kCreature].type                                          ? kPartGroup
                                                                                                  : 0;
    if (!group && g_design_descs_fix) // BUG-0725: the designs (vehicle, building) too
        for (auto& mi : kModelInfo)
            if (mi.type == key.type)
                group = mi.parts;
    if (!group)
        return;
    std::vector<uint32_t> groups = {group};
    if (group == kPartGroup)
        groups.push_back(kOutfitPartGroup); // Audit #278 #33: also ship descriptions for Outfitter/Captain accessories
    std::set<std::pair<uint32_t, uint32_t>> ids;
    for (auto& r : recs)
        if (r.key.type == kBem)
            for (uint32_t g : groups)
                for (auto& ref : model_part_refs(r.data, g))
                    ids.insert({g, ref.id});
    size_t total = 0;
    for (const auto& [g, id] : ids) {
        auto k = std::make_pair(g, id);
        auto it = g_part_desc_cache.find(k);
        if (it == g_part_desc_cache.end()) {
            std::vector<uint8_t> d;
            if (!part_prop_bytes(id, g, d) || d.size() > 16384)
                d.clear();
            while (g_part_desc_cache.size() >= kPartDescCacheMax)
                g_part_desc_cache.erase(g_part_desc_cache.begin());
            it = g_part_desc_cache.emplace(k, std::move(d)).first;
        }
        if (it->second.empty() || total + it->second.size() > kMaxDescBytes)
            continue;
        total += it->second.size();
        dbpf::Record r;
        r.key = {id, kPartProp, kPartDescGroup};
        r.data = it->second;
        recs.push_back(std::move(r));
        g_desc_out++;
    }
}

// the part descriptions out of received records (never registered: the game must not take a part for one
// it has when only its description came)
static std::map<uint32_t, std::vector<uint8_t>> take_part_descs(std::vector<dbpf::Record>& recs)
{
    std::map<uint32_t, std::vector<uint8_t>> out;
    for (auto it = recs.begin(); it != recs.end();) {
        if (it->key.group == kPartDescGroup) {
            if (it->key.type == kPartProp && it->data.size() <= kMaxPartDescEntry) {
                // BUG-1746: cap per-entry size (16 KiB) and total session bytes (4 MiB)
                auto cur = g_rx_descs.find(it->key.instance);
                size_t old_sz = cur == g_rx_descs.end() ? 0 : cur->second.size();
                if ((cur != g_rx_descs.end() || g_rx_descs.size() < 4096) &&
                    g_rx_descs_bytes - old_sz + it->data.size() <= kMaxRxDescBytes) {
                    g_rx_descs_bytes = g_rx_descs_bytes - old_sz + it->data.size();
                    g_rx_descs[it->key.instance] = it->data; // BUG-0725: for every model of the session
                }
                if (out.size() < 512)
                    out[it->key.instance] = std::move(it->data);
            }
            g_desc_in++;
            it = recs.erase(it);
        } else
            ++it;
    }
    return out;
}

// the most similar part this game has to the part `id` described by `desc` (0: none of its role)
static uint32_t lookalike_of(uint32_t id, uint32_t group, const std::vector<uint8_t>& desc)
{
    auto k = std::make_pair(group, id);
    auto it = g_lookalike.find(k);
    if (it != g_lookalike.end())
        return it->second;
    partprops::Part want;
    const std::vector<partprops::Part>* cat = &catalogue(group);
    std::vector<partprops::Part> kept; // tests: without the parts `lack` names
    if (!g_lacked.empty()) {
        for (auto& c : *cat)
            if (!g_lacked.count(c.id))
                kept.push_back(c);
        cat = &kept;
    }
    uint32_t sub = partprops::parse(desc.data(), desc.size(), id, want) ? partprops::nearest(want, *cat) : 0;
    g_lookalike[k] = sub;
    H->log(M, SK_INFO, "creations: content: part %08X (%s, %u abilities) is shown as %08X, the most similar part this game has",
           id, want.detail() ? "detail" : "role part", (unsigned)want.abil.size(), sub);
    return sub;
}

// the unbuildable part ids of these records, each once (BUG-0341, BUG-0452: every part id this game lacks)
std::vector<uint32_t> unknown_part_ids(const std::vector<dbpf::Record>& recs, ModelKind k)
{
    std::vector<uint32_t> out;
    std::vector<uint32_t> groups = {part_group(k)};
    if (k == kMkCreature)
        groups.push_back(kOutfitPartGroup); // Audit #278 #33: also validate Outfitter/Captain accessories
    for (auto& r : recs) {
        if (r.key.type != kBem)
            continue;
        for (uint32_t g : groups) {
            for (auto& ref : model_part_refs(r.data, g)) {
                bool unknown = !part_known(ref.id, g);
                if (unknown && std::find(out.begin(), out.end(), ref.id) == out.end())
                    out.push_back(ref.id);
            }
        }
    }
    return out;
}

// the unknown ids in the log, one line each (BUG-0452)
static void log_unknown_parts(const std::vector<uint32_t>& ids, ModelKind k, const std::string& what)
{
    for (uint32_t id : ids) {
        H->log(M, SK_INFO, "creations: %s: part %08X unknown here: this game does not have it (%s%08X/%08X%s)",
               what.c_str(), id, k == kMkCreature ? "crt" : k == kMkCell ? "cll" : k == kMkUfo ? "ufo" : "vcl",
               kPartProp, part_group(k), k == kMkCreature && is_cc_part(id) ? ", Creepy & Cute" : "");
        g_unknown_logged++;
    }
}

// BUG-0341, the owner's choice: on a game without the pack each pack part of a creature is shown as a
// similar base game part (content_packs.h kCreepyCuteSubstitutes: the same kind, the nearest ability
// levels), rewritten in this game's copy of the creature's model records before they are registered;
// nothing of the pack is sent. A part with no substitute (or whose substitute this game lacks) keeps
// the refusal above.
unsigned g_parts_substituted;
static bool g_subst_told;

static uint32_t substitute_of(uint32_t id)
{
    auto it = std::lower_bound(std::begin(kCreepyCuteSubstitutes), std::end(kCreepyCuteSubstitutes), id,
                               [](const PartSubstitute& s, uint32_t v) { return s.pack < v; });
    return it != std::end(kCreepyCuteSubstitutes) && it->pack == id ? it->base : 0;
}

// the 0xFE bytes of an id as a model writes it (FE 00 each): the encoded length is 4 + this
static int fe_count(uint32_t id)
{
    int n = 0;
    for (int i = 0; i < 4; i++)
        n += (((id >> (8 * i)) & 0xFF) == 0xFE) ? 1 : 0;
    return n;
}

// the encoded bytes of an id in a model: 0xFE is written FE 00
static void encode_id(uint32_t id, std::vector<uint8_t>& out)
{
    for (int k = 0; k < 4; k++) {
        uint8_t b = (uint8_t)(id >> (8 * k));
        out.push_back(b);
        if (b == 0xFE)
            out.push_back(0);
    }
}

// P0-24: decode .bem via exact ReadRLE, substitute unknown EditorBlock mBlockID[1] values on the
// decoded blocks, and re-encode with exact WriteRLE so multi-chunk framing, 0xFE bytes, and persistent
// RLE fill across chunk boundaries are always valid.
static unsigned substitute_parts(std::vector<dbpf::Record>& recs, ModelKind k, const std::string& whose,
                                 const std::map<uint32_t, std::vector<uint8_t>>* descs = nullptr)
{
    (void)whose;
    unsigned n = 0, fb = 0;
    for (auto& r : recs) {
        if (r.key.type != kBem)
            continue;
        model_paint::BemModel bem;
        if (!model_paint::decode_bem(r.data, bem))
            continue;
        bool changed = false;
        const uint32_t orig_count = bem.block_count;
        std::vector<uint8_t> omit_mask(orig_count, 0u);
        std::vector<uint32_t> omit_fallback_id(orig_count, 0u);
        bool any_omit = false;
        for (uint32_t bi = 0; bi < orig_count; bi++) {
            size_t off = (size_t)bi * model_paint::kBemBlockBytes;
            if (off + 8 > bem.blocks.size())
                break;
            uint32_t bg = model_paint::read_u32_le(bem.blocks.data() + off);
            uint32_t bid = model_paint::read_u32_le(bem.blocks.data() + off + 4);
            if (!model_has_part_group(k, bg) || !bid || part_known(bid, bg))
                continue;
            int fe = fe_count(bid);
            uint32_t sub = 0;
            uint32_t sub_grp = bg;
            uint32_t hint_sub = 0;
            uint32_t hint_sub_grp = 0;
            uint32_t hint_flags = SC_PART_HINT_NONE;
            if (modsdk_hooks::part_hint_has_any()) {
                ScPartFallbackHint hint{};
                if (modsdk_hooks::part_hint_lookup({bid, 0x00B1B104u, bg}, &hint)) {
                    hint_flags = hint.flags;
                    const uint32_t fg = hint.fallback_key.group ? hint.fallback_key.group : bg;
                    if (hint.fallback_key.instance != 0u && part_known(hint.fallback_key.instance, fg)) {
                        sub = hint.fallback_key.instance;
                        sub_grp = fg;
                        hint_sub = sub;
                        hint_sub_grp = sub_grp;
                    }
                }
            }
            if (!sub && descs) { // BUG-0559: the sender's description of the part
                auto d = descs->find(bid);
                if (d != descs->end()) {
                    uint32_t s = lookalike_of(bid, bg, d->second);
                    if (s && part_known(s, bg)) {
                        sub = s;
                        sub_grp = bg;
                        g_lookalikes++;
                    }
                }
            }
            if (!sub && bg == kPartGroup) { // the Creepy & Cute table first (creature parts)
                uint32_t s = substitute_of(bid);
                if (s && part_known(s, kPartGroup)) {
                    sub = s;
                    sub_grp = kPartGroup;
                }
            }
            bool want_omit = (!sub && (hint_flags & SC_PART_HINT_OMIT_ON_FALLBACK) != 0u);
            if (!sub && !want_omit) {
                uint32_t s = (bg == kOutfitPartGroup) ? outfit_part_fallback() : part_fallback(k, fe);
                if (s) {
                    sub = s;
                    sub_grp = bg;
                    fb++;
                }
            }
            if (modsdk_hooks::has_hooks(SC_HOOK_PART_SUBSTITUTE)) {
                ScEvPartSubstitute pev{};
                pev.struct_size = static_cast<uint32_t>(sizeof(pev));
                pev.peer_id = 0u;
                pev.missing_part = {bid, 0x00B1B104u, bg};
                // Leave replacement_part and omit_part zero on entry unless a mod's explicit
                // fallback_key hint already chose a concrete replacement, so fallback hooks (+500)
                // always distinguish native mod decisions from core defaults.
                pev.replacement_part = hint_sub ? ScResourceKey{hint_sub, 0x00B1B104u, hint_sub_grp}
                                                : ScResourceKey{0u, 0u, 0u};
                pev.hint_flags = hint_flags;
                pev.omit_part = 0u;
                const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_PART_SUBSTITUTE, &pev);
                if (rc == SC_HOOK_BLOCK)
                    continue;
                if (rc == SC_HOOK_MODIFIED || pev.omit_part != 0u || pev.replacement_part.instance != 0u) {
                    if (pev.omit_part != 0u) {
                        want_omit = true;
                        sub = 0;
                    } else if (pev.replacement_part.instance != 0u) {
                        const uint32_t rep_grp = pev.replacement_part.group ? pev.replacement_part.group : bg;
                        if (part_known(pev.replacement_part.instance, rep_grp)) {
                            want_omit = false;
                            sub = pev.replacement_part.instance;
                            sub_grp = rep_grp;
                        }
                    }
                }
            }
            if (want_omit) {
                omit_mask[bi] = 1u;
                omit_fallback_id[bi] = (bg == kOutfitPartGroup) ? outfit_part_fallback() : part_fallback(k, fe);
                any_omit = true;
                continue;
            }
            if (!sub)
                continue;
            if (sub_grp != bg)
                model_paint::put_u32_le(bem.blocks.data() + off, sub_grp);
            model_paint::put_u32_le(bem.blocks.data() + off + 4, sub);
            changed = true;
            n++;
        }
        if (any_omit) {
            const std::vector<uint8_t> wanted_omit = omit_mask;
            const uint32_t stripped = model_paint::strip_bem_blocks(bem, omit_mask);
            if (stripped > 0u) {
                changed = true;
                n += stripped;
            }
            // Any block requested to be omitted that could not be stripped (block 0 or ancestor of
            // a surviving block) must be substituted with a known vanilla part so ensure_content()
            // never rejects the creation and EditorRigblock::Load never fails.
            uint32_t ni = 0u;
            for (uint32_t bi = 0; bi < orig_count; bi++) {
                if (omit_mask[bi])
                    continue;
                if (wanted_omit[bi] && omit_fallback_id[bi] != 0u) {
                    const size_t noff = (size_t)ni * model_paint::kBemBlockBytes;
                    if (noff + 8 <= bem.blocks.size()) {
                        model_paint::put_u32_le(bem.blocks.data() + noff + 4, omit_fallback_id[bi]);
                        changed = true;
                        n++;
                        fb++;
                    }
                }
                ni++;
            }
        }
        if (changed)
            model_paint::encode_bem(bem, r.data);
    }
    g_parts_substituted += n;
    g_parts_fallback += fb;
    return n;
}

// BUG-0369: a creature model names its three paint layers (base, coat, detail) by their skin effect
// ids, three dwords at byte 26 of the model's (unpacked) header. The pack's paints use effects only the
// pack has: a game without it painted the host's creature without those layers (other colours). On a
// game without the pack they are rewritten in this game's copy of the model to the base game effect of
// the same layer (content_packs.h kCreepyCutePaintSubstitutes), as the parts above.
unsigned g_paints_substituted;

static uint32_t paint_substitute_of(uint32_t id)
{
    auto it = std::lower_bound(std::begin(kCreepyCutePaintSubstitutes), std::end(kCreepyCutePaintSubstitutes), id,
                               [](const PartSubstitute& s, uint32_t v) { return s.pack < v; });
    return it != std::end(kCreepyCutePaintSubstitutes) && it->pack == id ? it->base : 0;
}

// the three skin effect ids of a model record and where each is written (packed offset and length);
// false when the header is too short. BUG-0852: an id inside a byte run (a model whose coat and detail are 0, `00 FE
// 07`) is read too: patch[k] tells whether layer k can be rewritten in place. Before, such a model was skipped whole
// (its base paint never checked or substituted). `coop.fix creations.paint_runs off`: the strict reader (0.7.12).
static bool g_paint_runs_fix = true;
COOP_FIX("creations.paint_runs", "BUG-0852", g_paint_runs_fix, "creations: the paints of a model whose paint bytes are run-packed are checked and substituted too");
// CORE-8 (BUG-1504): a paint layer written byte by byte but followed by a run (`FE N`) that repeats its last byte was
// rewritten in place, so the run repeated the substitute's top byte into the next layers. Not patchable now (the
// creation is refused as for a paint inside a run). `coop.fix creations.paint_run_guard off`: 0.7.16.1
static bool g_paint_run_guard_fix = true;
COOP_FIX("creations.paint_run_guard", "BUG-1504", g_paint_run_guard_fix,
         "creations: a paint followed by a byte run is not rewritten in place (the run would repeat the new byte)");
unsigned g_paints_in_run; // unknown paints inside a run: not patched in place (the creation is refused instead)
bool model_effects(const std::vector<uint8_t>& m, uint32_t eff[3], size_t at[3], size_t len[3], bool patch[3])
{
    bool p3[3];
    return model_paint::effects(m, eff, at, len, patch ? patch : p3, g_paint_runs_fix, g_paint_run_guard_fix);
}

bool is_cc_paint(uint32_t id) { return paint_substitute_of(id) != 0; }

// BUG-0452: an effect this game has. key_exists finds the base game's effect records; 14 of the base
// game's 111 skin paints have no record (the game defines them itself), so the generated list counts
// too. Creepy & Cute's effects are only present with that pack (its table names them).
// BUG-0559: whether this game's effect directories have the effect: the lookup the game's effect creator
// makes (Swarm::cEffectsManager::GetDirectoryAndEffectIndex(id, 0) < 0: EffectWorld::CreateEffect gives up).
// A skin paint is a compiled effect of an effect directory (type 0xEA5118B0), not always a record of its
// own: the base game's cell paints (skinpaint_cell_stripes 0xE4C02CCE, from the Cell stage) have none, the
// lists below did not know them and a creature that kept its cell paint was painted another colour on
// every other machine. -1: no effect manager (leave paints intact; never corrupt them).
static int effect_in_directories(uint32_t id)
{
    static uintptr_t get = H->sym("Swarm::IEffectsManager::Get"),
                     find = H->sym("Swarm::cEffectsManager::GetDirectoryAndEffectIndex");
    void* mgr = get && find ? cdecl_call<void*>(get) : nullptr;
    if (!mgr)
        return -1;
    return (int)thiscall<uint32_t>(find, mgr, id, (uint32_t)0) >= 0 ? 1 : 0;
}

static bool effects_manager_ready()
{
    static uintptr_t get = H->sym("Swarm::IEffectsManager::Get"),
                     find = H->sym("Swarm::cEffectsManager::GetDirectoryAndEffectIndex");
    return get && find && cdecl_call<void*>(get) != nullptr;
}

static std::map<uint32_t, bool> g_effect_cache_dir; // BUG-0559: id -> this game has it
bool paint_known(uint32_t id)
{
    auto d = g_effect_cache_dir.find(id);
    if (d != g_effect_cache_dir.end())
        return d->second;
    int dir = effect_in_directories(id);
    if (dir >= 0) {
        g_effect_cache_dir[id] = dir == 1;
        return dir == 1;
    }
    // IEffectsManager is not initialized yet: leave paints intact instead of guessing unknown and corrupting them.
    return true;
}

// the base game effect written in place of an unknown paint (content_packs.h kBasePaintFallbacks)
static uint32_t paint_fallback(int layer, int fe)
{
    for (auto& f : kBasePaintFallbacks)
        if (f.layer == layer && f.fe == fe && paint_known(f.base))
            return f.base;
    for (auto& f : kBasePaintFallbacks)
        if (f.layer == layer && paint_known(f.base))
            return f.base;
    return 0;
}

// P0-24 / P1-50: decode .bem via exact ReadRLE, substitute unknown mSkinEffect[3] entries on the decoded
// mPayload (including run-packed and 0xFE paint IDs), and re-encode with exact WriteRLE.
static unsigned substitute_paints(std::vector<dbpf::Record>& recs, const std::string& whose)
{
    if (!effects_manager_ready())
        return 0; // IEffectsManager == nullptr: leave paints intact
    unsigned n = 0, fb = 0;
    for (auto& r : recs) {
        if (r.key.type != kBem)
            continue;
        model_paint::BemModel bem;
        if (g_paint_runs_fix && model_paint::decode_bem(r.data, bem)) {
            uint32_t eff[3] = {};
            model_paint::bem_effects(bem, eff);
            bool changed = false;
            for (int k = 0; k < 3; k++) {
                if (!eff[k] || paint_known(eff[k]))
                    continue;
                int fe = fe_count(eff[k]);
                uint32_t sub = 0;
                if (uint32_t s = paint_substitute_of(eff[k]); s && paint_known(s))
                    sub = s;
                if (!sub) {
                    uint32_t s = paint_fallback(k, fe);
                    if (s) {
                        sub = s;
                        fb++;
                    }
                }
                if (!sub)
                    continue;
                eff[k] = sub;
                changed = true;
                n++;
            }
            if (changed) {
                model_paint::bem_set_effects(bem, eff);
                model_paint::encode_bem(bem, r.data);
            }
            continue;
        }
        uint32_t eff[3];
        size_t at[3], len[3];
        bool patch[3];
        if (!model_effects(r.data, eff, at, len, patch))
            continue;
        for (int k = 0; k < 3; k++) {
            if (!eff[k] || paint_known(eff[k]))
                continue;
            if (!patch[k]) {
                g_paints_in_run++;
                H->log(M, SK_INFO, "creations: %s: paint layer %d (%08X) is run-packed: not substituted in place",
                       whose.c_str(), k, eff[k]);
                continue;
            }
            int fe = fe_count(eff[k]);
            auto enc_fits = [&](uint32_t cand, std::vector<uint8_t>& out) {
                if (!cand)
                    return false;
                out.clear();
                encode_id(cand, out);
                return out.size() == len[k];
            };
            uint32_t sub = 0;
            std::vector<uint8_t> enc;
            if (uint32_t s = paint_substitute_of(eff[k]); s && paint_known(s) && enc_fits(s, enc))
                sub = s;
            if (!sub) {
                uint32_t s = paint_fallback(k, fe);
                if (s && enc_fits(s, enc)) {
                    sub = s;
                    fb++;
                }
            }
            if (!sub)
                continue;
            std::copy(enc.begin(), enc.end(), r.data.begin() + (long)at[k]);
            n++;
        }
    }
    if (n) {
        g_paints_substituted += n;
        g_paints_fallback += fb;
        H->log(M, SK_INFO, "creations: %s: %u paint layer(s) this game does not have shown as base game paints%s",
               whose.c_str(), n, fb ? " (a base game paint: the pack's kind is not known here, BUG-0452)" : " (the pack's, BUG-0369)");
    }
    return n;
}

// the unknown paint effects of these records, each once (BUG-0452)
static std::vector<uint32_t> unknown_paint_ids(const std::vector<dbpf::Record>& recs)
{
    std::vector<uint32_t> out;
    for (auto& r : recs) {
        uint32_t eff[3];
        size_t at[3], len[3];
        if (r.key.type != kBem || !model_effects(r.data, eff, at, len))
            continue;
        for (int i = 0; i < 3; i++) {
            if (!eff[i])
                continue;
            bool unknown = !paint_known(eff[i]);
            if (unknown && std::find(out.begin(), out.end(), eff[i]) == out.end())
                out.push_back(eff[i]);
        }
    }
    return out;
}

// a log line and, once per session, a notice for the player
static void told_substituted(unsigned n, unsigned fallbacks, const std::string& whose)
{
    if (!n)
        return;
    H->log(M, SK_INFO, "creations: %s: %u part(s) this game does not have shown as base game parts%s", whose.c_str(), n,
           fallbacks ? " (a base game detail: the pack part's kind is not known here, BUG-0452)"
                     : " (similar base game parts, BUG-0341)");
    if (!g_subst_told && C.feed) {
        g_subst_told = true;
        C.feed(i18n::tr("Some parts a player uses are shown as similar base game parts (this game does not have that pack)"));
    }
}

// BUG-0452: checks and fixes every part and paint id of these model records; returns how many ids
// remain unknown (the creation must not be built then, the game's fallback shows instead)
// BUG-0559, the blocks: a species' creaturedata (0x0F43029A, the game's cache of what it derived from
// the model; the host sends its own with the host's own species, BUG-0017 / 0xD2C361) is a second copy of
// the model's part list (each part as `00 60 62 40` + its id, not byte-run packed, with the part's box)
// and of its three paint effects. A guest's game that lacks a part builds the species from it and draws
// that part as its box: the "big blocks, different from part to part" of the player report, while the bem
// had the substitutes. The ids substituted in the bem are now substituted in it as well; one this game
// still lacks drops the record (the game computes a new one when it is missing, docs/re/creations.md 1.1).
static unsigned g_species_data_fixed, g_species_data_dropped;

static void align_species_data(std::vector<dbpf::Record>& recs, ModelKind k, const std::vector<dbpf::Record>& before,
                               const std::vector<uint32_t>& unknown, const std::string& whose)
{
    if (k != kMkCreature)
        return;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> parts; // (group, before_id) -> after_id
    std::vector<std::pair<std::array<uint32_t, 3>, std::array<uint32_t, 3>>> paints; // the three effects
    for (size_t i = 0; i < recs.size() && i < before.size(); i++) {
        if (recs[i].key.type != kBem || before[i].key.type != kBem)
            continue;
        for (uint32_t grp : {kPartGroup, kOutfitPartGroup}) {
            auto a = model_part_refs(before[i].data, grp), b = model_part_refs(recs[i].data, grp);
            for (size_t j = 0; j < a.size() && j < b.size(); j++)
                if (a[j].at == b[j].at && a[j].id != b[j].id)
                    parts[{grp, a[j].id}] = b[j].id;
        }
        uint32_t e0[3] = {}, e1[3] = {};
        size_t at[3], len[3];
        if (model_effects(before[i].data, e0, at, len) && model_effects(recs[i].data, e1, at, len) &&
            memcmp(e0, e1, sizeof e0)) {
            paints.push_back({{e0[0], e0[1], e0[2]}, {e1[0], e1[1], e1[2]}});
        }
    }
    for (auto it = recs.begin(); it != recs.end();) {
        if (it->key.type != kCreatureData) {
            ++it;
            continue;
        }
        auto& d = it->data;
        model_paint::CreatureDataDoc cd;
        bool cd_ok = model_paint::decode_creature_data(d, cd);
        if (!cd_ok && (!paints.empty() || !parts.empty())) {
            // P1-51: if CreatureData cannot be decoded cleanly when substitutions occurred, drop it so
            // Spore regenerates CreatureData from the patched .bem.
            g_species_data_dropped++;
            H->log(M, SK_INFO, "creations: %s: species data unreadable after substitution: left out (recomputed from bem, P1-51)",
                   whose.c_str());
            it = recs.erase(it);
            continue;
        }
        unsigned n = 0;
        bool payload_changed = false;
        if (cd_ok && !paints.empty()) {
            uint32_t ce[3] = {};
            model_paint::creature_data_effects(cd, ce);
            bool matched_any = false;
            for (const auto& [x, y] : paints) {
                if (ce[0] == x[0] && ce[1] == x[1] && ce[2] == x[2]) {
                    model_paint::creature_data_set_effects(cd, y.data());
                    payload_changed = true;
                    matched_any = true;
                    n++;
                    break;
                }
            }
            if (!matched_any) {
                // Fall back to per-layer replacement in decoded CreatureData::mPayload (P1-51).
                for (const auto& [x, y] : paints) {
                    for (int l = 0; l < 3; l++) {
                        if (x[l] != y[l] && ce[l] == x[l]) {
                            ce[l] = y[l];
                            payload_changed = true;
                            matched_any = true;
                            n++;
                        }
                    }
                }
                if (payload_changed)
                    model_paint::creature_data_set_effects(cd, ce);
            }
            if (!matched_any) {
                // Paints were substituted in .bem but did not match CreatureData::mPayload: drop CreatureData.
                g_species_data_dropped++;
                H->log(M, SK_INFO, "creations: %s: species data paint mismatch after substitution: left out (P1-51)",
                       whose.c_str());
                it = recs.erase(it);
                continue;
            }
        }
        size_t scan_from = cd_ok ? cd.tail_off : 0;
        auto match_cd_group = [](const std::vector<uint8_t>& buf, size_t off) -> uint32_t {
            if (buf[off] == 0x00 && buf[off + 1] == 0x60 && buf[off + 3] == 0x40) {
                if (buf[off + 2] == 0x62)
                    return kPartGroup;
                if (buf[off + 2] == 0x68)
                    return kOutfitPartGroup;
            }
            return 0;
        };
        for (size_t i = scan_from; i + 8 <= d.size(); i++) {
            uint32_t grp = match_cd_group(d, i);
            if (!grp)
                continue;
            uint32_t id = model_paint::read_u32_le(d.data() + i + 4);
            auto p = parts.find({grp, id});
            if (p != parts.end()) {
                model_paint::put_u32_le(d.data() + i + 4, p->second);
                n++;
            }
        }
        // a part id it names that this game still lacks: the record goes (the game makes its own)
        uint32_t missing = 0;
        for (size_t i = scan_from; i + 8 <= d.size() && !missing; i++) {
            uint32_t grp = match_cd_group(d, i);
            if (grp) {
                uint32_t id = model_paint::read_u32_le(d.data() + i + 4);
                if (id && std::find(unknown.begin(), unknown.end(), id) != unknown.end() && !part_known(id, grp))
                    missing = id;
            }
        }
        if (missing) {
            g_species_data_dropped++;
            H->log(M, SK_INFO, "creations: %s: its species data names part %08X this game does not have: left out "
                   "(the game computes its own, BUG-0559)", whose.c_str(), missing);
            it = recs.erase(it);
            continue;
        }
        if (payload_changed && cd_ok) {
            if (!model_paint::encode_creature_data(cd, d, d)) {
                g_species_data_dropped++;
                it = recs.erase(it);
                continue;
            }
        }
        if (n) {
            g_species_data_fixed++;
            H->log(M, SK_INFO, "creations: %s: its species data names the same substitutes as its model (%u ids, BUG-0559)",
                   whose.c_str(), n);
        }
        ++it;
    }
}

unsigned ensure_content(std::vector<dbpf::Record>& recs, ModelKind k, const std::string& whose)
{
    // BUG-0559: the sender's part descriptions are never registered
    std::map<uint32_t, std::vector<uint8_t>> descs = take_part_descs(recs);
    // BUG-0452: log every id this game does not have, before substituting it
    std::vector<uint32_t> unknown = unknown_part_ids(recs, k);
    log_unknown_parts(unknown, k, whose);
    if (kind_paints(k)) {
        std::vector<uint32_t> paints = unknown_paint_ids(recs);
        for (uint32_t id : paints)
            H->log(M, SK_WARN, "creations: %s: paint %08X unknown here: this game does not have it (BUG-0452)",
                   whose.c_str(), id);
        unknown.insert(unknown.end(), paints.begin(), paints.end());
    }
    // substitute what this game can
    std::vector<dbpf::Record> before = recs;
    unsigned fb0 = g_parts_fallback;
    unsigned n = substitute_parts(recs, k, whose, &descs);
    if (kind_paints(k))
        n += substitute_paints(recs, whose);
    align_species_data(recs, k, before, unknown, whose); // BUG-0559: its creaturedata the same
    if (n)
        told_substituted(n, g_parts_fallback - fb0, whose);
    // what is still unknown after substitution is refused unless EditorRigblock::Load runtime substitution
    // can safely handle it at bake time (BUG-1616: RLE-packed part ids that cannot be patched in place).
    // CORE-01: rigblock_load_guard hooks EditorRigblock::Load (creatures only); UFO/vehicle/building bakes
    // dereference PropManager directly at 0x0046C82A without calling EditorRigblock::Load.
    std::vector<uint32_t> remaining = unknown_part_ids(recs, k);
    if (!remaining.empty() && k == kMkCreature && gamefixes::rigblock_part_guard_active()) {
        std::vector<uint32_t> unguarded;
        for (uint32_t id : remaining) {
            uint32_t group = kPartGroup;
            for (const auto& r : recs) {
                if (r.key.type != kBem)
                    continue;
                for (const auto& ref : model_part_refs(r.data, kOutfitPartGroup)) {
                    if (ref.id == id && !part_known(id, kOutfitPartGroup)) {
                        group = kOutfitPartGroup;
                        break;
                    }
                }
                if (group == kOutfitPartGroup)
                    break;
            }
            if (runtime_part_substitute(id, group) != 0)
                H->log(M, SK_INFO,
                       "creations: %s: part %08X (group %08X) could not be patched in-place; will substitute at bake time (BUG-1616)",
                       whose.c_str(), id, group);
            else
                unguarded.push_back(id);
        }
        remaining = std::move(unguarded);
    }
    if (kind_paints(k)) {
        // Never refuse an entire creature solely on an unpatchable unknown paint: Spore safely leaves
        // unknown skin paint layers unpainted without crashing.
        for (uint32_t id : unknown_paint_ids(recs))
            H->log(M, SK_INFO,
                   "creations: %s: paint %08X could not be substituted; leaving unpainted instead of refusing creation",
                   whose.c_str(), id);
    }
    if (!remaining.empty() && modsdk_hooks::has_hooks(SC_HOOK_VALIDATION_POLICY)) {
        ScEvValidationPolicy vev{};
        vev.struct_size = static_cast<uint32_t>(sizeof(vev));
        vev.peer_id = 0u;
        vev.check_kind = 0u; // force_save / unknown-part policy
        vev.metric_value = static_cast<uint32_t>(remaining.size());
        if (!recs.empty())
            vev.creation_key = {recs[0].key.instance, recs[0].key.type, recs[0].key.group};
        vev.allow = 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_VALIDATION_POLICY, &vev);
        if (rc == SC_HOOK_MODIFIED && vev.allow != 0u)
            remaining.clear();
    }
    return (unsigned)remaining.size();
}

uint32_t runtime_part_substitute(uint32_t id, uint32_t group)
{
    if (!id)
        return 0;
    uint32_t sub = 0;
    uint32_t hint_sub = 0;
    uint32_t hint_flags = SC_PART_HINT_NONE;
    if (modsdk_hooks::part_hint_has_any()) {
        ScPartFallbackHint hint{};
        if (modsdk_hooks::part_hint_lookup({id, 0x00B1B104u, group}, &hint)) {
            hint_flags = hint.flags;
            const uint32_t fg = hint.fallback_key.group ? hint.fallback_key.group : group;
            if (hint.fallback_key.instance != 0u && part_known(hint.fallback_key.instance, fg)) {
                sub = hint.fallback_key.instance;
                hint_sub = sub;
            }
        }
    }
    if (!sub) {
        if (auto d = g_rx_descs.find(id); d != g_rx_descs.end()) {
            uint32_t s = lookalike_of(id, group, d->second);
            if (s && part_known(s, group))
                sub = s;
        }
    }
    if (!sub && group == kPartGroup) {
        if (uint32_t s = substitute_of(id); s && part_known(s, kPartGroup))
            sub = s;
    }
    if (!sub && group == kOutfitPartGroup)
        sub = outfit_part_fallback();
    if (!sub && !(hint_flags & SC_PART_HINT_OMIT_ON_FALLBACK)) {
        ModelKind mk = kMkCreature;
        if (group == kCellPartGroup)
            mk = kMkCell;
        else if (group == kUfoPartGroup)
            mk = kMkUfo;
        else if (group == 0x40636000u)
            mk = kMkBuilding;
        else if (group != kPartGroup)
            mk = kMkKinds;
        if (mk < kMkKinds) {
            for (auto& f : kBasePartFallbacks)
                if (f.kind == (uint8_t)mk && part_known(f.base, group)) {
                    sub = f.base;
                    break;
                }
        }
    }
    if (modsdk_hooks::has_hooks(SC_HOOK_PART_SUBSTITUTE)) {
        ScEvPartSubstitute pev{};
        pev.struct_size = static_cast<uint32_t>(sizeof(pev));
        pev.peer_id = 0u;
        pev.missing_part = {id, 0x00B1B104u, group};
        // Leave replacement_part and omit_part zero on entry unless a mod's explicit
        // fallback_key hint already chose a concrete replacement, so fallback hooks (+500)
        // always distinguish native mod decisions from core defaults.
        pev.replacement_part = hint_sub ? ScResourceKey{hint_sub, 0x00B1B104u, group}
                                        : ScResourceKey{0u, 0u, 0u};
        pev.hint_flags = hint_flags;
        pev.omit_part = 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_PART_SUBSTITUTE, &pev);
        if (rc == SC_HOOK_BLOCK)
            return 0u;
        if (rc == SC_HOOK_MODIFIED || pev.omit_part != 0u || pev.replacement_part.instance != 0u) {
            if (pev.omit_part != 0u)
                return 0u;
            if (pev.replacement_part.instance != 0u)
                sub = pev.replacement_part.instance;
        }
    }
    return sub;
}

std::string world_missing_parts()
{
    if (g_world_missing.empty())
        return {};
    std::string s;
    for (auto& [k, name] : g_world_missing)
        s += (s.empty() ? "'" : ", '") + name + "'";
    return s;
}

static Key avatar_species_key()
{
    void* av = game::mode_id() == modes::kCreature ? game::avatar() : nullptr;
    if (!av)
        return {};
    // Prefer the live species profile key (+0x504), which updates immediately on editor return even before av+0xB28 syncs.
    if (skg::readable((uint8_t*)av + 0xB20, 4)) {
        uint8_t* prof = *(uint8_t**)((uint8_t*)av + 0xB20);
        if (prof && skg::readable(prof + 0x504, 12)) {
            auto* pk = (uint32_t*)(prof + 0x504);
            if (pk[0])
                return {pk[0], pk[1], pk[2]};
        }
    }
    auto* k = (uint32_t*)((uint8_t*)av + 0xB28);
    return {k[0], k[1], k[2]};
}

// BUG-0638: the guest's explicit choice was made (or played) in this world; outside a world it holds
static bool choice_here(int k)
{
    if (g_late_fix && g_choice_unbound[k])
        return true; // BUG-1289: chosen outside a world in this session: it holds for the world it is played in next
    uint32_t w = modes::current_world();
    return !w || world_record(k, w) == g_choice[k].instance;
}

static bool host_world_key(Kind k, uint32_t inst); // a creation of the host's world (BUG-0278)
bool records_from_game(const Key& k, std::vector<dbpf::Record>& out); // its records, any registered package

// BUG-1476 (#210 by IltonBJSilva, its small part; docs/re/cell.md#cell-diet-premades): a guest whose My Creations has
// no cell saw "My cell: the host's species" with no arrows (BUG-0598's hint), so it could only play the host's cell.
// Now such a guest's "My cell" row offers the three premade player cells of the game's own packages, one per diet: the
// herbivore and carnivore cells of the Cell wizard's diet cards and the game's cell with both mouths (the wizard has no
// omnivore card). Every game has them: the bundle goes without records (as any premade), the partners build the same
// model. Off (`coop.fix cell.diet_premades off`): no choice without an own cell (0.7.16.1).
static bool g_diet_premades_fix = true;
COOP_FIX("cell.diet_premades", "BUG-1476", g_diet_premades_fix,
         "cell: a guest without cells of its own picks one of three premade cells (herbivore, carnivore, omnivore) in My cell");
struct DietCell {
    uint32_t instance;
    const char* name;
};
constexpr DietCell kDietCells[3] = {{0xE219E5D2u, "Herbivore (game cell)"},
                                    {0x252A132Fu, "Carnivore (game cell)"},
                                    {0x0C176D89u, "Omnivore (game cell)"}};
static bool guest_role() { return C.sess && C.sess->role() == net::Role::Client; }
// the premades a guest without an own cell is offered ({} otherwise; only those this game has)
static std::vector<Option> diet_premades(Kind k)
{
    std::vector<Option> v;
    if (!g_diet_premades_fix || k != kCell || !guest_role() || !g_opts[kCell].empty())
        return v;
    static bool have[3]; // (the game's packages stay mounted: a key found once is kept; not found yet: asked again)
    for (int i = 0; i < 3; i++) {
        Option o{{kDietCells[i].instance, kInfo[kCell].type, kInfo[kCell].group}, kDietCells[i].name};
        if (!have[i])
            have[i] = key_exists(o.key);
        if (have[i])
            v.push_back(o);
    }
    return v;
}
static const char* diet_premade_name(const Key& k)
{
    if (k.type != kInfo[kCell].type || k.group != kInfo[kCell].group)
        return nullptr;
    for (auto& d : kDietCells)
        if (d.instance == k.instance)
            return d.name;
    return nullptr;
}
bool premades_listed(Kind k) { return !diet_premades(k).empty(); }
void test_hide_own(int k, bool on)
{
    if (k < 0 || k >= kKinds)
        return;
    g_test_hide_own[k] = on;
    g_opts_read = -100; // read again now
    refresh_options(H->time_seconds());
    g_last_check = 0;
}
static bool own_option(Kind k, const Key& key)
{
    for (auto& o : g_opts[k])
        if (o.key == key)
            return true;
    for (auto& o : diet_premades(k)) // BUG-1476: a premade picked in My cell is the player's own choice
        if (o.key == key)
            return true;
    return false;
}

// True when `key` collides with a creation stored in this machine's local EditorSaves.package.
static bool collides_local(Kind k, const Key& key)
{
    if (!key.instance)
        return false;
    if (own_option(k, key))
        return true;
    if (g_es_ok && (g_es.find({key.instance, kBem, kInfo[k].group}) ||
                    g_es.find({key.instance, kInfo[k].type, kInfo[k].group})))
        return true;
    return false;
}

// F5 (BUG-0769): creature.mode host (the host's session setting): every guest plays the host's cell and creature
bool one_creature() { return settings::get(settings::kCreatureMode) == 1; }
static unsigned g_one_mine; // mine() answered with the host's creation for that reason (coop.creations)

bool explicitly_chosen(Kind k)
{
    if (k >= kKinds || !g_chosen[k] || !g_choice[k].instance)
        return false;
    bool guest = C.sess && C.sess->role() == net::Role::Client;
    if (guest && k != kUfo && one_creature())
        return false;
    if (!guest && k != kUfo && g_choice_epoch[k] != choice_epoch_now(k))
        return false;
    if (guest && k != kUfo && host_world_key(k, g_choice[k].instance) && !own_option(k, g_choice[k]))
        return false;
    if (g_choice_world_fix && guest && k != kUfo && !choice_here(k))
        return false;
    return true;
}

Option mine(Kind k)
{
    bool guest = C.sess && C.sess->role() == net::Role::Client;
    if (guest && k != kUfo && one_creature()) { // no own choice, no world record: the host's creation, also evolved
        g_one_mine++;
        auto h = g_applied.find({0, (uint8_t)k});
        Key a = h != g_applied.end() && h->second.orig.instance ? h->second.orig
                : k == kCreature                                ? avatar_species_key()
                                                                : cell_key();
        // Never match host/world species against guest's g_opts[k] (sequential IDs collide across profiles).
        return {a, "", true};
    }
    // BUG-0278: a choice of a creation of the host's world that is not one of ours (taken over from
    // an editor by 0.7.3.0) is not a choice; "the world's own" follows the host's creature
    bool chosen = g_chosen[k];
    if (chosen && !guest && k != kUfo && g_choice[k].instance && g_choice_epoch[k] != choice_epoch_now(k))
        chosen = false; // BUG-0344: a choice of another world (or before this stage): the world's own
    if (chosen && guest && k != kUfo && g_choice[k].instance &&
        host_world_key(k, g_choice[k].instance) && !own_option(k, g_choice[k]))
        chosen = false;
    if (g_choice_world_fix && chosen && guest && k != kUfo && g_choice[k].instance && !choice_here(k))
        chosen = false; // BUG-0638: chosen in another world: this world's default
    if (chosen && guest && k != kUfo && !g_choice[k].instance) {
        // BUG-1848: consult per-world worlds.ini record BEFORE falling back to global choices.ini 00000000;
        // only apply global 00000000 ("the world's own") when this world has no recorded choice (or a session-only reset is active).
        const bool session_reset = g_session_host_epoch[k] != kNoEpoch &&
                                   g_session_host_epoch[k] == choice_epoch_now(k);
        if (!session_reset && g_guest_world_fix) {
            if (uint32_t rec = world_record(k, modes::current_world())) {
                for (auto& o : g_opts[k])
                    if (o.key.instance == rec)
                        return o;
                if (const char* pn = g_diet_premades_fix
                                         ? diet_premade_name({rec, kInfo[k].type, kInfo[k].group})
                                         : nullptr)
                    return {{rec, kInfo[k].type, kInfo[k].group}, pn};
            }
        }
        auto h = g_applied.find({0, (uint8_t)k});
        Key a = h != g_applied.end() && h->second.orig.instance ? h->second.orig
                : k == kCreature                                ? avatar_species_key()
                                                                : cell_key();
        return {a, "", true}; // shown as "the world's own"
    }
    if (chosen && (k != kUfo || g_choice[k].instance)) {
        for (auto& o : g_opts[k])
            if (o.key == g_choice[k] || (k == kUfo && o.key.instance == g_choice[k].instance))
                return o;
        if (const char* pn = g_diet_premades_fix ? diet_premade_name(g_choice[k]) : nullptr)
            return {g_choice[k], pn}; // BUG-1476
        return {g_choice[k], g_choice[k].instance ? hex(g_choice[k].instance) : "", false};
    }
    auto named = [&](const Key& a) -> Option {
        for (auto& o : g_opts[k])
            if (o.key.instance == a.instance)
                return o;
        return {a, ""};
    };
    // a spaceship: everybody plays its own galaxy, the ship of its own empire
    if (k == kUfo) {
        Key u = ufo_key();
        return u.instance ? named(u) : Option{};
    }
    // BUG-0345: a guest's default is its own creation only in a world it played it in
    if (guest && g_guest_world_fix && !g_opts[k].empty()) {
        if (uint32_t rec = world_record(k, modes::current_world()))
            for (auto& o : g_opts[k])
                if (o.key.instance == rec)
                    return o;
        if (g_follow_fix && g_follow[k].instance && g_follow_epoch[k] == choice_epoch_now(k))
            return {g_follow[k], "", true}; // BUG-0508: the host's evolved species, in place
        auto h = g_applied.find({0, (uint8_t)k});
        if (h != g_applied.end() && h->second.orig.instance)
            return {h->second.orig, "", true}; // the host's creation: the world's species
        Key a = k == kCreature ? avatar_species_key() : cell_key();
        if (a.instance && (!own_option(k, a) || host_world_key(k, a.instance)))
            return {a, "", true};
        return {};
    }
    // default: a guest plays its newest creation; the host keeps the one of its world
    if (guest && !g_opts[k].empty())
        return g_opts[k].front();
    if (guest && g_follow_fix && g_follow[k].instance && g_follow_epoch[k] == choice_epoch_now(k))
        return {g_follow[k], "", true}; // BUG-0508: the host's evolved species, in place
    Key a = k == kCreature ? avatar_species_key() : cell_key();
    if (a.instance)
        return guest ? Option{a, "", true} : named(a);
    return {};
}

// ---- bundle serialization ----
std::vector<uint8_t> pack(const Bundle& b)
{
    // BUG-0559: the description of each part the models use goes with them (the receiver picks a part
    // like it when its game lacks one); a receiver of 0.7.6 registers them in a group nobody asks for
    std::vector<dbpf::Record> recs = b.recs;
    bool has_desc = false;
    for (auto& r : recs)
        has_desc |= r.key.group == kPartDescGroup;
    if (!has_desc)
        add_part_descs(b.key, recs);
    net::Writer w;
    w.u32(b.key.instance); w.u32(b.key.type); w.u32(b.key.group);
    w.u16((uint16_t)recs.size());
    for (auto& r : recs) {
        w.u32(r.key.type); w.u32(r.key.group); w.u32(r.key.instance);
        w.u32((uint32_t)r.data.size());
        for (uint8_t c : r.data)
            w.u8(c);
    }
    if (modsdk_hooks::has_hooks(SC_HOOK_CREATION_SERIALIZE)) {
        ScEvCreationSerialize ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.direction = 0u; // outbound_pack
        ev.peer_id = (C.sess && C.sess->connected()) ? static_cast<uint32_t>(C.sess->my_id()) : 0u;
        ev.data_len = static_cast<uint32_t>(w.data.size());
        ev.creation_key = {b.key.instance, b.key.type, b.key.group};
        ev.flags = 0u;
        ev.data = w.data.empty() ? nullptr : w.data.data();
        if (modsdk_hooks::dispatch(SC_HOOK_CREATION_SERIALIZE, &ev) == SC_HOOK_BLOCK)
            return {};
    }
    return w.data;
}

bool unpack(const std::vector<uint8_t>& d, Bundle& b)
{
    b.recs.clear();
    net::Reader r(d.data(), d.size());
    b.key.instance = r.u32(); b.key.type = r.u32(); b.key.group = r.u32();
    uint16_t n = r.u16();
    if (!r.ok())
        return false;
    if (n > model_paint::kMaxBundleRecords) {
        bool allow_over = false;
        if (n <= 4096u && modsdk_hooks::has_hooks(SC_HOOK_VALIDATION_POLICY)) {
            ScEvValidationPolicy vev{};
            vev.struct_size = static_cast<uint32_t>(sizeof(vev));
            vev.peer_id = 0u;
            vev.check_kind = 1u; // complexity / record count
            vev.metric_value = static_cast<uint32_t>(n);
            vev.creation_key = {b.key.instance, b.key.type, b.key.group};
            vev.allow = 0u;
            if (modsdk_hooks::dispatch(SC_HOOK_VALIDATION_POLICY, &vev) == SC_HOOK_MODIFIED && vev.allow != 0u)
                allow_over = true;
        }
        if (!allow_over)
            return false;
    }
    for (int i = 0; i < n && r.ok(); i++) {
        dbpf::Record rec;
        rec.key.type = r.u32(); rec.key.group = r.u32(); rec.key.instance = r.u32();
        uint32_t sz = r.u32();
        if (!r.ok() || sz > (4u << 20) || sz > r.left())
            return false;
        rec.data.resize(sz);
        if (sz)
            r.raw(rec.data.data(), sz);
        b.recs.push_back(std::move(rec));
    }
    const bool ok = r.ok() && r.left() == 0;
    if (ok && modsdk_hooks::has_hooks(SC_HOOK_CREATION_SERIALIZE)) {
        ScEvCreationSerialize ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.direction = 1u; // inbound_unpack
        ev.peer_id = 0u;
        ev.data_len = static_cast<uint32_t>(d.size());
        ev.creation_key = {b.key.instance, b.key.type, b.key.group};
        ev.flags = 0u;
        ev.data = d.empty() ? nullptr : d.data();
        if (modsdk_hooks::dispatch(SC_HOOK_CREATION_SERIALIZE, &ev) == SC_HOOK_BLOCK) {
            b.recs.clear();
            return false;
        }
    }
    return ok;
}

static bool bundle_has_model(Kind k, const Bundle& b)
{
    return std::any_of(b.recs.begin(), b.recs.end(), [&](const dbpf::Record& r) {
        return (r.key.type == kBem || r.key.type == kInfo[k].type) && r.key.instance == b.key.instance &&
               !r.data.empty();
    });
}

// BUG-0921: a player's creation bundle carries its pictures (png in the model group and the thumbnail group +1).
// The guest registers the host's bundle under the host's own key above every package (world_*.package): that copy
// answers for the species of the host's world, and without a picture in it the guest's Tribe roster drew a white
// square for every member (the host's own species picture of BUG-0643 is only registered under the host's key when
// nothing answers for that key yet, and the bundle always came first). Off: the model and the metadata only (0.7.11)
static bool g_bundle_png_fix = true;
COOP_FIX("creations.bundle_png", "BUG-0921", g_bundle_png_fix, "creations: a player's creation bundle carries its pictures (the Tribe roster's portraits of the host's species made in the session)");
// BUG-0802: a rename of a creation whose model is not in our EditorSaves (a partner's or an imported cell played as our
// own: its model is in the package it came from) saves only a new metadata record there; that bundle went out as it
// was and the host built a cell of a key without a model (fault at 0xE83EC8). Now a bundle without its model takes the
// model from the game's own resources (the package that has it), else from the records kept of an applied creation
// (BUG-0370), else it has no records (the next round tries again; never sent), and a received bundle with records but
// no model is refused (the player keeps the look it had). Off: 0.7.12.
static bool g_meta_only_fix = true;
COOP_FIX("creations.meta_only", "BUG-0802", g_meta_only_fix, "creations: a renamed creation whose model came from elsewhere is sent with its model, and a creation without its model is not built (the host crashed at 0xE83EC8)");
static unsigned g_meta_filled, g_meta_waits, g_meta_refused; // tests: models added from the game / kept, bundles held, refused
static const std::vector<dbpf::Record>* old_records(uint32_t inst);
bool make_bundle(Kind k, const Key& key, Bundle& b)
{
    b.key = key;
    if (!key.instance)
        return false;
    auto has_bem = [&] {
        for (auto& r : b.recs)
            if (r.key.type == kBem && r.key.instance == key.instance && !r.data.empty())
                return true;
        return false;
    };
    auto has_xml_model = [&] {
        for (auto& r : b.recs)
            if (r.key.type == kInfo[k].type && r.key.instance == key.instance && !r.data.empty())
                return true;
        return false;
    };
    if (g_es_ok) {
        const dbpf::Package& pk = g_es;
        for (auto& e : pk.entries()) {
            bool png = g_bundle_png_fix && e.key.type == kPng && e.size <= (1u << 20) &&
                       (e.key.group == kInfo[k].group || e.key.group == kInfo[k].group + 1);
            if (e.key.instance != key.instance || (e.key.type != kBem && e.key.type != kMeta && !png))
                continue;
            if (e.key.group != kInfo[k].group && !png)
                continue;
            dbpf::Record r;
            r.key = e.key;
            if (pk.read(e, r.data))
                b.recs.push_back(std::move(r));
        }
        // Allow non-empty XML model records (.crt/.cll/.ufo) from EditorSaves when no kBem exists.
        if (!has_bem()) {
            if (const dbpf::Entry* xe = pk.find({key.instance, kInfo[k].type, kInfo[k].group})) {
                dbpf::Record r;
                r.key = xe->key;
                if (pk.read(*xe, r.data) && !r.data.empty())
                    b.recs.push_back(std::move(r));
            }
        }
    }
    // If EditorSaves yielded no records (e.g. Pollination.package Sporepedia download or Shared Library
    // ImportPNG), fall back to records_from_game unless this is a base-game premade every install has.
    if (b.recs.empty() && !diet_premade_name(key)) {
        std::wstring loc;
        if (!record_db_location(key, loc) || !is_base_game_package(loc))
            records_from_game(key, b.recs);
    }
    // CORE-06: include the captain's .prop record ({instance, 0x00B1B104, prop_group}, with kPropNewer stripped)
    // from EditorSaves/Pollination so 0x7C shadow packages preserve captain rank/XP/stats/gear.
    if (k == kCreature) {
        const uint32_t pg = captain::prop_group(kInfo[k].group);
        bool has_prop = false;
        for (const auto& r : b.recs) {
            if (r.key.instance == key.instance && r.key.type == captain::kPropType && r.key.group == pg) {
                has_prop = true;
                break;
            }
        }
        if (!has_prop) {
            std::vector<uint8_t> clean_prop;
            if (read_own_captain_prop({key.instance, kInfo[k].type, kInfo[k].group}, clean_prop))
                b.recs.push_back({{key.instance, captain::kPropType, pg}, std::move(clean_prop)});
        }
    }
    bool model = has_bem() || has_xml_model(); // pictures alone are no creation
    if (!model && g_meta_only_fix && !b.recs.empty()) { // BUG-0802: metadata without its model
        std::vector<dbpf::Record> found;
        if (records_from_game({key.instance, kBem, kInfo[k].group}, found))
            for (auto& r : found)
                if (r.key.type == kBem && r.key.instance == key.instance && !r.data.empty()) {
                    b.recs.push_back(std::move(r));
                    model = true;
                }
        if (!model) {
            found.clear();
            if (records_from_game(key, found))
                for (auto& r : found)
                    if ((r.key.type == kBem || r.key.type == kInfo[k].type) && r.key.instance == key.instance &&
                        !r.data.empty()) {
                        b.recs.push_back(std::move(r));
                        model = true;
                    }
        }
        if (!model)
            if (auto* old = old_records(key.instance))
                for (auto& r : *old)
                    if ((r.key.type == kBem || r.key.type == kInfo[k].type) && !r.data.empty()) {
                        b.recs.push_back(r);
                        model = true;
                    }
        if (model)
            g_meta_filled++;
        else
            g_meta_waits++;
    }
    if (!model)
        std::erase_if(b.recs, [](const dbpf::Record& r) { return r.key.type == kPng; });
    if (!model && g_meta_only_fix)
        b.recs.clear(); // never a creation without its model
    return true;
}

// ---- registering a package with the game's resource manager (docs/re/creations.md §3) ----
// BUG-0996 (docs/re/creations.md#creations-package-close): a package that failed to open or register, or that was
// dropped (a newer version, the session end's world packages), stayed allocated with its file open for the process:
// the next write of the same name failed and package_for fell back to "<name>_2.package" ... ("_49", then "cannot
// write the package"). Now our reference is given back once nobody else holds one: GetRefCount (vt 0x10) == 1 (ours,
// after RegisterDatabase(false) released the manager's), Close (vt 0x1C) and Release ((db+4) vt[1]: at 0 the
// scalar deleting dtor, whose Shutdown closes the file too). Dropped packages wait kCloseAfter s and are released
// outside the frame. `coop.fix creations.package_close off`: kept open (0.7.13).
static bool g_pkg_close_fix = true;
COOP_FIX("creations.package_close", "BUG-0996", g_pkg_close_fix, "creations: a dropped or failed creation package is closed and released (its file can be written again)");
constexpr double kCloseAfter = 2.0;
struct Closing {
    void* db;
    double at;
    int tries = 0;
};
static std::vector<Closing> g_closing;
static bool g_close_queued;
static double g_menu_idle_since = -1.0;
static unsigned g_pkgs_closed, g_pkgs_close_kept, g_pkg_renames;
static bool package_held(void* db); // (below: g_pkgs, g_applied, g_world_pkgs, g_species_db, g_model_pkgs, captain)

static bool baker_busy()
{
    if (!a_BakeMgrGet)
        return true; // fail safe when IBakeManager::Get is unavailable
    void* bm = cdecl_call<void*>(a_BakeMgrGet);
    if (!bm || !skg::readable(bm, 0x2D0))
        return false;
    // Verified EP1 IBakeManager vt+0x28 (0x00416EA0) returns active (+0x259/+0x2C4) + queued (+0xC8) bake count.
    if (void* vt = *(void**)bm; vt && skg::readable((uint8_t*)vt + 0x28, 4))
        return vcall<int>(bm, 0x28 / 4) > 0;
    return *(const uint8_t*)((const uint8_t*)bm + 0x259) != 0 ||
           *(const uint8_t*)((const uint8_t*)bm + 0x2C4) != 0;
}

// Immediate close/release ONLY for a DBPF that failed Open/RegisterDatabase before any worker thread could see it.
static bool release_unexposed_package(void* db)
{
    if (!db || package_held(db) || vcall<int>(db, 0x10 / 4) != 1)
        return false;
    vcall<bool>(db, 0x1C / 4);       // Close
    vcall<int>((uint8_t*)db + 4, 1); // Release -> 0: deleting dtor
    g_pkgs_closed++;
    return true;
}

// Safe retirement of a previously registered read-only DBPF: never Close/Release mid-stage while
// SPEditorBaker or GetResourceAsync can hold raw PFRecordRead::mpParent without AddRef (audit #319 #2).
static bool release_retired_package(void* db, double menu_idle_s)
{
    if (!db)
        return false;
    const bool in_menu = game::mode_id() == modes::kMenu;
    const bool held = package_held(db);
    const int refs = vcall<int>(db, 0x10 / 4);
    if (!dbpf_retire_fence_ready(in_menu, baker_busy(), held, refs, menu_idle_s))
        return false;
    vcall<bool>(db, 0x1C / 4);       // Close
    vcall<int>((uint8_t*)db + 4, 1); // Release -> 0: deleting dtor
    g_pkgs_closed++;
    return true;
}

static void close_run(void*)
{
    g_close_queued = false;
    double now = H->time_seconds();
    if (game::mode_id() != modes::kMenu || baker_busy()) {
        g_menu_idle_since = -1.0;
        return;
    }
    if (g_menu_idle_since < 0.0)
        g_menu_idle_since = now;
    const double menu_idle_s = now - g_menu_idle_since;
    for (auto it = g_closing.begin(); it != g_closing.end();) {
        if (now < it->at) {
            ++it;
            continue;
        }
        if (release_retired_package(it->db, menu_idle_s)) {
            it = g_closing.erase(it);
        } else {
            it->at = now + kCloseAfter;
            ++it;
        }
    }
}
static void close_tick(double now)
{
    if (game::mode_id() != modes::kMenu || baker_busy()) {
        g_menu_idle_since = -1.0;
        return;
    }
    if (g_menu_idle_since < 0.0)
        g_menu_idle_since = now;
    if (g_close_queued || g_closing.empty() || now - g_menu_idle_since < 5.0)
        return;
    for (auto& c : g_closing)
        if (now >= c.at) {
            g_close_queued = true;
            H->run_outside_frame(close_run, nullptr);
            return;
        }
}
static void* register_package(const std::wstring& path, int priority)
{
    if (!a_OpNew || !a_DbCtor || !a_RmPtr)
        return nullptr;
    void* rm = *(void**)a_RmPtr;
    if (!rm)
        return nullptr;
    void* db = cdecl_call<void*>(a_OpNew, 0x388u, "SporeCoop creation", 0, 0, 0, 0);
    if (!db)
        return nullptr;
    thiscall<void*>(a_DbCtor, db, (const wchar_t*)path.c_str(), (void*)nullptr);
    vcall<int>((uint8_t*)db + 4, 0);   // AddRef
    vcall<bool>(db, 0x04 / 4);          // Initialize
    if (!vcall<bool>(db, 0x18 / 4, 1, 6, false)) { // Open(read, default, not lazy)
        g_last_error = "Open failed";
        if (g_pkg_close_fix)
            release_unexposed_package(db); // BUG-0996 (never registered: nobody else saw it)
        return nullptr;
    }
    bool ok = false;
    {
        RmListLock lock(rm); // Audit #319 #2: serialize RegisterDatabase scan/insert with RM+0x2C mutex
        ok = vcall<bool>(rm, 0x50 / 4, true, db, priority);
    }
    if (!ok) {
        g_last_error = "RegisterDatabase failed";
        if (g_pkg_close_fix)
            release_unexposed_package(db); // BUG-0996 (not registered: nobody else saw it)
        return nullptr;
    }
    g_registered++;
    return db;
}

static void unregister_package(void* db)
{
    void* rm = a_RmPtr ? *(void**)a_RmPtr : nullptr;
    if (rm && db) {
        RmListLock lock(rm); // Audit #319 #2: guard lockless RegisterDatabase(false) walk at EP1 0x008E1000
        vcall<bool>(rm, 0x50 / 4, false, db, 0);
    }
}

// Packages we registered, by file: a bundle applied again (the same version after a rejoin) uses
// its registered package. Writing the file again failed while the game had it open, and the
// creation was then not applied at all (the partner's puppet fell back to the own avatar's body).
static std::map<std::wstring, void*> g_pkgs;
std::map<std::pair<uint8_t, uint32_t>, WorldPkg> g_world_pkgs; // (kind, original instance)

// guest: a key the host's world uses for a creation of the host (registered here above our own My
// Creations, so the host's creation answers for it)
static bool host_world_key(Kind k, uint32_t inst)
{
    if (g_world_pkgs.count({(uint8_t)k, inst}))
        return true;
    auto h = g_applied.find({0, (uint8_t)k});
    if (h != g_applied.end() && h->second.orig.instance == inst)
        return true;
    return k == kCreature && (g_remap.count(inst) || g_species_db.count(inst));
}
// BUG-0055: the session end drops them (a guest's own creation of the same key is its own again).
// `coop.creations worlddrop off` keeps them registered for the rest of the process (tests).
bool g_world_drop = true;
COOP_FIX("creations.world_drop", "BUG-0055", g_world_drop, "creations: the host's world creations are dropped at the session end (coop.creations worlddrop)");
unsigned g_world_dropped;

// BUG-0370: a player's creature replaced by a newer one (its editor, the co-op window's arrows) is
// unregistered at once on every machine, while creatures of it can still be in the host's world (a
// puppet's leftover a world share or a save brought back): the host sent such an NPC, the guest
// asked for its species and the host answered "not found here", so the NPC was missing on the guest
// until the next world share. The records of every player creature applied here are kept by their
// instance (the newest kKeepOld) and the host answers from them when the game no longer finds the
// key.
constexpr size_t kKeepOld = 24;
static std::map<uint32_t, std::vector<dbpf::Record>> g_old_recs; // instance -> its records (renamed)
static std::deque<uint32_t> g_old_order;
static unsigned g_old_served;
static const std::vector<dbpf::Record>* old_records(uint32_t inst)
{
    auto it = g_old_recs.find(inst);
    return it != g_old_recs.end() ? &it->second : nullptr;
}
static void keep_records(uint32_t inst, const std::vector<dbpf::Record>& recs)
{
    if (!inst || recs.empty() || g_old_recs.count(inst))
        return;
    g_old_recs[inst] = recs;
    g_old_order.push_back(inst);
    while (g_old_order.size() > kKeepOld) {
        g_old_recs.erase(g_old_order.front());
        g_old_order.pop_front();
    }
}

void* package_for(std::wstring path, const std::vector<dbpf::Record>& recs, int priority,
                         std::wstring* used)
{
    // BUG-1746: never write or register a 0-record DBPF package
    if (recs.empty())
        return nullptr;
    auto it = g_pkgs.find(path);
    if (it != g_pkgs.end()) {
        if (used)
            *used = path;
        return it->second;
    }
    std::vector<uint8_t> file = dbpf::write(recs);
    if (!write_file(path, file)) { // in use (a package we stopped using is still open): another name
        std::wstring base = path.substr(0, path.size() - 8); // without ".package"
        bool ok = false;
        for (int n = 2; n < 50 && !ok; n++) {
            path = base + L"_" + std::to_wstring(n) + L".package";
            ok = !g_pkgs.count(path) && write_file(path, file);
        }
        if (!ok)
            return nullptr;
        g_pkg_renames++; // (BUG-0996: the old file of that name is still open)
    }
    void* db = register_package(path, priority);
    if (db) {
        g_pkgs[path] = db;
        // VIS-04: evict stale g_model_use cache verdicts for any newly registered creation instance
        for (const auto& r : recs) {
            for (uint8_t mk = 0; mk < (uint8_t)kMkKinds; ++mk)
                g_model_use.erase({mk, r.key.instance});
        }
    }
    if (db && used)
        *used = path;
    return db;
}

static std::vector<void*> g_unreg_pending;
static bool g_unreg_queued = false;

static void unreg_packages_task(void*)
{
    g_unreg_queued = false;
    std::vector<void*> todo;
    todo.swap(g_unreg_pending);
    const double close_at = H ? H->time_seconds() + kCloseAfter : 0.0;
    for (void* db : todo) {
        if (!db)
            continue;
        unregister_package(db);
        if (g_pkg_close_fix && H) { // BUG-0996 & audit #319 #4: deduplicate before queueing for menu-fence retirement
            bool already = std::any_of(g_closing.begin(), g_closing.end(),
                                       [db](const Closing& c) { return c.db == db; });
            if (!already)
                g_closing.push_back({db, close_at});
        }
    }
}

void drop_package(void* db)
{
    if (!db)
        return;
    for (auto it = g_pkgs.begin(); it != g_pkgs.end();)
        it = it->second == db ? g_pkgs.erase(it) : std::next(it);
    if (std::find(g_unreg_pending.begin(), g_unreg_pending.end(), db) != g_unreg_pending.end())
        return;
    if (!H) {
        unregister_package(db);
        return;
    }
    g_unreg_pending.push_back(db);
    if (!g_unreg_queued) {
        g_unreg_queued = true;
        H->run_outside_frame(unreg_packages_task, nullptr);
    }
}
static bool g_slot_cache_fix = true;
COOP_FIX("creations.slot_cache", "BUG-1434", g_slot_cache_fix,
         "creations: persist host world creation packages per co-op slot and mount below EditorSaves when loading that slot after restart");
static std::string g_active_cache_key;
static std::string g_mounted_cache_key;
static std::vector<void*> g_slot_cache_dbs;
static std::map<std::string, std::vector<dbpf::Record>> g_session_cache_recs;
static unsigned g_slot_cache_written = 0, g_slot_cache_mounted = 0;

static std::string slot_cache_key(const std::string& host, const std::string& planet)
{
    if (host.empty() && planet.empty())
        return {};
    std::string norm;
    norm.reserve(host.size() + 1 + planet.size());
    for (unsigned char c : host)
        norm.push_back((char)tolower(c));
    norm.push_back('/');
    for (unsigned char c : planet)
        norm.push_back((char)tolower(c));
    char buf[16];
    snprintf(buf, sizeof buf, "%08x", fnv(norm.data(), norm.size()));
    return buf;
}

static std::string hex8(uint32_t v)
{
    char b[16];
    snprintf(b, sizeof b, "%08x", v);
    return b;
}

static void write_slot_cache_file(const std::string& key, const std::string& fname, const std::vector<dbpf::Record>& recs)
{
    if (!g_slot_cache_fix || key.empty() || fname.empty() || recs.empty() || !find_paths())
        return;
    std::wstring root = g_dir + L"\\slot_cache";
    CreateDirectoryW(root.c_str(), nullptr);
    std::wstring dir = root + L"\\" + wide(key.c_str());
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring path = dir + L"\\" + wide(fname.c_str());
    std::vector<uint8_t> bytes = dbpf::write(recs);
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) &&
        !(a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        (((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow) == bytes.size())
        return;
    if (write_file(path, bytes))
        g_slot_cache_written++;
}

static void record_slot_cache(const std::string& fname, const std::vector<dbpf::Record>& recs)
{
    if (!g_slot_cache_fix || fname.empty() || recs.empty())
        return;
    if (g_session_cache_recs.size() < 64 || g_session_cache_recs.count(fname))
        g_session_cache_recs[fname] = recs;
    if (!g_active_cache_key.empty())
        write_slot_cache_file(g_active_cache_key, fname, recs);
}

void flush_slot_cache(const std::string& host, const std::string& planet)
{
    if (!g_slot_cache_fix)
        return;
    std::string key = slot_cache_key(host, planet);
    if (key.empty())
        return;
    g_active_cache_key = key;
    for (const auto& [fname, recs] : g_session_cache_recs)
        write_slot_cache_file(key, fname, recs);
}

void unmount_slot_cache()
{
    if (!g_slot_cache_dbs.empty()) {
        std::vector<void*> dbs;
        dbs.swap(g_slot_cache_dbs);
        for (void* db : dbs)
            drop_package(db);
    }
    g_mounted_cache_key.clear();
}

void mount_slot_cache(const std::string& host, const std::string& planet)
{
    if (!g_slot_cache_fix || !find_paths())
        return;
    std::string key = slot_cache_key(host, planet);
    if (key.empty()) {
        unmount_slot_cache();
        return;
    }
    if (key == g_mounted_cache_key && !g_slot_cache_dbs.empty())
        return;
    unmount_slot_cache();
    std::wstring dir = g_dir + L"\\slot_cache\\" + wide(key.c_str());
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*.package").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    unsigned mounted = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        if (mounted >= 64)
            break;
        std::wstring path = dir + L"\\" + fd.cFileName;
        if (void* db = register_package(path, kPrioSlotCache)) {
            g_slot_cache_dbs.push_back(db);
            mounted++;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (mounted > 0) {
        g_mounted_cache_key = key;
        g_slot_cache_mounted += mounted;
        H->log(M, SK_INFO, "creations: mounted %u cached host package(s) for %s/%s (slot_cache/%s, prio=%d)", mounted,
               host.c_str(), planet.c_str(), key.c_str(), kPrioSlotCache);
    }
}

static bool package_held(void* db)
{
    for (auto& [p, d] : g_pkgs)
        if (d == db)
            return true;
    for (auto& [k, a] : g_applied)
        if (a.db == db)
            return true;
    for (auto& [k, w] : g_world_pkgs)
        if (w.db == db)
            return true;
    for (auto& [inst, d] : g_species_db)
        if (d == db)
            return true;
    for (auto& [sh, d] : g_line_pkgs)
        if (d == db)
            return true;
    for (void* d : g_model_pkgs)
        if (d == db)
            return true;
    for (void* d : g_slot_cache_dbs)
        if (d == db)
            return true;
    if (captain_package_held(db))
        return true;
    return false;
}

// BUG-0469: every model the mod makes this game build from a key it did not create itself (a civ
// mirror vehicle, a building of a city, a host ship) gets this check: the key is in this game AND
// every part / paint id the model names is here. Ids this game lacks are shown as substitutes in a
// copy of the model's records, which is registered at once under the model's OWN key, above every
// package the game has (kPrioModel), so no key of ours is passed to the game or can reach a save; a
// model with an id that has no substitute (or whose key cannot be shadowed) is refused, the caller
// uses the game's own default or waits. Each unknown id is logged once per session.
static bool same_path(const wchar_t* a, const std::wstring& b);

// the database that answers `k` is the package at `path` (our copy of the model's records): what the
// game builds for that key is our copy, not the record the original package holds (BUG-0469 review).
// FindDatabase walks the priority-sorted list highest first and probes OpenRecord (no global key
// index, docs/re/creations.md §3), so a package registered last at the highest priority answers.
static bool model_shadow_answers(const std::wstring& path, const Key& k)
{
    void* rm = a_RmPtr ? *(void**)a_RmPtr : nullptr;
    uint32_t key[3] = {k.instance, k.type, k.group}, real[3] = {};
    void* db = rm ? vcall<void*>(rm, 0x30 / 4, (const uint32_t*)key, real, (void*)nullptr) : nullptr; // FindRecord
    if (!db)
        return false;
    return same_path(vcall<const wchar_t*>(db, 0x28 / 4), path); // GetLocation (as find_paths)
}

static bool same_path(const wchar_t* a, const std::wstring& b)
{
    if (!a || !a[0])
        return false;
    size_t i = 0;
    for (; a[i] && i < b.size(); i++) {
        wchar_t x = a[i], y = b[i];
        if (x >= L'A' && x <= L'Z')
            x = (wchar_t)(x - L'A' + L'a'); // Windows paths: case is not part of a path
        if (y >= L'A' && y <= L'Z')
            y = (wchar_t)(y - L'A' + L'a');
        if (x != y)
            return false;
    }
    return a[i] == 0 && i == b.size();
}
std::map<std::pair<uint8_t, uint32_t>, Model> g_model_use; // (kind, instance) -> the verdict
static std::set<std::pair<uint64_t, uint32_t>> g_model_logged;    // (kind+model, id) already logged
static unsigned g_models_checked, g_models_same, g_models_substituted, g_models_refused, g_models_unreadable;

Model ensure_model(const Key& model, ModelKind kind, bool /*allow_copy*/)
{
    if (!g_all_kinds_fix || !model.instance)
        return {Model::kSame, model}; // 0.7.3.5 (the key as the caller got it), or the game's own design
    auto id = std::make_pair((uint8_t)kind, model.instance);
    auto it = g_model_use.find(id);
    if (it != g_model_use.end())
        return it->second;
    const char* name = kModelInfo[kind].name;
    auto remember = [&](const Model& m) {
        g_models_checked++;
        g_model_use[id] = m;
        return m;
    };
    auto log_unknown = [&](const std::vector<uint32_t>& ids, const char* what) {
        for (uint32_t uid : ids) {
            if (!g_model_logged.insert({((uint64_t)kind << 32) | model.instance, uid}).second)
                continue; // once per session
            H->log(M, SK_INFO, "creations: content: %s model %08X %s %08X unknown here: this game does not have it",
                   name, model.instance, what, uid);
        }
    };
    auto refuse = [&]() {
        g_models_refused++;
        return remember(Model{}); // kRefused, {}
    };
    if (!key_exists(model)) {
        // VIS-04: do NOT cache kRefused when !key_exists (the creation package may still be arriving
        // over the network); log once per (kind, instance) and let future calls re-check cleanly.
        if (g_model_logged.insert({((uint64_t)kind << 32) | model.instance, 0u}).second) {
            g_models_refused++;
            H->log(M, SK_INFO, "creations: content: %s model %08X is not in this game", name, model.instance);
        }
        return Model{};
    }
    std::vector<dbpf::Record> recs;
    bool have_model = records_from_game(model, recs);
    if (have_model) {
        have_model = false;
        for (auto& r : recs)
            have_model |= r.key.type == kBem;
    }
    if (have_model && modsdk_hooks::has_hooks(SC_HOOK_CREATION_BAKE)) {
        uint32_t total_bytes = 0u;
        for (const auto& r : recs)
            total_bytes += static_cast<uint32_t>(r.data.size());
        ScEvCreationBake bev{};
        bev.struct_size = static_cast<uint32_t>(sizeof(bev));
        bev.peer_id = 0u;
        bev.creation_key = {model.instance, model.type, model.group};
        bev.part_count = static_cast<uint32_t>(recs.size());
        bev.payload_bytes = total_bytes;
        bev.is_remote_puppet = 1u;
        if (modsdk_hooks::dispatch(SC_HOOK_CREATION_BAKE, &bev) == SC_HOOK_BLOCK)
            return refuse();
    }
    if (!have_model) {
        // the records of this key are not in a package we can read (a baked model, a database format
        // we do not parse): the key is built as it is, as 0.7.3.5 did (not verified, BUG-0469)
        if (!g_models_unreadable++)
            H->log(M, SK_WARN, "creations: content: %s model %08X: its records cannot be read here: built as it is",
                   name, model.instance);
        Model m{Model::kSame, model};
        g_models_same++;
        return remember(m);
    }
    std::vector<uint32_t> bad = unknown_part_ids(recs, kind), bad_paints;
    log_unknown(bad, "part");
    if (kind_paints(kind)) {
        bad_paints = unknown_paint_ids(recs);
        log_unknown(bad_paints, "paint");
    }
    if (bad.empty() && bad_paints.empty()) {
        Model m{Model::kSame, model};
        g_models_same++;
        return remember(m);
    }
    std::string whose = std::string("model ") + hex(model.instance);
    unsigned n = substitute_parts(recs, kind, whose, g_design_descs_fix ? &g_rx_descs : nullptr);
    if (kind_paints(kind))
        n += substitute_paints(recs, whose);
    std::vector<uint32_t> left = unknown_part_ids(recs, kind);
    if (!left.empty() || !find_paths()) {
        H->log(M, SK_WARN, "creations: content: %s model %08X: %u id(s) this game does not have cannot be shown here"
               ": not built here", name, model.instance, (unsigned)left.size());
        return refuse();
    }
    if (n == 0) {
        // Only unpatchable unknown paint(s) remained; keep the original model rather than refusing it.
        Model m{Model::kSame, model};
        g_models_same++;
        return remember(m);
    }
    // our copy of the model records, under the model's own key: the game builds our copy instead of
    // the record it finds for that key (BUG-0469 review: a key of our own, 0x7D......, would reach the
    // guest's save and no package would answer it after a restart).
    std::vector<dbpf::Record> copy = recs;
    std::wstring path = g_dir + L"\\model_" + std::to_wstring((int)kind) + L"_" + std::to_wstring(model.instance) +
                        L".package", used = path;
    void* db = package_for(path, copy, kPrioModel, &used);
    bool shadowed = db && model_shadow_answers(used, model);
    if (!shadowed) {
        if (db)
            drop_package(db);
        g_last_error = "cannot put the model's copy above the game's own record";
        H->log(M, SK_WARN, "creations: content: %s model %08X: %s (%s): not built here", name, model.instance,
               g_last_error.c_str(), slotfs::narrow(used).c_str());
        return refuse();
    }
    if (std::find(g_model_pkgs.begin(), g_model_pkgs.end(), db) == g_model_pkgs.end())
        g_model_pkgs.push_back(db);
    Model m{Model::kSubstituted, model}; // the model's own key: the game builds our copy of it
    g_models_substituted++;
    H->log(M, SK_INFO, "creations: content: %s model %08X: %u id(s) shown as substitutes, our copy answers its key",
           name, model.instance, n);
    return remember(m);
}

bool content_all_kinds() { return g_all_kinds_fix; }

std::string content_status()
{
    char b[360];
    snprintf(b, sizeof b, "content checks=%u same=%u substituted=%u refused=%u unreadable=%u fix=%d\n"
             "lookalike parts=%u descriptions out=%u in=%u catalogue=%.0f ms species_data fixed=%u dropped=%u\n",
             g_models_checked, g_models_same, g_models_substituted, g_models_refused, g_models_unreadable,
             (int)g_all_kinds_fix, g_lookalikes, g_desc_out, g_desc_in, g_catalogue_ms, g_species_data_fixed,
             g_species_data_dropped);
    return b;
}

// BUG-1301 (WP-S2e): the host's ship registered under its own key above every game's My Creations (as the host's
// creature and cell are: the world's species) shadowed a guest's own ship of the same id (ids are per profile; the
// own editor's "Save New" of an edited ship keeps its key): the guest's own empire, which flies its own key, was drawn
// as the host's ship on the guest's game (the class of BUG-0278; the fork's BUG-9071). On: a guest whose My Creations
// hold a ship of that key does not register the host's ship under it (the host's ship is drawn from the shared
// 0x7C...... copy everywhere: its puppet, the fleet's mirrors); one registered before the guest saved such a ship goes
// at the next check. Off: registered (0.7.16 before WP-S2).
static bool g_ufo_own_fix = true;
COOP_FIX("creations.own_ship_key", "BUG-1301", g_ufo_own_fix,
         "space: the host's ship never shadows a guest's own ship of the same id on the guest's game");
static unsigned g_ufo_unshadowed;
static bool ufo_own_shadowed(Kind k, const Key& key)
{
    if (!g_ufo_own_fix || k != kUfo || !key.instance)
        return false;
    for (auto& o : g_opts[kUfo]) // (by instance: the empire's key and My Creations' may differ in type or group)
        if (o.key.instance == key.instance)
            return true;
    return false;
}
static void ufo_unshadow(uint32_t inst)
{
    auto it = g_world_pkgs.find({(uint8_t)kUfo, inst});
    if (it != g_world_pkgs.end()) {
        if (it->second.db)
            drop_package(it->second.db);
        g_world_pkgs.erase(it);
    }
    g_ufo_unshadowed++;
    H->log(M, SK_INFO, "creations: the host's ship %08X is not registered under its own key here: our own ship of that "
           "id stays ours (BUG-1301)", inst);
}
static void ufo_shadow_check()
{
    for (auto it = g_world_pkgs.begin(); it != g_world_pkgs.end();) {
        uint32_t inst = it->first.second;
        bool own = it->first.first == kUfo && ufo_own_shadowed(kUfo, {inst, kInfo[kUfo].type, kInfo[kUfo].group});
        ++it;
        if (own)
            ufo_unshadow(inst);
    }
}

static inline void notify_sdk_creation_transfer(uint32_t direction, uint32_t peer_id, const Key& k) noexcept
{
    if (!k.instance)
        return;
    const ScResourceKey sc_key{k.instance, k.type, k.group};
    modsdk_hooks::notify_creation_transfer(direction, peer_id, sc_key);
}

static inline Key peek_bundle_key(const std::vector<uint8_t>& data) noexcept
{
    if (data.size() < 12)
        return {};
    net::Reader r(data.data(), data.size());
    Key k{};
    k.instance = r.u32();
    k.type = r.u32();
    k.group = r.u32();
    return r.ok() ? k : Key{};
}

// a bundle arrived (or is our own): store it here under a collision-free instance and register it
static void apply(uint8_t owner, Kind k, uint32_t id, const std::vector<uint8_t>& data)
{
    Bundle b;
    if (!unpack(data, b)) {
        g_last_error = "bad bundle";
        return;
    }
    auto& ap = g_applied[{owner, (uint8_t)k}];
    if (ap.id == id && (ap.key.instance || (ap.unusable && !ap.retry)))
        return;
    if (g_meta_only_fix && !b.recs.empty() && !bundle_has_model(k, b)) { // BUG-0802: records without the model: nothing the game can build (0xE83EC8); the old look stays
        g_meta_refused++;
        g_last_error = "received a creation without its model";
        H->log(M, SK_WARN, "creations: player %u's %s %08X came without its model (%u record(s)): not built here (BUG-0802)",
               owner, kInfo[k].name, b.key.instance, (unsigned)b.recs.size());
        return;
    }
    std::string name;
    for (auto& r : b.recs)
        if (r.key.type == kMeta) {
            std::string author;
            dbpf::metadata_names(r.data, author, name);
        }
    // BUG-0508: a guest that played the host's previous creation as the world's species follows it
    // BUG-1883: skip Cell in-place follow when own_progress or Cell Rivals is active (preserve shared-DNA/host mode)
    bool follow = false;
    const bool cell_own_skip = k == kCell && (own_progress::active() || rivals::active_in_mode(modes::kCell));
    if (g_follow_fix && !cell_own_skip && owner == 0 && k != kUfo && C.sess && C.sess->role() == net::Role::Client &&
        ap.orig.instance && b.key.instance && !(b.key == ap.orig) && g_opts[k].empty() && !g_chosen[k]) {
        Key before = mine(k).key;
        if (!before.instance)
            before = g_seen_own[k];
        follow = before == ap.orig || (g_follow[k] == ap.orig && g_follow_epoch[k] == choice_epoch_now(k));
    }
    const uint32_t orig_before = ap.orig.instance;
    Key use = b.key;
    void* old = ap.db;
    void* db = nullptr;
    bool unusable = false;
    bool transient = false;
    const char* noun = k == kCreature ? "creature" : k == kCell ? "cell" : "UFO";
    unsigned miss = ensure_content(b.recs, mk_of(k), "player " + std::to_string(owner) + "'s " + noun + " '" + name + "'");
    if (!miss && !b.recs.empty() && (!C.sess || owner != C.sess->my_id()))
        library_on_partner_records(C.name_of ? C.name_of(owner) : "", name, kInfo[k].group, b.recs, true);
    if (miss) { // BUG-0452: its puppet falls back as for an unknown creation
        use = {};
        unusable = true;
        transient = !effects_manager_ready();
        if (!ap.retry) {
            g_unusable++;
            g_parts_refused += miss;
            H->log(M, SK_WARN, "creations: player %u's %s '%s' has %u part(s) this game does not have: "
                   "not built here (BUG-0452)", owner, noun, name.c_str(), miss);
            if (C.feed) {
                std::string owner_nm = C.name_of ? C.name_of(owner) : std::string(i18n::tr("a player"));
                const char* noun_tr = i18n::tr(noun);
                char b[256];
                snprintf(b, sizeof b,
                         i18n::tr("%s's %s uses parts this game does not have: shown as another %s here"),
                         owner_nm.c_str(), noun_tr, noun_tr);
                C.feed(b);
            }
        }
    } else if (!b.recs.empty()) {
        if (!find_paths()) {
            // ResourceManager / EditorSaves path not initialized yet: retry later rather than latching unusable.
            use = {};
            unusable = true;
            transient = true;
        } else {
            // the same id everywhere: owner + content hash (a new version after an editor = a new key)
            uint8_t seed[5] = {owner, (uint8_t)id, (uint8_t)(id >> 8), (uint8_t)(id >> 16), (uint8_t)(id >> 24)};
            uint32_t inst = 0x7C000000u | (fnv(seed, 5) & 0x00FFFFFFu);
            std::vector<dbpf::Record> recs = b.recs;
            for (auto& r : recs)
                if (r.key.instance == b.key.instance) {
                    r.key.instance = inst;
                    patch_meta_instance(r, b.key.instance, inst);
                }
            keep_records(inst, recs); // BUG-0370
            // the host's own creation is also its world's species: register it under the original
            // key too, above everybody's own My Creations (a guest may own another creation there).
            // A newer version under the same key replaces the older package (both at the same
            // priority, the older one could keep answering for the key).
            if (owner == 0 && C.sess && C.sess->role() == net::Role::Client && ufo_own_shadowed(k, b.key)) {
                ufo_unshadow(b.key.instance); // BUG-1301: our own ship of that id stays ours here
            } else if (owner == 0 && C.sess && C.sess->role() == net::Role::Client) {
                WorldPkg& wp = g_world_pkgs[{(uint8_t)k, b.key.instance}];
                if (wp.id != id) {
                    // CORE-06: never put captain .prop into kPrioWorld=2000 world package (it would shadow Guest's
                    // own EditorSaves .prop at priority 1000; Host captain .prop uses kKindHostProps at prio 500).
                    std::vector<dbpf::Record> world_recs;
                    world_recs.reserve(b.recs.size());
                    for (const auto& r : b.recs)
                        if (r.key.type != captain::kPropType)
                            world_recs.push_back(r);
                    std::wstring path = g_dir + L"\\world_" + std::to_wstring(k) + L"_" + std::to_wstring(id) + L".package";
                    if (void* wdb = package_for(path, world_recs, kPrioWorld)) {
                        if (wp.db && wp.db != wdb) {
                            drop_package(wp.db);
                            g_world_swaps++;
                        }
                        wp = {id, wdb};
                        record_slot_cache("world_" + std::to_string(k) + "_" + hex8(b.key.instance) + ".package", world_recs);
                    }
                }
            }
            std::wstring p = g_dir + L"\\p" + std::to_wstring(owner) + L"_" + std::to_wstring(k) + L"_" +
                             std::to_wstring(id) + L".package";
            db = package_for(p, recs, kPrioPlayer);
            if (!db) {
                g_last_error = "cannot write the package";
                return;
            }
            use.instance = inst;
            // CORE-07: only map local/Host world keys into g_ephemeral_orig, never remote peers' private EditorSaves IDs.
            if (is_local_or_host_owner(owner, C.sess ? C.sess->my_id() : 0u, C.sess != nullptr))
                note_ephemeral_orig(inst, b.key);
        }
    } else if (b.key.instance) {
        // Empty-records bundle (premade or guest playing host's world species).
        // On a guest, if another guest plays the host's species, resolve to the host's remapped 0x7C key so a
        // colliding local EditorSaves creation on this guest never hijacks that guest's puppet.
        if (!is_host() && owner != 0) {
            auto host = g_applied.find({0, (uint8_t)k});
            if (host != g_applied.end() && host->second.orig == b.key) {
                if (host->second.key.instance)
                    use = host->second.key;
                else if (host->second.unusable) {
                    use = {};
                    unusable = true;
                    transient = host->second.retry;
                }
            }
        }
        if (!unusable && !key_exists(use)) {
            // Host's world package or creation bundle may not have arrived yet: allow retry once ready.
            use = {};
            unusable = true;
            transient = !is_host();
            if (!ap.retry)
                g_unusable++;
        }
    }
    if (old && old != db)
        drop_package(old);
    ap.id = id;
    ap.key = use;
    ap.orig = b.key;
    ap.db = db;
    ap.name = name;
    ap.unusable = unusable;
    ap.retry = transient;
    if (transient)
        ap.pending_data = data;
    else
        ap.pending_data.clear();
    g_bundles_in++;
    H->log(M, SK_INFO, "creations: player %u %s = %08X/%08X/%08X '%s' (%u records)%s", owner, kInfo[k].name,
           use.instance, use.type, use.group, name.c_str(), (unsigned)b.recs.size(),
           unusable ? (transient ? ": not ready yet, will retry" : ": unknown here, not used") : "");
    // If the host's bundle just became ready on a guest, resolve any peer playing the host's species to host's 0x7C key.
    if (owner == 0 && !unusable && use.instance && !is_host()) {
        std::vector<uint8_t> resolved_peers;
        for (auto& [ok, other] : g_applied) {
            if (ok.first == 0 || ok.second != (uint8_t)k || other.db || !(other.orig == b.key))
                continue;
            if (!(other.key == use) || other.unusable || other.retry) {
                other.key = use;
                other.unusable = false;
                other.retry = false;
                other.pending_data.clear();
                resolved_peers.push_back(ok.first);
            }
        }
        if (C.appearance_changed)
            for (uint8_t pid : resolved_peers)
                C.appearance_changed(pid);
    }
    if (g_follow_fix && owner == 0 && k == kCreature && !unusable && orig_before && b.key.instance &&
        C.sess && C.sess->role() == net::Role::Client && orig_before != b.key.instance) {
        g_ps_from = {orig_before, b.key.type, b.key.group};
        g_ps_to = b.key;
    }
    if (follow && !unusable) {
        g_follow[k] = b.key;
        g_follow_epoch[k] = choice_epoch_now(k);
        g_follows++;
        H->log(M, SK_INFO, "creations: the host's %s changed %08X -> %08X: this game's world species follows it in place (BUG-0508)",
               kInfo[k].name, orig_before, b.key.instance);
    }
    if (!unusable && (!C.sess || owner != C.sess->my_id()))
        notify_sdk_creation_transfer(1u, static_cast<uint32_t>(owner), b.key.instance ? b.key : use);
    if (C.appearance_changed)
        C.appearance_changed(owner);
}

// ---- sending ----
constexpr size_t kChunk = 900;
void send_bundle(int to, uint8_t owner, Kind k, uint32_t id, const std::vector<uint8_t>& data);

// The records of a creation from the package file the game reads it from (any registered package:
// My Creations (DBPF), the Sporepedia cache Pollination.package (DBBF), one of ours). Read piece by
// piece: Pollination grows to hundreds of MB and the game has little address space left.
// BUG-0643: a creation's records go with its pictures (png); off: the model and the metadata only (0.7.8)
static bool g_png_fix = true;
COOP_FIX("creations.png", "BUG-0643", g_png_fix, "creations: the pictures of a creation go with it (the Tribe roster's member portraits on the guest)");
bool records_from_game(const Key& k, std::vector<dbpf::Record>& out)
{
    void* rm = a_RmPtr ? *(void**)a_RmPtr : nullptr;
    uint32_t key[3] = {k.instance, k.type, k.group}, real[3] = {};
    void* db = rm ? vcall<void*>(rm, 0x30 / 4, (const uint32_t*)key, real, (void*)nullptr) : nullptr; // FindRecord
    if (!db)
        return false;
    const wchar_t* loc = vcall<const wchar_t*>(db, 0x28 / 4); // GetLocation (as for EditorSaves)
    if (!loc || IsBadReadPtr(loc, 8) || !(loc[1] == L':' || loc[0] == L'\\'))
        return false;
    HANDLE f = CreateFileW(loc, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    auto read_at = [&](uint64_t off, uint32_t n, std::vector<uint8_t>& buf) {
        buf.resize(n);
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)off;
        DWORD rd = 0;
        return SetFilePointerEx(f, li, nullptr, FILE_BEGIN) && (n == 0 || (ReadFile(f, buf.data(), n, &rd, nullptr) && rd == n));
    };
    std::vector<uint8_t> hdr, idx, raw;
    dbpf::IndexInfo info;
    std::vector<dbpf::Entry> all;
    bool ok = read_at(0, 96, hdr) && dbpf::index_info(hdr.data(), hdr.size(), info) && info.size < (64u << 20) &&
              read_at(info.offset, info.size, idx) && dbpf::parse_index(idx.data(), idx.size(), info, all);
    for (auto& e : all) {
        // BUG-0643: and its pictures (png in the model group and the thumbnail group +1): the Tribe roster's member
        // portraits are the species' picture, a guest without them showed white squares
        bool png = g_png_fix && e.key.type == kPng && (e.key.group == k.group || e.key.group == k.group + 1);
        bool crt_sib = (k.type == kCreatureData || k.type == kBem) && k.group == kInfo[kCreature].group &&
                       e.key.type == kInfo[kCreature].type;
        bool cd_sib = (k.type == kInfo[kCreature].type || k.type == kBem) && k.group == kInfo[kCreature].group &&
                      e.key.type == kCreatureData;
        if (!ok || e.key.instance != k.instance || (e.key.group != k.group && !png) ||
            (e.key.type != kBem && e.key.type != kMeta && e.key.type != k.type && !png && !crt_sib && !cd_sib) ||
            e.size > (4u << 20))
            continue;
        dbpf::Record r;
        r.key = e.key;
        if (read_at(e.offset, e.size, raw) && dbpf::decode(e, raw.data(), r.data))
            out.push_back(std::move(r));
    }
    CloseHandle(f);
    bool model = false;
    for (auto& r : out)
        model |= r.key.type != kMeta && r.key.type != kPng;
    return model;
}

static bool in_my_creations(const Key& k);

// Collect all records for a creature species across EditorSaves, Pollination, and world databases,
// including kCreatureData (0x0F43029A) even when stored in a separate database from the .crt record.
static bool collect_species_bundle(const Key& k, Bundle& b)
{
    b = Bundle{};
    b.key = k;
    auto has_rec = [&](const Key& rk) {
        for (const auto& r : b.recs)
            if (r.key.instance == rk.instance && r.key.type == rk.type && r.key.group == rk.group)
                return true;
        return false;
    };
    auto merge_recs = [&](std::vector<dbpf::Record>& src) {
        for (auto& r : src)
            if (!r.data.empty() && !has_rec(r.key))
                b.recs.push_back(std::move(r));
    };

    std::vector<dbpf::Record> tmp;
    records_from_game(k, tmp);
    merge_recs(tmp);

    bool has_model = false;
    for (const auto& r : b.recs)
        if (r.key.type == kBem || r.key.type == k.type)
            has_model = true;
    if (!has_model) {
        tmp.clear();
        if (records_from_game({k.instance, kBem, k.group}, tmp))
            merge_recs(tmp);
    }

    bool has_cd = false;
    for (const auto& r : b.recs)
        if (r.key.type == kCreatureData)
            has_cd = true;
    if (!has_cd) {
        tmp.clear();
        if (records_from_game({k.instance, kCreatureData, k.group}, tmp))
            merge_recs(tmp);
    }

    bool ok = false, have_model = false, have_cd = false;
    for (const auto& r : b.recs) {
        if (r.key.type != kMeta && r.key.type != kPng)
            ok = true;
        if (r.key.type == kBem || r.key.type == k.type)
            have_model = true;
        if (r.key.type == kCreatureData)
            have_cd = true;
    }
    // BUG-0370 / BUG-1704: if the replaced player creation's package was unregistered, a stray cached
    // creaturedata (without its crt/bem model) can still answer records_from_game; merge g_old_recs
    // whenever the live bundle is missing its model or creaturedata record.
    if (!ok || !have_model || !have_cd) {
        auto old = g_old_recs.find(k.instance);
        if (old != g_old_recs.end() && !old->second.empty()) {
            bool added = false;
            for (const auto& r : old->second) {
                if (!r.data.empty() && !has_rec(r.key)) {
                    b.recs.push_back(r);
                    added = true;
                }
            }
            if (added || !ok) {
                g_old_served++;
                H->log(M, SK_INFO,
                       "creations: species %08X is a player's earlier creature (no longer registered): sent from "
                       "its kept records",
                       k.instance);
                ok = true;
            }
        }
    }
    return ok;
}

// BUG-1745: per-peer rate limit, short negative-lookup cache around records_from_game, and paced bundle queue
// PacedBundle and queue helpers live in creations.h (BUG-2165).
static std::map<uint8_t, std::deque<PacedBundle>> g_bundle_out_q;
static std::map<uint8_t, std::map<uint32_t, double>> g_world_species_sent; // guest -> instance -> last send time
static std::map<std::tuple<uint32_t, uint32_t, uint32_t>, double> g_neg_lookup;
static std::map<uint8_t, std::pair<double, unsigned>> g_ask_rate;
constexpr double kDesignResendCooldown = 25.0; // BUG-1745: > guest 5 s retry, stops WAN re-blast storms
constexpr double kNegLookupTtl = 4.0;          // BUG-1745: < guest 5 s retry, stops main-thread DBPF scan storms
constexpr unsigned kMaxAsksPerSec = 16;

static bool ask_rate_allow(uint8_t peer)
{
    double now = H ? H->time_seconds() : 0.0;
    auto& st = g_ask_rate[peer];
    if (now - st.first >= 1.0) {
        st.first = now;
        st.second = 0;
    }
    return ++st.second <= kMaxAsksPerSec;
}

static bool neg_lookup_cached(const Key& k)
{
    double now = H ? H->time_seconds() : 0.0;
    auto it = g_neg_lookup.find({k.instance, k.type, k.group});
    if (it == g_neg_lookup.end())
        return false;
    if (now - it->second < kNegLookupTtl)
        return true;
    g_neg_lookup.erase(it);
    return false;
}

static void note_neg_lookup(const Key& k)
{
    double now = H ? H->time_seconds() : 0.0;
    if (g_neg_lookup.size() >= 256)
        g_neg_lookup.erase(g_neg_lookup.begin());
    g_neg_lookup[{k.instance, k.type, k.group}] = now;
}

static void drain_bundle_out_peer(uint8_t peer)
{
    if (!is_host() || !C.sess || !C.sess->connected())
        return;
    auto it = g_bundle_out_q.find(peer);
    if (it == g_bundle_out_q.end())
        return;
    auto& q = it->second;
    const size_t win = share_logic::species_pace_window(C.sess->rtt_of(peer));
    int sent = 0;
    while (!q.empty() && sent < share_logic::kSpeciesTickBundles && C.sess->pending_to(peer) < win) {
        PacedBundle item = std::move(q.front());
        q.pop_front();
        send_bundle(peer, item.owner, (Kind)item.kind, item.id, item.data);
        sent++;
    }
    if (q.empty())
        g_bundle_out_q.erase(it);
}

static void drain_bundle_out_q()
{
    if (g_bundle_out_q.empty())
        return;
    if (!is_host() || !C.sess || !C.sess->connected()) {
        g_bundle_out_q.clear();
        return;
    }
    auto players = C.sess->players();
    auto here = [&](uint8_t id) {
        for (const auto& p : players)
            if (p.id == id)
                return true;
        return false;
    };
    prune_paced_bundle_queue_absent(g_bundle_out_q, here, g_leave_fix);
    std::vector<uint8_t> peers;
    peers.reserve(g_bundle_out_q.size());
    for (const auto& [peer, _] : g_bundle_out_q)
        peers.push_back(peer);
    for (uint8_t peer : peers)
        drain_bundle_out_peer(peer);
}

static void queue_paced_bundle(uint8_t peer, uint8_t owner, Kind kind, uint32_t id, const std::vector<uint8_t>& data)
{
    if (!is_host() || peer == 0 || data.empty())
        return;
    size_t peer_entries = 0, peer_bytes = 0, total_bytes = 0;
    if (!enqueue_paced_bundle_entry(g_bundle_out_q, peer, owner, (uint8_t)kind, id, data, &peer_entries, &peer_bytes,
                                    &total_bytes)) {
        if (H)
            H->log(M, SK_WARN,
                   "creations: paced relay queue full for peer %u (entries=%zu peer_bytes=%zu total_bytes=%zu drop=%zu, NET-03)",
                   (unsigned)peer, peer_entries, peer_bytes, total_bytes, data.size());
        return;
    }
    drain_bundle_out_peer(peer);
}

static void host_species_out_ex(uint8_t peer, const Key& k, bool* out_blocked);

// host: a guest asks for a species of our world
static void serve_species(uint8_t guest, uint32_t instance)
{
    if (!instance || !ask_rate_allow(guest))
        return;
    double now = H ? H->time_seconds() : 0.0;
    auto& sent_map = g_world_species_sent[guest];
    if (auto sit = sent_map.find(instance); sit != sent_map.end() && now - sit->second < kDesignResendCooldown)
        return;
    Key k{instance, kInfo[kCreature].type, kInfo[kCreature].group};
    if (neg_lookup_cached(k))
        return;
    if (in_my_creations(k) && !g_own_sent[guest].count(instance)) {
        bool blocked = false;
        host_species_out_ex(guest, k, &blocked);
        if (blocked)
            return;
        if (g_own_sent[guest].count(instance)) {
            sent_map[instance] = now;
            return;
        }
    }
    Bundle b;
    if (!collect_species_bundle(k, b)) {
        note_neg_lookup(k);
        g_species_missing++;
        H->log(M, SK_WARN, "creations: player %u asks for species %08X: not found here", guest, instance);
        return;
    }
    std::vector<uint8_t> data = pack(b);
    if (data.empty())
        return;
    sent_map[instance] = now;
    queue_paced_bundle(guest, 0, (Kind)kWorldSpecies, instance, data);
    notify_sdk_creation_transfer(0u, static_cast<uint32_t>(guest), b.key);
    g_species_sent++;
    H->log(M, SK_INFO, "creations: species %08X (%u records, %u bytes) to player %u", instance, (unsigned)b.recs.size(),
           (unsigned)data.size(), guest);
}

// guest: the records of a species of the host's world, registered under its own key (the world
// names it so). Above My Creations: asked only for keys this game did not know.
static void apply_species(const std::vector<uint8_t>& data)
{
    Bundle b;
    if (!unpack(data, b) || b.recs.empty() || !find_paths() || g_species_db.count(b.key.instance))
        return;
    unsigned miss = ensure_content(b.recs, kMkCreature, "species " + trace::hex(b.key.instance) + " of the host's world");
    if (miss) { // BUG-0452: an NPC species this game cannot build
        g_parts_refused += miss;
        H->log(M, SK_WARN, "creations: species %08X of the host's world has %u part(s) this game does "
               "not have: not registered (BUG-0452)", b.key.instance, miss);
        return;
    }
    std::wstring path = g_dir + L"\\species_" + std::to_wstring(b.key.instance) + L".package";
    void* db = package_for(path, b.recs, kPrioWorld);
    if (!db) {
        g_last_error = "cannot write a species package";
        return;
    }
    g_species_db[b.key.instance] = db;
    g_peer_species_asked.erase(b.key.instance);
    g_species_got++;
    record_slot_cache("species_" + hex8(b.key.instance) + ".package", b.recs);
    void* prof = game::species_by_key({b.key.instance, b.key.type, b.key.group});
    H->log(M, SK_INFO, "creations: species %08X of the host's world registered (%u records%s)", b.key.instance,
           (unsigned)b.recs.size(), prof ? "" : ", profile pending");
    notify_sdk_creation_transfer(1u, 0u, b.key);
}

static bool serve_peer_species(int to, const Key& k)
{
    if (!C.sess || !C.sess->connected() || !k.instance || !is_crt(k))
        return false;
    Bundle b;
    if (!collect_species_bundle(k, b))
        return false;
    std::vector<uint8_t> data = pack(b);
    if (data.empty())
        return false;
    send_bundle(to, C.sess->my_id(), (Kind)kKindPeerSpecies, k.instance, data);
    notify_sdk_creation_transfer(0u, to < 0 ? 0xFFFFFFFFu : static_cast<uint32_t>(to), k);
    g_peer_species_tx++;
    H->log(M, SK_INFO, "creations: peer species %08X (%u records, %u bytes) -> peer %d", k.instance,
           (unsigned)b.recs.size(), (unsigned)data.size(), to);
    return true;
}

static void apply_peer_species(uint8_t from_peer, const std::vector<uint8_t>& data)
{
    Bundle b;
    if (!unpack(data, b) || b.recs.empty() || !is_crt(b.key) || !find_paths())
        return;
    if (g_species_db.count(b.key.instance) || in_my_creations(b.key) ||
        game::species_by_key({b.key.instance, b.key.type, b.key.group}) != nullptr) {
        g_peer_species_asked.erase(b.key.instance);
        return;
    }
    unsigned miss = ensure_content(b.recs, kMkCreature, "peer species " + trace::hex(b.key.instance));
    if (miss) {
        g_parts_refused += miss;
        H->log(M, SK_WARN, "creations: peer species %08X has %u part(s) this game does not have: not registered",
               b.key.instance, miss);
        return;
    }
    std::wstring path = g_dir + L"\\species_" + std::to_wstring(b.key.instance) + L".package";
    void* db = package_for(path, b.recs, kPrioWorld);
    if (!db) {
        g_last_error = "cannot write a peer species package";
        return;
    }
    g_species_db[b.key.instance] = db;
    g_peer_species_asked.erase(b.key.instance);
    g_peer_species_rx++;
    record_slot_cache("species_" + hex8(b.key.instance) + ".package", b.recs);
    void* prof = game::species_by_key({b.key.instance, b.key.type, b.key.group});
    H->log(M, SK_INFO, "creations: peer species %08X registered (%u records%s)", b.key.instance,
           (unsigned)b.recs.size(), prof ? "" : ", profile pending");
    notify_sdk_creation_transfer(1u, static_cast<uint32_t>(from_peer), b.key);
}

void share_world_species(const uint32_t key[3])
{
    if (!C.sess || !C.sess->connected() || !key || !key[0])
        return;
    Key k{key[0], key[1] ? key[1] : kInfo[kCreature].type, key[2] ? key[2] : kInfo[kCreature].group};
    if (!is_crt(k))
        return;
    std::wstring loc;
    bool have_loc = record_db_location(k, loc) ||
                    record_db_location({k.instance, kCreatureData, k.group}, loc);
    if (have_loc && is_base_game_package(loc))
        return; // base-game premade: every install already has it (still served if explicitly asked)
    double now = H ? H->time_seconds() : 0.0;
    auto it = g_peer_species_shared.find(k.instance);
    if (it != g_peer_species_shared.end() && now - it->second < 60.0)
        return;
    if (g_peer_species_shared.size() >= 512 && it == g_peer_species_shared.end())
        g_peer_species_shared.erase(g_peer_species_shared.begin());
    if (serve_peer_species(-1, k))
        g_peer_species_shared[k.instance] = now;
}

void want_peer_species(const uint32_t key[3])
{
    if (!C.sess || !C.sess->connected() || !key || !key[0])
        return;
    Key k{key[0], key[1] ? key[1] : kInfo[kCreature].type, key[2] ? key[2] : kInfo[kCreature].group};
    if (!is_crt(k))
        return;
    if (g_species_db.count(k.instance) || game::species_by_key({k.instance, k.type, k.group}) != nullptr)
        return;
    double now = H ? H->time_seconds() : 0.0;
    auto it = g_peer_species_asked.find(k.instance);
    if (it != g_peer_species_asked.end() && now - it->second < 10.0)
        return;
    if (g_peer_species_asked.size() >= 512 && it == g_peer_species_asked.end())
        g_peer_species_asked.erase(g_peer_species_asked.begin());
    g_peer_species_asked[k.instance] = now;
    net::Writer w;
    w.u8(C.sess->my_id());
    w.u8(kKindPeerSpeciesAsk);
    w.u32(k.instance);
    w.u32(k.type);
    w.u32(k.group);
    w.u16(0);
    if (is_host())
        C.sess->broadcast_reliable(net::MSG_CREATION, w);
    else
        C.sess->send_reliable_to(0, net::MSG_CREATION, w);
    g_peer_species_asks++;
    H->log(M, SK_INFO, "creations: peer species %08X missing here: asked peers", k.instance);
}

// BUG-1293 (found by the Lineages fork, PR #196, its BUG-9231): a host NPC of a host's own creation is keyed here by our
// own key for it (0x7D......, local_species); when that key builds nothing here the proxy asked the host for OUR key,
// which the host never has ("player 1 asks for species 7D...: not found here" every 30 s) and the NPC stayed invisible.
// Now the ask names the host's key. `coop.fix creations.ask_host_key off`: the key as given (0.7.15)
static bool g_ask_host_key = true;
COOP_FIX("creations.ask_host_key", "BUG-1293", g_ask_host_key,
         "creations: a guest asks the host for a species by the host's key, not by its own key for the host's creation");
static unsigned g_asks_unmapped;

void want_species(const Key& kin)
{
    Key k = kin;
    if (g_ask_host_key && C.sess && C.sess->role() == net::Role::Client) {
        Key hk = host_species(kin);
        if (hk.instance != kin.instance) {
            k = hk;
            g_asks_unmapped++;
        }
    }
    if (!C.sess || C.sess->role() != net::Role::Client || !C.sess->connected() || !k.instance ||
        k.type != kInfo[kCreature].type || k.group != kInfo[kCreature].group || g_species_db.count(k.instance))
        return;
    double now = H->time_seconds();
    auto it = g_asked.find(k.instance);
    if (it != g_asked.end() && now - it->second < 30.0)
        return; // asked recently (an older host does not answer: ask again now and then)
    g_asked[k.instance] = now;
    net::Writer w;
    w.u8(C.sess->my_id());
    w.u8(kAskSpecies);
    w.u32(k.instance);
    w.u32(0);
    w.u32(0);
    w.u16(0);
    C.sess->send_reliable_to(0, net::MSG_CREATION, w);
    g_species_asked++;
    H->log(M, SK_INFO, "creations: species %08X of the host's world is unknown here: asked the host", k.instance);
}

// ---- the host's own creations among its world's species (creations.h) ----
static bool in_my_creations(const Key& k);
bool is_crt(const Key& k) { return k.type == kInfo[kCreature].type && k.group == kInfo[kCreature].group; }

static void host_species_out_ex(uint8_t peer, const Key& k, bool* out_blocked)
{
    if (out_blocked)
        *out_blocked = false;
    if (!is_host() || peer == 0 || !k.instance || !is_crt(k))
        return;
    auto& sent = g_own_sent[peer];
    if (sent.count(k.instance))
        return; // checked (and sent if ours) already
    bool mine = in_my_creations(k);
    if (!mine) {
        // Non-base packages (Pollination / world DB downloads) are per-profile and may be missing on guests;
        // send them as kWorldSpecies so guests do not substitute random local Sporepedia creatures.
        std::wstring loc;
        bool have_loc = record_db_location(k, loc) ||
                        record_db_location({k.instance, kCreatureData, k.group}, loc);
        if (have_loc && !is_base_game_package(loc)) {
            Bundle b;
            if (!collect_species_bundle(k, b)) {
                g_species_missing++;
                return;
            }
            // P1-13: Pack first; if serialization is vetoed (empty), return without poisoning g_own_sent
            // or firing transfer notifications so subsequent retries work cleanly.
            std::vector<uint8_t> data = pack(b);
            if (data.empty()) {
                if (out_blocked)
                    *out_blocked = true;
                return;
            }
            sent.insert(k.instance);
            send_bundle(peer, 0, (Kind)kWorldSpecies, k.instance, data);
            notify_sdk_creation_transfer(0u, static_cast<uint32_t>(peer), k);
            g_species_sent++;
            H->log(M, SK_INFO, "creations: world species %08X (%u records, %u bytes) to player %u", k.instance,
                   (unsigned)b.recs.size(), (unsigned)data.size(), peer);
            return;
        }
        if (key_exists(k) || key_exists({k.instance, kCreatureData, k.group}))
            sent.insert(k.instance);
        return;
    }
    Bundle b;
    if (!collect_species_bundle(k, b)) {
        g_species_missing++;
        return; // disk flush race: retry on next call instead of poisoning g_own_sent
    }
    // P1-13: Pack first; if serialization is vetoed (empty), return without poisoning g_own_sent
    // or firing transfer notifications so subsequent retries work cleanly.
    std::vector<uint8_t> data = pack(b);
    if (data.empty()) {
        if (out_blocked)
            *out_blocked = true;
        return;
    }
    sent.insert(k.instance);
    send_bundle(peer, 0, (Kind)kOwnSpecies, k.instance, data);
    notify_sdk_creation_transfer(0u, static_cast<uint32_t>(peer), k);
    g_own_out++;
    bool has_cd = false;
    for (const auto& r : b.recs)
        if (r.key.type == kCreatureData)
            has_cd = true;
    H->log(M, SK_INFO, "creations: own creation %08X of this world (%u records%s) to player %u", k.instance,
           (unsigned)b.recs.size(), has_cd ? "" : ", no creaturedata", peer);
}

void host_species_out(uint8_t peer, const Key& k)
{
    host_species_out_ex(peer, k, nullptr);
}

static bool g_pace_world_species_fix = true;
COOP_FIX("creations.pace_world_species", "BUG-1704", g_pace_world_species_fix,
         "creations: pace world_species_out bundles against the peer's reliable send window instead of bursting all species in one frame");

struct WorldSpeciesQueue {
    std::deque<uint32_t> order;
    std::set<uint32_t> queued;
};
static std::map<uint8_t, WorldSpeciesQueue> g_world_species_q;

static void drain_world_species_peer(uint8_t peer)
{
    if (!is_host() || !C.sess || !C.sess->connected())
        return;
    auto it = g_world_species_q.find(peer);
    if (it == g_world_species_q.end())
        return;
    auto& q = it->second;
    int rtt = C.sess->rtt_of(peer);
    int sent = 0, scanned = 0;
    while (!q.order.empty() &&
           share_logic::species_can_send_more(g_pace_world_species_fix, C.sess->pending_to(peer), rtt, sent, scanned)) {
        uint32_t inst = q.order.front();
        q.order.pop_front();
        q.queued.erase(inst);
        scanned++;
        if (g_own_sent[peer].count(inst))
            continue;
        size_t before = C.sess->pending_to(peer);
        host_species_out(peer, {inst, kInfo[kCreature].type, kInfo[kCreature].group});
        if (C.sess->pending_to(peer) > before)
            sent++;
    }
    if (q.order.empty())
        g_world_species_q.erase(it);
}

static void drain_world_species_q()
{
    if (g_world_species_q.empty())
        return;
    if (!is_host() || !C.sess || !C.sess->connected()) {
        g_world_species_q.clear();
        return;
    }
    auto players = C.sess->players();
    auto here = [&](uint8_t id) {
        for (const auto& p : players)
            if (p.id == id)
                return true;
        return false;
    };
    std::vector<uint8_t> peers;
    for (auto it = g_world_species_q.begin(); it != g_world_species_q.end();) {
        if (!here(it->first))
            it = g_world_species_q.erase(it);
        else {
            peers.push_back(it->first);
            ++it;
        }
    }
    for (uint8_t peer : peers)
        drain_world_species_peer(peer);
}

bool world_species_busy(uint8_t peer)
{
    if (!is_host() || !g_pace_world_species_fix)
        return false;
    auto it = g_world_species_q.find(peer);
    return it != g_world_species_q.end() && !it->second.order.empty();
}

void world_species_out(uint8_t peer, const std::vector<const std::vector<uint8_t>*>& files)
{
    if (!is_host() || peer == 0)
        return;
    std::vector<uint32_t> keys;
    for (auto* f : files)
        dbpf::find_keys(*f, kInfo[kCreature].type, kInfo[kCreature].group, keys);
    if (!g_pace_world_species_fix) {
        for (uint32_t inst : keys)
            host_species_out(peer, {inst, kInfo[kCreature].type, kInfo[kCreature].group});
        return;
    }
    auto& q = g_world_species_q[peer];
    const auto& sent = g_own_sent[peer];
    for (uint32_t inst : keys) {
        if (!inst || sent.count(inst) || q.queued.count(inst))
            continue;
        q.order.push_back(inst);
        q.queued.insert(inst);
    }
    drain_world_species_peer(peer);
    auto it = g_world_species_q.find(peer);
    if (it != g_world_species_q.end() && !it->second.order.empty()) {
        H->log(M, SK_INFO,
               "creations: pacing %u remaining world species for player %u (pending=%u, rtt=%d ms, BUG-1704)",
               (unsigned)it->second.order.size(), peer, (unsigned)C.sess->pending_to(peer), C.sess->rtt_of(peer));
    }
}

// guest: a creation of the host's own My Creations that its world uses: registered under a key of
// our own (from its content: the same creation gets the same key in every session, which keeps the
// game's caches by key right), not only under the host's key (our creation of that key would
// answer: the game's creaturedata and baked models are cached by key, ✔ 2026-10-25). The world's
// save keeps the host's key: a save rewritten to ours lost those herds and creatures at the load
// and the pack panel faulted on a pack member of them (docs/re/creature.md 15)
// BUG-0200: the save names the host's own creations by the host's keys, and a guest whose own My Creations
// hold another creation under such a key (ids are per profile and sequential) got ITS creation from its
// game's species manager for that key: the save's herds and nests of the host's creature, and the cards the
// game makes from them (the nest's "The <name> are your allies!"), were the guest's creation (its name, its
// look). The species manager keeps one profile per key for the whole process (docs/re/creature.md 15), so
// the guest's manager answers for the host's key with the profile of the key of ours the host's records are
// registered under: everything of the game that looks the species up by the host's key gets the host's
// creation. The profile it had before goes back at the session end (the guest's own creation, in its own
// games). The guest's own creation never plays under such a key in the host's world (own_key_here remaps a
// colliding own creation); a guest playing the world's species of a host creation gets the host's creation too.
// `coop.fix creations.host_key_alias off`: the guest's own creation of that key (0.7.10).
static bool g_host_alias_fix = true;
COOP_FIX("creations.host_key_alias", "BUG-0200", g_host_alias_fix,
         "creature: a guest's game gives the host's creation (not the guest's own of the same id) for the species keys of the host's world: its nests and their cards");
std::map<uint32_t, Alias> g_alias; // host's instance -> alias
unsigned g_alias_set, g_alias_restored;

static Key own_key_here(Kind kind);
static Key avatar_species_key();

// P0-03: instead of mutating cSPEditorSpeciesManager::mSpecies slots in place (which double-owned raw
// non-refcounted cSpeciesProfile* pointers and caused Teardown() double-free and HandleMessage(0x4249453)/
// UpdateProfile UAF), hook cSPEditorSpeciesManager::FindProfile (verified EP1 0x004DF740, bytes
// 55 8B EC 83 EC 6C 89 4D 94 8B 45 0C 50 8D 4D EC 51 8B 4D 08 E8 97 18 00 00, thiscall(mgr, map, key) ret 8;
// sole read lookup helper called by GetProfile 0x004DF5C0 on map == mgr + 4, avoiding hook collision with
// spacecoop.cpp's hook on 0x004DF5C0). Redirects colliding host keys hi -> ours on lookup while preserving
// strict 1:1 ownership of every cSpeciesProfile* in mSpecies.
constexpr uintptr_t kSpeciesFindProfileVA = 0x004DF740u;
using SpeciesFindProfile_t = void*(SK_THISCALL*)(void* mgr, void* map, const uint32_t* key);
static SpeciesFindProfile_t o_SpeciesFindProfile;
static bool g_in_find_alias = false;
CALL_GUARD("creations.in_find_alias", g_in_find_alias);

static void alias_undo(uint32_t /*hi*/, Alias& a)
{
    if (a.prof)
        g_alias_restored++;
    a = Alias{};
}

// the keys a player plays (the guest's avatar, the world's player species, the host's creature): not aliased.
// SetSpecies with an aliased profile writes the profile's own key (+0x504, ours) into the avatar (+0xB28), and a
// key of ours must never reach a save (BUG-0469 review); the players' bodies follow the bundles as before
static bool alias_skip(uint32_t hi)
{
    if (avatar_species_key().instance == hi || (game::mode_id() == modes::kCreature && own_key_here(kCreature).instance == hi))
        return true;
    auto h = g_applied.find({0, (uint8_t)kCreature});
    if (h != g_applied.end() && (h->second.orig.instance == hi || h->second.key.instance == hi))
        return true;
    if (a_SpeciesMgr) {
        auto* mgr = cdecl_call<uint8_t*>(a_SpeciesMgr);
        if (mgr && skg::readable(mgr + 0xA4, 12) && skg::field<uint32_t>(mgr, 0xA4) == hi)
            return true; // the world's player species
    }
    return false;
}

static void* SK_THISCALL h_SpeciesFindProfile(void* mgr, void* map, const uint32_t* key)
{
    if (!g_in_find_alias && g_host_alias_fix && C.sess && C.sess->my_id() != 0 && game::on_main() && mgr &&
        map == (uint8_t*)mgr + 4 && key && skg::readable(key, 12) && !own_world::elsewhere() &&
        !own_world::space_other()) {
        uint32_t hi = key[0];
        uint32_t kt = key[1];
        uint32_t kg = key[2];
        bool crt_key = (kt == 0 || kt == kInfo[kCreature].type) && (kg == 0 || kg == kInfo[kCreature].group);
        if (hi && crt_key) {
            auto it = g_remap.find(hi);
            if (it != g_remap.end() && it->second && !alias_skip(hi)) {
                uint32_t ours = it->second;
                uint32_t ok[3] = {ours, kInfo[kCreature].type, kInfo[kCreature].group};
                callguard::Hold guard(g_in_find_alias);
                void* prof = o_SpeciesFindProfile(mgr, map, ok);
                if (!prof)
                    prof = game::species_by_key({ours, ok[1], ok[2]});
                if (prof) {
                    Alias& a = g_alias[hi];
                    if (a.ours != ours || a.prof != prof) {
                        a.ours = ours;
                        a.orig = nullptr;
                        a.prof = prof;
                        g_alias_set++;
                    }
                    return prof;
                }
            }
        }
    }
    return o_SpeciesFindProfile(mgr, map, key);
}

// BUG-0819: the alias is the host's world's: while this guest plays a world of its own (own_world::elsewhere, or a
// Space save of its own) its game gives its own creation for its own keys again, as at the session end (its own
// nests showed the host's creature, and a herd member spawned meanwhile could carry our key into that save); it comes
// back when the guest plays the host's world again (BUG-0819).
unsigned g_alias_own_undone;
static void alias_tick()
{
    if (!g_host_alias_fix || !C.sess || C.sess->my_id() == 0) {
        if (!g_alias.empty()) {
            for (auto& [hi, a] : g_alias)
                alias_undo(hi, a);
            g_alias.clear();
        }
        return;
    }
    if (own_world::elsewhere() || own_world::space_other()) {
        for (auto& [hi, a] : g_alias)
            if (a.prof) {
                alias_undo(hi, a);
                g_alias_own_undone++;
            }
        return;
    }
    for (auto& [hi, ours] : g_remap) {
        Alias& a = g_alias[hi];
        if (alias_skip(hi)) {
            if (a.prof)
                alias_undo(hi, a);
            continue;
        }
        if (a.ours == ours && a.prof)
            continue;
        Key hk{hi, kInfo[kCreature].type, kInfo[kCreature].group};
        void* prof = game::species_by_key({ours, hk.type, hk.group});
        if (!prof)
            continue; // (not built yet: next time)
        a.orig = nullptr;
        a.ours = ours;
        a.prof = prof;
        g_alias_set++;
        H->log(M, SK_INFO, "creations: species %08X here is the host's creation (lookup redirect to %08X, profile %p)",
               hi, ours, prof);
    }
}

static void alias_restore()
{
    for (auto& [hi, a] : g_alias)
        alias_undo(hi, a);
    g_alias.clear();
}

static void apply_own_species(const std::vector<uint8_t>& data)
{
    Bundle b;
    if (!unpack(data, b) || b.recs.empty() || !is_crt(b.key) || !find_paths())
        return;
    unsigned miss = ensure_content(b.recs, kMkCreature, "the host's own creation " + trace::hex(b.key.instance));
    if (miss) { // BUG-0452: not registered, the world is not loaded
        std::string name, author;
        for (auto& r : b.recs)
            if (r.key.type == kMeta)
                dbpf::metadata_names(r.data, author, name);
        g_world_missing[b.key.instance] = name.empty() ? trace::hex(b.key.instance) : name;
        g_parts_refused += miss;
        H->log(M, SK_WARN, "creations: the host's own creation %08X '%s' of its world has %u part(s) this "
               "game does not have: not registered, the world cannot be loaded here (BUG-0452)", b.key.instance,
               name.c_str(), miss);
        return;
    }
    g_world_missing.erase(b.key.instance);
    {
        std::string sname, sauthor;
        for (auto& r : b.recs)
            if (r.key.type == kMeta)
                dbpf::metadata_names(r.data, sauthor, sname);
        library_on_partner_records(C.name_of ? C.name_of(0) : "", sname, b.key.group, b.recs, true);
    }
    uint32_t h = 0x811C9DC5;
    for (auto& r : b.recs) // the creation itself (not the host's creaturedata cache)
        if (r.key.instance == b.key.instance && r.key.type != kCreatureData)
            h = fnv(r.data.data(), r.data.size(), fnv(&r.key.type, 4, h));
    uint32_t ours = 0x7D000000u | (h & 0x00FFFFFFu);
    auto it = g_remap.find(b.key.instance);
    if (it != g_remap.end() && it->second == ours)
        return;
    std::vector<dbpf::Record> recs = b.recs;
    for (auto& r : recs) {
        if (r.key.instance != b.key.instance)
            continue;
        r.key.instance = ours;
        patch_meta_instance(r, b.key.instance, ours);
    }
    std::wstring path = g_dir + L"\\own_species_" + std::to_wstring(ours) + L".package";
    if (!package_for(path, recs, kPrioWorld)) {
        g_last_error = "cannot write a species package";
        return;
    }
    // BUG-1746: Save & Replace on Host sends a new content hash (ours) for the same b.key.instance;
    // erase the stale g_unmap[old_ours] and drop the old g_species_db package so the replacement takes effect.
    bool replaced = (it != g_remap.end() && it->second != ours);
    if (replaced) {
        g_unmap.erase(it->second);
        if (auto dit = g_species_db.find(b.key.instance); dit != g_species_db.end()) {
            if (dit->second)
                drop_package(dit->second);
            g_species_db.erase(dit);
        }
    }
    // a guest that has nothing under the host's key gets the host's records there too (as for an
    // unknown species, apply_species): whatever still names the species by that key finds it
    if ((replaced || !key_exists(b.key)) && !g_species_db.count(b.key.instance)) {
        std::wstring kp = g_dir + L"\\species_" + std::to_wstring(b.key.instance) +
                          (replaced ? L"_" + std::to_wstring(ours) : L"") + L".package";
        if (void* db = package_for(kp, b.recs, kPrioWorld))
            g_species_db[b.key.instance] = db;
    }
    record_slot_cache("species_" + hex8(b.key.instance) + ".package", b.recs);
    g_remap[b.key.instance] = ours;
    g_unmap[ours] = b.key.instance;
    note_ephemeral_orig(ours, b.key);
    g_own_in++;
    // the species profile now (the game keeps profiles for the whole process): the first proxy of
    // it does not wait for its creaturedata
    void* prof = game::species_by_key({ours, b.key.type, b.key.group});
    std::string name, author;
    for (auto& r : b.recs)
        if (r.key.type == kMeta)
            dbpf::metadata_names(r.data, author, name);
    H->log(M, SK_INFO, "creations: the host's own creation %08X '%s' of its world is %08X here%s", b.key.instance,
           name.c_str(), ours, prof ? "" : " (no species profile yet)");
    notify_sdk_creation_transfer(1u, 0u, b.key);
}

// ---- BUG-0647: the host's own designs (civ vehicles) on a guest ----
// The host's civilization names its vehicle designs by the keys of the host's own editor saves (My
// Creations, ids sequential per profile). A guest's copy of that civilization names the same keys, which
// its game resolves to ITS OWN creation of that id (or to nothing: the game's generated design): the guest
// saw "nightmarish monsters" where the host had its vehicles (player report 2026-11-06). The guest asks
// the host for each design key a mirror needs; the host answers with the records when the key is one of
// its own My Creations, else "not mine"; the guest registers the records under a key of its own (0x7D......
// from the content, as the host's own species: the game caches baked models by key) and builds the
// mirror from that key. Mirrors never go into a save (BUG-0470), so the key of ours never reaches one.
static bool g_host_designs_fix = true;
COOP_FIX("creations.host_designs", "BUG-0647", g_host_designs_fix, "civ: a guest's mirror vehicles are built from the host's own vehicle designs (sent by the host), not from the guest's creation of the same id");
using DesignState = creations::HostDesignRetryState;
static std::map<std::pair<uint8_t, uint32_t>, DesignState> g_designs; // guest: (model kind, instance)
static std::map<uint8_t, std::map<std::pair<uint8_t, uint32_t>, double>> g_design_sent; // host: guest -> (kind,inst) -> sent_at (BUG-1745)
// BUG-0422: designs answered to a departed guest were not sent again to a newcomer under its id
PLAYER_STATE("creations.designs", [](uint8_t id) { g_design_sent.erase(id); },
             [](uint8_t id) -> size_t { auto it = g_design_sent.find(id); return it == g_design_sent.end() ? 0 : it->second.size(); });
static unsigned g_design_asks, g_design_in, g_design_not_own, g_design_out, g_design_timeouts;

Key host_design(const Key& k, ModelKind kind, bool* pending)
{
    if (pending)
        *pending = false;
    if (!g_host_designs_fix || !k.instance || kind >= kMkKinds || !C.sess || C.sess->role() != net::Role::Client ||
        !C.sess->connected())
        return k;
    auto& d = g_designs[{(uint8_t)kind, k.instance}];
    double now = H->time_seconds();
    const bool was_not_own = d.not_own;
    switch (creations::step_host_design_lookup(d, now)) {
    case creations::HostDesignAction::UseRemapped:
        return {d.ours, k.type, k.group};
    case creations::HostDesignAction::UseRawDone:
        if (!was_not_own) {
            g_design_timeouts++;
            H->log(M, SK_WARN, "creations: the host did not answer for the %s design %08X: built as it is",
                   kModelInfo[kind].name, k.instance);
        }
        return k;
    case creations::HostDesignAction::UseRawCooldown:
        // BUG-2245: host already answered kDesignNotOwn; do not stall mirror creation or content-pack fallback
        // during the 15 s background retry window.
        return k;
    case creations::HostDesignAction::AskHostPending: {
        net::Writer w;
        w.u8(C.sess->my_id());
        w.u8(kAskDesign);
        w.u32(k.instance);
        w.u32((uint32_t)kind);
        w.u32(0);
        w.u16(0);
        C.sess->send_reliable_to(0, net::MSG_CREATION, w);
        g_design_asks++;
        H->log(M, SK_INFO, "creations: asked the host for the %s design %08X", kModelInfo[kind].name, k.instance);
        if (pending)
            *pending = true;
        return k;
    }
    case creations::HostDesignAction::WaitHostPending:
        if (pending)
            *pending = true;
        return k;
    }
    return k;
}

// host: a guest asks for a design key its mirrors need
static void serve_design(uint8_t guest, uint32_t inst, uint32_t kind)
{
    if (kind >= kMkKinds || !inst || !ask_rate_allow(guest))
        return;
    double now = H ? H->time_seconds() : 0.0;
    auto dk = std::make_pair((uint8_t)kind, inst);
    // BUG-1745: actually consult g_design_sent[guest] with a cooldown so 5 s kAskDesign retries on WAN
    // never re-read disk and re-blast in-flight bundles into rel_out_
    if (auto git = g_design_sent.find(guest); git != g_design_sent.end()) {
        if (auto dit = git->second.find(dk); dit != git->second.end() && now - dit->second < kDesignResendCooldown)
            return;
    }
    Key k{inst, kModelInfo[kind].type, kModelInfo[kind].group};
    if (neg_lookup_cached(k))
        return;
    std::wstring loc;
    bool have_loc = record_db_location(k, loc);
    bool mine = in_my_creations(k);
    // Allow EditorSaves AND non-base packages (e.g. Pollination.package Sporepedia / Shared Library imports);
    // skip base-game premades (Spore_Content, Spore_EP1_Content, etc.) every install already has.
    bool sendable = mine || (have_loc && !is_base_game_package(loc));
    if (!sendable) {
        if (creations::host_design_reply_uses_resend_cooldown(false))
            g_design_sent[guest][dk] = now;
        net::Writer w;
        w.u8(0);
        w.u8(kDesignNotOwn);
        w.u32(inst);
        w.u32(kind);
        w.u32(0);
        w.u16(0);
        C.sess->send_reliable_to(guest, net::MSG_CREATION, w);
        return;
    }
    Bundle b;
    b.key = k;
    if (!records_from_game(k, b.recs) || b.recs.empty()) {
        note_neg_lookup(k);
        // Disk flush race: in_my_creations / Pollination not flushed to disk yet. Do not send permanent kDesignNotOwn;
        // the guest's 5 s retry in host_design() will ask again cleanly once kNegLookupTtl (4 s) expires.
        H->log(M, SK_INFO, "creations: %s design %08X is not on disk yet: will retry on next ask",
               kModelInfo[kind].name, inst);
        return;
    }
    std::vector<uint8_t> data = pack(b);
    if (data.empty())
        return;
    g_design_sent[guest][dk] = now;
    queue_paced_bundle(guest, (uint8_t)kind, (Kind)kOwnDesign, inst, data);
    notify_sdk_creation_transfer(0u, static_cast<uint32_t>(guest), k);
    g_design_out++;
    H->log(M, SK_INFO, "creations: own %s design %08X (%u records, %u bytes) to player %u", kModelInfo[kind].name, inst,
           (unsigned)b.recs.size(), (unsigned)data.size(), guest);
}

// guest: the records of a host's own design, registered under a key of ours
static void apply_own_design(uint8_t kind, const std::vector<uint8_t>& data)
{
    Bundle b;
    if (kind >= kMkKinds || !unpack(data, b) || b.recs.empty() || !find_paths())
        return;
    auto& d = g_designs[{kind, b.key.instance}];
    if (g_design_descs_fix)
        take_part_descs(b.recs); // BUG-0725: the descriptions of the design's parts, kept for ensure_model
    uint32_t h = 0x811C9DC5;
    for (auto& r : b.recs)
        if (r.key.instance == b.key.instance)
            h = fnv(r.data.data(), r.data.size(), fnv(&r.key.type, 4, h));
    uint32_t ours = 0x7D000000u | (h & 0x00FFFFFFu);
    std::vector<dbpf::Record> recs;
    for (auto& r : b.recs) {
        if (r.key.instance != b.key.instance || r.key.group == kPartDescGroup)
            continue; // (the part descriptions of a bundle are never registered)
        recs.push_back(r);
        recs.back().key.instance = ours;
        patch_meta_instance(recs.back(), b.key.instance, ours);
    }
    if (recs.empty()) {
        d.not_own = true;
        return;
    }
    std::wstring path = g_dir + L"\\own_design_" + std::to_wstring(ours) + L".package";
    if (!package_for(path, recs, kPrioWorld)) {
        g_last_error = "cannot write a design package";
        d.not_own = true; // built as it is
        return;
    }
    d.ours = ours;
    note_ephemeral_orig(ours, b.key);
    d.not_own = false;
    d.not_own_until = 0;
    for (uint8_t mk = 0; mk < (uint8_t)kMkKinds; ++mk)
        g_model_use.erase({mk, b.key.instance}); // VIS-04: evict any cached verdict for the raw host key too
    g_design_in++;
    {
        std::vector<dbpf::Record> orig_recs;
        for (const auto& r : b.recs)
            if (r.key.group != kPartDescGroup)
                orig_recs.push_back(r);
        record_slot_cache("design_" + std::to_string(kind) + "_" + hex8(b.key.instance) + ".package", orig_recs);
    }
    {
        std::string dname, dauthor;
        for (auto& r : b.recs)
            if (r.key.type == kMeta)
                dbpf::metadata_names(r.data, dauthor, dname);
        library_on_partner_records(C.name_of ? C.name_of(0) : "", dname, b.key.group, b.recs, true);
    }
    H->log(M, SK_INFO, "creations: the host's own %s design %08X is %08X here (%u records)", kModelInfo[kind].name,
           b.key.instance, ours, (unsigned)recs.size());
    notify_sdk_creation_transfer(1u, 0u, b.key);
}

std::string design_status()
{
    char b[200];
    unsigned have = 0;
    for (auto& [k, d] : g_designs)
        have += d.ours != 0;
    snprintf(b, sizeof b, "designs fix=%d asks=%u in=%u not_own=%u out=%u timeouts=%u registered=%u\n",
             (int)g_host_designs_fix, g_design_asks, g_design_in, g_design_not_own, g_design_out, g_design_timeouts, have);
    return b;
}

// the hash of the model record (bem) the game answers for a key (tests, BUG-0647: which model a mirror shows)
std::string model_hash(const Key& k)
{
    std::vector<dbpf::Record> recs;
    if (!records_from_game(k, recs))
        return "none";
    for (auto& r : recs)
        if (r.key.type == kBem)
            return hex(fnv(r.data.data(), r.data.size()));
    return "nobem";
}

Key local_species(const Key& k)
{
    auto it = is_crt(k) ? g_remap.find(k.instance) : g_remap.end();
    return it == g_remap.end() ? k : Key{it->second, k.type, k.group};
}

Key host_species(const Key& k)
{
    auto it = is_crt(k) ? g_unmap.find(k.instance) : g_unmap.end();
    return it == g_unmap.end() ? k : Key{it->second, k.type, k.group};
}

// tests (BUG-1293, `coop.creations breakremap <host hex>`): our key for a host's creature species points at a key
// nothing registered here (as a remap whose package this game cannot build); the host's key stays as it is
std::string test_break_remap(uint32_t host_inst)
{
    uint32_t fake = 0x7DFFFF00u | (host_inst & 0xFFu);
    if (auto it = g_remap.find(host_inst); it != g_remap.end())
        g_unmap.erase(it->second);
    g_remap[host_inst] = fake;
    g_unmap[fake] = host_inst;
    g_asked.erase(host_inst);
    g_asked.erase(fake);
    return "species " + hex(host_inst) + " of the host is " + hex(fake) + " here now (nothing registered under it); asks "
           "by the host's key " + std::to_string(g_asks_unmapped) + " so far, ask_host_key=" +
           std::to_string((int)g_ask_host_key) + "\n";
}

bool species_pending(const Key& k) { return g_asked.count(k.instance) && !g_species_db.count(k.instance); }

void send_bundle(int to, uint8_t owner, Kind k, uint32_t id, const std::vector<uint8_t>& data)
{
    for (size_t off = 0; off < data.size() || off == 0; off += kChunk) {
        net::Writer w;
        w.u8(owner);
        w.u8((uint8_t)k);
        w.u32(id);
        w.u32((uint32_t)data.size());
        w.u32((uint32_t)off);
        size_t n = std::min(kChunk, data.size() - off);
        w.u16((uint16_t)n);
        for (size_t i = 0; i < n; i++)
            w.u8(data[off + i]);
        if (to < 0)
            C.sess->broadcast_reliable(net::MSG_CREATION, w);
        else
            C.sess->send_reliable_to((uint8_t)to, net::MSG_CREATION, w);
        if (data.empty())
            break;
    }
}

// a creation of this player's own My Creations (the game finds it in the EditorSaves database),
// not a premade every machine has
static bool in_my_creations(const Key& k)
{
    void* rm = a_RmPtr ? *(void**)a_RmPtr : nullptr;
    void* es = a_GetDb ? cdecl_call<void*>(a_GetDb, kEditorSavesArea) : nullptr;
    uint32_t key[3] = {k.instance, k.type, k.group}, real[3] = {};
    return rm && es && vcall<void*>(rm, 0x30 / 4, (const uint32_t*)key, real, (void*)nullptr) == es;
}

static void apply_species(const std::vector<uint8_t>& data);
static void apply_own_species(const std::vector<uint8_t>& data);
static void apply_own_design(uint8_t kind, const std::vector<uint8_t>& data);
static void apply_peer_species(uint8_t from_peer, const std::vector<uint8_t>& data);

// Defer DBPF package creation/registration out of Present() onto run_outside_frame in FIFO order.
struct PendingApplyOp {
    enum class Type : uint8_t { Species, OwnSpecies, OwnDesign, PeerSpecies, Player };
    Type type = Type::Player;
    uint32_t gen = 0;
    uint8_t owner = 0; // player id (or model_kind for OwnDesign)
    Kind kind = kCreature;
    uint32_t id = 0;
    std::vector<uint8_t> data;
};
static std::deque<PendingApplyOp> g_apply_ops;
static bool g_apply_ops_queued = false;
static uint32_t g_apply_gen = 1;

static void drain_apply_ops_task(void*)
{
    g_apply_ops_queued = false;
    size_t done = 0;
    while (!g_apply_ops.empty()) {
        if (H && done >= model_paint::kApplyOpsPerTask) {
            g_apply_ops_queued = true;
            H->run_outside_frame(drain_apply_ops_task, nullptr);
            return;
        }
        PendingApplyOp op = std::move(g_apply_ops.front());
        g_apply_ops.pop_front();
        if (op.gen != g_apply_gen || !C.sess || !C.sess->connected())
            continue;
        switch (op.type) {
        case PendingApplyOp::Type::Species:
            apply_species(op.data);
            break;
        case PendingApplyOp::Type::OwnSpecies:
            apply_own_species(op.data);
            break;
        case PendingApplyOp::Type::OwnDesign:
            apply_own_design(op.owner, op.data);
            break;
        case PendingApplyOp::Type::PeerSpecies:
            apply_peer_species(op.owner, op.data);
            break;
        case PendingApplyOp::Type::Player:
            apply(op.owner, op.kind, op.id, op.data);
            break;
        }
        done++;
    }
}

static void queue_apply_op(PendingApplyOp op)
{
    op.gen = g_apply_gen;
    if (!H) {
        g_apply_ops.push_back(std::move(op));
        drain_apply_ops_task(nullptr);
        return;
    }
    size_t queued_bytes = 0;
    PendingApplyOp* existing = nullptr;
    for (auto& e : g_apply_ops) {
        queued_bytes += e.data.size();
        if (!existing && op.type == PendingApplyOp::Type::Player && e.type == PendingApplyOp::Type::Player &&
            e.owner == op.owner && e.kind == op.kind)
            existing = &e;
    }
    if (!model_paint::apply_queue_can_accept(g_apply_ops.size(), queued_bytes, existing != nullptr,
                                             existing ? existing->data.size() : 0u, op.data.size())) {
        g_rx_dropped++;
        H->log(M, SK_WARN, "creations: apply queue full (entries=%zu bytes=%zu drop=%zu, NET-03)", g_apply_ops.size(),
               queued_bytes, op.data.size());
        return;
    }
    if (existing)
        *existing = std::move(op);
    else
        g_apply_ops.push_back(std::move(op));
    if (!g_apply_ops_queued) {
        g_apply_ops_queued = true;
        H->run_outside_frame(drain_apply_ops_task, nullptr);
    }
}

static void queue_apply_player(uint8_t owner, Kind k, uint32_t id, std::vector<uint8_t> data)
{
    PendingApplyOp op;
    op.type = PendingApplyOp::Type::Player;
    op.owner = owner;
    op.kind = k;
    op.id = id;
    op.data = std::move(data);
    queue_apply_op(std::move(op));
}

static void share_own(double now)
{
    if (!C.sess || !C.sess->connected())
        return;
    refresh_options(now);
    uint8_t me = C.sess->my_id();
    for (int k = 0; k < kKinds; k++) {
        Option o = mine((Kind)k);
        if (!o.key.instance)
            continue;
        g_seen_own[k] = o.key; // BUG-0508
        Bundle b;
        Key hk = host_species(o.key);
        bool world_own = !is_host() && k != kUfo && (o.from_host || (g_chosen[k] && !g_choice[k].instance));
        if (world_own) // "the world's own": the host's creature, by its key (BUG-0278; never pack guest's colliding ID)
            b.key = hk;
        else if (!(hk == o.key)) // a guest that plays the host world's species, a creation of the host: the
            b.key = hk;     // host knows it under its own key (our records of that key are another one)
        else if (!make_bundle((Kind)k, o.key, b))
            continue;
        // A creation the editor has just saved is in the game's EditorSaves database before our
        // copy of the file has it (read every 10 s). Sent without its records it was a key nobody
        // else knows: the guest's game faulted building the host's new cell from it
        // (CreateCellObject, 0xE83EC8) and showed the old creature until the next bundle.
        if (!world_own && b.recs.empty() && in_my_creations(o.key)) {
            g_opts_read = -100;
            refresh_options(now);
            b = Bundle{};
            if (!make_bundle((Kind)k, o.key, b) || b.recs.empty()) {
                g_waits_on_disk++;
                continue; // not on disk yet: next round
            }
        }
        std::vector<uint8_t> data = pack(b);
        if (data.empty())
            continue;
        uint32_t id = fnv(data.data(), data.size());
        if (g_sent_id[k] == id)
            continue;
        g_sent_id[k] = id;
        {
            unsigned models = 0;
            for (auto& r : b.recs)
                models += (r.key.type == kBem || r.key.type == kInfo[k].type);
            H->log(M, SK_INFO, "creations: sending our %s %08X: %u record(s), %u model(s)", kInfo[k].name, b.key.instance,
                   (unsigned)b.recs.size(), models); // tests (BUG-0802)
        }
        queue_apply_player(me, (Kind)k, id, data); // our own, under the same key everybody uses (outside Present)
        if (is_host()) {
            g_store[{me, (uint8_t)k}] = data;
            send_bundle(-1, me, (Kind)k, id, data);
            notify_sdk_creation_transfer(0u, 0xFFFFFFFFu, b.key);
        } else {
            send_bundle(0, me, (Kind)k, id, data);
            notify_sdk_creation_transfer(0u, 0u, b.key);
        }
        g_bundles_out++;
    }
}

// ---- the own avatar takes the own creature ----
static void* g_swapped_avatar;
static Key g_swapped_key;
static void* g_seen_avatar; // a new avatar (a world was loaded): wait until the world has settled
static double g_seen_since;
// BUG-0119: the world counter with the avatar (the game reuses creature objects: the avatar of a
// reloaded world may have the old address). Tests: `coop.creations sameaddr` makes the next new
// avatar look like the old one (a reused address).
static uint32_t g_seen_epoch, g_swapped_epoch;
bool g_sim_same_addr;

// the key this machine uses for its own creation of a kind
static Key own_key_here(Kind kind)
{
    // the own key itself (My Creations has it, and a saved game keeps a key every launch knows);
    // a guest whose own key is also the host's (another creation with the same id: ids are per
    // profile) uses the shared remapped one: the host's world package shadows the own one
    uint8_t me = C.sess->my_id();
    Option o = mine(kind);
    Key k = o.key;
    if (!k.instance)
        return {};
    auto host = g_applied.find({0, (uint8_t)kind});
    if (me != 0 && o.from_host) {
        // Guest playing host/world species: never return stale player_key(me, kind) of a previously equipped own creation.
        // If host's raw ID collides with a local EditorSaves creation, use host's remapped 0x7C key instead of raw host_orig.
        if (host != g_applied.end() && host->second.orig == k) {
            if (host->second.unusable)
                return {};
            if (host->second.key.instance && collides_local(kind, k))
                return host->second.key;
        }
        if (kind == kCreature && collides_local(kind, k)) {
            Key lk = local_species(k);
            if (lk.instance && lk.instance != k.instance && key_exists(lk))
                return lk;
        }
        return k;
    }
    bool replaced = me != 0 && g_replace_gen[kind] > 0 && g_replace_inst[kind] == k.instance;
    bool shadowed = me != 0 && ((host != g_applied.end() && host->second.orig == k) ||
                                (host_world_key(kind, k.instance) && own_option(kind, k)));
    if (replaced || shadowed) {
        auto me_ap = g_applied.find({me, (uint8_t)kind});
        if (me_ap != g_applied.end() && me_ap->second.orig == k && me_ap->second.key.instance &&
            me_ap->second.key.instance != k.instance)
            return me_ap->second.key;
        return {}; // wait for share_own() to register our collision-free 0x7C copy before swapping
    }
    return k;
}

// BUG-1297 (WP-S2a): the key this game builds for its own creation of a kind (own_key_here's BUG-0278 remap while in
// a session; mine() otherwise): the guest's own editors start from it (species_line.cpp own_key)
Key own_here(Kind kind)
{
    return C.sess && C.sess->connected() ? own_key_here(kind) : mine(kind).key;
}
bool host_shadows(Kind kind, const Key& k)
{
    return k.instance && C.sess && C.sess->connected() && C.sess->my_id() != 0 && host_world_key(kind, k.instance);
}

// the own cell: the player's cell model, then the level is rebuilt (the cell hatches again)
static Key g_cell_set;
static bool g_cell_rebuilding;
static double g_cell_rebuild_at, g_cell_last_rebuild;
// BUG-0349: the own cell is applied again after every load of a Cell world: g_cell_set (the key
// already applied) lived until the session end, so after a reload the guest kept the world's cell
// while the others drew its own one (and its next cell editor edited the host's species)
// BUG-0342: a rebuild asked for on the first frames of a freshly loaded Cell world left the guest's
// cell unable to eat for minutes (players; lanes 5/6: 0 of 8 plants it swam into, at the first
// load and after a reload); 5 s later it eats. The own cell waits until the loaded Cell world has
// run 5 s and 150 frames.
static double g_cell_since;
static uint64_t g_cell_since_frame;
static uint32_t g_cell_epoch_seen = 0xFFFFFFFFu;
static Key g_cell_orig;
static Key g_cell_save_prev;
static bool g_cell_saving = false;
static bool g_cell_was_in_cell, g_cell_in_editor, g_cell_adopt_after_editor; // BUG-1686 (#3)
static double g_cell_editor_back_at;
static bool creation_exceeds_live_tier(Kind k, const Key& key, void* live_prof = nullptr);

static void cell_save_start()
{
    if (game::mode_id() != modes::kCell)
        return;
    uint8_t* s = cell_S();
    if (!s)
        return;
    Key cur = cell_key();
    if (!cur.instance || !is_ephemeral_instance(cur.instance))
        return;
    Key dst = ephemeral_orig(cur);
    if (!dst.instance || is_ephemeral_instance(dst.instance))
        dst = g_cell_orig;
    if (!dst.instance || is_ephemeral_instance(dst.instance))
        dst = player_orig(0, kCell);
    if (!dst.instance || is_ephemeral_instance(dst.instance))
        return;
    g_cell_save_prev = cur;
    auto* d = (uint32_t*)(s + 0x10);
    d[0] = dst.instance;
    d[1] = dst.type ? dst.type : cur.type;
    d[2] = dst.group ? dst.group : cur.group;
    g_cell_saving = true;
}

static void cell_save_end()
{
    if (!g_cell_saving)
        return;
    g_cell_saving = false;
    if (game::mode_id() != modes::kCell || !g_cell_save_prev.instance)
        return;
    uint8_t* s = cell_S();
    if (!s)
        return;
    auto* d = (uint32_t*)(s + 0x10);
    d[0] = g_cell_save_prev.instance;
    d[1] = g_cell_save_prev.type;
    d[2] = g_cell_save_prev.group;
    g_cell_save_prev = {};
}

struct PendingCellSwap {
    bool active = false;
    bool queued = false;
    uint32_t gen = 0;
    uint32_t epoch = 0;
    Key key{};
};
static PendingCellSwap g_cell_swap;

static void apply_cell_swap_task(void*)
{
    g_cell_swap.queued = false;
    if (!g_cell_swap.active)
        return;
    const PendingCellSwap req = g_cell_swap;
    g_cell_swap.active = false;
    if (req.gen != g_apply_gen || !C.sess || !C.sess->connected() || game::mode_id() != modes::kCell)
        return;
    if (game::stage_epoch(modes::kCell) != req.epoch)
        return;
    uint8_t* s = cell_S();
    uint8_t* g = modes::cell_game();
    if (!s || !g || !req.key.instance || !key_exists(req.key))
        return;
    const double now = H ? H->time_seconds() : 0.0;
    g_cell_set = req.key;
    g_replace_pending[kCell] = false;
    auto* d = (uint32_t*)(s + 0x10);
    d[0] = req.key.instance; d[1] = req.key.type; d[2] = req.key.group;
    if (a_CellPreload)
        cdecl_call<void>(a_CellPreload, req.key.instance, req.key.type, req.key.group); // preload set (as the editor does)
    *(uint8_t*)(g + 0x51D8) = 1; // RebuildLevel on the next cell frame
    g_cell_rebuilding = true;
    g_cell_rebuild_at = now;
    g_cell_last_rebuild = now;
    g_swaps++;
    H->log(M, SK_INFO, "creations: own cell is now %08X (level rebuilt)", req.key.instance);
}

static void apply_own_cell()
{
    uint8_t* s = cell_S();
    uint8_t* g = modes::cell_game();
    if (!s || !g)
        return;
    g_cell_was_in_cell = true;
    double now = H->time_seconds();
    if (g_cell_in_editor) {
        g_cell_in_editor = false;
        g_cell_adopt_after_editor = true;
        g_cell_editor_back_at = now;
    }
    if (uint32_t e = game::stage_epoch(modes::kCell); e != g_cell_epoch_seen) {
        g_cell_epoch_seen = e;
        g_cell_since = now;
        g_cell_since_frame = H->frame_index();
        // BUG-0349: a new Cell world: its avatar has the world's model again
        g_cell_set = {};
        g_cell_orig = {};
        g_cell_rebuilding = false;
        g_cell_adopt_after_editor = false;
    }
    if (g_cell_saving)
        return;
    if (!g_cell_orig.instance) {
        Key c0 = cell_key();
        if (c0.instance && !is_ephemeral_instance(c0.instance))
            g_cell_orig = c0;
    }
    if (g_cell_rebuilding) { // wait for the new avatar with the new model, then join the partner
        uint8_t* av = modes::cell_at(*(uint32_t*)(g + 0x411C));
        if (av && *(uint32_t*)(av + 0xFC) == g_cell_set.instance && *(uint8_t*)(g + 0x51D8) == 0) {
            g_cell_rebuilding = false;
            if (C.cell_rebuilt)
                C.cell_rebuilt();
        } else if (now - g_cell_rebuild_at > 10.0) {
            g_cell_rebuilding = false; // safety timeout so a canceled/interrupted rebuild never wedges
        }
        return;
    }
    if (now - g_cell_since < 5.0 || H->frame_index() - g_cell_since_frame < 150)
        return;
    Key cur = cell_key();
    // BUG-1686 (#3): when Guest returns from Cell Editor with a newly evolved cell model, adopt cur as Guest's
    // active choice instead of reverting s+0x10 back to the pre-evolution cell or Host's cell.
    if (g_cell_adopt_after_editor) {
        bool guest = C.sess && C.sess->role() == net::Role::Client;
        Key hk = player_key(0, kCell);
        Key ho = player_orig(0, kCell);
        bool is_host_key = (hk.instance && cur == hk) || (ho.instance && cur == ho);
        if (guest && !one_creature() && cur.instance && !(cur == g_cell_set) && !is_host_key) {
            g_choice[kCell] = cur;
            g_chosen[kCell] = true;
            g_choice_epoch[kCell] = choice_epoch_now(kCell);
            g_cell_set = cur;
            g_replace_pending[kCell] = false;
            g_tier_check_pending[kCell] = false;
            g_cell_adopt_after_editor = false;
            g_last_check = 0; // immediately rescan and upload the evolved cell
            H->log(M, SK_INFO, "creations: adopted evolved Guest cell %08X after Cell Editor exit (BUG-1686)", cur.instance);
            return;
        }
        if (now - g_cell_editor_back_at < 1.5)
            return;
        g_cell_adopt_after_editor = false;
    }
    Key k = own_key_here(kCell);
    uint8_t* av = modes::cell_at(*(uint32_t*)(g + 0x411C));
    uint32_t live_av = av ? *(uint32_t*)(av + 0xFC) : 0u;
    bool force_replace = g_replace_pending[kCell];
    if (!force_replace && cellsync::borrow_active())
        return; // do not revert a test-borrowed Cell model (`coop.pool borrow <part>`) back to own_key_here
    // Check live cell_key() and live avatar model against k: never skip just because k == g_cell_set
    // (after vanilla Cell death/respawn or Editor Cancel the game reverts cell_key() back to the host's cell).
    bool already_applied = !force_replace && k == cur && (!live_av || live_av == k.instance);
    if (!k.instance || already_applied || !key_exists(k))
        return;
    // Tier guard for Cell picks (manual choose() or unbound lobby pick): never allow bypassing starter/live budget.
    const bool pending_pick = g_choice_unbound[kCell] || g_tier_check_pending[kCell];
    if (C.sess && C.sess->connected() && pending_pick && !g_replace_pending[kCell]) {
        const bool guest = C.sess->role() == net::Role::Client;
        if (guest && (own_progress::active() || cellsync::rivals_active()) && !own_progress::guest_synced())
            return;
        int food = 0;
        if (!cellsync::food_total(food))
            return;
        Option mo = mine(kCell);
        Key check_key = mo.key.instance ? mo.key : k;
        if (!mo.from_host && creation_exceeds_live_tier(kCell, check_key)) {
            H->log(M, SK_INFO,
                   "creations: blocked Cell swap to high-tier cell %08X (here %08X) -> choice reset (BUG-1849)",
                   check_key.instance, k.instance);
            g_choice_unbound[kCell] = false;
            g_tier_check_pending[kCell] = false;
            if (guest) {
                reset_session_choice(kCell);
            } else {
                g_chosen[kCell] = false;
                g_choice[kCell] = Key{};
            }
            if (C.feed)
                C.feed(i18n::tr("Creation locked: parts exceed your current stage tier (evolve at your nest)"));
            g_cell_set = cur;
            return;
        }
        g_tier_check_pending[kCell] = false;
    }
    if (!force_replace && k == g_cell_set && now - g_cell_last_rebuild < 2.0)
        return;
    if (g_cell_swap.queued)
        return;
    g_cell_swap.active = true;
    g_cell_swap.gen = g_apply_gen;
    g_cell_swap.epoch = game::stage_epoch(modes::kCell);
    g_cell_swap.key = k;
    if (H) {
        g_cell_swap.queued = true;
        H->run_outside_frame(apply_cell_swap_task, nullptr);
    } else {
        apply_cell_swap_task(nullptr);
    }
}

// BUG-0318: an editor that opens while the avatar's new body (SetSpecies) is still being built stayed
// black for good and could not be left (guest at 6.7 fps, request 0.3 s after "own avatar is now":
// 2 of 2; 60 s later: fine; at 60 fps the build takes a few frames). Editor requests wait until the
// last swap is 5 s and 300 frames old (coop.cpp h_Submit, submit_tick, own_editor_tick).
// The same holds for a new avatar (a world just loaded, a rejoin without a swap: lab 20261030-162204,
// the editor 1.7 s after the load stayed black): its body is built over the first frames as well.
static double g_swap_at = -100;
static uint64_t g_swap_frame = 0;
static double g_new_avatar_at = -100;
static uint64_t g_new_avatar_frame = 0;
bool avatar_swap_settling(double now)
{
    uint64_t f = H->frame_index();
    bool swap = g_swap_at >= 0 && (now - g_swap_at < 5.0 || f - g_swap_frame < 300);
    bool fresh = g_new_avatar_at >= 0 && (now - g_new_avatar_at < 5.0 || f - g_new_avatar_frame < 300);
    return swap || fresh;
}

// BUG-0928: SetSpecies gives the avatar the new species' health maximum and leaves its health as it was: a guest
// that went from its own creature (16 of 16) to the host's (10 at most) had 16 of 10 (a bar of "16" over a body
// with 10, regenerating on top), and the way back left a full creature at 10 of 16. On: the avatar keeps the share
// of its health over the swap (full stays full, half stays half, BUG-0928).
static void swap_health(void* av, float hp0, float max0)
{
    float max1 = game::max_health(av);
    if (game::is_dead(av) || !(hp0 > 0) || !(max0 > 0) || !(max1 > 0) || max1 == max0)
        return;
    float share = hp0 / max0 > 1.f ? 1.f : hp0 / max0;
    float hp1 = share * max1 < 1.f ? 1.f : share * max1;
    game::set_health(av, hp1);
    H->log(M, SK_INFO, "creations: own avatar's health %.1f/%.1f -> %.1f/%.1f over the swap (BUG-0928)", hp0, max0, hp1, max1);
}

// BUG-1173: SetSpecies on the avatar while a cinematic of the game plays (CRG_BrainUpgradeN: the DNA shared at the
// join crossed a brain level in the 3 s before the swap) left that cinematic playing for good: its camera part ran
// on, its caption never came (no pause, no OK), so Enter did nothing and the game's input lock held the guest until
// the next world load (no clicks, its own editor after the evolution vote never opened, lane 10 probe 2026-11-15:
// F6A4B1E1 for 40 s, 8 Enters; the same DNA after the swap: caption at 14 s, gone on the first Enter). The swap
// now waits until no cinematic plays. Off (`coop.fix creations.swap_after_cinematic off`): it swaps at once (0.7.14).
static bool g_swap_cine_fix = true;
COOP_FIX("creations.swap_after_cinematic", "BUG-1173", g_swap_cine_fix,
         "creations: the guest's own creature is applied only when no cinematic of the game plays (a brain upgrade's caption stayed away)");
static unsigned g_swap_cine_waits; // tests: ticks the swap waited for a cinematic
static bool g_swap_cine_waiting;
// BUG-1237: SetSpecies of a creation this game has not baked yet starts the game's own bake (IBakeManager): the own
// creature was drawn plain green for about 2 s after the swap (key frame S/050 of lab 20261117-154911). On: the bake is
// asked (outside the frame, as civ_species does) as soon as the own key is known here and resolves to a species
// (key_known + species_by_key: no bake request for a key without records, BUG-0341's class), every 0.5 s until it is
// baked, and the swap waits for it at most captain::kWait after the key was wanted (the load's 3 s settle wait runs at
// the same time; a change of the own creature in a running world has none). Off: no request, no wait (0.7.16.1); the
// bake state is still read (no request) so the tests see it at the swap (`coop.creations status`: own prebake).
static bool g_prebake_fix = true;
COOP_FIX("creations.own_prebake", "BUG-1237", g_prebake_fix,
         "creations: the own creature's model is baked before the swap, so it is not drawn plain green for seconds");
static Key g_pre_key;
static uint32_t g_pre_replace_gen;
static double g_pre_since, g_pre_next;
static int g_pre_bake = -2, g_swap_bake = -3;
static bool g_pre_queued;
static unsigned g_pre_asks, g_pre_waits, g_swap_baked, g_swap_unbaked;
static void prebake_task(void*)
{
    g_pre_queued = false;
    Key k = g_pre_key;
    if (game::mode_id() != modes::kCreature || !k.instance || !key_known(k))
        return;
    if (g_prebake_fix && !game::species_by_key({k.instance, k.type, k.group}))
        return;
    if (modsdk_hooks::has_hooks(SC_HOOK_CREATION_BAKE)) {
        ScEvCreationBake bev{};
        bev.struct_size = static_cast<uint32_t>(sizeof(bev));
        bev.peer_id = (C.sess && C.sess->connected()) ? static_cast<uint32_t>(C.sess->my_id()) : 0u;
        bev.creation_key = {k.instance, k.type, k.group};
        bev.part_count = 0u;
        bev.payload_bytes = 0u;
        bev.is_remote_puppet = 0u;
        if (modsdk_hooks::dispatch(SC_HOOK_CREATION_BAKE, &bev) == SC_HOOK_BLOCK)
            return;
    }
    g_pre_bake = game::model_baked({k.instance, k.type, k.group}, g_prebake_fix);
    g_pre_asks += g_prebake_fix && g_pre_bake == 0;
}
static void prebake_tick(const Key& k, double now, double seen_for, uint32_t replace_gen)
{
    if (!(k == g_pre_key) || replace_gen != g_pre_replace_gen) {
        // VIS-18: force a fresh bake check when Save & Replace updates an existing creature key in-place
        g_pre_key = k;
        g_pre_replace_gen = replace_gen;
        g_pre_since = now;
        g_pre_bake = -2;
        g_pre_next = now;
    }
    if (g_pre_queued || now < g_pre_next || seen_for < 1.0 || g_pre_bake == 1)
        return;
    g_pre_next = now + captain::kAskEvery;
    g_pre_queued = true;
    H->run_outside_frame(prebake_task, nullptr);
}

struct PendingAvatarSwap {
    bool active = false;
    bool queued = false;
    uint32_t gen = 0;
    void* raw_av = nullptr;
    game::LiveRef live_av{};
    uint32_t epoch = 0;
    Key key{};
    int bake = -2;
    double pre_since = 0.0;
};
static PendingAvatarSwap g_avatar_swap;

// Audit #303 P2 #1: verified EP1 cCreatureDisplayStrategy::UpdateAfterEditor (0x00D2C000, thiscall(disp, bool skipStance) ret 4).
// Refreshes avatar portrait, packmate portraits, diet icon, ability bar, and stance after live SetSpecies swaps.
constexpr uintptr_t kCreatureDisplayUpdateAfterEditorVA = 0x00D2C000u;

static void refresh_creature_display_after_swap()
{
    if (!H || !a_CreatureModeGet || game::mode_id() != modes::kCreature)
        return;
    void* av = game::avatar();
    if (!av || !skg::readable(av, 0xB24))
        return;
    void* sp = skg::field<void*>(av, 0xB20);
    if (!sp || !skg::readable(sp, 0x510))
        return;
    uintptr_t fn = H->rebase(kCreatureDisplayUpdateAfterEditorVA);
    if (!fn || !skg::readable((const void*)fn, 8))
        return;
    const auto* b = (const uint8_t*)fn;
    if (b[0] != 0x83 || b[1] != 0xEC || b[2] != 0x18 || b[3] != 0x55 || b[4] != 0x56 || b[5] != 0x57)
        return;
    void* cms = cdecl_call<void*>(a_CreatureModeGet);
    if (!cms || !skg::readable(cms, 0x6C))
        return;
    void* disp = skg::field<void*>(cms, 0x68);
    if (!disp || !skg::readable(disp, 0x60) || !skg::field<void*>(disp, 0x58))
        return;
    // Retail EP1 0x00D2C16F..0x00D2C1AA unconditionally dereferences 0x0578F7F8 -> Cast(0x0105A93D) -> Cast(0xEEEE8218).
    sui::Win root = sui::main_window();
    sui::Win diet = root ? sui::find(root, 0x0578F7F8u) : nullptr;
    void* iface = diet ? game::cast(diet, 0x0105A93Du) : nullptr;
    if (!iface || !game::cast(iface, 0xEEEE8218u))
        return;
    thiscall<void>(fn, disp, (uint8_t)0);
}

static void apply_avatar_swap_task(void*)
{
    g_avatar_swap.queued = false;
    if (!g_avatar_swap.active)
        return;
    const PendingAvatarSwap req = g_avatar_swap;
    g_avatar_swap.active = false;
    if (req.gen != g_apply_gen || !C.sess || !C.sess->connected() || game::mode_id() != modes::kCreature ||
        !a_SetSpecies)
        return;
    if (g_swap_cine_fix && world::cinematic_playing())
        return;
    void* av = game::avatar();
    if (!av || av != req.raw_av || game::world_epoch() != req.epoch || game::is_dead(av))
        return;
    if (req.live_av && !game::alive(req.live_av))
        return;
    void* prof = game::species_by_key({req.key.instance, req.key.type, req.key.group});
    if (!prof)
        return;
    const double now = H ? H->time_seconds() : 0.0;
    g_swap_bake = req.bake;
    (g_swap_bake == 1 ? g_swap_baked : g_swap_unbaked)++;
    int age = *(int*)((uint8_t*)av + 0xB34);
    float hp0 = game::health(av), max0 = game::max_health(av);
    thiscall<bool>(a_SetSpecies, av, prof, age, true);
    swap_health(av, hp0, max0);
    refresh_creature_display_after_swap();
    g_replace_pending[kCreature] = false;
    g_swap_at = now;
    g_swap_frame = H ? H->frame_index() : 0;
    g_swaps++;
    g_swapped_avatar = av;
    g_swapped_epoch = req.epoch;
    g_swapped_key = req.key;
    H->log(M, SK_INFO, "creations: own avatar is now %08X (bake %d, %.1f s after it was wanted, BUG-1237)",
           req.key.instance, g_swap_bake, now - req.pre_since);
}

static void apply_own_avatar()
{
    uint32_t m = game::mode_id();
    if (m == modes::kEditor || m == modes::kEdit) {
        if (g_cell_was_in_cell)
            g_cell_in_editor = true;
        return;
    }
    if (m != modes::kCell && m != modes::kLoad) {
        g_cell_was_in_cell = false;
        g_cell_in_editor = false;
        g_cell_adopt_after_editor = false;
    }
    if (m == modes::kCell && C.sess && C.sess->connected()) {
        apply_own_cell();
        return;
    }
    if (m != modes::kCreature || !C.sess || !C.sess->connected() || !a_SetSpecies)
        return;
    void* av = game::avatar();
    Key k = own_key_here(kCreature);
    if (!av || !k.instance)
        return;
    // SetSpecies while a world is still loading crashed (a null call inside the game): only on an
    // avatar that has lived for a few seconds
    double now = H->time_seconds();
    uint32_t epoch = game::world_epoch();
    if (g_sim_same_addr && g_seen_avatar && av != g_seen_avatar) { // tests: as if the address came back
        g_sim_same_addr = false;
        if (g_swapped_avatar == g_seen_avatar)
            g_swapped_avatar = av;
        g_seen_avatar = av;
    }
    if (av != g_seen_avatar || epoch != g_seen_epoch) {
        g_seen_avatar = av;
        g_seen_epoch = epoch;
        g_seen_since = now;
        g_new_avatar_at = now; // BUG-0318: a new avatar's body is still being built
        g_new_avatar_frame = H->frame_index();
    }
    if (!(avatar_species_key() == k) || g_replace_pending[kCreature]) // BUG-1237, VIS-18: bake during settle wait and on Save & Replace
        prebake_tick(k, now, now - g_seen_since, g_replace_gen[kCreature]);
    if (now - g_seen_since < 3.0)
        return;
    if (game::is_dead(av))
        return;
    Key cur = avatar_species_key();
    bool force_replace = g_replace_pending[kCreature];
    if (!force_replace && av == g_swapped_avatar && epoch == g_swapped_epoch && k == g_swapped_key && cur == k)
        return;
    if ((!(cur == k) || force_replace) && g_swap_cine_fix && world::cinematic_playing()) {
        if (!g_swap_cine_waiting)
            H->log(M, SK_INFO, "creations: own avatar %08X waits: cinematic %08X plays (BUG-1173)", k.instance,
                   world::cinematic_id());
        g_swap_cine_waiting = true;
        g_swap_cine_waits++;
        return;
    }
    g_swap_cine_waiting = false;
    if (!(cur == k) || force_replace) {
        void* prof = game::species_by_key({k.instance, k.type, k.group});
        if (!prof) {
            trace::ev("body", "own unresolved", "own creature %08X is not resolvable here (yet): the avatar stays %08X",
                      k.instance, cur.instance);
            return; // not resolvable (yet)
        }
        // BUG-1849 / BUG-1866: enforce live tier guard ONLY for new unbound/manual picks (never retroactively
        // wiping an existing worlds.ini world_record creature on reload/rejoin), and wait until own_progress::guest_synced()
        // so progressed Guests in Own Progress or Creature Rivals are never checked at stale Brain 0.
        // At Brain >= 1, creation_exceeds_live_tier still enforces has_outfit and total_cost > budget_cap while
        // preserving legitimate evolved creatures (max_abil / species_profile_exceeds_tier remain Brain 0 only).
        const bool pending_pick = g_choice_unbound[kCreature] || g_tier_check_pending[kCreature];
        if (C.sess && C.sess->connected() && pending_pick && !g_replace_pending[kCreature]) {
            const bool guest = C.sess->role() == net::Role::Client;
            if (guest && (own_progress::active() || creature_rivals::active()) && !own_progress::guest_synced())
                return;
            const int brain = game::brain_level();
            if (brain < 0)
                return;
            Option mo = mine(kCreature);
            Key check_key = mo.key.instance ? mo.key : k;
            if (!mo.from_host && creation_exceeds_live_tier(kCreature, check_key, prof)) {
                H->log(M, SK_INFO,
                       "creations: blocked Brain %d swap to high-tier creature %08X (here %08X) -> choice reset (BUG-1849)",
                       brain, check_key.instance, k.instance);
                g_choice_unbound[kCreature] = false;
                g_tier_check_pending[kCreature] = false;
                if (guest) {
                    reset_session_choice(kCreature);
                } else {
                    g_chosen[kCreature] = false;
                    g_choice[kCreature] = Key{};
                }
                if (C.feed)
                    C.feed(i18n::tr("Creation locked: parts exceed your current stage tier (evolve at your nest)"));
                g_swapped_avatar = av;
                g_swapped_epoch = epoch;
                g_swapped_key = cur;
                return;
            }
            g_tier_check_pending[kCreature] = false;
        }
        if (k == g_pre_key && captain::swap_waits(g_prebake_fix, g_pre_bake, now - g_pre_since)) {
            g_pre_waits++; // BUG-1237: not baked yet
            return;
        }
        if (g_avatar_swap.queued)
            return;
        g_avatar_swap.active = true;
        g_avatar_swap.gen = g_apply_gen;
        g_avatar_swap.raw_av = av;
        g_avatar_swap.live_av = game::live_ref(av, 0x018EB45Eu);
        g_avatar_swap.epoch = epoch;
        g_avatar_swap.key = k;
        g_avatar_swap.bake = (k == g_pre_key) ? g_pre_bake : -2;
        g_avatar_swap.pre_since = g_pre_since;
        if (H) {
            g_avatar_swap.queued = true;
            H->run_outside_frame(apply_avatar_swap_task, nullptr);
        } else {
            apply_avatar_swap_task(nullptr);
        }
        return;
    }
    g_swapped_avatar = av;
    g_swapped_epoch = epoch;
    g_swapped_key = k;
}

// ---- BUG-0358: the ability bar after the own creature swap ----
// The creature HUD's ability bar (SporeCoop::AbilityBar_ptr, 5 rows x 5 slots of {ability index,
// flag}) is filled by the game (SporeCoop::AbilityBar_Rebuild) when the stage's HUD starts, from the
// avatar it has then: the loaded world's species. SetSpecies gives the avatar our own creature and
// its abilities but leaves the bar as it was. A slot whose index is past the new ability count made
// the game's slot lookup (SporeCoop::AbilityBar_Ability) read past the species' ability array, and
// every key press of the creature stage (CreatureMode OnKeyDown -> AbilityBar_FindByKey) faulted on
// that garbage at 0xD4A397 (lab 20261031-185843 campaign#2: 203 caught faults on one guest; the
// world's species had more abilities than the guest's own creature). The bar is built again
// whenever the avatar's abilities change under the same avatar (our swap), and whenever a slot
// points past the avatar's abilities.
static uintptr_t a_BarPtr, a_BarRebuild;
static void* g_bar_avatar;
static uint32_t g_bar_sig;
bool g_bar_queued;
unsigned g_bar_rebuilds;


uint8_t* bar_table()
{
    if (!a_BarPtr || game::mode_id() != modes::kCreature)
        return nullptr;
    uint8_t* bar = *(uint8_t**)a_BarPtr;
    if (!bar || !skg::readable(bar, 0xD8))
        return nullptr;
    int rows = *(int*)(bar + 0xC8), cols = *(int*)(bar + 0xCC);
    return rows > 0 && rows <= 5 && cols > 0 && cols <= 5 ? bar : nullptr;
}

BarState bar_state(void* av)
{
    BarState st;
    uint8_t* bar = bar_table();
    if (!bar || !av)
        return st;
    st.abilities = vcall<int>(av, 0xB0 / 4);
    int rows = *(int*)(bar + 0xC8), cols = *(int*)(bar + 0xCC);
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            int idx = *(int*)(bar + r * 0x28 + c * 8);
            if (idx == -1)
                continue;
            st.used++;
            st.max_index = std::max(st.max_index, idx);
            if (idx < 0 || idx >= st.abilities)
                st.stale++;
        }
    return st;
}

// the avatar's abilities: their count and objects (vt 0xB0 count, vt 0xB4 GetAbility(i))
static uint32_t ability_sig(void* av)
{
    int n = vcall<int>(av, 0xB0 / 4);
    uint32_t h = 2166136261u ^ (uint32_t)n;
    for (int i = 0; i < n && i < 64; i++)
        h = (h ^ (uint32_t)(uintptr_t)vcall<void*>(av, 0xB4 / 4, i)) * 16777619u;
    return h;
}

void bar_rebuild_task(void*)
{
    g_bar_queued = false;
    void* av = game::avatar();
    if (!a_BarRebuild || !av || !bar_table())
        return;
    refresh_creature_display_after_swap();
    cdecl_call<void>(a_BarRebuild);
    g_bar_rebuilds++;
    BarState st = bar_state(av);
    H->log(M, SK_INFO, "creations: ability bar built again for the avatar's %d abilities (%d slots, %d past them)",
           st.abilities, st.used, st.stale);
}

static void bar_tick()
{
    if (g_bar_queued || !a_BarRebuild)
        return;
    void* av = game::avatar();
    if (!av || !bar_table())
        return;
    uint32_t sig = ability_sig(av);
    bool rebuild = false;
    if (av != g_bar_avatar) { // a new avatar: the game builds its bar itself
        g_bar_avatar = av;
        g_bar_sig = sig;
    } else if (sig != g_bar_sig) { // the same avatar with other abilities (SetSpecies)
        g_bar_sig = sig;
        rebuild = true;
    }
    if (!rebuild && bar_state(av).stale > 0)
        rebuild = true;
    if (rebuild) {
        g_bar_queued = true;
        H->run_outside_frame(bar_rebuild_task, nullptr);
    }
}

// ---- explicit Space UFO choice (coop.creations choose ufo <hex> / F9) ----
// Applies an explicitly chosen UFO to player_empire()->mUFOKey via SporeCoop::Empire_SetSpacecraftKey.
// On a guest in Space Together (or whenever a 0x7C...... remapped key is applied), savestrip hooks
// restore the world's original mUFOKey while saving so foreign or remapped keys never leak into a save.
static Key g_ufo_orig;
static Key g_ufo_applied;
static Key g_ufo_apply_want;
static uint32_t g_ufo_epoch = 0;
static double g_ufo_since = 0;
static bool g_ufo_orig_read = false;
static bool g_ufo_saving = false;
static bool g_ufo_apply_queued = false;
static bool g_ufo_was_in_space = false;
static bool g_ufo_in_editor = false;
static bool g_ufo_adopt_after_editor = false;
static bool g_ufo_restore_orig = false;
static bool g_ufo_apply_force = false; // VIS-18: force Empire_SetSpacecraftKey re-apply on Save & Replace
static bool g_ufo_guest_together = false; // BUG-1746: captured at apply time because on_session_end runs after g_sess.leave()

static bool ufo_is_guest_together()
{
    return C.sess && C.sess->role() == net::Role::Client && !spaceext::rivals() && !spacerivals::active();
}

static void ufo_apply_task(void*)
{
    g_ufo_apply_queued = false;
    bool restore = g_ufo_restore_orig;
    g_ufo_restore_orig = false;
    bool force = g_ufo_apply_force;
    g_ufo_apply_force = false;
    if (g_ufo_saving || !g_ufo_apply_want.instance || game::mode_id() != modes::kSpace ||
        !C.sess || !C.sess->connected())
        return;
    uint8_t* emp = player_empire();
    if (!emp)
        return;
    Key cur = ufo_key();
    if (!force && cur == g_ufo_apply_want) {
        g_ufo_applied = restore ? Key{} : g_ufo_apply_want;
        g_ufo_guest_together = !restore && ufo_is_guest_together();
        return;
    }
    if (!restore && !g_ufo_orig_read && cur.instance) {
        g_ufo_orig = cur;
        g_ufo_orig_read = true;
    }
    uint32_t rk[3] = {g_ufo_apply_want.instance, g_ufo_apply_want.type, g_ufo_apply_want.group};
    if (a_SetSpacecraft)
        thiscall<void>(a_SetSpacecraft, emp, (const uint32_t*)rk);
    else
        memcpy(emp + 0xB8, rk, 12);
    if (!restore)
        g_replace_pending[kUfo] = false;
    g_ufo_applied = restore ? Key{} : g_ufo_apply_want;
    g_ufo_guest_together = !restore && ufo_is_guest_together();
    H->log(M, SK_INFO, "creations: %s spaceship %08X/%08X/%08X on cEmpire::mUFOKey (orig %08X%s)",
           restore ? "restored original" : "applied chosen", g_ufo_apply_want.instance, g_ufo_apply_want.type,
           g_ufo_apply_want.group, g_ufo_orig.instance, force ? ", replace" : "");
}

static void apply_own_ufo(double now)
{
    if (g_ufo_saving || g_ufo_apply_queued || !C.sess || !C.sess->connected())
        return;
    uint32_t m = game::mode_id();
    if (m == modes::kEditor || m == modes::kEdit) {
        if (g_ufo_was_in_space)
            g_ufo_in_editor = true;
        return;
    }
    if (m != modes::kSpace) {
        if (m != modes::kLoad && m != modes::kScenario) {
            g_ufo_was_in_space = false;
            g_ufo_in_editor = false;
            g_ufo_adopt_after_editor = false;
        }
        return;
    }
    g_ufo_was_in_space = true;
    uint32_t ep = game::stage_epoch(modes::kSpace);
    if (g_ufo_in_editor) {
        g_ufo_in_editor = false;
        g_ufo_adopt_after_editor = true;
        g_ufo_epoch = ep;
        g_ufo_since = now;
    } else if (ep != g_ufo_epoch) {
        g_ufo_epoch = ep;
        g_ufo_since = now;
        g_ufo_orig = {};
        g_ufo_orig_read = false;
        g_ufo_applied = {};
        g_ufo_adopt_after_editor = false;
    }
    uint8_t* emp = player_empire();
    if (!emp)
        return;
    Key cur = ufo_key();
    if (!g_ufo_orig_read && cur.instance) {
        g_ufo_orig = cur;
        g_ufo_orig_read = true;
    }
    if (g_ufo_adopt_after_editor) {
        if (explicitly_chosen(kUfo) && cur.instance && !(cur == g_ufo_applied) && !(cur == g_ufo_orig)) {
            // Player saved a new ship in the Space Ship Editor: drop the older explicit choice
            // so we do not revert the newly edited ship.
            g_chosen[kUfo] = false;
            g_choice[kUfo] = {};
            g_ufo_applied = {};
            g_replace_pending[kUfo] = false;
            g_ufo_adopt_after_editor = false;
            g_last_check = 0;
            H->log(M, SK_INFO, "creations: Space editor saved ship %08X; cleared previous explicit UFO choice",
                   cur.instance);
            return;
        }
        if (now - g_ufo_since < 2.0)
            return;
        g_ufo_adopt_after_editor = false;
    }
    if (now - g_ufo_since < 2.0)
        return;
    bool force_replace = g_replace_pending[kUfo]; // VIS-18: honor Save & Replace on UFOs
    if (!explicitly_chosen(kUfo) && !force_replace) {
        if (g_ufo_applied.instance) {
            if (cur == g_ufo_applied && g_ufo_orig.instance && !(cur == g_ufo_orig) && key_exists(g_ufo_orig)) {
                g_ufo_apply_want = g_ufo_orig;
                g_ufo_restore_orig = true;
                g_ufo_apply_force = false;
                g_ufo_apply_queued = true;
                H->run_outside_frame(ufo_apply_task, nullptr);
            } else {
                g_ufo_applied = {};
            }
        }
        return;
    }
    Key want = explicitly_chosen(kUfo) ? own_key_here(kUfo) : cur;
    if (!want.instance || !key_exists(want))
        return;
    if (!force_replace && cur == want) {
        g_ufo_applied = want;
        g_ufo_guest_together = ufo_is_guest_together();
        return;
    }
    g_ufo_apply_want = want;
    g_ufo_restore_orig = false;
    g_ufo_apply_force = force_replace;
    g_ufo_apply_queued = true;
    H->run_outside_frame(ufo_apply_task, nullptr);
}

static void ufo_save_start()
{
    if (!g_ufo_applied.instance || !g_ufo_orig.instance || g_ufo_applied == g_ufo_orig)
        return;
    bool remapped = (g_ufo_applied.instance & 0xFF000000u) == 0x7C000000u;
    bool guest_together = g_ufo_guest_together || ufo_is_guest_together();
    if (!remapped && !guest_together)
        return;
    uint8_t* emp = player_empire();
    if (emp && ufo_key() == g_ufo_applied) {
        uint32_t rk[3] = {g_ufo_orig.instance, g_ufo_orig.type, g_ufo_orig.group};
        memcpy(emp + 0xB8, rk, 12);
        g_ufo_saving = true;
    }
}

static void ufo_save_end()
{
    if (!g_ufo_saving)
        return;
    uint8_t* emp = player_empire();
    if (emp && ufo_key() == g_ufo_orig) {
        uint32_t rk[3] = {g_ufo_applied.instance, g_ufo_applied.type, g_ufo_applied.group};
        memcpy(emp + 0xB8, rk, 12);
    }
    g_ufo_saving = false;
}

// Stage E1: Immutable read-only snapshots supplied from species_line.cpp (no creations -> species_line calls).
static SaveLineKeys g_save_line_keys;
static OwnLineSnapshot g_own_line;

void set_save_line_keys(SaveLineKeys keys) { g_save_line_keys = std::move(keys); }
void clear_save_line_keys() { g_save_line_keys = {}; }
void set_own_line_snapshot(OwnLineSnapshot snap) { g_own_line = std::move(snap); }

// Audit #303 #1, #280 VA-P1-01 & CORE-07: strip any session-ephemeral (0x7A/0x7B/0x7C/0x7D) key from .spo save
// streams. Delegate species-line keys (0x7B creatures/vehicles/buildings and 0x7C line creatures) to
// species_line::save_key_filter and civ_own_designs::save_key_filter so saves substitute the world's species/culture
// design rather than a remote peer's private EditorSaves ID.
static bool creations_save_key_filter(uint32_t k[3])
{
    if (!k[0] || !is_ephemeral_instance(k[0]))
        return false;
    if (should_delegate_save_key_to_line(k[0], k[1], g_save_line_keys.contains(k[0], k[1], k[2])))
        return false;
    Key orig = ephemeral_orig({k[0], k[1], k[2]});
    if (!orig.instance || is_ephemeral_instance(orig.instance)) {
        if (k[1] == kInfo[kCreature].type)
            orig = player_orig(0, kCreature);
        else if (k[1] == kInfo[kCell].type)
            orig = g_cell_orig.instance ? g_cell_orig : player_orig(0, kCell);
        else if (k[1] == kInfo[kUfo].type)
            orig = g_ufo_orig.instance ? g_ufo_orig : player_orig(0, kUfo);
    }
    if (orig.instance && !is_ephemeral_instance(orig.instance)) {
        k[0] = orig.instance;
        if (orig.type)
            k[1] = orig.type;
        if (orig.group)
            k[2] = orig.group;
    } else {
        k[0] = 0;
        k[1] = 0;
        k[2] = 0;
    }
    g_save_eph_stripped++;
    return true;
}

// ---- api ----
bool init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    a_GetDb = H->sym("Resource::GetDatabaseByID");
    a_OpNew = H->sym("Memory::operator_new_named");
    a_DbCtor = H->sym("Resource::DatabasePackedFile::ctor");
    a_RmPtr = H->sym("Resource::ResourceManager_ptr");
    a_SetSpecies = H->sym("Simulator::cCreatureAnimal::SetSpecies");
    a_SpeciesMgr = H->sym("Editors::cSpeciesManager::Get");
    a_GetEmpire = H->sym("Simulator::GetPlayerEmpire");
    a_SetSpacecraft = H->sym("SporeCoop::Empire_SetSpacecraftKey");
    a_CellPreload = H->sym("Simulator::Cell::PreloadModel");
    a_BarPtr = H->sym("SporeCoop::AbilityBar_ptr");
    a_BarRebuild = H->sym("SporeCoop::AbilityBar_Rebuild");
    a_CreatureModeGet = H->sym("App::cCreatureModeStrategy::Get");
    a_BakeMgrGet = H->sym("Editors::IBakeManager::Get");
    if (uintptr_t fp = H->rebase(kSpeciesFindProfileVA)) {
        if (H->hook_create(M, (void*)fp, (void*)&h_SpeciesFindProfile, (void**)&o_SpeciesFindProfile) != 0)
            H->log(M, SK_WARN, "creations: failed to hook cSPEditorSpeciesManager::FindProfile (0x%08X)",
                   (unsigned)kSpeciesFindProfileVA);
    }
    savestrip::add_save_hooks(ufo_save_start, ufo_save_end);
    savestrip::add_save_hooks(cell_save_start, cell_save_end);
    savestrip::add_key_filter(creations_save_key_filter);
    captain_init(); // BUG-1279: the property list save guard
    library_init(); // BUG-0873: persistent shared creations library
    return a_GetDb && a_OpNew && a_DbCtor && a_RmPtr;
}

// back from an editor: the edited creature (a new creation in My Creations) is the own one now
// (the avatar appears a moment after the mode changes: wait for it). The same for a cell: until
// 2026-10-24 only creatures were taken over, and a guest with other cells in My Creations got its
// newest older cell back (and a level rebuild) right after its own cell editor.
static bool g_was_in_editor;
static double g_adopt_until, g_adopt_read;
static Kind g_adopt_kind;
static std::set<uint32_t> g_before_editor[kKinds];              // own creations when the editor opened (BUG-0278)
static std::map<uint32_t, uint32_t> g_before_editor_hash[kKinds]; // BEM/XML content hashes on editor entry (Save & Replace)
static Key g_live_stage_key[kKinds];                            // last live stage key seen before editor entry
static Key g_editor_entry_key[kKinds], g_host_entry_key[kKinds];
static uint32_t g_editor_entry_hash[kKinds], g_host_entry_hash[kKinds];
static unsigned g_adopt_skipped; // tests: returns from an editor that took over nothing of the world's

static uint32_t bem_content_hash(Kind k, const Key& key)
{
    if (!key.instance)
        return 0;
    if (g_es_ok) {
        if (const dbpf::Entry* e = g_es.find({key.instance, kBem, kInfo[k].group})) {
            std::vector<uint8_t> d;
            if (g_es.read(*e, d) && !d.empty())
                return fnv(d.data(), d.size());
        }
        if (const dbpf::Entry* e = g_es.find({key.instance, kInfo[k].type, kInfo[k].group})) {
            std::vector<uint8_t> d;
            if (g_es.read(*e, d) && !d.empty())
                return fnv(d.data(), d.size());
        }
    }
    std::vector<dbpf::Record> recs;
    if (records_from_game(key, recs)) {
        for (auto& r : recs)
            if (r.key.type == kBem && r.key.instance == key.instance && !r.data.empty())
                return fnv(r.data.data(), r.data.size());
        for (auto& r : recs)
            if (r.key.type == kInfo[k].type && r.key.instance == key.instance && !r.data.empty())
                return fnv(r.data.data(), r.data.size());
    }
    return 0;
}

static bool adopt_after_editor(double now)
{
    uint32_t m = game::mode_id();
    bool editor = m == modes::kEdit || m == modes::kEditor;
    if (!g_was_in_editor && now > g_adopt_until) {
        if (m == modes::kCreature) {
            if (Key ak = avatar_species_key(); ak.instance)
                g_live_stage_key[kCreature] = ak;
        } else if (m == modes::kCell) {
            if (Key ck = cell_key(); ck.instance)
                g_live_stage_key[kCell] = ck;
        }
    }
    if (editor && !g_was_in_editor) {
        g_was_in_editor = true;
        g_opts_read = -100; // what was there before: a new creation or changed hash after it is the editor's
        refresh_options(now);
        for (int k = 0; k < kKinds; k++) {
            g_before_editor[k].clear();
            g_before_editor_hash[k].clear();
            size_t hashed = 0;
            for (auto& o : g_opts[k]) {
                g_before_editor[k].insert(o.key.instance);
                if (hashed < 64) {
                    if (uint32_t h = bem_content_hash((Kind)k, o.key))
                        g_before_editor_hash[k][o.key.instance] = h;
                    hashed++;
                }
            }
            g_editor_entry_key[k] = mine((Kind)k).key;
            g_editor_entry_hash[k] = bem_content_hash((Kind)k, g_editor_entry_key[k]);
            g_host_entry_key[k] = g_live_stage_key[k];
            g_host_entry_hash[k] = bem_content_hash((Kind)k, g_host_entry_key[k]);
        }
    }
    if (g_was_in_editor && (m == modes::kCreature || m == modes::kCell)) {
        g_was_in_editor = false;
        g_adopt_until = now + 15.0;
        g_adopt_kind = m == modes::kCell ? kCell : kCreature;
        g_adopt_read = 0;
    } else if (g_was_in_editor && m == modes::kMenu) {
        g_was_in_editor = false;
    }
    if (now > g_adopt_until)
        return false;
    Key a = g_adopt_kind == kCell ? cell_key() : avatar_species_key();
    if (!a.instance)
        return true; // not yet: do not apply the old one meanwhile
    if (C.sess->role() == net::Role::Client) {
        // BUG-0278: a guest takes over only what the editor saved: the newest own creation that was
        // not in My Creations when the editor opened (or an existing own creation whose BEM content
        // hash changed on "Save & Replace"). Hold apply_own_avatar() while waiting for EditorSaves flush.
        if (now - g_adopt_read < 1.0)
            return true;
        g_adopt_read = now;
        g_opts_read = -100;
        refresh_options(now);
        Key pick;
        bool replaced = false;
        for (auto& o : g_opts[g_adopt_kind]) // newest first
            if (!g_before_editor[g_adopt_kind].count(o.key.instance)) {
                pick = o.key;
                break;
            }
        if (!pick.instance) {
            // Check for "Save & Replace" (same instanceId, changed BEM/XML content hash).
            Key ek = g_editor_entry_key[g_adopt_kind];
            if (ek.instance && g_editor_entry_hash[g_adopt_kind]) {
                uint32_t h = bem_content_hash(g_adopt_kind, ek);
                if (h && h != g_editor_entry_hash[g_adopt_kind]) {
                    pick = ek;
                    replaced = true;
                }
            }
        }
        if (!pick.instance) {
            for (auto& o : g_opts[g_adopt_kind]) {
                auto it = g_before_editor_hash[g_adopt_kind].find(o.key.instance);
                if (it == g_before_editor_hash[g_adopt_kind].end())
                    continue;
                uint32_t h = bem_content_hash(g_adopt_kind, o.key);
                if (h && h != it->second) {
                    pick = o.key;
                    replaced = true;
                    break;
                }
            }
        }
        if (!pick.instance) {
            if (now + 1.0 > g_adopt_until) {
                g_adopt_until = 0;
                g_adopt_skipped++;
                H->log(M, SK_INFO, "creations: back from the editor, no new own %s (the avatar keeps %08X)",
                       kInfo[g_adopt_kind].name, a.instance);
                return false;
            }
            return true; // still waiting for EditorSaves.package flush: do not prematurely swap back to old creature
        }
        g_adopt_until = 0;
        if (!replaced && g_guest_world_fix && !(g_chosen[g_adopt_kind] && g_choice[g_adopt_kind].instance)) {
            // BUG-0345: the editor's result is the own one in this world (not a choice for every world)
            uint32_t world = modes::current_world();
            if (world && !g_chosen[g_adopt_kind]) {
                world_record_set(g_adopt_kind, world, pick.instance);
                g_last_check = 0; // share now
                H->log(M, SK_INFO, "creations: back from the editor, own %s %08X in this world", kInfo[g_adopt_kind].name, pick.instance);
                return false;
            }
        }
        Option cur_opt = mine(g_adopt_kind);
        if (!(pick == cur_opt.key) || cur_opt.from_host || !g_chosen[g_adopt_kind]) {
            choose(g_adopt_kind, pick);
            g_tier_check_pending[g_adopt_kind] = false; // BUG-1866: legitimately evolved in nest editor
            H->log(M, SK_INFO, "creations: back from the editor, own %s %08X", kInfo[g_adopt_kind].name, pick.instance);
        }
        if (replaced) {
            g_replace_gen[g_adopt_kind]++;
            g_replace_inst[g_adopt_kind] = pick.instance;
            g_replace_pending[g_adopt_kind] = true;
            g_sent_id[g_adopt_kind] = 0;
            g_last_check = 0;
            H->log(M, SK_INFO, "creations: back from the editor, replaced own %s %08X (gen %u)",
                   kInfo[g_adopt_kind].name, pick.instance, g_replace_gen[g_adopt_kind]);
        }
        return false;
    }
    g_adopt_until = 0;
    if (is_host()) { // BUG-0344: only clear custom choice if the avatar species actually changed (not on Cancel)
        g_opts_read = -100;
        refresh_options(now);
        uint32_t new_hash = bem_content_hash(g_adopt_kind, a);
        bool hash_changed = new_hash && g_host_entry_hash[g_adopt_kind] && new_hash != g_host_entry_hash[g_adopt_kind];
        bool key_changed = g_host_entry_key[g_adopt_kind].instance && !(a == g_host_entry_key[g_adopt_kind]);
        bool new_saved = !g_before_editor[g_adopt_kind].count(a.instance);
        bool had_custom = g_chosen[g_adopt_kind] && g_choice[g_adopt_kind] == g_host_entry_key[g_adopt_kind];
        if ((key_changed && (new_saved || !had_custom)) || hash_changed) {
            g_choice_epoch[g_adopt_kind] = kNoEpoch;
            if (hash_changed) {
                g_sent_id[g_adopt_kind] = 0;
                g_last_check = 0;
                // BUG-1746: invalidate host per-peer send caches so Save & Replace re-syncs
                for (auto& [pid, sent] : g_own_sent)
                    sent.erase(a.instance);
                for (auto& [pid, sent] : g_world_species_sent)
                    sent.erase(a.instance);
                H->log(M, SK_INFO, "creations: host replaced %s %08X in editor: re-sharing",
                       kInfo[g_adopt_kind].name, a.instance);
            }
        }
        return false;
    }
    if (!(a == mine(g_adopt_kind).key)) {
        g_opts_read = -100;
        refresh_options(now);
        choose(g_adopt_kind, a);
        g_tier_check_pending[g_adopt_kind] = false; // BUG-1866: legitimately evolved in editor
        H->log(M, SK_INFO, "creations: back from the editor, own %s %08X", kInfo[g_adopt_kind].name, a.instance);
    }
    return false;
}

// BUG-0345: a guest playing its own creation records the world it plays it in and says so, once
static void own_world_tick()
{
    if (!g_guest_world_fix || !C.sess || C.sess->role() != net::Role::Client)
        return;
    int m = game::mode_id();
    Kind k = m == modes::kCell ? kCell : m == modes::kCreature ? kCreature : kKinds;
    void* av = k == kCreature ? game::avatar() : nullptr;
    if (k == kKinds || (k == kCreature && !av) || (k == kCell && !modes::cell_game()))
        return;
    // BUG-2252: do not record/announce Guest's own Creature species during intro/migration cinematics,
    // while still inside an unhatched egg or waiting hatchling state, or while receiving/loading a world.
    if (k == kCreature) {
        uint32_t rx_got = 0, rx_total = 0;
        const bool rx_active = world::progress(rx_got, rx_total);
        if (!game::own_world_creature_ready(world::cinematic_playing(), game::avatar_in_egg(av),
                                            game::hatchling_waiting(av), rx_active, world::load_queued(),
                                            game::leaving_stage()))
            return;
    }
    Option o = mine(k);
    uint32_t world = modes::current_world();
    // Never persist a host/world species fallback into worlds.ini even if its ID collides with g_opts[k].
    if (!o.key.instance || o.from_host || !world || !own_option(k, o.key))
        return;
    Key here = own_key_here(k), now = k == kCreature ? avatar_species_key() : cell_key();
    if (!here.instance || !(here == now))
        return; // not (yet) applied
    world_record_set(k, world, o.key.instance);
    if (g_own_told.insert({(int)k, world, o.key.instance}).second && C.notice) {
        std::string who = C.name_of ? C.name_of(C.sess->my_id()) : std::string(i18n::tr("A guest"));
        const char* kind_tr = i18n::tr(kInfo[k].name);
        char b[256];
        if (o.name.empty())
            snprintf(b, sizeof b, i18n::tr("%s plays its own %s"), who.c_str(), kind_tr);
        else
            snprintf(b, sizeof b, i18n::tr("%s plays its own %s '%s'"), who.c_str(), kind_tr, o.name.c_str());
        C.notice(b);
    }
}

// BUG-1289: this guest has creatures of its own and plays none of them here (it did not choose "the world's own")
static bool late_pick()
{
    if (!C.sess || C.sess->role() != net::Role::Client || one_creature() || g_opts[kCreature].empty())
        return false;
    if (g_chosen[kCreature] && !g_choice[kCreature].instance)
        return false; // the player's own choice: the world's species
    return !plays_own(kCreature);
}

bool plays_own(Kind k)
{
    Option o = mine(k);
    return !o.from_host && own_option(k, o.key);
}

bool late_row(double now)
{
    if (!g_late_fix || !C.sess || C.sess->role() != net::Role::Client || !C.sess->connected() || one_creature())
        return false;
    uint32_t m = game::mode_id();
    if (m == modes::kMenu)
        return true; // the lobby: the creature it plays in the host's world (a choice outside a world, above)
    if (m != modes::kTribe && m != modes::kCiv)
        return false;
    refresh_options(now);
    return late_pick() || now - g_late_cycled < 30.0;
}

// BUG-1289: a choice made outside a world takes the first stage world of the session; a guest playing the host's
// species in Tribe or Civ although it has own creatures is told once per world how to pick one
static void late_tick(double now)
{
    if (!g_late_fix || C.sess->role() != net::Role::Client)
        return;
    uint32_t m = game::mode_id();
    bool stage = m == modes::kCell || m == modes::kCreature || m == modes::kTribe || m == modes::kCiv;
    // BUG-1849: require a real planet name (<Planet>.spo) so transient "SaveGame" / "snapshot.spo" never burns the lobby choice.
    std::string wname = stage ? modes::current_world_name() : std::string();
    uint32_t w = stage && world_name::is_planet(wname) ? modes::current_world() : 0;
    if (!w)
        return;
    for (int k : {(int)kCreature, (int)kCell})
        if (g_choice_unbound[k]) {
            if (k == kCreature && m == modes::kCreature) {
                if ((own_progress::active() || creature_rivals::active()) && !own_progress::guest_synced())
                    continue; // BUG-1866: wait until Guest's real brain level syncs from Host before tier check
                int brain = game::brain_level();
                if (brain < 0)
                    continue; // BUG-1849: wait until avatar exists before evaluating live tier guard
                if (g_chosen[k] && g_choice[k].instance && creation_exceeds_live_tier(kCreature, g_choice[k])) {
                    g_choice_unbound[k] = false;
                    g_tier_check_pending[k] = false;
                    H->log(M, SK_INFO,
                           "creations: lobby creature %08X blocked at Brain %d for world %08X -> session reset (BUG-1849)",
                           g_choice[k].instance, brain, w);
                    reset_session_choice(kCreature);
                    if (C.feed)
                        C.feed(i18n::tr("Creation locked: parts exceed your current stage tier (evolve at your nest)"));
                    continue;
                }
            } else if (k == kCell && m == modes::kCell) {
                if ((own_progress::active() || cellsync::rivals_active()) && !own_progress::guest_synced())
                    continue;
                int food = 0;
                if (!cellsync::food_total(food))
                    continue;
                if (g_chosen[k] && g_choice[k].instance && creation_exceeds_live_tier(kCell, g_choice[k])) {
                    g_choice_unbound[k] = false;
                    g_tier_check_pending[k] = false;
                    H->log(M, SK_INFO,
                           "creations: lobby cell %08X blocked for world %08X -> session reset (BUG-1849)",
                           g_choice[k].instance, w);
                    reset_session_choice(kCell);
                    if (C.feed)
                        C.feed(i18n::tr("Creation locked: parts exceed your current stage tier (evolve at your nest)"));
                    continue;
                }
            }
            g_choice_unbound[k] = false;
            g_tier_check_pending[k] = false;
            if (g_chosen[k] && g_choice[k].instance) {
                world_record_set(k, w, g_choice[k].instance);
                g_late_bound++;
                H->log(M, SK_INFO, "creations: our %s %08X, chosen outside a world, holds for world %08X (BUG-1289)",
                       kInfo[k].name, g_choice[k].instance, w);
                g_last_check = 0;
            }
        }
    if (m != modes::kTribe && m != modes::kCiv)
        return;
    if (w != g_late_seen_world) {
        g_late_seen_world = w;
        g_late_seen_at = now;
    }
    if (g_late_told_world == w || now - g_late_seen_at < 15.0)
        return;
    refresh_options(now);
    if (!late_pick())
        return;
    g_late_told_world = w;
    g_late_told++;
    H->log(M, SK_INFO, "creations: we play the host's species here and have %u creature(s) of our own: the co-op "
                       "window offers them (BUG-1289)", (unsigned)g_opts[kCreature].size());
    if (C.feed)
        C.feed(i18n::tr("you play the host's species here: pick your own creature with < > in the co-op window"));
}

static void retry_transient_applied()
{
    std::vector<std::tuple<uint8_t, Kind, uint32_t, std::vector<uint8_t>>> todo;
    for (auto& [ok, ap] : g_applied) {
        if (!ap.retry || ap.pending_data.empty())
            continue;
        Kind kk = (Kind)ok.second;
        bool ready = key_exists(ap.orig);
        if (!ready && ok.first != 0 && !is_host()) {
            auto h = g_applied.find({0, ok.second});
            if (h != g_applied.end() && h->second.orig == ap.orig && h->second.key.instance)
                ready = true;
        }
        if (!ready && effects_manager_ready() && find_paths()) {
            Bundle b;
            if (unpack(ap.pending_data, b) && !b.recs.empty())
                ready = true;
        }
        if (ready)
            todo.emplace_back(ok.first, kk, ap.id, ap.pending_data);
    }
    for (auto& [owner, kk, id, data] : todo) {
        bool already_q = false;
        for (const auto& op : g_apply_ops) {
            if (op.type == PendingApplyOp::Type::Player && op.owner == owner && op.kind == kk && op.id == id) {
                already_q = true;
                break;
            }
        }
        if (!already_q)
            queue_apply_player(owner, kk, id, std::move(data));
    }
}

void tick(double now)
{
    close_tick(now); // BUG-0996 (also after the session: its end drops the world packages)
    library_tick(now); // BUG-0873: persistent shared creations library (disk load, tab sync, and retries also run offline)
    if (!C.sess || !C.sess->connected())
        return;
    drain_world_species_q(); // BUG-1704: pace world_species_out against reliable send window
    drain_bundle_out_q();    // BUG-1745: pace join/relay/design/species bundles against reliable send window
    bool adopting = adopt_after_editor(now);
    late_tick(now); // BUG-1289
    if (!adopting)
        own_world_tick();
    lineage_cells::tick(now); // BUG-1477
    if (now - g_last_check > 2.0) {
        g_last_check = now;
        if (!adopting)
            share_own(now);
        retry_transient_applied();
        if (C.sess->role() == net::Role::Client)
            ufo_shadow_check(); // BUG-1301 (My Creations are read again every 10 s)
    }
    alias_tick(); // BUG-0200 (first: a key the avatar is about to play loses its alias before SetSpecies)
    if (!adopting)
        apply_own_avatar();
    apply_own_ufo(now);
    player_species_tick(); // BUG-0508
    bar_tick(); // BUG-0358
    captain_tick(now); // BUG-1279, BUG-1262
}

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type != net::MSG_CREATION)
        return;
    uint8_t owner = r.u8(), kind = r.u8();
    uint32_t id = r.u32(), total = r.u32(), off = r.u32();
    uint16_t n = r.u16();
    if (r.ok() && kind == kAskSpecies) {
        if (is_host() && owner == from)
            serve_species(from, id);
        return;
    }
    if (r.ok() && kind == kAskDesign) { // BUG-0647
        if (is_host() && owner == from)
            serve_design(from, id, total);
        return;
    }
    if (r.ok() && kind == kKindPeerSpeciesAsk) {
        Key k{id, total ? total : kInfo[kCreature].type, off ? off : kInfo[kCreature].group};
        if (id && is_crt(k) && (!is_host() || ask_rate_allow(from))) {
            if (is_host()) {
                if (owner == from && !neg_lookup_cached(k) && !serve_peer_species(from, k)) {
                    note_neg_lookup(k);
                    net::Writer w;
                    w.u8(owner);
                    w.u8(kKindPeerSpeciesAsk);
                    w.u32(k.instance);
                    w.u32(k.type);
                    w.u32(k.group);
                    w.u16(0);
                    for (auto& p : C.sess->players())
                        if (p.id != 0 && p.id != from)
                            C.sess->send_reliable_to(p.id, net::MSG_CREATION, w);
                }
            } else if (from == 0 && owner != C.sess->my_id()) {
                (void)serve_peer_species(0, k);
            }
        }
        return;
    }
    if (r.ok() && kind == kDesignNotOwn) {
        if (!is_host() && from == 0 && total < kMkKinds) {
            auto& d = g_designs[{(uint8_t)total, id}];
            Key dk{id, kModelInfo[total].type, kModelInfo[total].group};
            std::wstring loc;
            bool base_premade = record_db_location(dk, loc) && is_base_game_package(loc);
            creations::note_design_not_own(d, base_premade, H->time_seconds());
            g_design_not_own++;
        }
        return;
    }
    if ((kind == kWorldSpecies || kind == kOwnSpecies || kind == kOwnDesign || kind == kKindHostProps) &&
        (is_host() || from != 0))
        return;
    // WP-K1 (creations 1.2): the host captain's list (owner 0, host -> guest) and a player's adventure captain; with
    // their switch off dropped as an unknown kind (0.7.16.1)
    const bool cap_kind = kind == kKindHostProps || kind == kKindCaptain;
    if (cap_kind && (!captain_kind_on(kind) || (kind == kKindHostProps && (owner != 0 || total > (512u << 10)))))
        return;
    const bool lib_kind = kind == kKindLibList || kind == kKindLibPng;
    if (lib_kind && (!library_kind_on(kind) || total > (1u << 20)))
        return;
    if (r.ok() && kind == kKindLineageCell && total == 0) { // BUG-1477: a player's old cell(s) withdrawn
        lineage_cells::on_withdraw(owner, from, id);
        return;
    }
    const bool peer_sp_kind = kind == kKindPeerSpecies;
    if (!r.ok() ||
        (kind >= kKinds && kind != kWorldSpecies && kind != kOwnSpecies && kind != kOwnDesign && !cap_kind &&
         !lib_kind && kind != kKindLineageCell && !peer_sp_kind) ||
        total > (8u << 20) ||
        (uint64_t)off + n > total)
        return;
    if (!is_host() && from != 0)
        return;
    if (is_host() && owner != from)
        return; // a guest only sends its own
    if (r.left() < n)
        return; // a cut piece: not a part of the creation
    auto& rx = g_rx[{owner, kind}];
    net::Chunk got = net::chunk_add(rx, id, total, off, r.cur(), n, kChunk, 8u << 20);
    if (got == net::Chunk::Drop) {
        g_rx_dropped++;
        return;
    }
    if (got == net::Chunk::Partial)
        return;
    std::vector<uint8_t> data = std::move(rx.data);
    g_rx.erase({owner, kind});
    if (kind == kWorldSpecies) {
        Bundle check_b;
        if (!unpack(data, check_b)) {
            g_rx_dropped++;
            return;
        }
        PendingApplyOp op;
        op.type = PendingApplyOp::Type::Species;
        op.data = std::move(data);
        queue_apply_op(std::move(op));
        return;
    }
    if (kind == kOwnSpecies) {
        Bundle check_b;
        if (!unpack(data, check_b)) {
            g_rx_dropped++;
            return;
        }
        PendingApplyOp op;
        op.type = PendingApplyOp::Type::OwnSpecies;
        op.data = std::move(data);
        queue_apply_op(std::move(op));
        return;
    }
    if (kind == kOwnDesign) { // BUG-0647 (owner = the model kind)
        Bundle check_b;
        if (!unpack(data, check_b)) {
            g_rx_dropped++;
            return;
        }
        PendingApplyOp op;
        op.type = PendingApplyOp::Type::OwnDesign;
        op.owner = owner;
        op.data = std::move(data);
        queue_apply_op(std::move(op));
        return;
    }
    if (cap_kind) { // BUG-1279, BUG-1262 (creations_captain.cpp)
        captain_message(kind, owner, id, data);
        return;
    }
    if (lib_kind) { // BUG-0873 (creations_library.cpp)
        library_message(kind, from, owner, data);
        return;
    }
    if (kind == kKindLineageCell) { // BUG-1477: a player's old cell (lineage_cells.cpp registers, keeps and relays it)
        lineage_cells::on_bundle(owner, from, id, std::move(data));
        return;
    }
    if (kind == kKindPeerSpecies) {
        // NET-03: validate incoming bundle structure before relaying or queueing apply work.
        Bundle check_b;
        if (!unpack(data, check_b) || check_b.recs.empty() || !is_crt(check_b.key)) {
            g_rx_dropped++;
            if (H)
                H->log(M, SK_WARN, "creations: player %u's peer species bundle failed validation: dropped (NET-03)",
                       owner);
            return;
        }
        if (is_host()) {
            for (auto& p : C.sess->players())
                if (p.id != 0 && p.id != owner)
                    queue_paced_bundle(p.id, owner, (Kind)kKindPeerSpecies, id, data);
        }
        if (owner != C.sess->my_id()) {
            PendingApplyOp op;
            op.type = PendingApplyOp::Type::PeerSpecies;
            op.owner = owner;
            op.data = std::move(data);
            queue_apply_op(std::move(op));
        }
        return;
    }
    // NET-03: validate incoming player creation bundle via unpack() BEFORE storing in g_store or relaying to peers.
    Bundle check_b;
    if (!unpack(data, check_b) || !check_b.key.instance) {
        g_rx_dropped++;
        if (H)
            H->log(M, SK_WARN, "creations: player %u's %s bundle failed validation: not stored or relayed (NET-03)",
                   owner, kInfo[kind].name);
        return;
    }
    if (g_meta_only_fix && !check_b.recs.empty() && !bundle_has_model((Kind)kind, check_b)) {
        g_meta_refused++;
        g_last_error = "received a creation without its model";
        if (H)
            H->log(M, SK_WARN,
                   "creations: player %u's %s %08X came without its model (%u record(s)): not stored or relayed (BUG-0802)",
                   owner, kInfo[kind].name, check_b.key.instance, (unsigned)check_b.recs.size());
        return;
    }
    if (is_host()) { // keep it for players joining later and pass it on (paced, BUG-1745)
        g_store[{owner, kind}] = data;
        for (auto& p : C.sess->players())
            if (p.id != 0 && p.id != owner)
                queue_paced_bundle(p.id, owner, (Kind)kind, id, data);
    }
    queue_apply_player(owner, (Kind)kind, id, std::move(data));
}

// lifecycle-exempt: sends creation bundles to newcomer; must run before species::on_player_join (BUG-1270) in session_glue.cpp cb.player_join
void on_player_join(uint8_t id)
{
    if (!is_host())
        return;
    g_own_sent.erase(id); // a new guest under this id: it has none of our creations yet
    g_world_species_q.erase(id); // BUG-1704
    if (g_leave_fix && id != 0)
        prune_paced_bundle_queue_for_player(g_bundle_out_q, id); // BUG-1745 / BUG-2165
    else
        g_bundle_out_q.erase(id); // BUG-1745
    g_world_species_sent.erase(id);
    g_ask_rate.erase(id);
    g_design_sent.erase(id);
    lineage_cells::on_player_join(id); // BUG-1477
    for (auto& [ok, data] : g_store)
        if (ok.first != id) {
            queue_paced_bundle(id, ok.first, (Kind)ok.second, fnv(data.data(), data.size()), data);
            notify_sdk_creation_transfer(0u, static_cast<uint32_t>(id), peek_bundle_key(data));
        }
    captain_join(id); // BUG-1279, BUG-1262
    library_join(id); // BUG-0873
}

bool g_leave_fix = true;
COOP_FIX("core.creations_leave", "BUG-0076", g_leave_fix, "creations: a player's creations go with the player, a new one does not inherit them");

void on_player_leave(uint8_t id)
{
    if (id != 0)
        lineage_cells::on_player_leave(id); // BUG-1477: its old cells go from the host's pool
    if (!g_leave_fix || id == 0)
        return; // (the host's leave ends the session: on_session_end)
    auto owned = [id](auto& m) {
        for (auto it = m.begin(); it != m.end();)
            it = it->first.first == id ? m.erase(it) : std::next(it);
    };
    owned(g_store);
    // Only drop g_rx streams owned by the departing guest. Host-only kinds (kOwnDesign where owner is
    // model_kind, plus kWorldSpecies / kOwnSpecies / kKindHostProps) are never owned by a guest id.
    for (auto it = g_rx.begin(); it != g_rx.end();) {
        const uint8_t rkind = it->first.second;
        const bool host_only_kind =
            rkind == kOwnDesign || rkind == kWorldSpecies || rkind == kOwnSpecies || rkind == kKindHostProps;
        it = (!host_only_kind && it->first.first == id) ? g_rx.erase(it) : std::next(it);
    }
    for (auto it = g_apply_ops.begin(); it != g_apply_ops.end();) {
        it = (it->type == PendingApplyOp::Type::Player && it->owner == id) ? g_apply_ops.erase(it) : std::next(it);
    }
    // its packages stay registered (cheap, as on_session_end): its puppet is gone with it, and a
    // package of the same content is found again by path if that player comes back
    owned(g_applied);
    g_own_sent.erase(id);
    g_world_species_q.erase(id); // BUG-1704
    prune_paced_bundle_queue_for_player(g_bundle_out_q, id); // BUG-1745 / BUG-2165
    g_world_species_sent.erase(id);
    g_ask_rate.erase(id);
    g_design_sent.erase(id);
    captain_leave(id); // BUG-1279, BUG-1262 (a partner's captain goes with it)
    library_leave(id); // BUG-0873
}
LIFECYCLE_HOOK("creations.leave", lifecycle::kPlayerLeave, -40, [](const lifecycle::Ctx& c) { on_player_leave(c.player); }, false);

void on_session_end()
{
    ++g_apply_gen;
    g_apply_ops.clear();
    g_own_line = {};
    g_avatar_swap.active = false;
    g_cell_swap.active = false;
    captain_end(); // BUG-1279, BUG-1262
    library_end(); // BUG-0873 (keeps persisted library entries; clears transient sync state)
    lineage_cells::on_session_end(); // BUG-1477
    g_active_cache_key.clear();
    g_session_cache_recs.clear();
    g_own_told.clear(); // BUG-0345: the notice again in the next session
    // the host's creations registered under their original keys (priority 2000, above the guest's
    // own My Creations): after the session a guest's own creation of the same id (ids are per
    // profile and sequential) resolved to the host's records in its own games (BUG-0055). They go;
    // the remapped packages (0x7C... / 0x7D...) and the species packages of keys the guest did not
    // have stay (nothing of the guest's own answers for those keys)
    if (g_world_drop) {
        for (auto& [k, wp] : g_world_pkgs)
            if (wp.db) {
                drop_package(wp.db);
                g_world_dropped++;
            }
        g_world_pkgs.clear();
    }
    // Audit #303 #1: restore ephemeral Cell s+0x10 before session packages drop.
    if (game::mode_id() == modes::kCell) {
        if (uint8_t* s = cell_S()) {
            Key cur = cell_key();
            if (cur.instance && is_ephemeral_instance(cur.instance)) {
                Key dst = ephemeral_orig(cur);
                if (!dst.instance || is_ephemeral_instance(dst.instance))
                    dst = g_cell_orig;
                if (!dst.instance || is_ephemeral_instance(dst.instance))
                    dst = player_orig(0, kCell);
                if (dst.instance && !is_ephemeral_instance(dst.instance)) {
                    auto* d = (uint32_t*)(s + 0x10);
                    d[0] = dst.instance;
                    d[1] = dst.type ? dst.type : cur.type;
                    d[2] = dst.group ? dst.group : cur.group;
                }
            }
        }
    }
    for (auto& [inst, db] : g_species_db)
        if (db)
            drop_package(db);
    g_species_db.clear();
    for (auto& [sh, db] : g_line_pkgs)
        if (db)
            drop_package(db);
    g_line_pkgs.clear();
    for (void* db : g_model_pkgs)
        if (db)
            drop_package(db);
    g_model_pkgs.clear();
    g_part_desc_cache.clear();
    g_rx_descs.clear(); // BUG-1746: do not leak peer part descriptions across sessions
    g_rx_descs_bytes = 0;
    g_model_use.clear();
    g_model_logged.clear();
    g_line_orig_to_shared.clear();
    g_asked.clear();
    g_peer_species_shared.clear();
    g_peer_species_asked.clear();
    g_world_missing.clear();
    g_own_sent.clear();
    g_world_species_q.clear(); // BUG-1704
    g_bundle_out_q.clear();    // BUG-1745
    g_world_species_sent.clear();
    g_neg_lookup.clear();
    g_ask_rate.clear();
    alias_restore(); // BUG-0200 (before the remap goes)
    g_remap.clear(); // (their packages stay registered: the same world may come back)
    g_designs.clear(); // BUG-0647 (the next host's designs are other creations under the same ids)
    g_design_sent.clear();
    g_unmap.clear();
    g_store.clear();
    g_rx.clear();
    for (int k = 0; k < kKinds; k++) { // BUG-0508: the session's host and its species
        g_follow[k] = g_seen_own[k] = Key{};
        g_replace_inst[k] = 0;
        g_replace_pending[k] = false;
        g_session_host_epoch[k] = kNoEpoch;
    }
    g_ps_from = g_ps_to = Key{};
    for (auto& s : g_sent_id)
        s = 0;
    // registered packages stay (cheap); keys of other players are forgotten
    for (auto it = g_applied.begin(); it != g_applied.end();)
        it = g_applied.erase(it);
    g_swapped_avatar = nullptr;
    g_pre_key = {}; // BUG-1237
    g_pre_replace_gen = 0;
    g_pre_bake = -2;
    g_ufo_apply_force = false;
    g_cell_set = {};
    g_cell_orig = {};
    g_cell_save_prev = {};
    g_cell_saving = false;
    g_cell_rebuilding = false;
    g_was_in_editor = false;
    g_adopt_until = 0;
    if (g_ufo_applied.instance && g_ufo_orig.instance && !(g_ufo_applied == g_ufo_orig)) {
        bool remapped = (g_ufo_applied.instance & 0xFF000000u) == 0x7C000000u;
        // BUG-1746: use flag captured at apply time because g_sess.leave() already reset role to None
        if (remapped || g_ufo_guest_together) {
            if (uint8_t* emp = player_empire(); emp && ufo_key() == g_ufo_applied) {
                uint32_t rk[3] = {g_ufo_orig.instance, g_ufo_orig.type, g_ufo_orig.group};
                memcpy(emp + 0xB8, rk, 12);
            }
        }
    }
    g_ufo_orig = {};
    g_ufo_applied = {};
    g_ufo_apply_want = {};
    g_ufo_epoch = 0;
    g_ufo_since = 0;
    g_ufo_orig_read = false;
    g_ufo_saving = false;
    g_ufo_was_in_space = false;
    g_ufo_in_editor = false;
    g_ufo_adopt_after_editor = false;
    g_ufo_restore_orig = false;
    g_ufo_guest_together = false;
}
// BUG-1289: a choice made outside a world waits for the world of this session only
static void late_reset()
{
    for (bool& u : g_choice_unbound)
        u = false;
    for (bool& t : g_tier_check_pending)
        t = false;
    g_late_told_world = g_late_seen_world = 0;
    g_late_cycled = -1000;
}
static size_t late_held() { return (size_t)g_choice_unbound[0] + g_choice_unbound[1] + g_choice_unbound[2]; }
SESSION_STATE("creations.late_species", &g_late_fix, late_reset, late_held);

LIFECYCLE_HOOK("creations.session", lifecycle::kSessionEnd, -46, [](const lifecycle::Ctx&) { on_session_end(); }, true); // C2 (BUG-1141): end_session

Key player_key(uint8_t player, Kind k)
{
    auto it = g_applied.find({player, (uint8_t)k});
    return it == g_applied.end() ? Key{} : it->second.key;
}

Key player_orig(uint8_t player, Kind k)
{
    auto it = g_applied.find({player, (uint8_t)k});
    return it == g_applied.end() ? Key{} : it->second.orig;
}

void* player_species(uint8_t player)
{
    Key k = player_key(player, kCreature);
    return k.instance ? game::species_by_key({k.instance, k.type, k.group}) : nullptr;
}

std::vector<Option> options(Kind k)
{
    refresh_options(H->time_seconds());
    if (g_opts[k].empty()) // BUG-1476: a guest without an own cell: the three premades
        return diet_premades(k);
    return g_opts[k];
}

void choose(Kind k, const Key& key)
{
    // BUG-1289: the profile's paths first: their first read loads choices.ini into g_choice, which overwrote a choice
    // made before anything else read them (a fresh game's galaxy menu: the old choice won after the join)
    find_paths();
    if (g_replace_inst[k] != key.instance) {
        g_replace_inst[k] = 0;
        g_replace_pending[k] = false;
    }
    g_chosen[k] = true;
    g_choice[k] = key;
    g_explicit_none[k] = (key.instance == 0);
    g_choice_epoch[k] = choice_epoch_now(k);
    g_session_host_epoch[k] = kNoEpoch;
    if (k == kUfo) {
        g_ufo_adopt_after_editor = false;
        g_opts_read = -100; // re-read EditorSaves immediately in case the chosen ship was just saved
    }
    // BUG-1289 / BUG-1849: outside a real planet world (menu, load, or transient "SaveGame" / "snapshot.spo"),
    // record no world yet; hold the choice for the next planet stage world in late_tick.
    const bool in_planet = game::mode_id() != modes::kMenu && world_name::is_planet(modes::current_world_name());
    g_choice_unbound[k] = g_late_fix && k != kUfo && key.instance && !in_planet;
    g_tier_check_pending[k] = ((k == kCreature || k == kCell) && key.instance != 0);
    if (g_choice_world_fix && k != kUfo && C.sess && C.sess->role() == net::Role::Client &&
        !g_choice_unbound[k] && in_planet)
        world_record_set(k, modes::current_world(), key.instance); // BUG-0638 / BUG-1848: update or clear this world's record
    if (find_paths()) {
        std::wstring v = key.instance ? std::wstring(L"0x") + std::to_wstring(0) : L"0";
        wchar_t hx[16];
        swprintf(hx, 16, L"%08X", key.instance);
        WritePrivateProfileStringW(L"creations", std::wstring(kInfo[k].name, kInfo[k].name + strlen(kInfo[k].name)).c_str(),
                                   hx, (g_dir + L"\\choices.ini").c_str());
    }
    g_last_check = 0; // share now
}

void reset_session_choice(Kind k)
{
    if (k >= kKinds)
        return;
    find_paths();
    g_replace_inst[k] = 0;
    g_replace_pending[k] = false;
    g_chosen[k] = true;
    g_choice[k] = Key{};
    g_choice_unbound[k] = false;
    g_tier_check_pending[k] = false;
    g_choice_epoch[k] = choice_epoch_now(k);
    g_session_host_epoch[k] = choice_epoch_now(k);
    g_last_check = 0; // share host/world species for this session only; never overwrite choices.ini
}

bool restore_world_creature(uint32_t inst)
{
    if (!inst || !C.sess || C.sess->role() != net::Role::Client || one_creature())
        return false;
    if (!world_name::is_planet(modes::current_world_name()))
        return false;
    uint32_t w = modes::current_world();
    if (!w)
        return false;
    Option cur = mine(kCreature);
    const bool session_reset = g_session_host_epoch[kCreature] != kNoEpoch &&
                               g_session_host_epoch[kCreature] == choice_epoch_now(kCreature);
    if (!should_restore_world_creature(inst, world_record(kCreature, w), cur.from_host, cur.key.instance,
                                       g_explicit_none[kCreature], g_chosen[kCreature], g_choice[kCreature].instance,
                                       session_reset))
        return false;
    double now = H ? H->time_seconds() : 0.0;
    refresh_options(now);
    Key target{inst, kInfo[kCreature].type, kInfo[kCreature].group};
    if (!own_option(kCreature, target)) {
        g_opts_read = -100;
        refresh_options(now);
        if (!own_option(kCreature, target))
            return false;
    }
    world_record_set(kCreature, w, inst);
    g_session_host_epoch[kCreature] = kNoEpoch;
    g_chosen[kCreature] = true;
    g_choice[kCreature] = target;
    g_choice_unbound[kCreature] = false;
    g_tier_check_pending[kCreature] = false;
    g_choice_epoch[kCreature] = choice_epoch_now(kCreature);
    g_last_check = 0;
    if (H && M)
        H->log(M, SK_INFO, "creations: restored host-stored creature %08X for world %08X (BUG-1848)", inst, w);
    return true;
}

// GD-06 (BUG-1817): prevent live F9 Sporepedia hot-swapping in active Cell/Creature gameplay to creations
// whose part DNA cost or ability tier bypasses earned progress / starter tier.
static bool g_live_swap_guard_fix = true;
COOP_FIX("creations.live_swap_guard", "BUG-1817", g_live_swap_guard_fix,
         "cell, creature: block live F9 hot-swapping to creations that bypass earned DNA or starter part tier");

struct PartSummary {
    int total_cost = 0;
    int max_abil = 0;
    bool has_outfit = false;
    bool ok = false;
};
static std::map<std::pair<int, uint32_t>, PartSummary> g_part_summary_cache;

static PartSummary creation_part_summary(Kind k, const Key& key)
{
    PartSummary out;
    if (!key.instance || (k != kCell && k != kCreature))
        return out;
    auto ck = std::make_pair((int)k, key.instance);
    if (auto it = g_part_summary_cache.find(ck); it != g_part_summary_cache.end())
        return it->second;
    std::vector<uint8_t> bem;
    if (!g_es_ok)
        g_es_ok = load_editor_saves(g_es);
    if (g_es_ok) {
        if (const dbpf::Entry* be = g_es.find({key.instance, kBem, kInfo[k].group}))
            g_es.read(*be, bem);
    }
    // BUG-1849: also read .bem from any mounted game/Sporepedia package when creation lives outside EditorSaves.package.
    if (bem.empty()) {
        std::vector<dbpf::Record> recs;
        if (records_from_game({key.instance, kBem, kInfo[k].group}, recs)) {
            for (auto& r : recs) {
                if (r.key.type == kBem && !r.data.empty()) {
                    bem = std::move(r.data);
                    break;
                }
            }
        }
    }
    if (!bem.empty()) {
        model_paint::BemModel bm;
        if (model_paint::decode_bem(bem, bm)) {
            uint32_t grp = k == kCell ? kCellPartGroup : kPartGroup;
            auto parts = model_paint::bem_parts_dedup_symmetry(bm, grp);
            if (k == kCreature && !model_paint::bem_parts(bm, kOutfitPartGroup).empty())
                out.has_outfit = true;
            for (const auto& bp : parts) {
                auto pk = std::make_pair(grp, bp.id);
                auto dit = g_part_desc_cache.find(pk);
                if (dit == g_part_desc_cache.end()) {
                    std::vector<uint8_t> d;
                    if (!part_prop_bytes(bp.id, grp, d) || d.size() > 16384)
                        d.clear();
                    while (g_part_desc_cache.size() >= kPartDescCacheMax)
                        g_part_desc_cache.erase(g_part_desc_cache.begin());
                    dit = g_part_desc_cache.emplace(pk, std::move(d)).first;
                }
                if (dit->second.empty())
                    continue;
                partprops::Part p;
                if (!partprops::parse(dit->second.data(), dit->second.size(), bp.id, p))
                    continue;
                out.ok = true;
                if (p.cost > 0 && p.cost != partprops::kNone)
                    out.total_cost += p.cost;
                for (const auto& [aid, lv] : p.abil) {
                    (void)aid;
                    if (lv > out.max_abil)
                        out.max_abil = lv;
                }
            }
        }
    }
    while (g_part_summary_cache.size() >= 512)
        g_part_summary_cache.erase(g_part_summary_cache.begin());
    g_part_summary_cache[ck] = out;
    return out;
}

// BUG-1849: fallback Creature starter-tier check directly on live cSpeciesProfile when .bem part summary is unavailable.
static bool species_profile_exceeds_tier(void* sp, int brain)
{
    if (!sp || brain > 0)
        return false;
    if (skg::readable((uint8_t*)sp + 0x56C, 4)) {
        float bhp = skg::field<float>(sp, 0x56C);
        if (std::isfinite(bhp) && bhp > species::kMaxStarterBonusHp && bhp <= 500.0f)
            return true;
    }
    if (skg::readable((uint8_t*)sp + 0x6D4, 8)) {
        void** a0 = skg::field<void**>(sp, 0x6D4);
        void** a1 = skg::field<void**>(sp, 0x6D8);
        int na = (a0 && a1 > a0 && (a1 - a0) <= 64) ? (int)(a1 - a0) : 0;
        if (na > 0 && skg::readable(a0, (size_t)na * sizeof(void*))) {
            for (int i = 0; i < na; i++) {
                uint8_t* ab = (uint8_t*)a0[i];
                if (!ab || !skg::readable(ab, 0x40))
                    continue;
                uint32_t ab_type = *(uint32_t*)(ab + 8);
                // Combat (Bite 0x1E, Charge 0x1F, Spit 0x20, Strike 0x21) and Social (Dance 0x22, Pose 0x23, Charm 0x24, Sing 0x25).
                // +0x3C holds prop 0x01B8346A damage/effect magnitude, mapped to discrete level 1..5 via PatchData binary truth (BUG-1866).
                if ((ab_type >= 0x1Eu && ab_type <= 0x21u) || (ab_type >= 0x22u && ab_type <= 0x25u)) {
                    int lvl = species::species_ability_level_from_mag(ab_type, *(float*)(ab + 0x3C));
                    if (lvl > (int)species::kMaxStarterCombatLevel)
                        return true;
                }
            }
        }
    }
    return false;
}

// NET-01: exempt a creation already recorded for this world in worlds.ini or the host's species_line.
static bool recorded_for_world(Kind k, const Key& key, uint32_t w = 0)
{
    if (!key.instance || (k != kCell && k != kCreature))
        return false;
    if (!w)
        w = modes::current_world();
    if (w && world_record(k, w) == key.instance)
        return true;
    if (k == kCreature && g_own_line.is_exempt_creature(key.instance))
        return true;
    return false;
}

static bool creation_exceeds_live_tier(Kind k, const Key& key, void* live_prof)
{
    if (!g_live_swap_guard_fix || !key.instance)
        return false; // Key{} (world's own) is always allowed
    if (recorded_for_world(k, key))
        return false; // NET-01: never block a species already recorded for this world on rejoin
    uint32_t m = game::mode_id();
    if (k == kCell && m == modes::kCell) {
        PartSummary ps = creation_part_summary(k, key);
        if (!ps.ok)
            return false;
        int spent = 0;
        cellsync::spent_dna(spent);
        int total_cell_dna = std::max(0, cellsync::editor_budget()) + std::max(0, spent);
        int budget_cap = std::max(100, total_cell_dna + 50);
        int food = 0;
        bool starter = !cellsync::food_total(food) || food <= 0;
        return ps.total_cost > budget_cap || (starter && ps.max_abil > 2);
    }
    if (k == kCreature && m == modes::kCreature) {
        int brain = game::brain_level();
        PartSummary ps = creation_part_summary(k, key);
        if (!ps.ok) {
            void* prof = live_prof ? live_prof : game::species_by_key({key.instance, key.type, key.group});
            return species_profile_exceeds_tier(prof, brain);
        }
        int own_cost = 0;
        Key cur_av = avatar_species_key();
        if (cur_av.instance) {
            PartSummary own_ps = creation_part_summary(kCreature, cur_av);
            if (own_ps.ok)
                own_cost = own_ps.total_cost;
        }
        float cur_dna = std::isfinite(game::dna()) ? std::max(0.f, game::dna()) : 0.f;
        float cur_bar = std::isfinite(game::evolution_bar()) ? std::max(0.f, game::evolution_bar()) : 0.f;
        if (model_paint::creature_live_tier_exceeded(brain, cur_dna, cur_bar, own_cost, ps.total_cost, ps.max_abil,
                                                     ps.has_outfit, false))
            return true;
        if (brain <= 0 && live_prof && species_profile_exceeds_tier(live_prof, brain))
            return true;
        return false;
    }
    return false;
}

// BUG-2021: pre-check in Lobby (kMenu) whether a selected own Cell/Creature exceeds starter-tier limits
// so Guest sees an immediate warning instead of discovering the block after world load.
static bool creation_exceeds_starter_tier(Kind k, const Key& key, PartSummary* out_ps = nullptr)
{
    if (!g_live_swap_guard_fix || !key.instance || (k != kCell && k != kCreature))
        return false;
    PartSummary ps = creation_part_summary(k, key);
    if (out_ps)
        *out_ps = ps;
    if (!ps.ok)
        return false;
    if (k == kCell)
        return ps.total_cost > 100 || ps.max_abil > 2;
    return ps.has_outfit || ps.total_cost > 150 || ps.max_abil > 2;
}

bool choice_starter_blocked(Kind k, int* out_cost, int* out_max_abil, bool* out_outfit)
{
    if (out_cost)
        *out_cost = 0;
    if (out_max_abil)
        *out_max_abil = 0;
    if (out_outfit)
        *out_outfit = false;
    if (!g_live_swap_guard_fix || (k != kCell && k != kCreature))
        return false;
    Option cur = mine(k);
    if (cur.from_host || !cur.key.instance)
        return false;
    // NET-01: suppress misleading starter-tier warnings when the host world already has recorded
    // progress in worlds.ini or species_line (e.g. rejoining a progressed Creature world).
    const uint32_t hw = (C.sess && C.sess->connected()) ? coop_core::host_save_known() : 0u;
    const bool matches_rec = recorded_for_world(k, cur.key, hw);
    const bool world_prog = hw != 0 && world_record(k, hw) != 0;
    const bool line_prog = k == kCreature && g_own_line.has_line_progress();
    if (!model_paint::lobby_starter_warn_allowed(matches_rec, world_prog, line_prog))
        return false;
    PartSummary ps;
    bool blocked = creation_exceeds_starter_tier(k, cur.key, &ps);
    if (ps.ok) {
        if (out_cost)
            *out_cost = ps.total_cost;
        if (out_max_abil)
            *out_max_abil = ps.max_abil;
        if (out_outfit)
            *out_outfit = ps.has_outfit;
    }
    return blocked;
}

void cycle(Kind k, int dir)
{
    if (k != kUfo && one_creature() && C.sess && C.sess->role() == net::Role::Client) {
        if (C.feed) // F5 (BUG-0769): the guest's creation arrows are hidden; a click that comes anyway changes nothing
            C.feed(i18n::tr("everybody plays the host's creature (session setting)"));
        return;
    }
    g_late_cycled = H->time_seconds(); // BUG-1289: the row stays a while after a click
    auto opts = options(k);
    const uint32_t m = game::mode_id();
    const bool check_tier = g_live_swap_guard_fix && C.sess && C.sess->connected() &&
                            ((k == kCell && m == modes::kCell) || (k == kCreature && m == modes::kCreature));
    // BUG-0278: "the world's own" (the host's creature) is one of the choices: a guest can go back
    // to it from a creature of its own
    if (C.sess && C.sess->role() == net::Role::Client && k != kUfo && !opts.empty()) {
        std::vector<Key> ring{Key{}};
        for (auto& o : opts)
            ring.push_back(o.key);
        int i = 0;
        Option cur = mine(k);
        bool world = cur.from_host || (g_chosen[k] && !g_choice[k].instance);
        for (int j = 1; j < (int)ring.size(); j++)
            if (!world && ring[j] == cur.key)
                i = j;
        int n = (int)ring.size();
        for (int step = 0; step < n; step++) {
            i = ((i + dir) % n + n) % n;
            if (!check_tier || !creation_exceeds_live_tier(k, ring[i])) {
                choose(k, ring[i]);
                return;
            }
        }
        if (C.feed)
            C.feed(i18n::tr("Creation locked: parts exceed your current stage tier (evolve at your nest)"));
        return;
    }
    if (opts.empty())
        return;
    Option cur = mine(k);
    int i = 0;
    for (int j = 0; j < (int)opts.size(); j++)
        if (opts[j].key == cur.key)
            i = j;
    int n = (int)opts.size();
    for (int step = 0; step < n; step++) {
        i = ((i + dir) % n + n) % n;
        if (!check_tier || !creation_exceeds_live_tier(k, opts[i].key)) {
            choose(k, opts[i].key);
            return;
        }
    }
    if (C.feed)
        C.feed(i18n::tr("Creation locked: parts exceed your current stage tier (evolve at your nest)"));
}

bool option_locked(Kind k, const Key& key)
{
    if (!key.instance || !g_live_swap_guard_fix || !C.sess || !C.sess->connected())
        return false;
    const uint32_t m = game::mode_id();
    const bool check_tier = (k == kCell && m == modes::kCell) || (k == kCreature && m == modes::kCreature);
    return check_tier && creation_exceeds_live_tier(k, key);
}

bool select_option(Kind k, const Key& key, std::string* err)
{
    if (k != kUfo && one_creature() && C.sess && C.sess->role() == net::Role::Client) {
        std::string why = i18n::tr("everybody plays the host's creature (session setting)");
        if (err)
            *err = why;
        else if (C.feed)
            C.feed(why);
        return false;
    }
    if (key.instance && option_locked(k, key)) {
        std::string why = i18n::tr("Creation locked: parts exceed your current stage tier (evolve at your nest)");
        if (err)
            *err = why;
        else if (C.feed)
            C.feed(why);
        return false;
    }
    g_late_cycled = H->time_seconds();
    choose(k, key);
    return true;
}

std::vector<Option> library_models(uint32_t group, uint32_t type, bool only_outfitted)
{
    refresh_options(H->time_seconds());
    std::vector<Option> out;
    if (!g_es_ok)
        return out;
    for (const auto& e : g_es.entries()) {
        if (e.key.type != kBem || e.key.group != group)
            continue;
        Option o;
        o.key = {e.key.instance, type, group};
        if (only_outfitted && group == kInfo[kCreature].group) {
            PartSummary ps = creation_part_summary(kCreature, o.key);
            if (!ps.ok || !ps.has_outfit)
                continue;
        }
        std::vector<uint8_t> m;
        std::string author;
        if (const dbpf::Entry* me = g_es.find({e.key.instance, kMeta, group}))
            if (g_es.read(*me, m))
                dbpf::metadata_names(m, author, o.name);
        if (o.name.empty())
            o.name = hex(o.key.instance);
        out.push_back(std::move(o));
    }
    std::sort(out.begin(), out.end(),
              [](const Option& a, const Option& b) { return a.key.instance > b.key.instance; });
    return out;
}

std::string status()
{
    std::string s;
    char b[400];
    snprintf(b, sizeof b,
             "creations: in=%u out=%u registered=%u avatar_swaps=%u waits_on_disk=%u unusable=%u world_swaps=%u "
             "species asked=%u got=%u sent=%u missing=%u old_sent=%u own_out=%u own_in=%u rx_dropped=%u adopt_skipped=%u parts_refused=%u world_missing=%u paints_fb=%u unknown_logged=%u cc=%d%s%s\n",
             g_bundles_in, g_bundles_out, g_registered, g_swaps, g_waits_on_disk, g_unusable, g_world_swaps,
             g_species_asked, g_species_got, g_species_sent, g_species_missing, g_old_served, g_own_out, g_own_in, g_rx_dropped, g_adopt_skipped, g_parts_refused, (unsigned)g_world_missing.size(), g_paints_fallback, g_unknown_logged, g_have_cc, g_last_error.empty() ? "" : " error=", g_last_error.c_str());
    s += b;
    snprintf(b, sizeof b, "  swap waits for a cinematic: %u ticks (BUG-1173)\n", g_swap_cine_waits);
    s += b;
    snprintf(b, sizeof b, "  own ship key: fix=%d unshadowed=%u (BUG-1301)\n", (int)g_ufo_own_fix, g_ufo_unshadowed);
    s += b;
    s += captain_status(); // BUG-1279, BUG-1262
    s += "\n" + library_status(); // BUG-0873
    snprintf(b, sizeof b, "  own prebake: fix=%d asks=%u waits=%u swap_bake=%d baked=%u unbaked=%u (BUG-1237)\n",
             (int)g_prebake_fix, g_pre_asks, g_pre_waits, g_swap_bake, g_swap_baked, g_swap_unbaked);
    s += b;
    snprintf(b, sizeof b, "  packages: open=%zu closing=%zu closed=%u kept=%u renamed=%u close_fix=%d eph_stripped=%u slot_cache=%zu(key=%s,w=%u,m=%u)\n",
             g_pkgs.size(), g_closing.size(), g_pkgs_closed, g_pkgs_close_kept, g_pkg_renames, (int)g_pkg_close_fix,
             g_save_eph_stripped, g_slot_cache_dbs.size(), g_mounted_cache_key.empty() ? "-" : g_mounted_cache_key.c_str(),
             g_slot_cache_written, g_slot_cache_mounted); // BUG-0996
    s += b;
    snprintf(b, sizeof b, "  meta_only: fix=%d filled=%u waits=%u refused=%u peer_species tx=%u rx=%u asks=%u\n",
             (int)g_meta_only_fix, g_meta_filled, g_meta_waits, g_meta_refused,
             g_peer_species_tx, g_peer_species_rx, g_peer_species_asks); // BUG-0802
    s += b;
    snprintf(b, sizeof b, "  creature mode: %s (host's creation answers=%u)\n", one_creature() ? "host" : "own", g_one_mine);
    s += b;
    snprintf(b, sizeof b, "  late: fix=%d row=%d pick=%d plays_own=%d unbound=%d/%d bound=%u told=%u (BUG-1289)\n",
             (int)g_late_fix, (int)late_row(H->time_seconds()), (int)late_pick(), (int)plays_own(kCreature),
             (int)g_choice_unbound[kCreature], (int)g_choice_unbound[kCell], g_late_bound, g_late_told);
    s += b;
    if (uint8_t* g = modes::cell_game(); g && game::mode_id() == modes::kCell) {
        uint8_t* av = modes::cell_at(*(uint32_t*)(g + 0x411C));
        Key ck = cell_key();
        snprintf(b, sizeof b, "  cell: player model %08X, avatar model %08X\n", ck.instance,
                 av ? *(uint32_t*)(av + 0xFC) : 0u);
        s += b;
    }
    for (int k = 0; k < kKinds; k++) {
        Option o = mine((Kind)k);
        snprintf(b, sizeof b, "  mine %s: %08X '%s' (%u own)\n", kInfo[k].name, o.key.instance, o.name.c_str(),
                 (unsigned)g_opts[k].size());
        s += b;
    }
    if (uint32_t* ps = player_species_slot()) { // BUG-0508
        snprintf(b, sizeof b, "  world player species %08X (set in place %u, retries %u, lost %u)\n", ps[0], g_ps_set, g_ps_retries,
                 g_ps_lost);
        s += b;
    }
    for (int k = 0; k < kKinds; k++)
        if (g_follow[k].instance) { // BUG-0508
            snprintf(b, sizeof b, "  follow %s: %08X%s (follows %u)\n", kInfo[k].name, g_follow[k].instance,
                     g_follow_epoch[k] == choice_epoch_now(k) ? "" : " (another world)", g_follows);
            s += b;
        }
    for (auto& [hk, ours] : g_remap) {
        snprintf(b, sizeof b, "  host species %08X = %08X here\n", hk, ours);
        s += b;
    }
    for (auto& [ok, ap] : g_applied) {
        snprintf(b, sizeof b, "  player %u %s: %08X/%08X/%08X '%s'\n", ok.first, kInfo[ok.second].name, ap.key.instance,
                 ap.key.type, ap.key.group, ap.name.c_str());
        s += b;
    }
    return s;
}


// support trace (trace.h): the own creation, where the choice came from, what the game has now
std::string trace_line(Kind k)
{
    bool guest = C.sess && C.sess->role() == net::Role::Client;
    Option o = mine(k);
    bool other_world = guest && g_choice_world_fix && g_chosen[k] && k != kUfo && g_choice[k].instance && !choice_here(k);
    const char* origin = other_world ? "the world's default (the choices.ini creation is of another world, BUG-0638)"
                         : g_chosen[k] && (k != kUfo || g_choice[k].instance) ? (g_choice[k].instance ? "choices.ini" : "choices.ini: the world's own")
                         : k == kUfo                ? "own empire"
                         : guest && !g_opts[k].empty() && g_guest_world_fix ? (world_record(k, modes::current_world()) ? "this world's record (worlds.ini)" : "the world's species (no own one played in this world)")
                         : guest && !g_opts[k].empty() ? "newest own creation"
                                                       : "the world's (host's) own";
    Key here = C.sess && C.sess->connected() ? own_key_here(k) : o.key;
    Key now = k == kCreature ? avatar_species_key() : k == kCell ? cell_key() : ufo_key();
    auto host = g_applied.find({0, (uint8_t)k});
    char b[320];
    snprintf(b, sizeof b, "%s: own=%s '%s' from %s, used here as %s, the game has %s%s, host's %s, %u own creations, swaps=%u",
             kInfo[k].name, trace::hex(o.key.instance).c_str(), o.name.c_str(), origin, trace::hex(here.instance).c_str(),
             trace::hex(now.instance).c_str(), here.instance && now.instance && !(here == now) ? " (DIFFERENT)" : "",
             trace::hex(host != g_applied.end() ? host->second.key.instance : 0u).c_str(), (unsigned)g_opts[k].size(), g_swaps);
    return b;
}

// ---- WP-0 (BUG-1270): the creations of the species line (species_line.cpp, docs/01-architecture.md#arch-species-line) ----
// An outfit or a Civ design of a player goes to every game as a bundle (the format above) and is registered there
// under one shared instance from its content (0x7B......, species_line_core.h), the owner's game too: every game then
// names it by the same key, and no game's own creation of the same id answers for it (ids are per profile).
static unsigned g_line_packed, g_line_registered, g_line_refused;

uint32_t local_preview_instance(uint32_t inst, uint32_t group)
{
    if (!inst)
        return 0;
    // 1. Host's own Civ/Space designs received under our collision-free 0x7D...... key (BUG-0647 / BUG-0670)
    if (g_host_designs_fix && C.sess && C.sess->role() == net::Role::Client && C.sess->connected()) {
        for (const auto& mi : kModelInfo) {
            if (mi.group != group)
                continue;
            auto it = g_designs.find({(uint8_t)mi.kind, inst});
            if (it != g_designs.end() && it->second.ours)
                return it->second.ours;
        }
        // 2. Host's own creature/cell species remapped under 0x7D......
        for (const auto& mi : kModelInfo) {
            if (mi.group == group && (mi.kind == kMkCreature || mi.kind == kMkCell)) {
                Key lk = local_species({inst, mi.type, group});
                if (lk.instance && lk.instance != inst)
                    return lk.instance;
            }
        }
    }
    // 3. Species-line creation registered under its shared 0x7B...... key (BUG-1270 / BUG-1622)
    auto lit = g_line_orig_to_shared.find(((uint64_t)group << 32) | inst);
    if (lit != g_line_orig_to_shared.end() && g_line_pkgs.count(lit->second))
        return lit->second;
    return inst;
}

// the hash of a bundle's creation: its own records (model, metadata, pictures, the species data), not the part
// descriptions pack() adds; the sender and every receiver compute it from the same bytes
static uint32_t line_hash(const Bundle& b)
{
    uint32_t h = 0x811C9DC5;
    for (auto& r : b.recs)
        if (r.key.instance == b.key.instance && r.key.group != kPartDescGroup)
            h = fnv(r.data.data(), r.data.size(), fnv(&r.key.group, 4, fnv(&r.key.type, 4, h)));
    return h;
}
static const ModelInfo* line_model(const Key& k)
{
    for (auto& mi : kModelInfo)
        if (mi.type == k.type && mi.group == k.group)
            return &mi;
    return nullptr;
}

bool line_pack(const Key& own, std::vector<uint8_t>& out, uint32_t& content)
{
    out.clear();
    content = 0;
    if (!own.instance || !line_model(own))
        return false;
    Bundle b;
    b.key = own;
    // the owner's own My Creations first (the game's lookup may answer the id with the host's creation: the host's
    // creations of its world are registered under their own keys at priority 2000, apply()), as WP-C2's designs did
    g_opts_read = -100;
    refresh_options(H->time_seconds());
    if (g_es_ok)
        for (auto& e : g_es.entries()) {
            bool png = g_png_fix && e.key.type == kPng && e.size <= (1u << 20) &&
                       (e.key.group == own.group || e.key.group == own.group + 1);
            bool rec = (e.key.type == kBem || e.key.type == kMeta || e.key.type == own.type) && e.key.group == own.group;
            if (e.key.instance != own.instance || (!rec && !png) || e.size > (4u << 20))
                continue;
            dbpf::Record r;
            r.key = e.key;
            if (g_es.read(e, r.data))
                b.recs.push_back(std::move(r));
        }
    auto has_model = [&] {
        for (auto& r : b.recs)
            if ((r.key.type == kBem || r.key.type == own.type) && r.key.instance == own.instance && !r.data.empty())
                return true;
        return false;
    };
    if (!has_model()) { // (not in My Creations: a creation of the game's packages)
        b.recs.clear();
        if (!records_from_game(own, b.recs))
            return false;
    }
    bool model = has_model();
    if (!model) // (never a creation without its model, BUG-0802)
        return false;
    // CORE-06: pack the captain's .prop record ({instance, 0x00B1B104, prop_group}, kPropNewer stripped)
    // directly from EditorSaves/Pollination so 0x7B shadow packages preserve captain rank/XP/stats/gear.
    if (captain::is_creature(own.type, own.group)) {
        const uint32_t pg = captain::prop_group(own.group);
        bool has_prop = false;
        for (const auto& r : b.recs) {
            if (r.key.instance == own.instance && r.key.type == captain::kPropType && r.key.group == pg) {
                has_prop = true;
                break;
            }
        }
        if (!has_prop) {
            std::vector<uint8_t> clean_prop;
            if (read_own_captain_prop(own, clean_prop))
                b.recs.push_back({{own.instance, captain::kPropType, pg}, std::move(clean_prop)});
        }
    }
    out = pack(b);
    if (out.empty())
        return false;
    content = line_hash(b);
    g_line_packed++;
    return content != 0;
}

uint32_t line_content(const std::vector<uint8_t>& bundle)
{
    Bundle b;
    return unpack(bundle, b) && !b.recs.empty() ? line_hash(b) : 0;
}

Key line_register(const std::vector<uint8_t>& bundle, uint32_t shared, const std::string& whose, bool local_own)
{
    Bundle b;
    if (!unpack(bundle, b) || b.recs.empty() || !find_paths()) {
        g_line_refused++;
        return {};
    }
    const ModelInfo* mi = line_model(b.key);
    if (!mi || (0x7B000000u | (line_hash(b) & 0x00FFFFFFu)) != shared) {
        g_line_refused++;
        H->log(M, SK_WARN, "creations: %s: a line creation %08X that is not what its key %08X says: refused",
               whose.c_str(), b.key.instance, shared);
        return {};
    }
    Key sk{shared, b.key.type, b.key.group};
    if (g_line_pkgs.count(shared) && key_exists(sk))
        return sk;
    if (unsigned miss = ensure_content(b.recs, (ModelKind)mi->kind, whose)) { // BUG-0452: not built here
        g_line_refused++;
        g_parts_refused += miss;
        return {};
    }
    std::vector<dbpf::Record> recs;
    for (auto& r : b.recs) {
        if (r.key.instance != b.key.instance || r.key.group == kPartDescGroup)
            continue;
        dbpf::Record n = r;
        n.key.instance = shared;
        if (n.key.type == captain::kPropType) {
            std::vector<uint8_t> clean;
            if (!captain::is_prop_key(n.key.type, n.key.group) || !captain::strip_prop(r.data, captain::kPropNewer, clean))
                continue;
            n.data.swap(clean);
        }
        patch_meta_instance(n, b.key.instance, shared);
        recs.push_back(std::move(n));
    }
    if (recs.empty()) {
        g_line_refused++;
        return {};
    }
    std::wstring path = g_dir + L"\\line_" + std::to_wstring(shared) + L".package";
    void* db = package_for(path, recs, kPrioPlayer);
    if (!db) {
        g_line_refused++;
        g_last_error = "cannot write a line package";
        return {};
    }
    g_line_pkgs[shared] = db;
    g_line_orig_to_shared[((uint64_t)b.key.group << 32) | b.key.instance] = shared;
    // CORE-07: only record ephemeral->orig for local shadowed own creations (e.g. own_captain), never remote peers.
    if (local_own)
        note_ephemeral_orig(shared, b.key);
    g_line_registered++;
    {
        std::string lname, lauthor;
        for (auto& r : b.recs)
            if (r.key.type == kMeta)
                dbpf::metadata_names(r.data, lauthor, lname);
        library_on_partner_records(whose, lname, b.key.group, b.recs, true);
    }
    H->log(M, SK_INFO, "creations: %s: the %s %08X is %08X here (%u records)", whose.c_str(), mi->name, b.key.instance,
           shared, (unsigned)recs.size());
    return sk;
}

std::string line_status()
{
    char b[160];
    snprintf(b, sizeof b, "line creations: packed=%u registered=%u refused=%u packages=%u\n", g_line_packed,
             g_line_registered, g_line_refused, (unsigned)g_line_pkgs.size());
    return b;
}

} // namespace creations
