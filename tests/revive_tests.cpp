// Native tests of revive_logic.h (WP-R1 of 0.7.17, BUG-1472; rules from PR #214 by IltonBJSilva): who catches a lethal
// hit (the pack first), the window, the revive, the party wipe, the price per DNA mode, the progress debt, the wire of
// MSG_RESCUE and the old-peer gate (make test, under ASan / UBSan).
#include <cmath>
#include <cstdio>

#include "net/interp.h"
#include "revive_logic.h"

static int g_fail = 0;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                             \
        }                                                         \
    } while (0)

using namespace revive;

static bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

// A one-slot noun list. The pool can reissue the same address with a different mID.
static game::LiveRef listed;
bool game::alive(const game::LiveRef& r)
{
    return r.p && listed.p == r.p && r.noun == listed.noun && r.serial == listed.serial;
}

static void knockout_identity()
{
    int slot, other;
    listed = {&slot, 71, 0x18EB45Eu};
    const game::LiveRef held = listed;
    CHECK(knockout_target(held, &slot) == &slot);
    CHECK(!knockout_target(held, &other));
    CHECK(!knockout_target(held, nullptr));
    listed = {};
    CHECK(!knockout_target(held, &slot)); // destroyed before the next tick
    listed = {&slot, 72, held.noun};
    CHECK(!knockout_target(held, &slot)); // a late verdict must never kill a replacement avatar
    CHECK(knockout_target(listed, &slot) == &slot);
    listed = {&slot, 71, 0x18EBADCu};
    CHECK(!knockout_target(held, &slot)); // even a matching serial cannot change the noun
}

static void catching()
{
    HitIn in;
    CHECK(catch_hit(in) == Catch::Pass); // not lethal
    in.lethal = true;
    CHECK(catch_hit(in) == Catch::Pass); // revive off, the pack not there: the game's death (0.7.16.1)
    in.pack = true;
    in.revive = in.partner_here = true;
    CHECK(catch_hit(in) == Catch::Pack); // the pack rescue is the first line (owner question 4, provisional)
    in.pack = false;
    CHECK(catch_hit(in) == Catch::Down);
    in.partner_here = false;
    CHECK(catch_hit(in) == Catch::Pass); // alone: nobody could revive it
    in.partner_here = true;
    in.host_reads = false;
    CHECK(catch_hit(in) == Catch::Pass); // a guest under an older host (creature 1.2): dies as before
    in.host_reads = true;
    in.revive = false;
    CHECK(catch_hit(in) == Catch::Pass); // creature.revive off: the hit kills
    CHECK(lethal(10, 10) && lethal(11, 10) && !lethal(9, 10) && !lethal(10, 0) && !lethal(NAN, 5) && !lethal(-1, 5));
}

static void window_and_revive()
{
    Watch w;
    CHECK(begin_ok(w, 1) && !begin_ok(w, 0));
    w = {1, true, 100.0, -1, false};
    CHECK(!begin_ok(w, 1)); // repeated K_DOWN for the same active knockout must not restart its timer
    CHECK(!begin_ok(w, 0));
    CHECK(begin_ok(w, 2)); // H10-A: strictly newer knockout replaces an orphaned active watch cleanly
    Watch w_active_hi{5, true, 100.0, -1, false};
    CHECK(!begin_ok(w_active_hi, 4) && !begin_ok(w_active_hi, 5) && begin_ok(w_active_hi, 6));
    Watch w_active_wrap{0xFFFFFFFFu, true, 100.0, -1, false};
    CHECK(!begin_ok(w_active_wrap, 0xFFFFFFFFu) && begin_ok(w_active_wrap, 1));
    CHECK(K_CANCEL == 4);
    CHECK(step(w, false, 110, kWindowS) == Step::Waiting);
    CHECK(near((float)seconds_left(w, 110, kWindowS), 50));
    CHECK(step(w, true, 111, kWindowS) == Step::Waiting && near(revive_progress(w, 111), 0));
    CHECK(near(revive_progress(w, 111.75), 0.5f));
    CHECK(step(w, false, 112, kWindowS) == Step::Waiting && w.near_since < 0); // the partner stepped away: again
    CHECK(step(w, true, 113, kWindowS) == Step::Waiting);
    CHECK(step(w, true, 114.5, kWindowS) == Step::Revived);
    // a revive that would end after the window does not count
    Watch late{2, true, 0.0, -1, false};
    CHECK(step(late, true, 59.0, kWindowS) == Step::Waiting);
    CHECK(step(late, true, 60.0, kWindowS) == Step::Expired);
    // give up: expired at once, also with a partner next to it
    Watch g{3, true, 0.0, -1, true};
    CHECK(step(g, true, 1.0, kWindowS) == Step::Expired);
    // an ended knockout's repeated request does not start a new one; a newer number does (also over the wrap)
    Watch e{5, false, 0, -1, false};
    CHECK(!begin_ok(e, 5) && !begin_ok(e, 4) && begin_ok(e, 6));
    Watch wrap{0xFFFFFFFFu, false, 0, -1, false};
    CHECK(begin_ok(wrap, 1));
    CHECK(step(e, true, 0, kWindowS) == Step::Waiting); // an ended one: no verdict twice
}

static void interrupted_knockouts()
{
    Watch w{1, true, 100, 101, false, {"s:guest", 7, true}};
    w.lose_state();
    CHECK(!w.active && w.near_since < 0 && w.awaiting_retry(103));
    CHECK(!w.resume(2, "s:guest", 7, 103));
    CHECK(!w.resume(1, "s:other", 7, 103));
    CHECK(!w.resume(1, "s:guest", 8, 103));
    CHECK(w.resume(1, "s:guest", 7, 103));
    CHECK(seconds_left(w, 103, kWindowS) == 57 && step(w, true, 103, kWindowS) == Step::Waiting);
    CHECK(!w.resume(1, "s:guest", 7, 104)); // No second timer for a repeated packet.
    w.lose_state();
    CHECK(w.resume(1, "s:guest", 7, 159));
    CHECK(step(w, true, 160, kWindowS) == Step::Expired);
    w.lose_state();
    CHECK(!w.awaiting_retry(170) && !w.resume(1, "s:guest", 7, 170)); // Guest has already self-resolved.
    w.cancel();
    CHECK(!w.awaiting_retry(105) && !w.resume(1, "s:guest", 7, 105) && !begin_ok(w, 1));
}

static void interrupted_helpers()
{
    Watch helper{1, true, 10, -1, false, {"s:guest", 7, true}};
    Watch victim{2, true, 11, -1, false};
    CHECK(helper.pending());
    helper.lose_state();
    // The first fresh position reports the held 1 HP. Until K_DOWN resumes, that does not
    // make the knocked-out player a standing helper or let the host save the world.
    CHECK(helper.pending());
    CHECK(step(victim, !helper.pending(), 14, kWindowS) == Step::Waiting);
    CHECK(step(victim, !helper.pending(), 14 + kHoldS, kWindowS) == Step::Waiting);
    CHECK(victim.near_since < 0);
    CHECK(helper.resume(1, "s:guest", 7, 16));
    CHECK(helper.pending());
    helper.cancel();
    CHECK(!helper.pending());
    CHECK(step(victim, !helper.pending(), 17, kWindowS) == Step::Waiting);
    CHECK(step(victim, !helper.pending(), 17 + kHoldS, kWindowS) == Step::Revived);
}

static void wipe()
{
    double since = -1;
    CHECK(!wipe_due(since, true, false, 10) && near((float)since, 10));
    CHECK(!wipe_due(since, true, false, 11.9));
    CHECK(wipe_due(since, true, false, 12.1) && since < 0);
    CHECK(!wipe_due(since, true, true, 13) && since < 0); // someone stands
    CHECK(!wipe_due(since, false, false, 13) && since < 0); // nobody down
}

static void helper_recovery()
{
    Watch w{7, true, 10};
    w.lose_state(); // Still connected at expiry, but PlayerState is stale.
    CHECK(interrupted_expired(w, 70, kWindowS));
    w.finish(true, 70, false);
    w.observe_peer(71, false, kHoldHealth);
    CHECK(w.blocks_helper());
    w.observe_peer(72, true, 0.f);
    CHECK(!w.blocks_helper());

    w.finish(true, 73, true); // PF_DEAD already set when the host delivers the verdict.
    CHECK(!w.blocks_helper());
    w.finish(true, 80);
    w.observe_peer(81, false, 1.f);
    CHECK(w.blocks_helper()); // Pre-verdict held HP.
    w.state_received_at = 82;
    w.observe_peer(82, false, 25.f);
    CHECK(!w.blocks_helper()); // Respawn without PF_DEAD.
    w.finish(true, 90);
    w.observe_peer(95, false, 1.f);
    CHECK(w.blocks_helper());
    w.observe_peer(98, false, 1.f);
    CHECK(w.blocks_helper()); // A lost PF_DEAD and a delayed K_RESULT are indistinguishable at 1 HP.
    w.state_received_at = 98;
    w.observe_peer(98, false, 25.f);
    CHECK(!w.blocks_helper());
    Watch other{8, true, 97};
    CHECK(step(other, !w.blocks_helper(), 98, kWindowS) == Step::Waiting);
    CHECK(step(other, !w.blocks_helper(), 98 + kHoldS, kWindowS) == Step::Revived);

    w.finish(true, 100);
    w.cancel();
    CHECK(!w.blocks_helper());
    w.finish(true, 101);
    CHECK(sea_monster_respawned(0, false, 0));
    w.give_up(); // A late K_GIVE_UP can precede the hatchling's PlayerState.
    CHECK(w.blocks_helper());
    w.state_received_at = 102;
    w.observe_peer(102, false, 25.f);
    CHECK(!w.blocks_helper());

    Watch neighbor{8, true, 102};
    w = {9, true, 102};
    w.give_up(); // Manual K_GIVE_UP while still held at 1 HP.
    CHECK(w.gave_up && step(w, false, 103, kWindowS) == Step::Expired);
    w.finish(true, 103, false, {kPriceWallet, 8.f});
    CHECK(!w.pending() && w.blocks_helper());
    CHECK(!w.observe_peer(103.9, false, kHoldHealth).id);
    for (double at : {104., 104. + kHoldS}) {
        w.observe_peer(at, false, kHoldHealth);
        CHECK(step(neighbor, !w.blocks_helper(), at, kWindowS) == Step::Waiting);
    }
    CHECK(neighbor.near_since < 0);
    Watch dead = w, recovered = w;
    dead.observe_peer(106, true, 0.f);
    CHECK(!dead.blocks_helper());
    recovered.state_received_at = 106;
    recovered.observe_peer(106, false, kHoldHealth + 1.f);
    CHECK(recovered.blocks_helper());
    recovered.state_received_at = 107;
    recovered.observe_peer(107, false, kHoldHealth + 1.1f);
    CHECK(!recovered.blocks_helper());
    // Host stands out of reach. Both guests are down next to each other. Guest 1 gave up
    // at t=103, but K_RESULT has still not arrived when t=112.5 rolls around.
    w.give_up(); // duplicate
    const bool host_near = false;
    double since = -1;
    for (double at : {109., 110., 111.5, 112.5}) {
        CHECK(!wipe_due(since, true, true, at));
        auto retry = w.observe_peer(at, false, kHoldHealth);
        CHECK(retry.id == 9 && retry.result == R_EXPIRED);
        CHECK(retry.price.kind == kPriceWallet && retry.price.amount == 8.f);
        CHECK(!w.observe_peer(at + 0.1, false, kHoldHealth).id);
        CHECK(step(neighbor, host_near || !w.blocks_helper(), at, kWindowS) == Step::Waiting);
    }
    CHECK(w.blocks_helper() && neighbor.near_since < 0);
    CHECK(!w.observe_peer(114, false, 0.f).id && w.blocks_helper()); // missing state
    CHECK(!w.observe_peer(115, true, 0.f).id && !w.blocks_helper());
    CHECK(!w.observe_peer(116, false, 1.f).id);
    CHECK(!begin_ok(w, 9) && begin_ok(w, 10));
    w = {10, true, 117};
    CHECK(!w.observe_peer(119, false, 1.f).id);
}

static void surrendered_helper_with_cached_hp()
{
    // A and B are down side by side. The live host is outside rescue range.
    Watch a{1, true, 10}, b{2, true, 10};
    net::SnapshotBuffer cache;
    net::PlayerState st;
    auto receive = [&](double at, float hp) {
        st.time_ms = uint32_t(at * 1000);
        st.health = hp;
        cache.push(st, at);
        a.state_received_at = at;
    };
    receive(9.95, 25.f);
    a.give_up(); // K_DOWN and K_GIVE_UP arrive, but A's first 1.1 s of PlayerStates are lost.
    CHECK(step(a, false, 11, kWindowS) == Step::Expired);
    a.finish(true, 11);
    CHECK(cache.age(11.05) < 2.0);
    a.observe_peer(11.05, false, cache.latest().health);
    CHECK(a.blocks_helper());
    CHECK(step(b, !a.blocks_helper(), 11.05, kWindowS) == Step::Waiting);

    // K_RESULT is delayed longer than the revive hold. A is still at 1 HP.
    for (double at : {11.1, 12.0, 11.1 + kHoldS}) {
        receive(at, kHoldHealth);
        auto retry = a.observe_peer(at, false, cache.latest().health);
        if (at == 12.0)
            CHECK(retry.id == a.id && retry.result == R_EXPIRED);
        CHECK(step(b, !a.blocks_helper(), at, kWindowS) == Step::Waiting);
    }
    CHECK(b.near_since < 0 && a.blocks_helper());
    receive(13, 25.f); // A really respawned.
    a.observe_peer(13, false, cache.latest().health);
    CHECK(!a.blocks_helper());
}

static void wipe_and_lethal_delivery()
{
    Watch active{1, true, 50}, gap{2, true, 52};
    gap.lose_state();
    active.party_wipe(55);
    gap.party_wipe(55);
    CHECK(step(active, false, 55, kWindowS) == Step::Expired);
    CHECK(interrupted_expired(gap, 55, kWindowS));
    CHECK(!local_helper(false, true, true)); // held for a deferred kill
    CHECK(local_helper(false, false, true));

    Watch victim{3, true, 55};
    gap.finish(true, 55);
    CHECK(!gap.pending() && gap.blocks_helper());
    CHECK(step(victim, !gap.blocks_helper(), 56, kWindowS) == Step::Waiting);
    CHECK(step(victim, !gap.blocks_helper(), 56 + kHoldS, kWindowS) == Step::Waiting);
    gap.death_confirmed();
    CHECK(!gap.blocks_helper());
    CHECK(step(victim, !gap.blocks_helper(), 59, kWindowS) == Step::Waiting);
    CHECK(step(victim, !gap.blocks_helper(), 59 + kHoldS, kWindowS) == Step::Revived);
    active.finish(false, 55);
    CHECK(!active.blocks_helper());
}

static void prices()
{
    CHECK(near(dna_cost(100), 10) && near(dna_cost(95), 10) && near(dna_cost(5), 1) && near(dna_cost(0.5f), 0) &&
          near(dna_cost(1), 1) && near(dna_cost(NAN), 0));
    PriceIn in;
    in.player_dna = 200;
    in.pool_dna = 500;
    // own wallet: the downed player's own wallet
    in.dna_mode = 0;
    in.own_wallet = true;
    Price p = price_for(in);
    CHECK(p.kind == kPriceWallet && near(p.amount, 20));
    // own wallet, but no wallet (host creature mode, creature.own_dna off): the shared pool (capped at 25 DNA, GD-26)
    in.own_wallet = false;
    p = price_for(in);
    CHECK(p.kind == kPricePool && near(p.amount, 25));
    // shared: the pool (min(10% of pool, 25 DNA), GD-26)
    in.dna_mode = 1;
    in.own_wallet = true;
    p = price_for(in);
    CHECK(p.kind == kPricePool && near(p.amount, 25));
    // shared pool under 250 DNA pays exact 10% (uncapped)
    in.pool_dna = 150;
    p = price_for(in);
    CHECK(p.kind == kPricePool && near(p.amount, 15));
    in.pool_dna = 500;
    // own progress: a debt of its own DNA's share
    in.dna_mode = 2;
    p = price_for(in);
    CHECK(p.kind == kPriceDebt && near(p.amount, 20));
    // creature.revive_debt off: PR #214's rule, the host's total
    in.own_price = false;
    p = price_for(in);
    CHECK(p.kind == kPricePool && near(p.amount, 50));
    // nothing to pay
    in.own_price = true;
    in.player_dna = 0;
    p = price_for(in);
    CHECK(p.kind == kPriceNone && near(p.amount, 0));
}

static void debt()
{
    float d = 30;
    CHECK(near(pay_from_gain(d, 10), 0) && near(d, 20));
    CHECK(near(pay_from_gain(d, 25), 5) && near(d, 0));
    CHECK(near(pay_from_gain(d, 7), 7) && near(d, 0)); // paid: the gains count whole
    d = 5;
    CHECK(near(pay_from_gain(d, -3), -3) && near(d, 5)); // a spend is not a gain
    d = NAN;
    CHECK(near(pay_from_gain(d, 4), 4));
    CHECK(sane_debt(0) && sane_debt(12) && !sane_debt(-1) && !sane_debt(NAN) && !sane_debt(2e7f));
}

static void wire()
{
    // the verdict
    Verdict v;
    v.id = 7;
    v.result = R_EXPIRED;
    v.price = {kPriceDebt, 12};
    net::Writer w;
    write_verdict(w, v);
    net::Reader r(w.data.data(), w.data.size());
    Verdict x;
    CHECK(read_verdict(r, x) && x.id == 7 && x.result == R_EXPIRED && x.price.kind == kPriceDebt && near(x.price.amount, 12));
    net::Reader cut(w.data.data(), w.data.size() - 1);
    CHECK(!read_verdict(cut, x));
    net::Writer bad;
    bad.u32(7);
    bad.u8(9); // an unknown result
    bad.u8(0);
    bad.f32(0);
    net::Reader rb(bad.data.data(), bad.data.size());
    CHECK(!read_verdict(rb, x));
    // the lines
    std::vector<Line> ls = {{1, tenths_left(55.04), 30}, {0, tenths_left(0.0), 0}};
    CHECK(ls[0].tenths == 551 && tenths_left(1000) == kMaxTenths && tenths_left(-3) == 0);
    net::Writer wl;
    write_lines(wl, ls);
    net::Reader rl(wl.data.data(), wl.data.size());
    std::vector<Line> got;
    CHECK(read_lines(rl, got) && got == ls);
    net::Writer wm;
    wm.u8(1);
    wm.u8(9); // player 9: no such seat
    wm.u16(10);
    wm.u8(0);
    net::Reader rm(wm.data.data(), wm.data.size());
    CHECK(!read_lines(rm, got) && got.empty());
    net::Writer we;
    write_lines(we, {});
    net::Reader re(we.data.data(), we.data.size());
    CHECK(read_lines(re, got) && got.empty()); // the last window closed
}

static void old_peers()
{
    using net::FamilyRev;
    const uint8_t cr = (uint8_t)net::Family::creature;
    CHECK(peer_reads({{cr, 1, 3}}, true) && peer_reads({{cr, 1, 4}}, true));
    CHECK(!peer_reads({{cr, 1, 2}}, true)); // 0.7.16.1
    CHECK(!peer_reads({{cr, 1, 3}}, false) && !peer_reads({}, true)); // no families: before 0.7.15
    CHECK(!peer_reads({{cr, 2, 3}}, true));
    CHECK(kMinor == 3);
}

static void downed_departures()
{
    Watch live{1, true, 10, -1, false, {"s:guest", 7, true}};
    const Watch left = live;
    live = {}; // The same slot may already be empty when the leave event runs.
    CHECK(live.guest.key.empty() && left.guest.key == "s:guest");
    float purse = 120, debt = 5, pool = 500;
    auto wallet = [&](const std::string& key, uint32_t world) {
        CHECK(key == "s:guest" && world == 7);
        float fee = dna_cost(purse);
        purse -= fee;
        return fee;
    };
    auto progress = [&](const std::string& key, uint32_t world) {
        CHECK(key == "s:guest" && world == 7);
        debt += dna_cost(120);
        return dna_cost(120);
    };
    auto shared = [&] {
        pool -= 25;
        return Price{kPricePool, 25};
    };
    auto charge = [&](const GuestAccount& guest, int mode, uint32_t world = 7) {
        return departure_price(guest, world, mode, true, wallet, progress, shared);
    };
    CHECK(charge(left.guest, 0).kind == kPriceWallet && purse == 108 && pool == 500);
    CHECK(charge(left.guest, 2).kind == kPriceDebt && debt == 17 && pool == 500);
    CHECK(charge(left.guest, 1).kind == kPricePool && pool == 475);
    CHECK(charge(left.guest, 1, 9).kind == kPriceNone);
    CHECK(charge({"name:guest", 7, true}, 0).kind == kPriceNone);
    CHECK(charge({"id:1", 7, false}, 2).kind == kPriceNone);
    CHECK(purse == 108 && debt == 17 && pool == 475);
}

int main()
{
    downed_departures();
    interrupted_knockouts();
    interrupted_helpers();
    knockout_identity();
    catching();
    window_and_revive();
    wipe();
    helper_recovery();
    surrendered_helper_with_cached_hp();
    wipe_and_lethal_delivery();
    prices();
    debt();
    wire();
    old_peers();
    // BUG-1632: per-player revive cooldown blocks immediate chain-revives while still allowing pack rescue
    {
        HitIn in;
        in.lethal = in.revive = in.partner_here = in.host_reads = true;
        in.on_cooldown = true;
        CHECK(catch_hit(in) == Catch::Pass);
        in.pack = true;
        CHECK(catch_hit(in) == Catch::Pack);
        in.pack = false;
        in.on_cooldown = false;
        CHECK(catch_hit(in) == Catch::Down);
        CHECK(on_cooldown(100.0, 160.0, true));
        CHECK(!on_cooldown(160.0, 160.0, true));
        CHECK(!on_cooldown(100.0, 160.0, false));
        CHECK(std::abs(cooldown_left(125.0, 160.0, true) - 35.0) < 1e-6);
        CHECK(cooldown_left(170.0, 160.0, true) == 0.0);
    }
    // BUG-1685: War enemies and recent PvP/FF attackers cannot proximity-revive their victim
    {
        CHECK(!helper_allowed(1, 1, false, 100.0, -1.0)); // self cannot revive self
        CHECK(!helper_allowed(0, 1, true, 100.0, -1.0));  // War rival blocked
        CHECK(!helper_allowed(0, 1, false, 105.0, 100.0)); // recent FF attacker (< 15 s) blocked
        CHECK(!helper_allowed(0, 1, false, 114.9, 100.0)); // still inside 15 s block window
        CHECK(helper_allowed(0, 1, false, 115.0, 100.0));  // expired FF window allowed again
        CHECK(helper_allowed(2, 1, false, 105.0, -1.0));   // non-hostile bystander allowed
    }
    // BUG-1708 (CRE-01, CRE-12, CRE-13): Host-in-Editor peer matching, leave reset, and non-wipe during Editor/respawn
    {
        CHECK(peer_matches_revive_world(false, true, true, true, 0x1234u, 0x1234u));   // Host in Editor matches Creature Guest
        CHECK(!peer_matches_revive_world(false, true, true, true, 0x1234u, 0x9999u));  // different world rejected
        CHECK(!peer_matches_revive_world(false, true, true, true, 0u, 0u));            // world 0 rejected
        CHECK(!peer_matches_revive_world(false, false, true, true, 0x1234u, 0x1234u)); // Guest in Editor does not match
        CHECK(peer_matches_revive_world(true, false, false, true, 0x1234u, 0x1234u));  // same_place always matches

        // CRE-12: resetting inactive Watch on player leave allows newcomer starting at serial 1
        Watch w{5, false, 10.0, -1.0, false};
        CHECK(!begin_ok(w, 1)); // before leave reset, serial 1 was rejected
        w = {};                 // unconditional reset on leave
        CHECK(begin_ok(w, 1));  // newcomer's first knockout succeeds

        // CRE-13: Host alive in Editor or brief nest-respawn grace prevents false 2 s wipe of downed Guest
        CHECK(host_counts_standing(false, true, false));
        CHECK(host_counts_standing(false, false, true));
        CHECK(!host_counts_standing(false, false, false));
        double since = -1.0;
        CHECK(!wipe_due(since, true, host_counts_standing(false, true, false), 10.0));
        CHECK(!wipe_due(since, true, host_counts_standing(false, true, false), 15.0));
        CHECK(since < 0.0);
    }
    // GD-07 / GD-25 / GD-26 (BUG-1808): cooldown > window, down-time pause, pack_rescue bump, rescue range cap, OOC heal
    {
        CHECK(kCooldownS > kWindowS);
        double cd = 200.0;
        pause_cooldown_while_down(cd, 0.5, 150.0);
        CHECK(std::abs(cd - 200.5) < 1e-6);
        pause_cooldown_while_down(cd, 0.5, 250.0); // expired CD not extended
        CHECK(std::abs(cd - 200.5) < 1e-6);

        double last_rescue = 100.0;
        pause_last_time_while_down(last_rescue, 60.0, 58.0, 105.0); // 58 s down pauses pack_rescue cooldown
        CHECK(std::abs(last_rescue - 158.0) < 1e-6);
        double ready_rescue = -1000.0;
        pause_last_time_while_down(ready_rescue, 60.0, 58.0, 105.0); // already ready: untouched
        CHECK(std::abs(ready_rescue - (-1000.0)) < 1e-6);

        double fresh_cd = 0.0;
        bump_survival_cd_on_pack_rescue(fresh_cd, 100.0, true); // fresh player: first pack_rescue does not block down
        CHECK(fresh_cd == 0.0);
        double active_cd = 120.0;
        bump_survival_cd_on_pack_rescue(active_cd, 100.0, true); // active survival CD refreshed to full kCooldownS
        CHECK(std::abs(active_cd - (100.0 + kCooldownS)) < 1e-6);

        CHECK(partner_in_rescue_range(0.f));
        CHECK(partner_in_rescue_range(40.f));
        CHECK(partner_in_rescue_range(60.f));
        CHECK(!partner_in_rescue_range(60.1f));
        CHECK(!partner_in_rescue_range(-1.f));
        CHECK(!partner_in_rescue_range(NAN));

        CHECK(regen_allowed_out_of_combat(10.0, -1000.0, 5.0));
        CHECK(!regen_allowed_out_of_combat(104.9, 100.0, 5.0));
        CHECK(regen_allowed_out_of_combat(105.0, 100.0, 5.0));
    }
    // BUG-2026 / BUG-2258: revived survival buffer (4.5 s / 55% HP), F9 rescue readiness (NoPartner, range),
    // KO down-pose state machine (no 2.5 s collapse replay loop), and Guest/Host revive counting.
    {
        CHECK(std::abs(kUpHealth - 0.55f) < 1e-5f);
        CHECK(std::abs(kProtectS - 4.5) < 1e-6);
        CHECK(rescue_readiness(false, 0, true, 10.f, false) == RescueReadiness::Off);
        CHECK(rescue_readiness(true, 12, true, 10.f, false) == RescueReadiness::Cooldown);
        CHECK(rescue_readiness(true, 0, true, 25.f, false) == RescueReadiness::Ready);
        CHECK(rescue_readiness(true, 0, true, 60.f, false) == RescueReadiness::Ready);
        CHECK(rescue_readiness(true, 0, true, 65.f, false) == RescueReadiness::PartnerTooFar);
        // W2-43: 0 partners present (!has_partner && !partner_in_editor) reports NoPartner, not PartnerTooFar.
        CHECK(rescue_readiness(true, 0, false, 1e9f, false) == RescueReadiness::NoPartner);
        CHECK(rescue_readiness(true, 0, false, 1e9f, true) == RescueReadiness::PartnerInEditor);
        CHECK(rescue_readiness(true, 0, true, 120.f, true) == RescueReadiness::PartnerInEditor);
        CHECK(rescue_readiness(true, 0, true, 20.f, true) == RescueReadiness::Ready); // nearby non-editor partner wins

        // W2-08: Pack Rescue passes its actual 15 m range (kRescueDist) so 16..60 m is PartnerTooFar.
        CHECK(rescue_readiness(true, 0, true, 15.f, false, 15.f) == RescueReadiness::Ready);
        CHECK(rescue_readiness(true, 0, true, 15.1f, false, 15.f) == RescueReadiness::PartnerTooFar);
        CHECK(rescue_readiness(true, 0, false, 1e9f, false, 15.f) == RescueReadiness::NoPartner);
        CHECK(rescue_readiness(true, 0, true, 30.f, true, 15.f) == RescueReadiness::PartnerInEditor);
        CHECK(rescue_readiness(true, 0, true, 10.f, true, 15.f) == RescueReadiness::Ready);

        CHECK(std::string(rescue_readiness_label(RescueReadiness::Off)) == "off");
        CHECK(std::string(rescue_readiness_label(RescueReadiness::Ready)) == "ready");
        CHECK(std::string(rescue_readiness_label(RescueReadiness::PartnerInEditor)) == "partner in editor");
        CHECK(std::string(rescue_readiness_label(RescueReadiness::PartnerTooFar)) == "partner too far");
        CHECK(std::string(rescue_readiness_label(RescueReadiness::NoPartner)) == "no partner");
        CHECK(std::string(rescue_readiness_label(RescueReadiness::Cooldown)) == "");

        // W2-06: down pose plays 0xF14FAA46 once with (-1, true), never loops every 2.5 s, and only re-asserts
        // native lying-corpse pose 0x05807346 (-1, true) with cooldown if knocked into a non-down animation.
        double pose_at = -1.0;
        DownPoseAction a0 = next_down_pose(true, pose_at, 10.0, false, 0u);
        CHECK(a0.start_hold && a0.anim == kDownPoseAnim && a0.block == -1 && a0.disable_blend);
        CHECK(std::abs(pose_at - 10.0) < 1e-6);
        // 3 s later while still playing 0xF14FAA46, 0x05807346, or finished (0): never replays!
        CHECK(next_down_pose(true, pose_at, 13.0, true, kDownPoseAnim).anim == 0u);
        CHECK(next_down_pose(true, pose_at, 16.0, true, kDownLyingAnim).anim == 0u);
        CHECK(next_down_pose(true, pose_at, 19.0, true, 0u).anim == 0u);
        CHECK(next_down_pose(true, pose_at, 22.0, false, 0x02481DE5u).anim == 0u);
        // Knocked into standing idle right after KO (< 0.5 s cooldown): waits until cooldown elapses.
        pose_at = 10.0;
        CHECK(next_down_pose(true, pose_at, 10.2, true, 0x02481DE5u).anim == 0u);
        // After cooldown (>= 0.5 s): re-asserts silent lying-corpse pose 0x05807346 (-1, true).
        DownPoseAction a1 = next_down_pose(true, pose_at, 10.6, true, 0x02481DE5u);
        CHECK(!a1.start_hold && a1.anim == kDownLyingAnim && a1.block == -1 && a1.disable_blend);
        CHECK(std::abs(pose_at - 10.6) < 1e-6);
        // Cooldown prevents spamming on consecutive frames.
        CHECK(next_down_pose(true, pose_at, 10.8, true, 0x02481DE5u).anim == 0u);
        // Twin off-mode reproduces the legacy 2.5 s unconditional replay of 0xF14FAA46 (0, false).
        double old_at = -1.0;
        DownPoseAction o0 = next_down_pose(false, old_at, 5.0, false, 0u);
        CHECK(o0.start_hold && o0.anim == kDownPoseAnim && o0.block == 0 && !o0.disable_blend);
        CHECK(next_down_pose(false, old_at, 7.0, true, kDownPoseAnim).anim == 0u);
        DownPoseAction o1 = next_down_pose(false, old_at, 7.6, true, kDownPoseAnim);
        CHECK(!o1.start_hold && o1.anim == kDownPoseAnim && o1.block == 0 && !o1.disable_blend);

        // W2-09: Guest increments g_revives in resolve(); Host counts in host_tick() without double-counting.
        CHECK(should_count_resolve_revive(false));
        CHECK(!should_count_resolve_revive(true));
    }
    // pass2 #15, #16, P2 #5 + Pass 3 (CC-03, CC-35): sea monster hatchling respawn (no bare 0x800 camera-fade false positive!),
    // interrupted watch expiry/resume peer check, HP damage types, and non-downed cooldown clear
    {
        // CC-03: bare +0xB58 & 0x800 (camera proximity fade at EP1 0x00D2600D) must NOT trigger respawn on adult OR baby
        CHECK(!sea_monster_respawned(0x800u, false, 1));
        CHECK(!sea_monster_respawned(0x800u, true, 0));
        CHECK(!sea_monster_respawned(0x800u, true, 0, false, 0.8f));
        CHECK(sea_monster_respawned(0x800u, true, 0, true, 0.8f));   // baby + 0x800 + genuine hatching egg
        CHECK(sea_monster_respawned(0x800u, true, 0, false, 0.15f)); // baby + 0x800 + hatchling scale < 0.25
        CHECK(sea_monster_respawned(0u, false, 0));                  // adult became hatchling (age_b34 == 0)
        CHECK(!sea_monster_respawned(0u, true, 0));                  // was already baby
        CHECK(!sea_monster_respawned(0u, false, 1));

        // CC-35: non-downed Sea Monster hatchling respawn clears cooldown only in the same world
        CHECK(non_downed_sea_monster_respawn(true, false, 0));
        CHECK(!non_downed_sea_monster_respawn(false, false, 0)); // new world load at age 0 must NOT clear CD
        CHECK(!non_downed_sea_monster_respawn(true, true, 0));   // was already baby
        CHECK(!non_downed_sea_monster_respawn(true, false, 1));  // still adult

        Watch w{7, true, 100.0, -1.0, false, {"s:guest", 9, true}};
        w.lose_state();
        CHECK(!w.resume(7, "s:guest", 9, 105.0, false)); // absent peer must NOT reactivate
        CHECK(w.interrupted && !w.active);
        CHECK(!interrupted_expired(w, 159.0, kWindowS));
        CHECK(interrupted_expired(w, 160.0, kWindowS));
        w.gave_up = true;
        CHECK(interrupted_expired(w, 105.0, kWindowS));
        w.gave_up = false;
        CHECK(w.resume(7, "s:guest", 9, 105.0, true)); // present peer resumes cleanly
        CHECK(w.active && !w.interrupted);

        for (int t : {3, 4, 10, 11, 12, 14, 15, 16})
            CHECK(!is_hp_damage_type(t));
        for (int t : {-1, 0, 1, 2, 5, 6, 7, 8, 9, 13})
            CHECK(is_hp_damage_type(t));
    }
    // BUG-2171: expired host revive cooldowns must be pruned on bounded host operations without shortening
    // active return penalties or leaking cooldowns across distinct identities in a reused slot.
    {
        auto run_churn = [](int count, bool distinct, bool down) {
            HostCooldowns cd;
            double now = 10.0;
            size_t peak = 0;
            for (int i = 0; i < count; ++i) {
                now += kCooldownS + 1.0;
                char who[32];
                snprintf(who, sizeof who, "s:%016x", distinct ? i : 1);
                Watch w{1, down, now, -1.0, false, {who, 12, true}};
                if (w.active || w.awaiting_retry(now))
                    cd.extend(w.guest.key, now + kCooldownS, now);
                else
                    cd.prune(now);
                if (cd.size() > peak)
                    peak = cd.size();
                if (down)
                    CHECK(cd.active(who, now, true));
            }
            now += kCooldownS + 1.0;
            cd.maybe_prune(now);
            return std::pair<size_t, size_t>{cd.size(), peak};
        };

        // 1) Regression: 8 and 32 distinct downed departures spaced 91 s apart must not accumulate expired keys.
        const auto [rem8, peak8] = run_churn(8, true, true);
        const auto [rem32, peak32] = run_churn(32, true, true);
        CHECK(peak8 <= 1 && rem8 == 0);
        CHECK(peak32 <= 1 && rem32 == 0);

        // 2) Adjacent controls: same identity retains <= 1 key; ordinary (non-downed) departures retain 0.
        const auto [rem_same, peak_same] = run_churn(32, false, true);
        const auto [rem_norm, peak_norm] = run_churn(32, true, false);
        CHECK(peak_same == 1 && rem_same == 0);
        CHECK(peak_norm == 0 && rem_norm == 0);

        // 3) Active return penalties are never shortened by concurrent churn; exact deadline boundary check.
        HostCooldowns cd;
        cd.extend("s:guestA", 100.0 + kCooldownS, 100.0); // deadline = 190.0
        cd.extend("s:guestB", 130.0 + kCooldownS, 130.0); // deadline = 220.0
        CHECK(cd.size() == 2);
        // Extending with an earlier deadline must never shorten an active penalty.
        cd.extend("s:guestA", 150.0, 140.0);
        CHECK(std::abs(cd.deadline_of("s:guestA") - 190.0) < 1e-6);

        // Different key in the same slot inherits nothing while guestA's penalty remains live.
        CHECK(!cd.consume_if_active("s:newcomer", 189.999, true));
        CHECK(cd.active("s:guestA", 189.999, true));
        CHECK(cd.active("s:guestB", 189.999, true));
        CHECK(cd.size() == 2);

        // Rejoin JUST BEFORE deadline (189.999 < 190.0): penalty still applies and consumes only guestA.
        CHECK(cd.consume_if_active("s:guestA", 189.999, true));
        CHECK(!cd.active("s:guestA", 189.999, true));
        CHECK(cd.active("s:guestB", 189.999, true));
        CHECK(cd.size() == 1);

        // Re-record guestA at t=190 (deadline 280), then let guestB expire at t=220 while guestA stays live.
        cd.extend("s:guestA", 190.0 + kCooldownS, 190.0); // deadline = 280.0
        CHECK(cd.size() == 2);
        // Rejoin at exact deadline (220.0 == 220.0) for guestB: no penalty, and guestB is pruned while guestA stays.
        CHECK(!cd.consume_if_active("s:guestB", 220.0, true));
        CHECK(cd.size() == 1);
        CHECK(cd.active("s:guestA", 220.0, true));
        CHECK(std::abs(cd.deadline_of("s:guestA") - 280.0) < 1e-6);

        // World reset / host session end clears all active and expired entries.
        cd.clear();
        CHECK(cd.empty() && cd.size() == 0);
    }
    // P1-10: Extended revive windows (120 s and 300 s) must expire immediately on party_wipe()
    // without leaving active watches pending or repeating party-wipe announcements.
    {
        for (double ext_win : {120.0, 300.0}) {
            Watch w_active{11, true, 100.0, -1.0, false, {"s:host", 1, false}};
            Watch w_default_arg{12, true, 100.0, -1.0, false, {"s:guest1", 1, false}};
            Watch w_interrupted{13, true, 100.0, -1.0, false, {"s:guest2", 1, false}};
            w_interrupted.lose_state();

            // Non-wiped extended watch stays alive past the default 60 s window and can still resume.
            CHECK(step(w_active, false, 180.0, ext_win) == Step::Waiting);
            CHECK(near((float)seconds_left(w_active, 180.0, ext_win), (float)(ext_win - 80.0)));
            CHECK(w_interrupted.awaiting_retry(180.0, ext_win));
            CHECK(!interrupted_expired(w_interrupted, 180.0, ext_win));

            // Party wipe triggers strictly after kWipeAfterS (2 s) when nobody stands.
            double wipe_since = -1.0;
            CHECK(!wipe_due(wipe_since, true, false, 100.0));
            CHECK(!wipe_due(wipe_since, true, false, 102.0));
            CHECK(wipe_due(wipe_since, true, false, 102.1));

            w_active.party_wipe(102.1, ext_win);
            w_default_arg.party_wipe(102.1); // explicit wiped flag still forces expiry even with 1-arg call
            w_interrupted.party_wipe(102.1, ext_win);

            // Immediate expiration on the same tick (even if a helper becomes nearby on that tick).
            CHECK(near((float)seconds_left(w_active, 102.1, ext_win), 0.f));
            CHECK(near((float)seconds_left(w_default_arg, 102.1, ext_win), 0.f));
            CHECK(step(w_active, false, 102.1, ext_win) == Step::Expired);
            CHECK(step(w_active, true, 102.1, ext_win) == Step::Expired);
            CHECK(step(w_default_arg, false, 102.1, ext_win) == Step::Expired);
            CHECK(interrupted_expired(w_interrupted, 102.1, ext_win));
            CHECK(!w_interrupted.awaiting_retry(102.1, ext_win));
            CHECK(!w_interrupted.resume(13, "s:guest2", 1, 102.1, true, ext_win));

            // Finishing expired watches clears active/wiped so wipe_due never repeats on the next tick.
            w_active.finish(true, 102.1);
            w_default_arg.finish(true, 102.1);
            w_interrupted.finish(true, 102.1);
            CHECK(!w_active.active && !w_active.wiped);
            CHECK(!w_default_arg.active && !w_default_arg.wiped);
            CHECK(!w_interrupted.interrupted && !w_interrupted.wiped);
            CHECK(!wipe_due(wipe_since, false, false, 102.2));
            CHECK(wipe_since < 0.0);
        }
    }
    printf("revive_tests: %s\n", g_fail ? "FAIL" : "ok");
    return g_fail ? 1 : 0;
}
