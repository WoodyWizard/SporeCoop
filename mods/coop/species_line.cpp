// The species line (WP-0 of docs/plan-0.7.16.md, BUG-1270): species_line.h, species_line_core.h,
// docs/01-architecture.md#arch-species-line.
//
// Who knows what:
// * the owner (a guest) keeps its own row (g_own: its creature, outfits and designs by the keys of its own game) and
//   the bundles of its outfits and designs; it registers them under their shared keys itself, sends the bundles and
//   the row to the host (after the host's kStored answer of this session: a stored row is taken first)
// * the host keeps the table (g_rows) of every guest, registers the bundles, relays them to the other guests, sends
//   every row (a Ref only with a shared key its game has, species_line_core.h resolved()) to everybody and both to a
//   newcomer; it keeps every row in its per-player store (store.h, record species.line v1) and offers it back at a
//   join (kStored)
// * every game resolves each row against what it has (key(), design(): the keys registered here) and tells the
//   packages of a change (on_change)
#ifndef SPECIES_LINE_TEST_ONLY
#include "species_line.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "fixes.h"
#include "game.h"
#include "lifecycle.h"
#include "modes.h"
#include "savestrip.h"
#include "share_logic.h"
#include "net/protocol.h"
#include "net/validate.h"
#include "own_world.h"
#include "player_life.h"
#include "rivals.h"
#include "store.h"
#include "trace.h"
#include "world_name.h"

namespace species {

static const SkHost* H;
static SkMod* M;
static net::Session* S;

// `coop.fix species.line off`: no line (every key() {}, nothing sent, nothing stored): 0.7.15, every package's
// player then shows the world's own species (the packages' FAIL twins can use it)
static bool g_line_fix = true;
COOP_FIX("species.line", "BUG-1270", g_line_fix, "species: every player's own species line per stage (tribe outfit, Civ outfit, Civ designs) is kept and sent to every game");

// BUG-1583: never select a Tribe/Civ outfit creation as a Creature-stage base species in the species line.
static bool g_starter_filter_fix = true;
COOP_FIX("species.creature_starter_filter", "BUG-1583", g_starter_filter_fix,
         "species: never resolve or auto-select a Tribe or Civ outfit creation as a Creature-stage base species");

// ---- the table (every game: as the host sent it; the host: its own) ----
#endif // !SPECIES_LINE_TEST_ONLY
static std::map<uint8_t, Row> g_rows;
// ---- the line creations registered here: shared instance -> key ----
static std::map<uint32_t, Key> g_reg;
static std::set<uint32_t> g_reg_failed; // refused here (parts this game lacks): not tried again
// ---- the owner (guest) ----
static Row g_own;                                       // by the keys of this game
static std::map<uint32_t, std::vector<uint8_t>> g_own_bundles; // shared -> our bundle
static bool g_stored_seen = false;                      // the host answered kStored in this session
static bool g_own_local_edit_before_stored = false;     // BUG-2203: explicit local set_* before first kStored of campaign
static uint32_t g_stored_creature = 0;                  // BUG-1848: pending host-stored creature to restore once planet loads
static uint32_t g_stored_creature_world = 0;            // BUG-2204: host Space planet CRC that owns a deferred g_stored_creature
static std::vector<uint8_t> g_own_sent;                 // the row last sent
static bool g_own_sent_any = false;
static std::set<uint32_t> g_own_bundles_sent;           // shared keys sent to the host in this session
static double g_own_next = 0;
// ---- the host ----
struct HostBundle {
    uint8_t owner = 0;
    std::vector<uint8_t> data;
};
static std::map<uint32_t, HostBundle> g_bundles;          // shared -> the owner's bundle (for newcomers)
static std::map<uint8_t, std::vector<uint8_t>> g_row_sent; // the resolved row last broadcast per player
static std::set<uint8_t> g_offered;                       // guests that got their kStored answer for the active campaign
static std::set<uint8_t> g_row_confirmed;                 // BUG-2203: guests with a row published/confirmed for this campaign
static uint32_t g_store_serial = 0;                       // BUG-1793 / BUG-2203: store serial when g_store_world / g_offered were bound
static std::string g_store_world;                         // BUG-2203: full resolved "<slot>/<planet>" of the bound store
#ifndef SPECIES_LINE_TEST_ONLY
// ---- receiving bundles ----
static std::map<uint8_t, net::ChunkRx> g_rx; // per sender: one bundle at a time (reliable, in order)
// the host: line creations a guest had registered here in this session (a cap: each is a package on the host's disk)
static std::map<uint8_t, unsigned> g_reg_by;
constexpr unsigned kMaxRegPerPlayer = 3 * (kMaxDesigns + 2);
#endif // !SPECIES_LINE_TEST_ONLY
static std::map<uint8_t, double> g_seen_at; // the host: when a guest was first seen without its kStored answer
#ifndef SPECIES_LINE_TEST_ONLY
// ---- what every game answers now, per player ----
struct Resolved {
    Key k[(int)Stage::Count];
    std::map<uint32_t, Key> designs;
    bool operator==(const Resolved& o) const
    {
        for (int i = 0; i < (int)Stage::Count; i++)
            if (!(k[i] == o.k[i]))
                return false;
        return designs == o.designs;
    }
    bool empty() const
    {
        for (auto& x : k)
            if (x.instance)
                return false;
        return designs.empty();
    }
};
static std::map<uint8_t, Resolved> g_res;
static std::map<uint8_t, uint32_t> g_serial;
static double g_res_next = 0;

struct Sub {
    const char* name;
    ChangeFn fn;
};
static std::vector<Sub>& subs()
{
    static std::vector<Sub> v;
    return v;
}

#endif // !SPECIES_LINE_TEST_ONLY
static unsigned g_rows_in, g_rows_out, g_rows_refused, g_bundles_in, g_bundles_out, g_bundles_dropped, g_stored_out,
    g_stored_taken, g_changes, g_store_puts, g_sets, g_sets_refused;
#ifndef SPECIES_LINE_TEST_ONLY

// BUG-1745: paced per-peer FIFO send queue (preserves bundle-before-row ordering)
struct OutItem {
    bool is_bundle = false;
    uint8_t owner = 0; // bundle owner or row pid
    uint8_t kind = 0;  // kRow / kStored
    uint32_t shared = 0;
    std::vector<uint8_t> data;
};
static std::map<uint8_t, std::deque<OutItem>> g_out_q;

static bool is_host() { return S && S->role() == net::Role::Host; }
static bool is_guest() { return S && S->role() == net::Role::Client && S->connected(); }
static bool active() { return g_line_fix && S && S->connected(); }

bool own_mode() { return !creations::one_creature(); }

static std::string hx(uint32_t v)
{
    char b[12];
    snprintf(b, sizeof b, "%08X", v);
    return b;
}
static Key key_of_ref(const Ref& f) { return {f.own, f.type, f.group}; }

// ---- the keys this game has ----
static Key registered(uint32_t shared)
{
    auto it = g_reg.find(shared);
    return it != g_reg.end() && creations::key_known(it->second) ? it->second : Key{};
}
// a player's creature (cell) as creations has it here, when it is its own (species_line_core.h creation_counts: the
// shared copy 0x7C......; for the cell also a premade every game has), not the world's own key
static Key creation_here(uint8_t pid, creations::Kind k)
{
    Key c = creations::player_key(pid, k);
    if (!c.instance)
        return {};
    Key host = creations::player_key(0, k);
    bool hosts = c == host || c == creations::player_orig(0, k);
    return creation_counts(k == creations::kCell ? Stage::Cell : Stage::Creature, c.instance, creations::key_known(c), hosts)
               ? c
               : Key{};
}

// BUG-1679 (#1): Rivals players keep distinct species/outfit/design lines even under creature.mode host.
static bool line_allowed() { return own_mode() || rivals::config().any_rivals(); }

static Resolved resolve(uint8_t pid)
{
    Resolved r;
    if (!active() || pid == 0 || !line_allowed())
        return r;
    r.k[(int)Stage::Cell] = creation_here(pid, creations::kCell);
    auto it = g_rows.find(pid);
    if (it == g_rows.end())
        return r; // no row (a player of an older version, or not sent yet): the world's own from Creature on
    const Row& row = it->second;
    Key creature = creation_here(pid, creations::kCreature);
    // BUG-1583: do not resolve a Tribe/Civ outfit creation as the Creature-stage base species
    Key creature_base = (g_starter_filter_fix && is_row_outfit_instance(row, row.creature)) ? Key{} : creature;
    for (Stage s : {Stage::Creature, Stage::Tribe, Stage::Civ}) {
        Key cr = (s == Stage::Creature) ? creature_base : creature;
        auto have = [&](Source src) {
            return src == Source::Creature ? cr.instance != 0
                   : src == Source::Tribe  ? registered(row.tribe.shared).instance != 0
                                           : registered(row.civ.shared).instance != 0;
        };
        auto key_for = [&](Source src) {
            return src == Source::Creature ? cr
                   : src == Source::Tribe  ? registered(row.tribe.shared)
                   : src == Source::Civ    ? registered(row.civ.shared)
                                           : Key{};
        };
        r.k[(int)s] = key_for(pick(row, s, have));
    }
    for (auto& [id, f] : row.designs)
        if (Key d = f.shared ? registered(f.shared) : Key{}; d.instance)
            r.designs[id] = d;
    return r;
}

Key key(uint8_t pid, Stage s)
{
    if ((int)s >= (int)Stage::Count)
        return {};
    auto it = g_res.find(pid);
    return it == g_res.end() ? Key{} : it->second.k[(int)s];
}
Key design(uint8_t pid, uint32_t design_id)
{
    auto it = g_res.find(pid);
    if (it == g_res.end())
        return {};
    auto d = it->second.designs.find(design_id);
    return d == it->second.designs.end() ? Key{} : d->second;
}
std::vector<uint32_t> design_ids(uint8_t pid)
{
    std::vector<uint32_t> v;
    auto it = g_res.find(pid);
    if (it != g_res.end())
        for (auto& [id, k] : it->second.designs)
            v.push_back(id);
    return v;
}
uint32_t serial(uint8_t pid)
{
    auto it = g_serial.find(pid);
    return it == g_serial.end() ? 0 : it->second;
}
std::vector<uint8_t> players()
{
    std::vector<uint8_t> v;
    for (auto& [pid, r] : g_res)
        if (!r.empty())
            v.push_back(pid);
    return v;
}
// every key that was a line's on this game in this process (BUG-1315: a herd or a member of a player who left, an outfit
// changed: the save still must not name it); shared instances, never a key of the host's own
static std::set<std::pair<uint32_t, uint32_t>> g_was; // {instance, group}

bool is_line_key(const Key& k)
{
    if (!k.instance)
        return false;
    if (is_shared(k.instance) && g_reg.count(k.instance))
        return true;
    if (g_was.count({k.instance, k.group}))
        return true;
    for (auto& [pid, r] : g_res) {
        for (auto& x : r.k)
            if (x == k)
                return true;
        for (auto& [id, d] : r.designs)
            if (d == k)
                return true;
    }
    return false;
}

// Stage E1: Compute applicable immutable lineage keys once per save operation and supply them
// to creations' save-key decision so creations.cpp never calls back into species_line.cpp.
static creations::SaveLineKeys build_save_line_keys()
{
    creations::SaveLineKeys snap;
    snap.shared_instances.reserve(g_reg.size());
    for (const auto& [sh, k] : g_reg) {
        (void)k;
        if (is_shared(sh))
            snap.shared_instances.push_back(sh);
    }
    snap.pairs.reserve(g_was.size());
    for (const auto& p : g_was)
        snap.pairs.push_back(p);
    for (const auto& [pid, r] : g_res) {
        (void)pid;
        for (const auto& x : r.k)
            if (x.instance)
                snap.exact.push_back({x.instance, x.type, x.group});
        for (const auto& [id, d] : r.designs) {
            (void)id;
            if (d.instance)
                snap.exact.push_back({d.instance, d.type, d.group});
        }
    }
    std::sort(snap.exact.begin(), snap.exact.end());
    snap.exact.erase(std::unique(snap.exact.begin(), snap.exact.end()), snap.exact.end());
    return snap;
}

static bool g_save_game_keys_held = false;
static bool g_save_ser_keys_held = false;

static void save_game_keys_before()
{
    const bool already = g_save_game_keys_held || g_save_ser_keys_held;
    g_save_game_keys_held = true;
    if (!already)
        creations::set_save_line_keys(build_save_line_keys());
}

static void save_game_keys_after(bool)
{
    g_save_game_keys_held = false;
    if (!g_save_ser_keys_held)
        creations::clear_save_line_keys();
}

static void save_ser_keys_start()
{
    const bool already = g_save_game_keys_held || g_save_ser_keys_held;
    g_save_ser_keys_held = true;
    if (!already)
        creations::set_save_line_keys(build_save_line_keys());
}

static void save_ser_keys_end()
{
    g_save_ser_keys_held = false;
    if (!g_save_game_keys_held)
        creations::clear_save_line_keys();
}

static creations::OwnLineSnapshot g_last_own_line_snap;
static void publish_own_line();

// ---- BUG-1315: the save's key filter ----
static WorldFn g_world[(int)Stage::Count];
bool set_world_species(Stage s, WorldFn fn)
{
    if ((int)s < (int)Stage::Count)
        g_world[(int)s] = fn;
    return true;
}
constexpr uint32_t kCreatureType = 0x2B978C46u;
static uint32_t g_save_rekeyed, g_save_unmapped;
// a creature key of a line in a save stream: the world's species of the mode (the tribe's slot in Tribe, the
// civilization's in Civ, the host's creature elsewhere). A design key (a building, a vehicle) keeps its key here:
// civ_own_designs strips the objects that show one (the culture set's key per design id)
static bool save_key_filter(uint32_t k[3])
{
    if (!k[0] || k[1] != kCreatureType || !is_line_key({k[0], k[1], k[2]}))
        return false;
    uint32_t mode = game::mode_id();
    WorldFn fn = mode == modes::kTribe ? g_world[(int)Stage::Tribe] : mode == modes::kCiv ? g_world[(int)Stage::Civ] : nullptr;
    Key w = fn ? fn() : Key{};
    auto non_ephemeral = [](const Key& ck) {
        return ck.instance != 0 && !is_line_key(ck) && !creations::is_ephemeral_instance(ck.instance);
    };
    if (!non_ephemeral(w)) {
        void* a = game::avatar();
        game::Key gk = a ? game::species_key(a) : game::Key{0, 0, 0};
        Key ak{gk.instance, gk.type, gk.group};
        if (non_ephemeral(ak)) {
            w = ak;
        } else {
            Key ho = creations::player_orig(0, creations::kCreature);
            w = non_ephemeral(ho) ? ho : Key{};
        }
    }
    if (!non_ephemeral(w)) { // (nothing of the host's known: the key of none, the game's default on load)
        g_save_unmapped++;
        w = Key{};
    }
    g_save_rekeyed++;
    k[0] = w.instance, k[1] = w.instance ? w.type : 0, k[2] = w.instance ? w.group : 0;
    return true;
}

bool on_change(const char* name, ChangeFn fn)
{
    subs().push_back({name, fn});
    return true;
}

// ---- the owner's own line ----
// this game's own creature on its own game: an own creation (My Creations), else 0 (the world's own)
static uint32_t own_creature()
{
    creations::Option o = creations::mine(creations::kCreature);
    if (!o.key.instance || o.from_host)
        return 0;
    // BUG-1583: only filter out a Tribe/Civ outfit creation when auto-selected, not when explicitly chosen in F9.
    if (g_starter_filter_fix && !creations::explicitly_chosen(creations::kCreature) &&
        is_row_outfit_instance(g_own, o.key.instance))
        return 0;
    for (auto& c : creations::options(creations::kCreature))
        if (c.key == o.key)
            return o.key.instance;
    return 0;
}

// BUG-1297 (WP-S2a): the own key as this game builds it. A guest's own creature under a key of the host's world
// (BUG-0278: "Save New" of an edited host creation keeps the host's key, common after BUG-1255's landfall editor made
// from the host's creature): the host's world package answers that key here at priority 2000, so an own editor
// started from the raw My Creations key opened on the host's body. On: creations' remapped key (own_key_here, the
// shared copy of our own records); an outfit under such a key: the line's registered copy (0x7B......).
// `coop.fix species.own_key_here off`: the raw keys (0.7.16 before WP-S2).
static bool g_own_here_fix = true;
COOP_FIX("species.own_key_here", "BUG-1297", g_own_here_fix,
         "species: a guest's own Tribe and Civ outfitters open on its own creature also when its key is one of the host's world");
static Key own_ref_here(const Ref& f)
{
    Key k = key_of_ref(f);
    if (g_own_here_fix && creations::host_shadows(creations::kCreature, k))
        if (Key r = registered(f.shared); r.instance)
            return r;
    return k;
}
Key own_key(Stage s)
{
    switch (s) {
    case Stage::Cell: return creations::mine(creations::kCell).key;
    case Stage::Creature:
        return !g_own.creature  ? Key{}
               : g_own_here_fix ? creations::own_here(creations::kCreature)
                                : creations::mine(creations::kCreature).key;
    case Stage::Tribe: return tribe_counts(g_own) ? own_ref_here(g_own.tribe) : own_key(Stage::Creature);
    case Stage::Civ: return civ_counts(g_own) ? own_ref_here(g_own.civ) : own_key(Stage::Tribe);
    default: return {};
    }
}
Key own_design(uint32_t design_id)
{
    auto it = g_own.designs.find(design_id);
    return it == g_own.designs.end() ? Key{} : key_of_ref(it->second);
}

#endif // !SPECIES_LINE_TEST_ONLY
bool own_ready() { return g_line_fix && is_guest() && line_allowed() && g_stored_seen; }
bool own_waiting() { return g_line_fix && is_guest() && !g_stored_seen; }
#ifndef SPECIES_LINE_TEST_ONLY
bool host_took(const Key& own)
{
    if (!own.instance || !S || !is_guest())
        return false;
    auto it = g_rows.find(S->my_id());
    if (it == g_rows.end())
        return false;
    auto has = [&](const Ref& f) { return f.set() && f.own == own.instance && f.shared; };
    if (has(it->second.tribe) || has(it->second.civ))
        return true;
    for (auto& [id, f] : it->second.designs)
        if (has(f))
            return true;
    return false;
}

static void publish_own_line()
{
    creations::OwnLineSnapshot snap;
    snap.own_ready = own_ready();
    snap.own_creature = own_key(Stage::Creature).instance;
    snap.own_tribe = own_key(Stage::Tribe).instance;
    if (S && is_guest()) {
        auto it = g_rows.find(S->my_id());
        if (it != g_rows.end()) {
            auto add = [&](const Ref& f) {
                if (f.set() && f.shared && f.own)
                    snap.host_took_own.push_back(f.own);
            };
            add(it->second.tribe);
            add(it->second.civ);
            for (const auto& [did, f] : it->second.designs) {
                (void)did;
                add(f);
            }
            std::sort(snap.host_took_own.begin(), snap.host_took_own.end());
            snap.host_took_own.erase(std::unique(snap.host_took_own.begin(), snap.host_took_own.end()),
                                     snap.host_took_own.end());
        }
    }
    if (!(snap == g_last_own_line_snap)) {
        g_last_own_line_snap = snap;
        creations::set_own_line_snapshot(std::move(snap));
    }
}

// the bundle of an own creation, registered here under its shared key; 0: no records here
static uint32_t own_pack(const Key& k)
{
    std::vector<uint8_t> data;
    uint32_t content = 0;
    if (!creations::line_pack(k, data, content) || data.size() > kMaxBundle)
        return 0;
    uint32_t shared = shared_instance(content);
    Key reg = creations::line_register(data, shared, "our own line creation " + hx(k.instance));
    if (!reg.instance)
        return 0;
    g_reg[shared] = reg;
    g_own_bundles[shared] = std::move(data);
    return shared;
}

#endif // !SPECIES_LINE_TEST_ONLY
static uint32_t guest_planet_world()
{
    return world_name::is_planet(modes::current_world_name()) ? modes::current_world() : 0u;
}

static void note_local_own_edit()
{
    if (!g_stored_seen)
        g_own_local_edit_before_stored = true;
}

static bool may_set()
{
    if (!g_line_fix || !is_guest() || !line_allowed()) {
        g_sets_refused++;
        return false;
    }
    return true;
}
static uint32_t effective_own_creature()
{
    // BUG-2204: preserve a deferred host-stored creature identity while in Space so publishing
    // Space design updates never clobbers it with an unrelated local creature or 0.
    return g_stored_creature ? g_stored_creature : own_creature();
}

static bool own_ref(const Key& k, Ref& out, bool civ)
{
    if (!k.instance) {
        out = {};
        return true;
    }
    uint32_t shared = own_pack(k);
    if (!shared) {
        g_sets_refused++;
        H->log(M, SK_WARN, "species: %08X/%08X has no model on this game: not taken", k.instance, k.type);
        return false;
    }
    g_own.creature = effective_own_creature();
    out = civ ? civ_ref(g_own, k.instance, k.type, k.group, shared) : tribe_ref(g_own, k.instance, k.type, k.group, shared);
    return true;
}
bool set_tribe_outfit(const Key& k)
{
    if (!may_set())
        return false;
    Ref f;
    if (!own_ref(k, f, false))
        return false;
    g_own.tribe = f;
    note_local_own_edit();
    g_own_next = 0;
    g_sets++;
    publish_own_line();
    H->log(M, SK_INFO, "species: our tribe outfit is %08X (shared %08X, made for %08X)", f.own, f.shared, f.made_for);
    return true;
}
bool set_civ_outfit(const Key& k)
{
    if (!may_set())
        return false;
    Ref f;
    if (!own_ref(k, f, true))
        return false;
    g_own.civ = f;
    note_local_own_edit();
    g_own_next = 0;
    g_sets++;
    publish_own_line();
    H->log(M, SK_INFO, "species: our Civ outfit is %08X (shared %08X, made for %08X)", f.own, f.shared, f.made_for);
    return true;
}
bool set_design(uint32_t design_id, const Key& k)
{
    if (!design_id || !may_set())
        return false;
    if (!k.instance) {
        g_own.designs.erase(design_id);
    } else {
        if (!g_own.designs.count(design_id) && g_own.designs.size() >= kMaxDesigns) {
            g_sets_refused++;
            return false;
        }
        Ref f;
        if (!own_ref(k, f, false))
            return false;
        f.made_for = 0;
        g_own.designs[design_id] = f;
    }
    note_local_own_edit();
    g_own_next = 0;
    g_sets++;
    publish_own_line();
    H->log(M, SK_INFO, "species: our design %08X is %08X", design_id, k.instance);
    return true;
}
#ifndef SPECIES_LINE_TEST_ONLY

// ---- sending ----
static void send_bundle(int to, uint8_t owner, uint32_t shared, const std::vector<uint8_t>& data)
{
    for (size_t off = 0; off < data.size() || off == 0; off += kChunk) {
        net::Writer w;
        w.u8(kBundle);
        w.u8(owner);
        w.u32(shared);
        w.u32((uint32_t)data.size());
        w.u32((uint32_t)off);
        size_t n = std::min(kChunk, data.size() - off);
        w.u16((uint16_t)n);
        w.raw(data.data() + off, n);
        if (to < 0)
            S->broadcast_reliable(net::MSG_SPECIES_LINE, w);
        else
            S->send_reliable_to((uint8_t)to, net::MSG_SPECIES_LINE, w);
        if (data.empty())
            break;
    }
    g_bundles_out++;
}
static void send_row(int to, uint8_t kind, uint8_t pid, const std::vector<uint8_t>& bytes)
{
    net::Writer w;
    w.u8(kind);
    w.u8(pid);
    w.u16((uint16_t)bytes.size());
    w.raw(bytes.data(), bytes.size());
    if (to < 0)
        S->broadcast_reliable(net::MSG_SPECIES_LINE, w);
    else
        S->send_reliable_to((uint8_t)to, net::MSG_SPECIES_LINE, w);
}

static void drain_out_peer(uint8_t peer)
{
    if (!S || !S->connected())
        return;
    auto it = g_out_q.find(peer);
    if (it == g_out_q.end())
        return;
    auto& q = it->second;
    const size_t win = share_logic::species_pace_window(S->rtt_of(peer));
    int sent_bundles = 0;
    while (!q.empty()) {
        if (q.front().is_bundle && (sent_bundles >= 4 || S->pending_to(peer) >= win))
            break;
        OutItem item = std::move(q.front());
        q.pop_front();
        if (item.is_bundle) {
            send_bundle(peer, item.owner, item.shared, item.data);
            sent_bundles++;
        } else {
            send_row(peer, item.kind, item.owner, item.data);
        }
    }
    if (q.empty())
        g_out_q.erase(it);
}

static void drain_out_q()
{
    if (g_out_q.empty())
        return;
    if (!S || !S->connected()) {
        g_out_q.clear();
        return;
    }
    std::vector<uint8_t> peers;
    if (is_host()) {
        auto players = S->players();
        auto here = [&](uint8_t id) {
            for (const auto& p : players)
                if (p.id == id)
                    return true;
            return false;
        };
        for (auto it = g_out_q.begin(); it != g_out_q.end();) {
            if (!here(it->first))
                it = g_out_q.erase(it);
            else {
                peers.push_back(it->first);
                ++it;
            }
        }
    } else {
        for (auto& [peer, q] : g_out_q)
            peers.push_back(peer);
    }
    for (uint8_t peer : peers)
        drain_out_peer(peer);
}

static void queue_bundle(uint8_t peer, uint8_t owner, uint32_t shared, const std::vector<uint8_t>& data)
{
    auto& q = g_out_q[peer];
    for (const auto& e : q)
        if (e.is_bundle && e.shared == shared)
            return;
    if (q.size() >= 128)
        return;
    q.push_back({true, owner, 0, shared, data});
}

static void queue_row(uint8_t peer, uint8_t kind, uint8_t pid, const std::vector<uint8_t>& bytes)
{
    auto& q = g_out_q[peer];
    if (q.empty()) {
        send_row(peer, kind, pid, bytes);
        return;
    }
    if (q.size() < 160)
        q.push_back({false, pid, kind, 0, bytes});
}

static void broadcast_row_ordered(uint8_t kind, uint8_t pid, const std::vector<uint8_t>& bytes)
{
    for (auto& p : S->players())
        if (p.id != 0)
            queue_row(p.id, kind, pid, bytes);
}

#endif // !SPECIES_LINE_TEST_ONLY
// BUG-1867: true only when Guest is actively playing inside Host's planet stage (never Guest's own Planet B on hot-join).
static bool in_host_planet_stage()
{
    const uint32_t m = game::mode_id();
    const bool stage = (m == modes::kCell || m == modes::kCreature || m == modes::kTribe || m == modes::kCiv);
    return stage && world_name::is_planet(modes::current_world_name()) &&
           !own_world::elsewhere() && !own_world::host_left();
}
#ifndef SPECIES_LINE_TEST_ONLY

// CORE-10: defer line_pack / line_register DBPF writes and RegisterDatabase out of Present() via run_outside_frame
// with session generation tokens, preserving strict bundle->row send ordering.
struct PendingRxReg {
    uint32_t gen = 0;
    uint8_t from = 0;
    uint8_t owner = 0;
    uint32_t shared = 0;
    std::vector<uint8_t> data;
};
static std::deque<PendingRxReg> g_pending_rx_reg;
static bool g_rx_reg_queued = false;
#endif // !SPECIES_LINE_TEST_ONLY
static bool g_own_pack_queued = false;
static uint32_t g_line_gen = 1;
static uint32_t g_own_pack_gen = 0;

static void own_pack_pending_task(void*)
{
    g_own_pack_queued = false;
    if (g_own_pack_gen != g_line_gen || !g_line_fix || !is_guest() || !g_stored_seen)
        return;
    auto pack_ref = [&](Ref& f) {
        if (!f.set() || g_own_bundles.count(f.shared))
            return;
        uint32_t sh = own_pack(key_of_ref(f));
        if (!sh) {
            H->log(M, SK_WARN, "species: our line creation %08X is not on this game any more: dropped", f.own);
            f = {};
            return;
        }
        f.shared = sh;
    };
    pack_ref(g_own.tribe);
    pack_ref(g_own.civ);
    for (auto it = g_own.designs.begin(); it != g_own.designs.end();) {
        pack_ref(it->second);
        it = it->second.set() ? std::next(it) : g_own.designs.erase(it);
    }
    g_own_next = 0;
}

// the owner: its bundles, then its row (after the host's kStored answer)
static void own_tick(double now)
{
    if (!is_guest() || !g_stored_seen || now < g_own_next)
        return;
    if (g_stored_creature != 0) {
        if (in_host_planet_stage()) {
            creations::restore_world_creature(g_stored_creature);
            g_stored_creature = 0;
            g_stored_creature_world = 0;
        } else if (game::mode_id() != modes::kSpace) {
            return; // BUG-1848 / BUG-1867: wait until Host's planet loads before restoring stored creature and sending g_own
        }
        // BUG-2204: in Space, keep stored Creature restoration deferred to a matching planet while
        // allowing independent design publication to advance.
    }
    g_own_next = now + 1.0;
    g_own.creature = effective_own_creature();
    // CORE-10: if any stored row ref lacks a packed local bundle, defer own_pack() (line_pack + line_register)
    // outside Present() before queueing bundles and row so bundle->row send ordering stays intact.
    bool need_pack = (g_own.tribe.set() && !g_own_bundles.count(g_own.tribe.shared)) ||
                     (g_own.civ.set() && !g_own_bundles.count(g_own.civ.shared));
    if (!need_pack) {
        for (const auto& [did, ref] : g_own.designs)
            if (ref.set() && !g_own_bundles.count(ref.shared)) {
                need_pack = true;
                break;
            }
    }
    if (need_pack) {
        if (!g_own_pack_queued) {
            g_own_pack_gen = g_line_gen;
            if (H && H->run_outside_frame) {
                g_own_pack_queued = true;
                H->run_outside_frame(own_pack_pending_task, nullptr);
            } else {
                own_pack_pending_task(nullptr);
            }
        }
        return;
    }
    auto ensure_sent = [&](const Ref& f) {
        if (!f.set() || !g_own_bundles.count(f.shared))
            return;
        if (!g_own_bundles_sent.count(f.shared)) {
            queue_bundle(0, S->my_id(), f.shared, g_own_bundles[f.shared]);
            g_own_bundles_sent.insert(f.shared);
        }
    };
    ensure_sent(g_own.tribe);
    ensure_sent(g_own.civ);
    for (const auto& [did, ref] : g_own.designs)
        ensure_sent(ref);
    std::vector<uint8_t> bytes = encode(g_own);
    if (!g_own_sent_any || bytes != g_own_sent) {
        queue_row(0, kRow, S->my_id(), bytes);
        g_own_sent = bytes;
        g_own_sent_any = true;
        g_rows_out++;
    }
    drain_out_peer(0);
}

static void host_prune();

static void retire_host_campaign_rows()
{
    g_rows.clear();
    g_offered.clear();
    g_row_confirmed.clear();
    g_seen_at.clear();
    host_prune();
    g_res_next = 0;
}

// the host: a row changed: into the store (its memory; the file is written after the game's next save)
static void sync_store_serial()
{
    pstore::Store* st = store::world();
    if (!st) {
        if (game::mode_id() == modes::kMenu &&
            (!g_store_world.empty() || g_store_serial != 0 || !g_rows.empty() || !g_offered.empty())) {
            retire_host_campaign_rows();
            g_store_world.clear();
            g_store_serial = 0;
        }
        return;
    }
    uint32_t ser = store::serial();
    const std::string& w = st->world;
    if (ser == g_store_serial && g_store_world == w)
        return;
    if (g_store_serial != 0) {
        if (g_store_world == w) {
            // Same campaign slot reopened (stage change or store hold): preserve confirmed rows and offers.
            g_store_serial = ser;
            return;
        }
        // BUG-2203: confirmed campaign switch (slot/planet changed): retire previous campaign rows and offers
        // so destination stored rows stay intact until guests confirm fresh rows for this campaign.
        retire_host_campaign_rows();
        g_store_serial = ser;
        g_store_world = w;
        return;
    }
    // First store bind of an unbound campaign (g_store_serial == 0):
    // preserve live confirmed rows only when the newly opened store has no prior row on disk for that guest
    // (brand-new campaign's first save); otherwise clear pre-open offers/rows so disk references win (BUG-1793).
    g_store_serial = ser;
    g_store_world = w;
    std::set<uint8_t> keep_confirmed;
    for (uint8_t pid : g_row_confirmed) {
        std::string k = store::key_of(pid);
        if (!k.empty() && k != "host" && !st->get(k, kStoreFeature))
            keep_confirmed.insert(pid);
    }
    for (auto it = g_rows.begin(); it != g_rows.end();)
        it = keep_confirmed.count(it->first) ? std::next(it) : g_rows.erase(it);
    for (auto it = g_offered.begin(); it != g_offered.end();)
        it = keep_confirmed.count(*it) ? std::next(it) : g_offered.erase(it);
    g_row_confirmed = std::move(keep_confirmed);
    g_seen_at.clear();
    host_prune();
    g_res_next = 0;
}

static void on_world_change(const lifecycle::Ctx&)
{
    // Host-authoritative campaign retirement: only the host clears g_offered and sends a fresh kStored on
    // campaign switches. Guests routinely traverse kMenu and local planet loads (hot-join, stage transitions,
    // evolution reloads, or loading campaign B after kStored(B) already arrived) while host keeps pid in
    // g_offered, so guest kWorldChange must preserve g_stored_seen and the last host kStored row.
    if (is_host()) {
        sync_store_serial();
        return;
    }
    if (!is_guest() || !g_stored_creature || !g_stored_creature_world)
        return;
    // BUG-2204: if a deferred Space stored creature belonged to planet alpha.spo, never restore it onto beta.spo.
    const uint32_t cur_w = guest_planet_world();
    if (cur_w != 0 && cur_w != g_stored_creature_world) {
        g_stored_creature = 0;
        g_stored_creature_world = 0;
    }
}
LIFECYCLE_HOOK("species.world_change", lifecycle::kWorldChange, 0, on_world_change, false);

static void store_put(uint8_t pid)
{
    sync_store_serial();
    pstore::Store* s = store::world();
    std::string k = store::key_of(pid);
    if (!s || k.empty() || k == "host")
        return;
    if (!g_store_serial || g_store_serial != store::serial() || g_store_world != s->world)
        return;
    if (!g_row_confirmed.count(pid))
        return;
    auto it = g_rows.find(pid);
    std::vector<uint8_t> d = it == g_rows.end() || it->second.empty() ? std::vector<uint8_t>{} : encode(it->second);
    if (s->put(k, S->name_of(pid), kStoreFeature, kStoreVersion, std::move(d), store::now_unix(), true))
        g_store_puts++;
}
static void store_save(pstore::Store& s, int64_t now)
{
    if (!g_line_fix || !is_host() || &s != store::world())
        return;
    sync_store_serial();
    if (!g_store_serial || g_store_serial != store::serial() || g_store_world != s.world)
        return;
    for (uint8_t pid : g_row_confirmed) {
        std::string k = store::key_of(pid);
        if (k.empty() || k == "host")
            continue;
        auto it = g_rows.find(pid);
        std::vector<uint8_t> d =
            it == g_rows.end() || it->second.empty() ? std::vector<uint8_t>{} : encode(it->second);
        if (s.put(k, S->name_of(pid), kStoreFeature, kStoreVersion, std::move(d), now, true))
            g_store_puts++;
    }
}
static void store_adopt(const std::string&, const std::string& to)
{
    // the host's word: the stored row of `to` is offered to that player again
    if (S)
        for (auto& p : S->players())
            if (p.id != 0 && store::key_of(p.id) == to) {
                g_offered.erase(p.id);
                g_row_confirmed.erase(p.id);
                g_rows.erase(p.id);
            }
}
#ifndef SPECIES_LINE_TEST_ONLY
static bool g_store_reg = store::add({kStoreFeature, store_save, store_adopt, sync_store_serial});

static bool host_known(uint32_t shared) { return registered(shared).instance != 0; }

// BUG-1312: a guest that plays the world's own species again (its world record forgotten, "the world's own" chosen)
// sends an empty row; the host erased it and sent nothing, so the guest's own game and the other guests kept the old
// row and drew its members in its old creature while the host drew the tribe's species. On: the host sends the empty
// row to everybody once. `coop.fix species.row_cleared off`: not sent (0.7.16 before the fix).
static bool g_row_cleared_fix = true;
COOP_FIX("species.row_cleared", "BUG-1312", g_row_cleared_fix,
         "species: a guest that plays the world's own species again is drawn so on every game, its own included");
#endif // !SPECIES_LINE_TEST_ONLY
static unsigned g_rows_cleared_out;

static void host_tick()
{
    if (!is_host())
        return;
    std::set<uint8_t> here;
    for (auto& p : S->players())
        if (p.id != 0)
            here.insert(p.id);
    // a guest's stored row, once per session, as soon as the host's world (its store) is open
    // (no store after 10 s: a world without one, or no key for the player: the answer is "nothing kept")
    double now = H->time_seconds();
    sync_store_serial();
    pstore::Store* st = store::world();
    for (uint8_t pid : here) {
        if (g_offered.count(pid))
            continue;
        double& seen = g_seen_at.try_emplace(pid, now).first->second;
        std::string k = store::key_of(pid);
        if ((!st || k.empty()) && now - seen < 10.0)
            continue;
        std::vector<uint8_t> bytes;
        Row row;
        if (const pstore::Record* rec = st && !k.empty() ? st->get(k, kStoreFeature) : nullptr)
            if (rec->ver == kStoreVersion && decode(rec->data, row))
                bytes = encode(row);
        send_row(pid, kStored, pid, bytes);
        g_offered.insert(pid);
        g_stored_out++;
        H->log(M, SK_INFO, "species: player %u's stored line offered (%u bytes)", pid, (unsigned)bytes.size());
    }
    // every row as the host's game has it, to everybody, when it changed
    for (auto& [pid, row] : g_rows) {
        if (!here.count(pid))
            continue;
        std::vector<uint8_t> bytes = encode(resolved(row, host_known));
        auto it = g_row_sent.find(pid);
        if (it != g_row_sent.end() && it->second == bytes)
            continue;
        broadcast_row_ordered(kRow, pid, bytes);
        g_row_sent[pid] = bytes;
        g_rows_out++;
    }
    // BUG-1312: a row the guest emptied (it plays the world's own species again) was erased here and never sent, so
    // every other game (the owner's own included) kept the old row and drew its members in the old line
    if (g_row_cleared_fix)
        for (auto& [pid, sent] : g_row_sent) {
            if (sent.empty() || g_rows.count(pid) || !here.count(pid))
                continue;
            broadcast_row_ordered(kRow, pid, {});
            sent.clear();
            g_rows_out++;
            g_rows_cleared_out++;
        }
}
#ifndef SPECIES_LINE_TEST_ONLY

// lifecycle-exempt: sends messages (the rows and their creations to a newcomer), called by session_glue's player_join
void on_player_join(uint8_t id)
{
    if (!g_line_fix || !is_host() || id == 0)
        return;
    g_out_q.erase(id);
    // the bundles of every row first (reliable, in order), then the rows: the newcomer can resolve each key it gets
    std::set<uint32_t> sent;
    for (auto& [pid, row] : g_rows) {
        if (pid == id)
            continue;
        auto out = [&](const Ref& f) {
            auto b = f.shared ? g_bundles.find(f.shared) : g_bundles.end();
            if (b != g_bundles.end() && sent.insert(f.shared).second)
                queue_bundle(id, b->second.owner, f.shared, b->second.data);
        };
        out(row.tribe);
        out(row.civ);
        for (auto& [d, f] : row.designs)
            out(f);
        queue_row(id, kRow, pid, encode(resolved(row, host_known)));
    }
    drain_out_peer(id);
}

// the host keeps only the bundles some row names
static void host_prune()
{
    std::set<uint32_t> used;
    for (auto& [pid, row] : g_rows) {
        used.insert(row.tribe.shared);
        used.insert(row.civ.shared);
        for (auto& [d, f] : row.designs)
            used.insert(f.shared);
    }
    for (auto it = g_bundles.begin(); it != g_bundles.end();)
        it = used.count(it->first) ? std::next(it) : g_bundles.erase(it);
}

// ---- receiving ----
static void drain_rx_reg_task(void*)
{
    g_rx_reg_queued = false;
    while (!g_pending_rx_reg.empty()) {
        PendingRxReg op = std::move(g_pending_rx_reg.front());
        g_pending_rx_reg.pop_front();
        if (op.gen != g_line_gen || !g_line_fix || !S || !S->connected())
            continue;
        if (is_host() && !g_reg.count(op.shared) && g_reg_by[op.from] >= kMaxRegPerPlayer) {
            g_bundles_dropped++;
            continue;
        }
        if (should_register_shared_bundle(g_reg.count(op.shared) != 0, g_reg_failed.count(op.shared) != 0)) {
            if (is_host())
                g_reg_by[op.from]++;
            Key k = creations::line_register(op.data, op.shared, "player " + std::to_string(op.owner) + "'s line creation");
            if (k.instance) {
                g_reg[op.shared] = k;
                g_res_next = 0;
            } else {
                g_reg_failed.insert(op.shared);
            }
        }
        if (is_host() && g_reg.count(op.shared)) { // (one the host cannot build goes nowhere: its rows go out without it)
            for (auto& p : S->players())
                if (p.id != 0 && p.id != op.owner) {
                    queue_bundle(p.id, op.owner, op.shared, op.data);
                    drain_out_peer(p.id);
                }
            g_bundles[op.shared] = {op.owner, std::move(op.data)};
            unsigned mine = 0;
            for (auto& [sh, b] : g_bundles)
                mine += b.owner == op.owner;
            if (mine > kMaxDesigns + 2)
                host_prune(); // (more than a row can name: only the named ones stay)
        }
    }
}

static void take_bundle(uint8_t from, net::Reader& r)
{
    uint8_t owner = r.u8();
    uint32_t shared = r.u32(), total = r.u32(), off = r.u32();
    uint16_t n = r.u16();
    if (!r.ok() || n > r.left() || !is_shared(shared))
        return;
    if (is_host() && owner != from) { // a guest sends only its own
        g_bundles_dropped++;
        return;
    }
    if (!is_host() && from != 0)
        return;
    auto& rx = g_rx[from];
    net::Chunk got = net::chunk_add(rx, shared, total, off, r.cur(), n, kChunk, kMaxBundle);
    if (got == net::Chunk::Drop) {
        g_bundles_dropped++;
        g_rx.erase(from);
        return;
    }
    if (got == net::Chunk::Partial)
        return;
    std::vector<uint8_t> data = std::move(rx.data);
    g_rx.erase(from);
    g_bundles_in++;
    unsigned queued_from = 0;
    for (const auto& q : g_pending_rx_reg) {
        if (q.shared == shared)
            return; // already queued for outside-frame registration
        if (q.from == from)
            queued_from++;
    }
    if (is_host() && !g_reg.count(shared) && g_reg_by[from] + queued_from >= kMaxRegPerPlayer) {
        g_bundles_dropped++; // (a guest that sends more line creations than a line holds)
        return;
    }
    // CORE-10: defer creations::line_register() DBPF disk write + RegisterDatabase out of Present().
    g_pending_rx_reg.push_back({g_line_gen, from, owner, shared, std::move(data)});
    if (H && H->run_outside_frame) {
        if (!g_rx_reg_queued) {
            g_rx_reg_queued = true;
            H->run_outside_frame(drain_rx_reg_task, nullptr);
        }
    } else {
        drain_rx_reg_task(nullptr);
    }
}

#endif // !SPECIES_LINE_TEST_ONLY
static void take_row(uint8_t kind, uint8_t from, net::Reader& r)
{
    uint8_t pid = r.u8();
    uint16_t n = r.u16();
    if (!r.ok() || n > r.left())
        return;
    std::vector<uint8_t> bytes(r.cur(), r.cur() + n);
    Row row;
    if (n && !decode(bytes, row)) {
        g_rows_refused++;
        return;
    }
    if (kind == kStored) { // the host's store: ours
        if (is_host() || from != 0 || pid != S->my_id())
            return;
        const bool keep_pre_stored_edit = !g_stored_seen && g_own_local_edit_before_stored;
        g_stored_seen = true;
        g_own_local_edit_before_stored = false;
        g_own_next = 0;
        // BUG-1848 / BUG-1867: restore host-stored creature species ONLY when Guest is actually in Host's world
        // (never overwriting Guest's own Planet B on hot-join), and clear stale deferred creature when n == 0 or creature == 0.
        if (n && row.creature != 0) {
            if (in_host_planet_stage()) {
                creations::restore_world_creature(row.creature);
                g_stored_creature = 0;
                g_stored_creature_world = 0;
            } else {
                g_stored_creature = row.creature;
                g_stored_creature_world =
                    (game::mode_id() == modes::kSpace && !own_world::elsewhere() && !own_world::host_left())
                        ? guest_planet_world()
                        : 0u;
            }
        } else {
            g_stored_creature = 0;
            g_stored_creature_world = 0;
        }
        if (!keep_pre_stored_edit) {
            // BUG-2203: the host's kStored offer is authoritative for the active campaign; replace any
            // references retained from an earlier campaign (or clear them when the destination has none).
            g_own.tribe = n ? row.tribe : Ref{};
            g_own.civ = n ? row.civ : Ref{};
            g_own.designs = n ? row.designs : std::map<uint32_t, Ref>{};
            g_own_bundles.clear();
            g_own_bundles_sent.clear();
            g_own_sent.clear();
            g_own_sent_any = false;
            if (n) {
                g_stored_taken++;
                H->log(M, SK_INFO, "species: the host kept our line: taken (creature %08X, tribe %08X, civ %08X, %u designs)",
                       row.creature, row.tribe.own, row.civ.own, (unsigned)row.designs.size());
            }
        }
        publish_own_line();
        return;
    }
    if (is_host()) {
        if (pid != from || pid == 0) { // a guest names only its own row
            g_rows_refused++;
            return;
        }
        sync_store_serial();
        if (!g_offered.count(pid)) {
            // BUG-2203: ignore rows arriving before this campaign's kStored offer (e.g. in-flight from prior campaign).
            g_rows_refused++;
            return;
        }
        g_rows_in++;
        if (row.empty())
            g_rows.erase(pid);
        else
            g_rows[pid] = row;
        g_row_confirmed.insert(pid);
        store_put(pid);
        host_prune();
        g_res_next = 0;
        return;
    }
    if (from != 0 || pid == 0)
        return;
    g_rows_in++;
    if (row.empty())
        g_rows.erase(pid);
    else
        g_rows[pid] = row;
    g_res_next = 0;
    publish_own_line();
}
#ifndef SPECIES_LINE_TEST_ONLY

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type != net::MSG_SPECIES_LINE || !g_line_fix || !S)
        return;
    uint8_t kind = r.u8();
    if (!r.ok())
        return;
    if (kind == kBundle)
        take_bundle(from, r);
    else if (kind == kRow || kind == kStored)
        take_row(kind, from, r);
}

// ---- the per-frame part ----
static void resolve_tick(double now, bool force)
{
    if (!force && now < g_res_next)
        return;
    g_res_next = now + 0.25;
    std::set<uint8_t> pids;
    for (auto& [pid, r] : g_res)
        pids.insert(pid);
    for (auto& [pid, r] : g_rows)
        pids.insert(pid);
    if (S && S->connected())
        for (auto& p : S->players())
            if (p.id != 0)
                pids.insert(p.id);
    for (uint8_t pid : pids) {
        Resolved now_r = resolve(pid);
        auto it = g_res.find(pid);
        bool had = it != g_res.end();
        if (had && it->second == now_r)
            continue;
        if (!had && now_r.empty())
            continue;
        if (now_r.empty())
            g_res.erase(pid);
        else
            g_res[pid] = now_r;
        for (auto& x : now_r.k)
            if (x.instance)
                g_was.insert({x.instance, x.group});
        for (auto& [id, d] : now_r.designs)
            g_was.insert({d.instance, d.group});
        g_serial[pid]++;
        g_changes++;
        trace::line("species", "player %u's line here: creature %08X tribe %08X civ %08X, %u designs", pid,
                    now_r.k[(int)Stage::Creature].instance, now_r.k[(int)Stage::Tribe].instance,
                    now_r.k[(int)Stage::Civ].instance, (unsigned)now_r.designs.size());
        for (auto& s : subs())
            s.fn(pid);
    }
}

void tick(double now)
{
    if (!S)
        return;
    if (g_line_fix && S->connected()) {
        own_tick(now);
        host_tick();
        drain_out_q();
    }
    resolve_tick(now, false);
    publish_own_line();
}

// ---- state ----
static void session_reset()
{
    ++g_line_gen;
    g_pending_rx_reg.clear();
    g_rows.clear();
    g_reg.clear();
    g_own = Row{};
    g_own_bundles.clear();
    g_stored_seen = false;
    g_own_local_edit_before_stored = false;
    g_stored_creature = 0;
    g_stored_creature_world = 0;
    g_own_sent.clear();
    g_own_sent_any = false;
    g_own_bundles_sent.clear();
    g_own_next = 0;
    g_bundles.clear();
    g_row_sent.clear();
    g_offered.clear();
    g_row_confirmed.clear();
    g_store_serial = 0;
    g_store_world.clear();
    g_rx.clear();
    g_reg_by.clear();
    g_seen_at.clear();
    g_reg_failed.clear();
    g_out_q.clear();
    g_res_next = 0; // (g_res stays: the next tick sees every line go and tells the packages)
    g_last_own_line_snap = {};
    creations::set_own_line_snapshot({});
}
SESSION_STATE("species.line", nullptr, session_reset, []() -> size_t {
    return g_rows.size() + g_reg.size() + g_reg_failed.size() + g_own_bundles.size() + g_bundles.size() +
           g_offered.size() + g_row_confirmed.size() + g_rx.size() + g_out_q.size() + g_pending_rx_reg.size() +
           (g_own.empty() ? 0 : 1) + (g_stored_creature ? 1 : 0);
});
PLAYER_STATE("species.line", [](uint8_t id) {
        g_rows.erase(id);
        g_row_sent.erase(id);
        g_offered.erase(id);
        g_row_confirmed.erase(id);
        g_rx.erase(id);
        g_reg_by.erase(id);
        g_seen_at.erase(id);
        g_out_q.erase(id);
        for (auto it = g_pending_rx_reg.begin(); it != g_pending_rx_reg.end();)
            it = (it->from == id || it->owner == id) ? g_pending_rx_reg.erase(it) : std::next(it);
        host_prune();
        g_res_next = 0;
    },
    [](uint8_t id) -> size_t { return g_rows.count(id) + g_row_sent.count(id) + g_offered.count(id) + g_row_confirmed.count(id); });

// ---- the console ----
static std::string row_text(const Row& r)
{
    std::string s = "creature=" + hx(r.creature);
    auto ref = [&](const char* n, const Ref& f) {
        if (f.set())
            s += std::string(" ") + n + "=" + hx(f.own) + "/" + hx(f.type) + " shared=" + hx(f.shared) +
                 " made_for=" + hx(f.made_for);
    };
    ref("tribe", r.tribe);
    ref("civ", r.civ);
    for (auto& [id, f] : r.designs)
        s += " design " + hx(id) + "=" + hx(f.own) + " shared=" + hx(f.shared);
    return s;
}

std::string status()
{
    std::string s;
    char b[400];
    snprintf(b, sizeof b, "species line: fix=%d mode=%s role=%s rows=%u registered=%u failed=%u cleared_out=%u "
             "row_cleared=%d\n", (int)g_line_fix,
             own_mode() ? "own" : "host", !S ? "none" : is_host() ? "host" : is_guest() ? "guest" : "none",
             (unsigned)g_rows.size(), (unsigned)g_reg.size(), (unsigned)g_reg_failed.size(), g_rows_cleared_out,
             (int)g_row_cleared_fix);
    s += b;
    std::set<uint8_t> pids;
    for (auto& [pid, r] : g_rows)
        pids.insert(pid);
    for (auto& [pid, r] : g_res)
        pids.insert(pid);
    if (S)
        for (auto& p : S->players())
            if (p.id != 0)
                pids.insert(p.id);
    for (uint8_t pid : pids) {
        snprintf(b, sizeof b, "player %u '%s': serial=%u", pid, S ? S->name_of(pid).c_str() : "?", serial(pid));
        s += b;
        for (int st = 0; st < (int)Stage::Count; st++) {
            Key k = key(pid, (Stage)st);
            snprintf(b, sizeof b, " %s=%08X%s", stage_name((Stage)st), k.instance,
                     k.instance ? (creations::key_known(k) ? "" : "(unknown!)") : "");
            s += b;
        }
        for (uint32_t id : design_ids(pid)) {
            snprintf(b, sizeof b, " design %08X=%08X", id, design(pid, id).instance);
            s += b;
        }
        s += "\n";
        auto it = g_rows.find(pid);
        if (it != g_rows.end())
            s += "  row: " + row_text(it->second) + "\n";
    }
    if (is_guest()) {
        s += "own: " + row_text(g_own) + (g_stored_seen ? "" : " (waiting for the host's answer)") + "\n";
        snprintf(b, sizeof b, "own keys: creature=%08X tribe=%08X civ=%08X\n", own_key(Stage::Creature).instance,
                 own_key(Stage::Tribe).instance, own_key(Stage::Civ).instance);
        s += b;
    }
    snprintf(b, sizeof b,
             "counters: rows in=%u out=%u refused=%u bundles in=%u out=%u dropped=%u stored out=%u taken=%u "
             "changes=%u store_puts=%u sets=%u refused=%u\n",
             g_rows_in, g_rows_out, g_rows_refused, g_bundles_in, g_bundles_out, g_bundles_dropped, g_stored_out,
             g_stored_taken, g_changes, g_store_puts, g_sets, g_sets_refused);
    s += b;
    snprintf(b, sizeof b, "saves: line keys known=%u rekeyed=%u unmapped=%u (BUG-1315)\n", (unsigned)g_was.size(),
             g_save_rekeyed, g_save_unmapped);
    s += b;
    s += creations::line_status();
    return s;
}

std::string trace_line()
{
    std::string s;
    char b[160];
    snprintf(b, sizeof b, "mode=%s rows=%u registered=%u", own_mode() ? "own" : "host", (unsigned)g_rows.size(),
             (unsigned)g_reg.size());
    s = b;
    for (auto& [pid, r] : g_res) {
        snprintf(b, sizeof b, "; p%u creature %08X tribe %08X civ %08X designs %u", pid, r.k[1].instance,
                 r.k[2].instance, r.k[3].instance, (unsigned)r.designs.size());
        s += b;
    }
    return s;
}

static bool parse_stage(const char* a, Stage& s)
{
    for (int i = 0; i < (int)Stage::Count; i++)
        if (!strcmp(a, stage_name((Stage)i))) {
            s = (Stage)i;
            return true;
        }
    return false;
}

// coop.species test tribe|civ next|none|<instance>: one of our own creatures (My Creations): "next" the first that is
// not our creature (the lab's outfit stand-in); coop.species test design <id> <instance>|none
static Key own_creation(const char* arg, bool& none)
{
    none = !strcmp(arg, "none");
    if (none)
        return {};
    auto opts = creations::options(creations::kCreature);
    creations::Key cur = creations::mine(creations::kCreature).key;
    if (!strcmp(arg, "next")) {
        for (auto& o : opts)
            if (!(o.key == cur))
                return o.key;
        for (auto& o : opts) // one own creature only: itself (its copy under the line's shared key)
            return o.key;
        return {};
    }
    uint32_t inst = (uint32_t)strtoul(arg, nullptr, 16);
    for (auto& o : opts)
        if (o.key.instance == inst)
            return o.key;
    return {};
}

static int command(void*, int argc, const char* const* argv, SkOut* out)
{
    std::vector<std::string> a(argv + 1, argv + argc);
    if (a.empty() || a[0] == "status") {
        H->out_printf(out, "%s", status().c_str());
        return 0;
    }
    if (a[0] == "key" && a.size() >= 3) { // coop.species key <player> <stage>: the key and the model the game has for it
        Stage st;
        if (!parse_stage(a[2].c_str(), st)) {
            H->out_printf(out, "stages: cell creature tribe civ\n");
            return 1;
        }
        Key k = key((uint8_t)atoi(a[1].c_str()), st);
        H->out_printf(out, "key=%08X/%08X/%08X known=%d model=%s\n", k.instance, k.type, k.group,
                      k.instance ? (int)creations::key_known(k) : 0,
                      k.instance ? creations::model_hash(k).c_str() : "none");
        return 0;
    }
    if (a[0] == "own" && a.size() >= 2) { // coop.species own <stage>: our own key and its model (the owner's side)
        Stage st;
        if (!parse_stage(a[1].c_str(), st)) {
            H->out_printf(out, "stages: cell creature tribe civ\n");
            return 1;
        }
        Key k = own_key(st);
        H->out_printf(out, "own=%08X/%08X/%08X model=%s\n", k.instance, k.type, k.group,
                      k.instance ? creations::model_hash(k).c_str() : "none");
        return 0;
    }
    if (a[0] == "test" && a.size() >= 3 && (a[1] == "tribe" || a[1] == "civ")) {
        bool none = false;
        Key k = own_creation(a[2].c_str(), none);
        if (!k.instance && !none) {
            H->out_printf(out, "no such own creature (next: needs two own creatures in My Creations)\n");
            return 1;
        }
        bool ok = a[1] == "tribe" ? set_tribe_outfit(k) : set_civ_outfit(k);
        H->out_printf(out, "%s %s outfit %08X\n", ok ? "set" : "refused", a[1].c_str(), k.instance);
        return ok ? 0 : 1;
    }
    if (a[0] == "test" && a.size() >= 4 && a[1] == "design") {
        uint32_t id = (uint32_t)strtoul(a[2].c_str(), nullptr, 16);
        bool none = false;
        Key k = own_creation(a[3].c_str(), none); // (the lab's stand-in: an own creature under a design id)
        if (!k.instance && !none) {
            H->out_printf(out, "no such own creature\n");
            return 1;
        }
        bool ok = set_design(id, k);
        H->out_printf(out, "%s design %08X = %08X\n", ok ? "set" : "refused", id, k.instance);
        return ok ? 0 : 1;
    }
    H->out_printf(out, "usage: coop.species [status | key <player> <stage> | own <stage> | test tribe|civ "
                       "next|none|<instance> | test design <id> next|none|<instance>]\n");
    return 1;
}

void init(const SkHost* host, SkMod* mod, net::Session* sess)
{
    H = host;
    M = mod;
    S = sess;
    H->command_add(M, "coop.species",
                   "coop.species [status | key <player> <stage> | own <stage> | test ...] - every player's own species "
                   "line per stage (WP-0, BUG-1270)",
                   command, nullptr, SK_CMD_MAIN_THREAD);
    savestrip::add_save_game_hooks(save_game_keys_before, save_game_keys_after);
    savestrip::add_save_hooks(save_ser_keys_start, save_ser_keys_end);
    savestrip::add_key_filter(save_key_filter); // BUG-1315: no key of a line in a save
}

} // namespace species
#endif // !SPECIES_LINE_TEST_ONLY
