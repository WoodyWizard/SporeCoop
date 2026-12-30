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
#include "net/lobby.h"
#include "role_logic.h"
#include "i18n.h"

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

    // BUG-2156: all 5 locales' party difficulty help matches i18n::format_party_difficulty_help() and reflects
    // both ordinary Together scaling (135%/170%/200%) and Adventure scaling by active captains (125%/150%/175%).
    const auto& def = settings::kDefs[settings::kPartyDifficulty];
    for (int li = 0; li < 5; li++) {
        const std::string tip = i18n::setting_help(def.key, def.help, (i18n::Lang)li);
        CHECK(tip == i18n::format_party_difficulty_help((i18n::Lang)li));
        CHECK(tip.find("125%") != std::string::npos && tip.find("150%") != std::string::npos &&
              tip.find("175%") != std::string::npos);
        CHECK(tip.find("135%") != std::string::npos && tip.find("170%") != std::string::npos &&
              tip.find("200%") != std::string::npos && tip.find("100%") != std::string::npos);
    }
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

static void test_bug2163_reclaim_cooldown_sync()
{
    using namespace role_logic;
    // Simulates host + guest trackers with independent clocks (clock skew) and MSG_LOBBY wire transport.
    struct PeerPair {
        RoleTracker host;
        RoleTracker guest;
        ClientRoleSync sync;
        uint8_t host_role = 0;
        uint8_t guest_role = 0;
        bool modern_host = true;

        void join(const std::string& key, double t_host, double t_guest)
        {
            host_role = 0;
            guest_role = 0;
            host.on_join(1, key);
            guest.reset();
            sync.reset();
            guest.on_join(1, key);
            deliver_lobby(key, t_host, t_guest);
        }

        void rejoin(const std::string& key, double t_host, double t_guest)
        {
            host.on_leave(1);
            join(key, t_host, t_guest);
        }

        int guest_cooldown_left(double t_guest) const
        {
            return sync.effective_cooldown_left(guest, 1, /*is_client=*/true, t_guest);
        }

        void deliver_lobby(const std::string& key, double t_host, double t_guest)
        {
            net::Writer w;
            std::vector<net::LobbyEntry> entries;
            entries.push_back({0, false, 0, 0, 0});
            entries.push_back({1, false, 20, host_role, host.last_ack_of(1)});
            net::write_lobby(w, entries, /*fix=*/true, /*write_acks=*/true);
            if (modern_host) {
                std::vector<LobbyRoleTail> tail;
                tail.push_back(host.lobby_tail_of(0, t_host));
                tail.push_back(host.lobby_tail_of(1, t_host));
                write_lobby_role_tail(w, tail);
            }

            // Verify legacy readers (which stop after role_ack) still decode cleanly.
            {
                net::Reader lr(w.data.data(), w.data.size());
                std::vector<net::LobbyEntry> ld;
                bool lroles = false, lacks = false;
                CHECK(net::read_lobby(lr, ld, lroles, /*fix=*/true, &lacks));
                CHECK(lroles && lacks && ld.size() == 2 && ld[1].role == host_role);
            }

            net::Reader r(w.data.data(), w.data.size());
            std::vector<net::LobbyEntry> decoded;
            bool has_roles = false, has_acks = false;
            CHECK(net::read_lobby(r, decoded, has_roles, /*fix=*/true, &has_acks));
            CHECK(has_roles && has_acks);
            std::vector<LobbyRoleTail> tail_in;
            const bool has_tail = read_lobby_role_tail(r, decoded.size(), tail_in);
            CHECK(has_tail == modern_host);
            for (size_t i = 0; i < decoded.size(); i++) {
                if (decoded[i].id != 1)
                    continue;
                uint8_t resolved = decoded[i].role;
                const LobbyRoleTail my_tail = has_tail ? tail_in[i] : LobbyRoleTail{};
                sync.apply_lobby_update(guest, 1, key, decoded[i].role, decoded[i].role_ack, has_acks, has_tail,
                                        my_tail, t_guest, resolved);
                guest_role = resolved;
            }
        }

        bool guest_pick(const std::string& key, uint8_t want, double t_host, double t_guest, bool& sent_out)
        {
            sent_out = false;
            uint16_t seq = 0;
            int rem = 0;
            if (!sync.prepare_local_change(guest, 1, key, guest_role, want, /*is_client=*/true, t_guest, seq, rem))
                return false;
            guest_role = want;
            sent_out = true;
            int hrem = 0;
            if (host.try_change(1, key, want, t_host, seq, &hrem))
                host_role = want;
            deliver_lobby(key, t_host, t_guest);
            return guest_role == want && host_role == want;
        }
    };

    // 1. Regression (BUG-2163): pick military at t_host=100 (guest clock skewed +500), reconnect at t_host=200
    // (guest clock reset to 10 after restart) and reclaim military; at t_host=221 / t_guest=31 host and guest
    // must BOTH agree cooldown is 0 and allow switching to economic, which starts a new 120s cooldown.
    {
        PeerPair p;
        p.join("t:guestA", 90.0, 590.0);
        bool sent = false;
        CHECK(p.guest_pick("t:guestA", 1, 100.0, 600.0, sent) && sent);
        CHECK(p.host.cooldown_left(1, 105.0) == 115);
        CHECK(p.guest_cooldown_left(605.0) == 115);

        p.rejoin("t:guestA", 199.0, 9.0);
        CHECK(p.guest.reclaim_role_of(1) == 1);
        CHECK(p.guest_pick("t:guestA", 1, 200.0, 10.0, sent) && sent);
        CHECK(p.host.cooldown_left(1, 200.0) == 20);
        CHECK(p.guest_cooldown_left(10.0) == 20);

        // Before expiry (t_host=210, t_guest=20): real switch is still blocked on both sides.
        CHECK(p.host.cooldown_left(1, 210.0) == 10);
        CHECK(p.guest_cooldown_left(20.0) == 10);
        CHECK(!p.guest_pick("t:guestA", 2, 210.0, 20.0, sent) && !sent);
        CHECK(p.host_role == 1 && p.guest_role == 1);

        // After original expiry (t_host=221, t_guest=31): host and guest agree on 0s left and switch succeeds.
        CHECK(p.host.cooldown_left(1, 221.0) == 0);
        CHECK(p.guest_cooldown_left(31.0) == 0);
        CHECK(p.guest_pick("t:guestA", 2, 221.0, 31.0, sent) && sent);
        CHECK(p.host_role == 2 && p.guest_role == 2);

        // Real switch at t_host=221 starts a fresh 120s cooldown on both sides.
        CHECK(p.host.cooldown_left(1, 231.0) == 110);
        CHECK(p.guest_cooldown_left(41.0) == 110);
        CHECK(!p.guest_pick("t:guestA", 3, 231.0, 41.0, sent));
        CHECK(p.host_role == 2 && p.guest_role == 2);
    }

    // 2. Clock skew in the opposite direction (guest ahead by +8000 s) + reclaim AFTER original cooldown expired.
    {
        PeerPair p;
        p.join("t:guestSkew", 50.0, 8050.0);
        bool sent = false;
        CHECK(p.guest_pick("t:guestSkew", 1, 100.0, 8100.0, sent) && sent);
        p.rejoin("t:guestSkew", 250.0, 9000.0);
        CHECK(p.host.cooldown_left(1, 250.0) == 0 && p.guest_cooldown_left(9000.0) == 0);
        // Reclaiming own role after expiry must NOT start a new cooldown on either side.
        CHECK(p.guest_pick("t:guestSkew", 1, 250.0, 9000.0, sent) && sent);
        CHECK(p.host.cooldown_left(1, 255.0) == 0 && p.guest_cooldown_left(9005.0) == 0);
        // Switching to a new role starts a fresh 120 s cooldown on both sides.
        CHECK(p.guest_pick("t:guestSkew", 3, 255.0, 9005.0, sent) && sent);
        CHECK(p.host.cooldown_left(1, 265.0) == 110 && p.guest_cooldown_left(9015.0) == 110);
    }

    // 3. Legacy host fallback (no trailing cooldown bytes): guest defers to host authority so reconnect+reclaim
    // at t=200 does not locally block a valid switch at t=221, while premature switch at t=210 is host-rejected.
    {
        PeerPair p;
        p.modern_host = false;
        p.join("t:guestLegacy", 90.0, 90.0);
        bool sent = false;
        CHECK(p.guest_pick("t:guestLegacy", 1, 100.0, 100.0, sent) && sent);
        p.rejoin("t:guestLegacy", 199.0, 5.0);
        CHECK(p.guest_pick("t:guestLegacy", 1, 200.0, 6.0, sent) && sent);
        CHECK(!p.guest_pick("t:guestLegacy", 2, 210.0, 16.0, sent) && sent); // host rejects early switch
        CHECK(p.host_role == 1 && p.guest_role == 1);
        CHECK(p.guest_cooldown_left(27.0) == 0);
        CHECK(p.guest_pick("t:guestLegacy", 2, 221.0, 27.0, sent) && sent); // host accepts at t=221
        CHECK(p.host_role == 2 && p.guest_role == 2);
    }

    // 4. Adjacent controls: without reconnect works; newcomer reusing vacated slot inherits nothing.
    {
        PeerPair p;
        p.join("t:guestB", 90.0, 90.0);
        bool sent = false;
        CHECK(p.guest_pick("t:guestB", 1, 100.0, 100.0, sent) && sent);
        CHECK(p.host.cooldown_left(1, 221.0) == 0 && p.guest_cooldown_left(221.0) == 0);
        CHECK(p.guest_pick("t:guestB", 2, 221.0, 221.0, sent) && sent);
        CHECK(p.host_role == 2 && p.guest_role == 2);

        // Newcomer replaces slot 1 during guestB's new cooldown: gets clean slate (0 cooldown, 0 reclaim).
        p.host.on_leave(1);
        p.join("t:guestC", 225.0, 10.0);
        CHECK(p.host.cooldown_left(1, 225.0) == 0 && p.guest_cooldown_left(10.0) == 0);
        CHECK(p.guest.reclaim_role_of(1) == 0);
        CHECK(p.guest_pick("t:guestC", 3, 226.0, 11.0, sent) && sent);
        CHECK(p.host_role == 3 && p.guest_role == 3);
    }
}

static void test_bug2164_reclaim_economic_from_f9()
{
    using namespace role_logic;
    struct UiPair {
        RoleTracker host;
        RoleTracker guest;
        ClientRoleSync sync;
        uint8_t host_role = 0;
        uint8_t guest_role = 0;
        bool modern_host = true;

        void join(const std::string& key, double t_host, double t_guest)
        {
            host_role = 0;
            guest_role = 0;
            host.on_join(1, key);
            guest.reset();
            sync.reset();
            guest.on_join(1, key);
            deliver_lobby(key, t_host, t_guest);
        }

        void rejoin(const std::string& key, double t_host, double t_guest)
        {
            host.on_leave(1);
            join(key, t_host, t_guest);
        }

        int guest_cooldown(double t_guest) const
        {
            return sync.effective_cooldown_left(guest, 1, /*is_client=*/true, t_guest);
        }

        void deliver_lobby(const std::string& key, double t_host, double t_guest)
        {
            net::Writer w;
            std::vector<net::LobbyEntry> entries{{0, false, 0, 0, 0}, {1, false, 20, host_role, host.last_ack_of(1)}};
            net::write_lobby(w, entries, /*fix=*/true, /*write_acks=*/true);
            if (modern_host) {
                std::vector<LobbyRoleTail> tail{host.lobby_tail_of(0, t_host), host.lobby_tail_of(1, t_host)};
                write_lobby_role_tail(w, tail);
            }
            net::Reader r(w.data.data(), w.data.size());
            std::vector<net::LobbyEntry> dec;
            bool has_roles = false, has_acks = false;
            CHECK(net::read_lobby(r, dec, has_roles, /*fix=*/true, &has_acks));
            std::vector<LobbyRoleTail> tail_in;
            const bool has_tail = read_lobby_role_tail(r, dec.size(), tail_in);
            for (size_t i = 0; i < dec.size(); i++) {
                if (dec[i].id != 1)
                    continue;
                uint8_t resolved = dec[i].role;
                const LobbyRoleTail t = has_tail ? tail_in[i] : LobbyRoleTail{};
                sync.apply_lobby_update(guest, 1, key, dec[i].role, dec[i].role_ack, has_acks, has_tail, t, t_guest,
                                        resolved);
                guest_role = resolved;
            }
        }

        bool direct_pick(const std::string& key, uint8_t want, double t_host, double t_guest)
        {
            uint16_t seq = 0;
            int rem = 0;
            if (!sync.prepare_local_change(guest, 1, key, guest_role, want, /*is_client=*/true, t_guest, seq, rem))
                return false;
            guest_role = want;
            int hrem = 0;
            if (host.try_change(1, key, want, t_host, seq, &hrem))
                host_role = want;
            deliver_lobby(key, t_host, t_guest);
            return host_role == want && guest_role == want;
        }

        bool arrows_enabled(double t_guest) const
        {
            return ui_role_arrows_enabled(guest_role, guest_cooldown(t_guest), guest.reclaim_role_of(1));
        }

        uint8_t click_arrow(const std::string& key, int dir, double t_host, double t_guest)
        {
            if (!arrows_enabled(t_guest))
                return guest_role;
            const int d = ui_role_cycle_delta(guest_role, dir, guest.reclaim_role_of(1), guest_cooldown(t_guest) > 0,
                                              sync.rejected_from_none_mask());
            const uint8_t want = (uint8_t)(((int)guest_role + d + 4) % 4);
            direct_pick(key, want, t_host, t_guest);
            return guest_role;
        }
    };

    // 1. Regression (BUG-2164): returning Economic governor (role=2) during cooldown must be able to recover
    // Economic with ordinary F9 arrow click and host response (both right '>' and left '<' paths), while host
    // validation still rejects an explicit non-reclaim switch during cooldown.
    for (int dir : {1, -1}) {
        UiPair p;
        p.join("t:econ", 90.0, 90.0);
        CHECK(p.direct_pick("t:econ", 2, 100.0, 100.0));
        p.rejoin("t:econ", 120.0, 20.0);
        CHECK(p.host_role == 0 && p.guest_role == 0);
        // Host still enforces cooldown against non-reclaim direct picks (Military=1, Religious=3).
        CHECK(!p.direct_pick("t:econ", 1, 120.0, 20.0));
        CHECK(!p.direct_pick("t:econ", 3, 120.0, 20.0));
        CHECK(p.host_role == 0 && p.guest_role == 0);
        // Ordinary F9 arrow stays enabled for reclaim and reaches Economic (2) in one click.
        CHECK(p.arrows_enabled(20.0));
        CHECK(p.click_arrow("t:econ", dir, 120.0, 20.0) == 2);
        CHECK(p.host_role == 2 && p.guest_role == 2);
        // Once reclaimed, arrows lock for remaining cooldown until t_host=220 / t_guest=120.
        CHECK(!p.arrows_enabled(21.0));
        CHECK(p.arrows_enabled(121.0));
        // After cooldown expiry, ordinary stepping works (2 -> 3 Religious on right click).
        CHECK(p.click_arrow("t:econ", 1, 221.0, 121.0) == 3);
        CHECK(p.host_role == 3 && p.guest_role == 3);
    }

    // 2. Legacy host fallback (no reclaim_role trailer): one click at a time skips the rejected intermediate
    // role and reaches Economic (2) on the second arrow click in either direction.
    for (int dir : {1, -1}) {
        UiPair p;
        p.modern_host = false;
        p.join("t:econ_legacy", 90.0, 90.0);
        CHECK(p.direct_pick("t:econ_legacy", 2, 100.0, 100.0));
        p.rejoin("t:econ_legacy", 120.0, 20.0);
        CHECK(p.arrows_enabled(20.0));
        // First click tries 1 (or 3), host rejects back to 0 and records rejected bit.
        CHECK(p.click_arrow("t:econ_legacy", dir, 120.0, 20.0) == 0);
        CHECK(p.sync.rejected_from_none_mask() != 0);
        // Second click skips rejected role and hits Economic (2), which host accepts.
        CHECK(p.click_arrow("t:econ_legacy", dir, 121.0, 21.0) == 2);
        CHECK(p.host_role == 2 && p.guest_role == 2 && p.sync.rejected_from_none_mask() == 0);
    }

    // 3. Adjacent controls: Military (1) and Religious (3) remain directly recoverable on reconnect, and all 3
    // roles remain selectable after cooldown expiry; newcomer in same slot inherits nothing.
    for (uint8_t prior : {(uint8_t)1, (uint8_t)3}) {
        UiPair p;
        p.join("t:other", 90.0, 90.0);
        CHECK(p.direct_pick("t:other", prior, 100.0, 100.0));
        p.rejoin("t:other", 120.0, 20.0);
        CHECK(p.arrows_enabled(20.0));
        CHECK(p.click_arrow("t:other", 1, 120.0, 20.0) == prior);
        CHECK(p.host_role == prior && p.guest_role == prior);
    }

    // Returning Economic governor AFTER cooldown expiry gets ordinary 0 -> 1 -> 2 / 0 -> 3 selection.
    {
        UiPair p;
        p.join("t:econ_exp", 90.0, 90.0);
        CHECK(p.direct_pick("t:econ_exp", 2, 100.0, 100.0));
        p.rejoin("t:econ_exp", 221.0, 50.0);
        CHECK(p.arrows_enabled(50.0));
        CHECK(p.click_arrow("t:econ_exp", 1, 221.0, 50.0) == 1);  // Military reachable
        CHECK(p.click_arrow("t:econ_exp", 1, 222.0, 51.0) == 2);  // Economic reachable (4s grace)
        CHECK(p.click_arrow("t:econ_exp", 1, 223.0, 52.0) == 3);  // Religious reachable (4s grace)
    }

    // Newcomer in vacated slot inherits nothing and can freely pick Military, Economic, or Religious.
    {
        UiPair p;
        p.join("t:old_econ", 90.0, 90.0);
        CHECK(p.direct_pick("t:old_econ", 2, 100.0, 100.0));
        p.host.on_leave(1);
        p.join("t:newcomer", 120.0, 10.0);
        CHECK(p.guest.reclaim_role_of(1) == 0 && p.guest_cooldown(10.0) == 0);
        CHECK(p.click_arrow("t:newcomer", 1, 120.0, 10.0) == 1);  // Military
        CHECK(p.click_arrow("t:newcomer", 1, 121.0, 11.0) == 2);  // Economic (4s grace)
        CHECK(p.click_arrow("t:newcomer", 1, 122.0, 12.0) == 3);  // Religious (4s grace)
    }
}

int main()
{
    test_mission_claim_during_despawn();
    test_first_pose();
    test_puppet_spawns();
    test_forget_puppets();
    test_bug2163_reclaim_cooldown_sync();
    test_bug2164_reclaim_economic_from_f9();
    percents();
    scaling();
    kills();
    setting_row();
    scenario_difficulty();
    printf("party_tests: %s (%d failures)\n", g_fail ? "FAIL" : "ok", g_fail);
    return g_fail ? 1 : 0;
}
