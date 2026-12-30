// Own progress in the Cell and Creature stages (own_progress.h, BUG-1469; idea from PR #209 by IltonBJSilva).
#ifndef OWN_PROGRESS_STORE_ONLY
#include "own_progress.h"

#include <windows.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <vector>

#include "cellsync.h"
#include "creature_rivals.h"
#include "fixes.h"
#include "game.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/protocol.h"
#include "own_world.h"
#include "revive_logic.h"
#include "rivals.h"
#include "settings.h"
#include "sporekit_game.hpp"
#include "store.h"
#include "world.h"

namespace own_progress {

static const SkHost* H;
static SkMod* M;
static Ctx C;

// `coop.fix core.own_progress off`: all.shared_dna 2 is read as 0 (own wallet, 0.7.16.1 exactly)
static bool g_fix = true;
COOP_FIX("core.own_progress", "BUG-1469", g_fix,
         "cell, creature: all.shared_dna 2 (own progress): every player's own DNA and evolution bar, the stage moves on when every bar is full; off: value 2 plays as own wallet");
// where the Cell gate sits: before the game's end sequence (History closes, the pool stays drawn) or, off, at the switch
// after it (the white end picture stays until the stage moves on: PR #209's BUG-9266, our BUG-1269's class)
static bool g_end_click_fix = true;
COOP_FIX("cell.end_click", "BUG-1469", g_end_click_fix,
         "cell, own progress: a click on History's check that must wait for the partners' bars is kept before the game's end sequence (no white screen)");
// Cell levels together (PR #209's BUG-9287): the one pool is populated at the host's level
static bool g_level_fix = true;
COOP_FIX("cell.level_together", "BUG-1469", g_level_fix,
         "cell, own progress: nobody grows a Cell level alone: an own meal over the next level line waits (banked) until every partner reached it");
// a guest's own values back after a load of the host's world (the copy holds the host's)
static bool g_restore_fix = true;
COOP_FIX("core.progress_restore", "BUG-1469", g_restore_fix,
         "cell, creature, own progress: a guest gets its own DNA, bar, food and brain level back after a join, rejoin or reload of the host's world (off: it keeps the host's)");

static bool is_host() { return C.sess && C.sess->role() == net::Role::Host && C.sess->connected(); }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }
static void feed(const std::string& s)
{
    if (C.feed)
        C.feed(s);
}
static std::string name_of(uint8_t id)
{
    std::string n = C.sess ? C.sess->name_of(id) : std::string();
    return n.empty() ? "player " + std::to_string(id) : n;
}
static uint32_t world_now() { return C.world ? C.world() : modes::current_world(); }

// the setting asks for own progress on this machine (a guest: the host's table)
static bool wanted()
{
    return g_fix && settings::get(settings::kSharedDna) == kOwnProgress && !(C.host_creature_mode && C.host_creature_mode());
}

// ---- host: the start and the old peers
static bool g_decided, g_effective; // value 2 decided for this world / played
static std::vector<uint8_t> g_join_check; // late joiners to check
static unsigned g_refused_starts, g_kicked;
static bool peer_reads_id(uint8_t id, bool* known = nullptr)
{
    bool has = false;
    std::vector<net::FamilyRev> f;
    bool k = C.sess && C.sess->peer_families(id, has, f);
    if (known)
        *known = k;
    return k && peer_reads(f, has);
}

// ---- guest: the host's word
static bool g_host_active;  // the host's last table said own progress is played
static std::vector<Player> g_table;
static double g_table_got = -100;

bool active()
{
    if (creature_rivals::use_own_progress() || cellsync::rivals_active())
        return true; // WP-R3 (BUG-1547) / BUG-1679 (#3): Creature & Cell Rivals keep each player's own progress
    if (!C.sess || !C.sess->connected() || !wanted())
        return false;
    if (C.sess->role() == net::Role::Host)
        return g_decided && g_effective;
    bool has = false;
    std::vector<net::FamilyRev> f;
    return g_host_active && C.sess->host_families(has, f) && peer_reads(f, has);
}

int dna_mode()
{
    int v = mode_of(settings::get(settings::kSharedDna), g_fix);
    if (v == kOwnProgress && !active())
        return kOwnWallet; // refused (an older peer) or not decided yet: the 0.7.16 default
    return v;
}

bool end_click_fix() { return g_end_click_fix; }

bool local_values(Values& out)
{
    const uint32_t m = game::mode_id();
    Values v;
    v.mode = m;
    if (m == modes::kCell) {
        int food = 0, spent = 0;
        if (!cellsync::food_total(food) || !cellsync::spent_dna(spent))
            return false;
        v.food = food;
        v.spent = spent;
    } else if (m == modes::kCreature) {
        if (!game::avatar())
            return false;
        v.dna = game::dna();
        v.bar = game::evolution_bar();
        int lv = game::brain_level();
        if (!std::isfinite(v.bar) || lv < 0)
            return false;
        v.level = (uint8_t)std::min(lv, 16);
    } else
        return false;
    out = v;
    return true;
}

// ---- host: every guest's values (live: this session; recs: the world's, in the store)
struct Live {
    Values v;
    bool reported = false;
};
struct LeftFood {
    int32_t food = 0;
    double left_at = 0;
};
static constexpr double kLeftFoodTimeout = 90.0; // BUG-1682 (#1): expire disconnected Guest cap hold after 90 s
static std::map<uint8_t, Live> g_live;
static std::map<std::string, Record> g_recs; // stable key (or "id:N" without one: memory only) -> record
static std::map<uint8_t, LeftFood> g_left_food; // Cell: guests that left this session (expires after 90 s)
static uint32_t g_store_serial;
static EndGate g_gate;
static TableThrottle g_table_throttle;
static std::vector<uint8_t> g_table_last;

// Host-side per-player debt monotonicity & anti-spoof guard (prevents stale in-flight kDebtSet from wiping fresh
// charge_debt() and bounds debt reductions to observed DNA earned in Creature stage).
struct DebtGuard {
    uint32_t gen = 0;            // bumped on every Host charge_debt / kAsk kDebtSet (echoed by 0.8.10+ guests)
    double charged_at = -1e9;    // Host time of last charge_debt (grace window for legacy 0.8.6..0.8.9.1 peers)
    float last_bar = 0.f;        // last observed Creature evolution_bar from kReport
    bool has_bar = false;
    float paid_budget = 0.f;     // cumulative recent DNA gains eligible to pay down current debt
    float pending_target = 0.f;  // legacy guest kDebtSet waiting for same-frame kReport
    double pending_until = -1e9;
    uint32_t world = 0;
};
static std::map<std::string, DebtGuard> g_debt_guard;

// ---- guest
static uint32_t g_synced_mode, g_synced_epoch, g_synced_world; // the copy our values went back into
static bool g_synced;
static double g_ask_at = -100, g_report_at = -100, g_stage_since = -1, g_wait_told_at = -100;
static Values g_last_report;
static GuestGains g_guest_gains;
static double g_awaiting_debt_since = 0.0;
// WP-R1 (BUG-1472): the revive's progress debt of this guest (the host's word: kDebt), reported back when gains pay it
static float g_debt, g_debt_reported;
static uint32_t g_debt_gen = 0;
static double g_debt_report_at = -100;
static unsigned g_debt_paid_n, g_debt_in, g_debt_out;
static float g_debt_paid;

// ---- both: the notices, the bank
static bool g_was_full, g_was_all;
static double g_remind_at;
static uint32_t g_notice_mode;
static int g_bank;
static double g_level_told_at = -1e9;
static int g_level_told = -1;

// ---- tests (coop.progress)
static unsigned g_asks, g_sets, g_applied, g_reports_in, g_reports_out, g_gains_out, g_gains_in, g_holds, g_forced,
    g_resumes, g_tables_in, g_full_notices, g_all_notices, g_waits_told, g_loaded, g_saved, g_clipped, g_released;

static uintptr_t a_PosseGet, a_StrategyGet, a_CalcNormScale, a_SetPartVisible, a_UpdateScale;

static uintptr_t resolve_ep1_bytes(uint32_t va, const uint8_t* sig, size_t n)
{
    if (!H || !H->rebase)
        return 0;
    uintptr_t p = H->rebase(va);
    if (!p || !skg::readable((const void*)p, n))
        return 0;
    return std::memcmp((const void*)p, sig, n) == 0 ? p : 0;
}

void init(const SkHost* host, SkMod* mod, const Ctx& ctx)
{
    H = host;
    M = mod;
    C = ctx;
    a_PosseGet = H ? H->sym("SporeCoop::cPosseSimulator_Get") : 0;
    a_StrategyGet = H ? H->sym("App::cCreatureModeStrategy::Get") : 0;
    a_CalcNormScale = H ? H->sym("Simulator::cCreatureGameData::CalculateAvatarNormalizingScale") : 0;
    static const uint8_t kSigSetPartVis[] = {0x8B, 0x49, 0x58, 0x85, 0xC9, 0x74, 0x36, 0x56, 0x8B, 0x74, 0x24, 0x08};
    a_SetPartVisible = resolve_ep1_bytes(0x00D2B6E0u, kSigSetPartVis, sizeof kSigSetPartVis);
    static const uint8_t kSigUpdateScale[] = {0x56, 0x8B, 0xF1, 0xE8, 0xC8, 0x16, 0xF3, 0xFF, 0x6A, 0x01, 0x56, 0x8B};
    a_UpdateScale = resolve_ep1_bytes(0x00C0BD40u, kSigUpdateScale, sizeof kSigUpdateScale);
}

static std::string key_of(uint8_t id)
{
    std::string k = store::key_of(id);
    return k.empty() ? "id:" + std::to_string(id) : k;
}

// ---- the players' table (who is full): the players of the host's world
static std::vector<Player> players_now()
{
    std::vector<Player> out;
    Values me;
    const bool have = local_values(me);
    const uint8_t my = C.sess ? C.sess->my_id() : 0;
    auto mine = [&](Player& x) {
        x.known = have;
        x.mode = have ? me.mode : 0;
        x.full = have && full(me);
        x.pct = have ? percent(me) : 0;
        x.food = have ? me.food : 0;
    };
    if (C.sess && C.sess->role() == net::Role::Host) {
        for (const auto& p : C.sess->players()) {
            if (p.id != my && own_world::peer_elsewhere(p.id))
                continue; // another world: not waited for (it ignores the host's votes too, BUG-0801)
            Player x;
            x.id = p.id;
            x.name = p.name;
            if (p.id == my)
                mine(x);
            else if (auto it = g_live.find(p.id); it != g_live.end() && it->second.reported) {
                const Values& v = it->second.v;
                x.known = true;
                x.mode = v.mode;
                x.full = full(v);
                x.pct = percent(v);
                x.food = v.food;
            }
            out.push_back(x);
        }
        return out;
    }
    for (const auto& p : g_table) {
        Player x = p;
        x.name = name_of(p.id);
        if (p.id == my) {
            mine(x);
            x.known = x.known && g_synced;
        }
        out.push_back(x);
    }
    return out;
}

static uint32_t stage_now()
{
    uint32_t m = game::mode_id();
    return is_stage(m) ? m : 0;
}

bool all_full(std::string* waiting)
{
    const uint32_t m = stage_now();
    if (waiting)
        *waiting = "";
    if (!active() || !m)
        return false;
    if (is_guest() && H->time_seconds() - g_table_got > 5) {
        if (waiting)
            *waiting = "the host's table (not known yet)";
        return false;
    }
    return own_progress::all_full(players_now(), m, C.sess->my_id(), waiting);
}
#endif // OWN_PROGRESS_STORE_ONLY

static std::string g_recs_store_world;
static uint32_t g_world_gen = 1;
static uint32_t g_bound_world_gen = 0;
static std::map<std::string, uint32_t> g_provisional_gen;
static std::set<std::string> g_recs_dirty; // BUG-2170: keys mutated in memory since load (separates activity from collection)

// BUG-2227: merge a verified current-world provisional record with a previously saved record on disk.
// Live current-world values take precedence over older disk values; when merging at the first bind of a
// world generation, pre-existing disk debt is preserved alongside any provisional revive charges.
static Record merge_provisional_record(const Record& disk, const Record& prov, bool add_disk_debt)
{
    const bool same_world = !prov.world || !disk.world || disk.world == prov.world;
    if (sane(prov.v)) {
        Record out = prov;
        if (add_disk_debt && same_world && disk.debt > 0.f)
            out.debt = std::min(revive::kMaxDebt, disk.debt + prov.debt);
        return out;
    }
    if (sane(disk.v) && same_world) {
        Record out = disk;
        if (add_disk_debt)
            out.debt = std::min(revive::kMaxDebt, disk.debt + prov.debt);
        else if (prov.debt > 0.f)
            out.debt = prov.debt;
        return out;
    }
    return prov;
}

static void reset_world_store_binding()
{
    if (++g_world_gen == 0)
        g_world_gen = 1;
    g_provisional_gen.clear();
}

static void reset_session_store_binding()
{
    g_recs.clear();
    g_provisional_gen.clear();
    g_recs_dirty.clear();
    g_recs_store_world.clear();
    g_store_serial = 0;
    g_bound_world_gen = 0;
    if (++g_world_gen == 0)
        g_world_gen = 1;
}

static void note_record_mutation(const std::string& key)
{
    g_recs_dirty.insert(key);
    if (!store::world())
        g_provisional_gen[key] = g_world_gen;
}

// ---- host: the store record `progress` (docs/01-architecture.md#arch-player-store)
static void recs_load()
{
    pstore::Store* s = store::world();
    uint32_t ser = store::serial();
    if (!s || ser == g_store_serial)
        return;
    const std::string cur_world_name = store::world_name();
    if (cur_world_name.empty())
        return;
    const uint32_t cur_w = world_now();
    const bool same_slot = !g_recs_store_world.empty() && cur_world_name == g_recs_store_world;
    const bool same_gen = (g_bound_world_gen == g_world_gen);
    const bool allow_provisional = same_slot || !same_gen;
    const bool first_bind_of_gen = !same_slot || !same_gen;

    std::map<std::string, Record> next;
    std::set<std::string> merged_prov;
    std::set<std::string> next_dirty;
    if (same_slot && same_gen) {
        // Same slot reopened within the same live world generation: keep players mutated since the last save.
        for (const auto& [k, r] : g_recs)
            if (!s->get(k, pstore::kRecProgress) && g_recs_dirty.count(k)) {
                next[k] = r;
                next_dirty.insert(k);
            }
    }
    if (allow_provisional) {
        for (const auto& [k, gen] : g_provisional_gen) {
            if (gen != g_world_gen)
                continue;
            auto it = g_recs.find(k);
            if (it == g_recs.end())
                continue;
            Record r = it->second;
            if (cur_w && r.world && r.world != cur_w)
                continue;
            if (!r.world && cur_w)
                r.world = cur_w;
            next[k] = r;
            merged_prov.insert(k);
            next_dirty.insert(k);
        }
    }
    if (!same_slot) {
        for (auto it = g_debt_guard.begin(); it != g_debt_guard.end();)
            it = merged_prov.count(it->first) ? std::next(it) : g_debt_guard.erase(it);
    }

    int n = 0;
    for (const auto& [k, p] : s->players) {
        const pstore::Record* r = s->get(k, pstore::kRecProgress);
        Record x;
        if (r && r->ver == kStoreVersion && decode(r->data, x)) {
            if (merged_prov.count(k))
                next[k] = merge_provisional_record(x, next[k], first_bind_of_gen);
            else
                next[k] = x;
            n++;
        }
    }
    g_recs = std::move(next);
    g_recs_dirty = std::move(next_dirty);
    g_provisional_gen.clear();
    g_recs_store_world = cur_world_name;
    g_bound_world_gen = g_world_gen;
    g_store_serial = ser;
    g_loaded += n;
    if (n && H && M)
        H->log(M, SK_INFO, "own progress: %d player record(s) read from the store of %s", n, cur_world_name.c_str());
}
static void sync_store_before_mutation()
{
    if (store::world() && store::serial() != g_store_serial)
        recs_load();
}
static void recs_save(pstore::Store& s, int64_t now)
{
    if (!C.sess || C.sess->role() != net::Role::Host)
        return;
    if (&s != store::world() || !g_store_serial || g_store_serial != store::serial() ||
        g_recs_store_world.empty() || g_recs_store_world != s.world)
        return;
    const uint32_t cur_w = world_now();

    // BUG-2170: separate live session activity and protection from collection writes, skip untouched
    // offline rows, and stage all writes before pruning once at capacity.
    std::map<std::string, std::string> connected;
    for (const auto& p : C.sess->players()) {
        std::string pk = store::key_of(p.id);
        if (pstore::key_ok(pk))
            connected[pk] = p.name;
    }

    pstore::Store::CollectScope scope(s);
    for (const auto& [pk, pname] : connected) {
        (void)pname;
        s.protect_player(pk);
    }

    for (auto& [k, r] : g_recs) {
        if (!sane(r.v) || (k.rfind("s:", 0) != 0 && k != "host"))
            continue; // no stable key: memory only (the host's own record holds its revive debt, WP-R1)
        if (cur_w && r.world != cur_w)
            continue;
        const auto cit = connected.find(k);
        const bool is_connected = cit != connected.end();
        const std::string name = (is_connected && k != "host") ? cit->second : std::string();
        if (!g_recs_dirty.count(k) && (!is_connected || s.get(k, pstore::kRecProgress) != nullptr)) {
            if (is_connected)
                s.touch(k, name, now);
            continue;
        }
        std::vector<uint8_t> encoded = encode(r);
        if (const pstore::Record* cur_rec = s.get(k, pstore::kRecProgress);
            cur_rec && cur_rec->ver == kStoreVersion && cur_rec->data == encoded) {
            if (is_connected)
                s.touch(k, name, now);
            continue;
        }
        if (!is_connected && s.was_pruned(k))
            continue;
        if (s.put_checked(k, name, pstore::kRecProgress, kStoreVersion, std::move(encoded), now, false, true) ==
            pstore::Store::PutStatus::Changed)
            g_saved++;
        if (is_connected)
            s.touch(k, name, now);
    }
}
static void recs_adopt(const std::string& from, const std::string& to)
{
    auto it = g_recs.find(from);
    if (it != g_recs.end() && from != to) {
        g_recs[to] = it->second;
        g_recs.erase(it);
        g_recs_dirty.erase(from);
        g_recs_dirty.insert(to);
    }
    auto pit = g_provisional_gen.find(from);
    if (pit != g_provisional_gen.end() && from != to) {
        g_provisional_gen[to] = pit->second;
        g_provisional_gen.erase(pit);
    }
    auto git = g_debt_guard.find(from);
    if (git != g_debt_guard.end() && from != to) {
        g_debt_guard[to] = git->second;
        g_debt_guard.erase(git);
    }
}
#ifndef OWN_PROGRESS_STORE_ONLY
static bool g_store_reg = store::add({pstore::kRecProgress, recs_save, recs_adopt, recs_load});
#endif

static void host_record(uint8_t player, const Values& v)
{
    sync_store_before_mutation();
    const std::string pkey = key_of(player);
    Record& r = g_recs[pkey];
    const uint32_t w = world_now();
    if (!w && r.world)
        return; // Keep the known record intact until the next world has an identity.
    r.bind_world(w);
    r.v = v; // (the debt column stays within the same world: WP-R1)
    note_record_mutation(pkey);
}
static bool apply_debt_charge(Record& r, const std::string& pkey, float amount)
{
    r.bind_world(world_now());
    const bool had_debt = r.debt > 0.f;
    r.debt = std::min(revive::kMaxDebt, r.debt + amount);
    note_record_mutation(pkey);
    return had_debt;
}
#ifndef OWN_PROGRESS_STORE_ONLY

// ---- WP-R1 (BUG-1472): the revive's progress debt
static const char* kHostKey = "host"; // store::key_of(0) (store.h): the host's own record
static DebtGuard& debt_guard_for(const std::string& k)
{
    DebtGuard& dg = g_debt_guard[k];
    const uint32_t w = world_now();
    if (w != 0 && dg.world != 0 && dg.world != w)
        dg = DebtGuard{};
    if (w != 0)
        dg.world = w;
    return dg;
}
static void apply_guest_debt_reduction(const std::string& pkey, Record& r, DebtGuard& dg, float target_debt)
{
    if (!(r.debt > 0.f) || target_debt >= r.debt)
        return;
    if (!(dg.paid_budget > 0.f))
        return;
    const float want_dec = r.debt - target_debt;
    const float allow = std::min(want_dec, dg.paid_budget + 0.5f);
    if (!(allow > 0.f))
        return;
    dg.paid_budget = std::max(0.f, dg.paid_budget - std::min(want_dec, dg.paid_budget));
    r.debt = std::max(0.f, r.debt - allow);
    if (r.debt < 0.01f) {
        r.debt = 0.f;
        dg.paid_budget = 0.f;
    }
    note_record_mutation(pkey);
}
static void send_debt(uint8_t to, uint8_t op, float amount, uint32_t gen = 0)
{
    net::Writer w;
    w.u8(kDebt);
    w.u8(op);
    w.f32(amount);
    if (gen != 0)
        w.u32(gen); // optional trailing debt generation (backward-compatible with 0.8.6..0.8.9.1)
    C.sess->send_reliable_to(to, net::MSG_PROGRESS, w);
    g_debt_out++;
}
static Record& host_own_record()
{
    sync_store_before_mutation();
    Record& r = g_recs[kHostKey];
    Values v;
    if (local_values(v) && sane(v)) { // (a record that is not a stage's own values does not decode: never written)
        const uint32_t w = world_now();
        if (!w && r.world)
            return r;
        r.bind_world(w);
        r.v = v;
        note_record_mutation(kHostKey);
    }
    return r;
}
float local_debt()
{
    if (C.sess && C.sess->role() == net::Role::Host) {
        auto it = g_recs.find(kHostKey);
        return it == g_recs.end() || it->second.world != world_now() ? 0.f : it->second.debt;
    }
    return g_debt;
}
float pay_debt(float gain)
{
    if (!(gain > 0) || !C.sess || !C.sess->connected() || !active() || game::mode_id() != modes::kCreature ||
        (is_guest() && own_world::elsewhere()))
        return gain;
    float* d = nullptr;
    if (C.sess->role() == net::Role::Host) {
        auto it = g_recs.find(kHostKey);
        if (it == g_recs.end() || it->second.world != world_now() || !(it->second.debt > 0))
            return gain;
        d = &host_own_record().debt;
    } else {
        if (!(g_debt > 0))
            return gain;
        d = &g_debt;
    }
    const float before = *d;
    const float left = revive::pay_from_gain(*d, gain);
    if (C.sess->role() == net::Role::Host && *d != before)
        note_record_mutation(kHostKey);
    g_debt_paid += before - *d;
    g_debt_paid_n++;
    H->log(M, SK_INFO, "own progress: %.0f of a gain of %.0f pays the revive's debt (%.0f -> %.0f)", before - *d, gain,
           before, *d);
    if (*d <= 0)
        feed(i18n::tr("Your revive debt is paid: your gains count in full again"));
    return left;
}
void charge_debt(uint8_t player, float amount)
{
    if (!is_host() || !(amount > 0) || !revive::sane_debt(amount))
        return;
    sync_store_before_mutation();
    const uint8_t me = C.sess->my_id();
    const std::string pkey = player == me ? std::string(kHostKey) : key_of(player);
    Record& r = player == me ? host_own_record() : g_recs[pkey];
    const bool had_debt = apply_debt_charge(r, pkey, amount);
    if (player != me) {
        DebtGuard& dg = debt_guard_for(pkey);
        dg.gen++;
        if (dg.gen == 0)
            dg.gen = 1;
        dg.charged_at = H ? H->time_seconds() : 0.0;
        dg.pending_until = -1e9;
        if (!had_debt)
            dg.paid_budget = 0.f;
        if (!dg.has_bar) {
            if (auto lit = g_live.find(player); lit != g_live.end() && lit->second.reported &&
                lit->second.v.mode == modes::kCreature) {
                dg.last_bar = lit->second.v.bar;
                dg.has_bar = true;
            }
        }
        send_debt(player, kDebtAdd, amount, dg.gen);
    }
    H->log(M, SK_INFO, "own progress: %s owes %.0f DNA of its next gains (the revive's price; %.0f in all)",
           name_of(player).c_str(), amount, r.debt);
}
// BUG-1922: the live report is gone on leave, but the world record still owns both DNA and debt.
float charge_departed_debt(const std::string& key, uint32_t world)
{
    auto it = g_recs.find(key);
    if (it == g_recs.end() || it->second.world != world || it->second.v.mode != kCreature)
        return 0;
    Record& r = it->second;
    const float fee = revive::dna_cost(r.v.dna);
    r.debt = std::min(revive::kMaxDebt, r.debt + fee);
    note_record_mutation(key);
    return fee;
}

bool live_dna(uint8_t player, float& dna)
{
    auto it = g_live.find(player);
    if (it == g_live.end() || !it->second.reported || it->second.v.mode != modes::kCreature)
        return false;
    dna = it->second.v.dna;
    return true;
}

static void send_table(double now)
{
    net::Writer w;
    write_table(w, g_effective, players_now());
    if (!g_table_throttle.send(now, g_effective, w.data == g_table_last))
        return;
    g_table_last = w.data;
    for (const auto& p : C.sess->players())
        if (p.id != C.sess->my_id())
            C.sess->send_reliable_to(p.id, net::MSG_PROGRESS, w);
}

static void host_start_tick()
{
    const bool want = wanted() && settings::started();
    if (!want) {
        const bool was = g_decided && g_effective;
        g_decided = g_effective = false;
        if (was && C.sess->connected())
            send_table(H->time_seconds()); // the guests hear "not played" at once (the setting or the world changed)
        g_gate = {};
        return;
    }
    if (g_decided)
        return;
    std::vector<std::string> old;
    for (const auto& p : C.sess->players())
        if (p.id != C.sess->my_id() && !peer_reads_id(p.id))
            old.push_back(p.name.empty() ? "player " + std::to_string(p.id) : p.name);
    Start s = decide_start(true, old);
    g_decided = true;
    g_effective = s.active;
    g_join_check.clear();
    if (!s.notice.empty()) {
        g_refused_starts++;
        feed(s.notice);
        H->log(M, SK_WARN, "own progress: %s", s.notice.c_str());
    } else
        H->log(M, SK_INFO, "own progress: played in this world (all.shared_dna 2)");
}

static void host_join_tick()
{
    if (!g_effective || g_join_check.empty())
        return;
    std::vector<uint8_t> keep;
    for (uint8_t id : g_join_check) {
        bool known = false;
        bool reads = peer_reads_id(id, &known);
        if (!known)
            continue; // gone meanwhile
        if (reads)
            continue;
        std::string n = name_of(id);
        if (C.sess->kick(id, update_text())) {
            g_kicked++;
            feed(n + i18n::tr(" was not let in: its SporeCoop is older and does not play own progress (it was told to update)"));
            H->log(M, SK_WARN, "own progress: %s (an older mod) was not let in", n.c_str());
        }
    }
    g_join_check = keep;
}

static void host_tick(double now)
{
    host_start_tick();
    recs_load();
    if (!g_decided)
        return;
    host_join_tick();
    send_table(now);
    if (!g_effective)
        return;
    // the kept click runs once every bar is full (outside the frame, as the vote's action runs it)
    if (g_gate.pending && game::mode_id() == modes::kCell && !(C.vote_active && C.vote_active()) && all_full()) {
        g_gate.pending = false;
        g_resumes++;
        H->log(M, SK_INFO, "own progress: every player's bar is full: the kept click on History's check goes on");
        if (C.resume_end)
            C.resume_end(g_gate.at_end);
    }
    if (game::mode_id() != modes::kCell)
        g_gate.pending = false;
}

// VA-P1-16: refresh cPosseSimulator::mnMaxPosseSize (+0x18), evolution button (+0xDC / 0x06455B55),
// normalizing scale, avatar scale, and HP clamp outside Present() (BUG-1735).
static void apply_brain_refresh(int level, uint32_t expected_world)
{
    if (!game::in_creature_stage() || modes::current_world() != expected_world)
        return;
    void* av = game::avatar();
    if (!av)
        return;
    if (a_PosseGet) {
        if (void* posse = skg::cdecl_call<void*>(a_PosseGet);
            posse && skg::readable(posse, 0x1C) && !IsBadWritePtr((uint8_t*)posse + 0x18, 4))
            skg::field<int>(posse, 0x18) = brain_max_posse_size(level);
    }
    const uint8_t show_evolve = brain_evolve_button_visible(level) ? 1u : 0u;
    if (a_StrategyGet) {
        if (void* strat = skg::cdecl_call<void*>(a_StrategyGet); strat && skg::readable(strat, 0xE0)) {
            if (!IsBadWritePtr((uint8_t*)strat + 0xDC, 1))
                skg::field<uint8_t>(strat, 0xDC) = show_evolve;
            void* ui = skg::field<void*>(strat, 0x68);
            if (ui && a_SetPartVisible && skg::readable(ui, 0x60)) {
                skg::thiscall<void>(a_SetPartVisible, ui, 0x06455B55u, show_evolve);
                skg::thiscall<void>(a_SetPartVisible, ui, 0x0652A628u, show_evolve);
            }
        }
    }
    if (a_CalcNormScale)
        skg::cdecl_call<void>(a_CalcNormScale);
    if (skg::readable(av, 4)) {
        void** vt = *(void***)av;
        if (vt && skg::readable(vt, 0x84) && vt[0x80 / 4]) {
            float s = skg::vcall<float>(av, 0x80 / 4, 0);
            if (std::isfinite(s) && s > 0.05f && s < 50.f) {
                game::set_scale(av, s);
                if (a_UpdateScale)
                    skg::thiscall<void>(a_UpdateScale, av);
            }
        }
    }
    float mh = game::max_health(av);
    if (mh > 0.f && game::health(av) > mh)
        game::set_health(av, mh);
}

static void schedule_brain_refresh(int level, uint32_t expected_world)
{
    if (H && H->run_outside_frame) {
        struct Req {
            int level;
            uint32_t world;
        };
        auto* req = new Req{level, expected_world};
        H->run_outside_frame(
            [](void* ud) {
                auto* r = (Req*)ud;
                apply_brain_refresh(r->level, r->world);
                delete r;
            },
            req);
    } else {
        apply_brain_refresh(level, expected_world);
    }
}

// ---- guest: our values back after a copy of the host's world opened, then the reports
static bool apply_values(const Values& want, const Values& cur)
{
    if (want.mode == modes::kCell) {
        // BUG-1771 (EARLY-02): in Cell Rivals, cell_rivals::kSubRestoreProgress owns Cell rejoin restore with exact plant & spent.
        if (cellsync::rivals_active())
            return true;
        if ((want.food != cur.food || want.spent != cur.spent) && !cellsync::set_food_and_spent(want.food, want.spent))
            return false;
        g_applied++;
        H->log(M, SK_INFO, "own progress: own Cell values back: food %d -> %d, spent %d -> %d", cur.food, want.food,
               cur.spent, want.spent);
        return true;
    }
    CreatureApply a = creature_apply(cur.bar, cur.level, want);
    if (a.up > 0)
        game::dna_add_raw(a.up); // the game's AddEvolutionPoints: DNA and bar (brain upgrades follow)
    if (std::isfinite(a.bar_write) && !game::set_evolution_bar(a.bar_write))
        return false;
    game::dna_set_raw(a.dna);
    if (a.level >= 0) {
        if (!game::set_brain_level(a.level))
            return false;
        schedule_brain_refresh(a.level, modes::current_world());
    }
    H->log(M, SK_INFO, "own progress: own Creature values back: DNA %.0f -> %.0f, bar %.0f -> %.0f, brain %d -> %d",
           cur.dna, want.dna, cur.bar, want.bar, (int)cur.level, a.level >= 0 ? a.level : (int)cur.level);
    g_applied++;
    return true;
}

struct DeferredGain {
    uint32_t gen = 0;
    uint32_t epoch = 0;
    uint32_t world = 0;
    float gross = 0.f;
    const char* why = "deed";
};
static std::vector<DeferredGain> g_deferred_gains;
static bool g_deferred_gains_queued = false;
static uint32_t g_deferred_gains_gen = 1;

static void credit_gain_now(float gross, const char* why)
{
    // BUG-1868: a revive debt reduces spendable DNA only.
    const float left = pay_debt(gross);
    if (left < gross)
        game::dna_set_and_bar(std::max(0.f, game::dna() + left), gross);
    else
        game::dna_add_raw(gross);
    H->log(M, SK_INFO, "own progress: +%.0f DNA (bar +%.0f) of our %s (paid on the host's game)", left, gross, why);
}

static void flush_deferred_gains_task(void*)
{
    g_deferred_gains_queued = false;
    std::vector<DeferredGain> ops;
    ops.swap(g_deferred_gains);
    const uint32_t cur_epoch = game::world_epoch();
    for (const auto& op : ops) {
        if (op.gen != g_deferred_gains_gen || op.epoch != cur_epoch || !active() ||
            game::mode_id() != modes::kCreature || !game::avatar() || own_world::elsewhere() ||
            (op.world && modes::current_world() && modes::current_world() != op.world))
            continue;
        credit_gain_now(op.gross, op.why);
    }
}

static void credit_gain(float gross, const char* why)
{
    if (!H) {
        credit_gain_now(gross, why);
        return;
    }
    if (g_deferred_gains.size() < 64)
        g_deferred_gains.push_back({g_deferred_gains_gen, game::world_epoch(), modes::current_world(), gross, why});
    if (!g_deferred_gains_queued) {
        g_deferred_gains_queued = true;
        H->run_outside_frame(flush_deferred_gains_task, nullptr);
    }
}

static void guest_tick(double now)
{
    const uint32_t m = game::mode_id();
    if (!is_stage(m)) {
        g_stage_since = -1;
        return;
    }
    if (g_stage_since < 0)
        g_stage_since = now;
    Values v;
    if (!local_values(v) || now - g_stage_since < 2 || own_world::elsewhere())
        return; // (another world of ours is not the host's record)
    const uint32_t epoch = game::stage_epoch(m), w = modes::current_world();
    if (g_synced && (g_synced_mode != m || g_synced_epoch != epoch || g_synced_world != w))
        g_synced = false; // a load, a received world, another stage: what the host keeps of this one, if anything
    if (!g_synced) {
        if (world::cinematic_playing() || now - g_ask_at < 3)
            return;
        g_ask_at = now;
        net::Writer o;
        o.u8(kAsk);
        o.u32(m);
        C.sess->send_reliable_to(0, net::MSG_PROGRESS, o);
        g_asks++;
        return;
    }
    if (g_guest_gains.awaiting_debt && g_awaiting_debt_since > 0.0 && now - g_awaiting_debt_since > 5.0) {
        g_guest_gains.awaiting_debt = false;
        g_awaiting_debt_since = 0.0;
        H->log(M, SK_WARN, "own progress: cleared stale awaiting_debt after 5 s timeout");
    }
    if (m == modes::kCreature && g_guest_gains.owed > 0) {
        if (world::cinematic_playing() ||
            !g_guest_gains.flush(w, v, [](float gain) { credit_gain(gain, "queued deeds"); }, local_values))
            return;
    }
    const bool debt_due = !g_guest_gains.awaiting_debt && g_debt != g_debt_reported && now - g_debt_report_at >= 1.0;
    const bool report_due = (!(v == g_last_report) && (now - g_report_at >= 0.25 || debt_due)) ||
                            (now - g_report_at >= 1.0);
    // Send kReport BEFORE kDebtSet so Host observes the updated evolution_bar before validating debt repayment.
    if (report_due) {
        g_last_report = v;
        g_report_at = now;
        net::Writer o;
        o.u8(kReport);
        write_values(o, v);
        C.sess->send_reliable_to(0, net::MSG_PROGRESS, o);
        g_reports_out++;
    }
    if (debt_due) {
        g_debt_reported = g_debt;
        g_debt_report_at = now;
        send_debt(0, kDebtSet, g_debt, g_debt_gen);
    }
}

// ---- the notices
static void notice_tick(double now)
{
    const uint32_t m = stage_now();
    Values v;
    if (!m || !local_values(v) || (is_guest() && !g_synced))
        return; // (an editor, a load: nothing changes)
    if (m != g_notice_mode) {
        g_notice_mode = m;
        g_was_full = full(v); // a stage just entered: no "just filled" for a bar that came full
        g_was_all = false;
        g_remind_at = now + 60;
    }
    std::string waiting;
    const bool me_full = full(v);
    const bool all = all_full(&waiting);
    if (me_full && !g_was_full && !all) {
        g_full_notices++;
        feed(full_text(m == modes::kCell, waiting));
        g_remind_at = now + 60;
    } else if (me_full && !all && now >= g_remind_at) {
        g_remind_at = now + 60;
        feed(remind_text(waiting));
    }
    if (all && !g_was_all && C.sess->players().size() > 1) {
        g_all_notices++;
        if (is_host())
            feed(m == modes::kCell ? (g_gate.pending ? i18n::tr("Every player's bar is full: the vote to move on to the Creature stage starts")
                                                   : i18n::tr("Every player's bar is full: click History's check to move on to the Creature stage together"))
                                   : i18n::tr("Every player's bar is full: use the evolve button to move on to the Tribe stage together (a vote follows)"));
        else {
            char b[256];
            snprintf(b, sizeof b,
                     i18n::tr("Every player's bar is full: %s (host) moves everybody on together (a vote follows)"),
                     name_of(0).c_str());
            feed(b);
        }
    }
    g_was_full = me_full;
    g_was_all = all;
}

// ---- Cell levels together (own_progress_logic.h food_cap)
static int cap_now(int* low_level = nullptr, std::string* who = nullptr)
{
    if (!g_level_fix || !active() || game::mode_id() != modes::kCell || cellsync::rivals_active())
        return INT_MAX; // BUG-1680 (#5): Cell Rivals has no shared level cap
    std::vector<int32_t> foods;
    std::vector<std::string> names;
    const uint8_t my = C.sess->my_id();
    const double now = H ? H->time_seconds() : 0.0;
    if (is_host()) {
        for (auto& [id, l] : g_live)
            if (id != my && l.reported && l.v.mode == modes::kCell && !own_world::peer_elsewhere(id)) {
                foods.push_back(l.v.food);
                names.push_back(name_of(id));
            }
        for (auto it = g_left_food.begin(); it != g_left_food.end();) {
            if (now - it->second.left_at >= kLeftFoodTimeout) {
                it = g_left_food.erase(it); // BUG-1682 (#1): prevent permanent 3-4p level-1 softlock on disconnect
                continue;
            }
            if (!g_live.count(it->first)) {
                foods.push_back(it->second.food);
                names.push_back(i18n::tr("your partner (away)"));
            }
            ++it;
        }
    } else if (now - g_table_got < 5) {
        for (auto& p : g_table)
            if (p.id != my && p.known && p.mode == modes::kCell) {
                foods.push_back(p.food);
                names.push_back(name_of(p.id));
            }
    }
    const int cap = food_cap(foods, low_level);
    if (who && !foods.empty())
        *who = names[std::min_element(foods.begin(), foods.end()) - foods.begin()];
    return cap;
}

int clip_meal(int amount, int cur)
{
    if (amount <= 0)
        return amount;
    int lv = 0;
    std::string who;
    const int cap = cap_now(&lv, &who);
    const int give = clip(amount, cur, cap, g_bank);
    if (give == amount)
        return amount;
    g_clipped++;
    const double now = H->time_seconds();
    if (g_level_told != lv || now - g_level_told_at > 30) {
        g_level_told = lv;
        g_level_told_at = now;
        char b[256];
        snprintf(b, sizeof b,
                 i18n::tr("Nobody grows alone: your cell waits at level %d until %s gets there too (your meals are kept: +%d)"),
                 lv, who.c_str(), g_bank);
        feed(b);
    }
    H->log(M, SK_INFO, "own progress: meal +%d over the level line (food %d, limit %d while %s is on level %d): +%d now, %d kept",
           amount, cur, cap, who.c_str(), lv, give, g_bank);
    return give;
}

// the kept meals go to the game as far as the level line allows (all of them without a limit: a partner left for good,
// the session or the setting ended); outside Cell they wait for this game's next Cell stage
static void bank_tick(double now)
{
    static double next;
    if (g_bank <= 0 || game::mode_id() != modes::kCell || now < next)
        return;
    next = now + 2; // (set_food_total sets a total in the next cell step: one at a time)
    int cur = 0;
    if (!cellsync::food_total(cur))
        return;
    const int n = release(g_bank, cur, cap_now());
    if (n <= 0 || !cellsync::set_food_total(cur + n))
        return;
    g_bank -= n;
    g_released++;
    H->log(M, SK_INFO, "own progress: %d kept meal point(s) added (food %d -> %d, %d still kept)", n, cur, cur + n, g_bank);
    if (!g_bank) {
        char b[160];
        snprintf(b, sizeof b, i18n::tr("Your kept meals are in: +%d food"), n);
        feed(b);
    }
}

void tick(double now)
{
    if (!H || !C.sess)
        return;
    bank_tick(now); // (also after the session or the setting ended: everything kept goes in)
    if (is_host())
        host_tick(now);
    else if (is_guest() && active())
        guest_tick(now);
    if (active() && !creature_rivals::use_own_progress() && !cellsync::rivals_active())
        notice_tick(now);
    else
        g_gate.pending = false;
}

bool hold_stage_end(bool cell, bool at_end)
{
    if (!is_host() || !active() || creature_rivals::use_own_progress() || cellsync::rivals_active())
        return false;
    std::string waiting;
    const bool all = all_full(&waiting);
    switch (g_gate.click(all, H->time_seconds())) {
    case End::Go:
        g_gate.pending = false;
        return false;
    case End::Force:
        g_forced++;
        g_gate.pending = false;
        feed(force_text(waiting));
        H->log(M, SK_INFO, "own progress: the host moves on without %s (a second click, the vote decides)", waiting.c_str());
        return false;
    case End::Hold:
        break;
    }
    g_holds++;
    if (cell) {
        g_gate.pending = true;
        g_gate.at_end = at_end;
    }
    feed(hold_text(cell, waiting));
    H->log(M, SK_INFO, "own progress: the stage end waits until every player's bar is full (%s; %s)", waiting.c_str(),
           cell ? (at_end ? "History's check kept before the end sequence" : "the switch held after the end sequence")
                : "the stage-end request refused");
    return true;
}

void tell_wait(bool cell)
{
    g_waits_told++;
    const double now = H->time_seconds();
    if (now - g_wait_told_at < 3)
        return;
    g_wait_told_at = now;
    std::string waiting;
    char b[320];
    if (all_full(&waiting)) {
        snprintf(b, sizeof b,
                 i18n::tr("Every player's bar is full: %s (host) moves everybody on together (a vote follows)"),
                 name_of(0).c_str());
        feed(b);
    } else {
        snprintf(b, sizeof b,
                 cell ? i18n::tr("Nobody evolves alone: you move on to the Creature stage together once every player's bar is full (waiting for: %s)")
                      : i18n::tr("Nobody evolves alone: you move on to the Tribe stage together once every player's bar is full (waiting for: %s)"),
                 waiting.c_str());
        feed(b);
    }
}

void give_gain(uint8_t player, float dna, uint8_t cause)
{
    if (!is_host() || !(dna > 0) || dna > 10000)
        return;
    net::Writer w;
    w.u8(kGain);
    w.f32(dna);
    w.u8(cause);
    C.sess->send_reliable_to(player, net::MSG_PROGRESS, w);
    g_gains_out++;
    H->log(M, SK_INFO, "own progress: +%.0f DNA the host's game paid for %s's %s goes to %s", dna, name_of(player).c_str(),
           cause == kGainFriend ? "friend" : cause == kGainHunt ? "hunt" : "deed", name_of(player).c_str());
}

void take_gain(float dna, const char* why)
{
    if (!(dna > 0) || dna > 10000)
        return;
    g_gains_in++;
    if (game::mode_id() == modes::kCreature && game::avatar() && guest_synced() && !g_guest_gains.awaiting_debt)
        credit_gain(dna, why);
    else
        g_guest_gains.queue(dna, game::mode_id() == modes::kCreature ? modes::current_world() : world_now());
}

void on_message(uint8_t from, net::Reader& r)
{
    const uint8_t kind = r.u8();
    if (!r.ok() || !C.sess)
        return;
    if (C.sess->role() == net::Role::Host) {
        if (from == C.sess->my_id())
            return;
        if (kind == kAsk) {
            uint32_t mode = r.u32();
            if (!r.ok())
                return;
            g_asks++;
            recs_load();
            auto it = g_recs.find(key_of(from));
            // BUG-1679 (#3) / BUG-1651 (#5): allow restore/report in Cell & Creature Rivals even while Host is in Editor.
            const bool eff = g_effective || creature_rivals::use_own_progress() || cellsync::rivals_active() ||
                             (mode == modes::kCreature && rivals::active_in_mode(modes::kCreature)) ||
                             (mode == modes::kCell && rivals::active_in_mode(modes::kCell));
            const Values* v = g_restore_fix && eff ? restore_for(it == g_recs.end() ? nullptr : &it->second,
                                                                 world_now(), mode)
                                                   : nullptr;
            g_live[from].reported = false;
            net::Writer w;
            w.u8(kSet);
            w.u32(mode);
            w.u8(v ? 1 : 0);
            if (v)
                write_values(w, *v);
            C.sess->send_reliable_to(from, net::MSG_PROGRESS, w);
            g_sets++;
            if (g_effective || mode == modes::kCreature) { // WP-R1 (BUG-1472): always answer kAsk in Creature so guest awaiting_debt cannot stall
                const std::string pkey = key_of(from);
                const float debt = (g_effective && it != g_recs.end() && it->second.world == world_now()) ? it->second.debt : 0.f;
                DebtGuard& dg = debt_guard_for(pkey);
                dg.gen++;
                if (dg.gen == 0)
                    dg.gen = 1;
                dg.paid_budget = 0.f;
                dg.pending_until = -1e9;
                if (v && v->mode == modes::kCreature) {
                    dg.last_bar = v->bar;
                    dg.has_bar = true;
                }
                send_debt(from, kDebtSet, debt, dg.gen);
            }
            H->log(M, SK_INFO, "own progress: %s's values of %s %s", name_of(from).c_str(), modes::mode_name(mode),
                   v ? "go back to it" : !g_restore_fix ? "are the world's (core.progress_restore off)" : "are the world's (none kept)");
        } else if (kind == kReport) {
            Values v;
            if (!read_values(r, v))
                return;
            const bool eff = g_effective || creature_rivals::use_own_progress() || cellsync::rivals_active() ||
                             (v.mode == modes::kCreature && rivals::active_in_mode(modes::kCreature)) ||
                             (v.mode == modes::kCell && rivals::active_in_mode(modes::kCell));
            if (!eff)
                return;
            g_reports_in++;
            Live& l = g_live[from];
            l.v = v;
            l.reported = true;
            host_record(from, v);
            if (g_effective && v.mode == modes::kCreature && !own_world::peer_elsewhere(from)) {
                const std::string pkey = key_of(from);
                DebtGuard& dg = debt_guard_for(pkey);
                auto rit = g_recs.find(pkey);
                const bool has_debt = (rit != g_recs.end() && rit->second.world == world_now() && rit->second.debt > 0.f);
                if (dg.has_bar && v.bar > dg.last_bar + 0.01f && has_debt) {
                    const float bar_gain = std::min(v.bar - dg.last_bar, 250.f);
                    dg.paid_budget = std::min(revive::kMaxDebt, dg.paid_budget + bar_gain);
                }
                dg.last_bar = v.bar;
                dg.has_bar = true;
                if (!has_debt) {
                    dg.paid_budget = 0.f;
                    dg.pending_until = -1e9;
                } else {
                    const double now = H ? H->time_seconds() : 0.0;
                    if (dg.pending_until >= now && rit->second.debt > dg.pending_target) {
                        apply_guest_debt_reduction(pkey, rit->second, dg, dg.pending_target);
                        if (rit->second.debt <= dg.pending_target + 0.01f)
                            dg.pending_until = -1e9;
                    }
                }
            }
        } else if (kind == kDebt) { // WP-R1 (BUG-1472): the guest's debt after its gains paid some of it
            const uint8_t op = r.u8();
            const float d = r.f32();
            const bool has_gen = r.left() >= 4;
            const uint32_t gen = has_gen ? r.u32() : 0;
            if (!r.ok() || op != kDebtSet || !revive::sane_debt(d) || !g_effective || own_world::peer_elsewhere(from))
                return;
            g_debt_in++;
            const std::string pkey = key_of(from);
            auto it = g_recs.find(pkey);
            if (it == g_recs.end() || it->second.world != world_now())
                return;
            if (d >= it->second.debt)
                return; // monotonic: guests can only pay debt down, never overwrite upward
            DebtGuard& dg = debt_guard_for(pkey);
            const double now = H ? H->time_seconds() : 0.0;
            if (has_gen) {
                if (gen != dg.gen)
                    return; // stale in-flight kDebtSet from before a newer charge_debt / kAsk
                apply_guest_debt_reduction(pkey, it->second, dg, d);
            } else {
                // Legacy 0.8.6..0.8.9.1 peer without debt_gen: ignore during grace window after charge_debt so
                // an in-flight kDebtSet cannot wipe freshly charged debt; allow same-frame kReport to fund budget.
                if (now - dg.charged_at < 2.5)
                    return;
                apply_guest_debt_reduction(pkey, it->second, dg, d);
                if (it->second.debt > d + 0.01f) {
                    dg.pending_target = d;
                    dg.pending_until = now + 2.0;
                }
            }
        }
        return;
    }
    if (from != 0)
        return;
    if (kind == kTable) {
        bool act = false;
        std::vector<Player> t;
        if (!read_table(r, act, t))
            return;
        if (act != g_host_active)
            H->log(M, SK_INFO, "own progress: the host %s", act ? "plays own progress" : "does not play own progress");
        g_host_active = act;
        if (!act)
            g_guest_gains.awaiting_debt = false;
        g_table = std::move(t);
        g_table_got = H->time_seconds();
        g_tables_in++;
    } else if (kind == kSet) {
        uint32_t mode = r.u32();
        bool has = r.u8() != 0;
        Values v;
        if (!r.ok() || (has && !read_values(r, v)))
            return;
        if (mode != game::mode_id() || g_synced)
            return; // an answer for another stage (asked again), or a second answer
        Values current;
        const bool rival = rivals::active_in_stage();
        if (own_world::elsewhere() || !local_values(current) ||
            !restore_guest(mode, has ? &v : nullptr, &current, g_restore_fix && (rival || active()), rival, apply_values))
            return; // BUG-1894: retry instead of reporting the host copy as our own progress.
        g_sets++;
        // In Together, kDebtSet follows kSet on the reliable channel. Rivals may send kSet alone.
        g_guest_gains.awaiting_debt = mode == modes::kCreature && g_host_active && !rival;
        g_awaiting_debt_since = g_guest_gains.awaiting_debt ? H->time_seconds() : 0.0;
        g_synced = true;
        g_synced_mode = mode;
        g_synced_epoch = game::stage_epoch(mode);
        g_synced_world = modes::current_world();
        g_report_at = -100;
        g_last_report = {};
        if (has && !(mode == modes::kCell && cellsync::rivals_active())) {
            char b[200];
            snprintf(b, sizeof b, i18n::tr("Your own DNA and evolution bar are back (%d %% of this stage)"), percent(v));
            feed(b);
        }
    } else if (kind == kDebt) { // WP-R1 (BUG-1472): the host's word on our revive debt
        const uint8_t op = r.u8();
        const float d = r.f32();
        const uint32_t gen = r.left() >= 4 ? r.u32() : 0;
        if (!r.ok() || !revive::sane_debt(d) || (op != kDebtAdd && op != kDebtSet))
            return;
        g_debt_in++;
        const bool had_unreported = (g_debt != g_debt_reported);
        g_debt = op == kDebtAdd ? std::min(revive::kMaxDebt, g_debt + d) : d;
        if (gen != 0)
            g_debt_gen = gen;
        if (op == kDebtSet) {
            g_debt_reported = g_debt; // (the host knows it)
            g_guest_gains.awaiting_debt = false;
            g_awaiting_debt_since = 0.0;
        } else {
            // If a local repayment was just paid or sent in flight before kDebtAdd arrived, force a re-report
            // under the new generation so Host reconciles without losing paid DNA or wiping the new charge.
            const double now = H ? H->time_seconds() : 0.0;
            g_debt_reported = (had_unreported || (now - g_debt_report_at < 5.0)) ? -1.f : g_debt;
        }
        if (op == kDebtAdd) {
            char b[256];
            snprintf(b, sizeof b,
                     i18n::tr("Your revive debt: your next %d DNA pay it first"),
                     (int)std::ceil(g_debt));
            feed(b);
        }
    } else if (kind == kGain) {
        float d = r.f32();
        uint8_t cause = r.left() >= 1 ? r.u8() : 0;
        if (r.ok() && active())
            take_gain(d, cause == kGainFriend ? "friend" : cause == kGainHunt ? "hunt" : "deed");
    }
}

static void on_session_end()
{
    reset_session_store_binding(); // BUG-1751, BUG-2227: clear store binding and non-stable records across sessions
    ++g_deferred_gains_gen;
    g_deferred_gains.clear();
    g_live.clear();
    g_left_food.clear();
    g_decided = g_effective = false;
    g_join_check.clear();
    g_gate = {};
    g_host_active = false;
    g_synced = false;
    g_table.clear();
    g_table_got = -100;
    g_table_last.clear();
    g_table_throttle = {};
    g_guest_gains = {};
    g_awaiting_debt_since = 0.0;
    g_debt = g_debt_reported = 0; // (the host keeps it in its record and gives it back after our kAsk)
    g_debt_gen = 0;
    g_debt_report_at = -100;
    g_debt_guard.clear();
    g_was_full = g_was_all = false;
    g_notice_mode = 0;
    g_stage_since = -1;
    g_ask_at = -100;
    g_bank = 0; // BUG-1682 (#1): never leak banked Cell food across sessions
    g_level_told = -1;
    g_level_told_at = -1e9;
}
LIFECYCLE_HOOK("own_progress.session", lifecycle::kSessionEnd, -10, [](const lifecycle::Ctx&) { on_session_end(); }, false);
WORLD_STATE("own_progress.world", nullptr,
            [] {
                reset_world_store_binding();
                ++g_deferred_gains_gen;
                g_deferred_gains.clear();
                g_live.clear(); // BUG-1893: no revive fee or progress from a previous world.
                g_table.clear();
                g_table_got = -100;
                g_gate = {}; // BUG-1901: a kept click and the second-click window belong to one world.
                g_guest_gains = {};
                g_awaiting_debt_since = 0.0;
                g_debt = g_debt_reported = 0.f;
                g_debt_gen = 0;
                g_debt_report_at = -100;
                g_debt_guard.clear();
                g_left_food.clear(); // BUG-1682 (#1): clear left-guest level holds and banked food on world change
                g_bank = 0;
                g_level_told = -1;
                g_level_told_at = -1e9;
            },
            []() -> size_t {
                return g_deferred_gains.size() + g_live.size() + g_table.size() + g_gate.pending + g_left_food.size() +
                       (g_bank > 0) + (g_guest_gains.awaiting_debt ? 1 : 0) + (g_guest_gains.owed > 0.f ? 1 : 0) +
                       (g_debt > 0.f ? 1 : 0) + g_debt_guard.size() + g_provisional_gen.size();
            });
// registered below (kPlayerJoin, BUG-1533); with core.player_events off session_glue.cpp's cb.player_join calls it
void on_player_join(uint8_t id)
{
    if (!is_host())
        return;
    g_join_check.push_back(id); // checked in the tick (an older mod is not let in while own progress is played)
    g_left_food.erase(id);
    if (g_decided && C.sess && id != C.sess->my_id() && peer_reads_id(id)) {
        // H3-1: send kTable immediately (bypassing the 0.25 s throttle) so the joining or warm-resumed
        // guest sets g_host_active before any gameplay packets arrive.
        net::Writer w;
        write_table(w, g_effective, players_now());
        C.sess->send_reliable_to(id, net::MSG_PROGRESS, w);
    }
}

// registered below (kPlayerLeave, BUG-1533); with core.player_events off session_glue.cpp's leave callback calls it
void on_player_leave(uint8_t id)
{
    auto it = g_live.find(id);
    if (it != g_live.end() && it->second.reported && it->second.v.mode == modes::kCell)
        g_left_food[id] = {it->second.v.food, H ? H->time_seconds() : 0.0}; // expires after kLeftFoodTimeout (BUG-1682)
    g_live.erase(id);
}
// BUG-1533: mod state only (no game call): runs inside the net callback as the hand calls did
LIFECYCLE_HOOK("own_progress.player", lifecycle::kPlayerJoin | lifecycle::kPlayerLeave, 0,
               [](const lifecycle::Ctx& c) { c.event == lifecycle::kPlayerJoin ? on_player_join(c.player) : on_player_leave(c.player); },
               false);

void resync()
{
    g_synced = false;
    g_ask_at = -100;
}

int live_cell_food(uint8_t id)
{
    if (!is_host())
        return -1;
    auto it = g_live.find(id);
    if (it != g_live.end() && it->second.reported && it->second.v.mode == modes::kCell)
        return it->second.v.food;
    return -1;
}

bool guest_synced()
{
    if (!active() || (C.sess && C.sess->role() == net::Role::Host) || !is_guest())
        return true;
    const uint32_t m = game::mode_id();
    if (!is_stage(m))
        return false;
    return g_synced && g_synced_mode == m && g_synced_epoch == game::stage_epoch(m) &&
           g_synced_world == modes::current_world();
}

std::string status()
{
    char b[720];
    Values v;
    const bool have = local_values(v);
    std::string waiting;
    const bool all = all_full(&waiting);
    int low = 0;
    const int cap = cap_now(&low);
    snprintf(b, sizeof b,
             "own progress: active=%d setting=%d mode=%d fix=%d end_click=%d level_together=%d restore=%d role=%s stage=%s "
             "have=%d dna=%.1f bar=%.1f level=%d food=%d spent=%d full=%d pct=%d all_full=%d waiting=[%s]\n",
             (int)active(), settings::get(settings::kSharedDna), dna_mode(), (int)g_fix, (int)g_end_click_fix,
             (int)g_level_fix, (int)g_restore_fix, is_host() ? "host" : is_guest() ? "guest" : "none",
             modes::mode_name(game::mode_id()), (int)have, have ? v.dna : 0.f, have ? v.bar : 0.f,
             have ? (int)v.level : -1, have ? v.food : 0, have ? v.spent : 0, (int)(have && full(v)),
             have ? percent(v) : 0, (int)all, waiting.c_str());
    std::string out = b;
    snprintf(b, sizeof b,
             "  decided=%d effective=%d host_active=%d synced=%d switch_due=%d at_end=%d asks=%u sets=%u applied=%u "
             "reports_in=%u reports_out=%u gains_out=%u gains_in=%u owed=%.1f holds=%u forced=%u resumes=%u tables_in=%u "
             "full_notices=%u all_notices=%u waits_told=%u refused_starts=%u kicked=%u loaded=%u saved=%u\n",
             (int)g_decided, (int)g_effective, (int)g_host_active, (int)g_synced, (int)g_gate.pending, (int)g_gate.at_end,
             g_asks, g_sets, g_applied, g_reports_in, g_reports_out, g_gains_out, g_gains_in, g_guest_gains.owed, g_holds,
             g_forced, g_resumes, g_tables_in, g_full_notices, g_all_notices, g_waits_told, g_refused_starts, g_kicked,
             g_loaded, g_saved);
    out += b;
    snprintf(b, sizeof b, "  cap=%d low_level=%d bank=%d clipped=%u released=%u\n", cap == INT_MAX ? -1 : cap,
             cap == INT_MAX ? -1 : low, g_bank, g_clipped, g_released);
    out += b;
    snprintf(b, sizeof b, "  debt=%.1f debt_paid=%.1f debt_pays=%u debt_in=%u debt_out=%u\n", local_debt(), g_debt_paid,
             g_debt_paid_n, g_debt_in, g_debt_out); // WP-R1 (BUG-1472)
    out += b;
    for (const auto& p : players_now()) {
        snprintf(b, sizeof b, "  player %u %s: known=%d stage=%s full=%d pct=%d food=%d\n", (unsigned)p.id,
                 name_of(p.id).c_str(), (int)p.known, modes::mode_name(p.mode), (int)p.full, p.pct, p.food);
        out += b;
    }
    for (const auto& [k, r] : g_recs) {
        snprintf(b, sizeof b, "  record %s: world=%08X stage=%s dna=%.1f bar=%.1f level=%d food=%d spent=%d debt=%.1f\n",
                 k.c_str(), r.world, modes::mode_name(r.v.mode), r.v.dna, r.v.bar, (int)r.v.level, r.v.food, r.v.spent,
                 r.debt);
        out += b;
    }
    return out;
}

} // namespace own_progress
#endif // OWN_PROGRESS_STORE_ONLY
