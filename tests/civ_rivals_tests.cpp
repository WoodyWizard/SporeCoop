// ASan + UBSan unit tests for Civilization Rivals portable logic (WP-R5, BUG-1549).
#include <cassert>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>

#include "busy_model.h"
#include "civ_draft_logic.h"
#include "civ_logic.h"
#include "civ_rivals_logic.h"
#include "notify_text.h"
#include "player_store.h"
#include "swap_ledger.h"
#include "lifecycle.h"

using namespace civ_rivals_logic;

static void test_base_distance_selection()
{
    Vec3 host{0, 0, 0};
    std::vector<BaseCandidate> cands = {
        {0x2003, {300, 0, 0}, 1},
        {0x2001, {100, 0, 0}, 1},
        {0x2002, {200, 0, 0}, 1},
        {0x2004, {400, 0, 0}, 0}, // 0 cities: ignored
    };
    assert(select_base_nation(host, cands, rivals::BaseDistance::Near) == 0x2001);
    assert(select_base_nation(host, cands, rivals::BaseDistance::Middle) == 0x2002);
    assert(select_base_nation(host, cands, rivals::BaseDistance::Far) == 0x2003);

    // Already-taken exclusion
    assert(select_base_nation(host, cands, rivals::BaseDistance::Near, {0x2001}) == 0x2002);
    assert(select_base_nation(host, cands, rivals::BaseDistance::Far, {0x2003}) == 0x2002);
    assert(select_base_nation(host, cands, rivals::BaseDistance::Middle, {0x2001, 0x2002, 0x2003}) == 0);

    // Tie breaking by pol_id
    std::vector<BaseCandidate> tied = {
        {0x3002, {100, 0, 0}, 1},
        {0x3001, {100, 0, 0}, 1},
    };
    assert(select_base_nation(host, tied, rivals::BaseDistance::Near) == 0x3001);
    assert(select_base_nation(host, tied, rivals::BaseDistance::Far) == 0x3002);
}

static void test_offline_order_notice()
{
    // After a disconnect the host alone knows that the old capital and spice geysers are protected.
    NationMemory claims;
    Vec3 capital{300, 200, 100};
    claims.remember("former_guest", 0x2282, capital, kCitySpecEconomic);
    assert(claims.is_reserved_offline_capital(0x2282, capital, true));
    assert(geyser_hostile_takeover_blocked(2, -1, false, claims.is_reserved_pol(0x2282)));

    std::array<double, kMaxPlayers> next{};
    const char* key = offline_order_notice(next, 2, 10.0);
    assert(key && std::string(key).find("offline") != std::string::npos);
    assert(!offline_order_notice(next, 2, 10.0)); // remaining vehicles in the same group
    assert(!offline_order_notice(next, 2, 13.99));
    assert(offline_order_notice(next, 0, 11.0)); // host and other guests have separate cooldowns
    assert(offline_order_notice(next, 1, 11.0));
    assert(offline_order_notice(next, 2, 14.0));
    assert(!offline_order_notice(next, 255, 15.0));

    // The guest translates the host's MSG_NOTICE key in its own language.
    net::Writer w;
    w.str8(key);
    net::Reader r(w.data.data(), w.data.size());
    auto received = r.str8();
    assert(r.ok() && received == key);
    for (auto lang : {i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh}) {
        i18n::set_lang(lang);
        std::string text = i18n::tr(received.c_str());
        assert(!text.empty() && text != received);
    }
    i18n::set_lang(i18n::Lang::En);
}

static void test_combat_capture_and_capital_inviolability()
{
    // Neutral/Allied players cannot damage each other
    assert(pvp_damage_gate(0, 1, false, false, 0) == CombatGate::Block);
    assert(pvp_damage_gate(1, 0, false, true, 0) == CombatGate::Block);
    // At War: ordinary vehicle/city damage allowed
    assert(pvp_damage_gate(0, 1, true, false, 0) == CombatGate::Allow);
    // At War: superweapon damage types 0xC and 0xD blocked against ANY capital
    assert(pvp_damage_gate(0, 1, true, true, 0xC) == CombatGate::Block);
    assert(pvp_damage_gate(0, 1, true, true, 0xD) == CombatGate::Block);
    assert(pvp_damage_gate(0xFE, 1, false, true, 0xC) == CombatGate::Block);
    // NPC interactions pass through
    assert(pvp_damage_gate(0, 0xFE, false, false, 0) == CombatGate::Pass);
    assert(pvp_damage_gate(0xFE, 0, false, false, 0) == CombatGate::Pass);

    // City capture / conversion / buy gate
    // Any capital is strictly inviolable even at War or by NPC
    assert(city_capture_blocked(0, 1, true, true) == true);
    assert(city_capture_blocked(1, 0, true, true) == true);
    assert(city_capture_blocked(0xFE, 1, false, true) == true);
    // Ordinary rival city: blocked while Neutral/Allied, allowed at War
    assert(city_capture_blocked(0, 1, false, false) == true);
    assert(city_capture_blocked(0, 1, true, false) == false);
    // NPC ordinary city: always allowed
    assert(city_capture_blocked(0, 0xFF, false, false) == false);
    assert(city_capture_blocked(1, 0xFF, false, false) == false);

    // Superweapon targeting gate against rival capitals
    std::array<PlayerNation, kMaxPlayers> nations{};
    nations[0] = {0, 0x1001, {0, 0, 500}, 4000.0f, true};
    nations[1] = {1, 0x2001, {500, 0, 0}, 3500.0f, true};

    uint8_t prot = 255;
    // Targeted hostile superweapon near rival's capital -> blocked
    assert(superweapon_blocked_by_capital(0, 4, true, {480, 0, 10}, nations, &prot) == true);
    assert(prot == 1);
    assert(superweapon_blocked_by_capital(0, 0, true, {500, 0, 0}, nations, &prot) == true);
    assert(superweapon_blocked_by_capital(0, 1, true, {500, 0, 0}, nations, &prot) == true);
    assert(superweapon_blocked_by_capital(0, 6, true, {500, 0, 0}, nations, &prot) == true);
    assert(superweapon_blocked_by_capital(0, 7, true, {500, 0, 0}, nations, &prot) == true);
    // BUG-1870: 9=Static Bomb (0x01469290) is an offensive disable weapon and MUST be blocked near rival capitals
    prot = 255;
    assert(is_hostile_targeted_superweapon(9) == true);
    assert(superweapon_blocked_by_capital(0, 9, true, {500, 0, 0}, nations, &prot) == true);
    assert(prot == 1);
    assert(superweapon_blocked_by_capital(0, 9, true, {0, 500, 0}, nations, &prot) == false);
    // GD-36: Friendly utility / buff superweapons (3=Healing Aura, 10=Invulnerability, 11=Diplo Dervish) NOT blocked
    assert(superweapon_blocked_by_capital(0, 3, true, {500, 0, 0}, nations, &prot) == false);
    assert(superweapon_blocked_by_capital(0, 10, true, {500, 0, 0}, nations, &prot) == false);
    assert(superweapon_blocked_by_capital(0, 11, true, {500, 0, 0}, nations, &prot) == false);
    // Targeted hostile superweapon far from rival's capital (e.g. on an ordinary NPC city) -> allowed
    assert(superweapon_blocked_by_capital(0, 4, true, {0, 500, 0}, nations, &prot) == false);
    // GD-36: Global superweapons (2=ICBM, 5=Fanatical Uprising, 8=Global Merger) allowed to launch globally
    // (no target or zero vector), while capitals & non-War rivals are protected in capture/convert/damage hooks
    assert(superweapon_blocked_by_capital(0, 2, false, {0, 0, 0}, nations, &prot) == false);
    assert(superweapon_blocked_by_capital(0, 2, true, {0, 0, 0}, nations, &prot) == false);
    assert(superweapon_blocked_by_capital(1, 5, false, {0, 0, 0}, nations, &prot) == false);
    assert(superweapon_blocked_by_capital(0, 8, false, {0, 0, 0}, nations, &prot) == false);
    // Explicitly targeting a rival capital point still reports blocked (preserves sw_test contract)
    assert(superweapon_blocked_by_capital(0, 2, true, {500, 0, 0}, nations, &prot) == true);
    assert(prot == 1);
    // Capital position matcher
    uint8_t cap_owner = 255;
    assert(is_capital_city_pos({505, 2, -3}, nations, &cap_owner) == true && cap_owner == 1);
    assert(is_capital_city_pos({200, 200, 200}, nations, &cap_owner) == false);
}

static void test_influence_editor_load()
{
    rivals::Influence inf;
    float native = 500, domestic = 0, expansion = 0;
    auto buy = [&](bool playable) {
        int32_t price = inf.buy_cost(1);
        if (charge_civ_influence(playable, 1, price, [&](uint8_t pid, float cost) {
                assert(playable && pid == 1);
                return deduct_direct_wealth(native, domestic, expansion, cost);
            }))
            assert(inf.buy(1, price));
    };
    buy(false); // Host in editor. The guest's cached wealth covers the full price.
    // kLoad restores the native balance, and the Influence ledger survives.
    assert(inf.balance[1] == 0 && inf.buys[1] == 0 && native == 500);
    buy(true); // Back in Civ.
    assert(inf.balance[1] == 25 && inf.buys[1] == 1 && native == 0);
    buy(true); // Native debit failed.
    assert(inf.balance[1] == 25 && inf.buys[1] == 1 && native == 0);
}

static void test_npc_relations_and_influence()
{
    NpcRelationTable tbl;
    tbl.ensure_npc(0x3001, 1.0f);
    tbl.ensure_npc(0x3002, 4.0f);
    assert(tbl.has_npc(0x3001));
    assert(std::fabs(tbl.get(0x3001, 0) - 1.0f) < 1e-4f);
    assert(std::fabs(tbl.get(0x3001, 1) - 1.0f) < 1e-4f);
    assert(tbl.allied_count(0) == 1);
    assert(tbl.allied_count(1) == 1);

    // TurnAgainst affects only rival (player 1), leaving player 0 unchanged
    float nv = 0.0f;
    assert(tbl.apply_turn_against(0x3002, 1, kNpcRelStep, &nv));
    assert(std::fabs(nv - 1.5f) < 1e-4f);
    assert(std::fabs(tbl.get(0x3002, 0) - 4.0f) < 1e-4f);
    assert(tbl.allied_count(0) == 1);
    assert(tbl.allied_count(1) == 0);

    // SmoothOver raises actor (player 1) back up
    assert(tbl.apply_smooth_over(0x3002, 1, kNpcRelStep, &nv));
    assert(std::fabs(nv - 4.0f) < 1e-4f);
    assert(tbl.allied_count(1) == 1);

    // Clamping at [-10, +10]
    for (int i = 0; i < 10; i++)
        tbl.apply_turn_against(0x3001, 1);
    assert(std::fabs(tbl.get(0x3001, 1) - (-10.0f)) < 1e-4f);
    assert(rel_category(tbl.get(0x3001, 1)) == 0);

    // Unknown NPC rejected
    assert(!tbl.apply_turn_against(0x9999, 1));
    assert(!tbl.apply_smooth_over(0x9999, 0));

    // Influence buy cost scaling
    assert(std::fabs(influence_buy_civ_cost(50) - 500.0f) < 1e-4f);
    assert(std::fabs(influence_buy_civ_cost(75) - 750.0f) < 1e-4f);
}

static void test_gifts_and_stage_win()
{
    // BUG-1929: Slot 2 leaves with inbound and outbound gifts pending.
    std::array<PlayerNation, kMaxPlayers> nations{};
    nations[1].assigned = true;
    nations[1].wealth = 500.f;
    std::vector<AwayGift> gifts{{1, {2, GiftKind::Money, 100.f}}, {1, {3, GiftKind::Spice, 100.f}}};
    std::vector<AwayDiploGift> diplo{{1, {2, 200.f}}, {2, {1, 100.f}}};
    cancel_away_gifts(gifts, diplo, nations, 2);
    assert(gifts.size() == 1 && gifts[0].g.target_pid == 3 && diplo.empty());
    assert(nations[1].wealth == 800.f);
    cancel_away_gifts(gifts, diplo, nations, 2);
    assert(nations[1].wealth == 800.f);
    // BUG-1958: full credit or no debit, including after an editor queues a gift.
    assert(gift_credit_fits(999499.0f, 500.0f));
    assert(!gift_credit_fits(999499.0625f, 500.0f));
    assert(!gift_credit_fits(999999.0f, 100.0f));
    assert(!gift_credit_fits(1000000.0f, 100.0f));
    assert(!gift_credit_fits(std::nanf(""), 100.0f));
    assert(!gift_credit_fits(100.0f, std::nanf("")));
    assert(!gift_credit_fits(-1.0f, 500.0f));
    assert(can_send_gift(0, 1, true, GiftKind::Money, 500.0f, 1000.0f) == true);
    assert(can_send_gift(0, 1, true, GiftKind::Spice, 250.0f, 1000.0f) == true);
    assert(can_send_gift(0, 1, false, GiftKind::Money, 500.0f, 1000.0f) == false); // not allied
    assert(can_send_gift(0, 1, true, GiftKind::Money, 1500.0f, 1000.0f) == false); // insufficient funds
    assert(can_send_gift(0, 0, true, GiftKind::Money, 100.0f, 1000.0f) == false);  // self
    assert(can_send_gift(0, 1, true, GiftKind::Money, -50.0f, 1000.0f) == false);  // negative

    // Stage win: 2 contestable NPC cities -> need > 1 (i.e. 2)
    CityCounts c{};
    c.present[0] = c.present[1] = true;
    c.total_cities[0] = 2;
    c.non_cap_cities[0] = 1;
    c.total_cities[1] = 1;
    c.non_cap_cities[1] = 0;
    c.free_npc_cities = 1;
    c.total_contestable = 2;
    auto e1 = evaluate_stage_win(c);
    assert(!e1.has_winner); // 1/2 = 50%, not >50%

    // Host captures 2nd NPC city -> 2/2 > 50% -> host wins
    c.total_cities[0] = 3;
    c.non_cap_cities[0] = 2;
    c.free_npc_cities = 0;
    auto e2 = evaluate_stage_win(c);
    assert(e2.has_winner && e2.winner == 0 && e2.qualified[0]);

    // Tie when no free NPC cities remain (1 each of 2) -> higher wealth wins
    CityCounts c3{};
    c3.present[0] = c3.present[1] = true;
    c3.total_cities[0] = 2;
    c3.non_cap_cities[0] = 1;
    c3.wealth[0] = 2000.0f;
    c3.total_cities[1] = 2;
    c3.non_cap_cities[1] = 1;
    c3.wealth[1] = 5000.0f;
    c3.free_npc_cities = 0;
    c3.total_contestable = 2;
    auto e3 = evaluate_stage_win(c3);
    assert(e3.has_winner && e3.winner == 1 && e3.all_npc_taken);

    // 4 contestable NPC cities -> need 3
    assert(cities_needed_to_win(4) == 3);
    assert(cities_needed_to_win(5) == 3);
    assert(cities_needed_to_win(6) == 4);
}

static void test_host_draft_dispatch()
{
    static std::vector<unsigned> events;
    HostDraftQueue host{[](const HostDraftPick& p) { events.push_back(p.item_id); return true; },
                        [] { events.push_back(0); return true; }};
    host.receive({1, 12, "vehicle"});
    host.receive({2, 13, "building"});
    host.forget(2);
    host.tick(true, true);
    assert(events.empty());
    host.drain();
    assert(events == std::vector<unsigned>{12});
    host.clear();
    assert(host.pending.empty() && !host.shown);

    events.clear();
    host.receive({1, 17, "vehicle"});
    host.tick(true, false);
    assert(events.empty() && !host.shown);
    host.drain();
    assert(events == std::vector<unsigned>({17, 0}) && host.shown);
    host.tick(true, false);
    assert(!host.needs_drain()); // one advance UI
    host.clear();
    host.tick(true, false);
    assert(host.needs_drain());
    host.tick(true, true);
    assert(!host.needs_drain()); // a new draft took priority before the callback
}

static void test_draft_admission_and_advance()
{
    constexpr uint32_t land = 0x7D433FADu, air = 0x441CD3E6u;
    static unsigned failures = 0, warnings = 0, shows = 0;
    static bool ui_ready = false;
    HostDraftQueue q{[](const HostDraftPick&) { ++failures; return false; },
                     [] { if (ui_ready) ++shows; return ui_ready; },
                     [](const HostDraftPick& p) { assert(p.item_id == land); ++warnings; }};
    q.snapshot(2, "winner", [](uint32_t) { return dbpf::Key{70, 71, 72}; });
    std::array<PlayerNation, kMaxPlayers> nations{};
    bool live = true, unlocked = false;
    auto can = [&](uint8_t actor, uint32_t id, bool away = false) {
        return q.can_pick(actor, id, nations, away,
                          [&](uint8_t pid) { assert(!away && pid == 1); return live ? &nations[pid] : nullptr; },
                          [&](PlayerNation*) { return unlocked; });
    };
    assert(!can(255, land) && !can(1, land) && !can(1, land, true));
    nations[1] = {1, 0x1001, {}, 0, true};
    live = false;
    assert(!can(1, land) && can(1, land, true));
    live = true;
    assert(can(1, land) && !can(1, air) && !can(1, air, true));
    unlocked = true;
    assert(can(1, air));
    // Re-locking Air after a purchase must save the original, even a zero culture slot.
    const AppliedDesign rec{{0, 0, 0}, {70, 71, 72}};
    const uint32_t other[3] = {70, 71, 73};
    assert((air_restore_key(rec.applied, &rec) == std::array<uint32_t, 3>{}));
    assert((air_restore_key(other, &rec) == std::array<uint32_t, 3>{70, 71, 73}));

    q.receive({1, land, "vehicle", "buyer", 0x1001});
    q.tick(true, false);
    for (unsigned i = 0; i < HostDraftQueue::kMaxAttempts; ++i)
        q.drain();
    assert(failures == HostDraftQueue::kMaxAttempts && warnings == 1 && q.pending.empty());
    assert(!shows && !q.shown && q.needs_drain()); // GameCiv_Get still null
    ui_ready = true;
    q.drain();
    q.tick(true, false);
    assert(shows == 1 && q.shown && !q.needs_drain());
}

static void test_paid_air_relocks()
{
    constexpr uint32_t air = 0x441CD3E6u;
    static bool unlocked = true;
    static uint32_t host_key = 0, guest_key = 0;
    HostDraftQueue host{[](const HostDraftPick&) {
        if (unlocked)
            host_key = 70;
        return unlocked;
    }, [] { return true; }};
    host.snapshot(2, "winner", [](uint32_t) { return dbpf::Key{70, 71, 72}; });
    std::array<PlayerNation, kMaxPlayers> nations{};
    nations[1] = {1, 0x1001, {}, 0, true};
    assert(host.can_pick(1, air, nations, false, [&](uint8_t pid) { return &nations[pid]; },
                         [](PlayerNation*) { return unlocked; }));
    host.receive({1, air, "vehicle", "buyer", 0x1001});
    unlocked = false; // Lost the fourth city after payment, before the outside-frame callback.
    host.tick(true, false);
    for (unsigned i = 0; i <= HostDraftQueue::kMaxAttempts; ++i)
        host.drain([](const HostDraftPick&) { return !unlocked; });
    assert(!host_key && host.shown && host.pending.size() == 1 && !host.pending.front().attempts);
    unlocked = true;
    host.drain([](const HostDraftPick&) { return !unlocked; });
    assert(host_key == 70 && host.pending.empty());

    GuestDraftQueue guest([](const DraftApplyMsg& m, uint8_t) {
        if (unlocked)
            guest_key = m.key[0];
        return unlocked;
    });
    guest.receive({1, air, {host_key, 71, 72}, 2}, 0);
    unlocked = false; // The guest city list can lag behind the host's.
    for (int i = 0; i <= 80; ++i) {
        assert(guest.schedule(4));
        guest.drain(i * 0.25, 4, true, [](uint8_t) { return !unlocked; });
    }
    assert(!guest_key && guest.schedule(4));
    unlocked = true;
    guest.drain(21, 4, true, [](uint8_t) { return !unlocked; });
    assert(guest_key == 70 && guest.empty());
}

static void test_draft_save_slots()
{
    using Slot = std::array<uint32_t, 3>;
    AppliedDesign rec{{0, 0, 0}, {70, 71, 72}};
    const Slot paid{70, 71, 72};
    Slot slot{};
    rec.save_slot(true, slot.data(), 0x1001, true);
    rec.save_slot(false, slot.data(), 0x1001, true);
    assert(slot == Slot{}); // The fourth city was lost and Air was already cleared.
    rec.save_slot(true, slot.data(), 0x1001, false);
    rec.save_slot(false, slot.data(), 0x1001, false);
    assert(slot == Slot{}); // An untouched zero slot is not proof of a save swap.
    slot = paid;
    rec.save_slot(true, slot.data(), 0x1001, false);
    assert(slot == Slot{});
    rec.save_slot(false, slot.data(), 0x1001, true);
    assert(slot == Slot{}); // Recheck the unlock on save end.
    slot = paid;
    rec.save_slot(true, slot.data(), 0x1001, false);
    rec.save_slot(false, slot.data(), 0x1001, false);
    assert(slot == paid);
    rec.save_slot(true, slot.data(), 0x1001, false);
    slot[2] = 1;
    rec.save_slot(false, slot.data(), 0x1001, false);
    assert((slot == Slot{0, 0, 1}));
    slot = paid;
    rec.save_slot(true, slot.data(), 0x1001, false);
    rec.save_slot(false, slot.data(), 0x1002, false);
    assert(slot == Slot{} && !rec.stripped_pol);

    AppliedDesign npc{{11, 12, 13}, {}};
    slot = {};
    npc.save_slot(true, slot.data(), 0x1001, true);
    assert((slot == Slot{11, 12, 13})); // Only the original NPC key goes to disk.
    npc.save_slot(false, slot.data(), 0x1001, true);
    assert(slot == Slot{});
    slot = {11, 12, 13};
    npc.save_slot(true, slot.data(), 0x1001, true);
    npc.save_slot(false, slot.data(), 0x1001, true);
    assert((slot == Slot{11, 12, 13})); // No inverse swap when the slot already held the NPC key.
}

static void test_draft_buyer_rejoins()
{
    static unsigned delivered = 0;
    HostDraftQueue q{[](const HostDraftPick& p) {
        assert(p.actor == 3 && p.pol_id == 0x1001 && p.buyer == "buyer");
        ++delivered;
        return true;
    }, [] { return true; }};
    q.receive({1, 0x7D433FADu, "vehicle", "buyer", 0x1001});
    assert(!design_playable(true, false, false, true)); // planner still open
    q.forget(1);
    q.reclaim(1, "replacement", 0x1001);
    q.reclaim(3, "buyer", 0x1002);
    q.tick(true, false);
    q.drain();
    assert(!delivered && q.shown && !q.needs_drain() && q.pending.size() == 1);
    q.reclaim(3, "buyer", 0x1001);
    assert(q.needs_drain());
    q.drain();
    assert(delivered == 1 && q.pending.empty());
}

static void test_applied_draft_reclaim()
{
    using dbpf::Key;
    constexpr uint32_t did = 0x7D433FADu, pol = 0x1001;
    static const Key paid{70, 71, 72}, original{60, 61, 62};
    static uint32_t applied = 0;
    static Key culture = original;
    static DraftWork work{{[](const HostDraftPick& pick) {
        return work.apply(pick.actor, pick.item_id, work.host.offered.at(pick.item_id), applied,
                          [](Key key) { culture = key; return true; });
    }, nullptr}, GuestDraftQueue(nullptr)};
    work.host.snapshot(2, "winner", [](uint32_t id) { return id == did ? paid : Key{}; });
    work.host.receive({1, did, "vehicle", "buyer", pol});
    work.host.drain();
    assert(culture == paid && applied == 1);
    work.forget(1, "buyer", pol);
    culture = original; // The disconnected nation reverts to its native culture.
    assert(work.preferred(1, did, original) == original);
    work.host.reclaim(1, "replacement", pol);
    work.host.reclaim(3, "buyer", pol + 1);
    work.host.drain();
    assert(culture == original && applied == 1);
    work.host.reclaim(3, "buyer", pol);
    work.host.drain();
    assert(culture == paid && applied == 2 && work.preferred(3, did, original) == paid);
    work.forget(3, "buyer", 0); // Guests clear the slot and leave replay to the host.
    assert(work.host.pending.empty() && work.preferred(3, did, original) == original);
    work.clear();
    assert(!work.held());
}

static void test_paid_land_rejoin_through_menu()
{
    constexpr uint32_t land = 0x7D433FADu, pol = 0x1001;
    static const dbpf::Key paid{70, 71, 72};
    static dbpf::Key visible;
    static unsigned applications = 0, receipts = 0;
    static DraftApplyMsg receipt;
    static bool ready = false;
    static DraftWork client{{nullptr, nullptr}, GuestDraftQueue([](const DraftApplyMsg& msg, uint8_t) {
        assert(msg.target_pid == 3 && msg.design_id == land);
        if (!ready)
            return false;
        visible = {msg.key[0], msg.key[1], msg.key[2]};
        ++applications;
        return true;
    }, nullptr, [](const DraftApplyMsg& msg) {
        receipt = msg;
        ++receipts;
    })};
    static uint32_t paid_picks = 0;
    static DraftWork server{{[](const HostDraftPick& pick) {
        assert(pick.actor == 3 && pick.buyer == "buyer" && pick.pol_id == pol);
        DraftApplyMsg msg{pick.actor, pick.item_id, {70, 71, 72}, 2};
        server.host.sent(msg, false);
        client.guest.receive(msg, 0, 3);
        return true;
    }, nullptr}, GuestDraftQueue(nullptr)};
    server.host.snapshot(2, "winner", [](uint32_t id) { return id == land ? paid : dbpf::Key{}; });
    assert(server.apply(1, land, paid, paid_picks, [](dbpf::Key) { return true; }));
    server.forget(1, "buyer", pol);
    server.host.reclaim(3, "buyer", pol);
    server.host.drain(); // The host restored the nation and sent SK_DRAFT_APPLY to the menu.
    assert(!client.guest.empty() && server.host.pending.empty());
    const bool in_civ_session = false;
    if (!client.keep_on_change(in_civ_session, false, true, {}))
        client.clear();
    assert(client.suspended && client.guest.schedule(2));
    client.guest.drain(1, 2, !client.suspended);
    assert(!applications && !receipts);
    assert(client.keep_campaign(false, true, "game0/a.spo") && !client.suspended);
    unsigned retries = 0;
    auto retry = [&](bool here) {
        server.host.retry([&](uint8_t pid) { return here && pid == 3; }, [&](const DraftApplyMsg& msg) {
            ++retries;
            client.guest.receive(msg, 0, 3);
            return true;
        });
    };
    retry(false);
    retry(true);
    retry(true);
    assert(retries == 1 && client.guest.size() == 1);
    for (int i = 0; i < 100; ++i) {
        assert(client.guest.schedule(2));
        client.guest.drain(2 + i * 0.25, 2, true);
    }
    assert(!receipts && !applications && client.guest.schedule(2));
    ready = true;
    client.guest.drain(30, 2, true);
    assert(visible == paid && applications == 1 && paid_picks == 1 && client.guest.empty());
    assert(receipts == 1);
    server.host.confirm(1, receipt); // impostor
    auto stale = receipt;
    ++stale.key[2];
    server.host.confirm(3, stale);
    retry(false);
    retry(true); // first valid ACK was lost
    assert(retries == 2 && receipts == 2 && applications == 1 && client.guest.empty());
    server.host.confirm(3, receipt);
    retry(true);
    assert(retries == 2 && server.host.deliveries.begin()->second.entry == HostDraftQueue::Entry::Confirmed);
    retry(false);
    retry(true); // Client retained the native key. It re-ACKs without a second application.
    assert(retries == 3 && receipts == 3 && applications == 1 && client.guest.empty());
    assert(!client.keep_campaign(false, true, "game1/a.spo"));
    client.clear();
    assert(!client.held());
}

static void test_paid_land_ack_menu_reload()
{
    constexpr uint32_t land = 0x7D433FADu;
    const dbpf::Key paid{70, 71, 72}, original{10, 11, 12};
    static uint32_t applications = 0, receipts = 0;
    static DraftApplyMsg ack;
    static dbpf::Key visible;
    static DraftWork client{{nullptr, nullptr}, GuestDraftQueue([](const DraftApplyMsg& msg, uint8_t) {
        return client.apply(msg.target_pid, msg.design_id, {msg.key[0], msg.key[1], msg.key[2]},
                            applications, [](dbpf::Key key) { visible = key; return true; });
    }, nullptr, [](const DraftApplyMsg& msg) { ack = msg; ++receipts; })};
    DraftWork server{{nullptr, nullptr}, GuestDraftQueue(nullptr)};
    server.campaign = client.campaign = "game0/a.spo";
    uint32_t purchases = 0;
    assert(server.apply(1, land, paid, purchases, [](dbpf::Key) { return true; }));
    const DraftApplyMsg offer{1, land, {70, 71, 72}, 2};
    server.host.sent(offer, true);
    client.guest.receive(offer, 2, 1);
    assert(client.guest.schedule(7));
    client.guest.drain(10, 7, true);
    assert(visible == paid && applications == 1 && receipts == 1);
    server.host.confirm(1, ack);
    unsigned replays = 0;
    auto tick = [&](bool here) {
        server.host.retry([&](uint8_t id) { return here && id == 1; }, [&](const DraftApplyMsg& msg) {
            ++replays;
            client.guest.receive(msg, 2, 1);
            return true;
        });
    };
    tick(true);
    assert(!replays);

    // Exit to the menu in the same connection. Five seconds later the shared save has the original key.
    assert(!client.keep_on_change(true, false, false, {}));
    client.clear();
    tick(false);
    server.host.confirm(1, ack); // A delayed duplicate from the old world cannot suppress the replay.
    AppliedDesign design{{10, 11, 12}, {70, 71, 72}};
    uint32_t slot[] = {70, 71, 72};
    design.save_slot(true, slot, 0x1001, false);
    visible = {slot[0], slot[1], slot[2]};
    design.save_slot(false, slot, 0x1001, false);
    assert(visible == original && client.preferred(1, land, original) == original);
    client.campaign = server.campaign;
    tick(true);
    tick(true);
    assert(replays == 1 && client.guest.schedule(8));
    client.guest.drain(15, 8, true);
    assert(visible == paid && client.preferred(1, land, original) == paid && applications == 2 && receipts == 2);
    server.host.confirm(1, ack);
    tick(true);
    assert(replays == 1 && purchases == 1);
    // Explicit new share between host ticks, with the same campaign key on return.
    server.host.leave_world(1);
    assert(client.keep_campaign(true, false, {}) && !client.guest.receipts());
    assert(client.keep_campaign(false, true, server.campaign));
    visible = original;
    tick(true);
    assert(replays == 2 && client.guest.schedule(9));
    client.guest.drain(20, 9, true);
    assert(visible == paid && receipts == 3 && purchases == 1);
    server.clear();
    tick(false);
    tick(true);
    assert(replays == 2);
}

static void test_draft_visible_models()
{
    using dbpf::Key;
    DraftWork work{{nullptr, nullptr}, GuestDraftQueue(nullptr)};
    uint32_t count = 0;
    for (uint32_t did : {0x7D433FADu, 0x4E3F7777u}) {
        const Key line{1, 2, 3}, paid{2, 2, 3};
        Key visible = line;
        auto sweep = [&] { visible = work.preferred(1, did, line); };
        assert(work.apply(1, did, paid, count, [&](Key key) {
            visible = key; // Civ_SetDesign re-models this object and invokes the sweep synchronously.
            sweep();
            return visible == paid;
        }));
        sweep(); // 250 ms later
        assert(visible == paid);
        assert(!work.apply(1, did, {4, 5, 6}, count, [](Key) { return false; }));
        sweep();
        assert(visible == paid);
    }
    assert(count == 2);
}

static void test_paid_draft_and_regular_sync()
{
    using dbpf::Key;
    static bool ready = false;
    static unsigned applied = 0, shown = 0;
    static Key stored;
    static DraftWork work{
        {[](const HostDraftPick& p) {
             return work.apply(p.actor, p.item_id, work.host.offered.at(p.item_id), applied,
                               [](Key key) {
                                   if (ready)
                                       stored = key;
                                   return ready;
                               });
         },
         [] { ++shown; return true; }},
        GuestDraftQueue([](const DraftApplyMsg&, uint8_t) { return false; })};
    SESSION_STATE("civ_rivals.drafts", nullptr, [] { work.clear(); }, [] { return work.held(); });
    WORLD_STATE("civ_rivals.draft_callbacks", nullptr,
                [] { work.cancel_callbacks(); }, [] { return work.callbacks(); });
    const auto cold = lifecycle::fingerprint().hash;
    constexpr uint32_t did = 0x7D433FADu;
    const Key paid{70, 71, 72}, own{70, 81, 82};
    assert(work.host.snapshot(2, "winner", [](uint32_t) { return Key{}; }).empty());
    Key winner = paid;
    auto items = work.host.snapshot(2, "winner", [&](uint32_t id) { return id == did ? winner : Key{}; });
    assert(items.size() == 1 && items.front().id == did);
    assert(work.host.source("winner") == 2);
    work.host.receive({1, did, "vehicle"});
    winner = {};
    work.forget(2); // nation restored before the paid pick drains
    assert(work.host.source("new occupant") == 0);
    work.host.tick(true, false);
    work.host.drain();
    assert(!shown && !applied && work.host.needs_drain());
    ready = true;
    work.host.drain();
    assert(shown == 1 && applied == 1 && stored == paid && !work.host.needs_drain());
    assert(work.preferred(1, did, own) == paid && work.preferred(0, did, own) == own);

    // The queued sweep resolves the current key at drain time, never inline.
    static DraftWork::Task task;
    static void* ticket;
    static unsigned posted = 0;
    auto post = [](DraftWork::Task fn, void* arg) { task = fn; ticket = arg; ++posted; };
    auto run = [](void* arg) {
        if (work.begin_sync(uintptr_t(arg), 9, true))
            stored = work.preferred(1, did, {70, 81, 82});
    };
    stored = {};
    work.schedule_sync(9, post, run);
    work.schedule_sync(9, post, run);
    assert(posted == 1 && stored == Key{});
    task(ticket);
    assert(stored == paid);
    work.forget(1);
    assert(work.preferred(1, did, own) == own);

    static std::string owner = "winner";
    GuestDraftQueue late([](const DraftApplyMsg& m, uint8_t source) {
        assert(m.winner_pid == 2 && m.key[0] == 70 && source == 0);
        return true;
    }, [](uint8_t) { return owner; });
    late.receive({1, did, {70, 71, 72}, 2}, 0);
    owner = "new occupant";
    assert(late.schedule(9));
    late.drain(1, 9, true);
    assert(late.empty());

    work.host.receive({1, did, "vehicle", "buyer", 0x1001});
    work.guest.receive({1, did, {70, 71, 72}, 2}, 0);
    assert(work.guest.schedule(9));
    work.away_queued = true;
    work.specialties[{1, 2}] = 123;
    work.schedule_sync(9, post, run);
    auto stale = ticket;
    assert(lifecycle::fingerprint().hash != cold);
    // Vehicle editor -> kLoad -> same Civ slot. Both world events cancel callbacks only.
    work.campaign = "game0/a.spo";
    assert(work.keep_campaign(true, false, {}));
    lifecycle::reset(lifecycle::kWorld, true);
    assert(work.suspended && !work.callbacks() && lifecycle::residual(lifecycle::kWorld).empty());
    assert(work.keep_campaign(false, true, {}) && work.suspended); // wait for identity
    assert(work.keep_campaign(false, true, "game0/a.spo") && !work.suspended);
    lifecycle::reset(lifecycle::kWorld, true);
    assert(work.host.pending.size() == 1 && work.host.offered.at(did) == paid && !work.guest.empty());
    work.schedule_sync(10, post, run);
    task(stale);
    assert(work.sync_queued && work.guest.schedule(10)); // stale callbacks cannot claim new work
    work.host.drain();
    assert(work.host.pending.empty() && applied == 2 && stored == paid);
    assert(work.keep_campaign(true, false, {}));
    assert(!work.keep_campaign(false, true, "game1/a.spo")); // same planet, different slot
    assert(!work.keep_campaign(false, false, {})); // load -> menu
    lifecycle::reset(lifecycle::kSession, true);
    assert(lifecycle::fingerprint().hash == cold && !work.held());
    work.schedule_sync(9, post, run);
    task(stale);
    assert(work.sync_queued && stored == paid); // a prior session cannot consume the new task
    assert(!work.begin_sync(uintptr_t(ticket), 10, true));
    work.schedule_sync(9, post, run);
    lifecycle::reset(lifecycle::kWorld, true);
    assert(!work.held() && lifecycle::fingerprint().hash == cold);
}

static void test_first_draft_inside_editor()
{
    static dbpf::Key visible;
    DraftWork work{{nullptr, nullptr}, GuestDraftQueue([](const DraftApplyMsg& msg, uint8_t winner) {
        assert(msg.target_pid == 1 && winner == 2);
        visible = {msg.key[0], msg.key[1], msg.key[2]};
        return true;
    })};
    work.campaign = "game0/a.spo";
    work.sync_queued = true;
    assert(!work.obligations());
    auto change = [&](bool load, const std::string& slot) {
        if (work.keep_campaign(load, !load, slot))
            work.cancel_callbacks();
        else
            work.clear();
    };
    change(true, {}); // kLoad closes Civ before the first SK_DRAFT_APPLY arrives.
    assert(!work.callbacks());
    work.guest.receive({1, 0x7D433FADu, {70, 71, 72}, 2}, 0);
    change(false, "game0/a.spo");
    assert(work.guest.schedule(2));
    work.guest.drain(1, 2, !work.suspended);
    assert((visible == dbpf::Key{70, 71, 72}) && work.guest.empty());

    change(true, {});
    work.guest.receive({1, 0x7D433FADu, {80, 81, 82}, 2}, 0);
    change(false, "game1/a.spo");
    assert(!work.held());
}

static void test_guest_draft_resolution()
{
    using dbpf::Key;
    DraftApplyMsg m{1, 0x7D433FADu, {7, 8, 9}, 2};
    const Key line{10, 8, 9}, host{11, 8, 9}, replacement{12, 8, 9};
    bool waiting = true;
    auto resolve = [&](uint8_t winner, Key model) {
        return resolve_draft_model(
            m, winner,
            [&](uint8_t win, uint32_t did) {
                assert(win == 2 && did == m.design_id);
                return line;
            },
            [&](Key raw, bool* wait) {
                assert(raw.instance == 7);
                *wait = waiting;
                return host;
            },
            [](Key key) { return key.instance != 0; },
            [&](Key key) {
                assert(key == host);
                return model;
            });
    };
    assert(resolve(2, line) == Key{}); // the winner edited after the offer, wait for the old design
    assert(resolve(0, host) == Key{}); // wait for the host copy even if the raw key is known
    waiting = false;
    assert(resolve(0, replacement) == replacement);
    assert(resolve(2, host) == host); // use the snapshot's local mapping even if the new line is known
    assert(resolve_draft_model(m, 2, [](uint8_t, uint32_t) { return Key{7, 8, 9}; },
                               [](Key, bool*) { assert(false); return Key{}; },
                               [](Key) { return true; }, [](Key k) { return k; }) == (Key{7, 8, 9}));
    assert(resolve(2, {}) == Key{}); // a known design can still contain unusable parts
    assert(resolve(0, {}) == Key{}); // never send a rejected host design to the engine

    static bool ready = false;
    static std::vector<uint8_t> applied;
    GuestDraftQueue q([](const DraftApplyMsg&, uint8_t winner) {
        if (ready)
            applied.push_back(winner);
        return ready;
    });
    q.receive(m, 0);
    m.target_pid = 2;
    q.receive(m, 0);
    q.forget(2);
    m.winner_pid = 255;
    q.receive(m, 3);
    assert(q.schedule(11));
    q.drain(2, 11, true);
    assert(!q.empty() && applied.empty());
    ready = true;
    assert(q.schedule(11));
    q.drain(3, 11, true);
    assert(q.empty() && applied == std::vector<uint8_t>({2, 3}));
    ready = false;
    q.receive(m, 1);
    assert(!design_playable(false, false, false, false)); // editor
    assert(!design_playable(true, true, false, false)); // saving
    assert(!design_playable(true, false, true, false)); // departing
    assert(!design_playable(true, false, false, true)); // planner
    assert(q.schedule(11));
    q.drain(4, 11, false);
    assert(q.schedule(11));
    q.drain(25, 11, true); // first playable retry, still waiting for the package
    assert(!q.empty() && applied.size() == 2);
    ready = true;
    assert(q.schedule(11));
    q.drain(26, 11, design_playable(true, false, false, false));
    assert(q.empty() && applied == std::vector<uint8_t>({2, 3, 1}));

    // A ready asset still needs DBPF checks and native model changes outside Present.
    q.receive(m, 4);
    assert(applied.size() == 3 && !q.empty());
    assert(q.schedule(10) && !q.schedule(10));
    q.drain(26, 11, true); // stale callback
    assert(q.schedule(11));
    q.drain(26, 11, false); // saving
    assert(applied.size() == 3 && !q.empty());
    assert(q.schedule(11));
    q.drain(26, 11, true);
    assert(q.empty() && applied.back() == 4 && applied.size() == 4);
    q.receive(m, 4);
    assert(q.schedule(11));
    q.clear(); // session ended before the outside-frame callback
    q.drain(27, 11, true);
    assert(applied.size() == 4);
    ready = false;
    q.receive(m, 1);
    for (int i = 0; i <= 80; ++i) {
        assert(q.schedule(11));
        q.drain(30 + i * 0.25, 11, true);
    }
    assert(q.empty() && applied.size() == 4); // 20 seconds of unsuccessful playable retries
}

static void test_draft_and_wire_codecs()
{
    auto items = build_civ_draft_items({0x7D433FADu, 0x4E3F7777u});
    assert(items.size() == 2);
    assert(items[0].id == 0x7D433FADu && items[0].kind == 1);
    assert(items[1].id == 0x4E3F7777u && items[1].kind == 2);
    auto fb = build_civ_draft_items({});
    assert(fb.size() >= 4);

    // SK_ASSIGN roundtrip
    std::array<PlayerNation, kMaxPlayers> a{}, b{};
    a[0] = {0, 0x1001, {10, 20, 30}, 4500.0f, true};
    a[1] = {1, 0x2002, {-50, 60, 70}, 3200.0f, true};
    net::Writer w1;
    write_assign(w1, a);
    net::Reader r1(w1.data.data(), w1.data.size());
    assert(read_assign(r1, b));
    assert(b[0].assigned && b[0].pol_id == 0x1001 && std::fabs(b[0].wealth - 4500.0f) < 1e-3f);
    assert(b[1].assigned && b[1].pol_id == 0x2002 && std::fabs(b[1].cap_pos.x - (-50.0f)) < 1e-3f);
    assert(!b[2].assigned);

    // SK_NPC_RELS roundtrip
    NpcRelationTable tbl;
    tbl.ensure_npc(0x3001, 2.5f);
    tbl.set(0x3001, 1, -4.0f);
    net::Writer w2;
    write_npc_rels(w2, 1, tbl);
    net::Reader r2(w2.data.data(), w2.data.size());
    uint8_t tpid = 255;
    std::vector<std::pair<uint32_t, float>> rows;
    assert(read_npc_rels(r2, tpid, rows));
    assert(tpid == 1 && rows.size() == 1 && rows[0].first == 0x3001 && std::fabs(rows[0].second - (-4.0f)) < 1e-3f);

    // SK_GIFT roundtrip + malformed rejection
    net::Writer w3;
    write_gift(w3, {1, GiftKind::Spice, 750.0f});
    net::Reader r3(w3.data.data(), w3.data.size());
    GiftMsg gm;
    assert(read_gift(r3, gm) && gm.target_pid == 1 && gm.kind == GiftKind::Spice && std::fabs(gm.amount - 750.0f) < 1e-3f);

    net::Writer w3_bad;
    w3_bad.u8(1);
    w3_bad.u8(99);
    w3_bad.f32(100.0f);
    net::Reader r3_bad(w3_bad.data.data(), w3_bad.data.size());
    assert(!read_gift(r3_bad, gm));

    // SK_DRAFT_APPLY roundtrip
    net::Writer w4;
    write_draft_apply(w4, {1, 0x7D433FADu, {0x11111111u, 0x24682294u, 0x40646200u}});
    net::Reader r4(w4.data.data(), w4.data.size());
    DraftApplyMsg dm;
    assert(read_draft_apply(r4, dm) && dm.target_pid == 1 && dm.design_id == 0x7D433FADu && dm.key[0] == 0x11111111u);
}

static void test_bidirectional_native_npc_diplomacy_sync()
{
    NpcRelationTable tbl;
    const uint32_t npc = 0x5001u;

    // 1. First observation initializes from native without overwriting it.
    auto r0 = tbl.sync_native_slot(npc, 0, 0.5f);
    assert(r0.action == NativeSyncAction::ReadInit);
    assert(std::fabs(tbl.get(npc, 0) - 0.5f) < 1e-4f);
    assert(!tbl.is_dirty_native(npc, 0));

    // Player 1 initialized independently with a different native value.
    auto r1 = tbl.sync_native_slot(npc, 1, -2.0f);
    assert(r1.action == NativeSyncAction::ReadInit);
    assert(std::fabs(tbl.get(npc, 1) - (-2.0f)) < 1e-4f);

    // 2. Subsequent 1 s tick with unchanged native value returns None (never overwrites).
    auto r_idle = tbl.sync_native_slot(npc, 0, 0.52f); // within kNativeSyncEps
    assert(r_idle.action == NativeSyncAction::None);

    // 3. Real in-game gift raises native relation (+2.0 -> 2.5): read back + award diplomacy influence!
    auto r_gift = tbl.sync_native_slot(npc, 0, 2.5f);
    assert(r_gift.action == NativeSyncAction::ReadBack);
    assert(std::fabs(tbl.get(npc, 0) - 2.5f) < 1e-4f);
    assert(!r_gift.newly_allied);
    assert(r_gift.influence_award == kDiplomacyImproveInfluenceGain);

    // 4. Real in-game alliance crosses >= kNpcAllyThreshold (3.0): read back + award alliance influence!
    auto r_ally = tbl.sync_native_slot(npc, 0, 5.0f);
    assert(r_ally.action == NativeSyncAction::ReadBack);
    assert(std::fabs(tbl.get(npc, 0) - 5.0f) < 1e-4f);
    assert(r_ally.newly_allied);
    assert(r_ally.influence_award == kDiplomacyAllyInfluenceGain);

    // 5. Real in-game insult / war declaration drops native relation (-6.0): read back, 0 influence, not wiped!
    auto r_war = tbl.sync_native_slot(npc, 1, -7.0f);
    assert(r_war.action == NativeSyncAction::ReadBack);
    assert(std::fabs(tbl.get(npc, 1) - (-7.0f)) < 1e-4f);
    assert(r_war.influence_award == 0);
    assert(tbl.sync_native_slot(npc, 1, -7.0f).action == NativeSyncAction::None);

    // 6. Rivals TurnAgainst / SmoothOver marks dirty -> PushNative; confirm_native_push prevents false readback/award.
    float nv = 0.0f;
    assert(tbl.apply_turn_against(npc, 0, kNpcRelStep, &nv));
    assert(std::fabs(nv - 2.5f) < 1e-4f);
    assert(tbl.is_dirty_native(npc, 0));
    auto r_push = tbl.sync_native_slot(npc, 0, 5.0f);
    assert(r_push.action == NativeSyncAction::PushNative);
    assert(std::fabs(r_push.target_native - 2.5f) < 1e-4f);
    tbl.confirm_native_push(npc, 0, 2.5f);
    assert(!tbl.is_dirty_native(npc, 0));
    assert(tbl.sync_native_slot(npc, 0, 2.5f).action == NativeSyncAction::None);

    // SmoothOver confirmed immediately does NOT award real-diplomacy influence on next tick.
    assert(tbl.apply_smooth_over(npc, 0, kNpcRelStep, &nv));
    assert(std::fabs(nv - 5.0f) < 1e-4f);
    tbl.confirm_native_push(npc, 0, 5.0f);
    auto r_after_smooth = tbl.sync_native_slot(npc, 0, 5.0f);
    assert(r_after_smooth.action == NativeSyncAction::None && r_after_smooth.influence_award == 0);
}

static void test_guest_direct_spend_and_handoff_and_payout()
{
    // Direct wealth deduction avoids native SpendMoney NPC budget refill on mIsPlayer==0 civs.
    float wealth = 3000.0f, dom = 450.0f, exp = 250.0f;
    assert(!deduct_direct_wealth(wealth, dom, exp, 3500.0f));
    assert(std::fabs(wealth - 3000.0f) < 1e-4f);
    assert(deduct_direct_wealth(wealth, dom, exp, 800.0f));
    assert(std::fabs(wealth - 2200.0f) < 1e-4f && dom == 0.0f && exp == 0.0f);

    // spend_direct_wealth clamps at >= 0 and zeroes NPC budgets.
    dom = 100.0f;
    exp = 200.0f;
    spend_direct_wealth(wealth, dom, exp, 5000.0f);
    assert(wealth == 0.0f && dom == 0.0f && exp == 0.0f);

    // Tribe -> Civ draft payout scaling
    assert(std::fabs(civ_draft_payout_money(0) - 0.0f) < 1e-4f);
    assert(std::fabs(civ_draft_payout_money(-50) - 0.0f) < 1e-4f);
    assert(std::fabs(civ_draft_payout_money(100) - 1000.0f) < 1e-4f);
    assert(std::fabs(civ_draft_payout_money(150) - 1500.0f) < 1e-4f);
    assert(std::fabs(civ_draft_payout_money(250) - 2500.0f) < 1e-4f);

    // Civ -> Space city handoff count clamped to 1..3 (docs/11-rivals.md 11.3.5)
    assert(clamp_space_handoff_cities(-2) == 1);
    assert(clamp_space_handoff_cities(0) == 1);
    assert(clamp_space_handoff_cities(1) == 1);
    assert(clamp_space_handoff_cities(2) == 2);
    assert(clamp_space_handoff_cities(3) == 3);
    assert(clamp_space_handoff_cities(8) == 3);
}

static void test_civ_npc_ui_list()
{
    assert(std::string(classify_civ_color(0.95f, 0.1f, 0.1f)) == "Red");
    assert(std::string(classify_civ_color(0.1f, 0.2f, 0.95f)) == "Blue");
    assert(std::string(classify_civ_color(0.1f, 0.85f, 0.2f)) == "Green");
    assert(std::string(classify_civ_color(0.9f, 0.88f, 0.9f)) == "White");

    std::vector<CivNpcSnapshot> snaps;
    // Allied Red Military nation (2 cities)
    snaps.push_back({0x6001u, 0, 2, true, 0.9f, 0.1f, 0.1f, 4.5f, true});
    // Hostile Blue Economic nation (1 city)
    snaps.push_back({0x6002u, 2, 1, true, 0.1f, 0.2f, 0.95f, -4.0f, true});
    // Neutral Religious nation without color
    snaps.push_back({0x6003u, 1, 3, false, 0, 0, 0, 0.5f, false});
    // Max-relation nation (cannot smooth further)
    snaps.push_back({0x6004u, -1, 1, false, 0, 0, 0, 10.0f, true});

    auto list = build_civ_npc_ui_list(snaps, true);
    assert(list.size() == 4);
    // Sorted highest relation first: 0x6004 (+10.0), 0x6001 (+4.5), 0x6003 (+0.5), 0x6002 (-4.0)
    assert(list[0].npc_id == 0x6004u && list[0].allied && !list[0].hostile && list[0].can_protect && !list[0].can_smooth &&
           list[0].can_turn);
    assert(list[0].label.find("0x") == std::string::npos);

    assert(list[1].npc_id == 0x6001u && list[1].allied && !list[1].hostile && list[1].can_protect && list[1].can_smooth &&
           list[1].can_turn);
    assert(list[1].label.find("Red Military") != std::string::npos);
    assert(list[1].label.find("2 cities") != std::string::npos);

    assert(list[2].npc_id == 0x6003u && !list[2].allied && !list[2].hostile && !list[2].can_protect &&
           list[2].can_smooth && !list[2].can_turn);
    assert(list[2].label.find("Religious Nation") != std::string::npos);

    assert(list[3].npc_id == 0x6002u && !list[3].allied && list[3].hostile && !list[3].can_protect &&
           list[3].can_smooth && list[3].can_turn);
    assert(list[3].label.find("Blue Economic") != std::string::npos);
    assert(list[3].label.find("1 city") != std::string::npos);

    // Without rival, can_turn is false for all entries
    auto solo = build_civ_npc_ui_list(snaps, false);
    for (const auto& e : solo)
        assert(!e.can_turn);
}

static void test_specialty_conversion_and_superweapon_spend()
{
    // BUG-1563 Part A: native specialty validation, conversion decision, and vehicle editor mapping
    assert(valid_native_specialty(kCitySpecMilitary));
    assert(valid_native_specialty(kCitySpecReligious));
    assert(valid_native_specialty(kCitySpecEconomic));
    assert(!valid_native_specialty(-1));
    assert(!valid_native_specialty(3));

    // Mismatch requires conversion; match or invalid desired specialty does not
    assert(needs_specialty_conversion(kCitySpecMilitary, kCitySpecEconomic));
    assert(needs_specialty_conversion(kCitySpecEconomic, kCitySpecReligious));
    assert(needs_specialty_conversion(-1, kCitySpecMilitary));
    assert(!needs_specialty_conversion(kCitySpecEconomic, kCitySpecEconomic));
    assert(!needs_specialty_conversion(kCitySpecMilitary, -1));
    assert(!needs_specialty_conversion(kCitySpecMilitary, 99));

    // Land vehicle editor asset IDs match native specialties
    assert(land_vehicle_editor_for_specialty(kCitySpecMilitary) == 0x7D433FADu);
    assert(land_vehicle_editor_for_specialty(kCitySpecReligious) == 0x9AD7D4AAu);
    assert(land_vehicle_editor_for_specialty(kCitySpecEconomic) == 0xF670AA43u);
    assert(land_vehicle_editor_for_specialty(-1) == 0u);

    // SK_ASSIGN roundtrips cap_specialty AND remains backward-compatible with legacy payloads
    std::array<PlayerNation, kMaxPlayers> a{}, b{};
    a[0] = {0, 0x1001, {10, 20, 30}, 4500.0f, true, kCitySpecMilitary};
    a[1] = {1, 0x2002, {-50, 60, 70}, 3200.0f, true, kCitySpecEconomic};
    net::Writer w_new;
    write_assign(w_new, a);
    net::Reader r_new(w_new.data.data(), w_new.data.size());
    assert(read_assign(r_new, b));
    assert(b[0].cap_specialty == kCitySpecMilitary);
    assert(b[1].cap_specialty == kCitySpecEconomic);
    assert(!b[2].assigned && b[2].cap_specialty == -1);

    // Legacy SK_ASSIGN payload without trailing specialty bytes decodes with cap_specialty == -1
    net::Writer w_old;
    w_old.u8(1);
    w_old.u8(1);
    w_old.u32(0x2002);
    w_old.f32(1.0f);
    w_old.f32(2.0f);
    w_old.f32(3.0f);
    w_old.f32(3000.0f);
    std::array<PlayerNation, kMaxPlayers> c{};
    net::Reader r_old(w_old.data.data(), w_old.data.size());
    assert(read_assign(r_old, c));
    assert(c[1].assigned && c[1].pol_id == 0x2002 && c[1].cap_specialty == -1);

    // BUG-1563 Part B: superweapon cost table, affordability, and double-spend / budget-refill guard
    assert(std::fabs(superweapon_cost(0, 3) - 4000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(6, 3) - 4000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(11, 3) - 4000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(1, 3) - 16000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(4, 3) - 16000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(7, 3) - 16000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(3, 3) - 2000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(9, 3) - 2000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(10, 3) - 2000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(2, 0) - 12000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(5, 4) - 48000.0f) < 1e-4f);
    assert(std::fabs(superweapon_cost(8, 2) - 24000.0f) < 1e-4f);
    assert(superweapon_cost(-1, 3) < 0.0f);
    assert(superweapon_cost(12, 3) < 0.0f);

    // Affordability rejection
    assert(!can_afford_superweapon(1999.0f, 2000.0f));
    assert(can_afford_superweapon(2000.0f, 2000.0f));
    assert(can_afford_superweapon(5000.0f, 2000.0f));
    assert(!can_afford_superweapon(5000.0f, -1.0f));

    // Finalizing wealth clamps to before - cost (prevents both double-spend and NPC budget refill)
    float dom = 750.0f, exp = 500.0f;
    float after = finalize_superweapon_wealth(5000.0f, 2000.0f, dom, exp);
    assert(std::fabs(after - 3000.0f) < 1e-4f && dom == 0.0f && exp == 0.0f);

    // Never goes negative
    dom = 300.0f;
    exp = 200.0f;
    float clamped = finalize_superweapon_wealth(1500.0f, 2000.0f, dom, exp);
    assert(clamped == 0.0f && dom == 0.0f && exp == 0.0f);
}

static void test_rejoin_nation_memory_and_store_codec()
{
    // BUG-1581: player_key -> pol_id persists across disconnect/reconnect and store reload
    NationMemory mem;
    mem.remember("dermogen", 0x2282u, {100.0f, 200.0f, 300.0f}, kCitySpecMilitary);
    assert(mem.has("dermogen"));
    assert(mem.is_reserved_pol(0x2282u));
    assert(!mem.is_reserved_pol(0x2285u));
    assert(mem.is_reserved_for_other(0x2282u, "newcomer"));
    assert(!mem.is_reserved_for_other(0x2282u, "dermogen"));

    std::vector<BaseCandidate> live = {
        {0x2282u, {100.0f, 200.0f, 300.0f}, 1, 10, false},
        {0x2285u, {-200.0f, 50.0f, 100.0f}, 1, 10, false},
    };
    // Exact pol_id reclaim on reconnect
    assert(mem.find_reclaim("dermogen", live, {}) == 0x2282u);
    // Already actively taken by someone else -> cannot double-assign
    assert(mem.find_reclaim("dermogen", live, {0x2282u}) == 0u);

    // Fallback by capital position within kCapitalMatchRadius (e.g. pol_id changed after reload)
    std::vector<BaseCandidate> reloaded = {
        {0x3009u, {105.0f, 198.0f, 302.0f}, 1, 10, false},
        {0x3010u, {-200.0f, 50.0f, 100.0f}, 1, 10, false},
    };
    assert(mem.find_reclaim("dermogen", reloaded, {}) == 0x3009u);

    const auto& original = mem.by_key.begin()->first;
    // A newcomer joining first must leave the saved capital for its returning owner, even with a new ID.
    auto newcomer = [&](const std::vector<BaseCandidate>& candidates) {
        auto pool = mem.fresh_candidates("new", candidates, {});
        return select_base_nation({100.f, 200.f, 310.f}, pool, rivals::BaseDistance::Near);
    };
    assert(newcomer(live) == 0x2285u);
    assert(newcomer(reloaded) == 0x3010u);
    assert(newcomer({live.front()}) == 0u);
    assert(newcomer({reloaded.front()}) == 0u);
    assert(mem.find_reclaim(original, reloaded, {newcomer(reloaded)}) == 0x3009u);

    // A location fallback cannot override a different owner's exact nation ID.
    NationMemory overlap = mem;
    overlap.remember("returning", 0x3009u, reloaded.front().cap_pos, kCitySpecEconomic);
    assert(overlap.find_reclaim(original, reloaded, {}) == 0u);
    assert(overlap.find_reclaim("returning", reloaded, {}) == 0x3009u);
    assert(newcomer({reloaded.back()}) == 0x3010u);

    // Zero-city (eliminated) nation is not reclaimed
    std::vector<BaseCandidate> dead = {
        {0x2282u, {100.0f, 200.0f, 300.0f}, 0, 10, false},
    };
    assert(mem.find_reclaim("dermogen", dead, {}) == 0u);

    // Key adopt migrates ownership cleanly
    mem.adopt("dermogen", "dermogen_v2");
    assert(!mem.has("dermogen") && mem.has("dermogen_v2"));
    assert(mem.find_reclaim("dermogen_v2", live, {}) == 0x2282u);

    // Store persistence codec roundtrip + malformed rejection
    net::Writer w;
    write_saved_nations(w, mem);
    net::Reader r(w.data.data(), w.data.size());
    NationMemory out;
    assert(read_saved_nations(r, out));
    assert(out.has("dermogen_v2"));
    assert(out.by_key["dermogen_v2"].pol_id == 0x2282u);
    assert(out.by_key["dermogen_v2"].cap_specialty == kCitySpecMilitary);

    net::Writer w_bad;
    w_bad.u8(99); // > 32
    net::Reader r_bad(w_bad.data.data(), w_bad.data.size());
    assert(!read_saved_nations(r_bad, out));
}

static void test_large_city_selection_preference()
{
    // BUG-1581: prefer non-small / higher-slot starting city for guest
    Vec3 host{0, 0, 0};
    std::vector<BaseCandidate> cands = {
        {0x2281u, {80.0f, 0, 0}, 1, 5, true},   // closest, but small coastal city (5 slots)
        {0x2282u, {150.0f, 0, 0}, 1, 11, false}, // large inland city (11 slots)
        {0x2283u, {280.0f, 0, 0}, 1, 10, false}, // large city (10 slots)
        {0x2284u, {200.0f, 0, 0}, 1, 6, false},  // non-small flag, but low slot count (6 vs max 11 -> outside top tier)
    };
    // With prefer_large=true, Near skips small 0x2281 and low-slot 0x2284, picking 0x2282
    assert(select_base_nation(host, cands, rivals::BaseDistance::Near, {}, true) == 0x2282u);
    assert(select_base_nation(host, cands, rivals::BaseDistance::Far, {}, true) == 0x2283u);
    // With prefer_large=false (legacy), Near picks closest 0x2281
    assert(select_base_nation(host, cands, rivals::BaseDistance::Near, {}, false) == 0x2281u);
    // Fallback when only small cities remain free
    assert(select_base_nation(host, cands, rivals::BaseDistance::Near, {0x2282u, 0x2283u, 0x2284u}, true) == 0x2281u);
}

static void test_superweapon_borrow_safety()
{
    // BUG-1581: validate +0x470 (48 bytes) and +0x490 (384 bytes) vector ranges before borrowing
    assert(!sw_vec_valid(0u, 0u, kSwToolsMinBytes));
    assert(!sw_vec_valid(0x1000u, 0x1000u + 20u, kSwToolsMinBytes)); // too short
    assert(sw_vec_valid(0x1000u, 0x1000u + (uint32_t)kSwToolsMinBytes, kSwToolsMinBytes));
    assert(!sw_vec_valid(0x2000u, 0x2000u + 128u, kSwTimersMinBytes));
    assert(sw_vec_valid(0x2000u, 0x2000u + (uint32_t)kSwTimersMinBytes, kSwTimersMinBytes));

    // Guest NPC-origin civ has empty +0x470 and +0x490; orig player civ has valid vectors -> borrow needed
    assert(sw_borrow_needed(false, 0u, 0u, 0x1000u, 0x1000u + (uint32_t)kSwToolsMinBytes, kSwToolsMinBytes));
    assert(sw_borrow_needed(false, 0u, 0u, 0x2000u, 0x2000u + (uint32_t)kSwTimersMinBytes, kSwTimersMinBytes));
    // Same civ (host's own civ): never borrow
    assert(!sw_borrow_needed(true, 0u, 0u, 0x1000u, 0x1000u + (uint32_t)kSwToolsMinBytes, kSwToolsMinBytes));
    // Already populated destination: no borrow needed
    assert(!sw_borrow_needed(false, 0x3000u, 0x3000u + (uint32_t)kSwToolsMinBytes, 0x1000u,
                             0x1000u + (uint32_t)kSwToolsMinBytes, kSwToolsMinBytes));
    // Uninitialized source: cannot borrow
    assert(!sw_borrow_needed(false, 0u, 0u, 0u, 0u, kSwToolsMinBytes));
}

static void test_planner_sync_codec_and_wealth_clamp()
{
    // BUG-1581: atomic planner sync codec roundtrip (buildings + turrets + net_spend)
    PlannerSyncMsg in;
    in.ci = 3;
    in.removed.push_back({0x18EB106u, {10.0f, 20.0f, 30.0f}, 800.0f});
    in.moved.push_back({0x18EA2CCu, {1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f}});
    in.added.push_back({0x1A56ABAu, {11.0f, 22.0f, 33.0f}, 800.0f});
    in.turret_delta = 2;
    in.removed_turrets.push_back({50.0f, 60.0f, 70.0f});
    in.net_spend = 1100.0f;

    net::Writer w;
    write_planner_sync(w, in);
    net::Reader r(w.data.data(), w.data.size());
    assert(r.u8() == kCmdPlannerSync);
    PlannerSyncMsg out;
    assert(read_planner_sync(r, out));
    assert(out.ci == 3);
    assert(out.removed.size() == 1 && out.removed[0].noun == 0x18EB106u && std::fabs(out.removed[0].price - 800.0f) < 1e-3f);
    assert(out.moved.size() == 1 && out.moved[0].noun == 0x18EA2CCu && std::fabs(out.moved[0].to.x - 4.0f) < 1e-3f);
    assert(out.added.size() == 1 && out.added[0].noun == 0x1A56ABAu && std::fabs(out.added[0].pos.z - 33.0f) < 1e-3f);
    assert(out.turret_delta == 2);
    assert(out.removed_turrets.size() == 1 && std::fabs(out.removed_turrets[0].x - 50.0f) < 1e-3f);
    assert(std::fabs(out.net_spend - 1100.0f) < 1e-3f);

    // Malformed count rejected
    net::Writer w_bad;
    w_bad.u8(1);
    w_bad.u8(40); // nr > 32
    net::Reader r_bad(w_bad.data.data(), w_bad.data.size());
    assert(!read_planner_sync(r_bad, out));

    // Wealth delta clamping protects host against tampered or desynced planner spend
    assert(std::fabs(clamp_planner_net_spend(1800.0f, 1800.0f, 400.0f) - 1800.0f) < 1e-3f);
    assert(std::fabs(clamp_planner_net_spend(9999.0f, 1800.0f, 400.0f) - 1800.0f) < 1e-3f);
    assert(std::fabs(clamp_planner_net_spend(-5000.0f, 1800.0f, 400.0f) - (-400.0f)) < 1e-3f);
    assert(clamp_planner_net_spend(std::nanf(""), 1000.0f, 1000.0f) == 0.0f);
}

static void test_diplo_gift_capital_softlock_and_clean_notice()
{
    // BUG-1581: vanilla diplomacy Sporebucks gift validation + wire codec
    assert(can_apply_diplo_gift(0, 1, 1000.0f, 2500.0f));
    assert(can_apply_diplo_gift(1, 0, 500.0f, 500.0f));
    assert(!can_apply_diplo_gift(0, 0, 500.0f, 5000.0f));     // self
    assert(!can_apply_diplo_gift(0, 1, 3000.0f, 2500.0f));    // insufficient funds
    assert(!can_apply_diplo_gift(0, 1, 0.0f, 2500.0f));       // non-positive
    assert(!can_apply_diplo_gift(0, 1, -100.0f, 2500.0f));    // negative
    assert(!can_apply_diplo_gift(0, 1, std::nanf(""), 2500.0f));

    net::Writer wd;
    write_diplo_gift(wd, {1, 1500.0f});
    net::Reader rd(wd.data.data(), wd.data.size());
    DiploGiftMsg dm;
    assert(read_diplo_gift(rd, dm) && dm.target_pid == 1 && std::fabs(dm.amount - 1500.0f) < 1e-3f);

    net::Writer wd_bad;
    wd_bad.u8(1);
    wd_bad.f32(-50.0f);
    net::Reader rd_bad(wd_bad.data.data(), wd_bad.data.size());
    assert(!read_diplo_gift(rd_bad, dm));

    // BUG-1581: capital softlock guard
    // Non-capital: always Allow
    assert(capital_siege_gate(false, true, true, 0, 100.0f, 1000.0f, 500.0f) == CapitalDamageAction::Allow);
    // Capital Hall attacked by NPC -> BlockAndRepel
    assert(capital_siege_gate(true, true, true, 5, 800.0f, 1000.0f, 100.0f) == CapitalDamageAction::BlockAndRepel);
    // Capital Hall attacked by rival player: Allow above 25% floor, ClampHp when crossing floor
    assert(capital_siege_gate(true, true, false, 5, 800.0f, 1000.0f, 100.0f) == CapitalDamageAction::Allow);
    assert(capital_siege_gate(true, true, false, 5, 300.0f, 1000.0f, 100.0f) == CapitalDamageAction::ClampHp);
    assert(std::fabs(clamped_hall_damage(300.0f, 1000.0f, 100.0f) - 50.0f) < 1e-3f);
    assert(clamped_hall_damage(250.0f, 1000.0f, 100.0f) == 0.0f);
    // Capital ordinary building attacked by NPC or PvP rival (GD-61): allowed while >2 alive, BlockAndRepel at <=2
    assert(capital_siege_gate(true, false, true, 4, 200.0f, 200.0f, 50.0f) == CapitalDamageAction::Allow);
    assert(capital_siege_gate(true, false, true, 2, 200.0f, 200.0f, 50.0f) == CapitalDamageAction::BlockAndRepel);
    assert(capital_siege_gate(true, false, false, 3, 200.0f, 200.0f, 50.0f) == CapitalDamageAction::Allow);
    assert(capital_siege_gate(true, false, false, 2, 200.0f, 200.0f, 50.0f) == CapitalDamageAction::BlockAndRepel);
    assert(capital_siege_gate(true, false, false, 1, 200.0f, 200.0f, 50.0f) == CapitalDamageAction::BlockAndRepel);
    assert(capital_siege_gate(true, false, false, 2, 100.0f, 200.0f, -50.0f) == CapitalDamageAction::Allow); // healing passes

    // BUG-1581: player-facing rival takeover notice never exposes raw hex IDs
    std::string n1 = format_rival_takeover_notice("DERMOGEN", "Brown", kCitySpecMilitary, false);
    std::string n2 = format_rival_takeover_notice("DERMOGEN", "", kCitySpecEconomic, false);
    std::string n3 = format_rival_takeover_notice("DERMOGEN", "Red", -1, false);
    std::string n4 = format_rival_takeover_notice("DERMOGEN", "", -1, false);
    std::string n5 = format_rival_takeover_notice("DERMOGEN", "Blue", kCitySpecMilitary, true);
    for (const auto& s : {n1, n2, n3, n4, n5})
        assert(s.find("0x") == std::string::npos);
    assert(n1.find("Brown Military") != std::string::npos);
    assert(n5.find("reclaimed") != std::string::npos);
}

static void test_specialty_editor_load()
{
    DraftWork work{{nullptr, nullptr}, GuestDraftQueue(nullptr)};
    work.campaign = "game0/a.spo";
    StartingSpecialty host{false, false, 10.0, 0};
    StartingSpecialty guest{true, true, 20.0, 2};
    auto change = [&](bool load, const std::string& key) {
        bool keep = work.keep_on_change(true, load, !load, key);
        auto unexpected = [](uint8_t, bool) { assert(false); };
        host.on_world_change(keep, 0, unexpected);
        guest.on_world_change(keep, 0, unexpected);
        return keep;
    };
    auto can_pick = [&](double now) {
        return can_pick_starting_specialty(true, 1, kCitySpecEconomic, host.picked || host.locked,
                                            host.elapsed(now), host.extra_vehicles);
    };
    assert(can_pick(60.0)); // Host entered the editor 50 seconds into the window.
    assert(change(true, {}));
    assert(change(false, "game0/a.spo")); // Same one-city nation. No new assignment.
    assert(!can_pick(310.0));
    assert(change(false, "game0/a.spo") && !can_pick(310.0)); // refreshed Civ root
    assert(can_pick(130.0) && !can_pick(130.1));
    assert(guest.picked && guest.locked && guest.extra_vehicles == 2 && guest.takeover_at == 20.0);
    assert(change(true, {}));
    assert(!change(false, "game1/a.spo"));
    assert(host.takeover_at < 0.0 && !guest.picked && !guest.locked && guest.extra_vehicles == 0);
}

static void test_guest_pick_during_host_editor()
{
    DraftWork work{{nullptr, nullptr}, GuestDraftQueue(nullptr)};
    work.campaign = "game0/a.spo";
    StartingSpecialty host{false, false, 0.0}, guest = host;
    int capital = kCitySpecMilitary;
    busy_model::HeldPump held;
    const auto& row = *busy_model::row_of(stage_epoch::index_of(stage_epoch::kCiv));
    auto request = [&](double now) {
        assert(can_pick_starting_specialty(true, 1, kCitySpecEconomic, guest.busy(), guest.elapsed(now)));
        net::Writer w;
        write_spec_pick(w, {kCitySpecEconomic});
        guest.pending_spec = kCitySpecEconomic;
        net::Reader r(w.data.data(), w.size());
        SpecPickMsg msg;
        assert(read_spec_pick(r, msg) && !r.left());
        host.pending_spec = msg.specialty;
    };
    auto reply = [&](int spec, bool accepted) {
        net::Writer w;
        write_spec_result(w, spec, accepted);
        net::Reader r(w.data.data(), w.size());
        return apply_spec_result(r, guest);
    };
    auto change = [&](bool load, const std::string& key) {
        host.on_world_change(work.keep_on_change(true, load, !load, key), 1, [&](uint8_t id, bool apply) {
            assert(id == 1 && !apply && reply(host.take_pending(), false));
        });
    };
    assert(host.elapsed(20) == 20 && should_queue_host_away(true, true, true, true, true, true));
    request(25);
    assert(civlogic::hold_spec_pick(held.q, 1, 11, 25));
    assert(guest.busy() && !guest.picked);
    assert(!reply(kCitySpecReligious, false) && guest.busy()); // Unrelated result.
    change(true, {}); // Host returns from the editor via kLoad.
    change(false, "game0/a.spo");
    if (host.pending_spec >= 0)
        assert(civlogic::hold_spec_pick(held.q, 1, 11, 36, true));
    int spec = -1;
    for (int t = 36; t <= 40; ++t)
        held.tick(row, true, 11, t, [&](const net::HeldCommands::Cmd& c) {
            assert(c.from == 1 && c.bytes.empty() && t == 40);
            spec = host.take_pending();
        });
    assert(held.q.run == 1);
    if (can_pick_starting_specialty(true, 1, spec, host.picked || host.locked, host.elapsed(40))) {
        capital = spec;
        host.picked = host.locked = true;
        assert(reply(spec, true));
    }
    assert(capital == kCitySpecEconomic && guest.picked && guest.busy());
    assert(host.take_pending() == -1 && !reply(spec, false) && guest.picked);

    // A rejection frees the button for a retry while the host still allows a pick.
    host = guest = StartingSpecialty{false, false, 0.0};
    request(25);
    assert(reply(host.take_pending(), false) && !guest.picked && !guest.busy());
    request(40);
    change(true, {});
    change(false, "game1/a.spo");
    assert(host.take_pending() == -1 && !guest.busy()); // No carry to a different campaign.
}

static void test_guest_pick_host_menu_return(bool guest_return)
{
    DraftWork work{{nullptr, nullptr}, GuestDraftQueue(nullptr)};
    work.campaign = "game0/a.spo";
    StartingSpecialty host{false, false, 0.0}, guest = host;
    busy_model::HeldPump held;
    auto request = [&](uint8_t spec, double now) {
        assert(can_pick_starting_specialty(true, 1, spec, guest.busy(), guest.elapsed(now)));
        guest.pending_spec = spec;
        net::Writer w;
        write_spec_pick(w, {spec});
        net::Reader r(w.data.data(), w.size());
        return receive_spec_pick(r, host, 1, [&](uint8_t id, int rejected, bool accepted) {
            assert(id == 1 && rejected == spec && !accepted);
            net::Writer result;
            write_spec_result(result, rejected, accepted);
            net::Reader reply(result.data.data(), result.size());
            assert(apply_spec_result(reply, guest));
        });
    };
    assert(request(kCitySpecEconomic, 25));
    assert(civlogic::hold_spec_pick(held.q, 1, 11, 25)); // Host Planner is open.
    assert(guest.busy() && held.q.q.size() == 1);

    net::Writer ack;
    auto resolve = [&](uint8_t id, bool apply) {
        assert(id == 1 && !apply);
        write_spec_result(ack, host.take_pending(), false);
    };
    if (guest_return) {
        // The guest visits the Galaxy Menu and rejoins planet A without disconnecting.
        guest.on_world_change(false, 0, resolve);
        guest.takeover_at = 30;
        assert(!request(kCitySpecReligious, 35));
        assert(!guest.busy()); // The second pick gets its own immediate rejection.
        assert(host.pending_spec == kCitySpecEconomic && held.q.q.size() == 1);
    }
    // Now the host goes to the Galaxy Menu. The guest stays on planet A.
    bool keep = work.keep_on_change(true, false, false, {});
    assert(!keep);
    held.clear();
    work.clear();
    host.on_world_change(keep, 1, resolve);
    assert(!host.busy() && held.q.q.empty());
    if (ack.size()) {
        net::Reader r(ack.data.data(), ack.size());
        assert(apply_spec_result(r, guest) == !guest_return);
    }

    // kLoad -> kCiv on the same planet. SK_ASSIGN only updates the guest's lock.
    host.on_world_change(work.keep_on_change(false, true, false, {}), 1, resolve);
    host.on_world_change(work.keep_on_change(false, false, true, "game0/a.spo"), 1, resolve);
    std::array<PlayerNation, kMaxPlayers> nations{}, parsed{};
    nations[1] = {1, 0x2002, {}, 3000.f, true, kCitySpecMilitary, true, true};
    net::Writer assign;
    write_assign(assign, nations);
    net::Reader r(assign.data.data(), assign.size());
    assert(read_assign(r, parsed) && parsed[1].has_can_pick_spec);
    guest.locked = !parsed[1].can_pick_spec;
    assert(can_pick_starting_specialty(parsed[1].assigned, 1, kCitySpecEconomic, guest.busy(), guest.elapsed(40)));
    assert(ack.size() == 2 && !guest.picked && guest.pending_spec == -1);

    guest.pending_spec = kCitySpecEconomic;
    guest.on_world_change(false, 0, resolve); // A local reset has no hosted guest to notify.
    assert(!guest.busy() && ack.size() == 2);
}

static void test_guest_starting_specialty_pick()
{
    // BUG-1590 / GD-37: one-time eligibility rule (1 city, !already_picked, <= 120 s window, 0 extra vehs)
    assert(can_pick_starting_specialty(true, 1, kCitySpecMilitary));
    assert(can_pick_starting_specialty(true, 1, kCitySpecReligious));
    assert(can_pick_starting_specialty(true, 1, kCitySpecEconomic));
    assert(!can_pick_starting_specialty(false, 1, kCitySpecMilitary)); // unassigned
    assert(!can_pick_starting_specialty(true, 0, kCitySpecMilitary));  // 0 cities
    assert(!can_pick_starting_specialty(true, 2, kCitySpecMilitary));  // already expanded past capital
    assert(!can_pick_starting_specialty(true, 1, 3));                  // invalid specialty
    assert(!can_pick_starting_specialty(true, 1, -1));
    assert(!can_pick_starting_specialty(true, 1, kCitySpecReligious, true, 10.0, 0));   // already picked once
    assert(can_pick_starting_specialty(true, 1, kCitySpecReligious, false, 120.0, 0));  // at 120 s boundary
    assert(!can_pick_starting_specialty(true, 1, kCitySpecReligious, false, 120.1, 0)); // past 120 s window
    assert(!can_pick_starting_specialty(true, 1, kCitySpecReligious, false, 10.0, 1));  // extra specialty vehicle bought

    // GD-37: starting_specialty_picked persistence in NationMemory & backward-compatible store codec
    NationMemory sm;
    sm.remember("host", 0x1001u, {10.f, 0.f, 0.f}, kCitySpecMilitary, true);
    sm.remember("bob", 0x2002u, {200.f, 0.f, 0.f}, kCitySpecEconomic, false);
    // Subsequent remember without spec_picked=true never clears the sticky picked lock
    sm.remember("host", 0x1001u, {10.f, 0.f, 0.f}, kCitySpecMilitary, false);
    assert(sm.specialty_picked("host"));
    assert(!sm.specialty_picked("bob"));
    net::Writer sw;
    write_saved_nations(sw, sm);
    net::Reader sr(sw.data.data(), sw.data.size());
    NationMemory sm_out;
    assert(read_saved_nations(sr, sm_out));
    assert(sm_out.specialty_picked("host"));
    assert(!sm_out.specialty_picked("bob"));
    assert(sm_out.by_key["host"].cap_specialty == kCitySpecMilitary);
    assert(sm_out.by_key["bob"].cap_specialty == kCitySpecEconomic);

    // CLI / arg parsing + RU names
    assert(parse_civ_specialty_arg("mil") == kCitySpecMilitary);
    assert(parse_civ_specialty_arg("Military") == kCitySpecMilitary);
    assert(parse_civ_specialty_arg("0") == kCitySpecMilitary);
    assert(parse_civ_specialty_arg("rel") == kCitySpecReligious);
    assert(parse_civ_specialty_arg("Religious") == kCitySpecReligious);
    assert(parse_civ_specialty_arg("eco") == kCitySpecEconomic);
    assert(parse_civ_specialty_arg("economic") == kCitySpecEconomic);
    assert(parse_civ_specialty_arg("invalid") == -1);
    assert(civ_specialty_name_ru(kCitySpecMilitary)[0] != '\0');
    assert(civ_specialty_name_ru(kCitySpecReligious)[0] != '\0');
    assert(civ_specialty_name_ru(kCitySpecEconomic)[0] != '\0');

    // kSkSpecPick wire codec roundtrip + malformed rejection
    for (uint8_t sp = 0; sp <= 2; sp++) {
        net::Writer w;
        write_spec_pick(w, {sp});
        net::Reader r(w.data.data(), w.data.size());
        SpecPickMsg out;
        assert(read_spec_pick(r, out) && out.specialty == sp);
    }
    net::Writer wbad;
    wbad.u8(3);
    net::Reader rbad(wbad.data.data(), wbad.data.size());
    SpecPickMsg out_bad;
    assert(!read_spec_pick(rbad, out_bad));
}

static void test_diplo_spend_and_city_catchup_stall()
{
    // BUG-1612: kSkDiploSpend wire round-trip and validation
    net::Writer w;
    write_diplo_spend(w, {4800.0f});
    net::Reader r(w.data.data(), w.data.size());
    DiploSpendMsg ds;
    assert(read_diplo_spend(r, ds));
    assert(std::fabs(ds.amount - 4800.0f) < 1e-3f);

    // Reject zero, negative, NaN, oversized amounts
    for (float bad : {0.0f, -100.0f, kMaxGiftAmount + 1.0f}) {
        net::Writer wb;
        wb.f32(bad);
        net::Reader rb(wb.data.data(), wb.data.size());
        DiploSpendMsg out;
        assert(!read_diplo_spend(rb, out));
    }

    assert(!can_apply_diplo_spend(0, 4800.0f, 10000.0f)); // host not relayed
    assert(!can_apply_diplo_spend(4, 4800.0f, 10000.0f)); // invalid player id
    assert(!can_apply_diplo_spend(1, 0.0f, 10000.0f));
    assert(can_apply_diplo_spend(1, 4800.0f, 10000.0f));
    assert(can_apply_diplo_spend(3, 4800.0f, 0.0f)); // clamps to 0 on host_charge_player

    // BUG-1612: Civ guest city catch-up stall detector
    assert(!city_catchup_stalled(4, 4, 4, 20.0));  // caught up
    assert(!city_catchup_stalled(3, 2, 4, 20.0));  // founded < host_total (normal catch-up handles it)
    assert(!city_catchup_stalled(4, 2, 4, 14.9));  // still within timed spawn grace window
    assert(city_catchup_stalled(4, 2, 4, 15.0));   // stalled >= 15 s -> trigger recovery instant spawn
    assert(!city_catchup_stalled(-1, 2, 4, 30.0)); // unknown founded count
}

static void test_wp3_rts_and_exp_fixes()
{
    // RTS-06: reserved disconnected capitals in NationMemory are protected from capture & superweapons
    NationMemory mem;
    mem.remember("bob", 0x21CDu, {200.f, 0.f, 0.f}, kCitySpecMilitary);
    assert(mem.is_reserved_capital_pos({205.f, 0.f, 0.f}));
    assert(!mem.is_reserved_capital_pos({400.f, 0.f, 0.f}));
    // GD-36: Global superweapon launches freely globally (reserved capitals exempt inside capture/convert/damage hooks);
    // hostile targeted superweapon blocked within kCapitalSwProtectRadius, utility targeted allowed
    assert(!superweapon_blocked_by_reserved_capital(0x21CAu, 2, false, {}, mem));
    assert(!superweapon_blocked_by_reserved_capital(0x21CDu, 2, false, {}, mem));
    assert(superweapon_blocked_by_reserved_capital(0x21CAu, 2, true, {250.f, 0.f, 0.f}, mem));
    assert(superweapon_blocked_by_reserved_capital(0x21CAu, 0, true, {250.f, 0.f, 0.f}, mem));
    assert(!superweapon_blocked_by_reserved_capital(0x21CAu, 3, true, {250.f, 0.f, 0.f}, mem)); // utility Healing Aura allowed
    assert(!superweapon_blocked_by_reserved_capital(0x21CAu, 0, true, {500.f, 0.f, 0.f}, mem));

    // RTS-10: read_planner_sync rejects out-of-range removed[i].price
    for (float bad_price : {-1.0f, 100001.0f, std::nanf(""), std::numeric_limits<float>::infinity()}) {
        PlannerSyncMsg m;
        m.ci = 0;
        m.removed.push_back({0x1234u, {1.f, 2.f, 3.f}, bad_price});
        m.net_spend = 0.0f;
        net::Writer w;
        write_planner_sync(w, m);
        net::Reader r(w.data.data(), w.data.size());
        PlannerSyncMsg out;
        assert(!read_planner_sync(r, out));
    }
    // RTS-10: authoritative_building_price always prefers native > 0 over spoofed wire price
    assert(std::fabs(authoritative_building_price(1000.f, 1.f) - 1000.f) < 1e-3f);
    assert(std::fabs(authoritative_building_price(500.f, 99999.f) - 500.f) < 1e-3f);
    assert(std::fabs(authoritative_building_price(0.f, 500.f) - 500.f) < 1e-3f);
    assert(authoritative_building_price(std::nanf(""), std::nanf("")) == 0.0f);
    // RTS-10: authoritative_planner_net_spend prevents $1 factory spoofing while allowing partial sell refunds
    assert(std::fabs(authoritative_planner_net_spend(1.0f, 1000.0f, 0.0f) - 1000.0f) < 1e-3f);
    assert(std::fabs(authoritative_planner_net_spend(750.0f, 1000.0f, 500.0f) - 750.0f) < 1e-3f);
    assert(std::fabs(authoritative_planner_net_spend(1.0f, 1000.0f, 500.0f) - 500.0f) < 1e-3f);
    assert(std::fabs(authoritative_planner_net_spend(-250.0f, 0.0f, 500.0f) - (-250.0f)) < 1e-3f);
    assert(std::fabs(authoritative_planner_net_spend(-9999.0f, 0.0f, 500.0f) - (-500.0f)) < 1e-3f);

    // RTS-13: kSkSwAck codec roundtrip + out-of-range rejection
    for (uint8_t t = 0; t <= 11; t++) {
        net::Writer w;
        write_sw_ack(w, {t});
        net::Reader r(w.data.data(), w.data.size());
        SwAckMsg out;
        assert(read_sw_ack(r, out) && out.sw_type == t);
    }
    {
        net::Writer wb;
        wb.u8(12);
        net::Reader rb(wb.data.data(), wb.data.size());
        SwAckMsg out;
        assert(!read_sw_ack(rb, out));
    }

    // EXP-03: starting_rival_wealth normalizes fresh takeovers to host budget, preserves reclaimed wealth
    assert(std::fabs(starting_rival_wealth(20000.0f, 3000.0f, false) - 3000.0f) < 1e-3f);
    assert(std::fabs(starting_rival_wealth(4000.0f, 3000.0f, false) - 3000.0f) < 1e-3f);
    assert(std::fabs(starting_rival_wealth(20000.0f, 1500.0f, false) - kStartingWealthFloor) < 1e-3f);
    assert(std::fabs(starting_rival_wealth(500.0f, 8000.0f, false) - 8000.0f) < 1e-3f);
    assert(std::fabs(starting_rival_wealth(12345.0f, 3000.0f, true) - 12345.0f) < 1e-3f);
    assert(starting_rival_wealth(-50.0f, 3000.0f, true) == 0.0f);
}

static void test_reloaded_offline_capital()
{
    constexpr uint32_t saved = 0x2282u, live = 0x3009u, land = 0x7D433FADu;
    const Vec3 capital{105, 198, 302};
    const std::vector<BaseCandidate> candidates{{live, capital, 1}, {0x3010u, {-200, 50, 100}, 1}};
    NationMemory mem;
    mem.remember("buyer", saved, {100, 200, 300}, kCitySpecMilitary, true);
    HostDraftQueue draft{nullptr, nullptr};
    draft.receive({255, land, "vehicle", "buyer", saved});
    draft.receive({255, land, "vehicle", "other", saved});
    draft.receive({255, land, "vehicle", "buyer", 0x3010u});
    assert(mem.find_reclaim("buyer", candidates, {}) == live);
    assert(mem.is_reserved_capital_pos(capital)); // capture is already forbidden

    draft.resolve_claims(mem, candidates, {live});
    assert(!mem.is_reserved_pol(live) && draft.pending.front().pol_id == saved); // taken
    draft.resolve_claims(mem, candidates, {});
    CityCounts cc{};
    cc.present[0] = cc.present[1] = true;
    for (int city = 0; city < 7; ++city)
        cc.count_city(city < 4 ? 0 : 1, false);
    cc.count_city(-1, mem.is_reserved_offline_capital(live, capital, true));
    auto result = evaluate_stage_win(cc);
    assert(result.has_winner && result.winner == 0 && result.qualified[0]);
    assert(cc.total_contestable == 7 && cc.free_npc_cities == 0);
    assert(mem.is_reserved_pol(live) && !mem.is_reserved_pol(saved)); // AI suppression
    assert(mem.specialty_locked("buyer") && mem.is_reserved_offline_capital(live, capital, true));
    assert(!mem.is_reserved_offline_capital(live, {-200, 50, 100}, false));
    const auto free = mem.fresh_candidates("new", candidates, {});
    assert(free.size() == 1 && free.front().pol_id == 0x3010u);
    draft.reclaim(3, "buyer", live);
    assert(draft.pending[0].actor == 3 && draft.pending[0].pol_id == live);
    assert(draft.pending[1].actor == 255 && draft.pending[1].pol_id == saved);
    assert(draft.pending[2].actor == 255 && draft.pending[2].pol_id == 0x3010u);
}

static void test_wp_d3_offline_capital_and_victory_softlock()
{
    // H12-C2: RTS-06 offline reservation protects ONLY disconnected player's capital,
    // leaving their non-capital cities contestable.
    NationMemory mem;
    mem.remember("bob", 0x21CDu, {200.f, 0.f, 0.f}, kCitySpecMilitary);
    assert(mem.is_reserved_offline_capital(0x21CDu, {205.f, 0.f, 0.f}, true));
    assert(mem.is_reserved_offline_capital(0x21CDu, {210.f, 0.f, 0.f}, false));
    // Non-capital city owned by the same disconnected pol (far from cap_pos) is NOT reserved -> contestable!
    assert(!mem.is_reserved_offline_capital(0x21CDu, {600.f, 0.f, 0.f}, false));
    assert(!mem.is_reserved_offline_capital(0x21CDu, {600.f, 0.f, 0.f}, true));
    // Unrelated pol is never reserved
    assert(!mem.is_reserved_offline_capital(0x21CEu, {205.f, 0.f, 0.f}, true));
    // Fallback when cap_pos was zeroed: only first city is protected
    NationMemory mem_nopos;
    mem_nopos.remember("carol", 0x21CFu, {0.f, 0.f, 0.f}, kCitySpecEconomic);
    assert(mem_nopos.is_reserved_offline_capital(0x21CFu, {400.f, 0.f, 0.f}, true));
    assert(!mem_nopos.is_reserved_offline_capital(0x21CFu, {400.f, 0.f, 0.f}, false));

    // H12-C2: zero-contestable tie-breaker fires when allow_zero_contestable=true and free_npc_cities==0
    {
        CityCounts cc{};
        cc.present[0] = cc.present[1] = true;
        cc.total_cities[0] = 1;
        cc.total_cities[1] = 1;
        cc.wealth[0] = 3000.0f;
        cc.wealth[1] = 5500.0f;
        cc.free_npc_cities = 0;
        cc.total_contestable = 0;
        cc.allow_zero_contestable = true;
        auto ev = evaluate_stage_win(cc);
        assert(ev.has_winner && ev.winner == 1 && ev.all_npc_taken && ev.qualified[1]);

        // Held back on fresh planet before expansion finishes (allow_zero_contestable=false)
        cc.allow_zero_contestable = false;
        auto ev_hold = evaluate_stage_win(cc);
        assert(!ev_hold.has_winner);
    }

    // H12-C2: 2p->1p after opponent disconnects: once opponent's non-capital cities are captured (free_npc==0),
    // the sole remaining player wins cleanly instead of permanently softlocking.
    {
        CityCounts cc{};
        cc.present[0] = true;
        cc.total_cities[0] = 5;
        cc.non_cap_cities[0] = 4;
        cc.wealth[0] = 8000.0f;
        cc.free_npc_cities = 0;
        cc.total_contestable = 4;
        auto ev = evaluate_stage_win(cc);
        assert(ev.has_winner && ev.winner == 0 && ev.qualified[0]);
    }
    // 2p->1p with zero contestable cities left (only remaining player's capital + disconnected player's capital)
    {
        CityCounts cc{};
        cc.present[0] = true;
        cc.total_cities[0] = 1;
        cc.non_cap_cities[0] = 0;
        cc.wealth[0] = 4000.0f;
        cc.free_npc_cities = 0;
        cc.total_contestable = 0;
        cc.allow_zero_contestable = true;
        auto ev = evaluate_stage_win(cc);
        assert(ev.has_winner && ev.winner == 0 && ev.all_npc_taken && ev.qualified[0]);
    }
}

static void test_expansion_sites_and_draft_defer_and_player_rel()
{
    // 1. Fresh Civ Rivals planet with only 2 capitals while cCivExpansion still has unspawned sites:
    // never declare a phantom winner even if allow_zero_contestable was armed.
    {
        CityCounts cc{};
        cc.present[0] = cc.present[1] = true;
        cc.total_cities[0] = 1;
        cc.total_cities[1] = 1;
        cc.wealth[0] = 2000.0f;
        cc.wealth[1] = 3000.0f;
        cc.free_npc_cities = 0;
        cc.total_contestable = 0;
        cc.expansion_sites_left = 8;
        cc.allow_zero_contestable = true;
        auto ev = evaluate_stage_win(cc);
        assert(!ev.has_winner);
    }

    // 2. Capturing the very first spawned NPC city while 7 expansion sites remain must NOT end the stage
    // (total_contestable < 2 while expansion_sites_left > 0).
    {
        CityCounts cc{};
        cc.present[0] = cc.present[1] = true;
        cc.total_cities[0] = 2;
        cc.non_cap_cities[0] = 1;
        cc.total_cities[1] = 1;
        cc.non_cap_cities[1] = 0;
        cc.free_npc_cities = 0;
        cc.total_contestable = 1;
        cc.expansion_sites_left = 7;
        auto ev = evaluate_stage_win(cc);
        assert(!ev.has_winner);
    }

    // 3. GD-14: While 6 expansion sites remain (2 spawned + 6 unspawned = 8 -> need 5), owning 2/2 MUST NOT
    // trigger a phantom early victory (neither via majority nor via free_npc_cities == 0 fallback).
    {
        CityCounts cc{};
        cc.present[0] = cc.present[1] = true;
        cc.total_cities[0] = 3;
        cc.non_cap_cities[0] = 2;
        cc.total_cities[1] = 1;
        cc.non_cap_cities[1] = 0;
        cc.free_npc_cities = 0;
        cc.total_contestable = 2;
        cc.expansion_sites_left = 6;
        auto ev = evaluate_stage_win(cc);
        assert(!ev.has_winner);

        // Once 5/8 are held (unassailable majority even with 2 sites still unspawned), player 0 wins cleanly.
        cc.total_cities[0] = 6;
        cc.non_cap_cities[0] = 5;
        cc.total_contestable = 6;
        cc.expansion_sites_left = 2;
        auto ev_maj = evaluate_stage_win(cc);
        assert(ev_maj.has_winner && ev_maj.winner == 0 && ev_maj.qualified[0] && !ev_maj.qualified[1]);

        // Once expansion_sites_left == 0, owning 2/2 wins cleanly.
        cc.total_cities[0] = 3;
        cc.non_cap_cities[0] = 2;
        cc.total_contestable = 2;
        cc.expansion_sites_left = 0;
        auto ev_done = evaluate_stage_win(cc);
        assert(ev_done.has_winner && ev_done.winner == 0 && ev_done.qualified[0] && !ev_done.qualified[1]);

        // Tiebreaker fallback (1-1, free_npc_cities == 0) must NOT fire while expansion_sites_left > 0
        CityCounts tie{};
        tie.present[0] = tie.present[1] = true;
        tie.total_cities[0] = 2; tie.non_cap_cities[0] = 1; tie.wealth[0] = 5000.f;
        tie.total_cities[1] = 2; tie.non_cap_cities[1] = 1; tie.wealth[1] = 2000.f;
        tie.free_npc_cities = 0;
        tie.total_contestable = 2;
        tie.expansion_sites_left = 4;
        assert(!evaluate_stage_win(tie).has_winner);
        tie.expansion_sites_left = 0;
        auto ev_tie = evaluate_stage_win(tie);
        assert(ev_tie.has_winner && ev_tie.all_npc_taken && ev_tie.winner == 0);
    }

    // 4. GameCiv_ShowPlanetWon deferral during active winner draft (prevents double cinematic / stuck input_lock).
    assert(!should_show_planet_won(false, false, false));
    assert(!should_show_planet_won(true, true, false));  // held while draft is active
    assert(should_show_planet_won(true, false, false));  // fires once after draft ends
    assert(!should_show_planet_won(true, false, true));  // never fires twice

    // 5. Native player-vs-player diplomacy target score matches Host and Guest identically.
    assert(player_relation_native_score(rivals::Relation::Ally) == 8.0f);
    assert(player_relation_native_score(rivals::Relation::Neutral) == 0.0f);
    assert(player_relation_native_score(rivals::Relation::War) == -8.0f);

    // 6. Native Civ comm-screen war/hostility event classifier (BUG-1639 / BUG-1664).
    assert(is_native_civ_war_event(0x0526E4FEu)); // insult
    assert(is_native_civ_war_event(0x0526E50Eu)); // demand tribute / threaten
    assert(is_native_civ_war_event(0x0526E512u)); // declare war
    assert(is_native_civ_war_event(0x05ADB0AAu)); // broken alliance
    assert(is_native_civ_war_event(0x05776D99u)); // superweapon hostility
    assert(!is_native_civ_war_event(0x0526E4E5u)); // Compliment (positive, BUG-1639)
    assert(!is_native_civ_war_event(kEventCivDiplomaticGift));
    assert(!is_native_civ_war_event(kEventCivBribeDerrick));
    assert(kEventCivDiplomaticGift == 0x0526E4F2u);
    assert(kEventCivBribeDerrick == 0x0526E4FBu);
    assert(!is_native_civ_war_event(0x0530CF07u)); // raw delta

    // 7. Localized RU NPC labels (BUG-1694) and vehicle design specialty mapping (BUG-1690).
    CivNpcSnapshot ru_s;
    ru_s.pol_id = 0x1234;
    ru_s.specialty = kCitySpecMilitary;
    ru_s.cities = 2;
    ru_s.has_color = true;
    ru_s.color_r = 0.9f;
    ru_s.color_g = 0.1f;
    ru_s.color_b = 0.1f;
    ru_s.viewer_rel = 1.5f;
    std::string ru_lbl = format_civ_npc_label_loc(ru_s, 1, true);
    assert(ru_lbl.find("Красная") != std::string::npos);
    assert(ru_lbl.find("Военная") != std::string::npos);
    assert(ru_lbl.find("2 города") != std::string::npos);

    assert(vehicle_design_specialty(0x7D433FADu) == kCitySpecMilitary);
    assert(vehicle_design_specialty(0x441CD3E6u) == kCitySpecMilitary);
    assert(vehicle_design_specialty(0x8F963DCBu) == kCitySpecMilitary);
    assert(vehicle_design_specialty(0x9AD7D4AAu) == kCitySpecReligious);
    assert(vehicle_design_specialty(0xF670AA43u) == kCitySpecEconomic);
    assert(vehicle_design_specialty(0x4E3F7777u) == -1);
}

static void test_coastal_capital_and_air_unlock_guards()
{
    // BUG-1688 / pass2 (#302 #24): Air unlock gate & harbor coastal check (EP1 table 0x0147496C)
    assert(!civ_air_unlocked_level(0));
    assert(!civ_air_unlocked_level(2)); // 1..3 cities
    assert(civ_air_unlocked_level(3));  // 4+ cities
    assert(civ_air_unlocked_level(4));  // all cities
    assert(is_air_vehicle_design(0x441CD3E6u)); // Military Air
    assert(is_air_vehicle_design(0x449C040Fu)); // Religious Air
    assert(is_air_vehicle_design(0x1A4E0708u)); // Economic Air
    assert(!is_air_vehicle_design(0x7D433FADu)); // Military Land
    assert(!is_air_vehicle_design(0x8F963DCBu)); // Military Sea
    assert(!is_air_vehicle_design(0x1F2A25B6u)); // Religious Sea
    assert(!is_air_vehicle_design(0x2A5147A9u)); // Economic Sea
    assert(!harbor_pos_is_coastal({0.0f, 0.0f, 0.0f}));
    assert(!harbor_pos_is_coastal({0.01f, 0.0f, 0.0f}));
    assert(harbor_pos_is_coastal({120.0f, 45.0f, -80.0f}));

    // BUG-1690: select_base_nation & filter_best_capital_tier prioritize !is_small -> is_coastal -> top slots
    Vec3 host{0, 0, 0};
    std::vector<BaseCandidate> cands = {
        {10, {50, 0, 0}, 1, 6, true, true},    // small coastal (nearest)
        {20, {100, 0, 0}, 1, 11, false, false}, // large landlocked
        {30, {200, 0, 0}, 1, 11, false, true},  // large coastal
        {40, {300, 0, 0}, 1, 8, false, true},   // large coastal but fewer slots
    };
    auto tier = filter_best_capital_tier(cands, {}, true);
    assert(tier.size() == 1);
    assert(tier[0].pol_id == 30);
    assert(select_base_nation(host, cands, rivals::BaseDistance::Near, {}, true) == 30);
    // When the best coastal city is taken, fall back to the next large coastal before landlocked
    assert(select_base_nation(host, cands, rivals::BaseDistance::Near, {30}, true) == 40);
    // When all coastal large cities are taken, pick large landlocked over small coastal
    assert(select_base_nation(host, cands, rivals::BaseDistance::Near, {30, 40}, true) == 20);
}

static void test_planner_ornaments_and_stance_loco()
{
    // BUG-1663 / pass2 (#302 #24): vehicle design locomotion mapping matching retail EP1 table 0x0147496C
    assert(vehicle_design_loco(0x7D433FADu) == 0);
    assert(vehicle_design_loco(0x9AD7D4AAu) == 0);
    assert(vehicle_design_loco(0xF670AA43u) == 0);
    assert(vehicle_design_loco(0x8F963DCBu) == 1); // Military Sea
    assert(vehicle_design_loco(0x1F2A25B6u) == 1); // Religious Sea
    assert(vehicle_design_loco(0x2A5147A9u) == 1); // Economic Sea
    assert(vehicle_design_loco(0x441CD3E6u) == 2); // Military Air
    assert(vehicle_design_loco(0x449C040Fu) == 2); // Religious Air
    assert(vehicle_design_loco(0x1A4E0708u) == 2); // Economic Air
    assert(vehicle_design_loco(0x4E3F7777u) == -1);

    // BUG-1664: PlannerSyncMsg optional ornament & wall style tail round-trip + backward compatibility
    PlannerSyncMsg m;
    m.ci = 3;
    m.wall_style = 0x12345678u;
    m.removed_ornaments.push_back({10.0f, 20.0f, 30.0f});
    m.added_ornaments.push_back({0xCAFEBABEu, {40.0f, 50.0f, 60.0f}});
    net::Writer w;
    write_planner_sync(w, m);
    net::Reader r(w.data.data(), w.data.size());
    assert(r.u8() == kCmdPlannerSync);
    PlannerSyncMsg out;
    assert(read_planner_sync(r, out));
    assert(out.ci == 3);
    assert(out.wall_style == 0x12345678u);
    assert(out.removed_ornaments.size() == 1 && out.removed_ornaments[0].x == 10.0f);
    assert(out.added_ornaments.size() == 1 && out.added_ornaments[0].prop_id == 0xCAFEBABEu);

    // Empty ornaments/wall_style omits tail (exact backward compatibility with 0.8.6)
    PlannerSyncMsg legacy;
    legacy.ci = 2;
    legacy.net_spend = 500.0f;
    net::Writer lw;
    write_planner_sync(lw, legacy);
    net::Reader lr(lw.data.data(), lw.data.size());
    assert(lr.u8() == kCmdPlannerSync);
    PlannerSyncMsg lout;
    assert(read_planner_sync(lr, lout));
    assert(lout.wall_style == 0 && lout.added_ornaments.empty() && lout.removed_ornaments.empty());
}

static void test_comm_actions_pie_and_host_away()
{
    // BUG-1640: PieActionMsg round-trip & validation
    {
        PieActionMsg pm{PieOp::RepairTurret, 4, 0x0436F342u, {10.0f, -20.0f, 30.0f}};
        net::Writer w;
        write_pie_action(w, pm);
        net::Reader r(w.data.data(), w.data.size());
        assert(r.u8() == kCmdPieAction);
        PieActionMsg out;
        assert(read_pie_action(r, out));
        assert(out.op == PieOp::RepairTurret && out.ci == 4 && out.noun == 0x0436F342u);
        assert(out.pos.x == 10.0f && out.pos.y == -20.0f && out.pos.z == 30.0f);
    }

    // BUG-1640: CommActionMsg classifier & round-trip
    assert(is_relayed_civ_comm_action(0x91386D6Cu)); // Hire Nation
    assert(is_relayed_civ_comm_action(0xE7977907u)); // +4000 cut trade
    assert(is_relayed_civ_comm_action(0x9F0FF4CBu)); // +2000 ally & attack
    assert(is_relayed_civ_comm_action(0x3EF09234u)); // Accept NPC Surrender
    assert(is_relayed_civ_comm_action(0xCADAC8A0u)); // Accept Trade Route
    assert(is_relayed_civ_comm_action(0x1125D6A9u)); // Decline Trade Route
    assert(is_relayed_civ_comm_action(0x6BA64250u)); // Dismiss pending comm
    assert(is_relayed_civ_comm_action(0x70C14C34u)); // Compliment
    assert(!is_relayed_civ_comm_action(0xDEADBEEFu));
    {
        CommActionMsg cm{0x91386D6Cu, 0x1111u, 0x2222u, 2, 1500.0f};
        net::Writer w;
        write_comm_action(w, cm);
        net::Reader r(w.data.data(), w.data.size());
        CommActionMsg out;
        assert(read_comm_action(r, out));
        assert(out.action_id == 0x91386D6Cu && out.speaker_pol == 0x1111u && out.target_pol == 0x2222u);
        assert(out.city_idx == 2 && out.amount == 1500.0f);
    }

    // BUG-1640: TradePromptMsg round-trip
    {
        TradePromptMsg tp{0xABCD1234u, 5};
        net::Writer w;
        write_trade_prompt(w, tp);
        net::Reader r(w.data.data(), w.data.size());
        TradePromptMsg out;
        assert(read_trade_prompt(r, out));
        assert(out.sender_pol == 0xABCD1234u && out.city_idx == 5);
    }

    // BUG-1681: Host-in-Editor away queueing predicate
    assert(should_queue_host_away(true, true, true, true, true, true));
    assert(!should_queue_host_away(true, true, true, true, true, false));  // not in editor
    assert(!should_queue_host_away(true, false, true, true, true, true));  // not in Civ session
    assert(!should_queue_host_away(true, true, false, true, true, true));  // guest
    assert(!should_queue_host_away(true, true, true, true, false, true));  // Together mode

    // BUG-1723: micro-gift rejection, Influence threshold + cooldown, Hire Attack cost floor, NPC surrender gate
    assert(!can_send_gift(0, 1, true, GiftKind::Money, 0.01f, 5000.0f));
    assert(!can_send_gift(0, 1, true, GiftKind::Money, 99.99f, 5000.0f));
    assert(can_send_gift(0, 1, true, GiftKind::Money, 100.0f, 5000.0f));
    assert(!gift_grants_influence(100.0f, 100.0, -100.0));  // below 500 Influence floor
    assert(gift_grants_influence(500.0f, 100.0, -100.0));   // >= 500 and off cooldown
    assert(!gift_grants_influence(500.0f, 110.0, 100.0));   // still on 30 s cooldown
    assert(gift_grants_influence(500.0f, 130.0, 100.0));    // cooldown expired
    // GD-38: reciprocal Ally gift Influence suppression (180 s window), TradeDelivery 30 s cap, NPC peak relation HWM
    assert(!gift_grants_influence(500.0f, 150.0, -100.0, 100.0));  // target gifted us 50 s ago (< 180 s): 0 inf
    assert(!gift_grants_influence(500.0f, 279.9, -100.0, 100.0));  // 179.9 s ago: still suppressed
    assert(gift_grants_influence(500.0f, 280.0, -100.0, 100.0));   // >= 180 s ago: allowed again
    assert(trade_delivery_grants_influence(10.0, -100.0));
    assert(!trade_delivery_grants_influence(39.9, 10.0));
    assert(trade_delivery_grants_influence(40.0, 10.0));
    {
        NpcRelationTable hwm;
        uint32_t npc = 0x7777u;
        hwm.ensure_npc(npc, 0.0f);
        assert(hwm.sync_native_slot(npc, 0, 0.0f).action == NativeSyncAction::ReadInit);
        auto a1 = hwm.sync_native_slot(npc, 0, 4.0f);
        assert(a1.action == NativeSyncAction::ReadBack && a1.newly_allied && a1.influence_award == kDiplomacyAllyInfluenceGain);
        // Insult below +3.0, then compliment back above +3.0: must grant 0 Influence on re-cross
        auto d1 = hwm.sync_native_slot(npc, 0, 1.0f);
        assert(d1.action == NativeSyncAction::ReadBack && d1.influence_award == 0);
        auto r1 = hwm.sync_native_slot(npc, 0, 4.0f);
        assert(r1.action == NativeSyncAction::ReadBack && !r1.newly_allied && r1.influence_award == 0);
        // Surpassing all-time peak (+4.0 -> +5.5) earns normal improvement Influence
        auto r2 = hwm.sync_native_slot(npc, 0, 5.5f);
        assert(r2.action == NativeSyncAction::ReadBack && !r2.newly_allied &&
               r2.influence_award == kDiplomacyImproveInfluenceGain);
    }
    assert(std::fabs(authoritative_hire_attack_cost(0.01f, 1) - 2000.0f) < 1e-3f);
    assert(std::fabs(authoritative_hire_attack_cost(0.01f, 3) - 3000.0f) < 1e-3f);
    assert(!npc_surrender_eligible(1, 1, 6, false)); // minute-1 annexation rejected
    assert(!npc_surrender_eligible(3, 1, 6, false)); // < 4 cities rejected
    assert(npc_surrender_eligible(4, 1, 6, false));  // dominant player vs 1-city NPC allowed
    assert(npc_surrender_eligible(2, 1, 6, true));   // explicit Host pending surrender offer allowed

    // BUG-1725 / P1-36: Tribute & Gift alliance-aware divisors (allied_with_other), bogus 0x758330B8..BD not relayed
    assert(std::fabs(comm_gift_rel_scale(0x23A2D684u, 800.0f, false) - 2.0f) < 1e-4f);  // Tribute (not allied with other): /400
    assert(std::fabs(comm_gift_rel_scale(0x23A2D684u, 800.0f, true) - 1.0f) < 1e-4f);   // Tribute (allied with other): /800
    assert(std::fabs(comm_gift_rel_scale(0x410C4A65u, 1000.0f, false) - 10.0f) < 1e-4f); // Gift (not allied with other): /100
    assert(std::fabs(comm_gift_rel_scale(0x410C4A65u, 3000.0f, true) - 10.0f) < 1e-4f);  // Gift (allied with other): /300
    assert(!is_relayed_civ_comm_action(0x758330B8u));
    assert(!is_relayed_civ_comm_action(0x758330BDu));
    assert(is_relayed_civ_comm_action(0x6668560Eu)); // City-buy accept still relayed

    // P1-36: SPCivComm::IsAllied (EP1 0x00CFEA90) checks attitude >= 4 with any OTHER civ (!= actor && != speaker).
    {
        const uint32_t kActor = 0x1001u;
        const uint32_t kSpeaker = 0x1002u;
        const uint32_t kOtherA = 0x1003u;
        const uint32_t kOtherB = 0x1004u;
        // At war with speaker (attitude 0) and no other allies -> NOT allied with other -> full peacemaking Gift/Tribute credit
        assert(!is_allied_with_other_civ(kActor, kSpeaker, {{kActor, 4}, {kSpeaker, 0}, {kOtherA, 2}, {kOtherB, 3}}));
        // Allied with speaker itself (attitude 4) does NOT trigger penalty
        assert(!is_allied_with_other_civ(kActor, kSpeaker, {{kSpeaker, 4}, {kOtherA, 3}}));
        // Invalid sentinel pols (0, 0xFFFFFFFF) ignored
        assert(!is_allied_with_other_civ(kActor, kSpeaker, {{0u, 4}, {0xFFFFFFFFu, 4}, {kOtherA, 1}}));
        // Allied (attitude >= 4) with another civ -> triggers 3x Gift / 2x Tribute divisor
        assert(is_allied_with_other_civ(kActor, kSpeaker, {{kSpeaker, 0}, {kOtherA, 4}}));
        assert(is_allied_with_other_civ(kActor, kSpeaker, {{kOtherA, 2}, {kOtherB, 5}}));
        // Verify full credit vs allied-with-other reduced credit for all 3 Gift tiers + Tribute
        assert(std::fabs(comm_gift_rel_scale(0x410C4A65u, 1000.0f, false) - 10.0f) < 1e-4f);
        assert(std::fabs(comm_gift_rel_scale(0x5EA6D3EDu, 2000.0f, false) - 20.0f) < 1e-4f);
        assert(std::fabs(comm_gift_rel_scale(0xD648ED4Du, 4000.0f, false) - 40.0f) < 1e-4f);
        assert(std::fabs(comm_gift_rel_scale(0x410C4A65u, 1000.0f, true) - (1000.0f / 300.0f)) < 1e-4f);
        assert(std::fabs(comm_gift_rel_scale(0x23A2D684u, 2000.0f, false) - 5.0f) < 1e-4f);
        assert(std::fabs(comm_gift_rel_scale(0x23A2D684u, 2000.0f, true) - 2.5f) < 1e-4f);
    }
}

static void test_rivals_npc_comm_alert_transitions_and_codec()
{
    // BUG-2046: NPC diplomacy transition detector for Civ Rivals Guest alerts
    using civlogic::NpcAlertKind;
    assert(civlogic::detect_npc_comm_alert(-4.0f, -5.5f) == NpcAlertKind::WarDeclared);
    assert(civlogic::detect_npc_comm_alert(-6.0f, -7.0f) == NpcAlertKind::None); // already at war
    assert(civlogic::detect_npc_comm_alert(-6.0f, -3.5f) == NpcAlertKind::Peace);
    assert(civlogic::detect_npc_comm_alert(-6.0f, -4.5f) == NpcAlertKind::None); // still hostile/war band
    assert(civlogic::detect_npc_comm_alert(2.5f, 3.5f) == NpcAlertKind::Allied);
    assert(civlogic::detect_npc_comm_alert(4.0f, 5.0f) == NpcAlertKind::None); // already allied
    assert(civlogic::detect_npc_comm_alert(-2.0f, -3.5f) == NpcAlertKind::Hostile);
    assert(civlogic::detect_npc_comm_alert(-3.2f, -4.0f) == NpcAlertKind::None);
    assert(civlogic::detect_npc_comm_alert(std::nanf(""), -6.0f) == NpcAlertKind::None);
    assert(civlogic::detect_npc_comm_alert(0.0f, std::nanf("")) == NpcAlertKind::None);

    // P0-14: Relation-transition alerts use civ-level non-$city greeting dialog 0x942BFB93 (never post-action $city replies).
    assert(civlogic::npc_alert_dialog_id(NpcAlertKind::WarDeclared) == civlogic::kCivCommGreetingDialogID);
    assert(civlogic::npc_alert_dialog_id(NpcAlertKind::Peace) == civlogic::kCivCommGreetingDialogID);
    assert(civlogic::npc_alert_dialog_id(NpcAlertKind::Allied) == civlogic::kCivCommGreetingDialogID);
    assert(civlogic::npc_alert_dialog_id(NpcAlertKind::Hostile) == civlogic::kCivCommGreetingDialogID);
    assert(civlogic::npc_alert_dialog_id(NpcAlertKind::None) == 0u);
    assert(!civlogic::is_city_topic_comm_dialog(civlogic::kCivCommGreetingDialogID));
    assert(civlogic::is_city_topic_comm_dialog(0x92C5EBBCu));
    assert(civlogic::is_city_topic_comm_dialog(0x16952A08u));
    assert(civlogic::is_city_topic_comm_dialog(0x9C22B3AEu));
    assert(civlogic::is_city_topic_comm_dialog(0x1583D650u));
    assert(civlogic::resolve_guest_npc_alert_dialog(NpcAlertKind::WarDeclared, 0x92C5EBBCu, false) ==
           civlogic::kCivCommGreetingDialogID);
    assert(civlogic::resolve_guest_npc_alert_dialog(NpcAlertKind::Custom, 0x18371572u, false) ==
           civlogic::kCivCommGreetingDialogID);
    assert(civlogic::resolve_guest_npc_alert_dialog(NpcAlertKind::Custom, 0x18371572u, true) == 0x18371572u);

    civlogic::NpcCommAlertMsg in{0x2282u, (uint8_t)NpcAlertKind::WarDeclared, civlogic::kCivCommDialogFileID,
                                 civlogic::kCivCommGreetingDialogID};
    net::Writer w;
    civlogic::write_npc_comm_alert(w, in);
    net::Reader r(w.data.data(), w.data.size());
    civlogic::NpcCommAlertMsg out{};
    assert(civlogic::read_npc_comm_alert(r, out));
    assert(out.npc_pol == 0x2282u && out.kind == (uint8_t)NpcAlertKind::WarDeclared);
    assert(out.file_id == civlogic::kCivCommDialogFileID && out.dialog_id == civlogic::kCivCommGreetingDialogID);

    // Malformed payloads rejected (invalid pol or out-of-range kind)
    for (auto bad : {civlogic::NpcCommAlertMsg{0u, 1, civlogic::kCivCommDialogFileID, 1u},
                     civlogic::NpcCommAlertMsg{0xFFFFFFFFu, 1, civlogic::kCivCommDialogFileID, 1u},
                     civlogic::NpcCommAlertMsg{0x2282u, 0, civlogic::kCivCommDialogFileID, 1u},
                     civlogic::NpcCommAlertMsg{0x2282u, 6, civlogic::kCivCommDialogFileID, 1u}}) {
        net::Writer bw;
        civlogic::write_npc_comm_alert(bw, bad);
        net::Reader br(bw.data.data(), bw.data.size());
        civlogic::NpcCommAlertMsg bout{};
        assert(!civlogic::read_npc_comm_alert(br, bout));
    }
}

static void test_p0_15_holomessiah_wave_and_capture_guard()
{
    using namespace civ_rivals_logic;
    // Caster at north pole (0, 0, 500), planet radius 500:
    // At t = 1s, wave cap covers nearby northern city (100, 0, 490) but not antipodal city (0, 0, -500).
    float near_dot = holomessiah_wave_dot(0.0f, 0.0f, 500.0f, 500.0f, 2.0f, 50.0f, 0.0f, 497.5f);
    float far_dot = holomessiah_wave_dot(0.0f, 0.0f, 500.0f, 500.0f, 2.0f, 0.0f, 0.0f, -500.0f);
    assert(near_dot > 0.0f);
    assert(far_dot < 0.0f);
    // At t = 19.9s, wave covers antipodal city too.
    float late_far_dot = holomessiah_wave_dot(0.0f, 0.0f, 500.0f, 500.0f, 19.9f, 0.0f, 0.0f, -500.0f);
    assert(late_far_dot > 0.0f);
    // NaN inputs rejected cleanly
    assert(holomessiah_wave_dot(std::nanf(""), 0.0f, 500.0f, 500.0f, 5.0f, 50.0f, 0.0f, 497.5f) < 0.0f);

    // Blocked rival capitals / non-War cities are NEVER touched (no f762=1, no Swarm VFX, no ForceChange).
    assert(holomessiah_should_affect_city(false, false, near_dot));
    assert(!holomessiah_should_affect_city(false, true, near_dot));  // blocked capital / non-War city skipped
    assert(!holomessiah_should_affect_city(true, false, near_dot));  // own city skipped
    assert(!holomessiah_should_affect_city(false, false, far_dot));  // outside expanding wave cap
}

static void test_pass2_civ_and_rivals_fixes()
{
    using namespace civ_rivals_logic;

    // #303 #3: AssignFreeCommRelPanel / AssignCommRelPanel 4-slot bounds & Guest own-civ exclusion
    assert(comm_rel_panel_slot_allowed(0, false, false));
    assert(comm_rel_panel_slot_allowed(3, true, false));
    assert(!comm_rel_panel_slot_allowed(4, false, false)); // OOB write onto mpProgressBarC0 (+0xC0) blocked
    assert(!comm_rel_panel_slot_allowed(-1, false, false));
    assert(!comm_rel_panel_slot_allowed(1, true, true));   // Guest's own civ excluded
    const bool full_slots[4] = {true, true, true, true};
    const bool one_free[4] = {true, false, true, true};
    assert(!comm_rel_panel_has_free_slot(full_slots));
    assert(comm_rel_panel_has_free_slot(one_free));

    // #278 #10 + Guardrail #4: CalculateRelationshipAbsolute (+0x89) spoof strictly one Guest/reserved vs NPC
    assert(rel_calc_abs_spoof_side(true, true, false, false) == 1);  // Guest vs NPC -> spoof A
    assert(rel_calc_abs_spoof_side(false, false, true, true) == 2);  // NPC vs Guest -> spoof B
    assert(rel_calc_abs_spoof_side(true, true, true, true) == 0);    // Guest1 vs Guest2 PvP -> NEVER spoof
    assert(rel_calc_abs_spoof_side(false, true, true, true) == 0);   // Host vs Guest PvP -> NEVER spoof
    assert(rel_calc_abs_spoof_side(true, true, false, true) == 0);   // Guest vs Host PvP -> NEVER spoof
    assert(rel_calc_abs_spoof_side(false, true, false, false) == 0); // Host vs NPC -> native +0x89=1
    assert(rel_calc_abs_spoof_side(false, false, false, false) == 0);// NPC vs NPC -> untouched

    // #278 #11: Raised kCapitalSwProtectRadius >= 155 m and expanded blocked capital SW damage types
    assert(kCapitalSwProtectRadius >= 155.0f);
    std::array<PlayerNation, kMaxPlayers> nations{};
    nations[0] = {0, 0x100u, {0.0f, 0.0f, 0.0f}, 3000.0f, true};
    nations[1] = {1, 0x200u, {500.0f, 0.0f, 0.0f}, 3000.0f, true};
    assert(superweapon_blocked_by_capital(0, 0, true, {350.0f, 0.0f, 0.0f}, nations));  // 150 m <= 155 m blocked
    assert(!superweapon_blocked_by_capital(0, 0, true, {340.0f, 0.0f, 0.0f}, nations)); // 160 m > 155 m allowed
    for (int t : {0x4, 0xB, 0xC, 0xD, 0xE, 0x10}) {
        assert(is_capital_blocked_sw_damage_type(t));
        assert(pvp_damage_gate(0, 1, true, true, t) == CombatGate::Block);
        assert(pvp_damage_gate(255, 1, false, true, t) == CombatGate::Block);
    }
    assert(!is_capital_blocked_sw_damage_type(0));
    assert(pvp_damage_gate(0, 1, true, true, 0) == CombatGate::Allow);

    // #278 #13: CMD_BUYCITY discrete bid tiers (32k/24k/16k/8k/4k), acceptance floor & BuyCityUnder/Over diplo
    {
        auto b_fair = validate_buy_city_bid(16000.0f, 16000.0f);
        assert(b_fair.accepted && std::fabs(b_fair.charge - 16000.0f) < 0.5f && b_fair.diplo_event == 0u);

        auto b_under = validate_buy_city_bid(16000.0f, 17000.0f); // within [real-1200, real-120)
        assert(b_under.accepted && std::fabs(b_under.charge - 16000.0f) < 0.5f &&
               b_under.diplo_event == kEventBuyCityUnder && b_under.diplo_scale < 0.0f);

        auto b_reject = validate_buy_city_bid(8000.0f, 16000.0f); // below real-1200
        assert(!b_reject.accepted);

        auto b_over = validate_buy_city_bid(24000.0f, 16000.0f); // >= real+1200
        assert(b_over.accepted && std::fabs(b_over.charge - 24000.0f) < 0.5f &&
               b_over.diplo_event == kEventBuyCityOver && b_over.diplo_scale > 0.0f);

        auto b_spoof = validate_buy_city_bid(15000.0f, 16000.0f); // non-discrete spoofed wire price rejected
        assert(!b_spoof.accepted);

        auto b_zero = validate_buy_city_bid(0.0f, 14500.0f); // legacy/debug 0.0f pays real_price
        assert(b_zero.accepted && std::fabs(b_zero.charge - 14500.0f) < 0.5f && b_zero.diplo_event == 0u);
    }

    // #302 #24: All 9 Civ draft specs match retail EP1 vehicle design IDs (0x0147496C)
    {
        const auto& specs = civ_draft_specs();
        int sea_cnt = 0, air_cnt = 0, land_cnt = 0;
        for (const auto& sp : specs) {
            if (sp.kind != 1)
                continue;
            int loco = vehicle_design_loco(sp.design_id);
            if (loco == 0) land_cnt++;
            else if (loco == 1) sea_cnt++;
            else if (loco == 2) air_cnt++;
            assert(vehicle_design_specialty(sp.design_id) >= 0);
        }
        assert(land_cnt == 3 && sea_cnt == 3 && air_cnt == 3);
    }

    // #302 #27: Spice geyser hostile takeover & economic order 11 gating
    assert(is_hostile_vehicle_order(11));
    assert(geyser_hostile_takeover_blocked(0, 1, false, false));  // Peace PvP blocked
    assert(!geyser_hostile_takeover_blocked(0, 1, true, false));  // War PvP allowed
    assert(geyser_hostile_takeover_blocked(0, -1, false, true));  // Offline-reserved blocked for player
    assert(!geyser_hostile_takeover_blocked(0, -1, false, false));// NPC geyser allowed
    assert(!geyser_hostile_takeover_blocked(-1, 1, false, false));// NPC attacking Guest geyser allowed

    // #320 #7: StealEnemySpiceGeyser Easy-mode protection helper
    assert(steal_geyser_easy_protected(0, 1, 2));
    assert(steal_geyser_easy_protected(0, 2, 2));
    assert(!steal_geyser_easy_protected(0, 3, 2));
    assert(!steal_geyser_easy_protected(1, 1, 2)); // Normal difficulty not protected

    // #303 #4: Guest card swap supports blank/Wanderer (0) cards when guest_owns is true
    assert(should_swap_guest_card(true, 0u, 0x1111u));       // Guest owns blank card -> overwrite Host non-zero card
    assert(!should_swap_guest_card(true, 0x1111u, 0x1111u)); // Same card -> no-op
    assert(should_swap_guest_card(true, 0x2222u, 0x1111u));  // Different owned card -> swap
    assert(!should_swap_guest_card(false, 0u, 0x1111u));     // Without guest_owns, 0 means unknown -> keep
    assert(should_swap_guest_card(false, 0x2222u, 0x1111u)); // Non-zero card -> swap

    // #278 #10: Timed Guest DiploDervish floor applies cleanly without permanent kRelDelta and expires naturally
    {
        bool exp = false;
        assert(std::fabs(apply_diplo_dervish_floor_score(true, 10.0, 100.0, -6.0f, 3.5f, 3.0f, &exp) - 3.5f) < 1e-4f);
        assert(!exp);
        assert(std::fabs(apply_diplo_dervish_floor_score(true, 10.0, 100.0, 7.0f, 3.5f, 3.0f, &exp) - 7.0f) < 1e-4f);
        assert(!exp);
        assert(std::fabs(apply_diplo_dervish_floor_score(true, 10.0, 100.0, -6.0f, 0.0f, 3.0f, &exp) - 3.0f) < 1e-4f);
        assert(!exp);
        assert(std::fabs(apply_diplo_dervish_floor_score(true, 101.0, 100.0, -6.0f, 3.5f, 3.0f, &exp) - (-6.0f)) < 1e-4f);
        assert(exp);
        assert(std::fabs(apply_diplo_dervish_floor_score(false, 10.0, 100.0, -6.0f, 3.5f, 3.0f, &exp) - (-6.0f)) < 1e-4f);
        assert(!exp);
    }
}

static void test_pass3_civ_and_rivals_fixes()
{
    printf("test_pass3_civ_and_rivals_fixes\n");

    // Pass 3 TC-03: Backward-compatible TMV1 moved-turrets tail, existing-turret cap, and $0 move spend/refund math
    {
        PlannerSyncMsg m;
        m.ci = 2;
        m.turret_delta = 0;
        m.net_spend = 0.0f;
        m.added_turrets.push_back({10.f, 20.f, 30.f});
        m.moved_turrets.push_back({{1.f, 2.f, 3.f}, {4.f, 5.f, 6.f}});
        m.moved_turrets.push_back({{7.f, 8.f, 9.f}, {11.f, 12.f, 13.f}});

        net::Writer w;
        write_planner_sync(w, m);
        net::Reader r(w.data.data(), w.data.size());
        assert(r.u8() == kCmdPlannerSync);
        PlannerSyncMsg dec;
        assert(read_planner_sync(r, dec));
        assert(dec.ci == 2 && dec.turret_delta == 0);
        assert(dec.added_turrets.size() == 1u);
        assert(dec.moved_turrets.size() == 2u);
        assert(std::fabs(dec.moved_turrets[0].from.x - 1.f) < 1e-4f &&
               std::fabs(dec.moved_turrets[0].to.z - 6.f) < 1e-4f);
        assert(std::fabs(dec.moved_turrets[1].from.y - 8.f) < 1e-4f &&
               std::fabs(dec.moved_turrets[1].to.x - 11.f) < 1e-4f);

        // Legacy packet without TMV1 tail decodes cleanly with moved_turrets empty.
        PlannerSyncMsg leg;
        leg.ci = 1;
        net::Writer lw;
        write_planner_sync(lw, leg);
        net::Reader lr(lw.data.data(), lw.data.size());
        assert(lr.u8() == kCmdPlannerSync);
        PlannerSyncMsg leg_dec;
        assert(read_planner_sync(lr, leg_dec));
        assert(leg_dec.moved_turrets.empty());

        // Corrupt TMV1 tail (count > 32) rejected.
        net::Writer bad;
        write_planner_sync(bad, leg);
        bad.u32(kPlannerTurretMoveMagic);
        bad.u8(33);
        net::Reader br(bad.data.data(), bad.data.size());
        assert(br.u8() == kCmdPlannerSync);
        PlannerSyncMsg bad_dec;
        assert(!read_planner_sync(br, bad_dec));

        // Moved turret cap prevents spoofed payloads from minting free turrets.
        assert(cap_moved_turrets(10, 2) == 2);
        assert(cap_moved_turrets(2, 5) == 2);
        assert(cap_moved_turrets(3, 0) == 0);

        // Moving 2 turrets leaves turrets_removed_ok == 0 and turrets_added_ok == 0 -> $0 on Easy/Normal/Hard!
        assert(std::fabs(authoritative_planner_net_spend(0.0f, 0.0f, 0.0f)) < 1e-4f);
        // Genuine sell + buy on Normal (0.75) and Hard (0.50) still enforces +$125 / +$250 spread.
        assert(std::fabs(authoritative_planner_net_spend(0.0f, 500.0f, 375.0f) - 125.0f) < 1e-4f);
        assert(std::fabs(authoritative_planner_net_spend(0.0f, 500.0f, 250.0f) - 250.0f) < 1e-4f);
    }

    // Pass 3 TC-04: Pending trade prompt sweep covers timeout, disconnect, owner change, dead city, and missing vehicle
    {
        // Active valid prompt with proposing vehicle -> keep
        assert(!should_expire_trade_prompt(10.0, 9.0, 189.0, false, true, true, true, true));
        // Within 2s creation grace without vehicle yet -> keep
        assert(!should_expire_trade_prompt(10.5, 9.0, 189.0, false, true, true, true, false));
        // Past 2s creation grace with proposing vehicle dead/reordered -> expire
        assert(should_expire_trade_prompt(12.0, 9.0, 189.0, false, true, true, true, false));
        // Responded prompt whose proposing vehicle died before consuming -> expire immediately
        assert(should_expire_trade_prompt(10.0, 9.0, 15.0, true, true, true, true, false));
        // Timed out -> expire
        assert(should_expire_trade_prompt(190.0, 9.0, 189.0, false, true, true, true, true));
        // Disconnected target player -> expire
        assert(should_expire_trade_prompt(10.0, 9.0, 189.0, false, false, true, true, true));
        // Dead target city or owner changed -> expire
        assert(should_expire_trade_prompt(10.0, 9.0, 189.0, false, true, false, true, true));
        assert(should_expire_trade_prompt(10.0, 9.0, 189.0, false, true, true, false, true));

        // Slot reset strictly requires exact pointer match (never clobbers Host's live cCommEvent)
        int guest_city = 1, host_city = 2;
        assert(can_reset_sender_trade_slot(&guest_city, &guest_city));
        assert(!can_reset_sender_trade_slot(&host_city, &guest_city));
        assert(!can_reset_sender_trade_slot(nullptr, &guest_city));
        assert(!can_reset_sender_trade_slot(&guest_city, nullptr));
    }

    // Pass 3 TC-05: DiploDervish bypass reads true unfloored score while gameplay/UI/AI keeps the floor
    {
        bool exp = false;
        // Gameplay/UI/AI (bypass=false) still sees the temporary +3.5 floor on a -5.0 hostile NPC.
        float floored = effective_diplo_dervish_score(false, true, 10.0, 100.0, -5.0f, 3.5f, 3.0f, &exp);
        assert(std::fabs(floored - 3.5f) < 1e-4f && !exp);

        // Diplomacy sync / rel_set / Influence (bypass=true) sees raw -5.0 without expiring timer or poisoning g_npc_rels.
        float unfloored = effective_diplo_dervish_score(true, true, 10.0, 100.0, -5.0f, 3.5f, 3.0f, &exp);
        assert(std::fabs(unfloored - (-5.0f)) < 1e-4f && !exp);

        // Feeding unfloored value into NpcRelTable produces zero ReadBack and zero phantom Influence!
        NpcRelationTable tbl;
        tbl.ensure_npc(0x5555u, -5.0f);
        auto init_r = tbl.sync_native_slot(0x5555u, 1, -5.0f);
        assert(init_r.action == NativeSyncAction::ReadInit && init_r.influence_award == 0);
        auto sync_r = tbl.sync_native_slot(0x5555u, 1, unfloored);
        assert(sync_r.action == NativeSyncAction::None && sync_r.influence_award == 0);
        // SmoothOver works on true -5.0 hostile score even while DiploDervish floor is active.
        float nv = 0.0f;
        assert(tbl.apply_smooth_over(0x5555u, 1, kNpcRelStep, &nv));
        assert(std::fabs(nv - (-5.0f + kNpcRelStep)) < 1e-4f);
    }

    // Strict weak ordering in select_base_nation across all 6 permutations of threshold-spaced candidates
    {
        std::vector<BaseCandidate> base = {
            {0x2003u, {10.00000f, 0.f, 0.f}, 1, 10, false, true, 0},
            {0x2002u, {10.00075f, 0.f, 0.f}, 1, 10, false, true, 1},
            {0x2001u, {10.00150f, 0.f, 0.f}, 1, 10, false, true, 2},
        };
        std::vector<int> perm = {0, 1, 2};
        uint32_t expected_near = 0, expected_mid = 0, expected_far = 0;
        bool first = true;
        do {
            std::vector<BaseCandidate> c = {base[perm[0]], base[perm[1]], base[perm[2]]};
            uint32_t pn = select_base_nation({0.f, 0.f, 0.f}, c, rivals::BaseDistance::Near);
            uint32_t pm = select_base_nation({0.f, 0.f, 0.f}, c, rivals::BaseDistance::Middle);
            uint32_t pf = select_base_nation({0.f, 0.f, 0.f}, c, rivals::BaseDistance::Far);
            if (first) {
                expected_near = pn;
                expected_mid = pm;
                expected_far = pf;
                first = false;
            } else {
                assert(pn == expected_near);
                assert(pm == expected_mid);
                assert(pf == expected_far);
            }
        } while (std::next_permutation(perm.begin(), perm.end()));
        assert(expected_near == 0x2003u && expected_mid == 0x2002u && expected_far == 0x2001u);
    }
}

static void test_pass4_ver_game_01_swap_ledger_borrow_unwind()
{
    // VER-GAME-01: SwToolsBorrow registers a swap_ledger undo entry that removes its pointer from
    // active borrows on SEH unwind without dereferencing the unwound stack frame, and closes cleanly on normal exit.
    struct FakeBorrow {
        uint32_t tools[3] = {1, 2, 3};
        uint32_t timers[3] = {4, 5, 6};
    };
    static std::vector<void*> active_borrows;
    active_borrows.clear();
    auto undo_reg = [](void* p, uintptr_t) {
        auto it = std::find(active_borrows.begin(), active_borrows.end(), p);
        if (it != active_borrows.end())
            active_borrows.erase(it);
    };
    auto undo_u32 = [](void* p, uintptr_t v) { *(uint32_t*)p = (uint32_t)v; };

    swapledger::Ledger<32> ledger;
    uint32_t civ_tools[3] = {10, 11, 12};
    uint32_t civ_timers[3] = {20, 21, 22};

    // Case 1: SEH unwind skips ~SwToolsBorrow -> ledger.tick() restores tools, timers, and removes pointer.
    {
        FakeBorrow guard;
        size_t mark = ledger.open(undo_u32, &civ_tools[0], 10, "tools[0]");
        ledger.open(undo_u32, &civ_tools[1], 11, "tools[1]");
        ledger.open(undo_u32, &civ_tools[2], 12, "tools[2]");
        civ_tools[0] = 99;
        size_t mark_timers = ledger.open(undo_u32, &civ_timers[0], 20, "timers[0]");
        ledger.open(undo_u32, &civ_timers[1], 21, "timers[1]");
        ledger.open(undo_u32, &civ_timers[2], 22, "timers[2]");
        civ_timers[0] = 88;
        active_borrows.push_back(&guard);
        ledger.open(undo_reg, &guard, 0, "borrow reg");
        (void)mark;
        (void)mark_timers;
        // Simulate SEH unwind: guard goes out of scope WITHOUT calling close() or erasing active_borrows.
    }
    assert(active_borrows.size() == 1);
    unsigned undone = ledger.tick();
    assert(undone == 7);
    assert(active_borrows.empty());
    assert(civ_tools[0] == 10 && civ_timers[0] == 20);

    // Case 2: Normal return closes 4 entries at mark_timers + 3 at mark (tools+timers), and 4 entries when only one active.
    for (int mode = 0; mode < 3; ++mode) {
        const bool do_tools = (mode == 0 || mode == 2);
        const bool do_timers = (mode == 1 || mode == 2);
        FakeBorrow guard;
        size_t mark = 0, mark_timers = 0;
        if (do_tools) {
            mark = ledger.open(undo_u32, &civ_tools[0], 10, "tools[0]");
            ledger.open(undo_u32, &civ_tools[1], 11, "tools[1]");
            ledger.open(undo_u32, &civ_tools[2], 12, "tools[2]");
        }
        if (do_timers) {
            mark_timers = ledger.open(undo_u32, &civ_timers[0], 20, "timers[0]");
            ledger.open(undo_u32, &civ_timers[1], 21, "timers[1]");
            ledger.open(undo_u32, &civ_timers[2], 22, "timers[2]");
        }
        active_borrows.push_back(&guard);
        ledger.open(undo_reg, &guard, 0, "borrow reg");
        // Normal dtor cleanup
        active_borrows.erase(std::find(active_borrows.begin(), active_borrows.end(), &guard));
        if (do_timers)
            ledger.close(mark_timers, 4);
        if (do_tools)
            ledger.close(mark, do_timers ? 3 : 4);
        assert(ledger.n == 0 && active_borrows.empty());
    }
}

// Exercise the actual civ_rivals.cpp store callbacks (load_saved_nations_from_store, save_nations_to_store)
// with production StoreHost, NationMemory codec, and owner marker updates.
namespace civ_rivals_store_harness {
namespace net {
using ::net::Reader;
using ::net::Writer;
enum class Role { None, Host, Client };
} // namespace net
struct FakePlayer {
    uint8_t id = 0;
    std::string name;
};
struct FakeSession {
    net::Role current = net::Role::Host;
    std::vector<FakePlayer> roster{{0, "Host"}, {1, "Guest"}};
    net::Role role() const { return current; }
    const std::vector<FakePlayer>& players() const { return roster; }
};
static FakeSession g_sess;
struct {
    FakeSession* sess = &g_sess;
} C;
struct FakeHost {
    void log(int, int, const char*, ...) {}
};
static FakeHost g_log, *H = &g_log;
static constexpr int M = 1, SK_INFO = 0;
namespace modes {
static constexpr uint32_t kCiv = 4;
static constexpr uint32_t kMenu = 1;
} // namespace modes
namespace game {
static uint32_t g_mode = modes::kCiv;
[[maybe_unused]] static uint32_t mode_id() { return g_mode; }
} // namespace game
static const std::string kGuestKey = "s:fffffffffffffffe";
static std::string g_guest_key = kGuestKey;
static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }
namespace store {
static pstore::StoreHost active;
static pstore::Store* world() { return active.open ? &active.cur : nullptr; }
static uint32_t serial() { return active.serial; }
static std::string world_name() { return active.open ? active.cur.world : ""; }
static std::string key_of(uint8_t id) { return id ? g_guest_key : "host"; }
static void mark_owners(pstore::Store& s, const char* marker, const std::vector<std::string>& keys, int64_t now)
{
    pstore::Store::CollectScope scope(s);
    std::map<std::string, std::string> owners;
    for (const auto& k : keys)
        if (pstore::key_ok(k) && k != "host")
            owners[k] = "";
    if (C.sess && is_host()) {
        for (const auto& p : C.sess->players()) {
            std::string pk = key_of(p.id);
            if (!pstore::key_ok(pk))
                continue;
            s.protect_player(pk);
            if (auto it = owners.find(pk); it != owners.end())
                it->second = p.name;
        }
    }
    s.mark_owners(marker, owners, now);
}
} // namespace store
static bool g_fix_civ_rejoin_nation = true;
static NationMemory g_saved_nations;
static uint32_t g_saved_store_serial = 0;
#define CIV_RIVALS_STORE_ONLY
#include "civ_rivals.cpp"
#undef CIV_RIVALS_STORE_ONLY
} // namespace civ_rivals_store_harness

// BUG-2232: saving a Civ campaign outside a host session (or with a cold/unauthorized cache) must not erase
// persisted rival nation claims or owner markers; authorized empty snapshots and host Save & Quit still persist.
static void test_saved_nations_store_authority_bug2232()
{
    using namespace civ_rivals_store_harness;
    namespace st = civ_rivals_store_harness::store;
    namespace gm = civ_rivals_store_harness::game;

    int fail = 0;
    auto ck = [&](bool cond, const char* desc) {
        if (!cond) {
            printf("  FAIL BUG-2232: %s\n", desc);
            ++fail;
        }
    };

    const std::string slot_a = "game1/planet.spo";
    const std::string slot_b = "game2/planet.spo";
    std::map<std::string, std::string> disk;
    auto noop = [](auto&&...) {};
    auto read_fn = [&](const std::string& w, std::string& out) {
        auto it = disk.find(w);
        if (it == disk.end())
            return pstore::Got::Missing;
        out = it->second;
        return pstore::Got::Text;
    };
    auto save_as = [&](const std::string& slot, civ_rivals_store_harness::net::Role role, bool run_opened = true,
                       bool reset_host = true) {
        auto& h = st::active;
        if (reset_host) {
            h = {};
            reset_saved_nations_store_authority(true);
        }
        g_sess.current = role;
        bool ok = h.after_save(
            slot, "planet.spo", role == civ_rivals_store_harness::net::Role::Client, false, 3.0, true, read_fn, noop,
            noop, noop, noop,
            [&]() {
                if (run_opened)
                    load_saved_nations_from_store();
            },
            [&]() { save_nations_to_store(h.cur, 3); },
            [&]() {
                std::string text;
                auto prep = h.prepare_write(false, disk.count(h.cur.world) != 0, 3, text);
                if (prep != pstore::StoreHost::WritePrep::Ready)
                    return prep == pstore::StoreHost::WritePrep::SkipEmpty;
                return h.write_sync(text, [&](const std::string& dst, const std::string& data) {
                    disk[dst] = data;
                    return true;
                });
            });
        ck(ok == (role != civ_rivals_store_harness::net::Role::Client), "after_save return matches client/non-client");
    };
    auto inspect = [&](const std::string& slot, size_t& claims_out, bool& has_guest_out, bool& has_marker_out,
                       uint16_t* ver_out = nullptr) -> bool {
        auto it = disk.find(slot);
        if (it == disk.end())
            return false;
        pstore::Store parsed;
        if (parsed.parse(it->second, slot) != pstore::Parsed::Ok)
            return false;
        const pstore::Record* r = parsed.get_world("civ.rivals_nations");
        if (!r) {
            claims_out = 0;
            has_guest_out = false;
            has_marker_out = parsed.get(kGuestKey, "civ.rivals_nation") != nullptr;
            if (ver_out)
                *ver_out = 0;
            return true;
        }
        if (ver_out)
            *ver_out = r->ver;
        has_marker_out = parsed.get(kGuestKey, "civ.rivals_nation") != nullptr;
        if (r->ver != 1)
            return true;
        ::net::Reader rd(r->data.data(), r->data.size());
        NationMemory loaded;
        if (!read_saved_nations(rd, loaded))
            return false;
        claims_out = loaded.by_key.size();
        has_guest_out = loaded.has(kGuestKey);
        return true;
    };

    // Baseline: Host saves co-op Civ with 1 guest claim + owner marker.
    disk.clear();
    gm::g_mode = modes::kCiv;
    g_saved_nations.clear();
    g_saved_nations.remember(kGuestKey, 64, {1, 2, 3}, 1, true, true);
    save_as(slot_a, civ_rivals_store_harness::net::Role::Host);
    const std::string baseline = disk[slot_a];
    size_t claims = 99;
    bool has_guest = false, has_marker = false;
    ck(inspect(slot_a, claims, has_guest, has_marker) && claims == 1 && has_guest && has_marker,
       "baseline host save persists claim and marker");

    // 1. Solo (Role::None) fresh reload in kCiv and save: MUST preserve claim and marker!
    disk[slot_a] = baseline;
    gm::g_mode = modes::kCiv;
    g_saved_nations.clear();
    save_as(slot_a, civ_rivals_store_harness::net::Role::None);
    ck(inspect(slot_a, claims, has_guest, has_marker) && claims == 1 && has_guest && has_marker,
       "solo save in kCiv preserves persisted claim and owner marker");

    // 2. Host (Role::Host) fresh reload in kCiv and save: retains claim and marker.
    disk[slot_a] = baseline;
    gm::g_mode = modes::kCiv;
    g_saved_nations.clear();
    save_as(slot_a, civ_rivals_store_harness::net::Role::Host);
    ck(inspect(slot_a, claims, has_guest, has_marker) && claims == 1 && has_guest && has_marker,
       "host reload preserves persisted claim and owner marker");

    // 3. Client (Role::Client) save: skipped, claim and marker survive.
    disk[slot_a] = baseline;
    gm::g_mode = modes::kCiv;
    g_saved_nations.clear();
    save_as(slot_a, civ_rivals_store_harness::net::Role::Client);
    ck(inspect(slot_a, claims, has_guest, has_marker) && claims == 1 && has_guest && has_marker,
       "client save is skipped and preserves persisted claim and marker");

    // 4. Cold unauthorized host cache (opened callback skipped) in kCiv: MUST NOT erase persisted claim!
    disk[slot_a] = baseline;
    gm::g_mode = modes::kCiv;
    g_saved_nations.clear();
    save_as(slot_a, civ_rivals_store_harness::net::Role::Host, /*run_opened=*/false);
    ck(inspect(slot_a, claims, has_guest, has_marker) && claims == 1 && has_guest && has_marker,
       "cold unauthorized host cache does not overwrite persisted claim");

    // 5. Authorized host explicit deletion in kCiv: writes 0 claims and clears owner marker.
    disk[slot_a] = baseline;
    gm::g_mode = modes::kCiv;
    g_saved_nations.clear();
    save_as(slot_a, civ_rivals_store_harness::net::Role::Host);
    g_saved_nations.clear(); // Intentional deletion while authorized on the open store.
    save_as(slot_a, civ_rivals_store_harness::net::Role::Host, true, /*reset_host=*/false);
    ck(inspect(slot_a, claims, has_guest, has_marker) && claims == 0 && !has_guest && !has_marker,
       "authorized explicit deletion in kCiv clears claim and marker");

    // 6. Host Save & Quit AFTER mode change (kCiv -> kMenu): both non-empty claim AND explicit deletion persist!
    disk[slot_a] = baseline;
    gm::g_mode = modes::kCiv;
    g_saved_nations.clear();
    save_as(slot_a, civ_rivals_store_harness::net::Role::Host);
    // Add second claim, switch mode to kMenu, Save & Quit on the already-open store.
    const std::string kGuest2 = "s:fffffffffffffffd";
    g_saved_nations.remember(kGuest2, 65, {4, 5, 6}, 2, true, true);
    gm::g_mode = modes::kMenu;
    save_as(slot_a, civ_rivals_store_harness::net::Role::Host, true, /*reset_host=*/false);
    ck(inspect(slot_a, claims, has_guest, has_marker) && claims == 2 && has_guest && has_marker,
       "host Save & Quit after mode change persists updated claims");

    // Explicit deletion followed by Save & Quit after mode change.
    g_saved_nations.clear();
    gm::g_mode = modes::kMenu;
    save_as(slot_a, civ_rivals_store_harness::net::Role::Host, true, /*reset_host=*/false);
    ck(inspect(slot_a, claims, has_guest, has_marker) && claims == 0 && !has_guest && !has_marker,
       "host Save & Quit after mode change persists authorized empty deletion");

    // 7. Future-version (ver=2) and undecodable v1 records on disk must not be overwritten by host reload.
    {
        pstore::Store fut;
        fut.reset(slot_a);
        fut.put_world("civ.rivals_nations", 2, {1, 2, 3, 4});
        fut.mark_owners("civ.rivals_nation", {{kGuestKey, "Guest"}}, 1);
        disk[slot_a] = fut.text();
        gm::g_mode = modes::kCiv;
        g_saved_nations.clear();
        save_as(slot_a, civ_rivals_store_harness::net::Role::Host);
        uint16_t ver = 0;
        ck(inspect(slot_a, claims, has_guest, has_marker, &ver) && ver == 2 && has_marker,
           "unknown record version is preserved untouched");
    }
    {
        pstore::Store bad;
        bad.reset(slot_a);
        bad.put_world("civ.rivals_nations", 1, {0xFF, 0xFF});
        bad.mark_owners("civ.rivals_nation", {{kGuestKey, "Guest"}}, 1);
        disk[slot_a] = bad.text();
        gm::g_mode = modes::kCiv;
        g_saved_nations.clear();
        save_as(slot_a, civ_rivals_store_harness::net::Role::Host);
        pstore::Store parsed;
        ck(parsed.parse(disk[slot_a], slot_a) == pstore::Parsed::Ok &&
           parsed.get_world("civ.rivals_nations") &&
           parsed.get_world("civ.rivals_nations")->data == std::vector<uint8_t>({0xFF, 0xFF}) &&
           parsed.get(kGuestKey, "civ.rivals_nation") != nullptr,
           "undecodable v1 record is preserved untouched");
    }

    // 7b. Ending a host session then saving solo in the same open Civ campaign preserves persisted claims.
    {
        disk[slot_a] = baseline;
        gm::g_mode = modes::kCiv;
        g_saved_nations.clear();
        save_as(slot_a, civ_rivals_store_harness::net::Role::Host);
        g_saved_nations.clear();
        reset_saved_nations_store_authority(true);
        save_as(slot_a, civ_rivals_store_harness::net::Role::None, true, /*reset_host=*/false);
        ck(inspect(slot_a, claims, has_guest, has_marker) && claims == 1 && has_guest && has_marker,
           "solo save after ending host session preserves persisted claim and marker");
    }

    // 8. Switching slots A -> B (same planet name) must not leak A's rival nation claims into B.
    {
        disk.clear();
        disk[slot_a] = baseline;
        gm::g_mode = modes::kCiv;
        g_saved_nations.clear();
        save_as(slot_a, civ_rivals_store_harness::net::Role::Host);
        // Save opens B without reset_state firing first.
        save_as(slot_b, civ_rivals_store_harness::net::Role::Host, true, /*reset_host=*/false);
        // B had no nation claims; must remain absent (not inherit A's guest claim).
        ck(disk.count(slot_b) == 0 || (inspect(slot_b, claims, has_guest, has_marker) && claims == 0 && !has_guest && !has_marker),
           "slot switch A -> B does not copy A's rival nation claims into B");
    }

    assert(fail == 0);
}

// BUG-2238: At the 32-nation record limit, nation encoding, specialty masks (0x53 / 0x4C), and
// civ.rivals_nation owner markers must all come from the same bounded ordered selection, prioritizing
// live assignments, preserving both flags per row at either sort extreme, supporting reconnect, and
// reflecting intentional deletion cleanly after parse.
static void test_nation_record_limit_and_markers_bug2238()
{
    printf("test_nation_record_limit_and_markers_bug2238\n");
    using namespace civ_rivals_store_harness;
    namespace st = civ_rivals_store_harness::store;
    namespace gm = civ_rivals_store_harness::game;

    int fail = 0;
    auto ck = [&](bool cond, const char* msg) {
        if (!cond) {
            printf("  FAIL BUG-2238: %s\n", msg);
            fail++;
        }
    };

    const std::string slot = "game1/planet.spo";
    std::string disk;
    auto noop = [](auto&&...) {};
    auto read_fn = [&](const std::string&, std::string& out) {
        if (disk.empty())
            return pstore::Got::Missing;
        out = disk;
        return pstore::Got::Text;
    };
    auto make_key = [](int i) {
        char b[32];
        snprintf(b, sizeof b, "s:%016x", i);
        return std::string(b);
    };
    auto save_host = [&](int64_t now_ts, bool reset_host) -> bool {
        auto& h = st::active;
        if (reset_host) {
            h = {};
            reset_saved_nations_store_authority(true);
        }
        g_sess.current = civ_rivals_store_harness::net::Role::Host;
        return h.after_save(
            slot, "planet.spo", false, false, (double)now_ts, true, read_fn, noop, noop, noop, noop,
            []() { load_saved_nations_from_store(); },
            [&]() { save_nations_to_store(h.cur, now_ts); },
            [&]() {
                std::string text;
                auto prep = h.prepare_write(false, !disk.empty(), now_ts, text);
                if (prep != pstore::StoreHost::WritePrep::Ready)
                    return prep == pstore::StoreHost::WritePrep::SkipEmpty;
                return h.write_sync(text, [&](const std::string&, const std::string& data) {
                    disk = data;
                    return true;
                });
            });
    };

    auto run_case = [&](int hist_count, const std::string& guest_key, bool reverse_ages,
                        bool guest_picked, bool guest_locked, const char* label) {
        disk.clear();
        gm::g_mode = modes::kCiv;
        g_guest_key = guest_key;
        g_sess.roster = {{0, "Host"}, {1, "Guest"}};
        g_saved_nations.clear();
        st::active = {};
        reset_saved_nations_store_authority(true);

        // Seed `hist_count` historical keys with varied per-row specialty flag pairs (picked, locked)
        // and distinct store `seen` timestamps.
        std::map<std::string, SavedNation> expected_rows;
        for (int i = 1; i <= hist_count; i++) {
            const std::string k = make_key(100 + i);
            const bool picked = (i % 3 == 0);
            const bool locked = picked || (i % 2 == 0); // exercises (0,0), (0,1), and (1,1)
            const int8_t spec = (int8_t)(i % 3);
            const Vec3 pos{(float)i * 10.f, 20.f, 30.f};
            g_saved_nations.remember(k, (uint32_t)(1000 + i), pos, spec, picked, locked);
            expected_rows[k] = {(uint32_t)(1000 + i), pos, spec, picked, locked};
        }
        ck(save_host(50, true), label);
        for (int i = 1; i <= hist_count; i++) {
            const std::string k = make_key(100 + i);
            st::active.cur.players[k].seen = reverse_ages ? (100 + hist_count - i + 1) : (100 + i);
        }
        {
            std::string seeded;
            ck(st::active.cur.encode_checked(seeded), "seeded Civ store encodes cleanly");
            disk = seeded;
        }

        // Fresh host session loads historical claims, assigns live guest at either sort extreme, and saves.
        g_saved_nations.clear();
        const Vec3 guest_pos{777.f, 888.f, 999.f};
        const uint32_t guest_pol = 6400u;
        g_saved_nations.remember(guest_key, guest_pol, guest_pos, kCitySpecEconomic, guest_picked, guest_locked);
        expected_rows[guest_key] = {guest_pol, guest_pos, kCitySpecEconomic, guest_picked, guest_locked || guest_picked};
        ck(save_host(200, true), label);

        // Parse saved store from scratch and verify membership, both flags per row, and 1-to-1 owner markers!
        pstore::Store parsed;
        ck(parsed.parse(disk, slot) == pstore::Parsed::Ok, "parsed store is Ok");
        const pstore::Record* rec = parsed.get_world("civ.rivals_nations");
        ck(rec != nullptr && rec->ver == 1, "civ.rivals_nations v1 record present");
        ::net::Reader rd(rec->data.data(), rec->data.size());
        NationMemory loaded;
        ck(read_saved_nations(rd, loaded), "civ.rivals_nations decodes cleanly");

        const size_t expected_count = std::min<size_t>(32u, (size_t)(hist_count + 1));
        ck(loaded.by_key.size() == expected_count, label);
        ck(loaded.has(guest_key), label);

        // Exact 1-to-1 match between persisted non-host claims and civ.rivals_nation owner markers!
        std::set<std::string> claim_keys;
        for (const auto& [k, sv] : loaded.by_key) {
            if (k != "host")
                claim_keys.insert(k);
            auto exp_it = expected_rows.find(k);
            ck(exp_it != expected_rows.end(), "parsed key belongs to input set");
            if (exp_it != expected_rows.end()) {
                const SavedNation& exp = exp_it->second;
                ck(sv.pol_id == exp.pol_id && sv.cap_specialty == exp.cap_specialty, "pol_id and specialty preserved");
                ck(sv.starting_specialty_picked == exp.starting_specialty_picked,
                   "starting_specialty_picked flag aligned per row");
                ck(sv.spec_pick_locked == exp.spec_pick_locked, "spec_pick_locked flag aligned per row");
            }
        }
        auto mkeys = parsed.keys_with("civ.rivals_nation");
        std::set<std::string> marker_set(mkeys.begin(), mkeys.end());
        ck(claim_keys == marker_set, "civ.rivals_nation markers match persisted claims 1-to-1 (no orphan markers)");
        ck(marker_set.count(guest_key) == 1, "guest has matching owner marker");

        const std::string oldest_hist = make_key(100 + (reverse_ages ? hist_count : 1));
        if (hist_count == 32) {
            ck(!loaded.has(oldest_hist), "oldest historical key evicted at 32-nation limit");
            ck(marker_set.count(oldest_hist) == 0, "evicted historical key has no stale marker");
        } else {
            ck(loaded.has(oldest_hist) && marker_set.count(oldest_hist) == 1, "31 historical keys all retained");
        }

        // Reconnect verification after fresh reload from disk:
        // guest reclaims nation by pol_id and by capital position fallback, preserves both flags, and resolves by name!
        st::active = {};
        reset_saved_nations_store_authority(true);
        g_saved_nations.clear();
        st::active.tick(slot, "planet.spo", false, false, 300.0, true, read_fn, noop, noop, noop, noop);
        load_saved_nations_from_store();
        ck(g_saved_nations.has(guest_key), "reload restores guest nation claim");
        ck(g_saved_nations.specialty_picked(guest_key) == guest_picked, "reload preserves guest specialty_picked");
        ck(g_saved_nations.specialty_locked(guest_key) == (guest_locked || guest_picked),
           "reload preserves guest specialty_locked");
        std::vector<BaseCandidate> live_by_pol = {{guest_pol, guest_pos, 1}};
        ck(g_saved_nations.find_reclaim(guest_key, live_by_pol, {}) == guest_pol,
           "reconnecting guest reclaims saved nation by pol_id");
        std::vector<BaseCandidate> live_by_pos = {{9999u, {guest_pos.x + 5.f, guest_pos.y, guest_pos.z}, 1}};
        ck(g_saved_nations.find_reclaim(guest_key, live_by_pos, {}) == 9999u,
           "reconnecting guest reclaims saved nation by capital position fallback");
        ck(parsed.by_name("Guest", "s:1234567890abcdef") == std::vector<std::string>{guest_key},
           "owner marker preserves guest name lookup after reload");

        // Intentional deletion after parse:
        // 1) Delete only the guest row -> guest claim & marker both removed, remaining rows keep exact flags!
        g_saved_nations.by_key.erase(guest_key);
        ck(save_host(350, false), "intentional single-key deletion save succeeds");
        pstore::Store after_del1;
        ck(after_del1.parse(disk, slot) == pstore::Parsed::Ok, "store parses after single-key deletion");
        const pstore::Record* rec_del1 = after_del1.get_world("civ.rivals_nations");
        ck(rec_del1 != nullptr, "world record stays present with remaining claims");
        ::net::Reader rd_del1(rec_del1->data.data(), rec_del1->data.size());
        NationMemory loaded_del1;
        ck(read_saved_nations(rd_del1, loaded_del1), "remaining claims decode cleanly");
        ck(!loaded_del1.has(guest_key) && after_del1.get(guest_key, "civ.rivals_nation") == nullptr,
           "deleted guest loses both claim and marker");
        ck(loaded_del1.by_key.size() == expected_count - 1, "remaining claim count decremented by 1");
        for (const auto& [k, sv] : loaded_del1.by_key) {
            const SavedNation& exp = expected_rows.at(k);
            ck(sv.starting_specialty_picked == exp.starting_specialty_picked &&
                   sv.spec_pick_locked == exp.spec_pick_locked,
               "remaining rows keep exact specialty flags after single-key deletion");
        }
        std::set<std::string> del1_claims, del1_markers;
        for (const auto& [k, _] : loaded_del1.by_key)
            if (k != "host")
                del1_claims.insert(k);
        for (const auto& k : after_del1.keys_with("civ.rivals_nation"))
            del1_markers.insert(k);
        ck(del1_claims == del1_markers, "markers match remaining claims after single-key deletion");

        // 2) Clear all claims -> 0 claims and 0 markers!
        g_saved_nations.clear();
        ck(save_host(400, false), "intentional full deletion save succeeds");
        pstore::Store after_clear;
        ck(after_clear.parse(disk, slot) == pstore::Parsed::Ok, "store parses after full deletion");
        const pstore::Record* rec_clear = after_clear.get_world("civ.rivals_nations");
        ck(rec_clear != nullptr, "world record present as empty v1 payload");
        ::net::Reader rd_clear(rec_clear->data.data(), rec_clear->data.size());
        NationMemory loaded_clear;
        ck(read_saved_nations(rd_clear, loaded_clear) && loaded_clear.by_key.empty(), "full deletion writes 0 claims");
        ck(after_clear.keys_with("civ.rivals_nation").empty(), "full deletion clears all owner markers");
    };

    // 31 and 32 historical keys, guest at BOTH sort extremes (first & last), both age orders, varied flags!
    for (int hist : {31, 32}) {
        run_case(hist, "s:fffffffffffffffe", false, false, true, "guest sorting last (forward ages, locked-only)");
        run_case(hist, "s:fffffffffffffffe", true, true, true, "guest sorting last (reverse ages, picked+locked)");
        run_case(hist, "s:0000000000000000", false, true, true, "guest sorting first (forward ages, picked+locked)");
        run_case(hist, "s:0000000000000000", true, false, false, "guest sorting first (reverse ages, neither flag)");
    }

    // Host entry ("host") + 31 historical keys + live guest = 33 candidates:
    // both "host" and guest survive, oldest historical key evicted, 31 markers match the 31 non-host claims.
    {
        disk.clear();
        gm::g_mode = modes::kCiv;
        g_guest_key = "s:fffffffffffffffe";
        g_sess.roster = {{0, "Host"}, {1, "Guest"}};
        g_saved_nations.clear();
        st::active = {};
        reset_saved_nations_store_authority(true);

        g_saved_nations.remember("host", 10u, {1.f, 2.f, 3.f}, kCitySpecMilitary, true, true);
        for (int i = 1; i <= 31; i++) {
            const std::string k = make_key(100 + i);
            g_saved_nations.remember(k, (uint32_t)(1000 + i), {(float)i, 2.f, 3.f}, (int8_t)(i % 3), (i % 3 == 0),
                                     (i % 2 == 0));
        }
        ck(save_host(50, true), "seed host + 31 historical claims");
        for (int i = 1; i <= 31; i++)
            st::active.cur.players[make_key(100 + i)].seen = 100 + i;
        std::string seeded;
        ck(st::active.cur.encode_checked(seeded), "seeded host + 31 claims encodes");
        disk = seeded;

        g_saved_nations.clear();
        g_saved_nations.remember(g_guest_key, 6400u, {9.f, 8.f, 7.f}, kCitySpecReligious, false, true);
        ck(save_host(200, true), "save host + 31 historical + live guest");

        pstore::Store parsed;
        ck(parsed.parse(disk, slot) == pstore::Parsed::Ok, "host+31+guest store parses");
        const pstore::Record* rec = parsed.get_world("civ.rivals_nations");
        ck(rec != nullptr, "host+31+guest world record present");
        ::net::Reader rd(rec->data.data(), rec->data.size());
        NationMemory loaded;
        ck(read_saved_nations(rd, loaded), "host+31+guest decodes");
        ck(loaded.by_key.size() == 32 && loaded.has("host") && loaded.has(g_guest_key),
           "host and live guest both retained at 32-nation cap");
        ck(!loaded.has(make_key(101)) && parsed.get(make_key(101), "civ.rivals_nation") == nullptr,
           "oldest historical key evicted from both claims and markers");
        ck(loaded.specialty_picked("host") && loaded.specialty_locked("host"), "host specialty flags preserved");
        ck(!loaded.specialty_picked(g_guest_key) && loaded.specialty_locked(g_guest_key),
           "guest specialty flags preserved alongside host");
        ck(parsed.get("host", "civ.rivals_nation") == nullptr && parsed.keys_with("civ.rivals_nation").size() == 31,
           "markers cover exact 31 non-host claims without marking host");
    }

    g_guest_key = kGuestKey;
    assert(fail == 0);
}

static void test_same_pass_civ_slot_reuse_bug2222()
{
    printf("test_same_pass_civ_slot_reuse_bug2222\n");
    int fail = 0;
    auto ck = [&](bool cond, const char* msg) {
        if (!cond) {
            printf("  FAIL BUG-2222: %s\n", msg);
            fail++;
        }
    };

    auto saved_fanout = lifecycle::fanout();
    lifecycle::fanout() = {};

    struct MockCityRef { void* p = nullptr; };
    struct MockTradePrompt { uint8_t target_pid = 0xFF; MockCityRef target_city{}; };
    struct MockNpcOffer { uint8_t target_pid = 0xFF; };
    struct MockDiploSpend { uint8_t from = 0; float amount = 0.0f; };
    struct MockCommAction { uint8_t from = 0; };
    struct MockNpcInf { uint8_t actor = 0; uint8_t rival_id = 0; };
    struct PendingNative {
        uint32_t world_serial = 0;
        uint32_t civ_epoch = 0;
        uint32_t pol = 0;
        std::vector<TradePromptClear> trade_clears;
    };

    static int city2_obj = 0;
    static std::vector<AwayGift> away_gifts;
    static std::vector<AwayDiploGift> away_diplo_gifts;
    static std::array<PlayerNation, kMaxPlayers> nations{};
    static std::array<float, kMaxPlayers> native_wealth{};
    static std::map<uint32_t, MockTradePrompt> trade_prompts;
    static std::map<uint32_t, MockNpcOffer> npc_offers;
    static double last_gift_inf_at[kMaxPlayers];
    static double last_allied_trade_inf_at[kMaxPlayers];
    static double last_trade_delivery_inf_at[kMaxPlayers];
    static double last_gift_pair_at[kMaxPlayers][kMaxPlayers];
    static int pending_spec[kMaxPlayers];
    static std::vector<MockDiploSpend> away_diplo_spends;
    static std::vector<MockCommAction> away_comm_actions;
    static std::vector<MockNpcInf> away_npc_infs;
    static std::map<std::pair<uint8_t, uint32_t>, double> npc_offer_cooldown;
    static std::vector<PendingNative> pending_native;
    static uint32_t cur_world_serial = 5, cur_civ_epoch = 2;
    static int native_trade_clears = 0;
    static int native_nation_clears = 0;

    auto player_of_pol = [](uint32_t pol) -> int {
        for (int i = 0; i < kMaxPlayers; i++)
            if (nations[i].assigned && nations[i].pol_id == pol)
                return i;
        return -1;
    };

    auto settle_leave = [&](uint8_t pid) {
        if (pid == 0 || pid >= kMaxPlayers)
            return;
        std::vector<TradePromptClear> clears;
        settle_player_departure_state(pid, away_gifts, away_diplo_gifts, nations, trade_prompts, npc_offers,
                                      last_gift_inf_at, last_allied_trade_inf_at, last_trade_delivery_inf_at,
                                      last_gift_pair_at, pending_spec[pid], away_diplo_spends, away_comm_actions,
                                      away_npc_infs, npc_offer_cooldown, clears);
        uint32_t pol = 0;
        if (nations[pid].assigned) {
            pol = nations[pid].pol_id;
            nations[pid] = PlayerNation{pid, 0, {}, 0.0f, false};
        }
        if (!clears.empty() || pol != 0)
            pending_native.push_back({cur_world_serial, cur_civ_epoch, pol, std::move(clears)});
    };

    auto flush_native = [&]() {
        auto batch = std::move(pending_native);
        pending_native.clear();
        for (const auto& item : batch) {
            if (item.world_serial != cur_world_serial || item.civ_epoch != cur_civ_epoch)
                continue;
            for (const auto& tc : item.trade_clears) {
                (void)tc;
                native_trade_clears++;
            }
            if (should_apply_deferred_leave_nation_cleanup(item.world_serial, cur_world_serial, item.civ_epoch,
                                                           cur_civ_epoch, item.pol, player_of_pol(item.pol))) {
                native_nation_clears++;
            }
        }
    };

    static std::function<void(uint8_t)> s_settle;
    static std::function<void()> s_flush;
    s_settle = settle_leave;
    s_flush = flush_native;

    lifecycle::HookReg h_sync("civ_rivals.player_leave_sync", lifecycle::kPlayerLeave, -30,
                              [](const lifecycle::Ctx& c) { s_settle(c.player); }, false);
    lifecycle::HookReg h_game("civ_rivals.player_leave_game",
                              lifecycle::kPlayerLeave | lifecycle::kPlayerJoin, -20,
                              [](const lifecycle::Ctx&) { s_flush(); }, true);

    auto seed_scenario = [&](bool also_outbound_from_2) {
        away_gifts.clear();
        away_diplo_gifts.clear();
        trade_prompts.clear();
        npc_offers.clear();
        away_diplo_spends.clear();
        away_comm_actions.clear();
        away_npc_infs.clear();
        npc_offer_cooldown.clear();
        pending_native.clear();
        cur_world_serial = 5;
        cur_civ_epoch = 2;
        native_trade_clears = 0;
        native_nation_clears = 0;
        lifecycle::fanout().game_queue.clear();
        lifecycle::fanout().pending.clear();

        for (int i = 0; i < kMaxPlayers; i++) {
            nations[i] = PlayerNation{(uint8_t)i, 0, {}, 0.0f, false};
            native_wealth[i] = 0.0f;
            last_gift_inf_at[i] = -100.0;
            last_allied_trade_inf_at[i] = -100.0;
            last_trade_delivery_inf_at[i] = -100.0;
            pending_spec[i] = -1;
            for (int j = 0; j < kMaxPlayers; j++)
                last_gift_pair_at[i][j] = -1000.0;
        }
        nations[1] = PlayerNation{1, 0x1111u, {}, 3000.0f, true};
        nations[2] = PlayerNation{2, 0x2222u, {}, 1000.0f, true};
        nations[3] = PlayerNation{3, 0x3333u, {}, 1000.0f, true};
        native_wealth[1] = 3000.0f;
        native_wealth[2] = 1000.0f;
        native_wealth[3] = 1000.0f;

        // Reserve 500 Sporebucks from slot 1 to slot 2 while Host is in Editor (away queue).
        GiftMsg g{2, GiftKind::Money, 500.0f};
        ck(debit_cached_wealth(nations[1].wealth, g.amount), "initial away gift debit succeeds");
        away_gifts.push_back({1, g});
        if (also_outbound_from_2) {
            GiftMsg g2{1, GiftKind::Money, 200.0f};
            ck(debit_cached_wealth(nations[2].wealth, g2.amount), "outbound away gift from 2 debits");
            away_gifts.push_back({2, g2});
        }
        trade_prompts[42u] = {2, {&city2_obj}};
        npc_offers[99u] = {2};
        last_gift_inf_at[2] = 75.0;
        last_allied_trade_inf_at[2] = 75.0;
        last_trade_delivery_inf_at[2] = 75.0;
        last_gift_pair_at[1][2] = 75.0;
        last_gift_pair_at[2][1] = 75.0;
        pending_spec[2] = 1;
        away_diplo_spends.push_back({2, 100.0f});
        away_comm_actions.push_back({2});
        away_npc_infs.push_back({2, 3});
        npc_offer_cooldown[{2, 0x4444u}] = 75.0;
    };

    auto run_case = [&](uint8_t join_id, bool pump_between, const char* label) {
        seed_scenario(false);
        ck(away_gifts.size() == 1 && nations[1].wealth == 2500.0f, label);

        lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2u, 10u);
        // Before pump_game: no native calls may have fired yet!
        ck(native_trade_clears == 0 && native_nation_clears == 0, "no early native calls on Leave(2)");
        if (pump_between)
            lifecycle::pump_game();
        lifecycle::fire_player(true, lifecycle::kPlayerJoin, join_id, 11u);
        lifecycle::pump_game();

        // After pump_game: 2500 -> 3000 restored ONCE, prompt/offer/timers cleared, native clears ran ONCE.
        ck(away_gifts.empty(), label);
        ck(nations[1].wealth == 3000.0f, label);
        ck(trade_prompts.empty(), label);
        ck(npc_offers.empty(), label);
        ck(last_gift_inf_at[2] == -100.0, label);
        ck(last_allied_trade_inf_at[2] == -100.0 && last_trade_delivery_inf_at[2] == -100.0, label);
        ck(last_gift_pair_at[1][2] == -1000.0 && last_gift_pair_at[2][1] == -1000.0, label);
        ck(pending_spec[2] == -1 && away_diplo_spends.empty() && away_comm_actions.empty() &&
               away_npc_infs.empty() && npc_offer_cooldown.empty(),
           label);
        ck(!nations[2].assigned, label);
        ck(native_trade_clears == 1 && native_nation_clears == 1, label);

        // Host returns to Civ and drains away gifts: actual native wealth of slot 1 stays 3000 (0 sent to slot 2).
        for (const auto& ag : away_gifts) {
            if (can_send_gift(ag.from, ag.g.target_pid, true, ag.g.kind, ag.g.amount, native_wealth[ag.from])) {
                native_wealth[ag.from] -= ag.g.amount;
                native_wealth[ag.g.target_pid] += ag.g.amount;
            }
        }
        away_gifts.clear();
        ck(native_wealth[1] == 3000.0f && native_wealth[2] == 1000.0f, "actual native wealth preserved on drain");

        // Repeat pump & duplicate leave must never produce a second refund or duplicate native cleanup.
        lifecycle::pump_game();
        lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2u, 10u);
        lifecycle::pump_game();
        ck(nations[1].wealth == 3000.0f && native_trade_clears == 1 && native_nation_clears == 1,
           "no second refund or duplicate native cleanup");

        // Later gift exceeding stale 2500 (e.g. 2600 to slot 3) succeeds using full restored 3000 balance.
        GiftMsg later{3, GiftKind::Money, 2600.0f};
        ck(debit_cached_wealth(nations[1].wealth, later.amount), "later 2600 gift succeeds from restored 3000");
        ck(nations[1].wealth == 400.0f, "cached wealth after later gift is 400");
        ck(can_send_gift(1, 3, true, later.kind, later.amount, native_wealth[1]), "native later gift allowed");
        native_wealth[1] -= later.amount;
        native_wealth[3] += later.amount;
        ck(native_wealth[1] == 400.0f && native_wealth[3] == 3600.0f, "actual wealth reflects later gift");
        // Replacement in slot 2 has fresh Influence cooldown (-100.0) so a gift at t=80 grants Influence.
        ck(gift_grants_influence(500.0f, 80.0, last_gift_inf_at[2], last_gift_pair_at[1][2]),
           "new slot 2 occupant has clean Influence cooldown");
    };

    // Controls and regression:
    run_case(3u, false, "control: Join(3) before pump");
    run_case(2u, true, "control: Join(2) with intermediate pump");
    run_case(2u, false, "regression (BUG-2222): same-pass Leave(2) + Join(2) before pump");

    // Outbound away gift from departing slot 2 is also dropped on same-pass Leave(2) + Join(2).
    seed_scenario(true);
    lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2u, 20u);
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 2u, 21u);
    lifecycle::pump_game();
    ck(away_gifts.empty() && nations[1].wealth == 3000.0f, "outbound + inbound away gifts both settled");

    // Reclaimed nation identity check: if pol 0x2222 is reassigned before deferred native flush, do NOT clear it.
    seed_scenario(false);
    lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2u, 30u);
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 2u, 31u);
    nations[2] = PlayerNation{2, 0x2222u, {}, 1000.0f, true}; // same returning player reclaimed 0x2222
    lifecycle::pump_game();
    ck(native_trade_clears == 1 && native_nation_clears == 0, "reclaimed nation skips stale native clear");

    // World change before deferred native flush skips both trade and nation clears.
    seed_scenario(false);
    lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2u, 40u);
    cur_world_serial = 6;
    lifecycle::pump_game();
    ck(native_trade_clears == 0 && native_nation_clears == 0, "world change drops stale native leave work");

    s_settle = {};
    s_flush = {};
    lifecycle::fanout() = std::move(saved_fanout);
    assert(fail == 0);
}

int main()
{
    for (int n = 0; n < (int)i18n::Lang::Count; ++n) {
        i18n::set_lang((i18n::Lang)n);
        for (int sp = 0; sp <= 2; ++sp) {
            auto hint = specialty_hint(sp);
            auto lines = notify_text::lines_of(hint, 432.f);
            assert(!lines.back().ends_with("..."));
            assert(lines.front().find("F9") != std::string::npos);
            assert(hint.find("120") != std::string::npos);
            assert(hint.find(i18n::tr(civ_specialty_name(sp), civ_specialty_name_ru(sp))) != std::string::npos);
        }
    }
    i18n::set_lang(i18n::Lang::En);

    test_base_distance_selection();
    test_combat_capture_and_capital_inviolability();
    test_offline_order_notice();
    test_influence_editor_load();
    test_npc_relations_and_influence();
    test_gifts_and_stage_win();
    test_host_draft_dispatch();
    test_draft_admission_and_advance();
    test_paid_air_relocks();
    test_draft_save_slots();
    test_draft_buyer_rejoins();
    test_applied_draft_reclaim();
    test_paid_land_rejoin_through_menu();
    test_paid_land_ack_menu_reload();
    test_draft_visible_models();
    test_paid_draft_and_regular_sync();
    test_first_draft_inside_editor();
    test_guest_draft_resolution();
    test_draft_and_wire_codecs();
    test_bidirectional_native_npc_diplomacy_sync();
    test_guest_direct_spend_and_handoff_and_payout();
    test_civ_npc_ui_list();
    test_specialty_conversion_and_superweapon_spend();
    test_rejoin_nation_memory_and_store_codec();
    test_large_city_selection_preference();
    test_superweapon_borrow_safety();
    test_planner_sync_codec_and_wealth_clamp();
    test_diplo_gift_capital_softlock_and_clean_notice();
    test_specialty_editor_load();
    test_guest_pick_during_host_editor();
    test_guest_pick_host_menu_return(false);
    test_guest_pick_host_menu_return(true);
    test_guest_starting_specialty_pick();
    test_diplo_spend_and_city_catchup_stall();
    test_wp3_rts_and_exp_fixes();
    test_reloaded_offline_capital();
    test_wp_d3_offline_capital_and_victory_softlock();
    test_expansion_sites_and_draft_defer_and_player_rel();
    test_coastal_capital_and_air_unlock_guards();
    test_planner_ornaments_and_stance_loco();
    test_comm_actions_pie_and_host_away();
    test_rivals_npc_comm_alert_transitions_and_codec();
    test_p0_15_holomessiah_wave_and_capture_guard();
    test_pass2_civ_and_rivals_fixes();
    test_pass3_civ_and_rivals_fixes();
    test_pass4_ver_game_01_swap_ledger_borrow_unwind();
    test_saved_nations_store_authority_bug2232();
    test_nation_record_limit_and_markers_bug2238();
    test_same_pass_civ_slot_reuse_bug2222();
    printf("civ_rivals_tests: all passed\n");
    return 0;
}
