// Every player keeps their own creations (creature, cell, spaceship): docs/re/creations.md.
//  - own creation: picked from the player's My Creations (EditorSaves.package); a guest defaults to
//    its newest creation, the host to the species of its world
//  - its records (bem + metadata) go to everybody (the host relays them and sends them to players
//    joining later); a receiver stores them under a collision-free instance in its own small
//    package and registers it with the game's resource manager at runtime
//  - puppets of a player are built from that player's creation; the local avatar takes the own one
//    (abilities follow the parts)
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "model_paint.h"
#include "net/dbpf.h"

#ifndef CREATIONS_PORTABLE_ONLY
#include <functional>
#include "net/session.h"
#include "sporekit.h"
#endif

namespace creations {

constexpr uint32_t kOutfitPartGroup = 0x40686000u; // Creature Outfitter / Tribal / Civ / Captain accessories

// True if instance ID belongs to a session-ephemeral SporeCoop namespace (0x7A captain copy,
// 0x7B species line / shadowed captain, 0x7C player creation copy, 0x7D host remap / design copy).
inline constexpr bool is_ephemeral_instance(uint32_t inst)
{
    uint32_t hi = inst & 0xFF000000u;
    return hi == 0x7A000000u || hi == 0x7B000000u || hi == 0x7C000000u || hi == 0x7D000000u;
}

// Pure decision helper for retiring a previously registered read-only DBPF package:
// never Close/Release mid-stage while background baker/async reads can hold raw PFRecordRead::mpParent.
inline constexpr bool dbpf_retire_fence_ready(bool in_menu, bool baker_busy, bool held, int ref_count,
                                              double menu_idle_s, double min_grace_s = 5.0)
{
    return in_menu && !baker_busy && !held && ref_count == 1 && menu_idle_s >= min_grace_s;
}

// CORE-07: Only record reverse ephemeral->orig mappings for local/Host world keys, never for remote peers'
// private EditorSaves IDs (which do not exist on this machine or collide with unrelated local creations).
inline constexpr bool is_local_or_host_owner(uint8_t owner, uint8_t my_id, bool has_sess)
{
    return owner == 0u || (has_sess && owner == my_id);
}

// CORE-07: Delegate species-line keys in .spo saves to species_line::save_key_filter (creatures) and
// civ_own_designs::save_key_filter (0x7B vehicles and buildings) instead of letting creations_save_key_filter
// resolve them to a peer's private EditorSaves ID.
inline constexpr bool should_delegate_save_key_to_line(uint32_t inst, uint32_t type, bool is_line_key)
{
    if (!is_line_key || !inst)
        return false;
    const uint32_t hi = inst & 0xFF000000u;
    if (hi == 0x7B000000u)
        return type == 0x2B978C46u || type == 0x24682294u || type == 0x2399BE55u;
    if (hi == 0x7C000000u)
        return type == 0x2B978C46u;
    return false;
}

// Stage E1: Immutable snapshot of active/historical species-line keys computed once at save start
// on the species_line/savestrip orchestration boundary and supplied to creations' save-key decision
// (breaks creations.cpp -> species_line.cpp without any callback or reverse call).
struct SaveLineKeys {
    std::vector<uint32_t> shared_instances;           // sorted unique 0x7B...... registered line instances
    std::vector<std::pair<uint32_t, uint32_t>> pairs; // sorted unique {instance, group} historical/active keys
    std::vector<std::array<uint32_t, 3>> exact;       // sorted unique {instance, type, group} active resolved keys

    bool contains(uint32_t inst, uint32_t type, uint32_t group) const
    {
        if (!inst)
            return false;
        if ((inst & 0xFF000000u) == 0x7B000000u && (inst & 0x00FFFFFFu) != 0u &&
            std::binary_search(shared_instances.begin(), shared_instances.end(), inst))
            return true;
        if (std::binary_search(pairs.begin(), pairs.end(), std::pair<uint32_t, uint32_t>{inst, group}))
            return true;
        return std::binary_search(exact.begin(), exact.end(), std::array<uint32_t, 3>{inst, type, group});
    }

    bool empty() const { return shared_instances.empty() && pairs.empty() && exact.empty(); }
    bool operator==(const SaveLineKeys&) const = default;
};

// Stage E1: Immutable snapshot of this guest's species-line progress/exemptions pushed from
// species_line.cpp so creations' tier and lobby checks never call back into species_line.cpp.
struct OwnLineSnapshot {
    bool own_ready = false;
    uint32_t own_creature = 0;           // species::own_key(Stage::Creature).instance
    uint32_t own_tribe = 0;              // species::own_key(Stage::Tribe).instance
    std::vector<uint32_t> host_took_own; // sorted unique Ref::own instances accepted by host (shared != 0)

    bool is_exempt_creature(uint32_t inst) const
    {
        if (!inst)
            return false;
        if (inst == own_creature || inst == own_tribe)
            return true;
        return std::binary_search(host_took_own.begin(), host_took_own.end(), inst);
    }

    bool has_line_progress() const { return own_ready && own_creature != 0; }
    bool operator==(const OwnLineSnapshot&) const = default;
};

// BUG-1848 / BUG-0076: Decide whether Host's stored species-line creature should be restored for the current planet.
// Allows restoring when worlds.ini has no record (even if global choices.ini from a prior run held 00000000),
// but never overrides an explicit "none / world's own" choice made in this run or a starter-tier session reset.
inline constexpr bool should_restore_world_creature(uint32_t inst, uint32_t local_world_rec, bool cur_from_host,
                                                    uint32_t cur_inst, bool explicit_none, bool chosen,
                                                    uint32_t choice_inst, bool session_reset)
{
    if (!inst)
        return false;
    if (local_world_rec != 0)
        return false;
    if (!cur_from_host && cur_inst != 0)
        return false;
    if (explicit_none && chosen && choice_inst == 0)
        return false;
    if (session_reset)
        return false;
    return true;
}

using Key = dbpf::Key;

struct Option {
    Key key;
    std::string name;
    bool from_host = false; // guest resolved to host/world species, not own My Creations
};

// The lobby cycles by key. Number same-name revisions from oldest to newest
// without changing the saved name or the key sent to peers.
inline std::string picker_name(const Option& selected, const std::vector<Option>& options)
{
    if (selected.from_host || selected.name.empty())
        return selected.name;
    int count = 0, newer = -1;
    for (const auto& option : options) { // refresh_options lists descending instance IDs
        if (option.name != selected.name)
            continue;
        if (option.key == selected.key)
            newer = count;
        ++count;
    }
    if (count < 2 || newer < 0)
        return selected.name;
    return "[" + std::to_string(count - newer) + "/" + std::to_string(count) + "] " + selected.name;
}

// BUG-2165: Portable paced creation relay queue helpers shared with host unit tests.
// MSG_CREATION kind numbers on the wire (must stay aligned with Kind / kKind* constants below).
constexpr uint8_t kWirePlayerKinds = 3; // kCreature=0, kCell=1, kUfo=2
constexpr uint8_t kWireWorldSpecies = 3;
constexpr uint8_t kWireOwnSpecies = 5;
constexpr uint8_t kWireOwnDesign = 7;    // owner byte denotes ModelKind, NOT a player ID
constexpr uint8_t kWireHostProps = 10;
constexpr uint8_t kWireCaptain = 11;     // player-owned captain
constexpr uint8_t kWireLineageCell = 12; // player-owned lineage cell
constexpr uint8_t kWirePeerSpecies = 16; // shared world NPC species (not bound to player slot)

// True only for MSG_CREATION kinds whose `owner` field denotes a player slot whose personal
// creations must be pruned across all destinations when that owner departs.
inline constexpr bool is_player_owned_relay_kind(uint8_t kind)
{
    return kind < kWirePlayerKinds || kind == kWireCaptain || kind == kWireLineageCell;
}

struct PacedBundle {
    uint8_t owner = 0;
    uint8_t kind = 0;
    uint32_t id = 0;
    std::vector<uint8_t> data;
};

// Enqueue or coalesce a paced bundle for destination `peer` while enforcing NET-03 caps.
// Returns false if rejected by caps (leaving the destination map clean).
inline bool enqueue_paced_bundle_entry(std::map<uint8_t, std::deque<PacedBundle>>& queues, uint8_t peer, uint8_t owner,
                                       uint8_t kind, uint32_t id, const std::vector<uint8_t>& data,
                                       size_t* out_peer_entries = nullptr, size_t* out_peer_bytes = nullptr,
                                       size_t* out_total_bytes = nullptr)
{
    if (peer == 0 || data.empty())
        return false;
    size_t total_bytes = 0;
    for (const auto& [p, pq] : queues) {
        (void)p;
        for (const auto& e : pq)
            total_bytes += e.data.size();
    }
    auto& q = queues[peer];
    size_t peer_bytes = 0;
    PacedBundle* existing = nullptr;
    const bool coalesce = model_paint::bundle_coalesces_by_owner_kind(kind, kWirePlayerKinds);
    for (auto& e : q) {
        peer_bytes += e.data.size();
        if (!existing && e.owner == owner && e.kind == kind && (coalesce || e.id == id))
            existing = &e;
    }
    if (out_peer_entries)
        *out_peer_entries = q.size();
    if (out_peer_bytes)
        *out_peer_bytes = peer_bytes;
    if (out_total_bytes)
        *out_total_bytes = total_bytes;
    if (!model_paint::bundle_queue_can_accept(q.size(), peer_bytes, total_bytes, existing != nullptr,
                                              existing ? existing->data.size() : 0u, data.size())) {
        if (q.empty())
            queues.erase(peer);
        return false;
    }
    if (existing) {
        existing->id = id;
        existing->data = data;
    } else {
        q.push_back({owner, kind, id, data});
    }
    return true;
}

// BUG-2165: Remove destination queue for `player_id` AND filter all other destinations'
// queued player-owned creation relays owned by `player_id`, while preserving host design
// kinds (where `owner` denotes ModelKind), world species, and unrelated owners.
inline void prune_paced_bundle_queue_for_player(std::map<uint8_t, std::deque<PacedBundle>>& queues, uint8_t player_id)
{
    queues.erase(player_id);
    if (player_id == 0)
        return;
    for (auto it = queues.begin(); it != queues.end();) {
        auto& dq = it->second;
        for (auto eit = dq.begin(); eit != dq.end();) {
            if (is_player_owned_relay_kind(eit->kind) && eit->owner == player_id)
                eit = dq.erase(eit);
            else
                ++eit;
        }
        if (dq.empty())
            it = queues.erase(it);
        else
            ++it;
    }
}

// Prune absent destinations and (when `filter_absent_owners` is true) absent player-owned sources.
template <class HerePred>
inline void prune_paced_bundle_queue_absent(std::map<uint8_t, std::deque<PacedBundle>>& queues, HerePred&& here,
                                            bool filter_absent_owners)
{
    for (auto it = queues.begin(); it != queues.end();) {
        if (!here(it->first)) {
            it = queues.erase(it);
            continue;
        }
        if (filter_absent_owners) {
            auto& dq = it->second;
            for (auto eit = dq.begin(); eit != dq.end();) {
                if (is_player_owned_relay_kind(eit->kind) && eit->owner != 0 && !here(eit->owner))
                    eit = dq.erase(eit);
                else
                    ++eit;
            }
            if (dq.empty()) {
                it = queues.erase(it);
                continue;
            }
        }
        ++it;
    }
}

// BUG-2245: Guest host_design() lookup state machine during transient kDesignNotOwn retry cooldown.
// Never hold callers pending while waiting on a kDesignNotOwn retry cooldown so Space ship mirrors and
// content-pack fallbacks spawn immediately (0 ms livelock), while still allowing background retries if
// the design is not confirmed as a local base-game premade.
struct HostDesignRetryState {
    double asked = -100.0;
    double first = -1.0;
    double not_own_until = 0.0;
    uint8_t not_own_tries = 0;
    bool not_own = false;
    uint32_t ours = 0;
};

enum class HostDesignAction : uint8_t {
    UseRemapped,   // d.ours is registered; caller gets remapped key, pending = false
    UseRawDone,    // d.not_own is permanently set or timed out; caller gets raw key, pending = false
    UseRawCooldown,// in transient kDesignNotOwn cooldown; caller gets raw key NOW (pending = false), retries after cooldown
    AskHostPending,// need to send kAskDesign now; caller waits (pending = true)
    WaitHostPending// recently asked host (<5 s); caller waits (pending = true)
};

inline HostDesignAction step_host_design_lookup(HostDesignRetryState& d, double now, double ask_interval = 5.0,
                                                double timeout_secs = 20.0)
{
    if (d.ours)
        return HostDesignAction::UseRemapped;
    if (d.not_own)
        return HostDesignAction::UseRawDone;
    if (d.not_own_until > 0.0) {
        if (now < d.not_own_until)
            return HostDesignAction::UseRawCooldown;
        d.not_own_until = 0.0;
        d.first = now;
        d.asked = -100.0;
    }
    if (d.first < 0.0)
        d.first = now;
    if (now - d.first > timeout_secs) {
        d.not_own = true;
        return HostDesignAction::UseRawDone;
    }
    if (now - d.asked >= ask_interval) {
        d.asked = now;
        return HostDesignAction::AskHostPending;
    }
    return HostDesignAction::WaitHostPending;
}

inline void note_design_not_own(HostDesignRetryState& d, bool local_base_premade, double now,
                                double retry_cooldown = 15.0)
{
    if (local_base_premade || ++d.not_own_tries >= 3) {
        d.not_own = true;
        d.not_own_until = 0.0;
    } else {
        d.not_own_until = now + retry_cooldown;
    }
}

// Host serve_design(): reserve the 25 s resend cooldown for heavy kOwnDesign bundle transfers,
// never for tiny 16-byte kDesignNotOwn replies (which previously dropped guest 15 s retries).
inline bool host_design_reply_uses_resend_cooldown(bool sending_bundle) { return sending_bundle; }

#ifndef CREATIONS_PORTABLE_ONLY
enum Kind : uint8_t { kCreature = 0, kCell = 1, kUfo = 2, kKinds = 3 };
// BUG-0469: every kind of model this game can be asked to build for the mod, not only a player's
// creation: a civ mirror vehicle or a building of a city, a host ship. (Kind stays the creations'
// own: its numbers are on the wire.)
enum ModelKind : uint8_t { kMkCreature = 0, kMkCell, kMkUfo, kMkVehicle, kMkBuilding, kMkKinds };
// MSG_CREATION kinds of 0.7.17 (WP-0 of docs/plan-0.7.17.md, creations 1.2; 10 and 11: creations_captain.cpp). Kinds 0-2 are Kind above, 3-8 are in creations.cpp, 9 is retired (WP-C2 of an unreleased 0.7.16
// build: never reuse it). An older peer drops a kind it does not know.
constexpr uint8_t kKindHostProps = 10;   // WP-K1 (feat/w74-captain): the host captain's property lists (BUG-1279)
constexpr uint8_t kKindCaptain = 11;     // WP-K1: a player's own captain (#217 a, BUG-1262)
constexpr uint8_t kKindLineageCell = 12; // WP-L2 (feat/w81-cell): a player's old cell as an NPC species (#211)
constexpr uint8_t kKindLibList = 13;     // WP-Q2 (BUG-0873, creations 1.3): shared creations library Have/Want hash list
constexpr uint8_t kKindLibPng = 14;      // WP-Q2 (BUG-0873, creations 1.3): shared creations library PNG card transfer
constexpr uint8_t kKindPeerSpeciesAsk = 15; // bidirectional world species ask (host <-> guest, peer <-> peer)
constexpr uint8_t kKindPeerSpecies = 16;    // bidirectional world species bundle (host <-> guest, peer <-> peer)

struct Ctx {
    net::Session* sess = nullptr;
    std::function<void(const std::string&)> feed;
    std::function<void(const std::string&)> notice; // shown to every player (BUG-0345)
    std::function<std::string(uint8_t)> name_of;
    std::function<void(uint8_t player)> appearance_changed; // rebuild that player's puppet
    std::function<void()> cell_rebuilt; // the own cell hatched again: move it next to a partner
};

bool init(const SkHost* host, SkMod* mod, Ctx ctx);
bool key_known(const Key& k); // some registered database has this resource (RM FindRecord)
std::string creation_name(const Key& k); // UTF-8 display name from pollen_metadata (0x030BDEE3), cached (BUG-1607)
void tick(double now);
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_player_join(uint8_t id); // host: everybody's creations to the newcomer
void on_session_end();
// BUG-0076: a player left: forget its creations (ids are reused: the next player of the id was shown
// with them, and the host handed them to later joiners). coop.fix core.creations_leave off = keep them
void on_player_leave(uint8_t id);
extern bool g_leave_fix;

// the creation of a player, usable on this machine ({} = none / not received yet)
Key player_key(uint8_t player, Kind k);
// the key that player's game sent for it (its own creation's id there, a premade's, the world's own species): the
// species line tells the host's from a guest's by it ({} = none)
Key player_orig(uint8_t player, Kind k);
// cSpeciesProfile* of a player's creature, nullptr if none
void* player_species(uint8_t player);
// BUG-1262: a partner's adventure captain registered here (0x7A......) and baked by this game ({} / nullptr: none yet,
// not baked yet, or adventure.partner_captain off: the puppet stays this game's own captain)
Key player_captain_key(uint8_t player);
void captain_list_recheck(); // tests (BUG-1279, coop.captain plant): the host reads its captain's list again now
void* player_captain_species(uint8_t player);
// True if k matches the host's current Space captain key (raw or 0x7D...... remapped).
bool is_host_captain_key(const Key& k);

// Species of the host's world that a guest's game does not have (creatures of the host's own My
// Creations or of its Sporepedia downloads live on its planet): the guest asks, the host sends the
// creation's records, the guest registers them under the same key. Without them the guest could
// not build these NPCs at all (an ally in the host's pack was invisible, player report 2026-10-25).
void want_species(const Key& k); // guest: this NPC species is unknown here
bool species_pending(const Key& k); // guest: asked, no answer yet
void share_world_species(const uint32_t key[3]); // proactively packs and broadcasts a world species to peers
void want_peer_species(const uint32_t key[3]);   // asks peers for a missing world species key
bool avatar_swap_settling(double now); // BUG-0318: the own avatar got a new body moments ago (editors wait)

// Species of the host's world that are the host's own creations (its My Creations). Creation ids
// are per profile and sequential, so a guest often owns another creation under the same key, and its
// game (its own records, its caches of creaturedata and baked models, all by key) showed that one
// at the host's nests: the player report of 2026-10-25, "Woopsies" at the host's nest were the
// guest's own "Datzu" on the guest. The host sends these creations to each guest before its world
// and before an NPC of one; the guest registers each under a key of its own (0x7D......, from the
// content) and builds the host's NPCs of it from that key; the host's species table reaches it
// under both keys (docs/re/creature.md 15).
void host_species_out(uint8_t peer, const Key& k); // host: before an NPC of species k goes to peer
void world_species_out(uint8_t peer, const std::vector<const std::vector<uint8_t>*>& files); // host: before a world share
bool world_species_busy(uint8_t peer); // host: true while paced world_species_out bundles are still draining for peer (BUG-1704)
Key local_species(const Key& k); // guest: the host's key of a species -> the key its NPCs use here
Key host_species(const Key& k);  // guest: ours -> the host's
Key ephemeral_orig(const Key& k); // process-lifetime reverse map for any 0x7A/0x7B/0x7C/0x7D ephemeral key -> real non-ephemeral key

// BUG-0469: the model a caller may build from `model` (docs/re/creations.md#creations-content-all-kinds):
//  - kSame: this game has the model and every part / paint it names, build it from that key
//  - kSubstituted: some ids this game does not have were shown as substitutes in a copy of the model
//    records, registered under the model's own key above the game's packages: build it from the
//    returned key (the key itself, unchanged: what the game reads for it is our copy)
//  - kRefused: do not build the model here (the caller uses the game's own default or waits)
// allow_copy stays false when the caller cannot pass another key to the game (a building: the game
// reads the civ's design key itself), then a model with unknown ids is refused.
struct Model {
    enum Status : uint8_t { kSame = 0, kSubstituted, kRefused } status = kRefused;
    Key key; // {} = do not build it here
};
Model ensure_model(const Key& model, ModelKind kind, bool allow_copy = true);
std::string content_status();
// BUG-0647: guest: the key a mirror of the host's design `k` is built from (a key of ours for a design of
// the host's own My Creations, else k); *pending: asked the host, no answer yet (do not build it yet)
Key host_design(const Key& k, ModelKind kind, bool* pending);
// BUG-1622: read-only local remapped instance for a raw host/line creation key (for UI preview / tiles);
// returns `inst` unchanged if no remapped local copy is registered for `(inst, group)`.
uint32_t local_preview_instance(uint32_t inst, uint32_t group);
std::string design_status();
std::string model_hash(const Key& k); // tests: the hash of the bem record this game answers for k // the counters of ensure_model, for the tests and the support trace
bool content_all_kinds(); // the switch content.all_kinds (off: 0.7.3.5 for the new call sites)

// BUG-0341: creatures with parts of the "Creepy & Cute" pack on a game without it (the game faulted
// at 0x441F3B building them): not built here; the host's world is not loaded while one of its own
// creations needs such parts (the names, "" = none)
bool have_creepy_cute();
std::string world_missing_parts();
std::vector<uint32_t> model_parts(const std::vector<uint8_t>& bem); // part ids a creature model names
// BUG-1616: best known base-game substitute for a missing part (id, group) encountered at bake time (0: none)
uint32_t runtime_part_substitute(uint32_t id, uint32_t group);

// My Creations of this kind, newest first (BUG-1476: a guest without an own cell gets the three premade diet cells)
std::vector<Option> options(Kind k);
bool premades_listed(Kind k); // BUG-1476: options(k) are the premades (the co-op window says "game cells")
Option mine(Kind k);
bool explicitly_chosen(Kind k); // true when player explicitly chose an own creation of kind k in this world
bool one_creature(); // F5: creature.mode host (every guest plays the host's cell and creature)
void choose(Kind k, const Key& key); // {} = keep the world's own
void reset_session_choice(Kind k); // BUG-1848: session-only reset to host/world species without modifying choices.ini
bool restore_world_creature(uint32_t inst); // BUG-1848: restore host-stored creature instance for current world
uint32_t world_record(int k, uint32_t world); // per-world recorded own creation instance (worlds.ini)
void world_record_set(int k, uint32_t world, uint32_t inst);
// UI: the next / previous own creation, direct 1-click gallery selection, and model browsing
void cycle(Kind k, int dir);
bool select_option(Kind k, const Key& key, std::string* err = nullptr);
bool option_locked(Kind k, const Key& key);
std::vector<Option> library_models(uint32_t group, uint32_t type, bool only_outfitted = false);
// BUG-1289: the co-op window shows the creature row in Tribe, Civ and the galaxy menu (a guest without an own
// creature in this world, or a click on the row in the last 30 s); plays_own: this game plays an own creation of k
bool late_row(double now);
bool plays_own(Kind k);
// BUG-1290: a note of this player per world (SporeCoop\worlds.ini [section] <world crc>; 0 = none, world 0 ignored)
uint32_t world_note(const char* section, uint32_t world);
void world_note_set(const char* section, uint32_t world, uint32_t v);

std::string status();
// support trace (trace.h): the own creation of the stage, where the choice came from, what the avatar has
std::string trace_line(Kind k);
std::string debug(const std::vector<std::string>& args);
std::string library_debug(const std::vector<std::string>& args);
void library_shutdown();

// WP-0 (BUG-1270, species_line.cpp): a creation of the species line (an outfit, a Civ design) between the games.
// line_pack: the owner's bundle of `own` (model, metadata, pictures; from its own My Creations file when the creation is
// there: the host's world packages may answer the same id with the host's creation at priority 2000, else as this game
// reads it) and its content hash (the same on every game; species::shared_instance of it is its key everywhere); false:
// no model here. Civ designs (WP-C2) use it too: vehicles and buildings of My Creations.
// line_content: the content hash of a received bundle (0: not a bundle). line_register: registers a bundle under the
// shared instance `shared` (checked against its content) on this game and returns that key; {} = refused (a bad
// bundle, another content, parts this game lacks, BUG-0452). The owner registers its own bundle too.
// BUG-1297 (WP-S2a): own_here: the key this game builds its own creation of a kind from (an own creation under a key
// of the host's world is used under its shared remapped key, BUG-0278: the host's world package answers the own key
// here); host_shadows: a guest, and k is a key of the host's world on this game (its package answers for k here)
Key own_here(Kind k);
bool host_shadows(Kind k, const Key& key);
bool line_pack(const Key& own, std::vector<uint8_t>& out, uint32_t& content);
uint32_t line_content(const std::vector<uint8_t>& bundle);
Key line_register(const std::vector<uint8_t>& bundle, uint32_t shared, const std::string& whose,
                  bool local_own = false);
std::string line_status();
// Stage E1: One-way value snapshots supplied by species_line.cpp (save boundary and own-line state).
void set_save_line_keys(SaveLineKeys keys);
void clear_save_line_keys();
void set_own_line_snapshot(OwnLineSnapshot snap);

// Persistent per-slot cache of host world creation packages (mounted below EditorSaves at priority 500)
// so co-op saves in Game1..GameN (or renamed to Game0) retain host species/designs after game restarts.
void flush_slot_cache(const std::string& host, const std::string& planet);
void mount_slot_cache(const std::string& host, const std::string& planet);
void unmount_slot_cache();
void clear_negative_key_cache();
bool part_known(uint32_t id, uint32_t group);
#endif

} // namespace creations
