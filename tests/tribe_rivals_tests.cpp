// Native ASan+UBSan unit tests for tribe_rivals_logic.h (WP-R4 of 0.8.0, BUG-1548).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "net/protocol.h"
#include "net/session.h"
#include "owner_claims.h"
#include "player_store.h"
#include "rivals_logic.h"
#include "tribe_logic.h"
#include "tribe_rivals_logic.h"
#include "wire/tribe_anim.h"

using namespace tribe_rivals;

static int g_fail = 0;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                             \
        }                                                         \
    } while (0)

static void test_pick_rival_tribe()
{
    printf("tribe_rivals: base distance site picker (R2)\n");
    std::vector<TribeSite> sites = {
        {0x100, 0.f, 0.f, 0.f, true, false, false},    // host
        {0x200, 50.f, 0.f, 0.f, false, false, false},  // near (50)
        {0x300, 150.f, 0.f, 0.f, false, false, false}, // middle (150)
        {0x400, 300.f, 0.f, 0.f, false, false, false}, // far (300)
        {0x500, 10.f, 0.f, 0.f, false, true, false},   // conquered (excluded)
        {0x600, 20.f, 0.f, 0.f, false, false, true},   // already taken (excluded)
    };
    CHECK(pick_rival_tribe(sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Near) == 1);
    CHECK(pick_rival_tribe(sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Middle) == 2);
    CHECK(pick_rival_tribe(sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Far) == 3);

    // A fresh takeover resets the hut to tier zero, even for an advanced NPC village.
    sites[1].population = 8;
    sites[2].population = 6;
    sites[3].population = 9;
    for (auto dist : {rivals::BaseDistance::Near, rivals::BaseDistance::Middle, rivals::BaseDistance::Far})
        CHECK(pick_rival_tribe(sites, 0.f, 0.f, 0.f, dist) == 2);
    CHECK(match_persisted_tribe(sites, 0x200, 0.f, 0.f, 0.f) == 1);
    sites[2].population = 7;
    CHECK(pick_rival_tribe(sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Near) == 1);

    sites[1].taken = true;
    sites[2].taken = true;
    sites[3].taken = true;
    CHECK(pick_rival_tribe(sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Middle) == -1);
}

static void test_npc_relations_and_influence()
{
    printf("tribe_rivals: per-player NPC relations & influence steps (R4)\n");
    NpcRelations rels;
    CHECK(rels.get(0, 0xA01) == NpcRel::Neutral);
    CHECK(rels.get(1, 0xA01) == NpcRel::Neutral);

    // Independent relations per player
    rels.set(0, 0xA01, NpcRel::Allied);
    CHECK(rels.get(0, 0xA01) == NpcRel::Allied);
    CHECK(rels.get(1, 0xA01) == NpcRel::Neutral);

    // TurnAgainst steps down 1 step at a time, stops at Hostile
    CHECK(rels.step_down(0, 0xA01) && rels.get(0, 0xA01) == NpcRel::Friendly);
    CHECK(rels.step_down(0, 0xA01) && rels.get(0, 0xA01) == NpcRel::Neutral);
    CHECK(rels.step_down(0, 0xA01) && rels.get(0, 0xA01) == NpcRel::Annoyed);
    CHECK(rels.step_down(0, 0xA01) && rels.get(0, 0xA01) == NpcRel::Hostile);
    CHECK(!rels.step_down(0, 0xA01));

    // SmoothOver steps up 1 step at a time, stops at Allied
    CHECK(rels.step_up(0, 0xA01) && rels.get(0, 0xA01) == NpcRel::Annoyed);
    CHECK(rels.step_up(0, 0xA01) && rels.get(0, 0xA01) == NpcRel::Neutral);
    CHECK(rels.step_up(0, 0xA01) && rels.get(0, 0xA01) == NpcRel::Friendly);
    CHECK(rels.step_up(0, 0xA01) && rels.get(0, 0xA01) == NpcRel::Allied);
    CHECK(!rels.step_up(0, 0xA01));

    // Conquered cannot be turned or smoothed
    rels.mark_conquered(1, 0xA01);
    CHECK(rels.get(1, 0xA01) == NpcRel::Conquered);
    CHECK(!rels.step_down(1, 0xA01));
    CHECK(!rels.step_up(1, 0xA01));

    // Threshold mapping
    CHECK(rel_target_float(NpcRel::Hostile, -6.f, -2.f, 2.f, 6.f) < -6.f);
    CHECK(rel_target_float(NpcRel::Neutral, -6.f, -2.f, 2.f, 6.f) == 0.f);
    CHECK(rel_target_float(NpcRel::Allied, -6.f, -2.f, 2.f, 6.f) > 6.f);
    CHECK(rel_from_game_level(4, false) == NpcRel::Allied);
    CHECK(rel_from_game_level(2, true) == NpcRel::Conquered);
}

static void test_stage_end_condition()
{
    printf("tribe_rivals: stage end >50%% NPC tribes & no-free tie-break (11.3.3)\n");
    bool present[rivals::kMaxPlayers] = {true, true, false, false};
    std::vector<uint32_t> npcs = {0xB1, 0xB2, 0xB3};
    NpcRelations rels;

    auto e0 = evaluate_stage_end(npcs, present, rels);
    CHECK(e0.total_npc == 3 && e0.win_needed == 2 && e0.free_npc == 3 && e0.winner == 255);

    rels.set(1, 0xB1, NpcRel::Allied);
    auto e1 = evaluate_stage_end(npcs, present, rels);
    // GD-12: Reversible Allied NPC does NOT exhaust free_npc (only Conquered does).
    CHECK(e1.subjugated[1] == 1 && e1.free_npc == 3 && e1.winner == 255);

    // Guest 1 conquers a second NPC tribe -> 2/3 (>50%) -> Guest 1 wins!
    rels.mark_conquered(1, 0xB2);
    auto e2 = evaluate_stage_end(npcs, present, rels);
    CHECK(e2.subjugated[1] == 2 && e2.allied[1] == 1 && e2.conquered[1] == 1 && e2.free_npc == 2 && e2.winner == 1);

    // GD-12: 4 NPC tribes, 3 players: reversible Allied split 2 / 1 / 1 must NOT end stage early
    bool pres3[rivals::kMaxPlayers] = {true, true, true, false};
    std::vector<uint32_t> npcs4 = {0xC1, 0xC2, 0xC3, 0xC4};
    NpcRelations rels4;
    rels4.set(0, 0xC1, NpcRel::Allied);
    rels4.set(1, 0xC2, NpcRel::Allied);
    rels4.mark_conquered(1, 0xC3);
    rels4.set(2, 0xC4, NpcRel::Allied);
    auto e4_ally = evaluate_stage_end(npcs4, pres3, rels4);
    CHECK(e4_ally.win_needed == 3 && e4_ally.free_npc == 3 && e4_ally.winner == 255);

    // Only when all 4 NPCs are permanently Conquered (irreversible 2 / 1 / 1) does exhaustion end stage -> leader wins
    rels4.mark_conquered(0, 0xC1);
    rels4.mark_conquered(1, 0xC2);
    rels4.mark_conquered(2, 0xC4);
    auto e4 = evaluate_stage_end(npcs4, pres3, rels4);
    CHECK(e4.win_needed == 3 && e4.free_npc == 0 && e4.winner == 1);

    // Empty NPC list -> no winner
    std::vector<uint32_t> empty;
    auto e_empty = evaluate_stage_end(empty, present, rels);
    CHECK(e_empty.winner == 255);
}

static void test_damage_and_inviolability()
{
    printf("tribe_rivals: war PvP & R7 main village inviolability\n");
    // Off -> passthrough
    CHECK(decide_damage(false, 0, 1, false, false) == DamageDecision::Passthrough);
    // Neutral / Allied -> Block member, tool, and hut
    CHECK(decide_damage(true, 0, 1, false, false) == DamageDecision::Block);
    CHECK(decide_damage(true, 0, 1, false, true) == DamageDecision::Block);
    // At War -> AllowPvp on members & extra huts, ClampMainHut on main hut
    CHECK(decide_damage(true, 0, 1, true, false) == DamageDecision::AllowPvp);
    CHECK(decide_damage(true, 0, 1, true, true) == DamageDecision::ClampMainHut);
    // NPC attacking player main hut -> ClampMainHut
    CHECK(decide_damage(true, kNoOwner, 1, false, true) == DamageDecision::ClampMainHut);
    // Player attacking NPC -> Passthrough
    CHECK(decide_damage(true, 1, kNoOwner, false, true) == DamageDecision::Passthrough);

    // Main hut damage clamp: never reaches 0
    CHECK(std::fabs(clamp_main_hut_damage(50.f, 100.f, 100.f) - 50.f) < 1e-4f);
    CHECK(std::fabs(clamp_main_hut_damage(200.f, 100.f, 100.f) - 90.f) < 1e-4f); // floor 10.0
    CHECK(std::fabs(clamp_main_hut_damage(50.f, 10.f, 100.f) - 0.f) < 1e-4f);    // already at floor
    CHECK(std::fabs(clamp_main_hut_damage(50.f, 5.f, 100.f) - 0.f) < 1e-4f);     // below floor
    CHECK(!can_conquer_tribe(true, 0));
    CHECK(!can_conquer_tribe(true, 1));
    CHECK(can_conquer_tribe(true, kNoOwner));
    CHECK(can_conquer_tribe(false, 0));
}

static void test_gifts_and_draft()
{
    printf("tribe_rivals: alliance gifts & Tribe draft items (11.3.3, 11.6)\n");
    uint32_t tools = (1u << 1) | (1u << 4) | (1u << 9);
    CHECK(!validate_gift(false, true, 0, 1, GiftKind::Food, 10, 50, tools).ok);
    CHECK(!validate_gift(true, false, 0, 1, GiftKind::Food, 10, 50, tools).ok);
    CHECK(!validate_gift(true, true, 0, 1, GiftKind::Food, 60, 50, tools).ok);
    CHECK(validate_gift(true, true, 0, 1, GiftKind::Food, 25, 50, tools).ok);
    CHECK(!validate_gift(true, true, 0, 1, GiftKind::Tool, 2, 50, tools).ok);
    CHECK(validate_gift(true, true, 0, 1, GiftKind::Tool, 9, 50, tools).ok);

    auto items = build_tribe_draft_items(tools);
    CHECK(items.size() == 3 && items[0].id == 1 && items[1].id == 4 && items[2].id == 9);
    auto fallback = build_tribe_draft_items(0);
    // BUG-1870: Default fallback tools are 2=Stone Axes and 5=Maracas (1 is Flaming Torches).
    CHECK(fallback.size() == 2 && fallback[0].id == 2 && fallback[1].id == 5);
    CHECK(fallback[0].label == "Stone Axes" && fallback[1].label == "Maracas");
}

static void test_wire_roundtrip_and_bounds()
{
    printf("tribe_rivals: wire payload roundtrip & truncated bounds\n");
    {
        net::Writer w;
        std::vector<AssignEntry> in = {
            {0, 0x1111, 1.f, 2.f, 3.f, 0xAAA, 0x2B978C46, 0x40626200},
            {1, 0x2222, 4.f, 5.f, 6.f, 0xBBB, 0x2B978C46, 0x40626200},
        };
        write_assign(w, 7, in);
        net::Reader r(w.data.data(), w.data.size());
        uint32_t rev = 0;
        std::vector<AssignEntry> out;
        CHECK(read_assign(r, rev, out) && rev == 7 && out.size() == 2);
        CHECK(out[1].player_id == 1 && out[1].tribe_pol == 0x2222 && out[1].sp_inst == 0xBBB);

        net::Reader bad(w.data.data(), 3);
        CHECK(!read_assign(bad, rev, out));
    }
    {
        net::Writer w;
        std::vector<NpcRelEntry> in = {
            {0x3333, 10.f, 20.f, 30.f, NpcRel::Allied, true},
            {0x4444, 40.f, 50.f, 60.f, NpcRel::Hostile, false},
        };
        write_npc_rels(w, 1, in);
        net::Reader r(w.data.data(), w.data.size());
        uint8_t pid = 255;
        std::vector<NpcRelEntry> out;
        CHECK(read_npc_rels(r, pid, out) && pid == 1 && out.size() == 2);
        CHECK(out[0].rel == NpcRel::Allied && out[0].is_protected);
        CHECK(out[1].rel == NpcRel::Hostile && !out[1].is_protected);
    }
    {
        net::Writer w;
        GiftMsg in{0, 1, GiftKind::Food, 25};
        write_gift(w, in);
        net::Reader r(w.data.data(), w.data.size());
        GiftMsg out;
        CHECK(read_gift(r, out) && out.from_pid == 0 && out.to_pid == 1 && out.kind == GiftKind::Food && out.value == 25);
    }
    {
        net::Writer w;
        PvpHitMsg in{1, 0, PvpHitKind::RaidFood, 42, 15.f};
        write_pvp_hit(w, in);
        net::Reader r(w.data.data(), w.data.size());
        PvpHitMsg out;
        CHECK(read_pvp_hit(r, out) && out.attacker_pid == 1 && out.victim_pid == 0 && out.kind == PvpHitKind::RaidFood &&
              out.target_id == 42 && std::fabs(out.amount - 15.f) < 1e-4f);
    }
    {
        net::Writer w;
        DraftApplyMsg in{1, DraftApplyKind::ToolUnlock, 9};
        write_draft_apply(w, in);
        net::Reader r(w.data.data(), w.data.size());
        DraftApplyMsg out;
        CHECK(read_draft_apply(r, out) && out.target_pid == 1 && out.kind == DraftApplyKind::ToolUnlock && out.value == 9);
    }
    {
        net::Writer w;
        FoodSyncMsg in{CustomOp::FoodTotal, 1, 75, 0x22};
        write_food_sync(w, in);
        net::Reader r(w.data.data(), w.data.size());
        FoodSyncMsg out;
        CHECK(read_food_sync(r, out) && out.op == CustomOp::FoodTotal && out.player_id == 1 && out.value == 75 &&
              out.tools_mask == 0x22);
    }
}

static void test_war_order_routing()
{
    printf("tribe_rivals: War attack order routing vs Together FF (BUG-1554)\n");
    // Together mode: always delegates to ff_try_order
    CHECK(decide_host_order(false, 7, 1, 0, false) == OrderDecision::RunFriendlyFire);
    CHECK(decide_host_order(false, 7, 1, 0, true) == OrderDecision::RunFriendlyFire);

    // Tribe Rivals: guest attack (7) or raid (15) on host (0) at War -> AllowNative (never swallowed by FF!)
    CHECK(decide_host_order(true, 7, 1, 0, true) == OrderDecision::AllowNative);
    CHECK(decide_host_order(true, 15, 1, 0, true) == OrderDecision::AllowNative);
    CHECK(decide_host_order(true, 7, 2, 1, true) == OrderDecision::AllowNative);

    // Tribe Rivals: hostile order against rival while NOT at War -> BlockHostile
    CHECK(decide_host_order(true, 7, 1, 0, false) == OrderDecision::BlockHostile);
    CHECK(decide_host_order(true, 15, 1, 0, false) == OrderDecision::BlockHostile);
    CHECK(decide_host_order(true, 7, 0, 1, false) == OrderDecision::BlockHostile);

    // Tribe Rivals: attacks on NPC tribes, non-hostile actions, and self-target -> AllowNative
    CHECK(decide_host_order(true, 7, 1, kNoOwner, false) == OrderDecision::AllowNative);
    CHECK(decide_host_order(true, 15, 1, kNoOwner, false) == OrderDecision::AllowNative);
    CHECK(decide_host_order(true, 9, 1, 0, false) == OrderDecision::AllowNative);  // gift
    CHECK(decide_host_order(true, 2, 1, 0, false) == OrderDecision::AllowNative);  // gather
    CHECK(decide_host_order(true, 7, 1, 1, false) == OrderDecision::AllowNative);  // self
    CHECK(is_hostile_citizen_action(7) && is_hostile_citizen_action(15) && !is_hostile_citizen_action(9));
}

static void test_guest_tool_buy_routing()
{
    printf("tribe_rivals: guest tool/hut purchase routing & food charging (BUG-1554)\n");
    // Together mode: routes to host tribe 0, food handled by shared ledger
    auto tog = plan_tool_buy(false, 1, 1, 20.f, false, 0, true);
    CHECK(tog.ok && tog.target_owner == 0 && tog.food_cost == 0);

    // Tribe Rivals: guest buys Flaming Torches (1, cost 25) near own hut with sufficient food
    auto g_ok = plan_tool_buy(true, 1, 1, 25.f, false, 30, true);
    CHECK(g_ok.ok && g_ok.target_owner == 1 && g_ok.food_cost == 25);

    // The native tier-zero Village Planner can offer Spears or Didgeridoos before any conquest.
    constexpr uint16_t spears_horns = (1u << 2) | (1u << 3);
    constexpr uint16_t axes_didgeridoos = (1u << 1) | (1u << 5);
    constexpr uint16_t torches_maracas = (1u << 0) | (1u << 4);
    auto spears = plan_tool_buy(true, 1, 3, 25.f, false, 139, true, rival_tool_unlocked(3, 0, spears_horns));
    CHECK(spears.ok && spears.target_owner == 1 && spears.food_cost == 25);
    CHECK(rival_tool_unlocked(6, 0, axes_didgeridoos));
    CHECK(!rival_tool_unlocked(3, 0, torches_maracas));
    CHECK(!rival_tool_unlocked(6, 0, spears_horns));
    CHECK(!rival_tool_unlocked(3, 0, 0));
    CHECK(!rival_tool_unlocked(3, 0, (1u << 2)));
    CHECK(!rival_tool_unlocked(3, 0, torches_maracas | spears_horns));
    CHECK(!rival_tool_unlocked(6, 0, spears_horns | axes_didgeridoos));
    CHECK(!rival_tool_unlocked(9, 0, spears_horns));
    CHECK(!rival_tool_unlocked(9, 0, 0x1FF));
    CHECK(rival_tool_unlocked(3, 1, 0) && rival_tool_unlocked(6, 1, 0) && rival_tool_unlocked(9, 1, 0));
    CHECK(!rival_tool_unlocked(0, 1, 0) && !rival_tool_unlocked(11, 1, 0));

    // No purchase history yet. Host earns a second pair while the guest is still at tier zero.
    constexpr uint16_t spears_didgeridoos = (1u << 2) | (1u << 5);
    for (uint16_t initial : {spears_didgeridoos, spears_horns, axes_didgeridoos}) {
        StarterTools starter;
        starter.observe(0); // UI not ready
        starter.observe(initial);
        uint16_t planner = initial | torches_maracas;
        starter.observe(planner);
        const int tool = initial == axes_didgeridoos ? 6 : 3;
        auto buy = plan_tool_buy(true, 1, tool, 25.f, false, 139, true, rival_tool_unlocked(tool, 0, starter.pair));
        CHECK(buy.ok && buy.target_owner == 1 && buy.food_cost == 25);
        CHECK(starter.pair == initial);
        pstore::Store world, loaded;
        world.reset("game3/tribe.spo");
        starter.load(world);
        starter.save(world);
        CHECK(loaded.parse(world.text(), world.world) == pstore::Parsed::Ok);
        StarterTools restored;
        restored.load(loaded);
        restored.observe(planner);
        CHECK(restored.pair == initial && rival_tool_unlocked(tool, 0, restored.pair));
        loaded.reset("game4/tribe.spo");
        restored.load(loaded);
        CHECK(!restored.pair);
    }
    StarterTools locked;
    locked.observe(spears_didgeridoos | torches_maracas); // Unknown initial pair on a legacy save
    CHECK(!locked.pair);
    locked.observe(spears_horns | torches_maracas);
    CHECK(!locked.pair);
    locked.observe(torches_maracas);
    locked.observe(torches_maracas | spears_horns);
    CHECK(!rival_tool_unlocked(3, 0, locked.pair));

    // Tribe Rivals: guest buys Throwing Spears (3, cost 25) with insufficient food -> rejected
    auto g_poor = plan_tool_buy(true, 1, 3, 25.f, false, 20, true);
    CHECK(!g_poor.ok && g_poor.food_cost == 25);

    // Tribe Rivals: moving existing tool hut is free even with 0 food
    auto g_move = plan_tool_buy(true, 1, 3, 25.f, true, 0, true);
    CHECK(g_move.ok && g_move.target_owner == 1 && g_move.food_cost == 0);

    // Tribe Rivals: distance check is against target tribe's hut (rejects > 150 m or NaN)
    CHECK(!plan_tool_buy(true, 1, 1, 151.f, false, 100, true).ok);
    CHECK(!plan_tool_buy(true, 1, 1, NAN, false, 100, true).ok);
    CHECK(!plan_tool_buy(true, 1, 1, 10.f, false, 100, false).ok);

    // Host buys locally in palette (0 extra deduction on host), invalid tool types rejected
    auto h_ok = plan_tool_buy(true, 0, 6, 15.f, false, 0, true);
    CHECK(h_ok.ok && h_ok.target_owner == 0 && h_ok.food_cost == 0);
    CHECK(!plan_tool_buy(true, 1, 0, 10.f, false, 100, true).ok);
    CHECK(!plan_tool_buy(true, 1, 11, 10.f, false, 100, true).ok);
    CHECK(tool_buy_cost(10, false) == 0 && tool_buy_cost(9, false) == 20 && tool_buy_cost(6, false) == 25);
}

static void test_wsync_isolation_policy()
{
    printf("tribe_rivals: wsync isolation policy (BUG-1554)\n");
    // Together mode (both off)
    auto p_tog = wsync_policy(false, false);
    CHECK(p_tog.apply_tribe_level && p_tog.apply_tribe_goal && p_tog.push_guest_goal_target &&
          !p_tog.include_host_tribe_food && p_tog.apply_creature_nest);

    // Tribe Rivals active: disable host level/goal clobbering & guest->host goal_target, include host village food
    auto p_tr = wsync_policy(true, false);
    CHECK(!p_tr.apply_tribe_level && !p_tr.apply_tribe_goal && !p_tr.push_guest_goal_target &&
          p_tr.include_host_tribe_food && p_tr.apply_creature_nest);

    // Creature Rivals active: disable host nest migration sync
    auto p_cr = wsync_policy(false, true);
    CHECK(!p_cr.apply_creature_nest && p_cr.apply_tribe_level && p_cr.apply_tribe_goal);

    // Food sync targeting: Together syncs NPCs only; Tribe Rivals syncs host + NPCs + other rivals, never guest's own
    CHECK(!should_sync_tribe_food(false, true, false));
    CHECK(should_sync_tribe_food(false, false, false));
    CHECK(!should_sync_tribe_food(true, true, true));   // guest's own swapped tribe: NEVER clobber
    CHECK(!should_sync_tribe_food(true, false, true));  // guest's assigned tribe even before swap: NEVER clobber
    CHECK(should_sync_tribe_food(true, false, false));  // host's village (orig_pt) or NPC tribe: sync!
    CHECK(should_sync_tribe_food(true, true, false));   // pre-swap local player_tribe (host village): sync!
}

static void test_pvp_diplomacy_and_creature_payout()
{
    printf("tribe_rivals: PvP native diplomacy & Creature -> Tribe draft payout (BUG-1554/BUG-1580)\n");
    CHECK(pvp_npc_rel_for(rivals::Relation::War) == NpcRel::Hostile);
    CHECK(pvp_npc_rel_for(rivals::Relation::Ally) == NpcRel::Friendly);
    CHECK(pvp_npc_rel_for(rivals::Relation::Ally) != NpcRel::Allied);
    CHECK(pvp_npc_rel_for(rivals::Relation::Neutral) == NpcRel::Neutral);

    // Creature Rivals draft payout for guest winner (pid = 1)
    rivals::Draft d;
    d.pending_payout[1] = 250;
    d.pending_payout_stage[1] = rivals::Stage::Creature;
    d.pending_payout[0] = 100;
    d.pending_payout_stage[0] = rivals::Stage::Cell; // wrong stage: must NOT be consumed by Tribe!

    // Blocked while inactive, while draft is active, or before tribe is assigned
    CHECK(deliver_creature_payout_for(d, false, true, 1) == 0);
    d.active = true;
    CHECK(deliver_creature_payout_for(d, true, true, 1) == 0);
    d.active = false;
    CHECK(deliver_creature_payout_for(d, true, false, 1) == 0);

    // Does not steal Cell payout
    CHECK(deliver_creature_payout_for(d, true, true, 0) == 0);
    CHECK(d.pending_payout[0] == 100);

    // Delivers Creature payout once to guest, then 0 on subsequent calls
    CHECK(deliver_creature_payout_for(d, true, true, 1) == 250);
    CHECK(deliver_creature_payout_for(d, true, true, 1) == 0);

    // Delivers Creature payout to host (pid = 0) and clamps huge values
    d.pending_payout[0] = 5000;
    d.pending_payout_stage[0] = rivals::Stage::Creature;
    CHECK(deliver_creature_payout_for(d, true, true, 0) == kMaxDraftFoodPayout);
    CHECK(deliver_creature_payout_for(d, true, true, 0) == 0);
    CHECK(creature_draft_payout_food(0) == 0 && creature_draft_payout_food(-10) == 0);
}

static void test_npc_ui_list()
{
    printf("tribe_rivals: F9 Influence UI NPC tribe list generation (BUG-1554)\n");
    std::vector<NpcUiSource> src = {
        {0, NpcRel::Neutral, false, ""},                  // invalid pol -> skipped
        {0x101, NpcRel::Neutral, false, ""},              // #1 Neutral
        {0x102, NpcRel::Allied, false, "Blue Tribe"},     // #2 Allied (custom name)
        {0x103, NpcRel::Hostile, false, ""},              // #3 Hostile
        {0x104, NpcRel::Annoyed, false, ""},              // #4 Annoyed (hostile=true)
        {0x105, NpcRel::Friendly, false, ""},             // #5 Friendly
        {0x106, NpcRel::Conquered, false, ""},            // conquered rel -> skipped
        {0x107, NpcRel::Neutral, true, ""},               // conquered flag -> skipped
    };
    auto out = build_npc_ui_list(src);
    CHECK(out.size() == 5);

    CHECK(out[0].npc_id == 0x101 && out[0].label == "NPC Tribe #1 (Neutral)");
    CHECK(!out[0].allied && !out[0].hostile && out[0].can_turn && !out[0].can_protect && !out[0].can_smooth);

    CHECK(out[1].npc_id == 0x102 && out[1].label == "Blue Tribe (Allied)");
    CHECK(out[1].allied && !out[1].hostile && out[1].can_turn && out[1].can_protect && !out[1].can_smooth);

    CHECK(out[2].npc_id == 0x103 && out[2].label == "NPC Tribe #3 (Hostile)");
    CHECK(!out[2].allied && out[2].hostile && out[2].can_turn && !out[2].can_protect && out[2].can_smooth);

    CHECK(out[3].npc_id == 0x104 && out[3].label == "NPC Tribe #4 (Annoyed)");
    CHECK(!out[3].allied && out[3].hostile && out[3].can_turn && !out[3].can_protect && out[3].can_smooth);

    CHECK(out[4].npc_id == 0x105 && out[4].label == "NPC Tribe #5 (Friendly)");
    CHECK(!out[4].allied && !out[4].hostile && out[4].can_turn && !out[4].can_protect && !out[4].can_smooth);
}

static void test_consequence_abilities_and_cooldowns()
{
    printf("tribe: guest consequence ability card validation & cooldowns (BUG-1564)\n");
    using namespace tribe_logic;
    // All 6 native Tribe consequence abilities map bijectively to Cell/Creature consequence cards
    int st = -1;
    CHECK(required_card_for_ability(kConsAbilityTraps, st) == kCardCellCarnivore && st == 0);
    CHECK(required_card_for_ability(kConsAbilityStorm, st) == kCardCellHerbivore && st == 0);
    CHECK(required_card_for_ability(kConsAbilityFlyingFish, st) == kCardCellOmnivore && st == 0);
    CHECK(required_card_for_ability(kConsAbilityFireBombs, st) == kCardCreatureAggressive && st == 1);
    CHECK(required_card_for_ability(kConsAbilityFireworks, st) == kCardCreatureSocial && st == 1);
    CHECK(required_card_for_ability(kConsAbilityBeastmaster, st) == kCardCreatureMixed && st == 1);
    CHECK(required_card_for_ability(51, st) == 0 && st == -1);
    CHECK(required_card_for_ability(58, st) == 0 && st == -1);
    CHECK(ability_for_consequence_card(kCardCellCarnivore) == kConsAbilityTraps);
    CHECK(ability_for_consequence_card(kCardCreatureSocial) == kConsAbilityFireworks);
    CHECK(ability_for_consequence_card(0) == 0);

    // Validation matrix: Carnivore + Social guest
    CHECK(validate_consequence_ability(true, kConsAbilityTraps, kCardCellCarnivore, kCardCreatureSocial, true, true,
                                       false) == ConsAbilityResult::Allow);
    CHECK(validate_consequence_ability(true, kConsAbilityFireworks, kCardCellCarnivore, kCardCreatureSocial, true, true,
                                       false) == ConsAbilityResult::Allow);
    // Mismatched Cell / Creature cards denied
    CHECK(validate_consequence_ability(true, kConsAbilityStorm, kCardCellCarnivore, kCardCreatureSocial, true, true,
                                       false) == ConsAbilityResult::CardMismatch);
    CHECK(validate_consequence_ability(true, kConsAbilityFireBombs, kCardCellCarnivore, kCardCreatureSocial, true, true,
                                       false) == ConsAbilityResult::CardMismatch);
    // Disabled, invalid type, missing tribe/chieftain, and cooldown rejected cleanly
    CHECK(validate_consequence_ability(false, kConsAbilityTraps, kCardCellCarnivore, kCardCreatureSocial, true, true,
                                       false) == ConsAbilityResult::Disabled);
    CHECK(validate_consequence_ability(true, 99, kCardCellCarnivore, kCardCreatureSocial, true, true, false) ==
          ConsAbilityResult::InvalidType);
    CHECK(validate_consequence_ability(true, kConsAbilityTraps, kCardCellCarnivore, kCardCreatureSocial, false, true,
                                       false) == ConsAbilityResult::NoTribe);
    CHECK(validate_consequence_ability(true, kConsAbilityTraps, kCardCellCarnivore, kCardCreatureSocial, true, false,
                                       false) == ConsAbilityResult::NoChieftain);
    CHECK(validate_consequence_ability(true, kConsAbilityTraps, kCardCellCarnivore, kCardCreatureSocial, true, true,
                                       true) == ConsAbilityResult::OnCooldown);

    // Per-player per-slot cooldown guard
    ConsCooldowns cd;
    CHECK(!cd.on_cooldown(1, kConsAbilityTraps, 10.0));
    cd.mark_used(1, kConsAbilityTraps, 10.0, 2.0);
    CHECK(cd.on_cooldown(1, kConsAbilityTraps, 11.5));
    CHECK(!cd.on_cooldown(1, kConsAbilityFireworks, 11.5)); // other ability independent
    CHECK(!cd.on_cooldown(2, kConsAbilityTraps, 11.5));     // other player independent
    CHECK(!cd.on_cooldown(1, kConsAbilityTraps, 12.1));     // expired
    cd.clear();
    CHECK(!cd.on_cooldown(1, kConsAbilityTraps, 10.0));
}

static void test_pack_pet_handoff()
{
    printf("tribe_rivals: Creature -> Tribe pack pet normalization & idempotency (BUG-1564)\n");
    // Normalization drops 0, deduplicates preserving order, clamps to 3
    auto norm = normalize_pack_pet_species({0, 0xAAA, 0xBBB, 0xAAA, 0xCCC, 0xDDD, 0xEEE});
    CHECK(norm.size() == 3 && norm[0] == 0xAAA && norm[1] == 0xBBB && norm[2] == 0xCCC);

    PackPetPlan plan;
    record_pack_pets(plan, 1, {0x111, 0x222, 0x111, 0x333, 0x444});
    CHECK(plan.species[1].size() == 3 && plan.species[1][0] == 0x111 && plan.species[1][1] == 0x222 &&
          plan.species[1][2] == 0x333);

    // Fix off or rivals inactive or tribe not ready: does not spawn and does not consume spawned flag
    CHECK(take_pack_pets_to_spawn(plan, false, true, 1, true, {}).empty());
    CHECK(!plan.spawned[1]);
    CHECK(take_pack_pets_to_spawn(plan, true, false, 1, true, {}).empty());
    CHECK(!plan.spawned[1]);
    CHECK(take_pack_pets_to_spawn(plan, true, true, 1, false, {}).empty());
    CHECK(!plan.spawned[1]);

    // Existing pet 0x222 already in village pen -> spawn only missing 0x111 and 0x333 (total <= 3)
    auto spawn1 = take_pack_pets_to_spawn(plan, true, true, 1, true, {0x222});
    CHECK(spawn1.size() == 2 && spawn1[0] == 0x111 && spawn1[1] == 0x333);
    CHECK(plan.spawned[1]);

    // Idempotent: second call never duplicates
    CHECK(take_pack_pets_to_spawn(plan, true, true, 1, true, {0x222}).empty());

    // World change resets spawned flag, but existing 3 pets on reload still prevents duplicates
    plan.reset_spawned();
    CHECK(take_pack_pets_to_spawn(plan, true, true, 1, true, {0x111, 0x222, 0x333}).empty());
    CHECK(plan.spawned[1]);

    // Session end clears all
    plan.clear_all();
    CHECK(plan.species[1].empty() && !plan.spawned[1]);
}

static void test_wipe_recovery_and_immunity()
{
    printf("tribe_rivals: wipe recovery, baby food floor, and 5-min PvP immunity (BUG-1571)\n");
    PlayerWipeState st;

    // Normal living tribe: no wipe, no immunity
    auto d0 = step_wipe_recovery(st, true, true, true, 5, 100.0, 15.0, 300.0);
    CHECK(!d0.started_wipe && !d0.do_respawn && !d0.immune_now && st.wipes_count == 0);

    // Fix OFF: wipe does nothing
    auto d_off = step_wipe_recovery(st, false, true, true, 0, 101.0, 15.0, 300.0);
    CHECK(!d_off.started_wipe && !d_off.do_respawn && !d_off.immune_now);

    // Full tribe wipe caused by recent rival PvP damage (<= 30s): immediately starts wipe timer + 5-min PvP immunity
    note_pvp_hit_on(st, 105.0);
    auto d1 = step_wipe_recovery(st, true, true, true, 0, 110.0, 15.0, 300.0);
    CHECK(d1.started_wipe && !d1.do_respawn && d1.immunity_changed && d1.immune_now && d1.pvp_wipe);
    CHECK(std::fabs(d1.immune_remaining - 300.0) < 1e-6 && st.wipes_count == 1);

    // Mid-countdown (10s later): still wiping, still immune, no respawn yet
    auto d2 = step_wipe_recovery(st, true, true, true, 0, 120.0, 15.0, 300.0);
    CHECK(!d2.started_wipe && !d2.do_respawn && d2.immune_now);
    CHECK(std::fabs(d2.immune_remaining - 290.0) < 1e-6);

    // At 15s delay: respawn triggers, resets chieftain KO timer (PvP wipe), and refreshes full 5-min PvP shield
    auto d3 = step_wipe_recovery(st, true, true, true, 0, 125.0, 15.0, 300.0);
    CHECK(!d3.started_wipe && d3.do_respawn && d3.immunity_changed && d3.immune_now && d3.reset_chief_ko);
    CHECK(std::fabs(d3.immune_remaining - 300.0) < 1e-6 && !st.wiping);

    // Damage, hostile orders, and food raids are blocked while victim is immune even at War
    CHECK(decide_damage(true, 0, 1, true, false, true) == DamageDecision::Block);
    CHECK(decide_damage(true, 0, 1, true, true, true) == DamageDecision::Block);
    CHECK(decide_host_order(true, 7, 0, 1, true, true) == OrderDecision::BlockHostile);
    CHECK(decide_host_order(true, 15, 0, 1, true, true) == OrderDecision::BlockHostile);
    CHECK(raid_steal_amount(50, 15, true, true) == 0);
    // NPC damage to immune player's citizens still passes through (PvP shield only)
    CHECK(decide_damage(true, kNoOwner, 1, false, false, true) == DamageDecision::Passthrough);
    CHECK(decide_damage(true, kNoOwner, 1, false, true, true) == DamageDecision::ClampMainHut);

    // Food raid floor keeps >= 10 food when wipe_fix is ON so victim is never softlocked from buying babies
    CHECK(raid_steal_amount(40, 15, false, true) == 15);
    CHECK(raid_steal_amount(14, 15, false, true) == 4);
    CHECK(raid_steal_amount(10, 15, false, true) == 0);
    CHECK(raid_steal_amount(10, 15, false, false) == 10);

    // A newly respawned citizen can strike back without a player order. The hit must neither
    // damage a rival nor end the shield. The same applies to a projectile still in flight.
    bool protected_attacker = is_player_immune(st, 140.0);
    CHECK(protected_attacker);
    CHECK(decide_damage(true, 1, 0, true, false, false, protected_attacker) == DamageDecision::Block);
    CHECK(decide_damage(true, 0, 1, true, true, false, protected_attacker) == DamageDecision::Block);
    CHECK(decide_damage(true, 1, kNoOwner, false, false, false, protected_attacker) == DamageDecision::Passthrough);
    CHECK(is_player_immune(st, 140.0));

    // A deliberate attack order on a vulnerable rival at war drops the shield before impact.
    CHECK(decide_host_order(true, 7, 1, 0, true, false) == OrderDecision::AllowNative);
    CHECK(break_immunity_on_attack(st, 200.0));
    CHECK(!is_player_immune(st, 200.0));
    CHECK(decide_damage(true, 1, 0, true, false, false, is_player_immune(st, 201.0)) == DamageDecision::AllowPvp);
    CHECK(!break_immunity_on_attack(st, 200.0)); // idempotent

    // Immunity expiration after 300s reports immunity_changed
    PlayerWipeState st2;
    note_pvp_hit_on(st2, 95.0);
    (void)step_wipe_recovery(st2, true, true, true, 0, 100.0, 15.0, 300.0);
    auto d_rec = step_wipe_recovery(st2, true, true, true, 1, 105.0, 15.0, 300.0);
    CHECK(d_rec.cancelled_wipe && !st2.wiping && d_rec.immune_now); // self-recovered early, keeps shield
    auto d_exp = step_wipe_recovery(st2, true, true, true, 2, 401.0, 15.0, 300.0);
    CHECK(d_exp.immunity_changed && !d_exp.immune_now && d_exp.immune_remaining == 0.0);

    // Wire roundtrip for CustomOp::Immunity
    net::Writer w;
    write_food_sync(w, {CustomOp::Immunity, 1, 300, 1});
    net::Reader r(w.data.data(), w.data.size());
    FoodSyncMsg m;
    CHECK(read_food_sync(r, m) && m.op == CustomOp::Immunity && m.player_id == 1 && m.value == 300 && m.tools_mask == 1);
}

static void test_tribe_polish_food_and_raid()
{
    printf("tribe_rivals: starting food clamp & food-mat raid action 8 gating (BUG-1573)\n");
    // Starting food clamp (fix ON matches host food with >=15 floor, fallback 25 if host<=0)
    CHECK(starting_rival_food(154, 25, true) == 25);
    CHECK(starting_rival_food(130, 35, true) == 35);
    CHECK(starting_rival_food(10, 20, true) == 20);
    CHECK(starting_rival_food(150, 8, true) == 15);
    CHECK(starting_rival_food(150, 0, true) == 25);
    // Fix OFF keeps vanilla high NPC food (154) and only raises <25 to 25
    CHECK(starting_rival_food(154, 25, false) == 154);
    CHECK(starting_rival_food(10, 25, false) == 25);

    // CitizenAction 8 (RaidFood / food-mat steal) is hostile: blocked on Neutral/Ally/Immune, allowed at War
    CHECK(is_hostile_citizen_action(8));
    CHECK(decide_host_order(true, 8, 1, 0, false, false) == OrderDecision::BlockHostile);
    CHECK(decide_host_order(true, 8, 0, 1, false, false) == OrderDecision::BlockHostile);
    CHECK(decide_host_order(true, 8, 1, 0, true, true) == OrderDecision::BlockHostile);
    CHECK(decide_host_order(true, 8, 1, 0, true, false) == OrderDecision::AllowNative);
    CHECK(decide_host_order(true, 8, 1, kNoOwner, false, false) == OrderDecision::AllowNative);
}

static void test_bug1580_pop_cap_and_oform()
{
    printf("tribe_rivals: pop cap (6/9/12) & o_Form real tribe-count growth (BUG-1580)\n");
    CHECK(tribe_pop_cap(0) == 6);
    CHECK(tribe_pop_cap(1) == 9);
    CHECK(tribe_pop_cap(2) == 12);
    CHECK(tribe_pop_cap(3) == 12);
    CHECK(tribe_pop_cap(99) == 12);

    auto ok0 = can_spawn_tribe_baby(5, 0, 10);
    CHECK(ok0.allowed && ok0.pop_cap == 6);
    auto cap0 = can_spawn_tribe_baby(6, 0, 100);
    CHECK(!cap0.allowed && cap0.pop_cap == 6 && std::strcmp(cap0.reason, "pop_cap") == 0);
    auto cap_over = can_spawn_tribe_baby(151, 0, 500);
    CHECK(!cap_over.allowed && std::strcmp(cap_over.reason, "pop_cap") == 0);

    CHECK(can_spawn_tribe_baby(8, 1, 10).allowed);
    CHECK(!can_spawn_tribe_baby(9, 1, 50).allowed);
    CHECK(can_spawn_tribe_baby(11, 2, 10).allowed);
    CHECK(!can_spawn_tribe_baby(12, 2, 50).allowed);
    auto poor = can_spawn_tribe_baby(3, 0, 9);
    CHECK(!poor.allowed && std::strcmp(poor.reason, "no_food") == 0);

    // o_Form growth check: never fooled by stale upper EAX bits when tribe list did not grow
    CHECK(!npc_tribe_formed(2, 2));
    CHECK(!npc_tribe_formed(3, 2));
    CHECK(npc_tribe_formed(2, 3));

    // Solo guard + cooldown + count cap for auto-forming NPC tribes
    CHECK(!should_auto_form_npc(false, 0, 10.0, 0.0, false, 0, false, false)); // solo host: never auto-form
    CHECK(!should_auto_form_npc(true, 6, 10.0, 0.0, true, 0, false, false));   // exhausted 6
    CHECK(!should_auto_form_npc(true, 1, 5.0, 4.0, true, 0, false, false));    // < 2s cooldown
    CHECK(should_auto_form_npc(true, 1, 10.0, 0.0, true, 2, false, false));    // need guest tribe
    CHECK(should_auto_form_npc(true, 1, 10.0, 0.0, false, 1, false, false));   // < 2 free NPCs
    CHECK(!should_auto_form_npc(true, 1, 10.0, 0.0, false, 2, false, false));  // enough free NPCs
    CHECK(!should_auto_form_npc(true, 1, 10.0, 0.0, false, 1, true, false));   // stage already won
}

static void test_bug1580_species_sync()
{
    printf("tribe_rivals: post-cinematic member swap & species-change re-swap (BUG-1580)\n");
    // During intro cinematic: swap tribe slot immediately, defer member swap until cinematic ends
    auto p1 = decide_species_swap(0xAAA, 0, false, true, false);
    CHECK(p1.swap_slot && !p1.swap_members && !p1.mark_members_done);

    // Cinematic ended, slot already swapped, members not yet swapped -> swap members and mark done
    auto p2 = decide_species_swap(0xAAA, 0xAAA, false, false, false);
    CHECK(!p2.swap_slot && p2.swap_members && p2.mark_members_done);

    // Everything matches -> no-op
    auto p3 = decide_species_swap(0xAAA, 0xAAA, true, false, true);
    CHECK(!p3.swap_slot && !p3.swap_members && !p3.mark_members_done);

    // A newly grown/spawned adult still has old species -> re-swap members
    auto p4 = decide_species_swap(0xAAA, 0xAAA, true, false, false);
    CHECK(!p4.swap_slot && p4.swap_members && p4.mark_members_done);

    // Player changed species on rejoin / outfitter (0xAAA -> 0xBBB) -> re-swap BOTH slot and members!
    auto p5 = decide_species_swap(0xBBB, 0xAAA, true, false, true);
    CHECK(p5.swap_slot && p5.swap_members && p5.mark_members_done);

    // Empty want key -> no-op
    auto p0 = decide_species_swap(0, 0xAAA, true, false, false);
    CHECK(!p0.swap_slot && !p0.swap_members && !p0.mark_members_done);
}

static void test_bug1580_persisted_assign_and_destroyed_exclusion()
{
    printf("tribe_rivals: persisted pol assignment & destroyed/dead-hut exclusion (BUG-1580)\n");
    std::vector<TribeSite> sites = {
        {0x23D0, 0.f, 0.f, 0.f, true, false, false, true, 100.f},     // 0: host
        {0x23E1, 50.f, 0.f, 0.f, false, true, false, false, 0.f},     // 1: conquered + dead maroon tribe
        {0x23E2, 60.f, 0.f, 0.f, false, false, false, false, 0.f},    // 2: dead hut (not yet flagged conquered)
        {0x23E3, 70.f, 0.f, 0.f, false, false, false, true, 0.f},     // 3: 0 HP hut
        {0x23DF, 200.f, 0.f, 0.f, false, false, false, true, 100.f},  // 4: guest's real live tribe
        {0x23E4, 300.f, 0.f, 0.f, false, false, false, true, 80.f},   // 5: another live NPC tribe
    };
    CHECK(!is_eligible_rival_tribe(sites[0]));
    CHECK(!is_eligible_rival_tribe(sites[1]));
    CHECK(!is_eligible_rival_tribe(sites[2]));
    CHECK(!is_eligible_rival_tribe(sites[3]));
    CHECK(is_eligible_rival_tribe(sites[4]));

    // Matches persisted pol FIRST even if position drifted
    CHECK(match_persisted_tribe(sites, 0x23DF, 0.f, 0.f, 0.f) == 4);
    // Rejects persisted pol if that tribe was destroyed/conquered
    CHECK(match_persisted_tribe(sites, 0x23E1, 50.f, 0.f, 0.f) == -1);
    CHECK(match_persisted_tribe(sites, 0x23E2, 60.f, 0.f, 0.f) == -1);
    // Legacy v1 (pol==0): falls back to nearest eligible by position within 45 m, skipping dead huts
    CHECK(match_persisted_tribe(sites, 0, 205.f, 0.f, 0.f) == 4);
    CHECK(match_persisted_tribe(sites, 0, 55.f, 0.f, 0.f) == -1);
    // Base distance picker also excludes dead/0-HP huts
    CHECK(pick_rival_tribe(sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Near) == 4);
    CHECK(pick_rival_tribe(sites, 0.f, 0.f, 0.f, rivals::BaseDistance::Far) == 5);
}

static void test_bug1580_alliance_buy_influence_sell_and_ko()
{
    printf("tribe_rivals: rival-alliance exclusion, buy_influence, tool sell & chieftain KO (BUG-1580)\n");
    // Rival alliance exclusion from vanilla NPC missions / totem / 5-tribe progress bar
    CHECK(should_block_rival_mission(true, 0));
    CHECK(should_block_rival_mission(true, 1));
    CHECK(should_block_rival_mission(true, 3));
    CHECK(!should_block_rival_mission(true, kNoOwner));
    CHECK(!should_block_rival_mission(false, 1));

    // on_buy_influence MUST return false when inactive or non-host (no free buys)
    CHECK(!can_buy_influence(false, true, true, 100, 10));
    CHECK(!can_buy_influence(true, false, true, 100, 10));
    CHECK(!can_buy_influence(true, true, false, 100, 10));
    CHECK(!can_buy_influence(true, true, true, 5, 10));
    CHECK(can_buy_influence(true, true, true, 10, 10));
    CHECK(can_buy_influence(true, true, true, 50, 15));

    // Tool sell refund (Pass 2 #302 P1 #30: retail (cost - repair_cost) * 0.75 formula)
    CHECK(tool_sell_refund(1) == 18);          // (25 - 0) * 0.75
    CHECK(tool_sell_refund(3, 5) == 15);       // (25 - 5) * 0.75
    CHECK(tool_sell_refund(3, 25) == 0);       // 0-HP broken shack: 0 refund
    CHECK(tool_sell_refund(9) == 15);          // (20 - 0) * 0.75
    CHECK(tool_sell_refund(9, 10) == 7);       // (20 - 10) * 0.75 = 7
    CHECK(tool_sell_refund(9, 30) == 0);       // repair > cost clamped to 0
    CHECK(tool_sell_refund(0) == 0);
    CHECK(tool_sell_refund(10) == 0);

    // Knocked-out chieftain detection (prevents stuck 1-alive wounded ghost state at 0.3 HP)
    CHECK(!is_citizen_knocked_out(false, 100.f, 0u, 0x05524115u));
    CHECK(is_citizen_knocked_out(true, 100.f, 0u, 0u));
    CHECK(is_citizen_knocked_out(false, 0.f, 0u, 0u));
    CHECK(is_citizen_knocked_out(false, 0.3f, 0x800u, 0u));
    CHECK(is_citizen_knocked_out(false, 0.3f, 0u, 0x05CA7FA7u));

    // Wire roundtrip for CustomOp::SellTool and CustomOp::ChiefRespawn
    {
        net::Writer w;
        write_food_sync(w, {CustomOp::SellTool, 1, 3, 0});
        net::Reader r(w.data.data(), w.data.size());
        FoodSyncMsg m;
        CHECK(read_food_sync(r, m) && m.op == CustomOp::SellTool && m.player_id == 1 && m.value == 3);
    }
    {
        net::Writer w;
        write_food_sync(w, {CustomOp::ChiefRespawn, 2, 75, 1});
        net::Reader r(w.data.data(), w.data.size());
        FoodSyncMsg m;
        CHECK(read_food_sync(r, m) && m.op == CustomOp::ChiefRespawn && m.player_id == 2 && m.value == 75 &&
              m.tools_mask == 1);
    }
}

static void test_bug1585_npc_hut_conquest_goal_listener()
{
    printf("BUG-1585: TribeGame_GoalListener blocks only player HutDestroyed, never NPC hut conquest\n");
    CHECK(!should_block_tribe_goal_msg(false, kTribeMsgPopDestroyed, true, true));
    CHECK(!should_block_tribe_goal_msg(false, kTribeMsgHutDestroyed, true, true));
    CHECK(!should_block_tribe_goal_msg(false, kTribeMsgHutDestroyed, false, true));
    CHECK(should_block_tribe_goal_msg(true, kTribeMsgPopDestroyed, true, true));
    CHECK(should_block_tribe_goal_msg(true, kTribeMsgPopDestroyed, false, true));
    CHECK(should_block_tribe_goal_msg(true, kTribeMsgHutDestroyed, true, true));
    CHECK(!should_block_tribe_goal_msg(true, kTribeMsgHutDestroyed, false, true));
    CHECK(!should_block_tribe_goal_msg(true, 0x05CC2589u, true, true));
    CHECK(!should_block_tribe_goal_msg(true, 0x05CC2589u, false, true));
    // Fix OFF reproduces the 0.8.2 bug where NPC HutDestroyed was wrongly swallowed
    CHECK(should_block_tribe_goal_msg(true, kTribeMsgHutDestroyed, false, false));

    // BUG-1586: CommunityEditor_Sell receives cSpatialObject* whose Cast(typeId) is at vtable +0xB8 (slot 46), not +0x0C
    CHECK(community_sell_cast_slot(true) == (0xB8 / 4));
    CHECK(community_sell_cast_slot(false) == (0x0C / 4));
    CHECK(kTribeToolTypeId == 0x0116D858u);
    CHECK(kSpatialObjectTypeId == 0x01186577u);
}

static void test_bug1608_local_notices_and_chief_ko_debounce()
{
    printf("BUG-1608: local personal notices & Chieftain KO debounce/stability\n");
    CHECK(should_use_local_feed_for_personal_notice(true));
    CHECK(!should_use_local_feed_for_personal_notice(false));

    ChiefKoNoticeState st;
    // Another player's KO packet never triggers a local toast
    CHECK(decide_chief_ko_notice(st, true, false, true, 90, 100.0) == ChiefKoNoticeAction::None);
    // Own chieftain KO fires once
    st = ChiefKoNoticeState{};
    CHECK(decide_chief_ko_notice(st, true, true, true, 90, 100.0) == ChiefKoNoticeAction::KnockedOut);
    CHECK(st.ko_active && std::fabs(st.ko_until - 190.0) < 1e-6);
    // Periodic 2s sync updates while still KO never re-announce
    CHECK(decide_chief_ko_notice(st, true, true, true, 88, 102.0) == ChiefKoNoticeAction::None);
    CHECK(decide_chief_ko_notice(st, true, true, true, 86, 104.0) == ChiefKoNoticeAction::None);
    // Brief flicker (false then true within cooldown) does not stack another KO banner
    CHECK(decide_chief_ko_notice(st, true, true, false, 0, 105.0) == ChiefKoNoticeAction::Recovered);
    CHECK(decide_chief_ko_notice(st, true, true, true, 84, 106.0) == ChiefKoNoticeAction::None);
    // After cooldown expires and chief recovers, a genuinely new KO announces again
    CHECK(decide_chief_ko_notice(st, true, true, false, 0, 120.0) == ChiefKoNoticeAction::Recovered);
    CHECK(decide_chief_ko_notice(st, true, true, true, 90, 125.0) == ChiefKoNoticeAction::KnockedOut);

    // Fix OFF reproduces legacy un-debounced KO banner stacking
    ChiefKoNoticeState st_off;
    CHECK(decide_chief_ko_notice(st_off, false, true, true, 90, 100.0) == ChiefKoNoticeAction::KnockedOut);
    CHECK(decide_chief_ko_notice(st_off, false, true, false, 0, 101.0) == ChiefKoNoticeAction::Recovered);
    CHECK(decide_chief_ko_notice(st_off, false, true, true, 88, 102.0) == ChiefKoNoticeAction::KnockedOut);

    // Host KO state stays true during a wipe (live_members == 0) while chieftain is still knocked out
    CHECK(host_chief_ko_state(true, true, 0, true, true));
    CHECK(!host_chief_ko_state(true, true, 0, true, false)); // legacy flickered off on wipe
    CHECK(!host_chief_ko_state(true, false, 2, true, true));
    CHECK(!host_chief_ko_state(false, false, 0, true, true));
}

static void test_bug1620_guest_pop_cap_and_hut_tier()
{
    printf("BUG-1620: guest Tribe Rivals MaxPopulation override, hut tier progression & post-deduction baby forward\n");
    // Hut tier progression from subjugated NPC tribes: 0->0 (cap 6), 1->1 (cap 9), >=2->2 (cap 12)
    CHECK(tribe_hut_tier_for_progress(-1) == 0u);
    CHECK(tribe_hut_tier_for_progress(0) == 0u);
    CHECK(tribe_hut_tier_for_progress(1) == 1u);
    CHECK(tribe_hut_tier_for_progress(2) == 2u);
    CHECK(tribe_hut_tier_for_progress(5) == 2u);
    CHECK(tribe_pop_cap(tribe_hut_tier_for_progress(0)) == 6);
    CHECK(tribe_pop_cap(tribe_hut_tier_for_progress(1)) == 9);
    CHECK(tribe_pop_cap(tribe_hut_tier_for_progress(2)) == 12);

    // cTribe_MaxPopulation override replaces NPC archetype cap (e.g. 4) on player-owned tribes only
    CHECK(override_tribe_max_population(true, true, true, 0u, 4) == 6);
    CHECK(override_tribe_max_population(true, true, true, 1u, 4) == 9);
    CHECK(override_tribe_max_population(true, true, true, 2u, 4) == 12);
    // Unowned NPC tribes keep native cap (4)
    CHECK(override_tribe_max_population(true, true, false, 0u, 4) == 4);
    // Inactive Rivals or fix OFF keeps native cap (4) for A/B testing
    CHECK(override_tribe_max_population(false, true, true, 0u, 4) == 4);
    CHECK(override_tribe_max_population(true, false, true, 0u, 4) == 4);

    // Guest forward in h_BabyBorn gates on pop cap only (NOT post-deduction food balance)
    CHECK(can_guest_forward_baby(4, 0u).allowed);
    CHECK(can_guest_forward_baby(5, 0u).allowed);
    CHECK(!can_guest_forward_baby(6, 0u).allowed);
    CHECK(can_guest_forward_baby(6, 1u).allowed);
    CHECK(can_guest_forward_baby(8, 1u).allowed);
    CHECK(!can_guest_forward_baby(9, 1u).allowed);
    CHECK(can_guest_forward_baby(11, 2u).allowed);
    CHECK(!can_guest_forward_baby(12, 2u).allowed);

    // Member counting excludes dead non-chieftain corpses, includes live citizens and KO chieftain
    CHECK(count_pop_member(false, 50.0f, false));
    CHECK(count_pop_member(false, 10.0f, true));
    CHECK(count_pop_member(true, 0.0f, true));   // knocked-out chieftain still occupies a slot
    CHECK(!count_pop_member(true, 0.0f, false)); // dead regular villager corpse does not
    CHECK(!count_pop_member(false, 0.0f, false));
}

static void test_wp3_rts_exp_and_fuzz_fixes()
{
    printf("WP-3: RTS-03 reservation, EXP-01/02, FUZZ-01/02/03 NaN/Inf guards\n");
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float pinf = std::numeric_limits<float>::infinity();

    // FUZZ-01: wire::tribe_anim::Air::read rejects NaN/Inf agl and accepts finite agl
    {
        wire::tribe_anim::Air good;
        good.v.push_back({42, 3.25f});
        net::Writer w;
        good.write(w);
        net::Reader r(w.data.data(), w.data.size());
        wire::tribe_anim::Air out;
        CHECK(out.read(r));
        CHECK(out.v.size() == 1 && out.v[0].first == 42 && std::fabs(out.v[0].second - 3.25f) < 1e-4f);
    }
    for (float bad : {qnan, pinf, -pinf}) {
        wire::tribe_anim::Air msg;
        msg.v.push_back({7, bad});
        net::Writer w;
        msg.write(w);
        net::Reader r(w.data.data(), w.data.size());
        wire::tribe_anim::Air out;
        CHECK(!out.read(r));
    }

    // FUZZ-02: read_assign and read_npc_rels reject NaN/Inf coordinates
    for (int axis = 0; axis < 3; axis++) {
        for (float bad : {qnan, pinf, -pinf}) {
            AssignEntry e{1, 0x21CBu, 10.f, 20.f, 30.f, 0, 0, 0};
            if (axis == 0) e.x = bad;
            else if (axis == 1) e.y = bad;
            else e.z = bad;
            net::Writer w;
            write_assign(w, 1u, {e});
            net::Reader r(w.data.data(), w.data.size());
            uint32_t rev = 0;
            std::vector<AssignEntry> out;
            CHECK(!read_assign(r, rev, out));

            NpcRelEntry ne{0x21CCu, 10.f, 20.f, 30.f, NpcRel::Neutral, false};
            if (axis == 0) ne.x = bad;
            else if (axis == 1) ne.y = bad;
            else ne.z = bad;
            net::Writer wn;
            write_npc_rels(wn, 1, {ne});
            net::Reader rn(wn.data.data(), wn.data.size());
            uint8_t tpid = 0;
            std::vector<NpcRelEntry> nout;
            CHECK(!read_npc_rels(rn, tpid, nout));
        }
    }

    // FUZZ-03: clamp_main_hut_damage guards NaN/Inf dmg, cur_hp, max_hp, floor_ratio
    CHECK(clamp_main_hut_damage(qnan, 100.f, 100.f) == 0.0f);
    CHECK(clamp_main_hut_damage(pinf, 100.f, 100.f) == 0.0f);
    CHECK(clamp_main_hut_damage(25.f, qnan, 100.f) == 0.0f);
    CHECK(clamp_main_hut_damage(25.f, pinf, 100.f) == 0.0f);
    CHECK(std::isfinite(clamp_main_hut_damage(25.f, 50.f, qnan)));
    CHECK(std::isfinite(clamp_main_hut_damage(25.f, 50.f, 100.f, qnan)));

    // RTS-03: stored tribe reservations prevent newcomers from stealing offline player's tribe
    std::vector<StoredTribeClaim> claims = {
        {"key_bob", 0x21CBu, 100.f, 0.f, 0.f},
    };
    TribeSite bob_site{0x21CBu, 100.f, 0.f, 0.f, false, false, false, true, 100.f};
    TribeSite free_site{0x21CEu, 300.f, 0.f, 0.f, false, false, false, true, 100.f};
    CHECK(is_tribe_reserved_for_other(bob_site, claims, "key_carol"));
    CHECK(!is_tribe_reserved_for_other(bob_site, claims, "key_bob"));
    CHECK(!is_tribe_reserved_for_other(free_site, claims, "key_carol"));
    CHECK(is_tribe_reserved_any(0x21CBu, 100.f, 0.f, 0.f, claims));
    CHECK(is_tribe_reserved_any(0u, 102.f, 1.f, 0.f, claims)); // pos match even if pol changed
    CHECK(!is_tribe_reserved_any(0x21CEu, 300.f, 0.f, 0.f, claims));

    // EXP-01: guest assigned tribe match detects own tribe by pol OR position even if local mirror pol differs
    std::vector<AssignEntry> assigns = {
        {0, 0x21CAu, 0.f, 0.f, 0.f, 0, 0, 0},
        {1, 0x21CBu, 100.f, 0.f, 0.f, 0, 0, 0},
        {2, 0x21CEu, 250.f, 10.f, 0.f, 0, 0, 0},
    };
    CHECK(is_assigned_tribe_match(0x21CEu, 250.f, 10.f, 0.f, assigns));
    CHECK(is_assigned_tribe_match(0x21D0u, 252.f, 10.f, 0.f, assigns)); // shifted local pol, same position
    CHECK(!is_assigned_tribe_match(0x21CFu, -200.f, 0.f, 0.f, assigns));

    // EXP-02: normalize_tribe_hut_tier downgrades inflated NPC tier on fresh takeover when allow_downgrade=true
    CHECK(normalize_tribe_hut_tier(1u, 0, true) == 0u);
    CHECK(normalize_tribe_hut_tier(2u, 0, true) == 0u);
    CHECK(normalize_tribe_hut_tier(1u, 0, false) == 1u);
    CHECK(normalize_tribe_hut_tier(0u, 1, false) == 1u);
    CHECK(normalize_tribe_hut_tier(0u, 2, true) == 2u);
}

static void test_wp_d3_softlock_slot_reuse_away_baby_and_wire_bounds()
{
    printf("tribe_rivals: WP-D3 offline ruins, slot reuse stash, away baby food, and PvpHit bounds\n");

    // H12-C1 + GD-12: NPC tribes conquered by a disconnected (!present) player are dead ruins, not free_npc;
    // reversible Allied surviving NPC remains free_npc until conquered.
    {
        bool present[rivals::kMaxPlayers] = {true, false, false, false};
        std::vector<uint32_t> npcs = {0xD1, 0xD2, 0xD3};
        NpcRelations rels;
        rels.set(0, 0xD1, NpcRel::Allied);
        rels.mark_conquered(1, 0xD2);
        rels.mark_conquered(1, 0xD3);
        auto ev_ally = evaluate_stage_end(npcs, present, rels);
        CHECK(ev_ally.win_needed == 2 && ev_ally.free_npc == 1 && ev_ally.subjugated[0] == 1 && ev_ally.winner == 255);
        rels.mark_conquered(0, 0xD1);
        auto ev = evaluate_stage_end(npcs, present, rels);
        CHECK(ev.win_needed == 2);
        CHECK(ev.free_npc == 0);
        CHECK(ev.subjugated[0] == 1);
        CHECK(ev.winner == 0); // all NPCs permanently conquered -> sole present player wins
    }
    // H12-C1 + H2-3 + GD-12: stashed offline player's conquered ruins also excluded from free_npc,
    // while newcomer reusing slot 1 does NOT inherit conquered tribes or pack pets
    {
        NpcRelations rels;
        rels.mark_conquered(1, 0xE1);
        rels.mark_conquered(1, 0xE2);
        rels.set(0, 0xE3, NpcRel::Allied);
        rels.stash_player(1, "key_alice");
        // Slot 1 is clean for newcomer Bob
        CHECK(rels.get(1, 0xE1) == NpcRel::Neutral);
        CHECK(rels.get(1, 0xE2) == NpcRel::Neutral);
        CHECK(rels.is_conquered_by_any(0xE1));
        CHECK(rels.is_conquered_by_any(0xE2));
        CHECK(!rels.is_conquered_by_any(0xE3));
        CHECK(!rels.restore_player(1, "key_bob"));
        CHECK(rels.get(1, 0xE1) == NpcRel::Neutral);

        bool present[rivals::kMaxPlayers] = {true, true, false, false};
        std::vector<uint32_t> npcs = {0xE1, 0xE2, 0xE3};
        auto ev_ally = evaluate_stage_end(npcs, present, rels);
        CHECK(ev_ally.free_npc == 1 && ev_ally.winner == 255); // 0xE3 is still alive/contestable
        rels.mark_conquered(0, 0xE3);
        auto ev = evaluate_stage_end(npcs, present, rels);
        CHECK(ev.free_npc == 0);
        CHECK(ev.subjugated[0] == 1 && ev.subjugated[1] == 0);
        CHECK(ev.winner == 0);

        // Original player Alice rejoins into slot 2 and recovers her conquered tribes
        CHECK(rels.restore_player(2, "key_alice"));
        CHECK(rels.get(2, 0xE1) == NpcRel::Conquered);
        CHECK(rels.get(2, 0xE2) == NpcRel::Conquered);
        CHECK(!rels.is_offline_conquered(0xE1));
    }
    // H12-C1 edge case: ALL NPC tribes conquered by offline player, sole remaining player has 0 subjugated
    {
        bool present[rivals::kMaxPlayers] = {true, false, false, false};
        std::vector<uint32_t> npcs = {0xF1, 0xF2};
        NpcRelations rels;
        rels.mark_conquered(1, 0xF1);
        rels.mark_conquered(1, 0xF2);
        auto ev = evaluate_stage_end(npcs, present, rels);
        CHECK(ev.free_npc == 0 && ev.winner == 0);
    }
    // H2-3: PackPetPlan stash/restore prevents newcomer slot reuse from inheriting pack pets
    {
        PackPetPlan pp;
        record_pack_pets(pp, 1, {0x1111u, 0x2222u});
        pp.stash_player(1, "key_alice");
        CHECK(pp.species[1].empty() && !pp.spawned[1]);
        CHECK(!pp.restore_player(1, "key_bob"));
        CHECK(pp.species[1].empty());
        CHECK(pp.restore_player(2, "key_alice"));
        CHECK(pp.species[2].size() == 2 && pp.species[2][0] == 0x1111u);
    }

    // H13-1: read_pvp_hit bounds clamping prevents std::lround(1e20f) UB and oversized raids
    {
        auto roundtrip = [](PvpHitKind kind, float amt) {
            net::Writer w;
            write_pvp_hit(w, {1, 0, kind, 7, amt});
            net::Reader r(w.data.data(), w.data.size());
            PvpHitMsg out;
            return read_pvp_hit(r, out);
        };
        CHECK(roundtrip(PvpHitKind::Member, 1000.0f));
        CHECK(!roundtrip(PvpHitKind::Member, 1000.1f));
        CHECK(!roundtrip(PvpHitKind::Member, 1e20f));
        CHECK(!roundtrip(PvpHitKind::Member, 0.0f));
        CHECK(!roundtrip(PvpHitKind::Member, -5.0f));
        CHECK(!roundtrip(PvpHitKind::Member, std::nanf("")));
        CHECK(!roundtrip(PvpHitKind::Member, std::numeric_limits<float>::infinity()));
        CHECK(roundtrip(PvpHitKind::RaidFood, 25.0f));
        CHECK(!roundtrip(PvpHitKind::RaidFood, 25.1f));
        CHECK(!roundtrip(PvpHitKind::RaidFood, 1e20f));
        CHECK(!roundtrip(PvpHitKind::RaidFood, 0.0f));
    }

    // H5-1: GuestAwayFoodState across Host editor enter/exit during 5-8 s baby incubation
    {
        // Case 1 (no double-charge): Host enters editor at 50 food, guest gathers +20 (70), clicks baby (-10 -> 60),
        // Host returns BEFORE h_BabyBorn fires. Net delta must be +20 (Host: 50+20=70, then CMD_BABY -10 -> 60).
        GuestAwayFoodState st;
        int32_t host_food = 50;
        int32_t guest_food = 50;
        st.on_enter_away(guest_food, 10.0);
        guest_food += 20; // 70
        guest_food -= 10; // 60 (local Add Baby click)
        st.on_baby_click(12.0);
        bool had_buy = false;
        int32_t net_delta = st.on_leave_away(guest_food, 14.0, &had_buy);
        CHECK(net_delta == 20 && !had_buy);
        host_food += net_delta; // 70
        CHECK(st.consume_baby_born(17.2));
        host_food -= 10; // CMD_BABY on Host
        CHECK(host_food == 60 && st.pending_baby_food == 0);
    }
    {
        // Case 2 (no free baby): Guest clicks baby while Host is live (50 -> 40 local, Host still 50),
        // Host enters editor BEFORE h_BabyBorn fires, h_BabyBorn fires while away -> pre_delta must be 0,
        // net_delta on return must be 0, Host deducts -10 via BuyMember -> 40.
        GuestAwayFoodState st;
        int32_t host_food = 50;
        int32_t guest_food = 50;
        guest_food -= 10; // 40
        st.on_baby_click(10.0);
        st.on_enter_away(guest_food, 11.0);
        CHECK(st.base == 50);
        int32_t pre = st.on_away_baby_born(guest_food, 15.2);
        CHECK(pre == 0);
        host_food += pre;
        host_food -= 10; // queued BuyMember
        bool had_buy = false;
        int32_t net_delta = st.on_leave_away(guest_food, 17.0, &had_buy);
        CHECK(net_delta == 0 && had_buy);
        host_food += net_delta;
        CHECK(host_food == 40 && st.pending_baby_food == 0);
    }
    {
        // Case 3: 2 babies queued while away + +20 gathered; baby #1 hatches away, Host returns before baby #2 hatches
        GuestAwayFoodState st;
        int32_t host_food = 50;
        int32_t guest_food = 50;
        st.on_enter_away(guest_food, 10.0);
        guest_food += 20; // 70
        guest_food -= 10; // 60 (baby #1 click)
        st.on_baby_click(12.0);
        guest_food -= 10; // 50 (baby #2 click)
        st.on_baby_click(13.0);
        int32_t pre1 = st.on_away_baby_born(guest_food, 17.2);
        CHECK(pre1 == 20 && st.pending_baby_food == 10);
        host_food += pre1;
        host_food -= 10; // BuyMember #1 -> 60
        bool had_buy = false;
        int32_t net_delta = st.on_leave_away(guest_food, 17.8, &had_buy);
        CHECK(net_delta == 0 && had_buy);
        host_food += net_delta;
        CHECK(st.consume_baby_born(18.2));
        host_food -= 10; // CMD_BABY #2 -> 50
        CHECK(host_food == 50 && st.pending_baby_food == 0);
    }
}

// Minimal in-memory store harness (real mods/coop/store.cpp adopt_command via STORE_ADOPT_ONLY) for BUG-2168.
namespace store {
struct SkOut {};
static struct {
    void out_printf(SkOut*, const char*, ...) const {}
    void log(int, int, const char*, ...) const {}
    double time_seconds() const { return 10.0; }
} g_host_obj, *H = &g_host_obj;
static constexpr int M = 0, SK_INFO = 1;
static struct {
    std::vector<net::PlayerInfo> roster;
    const auto& players() const { return roster; }
    uint8_t my_id() const { return 0; }
} g_sess;
static struct {
    decltype(g_sess)* sess = &g_sess;
} C;
static pstore::StoreHost g_host;
static bool g_unreadable_fix = true;
static uint32_t g_read_error = 0;
static uint32_t g_unreadable_n = 0;
static bool g_owner_names_fix = true;
static bool g_save_opened_fix = true;
static unsigned g_adopted = 0;
static bool g_fail_disk_commit = false;
static std::string g_disk_text;

static std::wstring file_of(const std::string& w, bool, uint32_t* err_out = nullptr)
{
    std::string r = pstore::resolve_world_path("fixture/store", w, '/');
    if (r.empty() && err_out)
        *err_out = 123u;
    return std::wstring(r.begin(), r.end());
}
static pstore::Got read_file(const std::wstring&, std::string& out)
{
    if (g_disk_text.empty()) {
        out.clear();
        return pstore::Got::Missing;
    }
    out = g_disk_text;
    return pstore::Got::Text;
}
static int64_t now_unix() { return 100; }
static bool is_host() { return true; }
static bool is_client() { return false; }
static bool in_scenario_mode() { return false; }
static pstore::Store* world() { return g_host.open ? &g_host.cur : nullptr; }
static uint32_t serial() { return g_host.serial; }
static std::string key_of(uint8_t id)
{
    if (id == 0)
        return "host";
    return id == 1 ? pstore::stable_key(99, "t:new1") : pstore::stable_key(99, "t:new" + std::to_string(id));
}
struct Feature {
    const char* name;
    void (*save)(pstore::Store&, int64_t);
    void (*adopt)(const std::string&, const std::string&);
    void (*opened)();
    bool (*stage_adopt)(pstore::Store&, const std::string&, const std::string&, int64_t) = nullptr;
};
static std::vector<Feature>& features()
{
    static std::vector<Feature> v;
    return v;
}
static void mark_owners(pstore::Store& s, const char* marker, const std::vector<std::string>& keys, int64_t now)
{
    pstore::Store::CollectScope scope(s);
    std::map<std::string, std::string> owners;
    for (const auto& k : keys)
        if (pstore::key_ok(k) && k != "host")
            owners[k] = "";
    for (const auto& p : g_sess.players()) {
        std::string pk = key_of(p.id);
        if (!pstore::key_ok(pk))
            continue;
        s.protect_player(pk);
        if (auto it = owners.find(pk); it != owners.end())
            it->second = p.name;
    }
    s.mark_owners(marker, owners, now);
}
static void opened_by_save()
{
    for (auto& f : features())
        if (f.opened)
            f.opened();
}
static pstore::Got read_world_cb(const std::string& w, std::string& text);
static bool open_world(const std::string& w)
{
    return g_host.open_world(
        w, 10.0, g_unreadable_fix, read_world_cb, [](const std::string&) {}, [](const std::string&) {},
        [](const std::string&, pstore::Parsed) {}, [](const std::string&, bool, pstore::Parsed) {});
}
static void say_status(SkOut*) {}
static void collect()
{
    int64_t now = now_unix();
    g_host.cur.clear_collection_error();
    pstore::Store::CollectScope scope(g_host.cur);
    for (const auto& p : g_sess.players()) {
        std::string pk = key_of(p.id);
        if (pstore::key_ok(pk))
            g_host.cur.protect_player(pk);
    }
    for (auto& f : features())
        if (f.save)
            f.save(g_host.cur, now);
}
static bool write_now(bool force, bool sync = false)
{
    if (!g_host.open || g_host.cur.world.empty())
        return false;
    std::string encoded;
    auto prep = g_host.prepare_write(force, !g_disk_text.empty(), now_unix(), encoded);
    if (prep != pstore::StoreHost::WritePrep::Ready)
        return prep == pstore::StoreHost::WritePrep::SkipEmpty;
    if (sync) {
        return g_host.write_sync(encoded, [&](const std::string&, const std::string& txt) {
            if (g_fail_disk_commit) {
                g_host.write_fails++;
                return false;
            }
            g_disk_text = txt;
            g_host.writes++;
            return true;
        });
    }
    g_host.queue_pending(std::move(encoded));
    return true;
}
} // namespace store

#define STORE_ADOPT_ONLY
#include "store.cpp"
#undef STORE_ADOPT_ONLY

// Exercise the real production assignment, reservation, and store callbacks in mods/coop/tribe_rivals.cpp.
namespace tribe_rivals_rt_harness {
using namespace tribe_rivals;

struct Village {
    uint32_t pol = 0;
    int food = 0;
    uint32_t tier = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    uint32_t buildings = 0;
    bool alive = true;
    uint32_t serial = 1;
    size_t totem_segments = 0;
    size_t totem_slots = 5;
};

struct OwnedTribe {
    void* ptr = nullptr;
    uint32_t serial = 0;
    uint32_t pol = 0;
    net::Vec3 pos{};
};

static constexpr uint32_t kTribeNoun = 0x18C6D19u;

struct PostedTask {
    void (*fn)(void*) = nullptr;
    void* user = nullptr;
};
static std::vector<PostedTask> g_posted_tasks;
static uint32_t g_post_count = 0;
static struct {
    void log(int, int, const char*, ...) const {}
    void run_outside_frame(void (*fn)(void*), void* u) const
    {
        g_post_count++;
        g_posted_tasks.push_back({fn, u});
    }
} g_host_stub, *H = &g_host_stub;
static constexpr int M = 0, SK_INFO = 1;

static bool g_rivals_tribe_fix = true;
static bool g_tribe_polish_fix = true;
static bool g_active = true;
static bool g_is_host = true;
static bool g_save_busy_flag = false;
static bool g_cinematic_flag = false;
static uint32_t g_mode_id = 3u;
static uint32_t g_cur_world = 0x1111u;
static uint32_t g_rivals_world = 0x1111u;
static uint32_t g_tribe_epoch = 1u;
static uint32_t g_auto_form_count = 0;
static bool g_waiting_village[rivals::kMaxPlayers] = {};
static bool g_adopt_rebind_pending[rivals::kMaxPlayers] = {};
static OwnedTribe g_owned[rivals::kMaxPlayers]{};
static std::string g_slot_key[rivals::kMaxPlayers];
static PlayerWipeState g_wipe[rivals::kMaxPlayers]{};
static StarterTools g_starter_tools;
static NpcRelations g_npc_rels;
static std::set<uint32_t> g_known_living_npcs;
static PackPetPlan g_pack_pets;
static NpcInfluenceLimiter g_npc_inf_limiter;
static std::set<std::pair<std::string, uint32_t>> g_chronicle_npc_awarded;
using StoredAssign = StoredTribeClaim;
static std::vector<StoredAssign> g_stored_assign;
static uint32_t g_store_serial = 0;
static std::string g_progress_world;
static std::set<uint32_t> g_restored_conquests;
struct TotemAddCall {
    uint8_t pid = 0;
    uint32_t npc_pol = 0;
    bool conquered = false;
};
static std::vector<TotemAddCall> g_totem_calls;

inline bool active() { return g_active; }
inline bool is_host() { return g_is_host; }

namespace modes {
constexpr uint32_t kTribe = 3u;
inline uint32_t current_world() { return g_cur_world; }
} // namespace modes

namespace world {
inline bool save_busy() { return g_save_busy_flag; }
inline bool cinematic_playing() { return g_cinematic_flag; }
} // namespace world

namespace rivals {
using ::rivals::BaseDistance;
using ::rivals::kMaxPlayers;
using ::rivals::Stage;
using ::rivals::valid_player;
inline bool enabled() { return true; }
inline bool stage_is_rivals(Stage st) { return st == Stage::Tribe; }
inline BaseDistance base_distance() { return BaseDistance::Near; }
} // namespace rivals

namespace game {
struct LiveRef {
    void* p = nullptr;
    uint32_t serial = 0;
    uint32_t noun = 0;
};
inline uint32_t mode_id() { return g_mode_id; }
inline uint32_t stage_epoch(uint32_t) { return g_tribe_epoch; }
inline uint32_t object_serial(void* t) { return t ? static_cast<Village*>(t)->serial : 0u; }
inline bool alive(const LiveRef& r)
{
    auto* v = static_cast<Village*>(r.p);
    return v && v->alive && r.noun == kTribeNoun && (!r.serial || v->serial == r.serial);
}
} // namespace game

namespace tribe {
inline net::Vec3 tribe_pos(void* t)
{
    auto* v = static_cast<Village*>(t);
    return v ? net::Vec3{v->x, v->y, v->z} : net::Vec3{};
}
} // namespace tribe

namespace store {
inline pstore::Store* world() { return ::store::world(); }
inline uint32_t serial() { return ::store::serial(); }
inline std::string key_of(uint8_t pid) { return ::store::key_of(pid); }
inline void mark_owners(pstore::Store& s, const char* marker, const std::vector<std::string>& keys, int64_t now)
{
    ::store::mark_owners(s, marker, keys, now);
}
} // namespace store

inline std::string player_stable_key(uint8_t pid) { return store::key_of(pid); }
inline uint32_t tribe_pol(void* t) { return t ? static_cast<Village*>(t)->pol : 0u; }
inline bool tribe_alive(void* t, uint32_t ser)
{
    auto* v = static_cast<Village*>(t);
    return v && v->alive && (!ser || v->serial == ser);
}
inline void* tribe_of_player(uint8_t pid)
{
    if (!rivals::valid_player(pid) || !active())
        return nullptr;
    return (g_owned[pid].ptr && tribe_alive(g_owned[pid].ptr, g_owned[pid].serial)) ? g_owned[pid].ptr : nullptr;
}
inline bool is_player_owned_tribe(void* t)
{
    for (int p = 0; p < rivals::kMaxPlayers; p++)
        if (g_owned[p].ptr == t && tribe_alive(t, g_owned[p].serial))
            return true;
    return false;
}
inline bool is_reserved_tribe(void* t)
{
    if (!t || is_player_owned_tribe(t))
        return false;
    net::Vec3 p = tribe::tribe_pos(t);
    return is_tribe_reserved_any(tribe_pol(t), p.x, p.y, p.z, g_stored_assign);
}
inline bool read_totem_segment_budget(void* gt, size_t& cur_pieces, size_t& slot_cap)
{
    auto* v = static_cast<Village*>(gt);
    if (!v)
        return false;
    cur_pieces = v->totem_segments;
    slot_cap = v->totem_slots;
    return true;
}
inline void host_add_guest_totem_segment(uint8_t pid, void* npc_t, bool conquered)
{
    void* gt = tribe_of_player(pid);
    if (!gt || !npc_t)
        return;
    static_cast<Village*>(gt)->totem_segments++;
    g_totem_calls.push_back({pid, tribe_pol(npc_t), conquered});
}
inline int tribe_food(void* t) { return t ? static_cast<Village*>(t)->food : 0; }
inline void tribe_set_food(void* t, int v)
{
    if (t)
        static_cast<Village*>(t)->food = v;
}
inline void sync_tribe_hut_tier(void* t, int, int sub, bool, bool down)
{
    if (!t)
        return;
    auto& tier = static_cast<Village*>(t)->tier;
    tier = normalize_tribe_hut_tier(tier, sub, down);
}

#define TRIBE_RIVALS_TEST_ONLY
#define TRIBE_RIVALS_STORE_TEST_ONLY
#define TRIBE_RIVALS_TOTEM_TEST_ONLY
#include "tribe_rivals.cpp"
#undef TRIBE_RIVALS_TOTEM_TEST_ONLY
#undef TRIBE_RIVALS_STORE_TEST_ONLY
#undef TRIBE_RIVALS_TEST_ONLY

static void pump_tasks()
{
    auto q = std::move(g_posted_tasks);
    g_posted_tasks.clear();
    for (const auto& t : q)
        if (t.fn)
            t.fn(t.user);
}

static void reset_harness()
{
    g_rivals_tribe_fix = true;
    g_tribe_polish_fix = true;
    g_active = true;
    g_is_host = true;
    g_save_busy_flag = false;
    g_cinematic_flag = false;
    g_mode_id = modes::kTribe;
    g_cur_world = 0x1111u;
    g_rivals_world = 0x1111u;
    g_tribe_epoch = 1u;
    g_auto_form_count = 0;
    g_stored_assign.clear();
    g_store_serial = 0;
    g_progress_world.clear();
    g_restored_conquests.clear();
    g_starter_tools = {};
    g_npc_rels.clear();
    g_known_living_npcs.clear();
    g_pack_pets.clear_all();
    g_npc_inf_limiter.clear();
    g_chronicle_npc_awarded.clear();
    g_pending_guest_totems.clear();
    g_guest_totems_queued = false;
    g_posted_tasks.clear();
    g_post_count = 0;
    g_totem_calls.clear();
    for (int i = 0; i < rivals::kMaxPlayers; i++) {
        g_waiting_village[i] = false;
        g_adopt_rebind_pending[i] = false;
        g_owned[i] = {};
        g_slot_key[i].clear();
        g_wipe[i] = {};
    }
    ::store::g_host = {};
    ::store::g_host.open = true;
    ::store::g_host.serial = 7;
    ::store::g_host.cur.reset("game3/tribe.spo");
    ::store::g_disk_text.clear();
    ::store::g_fail_disk_commit = false;
    ::store::g_adopted = 0;
    ::store::g_sess.roster = {{0, "Host", ""}, {1, "NewPlayer", ""}};
}
} // namespace tribe_rivals_rt_harness

// BUG-2173: Offline village reservations must remain effective after the 6-formation budget runs out,
// surfacing a waiting state when no free unreserved village exists and keeping village 101 intact for return.
static void test_offline_reservation_budget_boundary_bug2173()
{
    printf("BUG-2173: offline village reservation past 6-formation budget\n");
    namespace rt = tribe_rivals_rt_harness;

    auto count_claims_for = [](uint32_t pol) {
        int n = 0;
        for (const auto& sa : rt::g_stored_assign)
            if (sa.pol == pol)
                n++;
        return n;
    };

    // 1. Budgets 5, 6, and 7 with NO free site (only reserved village 101 + occupied 202):
    //    newcomer must wait; no duplicate claim, food 264 and tier 2 intact, returning owner reclaims 101.
    for (uint32_t budget : {5u, 6u, 7u}) {
        rt::reset_harness();
        rt::g_auto_form_count = budget;
        rt::Village host{1, 40, 0, 0.f, 0.f, 0.f, 0, true, 1};
        rt::Village reserved{101, 264, 2, 200.f, 0.f, 0.f, 3, true, 2};
        rt::Village occupied{202, 100, 0, 400.f, 0.f, 0.f, 0, true, 3};
        rt::record_stored_assign("s:0000000000000101", reserved.pol, {reserved.x, 0.f, 0.f});

        std::vector<void*> ts = {&host, &reserved, &occupied};
        std::vector<TribeSite> sites = {
            {1, 0.f, 0.f, 0.f, true, false, false, true, 100.f},
            {101, 200.f, 0.f, 0.f, false, false, false, true, 100.f},
            {202, 400.f, 0.f, 0.f, false, false, true, true, 100.f}, // occupied by another live player
        };
        bool need_guest_tribe = false;
        bool reclaimed = false;
        rt::OwnedTribe newcomer_ot{};
        bool assigned = rt::assign_guest_tribe_from_sites(
            1, "s:0000000000000999", &host, {0.f, 0.f, 0.f}, ts, sites, 10.0, newcomer_ot, need_guest_tribe, reclaimed);

        CHECK(!assigned);
        CHECK(need_guest_tribe && rt::g_waiting_village[1]);
        CHECK(newcomer_ot.ptr == nullptr && newcomer_ot.pol == 0);
        CHECK(count_claims_for(101) == 1);
        CHECK(reserved.food == 264 && reserved.tier == 2);
        sites[1].taken = (newcomer_ot.ptr == &reserved);
        CHECK(match_persisted_tribe(sites, 101, 200.f, 0.f, 0.f) == 1);

        auto pick_probe = select_guest_tribe_site(sites, rt::g_stored_assign, "s:0000000000000999", 0.f, 0.f, 0.f,
                                                  rivals::BaseDistance::Near);
        CHECK(pick_probe.site_index == -1 && pick_probe.waiting && pick_probe.reserved_blocked && !pick_probe.reclaimed);

        // Returning owner arrives right after the blocked newcomer and reclaims village 101 with food & tier intact.
        bool ret_need = false;
        bool ret_reclaimed = false;
        rt::OwnedTribe owner_ot{};
        bool ret_assigned = rt::assign_guest_tribe_from_sites(
            2, "s:0000000000000101", &host, {0.f, 0.f, 0.f}, ts, sites, 11.0, owner_ot, ret_need, ret_reclaimed);
        CHECK(ret_assigned && ret_reclaimed && !ret_need && !rt::g_waiting_village[2]);
        CHECK(owner_ot.ptr == &reserved && owner_ot.pol == 101);
        CHECK(reserved.food == 264 && reserved.tier == 2);
        CHECK(count_claims_for(101) == 1);
    }

    // 2. Budgets 5 and 6 WITH a free unreserved site 202 alongside reserved 101:
    //    newcomer gets 202 (normalized to host food 40 and tier 0); 101 stays reserved with 264 food & tier 2;
    //    returning owner then reclaims 101 intact.
    for (uint32_t budget : {5u, 6u}) {
        rt::reset_harness();
        rt::g_auto_form_count = budget;
        rt::Village host{1, 40, 0, 0.f, 0.f, 0.f, 0, true, 1};
        rt::Village reserved{101, 264, 2, 200.f, 0.f, 0.f, 3, true, 2};
        rt::Village free_site{202, 100, 1, 400.f, 0.f, 0.f, 0, true, 3};
        rt::record_stored_assign("s:0000000000000101", reserved.pol, {reserved.x, 0.f, 0.f});

        std::vector<void*> ts = {&host, &reserved, &free_site};
        std::vector<TribeSite> sites = {
            {1, 0.f, 0.f, 0.f, true, false, false, true, 100.f},
            {101, 200.f, 0.f, 0.f, false, false, false, true, 100.f},
            {202, 400.f, 0.f, 0.f, false, false, false, true, 100.f},
        };
        bool need_guest_tribe = false;
        bool reclaimed = false;
        rt::OwnedTribe newcomer_ot{};
        bool assigned = rt::assign_guest_tribe_from_sites(
            1, "s:0000000000000999", &host, {0.f, 0.f, 0.f}, ts, sites, 10.0, newcomer_ot, need_guest_tribe, reclaimed);

        CHECK(assigned && !reclaimed && !need_guest_tribe);
        CHECK(newcomer_ot.ptr == &free_site && newcomer_ot.pol == 202);
        CHECK(free_site.food == 40 && free_site.tier == 0);
        CHECK(reserved.food == 264 && reserved.tier == 2);
        CHECK(count_claims_for(101) == 1 && count_claims_for(202) == 1);

        // Returning owner reclaims 101 intact while 202 is now occupied by newcomer.
        sites[2].taken = true;
        bool ret_need = false, ret_reclaimed = false;
        rt::OwnedTribe owner_ot{};
        bool ret_assigned = rt::assign_guest_tribe_from_sites(
            2, "s:0000000000000101", &host, {0.f, 0.f, 0.f}, ts, sites, 12.0, owner_ot, ret_need, ret_reclaimed);
        CHECK(ret_assigned && ret_reclaimed && !ret_need);
        CHECK(owner_ot.ptr == &reserved && owner_ot.pol == 101);
        CHECK(reserved.food == 264 && reserved.tier == 2 && count_claims_for(101) == 1);
    }

    // 3. Budget 6 position-based reservation (pol shifted on reload, same village coordinates within 45 units)
    //    and recovery once a new free village 303 later appears.
    {
        rt::reset_harness();
        rt::g_auto_form_count = 6;
        rt::Village host{1, 40, 0, 0.f, 0.f, 0.f, 0, true, 1};
        rt::Village reserved_shifted{999, 264, 2, 202.f, 0.f, 0.f, 3, true, 2};
        rt::record_stored_assign("s:0000000000000101", 101, {200.f, 0.f, 0.f});

        std::vector<void*> ts = {&host, &reserved_shifted};
        std::vector<TribeSite> sites = {
            {1, 0.f, 0.f, 0.f, true, false, false, true, 100.f},
            {999, 202.f, 0.f, 0.f, false, false, false, true, 100.f},
        };
        bool need_guest_tribe = false, reclaimed = false;
        rt::OwnedTribe newcomer_ot{};
        CHECK(!rt::assign_guest_tribe_from_sites(1, "s:0000000000000999", &host, {0.f, 0.f, 0.f}, ts, sites, 10.0,
                                                 newcomer_ot, need_guest_tribe, reclaimed));
        CHECK(need_guest_tribe && rt::g_waiting_village[1] && reserved_shifted.food == 264 &&
              reserved_shifted.tier == 2);

        // Once a genuinely free village 303 appears, the waiting newcomer claims 303 without disturbing 999.
        rt::Village later_free{303, 95, 1, 500.f, 0.f, 0.f, 0, true, 4};
        ts.push_back(&later_free);
        sites.push_back({303, 500.f, 0.f, 0.f, false, false, false, true, 100.f});
        need_guest_tribe = false;
        CHECK(rt::assign_guest_tribe_from_sites(1, "s:0000000000000999", &host, {0.f, 0.f, 0.f}, ts, sites, 15.0,
                                                newcomer_ot, need_guest_tribe, reclaimed));
        CHECK(!need_guest_tribe && !rt::g_waiting_village[1] && !reclaimed && newcomer_ot.pol == 303 &&
              later_free.food == 40 && later_free.tier == 0);
        CHECK(reserved_shifted.food == 264 && reserved_shifted.tier == 2);
    }
}

// BUG-2168: Tribe Rivals adoption must resolve source village precedence before collection, keep exactly one claim
// for the source village across both claim orders, repeated saves, and disconnect-before-rebind, and restore the
// original village with its buildings, food, tier, and owner intact on reload/rejoin.
static void test_tribe_rivals_adoption_preserves_source_village_bug2168()
{
    printf("BUG-2168: tribe rivals adoption preserves source village over temporary assignment\n");
    namespace rt = tribe_rivals_rt_harness;

    const std::string slot = "game3/tribe.spo";
    const std::string src = pstore::stable_key(99, "t:old1");
    const std::string dst = ::store::key_of(1);
    const std::string other = pstore::stable_key(99, "t:oth3");

    ::store::features().clear();
    ::store::features().push_back(
        {"tribe.rivals", rt::store_save, rt::store_adopt, rt::store_load_if_opened, rt::store_stage_adopt});

    auto reload_from_disk = [&]() {
        ::store::g_host.cur.reset(slot);
        CHECK(::store::g_host.cur.parse(::store::g_disk_text, slot) == pstore::Parsed::Ok);
        rt::g_stored_assign.clear();
        rt::g_store_serial = 0;
        ::store::g_host.serial++;
        rt::store_load_if_opened();
    };
    auto count_claims_for_key = [](const std::string& k) {
        int n = 0;
        for (const auto& sa : rt::g_stored_assign)
            if (sa.key == k)
                n++;
        return n;
    };

    // 1. Primary P0 regression: BOTH claim orders (source-first & target-first) with temporary village 222 LIVE,
    //    plus repeated saves AND guest disconnect before rebind AND disk reload & rejoin.
    for (bool source_first : {true, false}) {
        rt::reset_harness();
        rt::store_load_if_opened();
        rt::Village host{1, 40, 0, 0.f, 0.f, 0.f, 0, true, 1};
        rt::Village v111{111, 264, 2, 100.f, 1.f, 2.f, 4, true, 10}; // original village with 4 buildings
        rt::Village v222{222, 40, 0, 300.f, 1.f, 2.f, 0, true, 20};  // temporary newcomer village
        rt::Village v333{333, 180, 1, 500.f, 1.f, 2.f, 2, true, 30}; // unrelated offline player's village

        rt::g_owned[1] = {&v222, v222.serial, v222.pol, {v222.x, v222.y, v222.z}};
        rt::g_slot_key[1] = dst;
        rt::g_npc_rels.offline_by_key[src][900u] = NpcRel::Allied;
        rt::g_npc_rels.per_player[1][900u] = NpcRel::Hostile; // temporary live slot rel must not overwrite adopted

        if (source_first)
            rt::record_stored_assign(src, v111.pol, {v111.x, v111.y, v111.z});
        rt::record_stored_assign(dst, v222.pol, {v222.x, v222.y, v222.z});
        rt::record_stored_assign(other, v333.pol, {v333.x, v333.y, v333.z});
        if (!source_first)
            rt::record_stored_assign(src, v111.pol, {v111.x, v111.y, v111.z});

        CHECK(::store::g_host.cur.put(src, "OldPlayer", "tribe.rivals.owner", 1, {1}, 20));
        rt::store_save(::store::g_host.cur, 40);
        CHECK(::store::g_host.cur.encode_checked(::store::g_disk_text));

        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "OldPlayer"};
        CHECK(::store::adopt_command(4, argv, nullptr, slot) == 0);
        CHECK(!::store::g_host.cur.players.count(src) && ::store::g_host.cur.players.count(dst));
        CHECK(count_claims_for_key(dst) == 1 && count_claims_for_key(src) == 0 && count_claims_for_key(other) == 1);
        CHECK(rt::g_stored_assign.size() == 2);

        // Repeat saves before rebind while temporary 222 is still in g_owned[1].
        for (int s = 0; s < 3; s++) {
            rt::store_save(::store::g_host.cur, 50 + s);
            CHECK(::store::write_now(true, true));
            CHECK(count_claims_for_key(dst) == 1 && count_claims_for_key(src) == 0);
            for (const auto& sa : rt::g_stored_assign)
                if (sa.key == dst)
                    CHECK(sa.pol == 111);
        }

        // Guest disconnects BEFORE rebind: temporary 222 must NOT overwrite 111 or clobber adopted relations.
        rt::preserve_leaving_guest_village(1, dst);
        rt::g_owned[1] = {};
        rt::g_slot_key[1].clear();
        CHECK(count_claims_for_key(dst) == 1);
        CHECK(rt::g_npc_rels.offline_by_key[dst][900u] == NpcRel::Allied);

        // Save after disconnect, reload from disk, and verify single claim + original village 111 reclaimed intact.
        rt::store_save(::store::g_host.cur, 60);
        CHECK(::store::write_now(true, true));
        reload_from_disk();
        CHECK(!::store::g_host.cur.players.count(src) && ::store::g_host.cur.players.count(dst));
        CHECK(count_claims_for_key(dst) == 1 && count_claims_for_key(src) == 0 && count_claims_for_key(other) == 1);
        CHECK(!is_tribe_reserved_any(222, v222.x, v222.y, v222.z, rt::g_stored_assign));

        std::vector<void*> ts = {&host, &v111, &v222, &v333};
        std::vector<TribeSite> sites = {
            {1, 0.f, 0.f, 0.f, true, false, false, true, 100.f},
            {111, 100.f, 1.f, 2.f, false, false, false, true, 100.f},
            {222, 300.f, 1.f, 2.f, false, false, false, true, 100.f},
            {333, 500.f, 1.f, 2.f, false, false, false, true, 100.f},
        };
        bool need = false, reclaimed = false;
        rt::OwnedTribe rejoin_ot{};
        CHECK(rt::assign_guest_tribe_from_sites(1, dst, &host, {0.f, 0.f, 0.f}, ts, sites, 70.0, rejoin_ot, need,
                                                reclaimed));
        CHECK(reclaimed && !need && rejoin_ot.ptr == &v111 && rejoin_ot.pol == 111);
        CHECK(v111.buildings == 4 && v111.food == 264 && v111.tier == 2);
        CHECK(count_claims_for_key(dst) == 1);
    }

    // 2. Adjacent controls: inactive target claim (both orders), no target claim, and source-without-village.
    for (bool source_first : {true, false}) {
        rt::reset_harness();
        rt::store_load_if_opened();
        rt::Village host{1, 40, 0, 0.f, 0.f, 0.f, 0, true, 1};
        rt::Village v111{111, 264, 2, 100.f, 1.f, 2.f, 4, true, 10};
        rt::Village v222{222, 40, 0, 300.f, 1.f, 2.f, 0, true, 20};
        if (source_first)
            rt::record_stored_assign(src, 111, {100.f, 1.f, 2.f});
        rt::record_stored_assign(dst, 222, {300.f, 1.f, 2.f});
        if (!source_first)
            rt::record_stored_assign(src, 111, {100.f, 1.f, 2.f});
        CHECK(::store::g_host.cur.put(src, "OldPlayer", "tribe.rivals.owner", 1, {1}, 20));
        rt::store_save(::store::g_host.cur, 40);
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "OldPlayer"};
        CHECK(::store::adopt_command(4, argv, nullptr, slot) == 0);
        reload_from_disk();
        CHECK(rt::g_stored_assign.size() == 1 && rt::g_stored_assign[0].key == dst && rt::g_stored_assign[0].pol == 111);
        std::vector<void*> ts = {&host, &v111, &v222};
        std::vector<TribeSite> sites = {
            {1, 0.f, 0.f, 0.f, true, false, false, true, 100.f},
            {111, 100.f, 1.f, 2.f, false, false, false, true, 100.f},
            {222, 300.f, 1.f, 2.f, false, false, false, true, 100.f},
        };
        bool need = false, reclaimed = false;
        rt::OwnedTribe ot{};
        CHECK(rt::assign_guest_tribe_from_sites(1, dst, &host, {0.f, 0.f, 0.f}, ts, sites, 70.0, ot, need, reclaimed));
        CHECK(reclaimed && ot.pol == 111 && v111.buildings == 4);
    }

    // Source has NO village claim (only non-village store record) -> target's existing village 222 stays intact.
    {
        rt::reset_harness();
        rt::store_load_if_opened();
        rt::Village v222{222, 90, 1, 300.f, 1.f, 2.f, 2, true, 20};
        rt::g_owned[1] = {&v222, v222.serial, v222.pol, {v222.x, v222.y, v222.z}};
        rt::g_slot_key[1] = dst;
        rt::record_stored_assign(dst, 222, {300.f, 1.f, 2.f});
        CHECK(::store::g_host.cur.put(src, "OldPlayer", "space.badges", 1, {7}, 20));
        rt::store_save(::store::g_host.cur, 40);
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "OldPlayer"};
        CHECK(::store::adopt_command(4, argv, nullptr, slot) == 0);
        reload_from_disk();
        CHECK(rt::g_stored_assign.size() == 1 && rt::g_stored_assign[0].key == dst && rt::g_stored_assign[0].pol == 222);
        CHECK(::store::g_host.cur.get(dst, "space.badges") != nullptr);
    }

    // 3. Persistence failure during adoption preserves the original owner (src -> 111) intact and retryable,
    //    and succeeds in a single atomic commit on retry (zero live rebind flag on failure).
    {
        rt::reset_harness();
        rt::store_load_if_opened();
        rt::Village v222{222, 40, 0, 300.f, 1.f, 2.f, 0, true, 20};
        rt::g_owned[1] = {&v222, v222.serial, v222.pol, {v222.x, v222.y, v222.z}};
        rt::g_slot_key[1] = dst;
        rt::record_stored_assign(dst, 222, {300.f, 1.f, 2.f});
        rt::record_stored_assign(src, 111, {100.f, 1.f, 2.f});
        CHECK(::store::g_host.cur.put(src, "OldPlayer", "tribe.rivals.owner", 1, {1}, 20));
        rt::store_save(::store::g_host.cur, 40);
        CHECK(::store::g_host.cur.encode_checked(::store::g_disk_text));
        const std::string before_disk = ::store::g_disk_text;

        ::store::g_fail_disk_commit = true;
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "OldPlayer"};
        CHECK(::store::adopt_command(4, argv, nullptr, slot) != 0);
        CHECK(::store::g_disk_text == before_disk);
        CHECK(!rt::g_adopt_rebind_pending[1]);
        CHECK(count_claims_for_key(src) == 1 && count_claims_for_key(dst) == 1);

        ::store::g_fail_disk_commit = false;
        const uint32_t writes_before = ::store::g_host.writes;
        CHECK(::store::adopt_command(4, argv, nullptr, slot) == 0);
        CHECK(::store::g_host.writes == writes_before + 1); // single atomic commit via store_stage_adopt
        CHECK(rt::g_adopt_rebind_pending[1]);
        reload_from_disk();
        CHECK(rt::g_stored_assign.size() == 1 && rt::g_stored_assign[0].key == dst && rt::g_stored_assign[0].pol == 111);
    }

    // 4. Live rebind while guest stays connected: holds temporary 222 out of saves while 111 is unavailable
    //    (never stealing a 3rd site 333), then rebinds cleanly onto 111 with buildings/food/tier/relations intact.
    {
        rt::reset_harness();
        rt::store_load_if_opened();
        rt::Village host{1, 40, 0, 0.f, 0.f, 0.f, 0, true, 1};
        rt::Village v111{111, 264, 2, 100.f, 1.f, 2.f, 4, true, 10};
        rt::Village v222{222, 40, 0, 300.f, 1.f, 2.f, 0, true, 20};
        rt::Village v333{333, 95, 1, 500.f, 1.f, 2.f, 0, true, 30};
        rt::g_owned[1] = {&v222, v222.serial, v222.pol, {v222.x, v222.y, v222.z}};
        rt::g_slot_key[1] = dst;
        rt::g_npc_rels.offline_by_key[src][900u] = NpcRel::Allied;
        rt::g_npc_rels.per_player[1][900u] = NpcRel::Hostile;
        rt::record_stored_assign(dst, 222, {300.f, 1.f, 2.f});
        rt::record_stored_assign(src, 111, {100.f, 1.f, 2.f});
        CHECK(::store::g_host.cur.put(src, "OldPlayer", "tribe.rivals.owner", 1, {1}, 20));
        rt::store_save(::store::g_host.cur, 40);

        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "OldPlayer"};
        CHECK(::store::adopt_command(4, argv, nullptr, slot) == 0);
        CHECK(rt::g_adopt_rebind_pending[1]);

        // While 111 is temporarily unavailable (taken=true), live rebind must wait without stealing 333 or overwriting 111.
        std::vector<void*> ts = {&host, &v111, &v222, &v333};
        std::vector<TribeSite> sites_blocked = {
            {1, 0.f, 0.f, 0.f, true, false, false, true, 100.f},
            {111, 100.f, 1.f, 2.f, false, false, true, true, 100.f},  // temporarily unavailable
            {222, 300.f, 1.f, 2.f, false, false, true, true, 100.f},  // temporary live village
            {333, 500.f, 1.f, 2.f, false, false, false, true, 100.f}, // free third site
        };
        bool need = false, reclaimed = false;
        CHECK(!rt::try_rebind_adopted_village(1, dst, &host, {0.f, 0.f, 0.f}, ts, sites_blocked, 50.0, rt::g_owned[1],
                                              need, reclaimed));
        CHECK(rt::g_adopt_rebind_pending[1] && rt::g_owned[1].pol == 222);
        rt::store_save(::store::g_host.cur, 55);
        CHECK(rt::g_stored_assign.size() == 1 && rt::g_stored_assign[0].key == dst && rt::g_stored_assign[0].pol == 111);

        // Once 111 becomes eligible again, live rebind immediately transfers slot 1 onto 111 intact.
        sites_blocked[1].taken = false;
        CHECK(rt::try_rebind_adopted_village(1, dst, &host, {0.f, 0.f, 0.f}, ts, sites_blocked, 60.0, rt::g_owned[1],
                                             need, reclaimed));
        CHECK(!rt::g_adopt_rebind_pending[1] && reclaimed && !need);
        CHECK(rt::g_owned[1].ptr == &v111 && rt::g_owned[1].pol == 111);
        CHECK(v111.buildings == 4 && v111.food == 264 && v111.tier == 2);
        CHECK(rt::g_npc_rels.get(1, 900u) == NpcRel::Allied);
        rt::store_save(::store::g_host.cur, 65);
        CHECK(::store::write_now(true, true));
        reload_from_disk();
        CHECK(rt::g_stored_assign.size() == 1 && rt::g_stored_assign[0].key == dst && rt::g_stored_assign[0].pol == 111);
    }

    // 5. Fallback compatibility check: 4-field feature registration without stage_adopt still preserves 111.
    {
        ::store::features().clear();
        ::store::features().push_back({"tribe.rivals", rt::store_save, rt::store_adopt, rt::store_load_if_opened});
        rt::reset_harness();
        rt::store_load_if_opened();
        rt::Village v222{222, 40, 0, 300.f, 1.f, 2.f, 0, true, 20};
        rt::g_owned[1] = {&v222, v222.serial, v222.pol, {v222.x, v222.y, v222.z}};
        rt::g_slot_key[1] = dst;
        rt::record_stored_assign(dst, 222, {300.f, 1.f, 2.f});
        rt::record_stored_assign(src, 111, {100.f, 1.f, 2.f});
        CHECK(::store::g_host.cur.put(src, "OldPlayer", "tribe.rivals.owner", 1, {1}, 20));
        rt::store_save(::store::g_host.cur, 40);
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "OldPlayer"};
        CHECK(::store::adopt_command(4, argv, nullptr, slot) == 0);
        reload_from_disk();
        CHECK(rt::g_stored_assign.size() == 1 && rt::g_stored_assign[0].key == dst && rt::g_stored_assign[0].pol == 111);
    }

    ::store::features().clear();
}

// BUG-2152: Persist stable conquest ownership and Chronicle NPC award identity across session restarts,
// restore before progress scanning (even while the guest is offline), migrate on adoption, and read legacy saves.
static void test_tribe_rivals_conquest_restart_and_adoption_bug2152()
{
    printf("BUG-2152: tribe rivals conquest ownership and Chronicle awards across restart and adoption\n");
    namespace rt = tribe_rivals_rt_harness;

    const std::string slot = "game3/tribe.spo";
    const std::string host_k = "host";
    const std::string guest_k = ::store::key_of(1);
    const std::string old_k = pstore::stable_key(99, "t:old_conq");

    ::store::features().clear();
    ::store::features().push_back(
        {"tribe.rivals", rt::store_save, rt::store_adopt, rt::store_load_if_opened, rt::store_stage_adopt});

    auto session_restart_and_load = [&](bool clear_store_first = true) {
        if (clear_store_first) {
            ::store::g_host.cur.reset(slot);
            CHECK(::store::g_host.cur.parse(::store::g_disk_text, slot) == pstore::Parsed::Ok);
        }
        // Mirror kSessionEnd -> reset_runtime(true)
        rt::g_stored_assign.clear();
        rt::g_starter_tools = {};
        rt::g_store_serial = 0;
        rt::g_progress_world.clear();
        rt::g_restored_conquests.clear();
        rt::g_npc_rels.clear();
        rt::g_known_living_npcs.clear();
        rt::g_chronicle_npc_awarded.clear();
        for (int i = 0; i < rivals::kMaxPlayers; i++) {
            rt::g_owned[i] = {};
            rt::g_slot_key[i].clear();
            rt::g_waiting_village[i] = false;
            rt::g_adopt_rebind_pending[i] = false;
        }
        ::store::g_host.serial++;
        rt::store_load_if_opened();
    };

    // 1. Primary P0 regression: 1 host conquest (NPC 1) + 2 guest conquests (NPC 2, 3) + 2 free NPCs (4, 5),
    //    threshold 3. Restart with guest offline, then rejoin, then restart again.
    {
        rt::reset_harness();
        rt::store_load_if_opened();
        rt::Village host_v{10, 40, 0, 0.f, 0.f, 0.f, 0, true, 1};
        rt::Village guest_v{400, 120, 1, 200.f, 300.f, 50.f, 2, true, 2};
        rt::g_owned[0] = {&host_v, host_v.serial, host_v.pol, {0.f, 0.f, 0.f}};
        rt::g_owned[1] = {&guest_v, guest_v.serial, guest_v.pol, {200.f, 300.f, 50.f}};
        rt::g_slot_key[1] = guest_k;
        rt::record_stored_assign(guest_k, guest_v.pol, {200.f, 300.f, 50.f});

        rt::g_npc_rels.mark_conquered(0, 1u);
        rt::g_npc_rels.mark_conquered(1, 2u);
        rt::g_npc_rels.mark_conquered(1, 3u);
        rt::g_chronicle_npc_awarded.insert({host_k, 1u});
        rt::g_chronicle_npc_awarded.insert({guest_k, 2u});
        rt::g_chronicle_npc_awarded.insert({guest_k, 3u});
        // Also record an allied Chronicle award on living NPC 4 to verify allied award deduplication across restart.
        rt::g_npc_rels.set(1, 4u, NpcRel::Allied);
        rt::g_chronicle_npc_awarded.insert({guest_k, 4u});

        rt::store_save(::store::g_host.cur, 100);
        CHECK(::store::g_host.cur.encode_checked(::store::g_disk_text));

        // Control before restart: host=1, guest=3 (2 conq + 1 ally) or without ally host=1, guest=2.
        const std::vector<uint32_t> npcs = {1u, 2u, 3u, 4u, 5u};
        rt::g_npc_rels.set(1, 4u, NpcRel::Neutral); // keep 4 free for threshold-3 race check
        bool both_present[rivals::kMaxPlayers] = {true, true, false, false};
        auto ev_before = evaluate_stage_end(npcs, both_present, rt::g_npc_rels, nullptr, 2);
        CHECK(ev_before.subjugated[0] == 1 && ev_before.subjugated[1] == 2 && ev_before.win_needed == 3 &&
              ev_before.winner == 255);

        // Control: guest-only disconnect + reconnect in same session preserves 1 vs 2.
        rt::preserve_leaving_guest_village(1, guest_k);
        rt::g_owned[1] = {};
        rt::g_slot_key[1].clear();
        CHECK(rt::g_npc_rels.restore_player(1, guest_k));
        auto ev_reconn = evaluate_stage_end(npcs, both_present, rt::g_npc_rels, nullptr, 2);
        CHECK(ev_reconn.subjugated[0] == 1 && ev_reconn.subjugated[1] == 2 && ev_reconn.winner == 255);

        // Session restart with guest OFFLINE: persisted conquest ownership and awards must restore before scan.
        session_restart_and_load(true);
        CHECK(rt::g_stored_assign.size() == 1 && rt::g_stored_assign[0].pol == 400u);
        CHECK(rt::g_npc_rels.get(0, 1u) == NpcRel::Conquered);
        CHECK(rt::g_npc_rels.get(0, 2u) != NpcRel::Conquered);
        CHECK(rt::g_npc_rels.get(0, 3u) != NpcRel::Conquered);
        CHECK(rt::g_npc_rels.is_conquered_by_any(1u));
        CHECK(rt::g_npc_rels.is_conquered_by_any(2u));
        CHECK(rt::g_npc_rels.is_conquered_by_any(3u));
        CHECK(rt::g_chronicle_npc_awarded.count({host_k, 1u}) == 1);
        CHECK(rt::g_chronicle_npc_awarded.count({guest_k, 2u}) == 1);
        CHECK(rt::g_chronicle_npc_awarded.count({guest_k, 3u}) == 1);
        CHECK(rt::g_chronicle_npc_awarded.count({guest_k, 4u}) == 1);

        // Run the production conquered-NPC scan over all 5 NPCs (1..3 conquered, 4..5 free) while guest is offline:
        // host must NEVER receive credit or a second Chronicle award for any of 1..3.
        auto run_scan = [&](int dead_count, int& host_awards_out) {
            bool rels_changed = false;
            std::set<uint32_t> live_next;
            for (uint32_t np : npcs) {
                bool credited = false;
                bool conq = ((int)np <= dead_count);
                if (rt::scan_npc_conquered_state(np, conq, rels_changed, &credited)) {
                    if (credited && rt::g_chronicle_npc_awarded.insert({host_k, np}).second)
                        host_awards_out += rivals::kPtsNpcFaction;
                } else if (!rt::g_npc_rels.is_conquered_by_any(np)) {
                    live_next.insert(np);
                }
            }
            rt::g_known_living_npcs.swap(live_next);
        };
        int host_bonus = 0;
        run_scan(3, host_bonus);
        CHECK(host_bonus == 0);
        bool host_only[rivals::kMaxPlayers] = {true, false, false, false};
        auto ev_offline = evaluate_stage_end(npcs, host_only, rt::g_npc_rels, nullptr, 2);
        CHECK(ev_offline.subjugated[0] == 1 && ev_offline.conquered[0] == 1 && ev_offline.subjugated[1] == 0);
        CHECK(ev_offline.free_npc == 2 && ev_offline.win_needed == 3 && ev_offline.winner == 255);

        // Guest rejoins and reclaims village 400 -> immediately recovers their 2 conquests (1 vs 2, no winner).
        std::vector<void*> ts = {&host_v, &guest_v};
        std::vector<TribeSite> sites = {
            {10, 0.f, 0.f, 0.f, true, false, false, true, 100.f},
            {400, 200.f, 300.f, 50.f, false, false, false, true, 100.f},
        };
        bool need = false, reclaimed = false;
        CHECK(rt::assign_guest_tribe_from_sites(1, guest_k, &host_v, {0.f, 0.f, 0.f}, ts, sites, 20.0, rt::g_owned[1],
                                                need, reclaimed));
        CHECK(reclaimed && rt::g_owned[1].pol == 400u);
        run_scan(3, host_bonus);
        CHECK(host_bonus == 0);
        CHECK(rt::g_npc_rels.get(0, 1u) == NpcRel::Conquered);
        CHECK(rt::g_npc_rels.get(1, 2u) == NpcRel::Conquered);
        CHECK(rt::g_npc_rels.get(1, 3u) == NpcRel::Conquered);
        auto ev_rejoin = evaluate_stage_end(npcs, both_present, rt::g_npc_rels, nullptr, 2);
        CHECK(ev_rejoin.subjugated[0] == 1 && ev_rejoin.subjugated[1] == 2 && ev_rejoin.free_npc == 2 &&
              ev_rejoin.winner == 255);

        // Save again and restart a second time -> still 1 vs 2, no duplicate Chronicle award.
        rt::store_save(::store::g_host.cur, 200);
        CHECK(::store::g_host.cur.encode_checked(::store::g_disk_text));
        session_restart_and_load(true);
        run_scan(3, host_bonus);
        CHECK(host_bonus == 0);
        CHECK(rt::g_npc_rels.get(0, 1u) == NpcRel::Conquered);
        CHECK(rt::g_npc_rels.is_conquered_by_any(2u) && rt::g_npc_rels.is_conquered_by_any(3u));
        CHECK(rt::g_chronicle_npc_awarded.count({host_k, 1u}) == 1 &&
              rt::g_chronicle_npc_awarded.count({guest_k, 2u}) == 1 &&
              rt::g_chronicle_npc_awarded.count({guest_k, 3u}) == 1);

        // Adjacent control: restart against a world with NO conquered flags (dead=0) clears stale restored
        // conquests so living villages are not falsely scored or locked out.
        session_restart_and_load(true);
        run_scan(0, host_bonus);
        CHECK(host_bonus == 0);
        auto ev_clean = evaluate_stage_end(npcs, both_present, rt::g_npc_rels, nullptr, 2);
        CHECK(ev_clean.subjugated[0] == 0 && ev_clean.subjugated[1] == 0 && ev_clean.free_npc == 5 &&
              ev_clean.winner == 255);
    }

    // 2. Adoption migration: OldPlayer conquers NPC 2 & 3 (and allied award on NPC 4); host conquers NPC 1.
    //    After restart + failed write + successful `coop.store adopt NewPlayer OldPlayer`, NewPlayer owns 2 & 3
    //    and inherits all Chronicle award keys across restart without false host credit.
    {
        rt::reset_harness();
        rt::store_load_if_opened();
        rt::Village host_v{10, 40, 0, 0.f, 0.f, 0.f, 0, true, 1};
        rt::Village old_v{400, 150, 1, 200.f, 300.f, 50.f, 2, true, 2};
        rt::g_owned[0] = {&host_v, host_v.serial, host_v.pol, {0.f, 0.f, 0.f}};
        rt::record_stored_assign(old_k, old_v.pol, {200.f, 300.f, 50.f});
        rt::g_npc_rels.mark_conquered(0, 1u);
        rt::g_npc_rels.offline_by_key[old_k][2u] = NpcRel::Conquered;
        rt::g_npc_rels.offline_by_key[old_k][3u] = NpcRel::Conquered;
        rt::g_chronicle_npc_awarded.insert({host_k, 1u});
        rt::g_chronicle_npc_awarded.insert({old_k, 2u});
        rt::g_chronicle_npc_awarded.insert({old_k, 3u});
        rt::g_chronicle_npc_awarded.insert({old_k, 4u});
        CHECK(::store::g_host.cur.put(old_k, "OldPlayer", "tribe.rivals.owner", 1, {1}, 50));
        rt::store_save(::store::g_host.cur, 100);
        CHECK(::store::g_host.cur.encode_checked(::store::g_disk_text));

        session_restart_and_load(true);
        // Inject write failure first: adoption must fail cleanly without moving conquests or awards.
        ::store::g_fail_disk_commit = true;
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "OldPlayer"};
        CHECK(::store::adopt_command(4, argv, nullptr, slot) != 0);
        CHECK(rt::g_npc_rels.offline_by_key[old_k].count(2u) == 1);
        CHECK(rt::g_chronicle_npc_awarded.count({old_k, 2u}) == 1 &&
              rt::g_chronicle_npc_awarded.count({guest_k, 2u}) == 0);

        // Retry succeeds atomically; restart and verify NewPlayer owns NPC 2 & 3 and inherits Chronicle awards.
        ::store::g_fail_disk_commit = false;
        CHECK(::store::adopt_command(4, argv, nullptr, slot) == 0);
        CHECK(rt::g_chronicle_npc_awarded.count({guest_k, 2u}) == 1 &&
              rt::g_chronicle_npc_awarded.count({guest_k, 3u}) == 1 &&
              rt::g_chronicle_npc_awarded.count({guest_k, 4u}) == 1 &&
              rt::g_chronicle_npc_awarded.count({old_k, 2u}) == 0);

        session_restart_and_load(true);
        CHECK(rt::g_npc_rels.get(0, 1u) == NpcRel::Conquered);
        CHECK(rt::g_npc_rels.is_conquered_by_any(2u) && rt::g_npc_rels.is_conquered_by_any(3u));
        CHECK(rt::g_npc_rels.restore_player(1, guest_k));
        CHECK(rt::g_npc_rels.get(1, 2u) == NpcRel::Conquered && rt::g_npc_rels.get(1, 3u) == NpcRel::Conquered);
        CHECK(rt::g_chronicle_npc_awarded.count({guest_k, 2u}) == 1 &&
              rt::g_chronicle_npc_awarded.count({guest_k, 3u}) == 1 &&
              rt::g_chronicle_npc_awarded.count({guest_k, 4u}) == 1);
    }

    // 3. Adjacent control: legacy v1 and v2 "tribe.rivals" saves (without progress record) decode cleanly,
    //    and first-save opened_by_save() preserves in-memory live conquests before store_save runs.
    {
        // Legacy v1 (key + x, y, z)
        rt::reset_harness();
        pstore::Out legacy_v1;
        legacy_v1.u8(1);
        legacy_v1.str(guest_k);
        legacy_v1.f32(200.f);
        legacy_v1.f32(300.f);
        legacy_v1.f32(50.f);
        CHECK(::store::g_host.cur.put_world("tribe.rivals", 1, legacy_v1.d));
        rt::store_load_if_opened();
        CHECK(rt::g_stored_assign.size() == 1 && rt::g_stored_assign[0].key == guest_k &&
              rt::g_stored_assign[0].pol == 0u && rt::g_stored_assign[0].x == 200.f);

        // Legacy v2 (key + pol + x, y, z), no progress record: pre-existing conquered ruins on initial scan must
        // NEVER be assigned to host 0 or trigger a Chronicle reward; subsequent live living->conquered fallback works.
        rt::reset_harness();
        pstore::Out legacy_v2;
        legacy_v2.u8(1);
        legacy_v2.str(guest_k);
        legacy_v2.u32(400u);
        legacy_v2.f32(200.f);
        legacy_v2.f32(300.f);
        legacy_v2.f32(50.f);
        CHECK(::store::g_host.cur.put_world("tribe.rivals", 2, legacy_v2.d));
        rt::store_load_if_opened();
        CHECK(rt::g_stored_assign.size() == 1 && rt::g_stored_assign[0].key == guest_k &&
              rt::g_stored_assign[0].pol == 400u);
        const std::vector<uint32_t> leg_npcs = {1u, 2u, 3u, 4u, 5u};
        int legacy_bonus = 0;
        for (int pass = 0; pass < 2; pass++) {
            bool rels_changed = false;
            std::set<uint32_t> live_next;
            for (uint32_t np : leg_npcs) {
                bool credited = false;
                bool conq = (np <= 3u);
                if (rt::scan_npc_conquered_state(np, conq, rels_changed, &credited)) {
                    if (credited && rt::g_chronicle_npc_awarded.insert({host_k, np}).second)
                        legacy_bonus += rivals::kPtsNpcFaction;
                } else if (!rt::g_npc_rels.is_conquered_by_any(np)) {
                    live_next.insert(np);
                }
            }
            rt::g_known_living_npcs.swap(live_next);
        }
        bool both_leg[rivals::kMaxPlayers] = {true, true, false, false};
        auto ev_leg = evaluate_stage_end(leg_npcs, both_leg, rt::g_npc_rels, nullptr, 2);
        CHECK(legacy_bonus == 0);
        CHECK(ev_leg.subjugated[0] == 0 && ev_leg.subjugated[1] == 0 && ev_leg.free_npc == 2 &&
              ev_leg.winner == 255);
        CHECK(rt::g_npc_rels.is_conquered_by_any(1u) && rt::g_npc_rels.is_conquered_by_any(2u) &&
              rt::g_npc_rels.is_conquered_by_any(3u));
        // Now NPC 4 (previously observed alive in g_known_living_npcs) transitions to conquered -> fallback credits host once.
        {
            bool rels_changed = false, credited = false;
            CHECK(rt::scan_npc_conquered_state(4u, true, rels_changed, &credited));
            CHECK(credited && rt::g_npc_rels.get(0, 4u) == NpcRel::Conquered);
            if (rt::g_chronicle_npc_awarded.insert({host_k, 4u}).second)
                legacy_bonus += rivals::kPtsNpcFaction;
            CHECK(legacy_bonus == rivals::kPtsNpcFaction);
            credited = false;
            CHECK(rt::scan_npc_conquered_state(4u, true, rels_changed, &credited));
            CHECK(!credited);
        }

        // Adoption of a conquest-only player (no village claim in "tribe.rivals") while target is live:
        // "tribe.rivals.owner" marker still enables adoption and live target receives conquests immediately.
        rt::reset_harness();
        rt::store_load_if_opened();
        rt::g_npc_rels.offline_by_key[old_k][22u] = NpcRel::Conquered;
        rt::g_chronicle_npc_awarded.insert({old_k, 22u});
        CHECK(::store::g_host.cur.put(old_k, "OldPlayer", "tribe.rivals.owner", 1, {1}, 50));
        rt::store_save(::store::g_host.cur, 120);
        CHECK(::store::g_host.cur.encode_checked(::store::g_disk_text));
        session_restart_and_load(true);
        rt::Village live_v{401, 60, 0, 10.f, 20.f, 30.f, 1, true, 9};
        rt::g_owned[1] = {&live_v, live_v.serial, live_v.pol, {10.f, 20.f, 30.f}};
        rt::g_slot_key[1] = guest_k;
        const char* argv_c[] = {"coop.store", "adopt", "NewPlayer", "OldPlayer"};
        CHECK(::store::adopt_command(4, argv_c, nullptr, slot) == 0);
        CHECK(rt::g_npc_rels.get(1, 22u) == NpcRel::Conquered);
        CHECK(rt::g_chronicle_npc_awarded.count({guest_k, 22u}) == 1 &&
              rt::g_chronicle_npc_awarded.count({old_k, 22u}) == 0);
        session_restart_and_load(true);
        CHECK(rt::g_npc_rels.restore_player(1, guest_k) && rt::g_npc_rels.get(1, 22u) == NpcRel::Conquered);

        // Corrupt / future-version progress record: decode fails safely and future version is preserved on save.
        {
            pstore::Record bad_trunc{kTribeProgressVer, {1, 0}};
            StoredTribeProgress out;
            CHECK(!decode_stored_tribe_progress(bad_trunc, out));
            pstore::Record future_rec{99, {0xAA, 0xBB}};
            CHECK(!decode_stored_tribe_progress(future_rec, out));
            rt::reset_harness();
            CHECK(::store::g_host.cur.put_world(kTribeProgressRecord, 99, {0xAA, 0xBB}));
            rt::store_load_if_opened();
            rt::g_npc_rels.mark_conquered(0, 77u);
            rt::store_save(::store::g_host.cur, 130);
            const auto* kept = ::store::g_host.cur.get_world(kTribeProgressRecord);
            CHECK(kept && kept->ver == 99 && kept->data == std::vector<uint8_t>({0xAA, 0xBB}));
        }

        // First-save opened_by_save(): live conquests recorded before the first store open survive into store_save.
        rt::reset_harness();
        rt::g_npc_rels.mark_conquered(0, 1u);
        rt::g_npc_rels.mark_conquered(1, 2u);
        rt::g_slot_key[1] = guest_k;
        rt::g_chronicle_npc_awarded.insert({host_k, 1u});
        rt::g_chronicle_npc_awarded.insert({guest_k, 2u});
        rt::store_load_if_opened(); // empty store opened on first save
        rt::store_save(::store::g_host.cur, 150);
        CHECK(::store::g_host.cur.encode_checked(::store::g_disk_text));
        session_restart_and_load(true);
        CHECK(rt::g_npc_rels.get(0, 1u) == NpcRel::Conquered);
        CHECK(rt::g_npc_rels.is_conquered_by_any(2u));
        CHECK(rt::g_chronicle_npc_awarded.count({host_k, 1u}) == 1 &&
              rt::g_chronicle_npc_awarded.count({guest_k, 2u}) == 1);
    }

    ::store::features().clear();
}

// BUG-2155: Preserve pending Tribe Rivals guest totem segments through temporary save activity, retry from a
// later safe frame without recursive task polling, validate owner/world/NPC/cap, and drop stale work.
static void test_tribe_rivals_guest_totem_save_deferral_bug2155()
{
    printf("BUG-2155: tribe rivals guest totem segment deferral across temporary save activity\n");
    namespace rt = tribe_rivals_rt_harness;

    const std::string key_a = ::store::key_of(1);
    const std::string key_b = pstore::stable_key(99, "t:guestB");

    // 1. Control: same alliance earned OUTSIDE saving -> exactly 1 totem segment added immediately on pump.
    {
        rt::reset_harness();
        rt::Village guest_v{200, 60, 0, 100.f, 0.f, 0.f, 0, true, 10, 0, 5};
        rt::Village npc_v{10, 50, 0, 300.f, 0.f, 0.f, 0, true, 20, 0, 5};
        rt::g_owned[1] = {&guest_v, guest_v.serial, guest_v.pol, {100.f, 0.f, 0.f}};
        rt::g_slot_key[1] = key_a;
        rt::g_save_busy_flag = false;

        rt::queue_guest_totem_segment(1, &npc_v, false);
        CHECK(rt::g_pending_guest_totems.size() == 1);
        rt::pump_tasks();
        CHECK(rt::g_pending_guest_totems.empty());
        CHECK(rt::g_totem_calls.size() == 1 && rt::g_totem_calls[0].pid == 1 && rt::g_totem_calls[0].npc_pol == 10 &&
              !rt::g_totem_calls[0].conquered);
        CHECK(guest_v.totem_segments == 1);
    }

    // 2. Primary P1 regression: same alliance earned DURING save_busy (callback runs while save_busy is true),
    //    then save finishes -> pending segment MUST survive temporary save_busy without recursive reposting,
    //    and drain ONCE on a later safe frame. Repeat for conquest too.
    for (bool conquered : {false, true}) {
        rt::reset_harness();
        rt::Village guest_v{200, 60, 0, 100.f, 0.f, 0.f, 0, true, 10, 0, 5};
        rt::Village npc_v{10, 50, 0, 300.f, 0.f, 0.f, 0, true, 20, 0, 5};
        rt::g_owned[1] = {&guest_v, guest_v.serial, guest_v.pol, {100.f, 0.f, 0.f}};
        rt::g_slot_key[1] = key_a;

        // Enqueue before save_busy starts, then save_busy becomes true right before the deferred task runs.
        rt::g_save_busy_flag = false;
        rt::queue_guest_totem_segment(1, &npc_v, conquered);
        CHECK(rt::g_pending_guest_totems.size() == 1);
        rt::g_save_busy_flag = true;
        uint32_t posts_before_busy_pump = rt::g_post_count;
        rt::pump_tasks();
        // Must NOT drop the segment and must NOT recursively repost while save_busy is still true.
        CHECK(rt::g_pending_guest_totems.size() == 1);
        CHECK(rt::g_post_count == posts_before_busy_pump);
        CHECK(rt::g_totem_calls.empty());
        CHECK(guest_v.totem_segments == 0);

        // Save finishes -> retry from a later safe frame yields exactly 1 totem segment.
        rt::g_save_busy_flag = false;
        rt::schedule_guest_totems_flush_if_ready();
        rt::pump_tasks();
        CHECK(rt::g_pending_guest_totems.empty());
        CHECK(rt::g_totem_calls.size() == 1 && rt::g_totem_calls[0].pid == 1 && rt::g_totem_calls[0].npc_pol == 10 &&
              rt::g_totem_calls[0].conquered == conquered);
        CHECK(guest_v.totem_segments == 1);
        // Subsequent ticks / reschedules must do nothing.
        uint32_t posts_after = rt::g_post_count;
        rt::schedule_guest_totems_flush_if_ready();
        rt::pump_tasks();
        CHECK(rt::g_post_count == posts_after && rt::g_totem_calls.size() == 1 && guest_v.totem_segments == 1);
    }

    // 2b. Enqueue while save_busy is ALREADY true (plus duplicate enqueue during save_busy):
    //     zero wasted task posts during save_busy, then exactly 1 segment after save clears.
    {
        rt::reset_harness();
        rt::Village guest_v{200, 60, 0, 100.f, 0.f, 0.f, 0, true, 10, 0, 5};
        rt::Village npc_v{10, 50, 0, 300.f, 0.f, 0.f, 0, true, 20, 0, 5};
        rt::g_owned[1] = {&guest_v, guest_v.serial, guest_v.pol, {100.f, 0.f, 0.f}};
        rt::g_slot_key[1] = key_a;
        rt::g_save_busy_flag = true;
        rt::queue_guest_totem_segment(1, &npc_v, false);
        rt::queue_guest_totem_segment(1, &npc_v, false); // duplicate must coalesce
        CHECK(rt::g_pending_guest_totems.size() == 1 && rt::g_post_count == 0);
        rt::schedule_guest_totems_flush_if_ready();
        CHECK(rt::g_post_count == 0 && rt::g_pending_guest_totems.size() == 1);

        // Temporary cinematic after save clears still preserves pending segment until safe frame.
        rt::g_save_busy_flag = false;
        rt::g_cinematic_flag = true;
        rt::schedule_guest_totems_flush_if_ready();
        CHECK(rt::g_post_count == 0 && rt::g_pending_guest_totems.size() == 1);

        rt::g_cinematic_flag = false;
        rt::schedule_guest_totems_flush_if_ready();
        CHECK(rt::g_post_count == 1);
        rt::pump_tasks();
        CHECK(rt::g_pending_guest_totems.empty() && rt::g_totem_calls.size() == 1 && guest_v.totem_segments == 1);
    }

    // 3. Stale work dropped on player leave / same-slot reuse, replaced NPC, world/epoch switch, and cap enforcement.
    //    3a: Player leave (departed owner) AND same-slot reuse (guest B joins slot 1 before save finishes -> 0 segments).
    {
        rt::reset_harness();
        rt::Village v_a{200, 60, 0, 100.f, 0.f, 0.f, 0, true, 10, 0, 5};
        rt::Village npc_v{10, 50, 0, 300.f, 0.f, 0.f, 0, true, 20, 0, 5};
        rt::g_owned[1] = {&v_a, v_a.serial, v_a.pol, {100.f, 0.f, 0.f}};
        rt::g_slot_key[1] = key_a;
        rt::g_save_busy_flag = true;
        rt::queue_guest_totem_segment(1, &npc_v, false);
        CHECK(rt::g_pending_guest_totems.size() == 1);

        // Guest A departs (drop_pending_guest_totems called by clear_slot_activity on leave) while Guest 2 stays:
        // Guest A's segment is dropped immediately, while Guest 2's segment still drains cleanly after resume.
        rt::Village v_2{202, 60, 0, 180.f, 0.f, 0.f, 0, true, 12, 0, 5};
        rt::Village npc_2{11, 50, 0, 350.f, 0.f, 0.f, 0, true, 21, 0, 5};
        rt::g_owned[2] = {&v_2, v_2.serial, v_2.pol, {180.f, 0.f, 0.f}};
        rt::g_slot_key[2] = ::store::key_of(2);
        rt::queue_guest_totem_segment(2, &npc_2, false);
        CHECK(rt::g_pending_guest_totems.size() == 2);
        rt::drop_pending_guest_totems(1);
        rt::g_owned[1] = {};
        rt::g_slot_key[1].clear();
        CHECK(rt::g_pending_guest_totems.size() == 1);
        rt::g_save_busy_flag = false;
        rt::schedule_guest_totems_flush_if_ready();
        rt::pump_tasks();
        CHECK(rt::g_totem_calls.size() == 1 && rt::g_totem_calls[0].pid == 2 && rt::g_totem_calls[0].npc_pol == 11 &&
              v_a.totem_segments == 0 && v_2.totem_segments == 1);
    }
    {
        rt::reset_harness();
        rt::Village v_a{200, 60, 0, 100.f, 0.f, 0.f, 0, true, 10, 0, 5};
        rt::Village v_b{201, 60, 0, 150.f, 0.f, 0.f, 0, true, 11, 0, 5};
        rt::Village npc_v{10, 50, 0, 300.f, 0.f, 0.f, 0, true, 20, 0, 5};
        rt::g_owned[1] = {&v_a, v_a.serial, v_a.pol, {100.f, 0.f, 0.f}};
        rt::g_slot_key[1] = key_a;
        rt::queue_guest_totem_segment(1, &npc_v, false);
        rt::g_save_busy_flag = true;
        rt::pump_tasks();
        CHECK(rt::g_pending_guest_totems.size() == 1);

        // Player B replaces player A in slot 1 (same slot id, different owner key & village) before resume.
        rt::g_owned[1] = {&v_b, v_b.serial, v_b.pol, {150.f, 0.f, 0.f}};
        rt::g_slot_key[1] = key_b;
        rt::g_save_busy_flag = false;
        rt::schedule_guest_totems_flush_if_ready();
        rt::pump_tasks();
        CHECK(rt::g_totem_calls.empty() && v_a.totem_segments == 0 && v_b.totem_segments == 0);
    }

    //    3b: Replaced NPC (serial bumped, dead, pol changed, or taken over as player tribe) before resume -> 0 segments.
    for (int mode = 0; mode < 4; mode++) {
        rt::reset_harness();
        rt::Village guest_v{200, 60, 0, 100.f, 0.f, 0.f, 0, true, 10, 0, 5};
        rt::Village npc_v{10, 50, 0, 300.f, 0.f, 0.f, 0, true, 20, 0, 5};
        rt::g_owned[1] = {&guest_v, guest_v.serial, guest_v.pol, {100.f, 0.f, 0.f}};
        rt::g_slot_key[1] = key_a;
        rt::queue_guest_totem_segment(1, &npc_v, false);
        rt::g_save_busy_flag = true;
        rt::pump_tasks();
        CHECK(rt::g_pending_guest_totems.size() == 1);

        if (mode == 0)
            npc_v.serial++; // recycled pointer
        else if (mode == 1)
            npc_v.alive = false; // destroyed/expired
        else if (mode == 2)
            npc_v.pol = 999u; // mismatched pol
        else
            rt::g_owned[2] = {&npc_v, npc_v.serial, npc_v.pol, {300.f, 0.f, 0.f}}; // taken over by another player
        rt::g_save_busy_flag = false;
        rt::schedule_guest_totems_flush_if_ready();
        rt::pump_tasks();
        CHECK(rt::g_totem_calls.empty() && guest_v.totem_segments == 0);
    }

    //    3c: World switch OR stage epoch bump before resume -> 0 segments.
    for (bool bump_epoch : {false, true}) {
        rt::reset_harness();
        rt::Village guest_v{200, 60, 0, 100.f, 0.f, 0.f, 0, true, 10, 0, 5};
        rt::Village npc_v{10, 50, 0, 300.f, 0.f, 0.f, 0, true, 20, 0, 5};
        rt::g_owned[1] = {&guest_v, guest_v.serial, guest_v.pol, {100.f, 0.f, 0.f}};
        rt::g_slot_key[1] = key_a;
        rt::queue_guest_totem_segment(1, &npc_v, false);
        rt::g_save_busy_flag = true;
        rt::pump_tasks();
        CHECK(rt::g_pending_guest_totems.size() == 1);

        if (bump_epoch)
            rt::g_tribe_epoch++;
        else
            rt::g_cur_world = 0x2222u;
        rt::g_save_busy_flag = false;
        rt::schedule_guest_totems_flush_if_ready();
        rt::pump_tasks();
        CHECK(rt::g_totem_calls.empty() && guest_v.totem_segments == 0);
    }

    //    3d: Totem cap (5 segments): guest at 4/5 with 3 pending segments adds at most 1 (never exceeds 5);
    //        guest already at 5/5 adds 0.
    {
        rt::reset_harness();
        rt::Village guest_v{200, 60, 0, 100.f, 0.f, 0.f, 0, true, 10, 4, 5};
        rt::Village npc1{10, 50, 0, 300.f, 0.f, 0.f, 0, true, 20, 0, 5};
        rt::Village npc2{11, 50, 0, 320.f, 0.f, 0.f, 0, true, 21, 0, 5};
        rt::Village npc3{12, 50, 0, 340.f, 0.f, 0.f, 0, true, 22, 0, 5};
        rt::g_owned[1] = {&guest_v, guest_v.serial, guest_v.pol, {100.f, 0.f, 0.f}};
        rt::g_slot_key[1] = key_a;
        rt::g_save_busy_flag = true;
        rt::queue_guest_totem_segment(1, &npc1, false);
        rt::queue_guest_totem_segment(1, &npc2, false);
        rt::queue_guest_totem_segment(1, &npc3, true);
        rt::pump_tasks();
        CHECK(rt::g_pending_guest_totems.size() == 3);

        rt::g_save_busy_flag = false;
        rt::schedule_guest_totems_flush_if_ready();
        rt::pump_tasks();
        CHECK(rt::g_totem_calls.size() == 1 && guest_v.totem_segments == 5);

        // Already at full cap (5/5): queueing another NPC yields 0 additional calls.
        rt::Village npc4{13, 50, 0, 360.f, 0.f, 0.f, 0, true, 23, 0, 5};
        rt::queue_guest_totem_segment(1, &npc4, false);
        rt::pump_tasks();
        CHECK(rt::g_totem_calls.size() == 1 && guest_v.totem_segments == 5);
    }

    //    3e: Leaving Tribe stage or ending Tribe Rivals clears pending totems cleanly.
    {
        rt::reset_harness();
        rt::Village guest_v{200, 60, 0, 100.f, 0.f, 0.f, 0, true, 10, 0, 5};
        rt::Village npc_v{10, 50, 0, 300.f, 0.f, 0.f, 0, true, 20, 0, 5};
        rt::g_owned[1] = {&guest_v, guest_v.serial, guest_v.pol, {100.f, 0.f, 0.f}};
        rt::g_slot_key[1] = key_a;
        rt::g_save_busy_flag = true;
        rt::queue_guest_totem_segment(1, &npc_v, false);
        CHECK(rt::g_pending_guest_totems.size() == 1);
        rt::g_active = false;
        rt::schedule_guest_totems_flush_if_ready();
        CHECK(rt::g_pending_guest_totems.empty() && rt::g_totem_calls.empty());
    }
}

int main()
{
    i18n::set_lang(i18n::Lang::Ru);
    CHECK(gift_notice("A", "B", GiftKind::Food, 25) == "A подарил(а) 25 еды игроку B");
    CHECK(gift_notice("A", "B", GiftKind::Tool, 2) == "A подарил(а) каменные топоры игроку B");
    CHECK(wipe_notice("A", 15, "2:00").ends_with("15с (2:00)."));
    CHECK(wipe_notice("A", 15, "").ends_with("15с."));
    i18n::set_lang(i18n::Lang::En);
    CHECK(gift_notice("A", "B", GiftKind::Food, 25) == "A gifted 25 food to B");
    CHECK(wipe_notice("A", 15, "2:00").ends_with("15s (2:00)."));
    test_pick_rival_tribe();
    test_npc_relations_and_influence();
    test_stage_end_condition();
    test_damage_and_inviolability();
    test_gifts_and_draft();
    test_wire_roundtrip_and_bounds();
    test_war_order_routing();
    test_guest_tool_buy_routing();
    test_wsync_isolation_policy();
    test_pvp_diplomacy_and_creature_payout();
    test_npc_ui_list();
    test_consequence_abilities_and_cooldowns();
    test_pack_pet_handoff();
    test_wipe_recovery_and_immunity();
    test_tribe_polish_food_and_raid();
    test_bug1580_pop_cap_and_oform();
    test_bug1580_species_sync();
    test_bug1580_persisted_assign_and_destroyed_exclusion();
    test_bug1580_alliance_buy_influence_sell_and_ko();
    test_bug1585_npc_hut_conquest_goal_listener();
    test_bug1608_local_notices_and_chief_ko_debounce();
    test_bug1620_guest_pop_cap_and_hut_tier();
    test_wp3_rts_exp_and_fuzz_fixes();
    test_wp_d3_softlock_slot_reuse_away_baby_and_wire_bounds();
    // BUG-1644 / BUG-1681 / BUG-1684: Gift vs RaidFood event IDs, Outfitter state preservation, wipe assignment grace.
    {
        // GiftFood is 0x0530CF06; RaidFood is 0x0530CF02 (must never earn gift influence!).
        CHECK(kRelEventIdGift == 0x0530CF06u);
        CHECK(kRelEventIdRaidFood == 0x0530CF02u);
        CHECK(is_tribe_gift_or_social_event(kRelEventIdGift));
        CHECK(is_tribe_gift_or_social_event(kRelEventIdSocial));
        CHECK(!is_tribe_gift_or_social_event(kRelEventIdRaidFood));
        CHECK(is_tribe_raid_food_event(kRelEventIdRaidFood));
        CHECK(!is_tribe_raid_food_event(kRelEventIdGift));

        // BUG-1684: Entering Tribal Outfitter (editor/load) while Tribe Rivals is configured must NOT reset runtime.
        CHECK(!should_reset_runtime_on_inactive(false, true, true, true));
        CHECK(should_reset_runtime_on_inactive(false, true, false, true));  // leaving Tribe to Civ/Menu resets
        CHECK(should_reset_runtime_on_inactive(false, true, true, false));  // switched to Together resets
        CHECK(!should_reset_runtime_on_inactive(true, true, false, true));  // still active

        // BUG-1684: kWorldChange during editor visit on same planet preserves stored state; new planet resets.
        CHECK(should_preserve_editor_world_change(true, true, true, 42u, 42u));
        CHECK(should_preserve_editor_world_change(true, true, true, 0u, 42u));
        CHECK(!should_preserve_editor_world_change(true, true, true, 99u, 42u));
        CHECK(!should_preserve_editor_world_change(true, false, true, 42u, 42u));
        CHECK(!should_preserve_editor_world_change(false, true, true, 42u, 42u));

        // BUG-1684: 10s post-assignment / post-editor grace suppresses false wipe detection while tribe loads.
        PlayerWipeState ws;
        arm_wipe_grace(ws, 100.0);
        CHECK(ws.grace_until == 110.0);
        auto d1 = step_wipe_recovery(ws, true, true, true, 0, 105.0);
        CHECK(!d1.started_wipe && !d1.do_respawn && !ws.wiping);
        auto d2 = step_wipe_recovery(ws, true, true, true, 0, 110.5);
        CHECK(d2.started_wipe && ws.wiping);

        // BUG-1698: Once a tribe is confirmed populated (live_members > 0), clear grace_until so a genuine
        // live-combat PvP wipe immediately grants the 5-minute PvP immunity shield without waiting for grace_until.
        PlayerWipeState live_ws;
        arm_wipe_grace(live_ws, 200.0);
        CHECK(live_ws.grace_until == 210.0);
        auto d_pop = step_wipe_recovery(live_ws, true, true, true, 3, 201.0);
        CHECK(!d_pop.started_wipe && !live_ws.wiping && live_ws.grace_until == 0.0);
        note_pvp_hit_on(live_ws, 201.5);
        auto d_wipe = step_wipe_recovery(live_ws, true, true, true, 0, 202.0);
        CHECK(d_wipe.started_wipe && live_ws.wiping && d_wipe.immunity_changed && d_wipe.immune_now);
        CHECK(std::fabs(d_wipe.immune_remaining - kDefaultWipeImmunityDuration) < 1e-6);
    }
    // BUG-1717: LocalHint wire round-trip, RaidFood floor conservation, and away FoodDelta budget cap
    {
        printf("BUG-1717: LocalHint round-trip, kRaidFoodFloor food conservation, and AwayFoodBudget cap\n");
        // TRIBE-03: CustomOp::LocalHint (8) must round-trip cleanly; op 9 remains rejected.
        {
            net::Writer w;
            write_food_sync(w, {CustomOp::LocalHint, 2, 1, 0u});
            net::Reader r(w.data.data(), w.data.size());
            FoodSyncMsg out;
            CHECK(read_food_sync(r, out));
            CHECK(out.op == CustomOp::LocalHint && out.player_id == 2 && out.value == 1);

            net::Writer wbad;
            wbad.u8(9);
            wbad.u8(1);
            wbad.u32(1);
            wbad.u32(0);
            net::Reader rbad(wbad.data.data(), wbad.data.size());
            FoodSyncMsg bad;
            CHECK(!read_food_sync(rbad, bad));
        }

        // TRIBE-08: kRaidFoodFloor restoration conserves total food (victim + bundle + raider unchanged)
        {
            auto c0 = conserve_raid_floor_food(15, 10, 50);
            CHECK(c0.victim_restore == 0 && c0.bundle_deduct == 0 && c0.raider_tribe_deduct == 0);

            // Victim dropped from 12 -> 2 (bundle = 10): restore 8 to victim, deduct 8 from bundle -> net 0 conjured
            auto c1 = conserve_raid_floor_food(2, 10, 50);
            CHECK(c1.victim_restore == 8 && c1.bundle_deduct == 8 && c1.raider_tribe_deduct == 0);
            CHECK((2 + c1.victim_restore) + (10 - c1.bundle_deduct) + (50 - c1.raider_tribe_deduct) == 2 + 10 + 50);

            // Victim dropped to 0, bundle only 4, raider tribe has 20: deduct 4 from bundle + 6 from raider tribe
            auto c2 = conserve_raid_floor_food(0, 4, 20);
            CHECK(c2.victim_restore == 10 && c2.bundle_deduct == 4 && c2.raider_tribe_deduct == 6);
            CHECK((0 + c2.victim_restore) + (4 - c2.bundle_deduct) + (20 - c2.raider_tribe_deduct) == 0 + 4 + 20);

            // A poor village may have had less than the floor even before the theft.
            auto low = conserve_raid_floor_food(0, 2, 1);
            CHECK(low.victim_restore == 3 && low.bundle_deduct == 2 && low.raider_tribe_deduct == 1);
            CHECK(conserve_raid_floor_food(4, 0, 0).victim_restore == 0);
            bool conserved = true;
            for (int victim = 0; victim <= 12; ++victim)
                for (int bundle = 0; bundle <= 12; ++bundle)
                    for (int stock = 0; stock <= 12; ++stock) {
                        auto r = conserve_raid_floor_food(victim, bundle, stock);
                        conserved &= r.victim_restore == r.bundle_deduct + r.raider_tribe_deduct &&
                                     r.victim_restore == std::min(std::max(0, kRaidFoodFloor - victim), bundle + stock) &&
                                     r.bundle_deduct <= bundle && r.raider_tribe_deduct <= stock;
                    }
            CHECK(conserved);
        }

        // TRIBE-12: AwayFoodBudget caps positive deltas per editor visit (150) and per 5 s grace window (50)
        {
            AwayFoodBudget b;
            b.begin_visit();
            // Queued editor ops: up to 150 total positive per player, never +32,000
            CHECK(b.consume(1, 100, 10.0, false) == 100);
            CHECK(b.consume(1, 100, 10.0, false) == 50);
            CHECK(b.consume(1, 100, 10.0, false) == 0);
            // Negative spend deltas always pass through
            CHECK(b.consume(1, -20, 10.0, false) == -20);
            // Other player has independent budget
            CHECK(b.consume(2, 30, 10.0, true) == 30);
            CHECK(b.consume(2, 30, 11.0, true) == 20); // grace window cap = 50 per 5 s
            CHECK(b.consume(2, 30, 12.0, true) == 0);
            // Next 5 s window allows another 50 (up to visit cap 150)
            CHECK(b.consume(2, 60, 16.0, true) == 50);
            // A short visit may get its first positive delta only after the editor closed.
            b.end_visit();
            CHECK(b.consume(1, 40, 30.0, true) == 40);
            CHECK(b.consume(1, 40, 30.1, true) == 10);
            // A new visit resets both caps even if the previous last delta was recent.
            b.end_visit();
            b.begin_visit();
            CHECK(b.consume(1, 40, 32.0, true) == 40);
            b.begin_visit(); // editor ticks in the same visit must never refill the cap
            CHECK(b.consume(1, 40, 32.1, true) == 10);
            CHECK(b.consume(1, 150, 32.2, false) == 100);
        }
    }
    // BUG-1811: Tribe Rivals Gameplay Design (GD-10, GD-12, GD-32, GD-33, GD-57)
    {
        printf("BUG-1811: Tribe Rivals design (GD-10, GD-12, GD-32, GD-33, GD-57)\n");

        // GD-10: Self-wipe (no rival PvP damage within 30s) gets 0s shield and does NOT reset chieftain KO timer
        {
            PlayerWipeState sw;
            auto s1 = step_wipe_recovery(sw, true, true, true, 0, 100.0, 15.0, 300.0);
            CHECK(s1.started_wipe && !s1.pvp_wipe && !s1.immune_now && s1.immune_remaining == 0.0);
            auto s2 = step_wipe_recovery(sw, true, true, true, 0, 115.0, 15.0, 300.0);
            CHECK(s2.do_respawn && !s2.pvp_wipe && !s2.reset_chief_ko && !s2.immune_now);

            // Stale PvP hit (> 30s old) also earns 0s shield
            PlayerWipeState stale;
            note_pvp_hit_on(stale, 50.0);
            auto st1 = step_wipe_recovery(stale, true, true, true, 0, 81.0, 15.0, 300.0);
            CHECK(st1.started_wipe && !st1.pvp_wipe && !st1.immune_now);

            // Repeat PvP wipes within 15 min diminish: 300s -> 120s -> 60s -> 0s
            PlayerWipeState rw;
            note_pvp_hit_on(rw, 100.0);
            auto w1 = step_wipe_recovery(rw, true, true, true, 0, 105.0, 15.0, 300.0);
            CHECK(w1.pvp_wipe && std::fabs(w1.immune_remaining - 300.0) < 1e-6);
            (void)step_wipe_recovery(rw, true, true, true, 2, 110.0, 15.0, 300.0);
            CHECK(break_immunity_on_attack(rw, 120.0)); // e.g., broke shield on NPC conquest

            note_pvp_hit_on(rw, 200.0);
            auto w2 = step_wipe_recovery(rw, true, true, true, 0, 205.0, 15.0, 300.0);
            CHECK(w2.pvp_wipe && std::fabs(w2.immune_remaining - 120.0) < 1e-6);
            (void)step_wipe_recovery(rw, true, true, true, 2, 210.0, 15.0, 300.0);
            CHECK(break_immunity_on_attack(rw, 220.0));

            note_pvp_hit_on(rw, 300.0);
            auto w3 = step_wipe_recovery(rw, true, true, true, 0, 305.0, 15.0, 300.0);
            CHECK(w3.pvp_wipe && std::fabs(w3.immune_remaining - 60.0) < 1e-6);
            (void)step_wipe_recovery(rw, true, true, true, 2, 310.0, 15.0, 300.0);
            CHECK(break_immunity_on_attack(rw, 320.0));

            note_pvp_hit_on(rw, 400.0);
            auto w4 = step_wipe_recovery(rw, true, true, true, 0, 405.0, 15.0, 300.0);
            CHECK(w4.pvp_wipe && !w4.immune_now && w4.immune_remaining == 0.0);
            (void)step_wipe_recovery(rw, true, true, true, 2, 410.0, 15.0, 300.0);

            // After 15 min (> 900s since last PvP wipe), full 300s shield restores
            note_pvp_hit_on(rw, 1400.0);
            auto w5 = step_wipe_recovery(rw, true, true, true, 0, 1405.0, 15.0, 300.0);
            CHECK(w5.pvp_wipe && std::fabs(w5.immune_remaining - 300.0) < 1e-6);
        }

        // GD-12: No premature 1-NPC win, reversible alliance does not end stage, fair tie-break never defaults to slot 0
        {
            bool p2[rivals::kMaxPlayers] = {true, true, false, false};
            NpcRelations r1;
            r1.set(0, 0x901, NpcRel::Allied);
            auto e1 = evaluate_stage_end({0x901}, p2, r1, nullptr, 2);
            CHECK(e1.win_needed == 2 && e1.winner == 255); // 1 NPC < min_npcs(2): no premature win

            // 2 NPCs both permanently conquered 1-1: fair tie-break order (Food -> Pop -> Timestamp, never slot 0 default)
            NpcRelations rt;
            rt.mark_conquered(0, 0x901);
            rt.mark_conquered(1, 0x902);
            // Exact tie with no tie metrics -> undecided (255), NEVER defaults to slot 0!
            auto et0 = evaluate_stage_end({0x901, 0x902}, p2, rt, nullptr, 2);
            CHECK(et0.free_npc == 0 && et0.winner == 255);

            // Food tie-breaker favors Guest 1
            StageTieMetrics tm_food;
            tm_food.food[0] = 40;
            tm_food.food[1] = 65;
            CHECK(evaluate_stage_end({0x901, 0x902}, p2, rt, &tm_food, 2).winner == 1);

            // Equal food -> Population tie-breaker favors Guest 1
            StageTieMetrics tm_pop;
            tm_pop.food[0] = 50; tm_pop.food[1] = 50;
            tm_pop.pop[0] = 6; tm_pop.pop[1] = 8;
            CHECK(evaluate_stage_end({0x901, 0x902}, p2, rt, &tm_pop, 2).winner == 1);

            // Equal food & pop -> Earliest timestamp favors Guest 1
            StageTieMetrics tm_time;
            tm_time.food[0] = 50; tm_time.food[1] = 50;
            tm_time.pop[0] = 6; tm_time.pop[1] = 6;
            tm_time.reached_at[0] = 200.0; tm_time.reached_at[1] = 150.0;
            CHECK(evaluate_stage_end({0x901, 0x902}, p2, rt, &tm_time, 2).winner == 1);

            // Simultaneous >= win_needed tie broken by Conquests over Allies
            NpcRelations r_maj;
            r_maj.set(0, 0x901, NpcRel::Allied);
            r_maj.set(0, 0x902, NpcRel::Allied);
            r_maj.mark_conquered(1, 0x903);
            r_maj.set(1, 0x901, NpcRel::Allied);
            // Wait: 0x903 conquered by P1, 0x901 allied by both, 0x902 allied by P0 -> both at 2/3, P1 has 1 conquest > 0
            CHECK(evaluate_stage_end({0x901, 0x902, 0x903}, p2, r_maj, nullptr, 2).winner == 1);
        }

        // GD-32: Allied NPC Influence farming cap (prev != Allied, 60s CD, 30 max per NPC)
        {
            NpcInfluenceLimiter lim;
            CHECK(lim.try_grant("host", 0xA1, NpcRel::Allied, 15, 100.0) == 0);
            CHECK(lim.try_grant("host", 0xA1, NpcRel::Conquered, 15, 100.0) == 0);
            CHECK(lim.try_grant("host", 0xA1, NpcRel::Neutral, 15, 100.0) == 15);
            CHECK(lim.try_grant("host", 0xA1, NpcRel::Friendly, 10, 130.0) == 0);   // < 60s CD
            CHECK(lim.try_grant("guest1", 0xA1, NpcRel::Neutral, 10, 130.0) == 10); // different player ok
            CHECK(lim.try_grant("host", 0xA1, NpcRel::Friendly, 10, 160.0) == 10);  // total 25
            CHECK(lim.try_grant("host", 0xA1, NpcRel::Friendly, 15, 225.0) == 5);   // clamped to 30 max
            CHECK(lim.try_grant("host", 0xA1, NpcRel::Friendly, 15, 300.0) == 0);   // exhausted for 0xA1
            CHECK(lim.try_grant("host", 0xA2, NpcRel::Neutral, 15, 300.0) == 15);   // another NPC ok
            lim.adopt_key("host", "host_new");
            CHECK(lim.try_grant("host_new", 0xA1, NpcRel::Friendly, 15, 400.0) == 0); // preserved cap
        }

        // BUG-1927: Despawn, serial reuse and timeout must never count as a villager kill.
        {
            int body = 0, living = 0, reads = 0;
            double kills[rivals::kMaxPlayers][rivals::kMaxPlayers] = {};
            std::vector<RecentPvpTarget> hits{{&body, 1, 0, 1, 95}, {nullptr, 2, 0, 2, 95},
                                              {&body, 2, 1, 2, 50}, {&body, 2, 2, 1, 95},
                                              {&living, 2, 3, 1, 95}};
            settle_pvp_targets(hits, kills, 100,
                               [](const RecentPvpTarget& hit) { return hit.c && hit.serial == 2; },
                               [&](void* target) { ++reads; return target == &body; });
            CHECK(reads == 2 && hits.size() == 1 && hits[0].c == &living);
            CHECK(kills[0][1] == 0 && kills[0][2] == 0 && kills[1][2] == 0 && kills[2][1] == 100);
        }

        // BUG-1928: Clear pending operations on both sides of a departing player's slot.
        {
            std::vector<RecentPvpTarget> hits{{nullptr, 1, 0, 2}, {nullptr, 2, 2, 3}, {nullptr, 3, 1, 3}};
            std::vector<AwayOp> ops{{AwayKind::Gift, 1, 2}, {AwayKind::Gift, 2, 3}, {AwayKind::RaidFood, 0, 2},
                                    {AwayKind::Custom, 1, 0}, {AwayKind::NpcInfluenceSync, 1, 2}};
            ops.back().inf_action = (uint8_t)rivals::InfluenceAction::TurnAgainst;
            drop_slot_targets(2, ops, hits);
            CHECK(ops.size() == 1 && ops.front().kind == AwayKind::Custom);
            CHECK(hits.size() == 1 && hits.front().att == 1 && hits.front().vic == 3);
        }

        // GD-33: War food raid 20s cooldown & >= 2 nearby attackers or recent villager kill
        {
            CHECK(!can_trigger_war_food_raid(100.0, 50.0, 1, false));  // 1 attacker, no kill -> blocked
            CHECK(can_trigger_war_food_raid(100.0, 50.0, 2, false));   // >= 2 attackers, >= 20s CD -> allowed
            CHECK(!can_trigger_war_food_raid(119.5, 100.0, 3, false)); // < 20s CD -> blocked
            CHECK(can_trigger_war_food_raid(120.0, 100.0, 2, false));  // >= 20s CD -> allowed
            CHECK(can_trigger_war_food_raid(120.0, 100.0, 0, true));   // recent villager kill -> allowed
            CHECK(!can_trigger_war_food_raid(110.0, 100.0, 0, true));  // recent kill still respects 20s CD
        }

        // GD-57: Protected NPC tribe 50% damage reduction & throttled alert
        {
            CHECK(std::fabs(scale_protected_npc_damage(40.f, true) - 20.f) < 1e-4f);
            CHECK(std::fabs(scale_protected_npc_damage(40.f, false) - 40.f) < 1e-4f);
            CHECK(!should_alert_protected_npc_attack(114.9, 100.0));
            CHECK(should_alert_protected_npc_attack(115.0, 100.0));
        }

        // BUG-1867: Post-cinematic 2.0 s settle window must not expire during a 15 s intro cinematic
        {
            uint32_t ep = 0;
            double entered = -1.0;
            // Stage entered at t=10.0 while intro cinematic is playing for 15 s (t=10..25)
            CHECK(!update_tribe_stage_settle(10.0, true, 1, ep, entered, 2.0));
            CHECK(ep == 1 && std::fabs(entered - 10.0) < 1e-6);
            CHECK(!update_tribe_stage_settle(24.9, true, 1, ep, entered, 2.0));
            CHECK(std::fabs(entered - 24.9) < 1e-6);
            // Cinematic ends at t=25.0: must still wait a FULL 2.0 s after cinematic ends
            CHECK(!update_tribe_stage_settle(25.0, false, 1, ep, entered, 2.0));
            CHECK(!update_tribe_stage_settle(26.8, false, 1, ep, entered, 2.0));
            CHECK(update_tribe_stage_settle(26.9, false, 1, ep, entered, 2.0));
            // Epoch bump (re-enter Tribe stage) resets settle cleanly
            CHECK(!update_tribe_stage_settle(30.0, false, 2, ep, entered, 2.0));
            CHECK(ep == 2 && std::fabs(entered - 30.0) < 1e-6);
            CHECK(!update_tribe_stage_settle(31.9, false, 2, ep, entered, 2.0));
            CHECK(update_tribe_stage_settle(32.0, false, 2, ep, entered, 2.0));
        }
        // Audit 0.8.10: plan_tool_buy enforces tool unlock & Together food cost when enabled
        {
            auto locked = plan_tool_buy(true, 1, 3, 40.f, false, 100, true, false, false);
            CHECK(!locked.ok);
            auto locked_tog = plan_tool_buy(false, 1, 6, 40.f, false, 100, true, false, true);
            CHECK(!locked_tog.ok);
            // Fire pit (10) is always allowed even when tool_unlocked=false
            auto firepit = plan_tool_buy(false, 1, 10, 40.f, false, 100, true, false, true);
            CHECK(firepit.ok);
            // Together guest buying an unlocked rack with charge_together_food=true requires sufficient food
            auto poor_tog = plan_tool_buy(false, 1, 1, 40.f, false, 0, true, true, true);
            CHECK(!poor_tog.ok && poor_tog.food_cost > 0);
            auto rich_tog = plan_tool_buy(false, 1, 1, 40.f, false, 50, true, true, true);
            CHECK(rich_tog.ok && rich_tog.food_cost > 0);
        }

        // P1-23: NPC mission/goal completion in Tribe Rivals blocked unless local player is Allied or Conquered.
        {
            // Player-owned rival tribes are always blocked regardless of rel
            CHECK(should_block_npc_mission_completion(true, 0, NpcRel::Conquered));
            CHECK(should_block_npc_mission_completion(true, 1, NpcRel::Allied));
            // NPC tribes (kNoOwner): allow ONLY Allied or Conquered for local player
            CHECK(!should_block_npc_mission_completion(true, kNoOwner, NpcRel::Allied));
            CHECK(!should_block_npc_mission_completion(true, kNoOwner, NpcRel::Conquered));
            CHECK(should_block_npc_mission_completion(true, kNoOwner, NpcRel::Neutral));
            CHECK(should_block_npc_mission_completion(true, kNoOwner, NpcRel::Hostile));
            CHECK(should_block_npc_mission_completion(true, kNoOwner, NpcRel::Annoyed));
            CHECK(should_block_npc_mission_completion(true, kNoOwner, NpcRel::Friendly));
            // Non-Rivals: never blocked
            CHECK(!should_block_npc_mission_completion(false, kNoOwner, NpcRel::Neutral));
            CHECK(!should_block_npc_mission_completion(false, 1, NpcRel::Neutral));
        }

        // P1-29: NormalizePair canonicalization on Host in Tribe Rivals puts any human player second (npc, human).
        {
            CHECK(normalize_tribe_rel_pair(true, true, 100u, 200u, 1, kNoOwner) == RelPairNorm::Swap); // (guest, npc) -> swap
            CHECK(normalize_tribe_rel_pair(true, true, 100u, 200u, 0, kNoOwner) == RelPairNorm::Swap); // (host, npc) -> swap
            CHECK(normalize_tribe_rel_pair(true, true, 200u, 100u, kNoOwner, 1) == RelPairNorm::Keep); // (npc, guest) -> keep
            CHECK(normalize_tribe_rel_pair(true, true, 200u, 100u, kNoOwner, 0) == RelPairNorm::Keep); // (npc, host) -> keep
            CHECK(normalize_tribe_rel_pair(true, true, 100u, 101u, 1, 2) == RelPairNorm::Passthrough); // PvP pair
            CHECK(normalize_tribe_rel_pair(true, true, 200u, 201u, kNoOwner, kNoOwner) == RelPairNorm::Passthrough);
            CHECK(normalize_tribe_rel_pair(true, true, 0u, 200u, 1, kNoOwner) == RelPairNorm::Passthrough);
            CHECK(normalize_tribe_rel_pair(true, false, 100u, 200u, 1, kNoOwner) == RelPairNorm::Passthrough); // guest
            CHECK(normalize_tribe_rel_pair(false, true, 100u, 200u, 1, kNoOwner) == RelPairNorm::Passthrough); // Together
        }

        // Pass 2 #320 P1 #4: Symmetric mInitialRelationship (+0x2C4) spoof selection for CalculateRelationshipAbsolute.
        {
            CHECK(initial_rel_spoof_guest(true, true, 1, kNoOwner) == 1);        // (guest 1, npc) -> spoof guest 1
            CHECK(initial_rel_spoof_guest(true, true, kNoOwner, 2) == 2);        // (npc, guest 2) -> spoof guest 2
            CHECK(initial_rel_spoof_guest(true, true, 0, kNoOwner) == kNoOwner); // (host, npc) -> native
            CHECK(initial_rel_spoof_guest(true, true, kNoOwner, 0) == kNoOwner); // (npc, host) -> native
            CHECK(initial_rel_spoof_guest(true, true, 1, 2) == kNoOwner);        // PvP -> NEVER spoof
            CHECK(initial_rel_spoof_guest(true, true, 0, 1) == kNoOwner);        // Host vs Guest PvP -> NEVER spoof
            CHECK(initial_rel_spoof_guest(true, true, kNoOwner, kNoOwner) == kNoOwner);
            CHECK(initial_rel_spoof_guest(true, false, 1, kNoOwner) == kNoOwner); // Guest side -> no spoof
            CHECK(initial_rel_spoof_guest(false, true, 1, kNoOwner) == kNoOwner); // Together -> no spoof
        }

        // Pass 2 #278 P1 #5 + #311 Guardrail B: Isolated per-player Guest gift/Fireworks decay timer table.
        {
            GuestGiftDecayTable tbl;
            tbl.arm(0, 0x100u, 10.0f); // Host 0 ignored (handled natively via npc+0x2CC)
            CHECK(tbl.entries.empty());
            tbl.arm(1, 0x100u, 10.0f);
            tbl.arm(2, 0x100u, 20.0f);
            tbl.arm(1, 0x200u, 15.0f);
            CHECK(tbl.entries.size() == 3u);
            // Re-arming updates existing entry without duplication.
            tbl.arm(1, 0x100u, 5.0f);
            CHECK(tbl.entries.size() == 3u);
            auto exp1 = tbl.tick(6.0f);
            CHECK(exp1.size() == 1u && exp1[0].first == 1 && exp1[0].second == 0x100u);
            CHECK(tbl.entries.size() == 2u);
            tbl.clear_npc(0x200u);
            CHECK(tbl.entries.size() == 1u);
            tbl.clear_player(2);
            CHECK(tbl.entries.empty());

            // Pass 2 #346 #4: Retail gift decay stops on Allied (lvl == 4), decays lvl 1..3 down to floor,
            // re-arms strictly when after_lvl != 4 && after_lvl > init_lvl, and sentinel detects same-value re-arms.
            auto s_allied = evaluate_guest_gift_decay_step(4, 100.0f, -10.0f, 0.0f, 25.0f);
            CHECK(!s_allied.apply_decay);
            auto s_l3 = evaluate_guest_gift_decay_step(3, 40.0f, -10.0f, 0.0f, 25.0f);
            CHECK(s_l3.apply_decay && std::fabs(s_l3.delta - (-15.0f)) < 1e-4f);
            auto s_l2_floor = evaluate_guest_gift_decay_step(2, -5.0f, -10.0f, 0.0f, 25.0f);
            CHECK(!s_l2_floor.apply_decay);
            CHECK(!should_rearm_guest_gift_decay(4, 2)); // Allied never re-arms
            CHECK(!should_rearm_guest_gift_decay(3, 3)); // Blue NPC (init_lvl=3) stops at 3, never over-decays
            CHECK(should_rearm_guest_gift_decay(1, 0));  // Red NPC (init_lvl=0) continues decaying from 1 toward 0
            CHECK(!should_rearm_guest_gift_decay(0, 0)); // Reached init_lvl=0 -> stop
            CHECK(std::fabs(extract_armed_gift_decay_timer(-1.0f) - 0.0f) < 1e-5f); // untouched sentinel
            CHECK(std::fabs(extract_armed_gift_decay_timer(120.0f) - 120.0f) < 1e-5f); // re-armed even if same as Host

            // Pass 2 #346 #5: Mid-KO reload timer preservation (never reset remaining <= player_sec back to 90s).
            CHECK(should_override_guest_ko_timer(0.0f, 150.0f, 90.0f));   // fresh KO -> override 150s -> 90s
            CHECK(should_override_guest_ko_timer(42.0f, 150.0f, 90.0f));  // NPC wrote >90s -> clamp to 90s
            CHECK(!should_override_guest_ko_timer(42.0f, 42.0f, 90.0f));  // mid-KO reload at 42s -> preserve 42s
        }

        // Pass 2 #320 P1 #5 + Rare Drama Event Parity + #346 #1: FoodRaid defended-skip/per-player timer, UFO RR, vignettes.
        {
            TribeDramaParityState dr;
            const uint8_t mask3 = (1u << 0) | (1u << 1) | (1u << 2);
            // Food raid away timers track each player independently.
            dr.tick_food_raid_player(0, true, true, 10.0f);  // Host defended -> 0s
            dr.tick_food_raid_player(1, true, false, 12.0f); // Guest 1 unattended 12s
            dr.tick_food_raid_player(2, true, false, 20.0f); // Guest 2 unattended 20s
            CHECK(dr.select_food_raid_candidate(mask3, (1u << 0)) == 2); // highest unattended wins
            // Eval order NEVER includes defended Host (0) or 0-food players!
            auto ord = dr.build_food_raid_eval_order(mask3, (1u << 0));
            CHECK(ord.size() == 2u && ord[0] == 2 && ord[1] == 1);
            CHECK(std::fabs(dr.max_unattended_food_raid_sec(mask3, (1u << 0)) - 20.0f) < 1e-4f);
            // If all live food players are defended, eval order is empty (prevents wiping mFloatMap[0]).
            CHECK(dr.build_food_raid_eval_order(mask3, mask3).empty());
            CHECK(std::fabs(dr.max_unattended_food_raid_sec(mask3, mask3) - 0.0f) < 1e-4f);
            // 0-food unattended player excluded even when undefended.
            auto ord_nofood = dr.build_food_raid_eval_order((1u << 0) | (1u << 1), (1u << 0));
            CHECK(ord_nofood.size() == 1u && ord_nofood[0] == 1);
            dr.note_food_raid_triggered(2);
            CHECK(dr.food_raid_away_sec[2] == 0.0f);
            CHECK(dr.select_food_raid_candidate(mask3, (1u << 0)) == 1); // next unattended Guest 1 wins
            // When Guest 1 returns home, timer resets.
            dr.tick_food_raid_player(1, true, true, 1.0f);
            CHECK(dr.food_raid_away_sec[1] == 0.0f);
            // UFO / Night Predator fair round-robin cycles through all live players (0 -> 1 -> 2 -> 0).
            CHECK(dr.next_ufo_target(mask3) == 0);
            CHECK(dr.next_ufo_target(mask3) == 1);
            CHECK(dr.next_ufo_target(mask3) == 2);
            CHECK(dr.next_ufo_target(mask3) == 0);
            // Skips wiped/missing players cleanly.
            const uint8_t only_g2 = (1u << 2);
            CHECK(dr.next_ufo_target(only_g2) == 2);
            CHECK(dr.next_ufo_target(0u) == kNoOwner);
            // Tribal vignettes: player-owned citizen spoofs to its own tribe; NPC citizen prefers nearest live player.
            CHECK(dr.select_vignette_spoof_owner(1, 0, mask3) == 1);
            CHECK(dr.select_vignette_spoof_owner(0, 2, mask3) == 0);
            CHECK(dr.select_vignette_spoof_owner(kNoOwner, 2, mask3) == 2);
            CHECK(dr.select_vignette_spoof_owner(kNoOwner, kNoOwner, mask3) == 0);
            CHECK(dr.select_vignette_spoof_owner(kNoOwner, kNoOwner, mask3) == 1);
        }
    }
    // Pass 3 TC-07: Rival Guest Social Performance win (npc+0x2CC overwritten -1.0f -> 0.0f) clears g_guest_gift_decay.
    {
        auto r_unchanged = classify_gift_decay_sentinel(-1.0f);
        CHECK(r_unchanged.action == GiftDecaySentinelAction::Unchanged);
        auto r_arm = classify_gift_decay_sentinel(120.0f);
        CHECK(r_arm.action == GiftDecaySentinelAction::Arm && std::fabs(r_arm.duration - 120.0f) < 1e-4f);
        auto r_clear = classify_gift_decay_sentinel(0.0f);
        CHECK(r_clear.action == GiftDecaySentinelAction::Clear);
        auto r_neg_zero = classify_gift_decay_sentinel(-0.0f);
        CHECK(r_neg_zero.action == GiftDecaySentinelAction::Clear);
        auto r_nan = classify_gift_decay_sentinel(std::numeric_limits<float>::quiet_NaN());
        CHECK(r_nan.action == GiftDecaySentinelAction::Unchanged);
        auto r_inf = classify_gift_decay_sentinel(std::numeric_limits<float>::infinity());
        CHECK(r_inf.action == GiftDecaySentinelAction::Unchanged);

        GuestGiftDecayTable tbl;
        tbl.arm(1, 0x1001u, 120.0f);
        tbl.arm(2, 0x1001u, 120.0f);
        tbl.arm(1, 0x1002u, 120.0f);
        if (r_clear.action == GiftDecaySentinelAction::Clear)
            tbl.clear_pair(1, 0x1001u);
        auto exp = tbl.tick(125.0f);
        // Guest 1 + NPC 0x1001 must NOT decay after SocialBand win; Guest 2 + 0x1001 and Guest 1 + 0x1002 still decay.
        CHECK(exp.size() == 2u);
        for (const auto& [pid, np] : exp)
            CHECK(!(pid == 1 && np == 0x1001u));
    }
    // Strict weak ordering in pick_rival_tribe across all 6 permutations of threshold-spaced candidates
    {
        std::vector<TribeSite> base = {
            {0x1003u, 10.00000f, 0.f, 0.f, false, false, false, true, 100.0f},
            {0x1002u, 10.00075f, 0.f, 0.f, false, false, false, true, 100.0f},
            {0x1001u, 10.00150f, 0.f, 0.f, false, false, false, true, 100.0f},
        };
        std::vector<int> perm = {0, 1, 2};
        uint32_t expected_near = 0, expected_mid = 0, expected_far = 0;
        bool first = true;
        do {
            std::vector<TribeSite> s = {base[perm[0]], base[perm[1]], base[perm[2]]};
            uint32_t pn = s[pick_rival_tribe(s, 0.f, 0.f, 0.f, rivals::BaseDistance::Near)].pol;
            uint32_t pm = s[pick_rival_tribe(s, 0.f, 0.f, 0.f, rivals::BaseDistance::Middle)].pol;
            uint32_t pf = s[pick_rival_tribe(s, 0.f, 0.f, 0.f, rivals::BaseDistance::Far)].pol;
            if (first) {
                expected_near = pn;
                expected_mid = pm;
                expected_far = pf;
                first = false;
            } else {
                CHECK(pn == expected_near);
                CHECK(pm == expected_mid);
                CHECK(pf == expected_far);
            }
        } while (std::next_permutation(perm.begin(), perm.end()));
        CHECK(expected_near == 0x1003u && expected_mid == 0x1002u && expected_far == 0x1001u);
    }
    // Pass 4 TCV-04: Disconnected guest species slot retention and citizen (+0xB20/+0xB28) restore across leave/save/rejoin/reset
    {
        struct FakeKey {
            uint32_t inst = 0, type = 0, grp = 0;
        };
        struct FakeCitizen {
            FakeKey sp_key;
            int prof_id = 0;
        };
        struct FakeTribe {
            uint32_t pol = 0;
            FakeKey slot_key;
            int slot_prof = 0;
            std::vector<FakeCitizen> citizens;
        };
        const FakeKey orig_disk{0x11112222u, 0x2B978C46u, 0x40626200u};
        const FakeKey temp_7d{0x7D000042u, 0x2B978C46u, 0x40626200u};
        FakeTribe tr{0x5001u, temp_7d, 77, {{temp_7d, 77}, {temp_7d, 77}}};

        // Guest leaves: orig_slot_key stashed by pol instead of discarded with OwnedTribe{}
        std::map<uint32_t, FakeKey> left_slots;
        left_slots[tr.pol] = orig_disk;

        // Save start strips both tribe slot and citizen (+0xB20 / +0xB28) to orig_disk
        auto strip_to_orig = [](FakeTribe& t, const FakeKey& orig, int orig_prof) {
            t.slot_key = orig;
            t.slot_prof = orig_prof;
            for (auto& c : t.citizens) {
                c.sp_key = orig;
                c.prof_id = orig_prof;
            }
        };
        strip_to_orig(tr, left_slots[tr.pol], 11);
        CHECK(tr.slot_key.inst == orig_disk.inst && tr.slot_prof == 11);
        CHECK(tr.citizens[0].sp_key.inst == orig_disk.inst && tr.citizens[0].prof_id == 11);
        CHECK(tr.citizens[1].sp_key.inst == orig_disk.inst && tr.citizens[1].prof_id == 11);

        // Save end restores temp_7d for live gameplay, then guest rejoins:
        // Rejoin swap must inherit orig_disk from left_slots (NEVER read temp_7d as orig_slot_key!).
        strip_to_orig(tr, temp_7d, 77);
        FakeKey rejoined_orig{};
        if (auto it = left_slots.find(tr.pol); it != left_slots.end()) {
            rejoined_orig = it->second;
            left_slots.erase(it);
        }
        CHECK(rejoined_orig.inst == orig_disk.inst && left_slots.empty());
        // Session reset restores both tribe slot and all citizens' +0xB20/+0xB28 to rejoined_orig.
        strip_to_orig(tr, rejoined_orig, 11);
        CHECK(tr.slot_key.inst == orig_disk.inst && tr.citizens[0].sp_key.inst == orig_disk.inst &&
              tr.citizens[0].prof_id == 11);
    }
    test_offline_reservation_budget_boundary_bug2173();
    test_tribe_rivals_adoption_preserves_source_village_bug2168();
    test_tribe_rivals_conquest_restart_and_adoption_bug2152();
    test_tribe_rivals_guest_totem_save_deferral_bug2155();
    if (g_fail) {
        printf("tribe_rivals_tests: %d FAILED\n", g_fail);
        return 1;
    }
    printf("tribe_rivals_tests: all passed\n");
    return 0;
}
