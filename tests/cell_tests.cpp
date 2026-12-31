// Native tests for cell_logic.h (make test): the decisions of the Cell stage sync. Each case runs
// with the fix on (must hold) and off (must show the bug), so the test is known to catch it.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <vector>
#include <algorithm>

#include "cell_logic.h"
#include "cell_rivals_logic.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/manifest.h"
#include "wire/cell.h"
#include "world_id.h"
#define CELLSYNC_PURE_HELPERS_ONLY
#include "cellsync.h"
#define CELLSYNC_INTERNAL_PURE_ONLY
#include "cellsync_internal.h"
#include "lineage_cells_logic.h"
#include "view_centres.h"

using namespace cell_logic;

static int g_fail = 0;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                             \
        }                                                         \
    } while (0)

// BUG-0083: slot == highWater is not a live slot, and nothing past the capacity is read
static void slots()
{
    CHECK(slot_in_pool(0, 10, 16, true));
    CHECK(slot_in_pool(9, 10, 16, true));
    CHECK(!slot_in_pool(10, 10, 16, true));
    CHECK(!slot_in_pool(16, 16, 16, true)); // full pool: one object past the allocation
    CHECK(!slot_in_pool(12, 20, 12, true)); // a corrupt highWater above the capacity
    CHECK(slot_in_pool(10, 10, 16, false)); // the old bound let it through
    CHECK(slot_in_pool(16, 16, 16, false));
}

static void deferred_cell_removal()
{
    CellRemovals q;
    int posted = 0, removed = 0;
    void* ticket = nullptr;
    auto request = [&](uint32_t idx) {
        q.request(idx, 11, 4, [&](auto, void* t) { ++posted; ticket = t; }, nullptr);
    };
    uint32_t active = 0x10003;
    auto destroy = [&](uint32_t idx) { if (idx == active) ++removed; };
    request(active);
    request(active);
    CHECK(posted == 1 && removed == 0);
    active += 0x10000; // same slot, new generation
    q.drain(ticket, 11, 4, destroy);
    CHECK(!removed);
    request(active);
    q.drain(ticket, 22, 4, destroy);
    request(active);
    q.drain(ticket, 11, 5, destroy);
    CHECK(!removed);
    request(active);
    auto old = ticket;
    q.reset(); // editor returned with a pool at the old address
    request(active);
    q.drain(old, 11, 4, destroy);
    CHECK(!removed && q.indices.size() == 1);
    q.drain(ticket, 11, 4, destroy);
    CHECK(removed == 1 && q.indices.empty());
}

static void deferred_cell_kill()
{
    modes::CellTasks kills;
    uint32_t live = 0x10005;
    int hp = 6, loot = 0, posts = 0, credited = 0;
    void* ticket = nullptr;
    bool presenting = true;
    auto lookup = [&](uint32_t id) { return id == live ? &hp : nullptr; };
    auto post = [&](auto, void* t) { ticket = t; ++posts; };
    auto act_kill = [&](int guest) {
        kills.kill(live, 11, 4, lookup, [&, guest](int* victim) {
            CHECK(!presenting); // KillCell -> SpawnLoot -> CreateCellObject
            *victim = 0;
            ++loot;
            credited = guest;
        }, post, nullptr);
    };
    act_kill(1);
    act_kill(2);
    CHECK(hp == 6 && loot == 0 && posts == 1);
    CHECK(kills.pending(0x10005, 11, 4) && !kills.pending(0x20005, 11, 4));
    presenting = false;
    kills.drain(ticket, 11, 4);
    CHECK(hp == 0 && loot == 1 && credited == 1);
    CHECK(!kills.pending(live, 11, 4));

    presenting = true;
    hp = 6;
    live += 0x10000;
    act_kill(1);
    live += 0x10000; // same slot reused before the outside-frame callback
    presenting = false;
    kills.drain(ticket, 11, 4);
    CHECK(hp == 6 && loot == 1);
    act_kill(1);
    kills.reset(); // session ended
    kills.drain(ticket, 11, 4);
    CHECK(hp == 6 && loot == 1);
}

static void deferred_guest_attack()
{
    modes::CellTasks attacks;
    struct Cell { uint32_t id; int level, hp; };
    Cell target{0x10005, 5, 6}, puppet{0x30009, 4, 6};
    int attachments = 0, bites = 0, posts = 0;
    void* ticket = nullptr;
    bool presenting = true;
    auto lookup = [&](uint32_t id) { return id == target.id ? &target : id == puppet.id ? &puppet : nullptr; };
    auto hit = [&](int type, bool lethal = false) {
        cellsync::dispatch_attack(attacks, 11, 4, target.id, puppet.id, lookup,
            [&, type, lethal](Cell* c, Cell* pc) {
                CHECK(!presenting); // neither DamageCell nor Bite may run in Present
                if (lethal) {
                    ++bites;
                    return;
                }
                --c->hp;
                int diff = scale_diff_levels(pc->level, c->level);
                CHECK(diff == 3);
                if (should_spawn_epic_leak(false, true, c->hp <= 0, type, diff)) {
                    CHECK(!presenting); // CreateLeakAttachment -> CreateCellObject
                    ++attachments;
                }
            }, [&](auto, void* t) { ticket = t; ++posts; }, nullptr);
    };
    hit(4);
    hit(5); // two distinct hits on the same victim must both survive
    hit(4, true);
    CHECK(posts == 1 && target.hp == 6 && !attachments && !bites);
    presenting = false;
    attacks.drain(ticket, 11, 4);
    CHECK(target.hp == 4 && attachments == 2 && bites == 1);

    hit(4);
    puppet.id += 0x10000; // same address and slot, new attacker
    attacks.drain(ticket, 11, 4);
    hit(5);
    target.id += 0x10000;
    attacks.drain(ticket, 11, 4);
    hit(4, true);
    attacks.drain(ticket, 11, 5); // pool address reused after load
    hit(4);
    attacks.reset(); // disconnected
    attacks.drain(ticket, 11, 4);
    CHECK(target.hp == 4 && attachments == 2 && bites == 1);
}

static void guest_hit_before_gone()
{
    modes::CellTasks attacks, removals;
    constexpr uint32_t victim = 0x10005, puppet_a = 0x30009;
    int hp = 1, attacker = 1, killer = 0, eater = 0;
    void *hit_ticket = nullptr, *gone_ticket = nullptr;
    auto lookup = [&](uint32_t id) { return id == victim ? &hp : id == puppet_a ? &attacker : nullptr; };

    // Guest A's type-6 chunk hit is lethal. A pending destroy would veto it in mate_copy_refuse.
    cellsync::dispatch_attack(attacks, 11, 4, victim, puppet_a, lookup,
        [&](int* target, int* player) {
            if (!removals.pending(victim, 11, 4) && --*target == 0)
                killer = *player;
        }, [&](auto, void* t) { hit_ticket = t; }, nullptr);

    // Guest B can normally swallow this prey, but A's hit arrived first in the same frame.
    CHECK(act_gone_target_valid(true, false, false, 2, 0x1006, 1, hp));
    if (!attacks.pending(victim, 11, 4))
        removals.request(victim, 11, 4, [&] { eater = 2; }, [&](auto, void* t) { gone_ticket = t; }, nullptr);
    CHECK(!gone_ticket && hp == 1);
    CHECK(!attacks.pending(0x20005, 11, 4)); // recycled slot
    CHECK(!attacks.pending(victim, 12, 4) && !attacks.pending(victim, 11, 5));
    attacks.drain(hit_ticket, 11, 4);
    removals.drain(gone_ticket, 11, 4);
    CHECK(hp == 0 && killer == 1 && eater == 0);
    CHECK(!attacks.pending(victim, 11, 4));
}

static void deferred_mirror_death()
{
    modes::CellTasks kills;
    const uint32_t host = 0x10007, local = 0x20005;
    struct State { uint32_t local; bool died; int hp; };
    std::unordered_map<uint32_t, State> mirrors{{host, {local, true, 0}}};
    std::unordered_map<uint32_t, uint32_t> host_of{{local, host}};
    uint32_t live = local;
    int hp = 6, deaths = 0, loot = 0;
    bool presenting = true;
    void* ticket = nullptr;
    auto defer = [&](uint32_t id, auto action) {
        kills.kill(id, 11, 4, [&](uint32_t i) { return i == live ? &hp : nullptr; }, action,
                   [&](auto, void* t) { ticket = t; }, nullptr);
    };
    // A local cell broke at (2, 3) after solo ended. A nearby mirror dies 0.5 s later.
    auto recent_break = [] { return 10.5 - 10.0 < 2.0 && std::hypot(4.f - 2.f, 3.f - 3.f) < 5.f; };
    CHECK(!cellsync::suppress_loot(false, true, recent_break)); // legitimate local loot
    CHECK(cellsync::suppress_loot(true, false, recent_break)); // replay also overrides the solo exemption
    auto sample = [&] {
        cellsync::defer_mirror_death(host, local, mirrors, host_of, defer, [&](int* victim, int host_hp) {
            CHECK(!presenting);
            *victim = host_hp;
            ++deaths;
            if (!cellsync::suppress_loot(true, true, recent_break))
                ++loot;
        });
    };
    sample();
    sample();
    CHECK(hp == 6 && !deaths && !loot);
    presenting = false;
    kills.drain(ticket, 11, 4);
    CHECK(hp == 0 && deaths == 1 && !loot);

    hp = 6;
    sample();
    live += 0x10000; // same slot, different local cell
    kills.drain(ticket, 11, 4);
    live = local;
    sample();
    host_of[local] += 0x10000; // same local slot, different host generation
    kills.drain(ticket, 11, 4);
    host_of[local] = host;
    sample();
    mirrors.at(host).died = false; // superseded by a live sample
    kills.drain(ticket, 11, 4);
    CHECK(hp == 6 && deaths == 1 && !loot);
}

static void cell_mirror_priority()
{
    modes::CellTasks creates;
    void* ticket = nullptr;
    int posts = 0, live = 1499;
    std::vector<int> drained;
    int visible = 0;
    auto create = [&](uint32_t id, int pose) {
        creates.request(id, 11, 4, [&, pose] {
            drained.push_back(pose);
            if (live < 1500) {
                ++live;
                visible = pose;
            }
        }, [&](auto, void* t) { ++posts; ticket = t; }, nullptr);
    };
    create(0x20005, 1); // nearest mirror first, only one slot left
    create(0x10004, 2);
    create(0x20005, 3); // pose update keeps its place
    create(0x10017, 4);
    CHECK(posts == 1 && drained.empty());
    creates.drain(ticket, 11, 4);
    CHECK(visible == 3);
    CHECK((drained == std::vector<int>{3, 2, 4}));
}

static void cell_task_reentry()
{
    for (bool reset : {false, true}) {
        modes::CellTasks queue;
        void* ticket = nullptr;
        std::vector<int> order;
        auto post = [&](auto, void* t) { ticket = t; };
        queue.request(1, 11, 4, [&] {
            order.push_back(1);
            if (reset)
                queue.reset(); // editor rebuilt the same pool
            queue.request(3, 11, 4, [&] { order.push_back(3); }, post, nullptr);
        }, post, nullptr);
        queue.request(2, 11, 4, [&] { order.push_back(2); }, post, nullptr);
        auto first = ticket;
        queue.drain(first, 11, 4);
        CHECK(ticket != first && queue.pending(3, 11, 4));
        queue.drain(ticket, 11, 4);
        CHECK((order == (reset ? std::vector<int>{1, 3} : std::vector<int>{1, 2, 3})));
    }
}

static void cell_message_tasks()
{
    modes::CellTasks removals, creates;
    int posts = 0, gone = 0, loot = 0, mirrors = 0, mates = 0;
    void *destroy_ticket = nullptr, *create_ticket = nullptr;
    auto post_destroy = [&](auto, void* t) { ++posts; destroy_ticket = t; };
    auto post_create = [&](auto, void* t) { ++posts; create_ticket = t; };

    // A disconnected puppet loses its binding before both the NPC scan and the
    // next paced chunk. A recycled slot and another pool must remain eligible.
    constexpr uint32_t puppet = 0x10005, food = 0x10006;
    removals.request(puppet, 11, 4, [&] { ++gone; }, post_destroy, nullptr);
    CHECK(removals.pending(puppet, 11, 4));
    CHECK(!removals.pending(0x20005, 11, 4));
    CHECK(!removals.pending(puppet, 12, 4) && !removals.pending(puppet, 11, 5));

    // ACT_GONE must retain the loot flag and reject another guest eating the
    // same food before the physical destroy runs.
    for (int guest = 1; guest <= 2; ++guest)
        if (!removals.pending(food, 11, 4))
            removals.request(food, 11, 4, [&, guest] { ++gone; loot = guest & 1; }, post_destroy, nullptr);
    CHECK(!gone && !loot && posts == 1 && removals.pending(food, 11, 4));

    // A host mirror ID may equal an unrelated local index awaiting removal.
    // Only the newest pose of a missing mirror is used, and a mate which left
    // before the callback cannot be created.
    bool mate_present = true;
    for (int pose : {1, 2})
        creates.request(food, 11, 4, [&, pose] { ++mirrors; CHECK(pose == 2); }, post_create, nullptr);
    creates.request(1, 11, 4, [&] { if (mate_present) ++mates; }, post_create, nullptr);
    CHECK(!mirrors && !mates && posts == 2);
    mate_present = false;
    removals.drain(destroy_ticket, 11, 4);
    creates.drain(create_ticket, 11, 4);
    CHECK(gone == 2 && loot == 1 && !removals.pending(puppet, 11, 4));
    CHECK(mirrors == 1 && !mates);

    creates.request(1, 11, 4, [&] { ++mates; }, post_create, nullptr);
    void* stale = create_ticket;
    creates.reset(); // editor rebuild, same pool address
    creates.request(1, 11, 4, [&] { ++mates; }, post_create, nullptr);
    creates.drain(stale, 11, 4);
    CHECK(!mates && creates.pending(1, 11, 4));
    creates.drain(create_ticket, 11, 4);
    CHECK(mates == 1);
    creates.request(food, 11, 4, [&] { ++mirrors; }, post_create, nullptr);
    creates.drain(create_ticket, 11, 5);
    CHECK(mirrors == 1 && creates.actions.empty());
}

// BUG-0032: a lost or late chunk must not let the removal pass run on half a round
static void rounds()
{
    for (bool fix : {true, false}) {
        Rounds r;
        // round 1: 3 chunks, chunk 0 lost
        CHECK(r.on_chunk(1, 1, fix) == Rounds::NEW_ROUND);
        CHECK(r.on_chunk(1, 2, fix) == Rounds::SAME_ROUND);
        CHECK(r.complete(3, fix) == !fix); // old: removal ran, the 14 cells of chunk 0 were deleted
        // round 2 complete
        CHECK(r.on_chunk(2, 0, fix) == Rounds::NEW_ROUND);
        r.on_chunk(2, 1, fix);
        r.on_chunk(2, 2, fix);
        CHECK(r.complete(3, true) || !fix);
        // round 3 starts, then the last chunk of round 2 comes late (reordered)
        CHECK(r.on_chunk(3, 0, fix) == Rounds::NEW_ROUND);
        Rounds::Verdict late = r.on_chunk(2, 2, fix);
        CHECK(fix ? late == Rounds::OLD_CHUNK : late == Rounds::NEW_ROUND); // old: round 2 "again", seen = 1 chunk
        if (fix) { // round 3 goes on undisturbed
            CHECK(r.on_chunk(3, 1, fix) == Rounds::SAME_ROUND);
            CHECK(r.on_chunk(3, 2, fix) == Rounds::SAME_ROUND);
            CHECK(r.complete(3, fix));
        }
    }
    // wrap-around of the 16-bit round number, and a host that starts counting again
    Rounds r;
    r.on_chunk(0xFFFF, 0, true);
    CHECK(r.on_chunk(0, 0, true) == Rounds::NEW_ROUND);
    CHECK(r.on_chunk(0xFFFF, 0, true) == Rounds::OLD_CHUNK);
    r.on_chunk(5000, 0, true);
    CHECK(r.on_chunk(1, 0, true) == Rounds::NEW_ROUND); // far behind: a new session
    CHECK(r.on_chunk(1, 0, true) == Rounds::SAME_ROUND); // a duplicate
}

// BUG-0051: T = 45. The host eats 2 (47, sent), the guest eats 10 (55 here, level 1 at 50).
// The host's 47 arrives before the host counted the guest's meal.
static void meals()
{
    for (bool fix : {true, false}) {
        Meals m;
        int local = 55;
        uint32_t meal = m.sent(10);
        int d = m.diff(47, true, 0, 0, local, fix); // the total without our meal (ack 0)
        local += d;
        CHECK(fix ? local == 57 : local == 47); // old: below the level line, a level down
        d = m.diff(57, true, meal, 0, local, fix); // the host counted it
        local += d;
        CHECK(local == 57);
    }
    // a refused meal (eaten first by somebody else, eats_late): acknowledged without points
    Meals m;
    uint32_t meal = m.sent(10);
    int local = 55;
    local += m.diff(45, true, meal, 0, local, true);
    CHECK(local == 45);
    // not sent yet (this frame's meal) counts as on the way, an older host without the ack does not
    Meals p;
    CHECK(p.diff(45, true, 0, 4, 49, true) == 0);
    CHECK(p.diff(45, false, 0, 4, 49, true) == -4);
    // meals with no points (a kill) get numbers but are not waited for
    Meals k;
    k.sent(0);
    CHECK(k.unacked.empty());
}

// BUG-0219: a 0.7.2 host sends its total without the ack field: the guest's list of meals on the
// way grew by one per meal for the whole session (10,000 meals = 10,000 entries)
static void meals_old_host()
{
    for (bool fix : {true, false}) {
        Meals m;
        for (int i = 0; i < 10000; i++) {
            m.sent(5);
            m.diff(5 * (i + 1), false, 0, 0, 5 * (i + 1), fix);
        }
        printf("  meals with a host without acks (foodseq %s, meals_trim %s): unacked=%zu\n", fix ? "on" : "off",
               g_meals_trim ? "on" : "off", m.unacked.size());
        CHECK(m.unacked.empty());
    }
}

// BUG-0041: a small cell (0.5 of size 2 -> 1) eats 41 points over a level line; the game resizes
// it to the new level's size 3 inside AddFoodPoints
static void body()
{
    Body b = regrow(1.f, 3.f, 0.5f, 41, true);
    CHECK(b.factor == 1.f && std::fabs(b.target - 3.f) < 1e-4f);
    Body old = regrow(1.f, 3.f, 0.5f, 41, false);
    CHECK(old.target > 5.f); // 3 / 0.5 * 0.91 = 5.46: almost twice the level's size
    // a meal within the level: grows by 0.01 per point
    Body g = regrow(1.f, 1.f, 0.5f, 10, true);
    CHECK(std::fabs(g.factor - 0.6f) < 1e-4f && std::fabs(g.target - 1.2f) < 1e-4f);
}

static void ko()
{
    // BUG-0061: a knockout nobody refreshes ends (left 0: the 2 s floor)
    CHECK(!ko_stale(10.0, 9.0, 0.0, true));
    CHECK(ko_stale(10.0, 7.5, 0.0, true));
    CHECK(!ko_stale(100.0, 7.5, 0.0, false)); // kostale off: never
    // BUG-0238: one late refresh with 7 s still to run does not end it; past its own deadline it does
    CHECK(!ko_stale(12.5, 10.0, 7.0, true));
    CHECK(ko_stale(19.5, 10.0, 7.0, true));
    CHECK(ko_stale(12.5, 10.0, 7.0, true, false)); // grace off: ended after 2 s (the bug)
    CHECK(ko_stale(40.0, 10.0, 1e9, true));        // a bad `left` is capped (25.5 s)
    CHECK(ko_stale(12.5, 10.0, std::nan(""), true) && !ko_stale(11.5, 10.0, std::nan(""), true)); // NaN: the 2 s floor
}

// BUG-0239: the host acknowledged nothing while it was in an editor; now it acknowledges the meal
// it cannot count (as for a meal eaten first): the guest is back at the host's total at once
static void meals_away()
{
    for (bool fix : {true, false}) {
        Meals m;
        int local = 45 + 10;
        uint32_t dropped = m.sent(10);                         // the host is away: never applied
        uint32_t ack = fix ? dropped : 0;                      // the host's ack after its return
        local += m.diff(45, true, ack, 0, local, true);        // its next total, no points from us
        CHECK(fix ? local == 45 : local == 55);
        uint32_t next = m.sent(1);                             // a later meal, applied: host 46
        local += 1;
        int before = local;
        local += m.diff(46, true, next, 0, local, true);
        CHECK(local == 46);
        CHECK(fix ? before - local == 0 : before - local == 10); // old: the dip of 10 at this meal
    }
}

// BUG-0160: a unit quaternion from any matrix, hp 0..255 on the wire, no arrow at a NaN position
static float qnorm(const Quat& q) { return std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); }
static void numerics()
{
    float zero[9] = {0};
    CHECK(std::fabs(qnorm(mat_to_quat(zero, true)) - 1.f) < 1e-5f);
    CHECK(mat_to_quat(zero, true).w == 1.f);                    // identity
    CHECK(std::fabs(qnorm(mat_to_quat(zero, false)) - 0.5f) < 1e-5f); // old: (0, 0, 0.5, 0)
    float half[9] = {0.5f, 0, 0, 0, 0.5f, 0, 0, 0, 0.5f};          // a scaled rotation
    CHECK(std::fabs(qnorm(mat_to_quat(half, true)) - 1.f) < 1e-5f);
    for (int i = 0; i < 64; i++) { // rotations about z and x: unchanged by the fix (already unit)
        float a = i * 0.1f, c = std::cos(a), s = std::sin(a);
        float rz[9] = {c, -s, 0, s, c, 0, 0, 0, 1}, rx[9] = {1, 0, 0, 0, c, -s, 0, s, c};
        for (float* m : {rz, rx}) {
            Quat f = mat_to_quat(m, true), o = mat_to_quat(m, false);
            CHECK(std::fabs(qnorm(f) - 1.f) < 1e-4f);
            CHECK(std::fabs(f.x - o.x) + std::fabs(f.y - o.y) + std::fabs(f.z - o.z) + std::fabs(f.w - o.w) < 1e-3f);
        }
    }
    CHECK(hp_byte(-1, true) == 0);
    CHECK(hp_byte(300, true) == 255);
    CHECK(hp_byte(42, true) == 42);
    CHECK(hp_byte(-1, false) == 255); // old: a dead cell's -1 arrived as full health
    float x = 0, y = 0;
    float nan = std::nanf("");
    CHECK(!edge_point(960, 540, nan, nan, 70, 50, 1, 1, x, y, true));
    CHECK(edge_point(960, 540, nan, nan, 70, 50, 1, 1, x, y, false) && !(std::fabs(x) < 1e7f)); // old: x = cx + NaN * 1e9
    CHECK(edge_point(960, 540, 5000, 10, 70, 50, 1, 1, x, y, true) && x >= 0 && x <= 1920 && y >= 0 && y <= 1080);
    CHECK(std::fabs(x - 1850) < 1); // the right edge less the margin
}

// BUG-0093: coop.cell spawn's slot argument stays inside the pool
static void spawn_slot()
{
    uint32_t v = 0;
    CHECK(parse_cell_slot("3", 10, &v) && v == 3);
    CHECK(parse_cell_slot("9", 10, &v) && v == 9);
    CHECK(!parse_cell_slot("10", 10, &v)); // highWater itself is not live
    CHECK(!parse_cell_slot("99999", 10, &v));
    CHECK(!parse_cell_slot("-1", 10, &v));
    CHECK(!parse_cell_slot("0", 10, &v));
    CHECK(!parse_cell_slot("3x", 10, &v));
    CHECK(!parse_cell_slot("", 10, &v));
    CHECK(!parse_cell_slot("4096", 5000, &v)); // a corrupt highWater: never past 4095
    CHECK(!parse_cell_slot("99999999999", 5000, &v));
}

// BUG-0174: the tile keys of PopulateTiles' sorted lists and the host's view centres
static void partner_tiles()
{
    CHECK(tile_key(0, 2, 3, 4) == 0x00020304);
    CHECK(tile_key(1, 0, -1, -2) == 0x0100FFFE);
    CHECK(tile_key(0, 1, -1, 0) < tile_key(0, 2, 0, 0)); // sorted by level before the coordinates
    int32_t l[] = {tile_key(0, 1, 0, 0), 7, tile_key(0, 1, 0, 1), 9, tile_key(0, 1, 5, -3), 11, tile_key(1, 1, 0, 0), 13};
    for (int i = 0; i < 4; i++)
        CHECK(tile_list_has(l, l + 8, l[i * 2]));
    CHECK(!tile_list_has(l, l + 8, tile_key(0, 1, 0, 2)));
    CHECK(!tile_list_has(l, l, l[0]));
    CHECK(!tile_list_has(nullptr, nullptr, 0));
    views::Set c;
    CHECK(c.add(2, {100, 0, 0}));
    c.set_host({0, 0, 0});
    CHECK(c.size() == 2 && c.list()[0].player == 0 && c.list()[1].player == 2);
    c.set_host({1, 1, 0});
    CHECK(c.size() == 2 && c.list()[0].pos.x == 1);
    CHECK(c.add(2, {50, 0, 0}) && c.size() == 2 && c.find(2)->pos.x == 50);
    CHECK(c.near_any(45, 0, 6) && !c.near_any(25, 0, 6));
    float nan = std::nanf("");
    CHECK(!c.add(3, {nan, 0, 0}) && !c.find(3)); // BUG-0292: a NaN partner is no centre
    CHECK(!c.add(3, {1e9f, 0, 0}));
    for (int i = 3; i < 20; i++)
        c.add((uint8_t)i, {(float)i, 0, 0});
    CHECK(c.size() == views::kMaxCentres); // bounded
    views::Box b{-20, -15, 20, 15};
    views::Box m = b.centred(100, 50);
    CHECK(m.x0 == 80 && m.x1 == 120 && m.y0 == 35 && m.y1 == 65);
}

// BUG-0632 / BUG-0636 (class BUG-0420): an event on one cell is acted on once within the ttl
static void once()
{
    for (bool fix : {true, false}) {
        Once o(5.0);
        CHECK(o.first(7, 0.0, fix));
        CHECK(o.first(7, 0.6, fix) == !fix); // the second break 0.6 s later: refused with the fix
        CHECK(o.first(8, 0.6, fix));         // another cell is its own
        CHECK(o.first(7, 5.1, fix));         // after the ttl the index may come again (a reused slot)
    }
    Once o(5.0);
    o.first(1, 0.0, true);
    CHECK(o.has(1, 1.0) && !o.has(1, 6.0));
    o.drop(1);
    CHECK(!o.has(1, 1.0));
    for (uint32_t k = 0; k < 600; k++)
        o.first(k, (double)k, true);
    CHECK(o.at.size() <= 512); // bounded: old entries pruned
}

// BUG-0959: the host's trace word for a guest's kill: a knocked-out guest's kill is refused, never "applied"
static void kill_word_ko()
{
    CHECK(!strcmp(kill_word(false, true, false), "applied"));
    CHECK(!strcmp(kill_word(false, true, true), "refused (knocked out)"));
    CHECK(!strcmp(kill_word(true, true, true), "refused (killed here already)"));
    CHECK(!strcmp(kill_word(false, false, true), "refused (gone or dying here)"));
}

// BUG-0792: 3-4 players placed around the host: one spot each, at the radius, the host at the anchor
static void player_spawn_slots()
{
    float x[4], y[4];
    for (int id = 0; id < 4; id++)
        player_spawn_offset(id, 4.f, &x[id], &y[id]);
    CHECK(x[0] == 0.f && y[0] == 0.f);
    for (int a = 1; a < 4; a++) {
        CHECK(std::fabs(std::hypot(x[a], y[a]) - 4.f) < 1e-3f);
        for (int b = a + 1; b < 4; b++)
            CHECK(std::hypot(x[a] - x[b], y[a] - y[b]) > 6.f); // 4 x sqrt(3) apart
    }
    float u, v;
    player_spawn_offset(1, NAN, &u, &v);
    CHECK(std::isfinite(u) && std::fabs(u - 4.f) < 1e-3f);
    player_spawn_offset(2, 100.f, &u, &v);
    CHECK(std::hypot(u, v) <= 20.001f);
    player_spawn_offset(4, 4.f, &u, &v); // a fifth player: the next ring, not on guest 1's spot
    CHECK(std::hypot(u - x[1], v - y[1]) > 1.f);
}

// BUG-0975: the active set of a pass right after a fall of three levels does not fit the game's buffer; settled it does
static void active_set()
{
    const float sizes[17] = {10, 30, 100, 300, 1000, 3000, 1e4f, 3e4f, 1e5f, 3e5f, 1e6f, 3e6f, 1e7f, 3e7f, 1e8f, 3e8f, 1e9f};
    const float vb[12] = {-10, -7.5f, 0, 10, 7.5f, 0, -20, -15, 0, 20, 15, 0}; // ViewBoxes about the origin
    CHECK(level_of_food(0) == 1 && level_of_food(99) == 1 && level_of_food(327) == 4 && level_of_food(1000) == 10);
    double settled1 = active_tiles(1, 0, 1.f, vb, sizes, 17), settled4 = active_tiles(4, 327, 30.f, vb, sizes, 17);
    CHECK(settled1 < kActiveTileCap && settled4 < kActiveTileCap);
    CHECK(active_tiles(1, 0, 30.f, vb, sizes, 17) > 511); // 327 -> 0 with the level 4 scale: the crash
    CHECK(active_tiles(1, 0, NAN, vb, sizes, 17) > 511);  // garbage: no pass
}


// BUG-1309: the host's Cell state over a 512 kbit/s link (a queue of 400 ms that drops what does not fit, as
// tools/tests/netem.py's rate cap): 400 cells, the guest's nearest are the first indices of the "pool" order
// reversed (the old order sends them last). Per second of the steady state: how many of the nearest 100 cells
// reached the guest. Old: whole rounds in pool order every 0.1 s, the link keeps the first ~7 chunks of each.
static void link_pace()
{
    struct Link { // bytes/s, the time its queue is free again
        double rate = 64000, free_at = 0, queue = 0.4;
        uint32_t sent = 0, lost = 0;
        bool pass(double now, size_t bytes)
        {
            sent++;
            double depart = std::max(now, free_at) + bytes / rate;
            if (depart - now > queue) {
                lost++;
                return false;
            }
            free_at = depart;
            return true;
        }
    };
    for (bool fix : {true, false}) {
        Link link;
        LinkPace pace;
        const int kCells = 400, per = 14;
        std::vector<int> round; // cell ids; id < 100: the guest's nearest
        size_t next = 0, chunks = 0;
        uint64_t cell_bytes = 0;
        int near_seen_min = kCells;
        std::vector<double> seen(kCells, -1);
        for (int tick = 0; tick < 300; tick++) { // 30 s
            double now = tick * 0.1;
            if (fix) {
                pace.observe(now, link.sent, link.lost, cell_bytes);
                pace.refill(0.1);
                if (next >= chunks) {
                    size_t n = pace.round_cells(kCells);
                    round.clear();
                    for (size_t i = 0; i < n; i++)
                        round.push_back((int)i); // nearest first
                    next = 0;
                    chunks = (round.size() + per - 1) / per;
                }
                while (next < chunks && pace.may_send()) {
                    size_t k = next++, bytes = 9 + 63 * std::min<size_t>(per, round.size() - k * per) + 35;
                    cell_bytes += bytes;
                    pace.spent(bytes);
                    if (link.pass(now, bytes))
                        for (size_t i = k * per; i < std::min(round.size(), k * per + per); i++)
                            seen[round[i]] = now;
                }
            } else {
                for (int k = 0; k * per < kCells; k++) { // pool order: the nearest are the last indices
                    size_t bytes = 9 + 63 * per + 35;
                    if (link.pass(now + k * 1e-4, bytes))
                        for (int i = k * per; i < std::min(kCells, k * per + per); i++)
                            seen[kCells - 1 - i] = now;
                }
            }
            link.pass(now + 0.05, 120); // the player's own state and the reliable messages
            if (tick % 10 == 9 && tick >= 100) { // a second of the steady state (from 10 s on)
                int near = 0;
                for (int i = 0; i < 100; i++)
                    near += seen[i] > now - 1.0; // listed within the last second: the guest keeps its mirror
                near_seen_min = std::min(near_seen_min, near);
            }
        }
        printf("  link_pace %s: nearest 100 seen per second at least %d, rate %.0f B/s, cuts %u, raises %u, lost %u of %u\n", fix ? "paced" : "old",
               near_seen_min, pace.limited() ? pace.rate : -1.0, pace.cuts, pace.raises, link.lost, link.sent);
        if (fix) {
            CHECK(near_seen_min == 100); // every one of the nearest 100, every second
            CHECK(pace.limited() && pace.rate < 64000 && pace.rate > 20000);
            CHECK(pace.cuts >= 1);
        } else
            CHECK(near_seen_min < 30); // the old order: the nearest came last and the link dropped them
    }
    // a lossy link that is not full (3 % random loss) keeps whole rounds: never cut
    LinkPace p;
    uint32_t sent = 0, lost = 0;
    for (int t = 0; t < 100; t++) {
        sent += 100;
        lost += 3;
        p.observe(t * 0.1, sent, lost, (uint64_t)t * 26000);
    }
    CHECK(!p.limited() && p.cuts == 0);
    // after a cut the rate grows back when the loss is gone, and is unlimited above the ceiling
    LinkPace q;
    q.observe(0, 0, 0, 0);
    q.observe(0.5, 300, 210, 130000); // 70 % lost of 260 KB/s
    CHECK(q.limited() && q.rate > 60000 && q.rate < 70000);
    double r0 = q.rate;
    uint32_t s = 300;
    uint64_t b = 130000;
    for (int k = 2; k < 200 && q.limited(); k++) {
        s += 100;
        b += (uint64_t)(q.rate * 0.5); // the state used its rate
        q.observe(k * 0.5, s, 210, b);
    }
    CHECK(!q.limited() && q.raises > 0 && r0 > 0);
    CHECK(q.round_cells(900) == 900);
    LinkPace f;
    f.rate = 13200; // 13.2 KB/s: 80 cells in 0.4 s
    CHECK(f.round_cells(400) == 80 && f.round_cells(30) == 30);
}

// BUG-1333: the host's own cell changes 4DA56CA5 -> BAF1AD40 (a level rebuild); a guest without a cell of its own
// still shows 4DA56CA5 for ~0.5 s (its follow is on its way): its kin get the world's cell for the window, a guest
// that keeps 4DA56CA5 as its own choice gets its own kin again after it
static void own_cell_follow()
{
    cell_logic::OwnCellFollow f;
    const uint32_t a[3] = {0x4DA56CA5u, 0x3D97A8E4u, 0x40616200u}, b[3] = {0xBAF1AD40u, 0x3D97A8E4u, 0x40616200u},
                   c[3] = {0xE219E5D2u, 0x3D97A8E4u, 0x40616200u};
    f.seen(a, 10.0);
    CHECK(!f.follows(a, 10.0, 15.0)); // the first cell seen: no change, nobody follows
    f.seen(a, 20.0);
    CHECK(!f.follows(a, 20.0, 15.0));
    f.seen(b, 53.7); // the change
    CHECK(f.follows(a, 53.8, 15.0));  // a partner still on the previous cell
    CHECK(!f.follows(c, 53.8, 15.0)); // a partner with a cell of its own
    CHECK(!f.follows(b, 53.8, 15.0)); // one that has followed already (the world's cell anyway)
    CHECK(!f.follows(a, 69.0, 15.0)); // after the window: its own choice
    f.seen(b, 60.0);                  // the same cell again: the change time stays
    CHECK(f.follows(a, 60.0, 15.0));
    f.seen(a, 61.8); // back
    CHECK(f.follows(b, 61.9, 15.0));
    CHECK(!f.follows(a, 61.9, 15.0));
    printf("  own_cell_follow ok\n");
}

// the Cell audit fixes of 0.7.17 (BUG-1507..1514): with the fix (must hold) and without (shows the bug)
static void audit_0717()
{
    // BUG-1507: a spend owed while the host left the Cell stage, or owed in world 1 and back in Cell in world 2
    CHECK(owed_drop(true, false, false, 1, 0));
    CHECK(owed_drop(true, true, true, 1, 2));
    CHECK(!owed_drop(true, true, true, 1, 1));  // its own world: paid
    CHECK(!owed_drop(true, true, false, 1, 2)); // still in the editor: decided back in Cell
    CHECK(!owed_drop(false, false, false, 1, 2)); // 0.7.16.1: kept for any Cell game
    // BUG-1510: a plain shadow has no cells
    CHECK(!tile_entry_populated(false, true, true));
    CHECK(tile_entry_populated(false, true, false)); // the bug: a shadow counted as populated
    CHECK(tile_entry_populated(false, false, true));
    CHECK(!tile_entry_populated(true, false, false));
    // BUG-1511
    CHECK(breaking_state(7) && breaking_state(8) && breaking_state(9) && !breaking_state(0) && !breaking_state(6));
    // BUG-1512: a partner at scale 2 drawn in our scale 1 is twice as far out; bad scales leave the pose
    CHECK(partner_scale_k(2.f, 1.f) == 2.f && partner_scale_k(1.f, 1.f) == 1.f);
    CHECK(partner_scale_k(0.f, 1.f) == 1.f && partner_scale_k(NAN, 1.f) == 1.f && partner_scale_k(1.f, 0.f) == 1.f);
    CHECK(partner_scale_k(10000.f, 5000.f) == 2.f && partner_scale_k(15000.f, 5000.f) == 3.f);
    CHECK(partner_scale_k(5000.f, 15000.f) == 1.f / 3.f && partner_scale_k(15000.f, 0.5f) == 30000.f);
    for (float invalid : {NAN, INFINITY, -INFINITY, 0.01f, 15001.f, 1e30f})
        CHECK(partner_scale_k(invalid, 2.f) == 1.f && partner_scale_k(2.f, invalid) == 1.f);
    // BUG-1513: flag 8 only with a product
    CHECK(state_flags(false, false, true, true) == 12 && state_flags(false, false, true, false) == 4);
    CHECK(state_flags(true, true, false, true) == 3);
    // BUG-1514: one level down by the table's ratio, nothing else
    const float sizes[17] = {10, 30, 100, 300, 1000, 3000, 10000, 30000, 100000, 300000, 1e6f, 3e6f, 1e7f, 3e7f, 1e8f, 3e8f, 1e9f};
    float k = 0;
    CHECK(plant_shrink(3, 2, sizes, k) && std::fabs(k - 1.f / 3.f) < 1e-6f);
    CHECK(!plant_shrink(3, 1, sizes, k) && !plant_shrink(0, -1, sizes, k) && !plant_shrink(17, 16, sizes, k));
    CHECK(!plant_shrink(3, 2, nullptr, k));
    // BUG-1832: remote bite, skipped updates, late snapshot after a local bite, invalid levels.
    CHECK(plant_level_decreased(2, 1) && plant_level_decreased(3, 0) && plant_level_decreased(16, 15));
    CHECK(!plant_level_decreased(1, 2) && !plant_level_decreased(1, 1));
    CHECK(!plant_level_decreased(0, -1) && !plant_level_decreased(17, 16));
}

// BUG-1477 (lineage_cells_logic.h): players' old cells as wild species
static void lineage_registration()
{
    static lineage::Registrations queue;
    static unsigned callbacks;
    struct Host {
        void (*task)(void*) = nullptr;
        void* arg = nullptr;
        int requests = 0;
        void run_outside_frame(void (*fn)(void*), void* user)
        {
            ++requests;
            task = fn;
            arg = user;
        }
    } host;
    auto drain = [](void* arg) {
        if (queue.begin(arg)) {
            ++callbacks;
            queue.pending.clear();
        }
    };
    queue.request(&host, true, drain); // Own cells.
    CHECK(callbacks == 0 && host.requests == 1);
    CHECK(queue.add(1, 123, {1}) && queue.add(1, 123, {1}) && queue.add(2, 234, {2}));
    queue.request(&host, false, drain); // Received cells.
    CHECK(callbacks == 0 && host.requests == 1 && queue.pending.size() == 2);
    queue.withdraw(1, 123);
    CHECK(queue.pending.size() == 1 && queue.pending.front().owner == 2);
    if (host.task)
        host.task(host.arg);
    CHECK(callbacks == 1 && queue.pending.empty());
    queue.request(&host, false, drain);
    CHECK(host.requests == 1);
    CHECK(queue.add(2, 123, {3}));
    queue.request(&host, false, drain);
    void* old_session = host.arg;
    queue.reset();
    CHECK(queue.add(2, 345, {4}));
    queue.request(&host, false, drain);
    drain(old_session);
    CHECK(callbacks == 1 && queue.scheduled && queue.pending.size() == 1);
    drain(host.arg);
    CHECK(callbacks == 2 && queue.pending.empty());
    for (unsigned i = 0; i < lineage::kMaxPool; ++i)
        CHECK(queue.add(1, i + 1, {5}));
    CHECK(!queue.add(2, 100, {6}));
    queue.withdraw(1, 0);
    CHECK(queue.pending.empty());
}

static void lineage_rules()
{
    using namespace lineage;
    CHECK(offers(true, true, false) && offers(true, false, true));
    CHECK(!offers(true, false, false)); // a guest's cells never without its consent
    CHECK(!offers(false, true, true));  // the setting off: nobody's
    CHECK(host_swaps(true, {true, true}) && !host_swaps(true, {true, false}) && !host_swaps(false, {}));
    CHECK(host_swaps(true, {})); // the host alone
    std::vector<uint32_t> own;
    for (uint32_t i = 40; i > 0; i--)
        own.push_back(i);
    auto o = own_offer(own, 40, {39});
    CHECK(o.size() == kMaxPerPlayer && o[0] == 38); // newest first, without the cell played and the premade
    CHECK(std::find(o.begin(), o.end(), 40u) == o.end());
    CHECK(own_offer({0, 5}, 5, {}).empty());
    CHECK(diet_fits(true, false, true, false, false) && !diet_fits(true, false, false, true, false));
    CHECK(diet_fits(true, false, false, true, true));   // the prey-and-threat AI follows the model
    CHECK(!diet_fits(false, false, true, true, true));  // a model without a mouth never
    CHECK(diet_fits(true, true, false, true, false));   // an omnivore fits a herbivore species
    CHECK(spawn_fits(true, false, 5, 5) && spawn_fits(true, false, 4, 5));
    CHECK(!spawn_fits(true, false, 6, 5)); // a species of the level above: a giant
    CHECK(!spawn_fits(true, true, 5, 5) && !spawn_fits(false, false, 5, 5) && !spawn_fits(true, false, 5, 0));
    CHECK(roll(16, 17) && !roll(17, 17) && !roll(0, 0));
    CHECK(is_shared(0x7B123456u) && !is_shared(0x7B000000u) && !is_shared(0x7C123456u));
    Cand c;
    c.key = 0x7B000001u;
    c.owner = 2;
    CHECK(!ready(c, {1, 2}, 10, kLead));
    c.got[1] = 4;
    CHECK(!ready(c, {1, 2}, 8, kLead) && ready(c, {1, 2}, 9.5, kLead)); // the owner needs none of its own
    CHECK(!ready(c, {1, 2, 3}, 20, kLead));
    CHECK(withdrawn(c, 2, 0) && withdrawn(c, 2, 0x7B000001u) && !withdrawn(c, 2, 0x7B000002u) && !withdrawn(c, 1, 0));
}

static void solo_refill()
{
    // BUG-1408: the tiles made while the population was the host's are noted, a tile populated later is not
    RefusedTiles r;
    r.on_populated(5, true);
    r.on_populated(6, true);
    r.on_populated(7, false);
    CHECK(r.has(5) && r.has(6) && !r.has(7));
    r.on_populated(6, false); // populated again with the own pool (a level change repopulates every tile)
    CHECK(!r.has(6));
    r.on_populated(0x10005, true);
    r.prune([](uint32_t i) { return i != 5; }); // tile 5 freed, its slot reused by 0x10005
    CHECK(!r.has(5) && r.has(0x10005) && r.idx.size() == 1);
    // the solo start refills when released mirrors or edible food cells are sparse; off: never (0.7.16.1)
    CHECK(solo_refill_due(true, 0, false));
    CHECK(solo_refill_due(true, 3, false));  // B10.5: sparse released mirrors still trigger refill
    CHECK(solo_refill_due(true, 7, false));
    CHECK(solo_refill_due(true, 12, false, 2)); // B10.5: plenty of mirrors but < 4 food cells still refills
    CHECK(solo_refill_due(true, 12, true));
    CHECK(!solo_refill_due(true, 12, false)); // the host's mirrors became our cells: those are the tiles' population
    CHECK(!solo_refill_due(true, 12, false, 6));
    CHECK(!solo_refill_due(false, 0, true));
    // B10.5: post-solo grace window holds stray purge on empty/sparse post-editor packet until healthy or 2 s
    CHECK(post_solo_purge_ready(10.0, 0.0, 0));
    CHECK(!post_solo_purge_ready(10.5, 12.0, 0));
    CHECK(!post_solo_purge_ready(10.5, 12.0, 5));
    CHECK(post_solo_purge_ready(10.5, 12.0, 6));
    CHECK(post_solo_purge_ready(12.0, 12.0, 0));
    // a few tiles per pass, none over the budget
    CHECK(solo_refill_take(40, 4, 1, 1100) == 4);
    CHECK(solo_refill_take(3, 4, 1, 1100) == 3);
    CHECK(solo_refill_take(40, 4, 1100, 1100) == 0);
}

static void mirror_rot_smooth()
{
    // B10.6: smooth quaternion slerp across frames (no 1-frame snap), shortest-arc across q/-q, snap on >170 deg flip
    auto rot_z = [](float ang) -> Quat { return {0.f, 0.f, std::sin(ang * 0.5f), std::cos(ang * 0.5f)}; };
    auto yaw = [](const Quat& q) { return 2.f * std::atan2(q.z, q.w); };
    Quat q0 = rot_z(0.f), q90 = rot_z(1.5707963f);
    Quat step1 = blend_mirror_rot(q0, q90, 1.f / 60.f);
    float y1 = yaw(step1);
    CHECK(std::fabs(qnorm(step1) - 1.f) < 1e-4f);
    CHECK(y1 > 0.1f && y1 < 0.5f); // partial smooth turn in 1 frame (~18% of 90 deg)
    Quat q = q0;
    for (int i = 0; i < 30; i++)
        q = blend_mirror_rot(q, q90, 1.f / 60.f);
    CHECK(std::fabs(yaw(q) - 1.5707963f) < 0.02f); // converges smoothly within 0.5 s
    // Antipodal representation (-q90) takes the exact same short arc
    Quat neg90{-q90.x, -q90.y, -q90.z, -q90.w};
    Quat step_neg = blend_mirror_rot(q0, neg90, 1.f / 60.f);
    CHECK(std::fabs(yaw(step_neg) - y1) < 1e-4f);
    // Near-180-degree flip (> 170 deg) snaps directly
    Quat q175 = rot_z(175.f * 3.14159265f / 180.f);
    Quat snapped = blend_mirror_rot(q0, q175, 1.f / 60.f);
    CHECK(std::fabs(std::fabs(yaw(snapped)) - 175.f * 3.14159265f / 180.f) < 1e-3f);
    // wrap_angle_pi
    CHECK(std::fabs(wrap_angle_pi(6.2831853f) - 0.f) < 1e-4f);
    CHECK(std::fabs(wrap_angle_pi(4.0f) - (4.0f - 6.2831853f)) < 1e-4f);
}

static void dna_nonneg()
{
    // BUG-1538: Cell DNA = DNAForFood(food) - spent never goes negative, while part-sell refunds (spent < 0) survive
    CHECK(clamp_spent(40, 25, true) == 25);   // concurrent shared-pool overspend capped at DNAForFood
    CHECK(clamp_spent(40, 25, false) == 40);  // switch off: old negative-DNA behaviour (25 - 40 = -15)
    CHECK(clamp_spent(15, 25, true) == 15);   // normal spend unchanged
    CHECK(clamp_spent(-15, 25, true) == -15); // selling starting parts gives positive refund DNA
    CHECK(clamp_spent(40, -1, true) == 40);   // unknown DNAForFood: left unchanged

    // Own-wallet 5-6 s gap (host in editor): wsync caches host_spent for 6 s; own_spent must not expire at 5 s
    bool clamped = false;
    int old_gap = guest_want_spent(/*host*/ 20, /*own*/ 0, /*age*/ 5.5, /*pending*/ 20, true, false, 25, &clamped);
    CHECK(old_gap == 40 && !clamped); // old 5 s timeout added pending onto host_spent -> DNA = -15
    int fixed_gap = guest_want_spent(20, 0, 5.5, 20, true, true, 25, &clamped);
    CHECK(fixed_gap == 20 && !clamped); // uses own_spent (0) + pending (20) = 20 -> DNA = +5

    // Shared pool (no own_spent) or food drop: result capped at DNAForFood
    int capped = guest_want_spent(20, -1, 0.0, 20, true, true, 25, &clamped);
    CHECK(capped == 25 && clamped);
    int food_drop = guest_want_spent(25, 25, 0.2, 0, true, true, 20, &clamped);
    CHECK(food_drop == 20 && clamped);
}

static void rescale_origin()
{
    // BUG-1394: WorldScaleStep recentering threshold is |cam|^2 > 1e6 (1000 m from origin).
    CHECK(!rescale_needs_origin_hold(true, true, true, 0.f, 0.f, 0.f));
    CHECK(!rescale_needs_origin_hold(true, true, true, 1000.f, 0.f, 0.f)); // boundary: 1e6 is not > 1e6
    CHECK(rescale_needs_origin_hold(true, true, true, 1001.f, 0.f, 0.f));
    CHECK(rescale_needs_origin_hold(true, true, true, 800.f, 800.f, 0.f)); // 1.28e6 > 1e6
    CHECK(!rescale_needs_origin_hold(false, true, true, 1200.f, 0.f, 0.f)); // switch off
    CHECK(!rescale_needs_origin_hold(true, false, true, 1200.f, 0.f, 0.f)); // solo / disconnected
    CHECK(!rescale_needs_origin_hold(true, true, false, 1200.f, 0.f, 0.f)); // scale not moving
    CHECK(!rescale_needs_origin_hold(true, true, true, std::nanf(""), 0.f, 0.f));

    // Restoring saved cCellUI+0x48 scales by old_scale / new_scale (matching Cell_RescaleAbout around origin)
    float saved[3] = {1200.f, -300.f, 0.f}, out[3] = {};
    rescale_restore_cam(saved, 1.0f, 1.5f, out);
    CHECK(std::fabs(out[0] - 800.f) < 1e-3f && std::fabs(out[1] + 200.f) < 1e-3f && out[2] == 0.f);
    // Unchanged scale -> exact restore; invalid scale -> safe fallback (factor 1)
    rescale_restore_cam(saved, 1.25f, 1.25f, out);
    CHECK(out[0] == 1200.f && out[1] == -300.f && out[2] == 0.f);
    rescale_restore_cam(saved, 1.0f, 0.0f, out);
    CHECK(out[0] == 1200.f && out[1] == -300.f && out[2] == 0.f);
}

static void friendly_fire()
{
    // BUG-0899: Cell friendly fire PvP sentinel encoding, damage clamp, cooldown, and host routing
    uint8_t target = 99;
    CHECK(!decode_pvp_target(0xFFFFFFFFu, &target)); // host -> guest hurt_avatar sentinel
    CHECK(!decode_pvp_target(0u, &target));          // regular cell index
    CHECK(!decode_pvp_target(0x00010005u, &target)); // regular cell index with generation
    for (uint8_t p = 0; p < 7; p++) {
        uint32_t enc = encode_pvp_target(p);
        CHECK(decode_pvp_target(enc, &target) && target == p);
    }
    CHECK(pvp_damage(-5) == 1 && pvp_damage(0) == 1 && pvp_damage(3) == 3 && pvp_damage(999) == 255);
    // BUG-1955: direct host hits and relayed hits are subject to the same live FF setting and cap.
    CHECK(forwarded_hit_damage(48, true, true, false) == 10);
    CHECK(forwarded_hit_damage(4, true, true, false) == 4);
    CHECK(forwarded_hit_damage(0, true, true, false) == 0);
    CHECK(forwarded_hit_damage(4, true, false, false) == 0);
    CHECK(forwarded_hit_damage(4, true, true, true) == 0);
    CHECK(forwarded_hit_damage(14, false, false, false) == 14);
    // BUG-1956: ignored hits do not change helper eligibility or trigger another lethal hit.
    CHECK(can_take_player_hit(1, false, false, false, 0));
    CHECK(!can_take_player_hit(0, false, false, false, 0));
    CHECK(!can_take_player_hit(-2, false, false, false, 0));
    CHECK(!can_take_player_hit(1, true, false, false, 0));
    CHECK(!can_take_player_hit(1, false, true, false, 0));
    CHECK(!can_take_player_hit(1, false, false, true, 0));
    for (int state : {7, 8, 9})
        CHECK(!can_take_player_hit(1, false, false, false, state));
    CHECK(pvp_hit_ready(10.0, 0.0));
    CHECK(!pvp_hit_ready(10.2, 10.0));
    CHECK(pvp_hit_ready(10.5, 10.0));
    CHECK(route_pvp_hit(false, false, 1, 0, true) == PvpRoute::Refuse);
    CHECK(route_pvp_hit(true, true, 1, 0, true) == PvpRoute::Refuse);
    CHECK(route_pvp_hit(true, false, 1, 1, true) == PvpRoute::Refuse);
    CHECK(route_pvp_hit(true, false, 1, 0, false) == PvpRoute::HurtHost);
    CHECK(route_pvp_hit(true, false, 1, 2, true) == PvpRoute::ForwardGuest);
    CHECK(route_pvp_hit(true, false, 1, 2, false) == PvpRoute::Refuse);
}

static void resource_kinds()
{
    const char* names[] = {"other", "rock", "meat", "plant", "bubble", "poison", "part", "nanite"};
    for (int type = 0; type < 8; ++type)
        CHECK(!strcmp(resource_kind(type, 0), names[type]));
    CHECK(!strcmp(resource_kind(2, 1), "creature"));
    CHECK(!strcmp(resource_kind(2, -1), "creature"));
    CHECK(!strcmp(resource_kind(3, 1), "plant"));
    CHECK(!strcmp(resource_kind(8, 1), "other"));
}

// ---- BUG-2147: Production cellsync.cpp meal & editor-spend lifetime harness (host & guest) ----
namespace modes {
uint32_t current_world() { return 88; }
} // namespace modes

namespace bug2147_sim {
static net::Writer last_wire;
struct FakeSession {
    bool connected() const { return true; }
    void send_reliable_to(int id, int msg, const net::Writer& w)
    {
        if (id == 0 && msg == net::MSG_CELL_FOOD)
            last_wire = w;
    }
};
static FakeSession sess;
struct HostAPI {
    double now = 100.0;
    double time_seconds() const { return now; }
    void log(int, int, const char*, ...) const {}
};
static HostAPI api;
static HostAPI* H = &api;
constexpr int M = 1, SK_INFO = 1;
struct Context {
    FakeSession* sess = &bug2147_sim::sess;
    void (*food_cause)(int, int, int) = nullptr;
};
static Context C;
static bool g_fix_dna_nonneg = true;
static bool g_fix_elsewhere_spend = true;
static unsigned g_dna_clamped = 0;
static unsigned g_elsewhere_spend_refused = 0;
static unsigned g_elsewhere_spend_held = 0;
static bool in_cell() { return true; }
static bool avatar() { return true; }
static bool rivals_active() { return false; }
static bool not_host_world() { return false; }
static int dna_for_food_now() { return 100; }
template <class T>
static T& F(uint8_t* ptr, int off)
{
    return *reinterpret_cast<T*>(ptr + off);
}
namespace net {
using ::net::MSG_CELL_FOOD;
using ::net::Family;
using ::net::Reader;
using ::net::Writer;
static bool is_player(const FakeSession&, uint8_t id) { return id == 1; }
} // namespace net
namespace own_progress {
static bool active() { return false; }
} // namespace own_progress
namespace own_world {
static bool peer_elsewhere(uint8_t) { return false; }
} // namespace own_world
namespace coop_core {
static bool dna_own_wallet(uint8_t, net::Family) { return false; }
static void dna_own_cell_spend(uint8_t, int, int, int) {}
} // namespace coop_core
namespace trace {
static void ev(const char*, const char*, const char*, ...) {}
} // namespace trace

namespace guest {
using namespace bug2147_sim;
static bool is_host() { return false; }
static bool is_guest() { return true; }
static int32_t counters[16]{};
static uint8_t* S() { return reinterpret_cast<uint8_t*>(counters); }
static int& food = counters[0x1C / 4];
static int& spent = counters[0x2C / 4];
static int g_pend_food = 0, g_food_sent = -1, g_plant_sent = -1;
static bool g_pend_plant = false;
static std::vector<int> g_host_pvp_cd, g_food_tx;
static double g_last_hurt_at = -100.0;
static void food_in_step(std::function<void()> f) { f(); }
static void o_AddFood(int n, bool) { food += n; }
static void sync_mating_call_unlock(uint8_t*) {}
static void spend_forget(int id);
#define CELLSYNC_MEAL_SYNC_ONLY
#include "cellsync.cpp"
#undef CELLSYNC_MEAL_SYNC_ONLY

static world_id::Tracker tracker;
static bool step_world(world_id::Frame f)
{
    if (!tracker.step(f))
        return false;
    world_change_meals();
    return true;
}
static void eat(int n)
{
    g_pend_food = n;
    g_pend_plant = true;
    food += n;
    uint32_t meal = g_meals.sent(g_pend_food);
    wire::cell::FoodGuest fg;
    fg.amount = g_pend_food;
    fg.plant = g_pend_plant;
    fg.has_meal = true;
    fg.meal = meal;
    net::Writer w;
    fg.write(w);
    C.sess->send_reliable_to(0, net::MSG_CELL_FOOD, w);
    g_pend_food = 0;
}
static void spend(int d)
{
    g_own_ed_before = spent;
    g_own_ed_due = true;
    spent += d;
    spend_measure();
}
static void hard_reset()
{
    std::memset(counters, 0, sizeof(counters));
    session_end_meals();
    g_spends_sent = g_spends_got = g_spends_owed_paid = g_spends_acked = 0;
    tracker = world_id::Tracker{};
}
} // namespace guest

namespace host {
using namespace bug2147_sim;
static bool is_host() { return true; }
static bool is_guest() { return false; }
static int32_t counters[16]{};
static uint8_t* S() { return reinterpret_cast<uint8_t*>(counters); }
static int& food = counters[0x1C / 4];
static int& spent = counters[0x2C / 4];
static int g_pend_food = 0, g_food_sent = -1, g_plant_sent = -1;
static bool g_pend_plant = false;
static std::vector<int> g_host_pvp_cd, g_food_tx;
static double g_last_hurt_at = -100.0;
static std::vector<std::function<void()>> step_tasks;
static void food_in_step(std::function<void()> f) { step_tasks.emplace_back(std::move(f)); }
static void o_AddFood(int n, bool) { food += n; }
static void sync_mating_call_unlock(uint8_t*) {}
static void spend_forget(int id);
#define CELLSYNC_MEAL_SYNC_ONLY
#include "cellsync.cpp"
#undef CELLSYNC_MEAL_SYNC_ONLY

static world_id::Tracker tracker;
static bool step_world(world_id::Frame f)
{
    if (!tracker.step(f))
        return false;
    world_change_meals();
    return true;
}
static void accept_last_wire()
{
    net::Reader r(last_wire.data.data(), last_wire.size());
    host_food_msg_in(1, r);
    auto tasks = std::move(step_tasks);
    step_tasks.clear();
    for (auto& t : tasks)
        t();
}
static void hard_reset()
{
    std::memset(counters, 0, sizeof(counters));
    step_tasks.clear();
    session_end_meals();
    g_spends_sent = g_spends_got = g_spends_owed_paid = g_spends_acked = 0;
    tracker = world_id::Tracker{};
}
} // namespace host

static void receive_acks()
{
    std::vector<std::pair<int, uint32_t>> sa;
    CHECK(host::spend_acks(sa));
    for (auto [id, seq] : sa)
        if (id == 1)
            guest::spend_acked(seq);
    guest::spent = guest::spent_guest_want(host::spent);
    uint32_t fack = host::g_food_ack.count(1) ? host::g_food_ack[1] : 0;
    guest::food += guest::g_meals.diff(host::food, true, fack, 0, guest::food, true);
}
} // namespace bug2147_sim

static void test_bug2147_cell_reload_meal_ids()
{
    printf("BUG-2147: Cell world reload keeps per-connection meal IDs and host food/spend acks aligned\n");
    using namespace bug2147_sim;
    constexpr world_id::Frame start_f{stage_epoch::kCell, 1, 88, nullptr};
    constexpr world_id::Frame reload_f{stage_epoch::kCell, 2, 88, nullptr};

    auto run_scenario = [&](const char* mode) {
        guest::hard_reset();
        host::hard_reset();
        CHECK(!guest::step_world(start_f));
        CHECK(!host::step_world(start_f));

        // Start at 200 food, eat 2x2, spend 5 -> both at 204 and 5, ack=3.
        host::food = guest::food = 200;
        guest::eat(2);
        host::accept_last_wire();
        guest::eat(2);
        host::accept_last_wire();
        guest::spend(5);
        ::net::Writer pre_reload_spend = last_wire;
        host::accept_last_wire();
        receive_acks();
        CHECK(host::food == 204 && host::spent == 5);
        CHECK(guest::food == 204 && guest::spent == 5 && guest::g_spend_pending == 0);
        CHECK(host::g_food_ack.count(1) && host::g_food_ack[1] == 3u);
        CHECK(host::g_spend_acked.count(1) && host::g_spend_acked[1] == 3u);

        // Replaying the last spend before reload must be a no-op.
        host::accept_last_wire();
        CHECK(host::spent == 5 && host::g_spends_got == 1u);

        if (strcmp(mode, "editor") == 0) {
            CHECK(!guest::step_world({stage_epoch::kEditor}));
            CHECK(!guest::step_world(start_f));
        } else if (strcmp(mode, "guest_reload") == 0) {
            CHECK(guest::step_world({}));
            CHECK(guest::step_world(reload_f));
        } else if (strcmp(mode, "both_reload") == 0) {
            CHECK(guest::step_world({}));
            CHECK(guest::step_world(reload_f));
            CHECK(host::step_world({}));
            CHECK(host::step_world(reload_f));
            // Stale pre-reload spend replay after both reload must STILL be rejected as duplicate.
            last_wire = pre_reload_spend;
            host::accept_last_wire();
            CHECK(host::spent == 5 && host::g_spends_got == 1u);
        } else if (strcmp(mode, "session_reset") == 0) {
            guest::session_end_meals();
            host::player_leave_meals(1);
            CHECK(guest::g_meals.seq == 0u);
            CHECK(host::g_food_ack.empty() && host::g_spend_acked.empty());
        }

        // After reload/reset: eat 2, spend 3, eat 2 -> both MUST reach 208 and 8 with no pending spend.
        guest::eat(2);
        host::accept_last_wire();
        receive_acks();
        guest::spend(3);
        ::net::Writer post_spend = last_wire;
        host::accept_last_wire();
        receive_acks();
        guest::eat(2);
        ::net::Writer post_food = last_wire;
        host::accept_last_wire();
        receive_acks();

        CHECK(host::food == 208 && host::spent == 8);
        CHECK(guest::food == 208 && guest::spent == 8 && guest::g_spend_pending == 0);

        // Duplicate replays of post-reload spend and food must be no-op.
        last_wire = post_spend;
        host::accept_last_wire();
        last_wire = post_food;
        host::accept_last_wire();
        CHECK(host::food == 208 && host::spent == 8);
    };

    run_scenario("editor");
    run_scenario("guest_reload");
    run_scenario("both_reload");
    run_scenario("session_reset");

    // Stale pending actions (unacked meal, pending spend, owed spend) drop on world reset while seq stays monotonic.
    {
        guest::hard_reset();
        host::hard_reset();
        CHECK(!guest::step_world(start_f));
        CHECK(!host::step_world(start_f));
        host::food = guest::food = 200;

        guest::eat(2);    // unacked on guest, never delivered to host
        guest::spend(5);  // pending spend on guest, never delivered to host
        // Simulate an owed spend on host from old world (cell=false queues into g_spend_owed).
        host::spend_in(1, 4, 2, false);
        CHECK(!guest::g_meals.unacked.empty() && guest::g_spend_pending == 5 && host::spend_owed());
        const uint32_t seq_before = guest::g_meals.seq;
        CHECK(seq_before == 2u);

        CHECK(guest::step_world({}));
        CHECK(guest::step_world(reload_f));
        CHECK(host::step_world({}));
        CHECK(host::step_world(reload_f));
        CHECK(guest::g_meals.unacked.empty());
        CHECK(guest::g_spend_pending == 0);
        CHECK(!host::spend_owed());
        CHECK(guest::g_meals.seq == seq_before);
    }
}

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--old-trim"))
            g_meals_trim = false; // the 0.7.3.0 code: meals_old_host must fail
    resource_kinds();
    slots();
    deferred_cell_removal();
    deferred_cell_kill();
    deferred_guest_attack();
    guest_hit_before_gone();
    deferred_mirror_death();
    cell_mirror_priority();
    cell_task_reentry();
    cell_message_tasks();
    spawn_slot();
    player_spawn_slots();
    rounds();
    meals();
    meals_old_host();
    body();
    ko();
    meals_away();
    numerics();
    partner_tiles();
    once();
    kill_word_ko();
    active_set();
    link_pace();
    own_cell_follow();
    audit_0717();
    lineage_rules();
    lineage_registration();
    solo_refill();
    mirror_rot_smooth();
    dna_nonneg();
    rescale_origin();
    friendly_fire();
    // BUG-1630: predator swallow-whole targeting our avatar is routed through knockout
    CHECK(ko_victim_swallow_block(true, true, 9, true, false));
    CHECK(ko_victim_swallow_block(true, true, 10, true, false));
    CHECK(!ko_victim_swallow_block(true, true, 1, true, false));
    CHECK(!ko_victim_swallow_block(true, true, 9, false, false));
    CHECK(!ko_victim_swallow_block(true, true, 9, true, true)); // puppets handled separately
    CHECK(!ko_victim_swallow_block(false, true, 9, true, false));
    // BUG-1631: per-player knockout cooldown after revive
    CHECK(!ko_on_cooldown(10.0, 0.0, true));
    CHECK(ko_on_cooldown(10.0, 40.0, true));
    CHECK(!ko_on_cooldown(40.0, 40.0, true));
    CHECK(!ko_on_cooldown(10.0, 40.0, false));
    CHECK(std::abs(ko_cooldown_left(15.0, 40.0, true) - 25.0) < 1e-6);
    CHECK(ko_cooldown_left(45.0, 40.0, true) == 0.0);
    // BUG-1649: state_flags bit 7 marks mate cells so guests protect host's mate and other guests' mate copies
    CHECK((state_flags(false, false, false, false, true) & kStateFlagMate) != 0);
    CHECK((state_flags(false, false, false, false, false) & kStateFlagMate) == 0);
    CHECK((state_flags(true, false, true, true, true) & (1 | 4 | 8 | kStateFlagMate)) == (1 | 4 | 8 | kStateFlagMate));
    // BUG-1685: killer / War / recent FF attacker excluded from proximity auto-revive
    CHECK(can_partner_revive(true, false, false, 100.0, -1.0, true));
    CHECK(!can_partner_revive(true, true, false, 100.0, -1.0, true));   // partner KO
    CHECK(!can_partner_revive(true, false, true, 100.0, -1.0, true));   // at War
    CHECK(!can_partner_revive(true, false, false, 100.0, 95.0, true));  // recent FF attacker (< 15 s)
    CHECK(can_partner_revive(true, false, false, 120.0, 95.0, true));   // FF hit expired (> 15 s)
    CHECK(can_partner_revive(true, false, false, 100.0, 95.0, false));  // fix off -> legacy allows
    CHECK(can_partner_revive(false, false, true, 100.0, 95.0, true));   // non-helper distance query
    // BUG-1685: KO blocks all aggressive ExecuteInteraction kinds except push (1) and incoming poison (0x11)
    CHECK(ko_blocks_exec_inter(true, true, 6, true));
    CHECK(ko_blocks_exec_inter(true, true, 9, true));
    CHECK(ko_blocks_exec_inter(true, true, 0x14, true));
    CHECK(ko_blocks_exec_inter(true, true, 0x15, true));
    CHECK(!ko_blocks_exec_inter(true, true, 1, true));
    CHECK(!ko_blocks_exec_inter(true, true, 0x11, true));
    CHECK(!ko_blocks_exec_inter(true, false, 6, true));
    CHECK(!ko_blocks_exec_inter(false, true, 6, true)); // legacy only blocked 9/10
    // BUG-1686: preserve_plant_food keeps herbivore/omnivore diet axis intact on food total updates
    CHECK(preserve_plant_food(100, 100, 300, false) == 300); // pure herbivore stays 100% plant
    CHECK(preserve_plant_food(100, 50, 300, false) == 150);  // 50/50 omnivore stays 50% plant
    CHECK(preserve_plant_food(100, 0, 300, false) == 0);     // pure carnivore stays 0% plant
    CHECK(preserve_plant_food(0, 0, 200, true) == 200);      // empty food herbivore gets plant
    CHECK(preserve_plant_food(0, 0, 200, false) == 0);       // empty food carnivore gets meat
    // BUG-1705 (CELL-01): epic_weak_part_valid & sanitize_interact_vectors
    {
        int r14 = 1, r18 = 2, other = 3;
        CHECK(epic_weak_part_valid(&r14, &r14, &r18, 6));
        CHECK(epic_weak_part_valid(&r14, &r14, &r18, 7));
        CHECK(!epic_weak_part_valid(&r14, &r14, &r18, 8));
        CHECK(epic_weak_part_valid(&r18, &r14, &r18, 8));
        CHECK(epic_weak_part_valid(&r18, &r14, &r18, 13));
        CHECK(!epic_weak_part_valid(&r18, &r14, &r18, 14));
        CHECK(!epic_weak_part_valid(&other, &r14, &r18, 6));
        CHECK(!epic_weak_part_valid(nullptr, &r14, &r18, 6));

        float hp[3] = {1e9f, NAN, -2e6f};
        float nm[3] = {0.f, 0.f, 0.f};
        float fb[3] = {1.f, 2.f, 3.f};
        sanitize_interact_vectors(hp, nm, fb, 2.f);
        CHECK(hp[0] == 1e5f && hp[1] == 2.f && hp[2] == -1e5f);
        CHECK(nm[0] == 1.f && nm[1] == 0.f && nm[2] == 0.f);
        float nm2[3] = {3.f, 4.f, 0.f};
        sanitize_interact_vectors(hp, nm2, fb, 1.f);
        CHECK(std::fabs(nm2[0] - 0.6f) < 1e-4f && std::fabs(nm2[1] - 0.8f) < 1e-4f);
    }
    // BUG-1705 (CELL-02, CELL-03, CELL-07): ACT_GONE target validation, FF cap + Host cooldown, MSG_CELL_KO validation
    {
        CHECK(act_gone_target_valid(true, false, false, 3, 0, 2, 1));        // plant
        CHECK(act_gone_target_valid(true, false, false, 2, 0, 2, 1));        // meat
        CHECK(act_gone_target_valid(true, false, false, 6, 0, 2, 1));        // part
        CHECK(act_gone_target_valid(true, false, false, 2, 0x1006, 1, 5));   // small prey
        CHECK(!act_gone_target_valid(false, false, false, 3, 0, 1, 1));      // dead/dying
        CHECK(!act_gone_target_valid(true, true, false, 3, 0, 1, 1));        // invulnerable
        CHECK(!act_gone_target_valid(true, false, true, 2, 0x1006, 1, 5));   // locked17c
        CHECK(!act_gone_target_valid(true, false, false, 1, 0, 1, 1));       // rock
        CHECK(!act_gone_target_valid(true, false, false, 5, 0, 1, 1));       // poison
        CHECK(!act_gone_target_valid(true, false, false, 2, 0x1006, 3, 5));  // giant predator/epic
        CHECK(!act_gone_target_valid(true, false, false, 2, 0x1006, 1, 99)); // high-HP epic

        CHECK(pvp_ff_damage(-5) == 1 && pvp_ff_damage(0) == 1 && pvp_ff_damage(7) == 7 && pvp_ff_damage(255) == 10);
        HostPvpCooldown cd;
        CHECK(cd.ready_and_stamp(1, 0, 10.0));
        CHECK(!cd.ready_and_stamp(1, 0, 10.2));  // blocked within 0.45 s cooldown
        CHECK(cd.ready_and_stamp(1, 2, 10.2));   // separate target allowed
        CHECK(cd.ready_and_stamp(1, 0, 10.5));   // allowed after 0.45 s
        cd.clear_player(1);
        CHECK(cd.ready_and_stamp(1, 0, 10.55));  // reset after player leave

        CHECK(cell_ko_msg_valid(false, true, 1, 1, 1, 4));
        CHECK(!cell_ko_msg_valid(true, true, 1, 1, 1, 4));  // rejected in Rivals
        CHECK(!cell_ko_msg_valid(false, true, 1, 2, 1, 4)); // guest spoofing another id
        CHECK(!cell_ko_msg_valid(false, false, 0, 4, 1, 4)); // out-of-range id on Guest
        CHECK(!cell_ko_msg_valid(false, false, 0, 1, 4, 4)); // invalid state > KO_RESPAWNED
    }
    // BUG-1707 (CELL-06) / BUG-2244: RefusedTiles pool binding prevents ABA across worlds without wiping fresh Cell entry
    {
        RefusedTiles rt;
        CHECK(rt.bind_pool(0x1000u));
        rt.on_populated(0x00010005u, true);
        CHECK(rt.has(0x00010005u));
        // Same cCellGame* pool stays intact (e.g. RebuildLevel followed by solo_refill_start in the same world)
        CHECK(!rt.bind_pool(0x1000u));
        CHECK(rt.has(0x00010005u));
        // Switching to a different cCellGame* clears stale generation-1 indices (BUG-1707)
        CHECK(rt.bind_pool(0x2000u));
        CHECK(!rt.has(0x00010005u));
        rt.on_populated(0x00010005u, true);
        CHECK(rt.has(0x00010005u));
        // Leaving Cell (0) clears pool_id and indices so re-entering at a reused address starts clean
        CHECK(rt.bind_pool(0u));
        CHECK(!rt.has(0x00010005u));
        CHECK(rt.bind_pool(0x2000u));
        CHECK(!rt.has(0x00010005u));
    }
    // BUG-1771 (EARLY-02, EARLY-03, EARLY-04): scale_diff_levels for diverged Guest Cell level,
    // clamp_spent post-food restore, and helper exclusion for KO / recent FF / War partners.
    {
        // EARLY-03: Host at level 1 (food 0), Guest at level 5 (food 400) swallows a level 4 prey
        int guest_lvl = level_of_food(400);
        int host_lvl = level_of_food(0);
        CHECK(guest_lvl == 5 && host_lvl == 1);
        int sdiff_guest = scale_diff_levels(guest_lvl, 4);
        int sdiff_host = scale_diff_levels(host_lvl, 4);
        CHECK(sdiff_guest == 1 && sdiff_host == 4);
        CHECK(act_gone_target_valid(true, false, false, 2, 0x1006, sdiff_guest, 5));
        CHECK(!act_gone_target_valid(true, false, false, 2, 0x1006, sdiff_host, 5));
        CHECK(scale_diff_levels(10, 1) == 0);
        CHECK(scale_diff_levels(1, 10) == 4);

        // EARLY-02: clamping spent against 0 food zeroes it; clamping after food restore preserves spent
        CHECK(clamp_spent(150, 0, true) == 0);
        CHECK(clamp_spent(150, 200, true) == 150);

        // EARLY-04: KO'd, War, or recent FF partner cannot be a helper (symbiosis / respawn anchor)
        CHECK(!can_partner_revive(true, true, false, 100.0, -1.0, true));
        CHECK(!can_partner_revive(true, false, true, 100.0, -1.0, true));
        CHECK(!can_partner_revive(true, false, false, 100.0, 95.0, true));
        CHECK(can_partner_revive(true, false, false, 100.0, 50.0, true));
    }
    // BUG-1807 (GD-04, GD-25): Cell Together KO timeout cooldown/HP/rescue-range and out-of-combat regen gate
    {
        // GD-04: KO timeout respawn cooldown (45 s), respawn HP (3), rescue radius (80 m)
        CHECK(kKoTimeoutCooldown == 45.0);
        CHECK(kKoRespawnHp == 3);
        CHECK(kKoRescueMaxDist == 80.f);
        CHECK(ko_partner_in_rescue_range(0.f));
        CHECK(ko_partner_in_rescue_range(30.f));
        CHECK(ko_partner_in_rescue_range(70.f));
        CHECK(ko_partner_in_rescue_range(80.f));
        CHECK(!ko_partner_in_rescue_range(80.1f));
        CHECK(!ko_partner_in_rescue_range(300.f));
        CHECK(!ko_partner_in_rescue_range(-1.f));
        CHECK(!ko_partner_in_rescue_range(NAN));
        CHECK(!ko_partner_in_rescue_range(INFINITY));

        double rev_cd = ko_next_cooldown_until(100.0, true, true);
        double to_cd = ko_next_cooldown_until(100.0, false, true);
        CHECK(std::fabs(rev_cd - 130.0) < 1e-6);
        CHECK(std::fabs(to_cd - 145.0) < 1e-6);
        CHECK(ko_on_cooldown(130.0, to_cd, true));
        CHECK(std::fabs(ko_cooldown_left(130.0, to_cd, true) - 15.0) < 1e-6);
        CHECK(ko_on_cooldown(144.9, to_cd, true));
        CHECK(!ko_on_cooldown(145.0, to_cd, true));
        CHECK(ko_next_cooldown_until(100.0, false, false) == 0.0);
        CHECK(ko_next_cooldown_until(100.0, true, false) == 0.0);
        CHECK(ko_next_cooldown_until(NAN, false, true) == 0.0);

        // GD-25: proximity regen requires >= 5 s out of combat since last damage taken and partner within 8 m
        CHECK(kRegenCombatCooldown == 5.0);
        CHECK(kRegenRadius == 8.f);
        CHECK(regen_combat_ready(10.0, -100.0));
        CHECK(regen_combat_ready(10.0, 0.0));
        CHECK(!regen_combat_ready(10.0, 10.0));
        CHECK(!regen_combat_ready(12.5, 10.0));
        CHECK(!regen_combat_ready(14.99, 10.0));
        CHECK(regen_combat_ready(15.0, 10.0));
        CHECK(regen_combat_ready(25.0, 10.0));
        CHECK(regen_combat_ready(8.0, 10.0));    // clock jump backwards does not lock regen
        CHECK(!regen_combat_ready(NAN, 10.0));
        CHECK(regen_combat_ready(10.0, NAN));
    }
    // BUG-2035: Cell hurt damage-type -> animation ID mapping (DamageCell jump table 0x00E7AA0C) & KO tag formatting
    {
        CHECK(cellsync::hurt_anim_for_dmg_type(1) == 0x0E); // electric
        CHECK(cellsync::hurt_anim_for_dmg_type(3) == 0x0F); // poison
        CHECK(cellsync::hurt_anim_for_dmg_type(5) == 0x11);
        CHECK(cellsync::hurt_anim_for_dmg_type(0) == 0x10);
        CHECK(cellsync::hurt_anim_for_dmg_type(2) == 0x10); // bite
        CHECK(cellsync::hurt_anim_for_dmg_type(4) == 0x10); // spike
        CHECK(cellsync::hurt_anim_for_dmg_type(6) == 0x10);
        CHECK(cellsync::hurt_anim_for_dmg_type(-1) == 0x10);
        CHECK(cellsync::hurt_anim_for_dmg_type(99) == 0x10);

        CHECK(cellsync::format_downed_partner_tag(9.2f) == "DOWN 10s");
        CHECK(cellsync::format_downed_partner_tag(1.0f) == "DOWN 1s");
        CHECK(cellsync::format_downed_partner_tag(0.05f) == "DOWN 1s");
        CHECK(cellsync::format_downed_partner_tag(4.3f, "ПОВЕРЖЕН ", "с") == "ПОВЕРЖЕН 5с");
        CHECK(cellsync::format_downed_partner_tag(0.0f).empty());
        CHECK(cellsync::format_downed_partner_tag(-2.0f).empty());
        CHECK(cellsync::format_downed_partner_tag(NAN).empty());
        CHECK(cellsync::format_downed_partner_tag(INFINITY).empty());
    }
    // P0-05 & VA-P1-08: FUN_00e7a190 cell step policy (Host mate copies, puppets, and all Guest mirrors skip all
    // before FUN_00e76a80 electric/poison step; Guest solo pool and Host NPCs run normally)
    {
        CHECK(cell_step_policy(false, true, false, false, true, false, false, false) == CellStepAction::RunNormal);
        CHECK(cell_step_policy(true, true, false, false, true, false, false, false) == CellStepAction::SkipAll);
        CHECK(cell_step_policy(true, true, false, false, false, false, false, false) == CellStepAction::RunNormal);
        CHECK(cell_step_policy(true, false, true, false, false, true, false, false) == CellStepAction::SkipAll);
        CHECK(cell_step_policy(true, false, true, false, false, true, true, false) == CellStepAction::SkipAll);
        CHECK(cell_step_policy(true, false, true, true, false, true, false, false) == CellStepAction::RunNormal);
        CHECK(cell_step_policy(true, false, true, false, false, false, false, false) == CellStepAction::RunNormal);
        CHECK(cell_step_policy(true, true, false, false, false, false, false, true) == CellStepAction::SkipAll);
        CHECK(cell_step_policy(true, false, true, false, false, false, false, true) == CellStepAction::SkipAll);
    }
    // P0-06: Mating call heart wave TTLs (+0x18B 4 s caller / 8 s mate, +0x18C = 0x43 anim)
    {
        MatingCallWave w = MatingCallWave::start(100.0, 2.2f);
        CHECK(w.caller_wave_active(100.0));
        CHECK(w.caller_anim_active(100.0));
        CHECK(w.mate_wave_active(100.0));
        CHECK(!w.expired(100.0));
        CHECK(w.caller_anim_active(102.19));
        CHECK(!w.caller_anim_active(102.21));
        CHECK(w.caller_wave_active(103.99));
        CHECK(!w.caller_wave_active(104.0));
        CHECK(w.mate_wave_active(107.99));
        CHECK(!w.mate_wave_active(108.0));
        CHECK(w.expired(108.0));

        // Clamp / default anim durations and reject NaN
        MatingCallWave w_def = MatingCallWave::start(50.0, 0.0f);
        CHECK(std::fabs((w_def.caller_anim_until - 50.0) - kMatingCallAnimDefaultSec) < 1e-6);
        MatingCallWave w_short = MatingCallWave::start(50.0, 0.1f);
        CHECK(std::fabs((w_short.caller_anim_until - 50.0) - kMatingCallAnimMinSec) < 1e-6);
        MatingCallWave w_long = MatingCallWave::start(50.0, 99.0f);
        CHECK(std::fabs((w_long.caller_anim_until - 50.0) - kMatingCallAnimMaxSec) < 1e-6);
        MatingCallWave w_nan = MatingCallWave::start(NAN, 1.0f);
        CHECK(w_nan.expired(50.0));
        CHECK(!w.caller_wave_active(NAN));
    }
    // P0-07: Attachment glue-lock prevention in ExecuteInteraction and child attachment matching
    {
        // Plain contact or non-attach kinds are untouched
        CHECK(!should_downgrade_attach_inter(1u, true, true, true, true));
        CHECK(!should_downgrade_attach_inter(4u, true, true, true, true));
        // Normal NPC vs avatar swallow/proboscis is untouched
        CHECK(!should_downgrade_attach_inter(9u, false, false, false, false));
        CHECK(!should_downgrade_attach_inter(10u, false, false, false, false));
        CHECK(!should_downgrade_attach_inter(12u, false, false, false, false));
        CHECK(!should_downgrade_attach_inter(13u, false, false, false, false));
        // Mate copies / mate mirrors downgrade swallow (9/10) and proboscis (11/12/13) on either side
        for (uint32_t k : {9u, 10u, 11u, 12u, 13u}) {
            CHECK(should_downgrade_attach_inter(k, false, true, false, false));
            CHECK(should_downgrade_attach_inter(k, false, false, false, true));
        }
        // Puppets downgrade both swallow (9/10) and proboscis (11/12/13) on either side (VA-P1-11)
        CHECK(should_downgrade_attach_inter(9u, false, false, true, false));
        CHECK(should_downgrade_attach_inter(10u, false, false, true, false));
        CHECK(should_downgrade_attach_inter(9u, true, false, false, false));
        CHECK(should_downgrade_attach_inter(11u, true, false, false, false));
        CHECK(should_downgrade_attach_inter(12u, true, false, false, false));
        CHECK(should_downgrade_attach_inter(11u, false, false, true, false));
        CHECK(should_downgrade_attach_inter(12u, false, false, true, false));
        CHECK(should_downgrade_attach_inter(13u, false, false, true, false));

        // Child attachment (+0x370 / +0x36C) matching rules
        CHECK(!should_free_child_attachment(0u, 10u, 10u, true));
        CHECK(should_free_child_attachment(77u, 10u, 10u, false));
        CHECK(should_free_child_attachment(77u, 0u, 10u, false));
        CHECK(!should_free_child_attachment(77u, 20u, 10u, false));
        CHECK(should_free_child_attachment(77u, 20u, 10u, true));
    }
    // P1-08: Host SoftBodyLod ActiveBox exemption for puppets, partner-visible poison clouds, and poison NPCs
    {
        CHECK(cellsync::soft_lod_keep_in_active_box(true, 2, false, false));  // off-screen partner puppet
        CHECK(cellsync::soft_lod_keep_in_active_box(false, 5, false, true));  // poison cloud in partner view
        CHECK(!cellsync::soft_lod_keep_in_active_box(false, 5, false, false)); // poison cloud outside partner view
        CHECK(cellsync::soft_lod_keep_in_active_box(false, 2, true, true));   // poison NPC in partner view
        CHECK(!cellsync::soft_lod_keep_in_active_box(false, 2, false, true)); // normal non-poison NPC
        CHECK(!cellsync::soft_lod_keep_in_active_box(false, 6, false, true)); // type-6 part token
    }
    // P1-09: ActiveBox inner-75% loot check, recentering helper, and mGoldenCell eviction protection
    {
        const float vb[6] = {-10.f, -8.f, -2.f, 10.f, 8.f, 2.f};
        const float inside[3] = {0.f, 0.f, 0.f};
        const float edge_in[3] = {7.4f, -5.9f, 1.4f};
        const float outside_75[3] = {8.0f, 0.f, 0.f}; // inside 100%, outside inner 75% (7.5)
        const float far_off[3] = {120.f, -60.f, 0.f};
        CHECK(cellsync::point_in_inner_active_box(inside, vb));
        CHECK(cellsync::point_in_inner_active_box(edge_in, vb));
        CHECK(!cellsync::point_in_inner_active_box(outside_75, vb));
        CHECK(!cellsync::point_in_inner_active_box(far_off, vb));

        float shifted[6];
        std::memcpy(shifted, vb, sizeof shifted);
        cellsync::center_active_box_on_point(shifted, far_off);
        CHECK(cellsync::point_in_inner_active_box(far_off, shifted));
        CHECK(std::fabs((shifted[3] - shifted[0]) - 20.f) < 1e-4f);
        CHECK(std::fabs((shifted[4] - shifted[1]) - 16.f) < 1e-4f);

        // Degenerate zero-size box still gets safe positive half-extent floor
        float deg[6] = {0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
        cellsync::center_active_box_on_point(deg, far_off);
        CHECK(cellsync::point_in_inner_active_box(far_off, deg));

        // mGoldenCell eviction guard
        CHECK(!cellsync::should_protect_golden_in_soft_lod(10u, 0u, true, true, true, true));
        CHECK(!cellsync::should_protect_golden_in_soft_lod(10u, 10u, true, true, true, true));
        CHECK(!cellsync::should_protect_golden_in_soft_lod(10u, 20u, false, false, false, false));
        CHECK(cellsync::should_protect_golden_in_soft_lod(10u, 20u, true, false, false, false));
        CHECK(cellsync::should_protect_golden_in_soft_lod(10u, 20u, false, true, false, false));
        CHECK(cellsync::should_protect_golden_in_soft_lod(10u, 20u, false, false, true, false));
        CHECK(cellsync::should_protect_golden_in_soft_lod(10u, 20u, false, false, false, true));
    }
    // P1-10: Chunk PvP dmg_type 6 -> 4 remap and victim -> attacker recoil vector
    {
        CHECK(cellsync::remap_hurt_feedback_dmg_type(6) == 4);
        CHECK(cellsync::remap_hurt_feedback_dmg_type(1) == 1);
        CHECK(cellsync::remap_hurt_feedback_dmg_type(3) == 3);
        CHECK(cellsync::remap_hurt_feedback_dmg_type(4) == 4);
        CHECK(cellsync::remap_hurt_feedback_dmg_type(5) == 5);

        float dir[3] = {};
        // Victim at (2, 0, 0), attacker at (5, 4, 0) -> victim->attacker is (+3, +4, 0) / 5 = (+0.6, +0.8, 0)
        cellsync::hurt_recoil_dir(2.f, 0.f, 0.f, 5.f, 4.f, 0.f, dir);
        CHECK(std::fabs(dir[0] - 0.6f) < 1e-4f);
        CHECK(std::fabs(dir[1] - 0.8f) < 1e-4f);
        CHECK(std::fabs(dir[2]) < 1e-4f);
        // Coincident / degenerate positions fall back safely to (+1, 0, 0)
        cellsync::hurt_recoil_dir(1.f, 2.f, 0.f, 1.f, 2.f, 0.f, dir);
        CHECK(dir[0] == 1.f && dir[1] == 0.f && dir[2] == 0.f);
    }
    // P2-02: Spare particle slot 1499 owner tag must be non-zero to prevent fluid wrap-teleport
    {
        CHECK(cellsync::spare_particle_owner(0x00010042) == 0x00010042);
        CHECK(cellsync::spare_particle_owner(0) == 1);
    }
    // VA-P0-05: food_drain must never execute deferred AddFoodPoints lambdas while avatar is absent (mAvatarCellIndex == 0)
    {
        CHECK(can_drain_food_queue(true, true, false, 10.0, 0.0, false, 9.8));
        CHECK(!can_drain_food_queue(true, false, false, 10.0, 0.0, false, 9.8)); // missing avatar blocked
        CHECK(!can_drain_food_queue(false, true, false, 10.0, 0.0, false, 9.8)); // outside Cell blocked
        CHECK(!can_drain_food_queue(true, true, true, 10.0, 0.0, false, 9.8));   // empty queue
        CHECK(!can_drain_food_queue(true, true, false, 10.0, 12.0, false, 9.8)); // foodhold active
        CHECK(!can_drain_food_queue(true, true, false, 10.0, 0.0, true, 9.7));   // late_only < 0.5 s
        CHECK(can_drain_food_queue(true, true, false, 10.0, 0.0, true, 9.4));    // late_only >= 0.5 s
        CHECK(!can_drain_food_queue(true, true, false, NAN, 0.0, false, 9.0));   // NaN clock
    }
    // VA-P1-08: h_KillCell mirror ACT_KILL gate requires by_player or killer == avatar_idx
    {
        CHECK(should_send_mirror_kill(true, 0u, 10u, false, false));
        CHECK(should_send_mirror_kill(false, 10u, 10u, false, false));
        CHECK(!should_send_mirror_kill(false, 22u, 10u, false, false)); // another mirror/NPC killed it
        CHECK(!should_send_mirror_kill(false, 0u, 0u, false, false));   // zero avatar never matches zero killer
        CHECK(!should_send_mirror_kill(true, 10u, 10u, true, false));   // already dying
        CHECK(!should_send_mirror_kill(true, 10u, 10u, false, true));   // already dead
    }
    // VA-P1-09: StepAI FF scope must apply only to local avatar when PvP is allowed, never NPCs
    {
        CHECK(should_scope_step_ai_ff(true, true, true));
        CHECK(!should_scope_step_ai_ff(true, false, true)); // NPC electric cell never gets FF scope
        CHECK(!should_scope_step_ai_ff(true, true, false)); // PvP off
        CHECK(!should_scope_step_ai_ff(false, true, true)); // not in Cell
    }
    // VA-P1-10: Guest simultaneous type-6 part tokens protected from mGoldenCell eviction in SoftBodyLod
    {
        CHECK(cellsync::should_protect_golden_in_soft_lod(10u, 20u, false, false, false, false, true));
        CHECK(!cellsync::should_protect_golden_in_soft_lod(10u, 10u, false, false, false, false, true));
        CHECK(!cellsync::should_protect_golden_in_soft_lod(10u, 0u, false, false, false, false, true));
    }
    // VA-P1-12: UpdateCallWave avatar-alias policy (world-space waves for puppets, mate copies, and Guest mate mirrors)
    {
        CHECK(should_alias_call_wave_as_avatar(true, true, true, false, false));  // partner puppet
        CHECK(should_alias_call_wave_as_avatar(true, true, false, true, false));  // Host partner mate copy
        CHECK(should_alias_call_wave_as_avatar(true, true, false, false, true));  // Guest partner mate mirror
        CHECK(!should_alias_call_wave_as_avatar(true, true, false, false, false)); // local own mate stays clamped
        CHECK(!should_alias_call_wave_as_avatar(true, false, true, true, true));   // teardown call (create=0)
        CHECK(!should_alias_call_wave_as_avatar(false, true, true, true, true));   // outside Cell
    }
    // Pass 2C #6 & #10: post-1000 diet overflow clamp and signed Cell editor part-sale refunds
    {
        CHECK(clamp_extra_food_counter(-5) == 0);
        CHECK(clamp_extra_food_counter(250) == 250);
        CHECK(clamp_extra_food_counter(999999) == kMaxExtraFoodCounter);

        CHECK(valid_cell_editor_spend(25));
        CHECK(valid_cell_editor_spend(-15));
        CHECK(valid_cell_editor_spend(kMinCellEditorSpend));
        CHECK(!valid_cell_editor_spend(0));
        CHECK(!valid_cell_editor_spend(kMinCellEditorSpend - 1));
        CHECK(!valid_cell_editor_spend(kMaxCellEditorSpend));

        // Negative own_spent is preserved when own_known == true, while legacy unknown (-1, own_known=false) falls back
        bool clamped = false;
        CHECK(guest_want_spent(40, -15, 1.0, 0, true, true, 100, &clamped, true) == -15 && !clamped);
        CHECK(guest_want_spent(40, -15, 1.0, -10, true, true, 100, &clamped, true) == -25 && !clamped);
        CHECK(guest_want_spent(40, -1, 1.0, 0, true, true, 100, &clamped, false) == 40);
    }
    // VA-P2-03, VA-P2-05, VA-P2-06, Pass 2C P2 #1: Epic leaks, SpecialGrab validation, Call Mate unlock, KillCell attacker
    {
        CHECK(should_spawn_epic_leak(false, true, false, 4, 3));  // non-lethal bite on ScaleDiff 3 Epic
        CHECK(should_spawn_epic_leak(false, true, false, 5, 4));  // non-lethal spike on ScaleDiff 4 Epic
        CHECK(!should_spawn_epic_leak(false, true, false, 4, 2)); // not an Epic (ScaleDiff < 3)
        CHECK(!should_spawn_epic_leak(true, true, false, 4, 3));  // lethal bite uses o_Bite
        CHECK(!should_spawn_epic_leak(false, false, false, 4, 3)); // spared
        CHECK(!should_spawn_epic_leak(false, true, true, 4, 3));  // died
        CHECK(!should_spawn_epic_leak(false, true, false, 1, 3)); // electric, not bite/spike

        int dummy_a = 1, dummy_b = 2;
        CHECK(special_grab_valid(&dummy_a, &dummy_a));
        CHECK(!special_grab_valid(&dummy_a, &dummy_b));
        CHECK(!special_grab_valid(nullptr, &dummy_a));
        CHECK(!special_grab_valid(&dummy_a, nullptr));
        CHECK(should_downgrade_guest_mirror_interact(0x06u));
        CHECK(should_downgrade_guest_mirror_interact(0x15u));
        CHECK(!should_downgrade_guest_mirror_interact(0x14u));

        CHECK(!should_unlock_mating_call(149, false));
        CHECK(should_unlock_mating_call(150, false));
        CHECK(should_unlock_mating_call(500, false));
        CHECK(!should_unlock_mating_call(200, true));

        CHECK(kill_cell_attacker_idx(77u, 10u) == 77u);
        CHECK(kill_cell_attacker_idx(10u, 10u) == 0u); // never log suicide
        CHECK(kill_cell_attacker_idx(0u, 10u) == 0u);  // fallback cleanly skips
    }
    // Pass 3 (CC-05): Guest mirrored type-6 SoftBodyLod unlock-masking & non-eat DestroyCell cull filter
    {
        constexpr uintptr_t kSoftLod = 0x00E78C00u;
        constexpr uintptr_t kPoisonCullRet = 0x00E78C37u;
        CHECK(guest_destroy_is_non_eat_cull(true, 0x00E70000u, kPoisonCullRet, kSoftLod));
        CHECK(guest_destroy_is_non_eat_cull(false, kPoisonCullRet, kPoisonCullRet, kSoftLod));
        CHECK(guest_destroy_is_non_eat_cull(false, kSoftLod + 0x37u, 0u, kSoftLod));
        CHECK(guest_destroy_is_non_eat_cull(false, kSoftLod + 0x95u, kPoisonCullRet, kSoftLod));
        CHECK(guest_destroy_is_non_eat_cull(false, kSoftLod + 0xC6u, kPoisonCullRet, kSoftLod));
        CHECK(!guest_destroy_is_non_eat_cull(false, 0x00E71234u, kPoisonCullRet, kSoftLod)); // real eat/swallow RA

        CHECK(should_mask_guest_mirrored_part(true, 6, true, 5));
        CHECK(!should_mask_guest_mirrored_part(true, 6, false, 5));  // Guest solo-pool part untouched
        CHECK(!should_mask_guest_mirrored_part(false, 6, true, 5));  // Host untouched by Guest path
        CHECK(!should_mask_guest_mirrored_part(true, 5, true, 5));   // poison cloud, not type-6 part
        CHECK(!should_mask_guest_mirrored_part(true, 6, true, -1));
        CHECK(!should_mask_guest_mirrored_part(true, 6, true, 13));
    }
    // ERL-08 & ERL-09: Cell wire level clamping ([0, 19] + -1 sentinel) & monotonic meal dedup/ack
    {
        auto encode_level = [](int lvl) -> uint8_t {
            return lvl < 0 ? (uint8_t)0xFFu : (uint8_t)std::clamp(lvl, 0, 19);
        };
        auto decode_level = [](uint8_t raw) -> int {
            return raw == 0xFFu ? -1 : std::clamp<int>(raw, 0, 19);
        };
        auto sanitize_level = [](int lvl) -> int {
            if (lvl == 255)
                return -1;
            return lvl == -1 ? -1 : std::clamp(lvl, 0, 19);
        };
        CHECK(encode_level(-1) == 0xFFu && decode_level(0xFFu) == -1);
        CHECK(encode_level(0) == 0u && decode_level(0u) == 0);
        CHECK(encode_level(19) == 19u && decode_level(19u) == 19);
        CHECK(encode_level(25) == 19u && decode_level(193u) == 19 && decode_level(187u) == 19);
        CHECK(sanitize_level(255) == -1 && sanitize_level(-1) == -1);
        CHECK(sanitize_level(-5) == 0 && sanitize_level(193) == 19 && sanitize_level(7) == 7);

        // ERL-09: meal_is_duplicate + monotonic ack_meal across MSG_CELL_EAT and same-frame MSG_CELL_FOOD
        std::unordered_map<int, uint32_t> ack, seen;
        auto is_dup = [&](int from, uint32_t meal) {
            if (meal == 0)
                return false;
            if (auto it = ack.find(from); it != ack.end() && (int32_t)(meal - it->second) <= 0)
                return true;
            if (auto it = seen.find(from); it != seen.end() && (int32_t)(meal - it->second) <= 0)
                return true;
            return false;
        };
        auto ack_mono = [&](int from, uint32_t meal) {
            auto it = ack.find(from);
            if (meal == 0) {
                if (it == ack.end())
                    ack[from] = 0;
                return;
            }
            if (it == ack.end() || (int32_t)(meal - it->second) > 0)
                ack[from] = meal;
        };
        // First MSG_CELL_EAT(meal=5) accepted and recorded in seen[1]; same-frame replay & MSG_CELL_FOOD(5) rejected
        CHECK(!is_dup(1, 5));
        seen[1] = 5;
        CHECK(is_dup(1, 5));
        CHECK(is_dup(1, 4));
        // Monotonic ack never regresses from 5 back to 3 or 0
        ack_mono(1, 5);
        ack_mono(1, 3);
        ack_mono(1, 0);
        CHECK(ack[1] == 5u);
        CHECK(!is_dup(1, 6));
        seen[1] = 6;
        ack_mono(1, 6);
        CHECK(ack[1] == 6u);
    }
    test_bug2147_cell_reload_meal_ids();
    // BUG-2200: Together partner poison clouds must not scale as NPC damage under all.party_difficulty
    {
        printf("together partner poison cloud scaling (BUG-2200)\n");
        auto run_hit = [](bool is_player_cloud, bool rivals_on, bool ff_on, bool war_with_owner,
                          bool has_owner, uint8_t cloud_owner, bool scale_diverged, int pct, int base_dmg,
                          float& carry, int& hp, int& ff_marked, int& rivals_killer_reported) {
            const uint8_t my_id = 0;
            const bool together_allow = ff_on;
            const bool can_pvp_any = rivals_on ? war_with_owner : ff_on;
            const bool valid_owner = has_owner && rivals::valid_player(cloud_owner);
            const bool allow_poison = cell_rivals_logic::allow_poison_cloud_pvp(
                rivals_on, my_id, has_owner, cloud_owner, war_with_owner, can_pvp_any, together_allow);
            const auto cls = classify_poison_cloud_hit(is_player_cloud, rivals_on, my_id, has_owner, cloud_owner,
                                                       valid_owner, allow_poison, scale_diverged, true);
            if (!cls.allow)
                return false;
            if (cls.note_ff_revive_block)
                ff_marked = cls.ff_attacker;
            const bool was_alive = hp > 0;
            const int lost = std::min(hp, base_dmg);
            hp -= lost;
            const int extra = cell_party_extra_damage(lost, cls.player_owned_poison, false, rivals_on, true, true,
                                                      false, pct, carry);
            hp = std::max(0, hp - extra);
            if (cls.rivals_pvp_kill && was_alive && hp <= 0)
                rivals_killer_reported = cls.rivals_killer;
            return true;
        };

        // 1. Regression (BUG-2200): Together 200% + FF on -> 2-HP partner poison cloud deals 2 HP (not 4),
        //    marks partner 1 for revive exclusion, leaves NPC fractional carry untouched, and emits no Rivals kill.
        {
            float carry = 0.0f;
            int hp = 10, ff_marked = -1, rivals_killer = -1;
            CHECK(run_hit(true, false, true, false, true, 1, false, 200, 2, carry, hp, ff_marked, rivals_killer));
            CHECK(10 - hp == 2);
            CHECK(ff_marked == 1);
            CHECK(carry == 0.0f);
            CHECK(rivals_killer == -1);
        }

        // 2. Fractional difficulty (150%) + FF on -> partner poison cloud leaves NPC carry untouched (0.0f).
        {
            float carry = 0.0f;
            int hp = 10, ff_marked = -1, rivals_killer = -1;
            CHECK(run_hit(true, false, true, false, true, 1, false, 150, 1, carry, hp, ff_marked, rivals_killer));
            CHECK(10 - hp == 1 && carry == 0.0f && ff_marked == 1);
        }

        // 3. Legacy host without owner bits (has_owner=false, mirror_product=true) -> still player poison (2 HP at 200%).
        {
            float carry = 0.0f;
            int hp = 10, ff_marked = -1, rivals_killer = -1;
            CHECK(run_hit(true, false, true, false, false, 255, false, 200, 2, carry, hp, ff_marked, rivals_killer));
            CHECK(10 - hp == 2 && carry == 0.0f && ff_marked == -1 && rivals_killer == -1);
        }

        // 4. Control: Together 100% + FF on -> 2-HP partner poison deals 2 HP and marks revive attacker.
        {
            float carry = 0.0f;
            int hp = 10, ff_marked = -1, rivals_killer = -1;
            CHECK(run_hit(true, false, true, false, true, 1, false, 100, 2, carry, hp, ff_marked, rivals_killer));
            CHECK(10 - hp == 2 && ff_marked == 1 && rivals_killer == -1);
        }

        // 5. Control: Together 200% + FF off -> partner poison cloud is refused (0 HP, no revive mark).
        {
            float carry = 0.0f;
            int hp = 10, ff_marked = -1, rivals_killer = -1;
            CHECK(!run_hit(true, false, false, false, true, 1, false, 200, 2, carry, hp, ff_marked, rivals_killer));
            CHECK(hp == 10 && ff_marked == -1 && carry == 0.0f);
        }

        // 6. Control: Together 200% + FF on -> wild NPC poison cloud (is_player_cloud=false) scales 2 HP -> 4 HP.
        {
            float carry = 0.0f;
            int hp = 10, ff_marked = -1, rivals_killer = -1;
            CHECK(run_hit(false, false, true, false, false, 255, false, 200, 2, carry, hp, ff_marked, rivals_killer));
            CHECK(10 - hp == 4 && ff_marked == -1 && rivals_killer == -1);
        }

        // 7. Control: Rivals War lethal partner poison cloud -> 2 HP (unscaled), marks revive block AND credits killer 1.
        {
            float carry = 0.0f;
            int hp = 2, ff_marked = -1, rivals_killer = -1;
            CHECK(run_hit(true, true, false, true, true, 1, false, 200, 2, carry, hp, ff_marked, rivals_killer));
            CHECK(hp == 0 && ff_marked == 1 && rivals_killer == 1);
        }

        // 8. Control: Rivals non-War or diverged scale -> partner poison cloud blocked (0 HP, no kill credit).
        {
            float carry = 0.0f;
            int hp = 2, ff_marked = -1, rivals_killer = -1;
            CHECK(!run_hit(true, true, true, false, true, 1, false, 200, 2, carry, hp, ff_marked, rivals_killer));
            CHECK(hp == 2 && rivals_killer == -1);
            CHECK(!run_hit(true, true, true, true, true, 1, true, 200, 2, carry, hp, ff_marked, rivals_killer));
            CHECK(hp == 2 && rivals_killer == -1);
        }
    }
    // BUG-2253: Cell Together ignores stale Rivals War diplomacy for KO/spawn helpers & PvP respects mating locks
    {
        printf("cell war_rivals_only & mating cutscene hit protection (BUG-2253)\n");
        // Menu/stale War does not disqualify Symbiosis helpers when Cell Rivals is inactive
        CHECK(!effective_cell_war(false, true, true));
        CHECK(effective_cell_war(true, true, true));
        CHECK(!effective_cell_war(true, false, true));
        // OFF path (pre-fix): War leaked into Cell Together
        CHECK(effective_cell_war(false, true, false));
        CHECK(can_partner_revive(true, false, effective_cell_war(false, true, true), 100.0, -1.0, true));
        CHECK(!can_partner_revive(true, false, effective_cell_war(false, true, false), 100.0, -1.0, true));
        CHECK(!can_partner_revive(true, false, effective_cell_war(true, true, true), 100.0, -1.0, true));

        // Mating / cinematic locks (+0x17C, +0x188, mating/egg animations 0x41/0x42/0x29) reject PvP hits
        CHECK(is_mating_anim(0x41u) && is_mating_anim(0x42u) && is_mating_anim(0x29u));
        CHECK(!is_mating_anim(0x0u) && !is_mating_anim(0x10u) && !is_mating_anim(0x43u));
        CHECK(can_take_player_hit(6, false, false, false, 0, false, false, 0u, true));
        CHECK(!can_take_player_hit(6, false, false, false, 0, true, false, 0u, true));  // +0x17C lock
        CHECK(!can_take_player_hit(6, false, false, false, 0, false, true, 0u, true));  // +0x188 lock
        CHECK(!can_take_player_hit(6, false, false, false, 0, false, false, 0x41u, true));
        CHECK(!can_take_player_hit(6, false, false, false, 0, false, false, 0x42u, true));
        CHECK(!can_take_player_hit(6, false, false, false, 0, false, false, 0x29u, true));
        // OFF path (pre-fix): mating locks were bypassed
        CHECK(can_take_player_hit(6, false, false, false, 0, true, true, 0x42u, false));
    }
    // BUG-2254: Cell spawn invulnerability window + 8-angle predator-safe spawn spot selection
    {
        printf("cell spawn invulnerability & predator-safe spawn angles (BUG-2254)\n");
        CHECK(kSpawnInvulnSec == 3.0);
        // Active while kInvuln flag is set or before invuln_until deadline
        CHECK(spawn_invuln_active(true, 100.0, 0.0, true));
        CHECK(spawn_invuln_active(false, 100.0, 103.0, true));
        CHECK(!spawn_invuln_active(false, 103.0, 103.0, true));
        CHECK(!spawn_invuln_active(false, 105.0, 103.0, true));
        CHECK(!spawn_invuln_active(false, 100.0, 0.0, true));
        CHECK(!spawn_invuln_active(false, NAN, 103.0, true));
        // OFF path (pre-fix): timer ignored when kInvuln byte is 0
        CHECK(!spawn_invuln_active(false, 100.0, 103.0, false));
        CHECK(spawn_invuln_active(true, 100.0, 0.0, false));

        // 8-angle safe spawn selection: no threats preserves exact default slot offset
        auto p0 = pick_safe_spawn_offset(10.f, 20.f, 4.f, 0.f, nullptr, 0);
        CHECK(std::fabs(p0.x - 4.f) < 1e-4f && std::fabs(p0.y) < 1e-4f);

        // Single predator sitting directly on default slot (14, 20) -> picks opposite angle (-4, 0)
        SpawnPoint2D threat_east[1] = {{14.f, 20.f}};
        auto p1 = pick_safe_spawn_offset(10.f, 20.f, 4.f, 0.f, threat_east, 1);
        CHECK(std::fabs(p1.x - (-4.f)) < 1e-3f && std::fabs(p1.y) < 1e-3f);
        // OFF path keeps default offset right on top of the predator
        auto p1_off = pick_safe_spawn_offset(10.f, 20.f, 4.f, 0.f, threat_east, 1, nullptr, 0, false);
        CHECK(std::fabs(p1_off.x - 4.f) < 1e-4f && std::fabs(p1_off.y) < 1e-4f);

        // Two predators at East (15, 20) and North (10, 25) -> picks Southwest (-2.828, -2.828)
        SpawnPoint2D threats_ne[2] = {{15.f, 20.f}, {10.f, 25.f}};
        auto p2 = pick_safe_spawn_offset(10.f, 20.f, 4.f, 0.f, threats_ne, 2);
        CHECK(p2.x < -2.5f && p2.y < -2.5f);
        CHECK(std::fabs(std::hypot(p2.x, p2.y) - 4.f) < 1e-3f);

        // 3p peer spacing: Bob already occupies (-4, 0) -> Carol avoids crowding Bob while staying safe from East threat
        SpawnPoint2D bob_peer[1] = {{6.f, 20.f}}; // anchor (10, 20) + (-4, 0)
        auto p3 = pick_safe_spawn_offset(10.f, 20.f, -2.f, 3.4641f, threat_east, 1, bob_peer, 1);
        float dist_to_bob = std::hypot((10.f + p3.x) - bob_peer[0].x, (20.f + p3.y) - bob_peer[0].y);
        float dist_to_threat = std::hypot((10.f + p3.x) - threat_east[0].x, (20.f + p3.y) - threat_east[0].y);
        CHECK(dist_to_bob >= kSpawnPeerMinDist - 1e-3f);
        CHECK(dist_to_threat >= 4.0f);
    }
    // BUG-2255: Host Cell Editor food buffer queues guest bites in Editor and drops on stage/world exit
    {
        printf("cell editor food buffer & lifecycle drop (BUG-2255)\n");
        CHECK(should_buffer_editor_food(true, true, true, false, false, false, false, 12));
        CHECK(!should_buffer_editor_food(false, true, true, false, false, false, false, 12));  // fix off
        CHECK(!should_buffer_editor_food(true, false, true, false, false, false, false, 12));  // not Cell session
        CHECK(!should_buffer_editor_food(true, true, false, false, false, false, false, 12));  // not in Editor
        CHECK(!should_buffer_editor_food(true, true, true, true, false, false, false, 12));    // test_away
        CHECK(!should_buffer_editor_food(true, true, true, false, true, false, false, 12));    // own_progress
        CHECK(!should_buffer_editor_food(true, true, true, false, false, true, false, 12));    // rivals
        CHECK(!should_buffer_editor_food(true, true, true, false, false, false, true, 12));    // peer elsewhere
        CHECK(!should_buffer_editor_food(true, true, true, false, false, false, false, 0));    // zero food
        CHECK(!should_buffer_editor_food(true, true, true, false, false, false, false, 1000)); // oversized

        EditorFoodBuf buf;
        CHECK(buf.empty());
        CHECK(buf.push(1, 12, true, true, 5u, 88u));
        CHECK(buf.push(2, 20, false, true, 9u, 88u));
        CHECK(!buf.push(1, 0, false, true, 6u, 88u));
        CHECK(!buf.push(1, -5, false, true, 6u, 88u));
        CHECK(!buf.push(1, 1000, false, true, 6u, 88u));
        CHECK(buf.size() == 2u);

        // Player departure drops only that player's entries
        buf.erase_player(2);
        CHECK(buf.size() == 1u && buf.entries.front().from == 1u);

        // Same world return to Cell preserves buffered entries; different world drops them
        buf.drop_stale(true, true, 88u);
        CHECK(buf.size() == 1u);
        buf.drop_stale(true, true, 99u);
        CHECK(buf.empty());

        // Leaving Cell+Editor altogether drops all buffered entries
        CHECK(buf.push(1, 15, true, true, 7u, 88u));
        buf.drop_stale(false, false, 88u);
        CHECK(buf.empty());

        // Bounded at kMaxEditorFoodBuf (64)
        for (size_t i = 0; i < kMaxEditorFoodBuf; ++i)
            CHECK(buf.push(1, 10, false, true, (uint32_t)(100 + i), 88u));
        CHECK(!buf.push(1, 10, false, true, 999u, 88u));
        auto taken = buf.take_all();
        CHECK(taken.size() == kMaxEditorFoodBuf && buf.empty());
    }
    // BUG-2256: Cell puppet motion cues (+0x90 vel, +0x84 prev_pos, +0x1C4 accel) & screen_faded_or_transitioning
    {
        printf("cell puppet motion cues & screen fade suppression helper (BUG-2256)\n");
        const float pos[3] = {10.f, 20.f, 0.f};
        const float vel[3] = {6.f, 0.f, 0.f};
        const float zero3[3] = {0.f, 0.f, 0.f};

        // Swimming puppet preserves velocity, sets prev_pos = pos - vel * dt, and builds smooth thrust accel
        auto c1 = compute_puppet_motion_cues(pos, vel, true, 1.f / 60.f, vel, zero3, true);
        CHECK(std::fabs(c1.vel[0] - 6.f) < 1e-4f && std::fabs(c1.vel[1]) < 1e-4f);
        CHECK(std::fabs(c1.prev_pos[0] - (10.f - 0.1f)) < 1e-4f && std::fabs(c1.prev_pos[1] - 20.f) < 1e-4f);
        CHECK(c1.accel[0] > 0.1f && c1.accel[0] <= kPuppetCueMaxAccel && std::fabs(c1.accel[2]) < 1e-6f);

        // Teleport spike (huge velocity / huge dt) is clamped so prev_pos never jumps more than kPuppetCueMaxStep
        const float huge_vel[3] = {5000.f, 0.f, 0.f};
        auto c_huge = compute_puppet_motion_cues(pos, huge_vel, true, 2.0f, zero3, zero3, true);
        CHECK(std::fabs(c_huge.vel[0] - kPuppetCueMaxSpeed) < 1e-3f);
        CHECK(std::fabs(pos[0] - c_huge.prev_pos[0]) <= kPuppetCueMaxStep + 1e-4f);
        CHECK(std::hypot(c_huge.accel[0], c_huge.accel[1]) <= kPuppetCueMaxAccel + 1e-3f);

        // Non-finite velocity / NaN dt produces finite zero cues
        const float nan_vel[3] = {NAN, INFINITY, 0.f};
        auto c_nan = compute_puppet_motion_cues(pos, nan_vel, true, NAN, zero3, zero3, true);
        CHECK(std::isfinite(c_nan.vel[0]) && std::isfinite(c_nan.prev_pos[0]) && std::isfinite(c_nan.accel[0]));
        CHECK(c_nan.vel[0] == 0.f && c_nan.prev_pos[0] == pos[0]);

        // Stopped puppet zeroes velocity & prev_pos == pos
        auto c_stop = compute_puppet_motion_cues(pos, zero3, false, 1.f / 60.f, zero3, zero3, true);
        CHECK(c_stop.vel[0] == 0.f && c_stop.prev_pos[0] == pos[0] && c_stop.accel[0] == 0.f);

        // OFF path (pre-fix): prev_pos == pos, vel == 0, accel == 0 even while swimming
        auto c_off = compute_puppet_motion_cues(pos, vel, true, 1.f / 60.f, vel, zero3, false);
        CHECK(c_off.vel[0] == 0.f && c_off.prev_pos[0] == pos[0] && c_off.accel[0] == 0.f);

        // screen_faded_or_transitioning predicate
        CHECK(!cell_screen_faded_or_transitioning(false, true, true, true, true, true, 0x42u, 10.0, 20.0));
        CHECK(!cell_screen_faded_or_transitioning(true, false, true, false, false, false, 0x10u, 10.0, 0.0));
        CHECK(cell_screen_faded_or_transitioning(true, true, true, false, false, false, 0u, 10.0, 0.0));   // cCellUI+0x936
        CHECK(cell_screen_faded_or_transitioning(true, false, true, true, false, false, 0u, 10.0, 0.0));   // kDying
        CHECK(cell_screen_faded_or_transitioning(true, false, true, false, true, false, 0u, 10.0, 0.0));   // kDead
        CHECK(cell_screen_faded_or_transitioning(true, false, true, false, false, true, 0u, 10.0, 0.0));   // +0x17C
        for (uint32_t anim : {0x29u, 0x2Eu, 0x41u, 0x42u})
            CHECK(cell_screen_faded_or_transitioning(true, false, true, false, false, false, anim, 10.0, 0.0));
        CHECK(cell_screen_faded_or_transitioning(true, false, true, false, false, false, 0u, 10.0, 12.0)); // hatch fade active
        CHECK(!cell_screen_faded_or_transitioning(true, false, true, false, false, false, 0u, 12.0, 12.0)); // hatch fade ended
    }
    if (g_fail) {
        printf("cell_tests: %d FAILED\n", g_fail);
        return 1;
    }
    printf("cell_tests: all passed\n");
    return 0;
}
