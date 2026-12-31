// Phase 0 Rivals Behavioral Equivalence Tests (pre-unification oracle).
// Deterministic single-TU C++20 suite covering every shared, per-stage, persistence,
// and wire invariant across rivals_logic.h, cell_rivals_logic.h, creature_rivals_logic.h,
// tribe_rivals_logic.h, civ_rivals_logic.h, space_rivals_logic.h, wire/rivals.h,
// wire/rivals_faction.h, and wire/space_rivalry.h.

#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "cell_rivals_logic.h"
#include "civ_rivals_logic.h"
#include "creature_rivals_logic.h"
#include "rivals_logic.h"
#include "space_rivals_logic.h"
#include "tribe_rivals_logic.h"
#include "wire/rivals.h"
#include "wire/rivals_faction.h"
#include "wire/space_rivalry.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (cond) {                                                           \
            g_pass++;                                                         \
        } else {                                                              \
            g_fail++;                                                         \
            printf("FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg);            \
        }                                                                     \
    } while (0)

static bool near_f(float a, float b, float eps = 1e-4f)
{
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

static bool near_d(double a, double b, double eps = 1e-6)
{
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

// ============================================================================
// Group 1: Shared rivals_logic.h - Config, Presets, Clamping, Locking & Scaling
// ============================================================================
static void test_shared_config_presets_and_gates()
{
    printf("[1] shared: presets, clamping, stage locking, scaling, fog-of-war\n");
    using namespace rivals;

    Config c;
    CHECK(c.preset() == Preset::AllTogether, "default preset is AllTogether");
    CHECK(!c.any_rivals(), "default has no rivals stages");
    CHECK(c.catchup_secs == kDefaultCatchupSecs && c.catchup_secs == 300, "default catchup is 300s");
    CHECK(c.draft_picks == kDefaultDraftPicks && c.draft_picks == 3, "default draft_picks is 3");
    CHECK(c.base_distance == BaseDistance::Middle, "default base_distance is Middle");

    c.apply_preset(Preset::AllRivals);
    CHECK(c.preset() == Preset::AllRivals, "AllRivals preset sets all 5 stages");
    CHECK(c.any_rivals(), "AllRivals reports any_rivals");
    for (int i = 0; i < kStages; i++)
        CHECK(c.stage_is_rivals((Stage)i), "each stage enabled under AllRivals");

    CHECK(c.set_stage_mode(Stage::Tribe, StageMode::Together), "toggle Tribe to Together");
    CHECK(c.preset() == Preset::Custom, "mixed stages report Custom");
    CHECK(!c.stage_is_rivals(Stage::Tribe) && c.stage_is_rivals(Stage::Civ), "only toggled stage changes");
    CHECK(!c.set_stage_mode(Stage::None, StageMode::Rivals), "Stage::None rejected");
    CHECK(c.stage_mode(Stage::None) == StageMode::Together, "Stage::None queries Together");

    Config c2 = c;
    CHECK(c == c2, "Config equality holds");
    c2.base_distance = BaseDistance::Far;
    CHECK(c != c2, "Config inequality detects base_distance diff");

    c.apply_preset(Preset::AllTogether);
    CHECK(c.preset() == Preset::AllTogether && !c.any_rivals(), "AllTogether resets all stages");

    // Boundary clamping
    c.stages[0] = (StageMode)99;
    c.stages[4] = (StageMode)2;
    c.catchup_secs = 0;
    c.draft_picks = 255;
    c.base_distance = (BaseDistance)7;
    c.clamp();
    CHECK(c.stages[0] == StageMode::Together && c.stages[4] == StageMode::Together, "invalid StageMode clamps to Together");
    CHECK(c.catchup_secs == kMinCatchupSecs, "catchup_secs clamps up to 60");
    CHECK(c.draft_picks == kMaxDraftPicks, "draft_picks clamps down to 5");
    CHECK(c.base_distance == BaseDistance::Middle, "invalid base_distance clamps to Middle");

    c.catchup_secs = 5000;
    c.draft_picks = 0; // 0 is allowed (disables draft)
    c.base_distance = BaseDistance::Near;
    c.clamp();
    CHECK(c.catchup_secs == kMaxCatchupSecs, "catchup_secs clamps down to 600");
    CHECK(c.draft_picks == 0, "draft_picks 0 preserved");
    CHECK(c.base_distance == BaseDistance::Near, "valid Near preserved");

    // Stage/mode mapping and stage progression
    CHECK(stage_from_mode(kModeCell) == Stage::Cell, "kModeCell -> Cell");
    CHECK(stage_from_mode(kModeCreature) == Stage::Creature, "kModeCreature -> Creature");
    CHECK(stage_from_mode(kModeTribe) == Stage::Tribe, "kModeTribe -> Tribe");
    CHECK(stage_from_mode(kModeCiv) == Stage::Civ, "kModeCiv -> Civ");
    CHECK(stage_from_mode(kModeSpace) == Stage::Space, "kModeSpace -> Space");
    CHECK(stage_from_mode(0xDEADBEEFu) == Stage::None, "unknown mode -> None");
    CHECK(next_stage(Stage::Cell) == Stage::Creature, "Cell -> Creature");
    CHECK(next_stage(Stage::Creature) == Stage::Tribe, "Creature -> Tribe");
    CHECK(next_stage(Stage::Tribe) == Stage::Civ, "Tribe -> Civ");
    CHECK(next_stage(Stage::Civ) == Stage::Space, "Civ -> Space");
    CHECK(next_stage(Stage::Space) == Stage::None, "Space -> None");
    CHECK(parse_stage("CELL") == Stage::Cell && parse_stage("1") == Stage::Creature &&
              parse_stage("Tribe") == Stage::Tribe && parse_stage("Civilization") == Stage::Civ &&
              parse_stage("space") == Stage::Space && parse_stage("bad") == Stage::None,
          "parse_stage handles names, digits, and unknown");

    // Stage locking mid-session (DESIGN-02)
    CHECK(!stage_locked_mid_session(Stage::Cell, Stage::Tribe, false), "unlocked before session starts");
    CHECK(stage_locked_mid_session(Stage::Cell, Stage::Tribe, true), "past stage locked mid-session");
    CHECK(stage_locked_mid_session(Stage::Tribe, Stage::Tribe, true), "active stage locked mid-session");
    CHECK(!stage_locked_mid_session(Stage::Civ, Stage::Tribe, true), "future stage unlocked mid-session");
    CHECK(!stage_locked_mid_session(Stage::Space, Stage::Tribe, true), "Space unlocked during Tribe");
    CHECK(stage_locked_mid_session(Stage::None, Stage::Tribe, true), "invalid target locked");
    CHECK(stage_locked_mid_session(Stage::Civ, Stage::None, true), "started with Stage::None locks all");

    // Relation & Influence buy gates and scaling across all 5 stages
    CHECK(!can_change_relations(false, Stage::Civ, true), "no relations when any_rivals false");
    // BUG-2253: Galaxy Menu (Stage::None) must block relation changes so Menu War cannot leak into Together stages.
    CHECK(!can_change_relations(true, Stage::None, false), "lobby/menu relations blocked in Stage::None (BUG-2253)");
    CHECK(!can_change_relations(true, Stage::None, true), "Stage::None blocked even with cur_stage_is_rivals");
    CHECK(!can_change_relations(true, Stage::Tribe, false), "Together stage blocks relation changes");
    CHECK(can_change_relations(true, Stage::Tribe, true), "Rivals stage allows relation changes");

    CHECK(!can_buy_influence_in_stage(Stage::Cell, true, true), "Cell never allows influence buy");
    CHECK(can_buy_influence_in_stage(Stage::Creature, true, true), "Creature allows influence buy with hook");
    CHECK(!can_buy_influence_in_stage(Stage::Creature, false, true), "missing hook blocks influence buy");
    CHECK(!can_buy_influence_in_stage(Stage::Civ, true, false), "Together stage blocks influence buy");

    CHECK(stage_influence_buy_price(Stage::Creature, 50) == 50, "Creature influence buy 1x");
    CHECK(stage_influence_buy_price(Stage::Tribe, 50) == 50, "Tribe influence buy 1x");
    CHECK(stage_influence_buy_price(Stage::Civ, 50) == 500, "Civ influence buy 10x");
    CHECK(stage_influence_buy_price(Stage::Space, 50) == 50000, "Space influence buy 1000x");
    CHECK(stage_influence_buy_price(Stage::Space, 500000) == 99999999, "Space influence buy clamped to 99999999");
    CHECK(stage_influence_buy_price(Stage::Space, 0) == 0, "non-positive base price returns 0");

    // Draft payout scale & raw caps (GD-42)
    CHECK(draft_payout_scale(Stage::Cell) == 1 && draft_raw_payout_cap(Stage::Cell) == 300, "Cell draft 1x cap 300");
    CHECK(draft_payout_scale(Stage::Creature) == 1 && draft_raw_payout_cap(Stage::Creature) == 150, "Creature draft 1x cap 150");
    CHECK(draft_payout_scale(Stage::Tribe) == 10 && draft_raw_payout_cap(Stage::Tribe) == 400, "Tribe draft 10x cap 400");
    CHECK(draft_payout_scale(Stage::Civ) == 100 && draft_raw_payout_cap(Stage::Civ) == 400, "Civ draft 100x cap 400");
    CHECK(draft_display_payout(Stage::Tribe, 400) == 4000, "Tribe draft max display $4,000");
    CHECK(draft_display_payout(Stage::Civ, 400) == 40000, "Civ draft max display $40,000");
    CHECK(draft_display_payout(Stage::Civ, -10) == 0, "negative draft payout displays 0");

    // Fog-of-war helpers
    CHECK(should_show_partner_locator(false, Relation::War), "Together always shows locator");
    CHECK(!should_show_partner_locator(true, Relation::Neutral), "Rivals hides neutral locator");
    CHECK(!should_show_partner_locator(true, Relation::War), "Rivals hides war locator");
    CHECK(should_show_partner_locator(true, Relation::Ally), "Rivals shows allied locator");
    CHECK(near_f(mask_rival_progress_secondary(true, 0, 0, Relation::Neutral, 1234.0f), 1234.0f), "self sees own secondary");
    CHECK(near_f(mask_rival_progress_secondary(true, 0, 1, Relation::Ally, 1234.0f), 1234.0f), "ally sees secondary");
    CHECK(near_f(mask_rival_progress_secondary(true, 0, 1, Relation::Neutral, 1234.0f), 0.0f), "neutral secondary masked");
    CHECK(near_f(mask_rival_progress_secondary(true, 0, 1, Relation::War, 1234.0f), 0.0f), "war secondary masked");

    // Pair index bijection over upper triangle of 4x4
    for (int idx = 0; idx < kRelPairs; idx++) {
        auto [a, b] = pair_from_index(idx);
        CHECK(a < b && pair_index(a, b) == idx && pair_index(b, a) == idx, "pair_index symmetric bijection");
    }
    CHECK(pair_index(2, 2) == -1 && pair_index(4, 0) == -1, "invalid pair_index returns -1");
}

// ============================================================================
// Group 2: Shared rivals_logic.h - 4x4 Symmetric Relations State Machine
// ============================================================================
static void test_shared_relations_state_machine()
{
    printf("[2] shared: 4x4 symmetric relations, 30s decline CD, 2.5s grace, 60s break, 60s peace truce\n");
    using namespace rivals;

    Relations rel;
    std::string ev;

    // Self & invalid player rejection
    CHECK(!rel.apply_action(0, 0, RelAction::DeclareWar, 10.0).empty(), "self war rejected");
    CHECK(!rel.apply_action(4, 1, RelAction::ProposeAlly, 10.0).empty(), "out-of-range actor rejected");

    // Propose Ally -> Decline -> 30 s cooldown -> Re-propose -> Accept
    CHECK(rel.apply_action(0, 1, RelAction::ProposeAlly, 10.0, &ev).empty() && ev == "proposed_ally", "0->1 propose ally");
    CHECK(!rel.apply_action(0, 1, RelAction::ProposeAlly, 10.5).empty(), "duplicate ally proposal rejected");
    CHECK(rel.apply_action(1, 0, RelAction::DeclineAlly, 12.0, &ev).empty() && ev == "declined_ally", "1 declines ally");
    CHECK(!rel.has_proposal(0, 1, ProposalKind::Ally), "declined proposal removed");
    CHECK(!rel.apply_action(0, 1, RelAction::ProposeAlly, 41.9).empty(), "re-propose blocked at 29.9s after decline");
    // Reverse direction (1 -> 0) is NOT blocked by 0's decline cooldown
    CHECK(rel.apply_action(1, 0, RelAction::ProposeAlly, 15.0, &ev).empty() && ev == "proposed_ally", "reverse proposer unaffected by CD");
    CHECK(rel.apply_action(0, 1, RelAction::DeclineAlly, 16.0).empty(), "0 declines 1");
    // At t = 42.0 (exactly 30.0s after t=12.0), 0 can propose again
    CHECK(rel.apply_action(0, 1, RelAction::ProposeAlly, 42.0, &ev).empty() && ev == "proposed_ally", "re-propose allowed at 30.0s");
    CHECK(rel.apply_action(1, 0, RelAction::AcceptAlly, 43.0, &ev).empty() && ev == "allied", "1 accepts ally");
    CHECK(rel.get(0, 1) == Relation::Ally && rel.get(1, 0) == Relation::Ally, "symmetric Ally established");
    CHECK(rel.effective_allied_intel(0, 1) && rel.effective_allied_intel(1, 0), "allied intel active");

    // 2.5 s ally break grace window (BUG-1579)
    CHECK(!rel.apply_action(0, 1, RelAction::BreakAlly, 45.4).empty(), "BreakAlly blocked at 2.4s grace");
    CHECK(!rel.apply_action(0, 1, RelAction::DeclareWar, 46.0).empty(), "direct DeclareWar rejected while allied");
    CHECK(rel.apply_action(0, 1, RelAction::BreakAlly, 45.5, &ev).empty() && ev == "break_pending", "BreakAlly allowed at 2.5s");
    CHECK(!rel.effective_allied_intel(0, 1) && !rel.effective_allied_intel(1, 0), "allied intel revoked immediately on BreakAlly");

    // Initiator cancels own break via ProposeAlly (GD-35)
    CHECK(!rel.apply_action(1, 0, RelAction::ProposeAlly, 50.0).empty(), "non-initiator cannot cancel break");
    CHECK(rel.apply_action(0, 1, RelAction::ProposeAlly, 50.0, &ev).empty() && ev == "break_cancelled", "initiator cancels pending break");
    CHECK(rel.find_break_notice(0, 1) == nullptr && rel.effective_allied_intel(0, 1), "break cleared and intel restored");

    // Break again; betrayed victim (1) waives 60s notice and escalates directly to War in self-defense
    CHECK(rel.apply_action(0, 1, RelAction::BreakAlly, 60.0, &ev).empty() && ev == "break_pending", "0 initiates second break");
    CHECK(!rel.apply_action(0, 1, RelAction::DeclareWar, 65.0).empty(), "betrayer cannot waive own 60s notice");
    CHECK(rel.apply_action(1, 0, RelAction::DeclareWar, 65.0, &ev).empty() && ev == "war", "betrayed victim escalates to War immediately");
    CHECK(rel.get(0, 1) == Relation::War && rel.get(1, 0) == Relation::War, "symmetric War");
    CHECK(rel.find_break_notice(0, 1) == nullptr, "break notice removed on escalation");

    // Separate pair (2, 3): mutual ProposeAlly auto-allies, then 60s BreakAlly expires via tick()
    CHECK(rel.apply_action(2, 3, RelAction::ProposeAlly, 100.0, &ev).empty() && ev == "proposed_ally", "2 proposes ally to 3");
    CHECK(rel.apply_action(3, 2, RelAction::ProposeAlly, 101.0, &ev).empty() && ev == "allied", "mutual ProposeAlly auto-accepts");
    CHECK(rel.apply_action(3, 2, RelAction::BreakAlly, 110.0, &ev).empty() && ev == "break_pending", "3 initiates 60s break");
    CHECK(rel.tick(169.5).empty(), "break not expired at 59.5s");
    CHECK(rel.get(2, 3) == Relation::Ally && near_d(rel.find_break_notice(2, 3)->remaining_secs, 0.5), "remaining_secs = 0.5");
    auto exp = rel.tick(170.0);
    CHECK(exp.size() == 1 && exp[0].a == 2 && exp[0].b == 3 && exp[0].initiator == 3, "break expires at exactly 60s");
    CHECK(rel.get(2, 3) == Relation::War && rel.get(3, 2) == Relation::War, "2-3 now at War");

    // Peace proposal -> Decline -> 30s CD -> Mutual Peace -> 60s Peace Truce blocking DeclareWar
    CHECK(rel.apply_action(0, 1, RelAction::ProposePeace, 200.0, &ev).empty() && ev == "proposed_peace", "0 proposes peace to 1");
    CHECK(rel.apply_action(1, 0, RelAction::DeclinePeace, 202.0, &ev).empty() && ev == "declined_peace", "1 declines peace");
    CHECK(!rel.apply_action(0, 1, RelAction::ProposePeace, 231.5).empty(), "peace re-propose blocked during 30s CD");
    CHECK(rel.apply_action(0, 1, RelAction::ProposePeace, 232.0, &ev).empty() && ev == "proposed_peace", "peace allowed after 30s");
    CHECK(rel.apply_action(1, 0, RelAction::ProposePeace, 233.0, &ev).empty() && ev == "peace", "mutual ProposePeace establishes Neutral");
    CHECK(rel.get(0, 1) == Relation::Neutral && rel.get(1, 0) == Relation::Neutral, "symmetric Neutral after peace");
    CHECK(!rel.apply_action(0, 1, RelAction::DeclareWar, 292.5).empty(), "DeclareWar blocked during 60s peace truce");
    CHECK(!rel.apply_action(1, 0, RelAction::DeclareWar, 292.9).empty(), "peace truce symmetric for both players");
    CHECK(rel.apply_action(0, 1, RelAction::DeclareWar, 293.0, &ev).empty() && ev == "war", "DeclareWar allowed after 60s truce");

    // 4-player independence + clear_player on slot departure
    CHECK(rel.apply_action(0, 2, RelAction::DeclareWar, 300.0).empty(), "0-2 war independent of 0-1 and 2-3");
    CHECK(rel.get(0, 3) == Relation::Neutral && rel.get(1, 2) == Relation::Neutral && rel.get(1, 3) == Relation::Neutral,
          "other pairs remain Neutral");
    rel.clear_player(2);
    CHECK(rel.get(0, 2) == Relation::Neutral && rel.get(2, 3) == Relation::Neutral, "clear_player resets departed pairs");
    CHECK(rel.get(0, 1) == Relation::War, "clear_player preserves unrelated pairs");
}

// ============================================================================
// Group 3: Shared rivals_logic.h - Influence Ledger, Cooldowns & Privacy
// ============================================================================
static void test_shared_influence_and_privacy()
{
    printf("[3] shared: influence ledger, escalating buy cost, carryover cap, 60s NPC CD, privacy\n");
    using namespace rivals;

    Influence inf;
    int32_t cost = 0;
    CHECK(inf.buy_cost(0) == 50, "first buy cost 50");
    CHECK(inf.buy(0, cost) && cost == 50 && inf.balance[0] == 25 && inf.buys[0] == 1, "buy #1: +25 for 50");
    CHECK(inf.buy(0, cost) && cost == 100 && inf.balance[0] == 50 && inf.buys[0] == 2, "buy #2: +25 for 100");
    CHECK(inf.buy(0, cost) && cost == 150 && inf.balance[0] == 75 && inf.buys[0] == 3, "buy #3: +25 for 150");

    // Carryover cap on stage transition (GD-41: max 50, buys reset to 0)
    inf.earn(1, 40);
    inf.reset_stage();
    CHECK(inf.balance[0] == kMaxInfluenceCarryover && inf.balance[0] == 50, "reset_stage caps balance at 50");
    CHECK(inf.balance[1] == 40, "balance <= 50 preserved across stage");
    CHECK(inf.buys[0] == 0 && inf.buy_cost(0) == 50, "buy escalation resets per stage");

    // Protect, TurnAgainst blocked by protection, and 60s per-(actor, action, npc) cooldown
    inf.earn(0, 100);
    inf.earn(1, 100);
    bool validated = false;
    CHECK(!inf.try_spend_protect(1, 0xA001u, 10.0, [&]() { return false; }).empty(), "try_spend_protect rejects failed validation");
    CHECK(inf.balance[1] == 140, "failed protect validation deducts 0 influence");
    CHECK(inf.try_spend_protect(1, 0xA001u, 10.0, [&]() { validated = true; return true; }).empty() && validated,
          "try_spend_protect succeeds and charges 20");
    CHECK(inf.balance[1] == 120 && inf.is_protected(1, 0xA001u, 10.0), "protection active for player 1");
    CHECK(!inf.spend_turn_against(0, 0xA001u, 1, 20.0).empty(), "TurnAgainst blocked by active rival protection");
    CHECK(inf.balance[0] == 150, "blocked TurnAgainst refunds/keeps balance intact");

    // Protection expires after 600s
    CHECK(!inf.tick(609.0) && inf.is_protected(1, 0xA001u, 609.0), "protection active at 599s");
    CHECK(inf.tick(610.0) && !inf.is_protected(1, 0xA001u, 610.0), "protection expires at 600s");

    // TurnAgainst succeeds and sets 60s cooldown only on (0, TurnAgainst, 0xA001)
    CHECK(inf.spend_turn_against(0, 0xA001u, 1, 610.0).empty() && inf.balance[0] == 120, "TurnAgainst succeeds after expiry");
    CHECK(!inf.spend_turn_against(0, 0xA001u, 1, 669.5).empty(), "TurnAgainst blocked during 60s CD");
    CHECK(inf.spend_smooth_over(0, 0xA001u, 615.0).empty() && inf.balance[0] == 95, "SmoothOver has separate action CD");
    CHECK(!inf.spend_smooth_over(0, 0xA001u, 674.9).empty(), "SmoothOver blocked during its own 60s CD");
    CHECK(inf.spend_turn_against(0, 0xA002u, 1, 615.0).empty(), "different NPC has independent CD");
    CHECK(inf.spend_turn_against(0, 0xA001u, 1, 670.0).empty(), "TurnAgainst ready again at 60s");

    // Privacy filters (DESIGN-07)
    CHECK(should_receive_influence_event(InfluenceAction::Buy, 0, 255, 0), "actor receives own Buy");
    CHECK(!should_receive_influence_event(InfluenceAction::Buy, 0, 255, 1), "rival does not receive Buy");
    CHECK(!should_receive_influence_event(InfluenceAction::Protect, 0, 255, 1), "rival does not receive Protect");
    CHECK(!should_receive_influence_event(InfluenceAction::SmoothOver, 0, 255, 1), "rival does not receive SmoothOver");
    CHECK(should_receive_influence_event(InfluenceAction::TurnAgainst, 0, 1, 0), "actor receives TurnAgainst");
    CHECK(should_receive_influence_event(InfluenceAction::TurnAgainst, 0, 1, 1), "targeted rival receives TurnAgainst");
    CHECK(!should_receive_influence_event(InfluenceAction::TurnAgainst, 0, 1, 2), "third party does not receive TurnAgainst");
    CHECK(should_show_protection_timer(0, 0, Relation::Neutral), "owner sees own protection timer");
    CHECK(should_show_protection_timer(1, 0, Relation::Ally), "ally sees protection timer");
    CHECK(!should_show_protection_timer(1, 0, Relation::Neutral), "neutral hidden from protection timer");
    CHECK(!should_show_protection_timer(1, 0, Relation::War), "war enemy hidden from protection timer");
}

// ============================================================================
// Group 4: Shared rivals_logic.h - 2p/3p/4p Catch-Up, Unanimity Skip & Leave
// ============================================================================
static void test_shared_race_catchup_2p_3p_4p()
{
    printf("[4] shared: 2p/3p/4p catch-up timers, unanimity skip, disconnect promotion, reload reconcile\n");
    using namespace rivals;

    // 2p: #1 finishes -> catch-up starts; #2 finishes -> catch-up ends immediately
    {
        Race r;
        r.reset(Stage::Cell);
        r.players[0].present = true;
        r.players[1].present = true;
        CHECK(r.report_complete(1, 2, 120.0, 10.0) == 1, "2p: player 1 finishes #1");
        CHECK(r.winner == 1 && r.catchup_active && !r.stage_finished && near_d(r.catchup_remaining_secs, 120.0),
              "2p: catch-up started for 120s");
        CHECK(r.report_complete(1, 2, 120.0, 15.0) == 1, "2p: duplicate complete returns existing rank 1");
        CHECK(r.report_complete(0, 2, 120.0, 40.0) == 2, "2p: player 0 finishes #2");
        CHECK(!r.catchup_active && r.stage_finished && r.winner == 1, "2p: all finished ends catch-up immediately");
    }

    // 3p: #1 finishes -> catch-up starts; #2 skips, #3 does not -> keep running; #3 leaves -> unanimity skip!
    {
        Race r;
        r.reset(Stage::Creature);
        r.players[0].present = r.players[1].present = r.players[2].present = true;
        CHECK(r.report_complete(0, 3, 180.0, 100.0) == 1, "3p: p0 finishes #1");
        bool skip[kMaxPlayers] = {false, true, false, false};
        CHECK(!all_remaining_catchup_skipped(r, skip), "3p: unanimity requires p2 skip too");
        skip[2] = true;
        CHECK(all_remaining_catchup_skipped(r, skip), "3p: both unfinished players skipped -> end early");
        // Reset skip[2], test p2 leaving instead: p1 still unfinished and not skipped -> catchup continues
        skip[2] = false;
        skip[1] = false;
        CHECK(!r.on_player_leave(2, 2), "3p: p2 leaves, p1 unfinished -> catch-up continues");
        // Now p1 finishes -> catch-up ends immediately
        CHECK(r.report_complete(1, 2, 180.0, 150.0) == 2, "3p: p1 finishes #2");
        CHECK(!r.catchup_active && r.stage_finished, "3p: all remaining finished ends catch-up");
    }

    // 4p: #1 finishes, #2 finishes, #1 leaves -> clear_player promotes #2->#1 and keeps rank1_claimed
    {
        Race r;
        r.reset(Stage::Tribe);
        for (int i = 0; i < 4; i++)
            r.players[i].present = true;
        CHECK(r.report_complete(2, 4, 200.0, 50.0) == 1, "4p: p2 #1");
        CHECK(r.report_complete(3, 4, 200.0, 70.0) == 2, "4p: p3 #2");
        r.clear_player(2);
        CHECK(r.players[3].finish_rank == 1 && r.winner == 3 && r.rank1_claimed, "4p: clearing #1 promotes #2 to #1");
        // Now clear p3 too (0 finishers remain): rank1_claimed resets so next finisher gets #1 (DESIGN-11)
        r.clear_player(3);
        CHECK(r.finished_count == 0 && !r.rank1_claimed && !r.catchup_active && r.winner == 255,
              "4p: clearing last finisher resets rank1_claimed and catch-up");
        CHECK(r.report_complete(0, 2, 200.0, 90.0) == 1, "4p: next finisher earns #1 after reset");
        CHECK(!r.tick(289.0) && r.catchup_active && near_d(r.catchup_remaining_secs, 1.0), "4p: catch-up 1s left");
        CHECK(r.tick(290.0) && !r.catchup_active && r.stage_finished && r.winner == 0, "4p: catch-up expires cleanly");
    }

    // BUG-2193: 4p drop 2nd then 1st keeps original 3rd at rank 1 and awards 4th finisher rank 2
    {
        Race r;
        r.reset(Stage::Creature);
        for (int i = 0; i < 4; i++)
            r.players[i].present = true;
        CHECK(r.report_complete(1, 4, 200.0, 10.0) == 1, "BUG-2193: p1 #1");
        CHECK(r.report_complete(2, 4, 200.0, 20.0) == 2, "BUG-2193: p2 #2");
        CHECK(r.report_complete(3, 4, 200.0, 30.0) == 3, "BUG-2193: p3 #3");
        r.clear_player(2);
        CHECK(r.players[1].finish_rank == 1 && r.players[3].finish_rank == 2 && r.winner == 1 && r.rank1_claimed,
              "BUG-2193: clearing #2 compacts #3 -> #2");
        r.clear_player(1);
        CHECK(r.players[3].finish_rank == 1 && r.winner == 3 && r.rank1_claimed,
              "BUG-2193: clearing #1 promotes original #3 -> #1");
        CHECK(r.report_complete(0, 2, 200.0, 40.0) == 2 && r.winner == 3 && r.stage_finished,
              "BUG-2193: 4th finisher gets #2 behind original #3");
    }

    // Unfinished player leaves -> remaining all finished ends catch-up immediately
    {
        Race r;
        r.reset(Stage::Civ);
        r.players[0].present = r.players[1].present = r.players[2].present = true;
        CHECK(r.report_complete(0, 3, 300.0, 10.0) == 1, "p0 finishes #1");
        CHECK(r.report_complete(1, 3, 300.0, 20.0) == 2, "p1 finishes #2");
        CHECK(r.on_player_leave(2, 2), "last unfinished player leaving ends catch-up immediately");
        CHECK(!r.catchup_active && r.stage_finished && r.winner == 0, "stage_finished set with p0 winner");
    }

    // CC-26: reconcile_persisted_race_state on save reload
    {
        Race r;
        r.reset(Stage::Tribe);
        r.players[0].present = true;
        r.players[0].finish_rank = 1;
        r.players[1].present = true;
        r.players[1].finish_rank = 2;
        r.rank1_claimed = true;
        r.finished_count = 2;
        r.winner = 255;
        reconcile_persisted_race_state(r, 2, 300.0, 1000.0);
        CHECK(r.stage_finished && !r.catchup_active && r.winner == 0, "reconcile marks stage_finished when all present finished");
    }
    {
        Race r;
        r.reset(Stage::Tribe);
        r.players[0].present = true;
        r.players[0].finish_rank = 1;
        r.players[1].present = true;
        r.players[1].finish_rank = 0;
        r.rank1_claimed = true;
        r.finished_count = 1;
        r.winner = 0;
        reconcile_persisted_race_state(r, 2, 180.0, 500.0);
        CHECK(!r.stage_finished && r.catchup_active && near_d(r.catchup_ends_at, 680.0),
              "reconcile opens catch-up when #1 present and unfinished players remain");
    }

    // State::on_stage_enter editor round-trip vs force_reset and shift_timers
    {
        State st;
        bool pres[kMaxPlayers] = {true, true, false, false};
        CHECK(st.on_stage_enter(Stage::Civ, pres), "enter Civ resets race");
        st.race.report_complete(0, 2, 120.0, 100.0);
        CHECK(!st.on_stage_enter(Stage::Civ, pres, false), "same-stage editor return does not reset race");
        CHECK(st.race.catchup_active, "catchup survives editor round-trip");
        st.shift_timers(5.0); // clamped to 1.0s max per call (GD-03)
        CHECK(near_d(st.race.catchup_ends_at, 221.0), "shift_timers clamps dt to 1.0s");
        CHECK(st.on_stage_enter(Stage::Civ, pres, true), "force_reset resets race on different world/save");
        CHECK(!st.race.catchup_active && st.race.winner == 255, "force_reset cleared race");
    }
}

// ============================================================================
// Group 5: Shared rivals_logic.h - Draft Picks, Caps & Pending Payout Delivery
// ============================================================================
static void test_shared_draft_lifecycle()
{
    printf("[5] shared: draft picks (GD-42 finisher >= non-finisher), payout cap, stage-scoped delivery\n");
    using namespace rivals;

    CHECK(Draft::compute_picks(3, 1) == 0, "winner gets 0 draft picks");
    CHECK(Draft::compute_picks(3, 2) == 3, "2nd place gets full 3 picks");
    CHECK(Draft::compute_picks(3, 3) == 3, "3rd place gets full 3 picks");
    CHECK(Draft::compute_picks(3, 0) == 2, "non-finisher gets base-1 (2) picks");
    CHECK(Draft::compute_picks(1, 0) == 1, "non-finisher with base=1 still gets 1 pick");
    CHECK(Draft::compute_picks(0, 2) == 0, "base=0 disables draft");

    Draft d;
    std::vector<Draft::Item> items = {
        {101, 1, "Part A"}, {102, 1, "Part B"}, {103, 1, "Part C"}, {104, 1, "Part D"},
    };
    uint8_t ranks[kMaxPlayers] = {1, 2, 0, 0};
    bool pres[kMaxPlayers] = {true, true, true, false};
    CHECK(d.start(Stage::Creature, 0, items, 3, ranks, pres, 10.0), "Creature draft started for 3p");
    CHECK(d.players[0].picks_left == 0 && d.players[0].done, "winner has 0 picks");
    CHECK(d.players[1].picks_left == 3 && !d.players[1].done, "2nd finisher gets 3 picks");
    CHECK(d.players[2].picks_left == 2 && !d.players[2].done, "non-finisher gets 2 picks");

    // Creature draft raw payout cap = 150 (1st pick = 100, 2nd pick = 50 capped from 150, 3rd+ = 0)
    int32_t pay = -1;
    CHECK(d.pick(1, 101, &pay).empty() && pay == 100, "1st pick pays 100");
    CHECK(!d.pick(1, 101, &pay).empty(), "duplicate item pick rejected");
    CHECK(!d.pick(0, 102, &pay).empty(), "winner cannot pick");
    CHECK(!d.pick(1, 999, &pay).empty(), "unknown item rejected");
    CHECK(d.pick(2, 101, &pay).empty() && pay == 50, "2nd pick capped at remaining 50 (cap 150)");
    CHECK(d.pick(1, 102, &pay).empty() && pay == 0, "3rd pick pays 0 after cap hit");
    CHECK(d.winner_payout == 150 && d.pending_payout[0] == 150, "total winner payout capped at 150");
    CHECK(d.skip(1).empty() && d.players[1].done && d.active, "p1 skip keeps draft active for p2");
    CHECK(d.skip(2).empty() && !d.active, "last picker skipping closes draft");

    // Stage-scoped payout delivery prevents Creature payout from leaking into Civ
    CHECK(d.take_pending_payout_for(Stage::Civ, 0) == 0, "wrong stage cannot consume Creature payout");
    CHECK(d.take_pending_payout_for(Stage::Creature, 0) == 150, "matching stage consumes Creature payout once");
    CHECK(d.take_pending_payout_for(Stage::Creature, 0) == 0, "second consume returns 0");

    // BUG-2198: pending_payout_stage replicates over wire::rivals::Snapshot and resets to None on zero
    {
        State host, guest;
        uint8_t r2[kMaxPlayers] = {2, 1, 0, 0};
        bool p2[kMaxPlayers] = {true, true, false, false};
        CHECK(host.draft.start(Stage::Tribe, 1, {{1, 1, "Axe"}}, 1, r2, p2, 10.0), "BUG-2198 equiv: Tribe draft");
        CHECK(host.draft.pick(0, 1).empty(), "BUG-2198 equiv: pick credits winner");
        auto sn = wire::rivals::Snapshot::from_state(host, 10.0);
        net::Writer w;
        sn.write(w);
        net::Reader r(w.data.data(), w.data.size());
        wire::rivals::Snapshot dec;
        CHECK(dec.read(r) && r.left() == 0 && dec.has_pending_payout_stage, "BUG-2198 equiv: wire roundtrip");
        dec.apply_to(guest, 10.0);
        CHECK(guest.draft.take_pending_payout_for(Stage::Creature, 1) == 0 &&
                  guest.draft.take_pending_payout_for(Stage::Tribe, 1) == 100 &&
                  guest.draft.pending_payout_stage[1] == Stage::None,
              "BUG-2198 equiv: guest rejects Creature claim and pays Tribe once");
    }
}

// ============================================================================
// Group 6: Shared rivals_logic.h - Chronicle Scoring, 32-Entry Eviction & Slot Reuse
// ============================================================================
static void test_shared_chronicle_eviction_and_slot_reuse()
{
    printf("[6] shared: chronicle scoring, kMaxChronicleHistory=32 eviction tie-breaks, slot reuse\n");
    using namespace rivals;

    Chronicle chr;
    // Player 0 gets a Stage win (100 pts) + 100 pts of NPC bonuses; Player 1 gets 200 pts with 0 stage wins
    chr.add_points(0, Stage::Cell, kPtsStageWin, "stage win");
    chr.add_points(0, Stage::Tribe, 100, "extra");
    chr.add_points(1, Stage::Tribe, 200, "npc allies");
    CHECK(chr.totals[0] == 200 && chr.totals[1] == 200, "p0 and p1 tied on total points");
    CHECK(chr.leader_id() == 0, "stage_wins breaks total tie in favor of p0");

    // Push 40 entries (> kMaxChronicleHistory=32) so p0's original "stage win" entry is evicted from FIFO history!
    for (int i = 0; i < 40; i++) {
        chr.add_points(2, Stage::Civ, 1, "minor");
    }
    CHECK((int)chr.history.size() == kMaxChronicleHistory, "history capped at 32 entries");
    CHECK(chr.stage_wins[0] == 1 && chr.stage_wins[1] == 0, "explicit stage_wins survives 32-entry eviction");
    CHECK(chr.leader_id() == 0, "p0 still wins tie-break after history eviction (CC-27)");

    // Now give p1 Galaxy Core finisher (+150) and p0 +150 non-core points -> tied at 350, Core beats stage_wins!
    chr.add_points(1, Stage::Space, kPtsGalaxyCore, "galaxy core");
    chr.add_points(0, Stage::Space, kPtsGalaxyCore, "colonies");
    for (int i = 0; i < 35; i++)
        chr.add_points(3, Stage::Space, 1, "filler");
    CHECK(chr.totals[0] == 350 && chr.totals[1] == 350, "p0 and p1 tied at 350");
    CHECK(chr.core_finisher[1] && !chr.core_finisher[0], "core_finisher flag survives 32-entry eviction");
    CHECK(chr.leader_id() == 1, "Galaxy Core finisher beats stage_wins on equal totals");

    // Exact multi-way tie (equal points, equal core, equal stage_wins) -> returns -1 / 255 (never slot 0 bias!)
    Chronicle tie;
    tie.add_points(0, Stage::Cell, 100, "stage win");
    tie.add_points(2, Stage::Creature, 100, "stage win");
    tie.add_points(3, Stage::Tribe, 100, "stage win");
    CHECK(tie.leader_id() == -1 && tie.leader() == 255, "3-way true tie returns -1 / 255");
    // 3-way point tie where p2 & p3 have 1 win and p1 has 0 wins -> still tied between p2 & p3 (-1), then p3 wins another stage -> p3 wins
    Chronicle tie3;
    tie3.add_points(0, Stage::Cell, 200, "colonies");
    tie3.add_points(1, Stage::Cell, 100, "stage win");
    tie3.add_points(1, Stage::Tribe, 100, "allies");
    tie3.add_points(2, Stage::Creature, 100, "stage win");
    tie3.add_points(2, Stage::Tribe, 100, "allies");
    CHECK(tie3.leader_id() == -1, "3-way total tie with two 1-win leaders returns -1");
    tie3.add_points(2, Stage::Civ, 100, "stage win");
    tie3.add_points(1, Stage::Civ, 100, "colonies");
    tie3.add_points(0, Stage::Civ, 100, "colonies");
    for (int i = 0; i < 36; i++)
        tie3.add_points(3, Stage::Civ, 1, "evict");
    CHECK(tie3.totals[0] == 300 && tie3.totals[1] == 300 && tie3.totals[2] == 300 && tie3.leader_id() == 2,
          "3-way tie at 300 broken by stage_wins (2 > 1 > 0) even after 32-entry eviction");

    // Award stage placements (1st=100, 2nd=60, 3rd=35, 4th=0)
    Chronicle pl;
    uint8_t ranks[kMaxPlayers] = {3, 1, 4, 2};
    pl.award_stage_placements(Stage::Civ, ranks);
    CHECK(pl.totals[1] == kPtsStageWin && pl.totals[3] == kPtsSecond &&
              pl.totals[0] == kPtsThird && pl.totals[2] == 0,
          "award_stage_placements awards 100/60/35/0");
    CHECK(pl.stage_wins[1] == 1 && pl.leader_id() == 1, "1st place recorded as stage win and leader");

    // Slot reuse via State::clear_player_slot (BUG-2014 / CC-27)
    State st;
    st.chronicle.add_points(1, Stage::Cell, 100, "stage win");
    st.chronicle.history.back().player_key = "guest_alice";
    st.chronicle.add_points(1, Stage::Space, 150, "galaxy core");
    st.chronicle.history.back().player_key = "guest_alice";
    st.clear_player_slot(1);
    CHECK(st.chronicle.totals[1] == 0 && st.chronicle.stage_wins[1] == 0 && !st.chronicle.core_finisher[1],
          "clear_player_slot zeroes totals, stage_wins, core_finisher for slot 1");
    CHECK(st.chronicle.history.size() == 2 && st.chronicle.history[0].player_id == 255 &&
              st.chronicle.history[0].player_key == "guest_alice",
          "clear_player_slot detaches player_id=255 while keeping player_key");
    // Returning Alice joins slot 3; remap_history_ids reattaches her entries
    PersistedWorld::remap_history_ids(st.chronicle.history, {{"guest_alice", 3}});
    CHECK(st.chronicle.history[0].player_id == 3 && st.chronicle.history[1].player_id == 3,
          "remap_history_ids restores slot 3 for returning player_key");

    // BUG-2197: Snapshot wire roundtrip preserves evicted stage_wins & core_finisher and clears explicit zeros
    {
        State host, guest;
        host.chronicle.add_points(0, Stage::Cell, kPtsStageWin, "stage win");
        host.chronicle.add_points(1, Stage::Cell, kPtsSecond, "2nd place");
        host.chronicle.add_points(1, Stage::Creature, kPtsWarWon, "war won");
        for (int i = 0; i < 16; i++) {
            host.chronicle.add_points(0, Stage::Space, kPtsSpaceColony, "colony");
            host.chronicle.add_points(1, Stage::Space, kPtsSpaceColony, "colony");
        }
        auto sn = wire::rivals::Snapshot::from_state(host, 10.0);
        net::Writer w;
        sn.write(w);
        net::Reader r(w.data.data(), w.data.size());
        wire::rivals::Snapshot dec;
        CHECK(dec.read(r) && r.left() == 0 && dec.has_chronicle_tiebreak, "BUG-2197 equiv: trailer roundtrip");
        guest.chronicle.core_finisher[1] = true; // stale flag that explicit zero must wipe
        dec.apply_to(guest, 10.0);
        CHECK(host.chronicle.leader() == 0 && guest.chronicle.leader() == 0 && !guest.chronicle.core_finisher[1] &&
                  guest.chronicle.stage_wins[0] == 1 && guest.chronicle.stage_wins[1] == 0,
              "BUG-2197 equiv: host and guest agree on evicted tie-break and clear stale zeros");
    }
}

// ============================================================================
// Group 7: Shared rivals_logic.h - PersistedWorld Roundtrip, Offline Timers & Handoff
// ============================================================================
static void test_shared_persistence_and_handoff()
{
    printf("[7] shared: PersistedWorld save/reload, offline timer ticking, key adopt, world/handoff open\n");
    using namespace rivals;

    PersistedWorld pw;
    CHECK(!pw.has_non_default_data() && !pw.should_write(false) && pw.should_write(true),
          "should_write writes default only when overwriting existing record");

    pw.config.apply_preset(Preset::Custom);
    pw.config.set_stage_mode(Stage::Cell, StageMode::Rivals);
    pw.config.set_stage_mode(Stage::Civ, StageMode::Rivals);
    pw.config.set_stage_mode(Stage::Space, StageMode::Rivals);
    pw.config.catchup_secs = 240;
    pw.config.draft_picks = 4;
    pw.config.base_distance = BaseDistance::Far;
    pw.rel_by_key[PersistedWorld::norm_pair("k_host", "k_g1")] = Relation::Ally;
    pw.rel_by_key[PersistedWorld::norm_pair("k_host", "k_g2")] = Relation::War;
    pw.chronicle_by_key["k_host"] = 260;
    pw.chronicle_by_key["k_g1"] = 260;
    pw.stage_wins_by_key["k_host"] = 2;
    pw.core_finisher_by_key["k_g1"] = true;
    pw.history.push_back({Stage::Cell, 0, 100, "stage win", "k_host"});
    pw.history.push_back({Stage::Space, 1, 150, "galaxy core", "k_g1"});
    pw.inf_by_key["k_host"] = {45, 2, Stage::Civ};
    pw.protections_by_key.push_back({"k_g1", 0xCAFEBABEu, 125.5});
    pw.break_notices_by_key.push_back({"k_g1", "k_host", "k_g1", 40.0});
    pw.finish_rank_by_key["k_host"] = {Stage::Cell, 1};
    pw.finish_rank_by_key["k_g1"] = {Stage::Cell, 2};
    pw.payout_by_key["k_host"] = {Stage::Civ, 250};
    pw.race_catchup = {Stage::Civ, 1.5, false, true};

    auto blob = pw.encode();
    PersistedWorld dec;
    CHECK(dec.decode(blob), "PersistedWorld decode succeeds");
    CHECK(dec.race_catchup.valid && dec.race_catchup.stage == Stage::Civ && !dec.race_catchup.stage_finished &&
              near_d(dec.race_catchup.remaining_secs, 1.5, 0.11),
          "BUG-2211: persisted catch-up remaining time roundtrips");
    CHECK(dec.config == pw.config, "config roundtrips exactly");
    CHECK(dec.rel_by_key.at(PersistedWorld::norm_pair("k_host", "k_g1")) == Relation::Ally, "Ally rel roundtrips");
    CHECK(dec.rel_by_key.at(PersistedWorld::norm_pair("k_host", "k_g2")) == Relation::War, "War rel roundtrips");
    CHECK(dec.chronicle_by_key["k_host"] == 260 && dec.chronicle_by_key["k_g1"] == 260, "chronicle totals roundtrip");
    CHECK(dec.stage_wins_by_key["k_host"] == 2 && dec.core_finisher_by_key["k_g1"], "CC-27 tie-break counters roundtrip");
    CHECK(dec.history.size() == 2 && dec.history[1].player_key == "k_g1" && dec.history[1].reason == "galaxy core",
          "keyed history roundtrips");
    CHECK(dec.inf_by_key["k_host"].balance == 45 && dec.inf_by_key["k_host"].buys == 2 &&
              dec.inf_by_key["k_host"].stage == Stage::Civ,
          "influence state roundtrips");
    CHECK(dec.protections_by_key.size() == 1 && dec.protections_by_key[0].npc_id == 0xCAFEBABEu &&
              near_d(dec.protections_by_key[0].remaining_secs, 125.5, 0.11),
          "protection roundtrips");
    CHECK(dec.break_notices_by_key.size() == 1 && near_d(dec.break_notices_by_key[0].remaining_secs, 40.0, 0.11),
          "break notice roundtrips");
    CHECK(dec.finish_rank_by_key["k_host"].stage == Stage::Cell && dec.finish_rank_by_key["k_host"].rank == 1,
          "finish ranks roundtrip across finished stages");
    CHECK(dec.payout_by_key["k_host"].stage == Stage::Civ && dec.payout_by_key["k_host"].amount == 250,
          "pending payout roundtrips");

    // Offline timer ticking: k_g1 offline -> break expires to War after 40s, protection ticks down
    std::map<std::string, uint8_t> online = {{"k_host", 0}};
    CHECK(!dec.tick_offline_timers(20.0, online), "no expiry at 20s");
    CHECK(near_d(dec.break_notices_by_key[0].remaining_secs, 20.0, 0.11), "offline break ticked down by 20s");
    CHECK(dec.tick_offline_timers(25.0, online), "offline break expired at 45s total");
    CHECK(dec.break_notices_by_key.empty(), "expired offline break removed");
    CHECK(dec.rel_by_key.at(PersistedWorld::norm_pair("k_host", "k_g1")) == Relation::War,
          "expired offline break transitions persisted relation to War");
    CHECK(dec.tick_offline_timers(90.0, online) && dec.protections_by_key.empty(),
          "offline protection expires after remaining duration");

    // Key adoption moves all persisted fields
    dec.payout_by_key["k_old"] = {Stage::Civ, 100};
    dec.stage_wins_by_key["k_old"] = 3;
    dec.core_finisher_by_key["k_old"] = true;
    dec.adopt_key("k_old", "k_host");
    CHECK(dec.payout_by_key["k_host"].amount == 350 && dec.payout_by_key.count("k_old") == 0, "adopt_key merges same-stage payout");
    CHECK(dec.stage_wins_by_key["k_host"] == 3 && dec.core_finisher_by_key["k_host"], "adopt_key merges tie-break counters");

    // World open / handoff / host-start classifiers
    CHECK(classify_world_open(true, 10, 2, 100) == WorldOpenAction::LoadStored, "existing rivals record loads stored");
    CHECK(classify_world_open(false, 5, 0, 0) == WorldOpenAction::SuppressTogetherSave, "existing non-rivals save suppresses lobby rivals");
    CHECK(classify_world_open(false, 0, 0, 0) == WorldOpenAction::ApplyLobbyConfig, "brand-new world applies lobby config");
    CHECK(classify_handoff_import(false, false, true) == HandoffImportAction::DeferUntilStoreOpen, "handoff defers before store open");
    CHECK(classify_handoff_import(true, true, true) == HandoffImportAction::DiscardExistingRecord, "existing record discards handoff");
    CHECK(classify_handoff_import(true, false, true) == HandoffImportAction::ApplyNow, "open store without rec applies handoff");
    CHECK(classify_handoff_import(true, false, false) == HandoffImportAction::None, "no pending handoff -> None");
    CHECK(should_apply_persisted_on_host_start(true, false, 42, 42, false, false), "offline->host on matching open store applies");
    CHECK(!should_apply_persisted_on_host_start(true, false, 42, 42, true, false), "together suppressed blocks apply");
    CHECK(!should_apply_persisted_on_host_start(true, false, 42, 42, false, true), "already applied blocks re-apply");
}

// ============================================================================
// Group 8: Cell Rivals - Diet, Signed Own-Wallet DNA Carryover & Creature Twins
// ============================================================================
static void test_cell_diet_and_signed_dna_carryover()
{
    printf("[8] cell_rivals: diet tracking, signed Own-Wallet DNA carryover (+/- deltas), Creature twins\n");
    using namespace cell_rivals_logic;

    // ProgressMsg optional plant diet codec & clamping plant <= food
    {
        net::Writer w;
        write_progress(w, {350, 120, 0x004Cu, 210});
        net::Reader r(w.data.data(), w.data.size());
        ProgressMsg out{};
        CHECK(read_progress(r, out) && out.food == 350 && out.dna == 120 && out.parts_mask == 0x004Cu && out.plant == 210,
              "ProgressMsg roundtrips with plant diet");
    }
    {
        // Legacy peer omits plant -> out.plant == -1
        net::Writer w;
        write_progress(w, {350, 120, 0x004Cu, -1});
        net::Reader r(w.data.data(), w.data.size());
        ProgressMsg out{};
        CHECK(read_progress(r, out) && out.plant == -1, "legacy ProgressMsg without plant yields plant=-1");
    }
    {
        // Malformed plant > food clamps plant to food
        net::Writer w;
        w.u32(100);
        w.u32(50);
        w.u16(0x0004u);
        w.u32(250);
        net::Reader r(w.data.data(), w.data.size());
        ProgressMsg out{};
        CHECK(read_progress(r, out) && out.plant == 100, "plant > food clamps to food");
    }

    // Signed progress spent encoding (BUG-1903): negative refund (high bit), positive, missing 0xFFFFFFFF
    {
        net::Writer w;
        write_progress_spent(w, -45);
        write_progress_spent(w, 0);
        write_progress_spent(w, 1250);
        write_progress_spent(w, std::nullopt);
        write_progress_spent(w, -kMaxDna);
        write_progress_spent(w, kMaxDna);
        write_progress_spent(w, kMaxDna + 1); // out of range -> missing sentinel
        net::Reader r(w.data.data(), w.data.size());
        CHECK(read_progress_spent(r) == std::optional<int32_t>(-45), "negative spent (-45) roundtrips");
        CHECK(read_progress_spent(r) == std::optional<int32_t>(0), "zero spent roundtrips");
        CHECK(read_progress_spent(r) == std::optional<int32_t>(1250), "positive spent roundtrips");
        CHECK(!read_progress_spent(r).has_value(), "missing spent encodes as 0xFFFFFFFF -> nullopt");
        CHECK(read_progress_spent(r) == std::optional<int32_t>(-kMaxDna), "min negative spent roundtrips");
        CHECK(read_progress_spent(r) == std::optional<int32_t>(kMaxDna), "max positive spent roundtrips");
        CHECK(!read_progress_spent(r).has_value(), "out-of-range spent encodes as nullopt");
        // Reject raw 0x80000000 (negative zero) as invalid
        net::Writer bad;
        bad.u32(0x80000000u);
        net::Reader br(bad.data.data(), bad.data.size());
        CHECK(!read_progress_spent(br).has_value(), "raw 0x80000000 rejected as nullopt");
    }

    // Host unlock spent adjustment (GD-53): adds unearned DNAForFood windfall, preserves negative part-sell refund
    CHECK(host_unlock_adjusted_spent(50, 100, 200) == 150, "windfall +100 added to spent");
    CHECK(host_unlock_adjusted_spent(-20, 100, 200) == 80, "negative spent preserves -20 part-sell credit");
    CHECK(host_unlock_adjusted_spent(180, 100, 200) == 200, "adjusted spent capped at dna_after");
    CHECK(clamp_spent_after_rollback(-15, 0) == -15, "food rollback preserves negative spent");
    CHECK(clamp_spent_after_rollback(90, 60) == 60, "food rollback caps positive spent at dna_for_food");

    // Signed Cell->Creature DNA carryover math (positive, negative, zero, clamp, NaN)
    int32_t delta = 0;
    CHECK(near_f(compute_carryover_creature_dna(150.0f, 80, 30, &delta), 200.0f) && delta == 50,
          "positive carryover delta (+50) increases Creature DNA");
    CHECK(near_f(compute_carryover_creature_dna(150.0f, 20, 95, &delta), 75.0f) && delta == -75,
          "negative carryover delta (-75) decreases Creature DNA");
    CHECK(near_f(compute_carryover_creature_dna(30.0f, 0, 100, &delta), 0.0f) && delta == -100,
          "negative carryover clamps Creature DNA floor at 0");
    CHECK(near_f(compute_carryover_creature_dna(100.0f, 50, 50, &delta), 100.0f) && delta == 0,
          "equal leftover DNA produces 0 delta");
    CHECK(near_f(compute_carryover_creature_dna(std::numeric_limits<float>::quiet_NaN(), 75, 10, &delta), 75.0f),
          "NaN current DNA falls back to guest leftover DNA");

    // Signed CellCarryoverAck wire codec (negative and positive deltas)
    for (int32_t d : {-kMaxDna, -250, -1, 0, 1, 325, kMaxDna}) {
        net::Writer w;
        write_cell_carryover_ack(w, d);
        net::Reader r(w.data.data(), w.data.size());
        int32_t out_d = 999999;
        CHECK(read_cell_carryover_ack(r, out_d) && out_d == d, "signed CellCarryoverAck delta roundtrips");
    }
    {
        net::Writer bad;
        bad.u32((uint32_t)(kMaxDna + 50));
        net::Reader br(bad.data.data(), bad.data.size());
        int32_t out_d = 0;
        CHECK(!read_cell_carryover_ack(br, out_d), "out-of-range positive CellCarryoverAck rejected");
    }

    // Creature twin delta mapping (12 twins across slots 2..11; slot 11 Eyes maps to 3 twins)
    {
        uint16_t guest_mask = (uint16_t)((1u << 11) | (1u << 5)); // Eyes (3 twins) + Poison (1 twin)
        // Currently unlocked: bit 3 (Electric, slot 6) + bit 0 (first Eyes twin)
        uint16_t cur_bits = (uint16_t)((1u << 0) | (1u << 3));
        std::vector<uint32_t> to_unlock, to_lock;
        compute_creature_twin_deltas(guest_mask, cur_bits, to_unlock, to_lock);
        CHECK(to_unlock.size() == 3, "unlocks remaining 2 Eyes twins + Poison twin");
        CHECK(to_lock.size() == 1 && to_lock[0] == 0x4908E576u, "locks Host-only Electric twin");
    }

    // CellCarryoverLedger delivery, draft part merge, disconnect retry, and ACK
    {
        CellCarryoverLedger led;
        led.record_host((1u << 2) | (1u << 6) | (1u << 12), 180); // slot 12 masked off
        led.record_guest("g1", (1u << 3) | (1u << 5), 40);
        led.add_guest_part("g1", 10); // Cell draft unlocked Jet
        CellCarryoverMsg msg{};
        CHECK(led.peek_delivery(1, "g1", msg), "ledger prepares delivery for g1");
        CHECK(msg.host_parts_mask == ((1u << 2) | (1u << 6)), "host mask excludes unused slot 12");
        CHECK(msg.guest_parts_mask == ((1u << 3) | (1u << 5) | (1u << 10)), "guest mask merges draft part");
        CHECK(msg.guest_leftover_dna == 40 && msg.host_leftover_dna == 180, "leftover DNA carried");
        led.mark_sent(1, "g1");
        CHECK(!led.peek_delivery(1, "g1", msg), "in-flight prevents duplicate send");
        led.on_slot_disconnect(1);
        CHECK(led.peek_delivery(2, "g1", msg), "rejoin on new slot 2 re-delivers unacked carryover");
        led.mark_sent(2, "g1");
        CHECK(!led.ack(1, "g1"), "wrong slot ACK rejected");
        CHECK(led.ack(2, "g1"), "matching slot ACK consumes carryover");
        CHECK(!led.peek_delivery(2, "g1", msg), "acked carryover cleared");
    }
}

// ============================================================================
// Group 9: Cell Rivals - Rejoin Restore Latch, Exact Restore & Rollback Tracker
// ============================================================================
static void test_cell_rejoin_restore_latch_and_rollbacks()
{
    printf("[9] cell_rivals: rejoin restore latch, exact restore, equal restore, rollback tracker\n");
    using namespace cell_rivals_logic;

    // CellProgressMemory remembers max food/plant/parts/kills and lowers on rollback
    CellProgressMemory mem;
    mem.remember("alice", 300, (1u << 2) | (1u << 5), 1, 180);
    mem.remember("alice", 200, (1u << 8), 0, 50); // lower food keeps 300/180, unions parts!
    const auto* e = mem.find("alice");
    CHECK(e && e->food == 300 && e->plant == 180 && e->parts_mask == ((1u << 2) | (1u << 5) | (1u << 8)) && e->kills == 1,
          "CellProgressMemory keeps high-water food/plant/kills and unions parts");
    mem.apply_rollback("alice", 50, true);
    CHECK(e->food == 250 && e->plant == 130, "plant rollback reduces both food and plant");
    mem.apply_rollback("alice", 150, false);
    CHECK(e->food == 100 && e->plant == 100, "meat rollback clamps plant <= new food");

    // begin_report preserves pre-report kills on first report only
    uint16_t kills = 2;
    mem.begin_report("alice", true, kills);
    CHECK(kills == 3, "first report adds saved kills to fresh connection kills");
    mem.begin_report("alice", false, kills);
    CHECK(kills == 3, "non-first report does not double-add kills");

    // ExactRejoinRestore arms on any mismatch (including food LOWER than host save or extra Host-only parts)
    SavedCellEntry saved{200, (1u << 2) | (1u << 5), 0, 120};
    ProgressMsg ahead_report{450, 90, (1u << 2) | (1u << 5) | (1u << 6), 50};
    ExactRejoinRestore ex;
    CHECK(rejoin_progress_differs(saved, ahead_report, 10, 10), "food/parts/plant mismatch detected");
    CHECK(ex.evaluate(true, true, 77u, saved, ahead_report, 10, 10), "ExactRejoinRestore arms on first report");
    CHECK(ex.evaluate(false, true, 77u, saved, ahead_report, 10, 10), "retries while still mismatched in same world");
    // Once guest matches saved state, ExactRejoinRestore disarms
    ProgressMsg matched{200, 90, (1u << 2) | (1u << 5), 120};
    CHECK(!ex.evaluate(false, true, 77u, saved, matched, 10, 10) && !ex.active, "disarms once guest matches saved");
    // World change resets active restore
    CHECK(ex.evaluate(true, true, 77u, saved, ahead_report, 10, 10), "re-arms on world 77");
    CHECK(!ex.evaluate(false, true, 78u, saved, ahead_report, 10, 10) && !ex.active, "world change resets ExactRejoinRestore");

    // Exact restore flag selection & world latch guard (Pass 2C #7)
    CHECK(should_send_exact_restore_flag(true, 200, 450, 0, 0, false), "lower saved food requires kRestoreFlagExact");
    CHECK(should_send_exact_restore_flag(true, 450, 450, 0, (1u << 6), false), "extra Host-only parts require kRestoreFlagExact");
    CHECK(should_send_exact_restore_flag(true, 200, 200, 0, 0, false), "equal-food plant-only (!equal, missing=0) sets exact flag");
    CHECK(!should_send_exact_restore_flag(true, 450, 200, (1u << 5), 0, false), "strictly higher saved food keeps legacy path");
    CHECK(!should_send_exact_restore_flag(false, 200, 450, 0, 0, false), "exact=false never sets flag");

    RestoreProgressMsg rm{200, (1u << 2), 120};
    CHECK(exact_restore_needs_food(rm, {200, 0, (1u << 2), 80}, 10, true, 10), "plant diff requires set_food_and_spent");
    CHECK(exact_restore_needs_food(rm, {200, 0, (1u << 2), 120}, 30, true, 10), "spent diff requires set_food_and_spent");
    CHECK(!exact_restore_needs_food(rm, {200, 0, (1u << 2), 120}, 10, true, 10), "matching food/plant/spent skips food apply");
    CHECK(!should_latch_exact_restore_world(true, false), "failed food apply leaves exact restore world UNLATCHED for retry");
    CHECK(should_latch_exact_restore_world(true, true), "successful food apply latches world");
    CHECK(should_latch_exact_restore_world(false, false), "parts-only restore latches world without food apply");

    // EqualRestore retries only exact repeated inherited report; clears on new meal/edit
    EqualRestore eq;
    ProgressMsg eq_rep{200, 50, (1u << 2) | (1u << 5), 60};
    CHECK(eq.needed(true, saved, eq_rep, 15, 40), "EqualRestore triggers on first equal-food diet/spent diff");
    CHECK(eq.needed(false, saved, eq_rep, 15, 40), "EqualRestore retries exact repeated report");
    CHECK(!eq.needed(false, saved, {200, 50, (1u << 2) | (1u << 5), 60}, 25, 40), "EqualRestore stops after guest edit changes spent");

    // RestoreProgressMsg::matches_report suffix guard (BUG-1910)
    {
        net::Writer w;
        w.u32(60); // reported_plant
        write_progress_spent(w, -10);
        net::Reader r(w.data.data(), w.data.size());
        CHECK(rm.matches_report(r, {200, 0, 0, 60}, -10), "matches_report succeeds on exact diet+spent match");
        net::Reader r2(w.data.data(), w.data.size());
        CHECK(!rm.matches_report(r2, {200, 0, 0, 65}, -10), "matches_report rejects after meal changed plant");
        CHECK(rm.needs_spent_restore(200, 10, 35) && !rm.needs_spent_restore(201, 10, 35), "needs_spent_restore requires equal food");
    }

    // RollbackTracker & PendingRollbacks
    RollbackTracker rt;
    CHECK(!rt.observe_world(10u), "first world observation is not a change");
    rt.sent(5u, 100.0, 15000u);
    CHECK(!rt.accept(4u, 105.0), "stale pre-rollback report ignored while waiting for serial 5");
    CHECK(rt.accept(5u, 106.0) && rt.waiting_for == 0, "matching rollback ACK accepted and clears wait");
    rt.sent(6u, 200.0, 15000u);
    CHECK(rt.observe_world(11u) && rt.waiting_for == 0, "world change clears pending rollback wait");

    PendingRollbacks pr;
    pr.push({-10, true, 1u, 10u});
    pr.push({-5, false, 2u, 10u});
    int sum_delta = 0;
    uint32_t last_ser = 0;
    pr.drain([&](const FoodRollbackMsg& m) {
        sum_delta += m.delta;
        last_ser = m.serial;
    });
    CHECK(pr.empty() && sum_delta == -15 && last_ser == 2u, "PendingRollbacks drains in order");
}

// ============================================================================
// Group 10: Cell Rivals - PvP, Poison Clouds, Scale/Fluid, Draft & Wire Codecs
// ============================================================================
static void test_cell_pvp_food_scale_draft_and_wire()
{
    printf("[10] cell_rivals: PvP/poison/meat limiter, scale divergence, fluid viewbox, draft, wire codecs\n");
    using namespace cell_rivals_logic;

    // Policy gates
    CHECK(can_pvp_damage(true, true, false) && !can_pvp_damage(true, false, true), "Cell Rivals PvP strictly War-gated");
    CHECK(can_pvp_damage(false, false, true) && !can_pvp_damage(false, true, false), "Together follows friendly_fire");
    CHECK(!ko_allowed(true, true) && !regen_allowed(true, true) && !parts_auto_share_allowed(true, true) &&
              !pool_food_shared(true, false) && !level_clip_allowed(true, true) && !influence_allowed_in_cell(true),
          "Cell Rivals disables Together KO/regen/auto-share/pool-share/clip/influence");
    CHECK(!can_advance_stage(true, true, true, false, false) && !can_advance_stage(true, true, false, true, true) &&
              can_advance_stage(true, true, false, false, true),
          "Cell stage advance gated on race+catchup+draft completion");
    CHECK(should_unlock_host_stage_end(true, true, true, true, false, false, 1, 600, false),
          "losing Host unlocks Cell->Creature bar after Guest win + catchup/draft end");
    CHECK(!should_unlock_host_stage_end(true, true, true, true, false, false, 0, 600, false),
          "Host winner does not trigger losing-Host unlock");

    // Poison cloud owner bits & away poison kill
    uint8_t flags = encode_cloud_owner_flags(0x03u, 2);
    uint8_t decoded_owner = 255;
    CHECK(decode_cloud_owner_flags(flags, &decoded_owner) && decoded_owner == 2 && (flags & 0x03u) == 0x03u,
          "poison cloud owner bits roundtrip preserving base flags");
    CHECK(!allow_poison_cloud_pvp(true, 2, true, 2, true, true, true), "no self poison damage");
    CHECK(!allow_poison_cloud_pvp(true, 1, true, 2, false, true, true), "neutral victim immune to third-party war cloud");
    CHECK(allow_poison_cloud_pvp(true, 1, true, 2, true, false, false), "at-war victim takes poison damage");
    CHECK(allow_pvp_kill_away_poison(kPvpKillCausePoison, false, false, 1, 2, true, true, false, (1u << 5)),
          "away Guest-vs-Guest poison kill allowed when killer owns slot 5");
    CHECK(!allow_pvp_kill_away_poison(kPvpKillCausePoison, false, false, 1, 2, true, true, false, (1u << 2)),
          "away poison kill rejected without slot 5 Poison");
    CHECK(!allow_pvp_kill_away_poison(kPvpKillCauseDirect, false, false, 1, 2, true, true, false, (1u << 5)),
          "non-poison cause rejected by away poison gate");

    // PvpMeatLimiter diminishing returns (3 -> 1 -> 0 within 60s, keyed across slot change)
    PvpMeatLimiter lim;
    CHECK(lim.chunks_for_kill(0, 1, 100.0, "k_att", "k_vic") == 3, "1st PvP kill drops 3 chunks");
    CHECK(lim.chunks_for_kill(0, 2, 120.0, "k_att", "k_vic") == 1, "2nd kill within 60s (even after slot change) drops 1");
    CHECK(lim.chunks_for_kill(0, 2, 140.0, "k_att", "k_vic") == 0, "3rd kill within 60s drops 0");
    CHECK(lim.chunks_for_kill(0, 2, 201.0, "k_att", "k_vic") == 3, "resets to 3 chunks after 60s window");
    CHECK(should_relay_pvp_meat(3, 0, 2, 1, false, 0.5f, 1.5f, 1.5f), "relays PvP meat when host away and scales match");
    CHECK(!should_relay_pvp_meat(3, 3, 2, 1, true, 1.5f, 1.5f, 1.5f), "no duplicate relay when host spawned in shared pool");
    CHECK(should_relay_pvp_meat(3, 3, 2, 1, true, 5.0f, 1.5f, 1.5f), "relays when guest is in diverged solo pool");

    // Scale divergence hysteresis & symmetric PvP divergence & fluid viewbox clamp
    CHECK(!should_use_local_pool(true, 1.37f, 1.0f, false), "same-tier lag stays shared");
    CHECK(should_use_local_pool(true, 2.5f, 1.0f, false), ">2.2x switches to local pool");
    CHECK(should_use_local_pool(true, 1.8f, 1.0f, true), "hysteresis stays local above 1.5x");
    CHECK(!should_use_local_pool(true, 1.4f, 1.0f, true), "converges back below 1.5x");
    CHECK(pvp_scales_diverged(true, false, 0.5f, 1.5f) && pvp_scales_diverged(true, false, 1.5f, 0.5f),
          "pvp_scales_diverged is strictly symmetric");
    CHECK(puppet_scale_collision_unsafe(true, true, false, false, 1.0f, 20.0f, 1.0f, 1.0f),
          "oversized puppet collision blocked");
    CHECK(near_f(approx_scale_for_food(0), 0.5f) && near_f(approx_scale_for_food(100), 1.5f) &&
              near_f(approx_scale_for_food(900), approx_scale_for_food(1000)),
          "approx_scale_for_food matches 3x/tier and caps level 10");

    // Fluid viewbox float32 precision overflow guard (BUG-1568)
    float min_x = 16384.0f - 10.0f, max_x = 16384.0f + 10.01f;
    float min_y = 8192.0f - 7.5f, max_y = 8192.0f + 7.51f;
    CHECK(sanitize_fluid_viewbox(min_x, max_x, min_y, max_y), "oversized fluid viewbox sanitized");
    CHECK((max_x - min_x) * kFluidInvCols - kFluidEps <= 1.0f && (max_y - min_y) * kFluidInvRows - kFluidEps <= 1.0f,
          "sanitized viewbox fits strictly within 3x3 fluid stack buffer");

    // Peer part preservation (BUG-1822 / BUG-1865)
    uint16_t gmasks[2] = {(1u << 2), (1u << 2) | (1u << 5)};
    bool gpres[2] = {true, true};
    bool grep[2] = {true, true};
    uint16_t needed = peer_needed_parts_mask((1u << 2) | (1u << 5) | (1u << 8), gmasks, gpres, grep, 2);
    CHECK(needed == ((1u << 5) | (1u << 8)), "peer_needed_parts_mask excludes parts all guests own");
    CHECK(should_preserve_part_fragment(true, true, true, 5, needed, (1u << 5)), "host preserves slot 5 needed by guest 0");
    CHECK(!should_preserve_part_fragment(true, true, true, 2, needed, (1u << 2)), "host does not preserve slot 2 all guests own");
    CHECK(should_preserve_part_fragment(true, true, false, 2, 0, (1u << 2)), "guest preserves any part it already owns");

    // Cell Draft items & pick resolution (skips unused slots 0, 1, 12)
    uint16_t win_mask = (1u << 0) | (1u << 2) | (1u << 5) | (1u << 8) | (1u << 12);
    auto ditems = build_draft_items_for_pickers(win_mask, gmasks, 2);
    CHECK(ditems.size() == 2 && item_id_to_part_index(ditems[0].id) == 8 && item_id_to_part_index(ditems[1].id) == 5,
          "draft orders most-needed parts first and skips unused slots 0/1/12 and common slot 2");
    CHECK(resolve_draft_pick(win_mask, (1u << 2) | (1u << 5), 5) == 8, "already-owned requested pick substitutes missing part");
    CHECK(resolve_draft_pick(win_mask, (1u << 2) | (1u << 5) | (1u << 8), 8) == -1, "all owned returns -1");

    // DraftPayoutLedger strict delivery/disconnect/ACK
    DraftPayoutLedger dpl;
    dpl.add("g1", 150);
    CHECK(dpl.peek_delivery(1, "g1") == 150, "payout ready for delivery");
    dpl.mark_sent(1, "g1", 150);
    CHECK(dpl.peek_delivery(1, "g1") == 0, "in-flight blocks double send");
    CHECK(dpl.ack(1, "g1", 100) == 0, "mismatched ACK amount rejected");
    dpl.on_slot_disconnect(1);
    CHECK(dpl.peek_delivery(2, "g1") == 150, "rejoin preserves unacked payout");
    dpl.mark_sent(2, "g1", 150);
    CHECK(dpl.ack(2, "g1", 150) == 150 && dpl.pending_for("g1") == 0, "exact ACK credits once and clears debt");

    // Wire roundtrips: PvpHit, PvpKill, DraftApply, FoodRollback, RestoreProgress, CellCarryover, PayoutAck
    {
        net::Writer w;
        write_pvp_hit(w, {1, 2, 4, 4});
        net::Reader r(w.data.data(), w.data.size());
        PvpHitMsg out{};
        CHECK(read_pvp_hit(r, out) && out.attacker == 1 && out.victim == 2 && out.dmg == 4, "Cell PvpHit roundtrips");
    }
    {
        net::Writer w;
        write_pvp_kill(w, {0, 12.5f, -3.0f, 0.0f, 1.5f, 3});
        net::Reader r(w.data.data(), w.data.size());
        PvpKillMsg out{};
        CHECK(read_pvp_kill(r, out) && out.killer == 0 && near_f(out.x, 12.5f) && out.level == 3, "Cell PvpKill roundtrips");
    }
    {
        net::Writer w;
        write_draft_apply(w, {kDraftOpUnlockPart, 5});
        write_draft_apply(w, {kDraftOpUnlockPart, 12}); // invalid slot
        net::Reader r(w.data.data(), w.data.size());
        DraftApplyMsg a{}, b{};
        CHECK(read_draft_apply(r, a) && a.op == kDraftOpUnlockPart && a.value == 5, "Cell DraftApply valid slot roundtrips");
        CHECK(!read_draft_apply(r, b), "Cell DraftApply unused slot 12 rejected");
    }
    {
        net::Writer w;
        write_food_rollback(w, -25, true, 99u, 42u);
        net::Reader r(w.data.data(), w.data.size());
        FoodRollbackMsg m{};
        CHECK(read_food_rollback(r, m) && m.delta == -25 && m.plant && m.serial == 99u && m.guest_world == 42u &&
                  m.applies_to(42u) && !m.applies_to(43u),
              "FoodRollbackMsg roundtrips with serial and guest_world");
    }
    {
        net::Writer w;
        write_restore_progress(w, {600, (1u << 2) | (1u << 7), 350});
        net::Reader r(w.data.data(), w.data.size());
        RestoreProgressMsg m{};
        CHECK(read_restore_progress(r, m) && m.food == 600 && m.parts_mask == ((1u << 2) | (1u << 7)) && m.plant == 350,
              "RestoreProgressMsg roundtrips");
    }
    {
        net::Writer w;
        write_cell_carryover(w, {(1u << 2) | (1u << 11), (1u << 3) | (1u << 12), 120, 85});
        net::Reader r(w.data.data(), w.data.size());
        CellCarryoverMsg m{};
        CHECK(read_cell_carryover(r, m) && m.guest_parts_mask == ((1u << 2) | (1u << 11)) &&
                  m.host_parts_mask == (1u << 3) && m.guest_leftover_dna == 120 && m.host_leftover_dna == 85,
              "CellCarryoverMsg roundtrips and masks invalid slot 12");
    }
    {
        net::Writer w;
        write_payout_ack(w, 250);
        net::Reader r(w.data.data(), w.data.size());
        uint32_t v = 0;
        CHECK(read_payout_ack(r, v) && v == 250, "PayoutAck roundtrips");
    }
}

// ============================================================================
// Group 11: Creature Rivals - Nest Assignment (2p/3p/4p Near/Middle/Far) & Starter Filtering
// ============================================================================
static void test_creature_nest_assignment_and_starter_filtering()
{
    printf("[11] creature_rivals: nest & migration selection (2p/3p/4p Near/Middle/Far) + starter-tier filtering\n");
    using namespace creature_rivals_logic;

    // Terrain water-crossing sample guard (requires >= 2 wet samples)
    CHECK(!has_water_on_samples(100.0f, {105.0f, 99.0f, 104.0f}), "single coastal puddle sample does not flag ocean");
    CHECK(has_water_on_samples(100.0f, {105.0f, 98.0f, 97.5f, 104.0f}), "two underwater samples flag ocean crossing");

    // 5 connected dry-land habitable nests along x-axis + 1 ocean-separated island nest + 1 epic/extinct
    NestCandidate host{1, 0.0f, 0.0f, 0.0f, 0x100u, true, true, false, false, 4, false, 10.0f};
    std::vector<NestCandidate> cands = {
        {10, 80.0f, 0.0f, 0.0f, 0x10u, false, true, false, false, 3, false, 12.0f},   // Near, starter HP
        {20, 160.0f, 0.0f, 0.0f, 0x20u, false, true, false, false, 3, false, 18.0f},  // Starter zone #2
        {30, 210.0f, 0.0f, 0.0f, 0x30u, false, true, false, false, 3, false, 90.0f},  // Starter radius, HIGH HP predator
        {40, 320.0f, 0.0f, 0.0f, 0x40u, false, true, false, false, 0, false, 50.0f},  // Mid continent (unloaded members=0!)
        {50, 480.0f, 0.0f, 0.0f, 0x50u, false, true, false, false, 0, false, 80.0f},  // Far continent
        {60, 120.0f, 40.0f, 0.0f, 0x60u, false, true, true, false, 1, false, 1000.0f}, // Epic: excluded
        {70, 130.0f, 0.0f, 0.0f, 0x70u, false, true, false, true, 0, false, 10.0f},    // Extinct: excluded
        {80, 700.0f, 0.0f, 0.0f, 0x80u, false, true, false, false, 0, true, 40.0f},    // Across water, isolated
    };

    // 2p / 3p / 4p sequential assignment without starter-zone bias
    uint32_t n1 = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Near, false);
    uint32_t n2 = select_nest_for_guest(host, cands, {n1}, rivals::BaseDistance::Near, false);
    uint32_t n3 = select_nest_for_guest(host, cands, {n1, n2}, rivals::BaseDistance::Near, false);
    CHECK(n1 == 10 && n2 == 20 && n3 == 30, "Near picks 10, 20, 30 sequentially for 2p/3p/4p");

    uint32_t m1 = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Middle, false);
    uint32_t m2 = select_nest_for_guest(host, cands, {m1}, rivals::BaseDistance::Middle, false);
    uint32_t m3 = select_nest_for_guest(host, cands, {m1, m2}, rivals::BaseDistance::Middle, false);
    CHECK(m1 == 30 && m2 != m1 && m3 != m1 && m3 != m2 && m1 != 80 && m2 != 80,
          "Middle picks distinct mid-continent same-landmass nests for 2p/3p/4p");

    uint32_t f1 = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Far, false);
    uint32_t f2 = select_nest_for_guest(host, cands, {f1}, rivals::BaseDistance::Far, false);
    uint32_t f3 = select_nest_for_guest(host, cands, {f1, f2}, rivals::BaseDistance::Far, false);
    CHECK(f1 == 50 && f2 == 40 && f3 == 30, "Far picks farthest habitable nests (ignoring members==0 bubble) for 2p/3p/4p");

    // BUG-1613 starter-tier filtering: host_max_hp=10 -> hp_cap=35 excludes nest 30 (HP 90)
    uint32_t sn = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Near, true, 10.0f);
    uint32_t sm = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Middle, true, 10.0f);
    uint32_t sm_after_sn = select_nest_for_guest(host, cands, {sn}, rivals::BaseDistance::Middle, true, 10.0f);
    uint32_t sf = select_nest_for_guest(host, cands, {}, rivals::BaseDistance::Far, true, 10.0f);
    CHECK(sn == 10, "starter Near picks closest low-HP nest 10");
    CHECK(sm == 20, "starter Middle picks 2nd-nearest low-HP nest 20 (skips high-HP 30)");
    CHECK(sm_after_sn == 20, "starter Middle avoids taken nest 10 and high-HP nest 30");
    CHECK(sf == 50, "starter Far intentionally bypasses starter-zone cap");

    // Starter replacement guard (BUG-1630)
    CHECK(!should_replace_rivals_starter(true, 50.0f, 30.0f, true, true, true), "explicit creation never replaced");
    CHECK(!should_replace_rivals_starter(false, 16.0f, 6.0f, false, false, true), "normal low-HP starter preserved");
    CHECK(should_replace_rivals_starter(false, 16.0f, 6.0f, false, true, true), "outfitter parts trigger replacement");
    CHECK(should_replace_rivals_starter(false, 25.0f, 10.0f, false, false, true), "high-HP starter replaced");

    // Migration nest selection (BUG-1824): brain-tier match, ideal 60-260m band, occupied clearance 35m
    std::vector<MigrationCandidate> migs = {
        {101, 140.0f, 0.0f, 0.0f, 2, 3, true, false, false, false}, // exact brain 2, ideal 140m, dry
        {102, 140.0f, 0.0f, 0.0f, 1, 3, true, false, false, false}, // brain match (not exact), ideal 140m
        {103, 145.0f, 0.0f, 0.0f, 2, 2, true, false, false, true},  // across water
        {104, 0.0f, 140.0f, 0.0f, 2, 3, true, false, false, false}, // exact brain 2, ideal 140m, within 35m of occupied
    };
    CHECK(select_migration_nest(migs, 0.0f, 0.0f, 0.0f, 2, {}, {{0.0f, 155.0f, 0.0f}}) == 101,
          "migration picks exact-tier dry nest in ideal band avoiding occupied clearance");
    CHECK(select_migration_nest(migs, 0.0f, 0.0f, 0.0f, 2, {101}, {{0.0f, 155.0f, 0.0f}}) == 102,
          "migration skips excluded 101 and occupied-blocked 104, picking 102");
    CHECK(select_migration_nest(migs, 0.0f, 0.0f, 0.0f, 2, {101}, {}) == 104,
          "without occupied blocker, exact-tier 104 beats non-exact 102");
}

// ============================================================================
// Group 12: Creature Rivals - Draft Picks & Duplicate-Part Rejection
// ============================================================================
static void test_creature_draft_and_duplicate_rejection()
{
    printf("[12] creature_rivals: draft part filtering, deduplication, label disambiguation, duplicate-pick rejection\n");
    using namespace creature_rivals_logic;

    PartKey p_mouth{0x1001u, 0x40626000u};
    PartKey p_mouth2{0x1002u, 0x40626000u};
    PartKey p_weapon{0x2001u, 0x40626000u};
    PartKey p_common{0x3001u, 0x40626000u};

    std::vector<PartKey> winner_parts = {
        {0, 0}, p_mouth, p_mouth, p_mouth2, p_weapon, p_common, p_weapon // intentional duplicates + zero key
    };
    std::set<PartKey> shared_baseline = {p_common, p_mouth2}; // p_mouth2 owned by some picker, p_common owned by all
    std::set<PartKey> all_pickers_owned = {p_common};
    std::map<PartKey, PartLabelMeta> meta = {
        {p_mouth, {{0xB00F0FECu}, 75, 3}},
        {p_mouth2, {{0xB00F0FECu}, 75, 3}},
        {p_weapon, {{0xB00F0FF7u}, 150, 4}},
    };

    std::vector<rivals::Draft::Item> items;
    std::vector<PartKey> keys;
    build_creature_draft_items(winner_parts, shared_baseline, items, keys, &meta, false, &all_pickers_owned);

    CHECK(items.size() == 3 && keys.size() == 3, "deduplicates winner parts, skips {0,0} and all_pickers_owned");
    // Priority 1 (missing from every picker): p_mouth, p_weapon; Priority 2 (partially owned): p_mouth2
    CHECK(keys[0] == p_mouth && keys[1] == p_weapon && keys[2] == p_mouth2,
          "universally missing parts ordered before partially-owned parts");
    CHECK(items[0].label == "Mouth (Tier 3, 75 DNA)", "readable Mouth label");
    CHECK(items[1].label == "Weapon (Tier 4, 150 DNA)", "readable Weapon label");
    CHECK(items[2].label == "Mouth (Tier 3, 75 DNA) #2", "duplicate label disambiguated with #2");

    // Run through rivals::Draft to enforce duplicate-part pick rejection
    rivals::Draft draft;
    uint8_t ranks[rivals::kMaxPlayers] = {1, 2, 0, 0};
    bool pres[rivals::kMaxPlayers] = {true, true, false, false};
    CHECK(draft.start(rivals::Stage::Creature, 0, items, 3, ranks, pres, 0.0), "start Creature draft");
    int32_t pay = 0;
    CHECK(draft.pick(1, items[0].id, &pay).empty() && pay == 100, "first part pick succeeds");
    CHECK(draft.pick(1, items[0].id, &pay) == "already picked", "duplicate part pick rejected");
    CHECK(draft.pick(1, items[1].id, &pay).empty() && pay == 50, "second distinct part pick succeeds (capped at 150)");
    CHECK(draft.pick(1, items[2].id, &pay).empty() && pay == 0 && !draft.active, "third distinct part completes draft");
}

// ============================================================================
// Group 13: Creature Rivals - PvP Cursor Override & War/Neutral/Allied Combat
// ============================================================================
static void test_creature_pvp_cursor_and_combat()
{
    printf("[13] creature_rivals: PvP cursor override (0x0A/0x0D/0x11/7/0x1C), War vs Neutral/Allied, preserved nest\n");
    using namespace creature_rivals_logic;

    // Damage matrix (GD-02: Creature Rivals strictly War-gated, ignoring friendly_fire)
    CHECK(allow_creature_damage(true, false, 0, 1, TargetKind::PlayerAvatar, true), "War avatar hit allowed (ff=off)");
    CHECK(allow_creature_damage(true, false, 0, 1, TargetKind::PlayerFamily, true), "War rival family hit allowed");
    CHECK(!allow_creature_damage(true, true, 0, 1, TargetKind::PlayerAvatar, false), "Neutral avatar hit blocked even ff=on");
    CHECK(!allow_creature_damage(true, true, 0, 1, TargetKind::PlayerFamily, false), "Neutral family hit blocked even ff=on");
    CHECK(!allow_creature_damage(true, true, 0, kPreservedNestOwner, TargetKind::PlayerFamily, true),
          "disconnected preserved nest (254) always protected");
    CHECK(allow_creature_damage(true, false, 0, 1, TargetKind::WildNpc, false), "wild NPC always attackable");
    CHECK(allow_creature_damage(false, true, 0, 1, TargetKind::PlayerAvatar, false), "Together avatar respects ff=on");
    CHECK(!allow_creature_damage(false, true, 0, 1, TargetKind::PlayerFamily, false), "Together own family never hit");

    // Symmetric pair relation, pass-through, IsAlliedWith override, nest-camp respawn pause
    CHECK(resolve_player_pair_relation(0, 0, false, false, false) == kRelAllied, "same player -> Allied (6)");
    CHECK(resolve_player_pair_relation(0, 1, true, false, false) == kRelHostile, "War -> Hostile (2)");
    CHECK(resolve_player_pair_relation(0, 1, false, true, false) == kRelAllied, "Allied -> Allied (6)");
    CHECK(resolve_player_pair_relation(0, 1, false, false, true) == kRelNeutral, "Neutral -> Neutral (3) ignoring ff");
    CHECK(should_pass_through_puppet(true, true, false) && !should_pass_through_puppet(true, false, true),
          "puppet pass-through strictly War-gated in Rivals");
    CHECK(should_force_not_allied(true, 0, 1, true) && !should_force_not_allied(true, 0, 1, false) &&
              !should_force_not_allied(true, 0, kPreservedNestOwner, true),
          "IsAlliedWith forced false strictly for War rivals");
    CHECK(should_pause_nest_respawn(25.0f) && should_pause_nest_respawn(30.0f) && !should_pause_nest_respawn(30.5f),
          "nest camp pause boundary at 30.0m");

    // PvP cursor override full matrix (BUG-1583 / VA-P1-13 / CC-22)
    CHECK(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::WildNpc, true, true, 0x0A) == -1,
          "wild NPC cursor untouched");
    CHECK(evaluate_pvp_cursor_override(true, false, 0, 0, TargetKind::PlayerFamily, false, true, 0x0A) == -1,
          "own packmate keeps 0x0A Packmate Interact");
    CHECK(evaluate_pvp_cursor_override(true, false, 0, 0, TargetKind::PlayerFamily, false, true, 0x11) == 0x1C,
          "own family blocks 0x11 Combat Attack -> 0x1C Walk");

    // War rival packmate with native 0x0A: throwable -> 0x0D, combat target -> 0x11, combat non-target -> 7, social -> 0x1C
    CHECK(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, true, false, 0x0A, false, true) == 0x0D,
          "War rival + 0x0A + holding rock -> 0x0D Throw");
    CHECK(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, true, true, 0x0A, true, false) == 0x11,
          "War rival + 0x0A + combat stance + targeted -> 0x11 Attack");
    CHECK(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, true, true, 0x0A, false, false) == 7,
          "War rival + 0x0A + combat stance + not targeted -> 7 Select Target");
    CHECK(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerFamily, true, false, 0x0A, false, false) == 0x1C,
          "War rival + 0x0A + non-combat non-throwable -> 0x1C Walk");

    // War rival fallback cursors (0, 0x1C, 0x10) under combat stance
    CHECK(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerAvatar, true, true, 0x1C, true, false) == 0x11,
          "War rival avatar + combat + targeted + 0x1C -> 0x11 Attack");
    CHECK(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerAvatar, true, true, 0x10, false, false) == 7,
          "War rival avatar + combat + not targeted + 0x10 -> 7 Select Target");
    CHECK(evaluate_pvp_cursor_override(true, false, 0, 1, TargetKind::PlayerAvatar, true, true, 0x11, true, false) == -1,
          "already 0x11 stays untouched (-1)");

    // Neutral / Allied / preserved rival blocks both 0x11 and 0x0A -> 0x1C Walk (keeps 7 untouched)
    CHECK(evaluate_pvp_cursor_override(true, true, 0, 1, TargetKind::PlayerFamily, false, true, 0x11, true, false) == 0x1C,
          "Neutral rival blocks 0x11 -> 0x1C");
    CHECK(evaluate_pvp_cursor_override(true, true, 0, 1, TargetKind::PlayerFamily, false, false, 0x0A, false, true) == 0x1C,
          "Neutral rival blocks 0x0A even holding throwable -> 0x1C");
    CHECK(evaluate_pvp_cursor_override(true, true, 0, kPreservedNestOwner, TargetKind::PlayerFamily, true, true, 0x11, true) == 0x1C,
          "preserved nest blocks 0x11 -> 0x1C");
    CHECK(evaluate_pvp_cursor_override(true, true, 0, 1, TargetKind::PlayerAvatar, false, false, 7, false, false) == -1,
          "Neutral rival keeps 7 Select Target untouched");
}

// ============================================================================
// Group 14: Creature Rivals - Extinction, Unloaded Herds, Relations, Drama & Wire
// ============================================================================
static void test_creature_extinction_herds_relations_and_wire()
{
    printf("[14] creature_rivals: extinction & unloaded herds, species relations, drama, wire roundtrip\n");
    using namespace creature_rivals_logic;

    // CC-24 unloaded-herd life preservation
    CHECK(!herd_has_remaining_life(true, true, 5, 3, 2), "extinct herd has no remaining life");
    CHECK(herd_has_remaining_life(false, true, 0, 1, 0), "enabled herd with alive member is alive");
    CHECK(herd_has_remaining_life(false, true, 0, 0, 1), "enabled herd with live egg is alive");
    CHECK(!herd_has_remaining_life(false, true, 4, 0, 0), "enabled herd with 0 alive & 0 eggs is dead");
    CHECK(herd_has_remaining_life(false, false, 4, 0, 0), "unloaded (!enabled) herd with m_head>0 stays alive");
    CHECK(!herd_has_remaining_life(false, false, 0, 0, 0), "unloaded herd with m_head==0 is dead");

    // PerPlayerSpeciesTables: rel==5 predator is NOT extinction; home species protected; 1-hit impress farm blocked
    PerPlayerSpeciesTables tbl;
    tbl.set_home_species(0, 0xA000u);
    tbl.set_home_species(1, 0xB000u);
    uint32_t wild[3] = {0xC001u, 1u, 2u};
    uint32_t home1[3] = {0xB000u, 1u, 2u};

    SpeciesEntry pred{};
    pred.key[0] = 0xC001u;
    pred.relation = kRelPredator; // 5
    pred.extinct = false;
    tbl.sync_from_host_native({pred});
    CHECK(!tbl.is_extinct(0xC001u) && tbl.get_relation(0, 0xC001u) == kRelPredator,
          "rel==5 predator does NOT mark species extinct");
    CHECK(tbl.get_relation(1, 0xC001u) == kRelNone, "host predator entry stays isolated from guest 1");

    // Home species kill blocked & cannot become extinct
    auto kh = tbl.record_kill(0, home1, 3);
    CHECK(kh.blocked_home && !kh.became_extinct && !tbl.is_extinct(0xB000u), "home species kill/extinction blocked");
    CHECK(block_extinction(true, true) && !block_extinction(true, false) && !block_extinction(false, true),
          "block_extinction policy exact");

    // GD-08 high-water impress + one-time ally reward + attack reset anti-farm
    uint32_t sp2[3] = {0xC002u, 1u, 2u};
    auto i1 = tbl.record_impress(1, sp2, 3, 2);
    auto i2 = tbl.record_impress(1, sp2, 3, 2);
    auto i3 = tbl.record_impress(1, sp2, 3, 2);
    CHECK(i1.award_impress && i2.award_impress && i3.became_allied && i3.award_ally, "first ally sequence grants rewards");
    CHECK(tbl.record_attack(1, sp2) && tbl.get_relation(1, sp2[0]) == kRelFriendly, "attack steps Allied -> Friendly and resets impressed=0");
    auto i4 = tbl.record_impress(1, sp2, 3, 2);
    CHECK(!i4.award_impress && !i4.award_ally, "re-impressing after attack yields 0 farm rewards (GD-08)");

    // Step toward hostile jumps to kRelHostile(2), NEVER kRelScared(1)
    int32_t nxt = 0;
    CHECK(step_toward_hostile(kRelNeutral, nxt) && nxt == kRelHostile, "Neutral -> Hostile (2), not Scared (1)");
    CHECK(!step_toward_hostile(kRelHostile, nxt), "already Hostile returns false");
    CHECK(step_toward_friendly(kRelHostile, nxt) && nxt == kRelNeutral, "Hostile -> Neutral");
    CHECK(!step_toward_friendly(kRelAllied, nxt), "already Allied returns false");

    // Extinction across shared kills + one-time extinction reward
    CHECK(!tbl.record_kill(0, wild, 3).became_extinct, "kill 1/3");
    CHECK(!tbl.record_kill(1, wild, 3).became_extinct, "kill 2/3");
    auto k3 = tbl.record_kill(0, wild, 3);
    CHECK(k3.became_extinct && tbl.is_extinct(wild[0]), "kill 3/3 marks species extinct for all players");
    CHECK(tbl.claim_extinct_reward(wild[0]) && !tbl.claim_extinct_reward(wild[0]), "extinct reward claimed strictly once");

    // Drama isolation & editor share skip & PendingDnaCharges
    CHECK(evaluate_rivals_drama({true, true, false, true, false, 8, false, true}) == DramaAction::IsolateFlock,
          "Creature host summon_for guest isolates flock");
    CHECK(evaluate_rivals_drama({true, true, false, false, true, 8, false, false}) == DramaAction::BlockEvent,
          "Creature guest local summon blocked");
    CHECK(evaluate_rivals_drama({true, true, false, true, false, 3, false, false}) == DramaAction::BlockRelay,
          "Creature meteor relay blocked");
    CHECK(should_skip_editor_world_share({true, true, false, true, false, false, true, false}),
          "same-stage editor return skips redundant world share");
    CHECK(!should_skip_editor_world_share({true, true, false, true, true, false, true, false}),
          "stage transition never skipped");

    PendingDnaCharges pdc;
    uint32_t sq1 = pdc.record_charge(50.0f, 10.0);
    uint32_t sq2 = pdc.record_charge(100.0f, 12.0);
    CHECK(near_f(pdc.effective_dna(200.0f, 15.0), 50.0f), "in-flight DNA charges subtracted");
    pdc.ack(sq1);
    CHECK(near_f(pdc.effective_dna(200.0f, 15.0), 100.0f), "cumulative ACK removes <= seq");
    pdc.ack(sq2);
    CHECK(pdc.size() == 0, "all charges cleared");

    // Wire roundtrips: Assign, NpcRels (with extinct trailer), Progress, DraftApply, PvpHit, ChargeDna/Ack
    {
        net::Writer w;
        write_assign(w, {{0, 1.f, 2.f, 3.f, {10, 11, 12}, 3}, {1, 50.f, 0.f, -5.f, {20, 21, 22}, 1}});
        net::Reader r(w.data.data(), w.data.size());
        std::vector<AssignEntry> out;
        CHECK(read_assign(r, out) && out.size() == 2 && out[1].species_key[0] == 20 && out[1].flags == 1,
              "Creature Assign roundtrips");
    }
    {
        net::Writer w;
        SpeciesEntry e1{{0xC001u, 1, 2}, kRelPredator, 0, 0, 3, true};
        SpeciesEntry e2{{0xC002u, 1, 2}, kRelAllied, 0, 3, 0, false};
        write_npc_rels(w, {e1, e2});
        net::Reader r(w.data.data(), w.data.size());
        std::vector<SpeciesEntry> out;
        CHECK(read_npc_rels(r, out) && out.size() == 2 && out[0].extinct && !out[1].extinct && out[1].relation == kRelAllied,
              "Creature NpcRels roundtrips with extinct trailer");
    }
    {
        net::Writer w;
        ProgressMsg pm{3, 275.0f, 0.8f, 12, {{0x11u, 0x22u}, {0x33u, 0x44u}}};
        write_progress(w, pm);
        net::Reader r(w.data.data(), w.data.size());
        ProgressMsg out{};
        CHECK(read_progress(r, out) && out.brain_level == 3 && near_f(out.dna, 275.0f) && out.parts.size() == 2,
              "Creature ProgressMsg roundtrips");
    }
    {
        net::Writer w;
        write_charge_dna(w, 100.0f, 7u);
        net::Reader r(w.data.data(), w.data.size());
        float c = 0.0f;
        uint32_t seq = 0;
        CHECK(read_charge_dna(r, c, seq) && near_f(c, 100.0f) && seq == 7u, "ChargeDna roundtrips");
    }
    {
        net::Writer w;
        write_charge_dna_ack(w, 7u, 125.0f);
        net::Reader r(w.data.data(), w.data.size());
        uint32_t seq = 0;
        float post = 0.0f;
        CHECK(read_charge_dna_ack(r, seq, post) && seq == 7u && near_f(post, 125.0f), "ChargeDnaAck roundtrips");
    }
    auto tmsg = make_timeline_advance_msg(true, 42u);
    CHECK(tmsg.show_end == 1u && tmsg.value == 42u, "TimelineAdvanceMsg layout matches EP1");
}

// ============================================================================
// Group 15: Tribe Rivals - Rival Tribe Base-Distance Picking & Reclaim
// ============================================================================
static void test_tribe_base_picking_and_reclaim()
{
    printf("[15] tribe_rivals: base-distance picking (2p/3p/4p), persisted reclaim, reservation claims\n");
    using namespace tribe_rivals;

    std::vector<TribeSite> sites = {
        {0x100u, 0.f, 0.f, 0.f, true, false, false, true, 100.f},    // host (excluded)
        {0x201u, 100.f, 0.f, 0.f, false, false, false, true, 100.f}, // nearest
        {0x202u, 200.f, 0.f, 0.f, false, false, false, true, 100.f}, // middle
        {0x203u, 350.f, 0.f, 0.f, false, false, false, true, 100.f}, // farthest
        {0x204u, 50.f, 0.f, 0.f, false, true, false, true, 100.f},   // conquered (excluded)
        {0x205u, 60.f, 0.f, 0.f, false, false, false, false, 100.f}, // dead hut (excluded)
        {0x206u, 70.f, 0.f, 0.f, false, false, false, true, 0.f},    // 0 hp hut (excluded)
    };

    // 2p/3p/4p sequential Near picks
    auto near_sites = sites;
    int a = pick_rival_tribe(near_sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Near);
    CHECK(a == 1 && near_sites[a].pol == 0x201u, "Near #1 picks 0x201");
    near_sites[a].taken = true;
    int b = pick_rival_tribe(near_sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Near);
    CHECK(b == 2 && near_sites[b].pol == 0x202u, "Near #2 picks 0x202");
    near_sites[b].taken = true;
    int c = pick_rival_tribe(near_sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Near);
    CHECK(c == 3 && near_sites[c].pol == 0x203u, "Near #3 picks 0x203");
    near_sites[c].taken = true;
    CHECK(pick_rival_tribe(near_sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Near) == -1, "exhausted returns -1");

    // Middle & Far picks
    CHECK(pick_rival_tribe(sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Middle) == 2, "Middle picks 0x202");
    CHECK(pick_rival_tribe(sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Far) == 3, "Far picks 0x203");

    // Persisted reclaim: exact pol first, position fallback within 45m, rejects conquered/taken
    CHECK(match_persisted_tribe(sites, 0x202u, 999.f, 0.f, 0.f) == 2, "reclaim matches exact pol");
    CHECK(match_persisted_tribe(sites, 0x999u, 340.f, 5.f, 0.f) == 3, "reclaim falls back to nearest eligible within 45m");
    CHECK(match_persisted_tribe(sites, 0x204u, 50.f, 0.f, 0.f) == -1, "reclaim rejects conquered tribe");

    // StoredTribeClaim reservation protects offline player's tribe from newcomer stealing
    std::vector<StoredTribeClaim> claims = {{"k_offline", 0x202u, 200.f, 0.f, 0.f}};
    CHECK(is_tribe_reserved_for_other(sites[2], claims, "k_newcomer"), "reserved for offline player blocks newcomer");
    CHECK(!is_tribe_reserved_for_other(sites[2], claims, "k_offline"), "same player may reclaim own tribe");
    CHECK(is_tribe_reserved_any(0, 210.f, 0.f, 0.f, claims), "position match recognizes reserved tribe");
}

// ============================================================================
// Group 16: Tribe Rivals - NPC Relations & Gift-Decay Sentinel (Arm/Clear/Unchanged)
// ============================================================================
static void test_tribe_npc_rels_and_gift_decay_sentinel()
{
    printf("[16] tribe_rivals: NPC relations, gift-decay sentinel (Arm/Clear/Unchanged), decay stepping, pair norm\n");
    using namespace tribe_rivals;

    // Gift-decay sentinel classification (Pass 3 TC-07)
    auto r_unch = classify_gift_decay_sentinel(-1.0f);
    CHECK(r_unch.action == GiftDecaySentinelAction::Unchanged && near_f(r_unch.duration, 0.0f),
          "sentinel -1.0f -> Unchanged");
    auto r_clr = classify_gift_decay_sentinel(0.0f);
    CHECK(r_clr.action == GiftDecaySentinelAction::Clear && near_f(r_clr.duration, 0.0f),
          "exact 0.0f (SocialBand win) -> Clear");
    auto r_arm = classify_gift_decay_sentinel(180.0f);
    CHECK(r_arm.action == GiftDecaySentinelAction::Arm && near_f(r_arm.duration, 180.0f),
          "positive duration -> Arm");
    auto r_nan = classify_gift_decay_sentinel(std::numeric_limits<float>::quiet_NaN());
    CHECK(r_nan.action == GiftDecaySentinelAction::Unchanged, "NaN -> Unchanged");
    CHECK(near_f(extract_armed_gift_decay_timer(-1.0f), 0.0f) && near_f(extract_armed_gift_decay_timer(45.0f), 45.0f),
          "extract_armed_gift_decay_timer matches positive-only rule");

    // Gift-decay step evaluation & re-arm predicate (retail OnTick parity)
    auto s_allied = evaluate_guest_gift_decay_step(4, 10.0f, -5.0f, 0.0f, 5.0f);
    CHECK(!s_allied.apply_decay, "Allied (lvl 4) stops gift decay immediately");
    auto s_l3 = evaluate_guest_gift_decay_step(3, 7.5f, -5.0f, 0.0f, 5.0f);
    CHECK(s_l3.apply_decay && near_f(s_l3.delta, -2.5f), "lvl 3 decays down to floor_l3");
    auto s_l2 = evaluate_guest_gift_decay_step(2, -1.0f, -5.0f, 0.0f, 5.0f);
    CHECK(!s_l2.apply_decay, "rel already below floor produces no positive decay");
    CHECK(should_rearm_guest_gift_decay(3, 2) && !should_rearm_guest_gift_decay(2, 2) &&
              !should_rearm_guest_gift_decay(4, 2),
          "re-arms strictly when after_lvl != 4 && after_lvl > init_lvl");

    // GuestGiftDecayTable lifecycle
    GuestGiftDecayTable decay;
    decay.arm(0, 0x301u, 60.0f); // host ignored (pid == 0)
    CHECK(decay.entries.empty(), "decay table ignores host pid 0");
    decay.arm(1, 0x301u, 30.0f);
    decay.arm(2, 0x301u, 50.0f);
    decay.arm(1, 0x302u, 10.0f);
    auto exp1 = decay.tick(15.0f);
    CHECK(exp1.size() == 1 && exp1[0].first == 1 && exp1[0].second == 0x302u, "10s timer expires at dt=15");
    decay.clear_pair(1, 0x301u); // SocialBand Clear cancels 1's timer without touching 2's timer
    auto exp2 = decay.tick(40.0f);
    CHECK(exp2.size() == 1 && exp2[0].first == 2 && exp2[0].second == 0x301u, "only remaining guest 2 timer expires");

    // NpcRelations per-player stepping, conquest clearing, stash/restore/adopt
    NpcRelations rels;
    rels.set(0, 0x501u, NpcRel::Allied);
    rels.set(1, 0x501u, NpcRel::Friendly);
    rels.set(2, 0x502u, NpcRel::Allied);
    CHECK(rels.step_down(1, 0x501u) && rels.get(1, 0x501u) == NpcRel::Neutral, "TurnAgainst steps Friendly -> Neutral");
    CHECK(rels.get(0, 0x501u) == NpcRel::Allied, "step_down isolated to rival");
    CHECK(rels.step_up(1, 0x501u) && rels.get(1, 0x501u) == NpcRel::Friendly, "SmoothOver steps Neutral -> Friendly");
    CHECK(!rels.step_up(0, 0x501u), "already Allied rejects SmoothOver");

    // Stash guest 2 offline, then host conquers 0x502 -> clears offline entry too (TRIBE-04)
    rels.stash_player(2, "k_g2");
    CHECK(rels.get(2, 0x502u) == NpcRel::Neutral, "stashed slot cleared");
    rels.mark_conquered(0, 0x502u);
    CHECK(rels.is_conquered_by_any(0x502u), "conquered detected");
    CHECK(!rels.step_down(0, 0x502u) && !rels.step_up(0, 0x502u), "Conquered rejects step_down/step_up");
    CHECK(rels.restore_player(2, "k_g2") || rels.get(2, 0x502u) == NpcRel::Neutral,
          "conquered NPC erased from offline player so no double-counting on rejoin");

    // PvP native diplomacy mapping (BUG-1580: Ally -> Friendly=3, NEVER Allied=4!)
    CHECK(pvp_npc_rel_for(rivals::Relation::Ally) == NpcRel::Friendly, "PvP Ally maps to Friendly (3), never Allied (4)");
    CHECK(pvp_npc_rel_for(rivals::Relation::War) == NpcRel::Hostile, "PvP War maps to Hostile");
    CHECK(pvp_npc_rel_for(rivals::Relation::Neutral) == NpcRel::Neutral, "PvP Neutral maps to Neutral");

    // Pair normalization & initial_rel_spoof_guest (P1-29 / Guardrail)
    CHECK(normalize_tribe_rel_pair(true, true, 0x10u, 0x90u, 1, kNoOwner) == RelPairNorm::Swap, "(human, npc) swaps");
    CHECK(normalize_tribe_rel_pair(true, true, 0x90u, 0x10u, kNoOwner, 1) == RelPairNorm::Keep, "(npc, human) kept");
    CHECK(normalize_tribe_rel_pair(true, true, 0x10u, 0x20u, 0, 1) == RelPairNorm::Passthrough, "(human, human) passthrough");
    CHECK(initial_rel_spoof_guest(true, true, 1, kNoOwner) == 1, "Guest vs NPC spoofs Guest");
    CHECK(initial_rel_spoof_guest(true, true, 0, kNoOwner) == kNoOwner, "Host vs NPC never spoofs");
    CHECK(initial_rel_spoof_guest(true, true, 1, 2) == kNoOwner, "Guest vs Guest never spoofs");

    // Goal message & mission completion guards (BUG-1585 / P1-23)
    CHECK(should_block_tribe_goal_msg(true, kTribeMsgPopDestroyed, false, true), "PopDestroyed always blocked");
    CHECK(should_block_tribe_goal_msg(true, kTribeMsgHutDestroyed, true, true), "player HutDestroyed blocked");
    CHECK(!should_block_tribe_goal_msg(true, kTribeMsgHutDestroyed, false, true), "NPC HutDestroyed allowed with fix");
    CHECK(should_block_npc_mission_completion(true, 1, NpcRel::Allied), "player rival mission always blocked");
    CHECK(should_block_npc_mission_completion(true, kNoOwner, NpcRel::Friendly), "non-Allied NPC mission blocked");
    CHECK(!should_block_npc_mission_completion(true, kNoOwner, NpcRel::Allied), "Allied NPC mission allowed");
    CHECK(should_override_guest_ko_timer(0.0f, 90.0f, 90.0f), "fresh KO overrides timer");
    CHECK(!should_override_guest_ko_timer(42.0f, 42.0f, 90.0f), "mid-KO reload preserves remaining 42s");
    CHECK(should_override_guest_ko_timer(42.0f, 120.0f, 90.0f), "inflated post-KO timer clamped back down");
}

// ============================================================================
// Group 17: Tribe Rivals - Rare Drama Parity (Food Raid, UFO, Vignette)
// ============================================================================
static void test_tribe_rare_drama_routing()
{
    printf("[17] tribe_rivals: rare drama routing (0xE2DEF8B4 food raid, UFO abduction, vignette)\n");
    using namespace tribe_rivals;

    TribeDramaParityState st;
    // Tick unattended timers: p0 defended (0), p1 unattended 40s, p2 unattended 65s, p3 unattended 65s
    st.tick_food_raid_player(0, true, true, 50.0f);
    st.tick_food_raid_player(1, true, false, 40.0f);
    st.tick_food_raid_player(2, true, false, 65.0f);
    st.tick_food_raid_player(3, true, false, 65.0f);
    CHECK(near_f(st.food_raid_away_sec[0], 0.0f) && near_f(st.food_raid_away_sec[2], 65.0f),
          "defended player stays at 0s while unattended accumulates");

    uint8_t live = 0x0Fu;     // all 4 players have food & live village
    uint8_t defended = 0x01u; // p0 defended
    // Tie between p2 and p3 at 65s broken round-robin starting from food_raid_rr=0 -> p2 first
    CHECK(st.select_food_raid_candidate(live, defended) == 2, "highest unattended selects p2 on rr=0");
    auto order = st.build_food_raid_eval_order(live, defended);
    CHECK(order.size() == 3 && order[0] == 2 && order[1] == 1 && order[2] == 3,
          "food raid eval order excludes defended p0 and puts preferred candidate first");
    CHECK(near_f(st.max_unattended_food_raid_sec(live, defended), 65.0f), "max unattended sec is 65s");

    // Trigger raid on p2 -> resets p2 to 0 and advances rr to 3 -> next candidate is p3
    st.note_food_raid_triggered(2);
    CHECK(near_f(st.food_raid_away_sec[2], 0.0f) && st.food_raid_rr == 3, "triggered player resets and advances rr");
    CHECK(st.select_food_raid_candidate(live, defended) == 3, "next food raid candidate is p3");

    // UFO abduction fair round-robin over active mask {0, 2, 3}
    uint8_t ufo_mask = (1u << 0) | (1u << 2) | (1u << 3);
    CHECK(st.next_ufo_target(ufo_mask) == 0, "UFO rr #1 -> p0");
    CHECK(st.next_ufo_target(ufo_mask) == 2, "UFO rr #2 -> p2");
    CHECK(st.next_ufo_target(ufo_mask) == 3, "UFO rr #3 -> p3");
    CHECK(st.next_ufo_target(ufo_mask) == 0, "UFO rr #4 wraps -> p0");
    CHECK(st.next_ufo_target(0u) == kNoOwner, "UFO empty live_mask -> kNoOwner");

    // Vignette spoof owner: player village -> self; NPC village -> nearest live player; else round-robin
    CHECK(st.select_vignette_spoof_owner(2, 0, ufo_mask) == 2, "player village vignette spoofs self");
    CHECK(st.select_vignette_spoof_owner(kNoOwner, 3, ufo_mask) == 3, "NPC village vignette spoofs nearest live player");
    CHECK(st.select_vignette_spoof_owner(kNoOwner, 1, ufo_mask) == 0, "dead nearest falls back to vignette_rr (p0)");
    CHECK(st.select_vignette_spoof_owner(kNoOwner, kNoOwner, ufo_mask) == 2, "next fallback advances vignette_rr (p2)");

    // Tribe drama isolation in creature_rivals_logic::evaluate_rivals_drama
    CHECK(creature_rivals_logic::evaluate_rivals_drama({true, false, true, true, false, 7, false, false}) ==
              creature_rivals_logic::DramaAction::BlockEvent,
          "Tribe Rivals blocks wild creature_attack (kind 7)");
    CHECK(creature_rivals_logic::evaluate_rivals_drama({true, false, true, false, true, 0, false, false}) ==
              creature_rivals_logic::DramaAction::BlockEvent,
          "Tribe Rivals blocks Guest local food_raid (kind 0)");
    CHECK(creature_rivals_logic::evaluate_rivals_drama({true, false, true, true, false, 0, false, false}) ==
              creature_rivals_logic::DramaAction::Allow,
          "Tribe Rivals allows Host symmetric food_raid (kind 0)");
}

// ============================================================================
// Group 18: Tribe Rivals - Influence, Cooldowns, Wipe Recovery, Combat & Wire
// ============================================================================
static void test_tribe_influence_wipe_combat_and_wire()
{
    printf("[18] tribe_rivals: influence limiter, stage end, wipe shield, raids, pop cap, pets & wire\n");
    using namespace tribe_rivals;

    // GD-32 NpcInfluenceLimiter: blocks Allied/Conquered, 60s CD, 30 max per tribe
    NpcInfluenceLimiter ilim;
    CHECK(ilim.try_grant("k1", 0x401u, NpcRel::Allied, 15, 100.0) == 0, "Allied NPC yields 0 influence");
    CHECK(ilim.try_grant("k1", 0x401u, NpcRel::Conquered, 15, 100.0) == 0, "Conquered NPC yields 0 influence");
    CHECK(ilim.try_grant("k1", 0x401u, NpcRel::Neutral, 15, 100.0) == 15, "1st music grant = 15");
    CHECK(ilim.try_grant("k1", 0x401u, NpcRel::Neutral, 10, 159.0) == 0, "blocked during 60s CD");
    CHECK(ilim.try_grant("k1", 0x401u, NpcRel::Friendly, 10, 160.0) == 10, "2nd gift grant = 10 (total 25)");
    CHECK(ilim.try_grant("k1", 0x401u, NpcRel::Friendly, 15, 225.0) == 5, "3rd grant clamped to remaining 5 (cap 30)");
    CHECK(ilim.try_grant("k1", 0x401u, NpcRel::Friendly, 15, 300.0) == 0, "4th grant yields 0 at cap 30");
    ilim.adopt_key("k1", "k1_new");
    CHECK(ilim.try_grant("k1_new", 0x401u, NpcRel::Friendly, 15, 400.0) == 0, "cap preserved across adopt_key");

    // GD-57 protected NPC damage reduction + alert cooldown
    CHECK(near_f(scale_protected_npc_damage(20.0f, true), 10.0f) && near_f(scale_protected_npc_damage(20.0f, false), 20.0f),
          "protected NPC receives 50% damage");
    CHECK(!should_alert_protected_npc_attack(20.0, 10.0) && should_alert_protected_npc_attack(25.0, 10.0),
          "protected NPC attack alert 15s CD");

    // Stage end evaluation (>50%, min_npcs=2, reversible Allied vs Conquered free_npc, fair tie-break)
    {
        NpcRelations rels;
        bool pres[rivals::kMaxPlayers] = {true, true, false, false};
        rels.set(0, 0x1u, NpcRel::Allied);
        auto ev1 = evaluate_stage_end({0x1u}, pres, rels);
        CHECK(ev1.winner == 255 && ev1.win_needed == 2, "min_npcs=2 blocks premature win on 1 NPC");
        rels.mark_conquered(0, 0x1u);
        rels.mark_conquered(1, 0x2u);
        StageTieMetrics tie{};
        tie.food[0] = 40;
        tie.food[1] = 85;
        auto ev_tie = evaluate_stage_end({0x1u, 0x2u}, pres, rels, &tie);
        CHECK(ev_tie.free_npc == 0 && ev_tie.winner == 1, "exhausted NPC tie-break picks higher food (p1), not slot 0");
        tie.food[0] = 85;
        tie.pop[0] = 6;
        tie.pop[1] = 6;
        tie.reached_at[0] = 200.0;
        tie.reached_at[1] = 200.0;
        CHECK(evaluate_stage_end({0x1u, 0x2u}, pres, rels, &tie).winner == 255, "exact tie returns 255");
    }

    // GD-10 Wipe recovery: PvP-only 30s window, diminishing 300 -> 120 -> 60 -> 0 within 15 min
    {
        PlayerWipeState ws;
        // Non-PvP wipe gets no shield
        auto d0 = step_wipe_recovery(ws, true, true, true, 0, 100.0, 15.0, 300.0);
        CHECK(d0.started_wipe && !d0.pvp_wipe && !d0.immune_now, "PvE wipe grants no PvP shield");
        auto d0r = step_wipe_recovery(ws, true, true, true, 0, 115.0, 15.0, 300.0);
        CHECK(d0r.do_respawn && !d0r.reset_chief_ko && !d0r.immune_now, "PvE respawn does not grant shield or reset KO");
        // Recover to live members
        step_wipe_recovery(ws, true, true, true, 2, 116.0, 15.0, 300.0);

        // 4 consecutive PvP wipes inside 15 min: 300s, 120s, 60s, 0s
        double expected[4] = {300.0, 120.0, 60.0, 0.0};
        double t = 200.0;
        for (int k = 0; k < 4; k++) {
            note_pvp_hit_on(ws, t - 5.0);
            auto dw = step_wipe_recovery(ws, true, true, true, 0, t, 10.0, 300.0);
            CHECK(dw.started_wipe && dw.pvp_wipe && near_d(ws.active_shield_dur, expected[k]),
                  "PvP wipe shield diminishes 300->120->60->0");
            auto dr = step_wipe_recovery(ws, true, true, true, 0, t + 10.0, 10.0, 300.0);
            CHECK(dr.do_respawn && dr.reset_chief_ko, "PvP wipe respawns and resets chief KO");
            break_immunity_on_attack(ws, t + 11.0);
            step_wipe_recovery(ws, true, true, true, 2, t + 12.0, 10.0, 300.0);
            t += 20.0;
        }
        // After > 900s quiet period, shield resets to full 300s
        t += 950.0;
        note_pvp_hit_on(ws, t - 2.0);
        step_wipe_recovery(ws, true, true, true, 0, t, 10.0, 300.0);
        CHECK(near_d(ws.active_shield_dur, 300.0), "diminishing counter resets after 15-min window");
    }

    // Combat, main hut floor, food conservation, away budget, pop cap & tool refund
    CHECK(decide_damage(true, 0, 1, false, false) == DamageDecision::Block, "neutral PvP blocked");
    CHECK(decide_damage(true, 0, 1, true, true) == DamageDecision::ClampMainHut, "War main hut clamped");
    CHECK(decide_damage(true, 0, 1, true, false, true) == DamageDecision::Block, "shielded victim blocked");
    CHECK(near_f(clamp_main_hut_damage(500.0f, 60.0f, 100.0f), 50.0f), "main hut clamps at 10% floor");
    auto cons = conserve_raid_floor_food(3, 4, 20, kRaidFoodFloor);
    CHECK(cons.bundle_deduct == 4 && cons.raider_tribe_deduct == 3 && cons.victim_restore == 7,
          "raid floor conservation takes from bundle then raider tribe");
    CHECK(!can_trigger_war_food_raid(50.0, 35.0, 3) && can_trigger_war_food_raid(55.0, 35.0, 2) &&
              can_trigger_war_food_raid(55.0, 35.0, 1, true),
          "war food raid enforces 20s CD and >=2 attackers or recent kill");
    AwayFoodBudget afb;
    CHECK(afb.consume(1, 80, 10.0, true) == 50, "grace window caps positive food delta at 50");
    CHECK(afb.consume(1, 120, 20.0, false) == 100, "visit cap limits cumulative positive delta to 150");
    CHECK(afb.consume(1, -25, 21.0, false) == -25, "negative spends pass through uncapped");
    CHECK(tribe_pop_cap(0) == 6 && tribe_pop_cap(1) == 9 && tribe_pop_cap(2) == 12 &&
              override_tribe_max_population(true, true, true, 1, 4) == 9,
          "Tribe pop caps 6/9/12 override NPC archetype cap");
    CHECK(tool_sell_refund(1, 0) == 18 && tool_sell_refund(7, 0) == 15 && tool_sell_refund(1, 10) == 11,
          "tool_sell_refund matches retail 75% net formula");

    // PackPetPlan stash/restore/adopt & idempotent spawn
    PackPetPlan pets;
    record_pack_pets(pets, 1, {0x11u, 0u, 0x11u, 0x22u, 0x33u, 0x44u});
    CHECK(pets.species[1].size() == 3, "pack pets deduped and capped at 3");
    pets.stash_player(1, "k_p1");
    pets.adopt_key("k_p1", "k_p1b");
    CHECK(pets.restore_player(2, "k_p1b"), "pack pets restored to new slot 2");
    auto spawn = take_pack_pets_to_spawn(pets, true, true, 2, true, {0x22u});
    CHECK(spawn.size() == 2 && spawn[0] == 0x11u && spawn[1] == 0x33u, "skips existing pet species");
    CHECK(take_pack_pets_to_spawn(pets, true, true, 2, true, {}).empty(), "idempotent second call returns empty");

    // Wire roundtrips: Assign, NpcRels, Gift, PvpHit, DraftApply, FoodSync
    {
        net::Writer w;
        write_assign(w, 9u, {{0, 0x100u, 1.f, 2.f, 3.f, 7, 8, 9}, {1, 0x201u, 100.f, 0.f, 0.f, 10, 11, 12}});
        net::Reader r(w.data.data(), w.data.size());
        uint32_t rev = 0;
        std::vector<AssignEntry> out;
        CHECK(read_assign(r, rev, out) && rev == 9u && out.size() == 2 && out[1].tribe_pol == 0x201u,
              "Tribe Assign roundtrips");
    }
    {
        net::Writer w;
        write_npc_rels(w, 1, {{0x301u, 50.f, 0.f, 0.f, NpcRel::Allied, true}});
        net::Reader r(w.data.data(), w.data.size());
        uint8_t tp = 255;
        std::vector<NpcRelEntry> out;
        CHECK(read_npc_rels(r, tp, out) && tp == 1 && out.size() == 1 && out[0].rel == NpcRel::Allied && out[0].is_protected,
              "Tribe NpcRels roundtrips");
    }
    {
        net::Writer w;
        write_food_sync(w, {CustomOp::Immunity, 2, 120, 1u});
        net::Reader r(w.data.data(), w.data.size());
        FoodSyncMsg m{};
        CHECK(read_food_sync(r, m) && m.op == CustomOp::Immunity && m.player_id == 2 && m.value == 120 && m.tools_mask == 1u,
              "Tribe FoodSync roundtrips");
    }
}

// ============================================================================
// Group 19: Civ Rivals - Base-Nation Selection (2p/3p/4p Near/Middle/Far)
// ============================================================================
static void test_civ_base_selection_2p_3p_4p()
{
    printf("[19] civ_rivals: base-nation selection (2p/3p/4p Near/Middle/Far), quality tier, specialty tie-break\n");
    using namespace civ_rivals_logic;

    Vec3 host{0.f, 0.f, 0.f};
    std::vector<BaseCandidate> cands = {
        {0x101u, {90.f, 0.f, 0.f}, 1, 6, true, false, 0},    // small landlocked: filtered out when large coastal exist
        {0x201u, {100.f, 0.f, 0.f}, 1, 10, false, true, 0},  // Near, coastal, large, Mil
        {0x202u, {115.f, 0.f, 0.f}, 1, 10, false, true, 2},  // Near band (+15m), coastal, large, Eco
        {0x203u, {250.f, 0.f, 0.f}, 1, 10, false, true, 1},  // Middle, coastal, large, Rel
        {0x204u, {420.f, 0.f, 0.f}, 1, 10, false, true, 0},  // Far, coastal, large, Mil
        {0x205u, {440.f, 0.f, 0.f}, 1, 10, false, true, 2},  // Farthest, coastal, large, Eco
    };

    // Quality tier excludes small landlocked 0x101
    auto tier = filter_best_capital_tier(cands, {}, true);
    CHECK(tier.size() == 5 && tier[0].pol_id == 0x201u, "quality filter drops small landlocked city");

    // 2p/3p/4p sequential Near/Middle/Far selection
    uint32_t n1 = select_base_nation(host, cands, rivals::BaseDistance::Near, {}, true, -1);
    uint32_t n2 = select_base_nation(host, cands, rivals::BaseDistance::Near, {n1}, true, -1);
    uint32_t n3 = select_base_nation(host, cands, rivals::BaseDistance::Near, {n1, n2}, true, -1);
    CHECK(n1 == 0x201u && n2 == 0x202u && n3 == 0x203u, "Near 2p/3p/4p picks 0x201, 0x202, 0x203");

    uint32_t f1 = select_base_nation(host, cands, rivals::BaseDistance::Far, {}, true, -1);
    uint32_t f2 = select_base_nation(host, cands, rivals::BaseDistance::Far, {f1}, true, -1);
    uint32_t f3 = select_base_nation(host, cands, rivals::BaseDistance::Far, {f1, f2}, true, -1);
    CHECK(f1 == 0x205u && f2 == 0x204u && f3 == 0x203u, "Far 2p/3p/4p picks 0x205, 0x204, 0x203");

    uint32_t m1 = select_base_nation(host, cands, rivals::BaseDistance::Middle, {}, true, -1);
    uint32_t m2 = select_base_nation(host, cands, rivals::BaseDistance::Middle, {m1}, true, -1);
    uint32_t m3 = select_base_nation(host, cands, rivals::BaseDistance::Middle, {m1, m2}, true, -1);
    CHECK(m1 == 0x203u && m2 != m1 && m3 != m1 && m3 != m2, "Middle 2p/3p/4p picks 3 distinct nations");

    // Specialty tie-break (BUG-2031): within distance band picks matching Eco (0x202), NEVER overrides Far/Near band
    CHECK(select_base_nation(host, cands, rivals::BaseDistance::Near, {}, true, kCitySpecEconomic) == 0x202u,
          "preferred_spec tie-breaks inside Near band (0x202)");
    CHECK(select_base_nation(host, cands, rivals::BaseDistance::Near, {}, true, kCitySpecReligious) == 0x201u,
          "distant Religious nation (250m) never overrides Near band");
    CHECK(select_base_nation(host, cands, rivals::BaseDistance::Far, {}, true, kCitySpecMilitary) == 0x204u,
          "preferred_spec tie-breaks inside Far band (0x204 within 20m of 0x205)");
}

// ============================================================================
// Group 20: Civ Rivals - Planner "TMV1" vs Difficulty Sell-Ratio (100%/75%/50%)
// ============================================================================
static void test_civ_planner_tmv1_and_sell_ratio()
{
    printf("[20] civ_rivals: planner TMV1 turret moves vs difficulty sell-ratio (100%%/75%%/50%%) cost math\n");
    using namespace civ_rivals_logic;

    // Difficulty sell-refund ratios (Easy 0=100%, Normal 1=75%, Hard 2=50%, default=75%)
    CHECK(near_f(difficulty_sell_refund_ratio(0), 1.0f), "Easy sell ratio = 100%");
    CHECK(near_f(difficulty_sell_refund_ratio(1), 0.75f), "Normal sell ratio = 75%");
    CHECK(near_f(difficulty_sell_refund_ratio(2), 0.50f), "Hard sell ratio = 50%");
    CHECK(near_f(difficulty_sell_refund_ratio(99), 0.75f), "default sell ratio = 75%");

    CHECK(near_f(building_sell_refund(1000.0f, false, difficulty_sell_refund_ratio(0)), 1000.0f), "Easy refund 1000");
    CHECK(near_f(building_sell_refund(1000.0f, false, difficulty_sell_refund_ratio(1)), 750.0f), "Normal refund 750");
    CHECK(near_f(building_sell_refund(1000.0f, false, difficulty_sell_refund_ratio(2)), 500.0f), "Hard refund 500");
    CHECK(near_f(building_sell_refund(1000.0f, true, difficulty_sell_refund_ratio(0)), 0.0f), "ruined building refunds 0");
    CHECK(near_f(building_sell_refund(500000.0f, false, 1.0f), kMaxBuildingPrice), "refund capped at kMaxBuildingPrice");

    // Authoritative price & planner spend bounds with TMV1 free turret moves
    CHECK(near_f(authoritative_building_price(1000.0f, 1.0f), 1000.0f), "native price overrides spoofed wire price");
    CHECK(near_f(authoritative_building_price(0.0f, 1200.0f), 1200.0f), "falls back to wire price when native 0");
    // Removed 1 building worth 1000 (Hard 50% -> 500 refund), added 1 building worth 1000, moved 2 turrets (free!)
    float rem_ref_hard = building_sell_refund(1000.0f, false, difficulty_sell_refund_ratio(2));
    float rem_ref_easy = building_sell_refund(1000.0f, false, difficulty_sell_refund_ratio(0));
    CHECK(near_f(authoritative_planner_net_spend(0.0f, 1000.0f, rem_ref_hard), 500.0f),
          "Hard mode enforces >= 500 net spend (blocks spoofed 0 spend)");
    CHECK(near_f(authoritative_planner_net_spend(0.0f, 1000.0f, rem_ref_easy), 0.0f),
          "Easy mode allows 0 net spend for equal swap");
    CHECK(near_f(authoritative_planner_net_spend(-5000.0f, 0.0f, 750.0f), -750.0f),
          "Normal mode caps refund at -750");

    // TMV1 turret-move cap prevents minting turrets beyond existing city count
    CHECK(cap_moved_turrets(5, 2) == 2 && cap_moved_turrets(2, 4) == 2 && cap_moved_turrets(3, 0) == 0,
          "cap_moved_turrets clamps free moved turrets to existing city turret count");

    // Full PlannerSyncMsg roundtrip with ALL 4 optional tails: ORN1 + ROT1 + TUR1 + TMV1
    PlannerSyncMsg pm;
    pm.ci = 3;
    pm.removed.push_back({0x018EB106u, {10.f, 0.f, 5.f}, 1000.f, {}, false});
    pm.moved.push_back({0x018EA2CCu, {1.f, 2.f, 3.f}, {4.f, 5.f, 6.f}, {0.f, 0.f, 0.7071f, 0.7071f}, true});
    pm.added.push_back({0x01A56ABAu, {20.f, 0.f, 10.f}, 1000.f, {0.f, 0.7071f, 0.f, 0.7071f}, true});
    pm.turret_delta = 1;
    pm.removed_turrets.push_back({30.f, 1.f, 2.f});
    pm.net_spend = 750.0f;
    pm.wall_style = 0x55AA1122u;
    pm.removed_ornaments.push_back({7.f, 8.f, 9.f});
    pm.added_ornaments.push_back({0x7777u, {11.f, 12.f, 13.f}});
    pm.added_turrets.push_back({40.f, 1.f, 2.f});
    pm.added_turrets.push_back({45.f, 1.f, 2.f});
    pm.moved_turrets.push_back({{50.f, 0.f, 0.f}, {55.f, 1.f, 0.f}});
    pm.moved_turrets.push_back({{60.f, 0.f, 0.f}, {62.f, 0.f, 3.f}});

    net::Writer w;
    write_planner_sync(w, pm);
    net::Reader r(w.data.data(), w.data.size());
    CHECK(r.u8() == kCmdPlannerSync, "planner sync starts with kCmdPlannerSync");
    PlannerSyncMsg dec{};
    CHECK(read_planner_sync(r, dec) && r.left() == 0, "full ORN1+ROT1+TUR1+TMV1 planner sync decodes cleanly");
    CHECK(dec.ci == 3 && dec.removed.size() == 1 && dec.moved.size() == 1 && dec.added.size() == 1,
          "base building lists preserved");
    CHECK(dec.moved[0].has_rot && near_f(dec.moved[0].rot.w, 0.7071f), "ROT1 quaternion preserved");
    CHECK(dec.wall_style == 0x55AA1122u && dec.added_ornaments.size() == 1 && dec.removed_ornaments.size() == 1,
          "ORN1 ornaments preserved");
    CHECK(dec.added_turrets.size() == 2 && near_f(dec.added_turrets[1].x, 45.f), "TUR1 added turrets preserved");
    CHECK(dec.moved_turrets.size() == 2 && near_f(dec.moved_turrets[0].from.x, 50.f) &&
              near_f(dec.moved_turrets[1].to.z, 3.f),
          "TMV1 moved turrets preserved");

    // Standalone TMV1 without ORN1/ROT1/TUR1 (pure free turret reposition)
    PlannerSyncMsg move_only;
    move_only.ci = 1;
    move_only.turret_delta = 0;
    move_only.net_spend = 0.0f;
    move_only.moved_turrets.push_back({{1.f, 2.f, 3.f}, {4.f, 5.f, 6.f}});
    net::Writer w2;
    write_planner_sync(w2, move_only);
    net::Reader r2(w2.data.data(), w2.data.size());
    CHECK(r2.u8() == kCmdPlannerSync, "move-only starts with kCmdPlannerSync");
    PlannerSyncMsg dec2{};
    CHECK(read_planner_sync(r2, dec2) && dec2.moved_turrets.size() == 1 && near_f(dec2.net_spend, 0.0f),
          "standalone TMV1 without prior optional tails decodes cleanly");
}

// ============================================================================
// Group 21: Civ Rivals - Trade Route Prompts, Accept/Decline/Expiry & War Gate
// ============================================================================
static void test_civ_trade_routes_and_expiry()
{
    printf("[21] civ_rivals: trade route request/accept/decline/expiry, War gate, Influence cooldowns\n");
    using namespace civ_rivals_logic;

    // TradePromptMsg wire roundtrip & validation
    {
        net::Writer w;
        write_trade_prompt(w, {0x4001u, 2});
        net::Reader r(w.data.data(), w.data.size());
        TradePromptMsg out{};
        CHECK(read_trade_prompt(r, out) && out.sender_pol == 0x4001u && out.city_idx == 2, "TradePromptMsg roundtrips");
    }
    {
        net::Writer bad;
        write_trade_prompt(bad, {0x4001u, 0xFF});
        net::Reader br(bad.data.data(), bad.data.size());
        TradePromptMsg out{};
        CHECK(!read_trade_prompt(br, out), "TradePromptMsg rejects city_idx=0xFF");
    }

    // Comm action routing for Trade Route Accept (0xCADAC8A0) & Decline (0x1125D6A9)
    CHECK(is_relayed_civ_comm_action(0xCADAC8A0u) && is_relayed_civ_comm_action(0x1125D6A9u),
          "Trade Route Accept & Decline are relayed comm actions");
    CHECK(together_guest_comm_blocked(0xCADAC8A0u) && together_guest_comm_blocked(0x1125D6A9u),
          "Together mode blocks guest trade accept/decline");
    CHECK(together_guest_suppressed_npc_comm_dialog(0x832B3AA4u),
          "Together suppresses guest incoming NPC trade dialog");
    CHECK(!together_guest_suppressed_npc_comm_dialog(0x6B6AD65Eu),
          "Together preserves NPC Surrender dialog");

    // Trade prompt expiry rules (Pass 3 TC-04)
    CHECK(!should_expire_trade_prompt(10.0, 9.0, 40.0, false, true, true, true, true), "fresh live trade prompt stays open");
    CHECK(!should_expire_trade_prompt(10.5, 9.0, 40.0, false, true, true, true, false),
          "missing vehicle within <2s grace does not expire yet");
    CHECK(should_expire_trade_prompt(11.1, 9.0, 40.0, false, true, true, true, false),
          "missing proposing vehicle after >=2s expires prompt");
    CHECK(should_expire_trade_prompt(10.0, 9.0, 40.0, true, true, true, true, false),
          "responded prompt without vehicle expires immediately");
    CHECK(should_expire_trade_prompt(41.0, 9.0, 40.0, false, true, true, true, true),
          "past expires_at expires prompt");
    CHECK(should_expire_trade_prompt(10.0, 9.0, 40.0, false, false, true, true, true),
          "unassigned target player expires prompt");
    CHECK(should_expire_trade_prompt(10.0, 9.0, 40.0, false, true, false, true, true),
          "dead target city expires prompt");
    CHECK(should_expire_trade_prompt(10.0, 9.0, 40.0, false, true, true, false, true),
          "changed city owner expires prompt");

    int dummy_city_a = 1, dummy_city_b = 2;
    CHECK(can_reset_sender_trade_slot(&dummy_city_a, &dummy_city_a), "resets sender trade slot when pointer matches");
    CHECK(!can_reset_sender_trade_slot(&dummy_city_b, &dummy_city_a), "does not clobber different live trade target");
    CHECK(!can_reset_sender_trade_slot(nullptr, nullptr), "nullptr never resets");

    // War blocks trade routes & TradeDelivery / AlliedTrade Influence cooldowns
    CHECK(war_blocks_trade_route(0, 1, true), "War blocks rival trade route");
    CHECK(!war_blocks_trade_route(0, 1, false), "Neutral/Allied allows rival trade route");
    CHECK(!war_blocks_trade_route(0, -1, true), "NPC trade unaffected by player War flag");
    CHECK(trade_delivery_grants_influence(10.0, -1.0) && !trade_delivery_grants_influence(39.0, 10.0) &&
              trade_delivery_grants_influence(40.0, 10.0),
          "TradeDelivery Influence 30s cooldown");
    CHECK(allied_trade_grants_influence(10.0, -1.0) && !allied_trade_grants_influence(39.0, 10.0) &&
              allied_trade_grants_influence(40.0, 10.0),
          "AlliedTrade Influence 30s cooldown");
}

// ============================================================================
// Group 22: Civ Rivals - DiploDervish Floor vs Unfloored Relation Tracking
// ============================================================================
static void test_civ_diplo_dervish_and_npc_relations()
{
    printf("[22] civ_rivals: DiploDervish floor vs unfloored tracking, NPC relations, Influence anti-bounce\n");
    using namespace civ_rivals_logic;

    // DiploDervish floor vs bypass_floor (Pass 2 #278 / Pass 3 TC-05)
    bool expired = false;
    // Gameplay/UI read (bypass_floor=false): raises -6.0 up to rm_floor=3.0
    float fl = effective_diplo_dervish_score(false, true, 50.0, 140.0, -6.0f, 3.0f, 2.5f, &expired);
    CHECK(near_f(fl, 3.0f) && !expired, "active DiploDervish raises -6.0 to rm_floor 3.0");
    // Uses fallback_floor when rm_floor < 1.0
    float fl_fb = effective_diplo_dervish_score(false, true, 50.0, 140.0, -4.0f, 0.5f, 2.5f, &expired);
    CHECK(near_f(fl_fb, 2.5f) && !expired, "falls back to fallback_floor when rm_floor < 1.0");
    // Raw score already above floor preserved
    float fl_hi = effective_diplo_dervish_score(false, true, 50.0, 140.0, 7.5f, 3.0f, 2.5f, &expired);
    CHECK(near_f(fl_hi, 7.5f) && !expired, "score above floor stays unchanged");
    // Unfloored diplomacy sync / Influence read (bypass_floor=true): ALWAYS sees true raw -6.0!
    float unfloored = effective_diplo_dervish_score(true, true, 50.0, 140.0, -6.0f, 3.0f, 2.5f, &expired);
    CHECK(near_f(unfloored, -6.0f) && !expired, "bypass_floor returns unfloored raw score (-6.0)");
    // Expiry after 90s: reverts to raw -6.0 and sets expired=true
    float fl_exp = effective_diplo_dervish_score(false, true, 141.0, 140.0, -6.0f, 3.0f, 2.5f, &expired);
    CHECK(near_f(fl_exp, -6.0f) && expired, "expired DiploDervish reverts to raw score and reports expired=true");

    // Bidirectional NpcRelationTable sync + high-water anti-bounce Influence guard (GD-38)
    NpcRelationTable tbl;
    auto r0 = tbl.sync_native_slot(0x5001u, 1, 0.0f);
    CHECK(r0.action == NativeSyncAction::ReadInit && r0.influence_award == 0, "first sync is ReadInit");
    auto r1 = tbl.sync_native_slot(0x5001u, 1, 1.5f);
    CHECK(r1.action == NativeSyncAction::ReadBack && r1.influence_award == kDiplomacyImproveInfluenceGain,
          "genuine +1.5 diplomacy improvement grants +5 Influence");
    auto r2 = tbl.sync_native_slot(0x5001u, 1, 3.5f);
    CHECK(r2.action == NativeSyncAction::ReadBack && r2.newly_allied && r2.influence_award == kDiplomacyAllyInfluenceGain,
          "crossing kNpcAllyThreshold (3.0) grants +10 Influence");
    // Insult down to 0.0, then compliment back up to 3.5 -> below peak -> 0 Influence!
    auto r3 = tbl.sync_native_slot(0x5001u, 1, 0.0f);
    auto r4 = tbl.sync_native_slot(0x5001u, 1, 3.5f);
    CHECK(r3.influence_award == 0 && r4.influence_award == 0 && !r4.newly_allied,
          "insult/compliment bounce yields 0 Influence (GD-38 peak guard)");

    // Influence actions: TurnAgainst / SmoothOver set dirty_native and PushNative on next sync
    float nv = 0.0f;
    CHECK(tbl.apply_turn_against(0x5001u, 1, kNpcRelStep, &nv) && near_f(nv, 1.0f) && tbl.is_dirty_native(0x5001u, 1),
          "TurnAgainst shifts -2.5 and marks dirty_native");
    auto rp = tbl.sync_native_slot(0x5001u, 1, 3.5f);
    CHECK(rp.action == NativeSyncAction::PushNative && near_f(rp.target_native, 1.0f),
          "dirty slot requests PushNative instead of overwriting with stale native value");
    tbl.confirm_native_push(0x5001u, 1, 1.0f);
    CHECK(!tbl.is_dirty_native(0x5001u, 1), "confirm_native_push clears dirty flag");
    CHECK(tbl.apply_smooth_over(0x5001u, 0, kNpcRelStep, &nv) && near_f(nv, 2.5f),
          "SmoothOver shifts actor +2.5 independently of rival");

    // Guardrail #4 (rel_calc_abs_spoof_side) & reciprocal gift anti-farm
    CHECK(rel_calc_abs_spoof_side(true, true, true, true) == 0, "never spoof both sides of PvP pair");
    CHECK(rel_calc_abs_spoof_side(true, true, false, false) == 1, "spoof Guest side A vs NPC B");
    CHECK(rel_calc_abs_spoof_side(false, false, true, true) == 2, "spoof Guest side B vs NPC A");
    CHECK(gift_grants_influence(500.0f, 100.0, -1.0, -1000.0), "500+ gift grants influence");
    CHECK(!gift_grants_influence(499.0f, 100.0, -1.0, -1000.0), "<500 gift grants no influence");
    CHECK(!gift_grants_influence(1000.0f, 120.0, 100.0, -1000.0), "30s sender gift CD enforced");
    CHECK(!gift_grants_influence(1000.0f, 200.0, -1.0, 100.0), "180s reciprocal gift suppressed");
    CHECK(near_f(comm_gift_rel_scale(0x410C4A65u, 1000.0f, false), 10.0f) &&
              near_f(comm_gift_rel_scale(0x410C4A65u, 1000.0f, true), 1000.0f / 300.0f) &&
              near_f(comm_gift_rel_scale(0x23A2D684u, 800.0f, true), 1.0f),
          "alliance-aware Gift (3x) and Tribute (2x) divisors match EP1");
}

// ============================================================================
// Group 23: Civ Rivals - Buyout, Specialty, Superweapons, Win & Persistence
// ============================================================================
static void test_civ_buyout_specialty_sw_and_persistence()
{
    printf("[23] civ_rivals: buyout bids, specialty rules, superweapons, stage win, NationMemory persistence\n");
    using namespace civ_rivals_logic;

    // City buyout gate (BUG-2033 / P1-33) & discrete bid tiers (EP1)
    CHECK(can_buy_city_blocked(0, 1, true, true, false), "cannot buy player capital even at War");
    CHECK(can_buy_city_blocked(0, 1, true, false, true), "cannot buy offline reserved capital");
    CHECK(can_buy_city_blocked(-1, 1, false, false, false), "Economic NPC blocked from auto-buying human city");
    CHECK(can_buy_city_blocked(0, 1, false, false, false), "cannot buy Neutral/Allied rival city");
    CHECK(!can_buy_city_blocked(0, 1, true, false, false), "can buy non-capital War rival city");
    CHECK(!can_buy_city_blocked(0, -1, false, false, false), "can buy NPC city");

    auto b_rej = validate_buy_city_bid(8000.0f, 10000.0f);
    CHECK(!b_rej.accepted, "bid < real_price - 1200 rejected");
    auto b_under = validate_buy_city_bid(16000.0f, 16500.0f);
    CHECK(b_under.accepted && near_f(b_under.charge, 16000.0f) &&
              b_under.diplo_event == kEventBuyCityUnder && near_f(b_under.diplo_scale, -1.0f),
          "underbid in [real-1200, real-120) triggers BuyCityUnder (-1.0)");
    auto b_over = validate_buy_city_bid(24000.0f, 16000.0f);
    CHECK(b_over.accepted && near_f(b_over.charge, 24000.0f) &&
              b_over.diplo_event == kEventBuyCityOver && near_f(b_over.diplo_scale, 2.0f),
          "overbid >= real+1200 triggers BuyCityOver (+2.0)");
    auto b_leg = validate_buy_city_bid(0.0f, 12345.0f);
    CHECK(b_leg.accepted && near_f(b_leg.charge, 12345.0f) && b_leg.diplo_event == 0,
          "legacy wire_price=0 pays real_price");

    // Starting specialty rules (GD-37)
    CHECK(can_pick_starting_specialty(true, 1, kCitySpecEconomic, false, 60.0, 0), "valid starting spec pick");
    CHECK(!can_pick_starting_specialty(true, 2, kCitySpecEconomic, false, 60.0, 0), "2 cities blocks spec pick");
    CHECK(!can_pick_starting_specialty(true, 1, kCitySpecEconomic, true, 60.0, 0), "already picked blocks repeat");
    CHECK(!can_pick_starting_specialty(true, 1, kCitySpecEconomic, false, 120.5, 0), "past 120s window blocks spec pick");
    CHECK(!can_pick_starting_specialty(true, 1, kCitySpecEconomic, false, 30.0, 1), "extra specialty vehicle blocks pick");
    CHECK(civ_air_unlocked_level(3) && !civ_air_unlocked_level(2), "Air unlocks at civ level >= 3");

    // Superweapons: costs, Static Bomb 9 hostile vs 3/10/11 friendly, capital siege, Holomessiah wave
    CHECK(near_f(superweapon_cost(0, 5), 4000.0f) && near_f(superweapon_cost(1, 5), 16000.0f) &&
              near_f(superweapon_cost(9, 5), 2000.0f) && near_f(superweapon_cost(2, 4), 48000.0f) &&
              superweapon_cost(12, 1) < 0.0f,
          "superweapon_cost matches GOG 2024 table");
    CHECK(is_global_superweapon(2) && is_global_superweapon(5) && is_global_superweapon(8) && !is_global_superweapon(9),
          "global superweapons are 2/5/8");
    CHECK(is_hostile_targeted_superweapon(9) && !is_hostile_targeted_superweapon(3) &&
              !is_hostile_targeted_superweapon(10) && !is_hostile_targeted_superweapon(11),
          "Static Bomb (9) is hostile targeted; Healing/Invuln/DiploDervish are friendly");

    std::array<PlayerNation, kMaxPlayers> nations{};
    nations[0] = {0, 0x1001u, {0.f, 0.f, 500.f}, 5000.f, true, 0, true, true};
    nations[1] = {1, 0x2001u, {500.f, 0.f, 0.f}, 4000.f, true, 2, false, true};
    CHECK(superweapon_blocked_by_capital(0, 9, true, {400.f, 0.f, 0.f}, nations), "Static Bomb blocked inside 155m radius");
    CHECK(!superweapon_blocked_by_capital(0, 11, true, {500.f, 0.f, 0.f}, nations), "DiploDervish allowed near rival capital");
    CHECK(!superweapon_blocked_by_capital(0, 2, false, {0.f, 0.f, 0.f}, nations), "global ICBM allowed without point target");
    CHECK(capital_siege_gate(true, true, false, 5, 300.f, 1000.f, 100.f) == CapitalDamageAction::ClampHp,
          "PvP capital Hall damage below 25% floor clamps");
    CHECK(capital_siege_gate(true, false, false, 2, 100.f, 100.f, 50.f) == CapitalDamageAction::BlockAndRepel,
          "GD-61 protects last 2 buildings of capital against PvP too");
    CHECK(near_f(clamped_hall_damage(300.f, 1000.f, 100.f), 50.f), "Hall damage clamped exactly to 250 HP floor");
    CHECK(holomessiah_wave_dot(0.f, 0.f, 500.f, 500.f, 10.0f, 0.f, 0.f, 500.f) > 0.0f &&
              holomessiah_should_affect_city(false, false, 0.5f) &&
              !holomessiah_should_affect_city(false, true, 0.5f),
          "Holomessiah wave dot and capture-block exemption");
    CHECK(gift_credit_fits(999000.0f, 999.0f) && !gift_credit_fits(999000.0f, 1000.0f),
          "gift_credit_fits enforces 999999 cap");

    // Stage win with unspawned expansion sites (GD-14)
    CityCounts cc{};
    cc.present[0] = cc.present[1] = true;
    cc.non_cap_cities[0] = 2;
    cc.total_cities[0] = 3;
    cc.free_npc_cities = 0;
    cc.total_contestable = 2;
    cc.expansion_sites_left = 4; // 6 total contestable -> need 4
    CHECK(!evaluate_stage_win(cc).has_winner, "GD-14 prevents winning at 2/2 while 4 expansion sites remain");
    cc.expansion_sites_left = 0;
    auto sw = evaluate_stage_win(cc);
    CHECK(sw.has_winner && sw.winner == 0, "wins once all sites spawned and >50% held");

    // NationMemory persistence roundtrip (including 0x53 picked & 0x4C locked tails) + reclaim
    NationMemory mem;
    mem.remember("k_g1", 0x2001u, {500.f, 0.f, 0.f}, kCitySpecEconomic, true, true);
    mem.remember("k_g2", 0x2002u, {0.f, 500.f, 0.f}, kCitySpecReligious, false, true);
    net::Writer nw;
    write_saved_nations(nw, mem);
    net::Reader nr(nw.data.data(), nw.data.size());
    NationMemory dec_mem;
    CHECK(read_saved_nations(nr, dec_mem), "NationMemory decodes with 0x53 + 0x4C tails");
    CHECK(dec_mem.specialty_picked("k_g1") && dec_mem.specialty_locked("k_g1"), "k_g1 picked & locked preserved");
    CHECK(!dec_mem.specialty_picked("k_g2") && dec_mem.specialty_locked("k_g2"), "k_g2 locked-only preserved");
    CHECK(dec_mem.is_reserved_offline_capital(0x2001u, {505.f, 0.f, 0.f}, false), "offline capital protected by pos");
    CHECK(!dec_mem.is_reserved_offline_capital(0x2001u, {0.f, 0.f, 500.f}, false), "non-capital city of offline player remains contestable");
    std::vector<BaseCandidate> live_civs = {{0x9999u, {504.f, 2.f, 0.f}, 1, 10, false, true, 2}};
    CHECK(dec_mem.find_reclaim("k_g1", live_civs, {}) == 0x9999u, "reclaim falls back to capital pos when pol_id shifts");

    // Wire roundtrip of SK_ASSIGN with 0x50 can_pick_spec_mask tail + fog-of-war wealth masking
    auto masked = mask_assign_for_peer(nations, 1, {false, true, false, false});
    CHECK(near_f(masked[0].wealth, 0.0f) && near_f(masked[1].wealth, 4000.0f), "non-allied peer wealth masked to 0");
    net::Writer aw;
    write_assign(aw, masked);
    net::Reader ar(aw.data.data(), aw.data.size());
    std::array<PlayerNation, kMaxPlayers> dec_n{};
    CHECK(read_assign(ar, dec_n) && dec_n[0].has_can_pick_spec && dec_n[0].can_pick_spec && !dec_n[1].can_pick_spec &&
              dec_n[1].cap_specialty == 2,
          "Civ SK_ASSIGN roundtrips with specialty & 0x50 can_pick_spec_mask tail");
}

// ============================================================================
// Group 24: Space Rivals - Emigration Selection, Liftoff FSM & Clean Relinquish
// ============================================================================
static void test_space_emigration_and_liftoff_fsm()
{
    printf("[24] space_rivals: emigration base-star selection (2p/3p/4p), liftoff FSM, clean relinquish\n");
    using namespace spacerivals;

    HomeRef ref{};
    ref.star_id = 100u;
    ref.planet_id = 1001u;
    ref.type = 5; // T3
    ref.is_moon = false;
    ref.atmo = 0.5f;
    ref.temp = 0.5f;
    ref.water = 0.5f;
    ref.spice_id = kSpiceRed;
    ref.dist_to_core = 120.0f;

    auto mk = [](uint32_t sid, uint32_t pid, float dhost, float dcore, uint32_t spice, int32_t stype = 4,
                 int32_t ptype = 5, bool moon = false) {
        CandidatePlanet c;
        c.star_id = sid;
        c.planet_id = pid;
        c.star_type = stype;
        c.planet_type = ptype;
        c.is_moon = moon;
        c.dist_from_host = dhost;
        c.dist_to_core = dcore;
        c.spice_id = spice;
        c.atmo = c.temp = c.water = 0.5f;
        return c;
    };

    // Filtering checks (SPACE-11 star types 4..16 incl. binary 10, reject core 1 / black hole 2 / proto 3)
    CHECK(!is_suitable_emigration_planet(mk(201, 2011, 12.f, 120.f, kSpiceRed, 1), 100, {}), "core star rejected");
    CHECK(!is_suitable_emigration_planet(mk(202, 2021, 12.f, 120.f, kSpiceRed, 2), 100, {}), "black hole rejected");
    CHECK(!is_suitable_emigration_planet(mk(203, 2031, 12.f, 120.f, kSpiceRed, 3), 100, {}), "proto-disk rejected");
    CHECK(is_suitable_emigration_planet(mk(204, 2041, 12.f, 120.f, kSpiceRed, 10), 100, {}), "binary star (10) accepted");

    // Candidate pool testing Near/Middle/Far + Red spice parity + dist_to_core parity across 2p/3p/4p
    std::vector<CandidatePlanet> pool = {
        mk(301, 3011, 12.f, 121.f, kSpiceRed),          // idx 0: Near, Red spice, matching core dist
        mk(302, 3021, 12.f, 121.f, 0xDEADBEEFu),        // idx 1: Near, Purple spice (+120 penalty)
        mk(303, 3031, 12.f, 80.f, kSpiceRed),           // idx 2: Near, 40pc closer to core (steep core penalty)
        mk(304, 3041, 28.f, 119.f, kSpiceRed),          // idx 3: Middle, Red spice, matching core dist
        mk(305, 3051, 55.f, 122.f, kSpiceRed),          // idx 4: Far, Red spice, matching core dist
        mk(306, 3061, 14.f, 121.f, kSpiceRed, 4, 5, true), // idx 5: Moon (+400 penalty)
    };
    std::set<uint32_t> reserved;
    int g1 = pick_emigration_planet(pool, ref, ::rivals::BaseDistance::Near, reserved);
    CHECK(g1 == 0, "Near picks Red-spice core-matched full planet 301");
    reserved.insert(pool[(size_t)g1].star_id);
    int g2 = pick_emigration_planet(pool, ref, ::rivals::BaseDistance::Middle, reserved);
    CHECK(g2 == 3, "Middle picks 304 while 301 reserved");
    reserved.insert(pool[(size_t)g2].star_id);
    int g3 = pick_emigration_planet(pool, ref, ::rivals::BaseDistance::Far, reserved);
    CHECK(g3 == 4, "Far picks 305 while 301 & 304 reserved");

    // GuestEmigMachine liftoff phases (BUG-1555 / Pass 2 #320 #8b)
    GuestEmigMachine fsm;
    EmigrationRecord rec{1, 100u, 1001u, 301u, 3011u, 3, "Old", "New", false, false};
    CHECK(fsm.next_step(1, rec, 1001u, 0, 1001u, 100u) == EmigStep::CreateHome, "phase 1: CreateHome");
    fsm.mark_home_created(1, 3011u);
    CHECK(fsm.next_step(1, rec, 3011u, 0, 1001u, 100u) == EmigStep::None &&
              !fsm.needs_task(1, rec, 3011u, 0, 1001u, 100u),
          "RelinquishHost deferred while landed on host homeworld (no 60Hz spin)");
    CHECK(!fsm.needs_task(1, rec, 3011u, 0, 9999u, 900u, true),
          "RelinquishHost deferred on non-home host colony surface too");
    CHECK(fsm.next_step(1, rec, 3011u, 1, 1001u, 100u) == EmigStep::RelinquishHost, "after liftoff (ctx=1): RelinquishHost");
    fsm.host_relinquished = true;
    CHECK(fsm.next_step(1, rec, 3011u, 1, 1001u, 100u) == EmigStep::TeleportHome, "still at host star -> TeleportHome");
    fsm.teleported = true;
    CHECK(!fsm.needs_task(1, rec, 3011u, 1, 3011u, 301u), "completed FSM needs no task");

    // Clean relinquish fixes orphaned tech-5 star (BUG-1567) & upright surface quaternion
    RelinquishedStarState rst{0x1234u, 5u, 0xFu, {5u, 2u, 5u}};
    apply_clean_relinquish(rst, true);
    CHECK(rst.empire_id == 0xFFFFFFFFu && rst.star_tech == kRelinquishedTechLevel &&
              !is_orphaned_tech5_star(rst.empire_id, rst.star_tech) &&
              rst.planet_techs[0] == 1u && rst.planet_techs[1] == 2u && rst.planet_techs[2] == 1u,
          "apply_clean_relinquish downgrades tech 5 -> 1 preserving non-5 planets");
    CHECK(pick_color_fallback_home_star(0xFFFFFFFFu, false, {0u, 301u, 302u}) == 301u, "color fallback picks owned star");

    float q[4] = {};
    city_surface_quat(300.f, -200.f, 150.f, q);
    CHECK(city_quat_upright(300.f, -200.f, 150.f, q[0], q[1], q[2], q[3]), "city_surface_quat aligns +Z radially outward");

    // Emigration unlock plan grants Colony Pack strictly once
    auto up1 = emigration_unlock_plan(true, true, false, true, false, true, true,
                                      false, false, false, false, false, false, false, false, false, false, false,
                                      false, false);
    auto up2 = emigration_unlock_plan(true, true, false, true, false, true, true,
                                      true, true, true, true, true, true, true, true, true, true, true,
                                      false, true);
    CHECK(up1.grant_place_colony && up1.grant_interstellar && up1.set_mission201, "first emigration grants starter tools & Colony Pack");
    CHECK(!up2.grant_place_colony && !up2.any(), "rejoin with colony_pack_already_granted never re-grants $150k Colony Pack");
    CHECK(should_defer_emig_teleport(true, false, false, false) && !should_defer_emig_teleport(true, false, false, true),
          "defers teleport until Interstellar Drive confirmed");
}

// ============================================================================
// Group 25: Space Rivals - 16-Entry NPC UI Ranking & Influence Validation/Debt
// ============================================================================
static void test_space_npc_ui_ranking_and_influence()
{
    printf("[25] space_rivals: 16-entry NPC UI ranking (Allied > Hostile > Neutral) & Influence validation/debt\n");
    using namespace spacerivals;

    // Construct 25 NPC empires: 20 Neutral ("AAA_Neutral_00..19"), 3 Hostile (2 by rel<=-25, 1 by flag_war),
    // 2 Allied (strictly flag_ally==true), plus 1 high-rel (+85) WITHOUT flag_ally (must rank Neutral, not Allied!)
    std::vector<SpaceNpcSnapshot> snaps;
    for (int i = 0; i < 20; i++) {
        char nm[32];
        snprintf(nm, sizeof nm, "AAA_Neutral_%02d", i);
        snaps.push_back({0x80001000u + (uint32_t)i, nm, 10.0f, false, false});
    }
    snaps.push_back({0x80002001u, "ZZZ_HighRelNotAlly", 85.0f, false, false}); // NOT allied without flag_ally (SGA-18)!
    snaps.push_back({0x80003001u, "ZZZ_HostileByRel", -30.0f, false, false});
    snaps.push_back({0x80003002u, "ZZZ_HostileByWar", 0.0f, false, true});
    snaps.push_back({0x80003003u, "unknown", -50.0f, false, false});
    snaps.push_back({0x80004001u, "ZZZ_Ally_B", 80.0f, true, false});
    snaps.push_back({0x80004002u, "ZZZ_Ally_A", 75.0f, true, false});

    auto ui = build_space_npc_ui_list(snaps, true);
    CHECK(ui.size() == kMaxSpaceNpcUiEntries && ui.size() == 16, "Space NPC UI capped at exactly 16 entries");
    // Entries 0..1: Allied (sorted alphabetically: ZZZ_Ally_A, ZZZ_Ally_B)
    CHECK(ui[0].npc_id == 0x80004002u && ui[0].allied && ui[0].can_protect && !ui[0].hostile, "rank 0: Allied A first");
    CHECK(ui[1].npc_id == 0x80004001u && ui[1].allied && ui[1].can_protect, "rank 1: Allied B second");
    // Entries 2..4: ALL 3 Hostile empires survive above the 20 alphabetically-earlier AAA_Neutral entries!
    CHECK(ui[2].hostile && !ui[2].allied && !ui[2].can_protect && ui[2].can_smooth && ui[2].can_turn,
          "rank 2: Hostile ranked strictly ahead of Neutral");
    CHECK(ui[3].hostile && ui[4].hostile, "all 3 Hostile NPCs survive 16-entry cap");
    // Entry with "unknown" name formatted as "Empire #N (War, -50)"
    bool saw_clean_empire_name = false;
    for (int i = 2; i <= 4; i++) {
        if (ui[(size_t)i].npc_id == 0x80003003u)
            saw_clean_empire_name = ui[(size_t)i].label.rfind("Empire #", 0) == 0;
    }
    CHECK(saw_clean_empire_name, "literal 'unknown' empire name replaced with 'Empire #N'");
    // Remaining 11 entries (5..15) are Neutral; high-rel ZZZ_HighRelNotAlly was ranked as Neutral (evicted after AAA_Neutral_00..10)
    CHECK(!ui[5].allied && !ui[5].hostile && ui[5].npc_id == 0x80001000u, "rank 5 starts Neutral tier");
    for (const auto& item : ui)
        CHECK(item.npc_id != 0x80002001u, "high-rel without flag_ally ranked Neutral, not Allied (SGA-18)");

    // can_smooth false at rel >= 95; can_turn false when !has_rival
    auto ui_solo = build_space_npc_ui_list({{0x80005001u, "Maxed", 95.0f, true, false}}, false);
    CHECK(ui_solo.size() == 1 && !ui_solo[0].can_turn && ui_solo[0].can_protect && !ui_solo[0].can_smooth,
          "can_turn gated on has_rival; can_smooth false at rel >= 95");

    // TurnAgainst/Protect/SmoothOver validation & Space Influence scaling/events/debt (GD-23)
    CHECK(is_valid_space_npc_pol_id(0x80001234u) && !is_valid_space_npc_pol_id(0x00001234u) &&
              !is_valid_space_npc_pol_id(0xFFFFFFFFu),
          "Space NPC pol ID requires high bit and != 0xFFFFFFFF");
    CHECK(hostile_influence_event(0) != hostile_influence_event(1) &&
              hostile_influence_event(0) == hostile_influence_event(4),
          "hostile influence events rotate across 4 IDs");
    CHECK(friendly_influence_event(0) != friendly_influence_event(1) &&
              friendly_influence_event(0) == friendly_influence_event(4),
          "friendly influence events rotate across 4 IDs");
    CHECK(influence_gain_for_event(0x0526E519u) == kInfMissionGain &&
              influence_gain_for_event(0x0526E527u) == kInfTradeGain &&
              influence_gain_for_event(0x0526E51Fu) == kInfGiftGain &&
              influence_gain_for_event(0x12345678u) == 0,
          "Space influence earn events map to 15/10/10/0");
    CHECK(influence_buy_space_cost(50) == 50000 && space_draft_payout_money(400) == 40000,
          "Space buy 1000x and Civ->Space draft payout 100x");

    int32_t debt = 0;
    CHECK(apply_money_charge_with_debt(30000, 50000, debt) == 30000 && debt == 20000,
          "shortfall carries 20,000 unpaid debt");
    CHECK(!can_buy_influence_with_debt(100000, 50000, debt), "unpaid debt blocks further Influence buys");
    CHECK(apply_money_charge_with_debt(25000, 0, debt) == 20000 && debt == 0, "subsequent payment clears debt");
    CHECK(can_buy_influence_with_debt(50000, 50000, debt), "cleared debt re-enables Influence buys");

    // Integrated Space TurnAgainst / Protect / SmoothOver validation with rivals::Influence
    ::rivals::Influence sp_inf;
    sp_inf.earn(0, 100);
    sp_inf.earn(1, 100);
    uint32_t allied_npc = ui[0].npc_id;
    uint32_t hostile_npc = ui[2].npc_id;
    CHECK(!sp_inf.try_spend_protect(1, hostile_npc, 10.0, [&]() { return ui[2].can_protect; }).empty(),
          "Space Protect rejected on non-allied NPC (can_protect=false)");
    CHECK(sp_inf.try_spend_protect(1, allied_npc, 10.0, [&]() { return is_valid_space_npc_pol_id(allied_npc) && ui[0].can_protect; }).empty(),
          "Space Protect succeeds on valid Allied NPC");
    CHECK(!sp_inf.spend_turn_against(0, allied_npc, 1, 20.0).empty(),
          "Space TurnAgainst blocked by active rival Protect");
    CHECK(sp_inf.spend_turn_against(0, hostile_npc, 1, 20.0).empty(),
          "Space TurnAgainst succeeds on unprotected NPC");
    CHECK(!sp_inf.spend_turn_against(0, hostile_npc, 1, 50.0).empty(),
          "Space TurnAgainst enforces 60s per-(actor, action, npc) cooldown");
    CHECK(sp_inf.spend_smooth_over(0, hostile_npc, 25.0).empty(),
          "Space SmoothOver succeeds independently of TurnAgainst cooldown");
}

// ============================================================================
// Group 26: Space Rivals - Colony Capture Handoff, loser_id Validation & R7 Protection
// ============================================================================
static void test_space_colony_capture_and_r7_protection()
{
    printf("[26] space_rivals: colony capture handoff, loser_id validation, RecentStarOwnership, R7 protection\n");
    using namespace spacerivals;

    // Colony capture relay & loser_id validation (GD-22)
    CHECK(should_relay_war_colony_capture(true, false, true, true, 1, 0), "valid War non-home capture relays");
    CHECK(!should_relay_war_colony_capture(true, true, true, true, 1, 0), "protected homeworld capture never relays");
    CHECK(!should_relay_war_colony_capture(true, false, false, true, 1, 0), "non-War capture never relays");
    CHECK(!should_relay_war_colony_capture(true, false, true, false, 1, 0), "not captured by me never relays");
    CHECK(!should_relay_war_colony_capture(true, false, true, true, 0, 0), "loser_id == winner_id rejected");
    CHECK(!should_relay_war_colony_capture(true, false, true, true, 255, 0), "invalid loser_id=255 rejected");
    CHECK(!should_relay_war_colony_capture(true, false, true, true, 4, 0), "out-of-range loser_id=4 rejected");
    CHECK(!should_relay_war_colony_capture(false, false, true, true, 1, 0), "inactive rivals never relays");

    // RecentStarOwnership (SGA-33): validates loser owned star within 15s grace; rejects spoofed star IDs
    RecentStarOwnership rso;
    rso.note(1, 0x501u, 100.0);
    rso.note(1, 0xFFFFFFFFu, 100.0); // invalid star ignored
    CHECK(rso.owned_recently(1, 0x501u, 114.9), "star owned within 15s grace");
    CHECK(!rso.owned_recently(1, 0x501u, 115.1), "star expired after 15s grace");
    CHECK(!rso.owned_recently(1, 0x999u, 105.0), "spoofed unowned star rejected");
    CHECK(!rso.owned_recently(2, 0x501u, 105.0), "wrong player slot rejected");
    rso.on_leave(1);
    CHECK(rso.count_for(1) == 0, "on_leave clears player star ownership cache");

    // Cap enforcement at kMaxStarsPerPlayer = 128 + stale eviction
    for (uint32_t i = 1; i <= 128; i++)
        rso.note(2, 0x1000u + i, 10.0);
    CHECK(rso.count_for(2) == 128, "tracks up to 128 stars");
    rso.note(2, 0x2000u, 12.0); // all 128 fresh -> rejected
    CHECK(!rso.owned_recently(2, 0x2000u, 12.0), "cap prevents unbounded growth while entries fresh");
    rso.note(2, 0x2000u, 30.0); // old entries > 15s evicted -> accepted!
    CHECK(rso.owned_recently(2, 0x2000u, 30.0) && rso.count_for(2) == 1, "stale entries evicted on cap pressure");

    // SGA-03 drainable colony loss check
    CHECK(!has_drainable_colony_loss({}, 0x501u), "empty pending queue not drainable");
    CHECK(!has_drainable_colony_loss({0x501u}, 0x501u), "landed star deferred");
    CHECK(has_drainable_colony_loss({0x501u, 0x502u}, 0x501u), "non-landed queued star is drainable");

    // R7 HomeProtectionTable + GD-21 PvE vs Rival scoping + PlaceObj classification
    HomeProtectionTable hp;
    hp.set(0, 100u, 1001u);
    hp.set(1, 301u, 3011u);
    uint8_t own = 255;
    CHECK(hp.should_block_tool(kToolPlanetBuster, 3011u, &own) && own == 1, "Planet Buster blocked on p1 homeworld");
    CHECK(hp.should_block_tool(kToolFanaticalFrenzy, 1001u, &own) && own == 0, "Fanatical Frenzy blocked on p0 homeworld");
    CHECK(hp.should_block_tool(kToolGravitationWave, 3011u, &own), "Gravitation Wave blocked on homeworld");
    CHECK(!hp.should_block_tool(0x12345678u, 3011u), "ordinary tool allowed");
    // Slot reuse preserves displaced homeworld in offline_homes; rebuild prunes stale homes (BUG-1732)
    hp.set(1, 401u, 4011u);
    CHECK(hp.is_protected_planet(3011u, &own) && own == 255, "displaced homeworld preserved offline");
    hp.rebuild({{0, 100u, 1001u}, {1, 401u, 4011u}}, {});
    CHECK(!hp.is_protected_planet(3011u) && hp.is_protected_planet(4011u), "rebuild prunes stale displaced homeworld");

    // GD-21: PvE Grox/pirate allowed on homeworld; rival blocked
    CHECK(is_rival_homeworld_attacker(1, 0, 0xAAAu, 0xAAAu, false, false), "local host attacking p1 home is rival");
    CHECK(!is_rival_homeworld_attacker(0, 0, 0x999u, 0xAAAu, false, false), "NPC/Grox attacking own home is PvE");
    CHECK(is_rival_homeworld_attacker(0, 0, 0xBBBu, 0xAAAu, true, false), "rival mirror attacking own home is rival");
    CHECK(r7_should_block_star_transfer(true, false, false, 0x1u, 0x2u, true), "blocks rival star transfer");
    CHECK(!r7_should_block_star_transfer(true, false, false, 0x1u, 0x2u, false), "allows PvE star transfer");
    CHECK(!r7_should_block_star_transfer(true, false, false, 0x1u, 0x1u, true), "allows idempotent self refresh");
    CHECK(r7_should_block_destroy_city(true, true) && !r7_should_block_destroy_city(true, false),
          "DestroyCity R7 scoped strictly to rival attackers");
    CHECK(near_f(r7_city_hp_floor(1000.0f), 200.0f) && near_f(r7_city_hp_floor(300.0f), 100.0f),
          "R7 city HP floor = max(min(max_hp, 100), 20%)");
    CHECK(!allow_rivals_world_packet(true, true, false, true, true), "protected homeworld blocks even at War");
    CHECK(!allow_rivals_world_packet(true, false, false, true, false), "non-home rival colony requires War");
    CHECK(allow_rivals_world_packet(true, false, false, true, true), "non-home rival colony allows War packet");
    CHECK(legacy_rivalry_mode_switch_blocked(true, true, false) &&
              legacy_rivalry_mode_switch_blocked(true, false, true) &&
              !legacy_rivalry_mode_switch_blocked(true, false, false),
          "GD-16 legacy rivalry mode switch guard");
    CHECK(classify_rival_place_object(true, false, false, true) == RivalPlaceObjAction::SkipRivalEmbassy,
          "rival Embassy placement skipped");
    CHECK(classify_rival_place_object(true, false, true, false) == RivalPlaceObjAction::RestampUberTurret,
          "rival Uber Turret restamped to rival pol");
    CHECK(classify_place_uber_hook(true, true, 0xBBBu, 0xAAAu) == PlaceUberHookAction::PlanetEnterRestamp,
          "Planet_Enter restamps rival Uber Turret");

    // DraftPayoutTracker & partition_pending_host_money
    DraftPayoutTracker dpt;
    uint32_t seq1 = 0, seq2 = 0;
    CHECK(dpt.prepare_send(1, 20000, 10.0, seq1) && seq1 > 0, "first Civ->Space payout send succeeds");
    CHECK(!dpt.prepare_send(1, 20000, 12.0, seq2), "throttled inside 5s retry window");
    CHECK(dpt.prepare_send(1, 20000, 15.0, seq2) && seq2 == seq1, "retries same seq after 5s");
    CHECK(!dpt.on_ack(1, seq1 + 1) && dpt.on_ack(1, seq1), "strict seq ACK removes inflight");

    std::vector<int> apply_d;
    std::vector<PendingHostMoney> rem_d;
    partition_pending_host_money({{1u, 500}, {2u, -300}, {2u, 1000}}, true, true, false, false, 2u, apply_d, rem_d);
    CHECK(apply_d.empty() && rem_d.size() == 2, "retains current-epoch money deltas while host away from Space");
    std::vector<PendingHostMoney> rem_d2;
    partition_pending_host_money(rem_d, true, true, true, true, 2u, apply_d, rem_d2);
    CHECK(apply_d.size() == 2 && apply_d[0] == -300 && apply_d[1] == 1000 && rem_d2.empty(),
          "applies retained deltas upon returning to Space");
}

// ============================================================================
// Group 27: Space Rivals - g_finale & g_chronicle_tracker Disk Persistence v1/v2
// ============================================================================
static void test_space_finale_and_chronicle_persistence()
{
    printf("[27] space_rivals: g_finale & g_chronicle_tracker disk persistence v1/v2 roundtrip\n");
    using namespace spacerivals;

    EmigrationStore emig;
    emig.by_key["k_g1"] = {1, 100u, 1001u, 301u, 3011u, 3, "Earth|1", "Alpha\nPrime", true, true};
    emig.by_key["k_g2"] = {2, 100u, 1001u, 304u, 3041u, 2, "Earth", "Beta", true, false};

    ::rivals::Chronicle chr;
    chr.add_points(0, ::rivals::Stage::Civ, 100, "stage win");
    chr.add_points(1, ::rivals::Stage::Space, kPtsCoreFinale, "galaxy core");

    FinaleState fin;
    CHECK(fin.claim_first(1) && !fin.claim_first(0), "FinaleState claims strictly first Core finisher");
    fin.snapshot_chronicle(chr);
    CHECK(fin.awarded && fin.first_player == 1 && fin.winner == 1 && fin.totals[0] == 100 && fin.totals[1] == 150,
          "FinaleState snapshots Chronicle totals and winner");

    std::string names[4] = {"Host", "Alice", "", ""};
    bool pres[4] = {true, true, false, false};
    CHECK(fin.format_summary(names, pres, false).find("Alice reached the core first (+150)") != std::string::npos,
          "EN finale summary formatted");
    CHECK(fin.format_summary(names, pres, true).find("Alice") != std::string::npos, "RU finale summary formatted");

    SpaceChronicleTracker ct;
    ct.seed_colonies(0, {1001u, 1002u});
    CHECK(ct.note_colony(0, 1002u, false) == 0, "baseline colony yields 0 pts");
    CHECK(ct.note_colony(0, 1003u, true) == 0, "homeworld yields 0 pts");
    CHECK(ct.note_colony(0, 2001u, false) == ::rivals::kPtsSpaceColony, "new colony yields 10 pts");
    CHECK(ct.note_colony(0, 2001u, false) == 0, "duplicate colony yields 0 pts");
    // Fill up to 10-colony cap
    for (uint32_t i = 2; i <= 10; i++)
        CHECK(ct.note_colony(0, 2000u + i, false) == ::rivals::kPtsSpaceColony, "colony up to 10 earns 10 pts");
    CHECK(ct.note_colony(0, 2099u, false) == 0, "11th colony capped at 0 pts");

    ct.seed_allies(1, {0x80000001u});
    CHECK(ct.note_ally(1, 0x80000001u) == 0, "baseline ally yields 0 pts");
    CHECK(ct.note_ally(1, 0x80000010u) == ::rivals::kPtsSpaceAlly && ct.note_ally(1, 0x80000010u) == 0,
          "new NPC ally yields 20 pts once");
    CHECK(ct.note_war_capture(1, 0x501u, true) == 0, "homeworld war capture yields 0 pts");
    CHECK(ct.note_war_capture(1, 0x501u, false) == ::rivals::kPtsWarWon && ct.note_war_capture(1, 0x501u, false) == 0,
          "non-home War capture yields 40 pts once");

    // Full v2 store roundtrip (EmigrationStore + FinaleState + SpaceChronicleTracker)
    auto v2_blob = encode_space_rivals_store_v2(emig, fin, ct);
    EmigrationStore dec_emig;
    FinaleState dec_fin;
    SpaceChronicleTracker dec_ct;
    CHECK(decode_space_rivals_store(2u, v2_blob, dec_emig, dec_fin, dec_ct), "v2 store decodes cleanly");
    CHECK(dec_emig.by_key.size() == 2 && dec_emig.by_key["k_g1"].new_home_planet == 3011u &&
              dec_emig.by_key["k_g1"].colony_pack_granted && !dec_emig.by_key["k_g2"].colony_pack_granted,
          "EmigrationStore & colony_pack_granted roundtrip in v2");
    CHECK(dec_emig.by_key["k_g1"].old_planet_name == "Earth 1" && dec_emig.by_key["k_g1"].new_planet_name == "Alpha Prime",
          "pipe & newline characters sanitized cleanly");
    CHECK(dec_fin.awarded && dec_fin.first_player == 1 && dec_fin.winner == 1 && dec_fin.bonus == 150 &&
              dec_fin.totals[0] == 100 && dec_fin.totals[1] == 150,
          "g_finale roundtrips exactly in v2");
    CHECK(dec_ct.colonies[0].size() == 10 && dec_ct.allies[1].count(0x80000010u) == 1 &&
              dec_ct.wars_won[1].count(0x501u) == 1,
          "g_chronicle_tracker dedup sets roundtrip in v2");
    // Re-noting already persisted items yields 0 (no double award across save/reload!)
    CHECK(dec_ct.note_colony(0, 2001u, false) == 0 && dec_ct.note_ally(1, 0x80000010u) == 0 &&
              dec_ct.note_war_capture(1, 0x501u, false) == 0 && !dec_fin.claim_first(0),
          "reloaded tracker and finale block duplicate awards");

    // Backward-compatible v1 blob (emig only, no trailing colony_pack_granted field)
    std::string legacy_v1 = "emig k_old 100 1001 301 3011 3|Terra|Nova\n";
    std::vector<uint8_t> v1_blob(legacy_v1.begin(), legacy_v1.end());
    CHECK(decode_space_rivals_store(1u, v1_blob, dec_emig, dec_fin, dec_ct), "v1 store decodes backward-compatibly");
    CHECK(dec_emig.by_key.count("k_old") == 1 && !dec_emig.by_key["k_old"].colony_pack_granted && !dec_fin.awarded &&
              !dec_ct.has_any(),
          "v1 defaults colony_pack_granted=false and empty finale/tracker");
    CHECK(!decode_space_rivals_store(0u, v2_blob, dec_emig, dec_fin, dec_ct) &&
              !decode_space_rivals_store(3u, v2_blob, dec_emig, dec_fin, dec_ct),
          "unsupported store versions 0 and 3 rejected");
}

// ============================================================================
// Group 28: Wire Codecs - wire/rivals.h, wire/rivals_faction.h, wire/space_rivalry.h
// ============================================================================
static void test_wire_codecs_rivals_faction_space_rivalry()
{
    printf("[28] wire: wire/rivals.h, wire/rivals_faction.h, wire/space_rivalry.h codecs & validation\n");

    // --- wire/rivals.h ---
    {
        using namespace wire::rivals;
        CHECK(!peer_reads(false, {{1, 1, 4}}), "rivals peer_reads requires has_families");
        CHECK(!peer_reads(true, {{1, 1, 3}}), "session 1.3 does not read MSG_RIVALS");
        CHECK(peer_reads(true, {{1, 1, 4}}) && peer_reads(true, {{1, 1, 9}}), "session 1.4+ reads MSG_RIVALS");
        CHECK(!peer_reads(true, {{1, 2, 4}}), "rev != 1 rejected");

        CHECK(secs_to_tenths(-1.0) == 0 && secs_to_tenths(12.34) == 123 && near_d(tenths_to_secs(123), 12.3),
              "tenths conversion accurate");

        ::rivals::State src;
        src.rev = 77;
        src.config.apply_preset(::rivals::Preset::AllRivals);
        src.config.set_stage_mode(::rivals::Stage::Tribe, ::rivals::StageMode::Together);
        src.config.catchup_secs = 180;
        src.config.draft_picks = 4;
        src.config.base_distance = ::rivals::BaseDistance::Far;
        src.rel.apply_action(0, 1, ::rivals::RelAction::ProposeAlly, 10.0);
        src.rel.apply_action(1, 0, ::rivals::RelAction::AcceptAlly, 11.0);
        src.rel.apply_action(0, 1, ::rivals::RelAction::BreakAlly, 20.0);
        src.rel.apply_action(2, 3, ::rivals::RelAction::DeclareWar, 20.0);
        src.rel.apply_action(2, 3, ::rivals::RelAction::ProposePeace, 21.0);
        src.inf.earn(0, 80);
        src.inf.spend_protect(0, 0xCAFEu, 20.0);
        src.race.reset(::rivals::Stage::Civ);
        src.race.set_progress(0, {0, true, 0, 3.0f, 5500.0f, 6, 2, 10.0f});
        src.race.set_progress(1, {1, true, 0, 2.0f, 3200.0f, 4, 1, 10.0f});
        src.race.report_complete(0, 2, 180.0, 25.0);
        uint8_t dranks[4] = {1, 0, 0, 0};
        bool dpres[4] = {true, true, false, false};
        src.draft.start(::rivals::Stage::Civ, 0, {{0x11u, 1, "Tank"}, {0x22u, 2, "House"}}, 3, dranks, dpres, 25.0);
        src.draft.pick(1, 0x11u);
        src.chronicle.add_points(0, ::rivals::Stage::Cell, 100, "stage win");
        src.chronicle.add_points(1, ::rivals::Stage::Cell, 60, "2nd place");

        Snapshot sn = Snapshot::from_state(src, 30.0);
        net::Writer w;
        sn.write(w);
        net::Reader r(w.data.data(), w.data.size());
        Snapshot dec;
        CHECK(dec.read(r) && r.left() == 0, "wire::rivals::Snapshot roundtrips cleanly");
        ::rivals::State dst;
        dec.apply_to(dst, 100.0);
        CHECK(dst.rev == 77 && dst.config == src.config, "Snapshot preserves rev & config");
        CHECK(dst.rel.get(0, 1) == ::rivals::Relation::Ally && dst.rel.get(2, 3) == ::rivals::Relation::War,
              "Snapshot preserves symmetric 4x4 relations");
        CHECK(dst.rel.has_proposal(2, 3, ::rivals::ProposalKind::Peace) && dst.rel.find_break_notice(0, 1) != nullptr,
              "Snapshot preserves proposals & break notices");
        CHECK(near_d(dst.rel.find_break_notice(0, 1)->remaining_secs, 50.0, 0.15), "break remaining rebuilt relative to now");
        CHECK(dst.inf.balance[0] == 60 && dst.inf.is_protected(0, 0xCAFEu, 100.0), "Snapshot preserves influence & protections");
        CHECK(dst.race.stage == ::rivals::Stage::Civ && dst.race.winner == 0 && dst.race.catchup_active &&
                  near_f(dst.race.players[0].secondary, 5500.0f),
              "Snapshot preserves race & progress");
        CHECK(dst.draft.active && dst.draft.items.size() == 2 && dst.draft.players[1].picked.size() == 1 &&
                  dst.draft.pending_payout[0] == 100,
              "Snapshot preserves active draft & payout");
        CHECK(dst.chronicle.totals[0] == 100 && dst.chronicle.totals[1] == 60 && dst.chronicle.history.size() == 2,
              "Snapshot preserves Chronicle");

        // Malformed Snapshot version rejected
        auto bad_bytes = w.data;
        bad_bytes[0] = 99;
        net::Reader br(bad_bytes.data(), bad_bytes.size());
        Snapshot bad_sn;
        CHECK(!bad_sn.read(br), "Snapshot rejects wrong version");

        // RelReq, InfReq, DraftReq, Event roundtrips + validation
        {
            net::Writer rw;
            RelReq{(uint8_t)::rivals::RelAction::BreakAlly, 2}.write(rw);
            InfReq{(uint8_t)::rivals::InfluenceAction::TurnAgainst, 0x80001111u, 3}.write(rw);
            DraftReq{0, 0x7D433FADu}.write(rw);
            Event{E_REL, 0, 1, 60, "Break notice 60s"}.write(rw);
            net::Reader rr(rw.data.data(), rw.data.size());
            RelReq rreq;
            InfReq ireq;
            DraftReq dreq;
            Event ev;
            CHECK(rreq.read(rr) && rreq.action == 8 && rreq.target == 2, "RelReq roundtrips");
            CHECK(ireq.read(rr) && ireq.action == 2 && ireq.npc_id == 0x80001111u && ireq.rival_id == 3, "InfReq roundtrips");
            CHECK(dreq.read(rr) && dreq.skip == 0 && dreq.item_id == 0x7D433FADu, "DraftReq roundtrips");
            CHECK(ev.read(rr) && ev.code == E_REL && ev.value == 60 && ev.text == "Break notice 60s", "Event roundtrips");
        }
        {
            net::Writer bw;
            RelReq{9, 0}.write(bw); // invalid action 9
            net::Reader br2(bw.data.data(), bw.data.size());
            RelReq rreq;
            CHECK(!rreq.read(br2), "RelReq rejects action=9");
        }
    }

    // --- wire/rivals_faction.h ---
    {
        using namespace wire::rivals_faction;
        CHECK(!peer_reads(false, {{4, 1, 3}}) && !peer_reads(true, {{4, 1, 2}}) && peer_reads(true, {{4, 1, 3}}),
              "rivals_faction peer_reads requires npc 1.3+");
        for (uint8_t st = 0; st < ::rivals::kStages; st++) {
            net::Writer w;
            write_header(w, (::rivals::Stage)st, SK_STAGE_CUSTOM);
            net::Reader r(w.data.data(), w.data.size());
            ::rivals::Stage out_s = ::rivals::Stage::None;
            uint8_t out_k = 0;
            CHECK(read_header(r, out_s, out_k) && out_s == (::rivals::Stage)st && out_k == SK_STAGE_CUSTOM,
                  "rivals_faction header roundtrips for every stage");
        }
        net::Writer bad;
        bad.u8(5);
        bad.u8(1);
        bad.u8(0);
        bad.u8(0);
        net::Reader br(bad.data.data(), bad.data.size());
        ::rivals::Stage os = ::rivals::Stage::None;
        uint8_t ok = 0;
        CHECK(!read_header(br, os, ok), "rivals_faction rejects stage >= 5");
        CHECK(!read_header(br, os, ok), "rivals_faction rejects subkind == 0");
    }

    // --- wire/space_rivalry.h ---
    {
        using namespace wire::space_rivalry;
        CHECK(!reads_adopt(false, {{8, 1, 3}}) && !reads_adopt(true, {{8, 1, 2}}) && reads_adopt(true, {{8, 1, 3}}),
              "space_rivalry reads_adopt requires space 1.3+");

        State st;
        st.rivals = true;
        st.split = 4;
        st.total = 120000;
        st.share = 40000;
        st.merge = 2;
        st.credits = {{0, 50000}, {1, 30000}};
        st.rels = {{0, 1, 2}, {0, 2, 0}};
        st.props = {{1, 0, 1}};

        net::Writer w;
        st.write(w);
        Req{2, 1}.write(w);
        Event{3, 0, 1}.write(w);
        Hit{1, 250.5f, 4, {0.0f, 1.0f, 0.0f}}.write(w);
        Money{75000}.write(w);
        MergeFix{-12345}.write(w);
        Ask{}.write(w);
        Set{1, 3, 42000}.write(w);

        net::Reader r(w.data.data(), w.data.size());
        State dst;
        Req dreq;
        Event dev;
        Hit dhit;
        Money dmon;
        MergeFix dmf;
        Ask dask;
        Set dset;
        CHECK(dst.read(r) && dst.rivals && dst.split == 4 && dst.total == 120000 && dst.share == 40000 &&
                  dst.credits.size() == 2 && dst.rels.size() == 2 && dst.props.size() == 1,
              "space_rivalry::State roundtrips");
        CHECK(dreq.read(r) && dreq.action == 2 && dreq.target == 1, "space_rivalry::Req roundtrips");
        CHECK(dev.read(r) && dev.what == 3 && dev.a == 0 && dev.b == 1, "space_rivalry::Event roundtrips");
        CHECK(dhit.read(r) && dhit.victim == 1 && near_f(dhit.dmg, 250.5f) && dhit.type == 4 && near_f(dhit.dir[1], 1.0f),
              "space_rivalry::Hit roundtrips");
        CHECK(dmon.read(r) && dmon.v == 75000, "space_rivalry::Money roundtrips");
        CHECK(dmf.read(r) && dmf.d == -12345, "space_rivalry::MergeFix roundtrips");
        CHECK(dask.read(r), "space_rivalry::Ask roundtrips");
        CHECK(dset.read(r) && dset.to == 1 && dset.have == 3 && dset.v == 42000 && r.left() == 0,
              "space_rivalry::Set roundtrips with have=3 adopt");

        // Boundary / overflow rejections on Hit and MergeFix (C6 INT32_MIN overflow guard)
        for (float bad_dmg : {0.0f, -5.0f, 1e6f + 1.0f, std::numeric_limits<float>::quiet_NaN()}) {
            net::Writer bw;
            Hit{1, bad_dmg, 0, {0, 0, 1}}.write(bw);
            net::Reader br(bw.data.data(), bw.data.size());
            Hit h{};
            CHECK(!h.read(br), "space_rivalry::Hit rejects out-of-range/NaN damage");
        }
        for (int bad_mf : {INT32_MIN, -100000000, 100000000, INT32_MAX}) {
            net::Writer bw;
            MergeFix{bad_mf}.write(bw);
            net::Reader br(bw.data.data(), bw.data.size());
            MergeFix mf{};
            CHECK(!mf.read(br), "space_rivalry::MergeFix rejects INT32_MIN and |d| >= 1e8");
        }
    }
}

// ============================================================================
// Group 29: Cross-Stage End-to-End Campaign Equivalence (Cell -> Space)
// ============================================================================
static void test_cross_stage_campaign_invariants()
{
    printf("[29] cross-stage: full 3p Cell->Creature->Tribe->Civ->Space equivalence campaign\n");
    using namespace rivals;

    State st;
    st.config.apply_preset(Preset::AllRivals);
    st.config.catchup_secs = 120;
    st.config.draft_picks = 2;
    st.config.base_distance = BaseDistance::Middle;
    bool pres[kMaxPlayers] = {true, true, true, false};

    // Relations carry across stages: p0 & p1 Ally, p0 & p2 War
    st.rel.apply_action(0, 1, RelAction::ProposeAlly, 1.0);
    st.rel.apply_action(1, 0, RelAction::AcceptAlly, 2.0);
    st.rel.apply_action(0, 2, RelAction::DeclareWar, 3.0);

    // Verify unified 4x4 relation gates agree across ALL 5 stages for (0,1)=Ally and (0,2)=War
    const bool war01 = (st.rel.get(0, 1) == Relation::War);
    const bool war02 = (st.rel.get(0, 2) == Relation::War);
    const bool ally01 = (st.rel.get(0, 1) == Relation::Ally);
    CHECK(!cell_rivals_logic::can_pvp_damage(true, war01, true) && cell_rivals_logic::can_pvp_damage(true, war02, false),
          "Cell respects unified 4x4 Ally/War");
    CHECK(!creature_rivals_logic::allow_creature_damage(true, true, 0, 1, creature_rivals_logic::TargetKind::PlayerAvatar, war01) &&
              creature_rivals_logic::allow_creature_damage(true, false, 0, 2, creature_rivals_logic::TargetKind::PlayerAvatar, war02),
          "Creature respects unified 4x4 Ally/War");
    CHECK(tribe_rivals::decide_damage(true, 0, 1, war01, false) == tribe_rivals::DamageDecision::Block &&
              tribe_rivals::decide_damage(true, 0, 2, war02, false) == tribe_rivals::DamageDecision::AllowPvp,
          "Tribe respects unified 4x4 Ally/War");
    CHECK(civ_rivals_logic::pvp_damage_gate(0, 1, war01, false) == civ_rivals_logic::CombatGate::Block &&
              civ_rivals_logic::pvp_damage_gate(0, 2, war02, false) == civ_rivals_logic::CombatGate::Allow,
          "Civ respects unified 4x4 Ally/War");
    CHECK(spacerivals::can_jump_to_partner_rel(true, true, st.rel.get(0, 1), 1) &&
              !spacerivals::can_jump_to_partner_rel(true, true, st.rel.get(0, 2), 0),
          "Space jump respects unified 4x4 Ally/War");
    CHECK(civ_rivals_logic::can_send_gift(0, 1, ally01, civ_rivals_logic::GiftKind::Money, 1000.0f, 5000.0f) &&
              !civ_rivals_logic::can_send_gift(0, 2, false, civ_rivals_logic::GiftKind::Money, 1000.0f, 5000.0f),
          "Civ alliance gift respects unified 4x4 Ally/War");

    // Stage 1: Cell -> p0 wins, p1 2nd, p2 unfinished -> catch-up expires -> draft -> Creature DNA payout
    CHECK(st.on_stage_enter(Stage::Cell, pres), "enter Cell");
    st.race.report_complete(0, 3, st.config.catchup_secs, 10.0);
    st.race.report_complete(1, 3, st.config.catchup_secs, 50.0);
    CHECK(st.race.tick(130.0) && st.race.stage_finished, "Cell catch-up expires");
    uint8_t cell_ranks[kMaxPlayers] = {st.race.players[0].finish_rank, st.race.players[1].finish_rank,
                                       st.race.players[2].finish_rank, 0};
    st.chronicle.award_stage_placements(Stage::Cell, cell_ranks);
    auto cell_items = cell_rivals_logic::build_draft_items((1u << 2) | (1u << 5) | (1u << 8));
    CHECK(st.draft.start(Stage::Cell, 0, cell_items, st.config.draft_picks, cell_ranks, pres, 130.0), "Cell draft starts");
    CHECK(st.draft.pick(1, cell_items[0].id).empty() && st.draft.pick(1, cell_items[1].id).empty(), "p1 picks 2");
    CHECK(st.draft.pick(2, cell_items[2].id).empty() && !st.draft.active, "p2 (non-finisher) picks 1 -> draft done");
    CHECK(st.draft.take_pending_payout_for(Stage::Cell, 0) == 300, "Cell draft payout hits exact 300 cap (100+150+50)");

    // Stage 2: Creature -> p1 wins, p0 & p2 finish -> Tribe Food payout delivered via deliver_creature_payout_for
    CHECK(st.on_stage_enter(Stage::Creature, pres), "enter Creature");
    st.inf.earn(1, 90);
    st.race.report_complete(1, 3, st.config.catchup_secs, 200.0);
    st.race.report_complete(0, 3, st.config.catchup_secs, 210.0);
    st.race.report_complete(2, 3, st.config.catchup_secs, 220.0);
    CHECK(st.race.stage_finished && !st.race.catchup_active, "Creature ends early on all-finished");
    uint8_t cre_ranks[kMaxPlayers] = {2, 1, 3, 0};
    st.chronicle.award_stage_placements(Stage::Creature, cre_ranks);
    std::vector<Draft::Item> cre_items = {{1, 1, "Claw"}, {2, 1, "Wing"}};
    CHECK(st.draft.start(Stage::Creature, 1, cre_items, 2, cre_ranks, pres, 220.0), "Creature draft starts");
    st.draft.pick(0, 1);
    st.draft.skip(0);
    st.draft.pick(2, 2);
    st.draft.skip(2);
    CHECK(!st.draft.active, "Creature draft closes");

    // Stage 3: Tribe -> Influence capped at 50 carryover; Creature draft food delivered; p2 wins Tribe
    CHECK(st.on_stage_enter(Stage::Tribe, pres), "enter Tribe");
    CHECK(st.inf.balance[1] == kMaxInfluenceCarryover, "Creature->Tribe caps Influence at 50");
    CHECK(tribe_rivals::deliver_creature_payout_for(st.draft, true, true, 1) == 150,
          "Creature draft food payout (150) delivered in Tribe");
    uint8_t tri_ranks[kMaxPlayers] = {3, 2, 1, 0};
    st.chronicle.award_stage_placements(Stage::Tribe, tri_ranks);

    // Stage 4: Civ -> p0 wins Civ; Civ->Space draft payout scales 100x
    CHECK(st.on_stage_enter(Stage::Civ, pres), "enter Civ");
    uint8_t civ_ranks[kMaxPlayers] = {1, 3, 2, 0};
    st.chronicle.award_stage_placements(Stage::Civ, civ_ranks);
    auto civ_items = civ_rivals_logic::build_civ_draft_items({});
    CHECK(st.draft.start(Stage::Civ, 0, civ_items, 2, civ_ranks, pres, 400.0), "Civ draft starts");
    st.draft.pick(1, civ_items[0].id);
    st.draft.skip(1);
    st.draft.pick(2, civ_items[1].id);
    st.draft.skip(2);
    int32_t civ_raw = st.draft.take_pending_payout_for(Stage::Civ, 0);
    CHECK(civ_raw == 250 && spacerivals::space_draft_payout_money(civ_raw) == 25000 &&
              draft_display_payout(Stage::Civ, civ_raw) == 25000,
          "Civ->Space draft display & Space payout agree at $25,000");

    // Stage 5: Space -> p2 reaches Galactic Core (+150) -> check Chronicle totals & leader
    CHECK(st.on_stage_enter(Stage::Space, pres), "enter Space");
    // Totals before Space Core: p0 = 100+60+35+100 = 295; p1 = 60+100+60+35 = 255; p2 = 0+35+100+60 = 195
    CHECK(st.chronicle.totals[0] == 295 && st.chronicle.totals[1] == 255 && st.chronicle.totals[2] == 195,
          "cumulative 4-stage Chronicle totals exact");
    st.chronicle.add_points(2, Stage::Space, kPtsGalaxyCore, "galaxy core");
    spacerivals::FinaleState fin;
    CHECK(fin.claim_first(2), "p2 claims Galaxy Core first");
    fin.snapshot_chronicle(st.chronicle);
    CHECK(fin.totals[2] == 345 && fin.winner == 2 && st.chronicle.leader_id() == 2,
          "Galaxy Core +150 propels p2 to Chronicle victory (345 > 295 > 255)");
}

int main()
{
    test_shared_config_presets_and_gates();
    test_shared_relations_state_machine();
    test_shared_influence_and_privacy();
    test_shared_race_catchup_2p_3p_4p();
    test_shared_draft_lifecycle();
    test_shared_chronicle_eviction_and_slot_reuse();
    test_shared_persistence_and_handoff();

    test_cell_diet_and_signed_dna_carryover();
    test_cell_rejoin_restore_latch_and_rollbacks();
    test_cell_pvp_food_scale_draft_and_wire();

    test_creature_nest_assignment_and_starter_filtering();
    test_creature_draft_and_duplicate_rejection();
    test_creature_pvp_cursor_and_combat();
    test_creature_extinction_herds_relations_and_wire();

    test_tribe_base_picking_and_reclaim();
    test_tribe_npc_rels_and_gift_decay_sentinel();
    test_tribe_rare_drama_routing();
    test_tribe_influence_wipe_combat_and_wire();

    test_civ_base_selection_2p_3p_4p();
    test_civ_planner_tmv1_and_sell_ratio();
    test_civ_trade_routes_and_expiry();
    test_civ_diplo_dervish_and_npc_relations();
    test_civ_buyout_specialty_sw_and_persistence();

    test_space_emigration_and_liftoff_fsm();
    test_space_npc_ui_ranking_and_influence();
    test_space_colony_capture_and_r7_protection();
    test_space_finale_and_chronicle_persistence();

    test_wire_codecs_rivals_faction_space_rivalry();
    test_cross_stage_campaign_invariants();

    printf("rivals_equivalence_tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
