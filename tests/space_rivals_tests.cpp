// Portable ASan+UBSan unit tests for Space Rivals logic (WP-R6 of 0.8.0, BUG-1550).
#include <cmath>
#include <cstdio>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "space_adv_dbpf_logic.h"
#include "space_allies.h"
#include "space_dispatch_logic.h"
#include "space_finale.h"
#include "space_rivals_logic.h"
#include "wire/space_core.h"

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

static spacerivals::CandidatePlanet make_cand(uint32_t star, uint32_t planet, float dist, int32_t ptype = 4,
                                              bool moon = false)
{
    spacerivals::CandidatePlanet c;
    c.star_id = star;
    c.planet_id = planet;
    c.star_type = 4; // G-type (SPACE-11: valid 4..16; 3 is Proto-Planetary Disk)
    c.planet_type = ptype;
    c.tech_level = 0;
    c.is_moon = moon;
    c.star_owned = false;
    c.star_is_home = false;
    c.dist_from_host = dist;
    c.atmo = 0.5f;
    c.temp = 0.5f;
    c.water = 0.5f;
    c.star_name = "Star-" + std::to_string(star);
    c.planet_name = "Planet-" + std::to_string(planet);
    return c;
}

static void test_r5_emigration_filtering_and_scoring()
{
    printf("space_rivals: R5 emigration filtering, scoring, and BaseDistance\n");
    using namespace spacerivals;

    HomeRef ref;
    ref.star_id = 100;
    ref.planet_id = 1001;
    ref.type = 5; // T3
    ref.is_moon = false;
    ref.atmo = 0.5f;
    ref.temp = 0.5f;
    ref.water = 0.5f;

    std::set<uint32_t> reserved{200};

    // Rejections
    {
        auto c = make_cand(100, 1002, 10.0f);
        CHECK(!is_suitable_emigration_planet(c, ref.star_id, reserved), "host home star rejected");
    }
    {
        auto c = make_cand(200, 2001, 10.0f);
        CHECK(!is_suitable_emigration_planet(c, ref.star_id, reserved), "reserved star rejected");
    }
    {
        auto c = make_cand(300, 3001, 10.0f);
        c.star_owned = true;
        CHECK(!is_suitable_emigration_planet(c, ref.star_id, reserved), "owned star rejected");
    }
    {
        auto c = make_cand(301, 3011, 10.0f);
        c.star_type = 1; // GalacticCore
        CHECK(!is_suitable_emigration_planet(c, ref.star_id, reserved), "galactic core rejected");
    }
    {
        auto c = make_cand(302, 3021, 10.0f, 1); // GasGiant
        CHECK(!is_suitable_emigration_planet(c, ref.star_id, reserved), "gas giant rejected");
    }
    {
        auto c = make_cand(303, 3031, 10.0f, 0); // Asteroid belt
        CHECK(!is_suitable_emigration_planet(c, ref.star_id, reserved), "asteroid belt rejected");
    }
    {
        auto c = make_cand(304, 3041, 10.0f);
        c.tech_level = 4; // existing Civ/Empire
        CHECK(!is_suitable_emigration_planet(c, ref.star_id, reserved), "existing civ/empire planet rejected");
    }
    {
        auto c = make_cand(305, 3051, std::numeric_limits<float>::quiet_NaN());
        CHECK(!is_suitable_emigration_planet(c, ref.star_id, reserved), "NaN distance rejected");
    }

    // Selection prefers full planet over moon, matching T-score & climate, and matches BaseDistance
    std::vector<CandidatePlanet> cands;
    cands.push_back(make_cand(401, 4011, 12.0f, 5, true));  // moon, exact Near dist, T3 -> penalized by is_moon
    cands.push_back(make_cand(402, 4021, 12.0f, 2, false)); // full planet, T0, Near
    cands.push_back(make_cand(403, 4031, 13.0f, 5, false)); // full planet, T3, Near
    cands.push_back(make_cand(404, 4041, 54.0f, 5, false)); // full planet, T3, Far

    int idx_near = pick_emigration_planet(cands, ref, ::rivals::BaseDistance::Near, reserved);
    CHECK(idx_near == 2, "Near prefers nearby full T3 planet (4031)");

    int idx_far = pick_emigration_planet(cands, ref, ::rivals::BaseDistance::Far, reserved);
    CHECK(idx_far == 3, "Far prefers distant full T3 planet (4041)");

    // Tie-breaking is deterministic by lowest planet_id
    std::vector<CandidatePlanet> tied;
    tied.push_back(make_cand(501, 9002, 28.0f, 4, false));
    tied.push_back(make_cand(502, 9001, 28.0f, 4, false));
    int idx_tie = pick_emigration_planet(tied, ref, ::rivals::BaseDistance::Middle, {});
    CHECK(idx_tie == 1, "deterministic tie-breaker picks lower planet_id");

    // Empty candidate list returns -1
    CHECK(pick_emigration_planet({}, ref, ::rivals::BaseDistance::Middle, {}) == -1, "empty candidates returns -1");

    // City count clamp
    CHECK(clamp_emig_cities(0) == kMinEmigCities, "clamp_emig_cities clamps low");
    CHECK(clamp_emig_cities(50) == kMaxEmigCities, "clamp_emig_cities clamps high");
    CHECK(clamp_emig_cities(4) == 4, "clamp_emig_cities preserves valid count");
}

static void test_r5_notice_and_store()
{
    printf("space_rivals: R5 notice EN/RU and EmigrationStore roundtrip\n");
    using namespace spacerivals;

    std::string en = format_emigration_notice("Terra", "Nova", false);
    CHECK(en == "Your people left Terra for Nova", "EN emigration notice matches spec");
    std::string ru = format_emigration_notice("Земля", "Нова", true);
    CHECK(ru.find("Земля") != std::string::npos && ru.find("Нова") != std::string::npos, "RU emigration notice");
    CHECK(!format_emigration_notice("", "", false).empty(), "empty planet fallback EN");
    CHECK(!format_emigration_notice("", "", true).empty(), "empty planet fallback RU");

    EmigrationStore st;
    EmigrationRecord rec;
    rec.player_id = 1;
    rec.orig_home_star = 111;
    rec.orig_home_planet = 1110;
    rec.new_home_star = 222;
    rec.new_home_planet = 2220;
    rec.target_cities = 5;
    rec.old_planet_name = "Old|World\n1";
    rec.new_planet_name = "New\tHome";
    st.by_key["token_abc"] = rec;

    // Invalid record (same planet) must not be encoded
    EmigrationRecord bad;
    bad.orig_home_star = 111;
    bad.orig_home_planet = 1110;
    bad.new_home_star = 111;
    bad.new_home_planet = 1110;
    st.by_key["bad_key"] = bad;

    auto blob = st.encode();
    CHECK(!blob.empty(), "encode produces non-empty blob");

    EmigrationStore decoded;
    CHECK(decoded.decode(blob), "decode returns true");
    CHECK(decoded.by_key.size() == 1, "only valid record decoded");
    const auto& r2 = decoded.by_key["token_abc"];
    CHECK(r2.orig_home_star == 111 && r2.orig_home_planet == 1110, "orig home preserved");
    CHECK(r2.new_home_star == 222 && r2.new_home_planet == 2220, "new home preserved");
    CHECK(r2.target_cities == 5, "target cities preserved");
    CHECK(r2.old_planet_name == "Old World 1", "pipe/newline sanitized in old name");
    CHECK(r2.new_planet_name == "New Home", "tab sanitized in new name");

    auto active = rec;
    auto receipt = rec;
    auto stale = rec;
    stale.colony_pack_granted = true;
    decoded.acknowledge(nullptr, "token_abc", stale);
    CHECK(!r2.colony_pack_granted, "no active assignment cannot consume the persisted pack");
    stale.player_id++;
    CHECK(!decoded.acknowledge(&active, "token_abc", stale), "different session player rejected");
    stale.player_id--;
    stale.orig_home_planet++;
    decoded.acknowledge(&active, "token_abc", stale);
    CHECK(!active.applied && !active.colony_pack_granted, "old campaign ACK cannot end assignment retries");
    CHECK(!r2.colony_pack_granted, "old campaign ACK cannot consume the new grant");
    stale.orig_home_planet--;
    stale.new_home_star++;
    decoded.acknowledge(&active, "token_abc", stale);
    CHECK(!active.applied && !active.colony_pack_granted, "different destination star invalidates ACK");
    auto other = stale;
    other.applied = other.colony_pack_granted = false;
    decoded.acknowledge(&other, "token_abc", stale);
    CHECK(other.applied && !r2.colony_pack_granted, "stored assignment checked independently");

    decoded.acknowledge(&active, "token_abc", receipt);
    CHECK(active.applied && !active.colony_pack_granted, "base ACK confirms the assignment only");
    receipt.colony_pack_granted = true;
    decoded.acknowledge(&active, "token_abc", receipt);
    CHECK(active.colony_pack_granted && r2.colony_pack_granted, "pack ACK also reaches the restored record");
    decoded.acknowledge(&active, "token_abc", rec);
    CHECK(active.colony_pack_granted && r2.colony_pack_granted, "late base ACK never removes the grant");

    decoded.adopt_key("token_abc", "token_xyz");
    CHECK(decoded.by_key.count("token_abc") == 0 && decoded.by_key.count("token_xyz") == 1, "adopt_key rekeys entry");

    // Malformed blob must not crash or yield invalid records
    std::string garbage = "emig nope\nemig k 1 2 0 0 3|a|b\nemig k2 1 2 1 2 3|a|b\n";
    EmigrationStore bad_dec;
    CHECK(!bad_dec.decode(std::vector<uint8_t>(garbage.begin(), garbage.end())), "malformed blob yields false");
    CHECK(bad_dec.by_key.empty(), "malformed blob yields empty map");
}

static void test_r7_homeworld_protection()
{
    printf("space_rivals: R7 homeworld inviolability rules\n");
    using namespace spacerivals;

    HomeProtectionTable tbl;
    tbl.set(0, 100, 1001);
    tbl.set(1, 200, 2001);

    uint8_t owner = 255;
    CHECK(tbl.is_protected_planet(1001, &owner) && owner == 0, "host homeworld planet protected");
    CHECK(tbl.is_protected_star(200, &owner) && owner == 1, "guest homeworld star protected");
    CHECK(!tbl.is_protected_planet(3001), "ordinary colony planet not protected");
    CHECK(!tbl.is_protected_star(300), "ordinary colony star not protected");

    // Banned superweapons blocked on player homeworld, allowed on ordinary colonies
    CHECK(tbl.should_block_tool(kToolPlanetBuster, 1001, &owner) && owner == 0, "Planet Buster blocked on host home");
    CHECK(tbl.should_block_tool(kToolFanaticalFrenzy, 2001, &owner) && owner == 1, "Fanatical Frenzy blocked on guest home");
    CHECK(tbl.should_block_tool(kToolGravitationWave, 2001), "Gravitation Wave blocked on guest home");
    CHECK(!tbl.should_block_tool(kToolPlanetBuster, 3001), "Planet Buster allowed on ordinary colony");
    CHECK(!tbl.should_block_tool(0x12345678u, 1001), "regular laser/bomb tool not banned on homeworld");

    // Capture guard respects emigrating_guard
    CHECK(tbl.should_block_capture(200, 0, false, &owner) && owner == 1, "capture blocked by protected star");
    CHECK(tbl.should_block_capture(0, 1001, false, &owner) && owner == 0, "capture blocked by protected planet");
    CHECK(!tbl.should_block_capture(200, 2001, true), "emigrating_guard temporarily permits own setup");
    CHECK(!tbl.should_block_capture(300, 3001, false), "ordinary colony capture allowed");

    // Notices EN + RU
    CHECK(format_protection_notice(kToolPlanetBuster, false, false).find("Planet Buster") != std::string::npos,
          "Planet Buster EN notice");
    CHECK(format_protection_notice(kToolPlanetBuster, false, true).find("Планетодробитель") != std::string::npos,
          "Planet Buster RU notice");
    CHECK(format_protection_notice(0, true, false).find("captured") != std::string::npos, "Capture EN notice");
    CHECK(format_protection_notice(0, true, true).find("захватить") != std::string::npos, "Capture RU notice");
}

static void test_npc_influence_and_progress_and_finale()
{
    printf("space_rivals: NPC influence, race progress, and Galaxy Core finale\n");
    using namespace spacerivals;

    std::string reason;
    CHECK(influence_gain_for_event(0x0526E519u, &reason) == kInfMissionGain && reason == "mission", "mission gain");
    CHECK(influence_gain_for_event(0x0526E527u, &reason) == kInfTradeGain && reason == "trade", "trade gain");
    CHECK(influence_gain_for_event(0x0526E51Fu, &reason) == kInfGiftGain && reason == "gift", "gift gain");
    CHECK(influence_gain_for_event(0xDEADBEEFu) == 0, "unrelated event gives 0");

    CHECK(hostile_influence_event(0) != hostile_influence_event(1), "hostile events rotate");
    CHECK(friendly_influence_event(0) != friendly_influence_event(1), "friendly events rotate");

    SpaceRaceStats st;
    st.money = 123456;
    st.colonies = 7;
    st.stars = 4;
    st.allied_npcs = 3;
    st.dist_to_core = 42.5f;
    auto pp = build_player_progress(1, st);
    CHECK(pp.present && pp.player_id == 1, "progress player id set");
    CHECK(pp.primary == 7.0f && pp.secondary == 123456.0f, "colonies and money mapped");
    CHECK(pp.stat_a == 4 && pp.stat_b == 3, "stars and allied NPCs mapped");
    CHECK(std::fabs(pp.extra - 42.5f) < 1e-3f, "distance to core mapped");

    st.dist_to_core = std::numeric_limits<float>::quiet_NaN();
    CHECK(build_player_progress(0, st).extra == 0.0f, "NaN distance sanitized to 0");

    // Chronicle Galaxy Core finale: only first player claims bonus; overall winner can be anyone with max total
    FinaleState fin;
    CHECK(!fin.claim_first(99), "invalid player rejected");
    CHECK(fin.claim_first(1), "first valid player claims core");
    CHECK(!fin.claim_first(0), "second player cannot claim core again");
    CHECK(fin.first_player == 1 && fin.awarded, "first_player recorded");

    ::rivals::Chronicle chr;
    chr.add_points(0, ::rivals::Stage::Civ, 400, "prior");
    chr.add_points(1, ::rivals::Stage::Space, kPtsCoreFinale, "core");
    fin.snapshot_chronicle(chr);
    CHECK(fin.totals[0] == 400 && fin.totals[1] == kPtsCoreFinale, "chronicle totals snapshotted");
    CHECK(fin.winner == 0, "overall winner is Chronicle leader (Host 400 > Guest 250)");

    std::string names[::rivals::kMaxPlayers] = {"Host", "Guest", "", ""};
    bool present[::rivals::kMaxPlayers] = {true, true, false, false};
    std::string sum_en = fin.format_summary(names, present, false);
    std::string sum_ru = fin.format_summary(names, present, true);
    CHECK(sum_en.find("Guest") != std::string::npos && sum_en.find("Winner: Host") != std::string::npos &&
              sum_en.find("continues") != std::string::npos,
          "EN finale summary mentions first player, winner, and continues");
    CHECK(sum_ru.find("Guest") != std::string::npos && sum_ru.find("Победитель: Host") != std::string::npos &&
              sum_ru.find("продолжается") != std::string::npos,
          "RU finale summary mentions first player, winner, and continues");
}

static void test_civ_to_space_liftoff_state_machine()
{
    printf("space_rivals: Civ->Space liftoff emigration state machine (BUG-1555)\n");
    using namespace spacerivals;

    EmigrationRecord rec;
    rec.player_id = 1;
    rec.orig_home_star = 100;
    rec.orig_home_planet = 1001;
    rec.new_home_star = 200;
    rec.new_home_planet = 2001;
    rec.target_cities = 2;

    GuestEmigMachine sm;
    // 1. Natural Civ->Space arrival: guest starts landed on host's planet (ctx == 0).
    CHECK(sm.needs_task(1, rec, 1001, 0, 1001, 100), "initial arrival schedules CreateHome");
    CHECK(sm.next_step(1, rec, 1001, 0, 1001, 100) == EmigStep::CreateHome, "phase 1 is CreateHome");

    CHECK(sm.confirm_home(1, rec, 2001), "SetHomePlanet committed the first assignment");
    // Still landed on host planet: RelinquishHost and TeleportHome are deferred cleanly.
    CHECK(!sm.needs_task(1, rec, 2001, 0, 1001, 100), "no task spam while landed on host surface");
    CHECK(sm.next_step(1, rec, 2001, 0, 1001, 100) == EmigStep::None, "relinquish deferred while ctx==0 on host planet");

    // 2. Guest lifts off into solar system view (ctx == 1) still at host star 100:
    // MUST run RelinquishHost AND THEN TeleportHome (never stranded at host star!).
    CHECK(sm.needs_task(1, rec, 2001, 1, 0, 100), "liftoff schedules deferred relinquish+teleport");
    CHECK(sm.next_step(1, rec, 2001, 1, 0, 100) == EmigStep::RelinquishHost, "phase 2 after liftoff is RelinquishHost");

    sm.host_relinquished = true;
    CHECK(sm.needs_task(1, rec, 2001, 1, 0, 100), "after relinquish still at host star schedules TeleportHome");
    CHECK(sm.next_step(1, rec, 2001, 1, 0, 100) == EmigStep::TeleportHome, "phase 3 after relinquish is TeleportHome");

    sm.teleported = true;
    CHECK(!sm.needs_task(1, rec, 2001, 1, 0, 200), "complete after arriving at new home star");
    CHECK(sm.next_step(1, rec, 2001, 1, 0, 200) == EmigStep::None, "no further step when complete");

    // Another host emigrate command still names origin A, while our empire now lives on B.
    auto next = rec;
    next.new_home_star = 300;
    next.new_home_planet = 3001;
    GuestEmigMachine moved = sm;
    CHECK(moved.needs_task(1, next, 2001, 1, 0, 200), "B -> C is scheduled in the same campaign");
    CHECK(moved.next_step(1, next, 2001, 1, 0, 200) == EmigStep::CreateHome, "second move creates C");
    CHECK(!moved.needs_task(2, next, 2001, 1, 0, 200), "B is not trusted in a new epoch");
    CHECK(!moved.needs_task(1, next, 4001, 1, 0, 400), "a third home does not authorize a move");
    auto foreign = next;
    foreign.orig_home_planet++;
    CHECK(!moved.needs_task(1, foreign, 2001, 1, 0, 200), "campaign planet must match");
    foreign = next;
    foreign.orig_home_star++;
    CHECK(!moved.needs_task(1, foreign, 2001, 1, 0, 200), "campaign star must match");
    foreign.orig_home_planet = rec.new_home_planet;
    CHECK(!moved.accepts_campaign(1, foreign) && moved.accepts_campaign(2, foreign), "campaign pin lasts one epoch");
    CHECK(!moved.needs_task(1, foreign, 2001, 1, 0, 200), "stale campaign cannot claim B as its origin");
    foreign = rec;
    foreign.orig_home_star++;
    CHECK(!moved.can_unlock(1, foreign, 2001), "stale campaign cannot grant tools on B");
    CHECK(!moved.confirm_home(1, next, 2001), "failed SetHomePlanet does not authorize ACK");
    CHECK(moved.matches_home(1, next, 2001), "deferred retry still recognizes B");
    CHECK(moved.confirm_home(1, next, 3001), "SetHomePlanet committed the second assignment");
    // The host mirror on A and our own conquered colony D both survive a second move.
    bool do_strip_again = moved.next_step(1, next, 3001, 1, 0, 200) == EmigStep::RelinquishHost;
    CHECK(moved.host_relinquished, "B -> C preserves completed host relinquishment");
    CHECK(!do_strip_again, "B -> C does not run inherited colony removal again");
    constexpr uint32_t guest = 0x80000001, mirror = 0x80000002;
    CHECK(!moved.can_relinquish_star(100, 300, mirror, guest, true), "live host mirror A remains untouched");
    CHECK(!moved.can_relinquish_star(400, 300, guest, guest, false), "conquered guest colony D remains untouched");
    auto fresh = moved;
    CHECK(fresh.confirm_home(2, next, 3001) && !fresh.host_relinquished, "new epoch requires initial cleanup");
    CHECK(fresh.can_relinquish_star(400, 300, guest, guest, false), "initial cleanup still removes inherited colonies");
    CHECK(!fresh.can_relinquish_star(100, 300, mirror, guest, false), "foreign origin is not ours to remove");
    CHECK(!fresh.can_relinquish_star(100, 300, guest, guest, true), "mirror protection also applies on initial cleanup");
    CHECK(!fresh.can_relinquish_star(300, 300, guest, guest, false), "current home is never relinquished");
    EmigrationStore store;
    auto current = next;
    CHECK(store.acknowledge(&current, "guest", next) && current.applied, "host accepts the second ACK");
    CHECK(moved.can_unlock(1, next, 3001), "guest confirms C");
    CHECK(!moved.needs_task(1, next, 2001, 1, 0, 200), "B ceases to be trusted after C is confirmed");
    moved.reset();
    CHECK(!moved.needs_task(1, next, 2001, 1, 0, 200), "session reset forgets B");

    // 3. Rejoin / save reload (world epoch increments or empire home reverts to host planet) triggers full re-apply.
    CHECK(sm.needs_reapply(2, 2001, 2001), "new epoch triggers reapply");
    CHECK(sm.needs_reapply(1, 2001, 1001), "reverted empire home planet triggers reapply");
    CHECK(sm.needs_task(2, rec, 1001, 2, 0, 100), "rejoin in galaxy view schedules CreateHome");
    CHECK(sm.next_step(2, rec, 1001, 2, 0, 100) == EmigStep::CreateHome, "rejoin starts at CreateHome");
    CHECK(sm.needs_task(2, rec, 2001, 2, 0, 200), "rejoining the assigned home also reapplies it");

    // The previous assignment can outlive a save switch until the host sends the new one.
    for (uint32_t home : {3001u, 0u, 0xFFFFFFFFu}) {
        CHECK(!sm.needs_task(2, rec, home, 2, 0, 300), "do not schedule emigration for an unrelated or loading empire");
        CHECK(sm.next_step(2, rec, home, 2, 0, 300) == EmigStep::None, "do not reassign another campaign's home");
    }
    CHECK(!sm.can_unlock(2, rec, 2001), "no unlocks from the previous epoch");
    sm.mark_home_created(2, 2001);
    CHECK(sm.can_unlock(2, rec, 2001), "new home is ready for starter tools");
    CHECK(!sm.can_unlock(2, rec, 1001), "host home has not been migrated yet");
    CHECK(!sm.can_unlock(2, rec, 3001), "no unlocks in a different campaign");
    CHECK(sm.next_step(2, rec, 3001, 1, 0, 300) == EmigStep::None, "stale phase two cannot remove other colonies");
}

static void test_space_influence_scaling_and_draft_payout()
{
    printf("space_rivals: Space influence buy price scaling & Civ->Space draft payout\n");
    using namespace spacerivals;

    CHECK(influence_buy_space_cost(0) == 0, "0 base price -> 0");
    CHECK(influence_buy_space_cost(-10) == 0, "negative base price -> 0");
    CHECK(influence_buy_space_cost(50) == 50000, "base 50 -> 50,000 Space Sporebucks (GD-23)");
    CHECK(influence_buy_space_cost(100) == 100000, "2nd buy 100 -> 100,000 Space Sporebucks (GD-23)");
    CHECK(influence_buy_space_cost(150) == 150000, "3rd buy 150 -> 150,000 Space Sporebucks (GD-23)");
    CHECK(influence_buy_space_cost(10000000) == 99999999, "overflow clamped safely");

    CHECK(space_draft_payout_money(0) == 0, "0 draft payout -> 0");
    CHECK(space_draft_payout_money(-5) == 0, "negative draft payout -> 0");
    CHECK(space_draft_payout_money(100) == 10000, "1st Civ draft pick 100 -> 10,000 Space Sporebucks");
    CHECK(space_draft_payout_money(150) == 15000, "2nd Civ draft pick 150 -> 15,000 Space Sporebucks");
    CHECK(space_draft_payout_money(250) == 25000, "total 250 -> 25,000 Space Sporebucks");
    CHECK(space_draft_payout_money(10000000) == 99999999, "draft payout overflow clamped safely");
}

static void test_space_npc_ui_list()
{
    printf("space_rivals: Space F9 NPC empire UI list\n");
    using namespace spacerivals;

    std::vector<SpaceNpcSnapshot> snaps = {
        {0x80000003u, "Grox", -80.0f, false, true},
        {0x80000001u, "Zealot Empire", 85.0f, true, false},
        {0x80000002u, "Trader League", 15.0f, false, false},
        {0x80000004u, "", 98.0f, true, false}, // unnamed allied maxed empire -> fallback label + can_smooth=false
    };

    auto list = build_space_npc_ui_list(snaps, true);
    CHECK(list.size() == 4, "all 4 NPC empires included");
    // Pass 3 (SGA-18): Allied first ("" before "Zealot Empire"), then Hostile ("Grox"), then Neutral ("Trader League")
    CHECK(list[0].npc_id == 0x80000004u && list[0].allied && !list[0].hostile && list[0].can_protect &&
              !list[0].can_smooth && list[0].can_turn,
          "maxed allied empire has can_protect=true and can_smooth=false");
    CHECK(list[0].label.find("Empire #") != std::string::npos && list[0].label.find("0x") == std::string::npos,
          "unnamed empire uses readable fallback label");

    CHECK(list[1].npc_id == 0x80000001u && list[1].allied && list[1].can_protect && list[1].can_smooth,
          "allied Zealot Empire supports Protect and Smooth");
    CHECK(list[1].label.find("Zealot Empire") != std::string::npos && list[1].label.find("Ally") != std::string::npos,
          "allied label shows readable name and Ally");

    CHECK(list[2].npc_id == 0x80000003u && !list[2].allied && list[2].hostile && !list[2].can_protect &&
              list[2].can_smooth && list[2].can_turn,
          "hostile Grox sorted ahead of neutral with hostile=true");
    CHECK(list[2].label.find("Grox") != std::string::npos && list[2].label.find("War") != std::string::npos,
          "hostile label shows readable name and War");

    CHECK(list[3].npc_id == 0x80000002u && !list[3].allied && !list[3].hostile && !list[3].can_protect &&
              list[3].can_smooth && list[3].can_turn,
          "neutral Trader League flags correct");

    // Without rival: can_turn is false
    auto solo = build_space_npc_ui_list(snaps, false);
    CHECK(!solo[0].can_turn && !solo[3].can_turn, "can_turn disabled when no rival present");

    // Cap at kMaxSpaceNpcUiEntries (16)
    std::vector<SpaceNpcSnapshot> many;
    for (uint32_t i = 1; i <= 25; i++)
        many.push_back({0x80001000u + i, "Emp-" + std::to_string(i), 0.0f, false, false});
    auto capped = build_space_npc_ui_list(many, true);
    CHECK(capped.size() == kMaxSpaceNpcUiEntries, "UI list capped at kMaxSpaceNpcUiEntries");
}

static void test_relinquish_clean_and_color_fallback()
{
    printf("space_rivals: clean relinquish tech-5 clearing and UpdateAndGetColor fallback (BUG-1567)\n");
    using namespace spacerivals;

    // Without clean_fix: star & planets remain tech 5 while empire_id == 0xFFFFFFFF (orphaned tech-5 state).
    RelinquishedStarState dirty;
    dirty.empire_id = 0x80000001u;
    dirty.star_tech = 5u;
    dirty.star_flags = 0x15u;
    dirty.planet_techs = {5u, 1u, 5u, 0u};
    apply_clean_relinquish(dirty, false);
    CHECK(dirty.empire_id == 0xFFFFFFFFu && (dirty.star_flags & 7u) == 0u, "legacy relinquish clears owner and home bits");
    CHECK(is_orphaned_tech5_star(dirty.empire_id, dirty.star_tech), "legacy relinquish leaves orphaned tech-5 star");
    CHECK(dirty.planet_techs[0] == 5u && dirty.planet_techs[2] == 5u, "legacy relinquish leaves tech-5 planets");

    // With clean_fix: star & tech-5 planets drop to kRelinquishedTechLevel (1); lower-tech planets untouched.
    RelinquishedStarState clean;
    clean.empire_id = 0x80000001u;
    clean.star_tech = 5u;
    clean.star_flags = 0x15u;
    clean.planet_techs = {5u, 2u, 5u, 0u};
    apply_clean_relinquish(clean, true);
    CHECK(clean.empire_id == 0xFFFFFFFFu && clean.star_flags == 0x10u, "clean relinquish clears owner and home bits only");
    CHECK(!is_orphaned_tech5_star(clean.empire_id, clean.star_tech), "clean relinquish never leaves orphaned tech-5 star");
    CHECK(clean.star_tech == kRelinquishedTechLevel, "star tech lowered to Creature (1)");
    CHECK(clean.planet_techs[0] == kRelinquishedTechLevel && clean.planet_techs[1] == 2u &&
              clean.planet_techs[2] == kRelinquishedTechLevel && clean.planet_techs[3] == 0u,
          "only tech-5 planets lowered to 1; non-empire planets preserved");

    // UpdateAndGetColor fallback home star selection
    CHECK(pick_color_fallback_home_star(9093181u, true, {9351184u}) == 9093181u,
          "valid current mHomeStarID preserved");
    CHECK(pick_color_fallback_home_star(0xFFFFFFFFu, false, {0u, 0xFFFFFFFFu, 9093181u, 9351184u}) == 9093181u,
          "unset mHomeStarID falls back to first valid owned star");
    CHECK(pick_color_fallback_home_star(9093181u, false, {9351184u}) == 9351184u,
          "dangling mHomeStarID falls back to owned star");
    CHECK(pick_color_fallback_home_star(0xFFFFFFFFu, false, {}) == 0xFFFFFFFFu,
          "no owned stars yields 0xFFFFFFFF (palette fallback)");

    // Palette fallback stays within Spore's 12 valid palette IDs (0x53DBCF3..0x53DBCFE)
    for (uint32_t i = 0; i < 24; i++) {
        uint32_t pal = fallback_empire_palette_id(0x80000000u + i);
        CHECK(pal >= kEmpirePaletteBase && pal < kEmpirePaletteBase + kEmpirePaletteCount,
              "fallback palette id in Spore 12-color range");
    }
}

static void test_r7_hp_floor_and_cinematic_guards()
{
    printf("space_rivals: R7 DestroyCity HP floor and intro cinematic guards (BUG-1582)\n");
    using namespace spacerivals;

    // HP floor keeps protected homeworld cities above 0 HP so DestroyCity never loops forever
    CHECK(std::fabs(r7_city_hp_floor(1000.0f) - 200.0f) < 0.01f, "20% floor for 1000 max HP");
    CHECK(std::fabs(r7_city_hp_floor(500.0f) - 100.0f) < 0.01f, "100 HP floor for 500 max HP");
    CHECK(std::fabs(r7_city_hp_floor(200.0f) - 100.0f) < 0.01f, "min 100 HP floor for 200 max HP");
    CHECK(std::fabs(r7_city_hp_floor(60.0f) - 60.0f) < 0.01f, "floor never exceeds max HP for small buildings");
    CHECK(std::fabs(r7_city_hp_floor(0.0f) - kR7CityHpFloorMin) < 0.01f, "zero max HP falls back to 100 HP");
    CHECK(std::fabs(r7_city_hp_floor(-10.0f) - kR7CityHpFloorMin) < 0.01f, "negative max HP falls back to 100 HP");
    CHECK(std::fabs(r7_city_hp_floor(NAN) - kR7CityHpFloorMin) < 0.01f, "NaN max HP falls back to 100 HP");

    // Star transfer / CaptureSystem guards
    CHECK(!r7_should_block_star_transfer(true, false, true, 0x80000001u, 0x80000002u),
          "intro cinematic suppresses false-positive star transfer block");
    CHECK(!r7_should_block_star_transfer(true, false, false, 0x80000001u, 0x80000001u),
          "idempotent same-owner refresh is allowed");
    CHECK(!r7_should_block_star_transfer(true, true, false, 0x80000001u, 0x80000002u),
          "emigrating_guard bypasses star transfer block");
    CHECK(r7_should_block_star_transfer(true, false, false, 0x80000001u, 0x80000002u),
          "hostile empire takeover on protected home star is blocked");
    CHECK(r7_should_block_star_transfer(true, false, false, 0x80000001u, 0xFFFFFFFFu),
          "clearing protected home star to unowned is blocked");
    CHECK(!r7_should_block_star_transfer(false, false, false, 0x80000001u, 0x80000002u),
          "unprotected star transfer allowed");

    // City capture progress guards
    CHECK(!r7_should_block_city_capture(true, true, 0x80000001u, 0x80000002u, 0.5f),
          "cinematic suppresses city capture block");
    CHECK(!r7_should_block_city_capture(true, false, 0x80000001u, 0x80000001u, 0.5f),
          "self-pol capture progress is allowed");
    CHECK(!r7_should_block_city_capture(true, false, 0x80000001u, 0x80000002u, 0.0f),
          "zero capture progress is allowed");
    CHECK(!r7_should_block_city_capture(true, false, 0x80000001u, 0xFFFFFFFFu, 0.5f),
          "clear-captor sentinel 0xFFFFFFFF is allowed");
    CHECK(r7_should_block_city_capture(true, false, 0x80000001u, 0x80000002u, 0.25f),
          "rival capture progress on protected homeworld city is blocked");

    // Notice suppression
    CHECK(!r7_should_emit_notice(true, true), "no R7 notice during cinematic");
    CHECK(!r7_should_emit_notice(false, false), "no R7 notice without rival attacker");
    CHECK(r7_should_emit_notice(false, true), "R7 notice emitted on genuine rival attack");
}

static void test_city_surface_orientation_and_civ_cleanup()
{
    printf("space_rivals: spherical city orientation and Civ->Space homeworld cleanup (BUG-1582)\n");
    using namespace spacerivals;

    // Equatorial city positions used by sanitize_city_pose / ensure_city_count
    for (size_t idx = 0; idx < 6; idx++) {
        float angle = (float)idx * 2.0943951f;
        float lat = (idx % 2 == 0) ? 0.35f : -0.35f;
        float rad = 160.0f;
        float x = rad * std::cos(lat) * std::cos(angle);
        float y = rad * std::cos(lat) * std::sin(angle);
        float z = rad * std::sin(lat);

        // Old buggy identity quaternion is tilted (~70 deg) and must be flagged as NOT upright
        CHECK(!city_quat_upright(x, y, z, 0.0f, 0.0f, 0.0f, 1.0f),
              "identity quaternion at equatorial latitude is detected as tilted");

        float q[4];
        city_surface_quat(x, y, z, q);
        float qn = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        CHECK(std::fabs(qn - 1.0f) < 1e-4f, "surface quaternion is unit length");
        CHECK(city_quat_upright(x, y, z, q[0], q[1], q[2], q[3]),
              "computed surface quaternion is upright along planet normal");
    }

    // Pole edge cases (+Z and -Z)
    float q_north[4], q_south[4];
    city_surface_quat(0.0f, 0.0f, 160.0f, q_north);
    city_surface_quat(0.0f, 0.0f, -160.0f, q_south);
    CHECK(city_quat_upright(0.0f, 0.0f, 160.0f, q_north[0], q_north[1], q_north[2], q_north[3]),
          "north pole surface quaternion is upright");
    CHECK(city_quat_upright(0.0f, 0.0f, -160.0f, q_south[0], q_south[1], q_south[2], q_south[3]),
          "south pole surface quaternion is upright");
    CHECK(!city_quat_upright(0.0f, 0.0f, -160.0f, 0.0f, 0.0f, 0.0f, 1.0f),
          "identity quaternion at south pole is upside-down");

    // Civ->Space homeworld cleanup predicates
    constexpr uint32_t kHostPol = 0x10000001u;
    constexpr uint32_t kGuestPol = 0x10000002u;
    CHECK(!should_cleanup_civ_vehicle(kHostPol, kHostPol), "host own vehicle kept");
    CHECK(should_cleanup_civ_vehicle(kGuestPol, kHostPol), "foreign Civ tank swept");
    CHECK(should_cleanup_civ_vehicle(0xFFFFFFFFu, kHostPol), "rogue/unowned Civ vehicle swept");
    CHECK(!should_cleanup_civ_vehicle(kGuestPol, 0u), "invalid host pol never sweeps");

    CHECK(!should_unify_civ_city(kHostPol, kHostPol), "host own city already unified");
    CHECK(should_unify_civ_city(kGuestPol, kHostPol), "rival Civ city unified to host");
    CHECK(!should_unify_civ_city(0xFFFFFFFFu, kHostPol), "unowned sentinel not unified");
    CHECK(!should_unify_civ_city(kGuestPol, 0xFFFFFFFFu), "invalid host pol never unifies");
}

static void test_emigration_starter_and_colony_unlock()
{
    printf("space_rivals: emigrated guest tutorial/starter/Colony Pack unlock (BUG-1582)\n");
    using namespace spacerivals;

    // Host never gets emigration unlocks
    auto host_p = emigration_unlock_plan(true, true, true, true, false, true, true,
                                         false, false, false, false, false,
                                         false, false, false, false, false, false, false, false);
    CHECK(!host_p.any(), "host gets no emigration unlock");

    // Pre-emigration guest gets nothing
    auto pre_p = emigration_unlock_plan(true, true, false, false, false, true, true,
                                        false, false, false, false, false,
                                        false, false, false, false, false, false, false, false);
    CHECK(!pre_p.any(), "guest before home creation gets no emigration unlock");

    // Fresh emigrated guest gets travel flags, drives, Flight School tools, and 1x Colony Pack
    auto fresh_p = emigration_unlock_plan(true, true, false, true, false, true, true,
                                          false, false, false, false, false,
                                          false, false, false, false, false, false, false, false);
    CHECK(fresh_p.set_first_comm && fresh_p.set_flight_school && fresh_p.set_mission201,
          "emigrated guest unlocks tutorial travel flags");
    CHECK(fresh_p.grant_interplanetary && fresh_p.grant_interstellar && fresh_p.grant_scan && fresh_p.grant_laser &&
              fresh_p.grant_abduct && fresh_p.grant_drop_cargo && fresh_p.grant_health && fresh_p.grant_energy &&
              fresh_p.grant_place_colony,
          "emigrated guest gets starter drives, tools, and Colony Pack");

    // Once Colony Pack was granted (and consumed), it is NOT re-granted endlessly
    auto after_pack = emigration_unlock_plan(true, true, false, true, false, true, true,
                                             true, true, true, true, true,
                                             true, true, true, true, true, true, false, true);
    CHECK(!after_pack.any(), "consumed Colony Pack is not re-granted after initial grant");

    // While hold_grants is true (kept cargo restore), flags unlock immediately while tool grants wait
    auto held_p = emigration_unlock_plan(true, true, false, true, true, true, true,
                                         false, false, false, false, false,
                                         false, false, false, false, false, false, false, false);
    CHECK(held_p.any_flag() && !held_p.any_tool(), "hold_grants defers tool grants but allows flags");
}

static void test_wp4_space_fixes()
{
    printf("space_rivals: WP-4 Space fixes (FUZZ-04, SP-04/12, SP-05, SP-08, SP-10)\n");
    using namespace spacerivals;

    // FUZZ-04: NaN/Inf in HomeRef climate fields must never produce NaN emigration scores
    HomeRef bad_ref;
    bad_ref.star_id = 100;
    bad_ref.planet_id = 0x01000064u;
    bad_ref.atmo = std::numeric_limits<float>::quiet_NaN();
    bad_ref.temp = std::numeric_limits<float>::infinity();
    bad_ref.water = -std::numeric_limits<float>::infinity();
    CandidatePlanet c1;
    c1.star_id = 200;
    c1.planet_id = 0x010000C8u;
    c1.star_type = 4;
    c1.planet_type = 5;
    c1.dist_from_host = 28.0f;
    c1.atmo = 0.5f;
    c1.temp = 0.5f;
    c1.water = 0.5f;
    float sc = score_emigration_planet(c1, bad_ref, rivals::BaseDistance::Middle);
    CHECK(std::isfinite(sc), "NaN/Inf HomeRef produces finite emigration score");
    std::vector<CandidatePlanet> cands = {c1};
    CHECK(pick_emigration_planet(cands, bad_ref, rivals::BaseDistance::Middle, {}) == 0,
          "pick_emigration_planet succeeds even with NaN/Inf HomeRef");

    // SP-04 / SP-12: jump/fly/ally permission check across Together, legacy Space Rivals, and unified Space Rivals
    CHECK(can_jump_to_partner_rel(false, false, rivals::Relation::War, 2), "Together mode always allows jump");
    CHECK(can_jump_to_partner_rel(true, false, rivals::Relation::Neutral, 0), "legacy Space Rivals Ally allows jump");
    CHECK(!can_jump_to_partner_rel(true, false, rivals::Relation::Ally, 1), "legacy Space Rivals Neutral blocks jump");
    CHECK(!can_jump_to_partner_rel(true, false, rivals::Relation::Ally, 2), "legacy Space Rivals War blocks jump");
    CHECK(can_jump_to_partner_rel(true, true, rivals::Relation::Ally, 1), "unified Space Rivals Ally allows jump");
    CHECK(!can_jump_to_partner_rel(true, true, rivals::Relation::Neutral, 0), "unified Space Rivals Neutral blocks jump");
    CHECK(!can_jump_to_partner_rel(true, true, rivals::Relation::War, 0), "unified Space Rivals War blocks jump");

    // SP-05: Space NPC political ID shape validation for guest-region NPC influence
    CHECK(!is_valid_space_npc_pol_id(0u), "zero pol rejected");
    CHECK(!is_valid_space_npc_pol_id(0xFFFFFFFFu), "unowned sentinel rejected");
    CHECK(!is_valid_space_npc_pol_id(0x00001234u), "non-empire low-bit pol rejected");
    CHECK(is_valid_space_npc_pol_id(0x80001234u), "high-bit Space NPC empire pol accepted");

    // SP-08: defer emigration teleport during cinematic, hold_grants, or missing Interstellar Drive
    CHECK(should_defer_emig_teleport(true, true, false, true), "defer during cinematic");
    CHECK(should_defer_emig_teleport(true, false, true, true), "defer during hold_grants");
    CHECK(should_defer_emig_teleport(true, false, false, false), "defer without Interstellar Drive");
    CHECK(!should_defer_emig_teleport(true, false, false, true), "proceed once unlocked and drive present");
    CHECK(!should_defer_emig_teleport(false, true, true, false), "switch off never defers");

    // SP-10 / E4: typed rivals::proposals() selection in F9 Space page (replaces removed sscanf parser)
    {
        rivals::Relations rel;
        CHECK(rel.apply_action(1, 0, rivals::RelAction::ProposeAlly, 1.0).empty(), "propose ally 1->0");
        CHECK(rel.apply_action(2, 0, rivals::RelAction::DeclareWar, 1.0).empty(), "declare war 2->0");
        CHECK(rel.apply_action(2, 0, rivals::RelAction::ProposePeace, 3.0).empty(), "propose peace 2->0");
        CHECK(rel.apply_action(0, 3, rivals::RelAction::ProposeAlly, 4.0).empty(), "propose ally 0->3");
        // Include a stale legacy proposal (3->0 peace) that must be ignored when unified Space Rivals is active
        std::vector<SpaceProposal> stale_legacy = {{3, 0, true}};
        auto unified = select_space_proposals(true, rel.proposals, stale_legacy);
        CHECK(unified.size() == 3u, "typed unified proposals selected (3 active, stale legacy ignored)");
        CHECK(unified[0].from == 1 && unified[0].to == 0 && !unified[0].peace, "typed incoming ally proposal");
        CHECK(unified[1].from == 2 && unified[1].to == 0 && unified[1].peace, "typed incoming peace proposal");
        CHECK(unified[2].from == 0 && unified[2].to == 3 && !unified[2].peace, "typed outgoing ally proposal");
        // Invalid/self proposals filtered cleanly
        std::vector<rivals::Proposal> bad = {{1, 1, rivals::ProposalKind::Ally},
                                             {9, 0, rivals::ProposalKind::Ally},
                                             {2, 0, rivals::ProposalKind::Peace}};
        auto filtered = select_space_proposals(true, bad, stale_legacy);
        CHECK(filtered.size() == 1u && filtered[0].from == 2 && filtered[0].to == 0 && filtered[0].peace,
              "invalid and self typed proposals filtered");
        // When unified Space Rivals is off, legacy proposals are selected cleanly
        auto legacy = select_space_proposals(false, rel.proposals, stale_legacy);
        CHECK(legacy.size() == 1u && legacy[0].from == 3 && legacy[0].to == 0 && legacy[0].peace,
              "legacy proposals used when unified Space Rivals is inactive");
    }
}

static void test_wave_de_fixes()
{
    printf("space_rivals: Wave D+E fixes (H2-4 slot reuse, H13-3 SK_PROGRESS, H16-3/4 draft payout ACK)\n");
    using namespace spacerivals;

    // H2-4: HomeProtectionTable preserves offline player homeworld across slot reuse and EmigrationStore sync
    {
        HomeProtectionTable tbl;
        tbl.set(0, 100, 1001);
        tbl.set(1, 200, 2001); // Alice in slot 1

        // Alice disconnects and Bob reuses slot 1 with home (300, 3001)
        tbl.set(1, 300, 3001);
        uint8_t owner = 0;
        CHECK(tbl.is_protected_planet(2001, &owner) && owner == 255,
              "displaced offline home planet remains protected after slot reuse");
        CHECK(tbl.is_protected_star(200, &owner) && owner == 255,
              "displaced offline home star remains protected after slot reuse");
        CHECK(tbl.should_block_tool(kToolPlanetBuster, 2001, &owner) && owner == 255,
              "Planet Buster blocked on offline player's homeworld");
        CHECK(tbl.should_block_capture(200, 2001, false, &owner) && owner == 255,
              "capture blocked on offline player's homeworld");
        CHECK(tbl.is_protected_planet(3001, &owner) && owner == 1,
              "new slot 1 player's homeworld is also protected");
        CHECK(tbl.total_count() == 3, "total_count includes active and offline protected homes");

        // mark_offline moves active slot home into offline_homes without dropping protection
        tbl.mark_offline(1);
        CHECK(tbl.homes.count(1) == 0, "mark_offline removes active slot entry");
        CHECK(tbl.is_protected_planet(3001, &owner) && owner == 255,
              "mark_offline preserves planet protection");
        CHECK(tbl.is_protected_star(300, &owner) && owner == 255,
              "mark_offline preserves star protection");

        // Reconnecting Alice into slot 2 promotes 2001 back to active and deduplicates offline_homes
        tbl.set(2, 200, 2001);
        CHECK(tbl.is_protected_planet(2001, &owner) && owner == 2,
              "reconnected player's homeworld promoted back to active slot 2");
        CHECK(tbl.offline_homes.count(2001) == 0, "reconnected home removed from offline_homes");

        // sync_from_store imports persisted emigrations as offline protected homes
        EmigrationStore st;
        EmigrationRecord rec;
        rec.orig_home_star = 100;
        rec.orig_home_planet = 1001;
        rec.new_home_star = 400;
        rec.new_home_planet = 4001;
        st.by_key["charlie"] = rec;
        tbl.sync_from_store(st);
        CHECK(tbl.is_protected_planet(4001, &owner) && owner == 255,
              "sync_from_store protects persisted offline guest homeworld");
        CHECK(tbl.is_protected_star(400, &owner) && owner == 255,
              "sync_from_store protects persisted offline guest home star");
        CHECK(tbl.offline_homes.count(1001) == 0, "already-active host home not duplicated in offline_homes");
    }

    // H13-3: SK_PROGRESS NaN/Inf/out-of-range rejection and money clamping
    {
        SpaceRaceStats ok_s;
        ok_s.money = 50000;
        ok_s.dist_to_core = 1234.5f;
        CHECK(sanitize_race_stats(ok_s) && ok_s.money == 50000 && std::fabs(ok_s.dist_to_core - 1234.5f) < 1e-3f,
              "valid SK_PROGRESS accepted unchanged");

        SpaceRaceStats neg_money;
        neg_money.money = -500;
        neg_money.dist_to_core = 0.0f;
        CHECK(sanitize_race_stats(neg_money) && neg_money.money == 0, "negative money clamped to 0");

        SpaceRaceStats huge_money;
        huge_money.money = 2000000000;
        huge_money.dist_to_core = kMaxDistToCore;
        CHECK(sanitize_race_stats(huge_money) && huge_money.money == kMaxSpaceMoney,
              "huge money clamped to kMaxSpaceMoney");

        SpaceRaceStats nan_d;
        nan_d.dist_to_core = std::numeric_limits<float>::quiet_NaN();
        CHECK(!sanitize_race_stats(nan_d), "NaN dist_to_core rejected");

        SpaceRaceStats inf_d;
        inf_d.dist_to_core = std::numeric_limits<float>::infinity();
        CHECK(!sanitize_race_stats(inf_d), "+Inf dist_to_core rejected");

        SpaceRaceStats ninf_d;
        ninf_d.dist_to_core = -std::numeric_limits<float>::infinity();
        CHECK(!sanitize_race_stats(ninf_d), "-Inf dist_to_core rejected");

        SpaceRaceStats neg_d;
        neg_d.dist_to_core = -0.1f;
        CHECK(!sanitize_race_stats(neg_d), "negative dist_to_core rejected");

        SpaceRaceStats huge_d;
        huge_d.dist_to_core = 1.5e6f;
        CHECK(!sanitize_race_stats(huge_d), "dist_to_core > 1e6 rejected");
    }

    // H16-3/4: Civ->Space draft payout delivery (Together + Rivals) and ACKed retry tracker
    {
        // Host delivery gate: Space Together requires only in_space(); Space Rivals waits for space_rivals_active
        CHECK(!host_can_deliver_civ_draft_payout(false, false, false), "host outside Space cannot deliver");
        CHECK(host_can_deliver_civ_draft_payout(true, false, false),
              "host delivers Civ draft payout in Space Together without Space Rivals");
        CHECK(!host_can_deliver_civ_draft_payout(true, true, false),
              "host in Space Rivals waits for spaceext::rivals() split before delivering");
        CHECK(host_can_deliver_civ_draft_payout(true, true, true),
              "host delivers Civ draft payout once Space Rivals is active");

        // Guest readiness on Host: Space Rivals strictly gates on emig_applied (not roster_of alone)
        CHECK(!guest_ready_for_civ_draft_payout(true, false, true),
              "Space Rivals guest with roster but unapplied emigration is NOT ready for payout");
        CHECK(guest_ready_for_civ_draft_payout(true, true, false),
              "Space Rivals guest with emig_applied is ready for payout");
        CHECK(guest_ready_for_civ_draft_payout(false, false, true),
              "Space Together guest with roster is ready for payout");
        CHECK(!guest_ready_for_civ_draft_payout(false, false, false),
              "Space Together guest without roster waits");

        // Guest local apply gate
        CHECK(guest_can_apply_civ_draft_payout(true, false, false, false, false, false, false),
              "Space Together guest applies payout immediately without budget_known or rivals");
        CHECK(!guest_can_apply_civ_draft_payout(true, true, false, false, false, false, false),
              "guest in personal Space save (space_other) never applies host Civ payout");
        CHECK(!guest_can_apply_civ_draft_payout(true, false, true, true, false, true, true),
              "Space Rivals guest waits for budget_known");
        CHECK(!guest_can_apply_civ_draft_payout(true, false, true, true, true, true, false),
              "Space Rivals guest waits for emigration home_created");
        CHECK(guest_can_apply_civ_draft_payout(true, false, true, true, true, true, true),
              "Space Rivals guest applies once budget_known and emigrated");

        // DraftPayoutTracker ACK + retry + disconnect preservation
        DraftPayoutTracker tr;
        uint32_t seq1 = 0, seq2 = 0;
        CHECK(tr.prepare_send(1, 15000, 10.0, seq1) && seq1 == 1, "first send allocates seq 1");
        CHECK(!tr.prepare_send(1, 15000, 12.0, seq2), "no retry before cooldown elapses");
        CHECK(tr.prepare_send(1, 15000, 15.0, seq2) && seq2 == seq1,
              "retry after cooldown reuses same seq so guest deduplicates");
        CHECK(!tr.on_ack(1, 999), "wrong seq ACK rejected");
        CHECK(tr.inflight.count(1) == 1, "inflight retained after bad ACK");

        // Guest disconnects before ACKing -> inflight cleared, pending_payout stays intact for rejoin
        tr.on_leave(1);
        CHECK(tr.inflight.count(1) == 0, "disconnect clears inflight entry");
        uint32_t seq3 = 0;
        CHECK(tr.prepare_send(1, 15000, 20.0, seq3) && seq3 == 2,
              "rejoined guest gets fresh seq for preserved payout");
        CHECK(tr.on_ack(1, seq3), "matching ACK consumes inflight payout");
        CHECK(!tr.on_ack(1, seq3), "duplicate ACK ignored");
        CHECK(tr.inflight.empty(), "inflight empty after ACK");
    }
    // BUG-1732: OP_HOMES_SYNC rebuild prunes stale active & offline protected homeworlds from prior saves/emigrations
    {
        HomeProtectionTable ht;
        ht.set(0, 100, 1001);
        ht.set(1, 200, 2001);
        ht.add_offline(300, 3001);
        CHECK(ht.is_protected_planet(2001) && ht.is_protected_planet(3001), "old homes protected before rebuild");

        std::vector<ProtectedHome> active_new = {{0, 100, 1001}, {1, 250, 2501}};
        std::vector<std::pair<uint32_t, uint32_t>> offline_new = {{400, 4001}};
        ht.rebuild(active_new, offline_new);

        CHECK(ht.is_protected_planet(1001) && ht.is_protected_planet(2501), "new active homes protected");
        CHECK(ht.is_protected_planet(4001), "new offline home protected");
        CHECK(!ht.is_protected_planet(2001), "stale emigrated home pruned");
        CHECK(!ht.is_protected_planet(3001), "stale offline home pruned");
        CHECK(!ht.is_protected_star(200) && !ht.is_protected_star(300), "stale home stars pruned");
    }
}

static void test_bug1815_space_rivals_gameplay()
{
    printf("space_rivals: BUG-1815 gameplay design (GD-16, GD-21, GD-22, GD-23, GD-43, GD-48)\n");
    using namespace spacerivals;

    // GD-16: Legacy Space rivalry mode switch blocked whenever unified Rivals manages Space or locked mid-session
    CHECK(!legacy_rivalry_mode_switch_blocked(false, false, false), "standalone Space allows legacy switch");
    CHECK(legacy_rivalry_mode_switch_blocked(true, true, false), "Space Rivals blocks legacy mode switch");
    CHECK(legacy_rivalry_mode_switch_blocked(true, false, true), "mid-session lock blocks legacy mode switch");
    CHECK(!legacy_rivalry_mode_switch_blocked(true, false, false), "pre-start Together allows switch");

    // GD-21: War/homeworld gates on hostile Space world packets + PvE Grox/NPC/pirate scoping
    CHECK(allow_rivals_world_packet(false, true, false, true, false), "Together mode allows world packets");
    CHECK(!allow_rivals_world_packet(true, true, false, true, true),
          "Rivals blocks non-owner mutation on protected homeworld even at War");
    CHECK(allow_rivals_world_packet(true, true, true, false, false),
          "Rivals allows homeworld owner to mutate their own homeworld");
    CHECK(!allow_rivals_world_packet(true, false, false, true, false),
          "Rivals blocks hostile world packet on rival colony at peace/ally");
    CHECK(allow_rivals_world_packet(true, false, false, true, true),
          "Rivals allows hostile world packet on rival non-homeworld colony at War");
    CHECK(allow_rivals_world_packet(true, false, false, false, false),
          "Rivals allows world packet on unowned planet");
    CHECK(should_block_non_owner_homeworld_action(true, true, false), "non-owner blocked on protected homeworld");
    CHECK(!should_block_non_owner_homeworld_action(true, true, true), "owner allowed on own protected homeworld");

    // PvE Grox/NPC/pirate scoping on protected homeworlds
    constexpr uint32_t kMyPol = 0x80000001u;
    constexpr uint32_t kRivalMirrorPol = 0x80000099u;
    constexpr uint32_t kGroxPol = 0x80000042u;
    CHECK(!is_rival_homeworld_attacker(0, 0, kGroxPol, kMyPol, false, false),
          "Grox attacking our own homeworld is PvE (not rival)");
    CHECK(!is_rival_homeworld_attacker(0, 0, 0xFFFFFFFFu, kMyPol, false, false),
          "pirates attacking our own homeworld are PvE (not rival)");
    CHECK(is_rival_homeworld_attacker(0, 0, kRivalMirrorPol, kMyPol, true, false),
          "rival mirror attacking our own homeworld is blocked as rival");
    CHECK(is_rival_homeworld_attacker(0, 0, kGroxPol, kMyPol, false, true),
          "remote relayed action on our homeworld is blocked as rival");
    CHECK(is_rival_homeworld_attacker(1, 0, kMyPol, kMyPol, false, false),
          "local player attacking rival homeworld is blocked as rival");
    CHECK(!is_rival_homeworld_attacker(1, 0, kGroxPol, kMyPol, false, false),
          "NPC attacking rival homeworld is PvE");
    CHECK(!r7_should_block_star_transfer(true, false, false, kMyPol, kGroxPol, false),
          "PvE star transfer not blocked by R7");
    CHECK(!r7_should_block_city_capture(true, false, kMyPol, kGroxPol, 0.5f, false),
          "PvE city capture not blocked by R7");
    CHECK(!r7_should_block_destroy_city(true, false), "PvE DestroyCity not blocked by R7");
    CHECK(r7_should_block_destroy_city(true, true), "rival DestroyCity blocked on protected homeworld");

    // GD-22: War colony capture relay predicate
    CHECK(should_relay_war_colony_capture(true, false, true, true, 1, 0),
          "War capture of rival non-homeworld colony relays loss");
    CHECK(!should_relay_war_colony_capture(true, true, true, true, 1, 0),
          "protected homeworld never relays capture loss");
    CHECK(!should_relay_war_colony_capture(true, false, false, true, 1, 0),
          "peacetime transfer does not relay capture loss");
    CHECK(!should_relay_war_colony_capture(true, false, true, true, 0, 0),
          "self-capture never relays");

    // GD-23: Guest Influence buy debt tracking + 60s trade/gift cooldown
    int32_t debt = 0;
    CHECK(apply_money_charge_with_debt(20000, 50000, debt) == 20000 && debt == 30000,
          "partial payment leaves 30,000 unpaid debt");
    CHECK(!can_buy_influence_with_debt(100000, 50000, debt), "cannot buy more Influence while debt > 0");
    CHECK(apply_money_charge_with_debt(15000, 0, debt) == 15000 && debt == 15000,
          "subsequent tick deducts 15,000 toward remaining debt");
    CHECK(apply_money_charge_with_debt(40000, 0, debt) == 15000 && debt == 0,
          "final tick clears remaining 15,000 debt");
    CHECK(can_buy_influence_with_debt(60000, 50000, debt), "buying re-enabled once debt == 0");
    CHECK(kInfTradeGiftCooldownSecs == 60.0 && kPeerInfEarnCooldownSecs == 60.0,
          "trade/gift Influence cooldown raised to 60s");

    // GD-43: Space Chronicle scoring tracker (deduplicated, baseline-aware, capped)
    SpaceChronicleTracker tr;
    tr.seed_colonies(0, {1001u}); // starting homeworld
    CHECK(tr.note_colony(0, 1001u, false) == 0, "baseline colony awards 0");
    CHECK(tr.note_colony(0, 2001u, true) == 0, "homeworld colony awards 0");
    int32_t col_total = 0;
    for (uint32_t i = 1; i <= 15; i++)
        col_total += tr.note_colony(0, 3000u + i, false);
    CHECK(col_total == 100, "colonies award +10 each capped at 10 colonies (100 pts)");
    CHECK(tr.note_colony(0, 3001u, false) == 0, "duplicate colony awards 0");

    tr.seed_allies(1, {0x80000010u});
    CHECK(tr.note_ally(1, 0x80000010u) == 0, "baseline ally awards 0");
    CHECK(tr.note_ally(1, 0x80000020u) == ::rivals::kPtsSpaceAlly, "new NPC ally awards +20");
    CHECK(tr.note_ally(1, 0x80000020u) == 0, "duplicate NPC ally awards 0");

    CHECK(tr.note_war_capture(0, 555u, true) == 0, "homeworld star never awards war capture points");
    CHECK(tr.note_war_capture(0, 555u, false) == ::rivals::kPtsWarWon, "war capture awards +40");
    CHECK(tr.note_war_capture(0, 555u, false) == 0, "duplicate star war capture awards 0");

    // GD-48: Emigration Red spice & Galactic Core distance parity + persisted colony_pack_granted
    HomeRef ref;
    ref.star_id = 100;
    ref.planet_id = 1001;
    ref.type = 5;
    ref.spice_id = kSpiceRed;
    ref.dist_to_core = 350.0f;

    auto c_purple_close = make_cand(401, 4011, 28.0f, 5, false);
    c_purple_close.spice_id = 0x1CA01565u; // Purple Spice
    c_purple_close.dist_to_core = 350.0f;

    auto c_red_far_core = make_cand(402, 4021, 28.0f, 5, false);
    c_red_far_core.spice_id = kSpiceRed;
    c_red_far_core.dist_to_core = 250.0f; // 100 pc closer to core (unfair advantage!)

    auto c_red_equal_core = make_cand(403, 4031, 29.0f, 5, false);
    c_red_equal_core.spice_id = kSpiceRed;
    c_red_equal_core.dist_to_core = 352.0f; // within 5 pc tolerance + Red spice

    std::vector<CandidatePlanet> eq_cands = {c_purple_close, c_red_far_core, c_red_equal_core};
    CHECK(pick_emigration_planet(eq_cands, ref, ::rivals::BaseDistance::Middle, {}) == 2,
          "emigration picks Red spice planet with matching Galactic Core radial distance");

    // EmigrationStore persists colony_pack_granted and stays backwards-compatible with legacy 3-field blobs
    EmigrationStore st;
    EmigrationRecord er;
    er.orig_home_star = 100;
    er.orig_home_planet = 1001;
    er.new_home_star = 403;
    er.new_home_planet = 4031;
    er.target_cities = 3;
    er.old_planet_name = "Terra";
    er.new_planet_name = "Nova";
    er.colony_pack_granted = true;
    st.by_key["guest_a"] = er;
    auto enc = st.encode();
    EmigrationStore dec;
    CHECK(dec.decode(enc) && dec.by_key["guest_a"].colony_pack_granted,
          "EmigrationStore roundtrips colony_pack_granted=true");

    std::string legacy_blob = "emig guest_old 100 1001 500 5001 3|Terra|OldNova\n";
    EmigrationStore dec_leg;
    CHECK(dec_leg.decode(std::vector<uint8_t>(legacy_blob.begin(), legacy_blob.end())) &&
              dec_leg.by_key["guest_old"].new_planet_name == "OldNova" &&
              !dec_leg.by_key["guest_old"].colony_pack_granted,
          "legacy 3-field EmigrationStore blob decodes cleanly with colony_pack_granted=false");
}

static void test_bug14_pending_host_money()
{
    using namespace spacerivals;
    std::vector<PendingHostMoney> queue = {{9u, 9999}, {10u, -50000}, {10u, 12000}};
    std::vector<int> deltas;
    std::vector<PendingHostMoney> kept;

    // 1. Transiently out of Space (e.g. editor): drop stale epoch 9, retain same epoch 10
    partition_pending_host_money(queue, true, true, false, false, 10u, deltas, kept);
    CHECK(deltas.empty(), "out of Space does not apply host budget delta immediately");
    CHECK(kept.size() == 2 && kept[0].epoch == 10u && kept[0].delta == -50000 && kept[1].delta == 12000,
          "out of Space drops stale epoch and retains same-epoch host budget deltas");

    // 2. Also retain when in_space is true but money_ptr is not ready yet
    std::vector<PendingHostMoney> kept2;
    partition_pending_host_money(kept, true, true, true, false, 10u, deltas, kept2);
    CHECK(deltas.empty() && kept2.size() == 2, "missing money_ptr retains same-epoch host budget deltas");

    // 3. Returning to Space with valid money_ptr applies retained deltas in order and drains queue
    std::vector<PendingHostMoney> kept3;
    partition_pending_host_money(kept2, true, true, true, true, 10u, deltas, kept3);
    CHECK(deltas.size() == 2 && deltas[0] == -50000 && deltas[1] == 12000 && kept3.empty(),
          "returning to Space applies retained deltas in order and empties queue");

    // 4. World epoch change drops old world's deltas
    partition_pending_host_money(kept, true, true, true, true, 11u, deltas, kept3);
    CHECK(deltas.empty() && kept3.empty(), "world epoch change drops prior world's pending host budget deltas");

    // 5. Disconnect or non-host drops all pending host deltas
    partition_pending_host_money(kept, false, true, true, true, 10u, deltas, kept3);
    CHECK(deltas.empty() && kept3.empty(), "disconnected session drops pending host budget deltas");
    partition_pending_host_money(kept, true, false, true, true, 10u, deltas, kept3);
    CHECK(deltas.empty() && kept3.empty(), "non-host drops pending host budget deltas");
}

static void test_p2_11_shrink_city_ptrs()
{
    int c0 = 10, c1 = 20, c2 = 30, c3 = 40;
    void* arr[4] = {&c0, &c1, &c2, &c3};
    std::vector<void*> freed;
    auto on_free = [&](void* p) { freed.push_back(p); };

    // Shrinking from 4 to 2 frees tail slots [2..3] before nulling them and preserves [0..1]
    size_t kept = spaceallies::shrink_city_ptrs(arr, 4, 2, on_free);
    CHECK(kept == 2, "shrink_city_ptrs returns new count");
    CHECK(arr[0] == &c0 && arr[1] == &c1, "shrink_city_ptrs keeps head entries intact");
    CHECK(arr[2] == nullptr && arr[3] == nullptr, "shrink_city_ptrs nulls truncated tail slots");
    CHECK(freed.size() == 2 && freed[0] == &c2 && freed[1] == &c3,
          "shrink_city_ptrs frees every truncated tail cCityData pointer before nulling");

    // No-op when want >= cur
    freed.clear();
    CHECK(spaceallies::shrink_city_ptrs(arr, 2, 2, on_free) == 2 && freed.empty(),
          "shrink_city_ptrs is a no-op when want == cur");
    CHECK(spaceallies::shrink_city_ptrs(arr, 2, 3, on_free) == 2 && freed.empty(),
          "shrink_city_ptrs is a no-op when want > cur");
    CHECK(spaceallies::shrink_city_ptrs(nullptr, 2, 1, on_free) == 2 && freed.empty(),
          "shrink_city_ptrs handles null begin safely");
}

static void test_pass2_space_rivals_fixes()
{
    using namespace spacerivals;
    // Pass 2 (#320 #8a): r7_destroy_has_attacker returns true for local attacker attacking rival homeworld
    CHECK(r7_destroy_has_attacker(0x80000010u, 0x80000010u, false, false),
          "local player attacking rival homeworld triggers R7 notice");
    CHECK(r7_destroy_has_attacker(0x80000099u, 0x80000010u, true, false),
          "mirror empire attacker triggers R7 notice");
    CHECK(r7_destroy_has_attacker(0xFFFFFFFFu, 0x80000010u, false, true),
          "remote action attacker triggers R7 notice");
    CHECK(!r7_destroy_has_attacker(0xFFFFFFFFu, 0x80000010u, false, false),
          "environmental/unknown attacker does not trigger R7 notice");
    CHECK(!r7_destroy_has_attacker(0x80000077u, 0x80000010u, false, false),
          "unrelated NPC attacker does not trigger R7 notice");

    // Pass 2 (#320 #8b): GuestEmigMachine::needs_task does not spin while landed on a non-home Host colony
    EmigrationRecord rec{};
    rec.player_id = 1;
    rec.orig_home_star = 100;
    rec.orig_home_planet = 1001;
    rec.new_home_star = 200;
    rec.new_home_planet = 2001;
    GuestEmigMachine sm;
    sm.mark_home_created(1, 2001);
    CHECK(!sm.needs_task(1, rec, 2001, 0, 3001, 300, true),
          "no 60 Hz task spin when landed on non-home Host colony surface");
    CHECK(sm.next_step(1, rec, 2001, 0, 3001, 300, true) == EmigStep::None,
          "next_step defers while landed on non-home Host colony surface");
    CHECK(sm.needs_task(1, rec, 2001, 1, 0, 300, false),
          "liftoff from non-home Host colony resumes relinquish task");
    CHECK(sm.next_step(1, rec, 2001, 1, 0, 300, false) == EmigStep::RelinquishHost,
          "next_step advances to RelinquishHost after liftoff");

    // Pass 2 (#302 #8): Rival PO_UBER_TURRET & Embassy attribution classification
    CHECK(classify_rival_place_object(false, false, true, false) == RivalPlaceObjAction::ApplyNative,
          "Together mode applies Uber Turret natively");
    CHECK(classify_rival_place_object(false, false, false, true) == RivalPlaceObjAction::ApplyNative,
          "Together mode applies Embassy natively");
    CHECK(classify_rival_place_object(true, true, true, false) == RivalPlaceObjAction::ApplyNative,
          "Rivals self Uber Turret applies natively");
    CHECK(classify_rival_place_object(true, false, false, true) == RivalPlaceObjAction::SkipRivalEmbassy,
          "Rivals skips free Embassy from rival placement");
    CHECK(classify_rival_place_object(true, false, true, false) == RivalPlaceObjAction::RestampUberTurret,
          "Rivals restamps Uber Turret to rival mirror pol");
    CHECK(classify_rival_place_object(true, false, false, false) == RivalPlaceObjAction::ApplyNative,
          "Rivals ordinary colony building applies natively");

    // Pass 2 (#302 #8 follow-up): Planet_Enter Uber Turret hook classification & off-planet persistence
    CHECK(classify_place_uber_hook(false, true, 0x80000099u, 0x80000010u) == PlaceUberHookAction::NormalTool,
          "tool use in Rivals follows normal tool path");
    CHECK(classify_place_uber_hook(false, false, 0x80000099u, 0x80000010u) == PlaceUberHookAction::NormalTool,
          "tool use in Together follows normal tool path");
    CHECK(classify_place_uber_hook(true, false, 0x80000099u, 0x80000010u) == PlaceUberHookAction::PlanetEnterNative,
          "Planet_Enter in Together runs natively without block/broadcast");
    CHECK(classify_place_uber_hook(true, true, 0x80000010u, 0x80000010u) == PlaceUberHookAction::PlanetEnterNative,
          "Planet_Enter on own planet in Rivals runs natively without re-stamp");
    CHECK(classify_place_uber_hook(true, true, 0u, 0x80000010u) == PlaceUberHookAction::PlanetEnterNative,
          "Planet_Enter on unowned planet (pol 0) runs natively");
    CHECK(classify_place_uber_hook(true, true, 0xFFFFFFFFu, 0x80000010u) == PlaceUberHookAction::PlanetEnterNative,
          "Planet_Enter on invalid pol (0xFFFFFFFF) runs natively");
    CHECK(classify_place_uber_hook(true, true, 0x80000099u, 0x80000010u) == PlaceUberHookAction::PlanetEnterRestamp,
          "Planet_Enter on Rival colony/homeworld in Rivals re-stamps Uber Turret to planet owner pol");
    CHECK(persist_offplanet_uber_only(RivalPlaceObjAction::ApplyNative),
          "off-planet Uber Turret persists directly in Together/self");
    CHECK(persist_offplanet_uber_only(RivalPlaceObjAction::RestampUberTurret),
          "off-planet Rival Uber Turret persists directly into rec+0x134 so Planet_Enter spawns & re-stamps it");
    CHECK(!persist_offplanet_uber_only(RivalPlaceObjAction::SkipRivalEmbassy),
          "SkipRivalEmbassy never takes Uber Turret persistence path");
}

static void test_pass3_space_rivals_fixes()
{
    printf("space_rivals: Pass 3 fixes (SGA-03, SGA-18, SGA-20, SGA-33)\n");
    using namespace spacerivals;

    // SGA-03: Colony-loss drain task avoids 60 Hz spin when all queued losses are on the landed star.
    CHECK(!has_drainable_colony_loss({}, 0u), "empty colony loss queue needs no drain");
    CHECK(!has_drainable_colony_loss({101u}, 101u), "queued loss on landed star does not spin");
    CHECK(has_drainable_colony_loss({101u}, 0u), "queued loss drains once lifted off");
    CHECK(has_drainable_colony_loss({101u, 202u}, 101u), "another off-planet queued loss still drains");

    // SGA-18: Hostile NPC survives 20+ Neutral empires; allied strictly requires flag_ally; sync list uncapped from 16.
    std::vector<SpaceNpcSnapshot> crowded;
    for (uint32_t i = 1; i <= 20; i++)
        crowded.push_back({0x80002000u + i, "Neutral-" + std::to_string(i), 10.0f, false, false});
    crowded.push_back({0x80002900u, "FriendlyNoAllyFlag", 85.0f, false, false}); // rel >= 70 but NO alliance flag
    crowded.push_back({0x80002901u, "HostileEnemy", -60.0f, false, true});
    crowded.push_back({0x80002902u, "TrueAlly", 75.0f, true, false});

    auto ui_list = build_space_npc_ui_list(crowded, true);
    CHECK(ui_list.size() == kMaxSpaceNpcUiEntries, "UI list capped at 16");
    CHECK(ui_list[0].npc_id == 0x80002902u && ui_list[0].allied && ui_list[0].can_protect,
          "true ally (flag_ally) ranked #1 with can_protect=true");
    CHECK(ui_list[1].npc_id == 0x80002901u && ui_list[1].hostile && !ui_list[1].allied,
          "hostile NPC ranked #2 ahead of 20 neutral empires (not evicted)");

    auto sync_list = build_space_npc_list_capped(crowded, true, 64);
    CHECK(sync_list.size() == 23, "guest_sync_npc_rels list keeps all 23 met NPCs beyond 16-entry UI cap");
    bool checked_no_flag = false;
    for (const auto& item : sync_list) {
        if (item.npc_id == 0x80002900u) {
            CHECK(!item.allied && !item.can_protect, "rel >= 70 without flag_ally is NOT allied / protectable");
            checked_no_flag = true;
        }
    }
    CHECK(checked_no_flag, "high-rel non-allied empire found in sync list");

    // SGA-20: space.rivals.emig v2 persists FinaleState + SpaceChronicleTracker (even when emig store empty),
    // while remaining backward-compatible with v1 emig-only blobs.
    EmigrationStore emig;
    EmigrationRecord er;
    er.orig_home_star = 100u;
    er.orig_home_planet = 0x01000064u;
    er.new_home_star = 200u;
    er.new_home_planet = 0x020000C8u;
    er.target_cities = 3;
    er.old_planet_name = "Earth";
    er.new_planet_name = "Mars";
    er.colony_pack_granted = true;
    emig.by_key["guestA"] = er;

    FinaleState fin;
    CHECK(fin.claim_first(1), "player 1 claims core first");
    fin.winner = 1;
    fin.bonus = kPtsCoreFinale;
    fin.totals[0] = 100;
    fin.totals[1] = 290;

    SpaceChronicleTracker chr;
    CHECK(chr.note_colony(0, 0x01000333u, false) == ::rivals::kPtsSpaceColony, "note colony");
    CHECK(chr.note_ally(1, 0x80000055u) == ::rivals::kPtsSpaceAlly, "note ally");
    CHECK(chr.note_war_capture(1, 777u, false) == ::rivals::kPtsWarWon, "note war capture");
    CHECK(chr.has_any(), "chronicle tracker reports non-empty state");

    auto v2_blob = encode_space_rivals_store_v2(emig, fin, chr);
    EmigrationStore out_emig;
    FinaleState out_fin;
    SpaceChronicleTracker out_chr;
    CHECK(decode_space_rivals_store(2u, v2_blob, out_emig, out_fin, out_chr), "v2 blob decodes cleanly");
    CHECK(out_emig.by_key.count("guestA") == 1 && out_emig.by_key["guestA"].new_home_star == 200u,
          "v2 preserves emigration store");
    CHECK(out_fin.awarded && out_fin.first_player == 1 && out_fin.winner == 1 && out_fin.totals[1] == 290,
          "v2 preserves FinaleState");
    CHECK(!out_fin.claim_first(0), "reloaded FinaleState rejects second Core +150 claim");
    CHECK(out_chr.note_war_capture(1, 777u, false) == 0, "reloaded wars_won rejects duplicate war capture award");
    CHECK(out_chr.note_colony(0, 0x01000333u, false) == 0, "reloaded colonies rejects duplicate colony award");
    CHECK(out_chr.note_ally(1, 0x80000055u) == 0, "reloaded allies rejects duplicate ally award");

    // Empty emig store with FinaleState still roundtrips in v2
    EmigrationStore empty_emig;
    auto fin_only_blob = encode_space_rivals_store_v2(empty_emig, fin, SpaceChronicleTracker{});
    CHECK(decode_space_rivals_store(2u, fin_only_blob, out_emig, out_fin, out_chr), "finale-only v2 decodes");
    CHECK(out_emig.by_key.empty() && out_fin.awarded && out_fin.first_player == 1, "finale-only v2 preserved");

    // Legacy v1 blob fallback
    auto v1_blob = emig.encode();
    CHECK(decode_space_rivals_store(1u, v1_blob, out_emig, out_fin, out_chr), "v1 fallback decodes cleanly");
    CHECK(out_emig.by_key.count("guestA") == 1 && !out_fin.awarded && !out_chr.has_any(),
          "v1 fallback restores emig with clean finale/chronicle");

    // SGA-33: RecentStarOwnership validates ownership + grace window and rejects spoofed stars.
    RecentStarOwnership own;
    own.note(1, 555u, 100.0);
    CHECK(own.owned_recently(1, 555u, 110.0), "owned star valid within 15s grace window");
    CHECK(!own.owned_recently(1, 555u, 116.0), "expired star rejected after 15s grace window");
    CHECK(!own.owned_recently(1, 999u, 110.0), "unowned spoofed star rejected");
    CHECK(!own.owned_recently(2, 555u, 110.0), "other player's star rejected");
    own.on_leave(1);
    CHECK(own.count_for(1) == 0u && !own.owned_recently(1, 555u, 110.0), "on_leave clears recent star ownership");

    // Host K_MERGE_FIX deferral while host is in Editor: keep +1500/-1500 until back in same Space world,
    // drop on new world epoch, Rivals re-enable, or disconnect.
    {
        std::vector<PendingHostMoney> q = {{7u, 1500}, {7u, -1500}};
        std::vector<int> apply;
        std::vector<PendingHostMoney> rem;
        // Host in Editor (in_space=false): nothing applied yet, both deltas preserved
        partition_pending_merge_fixes(q, true, true, false, false, false, 7u, apply, rem);
        CHECK(apply.empty() && rem.size() == 2u && rem[0].delta == 1500 && rem[1].delta == -1500,
              "merge fix preserved while host is in editor");
        // Host returns to same Space world (epoch 7): both deltas applied once
        partition_pending_merge_fixes(rem, true, true, false, true, true, 7u, apply, rem);
        CHECK(apply.size() == 2u && apply[0] == 1500 && apply[1] == -1500 && rem.empty(),
              "merge fix applied once upon return to same Space epoch");
        // Host enters a different Space world (epoch 8): pending merge fix discarded
        partition_pending_merge_fixes(q, true, true, false, true, true, 8u, apply, rem);
        CHECK(apply.empty() && rem.empty(), "merge fix discarded on new Space epoch");
        // Rivals re-enabled or disconnected: pending merge fix discarded
        partition_pending_merge_fixes(q, true, true, true, true, true, 7u, apply, rem);
        CHECK(apply.empty() && rem.empty(), "merge fix discarded if Rivals re-enabled");
        partition_pending_merge_fixes(q, false, true, false, true, true, 7u, apply, rem);
        CHECK(apply.empty() && rem.empty(), "merge fix discarded on disconnect");
    }
}

static void test_bug2121_space_wallet_load_transitions()
{
    printf("space_rivals: BUG-2121 tri-state Space wallet isolation across kLoad transitions\n");
    using host_world::SpaceWorld;
    using host_world::SpaceWorldTracker;
    using spacerivals::GuestWalletWorldPolicy;

    struct PendingSet {
        uint32_t epoch = 0;
        uint8_t have = 1;
        int v = 0;
    };

    auto run_transit = [&](uint32_t guest_save, uint32_t host_save_init, uint32_t host_save_after,
                           bool state_before_set, double delivery_ms, bool force_unsolicited_set,
                           int& money_out, bool& ask_sent_out, bool& set_applied_out) {
        SpaceWorldTracker tr;
        GuestWalletWorldPolicy pol;
        uint32_t host_mode_known = host_world::kSpace;
        uint32_t host_save_known = host_save_init;
        int money = 100000;
        bool known = false;
        double last_ask = 0.0;
        std::vector<PendingSet> pending;
        ask_sent_out = false;
        set_applied_out = false;

        // Initial Space + Editor + Load advertisement from Host
        tr.step(true, host_world::kSpace, guest_save, true, host_mode_known, host_save_known);
        host_mode_known = host_world::kEdit;
        tr.step(true, host_world::kSpace, guest_save, true, host_mode_known, host_save_known);
        host_mode_known = host_world::kLoad;
        SpaceWorld ww_load = tr.step(true, host_world::kSpace, guest_save, true, host_mode_known, host_save_known);

        // Tick at t=10.005 while Host is reported in kLoad
        if (GuestWalletWorldPolicy::allows_budget_sync(true, false, ww_load) && !known && 10.005 - last_ask > 2.0) {
            ask_sent_out = true;
            last_ask = 10.005;
        } else if (!known && ww_load == SpaceWorld::Unresolved) {
            pol.reask_when_same = true;
        }

        auto deliver_state = [&]() {
            host_mode_known = host_world::kSpace;
            host_save_known = host_save_after;
        };
        auto deliver_set = [&](int val) {
            SpaceWorld ww = tr.step(true, host_world::kSpace, guest_save, true, host_mode_known, host_save_known);
            bool skip_other = false;
            if (pol.check_set_allowed(true, false, ww, known, skip_other))
                pending.push_back({7u, 1, val});
        };
        auto flush_deferred = [&]() {
            auto q = std::move(pending);
            pending.clear();
            for (const auto& s : q) {
                SpaceWorld ww = tr.step(true, host_world::kSpace, guest_save, true, host_mode_known, host_save_known);
                bool skip_other = false;
                if (!pol.check_set_allowed(true, false, ww, known, skip_other))
                    continue;
                money = s.v;
                known = true;
                set_applied_out = true;
            }
        };

        // Simulate 50 ms PlayerState cadence vs 16/32/60 ms K_SET delivery
        bool state_arrived = state_before_set || delivery_ms >= 50.0;
        if (ask_sent_out || force_unsolicited_set) {
            if (state_arrived)
                deliver_state();
            deliver_set(58234);
            flush_deferred();
            if (!state_arrived)
                deliver_state();
        } else {
            deliver_state();
        }

        // Post-transition tick after Host's PlayerState(kSpace) + MSG_HOST_WORLD arrive
        SpaceWorld ww_after = tr.step(true, host_world::kSpace, guest_save, true, host_mode_known, host_save_known);
        if (GuestWalletWorldPolicy::allows_budget_sync(true, false, ww_after) && !known && pending.empty()) {
            bool reask = pol.consume_reask(true, false, ww_after);
            if (reask || 10.070 - last_ask > 2.0) {
                ask_sent_out = true;
                last_ask = 10.070;
                deliver_set(58234);
                flush_deferred();
            }
        }
        money_out = money;
    };

    // 1. Distinct saves (222 vs 111) across kLoad at 16, 32, and 60 ms: both normal and unsolicited K_SET,
    //    and both delivery orders (K_SET before PlayerState, PlayerState before K_SET) keep 100,000!
    for (double ms : {16.0, 32.0, 60.0}) {
        for (bool state_first : {false, true}) {
            for (bool unsolicited : {false, true}) {
                int money = 0;
                bool ask = false, applied = false;
                run_transit(222u, 111u, 111u, state_first, ms, unsolicited, money, ask, applied);
                CHECK(money == 100000 && !applied && !ask,
                      "BUG-2121: distinct saves keep 100000 across kLoad regardless of 16/32/60ms & delivery order");
            }
        }
    }

    // 2. Shared-world control (111 vs 111) across kLoad: blocked during kLoad, then 58,234 applies once Host resumes Space!
    for (double ms : {16.0, 32.0, 60.0}) {
        int money = 0;
        bool ask = false, applied = false;
        run_transit(111u, 111u, 111u, false, ms, true, money, ask, applied);
        CHECK(money == 58234 && applied && (ms >= 50.0 || ask),
              "BUG-2121: shared-world control discards load-time K_SET and applies 58234 once Host confirms Space");
        run_transit(111u, 111u, 111u, false, ms, false, money, ask, applied);
        CHECK(money == 58234 && applied && ask,
              "BUG-2121: shared-world control sends fresh K_ASK and applies 58234 once Host confirms Space");
    }

    // 3. Legitimate Host slot change from 111 -> 222: blocked during Load, then applies 58,234 once 222 confirmed!
    {
        int money = 0;
        bool ask = false, applied = false;
        run_transit(222u, 111u, 222u, false, 16.0, true, money, ask, applied);
        CHECK(money == 58234 && applied && ask,
              "BUG-2121: legitimate slot change 111->222 eventually applies 58234");
    }

    // 4. Deferred execution re-check: K_SET queued while Same, then Host enters kLoad before deferred flush -> discarded!
    {
        SpaceWorldTracker tr;
        GuestWalletWorldPolicy pol;
        CHECK(tr.step(true, host_world::kSpace, 111u, true, host_world::kSpace, 111u) == SpaceWorld::Same,
              "deferred test starts Same");
        bool skip_other = false;
        CHECK(pol.check_set_allowed(true, false, SpaceWorld::Same, false, skip_other), "queued while Same");
        // Before deferred apply runs, Host enters kLoad
        SpaceWorld ww = tr.step(true, host_world::kSpace, 111u, true, host_world::kLoad, 111u);
        CHECK(ww == SpaceWorld::Unresolved, "Load resolves to Unresolved");
        CHECK(!pol.check_set_allowed(true, false, ww, false, skip_other) && !skip_other && pol.reask_when_same,
              "deferred apply discards stale K_SET during Load and arms reask_when_same");
        // Host switches to different save 333 -> Other blocks reask
        ww = tr.step(true, host_world::kSpace, 111u, true, host_world::kSpace, 333u);
        CHECK(ww == SpaceWorld::Other && !pol.consume_reask(true, false, ww),
              "Other blocks reask when Host loaded a different save");
        // Host returns to 111 -> Same consumes reask immediately
        ww = tr.step(true, host_world::kSpace, 111u, true, host_world::kSpace, 111u);
        CHECK(ww == SpaceWorld::Same && pol.consume_reask(true, false, ww) && !pol.reask_when_same,
              "Same consumes reask immediately once Host returns to 111");
    }

    // 5. Repeated Load, GA (kScenario), old peer (host_save == 0), initial join, and reconnect
    {
        SpaceWorldTracker tr;
        GuestWalletWorldPolicy pol;
        bool skip_other = false;
        // Initial join before first PlayerState: WELCOME match -> Same; mismatch -> Other; 0 -> Unresolved
        CHECK(tr.step(true, host_world::kSpace, 111u, false, 0u, 111u) == SpaceWorld::Same,
              "initial join WELCOME match is Same");
        CHECK(tr.step(true, host_world::kSpace, 222u, false, 0u, 111u) == SpaceWorld::Other,
              "initial join WELCOME mismatch is Other");
        // Repeated kLoad + kScenario keep Other
        CHECK(tr.step(true, host_world::kSpace, 222u, true, host_world::kScenario, 111u) == SpaceWorld::Other,
              "GA kScenario retains Other");
        CHECK(tr.step(true, host_world::kSpace, 222u, true, host_world::kLoad, 111u) == SpaceWorld::Other,
              "first kLoad retains Other");
        CHECK(tr.step(true, host_world::kSpace, 222u, true, host_world::kLoad, 111u) == SpaceWorld::Other,
              "repeated kLoad retains Other");
        // Reconnect clears confirmed_other; old peer with host_save==0 stays Unresolved (refuses money apply)
        tr.reset();
        pol.reset();
        SpaceWorld old_w = tr.step(true, host_world::kSpace, 222u, true, host_world::kSpace, 0u);
        CHECK(old_w == SpaceWorld::Unresolved, "old peer with unknown host_save is Unresolved");
        CHECK(!pol.check_set_allowed(true, false, old_w, false, skip_other) && !skip_other,
              "old peer without positive save identity cannot overwrite Space Rivals budget");
        // Switch-off control (SPORE_FIX_OFF=space.rival_own_save) preserves twin behavior
        CHECK(pol.check_set_allowed(false, false, SpaceWorld::Other, false, skip_other),
              "own_save_fix=false allows legacy twin path");
    }
}

static void test_pass4_space_rivals_and_eco_fixes()
{
    printf("space_rivals: Pass 4 fixes (SGA-08, SGA-10, SGA-12)\n");
    using namespace spacerivals;

    // SGA-08: Preserve Host g_finale and g_chronicle_tracker persisted dedup sets across on_session_end()
    // when g_emig_store_serial != 0 so subsequent disk_save() writes complete v2 state instead of zeros.
    CHECK(should_preserve_rivals_store_on_session_end(1u), "active Host store serial preserves v2 state on session end");
    CHECK(!should_preserve_rivals_store_on_session_end(0u), "zero store serial (Guest) resets state on session end");
    {
        EmigrationStore emig;
        FinaleState fin;
        CHECK(fin.claim_first(0), "Host claims Galaxy Core finale");
        fin.totals[0] = 250;
        fin.totals[1] = 100;
        SpaceChronicleTracker chr;
        chr.seed_colonies(0, {0x01000001u});
        chr.seed_allies(0, {0x80000010u});
        CHECK(chr.note_colony(0, 0x01000002u, false) == rivals::kPtsSpaceColony, "record new colony Chronicle award");
        CHECK(chr.note_ally(0, 0x80000020u) == rivals::kPtsSpaceAlly, "record new NPC ally Chronicle award");
        CHECK(chr.note_war_capture(0, 500u, false) == rivals::kPtsWarWon, "record war capture Chronicle award");

        // Simulate Host on_session_end(): clear ephemeral scan baselines only, keep persisted sets & finale
        chr.clear_baselines();
        CHECK(!chr.baseline_set[0] && chr.baseline_colonies[0].empty(), "colony scan baseline cleared on session end");
        CHECK(!chr.ally_baseline_set[0] && chr.baseline_allies[0].empty(), "ally scan baseline cleared on session end");
        CHECK(chr.has_any() && chr.colonies[0].count(0x01000002u) && chr.allies[0].count(0x80000020u) &&
                  chr.wars_won[0].count(500u),
              "persisted Chronicle dedup sets survive session end for post-disconnect disk_save");
        // Post-disconnect disk_save() roundtrips full v2 finale + Chronicle state
        auto blob = encode_space_rivals_store_v2(emig, fin, chr);
        EmigrationStore e2;
        FinaleState f2;
        SpaceChronicleTracker c2;
        CHECK(decode_space_rivals_store(2u, blob, e2, f2, c2), "v2 store decodes after post-disconnect save");
        CHECK(f2.awarded && f2.first_player == 0 && f2.totals[0] == 250, "finale preserved across session end + save");
        CHECK(c2.colonies[0].count(0x01000002u) && c2.allies[0].count(0x80000020u) && c2.wars_won[0].count(500u),
              "Chronicle dedup sets preserved across session end + save");
    }

    // SGA-10: Solo-save guard blocks Guest Space Rivals world mutations when own_world::space_other() is true
    CHECK(allow_rivals_world_mutation(true, false), "Host allowed when not space_other");
    CHECK(allow_rivals_world_mutation(true, true), "Host never blocked by guest space_other");
    CHECK(allow_rivals_world_mutation(false, false), "Guest on shared session world allowed");
    CHECK(!allow_rivals_world_mutation(false, true), "Guest on personal solo Space save blocked from remote Rivals mutations");

    // SGA-12: K_ECO Rivals permission matrix matches allow_rivals_world_packet
    // Together mode: always allowed
    CHECK(allow_rivals_world_packet(false, true, false, true, false), "Together mode allows K_ECO unconditionally");
    // Rivals mode: owner can sync own colony/homeworld; wild planets allowed; rival homeworld always blocked;
    // rival non-homeworld colony allowed only at War
    CHECK(allow_rivals_world_packet(true, true, true, false, false), "Rivals owner can sync own protected homeworld K_ECO");
    CHECK(allow_rivals_world_packet(true, false, false, false, false), "Rivals allows K_ECO on wild unowned planet");
    CHECK(!allow_rivals_world_packet(true, true, false, true, true), "Rivals blocks non-owner K_ECO on protected homeworld even at War");
    CHECK(!allow_rivals_world_packet(true, false, false, true, false), "Rivals blocks non-War rival K_ECO on rival colony");
    CHECK(allow_rivals_world_packet(true, false, false, true, true), "Rivals allows War rival K_ECO on non-homeworld colony");
}

static void test_pass4_sga13_sga14_adventure_dbpf()
{
    printf("space_rivals: Pass 4 SGA-13 & SGA-14 (.adventure DBPF validation, overflow, pacing, unicast, retry)\n");
    using namespace spaceadv;

    constexpr uint32_t kSid = 0x12345678u;
    constexpr uint32_t kGrp = 0x408A0000u;

    // 1. SGA-13: Mount priority strictly below EditorSaves (1000) and kPrioWorld (2000)
    CHECK(kMountPrio < 1000 && kMountPrio > 0, "SGA-13: adventure DBPF mounts below EditorSaves (1000)");

    // 2. SGA-13: Record allowlist accepts valid adventure + companion metadata + cast creations, rejects arbitrary overrides
    {
        std::vector<dbpf::Entry> good = {
            {{kSid, kAdventureResourceType, kGrp}, 96, 1200, 1200, false},
            {{kSid, kMetaType, kGrp}, 1296, 200, 200, false},
            {{kSid, kPngType, kGrp}, 1496, 800, 800, false},
            {{kSid, kSummaryType, kGrp}, 2296, 128, 128, false},
            {{0xAABBCCDDu, kBemType, 0x40626200u}, 2424, 4096, 4096, false},
            {{0xAABBCCDDu, kCreatureType, 0x40626200u}, 6520, 512, 512, false},
            {{0x11223344u, kBuildingType, 0x40636200u}, 7032, 512, 512, false},
            {{0x55667788u, kVehicleType, 0x40646200u}, 7544, 512, 512, false},
            {{0x99AABBCCu, kUfoType, 0x40656200u}, 8056, 512, 512, false},
            {{0xDDEEFF01u, kFloraType, 0x40666202u}, 8568, 512, 512, false},
        };
        CHECK(validate_entries(kSid, kGrp, good), "SGA-13: valid adventure + cast creation records accepted");

        // Reject missing required adventure resource record
        std::vector<dbpf::Entry> no_adv = {{{kSid, kMetaType, kGrp}, 96, 200, 200, false}};
        CHECK(!validate_entries(kSid, kGrp, no_adv), "SGA-13: rejects package missing 0x366A930D adventure record");

        // Reject arbitrary .prop override (0x00B1B104) in system group or creation group
        auto with_prop_sys = good;
        with_prop_sys.push_back({{0x01020304u, 0x00B1B104u, 0x00000000u}, 9080, 64, 64, false});
        CHECK(!validate_entries(kSid, kGrp, with_prop_sys), "SGA-13: rejects arbitrary group-0 .prop override");

        auto with_prop_crt = good;
        with_prop_crt.push_back({{0xAABBCCDDu, 0x00B1B104u, 0x40626200u}, 9080, 64, 64, false});
        CHECK(!validate_entries(kSid, kGrp, with_prop_crt), "SGA-13: rejects .prop in creation group");

        // Reject mismatched scenario instance in adventure group
        auto with_other_adv = good;
        with_other_adv.push_back({{0x99999999u, kAdventureResourceType, kGrp}, 9080, 128, 128, false});
        CHECK(!validate_entries(kSid, kGrp, with_other_adv), "SGA-13: rejects foreign scenario_id in adventure group");

        // Reject mismatched creation XML type vs group (e.g., .crt type inside building group)
        auto wrong_xml = good;
        wrong_xml.push_back({{0x11223344u, kCreatureType, 0x40636200u}, 9080, 128, 128, false});
        CHECK(!validate_entries(kSid, kGrp, wrong_xml), "SGA-13: rejects mismatched type/group pair");

        // Reject >256 entries
        std::vector<dbpf::Entry> too_many(257, {{0xAABBCCDDu, kMetaType, 0x40626200u}, 96, 16, 16, false});
        too_many[0] = {{kSid, kAdventureResourceType, kGrp}, 96, 128, 128, false};
        CHECK(!validate_entries(kSid, kGrp, too_many), "SGA-13: rejects >256 entries");
    }

    // 3. SGA-13 / SGA-14: 32-bit payload wrap prevention (e.usize near UINT32_MAX must NEVER wrap)
    {
        constexpr uint64_t kLim = kMaxBytes - 4096u;
        CHECK(can_add_payload(0u, (uint32_t)kLim, kLim), "exact boundary fits");
        CHECK(!can_add_payload(1u, (uint32_t)kLim, kLim), "1 byte over limit rejected");
        CHECK(!can_add_payload(1000u, 0xFFFFFFFFu, kLim), "UINT32_MAX does not wrap on 32-bit math");
        CHECK(!can_add_payload(1000u, 0xFFFFFC18u, kLim), "exact 32-bit wrap-to-0 value rejected");
        std::vector<dbpf::Entry> bomb = {
            {{kSid, kAdventureResourceType, kGrp}, 96, 1000, 1000, false},
            {{0xAABBCCDDu, kBemType, 0x40626200u}, 1096, 64, 0xFFFFFC18u, true},
        };
        CHECK(!validate_entries(kSid, kGrp, bomb), "SGA-13/14: validate_entries rejects 32-bit usize wrap bomb");
    }

    // 4. SGA-14: Bounded per-tick chunk pacing, pending_to backpressure, and deduplication
    {
        TxQueue q;
        std::vector<uint8_t> big_pkg(30000u, 0x5Au); // 34 chunks (900 B each)
        CHECK(q.enqueue(2u, kSid, kGrp, 0x1111u, big_pkg), "enqueue first transfer");
        CHECK(!q.enqueue(2u, kSid, kGrp, 0x1111u, big_pkg), "dedup blocks duplicate (peer, scenario_id)");
        CHECK(q.enqueue(3u, kSid, kGrp, 0x1111u, std::vector<uint8_t>(1800u, 0x33u)),
              "distinct target peer allowed concurrently");

        size_t p2_chunks = 0, p3_chunks = 0;
        size_t total_p2_bytes = 0, total_p3_bytes = 0;
        // Backpressure on peer 2 allows peer 3 to drain cleanly without head-of-line blocking
        size_t tick0 = q.drain(
            [](uint8_t peer) { return peer != 2u; },
            [&](uint8_t peer, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, const uint8_t*, uint16_t len) {
                if (peer == 2u) {
                    p2_chunks++;
                    total_p2_bytes += len;
                } else {
                    p3_chunks++;
                    total_p3_bytes += len;
                }
            });
        CHECK(tick0 == 2u && p2_chunks == 0u && p3_chunks == 2u && total_p3_bytes == 1800u,
              "SGA-14: backpressured peer 2 does not stall peer 3");

        // Normal ticks drain at most kMaxChunksPerTick (8) chunks per tick until exact completion
        int ticks = 0;
        while (!q.empty() && ticks < 20) {
            size_t n = q.drain(
                [](uint8_t) { return true; },
                [&](uint8_t peer, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, const uint8_t*, uint16_t len) {
                    CHECK(peer == 2u, "only peer 2 remains");
                    p2_chunks++;
                    total_p2_bytes += len;
                });
            CHECK(n > 0 && n <= kMaxChunksPerTick, "SGA-14: per-tick chunk count strictly bounded");
            ticks++;
        }
        CHECK(q.empty() && ticks == 5 && p2_chunks == 34u && total_p2_bytes == big_pkg.size(),
              "SGA-14: 34 chunks paced across 5 ticks (8+8+8+8+2) with exact total bytes");

        // Peer leave erases only that peer's queued transfers
        CHECK(q.enqueue(1u, kSid, kGrp, 1u, std::vector<uint8_t>(2000u, 1u)), "enqueue peer 1");
        CHECK(q.enqueue(2u, kSid, kGrp, 1u, std::vector<uint8_t>(2000u, 2u)), "enqueue peer 2");
        q.erase_peer(1u);
        CHECK(q.size() == 1u && !q.has_transfer(1u, kSid) && q.has_transfer(2u, kSid),
              "SGA-14: erase_peer removes only departing peer");
    }

    // 5. SGA-14: Unicast relay target detection prevents 3-4p bystander broadcasts
    {
        uint8_t target = 0xFFu;
        // [kind=95, origin=1, mission_id=0 (4B), sub=Chunk(2), target=2, ...]
        uint8_t chunk_for_g2[16] = {kKindAdvMission, 1u, 0, 0, 0, 0, kSubChunk, 2u};
        CHECK(unicast_relay_target(kKindAdvMission, chunk_for_g2, sizeof chunk_for_g2, target) && target == 2u,
              "SGA-14: K_ADV_MISSION DBPF chunk for Guest 2 routes unicast to peer 2");
        // Chunk for Host (target=0) routes to 0 (meaning Host consumes locally with zero relay)
        uint8_t chunk_for_host[16] = {kKindAdvMission, 1u, 0, 0, 0, 0, kSubChunk, 0u};
        CHECK(unicast_relay_target(kKindAdvMission, chunk_for_host, sizeof chunk_for_host, target) && target == 0u,
              "SGA-14: K_ADV_MISSION DBPF chunk for Host routes to target 0 (no guest broadcast)");
        // Broadcast Ask (target=0xFF) still relays normally
        uint8_t ask_all[16] = {kKindAdvMission, 1u, 0, 0, 0, 0, kSubAsk, 0xFFu};
        CHECK(!unicast_relay_target(kKindAdvMission, ask_all, sizeof ask_all, target),
              "SGA-14: target=0xFF Ask keeps broadcast relay");
        // Normal K_ADV_MISSION (mission_id != 0) keeps normal broadcast relay
        uint8_t normal_adv[22] = {kKindAdvMission, 1u, 0x01, 0x00, 0x00, 0x00, kSubChunk, 2u};
        CHECK(!unicast_relay_target(kKindAdvMission, normal_adv, sizeof normal_adv, target),
              "SGA-14: non-zero mission_id keeps normal broadcast relay");
    }

    // 6. SGA-14: Re-request suppression while active assembly is making progress
    {
        CHECK(should_request_dbpf(10.0, false, 0.0, false, 0.0), "initial request allowed");
        CHECK(!should_request_dbpf(14.9, true, 10.0, false, 0.0), "5s cooldown suppresses early retry");
        CHECK(should_request_dbpf(15.1, true, 10.0, false, 0.0), "retry allowed after 5s with no progress");
        CHECK(!should_request_dbpf(16.0, true, 10.0, true, 15.5),
              "SGA-14: suppresses 5s re-request while active assembly received chunk 0.5s ago");
        CHECK(!should_request_dbpf(25.0, true, 10.0, true, 24.0),
              "SGA-14: suppresses re-request throughout sustained multi-second transfer");
        CHECK(should_request_dbpf(25.0, true, 10.0, true, 19.5),
              "SGA-14: resumes retry if assembly stalled for >=5s");
    }
}

static void test_stage_e3_space_dispatch_characterization()
{
    printf("space_rivals: Stage E3 Space message dispatch characterization (host, guest, wrong sender/world, dup, trunc, ext)\n");
    using namespace spacedispatch;

    // 1. Truncated headers (< 2 bytes): rejected before origin check, zero relay, zero dispatch
    {
        uint8_t one_byte[1] = {1u};
        auto d0 = decide_envelope(true, 0u, 1u, nullptr, 0u, true, false);
        auto d1 = decide_envelope(true, 0u, 1u, one_byte, 1u, true, false);
        CHECK(!d0.valid_header && !d0.should_dispatch() && d0.relay == RelayMode::None,
              "E3: empty MSG_SPACE rejected cleanly");
        CHECK(!d1.valid_header && !d1.should_dispatch() && d1.relay == RelayMode::None,
              "E3: 1-byte MSG_SPACE rejected cleanly");
    }

    // 2. Host & Guest normal dispatch across every core spacecoop kind + relay mode matrix
    {
        struct Case {
            uint8_t kind;
            DispatchFamily fam;
        };
        const Case core_cases[] = {
            {1u, DispatchFamily::EventsMissions},  {2u, DispatchFamily::EventsMissions},
            {3u, DispatchFamily::EventsMissions},  {95u, DispatchFamily::EventsMissions},
            {96u, DispatchFamily::EventsMissions}, {4u, DispatchFamily::World},
            {7u, DispatchFamily::World},           {8u, DispatchFamily::World},
            {9u, DispatchFamily::World},           {97u, DispatchFamily::World},
            {98u, DispatchFamily::World},          {101u, DispatchFamily::World},
            {99u, DispatchFamily::CombatTools},    {100u, DispatchFamily::CombatTools},
            {5u, DispatchFamily::Gift},            {6u, DispatchFamily::Gift},
            {102u, DispatchFamily::Escort},
        };
        for (const auto& tc : core_cases) {
            uint8_t pkt_from_g1[16] = {tc.kind, 1u, 1u, 0u, 0u, 0u, 0u, 0u};
            auto dh = decide_envelope(true, 0u, 1u, pkt_from_g1, sizeof pkt_from_g1, true, false);
            CHECK(dh.valid_header && dh.origin_ok && dh.should_dispatch() && dh.family == tc.fam &&
                      dh.relay == RelayMode::BroadcastReliable,
                  "E3: host accepts and reliably broadcasts core kind from guest 1");

            uint8_t pkt_from_host[16] = {tc.kind, 0u, 1u, 0u, 0u, 0u, 0u, 0u};
            auto dg = decide_envelope(false, 1u, 0u, pkt_from_host, sizeof pkt_from_host, true, false);
            CHECK(dg.valid_header && dg.origin_ok && dg.should_dispatch() && dg.family == tc.fam &&
                      dg.relay == RelayMode::None,
                  "E3: guest accepts core kind from host without relaying");

            // Relayed from guest 2 to guest 1 via host (from=0, origin=2)
            uint8_t pkt_relayed[16] = {tc.kind, 2u, 1u, 0u, 0u, 0u, 0u, 0u};
            auto dr = decide_envelope(false, 1u, 0u, pkt_relayed, sizeof pkt_relayed, true, false);
            CHECK(dr.should_dispatch() && dr.family == tc.fam && dr.relay == RelayMode::None,
                  "E3: guest accepts relayed core kind from peer 2");

            // Self-echo dropped on guest (from=0, origin=my_id)
            auto ds = decide_envelope(false, 2u, 0u, pkt_relayed, sizeof pkt_relayed, true, false);
            CHECK(ds.origin_ok && ds.drop_self && !ds.should_dispatch(),
                  "E3: guest drops self-echoed packet");
        }
    }

    // 3. Relay specialization: unreliable ephemeral FX/escort poses vs reliable escort clear/hit vs unicast DBPF
    {
        uint8_t wc_fx[8] = {99u, 1u, 4u, 0u, 0u, 0u, 0u, 0u}; // WC_PLAYER_FX
        auto d_fx = decide_envelope(true, 0u, 1u, wc_fx, sizeof wc_fx, true, false);
        CHECK(d_fx.relay == RelayMode::UnreliableAll && d_fx.family == DispatchFamily::CombatTools,
              "E3: WC_PLAYER_FX relays unreliably");

        uint8_t wc_dmg[8] = {99u, 1u, 1u, 0u, 0u, 0u, 0u, 0u}; // WC_DAMAGE
        auto d_dmg = decide_envelope(true, 0u, 1u, wc_dmg, sizeof wc_dmg, true, false);
        CHECK(d_dmg.relay == RelayMode::BroadcastReliable && d_dmg.family == DispatchFamily::CombatTools,
              "E3: WC_DAMAGE relays reliably");

        uint8_t esc_pose[10] = {102u, 1u, 0u, 0u, 0u, 0u, 3u, 0u, 0u, 0u}; // count=3 (1..8)
        auto d_ep = decide_envelope(true, 0u, 1u, esc_pose, sizeof esc_pose, true, false);
        CHECK(d_ep.relay == RelayMode::UnreliableAll && d_ep.family == DispatchFamily::Escort,
              "E3: non-empty K_ESCORT_STATE poses (1..8) relay unreliably");

        uint8_t esc_clear[10] = {102u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}; // count=0
        auto d_ec = decide_envelope(true, 0u, 1u, esc_clear, sizeof esc_clear, true, false);
        CHECK(d_ec.relay == RelayMode::BroadcastReliable, "E3: K_ESCORT_STATE clear (0) relays reliably");

        uint8_t esc_hit[10] = {102u, 1u, 0u, 0u, 0u, 0u, 0xFFu, 0u, 0u, 0u}; // hit sub-packet
        auto d_eh = decide_envelope(true, 0u, 1u, esc_hit, sizeof esc_hit, true, false);
        CHECK(d_eh.relay == RelayMode::BroadcastReliable, "E3: K_ESCORT_STATE hit (0xFF) relays reliably");

        uint8_t dbpf_g2[16] = {95u, 1u, 0u, 0u, 0u, 0u, spaceadv::kSubChunk, 2u};
        auto d_u2 = decide_envelope(true, 0u, 1u, dbpf_g2, sizeof dbpf_g2, true, false);
        CHECK(d_u2.relay == RelayMode::UnicastReliable && d_u2.relay_target == 2u &&
                  d_u2.family == DispatchFamily::EventsMissions,
              "E3: targeted DBPF chunk relays unicast to guest 2");

        uint8_t dbpf_host[16] = {95u, 1u, 0u, 0u, 0u, 0u, spaceadv::kSubChunk, 0u};
        auto d_u0 = decide_envelope(true, 0u, 1u, dbpf_host, sizeof dbpf_host, true, false);
        CHECK(d_u0.relay == RelayMode::None && d_u0.relay_target == 0u && d_u0.should_dispatch(),
              "E3: DBPF chunk addressed to host skips guest relay and dispatches locally");
    }

    // 4. Wrong sender / wrong direction / spoofed origin / unknown kind
    {
        uint8_t spoof[8] = {1u, 2u, 1u, 20u}; // from=1 claims origin=2
        auto d_spoof = decide_envelope(true, 0u, 1u, spoof, sizeof spoof, true, false);
        CHECK(d_spoof.valid_header && !d_spoof.origin_ok && d_spoof.relay == RelayMode::None &&
                  !d_spoof.should_dispatch(),
              "E3: host rejects spoofed origin without relaying");

        uint8_t from_self[8] = {1u, 0u, 1u, 20u};
        auto d_h0 = decide_envelope(true, 0u, 0u, from_self, sizeof from_self, true, false);
        CHECK(!d_h0.origin_ok && !d_h0.should_dispatch(), "E3: host rejects from=0");

        uint8_t guest_non_host[8] = {1u, 2u, 1u, 20u};
        auto d_g2 = decide_envelope(false, 1u, 2u, guest_non_host, sizeof guest_non_host, true, false);
        CHECK(!d_g2.origin_ok && !d_g2.should_dispatch(), "E3: guest rejects from != 0");

        // Host-only kind (K_KEPT=12, K_SPICE=80, K_RIVALRY_SET=57) sent by guest rejected
        for (uint8_t hk : {12u, 20u, 32u, 50u, 57u, 63u, 78u, 80u, 86u}) {
            uint8_t p[4] = {hk, 1u, 0u, 0u};
            auto dh = decide_envelope(true, 0u, 1u, p, sizeof p, true, false);
            auto dg = decide_envelope(false, 2u, 0u, p, sizeof p, true, false);
            CHECK(!dh.origin_ok && dh.relay == RelayMode::None, "E3: host rejects guest-sent host-only kind");
            CHECK(!dg.origin_ok && !dg.should_dispatch(), "E3: guest rejects guest-origin host-only kind");
        }

        // Guest-only kind (K_KEPT_DONE=13, K_ASK=56, K_INV=77) with host origin rejected on guest
        for (uint8_t gk : {13u, 21u, 33u, 51u, 56u, 77u, 81u, 85u}) {
            uint8_t p[4] = {gk, 0u, 0u, 0u};
            auto dg = decide_envelope(false, 1u, 0u, p, sizeof p, true, false);
            CHECK(!dg.origin_ok && !dg.should_dispatch(), "E3: guest rejects host-origin guest-only kind");
        }

        // Unknown future kind (150): passes space_origin_ok for forward-compat (validate.h:140) and routes to Extension
        uint8_t unk[4] = {150u, 1u, 0u, 0u};
        auto du = decide_envelope(true, 0u, 1u, unk, sizeof unk, true, false);
        CHECK(du.origin_ok && du.should_dispatch() && du.family == DispatchFamily::Extension,
              "E3: unknown future kind passes forward-compat origin gate and falls through to Extension");
    }

    // 5. Wrong world (guest in solo Space save: own_world::space_other() == true)
    {
        for (uint8_t blocked : {1u, 2u, 3u, 4u, 7u, 8u, 9u, 10u, 30u, 40u, 60u, 80u, 90u, 95u, 96u, 97u, 98u, 99u,
                                100u, 101u, 102u}) {
            uint8_t p[4] = {blocked, 0u, 0u, 0u};
            auto dg = decide_envelope(false, 1u, 0u, p, sizeof p, true, true);
            CHECK(dg.origin_ok && dg.drop_other_save && !dg.should_dispatch(),
                  "E3: guest in other Space save drops world-mutating kind");
        }
        // Gifts (5, 6), Rivals (50, 57), Trade (70, 71, 78), Badges (86) remain allowed on recv in other Space save
        for (uint8_t allowed : {5u, 6u, 50u, 57u, 70u, 71u, 78u, 86u}) {
            uint8_t p[4] = {allowed, 0u, 0u, 0u};
            auto dg = decide_envelope(false, 1u, 0u, p, sizeof p, true, true);
            CHECK(dg.origin_ok && !dg.drop_other_save && dg.should_dispatch(),
                  "E3: guest in other Space save still receives gift/rivalry/trade/badge kind");
        }
        // Host is never filtered by guest_other_save
        uint8_t ph[4] = {4u, 1u, 0u, 0u};
        auto dh = decide_envelope(true, 0u, 1u, ph, sizeof ph, true, true);
        CHECK(dh.should_dispatch() && dh.family == DispatchFamily::World,
              "E3: host is never blocked by guest_other_save");
    }

    // 6. Wire-byte roundtrip & truncated-input checks for every core wire::space_core codec
    {
        auto roundtrip_and_trunc = [](auto& msg_in, auto& msg_out, const char* label) {
            net::Writer w;
            msg_in.write(w);
            net::Reader r(w.data.data(), w.data.size());
            CHECK(msg_out.read(r) && r.left() == 0, label);
            // Every strict prefix of fixed-size payload must fail read() cleanly
            if (w.data.size() > 1) {
                net::Reader rt(w.data.data(), w.data.size() - 1);
                std::decay_t<decltype(msg_out)> bad{};
                CHECK(!bad.read(rt), label);
            }
        };
        wire::space_core::Down dn{1u, 20u}, dn_o{};
        roundtrip_and_trunc(dn, dn_o, "E3: wire::space_core::Down roundtrip + truncation");

        wire::space_core::Raid rd{0x40001234u, 3u}, rd_o{};
        roundtrip_and_trunc(rd, rd_o, "E3: wire::space_core::Raid roundtrip + truncation");

        wire::space_core::Terra tr{0x40001234u, {0.1f, -0.2f, 0.3f}}, tr_o{};
        roundtrip_and_trunc(tr, tr_o, "E3: wire::space_core::Terra roundtrip + truncation");

        wire::space_core::Gift gf{2u, {{0x11u, 0x22u, 0x33u}}, 5}, gf_o{};
        roundtrip_and_trunc(gf, gf_o, "E3: wire::space_core::Gift roundtrip + truncation");

        wire::space_core::Sculpt sc{0x40001234u, 0xAABBCCDDu, {}}, sc_o{};
        sc.xf[0] = 0x42u;
        roundtrip_and_trunc(sc, sc_o, "E3: wire::space_core::Sculpt roundtrip + truncation");

        wire::space_core::Colour cl{0x40001234u, 3u, 1u, 2u}, cl_o{};
        roundtrip_and_trunc(cl, cl_o, "E3: wire::space_core::Colour roundtrip + truncation");

        wire::space_core::AdvMission am{0x101u, 0x202u, 0x303u, 0x404u, 0x505u}, am_o{};
        roundtrip_and_trunc(am, am_o, "E3: wire::space_core::AdvMission roundtrip + truncation");

        wire::space_core::MissionClaim mc{0x111u, 0x222u, 0x333u, 1u}, mc_o{};
        roundtrip_and_trunc(mc, mc_o, "E3: wire::space_core::MissionClaim roundtrip + truncation");

        // Mission with 2 tools: truncated mid-tool list must fail read()
        wire::space_core::Mission ms;
        ms.reward = 5000.f;
        ms.tools.push_back({{1u, 2u, 3u}});
        ms.tools.push_back({{4u, 5u, 6u}});
        net::Writer mw;
        ms.write(mw);
        wire::space_core::Mission ms_o;
        net::Reader mr(mw.data.data(), mw.data.size());
        CHECK(ms_o.read(mr) && ms_o.tools.size() == 2u, "E3: Mission roundtrip");
        net::Reader mrt(mw.data.data(), mw.data.size() - 4u);
        wire::space_core::Mission ms_bad;
        CHECK(!ms_bad.read(mrt), "E3: Mission truncated mid-tools fails read");

        // Duplicate chunk input to AdvDbpfAsm stays idempotent and assembles exactly once
        spacelogic::AdvDbpfAsm dbpf_asm;
        std::vector<uint8_t> blob(1500u, 0x7Eu);
        uint32_t h = spacelogic::AdvDbpfAsm::fnv1a(blob.data(), blob.size());
        std::vector<uint8_t> done;
        CHECK(!dbpf_asm.add_chunk(0x42u, 0x408A0000u, h, 1500u, 0u, blob.data(), 900u, 1.0, done),
              "E3: chunk 0 partial");
        CHECK(!dbpf_asm.add_chunk(0x42u, 0x408A0000u, h, 1500u, 0u, blob.data(), 900u, 1.1, done),
              "E3: duplicate chunk 0 stays partial");
        CHECK(dbpf_asm.add_chunk(0x42u, 0x408A0000u, h, 1500u, 900u, blob.data() + 900u, 600u, 1.2, done) &&
                  done == blob,
              "E3: final chunk completes assembly exactly once");
    }

    // 7. Extension dispatch equivalence (space_ext.cpp single-match range table for kinds 10..94)
    {
        struct ExtSlot {
            const char* name;
            uint8_t lo, hi;
            bool on;
            bool allowed;
            int live_hits = 0;
            int off_hits = 0;
        };
        std::vector<ExtSlot> slots = {
            {"map", 10, 19, true, true},        {"contracts", 20, 29, true, true},
            {"diplomacy", 30, 39, true, true},  {"finale", 40, 49, true, true},
            {"rivalry", 50, 59, true, true},    {"allies", 60, 69, true, false}, // disabled by setting
            {"trade", 70, 79, true, false},     // disabled by setting -> on_message_off (BUG-1838)
            {"planets", 80, 84, false, true},   // init failed (g_on=false) -> neither handler runs
            {"badges", 85, 89, true, true},     {"eco", 90, 94, true, true},
        };
        auto ext_dispatch = [&](uint8_t kind) -> int {
            int matched = 0;
            for (auto& s : slots) {
                if (s.lo && kind >= s.lo && kind <= s.hi) {
                    matched++;
                    if (s.on) {
                        if (s.allowed)
                            s.live_hits++;
                        else
                            s.off_hits++;
                    }
                    break;
                }
            }
            return matched;
        };
        for (uint8_t k : {10u, 20u, 30u, 40u, 50u, 60u, 70u, 80u, 86u, 90u}) {
            uint8_t p[4] = {k, 0u, 0u, 0u};
            auto d = decide_envelope(false, 1u, 0u, p, sizeof p, true, false);
            CHECK(d.family == DispatchFamily::Extension && d.should_dispatch(),
                  "E3: extension kinds route to DispatchFamily::Extension");
            CHECK(ext_dispatch(k) == 1, "E3: extension range matches exactly one feature");
        }
        // Guest-only kind 85 (K_BADGES) routes to Extension when origin is a guest (2), and ext_dispatch returns 0 for unknown 150
        uint8_t g85[4] = {85u, 2u, 0u, 0u};
        auto d85 = decide_envelope(false, 1u, 0u, g85, sizeof g85, true, false);
        CHECK(d85.should_dispatch() && d85.family == DispatchFamily::Extension && ext_dispatch(85u) == 1,
              "E3: guest-only extension kind 85 dispatches once from guest origin");
        CHECK(ext_dispatch(150u) == 0, "E3: unknown future kind 150 matches 0 extension features");
        CHECK(slots[0].live_hits == 1 && slots[5].off_hits == 1 && slots[6].off_hits == 1 &&
                  slots[7].live_hits == 0 && slots[7].off_hits == 0,
              "E3: extension dispatch honors g_on and live vs on_message_off semantics");
        // Verify disjointness across all 10 feature ranges (no second handler owns the same kind)
        for (size_t i = 0; i < slots.size(); ++i)
            for (size_t j = i + 1; j < slots.size(); ++j)
                CHECK(slots[i].hi < slots[j].lo || slots[j].hi < slots[i].lo,
                      "E3: extension feature kind ranges are strictly disjoint");
    }
}

static void test_host_emigration_sync()
{
    using namespace spacerivals;
    HostEmigrationSync sync;
    static unsigned picks = 0, broadcasts = 0;
    static uint32_t epoch = 1;
    auto picker = [](void* data) {
        bool send = false;
        if (static_cast<HostEmigrationSync*>(data)->take(epoch, send)) {
            ++picks;
            broadcasts += send;
        }
    };
    std::vector<std::pair<HostEmigrationSync::Task, void*>> queue;
    auto post = [&](auto task, void* data) { queue.emplace_back(task, data); };
    auto drain = [&] {
        for (auto [task, data] : queue)
            task(data);
        queue.clear();
    };
    sync.request(1, true, epoch, picker, post);
    CHECK(picks == 0, "periodic planet generation must wait until after Present");
    sync.request(2, false, epoch, picker, post);
    CHECK(picks == 0, "EMIG_REQ must not generate planets in the receive callback");
    CHECK(queue.size() == 1, "one task covers both requests");
    drain();
    CHECK(picks == 1 && broadcasts == 1, "coalescing preserves the periodic broadcast");
    sync.request(2, true, epoch, picker, post);
    CHECK(queue.empty(), "sync runs every 2.5 seconds");
    sync.request(2, false, epoch, picker, post);
    CHECK(picks == 1, "standalone guest request also waits");
    drain();
    CHECK(picks == 2 && broadcasts == 1, "guest requests bypass the periodic timer");
    sync.request(3.5, true, epoch, picker, post);
    ++epoch;
    drain();
    CHECK(picks == 2 && broadcasts == 1, "no generation after switching worlds");
    sync.request(6, true, epoch, picker, post);
    sync = {};
    drain();
    CHECK(picks == 2 && broadcasts == 1, "no generation after session reset");
}

int main()
{
    test_host_emigration_sync();
    test_r5_emigration_filtering_and_scoring();
    test_r5_notice_and_store();
    test_r7_homeworld_protection();
    test_npc_influence_and_progress_and_finale();
    test_civ_to_space_liftoff_state_machine();
    test_space_influence_scaling_and_draft_payout();
    test_space_npc_ui_list();
    test_relinquish_clean_and_color_fallback();
    test_r7_hp_floor_and_cinematic_guards();
    test_city_surface_orientation_and_civ_cleanup();
    test_emigration_starter_and_colony_unlock();
    test_wp4_space_fixes();
    test_wave_de_fixes();
    test_bug1815_space_rivals_gameplay();
    test_bug14_pending_host_money();
    test_p2_11_shrink_city_ptrs();
    test_pass2_space_rivals_fixes();
    test_pass3_space_rivals_fixes();
    test_bug2121_space_wallet_load_transitions();
    test_pass4_space_rivals_and_eco_fixes();
    test_pass4_sga13_sga14_adventure_dbpf();
    test_stage_e3_space_dispatch_characterization();
    // BUG-2206 Rivals control: in Space Rivals mode, a peer reaching the Galactic Core records
    // reached_by for Chronicle/status but never creates a shared Together Staff of Life obligation
    // or grants Staff of Life even if the visitor leaves and cargo restoration finishes.
    {
        spacefinale::CoreRewardState st;
        spacefinale::on_partner_core_entry(st, 1, "Rival", 5u, /*is_rivals=*/true, /*solo_other_save=*/false,
                                           /*has_entered_core=*/false, /*has_core_tools=*/false);
        CHECK(!st.pending_gift.active, "BUG-2206 Rivals control: no Together gift recorded in Rivals");
        spacefinale::forget_peer(st, 1);
        spacefinale::RewardTickInput in;
        in.now = 20.0;
        in.world_epoch = 5u;
        in.my_id = 2;
        in.is_rivals = true;
        in.in_space = true;
        in.context = 1;
        std::string from;
        CHECK(!spacefinale::evaluate_reward_tick(st, in, from),
              "BUG-2206 Rivals control: reward_tick never schedules Staff of Life in Rivals");
    }
    printf("space_rivals_tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
