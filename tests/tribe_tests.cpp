// Native tests for tribe_logic.h (make test, D3 of 0.7.15): the Tribe stage's rules of owner dealing, member hold and
// snapshot apply, and the per-peer message type of the member animations (wire/tribe_anim.h, C7). Where a rule has a
// switch, the case runs with it off too and must show the old behaviour, so the test is known to catch it.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "fixes.h"
#include "i18n.h"
#include "lifecycle.h"
#include "net/shared_ledger.h"
#include "party_difficulty_logic.h"
#include "stage_epoch.h"
#include "tribe_logic.h"
#include "tribe_rivals_logic.h"
#include "drive_plan.h"
#include "bone_rules.h"
#define WOBJ_PORTABLE_ONLY
#include "worldobj.h"
#undef WOBJ_PORTABLE_ONLY
#include "tribe_editors.h"
#include "wire/shared_res.h"
#include "wire/tribe_anim.h"
#include "wire/tribe_cmd.h"

using namespace tribe_logic;

static int g_fail = 0;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                             \
        }                                                         \
    } while (0)

static game::LiveRef live_bundle;
bool game::alive(const game::LiveRef& r)
{
    return r.p && r.p == live_bundle.p && r.serial == live_bundle.serial && r.noun == live_bundle.noun;
}

static game::DestroyQueue pending_bodies;
void game::destroy_proxy(void* body, void (*before)(void*))
{
    pending_bodies.entries[body] = {live_bundle, {}, false, true, before};
}

bool game::proxy_destroy_pending(void* body)
{
    auto* entry = pending_bodies.find(body, live_bundle.serial);
    return entry && entry->proxy;
}

static void detached_epic_and_ufo_save()
{
    int body;
    live_bundle = {&body, 8, 0x18EB45Eu};
    CHECK(game::retire_proxy(live_bundle)); // session end drops g_epic
    CHECK(game::proxy_destroy_pending(&body));
    ++live_bundle.serial;
    CHECK(!game::proxy_destroy_pending(&body));
    pending_bodies.entries.clear();

    struct Mirror { game::LiveRef ref; };
    live_bundle = {&body, 10, 0x018EBADCu};
    std::vector<Mirror> mirrors{{live_bundle}};
    auto serial = [](void*) { return live_bundle.serial; };
    CHECK(strip_ufo_mirror(&body, mirrors, serial));
    CHECK(game::retire_proxy(mirrors.front().ref));
    mirrors.clear();
    CHECK(strip_ufo_mirror(&body, mirrors, serial)); // save before DestroyInstance
    ++live_bundle.serial;
    CHECK(!strip_ufo_mirror(&body, mirrors, serial));
    pending_bodies.entries.clear();
    live_bundle = {};
}

static void deferred_consequence()
{
    using Task = void (*)(void*);
    static std::vector<std::pair<Task, void*>> tasks;
    static ConsequenceQueue queue;
    static ConsequenceTarget current;
    static int leaders, casts;
    int tribe;
    const ConsequenceTarget original{live_bundle = {&tribe, 7, 0x18C6D19}, 2, true, "key-1"};
    auto request = [&] {
        current = original;
        CHECK(queue.request(1, kConsAbilityFireworks, current,
                            [](Task f, void* p) { tasks.emplace_back(f, p); },
                            [](void* p) {
                                queue.drain(p, [](uint8_t from) {
                                    CHECK(from == 1);
                                    return current;
                                }, [](uint8_t, int type, const auto& target) {
                                    CHECK(type == kConsAbilityFireworks && game::alive(target.tribe));
                                    ++leaders; // the missing chief's staff attachment
                                    ++casts;
                                });
                            }));
    };
    auto drain = [] {
        for (auto [f, p] : std::exchange(tasks, {}))
            f(p);
    };
    request();
    CHECK(leaders == 0 && casts == 0 && tasks.size() == 1);
    drain();
    CHECK(leaders == 1 && casts == 1);
    request();
    ++current.epoch;
    drain();
    request();
    ++current.tribe.serial;
    drain();
    request();
    current.player = "another-guest";
    drain();
    request();
    current = {}; // no longer connected / no tribe
    drain();
    request();
    current.rivals = false;
    drain();
    request();
    queue.forget(1);
    drain();
    CHECK(leaders == 1 && casts == 1);
    request();
    queue.clear();
    request();
    drain();
    CHECK(leaders == 2 && casts == 2 && queue.size() == 0);
    live_bundle = {};
}

static void deferred_hand_refresh()
{
    using Task = void (*)(void*);
    static std::vector<std::pair<Task, void*>> tasks;
    static HandQueue hands;
    static HandState state{17, 2, 1, 4};
    static double now = 11.9;
    static float scale;
    static int restarts;
    int member;
    live_bundle = {&member, 1, 0x18EB4B7};
    auto request = [](HandOp op) {
        hands.request({live_bundle, 1, state, op, 17, 2, 33, 10.0},
                      [](Task f, void* p) { tasks.emplace_back(f, p); },
                      [](void* p) {
                          hands.drain(p, 1, [](void*, HandState& current) {
                              current = state;
                              return true;
                          }, [](const HandChange& change) {
                              if (change.op == HandOp::Repair) {
                                  repair_hand(change, [](void*, int) { scale = 1.3f; },
                                              [](uint16_t id, const auto& ref) {
                                                  CHECK(id == 2 && game::alive(ref) && scale == 1.3f);
                                                  scale = 2.f;
                                              });
                              } else if (retry_still_due(change, true, true, true, false, now, 10.2, 0, true)) {
                                  ++restarts;
                              }
                          });
                      });
    };
    auto drain = [] {
        for (auto [f, p] : std::exchange(tasks, {}))
            f(p);
    };
    request(HandOp::Restart);
    drain();
    CHECK(restarts == 1);
    request(HandOp::Restart);
    now = 12.1; // same item, track and animation but past the two second window
    drain();
    CHECK(restarts == 1);
    request(HandOp::Repair);
    CHECK(scale == 0.f);
    drain();
    CHECK(scale == 2.f); // no further host packet or field tick
    live_bundle = {};
}

static int carrier_slot;
static uint32_t carrier_noun = 0x018EB4B7;
static bool carrier_destroyed;

void game::for_each_live_object(bool (*fn)(void*, uint32_t, void*), void* u)
{
    if (!carrier_destroyed)
        fn(&carrier_slot, carrier_noun, u);
}

static void test_bundle_changes()
{
    using namespace wobj;
    CHECK(bundle_carrier(&carrier_slot));
    carrier_destroyed = true;
    CHECK(!bundle_carrier(&carrier_slot)); // still in the noun list
    carrier_destroyed = false;
    carrier_noun = 0x018C431C;
    CHECK(!bundle_carrier(&carrier_slot));
    int target;
    DeferredOp op{};
    op.type = DeferredOp::Type::BundleAct;
    op.ref = live_bundle = {&target, 7, 1};
    op.a = 3;
    op.b = std::bit_cast<uint32_t>(2.f);
    auto ground = [](void*) { return 3u; };
    CHECK(bundle_target(op, ground) == &target);
    CHECK(!bundle_target(op, [](void*) { return 3u | kBundleCarried; }));
    CHECK(!bundle_target(op, [](void*) { return kGone; })); // transferred to the tribe's food mat
    live_bundle.serial++;
    CHECK(!bundle_target(op, ground));

    // Two guest pickups waiting for the same drain can only decrease the remaining food.
    std::deque<DeferredOp> ops;
    queue_op(ops, op);
    op.b = std::bit_cast<uint32_t>(5.f);
    queue_op(ops, op);
    CHECK(ops.size() == 1 && bundle_amt(ops.front().b) == 2.f);
    op.b = std::bit_cast<uint32_t>(1.f);
    queue_op(ops, op);
    CHECK(bundle_amt(ops.front().b) == 1.f);
    op.b = kGone;
    queue_op(ops, op);
    op.b = std::bit_cast<uint32_t>(1.f);
    queue_op(ops, op);
    CHECK(ops.size() == 1 && ops.front().b == kGone);
}

static void test_world_queue()
{
    using namespace wobj;
    std::deque<DeferredOp> ops;
    int target;
    DeferredOp op{};
    op.type = DeferredOp::Type::BundleApply;
    op.ref = {&target, 10, 1};
    op.b = 1;
    queue_op(ops, op);
    op.b = 2;
    queue_op(ops, op);
    CHECK(ops.size() == 1 && ops.front().b == 2);
    op.ref.serial++;
    queue_op(ops, op);
    op.epoch++;
    queue_op(ops, op);
    CHECK(ops.size() == 3); // same pool slot, different occupants or worlds
    op.type = DeferredOp::Type::TreeAct;
    op.ref = {};
    queue_op(ops, op);
    queue_op(ops, op);
    CHECK(ops.size() == 4);
    for (size_t i = 0; i < kMaxDeferredOps; ++i) {
        op.a = (uint32_t)i;
        queue_op(ops, op);
    }
    CHECK(ops.size() == kMaxDeferredOps && ops.back().a == kMaxDeferredOps - 1);
}

// a member met first: its claim, else the players in turns (the player tribe only), a purchase over both
static void owners()
{
    printf("owner dealing: claims, turns, purchases, the split (E1 BUG-1154, BUG-0671)\n");
    std::vector<uint8_t> pl = {0, 1, 2};
    uint32_t turn = 0;
    CHECK(new_owner(true, -1, pl, turn, -1, false) == 0);
    CHECK(new_owner(true, -1, pl, turn, -1, false) == 1);
    CHECK(new_owner(true, 2, pl, turn, -1, false) == 2 && turn == 2); // a claim takes no turn
    CHECK(new_owner(true, -1, pl, turn, -1, false) == 2);
    CHECK(new_owner(true, -1, pl, turn, -1, false) == 0 && turn == 4); // the turns wrap
    // another tribe's member is nobody's, and takes no turn (a claim is only asked for the player tribe)
    CHECK(new_owner(false, -1, pl, turn, -1, false) == kNobody && turn == 4);
    // BUG-0671: bought for guest 2, still a player: its own, over a claim and over the turn (the turn still counts)
    CHECK(new_owner(true, -1, pl, turn, 2, true) == 2 && turn == 5);
    CHECK(new_owner(true, 1, pl, turn, 2, true) == 2 && turn == 5);
    // ... gone since: the turn's, and in another tribe never
    CHECK(new_owner(true, -1, pl, turn, 2, false) == pl[5 % 3]);
    CHECK(new_owner(false, -1, pl, turn, 2, true) == kNobody);
    // no players (a host alone before its session): nobody, no division by zero
    std::vector<uint8_t> none;
    uint32_t t0 = 0;
    CHECK(new_owner(true, -1, none, t0, -1, false) == kNobody && t0 == 0);
    // the split when the players change: claims first, the rest in turns from 0
    uint32_t t = 0;
    CHECK(resplit_owner(-1, pl, t) == 0 && resplit_owner(1, pl, t) == 1 && resplit_owner(-1, pl, t) == 1 && t == 2);
    CHECK(resplit_owner(-1, none, t) == kNobody);
}

// E1: a newcomer gets an even share, plain members first, nobody below the share
static void balance_share()
{
    printf("owner dealing: a newcomer's even share (E1 BUG-1154)\n");
    // 7 members, host 0 has 6 (two of them born for it: 10, 11), guest 1 has 1, guest 2 joins with none
    std::map<uint8_t, std::vector<int>> by = {{0, {10, 11, 12, 13, 14, 15}}, {1, {16}}};
    std::vector<uint8_t> pl = {0, 1, 2};
    auto plain = [](int m) { return m != 10 && m != 11; };
    auto mv = balance(by, pl, 7, plain);
    CHECK(mv.size() == 2); // share 7 / 3 = 2
    CHECK(mv.size() == 2 && mv[0].first == 12 && mv[0].second == 2 && mv[1].first == 13 && mv[1].second == 2);
    CHECK(by[0].size() == 4 && by[2].size() == 2 && by[1].size() == 1); // guest 1 had one: no newcomer, gets nothing
    // the richest gives, never below the share: 0 has 3, 1 has 3, 2 joins: share 2, one from each? the richest each time
    std::map<uint8_t, std::vector<int>> b2 = {{0, {1, 2, 3}}, {1, {4, 5, 6}}};
    auto m2 = balance(b2, pl, 6, [](int) { return true; });
    CHECK(m2.size() == 2 && b2[0].size() == 2 && b2[1].size() == 2 && b2[2].size() == 2);
    // only born members left: the first one is taken (plain first, then any)
    std::map<uint8_t, std::vector<int>> b3 = {{0, {10, 11, 12, 13}}};
    auto m3 = balance(b3, std::vector<uint8_t>{0, 1}, 4, [](int m) { return m == 13; });
    CHECK(m3.size() == 2 && m3[0].first == 13 && m3[1].first == 10);
    // a player who has members is no newcomer; no players: nothing
    std::map<uint8_t, std::vector<int>> b4 = {{0, {1, 2, 3, 4}}, {1, {5}}};
    CHECK(balance(b4, std::vector<uint8_t>{0, 1}, 5, [](int) { return true; }).empty());
    CHECK(balance(b4, std::vector<uint8_t>{}, 5, [](int) { return true; }).empty());
}

// BUG-1450: the game's leader (the host's chief #1, first in member order and plain) never moves; off (the 4-argument
// form, tribe.balance_leader off) it is the first one given
static void balance_leader()
{
    printf("owner dealing: the balance keeps the leader (BUG-1450)\n");
    std::vector<uint8_t> pl = {0, 1};
    auto plain = [](int) { return true; };
    auto lead = [](int m) { return m == 1; };
    // the guest's rejoin with its claims lost: the host holds all 7 (#1 the leader first), the guest has none
    std::map<uint8_t, std::vector<int>> by = {{0, {1, 2, 3, 4, 5, 6, 7}}};
    auto mv = balance(by, pl, 7, plain, lead);
    CHECK(mv.size() == 3 && mv[0].first == 2 && mv[1].first == 3 && mv[2].first == 4);
    CHECK(std::find(by[0].begin(), by[0].end(), 1) != by[0].end() && by[1].size() == 3);
    std::map<uint8_t, std::vector<int>> old = {{0, {1, 2, 3, 4, 5, 6, 7}}};
    auto mo = balance(old, pl, 7, plain);
    CHECK(mo.size() == 3 && mo[0].first == 1 && mo[0].second == 1); // off: the leader goes to the guest (the bug)
    // the leader the only plain one (the rest born or given): the next member is given, not the leader
    std::map<uint8_t, std::vector<int>> b2 = {{0, {1, 2, 3, 4}}};
    auto m2 = balance(b2, pl, 4, [](int m) { return m == 1; }, lead);
    CHECK(m2.size() == 2 && m2[0].first == 2 && m2[1].first == 3);
    // only the leader left above the share: nothing (no endless loop, no leader)
    std::map<uint8_t, std::vector<int>> b3 = {{0, {1}}};
    CHECK(balance(b3, std::vector<uint8_t>{0, 1}, 2, plain, lead).empty() && b3[0].size() == 1);
    std::map<uint8_t, std::vector<int>> b4 = {{0, {1, 2, 3}}};
    auto m4 = balance(b4, std::vector<uint8_t>{0, 1}, 3, plain, [](int m) { return m == 1 || m == 2; });
    CHECK(m4.size() == 1 && m4[0].first == 3);
}

// BUG-0620: the host keeps a dead member's body while the game does, at most kBodyMax s
static void bodies()
{
    printf("member hold: the bodies of BUG-0620\n");
    BodyHold h = body_hold(true, true, 0, 0, 100.0);
    CHECK(h.keep && h.since == 100.0); // first seen now
    h = body_hold(true, true, 0, h.since, 150.0);
    CHECK(h.keep && h.since == 100.0);
    h = body_hold(true, true, 0, h.since, 160.0);
    CHECK(h.keep); // exactly kBodyMax: still sent
    h = body_hold(true, true, 0, 100.0, 160.5);
    CHECK(!h.keep && h.since == 100.0); // longer: the entry goes
    CHECK(!body_hold(false, true, 0, 0, 100).keep);      // the object gone (or another one at its address)
    CHECK(!body_hold(true, false, 0, 0, 100).keep);      // alive and out of every list: not a body (it goes)
    CHECK(!body_hold(true, true, -1, 0, 100).keep);      // its tribe is gone
    CHECK(!body_hold(true, true, kMaxTribes, 0, 100).keep); // beyond the snapshot's tribe table
    CHECK(body_hold(true, true, kMaxTribes - 1, 0, 100).keep);
    CHECK(body_hold(true, false, 0, 0, 100).since == 0); // not a body: its time is not started
}

// the guest's per-entry decisions of a snapshot
static void apply()
{
    printf("snapshot apply: grow up, make a mirror, the bind candidate, the knock-out (BUG-0857, BUG-0665, BUG-0173)\n");
    CHECK(grow_up(true, 1, false, 0, false));
    CHECK(!grow_up(false, 1, false, 0, false)); // tribe.mirror_grow off: by its own timer
    CHECK(!grow_up(true, 0, false, 0, false) && !grow_up(true, 1, true, 0, false) && !grow_up(true, 1, false, 1, false) &&
          !grow_up(true, 1, false, 0, true));
    CHECK(make_mirror(false, false, false) && make_mirror(false, true, true));
    CHECK(!make_mirror(false, true, false)); // tribe.join_body off: no mirror for a body (0.7.10)
    CHECK(!make_mirror(true, false, true));
    std::vector<Candidate> v = {{0, 0, 0, false}, {3, 0, 0, true}, {4, 0, 0, false}, {10, 0, 0, false}};
    CHECK(pick_bind(v, 3.2f, 0, 0) == 2); // the nearest unbound (index 1 is bound to another mirror)
    CHECK(pick_bind(v, 0.5f, 0, 0) == 0);
    CHECK(pick_bind(v, 20, 0, 0) == -1);  // none within 6 m: spawn
    CHECK(pick_bind(v, 16, 0, 0) == -1);  // exactly 6 m: not nearer than 6 m
    CHECK(pick_bind(v, 15.9f, 0, 0) == 3);
    CHECK(pick_bind({}, 0, 0, 0) == -1);
    CHECK(ko(true, 0, false) == Ko::Death && ko(true, -1, true) == Ko::Death);
    CHECK(ko(true, 50, true) == Ko::Replace && ko(true, 50, false) == Ko::None);
    CHECK(ko(false, 0, true) == Ko::None); // tribe.ko off: the mirror stands with its last health
}

// C7 (BUG-1160): the member animations' own message type for a peer that knows it, MSG_NPC_ANIM for an older one
static void anim_type()
{
    printf("member animations: MSG_TRIBE_ANIM for a peer with the tribe family's minor, MSG_NPC_ANIM for 0.7.14 (C7)\n");
    using namespace wire::tribe_anim;
    std::vector<net::FamilyRev> none, old15 = {{6, 1, 0}}, new15 = {{6, 1, kMinor}}, later = {{6, 1, kMinor + 3}},
                                       rev2 = {{6, 2, 0}}, other = {{7, 1, 5}};
    CHECK(type_for(false, none, true) == net::MSG_NPC_ANIM);   // 0.7.14 and older: no families sent
    CHECK(type_for(true, old15, true) == net::MSG_NPC_ANIM);   // a 0.7.15 build before C7 (tribe 1.0)
    CHECK(type_for(true, new15, true) == net::MSG_TRIBE_ANIM);
    CHECK(type_for(true, later, true) == net::MSG_TRIBE_ANIM); // a later minor reads it too
    CHECK(type_for(true, rev2, true) == net::MSG_NPC_ANIM);    // another rev: refused anyway; never the new type
    CHECK(type_for(true, other, true) == net::MSG_NPC_ANIM);   // no tribe family in the list
    CHECK(type_for(true, new15, false) == net::MSG_NPC_ANIM);  // tribe.anim_msg off: 0.7.14's type for everyone
    // the kinds: exactly npc.cpp's whitelist of 0.7.14 (2..12, 14, 15, 16, 20, 21); the NPC's own kinds 1 and 13 are not
    int n = 0;
    for (int k = 0; k < 256; k++) {
        bool want = (k >= 2 && k <= 12) || k == 14 || k == 15 || k == 16 || k == 20 || k == 21;
        CHECK(is_tribe_kind((uint8_t)k) == want);
        n += want;
    }
    CHECK(n == 16);
    // the kinds a guest takes outside Tribe: the party music's stop (BUG-0890), the game-over and pause waits
    for (int k = 0; k < 256; k++)
        CHECK(any_mode((uint8_t)k) == (k == K_PARTY_STOP || k == K_GAMEOVER || k == K_HOST_PAUSE));
}

// BUG-1271: a member's species against its owner's own line
static void own_species()
{
    const uint32_t slot = 0x067B3E4A, line = 0x7C123456, other = 0x290229B9;
    CHECK(species_act(line, slot, slot, 0, true) == SpeciesAct::Apply);   // a guest's member of the slot's species
    CHECK(species_act(line, slot, slot, 0, false) == SpeciesAct::Wait);   // its creation not buildable here yet
    CHECK(species_act(line, line, slot, line, true) == SpeciesAct::Keep); // already
    CHECK(species_act(line, other, slot, 0, true) == SpeciesAct::Apply);  // any other species: the owner's
    CHECK(species_act(slot, slot, slot, 0, true) == SpeciesAct::Keep);    // a line equal to the slot is none
    CHECK(species_act(0, line, slot, line, true) == SpeciesAct::Revert);  // given to the host / its owner left / off
    CHECK(species_act(0, other, slot, 0, true) == SpeciesAct::Keep);      // never touched by the mod: as it is
    CHECK(species_act(0, other, slot, line, true) == SpeciesAct::Keep);   // changed since by someone else
    CHECK(species_act(0, slot, slot, line, true) == SpeciesAct::Keep);    // back already
}


// BUG-1335: a hand bone against the body's bone array (CreateEffect's read). The lab's case (20261119-214823
// late_species): the hand bone 64 from the species' limb table, the body's array not built that far yet. The old rule
// (`--nofix`: the game's only check, bone != -1) lets it through: FAILS
static bool g_nofix = false;
static void hand_bone()
{
    using bone_rules::Bone;
    auto rule = [](bool have, uint32_t b, uint32_t e, int bone) {
        return g_nofix ? (bone == -1 || have ? Bone::Ok : Bone::Unknown) : bone_rules::check(have, b, e, bone);
    };
    const uint32_t b = 0x1218E000;
    CHECK(rule(true, b, b + 24 * 700, 20) == Bone::Ok);   // the fixture creature: 24 bones, a hand at 20
    CHECK(rule(true, b, b + 24 * 700, 23) == Bone::Ok);   // the last bone
    CHECK(rule(true, b, b + 24 * 700, 24) == Bone::Out);  // one past the end
    CHECK(rule(true, b, b + 40 * 700, 64) == Bone::Out);  // the lab's: hand 64, the body not built that far
    CHECK(rule(true, b, b + 80 * 700, 64) == Bone::Ok);   // the same body once built
    CHECK(rule(true, 0, 0, 64) == Bone::Out);             // no bones at all yet
    CHECK(rule(true, b, b, 0) == Bone::Out);              // an empty array
    CHECK(rule(true, b, b + 24 * 700, -1) == Bone::Ok);   // -1: the game's own "no bone" (CreateEffect returns null)
    CHECK(rule(false, 0, 0, 5) == Bone::Unknown);         // no model to judge by
    CHECK(rule(true, b, b + 24 * 700 + 3, 5) == Bone::Unknown); // not an array of bones: not judged
    CHECK(rule(true, b, b + 24 * 700, -7) == Bone::Out);  // a negative index other than -1
}

// BUG-1280 (found by the Lineages fork, its BUG-9060): every vehicle editor the game opens at the end of Tribe (the
// archetype rule of 0xCD2308) is an end-of-Tribe editor for the BUG-0849 guard. FAILS with `--nofix` (the old list)
static void end_editors()
{
    using namespace tribe_editors;
    CHECK(vehicle_editor(kArchetypeA) == 0xF670AA43u);
    CHECK(vehicle_editor(kArchetypeB) == 0x9AD7D4AAu);
    CHECK(vehicle_editor(kArchetypeAggressive) == 0x7D433FADu && vehicle_editor(0) == 0x7D433FADu);
    for (uint32_t a : {kArchetypeA, kArchetypeB, kArchetypeAggressive, 0u, 0xFFFFFFFFu})
        CHECK(end_editor(vehicle_editor(a), !g_nofix));
    CHECK(end_editor(kCityHall, !g_nofix));
    CHECK(!end_editor(0x7CB21BADu) && !end_editor(0x465C50BAu)); // no such editor / another editor
}

// BUG-1235 (tribe.smooth_bound): the frame a walked member mirror draws = the placing's step (walk_place: at most
// (sp + catch_up) x dt, with lead_speed at most (2 x lead_speed + catch_up - sp) x dt) + the game's walk of the next
// frame at sp. The lab's case (tribe_walk_player 20261121-003202 member 3, 20261119-214823 member 7): a walk start in
// the smoothed path while the late lead catches up at 1.49-1.51x: sp = raw lead = 13.4-13.7 m/s, catch_up 3 m/s
// (catch_prop off there), 32 ms frames; the test's jump limit 3 x 9 m/s x dt. FAILS with `--nofix` (the 0.7.16 rc rule)
static float drawn_frame(float lead_speed, float sp, float catch_up, float dt)
{
    float max_step = (sp + catch_up) * dt;
    if (lead_speed > 0)
        max_step = std::min(max_step, std::max(0.f, 2.f * lead_speed + catch_up - sp) * dt);
    return max_step + sp * dt;
}

static void smooth_bound()
{
    printf("member mirror frame bound: smoothed walk start while the late lead catches up (BUG-1235)\n");
    const bool fix = !g_nofix;
    const float dt = 0.032f, limit = 3.f * 9.f * dt; // 0.864 m
    for (float raw : {13.4f, 13.7f}) {
        const float rate = raw / 9.f;
        float ls = mirror_lead_speed(true, fix, raw, raw, true, rate);
        CHECK(drawn_frame(ls, raw, 3.f, dt) < limit); // 0.67 m with the bound, 0.95 m without (the lab's frames)
        CHECK(ls > 8.9f && ls < 9.1f);                // the body's own speed
    }
    // without a catch-up the bound is BUG-0619's (the raw lead's speed); a standing body still gets the 0.5 m/s floor
    CHECK(!fix || mirror_lead_speed(true, true, 9.f, 9.f, false, 1.f) == 9.f);
    CHECK(!fix || mirror_lead_speed(true, true, 0.f, 0.f, false, 1.f) == 0.5f);
    // the raw lead (lead_sp < 0): drive.lead_keep's bound, only while it catches up, unchanged by the switch
    CHECK(mirror_lead_speed(true, false, -1.f, 13.5f, true, 1.5f) == 9.f);
    CHECK(mirror_lead_speed(true, true, -1.f, 9.f, false, 1.f) == 0.f);
    CHECK(mirror_lead_speed(false, true, -1.f, 13.5f, true, 1.5f) == 0.f);
    // the switch off: no bound in the smoothed path (the 0.7.16 rc rule; the lab's 0.95 m frame)
    CHECK(mirror_lead_speed(true, false, 13.5f, 13.5f, true, 1.5f) == 0.f);
    CHECK(drawn_frame(0.f, 13.6f, 3.f, dt) > limit);
    // BUG-1451 (tribe.smooth_catch): BUG-1235's case 1-2 m behind keeps the body's own speed; any lag stays under the
    // jump limit (at most kLagCatchMax: 0.67 m frames)
    for (float raw : {13.4f, 13.7f})
        for (float lag : {1.f, 2.f})
            CHECK(mirror_lead_speed(true, true, raw, raw, true, raw / 9.f, true, lag) > 8.9f &&
                  mirror_lead_speed(true, true, raw, raw, true, raw / 9.f, true, lag) < 9.1f);
    CHECK(drawn_frame(mirror_lead_speed(true, true, 13.6f, 13.6f, true, 13.6f / 9.f, true, 20.f), 13.6f, 3.f, dt) < limit);
    // body_trail_tribe_player 20261122-194210 t1: the host slowed to ~2 m/s while its late copy stood 3.3 m behind; the
    // aim (the smoothed target closing that offset) at 6 m/s, 33 ms frames: held to (2 x 2 + 3 - 6) x dt = 0.03 m a
    // frame by the body's speed alone; with the catch-up the placing closes (sp + catch_up) x dt again (as before 0.7.16)
    {
        const float sp = 6.f, ddt = 0.033f;
        float off = mirror_lead_speed(true, true, 2.f, sp, false, 1.f, false, 3.3f);
        float on = mirror_lead_speed(true, true, 2.f, sp, false, 1.f, !g_nofix, 3.3f);
        CHECK(off == 2.f);
        CHECK(drawn_frame(on, sp, 3.f, ddt) - sp * ddt >= (sp + 3.f) * ddt - 1e-4f); // the placing's full step
        CHECK(!g_nofix || drawn_frame(off, sp, 3.f, ddt) - sp * ddt < 0.05f);
    }
}

// BUG-1451 (tribe.smooth_catch, second step): what walk_place lets a frame draw at most, m/s (the placing's bound with its
// walk speed + the game's walk of the next frame at that walk speed), and what it draws when the game walks `game` m/s
static float frame_speed(float lead_speed, float sp, float walk_speed, float catch_up, float game = -1.f)
{
    const float walk = walk_speed > 0 ? std::min(walk_speed, sp) : sp;
    float place = sp + catch_up;
    if (lead_speed > 0)
        place = std::min(place, std::max(0.f, 2.f * lead_speed + catch_up - walk));
    return place + (game >= 0 ? std::min(game, walk) : walk);
}

static float eff_catch(float sp, float lag, float base_catch, bool catch_prop)
{
    return catch_prop ? std::max(base_catch, std::min(lag / 0.25f, sp + base_catch)) : base_catch;
}

// The lab's cases (`body_trail_tribe_player`, `coop.bodyrec diag` tracks):
// 1. 20261123-124134 t9 & 125713 t1: late walk start at 2x catch-up, game walks 0-3.3 m/s while aim runs 15-17 m/s.
// 2. 20261123-125053 t1: lag 0.95 m (< 1 m) behind an aim racing at 10.9 m/s (body 4.3 m/s), stalled at 0.7 m/s.
// 3. 20261123-125859 t7: raw lead (lead_speed 0) with sp decayed to 1.5 m/s during a burst while 3.3 m behind.
// FAILS with `--nofix`.
static void late_catch()
{
    printf("member mirror catch-up after a late walk start: bounded walk + placing budget (BUG-1451)\n");
    const bool fix = !g_nofix;
    const float budget = 2.f * 9.f + 3.f; // BUG-0619 / BUG-1235: 21 m/s = 0.672 m at 32 ms (< 27 m/s jump limit)
    // (1a) 124134 t9 26.04 s: smoothed target, lead_sp 18 (2x9), sp 14.96, lag 2.16 m, game walked 3.3 m/s
    {
        float ls = mirror_lead_speed(true, true, 18.f, 14.96f, true, 2.f, fix, 2.16f);
        CHECK(ls > 8.9f && ls < 9.1f);
        CatchBound cb = mirror_catch_bound(ls, fix, 18.f, 14.96f, 2.f, 3.f, false, true, 2.16f);
        float cu = eff_catch(14.96f, 2.16f, cb.catch_up, false);
        CHECK(frame_speed(cb.lead_speed, 14.96f, cb.walk_speed, cu, 0.f) >= 15.9f);   // even at game walk 0 (held=1)
        CHECK(frame_speed(cb.lead_speed, 14.96f, cb.walk_speed, cu, 3.3f) >= 19.f);   // 9.3 m/s without the fix
        CHECK(frame_speed(cb.lead_speed, 14.96f, cb.walk_speed, cu) <= budget + 1e-3f);
    }
    // (1b) 124134 t9 25.976 s: raw lead catching up at 2x, sp 9 (body's own), lag 1.90 m, catch_prop on, game 3.1 m/s
    {
        float ls = mirror_lead_speed(true, true, -1.f, 9.f, true, 2.f, fix, 1.9f);
        CHECK(ls == 4.5f);
        CatchBound cb = mirror_catch_bound(ls, fix, -1.f, 9.f, 2.f, 3.f, true, true, 1.9f);
        float cu = eff_catch(9.f, 1.9f, cb.catch_up, true);
        CHECK(frame_speed(cb.lead_speed, 9.f, cb.walk_speed, cu, 0.f) >= 15.9f);
        CHECK(frame_speed(cb.lead_speed, 9.f, cb.walk_speed, cu, 3.1f) >= 19.f); // 10.7 m/s without the fix
        CHECK(frame_speed(cb.lead_speed, 9.f, cb.walk_speed, cu) <= budget + 1e-3f);
    }
    // (2) 125053 t1 17.463 s: lag 0.95 m (< 1 m), aimSp 10.9, lead_sp 8.3, rate 1.92 (body 4.32), game 0 m/s
    {
        float ls = mirror_lead_speed(true, true, 8.3f, 10.9f, true, 1.92f, fix, 0.95f);
        CatchBound cb = mirror_catch_bound(ls, fix, 8.3f, 10.9f, 1.92f, 3.f, false, true, 0.95f);
        float cu = eff_catch(10.9f, 0.95f, cb.catch_up, false);
        CHECK(frame_speed(cb.lead_speed, 10.9f, cb.walk_speed, cu, 0.f) >= 7.0f); // was 0.7 m/s without the fix
        CHECK(frame_speed(cb.lead_speed, 10.9f, cb.walk_speed, cu) <= 2.f * ls + 3.f + 1e-3f);
    }
    // (3) 125859 t7 34.668 s: raw lead, not late_catching (ls=0), sp decayed to 1.5 m/s while lag 3.3 m
    {
        float ls = mirror_lead_speed(true, true, -1.f, 1.5f, false, 1.f, fix, 3.3f);
        CHECK(ls == 0.f);
        CatchBound cb = mirror_catch_bound(ls, fix, -1.f, 1.5f, 1.f, 3.f, true, true, 3.3f);
        float cu = eff_catch(1.5f, 3.3f, cb.catch_up, true);
        CHECK(frame_speed(cb.lead_speed, 1.5f, cb.walk_speed, cu, 0.f) >= 17.9f); // was 6.0 m/s without the fix
        CHECK(frame_speed(cb.lead_speed, 1.5f, cb.walk_speed, cu) <= budget + 1e-3f);
    }
    // (4) first step's case (20261122-194210 t1): host slowed to 2 m/s, copy 3.3 m behind, sp 6
    {
        float ls = mirror_lead_speed(true, true, 2.f, 6.f, false, 1.f, fix, 3.3f);
        CatchBound cb = mirror_catch_bound(ls, fix, 2.f, 6.f, 1.f, 3.f, false, true, 3.3f);
        float cu = eff_catch(6.f, 3.3f, cb.catch_up, false);
        CHECK(frame_speed(cb.lead_speed, 6.f, cb.walk_speed, cu, 0.f) >= 15.9f);
        CHECK(frame_speed(cb.lead_speed, 6.f, cb.walk_speed, cu) <= budget + 1e-3f);
    }
    // Grid invariant: never exceeds max(before, 2 * max(body, 9) + 3), switch off is identity, and normal
    // steady/slow frames (lag < 1 m, sp <= body) are untouched.
    for (float lag : {0.f, 0.5f, 0.99f, 1.f, 1.5f, 2.f, 4.f, 8.f})
        for (float sp : {0.5f, 2.f, 6.f, 9.f, 12.f, 13.6f, 16.f, 18.f})
            for (float lsp : {-1.f, 0.f, 2.f, 9.f, 13.6f, 18.f})
                for (float rate : {1.f, 1.5f, 2.f})
                    for (bool cp : {false, true}) {
                        if (lsp >= 0.f && cp)
                            continue; // mirror_drive sets catch_prop only for raw lead (lead_sp < 0)
                        float ls = mirror_lead_speed(true, true, lsp, sp, rate > 1.f, rate, true, lag);
                        CatchBound cb = mirror_catch_bound(ls, true, lsp, sp, rate, 3.f, cp, true, lag);
                        float old_cu = eff_catch(sp, lag, 3.f, cp);
                        float new_cu = eff_catch(sp, lag, cb.catch_up, cp);
                        float before = frame_speed(ls, sp, -1.f, old_cu);
                        float after = frame_speed(cb.lead_speed, sp, cb.walk_speed, new_cu);
                        float body = lsp >= 0.f ? lsp / rate : sp;
                        float cap = 2.f * std::max(body, kLagCatchMax) + kLagCatchBase;
                        CHECK(after <= std::max(before, cap) + 1e-3f);
                        if (body <= 9.f)
                            CHECK(after <= std::max(before, budget) + 1e-3f);
                        if (body <= 9.f && (ls > 0.f || lag >= kLagWalkFull))
                            CHECK(after <= budget + 1e-3f);
                        if (lag < kLagCatchMin && sp <= std::max(body, 0.5f))
                            CHECK(cb.lead_speed == ls && cb.walk_speed < 0 && cb.catch_up == 3.f);
                        CatchBound off = mirror_catch_bound(ls, false, lsp, sp, rate, 3.f, cp, true, lag);
                        CHECK(off.lead_speed == ls && off.walk_speed < 0 && off.catch_up == 3.f);
                    }
    // BUG-1235's case (13.4-13.7 m/s, 1-2 m behind): still strictly under 0.864 m per 32 ms frame
    for (float raw : {13.4f, 13.7f})
        for (float lag : {1.f, 2.f}) {
            float ls = mirror_lead_speed(true, true, raw, raw, true, raw / 9.f, true, lag);
            CatchBound cb = mirror_catch_bound(ls, true, raw, raw, raw / 9.f, 3.f, false, true, lag);
            float cu = eff_catch(raw, lag, cb.catch_up, false);
            CHECK(frame_speed(cb.lead_speed, raw, cb.walk_speed, cu) * 0.032f < 0.864f);
        }
}

// BUG-1460: the make-way hook leaves out only a citizen without a tribe; a dead mirror stands still only when it was a
// host body taken out of its tribe. With `--nofix` (the switches off) neither acts: the first checks fail
static void body_rules()
{
    printf("tribe-less walkers: make-way skip and still bodies (BUG-1460)\n");
    const bool fix = !g_nofix;
    int t = 0;
    CHECK(makeway_skip(fix, true, nullptr)); // the fault's case (FAILS with --nofix)
    CHECK(!makeway_skip(fix, true, &t));             // a citizen in its tribe: the game's own step
    CHECK(!makeway_skip(fix, false, nullptr));       // an animal (its herd path, no tribe read)
    CHECK(!makeway_skip(false, true, nullptr));      // the switch off: the game's function always
    CHECK(body_still(fix, true, true)); // (FAILS with --nofix)
    CHECK(!body_still(fix, false, true) && !body_still(fix, true, false));
}

// BUG-1235 / item 12 of docs/plan-0.7.17.md (drive.lead_cap): the frame a walked member mirror draws = walk_place's
// placing step (drive::walk_place_max_step) + the game's walk of the next frame at walk_sp. The lab's raw-path frames
// (tribe_walk_player 20261123-023643 guest's view of member 8: 9 m/s, 2.74 m behind, the game walking 9 m/s, 32 ms;
// 20261123-071312 member 1: a 12 m/s run, 1.40 m behind, the game at 7.74 m/s, 31 ms); the test's jump limit
// 3 x 9 m/s x dt (the members' p95 speed 9). FAILS with --nofix.
static float raw_frame(float sp, float err, float gv, float dt, bool fix)
{
    const float ls = mirror_lead_speed(true, true, -1.f, sp, false, 1.f, true, err, fix);
    return drive::walk_place_max_step(sp, sp, gv, err, dt, 3.f, true, true, ls, false, fix) + sp * dt;
}
static void lead_cap()
{
    printf("member mirror frame bound: the raw lead's catch-up (BUG-1235, drive.lead_cap)\n");
    const bool fix = !g_nofix;
    CHECK(raw_frame(9.f, 2.74f, 9.15f, 0.032f, fix) < 3.f * 9.f * 0.032f);   // 0.64 m (0.93 m before)
    CHECK(raw_frame(12.f, 1.40f, 7.74f, 0.031f, fix) < 3.f * 9.f * 0.031f);  // 0.68 m (0.92 m before)
    CHECK(raw_frame(9.f, 2.74f, 9.15f, 0.032f, false) > 3.f * 9.f * 0.032f); // the 0.7.16.1 rule: the lab's jump
    // the hard bound: never more than 2 x the body's speed + 3 m/s in a frame, whatever the error and the game's walk
    for (float err : {0.5f, 1.5f, 3.f, 9.f})
        for (float gv : {0.f, 4.f, 9.f})
            CHECK(!fix || raw_frame(9.f, err, gv, 0.032f, true) <= (2.f * 9.f + 3.f) * 0.032f + 1e-4f);
    // a big error (BUG-0674, 6-9 m after a switch) still closes fast: the frame at the body's speed + 12 m/s
    CHECK(!fix || std::fabs(raw_frame(9.f, 9.f, 9.f, 0.032f, true) - 21.f * 0.032f) < 1e-3f);
    // the smoothed path (catch_prop off) with BUG-1451's lag bound: unchanged over kSlowCapErr (body_trail_tribe_player
    // 20261122-194210 t1: 3.3 m behind, the host at 2 m/s, the aim at 6 m/s): the placing's full (sp + 3) step
    {
        const float sp = 6.f, dt = 0.033f;
        const float ls = mirror_lead_speed(true, true, 2.f, sp, false, 1.f, true, 3.3f, fix);
        CHECK(std::fabs(drive::walk_place_max_step(sp, sp, sp, 3.3f, dt, 3.f, false, true, ls, false, fix) -
                        (sp + 3.f) * dt) < 1e-4f);
    }
    // slow phases with a small error (the stop-and-go half: the guest's member 9 at 1.6 m/s, 0.46 m behind, drawn
    // 4.8-5.0 m/s in 20261123-023643): whether the game's next walk comes (walk_sp) or not (0), the frame stays within the
    // test's uneven line (the target's step +- half of it + 1 m/s)
    for (float sp : {1.6f, 3.2f, 4.5f})
        for (float next : {0.f, sp}) {
            const float dt = 0.033f, ts = sp * dt;
            const float ls = mirror_lead_speed(true, true, sp, sp, false, 1.f, true, 0.46f, fix);
            const float drawn = drive::walk_place_max_step(sp, sp, sp * 0.8f, 0.46f, dt, 3.f, false, true, ls, false, fix) +
                                next * dt;
            CHECK(!fix || std::fabs(drawn - ts) <= 0.5f * ts + 1.f * dt);
        }
    // the lab's frame itself, the game walking 1.6 m/s next frame: 1.5 x 1.6 + 0.9 = 3.3 m/s (4.6 m/s placing + walk before)
    CHECK(drive::walk_place_max_step(1.6f, 1.6f, 1.28f, 0.46f, 0.033f, 3.f, false, true, 1.6f, false, fix) + 1.6f * 0.033f <=
          3.3f * 0.033f + 1e-4f);
    // no bound asked (lead_speed 0: the NPC proxies, Creature and Civ): the old (sp + catch_up) step, switch on or off
    CHECK(std::fabs(drive::walk_place_max_step(4.f, 4.f, 4.f, 2.f, 0.1, 3.f, true, true, 0.f, false, true) -
                    (4.f + 7.f) * 0.1f) < 1e-4f); // catch_up min(2 / 0.25, 4 + 3)
    // the switch off: the raw lead without a late catch-up has no bound (0.7.16.1)
    CHECK(mirror_lead_speed(true, true, -1.f, 9.f, false, 1.f, true, 1.f, false) == 0.f);
    CHECK(!fix || mirror_lead_speed(true, true, -1.f, 9.f, false, 1.f, true, 1.f, true) == 9.f);
}

// 0.7.17 WP-B1, the audit's TR items and the save's taken members: each rule with its switch on (the lab's case) and off
// (0.7.16.1); with `--nofix` the first check of each FAILS
static void audit_tr()
{
    printf("audit TR-7, 8, 9, 11 and the save's taken members (BUG-1493..1496, BUG-1522)\n");
    const bool fix = !g_nofix;
    // TR-8: a picked-empty tree (+0x48 = 0) of a big tree (+0x4C = 0x1F) is no gather target
    CHECK(!tree_has_fruit(fix, 0, 0x1F));        // (FAILS with --nofix)
    CHECK(tree_has_fruit(fix, 0x04, 0x1F));      // fruit left
    CHECK(tree_has_fruit(false, 0, 0x07));       // the 0.7.16.1 read: every tree passes
    CHECK(tree_has_fruit(true, 0x01, 0x07) && !tree_has_fruit(true, 0, 0));
    // TR-7: the hold goes when the mirror is not placed from the host any more
    CHECK(air_release(fix, true, true, false));  // the host away (FAILS with --nofix)
    CHECK(air_release(fix, true, false, true) == fix); // no snapshot for 3 s
    CHECK(!air_release(fix, true, false, false)); // placed from the host: the hold is the air list's
    CHECK(!air_release(fix, false, true, true));  // no hold
    CHECK(!air_release(false, true, true, true));
    // TR-9: a guest in another world drops the host's music plays and its caption's going up, takes the stops and ends
    CHECK(elsewhere_drops(fix, true, 20, true)); // the game-over caption up (FAILS with --nofix)
    for (uint8_t k : {4, 5, 7})
        CHECK(elsewhere_drops(fix, true, k, true) == fix);
    CHECK(elsewhere_drops(fix, true, 21, true) == fix);
    for (uint8_t k : {6, 8})
        CHECK(!elsewhere_drops(fix, true, k, false)); // the stops pass
    CHECK(!elsewhere_drops(fix, true, 20, false) && !elsewhere_drops(fix, true, 21, false)); // a wait's end passes
    for (uint8_t k : {2, 3, 4, 11, 16, 20})
        CHECK(!elsewhere_drops(fix, false, k, true)); // in the host's world: every kind
    CHECK(!elsewhere_drops(false, true, 20, true));
    // TR-11: a theme the relay plays is stopped at the session's end in Tribe; a stop outside Tribe waits for the return
    CHECK(theme_end(fix, true, true) == ThemeEnd::Stop); // (FAILS with --nofix)
    CHECK(theme_end(fix, false, false) == (fix ? ThemeEnd::Later : ThemeEnd::Lost));
    CHECK(theme_end(fix, true, false) == ThemeEnd::Stop);
    CHECK(theme_end(false, true, true) == ThemeEnd::Lost && theme_end(false, false, false) == ThemeEnd::Lost);
    // BUG-1522: one decision for the member, selectable and domestic herd vectors.
    struct Ref { void* p; unsigned serial; };
    int owner, member, spatial;
    StrippedMember<Ref> saved{{&owner, 5}, {&member, 8}, 0x354, &spatial};
    unsigned owner_serial = 5, member_serial = 8;
    bool duplicate = false;
    unsigned reads = 0;
    auto alive = [&](Ref r) { return r.serial == (r.p == &owner ? owner_serial : member_serial); };
    auto contains = [&](void* p, uintptr_t off, void* slot) {
        CHECK(p == &owner && off == saved.off && slot == saved.slot);
        reads++;
        return duplicate;
    };
    CHECK(took_goes_back(fix, saved, alive, contains));
    member_serial = 0; // removed during the save (FAILS with --nofix)
    CHECK(!took_goes_back(fix, saved, alive, contains));
    member_serial = 9; // another citizen at that address
    CHECK(took_goes_back(fix, saved, alive, contains) == !fix);
    member_serial = 8;
    duplicate = true;
    CHECK(took_goes_back(fix, saved, alive, contains) == !fix);
    CHECK(took_goes_back(false, saved, alive, contains));
    CHECK(reads == (fix ? 2u : 0u));
    duplicate = false;
    reads = 0;
    owner_serial = 6; // new tribe at the same address with the original citizen still alive
    CHECK(!took_goes_back(true, saved, alive, contains));
    CHECK(reads == 0); // never even probe a stale vector
    saved.slot = &member;
    saved.off = 0x40; // a pet from a removed domesticated herd
    owner_serial = 0;
    CHECK(!took_goes_back(true, saved, alive, contains));
    CHECK(reads == 0);
    owner_serial = 5;
    CHECK(took_goes_back(true, saved, alive, contains));
}

static void hold_track_and_hand_side()
{
    printf("hold track rebind (BUG-1347) and hand side (BUG-1458)\n");
    const bool fix = !g_nofix;
    // BUG-1347: track handle matches 0x9FF630: ((slot + 1) & 0xFF) | (gen << 8)
    CHECK(track_handle(0, 1) == 0x101u);
    CHECK(track_handle(15, 0x42) == 0x4210u);
    CHECK(track_handle(16, 1) == 0u);
    CHECK(!track_live_state(0) && track_live_state(1) && track_live_state(2) && !track_live_state(3));

    // Hold retry policy: with track_fix ON, retries every 0.15 s (even off slow tick) up to 4 times and restarts idle
    CHECK(hold_retry_action(true, fix, true, false, 0.16, 0.5, 0, true, true, false) ==
          (fix ? HoldRetryAction::Retry : HoldRetryAction::None)); // FAILS with --nofix
    CHECK(hold_retry_action(true, fix, true, false, 0.20, 0.8, 0, true, false, true) ==
          (fix ? HoldRetryAction::RestartAndRetry : HoldRetryAction::Clear)); // FAILS with --nofix
    CHECK(hold_retry_action(true, true, true, false, 0.20, 2.5, 0, true, false, true) == HoldRetryAction::Clear);
    CHECK(hold_retry_action(true, true, true, false, 0.20, 0.5, 4, true, true, true) == HoldRetryAction::Clear);
    CHECK(hold_retry_action(false, true, true, false, 0.50, 0.5, 0, true, true, true) == HoldRetryAction::None);
    CHECK(hold_retry_action(true, true, true, true, 0.50, 0.5, 0, true, true, true) == HoldRetryAction::None);

    // BUG-1458: hand slot lookup and secondary opposite-side selection (Citizen_PickHandBone 0xC24270)
    HandLimb two[2] = {{10, 0}, {14, 1}};
    CHECK(find_hand_slot(two, 2, 10) == 0);
    CHECK(find_hand_slot(two, 2, 14) == 1);
    CHECK(find_hand_slot(two, 2, 99) == -1);
    CHECK(pick_secondary_slot(two, 2, 0) == 1);
    CHECK(pick_secondary_slot(two, 2, 1) == 0);

    // Four limbs (two left, two right): secondary picks first opposite-side limb wrapping from primary+1
    HandLimb four[4] = {{10, 0}, {11, 0}, {20, 1}, {21, 1}};
    CHECK(pick_secondary_slot(four, 4, 0) == 2);
    CHECK(pick_secondary_slot(four, 4, 1) == 2);
    CHECK(pick_secondary_slot(four, 4, 2) == 0);
    // Single limb: secondary falls back to (0 + 1) % 1 == 0
    HandLimb one[1] = {{7, 0}};
    CHECK(pick_secondary_slot(one, 1, 0) == 0);
}

static void friendly_fire()
{
    printf("friendly fire (BUG-0899)\n");
    CHECK(!can_ff_target(false, 0, 1));
    CHECK(can_ff_target(true, 0, 1));
    CHECK(can_ff_target(true, 1, 0));
    CHECK(!can_ff_target(true, 1, 1));
    CHECK(!can_ff_target(true, 0, kNobody));
    CHECK(ff_damage_gate(false, 0, 1) == FfGate::Block);
    CHECK(ff_damage_gate(true, 0, 1) == FfGate::Allow);
    CHECK(ff_damage_gate(false, 0, 0) == FfGate::Normal);
    CHECK(ff_damage_gate(false, 0, kNobody) == FfGate::Normal);
    CHECK(ff_combat_step(10.f, 5.0, 4.0, 4.0) == FfStep::Walk);
    CHECK(ff_combat_step(10.f, 5.0, 5.5, 4.0) == FfStep::Wait);
    CHECK(ff_combat_step(2.f, 5.0, 5.5, 4.0) == FfStep::Hit);
    CHECK(ff_combat_step(2.f, 5.0, 4.0, 5.5) == FfStep::Wait);
}

static void epic_hostile_and_ufo_stage()
{
    printf("epic hostility (BUG-1542) and Tribe UFO mirror stage (BUG-1543)\n");
    const bool fix = !g_nofix;
    // BUG-1542: domesticated pet (rel 6, dist 5 m) vs friendly wild (rel 4, dist 20 m) vs wild undiscovered (rel 0, dist 80 m)
    int t_pet = epic_candidate_tier(fix, true, false, 6);
    int t_friendly = epic_candidate_tier(fix, false, false, 4);
    int t_herd_fr = epic_candidate_tier(fix, false, true, 0);
    int t_neutral = epic_candidate_tier(fix, false, false, 3);
    int t_wild = epic_candidate_tier(fix, false, false, 0);
    int t_hostile = epic_candidate_tier(fix, false, false, 5);
    CHECK(t_wild == 0 && t_hostile == 0);
    CHECK(epic_candidate_better(t_wild, 80.f, t_pet, 5.f));       // FAILS with --nofix: pet at 5 m wins
    CHECK(epic_candidate_better(t_wild, 80.f, t_friendly, 20.f)); // FAILS with --nofix: friendly at 20 m wins
    CHECK(epic_candidate_better(t_wild, 80.f, t_herd_fr, 20.f));  // FAILS with --nofix: herd-friendly at 20 m wins
    CHECK(epic_candidate_better(t_neutral, 50.f, t_friendly, 10.f));
    CHECK(epic_candidate_better(t_wild, 90.f, t_neutral, 30.f));
    // Safe fallback when only friendly or domesticated species exist
    CHECK(epic_candidate_better(t_friendly, 40.f, t_pet, 5.f));
    CHECK(epic_candidate_tier(true, true, false, 6) == 3);
    CHECK(epic_candidate_tier(true, false, false, 4) == 2);
    CHECK(epic_candidate_tier(true, false, false, 3) == 1);
    CHECK(epic_candidate_tier(true, false, false, 2) == 0);
    // Species record update: only for wild non-friendly species (tier <= 1) not already hostile (2/5)
    CHECK(epic_should_force_species_hostile(fix, 1, 3)); // FAILS with --nofix
    CHECK(epic_should_force_species_hostile(fix, 0, 0));
    CHECK(!epic_should_force_species_hostile(true, 0, 5));
    CHECK(!epic_should_force_species_hostile(true, 0, 2));
    CHECK(!epic_should_force_species_hostile(true, 2, 4)); // never overwrite friendly/allied fallback species
    CHECK(!epic_should_force_species_hostile(true, 3, 6)); // never overwrite domesticated fallback species

    // BUG-1543: UFO mirror stage gating
    CHECK(ufo_mirror_stage(false, 0x1654C01u));
    CHECK(ufo_mirror_stage(true, 0x1654C01u));
    CHECK(ufo_mirror_stage(fix, 0x1654C02u)); // FAILS with --nofix: Tribe stage disabled
    CHECK(!ufo_mirror_stage(true, 0x1654C00u));      // Cell
    CHECK(!ufo_mirror_stage(true, 0x1654C04u));      // Civ
    CHECK(!ufo_mirror_stage(true, 0x1654C05u));      // Space
}

static void guest_social_befriend()
{
    printf("guest Tribal social befriending (BUG-1561)\n");
    const bool fix = !g_nofix;
    // ChooseInputActionID 0x2B -> 0x27 for guest or non-leader owner with selected own living members
    CHECK(choose_social_override(fix, true, false, 0x2B, true, false, true) == (fix ? 0x27 : 0x2B)); // FAILS with --nofix
    CHECK(choose_social_override(fix, true, false, 0x2B, true, true, true) == (fix ? 0x27 : 0x2B));
    CHECK(choose_social_override(fix, true, false, 0x2B, true, false, false) == (fix ? 0x27 : 0x2B)); // host gave leader away
    CHECK(choose_social_override(true, true, false, 0x2B, true, true, false) == 0x2B);                // host still owns leader
    CHECK(choose_social_override(true, true, false, 0x2B, false, false, true) == 0x2B);               // nothing selected
    CHECK(choose_social_override(true, true, true, 0x2B, true, false, true) == 0x2B);                 // Rivals untouched
    CHECK(choose_social_override(true, false, false, 0x2B, true, false, true) == 0x2B);               // inactive session
    CHECK(choose_social_override(true, true, false, 0x0A, true, false, true) == 0x0A);                // non-0x2B untouched

    // Instrument slot <-> specialized tool mapping (TribeAbilities[3..5] -> tools 4..6)
    CHECK(instrument_tool_for_slot(3) == 4);
    CHECK(instrument_tool_for_slot(4) == 5);
    CHECK(instrument_tool_for_slot(5) == 6);
    CHECK(instrument_tool_for_slot(0) == 0 && instrument_tool_for_slot(2) == 0 && instrument_tool_for_slot(6) == 0);

    // BUG-1979: selection wins over readiness regardless of the order in the snapshot.
    struct Actor {
        uint16_t id;
        uint8_t owner, tool, ready;
    };
    std::vector<uint16_t> ids;
    for (uint8_t tool : {1, 4}) {
        std::vector<Actor> actors{{1, 1, tool, 0}, {2, 1, tool, 1}, {3, 2, tool, 1}};
        auto eligible = [](uint8_t owner) { return owner == 1; };
        auto selected = [](uint16_t id) { return id == 1; };
        CHECK(ready_tool_users(actors, tool, eligible, selected, ids) && ids.empty());
        std::reverse(actors.begin(), actors.end());
        CHECK(ready_tool_users(actors, tool, eligible, selected, ids) && ids.empty());
        actors.back().ready = 1;
        CHECK(ready_tool_users(actors, tool, eligible, selected, ids) && ids == std::vector<uint16_t>{1});
        actors.back().tool = 3;
        CHECK(ready_tool_users(actors, tool, eligible, selected, ids) && ids == std::vector<uint16_t>{2});
        CHECK(!ready_tool_users(actors, 6, eligible, selected, ids) && ids.empty());
    }

    // BUG-1974: both weapons and instruments use only the requested, still valid actors.
    int first = 0, second = 0;
    auto resolve = [&](uint16_t id) -> void* {
        if (id == 2 || id == 3)
            return &first;
        return id == 4 ? &second : nullptr;
    };
    CHECK(tool_ability_targets({}, resolve).empty());
    CHECK(tool_ability_targets({1, 5}, resolve).empty()); // all gone, even though other actors are available
    CHECK(tool_ability_targets({1, 2}, resolve) == std::vector<void*>{&first});
    CHECK(tool_ability_targets({4, 1, 2, 2, 3}, resolve) == (std::vector<void*>{&second, &first}));

    // Guest instrument ability bar status during synced Tribal social session
    CHECK(tribe_social_ability_status(fix, true, true, true, true) == (fix ? 0u : 1u)); // FAILS with --nofix
    CHECK(tribe_social_ability_status(true, true, false, true, true) == 0xFu);          // waiting for village prompt
    CHECK(tribe_social_ability_status(true, true, true, false, false) == 0xEu);         // no matching instrument performer
    CHECK(tribe_social_ability_status(true, true, true, true, false) == 0xFu);          // on cooldown
    CHECK(tribe_social_ability_status(true, false, true, true, true) == 1u);            // no active session

    // BUG-1068 / BUG-1561: village goal mission actions include social performance (26)
    CHECK(guest_mission_action(15, false) && guest_mission_action(9, false));
    CHECK(guest_mission_action(26, fix) == fix); // FAILS with --nofix
    CHECK(!guest_mission_action(4, true));
}

static void bug1580_outfitter_anim_and_cons_cd()
{
    printf("outfitter baby guard, MSG_TRIBE_ANIM UDP chunking & native cons ability cooldown (BUG-1580)\n");
    const bool fix = !g_nofix;

    // 1. Outfitter return / stage re-entry BabyBorn guard
    CHECK(!allow_baby_born_call(fix, true, false, true, true));   // Guest Outfitter return (FAILS with --nofix)
    CHECK(!allow_baby_born_call(fix, true, false, false, false)); // Guest stage re-entry in Together
    CHECK(!allow_baby_born_call(fix, false, false, true, false)); // Host Outfitter return with existing members
    CHECK(!allow_baby_born_call(fix, false, false, false, true)); // Host stage re-entry in Rivals
    CHECK(allow_baby_born_call(true, true, true, true, true));    // Real hut-buy message on Guest
    CHECK(allow_baby_born_call(true, false, true, true, true));   // Real hut-buy message on Host
    CHECK(allow_baby_born_call(true, false, false, false, false));// Fresh empty tribe first entry in Together

    // 2. MSG_TRIBE_ANIM UDP packet chunking (168 idle entries = 1178 bytes from stream)
    {
        std::vector<uint8_t> big(2 + 168 * 7);
        big[0] = 10; // idle kind
        big[1] = 168;
        for (size_t i = 0; i < 168; i++)
            big[2 + i * 7] = (uint8_t)i;
        auto chunks = split_anim_payload(big.data(), big.size(), kAnimMaxPayload);
        CHECK(chunks.size() == 2);
        size_t total_entries = 0;
        for (const auto& c : chunks) {
            CHECK(c.size() <= kAnimMaxPayload);
            CHECK(c[0] == 10);
            CHECK(c.size() == 2 + (size_t)c[1] * 7);
            total_entries += c[1];
        }
        CHECK(total_entries == 168);
        CHECK(chunks[0][2] == 0 && chunks[1][2] == chunks[0][1]);
    }
    // 120 phase entries (kind 14, 10 B/entry = 1202 B) splits into <= kAnimMaxPayload chunks
    {
        std::vector<uint8_t> ph(2 + 120 * 10, 0x5A);
        ph[0] = 14;
        ph[1] = 120;
        auto chunks = split_anim_payload(ph.data(), ph.size(), kAnimMaxPayload);
        CHECK(chunks.size() == 2);
        CHECK(chunks[0].size() <= kAnimMaxPayload && chunks[1].size() <= kAnimMaxPayload);
        CHECK((size_t)chunks[0][1] + (size_t)chunks[1][1] == 120);
    }
    // Small packet stays 1 chunk untouched
    {
        uint8_t small[2 + 3 * 7] = {10, 3};
        auto chunks = split_anim_payload(small, sizeof small, kAnimMaxPayload);
        CHECK(chunks.size() == 1 && chunks[0].size() == sizeof small);
    }

    // 3. Native consequence ability cooldown check (+0xC28 vector bounds + +0xBEC/+0xBF8 bitmasks)
    CHECK(!native_ability_on_cooldown(12, 10, 0xFFFFFFFFu, 0xFFFFFFFFu, 0.0f)); // OOB index -> never false OnCooldown
    CHECK(!native_ability_on_cooldown(-1, 10, 0xFFFFFFFFu, 0xFFFFFFFFu, 0.0f));
    CHECK(!native_ability_on_cooldown(5, 10, 0u, 0u, 0.0f)); // stale 0.0f with neither playing nor recharging bit!
    CHECK(native_ability_on_cooldown(5, 10, 0u, (1u << 5), 0.25f));  // actively recharging
    CHECK(native_ability_on_cooldown(5, 10, (1u << 5), 0u, 0.0f));   // actively playing
    CHECK(!native_ability_on_cooldown(5, 10, 0u, (1u << 5), 1.0f));  // finished recharge
    CHECK(!native_ability_on_cooldown(5, 10, 0u, (1u << 4), 0.0f));  // different ability recharging

    CHECK(consequence_guard_cooldown(60.0f) == 60.0);
    CHECK(consequence_guard_cooldown(999.0f) == 300.0);
    CHECK(consequence_guard_cooldown(0.0f) == ConsCooldowns::kMinGuardSec);
}

// BUG-1642 / BUG-1643 / BUG-1660 / BUG-1662 / BUG-1674 / BUG-1677 / BUG-1683
static void v087_tribe_wave1_logic()
{
    using namespace tribe_logic;

    // BUG-1674: ConsCooldowns::clear_player clears only the leaving player and preserves others; remaining() tracks seconds.
    ConsCooldowns cd;
    cd.mark_used(1, kConsAbilityTraps, 100.0, 45.0);
    cd.mark_used(2, kConsAbilityFireworks, 100.0, 60.0);
    CHECK(cd.on_cooldown(1, kConsAbilityTraps, 120.0));
    CHECK(std::fabs(cd.remaining(1, kConsAbilityTraps, 120.0) - 25.0) < 1e-6);
    CHECK(cd.remaining(1, kConsAbilityTraps, 150.0) == 0.0);
    cd.clear_player(1);
    CHECK(!cd.on_cooldown(1, kConsAbilityTraps, 120.0));
    CHECK(cd.remaining(1, kConsAbilityTraps, 120.0) == 0.0);
    CHECK(cd.on_cooldown(2, kConsAbilityFireworks, 120.0)); // player 2 untouched

    // BUG-1642 / BUG-1660 / BUG-1662: tool kind, tool move bounds, and pen egg food sanitization.
    CHECK(!valid_tribe_tool_kind(0));
    CHECK(valid_tribe_tool_kind(1));
    CHECK(valid_tribe_tool_kind(9));
    CHECK(!valid_tribe_tool_kind(10));
    CHECK(valid_tool_move_pos(0.f, 0.f, 0.f, 50.f, 50.f, 0.f));
    CHECK(!valid_tool_move_pos(0.f, 0.f, 0.f, 200.f, 0.f, 0.f));
    CHECK(!valid_tool_move_pos(0.f, 0.f, 0.f, NAN, 0.f, 0.f));
    CHECK(sanitize_pen_egg_food(-5.0f) == 0.0f);
    CHECK(sanitize_pen_egg_food(NAN) == 0.0f);
    CHECK(sanitize_pen_egg_food(25.0f) == 25.0f);
    CHECK(sanitize_pen_egg_food(5000.0f) == 1000.0f);

    // BUG-1683: combat weapon slots 0..2 -> tools 1..3, instrument slots 3..5 -> tools 4..6, weapon ability bar status.
    for (uint32_t s = 0; s <= 5; s++)
        CHECK(tribe_tool_for_ability_slot(s) == (int)(s + 1));
    CHECK(tribe_tool_for_ability_slot(6) == 0);
    CHECK(weapon_tool_for_slot(0) == 1);
    CHECK(weapon_tool_for_slot(1) == 2);
    CHECK(weapon_tool_for_slot(2) == 3);
    CHECK(weapon_tool_for_slot(3) == 0);
    CHECK(tribe_weapon_ability_status(false, true, true) == 1u);
    CHECK(tribe_weapon_ability_status(true, false, false) == 0xEu);
    CHECK(tribe_weapon_ability_status(true, true, false) == 0xFu);
    CHECK(tribe_weapon_ability_status(true, true, true) == 0u);

    // BUG-1677 / BUG-1660 / BUG-1643: Rivals citizen BT spoof matrix (never during knockout 0x05CA7FA7).
    CHECK(!should_spoof_rivals_citizen_bt(22, 0x05CA7FA7u));
    CHECK(!should_spoof_rivals_citizen_bt(9, 0x05CA7FA7u));
    CHECK(should_spoof_rivals_citizen_bt(22, 0u));           // consequence ability
    CHECK(should_spoof_rivals_citizen_bt(9, 0u));            // BT_GiftFood
    CHECK(should_spoof_rivals_citizen_bt(15, 0u));           // BT_AttackStructure
    CHECK(should_spoof_rivals_citizen_bt(7, 0u));            // BT_Combat
    CHECK(should_spoof_rivals_citizen_bt(27, 0u));           // BT_Harvest egg theft
    CHECK(should_spoof_rivals_citizen_bt(-1, 0x05218BB3u));  // BT_Combat node active
    CHECK(should_spoof_rivals_citizen_bt(-1, 0x0462855Eu));  // BT_GiftFood node active
    CHECK(!should_spoof_rivals_citizen_bt(4, 0u));           // ordinary walk does not spoof

    // BUG-1677: Realign hut 0->1 fell and 1->0 revert (Host save reload).
    CHECK(decide_hut_realign(false, true, false, false, true) == HutRealignAction::None);
    CHECK(decide_hut_realign(true, true, false, false, true) == HutRealignAction::Fell);
    CHECK(decide_hut_realign(true, true, false, true, true) == HutRealignAction::None); // player hut kept up
    CHECK(decide_hut_realign(true, false, true, false, true) == HutRealignAction::RevertUp);
    CHECK(decide_hut_realign(true, false, true, true, true) == HutRealignAction::RevertUp);
    CHECK(decide_hut_realign(true, true, true, false, true) == HutRealignAction::None);
    CHECK(decide_hut_realign(true, false, false, false, true) == HutRealignAction::None);

    // BUG-1702: Non-finite wire coordinates / egg food are rejected safely
    CHECK(!valid_tool_move_pos(INFINITY, 0.f, 0.f, 0.f, 0.f, 0.f));
    CHECK(!valid_tool_move_pos(0.f, 0.f, 0.f, 0.f, -INFINITY, 0.f));
    CHECK(sanitize_pen_egg_food(INFINITY) == 0.0f);
    CHECK(sanitize_pen_egg_food(-INFINITY) == 0.0f);
}

static void bug1716_to_1721_tribe_audit_fixes()
{
    printf("BUG-1716..1721: Flying Fish tangent ring, Beastmaster cap, Trap n=0 sync, Domesticate, Chief rescue, Rotate pace\n");

    // BUG-1716 (TRIBE-09): Flying Fish offsets lie in planet surface tangent plane at exact radius, never raw world XY
    const FishPos3 centers[] = {{500.f, 0.f, 0.f}, {0.f, 0.f, 500.f}, {300.f, 400.f, 0.f}, {200.f, -300.f, 350.f}};
    for (const auto& c : centers) {
        auto ring = flying_fish_ring_positions(c.x, c.y, c.z, 2.5f);
        CHECK(ring.size() == 4);
        float clen = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z);
        float nx = c.x / clen, ny = c.y / clen, nz = c.z / clen;
        for (size_t i = 0; i < ring.size(); i++) {
            float dx = ring[i].x - c.x, dy = ring[i].y - c.y, dz = ring[i].z - c.z;
            float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            float radial_dot = std::fabs(dx * nx + dy * ny + dz * nz);
            CHECK(std::fabs(dist - 2.5f) < 1e-3f);
            CHECK(radial_dot < 1e-3f);
        }
    }

    // BUG-1716 (TRIBE-02): Beastmaster 4-animal cap per player
    CHECK(beastmaster_cap_room(0) == 4);
    CHECK(beastmaster_cap_room(2) == 2);
    CHECK(beastmaster_cap_room(4) == 0);
    CHECK(beastmaster_cap_room(7) == 0);

    // BUG-1716 (TRIBE-05): Trap sync transitions send n=0 reliably once to clear final ghost traps on Guests
    bool had_any = false;
    auto t0 = decide_trap_sync(0, had_any);
    CHECK(!t0.send && !had_any);
    auto t1 = decide_trap_sync(3, had_any);
    CHECK(t1.send && !t1.reliable && had_any);
    auto t2 = decide_trap_sync(0, had_any);
    CHECK(t2.send && t2.reliable && !had_any); // final despawn sent reliably once
    auto t3 = decide_trap_sync(0, had_any);
    CHECK(!t3.send && !had_any);

    // BUG-1718 & BUG-1777 (TRIBE-07) & BUG-2028: Action 25 DomesticateAnimal preconditions
    CHECK(!can_domesticate_target(1, false, 4, 15.f));          // BUG-2028: Friendly (4) rewrites to FeedWild, not DomesticateNow
    CHECK(can_domesticate_target(2, false, 6, 80.f));
    CHECK(!can_domesticate_target(0, false, 6, 5.f));           // no valid owned live citizens
    CHECK(!can_domesticate_target(1, true, 6, 5.f));            // Epic creature rejected
    CHECK(!can_domesticate_target(1, false, 3, 5.f));           // non-friendly species rejected
    CHECK(!can_domesticate_target(1, false, 5, 5.f));           // BUG-1777 (TRIBE-07): 5 = Hostile rejected!
    CHECK(!can_domesticate_target(1, false, 0, 5.f));           // neutral/hostile rejected
    CHECK(!can_domesticate_target(1, false, 6, 85.f));          // out of order range
    CHECK(!can_domesticate_target(1, false, 6, NAN));           // NaN distance rejected
    CHECK(!can_domesticate_target(1, false, 6, INFINITY));      // Inf distance rejected
    CHECK(decide_domesticate_order(1, false, 4, 20.f) == DomesticateAction::FeedWild);       // BUG-2028: Friendly -> Action 20 FeedWild
    CHECK(decide_domesticate_order(1, false, 6, 20.f) == DomesticateAction::DomesticateNow); // Allied <= 80m -> DomesticateNow
    CHECK(decide_domesticate_order(1, false, 6, 120.f) == DomesticateAction::WalkOnly);      // Allied > 80m -> WalkOnly
    CHECK(decide_domesticate_order(1, false, 5, 10.f) == DomesticateAction::Reject);         // Hostile rejected
    CHECK(decide_domesticate_order(1, true, 6, 10.f) == DomesticateAction::Reject);          // Epic rejected
    CHECK(decide_domesticate_order(0, false, 6, 10.f) == DomesticateAction::Reject);         // no live citizens rejected

    // BUG-1719 (TRIBE-10): Together chief rescue requires live partner with positive HP within 15 m
    CHECK(can_rescue_chief(1, 0, false, 50.f, 10.f));
    CHECK(!can_rescue_chief(1, 0, true, 50.f, 5.f));            // dead member cannot rescue
    CHECK(!can_rescue_chief(1, 0, false, 0.f, 5.f));            // 0 HP KO member cannot rescue
    CHECK(!can_rescue_chief(1, 0, false, NAN, 5.f));            // NaN HP cannot rescue
    CHECK(!can_rescue_chief(0, 0, false, 50.f, 5.f));           // same owner cannot rescue
    CHECK(!can_rescue_chief(kNobody, 0, false, 50.f, 5.f));     // NPC cannot rescue
    CHECK(!can_rescue_chief(1, 0, false, 50.f, 15.f));          // >= 15 m too far

    // BUG-1720 (TRIBE-11): Rotate pose throttling and epsilon gate
    CHECK(!should_send_rotate_pose(10.05, 10.00, 1.0f, 0.5f));  // < 100 ms since last send
    CHECK(!should_send_rotate_pose(10.20, 10.00, 0.01f, 0.9999f)); // below both pos & rot epsilons
    CHECK(should_send_rotate_pose(10.12, 10.00, 0.10f, 1.0f));  // pos moved enough
    CHECK(should_send_rotate_pose(10.12, 10.00, 0.0f, 0.99f));  // rot changed enough
    CHECK(!should_send_rotate_pose(10.50, 10.00, NAN, 0.5f));   // NaN rejected
}

static void bug1775_to_1779_tribe_wave1b_fixes()
{
    printf("tribe: BUG-1775..1779 wave 1B fixes\n");
    // BUG-1775 (TRIBE-02) & BUG-2029: Temporary tribe+0x11C leadership guard against OOB cooldown vector,
    // preferring unarmed when allow_armed=false and allowing armed fallback when allow_armed=true (with 0xB staff swap).
    CHECK(!can_temp_lead_for_consequence(1, 5, 12, false)); // weapon tool 1..3 rejected in unarmed-preferred pass
    CHECK(!can_temp_lead_for_consequence(6, 5, 12, false)); // instrument tool 4..6 rejected in unarmed-preferred pass
    CHECK(can_temp_lead_for_consequence(1, 5, 12, true));   // BUG-2029: armed fallback allowed via temporary 0xB swap
    CHECK(can_temp_lead_for_consequence(6, 5, 12, true));   // BUG-2029: instrument fallback allowed via temporary 0xB swap
    CHECK(!can_temp_lead_for_consequence(0, 12, 12));       // OOB cooldown index forbidden
    CHECK(!can_temp_lead_for_consequence(0, -1, 12));       // invalid index forbidden
    CHECK(can_temp_lead_for_consequence(0, 11, 12));        // unequipped with valid cooldown slot allowed
    CHECK(can_temp_lead_for_consequence(9, 11, 12));        // healing rod (9) allowed if slot in bounds
    CHECK(can_temp_lead_for_consequence(0xB, 11, 12));      // chieftain staff (0xB) allowed if slot in bounds

    // BUG-1776 (TRIBE-04): mark_conquered clears rivals' Allied/non-Neutral entries (online + offline)
    {
        tribe_rivals::NpcRelations rels;
        rels.set(0, 0x101u, tribe_rivals::NpcRel::Allied);
        rels.set(1, 0x101u, tribe_rivals::NpcRel::Allied);
        rels.set(2, 0x101u, tribe_rivals::NpcRel::Friendly);
        rels.stash_player(2, "guest2");
        rels.mark_conquered(0, 0x101u);
        CHECK(rels.get(0, 0x101u) == tribe_rivals::NpcRel::Conquered);
        CHECK(rels.get(1, 0x101u) == tribe_rivals::NpcRel::Neutral);
        rels.restore_player(2, "guest2");
        CHECK(rels.get(2, 0x101u) == tribe_rivals::NpcRel::Neutral);
        bool present[rivals::kMaxPlayers] = {true, true, true, false};
        auto ev = tribe_rivals::evaluate_stage_end({0x101u, 0x102u, 0x103u}, present, rels);
        CHECK(ev.subjugated[0] == 1 && ev.conquered[0] == 1);
        CHECK(ev.subjugated[1] == 0 && ev.allied[1] == 0);
        CHECK(ev.free_npc == 2);
    }

    // BUG-1776 (TRIBE-06): Negative NPC relationship drops sync cleanly
    using tribe_rivals::NpcRel;
    using tribe_rivals::should_sync_npc_rel_level;
    CHECK(should_sync_npc_rel_level(NpcRel::Neutral, NpcRel::Annoyed, false, false));
    CHECK(should_sync_npc_rel_level(NpcRel::Neutral, NpcRel::Hostile, false, false));
    CHECK(should_sync_npc_rel_level(NpcRel::Allied, NpcRel::Friendly, false, false));
    CHECK(should_sync_npc_rel_level(NpcRel::Neutral, NpcRel::Allied, false, false));
    CHECK(should_sync_npc_rel_level(NpcRel::Hostile, NpcRel::Neutral, false, true)); // direct ApplyRel
    CHECK(!should_sync_npc_rel_level(NpcRel::Neutral, NpcRel::Hostile, true, true)); // conquered tribe ignored
    CHECK(!should_sync_npc_rel_level(NpcRel::Conquered, NpcRel::Hostile, false, true)); // Conquered never overwritten

    // BUG-1777 (TRIBE-08) + Pass 2 #302 P1 #30: Stock Spore tool buy costs and 75% retail sell refunds
    for (int k = 1; k <= 6; k++) {
        CHECK(tribe_rivals::tool_buy_cost(k, false) == 25);
        CHECK(tribe_rivals::tool_sell_refund(k) == 18); // (25 - 0) * 0.75 = 18
        CHECK(tribe_rivals::tool_buy_cost(k, true) == 0);
    }
    for (int k = 7; k <= 9; k++) {
        CHECK(tribe_rivals::tool_buy_cost(k, false) == 20);
        CHECK(tribe_rivals::tool_sell_refund(k) == 15); // (20 - 0) * 0.75 = 15
        CHECK(tribe_rivals::tool_buy_cost(k, true) == 0);
    }
    CHECK(tribe_rivals::tool_buy_cost(10, false) == 0);
    CHECK(tribe_rivals::tool_sell_refund(10) == 0);
    CHECK(!strcmp(tribe_rivals::tribe_tool_name(1), "Flaming Torches"));
    CHECK(!strcmp(tribe_rivals::tribe_tool_name(2), "Stone Axes"));
    CHECK(!strcmp(tribe_rivals::tribe_tool_name(3), "Throwing Spears"));
    CHECK(!strcmp(tribe_rivals::tribe_tool_name(4), "Wooden Horns"));
    CHECK(!strcmp(tribe_rivals::tribe_tool_name(5), "Maracas"));
    CHECK(!strcmp(tribe_rivals::tribe_tool_name(6), "Didgeridoos"));
    CHECK(!strcmp(tribe_rivals::tribe_tool_name(7), "Gathering Canes"));
    CHECK(!strcmp(tribe_rivals::tribe_tool_name(8), "Fishing Spears"));
    CHECK(!strcmp(tribe_rivals::tribe_tool_name(9), "Healing Rods"));

    // BUG-1778 (TRIBE-14): kCmdMoveTool final Drop bypasses 50ms intermediate Rotate throttle
    CHECK(!allow_move_tool_rx(10.02, 10.00, false)); // Rotate within 50ms throttled
    CHECK(allow_move_tool_rx(10.06, 10.00, false));  // Rotate after 50ms allowed
    CHECK(allow_move_tool_rx(10.01, 10.00, true));   // Final Drop bypasses 50ms throttle

    // BUG-1779 (VIS-12): Tribe own_species bake gate with timeout fallback
    CHECK(!species_bake_ready(0, 0.0));
    CHECK(!species_bake_ready(0, 9.9));
    CHECK(species_bake_ready(0, 10.0));  // timeout fallback
    CHECK(species_bake_ready(1, 0.0));   // baked
    CHECK(species_bake_ready(-1, 0.0));  // no bake manager

    // BUG-1779 (VIS-17 / TRIBE-19): Rivals Guest fire-pit party audio filtering
    CHECK(allow_rivals_party_audio(1, 1, false));  // own village allowed
    CHECK(allow_rivals_party_audio(1, 0, true));   // allied rival allowed
    CHECK(!allow_rivals_party_audio(1, 0, false)); // unallied rival filtered
    CHECK(!allow_rivals_party_audio(1, 2, false)); // neutral/war rival filtered
    CHECK(!allow_rivals_party_audio(1, 0xFE, true)); // NPC filtered
}

static void bug1810_tribe_together_design()
{
    printf("tribe: BUG-1810 Together design (GD-11, GD-13, GD-30, GD-31, GD-34, GD-56)\n");

    // GD-11: Healer food bonus requires >= 25% max HP healed, excludes FF taint, 35s patient CD, +20 food / 60s cap
    {
        HealerFoodLimiter hl;
        // Micro-chip heal (90 -> 100 on 100 max HP = 10% < 25%): 0 food
        CHECK(hl.on_cross_player_heal_tick(10, 90.f, 100.f, 100.f, 100.0) == 0);
        // Multi-tick heal totaling 50% max HP (50 -> 70 -> 90 -> 100): +5 food on completion
        CHECK(hl.on_cross_player_heal_tick(10, 50.f, 70.f, 100.f, 105.0) == 0);
        CHECK(hl.on_cross_player_heal_tick(10, 70.f, 90.f, 100.f, 106.0) == 0);
        CHECK(hl.on_cross_player_heal_tick(10, 90.f, 100.f, 100.f, 107.0) == 5);
        // Same patient within 35s cooldown: 0 food even on 50% heal
        CHECK(hl.on_cross_player_heal_tick(10, 50.f, 100.f, 100.f, 130.0) == 0);
        // After 35s cooldown: pays +5 food again
        CHECK(hl.on_cross_player_heal_tick(10, 50.f, 100.f, 100.f, 143.0) == 5);
        // Friendly Fire tainted patient: 0 food for 60s
        hl.note_ff_damage(11, 145.0);
        CHECK(hl.on_cross_player_heal_tick(11, 40.f, 100.f, 100.f, 150.0) == 0);
        // Party-wide +20 food / 60s cap (already earned 10 at t=107 and t=143; 2 more distinct patients -> 20 total)
        CHECK(hl.on_cross_player_heal_tick(12, 40.f, 100.f, 100.f, 151.0) == 5);
        CHECK(hl.on_cross_player_heal_tick(13, 40.f, 100.f, 100.f, 152.0) == 5);
        // 5th distinct patient within rolling 60s window hits +20 cap -> 0 food
        CHECK(hl.on_cross_player_heal_tick(14, 40.f, 100.f, 100.f, 153.0) == 0);
        // Once t=107 expires (>= 167s), room opens for +5 again
        CHECK(hl.on_cross_player_heal_tick(14, 40.f, 100.f, 100.f, 168.0) == 5);
        // FF taint cleared after 60s (>= 205s)
        CHECK(hl.on_cross_player_heal_tick(11, 40.f, 100.f, 100.f, 210.0) == 5);
    }

    // GD-13: Persistent key cooldown survives player leave/rejoin & Together party-scaled shared cooldown
    {
        ConsCooldowns cd;
        cd.mark_used_key("guest_alice", kConsAbilityFireBombs, 100.0, 60.0);
        cd.clear_player(1); // disconnecting slot 1 must NOT wipe persistent key cooldown
        CHECK(cd.on_cooldown_key("guest_alice", kConsAbilityFireBombs, 120.0));
        CHECK(std::fabs(cd.remaining_key("guest_alice", kConsAbilityFireBombs, 120.0) - 40.0) < 1e-6);
        CHECK(!cd.on_cooldown_key("guest_bob", kConsAbilityFireBombs, 120.0));
        CHECK(!cd.on_cooldown_key("guest_alice", kConsAbilityFireBombs, 161.0));

        CHECK(std::fabs(together_shared_cd_factor(2) - 1.0) < 1e-6);
        CHECK(std::fabs(together_shared_cd_factor(3) - 0.85) < 1e-6);
        CHECK(std::fabs(together_shared_cd_factor(4) - 0.75) < 1e-6);
        cd.mark_shared_used(kConsAbilityFlyingFish, 200.0, 60.0 * together_shared_cd_factor(4));
        CHECK(cd.shared_on_cooldown(kConsAbilityFlyingFish, 240.0));
        CHECK(!cd.shared_on_cooldown(kConsAbilityFlyingFish, 246.0));
        cd.clear(); // session/world reset clears everything
        CHECK(!cd.on_cooldown_key("guest_alice", kConsAbilityFireBombs, 110.0));
        CHECK(!cd.shared_on_cooldown(kConsAbilityFlyingFish, 210.0));
    }

    // GD-30: Duet multiplier (+35% ONLY on real positive progress, never passive auto-fill)
    {
        auto idle = step_duet_progress(0.0f, 0.0f, true);
        CHECK(!idle.boosted && idle.bonus_added == 0.0f && idle.new_progress == 0.0f);
        auto first = step_duet_progress(0.40f, 0.40f, false);
        CHECK(!first.boosted && first.new_progress == 0.40f);
        auto drop = step_duet_progress(0.10f, 0.40f, true);
        CHECK(!drop.boosted && drop.new_progress == 0.10f);
        auto real_note = step_duet_progress(0.30f, 0.20f, true);
        CHECK(real_note.boosted && std::fabs(real_note.bonus_added - 0.035f) < 1e-4f);
        CHECK(std::fabs(real_note.new_progress - 0.335f) < 1e-4f);
        // Large jump capped at kDuetMaxBonusPerTick (0.12) and kDuetCapProgress (0.97)
        auto big = step_duet_progress(0.60f, 0.00f, true);
        CHECK(big.boosted && std::fabs(big.bonus_added - kDuetMaxBonusPerTick) < 1e-4f);
        auto cap = step_duet_progress(0.95f, 0.80f, true);
        CHECK(cap.boosted && std::fabs(cap.new_progress - kDuetCapProgress) < 1e-4f);
    }

    // GD-31: Chief rescue explicit heal when hp < 30% max, 1.5s invuln, owner CD, and gift guard
    {
        // High HP lethal hit: reduce dmg to leave 30% max HP
        auto r1 = decide_chief_rescue(false, 100.f, 100.f, 120.f, 100.0, -1e9, true);
        CHECK(r1.triggered && !r1.block_hit && std::fabs(r1.new_dmg - 70.f) < 1e-4f && r1.set_hp == 0.f);
        // Low HP (< 30% max) lethal hit: explicitly heal up to 30% max HP & block lethal blow
        auto r2 = decide_chief_rescue(false, 10.f, 100.f, 15.f, 100.0, -1e9, true);
        CHECK(r2.triggered && r2.block_hit && r2.new_dmg == 0.f && std::fabs(r2.set_hp - 30.f) < 1e-4f);
        // During 1.5s post-rescue invulnerability: block follow-up hit
        auto r3 = decide_chief_rescue(true, 30.f, 100.f, 50.f, 101.0, 100.0, true);
        CHECK(!r3.triggered && r3.block_hit && r3.new_dmg == 0.f);
        // Owner CD active within 60s: cannot rescue again even on a swapped chief
        auto r4 = decide_chief_rescue(false, 100.f, 100.f, 120.f, 140.0, 100.0, true);
        CHECK(!r4.triggered && !r4.block_hit && r4.new_dmg == 120.f);
        // After 60s CD: rescues again
        auto r5 = decide_chief_rescue(false, 100.f, 100.f, 120.f, 161.0, 100.0, true);
        CHECK(r5.triggered);

        // Gift guard: blocks recently damaged (< 15s) members or chiefs on active owner rescue CD
        CHECK(!can_give_member(false, 100.0, 90.0, -1e9)); // damaged 10s ago
        CHECK(can_give_member(false, 100.0, 84.0, -1e9));  // damaged 16s ago -> ok
        CHECK(!can_give_member(true, 120.0, -1e9, 100.0)); // chief on owner rescue CD
        CHECK(can_give_member(false, 120.0, -1e9, 100.0)); // healthy non-chief while owner rescue CD active -> ok
        CHECK(can_give_member(true, 165.0, -1e9, 100.0));  // healthy chief after rescue CD expired -> ok
    }

    // GD-34: Co-op Epic real damage thresholds and 1.25x party_difficulty cap
    {
        std::map<uint8_t, float> empty;
        CHECK(epic_reward_food(empty, 1000.f, true) == 0);          // NPC kill -> 0 food
        CHECK(epic_reward_food({{0, 500.f}}, 1000.f, false) == 0);  // despawn/save-strip -> 0 food
        CHECK(epic_reward_food({{0, 150.f}}, 1000.f, true) == 0);   // < 20% total -> 0 food
        CHECK(epic_reward_food({{0, 200.f}}, 1000.f, true) == 30);  // >= 20% solo -> +30 food
        CHECK(epic_reward_food({{0, 800.f}, {1, 50.f}}, 1000.f, true) == 30);  // P1 < 10% -> +30, not +80
        CHECK(epic_reward_food({{0, 100.f}, {1, 100.f}}, 1000.f, true) == 80); // 2 players >= 10%, total >= 20% -> +80
        CHECK(epic_reward_food({{0, 600.f}, {1, 400.f}}, 1000.f, true) == 80);
        // 200% party_difficulty amplification capped at 1.25x on epic hits only
        CHECK(std::fabs(cap_epic_party_damage(30.f, 60.f, true) - 37.5f) < 1e-4f);
        CHECK(std::fabs(cap_epic_party_damage(30.f, 30.f, true) - 30.f) < 1e-4f);
        CHECK(std::fabs(cap_epic_party_damage(30.f, 60.f, false) - 60.f) < 1e-4f);
    }

    // GD-56: Pop cap quota reservation & tool shack ownership
    {
        std::vector<uint8_t> p2 = {0, 1};
        // 2p cap 6 -> quota 3 each
        CHECK(allow_together_baby_quota(0, {{0, 2}, {1, 1}}, p2, 3, 6));  // below own quota -> ok
        CHECK(!allow_together_baby_quota(0, {{0, 3}, {1, 1}}, p2, 4, 6)); // 2 free slots reserved for P1
        CHECK(allow_together_baby_quota(1, {{0, 3}, {1, 1}}, p2, 4, 6));  // P1 below quota -> ok
        // 2p cap 9 -> quota 4 each + 1 flex slot
        CHECK(allow_together_baby_quota(0, {{0, 4}, {1, 3}}, p2, 7, 9));  // 2 free > 1 reserved -> ok
        CHECK(!allow_together_baby_quota(0, {{0, 5}, {1, 3}}, p2, 8, 9)); // 1 free == 1 reserved -> blocked
        CHECK(allow_together_baby_quota(1, {{0, 5}, {1, 3}}, p2, 8, 9));  // P1 below quota -> ok
        // 4p cap 12 -> quota 3 each
        std::vector<uint8_t> p4 = {0, 1, 2, 3};
        CHECK(!allow_together_baby_quota(0, {{0, 3}, {1, 3}, {2, 3}, {3, 0}}, p4, 9, 12));
        CHECK(allow_together_baby_quota(3, {{0, 3}, {1, 3}, {2, 3}, {3, 0}}, p4, 9, 12));

        // Tool shack ownership
        CHECK(can_modify_together_tool_shack(0, "host", 1, "guest1", true));  // Host always allowed
        CHECK(can_modify_together_tool_shack(1, "guest1", 1, "guest1", true)); // Owner Guest allowed
        CHECK(!can_modify_together_tool_shack(1, "guest1", 0, "host", true)); // Guest cannot touch Host shack
        CHECK(!can_modify_together_tool_shack(2, "guest2", 1, "guest1", true)); // Guest 2 cannot touch Guest 1 shack
        CHECK(can_modify_together_tool_shack(2, "guest2", 1, "guest1", false)); // Departed owner shack unlocked
    }
}

static void bug1854_to_1858_wave1c_tribe_fixes()
{
    using namespace tribe_logic;

    // BUG-1854: new_owner lowest-living-count assignment (preferring 0-member players, round-robin tie-break)
    {
        std::vector<uint8_t> p2 = {0, 1};
        uint32_t turn = 0;
        std::map<uint8_t, size_t> counts = {{0, 2}, {1, 0}};
        // Even with turn=0 (which would pick 0 under round-robin), player 1 has 0 living members and gets the new unit
        CHECK(new_owner(true, -1, p2, turn, -1, false, &counts) == 1);
        counts[1]++;
        CHECK(new_owner(true, -1, p2, turn, -1, false, &counts) == 1); // 1 < 2 -> still goes to player 1
        counts[1]++;
        // Tied at 2 vs 2: round-robin tie-break uses `turn` (currently 2 -> index 0 -> player 0, then player 1)
        CHECK(new_owner(true, -1, p2, turn, -1, false, &counts) == 0);
        CHECK(new_owner(true, -1, p2, turn, -1, false, &counts) == 1);
        // Bought baby overrides living_counts; claim overrides living_counts
        CHECK(new_owner(true, 0, p2, turn, -1, false, &counts) == 0);
        CHECK(new_owner(true, -1, p2, turn, 1, true, &counts) == 1);
        CHECK(new_owner(false, -1, p2, turn, -1, false, &counts) == kNobody);
    }

    // BUG-1854: rebalance_zero_member_players transfers 1 non-leader from richest >= 2 player to 0-member player
    {
        std::vector<uint8_t> p2 = {0, 1};
        std::map<uint8_t, std::vector<int>> by;
        by[0] = {10, 11, 12}; // 10 is leader (fixed)
        by[1] = {};
        auto moves = rebalance_zero_member_players(
            by, p2, [](int m) { return m != 11; }, [](int m) { return m == 10; });
        CHECK(moves.size() == 1);
        CHECK(moves[0].first == 12 && moves[0].second == 1); // plain non-leader moved first
        CHECK(by[0].size() == 2 && by[1].size() == 1);
        // No transfer if donor has only 1 living member (or only fixed leader)
        std::map<uint8_t, std::vector<int>> single;
        single[0] = {10};
        single[1] = {};
        CHECK(rebalance_zero_member_players(single, p2, [](int) { return true; }, [](int m) { return m == 10; }).empty());
    }

    // BUG-1854 / BUG-1864: Shared Chieftain fallback (any player-owned survivor) & autosave_crisis_reason
    {
        CHECK(allow_shared_chieftain(false, 1, 2, 0, 0));       // 1 living < 2 players, guest owns 0 -> share owner 0
        CHECK(allow_shared_chieftain(false, 1, 2, 0, 1));       // BUG-1864: Host owns 0, sole survivor is Guest-owned
        CHECK(allow_shared_chieftain(false, 2, 3, 0, 2));       // 3p: 2 living < 3, player with 0 shares owner 2
        CHECK(!allow_shared_chieftain(false, 1, 2, 0, kNobody)); // unowned / NPC never shared
        CHECK(!allow_shared_chieftain(false, 1, 2, 0, 0xFF));   // invalid owner never shared
        CHECK(!allow_shared_chieftain(true, 1, 2, 0, 0));       // never in Tribe Rivals
        CHECK(!allow_shared_chieftain(false, 2, 2, 0, 0));      // total_living >= players -> rebalance handles it
        CHECK(!allow_shared_chieftain(false, 1, 2, 1, 0));      // player already owns a living member

        CHECK(autosave_crisis_reason(true, false, false, 100.f, 100.f, 6, 2, 50.f) != nullptr);
        CHECK(autosave_crisis_reason(false, true, false, 100.f, 100.f, 6, 2, 50.f) != nullptr);
        CHECK(autosave_crisis_reason(false, false, true, 100.f, 100.f, 6, 2, 50.f) != nullptr);
        CHECK(autosave_crisis_reason(false, false, false, 39.f, 100.f, 6, 2, 50.f) != nullptr);
        CHECK(autosave_crisis_reason(false, false, false, 100.f, 100.f, 2, 2, 9.f) != nullptr);
        CHECK(autosave_crisis_reason(false, false, false, 40.f, 100.f, 2, 2, 10.f) == nullptr);
        CHECK(autosave_crisis_reason(false, false, false, 100.f, 100.f, 5, 2, 5.f) == nullptr);
    }

    // BUG-1855: combat anim starts and whitelisted Tribal UI event alerts
    {
        CHECK(is_combat_anim_start(1, 0x12345678u));
        CHECK(is_combat_anim_start(2, 0x12345678u));
        CHECK(is_combat_anim_start(0, 0x02C39370u));
        CHECK(!is_combat_anim_start(0, 0x02C39200u));

        CHECK(is_relayed_tribe_event(kTribeEventGroup, 0x166B09F6u));
        CHECK(is_relayed_tribe_event(kTribeEventGroup, 0xB87901DEu));
        CHECK(is_relayed_tribe_event(kTribeEventGroup, 0xA52DEB66u));
        // BUG-1864: Timeline IDs (0xAF9432AB, 0x7C5B1068) and locally-fired relationship alerts (0x507C1213..17)
        // must NOT be relayed to Guests.
        CHECK(!is_relayed_tribe_event(kTribeEventGroup, 0xAF9432ABu));
        CHECK(!is_relayed_tribe_event(kTribeEventGroup, 0x7C5B1068u));
        CHECK(!is_relayed_tribe_event(kTribeEventGroup, 0x507C1213u));
        CHECK(!is_relayed_tribe_event(kTribeEventGroup, 0x507C1214u));
        CHECK(!is_relayed_tribe_event(kTribeEventGroup, 0x507C1215u));
        CHECK(!is_relayed_tribe_event(kTribeEventGroup, 0x507C1216u));
        CHECK(!is_relayed_tribe_event(kTribeEventGroup, 0x507C1217u));
        CHECK(!is_relayed_tribe_event(0x11111111u, 0x166B09F6u));
        CHECK(!is_relayed_tribe_event(kTribeEventGroup, 0xDEADBEEFu));
    }

    // BUG-1856: age-filtered pick_bind, mirror_sync_hp ratio & mismatch guard, guest_mission_action(7)
    {
        std::vector<Candidate> cs = {
            {0.f, 0.f, 0.f, false, 1}, // closer adult
            {3.f, 0.f, 0.f, false, 0}, // farther baby
        };
        CHECK(pick_bind(cs, 0.f, 0.f, 0.f, kBindMax, 0) == 1); // baby prefers baby over closer adult
        CHECK(pick_bind(cs, 3.f, 0.f, 0.f, kBindMax, 1) == 0); // adult prefers adult over closer baby
        // Host baby must never bind to an adult-only pool (returns -1 to respawn as baby)
        std::vector<Candidate> adults_only = {{0.f, 0.f, 0.f, false, 1}};
        CHECK(pick_bind(adults_only, 0.f, 0.f, 0.f, kBindMax, 0) == -1);
        // Host adult may fall back to a local baby (which immediately calls GrowUp)
        std::vector<Candidate> babies_only = {{0.f, 0.f, 0.f, false, 0}};
        CHECK(pick_bind(babies_only, 0.f, 0.f, 0.f, kBindMax, 1) == 0);

        // Ratio HP sync & never putting baby 58 HP onto an adult
        CHECK(mirror_sync_hp(58.f, 58.f, 150.f, 0, 1) < 0.f); // age mismatch -> do not overwrite!
        CHECK(mirror_sync_hp(150.f, 150.f, 58.f, 1, 0) < 0.f);
        CHECK(std::fabs(mirror_sync_hp(75.f, 150.f, 200.f, 1, 1) - 100.f) < 1e-4f);
        CHECK(std::fabs(mirror_sync_hp(58.f, 58.f, 58.f, 0, 0) - 58.f) < 1e-4f);
        CHECK(std::fabs(mirror_sync_hp(100.f, 0.f, 150.f, 1, 1) - 100.f) < 1e-4f); // fallback without host_max_hp

        // Attack Citizen (action == 7) counts as guest mission action
        CHECK(guest_mission_action(7, false));
        CHECK(guest_mission_action(7, true));
    }

    // BUG-1863 & BUG-1864: SocialMeterUI pending queue drain, Together/Rivals isolation, Beastmaster staff slot, Outfitter grace
    {
        // Pending delta summation & progress accumulation clamped to [0, 1]
        float deltas[3] = {0.25f, 0.35f, 0.15f};
        CHECK(std::fabs(sum_social_progress_deltas(deltas, 3) - 0.75f) < 1e-5f);
        CHECK(std::fabs(accumulate_social_progress(0.0f, 0.35f) - 0.35f) < 1e-5f);
        CHECK(std::fabs(accumulate_social_progress(0.75f, 0.40f) - 1.0f) < 1e-5f);
        CHECK(std::fabs(accumulate_social_progress(0.10f, -0.50f) - 0.0f) < 1e-5f);
        CHECK(std::fabs(accumulate_social_progress(NAN, 0.30f) - 0.30f) < 1e-5f);
        CHECK(std::fabs(accumulate_social_progress(0.40f, INFINITY) - 0.40f) < 1e-5f);
        CHECK(std::fabs(sum_social_progress_deltas(nullptr, 5) - 0.0f) < 1e-5f);

        // Rivals: isolate every non-Host tribe session, never Host's own tribe
        CHECK(!should_isolate_social_session(true, true, false, false));
        CHECK(should_isolate_social_session(true, false, false, false));
        // Together: single/live session uses live UI, simultaneous 2nd village session is isolated
        CHECK(!should_isolate_social_session(false, true, false, false));
        CHECK(!should_isolate_social_session(false, true, true, true));
        CHECK(should_isolate_social_session(false, true, true, false));

        // BUG-1864 & BUG-2029: temporary 0xB staff slot helper (0x00C24DB0: tool_slots == 1 only for {9, 0xB})
        CHECK(needs_staff_slot_for_consequence(0));    // unarmed (0 -> 1 slot)
        CHECK(needs_staff_slot_for_consequence(7));    // Gathering Cane (0 -> 1 slot)
        CHECK(needs_staff_slot_for_consequence(8));    // Fishing Spear (0 -> 1 slot)
        CHECK(needs_staff_slot_for_consequence(10));   // carried food/egg (0 -> 1 slot)
        CHECK(needs_staff_slot_for_consequence(1));    // BUG-2029: Flaming Torches (2 -> 1 slot prevents NULL+8)
        CHECK(needs_staff_slot_for_consequence(3));    // BUG-2029: Throwing Spears (2 -> 1 slot prevents NULL+8)
        CHECK(needs_staff_slot_for_consequence(6));    // BUG-2029: Didgeridoos (2 -> 1 slot prevents NULL+8)
        CHECK(!needs_staff_slot_for_consequence(9));   // Healing Rod already has 1 tool slot
        CHECK(!needs_staff_slot_for_consequence(0xB)); // Chieftain's Staff already has 1 tool slot

        // Outfitter Epic save-to-editor grace window increased from 2.0 s to 10.0 s
        CHECK(kEpicOutfitterGraceSec >= 10.0);
    }
}

static void bug1982_combatant_alive()
{
    using namespace tribe_logic;
    CHECK(kCombatantStateOff == 0x34);
    CHECK(kCombatantDeadState == 2);
    // Simulate a compact 0x38-byte cCombatant subobject (like a hut/rack combatant, well under +0xB5E).
    alignas(4) uint8_t comb[0x38]{};
    auto read_alive = [&]() {
        int st = 0;
        memcpy(&st, comb + kCombatantStateOff, sizeof(st));
        return combatant_state_alive(st);
    };
    int st0 = 0;
    memcpy(comb + kCombatantStateOff, &st0, sizeof(st0));
    CHECK(read_alive());
    int st1 = 1;
    memcpy(comb + kCombatantStateOff, &st1, sizeof(st1));
    CHECK(read_alive());
    int st2 = 2;
    memcpy(comb + kCombatantStateOff, &st2, sizeof(st2));
    CHECK(!read_alive());
}

static void bug1986_and_1987_tribe_audio_and_selection()
{
    using namespace tribe_logic;
    // BUG-1986: all 12 verified Tribal SocialSession 0x03CDD1A9 audio property hashes
    const uint32_t props[] = {0x3F9F7E1Au, 0x3F9F7E1Bu, 0x3F9F7E18u, 0x40F3A3B0u, 0x71D8757Fu, 0xE491E7A0u,
                              0x3415C241u, 0xE3F56950u, 0x29E31A31u, 0x52FB8F90u, 0x203E9874u, 0x1C0EA007u};
    for (uint32_t h : props)
        CHECK(is_tribe_social_audio_prop(h));
    CHECK(!is_tribe_social_audio_prop(0u));
    CHECK(!is_tribe_social_audio_prop(0x8208C446u)); // Creature infight is not a Tribe social prop
    CHECK(!is_tribe_social_audio_prop(0x413DF353u)); // Creature crg_meteors is not a Tribe social prop

    // BUG-1986: Host holding instruments / joining active Together performance can socialize without Chieftain
    CHECK(choose_social_override(true, true, false, 0x2B, true, true, false, true) == 0x27);
    CHECK(choose_social_override(true, true, false, 0x2B, true, true, false, false) == 0x2B);
    CHECK(choose_social_override(true, true, true, 0x2B, true, true, false, true) == 0x2B); // Rivals untouched

    // BUG-1987: mixed/bulk selection suppresses foreign-ownership toast; pure foreign click still notifies
    CHECK(should_notify_foreign_selection(true, 0, 1));
    CHECK(should_notify_foreign_selection(true, 0, 3));
    CHECK(!should_notify_foreign_selection(true, 2, 3));  // mixed bulk select -> silent
    CHECK(!should_notify_foreign_selection(true, 2, 0));  // own only -> silent
    CHECK(!should_notify_foreign_selection(false, 0, 1)); // fix disabled -> silent

    // BUG-1991: Tribal social audio shutdown sends and applies BOTH stop + win-flag reset even after leaving Tribe,
    // and repeated shutdown calls are strictly idempotent.
    {
        SocialAudioRelayState st;
        auto run_end = [&](bool host_in_tribe, bool guest_in_tribe) -> std::pair<int, int> {
            int sent = 0, applied = 0;
            if (st.host_needs_end()) {
                for (auto [h, v] : {std::pair{kTribeSocialAudioStop, 1.0f}, std::pair{kTribeSocialAudioWin, 0.0f}}) {
                    if (st.host_should_send(host_in_tribe, h, /*force_end=*/true)) {
                        st.host_note_sent(host_in_tribe, h, v, /*force_end=*/true);
                        sent++;
                        if (st.guest_should_apply(guest_in_tribe, h)) {
                            st.guest_note_applied(h, v);
                            applied++;
                        }
                    }
                }
            }
            st.host_mark_ended();
            return {sent, applied};
        };

        // Case 1: performance active, shutdown while still inside Tribe
        CHECK(st.host_should_send(true, 0x40F3A3B0u));
        st.host_note_sent(true, 0x40F3A3B0u, 2.0f);
        CHECK(st.guest_should_apply(true, 0x40F3A3B0u));
        st.guest_note_applied(0x40F3A3B0u, 2.0f);
        auto [s1, a1] = run_end(true, true);
        CHECK(s1 == 2 && a1 == 2 && !st.host_needs_end() && !st.guest_needs_end());

        // Case 2: performance active, both peers leave Tribe mid-performance -> STILL sends 2/2 and applies 2/2
        st.host_note_sent(true, 0x40F3A3B0u, 2.0f);
        st.guest_note_applied(0x40F3A3B0u, 2.0f);
        auto [s2, a2] = run_end(false, false);
        CHECK(s2 == 2 && a2 == 2 && !st.host_needs_end() && !st.guest_needs_end());

        // Case 3: repeated shutdown call is idempotent (0 sent, 0 applied)
        auto [s3, a3] = run_end(false, false);
        CHECK(s3 == 0 && a3 == 0);

        // Case 4: natural stop (without force_end) after leaving Tribe STILL allows win-flag reset immediately after stop
        st.host_note_sent(true, 0x40F3A3B0u, 1.0f);
        st.guest_note_applied(0x40F3A3B0u, 1.0f);
        CHECK(st.host_should_send(false, kTribeSocialAudioStop));
        st.host_note_sent(false, kTribeSocialAudioStop, 1.0f);
        CHECK(st.host_should_send(false, kTribeSocialAudioWin));
        st.host_note_sent(false, kTribeSocialAudioWin, 0.0f);
        CHECK(!st.host_needs_end());
        CHECK(st.guest_should_apply(false, kTribeSocialAudioStop));
        st.guest_note_applied(kTribeSocialAudioStop, 1.0f);
        CHECK(st.guest_should_apply(false, kTribeSocialAudioWin));
        st.guest_note_applied(kTribeSocialAudioWin, 0.0f);
        CHECK(!st.guest_needs_end());
    }
}

static void bug2027_to_2030_stream_audit_tribe_fixes()
{
    printf("tribe: BUG-2027..2030 stream audit fixes (domesticate, bone loop, armed caster, goal dedup, quota)\n");
    using namespace tribe_logic;

    // BUG-2028: decide_domesticate_order only allows DomesticateNow/WalkOnly on Allied (rel == 6),
    // rewrites Friendly (rel == 4) to FeedWild (Action 20), and rejects Hostile (5) / Epic / Neutral.
    CHECK(decide_domesticate_order(1, false, 6, 15.f) == DomesticateAction::DomesticateNow);
    CHECK(decide_domesticate_order(1, false, 6, 80.f) == DomesticateAction::DomesticateNow);
    CHECK(decide_domesticate_order(1, false, 6, 80.5f) == DomesticateAction::WalkOnly);
    CHECK(decide_domesticate_order(1, false, 4, 15.f) == DomesticateAction::FeedWild);
    CHECK(decide_domesticate_order(1, false, 4, 120.f) == DomesticateAction::FeedWild);
    CHECK(decide_domesticate_order(1, false, 5, 15.f) == DomesticateAction::Reject);
    CHECK(decide_domesticate_order(1, false, 3, 15.f) == DomesticateAction::Reject);
    CHECK(decide_domesticate_order(1, true, 4, 15.f) == DomesticateAction::Reject);
    CHECK(decide_domesticate_order(0, false, 4, 15.f) == DomesticateAction::Reject);

    // BUG-2028: Infinite bone-licking taming loop detection (BT 0x05655019 / bone 0xC)
    CHECK(should_clear_tame_bone(kTamePetBtNode, kActionTamePet, kTameBoneItem, true));
    CHECK(should_clear_tame_bone(kTamePetBtNode, -1, 0, true));
    CHECK(should_clear_tame_bone(0, kActionTamePet, 0, true));
    CHECK(should_clear_tame_bone(0, -1, kTameBoneItem, true));
    CHECK(!should_clear_tame_bone(0, 4, 0, true)); // normal walk without bone: no-op
    // Periodic check (not overridden): clear stale bone 0xC only when NOT actively in Action 25 / BT 0x05655019
    CHECK(!should_clear_tame_bone(kTamePetBtNode, kActionTamePet, kTameBoneItem, false));
    CHECK(!should_clear_tame_bone(0, kActionTamePet, kTameBoneItem, false));
    CHECK(!should_clear_tame_bone(kTamePetBtNode, -1, kTameBoneItem, false));
    CHECK(should_clear_tame_bone(0, -1, kTameBoneItem, false));
    CHECK(should_clear_tame_bone(0x0461300Fu, 0, kTameBoneItem, false)); // eating while still holding bone -> clear!

    // BUG-2029: Armed consequence caster fallback prefers unarmed co-chief -> unarmed adult -> armed co-chief -> armed adult
    {
        std::vector<ConseqCasterCandidate> mixed = {
            {true, true, 3},   // armed co-chief (spear)
            {true, false, 0},  // unarmed adult
            {true, false, 2},  // armed adult (axe)
        };
        CHECK(pick_conseq_caster(mixed) == 1); // prefers unarmed adult over armed co-chief

        std::vector<ConseqCasterCandidate> unarmed_chief = {
            {true, false, 0},
            {true, true, 0},
            {true, false, 3},
        };
        CHECK(pick_conseq_caster(unarmed_chief) == 1); // prefers unarmed co-chief over unarmed adult

        std::vector<ConseqCasterCandidate> all_armed = {
            {false, true, 0},  // KO'd / ineligible
            {true, false, 3},  // armed adult (spear)
            {true, true, 1},   // armed co-chief (torch)
        };
        CHECK(pick_conseq_caster(all_armed) == 2); // falls back to armed co-chief

        std::vector<ConseqCasterCandidate> only_armed_adult = {
            {true, false, 5},  // maracas
        };
        CHECK(pick_conseq_caster(only_armed_adult) == 0);
        CHECK(pick_conseq_caster({}) == -1);
    }

    // BUG-2030: TribeStage_AddGoalProgress deduplication on 16-byte TribeStage+0x40 entries
    {
        GoalProgressEntry32 hist[3] = {
            {0x01477434u, 1, 0x10001000u, 1u},
            {0x01477434u, 2, 0x10002000u, 0u},
            {0x01477434u, 1, 0x00000000u, 0u},
        };
        CHECK(goal_history_has_tribe(hist, hist + 3, 0x10001000u));
        CHECK(goal_history_has_tribe(hist, hist + 3, 0x10002000u));
        CHECK(!goal_history_has_tribe(hist, hist + 3, 0x10003000u));
        CHECK(!goal_history_has_tribe(hist, hist + 3, 0u)); // null tribe never matches
        CHECK(!goal_history_has_tribe(hist, hist, 0x10001000u));
        CHECK(!goal_history_has_tribe(nullptr, hist + 3, 0x10001000u));
    }

    // BUG-2030: Exact baby quota toast counts (owned, quota, reserved_others)
    {
        std::vector<uint8_t> p2 = {0, 1};
        auto q_blocked = check_together_baby_quota(0, {{0, 3}, {1, 1}}, p2, 4, 6);
        CHECK(!q_blocked.allowed && q_blocked.buyer_owned == 3 && q_blocked.quota == 3 && q_blocked.reserved_others == 2);
        auto q_ok = check_together_baby_quota(1, {{0, 3}, {1, 1}}, p2, 4, 6);
        CHECK(q_ok.allowed && q_ok.buyer_owned == 1 && q_ok.quota == 3 && q_ok.reserved_others == 0);
        auto q_flex = check_together_baby_quota(0, {{0, 4}, {1, 3}}, p2, 7, 9);
        CHECK(q_flex.allowed && q_flex.buyer_owned == 4 && q_flex.quota == 4 && q_flex.reserved_others == 1);
        auto q_flex_full = check_together_baby_quota(0, {{0, 5}, {1, 3}}, p2, 8, 9);
        CHECK(!q_flex_full.allowed && q_flex_full.buyer_owned == 5 && q_flex_full.quota == 4 && q_flex_full.reserved_others == 1);
    }
}

static void bug2038_to_2042_tribe_ui_gaps()
{
    printf("tribe: BUG-2038..2042 UI gaps (ability CD sweep, building HP, planner/totem, roster/rings, social UI)\n");
    using namespace tribe_logic;

    // BUG-2038: Cooldown sweep progress mapping & 0..255 packing/unpacking
    CHECK(std::fabs(cooldown_sweep_progress(0.0, 60.0) - 1.0f) < 1e-5f);
    CHECK(std::fabs(cooldown_sweep_progress(-2.0, 60.0) - 1.0f) < 1e-5f);
    CHECK(std::fabs(cooldown_sweep_progress(60.0, 60.0) - 0.0f) < 1e-5f);
    CHECK(std::fabs(cooldown_sweep_progress(30.0, 60.0) - 0.5f) < 1e-5f);
    CHECK(std::fabs(cooldown_sweep_progress(90.0, 60.0) - 0.0f) < 1e-5f);
    CHECK(std::fabs(cooldown_sweep_progress(10.0, 0.0) - 0.0f) < 1e-5f);
    CHECK(pack_ability_cd_pct(0.0f) == 0u);
    CHECK(pack_ability_cd_pct(1.0f) == 255u);
    CHECK(pack_ability_cd_pct(0.5f) == 128u);
    CHECK(pack_ability_cd_pct(-1.0f) == 0u);
    CHECK(pack_ability_cd_pct(2.0f) == 255u);
    CHECK(std::fabs(unpack_ability_cd_pct(255u) - 1.0f) < 1e-5f);
    CHECK(std::fabs(unpack_ability_cd_pct(0u) - 0.0f) < 1e-5f);
    {
        struct TestActor {
            uint16_t id;
            uint8_t owner;
            uint8_t tool;
            uint8_t cd_pct;
        };
        std::vector<TestActor> actors = {
            {10, 1, 3, 255u}, // unselected ready spearman
            {11, 1, 3, 51u},  // selected cooling spearman (0.2)
            {12, 1, 3, 153u}, // selected cooling spearman (0.6)
            {13, 2, 3, 255u}, // partner spearman (ineligible)
        };
        float cd = 0.0f;
        CHECK(selected_tool_ability_cd(
            actors, 3, [](uint8_t o) { return o == 1; }, [](uint16_t id) { return id == 11 || id == 12; }, cd));
        CHECK(std::fabs(cd - (153.0f / 255.0f)) < 1e-4f); // max across selected mirrors only
        // When no selected mirror owns tool, fall back to unselected eligible mirrors
        CHECK(selected_tool_ability_cd(
            actors, 3, [](uint8_t o) { return o == 1; }, [](uint16_t) { return false; }, cd));
        CHECK(std::fabs(cd - 1.0f) < 1e-4f);
        // When no eligible mirror owns tool, return false (caller falls back to o_SelectedCD)
        CHECK(!selected_tool_ability_cd(
            actors, 2, [](uint8_t o) { return o == 1; }, [](uint16_t) { return true; }, cd));
    }

    // BUG-2039: Building HP clamp (>= 1.0f) & non-lethal damage delta
    CHECK(std::fabs(clamp_guest_building_hp(50.0f, 100.0f, 200.0f) - 100.0f) < 1e-4f);
    CHECK(std::fabs(clamp_guest_building_hp(0.1f, 100.0f, 100.0f) - 1.0f) < 1e-4f);
    CHECK(std::fabs(clamp_guest_building_hp(0.0f, 100.0f, 100.0f) - 1.0f) < 1e-4f);
    CHECK(std::fabs(clamp_guest_building_hp(150.0f, 100.0f, 100.0f) - 100.0f) < 1e-4f);
    CHECK(std::fabs(non_lethal_building_damage_delta(100.0f, 60.0f) - 40.0f) < 1e-4f);
    CHECK(std::fabs(non_lethal_building_damage_delta(10.0f, 0.0f) - 9.0f) < 1e-4f); // leaves >= 1.0f alive
    CHECK(std::fabs(non_lethal_building_damage_delta(1.0f, 0.0f) - 0.0f) < 1e-4f);  // never kills at 1.0f
    CHECK(std::fabs(non_lethal_building_damage_delta(50.0f, 49.7f) - 0.0f) < 1e-4f); // hysteresis <= 0.5f
    CHECK(building_hp_changed_enough(100.0f, 99.0f));
    CHECK(!building_hp_changed_enough(100.0f, 99.5f));

    // BUG-2040: Village Planner tool unlock mask diff, Totem segment count diff, and Outfitter tier flags
    CHECK(diff_tool_unlock_mask(0x007u, 0x001u) == 0x006u);
    CHECK(diff_tool_unlock_mask(0x3FFu, 0x1FFu) == 0x000u); // masks out bits outside kinds 1..9
    CHECK(diff_tool_unlock_mask(0x1FFu, 0x000u) == 0x1FFu);
    CHECK(totem_segments_to_add(0, 3) == 3u);
    CHECK(totem_segments_to_add(2, 5) == 3u);
    CHECK(totem_segments_to_add(3, 8) == 2u); // hard-capped at 5 slots
    CHECK(totem_segments_to_add(5, 5) == 0u);
    CHECK(totem_segments_to_add(4, 2) == 0u);
    // Pass 2 #302 P1 #22: 0x0575E6E1..3 are one-shot TRG_Upgrade cinematic flags, NOT Outfitter unlocks.
    CHECK(outfitter_flags_for_tier(0u) == 0x00u);
    CHECK(outfitter_flags_for_tier(1u) == 0x00u);
    CHECK(outfitter_flags_for_tier(3u) == 0x00u);

    // BUG-2041: Roster UI bit packing (activity 4-bit, in_combat 1-bit, is_baby 1-bit), baby %, card state, target rings
    {
        uint8_t f = pack_roster_ui_flags(9, true, false);
        CHECK(unpack_roster_activity(f) == 9);
        CHECK(unpack_roster_in_combat(f));
        CHECK(!unpack_roster_is_baby(f));

        uint8_t fb = pack_roster_ui_flags(20, false, true); // clamps activity to 15
        CHECK(unpack_roster_activity(fb) == 15);
        CHECK(!unpack_roster_in_combat(fb));
        CHECK(unpack_roster_is_baby(fb));

        CHECK(pack_baby_growth_pct(0.0f) == 0u);
        CHECK(pack_baby_growth_pct(0.5f) == 128u);
        CHECK(pack_baby_growth_pct(1.5f) == 255u);
        CHECK(std::fabs(unpack_baby_growth_pct(255u) - 1.0f) < 1e-5f);

        CHECK(roster_card_unselected_state(true, true) == 2);
        CHECK(roster_card_unselected_state(true, false) == 0);
        CHECK(roster_card_unselected_state(false, true) == 0);

        constexpr uint32_t kCit = 0x18EB4B7u, kAni = 0x18EB45Eu, kHut = 0x1E4DAAEu, kTool = 0x18C8F0Cu, kFruit = 0x2C9CC91u;
        CHECK(ring_order_kind(true, 7, kCit, true) == 0);
        CHECK(ring_order_kind(true, 7, kHut, true) == 0);
        CHECK(ring_order_kind(true, 7, kTool, true) == 0);
        CHECK(ring_order_kind(true, 15, kHut, true) == 0);
        CHECK(ring_order_kind(true, 0, kFruit, true) == 0);  // eat
        CHECK(ring_order_kind(true, 2, kFruit, true) == 0);  // gather
        CHECK(ring_order_kind(true, 5, kCit, true) == 0);    // heal
        CHECK(ring_order_kind(true, 25, kAni, true) == 0);   // tame
        CHECK(ring_order_kind(true, 7, kHut, false) == -1);  // requires spatial subobject
        CHECK(ring_order_kind(true, 4, kCit, true) == -1);   // walk clears ring
        CHECK(ring_order_kind(false, 7, kHut, true) == -1);  // legacy mode excluded huts
    }

    // BUG-2042: Social performance meter open gate, fail-drain preservation, and back-to-back reset transitions
    CHECK(!should_open_social_meter(true, true, 2, 10.0, -1.0));  // walking (state < 4): do not open prematurely
    CHECK(!should_open_social_meter(true, true, 3, 10.0, -1.0));
    CHECK(should_open_social_meter(true, true, 4, 10.0, -1.0));   // state >= 4: open
    CHECK(should_open_social_meter(true, true, 5, 10.0, -1.0));
    CHECK(should_open_social_meter(true, false, 0, 10.0, 11.2));  // 1.5s hold stays open
    CHECK(!should_open_social_meter(true, false, 0, 11.5, 11.2)); // hold expired: close
    CHECK(should_open_social_meter(false, true, 2, 10.0, -1.0));  // legacy switch off

    CHECK(should_overwrite_social_progress(true, 0));  // running: sync progress
    CHECK(should_overwrite_social_progress(true, 1));  // won
    CHECK(!should_overwrite_social_progress(true, 2)); // fail drain: do NOT overwrite ui+0x68!
    CHECK(should_overwrite_social_progress(false, 2)); // legacy switch off

    // Back-to-back fresh session (outcome == 0) during 1.5s win/fail hold resets UI
    CHECK(should_reset_social_meter_for_new_session(true, true, true, 4, 0, 1, 2, 2));
    CHECK(should_reset_social_meter_for_new_session(true, true, true, 5, 0, 2, 2, 2));
    // Relationship tier change while meter is open resets faces/icons
    CHECK(should_reset_social_meter_for_new_session(true, true, true, 4, 0, 0, 3, 2));
    // Normal in-progress tick on same session does NOT reset
    CHECK(!should_reset_social_meter_for_new_session(true, true, true, 5, 0, 0, 2, 2));
    // Walking state (< 4) does NOT prematurely reset during previous session's 1.5s hold
    CHECK(!should_reset_social_meter_for_new_session(true, true, true, 2, 0, 1, 2, 2));
    CHECK(!should_reset_social_meter_for_new_session(false, true, true, 4, 0, 1, 2, 2));
}

static void wave1_tribe_p0_fixes()
{
    using namespace tribe_logic;

    // Discord crash (leandrocrl, v0.8.10.2): baby growth hook falls through to __thiscall o_BabyGrowth(mgr, baby)
    // once Host roster_ui clears is_baby (baby grew up while Guest mirror still had age 0 for 1 frame) or before
    // the first roster_ui packet arrives.
    CHECK(baby_growth_use_synced_value(true, true, true, false, true, true, true));
    CHECK(!baby_growth_use_synced_value(true, true, true, false, true, true, false));  // grew up on Host -> fallback
    CHECK(!baby_growth_use_synced_value(true, true, true, false, true, false, false)); // no entry yet -> fallback
    CHECK(!baby_growth_use_synced_value(false, true, true, false, true, true, true));  // fix off -> fallback
    CHECK(!baby_growth_use_synced_value(true, false, true, false, true, true, true));  // host -> native
    CHECK(!baby_growth_use_synced_value(true, true, true, true, true, true, true));    // local_play -> native

    // P0-11: Stable SocialBand pool slot indexing from 32-bit handle and from pool pointer (stride 0x210, band +4)
    CHECK(kSocialBandPoolMinCap >= 16u);
    CHECK(social_band_index_from_handle(0x40000000u) == 0u);
    CHECK(social_band_index_from_handle(0x40000002u) == 2u);
    CHECK(social_band_index_from_handle(0x4000000Fu) == 15u);
    CHECK(social_band_index_from_handle(0x3FFFFFFFu) == kNoSocialSession);
    CHECK(social_band_index_from_handle(0xFFFFFFFFu) == kNoSocialSession);
    constexpr uintptr_t kPoolBase = 0x20000000u;
    constexpr uintptr_t kPoolEnd = kPoolBase + 16u * kSocialBandStride;
    CHECK(social_band_index_from_ptr(kPoolBase + 4u, kPoolBase, kPoolEnd) == 0u);
    CHECK(social_band_index_from_ptr(kPoolBase + 2u * kSocialBandStride + 4u, kPoolBase, kPoolEnd) == 2u);
    CHECK(social_band_index_from_ptr(kPoolBase + 15u * kSocialBandStride + 4u, kPoolBase, kPoolEnd) == 15u);
    CHECK(social_band_index_from_ptr(kPoolBase + 0u, kPoolBase, kPoolEnd) == kNoSocialSession);        // missing +4
    CHECK(social_band_index_from_ptr(kPoolBase + 8u, kPoolBase, kPoolEnd) == kNoSocialSession);        // misaligned
    CHECK(social_band_index_from_ptr(kPoolEnd + 4u, kPoolBase, kPoolEnd) == kNoSocialSession);         // out of range
    CHECK(social_band_index_from_ptr(0u, kPoolBase, kPoolEnd) == kNoSocialSession);

    // P0-12: Null tribe+0x11C chieftain gates choose_social_override (0x2B->0x27) and Host Action 26
    CHECK(choose_social_override(true, true, false, 0x2B, true, false, true, false, true) == 0x27);
    CHECK(choose_social_override(true, true, false, 0x2B, true, false, true, false, false) == 0x2B);
    CHECK(choose_social_override(true, true, false, 0x2B, true, false, false, true, false) == 0x2B);
    CHECK(can_dispatch_social_action(true));
    CHECK(!can_dispatch_social_action(false));

    // P0-13: Beastmaster expiry cTribeUI+0x94 fast-path requires live player_tribe()+0x11C; Guest casts isolated in both modes
    CHECK(should_use_tribe_ui_bm_expiry(true, 0, 4, false));
    CHECK(!should_use_tribe_ui_bm_expiry(false, 0, 4, false)); // null/dead Chieftain -> fallback to unenchant + ReselectBT
    CHECK(!should_use_tribe_ui_bm_expiry(true, 4, 4, false));  // capacity full -> fallback
    CHECK(!should_use_tribe_ui_bm_expiry(true, 0, 4, true));   // domesticated pet -> fallback
    CHECK(should_isolate_beastmaster(true, true, 1, true));    // Rivals guest isolated
    CHECK(should_isolate_beastmaster(true, false, 1, false));  // Together guest isolated when Host chief dead/null
    CHECK(should_isolate_beastmaster(true, false, 1, true));   // Together guest isolated even while Host chief alive
    CHECK(!should_isolate_beastmaster(true, false, 0, false)); // Host own cast not isolated
    CHECK(!should_isolate_beastmaster(false, false, 1, false));
    CHECK(!should_isolate_beastmaster(true, true, 8, true));
}

static void wave2_tribe_fixes()
{
    // P1-21: cTribeModeStrategy+0xA8 unlock recognition depends on key presence (1..9), not "NEW!" badge val != 0.
    CHECK(!is_unlocked_tool_map_key(0));
    CHECK(is_unlocked_tool_map_key(1));
    CHECK(is_unlocked_tool_map_key(5));
    CHECK(is_unlocked_tool_map_key(9));
    CHECK(!is_unlocked_tool_map_key(10));
    CHECK(!is_unlocked_tool_map_key(-1));

    // P1-22: Guest Rival social session instrument mask merges built/purchased/held instruments {4,5,6} and
    // falls back to Maracas (bit 5) if empty so session->mCommands (+0x1E4) never softlocks mMode = -1.
    CHECK(social_session_instrument_mask(0u, 0u, 0u) == (1u << 5));
    CHECK(social_session_instrument_mask((1u << 1) | (1u << 2), 0u, 0u) == (1u << 5)); // non-instruments ignored
    CHECK(social_session_instrument_mask((1u << 4), 0u, 0u) == (1u << 4));              // built Horns only
    CHECK(social_session_instrument_mask(0u, (1u << 6), 0u) == (1u << 6));              // unlocked Didgeridoos only
    CHECK(social_session_instrument_mask(0u, 0u, (1u << 4) | (1u << 6)) == ((1u << 4) | (1u << 6)));
    CHECK(social_session_instrument_mask((1u << 5), (1u << 4) | (1u << 9), (1u << 6)) ==
          ((1u << 4) | (1u << 5) | (1u << 6)));

    // P1-24: Social audio relay to peers in Tribe Rivals (resolved owner, allied peer, unresolved owner >= 8u end).
    CHECK(!should_relay_social_audio_to_peer(true, false, 1, 0, false, false, false, false));  // never relay to host 0
    CHECK(should_relay_social_audio_to_peer(true, false, 1, 1, false, false, false, false));   // own start/prompt
    CHECK(!should_relay_social_audio_to_peer(true, false, 1, 2, false, false, false, false));  // unrelated rival skipped
    CHECK(should_relay_social_audio_to_peer(true, false, 1, 2, true, false, false, false));    // allied peer gets audio
    CHECK(should_relay_social_audio_to_peer(true, false, 1, 2, true, true, true, false));      // allied peer gets end if idle
    CHECK(!should_relay_social_audio_to_peer(true, false, 1, 2, true, true, true, true));      // allied peer keeps own live session
    CHECK(should_relay_social_audio_to_peer(true, false, 1, 1, false, true, true, false));     // owner gets own end
    // Unresolved owner (0xFF, e.g. NPC last-exit fallback): never relay non-end, relay end ONLY to peers needing end with no live session.
    CHECK(!should_relay_social_audio_to_peer(true, false, 0xFF, 1, false, false, true, false));
    CHECK(should_relay_social_audio_to_peer(true, false, 0xFF, 1, false, true, true, false));
    CHECK(!should_relay_social_audio_to_peer(true, false, 0xFF, 1, false, true, false, false));
    CHECK(!should_relay_social_audio_to_peer(true, false, 0xFF, 1, false, true, true, true));
    // Together mode or force_end relays to every guest peer (1..7).
    CHECK(should_relay_social_audio_to_peer(false, false, 0xFF, 1, false, false, false, false));
    CHECK(should_relay_social_audio_to_peer(true, true, 0xFF, 2, false, true, false, true));

    // P1-26: Alliance celebration gate checks session+0x08 performing tribe first (fixing NPC last-exit drop).
    CHECK(should_allow_alliance_celebration(false, true, false, true, false, true, false));     // Together: always allow
    CHECK(should_allow_alliance_celebration(true, true, true, true, false, false, false));      // Host perf + NPC last-exit -> ALLOW
    CHECK(!should_allow_alliance_celebration(true, true, false, true, false, false, true));     // Guest perf + NPC last-exit -> BLOCK
    CHECK(!should_allow_alliance_celebration(true, true, false, true, false, true, true));      // Guest perf + Guest last-exit -> BLOCK
    // Non-SocialBand fallback (e.g. food gift): allow Host or NPC last-exit when Host is Allied; block Guest rival.
    CHECK(should_allow_alliance_celebration(true, false, false, true, true, false, false));     // Host BT -> ALLOW
    CHECK(should_allow_alliance_celebration(true, false, false, true, false, false, true));     // NPC last-exit + Host allied -> ALLOW
    CHECK(!should_allow_alliance_celebration(true, false, false, true, false, false, false));   // NPC last-exit + Host not allied -> BLOCK
    CHECK(!should_allow_alliance_celebration(true, false, false, true, false, true, true));     // Guest rival BT -> BLOCK

    // P1-28: Roster card clear posting avoids 60 Hz idle spam while clearing refused clicks and stale mUiState.
    CHECK(!should_post_roster_card_clear(false, true, 0u, true, 0u, 0u)); // idle unselected frame -> no post
    CHECK(!should_post_roster_card_clear(false, true, 2u, true, 2u, 2u)); // idle hovered frame -> no post
    CHECK(should_post_roster_card_clear(true, true, 2u, true, 2u, 2u));   // refused click while hovering (o_Sync short-circuited) -> post 2 once
    CHECK(should_post_roster_card_clear(true, true, 0u, true, 0u, 0u));   // refused click while unhovered (o_Sync short-circuited) -> post 0 once
    CHECK(!should_post_roster_card_clear(true, true, 0u, true, 2u, 2u));  // o_Sync already posted 0->2 transition -> no duplicate post
    CHECK(should_post_roster_card_clear(false, true, 1u, true, 1u, 0u));  // stale mUiState != want -> post
}

static void pass2_tribe_audit_fixes()
{
    using namespace tribe_logic;

    // Pass 2 #278 P0 #1: Layout slot nearest-center lookup for mToolLayout slot reservation.
    {
        const std::vector<LayoutSlotPos> slots = {{0.f, 0.f, 0.f}, {10.f, 0.f, 0.f}, {0.f, 20.f, 0.f}};
        CHECK(find_nearest_layout_slot(slots, 9.5f, 0.2f, 0.f) == 1);
        CHECK(find_nearest_layout_slot(slots, 0.1f, 19.8f, 0.f) == 2);
        CHECK(find_nearest_layout_slot(slots, 0.0f, 0.0f, 0.f) == 0);
        CHECK(find_nearest_layout_slot({}, 0.f, 0.f, 0.f) == -1);
    }

    // Pass 2 #278 P0 #2: ScopedTribeLeader refcount restoration matrix and death-BT guard.
    {
        int a = 1, b = 2, c = 3;
        // Normal unchanged exit (cur == next): write_prev and release_next, never release_prev.
        auto p1 = decide_leader_swap_restore(&a, &b, &b, true);
        CHECK(p1.write_prev && !p1.release_prev && p1.release_next);
        // Normal unchanged exit when prev was nullptr (temporary fallback leader): restore nullptr & release_next.
        auto p2 = decide_leader_swap_restore(nullptr, &b, &b, false);
        CHECK(p2.write_prev && !p2.release_prev && p2.release_next);
        // SetLeader(nullptr) ran inside scope (cur == nullptr): never double-release next!
        auto p3 = decide_leader_swap_restore(&a, &b, nullptr, true);
        CHECK(p3.write_prev && !p3.release_prev && !p3.release_next);
        auto p4 = decide_leader_swap_restore(&a, &b, nullptr, false);
        CHECK(!p4.write_prev && p4.release_prev && !p4.release_next);
        auto p5 = decide_leader_swap_restore(nullptr, &b, nullptr, false);
        CHECK(!p5.write_prev && !p5.release_prev && !p5.release_next);
        // SetLeader(other) ran inside scope (cur == &c): leave &c intact, release held ref on prev, never release next.
        auto p6 = decide_leader_swap_restore(&a, &b, &c, true);
        CHECK(!p6.write_prev && p6.release_prev && !p6.release_next);

        // Together co-chief BT swap skips dead/0-HP/KO/death-BT citizens.
        CHECK(should_swap_together_chief_in_bt(true, false, false, false, 50.0f, false, 0x05524115u));
        CHECK(!should_swap_together_chief_in_bt(true, false, false, true, 50.0f, false, 0x05524115u));
        CHECK(!should_swap_together_chief_in_bt(true, false, false, false, 0.0f, false, 0x05524115u));
        CHECK(!should_swap_together_chief_in_bt(true, false, false, false, 50.0f, true, 0x05524115u));  // KO flag
        CHECK(!should_swap_together_chief_in_bt(true, false, false, false, 50.0f, false, 0x04861814u)); // BT_CitizenDeath
        CHECK(!should_swap_together_chief_in_bt(true, false, false, false, 50.0f, false, 0x05CA7FA7u)); // KO
        CHECK(!should_swap_together_chief_in_bt(true, true, false, false, 50.0f, false, 0x05524115u));  // Rivals
        CHECK(!should_swap_together_chief_in_bt(true, false, true, false, 50.0f, false, 0x05524115u));  // already leader
        CHECK(!should_swap_together_chief_in_bt(false, false, false, false, 50.0f, false, 0x05524115u));
    }

    // Pass 2 #280 VA-P1-04: IWindow mFlags (+0x28) visibility bit 0.
    {
        CHECK(!window_flag_visible(0x00u));
        CHECK(window_flag_visible(0x01u));
        CHECK(window_flag_visible(0x00000105u));
        CHECK(!window_flag_visible(0xFFFFFFFEu));
    }

    // Pass 2 #278 P1 #3 + #302 P2 #8: should_spoof_rivals_citizen_bt covers Fishing (1), Gathering (2), PickLeader,
    // and strictly excludes Death (0x04861814) and KO (0x05CA7FA7).
    {
        CHECK(should_spoof_rivals_citizen_bt(1, 0u));           // Fishing
        CHECK(should_spoof_rivals_citizen_bt(2, 0u));           // Gathering
        CHECK(should_spoof_rivals_citizen_bt(0, 0xB5399D36u));  // PickLeader
        CHECK(!should_spoof_rivals_citizen_bt(1, 0x04861814u)); // death BT never spoofed
        CHECK(!should_spoof_rivals_citizen_bt(2, 0x05CA7FA7u)); // KO BT never spoofed
        CHECK(!should_spoof_rivals_citizen_bt(4, 0u));          // normal walk not spoofed
    }

    // Pass 2 #278 P1 #7: Together Beastmaster animal merge preserves order and deduplicates.
    {
        int a1 = 1, a2 = 2, a3 = 3;
        auto m = merge_together_beastmaster_animals({&a1, &a2, nullptr}, {&a2, &a3, nullptr, &a1});
        CHECK(m.size() == 3u && m[0] == &a1 && m[1] == &a2 && m[2] == &a3);
    }

    // Pass 2 #302 P1 #29: Roster KO flag bit 6 and KO respawn progress fraction.
    {
        uint8_t fk = pack_roster_ui_flags(7, false, false, true);
        CHECK(unpack_roster_activity(fk) == 7);
        CHECK(!unpack_roster_is_baby(fk));
        CHECK(unpack_roster_is_ko(fk));
        uint8_t fn = pack_roster_ui_flags(7, false, false, false);
        CHECK(!unpack_roster_is_ko(fn));
        CHECK(std::fabs(chief_ko_progress_fraction(90.0f, 90.0f) - 0.0f) < 1e-5f);
        CHECK(std::fabs(chief_ko_progress_fraction(45.0f, 90.0f) - 0.5f) < 1e-5f);
        CHECK(std::fabs(chief_ko_progress_fraction(0.0f, 90.0f) - 1.0f) < 1e-5f);
    }

    // Pass 2 #302 P1 #31: Animal trap keeps owner through all 3 charges (states 2, 3, 4) and erases at >= 5 or unlisted.
    {
        CHECK(!should_erase_tribe_trap_owner(true, 2));
        CHECK(!should_erase_tribe_trap_owner(true, 3));
        CHECK(!should_erase_tribe_trap_owner(true, 4));
        CHECK(should_erase_tribe_trap_owner(true, 5));
        CHECK(should_erase_tribe_trap_owner(false, 2));
    }

    // Pass 2 #278 P2 #1: Building damaged state clears at retail 0.9f threshold and full repair sends reliably.
    {
        CHECK(!should_clear_building_damaged_state(1, 89.9f, 100.0f));
        CHECK(should_clear_building_damaged_state(1, 90.0f, 100.0f));
        CHECK(should_clear_building_damaged_state(1, 100.0f, 100.0f));
        CHECK(!should_clear_building_damaged_state(0, 100.0f, 100.0f));
        CHECK(!should_clear_building_damaged_state(1, 50.0f, 0.0f));
        CHECK(is_building_full_repair_transition(80.0f, 100.0f, 100.0f));
        CHECK(!is_building_full_repair_transition(100.0f, 100.0f, 100.0f));
        CHECK(!is_building_full_repair_transition(60.0f, 85.0f, 100.0f));
    }

    // Pass 2 #302 P2 #6: Actual domesticated pen count (< 3) cap check.
    {
        CHECK(can_domesticate_with_pen_count(0));
        CHECK(can_domesticate_with_pen_count(2));
        CHECK(!can_domesticate_with_pen_count(3));
        CHECK(!can_domesticate_with_pen_count(4));
    }

    // Pass 2 #320 P1 #5: Party campfire audio routing mask in Tribe Rivals vs Together.
    {
        const uint8_t online = (1u << 1) | (1u << 2) | (1u << 3);
        CHECK(tribe_rivals_party_peer_mask(false, 0, online) == online);      // Together: broadcast to all guests
        CHECK(tribe_rivals_party_peer_mask(true, 0, online) == 0u);           // Rivals Host campfire: do not relay
        CHECK(tribe_rivals_party_peer_mask(true, 2, online) == (1u << 2));    // Rivals Guest 2: only Guest 2
        CHECK(tribe_rivals_party_peer_mask(true, 4, online) == 0u);           // Offline Guest 4: none
        CHECK(tribe_rivals_party_peer_mask(true, 0xFFu, online) == 0u);       // Unowned NPC campfire: none
    }
}

static void pass3_tribe_audit_fixes()
{
    using namespace tribe_logic;

    // Pass 3 TC-01: plan_tool_layout_sync never evicts/orphans live tools and skips dragged occupants.
    {
        // Village Planner swap: self in slot 0 moves into slot 1 held by live undragged other -> other relocates to slot 0.
        std::vector<LayoutSlotState> swap_slots = {
            {0.f, 0.f, 0.f, true, true, false, false},
            {10.f, 0.f, 0.f, true, false, true, false},
            {20.f, 0.f, 0.f, false, false, false, false},
        };
        auto p_swap = plan_tool_layout_sync(swap_slots, 1, 10.f, 0.f, 0.f);
        CHECK(p_swap.valid && p_swap.clear_self_old && p_swap.tool_dst_idx == 1 &&
              p_swap.relocate_other_from == 1 && p_swap.relocate_other_to == 0);

        // New tool (no prior slot) collides with live undragged other in slot 1 -> other relocates to nearest free slot (2).
        std::vector<LayoutSlotState> col_slots = {
            {-50.f, 0.f, 0.f, false, false, false, false},
            {10.f, 0.f, 0.f, true, false, true, false},
            {14.f, 0.f, 0.f, false, false, false, false},
        };
        auto p_col = plan_tool_layout_sync(col_slots, 1, 10.f, 0.f, 0.f);
        CHECK(p_col.valid && !p_col.clear_self_old && p_col.tool_dst_idx == 1 &&
              p_col.relocate_other_from == 1 && p_col.relocate_other_to == 2);

        // Target slot holds a live DRAGGED tool -> never touch/relocate it; place incoming tool in free slot.
        std::vector<LayoutSlotState> drag_slots = {
            {0.f, 0.f, 0.f, true, true, false, false},
            {10.f, 0.f, 0.f, true, false, true, true},
            {12.f, 0.f, 0.f, false, false, false, false},
        };
        auto p_drag = plan_tool_layout_sync(drag_slots, 1, 10.f, 0.f, 0.f);
        CHECK(p_drag.valid && p_drag.relocate_other_from == -1 && p_drag.relocate_other_to == -1 &&
              p_drag.tool_dst_idx == 0);

        // Completely full layout (all slots held by live other tools) -> refuse rather than evict.
        std::vector<LayoutSlotState> full_slots = {
            {0.f, 0.f, 0.f, true, false, true, false},
            {10.f, 0.f, 0.f, true, false, true, false},
        };
        auto p_full = plan_tool_layout_sync(full_slots, 1, 10.f, 0.f, 0.f);
        CHECK(!p_full.valid);

        // Stale non-live occupant -> cleared cleanly and slot assigned to incoming tool.
        std::vector<LayoutSlotState> stale_slots = {
            {0.f, 0.f, 0.f, true, false, false, false},
            {10.f, 0.f, 0.f, false, false, false, false},
        };
        auto p_stale = plan_tool_layout_sync(stale_slots, 0, 0.f, 0.f, 0.f);
        CHECK(p_stale.valid && p_stale.clear_stale_occupant && p_stale.tool_dst_idx == 0 &&
              p_stale.relocate_other_from == -1);
    }

    // Pass 3 TC-06: decide_leader_swap_restore writes nullptr and releases prev+next when cur==next & !prev_still_valid.
    {
        int a = 1, b = 2;
        auto p_dead = decide_leader_swap_restore(&a, &b, &b, false);
        CHECK(!p_dead.write_prev && p_dead.write_null && p_dead.release_prev && p_dead.release_next);
        auto p_dead_null_next = decide_leader_swap_restore(&a, nullptr, nullptr, false);
        CHECK(!p_dead_null_next.write_prev && p_dead_null_next.write_null && p_dead_null_next.release_prev &&
              !p_dead_null_next.release_next);
        auto p_alive = decide_leader_swap_restore(&a, &b, &b, true);
        CHECK(p_alive.write_prev && !p_alive.write_null && !p_alive.release_prev && p_alive.release_next);
    }

    // Pass 3 TC-10: Wild-animal food raid EventLog alert (0xE2DEF8B4) is whitelisted for tribe event relay.
    {
        CHECK(is_relayed_tribe_event(kTribeEventGroup, 0xE2DEF8B4u));
        CHECK(is_relayed_tribe_event(kTribeEventGroup, 0x166B09F6u));
        CHECK(!is_relayed_tribe_event(0x11111111u, 0xE2DEF8B4u));
    }

    // Pass 3 TC-12: Pure mod-state Beastmaster drain on kPlayerLeave preserves animals + chief refs for deferred unenchant.
    {
        struct FakeRef {
            void* p = nullptr;
            uint32_t s = 0;
        };
        struct FakePending {
            FakeRef animal;
            FakeRef tribe;
        };
        int a1 = 1, a2 = 2, ch = 3, tr = 4;
        std::vector<FakeRef> animals = {{&a1, 10}, {nullptr, 0}, {&a2, 11}};
        FakeRef chief = {&ch, 12};
        FakeRef tribe = {&tr, 13};
        std::vector<FakePending> pending_a;
        std::vector<FakeRef> pending_c;
        CHECK(drain_beastmaster_leave_refs(animals, chief, tribe, pending_a, pending_c));
        CHECK(animals.empty() && chief.p == nullptr);
        CHECK(pending_a.size() == 2u && pending_a[0].animal.p == &a1 && pending_a[1].animal.p == &a2 &&
              pending_a[0].tribe.p == &tr);
        CHECK(pending_c.size() == 1u && pending_c[0].p == &ch);
        CHECK(!drain_beastmaster_leave_refs(animals, chief, tribe, pending_a, pending_c));
    }

    // Pass 3 TC-13: Fallback chieftain spawn point sits ~6m on tangent plane from village center (never at (0,0,0)).
    {
        float ox = 0.f, oy = 0.f, oz = 0.f;
        village_surface_offset_point(500.f, 0.f, 0.f, 0, 6.0f, ox, oy, oz);
        float d = std::sqrt((ox - 500.f) * (ox - 500.f) + oy * oy + oz * oz);
        CHECK(std::isfinite(ox) && std::isfinite(oy) && std::isfinite(oz) && std::fabs(d - 6.0f) < 0.05f);
        // Near planet pole (|ny| >= 0.9) uses alternate reference axis without NaN.
        village_surface_offset_point(0.f, 500.f, 0.f, 1, 6.0f, ox, oy, oz);
        float dp = std::sqrt(ox * ox + (oy - 500.f) * (oy - 500.f) + oz * oz);
        CHECK(std::isfinite(ox) && std::isfinite(oy) && std::isfinite(oz) && std::fabs(dp - 6.0f) < 0.05f);
    }
}

static void pass4_tribe_github232_fixes()
{
    printf("pass4 tribe #232 baby exclusion and shared chieftain social UI (TCV-07, TCV-08)\n");
    using namespace tribe_logic;

    struct Member {
        int id;
        uint8_t owner;
        bool dead;
        bool detached;
        uint8_t age; // 0 = baby (unselectable), 1 = adult
        bool leader;
    };
    auto is_adult = [](const Member& m) { return !m.dead && !m.detached && m.age != 0; };

    // TCV-07a: 3-player Tribal with 2 adults (P0, P1) + 1 baby owned by P2:
    // Counting only living adults grants P2 Shared Chieftain fallback (unlike baby-inclusive counts).
    {
        std::vector<Member> tribe = {
            {1, 0, false, false, 1, true},
            {2, 1, false, false, 1, false},
            {3, 2, false, false, 0, false}, // baby owned by P2
        };
        size_t total_adults = 0, p2_adults = 0;
        for (const auto& m : tribe) {
            if (!is_adult(m))
                continue;
            total_adults++;
            if (m.owner == 2)
                p2_adults++;
        }
        CHECK(total_adults == 2 && p2_adults == 0);
        CHECK(allow_shared_chieftain(false, total_adults, 3, p2_adults, 0));
        CHECK(allow_shared_chieftain(false, total_adults, 3, p2_adults, 1));
        // Old bug check: counting the baby gave total=3, own=1 -> denied Shared Chieftain!
        CHECK(!allow_shared_chieftain(false, 3, 3, 1, 0));
    }

    // TCV-07b: member_balance over living adults only never deals a baby to a joining 3rd player.
    {
        std::vector<Member> tribe = {
            {10, 0, false, false, 1, true},  // leader adult
            {11, 0, false, false, 1, false}, // plain adult
            {12, 0, false, false, 1, false}, // plain adult
            {13, 0, false, false, 0, false}, // baby
            {14, 0, false, false, 0, false}, // baby
        };
        std::vector<uint8_t> players{0, 1, 2};
        std::map<uint8_t, std::vector<int>> by;
        size_t total_adults = 0;
        for (const auto& m : tribe)
            if (is_adult(m)) {
                by[m.owner].push_back(m.id);
                total_adults++;
            }
        auto moves = balance(by, players, total_adults, [](int) { return true; }, [](int id) { return id == 10; });
        CHECK(moves.size() == 2 && by[0].size() == 1 && by[1].size() == 1 && by[2].size() == 1);
        for (const auto& [mid, dst] : moves) {
            CHECK(mid == 11 || mid == 12); // only controllable plain adults moved, never babies 13/14 or leader 10
            (void)dst;
        }
    }

    // TCV-07c: rebalance_zero_member_players over living adults only:
    // - Never transfers a baby from a 1-adult+1-baby player to a 0-adult player.
    // - Transfers a spare plain adult to a player who only owns a baby.
    // - Maturation (age 0 -> 1) increases living_adults and assigns the new adult to a 0-adult player.
    {
        std::vector<uint8_t> p3{0, 1, 2};
        // P0 has 1 adult (leader) + 1 baby, P1 has 1 adult, P2 has 0 adults -> no adult to spare, baby must NOT move.
        std::vector<Member> no_spare = {
            {10, 0, false, false, 1, true},
            {11, 0, false, false, 0, false}, // baby
            {12, 1, false, false, 1, false},
        };
        std::map<uint8_t, std::vector<int>> living_adults;
        for (uint8_t p : p3)
            living_adults[p];
        for (const auto& m : no_spare)
            if (is_adult(m))
                living_adults[m.owner].push_back(m.id);
        auto mv0 = rebalance_zero_member_players(living_adults, p3, [](int) { return true; }, [](int id) { return id == 10; });
        CHECK(mv0.empty()); // baby 11 is NOT transferred

        // Baby 11 matures into an adult -> living_adults grows 2 -> 3, immediately transferring adult 11 to P2!
        no_spare[1].age = 1;
        living_adults.clear();
        for (uint8_t p : p3)
            living_adults[p];
        for (const auto& m : no_spare)
            if (is_adult(m))
                living_adults[m.owner].push_back(m.id);
        auto mv1 = rebalance_zero_member_players(living_adults, p3, [](int) { return true; }, [](int id) { return id == 10; });
        CHECK(mv1.size() == 1 && mv1[0].first == 11 && mv1[0].second == 2);

        // P2 owns only a baby while P0 has 2 adults (leader + plain) -> P2 still gets the spare adult from P0.
        std::vector<Member> baby_only_p2 = {
            {20, 0, false, false, 1, true},
            {21, 0, false, false, 1, false},
            {22, 1, false, false, 1, false},
            {23, 2, false, false, 0, false}, // P2's only member is a baby
        };
        living_adults.clear();
        for (uint8_t p : p3)
            living_adults[p];
        for (const auto& m : baby_only_p2)
            if (is_adult(m))
                living_adults[m.owner].push_back(m.id);
        auto mv2 = rebalance_zero_member_players(living_adults, p3, [](int) { return true; }, [](int id) { return id == 20; });
        CHECK(mv2.size() == 1 && mv2[0].first == 21 && mv2[0].second == 2);
    }

    // TCV-08: Shared Chieftain player receives social session (Pass 1 performer & Pass 2 nearby) and instrument slots 3..5.
    {
        // 4 players, 3 living adults (owners 0, 1, 2), P3 has 0 adults -> P3 shares owner 0's Chieftain
        const bool p3_shares_p0 = allow_shared_chieftain(false, 3, 4, 0, 0);
        CHECK(p3_shares_p0);
        // Pass 1: P0 is performing -> P3 matches via shared chieftain -> session active -> instrument slots 3..5 enabled!
        const bool pass1_match = (0 == 3) || p3_shares_p0;
        CHECK(pass1_match);
        CHECK(tribe_social_ability_status(true, pass1_match, true, true, true) == 0u);
        // Without Shared Chieftain match, session stayed inactive (status 1 = disabled)
        CHECK(tribe_social_ability_status(true, false, true, true, true) == 1u);
    }
}

// ---- Production shared.cpp harness (BUG-2209, BUG-2208, BUG-2201) ----
namespace fix {
bool reg(const char*, const char*, bool*, const char*, bool) { return true; }
} // namespace fix

struct SkMod {};
constexpr int SK_INFO = 1;
struct SkHost {
    std::deque<std::pair<void (*)(void*), void*>> queue;
    double now = 1.0;
    uintptr_t add_food_sym = 1;
    void run_outside_frame(void (*fn)(void*), void* ud) const
    {
        const_cast<SkHost*>(this)->queue.push_back({fn, ud});
    }
    void flush_outside_frame()
    {
        auto q = std::move(queue);
        queue.clear();
        for (auto& [fn, ud] : q)
            fn(ud);
    }
    uintptr_t sym(const char* name) const
    {
        if (name && strcmp(name, "SporeCoop::cTribe_AddFood") == 0)
            return add_food_sym;
        return 0;
    }
    double time_seconds() const { return now; }
    void log(SkMod*, int, const char*, ...) const {}
};

namespace net {
enum class Role { None, Host, Client };
struct Session {
    Role who = Role::Host;
    uint8_t self_id = 0;
    bool is_conn = true;
    std::map<uint8_t, std::string> names;
    struct SentRes {
        wire::shared_res::Res msg;
    };
    struct SentAdd {
        wire::shared_res::ResAdd msg;
    };
    std::vector<SentRes> sent_res;
    std::vector<SentAdd> sent_add;

    Role role() const { return who; }
    bool connected() const { return is_conn; }
    uint8_t my_id() const { return self_id; }
    std::string name_of(uint8_t id) const
    {
        auto it = names.find(id);
        return it != names.end() ? it->second : ("player" + std::to_string(id));
    }
    void send_reliable_to(int, uint8_t type, const Writer& w)
    {
        if (type == MSG_RES_ADD) {
            Reader rd(w.data.data(), w.size());
            wire::shared_res::ResAdd m;
            if (m.read(rd))
                sent_add.push_back({m});
        }
    }
    void broadcast_reliable(uint8_t type, const Writer& w)
    {
        if (type == MSG_RES) {
            Reader rd(w.data.data(), w.size());
            wire::shared_res::Res m;
            if (m.read(rd))
                sent_res.push_back({m});
        }
    }
};
} // namespace net

namespace modes {
constexpr uint32_t kCell = 0x1654C00, kCreature = 0x1654C01, kTribe = 0x1654C02, kCiv = 0x1654C04,
                   kSpace = 0x1654C05, kEdit = 0x1654C06, kLoad = 0x1654C08, kScenario = 0x1654C10,
                   kEditor = 0x00DBDBA1, kMenu = 0x2CCD1D2;
static uint32_t g_test_world = 100;
static uint32_t current_world() { return g_test_world; }
} // namespace modes

namespace game {
static uint32_t g_test_mode = modes::kTribe;
static uint32_t g_test_tribe_epoch = 9;
static int g_test_visuals_calls = 0;
static uint32_t mode_id() { return g_test_mode; }
static uint32_t stage_epoch(uint32_t mode) { return mode == modes::kTribe ? g_test_tribe_epoch : 1; }
static void tribe_food_visuals(void*, float) { g_test_visuals_calls++; }
} // namespace game

namespace own_world {
static bool peer_elsewhere(uint8_t) { return false; }
} // namespace own_world
namespace rivalry {
static bool merge_pending() { return false; }
} // namespace rivalry
namespace spaceext {
static bool rivals() { return false; }
} // namespace spaceext
namespace spacerivals {
static bool active() { return false; }
} // namespace spacerivals
namespace civ_wallet {
static bool guest_own_money() { return false; }
} // namespace civ_wallet
namespace rivals {
static bool active_in_mode(uint32_t) { return false; }
} // namespace rivals
namespace coop_core {
static bool guest_elsewhere() { return false; }
static bool guest_space_other() { return false; }
} // namespace coop_core

struct SharedTestBundle {
    float pad[77];
    float value;
};
static_assert(offsetof(SharedTestBundle, value) == 0x134);

namespace shared_test {
static SkHost host;
static SkMod mod;
static SharedTestBundle bundle{};
static float* bundle_ptr = reinterpret_cast<float*>(&bundle);
static bool bundle_exists = false;
static bool tribe_available = true;
static float civ_wealth = 1000.f;
static int space_wealth = 1000;
static int add_food_calls = 0;
static int add_food_in_non_tribe = 0;
} // namespace shared_test

namespace skg {
static bool readable(const void*, size_t) { return true; }
template <class T>
static T thiscall(uintptr_t, void*, int n)
{
    shared_test::add_food_calls++;
    if (game::g_test_mode != modes::kTribe)
        shared_test::add_food_in_non_tribe++;
    shared_test::bundle_exists = true;
    shared_test::bundle.value += (float)n;
}
} // namespace skg

namespace shared {
static const SkHost* H = &shared_test::host;
static SkMod* M = &shared_test::mod;
static uintptr_t S(const char* n) { return H ? H->sym(n) : 0; }
static void* player_tribe() { return shared_test::tribe_available ? &shared_test::bundle : nullptr; }
static bool food_bundles(void*, float**& b, float**& e)
{
    b = &shared_test::bundle_ptr;
    e = b + (shared_test::bundle_exists ? 1 : 0);
    return true;
}
static float* civ_money() { return &shared_test::civ_wealth; }
static int* space_money() { return &shared_test::space_wealth; }
} // namespace shared

#define SHARED_CORE_ONLY
#include "shared.cpp"
#undef SHARED_CORE_ONLY

static void shared_test_reset(uint32_t epoch = 9, uint32_t world = 100)
{
    shared_test::host.queue.clear();
    shared_test::host.now = 1.0;
    shared_test::host.add_food_sym = 1;
    shared_test::bundle = {};
    shared_test::bundle_exists = false;
    shared_test::tribe_available = true;
    shared_test::civ_wealth = 1000.f;
    shared_test::space_wealth = 1000;
    shared_test::add_food_calls = 0;
    shared_test::add_food_in_non_tribe = 0;
    game::g_test_mode = modes::kTribe;
    game::g_test_tribe_epoch = epoch;
    game::g_test_visuals_calls = 0;
    modes::g_test_world = world;
    shared::init(&shared_test::host, &shared_test::mod);
    shared::set_feed(nullptr);
    lifecycle::Ctx c;
    c.event = lifecycle::kSessionEnd;
    lifecycle::fire(c, true);
    shared::g_res[0].gained = 0;
    shared::g_res[0].spent = 0;
    for (auto& r : shared::g_res)
        r.last_send = 0;
    shared::g_owed_paid = 0;
    shared::g_food_created = 0;
    shared::g_causes_shown = 0;
    shared::g_food_pending_queued = false;
    shared::g_food_vis_queued = false;
    shared::g_mode = modes::kTribe;
    shared::g_last_stage_mode = modes::kTribe;
}

static void shared_send_food_add(net::Session& s, uint8_t from, double delta, uint32_t seq)
{
    net::Writer w;
    wire::shared_res::ResAdd m;
    m.id = 1;
    m.v = delta;
    m.has_seq = true;
    m.seq = seq;
    m.write(w);
    net::Reader rd(w.data.data(), w.size());
    shared::on_message(s, net::MSG_RES_ADD, from, rd);
}

static bool shared_last_ack(const net::Session& s, uint8_t pid, uint32_t& out)
{
    if (s.sent_res.empty())
        return false;
    for (auto [id, seq] : s.sent_res.back().msg.acks) {
        if (id == pid) {
            out = seq;
            return true;
        }
    }
    return false;
}

static void test_bug2209_host_food_editor_suspend()
{
    printf("BUG-2209: host deferred Tribe food across editor visit, extra contribution, retry, and world change\n");

    // 1. Adjacent control: normal Tribe deferred bundle creation publishes 20 once with ack=1 and no host self-cause.
    {
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Host;
        s.self_id = 0;
        // Prime initial synced=0 broadcast so host_own_cause is active on the next broadcast.
        shared::tick(s, modes::kTribe, 1.0, false);
        CHECK(s.sent_res.size() == 1 && std::fabs(s.sent_res.back().msg.v - 0.0) < 1e-6);
        s.sent_res.clear();

        shared_send_food_add(s, 1, 20.0, 1);
        shared::tick(s, modes::kTribe, 1.5, false);
        CHECK(s.sent_res.empty()); // never publish ack before deferred creation completes
        shared_test::host.flush_outside_frame();
        CHECK(shared_test::bundle_exists && std::fabs(shared_test::bundle.value - 20.0f) < 1e-4f);
        shared::tick(s, modes::kTribe, 2.0, false);
        uint32_t ack = 0;
        CHECK(s.sent_res.size() == 1);
        CHECK(std::fabs(s.sent_res.back().msg.v - 20.0) < 1e-6);
        CHECK(shared_last_ack(s, 1, ack) && ack == 1);
        CHECK(std::fabs(shared::g_res[0].owed) < 1e-6);
        for (auto [pid, c] : s.sent_res.back().msg.causes)
            CHECK(pid != 0); // no bogus host self-cause
    }

    // 2. Regression: enter Editor before deferred creation runs, return to the same Tribe epoch, retry -> total 20, ack 1.
    {
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Host;
        s.self_id = 0;
        shared::tick(s, modes::kTribe, 1.0, false);
        s.sent_res.clear();

        shared_send_food_add(s, 1, 20.0, 1);
        shared::tick(s, modes::kTribe, 1.5, false);
        CHECK(s.sent_res.empty());

        // Host enters editor (same Tribe epoch 9, same world 100) before outside-frame task runs.
        game::g_test_mode = modes::kEditor;
        shared_test::host.flush_outside_frame();
        CHECK(shared_test::add_food_in_non_tribe == 0);
        CHECK(!shared_test::bundle_exists);
        shared::tick(s, modes::kEditor, 2.0, false);
        CHECK(s.sent_res.empty());

        // Return to the very same Tribe epoch 9.
        game::g_test_mode = modes::kTribe;
        shared::tick(s, modes::kTribe, 2.5, false);
        // Must NOT broadcast total=0, ack=1 before the retried creation finishes.
        CHECK(s.sent_res.empty());
        shared_test::host.flush_outside_frame();
        CHECK(shared_test::bundle_exists && std::fabs(shared_test::bundle.value - 20.0f) < 1e-4f);
        shared::tick(s, modes::kTribe, 3.0, false);
        uint32_t ack = 0;
        CHECK(s.sent_res.size() == 1);
        CHECK(std::fabs(s.sent_res.back().msg.v - 20.0) < 1e-6);
        CHECK(shared_last_ack(s, 1, ack) && ack == 1);
        CHECK(std::fabs(shared::g_res[0].owed) < 1e-6);
    }

    // 3. Regression: second contribution arrives while pending AND while suspended in editor (even if tribe stays readable).
    {
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Host;
        s.self_id = 0;
        shared::tick(s, modes::kTribe, 1.0, false);
        s.sent_res.clear();

        shared_send_food_add(s, 1, 20.0, 1);
        shared_send_food_add(s, 1, 10.0, 2); // arrives while deferred creation is active
        game::g_test_mode = modes::kEditor;
        shared_test::host.flush_outside_frame();
        shared::tick(s, modes::kEditor, 2.0, false);
        // Another contribution arrives while host is in editor with player_tribe() still readable.
        shared_send_food_add(s, 1, 15.0, 3);
        CHECK(shared_test::add_food_in_non_tribe == 0);
        CHECK(s.sent_res.empty());

        // Return to same Tribe epoch; first retry hits editor again, second retry completes in Tribe.
        game::g_test_mode = modes::kTribe;
        shared::tick(s, modes::kTribe, 3.0, false);
        CHECK(s.sent_res.empty());
        game::g_test_mode = modes::kEditor;
        shared_test::host.flush_outside_frame();
        CHECK(shared_test::add_food_in_non_tribe == 0);

        game::g_test_mode = modes::kTribe;
        shared::tick(s, modes::kTribe, 4.0, false);
        CHECK(s.sent_res.empty());
        shared_test::host.flush_outside_frame();
        CHECK(shared_test::bundle_exists && std::fabs(shared_test::bundle.value - 45.0f) < 1e-4f);
        shared::tick(s, modes::kTribe, 4.5, false);
        uint32_t ack = 0;
        CHECK(s.sent_res.size() == 1);
        CHECK(std::fabs(s.sent_res.back().msg.v - 45.0) < 1e-6);
        CHECK(shared_last_ack(s, 1, ack) && ack == 3);
        CHECK(std::fabs(shared::g_res[0].owed) < 1e-6);
    }

    // 4. Regression: editor visit without intermediate editor tick preserves host_own_cause == 0 (never double-counted).
    {
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Host;
        s.self_id = 0;
        shared::tick(s, modes::kTribe, 1.0, false);
        s.sent_res.clear();

        shared_send_food_add(s, 1, 30.0, 1);
        game::g_test_mode = modes::kEditor;
        shared_test::host.flush_outside_frame();
        game::g_test_mode = modes::kTribe;
        shared::tick(s, modes::kTribe, 2.0, false);
        CHECK(s.sent_res.empty());
        shared_test::host.flush_outside_frame();
        shared::tick(s, modes::kTribe, 2.5, false);
        uint32_t ack = 0;
        CHECK(s.sent_res.size() == 1);
        CHECK(std::fabs(s.sent_res.back().msg.v - 30.0) < 1e-6);
        CHECK(shared_last_ack(s, 1, ack) && ack == 1);
        for (auto [pid, c] : s.sent_res.back().msg.causes)
            CHECK(pid != 0); // r.applied counted 30 once, not 60 (which would emit fake host -30 spend)
    }

    // 5. Control: true world change cancels pending/owed food deliberately (both WORLD_STATE and epoch/world change).
    {
        // 5a: WORLD_STATE cancels suspended owed food before entering new world.
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Host;
        s.self_id = 0;
        shared_send_food_add(s, 1, 20.0, 1);
        game::g_test_mode = modes::kEditor;
        shared_test::host.flush_outside_frame();
        lifecycle::Ctx wc;
        wc.event = lifecycle::kWorldChange;
        lifecycle::fire(wc, true);
        game::g_test_mode = modes::kTribe;
        game::g_test_tribe_epoch = 10;
        modes::g_test_world = 200;
        shared::tick(s, modes::kTribe, 2.0, false);
        shared_test::host.flush_outside_frame();
        CHECK(!shared_test::bundle_exists && std::fabs(shared_test::bundle.value) < 1e-4f);
        CHECK(std::fabs(shared::g_res[0].owed) < 1e-6);

        // 5b: epoch increments before callback runs -> cancelled directly without moving to owed.
        shared_test_reset(9, 100);
        s.sent_res.clear();
        shared_send_food_add(s, 1, 20.0, 1);
        game::g_test_tribe_epoch = 10;
        shared_test::host.flush_outside_frame();
        CHECK(!shared_test::bundle_exists && std::fabs(shared::g_res[0].owed) < 1e-6);

        // 5c: editor -> reload same save CRC (100) with new epoch (10) drops stale owed even without WORLD_STATE.
        shared_test_reset(9, 100);
        s.sent_res.clear();
        shared_send_food_add(s, 1, 20.0, 1);
        game::g_test_mode = modes::kEditor;
        shared_test::host.flush_outside_frame();
        game::g_test_mode = modes::kTribe;
        game::g_test_tribe_epoch = 10;
        shared::tick(s, modes::kTribe, 2.0, false);
        shared_test::host.flush_outside_frame();
        CHECK(!shared_test::bundle_exists && std::fabs(shared::g_res[0].owed) < 1e-6);

        // 5d: failed AddFood symbol with g_owed_fix off must NOT acknowledge unapplied food.
        shared_test_reset(9, 100);
        s.sent_res.clear();
        shared_test::host.add_food_sym = 0;
        shared::g_owed_fix = false;
        shared_send_food_add(s, 1, 20.0, 1);
        CHECK(shared::g_res[0].acked.empty());
        CHECK(std::fabs(shared::g_res[0].owed) < 1e-6);
        shared::g_owed_fix = true;
        shared_test::host.add_food_sym = 1;
    }
}

static void shared_send_food_total(net::Session& s, double total,
                                   const std::vector<std::pair<uint8_t, uint32_t>>& acks = {})
{
    net::Writer w;
    wire::shared_res::Res m;
    m.id = 1;
    m.v = total;
    m.has_acks = true;
    m.acks = acks;
    m.write(w);
    net::Reader rd(w.data.data(), w.size());
    shared::on_message(s, net::MSG_RES, 0, rd);
}

static void test_bug2208_guest_batched_food_totals()
{
    printf("BUG-2208: guest batched/split food totals before bundle creation and real outstanding purchases\n");

    auto run_pair = [](bool split, double first, double second, double expect_food) {
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Client;
        s.self_id = 1;

        shared_send_food_total(s, first);
        CHECK(!shared_test::bundle_exists);
        if (split)
            shared_test::host.flush_outside_frame();
        shared_send_food_total(s, second);
        shared::tick(s, modes::kTribe, 1.0, false);
        shared_test::host.flush_outside_frame();
        shared::tick(s, modes::kTribe, 2.0, false);

        CHECK(std::fabs(shared_test::bundle.value - (float)expect_food) < 1e-4f);
        CHECK(s.sent_add.empty());
        if (!split && expect_food == 0.0)
            CHECK(!shared_test::bundle_exists);
    };

    // 1-4. Split (controls) and batched (regressions): 20->25, 20->0, 20->20, 20->12.
    run_pair(true, 20.0, 25.0, 25.0);
    run_pair(false, 20.0, 25.0, 25.0);
    run_pair(true, 20.0, 0.0, 0.0);
    run_pair(false, 20.0, 0.0, 0.0);
    run_pair(true, 20.0, 20.0, 20.0);
    run_pair(false, 20.0, 20.0, 20.0);
    run_pair(false, 20.0, 12.0, 12.0);

    // 5a. Control: real unsent local spend that emptied the container survives batched 20->25 once (no double spend).
    {
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Client;
        s.self_id = 1;
        shared_test::bundle_exists = true;
        shared_test::bundle.value = 10.0f;
        shared_send_food_total(s, 10.0);
        CHECK(std::fabs(shared_test::bundle.value - 10.0f) < 1e-4f);

        // Guest spends its last 10 food locally, emptying the bundle container before tick() samples.
        shared_test::bundle_exists = false;
        shared_test::bundle.value = 0.0f;

        // Two host totals arrive before guest bundle creation runs (host has not seen the -10 yet).
        shared_send_food_total(s, 20.0);
        shared_send_food_total(s, 25.0);
        shared::tick(s, modes::kTribe, 1.0, false);
        shared_test::host.flush_outside_frame();
        shared::tick(s, modes::kTribe, 2.0, false);

        CHECK(shared_test::bundle_exists && std::fabs(shared_test::bundle.value - 15.0f) < 1e-4f);
        CHECK(s.sent_add.size() == 1);
        if (!s.sent_add.empty())
            CHECK(std::fabs(s.sent_add[0].msg.v - (-10.0)) < 1e-6);
    }

    // 5b. Control: real in-flight spend survives batched 20->25 and clears when host acknowledges it.
    {
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Client;
        s.self_id = 1;
        shared_test::bundle_exists = true;
        shared_test::bundle.value = 10.0f;
        shared_send_food_total(s, 10.0);

        // Guest spends 10 and reports it in-flight (seq=1).
        shared_test::bundle_exists = false;
        shared_test::bundle.value = 0.0f;
        shared::tick(s, modes::kTribe, 1.0, false);
        CHECK(s.sent_add.size() == 1);
        uint32_t seq1 = 0;
        if (!s.sent_add.empty()) {
            CHECK(std::fabs(s.sent_add[0].msg.v - (-10.0)) < 1e-6);
            seq1 = s.sent_add[0].msg.seq;
        }
        s.sent_add.clear();

        // Batched unacked totals 20 then 25 keep the in-flight -10 without sending a duplicate spend.
        shared_send_food_total(s, 20.0);
        shared_send_food_total(s, 25.0);
        shared::tick(s, modes::kTribe, 1.5, false);
        shared_test::host.flush_outside_frame();
        shared::tick(s, modes::kTribe, 2.0, false);
        CHECK(shared_test::bundle_exists && std::fabs(shared_test::bundle.value - 15.0f) < 1e-4f);
        CHECK(s.sent_add.empty());
        CHECK(shared::g_res[0].led.in_flight.size() == 1);

        // Host finally acks seq1 with total 15.
        shared_send_food_total(s, 15.0, {{1, seq1}});
        shared::tick(s, modes::kTribe, 2.5, false);
        CHECK(std::fabs(shared_test::bundle.value - 15.0f) < 1e-4f);
        CHECK(shared::g_res[0].led.in_flight.empty());
        CHECK(s.sent_add.empty());
    }

    // 5c. Control: in-flight spend + batched 20->5 (shown floors <= 0) cancels pending creation and keeps in-flight.
    {
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Client;
        s.self_id = 1;
        shared_test::bundle_exists = true;
        shared_test::bundle.value = 10.0f;
        shared_send_food_total(s, 10.0);
        shared_test::bundle_exists = false;
        shared_test::bundle.value = 0.0f;
        shared::tick(s, modes::kTribe, 1.0, false);
        CHECK(s.sent_add.size() == 1);
        s.sent_add.clear();

        shared_send_food_total(s, 20.0); // shown = 10 (deferred)
        shared_send_food_total(s, 5.0);  // shown = -5 (cancels pending creation)
        shared_test::host.flush_outside_frame();
        shared::tick(s, modes::kTribe, 2.0, false);
        CHECK(!shared_test::bundle_exists && std::fabs(shared_test::bundle.value) < 1e-4f);
        CHECK(shared::g_res[0].led.in_flight.size() == 1);
        CHECK(s.sent_add.empty());
    }

    // 6. Control: guest enters editor while deferred GuestTarget(20) is pending, returns to same epoch -> no phantom spend.
    {
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Client;
        s.self_id = 1;
        shared_send_food_total(s, 20.0);
        game::g_test_mode = modes::kEditor;
        shared_test::host.flush_outside_frame();
        CHECK(!shared_test::bundle_exists && shared_test::add_food_in_non_tribe == 0);
        shared::tick(s, modes::kEditor, 1.5, false);

        game::g_test_mode = modes::kTribe;
        shared::tick(s, modes::kTribe, 2.0, false);
        CHECK(s.sent_add.empty());
        shared_test::host.flush_outside_frame();
        shared::tick(s, modes::kTribe, 2.5, false);
        CHECK(shared_test::bundle_exists && std::fabs(shared_test::bundle.value - 20.0f) < 1e-4f);
        CHECK(s.sent_add.empty());
    }

    // 7. Control: real local earning while GuestTarget(20) is pending is folded once and cancels stale deferral.
    {
        shared_test_reset(9, 100);
        net::Session s;
        s.who = net::Role::Client;
        s.self_id = 1;
        shared_send_food_total(s, 20.0);
        // Guest locally gathers +4 (creating a bundle) before food_add_task runs, then host sends 25.
        shared_test::bundle_exists = true;
        shared_test::bundle.value = 4.0f;
        shared_send_food_total(s, 25.0);
        shared_test::host.flush_outside_frame();
        shared::tick(s, modes::kTribe, 1.0, false);
        CHECK(std::fabs(shared_test::bundle.value - 29.0f) < 1e-4f);
        CHECK(s.sent_add.size() == 1);
        if (!s.sent_add.empty())
            CHECK(std::fabs(s.sent_add[0].msg.v - 4.0) < 1e-6);
    }
}

static void shared_send_res_add(net::Session& s, uint8_t res_id, uint8_t from, double delta, uint32_t seq)
{
    net::Writer w;
    wire::shared_res::ResAdd m;
    m.id = res_id;
    m.v = delta;
    m.has_seq = true;
    m.seq = seq;
    m.write(w);
    net::Reader rd(w.data.data(), w.size());
    shared::on_message(s, net::MSG_RES_ADD, from, rd);
}

static void shared_send_res_total(net::Session& s, uint8_t res_id, double total,
                                  const std::vector<std::pair<uint8_t, uint32_t>>& acks = {},
                                  const std::vector<std::pair<uint8_t, double>>& causes = {})
{
    net::Writer w;
    wire::shared_res::Res m;
    m.id = res_id;
    m.v = total;
    m.has_acks = true;
    m.acks = acks;
    m.has_causes = !causes.empty();
    m.causes = causes;
    m.write(w);
    net::Reader rd(w.data.data(), w.size());
    shared::on_message(s, net::MSG_RES, 0, rd);
}

static void test_bug2201_shared_notice_slot_reuse()
{
    printf("BUG-2201: shared spending notices retire departing slot attribution and throttle before reuse\n");

    // 1. Regression: A spends 25 (shown) + 40 (throttled) in slot 1, leaves, B reuses slot 1 and spends 60 ->
    // B's genuine 60 notice appears immediately without A's 40 or A's throttle, and balance stays 875.
    {
        shared_test_reset(9, 100);
        game::g_test_mode = modes::kCiv;
        shared::g_mode = modes::kCiv;
        shared::g_last_stage_mode = modes::kCiv;
        shared_test::civ_wealth = 1000.f;

        net::Session s;
        s.who = net::Role::Host;
        s.self_id = 0;
        s.names[0] = "Host";
        s.names[1] = "First";
        std::vector<std::string> events;
        shared::set_feed([&](const std::string& msg) { events.push_back(msg); });

        shared::tick(s, modes::kCiv, 0.5, false);
        shared_send_res_add(s, 2, 1, -25.0, 1);
        shared::tick(s, modes::kCiv, 1.0, false);
        CHECK(events.size() == 1 && events[0] == "First spent 25 money (shared)");
        CHECK(std::fabs(shared_test::civ_wealth - 975.f) < 1e-3f);

        shared_send_res_add(s, 2, 1, -40.0, 2);
        shared::tick(s, modes::kCiv, 2.0, false);
        CHECK(events.size() == 1); // throttled within 10 s
        CHECK(std::fabs(shared_test::civ_wealth - 935.f) < 1e-3f);

        // Player A leaves slot 1; replacement B joins slot 1 within 10 s.
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1, 10));
        CHECK(shared::g_res[1].acked.empty());
        s.names[1] = "Second";
        shared::on_player_join(net::Role::Host);
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1, 11));

        shared_send_res_add(s, 2, 1, -60.0, 1);
        shared::tick(s, modes::kCiv, 3.0, false);
        CHECK(std::fabs(shared_test::civ_wealth - 875.f) < 1e-3f);
        // Throttle was retired too: B's genuine 60 notice appears right away at t=3, never 100.
        CHECK(events.size() == 2);
        if (events.size() >= 2)
            CHECK(events[1] == "Second spent 60 money (shared)");
        shared::tick(s, modes::kCiv, 12.0, false);
        CHECK(events.size() == 2);
        for (const auto& ev : events)
            CHECK(ev.find("100") == std::string::npos);
    }

    // 2. Control: replacement B in a different slot (slot 2) still gets its genuine 60 notice and exact balance.
    {
        shared_test_reset(9, 100);
        game::g_test_mode = modes::kCiv;
        shared::g_mode = modes::kCiv;
        shared::g_last_stage_mode = modes::kCiv;
        shared_test::civ_wealth = 1000.f;

        net::Session s;
        s.who = net::Role::Host;
        s.self_id = 0;
        s.names[0] = "Host";
        s.names[1] = "First";
        std::vector<std::string> events;
        shared::set_feed([&](const std::string& msg) { events.push_back(msg); });

        shared::tick(s, modes::kCiv, 0.5, false);
        shared_send_res_add(s, 2, 1, -25.0, 1);
        shared::tick(s, modes::kCiv, 1.0, false);
        shared_send_res_add(s, 2, 1, -40.0, 2);
        shared::tick(s, modes::kCiv, 2.0, false);
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1, 10));
        s.names[2] = "Second";
        shared::on_player_join(net::Role::Host);
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerJoin, 2, 11));

        shared_send_res_add(s, 2, 2, -60.0, 1);
        shared::tick(s, modes::kCiv, 3.0, false);
        shared::tick(s, modes::kCiv, 12.0, false);
        CHECK(std::fabs(shared_test::civ_wealth - 875.f) < 1e-3f);
        CHECK(events.size() == 2);
        if (events.size() >= 2) {
            CHECK(events[0] == "First spent 25 money (shared)");
            CHECK(events[1] == "Second spent 60 money (shared)");
        }
    }

    // 3a. Regression (Host wire r.causes): A spends 40 and leaves before Host broadcasts -> balance stays 960,
    // no stale pid=1 cause goes on the wire, and host_own_cause stays 0 (no fake host spend).
    {
        shared_test_reset(9, 100);
        game::g_test_mode = modes::kCiv;
        shared::g_mode = modes::kCiv;
        shared::g_last_stage_mode = modes::kCiv;
        shared_test::civ_wealth = 1000.f;

        net::Session s;
        s.who = net::Role::Host;
        s.self_id = 0;
        s.names[0] = "Host";
        s.names[1] = "First";
        shared::tick(s, modes::kCiv, 0.5, false);
        s.sent_res.clear();

        shared_send_res_add(s, 2, 1, -40.0, 1);
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1, 10));
        shared::tick(s, modes::kCiv, 1.0, false);
        CHECK(s.sent_res.size() == 1);
        if (!s.sent_res.empty()) {
            CHECK(std::fabs(s.sent_res.back().msg.v - 960.0) < 1e-6);
            CHECK(s.sent_res.back().msg.causes.empty());
        }
    }

    // 3b. Regression (Guest observer + late wire cause during vacancy + ledger untouched):
    // Guest C (slot 2) keeps its own pending/in-flight ledger intact across slot 1 leave/join, retires A's pending
    // and late vacant-slot causes before B joins slot 1, and shows B's genuine 60 notice immediately.
    {
        shared_test_reset(9, 100);
        game::g_test_mode = modes::kCiv;
        shared::g_mode = modes::kCiv;
        shared::g_last_stage_mode = modes::kCiv;
        shared_test::civ_wealth = 1000.f;

        net::Session s;
        s.who = net::Role::Client;
        s.self_id = 2;
        s.names[0] = "Host";
        s.names[1] = "First";
        s.names[2] = "Observer";
        std::vector<std::string> events;
        shared::set_feed([&](const std::string& msg) { events.push_back(msg); });

        shared_send_res_total(s, 2, 1000.0);
        // Observer makes its own local spend of -50 (kept in ledger across slot 1 churn).
        shared_test::civ_wealth = 950.f;
        shared::tick(s, modes::kCiv, 0.8, false);
        CHECK(s.sent_add.size() == 1 && std::fabs(s.sent_add[0].msg.v - (-50.0)) < 1e-6);
        CHECK(shared::g_res[1].led.in_flight.size() == 1);

        shared_send_res_total(s, 2, 975.0, {}, {{1, -25.0}});
        shared::tick(s, modes::kCiv, 1.0, false);
        CHECK(events.size() == 1 && events[0] == "First spent 25 money (shared)");

        shared_send_res_total(s, 2, 935.0, {}, {{1, -40.0}});
        shared::tick(s, modes::kCiv, 2.0, false);
        CHECK(events.size() == 1);

        // A leaves slot 1; a late host total still mentioning slot 1 arrives during vacancy; then B joins slot 1.
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1, 10));
        shared_send_res_total(s, 2, 905.0, {}, {{1, -30.0}});
        s.names[1] = "Second";
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1, 11));

        // B spends 60 in slot 1.
        shared_send_res_total(s, 2, 845.0, {}, {{1, -60.0}});
        shared::tick(s, modes::kCiv, 3.0, false);
        shared::tick(s, modes::kCiv, 12.0, false);
        CHECK(events.size() == 2);
        if (events.size() >= 2)
            CHECK(events[1] == "Second spent 60 money (shared)");
        // Observer's own in-flight -50 ledger entry and local display balance (845 - 50 = 795) stay intact!
        CHECK(shared::g_res[1].led.in_flight.size() == 1);
        CHECK(std::fabs(shared_test::civ_wealth - 795.f) < 1e-3f);
    }

    // 4. Control: direct slot reuse via kPlayerJoin (without kPlayerLeave) still retires stale attribution & throttle.
    {
        shared_test_reset(9, 100);
        game::g_test_mode = modes::kCiv;
        shared::g_mode = modes::kCiv;
        shared::g_last_stage_mode = modes::kCiv;
        shared_test::civ_wealth = 1000.f;

        net::Session s;
        s.who = net::Role::Host;
        s.self_id = 0;
        s.names[0] = "Host";
        s.names[1] = "First";
        std::vector<std::string> events;
        shared::set_feed([&](const std::string& msg) { events.push_back(msg); });

        shared::tick(s, modes::kCiv, 0.5, false);
        shared_send_res_add(s, 2, 1, -25.0, 1);
        shared::tick(s, modes::kCiv, 1.0, false);
        shared_send_res_add(s, 2, 1, -40.0, 2);
        shared::tick(s, modes::kCiv, 2.0, false);

        s.names[1] = "Second";
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1, 20));
        shared_send_res_add(s, 2, 1, -60.0, 3);
        shared::tick(s, modes::kCiv, 3.0, false);
        shared::tick(s, modes::kCiv, 12.0, false);
        CHECK(events.size() == 2);
        if (events.size() >= 2)
            CHECK(events[1] == "Second spent 60 money (shared)");
    }
}

static void test_bug2160_together_baby_slot_reuse()
{
    printf("BUG-2160: Tribe Together baby buys and unmatched newborns tied to buyer incarnation\n");

    struct SimHost {
        TogetherBabyState babies;
        int32_t food = 40;
        std::map<uint8_t, char> roster{{0, 'H'}};
        std::map<uint8_t, uint32_t> serials{{0, 1}};
        std::vector<std::pair<char, uint8_t>> births; // (occupant, slot)
        std::vector<std::pair<char, void*>> claims;
        int phantom_births = 0;
        int child_seq = 0;
        int child_tokens[32]{};

        void join(uint8_t id, char occ, uint32_t serial)
        {
            roster[id] = occ;
            serials[id] = serial;
            babies.on_player_join(id, serial, [](uint8_t, uint32_t, int32_t) { return 0; });
        }

        void leave(uint8_t id, uint32_t serial, bool with_lifecycle_repeat = true)
        {
            // Simulate PLAYER_STATE("tribe") forget(id) followed by kPlayerLeave(id, leave_serial).
            babies.on_player_leave(id, 0u, [](uint8_t, uint32_t, int32_t) { return 0; });
            if (with_lifecycle_repeat)
                babies.on_player_leave(id, serial, [](uint8_t, uint32_t, int32_t) { return 0; });
            roster.erase(id);
            serials.erase(id);
        }

        void flush_departure_refunds()
        {
            int32_t ref = babies.take_pending_departure_refund();
            if (ref > 0)
                food += ref;
        }

        void tick_fallback(double now)
        {
            flush_departure_refunds();
            for (const auto& k : babies.pop_due_asks(now)) {
                if (!roster.count(k.from) || !babies.slot_matches(k.from, k.incarnation))
                    continue;
                bool need_charge = !k.paid;
                if (need_charge && food < kTogetherBabyCost)
                    continue;
                if (need_charge)
                    food -= kTogetherBabyCost;
                void* c = &child_tokens[child_seq++ % 32];
                births.push_back({roster[k.from], k.from});
                claims.push_back({roster[k.from], c});
            }
        }

        void fire_hut_effect(const net::Vec3& pos, double now)
        {
            flush_departure_refunds();
            auto take = babies.take_buy(pos, now);
            if (take.matched) {
                if (take.cancelled || (take.buyer != 0 && (!roster.count(take.buyer) ||
                                                           !babies.slot_matches(take.buyer, take.incarnation))))
                    return;
                bool need_charge = !take.paid;
                if (need_charge && food < kTogetherBabyCost)
                    return;
                if (need_charge)
                    food -= kTogetherBabyCost;
                void* c = &child_tokens[child_seq++ % 32];
                births.push_back({roster[take.buyer], take.buyer});
                claims.push_back({roster[take.buyer], c});
                if (!babies.erase_ask_for(take.buyer, take.incarnation))
                    babies.record_made(c, pos, now, (uint32_t)child_seq, take.buyer, take.incarnation);
                return;
            }
            // Legacy unmatched fallback when take_buy returned matched == false.
            void* c = &child_tokens[child_seq++ % 32];
            phantom_births++;
            babies.record_made(c, pos, now, (uint32_t)child_seq, 0xFF, 0u);
        }

        bool recv_cmd_baby(uint8_t from, const net::Vec3& pos, double now, bool paid = false)
        {
            TogetherBabyMade m;
            if (babies.pair_made_for_ask(from, pos, true, m)) {
                claims.push_back({roster[from], m.c});
                return true;
            }
            return babies.queue_ask(from, pos, now, paid);
        }
    };

    const net::Vec3 hut{12.f, 12.f, 12.f};

    // 1. Control: original buyer A stays present -> 4s fallback grants A 1 child and charges 10 (40 -> 30).
    {
        SimHost h;
        h.join(1, 'A', 10);
        h.join(2, 'O', 20);
        CHECK(h.recv_cmd_baby(1, hut, 10.0, false));
        h.tick_fallback(13.99);
        CHECK(h.births.empty() && h.food == 40);
        h.tick_fallback(14.15);
        CHECK(h.births.size() == 1 && h.births[0].first == 'A' && h.food == 30);
    }

    // 2. Control: buyer A leaves and slot 1 stays empty -> no birth, food stays 40.
    {
        SimHost h;
        h.join(1, 'A', 10);
        h.join(2, 'O', 20);
        CHECK(h.recv_cmd_baby(1, hut, 10.0, false));
        h.leave(1, 10);
        h.tick_fallback(14.15);
        CHECK(h.births.empty() && h.food == 40);
    }

    // 3. Control: world reset clears pending queue even when B takes slot 1.
    {
        SimHost h;
        h.join(1, 'A', 10);
        CHECK(h.recv_cmd_baby(1, hut, 10.0, false));
        h.leave(1, 10);
        h.join(1, 'B', 11);
        h.babies.on_world_change();
        h.tick_fallback(14.15);
        CHECK(h.births.empty() && h.food == 40);
    }

    // 4. Regression: replace buyer A -> B in slot 1 BEFORE 4s fallback (unpaid) -> no child or charge transfers to B.
    {
        SimHost h;
        h.join(1, 'A', 10);
        h.join(2, 'O', 20);
        CHECK(h.recv_cmd_baby(1, hut, 10.0, false));
        h.leave(1, 10);
        CHECK(h.babies.held_for(1) == 0);
        h.join(1, 'B', 11);
        h.tick_fallback(13.99);
        CHECK(h.births.empty());
        h.tick_fallback(14.15);
        CHECK(h.births.empty());
        CHECK(h.claims.empty());
        CHECK(h.food == 40);
    }

    // 5. Regression: replace buyer A -> B BEFORE 4s fallback (PAID request) -> original payment settles ONCE (+10), no birth for B.
    {
        SimHost h;
        h.join(1, 'A', 10);
        h.food -= 10; // A paid 10 food (40 -> 30)
        CHECK(h.recv_cmd_baby(1, hut, 10.0, true));
        h.leave(1, 10, true); // both PLAYER_STATE and kPlayerLeave fire -> must still refund ONCE
        CHECK(h.babies.held_for(1) == 0);
        h.join(1, 'B', 11);
        h.tick_fallback(10.5);
        CHECK(h.food == 40);
        h.tick_fallback(14.15);
        CHECK(h.births.empty() && h.claims.empty() && h.food == 40);
    }

    // 6. Regression: replace buyer A -> B BEFORE relayed hut effect fires (PAID) -> tombstone suppresses delayed hut effect,
    // original payment settles once (food = 40), zero phantom births, zero transfer to B.
    {
        SimHost h;
        h.join(1, 'A', 10);
        int fx_a = 1;
        h.food -= 10; // A paid 10 (40 -> 30)
        CHECK(h.babies.record_buy(1, hut, &fx_a, 10.0, true));
        h.leave(1, 10, true);
        CHECK(h.babies.held_for(1) == 0);
        h.join(1, 'B', 11);
        h.tick_fallback(11.0);
        CHECK(h.food == 40);
        // Delayed native hut effect for A arrives at t=15.2 after B holds slot 1.
        h.fire_hut_effect(hut, 15.2);
        CHECK(h.births.empty());
        CHECK(h.phantom_births == 0);
        CHECK(h.food == 40);
    }

    // 7. Regression: unmatched newborn in g_baby_made tagged for A cannot be claimed by replacement B in slot 1,
    // and leaving after birth does NOT refund the already-born child's payment.
    {
        SimHost h;
        h.join(1, 'A', 10);
        int fx_a = 1;
        h.food -= 10; // A paid 10 (40 -> 30)
        CHECK(h.babies.record_buy(1, hut, &fx_a, 10.0, true));
        h.fire_hut_effect(hut, 15.2); // child already born for A, stored in made[]
        CHECK(h.births.size() == 1 && h.births[0].first == 'A' && h.food == 30);
        h.leave(1, 10, true);
        CHECK(h.babies.held_for(1) == 0);
        h.flush_departure_refunds();
        CHECK(h.food == 30); // child already born -> zero refund
        h.join(1, 'B', 11);
        // B buys its own baby via CMD_BABY; must NOT pair with A's already-born child.
        CHECK(h.recv_cmd_baby(1, hut, 15.5, false));
        CHECK(h.claims.size() == 1); // only A's original birth claim, NOT stolen by B
        h.tick_fallback(19.6);
        CHECK(h.births.size() == 2 && h.births[1].first == 'B' && h.food == 20);
    }

    // 8. Regression: unrelated purchases (C in slot 2 and replacement B in slot 1) proceed cleanly while A's paid
    // buy + ask (same purchase!) settles ONCE.
    {
        SimHost h;
        h.food = 60;
        h.join(1, 'A', 10);
        h.join(2, 'C', 20);
        int fx_a = 1, fx_c = 2, fx_b = 3;
        // A starts a paid purchase (both hut fx and ask in flight for the same click).
        h.food -= 10; // 60 -> 50
        CHECK(h.babies.record_buy(1, hut, &fx_a, 10.0, true));
        CHECK(h.recv_cmd_baby(1, hut, 10.1, true));
        // C starts its own paid purchase.
        h.food -= 10; // 50 -> 40
        CHECK(h.babies.record_buy(2, hut, &fx_c, 10.2, true));
        // A leaves: settles +10 ONCE (not +20!), C untouched.
        h.leave(1, 10, true);
        h.tick_fallback(10.5);
        CHECK(h.food == 50);
        // B joins slot 1 and makes its own paid purchase.
        h.join(1, 'B', 11);
        h.food -= 10; // 50 -> 40
        CHECK(h.babies.record_buy(1, hut, &fx_b, 10.6, true));
        // Fire A's delayed hut fx (suppressed), then C's (births C), then B's (births B).
        h.fire_hut_effect(hut, 15.2);
        CHECK(h.births.empty() && h.phantom_births == 0);
        h.fire_hut_effect(hut, 15.4);
        h.fire_hut_effect(hut, 15.8);
        CHECK(h.births.size() == 2);
        if (h.births.size() == 2) {
            CHECK(h.births[0].first == 'C' && h.births[0].second == 2);
            CHECK(h.births[1].first == 'B' && h.births[1].second == 1);
        }
        CHECK(h.phantom_births == 0);
        CHECK(h.food == 40);
    }

    // 9. Regression: direct slot replacement via kPlayerJoin (without prior kPlayerLeave) reconciles and invalidates old incarnation.
    {
        SimHost h;
        h.join(1, 'A', 10);
        h.food -= 10;
        CHECK(h.recv_cmd_baby(1, hut, 10.0, true));
        // Direct replacement join without explicit leave:
        h.join(1, 'B', 11);
        h.tick_fallback(10.5);
        CHECK(h.food == 40);
        h.tick_fallback(14.15);
        CHECK(h.births.empty() && h.food == 40);
    }
}

static void test_bug2166_together_birth_payment_correlation()
{
    printf("BUG-2166: Tribe Together birth payment correlation with simultaneous gains and replay guards\n");

    struct PaymentHost {
        net::Session sess;
        TogetherBabyState babies;
        TogetherFoodTracker tracker;
        std::map<uint8_t, uint32_t> seqs;
        std::vector<uint8_t> births;
        int rejected = 0;
        int child_seq = 0;
        int child_tokens[32]{};

        void reset(int initial_food)
        {
            shared_test_reset(9, 100);
            shared_test::bundle_exists = true;
            shared_test::bundle.value = (float)initial_food;
            sess = net::Session{};
            sess.who = net::Role::Host;
            sess.self_id = 0;
            sess.names[0] = "Host";
            sess.names[1] = "Alice";
            sess.names[2] = "Bob";
            babies.on_session_end();
            tracker.reset();
            seqs.clear();
            births.clear();
            rejected = 0;
            child_seq = 0;
            shared::tick(sess, modes::kTribe, 0.0, false);
            sample(0.0);
        }

        int food() const { return (int)std::lround(shared_test::bundle.value); }

        void join(uint8_t id, uint32_t serial)
        {
            babies.on_player_join(id, serial, [&](uint8_t p, uint32_t inc, int32_t max_f) {
                return tracker.consume_or_retire_player(p, inc, max_f);
            });
        }

        void guest_res_add(uint8_t from, double delta)
        {
            uint32_t seq = ++seqs[from];
            shared_send_food_add(sess, from, delta, seq);
        }

        void sample(double now)
        {
            double g = 0.0, sp = 0.0;
            bool ok = parse_shared_food_totals(shared::status(), g, sp);
            tracker.sample_food(food(), ok, g, sp, now, &babies);
        }

        void host_local_spend(int amount, double now)
        {
            sample(now);
            shared_test::bundle.value = std::max(0.f, shared_test::bundle.value - (float)amount);
            sample(now);
        }

        void spend_pool(int cost, double now)
        {
            sample(now);
            shared_test::bundle.value = std::max(0.f, shared_test::bundle.value - (float)cost);
            tracker.sync_after_host_food_change(food());
        }

        bool relayed_hut_birth(const net::Vec3& pos, double now)
        {
            sample(now);
            auto take = babies.take_buy(pos, now);
            if (!take.matched || take.cancelled)
                return false;
            bool paid = take.paid || tracker.consume_for(take.buyer, take.incarnation, kTogetherBabyCost, now, true);
            if (!paid && food() < kTogetherBabyCost) {
                rejected++;
                return false;
            }
            if (!paid)
                spend_pool(kTogetherBabyCost, now);
            void* c = &child_tokens[child_seq++ % 32];
            births.push_back(take.buyer);
            TogetherBabyAsk matched_ask;
            if (babies.erase_ask_for(take.buyer, take.incarnation, &matched_ask)) {
                if (matched_ask.buy_id != 0)
                    babies.record_settled_receipt(take.buyer, take.incarnation, matched_ask.buy_id);
            } else {
                babies.record_made(c, pos, now, (uint32_t)child_seq, take.buyer, take.incarnation);
            }
            return true;
        }

        bool recv_cmd_baby(uint8_t from, const net::Vec3& pos, double now, uint32_t buy_id = 0, uint16_t paid_food = 0)
        {
            sample(now);
            net::Writer w;
            wire::tribe_cmd::Command cmd;
            cmd.kind = 3; // CMD_BABY
            cmd.pos = pos;
            cmd.write(w);
            if (buy_id != 0)
                write_baby_receipt(w, buy_id, paid_food);
            net::Reader r(w.data.data(), w.size());
            wire::tribe_cmd::Command dec;
            if (!dec.read(r)) {
                rejected++;
                return false;
            }
            BabyReceipt rec;
            if (!read_baby_receipt(r, rec)) {
                rejected++;
                return false;
            }
            const uint32_t inc = babies.slot_incarnation(from);
            if (rec.present && babies.is_receipt_known(from, inc, rec.buy_id)) {
                rejected++;
                return false;
            }
            TogetherBabyMade m;
            if (babies.pair_made_for_ask(from, dec.pos, true, m)) {
                if (rec.present)
                    babies.record_settled_receipt(from, inc, rec.buy_id);
                return true;
            }
            if (!babies.queue_ask(from, dec.pos, now, false, rec.present ? rec.buy_id : 0u)) {
                rejected++;
                return false;
            }
            return true;
        }

        void tick_fallback(double now)
        {
            sample(now);
            for (const auto& k : babies.pop_due_asks(now)) {
                if (!babies.slot_matches(k.from, k.incarnation))
                    continue;
                bool paid = k.paid || tracker.consume_for(k.from, k.incarnation, kTogetherBabyCost, now, true);
                if (!paid && food() < kTogetherBabyCost) {
                    rejected++;
                    continue;
                }
                if (!paid)
                    spend_pool(kTogetherBabyCost, now);
                births.push_back(k.from);
                if (k.buy_id != 0)
                    babies.record_settled_receipt(k.from, k.incarnation, k.buy_id);
            }
        }
    };

    const net::Vec3 hut{12.f, 12.f, 12.f};

    // 1. Control: start=60, A-10 alone -> 1 child, 50 food.
    {
        PaymentHost h;
        h.reset(60);
        h.join(1, 10);
        int fx = 1;
        CHECK(h.babies.record_buy(1, hut, &fx, 0.05));
        h.guest_res_add(1, -10.0);
        h.sample(0.24);
        CHECK(h.relayed_hut_birth(hut, 5.2));
        CHECK(h.recv_cmd_baby(1, hut, 5.25, 1, 10));
        CHECK(h.births.size() == 1 && h.food() == 50 && h.rejected == 0);
    }

    // 2. Control: start=60, A-10 then sample then B+1 -> 1 child, 51 food.
    {
        PaymentHost h;
        h.reset(60);
        h.join(1, 10);
        h.join(2, 20);
        int fx = 1;
        CHECK(h.babies.record_buy(1, hut, &fx, 0.05));
        h.guest_res_add(1, -10.0);
        h.sample(0.12);
        h.guest_res_add(2, +1.0);
        h.sample(0.24);
        CHECK(h.relayed_hut_birth(hut, 5.2));
        CHECK(h.births.size() == 1 && h.food() == 51 && h.rejected == 0);
    }

    // 3. Regression: start=60, A-10 and B+1 in BOTH orders before next sample -> 1 child, 51 food!
    for (int rev = 0; rev < 2; rev++) {
        PaymentHost h;
        h.reset(60);
        h.join(1, 10);
        h.join(2, 20);
        int fx = 1;
        CHECK(h.babies.record_buy(1, hut, &fx, 0.05));
        if (!rev) {
            h.guest_res_add(1, -10.0);
            h.guest_res_add(2, +1.0);
        } else {
            h.guest_res_add(2, +1.0);
            h.guest_res_add(1, -10.0);
        }
        h.sample(0.24);
        CHECK(h.food() == 51);
        CHECK(h.relayed_hut_birth(hut, 5.2));
        CHECK(h.recv_cmd_baby(1, hut, 5.25, 1, 10));
        CHECK(h.births.size() == 1 && h.births[0] == 1 && h.food() == 51 && h.rejected == 0);
    }

    // 4. Regression: start=60, A-10 and B+10 (net 0 food change) -> 1 child, 60 food!
    {
        PaymentHost h;
        h.reset(60);
        h.join(1, 10);
        h.join(2, 20);
        int fx = 1;
        CHECK(h.babies.record_buy(1, hut, &fx, 0.05));
        h.guest_res_add(1, -10.0);
        h.guest_res_add(2, +10.0);
        h.sample(0.24);
        CHECK(h.relayed_hut_birth(hut, 5.2));
        CHECK(h.births.size() == 1 && h.food() == 60 && h.rejected == 0);
    }

    // 5. Regression: start=15, A-10 and B+1 in BOTH orders -> 1 child, 6 food, zero rejection!
    for (int rev = 0; rev < 2; rev++) {
        PaymentHost h;
        h.reset(15);
        h.join(1, 10);
        h.join(2, 20);
        int fx = 1;
        CHECK(h.babies.record_buy(1, hut, &fx, 0.05));
        if (!rev) {
            h.guest_res_add(1, -10.0);
            h.guest_res_add(2, +1.0);
        } else {
            h.guest_res_add(2, +1.0);
            h.guest_res_add(1, -10.0);
        }
        h.sample(0.24);
        CHECK(h.food() == 6);
        CHECK(h.relayed_hut_birth(hut, 5.2));
        CHECK(h.recv_cmd_baby(1, hut, 5.25, 1, 10));
        CHECK(h.births.size() == 1 && h.food() == 6 && h.rejected == 0);
    }

    // 6. Regression: absent hut effect + simultaneous gain (start=60 and start=15) -> 4s fallback grants 1 child, 51 / 6 food.
    for (int start_food : {60, 15}) {
        PaymentHost h;
        h.reset(start_food);
        h.join(1, 10);
        h.join(2, 20);
        h.guest_res_add(1, -10.0);
        h.guest_res_add(2, +1.0);
        h.sample(0.24);
        CHECK(h.recv_cmd_baby(1, hut, 5.2, 7, 10));
        h.tick_fallback(9.3);
        CHECK(h.births.size() == 1 && h.food() == start_food - 9 && h.rejected == 0);
        // Replay of the exact same CMD_BABY receipt after fallback must NOT grant or charge twice!
        CHECK(!h.recv_cmd_baby(1, hut, 9.4, 7, 10));
        h.tick_fallback(13.5);
        CHECK(h.births.size() == 1 && h.food() == start_food - 9 && h.rejected == 1);
    }

    // 7. Regression: delayed payment arriving after CMD_BABY (before 4s fallback) with simultaneous gain -> 1 child, 6 food.
    {
        PaymentHost h;
        h.reset(15);
        h.join(1, 10);
        h.join(2, 20);
        CHECK(h.recv_cmd_baby(1, hut, 5.2, 3, 10));
        h.guest_res_add(2, +1.0);
        h.guest_res_add(1, -10.0);
        h.sample(6.0);
        h.tick_fallback(9.3);
        CHECK(h.births.size() == 1 && h.food() == 6 && h.rejected == 0);
    }

    // 8. Regression: replay of CMD_BABY receipt (while pending AND after hut birth) cannot grant twice.
    {
        PaymentHost h;
        h.reset(60);
        h.join(1, 10);
        int fx = 1;
        CHECK(h.babies.record_buy(1, hut, &fx, 0.05));
        h.guest_res_add(1, -10.0);
        h.sample(0.24);
        CHECK(h.recv_cmd_baby(1, hut, 5.1, 42, 10));
        CHECK(!h.recv_cmd_baby(1, hut, 5.12, 42, 10)); // duplicate while pending
        CHECK(h.relayed_hut_birth(hut, 5.2));
        CHECK(!h.recv_cmd_baby(1, hut, 5.3, 42, 10)); // replay after settled
        h.tick_fallback(10.0);
        CHECK(h.births.size() == 1 && h.food() == 50 && h.rejected == 2);
    }

    // 9. Regression: unrelated spends (Host local spend, Guest B's bound baby spend, Guest B's consumed tool spend,
    // and low-balance clamped spoof) cannot stand in for Buyer A's payment.
    {
        // 9a. Host local -10 spend from 15 -> 5 must NOT credit Guest A.
        PaymentHost h;
        h.reset(15);
        h.join(1, 10);
        h.host_local_spend(10, 0.2);
        CHECK(h.food() == 5);
        CHECK(h.recv_cmd_baby(1, hut, 1.0, 1, 10));
        h.tick_fallback(5.1);
        CHECK(h.births.empty() && h.food() == 5 && h.rejected == 1);

        // 9b. Guest B's paid baby spend cannot be stolen by Guest A's unpaid birth.
        h.reset(15);
        h.join(1, 10);
        h.join(2, 20);
        int fx_b = 2;
        CHECK(h.babies.record_buy(2, hut, &fx_b, 0.05));
        h.guest_res_add(2, -10.0);
        h.sample(0.24);
        CHECK(h.food() == 5);
        // Unpaid Guest A requests a birth at t=1.0 -> must NOT steal Bob's bound payment!
        CHECK(h.recv_cmd_baby(1, hut, 1.0, 1, 10));
        h.tick_fallback(5.1);
        CHECK(h.births.empty() && h.food() == 5 && h.rejected == 1);
        // Bob's real hut birth at t=5.2 succeeds using Bob's bound payment.
        CHECK(h.relayed_hut_birth(hut, 5.2));
        CHECK(h.births.size() == 1 && h.births[0] == 2 && h.food() == 5);

        // 9c. Guest B's unrelated tool-shack spend consumed by tool buy cannot grant A a baby.
        h.reset(15);
        h.join(1, 10);
        h.join(2, 20);
        h.guest_res_add(2, -10.0);
        h.sample(0.24);
        CHECK(h.tracker.consume_unattributed_only(10, 0.3)); // tool shack consumes it
        CHECK(h.recv_cmd_baby(1, hut, 1.0, 1, 10));
        h.tick_fallback(5.1);
        CHECK(h.births.empty() && h.food() == 5 && h.rejected == 1);

        // 9d. Low-balance spoof: start=5, rogue A sends -10 (clamped to 0) + B sends +1 -> max payable 6 < 10 -> rejected!
        h.reset(5);
        h.join(1, 10);
        h.join(2, 20);
        h.guest_res_add(1, -10.0);
        h.guest_res_add(2, +1.0);
        h.sample(0.24);
        CHECK(h.food() == 1);
        CHECK(h.recv_cmd_baby(1, hut, 1.0, 1, 10));
        h.tick_fallback(5.1);
        CHECK(h.births.empty() && h.food() == 1 && h.rejected == 1);
    }

    // 10. Compatibility: 0.8.15 host ignores trailing receipt; new host handles legacy 0.8.15 guest (no receipt) + simultaneous gain.
    {
        net::Writer w;
        wire::tribe_cmd::Command out;
        out.kind = 3;
        out.pos = hut;
        out.write(w);
        const size_t legacy_len = w.size();
        write_baby_receipt(w, 99, 10);
        CHECK(w.size() == legacy_len + kBabyReceiptBytes);

        // 0.8.15 host only runs wire::tribe_cmd::Command::read(r).
        net::Reader old_r(w.data.data(), w.size());
        wire::tribe_cmd::Command old_dec;
        CHECK(old_dec.read(old_r) && old_dec.kind == 3 && old_dec.pos.x == hut.x);
        CHECK(old_r.left() == kBabyReceiptBytes);

        // New host reads both command and trailing receipt.
        BabyReceipt rec;
        CHECK(read_baby_receipt(old_r, rec) && rec.present && rec.buy_id == 99 && rec.paid_food == 10 && old_r.left() == 0);

        // Legacy 0.8.15 guest (no receipt bytes) still succeeds with simultaneous gain (60 -> A-10, B+1 -> 51).
        PaymentHost h;
        h.reset(60);
        h.join(1, 10);
        h.join(2, 20);
        int fx = 1;
        CHECK(h.babies.record_buy(1, hut, &fx, 0.05));
        h.guest_res_add(1, -10.0);
        h.guest_res_add(2, +1.0);
        h.sample(0.24);
        CHECK(h.relayed_hut_birth(hut, 5.2));
        CHECK(h.recv_cmd_baby(1, hut, 5.25, 0, 0)); // legacy 0.8.15 guest: buy_id=0 (no trailing receipt)
        CHECK(h.births.size() == 1 && h.food() == 51 && h.rejected == 0);
    }
}

static void test_bug2242_synthetic_hut_fell_bypasses_party_difficulty()
{
    // Repro: at 2p auto party_difficulty (135%), fell_hut_by's hp + 10.f (410.0) scaled by party::scale
    // leaves a 400 HP NPC hut alive at 400 - 410 / 1.35 = 96.3 HP (241/1000, state 1).
    const float hut_hp = 400.0f;
    const float raw_fell = hut_hp + 10.0f;
    const float scaled_135 = party::scale(raw_fell, party::Side::Npc, party::Side::Player, 135);
    CHECK(scaled_135 < hut_hp);
    CHECK(std::fabs((hut_hp - scaled_135) / hut_hp * 1000.0f - 240.74f) < 1.0f);

    // Normal player hits still scale (should_bypass == false).
    CHECK(!tribe_logic::should_bypass_hut_damage_scaling(false));
    // Synthetic fell_hut_by bypasses scaling across 135%, 200%, 300% so the hut always falls.
    CHECK(tribe_logic::should_bypass_hut_damage_scaling(true));
    for (int pct : {100, 135, 200, 300}) {
        float applied = tribe_logic::should_bypass_hut_damage_scaling(true)
                            ? raw_fell
                            : party::scale(raw_fell, party::Side::Npc, party::Side::Player, pct);
        CHECK(applied > hut_hp);
    }
}

int main(int argc, char** argv)
{
    detached_epic_and_ufo_save();
    deferred_consequence();
    deferred_hand_refresh();
    test_world_queue();
    test_bundle_changes();
    g_nofix = argc > 1 && !strcmp(argv[1], "--nofix");
    own_species();
    hand_bone();
    owners();
    balance_share();
    balance_leader();
    bodies();
    apply();
    anim_type();
    end_editors();
    smooth_bound();
    lead_cap();
    late_catch();
    body_rules();
    audit_tr();
    hold_track_and_hand_side();
    friendly_fire();
    epic_hostile_and_ufo_stage();
    guest_social_befriend();
    bug1580_outfitter_anim_and_cons_cd();
    v087_tribe_wave1_logic();
    bug1716_to_1721_tribe_audit_fixes();
    bug1775_to_1779_tribe_wave1b_fixes();
    bug1810_tribe_together_design();
    bug1854_to_1858_wave1c_tribe_fixes();
    bug1982_combatant_alive();
    bug1986_and_1987_tribe_audio_and_selection();
    bug2027_to_2030_stream_audit_tribe_fixes();
    bug2038_to_2042_tribe_ui_gaps();
    wave1_tribe_p0_fixes();
    wave2_tribe_fixes();
    pass2_tribe_audit_fixes();
    pass3_tribe_audit_fixes();
    pass4_tribe_github232_fixes();
    test_bug2209_host_food_editor_suspend();
    test_bug2208_guest_batched_food_totals();
    test_bug2201_shared_notice_slot_reuse();
    test_bug2160_together_baby_slot_reuse();
    test_bug2166_together_birth_payment_correlation();
    test_bug2242_synthetic_hut_fell_bypasses_party_difficulty();
    if (g_fail) {
        printf("tribe_tests: %d FAILED\n", g_fail);
        return 1;
    }
    printf("tribe_tests: all passed\n");
    return 0;
}
