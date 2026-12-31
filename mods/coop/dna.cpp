// DNA routing of the coop core (B2 of 0.7.15: moved out of coop.cpp, docs/audit-0.7.15/core.md CORE-2): the DNA totals'
// state, the cause ledger's notices, the single-player pace (dna_pace.h), where a gain goes (on_dna, dna_route.h), the
// DNA a guest earned while the host was away (BUG-0829) and a guest's own spends (BUG-0466). The portable rules are in
// dna_route.h, dna_ledger.h and dna_pace.h; the messages are handled in the session callbacks, the totals are sent from
// the frame, the away state is coop.cpp's host_away_tick.
#ifndef DNA_STORE_BOOK_ONLY
#include <deque>

#include "coop_state.h"
#include "actor_scope.h"
#include "creature_rivals.h"
#include "dna_own.h"
#include "nest.h"
#include "net/validate.h"
#include "own_progress.h"
#include "revive_logic.h"
#include "store.h"

namespace coop_core {

// WP-P1 / P2 of 0.7.17 (BUG-1469, own_progress.h): with all.shared_dna 2 every player's DNA and bar are its own: a gain
// stays on the game that made it (nothing forwarded, nothing paced), the host sends no total and passes what its game
// paid for a guest's deed (the hunt credit, the Actor scope) to that guest, a spend stays where it was made

DnaStats g_dna_stats;
float g_dna_sent = -1;      // host: last broadcast total
double g_dna_at = 0;        // host: when it was sent

// DNA earned locally: the host's total is authoritative
extern uint32_t g_mode;
// GD-09 (BUG-1809): cap Guest local DNA earned while Host is away in Creature Together (<= 75 DNA/min, max 300/visit).
static dna_own::AwayDnaCap g_away_cap;
// GD-29 (BUG-1809): suppress kill DNA/evolution gains from killing player home-family species in Creature Rivals.
int g_home_kill_suppress_count = 0;
double g_home_kill_suppress_until = 0.0;
static int g_last_dna_mode = -1; // BUG-1850: detect live all.shared_dna flips (0 <-> 1)
static bool g_pending_wallet_seed = false; // BUG-1868: defer 1->0 wallet seed until Creature avatar is live & !save_busy()
static constexpr uint8_t kDnaAddUnpaced = 3; // BUG-1850: Guest Own Wallet unpaced gain (Host paces bar only)
bool own_dna_on();
bool host_creature_mode();
extern bool g_own_dna_fix;
static void dna_apply_own_wallet_gain_now(float raw, float bar_step);
void dna_apply_own_wallet_gain(float raw, float bar_step);
void dna_defer_host_add_raw(float delta);
void dna_defer_host_set_delta(float delta, float cap);
static void dna_clear_host_ops();
// Pass 3 (CC-09 / CC-10): spendable-only owed DNA on Host (Editor part-sale refunds, Cell Draft bonus) paid via
// dna_defer_host_set_delta so it never advances mEvolutionBar (+0x10F0) and is world-scoped via dna_route::owed.
static float g_dna_refund_owed = 0.f;
static uint32_t g_dna_refund_owed_world = 0;
LIFECYCLE_HOOK("dna.pending_seed", lifecycle::kSessionEnd, 0,
               [](const lifecycle::Ctx&) { g_pending_wallet_seed = false; }, false);
LIFECYCLE_STATE("dna.gd_caps", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] {
                    g_away_cap.reset();
                    g_home_kill_suppress_count = 0;
                    g_home_kill_suppress_until = 0.0;
                    g_last_dna_mode = -1;
                    g_dna_refund_owed = 0.f;
                    g_dna_refund_owed_world = 0;
                    dna_clear_host_ops();
                },
                []() -> size_t {
                    return (g_away_cap.active ? 1u : 0u) + (g_home_kill_suppress_count > 0 ? 1u : 0u) +
                           (g_dna_refund_owed > 0.f ? 1u : 0u);
                });
// BUG-0151: a goal card's reward a guest earns while the host is away is kept like any other DNA
// (social::goal_dna sent it to a host that drops it); the host keeps a guest's MSG_DNA_ADD that
// arrives while it has no creature (editor, load) and pays it when it has one again.
// `coop.fix core.away_dna off`: the old behaviour (tests).
bool g_away_dna_fix = true;
COOP_FIX("core.away_dna", "BUG-0151", g_away_dna_fix, "core: DNA a guest earns while the host is away is kept");
float g_dna_owed = 0;     // host: guests' DNA that arrived without an avatar
// BUG-0231 (GitHub #165, dna_route.h row 2): DNA a guest earns while it plays another world of
// the host's stage stays in that world (0.7.3.0 sent it to the host's world).
// BUG-0466 (class G6, BUG-0423): a guest's own DNA spend (its own creature editor of a vote: the
// editor takes the price from the game's GetEvolutionPoints when it closes) was never sent: the guest
// forwards only gains (on_dna), so the host's next total (sent on a change and every 2 s) put the
// guest's DNA back to what it had before the editor (free DNA, and the host's total never paid for
// the guest's parts). Now a guest samples its own DNA while it plays the host's world: a drop it
// made itself (not a host total, not a load) is a spend; it is kept across the editor (the stage
// epoch: an editor and its Done keep it, a load does not), held while the host is away, sent once
// to the host as a negative MSG_DNA_ADD (an older host ignores it: d > 0 only) and taken off the
// party's total there (never below 0).
float g_dna_seen = 0;           // guest: the game's DNA after the last sample / host total / own gain
bool g_dna_seen_ok = false;
static uint32_t g_dna_seen_epoch = 0;  // the Creature stage epoch of g_dna_seen (a load starts a new one)
float g_dna_spend = 0;          // guest: spent here, not sent yet (<= 0)
static uint32_t g_dna_spend_world = 0; // the world it was spent in
float g_dna_spend_owed = 0;     // host: guests' spends that arrived while it had no creature (<= 0)
void feed_kind(const std::string& s, const char* kind);
// the DNA cause ledger and its notices (dna_ledger.h; player request 2026-11-01, BUG-0351)
std::vector<dna_ledger::Part> g_dna_out; // host: the causes since the last total sent
dna_ledger::Notices g_dna_notices;
void dna_note(const dna_ledger::Part& p, uint8_t me)
{
    if (dna_ledger::worth_a_notice(p, me))
        g_dna_notices.add(p.cause, p.player, p.amount, H->time_seconds(), p.dna_delta);
}
// host: a gain applied here now (before the game adds it)
void dna_host_gain(const dna_ledger::Part& p, float before)
{
    LOG("dna: %.0f -> %.0f cause=%s", before, before + p.amount, dna_ledger::causes_text({p}).c_str());
    if (!g_sess.connected())
        return;
    bool merged = false;
    for (auto& o : g_dna_out)
        if (o.cause == p.cause && o.player == p.player) {
            o.amount += p.amount;
            merged = true;
        }
    if (!merged && g_dna_out.size() < 16)
        g_dna_out.push_back(p);
    dna_note(p, 0);
}
void dna_notices_tick(double now)
{
    for (auto& p : g_dna_notices.due(now)) {
        bool mine = g_sess.connected() && p.player == g_sess.my_id();
        feed_kind(dna_ledger::notice_text(p, g_sess.name_of(p.player), mine), "good");
        g_dna_stats.noticed++;
    }
}

bool guest_elsewhere();
bool guest_space_other();
// BUG-0510 (dna_pace.h): every gain entering the party's shared DNA / food is scaled by 1/N, N = the
// players playing the host's world now, so a party evolves at the single-player pace. The host
// decides (coop.ini [coop] dna_pace, 0 = the full sum) and announces the divisor with its totals
// (MSG_DNA's and MSG_CELL_FOOD's optional tail); each gain is scaled once, where its game made it.
int g_pace_heard = 1;          // guest: the host's divisor (1 until a total with one, or from an older host)
extern uint32_t g_world;
// host: the players playing its world now (itself and the guests in its stage and world)
static int pace_playing()
{
    int n = 1;
    if (!g_world)
        return n;
    for (auto& [id, r] : g_remotes) {
        if (r.echo || r.buf.empty())
            continue;
        const auto& ls = r.buf.latest();
        if (ls.mode == g_mode && ls.world == g_world)
            n++;
    }
    return n;
}
// the divisor the host announces
int dna_pace_announce()
{
    return dna_pace::divisor(settings::on(settings::kDnaPace), pace_playing());
}
// the divisor for a gain of this machine's game now (1: whole)
int pace_div()
{
    if (dna_pace::g_bypass || !g_sess.connected() || own_progress::active() ||
        (g_mode == modes::kCell && cellsync::rivals_active())) // BUG-1469 / BUG-1546: own bars, a solo game's pace
        return 1;
    if (g_sess.role() == net::Role::Host)
        return dna_pace_announce();
    if (guest_elsewhere() || g_wstate.host_away)
        return 1; // its own world / playing alone meanwhile: not the party's total
    return std::max(1, g_pace_heard);
}
float dna_pace_gain(float amount)
{
    int div = pace_div();
    float out = dna_pace::share(amount, div);
    if (out != amount) {
        g_dna_stats.paced++;
        g_dna_stats.paced_in += amount;
        g_dna_stats.paced_out += out;
        trace::line("dna", "pace 1/%d: +%.1f -> +%.1f", div, amount, out);
    }
    return out;
}
dna_pace::Carry g_pace_carry;
int dna_pace_meal(int amount) // Cell: an own meal's food points
{
    int div = pace_div();
    int out = g_pace_carry.take(amount, div);
    if (out != amount) {
        g_dna_stats.paced++;
        g_dna_stats.paced_in += (float)amount;
        g_dna_stats.paced_out += (float)out;
        trace::line("dna", "pace 1/%d: meal +%d -> +%d", div, amount, out);
    }
    return out;
}
void dna_pace_heard(int div) { g_pace_heard = std::clamp(div, 1, 255); }

bool on_dna(float& delta)
{
    if (!g_wstate.host_away && g_away_cap.active)
        g_away_cap.reset();
    // BUG-1772 (EARLY-06) / GD-27 (BUG-1809) / Pass 3 (CC-14): drop duplicate +25/+50 migration DNA on relayed
    // Together migrations when the sender already forwarded DNA on the wire, but allow Host's a_GoalComplete DNA
    // through when a Guest without a local migration goal sent wire_dna == 0.
    if (!own_progress::active() && nest::relayed_migrate_drops_dna() && delta > 0.f) {
        LOG("dna: dropped duplicate relayed migration DNA +%.0f (EARLY-06)", delta);
        return false;
    }
    // GD-29 (BUG-1809): suppress kill DNA/evolution gains from killing player home-family species in Creature Rivals.
    if (creature_rivals::active() && delta > 0.f && g_home_kill_suppress_count > 0) {
        const double now = H ? H->time_seconds() : 0.0;
        if (now <= g_home_kill_suppress_until) {
            g_home_kill_suppress_count--;
            LOG("dna: suppressed +%.0f kill DNA from player home-family species in Rivals (GD-29)", delta);
            return false;
        }
        g_home_kill_suppress_count = 0;
    }
    bool guest = g_sess.role() == net::Role::Client && g_sess.connected();
    if (own_progress::active()) { // BUG-1469: this game's own DNA and bar
        // GD-27 (BUG-1809): share species ally/extinct Goal Card bonuses to all same-world teammates in Together.
        if (!creature_rivals::active() && delta > 0.f && social::goal_dna(delta))
            return false;
        if (g_sess.role() == net::Role::Host && delta > 0 && g_mode == modes::kCreature) {
            // the game paid our avatar for a guest's deed: inside an Actor scope (WP-H1: a guest's hit landing as ours, a
            // guest's social win) or within the per-kill consuming hunt credit of a guest's kill (npc.cpp, BUG-1713).
            uint8_t who = actor::current();
            uint8_t cause = own_progress::kGainActor;
            const double now = H->time_seconds();
            if (who != actor::kNone) {
                if (who != g_sess.my_id())
                    dna_ledger::g_credit.consume_for(who, now); // synchronous kill DNA consumed its credit
            } else {
                auto part = dna_ledger::g_credit.consume_gain(delta, now);
                if (part.cause == dna_ledger::Cause::Hunt)
                    who = part.player, cause = own_progress::kGainHunt;
            }
            if (who != actor::kNone && who != g_sess.my_id() && net::is_player(g_sess, who)) {
                own_progress::give_gain(who, delta, cause);
                g_dna_stats.own_deeds_given++;
                LOG("dna: +%.0f of %s's deed goes to %s (own progress)", delta, g_sess.name_of(who).c_str(),
                    g_sess.name_of(who).c_str());
                return false;
            }
        }
        if (delta > 0) {
            g_dna_stats.own_gains_kept++;
            // WP-R1 (BUG-1472) / GD-26 (BUG-1808): revive progress debt reduces spendable DNA only;
            // never block AddEvolutionPoints so the evolution bar and brain upgrades still advance by the full gain.
            const float orig = delta;
            const float left = own_progress::pay_debt(orig);
            if (left < orig) {
                if (g_sess.role() == net::Role::Host && g_mode == modes::kCreature)
                    LOG("dna: %.0f -> %.0f (bar +%.0f, debt paid %.0f) cause=own", game::dna(), game::dna() + left,
                        orig, orig - left);
                game::dna_set_and_bar(std::max(0.f, game::dna() + left), orig);
                return false;
            }
        }
        if (g_sess.role() == net::Role::Host && delta != 0 && g_mode == modes::kCreature)
            LOG("dna: %.0f -> %.0f cause=own", game::dna(), game::dna() + delta);
        return true;
    }
    auto g = dna_route::guest_gain(guest, delta > 0, guest_elsewhere(), g_away_dna_fix && g_wstate.host_away);
    if (g == dna_route::Gain::Own) {
        g_dna_stats.kept_elsewhere++;
        trace::ev("dna", "own", "+%.0f kept in this world (the host plays another one)", delta);
        return true;
    }
    if (g == dna_route::Gain::Solo) {
        if (g_wstate.solo_dna <= 0) {
            g_wstate.solo_mode = g_mode; // the stage it is earned in (BUG-0233)
            if (g_away_cap.earned > 0.f)
                g_away_cap.reset();
        }
        // GD-09 (BUG-1809): cap Guest Host-away DNA accumulation to <= 75 DNA/min, max 300 DNA per away visit.
        const double now = H ? H->time_seconds() : 0.0;
        const float allow = g_away_cap.take(delta, now);
        if (!(allow > 0.f)) {
            LOG("dna: capped Host-away gain +%.0f (earned %.0f / cap %.0f, GD-09)", delta, g_away_cap.earned,
                g_away_cap.budget_at(now));
            return false;
        }
        delta = allow;
        g_wstate.solo_dna += delta; // nobody to send it to: kept here, given to the pack on the host's return
        g_dna_seen += delta;  // BUG-0466: applied here now, not a spend
        // Pass 3 (CC-31): in Own Wallet mode with all.dna_pace on, pace Guest's local evolution bar by g_pace_heard
        // to match Host's 1/N bar advance on kDnaAddSoloAway while keeping full spendable wallet DNA.
        if (g_mode == modes::kCreature) {
            const bool own_wallet = own_progress::dna_mode() == own_progress::kOwnWallet && g_own_dna_fix &&
                                    !host_creature_mode();
            const float bar_step =
                dna_pace::solo_away_bar_step(delta, own_wallet, settings::on(settings::kDnaPace), g_pace_heard);
            if (bar_step < delta - 0.001f) {
                game::dna_set_and_bar(std::min(dna_own::kMaxValue, std::max(0.f, game::dna()) + delta), bar_step);
                return false;
            }
        }
        return true;
    }
    if (social::goal_dna(delta))
        return false; // a goal card's reward: the host pays it into the shared pool once
    const bool local_migrate =
        nest::in_local_migrate() || nest::in_relayed_migrate() ||
        nest::consume_migrate_dna(delta); // BUG-1847 / CC-14: never cut +25/+50 migration milestone by 1/N
    if (g == dna_route::Gain::Local) {
        if (g_sess.role() == net::Role::Host && delta > 0 && g_mode == modes::kCreature && !local_migrate) {
            if (own_dna_on()) {
                // BUG-1850: in Own Wallet mode (all.shared_dna == 0), pace ONLY evolution_bar by 1/N;
                // never divide personal spendable editor wallet DNA for Host or Guests.
                const float raw = delta;
                const float bar_step = dna_pace_gain(raw);
                const double now = H->time_seconds();
                uint8_t who = actor::current();
                dna_ledger::Part part;
                if (who != actor::kNone) {
                    if (who != 0)
                        dna_ledger::g_credit.consume_for(who, now);
                    part = {who == 0 ? dna_ledger::Cause::Host : dna_ledger::Cause::Hunt, who, raw};
                } else {
                    part = dna_ledger::g_credit.consume_gain(raw, now);
                }
                dna_host_gain(part, game::dna());
                if (bar_step < raw - 0.001f) {
                    dna_apply_own_wallet_gain_now(raw, bar_step);
                    return false;
                }
                return true;
            }
            delta = dna_pace_gain(delta); // BUG-0510: Shared Pool mode paces the single shared pool
        }
        if (g_sess.role() == net::Role::Host && delta != 0 && g_mode == modes::kCreature) {
            const double now = H->time_seconds();
            uint8_t who = actor::current();
            dna_ledger::Part part;
            if (who != actor::kNone) {
                if (who != 0)
                    dna_ledger::g_credit.consume_for(who, now);
                part = {who == 0 ? dna_ledger::Cause::Host : dna_ledger::Cause::Hunt, who, delta};
            } else {
                part = dna_ledger::g_credit.consume_gain(delta, now);
            }
            dna_host_gain(part, game::dna());
        }
        return true;
    }
    if (g_wstate.host_away) { // core.away_dna off: the old order (a goal card's reward went to the host)
        if (g_wstate.solo_dna <= 0 && g_away_cap.earned > 0.f)
            g_away_cap.reset();
        const double now = H ? H->time_seconds() : 0.0;
        const float allow = g_away_cap.take(delta, now);
        if (!(allow > 0.f))
            return false;
        delta = allow;
        g_wstate.solo_dna += delta;
        return true;
    }
    net::Writer w;
    const bool guest_own_wallet =
        !local_migrate && g_mode == modes::kCreature && own_progress::dna_mode() == own_progress::kOwnWallet &&
        g_own_dna_fix && !host_creature_mode();
    if (local_migrate) {
        w.f32(delta); // BUG-1847: full migration milestone unpaced
    } else if (guest_own_wallet) {
        w.f32(delta); // BUG-1850: send full spendable gain; Host paces evolution_bar only
        w.u8(kDnaAddUnpaced);
    } else {
        w.f32(dna_pace_gain(delta)); // BUG-0510: its share, with the host's divisor (the host adds it whole)
    }
    g_sess.send_reliable_to(0, net::MSG_DNA_ADD, w);
    g_dna_stats.fwd++;
    return false; // applied when the host's total comes back
}

// BUG-0829: the DNA a guest earned while the host was away is in its game already (the bar moved) and goes to the host
// at the away end. A host total sent before the host added it (the 2 s resend, a change of the host's own) arrived after
// it: the guest's DNA went down to it (SetEvolutionPoints, the bar stays) and up again with the next total
// (AddEvolutionPoints: the bar moved a second time, the guest's bar ahead of the host's by that DNA). Now, after the
// away end, a total without the host's "earned by this player" cause is not applied until one with it came (at most
// kSoloAwait s). `coop.fix core.solo_await off`: every total applied (0.7.11).
bool g_solo_await_fix = true;
COOP_FIX("core.solo_await", "BUG-0829", g_solo_await_fix, "creature: DNA a guest earned while the host was away moves its evolution bar once (older host totals are not applied over it)");
float g_solo_await = 0;          // the solo DNA sent at the away end, its total not seen yet
double g_solo_await_until = 0;

// BUG-0466: the guest's own spends (see g_dna_spend above)
void dna_spend_sample()
{
    if (g_sess.role() != net::Role::Client || !g_sess.connected()) {
        g_dna_seen_ok = false;
        g_dna_spend = 0;
        return;
    }
    if (game::mode_id() != modes::kCreature)
        return; // an editor, a load: the last value is kept (an editor's price shows when it closes;
                // a world held for the editor's end may load before the avatar is back: no avatar asked)
    uint32_t epoch = game::stage_epoch(modes::kCreature);
    if (guest_elsewhere() || !g_dna_seen_ok || epoch != g_dna_seen_epoch) {
        g_dna_seen = game::dna(); // another world or a load: its value is not a change of ours
        g_dna_seen_ok = !guest_elsewhere();
        g_dna_seen_epoch = epoch;
        return;
    }
    float cur = game::dna(), d = cur - g_dna_seen;
    if (d < -0.5f) {
        if (g_dna_spend == 0)
            g_dna_spend_world = g_wstate.stage_world; // (an editor has no world of its own)
        g_dna_spend += d;
        LOG("dna: spent %.0f here (%.0f -> %.0f): goes to the host", -d, g_dna_seen, cur);
    }
    g_dna_seen = cur;
}

// a spend the mod made for the game (the own editor's price): counted at once, not left to the
// sample (a host total can arrive before the next tick: it would undo it)
void dna_spend_note(float d)
{
    if (g_sess.role() != net::Role::Client || !g_sess.connected() || d >= 0 || own_progress::active()) // BUG-1469: ours
        return;
    if (g_dna_spend == 0)
        g_dna_spend_world = g_wstate.stage_world; // (an editor has no world of its own)
    g_dna_spend += d;
    if (g_dna_seen_ok)
        g_dna_seen += d;
    LOG("dna: spent %.0f here (the own editor's price): goes to the host", -d);
}

// the game's DNA was set by the mod (a host total): the next sample starts from it
void dna_spend_resync()
{
    if (g_dna_seen_ok)
        g_dna_seen = game::dna();
}

void dna_spend_tick(double now)
{
    static double last_send = -100;
    if (own_progress::active()) { // BUG-1469: a spend is the spender's own: nothing goes to the host
        g_dna_spend = 0;
        g_dna_seen_ok = false;
        return;
    }
    dna_spend_sample();
    if (g_dna_spend > -0.5f)
        return;
    if (g_dna_spend_world != g_world && g_mode == modes::kCreature && game::avatar()) {
        LOG("dna: a spend of %.0f made in world %08X dropped (now %08X)", -g_dna_spend, g_dna_spend_world, g_world);
        g_dna_spend = 0; // that world is gone (another save): its DNA has no total to come off
        return;
    }
    if (g_wstate.host_away || !host_here() || guest_elsewhere() || now - last_send < 0.25)
        return; // held: the host has no creature now (its own editor) or plays elsewhere
    net::Writer w;
    w.f32(g_dna_spend);
    g_sess.send_reliable_to(0, net::MSG_DNA_ADD, w);
    g_dna_stats.spends_sent++;
    last_send = now;
    g_dna_spend = 0;
}


// ---- WP-D of 0.7.16 (BUG-1291, dna_own.h): own DNA per player. The host keeps every guest's wallet (its Creature
// budget, its Cell spent count) in g_book and in the per-player store; the party's income is the host's bar step
// (own_dna_tick); a guest's spend comes off its wallet only; MSG_DNA carries each guest's own budget and the party bar.
// A guest whose mod is older than this (creature / npc family minor below 2) plays the shared pool as in 0.7.15.
bool g_own_dna_fix = true;
COOP_FIX("creature.own_dna", "BUG-1291", g_own_dna_fix,
         "creature, cell: every player has its own DNA (every gain counts for everybody, a player's editor spends only its own); off: one shared pool (0.7.15)");
bool g_dna_bar_set_fix = true;
COOP_FIX("creature.dna_bar_set", "BUG-1291", g_dna_bar_set_fix,
         "creature: a guest's own DNA is set with the game's setter and its evolution bar follows the party's (off: through AddEvolutionPoints, the bar runs ahead after a reload)");
// BUG-1393: a creature's respawn drops the player's evolution bar to its whole number (the game's own rule, seen on
// every death of lab 20261121-003202 mem_census: 19.2 -> 19.0, 36.9 -> 36.0, 53.5 -> 53.0). A guest's own drop is
// undone by the next total (the bar up to the party's); the host's drop is the party's, but a guest's bar never went
// down: it stayed up to 0.9 ahead until the next gain (sync-check "bar: host 36.0, guest 36.9" for 30 s). On: a guest
// follows a setback of the party's bar under one point. Off: the bar never down (0.7.16 before the fix).
bool g_bar_setback_fix = true;
COOP_FIX("creature.bar_setback", "BUG-1393", g_bar_setback_fix,
         "creature: when the host's creature dies the guests' evolution bars lose the same part of a point as the host's (the party's bar)");
bool g_own_dna_store_fix = true;
COOP_FIX("creature.own_dna_store", "BUG-1291", g_own_dna_store_fix,
         "creature, cell: every guest's own DNA is kept in the host's per-player store (a reload, a host restart, a rejoin); off: a guest starts again at the host's DNA");
dna_own::Book g_book;
static uint32_t g_book_serial = 0;
std::map<uint8_t, float> g_dna_sent_to; // host: the last total sent to each guest
uint32_t g_own_firsts = 0, g_own_spends = 0, g_own_loaded = 0; // tests
bool g_own_heard = false; // guest: the host's last total was our own wallet
float g_own_bar_heard = NAN;

bool host_creature_mode();
bool own_dna_on()
{
    // all.shared_dna: 0 own wallet, 1 shared, 2 own progress (BUG-1469: get(), never on(); value 2 refused or switched
    // off plays as own wallet: own_progress::dna_mode)
    return g_sess.role() == net::Role::Host && own_progress::dna_mode() == own_progress::kOwnWallet &&
           dna_own::active(g_own_dna_fix, false, host_creature_mode());
}
// host: the mod of player `id` reads its own wallet (family `fam` minor 2 or newer)
bool dna_peer_reads(uint8_t id, net::Family fam)
{
    bool has = false;
    std::vector<net::FamilyRev> v;
    if (!g_sess.peer_families(id, has, v))
        return false;
    const net::FamilyRev* t = nullptr;
    for (auto& x : v)
        if (x.family == (uint8_t)fam)
            t = &x;
    const net::FamilyInfo* mine = net::family_info((uint8_t)fam);
    return dna_own::peer_reads(has, t != nullptr, t ? t->rev : 0, t ? t->minor : 0, mine ? mine->rev : 0);
}
// host: guest `id` has its own wallet now
bool dna_own_wallet(uint8_t id, net::Family fam)
{
    return id != 0 && own_dna_on() && dna_peer_reads(id, fam);
}
std::string dna_wallet_key(uint8_t id)
{
    std::string k = store::key_of(id);
    return k.empty() ? "id:" + std::to_string(id) : k; // (no stable key: kept in memory only)
}
// BUG-1713 (CRE-14): clear pending hunt credits on session end / world change
LIFECYCLE_STATE("dna.credit", lifecycle::kSession | lifecycle::kWorld, nullptr, [] { dna_ledger::g_credit.reset(); },
                []() -> size_t { return dna_ledger::g_credit.pending(); });
// BUG-1715 (CRE-36) / BUG-2226: erase ephemeral wallets on leave, rebind world generation on world change,
// and clear the wallet book and slot binding on session end so wallets never cross sessions or slots.
static void book_reset_world();
static void book_reset_session();
static void book_sync_before_mutation();
static void book_note_mutation(const std::string& key);
LIFECYCLE_HOOK("dna.ephemeral_wallet_leave", lifecycle::kPlayerLeave, 0,
               [](const lifecycle::Ctx& c) { g_book.w.erase("id:" + std::to_string(c.player)); }, false);
LIFECYCLE_HOOK("dna.ephemeral_wallet_session", lifecycle::kSessionEnd, 0,
               [](const lifecycle::Ctx&) { book_reset_session(); }, false);
LIFECYCLE_HOOK("dna.wallet_world", lifecycle::kWorldChange, 0,
               [](const lifecycle::Ctx&) { book_reset_world(); }, false);
// host: the world of the stage played (an editor keeps it)
static uint32_t wallet_world() { return g_wstate.stage_world ? g_wstate.stage_world : g_world; }
static int host_brain_level()
{
    return (game::mode_id() == modes::kCreature && game::avatar()) ? std::max(0, game::brain_level()) : 0;
}

// host: guest `id`'s own Creature budget (first sight: max(host_now, stage-progress floor), GD-55)
float dna_own_budget(uint8_t id)
{
    book_sync_before_mutation();
    bool made = false;
    const int lv = host_brain_level();
    const std::string key = dna_wallet_key(id);
    float b = g_book.budget(key, wallet_world(), game::dna(), &made, lv);
    if (made) {
        book_note_mutation(key);
        g_own_firsts++;
        LOG("dna: %s's own DNA starts at %.0f (host %.0f, brain %d, world %08X, GD-55)", g_sess.name_of(id).c_str(), b,
            game::dna(), lv, wallet_world());
    }
    return b;
}
void dna_owe_spendable(float amt, uint32_t world)
{
    if (!std::isfinite(amt) || !(amt > 0.f) || g_dna_refund_owed >= 100000.f)
        return;
    const uint32_t w = world ? world : wallet_world();
    if (g_dna_refund_owed <= 0.f)
        g_dna_refund_owed_world = w;
    else if (w && g_dna_refund_owed_world && g_dna_refund_owed_world != w)
        return;
    g_dna_refund_owed = std::min(100000.f, g_dna_refund_owed + amt);
}

// Pass 3 (CC-06): signed Cell->Creature leftover DNA carryover adjustment strictly inside a Guest's Own Wallet
// (both < 0 and > 0, clamped [0, kMaxValue]). No-op in Shared Pool (all.shared_dna == 1) and Own Progress.
void dna_adjust_guest_own_wallet(uint8_t pid, float delta)
{
    if (g_sess.role() != net::Role::Host || !g_sess.connected() || pid == 0 || pid >= 8 || !std::isfinite(delta) ||
        delta == 0.f || std::fabs(delta) > 10000.f)
        return;
    if (own_progress::active() || creature_rivals::use_own_progress())
        return;
    if (!dna_own_wallet(pid, net::Family::creature))
        return;
    const std::string key = dna_wallet_key(pid);
    float before = dna_own_budget(pid);
    float after = g_book.add(key, wallet_world(), delta, game::dna(), host_brain_level());
    book_note_mutation(key);
    LOG("dna: adjusted %s's own Creature wallet by %+.0f (carryover): %.0f -> %.0f (CC-06)",
        g_sess.name_of(pid).c_str(), delta, before, after);
}

// BUG-1771 (EARLY-01) / Pass 3 (CC-09): Host credits a Guest's Cell Draft Creature DNA payout into Host's
// authoritative ledger (own wallet g_book when all.shared_dna == 0, or spendable shared pool when all.shared_dna == 1)
// in Creature Together so Host's periodic MSG_DNA does not overwrite the Guest's payout.
void dna_credit_guest_bonus(uint8_t pid, float amt)
{
    if (g_sess.role() != net::Role::Host || !g_sess.connected() || pid == 0 || pid >= 8 || !(amt > 0.f) || amt > 10000.f)
        return;
    if (own_progress::active() || creature_rivals::use_own_progress())
        return;
    if (dna_own_wallet(pid, net::Family::creature)) {
        const std::string key = dna_wallet_key(pid);
        float before = dna_own_budget(pid);
        float after = g_book.add(key, wallet_world(), amt, game::dna(), host_brain_level());
        book_note_mutation(key);
        LOG("dna: credited +%.0f bonus to %s's own Creature wallet: %.0f -> %.0f (EARLY-01)", amt,
            g_sess.name_of(pid).c_str(), before, after);
    } else if (game::mode_id() == modes::kCreature && game::avatar()) {
        dna_defer_host_set_delta(amt, dna_own::kMaxValue);
        LOG("dna: credited +%.0f guest %u bonus to shared Creature pool (queued outside Present, EARLY-01)", amt,
            (unsigned)pid);
    } else {
        dna_owe_spendable(amt, wallet_world());
        LOG("dna: queued +%.0f spendable guest %u bonus for shared Creature pool while host away (world %08X, CC-09)",
            amt, (unsigned)pid, wallet_world());
    }
}

// host: a guest's own spend (d < 0): its wallet only
void dna_own_spend(uint8_t id, float d)
{
    const std::string key = dna_wallet_key(id);
    float before = dna_own_budget(id);
    float after = g_book.add(key, wallet_world(), d, game::dna(), host_brain_level());
    book_note_mutation(key);
    g_own_spends++;
    LOG("dna: %s spent %.0f of its own DNA: %.0f -> %.0f (the host's stays %.0f)", g_sess.name_of(id).c_str(), -d, before,
        after, game::dna());
}
// host, Cell: guest `id`'s own spent count (first sight: the host's count)
int dna_own_cell_spent(uint8_t id, int host_spent)
{
    book_sync_before_mutation();
    bool made = false;
    const std::string key = dna_wallet_key(id);
    int v = g_book.spent(key, wallet_world(), host_spent, &made);
    if (made) {
        book_note_mutation(key);
        g_own_firsts++;
        LOG("dna: %s's own Cell DNA starts with the host's spent count %d (world %08X)", g_sess.name_of(id).c_str(), v,
            wallet_world());
    }
    return v;
}
int dna_own_cell_spend(uint8_t id, int spent, int host_spent, int max_spent)
{
    const std::string key = dna_wallet_key(id);
    int before = dna_own_cell_spent(id, host_spent);
    int after = g_book.spend_cell(key, wallet_world(), spent, host_spent, max_spent);
    book_note_mutation(key);
    g_own_spends++;
    LOG("dna: %s's own cell editor spent %d: its spent count %d -> %d (the host's stays %d)", g_sess.name_of(id).c_str(),
        spent, before, after, host_spent);
    return after;
}
#endif // DNA_STORE_BOOK_ONLY

static std::string g_book_world;
static uint32_t g_book_world_gen = 1;
static uint32_t g_book_bound_gen = 0;
static std::map<std::string, uint32_t> g_book_provisional_gen;

static void book_reset_world()
{
    if (++g_book_world_gen == 0)
        g_book_world_gen = 1;
    g_book_provisional_gen.clear();
    g_book.restart();
}
static void book_reset_session()
{
    g_book.clear();
    g_book_world.clear();
    g_book_serial = 0;
    g_book_bound_gen = 0;
    g_book_provisional_gen.clear();
    if (++g_book_world_gen == 0)
        g_book_world_gen = 1;
}
static void book_note_mutation(const std::string& key)
{
    if (!store::world())
        g_book_provisional_gen[key] = g_book_world_gen;
}
static bool book_is_bound_to(const pstore::Store& s)
{
    return &s == store::world() && g_book_serial != 0 && g_book_serial == store::serial() &&
           !g_book_world.empty() && g_book_world == s.world;
}

// the store: every guest's wallet beside the host's save ("dna.own" v1), bound to the verified slot and session (BUG-2226)
static void book_load()
{
    pstore::Store* s = store::world();
    const uint32_t ser = store::serial();
    if (!s || !ser)
        return;
    const std::string cur_world = store::world_name();
    if (cur_world.empty())
        return;
    if (ser == g_book_serial && cur_world == g_book_world)
        return;

    const bool same_slot = !g_book_world.empty() && cur_world == g_book_world;
    const bool same_gen = (g_book_bound_gen == g_book_world_gen);
    const bool allow_provisional = same_slot || !same_gen;
    const uint32_t cur_w = wallet_world();

    std::map<std::string, dna_own::Wallet> keep;
    std::map<std::string, dna_own::Wallet> live_override;
    if (g_own_dna_store_fix) {
        if (same_slot && same_gen) {
            for (const auto& [k, x] : g_book.w) {
                if (!s->get(k, dna_own::kStoreFeature))
                    keep[k] = x;
                else if (auto pit = g_book_provisional_gen.find(k);
                         pit != g_book_provisional_gen.end() && pit->second == g_book_world_gen)
                    live_override[k] = x;
            }
        } else if (allow_provisional) {
            for (const auto& [k, gen] : g_book_provisional_gen) {
                if (gen != g_book_world_gen)
                    continue;
                auto it = g_book.w.find(k);
                if (it == g_book.w.end() || s->get(k, dna_own::kStoreFeature))
                    continue;
                dna_own::Wallet w = it->second;
                if (cur_w && w.creature.world && w.creature.world != cur_w)
                    w.creature = {};
                if (cur_w && w.cell.world && w.cell.world != cur_w)
                    w.cell = {};
                if (w.creature.world || w.cell.world)
                    keep[k] = w;
            }
        }
    }

    g_book.clear();
    g_book_provisional_gen.clear();
    g_book_world = cur_world;
    g_book_serial = ser;
    g_book_bound_gen = g_book_world_gen;
    if (!g_own_dna_store_fix) {
        LOG("dna: the host's world opened: every guest's own DNA starts again (creature.own_dna_store off)");
        return;
    }
    g_book.w = std::move(keep);
    int n = 0;
    for (auto& [k, p] : s->players) {
        const pstore::Record* r = s->get(k, dna_own::kStoreFeature);
        dna_own::Wallet x;
        if (r && r->ver == dna_own::kStoreVersion && dna_own::decode(r->data, x)) {
            if (auto oit = live_override.find(k); oit != live_override.end())
                g_book.w[k] = oit->second;
            else
                g_book.w[k] = x;
            n++;
            g_own_loaded++;
        }
    }
    if (n)
        LOG("dna: the guests' own DNA of %d players read from the store of %s", n, cur_world.c_str());
}
static void book_sync_before_mutation()
{
    if (store::world() && (store::serial() != g_book_serial || store::world_name() != g_book_world))
        book_load();
}
static void book_adopt(const std::string& from, const std::string& to)
{
    g_book.adopt(from, to);
    auto pit = g_book_provisional_gen.find(from);
    if (pit != g_book_provisional_gen.end() && from != to) {
        g_book_provisional_gen[to] = pit->second;
        g_book_provisional_gen.erase(pit);
    }
}
static void book_save(pstore::Store& s, int64_t now)
{
    if (!g_own_dna_store_fix || g_sess.role() != net::Role::Host)
        return;
    if (!book_is_bound_to(s))
        return;
    for (auto& [k, x] : g_book.w) {
        if (k.rfind("s:", 0) != 0)
            continue; // no stable key: memory only
        std::string name;
        for (auto& p : g_sess.players())
            if (p.id != 0 && store::key_of(p.id) == k)
                name = p.name;
        const bool live_present = !name.empty();
        // BUG-2170: do not resurrect an offline player evicted at the 64-player cap with a fresh seen timestamp.
        if (!live_present && s.was_pruned(k))
            continue;
        s.put(k, name, dna_own::kStoreFeature, dna_own::kStoreVersion, dna_own::encode(x), now,
              /*drop_empty=*/false, /*touch_seen=*/live_present);
    }
}
#ifndef DNA_STORE_BOOK_ONLY
static bool g_book_reg = store::add({dna_own::kStoreFeature, book_save, book_adopt,
                                     book_load}); // BUG-1850: wire Feature::opened so reloaded saves populate ledger

// BUG-1850: in Own Wallet mode (all.shared_dna == 0), advance evolution_bar by `bar_step` (1/N paced when
// all.dna_pace is on) while crediting full spendable `raw` DNA to Host and every Guest wallet.
static void dna_apply_own_wallet_gain_now(float raw, float bar_step)
{
    if (!(raw > 0.f) || !std::isfinite(raw))
        return;
    book_sync_before_mutation(); // BUG-1868: ensure ledger matches current world store so bar_step is never dropped after load
    const float step = (std::isfinite(bar_step) && bar_step > 0.f) ? std::min(bar_step, raw) : raw;
    if (g_mode == modes::kCreature && game::avatar() && store::serial() == g_book_serial)
        g_book.observe(game::evolution_bar(), wallet_world(), store::serial());
    const float before = game::dna();
    // BUG-2037: game::dna_set_and_bar overrides AddEvolutionPoints's floating gold popup from `step` to `raw`
    // (producing ONE clean +raw popup without advancing cPlayer+0x10F0 beyond `step`); if step <= 0, fire directly.
    game::dna_set_and_bar(std::min(dna_own::kMaxValue, std::max(0.f, before) + raw), step);
    const float direct_popup = game::creature_dna_popup_direct(game::creature_dna_popup_full_enabled(), raw, step);
    if (g_mode == modes::kCreature && direct_popup >= 0.5f)
        game::show_creature_dna_popup(direct_popup);
    if (g_mode == modes::kCreature && game::avatar() && store::serial() == g_book_serial)
        g_book.observe(game::evolution_bar(), wallet_world(), store::serial());
    const float extra = raw - step;
    if (extra > 0.001f) {
        const uint32_t ww = wallet_world();
        if (ww) {
            for (auto& [k, x] : g_book.w) {
                if (x.creature.world == ww) {
                    x.creature.value = std::min(dna_own::kMaxValue, x.creature.value + extra);
                    book_note_mutation(k);
                }
            }
        }
    }
}

// Defer Present()-originated Host DNA mutations (MSG_DNA_ADD, owed payment, bonus credit) onto run_outside_frame.
struct PendingHostDnaOp {
    enum class Kind : uint8_t { AddRaw, SetDeltaRaw, OwnWalletGain };
    Kind kind = Kind::AddRaw;
    uint32_t gen = 0;
    uint32_t world = 0;
    float a = 0.f;
    float b = 0.f;
};
static std::deque<PendingHostDnaOp> g_host_dna_ops;
static bool g_host_dna_queued = false;
static uint32_t g_host_dna_gen = 1;

static void dna_clear_host_ops()
{
    ++g_host_dna_gen;
    g_host_dna_ops.clear();
}

static void flush_host_dna_ops_task(void*)
{
    g_host_dna_queued = false;
    while (!g_host_dna_ops.empty()) {
        const PendingHostDnaOp op = g_host_dna_ops.front();
        g_host_dna_ops.pop_front();
        if (op.gen != g_host_dna_gen || !g_sess.connected() || g_sess.role() != net::Role::Host ||
            own_progress::active())
            continue;
        const uint32_t ww = wallet_world();
        if (op.world && ww && op.world != ww)
            continue;
        if (game::mode_id() != modes::kCreature || !game::avatar()) {
            // Host left Creature (editor/load) before run_outside_frame ran: carry into owed pools so nothing is lost.
            // Pass 3 (CC-10): preserve spendable-only SetDeltaRaw ops in g_dna_refund_owed (never advancing bar).
            if (op.kind == PendingHostDnaOp::Kind::SetDeltaRaw && op.a > 0.f) {
                dna_owe_spendable(op.a, op.world ? op.world : ww);
            } else if (op.a > 0.f && g_dna_owed < 100000.f) {
                if (g_dna_owed <= 0.f)
                    g_dna_owed_world = op.world ? op.world : ww;
                g_dna_owed = std::min(100000.f, g_dna_owed + op.a);
            } else if (op.kind == PendingHostDnaOp::Kind::AddRaw && op.a < 0.f) {
                if (g_dna_spend_owed >= 0.f)
                    g_dna_spend_owed_world = op.world ? op.world : ww;
                g_dna_spend_owed += op.a;
            }
            continue;
        }
        switch (op.kind) {
        case PendingHostDnaOp::Kind::AddRaw:
            if (op.a < 0.f) {
                const float avail = std::max(0.f, game::dna());
                const float dd = std::max(op.a, -avail);
                if (dd < 0.f)
                    game::dna_add_raw(dd);
                const float shortfall = op.a - dd;
                if (shortfall < -0.5f && settings::get(settings::kSharedDna) == 1) {
                    if (g_dna_spend_owed >= 0.f)
                        g_dna_spend_owed_world = op.world ? op.world : ww;
                    g_dna_spend_owed += shortfall;
                }
            } else if (op.a > 0.f) {
                game::dna_add_raw(op.a);
            }
            break;
        case PendingHostDnaOp::Kind::SetDeltaRaw:
            if (op.a > 0.f)
                game::dna_set_raw(std::min(std::max(0.f, game::dna()) + op.a, op.b));
            break;
        case PendingHostDnaOp::Kind::OwnWalletGain:
            dna_apply_own_wallet_gain_now(op.a, op.b);
            break;
        }
    }
}

static void queue_host_dna_op(PendingHostDnaOp op)
{
    op.gen = g_host_dna_gen;
    op.world = wallet_world();
    g_host_dna_ops.push_back(op);
    if (H) {
        if (!g_host_dna_queued) {
            g_host_dna_queued = true;
            H->run_outside_frame(flush_host_dna_ops_task, nullptr);
        }
    } else {
        flush_host_dna_ops_task(nullptr);
    }
}

void dna_apply_own_wallet_gain(float raw, float bar_step)
{
    if (!(raw > 0.f) || !std::isfinite(raw))
        return;
    queue_host_dna_op({PendingHostDnaOp::Kind::OwnWalletGain, 0, 0, raw, bar_step});
}

void dna_defer_host_add_raw(float delta)
{
    if (!std::isfinite(delta) || delta == 0.f)
        return;
    queue_host_dna_op({PendingHostDnaOp::Kind::AddRaw, 0, 0, delta, 0.f});
}

void dna_defer_host_set_delta(float delta, float cap)
{
    if (!std::isfinite(delta) || !(delta > 0.f) || !std::isfinite(cap))
        return;
    queue_host_dna_op({PendingHostDnaOp::Kind::SetDeltaRaw, 0, 0, delta, cap});
}

// every frame (before the away state, so a payment of owed DNA in this frame is seen in the next): the host's
// world store and the party's income
void own_dna_tick()
{
    if (g_sess.role() != net::Role::Host)
        return;
    book_load();
    // Pass 3 (CC-09 / CC-10): pay world-scoped spendable-only owed DNA (refunds, Cell Draft bonus) via SetDeltaRaw
    // outside Present so it never advances mEvolutionBar (+0x10F0) or leaks across worlds.
    if (g_dna_refund_owed > 0.f && g_sess.connected()) {
        auto o = dna_route::owed(true, g_mode, stage_mode(g_mode), game::avatar() != nullptr, g_world,
                                 g_dna_refund_owed_world, modes::kCreature);
        if (o == dna_route::Owed::Pay) {
            const float pay = g_dna_refund_owed;
            g_dna_refund_owed = 0.f;
            g_dna_refund_owed_world = 0;
            dna_defer_host_set_delta(pay, dna_own::kMaxValue);
            LOG("dna: paying +%.0f spendable-only owed DNA (queued outside Present, CC-09/CC-10)", pay);
            feed(std::string(i18n::tr("Queued DNA credited: +")) + std::to_string((int)std::lround(pay)) +
                 i18n::tr(" DNA"));
        } else if (o == dna_route::Owed::Clear) {
            LOG("dna: spendable owed DNA %.1f dropped: owed in world %08X, now mode %08X world %08X",
                g_dna_refund_owed, g_dna_refund_owed_world, g_mode, g_world);
            g_dna_refund_owed = 0.f;
            g_dna_refund_owed_world = 0;
        }
    }
    // BUG-1850 / BUG-1868: handle live flips of all.shared_dna (0 <-> 1) cleanly without zeroing Guest wallets
    // in Editor, Load, or Cell stage; defer Creature seeding until avatar is live and !world::save_busy().
    if (g_sess.connected()) {
        const int cur_mode = own_progress::dna_mode();
        if (g_last_dna_mode >= 0 && cur_mode != g_last_dna_mode) {
            LOG("dna: live all.shared_dna switch %d -> %d (host dna=%.0f, BUG-1850)", g_last_dna_mode, cur_mode,
                game::dna());
            g_book.restart();
            if (cur_mode == own_progress::kOwnWallet && g_last_dna_mode == own_progress::kShared) {
                if (g_mode == modes::kCell) {
                    int host_spent = 0;
                    bool have_spent = cellsync::spent_dna(host_spent);
                    const uint32_t ww = wallet_world();
                    const float clamped = std::clamp((float)host_spent, dna_own::kMinCellSpent, dna_own::kMaxValue);
                    for (auto& [k, x] : g_book.w)
                        x.cell = (ww && have_spent) ? dna_own::Purse{ww, clamped} : dna_own::Purse{};
                    g_pending_wallet_seed = false;
                } else {
                    g_pending_wallet_seed = true;
                }
            } else {
                g_pending_wallet_seed = false;
            }
            g_dna_sent_to.clear();
            g_dna_sent = -1.f;
        }
        g_last_dna_mode = cur_mode;
        if (g_pending_wallet_seed && cur_mode == own_progress::kOwnWallet) {
            if (g_mode == modes::kCell) {
                int host_spent = 0;
                bool have_spent = cellsync::spent_dna(host_spent);
                const uint32_t ww = wallet_world();
                const float clamped = std::clamp((float)host_spent, dna_own::kMinCellSpent, dna_own::kMaxValue);
                for (auto& [k, x] : g_book.w)
                    x.cell = (ww && have_spent) ? dna_own::Purse{ww, clamped} : dna_own::Purse{};
                g_pending_wallet_seed = false;
                g_dna_sent_to.clear();
                g_dna_sent = -1.f;
            } else if (g_mode == modes::kCreature && game::avatar() && !world::save_busy() &&
                       std::isfinite(game::dna())) {
                const uint32_t ww = wallet_world();
                const float host_now = std::max(0.f, game::dna());
                if (ww) {
                    for (const auto& p : g_sess.players()) {
                        if (p.id != 0) {
                            const std::string k = dna_wallet_key(p.id);
                            g_book.w[k].creature = {ww, host_now};
                            book_note_mutation(k);
                        }
                    }
                    g_pending_wallet_seed = false;
                    g_dna_sent_to.clear();
                    g_dna_sent = -1.f;
                }
            }
        }
    } else {
        g_last_dna_mode = -1;
        g_pending_wallet_seed = false;
    }
    if (!own_dna_on() || !g_sess.connected()) {
        g_book.restart();
        return;
    }
    if (g_mode != modes::kCreature || !game::avatar())
        return; // an editor, a load: the baseline is kept (no gain there); a load opens a new store
    float g = g_book.observe(game::evolution_bar(), wallet_world(), store::serial());
    if (g > 0)
        trace::line("dna", "party +%.1f -> every own DNA of world %08X (%d wallets)", g, wallet_world(), (int)g_book.w.size());
}

// BUG-1341 (lab 20261120-041304 dna_notice, dna_away): the host's DNA totals go out in the frame's totals phase, the
// income observer above runs later in the same frame (the stage phase). A party gain of frame N went to the guests in
// frame N+1 with its causes and every guest's OLD wallet (only the bar moved: guest log "dna: own 0 -> 0, bar 0.0 ->
// party 3.5 cause=hunt:1+4"), the wallet's step came one total later without its cause ("own 0 -> 4 ... cause=unknown").
// On: the totals phase credits the gain first (the same observer: a second call in one frame sees no step), only while
// the host plays its creature in this frame and the last (no load, no editor in between: the world and the store are
// the ones the observer knows). Off: the credit waits for the stage phase (0.7.16 before the fix).
bool g_own_dna_cause_fix = true;
COOP_FIX("creature.own_dna_cause", "BUG-1341", g_own_dna_cause_fix,
         "creature: a party gain reaches every guest's own DNA in the same total as its cause (off: one total later, cause unknown)");
uint32_t g_own_early = 0; // tests: gains credited from the totals phase
void own_dna_credit_now()
{
    if (!g_own_dna_cause_fix || g_sess.role() != net::Role::Host || !own_dna_on() || !g_sess.connected())
        return;
    if (g_mode != modes::kCreature || game::mode_id() != modes::kCreature || !game::avatar())
        return;
    if (store::serial() != g_book_serial)
        return; // a store opened since the stage phase read it: that phase starts the new baseline
    float g = g_book.observe(game::evolution_bar(), wallet_world(), store::serial());
    if (g > 0) {
        g_own_early++;
        trace::line("dna", "party +%.1f -> every own DNA of world %08X (%d wallets, with the total)", g, wallet_world(),
                    (int)g_book.w.size());
    }
}

// BUG-1311: MSG_DNA is sent from the frame's totals phase, before the frame reads the game's mode (g_mode): in the first
// frame after the host's editor (or a load) the host has its avatar again while g_mode still names the editor, and every
// guest with its own wallet got the host's own DNA as a shared total (the guest's game went to the host's DNA through
// AddEvolutionPoints, whose bar step stays: a guest that had spent more than the host ran ahead of the party's bar).
// Lab 20261119-102828 evo_screens_switch_lowfps (guest "115 -> 65 cause=unknown"), 20261119-110020 evo_bar_editors.
// On: the game's mode now decides. Off: g_mode (0.7.16 before the fix).
bool g_own_dna_edge_fix = true;
COOP_FIX("creature.own_dna_edge", "BUG-1311", g_own_dna_edge_fix,
         "creature: the host's first DNA total after its editor or a load is each guest's own (not the host's DNA for one frame)");
uint32_t g_own_edge_strays = 0; // tests: totals of the host's DNA sent to a guest with its own wallet at a mode edge

// host: the total and the tail for guest `id` (MSG_DNA is sent per guest)
float dna_total_for(uint8_t id, float host_total, dna_own::Tail& tail)
{
    tail = {};
    tail.bar = game::evolution_bar();
    tail.world = wallet_world();
    bool creature = g_own_dna_edge_fix ? game::mode_id() == modes::kCreature : g_mode == modes::kCreature;
    if (!creature && game::mode_id() == modes::kCreature && dna_own_wallet(id, net::Family::creature))
        g_own_edge_strays++; // (the fix off: the stray total of BUG-1311)
    if (!creature || !dna_own_wallet(id, net::Family::creature))
        return host_total;
    tail.flags = dna_own::kFlagOwn;
    return dna_own_budget(id);
}

// BUG-1310: the lab's gates (the sync-check, the trace line's dna_own=, coop.wstate's wallet rows) compared every guest's
// DNA with the host's own; with own wallets the two differ on purpose. The host names what each guest's game must show:
// its wallet (first sight not yet: the host's DNA now, what the wallet will start at). False: that guest plays the shared
// pool (the setting, creature.mode host, an older mod) and is compared with the host's DNA as before. Off: never (every
// guest compared with the host's DNA, 0.7.16 before the fix).
bool g_own_dna_gates_fix = true;
COOP_FIX("diag.own_dna", "BUG-1310", g_own_dna_gates_fix,
         "sync-check, monitor, detector: a guest with its own DNA is compared with the host's record of its wallet (the bar stays the party's)");
bool dna_own_expect(uint8_t id, float& v)
{
    if (!g_own_dna_gates_fix || g_sess.role() != net::Role::Host || !dna_own_wallet(id, net::Family::creature))
        return false;
    std::string k = dna_wallet_key(id);
    v = g_book.has_budget(k, wallet_world()) ? g_book.w[k].creature.value
                                             : dna_own::late_join_budget(game::dna(), host_brain_level());
    return true;
}
bool dna_own_expect_cell(uint8_t id, int host_spent, int& v)
{
    if (!g_own_dna_gates_fix || g_sess.role() != net::Role::Host || !dna_own_wallet(id, net::Family::npc))
        return false;
    auto it = g_book.w.find(dna_wallet_key(id));
    v = it != g_book.w.end() && it->second.cell.world == wallet_world()
            ? (int)it->second.cell.value
            : (int)std::clamp((float)host_spent, dna_own::kMinCellSpent, dna_own::kMaxValue);
    return true;
}
// host, the trace line (BUG-1310): " dna_own=<id>:<v>,..." of every guest with its own wallet (Creature), "" for none
std::string dna_own_field()
{
    if (g_mode != modes::kCreature)
        return "";
    std::string o;
    char b[32];
    for (auto& p : g_sess.players()) {
        float v;
        if (p.id == 0 || !dna_own_expect(p.id, v))
            continue;
        snprintf(b, sizeof b, "%s%u:%.0f", o.empty() ? " dna_own=" : ",", p.id, v);
        o += b;
    }
    return o;
}

void dna_send_spend(float amount)
{
    if (g_sess.role() != net::Role::Client || !g_sess.connected() || amount <= 0)
        return;
    net::Writer w;
    w.f32(-amount);
    g_sess.send_reliable_to(0, net::MSG_DNA_ADD, w);
    g_dna_stats.spends_sent++;
}

std::string own_dna_status()
{
    std::string o;
    char b[260];
    snprintf(b, sizeof b, "own dna: on=%d fix=%d bar_set=%d store=%d heard=%d bar_heard=%.1f firsts=%u spends=%u loaded=%u totals=%u applied=%u steps=%u credited=%.1f edge=%d strays=%u gates=%d cause=%d early=%u\n",
             (int)own_dna_on(), (int)g_own_dna_fix, (int)g_dna_bar_set_fix, (int)g_own_dna_store_fix, (int)g_own_heard,
             g_own_bar_heard, g_own_firsts, g_own_spends, g_own_loaded, g_dna_stats.own_totals, g_dna_stats.own_applied, g_book.steps,
             g_book.credited, (int)g_own_dna_edge_fix, g_own_edge_strays, (int)g_own_dna_gates_fix, (int)g_own_dna_cause_fix,
             g_own_early);
    o += b;
    for (auto& p : g_sess.players()) {
        if (p.id == 0 || g_sess.role() != net::Role::Host)
            continue;
        std::string k = dna_wallet_key(p.id);
        auto it = g_book.w.find(k);
        snprintf(b, sizeof b, "wallet %u '%s': reads_own=%d creature=%s%.1f cell=%s%d\n", p.id, p.name.c_str(),
                 (int)dna_peer_reads(p.id, net::Family::creature),
                 it != g_book.w.end() && it->second.creature.world == wallet_world() ? "" : "(other world) ",
                 it != g_book.w.end() ? it->second.creature.value : -1.f,
                 it != g_book.w.end() && it->second.cell.world == wallet_world() ? "" : "(other world) ",
                 it != g_book.w.end() ? (int)it->second.cell.value : -1);
        o += b;
    }
    return o;
}

} // namespace coop_core

// BUG-1921: never initialize a purse or look up a reused slot during the leave callback.
float dna_own::charge_departed_wallet(const std::string& key, uint32_t world)
{
    auto& book = coop_core::g_book;
    if (!book.has_budget(key, world))
        return 0;
    float& value = book.w.at(key).creature.value;
    const float fee = revive::dna_cost(value);
    if (fee > 0) {
        value -= fee;
        coop_core::book_note_mutation(key);
        coop_core::g_own_spends++;
    }
    return fee;
}
#endif // DNA_STORE_BOOK_ONLY
