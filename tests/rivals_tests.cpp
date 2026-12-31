// Portable unit tests for shared Rivals mode logic and wire codec (WP-R1 of 0.8.0, BUG-0794).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "creature_rivals_logic.h"
#include "i18n.h"
#include "player_store.h"
#include "rivals_logic.h"
#include "space_rivals_logic.h"
#include "wire/rivals.h"

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (cond) {                                                           \
            g_pass++;                                                         \
        } else {                                                              \
            g_fail++;                                                         \
            printf("FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg);            \
        }                                                                     \
    } while (0)

static void test_stage_modes_and_config()
{
    printf("rivals: stage modes, presets, config clamping\n");
    rivals::Config c;
    CHECK(c.preset() == rivals::Preset::AllTogether, "default preset is AllTogether");
    CHECK(!c.any_rivals(), "default has no rivals stages");
    CHECK(c.catchup_secs == 300, "default catch-up timer is 300 s");
    CHECK(c.draft_picks == 3, "default draft picks is 3");
    CHECK(c.base_distance == rivals::BaseDistance::Middle, "default base distance is Middle");

    c.apply_preset(rivals::Preset::AllRivals);
    CHECK(c.preset() == rivals::Preset::AllRivals, "AllRivals preset sets all 5 stages");
    for (int i = 0; i < rivals::kStages; i++)
        CHECK(c.stage_is_rivals((rivals::Stage)i), "every stage is Rivals");

    c.set_stage_mode(rivals::Stage::Tribe, rivals::StageMode::Together);
    CHECK(c.preset() == rivals::Preset::Custom, "mixed stages report Custom preset");
    CHECK(!c.stage_is_rivals(rivals::Stage::Tribe), "Tribe toggled back to Together");
    CHECK(c.stage_is_rivals(rivals::Stage::Civ), "Civ remains Rivals");

    c.apply_preset(rivals::Preset::AllTogether);
    CHECK(c.preset() == rivals::Preset::AllTogether, "AllTogether resets all stages");

    c.catchup_secs = 10;
    c.draft_picks = 99;
    c.base_distance = (rivals::BaseDistance)9;
    c.clamp();
    CHECK(c.catchup_secs == 60, "catchup_secs clamps to min 60");
    CHECK(c.draft_picks == 5, "draft_picks clamps to max 5");
    CHECK(c.base_distance == rivals::BaseDistance::Middle, "invalid base_distance resets to Middle");

    c.catchup_secs = 9999;
    c.clamp();
    CHECK(c.catchup_secs == 600, "catchup_secs clamps to max 600");

    CHECK(rivals::stage_from_mode(rivals::kModeCell) == rivals::Stage::Cell, "Cell mode mapping");
    CHECK(rivals::stage_from_mode(rivals::kModeCreature) == rivals::Stage::Creature, "Creature mode mapping");
    CHECK(rivals::stage_from_mode(rivals::kModeTribe) == rivals::Stage::Tribe, "Tribe mode mapping");
    CHECK(rivals::stage_from_mode(rivals::kModeCiv) == rivals::Stage::Civ, "Civ mode mapping");
    CHECK(rivals::stage_from_mode(rivals::kModeSpace) == rivals::Stage::Space, "Space mode mapping");
    CHECK(rivals::stage_from_mode(0) == rivals::Stage::None, "unknown mode maps to None");
    CHECK(rivals::parse_stage("civ") == rivals::Stage::Civ, "parse_stage civ");
    CHECK(rivals::parse_stage("Civilization") == rivals::Stage::Civ, "parse_stage Civilization");
}

static void test_symmetric_relations_and_break_countdown()
{
    printf("rivals: symmetric 4x4 relations, proposals, 60 s alliance break countdown\n");
    rivals::Relations rel;
    CHECK(rel.get(0, 1) == rivals::Relation::Neutral && rel.get(1, 0) == rivals::Relation::Neutral,
          "initial relation is Neutral");

    std::string ev;
    // Propose alliance 0 -> 1, then 1 declines
    CHECK(rel.apply_action(0, 1, rivals::RelAction::ProposeAlly, 10.0, &ev).empty() && ev == "proposed_ally",
          "0 proposes ally to 1");
    CHECK(rel.has_proposal(0, 1, rivals::ProposalKind::Ally), "proposal stored");
    CHECK(rel.apply_action(1, 0, rivals::RelAction::DeclineAlly, 11.0, &ev).empty() && ev == "declined_ally",
          "1 declines ally");
    CHECK(!rel.has_proposal(0, 1, rivals::ProposalKind::Ally), "declined proposal cleared");
    CHECK(rel.get(0, 1) == rivals::Relation::Neutral, "still neutral after decline");

    // GD-35: 30 s per-target cooldown blocks immediate re-propose after decline; allowed at t=41+
    CHECK(!rel.apply_action(0, 1, rivals::RelAction::ProposeAlly, 12.0, &ev).empty(),
          "re-propose blocked during 30 s decline cooldown");
    CHECK(rel.apply_action(0, 1, rivals::RelAction::ProposeAlly, 42.0, &ev).empty(), "re-propose ally after cooldown");
    CHECK(rel.apply_action(1, 0, rivals::RelAction::AcceptAlly, 43.0, &ev).empty() && ev == "allied",
          "1 accepts ally");
    CHECK(rel.get(0, 1) == rivals::Relation::Ally && rel.get(1, 0) == rivals::Relation::Ally,
          "symmetric Ally");

    // Direct DeclareWar while allied is rejected (must break alliance with 60 s notice)
    CHECK(!rel.apply_action(0, 1, rivals::RelAction::DeclareWar, 44.0).empty(),
          "cannot skip break notice when allied");
    CHECK(rel.get(0, 1) == rivals::Relation::Ally, "still allied");

    // BreakAlly starts 60 s countdown
    CHECK(rel.apply_action(0, 1, rivals::RelAction::BreakAlly, 100.0, &ev).empty() && ev == "break_pending",
          "BreakAlly starts 60 s notice");
    CHECK(!rel.apply_action(1, 0, rivals::RelAction::BreakAlly, 105.0).empty(),
          "duplicate BreakAlly rejected while pending");
    const auto* bn = rel.find_break_notice(1, 0);
    CHECK(bn != nullptr && bn->a == 0 && bn->b == 1 && bn->initiator == 0, "break notice found symmetrically");

    // At t = 159.0 (59 s elapsed): still Ally
    auto exp1 = rel.tick(159.0);
    CHECK(exp1.empty(), "not expired at 59 s");
    CHECK(rel.get(0, 1) == rivals::Relation::Ally && rel.get(1, 0) == rivals::Relation::Ally,
          "still Ally during countdown");
    CHECK(std::fabs(rel.find_break_notice(0, 1)->remaining_secs - 1.0) < 1e-6, "remaining_secs updated to 1 s");

    // At t = 160.0 (60 s elapsed): auto-transitions to War!
    auto exp2 = rel.tick(160.0);
    CHECK(exp2.size() == 1 && exp2[0].a == 0 && exp2[0].b == 1, "expired at 60 s");
    CHECK(rel.get(0, 1) == rivals::Relation::War && rel.get(1, 0) == rivals::Relation::War,
          "auto-transitioned to symmetric War");
    CHECK(rel.find_break_notice(0, 1) == nullptr, "break notice removed after transition");

    // Peace proposal + accept -> back to Neutral
    CHECK(rel.apply_action(0, 1, rivals::RelAction::ProposePeace, 170.0, &ev).empty() && ev == "proposed_peace",
          "0 proposes peace");
    CHECK(rel.apply_action(1, 0, rivals::RelAction::AcceptPeace, 171.0, &ev).empty() && ev == "peace",
          "1 accepts peace");
    CHECK(rel.get(0, 1) == rivals::Relation::Neutral && rel.get(1, 0) == rivals::Relation::Neutral,
          "back to Neutral after peace");

    // Unilateral DeclareWar on Neutral pair (2, 3) works immediately
    CHECK(rel.apply_action(2, 3, rivals::RelAction::DeclareWar, 180.0, &ev).empty() && ev == "war",
          "unilateral DeclareWar works on Neutral");
    CHECK(rel.get(2, 3) == rivals::Relation::War && rel.get(3, 2) == rivals::Relation::War,
          "pair (2,3) symmetrically at War");
    CHECK(rel.get(0, 2) == rivals::Relation::Neutral, "unrelated pair (0,2) stays Neutral");

    // Configurable delay seam (with fast-timer grace = 0.0, matching coop.rivals fasttimers 1)
    rel.break_delay_secs = 2.0;
    rel.ally_break_grace_secs = 0.0;
    CHECK(rel.apply_action(0, 2, rivals::RelAction::ProposeAlly, 200.0).empty(), "0 proposes ally to 2");
    CHECK(rel.apply_action(2, 0, rivals::RelAction::ProposeAlly, 200.5, &ev).empty() && ev == "allied",
          "mutual ProposeAlly completes alliance");
    CHECK(rel.apply_action(2, 0, rivals::RelAction::BreakAlly, 201.0).empty(), "fast break starts");
    CHECK(rel.tick(202.5).empty() && rel.get(0, 2) == rivals::Relation::Ally, "still Ally at 1.5 s");
    CHECK(rel.tick(203.1).size() == 1 && rel.get(0, 2) == rivals::Relation::War, "War at 2.1 s");
}

static void test_influence_ledger()
{
    printf("rivals: influence earn, rising buy cost, protect/turn/smooth\n");
    rivals::Influence inf;
    CHECK(inf.balance[0] == 0 && inf.buy_cost(0) == 50, "initial balance 0 and buy cost 50");

    // Rising cost: base * (1 + buys) => 50, 100, 150
    int32_t cost = 0;
    CHECK(inf.buy(0, cost) && cost == 50 && inf.balance[0] == 25 && inf.buys[0] == 1, "1st buy cost 50");
    CHECK(inf.buy(0, cost) && cost == 100 && inf.balance[0] == 50 && inf.buys[0] == 2, "2nd buy cost 100");
    CHECK(inf.buy(0, cost) && cost == 150 && inf.balance[0] == 75 && inf.buys[0] == 3, "3rd buy cost 150");

    // Earn influence for player 1
    CHECK(inf.earn(1, 40) && inf.balance[1] == 40, "player 1 earns 40 influence");

    // Player 1 protects NPC 0x100 for 600 s
    CHECK(inf.spend_protect(1, 0x100u, 1000.0).empty() && inf.balance[1] == 20, "player 1 spends 20 to protect");
    CHECK(inf.is_protected(1, 0x100u, 1000.0), "NPC 0x100 protected for player 1");
    CHECK(inf.is_protected(1, 0x100u, 1599.0), "still protected at 599 s");

    // Player 0 tries TurnAgainst on protected NPC -> blocked, no influence deducted
    CHECK(!inf.spend_turn_against(0, 0x100u, 1, 1100.0).empty(), "TurnAgainst blocked by active Protect");
    CHECK(inf.balance[0] == 75, "blocked TurnAgainst deducts no influence");

    // After 600 s protection expires -> TurnAgainst succeeds
    CHECK(inf.tick(1600.0), "protection pruned at 600 s");
    CHECK(!inf.is_protected(1, 0x100u, 1600.0), "protection expired");
    CHECK(inf.spend_turn_against(0, 0x100u, 1, 1600.0).empty() && inf.balance[0] == 45,
          "TurnAgainst succeeds after protection expiry");

    // SmoothOver spends 25
    CHECK(inf.spend_smooth_over(0, 0x200u, 1601.0).empty() && inf.balance[0] == 20, "SmoothOver deducts 25");
    CHECK(!inf.spend_smooth_over(0, 0x200u, 1602.0).empty() && inf.balance[0] == 20,
          "SmoothOver rejected when insufficient balance");
}

static void test_race_and_catchup_timer()
{
    printf("rivals: stage race progress, finish order, catch-up timer\n");
    rivals::Race race;
    race.reset(rivals::Stage::Creature);

    rivals::PlayerProgress p0;
    p0.player_id = 0;
    p0.primary = 4.0f;
    p0.secondary = 250.0f;
    p0.stat_a = 3;
    p0.stat_b = 1;
    race.set_progress(0, p0);
    CHECK(race.players[0].present && race.players[0].primary == 4.0f && race.players[0].stat_a == 3,
          "progress stored");

    // 3 active players; player 1 wins first -> starts 300 s catch-up timer
    CHECK(race.report_complete(1, 3, 300.0, 50.0) == 1, "player 1 finishes 1st");
    CHECK(race.winner == 1 && race.catchup_active && !race.stage_finished, "catch-up started");
    CHECK(race.report_complete(1, 3, 300.0, 55.0) == 1, "duplicate complete returns existing rank");

    // Player 0 finishes 2nd during timer -> timer still running for player 2
    CHECK(race.report_complete(0, 3, 300.0, 100.0) == 2, "player 0 finishes 2nd");
    CHECK(race.catchup_active && !race.stage_finished, "catch-up still running with 1 player left");

    // Tick before expiry
    CHECK(!race.tick(349.0) && std::fabs(race.catchup_remaining_secs - 1.0) < 1e-6, "1 s left");
    // Tick at expiry -> stage finished
    CHECK(race.tick(350.0) && !race.catchup_active && race.stage_finished, "catch-up expired at 300 s");
    CHECK(race.players[2].finish_rank == 0, "player 2 did not finish in time");

    // All players finish early -> catch-up stops immediately
    rivals::Race r2;
    r2.reset(rivals::Stage::Cell);
    CHECK(r2.report_complete(0, 2, 300.0, 10.0) == 1 && r2.catchup_active, "2-player race catch-up active");
    CHECK(r2.report_complete(1, 2, 300.0, 20.0) == 2 && !r2.catchup_active && r2.stage_finished,
          "all players finished ends catch-up immediately");
}

static void test_draft_and_escalating_payouts()
{
    printf("rivals: draft picks, rank penalty, escalating payouts, timeout\n");
    rivals::Draft d;
    std::vector<rivals::Draft::Item> items = {
        {101, 1, "Spit"},
        {102, 1, "Wings"},
        {103, 2, "Horns"},
        {104, 2, "Feathers"},
    };
    uint8_t ranks[4] = {1, 2, 0, 0}; // P0 winner, P1 2nd (in time), P2 unfinished, P3 absent
    bool present[4] = {true, true, true, false};

    CHECK(d.start(rivals::Stage::Tribe, 0, items, 3, ranks, present, 500.0), "draft started");
    CHECK(d.active && d.winner == 0, "draft active with winner 0");
    CHECK(d.players[0].picks_left == 0 && d.players[0].done, "winner has 0 picks");
    // GD-42 (BUG-1817): finishers (2nd/3rd/4th) receive >= picks vs non-finishers (no AFK catch-up incentive).
    CHECK(d.players[1].picks_left == 3 && !d.players[1].done, "2nd place gets full base_picks = 3");
    CHECK(d.players[2].picks_left == 2 && !d.players[2].done, "unfinished player gets picks-1 = 2");
    CHECK(d.players[3].done, "absent player marked done");

    // Edge case: base_picks = 1 -> both finisher and non-finisher get min 1; base_picks = 0 -> 0
    CHECK(rivals::Draft::compute_picks(1, 2) == 1 && rivals::Draft::compute_picks(1, 0) == 1,
          "min 1 pick when base_picks=1");
    CHECK(rivals::Draft::compute_picks(0, 2) == 0, "0 picks when base_picks=0");

    // Tribe draft cap is 400 raw ($4,000 in Civ): picks pay 100, 150, 150 (capped at 400!), then 0
    int32_t pay = 0;
    CHECK(d.pick(1, 101, &pay).empty() && pay == 100, "1st pick pays 100");
    CHECK(!d.pick(1, 101, &pay).empty(), "duplicate pick by same player rejected");
    CHECK(d.pick(2, 101, &pay).empty() && pay == 150, "2nd pick (by P2) pays 150");
    CHECK(d.pick(1, 102, &pay).empty() && pay == 150, "3rd pick capped at remaining 150 (total 400 = $4,000)");
    CHECK(d.pick(1, 103, &pay).empty() && pay == 0, "4th pick pays 0 after stage cap reached");
    CHECK(d.players[1].done && d.players[1].picks_left == 0, "P1 done after 3 picks");
    CHECK(!d.pick(1, 104, &pay).empty(), "P1 cannot pick more");
    CHECK(d.winner_payout == 400 && d.pending_payout[0] == 400, "total Tribe winner payout capped at 400 ($4,000)");

    // P2 skips remaining picks -> draft completes immediately
    CHECK(d.skip(2).empty() && !d.active, "skip ends draft when all done");
    CHECK(d.take_pending_payout(0) == 400 && d.take_pending_payout(0) == 0,
          "take_pending_payout returns 400 once then 0");

    // Timeout test (60 s)
    rivals::Draft d2;
    CHECK(d2.start(rivals::Stage::Cell, 0, items, 2, ranks, present, 1000.0), "second draft started");
    CHECK(!d2.tick(1059.0) && d2.active, "still active at 59 s");
    CHECK(d2.tick(1060.0) && !d2.active, "expired at 60 s");
}

static void test_chronicle_and_store_roundtrip()
{
    printf("rivals: Chronicle scoring and PersistedWorld store round-trip\n");
    rivals::Chronicle ch;
    uint8_t ranks[4] = {2, 1, 3, 0};
    ch.award_stage_placements(rivals::Stage::Creature, ranks);
    CHECK(ch.totals[1] == 100 && ch.totals[0] == 60 && ch.totals[2] == 35 && ch.totals[3] == 0,
          "stage placements awarded 100/60/35");
    CHECK(ch.leader() == 1, "P1 leads");

    ch.add_points(0, rivals::Stage::Space, rivals::kPtsGalaxyCore, "galaxy core finale");
    CHECK(rivals::kPtsGalaxyCore == 150 && ch.totals[0] == 210 && ch.leader() == 0,
          "galaxy core finale (150 pts) flips leader to P0");

    // History cap (32)
    for (int i = 0; i < 40; i++)
        ch.add_points(2, rivals::Stage::Tribe, 5, "ally tribe");
    CHECK((int)ch.history.size() == rivals::kMaxChronicleHistory, "Chronicle history capped at 32");

    // Store persistence round-trip
    rivals::PersistedWorld pw;
    pw.config.set_stage_mode(rivals::Stage::Cell, rivals::StageMode::Rivals);
    pw.config.set_stage_mode(rivals::Stage::Space, rivals::StageMode::Rivals);
    pw.config.catchup_secs = 240;
    pw.config.draft_picks = 4;
    pw.config.base_distance = rivals::BaseDistance::Far;
    pw.rel_by_key[rivals::PersistedWorld::norm_pair("host", "s:1234")] = rivals::Relation::War;
    pw.chronicle_by_key["host"] = 310;
    pw.chronicle_by_key["s:1234"] = 100;
    pw.history.push_back({rivals::Stage::Space, 0, 250, "galaxy core finale"});

    auto blob = pw.encode();
    rivals::PersistedWorld pw2;
    CHECK(pw2.decode(blob), "PersistedWorld decodes cleanly");
    CHECK(pw2.config == pw.config, "config matches after store round-trip");
    CHECK(pw2.rel_by_key[rivals::PersistedWorld::norm_pair("host", "s:1234")] == rivals::Relation::War,
          "relation matches after store round-trip");
    CHECK(pw2.chronicle_by_key["host"] == 310 && pw2.chronicle_by_key["s:1234"] == 100,
          "chronicle totals match after store round-trip");
    CHECK(pw2.history.size() == 1 && pw2.history[0].reason == "galaxy core finale",
          "history matches after store round-trip");

    pw2.adopt_key("s:1234", "s:9999");
    CHECK(pw2.chronicle_by_key["s:9999"] == 100 && !pw2.chronicle_by_key.count("s:1234"), "adopt moves chronicle");
    CHECK(pw2.rel_by_key[rivals::PersistedWorld::norm_pair("host", "s:9999")] == rivals::Relation::War,
          "adopt moves relation");
}

static void test_chronicle_reloaded_without_previous_owner()
{
    using namespace rivals;
    PersistedWorld saved;
    saved.history.push_back({Stage::Space, 1, 150, "Galaxy Core", "s:absent"});
    saved.history.push_back({Stage::Cell, 255, 100, "stage win", ""});
    saved.history.push_back({Stage::Cell, 0, 35, "3rd place", "host"});

    PersistedWorld loaded;
    CHECK(loaded.decode(saved.encode()), "Chronicle store reload");
    PersistedWorld::remap_history_ids(loaded.history, {{"host", 0}, {"s:new", 1}});
    Chronicle live;
    live.history = loaded.history;
    live.totals[0] = live.totals[1] = 200;
    CHECK(live.leader_id() == -1, "Neither a reused slot nor the host inherits an absent player's tie-break");
    CHECK(loaded.history.size() == 3 && loaded.history[0].player_id == 255 && loaded.history[1].player_id == 255 &&
              loaded.history[2].player_id == 0, "Detached rows stay detached even without a stable key");
    PersistedWorld::remap_history_ids(live.history, {{"host", 0}, {"s:new", 1}, {"s:absent", 3}});
    live.totals[3] = 200;
    CHECK(live.leader_id() == 3, "Returning player regains the Galaxy Core tie-break on another slot");
}

static void test_snapshot_after_scoring_guest_leaves()
{
    using namespace rivals;
    State host;
    host.chronicle.add_points(1, Stage::Cell, 100, "stage win");
    host.chronicle.history.back().player_key = "s:departed";
    host.clear_player_slot(1);
    host.chronicle.add_points(2, Stage::Creature, 60, "2nd place");
    host.rev = 8;

    auto snapshot = wire::rivals::Snapshot::from_state(host, 0.0);
    CHECK(host.chronicle.history.size() == 2 && host.chronicle.history.front().player_id == 255,
          "Host keeps the departed player's keyed history");
    CHECK(snapshot.chronicle_history.size() == 1 && snapshot.chronicle_history.front().player_id == 2,
          "Existing v1 guests only receive history for valid slots");

    auto receive = [&](const wire::rivals::Snapshot& sent) {
        net::Writer w;
        sent.write(w);
        net::Reader r(w.data.data(), w.data.size());
        wire::rivals::Snapshot incoming;
        if (!incoming.read(r) || r.left() != 0)
            return false;
        State guest;
        incoming.apply_to(guest, 1.0);
        return guest.rev == 8 && guest.chronicle.totals[2] == 60 && guest.chronicle.history.size() == 1 &&
               guest.chronicle.history.front().player_id == 2;
    };
    CHECK(receive(snapshot), "Guest receives the next revision and the remaining player's score");
    snapshot.chronicle_history = {{(uint8_t)Stage::Cell, 255, 100, "stage win"},
                                  {(uint8_t)Stage::Creature, 2, 60, "2nd place"}};
    CHECK(receive(snapshot), "Old hosts sending detached entries still synchronize the rest of the snapshot");
    snapshot.chronicle_history.front().player_id = kMaxPlayers;
    net::Writer bad;
    snapshot.write(bad);
    net::Reader r(bad.data.data(), bad.data.size());
    wire::rivals::Snapshot rejected;
    CHECK(!rejected.read(r), "Invalid player slots other than the detached sentinel are rejected");
}

static void test_wire_roundtrip_and_fuzz_rejection()
{
    printf("rivals: wire::rivals round-trips and malformed payload rejection\n");
    rivals::State st;
    st.rev = 42;
    st.config.set_stage_mode(rivals::Stage::Cell, rivals::StageMode::Rivals);
    st.config.set_stage_mode(rivals::Stage::Tribe, rivals::StageMode::Rivals);
    st.config.catchup_secs = 180;
    st.config.draft_picks = 2;
    st.config.base_distance = rivals::BaseDistance::Near;

    st.rel.apply_action(0, 1, rivals::RelAction::ProposeAlly, 10.0);
    st.rel.apply_action(1, 0, rivals::RelAction::AcceptAlly, 11.0);
    st.rel.apply_action(0, 1, rivals::RelAction::BreakAlly, 100.0);
    st.rel.apply_action(2, 3, rivals::RelAction::DeclareWar, 100.0);
    st.rel.apply_action(2, 3, rivals::RelAction::ProposePeace, 101.0);

    st.inf.earn(0, 80);
    st.inf.spend_protect(0, 0xCAFEu, 100.0);
    int32_t c_out = 0;
    st.inf.buy(1, c_out);

    st.race.reset(rivals::Stage::Tribe);
    rivals::PlayerProgress pp;
    pp.player_id = 0;
    pp.present = true;
    pp.primary = 3.5f;
    pp.secondary = 420.0f;
    pp.stat_a = 9;
    pp.stat_b = 2;
    pp.extra = 5.0f;
    st.race.set_progress(0, pp);
    st.race.report_complete(0, 2, 180.0, 100.0);

    uint8_t ranks[4] = {1, 2, 0, 0};
    bool pres[4] = {true, true, false, false};
    st.draft.start(rivals::Stage::Tribe, 0, {{7, 2, "Healer Staff"}, {8, 1, "Axe"}}, 2, ranks, pres, 100.0);
    st.draft.pick(1, 7);
    st.chronicle.add_points(0, rivals::Stage::Tribe, 100, "stage win");

    auto sn = wire::rivals::Snapshot::from_state(st, 110.0);
    net::Writer w;
    sn.write(w);

    net::Reader r(w.data.data(), w.data.size());
    wire::rivals::Snapshot sn2;
    CHECK(sn2.read(r) && r.left() == 0, "Snapshot round-trip exact read");

    rivals::State st2;
    sn2.apply_to(st2, 200.0);
    CHECK(st2.rev == 42 && st2.config == st.config, "Snapshot preserves rev and config");
    CHECK(st2.rel.get(0, 1) == rivals::Relation::Ally && st2.rel.get(2, 3) == rivals::Relation::War,
          "Snapshot preserves relations");
    CHECK(st2.rel.find_break_notice(0, 1) != nullptr &&
              std::fabs(st2.rel.find_break_notice(0, 1)->remaining_secs - 50.0) < 0.2,
          "Snapshot preserves break countdown in tenths");
    CHECK(st2.rel.has_proposal(2, 3, rivals::ProposalKind::Peace), "Snapshot preserves proposals");
    CHECK(st2.inf.balance[0] == 60 && st2.inf.buys[1] == 1 && st2.inf.is_protected(0, 0xCAFEu, 200.0),
          "Snapshot preserves influence and protection");
    CHECK(st2.race.winner == 0 && st2.race.catchup_active &&
              std::fabs(st2.race.catchup_remaining_secs - 170.0) < 0.2,
          "Snapshot preserves race winner and catch-up remaining");
    CHECK(st2.draft.active && st2.draft.items.size() == 2 && st2.draft.winner_payout == 100 &&
              st2.draft.pending_payout[0] == 100 && st2.draft.players[1].picks_left == 1,
          "Snapshot preserves draft state");
    CHECK(st2.chronicle.totals[0] == 100 && st2.chronicle.history.size() == 1, "Snapshot preserves chronicle");

    // Reject truncated prefixes of Snapshot (while verifying the exact v1 boundary without trailer remains valid)
    auto sn_v1_only = sn;
    sn_v1_only.has_chronicle_tiebreak = false;
    sn_v1_only.has_pending_payout_stage = false;
    net::Writer w_v1;
    sn_v1_only.write(w_v1);
    const size_t v1_len = w_v1.data.size();
    CHECK(v1_len < w.data.size() && std::memcmp(w.data.data(), w_v1.data.data(), v1_len) == 0,
          "Snapshot v1 prefix is byte-identical before optional trailer");
    for (size_t cut = 0; cut < w.data.size(); cut++) {
        net::Reader rc(w.data.data(), cut);
        wire::rivals::Snapshot bad;
        if (cut == v1_len)
            CHECK(bad.read(rc) && !bad.has_chronicle_tiebreak && !bad.has_pending_payout_stage,
                  "exact v1 Snapshot without trailer accepted");
        else
            CHECK(!bad.read(rc), "truncated Snapshot rejected");
    }

    // Reject wrong version
    auto bad_ver = w.data;
    bad_ver[0] = 99;
    {
        net::Reader rv(bad_ver.data(), bad_ver.size());
        wire::rivals::Snapshot sbad;
        CHECK(!sbad.read(rv), "wrong Snapshot version rejected");
    }

    // Reject out-of-range stage mode
    auto bad_mode = w.data;
    bad_mode[5] = 2; // stage_modes[0]
    {
        net::Reader rm(bad_mode.data(), bad_mode.size());
        wire::rivals::Snapshot sbad;
        CHECK(!sbad.read(rm), "out-of-range stage mode rejected");
    }

    // Small request/event codecs round-trips & rejection
    {
        wire::rivals::RelReq req{(uint8_t)rivals::RelAction::BreakAlly, 2}, out;
        net::Writer rw;
        req.write(rw);
        net::Reader rr(rw.data.data(), rw.data.size());
        CHECK(out.read(rr) && out.action == 8 && out.target == 2, "RelReq round-trip");
        uint8_t inv[2] = {9, 0};
        net::Reader rinv(inv, 2);
        CHECK(!out.read(rinv), "invalid RelReq action rejected");
    }
    {
        wire::rivals::InfReq req{(uint8_t)rivals::InfluenceAction::TurnAgainst, 0x12345678u, 1}, out;
        net::Writer rw;
        req.write(rw);
        net::Reader rr(rw.data.data(), rw.data.size());
        CHECK(out.read(rr) && out.action == 2 && out.npc_id == 0x12345678u && out.rival_id == 1, "InfReq round-trip");
        uint8_t inv[6] = {2, 1, 2, 3, 4, 7}; // rival_id=7 invalid
        net::Reader rinv(inv, 6);
        CHECK(!out.read(rinv), "invalid InfReq rival_id rejected");
    }
    {
        wire::rivals::DraftReq req{0, 42u}, out;
        net::Writer rw;
        req.write(rw);
        net::Reader rr(rw.data.data(), rw.data.size());
        CHECK(out.read(rr) && out.skip == 0 && out.item_id == 42u, "DraftReq round-trip");
        uint8_t inv[5] = {2, 0, 0, 0, 0};
        net::Reader rinv(inv, 5);
        CHECK(!out.read(rinv), "invalid DraftReq skip rejected");
    }
    {
        wire::rivals::Event ev{wire::rivals::E_REL, 0, 1, 2, "War declared!"}, out;
        net::Writer rw;
        ev.write(rw);
        net::Reader rr(rw.data.data(), rw.data.size());
        CHECK(out.read(rr) && out.code == 2 && out.text == "War declared!", "Event round-trip");
    }

    // Session 1.4 peer_reads check
    std::vector<net::FamilyRev> old_fams = {{1, 1, 3}};
    std::vector<net::FamilyRev> new_fams = {{1, 1, 4}};
    CHECK(!wire::rivals::peer_reads(false, new_fams), "no CAP_FAMILIES -> false");
    CHECK(!wire::rivals::peer_reads(true, old_fams), "session 1.3 -> false");
    CHECK(wire::rivals::peer_reads(true, new_fams), "session 1.4 -> true");
}

static void test_editor_roundtrip_preserves_race_and_influence()
{
    printf("rivals: editor return preserves race and influence (BUG-1551)\n");
    rivals::State st;
    bool pres[4] = {true, true, false, false};

    CHECK(st.on_stage_enter(rivals::Stage::Creature, pres), "entering Creature from None resets stage");
    CHECK(st.race.stage == rivals::Stage::Creature, "race stage is Creature");
    CHECK(st.race.players[0].present && st.race.players[1].present, "present flags populated");

    rivals::PlayerProgress pp;
    pp.primary = 3.5f;
    pp.secondary = 180.0f;
    st.race.set_progress(0, pp);
    CHECK(st.race.report_complete(1, 2, 300.0, 100.0) == 1, "P1 finishes 1st");
    CHECK(st.race.catchup_active && st.race.winner == 1, "catch-up active");

    int32_t buy_c = 0;
    CHECK(st.inf.buy(0, buy_c) && st.inf.buy(0, buy_c), "P0 buys influence twice");
    CHECK(st.inf.spend_protect(0, 0xCAFEu, 105.0).empty(), "P0 protects NPC");
    CHECK(st.inf.buys[0] == 2 && st.inf.balance[0] == 30 && st.inf.is_protected(0, 0xCAFEu, 110.0),
          "influence state populated before editor");

    // Stage -> Editor (Stage::None) -> same Stage (Creature): MUST NOT wipe race or influence!
    CHECK(!st.on_stage_enter(rivals::Stage::None, pres), "entering Editor (None) does not reset");
    CHECK(!st.on_stage_enter(rivals::Stage::Creature, pres), "returning from Editor to same stage does not reset");
    CHECK(st.race.stage == rivals::Stage::Creature && st.race.winner == 1 && st.race.catchup_active,
          "race winner and catch-up preserved across editor round-trip");
    CHECK(std::fabs(st.race.players[0].primary - 3.5f) < 1e-6f, "progress preserved across editor round-trip");
    CHECK(st.inf.buys[0] == 2 && st.inf.balance[0] == 30 && st.inf.is_protected(0, 0xCAFEu, 110.0),
          "influence buys, balance, and protections preserved across editor round-trip");

    // Advancing to a different real stage (Tribe) DOES reset race and stage-scoped influence, keeping balance.
    CHECK(st.on_stage_enter(rivals::Stage::Tribe, pres), "advancing to Tribe resets stage");
    CHECK(st.race.stage == rivals::Stage::Tribe && st.race.winner == 255 && !st.race.catchup_active,
          "race reset for Tribe");
    CHECK(st.inf.buys[0] == 0 && !st.inf.is_protected(0, 0xCAFEu, 110.0) && st.inf.balance[0] == 30,
          "stage-scoped influence reset while keeping cumulative balance");
}

static void test_persistence_clear_and_keyed_history()
{
    printf("rivals: persistence clear on AllTogether and keyed Chronicle history (BUG-1551)\n");
    rivals::PersistedWorld empty_pw;
    CHECK(!empty_pw.has_non_default_data(), "default PersistedWorld has no non-default data");
    CHECK(!empty_pw.should_write(false), "pure default world with no prior record skips write");
    CHECK(empty_pw.should_write(true), "default world with prior disk record writes clean record to clear AllRivals");

    // Simulate switching from AllRivals back to AllTogether and overwriting disk record
    auto clean_blob = empty_pw.encode();
    rivals::PersistedWorld reloaded;
    reloaded.config.apply_preset(rivals::Preset::AllRivals);
    CHECK(reloaded.decode(clean_blob), "clean default record decodes cleanly");
    CHECK(reloaded.config.preset() == rivals::Preset::AllTogether && reloaded.rel_by_key.empty() &&
              reloaded.chronicle_by_key.empty() && reloaded.history.empty(),
          "reloading clean record restores AllTogether instead of resurrecting AllRivals");

    // Keyed history (hisk) + legacy history (his) round-trip, adopt_key, and slot remapping
    rivals::PersistedWorld pw;
    pw.config.apply_preset(rivals::Preset::AllRivals);
    pw.rel_by_key[rivals::PersistedWorld::norm_pair("host", "s:guestA")] = rivals::Relation::Ally;
    pw.chronicle_by_key["host"] = 100;
    pw.chronicle_by_key["s:guestA"] = 60;
    pw.history.push_back({rivals::Stage::Cell, 0, 100, "stage win", "host"});
    pw.history.push_back({rivals::Stage::Cell, 1, 60, "2nd place", "s:guestA"});
    pw.history.push_back({rivals::Stage::Creature, 2, 35, "3rd place", ""}); // legacy entry without key

    auto blob = pw.encode();
    rivals::PersistedWorld pw2;
    CHECK(pw2.decode(blob), "mixed hisk/his blob decodes cleanly");
    CHECK(pw2.history.size() == 3, "all 3 history entries preserved");
    CHECK(pw2.history[0].player_key == "host" && pw2.history[0].player_id == 0 && pw2.history[0].points == 100,
          "hisk host entry preserved");
    CHECK(pw2.history[1].player_key == "s:guestA" && pw2.history[1].player_id == 1 && pw2.history[1].reason == "2nd place",
          "hisk guest entry preserved");
    CHECK(pw2.history[2].player_key.empty() && pw2.history[2].player_id == 255 && pw2.history[2].reason == "3rd place",
          "legacy his entry keeps its reason without a slot");

    // adopt_key remaps chronicle_by_key, rel_by_key, AND history player_key
    pw2.adopt_key("s:guestA", "s:guestA_new");
    CHECK(pw2.chronicle_by_key["s:guestA_new"] == 60 && !pw2.chronicle_by_key.count("s:guestA"),
          "adopt_key moves chronicle total");
    CHECK(pw2.rel_by_key[rivals::PersistedWorld::norm_pair("host", "s:guestA_new")] == rivals::Relation::Ally,
          "adopt_key moves relation");
    CHECK(pw2.history[1].player_key == "s:guestA_new", "adopt_key remaps history player_key");

    // Rejoining in a different slot (3 instead of 1) remaps history player_id via stable key
    std::map<std::string, uint8_t> key_to_id = {{"host", 0}, {"s:guestA_new", 3}};
    rivals::PersistedWorld::remap_history_ids(pw2.history, key_to_id);
    CHECK(pw2.history[0].player_id == 0 && pw2.history[1].player_id == 3 && pw2.history[2].player_id == 255,
          "remap_history_ids updates guest slot to 3 without binding a legacy entry");
}

static void test_protect_callback_rejection()
{
    printf("rivals: Protect callback rejection leaves influence and protections intact (BUG-1551)\n");
    rivals::Influence inf;
    inf.earn(0, 50);

    // Rejecting callback: no influence spent, no protection added
    int calls = 0;
    std::string err = inf.try_spend_protect(0, 0x100u, 100.0, [&] {
        calls++;
        return false;
    });
    CHECK(!err.empty() && calls == 1, "rejecting callback fails Protect");
    CHECK(inf.balance[0] == 50 && !inf.is_protected(0, 0x100u, 100.0) && inf.protections.empty(),
          "rejected Protect deducts no influence and adds no protection");

    // Accepting callback: deducts 20 and adds protection
    err = inf.try_spend_protect(0, 0x100u, 100.0, [&] {
        calls++;
        return true;
    });
    CHECK(err.empty() && calls == 2, "accepting callback succeeds");
    CHECK(inf.balance[0] == 30 && inf.is_protected(0, 0x100u, 100.0), "accepted Protect spends 20 and adds protection");

    // Insufficient balance rejects BEFORE invoking callback
    inf.spend_protect(0, 0x200u, 100.0); // balance now 10 (< 20)
    err = inf.try_spend_protect(0, 0x300u, 100.0, [&] {
        calls++;
        return true;
    });
    CHECK(!err.empty() && calls == 2, "insufficient balance rejects before callback");
    CHECK(inf.balance[0] == 10 && !inf.is_protected(0, 0x300u, 100.0), "balance and protections unchanged");
}

static void test_3p_4p_disconnect_race_completion()
{
    printf("rivals: 3-4 player disconnect race completion (BUG-1551)\n");

    // Case 1: 3 players (P0, P1, P2). P1 wins, P1 disconnects, P0 finishes 2nd -> catch-up MUST stay active for P2!
    {
        rivals::Race r;
        r.reset(rivals::Stage::Creature);
        r.players[0].present = r.players[1].present = r.players[2].present = true;
        CHECK(r.report_complete(1, 3, 300.0, 10.0) == 1 && r.catchup_active, "3p: P1 wins, catch-up starts");
        CHECK(!r.on_player_leave(1, 2) && r.catchup_active && !r.stage_finished,
              "3p: winner P1 disconnects -> catch-up stays active for P0 & P2");
        CHECK(r.report_complete(0, 2, 300.0, 40.0) == 2 && r.catchup_active && !r.stage_finished,
              "3p: P0 finishes 2nd after P1 left -> catch-up MUST stay active for P2 (departed finisher discounted)");
        CHECK(r.report_complete(2, 2, 300.0, 70.0) == 3 && !r.catchup_active && r.stage_finished,
              "3p: P2 finishes 3rd -> all remaining present players finished, catch-up ends");
    }

    // Case 2: 3 players (P0, P1, P2). P0 wins, P1 finishes 2nd, P2 (last unfinished) disconnects -> ends immediately!
    {
        rivals::Race r;
        r.reset(rivals::Stage::Tribe);
        r.players[0].present = r.players[1].present = r.players[2].present = true;
        CHECK(r.report_complete(0, 3, 300.0, 10.0) == 1 && r.catchup_active, "3p: P0 wins");
        CHECK(r.report_complete(1, 3, 300.0, 20.0) == 2 && r.catchup_active, "3p: P1 finishes 2nd, waiting on P2");
        CHECK(r.on_player_leave(2, 2) && !r.catchup_active && r.stage_finished,
              "3p: last unfinished player P2 leaves -> catch-up ends immediately");
    }

    // Case 3: 4 players (P0, P1, P2, P3). P1 wins, P2 finishes, P1 leaves, P0 finishes -> waiting on P3; P3 leaves -> ends!
    {
        rivals::Race r;
        r.reset(rivals::Stage::Civ);
        for (int i = 0; i < 4; i++)
            r.players[i].present = true;
        CHECK(r.report_complete(1, 4, 300.0, 10.0) == 1 && r.catchup_active, "4p: P1 wins");
        CHECK(r.report_complete(2, 4, 300.0, 20.0) == 2 && r.catchup_active, "4p: P2 finishes 2nd");
        CHECK(!r.on_player_leave(1, 3) && r.catchup_active, "4p: P1 leaves -> still waiting on P0 & P3");
        CHECK(r.report_complete(0, 3, 300.0, 30.0) == 3 && r.catchup_active && !r.stage_finished,
              "4p: P0 finishes 3rd -> still waiting on P3");
        CHECK(r.on_player_leave(3, 2) && !r.catchup_active && r.stage_finished,
              "4p: P3 leaves -> remaining P0 & P2 finished, catch-up ends immediately");
    }

    // Case 4: 2 players (P0, P1). P1 wins and leaves before P0 finishes -> catch-up stays active until P0 finishes.
    {
        rivals::Race r;
        r.reset(rivals::Stage::Cell);
        r.players[0].present = r.players[1].present = true;
        CHECK(r.report_complete(1, 2, 300.0, 10.0) == 1 && r.catchup_active, "2p: P1 wins");
        CHECK(!r.on_player_leave(1, 1) && r.catchup_active && !r.stage_finished,
              "2p: P1 leaves -> P0 has not finished yet, catch-up continues");
        CHECK(r.report_complete(0, 1, 300.0, 50.0) == 2 && !r.catchup_active && r.stage_finished,
              "2p: P0 finishes -> catch-up ends");
    }
}

static void test_draft_payout_stage_isolation()
{
    printf("rivals: draft payout stage isolation (BUG-1551)\n");
    rivals::Draft d;
    std::vector<rivals::Draft::Item> items = {{1, 1, "Spike"}, {2, 1, "Jet"}};
    uint8_t ranks[4] = {1, 0, 0, 0};
    bool pres[4] = {true, true, false, false};

    CHECK(d.start(rivals::Stage::Cell, 0, items, 2, ranks, pres, 100.0), "Cell draft starts");
    CHECK(d.pick(1, 1).empty() && d.pending_payout[0] == 100 && d.pending_payout_stage[0] == rivals::Stage::Cell,
          "Cell draft sets Cell-scoped payout");
    CHECK(d.take_pending_payout_for(rivals::Stage::Creature, 0) == 0 && d.pending_payout[0] == 100,
          "Creature cannot steal Cell draft payout");
    CHECK(d.take_pending_payout_for(rivals::Stage::Tribe, 0) == 0 && d.pending_payout[0] == 100,
          "Tribe cannot steal Cell draft payout");
    CHECK(d.take_pending_payout_for(rivals::Stage::Cell, 0) == 100 && d.pending_payout[0] == 0,
          "Cell claims Cell draft payout once");
    CHECK(d.take_pending_payout_for(rivals::Stage::Cell, 0) == 0, "second Cell claim returns 0");

    // Creature draft payout isolated from Cell and Tribe (GD-42: Creature->Tribe payout capped at 150 Food)
    uint8_t ranks2[4] = {2, 1, 0, 0};
    CHECK(d.start(rivals::Stage::Creature, 1, items, 2, ranks2, pres, 200.0), "Creature draft starts");
    CHECK(d.pick(0, 1).empty() && d.pick(0, 2).empty(), "P0 picks 2 items -> capped at 150");
    CHECK(d.pending_payout[1] == 150 && d.pending_payout_stage[1] == rivals::Stage::Creature,
          "Creature draft sets Creature-scoped payout");
    CHECK(d.take_pending_payout_for(rivals::Stage::Cell, 1) == 0, "Cell cannot steal Creature draft payout");
    CHECK(d.take_pending_payout_for(rivals::Stage::None, 1) == 0, "Stage::None rejected");
    CHECK(d.take_pending_payout_for(rivals::Stage::Creature, 9) == 0, "invalid player rejected");
    CHECK(d.take_pending_payout_for(rivals::Stage::Creature, 1) == 150 && d.pending_payout[1] == 0,
          "Creature claims Creature draft payout cleanly");
}

static size_t utf8_codepoints(const char* s)
{
    size_t n = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++)
        if ((*p & 0xC0u) != 0x80u)
            n++;
    return n;
}

static void test_bug1579_rivals_fixes()
{
    printf("rivals: Together save protection, Galaxy-menu Buy gate, 2.5 s alliance debounce, 5-lang errors (BUG-1579)\n");

    // 1. Together save non-contamination (classify_world_open)
    CHECK(rivals::classify_world_open(true, 7, 2, 1700000000) == rivals::WorldOpenAction::LoadStored,
          "store with valid rivals.state loads stored Rivals config");
    CHECK(rivals::classify_world_open(false, 5, 2, 1700000000) == rivals::WorldOpenAction::SuppressTogetherSave,
          "existing Together save (5 store records, no rivals.state) suppresses lobby Rivals preset");
    CHECK(rivals::classify_world_open(false, 0, 1, 0) == rivals::WorldOpenAction::SuppressTogetherSave,
          "existing Together save with stored player suppresses Rivals");
    CHECK(rivals::classify_world_open(false, 0, 0, 1700000000) == rivals::WorldOpenAction::SuppressTogetherSave,
          "existing Together save with prior saved timestamp suppresses Rivals");
    CHECK(rivals::classify_world_open(false, 0, 0, 0) == rivals::WorldOpenAction::ApplyLobbyConfig,
          "brand-new world with empty store applies lobby Rivals config");

    // 2. Galaxy-menu / Cell / no-hook Buy +25 rejection + per-stage price scaling
    CHECK(!rivals::can_buy_influence_in_stage(rivals::Stage::None, true), "Galaxy menu rejects Buy even with hook");
    CHECK(!rivals::can_buy_influence_in_stage(rivals::Stage::None, false), "Galaxy menu rejects Buy without hook");
    CHECK(!rivals::can_buy_influence_in_stage(rivals::Stage::Cell, true), "Cell stage rejects Buy");
    CHECK(!rivals::can_buy_influence_in_stage(rivals::Stage::Creature, false), "Creature without hook rejects Buy");
    CHECK(!rivals::can_buy_influence_in_stage(rivals::Stage::Tribe, false), "Tribe without hook rejects Buy");
    CHECK(!rivals::can_buy_influence_in_stage(rivals::Stage::Civ, false), "Civ without hook rejects Buy");
    CHECK(!rivals::can_buy_influence_in_stage(rivals::Stage::Space, false), "Space without hook rejects Buy");
    CHECK(rivals::can_buy_influence_in_stage(rivals::Stage::Creature, true), "Creature with hook allows Buy");
    CHECK(rivals::can_buy_influence_in_stage(rivals::Stage::Tribe, true), "Tribe with hook allows Buy");
    CHECK(rivals::can_buy_influence_in_stage(rivals::Stage::Civ, true), "Civ with hook allows Buy");
    CHECK(rivals::can_buy_influence_in_stage(rivals::Stage::Space, true), "Space with hook allows Buy");

    CHECK(rivals::stage_influence_buy_price(rivals::Stage::Creature, 50) == 50, "Creature buy price 50 DNA");
    CHECK(rivals::stage_influence_buy_price(rivals::Stage::Tribe, 100) == 100, "Tribe buy price 100 food");
    CHECK(rivals::stage_influence_buy_price(rivals::Stage::Civ, 50) == 500, "Civ buy price 500 $");
    CHECK(rivals::stage_influence_buy_price(rivals::Stage::Civ, 100) == 1000, "Civ 2nd buy price 1000 $");
    CHECK(rivals::stage_influence_buy_price(rivals::Stage::Space, 50) == 50000, "Space buy price 50000 $ (GD-41 1000x)");
    CHECK(rivals::stage_influence_buy_price(rivals::Stage::Space, 100) == 100000, "Space 2nd buy price 100000 $ (GD-41)");

    // 3. Alliance 2.5 s break-debounce (prevents double-click race on Accept Ally -> Break Ally)
    {
        rivals::Relations rel;
        std::string ev;
        CHECK(std::fabs(rel.ally_break_grace_secs - 2.5) < 1e-6, "default alliance break grace is 2.5 s");
        CHECK(rel.apply_action(0, 1, rivals::RelAction::ProposeAlly, 100.0, &ev).empty(), "0 proposes ally to 1");
        CHECK(rel.apply_action(1, 0, rivals::RelAction::AcceptAlly, 100.5, &ev).empty() && ev == "allied",
              "1 accepts ally at 100.5 s");
        // 213 ms later (exact stream double-click race!) -> MUST be rejected
        std::string err1 = rel.apply_action(1, 0, rivals::RelAction::BreakAlly, 100.713, &ev);
        CHECK(err1 == "Alliance just formed, wait a moment", "BreakAlly 213 ms after AcceptAlly rejected");
        CHECK(rel.get(0, 1) == rivals::Relation::Ally && rel.find_break_notice(0, 1) == nullptr,
              "still Ally with no break notice during grace window");
        // 2.49 s later -> still rejected for either side
        CHECK(rel.apply_action(0, 1, rivals::RelAction::BreakAlly, 102.99, &ev) == "Alliance just formed, wait a moment",
              "BreakAlly at 2.49 s still rejected");
        // At 2.50 s -> allowed
        CHECK(rel.apply_action(0, 1, rivals::RelAction::BreakAlly, 103.0, &ev).empty() && ev == "break_pending",
              "BreakAlly allowed once 2.5 s elapsed");

        // Mutual ProposeAlly also arms the 2.5 s grace window
        CHECK(rel.apply_action(2, 3, rivals::RelAction::ProposeAlly, 200.0, &ev).empty(), "2 proposes ally to 3");
        CHECK(rel.apply_action(3, 2, rivals::RelAction::ProposeAlly, 200.5, &ev).empty() && ev == "allied",
              "mutual ProposeAlly completes alliance at 200.5 s");
        CHECK(rel.apply_action(3, 2, rivals::RelAction::BreakAlly, 201.0, &ev) == "Alliance just formed, wait a moment",
              "BreakAlly 0.5 s after mutual ProposeAlly rejected");
        CHECK(rel.apply_action(3, 2, rivals::RelAction::BreakAlly, 203.1, &ev).empty() && ev == "break_pending",
              "BreakAlly allowed 2.6 s after mutual ProposeAlly");
    }

    // 4. All rivals_logic.h / rivals.cpp error strings have 5-language translations in i18n.h
    static const char* const kErrors[] = {
        "invalid player",
        "can only propose alliance when neutral",
        "not neutral",
        "no alliance proposal",
        "already at war",
        "allied: must break alliance first (60 s notice)",
        "not allied",
        "Alliance just formed, wait a moment",
        "alliance break already pending",
        "not at war",
        "no peace proposal",
        "unknown relation action",
        "rival bond is protected",
        "not enough influence",
        "npc rejected protect",
        "no active draft",
        "cannot pick",
        "no picks left",
        "unknown draft item",
        "already picked",
        "cannot skip",
        "rivals.core is off",
        "not host",
        "Influence can only be bought during an active stage",
        "insufficient resources to buy influence",
        "buy failed",
        "npc rejected turn against",
        "must be allied with faction to protect",
        "npc rejected smooth over",
        "unknown influence action",
        "invalid target",
        "host does not support MSG_RIVALS",
        "not connected",
    };
    const i18n::Lang kLangs[4] = {i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
    for (const char* err : kErrors) {
        CHECK(std::string(i18n::tr_lang(i18n::Lang::En, err)) == err, "EN error returns original key");
        for (i18n::Lang l : kLangs) {
            const char* tr = i18n::tr_lang(l, err);
            CHECK(tr && *tr && std::string(tr) != err, "non-EN error string translated in i18n.h");
            CHECK(std::string(tr).find("\xE2\x80\x94") == std::string::npos, "no em-dash in translation");
        }
    }

    // 5. Shortened Russian Space Rivals toasts fit cleanly in 2 lines (<= 48 chars)
    const char* ru_sw = i18n::tr_lang(i18n::Lang::Ru,
                                      " switched to rivals mode: every player is an empire of its own with its own budget");
    const char* ru_cont = i18n::tr_lang(i18n::Lang::Ru,
                                        "Rivals mode goes on from the last session: every player is an empire of its own again");
    CHECK(utf8_codepoints(ru_sw) <= 48, "RU Space Rivals switch toast <= 48 chars");
    CHECK(utf8_codepoints(ru_cont) <= 48, "RU Space Rivals continue toast <= 48 chars");
}

static void test_core02_core03_early04_rts11()
{
    printf("rivals: CORE-02 editor share recovery, CORE-03 slot reuse clear, EARLY-04 world reset, RTS-11 custom buy gate\n");

    // 1. CORE-02: post-editor world share skip vs recovery and failed-share retry
    {
        creature_rivals_logic::EditorShareQuery q{};
        q.fix_enabled = true;
        q.rivals_active = true;
        q.is_manual_share = false;
        q.same_stage_editor = true;
        q.is_stage_transition = false;
        q.world_changed = false;
        q.peer_already_in_world = true;
        q.peer_needs_recovery = false;
        CHECK(creature_rivals_logic::should_skip_editor_world_share(q),
              "CORE-02: active peer in same stage/world skips post-editor reload");

        auto q_menu = q;
        q_menu.peer_needs_recovery = true; // peer went to Galaxy Menu or other stage/world (Cell/Tribe/Civ/Creature)
        CHECK(!creature_rivals_logic::should_skip_editor_world_share(q_menu),
              "CORE-02: peer needing recovery (Galaxy Menu / other world) is never skipped");

        auto q_retry = q;
        q_retry.peer_already_in_world = false; // cleared on share failure before retry
        CHECK(!creature_rivals_logic::should_skip_editor_world_share(q_retry),
              "CORE-02: retry after failed share (last-share cleared) is never skipped");
    }

    // 2. CORE-03: clearing a departed player's slot wipes all slot-scoped state without affecting others
    {
        rivals::State st;
        st.config.apply_preset(rivals::Preset::AllRivals);
        bool pres[4] = {true, true, true, false};
        st.on_stage_enter(rivals::Stage::Cell, pres);

        CHECK(st.rel.apply_action(0, 1, rivals::RelAction::DeclareWar, 10.0).empty(), "0-1 war");
        CHECK(st.rel.apply_action(0, 2, rivals::RelAction::ProposeAlly, 10.0).empty(), "0-2 ally prop");
        CHECK(st.rel.apply_action(2, 0, rivals::RelAction::AcceptAlly, 11.0).empty(), "0-2 ally accept");
        CHECK(st.rel.apply_action(1, 2, rivals::RelAction::ProposeAlly, 12.0).empty(), "1-2 ally prop");
        CHECK(st.rel.apply_action(2, 1, rivals::RelAction::AcceptAlly, 13.0).empty(), "1-2 ally accept");
        CHECK(st.rel.apply_action(1, 2, rivals::RelAction::BreakAlly, 20.0).empty(), "1-2 break notice");
        CHECK(st.rel.apply_action(1, 0, rivals::RelAction::ProposePeace, 21.0).empty(), "1-0 peace prop");

        st.chronicle.add_points(0, rivals::Stage::Cell, 60, "2nd place");
        st.chronicle.add_points(1, rivals::Stage::Cell, 100, "stage win");
        st.inf.earn(0, 50);
        st.inf.earn(1, 75);
        int32_t cost = 0;
        st.inf.buy(1, cost);
        CHECK(st.inf.spend_protect(0, 0xAAAu, 20.0).empty(), "P0 protects 0xAAA");
        CHECK(st.inf.spend_protect(1, 0xBBBu, 20.0).empty(), "P1 protects 0xBBB");
        st.race.report_complete(1, 3, 300.0, 25.0);
        CHECK(st.race.winner == 1 && st.race.players[1].finish_rank == 1, "P1 won before leaving");

        st.clear_player_slot(1);

        CHECK(st.rel.get(0, 1) == rivals::Relation::Neutral && st.rel.get(1, 2) == rivals::Relation::Neutral,
              "CORE-03: departed slot 1 relations reset to Neutral");
        CHECK(st.rel.get(0, 2) == rivals::Relation::Ally, "CORE-03: unrelated 0-2 relation preserved");
        CHECK(st.rel.proposals.empty(), "CORE-03: proposals involving slot 1 cleared");
        CHECK(st.rel.break_notices.empty(), "CORE-03: break notices involving slot 1 cleared");
        CHECK(st.chronicle.totals[1] == 0 && st.chronicle.totals[0] == 60,
              "CORE-03: slot 1 chronicle total cleared, slot 0 preserved");
        CHECK(st.inf.balance[1] == 0 && st.inf.buys[1] == 0 && !st.inf.is_protected(1, 0xBBBu, 25.0),
              "CORE-03: slot 1 influence balance, buys, and protections cleared");
        CHECK(st.inf.balance[0] == 30 && st.inf.is_protected(0, 0xAAAu, 25.0),
              "CORE-03: slot 0 influence and protection preserved");
        CHECK(st.race.winner == 255 && st.race.players[1].finish_rank == 0 && !st.race.players[1].present,
              "CORE-03: slot 1 race progress, rank, and winner cleared");
    }

    // 3. EARLY-04: switching to a different world/save in the same stage resets race & draft while editor return keeps them
    {
        rivals::State st;
        bool pres[4] = {true, true, false, false};
        st.on_stage_enter(rivals::Stage::Cell, pres);
        st.race.report_complete(1, 2, 300.0, 10.0);
        int32_t c = 0;
        st.inf.buy(0, c);
        CHECK(!st.on_stage_enter(rivals::Stage::Cell, pres, false),
              "EARLY-04: same-world editor return does not reset race");
        CHECK(st.race.winner == 1 && st.inf.buys[0] == 1, "EARLY-04: winner & buys preserved on editor return");

        CHECK(st.on_stage_enter(rivals::Stage::Cell, pres, true),
              "EARLY-04: force_reset on world switch resets same-stage race");
        CHECK(st.race.stage == rivals::Stage::Cell && st.race.winner == 255 && !st.race.stage_finished &&
                  st.race.players[1].finish_rank == 0 && st.inf.buys[0] == 0,
              "EARLY-04: race winner, ranks, and stage buys cleared on new world");
    }

    // 4. RTS-11: Buy Influence rejected when active stage is Together in Custom Rivals even with hook registered
    {
        CHECK(!rivals::can_buy_influence_in_stage(rivals::Stage::Civ, true, false),
              "RTS-11: Civ Together rejects Buy Influence even with hook");
        CHECK(!rivals::can_buy_influence_in_stage(rivals::Stage::Tribe, true, false),
              "RTS-11: Tribe Together rejects Buy Influence even with hook");
        CHECK(rivals::can_buy_influence_in_stage(rivals::Stage::Civ, true, true),
              "RTS-11: Civ Rivals with hook allows Buy Influence");
    }

    // 5. BUG-1623 / BUG-2253: Relations blocked in All together, Galaxy Menu (Stage::None), and active Together stages
    {
        CHECK(!rivals::can_change_relations(false, rivals::Stage::None, false),
              "BUG-1623: All together in Galaxy menu blocks relations");
        CHECK(!rivals::can_change_relations(false, rivals::Stage::Creature, false),
              "BUG-1623: All together in Creature stage blocks relations");
        CHECK(!rivals::can_change_relations(true, rivals::Stage::Creature, false),
              "BUG-1623: Custom preset in active Together stage blocks relations");
        CHECK(!rivals::can_change_relations(true, rivals::Stage::None, false),
              "BUG-2253: Galaxy menu (Stage::None) blocks relations even when any_rivals is true");
        CHECK(!rivals::can_change_relations(true, rivals::Stage::None, true),
              "BUG-2253: Stage::None blocks relations regardless of cur_stage_is_rivals");
        CHECK(rivals::can_change_relations(true, rivals::Stage::Cell, true),
              "BUG-2253: Active Cell Rivals stage allows relations");
        CHECK(rivals::can_change_relations(true, rivals::Stage::Creature, true),
              "BUG-1623: Active Rivals stage allows relations");

        const char* kNewErrs[] = {
            "Influence is only available in Rivals stages",
            "Player relations are only active in Rivals stages",
        };
        const i18n::Lang kLangs[4] = {i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
        for (const char* err : kNewErrs) {
            CHECK(std::string(i18n::tr_lang(i18n::Lang::En, err)) == err, "BUG-1623: EN error returns key");
            for (i18n::Lang l : kLangs)
                CHECK(std::string(i18n::tr_lang(l, err)) != err, "BUG-1623: localized error present");
        }
    }
}

static void test_wave_de_h2_and_i18n()
{
    printf("rivals: H2-1 Race::clear_player catchup reset, H2-2 clear_player_slot payout clear, H14 i18n keys\n");

    // H2-1: disconnecting the sole finisher resets catchup_active, catchup_ends_at, catchup_remaining_secs, stage_finished
    {
        rivals::Race race;
        race.reset(rivals::Stage::Cell);
        race.players[0].present = true;
        race.players[1].present = true;
        race.players[2].present = true;
        uint8_t r = race.report_complete(1, 3, 180.0, 100.0);
        CHECK(r == 1 && race.winner == 1 && race.catchup_active && race.finished_count == 1,
              "H2-1: sole finisher P1 starts catch-up");

        race.clear_player(1);
        CHECK(race.finished_count == 0 && race.winner == 255 && !race.catchup_active &&
                  race.catchup_ends_at == 0.0 && race.catchup_remaining_secs == 0.0 && !race.stage_finished,
              "H2-1: clearing sole finisher resets catchup_active/ends_at/remaining/stage_finished");
        CHECK(!race.tick(500.0), "H2-1: subsequent race tick does not fire stage race end with winner=255");

        // Multi-finisher case (BUG-1798 / DESIGN-11): clearing #1 when #2 remains promotes #2 -> #1 so winner holds #1
        race.reset(rivals::Stage::Creature);
        race.players[0].present = true;
        race.players[1].present = true;
        race.players[2].present = true;
        CHECK(race.report_complete(1, 3, 180.0, 100.0) == 1, "H2-1 multi: P1 finishes #1");
        CHECK(race.report_complete(2, 3, 180.0, 110.0) == 2, "H2-1 multi: P2 finishes #2");
        race.clear_player(1);
        CHECK(race.finished_count == 1 && race.winner == 2 && race.players[2].finish_rank == 1 &&
                  race.rank1_claimed && race.catchup_active,
              "H2-1 multi: clearing #1 keeps catch-up active and promotes P2 to #1");
    }

    // H2-2: clear_player_slot clears draft.pending_payout and draft.pending_payout_stage for departed slot only
    {
        rivals::State st;
        st.config.apply_preset(rivals::Preset::AllRivals);
        bool pres[4] = {true, true, true, false};
        st.on_stage_enter(rivals::Stage::Cell, pres);
        std::vector<rivals::Draft::Item> items = {{1, 0, "Spike"}, {2, 0, "Poison"}};
        uint8_t ranks[4] = {0, 1, 0, 0};
        CHECK(st.draft.start(rivals::Stage::Cell, 1, items, 2, ranks, pres, 10.0), "H2-2: draft starts for P1");
        CHECK(st.draft.pick(0, 1).empty(), "H2-2: P0 picks item 1");
        CHECK(st.draft.pending_payout[1] > 0 && st.draft.pending_payout_stage[1] == rivals::Stage::Cell,
              "H2-2: P1 accrued pending payout before disconnect");
        st.draft.pending_payout[2] = 75;
        st.draft.pending_payout_stage[2] = rivals::Stage::Cell;

        st.clear_player_slot(1);
        CHECK(st.draft.pending_payout[1] == 0 && st.draft.pending_payout_stage[1] == rivals::Stage::None,
              "H2-2: clear_player_slot wipes departed slot pending_payout and stage");
        CHECK(st.draft.pending_payout[2] == 75 && st.draft.pending_payout_stage[2] == rivals::Stage::Cell,
              "H2-2: other slot pending_payout untouched");
    }

    // H14-1/2/3: distinct LOBBY key, shortened RU Don't send / Join Adventure, and 5-language coverage
    {
        CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "LOBBY", "ЛОББИ")) == "ЛОББИ",
              "H14-1: LOBBY translates to short ЛОББИ, not КООПЕРАТИВ: ЛОББИ");
        CHECK(std::string(i18n::tr_lang(i18n::Lang::Hu, "LOBBY")) == "LOBBI", "H14-1: LOBBY HU");
        CHECK(std::string(i18n::tr_lang(i18n::Lang::Es, "LOBBY")) == "SALA", "H14-1: LOBBY ES");
        CHECK(std::string(i18n::tr_lang(i18n::Lang::Zh, "LOBBY")) == "大厅", "H14-1: LOBBY ZH");
        CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "Don't send")) == "Отказаться",
              "H14-3: Don't send RU shortened to fit 150 px pill");
        CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "Join Adventure")) == "В приключение",
              "H14-3: Join Adventure RU shortened to fit 220 px pill");

        const char* kKeys[] = {
            "Race >",
            "Join Adventure",
            "m",
            "km",
            "chief",
            "capital",
            "DOWN ",
            " fps",
            "CO-OP host :",
            "CO-OP guest  ",
            "Game is running out of memory (32-bit): save and restart soon",
            "Rivals: wait until the winner draft finishes before advancing to the next stage",
            "Rivals: wait until the catch-up timer ends before advancing to the next stage",
        };
        const i18n::Lang kLangs[4] = {i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
        for (const char* k : kKeys) {
            CHECK(i18n::string_map().count(k) == 1, "H14-2: key present in i18n::kStrings");
            for (i18n::Lang l : kLangs)
                CHECK(std::strlen(i18n::tr_lang(l, k)) > 0, "H14-2: non-empty translation");
        }
    }
}

static void test_v087_rivals_ui_privacy_and_ranks()
{
    printf("rivals: v0.8.7 no duplicate #1 rank, rem_active<2 leave, dup diplomacy reject, fog-of-war, i18n\n");

    // BUG-1798 (DESIGN-11): if #1 disconnects during catch-up with no other finishers, rank1_claimed resets so next winner gets #1
    {
        rivals::Race race;
        race.reset(rivals::Stage::Cell);
        race.players[0].present = true;
        race.players[1].present = true;
        race.players[2].present = true;
        CHECK(race.report_complete(1, 3, 300.0, 10.0) == 1, "P1 claims #1");
        race.clear_player(1);
        CHECK(!race.rank1_claimed && race.finished_count == 0 && race.winner == 255,
              "DESIGN-11: rank1_claimed resets when sole #1 disconnects");
        uint8_t r0 = race.report_complete(0, 2, 300.0, 20.0);
        CHECK(r0 == 1 && race.winner == 0 && race.rank1_claimed, "DESIGN-11: P0 gets #1 instead of being demoted to #2");
        uint8_t r2 = race.report_complete(2, 2, 300.0, 30.0);
        CHECK(r2 == 2, "DESIGN-11: P2 gets #2");
        // Rejoining player in slot 1 gets #3, never a duplicate #1
        uint8_t r1_re = race.report_complete(1, 3, 300.0, 40.0);
        CHECK(r1_re == 3, "DESIGN-11: rejoined P1 gets #3, never duplicate #1");
    }

    // BUG-1682: on_player_leave with rem_active == 1 ends catch-up immediately instead of 300 s Host softlock
    {
        rivals::Race race;
        race.reset(rivals::Stage::Tribe);
        race.players[0].present = true;
        race.players[1].present = true;
        CHECK(race.report_complete(0, 2, 300.0, 50.0) == 1 && race.catchup_active, "Host #1 starts catch-up");
        bool ended = race.on_player_leave(1, 1);
        CHECK(ended && !race.catchup_active && race.stage_finished,
              "BUG-1682: last guest leaving ends catch-up immediately with rem_active=1");
    }

    // BUG-1691: duplicate pending ProposeAlly and ProposePeace offers are rejected
    {
        rivals::Relations rel;
        std::string ev;
        CHECK(rel.apply_action(0, 1, rivals::RelAction::ProposeAlly, 10.0, &ev).empty() && ev == "proposed_ally",
              "first ProposeAlly succeeds");
        CHECK(rel.proposals.size() == 1, "one ally proposal queued");
        std::string dup_ally = rel.apply_action(0, 1, rivals::RelAction::ProposeAlly, 11.0, &ev);
        CHECK(dup_ally == "alliance proposal already pending" && rel.proposals.size() == 1,
              "BUG-1691: duplicate pending ProposeAlly rejected");

        CHECK(rel.apply_action(0, 1, rivals::RelAction::DeclareWar, 12.0, &ev).empty(), "war declared");
        CHECK(rel.apply_action(0, 1, rivals::RelAction::ProposePeace, 13.0, &ev).empty() && ev == "proposed_peace",
              "first ProposePeace succeeds");
        std::string dup_peace = rel.apply_action(0, 1, rivals::RelAction::ProposePeace, 14.0, &ev);
        CHECK(dup_peace == "peace proposal already pending" && rel.proposals.size() == 1,
              "BUG-1691: duplicate pending ProposePeace rejected");
    }

    // BUG-1692: Rivals fog-of-war helpers filter out Neutral/War enemies while keeping self and Allies visible
    {
        CHECK(!rivals::should_show_partner_locator(true, rivals::Relation::Neutral), "Rivals hides Neutral locator");
        CHECK(!rivals::should_show_partner_locator(true, rivals::Relation::War), "Rivals hides War locator");
        CHECK(rivals::should_show_partner_locator(true, rivals::Relation::Ally), "Rivals shows Ally locator");
        CHECK(rivals::should_show_partner_locator(false, rivals::Relation::Neutral), "Together shows partner locator");

        CHECK(rivals::should_show_rival_stats(true, 0, 0, rivals::Relation::Neutral), "self stats visible");
        CHECK(rivals::should_show_rival_stats(true, 0, 1, rivals::Relation::Ally), "ally stats visible");
        CHECK(!rivals::should_show_rival_stats(true, 0, 1, rivals::Relation::Neutral), "neutral rival stats hidden");
        CHECK(!rivals::should_show_rival_stats(true, 0, 1, rivals::Relation::War), "war rival stats hidden");
        CHECK(rivals::should_show_rival_stats(false, 0, 1, rivals::Relation::Neutral), "Together stats visible");
    }

    // BUG-1691 / BUG-1694: 5-language coverage for new Rivals strings and errors
    {
        const char* kNewKeys[] = {
            "alliance proposal already pending",
            "peace proposal already pending",
            "Set: All together",
            "Set: All rivals",
            "Start war with",
            "Declare war",
            "%s proposed an alliance to you (F9 -> Rivals)",
            "%s proposed peace to you (F9 -> Rivals)",
            "Draft started! Rivals are copying items from you (%d s)",
            "Draft started! Copy items from %s (%d s) (F9 -> Rivals)",
            "You gained +%d influence (%s)",
            "%s wins the %s stage!",
            " joined the session",
            "The host set ",
        };
        const i18n::Lang kLangs[4] = {i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
        for (const char* k : kNewKeys) {
            CHECK(i18n::string_map().count(k) == 1, "v0.8.7 i18n key present");
            for (i18n::Lang l : kLangs)
                CHECK(std::string(i18n::tr_lang(l, k)) != k, "v0.8.7 i18n key translated");
        }
    }

    // BUG-1749: out-of-range player ids (4, 255) rejected by valid_player() before indexing race.players[4]
    {
        CHECK(!rivals::valid_player(4), "BUG-1749: player id 4 rejected");
        CHECK(!rivals::valid_player(255), "BUG-1749: player id 255 rejected");
        for (uint8_t id = 0; id < 4; id++)
            CHECK(rivals::valid_player(id), "BUG-1749: player id 0..3 accepted");
    }
}

static void test_bug1797_1798_1799_design_fixes()
{
    printf("rivals: DESIGN-02 mid-session stage lock, DESIGN-07/CIV-12 privacy, DESIGN-11 rank promotion, DESIGN-16 i18n\n");

    // DESIGN-02: mid-session stage lock (active & past stages locked, future stages unlocked; pre-start all unlocked)
    {
        for (int i = 0; i < rivals::kStages; i++)
            CHECK(!rivals::stage_locked_mid_session((rivals::Stage)i, rivals::Stage::None, false),
                  "DESIGN-02: pre-start lobby unlocks all stages");
        CHECK(rivals::stage_locked_mid_session(rivals::Stage::Cell, rivals::Stage::Cell, true),
              "DESIGN-02: active Cell stage locked");
        CHECK(!rivals::stage_locked_mid_session(rivals::Stage::Creature, rivals::Stage::Cell, true),
              "DESIGN-02: future Creature stage unlocked from Cell");
        CHECK(rivals::stage_locked_mid_session(rivals::Stage::Cell, rivals::Stage::Tribe, true) &&
                  rivals::stage_locked_mid_session(rivals::Stage::Creature, rivals::Stage::Tribe, true) &&
                  rivals::stage_locked_mid_session(rivals::Stage::Tribe, rivals::Stage::Tribe, true),
              "DESIGN-02: past and active stages locked in Tribe");
        CHECK(!rivals::stage_locked_mid_session(rivals::Stage::Civ, rivals::Stage::Tribe, true) &&
                  !rivals::stage_locked_mid_session(rivals::Stage::Space, rivals::Stage::Tribe, true),
              "DESIGN-02: future Civ/Space stages unlocked in Tribe");
        CHECK(rivals::stage_locked_mid_session(rivals::Stage::Space, rivals::Stage::Space, true),
              "DESIGN-02: Space locked when active");
        CHECK(rivals::stage_locked_mid_session(rivals::Stage::Civ, rivals::Stage::None, true),
              "DESIGN-02: started session with unknown stage locks stages");
    }

    // DESIGN-07 & CIV-12: Influence notice recipient privacy, protection timer visibility, and rival wealth masking
    {
        // Buy / Protect / SmoothOver: strictly actor only
        for (auto act : {rivals::InfluenceAction::Buy, rivals::InfluenceAction::Protect, rivals::InfluenceAction::SmoothOver}) {
            CHECK(rivals::should_receive_influence_event(act, 1, 255, 1), "DESIGN-07: actor receives own Buy/Protect/Smooth");
            CHECK(!rivals::should_receive_influence_event(act, 1, 255, 0), "DESIGN-07: non-actor host does not receive");
            CHECK(!rivals::should_receive_influence_event(act, 1, 255, 2), "DESIGN-07: uninvolved rival does not receive");
            CHECK(!rivals::should_receive_influence_event(act, 1, 255, 3), "DESIGN-07: 4th rival does not receive");
        }
        // TurnAgainst(actor=1, target=2): ONLY actor=1 and rival=2 receive it, never 0 or 3
        CHECK(rivals::should_receive_influence_event(rivals::InfluenceAction::TurnAgainst, 1, 2, 1),
              "DESIGN-07: TurnAgainst actor receives notice");
        CHECK(rivals::should_receive_influence_event(rivals::InfluenceAction::TurnAgainst, 1, 2, 2),
              "DESIGN-07: TurnAgainst target rival receives notice");
        CHECK(!rivals::should_receive_influence_event(rivals::InfluenceAction::TurnAgainst, 1, 2, 0),
              "DESIGN-07: uninvolved player 0 does not receive TurnAgainst");
        CHECK(!rivals::should_receive_influence_event(rivals::InfluenceAction::TurnAgainst, 1, 2, 3),
              "DESIGN-07: uninvolved player 3 does not receive TurnAgainst");

        // Protection timer visibility
        CHECK(rivals::should_show_protection_timer(1, 1, rivals::Relation::Neutral), "DESIGN-07: owner sees timer");
        CHECK(rivals::should_show_protection_timer(0, 1, rivals::Relation::Ally), "DESIGN-07: ally sees timer");
        CHECK(!rivals::should_show_protection_timer(0, 1, rivals::Relation::Neutral), "DESIGN-07: neutral hides timer");
        CHECK(!rivals::should_show_protection_timer(0, 1, rivals::Relation::War), "DESIGN-07: war hides timer");

        // CIV-12: Civ Rivals $wealth masking on wire / scoreboard
        CHECK(std::fabs(rivals::mask_rival_progress_secondary(true, 1, 1, rivals::Relation::Neutral, 9500.0f) - 9500.0f) < 1e-3f,
              "CIV-12: self wealth visible");
        CHECK(std::fabs(rivals::mask_rival_progress_secondary(true, 1, 2, rivals::Relation::Ally, 9500.0f) - 9500.0f) < 1e-3f,
              "CIV-12: ally wealth visible");
        CHECK(std::fabs(rivals::mask_rival_progress_secondary(true, 1, 2, rivals::Relation::Neutral, 9500.0f)) < 1e-6f,
              "CIV-12: neutral rival wealth masked to 0");
        CHECK(std::fabs(rivals::mask_rival_progress_secondary(true, 1, 2, rivals::Relation::War, 9500.0f)) < 1e-6f,
              "CIV-12: war rival wealth masked to 0");
        CHECK(std::fabs(rivals::mask_rival_progress_secondary(false, 1, 2, rivals::Relation::Neutral, 9500.0f) - 9500.0f) < 1e-3f,
              "CIV-12: Together mode preserves secondary");
    }

    // DESIGN-11: 4-player #1 disconnect promotes #2 -> #1 and #3 -> #2; #2 disconnect leaves #1 intact
    {
        rivals::Race race;
        race.reset(rivals::Stage::Civ);
        for (int i = 0; i < 4; i++)
            race.players[i].present = true;
        CHECK(race.report_complete(1, 4, 300.0, 10.0) == 1, "DESIGN-11 4p: P1 #1");
        CHECK(race.report_complete(2, 4, 300.0, 20.0) == 2, "DESIGN-11 4p: P2 #2");
        CHECK(race.report_complete(3, 4, 300.0, 30.0) == 3, "DESIGN-11 4p: P3 #3");
        race.clear_player(1);
        CHECK(race.winner == 2 && race.rank1_claimed && race.players[2].finish_rank == 1 &&
                  race.players[3].finish_rank == 2 && race.finished_count == 2,
              "DESIGN-11 4p: P1 disconnect promotes P2->#1, P3->#2");
        CHECK(race.report_complete(0, 3, 300.0, 40.0) == 3 && race.stage_finished,
              "DESIGN-11 4p: P0 finishes #3 and completes race");

        // Clearing #2 while #1 stays does not touch #1
        race.reset(rivals::Stage::Tribe);
        for (int i = 0; i < 3; i++)
            race.players[i].present = true;
        CHECK(race.report_complete(0, 3, 300.0, 10.0) == 1, "DESIGN-11 #2 leave: P0 #1");
        CHECK(race.report_complete(1, 3, 300.0, 20.0) == 2, "DESIGN-11 #2 leave: P1 #2");
        race.clear_player(1);
        CHECK(race.winner == 0 && race.rank1_claimed && race.players[0].finish_rank == 1 && race.finished_count == 1,
              "DESIGN-11 #2 leave: P0 stays #1");
        CHECK(race.report_complete(2, 2, 300.0, 30.0) == 2 && race.stage_finished,
              "DESIGN-11 #2 leave: P2 takes vacated #2");
    }

    // DESIGN-16: newly added Rivals/Vote/UI strings present in all 5 languages
    {
        const char* kKeys[] = {
            "Near",
            " [locked]",
            "rivals",
            "off in Rivals",
            "Disabled during an active Rivals stage",
            "Disabled in Rivals mode (always Off during an active Rivals stage).",
            "Cell Rivals: waiting for the host to advance everyone to the Creature stage",
            "The host moves everyone on to the Creature stage",
            "Locked: stage mode cannot be changed once this stage has started.",
            "Session mode preset is locked while a world is running (future stages can still be toggled below).",
        };
        const i18n::Lang kLangs[4] = {i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
        for (const char* k : kKeys) {
            CHECK(i18n::string_map().count(k) == 1, "DESIGN-16: key present in i18n::kStrings");
            for (i18n::Lang l : kLangs)
                CHECK(std::string(i18n::tr_lang(l, k)) != k, "DESIGN-16: translated in all non-EN languages");
        }
    }
}

static void test_bug1817_rivals_meta_and_design()
{
    printf("rivals: BUG-1817 (GD-03, GD-17, GD-35, GD-41, GD-42, GD-43)\n");

    // GD-03: State::shift_timers pauses catch-up, break notices, protections, and draft (clamped to 0..1.0 s)
    {
        rivals::State st;
        st.race.reset(rivals::Stage::Civ);
        st.race.report_complete(0, 2, 300.0, 100.0);
        st.rel.set(0, 1, rivals::Relation::Ally);
        st.rel.ally_break_grace_secs = 0.0;
        st.rel.apply_action(0, 1, rivals::RelAction::BreakAlly, 100.0);
        st.inf.earn(0, 100);
        st.inf.spend_protect(0, 0xABC1u, 100.0);
        uint8_t ranks[4] = {1, 0, 0, 0};
        bool pres[4] = {true, true, false, false};
        st.draft.start(rivals::Stage::Civ, 0, {{1, 1, "Tank"}}, 3, ranks, pres, 100.0);

        double cu0 = st.race.catchup_ends_at;
        double bn0 = st.rel.break_notices[0].expires_at;
        double pr0 = st.inf.protections[0].expires_at;
        double dr0 = st.draft.ends_at;
        st.shift_timers(0.5);
        CHECK(std::fabs(st.race.catchup_ends_at - (cu0 + 0.5)) < 1e-6, "GD-03: catchup shifted +0.5 s");
        CHECK(std::fabs(st.rel.break_notices[0].expires_at - (bn0 + 0.5)) < 1e-6, "GD-03: break notice shifted +0.5 s");
        CHECK(std::fabs(st.inf.protections[0].expires_at - (pr0 + 0.5)) < 1e-6, "GD-03: protection shifted +0.5 s");
        CHECK(std::fabs(st.draft.ends_at - (dr0 + 0.5)) < 1e-6, "GD-03: draft shifted +0.5 s");
        st.shift_timers(5.0); // clamped to 1.0 s
        CHECK(std::fabs(st.race.catchup_ends_at - (cu0 + 1.5)) < 1e-6, "GD-03: shift clamped to 1.0 s max");
    }

    // GD-17: PersistedWorld round-trip of Influence, Protections, BreakNotices, FinishRanks, Payouts + offline ticks
    {
        rivals::PersistedWorld pw;
        pw.config.apply_preset(rivals::Preset::AllRivals);
        pw.rel_by_key[rivals::PersistedWorld::norm_pair("host", "s:g1")] = rivals::Relation::Ally;
        pw.inf_by_key["s:g1"] = {45, 3, rivals::Stage::Civ};
        pw.protections_by_key.push_back({"s:g1", 0xCAFEu, 120.5});
        pw.break_notices_by_key.push_back({"host", "s:g1", "host", 25.0});
        pw.finish_rank_by_key["s:g1"] = {rivals::Stage::Civ, 1};
        pw.payout_by_key["s:g1"] = {rivals::Stage::Tribe, 250};

        auto blob = pw.encode();
        rivals::PersistedWorld pw2;
        CHECK(pw2.decode(blob), "GD-17: extended PersistedWorld decodes cleanly");
        CHECK(pw2.inf_by_key["s:g1"].balance == 45 && pw2.inf_by_key["s:g1"].buys == 3 &&
                  pw2.inf_by_key["s:g1"].stage == rivals::Stage::Civ,
              "GD-17: Influence balance/buys/stage persisted");
        CHECK(pw2.protections_by_key.size() == 1 && pw2.protections_by_key[0].npc_id == 0xCAFEu &&
                  std::fabs(pw2.protections_by_key[0].remaining_secs - 120.5) < 0.2,
              "GD-17: protection persisted");
        CHECK(pw2.break_notices_by_key.size() == 1 && pw2.break_notices_by_key[0].initiator_key == "host" &&
                  std::fabs(pw2.break_notices_by_key[0].remaining_secs - 25.0) < 0.2,
              "GD-17: break notice persisted");
        CHECK(pw2.finish_rank_by_key["s:g1"].stage == rivals::Stage::Civ && pw2.finish_rank_by_key["s:g1"].rank == 1,
              "GD-17: #1 finish rank persisted");
        CHECK(pw2.payout_by_key["s:g1"].amount == 250 && pw2.payout_by_key["s:g1"].stage == rivals::Stage::Tribe,
              "GD-17: draft payout persisted");

        // Offline timer ticking while s:g1 is disconnected (only host is online)
        std::map<std::string, uint8_t> online = {{"host", 0}};
        CHECK(!pw2.tick_offline_timers(10.0, online), "GD-17: offline break notice ticks 25 -> 15");
        CHECK(pw2.break_notices_by_key.size() == 1 && std::fabs(pw2.break_notices_by_key[0].remaining_secs - 15.0) < 0.2,
              "GD-17: offline break notice remaining_secs decreased");
        CHECK(pw2.tick_offline_timers(20.0, online), "GD-17: offline break notice expires while player offline");
        CHECK(pw2.break_notices_by_key.empty() &&
                  pw2.rel_by_key[rivals::PersistedWorld::norm_pair("host", "s:g1")] == rivals::Relation::War,
              "GD-17: expired offline break notice transitions persisted relation to War");
        CHECK(pw2.tick_offline_timers(100.0, online) && pw2.protections_by_key.empty(),
              "GD-17: offline protection expires while owner offline");

        // adopt_key moves all GD-17 keyed maps
        pw2.adopt_key("s:g1", "s:g1_adopted");
        CHECK(pw2.inf_by_key.count("s:g1_adopted") && !pw2.inf_by_key.count("s:g1"), "GD-17: adopt_key moves inf");
        CHECK(pw2.finish_rank_by_key["s:g1_adopted"].rank == 1, "GD-17: adopt_key moves finish rank");
        CHECK(pw2.payout_by_key["s:g1_adopted"].amount == 250, "GD-17: adopt_key moves payout");
    }

    // GD-35: 60 s peace truce, 30 s decline cooldown, effective_allied_intel, victim immediate War, initiator cancel
    {
        rivals::Relations rel;
        rel.ally_break_grace_secs = 0.0;
        std::string ev;
        rel.set(0, 1, rivals::Relation::Ally);
        CHECK(rel.effective_allied_intel(0, 1), "GD-35: allied intel active when Ally");
        CHECK(rel.apply_action(0, 1, rivals::RelAction::BreakAlly, 100.0, &ev).empty(), "GD-35: 0 starts break");
        CHECK(!rel.effective_allied_intel(0, 1) && !rel.effective_allied_intel(1, 0),
              "GD-35: allied intel cut immediately on pending BreakAlly");
        // Initiator cancels break before expiry
        CHECK(rel.apply_action(0, 1, rivals::RelAction::ProposeAlly, 110.0, &ev).empty() && ev == "break_cancelled",
              "GD-35: initiator cancels own BreakAlly");
        CHECK(rel.effective_allied_intel(0, 1) && rel.find_break_notice(0, 1) == nullptr,
              "GD-35: cancelling break restores allied intel");
        // Start break again; betrayed victim (1) waives 60 s timer and immediately escalates to War
        CHECK(rel.apply_action(0, 1, rivals::RelAction::BreakAlly, 120.0, &ev).empty(), "GD-35: 0 starts break again");
        CHECK(!rel.apply_action(0, 1, rivals::RelAction::DeclareWar, 125.0, &ev).empty(),
              "GD-35: betrayer still cannot skip own 60 s break notice");
        CHECK(rel.apply_action(1, 0, rivals::RelAction::DeclareWar, 125.0, &ev).empty() && ev == "war" &&
                  rel.get(0, 1) == rivals::Relation::War,
              "GD-35: betrayed victim waives 60 s timer and escalates to War immediately");
        // Peace triggers 60 s truce blocking immediate DeclareWar
        CHECK(rel.apply_action(0, 1, rivals::RelAction::ProposePeace, 200.0, &ev).empty(), "GD-35: 0 proposes peace");
        CHECK(rel.apply_action(1, 0, rivals::RelAction::AcceptPeace, 201.0, &ev).empty() && ev == "peace",
              "GD-35: 1 accepts peace");
        CHECK(!rel.apply_action(0, 1, rivals::RelAction::DeclareWar, 230.0, &ev).empty(),
              "GD-35: DeclareWar blocked during 60 s post-peace truce");
        CHECK(rel.apply_action(0, 1, rivals::RelAction::DeclareWar, 261.0, &ev).empty() && ev == "war",
              "GD-35: DeclareWar allowed after 60 s post-peace truce");
        // Peace decline triggers 30 s per-target cooldown
        CHECK(rel.apply_action(0, 1, rivals::RelAction::ProposePeace, 270.0, &ev).empty(), "GD-35: propose peace");
        CHECK(rel.apply_action(1, 0, rivals::RelAction::DeclinePeace, 271.0, &ev).empty(), "GD-35: decline peace");
        CHECK(!rel.apply_action(0, 1, rivals::RelAction::ProposePeace, 290.0, &ev).empty(),
              "GD-35: re-propose peace blocked during 30 s cooldown");
        CHECK(rel.apply_action(0, 1, rivals::RelAction::ProposePeace, 301.0, &ev).empty(),
              "GD-35: re-propose peace allowed after 30 s cooldown");
    }

    // GD-41: Influence carryover cap (<= 50) and 60 s per-(actor, action, npc) cooldown
    {
        rivals::Influence inf;
        inf.earn(0, 200);
        inf.earn(1, 35);
        inf.reset_stage();
        CHECK(inf.balance[0] == rivals::kMaxInfluenceCarryover && inf.balance[0] == 50,
              "GD-41: Influence carryover capped at 50");
        CHECK(inf.balance[1] == 35, "GD-41: Influence below cap preserved");

        inf.earn(0, 100);
        CHECK(inf.spend_turn_against(0, 0x10u, 1, 500.0).empty(), "GD-41: 1st TurnAgainst succeeds");
        CHECK(!inf.spend_turn_against(0, 0x10u, 1, 530.0).empty(), "GD-41: repeat TurnAgainst on same NPC blocked (60 s CD)");
        CHECK(inf.spend_turn_against(0, 0x20u, 1, 530.0).empty(), "GD-41: TurnAgainst on different NPC allowed");
        CHECK(inf.spend_smooth_over(0, 0x10u, 530.0).empty(), "GD-41: SmoothOver has separate CD from TurnAgainst");
        CHECK(!inf.spend_smooth_over(0, 0x10u, 550.0).empty(), "GD-41: repeat SmoothOver on same NPC blocked (60 s CD)");
        CHECK(inf.spend_turn_against(0, 0x10u, 1, 560.0).empty(), "GD-41: TurnAgainst allowed after 60 s CD");
    }

    // GD-42: Creature->Tribe <= 150 Food, Tribe->Civ <= $4,000, Civ->Space <= $40,000
    {
        rivals::Draft dc;
        uint8_t ranks[4] = {1, 2, 3, 0};
        bool pres[4] = {true, true, true, true};
        std::vector<rivals::Draft::Item> items = {{1, 1, "A"}, {2, 1, "B"}, {3, 1, "C"}};
        CHECK(dc.start(rivals::Stage::Creature, 0, items, 3, ranks, pres, 10.0), "GD-42: Creature draft started");
        int32_t p = 0;
        CHECK(dc.pick(1, 1, &p).empty() && p == 100, "GD-42: Creature pick 1 pays 100 food");
        CHECK(dc.pick(2, 1, &p).empty() && p == 50, "GD-42: Creature pick 2 capped at 50 food (total 150)");
        CHECK(dc.pick(3, 1, &p).empty() && p == 0 && dc.winner_payout == 150,
              "GD-42: Creature->Tribe total payout <= 150 food");
        CHECK(rivals::draft_display_payout(rivals::Stage::Tribe, 400) == 4000, "GD-42: Tribe->Civ cap = $4,000");
        CHECK(rivals::draft_display_payout(rivals::Stage::Civ, 400) == 40000, "GD-42: Civ->Space cap = $40,000");
    }

    // GD-43: 4 prior stage wins (400) beats solo Core rush + 4x 2nd (390), and fair tie-break
    {
        rivals::Chronicle c;
        // P0 wins all 4 prior stages (400); P1 gets 4x 2nd (240) + Galaxy Core (150) = 390 -> P0 wins!
        for (int s = 0; s < 4; s++) {
            uint8_t rk[4] = {1, 2, 0, 0};
            c.award_stage_placements((rivals::Stage)s, rk);
        }
        c.add_points(1, rivals::Stage::Space, rivals::kPtsGalaxyCore, "galaxy core finale");
        CHECK(c.totals[0] == 400 && c.totals[1] == 390 && c.leader() == 0,
              "GD-43: 4 stage wins (400) beats solo Core rush + 4x 2nd (390)");

        // Equal totals: Core finisher wins tie-break
        rivals::Chronicle ct1;
        ct1.add_points(0, rivals::Stage::Cell, 150, "stage win");
        ct1.add_points(1, rivals::Stage::Space, 150, "galaxy core finale");
        CHECK(ct1.leader_id() == 1 && ct1.leader() == 1, "GD-43: Core finisher breaks equal-points tie");

        // Equal totals, no Core: more stage wins breaks tie
        rivals::Chronicle ct2;
        ct2.add_points(0, rivals::Stage::Cell, 60, "2nd place");
        ct2.add_points(0, rivals::Stage::Creature, 40, "war won");
        ct2.add_points(1, rivals::Stage::Cell, 100, "stage win");
        CHECK(ct2.leader_id() == 1 && ct2.leader() == 1, "GD-43: stage wins count breaks tie (never Host slot bias)");

        // Identical tie on all criteria -> shared tie (-1 / 255), NOT slot 0!
        rivals::Chronicle ct3;
        ct3.add_points(0, rivals::Stage::Cell, 100, "stage win");
        ct3.add_points(1, rivals::Stage::Creature, 100, "stage win");
        CHECK(ct3.leader_id() == -1 && ct3.leader() == 255, "GD-43: exact tie returns -1 / 255 instead of Host slot 0");
    }
}

static void test_bug2014_draft_clear_player_slot()
{
    printf("rivals: BUG-2014 clear_player_slot during active draft (non-winner ends draft, departed winner loses payout)\n");
    std::vector<rivals::Draft::Item> items = {
        {101, 1, "Spit"},
        {102, 1, "Wings"},
        {103, 2, "Horns"},
    };

    // Case 1: 2p active draft; sole non-winner (P1) leaves -> draft ends immediately.
    {
        rivals::State st;
        uint8_t ranks[4] = {1, 2, 0, 0};
        bool pres[4] = {true, true, false, false};
        CHECK(st.draft.start(rivals::Stage::Creature, 0, items, 3, ranks, pres, 100.0), "2p draft starts");
        CHECK(st.draft.pick(1, 101).empty() && st.draft.active && st.draft.players[1].picks_left == 2,
              "P1 takes 1 pick, 2 left");
        st.clear_player_slot(1);
        CHECK(st.draft.players[1].picks_left == 0 && st.draft.players[1].done && st.draft.players[1].picked.empty(),
              "departed non-winner P1 draft state cleared");
        CHECK(!st.draft.active && st.draft.remaining_secs == 0.0,
              "draft finishes immediately when last non-winner leaves");
    }

    // Case 2: 3p active draft; one non-winner leaves while another still picks -> stays active until last leaves.
    {
        rivals::State st;
        uint8_t ranks[4] = {1, 2, 0, 0};
        bool pres[4] = {true, true, true, false};
        CHECK(st.draft.start(rivals::Stage::Tribe, 0, items, 3, ranks, pres, 100.0), "3p draft starts");
        st.clear_player_slot(1);
        CHECK(st.draft.active && st.draft.players[1].done && !st.draft.players[2].done,
              "draft stays active while P2 still has picks");
        st.clear_player_slot(2);
        CHECK(!st.draft.active && st.draft.remaining_secs == 0.0,
              "draft ends when remaining picker P2 leaves");
    }

    // Case 3: Departed winner resets draft.winner = 255 so newcomer joining that slot never gets old/subsequent payout.
    {
        rivals::State st;
        uint8_t ranks[4] = {2, 1, 0, 0};
        bool pres[4] = {true, true, true, false};
        CHECK(st.draft.start(rivals::Stage::Tribe, 1, items, 2, ranks, pres, 200.0), "winner=1 draft starts");
        int32_t pay = 0;
        CHECK(st.draft.pick(0, 101, &pay).empty() && pay == 100 && st.draft.pending_payout[1] == 100,
              "P0 pick credits winner P1");
        st.clear_player_slot(1);
        CHECK(st.draft.winner == 255 && st.draft.pending_payout[1] == 0 &&
                  st.draft.pending_payout_stage[1] == rivals::Stage::None,
              "departed winner clears winner=255 and pending_payout[1]");
        CHECK(st.draft.active, "remaining pickers can still finish picking");
        // Subsequent picks after newcomer could reuse slot 1 MUST NOT write pending_payout[1]
        CHECK(st.draft.pick(2, 102, &pay).empty(), "P2 picks after winner left");
        CHECK(st.draft.pending_payout[1] == 0 && st.draft.take_pending_payout(1) == 0 &&
                  st.draft.take_pending_payout_for(rivals::Stage::Tribe, 1) == 0,
              "newcomer reusing departed winner slot 1 never inherits payout");
        CHECK(st.draft.skip(0).empty() && !st.draft.active, "draft finishes cleanly when remaining pickers finish");
    }
}

static void test_bug2020_2021_rivals_guards()
{
    printf("rivals: BUG-2020/2021 Stage::None race guard, BaseDistance persistence, Civ 20 s catch-up wrap-up & skip codec\n");

    // 1. BUG-2020: Stage::None (Galaxy Menu) is never a valid stage for Race Progress display
    CHECK(!rivals::valid_stage(rivals::Stage::None), "Stage::None is not a valid stage");
    CHECK(rivals::valid_stage(rivals::Stage::Cell) && rivals::valid_stage(rivals::Stage::Civ) &&
              rivals::valid_stage(rivals::Stage::Space),
          "playable stages are valid");

    // 2. BUG-2021: BaseDistance persists cleanly across PersistedWorld encode/decode for Near, Middle, Far
    for (rivals::BaseDistance bd : {rivals::BaseDistance::Near, rivals::BaseDistance::Middle, rivals::BaseDistance::Far}) {
        rivals::PersistedWorld pw;
        pw.config.apply_preset(rivals::Preset::AllRivals);
        pw.config.base_distance = bd;
        auto blob = pw.encode();
        rivals::PersistedWorld dec;
        CHECK(dec.decode(blob) && dec.config.base_distance == bd, "BaseDistance round-trips through PersistedWorld");
    }

    // 3. BUG-2021: Civ Rivals majority win (wcap >= need) wraps catch-up cleanly in 20 s instead of stalling 180-300 s
    {
        rivals::Race race;
        race.reset(rivals::Stage::Civ);
        race.players[0].present = race.players[1].present = true;
        rivals::PlayerProgress p0{};
        p0.player_id = 0;
        p0.present = true;
        p0.primary = 5.0f; // captured 5 non-capital cities
        p0.extra = 5.0f;   // need 5 (>50% of 9 contestable)
        race.set_progress(0, p0);
        const double configured_cu = 300.0;
        const int need = (int)std::lround(race.players[0].extra);
        const int wcap = (int)std::lround(race.players[0].primary);
        const double effective_cu = (race.stage == rivals::Stage::Civ && need >= 1 && wcap >= need && configured_cu > 20.0)
                                        ? 20.0
                                        : configured_cu;
        CHECK(std::fabs(effective_cu - 20.0) < 1e-6, "Civ majority win selects 20 s wrap-up catch-up");
        CHECK(race.report_complete(0, 2, effective_cu, 100.0) == 1 && race.catchup_active, "Civ winner #1 starts 20 s catch-up");
        CHECK(!race.tick(119.0) && std::fabs(race.catchup_remaining_secs - 1.0) < 1e-6, "1 s left at t=119");
        CHECK(race.tick(120.0) && !race.catchup_active && race.stage_finished, "Civ catch-up wraps up cleanly at 20 s");
    }

    // 4. BUG-2021: Skip catch-up wire sentinel (DraftReq{1, 0xFFFFFFFFu}) round-trips cleanly without wire break
    {
        wire::rivals::DraftReq req{1, 0xFFFFFFFFu}, out{};
        net::Writer w;
        req.write(w);
        net::Reader r(w.data.data(), w.data.size());
        CHECK(out.read(r) && r.left() == 0 && out.skip == 1 && out.item_id == 0xFFFFFFFFu,
              "DraftReq skip catch-up sentinel round-trips cleanly");
    }

    // 5. Audit 0.8.10: offline #1 finisher promotes remaining present finisher on race wrap-up
    {
        rivals::Race race;
        race.reset(rivals::Stage::Cell);
        CHECK(race.report_complete(1, 3, 60.0, 10.0) == 1 && race.winner == 1 && race.catchup_active,
              "player 1 finishes #1 and starts catch-up");
        CHECK(race.report_complete(2, 3, 60.0, 20.0) == 2 && race.winner == 1,
              "player 2 finishes #2");
        // Player 1 disconnects while player 0 and player 2 remain
        race.players[1].finish_rank = 0;
        race.finished_count = 1;
        CHECK(race.best_present_finisher() == 2, "best_present_finisher returns live #2");
        CHECK(race.tick(70.0) && race.stage_finished && race.winner == 2,
              "catch-up expiry promotes live #2 instead of leaving offline slot 1 as winner");
    }
}

static void test_gd67_handoff_import_paths()
{
    printf("rivals: GD-67 handoff import across Continue, Galaxy Menu load, direct-host, and existing rivals.state\n");
    using rivals::HandoffImportAction;
    using rivals::classify_handoff_import;

    // No pending handoff -> None regardless of store/record state
    CHECK(classify_handoff_import(false, false, false) == HandoffImportAction::None, "no handoff, store closed -> None");
    CHECK(classify_handoff_import(true, false, false) == HandoffImportAction::None, "no handoff, store open -> None");
    CHECK(classify_handoff_import(true, true, false) == HandoffImportAction::None, "no handoff, valid rec -> None");

    // 1. Continue (before store opens): defer until disk_load_if_opened() sees store open
    CHECK(classify_handoff_import(false, false, true) == HandoffImportAction::DeferUntilStoreOpen,
          "Continue before store opens defers until store open");
    CHECK(classify_handoff_import(false, true, true) == HandoffImportAction::DeferUntilStoreOpen,
          "store closed always defers regardless of has_valid_rec flag");
    // Once store opens without rivals.state -> ApplyNow
    CHECK(classify_handoff_import(true, false, true) == HandoffImportAction::ApplyNow,
          "store opened with no rivals.state applies handoff");

    // 2. Galaxy Menu load (store already open after SuppressTogetherSave / ApplyLobbyConfig) and
    // 3. Direct-host from already-open slot (g_store_serial already latched, no rivals.state) -> ApplyNow immediately
    CHECK(classify_handoff_import(true, false, true) == HandoffImportAction::ApplyNow,
          "Galaxy Menu load / direct-host on open store without rivals.state applies immediately");

    // 4. Non-overwrite: store open with valid rivals.state -> DiscardExistingRecord
    CHECK(classify_handoff_import(true, true, true) == HandoffImportAction::DiscardExistingRecord,
          "existing rivals.state on disk discards stale sidecar handoff");

    // 5. Handoff blob round-trip & key adoption for Galaxy Menu / direct-host restore
    rivals::PersistedWorld pw;
    pw.config.apply_preset(rivals::Preset::AllRivals);
    pw.config.base_distance = rivals::BaseDistance::Far;
    pw.chronicle_by_key["host"] = 100;
    pw.chronicle_by_key["name:Alice"] = 60;
    pw.rel_by_key[rivals::PersistedWorld::norm_pair("host", "name:Alice")] = rivals::Relation::War;
    pw.history.push_back({rivals::Stage::Cell, 1, 60, "2nd place", "name:Alice"});
    auto blob = pw.encode();
    rivals::PersistedWorld decoded;
    CHECK(decoded.decode(blob), "GD-67 handoff blob decodes cleanly");
    decoded.adopt_key("name:Alice", "s:123456");
    CHECK(decoded.chronicle_by_key["s:123456"] == 60 && !decoded.chronicle_by_key.count("name:Alice"),
          "GD-67 handoff adopts name: fallback key to live store key");
    CHECK(decoded.rel_by_key[rivals::PersistedWorld::norm_pair("host", "s:123456")] == rivals::Relation::War,
          "GD-67 handoff preserves War relation across adoption");
    CHECK(decoded.config.base_distance == rivals::BaseDistance::Far && decoded.config.preset() == rivals::Preset::AllRivals,
          "GD-67 handoff preserves Rivals config and base distance");

    // 6. Offline-open -> do_host() transition on already-open store (g_store_serial == store::serial())
    using rivals::should_apply_persisted_on_host_start;
    CHECK(!should_apply_persisted_on_host_start(false, false, 1, 1, false, false),
          "offline: not host -> does not apply");
    CHECK(!should_apply_persisted_on_host_start(true, true, 1, 1, false, false),
          "already host -> does not re-apply");
    CHECK(!should_apply_persisted_on_host_start(true, false, 0, 0, false, false),
          "store closed (serial=0) -> does not apply");
    CHECK(!should_apply_persisted_on_host_start(true, false, 2, 1, false, false),
          "serial mismatch (disk_load_if_opened will handle) -> does not apply");
    CHECK(!should_apply_persisted_on_host_start(true, false, 1, 1, true, false),
          "Together save suppressed -> does not apply");
    CHECK(!should_apply_persisted_on_host_start(true, false, 1, 1, false, true),
          "already applied while host -> does not double-apply");
    CHECK(should_apply_persisted_on_host_start(true, false, 1, 1, false, false),
          "offline-loaded store -> do_host() triggers persisted apply before sync_persisted_from_state");

    // Verify full offline-load -> host-start adoption sequence preserves Chronicle, Influence, and Draft payout
    rivals::PersistedWorld offline_pw;
    offline_pw.config.apply_preset(rivals::Preset::AllRivals);
    offline_pw.chronicle_by_key["name:Alice"] = 160;
    offline_pw.inf_by_key["name:Alice"] = {45, 2, rivals::Stage::Tribe};
    offline_pw.payout_by_key["name:Alice"] = {rivals::Stage::Creature, 150};
    offline_pw.history.push_back({rivals::Stage::Creature, 1, 100, "stage win", "name:Alice"});

    rivals::State live;
    bool was_host = false, host_applied = false, suppressed = false;
    uint32_t tracked_serial = 7, live_serial = 7;
    // Step A: offline open leaves live Host slot at 0
    CHECK(live.chronicle.totals[0] == 0 && live.inf.balance[0] == 0 && live.draft.pending_payout[0] == 0,
          "offline open leaves live state unapplied");
    // Step B: do_host() transitions !was_host -> now_host before first disk_save() / sync_persisted_from_state()
    bool trigger = should_apply_persisted_on_host_start(true, was_host, live_serial, tracked_serial, suppressed,
                                                        host_applied);
    CHECK(trigger, "host transition detected on already-open store");
    if (trigger) {
        live.chronicle.history = offline_pw.history;
        offline_pw.adopt_key("name:Alice", "host", &live.chronicle);
        live.chronicle.totals[0] = offline_pw.chronicle_by_key["host"];
        live.inf.balance[0] = offline_pw.inf_by_key["host"].balance;
        live.inf.buys[0] = offline_pw.inf_by_key["host"].buys;
        live.draft.pending_payout[0] = offline_pw.payout_by_key["host"].amount;
        live.draft.pending_payout_stage[0] = offline_pw.payout_by_key["host"].stage;
        rivals::PersistedWorld::remap_history_ids(live.chronicle.history, {{"host", 0}});
        host_applied = true;
    }
    was_host = true;
    CHECK(live.chronicle.totals[0] == 160 && live.inf.balance[0] == 45 && live.inf.buys[0] == 2 &&
              live.draft.pending_payout[0] == 150 && live.chronicle.history[0].player_id == 0,
          "host start adopts name:Alice -> host Chronicle/Influence/Payout before sync_persisted_from_state");
    // Subsequent tick / disk_save does not re-trigger
    CHECK(!should_apply_persisted_on_host_start(true, was_host, live_serial, tracked_serial, suppressed, host_applied),
          "post-apply tick/disk_save does not re-trigger");
}

static void test_pass3_cc25_cc26_cc27()
{
    using namespace rivals;
    // CC-25: catch-up skip unanimity helper after remaining player finishes or disconnects
    {
        Race r;
        r.reset(Stage::Creature);
        r.players[0].present = true;
        r.players[1].present = true;
        r.players[2].present = true;
        r.players[0].finish_rank = 1;
        r.winner = 0;
        r.rank1_claimed = true;
        r.finished_count = 1;
        r.catchup_active = true;
        bool sk[kMaxPlayers] = {};
        sk[1] = true; // P1 skipped; P2 still racing
        CHECK(!all_remaining_catchup_skipped(r, sk), "CC-25: P2 still racing prevents skip end");
        r.players[2].finish_rank = 2; // P2 finishes -> only P1 remains unfinished and skipped!
        r.finished_count = 2;
        CHECK(all_remaining_catchup_skipped(r, sk), "CC-25: remaining unfinished players all skipped after P2 finishes");
        r.players[2].finish_rank = 0;
        r.players[2].present = false; // or P2 disconnects -> only P1 remains unfinished and skipped!
        CHECK(all_remaining_catchup_skipped(r, sk), "CC-25: remaining unfinished players all skipped after P2 disconnects");
        r.players[0].present = false; // zero present finishers -> must NOT declare stage complete
        CHECK(!all_remaining_catchup_skipped(r, sk), "CC-25: zero present finishers refuses skip end");
    }
    // CC-26: reconcile_persisted_race_state sets stage_finished = true on reload when all present players finished
    {
        Race r;
        r.reset(Stage::Creature);
        r.players[0].present = true;
        r.players[1].present = true;
        r.players[0].finish_rank = 1;
        r.players[1].finish_rank = 2;
        r.rank1_claimed = true;
        r.winner = 0;
        r.finished_count = 2;
        r.catchup_active = true;
        reconcile_persisted_race_state(r, 2, 180.0, 50.0);
        CHECK(r.stage_finished && !r.catchup_active && r.winner == 0,
              "CC-26: finished reload sets stage_finished=true and clears catchup");

        Race r2;
        r2.reset(Stage::Creature);
        r2.players[0].present = true;
        r2.players[1].present = true;
        r2.players[0].finish_rank = 1;
        r2.rank1_claimed = true;
        r2.winner = 0;
        r2.finished_count = 1;
        reconcile_persisted_race_state(r2, 2, 180.0, 50.0);
        CHECK(!r2.stage_finished && r2.catchup_active && r2.catchup_ends_at == 230.0,
              "CC-26: partial reload opens catchup when unfinished player remains");
    }
    // CC-27: Chronicle explicit stage_wins/core_finisher survive >32 history eviction, clear_player_slot isolates
    // slot reuse, and PersistedWorld round-trips swin/core & departed player_id=255
    {
        State st;
        st.reset_all();
        st.chronicle.add_points(0, Stage::Cell, kPtsStageWin, "stage win");     // 100 pts, 1 win
        st.chronicle.add_points(1, Stage::Cell, kPtsNpcFaction, "species ally"); // 15 pts, 0 wins
        // Push 40 more entries (> kMaxChronicleHistory=32) so P0's "stage win" is evicted from history, while tying totals
        for (int i = 0; i < 40; i++) {
            st.chronicle.add_points(0, Stage::Creature, 1, "minor");
            st.chronicle.add_points(1, Stage::Creature, 1, "minor");
        }
        st.chronicle.add_points(1, Stage::Creature, 85, "bonus"); // ties totals at 140 vs 140
        CHECK(st.chronicle.totals[0] == st.chronicle.totals[1] && st.chronicle.totals[0] == 140,
              "CC-27: totals tied after >32 entries");
        CHECK(st.chronicle.stage_wins[0] == 1 && st.chronicle.stage_wins[1] == 0,
              "CC-27: explicit stage_wins survives 32-entry FIFO eviction");
        CHECK(st.chronicle.leader_id() == 0, "CC-27: leader_id tie-breaks using explicit stage_wins");

        // Galaxy Core finisher also survives eviction
        st.chronicle.add_points(1, Stage::Space, 50, "Galaxy Core");
        st.chronicle.add_points(0, Stage::Space, 50, "alliance");
        for (int i = 0; i < 35; i++)
            st.chronicle.add_points(0, Stage::Space, 1, "tick");
        st.chronicle.add_points(1, Stage::Space, 35, "catch");
        CHECK(st.chronicle.totals[0] == st.chronicle.totals[1], "CC-27: core tie");
        CHECK(st.chronicle.core_finisher[1] && st.chronicle.leader_id() == 1,
              "CC-27: explicit core_finisher survives 32-entry eviction");

        // clear_player_slot clears tie-break counters & invalidates history player_id=255 while preserving player_key
        st.chronicle.history.back().player_id = 1;
        st.chronicle.history.back().player_key = "k:alice";
        st.clear_player_slot(1);
        CHECK(st.chronicle.totals[1] == 0 && st.chronicle.stage_wins[1] == 0 && !st.chronicle.core_finisher[1],
              "CC-27: clear_player_slot wipes totals, stage_wins, core_finisher");
        bool any_slot1 = false, saw_alice_255 = false;
        for (const auto& e : st.chronicle.history) {
            if (e.player_id == 1)
                any_slot1 = true;
            if (e.player_key == "k:alice" && e.player_id == 255)
                saw_alice_255 = true;
        }
        CHECK(!any_slot1 && saw_alice_255, "CC-27: clear_player_slot sets player_id=255 preserving player_key");

        // PersistedWorld encode/decode round-trip + adopt_key + remap_history_ids
        PersistedWorld pw;
        pw.config.stages[0] = StageMode::Rivals;
        pw.chronicle_by_key["k:alice"] = 190;
        pw.stage_wins_by_key["k:alice"] = 2;
        pw.core_finisher_by_key["k:alice"] = true;
        Chronicle::Entry he{Stage::Space, 255, 50, "Galaxy Core", "k:alice"};
        pw.history.push_back(he);
        auto blob = pw.encode();
        PersistedWorld dec;
        CHECK(dec.decode(blob), "CC-27: PersistedWorld decode succeeds");
        CHECK(dec.stage_wins_by_key["k:alice"] == 2 && dec.core_finisher_by_key["k:alice"],
              "CC-27: swin/core round-trip cleanly");
        CHECK(dec.history.size() == 1 && dec.history[0].player_id == 255 && dec.history[0].player_key == "k:alice",
              "CC-27: hisk pid=255 round-trips cleanly");
        dec.adopt_key("k:alice", "s:alice");
        CHECK(dec.stage_wins_by_key["s:alice"] == 2 && dec.core_finisher_by_key["s:alice"] &&
                  dec.history[0].player_key == "s:alice",
              "CC-27: adopt_key moves swin/core/history");
        std::map<std::string, uint8_t> k2i{{"s:alice", 2}};
        PersistedWorld::remap_history_ids(dec.history, k2i);
        CHECK(dec.history[0].player_id == 2, "CC-27: remap_history_ids restores returning player from 255 -> 2");
    }
}

static void test_sga03_space_rivals_kscenario_preservation()
{
    printf("rivals: SGA-03 Space stage preserved across Galactic Adventures (kScenario)\n");
    using namespace rivals;
    constexpr uint32_t kMenu = 0x2CCD1D2u;
    Stage last = Stage::None;
    bool space_rivals_flag = false;

    auto on_stage = [&](uint32_t to_mode, bool space_open) {
        Stage to_s = stage_from_mode(to_mode);
        if (valid_stage(to_s)) {
            last = to_s;
            if (to_s == Stage::Space)
                space_rivals_flag = true;
            else
                space_rivals_flag = false;
        } else if (!spacerivals::mode_preserves_rivals_stage(to_mode, last, space_open)) {
            last = Stage::None;
            space_rivals_flag = false;
        } else if (to_mode == spacerivals::kModeScenario && space_open) {
            last = Stage::Space;
        }
    };
    auto sync_space = [&](uint32_t mode, bool space_open) {
        if (spacerivals::resolve_rivals_stage(mode, last, space_open) != Stage::Space) {
            space_rivals_flag = false;
            return false;
        }
        return true;
    };

    // Enter Space Rivals
    on_stage(kModeSpace, true);
    CHECK(last == Stage::Space && space_rivals_flag, "SGA-03: Space Rivals active");

    // Enter Galactic Adventure from Space (kSpace -> kLoad -> kScenario)
    on_stage(spacerivals::kModeLoad, false);
    CHECK(last == Stage::Space && space_rivals_flag, "SGA-03: kLoad preserves Space Rivals");
    on_stage(spacerivals::kModeScenario, true);
    CHECK(last == Stage::Space && space_rivals_flag, "SGA-03: kScenario preserves Space Rivals");

    // Mid-GA sync_space_rivalry() (e.g. Guest relation request / break expiry / K_SNAPSHOT) must NOT clear rivals()
    CHECK(sync_space(spacerivals::kModeScenario, true), "SGA-03: current_stage() stays Space during GA (space_open=true)");
    CHECK(space_rivals_flag, "SGA-03: spaceext::rivals() remains true during GA");
    // Even if space_open transiently dropped across kLoad before kScenario, last==Stage::Space still preserves it
    CHECK(sync_space(spacerivals::kModeScenario, false), "SGA-03: current_stage() stays Space during GA (space_open=false)");
    CHECK(space_rivals_flag, "SGA-03: spaceext::rivals() stays true without re-split on return");

    // Return to Space via kLoad -> kSpace: flag never dropped so switched_mode is false (no treasury re-split!)
    on_stage(spacerivals::kModeLoad, false);
    CHECK(space_rivals_flag, "SGA-03: return kLoad keeps spaceext::rivals() true");
    bool switched_on_return = !space_rivals_flag;
    on_stage(kModeSpace, true);
    CHECK(!switched_on_return && space_rivals_flag, "SGA-03: returning from GA does not re-trigger A_RIVALS split");

    // Leaving to Main Menu MUST clear Space Rivals and entering GA from Main Menu must NOT restore Space
    on_stage(kMenu, false);
    CHECK(last == Stage::None && !space_rivals_flag, "SGA-03: Main Menu clears Space Rivals");
    on_stage(spacerivals::kModeScenario, false);
    CHECK(last == Stage::None && !space_rivals_flag, "SGA-03: GA from Main Menu stays Stage::None");
    CHECK(!sync_space(spacerivals::kModeScenario, false), "SGA-03: GA from Main Menu is not Space");

    // Hot-reload inside GA launched from Space (last==None, space_open==true) recovers Stage::Space
    Stage hot = Stage::None;
    CHECK(spacerivals::resolve_rivals_stage(spacerivals::kModeScenario, hot, true) == Stage::Space &&
              hot == Stage::Space,
          "SGA-03: space_open recovers Stage::Space in kScenario");

    // Non-Space stage entering kScenario does not preserve Civ
    Stage civ_stage = Stage::Civ;
    CHECK(!spacerivals::mode_preserves_rivals_stage(spacerivals::kModeScenario, civ_stage, false),
          "SGA-03: non-Space stage is not preserved by kScenario");
    CHECK(spacerivals::resolve_rivals_stage(spacerivals::kModeScenario, civ_stage, false) == Stage::None &&
              civ_stage == Stage::None,
          "SGA-03: non-Space resolve_rivals_stage clears to None on kScenario");
}

static void test_legacy_space_rivals_reload_resume()
{
    printf("rivals: legacy space.rivals reload resume vs explicit Together preset\n");

    // Default untouched AllTogether lobby with no rivals.state record must NOT block legacy space.rivals
    // resume or wipe resumed legacy Space Rivals on player join / stage return.
    CHECK(!rivals::is_space_explicitly_together(true, false, false, false),
          "untouched default config does not block legacy space.rivals resume");
    CHECK(!rivals::should_sync_space_rivalry(true, false, false, false),
          "untouched default config does not push Together over legacy space.rivals");

    // Explicit Host Together choice blocks legacy resume and pushes Together.
    CHECK(rivals::is_space_explicitly_together(true, false, true, false),
          "explicit Together preset/toggle blocks legacy space.rivals resume");
    CHECK(rivals::should_sync_space_rivalry(true, false, true, false),
          "explicit Together preset/toggle pushes Together to space_rivalry");

    // Persisted rivals.state record with Space=Together blocks legacy resume and pushes Together.
    CHECK(rivals::is_space_explicitly_together(true, false, false, true),
          "persisted rivals.state with Space=Together blocks legacy space.rivals resume");
    CHECK(rivals::should_sync_space_rivalry(true, false, false, true),
          "persisted rivals.state with Space=Together pushes Together to space_rivalry");

    // Unified Space Rivals active: never blocks resume and always syncs Rivals to space_rivalry.
    CHECK(!rivals::is_space_explicitly_together(true, true, false, true),
          "active Space Rivals is not explicitly Together");
    CHECK(!rivals::is_space_explicitly_together(true, true, true, false),
          "active Space Rivals overrides stale explicit_together");
    CHECK(rivals::should_sync_space_rivalry(true, true, false, false),
          "active Space Rivals syncs to space_rivalry");

    // rivals.core disabled: never blocks resume and never syncs.
    CHECK(!rivals::is_space_explicitly_together(false, false, true, true),
          "disabled rivals.core never blocks legacy space.rivals resume");
    CHECK(!rivals::should_sync_space_rivalry(false, true, false, false),
          "disabled rivals.core never syncs to space_rivalry");
}

static void test_handoff_names_and_unconfirmed_legacy_history()
{
    using namespace rivals;
    const std::string spaced = PersistedWorld::handoff_name_key("Ann A");
    const std::string compact = PersistedWorld::handoff_name_key("AnnA");
    CHECK(!spaced.empty() && spaced != compact, "spaces distinguish handoff owners");

    PersistedWorld saved, loaded;
    saved.chronicle_by_key[spaced] = 100;
    saved.chronicle_by_key[compact] = 150;
    saved.history.push_back({Stage::Cell, 1, 100, "stage win", spaced});
    saved.history.push_back({Stage::Space, 2, 150, "Galaxy Core", compact});
    // Names may fill the 24 code point limit with four-byte UTF-8 characters.
    std::string prefix;
    for (int i = 0; i < 23; ++i)
        prefix += "\U0001F30D";
    const auto key1 = PersistedWorld::handoff_name_key(prefix + "\U0001F30E");
    const auto key2 = PersistedWorld::handoff_name_key(prefix + "\U0001F30F");
    saved.stage_wins_by_key[key1] = 2;
    saved.core_finisher_by_key[key2] = true;
    saved.break_notices_by_key.push_back({key1, key2, key2, 3.0});
    CHECK(loaded.decode(saved.encode()), "exact name snapshot decodes");
    Chronicle live;
    live.history = loaded.history;
    loaded.adopt_handoff_names({{"AnnA", "s:b"}, {"Ann A", "s:a"}, {prefix + "\U0001F30E", "s:c"},
                                {prefix + "\U0001F30F", "s:d"}}, live);
    CHECK(loaded.chronicle_by_key["s:a"] == 100 && loaded.chronicle_by_key["s:b"] == 150,
          "handoff restores distinct owners even in reverse join order");
    CHECK(loaded.stage_wins_by_key["s:c"] == 2 && loaded.core_finisher_by_key["s:d"] &&
              loaded.break_notices_by_key.size() == 1 && loaded.break_notices_by_key[0].initiator_key == "s:d",
          "long UTF-8 names survive all three break notice fields and counters");
    PersistedWorld::remap_history_ids(live.history, {{"s:a", 2}, {"s:b", 1}});
    CHECK(live.history.size() == 2 && live.history[0].player_id == 2 && live.history[1].player_id == 1,
          "history follows exact owners after slot swap");

    PersistedWorld legacy;
    legacy.chronicle_by_key["name:Alice"] = 35;
    legacy.chronicle_by_key["name:AnnA"] = 60;
    legacy.stage_wins_by_key["name:AnnA"] = 1;
    legacy.history.push_back({Stage::Cell, 255, 60, "stage win", "name:AnnA"});
    live.history = legacy.history;
    legacy.adopt_handoff_names({{"AnnA", "s:b"}}, live);
    CHECK(!legacy.chronicle_by_key.count("s:b") && !legacy.stage_wins_by_key.count("s:b") &&
              live.history[0].player_key == "name:AnnA",
          "joining first cannot claim a victory saved for a spaced legacy name");
    const std::string exact = "abcdefghijklmnopqrstuvwx";
    legacy.chronicle_by_key["name:" + exact] = 42;
    legacy.adopt_handoff_names({{"Ann A", "s:a"}, {"AnnA", "s:b"}, {"Alice", "host"}, {exact, "s:c"}}, live);
    CHECK(legacy.chronicle_by_key.count("name:AnnA") && legacy.stage_wins_by_key["name:AnnA"] == 1 &&
              !legacy.chronicle_by_key.count("s:a") && !legacy.chronicle_by_key.count("s:b") &&
              legacy.history[0].player_key == "name:AnnA",
          "a later join leaves ambiguous legacy credit available for explicit adoption");
    CHECK(!legacy.chronicle_by_key.count("host") && legacy.chronicle_by_key["s:c"] == 42,
          "only a full-length ASCII name rules out a discarded character");
    legacy.adopt_key("name:Alice", "host", &live);
    CHECK(legacy.chronicle_by_key["host"] == 35, "explicit legacy adoption still works");
    const std::string blob = "cfg 1 1 1 1 1 300 3 1\nhis 0 1 100 stage win\nhis 4 1 150 Galaxy Core\n";
    CHECK(legacy.decode({blob.begin(), blob.end()}) && legacy.history.size() == 2 &&
              legacy.history[0].player_id == 255 && legacy.history[1].player_id == 255,
          "old slot-only history is detached at decode before any store sync");
    live.history = legacy.history;
    PersistedWorld::remap_history_ids(live.history, {{"host", 0}, {"s:new", 1}});
    live.totals[0] = live.totals[1] = 100;
    CHECK(live.leader_id() == -1, "legacy wins and core credit do not break a tie for the new occupant");
}

// Exercise production mods/coop/rivals.cpp campaign-switch persistence, relations, Influence, and draft paths.
namespace rivals_world_switch_harness {
namespace modes {
constexpr uint32_t kCreature = 0x1654C01, kTribe = 0x1654C02, kCiv = 0x1654C04, kEdit = 0x1654C06, kLoad = 0x1654C08,
                   kScenario = 0x1654C10, kEditor = 0x00DBDBA1, kMenu = 0x2CCD1D2;
static uint32_t g_world_crc = 1;
static uint32_t current_world() { return g_world_crc; }
} // namespace modes
namespace spaceext {
static bool g_space_open = false;
static bool space_open() { return g_space_open; }
static void set_rivals(bool) {}
} // namespace spaceext
namespace store {
static pstore::Store g_mem;
static bool g_open = true;
static uint32_t g_serial = 1;
static bool g_key_of_enabled = true;
static pstore::Store* world() { return g_open ? &g_mem : nullptr; }
static uint32_t serial() { return g_serial; }
static std::string key_of(uint8_t id)
{
    if (!g_key_of_enabled)
        return "";
    if (id == 0)
        return "host";
    if (id == 1)
        return "s:0000000000000001";
    if (id == 2)
        return "s:0000000000000002";
    if (id == 3)
        return "s:0000000000000003";
    return "";
}
static void mark_owners(pstore::Store&, const char*, const std::vector<std::string>&, int64_t) {}
} // namespace store

namespace rivals {
using ::rivals::all_remaining_catchup_skipped;
using ::rivals::BaseDistance;
using ::rivals::BreakNotice;
using ::rivals::cap_civ_majority_catchup;
using ::rivals::Chronicle;
using ::rivals::civ_player_has_majority;
using ::rivals::classify_handoff_import;
using ::rivals::classify_world_open;
using ::rivals::Config;
using ::rivals::Draft;
using ::rivals::HandoffImportAction;
using ::rivals::Influence;
using ::rivals::kMaxBreakNotices;
using ::rivals::kMaxInfluenceCarryover;
using ::rivals::kMaxPlayers;
using ::rivals::kMaxProtections;
using ::rivals::kPtsSecond;
using ::rivals::kPtsStageWin;
using ::rivals::kPtsThird;
using ::rivals::mask_rival_progress_secondary;
using ::rivals::PersistedWorld;
using ::rivals::PlayerProgress;
using ::rivals::Preset;
using ::rivals::preset_name;
using ::rivals::Race;
using ::rivals::reconcile_persisted_race_state;
using ::rivals::RelAction;
using ::rivals::Relation;
using ::rivals::Relations;
using ::rivals::should_apply_persisted_on_host_start;
using ::rivals::should_show_protection_timer;
using ::rivals::Stage;
using ::rivals::stage_from_mode;
using ::rivals::State;
using ::rivals::valid_player;
using ::rivals::valid_stage;
using ::rivals::WorldOpenAction;

struct FakePlayer {
    uint8_t id = 0;
    std::string name;
};
struct FakeSession {
    std::vector<FakePlayer> roster{{0, "Host"}, {1, "Guest"}};
    const std::vector<FakePlayer>& players() const { return roster; }
};
static FakeSession g_sess;
static uint32_t g_mode = modes::kTribe;
struct FakeCtx {
    FakeSession* sess = &g_sess;
    uint32_t (*mode)() = []() { return g_mode; };
};
static FakeCtx C;
struct FakeHost {
    void log(void*, int, const char*, ...) {}
};
static FakeHost g_host_obj, *H = &g_host_obj;
static void* M = nullptr;
enum { SK_INFO };
static bool g_rivals_core_fix = true;
static bool g_protect_together_fix = true;
static bool g_is_host = true;
static double g_clock_now = 100.0;
static Stage g_cur_stage = Stage::Tribe;

static bool is_host() { return g_is_host; }
static bool connected() { return true; }
static double now_s() { return g_clock_now; }
static uint8_t my_id() { return 0; }
static std::string name_of(uint8_t id)
{
    for (const auto& p : g_sess.roster)
        if (p.id == id && !p.name.empty())
            return p.name;
    return "P" + std::to_string(id);
}
static Stage current_stage() { return g_cur_stage; }
static void sync_space_rivalry() {}
static int g_race_end_calls = 0;
static uint8_t g_last_race_end_winner = 255;
struct FakeStageHooks {
    void (*on_stage_race_end)(uint8_t) = nullptr;
};
static FakeStageHooks g_stage_hook_stub{[](uint8_t w) {
    g_race_end_calls++;
    g_last_race_end_winner = w;
}};
static FakeStageHooks* active_stage_hooks(Stage) { return &g_stage_hook_stub; }
static std::string render_rivals_event(uint8_t, uint8_t, uint8_t, uint8_t, int32_t, const std::string&) { return ""; }
static void emit_notice(const std::string&) {}
static void send_event_to_guests(uint8_t, uint8_t, uint8_t, int32_t, const std::string&) {}
static void host_broadcast(bool bump_rev = true, int only_peer = -1);

namespace wire::rivals {
using ::wire::rivals::E_DRAFT;
using ::wire::rivals::E_RACE;
using ::wire::rivals::Snapshot;
} // namespace wire::rivals

#define RIVALS_WORLD_SWITCH_TEST_ONLY
#include "rivals.cpp"
#undef RIVALS_WORLD_SWITCH_TEST_ONLY

static void host_broadcast(bool bump_rev, int)
{
    if (bump_rev)
        g_state.rev++;
    sync_persisted_from_state();
}

static void reset_harness()
{
    g_state.reset_all();
    g_lobby_config = Config{};
    g_lobby_config.apply_preset(Preset::AllRivals);
    g_state.config = g_lobby_config;
    g_lobby_dist_edited = false;
    for (int i = 0; i < kMaxPlayers; i++) {
        g_catchup_skipped[i] = false;
        g_slot_keys[i].clear();
    }
    g_together_save_suppressed = false;
    g_space_explicit_together = false;
    g_persisted = PersistedWorld{};
    g_persisted_world.clear();
    g_store_serial = 0;
    g_pending_handoff = PersistedWorld{};
    g_has_pending_handoff = false;
    g_was_host = true;
    g_host_persisted_applied = false;
    g_stage_rewarded_keys.clear();
    g_race_world = 1;
    g_race_store_world.clear();
    g_last_active_stage = Stage::Tribe;
    g_fast_timers = false;
    g_fast_catchup_secs = 0.0;
    g_sess.roster = {{0, "Host"}, {1, "Guest"}};
    g_mode = modes::kTribe;
    g_cur_stage = Stage::Tribe;
    g_clock_now = 100.0;
    g_is_host = true;
    modes::g_world_crc = 1;
    spaceext::g_space_open = false;
    store::g_mem = pstore::Store{};
    store::g_open = true;
    store::g_serial = 1;
    store::g_key_of_enabled = true;
    g_race_end_calls = 0;
    g_last_race_end_winner = 255;
}
} // namespace rivals
} // namespace rivals_world_switch_harness

static void test_bug2186_campaign_switch_influence_and_draft()
{
    printf("rivals: BUG-2186 retire Influence and pending draft rewards on campaign switch while preserving same-campaign continuity\n");
    using namespace rivals_world_switch_harness;
    using namespace rivals_world_switch_harness::rivals;

    auto setup_campaign_A_with_rewards = [&] {
        reset_harness();
        g_mode = modes::kCreature;
        g_cur_stage = Stage::Creature;
        modes::g_world_crc = 0x1111u;
        g_race_world = 0x1111u;
        g_race_store_world = g_persisted_world = "game1/alpha.spo";
        g_store_serial = 1;
        g_state.race.reset(Stage::Creature);
        g_state.race.players[0].present = g_state.race.players[1].present = true;
        g_state.inf.earn(0, 75);
        const uint8_t ranks[kMaxPlayers] = {1, 2, 0, 0};
        const bool present[kMaxPlayers] = {true, true, false, false};
        CHECK(g_state.draft.start(Stage::Creature, 0, {{1, 1, "Part"}}, 1, ranks, present, g_clock_now),
              "BUG-2186: Creature draft starts in A");
        CHECK(g_state.draft.pick(1, 1).empty(), "BUG-2186: draft pick finishes in A");
        CHECK(g_state.inf.balance[0] == 75 && g_state.draft.pending_payout[0] == 100 &&
                  g_state.draft.pending_payout_stage[0] == Stage::Creature,
              "BUG-2186: A holds 75 Influence and 100 pending Creature payout");
    };

    // 1. Regression: Open EMPTY Campaign B -> A's Influence (75->50) and pending payout (100) MUST NOT leak live or on save/reparse!
    setup_campaign_A_with_rewards();
    store::g_mem.reset("game2/empty_b.spo");
    store::g_serial = 2;
    modes::g_world_crc = 0x2222u;
    g_mode = modes::kTribe;
    g_cur_stage = Stage::Tribe;
    disk_load_if_opened();
    CHECK(g_race_store_world == "game2/empty_b.spo", "BUG-2186: empty B opened");
    CHECK(g_state.inf.balance[0] == 0, "BUG-2186: empty B has 0 live Influence");
    CHECK(g_state.draft.pending_payout[0] == 0 && g_state.draft.pending_payout_stage[0] == Stage::None,
          "BUG-2186: empty B has 0 live pending payout");
    CHECK(g_persisted.inf_by_key.empty() && g_persisted.payout_by_key.empty(),
          "BUG-2186: empty B persisted snapshot has no Influence or payout from A");
    CHECK(g_state.draft.take_pending_payout_for(Stage::Creature, 0) == 0 &&
              g_state.draft.take_pending_payout_for(Stage::Tribe, 0) == 0,
          "BUG-2186: empty B claims 0 for both Creature and Tribe");
    disk_save(store::g_mem, 200);
    pstore::Store reparsed_empty;
    CHECK(reparsed_empty.parse(store::g_mem.text(), "game2/empty_b.spo") == pstore::Parsed::Ok,
          "BUG-2186: empty B reparses cleanly");
    if (const pstore::Record* r = reparsed_empty.get_world(kStoreFeature)) {
        PersistedWorld dec;
        CHECK(dec.decode(r->data) && dec.inf_by_key.empty() && dec.payout_by_key.empty(),
              "BUG-2186: reparsed empty B rivals.state has zero Influence and payout");
    }

    // 2. Regression: Open SAVED Campaign B with its OWN Influence (25) and pending payout (60, Stage::Tribe)!
    setup_campaign_A_with_rewards();
    PersistedWorld saved_b;
    saved_b.config = g_lobby_config;
    saved_b.inf_by_key["host"] = {25, 1, Stage::Tribe};
    saved_b.payout_by_key["host"] = {Stage::Tribe, 60};
    store::g_mem.reset("game2/saved_b.spo");
    CHECK(store::g_mem.put_world(kStoreFeature, kStoreVer, saved_b.encode()), "BUG-2186: seed saved B");
    store::g_serial = 2;
    modes::g_world_crc = 0x3333u;
    g_mode = modes::kTribe;
    g_cur_stage = Stage::Tribe;
    disk_load_if_opened();
    CHECK(g_state.inf.balance[0] == 25 && g_state.inf.buys[0] == 1,
          "BUG-2186: saved B restores its own Influence 25 and buys 1");
    CHECK(g_state.draft.pending_payout[0] == 60 && g_state.draft.pending_payout_stage[0] == Stage::Tribe,
          "BUG-2186: saved B restores its own 60 Tribe payout instead of A's 100 Creature payout");
    disk_save(store::g_mem, 210);
    pstore::Store reparsed_b;
    CHECK(reparsed_b.parse(store::g_mem.text(), "game2/saved_b.spo") == pstore::Parsed::Ok,
          "BUG-2186: saved B reparses cleanly");
    const pstore::Record* rb = reparsed_b.get_world(kStoreFeature);
    PersistedWorld dec_b;
    CHECK(rb && dec_b.decode(rb->data), "BUG-2186: reparsed saved B decodes");
    CHECK(dec_b.inf_by_key.count("host") && dec_b.inf_by_key["host"].balance == 25 &&
              dec_b.payout_by_key.count("host") && dec_b.payout_by_key["host"].amount == 60 &&
              dec_b.payout_by_key["host"].stage == Stage::Tribe,
          "BUG-2186: reparsed saved B keeps only B's Influence 25 and Tribe payout 60");
    CHECK(g_state.draft.take_pending_payout_for(Stage::Creature, 0) == 0,
          "BUG-2186: A's Creature stage cannot claim B's Tribe payout");
    CHECK(g_state.draft.take_pending_payout_for(Stage::Tribe, 0) == 60,
          "BUG-2186: B's Tribe stage claims B's own 60 payout");

    // 3. Regression: Open SAVED Campaign B with config-only rivals.state (no Influence or payout for host) -> zero, not A's 50/100!
    setup_campaign_A_with_rewards();
    PersistedWorld clean_b;
    clean_b.config = g_lobby_config;
    store::g_mem.reset("game2/clean_b.spo");
    CHECK(store::g_mem.put_world(kStoreFeature, kStoreVer, clean_b.encode()), "BUG-2186: seed clean B");
    store::g_serial = 2;
    modes::g_world_crc = 0x4444u;
    g_mode = modes::kTribe;
    g_cur_stage = Stage::Tribe;
    disk_load_if_opened();
    CHECK(g_state.inf.balance[0] == 0 && g_state.draft.pending_payout[0] == 0 &&
              g_persisted.inf_by_key.empty() && g_persisted.payout_by_key.empty(),
          "BUG-2186: saved B without host entries clears A's Influence and payout");

    // 4. Regression: Existing Together save (SuppressTogetherSave) after A also clears Influence and payout.
    setup_campaign_A_with_rewards();
    store::g_mem.reset("game2/together_b.spo");
    CHECK(store::g_mem.put("s:0000000000000001", "Guest", "history", 1, {1, 2, 3}, 10), "seed Together record");
    store::g_serial = 2;
    disk_load_if_opened();
    CHECK(g_together_save_suppressed && g_state.inf.balance[0] == 0 && g_state.draft.pending_payout[0] == 0,
          "BUG-2186: Together save suppresses Rivals and clears A's Influence and payout");

    // 5. Regression: Switching to an unsaved different world via on_stage_change (world_changed=true) retires A's Influence/payout.
    setup_campaign_A_with_rewards();
    store::g_open = false;
    modes::g_world_crc = 0x5555u;
    on_stage_change(modes::kCreature, modes::kCreature);
    CHECK(g_state.inf.balance[0] == 0 && g_state.draft.pending_payout[0] == 0 &&
              g_persisted.inf_by_key.empty() && g_persisted.payout_by_key.empty(),
          "BUG-2186: unsaved different-world switch retires A's Influence and payout");

    // 6. Control: Same-campaign stage graduation (Creature -> Tribe on Campaign A) preserves Influence carryover (50) and pending payout (100)!
    setup_campaign_A_with_rewards();
    store::g_mem.reset("game1/alpha.spo");
    store::g_open = true;
    store::g_serial = 1;
    modes::g_world_crc = 0x1111u;
    on_stage_change(modes::kCreature, modes::kTribe);
    CHECK(g_state.inf.balance[0] == kMaxInfluenceCarryover,
          "BUG-2186 control: same-campaign Creature -> Tribe caps Influence carryover at 50");
    CHECK(g_state.draft.pending_payout[0] == 100 && g_state.draft.pending_payout_stage[0] == Stage::Creature,
          "BUG-2186 control: same-campaign Creature -> Tribe preserves pending 100 Creature payout");
    CHECK(g_state.draft.take_pending_payout_for(Stage::Creature, 0) == 100,
          "BUG-2186 control: same-campaign payout still claims 100");
}

static void test_bug2190_campaign_switch_relations_and_breakup()
{
    printf("rivals: BUG-2190 reset relations and breakup notices on campaign switch while preserving same-campaign timer\n");
    using namespace rivals_world_switch_harness;
    using namespace rivals_world_switch_harness::rivals;

    const std::string kGuestKey = "s:0000000000000001";
    auto setup_campaign_A_with_breakup = [&] {
        reset_harness();
        g_clock_now = 100.0;
        g_mode = modes::kCreature;
        g_cur_stage = Stage::Creature;
        modes::g_world_crc = 0x1111u;
        g_race_world = 0x1111u;
        g_race_store_world = g_persisted_world = "game1/alpha.spo";
        g_store_serial = 1;
        g_state.race.reset(Stage::Creature);
        g_state.race.players[0].present = g_state.race.players[1].present = true;
        g_state.rel.set(0, 1, Relation::Ally);
        CHECK(g_state.rel.apply_action(0, 1, RelAction::BreakAlly, g_clock_now).empty(),
              "BUG-2190: P0 starts 60 s alliance breakup in A at t=100");
        CHECK(g_state.rel.break_notices.size() == 1 && g_state.rel.break_notices[0].initiator == 0,
              "BUG-2190: breakup notice active in A");
    };

    // 1. Regression: Switch from A (breakup started at t=100) to SAVED B (intact alliance, no breakup) at t=110.
    setup_campaign_A_with_breakup();
    PersistedWorld b_intact;
    b_intact.config = g_lobby_config;
    b_intact.rel_by_key[PersistedWorld::norm_pair("host", kGuestKey)] = Relation::Ally;
    store::g_mem.reset("game2/beta_intact.spo");
    CHECK(store::g_mem.put_world(kStoreFeature, kStoreVer, b_intact.encode()), "BUG-2190: seed intact B");
    store::g_serial = 2;
    modes::g_world_crc = 0x2222u;
    g_mode = modes::kTribe;
    g_cur_stage = Stage::Tribe;
    g_clock_now = 110.0;
    disk_load_if_opened();
    CHECK(g_race_store_world == "game2/beta_intact.spo", "BUG-2190: intact B opened");
    CHECK(g_state.rel.get(0, 1) == Relation::Ally, "BUG-2190: intact B restores Ally");
    CHECK(g_state.rel.break_notices.empty(), "BUG-2190: intact B has zero live breakup notices");
    CHECK(g_persisted.break_notices_by_key.empty(), "BUG-2190: intact B persisted snapshot has zero breakup notices");
    disk_save(store::g_mem, 200);
    pstore::Store reparsed_intact;
    CHECK(reparsed_intact.parse(store::g_mem.text(), "game2/beta_intact.spo") == pstore::Parsed::Ok,
          "BUG-2190: intact B reparses cleanly");
    const pstore::Record* r_intact = reparsed_intact.get_world(kStoreFeature);
    PersistedWorld dec_intact;
    CHECK(r_intact && dec_intact.decode(r_intact->data) && dec_intact.break_notices_by_key.empty(),
          "BUG-2190: reparsed intact B has no breakup notice from A");
    CHECK(g_state.rel.tick(161.0).empty() && g_state.rel.get(0, 1) == Relation::Ally,
          "BUG-2190: intact B remains allied past t=161 with zero breakup toast");

    // 2. Regression: Switch from A (50 s remaining, P0) to SAVED B with its OWN 25 s breakup countdown initiated by P1!
    setup_campaign_A_with_breakup();
    PersistedWorld b_own_break;
    b_own_break.config = g_lobby_config;
    auto kp = PersistedWorld::norm_pair("host", kGuestKey);
    b_own_break.rel_by_key[kp] = Relation::Ally;
    b_own_break.break_notices_by_key.push_back({kp.first, kp.second, kGuestKey, 25.0});
    store::g_mem.reset("game2/beta_own_break.spo");
    CHECK(store::g_mem.put_world(kStoreFeature, kStoreVer, b_own_break.encode()), "BUG-2190: seed B with 25 s break");
    store::g_serial = 2;
    modes::g_world_crc = 0x3333u;
    g_clock_now = 110.0;
    disk_load_if_opened();
    CHECK(g_state.rel.get(0, 1) == Relation::Ally, "BUG-2190: B with own break starts allied");
    CHECK(g_state.rel.break_notices.size() == 1 && g_state.rel.break_notices[0].initiator == 1 &&
              std::fabs(g_state.rel.break_notices[0].remaining_secs - 25.0) < 1e-6,
          "BUG-2190: B restores its own 25 s countdown and P1 initiator instead of A's 50 s P0 notice");
    CHECK(g_persisted.break_notices_by_key.size() == 1 &&
              g_persisted.break_notices_by_key[0].initiator_key == kGuestKey &&
              std::fabs(g_persisted.break_notices_by_key[0].remaining_secs - 25.0) < 1e-6,
          "BUG-2190: B persisted snapshot preserves only B's 25 s P1 notice");
    CHECK(g_state.rel.tick(134.0).empty() && g_state.rel.get(0, 1) == Relation::Ally,
          "BUG-2190: B still allied at t=134");
    auto exp_b = g_state.rel.tick(136.0);
    CHECK(exp_b.size() == 1 && exp_b[0].initiator == 1 && g_state.rel.get(0, 1) == Relation::War,
          "BUG-2190: B's 25 s timer expires once at t=136 and transitions to War");
    CHECK(g_state.rel.tick(161.0).empty(),
          "BUG-2190: no duplicate breakup toast at A's old t=161 deadline");

    // 3. Regression: Switch from A to EMPTY B -> Neutral with zero breakup notices.
    setup_campaign_A_with_breakup();
    store::g_mem.reset("game2/empty_b.spo");
    store::g_serial = 2;
    modes::g_world_crc = 0x4444u;
    g_clock_now = 110.0;
    disk_load_if_opened();
    CHECK(g_state.rel.get(0, 1) == Relation::Neutral && g_state.rel.break_notices.empty() &&
              g_persisted.break_notices_by_key.empty() && g_state.rel.tick(161.0).empty(),
          "BUG-2190: empty B clears A's alliance and breakup notice");

    // 4. Regression: Continue handoff B (intact alliance) and unsaved world switch also clear A's breakup notice.
    setup_campaign_A_with_breakup();
    store::g_mem.reset("game2/handoff_b.spo");
    store::g_serial = 2;
    modes::g_world_crc = 0x5555u;
    g_clock_now = 110.0;
    apply_handoff_to_open_store(&store::g_mem, b_intact, "Continue");
    CHECK(g_state.rel.get(0, 1) == Relation::Ally && g_state.rel.break_notices.empty() &&
              g_state.rel.tick(161.0).empty(),
          "BUG-2190: Continue handoff B clears A's breakup notice and keeps B's alliance intact");

    setup_campaign_A_with_breakup();
    store::g_open = false;
    modes::g_world_crc = 0x6666u;
    g_clock_now = 110.0;
    on_stage_change(modes::kCreature, modes::kCreature);
    CHECK(g_state.rel.get(0, 1) == Relation::Neutral && g_state.rel.break_notices.empty() &&
              g_persisted.rel_by_key.empty() && g_persisted.break_notices_by_key.empty(),
          "BUG-2190: unsaved different-world switch clears A's relations and breakup notice");

    // 5. Control: Continuing Campaign A across same-campaign stage change (Creature -> Tribe) keeps A's proper 60 s timer!
    setup_campaign_A_with_breakup();
    store::g_mem.reset("game1/alpha.spo");
    store::g_open = true;
    store::g_serial = 1;
    modes::g_world_crc = 0x1111u;
    g_clock_now = 110.0;
    on_stage_change(modes::kCreature, modes::kTribe);
    CHECK(g_state.rel.get(0, 1) == Relation::Ally && g_state.rel.break_notices.size() == 1 &&
              g_state.rel.break_notices[0].initiator == 0,
          "BUG-2190 control: continuing A across Creature -> Tribe retains active breakup timer");
    CHECK(g_state.rel.tick(159.0).empty() && g_state.rel.get(0, 1) == Relation::Ally,
          "BUG-2190 control: A still allied at t=159");
    auto exp_a = g_state.rel.tick(161.0);
    CHECK(exp_a.size() == 1 && exp_a[0].initiator == 0 && g_state.rel.get(0, 1) == Relation::War,
          "BUG-2190 control: A's original 60 s timer expires properly at t=161");
}

static void test_bug2187_npc_protection_unrelated_joins()
{
    printf("rivals: BUG-2187 unrelated joins never extend active NPC protection; rejoin and renewal preserved\n");
    using namespace rivals_world_switch_harness;
    using namespace rivals_world_switch_harness::rivals;

    auto tick_seconds = [&](int secs) {
        for (int s = 0; s < secs; s++) {
            g_clock_now += 1.0;
            std::map<std::string, uint8_t> online;
            for (const auto& p : g_sess.roster)
                online[store::key_of(p.id)] = p.id;
            g_persisted.tick_offline_timers(1.0, online);
            g_state.inf.tick(g_clock_now);
        }
    };

    // 1. Regression: Repeated unrelated joins between broadcasts never extend P1's active NPC protection deadline.
    reset_harness();
    g_clock_now = 100.0;
    g_race_store_world = g_persisted_world = "game1/alpha.spo";
    g_store_serial = 1;
    g_state.race.reset(Stage::Tribe);
    g_state.race.players[0].present = g_state.race.players[1].present = true;
    g_state.inf.earn(1, ::rivals::kCostProtect);
    CHECK(g_state.inf.spend_protect(1, 77u, g_clock_now).empty(), "BUG-2187: P1 buys NPC 77 protection at t=100");
    host_broadcast(true);
    CHECK(g_persisted.protections_by_key.size() == 1 &&
              std::fabs(g_persisted.protections_by_key[0].remaining_secs - 600.0) < 1e-6,
          "BUG-2187: snapshot starts at 600 s");

    tick_seconds(4); // t=104, live rem=596, snapshot still 600
    const Influence control = g_state.inf;
    CHECK(std::fabs(control.protections[0].remaining_secs - 596.0) < 1e-6 &&
              std::fabs(control.protections[0].expires_at - 700.0) < 1e-6,
          "BUG-2187: control live deadline is 700.0 at t=104");

    g_sess.roster.push_back({2, "P2"});
    on_player_join(2);
    CHECK(g_state.inf.protections.size() == 1 &&
              std::fabs(g_state.inf.protections[0].expires_at - 700.0) < 1e-6,
          "BUG-2187: P2 join at t=104 keeps P1 deadline at 700.0 (not 704.0)");

    tick_seconds(3); // t=107, between broadcasts again
    g_sess.roster.push_back({3, "P3"});
    on_player_join(3);
    CHECK(g_state.inf.protections.size() == 1 &&
              std::fabs(g_state.inf.protections[0].expires_at - 700.0) < 1e-6,
          "BUG-2187: repeated P3 join at t=107 still keeps P1 deadline at 700.0");
    CHECK(g_state.inf.is_protected(1, 77u, 699.5) && control.is_protected(1, 77u, 699.5),
          "BUG-2187: both protected at t=699.5");
    CHECK(!g_state.inf.is_protected(1, 77u, 700.0) && !g_state.inf.is_protected(1, 77u, 701.0) &&
              !control.is_protected(1, 77u, 701.0),
          "BUG-2187: both expired at t=700..701");

    // 2. Regression: Unrelated join right after live protection expires (before next broadcast) must not resurrect it.
    reset_harness();
    g_clock_now = 100.0;
    g_race_store_world = g_persisted_world = "game1/alpha.spo";
    g_store_serial = 1;
    g_state.race.reset(Stage::Tribe);
    g_state.race.players[0].present = g_state.race.players[1].present = true;
    g_state.inf.earn(1, ::rivals::kCostProtect);
    CHECK(g_state.inf.spend_protect(1, 77u, g_clock_now).empty(), "BUG-2187 expiry: P1 protects NPC 77");
    g_clock_now = 696.0;
    host_broadcast(true); // persisted remaining = 4.0 s
    tick_seconds(4);      // t=700, live inf.tick prunes it before any broadcast updates g_persisted
    CHECK(g_state.inf.protections.empty(), "BUG-2187 expiry: live protection pruned at t=700");
    g_clock_now = 701.0;
    g_sess.roster.push_back({2, "P2"});
    on_player_join(2);
    CHECK(g_state.inf.protections.empty() && !g_state.inf.is_protected(1, 77u, 701.0),
          "BUG-2187 expiry: unrelated join does not resurrect expired protection from stale snapshot");

    // 3. Control: Owner disconnect ticks offline countdown and rejoin restores exact remaining time.
    reset_harness();
    g_clock_now = 100.0;
    g_race_store_world = g_persisted_world = "game1/alpha.spo";
    g_store_serial = 1;
    g_state.race.reset(Stage::Tribe);
    g_state.race.players[0].present = g_state.race.players[1].present = true;
    g_state.inf.earn(1, ::rivals::kCostProtect);
    CHECK(g_state.inf.spend_protect(1, 77u, g_clock_now).empty(), "BUG-2187 rejoin: P1 protects NPC 77 at t=100");
    host_broadcast(true);
    tick_seconds(50); // t=150, remaining=550
    persist_slot_before_leave(1);
    g_state.clear_player_slot(1);
    g_sess.roster.erase(g_sess.roster.begin() + 1);
    CHECK(g_state.inf.protections.empty(), "BUG-2187 rejoin: live protection cleared on leave");
    tick_seconds(50); // t=200, offline remaining ticks 550 -> 500
    g_sess.roster.push_back({1, "Guest"});
    on_player_join(1);
    CHECK(g_state.inf.protections.size() == 1 &&
              std::fabs(g_state.inf.protections[0].expires_at - 700.0) < 1e-6 &&
              std::fabs(g_state.inf.protections[0].remaining_secs - 500.0) < 1e-6,
          "BUG-2187 rejoin: returning owner restores exact 500 s remaining to original t=700 deadline");

    // Staying offline past deadline expires persisted protection cleanly.
    persist_slot_before_leave(1);
    g_state.clear_player_slot(1);
    g_sess.roster.erase(g_sess.roster.begin() + 1);
    tick_seconds(505); // t=705, offline protection expired
    g_sess.roster.push_back({1, "Guest"});
    on_player_join(1);
    CHECK(g_state.inf.protections.empty() && !g_state.inf.is_protected(1, 77u, 705.0),
          "BUG-2187 rejoin: protection that expired while owner was offline does not return");

    // 4. Control: Deliberate renewal by the owner still extends the deadline cleanly, and later joins preserve it.
    reset_harness();
    g_clock_now = 100.0;
    g_race_store_world = g_persisted_world = "game1/alpha.spo";
    g_store_serial = 1;
    g_state.race.reset(Stage::Tribe);
    g_state.race.players[0].present = g_state.race.players[1].present = true;
    g_state.inf.earn(1, ::rivals::kCostProtect * 2);
    CHECK(g_state.inf.spend_protect(1, 77u, g_clock_now).empty(), "BUG-2187 renew: initial protect at t=100");
    host_broadcast(true);
    tick_seconds(100); // t=200
    CHECK(g_state.inf.spend_protect(1, 77u, g_clock_now).empty(), "BUG-2187 renew: deliberate renewal at t=200");
    host_broadcast(true);
    CHECK(g_state.inf.protections.size() == 1 &&
              std::fabs(g_state.inf.protections[0].expires_at - 800.0) < 1e-6,
          "BUG-2187 renew: deliberate renewal extends deadline to 800.0");
    tick_seconds(4); // t=204
    g_sess.roster.push_back({2, "P2"});
    on_player_join(2);
    CHECK(g_state.inf.protections.size() == 1 &&
              std::fabs(g_state.inf.protections[0].expires_at - 800.0) < 1e-6,
          "BUG-2187 renew: unrelated join after renewal preserves 800.0 deadline");

    // 5. Control: Offline save loaded with host protection -> start hosting -> guest joins before first host tick.
    reset_harness();
    g_clock_now = 100.0;
    g_is_host = false;
    g_was_host = false;
    g_sess.roster = {{0, "Host"}};
    PersistedWorld saved_host_prot;
    saved_host_prot.config = g_lobby_config;
    saved_host_prot.protections_by_key.push_back({"host", 99u, 300.0});
    store::g_mem.reset("game1/saved_prot.spo");
    CHECK(store::g_mem.put_world(kStoreFeature, kStoreVer, saved_host_prot.encode()), "BUG-2187 host-start: seed store");
    store::g_serial = 2;
    disk_load_if_opened();
    CHECK(g_state.inf.protections.empty(), "BUG-2187 host-start: offline load does not populate live host slot yet");
    g_is_host = true;
    g_sess.roster.push_back({1, "Guest"});
    on_player_join(1);
    CHECK(g_state.inf.protections.size() == 1 && g_state.inf.protections[0].owner == 0 &&
              g_state.inf.protections[0].npc_id == 99u &&
              std::fabs(g_state.inf.protections[0].expires_at - 400.0) < 1e-6,
          "BUG-2187 host-start: host protection restored on first join after offline->host transition");
    tick_seconds(4); // t=104
    g_sess.roster.push_back({2, "P2"});
    on_player_join(2);
    CHECK(g_state.inf.protections.size() == 1 &&
              std::fabs(g_state.inf.protections[0].expires_at - 400.0) < 1e-6,
          "BUG-2187 host-start: subsequent join at t=104 does not extend host protection past 400.0");
}

static void test_bug2193_race_departure_order_rank1()
{
    printf("rivals: BUG-2193 departure orders preserve finish order, rank-1 ownership, and points\n");
    using namespace rivals_world_switch_harness;
    using namespace rivals_world_switch_harness::rivals;

    auto setup_4p_with_3_finishers = [&] {
        reset_harness();
        g_mode = modes::kCreature;
        g_cur_stage = Stage::Creature;
        g_race_store_world = g_persisted_world = "game1/alpha.spo";
        g_store_serial = 1;
        g_sess.roster = {{0, "P0"}, {1, "P1"}, {2, "P2"}, {3, "P3"}};
        g_state.race.reset(Stage::Creature);
        for (int i = 0; i < 4; i++)
            g_state.race.players[i].present = true;
        for (uint8_t id = 1; id <= 3; id++) {
            g_clock_now += 1.0;
            CHECK(report_stage_complete(id) == id, "BUG-2193: initial 1..3 finish order");
        }
    };
    auto leave_player = [&](uint8_t id) {
        g_sess.roster.erase(
            std::remove_if(g_sess.roster.begin(), g_sess.roster.end(), [&](const FakePlayer& p) { return p.id == id; }),
            g_sess.roster.end());
        on_player_leave(id);
    };

    // 1. Regression & reverse control: drop 2nd then 1st, and drop 1st then 2nd -> P3 leads at #1, P0 gets #2 & 60 pts.
    for (int first_drop : {2, 1}) {
        int second_drop = 3 - first_drop;
        setup_4p_with_3_finishers();
        leave_player((uint8_t)first_drop);
        leave_player((uint8_t)second_drop);
        CHECK(g_state.race.winner == 3 && g_state.race.players[3].finish_rank == 1 && g_state.race.rank1_claimed &&
                  g_state.race.finished_count == 1,
              "BUG-2193: P3 owns rank 1 after both earlier finishers depart in either order");
        g_clock_now += 1.0;
        uint8_t p0_rank = report_stage_complete(0);
        CHECK(p0_rank == 2, "BUG-2193: last finisher P0 gets rank 2, never rank 1");
        CHECK(g_state.race.stage_finished && g_state.race.winner == 3,
              "BUG-2193: race ends with original 3rd finisher P3 as winner");
        CHECK(g_state.chronicle.totals[0] == kPtsSecond && g_state.chronicle.stage_wins[0] == 0,
              "BUG-2193: P0 earns 60 points (2nd place), not 100 (stage win)");
        CHECK(g_race_end_calls == 1 && g_last_race_end_winner == 3,
              "BUG-2193: on_stage_race_end dispatched with winner P3");
    }

    // 2. Regression: drop 2nd while 1st stays, then P0 finishes -> P3 keeps ahead of P0 (P0 gets 3rd/35, not 2nd/60).
    setup_4p_with_3_finishers();
    leave_player(2);
    CHECK(g_state.race.winner == 1 && g_state.race.players[1].finish_rank == 1 &&
              g_state.race.players[3].finish_rank == 2 && g_state.race.rank1_claimed,
          "BUG-2193: dropping 2nd compacts 3rd to rank 2 while 1st stays rank 1");
    g_clock_now += 1.0;
    CHECK(report_stage_complete(0) == 3 && g_state.race.winner == 1 && g_state.race.stage_finished &&
              g_state.chronicle.totals[0] == kPtsThird,
          "BUG-2193: P0 finishing after P2 leaves gets 3rd (35 pts) behind P3");

    // 3. Exhaustive enumeration of all 1-player, 2-player, and 3-player departure orders from {1, 2, 3}.
    const std::vector<std::vector<uint8_t>> drop_orders = {
        {1},       {2},       {3},
        {1, 2},    {1, 3},    {2, 1},    {2, 3},    {3, 1},    {3, 2},
        {1, 2, 3}, {1, 3, 2}, {2, 1, 3}, {2, 3, 1}, {3, 1, 2}, {3, 2, 1},
    };
    for (const auto& drops : drop_orders) {
        setup_4p_with_3_finishers();
        std::vector<uint8_t> remaining = {1, 2, 3};
        for (uint8_t d : drops) {
            leave_player(d);
            remaining.erase(std::remove(remaining.begin(), remaining.end(), d), remaining.end());
            CHECK(g_state.race.finished_count == remaining.size(),
                  "BUG-2193 enum: finished_count matches remaining finishers");
            if (remaining.empty()) {
                CHECK(g_state.race.winner == 255 && !g_state.race.rank1_claimed && !g_state.race.catchup_active &&
                          !g_state.race.stage_finished,
                      "BUG-2193 enum: empty finish list resets winner, rank1_claimed, and catch-up");
            } else {
                CHECK(g_state.race.winner == remaining[0] && g_state.race.rank1_claimed,
                      "BUG-2193 enum: earliest remaining finisher is winner with rank1_claimed");
                for (size_t idx = 0; idx < remaining.size(); idx++) {
                    CHECK(g_state.race.players[remaining[idx]].finish_rank == (uint8_t)(idx + 1),
                          "BUG-2193 enum: remaining finishers compacted to dense 1..N ranks in finish order");
                }
            }
        }
        g_clock_now += 1.0;
        const uint8_t expect_rank = (uint8_t)(remaining.size() + 1);
        const int32_t expect_pts = expect_rank == 1 ? kPtsStageWin : (expect_rank == 2 ? kPtsSecond : kPtsThird);
        const uint8_t expect_winner = remaining.empty() ? 0 : remaining[0];
        CHECK(report_stage_complete(0) == expect_rank, "BUG-2193 enum: P0 receives exact next rank");
        CHECK(g_state.race.winner == expect_winner && g_state.race.stage_finished &&
                  g_state.chronicle.totals[0] == expect_pts && g_last_race_end_winner == expect_winner,
              "BUG-2193 enum: winner, points, and stage_end callback agree for every departure order");
    }
}

static void test_bug2211_civ_majority_reload_catchup()
{
    printf("rivals: BUG-2211 Civ majority reload preserves remaining catch-up, legacy cap, absent players, no dup rewards\n");
    using namespace rivals_world_switch_harness;
    using namespace rivals_world_switch_harness::rivals;

    auto init_civ_store = [&](const char* world_name, uint32_t ser) {
        reset_harness();
        g_mode = modes::kCiv;
        g_cur_stage = Stage::Civ;
        g_race_world = 0xC100u + ser;
        modes::g_world_crc = g_race_world;
        g_sess.roster = {{0, "Host"}, {1, "Guest"}};
        store::g_mem.reset(world_name);
        store::g_open = true;
        store::g_serial = ser;
        g_store_serial = ser;
        g_persisted_world = world_name;
        g_race_store_world = world_name;
        g_state.race.reset(Stage::Civ);
        g_state.race.players[0].present = g_state.race.players[1].present = true;
    };

    // 1. Regression: Save 19 s into the 20 s Civ majority wrap-up -> reload resumes with ~1 s remaining, never 300 s.
    init_civ_store("game1/civ_wrap.spo", 1);
    g_clock_now = 100.0;
    {
        PlayerProgress p0{};
        p0.player_id = 0;
        p0.present = true;
        p0.primary = 5.0f;
        p0.extra = 5.0f;
        set_player_progress(0, p0);
    }
    CHECK(report_stage_complete(0) == 1, "BUG-2211: P0 reaches Civ majority rank 1");
    CHECK(g_state.race.catchup_active && std::fabs(g_state.race.catchup_remaining_secs - 20.0) < 1e-6,
          "BUG-2211: live Civ majority starts 20 s wrap-up");
    CHECK(g_state.chronicle.totals[0] == kPtsStageWin, "BUG-2211: P0 awarded 100 pts once");

    // Advance 19 s -> 1 s remaining, save to store
    g_clock_now = 119.0;
    CHECK(!g_state.race.tick(g_clock_now) && std::fabs(g_state.race.catchup_remaining_secs - 1.0) < 1e-6,
          "BUG-2211: 1 s remaining at t=119");
    disk_save(store::g_mem, 119);
    const std::string saved_19s_text = store::g_mem.text();

    // Reload from disk into clean runtime with both players present at t=200
    reset_harness();
    g_mode = modes::kCiv;
    g_cur_stage = Stage::Civ;
    g_clock_now = 200.0;
    g_sess.roster = {{0, "Host"}, {1, "Guest"}};
    CHECK(store::g_mem.parse(saved_19s_text, "game1/civ_wrap.spo") == pstore::Parsed::Ok,
          "BUG-2211: 19 s Civ store parses cleanly");
    store::g_serial = 2;
    disk_load_if_opened();
    CHECK(g_state.race.players[0].finish_rank == 1 && g_state.race.winner == 0,
          "BUG-2211: reload restores P0 rank 1 winner");
    CHECK(g_state.race.catchup_active && std::fabs(g_state.race.catchup_remaining_secs - 1.0) < 0.15,
          "BUG-2211: reload resumes with ~1 s remaining, never 300 s or 20 s");
    // Re-reporting city progress and stage complete neither extends timer nor duplicates Chronicle points
    {
        PlayerProgress p0{};
        p0.player_id = 0;
        p0.present = true;
        p0.primary = 5.0f;
        p0.extra = 5.0f;
        set_player_progress(0, p0);
    }
    CHECK(report_stage_complete(0) == 1 && g_state.chronicle.totals[0] == kPtsStageWin,
          "BUG-2211: duplicate report awards no second points");
    CHECK(std::fabs(g_state.race.catchup_remaining_secs - 1.0) < 0.15,
          "BUG-2211: progress refresh does not reset remaining 1 s back to 20 s");
    CHECK(g_state.race.tick(201.1) && !g_state.race.catchup_active && g_state.race.stage_finished,
          "BUG-2211: resumed 1 s wrap-up expires cleanly at t=201.1");

    // 2. Regression: Saving AFTER wrap-up finished (with P1 still unranked) reloads finished -> no new catch-up or second draft!
    g_clock_now = 202.0;
    disk_save(store::g_mem, 202);
    const std::string saved_done_text = store::g_mem.text();
    reset_harness();
    g_mode = modes::kCiv;
    g_cur_stage = Stage::Civ;
    g_clock_now = 300.0;
    g_sess.roster = {{0, "Host"}, {1, "Guest"}};
    CHECK(store::g_mem.parse(saved_done_text, "game1/civ_wrap.spo") == pstore::Parsed::Ok,
          "BUG-2211 finished: store parses cleanly");
    store::g_serial = 3;
    disk_load_if_opened();
    CHECK(g_state.race.stage_finished && !g_state.race.catchup_active && g_state.race.winner == 0,
          "BUG-2211 finished: reload keeps stage_finished without reopening catch-up");
    CHECK(!g_state.race.tick(350.0) && g_race_end_calls == 0 && g_state.chronicle.totals[0] == kPtsStageWin,
          "BUG-2211 finished: no second race end, draft trigger, or duplicate Chronicle points");

    // 3. Regression: Legacy save (no cu line) reapplies Civ 20 s majority cap when city totals arrive via set_player_progress!
    {
        const std::string legacy_blob = "cfg 1 1 1 1 1 300 3 1\nchr host 100\nswin host 1\nrnk host 3 1\n";
        reset_harness();
        g_mode = modes::kCiv;
        g_cur_stage = Stage::Civ;
        g_clock_now = 200.0;
        g_sess.roster = {{0, "Host"}, {1, "Guest"}};
        store::g_mem.reset("game1/legacy_civ.spo");
        CHECK(store::g_mem.put_world(kStoreFeature, kStoreVer,
                                     std::vector<uint8_t>(legacy_blob.begin(), legacy_blob.end())),
              "BUG-2211 legacy: seed legacy blob");
        store::g_serial = 4;
        disk_load_if_opened();
        CHECK(g_state.race.catchup_active && std::fabs(g_state.race.catchup_remaining_secs - 300.0) < 1e-6,
              "BUG-2211 legacy: before city totals arrive, legacy save starts configured 300 s");
        g_clock_now = 201.0;
        PlayerProgress p0{};
        p0.player_id = 0;
        p0.present = true;
        p0.primary = 5.0f;
        p0.extra = 5.0f;
        set_player_progress(0, p0);
        CHECK(g_state.race.catchup_active && std::fabs(g_state.race.catchup_remaining_secs - 20.0) < 1e-6,
              "BUG-2211 legacy: set_player_progress with 5/5 majority caps legacy catch-up to 20 s");
        g_clock_now = 205.0;
        CHECK(!g_state.race.tick(g_clock_now) && std::fabs(g_state.race.catchup_remaining_secs - 16.0) < 1e-6,
              "BUG-2211 legacy: ticks down to 16 s");
        set_player_progress(0, p0);
        CHECK(std::fabs(g_state.race.catchup_remaining_secs - 16.0) < 1e-6,
              "BUG-2211 legacy: repeated progress update does not reset 16 s back to 20 s");
        CHECK(report_stage_complete(0) == 1 && g_state.chronicle.totals[0] == kPtsStageWin && g_race_end_calls == 0,
              "BUG-2211 legacy: no duplicate points or early draft trigger");
        CHECK(g_state.race.tick(221.1) && g_state.race.stage_finished && !g_state.race.catchup_active,
              "BUG-2211 legacy: capped wrap-up finishes after 20 s");
    }

    // 4. Regression: Legacy save where progress is populated directly and report_stage_complete(0) is re-invoked.
    {
        const std::string legacy_blob = "cfg 1 1 1 1 1 300 3 1\nchr host 100\nswin host 1\nrnk host 3 1\n";
        reset_harness();
        g_mode = modes::kCiv;
        g_cur_stage = Stage::Civ;
        g_clock_now = 200.0;
        g_sess.roster = {{0, "Host"}, {1, "Guest"}};
        store::g_mem.reset("game1/legacy_civ2.spo");
        CHECK(store::g_mem.put_world(kStoreFeature, kStoreVer,
                                     std::vector<uint8_t>(legacy_blob.begin(), legacy_blob.end())),
              "BUG-2211 legacy2: seed legacy blob");
        store::g_serial = 5;
        disk_load_if_opened();
        g_state.race.players[0].primary = 5.0f;
        g_state.race.players[0].extra = 5.0f;
        CHECK(report_stage_complete(0) == 1, "BUG-2211 legacy2: idempotent report returns rank 1");
        CHECK(std::fabs(g_state.race.catchup_remaining_secs - 20.0) < 1e-6,
              "BUG-2211 legacy2: report_stage_complete reapplies 20 s Civ majority cap");
        CHECK(g_state.race.tick(221.0) && g_state.race.stage_finished && g_state.chronicle.totals[0] == kPtsStageWin,
              "BUG-2211 legacy2: finishes in 20 s without duplicate points");
    }

    // 5. Control: No-majority Civ race on legacy save stays at configured 300 s; Tribe race preserves elapsed remaining.
    {
        const std::string legacy_blob = "cfg 1 1 1 1 1 300 3 1\nchr host 100\nrnk host 3 1\n";
        reset_harness();
        g_mode = modes::kCiv;
        g_cur_stage = Stage::Civ;
        g_clock_now = 200.0;
        g_sess.roster = {{0, "Host"}, {1, "Guest"}};
        store::g_mem.reset("game1/legacy_nomaj.spo");
        CHECK(store::g_mem.put_world(kStoreFeature, kStoreVer,
                                     std::vector<uint8_t>(legacy_blob.begin(), legacy_blob.end())),
              "BUG-2211 nomaj: seed legacy blob");
        store::g_serial = 6;
        disk_load_if_opened();
        PlayerProgress p0{};
        p0.player_id = 0;
        p0.present = true;
        p0.primary = 3.0f; // below threshold 5
        p0.extra = 5.0f;
        set_player_progress(0, p0);
        CHECK(g_state.race.catchup_active && std::fabs(g_state.race.catchup_remaining_secs - 300.0) < 1e-6,
              "BUG-2211 nomaj: non-majority Civ stays at full 300 s");

        // Control: non-Civ (Tribe) race saved 100 s into 300 s catch-up resumes with 200 s (neither 300 nor 20).
        reset_harness();
        g_mode = modes::kTribe;
        g_cur_stage = Stage::Tribe;
        g_clock_now = 100.0;
        g_sess.roster = {{0, "Host"}, {1, "Guest"}};
        store::g_mem.reset("game1/tribe_cu.spo");
        store::g_serial = 10;
        g_store_serial = 10;
        g_persisted_world = g_race_store_world = "game1/tribe_cu.spo";
        g_state.race.reset(Stage::Tribe);
        g_state.race.players[0].present = g_state.race.players[1].present = true;
        CHECK(report_stage_complete(0) == 1 && std::fabs(g_state.race.catchup_remaining_secs - 300.0) < 1e-6,
              "BUG-2211 tribe: starts 300 s catch-up");
        g_clock_now = 200.0;
        CHECK(!g_state.race.tick(g_clock_now) && std::fabs(g_state.race.catchup_remaining_secs - 200.0) < 1e-6,
              "BUG-2211 tribe: 200 s left at t=200");
        disk_save(store::g_mem, 200);
        const std::string tribe_saved = store::g_mem.text();

        reset_harness();
        g_mode = modes::kTribe;
        g_cur_stage = Stage::Tribe;
        g_clock_now = 500.0;
        g_sess.roster = {{0, "Host"}, {1, "Guest"}};
        CHECK(store::g_mem.parse(tribe_saved, "game1/tribe_cu.spo") == pstore::Parsed::Ok,
              "BUG-2211 tribe: parse saved store");
        store::g_serial = 11;
        disk_load_if_opened();
        CHECK(g_state.race.catchup_active && std::fabs(g_state.race.catchup_remaining_secs - 200.0) < 0.15,
              "BUG-2211 tribe: reloads with 200 s remaining, neither 300 s nor 20 s");
    }

    // 6. Control: Absent players on reload.
    // 6a. Winner P0 reloads solo (trailing P1 absent) -> stage_finished immediately, no softlock.
    {
        reset_harness();
        g_mode = modes::kCiv;
        g_cur_stage = Stage::Civ;
        g_clock_now = 200.0;
        g_sess.roster = {{0, "Host"}};
        CHECK(store::g_mem.parse(saved_19s_text, "game1/civ_wrap.spo") == pstore::Parsed::Ok,
              "BUG-2211 solo winner: parse 19 s save");
        store::g_serial = 7;
        disk_load_if_opened();
        CHECK(g_state.race.stage_finished && !g_state.race.catchup_active && g_state.race.winner == 0,
              "BUG-2211 solo winner: reloading with trailing player absent finishes without 300 s stall");
    }
    // 6b. Winner P1 is absent on reload, trailing P0 loads first, then P1 joins -> resumes with 1 s remaining (never 300 s)!
    {
        init_civ_store("game1/civ_p1win.spo", 8);
        g_clock_now = 100.0;
        PlayerProgress p1{};
        p1.player_id = 1;
        p1.present = true;
        p1.primary = 5.0f;
        p1.extra = 5.0f;
        set_player_progress(1, p1);
        CHECK(report_stage_complete(1) == 1 && std::fabs(g_state.race.catchup_remaining_secs - 20.0) < 1e-6,
              "BUG-2211 absent winner: P1 starts 20 s Civ wrap-up");
        g_clock_now = 119.0;
        CHECK(!g_state.race.tick(g_clock_now), "BUG-2211 absent winner: 1 s left at t=119");
        disk_save(store::g_mem, 119);
        const std::string p1_saved = store::g_mem.text();

        reset_harness();
        g_mode = modes::kCiv;
        g_cur_stage = Stage::Civ;
        g_clock_now = 200.0;
        g_sess.roster = {{0, "Host"}}; // P1 absent on initial reload
        CHECK(store::g_mem.parse(p1_saved, "game1/civ_p1win.spo") == pstore::Parsed::Ok,
              "BUG-2211 absent winner: parse save");
        store::g_serial = 9;
        disk_load_if_opened();
        CHECK(!g_state.race.catchup_active && !g_state.race.stage_finished && g_state.race.winner == 255,
              "BUG-2211 absent winner: race stays open while P1 is absent");
        g_clock_now = 210.0;
        g_sess.roster.push_back({1, "Guest"});
        on_player_join(1);
        CHECK(g_state.race.catchup_active && g_state.race.winner == 1 &&
                  std::fabs(g_state.race.catchup_remaining_secs - 1.0) < 0.15,
              "BUG-2211 absent winner: when P1 rejoins, catch-up resumes with ~1 s remaining, never 300 s");
        CHECK(g_state.race.tick(211.1) && g_state.race.stage_finished,
              "BUG-2211 absent winner: resumed catch-up expires cleanly");
    }
}

static void test_bug2197_chronicle_tiebreak_replication()
{
    printf("rivals: BUG-2197 authoritative Chronicle tie-break replication across >32 eviction, Continue, slot reuse, v1\n");
    using namespace rivals_world_switch_harness;
    using namespace rivals_world_switch_harness::rivals;

    auto roundtrip_snapshot = [&](const State& src, State& dst) {
        auto sn = ::wire::rivals::Snapshot::from_state(src, g_clock_now);
        net::Writer w;
        sn.write(w);
        net::Reader r(w.data.data(), w.data.size());
        ::wire::rivals::Snapshot dec;
        CHECK(dec.read(r) && r.left() == 0, "BUG-2197: Snapshot wire round-trip succeeds");
        dec.apply_to(dst, g_clock_now);
    };

    // 1. Regression: 260 vs 260 after earlier stage win evicted past 32 rows -> Host, Guest, and promoted Guest all pick P0!
    reset_harness();
    g_sess.roster = {{0, "Host"}, {1, "Guest"}};
    g_state.chronicle.add_points(0, Stage::Cell, kPtsStageWin, "stage win"); // 100, 1 win
    g_state.chronicle.add_points(1, Stage::Cell, kPtsSecond, "2nd place");   // 60
    g_state.chronicle.add_points(1, Stage::Creature, ::rivals::kPtsWarWon, "war won"); // 100, 0 wins
    {
        State guest_before;
        roundtrip_snapshot(g_state, guest_before);
        CHECK(g_state.chronicle.leader() == 0 && guest_before.chronicle.leader() == 0,
              "BUG-2197 control (3 rows): host and guest agree on P0 at 100:100");
    }
    // Check boundary row counts 31, 32, and 33 (eviction happens at 33rd row)
    for (int i = 0; i < 16; i++) {
        g_state.chronicle.add_points(0, Stage::Space, ::rivals::kPtsSpaceColony, "colony");
        g_state.chronicle.add_points(1, Stage::Space, ::rivals::kPtsSpaceColony, "colony");
        const int total_rows = 3 + (i + 1) * 2;
        if (total_rows == 31 || total_rows == 33 || total_rows == 35) {
            State g_cur;
            roundtrip_snapshot(g_state, g_cur);
            CHECK(g_state.chronicle.leader() == 0 && g_cur.chronicle.leader() == 0 &&
                      g_cur.chronicle.stage_wins[0] == 1 && g_cur.chronicle.stage_wins[1] == 0,
                  "BUG-2197: host and guest agree across 31/33/35 row eviction boundaries");
        }
    }
    // Also test exact 31, 32, 33 row boundary step-by-step on a clean Chronicle
    {
        State host_b;
        host_b.chronicle.add_points(0, Stage::Cell, kPtsStageWin, "stage win");
        host_b.chronicle.add_points(1, Stage::Cell, kPtsStageWin, "bonus");
        for (int row = 3; row <= 34; row++) {
            host_b.chronicle.add_points(2, Stage::Space, 1, "minor");
            if (row == 31 || row == 32 || row == 33) {
                State guest_b;
                roundtrip_snapshot(host_b, guest_b);
                CHECK(host_b.chronicle.leader() == 0 && guest_b.chronicle.leader() == 0 &&
                          guest_b.chronicle.stage_wins[0] == 1,
                      "BUG-2197 boundary: 31, 32, and 33 total rows keep guest leader == 0");
            }
        }
    }
    // Guest Continue handoff at 260:260 after eviction -> promoted Guest as Host still picks original Host (now slot 1)!
    CHECK(g_state.chronicle.totals[0] == 260 && g_state.chronicle.totals[1] == 260,
          "BUG-2197: both players at 260 points");
    State guest_after;
    roundtrip_snapshot(g_state, guest_after);
    CHECK(guest_after.chronicle.leader() == 0 && guest_after.chronicle.stage_wins[0] == 1,
          "BUG-2197: guest picks P0 at 260:260 after decisive win evicted");

    g_is_host = false;
    store::g_key_of_enabled = false;
    g_state = guest_after;
    auto handoff_blob = export_handoff_blob();
    PersistedWorld decoded_handoff;
    CHECK(decoded_handoff.decode(handoff_blob), "BUG-2197: guest Continue handoff decodes");
    CHECK(decoded_handoff.stage_wins_by_key.count(PersistedWorld::handoff_name_key("Host")) == 1 &&
              decoded_handoff.stage_wins_by_key.at(PersistedWorld::handoff_name_key("Host")) == 1,
          "BUG-2197: guest Continue handoff preserves evicted stage_wins for Host");

    // Promoted Guest becomes slot 0 ("Guest"), original Host joins as slot 1 ("Host")
    reset_harness();
    g_sess.roster = {{0, "Guest"}, {1, "Host"}};
    store::g_mem.reset("game2/continued.spo");
    store::g_serial = 2;
    apply_handoff_to_open_store(&store::g_mem, decoded_handoff, "Continue");
    CHECK(g_state.chronicle.totals[0] == 260 && g_state.chronicle.totals[1] == 260 &&
              g_state.chronicle.stage_wins[1] == 1 && g_state.chronicle.stage_wins[0] == 0 &&
              g_state.chronicle.leader() == 1,
          "BUG-2197: promoted Guest as Host still picks original Host (slot 1) at 260:260");

    // 2. Regression: Galaxy Core finisher tie-break survives >32-row eviction across wire and Continue!
    {
        State host_c;
        host_c.chronicle.add_points(0, Stage::Cell, kPtsStageWin, "stage win");
        host_c.chronicle.add_points(0, Stage::Tribe, 50, "bonus");
        host_c.chronicle.add_points(1, Stage::Space, ::rivals::kPtsGalaxyCore, "Galaxy Core");
        for (int i = 0; i < 35; i++)
            host_c.chronicle.add_points(2, Stage::Space, 1, "filler");
        State guest_c;
        roundtrip_snapshot(host_c, guest_c);
        CHECK(host_c.chronicle.leader() == 1 && guest_c.chronicle.leader() == 1 &&
                  guest_c.chronicle.core_finisher[1] && !guest_c.chronicle.core_finisher[0] &&
                  guest_c.chronicle.stage_wins[0] == 1,
              "BUG-2197 core: evicted Galaxy Core finisher replicated to guest");
    }

    // 3. Regression: Explicit zeros clear stale guest tie-break counters on slot leave & reuse!
    {
        State host_r, guest_r;
        host_r.chronicle.add_points(1, Stage::Space, ::rivals::kPtsGalaxyCore, "Galaxy Core");
        host_r.chronicle.add_points(1, Stage::Cell, kPtsStageWin, "stage win");
        for (int i = 0; i < 35; i++)
            host_r.chronicle.add_points(2, Stage::Space, 1, "filler");
        roundtrip_snapshot(host_r, guest_r);
        CHECK(guest_r.chronicle.core_finisher[1] && guest_r.chronicle.stage_wins[1] == 1,
              "BUG-2197 reuse: guest has slot 1 tie-break before departure");

        // Slot 1 departs and a newcomer joins slot 1 earning 100 plain points tied with P0
        host_r.clear_player_slot(1);
        host_r.chronicle.add_points(0, Stage::Civ, 100, "allies");
        host_r.chronicle.add_points(1, Stage::Civ, 100, "allies");
        roundtrip_snapshot(host_r, guest_r);
        CHECK(!guest_r.chronicle.core_finisher[1] && guest_r.chronicle.stage_wins[1] == 0 &&
                  guest_r.chronicle.leader() == 255,
              "BUG-2197 reuse: explicit zeros clear departed slot tie-breaks on guest so newcomer cannot steal tie");
    }

    // 4. Control: Legacy v1 host (no trailer) decodes cleanly, clears stale tie-breaks, and uses v1 history fallback.
    {
        State host_v1;
        host_v1.chronicle.add_points(0, Stage::Cell, kPtsStageWin, "stage win");
        host_v1.chronicle.add_points(1, Stage::Cell, 100, "bonus");
        auto sn_full = ::wire::rivals::Snapshot::from_state(host_v1, g_clock_now);
        auto sn_v1_only = sn_full;
        sn_v1_only.has_chronicle_tiebreak = false;
        sn_v1_only.has_pending_payout_stage = false;
        net::Writer w_full, w_v1;
        sn_full.write(w_full);
        sn_v1_only.write(w_v1);
        CHECK(w_full.data[0] == ::wire::rivals::kWireVersion && w_v1.data.size() < w_full.data.size() &&
                  std::memcmp(w_full.data.data(), w_v1.data.data(), w_v1.data.size()) == 0,
              "BUG-2197 v1: wire version remains 1 and v1 prefix is byte-identical for 0.8.15 readers");

        // Decode true trailer-free v1 wire payload on a guest that had stale counters on slot 1
        net::Reader rv1(w_v1.data.data(), w_v1.data.size());
        ::wire::rivals::Snapshot dec_v1;
        CHECK(dec_v1.read(rv1) && rv1.left() == 0 && !dec_v1.has_chronicle_tiebreak,
              "BUG-2197 v1: legacy v1 snapshot without trailer decodes cleanly");
        State guest_v1;
        guest_v1.chronicle.stage_wins[1] = 5;
        guest_v1.chronicle.core_finisher[1] = true;
        dec_v1.apply_to(guest_v1, g_clock_now);
        CHECK(guest_v1.chronicle.leader() == 0 && !guest_v1.chronicle.core_finisher[1] &&
                  guest_v1.chronicle.stage_wins[1] == 0 && guest_v1.chronicle.stage_wins[0] == 1,
              "BUG-2197 v1: legacy snapshot clears stale slot 1 counters and rebuilds tie-break from v1 history");

        // Malformed trailer rejection (bad magic, ext_ver=0, ext_flags=0, invalid core_mask bit, extra byte)
        const size_t t_off = w_v1.data.size();
        auto bad_magic = w_full.data;
        bad_magic[t_off] ^= 0xFFu;
        {
            net::Reader rb(bad_magic.data(), bad_magic.size());
            ::wire::rivals::Snapshot tmp;
            CHECK(!tmp.read(rb), "BUG-2197: bad trailer magic rejected");
        }
        auto bad_ver = w_full.data;
        bad_ver[t_off + 2] = 0;
        {
            net::Reader rb(bad_ver.data(), bad_ver.size());
            ::wire::rivals::Snapshot tmp;
            CHECK(!tmp.read(rb), "BUG-2197: trailer ext_ver=0 rejected");
        }
        auto bad_flags = w_full.data;
        bad_flags[t_off + 3] = 0;
        {
            net::Reader rb(bad_flags.data(), bad_flags.size());
            ::wire::rivals::Snapshot tmp;
            CHECK(!tmp.read(rb), "BUG-2197: trailer ext_flags=0 rejected");
        }
        auto bad_core = w_full.data;
        bad_core[t_off + 4 + 8] = 0x10u;
        {
            net::Reader rb(bad_core.data(), bad_core.size());
            ::wire::rivals::Snapshot tmp;
            CHECK(!tmp.read(rb), "BUG-2197: trailer core_mask high bit rejected");
        }
        auto extra_garbage = w_full.data;
        extra_garbage.push_back(0xAAu);
        {
            net::Reader rb(extra_garbage.data(), extra_garbage.size());
            ::wire::rivals::Snapshot tmp;
            CHECK(!tmp.read(rb), "BUG-2197: trailer trailing garbage rejected");
        }
    }

    // 5. Control: Per-recipient visibility preserved alongside tie-break trailer!
    {
        State host_vis;
        host_vis.config.apply_preset(Preset::AllRivals);
        host_vis.race.reset(Stage::Civ);
        host_vis.race.players[0].present = host_vis.race.players[1].present = host_vis.race.players[2].present = true;
        host_vis.race.players[0].secondary = 9500.0f;
        host_vis.race.players[1].secondary = 4200.0f;
        host_vis.rel.set(0, 2, Relation::Ally); // P2 allied with P0; P1 neutral to P0
        host_vis.inf.earn(0, 100);
        CHECK(host_vis.inf.spend_protect(0, 0xCAFEu, 100.0).empty(), "BUG-2197 vis: P0 protects NPC");
        host_vis.chronicle.add_points(0, Stage::Cell, kPtsStageWin, "stage win");
        host_vis.chronicle.add_points(1, Stage::Cell, 100, "bonus");
        for (int i = 0; i < 34; i++)
            host_vis.chronicle.add_points(2, Stage::Space, 1, "minor");

        auto base_sn = ::wire::rivals::Snapshot::from_state(host_vis, 110.0);
        auto p1_sn = base_sn; // non-ally
        sanitize_snapshot_for_peer(host_vis, p1_sn, 1, true);
        auto p2_sn = base_sn; // ally of P0
        sanitize_snapshot_for_peer(host_vis, p2_sn, 2, true);

        State g1, g2;
        {
            net::Writer w1, w2;
            p1_sn.write(w1);
            p2_sn.write(w2);
            net::Reader r1(w1.data.data(), w1.data.size()), r2(w2.data.data(), w2.data.size());
            ::wire::rivals::Snapshot d1, d2;
            CHECK(d1.read(r1) && r1.left() == 0 && d2.read(r2) && r2.left() == 0,
                  "BUG-2197 vis: per-peer snapshots decode");
            d1.apply_to(g1, 110.0);
            d2.apply_to(g2, 110.0);
        }
        CHECK(g1.race.players[0].secondary == 0.0f && g1.inf.protections[0].remaining_secs == 10.0,
              "BUG-2197 vis: non-ally P1 still has P0 economy and protection timer masked");
        CHECK(std::fabs(g2.race.players[0].secondary - 9500.0f) < 1e-3f &&
                  std::fabs(g2.inf.protections[0].remaining_secs - 590.0) < 0.2,
              "BUG-2197 vis: ally P2 still receives P0 economy and protection timer");
        CHECK(g1.chronicle.leader() == 0 && g2.chronicle.leader() == 0 &&
                  g1.chronicle.stage_wins[0] == 1 && g2.chronicle.stage_wins[0] == 1,
              "BUG-2197 vis: both non-ally and ally receive authoritative evicted tie-break");
    }
}

static void test_bug2198_guest_continue_draft_payout_source_stage()
{
    printf("rivals: BUG-2198 pending draft payout source stage survives snapshots, Continue, save/rejoin, and zero reset\n");
    using namespace rivals_world_switch_harness;
    using namespace rivals_world_switch_harness::rivals;

    auto roundtrip_snapshot = [&](const State& src, State& dst) {
        auto sn = ::wire::rivals::Snapshot::from_state(src, g_clock_now);
        net::Writer w;
        sn.write(w);
        net::Reader r(w.data.data(), w.data.size());
        ::wire::rivals::Snapshot dec;
        CHECK(dec.read(r) && r.left() == 0, "BUG-2198: Snapshot wire round-trip succeeds");
        dec.apply_to(dst, g_clock_now);
    };

    // 1. Regression: Tribe draft choice for guest P1 -> Snapshot -> Guest Continue as Host (slot 0) ->
    // wrong Creature claim pays 0, correct Tribe claim pays 100 ONCE, never repeats across save/reload/rejoin.
    reset_harness();
    g_mode = modes::kTribe;
    g_cur_stage = Stage::Tribe;
    g_sess.roster = {{0, "HostA"}, {1, "GuestB"}};
    g_state.race.reset(Stage::Tribe);
    g_state.race.players[0].present = g_state.race.players[1].present = true;
    {
        const uint8_t ranks[kMaxPlayers] = {2, 1, 0, 0};
        const bool present[kMaxPlayers] = {true, true, false, false};
        CHECK(g_state.draft.start(Stage::Tribe, 1, {{1, 1, "Staff"}}, 1, ranks, present, g_clock_now),
              "BUG-2198: Tribe draft starts with GuestB as winner");
        CHECK(g_state.draft.pick(0, 1).empty(), "BUG-2198: HostA picks item, paying GuestB 100");
        CHECK(g_state.draft.pending_payout[1] == 100 && g_state.draft.pending_payout_stage[1] == Stage::Tribe,
              "BUG-2198: host holds 100 Tribe-sourced pending payout for P1");
    }

    // Replicate to GuestB over wire
    State guest_state;
    roundtrip_snapshot(g_state, guest_state);
    CHECK(guest_state.draft.pending_payout[1] == 100 && guest_state.draft.pending_payout_stage[1] == Stage::Tribe,
          "BUG-2198: guest snapshot preserves originating Stage::Tribe for P1 pending payout");

    // GuestB exports Continue handoff blob
    g_is_host = false;
    store::g_key_of_enabled = false;
    g_state = guest_state;
    auto handoff_blob = export_handoff_blob();
    PersistedWorld handed;
    CHECK(handed.decode(handoff_blob), "BUG-2198: guest Continue handoff blob decodes");
    const std::string key_b = PersistedWorld::handoff_name_key("GuestB");
    CHECK(handed.payout_by_key.count(key_b) == 1 && handed.payout_by_key.at(key_b).amount == 100 &&
              handed.payout_by_key.at(key_b).stage == Stage::Tribe,
          "BUG-2198: Continue handoff encodes Stage::Tribe (not Stage::None) for GuestB");

    // GuestB continues as Host (slot 0), HostA joins as slot 1
    reset_harness();
    g_mode = modes::kTribe;
    g_cur_stage = Stage::Tribe;
    g_sess.roster = {{0, "GuestB"}, {1, "HostA"}};
    store::g_mem.reset("game2/continued_tribe.spo");
    store::g_serial = 2;
    apply_handoff_to_open_store(&store::g_mem, handed, "Continue");
    CHECK(g_state.draft.pending_payout[0] == 100 && g_state.draft.pending_payout_stage[0] == Stage::Tribe,
          "BUG-2198: promoted GuestB restores 100 pending payout with originating Stage::Tribe");

    // Save and reload BEFORE claim: source stage MUST survive save/reload too!
    disk_save(store::g_mem, 200);
    const std::string saved_before_claim = store::g_mem.text();
    reset_harness();
    g_mode = modes::kTribe;
    g_cur_stage = Stage::Tribe;
    g_sess.roster = {{0, "GuestB"}, {1, "HostA"}};
    CHECK(store::g_mem.parse(saved_before_claim, "game2/continued_tribe.spo") == pstore::Parsed::Ok,
          "BUG-2198: saved continued campaign parses");
    store::g_serial = 3;
    disk_load_if_opened();

    // Wrong-stage claims (Creature, Cell, Civ) MUST pay 0 and leave the Tribe payout intact!
    CHECK(take_pending_draft_payout_for(Stage::Creature, 0) == 0,
          "BUG-2198: wrong Creature claim pays 0 after guest Continue");
    CHECK(take_pending_draft_payout_for(Stage::Cell, 0) == 0 && take_pending_draft_payout_for(Stage::Civ, 0) == 0,
          "BUG-2198: other mismatched stages pay 0");
    CHECK(g_state.draft.pending_payout[0] == 100 && g_state.draft.pending_payout_stage[0] == Stage::Tribe,
          "BUG-2198: mismatched claims leave 100 Tribe payout untouched");

    // Correct Tribe claim pays 100 ONCE and clears source stage to None
    CHECK(take_pending_draft_payout_for(Stage::Tribe, 0) == 100,
          "BUG-2198: matching Tribe claim pays 100 once");
    CHECK(g_state.draft.pending_payout[0] == 0 && g_state.draft.pending_payout_stage[0] == Stage::None,
          "BUG-2198: claim resets balance to 0 and source stage to None");
    CHECK(take_pending_draft_payout_for(Stage::Tribe, 0) == 0,
          "BUG-2198: second Tribe claim pays 0 (no repeated payout)");

    // Save and reload AFTER claim -> still 0!
    disk_save(store::g_mem, 210);
    const std::string saved_after_claim = store::g_mem.text();
    reset_harness();
    g_mode = modes::kCiv;
    g_cur_stage = Stage::Civ;
    g_sess.roster = {{0, "GuestB"}, {1, "HostA"}};
    CHECK(store::g_mem.parse(saved_after_claim, "game2/continued_tribe.spo") == pstore::Parsed::Ok,
          "BUG-2198: post-claim save parses");
    store::g_serial = 4;
    disk_load_if_opened();
    CHECK(take_pending_draft_payout_for(Stage::Tribe, 0) == 0 && g_state.draft.pending_payout[0] == 0 &&
              g_state.draft.pending_payout_stage[0] == Stage::None,
          "BUG-2198: reload after claim never replays payout");

    // 2. Regression: Clearing to zero balance over Snapshot resets obsolete source stage on guest!
    {
        State host_z, guest_z;
        const uint8_t ranks[kMaxPlayers] = {2, 1, 0, 0};
        const bool present[kMaxPlayers] = {true, true, false, false};
        CHECK(host_z.draft.start(Stage::Tribe, 1, {{1, 1, "Staff"}}, 1, ranks, present, 100.0),
              "BUG-2198 zero: draft starts");
        CHECK(host_z.draft.pick(0, 1).empty(), "BUG-2198 zero: pick credits P1");
        roundtrip_snapshot(host_z, guest_z);
        CHECK(guest_z.draft.pending_payout[1] == 100 && guest_z.draft.pending_payout_stage[1] == Stage::Tribe,
              "BUG-2198 zero: guest receives Tribe source stage");

        // Host consumes P1's payout -> balance becomes 0 -> next snapshot clears guest's obsolete source stage!
        CHECK(host_z.draft.take_pending_payout_for(Stage::Tribe, 1) == 100, "BUG-2198 zero: host claims");
        roundtrip_snapshot(host_z, guest_z);
        CHECK(guest_z.draft.pending_payout[1] == 0 && guest_z.draft.pending_payout_stage[1] == Stage::None,
              "BUG-2198 zero: zero balance snapshot clears obsolete source stage on guest");
    }

    // 3. Control: Guest leave and rejoin preserves source stage before claim and never repeats payout after claim.
    {
        reset_harness();
        g_mode = modes::kTribe;
        g_cur_stage = Stage::Tribe;
        g_sess.roster = {{0, "HostA"}, {1, "GuestB"}};
        g_state.race.reset(Stage::Tribe);
        g_state.race.players[0].present = g_state.race.players[1].present = true;
        const uint8_t ranks[kMaxPlayers] = {2, 1, 0, 0};
        const bool present[kMaxPlayers] = {true, true, false, false};
        CHECK(g_state.draft.start(Stage::Tribe, 1, {{1, 1, "Staff"}}, 1, ranks, present, 100.0),
              "BUG-2198 rejoin: draft starts");
        CHECK(g_state.draft.pick(0, 1).empty(), "BUG-2198 rejoin: pick credits P1");
        host_broadcast(true);
        // GuestB leaves and rejoins
        g_sess.roster.pop_back();
        on_player_leave(1);
        CHECK(g_state.draft.pending_payout[1] == 0 && g_state.draft.pending_payout_stage[1] == Stage::None,
              "BUG-2198 rejoin: leave clears live slot 1");
        g_sess.roster.push_back({1, "GuestB"});
        on_player_join(1);
        CHECK(g_state.draft.pending_payout[1] == 100 && g_state.draft.pending_payout_stage[1] == Stage::Tribe,
              "BUG-2198 rejoin: rejoin restores 100 Tribe payout");
        CHECK(take_pending_draft_payout_for(Stage::Creature, 1) == 0,
              "BUG-2198 rejoin: Creature claim pays 0");
        CHECK(take_pending_draft_payout_for(Stage::Tribe, 1) == 100,
              "BUG-2198 rejoin: Tribe claim pays 100 once");
        // Leave and rejoin AGAIN after claim -> must remain 0!
        g_sess.roster.pop_back();
        on_player_leave(1);
        g_sess.roster.push_back({1, "GuestB"});
        on_player_join(1);
        CHECK(g_state.draft.pending_payout[1] == 0 && take_pending_draft_payout_for(Stage::Tribe, 1) == 0,
              "BUG-2198 rejoin: second rejoin after claim pays 0");
    }

    // 4. Control: Legacy v1 / 0.8.15 host without payout-stage trailer keeps legacy Stage::None explicit and clears stale stage.
    {
        State host_l;
        const uint8_t ranks[kMaxPlayers] = {2, 1, 0, 0};
        const bool present[kMaxPlayers] = {true, true, false, false};
        CHECK(host_l.draft.start(Stage::Tribe, 1, {{1, 1, "Staff"}}, 1, ranks, present, 100.0),
              "BUG-2198 legacy: draft starts");
        CHECK(host_l.draft.pick(0, 1).empty(), "BUG-2198 legacy: pick credits P1");
        auto sn_full = ::wire::rivals::Snapshot::from_state(host_l, 100.0);
        auto sn_v1 = sn_full;
        sn_v1.has_chronicle_tiebreak = false;
        sn_v1.has_pending_payout_stage = false;
        net::Writer w_full, w_v1;
        sn_full.write(w_full);
        sn_v1.write(w_v1);
        // Existing v1 prefix stays byte-identical for 0.8.15 readers
        CHECK(w_full.data[0] == ::wire::rivals::kWireVersion && w_v1.data.size() < w_full.data.size() &&
                  std::memcmp(w_full.data.data(), w_v1.data.data(), w_v1.data.size()) == 0,
              "BUG-2198 legacy: v1 prefix byte-identical for 0.8.15 readers");

        // New guest decoding a legacy v1 snapshot explicitly clears stale source stages to Stage::None
        net::Reader rv1(w_v1.data.data(), w_v1.data.size());
        ::wire::rivals::Snapshot dec_v1;
        CHECK(dec_v1.read(rv1) && rv1.left() == 0 && !dec_v1.has_pending_payout_stage,
              "BUG-2198 legacy: legacy v1 packet decodes cleanly without payout-stage extension");
        State guest_l;
        guest_l.draft.pending_payout_stage[1] = Stage::Cell; // stale stage from prior session
        dec_v1.apply_to(guest_l, 100.0);
        CHECK(guest_l.draft.pending_payout[1] == 100 && guest_l.draft.pending_payout_stage[1] == Stage::None,
              "BUG-2198 legacy: legacy v1 snapshot clears stale source stage to explicit Stage::None");

        // Malformed stage byte (5) in payout-stage trailer is rejected
        auto bad_st = w_full.data;
        bad_st.back() = 5u;
        {
            net::Reader rb(bad_st.data(), bad_st.size());
            ::wire::rivals::Snapshot tmp;
            CHECK(!tmp.read(rb), "BUG-2198: invalid pending_payout_stage byte rejected");
        }
        // Snapshot carrying stale stage on a zero-balance slot still clears guest source stage to Stage::None
        ::wire::rivals::Snapshot zero_stale = sn_full;
        zero_stale.pending_payout[1] = 0;
        zero_stale.pending_payout_stage[1] = (uint8_t)Stage::Tribe;
        State guest_zs;
        guest_zs.draft.pending_payout[1] = 100;
        guest_zs.draft.pending_payout_stage[1] = Stage::Tribe;
        zero_stale.apply_to(guest_zs, 100.0);
        CHECK(guest_zs.draft.pending_payout[1] == 0 && guest_zs.draft.pending_payout_stage[1] == Stage::None,
              "BUG-2198: zero payout always resets source stage to Stage::None");
    }
}

int main()
{
    test_handoff_names_and_unconfirmed_legacy_history();
    test_stage_modes_and_config();
    test_symmetric_relations_and_break_countdown();
    test_influence_ledger();
    test_race_and_catchup_timer();
    test_draft_and_escalating_payouts();
    test_chronicle_and_store_roundtrip();
    test_chronicle_reloaded_without_previous_owner();
    test_snapshot_after_scoring_guest_leaves();
    test_wire_roundtrip_and_fuzz_rejection();
    test_editor_roundtrip_preserves_race_and_influence();
    test_persistence_clear_and_keyed_history();
    test_protect_callback_rejection();
    test_3p_4p_disconnect_race_completion();
    test_draft_payout_stage_isolation();
    test_bug1579_rivals_fixes();
    test_core02_core03_early04_rts11();
    test_wave_de_h2_and_i18n();
    test_v087_rivals_ui_privacy_and_ranks();
    test_bug1797_1798_1799_design_fixes();
    test_bug1817_rivals_meta_and_design();
    test_bug2014_draft_clear_player_slot();
    test_bug2020_2021_rivals_guards();
    test_gd67_handoff_import_paths();
    test_pass3_cc25_cc26_cc27();
    test_sga03_space_rivals_kscenario_preservation();
    test_legacy_space_rivals_reload_resume();
    test_bug2186_campaign_switch_influence_and_draft();
    test_bug2190_campaign_switch_relations_and_breakup();
    test_bug2187_npc_protection_unrelated_joins();
    test_bug2193_race_departure_order_rank1();
    test_bug2211_civ_majority_reload_catchup();
    test_bug2197_chronicle_tiebreak_replication();
    test_bug2198_guest_continue_draft_payout_source_stage();
    printf("rivals_tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
