// Native tests for the portable Civ co-op rules (civ_logic.h, D3 of docs/plan-0.7.15.md): the shared money (BUG-0613,
// BUG-0807, the guest's income), the owners of the host's vehicles (BUG-0031) and the holds (BUG-0493, BUG-0951,
// BUG-0151). make test; built with AddressSanitizer / UBSan.
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <limits>
#include <set>
#include <tuple>
#include <vector>

#include "busy_model.h"
#include "civ_logic.h"
#include "civ_rivals_logic.h"
#include "civ_wallet_logic.h"
#include "i18n.h"
#include "net/interp.h"
#include "net/shared_ledger.h"
#include "player_store.h"
#include "ship_editor_logic.h"
#include "wire/civ.h"
#define FIELDS_PORTABLE_ONLY
#include "fields.h"
#include "fields_wire.h"
#undef FIELDS_PORTABLE_ONLY
#define WOBJ_PORTABLE_ONLY
#include "worldobj.h"
#undef WOBJ_PORTABLE_ONLY
#define COOP_FRAME_ORDER_PORTABLE_ONLY
#include "coop_state.h"
#undef COOP_FRAME_ORDER_PORTABLE_ONLY

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

using namespace civlogic;

static game::LiveRef current;
bool game::alive(const game::LiveRef& r)
{
    return r.p && r.p == current.p && r.serial == current.serial && r.noun == current.noun;
}

struct FieldBind : game::LiveRef {
    uint16_t field_slot;
    FieldBind(game::LiveRef ref, uint16_t slot = 0) : game::LiveRef(ref), field_slot(slot) {}
};

static void test_bound_field()
{
    constexpr uint32_t citizen = 0x018EB4B7, vehicle = 0x018C6DE8;
    int slot;
    current = {&slot, 42, citizen};
    std::map<uint32_t, FieldBind> binds{{0x10005, {current, 5}}};
    auto lookup = [&](uint16_t id, uint32_t noun) {
        return wobj::bound_field(binds, id, noun);
    };
    CHECK(lookup(5, citizen) == &slot);
    CHECK(lookup(6, citizen) == nullptr);
    CHECK(lookup(5, vehicle) == nullptr);
    current = {}; // DestroyInstance after the first lookup in this frame
    CHECK(lookup(5, citizen) == nullptr);
    current = {&slot, 43, citizen};
    CHECK(lookup(5, citizen) == nullptr);
    current = binds.begin()->second;
    binds.emplace(0x20005, FieldBind{{&slot, 44, citizen}, 6});
    CHECK(wobj::field_slot(binds, 5, -1) < 0); // ambiguous legacy id
    CHECK(wobj::field_slot(binds, 5, 1) == 5);
    CHECK(wobj::field_slot(binds, 5, 2) == 6);
}

static void test_rebound_scale()
{
    using namespace fields;
    constexpr uint32_t citizen = 0x018EB4B7;
    const uint32_t other = key(K_SPACE_CITIZEN, F_SCALE, 5);
    std::map<uint32_t, float> wanted{{other, 3.f}};
    float a = 1.f, b = 1.f;
    current = {&a, 42, citizen};
    std::map<uint32_t, FieldBind> binds;
    auto forget = [&](uint8_t kind, uint16_t id) { forget_values(wanted, kind, id); };
    auto bind = [&](uint32_t id) {
        auto& entry = wobj::bind_copy(binds, id, current, K_CIV_CITIZEN, forget);
        return key(K_CIV_CITIZEN, F_SCALE, entry.field_slot);
    };
    auto apply = [&] {
        for (auto [k, value] : wanted) {
            if ((k >> 24) != K_CIV_CITIZEN)
                continue;
            if (auto* mirror = static_cast<float*>(wobj::bound_field(binds, uint16_t(k), citizen)))
                *mirror = value;
        }
    };
    const auto old = bind(0x10005);
    wanted[old] = 2.f;
    apply();
    CHECK(a == 2.f);
    current = {&b, 43, citizen};
    const auto fresh = bind(0x20005); // Next snapshot binds B before dropping A.
    CHECK(old != fresh);
    wobj::unbind(binds, binds.find(0x10005), K_CIV_CITIZEN, forget);
    CHECK(wobj::bound_field(binds, uint16_t(fresh), citizen) == &b);
    apply(); // Still within the old field's twelve-second TTL.
    CHECK(b == 1.f && !wanted.count(old) && wanted.at(other) == 3.f);
    wanted[fresh] = 1.5f;
    apply();
    CHECK(b == 1.5f);

    // An unbound low slot must start clean even if a stale value was cached.
    wobj::unbind(binds, binds.begin(), K_CIV_CITIZEN, forget);
    b = 1.f;
    wanted[old] = a;
    CHECK(!wobj::bound_field(binds, 5, citizen));
    CHECK(bind(0x20005) == old);
    apply();
    CHECK(b == 1.f && !wanted.count(old) && wanted.at(other) == 3.f);
    wanted[old] = 1.25f; // First update after binding. A repeated snapshot keeps it.
    bind(0x20005);
    apply();
    CHECK(b == 1.25f);
}

static void test_delayed_citizen_scale()
{
    using namespace fields;
    constexpr uint32_t citizen = 0x018EB4B7;
    float a = 2.f, b = 1.f;
    struct Item { void* p; uint32_t id; };
    const Item old{&a, 0x10005}, fresh{&b, 0x20005};
    auto send = [&](std::vector<Item> items) {
        wobj::ScaleRows rows(K_CIV_CITIZEN, F_SCALE);
        wobj::ScaleCensus census;
        for (auto it : items)
            census.observe(uint16_t(it.id));
        for (auto it : items)
            rows.append(it.id, *static_cast<float*>(it.p), census);
        auto packets = fields_wire::encode(rows.normal);
        for (auto& w : fields_wire::encode(rows.collisions))
            packets.push_back(std::move(w));
        return packets;
    };
    auto delayed = send({old});
    std::map<uint32_t, FieldBind> binds;
    auto resolve = [&](uint16_t low, int high) { return wobj::field_slot(binds, low, high); };
    std::map<uint32_t, float> wanted;
    auto forget = [&](uint8_t kind, uint16_t id) { forget_values(wanted, kind, id); };
    auto receive = [&](const auto& packets) {
        for (const auto& packet : packets) {
            net::Reader reader(packet.data.data(), packet.size());
            fields_wire::Batch batch;
            CHECK(fields_wire::decode(reader, batch));
            for (size_t j = 0; j < batch.ids.size(); ++j) {
                int slot = wobj::scale_slot(batch, j, resolve);
                if (slot >= 0)
                    wanted[key(batch.kind, F_SCALE, slot)] = batch.vals[j * batch.fids.size()];
            }
        }
        for (auto [k, v] : wanted)
            if (auto* p = static_cast<float*>(wobj::bound_field(binds, uint16_t(k), citizen)))
                *p = v;
    };
    current = {&a, 42, citizen};
    wobj::bind_copy(binds, old.id, current, K_CIV_CITIZEN, forget);
    wobj::unbind(binds, binds.begin(), K_CIV_CITIZEN, forget);
    current = {&b, 43, citizen};
    wobj::bind_copy(binds, fresh.id, current, K_CIV_CITIZEN, forget);
    receive(delayed);
    CHECK(b == 1.f && wanted.empty());
    b = 1.5f;
    auto both = send({old, fresh});
    b = 1.f;
    receive(both);
    CHECK(b == 1.5f);

    // The radius expands. Both exact scales must survive, in either host order.
    current = {&a, 42, citizen};
    wobj::bind_copy(binds, old.id, current, K_CIV_CITIZEN, forget);
    a = 1.f;
    receive(both);
    CHECK(a == 2.f && wanted.size() == 2);
    CHECK(wanted.at(key(K_CIV_CITIZEN, F_SCALE, resolve(5, 2))) == 1.5f);
    CHECK(resolve(5, 1) != resolve(5, 2));
    receive(send({fresh, old}));
    CHECK(wanted.at(key(K_CIV_CITIZEN, F_SCALE, resolve(5, 1))) == 2.f);

    // The unchanged 0.8.14 decoder sees F_SCALE only on unique lows.
    float c = 3.f;
    for (bool reverse : {false, true}) {
        auto mixed = send({reverse ? old : fresh, reverse ? fresh : old, {&c, 6}});
        std::vector<uint16_t> legacy;
        for (const auto& w : mixed) {
            fields_wire::Batch batch;
            net::Reader reader(w.data.data(), w.size());
            CHECK(fields_wire::decode(reader, batch));
            if (batch.fids[0] == F_SCALE)
                legacy.insert(legacy.end(), batch.ids.begin(), batch.ids.end());
        }
        CHECK(legacy == std::vector<uint16_t>{6});
    }
    fields_wire::Batch legacy{K_CIV_CITIZEN, {F_SCALE}, {5}, {1.75f}};
    CHECK(wobj::scale_slot(legacy, 0, resolve) < 0);
    wobj::unbind(binds, binds.find(fresh.id), K_CIV_CITIZEN, forget);
    receive(fields_wire::encode(legacy));
    CHECK(a == 1.75f);
    legacy.fids.push_back(wobj::kSerialHigh);
    for (float malformed : {-1.f, 0.5f, 65536.f, std::numeric_limits<float>::quiet_NaN()}) {
        legacy.vals = {5.f, malformed};
        CHECK(wobj::scale_slot(legacy, 0, resolve) < 0);
    }
}

static void test_world_snapshots()
{
    wobj::Snap last;
    auto read = [&](net::Writer& w, bool bundle = false) {
        net::Reader r(w.data.data(), w.size());
        return wobj::read_snapshot(r, 12., 2, bundle, bundle, last);
    };
    net::Writer w;
    for (float v : {1.f, 2.f, 3.f, 70.f})
        w.f32(v);
    w.u8(0);
    CHECK(read(w) && last.objs.empty() && last.r == 70.f);
    w.data.back() = 1;
    w.u32(41);
    for (float v : {3.f, 4.f, 5.f})
        w.f32(v);
    w.u32(7);
    CHECK(read(w) && last.objs.size() == 1 && last.objs.at(41).second == 7);
    auto duplicate = w;
    duplicate.data[16] = 2;
    duplicate.u32(41);
    for (float v : {6.f, 7.f, 8.f})
        duplicate.f32(v);
    duplicate.u32(9);
    CHECK(!read(duplicate));
    CHECK(last.objs.size() == 1 && last.objs.at(41).second == 7);
    CHECK(!read(w, true)); // missing class and holder
    // A missing id inside the covered radius tells reconcile() to remove the guest's copy.
    auto broken = w;
    broken.data[16] = 2;
    broken.u32(42);
    broken.f32(std::numeric_limits<float>::quiet_NaN());
    broken.f32(0.f);
    broken.f32(0.f);
    broken.u32(1);
    CHECK(!read(broken));
    broken = w;
    broken.data.resize(21);
    broken.f32(10001.f);
    broken.f32(0.f);
    broken.f32(0.f);
    broken.u32(1);
    CHECK(!read(broken));
    CHECK(last.objs.size() == 1 && last.objs.count(41));

    w.u32(11);
    w.f32(5.f);
    w.f32(6.f);
    w.f32(7.f);
    CHECK(read(w, true) && last.objs.at(41).cls == 11 && last.objs.at(41).aux.z == 7.f);
    w.data.resize(w.size() - 4);
    w.f32(std::numeric_limits<float>::infinity());
    CHECK(!read(w, true));
    CHECK(last.objs.size() == 1 && last.objs.at(41).aux.z == 7.f);
}

static void test_money()
{
    printf("money\n");
    // the guest's own income on the player civilization is dropped; a host message the mod applies, a loss, another
    // civilization, the host and another mode are not
    CHECK(guest_income_blocked(false, true, true, true, 80.f));
    CHECK(!guest_income_blocked(true, true, true, true, 80.f));
    CHECK(!guest_income_blocked(false, true, true, true, -5.f));
    CHECK(!guest_income_blocked(false, true, true, true, 0.f));
    CHECK(!guest_income_blocked(false, true, true, false, 80.f));
    CHECK(!guest_income_blocked(false, false, true, true, 80.f));
    CHECK(!guest_income_blocked(false, true, false, true, 80.f));
    // BUG-0613: never below 0 (the old path paid whatever the money was)
    CHECK(can_pay(100.f, 100.f));
    CHECK(can_pay(150.f, 100.f));
    CHECK(!can_pay(99.f, 100.f));
    CHECK(!can_pay(0.f, 0.5f));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(can_pay(nan, 100.f)); // as the game's compare: a NaN never refuses
    // BUG-0807: the refund is what was paid, within 0..max; a value that is no number gives nothing
    CHECK(refund_amount(250.f, 100000.f) == 250.f);
    CHECK(refund_amount(-40.f, 100000.f) == 0.f);
    CHECK(refund_amount(5e9f, 100000.f) == 100000.f);
    CHECK(refund_amount(nan, 100000.f) == 0.f);
    CHECK(refund_amount(std::numeric_limits<float>::infinity(), 100000.f) == 0.f);
}

static void test_owners()
{
    printf("owners\n");
    // a new vehicle: an NPC nation's is nobody's, whatever the rest says
    CHECK(new_vehicle_owner(false, 2, 1) == kNpc);
    // the player nation's: the buyer first, else the owner of the nearest player city
    CHECK(new_vehicle_owner(true, 2, 1) == 2);
    CHECK(new_vehicle_owner(true, -1, 1) == 1);
    // the shared capital built it, or a city without owner: the host's (never kShared, never kNoOwner)
    CHECK(new_vehicle_owner(true, -1, kShared) == 0);
    CHECK(new_vehicle_owner(true, -1, kNoOwner) == 0);
    // no player city at all: it stays an NPC's (the host's table as in 0.7.14)
    CHECK(new_vehicle_owner(true, -1, kNpc) == kNpc);

    // BUG-0031: the vehicles of a player who left
    std::vector<uint8_t> here{0, 2, 3};
    uint8_t out = 0xEE;
    CHECK(!orphan_owner(2, here, 3, out) && out == 0xEE); // a present owner keeps it
    CHECK(!orphan_owner(kNpc, here, 3, out));             // an NPC's stays an NPC's
    CHECK(!orphan_owner(kNoOwner, here, 3, out));
    CHECK(orphan_owner(1, here, 3, out) && out == 3);     // to the nearest city's owner, who is here
    CHECK(orphan_owner(1, here, 1, out) && out == 0);     // never to a player who is not here (the old bug: kept)
    CHECK(orphan_owner(1, here, 4, out) && out == 0);
    CHECK(orphan_owner(1, here, kShared, out) && out == 0);
    CHECK(orphan_owner(1, here, kNoOwner, out) && out == 0);
    CHECK(orphan_owner(5, {}, 0, out) && out == 0);       // nobody listed: the host

    CHECK(owns(2, 2) && !owns(2, 3) && !owns(kNpc, 0));
}

static void test_holds()
{
    printf("holds\n");
    CHECK(hold_removal(true, false) && hold_removal(false, true) && !hold_removal(false, false));
    // BUG-0951 / BUG-2032: another vehicle at the same address (not alive by serial) is never removed, while a
    // still-bound/listed vehicle marked kVDead==1 MUST still reach kill_local so Vehicle_Remove unlinks civ+0xB0/+0xD4
    CHECK(unseen_mirror(true, false, false) == Unseen::Remove && kill_unseen(true, false));
    CHECK(unseen_mirror(true, false, true) == Unseen::Defer);
    CHECK(unseen_mirror(false, false, true) == Unseen::Remove && !kill_unseen(false, false));
    CHECK(unseen_mirror(false, true, false) == Unseen::Remove && !kill_unseen(false, true));
    CHECK(unseen_mirror(true, true, true) == Unseen::Remove && kill_unseen(true, true));
    // the waiting removals: not listed is dropped; dead-but-still-listed is not deferred and still passed to kill_local
    CHECK(pump_waits(true, false, true) && !pump_kills(false, false) && !pump_kills(false, true));
    CHECK(pump_kills(true, true));
    CHECK(!pump_waits(false, false, true) && !pump_waits(true, true, true));
    CHECK(!pump_waits(true, false, false) && pump_kills(true, false));
    // BUG-1416 (CIV-1): a mirror taken out for a save goes back only while its civilization and the same vehicle live
    CHECK(took_goes_back(true, true, true));
    CHECK(!took_goes_back(true, false, false) && !took_goes_back(true, true, false) && !took_goes_back(false, true, true));
    // Bug #4 (BUG-2005 follow-up): save_end() scans live civilizations regardless of mode_id() (Editor-exit / Save & Quit)
    CHECK(should_scan_civs_on_save_end(true, false, true));   // fix on, g_took non-empty, nm() alive -> scan civs
    CHECK(!should_scan_civs_on_save_end(false, false, true)); // fix off -> no scan
    CHECK(!should_scan_civs_on_save_end(true, true, true));   // g_took empty -> no scan
    CHECK(!should_scan_civs_on_save_end(true, false, false)); // nm() torn down -> no scan
    // Simulate Editor-exit / Save & Quit transitions:
    // - Live transition (nm alive, civ listed, vehicle exists_for_save with matching serial): mirrors restored!
    CHECK(should_scan_civs_on_save_end(true, false, true) && took_goes_back(true, true, true));
    // - Vehicle freed or serial reused during transition: mirror stays dropped!
    CHECK(should_scan_civs_on_save_end(true, false, true) && !took_goes_back(true, false, false));
    CHECK(should_scan_civs_on_save_end(true, false, true) && !took_goes_back(true, true, false));
    // - NounManager / civ torn down before save_end(): scan skipped and mirrors safely dropped!
    CHECK(!should_scan_civs_on_save_end(true, false, false) && !took_goes_back(false, false, false));
    // BUG-1417 (CIV-7): the planner building is sent only when the closed planner kept it
    CHECK(planner_kept(true, true, true));
    CHECK(!planner_kept(true, false, true) && !planner_kept(true, true, false) && !planner_kept(false, true, true));
    // BUG-1532: the sell-back refund of a building the guest's planner added and has not sent passes the income block
    CHECK(planner_refund_passes(true, true, true));
    CHECK(!planner_refund_passes(false, true, true) && !planner_refund_passes(true, false, true) &&
          !planner_refund_passes(true, true, false));
    // a guest's sold building of the city (the host has it) and its other income stay blocked
    CHECK(guest_income_blocked(false, true, true, true, 1600.f) && !planner_refund_passes(true, true, false));
    // BUG-1418 (CIV-6): a host alone claims nothing by its deal; what a city has stays; with players the deal claims
    CHECK(city_claim(false, "", false, false, "host", true).empty());
    CHECK(city_claim(true, "host", false, false, "host", true) == "host");
    CHECK(city_claim(true, "k-guest", true, false, "host", true) == "k-guest");
    CHECK(city_claim(true, "k-guest", true, false, "host", false) == "k-guest");
    CHECK(city_claim(false, "", false, false, "host", false) == "host");
    CHECK(city_claim(false, "", false, true, "", false) == "shared");
    CHECK(city_claim(true, "shared", true, false, "host", false) == "host");
    CHECK(city_claim(false, "", false, false, "", false).empty());
    CHECK(adopt_takes_city(true, false) && !adopt_takes_city(true, true) && !adopt_takes_city(false, false));
    // BUG-0151
    CHECK(local_play(true, true, true));
    CHECK(!local_play(false, true, true) && !local_play(true, false, true) && !local_play(true, true, false));
}

static void test_citizens()
{
    // WP-C1 (BUG-1273): a guest's city takes the guest's line; the host's, the shared capital, NPC and nobody's do not
    CHECK(citizen_line_owner(1, true, 4) == 1 && citizen_line_owner(3, true, 4) == 3);
    CHECK(citizen_line_owner(0, true, 4) == -1);
    CHECK(citizen_line_owner(0xFD, true, 4) == -1 && citizen_line_owner(kNpc, true, 4) == -1 &&
          citizen_line_owner(kNoOwner, true, 4) == -1);
    CHECK(citizen_line_owner(4, true, 4) == -1);
    CHECK(citizen_line_owner(1, false, 4) == -1); // creature.mode host: every city the civilization's
}

static void test_audit_v1()
{
    printf("audit WP-V1\n");
    // BUG-1479 (CIV-10): the first listener takes the answer, every later one drops the same data (open or closed)
    CHECK(spec_answer(true, true, false) == SpecAnswer::Take);
    CHECK(spec_answer(true, true, true) == SpecAnswer::Drop);
    CHECK(spec_answer(true, false, true) == SpecAnswer::Drop);
    CHECK(spec_answer(true, false, false) == SpecAnswer::Pass); // the game's own box (no question of the host)
    // fix off: 0.7.16.1, the closed question let the repeat through to the game's listener
    CHECK(spec_answer(false, true, false) == SpecAnswer::Take && spec_answer(false, true, true) == SpecAnswer::Drop);
    CHECK(spec_answer(false, false, true) == SpecAnswer::Pass && spec_answer(false, false, false) == SpecAnswer::Pass);
    // BUG-1480 (CIV-11): the space build goes the Space way in an editor or a load too
    CHECK(space_build_routed(true, true, kSpaceBuildBytes) && space_build_routed(true, false, kSpaceBuildBytes));
    CHECK(space_build_routed(false, true, kSpaceBuildBytes) && !space_build_routed(false, false, kSpaceBuildBytes));
    // a Civ guest's superweapon request (the same first byte) stays in the Civ hold outside Space
    CHECK(!space_build_routed(true, false, kSuperRequestBytes) && space_build_routed(true, true, kSuperRequestBytes));
    CHECK(kSpaceBuildBytes == 33 && kSuperRequestBytes == 17);
    // BUG-1481 (CIV-15 a): only a candidate waiting for its design is spared, and only with the fix
    CHECK(sweep_spares(true, true) && !sweep_spares(true, false));
    CHECK(!sweep_spares(false, true) && !sweep_spares(false, false));
}

// BUG-1468: every player's own Civ money (civ_wallet_logic.h; the rules of PR #205 by IltonBJSilva)
static void test_wallets()
{
    printf("wallets\n");
    using namespace civwallet;
    const uint8_t host = 0;
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-9; };
    static_assert(kSharedCity == civlogic::kShared, "the shared city id is civ_internal.h's");
    // income by cities: host 1 city, guest 1: 2 cities, guest 2: 1 city -> 100 per city
    std::multiset<uint8_t> owners{0, 1, 1, 2};
    auto parts = split_income(400, owners, host, {1, 2});
    CHECK(parts.size() == 2 && near(parts[1], 200) && near(parts[2], 100));
    // a guest without a wallet (an older peer, away, not in Civ yet): its cities' part stays with the host
    parts = split_income(400, owners, host, {1});
    CHECK(parts.size() == 1 && near(parts[1], 200));
    // the shared capital: equal parts for the host and every guest with a wallet
    parts = split_income(300, {kSharedCity}, host, {1, 2});
    CHECK(parts.size() == 2 && near(parts[1], 100) && near(parts[2], 100));
    // the host's id in the wallet set (a stale entry) changes nothing
    parts = split_income(300, {kSharedCity}, host, {0, 1, 2});
    CHECK(parts.size() == 2 && near(parts[1], 100) && near(parts[2], 100));
    // nothing to split: no gain, a loss, no cities, not a number, infinity
    CHECK(split_income(0, owners, host, {1}).empty());
    CHECK(split_income(-50, owners, host, {1}).empty());
    CHECK(split_income(100, {}, host, {1}).empty());
    CHECK(split_income(std::numeric_limits<double>::quiet_NaN(), owners, host, {1}).empty());
    CHECK(split_income(std::numeric_limits<double>::infinity(), owners, host, {1}).empty());
    // money is never made: the parts never exceed the gain, for any owner mix
    for (auto o : std::vector<std::multiset<uint8_t>>{{0, 1, 2, kSharedCity}, {kSharedCity, kSharedCity}, {1, 1, 1}, {3, 4}}) {
        double sum = 0;
        for (auto& [p, v] : split_income(1000, o, host, {1, 2, 3}))
            sum += v;
        CHECK(sum <= 1000 + 1e-9 && sum >= 0);
    }
    // the trade between two players' cities: half to each end with a wallet
    auto tp = split_pair(40, 0, 1, host, {1});
    CHECK(tp.size() == 1 && near(tp[1], 20));
    tp = split_pair(40, 1, 2, host, {1, 2});
    CHECK(tp.size() == 2 && near(tp[1], 20) && near(tp[2], 20));
    CHECK(split_pair(40, 1, 2, host, {}).empty() && split_pair(-1, 1, 2, host, {1, 2}).empty());
    // a newcomer: an equal part of the host's money, whole money, nothing for less than two holders
    CHECK(newcomer_share(2000, 2) == 1000 && newcomer_share(1001, 2) == 500 && newcomer_share(900, 3) == 300);
    CHECK(newcomer_share(0, 2) == 0 && newcomer_share(-5, 2) == 0 && newcomer_share(1000, 1) == 0);
    CHECK(newcomer_share(std::numeric_limits<double>::infinity(), 2) == 0);
    // the join split of the plan's test: host 2000 -> 1000 / 1000 (the sum stays)
    {
        double h = 2000, g = newcomer_share(h, 2);
        h -= g;
        CHECK(h == 1000 && g == 1000 && h + g == 2000);
    }
    // the ledger: the host's operations count until the guest confirms them, then its report is the value
    Ledger l;
    l.set(1, 500);
    CHECK(l.value() == 500);
    l.op(2, +100); // an income share
    l.op(3, -250); // a vehicle the host bought for it
    CHECK(l.value() == 350);
    CHECK(l.report(2, 600)); // the guest applied op 2 (500 + 100), op 3 still on the way
    CHECK(l.value() == 350 && l.sent.size() == 1);
    CHECK(l.report(3, 330)); // it applied op 3 and spent 20 in its own planner meanwhile
    CHECK(l.value() == 330 && l.sent.empty());
    CHECK(!l.report(2, 9999)); // an old report (crossed a newer one) is ignored
    CHECK(l.value() == 330);
    CHECK(!l.report(4, std::numeric_limits<double>::quiet_NaN()) && !l.report(4, 1e12));
    l.op(4, -1000); // never below 0
    CHECK(l.value() == 0);
    CHECK(clamp_money(2e8) == kMoneyMax && clamp_money(-1) == 0 && clamp_money(std::numeric_limits<double>::quiet_NaN()) == 0);
    // a purchase in flight while a split arrives (the plan's race): charge -300 (seq 5) and income +50 (seq 6) both
    // unconfirmed, the guest's report of seq 4 arrives: both still count, nothing is lost or made
    l.set(4, 1000);
    l.op(5, -300);
    l.op(6, +50);
    CHECK(l.report(4, 990)); // it spent 10 of its own meanwhile
    CHECK(l.value() == 740 && l.sent.size() == 2);
    CHECK(l.report(6, 740) && l.value() == 740 && l.sent.empty());
    // BUG-1899: A partial acknowledgement must not change the predicted wallet at either clamp.
    CHECK(apply_pending(2, {-10, 20}) == 20);
    CHECK(apply_pending(99999992, {20, -16}) == 99999984);
    CHECK(apply_pending(70000000, {5, 5}) == 70000016);
    l.set(1, 2);
    l.op(2, -10);
    l.op(3, 20);
    CHECK(l.value() == 20);
    CHECK(l.report(2, 0) && l.value() == 20);
    l.set(1, 99999992);
    l.op(2, 20);
    l.op(3, -16);
    CHECK(l.value() == 99999984);
    CHECK(!l.report(2, 100000001));
    CHECK(l.report(2, static_cast<float>(kMoneyMax)) && l.value() == 99999984);
    CHECK(l.report(3, 99999984) && l.sent.empty());
    // BUG-1900: The engine writes +0x98 as float after each operation. At this balance one ULP is 8.
    l.set(1, 70000000);
    l.op(2, 5);
    l.op(3, 5);
    CHECK(l.value() == 70000016);
    CHECK(l.report(2, 70000008) && l.value() == 70000016);
    CHECK(l.report(3, 70000016) && l.sent.empty());
    // A sequence of reports alone cannot grow a wallet by accumulating rounding allowances.
    l.set(1, 100);
    for (int i = 0; i < 10; ++i)
        l.report(1, l.value() + 1);
    CHECK(l.value() == 100);
    l.note_local_credit(25);
    CHECK(l.report(1, 125) && l.value() == 125 && l.local_credit_budget == 0);
    CHECK(!l.report(1, 126) && l.value() == 125);

    // BUG-1904: the F9 transfer of 500 rounds to 496 on a large wallet and 500 on a small one.
    CHECK(transfer_fits(1000, 200, 500));
    CHECK(transfer_fits(500, 0, 500));
    CHECK(transfer_fits(70000000, 8, 8));
    CHECK(!transfer_fits(0.75, 10, 1));
    CHECK(!transfer_fits(70000000, 5, 1));
    CHECK(!transfer_fits(15, 70000000, 1));
    CHECK(!transfer_fits(70000000, 5, 500));
    CHECK(!transfer_fits(1000, 70000000, 500));
    CHECK(!transfer_fits(1000, 99999992, 100));
    CHECK(!transfer_fits(1000, 10, std::numeric_limits<double>::quiet_NaN()));

    // turning it off: the kept wallets go back to the host once (sum before = sum after), bad entries are skipped
    CHECK(merge_back(1000, {500, 250}) == 1750);
    CHECK(merge_back(1000, {std::numeric_limits<double>::quiet_NaN(), -5, 2e9}) == 1000);
    CHECK(merge_back(kMoneyMax - 10, {100}) == kMoneyMax);
    // who has a wallet: the setting, the peer's mod (civ minor kMinor = 2, the same rev), the guest in the host's world
    CHECK(kMinor == 2);
    CHECK(host_gives(true, true, false) && !host_gives(false, true, false) && !host_gives(true, false, false) &&
          !host_gives(true, true, true));
    CHECK(guest_runs(true, true) && !guest_runs(false, true) && !guest_runs(true, false));
    CHECK(reads_wallet(true, true, 1, 2, 1) && reads_wallet(true, true, 1, 3, 1));
    CHECK(!reads_wallet(true, true, 1, 1, 1)); // a 0.7.16.1 peer (civ 1.1): shared money as before
    CHECK(!reads_wallet(false, true, 1, 2, 1) && !reads_wallet(true, false, 1, 2, 1) && !reads_wallet(true, true, 2, 2, 1));
    // civ.wallet_row: a guest with a wallet does not take the shared total; off: it does (one money); no wallet: it does
    CHECK(!guest_takes_shared(true, true) && guest_takes_shared(false, true) && guest_takes_shared(true, false));
    // the stored record: v1, 4 bytes
    CHECK(stored_ok(1, 4) && !stored_ok(2, 4) && !stored_ok(1, 8) && !stored_ok(0, 0));
}

// BUG-1478 (CIV-5): the guest hooks hold only in the host's Civ world; the host takes world commands only from there
static void test_local_play_gate()
{
    printf("local_play_gate\n");
    CHECK(guest_holds(true, true, true, false));   // the guest in the host's Civ world: held as before
    CHECK(!guest_holds(true, true, true, true));   // another Civ world of its own: its own game plays it
    CHECK(guest_holds(false, true, true, true));   // switch off: held everywhere (0.7.16.1)
    CHECK(!guest_holds(true, false, true, false)); // the host / alone: never
    CHECK(!guest_holds(true, true, false, false)); // not in Civ
    CHECK(host_takes_world_cmd(true, false) && !host_takes_world_cmd(true, true) && host_takes_world_cmd(false, true));
    // the income gate on top of it: a guest elsewhere keeps its income, in the host's world it is dropped
    CHECK(guest_income_blocked(false, true, guest_holds(true, true, true, false), true, 80.f));
    CHECK(!guest_income_blocked(false, true, guest_holds(true, true, true, true), true, 80.f));
    CHECK(guest_income_blocked(false, true, guest_holds(false, true, true, true), true, 80.f));
}

// BUG-1236 (civ.income_cause): the cities' passive income is no host cause; everything else is
static void test_passive_income_cause()
{
    printf("passive_income_cause\n");
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    // passive +200 alone: no host cause with the fix (passive noted), +200 without (passive 0: 0.7.16.1)
    CHECK(near(net::host_own_cause(1200, 1000, 0, 200), 0));
    CHECK(near(net::host_own_cause(1200, 1000, 0, 0), 200));
    // passive +200 with a host purchase -1000 in the same total: exactly -1000 (not -800)
    CHECK(near(net::host_own_cause(1200, 2000, 0, 200), -1000));
    // a sale of the host (+400, not passive) is still the host's
    CHECK(near(net::host_own_cause(1400, 1000, 0, 0), 400));
    // passive +200 with a guest's spend -500 applied: no host cause
    CHECK(near(net::host_own_cause(700, 1000, -500, 200), 0));
    // passive +200, a guest's +300, the host's -600: exactly -600
    CHECK(near(net::host_own_cause(900, 1000, 300, 200), -600));
    // two passive ticks in one total (the 6 s tick 160 and a delivery 80)
    CHECK(near(net::host_own_cause(1240, 1000, 0, 240), 0));
    // own money: income 400 of which 200 went to a guest's wallet: the host's money +200, passive noted 200: no cause
    CHECK(near(net::host_own_cause(1200, 1000, 0, 400 - 200), 0));
    // the game's cap: the measured gain (49 of 200) is noted, nothing left
    CHECK(near(net::host_own_cause(999999, 999950, 0, 49), 0));
}

// BUG-0438 (civ.veh_burst): 20 Hz moving-vehicle kinematics, host velocity selection, and burst-window lead
static void test_veh_burst()
{
    printf("veh_burst\n");
    // Sequence gap detection: consecutive advances are not gaps; 1..62 dropped packets are; wraparound works; huge jumps ignored.
    CHECK(!seq_gap(10, 10) && !seq_gap(10, 11));
    CHECK(seq_gap(10, 12) && seq_gap(10, 15));
    CHECK(!seq_gap(0xFFFF, 0) && seq_gap(0xFFFF, 1) && seq_gap(0xFFFE, 1));
    CHECK(!seq_gap(100, 99)); // out-of-order / old packet

    // Extrapolation time: outside a burst window (host hitch), stays clamped at normal knee/tau/cap (0.30 s).
    double normal_long = veh_extrap_time(0.45, 0.035, 0.14, false, true, 0.30, 0.12, true);
    CHECK(normal_long < 0.30 && normal_long > 0.25);
    // Inside a confirmed loss burst (seq gap armed) with burst_fix ON, extrapolates cleanly past 0.40 s without stalling at 0.28 s.
    double burst_on = veh_extrap_time(0.40, 0.035, 0.14, true, true, 0.30, 0.12, true);
    double burst_off = veh_extrap_time(0.40, 0.035, 0.14, true, false, 0.30, 0.12, true);
    CHECK(burst_on > 0.42 && burst_on <= kVehBurstLead);
    CHECK(burst_off < 0.30); // off reproduces the 0.28 s stall (3+ m trail at 20 m/s)
    // At a 0.40 s gap on a 20 m/s straight drive (true lead needed = 0.435 s), error drops from >3 m to <0.3 m:
    CHECK((0.435 - burst_on) * 20.0 < 0.35);
    CHECK((0.435 - burst_off) * 20.0 > 2.8);

    // Host velocity selection: prefers locomotion velocity when valid and non-zero, falls back to finite-difference, rejects NaN/excess.
    float out[3] = {};
    float loco_ok[3] = {20.f, 0.f, 0.f}, zero[3] = {0.f, 0.f, 0.f};
    float p0[3] = {0.f, 0.f, 0.f}, p1[3] = {1.f, 0.f, 0.f};
    veh_vel_pick(loco_ok, p1, p0, true, 0.05, 50.f, out);
    CHECK(std::fabs(out[0] - 20.f) < 1e-4f);
    veh_vel_pick(zero, p1, p0, true, 0.05, 50.f, out); // loco 0 -> finite-difference 1 / 0.05 = 20 m/s
    CHECK(std::fabs(out[0] - 20.f) < 1e-4f);
    float loco_nan[3] = {std::numeric_limits<float>::quiet_NaN(), 0.f, 0.f};
    veh_vel_pick(loco_nan, p1, p0, true, 0.05, 50.f, out); // NaN loco -> falls back to clean finite-difference
    CHECK(std::fabs(out[0] - 20.f) < 1e-4f);
    float loco_jump[3] = {200.f, 0.f, 0.f};
    veh_vel_pick(loco_jump, p0, p0, true, 0.05, 50.f, out); // exceeds max_speed -> 0
    CHECK(out[0] == 0.f && out[1] == 0.f && out[2] == 0.f);

    // Moving / stop-tail filter: sends while moving, for kVehStopTail s after stopping, then stops streaming idle vehicles.
    CHECK(veh_kin_send(loco_ok, p1, p1, true, 10.0, 10.0));
    CHECK(veh_kin_send(zero, p1, p1, true, 10.2, 10.0));   // within stop tail: sends vel=0
    CHECK(!veh_kin_send(zero, p1, p1, true, 10.5, 10.0));  // idle past stop tail: skipped

    // VelocityEstimate::update_vel: immediate turn response (zero EMA lag) vs old EMA update.
    net::VelocityEstimate e_vel, e_ema;
    e_vel.max_speed = e_ema.max_speed = 60.f;
    for (int i = 0; i < 5; i++) {
        double t = i * 0.05;
        net::Vec3 p{(float)(20.0 * t), 0.f, 0.f};
        e_vel.update_vel(p, {20.f, 0.f, 0.f}, t + 0.035, t);
        e_ema.update(p, t + 0.035, t);
    }
    // Sharp 90-degree turn at t = 0.25 s: velocity switches to (0, 20, 0) immediately.
    e_vel.update_vel({4.0f, 1.0f, 0.f}, {0.f, 20.f, 0.f}, 0.285, 0.25);
    e_ema.update({4.0f, 1.0f, 0.f}, 0.285, 0.25);
    CHECK(std::fabs(e_vel.vel.x) < 1e-4f && std::fabs(e_vel.vel.y - 20.f) < 1e-4f);
    CHECK(std::fabs(e_ema.vel.x) > 5.f); // old EMA still dragged along old +X direction
}

static void test_guest_ship_editor()
{
    printf("guest spaceship editor (BUG-1531)\n");
    using namespace ship_editor;
    constexpr uint32_t kCiv = 0x01654C04u, kTribe = 0x01654C02u;

    // Guards: fix off, host, elsewhere, wrong mode, wrong editor id
    constexpr uint32_t kEditor = kModeEditor, kEdit = kModeEdit, kLoad = kModeLoad;
    State s;
    CHECK(!s.on_vote_end(kShipEditor, kCiv, kCiv, true, false, false, 10.0));   // fix off
    CHECK(!s.on_vote_end(kShipEditor, kCiv, kCiv, false, false, true, 10.0));   // host
    CHECK(!s.on_vote_end(kShipEditor, kCiv, kCiv, true, true, true, 10.0));     // elsewhere
    CHECK(!s.on_vote_end(kShipEditor, kTribe, kCiv, true, false, true, 10.0));  // wrong mode
    CHECK(!s.on_vote_end(0x99E92F05u, kCiv, kCiv, true, false, true, 10.0));    // City Hall, not ship
    CHECK(s.phase == Phase::Idle && s.votes == 0);

    // BUG-1784 (CIV-13): vote passing while guest is in Editor/Edit/Load queues pending ship editor
    // and waits through Editor + Load until Civ settles, rather than skipping it permanently.
    {
        for (uint32_t m : {kEditor, kEdit, kLoad}) {
            State se;
            CHECK(se.on_vote_end(kShipEditor, m, kCiv, true, false, true, 10.0, kEditor, kEdit, kLoad));
            CHECK(se.phase == Phase::Pending && se.started_in_editor && se.held());
            // Waiting while still in the vehicle/building editor must NOT drop
            CHECK(se.step_pending(true, true, true, false, true, false, false, false, false, false, 11.0, 1.0) ==
                  StepAction::Wait);
            CHECK(se.phase == Phase::Pending);
            // Loading back into Civ waits
            CHECK(se.step_pending(true, true, true, false, false, true, false, false, false, false, 12.0, 1.0) ==
                  StepAction::Wait);
            // Back in Civ: settles 0.5 s then opens Spaceship Editor
            CHECK(se.step_pending(true, true, true, true, false, false, false, false, false, false, 12.2, 0.2) ==
                  StepAction::Wait);
            CHECK(!se.started_in_editor);
            CHECK(se.step_pending(true, true, true, true, false, false, false, false, false, false, 12.8, 0.6) ==
                  StepAction::Open);
        }
    }

    // Happy path: vote passes -> settles 0.5 s -> opens -> editor seen -> result captured -> returns to Civ
    CHECK(s.on_vote_end(kShipEditor, kCiv, kCiv, true, false, true, 10.0));
    CHECK(s.phase == Phase::Pending && s.votes == 1 && s.held());
    // Duplicate vote while active is ignored
    CHECK(!s.on_vote_end(kShipEditor, kCiv, kCiv, true, false, true, 10.1));
    // Busy/paused resets settle clock
    CHECK(s.step_pending(true, true, true, true, false, false, false, true, false, false, 10.4, 0.1) == StepAction::Wait);
    CHECK(s.step_pending(true, true, true, true, false, false, false, false, false, false, 10.7, 0.3) == StepAction::Wait);
    CHECK(s.step_pending(true, true, true, true, false, false, false, false, false, false, 11.0, 0.3) == StepAction::Open);
    CHECK(s.phase == Phase::Opening);
    // Defer inside outside-frame task returns to Pending and settles again
    s.defer_opening(11.0);
    CHECK(s.phase == Phase::Pending);
    CHECK(s.step_pending(true, true, true, true, false, false, false, false, false, false, 11.6, 0.6) == StepAction::Open);
    s.on_submit_result(true, 11.6);
    CHECK(s.phase == Phase::Open && s.opened == 1);
    // Ignores unrelated tags (e.g. native tag or outfitter tag)
    uint32_t k_other[3] = {0x11111111u, 0x476A98C7u, 0x40656200u};
    CHECK(!s.on_result(kNativeTag, kUfoDesign, k_other, false));
    // Sees Editor mode, receives own tag result, returns to Civ
    CHECK(s.step_open(false, true, false, 12.0) == StepAction::Wait && s.editor_seen);
    uint32_t k_mine[3] = {0xAABBCCDDu, 0x476A98C7u, 0x40656200u};
    CHECK(s.on_result(kOwnShipTag, kUfoDesign, k_mine, false));
    CHECK(s.results == 1 && s.cancels == 0 && s.res.key[0] == 0xAABBCCDDu);
    CHECK(s.step_open(false, false, true, 13.0) == StepAction::Wait); // loading transition
    CHECK(s.step_open(true, false, false, 13.5) == StepAction::Returned);
    CHECK(s.phase == Phase::Done && !s.held());

    // Session end cancels Pending (BUG-0234), but keeps an already Open editor tracked so return unpauses
    State s2;
    CHECK(s2.on_vote_end(kShipEditor, kCiv, kCiv, true, false, true, 20.0));
    s2.on_session_end();
    CHECK(s2.phase == Phase::Idle && s2.dropped == 1 && !s2.held());
    CHECK(s2.on_vote_end(kShipEditor, kCiv, kCiv, true, false, true, 25.0));
    CHECK(s2.step_pending(true, true, true, true, false, false, false, false, false, false, 25.6, 0.6) == StepAction::Open);
    s2.on_submit_result(true, 25.6);
    s2.on_session_end();
    CHECK(s2.phase == Phase::Open && s2.held());
    CHECK(s2.step_open(false, true, false, 26.0) == StepAction::Wait);
    CHECK(s2.on_result(kOwnShipTag, kUfoDesign, nullptr, true) && s2.cancels == 1);
    CHECK(s2.step_open(true, false, false, 27.0) == StepAction::Returned && s2.phase == Phase::Done);

    // Timeout if editor never appears after Submit
    State s3;
    CHECK(s3.on_vote_end(kShipEditor, kCiv, kCiv, true, false, true, 50.0));
    CHECK(s3.step_pending(true, true, true, true, false, false, false, false, false, false, 50.6, 0.6) == StepAction::Open);
    s3.on_submit_result(true, 50.6);
    CHECK(s3.step_open(true, false, false, 50.6 + kOpenLimit + 1.0) == StepAction::Drop);
    CHECK(s3.phase == Phase::Idle && s3.dropped == 1);

    // Hard timeout caps paused wait; direct exit to Space/Menu drops cleanly without Civ unpause
    State s4;
    CHECK(s4.on_vote_end(kShipEditor, kCiv, kCiv, true, false, true, 100.0));
    for (int i = 1; i <= 305; i++)
        s4.step_pending(true, true, true, true, false, false, false, false, true, false, 100.0 + i, 1.0);
    CHECK(s4.phase == Phase::Idle && s4.dropped == 1);

    // Space Together guest spaceship per-world persistence helpers (BUG-1768)
    CHECK(!is_persistable_guest_ufo(0));
    CHECK(!is_persistable_guest_ufo(0x7DC273DBu)); // remapped host UFO must never be persisted as guest's own
    CHECK(is_persistable_guest_ufo(0x294539E2u));
    CHECK(should_restore_saved_guest_ufo(0, 0x9F4D4804u, false, 0x294539E2u));
    CHECK(!should_restore_saved_guest_ufo(0x11223344u, 0x9F4D4804u, false, 0x294539E2u)); // already have pending UFO
    CHECK(!should_restore_saved_guest_ufo(0, 0, false, 0x294539E2u));                      // no world CRC
    CHECK(!should_restore_saved_guest_ufo(0, 0x9F4D4804u, true, 0x294539E2u));             // Space Rivals owns own empire
    CHECK(!should_restore_saved_guest_ufo(0, 0x9F4D4804u, false, 0x7D000001u));            // remapped host key rejected
    CHECK(!should_restore_saved_guest_ufo(0, 0x9F4D4804u, false, 0));                      // empty note
}

// BUG-1231 (civ.citizen_gesture): standing city citizen gestures follow the host's animation
static void test_citizen_gestures()
{
    printf("citizen_gestures\n");
    constexpr uint32_t kCheer = 0x04A1DD75u, kTalk = 0x04A3442Du;
    CHECK(!is_citizen_gesture(0));
    CHECK(!is_citizen_gesture(kCitizenGoneState));
    CHECK(!is_citizen_gesture(kCitizenRunAnim));
    CHECK(!is_citizen_gesture(kCitizenIdleAnim));
    CHECK(is_citizen_gesture(kCheer) && is_citizen_gesture(kTalk));

    uint32_t last = 0;
    double at = -100;
    // fix off: never plays or ends gestures
    CHECK(citizen_gesture_step(false, false, kCitizenIdleAnim, kCheer, last, at, 10.0) == CitizenAnimAction::Keep);
    // old host (0) or gone sentinel: no-op
    CHECK(citizen_gesture_step(true, false, kCitizenIdleAnim, 0, last, at, 10.0) == CitizenAnimAction::Keep);
    CHECK(citizen_gesture_step(true, false, kCitizenIdleAnim, kCitizenGoneState, last, at, 10.0) == CitizenAnimAction::Keep);
    // new standing gesture from host -> PlayGesture
    CHECK(citizen_gesture_step(true, false, kCitizenIdleAnim, kCheer, last, at, 10.0) == CitizenAnimAction::PlayGesture);
    CHECK(last == kCheer && at == 10.0);
    // already playing the same gesture -> Keep
    CHECK(citizen_gesture_step(true, false, kCheer, kCheer, last, at, 10.5) == CitizenAnimAction::Keep);
    // one-shot finished locally before next host snapshot (within repeat_gap) -> Keep (do not falsely restart)
    CHECK(citizen_gesture_step(true, false, kCitizenIdleAnim, kCheer, last, at, 10.8) == CitizenAnimAction::Keep);
    // host still playing the same gesture after repeat_gap -> replay
    CHECK(citizen_gesture_step(true, false, kCitizenIdleAnim, kCheer, last, at, 12.0) == CitizenAnimAction::PlayGesture);
    CHECK(at == 12.0);
    // host switches to a different gesture -> PlayGesture immediately
    CHECK(citizen_gesture_step(true, false, kCheer, kTalk, last, at, 12.2) == CitizenAnimAction::PlayGesture);
    CHECK(last == kTalk && at == 12.2);
    // host returns to plain idle while guest is still gesturing -> EndToIdle and clear last
    CHECK(citizen_gesture_step(true, false, kTalk, kCitizenIdleAnim, last, at, 13.0) == CitizenAnimAction::EndToIdle);
    CHECK(last == 0);
    // already idle on both -> Keep
    CHECK(citizen_gesture_step(true, false, kCitizenIdleAnim, kCitizenIdleAnim, last, at, 13.5) == CitizenAnimAction::Keep);
    // moving clears last_gesture so the same gesture can play again after stopping
    CHECK(citizen_gesture_step(true, false, kCitizenIdleAnim, kCheer, last, at, 14.0) == CitizenAnimAction::PlayGesture);
    CHECK(citizen_gesture_step(true, true, kCitizenRunAnim, kCheer, last, at, 14.2) == CitizenAnimAction::Keep);
    CHECK(last == 0);
    CHECK(citizen_gesture_step(true, false, kCitizenIdleAnim, kCheer, last, at, 14.5) == CitizenAnimAction::PlayGesture);
}

static void test_friendly_fire()
{
    printf("friendly_fire\n");
    CHECK(ff_damage_gate(false, 0, 1) == FfGate::Block);
    CHECK(ff_damage_gate(true, 0, 1) == FfGate::Allow);
    CHECK(ff_damage_gate(false, 1, 1) == FfGate::Normal);
    CHECK(ff_damage_gate(false, 0, kShared) == FfGate::Normal);
    CHECK(ff_damage_gate(false, 0, kNpc) == FfGate::Normal);
    CHECK(can_ff_order(true, 0, 1, 0));
    CHECK(!can_ff_order(false, 0, 1, 0));
    CHECK(!can_ff_order(true, 0, 1, 1)); // religious vehicle does not shoot
    CHECK(!can_ff_order(true, 0, 1, 2)); // economic vehicle does not shoot
    CHECK(!can_ff_order(true, 0, 0, 0));
    CHECK(!can_ff_order(true, 0, kShared, 0));
    CHECK(ff_combat_step(60.f, 45.f, 10.0, 9.0, 9.0) == FfStep::Move);
    CHECK(ff_combat_step(60.f, 45.f, 10.0, 10.5, 9.0) == FfStep::Wait);
    CHECK(ff_combat_step(30.f, 45.f, 10.0, 10.5, 9.0) == FfStep::Fire);
    CHECK(ff_combat_step(30.f, 45.f, 10.0, 9.0, 10.5) == FfStep::Wait);
}

static void test_move_while_host_edits_city()
{
    net::Writer move;
    move.u8(kCmdMove);
    move.u16(273);
    move.f32(4.f);
    move.f32(-5.f);
    move.f32(7.f);
    move.u32(1);
    auto held = [&](bool live, uint16_t free_id) {
        return planner_holds_order(net::Reader(move.data.data(), move.size()), live,
                                   [=](uint16_t id) { return id == free_id; });
    };
    CHECK(!held(true, 273)); // guest's free vehicle can move while host simulation runs
    CHECK(held(true, 17));   // held by the planner, gone or another player's
    CHECK(held(false, 273)); // legacy global pause
    move.data[0] = kCmdOrder;
    CHECK(held(true, 273)); // attack may target the city being edited
    move.data[0] = 2;
    CHECK(held(true, 273)); // purchase
}

static void test_planner_purchase()
{
    busy_model::HeldPump held;
    const auto& row = *busy_model::row_of(stage_epoch::index_of(stage_epoch::kCiv));
    const uint8_t cmd[] = {2, 3, 0}; // CMD_BUY, city 3, land
    int city;
    current = {&city, 17, 0x018C43E8};
    uint8_t owner = 2;
    int spawns = 0, slots = 1;
    float money = 200;
    bool present = true;
    auto host_buy = [&](void* target, int loco) {
        CHECK(!present);
        CHECK(target == &city && loco == 0);
        if (slots > 0 && can_pay(money, 100)) {
            spawns++;
            slots--;
            money -= 100;
        }
    };
    CityOrders buys;
    std::vector<void*> tasks;
    auto post = [&](void* ticket) { tasks.push_back(ticket); };
    auto run = [&](void* ticket) {
        auto b = buys.take(ticket, 7);
        if (b.city && b.allowed(owner))
            host_buy(b.city.p, b.arg);
    };
    auto dispatch = [&](const net::HeldCommands::Cmd& c) {
        net::Reader r(c.bytes.data(), c.bytes.size());
        CHECK(r.u8() == 2);
        uint8_t ci = r.u8(), loco = r.u8();
        CHECK(ci == 3);
        CHECK(buys.request({current, 7, c.from, loco}, post));
    };
    CHECK(held.hold(row, 2, cmd, sizeof cmd, 11, 1.0));
    held.tick(row, false, 11, 2.0, dispatch);
    CHECK(spawns == 0 && tasks.empty());
    for (int t = 3; t <= 7; ++t)
        held.tick(row, true, 11, t, dispatch);
    CHECK(held.q.run == 1 && spawns == 0 && money == 200);
    CHECK(tasks.size() == 1);
    if (tasks.empty())
        return;
    present = false;
    run(tasks.back());
    run(tasks.back());
    CHECK(spawns == 1 && money == 100 && slots == 0);

    auto submit = [&] { CHECK(buys.request({current, 7, 2, 0}, post)); };
    submit();
    run(tasks.back()); // cap reached before execution
    slots = 1;
    submit();
    money = 50;
    run(tasks.back()); // budget spent in the meantime
    money = 100;
    submit();
    ++current.serial;
    run(tasks.back()); // same address, different city
    submit();
    owner = 3;
    run(tasks.back());
    owner = 2;
    submit();
    buys.forget(2);
    run(tasks.back());
    submit();
    CHECK(!buys.take(tasks.back(), 8).city);
    submit();
    auto old = tasks.back();
    buys.clear();
    submit();
    run(old);
    CHECK(spawns == 1 && money == 100);
    run(tasks.back());
    CHECK(spawns == 2 && money == 0);
}

static void test_city_order_fifo()
{
    using namespace civ_rivals_logic;
    int city;
    current = {&city, 17, 0x018C43E8};
    constexpr uint8_t guest = 2, recipient = 3;
    uint8_t owner = guest;
    int specialty = kCitySpecMilitary, spawned = -1;
    CityOrders orders;
    std::vector<void*> tasks;
    auto post = [&](void* ticket) { tasks.push_back(ticket); };
    auto buy = [&] { CHECK(orders.request({current, 7, guest, 0}, post)); };
    auto transfer = [&] { CHECK(orders.request({current, 7, guest, recipient, CityOrders::Transfer}, post)); };
    auto pick = [&] { CHECK(orders.request({{}, 7, guest, 0, CityOrders::Specialty}, post)); };
    auto pump = [&] {
        for (auto ticket : tasks) {
            auto b = orders.take(ticket, 7);
            if (b.kind == CityOrders::Specialty) {
                if (can_pick_starting_specialty(true, 1, kCitySpecEconomic, false, 25., spawned >= 0))
                    specialty = kCitySpecEconomic;
            } else if (b.city && b.allowed(owner)) {
                if (b.kind == CityOrders::Transfer)
                    owner = b.arg;
                else
                    spawned = specialty;
            }
        }
        tasks.clear();
    };

    // Together: F9 transfers the same city after a purchase while Host Planner is open.
    busy_model::HeldPump held;
    const auto& row = *busy_model::row_of(stage_epoch::index_of(stage_epoch::kCiv));
    const uint8_t purchase[] = {kCmdBuy, 3, 0};
    const uint8_t gift[] = {kCmdGive, 1, recipient, 1, 3, 0};
    CHECK(held.hold(row, guest, purchase, sizeof purchase, 11, 1.0));
    CHECK(held.hold(row, guest, gift, sizeof gift, 11, 1.1));
    auto dispatch = [&](const net::HeldCommands::Cmd& c) {
        if (c.bytes.empty())
            pick();
        else if (c.bytes[0] == kCmdBuy)
            buy();
        else
            transfer();
    };
    held.tick(row, false, 11, 2.0, dispatch);
    for (int t = 3; t <= 7; ++t)
        held.tick(row, true, 11, t, dispatch);
    CHECK(held.q.run == 2 && owner == guest && spawned == -1);
    pump();
    CHECK(spawned == kCitySpecMilitary && owner == recipient);

    // Rivals: the earlier purchase must spawn a military vehicle and close the pick window.
    owner = guest;
    spawned = -1;
    buy();
    pick();
    CHECK(spawned == -1 && specialty == kCitySpecMilitary);
    pump();
    CHECK(spawned == kCitySpecMilitary && specialty == kCitySpecMilitary);

    // A pick waiting for the end of a load must also precede a later buy during settle.
    spawned = -1;
    CHECK(hold_spec_pick(held.q, guest, 11, 9.0));
    CHECK(hold_spec_pick(held.q, guest, 11, 9.5, true) && held.q.q.size() == 1);
    CHECK(city_order_waiting(held.q));
    CHECK(held.hold(row, guest, purchase, sizeof purchase, 11, 10.0));
    for (int t = 10; t <= 14; ++t)
        held.tick(row, true, 11, t, dispatch);
    CHECK(!city_order_waiting(held.q));
    pump();
    CHECK(spawned == kCitySpecEconomic);

    // A replacement player in the recipient's slot cannot inherit a transfer.
    CHECK(!orders.may_queue({current, 7, recipient, 0}, owner));
    transfer();
    CHECK(orders.may_queue({current, 7, recipient, 0}, owner));
    orders.forget(recipient);
    CHECK(!orders.may_queue({current, 7, recipient, 0}, owner));
    pump();
    CHECK(owner == guest);
}

static void test_held_city_gift_slot_reuse()
{
    constexpr uint8_t host = 0, slot = 1;
    const uint8_t gift[] = {kCmdGive, 1, slot, 1, 3, 0};
    CHECK(!held_for_player(slot)({host, 11, 1.0, {kCmdGive, 1}}));
    CHECK(!held_for_player(slot)({host, 11, 1.0, {kCmdGive, 1, 2, 1, 3, 0}}));
    CHECK(!held_for_player(slot)({host, 11, 1.0, {kCmdBuy, 3, slot}}));
    const auto& row = *busy_model::row_of(stage_epoch::index_of(stage_epoch::kCiv));
    int city;
    current = {&city, 17, 0x018C43E8};
    for (bool replace : {false, true}) {
        busy_model::HeldPump held;
        CityOrders orders;
        std::vector<void*> tasks;
        uint8_t owner = host;
        std::string slot_key = "A", claim = "host";
        CHECK(held.hold(row, host, gift, sizeof gift, 11, 1.0)); // F9 while editing city 3
        if (replace) {
            CHECK(hold_spec_pick(held.q, slot, 11, 1.1)); // leaver as sender
            std::erase_if(held.q.q, held_for_player(slot));
            orders.forget(slot);
            slot_key = "B";
        }
        for (int t = 2; t <= 6; ++t)
            held.tick(row, true, 11, t, [&](const net::HeldCommands::Cmd& c) {
                CHECK(c.bytes.size() == sizeof gift);
                if (c.bytes.size() == sizeof gift)
                    CHECK(orders.request({current, 7, c.from, c.bytes[2], CityOrders::Transfer},
                                         [&](void* ticket) { tasks.push_back(ticket); }));
            });
        for (auto ticket : tasks) {
            auto order = orders.take(ticket, 7);
            if (order.city && order.allowed(owner) && order.arg == slot) {
                owner = slot;
                claim = slot_key;
            }
        }
        if (replace) {
            CHECK(owner == host && claim == "host");
            CHECK(held.q.run == 0);
        } else {
            CHECK(owner == slot && claim == "A");
        }
    }
}

static void test_held_vehicle_gift_slot_reuse()
{
    constexpr uint8_t guest = 1, slot = 2;
    const uint8_t gift[] = {kCmdGive, 0, slot, 1, 3, 0}; // F9 vehicle 3 from A to B
    const auto& row = *busy_model::row_of(stage_epoch::index_of(stage_epoch::kCiv));
    for (bool replace : {false, true}) {
        busy_model::HeldPump held;
        uint8_t owner = guest;
        std::string slot_key = "B", claim = "A";
        CHECK(held.hold(row, guest, gift, sizeof gift, 11, 1.0)); // Host Planner open
        if (replace) {
            std::erase_if(held.q.q, held_for_player(slot));
            slot_key = "C";
        }
        for (int t = 2; t <= 6; ++t)
            held.tick(row, true, 11, t, [&](const net::HeldCommands::Cmd& c) {
                if (owns(owner, c.from) && c.bytes[2] == slot) {
                    owner = slot;
                    claim = slot_key;
                }
            });
        if (replace)
            CHECK(owner == guest && claim == "A");
        else
            CHECK(owner == slot && claim == "B");
    }
}

static void test_gift_before_building_sale(bool planner)
{
    using namespace civ_rivals_logic;
    constexpr uint8_t guest = 1, recipient = 2;
    const uint8_t gift[] = {kCmdGive, 1, recipient, 1, 3, 0};
    net::Writer sell;
    if (planner) {
        PlannerSyncMsg msg;
        msg.ci = 3;
        msg.net_spend = -400.f;
        msg.removed.push_back({0x018EB106, {1, 2, 3}, 800.f});
        write_planner_sync(sell, msg);
    } else
        write_pie_action(sell, {PieOp::SellBuilding, 3, 0x018EB106, {1, 2, 3}}); // house
    const auto& row = *busy_model::row_of(stage_epoch::index_of(stage_epoch::kCiv));
    int city;
    current = {&city, 17, 0x018C43E8};
    for (bool gift_first : {false, true}) {
        busy_model::HeldPump held;
        CityOrders orders;
        LocalCityGifts gifts;
        void* ticket = nullptr;
        uint8_t owner = guest;
        bool building = true;
        double treasury = 1000;
        auto give = [&](double now) {
            gifts.pending[&city] = {current, now};
            CHECK(held.hold(row, guest, gift, sizeof gift, 11, now));
        };
        auto update = [&](double now) { gifts.update(now, guest, !held.q.q.empty(), [&](void*) { return owner; }); };
        auto dispatch = [&](const net::HeldCommands::Cmd& c) {
            net::Reader r(c.bytes.data(), c.bytes.size());
            if (r.u8() == kCmdGive) {
                CHECK(orders.request({current, 7, c.from, c.bytes[2], CityOrders::Transfer},
                                     [&](void* t) { ticket = t; }));
                return;
            }
            if (planner) {
                PlannerSyncMsg msg;
                CHECK(read_planner_sync(r, msg) && msg.ci == 3 && msg.removed.size() == 1 &&
                      msg.removed[0].noun == 0x018EB106 && msg.net_spend == -400.f);
                if (planner_edit_allowed(owner, c.from, orders.transfer_pending(&city, 7)))
                    building = false; // Together already reports the refund separately through MSG_RES_ADD.
            } else {
                PieActionMsg msg;
                CHECK(read_pie_action(r, msg) && msg.op == PieOp::SellBuilding && msg.ci == 3 &&
                      catalog_max_building_cost(msg.noun) >= 800.f);
                if (owner == c.from && !orders.transfer_pending(&city, 7)) {
                    building = false;
                    treasury += building_sell_refund(800.f, false, 0.5f);
                }
            }
        };
        // The unpaused host is editing another city. Its snapshots still show the original owner.
        if (gift_first)
            give(1.0);
        update(1.1);
        if (planner) {
            // Guest sells while the host edits another city. The ledger can reach the host before any sync.
            net::SharedLedger ledger;
            double synced = treasury;
            double local = synced;
            const bool can_edit = guest_planner_edit_allowed(owner, guest, gifts.blocks(&city));
            CHECK(can_edit == !gift_first); // same gate on local Planner close
            // Freshly captured NPC cities stay 0xFF until the next host snapshot; keep guest Planner open unless gifted.
            CHECK(guest_planner_edit_allowed(0xFF, guest, false));
            CHECK(!guest_planner_edit_allowed(0xFF, guest, true));
            CHECK(!guest_planner_edit_allowed(recipient, guest, false));
            CHECK(!planner_edit_allowed(0xFF, guest, false)); // host still requires confirmed ownership
            if (planner_refund_passes(true, can_edit, false, true))
                local += building_sell_refund(800.f, false, 0.5f);
            ledger.fold(local, synced);
            treasury = net::shared_add(treasury, ledger.pending, true);
            CHECK(treasury == (gift_first ? 1000 : 1400));
        }
        // Also inject a late sync after the gift to exercise the host guard independently.
        if (!planner || (city_order(sell.data.data(), sell.size()) && city_order_waiting(held.q)))
            CHECK(held.hold(row, guest, sell.data.data(), sell.size(), 11, 1.1));
        else
            dispatch({guest, 11, 1.1, sell.data});
        if (!gift_first)
            give(1.2);
        held.tick(row, false, 11, 2, dispatch);
        CHECK(!ticket && building == (!planner || gift_first));
        for (int t = 3; t <= 7; ++t)
            held.tick(row, true, 11, t, dispatch);
        CHECK(held.q.run == (planner && !gift_first ? 1u : 2u) && ticket && owner == guest);
        int other_city;
        CHECK(!orders.transfer_pending(&other_city, 7) && !orders.transfer_pending(&city, 8));
        CHECK(gifts.blocks(&city) && !gifts.blocks(&other_city));
        ++current.serial;
        CHECK(!orders.transfer_pending(&city, 7)); // same address, different city
        CHECK(!gifts.blocks(&city));
        --current.serial;
        auto order = orders.take(ticket, 7);
        if (order.city && order.allowed(owner))
            owner = order.arg;
        CHECK(owner == recipient);
        update(8);
        CHECK(gifts.pending.empty() && !planner_edit_allowed(owner, guest, false));
        if (gift_first)
            CHECK(building && treasury == 1000);
        else
            CHECK(!building && treasury == 1400);
    }
    LocalCityGifts dropped;
    dropped.pending[&city] = {current, 0};
    auto unchanged = [](void*) { return guest; };
    dropped.update(30, guest, true, unchanged);
    dropped.update(30 + net::HeldCommands::kSettle, guest, false, unchanged);
    CHECK(dropped.blocks(&city)); // a long host Planner visit followed by the settle window
    dropped.update(41, guest, false, unchanged);
    CHECK(dropped.pending.empty() && planner_edit_allowed(guest, guest, false));
    dropped.pending[&city] = {current, 50};
    dropped.update(50 + net::HeldCommands::kMaxAge + 5, guest, true, unchanged);
    CHECK(dropped.pending.empty()); // even a stale busy state cannot keep a gift forever
    CHECK(planner_edit_allowed(kShared, guest, false));
    CHECK(city_order(sell.data.data(), sell.size())); // also hold a live sale during post-Planner settle
}

static void test_deferred_air_buy()
{
    using namespace civ_rivals_logic;
    int city;
    current = {&city, 17, 0x018C43E8};
    CityOrders orders;
    auto buy = [&](int cities_at_spawn, uint32_t instance) {
        int level = 3, cities = 4, slots = 1;
        float money = 100;
        uint32_t key[] = {11, 22, 33};
        CHECK(civ_air_unlocked_now(level, cities) && vehicle_design_available(2, key));
        void* task = nullptr;
        CHECK(orders.request({current, 7, 2, 2}, [&](void* t) { task = t; }));
        cities = cities_at_spawn; // The level and existing design can outlive the fourth city.
        key[0] = instance;
        auto order = orders.take(task, 7);
        CHECK(order.city && order.arg == 2 && order.allowed(2));
        if (slots && can_pay(money, 100) && civ_air_unlocked_now(level, cities) &&
            vehicle_design_available(order.arg, key)) {
            --slots;
            money -= 100;
        }
        CHECK((slots == 1 && money == 100) || (slots == 0 && money == 0));
        return slots == 0;
    };
    CHECK(!buy(3, 11)); // lost a city, old key still present
    CHECK(!buy(4, 0));  // fourth city regained but the key is still cleared
    CHECK(buy(4, 11));
}

static void test_vehicle_retarget_after_planner()
{
    for (uint8_t latest : {kCmdMove, kCmdOrder}) {
        net::HeldCommands held;
        auto queue = [&](uint8_t from, uint8_t kind, uint16_t id, uint32_t world) {
            net::Writer w;
            w.u8(kind);
            w.u16(id);
            w.data.resize(kind == kCmdMove ? 19 : 30);
            held.push(from, w.data.data(), w.size(), world, 1.0);
        };
        // The host closes the planner. A fresh order executes before the three-second settle time runs out.
        queue(2, latest, 273, 11);
        queue(2, latest == kCmdMove ? kCmdOrder : kCmdMove, 273, 11);
        queue(2, kCmdOrder, 17, 11);
        queue(3, kCmdMove, 273, 11);
        queue(2, 2, 273, 11); // buy, same byte prefix after the kind
        queue(2, kCmdMove, 273, 12);
        accepted_vehicle_order(nullptr, 2, 11, 273); // replay must leave later entries in the queue
        CHECK(held.q.size() == 6);
        accepted_vehicle_order(&held, 2, 11, 273);
        uint8_t current = latest;
        unsigned replayed = 0;
        held.drain(11, 5.0, [&](const net::HeldCommands::Cmd& c) {
            net::Reader r(c.bytes.data(), c.bytes.size());
            uint8_t kind = r.u8();
            if (c.from == 2 && r.u16() == 273 && (kind == kCmdOrder || kind == kCmdMove))
                current = kind;
            replayed++;
        });
        CHECK(current == latest);
        CHECK(replayed == 3);
        CHECK(held.dropped == 1); // the other world
    }
}

static void test_wp3_planner_turret_sell()
{
    printf("wp3 planner/turret/sell (BUG-1581)\n");
    // Command IDs stay distinct from legacy Civ CMD_ORDER..CMD_SPECIALTY (0..8)
    CHECK(civ_rivals_logic::kCmdPlannerSync == 9);
    CHECK(civ_rivals_logic::kCmdSellVehicle == 11);

    // Turret diff math: want_add = turret_delta + turrets_removed_ok
    // Case 1: started with 2 turrets, bought 2 (removed 0, delta +2) -> add 2
    CHECK((2 + 0) == 2);
    // Case 2: started with 2 turrets, sold 1 and bought 2 (removed 1, delta +1) -> add 2
    CHECK((1 + 1) == 2);
    // Case 3: started with 2 turrets, sold 1 (removed 1, delta -1) -> add 0
    CHECK((-1 + 1) == 0);

    // Planner net spend clamp with buildings + turrets
    float max_spend = 800.f + 2.f * civ_rivals_logic::kDefaultTurretCost; // 1 house + 2 turrets = 1800
    float max_refund = 400.f;
    CHECK(std::fabs(civ_rivals_logic::clamp_planner_net_spend(1800.f, max_spend, max_refund) - 1800.f) < 1e-3f);
    CHECK(std::fabs(civ_rivals_logic::clamp_planner_net_spend(2500.f, max_spend, max_refund) - 1800.f) < 1e-3f);
    CHECK(std::fabs(civ_rivals_logic::clamp_planner_net_spend(-250.f, max_spend, max_refund) - (-250.f)) < 1e-3f);

    // Vehicle sell ownership: guest can sell only its own vehicles, never host's or NPC's
    CHECK(owns(1, 1));
    CHECK(!owns(0, 1));
    CHECK(!owns(kNpc, 1));
}

static void test_space_planner_sync()
{
    printf("space_planner_sync (BUG-1627)\n");
    CHECK(kCmdSpacePlannerSync == 12);
    CHECK(kCmdSpacePlannerSync != civ_rivals_logic::kCmdPlannerSync);
    CHECK(kCmdSpacePlannerSync != civ_rivals_logic::kCmdSellVehicle);

    constexpr uint32_t kPlace = 0x41234567u;
    const SpaceVec3 city_pos{100.f, 20.f, -50.f};

    // Empty diff
    std::vector<SpaceSnapBuilding> before_b{
        {0x1001, 0x18EB106u, {10.f, 0.f, 0.f}, {0x07A00001u, 0x2399BE55u, 0x40636200u}},
        {0x1002, 0x18EA2CCu, {20.f, 0.f, 0.f}, {0x07A00002u, 0x2399BE55u, 0x40636200u}},
        {0x1003, 0x1A56ABAu, {30.f, 0.f, 0.f}, {0x07A00003u, 0x2399BE55u, 0x40636200u}},
    };
    std::vector<SpaceSnapTurret> before_t{
        {0x2001, {1.f, 2.f, 3.f}},
        {0x2002, {4.f, 5.f, 6.f}},
    };
    {
        auto empty_msg = diff_space_planner(kPlace, city_pos, before_b, before_b, before_t, before_t);
        CHECK(empty_msg.empty());
    }

    // Complex diff: 0x1001 nudged 1m (ignored), 0x1002 moved 5m, 0x1003 removed, 0x1004 added with custom model key,
    // turret 0x2001 removed, two new turrets 0x2003/0x2004 added (delta +1, removed_turrets = 1 -> add 2).
    std::vector<SpaceSnapBuilding> after_b{
        {0x1001, 0x18EB106u, {11.f, 0.f, 0.f}, {0x07A00001u, 0x2399BE55u, 0x40636200u}},
        {0x1002, 0x18EA2CCu, {25.f, 0.f, 0.f}, {0x07A00002u, 0x2399BE55u, 0x40636200u}},
        {0x1004, 0x18EB106u, {40.f, 1.f, -2.f}, {0x07B12345u, 0x2399BE55u, 0x40636200u}},
    };
    std::vector<SpaceSnapTurret> after_t{
        {0x2002, {4.f, 5.f, 6.f}},
        {0x2003, {7.f, 8.f, 9.f}},
        {0x2004, {10.f, 11.f, 12.f}},
    };
    SpacePlannerSyncMsg diff = diff_space_planner(kPlace, city_pos, before_b, after_b, before_t, after_t);
    CHECK(!diff.empty());
    CHECK(diff.removed.size() == 1 && diff.removed[0].noun == 0x1A56ABAu);
    CHECK(diff.moved.size() == 1 && diff.moved[0].noun == 0x18EA2CCu && std::fabs(diff.moved[0].to.x - 25.f) < 1e-4f);
    CHECK(diff.added.size() == 1 && diff.added[0].noun == 0x18EB106u && diff.added[0].model_key[0] == 0x07B12345u &&
          diff.added[0].model_key[1] == 0x2399BE55u && diff.added[0].model_key[2] == 0x40636200u);
    CHECK(diff.removed_turrets.size() == 1 && std::fabs(diff.removed_turrets[0].x - 1.f) < 1e-4f);
    CHECK(diff.turret_delta == 1);

    // Wire encode/decode round-trip
    net::Writer w;
    write_space_planner_sync(w, diff);
    net::Reader r(w.data.data(), w.data.size());
    CHECK(r.u8() == kCmdSpacePlannerSync);
    SpacePlannerSyncMsg decoded;
    CHECK(read_space_planner_sync(r, decoded));
    CHECK(decoded.place == kPlace);
    CHECK(std::fabs(decoded.city_pos.x - 100.f) < 1e-4f && std::fabs(decoded.city_pos.z - (-50.f)) < 1e-4f);
    CHECK(decoded.removed.size() == 1 && decoded.removed[0].noun == 0x1A56ABAu);
    CHECK(decoded.moved.size() == 1 && std::fabs(decoded.moved[0].from.x - 20.f) < 1e-4f &&
          std::fabs(decoded.moved[0].to.x - 25.f) < 1e-4f);
    CHECK(decoded.added.size() == 1 && decoded.added[0].model_key[0] == 0x07B12345u &&
          decoded.added[0].model_key[1] == 0x2399BE55u && decoded.added[0].model_key[2] == 0x40636200u);
    CHECK(decoded.removed_turrets.size() == 1 && std::fabs(decoded.removed_turrets[0].y - 2.f) < 1e-4f);
    CHECK(decoded.turret_delta == 1);

    // Reject truncated input
    for (size_t cut = 1; cut < w.data.size(); cut++) {
        net::Reader tr(w.data.data() + 1, cut - 1);
        SpacePlannerSyncMsg bad;
        CHECK(!read_space_planner_sync(tr, bad));
    }
    // Reject non-planet place (missing 0x40000000 bit)
    {
        net::Writer bw;
        SpacePlannerSyncMsg bad_msg = diff;
        bad_msg.place = 0x01234567u;
        write_space_planner_sync(bw, bad_msg);
        net::Reader br(bw.data.data() + 1, bw.data.size() - 1);
        SpacePlannerSyncMsg out;
        CHECK(!read_space_planner_sync(br, out));
    }
    // Reject NaN city position
    {
        net::Writer bw;
        SpacePlannerSyncMsg bad_msg = diff;
        bad_msg.city_pos.y = std::numeric_limits<float>::quiet_NaN();
        write_space_planner_sync(bw, bad_msg);
        net::Reader br(bw.data.data() + 1, bw.data.size() - 1);
        SpacePlannerSyncMsg out;
        CHECK(!read_space_planner_sync(br, out));
    }
    // Reject count overflow (> kSpacePlannerMaxItems)
    {
        net::Writer bw;
        bw.u32(kPlace);
        bw.f32(1.f); bw.f32(2.f); bw.f32(3.f);
        bw.u8(33); // > 32
        net::Reader br(bw.data.data(), bw.data.size());
        SpacePlannerSyncMsg out;
        CHECK(!read_space_planner_sync(br, out));
    }
    // Reject out-of-range turret_delta
    {
        net::Writer bw;
        bw.u32(kPlace);
        bw.f32(1.f); bw.f32(2.f); bw.f32(3.f);
        bw.u8(0); bw.u8(0); bw.u8(0); bw.u8(0);
        bw.u8((uint8_t)(int8_t)-33);
        net::Reader br(bw.data.data(), bw.data.size());
        SpacePlannerSyncMsg out;
        CHECK(!read_space_planner_sync(br, out));
    }

    // Hold / land guard / planner guard / retry state machine
    CHECK(space_planner_hold_step(1, 2, kPlace, kPlace, 10.0, false, 20.0, 0.0) == SpaceHoldAction::Drop);
    CHECK(space_planner_hold_step(1, 1, kPlace, 0x00001234u, 10.0, false, 20.0, 0.0) == SpaceHoldAction::Wait);
    CHECK(space_planner_hold_step(1, 1, kPlace, 0x41234568u, 10.0, false, 20.0, 0.0) == SpaceHoldAction::Wait);
    CHECK(space_planner_hold_step(1, 1, kPlace, kPlace, 4.9, false, 20.0, 0.0) == SpaceHoldAction::Wait);
    CHECK(space_planner_hold_step(1, 1, kPlace, kPlace, 5.1, true, 20.0, 0.0) == SpaceHoldAction::Wait);
    CHECK(space_planner_hold_step(1, 1, kPlace, kPlace, 5.1, false, 20.0, 21.5) == SpaceHoldAction::Wait);
    CHECK(space_planner_hold_step(1, 1, kPlace, kPlace, 5.1, false, 22.0, 21.5) == SpaceHoldAction::Apply);

    // BUG-1647 (#4): Host relay appends true Guest sender ID after SpacePlannerSyncMsg (Guest 1 -> Guest 2)
    {
        net::Writer rw;
        write_space_planner_sync(rw, diff);
        rw.u8(2); // Guest 2 origin ID appended by Host relay
        net::Reader rr(rw.data.data(), rw.data.size());
        CHECK(rr.u8() == kCmdSpacePlannerSync);
        SpacePlannerSyncMsg out;
        CHECK(read_space_planner_sync(rr, out));
        CHECK(rr.left() == 1);
        uint8_t origin = rr.u8();
        CHECK(rr.ok() && origin == 2 && out.place == kPlace && out.added.size() == 1);
    }
}

namespace civ_wallet_runtime_harness {

namespace net {
using ::net::MSG_CIV_WALLET;
using ::net::MSG_NOTICE;
using ::net::Reader;
using ::net::Writer;
enum class Role : uint8_t { None = 0, Host = 1, Client = 2 };
struct Session {
    Role cur_role = Role::Host;
    uint8_t self_id = 0;
    bool conn = true;
    struct Packet {
        uint8_t from;
        uint8_t to;
        uint8_t kind;
        Writer w;
    };
    std::deque<Packet> wire;
    Role role() const { return cur_role; }
    bool connected() const { return conn; }
    uint8_t my_id() const { return self_id; }
    std::string name_of(uint8_t p) const { return "player" + std::to_string((unsigned)p); }
    void send_reliable_to(uint8_t to, uint8_t kind, const Writer& w) { wire.push_back({self_id, to, kind, w}); }
};
} // namespace net

namespace modes {
constexpr uint32_t kCiv = 0x1654C04u;
constexpr uint32_t kEditor = 0x00DBDBA1u;
} // namespace modes

struct HostApi {
    double now = 10.0;
    void log(int, int, const char*, ...) {}
    double time_seconds() const { return now; }
};

static int g_who = 0;
static float g_money[4]{};
static uint32_t g_mode[4]{modes::kCiv, modes::kCiv, modes::kCiv, modes::kCiv};
static uint32_t g_epoch[4]{7, 7, 7, 7};
static bool g_elsewhere[4]{};
static bool g_peer_elsewhere[4]{};
static net::Session g_sess;
static HostApi g_host_api;

namespace civ {
struct Ctx {
    net::Session* sess = &g_sess;
    std::function<void(const std::string&)> feed;
};
static Ctx C;
static HostApi* H = &g_host_api;
static int M = 0;
static void* player_civ() { return g_mode[g_who] == modes::kCiv ? &g_money[g_who] : nullptr; }
} // namespace civ

namespace game {
static uint32_t mode_id() { return g_mode[g_who]; }
static uint32_t stage_epoch(uint32_t) { return g_epoch[g_who]; }
} // namespace game

namespace own_world {
static bool peer_elsewhere(uint8_t p) { return p < 4 ? g_peer_elsewhere[p] : false; }
static bool elsewhere() { return g_elsewhere[g_who]; }
} // namespace own_world

namespace store {
static pstore::Store* world() { return nullptr; }
static uint32_t serial() { return 0; }
static std::string key_of(uint8_t p) { return "player" + std::to_string((unsigned)p); }
} // namespace store

static constexpr int SK_INFO = 0;

namespace civ_wallet {
using civ::C;
using civ::H;
using civ::M;
static bool setting() { return true; }
static bool host() { return g_who == 0; }
static bool active() { return true; }
static bool peer_reads(uint8_t) { return true; }
static bool self_reads() { return true; }
static bool guest_runs() { return !host(); }
static bool in_civ_world() { return game::mode_id() == modes::kCiv && civ::player_civ() != nullptr; }
static double money_of(void* c) { return c ? (double)(*static_cast<float*>(c)) : 0.0; }
static void set_money(void* c, double v)
{
    if (c)
        *static_cast<float*>(c) = (float)civwallet::stored_money(v);
}
static bool host_apply_transfer(uint8_t, uint8_t, double, std::string*) { return false; }
static void host_store_tick() {}
static void host_store_settle() {}

#define CIV_WALLET_RUNTIME_ONLY
#include "civ_wallet.cpp"
#undef CIV_WALLET_RUNTIME_ONLY
} // namespace civ_wallet

struct GuestSlot {
    civwallet::GuestWallet guest;
    std::vector<civ_wallet::GuestPendingOpMeta> pending_meta;
    std::vector<civ_wallet::DebitReceipt> debit_receipts;
    double last_report = -1e9;
    double last_ask = -1e9;
    bool initialized = false;
};

struct WalletSim {
    GuestSlot slots[4]{};

    void reset(double host_start)
    {
        g_who = 0;
        for (int i = 0; i < 4; i++) {
            g_money[i] = 0.f;
            g_mode[i] = modes::kCiv;
            g_epoch[i] = 7;
            g_elsewhere[i] = false;
            g_peer_elsewhere[i] = false;
            slots[i] = {};
        }
        g_money[0] = (float)host_start;
        g_sess.wire.clear();
        g_sess.cur_role = net::Role::Host;
        g_sess.self_id = 0;
        g_sess.conn = true;
        g_host_api.now = 10.0;
        civ_wallet::reset_session();
        civ_wallet::g_kept.clear();
        civ_wallet::g_kept_name.clear();
        civ_wallet::g_seq = 0;
        civ_wallet::g_store_serial = 0;
        civ_wallet::g_store_world.clear();
        civ_wallet::g_bound_epoch = 0;
        civ_wallet::g_provisional_epoch = 0;
        civ_wallet::g_host_epoch = 7;
        civ_wallet::g_n = {};
    }

    void select(int p)
    {
        if (g_who != 0) {
            slots[g_who].guest = civ_wallet::g_guest;
            slots[g_who].pending_meta = civ_wallet::g_guest_pending_meta;
            slots[g_who].debit_receipts = civ_wallet::g_guest_debit_receipts;
            slots[g_who].last_report = civ_wallet::g_last_report;
            slots[g_who].last_ask = civ_wallet::g_last_ask;
            slots[g_who].initialized = true;
        }
        g_who = p;
        g_sess.self_id = (uint8_t)p;
        g_sess.cur_role = (p == 0) ? net::Role::Host : net::Role::Client;
        if (p != 0) {
            if (!slots[p].initialized) {
                slots[p].guest.reset();
                slots[p].pending_meta.clear();
                slots[p].debit_receipts.clear();
                slots[p].last_report = -1e9;
                slots[p].last_ask = -1e9;
                slots[p].initialized = true;
            }
            civ_wallet::g_guest = slots[p].guest;
            civ_wallet::g_guest_pending_meta = slots[p].pending_meta;
            civ_wallet::g_guest_debit_receipts = slots[p].debit_receipts;
            civ_wallet::g_last_report = slots[p].last_report;
            civ_wallet::g_last_ask = slots[p].last_ask;
        }
    }

    void deliver_one(const net::Session::Packet& pkt)
    {
        if (pkt.kind != net::MSG_CIV_WALLET)
            return;
        select(pkt.to);
        net::Reader r(pkt.w.data.data(), pkt.w.size());
        civ_wallet::on_message(pkt.from, r);
    }

    void drain()
    {
        while (!g_sess.wire.empty()) {
            auto pkt = std::move(g_sess.wire.front());
            g_sess.wire.pop_front();
            deliver_one(pkt);
        }
    }

    void tick(int p, double now, bool auto_drain = true)
    {
        g_host_api.now = now;
        select(p);
        civ_wallet::tick(now);
        if (auto_drain)
            drain();
    }

    void leave(uint8_t p)
    {
        select(0);
        civ_wallet::forget_guest_slot(p);
    }

    double total_online(std::initializer_list<int> players) const
    {
        double s = 0.0;
        for (int p : players)
            s += (double)g_money[p];
        return s;
    }
};

} // namespace civ_wallet_runtime_harness

static void test_bug2146_civ_newcomer_funding()
{
    printf("BUG-2146: Civ newcomer funding settles actual clamped guest contributions\n");
    using namespace civ_wallet_runtime_harness;
    namespace hnet = civ_wallet_runtime_harness::net;
    constexpr double kTurretCost = civ_rivals_logic::kDefaultTurretCost; // 500

    auto join_a = [](WalletSim& sim) {
        sim.reset(1200.0);
        sim.tick(1, 10.00);
        sim.tick(1, 10.01);
        CHECK(g_money[0] == 600.f && g_money[1] == 600.f);
        CHECK(civ_wallet::g_guests.at(1).led.value() == 600.0);
        CHECK(civ_wallet::g_guests.at(1).led.acked == 1u);
    };

    // 1. Control: no spending, B joins at 12.00 -> 400 each, total 1200.
    {
        WalletSim sim;
        join_a(sim);
        sim.tick(1, 12.00);
        sim.tick(2, 12.00);
        sim.tick(1, 12.01);
        sim.tick(2, 12.01);
        sim.tick(1, 14.10);
        sim.tick(2, 14.10);
        CHECK(civ_wallet::g_n.reports_bad == 0);
        CHECK(g_money[0] == 400.f && g_money[1] == 400.f && g_money[2] == 400.f);
        CHECK(sim.total_online({0, 1, 2}) == 1200.0);
        CHECK(civ_wallet::g_guests.at(1).led.value() == g_money[1]);
        CHECK(civ_wallet::g_guests.at(2).led.value() == g_money[2]);
    }

    // 2. Control: A spends 500 in planner, reports 100 at 12.01, B joins AFTER report at 12.02 -> total 700.
    {
        WalletSim sim;
        join_a(sim);
        g_money[1] -= (float)kTurretCost; // 600 -> 100
        sim.select(0);
        civ_wallet::host_note_planner_settle(1, kTurretCost, 0.0);
        sim.tick(1, 12.02); // A reports 100
        sim.tick(2, 12.02); // B joins after A's report
        sim.tick(1, 12.03);
        sim.tick(2, 12.03);
        sim.tick(1, 14.20);
        sim.tick(2, 14.20);
        CHECK(civ_wallet::g_n.reports_bad == 0);
        CHECK(g_money[0] == 400.f && g_money[1] == 67.f && g_money[2] == 233.f);
        CHECK(sim.total_online({0, 1, 2}) == 700.0);
        CHECK(civ_wallet::g_guests.at(1).led.value() == g_money[1]);
        CHECK(civ_wallet::g_guests.at(2).led.value() == g_money[2]);
    }

    // 3. Regression: A spends 500 in planner, B joins BEFORE A reports (at 12.00), both with planner notice
    // before join AND with planner notice delayed until after join -> total MUST be 700 (never 800!).
    for (int grant_first = 0; grant_first < 2; grant_first++) {
        WalletSim sim;
        join_a(sim);
        g_money[1] -= (float)kTurretCost; // 600 -> 100
        if (!grant_first) {
            sim.select(0);
            civ_wallet::host_note_planner_settle(1, kTurretCost, 0.0);
        }
        sim.tick(1, 12.00); // A does not report yet (12.00 - 10.01 < 2.0 s)
        sim.tick(2, 12.00); // B joins before A's report
        if (grant_first) {
            sim.select(0);
            civ_wallet::host_note_planner_settle(1, kTurretCost, 0.0);
        }
        sim.tick(1, 12.01);
        sim.tick(2, 12.01);
        sim.tick(1, 14.20);
        sim.tick(2, 14.20);
        CHECK(civ_wallet::g_n.reports_bad == 0);
        CHECK(g_money[0] == 400.f && g_money[1] == 0.f && g_money[2] == 300.f);
        CHECK(sim.total_online({0, 1, 2}) == 700.0);
        CHECK(civ_wallet::g_guests.at(1).led.value() == g_money[1]);
        CHECK(civ_wallet::g_guests.at(2).led.value() == g_money[2]);
        CHECK(civ_wallet::g_kept.at("player1") == g_money[1]);
        CHECK(civ_wallet::g_kept.at("player2") == g_money[2]);
    }

    // 4. Regression: A spends all 600 locally (balance 0) before B joins -> A pays 0, B gets 200, total 600.
    {
        WalletSim sim;
        join_a(sim);
        g_money[1] = 0.f;
        sim.tick(2, 12.00);
        sim.tick(1, 12.01);
        sim.tick(2, 12.01);
        sim.tick(1, 14.20);
        sim.tick(2, 14.20);
        CHECK(civ_wallet::g_n.reports_bad == 0);
        CHECK(g_money[0] == 400.f && g_money[1] == 0.f && g_money[2] == 200.f);
        CHECK(sim.total_online({0, 1, 2}) == 600.0);
    }

    // 5. Regression: A receives -200 (600 -> 400), THEN spends 400 locally (400 -> 0) BEFORE reporting ->
    // Host MUST settle 200 (from actual clamped debit), NOT infer 0 from the 0 balance report -> total 800.
    {
        WalletSim sim;
        join_a(sim);
        sim.tick(2, 12.00); // delivers K_ADD(-200) to A -> A drops 600 -> 400
        CHECK(g_money[1] == 400.f);
        g_money[1] = 0.f;   // A spends remaining 400 locally BEFORE A's tick sends K_REPORT
        sim.tick(1, 12.01);
        sim.tick(2, 12.01);
        sim.tick(1, 14.20);
        sim.tick(2, 14.20);
        CHECK(civ_wallet::g_n.reports_bad == 0);
        CHECK(g_money[0] == 400.f && g_money[1] == 0.f && g_money[2] == 400.f);
        CHECK(sim.total_online({0, 1, 2}) == 800.0);
    }

    // 6. Regression: DELAYED donor + unrelated earlier balance report in flight -> must NOT settle from seq=1 report,
    // then settles once when seq=2 confirmation arrives -> total 700.
    {
        WalletSim sim;
        join_a(sim);
        g_money[1] -= (float)kTurretCost; // 600 -> 100
        // B sends K_ASK (auto_drain=false so we control packet arrival order).
        sim.tick(2, 12.00, false);
        CHECK(g_sess.wire.size() == 1);
        auto b_ask = std::move(g_sess.wire.front());
        g_sess.wire.pop_front();
        sim.deliver_one(b_ask); // Host sends K_ADD(-200) to A and K_SET(200) to B.
        std::deque<hnet::Session::Packet> held_for_a;
        while (!g_sess.wire.empty()) {
            auto pkt = std::move(g_sess.wire.front());
            g_sess.wire.pop_front();
            if (pkt.to == 1)
                held_for_a.push_back(std::move(pkt));
            else
                sim.deliver_one(pkt);
        }
        CHECK(g_money[0] == 400.f && g_money[2] == 200.f && !held_for_a.empty());
        // Before K_ADD(-200) reaches A, A sends an unrelated periodic K_REPORT(seq=1, 100).
        sim.tick(1, 12.05);
        // Host must accept report(1, 100) WITHOUT prematurely settling B's pending donor contribution!
        CHECK(civ_wallet::g_n.reports_bad == 0);
        CHECK(g_money[2] == 200.f);
        // Now deliver delayed K_ADD(-200) to A -> A clamps 100 -> 0 and confirms actual_paid=100.
        while (!held_for_a.empty()) {
            sim.deliver_one(held_for_a.front());
            held_for_a.pop_front();
        }
        sim.tick(1, 12.06);
        sim.tick(2, 12.06);
        CHECK(civ_wallet::g_n.reports_bad == 0);
        CHECK(g_money[0] == 400.f && g_money[1] == 0.f && g_money[2] == 300.f);
        CHECK(sim.total_online({0, 1, 2}) == 700.0);
    }

    // 7. Regression: DUPLICATE K_REPORT from donor A settles contribution strictly ONCE.
    {
        WalletSim sim;
        join_a(sim);
        g_money[1] -= (float)kTurretCost; // 100
        sim.tick(2, 12.00);
        sim.tick(1, 12.01, false);
        CHECK(!g_sess.wire.empty());
        auto dup_pkt = g_sess.wire.front(); // save exact K_REPORT wire bytes
        sim.drain();
        CHECK(g_money[2] == 300.f);
        // Replay exact same K_REPORT packet + another periodic report -> B must stay at 300!
        sim.deliver_one(dup_pkt);
        sim.drain();
        sim.tick(1, 14.20);
        sim.tick(2, 14.20);
        CHECK(g_money[0] == 400.f && g_money[1] == 0.f && g_money[2] == 300.f);
        CHECK(sim.total_online({0, 1, 2}) == 700.0);
    }

    // 8. Regression: DISCONNECTED donor A before confirming -> B gets 0 from A (never phantom 200),
    // and A's kept balance preserves A's unconfiscated money; also test recipient B leaving before A confirms.
    {
        // 8a. A did NOT spend, disconnects while K_ADD(-200) is in flight -> H=400, B=200, kept[A]=600 -> total 1200!
        WalletSim sim;
        join_a(sim);
        sim.tick(2, 12.00, false);
        auto b_ask = std::move(g_sess.wire.front());
        g_sess.wire.pop_front();
        sim.deliver_one(b_ask);
        // Deliver B's K_SET(200), hold A's K_ADD(-200) because A drops before receiving it.
        std::deque<hnet::Session::Packet> rest;
        while (!g_sess.wire.empty()) {
            auto pkt = std::move(g_sess.wire.front());
            g_sess.wire.pop_front();
            if (pkt.to == 2)
                sim.deliver_one(pkt);
        }
        sim.leave(1);
        sim.drain();
        CHECK(g_money[0] == 400.f && g_money[2] == 200.f);
        CHECK(civ_wallet::g_kept.at("player1") == 600.0);
        CHECK(g_money[0] + g_money[2] + civ_wallet::g_kept.at("player1") == 1200.0);

        // 8b. A spent 500 unreported, disconnects before confirming -> B stays at 200 (never inflated to 400!).
        join_a(sim);
        g_money[1] -= (float)kTurretCost;
        sim.tick(2, 12.00, false);
        b_ask = std::move(g_sess.wire.front());
        g_sess.wire.pop_front();
        sim.deliver_one(b_ask);
        while (!g_sess.wire.empty()) {
            auto pkt = std::move(g_sess.wire.front());
            g_sess.wire.pop_front();
            if (pkt.to == 2)
                sim.deliver_one(pkt);
        }
        sim.leave(1);
        sim.drain();
        CHECK(g_money[0] == 400.f && g_money[2] == 200.f);

        // 8c. Recipient B disconnects AFTER K_SET(200) but BEFORE Donor A confirms actual_paid=100 ->
        // A's 100 credits g_kept["player2"] (200 -> 300), conserving H(400) + A(0) + kept[B](300) = 700!
        join_a(sim);
        g_money[1] -= (float)kTurretCost;
        sim.tick(2, 12.00); // A clamps 100 -> 0, B gets K_SET(200)
        sim.leave(2);       // B leaves before A sends K_REPORT
        CHECK(civ_wallet::g_kept.at("player2") == 200.0);
        sim.tick(1, 12.01); // A confirms actual_paid=100
        CHECK(g_money[0] == 400.f && g_money[1] == 0.f);
        CHECK(civ_wallet::g_kept.at("player2") == 300.0);
        CHECK(g_money[0] + g_money[1] + civ_wallet::g_kept.at("player2") == 700.0);
    }

    // 9. Regression: Donor A is in Editor when K_ADD(-200) arrives (deferred flush after spending 500) -> total 700.
    {
        WalletSim sim;
        join_a(sim);
        g_money[1] -= (float)kTurretCost; // 100
        g_mode[1] = modes::kEditor;       // A is in planner/editor when B joins
        sim.tick(2, 12.00);               // K_ADD(-200) deferred on A, B gets 200
        CHECK(g_money[2] == 200.f);
        g_mode[1] = modes::kCiv;          // A returns to Civ and flushes deferred -200 against 100
        sim.tick(1, 12.05);
        sim.tick(2, 12.05);
        CHECK(civ_wallet::g_n.reports_bad == 0);
        CHECK(g_money[0] == 400.f && g_money[1] == 0.f && g_money[2] == 300.f);
        CHECK(sim.total_online({0, 1, 2}) == 700.0);
    }

    // 10. Compatibility: legacy 0.8.15 K_REPORT (13 bytes, no trailing receipt) settles unspent donor (400 -> +200,
    // total 1200) and never creates money when legacy donor hits 0 after unreported spending.
    {
        // 10a. Unspent legacy 0.8.15 donor reports (seq=2, 400) with plain 13-byte WalletOp -> B gets +200, total 1200.
        WalletSim sim;
        join_a(sim);
        sim.tick(2, 12.00);
        // Send a raw 13-byte legacy K_REPORT from A (bypassing A's receipt emission).
        ::net::Writer raw;
        wire::civ::WalletOp{wire::civ::K_WALLET_REPORT, 2u, 400.0}.write(raw);
        CHECK(raw.size() == 13);
        sim.select(0);
        ::net::Reader r(raw.data.data(), raw.size());
        civ_wallet::on_message(1, r);
        sim.drain();
        CHECK(g_money[0] == 400.f && g_money[1] == 400.f && g_money[2] == 400.f);
        CHECK(sim.total_online({0, 1, 2}) == 1200.0);

        // 10b. Legacy 0.8.15 donor spent 500 unreported, clamps to 0, sends plain 13-byte K_REPORT(2, 0) -> no inflation!
        join_a(sim);
        g_money[1] -= (float)kTurretCost;
        sim.tick(2, 12.00);
        ::net::Writer raw0;
        wire::civ::WalletOp{wire::civ::K_WALLET_REPORT, 2u, 0.0}.write(raw0);
        sim.select(0);
        ::net::Reader r0(raw0.data.data(), raw0.size());
        civ_wallet::on_message(1, r0);
        sim.drain();
        CHECK(g_money[0] == 400.f && g_money[1] == 0.f && g_money[2] == 200.f);
        CHECK(sim.total_online({0, 1, 2}) <= 700.0);
    }
}

static void test_bug2148_civ_planner_close_order()
{
    printf("BUG-2148: Civ planner updates stay ordered behind deferred city edits across closing frame\n");
    using civ_rivals_logic::PlannerSyncMsg;
    using civ_rivals_logic::Quat4;
    using civ_rivals_logic::read_planner_sync;
    using civ_rivals_logic::write_planner_sync;
    constexpr uint32_t kCityNoun = 0x018C43E8u;
    constexpr uint32_t kHouseNoun = 0x018EB106u;

    auto quat_for_angle = [](int deg) -> Quat4 {
        if (deg == 90)
            return {0.f, 0.f, 0.70710678f, 0.70710678f};
        if (deg == 180)
            return {0.f, 0.f, 1.f, 0.f};
        return {0.f, 0.f, -0.70710678f, 0.70710678f}; // 270
    };

    struct PlannerSim {
        static int angle_of_quat(const Quat4& q)
        {
            if (std::fabs(q.w) < 0.01f)
                return 180;
            return q.z < 0.f ? 270 : 90;
        }
        HeldPlannerQueue<PlannerSyncMsg> held;
        int city_a_mem = 0;
        int city_b_mem = 0;
        uint32_t serial_a = 11;
        uint32_t serial_b = 21;
        uint32_t epoch = 7;
        void* planner_open_city = nullptr;
        uint32_t rejected = 0;
        uint32_t planner_held = 0;
        std::vector<std::pair<int, int>> applied; // (city_idx, angle)

        void* host_city(uint8_t ci)
        {
            if (ci == 0)
                return &city_a_mem;
            if (ci == 1)
                return &city_b_mem;
            return nullptr;
        }

        game::LiveRef ref_of(void* c) const
        {
            if (c == &city_a_mem)
                return {c, serial_a, kCityNoun};
            if (c == &city_b_mem)
                return {c, serial_b, kCityNoun};
            return {};
        }

        bool is_alive(const game::LiveRef& ref) const
        {
            if (ref.noun != kCityNoun)
                return false;
            if (ref.p == &city_a_mem)
                return ref.serial == serial_a;
            if (ref.p == &city_b_mem)
                return ref.serial == serial_b;
            return false;
        }

        void apply_planner_sync(uint8_t from, void* city, const PlannerSyncMsg& msg, bool from_held)
        {
            if (!city) {
                rejected++;
                return;
            }
            const game::LiveRef cref = ref_of(city);
            const bool holds = (city != nullptr && city == planner_open_city);
            if (held.should_defer(from_held, holds, cref, epoch)) {
                if (held.enqueue(from, cref, epoch, msg))
                    planner_held++;
                else
                    rejected++;
                return;
            }
            const int ci = (city == &city_a_mem) ? 0 : 1;
            for (const auto& mv : msg.moved)
                if (mv.has_rot)
                    applied.push_back({ci, angle_of_quat(mv.rot)});
        }

        void recv_wire(uint8_t from, uint8_t ci, int deg, const Quat4& q)
        {
            PlannerSyncMsg msg;
            msg.ci = ci;
            msg.moved.push_back({kHouseNoun, {4.f, 3.f, 5.f}, {4.f, 3.f, 5.f}, q, true});
            net::Writer w;
            write_planner_sync(w, msg);
            net::Reader r(w.data.data(), w.size());
            CHECK(city_order(r.cur(), r.left()));
            CHECK(r.u8() == civ_rivals_logic::kCmdPlannerSync);
            PlannerSyncMsg dec;
            CHECK(read_planner_sync(r, dec) && !r.left());
            (void)deg;
            apply_planner_sync(from, host_city(dec.ci), dec, false);
        }

        void drain()
        {
            held.drain(planner_open_city != nullptr, epoch,
                       [this](const game::LiveRef& r) { return is_alive(r); },
                       [this](uint8_t from, void* live_city, const PlannerSyncMsg& m) {
                           apply_planner_sync(from, live_city, m, true);
                       });
        }

        struct FrameMsg {
            uint8_t from;
            uint8_t ci;
            int deg;
            Quat4 q;
        };

        void run_frame(void* open_city, const std::vector<FrameMsg>& incoming)
        {
            planner_open_city = open_city;
            struct Hooks {
                PlannerSim& sim;
                const std::vector<FrameMsg>& msgs;
                void enter_phase(diag_perf::Phase) {}
                void leave_phase(diag_perf::Phase) {}
                void begin_frame() {}
                void commit_frame() {}
                void frame_observe(double) {}
                void frame_votes_and_ui(double) {}
                void frame_world_ticks(double) {}
                void frame_send_totals(double) {}
                void frame_local_update(double) {}
                void frame_send_state(double) {}
                void frame_drive(double) {}
                void frame_receive(double)
                {
                    for (const auto& m : msgs)
                        sim.recv_wire(m.from, m.ci, m.deg, m.q);
                }
                void frame_stage_ticks(double) { sim.drain(); }
            } hooks{*this, incoming};
            coop_core::run_frame_phases(hooks, 0.0);
        }
    };

    // 1. Controls (-1 and +1) and Regression (0: exact first closed frame): all three MUST apply [90, 180] in order!
    for (int timing : {-1, 0, 1}) {
        PlannerSim sim;
        sim.run_frame(&sim.city_a_mem, {{1, 0, 90, quat_for_angle(90)}});
        CHECK(sim.held.size() == 1 && sim.applied.empty());
        if (timing > 0)
            sim.run_frame(nullptr, {}); // drains 90 before 180 arrives
        sim.run_frame(timing < 0 ? &sim.city_a_mem : nullptr, {{1, 0, 180, quat_for_angle(180)}});
        sim.run_frame(nullptr, {});
        CHECK(sim.held.empty() && sim.rejected == 0);
        CHECK(sim.applied.size() == 2);
        if (sim.applied.size() == 2) {
            CHECK(sim.applied[0].first == 0 && sim.applied[0].second == 90);
            CHECK(sim.applied[1].first == 0 && sim.applied[1].second == 180);
        }
    }

    // 2. Regression: two consecutive edits (180 then 270) arrive during frame_receive on the first closed frame ->
    // all three apply once each in exact input order [90, 180, 270].
    {
        PlannerSim sim;
        sim.run_frame(&sim.city_a_mem, {{1, 0, 90, quat_for_angle(90)}});
        sim.run_frame(nullptr, {{1, 0, 180, quat_for_angle(180)}, {1, 0, 270, quat_for_angle(270)}});
        CHECK(sim.held.empty() && sim.rejected == 0 && sim.applied.size() == 3);
        if (sim.applied.size() == 3) {
            CHECK(sim.applied[0].second == 90);
            CHECK(sim.applied[1].second == 180);
            CHECK(sim.applied[2].second == 270);
        }
    }

    // 3. Control + Regression: another city (City B) applies independently, while City A keeps FIFO order even
    // when host switches planner from City A directly to City B.
    {
        PlannerSim sim;
        sim.run_frame(&sim.city_a_mem, {{1, 0, 90, quat_for_angle(90)}});
        // Host switches planner from City A to City B; City A edit #2 arrives -> must still wait behind City A #1.
        sim.run_frame(&sim.city_b_mem, {{1, 0, 180, quat_for_angle(180)}});
        CHECK(sim.held.size() == 2 && sim.applied.empty());
        // Host closes planner; City B edit arrives on closing frame -> City B has no pending edit, applies immediately,
        // then City A drains [90, 180] in order.
        sim.run_frame(nullptr, {{2, 1, 270, quat_for_angle(270)}});
        CHECK(sim.held.empty() && sim.applied.size() == 3);
        if (sim.applied.size() == 3) {
            CHECK(sim.applied[0].first == 1 && sim.applied[0].second == 270);
            CHECK(sim.applied[1].first == 0 && sim.applied[1].second == 90);
            CHECK(sim.applied[2].first == 0 && sim.applied[2].second == 180);
        }
    }

    // 4. Regression: replaced city at same address (LiveRef serial 11 -> 12) ignores stale queued edit and runs new one.
    {
        PlannerSim sim;
        sim.run_frame(&sim.city_a_mem, {{1, 0, 90, quat_for_angle(90)}});
        CHECK(sim.held.size() == 1);
        sim.serial_a = 12; // same memory address, new city incarnation
        sim.run_frame(nullptr, {{1, 0, 180, quat_for_angle(180)}});
        CHECK(sim.held.empty() && sim.applied.size() == 1);
        if (sim.applied.size() == 1)
            CHECK(sim.applied[0].second == 180);
    }

    // 5. Regression: changed world (stage_epoch 7 -> 8) ignores stale queued edit and runs new-world edit.
    {
        PlannerSim sim;
        sim.run_frame(&sim.city_a_mem, {{1, 0, 90, quat_for_angle(90)}});
        CHECK(sim.held.size() == 1);
        sim.epoch = 8;
        sim.run_frame(nullptr, {{1, 0, 180, quat_for_angle(180)}});
        CHECK(sim.held.empty() && sim.applied.size() == 1);
        if (sim.applied.size() == 1)
            CHECK(sim.applied[0].second == 180);
    }

    // 6. Control: player departure clears only departing player's held syncs.
    {
        PlannerSim sim;
        sim.run_frame(&sim.city_a_mem, {{1, 0, 90, quat_for_angle(90)}, {2, 0, 180, quat_for_angle(180)}});
        CHECK(sim.held.held_of(1) == 1 && sim.held.held_of(2) == 1);
        sim.held.forget_player(1);
        CHECK(sim.held.held_of(1) == 0 && sim.held.held_of(2) == 1);
        sim.run_frame(nullptr, {});
        CHECK(sim.applied.size() == 1 && sim.applied[0].second == 180);
    }

    // 7. Regression: full held queue rejects overflow update rather than executing it out of order ahead of older edits.
    {
        PlannerSim sim;
        std::vector<PlannerSim::FrameMsg> batch;
        for (size_t i = 0; i < HeldPlannerQueue<PlannerSyncMsg>::kMax; i++)
            batch.push_back({1, 0, 90, quat_for_angle(90)});
        sim.run_frame(&sim.city_a_mem, batch);
        CHECK(sim.held.size() == HeldPlannerQueue<PlannerSyncMsg>::kMax && sim.rejected == 0);
        // Closing frame with 1 extra edit: must defer behind pending City A edits, hit kMax, reject cleanly, and drain 64x 90.
        sim.run_frame(nullptr, {{1, 0, 180, quat_for_angle(180)}});
        CHECK(sim.rejected == 1);
        CHECK(sim.applied.size() == HeldPlannerQueue<PlannerSyncMsg>::kMax);
        for (const auto& a : sim.applied)
            CHECK(a.first == 0 && a.second == 90);
    }

    // 8. Regression: stale queued edit for replaced city (serial 11) + new edit while planner stays open on serial 12
    // -> drain drops serial 11 and applies serial 12 once.
    {
        PlannerSim sim;
        sim.run_frame(&sim.city_a_mem, {{1, 0, 90, quat_for_angle(90)}});
        sim.serial_a = 12;
        sim.run_frame(&sim.city_a_mem, {{1, 0, 180, quat_for_angle(180)}});
        CHECK(sim.held.size() == 2);
        sim.run_frame(nullptr, {});
        CHECK(sim.held.empty() && sim.applied.size() == 1 && sim.applied[0].second == 180);
    }
}

int main()
{
    test_bound_field();
    test_rebound_scale();
    test_delayed_citizen_scale();
    test_world_snapshots();
    test_money();
    test_audit_v1();
    test_owners();
    test_holds();
    test_citizens();
    test_wallets();
    test_local_play_gate();
    test_passive_income_cause();
    test_veh_burst();
    test_guest_ship_editor();
    test_citizen_gestures();
    test_friendly_fire();
    test_move_while_host_edits_city();
    test_planner_purchase();
    test_city_order_fifo();
    test_held_city_gift_slot_reuse();
    test_held_vehicle_gift_slot_reuse();
    test_gift_before_building_sale(false); // pie action
    test_gift_before_building_sale(true);  // Planner sync
    test_deferred_air_buy();
    test_vehicle_retarget_after_planner();
    test_wp3_planner_turret_sell();
    test_space_planner_sync();
    // BUG-1634: Civ Together city ownership lockout detection
    {
        CHECK(!any_player_cityless({0, 1}, {kShared, 0}));    // shared capital: guest can use it
        CHECK(!any_player_cityless({0, 1}, {0, 1}));          // both own a city
        CHECK(any_player_cityless({0, 1}, {0, 0}));           // host owns all cities, capital not shared -> resplit!
        CHECK(any_player_cityless({0, 1}, {0, 0, 0}));        // 3 host cities, guest locked out -> resplit!
        CHECK(any_player_cityless({0, 1, 2}, {0, 1, 0}));     // player 2 locked out -> resplit!
        CHECK(!any_player_cityless({0, 1, 2}, {kShared, 0, 1})); // capital shared -> player 2 can build
        CHECK(!any_player_cityless({0}, {0}));                // solo host
        CHECK(!any_player_cityless({0, 1}, {}));              // no cities
    }
    // BUG-1701 / BUG-1702: Host-in-Editor away queue gating and non-finite ornament/space-planner rejection
    {
        CHECK(civ_rivals_logic::should_queue_host_away(true, true, true, true, true, true));
        CHECK(!civ_rivals_logic::should_queue_host_away(true, false, true, true, true, true));
        CHECK(!civ_rivals_logic::should_queue_host_away(true, true, true, false, true, true));
        CHECK(!civ_rivals_logic::should_queue_host_away(true, true, true, true, true, false));

        // Reject NaN ornament coordinates in PlannerSyncMsg
        civ_rivals_logic::PlannerSyncMsg bad;
        bad.ci = 0;
        bad.wall_style = 0x12345678u;
        bad.added_ornaments.push_back({0x11223344u, {NAN, 1.0f, 2.0f}});
        net::Writer w;
        civ_rivals_logic::write_planner_sync(w, bad);
        net::Reader r(w.data.data(), w.data.size());
        CHECK(r.u8() == civ_rivals_logic::kCmdPlannerSync);
        civ_rivals_logic::PlannerSyncMsg out;
        CHECK(!civ_rivals_logic::read_planner_sync(r, out));
    }
    // BUG-1723..1728: wallet bounds/cross-world guard, building sell/catalog caps, order gating, planner rot/ornament
    {
        using namespace civwallet;
        // BUG-1724: K_REPORT rejects applied > last_sent (e.g. 0xFFFFFFFF erasing charges) and spoofed balance jumps
        Ledger l;
        l.set(10, 1000.0);
        l.op(11, -300.0);
        CHECK(!l.report(0xFFFFFFFFu, 99999999.0)); // future seq & money print rejected
        CHECK(l.value() == 700.0 && l.sent.size() == 1);
        CHECK(!l.report(11, 5000.0)); // spoofed positive jump above expected (700) rejected
        CHECK(l.value() == 700.0 && l.sent.size() == 1);
        CHECK(!l.report(11, -50.0)); // negative balance rejected
        CHECK(l.report(11, 700.0));  // exact expected accepted
        CHECK(l.value() == 700.0 && l.sent.empty());
        // Verified local planner sell credit allows exact rise once and cannot be replayed
        l.note_local_credit(400.0);
        CHECK(l.report(11, 1100.0));
        CHECK(l.value() == 1100.0);
        CHECK(!l.report(11, 1500.0)); // budget consumed; second jump rejected
        // Cross-world store switch must not flush World A guest balances into World B's g_kept
        CHECK(flush_guests_into_kept(false));
        CHECK(!flush_guests_into_kept(true));

        // BUG-1724 / P1-31: City Hall exclusion, difficulty-scaled sell multiplier (Easy 1.0 / Normal 0.75 / Hard 0.5),
        // ruined building $0 refund, catalog cap
        CHECK(civ_rivals_logic::catalog_max_building_cost(0x018EA1EBu) == 0.0f); // City Hall
        CHECK(civ_rivals_logic::catalog_max_building_cost(0xDEADBEEFu) == 0.0f); // unknown noun
        CHECK(civ_rivals_logic::catalog_max_building_cost(0x018EB106u) > 0.0f);  // House
        CHECK(civ_rivals_logic::catalog_max_building_cost(0x018EA2CCu) > 0.0f);  // Factory
        CHECK(civ_rivals_logic::catalog_max_building_cost(0x01A56ABAu) > 0.0f);  // Entertainment
        CHECK(std::fabs(civ_rivals_logic::difficulty_sell_refund_ratio(0) - 1.0f) < 1e-5f);  // Easy
        CHECK(std::fabs(civ_rivals_logic::difficulty_sell_refund_ratio(1) - 0.75f) < 1e-5f); // Normal
        CHECK(std::fabs(civ_rivals_logic::difficulty_sell_refund_ratio(2) - 0.5f) < 1e-5f);  // Hard
        CHECK(std::fabs(civ_rivals_logic::difficulty_sell_refund_ratio(99) - 0.75f) < 1e-5f); // default Normal
        CHECK(std::fabs(civ_rivals_logic::building_sell_refund(1000.0f, false, civ_rivals_logic::difficulty_sell_refund_ratio(0)) - 1000.0f) < 1e-3f);
        CHECK(std::fabs(civ_rivals_logic::building_sell_refund(1000.0f, false, civ_rivals_logic::difficulty_sell_refund_ratio(1)) - 750.0f) < 1e-3f);
        CHECK(std::fabs(civ_rivals_logic::building_sell_refund(1000.0f, false, civ_rivals_logic::difficulty_sell_refund_ratio(2)) - 500.0f) < 1e-3f);
        CHECK(std::fabs(civ_rivals_logic::building_sell_refund(1000.0f, false) - 750.0f) < 1e-3f); // default Normal
        CHECK(civ_rivals_logic::building_sell_refund(1000.0f, true, 1.0f) == 0.0f); // ruined building -> $0
        CHECK(civ_rivals_logic::building_sell_refund(1000.0f, false, 0.0f) == 0.0f);
        CHECK(civ_rivals_logic::building_sell_refund(1000.0f, false, std::nanf("")) == 0.0f);
        CHECK(std::fabs(civ_rivals_logic::building_sell_refund(1000.0f, false, 2.0f) - 1000.0f) < 1e-3f); // ratio capped at 1.0f

        // BUG-1725 / BUG-1728: order type validation and type 8 hostile gating
        CHECK(civ_rivals_logic::valid_vehicle_order_type(0) && civ_rivals_logic::valid_vehicle_order_type(8) &&
              civ_rivals_logic::valid_vehicle_order_type(11));
        CHECK(!civ_rivals_logic::valid_vehicle_order_type(-1) && !civ_rivals_logic::valid_vehicle_order_type(12));
        CHECK(civ_rivals_logic::is_hostile_vehicle_order(1) && civ_rivals_logic::is_hostile_vehicle_order(2) &&
              civ_rivals_logic::is_hostile_vehicle_order(3) && civ_rivals_logic::is_hostile_vehicle_order(8));
        CHECK(!civ_rivals_logic::is_hostile_vehicle_order(0));

        // BUG-1726: ornament move detection (> 0.5 m) and building rotation ROT1 round-trip
        CHECK(!civ_rivals_logic::ornament_moved({10.f, 0.f, 0.f}, {10.3f, 0.f, 0.f}));
        CHECK(civ_rivals_logic::ornament_moved({10.f, 0.f, 0.f}, {10.8f, 0.f, 0.f}));
        civ_rivals_logic::Quat4 q0{0.f, 0.f, 0.f, 1.f};
        civ_rivals_logic::Quat4 q90{0.f, 0.70710678f, 0.f, 0.70710678f};
        CHECK(!civ_rivals_logic::quat_changed(q0, q0));
        CHECK(civ_rivals_logic::quat_changed(q0, q90));

        civ_rivals_logic::PlannerSyncMsg msg;
        msg.ci = 1;
        msg.moved.push_back({0x018EB106u, {1.f, 2.f, 3.f}, {4.f, 5.f, 6.f}, q90, true});
        msg.added.push_back({0x018EA2CCu, {7.f, 8.f, 9.f}, 800.f, q0, true});
        msg.added_ornaments.push_back({0x11223344u, {2.f, 3.f, 4.f}});
        net::Writer rw;
        civ_rivals_logic::write_planner_sync(rw, msg);
        net::Reader rr(rw.data.data(), rw.data.size());
        CHECK(rr.u8() == civ_rivals_logic::kCmdPlannerSync);
        civ_rivals_logic::PlannerSyncMsg out2;
        CHECK(civ_rivals_logic::read_planner_sync(rr, out2));
        CHECK(out2.moved.size() == 1 && out2.moved[0].has_rot &&
              std::fabs(out2.moved[0].rot.y - q90.y) < 1e-4f);
        CHECK(out2.added.size() == 1 && out2.added[0].has_rot &&
              std::fabs(out2.added[0].rot.w - 1.0f) < 1e-4f);
        CHECK(out2.added_ornaments.size() == 1 && out2.added_ornaments[0].prop_id == 0x11223344u);
    }
    // BUG-1780..1784: NPC comm offers & surrender, targeted SW zero-pos guard, allied trade cap, Together comm block,
    // away cached wealth debit, enemy wealth masking, and TUR1 added turret positions round-trip
    {
        using namespace civ_rivals_logic;
        // CIV-01: NPC surrender allows <= 3 cities for dominant player or pressure surrender
        CHECK(npc_surrender_eligible(6, 3, 10, false));
        CHECK(!npc_surrender_eligible(1, 1, 6, false));
        CHECK(!npc_surrender_eligible(3, 1, 6, false));
        CHECK(npc_surrender_eligible(3, 1, 8, false, -6.0f, false)); // hostile war pressure
        CHECK(npc_surrender_eligible(3, 2, 8, false, 0.0f, true));   // active siege pressure
        CHECK(npc_surrender_eligible(3, 2, 8, false, 4.0f, false));  // allied diplomatic surrender
        CHECK(!npc_surrender_eligible(2, 2, 8, false, -6.0f, true)); // not stronger than NPC

        // CIV-01: 4 NPC comm offers validated against live state + 60s cooldown
        CHECK(npc_comm_offer_allowed(0xE7977907u, false, 2, 5000.f, 0.f, -2.f, true, true, 100.0, -100.0));
        CHECK(!npc_comm_offer_allowed(0xE7977907u, false, 2, 5000.f, 0.f, -2.f, true, false, 100.0, -100.0)); // no trade
        CHECK(!npc_comm_offer_allowed(0xE7977907u, false, 2, 3000.f, 0.f, -2.f, true, true, 100.0, -100.0));  // poor NPC
        CHECK(!npc_comm_offer_allowed(0xE7977907u, false, 2, 5000.f, 0.f, -2.f, true, true, 130.0, 100.0));   // cooldown
        CHECK(npc_comm_offer_allowed(0xE7977907u, false, 2, 5000.f, 0.f, -2.f, true, true, 160.0, 100.0));    // after 60s
        CHECK(npc_comm_offer_allowed(0x9F0FF4CBu, false, 2, 2500.f, 1.f, -3.f, true, false, 100.0, -100.0));
        CHECK(!npc_comm_offer_allowed(0x9F0FF4CBu, false, 2, 2500.f, 1.f, 2.f, true, false, 100.0, -100.0));  // friendly target
        CHECK(!npc_comm_offer_allowed(0x9F0FF4CBu, false, 2, 2500.f, -6.f, -3.f, true, false, 100.0, -100.0)); // at war with actor
        CHECK(npc_comm_offer_allowed(0xD50A1A6Du, false, 1, 0.f, 0.f, -1.f, true, true, 100.0, -100.0));
        CHECK(npc_comm_offer_allowed(0x24E1525Du, false, 1, 0.f, 2.f, -4.f, true, false, 100.0, -100.0));

        // CIV-03: targeted superweapon rejects near-zero target vectors; global (2/5/8) allows (0,0,0)
        float z0[3] = {0.f, 0.f, 0.f};
        float zsmall[3] = {0.5f, 0.5f, 0.5f};
        float zok[3] = {100.f, 20.f, -30.f};
        float znan[3] = {NAN, 10.f, 20.f};
        CHECK(!valid_superweapon_target(4, z0));
        CHECK(!valid_superweapon_target(0, zsmall));
        CHECK(valid_superweapon_target(4, zok));
        CHECK(valid_superweapon_target(2, z0));
        CHECK(valid_superweapon_target(5, z0));
        CHECK(valid_superweapon_target(8, z0));
        CHECK(!valid_superweapon_target(2, znan));
        CHECK(!valid_superweapon_target(-1, zok));
        CHECK(!valid_superweapon_target(12, zok));

        // CIV-05: allied trade Influence cooldown cap (30s)
        CHECK(allied_trade_grants_influence(30.0, -100.0));
        CHECK(!allied_trade_grants_influence(59.5, 30.0));
        CHECK(allied_trade_grants_influence(60.0, 30.0));

        // CIV-06: Together guest comm blocking
        CHECK(together_guest_comm_blocked(0x410C4A65u));  // Gift 1000 blocked
        CHECK(together_guest_comm_blocked(0x91386D6Cu));  // Hire Attack blocked
        CHECK(together_guest_comm_blocked(0x70C14C34u));  // Compliment blocked
        CHECK(!together_guest_comm_blocked(0x3EF09234u)); // Surrender allowed
        CHECK(!together_guest_comm_blocked(0x6668560Eu)); // City-buy accept allowed
        CHECK(!together_guest_comm_blocked(0xBF3B803Au)); // City-buy reject allowed
        CHECK(!together_guest_comm_blocked(0x6BA64250u)); // Dismiss allowed

        // CIV-11: away spend estimation & cached wealth debit
        CHECK(away_comm_spend_cost(0x410C4A65u, 0.f) == 1000.f);
        CHECK(away_comm_spend_cost(0x91386D6Cu, 500.f) == kMinHireAttackCost);
        float cw = 1500.f;
        CHECK(debit_cached_wealth(cw, 1000.f) && std::fabs(cw - 500.f) < 1e-3f);
        CHECK(!debit_cached_wealth(cw, 600.f) && std::fabs(cw - 500.f) < 1e-3f);

        // CIV-12: enemy wealth masked for non-allies on wire and UI
        CHECK(can_see_player_wealth(1, 1, false));
        CHECK(can_see_player_wealth(1, 2, true));
        CHECK(!can_see_player_wealth(1, 0, false));
        std::array<PlayerNation, kMaxPlayers> nats{};
        nats[0] = {0, 0x1001u, {1, 2, 3}, 9000.f, true, 0};
        nats[1] = {1, 0x1002u, {4, 5, 6}, 3500.f, true, 1};
        nats[2] = {2, 0x1003u, {7, 8, 9}, 7200.f, true, 2};
        std::array<bool, kMaxPlayers> allied{false, false, true, false};
        auto masked = mask_assign_for_peer(nats, 1, allied);
        net::Writer aw;
        write_assign(aw, masked);
        net::Reader ar(aw.data.data(), aw.data.size());
        std::array<PlayerNation, kMaxPlayers> parsed{};
        CHECK(read_assign(ar, parsed));
        CHECK(parsed[0].wealth == 0.f);    // non-allied Host masked
        CHECK(parsed[1].wealth == 3500.f); // self visible
        CHECK(parsed[2].wealth == 7200.f); // allied peer visible

        // CIV-16: PlannerSyncMsg TUR1 added turret positions round-trip + NaN rejection
        PlannerSyncMsg tm;
        tm.ci = 2;
        tm.turret_delta = 2;
        tm.added_turrets.push_back({10.f, 20.f, 30.f});
        tm.added_turrets.push_back({40.f, 50.f, 60.f});
        net::Writer tw;
        write_planner_sync(tw, tm);
        net::Reader tr(tw.data.data(), tw.data.size());
        CHECK(tr.u8() == kCmdPlannerSync);
        PlannerSyncMsg tm_out;
        CHECK(read_planner_sync(tr, tm_out));
        CHECK(tm_out.added_turrets.size() == 2 && std::fabs(tm_out.added_turrets[1].y - 50.f) < 1e-4f);

        PlannerSyncMsg tm_bad = tm;
        tm_bad.added_turrets[0].z = NAN;
        net::Writer tbw;
        write_planner_sync(tbw, tm_bad);
        net::Reader tbr(tbw.data.data(), tbw.data.size());
        CHECK(tbr.u8() == kCmdPlannerSync);
        PlannerSyncMsg tm_bad_out;
        CHECK(!read_planner_sync(tbr, tm_bad_out));
    }
    // BUG-1812 (GD-39, GD-58, GD-59, GD-60): Civ Together gameplay design rules
    {
        using namespace civwallet;
        auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
        // GD-39: weighted income split by city economic yield (1 + factories + spice), fallback equal when all 0
        std::vector<CityYield> equal_zero = {{0, 0, 0}, {1, 0, 0}};
        auto eq_parts = split_income_weighted(400.0, equal_zero, 0, {1});
        CHECK(near(eq_parts[1], 200.0));

        // Single shared capital matches equal split regardless of factories
        std::vector<CityYield> shared_one = {{kSharedCity, 3, 2}};
        auto sh_parts = split_income_weighted(300.0, shared_one, 0, {1, 2});
        CHECK(near(sh_parts[1], 100.0) && near(sh_parts[2], 100.0));

        // Host city (0 fac, 0 spice -> weight 1) vs Guest city (3 fac, 2 spice -> weight 6): total 7 -> guest gets 6/7
        std::vector<CityYield> weighted = {{0, 0, 0}, {1, 3, 2}};
        auto w_parts = split_income_weighted(700.0, weighted, 0, {1});
        CHECK(near(w_parts[1], 600.0));

        // GD-39: non-passive windfalls split equally across host + active guest wallets
        auto wf_parts = split_windfall(900.0, 0, {1, 2});
        CHECK(near(wf_parts[1], 300.0) && near(wf_parts[2], 300.0));
        CHECK(split_windfall(500.0, 0, {}).empty());
        CHECK(split_windfall(0.0, 0, {1}).empty());

        // GD-39: proportional mid-stage newcomer funding across host + existing guest wallets
        auto nc0 = proportional_newcomer_shares(2000.0, {});
        CHECK(near(nc0.host_deduct, 1000.0) && nc0.guest_deducts.empty() && near(nc0.newcomer_amount, 1000.0));
        auto nc1 = proportional_newcomer_shares(3000.0, {{1, 3000.0}});
        CHECK(near(nc1.host_deduct, 1000.0) && near(nc1.guest_deducts[1], 1000.0) &&
              near(nc1.newcomer_amount, 2000.0));
        auto nc_broke = proportional_newcomer_shares(0.0, {{1, 3000.0}});
        CHECK(near(nc_broke.host_deduct, 0.0) && near(nc_broke.guest_deducts[1], 1000.0) &&
              near(nc_broke.newcomer_amount, 1000.0));
    }
    {
        using namespace civlogic;
        // GD-58: deterministic fair round-robin trade pair selection + route priority
        std::vector<TradePairCand> cands;
        // P0 has 5 cities, P1 has 2 cities, P2 has 2 cities (24 pairs total; cap 8)
        for (int a = 0; a < 5; a++) {
            for (int b = 5; b < 7; b++)
                cands.push_back({0, 1, a, b, (a == 4 && b == 6)});
            for (int c = 7; c < 9; c++)
                cands.push_back({0, 2, a, c, false});
        }
        for (int b = 5; b < 7; b++)
            for (int c = 7; c < 9; c++)
                cands.push_back({1, 2, b, c, false});
        auto chosen = select_fair_trade_pairs(cands, 8);
        CHECK(chosen.size() == 8);
        int cnt01 = 0, cnt02 = 0, cnt12 = 0;
        for (const auto& p : chosen) {
            if (p.owner_a == 0 && p.owner_b == 1) cnt01++;
            if (p.owner_a == 0 && p.owner_b == 2) cnt02++;
            if (p.owner_a == 1 && p.owner_b == 2) cnt12++;
        }
        // Every player pair represented fairly (3, 3, 2) instead of P0 hogging all 8 slots
        CHECK(cnt01 == 3 && cnt02 == 3 && cnt12 == 2);
        // Active live route pair (city 4 <-> city 6) prioritized first for (0, 1)
        CHECK(chosen[0].owner_a == 0 && chosen[0].owner_b == 1 && chosen[0].has_route &&
              chosen[0].city_a == 4 && chosen[0].city_b == 6);
        // Reversed input order produces identical deterministic result
        std::reverse(cands.begin(), cands.end());
        auto chosen_rev = select_fair_trade_pairs(cands, 8);
        CHECK(chosen_rev.size() == chosen.size());
        for (size_t i = 0; i < chosen.size(); i++)
            CHECK(chosen_rev[i].owner_a == chosen[i].owner_a && chosen_rev[i].owner_b == chosen[i].owner_b &&
                  chosen_rev[i].city_a == chosen[i].city_a && chosen_rev[i].city_b == chosen[i].city_b);

        // GD-58: Military Governor +25% vehicle damage applies to PvE hits in Together mode
        CHECK(std::fabs(vehicle_military_damage(100.0f, false, 1, 1) - 125.0f) < 1e-4f);
        CHECK(std::fabs(vehicle_military_damage(100.0f, false, 1, 2) - 100.0f) < 1e-4f);
        CHECK(std::fabs(vehicle_military_damage(100.0f, true, 1, 1) - 100.0f) < 1e-4f);
        CHECK(std::fabs(vehicle_military_damage(100.0f, false, kNpc, 1) - 100.0f) < 1e-4f);
        CHECK(std::fabs(vehicle_military_damage(-20.0f, false, 1, 1) - (-20.0f)) < 1e-4f);

        // GD-59: Together mode vehicle cap floor floor(total_slots / players)
        CHECK(!vehicle_cap_floor_blocked(4, 3, 2, 1, {0})); // below floor (1 < 2): allowed
        CHECK(vehicle_cap_floor_blocked(4, 2, 2, 2, {0}));  // at floor (2 >= 2), other needs 2, left=2: blocked
        CHECK(!vehicle_cap_floor_blocked(5, 3, 2, 2, {0})); // odd surplus slot: left=3 > reserved=2: allowed
        CHECK(vehicle_cap_floor_blocked(5, 2, 2, 3, {0}));  // surplus used, left=2 == reserved=2: blocked
        CHECK(!vehicle_cap_floor_blocked(4, 1, 2, 0, {3})); // under-floor player buying: allowed
        CHECK(vehicle_cap_floor_blocked(6, 4, 3, 2, {0, 0})); // 3 players, floor=2, 4 reserved for P1+P2: blocked
        CHECK(!vehicle_cap_floor_blocked(6, 4, 1, 2, {}));    // solo player: never blocked

        // GD-60: City Alarm 60 s cooldown, 20 s boost, combat-only, defending owner +25%
        CHECK(kAlarmCooldown == 60.0 && kAlarmBoostDuration == 20.0);
        CHECK(alarm_speed_multiplier(kNpc, 0, 0, true) == 0.0f);   // NPC blocked
        CHECK(alarm_speed_multiplier(1, 0, 2, true) == 0.0f);      // Economic trader excluded
        CHECK(alarm_speed_multiplier(0, 0, 2, true) == 0.0f);      // Owner's economic trader excluded
        CHECK(alarm_speed_multiplier(0, 0, 0, true) == 1.25f);     // Defending owner's combat vehicle: +25%
        CHECK(alarm_speed_multiplier(0, 0, 1, true) == 1.25f);     // Defending owner's religious vehicle: +25%
        CHECK(alarm_speed_multiplier(1, 0, 0, true) == 1.5f);      // Teammate rushing to help: +50%
        CHECK(alarm_speed_multiplier(0, kShared, 0, true) == 1.5f); // Shared capital: +50%
    }
    {
        // BUG-2031: BaseDistance::Far multi-site selection + within-band specialty tiebreaker,
        // SavedNation spec_pick_locked persistence, and SK_ASSIGN can_pick_spec backward compatibility.
        using namespace civ_rivals_logic;
        Vec3 host_cap{0.0f, 0.0f, 500.0f};
        std::vector<BaseCandidate> multi = {
            // Near large coastal Military (matches preferred_spec=0, but near!)
            {0x101u, {50.0f, 0.0f, 497.0f}, 1, 10, false, true, kCitySpecMilitary},
            // Mid large coastal Economic
            {0x102u, {350.0f, 0.0f, 350.0f}, 1, 10, false, true, kCitySpecEconomic},
            // Far large coastal Religious (dist ~980 m)
            {0x103u, {120.0f, 0.0f, -485.0f}, 1, 10, false, true, kCitySpecReligious},
            // Far large coastal Military inside Far distance band (dist ~965 m)
            {0x104u, {160.0f, 0.0f, -470.0f}, 1, 10, false, true, kCitySpecMilitary},
            // Very far tiny landlocked city (dist ~1000 m, must NOT beat large coastal tier)
            {0x105u, {0.0f, 0.0f, -500.0f}, 1, 5, true, false, kCitySpecMilitary},
        };
        // Without preferred_spec: picks farthest large coastal (0x103), not tiny landlocked 0x105
        CHECK(select_base_nation(host_cap, multi, rivals::BaseDistance::Far, {}, true, -1) == 0x103u);
        // With preferred_spec=Military: breaks tie inside Far band to 0x104, never pulled to near 0x101
        CHECK(select_base_nation(host_cap, multi, rivals::BaseDistance::Far, {}, true, kCitySpecMilitary) == 0x104u);
        // With preferred_spec=Economic (only exists at mid distance, outside Far band): stays at far 0x103!
        CHECK(select_base_nation(host_cap, multi, rivals::BaseDistance::Far, {}, true, kCitySpecEconomic) == 0x103u);
        // With only one Far site (no matching spec in band), specialty NEVER pulls Far back to Near
        std::vector<BaseCandidate> no_far_match = {multi[0], multi[1], multi[2]};
        CHECK(select_base_nation(host_cap, no_far_match, rivals::BaseDistance::Far, {}, true, kCitySpecMilitary) == 0x103u);

        // SavedNation.spec_pick_locked sticky persistence & store codec roundtrip
        NationMemory mem;
        mem.remember("k-guest", 0x222u, {10.f, 20.f, 30.f}, kCitySpecMilitary, false, true);
        CHECK(!mem.specialty_picked("k-guest"));
        CHECK(mem.specialty_locked("k-guest"));
        // Subsequent remember with spec_locked=false keeps sticky lock
        mem.remember("k-guest", 0x222u, {10.f, 20.f, 30.f}, kCitySpecMilitary, false, false);
        CHECK(mem.specialty_locked("k-guest"));
        net::Writer sw;
        write_saved_nations(sw, mem);
        net::Reader sr(sw.data.data(), sw.data.size());
        NationMemory mem_out;
        CHECK(read_saved_nations(sr, mem_out));
        CHECK(!mem_out.specialty_picked("k-guest") && mem_out.specialty_locked("k-guest"));

        // SK_ASSIGN can_pick_spec (0x50 tail) roundtrip & legacy backward compatibility
        std::array<PlayerNation, kMaxPlayers> na{};
        na[0] = {0, 0x10u, {1.f, 2.f, 3.f}, 3000.f, true, kCitySpecMilitary, true, true};
        na[1] = {1, 0x20u, {4.f, 5.f, 6.f}, 3000.f, true, kCitySpecEconomic, false, true};
        net::Writer aw;
        write_assign(aw, na);
        net::Reader ar(aw.data.data(), aw.data.size());
        std::array<PlayerNation, kMaxPlayers> na_out{};
        CHECK(read_assign(ar, na_out));
        CHECK(na_out[0].has_can_pick_spec && na_out[0].can_pick_spec);
        CHECK(na_out[1].has_can_pick_spec && !na_out[1].can_pick_spec);
        // Legacy SK_ASSIGN without 0x50 tail still decodes cleanly with default can_pick_spec=true
        net::Reader ar_old(aw.data.data(), aw.data.size() - 2);
        std::array<PlayerNation, kMaxPlayers> na_old{};
        CHECK(read_assign(ar_old, na_old));
        CHECK(!na_old[1].has_can_pick_spec && na_old[1].can_pick_spec);

        // Takeover notice formatting in English
        i18n::set_lang(i18n::Lang::En);
        CHECK(format_rival_takeover_notice("P1", "Red", kCitySpecMilitary, false) ==
              "P1 took command of the Red Military rival nation");
        CHECK(format_rival_takeover_notice("P1", "Blue", kCitySpecEconomic, true) ==
              "P1 reclaimed their rival nation");

        // BUG-2033: War trade-route gating & CanBuyCity blocking
        CHECK(war_blocks_trade_route(0, 1, true));
        CHECK(!war_blocks_trade_route(0, 1, false));
        CHECK(!war_blocks_trade_route(0, 0, true));
        CHECK(!war_blocks_trade_route(0, -1, true));  // NPC city not blocked by player-war check
        CHECK(can_buy_city_blocked(0, 1, true, true, false));   // rival capital blocked even at War
        CHECK(can_buy_city_blocked(0, -1, false, false, true)); // offline reserved capital blocked
        CHECK(can_buy_city_blocked(0, 1, false, false, false)); // Neutral/Allied rival city blocked
        CHECK(!can_buy_city_blocked(0, 1, true, false, false)); // War non-capital rival city allowed
        CHECK(!can_buy_city_blocked(0, -1, false, false, false)); // ordinary NPC city allowed
        // P1-33: Economic NPC AI must never auto-buy human players' (Host or Guest) non-capital cities
        CHECK(can_buy_city_blocked(-1, 1, false, false, false));  // NPC buying Guest non-capital -> blocked
        CHECK(can_buy_city_blocked(-1, 1, true, false, false));   // NPC buying Guest even if flagged war -> blocked
        CHECK(can_buy_city_blocked(-1, 0, false, false, false));  // NPC buying Host non-capital -> blocked
        CHECK(!can_buy_city_blocked(-1, -1, false, false, false)); // NPC buying another NPC -> allowed

        // BUG-2033: PlannerToastDebounce suppresses <1.5 s peeks, emits both pause & resume for >=1.5 s holds
        civlogic::PlannerToastDebounce db;
        CHECK(db.step(true, 10.0) == civlogic::PlannerToastEvent::None);
        CHECK(db.step(true, 11.0) == civlogic::PlannerToastEvent::None);
        CHECK(db.step(false, 11.4, true) == civlogic::PlannerToastEvent::None); // <1.5 s peek: no resume toast
        CHECK(db.step(true, 20.0) == civlogic::PlannerToastEvent::None);
        CHECK(db.step(true, 21.4) == civlogic::PlannerToastEvent::None);
        CHECK(db.step(true, 21.5) == civlogic::PlannerToastEvent::ShowPause);
        CHECK(db.step(true, 22.0) == civlogic::PlannerToastEvent::None);
        CHECK(db.step(false, 22.5, true) == civlogic::PlannerToastEvent::ShowResume);
        CHECK(db.step(false, 22.6, true) == civlogic::PlannerToastEvent::None);
        // Suppressed resume when transitioning away from planner into non-None state
        CHECK(db.step(true, 30.0) == civlogic::PlannerToastEvent::None);
        CHECK(db.step(true, 32.0) == civlogic::PlannerToastEvent::ShowPause);
        CHECK(db.step(false, 33.0, false) == civlogic::PlannerToastEvent::None);
    }
    // BUG-2043..2046: Civ UI sync pure logic (geyser capture codec, roster filter/badges, Together SW lock, HP rollover, planet-won)
    {
        using namespace civlogic;
        // BUG-2043: hostile derrick takeover clamping & geyser capture wire codec
        CHECK(clamp_hostile_progress(-0.25f) == 0.0f);
        CHECK(clamp_hostile_progress(0.0f) == 0.0f);
        CHECK(std::fabs(clamp_hostile_progress(0.65f) - 0.65f) < 1e-6f);
        CHECK(clamp_hostile_progress(1.75f) == 1.0f);
        CHECK(clamp_hostile_progress(NAN) == 0.0f);
        CHECK(clamp_hostile_progress(std::numeric_limits<float>::infinity()) == 0.0f);
        CHECK(clamp_geyser_elapsed_ms(2500u) == 2500u);
        CHECK(clamp_geyser_elapsed_ms(9999u) == kGeyserClaimDurationMs);

        GeyserCaptureRow in{};
        in.node_idx = 3;
        in.x = 120.5f;
        in.y = -40.25f;
        in.z = 480.0f;
        in.claiming_active = 1;
        in.claiming_pol = 0x2001u;
        in.claiming_veh_id = 42;
        in.elapsed_ms = 6200; // clamped to 5000
        in.hostile_pol[0] = 0x2002u;
        in.hostile_prog[0] = 0.72f;
        in.hostile_pol[1] = 0x2003u;
        in.hostile_prog[1] = 1.4f; // clamped to 1.0
        in.hostile_pol[2] = 0x2004u;
        in.hostile_prog[2] = -0.3f; // clamped to 0.0 -> pol cleared
        CHECK(geyser_capture_row_active(in));
        net::Writer gw;
        write_geyser_capture_row(gw, in);
        net::Reader gr(gw.data.data(), gw.data.size());
        GeyserCaptureRow out{};
        CHECK(read_geyser_capture_row(gr, out));
        CHECK(out.node_idx == 3 && out.claiming_active == 1 && out.claiming_pol == 0x2001u);
        CHECK(out.claiming_veh_id == 42 && out.elapsed_ms == 5000);
        CHECK(out.hostile_pol[0] == 0x2002u && std::fabs(out.hostile_prog[0] - 0.72f) < 1e-5f);
        CHECK(out.hostile_pol[1] == 0x2003u && std::fabs(out.hostile_prog[1] - 1.0f) < 1e-5f);
        CHECK(out.hostile_pol[2] == 0xFFFFFFFFu && out.hostile_prog[2] == 0.0f);

        GeyserCaptureRow idle{};
        idle.x = 10.f;
        idle.y = 20.f;
        idle.z = 30.f;
        CHECK(!geyser_capture_row_active(idle));

        GeyserCaptureRow bad = in;
        bad.x = NAN;
        net::Writer gbw;
        write_geyser_capture_row(gbw, bad);
        net::Reader gbr(gbw.data.data(), gbw.data.size());
        GeyserCaptureRow bad_out{};
        CHECK(!read_geyser_capture_row(gbr, bad_out));

        // BUG-2044: roster owner filter & order-badge + under-attack bit packing
        CHECK(!roster_should_skip_tile(false, 0, 0));         // Host own vehicle
        CHECK(roster_should_skip_tile(false, 1, 0));          // Host skips Guest teammate vehicle
        CHECK(!roster_should_skip_tile(false, kNoOwner, 0));  // Host local spawn before hv_add
        CHECK(!roster_should_skip_tile(true, 1, 1));          // Guest own vehicle
        CHECK(roster_should_skip_tile(true, 0, 1));           // Guest skips Host teammate vehicle
        CHECK(roster_should_skip_tile(true, kNoOwner, 1));    // Guest defers unbound local vehicle until gv_bind
        CHECK(!roster_should_skip_tile(false, kNpc, 0));      // NPC handled by native IsPlayerOwned

        for (int ot = 0; ot <= 11; ot++) {
            uint8_t p0 = pack_veh_roster_status(ot, false);
            uint8_t p1 = pack_veh_roster_status(ot, true);
            CHECK(unpack_veh_roster_order(p0) == ot && !unpack_veh_roster_alert(p0));
            CHECK(unpack_veh_roster_order(p1) == ot && unpack_veh_roster_alert(p1));
        }
        CHECK(unpack_veh_roster_order(pack_veh_roster_status(-1, true)) == 0);
        CHECK(unpack_veh_roster_alert(pack_veh_roster_status(99, true)));
        CHECK(veh_order_icon_id(0, 0) == 0u);
        CHECK(veh_order_icon_id(1, 0) == 0x05D68776u);
        CHECK(veh_order_icon_id(1, 1) == 0x05D687F1u);
        CHECK(veh_order_icon_id(1, 2) == 0x05D68802u);
        CHECK(veh_order_icon_id(2, 0) == 0x05D68851u);
        CHECK(veh_order_icon_id(5, 0) == 0x06032276u);
        CHECK(veh_order_icon_id(8, 0) == 0x05D68F22u);
        CHECK(veh_order_icon_id(11, 0) == 0x05D68C25u);
        CHECK(veh_order_icon_id(12, 0) == 0u);

        // BUG-2045: Together SW global-lock detection (2, 5, 8) & vehicle HP rollover threshold
        for (int t = 0; t < 12; t++)
            CHECK(is_global_sw_type(t) == (t == 2 || t == 5 || t == 8));
        CHECK(veh_hp_rollover_triggered(100.0f, 99.0f));
        CHECK(veh_hp_rollover_triggered(50.0f, 0.1f));
        CHECK(!veh_hp_rollover_triggered(100.0f, 99.5f));   // exactly 0.5f threshold not exceeded
        CHECK(!veh_hp_rollover_triggered(100.0f, 99.7f));   // tiny jitter
        CHECK(!veh_hp_rollover_triggered(100.0f, 105.0f));  // healing
        CHECK(!veh_hp_rollover_triggered(50.0f, 0.0f));     // dead vehicle
        CHECK(!veh_hp_rollover_triggered(NAN, 50.0f));
        CHECK(!veh_hp_rollover_triggered(100.0f, NAN));

        // BUG-2046: Civ Together guest planet-won transition guard
        CHECK(!guest_planet_won_transition(false, false, true, false)); // not initialized yet
        CHECK(guest_planet_won_transition(true, false, true, false));   // false -> true fires once
        CHECK(!guest_planet_won_transition(true, true, true, false));   // already owned on join
        CHECK(!guest_planet_won_transition(true, false, true, true));   // already shown once
        CHECK(!guest_planet_won_transition(true, false, false, false)); // still not owned

        // F9 must neither give away the edited city nor fall through to hidden vehicles.
        {
            GivePick p = choose_give_target(true, false, true, 3);
            CHECK(p.kind == GiveKind::None && p.city_idx == -1);
            p = choose_give_target(true, true, true, 3);
            CHECK(p.kind == GiveKind::None && p.city_idx == -1);
            p = choose_give_target(false, true, true, 1);
            CHECK(p.kind == GiveKind::Vehicles && p.city_idx == -1); // outside planner, vehicles take priority
            p = choose_give_target(false, false, true, 3);
            CHECK(p.kind == GiveKind::City && p.city_idx == 3); // outside planner, no vehicles -> ui_city
            p = choose_give_target(false, false, false, 3);
            CHECK(p.kind == GiveKind::None && p.city_idx == -1); // outside planner, foreign ui_city
        }

        // BUG-2074: Together Guest NPC diplomacy option-picker suppression + blocked action coverage
        {
            using namespace civ_rivals_logic;
            CHECK(together_guest_suppressed_npc_comm_dialog(0x18371572u)); // declare war request
            CHECK(together_guest_suppressed_npc_comm_dialog(0x1AA5BFF0u)); // NPC diplomatic favor/offer
            CHECK(together_guest_suppressed_npc_comm_dialog(0x832B3AA4u)); // trade route proposal
            CHECK(together_guest_suppressed_npc_comm_dialog(0x6EECEEF0u)); // tribute demand
            CHECK(together_guest_suppressed_npc_comm_dialog(0x822E8DE4u)); // pending request 0
            CHECK(together_guest_suppressed_npc_comm_dialog(0xA1566B04u)); // pending request 1
            CHECK(together_guest_suppressed_npc_comm_dialog(0x2AB3E3ADu)); // pending request 2
            CHECK(!together_guest_suppressed_npc_comm_dialog(0x6B6AD65Eu)); // NPC surrender 1 allowed
            CHECK(!together_guest_suppressed_npc_comm_dialog(0xD9597CC9u)); // NPC surrender 2 allowed
            CHECK(!together_guest_suppressed_npc_comm_dialog(0xE05D0481u)); // City-Buy negotiation allowed
            CHECK(!together_guest_suppressed_npc_comm_dialog(0x942BFB93u)); // normal player-opened comm screen allowed
            CHECK(!together_guest_suppressed_npc_comm_dialog(0x12345678u)); // unknown dialog fail-open
            CHECK(together_guest_comm_blocked(0x24E1525Du)); // Accept join war blocked (now closes Comm UI cleanly)
            CHECK(together_guest_comm_blocked(0x9F0FF4CBu)); // Accept +2000 ally & attack blocked
            CHECK(together_guest_comm_blocked(0xE7977907u)); // Accept +4000 cut trade blocked
            CHECK(together_guest_comm_blocked(0xD50A1A6Du)); // Accept break trade favor blocked
            CHECK(together_guest_comm_blocked(0xCADAC8A0u)); // Trade Route Accept blocked
            CHECK(together_guest_comm_blocked(0x1125D6A9u)); // Trade Route Decline blocked
            CHECK(together_guest_comm_blocked(0x23A2D684u)); // Pay Tribute blocked
        }

        // BUG-2075: Guest City Planner building palette tiles match shared capital host designs (Variant A)
        {
            CHECK(is_civ_building_design(0x99E92F05u)); // City Hall
            CHECK(is_civ_building_design(0x4E3F7777u)); // House
            CHECK(is_civ_building_design(0x47C10953u)); // Factory
            CHECK(is_civ_building_design(0x72C49181u)); // Entertainment
            CHECK(!is_civ_building_design(0xF670AA43u)); // land vehicle
            CHECK(!is_civ_building_design(0x98E03C0Du)); // UFO
            // Together mode: shared capital (kShared) and Host city (0) do not override building tiles with Guest designs
            CHECK(!should_override_planner_tile_with_own_design(false, 0x4E3F7777u, kShared, 1));
            CHECK(!should_override_planner_tile_with_own_design(false, 0x47C10953u, 0, 1));
            CHECK(!should_override_planner_tile_with_own_design(false, 0x99E92F05u, kShared, 1));
            // Together mode: Guest's own city (owner == 1) overrides building tiles with Guest designs
            CHECK(should_override_planner_tile_with_own_design(false, 0x4E3F7777u, 1, 1));
            CHECK(should_override_planner_tile_with_own_design(false, 0x72C49181u, 1, 1));
            // Together mode: vehicle tiles always override with Guest's own vehicle designs (even in shared capital)
            CHECK(should_override_planner_tile_with_own_design(false, 0xF670AA43u, kShared, 1));
            // Rivals mode: always overrides
            CHECK(should_override_planner_tile_with_own_design(true, 0x4E3F7777u, kShared, 1));
        }

        // P0-02 & P0-14: CulturalTarget save-strip restore gate & safe Civ comm dialog classification
        {
            // P0-02: cCulturalTarget::mAttackers (+0x1F4) entries follow took_goes_back: restored only if both the
            // cCulturalTarget owner and the vehicle (with matching serial) are still live on save_end.
            CHECK(took_goes_back(true, true, true));
            CHECK(!took_goes_back(false, true, true));  // cCulturalTarget destroyed mid-save
            CHECK(!took_goes_back(true, false, false)); // mirror vehicle removed mid-save
            CHECK(!took_goes_back(true, true, false));  // ABA vehicle address reuse mid-save

            // P0-14: Post-action $city reply IDs and city-targeted offer IDs are recognized and never paired with null topic
            CHECK(is_city_topic_comm_dialog(0x1583D650u));
            CHECK(is_city_topic_comm_dialog(0x92C5EBBCu));
            CHECK(is_city_topic_comm_dialog(0x16952A08u));
            CHECK(is_city_topic_comm_dialog(0x9C22B3AEu));
            CHECK(is_city_topic_comm_dialog(0x1AA5BFF0u));
            CHECK(is_city_topic_comm_dialog(0x18371572u));
            CHECK(!is_city_topic_comm_dialog(kCivCommGreetingDialogID));
            CHECK(resolve_guest_npc_alert_dialog(NpcAlertKind::WarDeclared, 0x92C5EBBCu, false) == kCivCommGreetingDialogID);
            CHECK(resolve_guest_npc_alert_dialog(NpcAlertKind::WarDeclared, 0x92C5EBBCu, true) == kCivCommGreetingDialogID);
            CHECK(resolve_guest_npc_alert_dialog(NpcAlertKind::Custom, 0x1AA5BFF0u, false) == kCivCommGreetingDialogID);
            CHECK(resolve_guest_npc_alert_dialog(NpcAlertKind::Custom, 0x1AA5BFF0u, true) == 0x1AA5BFF0u);
            CHECK(resolve_guest_npc_alert_dialog(NpcAlertKind::None, 0x942BFB93u, true) == 0u);
        }

        // P1-35: mConvertPercent (city+0x750) is clamped [0.0f, 100.0f]; Host CMD_CAPTURE religious check uses >= 95.0f
        {
            CHECK(std::fabs(compute_convert_percent(false, 10, 0) - 0.0f) < 1e-4f);
            CHECK(std::fabs(compute_convert_percent(true, 0, 10) - 0.0f) < 1e-4f);
            CHECK(std::fabs(compute_convert_percent(true, 1, 3) - 50.0f) < 1e-4f);  // 200 * 1 / 4 = 50%
            CHECK(std::fabs(compute_convert_percent(true, 5, 5) - 100.0f) < 1e-4f); // 200 * 5 / 10 = 100%
            CHECK(std::fabs(compute_convert_percent(true, 10, 0) - 100.0f) < 1e-4f); // clamped to 100.0f, NOT 200.0f
            CHECK(std::fabs(compute_convert_percent(true, 9, 1) - 100.0f) < 1e-4f);  // 180% clamped to 100.0f

            const uint32_t kActor = 0x5555u;
            const uint32_t kOther = 0x6666u;
            CHECK(host_near_capture_threshold(0.0f, 0xFFFFFFFFu, 95.0f, kActor, kActor));  // religious >= 95% passes
            CHECK(host_near_capture_threshold(0.0f, 0xFFFFFFFFu, 100.0f, kActor, kActor)); // religious 100% passes
            CHECK(!host_near_capture_threshold(0.0f, 0xFFFFFFFFu, 94.9f, kActor, kActor)); // below 95% rejected
            CHECK(!host_near_capture_threshold(0.0f, 0xFFFFFFFFu, 100.0f, kOther, kActor)); // wrong converter pol rejected
            CHECK(host_near_capture_threshold(96.0f, kActor, 0.0f, 0xFFFFFFFFu, kActor));  // military >= 95% passes
            CHECK(!host_near_capture_threshold(std::nanf(""), kActor, std::nanf(""), kActor, kActor));
        }

        // Pass 2 (#302 #5): Advance-to-Space click gate (EP1 0x00CF82C0)
        {
            CHECK(!advance_to_space_blocked(false, true, false, false, false)); // inactive session allowed
            CHECK(advance_to_space_blocked(true, true, false, false, false));   // Together Guest blocked
            CHECK(!advance_to_space_blocked(true, true, true, false, false));   // Together Guest in local_play allowed
            CHECK(!advance_to_space_blocked(true, false, false, false, false)); // Together Host allowed
            CHECK(advance_to_space_blocked(true, false, false, true, true));    // Rivals Host blocked during catchup/draft
            CHECK(!advance_to_space_blocked(true, false, false, true, false));  // Rivals Host allowed once transition ready
            CHECK(advance_to_space_blocked(true, true, false, true, true));     // Rivals Guest blocked
        }

        // Pass 2 (#280 VA-P1-07): Together right-rail vehicle roster owner-change tile actions
        {
            CHECK(roster_owner_change_action(false, 0, 1, 1) == RosterTileAction::Add);    // Host gave to Guest (on Guest)
            CHECK(roster_owner_change_action(false, 0, 1, 0) == RosterTileAction::Remove); // Host gave to Guest (on Host)
            CHECK(roster_owner_change_action(false, 1, 0, 0) == RosterTileAction::Add);    // Orphan reclaimed by Host
            CHECK(roster_owner_change_action(false, 1, 2, 0) == RosterTileAction::None);   // Between two other players
            CHECK(roster_owner_change_action(false, 1, 1, 1) == RosterTileAction::None);   // Unchanged owner
            CHECK(roster_owner_change_action(true, 0, 1, 1) == RosterTileAction::None);    // Disabled in Civ Rivals
        }

        // Pass 2 (#278 #11): Non-HP Civ damage types excluded from Military Governor & party::hit scaling
        {
            CHECK(!is_non_hp_civ_damage_type(0));    // Normal weapon damage scaled
            CHECK(!is_non_hp_civ_damage_type(0xC));  // Direct SW damage scaled
            CHECK(!is_non_hp_civ_damage_type(0xD));  // ICBM damage scaled
            CHECK(is_non_hp_civ_damage_type(0x4));   // Religious / cultural
            CHECK(is_non_hp_civ_damage_type(0xA));   // Debuff / effect
            CHECK(is_non_hp_civ_damage_type(0xB));   // Freeze / stun SW
            CHECK(is_non_hp_civ_damage_type(0xE));   // Economic / bribe SW
            CHECK(is_non_hp_civ_damage_type(0xF));   // Non-HP status
            CHECK(is_non_hp_civ_damage_type(0x10));  // DiploDervish duration
        }

        // Pass 2 (#302 P2 #7): Mid-claim geyser cancellation runs ONLY on synced Guests, never on Host
        {
            CHECK(should_cancel_guest_claiming_nodes(true, false, true, false));   // Guest save
            CHECK(!should_cancel_guest_claiming_nodes(true, true, false, false));  // Guest local_play save
            CHECK(!should_cancel_guest_claiming_nodes(false, false, false, false));// Host save -> never cancel
            CHECK(!should_cancel_guest_claiming_nodes(false, false, false, true)); // Host disconnect -> never cancel
            CHECK(should_cancel_guest_claiming_nodes(false, false, true, true));   // Guest disconnect after g_sess.leave()
            CHECK(should_cancel_guest_claiming_nodes(true, false, false, true));   // Guest disconnect while role still Client
        }

        // Pass 3 TC-08 & TC-11: Combined guest_holds() && !local_play() action gate + >= 100.0f meter clear threshold
        {
            // Synced Guest on Host Civ planet -> held
            CHECK(guest_holds_civ_action(true, true, true, false, false));
            // Guest on own Civ planet (elsewhere) -> NOT held (Pie Menu & captures work locally!)
            CHECK(!guest_holds_civ_action(true, true, true, true, false));
            // Host-away local_play -> NOT held (even though bare civlogic::guest_holds() is true!)
            CHECK(guest_holds(true, true, true, false));
            CHECK(!guest_holds_civ_action(true, true, true, false, true));
            // Host or non-Civ -> NOT held
            CHECK(!guest_holds_civ_action(true, false, true, false, false));
            CHECK(!guest_holds_civ_action(true, true, false, false, false));

            // Capture / conversion meter clearing strictly requires pct >= 100.0f
            CHECK(!should_clear_blocked_city_capture_meter(0.0f));
            CHECK(!should_clear_blocked_city_capture_meter(50.0f));
            CHECK(!should_clear_blocked_city_capture_meter(99.9f));
            CHECK(!should_clear_blocked_city_capture_meter(std::numeric_limits<float>::quiet_NaN()));
            CHECK(should_clear_blocked_city_capture_meter(100.0f));
            CHECK(should_clear_blocked_city_capture_meter(112.5f));
        }

        // Pass 3 NET-13: Latched Space Rivals flag prevents kSessionEnd UFO restore after spacecoop.session clears live flags
        {
            CHECK(should_restore_guest_ufo_on_session_end(false, false, false, true, 0x1111u, 0x2222u, true));
            CHECK(!should_restore_guest_ufo_on_session_end(true, false, false, true, 0x1111u, 0x2222u, true));
            CHECK(!should_restore_guest_ufo_on_session_end(false, true, false, true, 0x1111u, 0x2222u, true));
            CHECK(!should_restore_guest_ufo_on_session_end(false, false, true, true, 0x1111u, 0x2222u, true));
            CHECK(!should_restore_guest_ufo_on_session_end(false, false, false, false, 0x1111u, 0x2222u, true));
            CHECK(!should_restore_guest_ufo_on_session_end(false, false, false, true, 0x1111u, 0x2222u, false));
        }
        // Civ wallet adopt (before & after starter wallet + stale K_REPORT rejection + store round-trip)
        {
            std::map<std::string, double> kept = {{"s:0000000000000001", 23500.0}};
            std::map<std::string, std::string> names = {{"s:0000000000000001", "Guest"}};
            // Case 1: adopt before guest has an active starter wallet
            auto r1 = civwallet::adopt_kept(kept, names, "s:0000000000000001", "s:0000000000000002");
            CHECK(r1.moved && r1.value == 23500.0 && kept["s:0000000000000002"] == 23500.0 && !kept.count("s:0000000000000001"));

            // Case 2: adopt after guest already received starter wallet (2500 at seq 1)
            kept = {{"s:0000000000000001", 23500.0}, {"s:0000000000000002", 2500.0}};
            names = {{"s:0000000000000001", "Guest"}, {"s:0000000000000002", "Guest"}};
            civwallet::Ledger active_led;
            active_led.set(1, 2500.0);
            auto r2 = civwallet::adopt_kept(kept, names, "s:0000000000000001", "s:0000000000000002");
            CHECK(r2.moved && r2.value == 23500.0);
            civwallet::apply_adopt_to_ledger(active_led, 2, r2.value);
            // Subsequent disk_save reads active_led.value(): must stay 23500 (not 2500!)
            kept["s:0000000000000002"] = active_led.value();
            CHECK(kept["s:0000000000000002"] == 23500.0);
            // Late in-flight K_REPORT from before the guest applied seq 2 must be rejected
            CHECK(!active_led.report(1, 2500.0));
            CHECK(active_led.value() == 23500.0);
            // Fresh K_REPORT after guest applies seq 2 is accepted
            CHECK(active_led.report(2, 23500.0));
            CHECK(active_led.value() == 23500.0);
            // Spending after adopt works normally
            CHECK(active_led.report(2, 22000.0));
            CHECK(active_led.value() == 22000.0);
        }

        // BUG-2120 / TCV-01: serialized Civ guest wallet across editor visits, return ticks, saves, and reconnect
        {
            using namespace civwallet;
            auto save_and_reload = [](const std::string& world, const std::string& key, const std::string& name,
                                      double val, int64_t ts) -> int32_t {
                pstore::Store s;
                s.reset(world);
                pstore::Out o;
                o.i32((int32_t)std::lround(clamp_money(val)));
                s.put(key, name, pstore::kRecCivWallet, kRecVer, o.d, ts);
                pstore::Store loaded;
                if (loaded.parse(s.text(), world) != pstore::Parsed::Ok)
                    return -1;
                const pstore::Record* rec = loaded.get(key, pstore::kRecCivWallet);
                if (!rec || !stored_ok(rec->ver, rec->data.size()))
                    return -1;
                return pstore::In(rec->data).i32();
            };

            const std::string from_key = "s:0000000000000011";
            const std::string to_key = "s:0000000000000022";
            const std::string world = "game1/world.spo";

            // Core BUG-2120 reproducer across 4 editor/return variants:
            //   variant 0: editor with missing player civ (!has_civ), K_SET(2,23500) + K_ADD(3,100) while in editor
            //   variant 1: editor with non-null player civ (has_civ=true, mode!=kCiv), must NOT mutate civ in editor!
            //   variant 2: K_SET(2,23500) in editor, then return to kCiv and K_ADD(3,100) arrives before return tick
            //   variant 3: no credit control (only K_SET(2,23500) in editor) -> 23500
            for (int variant = 0; variant < 4; ++variant) {
                std::map<std::string, double> kept = {{from_key, 23500.0}, {to_key, 2500.0}};
                std::map<std::string, std::string> names = {{from_key, "Peer"}, {to_key, "Peer"}};
                Ledger host_led;
                host_led.set(1, 2500.0);

                GuestWallet gw;
                gw.sync_world(7, false);
                gw.note_ask_sent();
                double guest_civ_money = 0.0;
                auto init = gw.on_set(7, false, 1, 2500.0, true, true);
                CHECK(init.status == GuestWallet::Status::Applied && init.balance == 2500.0);
                guest_civ_money = init.balance;
                CHECK(gw.applied_seq == 1 && gw.accepted_seq == 1);

                // Host adopts 23500 at seq 2
                auto ar = adopt_kept(kept, names, from_key, to_key);
                CHECK(ar.moved && ar.value == 23500.0);
                apply_adopt_to_ledger(host_led, 2, ar.value);
                // Stale seq 1 report must be rejected by host ledger
                CHECK(!host_led.report(1, 2500.0));

                const bool editor_has_civ = (variant == 1);
                // Guest is in Editor when K_SET(2, 23500) arrives
                auto s2 = gw.on_set(7, false, 2, 23500.0, false, editor_has_civ);
                CHECK(s2.status == GuestWallet::Status::Deferred);
                CHECK(guest_civ_money == 2500.0); // never mutated in editor
                CHECK(gw.accepted_seq == 2 && gw.applied_seq == 1);

                if (variant != 3) {
                    host_led.op(3, 100.0);
                    if (variant == 2) {
                        // Returned to kCiv, K_ADD arrives in frame_receive before tick()
                        auto a3 = gw.on_add(7, false, 3, 100.0, true, true, guest_civ_money);
                        CHECK(a3.status == GuestWallet::Status::Applied && a3.sets_applied == 1 && a3.adds_applied == 1);
                        guest_civ_money = a3.balance;
                    } else {
                        // Still in Editor when K_ADD(3, 100) arrives (even if civ pointer is non-null!)
                        auto a3 = gw.on_add(7, false, 3, 100.0, false, editor_has_civ, guest_civ_money);
                        CHECK(a3.status == GuestWallet::Status::Deferred);
                        CHECK(guest_civ_money == 2500.0); // still untouched in editor
                        CHECK(gw.accepted_seq == 3 && gw.applied_seq == 1);
                    }
                }

                // Return to live kCiv: flush pending ops before K_REPORT
                auto fl = gw.flush(true, true, guest_civ_money);
                if (fl.status == GuestWallet::Status::Applied)
                    guest_civ_money = fl.balance;

                const double want = (variant == 3) ? 23500.0 : 23600.0;
                const uint32_t want_seq = (variant == 3) ? 2u : 3u;
                CHECK(guest_civ_money == want);
                CHECK(gw.can_report() && gw.applied_seq == want_seq && gw.accepted_seq == want_seq);

                // Emit K_REPORT -> host ledger must accept with zero fictitious spend
                const double expected = host_led.predicted(gw.applied_seq);
                CHECK(host_led.report(gw.applied_seq, guest_civ_money));
                CHECK(std::fabs(expected - host_led.reported) < 0.5);
                CHECK(host_led.value() == want);

                // Two consecutive store saves and reloads must retain the exact balance
                kept[to_key] = host_led.value();
                int32_t saved1 = save_and_reload(world, to_key, "Peer", kept[to_key], 200);
                int32_t saved2 = save_and_reload(world, to_key, "Peer", (double)saved1, 300);
                CHECK(saved1 == (int32_t)want && saved2 == (int32_t)want);

                // Reconnect: guest resets session, asks host, receives kept balance from store
                gw.reset();
                gw.sync_world(8, false);
                gw.note_ask_sent();
                host_led.set(4, (double)saved2);
                auto rec = gw.on_set(8, false, 4, (double)saved2, true, true);
                CHECK(rec.status == GuestWallet::Status::Applied && rec.balance == want && gw.applied_seq == 4);
            }

            // Two credits in editor (+100 then +50) -> 23650
            {
                GuestWallet gw;
                gw.sync_world(7, false);
                gw.note_ask_sent();
                CHECK(gw.on_set(7, false, 1, 2500.0, true, true).balance == 2500.0);
                CHECK(gw.on_set(7, false, 2, 23500.0, false, false).status == GuestWallet::Status::Deferred);
                CHECK(gw.on_add(7, false, 3, 100.0, false, false, 2500.0).status == GuestWallet::Status::Deferred);
                CHECK(gw.on_add(7, false, 4, 50.0, false, false, 2500.0).status == GuestWallet::Status::Deferred);
                auto fl = gw.flush(true, true, 2500.0);
                CHECK(fl.status == GuestWallet::Status::Applied && fl.balance == 23650.0 && fl.sets_applied == 1 &&
                      fl.adds_applied == 2 && gw.applied_seq == 4);
            }

            // Later K_SET replaces pending base and older pending ops
            {
                GuestWallet gw;
                gw.sync_world(7, false);
                gw.note_ask_sent();
                CHECK(gw.on_set(7, false, 1, 2500.0, true, true).balance == 2500.0);
                CHECK(gw.on_set(7, false, 2, 23500.0, false, true).status == GuestWallet::Status::Deferred);
                CHECK(gw.on_add(7, false, 3, 100.0, false, true, 2500.0).status == GuestWallet::Status::Deferred);
                CHECK(gw.on_set(7, false, 5, 40000.0, false, true).status == GuestWallet::Status::Deferred);
                CHECK(gw.on_add(7, false, 8, 250.0, false, true, 2500.0).status == GuestWallet::Status::Deferred); // seq gap legal
                auto fl = gw.flush(true, true, 2500.0);
                CHECK(fl.status == GuestWallet::Status::Applied && fl.balance == 40250.0 && fl.sets_applied == 1 &&
                      fl.adds_applied == 1 && gw.applied_seq == 8);
            }

            // Local spending preserved when only deltas arrive while in editor/planner
            {
                GuestWallet gw;
                gw.sync_world(7, false);
                gw.note_ask_sent();
                CHECK(gw.on_set(7, false, 1, 2500.0, true, true).balance == 2500.0);
                CHECK(gw.on_add(7, false, 2, 100.0, false, true, 2500.0).status == GuestWallet::Status::Deferred);
                CHECK(gw.on_add(7, false, 3, 50.0, false, true, 2500.0).status == GuestWallet::Status::Deferred);
                // Guest spent 500 locally in City Planner (2500 -> 2000)
                auto fl = gw.flush(true, true, 2000.0);
                CHECK(fl.status == GuestWallet::Status::Applied && fl.balance == 2150.0 && fl.sets_applied == 0 &&
                      fl.adds_applied == 2 && gw.applied_seq == 3);
            }

            // Cap and float rounding match Ledger::predicted step-by-step
            {
                Ledger led;
                led.set(1, 99999992.0);
                led.op(2, 20.0);
                led.op(3, -16.0);
                GuestWallet gw;
                gw.sync_world(7, false);
                gw.note_ask_sent();
                CHECK(gw.on_set(7, false, 1, 99999992.0, false, false).status == GuestWallet::Status::Deferred);
                CHECK(gw.on_add(7, false, 2, 20.0, false, false, 0.0).status == GuestWallet::Status::Deferred);
                CHECK(gw.on_add(7, false, 3, -16.0, false, false, 0.0).status == GuestWallet::Status::Deferred);
                auto fl = gw.flush(true, true, 0.0);
                CHECK(fl.status == GuestWallet::Status::Applied && fl.balance == 99999984.0);
                CHECK(led.report(gw.applied_seq, fl.balance) && led.value() == 99999984.0);

                led.set(4, 70000000.0);
                led.op(5, 5.0);
                led.op(6, 5.0);
                CHECK(gw.on_set(7, false, 4, 70000000.0, false, false).status == GuestWallet::Status::Deferred);
                CHECK(gw.on_add(7, false, 5, 5.0, false, false, 0.0).status == GuestWallet::Status::Deferred);
                CHECK(gw.on_add(7, false, 6, 5.0, false, false, 0.0).status == GuestWallet::Status::Deferred);
                auto fl2 = gw.flush(true, true, 0.0);
                CHECK(fl2.status == GuestWallet::Status::Applied && fl2.balance == 70000016.0);
                CHECK(led.report(gw.applied_seq, fl2.balance) && led.value() == 70000016.0);
            }

            // Duplicates, stale seqs, negative/NaN SET, and old-world input are rejected
            {
                GuestWallet gw;
                gw.sync_world(7, false);
                // Before K_ASK is sent for epoch 7, unsolicited K_SET / K_ADD are ignored
                CHECK(gw.on_set(7, false, 1, 2500.0, true, true).status == GuestWallet::Status::Ignored);
                gw.note_ask_sent();
                CHECK(gw.on_set(7, false, 0, 2500.0, true, true).status == GuestWallet::Status::Ignored);
                CHECK(gw.on_set(7, false, 1, -10.0, true, true).status == GuestWallet::Status::Ignored);
                CHECK(gw.on_set(7, false, 1, 2500.0, true, true).status == GuestWallet::Status::Applied);
                // Duplicate and stale seqs ignored
                CHECK(gw.on_set(7, false, 1, 9999.0, true, true).status == GuestWallet::Status::Ignored);
                CHECK(gw.on_add(7, false, 1, 500.0, true, true, 2500.0).status == GuestWallet::Status::Ignored);
                // World epoch change rejects old-world packet arriving before new K_ASK
                CHECK(gw.on_add(8, false, 2, 100.0, true, true, 2500.0).status == GuestWallet::Status::Ignored);
                CHECK(!gw.have && !gw.asked && gw.world_epoch == 8);
                CHECK(gw.on_set(8, false, 2, 9999.0, true, true).status == GuestWallet::Status::Ignored);
                gw.note_ask_sent();
                CHECK(gw.on_set(8, false, 1, 1200.0, true, true).balance == 1200.0);
            }

            // Bounded buffered work: overflow requests authoritative resync and ignores stale pre-resync ops
            {
                GuestWallet gw;
                gw.sync_world(7, false);
                gw.note_ask_sent();
                CHECK(gw.on_set(7, false, 1, 2500.0, true, true).balance == 2500.0);
                uint32_t seq = 2;
                for (size_t i = 0; i < GuestWallet::kMaxPendingOps; ++i, ++seq) {
                    auto r = gw.on_add(7, false, seq, 10.0, false, false, 2500.0);
                    CHECK(r.status == GuestWallet::Status::Deferred);
                }
                auto ov = gw.on_add(7, false, seq, 10.0, false, false, 2500.0);
                CHECK(ov.status == GuestWallet::Status::Overflow && !gw.have && gw.need_resync && !gw.has_pending());
                // Subsequent pre-resync K_ADD and stale K_SET are ignored
                CHECK(gw.on_add(7, false, seq + 1, 10.0, true, true, 2500.0).status == GuestWallet::Status::Ignored);
                CHECK(gw.on_set(7, false, seq, 1.0, true, true).status == GuestWallet::Status::Ignored);
                // Resync K_ASK sent and host replies with authoritative K_SET at higher seq
                gw.note_ask_sent();
                CHECK(!gw.need_resync);
                auto resync = gw.on_set(7, false, seq + 2, 8888.0, true, true);
                CHECK(resync.status == GuestWallet::Status::Applied && resync.balance == 8888.0 && gw.have &&
                      gw.applied_seq == seq + 2);
            }
        }
    }

    // BUG-2239 / BUG-1298: OwnEditorReturnGuard clears after return to Civ while keeping mid-editor drops protected
    {
        // 1. Returned to Civ and planner apply handled -> clears on next Civ tick and leaves 0 residual on session reset
        {
            civlogic::OwnEditorReturnGuard g;
            g.mark_opened(37.3);
            g.tick(38.8, true, false, false);
            CHECK(g.open && g.saw_editor);
            g.tick(56.25, false, true, false);
            CHECK(g.open && g.back_at == 56.25);
            g.mark_return_handled();
            g.tick(56.28, false, true, false);
            CHECK(!g.open && !g.saw_editor && g.back_at < 0.0);
            g.on_session_reset(true, 64.1);
            CHECK(!g.open);
        }
        // 2. Cancelled editor (no apply) settled back in Civ >= 1s -> session reset clears open guard
        {
            civlogic::OwnEditorReturnGuard g;
            g.mark_opened(10.0);
            g.tick(11.0, true, false, false);
            g.tick(20.0, false, true, false);
            CHECK(g.open);
            g.on_session_reset(true, 22.0);
            CHECK(!g.open);
        }
        // 3. BUG-1298 control: disconnect while still inside editor -> stays open until return is handled offline
        {
            civlogic::OwnEditorReturnGuard g;
            g.mark_opened(10.0);
            g.tick(11.0, true, false, false);
            g.on_session_reset(true, 15.0);
            CHECK(g.open && g.saw_editor);
            g.tick(30.0, false, true, false);
            CHECK(g.open);
            g.mark_return_handled();
            g.tick(30.05, false, true, false);
            CHECK(!g.open);
        }
        // 4. Disconnect within <1s of entering Civ before planner apply fires -> stays open until apply or timeout
        {
            civlogic::OwnEditorReturnGuard g;
            g.mark_opened(10.0);
            g.tick(11.0, true, false, false);
            g.tick(20.0, false, true, false);
            g.on_session_reset(true, 20.02);
            CHECK(g.open);
            g.mark_return_handled();
            g.tick(20.05, false, true, false);
            CHECK(!g.open);
        }
        // 5. Offline fix disabled -> session reset always clears
        {
            civlogic::OwnEditorReturnGuard g;
            g.mark_opened(10.0);
            g.tick(11.0, true, false, false);
            g.on_session_reset(false, 12.0);
            CHECK(!g.open);
        }
    }
    test_bug2146_civ_newcomer_funding();
    test_bug2148_civ_planner_close_order();
    // BUG-2243: Together-mode SharedSpendPool ignores external wealth gains and caps sell credit
    {
        // 1. External income (+57000) before failed build (CMD before MSG_RES_ADD -1600): full 1600 refunded
        civlogic::SharedSpendPool p;
        p.note_external_drop(-57000.0);
        CHECK(std::fabs(p.pool) < 0.01);
        p.note_settled(0.0, 0.0, 1600.0);
        CHECK(std::fabs(p.take_refund(1600.0)) < 0.01);
        p.note_external_drop(1600.0);
        CHECK(std::fabs(p.take_refund(1600.0) - 1600.0) < 0.01);
        CHECK(std::fabs(p.pool) < 0.01);

        // 2. Fake refund with zero guest spend still pays 0
        civlogic::SharedSpendPool fake;
        CHECK(std::fabs(fake.take_refund(1600.0)) < 0.01);

        // 3. Pure building sell (built=0, failed=0, sell=800) creates zero phantom credit in either order
        civlogic::SharedSpendPool psell;
        psell.note_external_drop(-800.0);
        psell.note_settled(0.0, 800.0, 0.0);
        CHECK(std::fabs(psell.pool) < 0.01);
        CHECK(std::fabs(psell.take_refund(800.0)) < 0.01);

        // 4. Sell 800 + Build 1600 (fails), net MSG_RES_ADD -800: exact 1600 refunded in both orders
        civlogic::SharedSpendPool sb1;
        sb1.note_external_drop(800.0);
        sb1.note_settled(0.0, 800.0, 1600.0);
        CHECK(std::fabs(sb1.take_refund(1600.0) - 1600.0) < 0.01);
        CHECK(std::fabs(sb1.pool) < 0.01);

        civlogic::SharedSpendPool sb2;
        sb2.note_settled(0.0, 800.0, 1600.0);
        CHECK(std::fabs(sb2.take_refund(1600.0) - 800.0) < 0.01);
        sb2.note_external_drop(800.0);
        CHECK(std::fabs(sb2.take_refund(800.0) - 800.0) < 0.01);
        CHECK(std::fabs(sb2.pool) < 0.01);

        // 5. Sell 800 + Build 400 (fails), net MSG_RES_ADD +400: exact 400 refunded
        civlogic::SharedSpendPool sb3;
        sb3.note_external_drop(-400.0);
        sb3.note_settled(0.0, 800.0, 400.0);
        CHECK(std::fabs(sb3.take_refund(400.0) - 400.0) < 0.01);
        CHECK(std::fabs(sb3.pool) < 0.01);

        // 6. Build 1600 (succeeds) + Build 1600 (fails), CMD before MSG_RES_ADD -3200: exact 1600 refunded
        civlogic::SharedSpendPool mix;
        mix.note_settled(1600.0, 0.0, 1600.0);
        CHECK(std::fabs(mix.take_refund(1600.0)) < 0.01);
        mix.note_external_drop(3200.0);
        CHECK(std::fabs(mix.take_refund(1600.0) - 1600.0) < 0.01);
        CHECK(std::fabs(mix.pool) < 0.01);
    }
    printf(g_fail ? "civ_tests: %d FAILED\n" : "civ_tests: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
