// Native tests for the NPC id allocator (npc_ids.h, BUG-0023 / BUG-0044) and the joint-hunt hit
// table (hunt_hits.h, BUG-0099) (make test; built with AddressSanitizer).
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include <set>
#include <unordered_map>

#include "drive_plan.h"
#include "hunt_hits.h"
#include "npc_ids.h"
#include "savestrip_rule.h"
#include "stage_epoch.h"
#include "share_wait.h"
#include "busy.h"
#include "swap_ledger.h"
#include "world_name.h"
#include "fields_wire.h"
#define FIELDS_PORTABLE_ONLY
#include "fields.h"
#undef FIELDS_PORTABLE_ONLY
#include "realign_rule.h"
#include "lifecycle.h"
#include "call_guard.h"
#include "off_main.h"
#include "npc_logic.h"
#define NPC_GUEST_PACK_ONLY
#include "npc.cpp"
#undef NPC_GUEST_PACK_ONLY
#define MIRROR_FX_RULES_ONLY
#include "mirror_fx.cpp"
#undef MIRROR_FX_RULES_ONLY
#include "npc_removals.h"
#include "npc_proxy_rules.h"
#include "max_hp_rule.h"
#include "party_difficulty_logic.h"
#include "social_logic.h"
#include "tribe_logic.h"
#include "editor_depth_logic.h"
#define PLAYER_RULES_PURE_HELPERS_ONLY
#include "player_rules.h"
#define NEST_PURE_HELPERS_ONLY
#include "nest.cpp"
#undef NEST_PURE_HELPERS_ONLY

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

static void test_host_puppet_damage()
{
    using npc::forward_host_puppet_hit;
    // Guest 1 leads. A local turret, vehicle or unpaired NPC hits either Guest's puppet on Host.
    CHECK(!forward_host_puppet_hit(false, true, true, false));
    CHECK(forward_host_puppet_hit(true, false, true, false)); // Allowed Host PvP still reaches the Guest.
    CHECK(forward_host_puppet_hit(false, true, true, true));  // Host leads the run.
    CHECK(forward_host_puppet_hit(false, true, false, false)); // Ordinary non-GA NPC or attributed DoT.
    CHECK(!forward_host_puppet_hit(false, false, true, true)); // No attributable hit.
}

static bool g_run_leader;
bool adventure::fx_is_leader() { return g_run_leader; }

static void test_ga_mirror_fx()
{
    using namespace mirror_fx;
    g_run_leader = false;
    CHECK(!can_send(S_ADV)); // Host joined the Guest's run and has the Guest's serials.
    CHECK(can_apply(S_ADV));
    g_run_leader = true;
    CHECK(!can_apply(S_ADV)); // The Guest leads and owns the authoritative creature.
    CHECK(can_send(S_ADV));
    for (auto space : {S_NPC, S_MEMBER})
        CHECK(can_send(space) && can_apply(space));
}

static void test_migration_sender()
{
    using namespace nest;
    auto& m = g_pending_migrate;
    const net::Vec3 nest{200.9f, -435.9f, -160.f};
    auto claim = [&](double now, bool pending, bool have, float dist) {
        return m.check_sender(pending, 1, nest, 25.f, now, have, dist);
    };
    // The reliable claim arrived before the next 20 Hz position update.
    CHECK(claim(10, false, true, 380.5f) == SenderCheck::Retry);
    CHECK(m.active && m.from == 1 && m.dna == 25.f && net::dist(m.pos, nest) == 0.f);
    CHECK(m.next_try > 10 && m.next_try <= 10.5 && m.sender_until == 12);
    CHECK(claim(10.1, true, true, 380.5f) == SenderCheck::Retry);
    CHECK(claim(10.2, true, true, 1.f) == SenderCheck::Accept);

    for (auto scope : {lifecycle::kWorld, lifecycle::kSession}) {
        m = {};
        CHECK(claim(20, false, false, 0.f) == SenderCheck::Retry);
        CHECK(claim(21.9, true, true, 90.f) == SenderCheck::Retry); // No radius increase for sender lag.
        CHECK(claim(22, true, true, 380.5f) == SenderCheck::Reject);
        CHECK(claim(22, true, false, 0.f) == SenderCheck::Reject);
        CHECK(m.active && !m.sender_expired(21.99) && m.sender_expired(22));
        lifecycle::reset(scope, true);
        CHECK(!m.active && !m.sender_until);
    }
    CHECK(claim(30, false, true, 80.f) == SenderCheck::Accept);
    CHECK(claim(30, true, true, 120.f) == SenderCheck::Accept); // Existing streaming allowance.

    // MSG_NEST arrives first, the nest streams in after 0.5 s, PlayerState follows another 0.1 s later.
    for (bool stale_puppet : {false, true}) {
        m = {true, 1, nest, 25.f, 40., 40.5};
        CHECK(claim(40.5, true, stale_puppet, 380.f) == SenderCheck::Retry);
        CHECK(m.next_try == 40.6 && m.sender_until == 42.5 && m.at == 40.);
        CHECK(claim(40.6, true, true, 1.f) == SenderCheck::Accept);
        CHECK(claim(42.4, true, true, 380.f) == SenderCheck::Retry);
        CHECK(m.sender_until == 42.5 && m.sender_expired(42.5));
        CHECK(claim(42.5, true, false, 0.f) == SenderCheck::Reject);
    }
    m = {};
}

static game::LiveRef local_npc;
static std::vector<game::LiveRef> extra_live_npcs;
bool game::alive(const game::LiveRef& r)
{
    if (!r.p)
        return false;
    if (r.p == local_npc.p && r.serial == local_npc.serial && r.noun == local_npc.noun)
        return true;
    for (const auto& e : extra_live_npcs)
        if (r.p == e.p && r.serial == e.serial && r.noun == e.noun)
            return true;
    return false;
}

static game::DestroyQueue pending_bodies;
bool game::proxy_destroy_pending(void* body)
{
    auto* entry = pending_bodies.find(body, local_npc.serial);
    return entry && entry->proxy;
}

void game::destroy_proxy(void* body, void (*before)(void*))
{
    pending_bodies.entries[body] = {local_npc, {}, true, true, before};
}

static void test_stray_pending_save()
{
    int body;
    local_npc = {&body, 17, 0x18EB45Eu};
    const auto stray = local_npc;
    CHECK(game::retire_proxy(stray));
    // The cinematic holds DestroyInstance through SaveGame.
    pending_bodies.drain([] { return game::WorldToken{}; }, game::alive,
                         [](auto) {}, [](const auto&) { return false; });
    CHECK(game::proxy_destroy_pending(&body));
    ++local_npc.serial;
    CHECK(!game::proxy_destroy_pending(&body) && !game::retire_proxy(stray));
    pending_bodies.entries[&body] = {local_npc, {}, true, false};
    CHECK(!game::proxy_destroy_pending(&body)); // vanilla local removal in the same herd
    pending_bodies.entries.clear();
    local_npc = {};
}

static void test_deferred_pack_add()
{
    int body, other;
    local_npc = {&body, 11, 0x18EB45Eu};
    mirror::Registry<uint16_t> pack("guest.pack", [](const mirror::Ref& r) {
        return game::alive({r.p, r.serial, r.noun});
    });
    std::map<uint16_t, uint8_t> owners{{7, 1}};
    CHECK(pack.bind(7, {&body, 11, local_npc.noun}, true));
    const npc::GuestPackAdd add{7, 1, local_npc};
    CHECK(add.current(1, owners, pack, &body));
    CHECK(!add.current(2, owners, pack, &body));
    owners[7] = 2;
    CHECK(!add.current(1, owners, pack, &body));
    owners[7] = 1;
    CHECK(!add.current(1, owners, pack, &other));
    CHECK(pack.bind(7, {&body, 12, local_npc.noun}, true));
    CHECK(!add.current(1, owners, pack, &body));
    CHECK(pack.bind(7, {&body, 11, local_npc.noun}, true));
    pending_bodies.entries[&body] = {local_npc, {}, true, true};
    CHECK(!add.current(1, owners, pack, &body));
    pack.erase(7); // MSG_NPC_DESPAWN after K_PACK, before the deferred Add
    CHECK(game::alive(local_npc) && !add.current(1, owners, pack, nullptr));
    pending_bodies.entries.clear();
    CHECK(!add.current(1, owners, pack, &body));
    local_npc = {};
}

static void test_proxy_spawn_pass()
{
    using Task = void (*)(void*);
    static npc_rules::SpawnPass pass;
    static std::vector<std::pair<Task, void*>> tasks;
    static uint32_t mode = 1, epoch = 4, world = 9;
    static int creates;
    auto request = [] {
        pass.request(mode, epoch, world, [](Task f, void* p) { tasks.emplace_back(f, p); },
                     [](void* p) {
                         if (pass.begin(p, mode, epoch, world))
                             ++creates;
                     });
    };
    auto drain = [] {
        for (auto [f, p] : std::exchange(tasks, {}))
            f(p);
    };
    request();
    request();
    CHECK(pass.pending && tasks.size() == 1 && creates == 0);
    drain();
    CHECK(!pass.pending && creates == 1);
    for (auto counter : {&mode, &epoch, &world}) {
        request();
        ++*counter;
        drain();
        CHECK(!pass.pending && creates == 1);
    }
    request();
    pass.clear();
    request();
    drain();
    CHECK(!pass.pending && creates == 2);

    request();
    pass.watch_respawn(7);
    request();
    pass.watch_respawn(8);
    CHECK(pass.waiting(7, mode, epoch, world) && pass.waiting(8, mode, epoch, world));
    CHECK(!pass.waiting(9, mode, epoch, world));
    CHECK(!pass.waiting(7, mode, epoch + 1, world));
    pass.clear();
    request();
    pass.watch_respawn(8);
    CHECK(!pass.waiting(7, mode, epoch, world));
    CHECK(tasks.size() == 2);
    if (tasks.size() == 2) {
        tasks.front().first(tasks.front().second);
        CHECK(pass.waiting(8, mode, epoch, world));
    }
    drain();
    CHECK(!pass.waiting(8, mode, epoch, world) && creates == 3);
}

static void test_field_dispatch()
{
    using Task = void (*)(void*);
    static fields::PendingWrites writes;
    static std::vector<std::pair<Task, void*>> tasks;
    static std::vector<uint32_t> applied;
    static uint32_t stage = 7;
    static double now, elapsed;
    int slot;
    local_npc = {&slot, 98, 0x18EB45Eu};
    auto request = [](uint32_t key) {
        writes.request(key, local_npc, stage, [](Task f, void* p) { tasks.emplace_back(f, p); },
                       [](void* p) {
                           writes.drain(p, stage, [](uint32_t key, const game::LiveRef&) {
                               applied.push_back(key);
                               now += elapsed;
                           }, [] { return now; });
                       });
    };
    auto drain = [] {
        for (auto [f, p] : std::exchange(tasks, {}))
            f(p);
    };
    request(3);
    request(2);
    request(2);
    CHECK(applied.empty() && tasks.size() == 1);
    drain();
    CHECK((applied == std::vector<uint32_t>{2, 3}));
    applied.clear();
    request(4);
    ++local_npc.serial;
    drain();
    CHECK(applied.empty());
    request(5);
    ++stage;
    drain();
    CHECK(applied.empty());
    request(6);
    writes.clear();
    request(7);
    drain();
    CHECK((applied == std::vector<uint32_t>{7}));

    // The old model had the desired scale before the attach. Only the item
    // differs on this frame, so there is no separate scale request.
    applied.clear();
    const uint32_t item = fields::key(fields::K_TRIBE_ITEM, fields::F_HELD_ITEM, 88);
    const uint32_t scale = fields::key(fields::K_TRIBE_ITEM_SCALE, fields::F_ITEM_SCALE, 88);
    request(item);
    drain();
    CHECK((applied == std::vector<uint32_t>{item, scale}));

    applied.clear();
    for (uint32_t i = 0; i < 257; ++i)
        request(i);
    drain();
    CHECK(applied.size() > 0 && applied.size() <= 16 && tasks.size() == 1);
    CHECK(writes.size() == 257 - applied.size());
    for (int i = 0; i < 300 && !tasks.empty(); ++i)
        drain();
    CHECK(applied.size() == 257 && tasks.empty());
    for (size_t i = 0; i < applied.size(); ++i)
        CHECK(applied[i] == i);

    elapsed = 0.003;
    applied.clear();
    request(1);
    request(2);
    drain();
    CHECK(writes.size() == 1 && applied.size() == 1 && tasks.size() == 1);
    writes.clear();
    request(3);
    drain();
    CHECK((applied == std::vector<uint32_t>{1, 3}) && writes.size() == 0);
    local_npc = {};
}

static void test_hand_changes()
{
    using namespace tribe_logic;
    using Task = void (*)(void*);
    static HandQueue queue;
    static std::vector<std::pair<Task, void*>> tasks;
    static HandState state{17, 3, 900, 21};
    static uint32_t epoch = 1;
    static std::vector<int> attached;
    int member;
    local_npc = {&member, 9, 0x18EB4B7u};
    auto request = [](int item) {
        queue.request({local_npc, epoch, state, HandOp::Bind, item},
                      [](Task fn, void* data) { tasks.emplace_back(fn, data); },
                      [](void* data) {
                          queue.drain(data, epoch, [](void*, HandState& current) {
                              current = state;
                              return true;
                          }, [](const HandChange& change) { attached.push_back(change.item); });
                      });
    };
    auto pump = [] {
        for (auto [fn, data] : std::exchange(tasks, {}))
            fn(data);
    };
    request(1);
    request(2);
    CHECK(attached.empty() && tasks.size() == 1 && queue.size() == 1);
    pump();
    CHECK((attached == std::vector<int>{2}));
    attached.clear();
    auto stale = [&](auto& field) {
        request(3);
        ++field;
        pump();
        CHECK(attached.empty() && queue.size() == 0);
    };
    stale(state.item);
    stale(state.hand);
    stale(state.animation);
    stale(state.track); // same animation restarted
    stale(local_npc.serial);
    stale(epoch);
    request(4);
    queue.clear();
    request(5);
    pump();
    CHECK((attached == std::vector<int>{5}));
    local_npc = {};
}

static void test_field_original()
{
    int slot;
    fields::Original original;
    local_npc = {&slot, 91, 0x18EB45Eu};
    original.remember(local_npc, 1.5f);
    original.remember(local_npc, 3.f);
    CHECK(original.matches(&slot) && original.value == 1.5f);
    ++local_npc.serial;
    CHECK(!original.matches(&slot));
    original.remember(local_npc, 2.f);
    CHECK(original.matches(&slot) && original.value == 2.f);
    local_npc = {};
    CHECK(!original.matches(&slot));
}

static void test_field_mirror()
{
    struct Entry { game::LiveRef ref; };
    int slot;
    local_npc = {&slot, 70, 0x18EB45Eu};
    Entry proxy{local_npc};
    int reads = 0;
    bool removed = false;
    auto lookup = [&](const Entry* entry) {
        return npc_rules::field_mirror(entry, [](const Entry& e) { return game::live(e.ref); },
                                       [&](void*) { ++reads; return removed; });
    };
    CHECK(lookup(nullptr) == nullptr);
    CHECK(lookup(&proxy) == &slot && reads == 1);
    removed = true;
    CHECK(lookup(&proxy) == nullptr && reads == 2);
    removed = false;
    ++local_npc.serial;
    CHECK(lookup(&proxy) == nullptr && reads == 2);
    local_npc = {};
    CHECK(lookup(&proxy) == nullptr && reads == 2);
}

static void test_destroy_pump()
{
    using Pump = game::DestroyPump;
    CHECK(!Pump::wait(false, false));
    CHECK(Pump::wait(false, true));
    CHECK(Pump::wait(true, true));
    CHECK(Pump::wait(true, false)); // a puppet despawn without a cinematic
    static Pump pump;
    static Pump::Task task;
    static int posts, drains;
    auto post = [](Pump::Task fn, void*) { task = fn; ++posts; };
    auto drain = [](void*) { pump.queued = false; ++drains; };
    pump.request(post, drain);
    pump.request(post, drain);
    CHECK(posts == 1 && drains == 0);
    if (task)
        task(nullptr);
    CHECK(drains == 1);
    pump.request(post, drain);
    CHECK(posts == 2 && drains == 1);
}

static void test_away_pack_retirement()
{
    struct Member { void* c; uint32_t serial; };
    int member;
    local_npc = {&member, 8, 0x18EB45Eu};
    std::vector<Member> members{{&member, 7}, {&member, 8}};
    static int removed;
    auto detach = [](void*) { ++removed; };
    game::DestroyQueue queue;
    int posted = 0;
    auto enqueue = [&](void* p, void (*before)(void*)) {
        ++posted;
        queue.entries[p] = {local_npc, {}, false, true, before};
    };
    npc_rules::retire_away_pack(members, true, local_npc.noun, enqueue, detach);
    CHECK(members.empty() && posted == 1 && removed == 0);
    const auto* pending = queue.find(&member, 8);
    CHECK(pending && pending->proxy && pending->before_destroy == detach);
    members.push_back({&member, 8});
    npc_rules::retire_away_pack(members, false, local_npc.noun, enqueue, detach);
    CHECK(members.empty() && posted == 1); // leave keeps the local NPC
    local_npc = {};
}

static void test_npc_removals()
{
    using Task = void (*)(void*);
    static npc_rules::RemovalQueue removals;
    static std::vector<std::pair<Task, void*>> tasks;
    static npc_rules::RemovalEpoch epoch{1, 4, 10};
    static std::vector<uint32_t> destroyed;
    int slot;
    local_npc = {&slot, 1, 0x18EB45Eu};
    auto submit = [] {
        std::vector<game::LiveRef> updates{local_npc, local_npc};
        removals.submit(updates, epoch, [](Task task, void* data) { tasks.emplace_back(task, data); },
                        [](void* data) {
                            removals.drain(data, epoch, [](game::LiveRef ref) { destroyed.push_back(ref.serial); });
                        });
        CHECK(updates.empty());
    };
    auto pump = [] {
        auto batch = std::exchange(tasks, {});
        for (const auto& [task, data] : batch)
            task(data);
    };
    submit();
    CHECK(destroyed.empty()); // no RemoveMember or DestroyInstance in Present
    CHECK(tasks.size() == 1);
    ++local_npc.serial; // pool slot recycled before the outside-frame pump
    pump();
    CHECK(destroyed.empty());
    destroyed.clear();
    submit();
    submit();
    CHECK(tasks.size() == 1 && removals.size() == 1);
    pump();
    CHECK(destroyed == std::vector<uint32_t>{2});
    destroyed.clear();
    for (auto counter : {&epoch.mode, &epoch.stage, &epoch.world}) {
        submit();
        ++*counter;
        pump();
        CHECK(destroyed.empty() && removals.size() == 0);
    }
    submit();
    removals.clear(); // session end, then a new session in the same world
    submit();
    CHECK(tasks.size() == 2);
    if (tasks.size() == 2) {
        tasks[0].first(tasks[0].second);
        CHECK(destroyed.empty() && removals.size() == 1);
        tasks.erase(tasks.begin());
    }
    pump();
    CHECK(destroyed == std::vector<uint32_t>{2});
}

// host_tick's pattern: NPCs come and go, a few live for good. Returns how many times an id was
// given while a living NPC had it.
static int churn(bool skip_used)
{
    std::unordered_map<uint16_t, int> live; // id -> npc
    uint16_t next = 1;
    int repeats = 0;
    for (int i = 0; i < 5; i++) // five NPCs that stay in the world (the nest next to the avatar)
        live[npc::alloc_npc_id(next, [&](uint16_t id) { return live.count(id) != 0; }, skip_used)] = i;
    for (int n = 0; n < 200000; n++) { // NPCs that load and unload at once while the players roam
        uint16_t id = npc::alloc_npc_id(next, [&](uint16_t id) { return live.count(id) != 0; }, skip_used);
        CHECK(id >= npc::kFirstNpcId && id <= npc::kLastNpcId);
        repeats += live.count(id) != 0;
    }
    return repeats;
}

static void test_ids()
{
    printf("npc ids\n");
    CHECK(churn(false) > 0); // the code before BUG-0023: an id in use is given again after the wrap
    CHECK(churn(true) == 0);
    { // never 0 or 0xFFFF, wraps to 1
        uint16_t next = 0xFFFE;
        CHECK(npc::alloc_npc_id(next, [](uint16_t) { return false; }) == 0xFFFE);
        CHECK(npc::alloc_npc_id(next, [](uint16_t) { return false; }) == 1);
        next = 0;
        CHECK(npc::alloc_npc_id(next, [](uint16_t) { return false; }) == 1);
    }
    { // every id in use: none
        uint16_t next = 7;
        CHECK(npc::alloc_npc_id(next, [](uint16_t) { return true; }) == 0);
    }
    { // skips a run of used ids
        std::set<uint16_t> used{5, 6, 7};
        uint16_t next = 5;
        CHECK(npc::alloc_npc_id(next, [&](uint16_t id) { return used.count(id) != 0; }) == 8);
        CHECK(next == 9);
    }
    // BUG-0044: an object that is another creature now
    CHECK(!npc::npc_object_reused(0x65CB8AB, false, 0x65CB8AB, false));
    CHECK(!npc::npc_object_reused(0x65CB8AB, false, 0x65CB8AB, true)); // it died
    CHECK(npc::npc_object_reused(0x65CB8AB, true, 0x65CB8AB, false));  // alive after it was dead
    CHECK(npc::npc_object_reused(0x65CB8AB, false, 0x65CBF12, false)); // another species
}

static void test_hits()
{
    printf("joint hunt hits\n");
    for (int fix = 0; fix < 2; fix++) {
        teamplay::HitTable t(6.0);
        t.fix = fix;
        // 1000 creatures hit once each, one per second: only those of the last 6 s matter
        static char targets[1000];
        for (int i = 0; i < 1000; i++)
            t.hit(&targets[i], 1, i);
        if (!fix)
            CHECK(t.size() == 1000); // the code before BUG-0099: one entry per creature ever hit
        else
            CHECK(t.size() <= 7);
    }
    teamplay::HitTable t(6.0);
    char a = 0, b = 0;
    CHECK(!t.hit(&a, 0, 0));
    CHECK(t.hit(&a, 1, 2));  // another player within the window: joint
    CHECK(!t.hit(&b, 1, 2));
    CHECK(!t.hit(&a, 0, 20)); // the window is over
    t.forget(&a);              // the object was freed: a new creature at its address starts clean
    CHECK(!t.hit(&a, 1, 21));
    t.clear();
    CHECK(t.size() == 0);
}

// BUG-0110: changes around a call into the game that a fault leaves open are undone once per frame
static void set_u32(void* p, uintptr_t v) { *(uint32_t*)p = (uint32_t)v; }
static void test_ledger()
{
    printf("swap ledger\n");
    for (bool guard : {false, true}) {
        swapledger::Ledger<4> l;
        l.guard = guard;
        uint32_t av = 7, flag = 1;
        // a call that returns: nothing left
        size_t m = l.open(set_u32, &av, av, "av");
        av = 9;
        av = 7;
        l.close(m);
        CHECK(l.n == 0 && l.tick() == 0);
        // a call that faults (the close never runs): the frame's tick puts the value back
        m = l.open(set_u32, &av, av, "av");
        av = 9;
        l.fault = true;
        l.close(m);
        l.tick();
        if (guard)
            CHECK(av == 7 && l.restored == 1);
        else
            CHECK(av == 9); // the code before the fix: the partner stays the avatar
        av = 7;
        l.n = 0;
        // an inner call faulted inside an outer one that returned: the outer close undoes it
        size_t outer = l.open(set_u32, &av, av, "av");
        av = 9;
        l.open(set_u32, &flag, flag, "flag"); // inner
        flag = 0;
        av = 7;
        l.close(outer);
        CHECK(flag == 1 && l.n == 0);
        // several own entries of one caller are its own (not leftovers)
        uint32_t x = 1, y = 2;
        m = l.n;
        l.open(set_u32, &x, x, "x");
        l.open(set_u32, &y, y, "y");
        x = y = 5;
        l.close(m, l.n - m);
        CHECK(x == 5 && y == 5 && l.n == 0);
        // full: no entry, nothing breaks
        for (int i = 0; i < 6; i++)
            l.open(set_u32, &x, 1, "x");
        CHECK(l.n == 4);
        l.close(0, 4);
        CHECK(l.n == 0);
    }
}

// BUG-0169: the host's NPC pushes against a rock: it reports 2 m/s and stands 4 m from where the
// guest's proxy can get (the proxy walks into the same rock). Returns the teleports in 40 s.
static int pushing(bool fix, float reachable_after_teleport)
{
    drive::Track t;
    float err = 4.f;
    int tps = 0;
    for (int f = 0; f < 40 * 30; f++) { // 30 frames a second
        double now = 1 + f / 30.0;
        drive::Plan p = drive::plan(t, err, 2.f, now, 8.f, fix);
        if (p.snap || p.stuck || p.stall) {
            tps++;
            err = reachable_after_teleport; // where the collision leaves it
        }
    }
    return tps;
}

static void test_drive()
{
    printf("proxy driving\n");
    CHECK(pushing(false, 0.f) == 0); // the code before BUG-0169: 4 m off for as long as it pushes
    CHECK(pushing(true, 0.f) == 1);  // put in place after ~3 s
    int n = pushing(true, 4.f);      // a spot it cannot stand on: pushed out again each time
    CHECK(n >= 2 && n <= 4);         // not every frame: once per 3 s + 10 s quiet
    // a walking puppet that catches up (the error shrinks) is not teleported
    drive::Track t;
    int tps = 0;
    for (int f = 0; f < 30 * 30; f++) {
        float err = 7.f - f * 0.02f;
        if (err < 0.5f)
            err = 0.5f;
        drive::Plan p = drive::plan(t, err, 3.f, 1 + f / 30.0, 8.f, true);
        tps += p.snap || p.stuck || p.stall;
    }
    CHECK(tps == 0);
    // a remote standing still: the stuck teleport after 1.5 s as before
    drive::Track s;
    bool stuck = false;
    for (int f = 0; f < 60 && !stuck; f++)
        stuck = drive::plan(s, 2.f, 0.f, 1 + f / 30.0, 8.f, true).stuck;
    CHECK(stuck);
    // BUG-0305: a proxy pushed 3 m off the path of a running animal by the proxy beside it (runs at
    // the animal's speed, never closes in): put in place after 0.5 s with the fix, never without
    auto trailing = [](bool fix) {
        drive::Track t;
        int tps = 0;
        float err = 3.f;
        for (int f = 0; f < 3 * 30; f++) {
            drive::Plan p = drive::plan(t, err, 6.5f, 1 + f / 30.0, 8.f, true, fix);
            if (p.snap || p.stuck || p.stall || p.trail) {
                tps++;
                err = 3.f; // pushed off again at once
            }
        }
        return tps;
    };
    CHECK(trailing(false) == 0);
    int tr = trailing(true);
    CHECK(tr >= 2 && tr <= 3); // 0.5 s, then 1 s quiet each time
    // a proxy that closes in is left walking
    drive::Track u;
    int closing = 0;
    for (int f = 0; f < 60; f++)
        closing += drive::plan(u, 3.f - f * 0.05f, 6.5f, 1 + f / 30.0, 8.f, true, true).trail;
    CHECK(closing == 0);
}

// BUG-0329: a mirror whose own ground is 5 m higher than the host's is driven at its own height
static void test_own_height()
{
    printf("mirror target at its own ground height (BUG-0329)\n");
    struct V { float x, y, z; };
    V host{0, -511.f, 0}, cur{3.f, -516.f, 0};
    V t = drive::at_own_height(host, cur, true);
    float rt = std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z), rc = std::sqrt(cur.x * cur.x + cur.y * cur.y + cur.z * cur.z);
    CHECK(std::fabs(rt - rc) < 0.01f);           // the mirror's own distance from the centre
    CHECK(std::fabs(t.x) < 0.01f && t.y < 0);    // the host's direction
    V same = drive::at_own_height(host, cur, false);
    CHECK(same.y == host.y);                      // off: the host's absolute position
    V far{0, -540.f, 0};                          // more than 10 m apart (a flight, a jump): unchanged
    CHECK(drive::at_own_height(far, cur, true).y == far.y);
}

// BUG-0217 / BUG-0223: the stage counters and a module's watch (stage_epoch.h)
static void test_stage_epoch()
{
    using namespace stage_epoch;
    const uint32_t kLoad = 0x1654C08, kMenu = 0x2CCD1D2;
    State s;
    step(s, kMenu);
    CHECK(get(s, kTribe) == 0);
    step(s, kLoad);
    step(s, kTribe);
    CHECK(get(s, kTribe) == 1);
    step(s, kTribe);
    CHECK(get(s, kTribe) == 1);
    step(s, kEditor); // editor, then Done: the same world
    step(s, kEdit);
    step(s, kTribe);
    CHECK(get(s, kTribe) == 1);
    step(s, kEditor); // editor, then the menu, then a load: a new world
    step(s, kMenu);
    step(s, kLoad);
    step(s, kTribe);
    CHECK(get(s, kTribe) == 2);
    step(s, kCiv); // another stage
    CHECK(get(s, kCiv) == 1 && get(s, kTribe) == 2);
    step(s, kScenario); // kScenario keeps only Space
    step(s, kCiv);
    CHECK(get(s, kCiv) == 2);
    step(s, kSpace);
    step(s, kScenario);
    step(s, kSpace);
    CHECK(get(s, kSpace) == 1);
    step(s, kTribe);
    CHECK(get(s, kTribe) == 3);
    CHECK(get(s, kMenu) == 0);

    int a = 0, b = 0;
    Watch w;
    CHECK(!changed(w, 5, true, &a, 7)); // the first call records only (hot reload)
    CHECK(!changed(w, 5, true, &a, 7));
    CHECK(!changed(w, 5, false, nullptr, 0)); // editor: the in-stage signals wait
    CHECK(!changed(w, 5, true, &a, 7));
    CHECK(changed(w, 6, true, &a, 7)); // the stage counter moved
    CHECK(!changed(w, 6, true, &a, 7));
    CHECK(changed(w, 6, true, &b, 7)); // another player object in the stage
    CHECK(!changed(w, 6, true, &b, 7));
    CHECK(changed(w, 6, true, nullptr, 7)); // the object went away (null included): once
    CHECK(!changed(w, 6, true, nullptr, 7));
    CHECK(!changed(w, 6, true, &a, 7)); // back: no recorded object to compare with
    CHECK(changed(w, 6, true, &a, 9)); // another save name
    CHECK(!changed(w, 6, true, &a, 0)); // no save name: no signal
    CHECK(!changed(w, 6, true, &a, 9));
    Watch w2; // recorded outside the stage: no object yet
    CHECK(!changed(w2, 1, false, nullptr, 0));
    CHECK(!changed(w2, 1, true, &a, 3));
    CHECK(!changed(w2, 1, true, &a, 3));
}

// BUG-0255: one list of our objects per save; empty herds only when surely empty (savestrip_rule.h)
static void test_savestrip_rule()
{
    using namespace savestrip;
    int s1, s2;
    SaveState st;
    CHECK(new_save(st, &s1, 10));  // the first Write
    CHECK(!new_save(st, &s1, 10)); // same serializer, same frame: the same save
    CHECK(new_save(st, &s1, 11));  // the same address one frame later: a new save
    CHECK(new_save(st, &s2, 11));  // another serializer: a new save
    CHECK(!new_save(st, &s2, 11));
    CHECK(strip_empty_herd(true, true, false, false));
    CHECK(!strip_empty_herd(false, true, false, false)); // member list not readable
    CHECK(!strip_empty_herd(true, false, false, false)); // has members
    CHECK(!strip_empty_herd(true, true, true, false));   // a creature points at it
    CHECK(!strip_empty_herd(true, true, false, true));   // a creature of the save was unreadable
}

// BUG-0232: the host's wait for the evolution cinematic before a world share. `each` = the fix (one
// timer per guest, restarted when the guest is marked as needing the world); without it one
// global timer (npc_tests --nofix: the checks must fail).
static bool g_nofix = false;
struct Waiter {
    bool needs = false;
    double since = 0;
    double sent_at = -1;
};

// follow_phase's loop over the waiting guests at `now`
static void share_frame(std::vector<Waiter>& w, double& global, bool cine, double now, double due_at, bool each)
{
    for (auto& g : w) {
        if (!g.needs)
            continue;
        double& since = each ? g.since : global;
        if (share_wait::hold(since, cine, now, due_at))
            continue;
        g.since = 0;
        g.needs = false;
        g.sent_at = now;
    }
}

static void test_share_wait()
{
    printf("share wait for the evolution cinematic: per guest (BUG-0232)\n");
    const bool each = !g_nofix;
    // three guests wait while a cinematic plays for 400 s: all get the world after 120 s
    std::vector<Waiter> w(3);
    double global = 0;
    for (auto& g : w)
        g.needs = true;
    for (double t = 1000; t < 1400; t += 1)
        share_frame(w, global, true, t, 1003, each);
    for (auto& g : w)
        CHECK(g.sent_at >= 1120 && g.sent_at <= 1125); // one global timer: 1123 / 1243 / 1363
    // a guest waits and leaves; another one waits 200 s later during a cinematic: held 120 s
    std::vector<Waiter> a(1);
    global = 0;
    a[0].needs = true;
    for (double t = 2000; t < 2050; t += 1)
        share_frame(a, global, true, t, 0, each);
    a.clear(); // the guest left (its Remote is erased)
    std::vector<Waiter> b(1);
    b[0].needs = true; // a new guest, a new Remote
    for (double t = 2250; t < 2500; t += 1)
        share_frame(b, global, true, t, 0, each);
    CHECK(b[0].sent_at >= 2369); // one global timer: sent at once (2250), during the cinematic
    // marked again as needing the world (a new evolution): the timer starts from 0
    Waiter c;
    c.needs = true;
    c.since = 3000; // left over from an earlier wait
    if (each)
        c.since = 0; // on_mode_change / share_all / a join in a menu reset it with needs_world
    std::vector<Waiter> cv{c};
    for (double t = 3200; t < 3400; t += 1)
        share_frame(cv, global, true, t, 0, each);
    CHECK(cv[0].sent_at >= 3319);
    // no cinematic: sent as soon as the 3 s after the editor are over
    std::vector<Waiter> d(2);
    for (auto& g : d)
        g.needs = true;
    for (double t = 4000; t < 4010; t += 1)
        share_frame(d, global, false, t, 4003, each);
    CHECK(d[0].sent_at == 4003 && d[1].sent_at == 4003);
}

// BUG-0258: the game's save name reads "snapshot.spo" after the live Creature -> Tribe change; the
// planet played before it stays the player's world (world_name.h). --nofix: the raw name (fails).
static void test_world_name()
{
    using world_name::effective;
    bool fix = !g_nofix;
    world_name::State s;
    CHECK(effective(s, "SaveGame", fix) == "SaveGame");       // galaxy menu
    CHECK(effective(s, "snapshot.spo", fix) == "snapshot.spo"); // nothing known: as is
    CHECK(effective(s, "Scalinus.spo", fix) == "Scalinus.spo"); // the game loaded
    CHECK(effective(s, "snapshot.spo", fix) == "Scalinus.spo"); // the Tribe intro: still Scalinus
    CHECK(effective(s, "snapshot.spo", fix) == "Scalinus.spo"); // ... for minutes
    CHECK(effective(s, "Scalinus.spo", fix) == "Scalinus.spo"); // the next save: the same place
    CHECK(effective(s, "SaveGame", fix) == "SaveGame");         // back in the menu: forgotten
    CHECK(effective(s, "snapshot.spo", fix) == "snapshot.spo"); // a new game never inherits it
    CHECK(effective(s, "Земля.spo", fix) == "Земля.spo");
    CHECK(effective(s, "Cadian.spo", fix) == "Cadian.spo");     // another planet loaded
    CHECK(effective(s, "snapshot.spo", fix) == "Cadian.spo");
    CHECK(!world_name::is_planet("snapshot.spo") && !world_name::is_planet("a\\b.spo") && !world_name::is_planet(".spo"));
}

// BUG-0175: a mirror that cannot move by itself (the 2024 guest's paused game time after a load)
// follows only by drive::step's per-frame pull: how far behind a target
// moving at v it settles at a frame rate. Returns the error after 10 s.
static float pulled_lag(float k60, float v, double fps, bool fix)
{
    const double dt = 1.0 / fps;
    float target = 0, cur = 0;
    for (int f = 0; f < (int)(10 * fps); f++) {
        target += v * (float)dt;
        cur += (target - cur) * drive::pull_k(k60, dt, fix);
    }
    return target - cur;
}

static void test_pull_per_second()
{
    printf("mirror pull per second, not per frame (BUG-0175)\n");
    const bool fix = !g_nofix;
    // a citizen walking at 5.5 m/s (drive::step's nudge, 15 % at 60 fps)
    float c60 = pulled_lag(0.15f, 5.5f, 60, fix), c15 = pulled_lag(0.15f, 5.5f, 15, fix);
    float c30 = pulled_lag(0.15f, 5.5f, 30, fix);
    printf("  citizen: %.2f m at 60 fps, %.2f m at 30 fps, %.2f m at 15 fps\n", c60, c30, c15);
    CHECK(std::fabs(c60 - 0.52f) < 0.05f); // 60 fps: the pull of before the fix
    CHECK(c15 <= c60 * 1.05f);             // a lower frame rate trails no further
    CHECK(c30 <= c60 * 1.05f);
    // the pull stays a pull: never past the target, and a long hitch is not a full teleport
    CHECK(drive::pull_k(0.15f, 1.0 / 60) > 0.149f && drive::pull_k(0.15f, 1.0 / 60) < 0.151f);
    CHECK(drive::pull_k(0.15f, 5.0) < 0.7f);
    CHECK(drive::pull_k(0.15f, 0.0) == 0.15f);
}

// BUG-0404: the busy gate (busy.h) - the reasons, their names and the wait of one action
static void test_busy_gate()
{
    printf("busy gate: reasons, names, waits (BUG-0404)\n");
    CHECK(busy::bits(false, 0, false, false, false) == 0);
    CHECK(busy::bits(true, 1, false, false, false) == (busy::kCinematic | busy::kInputLock));
    CHECK(busy::bits(false, 0, true, true, true) == (busy::kPaused | busy::kEditor | busy::kLoading));
    CHECK(busy::names(0) == "-");
    CHECK(busy::names(busy::kCinematic | busy::kPaused) == "cinematic,paused");
    // the gates: an editor waits for a cinematic and a pause; the still gate (census) for a pause, not a cinematic
    CHECK((busy::kEditorGate & busy::kCinematic) && (busy::kEditorGate & busy::kPaused));
    CHECK((busy::kStillGate & busy::kPaused) && !(busy::kStillGate & busy::kCinematic));
    // a cinematic of 7 s: held 7 s, then free, not expired
    busy::Wait w;
    bool exp = true;
    int held = 0;
    for (double t = 100; t < 120; t += 1)
        held += busy::hold(w, t < 107 ? busy::kCinematic : 0u, t, 60.0, busy::kPaused, 300.0, &exp);
    CHECK(held == 7 && !exp && w.since == 0);
    // a cinematic that never ends: held 60 s, then expired (the action's own fallback)
    w = {};
    double went = 0;
    for (double t = 100; t < 200 && !went; t += 1)
        if (!busy::hold(w, busy::kCinematic, t, 60.0, busy::kPaused, 300.0, &exp))
            went = t;
    CHECK(went == 160 && exp);
    // a pause alone waits 300 s; a cinematic that starts after 100 s of pause still gets its full 60 s
    w = {};
    held = 0;
    for (double t = 1; t < 100; t += 1)
        held += busy::hold(w, busy::kPaused, t, 60.0, busy::kPaused, 300.0, &exp);
    CHECK(held == 99 && w.since == 1 && w.other_since == 0);
    CHECK(busy::hold(w, busy::kCinematic | busy::kPaused, 100, 60.0, busy::kPaused, 300.0, &exp) && w.other_since == 100);
    CHECK(busy::hold(w, busy::kCinematic | busy::kPaused, 159, 60.0, busy::kPaused, 300.0, &exp));
    CHECK(!busy::hold(w, busy::kCinematic | busy::kPaused, 160, 60.0, busy::kPaused, 300.0, &exp) && exp);
    // a pause that never ends: 300 s, then expired
    w = {};
    went = 0;
    for (double t = 1000; t < 1400 && !went; t += 1)
        if (!busy::hold(w, busy::kPaused, t, 60.0, busy::kPaused, 300.0, &exp))
            went = t;
    CHECK(went == 1300 && exp);
    // the share gate is BUG-0019's cinematic only (a pause of the game's own held shares 120 s)
    CHECK(busy::kShareGate == busy::kCinematic);
}

// fields_wire.h (BUG-0419 G2): MSG_FIELDS round trip, chunking, malformed packets, the compare rule
static void test_fields_wire()
{
    fields_wire::Batch b;
    b.kind = 2;
    b.fids = {1};
    for (int i = 0; i < 500; i++) { // more than one packet
        b.ids.push_back((uint16_t)(i + 1));
        b.vals.push_back(0.5f + i * 0.01f);
    }
    auto ws = fields_wire::encode(b);
    CHECK(ws.size() >= 2);
    std::vector<uint16_t> ids;
    std::vector<float> vals;
    for (auto& w : ws) {
        CHECK(w.size() <= net::kMaxPacket - 64);
        net::Reader r(w.data.data(), w.data.size());
        fields_wire::Batch d;
        CHECK(fields_wire::decode(r, d) && d.kind == 2 && d.fids == b.fids);
        ids.insert(ids.end(), d.ids.begin(), d.ids.end());
        vals.insert(vals.end(), d.vals.begin(), d.vals.end());
    }
    CHECK(ids == b.ids && vals == b.vals);
    // a cut packet, a wrong count, no fields: refused
    net::Writer& w = ws[0];
    net::Reader cut(w.data.data(), w.data.size() - 1);
    fields_wire::Batch d;
    CHECK(!fields_wire::decode(cut, d));
    std::vector<uint8_t> bad = {2, 0, 0, 0};
    net::Reader nf(bad.data(), bad.size());
    CHECK(!fields_wire::decode(nf, d));
    fields_wire::Batch mism = b;
    mism.vals.pop_back();
    CHECK(fields_wire::encode(mism).empty());
    // compare: 2 % of the wanted value, NaN always different; sane range
    CHECK(!fields_wire::differs(1.01f, 1.0f, 0.02f));
    CHECK(fields_wire::differs(0.93f, 0.80f, 0.02f)); // the first detector finding (BUG-0461)
    CHECK(fields_wire::differs(std::nanf(""), 1.0f, 0.02f));
    CHECK(!fields_wire::sane(1e30f, 0.001f, 1000.f) && !fields_wire::sane(-1.f, 0.001f, 1000.f) &&
          fields_wire::sane(4.9f, 0.001f, 1000.f));
}


// W2 (BUG-0564): the whole-planet match and the extra streaks (realign_rule.h)
static void test_realign_rule()
{
    using realign::Obj;
    std::vector<Obj> host = {{0, 0, 0, 1000, realign::kFlPlayer}, {100, 0, 0, 500, 0}};
    std::vector<Obj> local = {{1, 0, 0, 1000, realign::kFlPlayer}, {130, 0, 0, 900, 0}, {300, 0, 0, 0, 0}, {5, 0, 0, 0, 0}};
    auto m = realign::match(host, local, 40.f);
    CHECK(m.bound.size() == 2);   // the player village with the player's, the NPC one 30 m off
    CHECK(m.lack.empty());
    CHECK(m.extra.size() == 2);   // 300 m away, and the NPC village 5 m from the player's (another flag)
    CHECK(realign::state_off(500, 900) && !realign::state_off(500, 515));
    auto m2 = realign::match(host, local, 20.f);
    CHECK(m2.lack.size() == 1 && m2.lack[0] == 1);
    realign::Streaks s;
    std::vector<uint64_t> due;
    s.step({7, 8}, 2, 4, due);
    CHECK(due.empty());            // one look is not enough
    s.step({7}, 2, 4, due);
    CHECK(due.size() == 1 && due[0] == 7);
    s.step({8}, 2, 4, due);
    CHECK(due.empty());            // 8 had a partner in between: it starts over
    s.step({8}, 0, 4, due);
    CHECK(due.empty() && s.n.empty()); // a host list without the kind while this game has several: no list of the planet
}

// BUG-1055: the lifecycle registry resets the entries of a scope (with their own switch on), and keeps what a reset left
static int g_lc_session = 0, g_lc_world = 0, g_lc_both = 0;
static bool g_lc_fix = true;
SESSION_STATE("t.session", nullptr, [] { g_lc_session = 0; }, []() -> size_t { return (size_t)g_lc_session; });
WORLD_STATE("t.world", &g_lc_fix, [] { g_lc_world = 0; }, []() -> size_t { return (size_t)g_lc_world; });
LIFECYCLE_STATE("t.both", lifecycle::kSession | lifecycle::kWorld, nullptr, [] { g_lc_both = 0; }, []() -> size_t { return (size_t)g_lc_both; });
static void test_lifecycle()
{
    g_lc_session = 2, g_lc_world = 3, g_lc_both = 1;
    CHECK(lifecycle::held() == "t.session 2\nt.world 3\nt.both 1\n");
    lifecycle::reset(lifecycle::kSession, !g_nofix);
    CHECK(g_lc_session == 0 && g_lc_both == 0 && g_lc_world == 3); // a session end keeps the world's state
    CHECK(lifecycle::left(lifecycle::kSession).empty());
    g_lc_fix = false; // the entry's own switch off: kept, and listed as left
    lifecycle::reset(lifecycle::kWorld, true);
    CHECK(g_lc_world == 3 && lifecycle::left(lifecycle::kWorld) == "t.world 3\n");
    g_lc_fix = true;
    g_lc_both = 4;
    lifecycle::reset(lifecycle::kWorld, true);
    CHECK(g_lc_world == 0 && g_lc_both == 0 && lifecycle::left(lifecycle::kWorld).empty());
    g_lc_session = 1;
    lifecycle::reset(lifecycle::kSession, false); // the registry's switch off: nothing reset
    CHECK(g_lc_session == 1 && lifecycle::left(lifecycle::kSession) == "t.session 1\n");
    CHECK(lifecycle::resets(lifecycle::kSession) == 2 && lifecycle::resets(lifecycle::kWorld) == 2);
    lifecycle::WorldWatch w;
    CHECK(!w.changed(5)); // the first call only records
    CHECK(!w.changed(5) && w.changed(6) && !w.changed(6));
}

// D2 (audit TST-4): the warm-reset fingerprint: every entry with a digest (its own, else held()) is listed with it, the
// hash follows the lines; reset_all clears both scopes; an entry whose reset forgets its state (a planted leftover)
// stays in the fingerprint after reset_all, and its own digest is used instead of held()
static uint32_t g_fp_value = 0, g_fp_forgot = 0;
LIFECYCLE_STATE_D("t.digest", lifecycle::kWorld, nullptr, [] { g_fp_value = 0; },
                  []() -> size_t { return g_fp_value ? 1 : 0; }, []() -> uint32_t { return g_fp_value; });
SESSION_STATE("t.forgets", nullptr, [] {}, []() -> size_t { return g_fp_forgot; });
static void test_fingerprint()
{
    lifecycle::reset_all(true);
    lifecycle::Fingerprint clean = lifecycle::fingerprint();
    CHECK(clean.lines.empty() && clean.holding == 0 && clean.entries == lifecycle::table().size());
    g_fp_value = 0xABC;
    g_lc_session = 2;
    lifecycle::Fingerprint f = lifecycle::fingerprint();
    CHECK(f.lines == "t.session 00000002\nt.digest 00000ABC\n" && f.holding == 2 && f.hash != clean.hash);
    g_fp_value = 0xABD; // the same count (held 1), another state: the digest tells them apart
    CHECK(lifecycle::fingerprint().hash != f.hash);
    lifecycle::reset_all(true);
    CHECK(lifecycle::fingerprint().hash == clean.hash && g_fp_value == 0 && g_lc_session == 0);
    g_fp_forgot = 3; // a module whose reset forgets this
    lifecycle::reset_all(true);
    f = lifecycle::fingerprint();
    CHECK(f.lines == "t.forgets 00000003\n" && f.hash != clean.hash);
    g_fp_forgot = 0;
    g_lc_world = 5;
    lifecycle::reset_all(false); // the registry's switch off: nothing reset, all of it in the fingerprint
    CHECK(lifecycle::fingerprint().lines == "t.world 00000005\n");
    lifecycle::reset_all(true);
    CHECK(lifecycle::fingerprint().hash == clean.hash);
}

// BUG-1047: the call guard registry: a hold sets and clears its guard; a hold a caught fault cut short (unwind) leaves
// it set, and the frame's reset clears every registered guard (a flag or a depth counter) that is still set
static bool g_cg_a, g_cg_b, g_cg_free;
static int g_cg_depth;
CALL_GUARD("t.a", g_cg_a);
CALL_GUARD("t.b", g_cg_b);
CALL_GUARD_DEPTH("t.depth", g_cg_depth);
static void test_call_guard()
{
    {
        callguard::Hold h(g_cg_a);
        CHECK(g_cg_a);
        {
            callguard::Depth d(g_cg_depth);
            CHECK(g_cg_depth == 1);
        }
        CHECK(g_cg_depth == 0);
    }
    CHECK(!g_cg_a);
    {
        callguard::Hold h(g_cg_b, false); // `flag = local`: may hold false
        CHECK(!g_cg_b);
    }
    CHECK(callguard::reset(true) == 0); // nothing set outside the holds
    CHECK(callguard::unwind("t.a") && callguard::unwind("t.depth") && !callguard::unwind("t.none"));
    {
        callguard::Hold h(g_cg_a);
        callguard::Depth d(g_cg_depth);
    }
    CHECK(g_cg_a && g_cg_depth == 1); // as a fault the game caught leaves them
    {
        callguard::Hold h(g_cg_a); // the next hold is a normal one again
    }
    CHECK(!g_cg_a);
    g_cg_a = true;
    g_cg_free = true; // not registered: never touched
    size_t n = callguard::reset(!g_nofix);
    CHECK(n == 2 && !g_cg_a && g_cg_depth == 0 && g_cg_free);
    CHECK(callguard::state().last == "t.a,t.depth");
    CHECK(callguard::status() == "t.a set=0 cleared=1\nt.b set=0 cleared=0\nt.depth set=0 cleared=1\n");
    g_cg_b = true;
    CHECK(callguard::reset(false) == 0 && g_cg_b); // the registry's switch off: left set (0.7.13)
    g_cg_b = false;
}

// A14 (BUG-1130): the off-main game calls, per call site and game function; the first call of a site is reported
static void test_off_main()
{
    offmain::Table t;
    CHECK(t.note(0x10001000, 0xC1A520, 7));   // first of its site
    CHECK(!t.note(0x10001000, 0xC1A520, 8));  // the same site again: counted, not reported
    CHECK(t.note(0x10001000, 0x9FBF00, 7));   // the same place calling another game function is another site
    CHECK(t.note(0x10002000, 0xC1A520, 7));
    CHECK(t.total == 4 && t.used == 3 && t.sites[0].n == 2 && t.sites[0].tid == 7);
    CHECK(t.status(0x10000000) == "off_main calls=4 sites=3\n"
                                  "  coop.dll+0x1000 -> game 0xC1A520 calls=2 first_thread=7\n"
                                  "  coop.dll+0x1000 -> game 0x9FBF00 calls=1 first_thread=7\n"
                                  "  coop.dll+0x2000 -> game 0xC1A520 calls=1 first_thread=7\n");
    for (uintptr_t i = 0; i < offmain::Table::kMax; i++)
        t.note(0x20000000 + i, 1, 9);
    CHECK(t.used == offmain::Table::kMax && t.dropped == 3 && t.total == 4 + offmain::Table::kMax);
    CHECK(t.status(0).find(" dropped=3\n") != std::string::npos);
    t.clear();
    CHECK(t.total == 0 && t.used == 0 && t.status(0) == "off_main calls=0 sites=0\n");
}

// D3 (npc_proxy_rules.h): the guest's proxy rules of npc.cpp (staleness BUG-0009 / BUG-0611, a body that stays gone
// BUG-0383, the guest's own NPCs BUG-0412, the placing BUG-0550 / BUG-0281, the nest mound BUG-0562)
static void test_proxy_rules()
{
    printf("npc proxy rules\n");
    using namespace npc_rules;
    // the states flow only within 0.5 s of the last complete batch: a host standing still drops nothing
    CHECK(states_flow(10.0, 9.6) && !states_flow(10.0, 9.4));
    // fresh within 5 s of its own last state
    CHECK(stale(100.0, 95.5, 0.0) == Stale::Fresh);
    CHECK(stale(100.0, 95.0, 0.0) == Stale::Fresh); // (exactly 5 s: still fresh, `> 5` drops)
    CHECK(stale(100.0, 94.0, 0.0) == Stale::Drop);
    // BUG-0611: after a freeze every proxy's last state is old; for 5 s after the states flow again none is dropped
    CHECK(stale(100.0, 60.0, 97.0) == Stale::Thaw);
    CHECK(stale(100.0, 60.0, 95.0) == Stale::Thaw);
    CHECK(stale(100.0, 60.0, 94.9) == Stale::Drop);
    // BUG-0383: a body this game made and removed stays gone; a body first seen dead is made (it plays its death)
    CHECK(!remake(true, true) && remake(true, false) && remake(false, true) && remake(false, false));
    // BUG-0412: the own NPCs stay while the host is away, or while nothing is mirrored and the host is not here
    CHECK(keep_locals(true, false, true, true));
    CHECK(keep_locals(false, true, true, false));
    CHECK(!keep_locals(false, true, true, true));   // the host is here: its NPCs come
    CHECK(!keep_locals(false, false, true, false)); // proxies exist: the host owns NPCs
    CHECK(!keep_locals(false, true, false, false)); // (no host_here callback: no hold)
    // the placing
    PlaceIn in;
    in.speed = 4.f;
    in.off = 1.f;
    CHECK(place(in) == Place::Walk);
    in.host_air = true;
    CHECK(place(in) == Place::Air);   // BUG-0550: off its ground on the host, before any walk
    in.host_under = true;
    CHECK(place(in) == Place::Walk);  // BUG-1357: under the host's ground is not in the air: walked on this game's ground
    in.speed = 0.f;
    CHECK(place(in) == Place::Stand); // (standing: driven, drive::step puts it onto the ground)
    in.speed = 4.f;
    in.host_under = false;
    in.host_dead = true;
    CHECK(place(in) == Place::Walk);  // a dead NPC is never put in the air
    in.host_air = in.host_dead = false;
    in.off = 9.f;
    CHECK(place(in) == Place::Stand); // too far from its target: driven (put in place) first
    in.off = 1.f;
    in.speed = 0.3f;
    CHECK(place(in) == Place::Stand); // standing
    in.speed = 4.f;
    in.stage = false;
    CHECK(place(in) == Place::Stand); // not a stage whose proxies are walked
    in.stage = true;
    in.killed = true;
    CHECK(place(in) == Place::Corpse);
    in.host_air = true;
    CHECK(place(in) == Place::Corpse); // a corpse is never in the air or walked
    // BUG-0562: a target 0.5 m inside the mound (surface 1000.5 over terrain 1000) goes 5 cm under the surface
    float k = mound_lift(1000.f, 1000.5f, 1000.f);
    CHECK(k > 1.f && std::fabs(1000.f * k - 1000.45f) < 1e-3f);
    CHECK(mound_lift(1000.f, 1000.05f, 999.f) == 1.f); // on the surface already
    CHECK(mound_lift(1000.f, 1003.f, 999.f) == 1.f);   // 3 m under: not a mound (a cliff, a cave)
    CHECK(mound_lift(1000.f, 1000.5f, 1000.45f) == 1.f); // the surface is the terrain (no mound)
    CHECK(mound_lift(0.5f, 1000.f, 999.f) == 1.f);     // no position
    // BUG-1174 (owner decision 2): held through the host's editor and the second after it, not through a menu or load
    CHECK(editor_hold(true, true, false, false));   // the host is away in its editor
    CHECK(editor_hold(true, false, true, false));   // back in its stage, the away state not over yet
    CHECK(!editor_hold(true, false, false, false)); // away for another reason from the start: the hand-over
    CHECK(!editor_hold(true, true, true, true));    // editor -> main menu / load: away for real
    CHECK(!editor_hold(false, true, true, false));  // not away: nothing to hold
}


// BUG-1292 (found by the Lineages fork, its BUG-9157): a model of the game's base max health (0xC04170) with a null
// species read: every branch that reads species +0x56C faults on a null species, the hook answers those without the
// native. FAILS with --nofix (the switch off: the native runs and the model faults)
static void test_max_hp_null_species()
{
    printf("base max health with a null species (BUG-1292)\n");
    const bool fix = !g_nofix;
    struct Creature {
        bool species = true, adventure = false, has_herd = true, has_tuning = true;
        bool of_player_species = false, ps_null = false; // its species is the world's PlayerSpecies / PlayerSpecies is null
        float herd_hp = 0, tuning_hp = 0, species_hp = 0, kept = 0;
    };
    // the native as the disassembly reads (fault = a read through the null species at 0xC0419D / 0xC04252)
    auto native = [](const Creature& c, bool& fault) {
        fault = false;
        bool is_ps = c.species ? c.of_player_species : c.ps_null; // a null species equals a null PlayerSpecies
        if (c.adventure || is_ps) {
            fault = !c.species;
            return 100.f + (c.species ? c.species_hp : 0);
        }
        if (c.has_herd && c.herd_hp > 0.f)
            return c.herd_hp;
        if (c.has_tuning)
            return c.tuning_hp;
        fault = !c.species;
        return 100.f + (c.species ? c.species_hp : 0);
    };
    auto hook = [&](const Creature& c, bool& fault) {
        if (max_hp_rule::guard(fix, !c.species, c.adventure, c.ps_null, c.has_herd, c.herd_hp, c.has_tuning)) {
            fault = false;
            return max_hp_rule::fallback(c.kept);
        }
        return native(c, fault);
    };
    bool fault = false;
    // the fork's case: no species, no herd health, no tuning
    Creature a;
    a.species = false; a.has_herd = false; a.has_tuning = false; a.kept = 44.f;
    float v = hook(a, fault);
    CHECK(!fault && v == 44.f);
    // a herd without health (0.0) is the same
    Creature b = a;
    b.has_herd = true; b.herd_hp = 0.f; b.kept = 0.f;
    v = hook(b, fault);
    CHECK(!fault && v == 1.f);
    // an adventure reads the species first
    Creature c = a;
    c.adventure = true; c.has_herd = true; c.herd_hp = 30.f;
    v = hook(c, fault);
    CHECK(!fault && v == 44.f);
    // a null species while PlayerSpecies is null too counts as the player species
    Creature d = a;
    d.ps_null = true; d.has_herd = true; d.herd_hp = 30.f;
    v = hook(d, fault);
    CHECK(!fault && v == 44.f);
    // the native stays the answer where it never reads the species: herd health, a tuning, any creature with a species
    Creature e = a;
    e.has_herd = true; e.herd_hp = 30.f;
    CHECK(hook(e, fault) == 30.f && !fault);
    Creature f = a;
    f.has_tuning = true; f.tuning_hp = 12.f;
    CHECK(hook(f, fault) == 12.f && !fault);
    Creature g;
    g.has_herd = false; g.has_tuning = false; g.species_hp = 5.f;
    CHECK(hook(g, fault) == 105.f && !fault);
    CHECK(max_hp_rule::fallback(NAN) == 1.f && max_hp_rule::fallback(-3.f) == 1.f);
}


// BUG-1294 (found by the Lineages fork, its BUG-9166): a waiting share joins only a save posted when or after it was
// asked for. FAILS with --nofix (any save in flight: the share goes out with an older save)
static void test_share_fresh()
{
    printf("a share joins only a save made after it was asked for (BUG-1294)\n");
    using share_wait::Merge;
    const bool fresh = !g_nofix;
    // two shares asked in one frame (BUG-0112): one save for both
    CHECK(share_wait::merge(fresh, 1000, true, 1000) == Merge::Join);
    // a share asked 1 s after another share's save was posted: it waits for its own save
    CHECK(share_wait::merge(fresh, 2000, true, 1000) == Merge::Wait);
    // a share asked before a save that is in flight now: joins it
    CHECK(share_wait::merge(fresh, 500, true, 1000) == Merge::Join);
    // nothing in flight: its own save
    CHECK(share_wait::merge(fresh, 2000, false, 1000) == Merge::None);
}

// BUG-1360 (npc.walk_gait): the stop clamp of BUG-0361 (px.walk_sp) belongs to one walk. The lab's case (npc_walk_novel
// 20261120-133703, proxy #21): a reported slow walk (0.31 m/s) left walk_sp at 0.31; every later walk without a
// reported speed (the test's `coop.npctrack novel 1`) was clamped to it: the game walked the proxy at 0.28-0.31 m/s
// (the standing idle) while its path ran at 4 m/s. FAILS with --nofix.
static void test_walk_gait()
{
    printf("walk gait: an unreported walk is not clamped to an earlier walk's speed (BUG-1360)\n");
    using namespace npc_logic;
    const bool fix = !g_nofix;
    auto frame = [](bool kin, Vec3 vel, Vec3 path, float sp_ema, float walk_sp, bool f) {
        WalkIn in;
        in.kinematic = kin;
        in.vel = vel;
        in.path_v = path;
        in.path_v_ema = path;
        in.path_sp_ema = sp_ema;
        in.walk_sp = walk_sp;
        return walk_velocity(in, f);
    };
    // a slow reported walk: walk_sp 0.31
    WalkOut a = frame(true, {0.31f, 0, 0}, {0.31f, 0, 0}, 0.31f, 0.f, fix);
    CHECK(std::fabs(a.walk_sp - 0.31f) < 1e-4f);
    // it stands (not walked, no speed), then an unreported walk at 4 m/s starts and goes on
    WalkOut b = frame(false, {}, {}, 0.f, a.walk_sp, fix);
    WalkOut c = frame(false, {}, {4.f, 0, 0}, 4.f, b.walk_sp, fix);
    CHECK(std::fabs(speed(c.vel) - 4.f) < 0.01f); // the start: the path's velocity (both rules)
    WalkOut d = frame(true, {}, {4.f, 0, 0}, 4.f, c.walk_sp, fix);
    CHECK(std::fabs(speed(d.vel) - 4.f) < 0.01f); // 0.31 m/s without the fix (the lab's idle frames)
    // the switch off is 0.7.16.1: the stale clamp
    {
        WalkOut d0 = frame(true, {}, {4.f, 0, 0}, 4.f, frame(false, {}, {4.f, 0, 0}, 4.f, 0.31f, false).walk_sp, false);
        CHECK(std::fabs(speed(d0.vel) - 0.31f) < 0.01f);
    }
    // within one reported walk the stop clamp stays (BUG-0361): a 37 m/s path at the stop is held to the walk's 4 m/s
    WalkOut e = frame(true, {}, {37.f, 0, 0}, 4.f, 4.f, fix);
    CHECK(std::fabs(speed(e.vel) - 4.f) < 0.01f);
    // an unreported walk's path jump (over 15 m/s) is no velocity (drive::path_velocity's rule); a 6 m/s path is
    WalkOut f = frame(true, {}, {20.f, 0, 0}, 4.f, 0.f, fix);
    CHECK(!fix || speed(f.vel) < 0.01f);
    WalkOut g = frame(true, {}, {6.f, 0, 0}, 6.f, 0.f, fix);
    CHECK(std::fabs(speed(g.vel) - 6.f) < 0.01f);
    // a reported walk slower along its path: the walk at the path's speed (BUG-0361), walk_sp the reported one
    WalkOut h = frame(true, {5.f, 0, 0}, {2.f, 0, 0}, 2.f, 0.f, fix);
    CHECK(std::fabs(h.walk_sp - 5.f) < 0.01f && std::fabs(h.walk_speed - 2.2f) < 0.01f);
    // standing still: no velocity, walk_sp forgotten with the fix only
    WalkOut i = frame(false, {}, {}, 0.f, 3.f, fix);
    CHECK(speed(i.vel) < 0.01f && (fix ? i.walk_sp == 0.f : i.walk_sp == 3.f));
}

// BUG-1388: standing Creature NPC re-placed > 3 m in <= 0.30 s snaps proxy instead of walking
static void test_standing_replace()
{
    printf("standing replace: post-editor nest re-placement snaps proxy (BUG-1388)\n");
    using namespace npc_logic;
    // 1. One-step 5.6 m re-placement while host speed is 0 -> snaps when fix is on, not when off
    {
        ReplaceTrack tr;
        CHECK(!standing_replace(tr, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, 10.0, true));
        CHECK(!standing_replace(tr, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, 10.05, true));
        CHECK(standing_replace(tr, {5.6f, 0, 0}, {0, 0, 0}, {0, 0, 0}, 10.10, true));
        // after snap, staying at the new pos does not re-trigger
        CHECK(!standing_replace(tr, {5.6f, 0, 0}, {0, 0, 0}, {5.6f, 0, 0}, 10.15, true));
    }
    // 2. Fix off: never snaps
    {
        ReplaceTrack tr;
        CHECK(!standing_replace(tr, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, 10.0, false));
        CHECK(!standing_replace(tr, {5.6f, 0, 0}, {0, 0, 0}, {0, 0, 0}, 10.05, false));
    }
    // 3. Multi-frame 5.6 m re-placement over 0.15 s (e.g. two snapshots) still triggers within kReplaceWindowS
    {
        ReplaceTrack tr;
        CHECK(!standing_replace(tr, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, 10.0, true));
        CHECK(!standing_replace(tr, {2.0f, 0, 0}, {0, 0, 0}, {0, 0, 0}, 10.05, true));
        CHECK(standing_replace(tr, {5.6f, 0, 0}, {0, 0, 0}, {0.5f, 0, 0}, 10.10, true));
    }
    // 4. Normal walking NPC (reported speed 6 m/s) does NOT trigger standing replace
    {
        ReplaceTrack tr;
        CHECK(!standing_replace(tr, {0, 0, 0}, {6.f, 0, 0}, {0, 0, 0}, 10.0, true));
        CHECK(!standing_replace(tr, {5.6f, 0, 0}, {6.f, 0, 0}, {0, 0, 0}, 10.05, true));
    }
    // 5. Unreported walk at 4 m/s (1.2 m in 0.30 s) does NOT trigger standing replace
    {
        ReplaceTrack tr;
        for (int k = 0; k < 40; k++) {
            double t = 10.0 + k * 0.05;
            float x = (float)(k * 0.05 * 4.0);
            CHECK(!standing_replace(tr, {x, 0, 0}, {0, 0, 0}, {std::max(0.f, x - 0.5f), 0, 0}, t, true));
        }
    }
    // 6. Proxy already near target (< 3 m) does NOT trigger
    {
        ReplaceTrack tr;
        CHECK(!standing_replace(tr, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, 10.0, true));
        CHECK(!standing_replace(tr, {5.6f, 0, 0}, {0, 0, 0}, {5.0f, 0, 0}, 10.05, true));
    }
}

// BUG-1527 / BUG-1515: social_logic.h
static void test_social_logic()
{
    using namespace social_logic;
    SoloEvents s;
    uint32_t a[3] = {0x067A24D5u, 0x2B978C46u, 0x40626200u}, b[3] = {0x24E813CDu, 0x2B978C46u, 0x40626200u};
    CHECK(!s.add(a, 2) && !s.add(a, 6) && !s.add(a, 7) && s.empty()); // attacked and egg events are not kept
    CHECK(s.add(a, 0) && s.add(a, 0) && s.add(b, 0) && s.add(a, 3));
    CHECK(s.v.size() == 3 && s.v[0].count == 2 && s.v[1].count == 1 && s.v[2].event == 3);
    for (int i = 0; i < 100; i++)
        s.add(b, 5);
    CHECK(s.v.back().count == kSoloCountMax && s.dropped == 100 - kSoloCountMax);
    SoloEvents f;
    for (uint32_t i = 0; i < kSoloMax + 5; i++) {
        uint32_t k[3] = {i + 1, 0, 0};
        f.add(k, 0);
    }
    CHECK(f.v.size() == kSoloMax && f.dropped == 5);
    // kept only by a guest, while the host is away, for its own game's creatures, with the fix
    CHECK(keep_own(true, true, true, false));
    CHECK(!keep_own(false, true, true, false) && !keep_own(true, false, true, false) && !keep_own(true, true, false, false) &&
          !keep_own(true, true, true, true));
    // the host's table: never while away (fix), held after a send until a newer table or kSoloHoldS
    CHECK(enforce_now(false, true, 10, -1, 0));
    CHECK(!enforce_now(true, true, 10, -1, 0));
    CHECK(enforce_now(true, false, 10, -1, 0));
    CHECK(!enforce_now(true, false, 10, 9.5, 9.0));
    CHECK(enforce_now(true, false, 10, 9.5, 9.8));
    CHECK(enforce_now(true, false, 10, 6.0, 5.0));
    SoloEvent ok{{1, 2, 3}, 0, 4}, bad1{{1, 2, 3}, 2, 4}, bad2{{1, 2, 3}, 0, 0}, bad3{{0, 2, 3}, 0, 1}, bad4{{1, 2, 3}, 3, 51};
    CHECK(entry_ok(ok) && !entry_ok(bad1) && !entry_ok(bad2) && !entry_ok(bad3) && !entry_ok(bad4));
    // BUG-1515: a won meter closes after the hold
    CHECK(!meter_close_due(true, 10.0, 10.5, 1.5) && meter_close_due(true, 10.0, 11.6, 1.5));
    CHECK(meter_close_due(false, 10.0, 10.1, 1.5) && meter_close_due(true, -1, 10.1, 1.5));
    // BUG-1540: host materializes undiscovered wild species default relation (1..5) before ApplyEvent
    CHECK(should_materialize_rel(true, true, true, true, 0, 5));
    CHECK(should_materialize_rel(true, true, true, true, 0, 3));
    CHECK(!should_materialize_rel(false, true, true, true, 0, 5));  // fix off
    CHECK(!should_materialize_rel(true, false, true, true, 0, 5));  // guest
    CHECK(!should_materialize_rel(true, true, false, true, 0, 5));  // not Creature stage
    CHECK(!should_materialize_rel(true, true, true, false, 0, 5));  // null creature
    CHECK(!should_materialize_rel(true, true, true, true, 5, 5));   // already materialized
    CHECK(!should_materialize_rel(true, true, true, true, 0, 0));   // unknown default
    CHECK(!should_materialize_rel(true, true, true, true, 0, 6));   // player species / allied

    // BUG-1256: guest pack recruit brain limits, eligibility, and PackOwners lifecycle
    CHECK(pack_limit_for_brain(-1) == 0 && pack_limit_for_brain(0) == 0 && pack_limit_for_brain(1) == 1 &&
          pack_limit_for_brain(2) == 2 && pack_limit_for_brain(3) == 3 && pack_limit_for_brain(4) == 3);
    CHECK(can_recruit(false, true, false, 0, 1) == RecruitFail::Disabled);
    CHECK(can_recruit(true, false, false, 0, 1) == RecruitFail::NotAllied);
    CHECK(can_recruit(true, true, true, 0, 1) == RecruitFail::AlreadyInPack);
    CHECK(can_recruit(true, true, false, 1, 1) == RecruitFail::PackFull);
    CHECK(can_recruit(true, true, false, 0, 0) == RecruitFail::PackFull);
    CHECK(can_recruit(true, true, false, 0, 1) == RecruitFail::Ok);
    CHECK(can_recruit(true, true, false, 2, 3) == RecruitFail::Ok);
    PackOwners po;
    CHECK(!po.add(10, 0, 3)); // host uses native pack, not guest pack table
    CHECK(!po.add(10, 1, 0)); // brain 0 -> cap 0
    CHECK(po.add(10, 1, 2) && po.owner_of(10) == 1 && po.count_of(1) == 1);
    CHECK(!po.add(10, 2, 2)); // already owned by player 1
    CHECK(po.add(11, 1, 2) && po.count_of(1) == 2);
    CHECK(!po.add(12, 1, 2)); // player 1 at cap 2
    CHECK(po.add(12, 2, 1) && po.count_of(2) == 1);
    CHECK(po.remove(10) && po.owner_of(10) == kNoOwner && po.count_of(1) == 1);
    auto rel = po.release_player(1);
    CHECK(rel.size() == 1 && rel[0] == 11 && po.count_of(1) == 0 && po.count_of(2) == 1);
    po.clear();
    CHECK(po.owners.empty());

    // BUG-1560: cPosseSimulator mNumTransientPosseMembers reconciliation, editor rebind, UI block, save strip
    {
        auto ok = reconcile_temp_count(3, 1, 1);
        CHECK(!ok.drifted && ok.clamped == 1);
        // Corrupted save (mTempCount=2 serialized, +0xE68 reset to 0 on reload -> true_temp=0)
        auto drifted = reconcile_temp_count(2, 2, 0);
        CHECK(drifted.drifted && drifted.clamped == 0);
        // Negative mTempCount or > list_size clamped into [0, list_size]
        auto neg = reconcile_temp_count(1, -1, 0);
        CHECK(neg.drifted && neg.clamped == 0);
        auto over = reconcile_temp_count(1, 3, 2);
        CHECK(over.drifted && over.clamped == 1);
        auto empty = reconcile_temp_count(0, 1, 0);
        CHECK(empty.drifted && empty.clamped == 0);

        CHECK(should_rebind_pack_member(true, true, true, true, false));
        CHECK(!should_rebind_pack_member(false, true, true, true, false)); // fix off
        CHECK(!should_rebind_pack_member(true, false, true, true, false)); // reused object (new serial)
        CHECK(!should_rebind_pack_member(true, true, false, true, false)); // dead
        CHECK(!should_rebind_pack_member(true, true, true, false, false)); // not in pack
        CHECK(!should_rebind_pack_member(true, true, true, true, true));   // pooled (at planet origin)

        CHECK(is_orphan_guest_temp(true, false, false, false, true, 0));   // orphaned guest temp member
        CHECK(!is_orphan_guest_temp(false, false, false, false, true, 0)); // fix off
        CHECK(!is_orphan_guest_temp(true, true, false, false, true, 0));   // still guest-owned
        CHECK(!is_orphan_guest_temp(true, false, true, false, true, 0));   // pending rebind after evolution
        CHECK(!is_orphan_guest_temp(true, false, false, true, true, 0));   // Summon Flock (herd+0x192)
        CHECK(!is_orphan_guest_temp(true, false, false, false, false, 0)); // permanent host member (+0xE68 == 0)
        CHECK(!is_orphan_guest_temp(true, false, false, false, true, 15000)); // native 15s transient ally

        CHECK(should_block_host_posse_card(true, true, true, false, false));
        CHECK(should_block_host_posse_card(true, true, false, true, false));
        CHECK(should_block_host_posse_card(true, true, false, false, true));
        CHECK(!should_block_host_posse_card(false, true, true, false, true));  // fix off
        CHECK(!should_block_host_posse_card(true, false, true, false, true));  // guest UI allowed
        CHECK(!should_block_host_posse_card(true, true, false, false, false)); // normal host pack member allowed

        CHECK(should_strip_pack_on_save(true, true, true, true));
        CHECK(!should_strip_pack_on_save(false, true, true, true));
        CHECK(!should_strip_pack_on_save(true, false, true, true));
        CHECK(!should_strip_pack_on_save(true, true, false, true));
        CHECK(!should_strip_pack_on_save(true, true, true, false));
    }

    // BUG-1624: guest social arc half-span per bar, engaged proxy anim suppression, and kind names
    {
        // Half of delta per bar so bar 0 (0.25) + bar 1 (0.25) = 0.50 at 50% progress, and 0.50 + 0.50 = 1.00 at win
        CHECK(std::fabs(meter_bar_delta(true, 0.0f, 0.5f) - 0.25f) < 1e-5f);
        CHECK(std::fabs(meter_bar_delta(true, 0.5f, 1.0f) - 0.25f) < 1e-5f);
        CHECK(std::fabs(meter_bar_delta(false, 0.0f, 0.5f) - 0.50f) < 1e-5f); // fix off = legacy full delta
        CHECK(meter_bar_delta(true, 0.5f, 0.5f) == 0.0f);
        CHECK(meter_bar_delta(true, 0.5f, 0.4f) == 0.0f);
        CHECK(std::fabs(meter_bar_delta(true, 0.0f, 1.5f) - 0.50f) < 1e-5f); // clamped to 1.0

        // Proxy anim suppression only for guest's actively engaged target within TTL
        CHECK(should_suppress_proxy_anim(true, true, 42, 42, 100.0, 95.0, 98.0));
        CHECK(!should_suppress_proxy_anim(false, true, 42, 42, 100.0, 95.0, 98.0)); // fix off
        CHECK(!should_suppress_proxy_anim(true, false, 42, 42, 100.0, 95.0, 98.0)); // host
        CHECK(!should_suppress_proxy_anim(true, true, 42, 43, 100.0, 95.0, 98.0));  // other proxy
        CHECK(!should_suppress_proxy_anim(true, true, -1, 42, 100.0, 95.0, 98.0));  // not engaged
        CHECK(!should_suppress_proxy_anim(true, true, 42, 42, 200.0, 100.0, 100.0)); // expired

        CHECK(std::string(social_kind_name(1)) == "Sing");
        CHECK(std::string(social_kind_name(2)) == "Dance");
        CHECK(std::string(social_kind_name(3)) == "Charm");
        CHECK(std::string(social_kind_name(4)) == "Pose");
        CHECK(std::string(social_kind_name(0)).empty());
    }
    // BUG-1841 / BUG-1845: pending social meter target NPC and Together cross-species host-family recruit guard
    {
        struct FakeTask {
            int op;
            int npc;
        };
        std::vector<FakeTask> q;
        CHECK(meter_effective_npc(-1, q) == -1);
        CHECK(meter_effective_npc(7, q) == 7);
        q.push_back({3, 7});
        CHECK(meter_effective_npc(7, q) == -1); // queued close frees meter for immediate reopen
        q.push_back({0, 9});
        CHECK(meter_effective_npc(7, q) == 9);  // queued open after close targets new NPC
        q.push_back({1, 9});
        CHECK(meter_effective_npc(7, q) == 9);  // bar update keeps target NPC
        q.push_back({3, 9});
        CHECK(meter_effective_npc(7, q) == -1); // subsequent close clears target NPC

        // Same-species Guest in Together mode can recruit Host family and allied wild species
        CHECK(together_guest_can_recruit_target(true, true, true, true, 6));
        CHECK(together_guest_can_recruit_target(true, false, false, false, 6));
        CHECK(!together_guest_can_recruit_target(true, false, false, false, 3));
        // BUG-2025: Different-species (Own Species) Guest in Together mode can recruit non-player adult nestmates
        // from the shared home nest, while babies and player avatars/puppets remain blocked.
        CHECK(together_guest_can_recruit_target(false, true, true, false, 6, true, false));
        CHECK(together_guest_can_recruit_target(false, true, false, false, 0, true, false));
        CHECK(together_guest_can_recruit_target(false, false, true, false, 3, true, false));
        CHECK(!together_guest_can_recruit_target(false, true, true, false, 6, false, false)); // baby blocked
        CHECK(!together_guest_can_recruit_target(false, true, true, false, 6, true, true));   // player avatar/puppet blocked
        // Different-species Guest can still recruit own kin and wild allied species
        CHECK(together_guest_can_recruit_target(false, false, false, true, 3));
        CHECK(together_guest_can_recruit_target(false, false, false, false, 6));
        CHECK(!together_guest_can_recruit_target(false, false, false, false, 3));

        // BUG-1859 (P0-3): meter_has_pending_open tracks uncancelled op 0 for target NPC
        std::vector<FakeTask> q2;
        CHECK(!meter_has_pending_open(q2, 7));
        q2.push_back({0, 7});
        CHECK(meter_has_pending_open(q2, 7) && !meter_has_pending_open(q2, 9));
        q2.push_back({3, 7});
        CHECK(!meter_has_pending_open(q2, 7));
        q2.push_back({0, 7});
        q2.push_back({1, 7});
        CHECK(meter_has_pending_open(q2, 7));

        // BUG-1859 (P2-7): social_rounds_needed matches 0x00DA44EC..0x00DA4539 (adult alpha +1, baby -1 clamped >= 1)
        CHECK(social_rounds_needed(1, true, false) == 1);
        CHECK(social_rounds_needed(1, true, true) == 2);
        CHECK(social_rounds_needed(3, true, false) == 3);
        CHECK(social_rounds_needed(3, true, true) == 4);
        CHECK(social_rounds_needed(1, false, false) == 1); // baby clamped >= 1
        CHECK(social_rounds_needed(3, false, false) == 2); // baby reduces by 1
        CHECK(social_rounds_needed(3, false, true) == 2);  // baby skips +1 alpha bonus and reduces by 1
        CHECK(social_rounds_needed(9, true, true) == 7);   // base clamped to 6, then +1 adult alpha

        // BUG-1859 (P0-2) / BUG-1984: unblock_guest_social_status overrides status 5 -> 0 on live sociable/engaged proxies only,
        // and greys out during inter-round dead windows (prompt_received && !prompt_open).
        CHECK(unblock_guest_social_status(5, true, true, false, false, 12, false, 12, 1, false));
        CHECK(unblock_guest_social_status(5, true, true, false, false, 12, false, 12, 0, true, true));   // prompt open
        CHECK(!unblock_guest_social_status(5, true, true, false, false, 12, false, 12, 1, true, false)); // answered, waiting next prompt
        CHECK(!unblock_guest_social_status(5, true, true, false, false, 12, false, 12, 0, false));       // unsociable & no prompt
        CHECK(unblock_guest_social_status(5, true, true, false, false, 12, false, -1, 1, false));        // fresh sociable target
        CHECK(!unblock_guest_social_status(5, true, true, false, false, 12, false, -1, 0, false));       // fresh unsociable target
        CHECK(!unblock_guest_social_status(5, true, true, false, false, 12, false, 99, 1, false));       // different engaged proxy
        CHECK(!unblock_guest_social_status(5, true, true, false, false, 12, true, 12, 1, true));         // dead proxy
        CHECK(!unblock_guest_social_status(1, true, true, false, false, 12, false, 12, 1, true));        // hostile status 1 stays blocked
        CHECK(!unblock_guest_social_status(5, false, true, false, false, 12, false, 12, 1, true));       // host untouched
        CHECK(!unblock_guest_social_status(5, true, true, true, false, 12, false, 12, 1, true));         // host away
        CHECK(!unblock_guest_social_status(5, true, true, false, true, 12, false, 12, 1, true));         // downed

        // BUG-1984 / BUG-1990: rapid re-engagement on same NPC ignores stale packets from superseded attempt
        // across K_RESULT, K_PROMPT, K_PROGRESS, K_ACT, and K_CANCEL while keeping seq == 0 legacy compat.
        CHECK(result_matches_engage_seq(true, false, 5, 5));
        CHECK(!result_matches_engage_seq(true, false, 4, 5));
        CHECK(result_matches_engage_seq(true, false, 0, 5));  // legacy host without seq
        CHECK(result_matches_engage_seq(true, true, 4, 5));   // positive wins always apply
        CHECK(result_matches_engage_seq(false, false, 4, 5)); // other player's result untouched
        CHECK(prompt_matches_engage_seq(5, 5));
        CHECK(!prompt_matches_engage_seq(4, 5));
        CHECK(prompt_matches_engage_seq(0, 5));
        CHECK(progress_matches_engage_seq(5, 5));
        CHECK(!progress_matches_engage_seq(4, 5));
        CHECK(progress_matches_engage_seq(0, 5));
        CHECK(act_matches_game_seq(5, 5));
        CHECK(!act_matches_game_seq(4, 5));
        CHECK(act_matches_game_seq(0, 5));
        CHECK(cancel_matches_game_seq(5, 5));
        CHECK(!cancel_matches_game_seq(4, 5));
        CHECK(cancel_matches_game_seq(0, 5));

        // BUG-1859 (P1-6): block world target re-click auto-Sing during Dance/Charm/Pose, allow HUD bar & keys
        CHECK(block_reclick_sing(false, true, true, 2, 1));   // world re-click Sing during Dance prompt -> block
        CHECK(block_reclick_sing(false, true, true, 3, 1));   // world re-click Sing during Charm prompt -> block
        CHECK(block_reclick_sing(false, true, true, 4, 1));   // world re-click Sing during Pose prompt -> block
        CHECK(!block_reclick_sing(true, true, true, 2, 1));   // explicit HUD bar click / key 1 -> allow
        CHECK(!block_reclick_sing(false, true, true, 1, 1));  // Sing prompt -> allow
        CHECK(!block_reclick_sing(false, true, true, 2, 2));  // Dance ability -> allow
        CHECK(!block_reclick_sing(false, false, true, 2, 1)); // different target -> allow
        CHECK(!block_reclick_sing(false, true, false, 2, 1)); // no prompt received -> allow

        // BUG-1861: keep_idle_guest_packmate keeps live Guest packmates in g_hreg even when AI suspended > 2 s
        CHECK(keep_idle_guest_packmate(true, true, true, false, true, false));
        CHECK(!keep_idle_guest_packmate(false, true, true, false, true, false)); // fix off
        CHECK(!keep_idle_guest_packmate(true, false, true, false, true, false)); // not Creature stage
        CHECK(!keep_idle_guest_packmate(true, true, false, false, true, false)); // unloaded/reused
        CHECK(!keep_idle_guest_packmate(true, true, true, true, true, false));   // dead
        CHECK(!keep_idle_guest_packmate(true, true, true, false, false, false)); // not guest-owned
        CHECK(!keep_idle_guest_packmate(true, true, true, false, true, true));   // pooled at origin
    }
    // BUG-1712 (CRE-28, CRE-30): Alpha social meter proportional scaling & K_RESULT DNA finite bounds
    {
        uint8_t d = 0, n = 0;
        encode_progress_bytes(25.5f, 35.0f, false, d, n);
        CHECK(n == 255 && d > 0 && d < 255); // ~73% (186/255), NOT 255/255!
        encode_progress_bytes(35.0f, 35.0f, true, d, n);
        CHECK(n == 255 && d == 255);
        encode_progress_bytes(10.0f, 10.0f, false, d, n);
        CHECK(n == 100 && d == 99); // never shows full before win
        CHECK(sane_result_dna(0.f) && sane_result_dna(25.f));
        CHECK(!sane_result_dna(-1.f) && !sane_result_dna(10000.f) && !sane_result_dna(NAN) && !sane_result_dna(INFINITY));
    }
    // BUG-1713 (CRE-11): NPC spawn/state/damage wire validation and MSG_NPC_RESYNC rate limit
    {
        using namespace npc_logic;
        CHECK(sane_npc_spawn(1.f, 2.f, 3.f, 0.f, 0.f, 0.f, 1.f, 1.f, 10.f, 10.f));
        CHECK(!sane_npc_spawn(NAN, 2.f, 3.f, 0.f, 0.f, 0.f, 1.f, 1.f, 10.f, 10.f));
        CHECK(!sane_npc_spawn(1.f, 2.f, 3.f, 0.f, 0.f, 0.f, INFINITY, 1.f, 10.f, 10.f));
        CHECK(!sane_npc_spawn(1.f, 2.f, 3.f, 0.f, 0.f, 0.f, 1.f, -1.f, 10.f, 10.f));
        CHECK(!sane_npc_spawn(1.f, 2.f, 3.f, 0.f, 0.f, 0.f, 1.f, 1.f, NAN, 10.f));
        CHECK(sane_npc_state(1.f, 2.f, 3.f, 0.f, 0.f, 0.f, 1.f, 5.f));
        CHECK(!sane_npc_state(1e6f, 0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 5.f));
        CHECK(!sane_npc_state(0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 1.f, -1.f));
        CHECK(sane_wire_damage(10.f, kMaxPvpHitDmg));
        CHECK(!sane_wire_damage(0.f, kMaxPvpHitDmg));
        CHECK(!sane_wire_damage(-5.f, kMaxPvpHitDmg));
        CHECK(!sane_wire_damage(NAN, kMaxPvpHitDmg));
        CHECK(!sane_wire_damage(10000.f, kMaxPvpHitDmg));
        CHECK(resync_rate_ok(10.0, 0.0));
        CHECK(!resync_rate_ok(10.2, 10.0));
        CHECK(resync_rate_ok(10.6, 10.0));
    }
    // GD-25 (BUG-1808) + BUG-2076: packmate party_difficulty scaling symmetry (outgoing player_hits_npc & incoming npc_hits_player)
    {
        const int pct4p = party::percent(party::kAuto, 4); // 200%
        CHECK(pct4p == 200);
        // Packmate outgoing hit on wild NPC divides by 2.0 (30 -> 15)
        CHECK(std::fabs(party::scale(30.f, party::Side::Npc, party::Side::Player, pct4p) - 15.f) < 1e-4f);
        // Wild NPC incoming hit on packmate multiplies by 2.0 (20 -> 40)
        CHECK(std::fabs(party::scale(20.f, party::Side::Player, party::Side::Npc, pct4p) - 40.f) < 1e-4f);
        // 2-player auto (135%) scales up; explicit 100% leaves damage unchanged
        CHECK(party::percent(party::kAuto, 2) == 135);
        CHECK(std::fabs(party::scale(20.f, party::Side::Player, party::Side::Npc, party::percent(party::kAuto, 2)) - 27.f) < 1e-4f);
        CHECK(std::fabs(party::scale(20.f, party::Side::Player, party::Side::Npc, party::percent(party::k100, 2)) - 20.f) < 1e-4f);
    }
}

// BUG-1874: nearest nest herd selection (prefers closest nest, tie-breaks by enabled +0x218 within 15 m)
static void test_nest_herd_pick()
{
    printf("nearest nest herd selection (BUG-1874)\n");
    using namespace npc_logic;
    CHECK(pick_best_nest_herd_index(nullptr, 0, {0, 0, 0}) == -1);
    const NestHerdCand c1[] = {
        {{135.f, 0.f, 0.f}, false}, // distant disabled nest (legacy bug dumped proxies here)
        {{8.f, 0.f, 0.f}, true},    // nearby enabled nest
    };
    CHECK(pick_best_nest_herd_index(c1, 2, {0.f, 0.f, 0.f}) == 1);
    const NestHerdCand c2[] = {
        {{140.f, 0.f, 0.f}, true},  // distant enabled nest (e.g. Host's nest in Tribe Rivals)
        {{12.f, 0.f, 0.f}, false},  // nearby nest momentarily disabled before relevance pass
    };
    CHECK(pick_best_nest_herd_index(c2, 2, {0.f, 0.f, 0.f}) == 1);
    const NestHerdCand c3[] = {
        {{10.f, 0.f, 0.f}, false},  // slightly closer disabled nest
        {{18.f, 0.f, 0.f}, true},   // within 15 m tie window and enabled
    };
    CHECK(pick_best_nest_herd_index(c3, 2, {0.f, 0.f, 0.f}) == 1);
    const NestHerdCand c4[] = {
        {{NAN, 0.f, 0.f}, true},
        {{30.f, 0.f, 0.f}, true},
        {{20.f, 0.f, 0.f}, true},
    };
    CHECK(pick_best_nest_herd_index(c4, 3, {0.f, 0.f, 0.f}) == 2);
}

// BUG-1884 (Pandize BUG-9145): editor depth cube 0.05-unit screen axis and vertical facing-camera fallback
static void test_editor_depth_drag_axis()
{
    printf("editor depth drag axis & facing-camera vertical fallback (BUG-1884)\n");
    using namespace editor_depth;
    // Normal projected axis across screen: 16 px for 0.05 world step to the right -> 320 px/unit
    DragAxis a = compute_drag_axis(400.f, 300.f, 416.f, 300.f, true, 300.f);
    CHECK(!a.fallback && std::fabs(a.dx_px - 16.f) < 1e-4f && std::fabs(a.dy_px) < 1e-4f &&
          std::fabs(a.world_step - 0.05f) < 1e-5f);
    CHECK(std::fabs(drag_delta(32.f, 0.f, a.dx_px, a.dy_px, a.world_step) - 0.10f) < 1e-4f);
    CHECK(std::fabs(drag_delta(-16.f, 0.f, a.dx_px, a.dy_px, a.world_step) + 0.05f) < 1e-4f);
    // Diagonal step (length 10 px >= 3 px)
    a = compute_drag_axis(400.f, 300.f, 394.f, 308.f, true, 300.f);
    CHECK(!a.fallback && std::fabs(drag_delta(-6.f, 8.f, a.dx_px, a.dy_px, a.world_step) - 0.05f) < 1e-4f);
    // Exactly at threshold (length 3.0 px, denom == 9.0f) stays on projected axis
    a = compute_drag_axis(0.f, 0.f, 3.f, 0.f, true, 300.f);
    CHECK(!a.fallback && std::fabs(drag_delta(3.f, 0.f, a.dx_px, a.dy_px, a.world_step) - 0.05f) < 1e-4f);
    // Facing camera: projected step < 3 px (denom < 9.0f) -> vertical fallback scaled by cube_ppu (up = out, down = in)
    a = compute_drag_axis(400.f, 300.f, 401.f, 300.f, true, 280.f);
    CHECK(a.fallback && std::fabs(a.dx_px) < 1e-4f && std::fabs(a.dy_px + 280.f) < 1e-4f);
    CHECK(std::fabs(drag_delta(0.f, -28.f, a.dx_px, a.dy_px, a.world_step) - 0.10f) < 1e-4f);  // drag up -> out (+)
    CHECK(std::fabs(drag_delta(0.f, 28.f, a.dx_px, a.dy_px, a.world_step) + 0.10f) < 1e-4f);   // drag down -> in (-)
    CHECK(std::fabs(drag_delta(50.f, 0.f, a.dx_px, a.dy_px, a.world_step)) < 1e-4f);           // horizontal ignored
    // Just below threshold (2.0, 2.0 -> denom = 8.0 < 9.0) also triggers fallback
    a = compute_drag_axis(100.f, 100.f, 102.f, 102.f, true, 200.f);
    CHECK(a.fallback && std::fabs(drag_delta(0.f, -20.f, a.dx_px, a.dy_px, a.world_step) - 0.10f) < 1e-4f);
    // Step end behind camera (b_ok == false or NaN) -> vertical fallback, never 0
    a = compute_drag_axis(400.f, 300.f, NAN, NAN, true, 0.f);
    CHECK(a.fallback && std::fabs(drag_delta(0.f, -30.f, a.dx_px, a.dy_px, a.world_step) - 0.10f) < 1e-4f);
    a = compute_drag_axis(400.f, 300.f, 420.f, 300.f, false, 250.f);
    CHECK(a.fallback && std::fabs(drag_delta(0.f, -25.f, a.dx_px, a.dy_px, a.world_step) - 0.10f) < 1e-4f);
}

int main(int argc, char** argv)
{
    g_nofix = argc > 1 && std::string(argv[1]) == "--nofix";
    test_share_wait();
    test_social_logic();
    test_busy_gate();
    test_stage_epoch();
    test_own_height();
    test_world_name();
    test_savestrip_rule();
    test_drive();
    test_pull_per_second();
    test_away_pack_retirement();
    test_npc_removals();
    test_stray_pending_save();
    test_deferred_pack_add();
    test_proxy_spawn_pass();
    test_field_dispatch();
    test_hand_changes();
    test_field_original();
    test_field_mirror();
    test_destroy_pump();
    test_ids();
    test_hits();
    test_ledger();
    test_fields_wire();
    test_realign_rule();
    test_lifecycle();
    test_fingerprint();
    test_host_puppet_damage();
    test_ga_mirror_fx();
    test_migration_sender();
    test_call_guard();
    test_off_main();
    test_proxy_rules();
    test_max_hp_null_species();
    test_share_fresh();
    test_walk_gait();
    test_standing_replace();
    test_nest_herd_pick();
    test_editor_depth_drag_axis();
    // BUG-1821: pack_spares_partners must never clear mpTarget when a creature targets its own owner/pack owner
    CHECK(!npc_rules::should_clear_partner_target(1, 0, 1, false, false)); // Guest 1 family targeting Guest 1 puppet -> keep
    CHECK(!npc_rules::should_clear_partner_target(0, 1, 1, false, false)); // Guest 1 packmate targeting Guest 1 puppet -> keep
    CHECK(!npc_rules::should_clear_partner_target(1, 1, 1, false, true));  // Own owner even if sneaking -> keep
    CHECK(npc_rules::should_clear_partner_target(0, 0, 1, false, false));  // Host creature targeting non-war Guest 1 -> clear
    CHECK(!npc_rules::should_clear_partner_target(0, 0, 1, true, false));  // Host creature targeting war Guest 1 -> keep
    CHECK(npc_rules::should_clear_partner_target(0, 0, 1, true, true));    // Host creature targeting sneaking war Guest 1 -> clear
    CHECK(!npc_rules::should_clear_partner_target(0, 0, 255, false, false));
    // BUG-1823: deferred away_locals generation gate cancels stale callbacks on Host return or stage exit
    CHECK(npc_rules::away_locals_generation_valid(3, 3, true, true, true));
    CHECK(!npc_rules::away_locals_generation_valid(0, 0, true, true, true));
    CHECK(!npc_rules::away_locals_generation_valid(3, 4, true, true, true));   // Host returned & bumped gen
    CHECK(!npc_rules::away_locals_generation_valid(3, 3, false, true, true));  // Host no longer away
    CHECK(!npc_rules::away_locals_generation_valid(3, 3, true, false, true));  // No longer guest
    CHECK(!npc_rules::away_locals_generation_valid(3, 3, true, true, false));  // Left Creature stage
    // BUG-2022: wild cocoon/hidden state detection, Host damage rejection, and Guest proxy hide predicate
    CHECK(!npc_logic::is_wild_cocooned(false, 1, 0u));
    CHECK(npc_logic::is_wild_cocooned(false, 0, 0u));
    CHECK(npc_logic::is_wild_cocooned(false, 1, 0x800u));
    CHECK(!npc_logic::is_wild_cocooned(true, 0, 0x800u)); // dead creature is dead, not cocooned
    CHECK(npc_logic::allow_damage_to_npc(false, 1, 0u));
    CHECK(!npc_logic::allow_damage_to_npc(false, 0, 0u));
    CHECK(!npc_logic::allow_damage_to_npc(false, 1, 0x800u));
    CHECK(npc_logic::proxy_should_hide_cocoon(false, npc_logic::kNpcFlagCocoon));
    CHECK(!npc_logic::proxy_should_hide_cocoon(false, 0u));
    CHECK(!npc_logic::proxy_should_hide_cocoon(true, npc_logic::kNpcFlagCocoon));
    CHECK(!npc_logic::proxy_should_hide_cocoon(false, uint8_t(npc_logic::kNpcFlagCocoon | 1u))); // NF_DEAD clears cocoon hide
    // BUG-2024: away-play packmate death detection, puppet hiccup grace window, and walk-pull / teleport tether thresholds
    CHECK(!npc_logic::away_packmate_confirmed_dead(false, true, 0.f));  // distance-culled (!listed) must never dismiss
    CHECK(!npc_logic::away_packmate_confirmed_dead(true, false, 10.f)); // alive and listed
    CHECK(npc_logic::away_packmate_confirmed_dead(true, true, 10.f));   // explicitly dead while listed
    CHECK(npc_logic::away_packmate_confirmed_dead(true, false, 0.f));   // zero HP while listed
    CHECK(npc_logic::away_packmate_confirmed_dead(true, false, std::numeric_limits<float>::quiet_NaN()));
    CHECK(!npc_logic::pack_should_freeze_missing_owner(10.5, 9.0)); // 1.5 s hiccup stays within 2.0 s grace
    CHECK(npc_logic::pack_should_freeze_missing_owner(11.0, 9.0));  // >= 2.0 s triggers freeze
    CHECK(npc_logic::pack_should_freeze_missing_owner(10.0, 0.0));  // never seen live -> freeze
    CHECK(npc_logic::pack_tether_action(15.f) == npc_logic::PackTether::None);
    CHECK(npc_logic::pack_tether_action(30.f) == npc_logic::PackTether::None);
    CHECK(npc_logic::pack_tether_action(30.5f) == npc_logic::PackTether::WalkPull);
    CHECK(npc_logic::pack_tether_action(90.f) == npc_logic::PackTether::WalkPull);
    CHECK(npc_logic::pack_tether_action(91.f) == npc_logic::PackTether::Teleport);
    CHECK(npc_logic::pack_tether_action(-5.f) == npc_logic::PackTether::None);
    // P1-18: Cone-splash null attacker recovery (type == 2 -> substitute hit_attacker unless self)
    {
        int a = 1, b = 2, c = 3;
        CHECK(npc_logic::should_substitute_hit_attacker(nullptr, 2, &a, &b));
        CHECK(!npc_logic::should_substitute_hit_attacker(&c, 2, &a, &b));       // explicit attacker kept
        CHECK(!npc_logic::should_substitute_hit_attacker(nullptr, 6, &a, &b));  // thrown rock uses throw_hit
        CHECK(!npc_logic::should_substitute_hit_attacker(nullptr, 7, &a, &b));  // poison DoT not type 2
        CHECK(!npc_logic::should_substitute_hit_attacker(nullptr, 2, nullptr, &b));
        CHECK(!npc_logic::should_substitute_hit_attacker(nullptr, 2, &b, &b));  // never self-attribute
    }
    // P1-19: Spit / Poison DoT (damageType == 7) exempt from melee sneak/distance/unspawned-melee checks
    {
        CHECK(npc_logic::should_apply_melee_distance_checks(false, 2));
        CHECK(!npc_logic::should_apply_melee_distance_checks(true, 2));
        CHECK(!npc_logic::should_apply_melee_distance_checks(false, npc_logic::kDamageTypePoisonDot));
        CHECK(!npc_logic::should_apply_melee_distance_checks(true, npc_logic::kDamageTypePoisonDot));
    }
    // P1-20: Roar / Siren avatar-only flag (0x200, not 0x100 pack) and Together/Rivals exclusion rules
    {
        CHECK(player_rules::roar_skip_by_avatar_flag(0x200u));
        CHECK(player_rules::roar_skip_by_avatar_flag(0x300u));
        CHECK(!player_rules::roar_skip_by_avatar_flag(0x100u)); // packmate bit alone is NOT avatar
        CHECK(!player_rules::roar_skip_by_avatar_flag(0x000u));

        // Together mode: skip avatar and Together pack/home, allow wild NPCs
        CHECK(player_rules::roar_should_skip_target(false, 0, 255, true, false, false));
        CHECK(player_rules::roar_should_skip_target(false, 0, 255, false, true, false));
        CHECK(!player_rules::roar_should_skip_target(false, 0, 255, false, false, false));

        // Creature Rivals: skip own pack/family and non-War rival pack/family, ALLOW War rival pack/family & wild NPCs
        CHECK(player_rules::roar_should_skip_target(true, 0, 0, false, false, true));   // own pack/family
        CHECK(player_rules::roar_should_skip_target(true, 0, 1, false, false, false));  // Neutral/Allied rival
        CHECK(!player_rules::roar_should_skip_target(true, 0, 1, false, false, true));  // War rival pack/family affected
        CHECK(!player_rules::roar_should_skip_target(true, 0, 255, false, false, false)); // wild NPC affected

        // VA-P1-29: Same-species skip must NOT spare War rival family/packmates in Creature Rivals
        CHECK(!player_rules::roar_skip_by_same_species(true, 1, true, 0xABCDu, 0xABCDu));
        CHECK(player_rules::roar_skip_by_same_species(true, 1, false, 0xABCDu, 0xABCDu));
        CHECK(player_rules::roar_skip_by_same_species(false, 255, false, 0xABCDu, 0xABCDu));
        CHECK(!player_rules::roar_skip_by_same_species(false, 255, false, 0xABCDu, 0x1234u));
    }
    // VA-P1-28 & VA-P2-08: Rivals friendly override & CreatureStage_CreatureObjContact validation
    {
        CHECK(player_rules::rivals_friendly_override(1, 1, false));
        CHECK(player_rules::rivals_friendly_override(1, 0, true));
        CHECK(!player_rules::rivals_friendly_override(1, 0, false));

        constexpr uint32_t kFruit = 0x02C9CC91u, kOrn = 0x03A2511Eu, kRock = 0x02A8FB3Fu;
        CHECK(player_rules::is_valid_throw_contact(kFruit, 0u, false, 6.f, 0.f, 0.f, 1.f, 0.f, 0.f));
        CHECK(player_rules::is_valid_throw_contact(kOrn, 2u, false, 6.f, 0.f, 0.f, 1.f, 0.f, 0.f));
        CHECK(!player_rules::is_valid_throw_contact(kOrn, 6u, false, 6.f, 0.f, 0.f, 1.f, 0.f, 0.f)); // stick excluded
        CHECK(!player_rules::is_valid_throw_contact(kRock, 0u, false, 6.f, 0.f, 0.f, 1.f, 0.f, 0.f)); // rock not stim
        CHECK(!player_rules::is_valid_throw_contact(kFruit, 0u, true, 6.f, 0.f, 0.f, 1.f, 0.f, 0.f)); // dead victim
        CHECK(!player_rules::is_valid_throw_contact(kFruit, 0u, false, 4.f, 0.f, 0.f, 1.f, 0.f, 0.f)); // vel^2 <= 25
        CHECK(!player_rules::is_valid_throw_contact(kFruit, 0u, false, 6.f, 0.f, 0.f, -1.f, 0.f, 0.f)); // dot <= 0
    }
    // VA-P0-03, VA-P1-17, pass2 #25: savestrip filter, user posse dismiss, and GA party difficulty
    {
        CHECK(npc_logic::should_savestrip_creature(true, false, true, false, false, false, false, false));
        CHECK(npc_logic::should_savestrip_creature(true, false, false, true, false, false, false, false));
        CHECK(!npc_logic::should_savestrip_creature(true, false, false, false, false, false, false, false));
        CHECK(npc_logic::should_savestrip_creature(false, true, false, false, true, false, false, false));
        CHECK(npc_logic::should_savestrip_creature(false, true, false, false, false, true, false, false));
        CHECK(npc_logic::should_savestrip_creature(false, true, false, false, false, false, true, false));
        CHECK(npc_logic::should_savestrip_creature(false, true, false, false, false, false, false, true));
        CHECK(!npc_logic::should_savestrip_creature(false, true, false, false, false, false, false, false));

        CHECK(npc_logic::is_user_posse_dismiss(1u, 0u));
        CHECK(!npc_logic::is_user_posse_dismiss(0u, 1u)); // RemoveOwner
        CHECK(!npc_logic::is_user_posse_dismiss(0u, 0u));

        CHECK(npc_logic::ga_npc_damage_percent(true, true, 4, 4) == 100);  // Space Rivals suppressed
        CHECK(npc_logic::ga_npc_damage_percent(false, true, 4, 1) == 100); // solo captain in GA suppressed
        CHECK(npc_logic::ga_npc_damage_percent(false, false, 3, 4) == 100); // party_tuning off
        CHECK(npc_logic::ga_npc_damage_percent(false, true, 4, 2) == 125); // 2p auto
        CHECK(npc_logic::ga_npc_damage_percent(false, true, 4, 3) == 150); // 3p auto
        CHECK(npc_logic::ga_npc_damage_percent(false, true, 4, 4) == 175); // 4p auto
        CHECK(npc_logic::ga_npc_damage_percent(false, true, 3, 2) == 200); // fixed 200%
    }
    // pass2 P0 #1 & #13 (nest.h): avatar-hatching egg filter, live/eatable states, crack sync & attacker-scoped protection
    {
        CHECK(nest::is_avatar_hatching_egg(true, 6));
        CHECK(nest::is_avatar_hatching_egg(false, 5));
        CHECK(!nest::is_avatar_hatching_egg(false, 6));
        CHECK(!nest::is_avatar_hatching_egg(false, 0));

        CHECK(nest::is_live_eatable_egg_state(0));
        CHECK(nest::is_live_eatable_egg_state(1));
        CHECK(nest::is_live_eatable_egg_state(2));
        CHECK(nest::is_live_eatable_egg_state(6));
        CHECK(!nest::is_live_eatable_egg_state(3)); // hatched
        CHECK(!nest::is_live_eatable_egg_state(4)); // eaten
        CHECK(!nest::is_live_eatable_egg_state(5)); // avatar hatching rejected!

        CHECK(nest::is_egg_crack_or_eat_state(1));
        CHECK(nest::is_egg_crack_or_eat_state(2));
        CHECK(nest::is_egg_crack_or_eat_state(4));
        CHECK(!nest::is_egg_crack_or_eat_state(0));
        CHECK(!nest::is_egg_crack_or_eat_state(3));
        CHECK(!nest::is_egg_crack_or_eat_state(5));
        CHECK(!nest::is_egg_crack_or_eat_state(6));

        CHECK(nest::is_syncable_egg_state_change(6, 1));
        CHECK(nest::is_syncable_egg_state_change(1, 2));
        CHECK(nest::is_syncable_egg_state_change(2, 4));
        CHECK(!nest::is_syncable_egg_state_change(1, 1));
        CHECK(!nest::is_syncable_egg_state_change(0, 6));

        CHECK(nest::should_protect_egg_from_attacker(true, true));
        CHECK(!nest::should_protect_egg_from_attacker(false, true)); // wild NPC allowed to raid egg
        CHECK(!nest::should_protect_egg_from_attacker(true, false));
    }
    // Pass 3 (CC-01, CC-08, CC-11, CC-14, CC-17, CC-21, CC-23)
    {
        // CC-01: Host PosseOnTick strips ONLY dead Guest/Rival packmates and dead Summon Flocks
        CHECK(npc_logic::should_strip_on_host_posse_tick(true, true));
        CHECK(!npc_logic::should_strip_on_host_posse_tick(true, false));  // alive Guest packmate stays visible for Posse BT
        CHECK(!npc_logic::should_strip_on_host_posse_tick(false, true));  // Host's own packmate untouched
        CHECK(!npc_logic::should_strip_on_host_posse_tick(false, false));

        // CC-08: AllyInNeed owner resolved strictly from stimulus attacker ebp
        CHECK(npc_logic::ally_in_need_owner(false, false, 255u, false, 255u) == 255u); // null attacker
        CHECK(npc_logic::ally_in_need_owner(true, false, 255u, true, 255u) == 0u);     // Host avatar
        CHECK(npc_logic::ally_in_need_owner(true, true, 2u, true, 255u) == 2u);        // Guest 2 puppet (even with 0x200)
        CHECK(npc_logic::ally_in_need_owner(true, false, 255u, false, 3u) == 3u);      // Guest 3 packmate
        CHECK(npc_logic::ally_in_need_owner(true, false, 255u, false, 255u) == 255u);  // wild attacker

        // CC-11: kill DNA credit requires HP damage type, alive lethal target, and effective avatar attacker
        CHECK(npc_logic::should_push_kill_credit(true, false, 10.f, 15.f, true));
        CHECK(!npc_logic::should_push_kill_credit(false, false, 10.f, 15.f, true));  // stun type 3 rejected
        CHECK(!npc_logic::should_push_kill_credit(true, true, 10.f, 15.f, true));    // already dead
        CHECK(!npc_logic::should_push_kill_credit(true, false, 20.f, 15.f, true));   // non-lethal
        CHECK(!npc_logic::should_push_kill_credit(true, false, 10.f, 15.f, false));  // null attacker

        // CC-14: relayed migration drops Host a_GoalComplete DNA only when Guest already sent wire_dna > 0
        CHECK(nest::relayed_migrate_should_drop_dna(true, 0.f));
        CHECK(nest::relayed_migrate_should_drop_dna(true, 25.f));
        CHECK(nest::relayed_migrate_should_drop_dna(false, 25.f));
        CHECK(!nest::relayed_migrate_should_drop_dna(false, 0.f));

        // CC-17: egg damage protection across local avatar, packmates, Guest puppets, AoE, War rivals, and wild NPCs
        CHECK(nest::should_block_egg_damage(true, 0u, false, 0u, false, false));    // own Rivals nest blocked
        CHECK(nest::should_block_egg_damage(true, 0u, false, 1u, false, false));    // Neutral/Allied rival nest blocked
        CHECK(!nest::should_block_egg_damage(true, 0u, false, 1u, false, true));    // War rival nest allowed
        CHECK(nest::should_block_egg_damage(true, 0u, false, 254u, false, true));   // preserved nest (254) ALWAYS blocked
        CHECK(!nest::should_block_egg_damage(true, 255u, false, 0u, false, false)); // wild NPC allowed
        CHECK(nest::should_block_egg_damage(true, 255u, true, 0u, false, false));   // protected null-attacker AoE blocked
        CHECK(!nest::should_block_egg_damage(true, 0u, false, 255u, false, false)); // wild nest egg allowed
        CHECK(nest::should_block_egg_damage(false, 1u, false, 255u, true, false));  // Together family egg blocked for Guest
        CHECK(!nest::should_block_egg_damage(false, 255u, false, 255u, true, false)); // wild NPC raids Together egg
        CHECK(nest::should_block_egg_damage(false, 255u, true, 255u, true, false)); // null-attacker AoE blocked on Together egg

        // CC-21: War PvP cone-splash native-skip detector & preserved nest (254) protection
        CHECK(player_rules::war_cone_splash_native_skipped(0x200u, 0u, 0x100u, false));  // Host avatar -> War Guest packmate
        CHECK(!player_rules::war_cone_splash_native_skipped(0u, 0x200u, 0x100u, false)); // War Guest puppet -> Host packmate (native hits!)
        CHECK(player_rules::war_cone_splash_native_skipped(0u, 0x200u, 0x100u, true));   // same-species War Guest puppet -> Host packmate (native skips!)
        CHECK(player_rules::war_cone_splash_native_skipped(0x100u, 0x100u, 0x200u, false)); // War Guest packmate -> Host avatar (both IsPlayerOwned)
        CHECK(player_rules::rivals_target_protected(0u, 254u, true));
        CHECK(player_rules::rivals_target_protected(254u, 0u, true));
        CHECK(player_rules::rivals_target_protected(0u, 1u, false));
        CHECK(!player_rules::rivals_target_protected(0u, 1u, true));
        CHECK(!player_rules::rivals_target_protected(0u, 255u, false));

        // CC-23: carry receiver auto-release fallback after 0.5 s without K_PUT
        CHECK(!player_rules::carry_auto_release_due(true, false, 10.0, 9.0, 0.5));
        CHECK(!player_rules::carry_auto_release_due(true, true, 9.4, 9.0, 0.5));
        CHECK(player_rules::carry_auto_release_due(true, true, 9.5, 9.0, 0.5));
        CHECK(!player_rules::carry_auto_release_due(false, true, 10.0, 9.0, 0.5));
    }
    // BUG-2210: pending pack rebind and flock entries validate live serial before stance, commands, and lookups
    {
        printf("pending pack rebind live serial (BUG-2210)\n");
        int body_slot = 0, other_slot = 0;
        uint32_t cur_serial = 11;
        bool body_listed = true;
        bool body_dead = false;
        auto listed = [&](void* c) { return (c == &body_slot && body_listed) || c == &other_slot; };
        auto serial_of = [&](void* c) -> uint32_t { return c == &body_slot ? cur_serial : (c == &other_slot ? 22u : 0u); };
        auto is_dead = [&](void* c) { return c == &body_slot && body_dead; };

        social_logic::PackOwners pack_owners;
        std::unordered_map<void*, npc_logic::OwnedPackRef> rebind;
        std::unordered_map<void*, npc_logic::OwnedPackRef> flock;

        auto count_targets = [&](uint8_t owner) {
            int calls = 0;
            npc_logic::for_each_guest_pack_target(
                owner, pack_owners.owners, [&](uint16_t) -> void* { return nullptr; }, rebind, flock, listed,
                serial_of, is_dead, [&](void* c) {
                    CHECK(c == &body_slot || c == &other_slot);
                    calls++;
                });
            return calls;
        };

        // Control: same-serial pending rebind receives stance/command and owner query; wrong owner gets 0.
        rebind[&body_slot] = {11u, 1u};
        CHECK(count_targets(1u) == 1);
        CHECK(count_targets(2u) == 0);
        CHECK(npc_logic::resolve_owned_pack_owner(rebind, &body_slot, listed, serial_of, is_dead,
                                                  social_logic::kNoOwner) == 1u);

        // Control: same-serial flock receives stance/command and owner query; changed-serial flock gets 0.
        rebind.clear();
        flock[&body_slot] = {11u, 1u};
        CHECK(count_targets(1u) == 1);
        CHECK(npc_logic::resolve_owned_pack_owner(flock, &body_slot, listed, serial_of, is_dead,
                                                  social_logic::kNoOwner) == 1u);
        cur_serial = 12u;
        CHECK(count_targets(1u) == 0);
        CHECK(npc_logic::resolve_owned_pack_owner(flock, &body_slot, listed, serial_of, is_dead,
                                                  social_logic::kNoOwner) == social_logic::kNoOwner);

        // Regression (BUG-2210): recycled address with changed serial (11 -> 12) must receive NO stance,
        // NO command, and NO guest owner attribution from pending rebind.
        flock.clear();
        rebind[&body_slot] = {11u, 1u};
        cur_serial = 12u;
        CHECK(count_targets(1u) == 0);
        CHECK(npc_logic::resolve_owned_pack_owner(rebind, &body_slot, listed, serial_of, is_dead,
                                                  social_logic::kNoOwner) == social_logic::kNoOwner);
        CHECK(npc_logic::resolve_owned_pack_owner(rebind, &body_slot, listed, serial_of, is_dead,
                                                  social_logic::kNoOwner, true) == social_logic::kNoOwner);

        // Unlisted or dead creature with original serial is excluded from stance/commands; zero serial never matches.
        cur_serial = 11u;
        body_dead = true;
        CHECK(count_targets(1u) == 0);
        CHECK(npc_logic::resolve_owned_pack_owner(rebind, &body_slot, listed, serial_of, is_dead,
                                                  social_logic::kNoOwner, false) == social_logic::kNoOwner);
        CHECK(npc_logic::resolve_owned_pack_owner(rebind, &body_slot, listed, serial_of, is_dead,
                                                  social_logic::kNoOwner, true) == 1u);
        body_dead = false;
        body_listed = false;
        CHECK(count_targets(1u) == 0);
        body_listed = true;
        rebind[&body_slot] = {0u, 1u};
        cur_serial = 0u;
        CHECK(count_targets(1u) == 0);

        // Rebind completion: changed serial returns StaleMismatch without removing replacement; same serial succeeds.
        rebind[&body_slot] = {11u, 1u};
        auto res_stale = npc_logic::try_rebind_pack_member(rebind, &body_slot, 12u, true, false, true, [&](uint8_t) {
            CHECK(false);
            return false;
        });
        CHECK(res_stale == npc_logic::RebindResult::StaleMismatch && rebind.empty());

        rebind[&body_slot] = {11u, 1u};
        uint8_t bound_owner = 0;
        auto res_ok = npc_logic::try_rebind_pack_member(rebind, &body_slot, 11u, true, false, true, [&](uint8_t ow) {
            bound_owner = ow;
            return pack_owners.add(42u, ow, social_logic::kMaxPackSize);
        });
        CHECK(res_ok == npc_logic::RebindResult::Rebound && bound_owner == 1u && rebind.empty());
        CHECK(pack_owners.owner_of(42u) == 1u);
    }
    // BUG-2237: guest pack leave cleanup detaches ownership synchronously and defers native removal
    {
        printf("deferred guest pack leave cleanup (BUG-2237)\n");
        auto saved_fanout = lifecycle::fanout();
        lifecycle::fanout() = {};

        struct FakeCreature {
            uint32_t serial = 0;
            bool listed = true;
            bool pack_member = true;
            int removed_calls = 0;
            int sneak_clears = 0;
            int sprint_clears = 0;
        };
        static constexpr uint32_t kCreatureNoun = 0x18EB45Eu;
        static FakeCreature c_perm, c_rebind, c_flock, c_new;
        static std::unordered_map<uint16_t, std::pair<FakeCreature*, uint32_t>> hreg;
        static social_logic::PackOwners owners;
        static std::unordered_map<void*, npc_logic::OwnedPackRef> rebind;
        static std::unordered_map<void*, npc_logic::OwnedPackRef> flock;
        static uint8_t stance_mask[8];
        static npc_logic::PackReleaseQueue release_q;
        static bool in_creature = true;
        static uint32_t world_serial = 17;
        static int total_game_calls = 0;

        auto reset_env = [&] {
            c_perm = {101u, true, true, 0, 0, 0};
            c_rebind = {102u, true, true, 0, 0, 0};
            c_flock = {103u, true, true, 0, 0, 0};
            c_new = {201u, true, true, 0, 0, 0};
            hreg.clear();
            hreg[37u] = {&c_perm, 101u};
            hreg[38u] = {&c_new, 201u};
            owners.clear();
            rebind.clear();
            flock.clear();
            for (auto& m : stance_mask)
                m = 0;
            release_q.clear();
            in_creature = true;
            world_serial = 17;
            total_game_calls = 0;
            lifecycle::fanout().game_queue.clear();
            lifecycle::fanout().pending.clear();
        };

        auto drain_fn = []() {
            auto listed = [](void* p) { return p && static_cast<FakeCreature*>(p)->listed; };
            auto serial_of = [](void* p) -> uint32_t { return p ? static_cast<FakeCreature*>(p)->serial : 0u; };
            auto is_dead = [](void*) { return false; };
            release_q.drain(
                in_creature, world_serial,
                [&](void* p, uint32_t ser, uint32_t noun) -> void* {
                    if (!p || noun != kCreatureNoun)
                        return nullptr;
                    auto* fc = static_cast<FakeCreature*>(p);
                    return (fc->listed && fc->serial == ser) ? p : nullptr;
                },
                [&](void* p) -> bool {
                    if (npc_logic::resolve_owned_pack_owner(rebind, p, listed, serial_of, is_dead,
                                                            social_logic::kNoOwner, true) != social_logic::kNoOwner)
                        return true;
                    if (npc_logic::resolve_owned_pack_owner(flock, p, listed, serial_of, is_dead,
                                                            social_logic::kNoOwner, true) != social_logic::kNoOwner)
                        return true;
                    for (const auto& [id, ow] : owners.owners) {
                        (void)ow;
                        auto it = hreg.find(id);
                        if (it != hreg.end() && it->second.first == p && it->second.second == serial_of(p))
                            return true;
                    }
                    return false;
                },
                [&](void* p, bool sprint) {
                    total_game_calls++;
                    auto* fc = static_cast<FakeCreature*>(p);
                    if (sprint)
                        fc->sprint_clears++;
                    else
                        fc->sneak_clears++;
                },
                [&](void* p) { return static_cast<FakeCreature*>(p)->pack_member; },
                [&](void* p) {
                    total_game_calls++;
                    auto* fc = static_cast<FakeCreature*>(p);
                    fc->removed_calls++;
                    fc->pack_member = false;
                });
        };

        auto on_player_leave_fn = [&](uint8_t id) {
            if (id >= 8)
                return;
            release_q.detach_player(
                id, stance_mask[id], world_serial, kCreatureNoun, owners,
                [&](uint16_t npc_id, void*& p, uint32_t& ser, uint32_t& noun) {
                    auto it = hreg.find(npc_id);
                    if (it == hreg.end())
                        return false;
                    p = it->second.first;
                    ser = it->second.second;
                    noun = kCreatureNoun;
                    return true;
                },
                rebind, flock);
        };

        static std::function<void(uint8_t)> s_leave_cb;
        static std::function<void()> s_drain_cb;
        s_leave_cb = on_player_leave_fn;
        s_drain_cb = drain_fn;
        lifecycle::HookReg h_detach("npc.player", lifecycle::kPlayerJoin | lifecycle::kPlayerLeave, -30,
                                    [](const lifecycle::Ctx& c) { s_leave_cb(c.player); }, false);
        lifecycle::HookReg h_game("npc.pack_release", lifecycle::kPlayerJoin | lifecycle::kPlayerLeave, -25,
                                  [](const lifecycle::Ctx&) { s_drain_cb(); }, true);

        // 1. Registered dispatch: non-owner leave produces 0 detachments and 0 game calls.
        reset_env();
        CHECK(owners.add(37u, 2u, 3));
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1u, 1u));
        CHECK(owners.count_of(2u) == 1 && total_game_calls == 0);
        lifecycle::pump_game();
        CHECK(owners.count_of(2u) == 1 && c_perm.removed_calls == 0 && total_game_calls == 0);

        // 2. Registered dispatch: owner leave detaches ownership before pump, makes 0 game calls before pump,
        //    and executes exactly 1 valid removal after pump (repeat pump is a no-op).
        stance_mask[2] = 3u; // sneak + sprint
        rebind[&c_rebind] = {102u, 2u};
        flock[&c_flock] = {103u, 2u};
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2u, 2u));
        CHECK(owners.count_of(2u) == 0 && rebind.empty() && flock.empty() && stance_mask[2] == 0);
        CHECK(total_game_calls == 0 && c_perm.removed_calls == 0 && c_rebind.removed_calls == 0 &&
              c_flock.removed_calls == 0);
        lifecycle::pump_game();
        CHECK(c_perm.removed_calls == 1 && c_rebind.removed_calls == 1 && c_flock.removed_calls == 1);
        CHECK(c_perm.sneak_clears == 1 && c_perm.sprint_clears == 1);
        lifecycle::pump_game();
        CHECK(c_perm.removed_calls == 1 && c_rebind.removed_calls == 1 && c_flock.removed_calls == 1);

        // 3. Same-pass slot reuse: Leave(2) -> Join(2) -> new occupant recruits #38 -> pump_game().
        //    Old owner's #37 is detached before pump, removed once after pump, and new owner's #38 is untouched.
        reset_env();
        CHECK(owners.add(37u, 2u, 3));
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2u, 10u));
        CHECK(owners.count_of(2u) == 0 && total_game_calls == 0);
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerJoin, 2u, 11u));
        CHECK(owners.add(38u, 2u, 3));
        CHECK(owners.owner_of(38u) == 2u && total_game_calls == 0);
        lifecycle::pump_game();
        CHECK(c_perm.removed_calls == 1 && c_new.removed_calls == 0 && owners.owner_of(38u) == 2u);

        // 4. Same-pass slot reuse where new occupant legitimately re-recruits #37 before pump -> 0 removals.
        reset_env();
        CHECK(owners.add(37u, 2u, 3));
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2u, 20u));
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerJoin, 2u, 21u));
        CHECK(owners.add(37u, 2u, 3));
        lifecycle::pump_game();
        CHECK(c_perm.removed_calls == 0 && owners.owner_of(37u) == 2u);

        // 5. Recycled creature serial or world change before pump -> 0 removals.
        reset_env();
        CHECK(owners.add(37u, 2u, 3));
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2u, 30u));
        c_perm.serial = 999u; // recycled address
        lifecycle::pump_game();
        CHECK(c_perm.removed_calls == 0);

        reset_env();
        CHECK(owners.add(37u, 2u, 3));
        CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2u, 31u));
        world_serial = 18u; // world changed before pump
        lifecycle::pump_game();
        CHECK(c_perm.removed_calls == 0);

        // 6. Legacy direct dispatch (core.player_events=off): direct on_player_leave detaches ownership
        //    with 0 early game calls, then game-phase tick drain executes 1 valid removal.
        reset_env();
        CHECK(owners.add(37u, 2u, 3));
        on_player_leave_fn(2u);
        CHECK(owners.count_of(2u) == 0 && total_game_calls == 0 && c_perm.removed_calls == 0);
        drain_fn(); // npc::tick game-phase drain
        CHECK(c_perm.removed_calls == 1);
        drain_fn();
        CHECK(c_perm.removed_calls == 1);

        s_leave_cb = {};
        s_drain_cb = {};
        lifecycle::fanout() = std::move(saved_fanout);
    }
    // BUG-2189: guest pack sync retries missing posse or UI additions independently without duplicates or resurrection
    {
        printf("guest pack sync partial recovery (BUG-2189)\n");
        static constexpr uint32_t kCreatureNoun = 0x18EB45Eu;
        int body1 = 0, body2 = 0;

        struct FakeEnv {
            uint8_t my_id = 1;
            bool recruit_fix = true;
            bool in_stage = true;
            bool leaving = false;
            bool have_nm = true;
            bool have_ui = true;
            bool allow_post = true;
            bool dead1 = false;
            bool dead2 = false;
            std::map<uint16_t, void*> proxies;
            std::map<uint16_t, uint8_t> owners;
            npc::GuestPackRegistry pack{"probe.guest_pack", [](const mirror::Ref& r) {
                                            return game::alive({r.p, r.serial, r.noun});
                                        }};
            uint64_t next_gen = 0;
            std::vector<std::function<void()>> queued;
            std::vector<void*> nm_calls;
            std::vector<void*> ui_calls;
            int untrack_calls = 0;
            int* b1 = nullptr;
            int* b2 = nullptr;

            game::LiveRef live_ref(void* p, uint32_t noun) const
            {
                if (!p)
                    return {};
                if (p == local_npc.p && local_npc.noun == noun)
                    return local_npc;
                for (const auto& e : extra_live_npcs)
                    if (p == e.p && e.noun == noun)
                        return e;
                return {};
            }

            void* proxy_of(uint16_t id) const
            {
                auto it = proxies.find(id);
                return it != proxies.end() ? it->second : nullptr;
            }

            bool is_dead(void* p) const
            {
                if (p == b1)
                    return dead1;
                if (p == b2)
                    return dead2;
                return false;
            }

            void untrack(uint16_t id)
            {
                if (pack.has(id)) {
                    pack.erase(id);
                    untrack_calls++;
                }
            }

            void sync()
            {
                auto to_add = npc::sync_guest_pack_plan(
                    my_id, recruit_fix, kCreatureNoun, owners, pack, next_gen, true, true,
                    [&](uint16_t id) { return proxy_of(id); },
                    [&](void* p, uint32_t noun) { return live_ref(p, noun); },
                    [&](void* p) { return is_dead(p); },
                    [&](uint16_t id) { untrack(id); });
                if (to_add.empty())
                    return;
                npc::mark_guest_pack_pending(pack, to_add, true);
                if (!allow_post) {
                    npc::mark_guest_pack_pending(pack, to_add, false);
                    return;
                }
                auto batch = to_add;
                queued.push_back([this, batch = std::move(batch)]() {
                    npc::apply_guest_pack_adds(
                        batch, my_id, owners, pack,
                        [&]() { return recruit_fix && in_stage && !leaving; },
                        [&](uint16_t id) { return proxy_of(id); },
                        [&](void* p) { return live_ref(p, kCreatureNoun).p == p; },
                        [&](void* p) { return is_dead(p); },
                        [&](void* p) -> bool {
                            if (!have_nm)
                                return false;
                            nm_calls.push_back(p);
                            return true;
                        },
                        [&](void* p) -> bool {
                            if (!have_ui)
                                return false;
                            ui_calls.push_back(p);
                            return true;
                        });
                });
            }

            void drain()
            {
                auto jobs = std::exchange(queued, {});
                for (auto& fn : jobs)
                    fn();
            }

            void set_owners(const std::vector<std::pair<uint16_t, uint8_t>>& entries)
            {
                owners.clear();
                for (const auto& [id, p] : entries)
                    owners[id] = p;
                sync();
            }
        };

        // 1. Control + independent missing UI / missing noun manager / missing both across 10 ticks & 2 refreshes
        auto run_recovery_case = [&](bool ui_first, bool nm_first) {
            local_npc = {&body1, 15u, kCreatureNoun};
            extra_live_npcs.clear();
            FakeEnv env;
            env.b1 = &body1;
            env.b2 = &body2;
            env.proxies[22] = &body1;
            env.have_ui = ui_first;
            env.have_nm = nm_first;

            for (int t = 0; t <= 10; ++t) {
                if (t % 5 == 0)
                    env.set_owners({{22, 1}});
                env.sync();
                env.drain();
                if (t == 0) {
                    CHECK(env.pack.has(22));
                    CHECK(env.ui_calls.size() == (ui_first ? 1u : 0u));
                    CHECK(env.nm_calls.size() == (nm_first ? 1u : 0u));
                }
                env.have_ui = true;
                env.have_nm = true;
            }
            CHECK(env.pack.has(22));
            CHECK(env.ui_calls.size() == 1u);
            CHECK(env.nm_calls.size() == 1u);
            CHECK(env.ui_calls.size() == 1u && env.ui_calls[0] == &body1);
            CHECK(env.nm_calls.size() == 1u && env.nm_calls[0] == &body1);
        };

        run_recovery_case(true, true);   // control: both available on first drain
        run_recovery_case(false, true);  // BUG-2189: missing UI on first drain -> recovers card once, no 2nd posse add
        run_recovery_case(true, false);  // BUG-2189: missing noun manager on first drain -> recovers posse once, no 2nd card
        run_recovery_case(false, false); // BUG-2189: both missing on first drain -> recovers both once

        // 2. Repeated sync before drain must not enqueue duplicate callbacks or perform duplicate additions
        {
            local_npc = {&body1, 15u, kCreatureNoun};
            extra_live_npcs.clear();
            FakeEnv env;
            env.b1 = &body1;
            env.b2 = &body2;
            env.proxies[22] = &body1;
            env.set_owners({{22, 1}});
            env.sync();
            env.set_owners({{22, 1}});
            CHECK(env.queued.size() == 1u);
            env.drain();
            CHECK(env.nm_calls.size() == 1u && env.ui_calls.size() == 1u);
        }

        // 3. Post refusal clears pending markers so a subsequent sync recovers cleanly
        {
            local_npc = {&body1, 15u, kCreatureNoun};
            extra_live_npcs.clear();
            FakeEnv env;
            env.b1 = &body1;
            env.b2 = &body2;
            env.proxies[22] = &body1;
            env.allow_post = false;
            env.set_owners({{22, 1}});
            CHECK(env.queued.empty() && env.nm_calls.empty() && env.ui_calls.empty());
            env.allow_post = true;
            env.sync();
            env.drain();
            CHECK(env.nm_calls.size() == 1u && env.ui_calls.size() == 1u);
        }

        // 4. Dismissal before recovery invalidates queued retry (no resurrection)
        {
            local_npc = {&body1, 15u, kCreatureNoun};
            extra_live_npcs.clear();
            FakeEnv env;
            env.b1 = &body1;
            env.b2 = &body2;
            env.proxies[22] = &body1;
            env.have_ui = false;
            env.set_owners({{22, 1}});
            env.drain();
            CHECK(env.nm_calls.size() == 1u && env.ui_calls.empty());

            // Queue retry for missing UI, then dismiss (owner cleared) before drain.
            env.have_ui = true;
            env.sync();
            CHECK(env.queued.size() == 1u);
            env.set_owners({});
            env.drain();
            CHECK(!env.pack.has(22) && env.ui_calls.empty() && env.nm_calls.size() == 1u);
        }

        // 5. Local untrack + re-recruit of same (ptr, serial) invalidates stale queued retry via generation
        {
            local_npc = {&body1, 15u, kCreatureNoun};
            extra_live_npcs.clear();
            FakeEnv env;
            env.b1 = &body1;
            env.b2 = &body2;
            env.proxies[22] = &body1;
            env.have_ui = false;
            env.set_owners({{22, 1}});
            env.drain();
            CHECK(env.nm_calls.size() == 1u && env.ui_calls.empty());

            env.have_ui = true;
            env.sync(); // queues stale UI retry for gen=1
            CHECK(env.queued.size() == 1u);
            std::function<void()> stale_job;
            if (!env.queued.empty()) {
                stale_job = std::move(env.queued.back());
                env.queued.pop_back();
            }

            // Dismiss locally then re-recruit the same object (gen=2).
            env.untrack(22);
            env.sync(); // binds gen=2 and queues full add (posse + UI)
            CHECK(env.queued.size() == 1u);
            // Running stale gen=1 job must NOT apply UI or clear gen=2's pending flags!
            if (stale_job)
                stale_job();
            CHECK(env.ui_calls.empty() && env.nm_calls.size() == 1u);
            env.sync(); // gen=2 is still pending -> no duplicate queue
            CHECK(env.queued.size() == 1u);
            env.drain();
            CHECK(env.nm_calls.size() == 2u && env.ui_calls.size() == 1u);
        }

        // 6. Rebind / proxy replacement (new object and same-address recycled serial) invalidates old retry
        {
            local_npc = {&body1, 15u, kCreatureNoun};
            extra_live_npcs = {{&body2, 16u, kCreatureNoun}};
            FakeEnv env;
            env.b1 = &body1;
            env.b2 = &body2;
            env.proxies[22] = &body1;
            env.have_ui = false;
            env.set_owners({{22, 1}});
            env.drain();
            CHECK(env.nm_calls.size() == 1u && env.ui_calls.empty());

            env.have_ui = true;
            env.sync(); // queues UI retry for body1#15
            CHECK(env.queued.size() == 1u);

            // Replace proxy 22 with body2#16 before the old retry drains.
            env.proxies[22] = &body2;
            env.sync(); // drops body1#15, binds body2#16, queues full add for body2#16
            env.drain();
            // Old retry for body1 must NOT fire UI; new add fires both posse and UI for body2 once.
            CHECK(env.ui_calls.size() == 1u && env.ui_calls[0] == &body2);
            CHECK(env.nm_calls.size() == 2u && env.nm_calls[0] == &body1 && env.nm_calls[1] == &body2);

            // Same-address serial recycle on body2 (16 -> 17) invalidates pending retry for 16.
            env.nm_calls.clear();
            env.ui_calls.clear();
            env.have_nm = false;
            env.untrack(22);
            env.sync();
            env.drain();
            CHECK(env.ui_calls.size() == 1u && env.nm_calls.empty());
            env.have_nm = true;
            env.sync(); // queues posse retry for body2#16
            extra_live_npcs = {{&body2, 17u, kCreatureNoun}}; // recycled serial!
            env.sync(); // drops #16, binds #17, queues fresh posse+UI for #17
            env.drain();
            CHECK(env.nm_calls.size() == 1u && env.nm_calls[0] == &body2);
            CHECK(env.ui_calls.size() == 2u && env.ui_calls[1] == &body2);
        }

        // 7. Temporarily leaving_stage during drain does not strand pending state; recovery completes on return
        {
            local_npc = {&body1, 15u, kCreatureNoun};
            extra_live_npcs.clear();
            FakeEnv env;
            env.b1 = &body1;
            env.b2 = &body2;
            env.proxies[22] = &body1;
            env.set_owners({{22, 1}});
            env.leaving = true;
            env.drain();
            CHECK(env.nm_calls.empty() && env.ui_calls.empty());
            env.leaving = false;
            env.sync();
            env.drain();
            CHECK(env.nm_calls.size() == 1u && env.ui_calls.size() == 1u);
        }

        extra_live_npcs.clear();
        local_npc = {};
    }
    // BUG-2248: Together Host mate-call species compatibility check
    {
        using nest::mate_call_species_compatible;
        CHECK(mate_call_species_compatible(true, false, 0x1111u, 0x1111u, 0x1111u));
        CHECK(mate_call_species_compatible(true, false, 0x1111u, 0u, 0x1111u));
        CHECK(!mate_call_species_compatible(true, false, 0x2222u, 0x2222u, 0x1111u));
        CHECK(!mate_call_species_compatible(true, false, 0x1111u, 0x2222u, 0x1111u)); // puppet not reconciled yet
        CHECK(!mate_call_species_compatible(true, false, 0x2222u, 0u, 0x1111u));
        CHECK(mate_call_species_compatible(true, true, 0x2222u, 0x2222u, 0x1111u));   // Rivals targets Guest's own herd
        CHECK(mate_call_species_compatible(false, false, 0x2222u, 0x2222u, 0x1111u)); // fix off
    }
    // BUG-2249: deferred outside-frame nest::on_eat validation
    {
        using nest::deferred_egg_eat_valid;
        CHECK(deferred_egg_eat_valid(true, true, true, true, true, true, 6, 4));
        CHECK(deferred_egg_eat_valid(true, true, true, true, true, true, 0, 1));
        CHECK(deferred_egg_eat_valid(true, true, true, true, true, true, 1, 2));
        CHECK(!deferred_egg_eat_valid(true, true, true, true, true, true, 1, 1)); // non-monotonic crack
        CHECK(!deferred_egg_eat_valid(true, true, true, true, true, true, 2, 1)); // regressive crack
        CHECK(!deferred_egg_eat_valid(true, true, true, true, true, true, 2, 2)); // duplicate crack
        CHECK(!deferred_egg_eat_valid(true, true, true, true, true, true, 3, 4)); // already hatched
        CHECK(!deferred_egg_eat_valid(true, true, true, true, true, true, 4, 4)); // already eaten
        CHECK(!deferred_egg_eat_valid(true, true, true, true, true, true, 5, 4)); // avatar hatching egg
        CHECK(!deferred_egg_eat_valid(false, true, true, true, true, true, 6, 4)); // stale gen
        CHECK(!deferred_egg_eat_valid(true, false, true, true, true, true, 6, 4)); // disconnected
        CHECK(!deferred_egg_eat_valid(true, true, false, true, true, true, 6, 4)); // wrong stage
        CHECK(!deferred_egg_eat_valid(true, true, true, false, true, true, 6, 4)); // stale world_epoch
        CHECK(!deferred_egg_eat_valid(true, true, true, true, false, true, 6, 4)); // departed/reused slot
        CHECK(!deferred_egg_eat_valid(true, true, true, true, true, false, 6, 4)); // dead/freed LiveRef
        CHECK(!deferred_egg_eat_valid(true, true, true, true, true, true, 6, 3));  // invalid target state
    }
    printf(g_fail ? "npc tests: %d FAILED\n" : "npc tests: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
