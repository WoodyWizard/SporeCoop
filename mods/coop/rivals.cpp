// Shared Rivals mode runtime module (WP-R1 of 0.8.0, BUG-0794, docs/11-rivals.md sections 11.2, 11.4-11.8).
#include "rivals.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "fixes.h"
#include "game.h"
#include "host_busy.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/manifest.h"
#include "settings.h"
#include "space_ext.h"
#include "space_rivalry.h"
#include "store.h"
#include "wire/rivals.h"
#include "wire/rivals_faction.h"

namespace rivals {

static const SkHost* H = nullptr;
static SkMod* M = nullptr;
static Ctx C;

// BUG-0794: master switch for shared Rivals mode systems (stage modes, 4x4 relations + 60 s break notice,
// influence & NPC diplomacy ledger, race progress & catch-up timer, draft, Chronicle, MSG_RIVALS 80).
// Off (SPORE_FIX_OFF=rivals.core): disables Rivals mode state, messaging, commands, and UI.
static bool g_rivals_core_fix = true;
COOP_FIX("rivals.core", "BUG-0794", g_rivals_core_fix,
         "rivals: shared Rivals systems (stage modes, 4x4 relations, influence, race, draft, chronicle)");
// BUG-1579: never auto-activate in-memory lobby Rivals config on an existing Together save (store has prior records
// and no rivals.state), and never persist All rivals into a Together save; keep lobby preset intact for new worlds.
static bool g_protect_together_fix = true;
COOP_FIX("rivals.protect_together_save", "BUG-1579", g_protect_together_fix,
         "rivals: suppress lobby Rivals preset when loading an existing Together save so it is never hijacked or contaminated");
// BUG-1623: block Declare war / player relations and hide Rivals-only Race/Influence/NPC diplomacy controls in Together
// stages; clear stale War relations when switching back to Together; give accurate Influence refusal text in Together.
static bool g_together_relations_guard = true;
COOP_FIX("rivals.together_guard", "BUG-1623", g_together_relations_guard,
         "rivals: block player war/relations and hide Rivals-only race/influence/NPC diplomacy rows in Together stages");

static State g_state;
static Config g_lobby_config;            // BUG-1579: lobby's configured preset preserved across loaded Together saves
static bool g_lobby_dist_edited = false; // BUG-2021: explicit lobby BaseDistance edit preserved over save load
static bool g_catchup_skipped[kMaxPlayers] = {}; // BUG-2021: trailing players who clicked Skip catch-up
static constexpr uint32_t kCatchupSkipItemId = 0xFFFFFFFFu;
static constexpr double kCivCatchupWrapupSecs = 20.0;
static bool g_together_save_suppressed = false;
static bool g_have_snapshot = false;
static bool g_fast_timers = false;
static double g_fast_catchup_secs = 0.0;
static double g_last_broadcast = 0.0;
static double g_last_tick_sync = 0.0;
static double g_last_tick_now = 0.0; // GD-03 / GD-17: frame dt for planner clock pause & offline timer ticks
static uint32_t g_tx = 0, g_rx = 0, g_bad = 0, g_store_reads = 0, g_store_writes = 0;
static NpcInfluenceCallback g_npc_cb;
static NpcInfluenceCallback g_npc_stage_cb[kStages];
static FactionMsgHandler g_faction_cb[kStages];
static StageHooks g_stage_hooks[kStages];

static NpcInfluenceCallback* active_npc_cb(Stage s)
{
    int idx = (int)s;
    if (idx >= 0 && idx < kStages && g_npc_stage_cb[idx])
        return &g_npc_stage_cb[idx];
    return g_npc_cb ? &g_npc_cb : nullptr;
}

static StageHooks* active_stage_hooks(Stage s)
{
    int idx = (int)s;
    return (idx >= 0 && idx < kStages) ? &g_stage_hooks[idx] : nullptr;
}

// Per-world persistence (store.cpp "rivals.state" v1)
static PersistedWorld g_persisted;
static std::string g_persisted_world;
static uint32_t g_store_serial = 0;
static std::string g_slot_keys[kMaxPlayers]; // CORE-03: last stable store key per slot (survives peer erase before kPlayerLeave)
static PersistedWorld g_pending_handoff;     // GD-67 (BUG-1817): Guest handoff snapshot awaiting Continue host load
static bool g_has_pending_handoff = false;
static bool g_was_host = false;
static bool g_host_persisted_applied = false;
static std::set<std::pair<Stage, std::string>> g_stage_rewarded_keys;   // H3: prevent duplicate stage-completion Chronicle points on rejoin
static uint32_t g_race_world = 0;            // EARLY-04: last active planet/world id for race reset on world switch
static std::string g_race_store_world;       // EARLY-04: last opened store world name (persists across Galaxy Menu)
static Stage g_last_active_stage = Stage::None; // Remember stage while host is temporarily in kEdit/kEditor (SP-05)

static constexpr const char* kStoreFeature = "rivals.state";
static constexpr uint16_t kStoreVer = 1;

static double now_s() { return H ? H->time_seconds() : 0.0; }
static bool connected() { return C.sess && C.sess->connected(); }
static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }
static bool is_guest() { return C.sess && C.sess->connected() && C.sess->role() == net::Role::Client; }
static uint8_t my_id() { return C.sess ? C.sess->my_id() : 0; }
static bool ru() { return C.russian && C.russian(); }
static const char* tr(const char* en, const char* r) { return i18n::tr(en, r); }
static const char* tr_stage(Stage s) { return i18n::tr(stage_name(s, false), stage_name(s, true)); }
static const char* tr_mode(StageMode m) { return i18n::tr(mode_name(m, false), mode_name(m, true)); }
static const char* tr_preset(Preset p) { return i18n::tr(preset_name(p, false), preset_name(p, true)); }
static const char* tr_dist(BaseDistance d) { return i18n::tr(distance_name(d, false), distance_name(d, true)); }
static const char* tr_rel(Relation r) { return i18n::tr(relation_name(r, false), relation_name(r, true)); }

static const char* stage_currency_label(Stage st)
{
    switch (st) {
    case Stage::Creature: return tr("DNA", "ДНК");
    case Stage::Tribe: return tr("food", "еды");
    case Stage::Civ:
    case Stage::Space: return "$";
    default: return "";
    }
}

static std::string npc_display_name(Stage st, uint8_t viewer, uint32_t npc_id)
{
    if (auto* hk = active_stage_hooks(st); hk && hk->on_npc_ui_list) {
        auto entries = hk->on_npc_ui_list(viewer);
        for (const auto& e : entries) {
            if (e.npc_id == npc_id && !e.label.empty())
                return e.label;
        }
        if (viewer != 0) {
            auto host_entries = hk->on_npc_ui_list(0);
            for (const auto& e : host_entries) {
                if (e.npc_id == npc_id && !e.label.empty())
                    return e.label;
            }
        }
    }
    char fb[48];
    snprintf(fb, sizeof fb, "%s #%u", tr("Faction", "Фракция"), (unsigned)((npc_id % 99u) + 1u));
    return fb;
}

static std::string localize_error_text(const std::string& err)
{
    if (err.empty())
        return {};
    return i18n::tr(err.c_str());
}

static std::string name_of(uint8_t id)
{
    if (C.sess) {
        std::string n = C.sess->name_of(id);
        if (!n.empty())
            return n;
    }
    return "P" + std::to_string(id);
}

static bool peer_reads_rivals(uint8_t id)
{
    if (!C.sess)
        return false;
    bool has = false;
    std::vector<net::FamilyRev> fams;
    if (is_host()) {
        if (!C.sess->peer_families(id, has, fams))
            return false;
        return wire::rivals::peer_reads(has, fams);
    }
    if (!C.sess->host_families(has, fams))
        return false;
    return wire::rivals::peer_reads(has, fams);
}

static int active_player_count()
{
    if (!C.sess)
        return 1;
    int n = (int)C.sess->players().size();
    return n > 0 ? n : 1;
}

static void fill_present(bool present[kMaxPlayers])
{
    for (int i = 0; i < kMaxPlayers; i++)
        present[i] = false;
    if (C.sess && !C.sess->players().empty()) {
        for (const auto& p : C.sess->players())
            if (valid_player(p.id))
                present[p.id] = true;
    } else {
        present[my_id() < kMaxPlayers ? my_id() : 0] = true;
    }
}

static void emit_notice(const std::string& msg)
{
    if (msg.empty())
        return;
    if (C.notice)
        C.notice(msg);
    else if (C.feed)
        C.feed(msg);
}

static void send_event_to(uint8_t target, uint8_t code, uint8_t a, uint8_t b, int32_t value, const std::string& text)
{
    if (!g_rivals_core_fix || !is_host() || !C.sess || target == 0 || !peer_reads_rivals(target) || text.empty())
        return;
    wire::rivals::Event ev{code, a, b, value, text};
    net::Writer w;
    w.u8(wire::rivals::K_EVENT);
    ev.write(w);
    C.sess->send_reliable_to(target, net::MSG_RIVALS, w);
    g_tx++;
}

static void send_event_to_guests(uint8_t code, uint8_t a, uint8_t b, int32_t value, const std::string& text)
{
    if (!g_rivals_core_fix || !is_host() || !C.sess)
        return;
    wire::rivals::Event ev{code, a, b, value, text};
    net::Writer w;
    w.u8(wire::rivals::K_EVENT);
    ev.write(w);
    for (const auto& p : C.sess->players()) {
        if (p.id == 0 || !peer_reads_rivals(p.id))
            continue;
        C.sess->send_reliable_to(p.id, net::MSG_RIVALS, w);
        g_tx++;
    }
}

static void sync_persisted_from_state()
{
    if (!is_host())
        return;
    g_persisted.config = g_state.config;
    const double now = now_s();
    const Stage cur_st = g_state.race.stage != Stage::None ? g_state.race.stage : current_stage();
    if (C.sess) {
        for (auto& e : g_state.chronicle.history) {
            if (e.player_key.empty() && valid_player(e.player_id)) {
                std::string k = store::key_of(e.player_id);
                if (!k.empty())
                    e.player_key = k;
            }
        }
        auto ps = C.sess->players();
        for (size_t i = 0; i < ps.size(); i++) {
            uint8_t id_a = ps[i].id;
            std::string ka = store::key_of(id_a);
            if (!ka.empty() && valid_player(id_a)) {
                g_slot_keys[id_a] = ka;
                if (g_state.chronicle.totals[id_a] != 0 || g_persisted.chronicle_by_key.count(ka))
                    g_persisted.chronicle_by_key[ka] = g_state.chronicle.totals[id_a];
                if (g_state.chronicle.stage_wins[id_a] > 0 || g_persisted.stage_wins_by_key.count(ka))
                    g_persisted.stage_wins_by_key[ka] = g_state.chronicle.stage_wins[id_a];
                if (g_state.chronicle.core_finisher[id_a] || g_persisted.core_finisher_by_key.count(ka))
                    g_persisted.core_finisher_by_key[ka] = g_state.chronicle.core_finisher[id_a];
                // GD-17: persist Influence balance & buys (with stage), protections, finish rank, and draft payout.
                if (g_state.inf.balance[id_a] != 0 || g_state.inf.buys[id_a] != 0)
                    g_persisted.inf_by_key[ka] = {g_state.inf.balance[id_a], g_state.inf.buys[id_a], cur_st};
                else
                    g_persisted.inf_by_key.erase(ka);
                g_persisted.protections_by_key.erase(
                    std::remove_if(g_persisted.protections_by_key.begin(), g_persisted.protections_by_key.end(),
                                   [&](const PersistedWorld::SavedProtection& pr) { return pr.owner_key == ka; }),
                    g_persisted.protections_by_key.end());
                for (const auto& pr : g_state.inf.protections) {
                    if (pr.owner == id_a) {
                        double rem = pr.expires_at > now ? (pr.expires_at - now) : pr.remaining_secs;
                        if (rem > 0.0 && (int)g_persisted.protections_by_key.size() < kMaxProtections)
                            g_persisted.protections_by_key.push_back({ka, pr.npc_id, rem});
                    }
                }
                if (valid_stage(g_state.race.stage) && g_state.race.players[id_a].finish_rank > 0)
                    g_persisted.finish_rank_by_key[ka] = {g_state.race.stage, g_state.race.players[id_a].finish_rank};
                if (g_state.draft.pending_payout[id_a] > 0)
                    g_persisted.payout_by_key[ka] = {g_state.draft.pending_payout_stage[id_a],
                                                     g_state.draft.pending_payout[id_a]};
                else
                    g_persisted.payout_by_key.erase(ka);
            }
            for (size_t j = i + 1; j < ps.size(); j++) {
                uint8_t id_b = ps[j].id;
                std::string kb = store::key_of(id_b);
                if (ka.empty() || kb.empty() || ka == kb || !valid_player(id_a) || !valid_player(id_b))
                    continue;
                Relation r = g_state.rel.get(id_a, id_b);
                auto kp = PersistedWorld::norm_pair(ka, kb);
                if (r == Relation::Neutral)
                    g_persisted.rel_by_key.erase(kp);
                else
                    g_persisted.rel_by_key[kp] = r;
                g_persisted.break_notices_by_key.erase(
                    std::remove_if(g_persisted.break_notices_by_key.begin(), g_persisted.break_notices_by_key.end(),
                                   [&](const PersistedWorld::SavedBreakNotice& bn) {
                                       return PersistedWorld::norm_pair(bn.key_a, bn.key_b) == kp;
                                   }),
                    g_persisted.break_notices_by_key.end());
                if (const BreakNotice* bn = g_state.rel.find_break_notice(id_a, id_b)) {
                    double rem = bn->expires_at > now ? (bn->expires_at - now) : bn->remaining_secs;
                    std::string ki = bn->initiator == id_a ? ka : (bn->initiator == id_b ? kb : std::string());
                    if (rem > 0.0 && !ki.empty() && (int)g_persisted.break_notices_by_key.size() < kMaxBreakNotices)
                        g_persisted.break_notices_by_key.push_back({kp.first, kp.second, ki, rem});
                }
            }
        }
    }
    g_persisted.history = g_state.chronicle.history;
}

static void erase_persisted_payout_for_slot(uint8_t player_id)
{
    if (!valid_player(player_id))
        return;
    std::string k = store::key_of(player_id);
    if (!k.empty())
        g_persisted.payout_by_key.erase(k);
    else if (!g_slot_keys[player_id].empty())
        g_persisted.payout_by_key.erase(g_slot_keys[player_id]);
}

static void persist_slot_before_leave(uint8_t id)
{
    if (!is_host() || !valid_player(id))
        return;
    const double now = now_s();
    const Stage cur_st = g_state.race.stage != Stage::None ? g_state.race.stage : current_stage();
    std::string ka = g_slot_keys[id];
    if (ka.empty())
        ka = store::key_of(id);
    if (!ka.empty()) {
        for (auto& e : g_state.chronicle.history) {
            if (e.player_key.empty() && e.player_id == id)
                e.player_key = ka;
        }
        if (g_state.chronicle.totals[id] != 0 || g_persisted.chronicle_by_key.count(ka))
            g_persisted.chronicle_by_key[ka] = g_state.chronicle.totals[id];
        if (g_state.chronicle.stage_wins[id] > 0 || g_persisted.stage_wins_by_key.count(ka))
            g_persisted.stage_wins_by_key[ka] = g_state.chronicle.stage_wins[id];
        if (g_state.chronicle.core_finisher[id] || g_persisted.core_finisher_by_key.count(ka))
            g_persisted.core_finisher_by_key[ka] = g_state.chronicle.core_finisher[id];
        if (g_state.inf.balance[id] != 0 || g_state.inf.buys[id] != 0)
            g_persisted.inf_by_key[ka] = {g_state.inf.balance[id], g_state.inf.buys[id], cur_st};
        else
            g_persisted.inf_by_key.erase(ka);
        g_persisted.protections_by_key.erase(
            std::remove_if(g_persisted.protections_by_key.begin(), g_persisted.protections_by_key.end(),
                           [&](const PersistedWorld::SavedProtection& pr) { return pr.owner_key == ka; }),
            g_persisted.protections_by_key.end());
        for (const auto& pr : g_state.inf.protections) {
            if (pr.owner == id) {
                double rem = pr.expires_at > now ? (pr.expires_at - now) : pr.remaining_secs;
                if (rem > 0.0 && (int)g_persisted.protections_by_key.size() < kMaxProtections)
                    g_persisted.protections_by_key.push_back({ka, pr.npc_id, rem});
            }
        }
        if (valid_stage(g_state.race.stage) && g_state.race.players[id].finish_rank > 0)
            g_persisted.finish_rank_by_key[ka] = {g_state.race.stage, g_state.race.players[id].finish_rank};
        if (g_state.draft.pending_payout[id] > 0) {
            g_persisted.payout_by_key[ka] = {g_state.draft.pending_payout_stage[id],
                                             g_state.draft.pending_payout[id]};
        } else {
            g_persisted.payout_by_key.erase(ka);
        }
        if (C.sess) {
            for (const auto& p : C.sess->players()) {
                uint8_t id_b = p.id;
                if (id_b == id || !valid_player(id_b))
                    continue;
                std::string kb = store::key_of(id_b);
                if (kb.empty())
                    kb = g_slot_keys[id_b];
                if (kb.empty() || kb == ka)
                    continue;
                Relation r = g_state.rel.get(id, id_b);
                auto kp = PersistedWorld::norm_pair(ka, kb);
                if (r == Relation::Neutral)
                    g_persisted.rel_by_key.erase(kp);
                else
                    g_persisted.rel_by_key[kp] = r;
                g_persisted.break_notices_by_key.erase(
                    std::remove_if(g_persisted.break_notices_by_key.begin(), g_persisted.break_notices_by_key.end(),
                                   [&](const PersistedWorld::SavedBreakNotice& bn) {
                                       return PersistedWorld::norm_pair(bn.key_a, bn.key_b) == kp;
                                   }),
                    g_persisted.break_notices_by_key.end());
                if (const BreakNotice* bn = g_state.rel.find_break_notice(id, id_b)) {
                    double rem = bn->expires_at > now ? (bn->expires_at - now) : bn->remaining_secs;
                    std::string ki = bn->initiator == id ? ka : (bn->initiator == id_b ? kb : std::string());
                    if (rem > 0.0 && !ki.empty() && (int)g_persisted.break_notices_by_key.size() < kMaxBreakNotices)
                        g_persisted.break_notices_by_key.push_back({kp.first, kp.second, ki, rem});
                }
            }
        }
    }
    g_slot_keys[id].clear();
}

static void apply_persisted_for_present_players()
{
    if (!is_host() || !C.sess)
        return;
    const double now = now_s();
    const Stage cur_st = g_state.race.stage != Stage::None ? g_state.race.stage : current_stage();
    auto ps = C.sess->players();
    // GD-67: adopt fallback "name:<player>" keys from Guest handoff snapshots into live store keys on join.
    for (const auto& p : ps) {
        if (!valid_player(p.id))
            continue;
        std::string k = store::key_of(p.id);
        std::string nk = "name:" + PersistedWorld::sanitize_key(p.name, 32);
        if (!k.empty() && nk.size() > 5 && nk != k)
            g_persisted.adopt_key(nk, k);
    }
    std::map<std::string, uint8_t> key_to_id;
    for (size_t i = 0; i < ps.size(); i++) {
        uint8_t id_a = ps[i].id;
        std::string ka = store::key_of(id_a);
        if (!ka.empty() && valid_player(id_a)) {
            key_to_id[ka] = id_a;
            g_slot_keys[id_a] = ka;
            if (auto it = g_persisted.chronicle_by_key.find(ka); it != g_persisted.chronicle_by_key.end())
                g_state.chronicle.totals[id_a] = it->second;
            else
                g_state.chronicle.totals[id_a] = 0; // CORE-03: reset newcomers absent from g_persisted
            // CC-27: restore explicit tie-break counters (with fallback from history for older saves).
            if (auto sit = g_persisted.stage_wins_by_key.find(ka); sit != g_persisted.stage_wins_by_key.end())
                g_state.chronicle.stage_wins[id_a] = sit->second;
            else
                g_state.chronicle.stage_wins[id_a] = 0;
            if (auto cit = g_persisted.core_finisher_by_key.find(ka); cit != g_persisted.core_finisher_by_key.end())
                g_state.chronicle.core_finisher[id_a] = cit->second;
            else
                g_state.chronicle.core_finisher[id_a] = false;
            // GD-17: restore Influence balance & buys (resetting buys & capping carryover if stage advanced).
            if (auto iit = g_persisted.inf_by_key.find(ka); iit != g_persisted.inf_by_key.end()) {
                int32_t bal = iit->second.balance;
                uint16_t buys = iit->second.buys;
                if (valid_stage(cur_st) && valid_stage(iit->second.stage) && iit->second.stage != cur_st) {
                    if (bal > kMaxInfluenceCarryover)
                        bal = kMaxInfluenceCarryover;
                    buys = 0;
                }
                g_state.inf.balance[id_a] = bal;
                g_state.inf.buys[id_a] = buys;
            }
            // GD-17: restore active NPC protections owned by this player.
            for (const auto& pr : g_persisted.protections_by_key) {
                if (pr.owner_key == ka && pr.remaining_secs > 0.0) {
                    bool exists = false;
                    for (auto& lp : g_state.inf.protections) {
                        if (lp.owner == id_a && lp.npc_id == pr.npc_id) {
                            lp.expires_at = std::max(lp.expires_at, now + pr.remaining_secs);
                            lp.remaining_secs = lp.expires_at - now;
                            exists = true;
                            break;
                        }
                    }
                    if (!exists && (int)g_state.inf.protections.size() < kMaxProtections)
                        g_state.inf.protections.push_back({id_a, pr.npc_id, now + pr.remaining_secs, pr.remaining_secs});
                }
            }
            // GD-17: restore finished race rank for this stage without duplicating #1 or stealing winner from a live promoted finisher.
            if (auto rit = g_persisted.finish_rank_by_key.find(ka);
                rit != g_persisted.finish_rank_by_key.end() && valid_stage(g_state.race.stage) &&
                rit->second.stage == g_state.race.stage && rit->second.rank > 0 &&
                g_state.race.players[id_a].finish_rank == 0) {
                auto rank_taken = [&](uint8_t rk) {
                    for (int r = 0; r < kMaxPlayers; r++)
                        if (r != (int)id_a && g_state.race.players[r].finish_rank == rk)
                            return true;
                    return false;
                };
                uint8_t want_rank = rit->second.rank;
                if ((want_rank == 1 && g_state.race.rank1_claimed && valid_player(g_state.race.winner) &&
                     g_state.race.winner != id_a) ||
                    rank_taken(want_rank)) {
                    want_rank = 0;
                    for (uint8_t cand = g_state.race.rank1_claimed ? 2 : 1; cand <= kMaxPlayers; cand++) {
                        if (!rank_taken(cand)) {
                            want_rank = cand;
                            break;
                        }
                    }
                }
                if (want_rank > 0) {
                    g_state.race.players[id_a].finish_rank = want_rank;
                    if (want_rank == 1) {
                        g_state.race.rank1_claimed = true;
                        g_state.race.winner = id_a;
                    }
                    g_stage_rewarded_keys.insert({g_state.race.stage, ka});
                    uint8_t fc = 0;
                    for (int r = 0; r < kMaxPlayers; r++)
                        if (g_state.race.players[r].finish_rank > 0)
                            fc++;
                    g_state.race.finished_count = fc;
                }
            }
            if (auto pit = g_persisted.payout_by_key.find(ka); pit != g_persisted.payout_by_key.end()) {
                if (pit->second.amount > 0 && g_state.draft.pending_payout[id_a] == 0) {
                    g_state.draft.pending_payout[id_a] = pit->second.amount;
                    g_state.draft.pending_payout_stage[id_a] = pit->second.stage;
                }
            }
        }
        for (size_t j = i + 1; j < ps.size(); j++) {
            uint8_t id_b = ps[j].id;
            std::string kb = store::key_of(id_b);
            if (ka.empty() || kb.empty() || ka == kb || !valid_player(id_a) || !valid_player(id_b))
                continue;
            auto kp = PersistedWorld::norm_pair(ka, kb);
            Relation want = Relation::Neutral;
            if (auto it = g_persisted.rel_by_key.find(kp); it != g_persisted.rel_by_key.end())
                want = it->second;
            if (g_state.rel.get(id_a, id_b) != want)
                g_state.rel.set(id_a, id_b, want);
            // GD-17: restore pending BreakAlly timer across DC/rejoin so disconnecting cannot dodge break countdown.
            if (want == Relation::Ally && !g_state.rel.find_break_notice(id_a, id_b)) {
                for (const auto& bn : g_persisted.break_notices_by_key) {
                    if (PersistedWorld::norm_pair(bn.key_a, bn.key_b) == kp && bn.remaining_secs > 0.0) {
                        uint8_t lo = id_a < id_b ? id_a : id_b;
                        uint8_t hi = id_a < id_b ? id_b : id_a;
                        uint8_t init_id = bn.initiator_key == ka ? id_a : (bn.initiator_key == kb ? id_b : lo);
                        if ((int)g_state.rel.break_notices.size() < kMaxBreakNotices)
                            g_state.rel.break_notices.push_back(
                                {lo, hi, init_id, now + bn.remaining_secs, bn.remaining_secs});
                        break;
                    }
                }
            }
        }
    }
    PersistedWorld::remap_history_ids(g_state.chronicle.history, key_to_id);
    PersistedWorld::remap_history_ids(g_persisted.history, key_to_id);
    // CC-27: seed stage_wins / core_finisher from remapped history when loading older saves without swin/core lines.
    for (const auto& [ka, id_a] : key_to_id) {
        if (!g_persisted.stage_wins_by_key.count(ka)) {
            int hw = 0;
            for (const auto& e : g_state.chronicle.history)
                if (e.player_id == id_a && e.reason == "stage win")
                    hw++;
            g_state.chronicle.stage_wins[id_a] = std::max<int32_t>(g_state.chronicle.stage_wins[id_a], hw);
        }
        if (!g_persisted.core_finisher_by_key.count(ka)) {
            for (const auto& e : g_state.chronicle.history)
                if (e.player_id == id_a && Chronicle::is_core_reason(e.stage, e.reason))
                    g_state.chronicle.core_finisher[id_a] = true;
        }
    }
    // CC-26: reconcile stage_finished / catchup_active AFTER all present players' persisted finish_ranks are restored.
    // Never re-award Chronicle points or re-start completed drafts on reload.
    {
        double cu = (g_fast_timers && g_fast_catchup_secs > 0.0) ? g_fast_catchup_secs
                                                                : (double)g_state.config.catchup_secs;
        reconcile_persisted_race_state(g_state.race, active_player_count(), cu, now);
    }
    g_host_persisted_applied = true;
}

static void host_broadcast(bool bump_rev = true, int only_peer = -1)
{
    if (!g_rivals_core_fix || !is_host() || !C.sess)
        return;
    if (bump_rev)
        g_state.rev++;
    sync_persisted_from_state();
    double now = now_s();
    wire::rivals::Snapshot base_sn = wire::rivals::Snapshot::from_state(g_state, now);
    const bool race_rivals = stage_is_rivals(g_state.race.stage);
    for (const auto& p : C.sess->players()) {
        if (p.id == 0)
            continue;
        if (only_peer >= 0 && p.id != (uint8_t)only_peer)
            continue;
        if (!peer_reads_rivals(p.id))
            continue;
        // BUG-1798 (DESIGN-07 / CIV-12): sanitize per-peer Snapshot so non-allied rivals never receive
        // enemy exact economy ($wealth / food / DNA) or exact NPC protection countdown seconds over the wire.
        wire::rivals::Snapshot peer_sn = base_sn;
        if (valid_player(p.id)) {
            for (int i = 0; i < kMaxPlayers; i++) {
                // GD-35: break-notice pending immediately cuts allied economy/protection intel.
                Relation eff_rel = g_state.rel.effective_allied_intel(p.id, (uint8_t)i) ? Relation::Ally : Relation::Neutral;
                peer_sn.progress[i].secondary = mask_rival_progress_secondary(
                    race_rivals, p.id, (uint8_t)i, eff_rel, peer_sn.progress[i].secondary);
            }
            for (auto& pr : peer_sn.protections) {
                Relation eff_rel = g_state.rel.effective_allied_intel(p.id, pr.owner) ? Relation::Ally : Relation::Neutral;
                if (!should_show_protection_timer(p.id, pr.owner, eff_rel))
                    pr.remaining_tenths = 100; // constant 10.0 s sentinel (> 5 s broadcast cadence)
            }
        }
        net::Writer w;
        w.u8(wire::rivals::K_SNAPSHOT);
        peer_sn.write(w);
        C.sess->send_reliable_to(p.id, net::MSG_RIVALS, w);
        g_tx++;
    }
    g_last_broadcast = now;
}

static void maybe_apply_persisted_on_host_start()
{
    const bool now_host = is_host();
    if (should_apply_persisted_on_host_start(now_host, g_was_host, store::serial(), g_store_serial,
                                             g_together_save_suppressed, g_host_persisted_applied)) {
        apply_persisted_for_present_players();
        host_broadcast(true);
        sync_space_rivalry();
    }
    g_was_host = now_host;
}

static void apply_handoff_to_open_store(pstore::Store* w, PersistedWorld pw, const char* via_tag)
{
    g_has_pending_handoff = false;
    g_together_save_suppressed = false;
    g_host_persisted_applied = false;
    g_persisted = std::move(pw);
    g_pending_handoff = PersistedWorld{};
    g_persisted_world = w->world;
    g_race_store_world = w->world;
    g_race_world = modes::current_world();
    g_store_serial = store::serial();
    g_state.config = g_persisted.config;
    if (g_lobby_dist_edited) {
        g_state.config.base_distance = g_lobby_config.base_distance;
        g_persisted.config.base_distance = g_lobby_config.base_distance;
        g_lobby_dist_edited = false;
    }
    g_lobby_config = g_state.config;
    g_state.chronicle.history = g_persisted.history;
    apply_persisted_for_present_players();
    if (H && M)
        H->log(M, SK_INFO, "rivals: restored %s host-handoff state for %s (preset=%s, rels=%u, chronicle=%u, GD-67)",
               via_tag, w->world.c_str(), preset_name(g_state.config.preset()),
               (unsigned)g_persisted.rel_by_key.size(), (unsigned)g_persisted.chronicle_by_key.size());
    if (is_host()) {
        host_broadcast(true);
        sync_space_rivalry();
    }
}

// ---- store.cpp persistence hooks ----
static void disk_load_if_opened()
{
    if (!g_rivals_core_fix)
        return;
    pstore::Store* w = store::world();
    if (!w) {
        // BUG-1579: when returning to the galaxy menu after closing a world, restore the lobby's configured preset.
        if (g_protect_together_fix && !g_persisted_world.empty() && C.mode && C.mode() == modes::kMenu) {
            bool was_suppressed = g_together_save_suppressed;
            g_together_save_suppressed = false;
            g_persisted_world.clear();
            g_store_serial = 0;
            g_host_persisted_applied = false;
            g_stage_rewarded_keys.clear();
            if (g_state.config != g_lobby_config) {
                g_state.config = g_lobby_config;
                if (H && M && was_suppressed)
                    H->log(M, SK_INFO, "rivals: returned to galaxy menu, restored lobby preset (%s) (BUG-1579)",
                           preset_name(g_lobby_config.preset()));
                if (is_host())
                    host_broadcast(true);
            }
        }
        return;
    }
    uint32_t ser = store::serial();
    const bool same_serial = (ser == g_store_serial);
    if (same_serial && !g_has_pending_handoff)
        return;
    g_store_serial = ser;
    const pstore::Record* rec = w->get_world(kStoreFeature);
    bool has_valid_rec = rec && rec->ver == kStoreVer;
    // GD-67 (BUG-1817): when a former Guest continues a co-op copy as Host, seed the new world store
    // from the Guest handoff snapshot if no local rivals.state record exists yet.
    const HandoffImportAction hact = classify_handoff_import(true, has_valid_rec, g_has_pending_handoff);
    if (hact == HandoffImportAction::ApplyNow) {
        PersistedWorld pw = std::move(g_pending_handoff);
        apply_handoff_to_open_store(w, std::move(pw), "Continue");
        return;
    }
    if (hact == HandoffImportAction::DiscardExistingRecord) {
        g_has_pending_handoff = false;
        g_pending_handoff = PersistedWorld{};
    }
    if (same_serial)
        return;
    WorldOpenAction act = g_protect_together_fix
                              ? classify_world_open(has_valid_rec, w->records(), w->players.size(), w->saved)
                              : (has_valid_rec ? WorldOpenAction::LoadStored : WorldOpenAction::ApplyLobbyConfig);
    if (act == WorldOpenAction::SuppressTogetherSave) {
        bool had_rivals = g_state.config.any_rivals() || g_lobby_config.any_rivals();
        g_together_save_suppressed = true;
        g_host_persisted_applied = false;
        g_persisted = PersistedWorld{};
        g_persisted_world = w->world;
        g_race_store_world = w->world;
        g_race_world = modes::current_world();
        g_state.config = Config{};
        g_state.rel.reset();
        g_state.chronicle.reset();
        g_state.race.reset(current_stage());
        g_state.inf.reset_stage();
        g_state.draft.reset_active();
        g_stage_rewarded_keys.clear();
        if (H && M && had_rivals)
            H->log(M, SK_INFO,
                   "rivals: existing Together save '%s' (%u records, no rivals.state): suppressing lobby Rivals preset (%s) so save is not contaminated (BUG-1579)",
                   w->world.c_str(), (unsigned)w->records(), preset_name(g_lobby_config.preset()));
        if (is_host()) {
            host_broadcast(true);
            sync_space_rivalry();
        }
        return;
    }
    if (act == WorldOpenAction::ApplyLobbyConfig) {
        g_together_save_suppressed = false;
        if (g_persisted_world != w->world) {
            bool switched_world = !g_race_store_world.empty() && g_race_store_world != w->world;
            g_host_persisted_applied = false;
            g_persisted = PersistedWorld{};
            g_persisted_world = w->world;
            g_race_store_world = w->world;
            bool changed = false;
            if (switched_world) {
                // EARLY-04: switching to a genuinely different world/save must reset race/stage state.
                bool pres[kMaxPlayers];
                fill_present(pres);
                g_state.race.reset(current_stage());
                for (int i = 0; i < kMaxPlayers; i++)
                    g_state.race.players[i].present = pres[i];
                g_state.inf.reset_stage();
                g_state.draft.reset_active();
                g_state.rel.reset();
                g_state.chronicle.reset();
                g_stage_rewarded_keys.clear();
                g_race_world = modes::current_world();
                changed = true;
            }
            if (g_protect_together_fix && g_state.config != g_lobby_config) {
                g_state.config = g_lobby_config;
                changed = true;
            }
            if (changed && is_host()) {
                host_broadcast(true);
                sync_space_rivalry();
            }
        }
        return;
    }
    g_together_save_suppressed = false;
    PersistedWorld loaded;
    if (loaded.decode(rec->data)) {
        bool switched_world = !g_race_store_world.empty() && g_race_store_world != w->world;
        g_host_persisted_applied = false;
        g_persisted = std::move(loaded);
        g_persisted_world = w->world;
        g_race_store_world = w->world;
        if (switched_world) {
            bool pres[kMaxPlayers];
            fill_present(pres);
            g_state.race.reset(current_stage());
            for (int i = 0; i < kMaxPlayers; i++)
                g_state.race.players[i].present = pres[i];
            g_state.inf.reset_stage();
            g_state.draft.reset_active();
            g_stage_rewarded_keys.clear();
            g_race_world = modes::current_world();
        }
        g_store_reads++;
        g_state.config = g_persisted.config;
        // BUG-2021: respect an explicit lobby BaseDistance edit; otherwise sync lobby config to the loaded save.
        if (g_lobby_dist_edited) {
            g_state.config.base_distance = g_lobby_config.base_distance;
            g_persisted.config.base_distance = g_lobby_config.base_distance;
            g_lobby_dist_edited = false;
        } else {
            g_lobby_config.base_distance = g_state.config.base_distance;
        }
        g_state.chronicle.history = g_persisted.history;
        apply_persisted_for_present_players();
        if (H && M)
            H->log(M, SK_INFO, "rivals: loaded persisted state for %s (preset=%s, rels=%u, chronicle=%u)",
                   w->world.c_str(), preset_name(g_state.config.preset()), (unsigned)g_persisted.rel_by_key.size(),
                   (unsigned)g_persisted.chronicle_by_key.size());
        if (is_host()) {
            host_broadcast();
            sync_space_rivalry();
        }
    }
}

static void disk_save(pstore::Store& s, int64_t now)
{
    if (!g_rivals_core_fix || !g_store_serial || g_store_serial != store::serial() || &s != store::world())
        return;
    if (g_protect_together_fix && g_together_save_suppressed)
        return; // BUG-1579: never write rivals.state into a loaded Together save
    maybe_apply_persisted_on_host_start();
    if (is_host())
        sync_persisted_from_state();
    // Write when non-default data exists OR when a record already exists on disk (BUG-1551: switching back to
    // AllTogether must overwrite the previous AllRivals record with a clean default record).
    bool had_record = s.get_world(kStoreFeature) != nullptr;
    if (!g_persisted.should_write(had_record))
        return;
    std::vector<std::string> owners;
    for (const auto& [kp, r] : g_persisted.rel_by_key) {
        (void)r;
        owners.push_back(kp.first);
        owners.push_back(kp.second);
    }
    for (const auto& [k, pts] : g_persisted.chronicle_by_key) {
        (void)pts;
        owners.push_back(k);
    }
    for (const auto& e : g_persisted.history) {
        if (!e.player_key.empty())
            owners.push_back(e.player_key);
    }
    store::mark_owners(s, "rivals.owner", owners, now);
    s.put_world(kStoreFeature, kStoreVer, g_persisted.encode());
    g_store_writes++;
}

static void disk_adopt(const std::string& from, const std::string& to)
{
    if (!g_rivals_core_fix)
        return;
    g_persisted.adopt_key(from, to);
    for (auto& e : g_state.chronicle.history) {
        if (e.player_key == from)
            e.player_key = to;
    }
    std::vector<std::pair<Stage, std::string>> adopt_rewards;
    for (const auto& rk : g_stage_rewarded_keys) {
        if (rk.second == from)
            adopt_rewards.push_back(rk);
    }
    for (const auto& rk : adopt_rewards) {
        g_stage_rewarded_keys.erase(rk);
        g_stage_rewarded_keys.insert({rk.first, to});
    }
    apply_persisted_for_present_players();
    if (is_host())
        host_broadcast();
}

static void disk_opened()
{
    if (!g_rivals_core_fix)
        return;
    // BUG-1551: load any existing "rivals.state" before disk_save() runs (do not just mark serial loaded).
    disk_load_if_opened();
}

static bool g_store_reg = store::add({kStoreFeature, disk_save, disk_adopt, disk_opened});

SESSION_STATE(
    "rivals.session", nullptr,
    [] {
        // BUG-2021: preserve the user's explicit lobby BaseDistance preference across offline -> Host startup.
        BaseDistance keep_dist = g_lobby_config.base_distance;
        bool keep_dist_edited = g_lobby_dist_edited;
        g_state.reset_all();
        g_lobby_config = Config{};
        g_lobby_config.base_distance = keep_dist;
        g_state.config.base_distance = keep_dist;
        g_lobby_dist_edited = keep_dist_edited;
        for (int i = 0; i < kMaxPlayers; i++)
            g_catchup_skipped[i] = false;
        g_together_save_suppressed = false;
        g_persisted = PersistedWorld{};
        g_persisted_world.clear();
        g_store_serial = 0;
        for (int i = 0; i < kMaxPlayers; i++)
            g_slot_keys[i].clear();
        g_pending_handoff = PersistedWorld{};
        g_has_pending_handoff = false;
        g_was_host = false;
        g_host_persisted_applied = false;
        g_stage_rewarded_keys.clear();
        g_race_world = 0;
        g_race_store_world.clear();
        g_last_active_stage = Stage::None;
        g_have_snapshot = false;
        g_fast_timers = false;
        g_fast_catchup_secs = 0.0;
        g_state.rel.break_delay_secs = kDefaultBreakNoticeSecs;
        g_state.rel.ally_break_grace_secs = kDefaultAllyBreakGraceSecs;
        g_state.rel.peace_truce_secs = kDefaultPeaceTruceSecs;
        g_state.rel.decline_cooldown_secs = kDefaultDeclineCooldownSecs;
        g_state.inf.protect_duration_secs = kDefaultProtectSecs;
        g_state.inf.npc_action_cooldown_secs = kDefaultNpcActionCooldownSecs;
        g_state.draft.timeout_secs = kDefaultDraftTimeoutSecs;
        g_last_broadcast = 0.0;
        g_last_tick_sync = 0.0;
        g_last_tick_now = 0.0;
    },
    []() -> size_t {
        return (g_have_snapshot ? 1 : 0) + (g_state.draft.active ? 1 : 0) + (g_state.race.catchup_active ? 1 : 0) +
               g_state.rel.proposals.size() + g_state.rel.break_notices.size() +
               g_persisted.payout_by_key.size() + g_stage_rewarded_keys.size();
    });

// ---- Space rivalry sync helper ----
static spaceext::Relation to_space_rel(Relation r)
{
    switch (r) {
    case Relation::Ally: return spaceext::Relation::Ally;
    case Relation::War: return spaceext::Relation::War;
    default: return spaceext::Relation::Neutral;
    }
}

static std::string render_rivals_event(uint8_t viewer, uint8_t code, uint8_t a, uint8_t b, int32_t value,
                                       const std::string& raw_text)
{
    if (value == -1 && raw_text.rfind("Rivals: ", 0) == 0)
        return std::string(tr("Rivals: ", "Соперники: ")) + localize_error_text(raw_text.substr(8));
    char buf[240];
    switch (code) {
    case wire::rivals::E_CONFIG: {
        if (a == 255) {
            Preset p = b <= (uint8_t)Preset::Custom ? (Preset)b : Preset::Custom;
            snprintf(buf, sizeof buf, "%s: %s", tr("Rivals preset", "Пресет Соперников"), tr_preset(p));
            return buf;
        }
        Stage s = (Stage)a;
        StageMode m = b == (uint8_t)StageMode::Rivals ? StageMode::Rivals : StageMode::Together;
        if (valid_stage(s)) {
            snprintf(buf, sizeof buf, "%s %s: %s", tr("Stage", "Этап"), tr_stage(s), tr_mode(m));
            return buf;
        }
        break;
    }
    case wire::rivals::E_REL: {
        std::string na = name_of(a), nb = name_of(b);
        if (value == (int32_t)RelAction::ProposeAlly) {
            if (viewer == b)
                snprintf(buf, sizeof buf, tr("%s proposed an alliance to you (F9 -> Rivals)",
                                             "%s предлагает вам союз (F9 -> Соперники)"),
                         na.c_str());
            else if (viewer == a)
                snprintf(buf, sizeof buf, tr("You proposed an alliance to %s", "Вы предложили союз: %s"), nb.c_str());
            else
                snprintf(buf, sizeof buf, tr("%s proposed an alliance to %s", "%s предлагает союз игроку %s"),
                         na.c_str(), nb.c_str());
            return buf;
        }
        if (value == (int32_t)RelAction::AcceptAlly) {
            snprintf(buf, sizeof buf, tr("%s and %s are now allies", "%s и %s теперь союзники"), na.c_str(),
                     nb.c_str());
            return buf;
        }
        if (value == (int32_t)RelAction::DeclineAlly) {
            snprintf(buf, sizeof buf, tr("%s declined alliance with %s", "%s отклонил(а) союз с %s"), na.c_str(),
                     nb.c_str());
            return buf;
        }
        if (value == (int32_t)RelAction::DeclareWar) {
            snprintf(buf, sizeof buf, tr("%s declared war on %s!", "%s объявляет войну игроку %s!"), na.c_str(),
                     nb.c_str());
            return buf;
        }
        if (value == (int32_t)RelAction::BreakAlly) {
            snprintf(buf, sizeof buf, tr("%s ends alliance with %s: war in %.0f s",
                                         "%s разрывает союз с %s: война через %.0f с"),
                     na.c_str(), nb.c_str(), g_state.rel.break_delay_secs);
            return buf;
        }
        if (value == (int32_t)RelAction::ProposePeace) {
            if (viewer == b)
                snprintf(buf, sizeof buf, tr("%s proposed peace to you (F9 -> Rivals)",
                                             "%s предлагает вам мир (F9 -> Соперники)"),
                         na.c_str());
            else if (viewer == a)
                snprintf(buf, sizeof buf, tr("You proposed peace to %s", "Вы предложили мир: %s"), nb.c_str());
            else
                snprintf(buf, sizeof buf, tr("%s proposed peace to %s", "%s предлагает мир игроку %s"), na.c_str(),
                         nb.c_str());
            return buf;
        }
        if (value == (int32_t)RelAction::AcceptPeace) {
            snprintf(buf, sizeof buf, tr("%s and %s signed peace", "%s и %s заключили мир"), na.c_str(), nb.c_str());
            return buf;
        }
        if (value == (int32_t)RelAction::DeclinePeace) {
            snprintf(buf, sizeof buf, tr("%s declined peace with %s", "%s отклонил(а) мир с %s"), na.c_str(),
                     nb.c_str());
            return buf;
        }
        if (value == 100) {
            snprintf(buf, sizeof buf, tr("%s and %s: alliance ended, now at war!",
                                         "%s и %s: союз истёк, началась война!"),
                     na.c_str(), nb.c_str());
            return buf;
        }
        if (value == 101) {
            snprintf(buf, sizeof buf, tr("%s cancelled the alliance break with %s",
                                         "%s отменил(а) разрыв союза с %s"),
                     na.c_str(), nb.c_str());
            return buf;
        }
        break;
    }
    case wire::rivals::E_INFLUENCE: {
        // b == 255: personal influence gain; b == 252: personal buy; b == 254: protect; b == 253: smooth; else TurnAgainst rival b
        if (b == 255 && value > 0) {
            std::string reason = raw_text;
            size_t lp = reason.find('('), rp = reason.rfind(')');
            if (lp != std::string::npos && rp != std::string::npos && rp > lp + 1)
                reason = reason.substr(lp + 1, rp - lp - 1);
            std::string tr_reason = i18n::tr(reason.c_str());
            if (viewer == a)
                snprintf(buf, sizeof buf, tr("You gained +%d influence (%s)", "Вы получили +%d влияния (%s)"),
                         (int)value, tr_reason.c_str());
            else
                snprintf(buf, sizeof buf, tr("%s +%d influence (%s)", "%s: +%d влияния (%s)"), name_of(a).c_str(),
                         (int)value, tr_reason.c_str());
            return buf;
        }
        if (b == 252) {
            Stage st = current_stage();
            if (viewer == a)
                snprintf(buf, sizeof buf, tr("You bought +%d influence (%d %s)", "Вы купили +%d влияния (%d %s)"),
                         (int)kInfluenceBuyGain, (int)value, stage_currency_label(st));
            else
                snprintf(buf, sizeof buf, tr("%s bought +%d influence (%d %s)", "%s купил(а) +%d влияния (%d %s)"),
                         name_of(a).c_str(), (int)kInfluenceBuyGain, (int)value, stage_currency_label(st));
            return buf;
        }
        Stage st = current_stage();
        std::string fname = npc_display_name(st, viewer, (uint32_t)value);
        if (b == 254) {
            snprintf(buf, sizeof buf, tr("%s protected bond with %s (%.0f s)", "%s защитил(а) союз с %s (%.0f с)"),
                     name_of(a).c_str(), fname.c_str(), g_state.inf.protect_duration_secs);
            return buf;
        }
        if (b == 253) {
            snprintf(buf, sizeof buf, tr("%s smoothed over relations with %s", "%s улучшил(а) отношения с %s"),
                     name_of(a).c_str(), fname.c_str());
            return buf;
        }
        if (valid_player(b)) {
            snprintf(buf, sizeof buf, tr("%s turned %s against %s", "%s настроил(а) %s против %s"),
                     name_of(a).c_str(), fname.c_str(), name_of(b).c_str());
            return buf;
        }
        break;
    }
    case wire::rivals::E_RACE: {
        if (b == 0) {
            if (value == 1)
                return tr("All remaining players finished! Ready to advance to the next stage.",
                          "Все оставшиеся игроки финишировали! Можно переходить к следующему этапу.");
            return tr("Catch-up timer ended! Ready to advance to the next stage.",
                      "Таймер догона истёк! Можно переходить к следующему этапу.");
        }
        Stage st = g_state.race.stage != Stage::None ? g_state.race.stage : current_stage();
        if (b == 1) {
            if (value > 0) {
                if (st == Stage::Tribe && valid_player(a)) {
                    const auto& wp = g_state.race.players[a];
                    int need = wp.extra >= 1.0f ? (int)wp.extra : std::max(1, (int)wp.stat_b / 2 + 1);
                    snprintf(buf, sizeof buf, "%s %s %s (%s %.0f, %s %d)! %d %s", name_of(a).c_str(),
                             tr("wins the", "побеждает на этапе"), tr_stage(st), tr("cap.", "захв."), wp.primary,
                             tr("goal", "цель"), need, (int)value, tr("s left to catch up", "с на завершение"));
                    return buf;
                }
                snprintf(buf, sizeof buf, tr("%s wins the %s stage! %d s left to catch up",
                                             "%s побеждает на этапе %s! Осталось %d с на завершение"),
                         name_of(a).c_str(), tr_stage(st), (int)value);
                return buf;
            }
            snprintf(buf, sizeof buf, tr("%s wins the %s stage!", "%s побеждает на этапе %s!"), name_of(a).c_str(),
                     tr_stage(st));
            return buf;
        }
        snprintf(buf, sizeof buf, tr("%s finished the %s stage (#%u)", "%s завершил(а) этап %s (#%u)"),
                 name_of(a).c_str(), tr_stage(st), (unsigned)b);
        return buf;
    }
    case wire::rivals::E_DRAFT: {
        if (b == 250) {
            if (viewer == a)
                snprintf(buf, sizeof buf, tr("Draft started! Rivals are copying items from you (%d s)",
                                             "Драфт начался! Соперники копируют награды у вас (%d с)"),
                         (int)value);
            else
                snprintf(buf, sizeof buf,
                         tr("Draft started! Copy items from %s (%d s) (F9 -> Rivals)",
                            "Драфт начался! Скопируйте награды у %s (%d с) (F9 -> Соперники)"),
                         name_of(a).c_str(), (int)value);
            return buf;
        }
        if (b == 251) {
            if (viewer == a)
                return tr("You skipped remaining draft picks", "Вы пропустили оставшиеся выборы драфта");
            snprintf(buf, sizeof buf, tr("%s skipped remaining draft picks", "%s пропустил(а) оставшиеся выборы драфта"),
                     name_of(a).c_str());
            return buf;
        }
        if (b == 252)
            return tr("Draft finished!", "Драфт завершён!");
        if (valid_player(a) && valid_player(b)) {
            std::string item = raw_text;
            if (viewer == a)
                snprintf(buf, sizeof buf, tr("You copied %s (%s +%d)", "Вы взяли: %s (%s +%d)"), item.c_str(),
                         name_of(b).c_str(), (int)value);
            else if (viewer == b)
                snprintf(buf, sizeof buf, tr("%s copied %s (you +%d)", "%s взял(а): %s (вам +%d)"), name_of(a).c_str(),
                         item.c_str(), (int)value);
            else
                snprintf(buf, sizeof buf, tr("%s copied %s (%s +%d)", "%s взял(а): %s (%s +%d)"), name_of(a).c_str(),
                         item.c_str(), name_of(b).c_str(), (int)value);
            return buf;
        }
        break;
    }
    case wire::rivals::E_CHRONICLE: {
        std::string reason = raw_text;
        size_t lp = reason.find('('), rp = reason.rfind(')');
        if (lp != std::string::npos && rp != std::string::npos && rp > lp + 1)
            reason = reason.substr(lp + 1, rp - lp - 1);
        std::string tr_reason = i18n::tr(reason.c_str());
        snprintf(buf, sizeof buf, tr("Chronicle: %s +%d (%s)", "Хроника: %s +%d (%s)"), name_of(a).c_str(),
                 (int)value, tr_reason.c_str());
        return buf;
    }
    default:
        break;
    }
    return raw_text;
}

void sync_space_rivalry()
{
    if (!g_rivals_core_fix || !connected())
        return;
    if (current_stage() != Stage::Space) {
        // BUG-1680: clear sticky Space Rivals flag whenever not in Space so it never breaks non-Space Together stages.
        spaceext::set_rivals(false);
        return;
    }
    bool sp_rivals = g_state.config.stage_is_rivals(Stage::Space);
    std::vector<std::tuple<uint8_t, uint8_t, spaceext::Relation>> rels;
    for (int i = 0; i < kRelPairs; i++) {
        auto [a, b] = pair_from_index(i);
        rels.push_back({a, b, to_space_rel(g_state.rel.get(a, b))});
    }
    rivalry::sync_from_rivals(sp_rivals, rels);
}

// ---- Host action handlers ----
static std::string host_apply_relation(uint8_t actor, uint8_t target, RelAction action)
{
    if (!g_rivals_core_fix)
        return "rivals.core is off";
    if (!is_host())
        return "not host";
    if (g_together_relations_guard &&
        !can_change_relations(g_state.config.any_rivals(), current_stage(), active_in_stage()))
        return "Player relations are only active in Rivals stages";
    std::string ev;
    double now = now_s();
    std::string err = g_state.rel.apply_action(actor, target, action, now, &ev);
    if (!err.empty())
        return err;
    // Map outcome to canonical RelAction code so mutual ProposeAlly/ProposePeace render as allied/peace on all peers.
    int32_t ev_val = (int32_t)action;
    if (ev == "allied")
        ev_val = (int32_t)RelAction::AcceptAlly;
    else if (ev == "peace")
        ev_val = (int32_t)RelAction::AcceptPeace;
    else if (ev == "war")
        ev_val = (int32_t)RelAction::DeclareWar;
    else if (ev == "break_cancelled")
        ev_val = 101;
    std::string msg = render_rivals_event(0, wire::rivals::E_REL, actor, target, ev_val, "");

    host_broadcast();
    if (!msg.empty()) {
        emit_notice(msg);
        send_event_to_guests(wire::rivals::E_REL, actor, target, ev_val, msg);
    }
    sync_space_rivalry();
    return "";
}

static std::string host_apply_influence(uint8_t actor, InfluenceAction action, uint32_t npc_id, uint8_t rival_id)
{
    if (!g_rivals_core_fix)
        return "rivals.core is off";
    if (!is_host())
        return "not host";
    if (!valid_player(actor))
        return "invalid player";
    double now = now_s();
    std::string err;
    uint8_t ev_b = rival_id;
    int32_t ev_val = (int32_t)npc_id;
    int32_t cost_out = 0;
    switch (action) {
    case InfluenceAction::Buy: {
        Stage st = current_stage();
        auto* hk = active_stage_hooks(st);
        // BUG-1623: distinguish Together stage from inactive/Cell stage so players do not see "only during an active stage" while playing.
        if (g_together_relations_guard && valid_stage(st) && st != Stage::Cell && !stage_is_rivals(st))
            return "Influence is only available in Rivals stages";
        // BUG-1579 / RTS-11: require an active Rivals non-Cell stage with a registered resource-charging hook.
        if (!can_buy_influence_in_stage(st, hk && hk->on_buy_influence, stage_is_rivals(st)))
            return "Influence can only be bought during an active stage";
        // GD-41 (BUG-1817): block buying Influence once Catch-up or Draft has started so players cannot dump
        // leftover stage currency into Influence after the race is over.
        if (g_state.race.catchup_active || g_state.race.stage_finished || g_state.draft.active)
            return "Cannot buy influence after stage race ended";
        int32_t next_price = g_state.inf.buy_cost(actor);
        if (!hk->on_buy_influence(actor, next_price, kInfluenceBuyGain))
            return "insufficient resources to buy influence";
        if (!g_state.inf.buy(actor, cost_out))
            return "buy failed";
        ev_b = 252;
        ev_val = stage_influence_buy_price(st, cost_out);
        break;
    }
    case InfluenceAction::TurnAgainst: {
        Stage st = current_stage();
        auto* cb = active_npc_cb(st);
        if (!cb || !stage_is_rivals(st))
            return "influence actions require an active rivals stage";
        if (npc_id == 0)
            return "invalid npc faction";
        err = g_state.inf.spend_turn_against(actor, npc_id, rival_id, now);
        if (!err.empty())
            return err;
        if (!(*cb)(st, action, actor, npc_id, rival_id)) {
            g_state.inf.earn(actor, kCostTurnAgainst);
            g_state.inf.clear_npc_action_cooldown(actor, InfluenceAction::TurnAgainst, npc_id);
            return "npc rejected turn against";
        }
        ev_b = rival_id;
        ev_val = (int32_t)npc_id;
        break;
    }
    case InfluenceAction::Protect: {
        Stage st = current_stage();
        auto* cb = active_npc_cb(st);
        if (!cb || !stage_is_rivals(st))
            return "influence actions require an active rivals stage";
        if (npc_id == 0)
            return "invalid npc faction";
        err = g_state.inf.can_spend_protect(actor);
        if (!err.empty())
            return err;
        // BUG-1551: if the active stage exposes live NPC diplomacy status, verify actor is allied / allowed to protect.
        // Shared-planet stages (Tribe, Civ) expose the full NPC list when active; stage callbacks also fail closed.
        if (auto* hk = active_stage_hooks(st); hk && hk->on_npc_ui_list) {
            auto entries = hk->on_npc_ui_list(actor);
            bool found = false;
            bool ok_protect = false;
            for (const auto& e : entries) {
                if (e.npc_id == npc_id) {
                    found = true;
                    ok_protect = e.can_protect || e.allied;
                    break;
                }
            }
            if (found && !ok_protect)
                return "must be allied with faction to protect";
            if (!found && !entries.empty() && (st == Stage::Tribe || st == Stage::Civ))
                return "unknown faction";
        }
        err = g_state.inf.try_spend_protect(actor, npc_id, now, [&] {
            return (*cb)(st, action, actor, npc_id, 255);
        });
        if (!err.empty())
            return err;
        ev_b = 254;
        ev_val = (int32_t)npc_id;
        break;
    }
    case InfluenceAction::SmoothOver: {
        Stage st = current_stage();
        auto* cb = active_npc_cb(st);
        if (!cb || !stage_is_rivals(st))
            return "influence actions require an active rivals stage";
        if (npc_id == 0)
            return "invalid npc faction";
        // GD-41 (BUG-1817): SmoothOver is strictly for hostile NPC factions (never spam-befriending Neutral NPCs).
        if (auto* hk = active_stage_hooks(st); hk && hk->on_npc_ui_list) {
            auto entries = hk->on_npc_ui_list(actor);
            bool found = false;
            bool hostile = false;
            for (const auto& e : entries) {
                if (e.npc_id == npc_id) {
                    found = true;
                    hostile = e.hostile;
                    break;
                }
            }
            if (found && !hostile)
                return "target faction is not hostile";
            if (!found && !entries.empty() && (st == Stage::Tribe || st == Stage::Civ))
                return "unknown faction";
        }
        err = g_state.inf.spend_smooth_over(actor, npc_id, now);
        if (!err.empty())
            return err;
        if (!(*cb)(st, action, actor, npc_id, 255)) {
            g_state.inf.earn(actor, kCostSmoothOver);
            g_state.inf.clear_npc_action_cooldown(actor, InfluenceAction::SmoothOver, npc_id);
            return "npc rejected smooth over";
        }
        ev_b = 253;
        ev_val = (int32_t)npc_id;
        break;
    }
    default:
        return "unknown influence action";
    }
    host_broadcast();
    // BUG-1798 (DESIGN-07): deliver Influence notices strictly to involved players
    // (Buy/Protect/SmoothOver -> actor only; TurnAgainst -> actor + rival_id, never uninvolved rivals).
    if (C.sess) {
        for (const auto& p : C.sess->players()) {
            if (!should_receive_influence_event(action, actor, rival_id, p.id))
                continue;
            std::string msg = render_rivals_event(p.id, wire::rivals::E_INFLUENCE, actor, ev_b, ev_val, "");
            if (msg.empty())
                continue;
            if (p.id == 0)
                emit_notice(msg);
            else
                send_event_to(p.id, wire::rivals::E_INFLUENCE, actor, ev_b, ev_val, msg);
        }
    }
    return "";
}

// CC-25: Re-check unanimous catch-up skips whenever a player skips, finishes, or disconnects.
static bool host_maybe_end_catchup_from_skips()
{
    if (!g_rivals_core_fix || !is_host())
        return false;
    if (!all_remaining_catchup_skipped(g_state.race, g_catchup_skipped))
        return false;
    for (int i = 0; i < kMaxPlayers; i++)
        g_catchup_skipped[i] = false;
    g_state.race.catchup_active = false;
    g_state.race.catchup_remaining_secs = 0.0;
    g_state.race.stage_finished = true;
    if (!valid_player(g_state.race.winner) || !g_state.race.players[g_state.race.winner].present ||
        g_state.race.players[g_state.race.winner].finish_rank == 0)
        g_state.race.winner = g_state.race.best_present_finisher();
    host_broadcast(true);
    if (valid_player(g_state.race.winner) && g_state.race.players[g_state.race.winner].present) {
        std::string msg = render_rivals_event(0, wire::rivals::E_RACE, g_state.race.winner, 0, 0, "");
        emit_notice(msg);
        send_event_to_guests(wire::rivals::E_RACE, g_state.race.winner, 0, 0, msg);
        if (auto* hk = active_stage_hooks(g_state.race.stage); hk && hk->on_stage_race_end)
            hk->on_stage_race_end(g_state.race.winner);
    }
    return true;
}

static std::string host_apply_catchup_skip(uint8_t actor)
{
    if (!g_rivals_core_fix)
        return "rivals.core is off";
    if (!is_host())
        return "not host";
    if (!valid_player(actor))
        return "invalid player";
    if (!g_state.race.catchup_active || g_state.race.players[actor].finish_rank > 0)
        return "";
    g_catchup_skipped[actor] = true;
    if (!host_maybe_end_catchup_from_skips()) {
        char buf[160];
        if (actor == 0)
            emit_notice(tr("You skipped the catch-up timer", "Вы пропустили таймер догона"));
        else {
            snprintf(buf, sizeof buf, tr("%s skipped the catch-up timer", "%s пропустил(а) таймер догона"),
                     name_of(actor).c_str());
            emit_notice(buf);
        }
    }
    return "";
}

static std::string request_catchup_skip()
{
    if (!g_rivals_core_fix)
        return "rivals.core is off";
    if (is_host())
        return host_apply_catchup_skip(0);
    if (is_guest()) {
        if (!peer_reads_rivals(0))
            return "host does not support MSG_RIVALS";
        uint8_t me = my_id();
        if (valid_player(me))
            g_catchup_skipped[me] = true;
        wire::rivals::DraftReq req{1, kCatchupSkipItemId};
        net::Writer w;
        w.u8(wire::rivals::K_DRAFT_REQ);
        req.write(w);
        C.sess->send_reliable_to(0, net::MSG_RIVALS, w);
        g_tx++;
        emit_notice(tr("You skipped the catch-up timer", "Вы пропустили таймер догона"));
        return "";
    }
    return "not connected";
}

static std::string host_apply_draft(uint8_t actor, bool skip, uint32_t item_id)
{
    if (!g_rivals_core_fix)
        return "rivals.core is off";
    if (!is_host())
        return "not host";
    // CC-28: run read-only stage pre-check BEFORE g_state.draft.pick consumes a pick or pays winner DNA (GD-53).
    if (!skip && g_state.draft.active) {
        if (auto* hk = active_stage_hooks(g_state.draft.stage); hk && hk->can_draft_pick) {
            for (const auto& it : g_state.draft.items) {
                if (it.id == item_id) {
                    std::string pre_err = hk->can_draft_pick(actor, it.id, it.kind, it.label);
                    if (!pre_err.empty())
                        return pre_err;
                    break;
                }
            }
        }
    }
    int32_t payout = 0;
    std::string err = skip ? g_state.draft.skip(actor) : g_state.draft.pick(actor, item_id, &payout);
    if (!err.empty())
        return err;
    uint8_t ev_b = skip ? 251 : g_state.draft.winner;
    int32_t ev_val = skip ? 0 : payout;
    std::string raw;
    if (!skip) {
        for (const auto& it : g_state.draft.items) {
            if (it.id == item_id) {
                raw = it.label;
                if (auto* hk = active_stage_hooks(g_state.draft.stage); hk && hk->on_draft_pick)
                    hk->on_draft_pick(actor, it.id, it.kind, it.label);
                break;
            }
        }
        if (raw.empty())
            raw = "#" + std::to_string((unsigned)item_id);
    }
    host_broadcast();
    std::string host_msg = render_rivals_event(0, wire::rivals::E_DRAFT, actor, ev_b, ev_val, raw);
    emit_notice(host_msg);
    send_event_to_guests(wire::rivals::E_DRAFT, actor, ev_b, ev_val, raw.empty() ? host_msg : raw);
    return "";
}

// ---- Public lifecycle ----
void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    g_state.reset_all();
    g_lobby_config = Config{};
    g_lobby_dist_edited = false;
    for (int i = 0; i < kMaxPlayers; i++)
        g_catchup_skipped[i] = false;
    g_together_save_suppressed = false;
    g_have_snapshot = false;
    g_fast_timers = false;
    g_fast_catchup_secs = 0.0;
    g_state.rel.ally_break_grace_secs = kDefaultAllyBreakGraceSecs;
    g_state.rel.peace_truce_secs = kDefaultPeaceTruceSecs;
    g_state.rel.decline_cooldown_secs = kDefaultDeclineCooldownSecs;
    g_state.inf.npc_action_cooldown_secs = kDefaultNpcActionCooldownSecs;
    g_store_serial = 0;
    for (int i = 0; i < kMaxPlayers; i++)
        g_slot_keys[i].clear();
    g_pending_handoff = PersistedWorld{};
    g_has_pending_handoff = false;
    g_was_host = false;
    g_host_persisted_applied = false;
    g_stage_rewarded_keys.clear();
    g_race_world = 0;
    g_race_store_world.clear();
    g_last_active_stage = Stage::None;
    g_last_tick_now = 0.0;
    if (H && M)
        H->log(M, SK_INFO, "rivals: initialized (rivals.core=%d)", (int)g_rivals_core_fix);
}

void tick(double now)
{
    if (!g_rivals_core_fix)
        return;
    disk_load_if_opened();
    maybe_apply_persisted_on_host_start();
    if (!connected()) {
        g_last_tick_now = now;
        return;
    }

    double dt = (g_last_tick_now > 0.0 && now > g_last_tick_now) ? std::min(1.0, now - g_last_tick_now) : 0.0;
    g_last_tick_now = now;

    // GD-03 (BUG-1817): pause competitive Civ Rivals timers while Host's City Planner pause is actively holding Civ.
    const bool planner_frozen = C.mode && C.mode() == modes::kCiv && active_in_mode(modes::kCiv) &&
                                host_busy::civ_planner_holding();
    if (planner_frozen && dt > 0.0)
        g_state.shift_timers(dt);

    if (is_host()) {
        bool dirty = false;
        if (!planner_frozen && dt > 0.0 && C.sess) {
            // GD-17 (BUG-1817): keep offline break notices and NPC protections ticking while a player is disconnected.
            std::map<std::string, uint8_t> online_keys;
            for (const auto& p : C.sess->players()) {
                if (!valid_player(p.id))
                    continue;
                std::string k = store::key_of(p.id);
                if (!k.empty())
                    online_keys[k] = p.id;
            }
            g_persisted.tick_offline_timers(dt, online_keys);
        }
        auto expired_breaks = g_state.rel.tick(now);
        for (const auto& bn : expired_breaks) {
            dirty = true;
            std::string msg = render_rivals_event(0, wire::rivals::E_REL, bn.a, bn.b, 100, "");
            emit_notice(msg);
            send_event_to_guests(wire::rivals::E_REL, bn.a, bn.b, 100, msg);
            sync_space_rivalry();
        }
        if (g_state.inf.tick(now))
            dirty = true;
        if (g_state.race.tick(now)) {
            dirty = true;
            if (valid_player(g_state.race.winner) && g_state.race.players[g_state.race.winner].present) {
                std::string msg = render_rivals_event(0, wire::rivals::E_RACE, g_state.race.winner, 0, 0, "");
                emit_notice(msg);
                send_event_to_guests(wire::rivals::E_RACE, g_state.race.winner, 0, 0, msg);
                if (auto* hk = active_stage_hooks(g_state.race.stage); hk && hk->on_stage_race_end)
                    hk->on_stage_race_end(g_state.race.winner);
            }
        }
        if (g_state.draft.tick(now)) {
            dirty = true;
            std::string msg = render_rivals_event(0, wire::rivals::E_DRAFT, g_state.draft.winner, 252,
                                                  g_state.draft.winner_payout, "");
            emit_notice(msg);
            send_event_to_guests(wire::rivals::E_DRAFT, g_state.draft.winner, 252, g_state.draft.winner_payout, msg);
        }
        if (dirty)
            host_broadcast();
        else if (now - g_last_broadcast >= 5.0)
            host_broadcast(false);
    } else {
        // Guest updates local countdown display smoothly between host snapshots
        if (now - g_last_tick_sync >= 0.1) {
            g_last_tick_sync = now;
            for (auto& b : g_state.rel.break_notices)
                b.remaining_secs = std::max(0.0, b.expires_at - now);
            for (auto& p : g_state.inf.protections)
                p.remaining_secs = std::max(0.0, p.expires_at - now);
            if (g_state.race.catchup_active)
                g_state.race.catchup_remaining_secs = std::max(0.0, g_state.race.catchup_ends_at - now);
            if (g_state.draft.active)
                g_state.draft.remaining_secs = std::max(0.0, g_state.draft.ends_at - now);
        }
    }
}

void on_message(uint8_t from, net::Reader& r)
{
    if (!g_rivals_core_fix)
        return;
    uint8_t kind = r.u8();
    if (!r.ok()) {
        g_bad++;
        return;
    }
    if (kind == wire::rivals::K_SNAPSHOT) {
        // Guests accept authoritative snapshots ONLY from host (player 0).
        if (!is_guest() || from != 0)
            return;
        wire::rivals::Snapshot sn;
        if (!sn.read(r)) {
            g_bad++;
            return;
        }
        sn.apply_to(g_state, now_s());
        if (!g_state.race.catchup_active) {
            for (int i = 0; i < kMaxPlayers; i++)
                g_catchup_skipped[i] = false;
        }
        g_have_snapshot = true;
        g_rx++;
        sync_space_rivalry();
        return;
    }
    if (kind == wire::rivals::K_EVENT) {
        if (!is_guest() || from != 0)
            return;
        wire::rivals::Event ev;
        if (!ev.read(r)) {
            g_bad++;
            return;
        }
        g_rx++;
        // BUG-1691: render localized per-recipient notice from structured (code, a, b, value) instead of Host's locale.
        std::string rendered = render_rivals_event(my_id(), ev.code, ev.a, ev.b, ev.value, ev.text);
        if (!rendered.empty())
            emit_notice(rendered);
        return;
    }
    if (!is_host() || from == 0 || !valid_player(from))
        return;
    if (kind == wire::rivals::K_REL_REQ) {
        wire::rivals::RelReq req;
        if (!req.read(r)) {
            g_bad++;
            return;
        }
        g_rx++;
        std::string err = host_apply_relation(from, req.target, (RelAction)req.action);
        if (!err.empty())
            send_event_to(from, wire::rivals::E_REL, from, req.target, -1, "Rivals: " + err);
    } else if (kind == wire::rivals::K_INF_REQ) {
        wire::rivals::InfReq req;
        if (!req.read(r)) {
            g_bad++;
            return;
        }
        g_rx++;
        std::string err = host_apply_influence(from, (InfluenceAction)req.action, req.npc_id, req.rival_id);
        if (!err.empty())
            send_event_to(from, wire::rivals::E_INFLUENCE, from, req.rival_id, -1, "Rivals: " + err);
    } else if (kind == wire::rivals::K_DRAFT_REQ) {
        wire::rivals::DraftReq req;
        if (!req.read(r)) {
            g_bad++;
            return;
        }
        g_rx++;
        std::string err = (req.skip != 0 && req.item_id == kCatchupSkipItemId && !g_state.draft.active &&
                           g_state.race.catchup_active)
                              ? host_apply_catchup_skip(from)
                              : host_apply_draft(from, req.skip != 0, req.item_id);
        if (!err.empty())
            send_event_to(from, wire::rivals::E_DRAFT, from, 0, -1, "Rivals: " + err);
    } else {
        g_bad++;
    }
}

void on_player_join(uint8_t id)
{
    if (!g_rivals_core_fix || !is_host())
        return;
    if (valid_player(id)) {
        g_slot_keys[id] = store::key_of(id);
        g_catchup_skipped[id] = false;
        g_state.race.players[id].player_id = id;
        g_state.race.players[id].present = true;
    }
    apply_persisted_for_present_players();
    host_broadcast(true);
    sync_space_rivalry();
}

void on_player_leave(uint8_t id)
{
    if (!g_rivals_core_fix || !is_host())
        return;
    bool race_ended = false;
    bool draft_ended = false;
    uint8_t race_winner = g_state.race.winner;
    uint8_t draft_winner = g_state.draft.winner;
    int32_t draft_payout = g_state.draft.winner_payout;
    if (valid_player(id)) {
        g_catchup_skipped[id] = false;
        // CORE-03 / GD-17 (BUG-1817): persist departing player's full Rivals state (relations, break notices,
        // Influence, protections, finish rank, draft payout, Chronicle) under their stable key before clearing slot.
        persist_slot_before_leave(id);
        sync_persisted_from_state();
        bool pres[kMaxPlayers];
        fill_present(pres);
        for (int i = 0; i < kMaxPlayers; i++)
            g_state.race.players[i].present = pres[i];
        int rem_active = active_player_count();
        // BUG-1682: always invoke race.on_player_leave even when rem_active < 2 so Host is never softlocked in a 300 s catch-up timer.
        race_ended = g_state.race.on_player_leave(id, rem_active);
        race_winner = g_state.race.winner;
        if (g_state.draft.active) {
            bool was_active = g_state.draft.active;
            draft_winner = g_state.draft.winner;
            draft_payout = g_state.draft.winner_payout;
            if (g_state.draft.winner == id) {
                // H2-2: departing draft winner ends the active draft cleanly instead of pointing at a vacated slot.
                g_state.draft.reset_active();
                draft_ended = was_active;
            } else {
                g_state.draft.skip(id);
                draft_ended = was_active && !g_state.draft.active;
                draft_winner = g_state.draft.winner;
                draft_payout = g_state.draft.winner_payout;
            }
        }
        // Always clear the departed slot (including finish_rank, finished_count, winner promotion, and
        // catch-up reset when no connected finishers remain) so race end / Draft never fires on an offline
        // slot or hands victory & payout to a newcomer reusing slot id.
        g_state.clear_player_slot(id);
        if (race_winner == id)
            race_winner = g_state.race.winner;
        if (race_ended && (!valid_player(race_winner) || !g_state.race.players[race_winner].present))
            race_ended = false;
    }
    host_broadcast(true);
    if (race_ended && valid_player(race_winner)) {
        std::string msg = render_rivals_event(0, wire::rivals::E_RACE, race_winner, 0, 1, "");
        emit_notice(msg);
        send_event_to_guests(wire::rivals::E_RACE, race_winner, 0, 1, msg);
        if (auto* hk = active_stage_hooks(g_state.race.stage); hk && hk->on_stage_race_end)
            hk->on_stage_race_end(race_winner);
    } else {
        // CC-25: if the leaving player was the last non-skipping unfinished player, end catch-up immediately.
        host_maybe_end_catchup_from_skips();
    }
    if (draft_ended) {
        std::string msg = render_rivals_event(0, wire::rivals::E_DRAFT, draft_winner, 252, draft_payout, "");
        emit_notice(msg);
        send_event_to_guests(wire::rivals::E_DRAFT, draft_winner, 252, draft_payout, msg);
    }
}

LIFECYCLE_HOOK("rivals.player", lifecycle::kPlayerJoin | lifecycle::kPlayerLeave, 0,
               [](const lifecycle::Ctx& c) {
                   if (c.event == lifecycle::kPlayerJoin)
                       on_player_join(c.player);
                   else
                       on_player_leave(c.player);
               },
               false);

void on_stage_change(uint32_t from_mode, uint32_t to_mode)
{
    if (!g_rivals_core_fix)
        return;
    Stage to_s = stage_from_mode(to_mode);
    if (valid_stage(to_s)) {
        g_last_active_stage = to_s;
        uint32_t cur_world = modes::current_world();
        std::string cur_store_world = store::world() ? store::world()->world : std::string();
        bool same_store_world =
            !cur_store_world.empty() && !g_race_store_world.empty() && cur_store_world == g_race_store_world;
        // BUG-1694: Spore returns from editors via kEdit -> kLoad -> Stage; treat kLoad into the same store world as non-reset.
        bool from_editor_or_load = (from_mode == modes::kEditor || from_mode == modes::kEdit ||
                                    (from_mode == modes::kLoad && (same_store_world || cur_world == g_race_world)));
        bool world_changed = !from_editor_or_load && cur_world != 0 && g_race_world != 0 && cur_world != g_race_world;
        if (world_changed) {
            g_persisted.payout_by_key.clear();
            g_persisted.finish_rank_by_key.clear();
            g_persisted.protections_by_key.clear();
            g_stage_rewarded_keys.clear();
        }
        if (cur_world != 0)
            g_race_world = cur_world;
        // BUG-1551 / EARLY-04: compare against g_state.race.stage so Stage -> Editor -> Stage never wipes race/inf,
        // while switching to a genuinely different world/save resets race and stage-scoped influence.
        if (is_host()) {
            bool pres[kMaxPlayers];
            fill_present(pres);
            if (g_state.on_stage_enter(to_s, pres, world_changed)) {
                for (int i = 0; i < kMaxPlayers; i++)
                    g_catchup_skipped[i] = false;
                g_persisted.finish_rank_by_key.clear();
                g_persisted.protections_by_key.clear();
                for (auto& [k, si] : g_persisted.inf_by_key) {
                    if (si.balance > kMaxInfluenceCarryover)
                        si.balance = kMaxInfluenceCarryover;
                    si.buys = 0;
                    si.stage = to_s;
                }
                host_broadcast(true);
            }
        }
        if (to_s == Stage::Space)
            sync_space_rivalry();
        else
            spaceext::set_rivals(false); // BUG-1680: clear sticky Space Rivals flag outside Space
    } else if (to_mode != modes::kEditor && to_mode != modes::kEdit && to_mode != modes::kLoad) {
        g_last_active_stage = Stage::None;
        spaceext::set_rivals(false); // BUG-1680: clear sticky Space Rivals flag on menu/exit
    }
}

// ---- Public API ----
bool enabled() { return g_rivals_core_fix; }
Stage current_stage()
{
    if (!C.mode)
        return Stage::None;
    uint32_t m = C.mode();
    Stage s = stage_from_mode(m);
    if (valid_stage(s)) {
        g_last_active_stage = s;
        return s;
    }
    if (m == modes::kEditor || m == modes::kEdit || m == modes::kLoad)
        return g_last_active_stage;
    g_last_active_stage = Stage::None;
    return Stage::None;
}
bool stage_is_rivals(Stage s)
{
    return g_rivals_core_fix && !(g_protect_together_fix && g_together_save_suppressed) && g_state.config.stage_is_rivals(s);
}
bool active_in_stage() { return stage_is_rivals(current_stage()); }
bool active_in_mode(uint32_t mode) { return stage_is_rivals(stage_from_mode(mode)); }
const Config& config() { return g_state.config; }
bool lobby_any_rivals() { return g_rivals_core_fix && g_lobby_config.any_rivals(); }
Preset lobby_preset() { return g_lobby_config.preset(); }
BaseDistance base_distance() { return g_state.config.base_distance; }

bool set_stage_mode(Stage s, StageMode m, bool force)
{
    if (!g_rivals_core_fix || !valid_stage(s))
        return false;
    if (connected() && !is_host())
        return false;
    const bool started = settings::started();
    // BUG-1797 (DESIGN-02): lock active and past stages in UI once a world/session has started
    // (console/lab commands pass force=true to configure loaded fixture worlds).
    if (!force && stage_locked_mid_session(s, current_stage(), started))
        return false;
    g_together_save_suppressed = false;
    Preset prev_preset = g_state.config.preset();
    g_state.config.set_stage_mode(s, m);
    if (!started)
        g_lobby_config.set_stage_mode(s, m);
    Preset new_preset = g_state.config.preset();
    // BUG-1797 (DESIGN-02): only reset cross-stage relations when no Rivals stages remain.
    if (g_together_relations_guard && !g_state.config.any_rivals())
        g_state.rel.reset();
    // BUG-1797 (DESIGN-15): before start, toggling all 5 stages individually into AllRivals or AllTogether syncs the preset.
    if (!started && new_preset != prev_preset &&
        (new_preset == Preset::AllRivals || new_preset == Preset::AllTogether))
        settings::apply_mode_preset(new_preset == Preset::AllRivals, force);
    if (is_host()) {
        host_broadcast(true);
        std::string msg = std::string("Stage ") + stage_name(s) + " set to " + mode_name(m);
        send_event_to_guests(wire::rivals::E_CONFIG, (uint8_t)s, (uint8_t)m, 0, msg);
        if (s == Stage::Space)
            sync_space_rivalry();
    }
    return true;
}

bool set_preset(Preset p, bool force)
{
    if (!g_rivals_core_fix || (connected() && !is_host()))
        return false;
    const bool started = settings::started();
    // BUG-1797 (DESIGN-02): never rewrite Scope::Session settings or locked active/past stages from UI mid-session
    // (console/lab commands pass force=true).
    if (!force && started)
        return false;
    g_together_save_suppressed = false;
    g_state.config.apply_preset(p);
    if (!started)
        g_lobby_config.apply_preset(p);
    if (g_together_relations_guard && !g_state.config.any_rivals())
        g_state.rel.reset(); // BUG-1623: switching preset to All together clears stale War/proposals
    // BUG-1558: automatically apply matching default Settings preset for All rivals / All together (never Custom)
    if (p == Preset::AllRivals || p == Preset::AllTogether)
        settings::apply_mode_preset(p == Preset::AllRivals, force);
    if (is_host()) {
        host_broadcast(true);
        std::string msg = std::string("Rivals preset: ") + preset_name(p);
        send_event_to_guests(wire::rivals::E_CONFIG, 255, (uint8_t)p, 0, msg);
        sync_space_rivalry();
    }
    return true;
}

bool set_catchup_secs(uint16_t secs)
{
    if (!g_rivals_core_fix || (connected() && !is_host()))
        return false;
    g_state.config.catchup_secs = secs;
    g_state.config.clamp();
    g_lobby_config.catchup_secs = g_state.config.catchup_secs;
    if (is_host())
        host_broadcast(true);
    return true;
}

bool set_draft_picks(uint8_t picks)
{
    if (!g_rivals_core_fix || (connected() && !is_host()))
        return false;
    g_state.config.draft_picks = picks;
    g_state.config.clamp();
    g_lobby_config.draft_picks = g_state.config.draft_picks;
    if (is_host())
        host_broadcast(true);
    return true;
}

bool set_base_distance(BaseDistance d)
{
    if (!g_rivals_core_fix || (connected() && !is_host()))
        return false;
    g_state.config.base_distance = d;
    g_state.config.clamp();
    g_lobby_config.base_distance = g_state.config.base_distance;
    g_lobby_dist_edited = !settings::started();
    if (is_host())
        host_broadcast(true);
    // BUG-2021: explain mid-stage BaseDistance edits clearly so hosts know existing bases do not teleport.
    if (settings::started() && valid_stage(current_stage())) {
        char msg[200];
        snprintf(msg, sizeof msg,
                 tr("Base distance set to %s (applies to next stage or newly arriving players)",
                    "Дистанция баз: %s (применится на следующем этапе или для новых игроков)"),
                 tr_dist(g_state.config.base_distance));
        emit_notice(msg);
    }
    return true;
}

Relation relation(uint8_t p1, uint8_t p2)
{
    if (!g_rivals_core_fix)
        return Relation::Neutral;
    return g_state.rel.get(p1, p2);
}

bool at_war(uint8_t p1, uint8_t p2) { return relation(p1, p2) == Relation::War; }
bool allied(uint8_t p1, uint8_t p2) { return relation(p1, p2) == Relation::Ally; }
bool allied_intel(uint8_t p1, uint8_t p2) { return g_rivals_core_fix && g_state.rel.effective_allied_intel(p1, p2); }

std::string request_relation(uint8_t target, RelAction action)
{
    if (!g_rivals_core_fix)
        return "rivals.core is off";
    if (!valid_player(target))
        return "invalid target";
    if (is_host())
        return host_apply_relation(0, target, action);
    if (is_guest()) {
        if (!peer_reads_rivals(0))
            return "host does not support MSG_RIVALS";
        wire::rivals::RelReq req{(uint8_t)action, target};
        net::Writer w;
        w.u8(wire::rivals::K_REL_REQ);
        req.write(w);
        C.sess->send_reliable_to(0, net::MSG_RIVALS, w);
        g_tx++;
        return "";
    }
    return "not connected";
}

void set_player_progress(uint8_t player_id, const PlayerProgress& p)
{
    if (!g_rivals_core_fix || !valid_player(player_id))
        return;
    if (connected() && !is_host())
        return;
    if (g_state.race.stage == Stage::None)
        g_state.race.stage = current_stage();
    g_state.race.set_progress(player_id, p);
    if (is_host())
        host_broadcast(true);
}

uint8_t report_stage_complete(uint8_t player_id)
{
    if (!g_rivals_core_fix || !valid_player(player_id))
        return 0;
    if (connected() && !is_host())
        return 0;
    if (g_state.race.stage == Stage::None)
        g_state.race.stage = current_stage();
    // Idempotent: never re-award Chronicle points or re-emit stage win notices for a player already ranked.
    if (g_state.race.players[player_id].finish_rank != 0)
        return g_state.race.players[player_id].finish_rank;
    bool pres[kMaxPlayers];
    fill_present(pres);
    for (int i = 0; i < kMaxPlayers; i++)
        g_state.race.players[i].present = pres[i];
    double cu = (g_fast_timers && g_fast_catchup_secs > 0.0) ? g_fast_catchup_secs : (double)g_state.config.catchup_secs;
    // BUG-2021: once a Civ winner holds >= need (>50% of all contestable cities), remaining non-winner cities are
    // strictly < need so no other player can mathematically claim majority; wrap up cleanly in 20 s instead of 180-300 s.
    if (g_state.race.stage == Stage::Civ && g_state.race.winner == 255 && cu > kCivCatchupWrapupSecs) {
        const auto& wp = g_state.race.players[player_id];
        int need = (int)std::lround(wp.extra);
        int wcap = (int)std::lround(wp.primary);
        if (need >= 1 && wcap >= need)
            cu = kCivCatchupWrapupSecs;
    }
    uint8_t rank = g_state.race.report_complete(player_id, active_player_count(), cu, now_s());
    if (rank > 0) {
        int32_t pts = rank == 1 ? kPtsStageWin : (rank == 2 ? kPtsSecond : (rank == 3 ? kPtsThird : 0));
        if (pts > 0) {
            std::string pkey = is_host() ? store::key_of(player_id) : std::string();
            if (pkey.empty() && valid_player(player_id))
                pkey = g_slot_keys[player_id];
            bool already_rewarded = !pkey.empty() && g_stage_rewarded_keys.count({g_state.race.stage, pkey}) > 0;
            if (!already_rewarded) {
                const char* reason = rank == 1 ? "stage win" : (rank == 2 ? "2nd place" : "3rd place");
                if (g_state.chronicle.add_points(player_id, g_state.race.stage, pts, reason) && is_host() &&
                    !g_state.chronicle.history.empty()) {
                    g_state.chronicle.history.back().player_key = pkey;
                }
                if (!pkey.empty())
                    g_stage_rewarded_keys.insert({g_state.race.stage, pkey});
            }
        }
        int32_t cu_ev = (rank == 1 && g_state.race.catchup_active) ? (int32_t)cu : 0;
        std::string msg = render_rivals_event(0, wire::rivals::E_RACE, player_id, rank, cu_ev, "");
        if (is_host()) {
            host_broadcast(true);
            emit_notice(msg);
            send_event_to_guests(wire::rivals::E_RACE, player_id, rank, cu_ev, msg);
            if (g_state.race.stage_finished) {
                if (auto* hk = active_stage_hooks(g_state.race.stage); hk && hk->on_stage_race_end)
                    hk->on_stage_race_end(g_state.race.winner);
            } else {
                // CC-25: if the newly finished player was the last non-skipping unfinished player, end catch-up immediately.
                host_maybe_end_catchup_from_skips();
            }
        }
    }
    return rank;
}

bool is_catchup_active() { return g_rivals_core_fix && g_state.race.catchup_active; }
double catchup_remaining() { return g_rivals_core_fix && g_state.race.catchup_active ? g_state.race.catchup_remaining_secs : 0.0; }
const Race& race_state() { return g_state.race; }

void grant_influence(uint8_t player_id, int32_t amount, const std::string& reason)
{
    if (!g_rivals_core_fix || !valid_player(player_id) || amount <= 0)
        return;
    if (connected() && !is_host())
        return;
    if (g_state.inf.earn(player_id, amount) && is_host()) {
        host_broadcast(true);
        if (!reason.empty()) {
            // BUG-1691: unicast personal influence gain to earner only (and show locally on Host when player_id == 0).
            std::string msg = render_rivals_event(player_id, wire::rivals::E_INFLUENCE, player_id, 255, amount, reason);
            if (player_id == 0)
                emit_notice(msg);
            else
                send_event_to(player_id, wire::rivals::E_INFLUENCE, player_id, 255, amount, reason);
        }
    }
}

void set_npc_influence_callback(NpcInfluenceCallback cb) { g_npc_cb = std::move(cb); }

void register_npc_influence_callback(Stage stage, NpcInfluenceCallback cb)
{
    int idx = (int)stage;
    if (idx >= 0 && idx < kStages)
        g_npc_stage_cb[idx] = std::move(cb);
}

void register_faction_handler(Stage stage, FactionMsgHandler cb)
{
    int idx = (int)stage;
    if (idx >= 0 && idx < kStages)
        g_faction_cb[idx] = std::move(cb);
}

void register_stage_hooks(Stage stage, StageHooks hooks)
{
    int idx = (int)stage;
    if (idx >= 0 && idx < kStages)
        g_stage_hooks[idx] = std::move(hooks);
}

bool peer_reads_faction(uint8_t peer_id)
{
    if (!C.sess)
        return false;
    bool has = false;
    std::vector<net::FamilyRev> fams;
    if (is_host()) {
        if (!C.sess->peer_families(peer_id, has, fams))
            return false;
        return wire::rivals_faction::peer_reads(has, fams);
    }
    if (!C.sess->host_families(has, fams))
        return false;
    return wire::rivals_faction::peer_reads(has, fams);
}

bool send_faction_to(uint8_t target, Stage stage, uint8_t subkind, const net::Writer& body)
{
    if (!g_rivals_core_fix || !C.sess || !connected() || (int)stage >= kStages || subkind == 0)
        return false;
    if (!peer_reads_faction(target))
        return false;
    net::Writer w;
    wire::rivals_faction::write_header(w, stage, subkind);
    if (!body.data.empty())
        w.raw(body.data.data(), body.data.size());
    C.sess->send_reliable_to(target, net::MSG_RIVALS_FACTION, w);
    g_tx++;
    return true;
}

void broadcast_faction(Stage stage, uint8_t subkind, const net::Writer& body, uint8_t except)
{
    if (!g_rivals_core_fix || !C.sess || !is_host() || (int)stage >= kStages || subkind == 0)
        return;
    net::Writer w;
    wire::rivals_faction::write_header(w, stage, subkind);
    if (!body.data.empty())
        w.raw(body.data.data(), body.data.size());
    for (const auto& p : C.sess->players()) {
        if (p.id == 0 || p.id == except || !peer_reads_faction(p.id))
            continue;
        C.sess->send_reliable_to(p.id, net::MSG_RIVALS_FACTION, w);
        g_tx++;
    }
}

void on_faction_message(uint8_t from, net::Reader& r)
{
    if (!g_rivals_core_fix)
        return;
    Stage st = Stage::None;
    uint8_t subkind = 0;
    if (!wire::rivals_faction::read_header(r, st, subkind)) {
        g_bad++;
        return;
    }
    int idx = (int)st;
    if (idx < 0 || idx >= kStages || !g_faction_cb[idx])
        return;
    g_rx++;
    g_faction_cb[idx](from, subkind, r);
}

std::string request_influence(InfluenceAction action, uint32_t npc_id, uint8_t rival_id)
{
    if (!g_rivals_core_fix)
        return "rivals.core is off";
    if (is_host())
        return host_apply_influence(0, action, npc_id, rival_id);
    if (is_guest()) {
        if (!peer_reads_rivals(0))
            return "host does not support MSG_RIVALS";
        // BUG-2014: match Host's BUG-1651 Creature Editor DNA guard locally on Guest.
        Stage st = current_stage();
        Stage eff_st = st != Stage::None ? st : g_state.race.stage;
        if (action == InfluenceAction::Buy && eff_st == Stage::Creature && stage_is_rivals(Stage::Creature) &&
            game::mode_id() != modes::kCreature)
            return "Influence can only be bought during an active stage";
        wire::rivals::InfReq req{(uint8_t)action, npc_id, rival_id};
        net::Writer w;
        w.u8(wire::rivals::K_INF_REQ);
        req.write(w);
        C.sess->send_reliable_to(0, net::MSG_RIVALS, w);
        g_tx++;
        return "";
    }
    return "not connected";
}

int32_t influence_balance(uint8_t player_id)
{
    return g_rivals_core_fix && valid_player(player_id) ? g_state.inf.balance[player_id] : 0;
}

bool is_npc_protected(uint8_t owner, uint32_t npc_id)
{
    return g_rivals_core_fix && g_state.inf.is_protected(owner, npc_id, now_s());
}

bool start_draft(uint8_t winner, const std::vector<Draft::Item>& items)
{
    if (!g_rivals_core_fix || !valid_player(winner))
        return false;
    if (connected() && !is_host())
        return false;
    uint8_t ranks[kMaxPlayers] = {};
    for (int i = 0; i < kMaxPlayers; i++)
        ranks[i] = g_state.race.players[i].finish_rank;
    ranks[winner] = 1;
    bool pres[kMaxPlayers] = {};
    fill_present(pres);
    Stage st = g_state.race.stage != Stage::None ? g_state.race.stage : current_stage();
    if (!g_state.draft.start(st, winner, items, g_state.config.draft_picks, ranks, pres, now_s()))
        return false;
    if (is_host()) {
        host_broadcast(true);
        int32_t tsecs = (int32_t)g_state.draft.timeout_secs;
        // BUG-1691: personalize Draft start toast so the winner does not see "Copy items from <self>".
        std::string host_msg = render_rivals_event(0, wire::rivals::E_DRAFT, winner, 250, tsecs, "");
        emit_notice(host_msg);
        send_event_to_guests(wire::rivals::E_DRAFT, winner, 250, tsecs, host_msg);
    }
    return true;
}

std::string request_draft_pick(uint32_t item_id)
{
    if (!g_rivals_core_fix)
        return "rivals.core is off";
    if (is_host())
        return host_apply_draft(0, false, item_id);
    if (is_guest()) {
        if (!peer_reads_rivals(0))
            return "host does not support MSG_RIVALS";
        wire::rivals::DraftReq req{0, item_id};
        net::Writer w;
        w.u8(wire::rivals::K_DRAFT_REQ);
        req.write(w);
        C.sess->send_reliable_to(0, net::MSG_RIVALS, w);
        g_tx++;
        return "";
    }
    return "not connected";
}

std::string request_draft_skip()
{
    if (!g_rivals_core_fix)
        return "rivals.core is off";
    if (is_host())
        return host_apply_draft(0, true, 0);
    if (is_guest()) {
        if (!peer_reads_rivals(0))
            return "host does not support MSG_RIVALS";
        wire::rivals::DraftReq req{1, 0};
        net::Writer w;
        w.u8(wire::rivals::K_DRAFT_REQ);
        req.write(w);
        C.sess->send_reliable_to(0, net::MSG_RIVALS, w);
        g_tx++;
        return "";
    }
    return "not connected";
}

int32_t take_pending_draft_payout(uint8_t player_id)
{
    if (!g_rivals_core_fix)
        return 0;
    int32_t v = g_state.draft.take_pending_payout(player_id);
    if (v != 0 && is_host()) {
        erase_persisted_payout_for_slot(player_id);
        host_broadcast(true);
    }
    return v;
}

int32_t take_pending_draft_payout_for(Stage expected_stage, uint8_t player_id)
{
    if (!g_rivals_core_fix)
        return 0;
    int32_t v = g_state.draft.take_pending_payout_for(expected_stage, player_id);
    if (v != 0 && is_host()) {
        erase_persisted_payout_for_slot(player_id);
        host_broadcast(true);
    }
    return v;
}

const Draft& draft_state() { return g_state.draft; }

int32_t draft_next_payout_display(Stage st)
{
    Stage s = valid_stage(st) ? st : g_state.draft.stage;
    return draft_display_payout(s, g_state.draft.next_pick_payout());
}

std::string draft_payout_label(Stage draft_stage, int32_t raw_payout)
{
    int32_t disp = draft_display_payout(draft_stage, raw_payout);
    char b[48];
    if (draft_stage == Stage::Tribe || draft_stage == Stage::Civ) {
        snprintf(b, sizeof b, "$%d", (int)disp);
        return b;
    }
    if (draft_stage == Stage::Creature) {
        snprintf(b, sizeof b, "%d %s", (int)disp, tr("food", "еды"));
        return b;
    }
    snprintf(b, sizeof b, "%d %s", (int)disp, tr("DNA", "ДНК"));
    return b;
}

uint32_t handoff_rev() { return g_state.rev; }

std::vector<uint8_t> export_handoff_blob()
{
    if (!g_rivals_core_fix)
        return {};
    if (is_host()) {
        sync_persisted_from_state();
        return g_persisted.encode();
    }
    PersistedWorld pw;
    pw.config = g_state.config;
    const double now = now_s();
    const Stage cur_st = g_state.race.stage != Stage::None ? g_state.race.stage : current_stage();
    auto key_for = [&](uint8_t pid) -> std::string {
        std::string k = store::key_of(pid);
        if (!k.empty())
            return k;
        std::string nm = name_of(pid);
        std::string sk = PersistedWorld::sanitize_key(nm, 32);
        return sk.empty() ? ("p:" + std::to_string(pid)) : ("name:" + sk);
    };
    if (C.sess) {
        auto ps = C.sess->players();
        for (size_t i = 0; i < ps.size(); i++) {
            uint8_t id_a = ps[i].id;
            if (!valid_player(id_a))
                continue;
            std::string ka = key_for(id_a);
            if (g_state.chronicle.totals[id_a] != 0)
                pw.chronicle_by_key[ka] = g_state.chronicle.totals[id_a];
            if (g_state.chronicle.stage_wins[id_a] > 0)
                pw.stage_wins_by_key[ka] = g_state.chronicle.stage_wins[id_a];
            if (g_state.chronicle.core_finisher[id_a])
                pw.core_finisher_by_key[ka] = true;
            if (g_state.inf.balance[id_a] != 0 || g_state.inf.buys[id_a] != 0)
                pw.inf_by_key[ka] = {g_state.inf.balance[id_a], g_state.inf.buys[id_a], cur_st};
            if (valid_stage(g_state.race.stage) && g_state.race.players[id_a].finish_rank > 0)
                pw.finish_rank_by_key[ka] = {g_state.race.stage, g_state.race.players[id_a].finish_rank};
            if (g_state.draft.pending_payout[id_a] > 0)
                pw.payout_by_key[ka] = {g_state.draft.pending_payout_stage[id_a], g_state.draft.pending_payout[id_a]};
            for (const auto& pr : g_state.inf.protections) {
                if (pr.owner == id_a) {
                    double rem = pr.expires_at > now ? (pr.expires_at - now) : pr.remaining_secs;
                    if (rem > 0.0 && (int)pw.protections_by_key.size() < kMaxProtections)
                        pw.protections_by_key.push_back({ka, pr.npc_id, rem});
                }
            }
            for (size_t j = i + 1; j < ps.size(); j++) {
                uint8_t id_b = ps[j].id;
                if (!valid_player(id_b))
                    continue;
                std::string kb = key_for(id_b);
                if (ka == kb)
                    continue;
                Relation r = g_state.rel.get(id_a, id_b);
                auto kp = PersistedWorld::norm_pair(ka, kb);
                if (r != Relation::Neutral)
                    pw.rel_by_key[kp] = r;
                if (const BreakNotice* bn = g_state.rel.find_break_notice(id_a, id_b)) {
                    double rem = bn->expires_at > now ? (bn->expires_at - now) : bn->remaining_secs;
                    std::string ki = bn->initiator == id_a ? ka : kb;
                    if (rem > 0.0 && (int)pw.break_notices_by_key.size() < kMaxBreakNotices)
                        pw.break_notices_by_key.push_back({kp.first, kp.second, ki, rem});
                }
            }
        }
    }
    pw.history = g_state.chronicle.history;
    for (auto& e : pw.history) {
        if (e.player_key.empty() && valid_player(e.player_id))
            e.player_key = key_for(e.player_id);
    }
    return pw.encode();
}

bool import_handoff_blob(const std::vector<uint8_t>& blob)
{
    if (!g_rivals_core_fix || blob.empty())
        return false;
    PersistedWorld pw;
    if (!pw.decode(blob))
        return false;
    pstore::Store* w = store::world();
    const pstore::Record* rec = w ? w->get_world(kStoreFeature) : nullptr;
    const bool has_valid_rec = rec && rec->ver == kStoreVer;
    switch (classify_handoff_import(w != nullptr, has_valid_rec, true)) {
    case HandoffImportAction::None:
        return false;
    case HandoffImportAction::DeferUntilStoreOpen: {
        g_pending_handoff = pw;
        g_has_pending_handoff = true;
        g_together_save_suppressed = false;
        const BaseDistance keep_dist = g_lobby_config.base_distance;
        g_state.config = pw.config;
        g_lobby_config = pw.config;
        if (g_lobby_dist_edited) {
            g_state.config.base_distance = keep_dist;
            g_lobby_config.base_distance = keep_dist;
        }
        g_state.chronicle.history = pw.history;
        if (is_host()) {
            g_persisted = pw;
            apply_persisted_for_present_players();
            host_broadcast(true);
        }
        return true;
    }
    case HandoffImportAction::ApplyNow:
        apply_handoff_to_open_store(w, std::move(pw), "open-store");
        return true;
    case HandoffImportAction::DiscardExistingRecord:
        g_has_pending_handoff = false;
        g_pending_handoff = PersistedWorld{};
        disk_load_if_opened();
        return false;
    }
    return false;
}

void add_chronicle_points(uint8_t player_id, int32_t pts, const std::string& reason)
{
    if (!g_rivals_core_fix || !valid_player(player_id) || pts == 0)
        return;
    if (connected() && !is_host())
        return;
    Stage st = current_stage();
    if (g_state.chronicle.add_points(player_id, st, pts, reason) && is_host()) {
        if (!g_state.chronicle.history.empty())
            g_state.chronicle.history.back().player_key = store::key_of(player_id);
        host_broadcast(true);
        // BUG-1691: emit localized Chronicle points on Host too, and send structured reason for per-guest localization.
        std::string host_msg = render_rivals_event(0, wire::rivals::E_CHRONICLE, player_id, (uint8_t)st, pts, reason);
        emit_notice(host_msg);
        send_event_to_guests(wire::rivals::E_CHRONICLE, player_id, (uint8_t)st, pts, reason);
    }
}

const Chronicle& chronicle_state() { return g_state.chronicle; }

// ---- UI Rows for F9 "Rivals" / "Race" Page ----
std::vector<UiRow> ui_rows()
{
    std::vector<UiRow> rows;
    if (!g_rivals_core_fix) {
        rows.push_back({tr("Rivals systems are disabled (rivals.core off)", "Режим соперников отключён (rivals.core off)"),
                        "", nullptr, 0xFFE86A6A,
                        tr("Rivals core systems are turned off by the rivals.core debug switch.",
                           "Основные системы Соперников отключены отладочным ключом rivals.core.")});
        return rows;
    }
    bool host = !connected() || is_host();
    uint32_t kGold = 0xFFF2D479, kGreen = 0xFF7BE882, kRed = 0xFFE86A6A, kYellow = 0xFFF2C85B, kDim = 0xFFB0BEC8;
    char buf[192];

    Stage cur_st = current_stage();
    const bool started = settings::started();
    auto append_config_rows = [&] {
        // Section: Stage Mode Table & Settings (11.2)
        bool all_riv = g_state.config.preset() == Preset::AllRivals;
        bool can_preset = host && !started;
        snprintf(buf, sizeof buf, "%s: %s%s", tr("Stage modes preset", "Пресет режимов"),
                 tr_preset(g_state.config.preset()), (host && started) ? tr(" [locked]", " [закрыто]") : "");
        rows.push_back({buf,
                        can_preset ? (all_riv ? tr("Set: All together", "Вкл: Все вместе")
                                              : tr("Set: All rivals", "Вкл: Все соперники"))
                                   : "",
                        can_preset ? std::function<void()>([all_riv] {
                            set_preset(all_riv ? Preset::AllTogether : Preset::AllRivals);
                        })
                                   : nullptr,
                        kGold,
                        started
                            ? tr("Session mode preset is locked while a world is running (future stages can still be toggled below).",
                                 "Пресет режимов закрыт во время игры в мире (будущие этапы можно переключать ниже).")
                            : tr("Session mode preset: Together (shared co-op) or Rivals (competitive race, independent empires, diplomacy). Only the host can switch presets.",
                                 "Пресет режимов сессии: Вместе (совместная игра) или Соперники (гонка, отдельные империи, дипломатия). Меняет только хост.")});

        for (int i = 0; i < kStages; i++) {
            Stage s = (Stage)i;
            bool riv = g_state.config.stage_is_rivals(s);
            bool locked = stage_locked_mid_session(s, cur_st, started);
            bool can_toggle = host && !locked;
            snprintf(buf, sizeof buf, "  %s: %s%s", tr_stage(s), tr_mode(g_state.config.stages[i]),
                     (host && locked) ? tr(" [locked]", " [закрыто]") : "");
            rows.push_back({buf,
                            can_toggle ? (riv ? tr("-> Together", "-> Вместе") : tr("-> Rivals", "-> Соперники")) : "",
                            can_toggle ? std::function<void()>([s, riv] {
                                set_stage_mode(s, riv ? StageMode::Together : StageMode::Rivals);
                            })
                                       : nullptr,
                            locked ? kDim : (riv ? kYellow : 0),
                            locked
                                ? tr("Locked: stage mode cannot be changed once this stage has started.",
                                     "Закрыто: режим этапа нельзя менять после его начала.")
                                : (riv ? tr("This stage runs in Rivals mode: independent progress, race to finish, diplomacy, and PvP at war.",
                                            "Этот этап идёт в режиме Соперники: раздельный прогресс, гонка за победу, дипломатия и PvP в войне.")
                                       : tr("This stage runs in Together mode: shared co-op teamwork with no rival race.",
                                            "Этот этап идёт в режиме Вместе: классический совместный кооператив без соперничества."))});
        }

        snprintf(buf, sizeof buf, "%s: %u %s", tr("Catch-up timer", "Таймер догона"),
                 (unsigned)g_state.config.catchup_secs, tr("s", "с"));
        rows.push_back({buf,
                        host ? tr("+60 s", "+60 с") : "",
                        host ? std::function<void()>([] {
                            uint16_t nxt = g_state.config.catchup_secs + 60;
                            if (nxt > kMaxCatchupSecs)
                                nxt = kMinCatchupSecs;
                            set_catchup_secs(nxt);
                        })
                             : nullptr,
                        kDim,
                        tr("Seconds remaining players get to finish a stage after the #1 winner crosses the line.",
                           "Сколько секунд получают остальные игроки, чтобы завершить этап после победы лидера (#1).")});

        snprintf(buf, sizeof buf, "%s: %u", tr("Draft picks", "Выборов драфта"), (unsigned)g_state.config.draft_picks);
        rows.push_back({buf,
                        host ? tr("Cycle", "Сменить") : "",
                        host ? std::function<void()>([] {
                            set_draft_picks((uint8_t)((g_state.config.draft_picks + 1) % (kMaxDraftPicks + 1)));
                        })
                             : nullptr,
                        kDim,
                        tr("How many items/parts other players may copy from the stage winner during the end-of-stage Draft.",
                           "Сколько наград или фрагментов другие игроки могут скопировать у победителя на драфте в конце этапа.")});

        bool dist_next_stage = started && (cur_st == Stage::Tribe || cur_st == Stage::Civ || cur_st == Stage::Space);
        snprintf(buf, sizeof buf, "%s: %s%s", tr("Base distance", "Дистанция баз"),
                 tr_dist(g_state.config.base_distance),
                 dist_next_stage ? tr(" (next stage)", " (след. этап)") : "");
        rows.push_back({buf,
                        host ? tr("Cycle", "Сменить") : "",
                        host ? std::function<void()>([] {
                            set_base_distance((BaseDistance)(((uint8_t)g_state.config.base_distance + 1) % 3));
                        })
                             : nullptr,
                        kDim,
                        tr("Starting distance between rival nests, villages, or capitals on the planet (Near, Middle, Far).",
                           "Стартовая дистанция между гнёздами, деревнями или столицами соперников на планете (Близко, Средне, Далеко).")});
    };

    const bool active_stage_first = connected() && valid_stage(cur_st);
    if (!active_stage_first)
        append_config_rows();

    if (connected()) {
        uint8_t me = my_id();
        auto report_ui_err = [](const std::string& err) {
            if (!err.empty())
                emit_notice(std::string(tr("Rivals: ", "Соперники: ")) + localize_error_text(err));
        };

        // Section A (BUG-1694, GD-69): Active Draft first so players see urgent picks and next payout immediately on Page 1
        if (g_state.draft.active && valid_player(me)) {
            std::string pay_str = draft_payout_label(g_state.draft.stage, g_state.draft.winner_payout);
            std::string next_pay_str = draft_payout_label(g_state.draft.stage, g_state.draft.next_pick_payout());
            snprintf(buf, sizeof buf, "%s: %s (%.0f %s, %s=%u, %s=%s)", tr("DRAFT", "ДРАФТ"),
                     name_of(g_state.draft.winner).c_str(), g_state.draft.remaining_secs, tr("s", "с"),
                     tr("picks", "выб."), (unsigned)g_state.draft.players[me].picks_left, tr("pay", "нагр."),
                     pay_str.c_str());
            bool can_skip = me != g_state.draft.winner && !g_state.draft.players[me].done;
            rows.push_back({buf, can_skip ? tr("Skip", "Пропустить") : "",
                            can_skip ? std::function<void()>([report_ui_err] { report_ui_err(request_draft_skip()); })
                                     : nullptr,
                            kYellow,
                            me == g_state.draft.winner
                                ? tr("You won this stage! Rivals can copy your items and pay you bonus rewards.",
                                     "Вы победили на этапе! Соперники копируют ваши награды, а вы получаете бонусную выплату.")
                                : tr("Copy items unlocked by the stage winner before the timer runs out, or click Skip.",
                                     "Скопируйте награды победителя этапа до истечения таймера или нажмите Пропустить.")});
            for (const auto& it : g_state.draft.items) {
                bool picked = std::find(g_state.draft.players[me].picked.begin(),
                                        g_state.draft.players[me].picked.end(), it.id) !=
                              g_state.draft.players[me].picked.end();
                bool can_pick = can_skip && g_state.draft.players[me].picks_left > 0 && !picked;
                snprintf(buf, sizeof buf, "  #%u %s%s", (unsigned)it.id, it.label.c_str(),
                         picked ? tr(" [copied]", " [взято]") : "");
                uint32_t iid = it.id;
                std::string copy_btn = can_pick ? (std::string(tr("Copy", "Взять")) + " (+" + next_pay_str + ")") : "";
                char tip_buf[256];
                snprintf(tip_buf, sizeof tip_buf,
                         tr("Copy this reward from the winner's draft pool (pays winner +%s).",
                            "Скопировать эту награду из пула победителя (победитель получит +%s)."),
                         next_pay_str.c_str());
                rows.push_back({buf, copy_btn,
                                can_pick ? std::function<void()>([iid, report_ui_err] {
                                    report_ui_err(request_draft_pick(iid));
                                })
                                         : nullptr,
                                picked ? kGreen : 0, tip_buf});
            }
        }

        // Section B (BUG-1694): Pending incoming diplomacy offers surfaced at the top of Page 1
        bool rel_active = !g_together_relations_guard ||
                          can_change_relations(g_state.config.any_rivals(), cur_st, stage_is_rivals(cur_st));
        if (rel_active && valid_player(me)) {
            for (const auto& p : C.sess->players()) {
                if (!valid_player(p.id) || p.id == me)
                    continue;
                if (g_state.rel.find_break_notice(me, p.id))
                    continue;
                bool in_ally = g_state.rel.has_proposal(p.id, me, ProposalKind::Ally);
                bool in_peace = g_state.rel.has_proposal(p.id, me, ProposalKind::Peace);
                uint8_t tid = p.id;
                if (in_ally) {
                    snprintf(buf, sizeof buf, "%s %s", tr("Alliance offer from", "Предложение союза от"),
                             p.name.c_str());
                    rows.push_back({buf, tr("Accept ally", "Принять союз"),
                                    [tid, report_ui_err] { report_ui_err(request_relation(tid, RelAction::AcceptAlly)); },
                                    kGreen,
                                    tr("Accept this player's alliance offer: shared vision, partner arrows, and no PvP.",
                                       "Принять союз с игроком: общие стрелки/миникарта, просмотр статистики и запрет PvP.")});
                    snprintf(buf, sizeof buf, "  %s %s", tr("Decline alliance with", "Отклонить союз с"),
                             p.name.c_str());
                    rows.push_back({buf, tr("Decline", "Отклонить"),
                                    [tid, report_ui_err] { report_ui_err(request_relation(tid, RelAction::DeclineAlly)); },
                                    kDim,
                                    tr("Decline the incoming alliance offer and stay Neutral.",
                                       "Отклонить входящее предложение союза и остаться в нейтралитете.")});
                } else if (in_peace) {
                    snprintf(buf, sizeof buf, "%s %s", tr("Peace offer from", "Предложение мира от"), p.name.c_str());
                    rows.push_back({buf, tr("Accept peace", "Принять мир"),
                                    [tid, report_ui_err] { report_ui_err(request_relation(tid, RelAction::AcceptPeace)); },
                                    kYellow,
                                    tr("Accept peace to end the war and return to Neutral (you can propose an alliance afterwards).",
                                       "Принять мир, чтобы завершить войну и вернуться к нейтралитету (после этого можно заключить союз).")});
                    snprintf(buf, sizeof buf, "  %s %s", tr("Decline peace with", "Отклонить мир с"), p.name.c_str());
                    rows.push_back({buf, tr("Decline", "Отклонить"),
                                    [tid, report_ui_err] { report_ui_err(request_relation(tid, RelAction::DeclinePeace)); },
                                    kDim,
                                    tr("Decline the peace offer and remain at war.",
                                       "Отклонить предложение мира и продолжить войну.")});
                }
            }
        }

        // Section C: Race Progress & Catch-up Timer (11.5, all 4 players visible on Page 1!)
        // BUG-2020: omit the Race Progress section in Galaxy Menu (Stage::None) so "Race progress (None)" never appears.
        if (valid_stage(cur_st)) {
        bool show_race = !g_together_relations_guard || stage_is_rivals(cur_st);
        if (!show_race) {
            rows.push_back({tr("Current stage: Together (no race)", "Текущий этап: Вместе (без гонки)"), "", nullptr,
                            kDim,
                            tr("This stage is in Together mode: all players progress together as one team.",
                               "Этот этап идёт в режиме Вместе: все игроки развиваются одной командой.")});
        } else {
            if (g_state.race.catchup_active) {
                bool can_skip_cu = valid_player(me) && g_state.race.players[me].finish_rank == 0 && !g_catchup_skipped[me];
                snprintf(buf, sizeof buf, "%s: %s %s (%.0f %s)", tr("RACE", "ГОНКА"),
                         name_of(g_state.race.winner).c_str(), tr("won! Catch-up", "победил! Догон"),
                         g_state.race.catchup_remaining_secs, tr("s", "с"));
                rows.push_back({buf,
                                can_skip_cu ? tr("Skip catch-up", "Пропустить догон") : "",
                                can_skip_cu ? std::function<void()>([report_ui_err] { report_ui_err(request_catchup_skip()); })
                                            : nullptr,
                                kYellow,
                                tr("The leader finished the stage! Remaining players have until the catch-up timer ends to finish.",
                                   "Лидер завершил этап! У остальных есть время до конца таймера догона, чтобы финишировать.")});
            } else {
                snprintf(buf, sizeof buf, "%s (%s)", tr("Race progress", "Прогресс гонки"), tr_stage(cur_st));
                rows.push_back({buf, "", nullptr, kGold,
                                cur_st == Stage::Civ
                                    ? tr("Civilization race: capture >50% of non-capital cities to win. Enemy Sporebucks are hidden unless allied.",
                                         "Гонка Цивилизации: захватите >50% нестоличных городов для победы. Деньги врагов скрыты до союза.")
                                    : tr("Current stage race progress for all players. Enemy exact resources are hidden unless allied.",
                                         "Текущий прогресс гонки всех игроков. Точные ресурсы врагов скрыты, пока вы не союзники.")});
            }
            // BUG-1575 / BUG-1692 / BUG-1694: human-readable progress; hide enemy exact economy unless self or allied
            for (const auto& p : C.sess->players()) {
                if (!valid_player(p.id))
                    continue;
                const auto& pr = g_state.race.players[p.id];
                const bool show_econ =
                    !valid_player(me) || me == p.id || g_state.rel.effective_allied_intel(me, p.id);
                char rnk[24] = "";
                if (pr.finish_rank > 0)
                    snprintf(rnk, sizeof rnk, " [#%u]", (unsigned)pr.finish_rank);
                std::string row_tip;
                if (cur_st == Stage::Tribe) {
                    int need = pr.extra >= 1.0f ? (int)pr.extra : std::max(1, (int)pr.stat_b / 2 + 1);
                    if (show_econ)
                        snprintf(buf, sizeof buf, "  %s: %s %.0f, %s %d (>50%% NPC) | %s %.0f | %u%s", p.name.c_str(),
                                 tr("cap.", "захв."), pr.primary, tr("goal", "цель"), need, tr("Food", "Еда"),
                                 pr.secondary, (unsigned)pr.stat_a, rnk);
                    else
                        snprintf(buf, sizeof buf, "  %s: %s %.0f, %s %d (>50%% NPC)%s", p.name.c_str(),
                                 tr("cap.", "захв."), pr.primary, tr("goal", "цель"), need, rnk);
                    row_tip = show_econ
                                  ? tr("Tribe race: subjugated NPC tribes vs target, food stockpile, and tribe population.",
                                       "Гонка Племени: покорено племён NPC к цели, запас еды и число соплеменников.")
                                  : tr("Rival tribe race progress (exact food and population are hidden from non-allies).",
                                       "Прогресс соперника в Племени (точная еда и численность скрыты от не-союзников).");
                } else if (cur_st == Stage::Civ) {
                    int need = pr.extra >= 1.0f ? (int)pr.extra : std::max(1, (int)pr.stat_b);
                    int total_cities = pr.stat_a > 0 ? (int)pr.stat_a : ((int)pr.primary + 1);
                    if (show_econ)
                        snprintf(buf, sizeof buf, "  %s: %d %s (%s %.0f, %s %d) | $%.0f%s", p.name.c_str(), total_cities,
                                 tr("cities", "гор."), tr("cap.", "захв."), pr.primary, tr("goal", "цель"), need,
                                 pr.secondary, rnk);
                    else
                        snprintf(buf, sizeof buf, "  %s: %d %s (%s %.0f, %s %d)%s", p.name.c_str(), total_cities,
                                 tr("cities", "гор."), tr("cap.", "захв."), pr.primary, tr("goal", "цель"), need, rnk);
                    row_tip = show_econ
                                  ? tr("Total cities owned (captured non-capital cities / target to win) and Sporebucks.",
                                       "Всего городов (захвачено нестоличных городов / цель для победы) и спорлинги.")
                                  : tr("Rival cities owned and captured non-capital cities (exact Sporebucks hidden from non-allies).",
                                       "Города соперника и захваченные нестоличные города (спорлинги скрыты от не-союзников).");
                } else if (cur_st == Stage::Space) {
                    if (show_econ)
                        snprintf(buf, sizeof buf, "  %s: %.0f %s | $%.0f%s", p.name.c_str(), pr.primary,
                                 tr("col.", "кол."), pr.secondary, rnk);
                    else
                        snprintf(buf, sizeof buf, "  %s: %.0f %s%s", p.name.c_str(), pr.primary, tr("col.", "кол."),
                                 rnk);
                    row_tip = show_econ
                                  ? tr("Space empire colonies and Sporebucks treasury.",
                                       "Колонии космической империи и казна спорлингов.")
                                  : tr("Rival empire colonies (exact Sporebucks and star stats hidden from non-allies).",
                                       "Колонии соперника (точные спорлинги и статистика скрыты от не-союзников).");
                } else if (cur_st == Stage::Cell || cur_st == Stage::Creature) {
                    float pct = cur_st == Stage::Creature
                                    ? ((pr.extra > 0.0f ? (pr.primary / pr.extra) : (pr.primary * 0.25f)) * 100.0f)
                                    : (pr.primary * 100.0f);
                    pct = std::clamp(pct, 0.0f, 100.0f);
                    if (show_econ)
                        snprintf(buf, sizeof buf, "  %s: %.0f%% | %s %.0f%s", p.name.c_str(), pct, tr("DNA", "ДНК"),
                                 pr.secondary, rnk);
                    else
                        snprintf(buf, sizeof buf, "  %s: %.0f%%%s", p.name.c_str(), pct, rnk);
                    row_tip = show_econ
                                  ? tr("Evolution bar progress and current DNA balance.",
                                       "Прогресс шкалы эволюции и текущий запас ДНК.")
                                  : tr("Rival evolution bar progress (exact DNA balance hidden from non-allies).",
                                       "Прогресс эволюции соперника (точный запас ДНК скрыт от не-союзников).");
                } else {
                    snprintf(buf, sizeof buf, "  %s: %.0f%s", p.name.c_str(), pr.primary, rnk);
                    row_tip = tr("Player race progress.", "Прогресс игрока в гонке.");
                }
                rows.push_back({buf, "", nullptr, pr.finish_rank == 1 ? kGreen : 0, row_tip});
            }
        }
        }

        // Section D: Player Relations (11.4, BUG-1623: hidden in Together stages)
        if (!rel_active) {
            rows.push_back({tr("Player relations: Together (allies)", "Отношения игроков: Вместе (союзники)"), "",
                            nullptr, kDim,
                            tr("In Together stages all players are permanent allies.",
                               "На этапах в режиме Вместе все игроки всегда союзники.")});
        } else {
            rows.push_back({tr("Player relations", "Отношения игроков"), "", nullptr, kGold,
                            tr("Diplomacy between players: Ally (shared arrows/stats, no PvP), Neutral (no PvP), or War (PvP enabled).",
                               "Дипломатия между игроками: Союз (общие стрелки/статистика, без PvP), Нейтралитет (без PvP) или Война (PvP включено).")});
            if (valid_player(me)) {
                for (const auto& p : C.sess->players()) {
                    if (!valid_player(p.id) || p.id == me)
                        continue;
                    Relation rel = g_state.rel.get(me, p.id);
                    const BreakNotice* bn = g_state.rel.find_break_notice(me, p.id);
                    bool in_ally = g_state.rel.has_proposal(p.id, me, ProposalKind::Ally);
                    bool in_peace = g_state.rel.has_proposal(p.id, me, ProposalKind::Peace);
                    bool out_ally = g_state.rel.has_proposal(me, p.id, ProposalKind::Ally);
                    bool out_peace = g_state.rel.has_proposal(me, p.id, ProposalKind::Peace);
                    std::string btn;
                    std::string rtip;
                    RelAction act = RelAction::ProposeAlly;
                    if (bn) {
                        snprintf(buf, sizeof buf, "  %s: %s (%s %.0f %s)", p.name.c_str(), tr_rel(rel),
                                 tr("war in", "война через"), bn->remaining_secs, tr("s", "с"));
                        if (bn->initiator == me) {
                            btn = tr("Cancel break", "Отменить разрыв");
                            act = RelAction::ProposeAlly;
                            rtip = tr("You initiated an alliance break: allied intel is already hidden. Click to cancel before war starts.",
                                      "Вы начали разрыв союза: союзные данные уже скрыты. Нажмите, чтобы отменить до начала войны.");
                        } else {
                            btn = tr("War now", "В бой сейчас");
                            act = RelAction::DeclareWar;
                            rtip = tr("This ally is breaking the alliance! Click to waive the countdown and escalate to war immediately.",
                                      "Союзник разрывает союз! Нажмите, чтобы отменить отсчёт и немедленно начать войну.");
                        }
                    } else if (in_ally) {
                        snprintf(buf, sizeof buf, "  %s: %s (%s)", p.name.c_str(), tr_rel(rel),
                                 tr("ally offered", "предложен союз"));
                        btn = tr("Accept ally", "Принять союз");
                        act = RelAction::AcceptAlly;
                        rtip = tr("This player offered an alliance. Click to accept.",
                                  "Этот игрок предложил вам союз. Нажмите, чтобы принять.");
                    } else if (in_peace) {
                        snprintf(buf, sizeof buf, "  %s: %s (%s)", p.name.c_str(), tr_rel(rel),
                                 tr("peace offered", "предложен мир"));
                        btn = tr("Accept peace", "Принять мир");
                        act = RelAction::AcceptPeace;
                        rtip = tr("This player offered peace to end the war and return to Neutral.",
                                  "Этот игрок предложил мир, чтобы прекратить войну и вернуться к нейтралитету.");
                    } else if (out_ally) {
                        snprintf(buf, sizeof buf, "  %s: %s (%s)", p.name.c_str(), tr_rel(rel),
                                 tr("ally sent", "союз предложен"));
                        rtip = tr("Waiting for this player to accept or decline your alliance proposal.",
                                  "Ожидание ответа игрока на ваше предложение союза.");
                    } else if (out_peace) {
                        snprintf(buf, sizeof buf, "  %s: %s (%s)", p.name.c_str(), tr_rel(rel),
                                 tr("peace sent", "мир предложен"));
                        rtip = tr("Waiting for this player to accept or decline your peace proposal.",
                                  "Ожидание ответа игрока на ваше предложение мира.");
                    } else if (rel == Relation::Neutral) {
                        snprintf(buf, sizeof buf, "  %s: %s", p.name.c_str(), tr_rel(rel));
                        btn = tr("Propose ally", "Предложить союз");
                        act = RelAction::ProposeAlly;
                        rtip = tr("You are Neutral (no PvP). Propose an alliance to share arrows, minimap, and stats.",
                                  "Сейчас Нейтралитет (PvP выкл). Предложите союз, чтобы видеть стрелки, миникарту и статистику.");
                    } else if (rel == Relation::Ally) {
                        snprintf(buf, sizeof buf, "  %s: %s", p.name.c_str(), tr_rel(rel));
                        btn = tr("Break ally", "Разорвать союз");
                        act = RelAction::BreakAlly;
                        rtip = tr("You are Allied. Breaking an alliance starts a 60 s warning countdown before war.",
                                  "Вы союзники. Разрыв союза запускает 60-секундное предупреждение перед началом войны.");
                    } else {
                        snprintf(buf, sizeof buf, "  %s: %s", p.name.c_str(), tr_rel(rel));
                        btn = tr("Propose peace", "Предложить мир");
                        act = RelAction::ProposePeace;
                        rtip = tr("You are at War (PvP active). Propose peace to return to Neutral.",
                                  "Идёт Война (PvP активно). Предложите мир, чтобы вернуться к нейтралитету.");
                    }
                    uint8_t tid = p.id;
                    rows.push_back({buf, btn,
                                    btn.empty() ? nullptr : std::function<void()>([tid, act, report_ui_err] {
                                        report_ui_err(request_relation(tid, act));
                                    }),
                                    rel == Relation::War ? kRed : (rel == Relation::Ally ? kGreen : 0), rtip});
                    // BUG-1694: Neutral war action uses muted grey label + explicit "Declare war" button (never confusing red "Hostility: X")
                    if (rel == Relation::Neutral && !bn) {
                        snprintf(buf, sizeof buf, "    %s %s", tr("Start war with", "Начать войну с"), p.name.c_str());
                        rows.push_back({buf, tr("Declare war", "Объявить войну"),
                                        [tid, report_ui_err] { report_ui_err(request_relation(tid, RelAction::DeclareWar)); },
                                        kDim,
                                        tr("Declare immediate PvP war on this Neutral rival (allows attacking their units and bases).",
                                           "Объявить немедленную PvP-войну нейтральному сопернику (разрешает атаки на его юнитов и базы).")});
                    }
                }
            }
        }

        // Section E: Influence & NPC Diplomacy (11.4, BUG-1551, BUG-1579, BUG-1623)
        Stage st = current_stage();
        if (st == Stage::Cell) {
            rows.push_back({tr("Influence: not used in Cell stage", "Влияние: не используется на этапе Клетки"),
                            "", nullptr, kDim,
                            tr("Influence is used starting from Creature stage to sway NPC tribes, nations, and empires.",
                               "Влияние используется начиная с этапа Существо для управления отношениями с NPC-фракциями.")});
        } else if (!valid_stage(st)) {
            if (valid_player(me)) {
                int32_t my_inf = influence_balance(me);
                snprintf(buf, sizeof buf, "%s: %d (%s)", tr("Influence", "Влияние"), (int)my_inf,
                         tr("available in active stage", "доступно на активном этапе"));
                rows.push_back({buf, "", nullptr, kDim,
                                tr("Your Influence balance carries across Rivals stages and can be spent during play.",
                                   "Ваш запас Влияния переносится между этапами Соперников и тратится во время игры.")});
            }
        } else if (g_together_relations_guard && !stage_is_rivals(st)) {
            rows.push_back({tr("Influence: available in Rivals stages only",
                               "Влияние: доступно только в режиме Соперников"),
                            "", nullptr, kDim,
                            tr("Influence diplomacy is disabled during Together stages.",
                               "Дипломатия за Влияние отключена на этапах в режиме Вместе.")});
        } else if (valid_player(me)) {
            int32_t my_inf = influence_balance(me);
            int32_t next_cost = stage_influence_buy_price(st, g_state.inf.buy_cost(me));
            snprintf(buf, sizeof buf, "%s: %d", tr("Influence", "Влияние"), (int)my_inf);
            char bbtn[64];
            snprintf(bbtn, sizeof bbtn, "%s (%d %s)", tr("Buy +25", "Купить +25"), (int)next_cost,
                     stage_currency_label(st));
            rows.push_back({buf, bbtn,
                            [report_ui_err] { report_ui_err(request_influence(InfluenceAction::Buy, 0, 255)); }, kGold,
                            tr("Spend stage currency (DNA, food, or Sporebucks) to buy +25 Influence. Price increases with each purchase this stage.",
                               "Потратьте ресурс этапа (ДНК, еду или спорлинги), чтобы купить +25 Влияния. Цена растёт с каждой покупкой на этапе.")});
            snprintf(buf, sizeof buf, "  %s %d | %s %d | %s %d", tr("Turn", "Ссора"), (int)kCostTurnAgainst,
                     tr("Protect", "Защита"), (int)kCostProtect, tr("Smooth", "Мир"), (int)kCostSmoothOver);
            rows.push_back({buf, "", nullptr, kDim,
                            tr("Influence action costs: Turn NPC against a rival (30), Protect your NPC alliance (20), Smooth over hostile NPC (25).",
                               "Стоимость действий Влияния: поссорить NPC с соперником (30), защитить свой союз (20), улучшить отношения с NPC (25).")});
        }

        // Section F: Chronicle (11.7)
        rows.push_back({tr("Chronicle (score)", "Хроника (очки)"), "", nullptr, kGold,
                        tr("Cumulative Rivals campaign score across all stages (wins, milestones, and bonuses).",
                           "Суммарный счёт кампании Соперников за все этапы (победы, достижения и бонусы).")});
        uint8_t ldr = g_state.chronicle.leader();
        int32_t max_pts = 0;
        for (const auto& p : C.sess->players())
            if (valid_player(p.id) && g_state.chronicle.totals[p.id] > max_pts)
                max_pts = g_state.chronicle.totals[p.id];
        for (const auto& p : C.sess->players()) {
            if (!valid_player(p.id))
                continue;
            bool is_tied_top = (ldr == 255 && max_pts > 0 && g_state.chronicle.totals[p.id] == max_pts);
            snprintf(buf, sizeof buf, "  %s: %d %s%s", p.name.c_str(), (int)g_state.chronicle.totals[p.id],
                     tr("pts", "очк."), p.id == ldr ? " *" : (is_tied_top ? tr(" (tied)", " (ничья)") : ""));
            rows.push_back({buf, "", nullptr, (p.id == ldr || is_tied_top) ? kGreen : 0,
                            tr("Total Chronicle points earned in this world (* marks the current campaign leader).",
                               "Всего очков Хроники в этом мире (* отмечает текущего лидера кампании).")});
        }

        // Section G: Stage-specific Rivals rows (Wave 2: Cell/Creature/Tribe/Civ/Space)
        if (auto* hk = active_stage_hooks(st); hk && hk->on_extra_ui_rows) {
            auto extra = hk->on_extra_ui_rows();
            for (auto& er : extra)
                rows.push_back(std::move(er));
        }

        // Section H: Live NPC Influence targets (Turn / Protect / SmoothOver; BUG-1623: Rivals stages only)
        if (st != Stage::Cell && valid_stage(st) && (!g_together_relations_guard || stage_is_rivals(st)) &&
            valid_player(me)) {
            if (auto* hk = active_stage_hooks(st); hk && hk->on_npc_ui_list) {
                auto npcs = hk->on_npc_ui_list(me);
                std::vector<uint8_t> rivals_list;
                for (const auto& p : C.sess->players()) {
                    if (valid_player(p.id) && p.id != me)
                        rivals_list.push_back(p.id);
                }
                double now = now_s();
                auto prot_rem = [&](uint8_t owner, uint32_t nid) -> double {
                    for (const auto& pr : g_state.inf.protections) {
                        if (pr.owner == owner && pr.npc_id == nid) {
                            double rem = pr.expires_at > now ? (pr.expires_at - now) : pr.remaining_secs;
                            if (rem > 0.0)
                                return rem;
                        }
                    }
                    return 0.0;
                };
                if (!npcs.empty())
                    rows.push_back({tr("NPC Diplomacy & Influence", "Дипломатия NPC и Влияние"), "", nullptr, kGold,
                                    tr("Spend Influence on NPC factions to protect alliances, calm hostility, or turn them against rivals.",
                                       "Тратьте Влияние на NPC-фракции: защищайте союзы, миритесь с врагами или натравливайте их на соперников.")});
                unsigned npc_num = 0;
                for (const auto& e : npcs) {
                    npc_num++;
                    uint32_t nid = e.npc_id;
                    std::string lbl = e.label;
                    if (lbl.empty()) {
                        char nb[48];
                        snprintf(nb, sizeof nb, "%s #%u", tr("Faction", "Фракция"), npc_num);
                        lbl = nb;
                    }
                    double my_prot = prot_rem(me, nid);
                    std::string status = e.allied ? tr("Allied", "Союз")
                                                  : (e.hostile ? tr("Hostile", "Враг") : tr("Neutral", "Нейтрал"));
                    if (my_prot > 0.0) {
                        char pb[48];
                        snprintf(pb, sizeof pb, ", %s %.0f %s", tr("Protected", "Защита"), my_prot, tr("s", "с"));
                        status += pb;
                    }
                    snprintf(buf, sizeof buf, "  %s [%s]", lbl.c_str(), status.c_str());
                    bool offer_protect = e.can_protect && my_prot <= 0.0;
                    bool offer_smooth = e.can_smooth && e.hostile;
                    uint32_t col = e.allied ? kGreen : (e.hostile ? kRed : 0);
                    if (offer_protect) {
                        rows.push_back({buf, tr("Protect (20)", "Защита (20)"),
                                        [nid, report_ui_err] {
                                            report_ui_err(request_influence(InfluenceAction::Protect, nid, 255));
                                        },
                                        col,
                                        tr("Spend 20 Influence to shield your alliance with this NPC from rival sabotage.",
                                           "Потратьте 20 Влияния, чтобы защитить свой союз с этим NPC от диверсий соперников.")});
                    } else if (offer_smooth) {
                        rows.push_back({buf, tr("Smooth (25)", "Мир (25)"),
                                        [nid, report_ui_err] {
                                            report_ui_err(request_influence(InfluenceAction::SmoothOver, nid, 255));
                                        },
                                        col,
                                        tr("Spend 25 Influence to calm this hostile NPC faction and restore neutral relations.",
                                           "Потратьте 25 Влияния, чтобы успокоить враждебную фракцию NPC и улучшить отношения.")});
                    } else {
                        rows.push_back({buf, "", nullptr, col,
                                        tr("Current standing with this NPC faction.",
                                           "Текущие отношения с этой фракцией NPC.")});
                    }
                    if (offer_protect && offer_smooth) {
                        snprintf(buf, sizeof buf, "    %s", tr("Smooth over relations", "Улучшить отношения"));
                        rows.push_back({buf, tr("Smooth (25)", "Мир (25)"),
                                        [nid, report_ui_err] {
                                            report_ui_err(request_influence(InfluenceAction::SmoothOver, nid, 255));
                                        },
                                        kDim,
                                        tr("Spend 25 Influence to improve relations with this NPC faction.",
                                           "Потратьте 25 Влияния, чтобы улучшить отношения с этой фракцией NPC.")});
                    }
                    if (e.can_turn && !rivals_list.empty()) {
                        for (uint8_t rid : rivals_list) {
                            double rprot = prot_rem(rid, nid);
                            std::string rname = name_of(rid);
                            if (rprot > 0.0) {
                                // BUG-1798 (DESIGN-07) / GD-35: hide exact protection countdown seconds unless self or active allied intel.
                                bool show_secs = (me == rid) || g_state.rel.effective_allied_intel(me, rid);
                                if (show_secs)
                                    snprintf(buf, sizeof buf, "    %s %s (%s %.0f %s)", tr("Turn vs", "Ссора с"),
                                             rname.c_str(), tr("Protected", "Защита"), rprot, tr("s", "с"));
                                else
                                    snprintf(buf, sizeof buf, "    %s %s (%s)", tr("Turn vs", "Ссора с"),
                                             rname.c_str(), tr("Protected", "Защита"));
                                rows.push_back({buf, "", nullptr, kDim,
                                                tr("This rival's bond with the NPC is currently protected by Influence.",
                                                   "Союз соперника с этим NPC сейчас защищён Влиянием.")});
                            } else {
                                snprintf(buf, sizeof buf, "    %s %s", tr("Turn vs", "Ссора с"), rname.c_str());
                                rows.push_back({buf, tr("Turn (30)", "Ссора (30)"),
                                                [nid, rid, report_ui_err] {
                                                    report_ui_err(
                                                        request_influence(InfluenceAction::TurnAgainst, nid, rid));
                                                },
                                                kYellow,
                                                tr("Spend 30 Influence to worsen this NPC's opinion of the rival player.",
                                                   "Потратьте 30 Влияния, чтобы ухудшить отношение этого NPC к сопернику.")});
                            }
                        }
                    }
                }
            }
        }
    }

    if (active_stage_first)
        append_config_rows();

    return rows;
}

std::vector<Proposal> proposals() { return g_state.rel.proposals; }

std::string status_summary()
{
    char b[512];
    snprintf(b, sizeof b,
             "rivals: fix=%d rev=%u preset=%s stages=[cell=%s creature=%s tribe=%s civ=%s space=%s] "
             "catchup=%u draft_picks=%u dist=%s fasttimers=%d tx=%u rx=%u bad=%u store_r=%u store_w=%u\n",
             (int)g_rivals_core_fix, (unsigned)g_state.rev, preset_name(g_state.config.preset()),
             mode_name(g_state.config.stages[0]), mode_name(g_state.config.stages[1]),
             mode_name(g_state.config.stages[2]), mode_name(g_state.config.stages[3]),
             mode_name(g_state.config.stages[4]), (unsigned)g_state.config.catchup_secs,
             (unsigned)g_state.config.draft_picks, distance_name(g_state.config.base_distance),
             (int)g_fast_timers, g_tx, g_rx, g_bad, g_store_reads, g_store_writes);
    std::string out = b;

    // Relations
    out += "relations:";
    for (int i = 0; i < kRelPairs; i++) {
        auto [x, y] = pair_from_index(i);
        snprintf(b, sizeof b, " %u-%u=%s", (unsigned)x, (unsigned)y, relation_name(g_state.rel.get(x, y)));
        out += b;
    }
    if (!g_state.rel.proposals.empty()) {
        out += " props=[";
        for (size_t i = 0; i < g_state.rel.proposals.size(); i++) {
            const auto& p = g_state.rel.proposals[i];
            snprintf(b, sizeof b, "%s%u->%u:%s", i ? "," : "", (unsigned)p.from, (unsigned)p.to,
                     p.kind == ProposalKind::Ally ? "ally" : "peace");
            out += b;
        }
        out += "]";
    }
    if (!g_state.rel.break_notices.empty()) {
        out += " breaks=[";
        for (size_t i = 0; i < g_state.rel.break_notices.size(); i++) {
            const auto& bn = g_state.rel.break_notices[i];
            snprintf(b, sizeof b, "%s%u-%u:%.1fs", i ? "," : "", (unsigned)bn.a, (unsigned)bn.b, bn.remaining_secs);
            out += b;
        }
        out += "]";
    }
    out += "\n";

    // Influence
    snprintf(b, sizeof b, "influence: bal=[%d,%d,%d,%d] buys=[%u,%u,%u,%u] prots=%u\n",
             (int)g_state.inf.balance[0], (int)g_state.inf.balance[1], (int)g_state.inf.balance[2],
             (int)g_state.inf.balance[3], (unsigned)g_state.inf.buys[0], (unsigned)g_state.inf.buys[1],
             (unsigned)g_state.inf.buys[2], (unsigned)g_state.inf.buys[3], (unsigned)g_state.inf.protections.size());
    out += b;

    // Race
    snprintf(b, sizeof b, "race: stage=%s winner=%u finished=%u catchup=%d rem=%.1f done=%d ranks=[%u,%u,%u,%u]\n",
             stage_name(g_state.race.stage), (unsigned)g_state.race.winner, (unsigned)g_state.race.finished_count,
             (int)g_state.race.catchup_active, g_state.race.catchup_remaining_secs, (int)g_state.race.stage_finished,
             (unsigned)g_state.race.players[0].finish_rank, (unsigned)g_state.race.players[1].finish_rank,
             (unsigned)g_state.race.players[2].finish_rank, (unsigned)g_state.race.players[3].finish_rank);
    out += b;

    // Draft
    snprintf(b, sizeof b, "draft: active=%d winner=%u items=%u picks_left=[%u,%u,%u,%u] total_picks=%u payout=%d pending=[%d,%d,%d,%d] rem=%.1f\n",
             (int)g_state.draft.active, (unsigned)g_state.draft.winner, (unsigned)g_state.draft.items.size(),
             (unsigned)g_state.draft.players[0].picks_left, (unsigned)g_state.draft.players[1].picks_left,
             (unsigned)g_state.draft.players[2].picks_left, (unsigned)g_state.draft.players[3].picks_left,
             (unsigned)g_state.draft.total_picks, (int)g_state.draft.winner_payout,
             (int)g_state.draft.pending_payout[0], (int)g_state.draft.pending_payout[1],
             (int)g_state.draft.pending_payout[2], (int)g_state.draft.pending_payout[3], g_state.draft.remaining_secs);
    out += b;

    // Chronicle
    snprintf(b, sizeof b, "chronicle: totals=[%d,%d,%d,%d] leader=%u entries=%u\n",
             (int)g_state.chronicle.totals[0], (int)g_state.chronicle.totals[1], (int)g_state.chronicle.totals[2],
             (int)g_state.chronicle.totals[3], (unsigned)g_state.chronicle.leader(),
             (unsigned)g_state.chronicle.history.size());
    out += b;
    return out;
}

// ---- Console command: coop.rivals ----
int command(void*, int argc, const char* const* argv, SkOut* out)
{
    auto say = [&](const std::string& s) {
        if (H && out)
            H->out_printf(out, "%s", s.c_str());
    };
    if (!g_rivals_core_fix) {
        say("rivals: disabled (rivals.core is off)\n");
        return 0;
    }
    if (argc < 2 || strcmp(argv[1], "status") == 0) {
        say(status_summary());
        return 0;
    }
    std::string sub = argv[1];
    if (sub == "mode" && argc >= 4) {
        Stage s = parse_stage(argv[2]);
        if (!valid_stage(s)) {
            say("unknown stage (use cell|creature|tribe|civ|space)\n");
            return 0;
        }
        std::string mv = argv[3];
        StageMode m = (mv == "rivals" || mv == "1") ? StageMode::Rivals : StageMode::Together;
        if (!set_stage_mode(s, m, true)) {
            say("only the host can change stage modes\n");
            return 0;
        }
        say(std::string("stage ") + stage_name(s) + " = " + mode_name(m) + "\n");
        return 0;
    }
    if (sub == "preset" && argc >= 3) {
        std::string pv = argv[2];
        Preset p = (pv == "all_rivals" || pv == "rivals") ? Preset::AllRivals : Preset::AllTogether;
        if (!set_preset(p, true)) {
            say("only the host can change preset\n");
            return 0;
        }
        say(std::string("preset = ") + preset_name(p) + "\n");
        return 0;
    }
    if (sub == "catchup" && argc >= 3) {
        uint16_t s = (uint16_t)std::max(0, atoi(argv[2]));
        if (!set_catchup_secs(s)) {
            say("only the host can change catchup timer\n");
            return 0;
        }
        say("catchup = " + std::to_string(g_state.config.catchup_secs) + " s\n");
        return 0;
    }
    if (sub == "draftpicks" && argc >= 3) {
        uint8_t n = (uint8_t)std::max(0, atoi(argv[2]));
        if (!set_draft_picks(n)) {
            say("only the host can change draft picks\n");
            return 0;
        }
        say("draft_picks = " + std::to_string(g_state.config.draft_picks) + "\n");
        return 0;
    }
    if (sub == "distance" && argc >= 3) {
        std::string dv = argv[2];
        BaseDistance d = dv == "near" ? BaseDistance::Near : (dv == "far" ? BaseDistance::Far : BaseDistance::Middle);
        if (!set_base_distance(d)) {
            say("only the host can change base distance\n");
            return 0;
        }
        say(std::string("base_distance = ") + distance_name(g_state.config.base_distance) + "\n");
        return 0;
    }
    if ((sub == "ally" || sub == "war" || sub == "break" || sub == "peace" || sub == "accept" || sub == "decline") &&
        argc >= 3) {
        uint8_t tid = (uint8_t)atoi(argv[2]);
        RelAction act = RelAction::ProposeAlly;
        if (sub == "ally")
            act = RelAction::ProposeAlly;
        else if (sub == "war")
            act = RelAction::DeclareWar;
        else if (sub == "break")
            act = RelAction::BreakAlly;
        else if (sub == "peace")
            act = RelAction::ProposePeace;
        else if (sub == "accept") {
            uint8_t me = my_id();
            act = g_state.rel.has_proposal(tid, me, ProposalKind::Peace) ? RelAction::AcceptPeace : RelAction::AcceptAlly;
        } else {
            uint8_t me = my_id();
            act = g_state.rel.has_proposal(tid, me, ProposalKind::Peace) ? RelAction::DeclinePeace : RelAction::DeclineAlly;
        }
        std::string err = request_relation(tid, act);
        say(err.empty() ? "ok\n" : ("error: " + err + "\n"));
        return 0;
    }
    if (sub == "influence" && argc >= 3) {
        std::string act = argv[2];
        if (act == "add" && argc >= 5) {
            uint8_t pid = (uint8_t)atoi(argv[3]);
            int32_t amt = atoi(argv[4]);
            grant_influence(pid, amt, "console");
            say("influence[" + std::to_string(pid) + "] = " + std::to_string(influence_balance(pid)) + "\n");
            return 0;
        }
        if (act == "buy") {
            std::string err = request_influence(InfluenceAction::Buy, 0, 255);
            say(err.empty() ? "ok\n" : ("error: " + err + "\n"));
            return 0;
        }
        if (act == "turn" && argc >= 5) {
            uint32_t npc = (uint32_t)strtoul(argv[3], nullptr, 0);
            uint8_t rid = (uint8_t)atoi(argv[4]);
            std::string err = request_influence(InfluenceAction::TurnAgainst, npc, rid);
            say(err.empty() ? "ok\n" : ("error: " + err + "\n"));
            return 0;
        }
        if (act == "protect" && argc >= 4) {
            uint32_t npc = (uint32_t)strtoul(argv[3], nullptr, 0);
            std::string err = request_influence(InfluenceAction::Protect, npc, 255);
            say(err.empty() ? "ok\n" : ("error: " + err + "\n"));
            return 0;
        }
        if (act == "smooth" && argc >= 4) {
            uint32_t npc = (uint32_t)strtoul(argv[3], nullptr, 0);
            std::string err = request_influence(InfluenceAction::SmoothOver, npc, 255);
            say(err.empty() ? "ok\n" : ("error: " + err + "\n"));
            return 0;
        }
        say("usage: coop.rivals influence add <id> <amt> | buy | turn <npc> <rival> | protect <npc> | smooth <npc>\n");
        return 0;
    }
    if (sub == "progress" && argc >= 5) {
        PlayerProgress p;
        p.player_id = (uint8_t)atoi(argv[2]);
        p.present = true;
        p.primary = (float)atof(argv[3]);
        p.secondary = (float)atof(argv[4]);
        if (argc >= 6)
            p.stat_a = (uint16_t)atoi(argv[5]);
        if (argc >= 7)
            p.stat_b = (uint16_t)atoi(argv[6]);
        if (argc >= 8)
            p.extra = (float)atof(argv[7]);
        set_player_progress(p.player_id, p);
        say("ok\n");
        return 0;
    }
    if (sub == "win" && argc >= 3) {
        uint8_t pid = (uint8_t)atoi(argv[2]);
        uint8_t rnk = report_stage_complete(pid);
        say(rnk ? ("rank=" + std::to_string(rnk) + "\n") : "error: could not record win\n");
        return 0;
    }
    if (sub == "draft" && argc >= 3) {
        std::string da = argv[2];
        if (da == "start" && argc >= 4) {
            uint8_t w = (uint8_t)atoi(argv[3]);
            int cnt = argc >= 5 ? std::clamp(atoi(argv[4]), 1, kMaxDraftItems) : 4;
            std::vector<Draft::Item> items;
            for (int i = 1; i <= cnt; i++)
                items.push_back({(uint32_t)i, 1, "Item " + std::to_string(i)});
            bool ok = start_draft(w, items);
            say(ok ? "draft started\n" : "error: could not start draft\n");
            return 0;
        }
        if (da == "pick" && argc >= 4) {
            uint32_t iid = (uint32_t)strtoul(argv[3], nullptr, 0);
            std::string err = request_draft_pick(iid);
            say(err.empty() ? "ok\n" : ("error: " + err + "\n"));
            return 0;
        }
        if (da == "skip") {
            std::string err = request_draft_skip();
            say(err.empty() ? "ok\n" : ("error: " + err + "\n"));
            return 0;
        }
        if (da == "payout" && argc >= 4) {
            uint8_t pid = (uint8_t)atoi(argv[3]);
            int32_t v = take_pending_draft_payout(pid);
            say("payout=" + std::to_string(v) + "\n");
            return 0;
        }
        say("usage: coop.rivals draft start <winner> [count] | pick <item_id> | skip | payout <id>\n");
        return 0;
    }
    if (sub == "chronicle") {
        if (argc >= 6 && strcmp(argv[2], "add") == 0) {
            int raw_pid = atoi(argv[3]);
            if (raw_pid < 0 || raw_pid >= kMaxPlayers) {
                say("error: invalid player id (0..3)\n");
                return 0;
            }
            uint8_t pid = (uint8_t)raw_pid;
            int32_t pts = atoi(argv[4]);
            add_chronicle_points(pid, pts, argv[5]);
            say("chronicle[" + std::to_string(pid) + "] = " + std::to_string(g_state.chronicle.totals[pid]) + "\n");
            return 0;
        }
        char b[160];
        snprintf(b, sizeof b, "chronicle: totals=[%d,%d,%d,%d] leader=%u\n",
                 (int)g_state.chronicle.totals[0], (int)g_state.chronicle.totals[1],
                 (int)g_state.chronicle.totals[2], (int)g_state.chronicle.totals[3],
                 (unsigned)g_state.chronicle.leader());
        std::string s = b;
        for (const auto& e : g_state.chronicle.history) {
            snprintf(b, sizeof b, "  stage=%s p=%u pts=%+d reason=%s\n", stage_name(e.stage), (unsigned)e.player_id,
                     (int)e.points, e.reason.c_str());
            s += b;
        }
        say(s);
        return 0;
    }
    if (sub == "fasttimers" && argc >= 3) {
        g_fast_timers = atoi(argv[2]) != 0;
        g_state.rel.break_delay_secs = g_fast_timers ? 2.0 : kDefaultBreakNoticeSecs;
        g_state.rel.ally_break_grace_secs = g_fast_timers ? 0.0 : kDefaultAllyBreakGraceSecs;
        g_state.rel.peace_truce_secs = g_fast_timers ? 2.0 : kDefaultPeaceTruceSecs;
        g_state.rel.decline_cooldown_secs = g_fast_timers ? 2.0 : kDefaultDeclineCooldownSecs;
        g_state.inf.npc_action_cooldown_secs = g_fast_timers ? 2.0 : kDefaultNpcActionCooldownSecs;
        g_fast_catchup_secs = g_fast_timers ? 3.0 : 0.0;
        g_state.draft.timeout_secs = g_fast_timers ? 5.0 : kDefaultDraftTimeoutSecs;
        say(std::string("fasttimers = ") + (g_fast_timers ? "1 (break=2s catchup=3s draft=5s)" : "0 (defaults)") + "\n");
        return 0;
    }
    say("usage: coop.rivals [status | mode <stage> <together|rivals> | preset <all_together|all_rivals> | "
        "catchup <s> | draftpicks <n> | distance <near|middle|far> | ally|war|break|peace|accept|decline <id> | "
        "influence <add|buy|turn|protect|smooth> ... | progress <id> <p> <s> | win <id> | "
        "draft <start|pick|skip|payout> ... | chronicle [add <id> <pts> <reason>] | fasttimers <1|0>]\n");
    return 0;
}

} // namespace rivals
