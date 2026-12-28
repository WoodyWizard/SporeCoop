// Native tests of party_difficulty_logic.h (WP-D1 of 0.7.17, BUG-1473): the percentage of all.party_difficulty (the
// fixed values and auto by the players), the scaling of a hit by its sides, the hits to kill, and the setting's row
// (make test, under ASan / UBSan).
#include <cmath>
#include <cstdio>
#include <string>

#define PARTY_DIFFICULTY_PURE_HELPERS_ONLY
#include "party_difficulty.h"
#undef PARTY_DIFFICULTY_PURE_HELPERS_ONLY
#include "settings_core.h"
#include "modes.h"
#include "game.h"

static int g_fail = 0;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                             \
        }                                                         \
    } while (0)

using namespace party;

static bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

static void percents()
{
    for (int n = 1; n <= 4; n++) {
        CHECK(percent(k100, n) == 100);
        CHECK(percent(k125, n) == 125);
        CHECK(percent(k150, n) == 150);
        CHECK(percent(k200, n) == 200);
        CHECK(percent(k250, n) == 250);
        CHECK(percent(k300, n) == 300);
    }
    // BUG-2076: auto scales from 2 players upward (+35 % per extra player, capped at 200 %)
    CHECK(percent(kAuto, 1) == 100 && percent(kAuto, 2) == 135);
    CHECK(percent(kAuto, 3) == 170 && percent(kAuto, 4) == 200);
    CHECK(percent(kAuto, 8) == kAutoMaxPercent); // capped at auto max (200 %)
    CHECK(percent(-1, 3) == 100 && percent(9, 3) == 100); // unknown value: solo balance
}

static void scaling()
{
    // 150 %: an NPC takes 1.5 times the hits, its hits deal 1.5 times
    CHECK(near(scale(30.f, Side::Npc, Side::Player, 150), 20.f));
    CHECK(near(scale(10.f, Side::Player, Side::Npc, 150), 15.f));
    // 250 % & 300 % tiers (BUG-2076)
    CHECK(near(scale(50.f, Side::Npc, Side::Player, 250), 20.f));
    CHECK(near(scale(10.f, Side::Player, Side::Npc, 250), 25.f));
    CHECK(near(scale(30.f, Side::Npc, Side::Player, 300), 10.f));
    CHECK(near(scale(10.f, Side::Player, Side::Npc, 300), 30.f));
    // the other hits stay the game's
    CHECK(scale(10.f, Side::Npc, Side::Npc, 150) == 10.f);
    CHECK(scale(10.f, Side::Player, Side::Player, 150) == 10.f); // friendly fire, the Rivals' fights
    CHECK(scale(10.f, Side::Player, Side::Other, 150) == 10.f);  // no attacker: a fall, the sea
    CHECK(scale(10.f, Side::Other, Side::Player, 200) == 10.f);
    // 100 % (and the switch off, which reads 100) is exactly the game's damage
    for (float d : {0.1f, 5.f, 1e6f})
        CHECK(scale(d, Side::Npc, Side::Player, 100) == d && scale(d, Side::Player, Side::Npc, 100) == d);
    // nothing odd passes through changed
    CHECK(scale(0.f, Side::Npc, Side::Player, 200) == 0.f);
    CHECK(scale(-3.f, Side::Player, Side::Npc, 200) == -3.f);
    CHECK(std::isnan(scale(NAN, Side::Player, Side::Npc, 200)));
    CHECK(scale(10.f, Side::Player, Side::Npc, 0) == 10.f);
    // the two directions are inverse: a player's hit and an NPC's answer at the same setting
    CHECK(near(scale(scale(12.f, Side::Npc, Side::Player, 125), Side::Player, Side::Npc, 125), 12.f));

    // BUG-2076: fractional integer accumulator (Civ religious conversion & Cell bites)
    {
        float carry = 0.0f;
        int sum = 0;
        for (int i = 0; i < 3; i++)
            sum += scale_int_accum(1, Side::Npc, Side::Player, 150, carry);
        CHECK(sum == 2); // 3 ticks * (1 / 1.5) = exact 2 (never stalls at 0)
        CHECK(near(carry, 0.0f));

        carry = 0.0f;
        int npc_sum = 0;
        for (int i = 0; i < 2; i++)
            npc_sum += scale_int_accum(1, Side::Player, Side::Npc, 150, carry);
        CHECK(npc_sum == 3); // 2 ticks * 1.5 = exact 3 (1 then 2)
        CHECK(near(carry, 0.0f));

        carry = 0.0f;
        CHECK(scale_int_accum(1, Side::Player, Side::Npc, 200, carry) == 2);
        CHECK(scale_int_accum(1, Side::Player, Side::Npc, 300, carry) == 3);
        CHECK(scale_int_accum(1, Side::Npc, Side::Npc, 200, carry) == 1); // NPC vs NPC unchanged
    }

    // BUG-2076: Cell NPC HP scaling (leaves 1-HP food specks untouched, scales combat creatures >= 2 HP)
    {
        CHECK(scale_cell_npc_hp(1, 200) == 1);
        CHECK(scale_cell_npc_hp(3, 100) == 3);
        CHECK(scale_cell_npc_hp(3, 135) == 4);
        CHECK(scale_cell_npc_hp(3, 170) == 5);
        CHECK(scale_cell_npc_hp(3, 200) == 6);
        CHECK(scale_cell_npc_hp(4, 300) == 12);
        CHECK(scale_cell_npc_hp(10, 300) == kCellNpcMaxScaledHp); // safely capped
    }
}

static void kills()
{
    CHECK(hits_to_kill(100.f, 25.f, 100) == 4);
    CHECK(hits_to_kill(100.f, 25.f, 150) == 6);
    CHECK(hits_to_kill(100.f, 25.f, 200) == 8);
    CHECK(hits_to_kill(100.f, 25.f, 250) == 10);
    CHECK(hits_to_kill(100.f, 25.f, 300) == 12);
    CHECK(hits_to_kill(100.f, 30.f, 125) == 5); // 24 per hit
    CHECK(hits_to_kill(0.f, 25.f, 150) == 0 && hits_to_kill(100.f, 0.f, 150) == 0);
}

static void setting_row()
{
    using namespace settings;
    const Def& d = kDefs[kPartyDifficulty];
    CHECK(std::string(d.key) == "all.party_difficulty" && std::string(d.group) == "All stages");
    // GD-65 (BUG-1817) + BUG-2076: live-adjustable in Together, suppressed in Rivals, defaults to auto, max 300%.
    CHECK(d.scope == Scope::Live && d.min == 0 && d.max == kChoiceMax && !d.ini && d.off_in_rivals);
    CHECK(suppressed_in_rivals(kPartyDifficulty, true) && !suppressed_in_rivals(kPartyDifficulty, false));
    CHECK(d.def == kPartyDifficultyDefault && kPartyDifficultyDefault == kDefaultChoice);
    CHECK(kDefaultChoice == kAuto);
    CHECK(can_set(kPartyDifficulty, true, true) == Refusal::None);  // live Host toggle works mid-session
    CHECK(can_set(kPartyDifficulty, false, true) == Refusal::Guest);
    CHECK(value_text(kPartyDifficulty, k100) == "100 %" && value_text(kPartyDifficulty, k150) == "150 %" &&
          value_text(kPartyDifficulty, kAuto) == "auto" && value_text(kPartyDifficulty, k250) == "250 %" &&
          value_text(kPartyDifficulty, k300) == "300 %");
    int v = -1;
    CHECK(parse_value(kPartyDifficulty, "auto", v) && v == kAuto);
    CHECK(parse_value(kPartyDifficulty, "150_%", v) && v == k150);
    CHECK(parse_value(kPartyDifficulty, "250_%", v) && v == k250);
    CHECK(parse_value(kPartyDifficulty, "300_%", v) && v == k300);
    CHECK(parse_value(kPartyDifficulty, "2", v) && v == k150);
    CHECK(parse_value(kPartyDifficulty, "5", v) && v == k250);
    CHECK(parse_value(kPartyDifficulty, "6", v) && v == k300);
    CHECK(!parse_value(kPartyDifficulty, "150", v)); // a percentage is not a value: the names or 0..6
    CHECK(parse_value(kPartyDifficulty, "default", v) && v == kPartyDifficultyDefault);
    // solo stays 100%, 2-player auto scales to 135%
    CHECK(percent(k100, 2) == 100 && percent(kAuto, 1) == 100 && percent(kAuto, 2) == 135);
    // GD-65 (BUG-1817) + BUG-2076: Host scales all stages; Guest also scales Cell, Space & GA when players > 1.
    constexpr uint32_t kCell = 0x1654C00u, kSpace = 0x1654C05u, kScenario = 0x1654C06u, kCreature = 0x1654C01u;
    CHECK(active_for_role(true, false, 2, kCreature, kSpace, kScenario, false, kCell));
    CHECK(!active_for_role(false, true, 2, kCreature, kSpace, kScenario, false, kCell));
    CHECK(active_for_role(false, true, 2, kCell, kSpace, kScenario, false, kCell));
    CHECK(!active_for_role(false, true, 1, kCell, kSpace, kScenario, false, kCell));
    CHECK(active_for_role(false, true, 2, kSpace, kSpace, kScenario, false, kCell));
    CHECK(active_for_role(false, true, 3, kScenario, kSpace, kScenario, false, kCell));
    CHECK(!active_for_role(false, true, 1, kSpace, kSpace, kScenario, false, kCell));
    // BUG-1850: Guests also scale Creature/Tribe/Civ during away_local_play.
    CHECK(active_for_role(false, true, 2, kCreature, kSpace, kScenario, true, kCell));
    // BUG-1850: all.dna_pace is Scope::Live; all.shared_dna allows live Host toggles between 0 and 1
    // while keeping transitions into/out of 2 (own progress) session-scoped.
    CHECK(kDefs[kDnaPace].scope == Scope::Live);
    CHECK(kDefs[kSharedDna].scope == Scope::Live);
    CHECK(can_set(kDnaPace, true, true) == Refusal::None);
    CHECK(can_set(kDnaPace, false, true) == Refusal::Guest);
    CHECK(can_set(kSharedDna, true, true, 0, 1) == Refusal::None);
    CHECK(can_set(kSharedDna, true, true, 1, 0) == Refusal::None);
    CHECK(can_set(kSharedDna, true, true, 0, 2) == Refusal::SessionStarted);
    CHECK(can_set(kSharedDna, true, true, 2, 0) == Refusal::SessionStarted);
    CHECK(can_set(kSharedDna, true, false, 0, 2) == Refusal::None);
}

static void scenario_difficulty()
{
    // Space Rivals GA: always suppressed to 100% regardless of choice or captain count
    CHECK(scenario_percent(kAuto, 4, true) == 100);
    CHECK(scenario_percent(k200, 3, true) == 100);
    CHECK(scenario_percent(k300, 2, true) == 100);

    // Solo captain running GA inside a multi-player session: always 100% (symmetric with adventure_party_percent)
    CHECK(scenario_percent(kAuto, 1, false) == 100);
    CHECK(scenario_percent(k200, 1, false) == 100);
    CHECK(scenario_percent(k300, 0, false) == 100);

    // Co-op GA Together: auto uses +25% per extra GA captain (2p=125, 3p=150, 4p=175, 5p+=200)
    CHECK(scenario_percent(kAuto, 2, false) == 125);
    CHECK(scenario_percent(kAuto, 3, false) == 150);
    CHECK(scenario_percent(kAuto, 4, false) == 175);
    CHECK(scenario_percent(kAuto, 5, false) == 200);
    CHECK(scenario_percent(kAuto, 8, false) == 200);

    // Co-op GA Together fixed tiers
    CHECK(scenario_percent(k100, 2, false) == 100);
    CHECK(scenario_percent(k125, 2, false) == 125);
    CHECK(scenario_percent(k150, 3, false) == 150);
    CHECK(scenario_percent(k200, 2, false) == 200);
    CHECK(scenario_percent(k250, 2, false) == 250);
    CHECK(scenario_percent(k300, 2, false) == 300);
}

static void* registered_ship;
void game::puppet_unregister(void* u)
{
    CHECK(u == registered_ship);
    registered_ship = nullptr;
}

static void test_mission_claim_during_despawn()
{
    int ship;
    registered_ship = &ship;
    static std::vector<modes::Retired> retired;
    game::DestroyQueue queue;
    queue.entries[&ship] = {{&ship, 23, 0x18EBADCu}, {}, false, true, nullptr, [](void* u) {
        modes::retire_mission_ship(u, 23, retired);
        return true;
    }};
    int destroyed = 0;
    queue.drain([] { return game::WorldToken{}; }, [](auto) { return true; }, [](auto) {},
                [&](auto) { ++destroyed; return true; });
    CHECK(queue.entries.empty() && !destroyed);
    CHECK(retired.size() == 1 && retired[0].u == &ship && retired[0].serial == 23);
    CHECK(!registered_ship);
}

static void test_forget_puppets()
{
    static int released;
    modes::Adapter a{};
    a.despawn = [](void*) { ++released; };
    int marker;
    for (uint32_t mode : {modes::kTribe, modes::kCiv, modes::kCreature, modes::kCell, modes::kScenario, modes::kSpace}) {
        a.mode = mode;
        const modes::Adapter* adapter = &a;
        void* puppet = &marker;
        int before = released;
        modes::forget_puppet(adapter, puppet);
        modes::forget_puppet(adapter, puppet);
        CHECK(!puppet && !adapter);
        CHECK(released == before + (mode == modes::kTribe || mode == modes::kCiv));
    }
}

static void test_first_pose()
{
    for (auto mode : {modes::kCreature, modes::kSpace}) {
        modes::PuppetSpawn req{{}, mode, 9, 4, 2};
        req.pose.flags = net::PF_IN_WORLD | net::PF_RUNNING | net::PF_SNEAKING;
        req.pose.health = 28;
        req.pose.pos.x = 42;
        for (auto join : {2u, 3u}) {
            int drives = 0;
            bool made = false;
            req.spawn_and_drive([&](const auto&) { made = true; },
                                [&] { return made && req.current(mode, 9, 4, join); },
                                [&](const net::PlayerState& pose) {
                                    ++drives;
                                    CHECK(pose.health == 28 && pose.pos.x == 42);
                                    CHECK((pose.flags & net::PF_RUNNING) && (pose.flags & net::PF_SNEAKING));
                                });
            CHECK(made && drives == (join == 2));
        }
    }
}

static void test_puppet_spawns()
{
    static modes::PuppetSpawns spawns;
    static void (*task)(void*);
    static int posts, created;
    static float last_x;
    auto post = [](void (*fn)(void*), void*) { task = fn; ++posts; };
    auto drain = [](void*) {
        for (auto& [id, req] : spawns.take()) {
            CHECK(req.current(modes::kCreature, 9, 4, 2));
            CHECK(!req.current(modes::kCell, 9, 4, 2));
            CHECK(!req.current(modes::kCreature, 8, 4, 2));
            CHECK(!req.current(modes::kCreature, 9, 5, 2));
            CHECK(!req.current(modes::kCreature, 9, 4, 3));
            ++created;
            last_x = req.pose.pos.x;
        }
    };
    modes::PuppetSpawn req{{}, modes::kCreature, 9, 4, 2};
    spawns.request(1, req, post, drain);
    req.pose.pos.x = 6.f;
    spawns.request(1, req, post, drain);
    spawns.request(2, req, post, drain);
    CHECK(created == 0 && posts == 1 && task);
    spawns.cancel(2);
    CHECK(spawns.size() == 1 && spawns.count(1));
    if (task)
        task(nullptr);
    CHECK(created == 1 && last_x == 6.f && spawns.size() == 0);
    spawns.request(1, req, post, drain);
    spawns.clear();
    if (task)
        task(nullptr);
    CHECK(created == 1);
}

int main()
{
    test_mission_claim_during_despawn();
    test_first_pose();
    test_puppet_spawns();
    test_forget_puppets();
    percents();
    scaling();
    kills();
    setting_row();
    scenario_difficulty();
    printf("party_tests: %s (%d failures)\n", g_fail ? "FAIL" : "ok", g_fail);
    return g_fail ? 1 : 0;
}
