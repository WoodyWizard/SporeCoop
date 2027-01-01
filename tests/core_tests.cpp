// Native tests for the shared mechanisms of wave C of docs/plan-0.7.15.md (make test, under ASan / UBSan and TSan):
//   C1 mirror_registry.h   id <-> object binding, liveness, delete-unseen with holds, the deferred path, the save filter
//   C4 net/snapshot_rx.h   chunked snapshot cycles (tribe / civ / squadron policies) and the hand-off to C1
//   C2 world_id.h          the world identity (owner decision 2: an editor visit is no world change)
//      lifecycle.h         the ordered observers: order, needs_game, re-entrancy, a hook that throws
//   C3 busy_model.h        the host's busy state, the message, the guest's view, the stage rows, the held commands
//      share_logic.h       BUG-1434 (0.7.17 WP-W1): a share sends the played planet's file and the galaxy's files only
// Each case names the stage code it stands for (the variants of the audit, docs/audit-0.7.15/stages.md STG-1..4).
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "../sdk/include/sporekit.h"
#include "arrival_rule.h"
#include "busy_model.h"
#include "pause_guard.h"
#include "call_guard.h"
#include "captain_logic.h"
#include "chat_state.h"
#define COOP_FRAME_ORDER_PORTABLE_ONLY
#include "coop_state.h"
#undef COOP_FRAME_ORDER_PORTABLE_ONLY
#define COOP_UI_PURE_HELPERS_ONLY
#include "coop_ui.h"
#undef COOP_UI_PURE_HELPERS_ONLY
#include "diag_perf.h"
#include "dna_ledger.h"
#include "net/interp.h"
#define GAME_PURE_HELPERS_ONLY
#include "game.h"
#undef GAME_PURE_HELPERS_ONLY
#define FIELDS_PORTABLE_ONLY
#include "fields.h"
#undef FIELDS_PORTABLE_ONLY
#define WOBJ_PORTABLE_ONLY
#include "worldobj.h"
#undef WOBJ_PORTABLE_ONLY
#define NOTIFY_PORTABLE_ONLY
#include "notify.h"
#undef NOTIFY_PORTABLE_ONLY
#define COCOON_PORTABLE_ONLY
#include "cocoon.h"
#undef COCOON_PORTABLE_ONLY
#define EFFECTS_PORTABLE_ONLY
#include "effects.h"
#undef EFFECTS_PORTABLE_ONLY
#include <chrono>
#include <thread>
#include "i18n.h"
#include "lifecycle.h"
#include "lobby_state.h"
#include "mirror_registry.h"
#include "net/snapshot_rx.h"
#include "role_logic.h"
#define SAVESTRIP_PURE_HELPERS_ONLY
#include "savestrip.h"
#undef SAVESTRIP_PURE_HELPERS_ONLY
#include "settings_core.h"
#include "share_logic.h"
#include "species_line_core.h"
#define SPORECOOP_WORLD_PORTABLE_ONLY
#include "world.h"
#undef SPORECOOP_WORLD_PORTABLE_ONLY
#include "world_id.h"
#include "worldobj_corn.h"
#include "worldobj_orn.h"

static int g_fail = 0;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                             \
        }                                                         \
    } while (0)

// ---------------------------------------------------------------- a fake game world for the liveness rule
// address -> the serial of the object that lives there now (absent: freed); the noun of each
static std::map<void*, std::pair<uint32_t, uint32_t>> g_world;
static uint32_t g_serial_next = 100;
static uint8_t g_mem[64];
static void* addr(int i) { return &g_mem[i]; }
static mirror::Ref make_obj(int i, uint32_t noun = 7)
{
    uint32_t s = g_serial_next++;
    g_world[addr(i)] = {s, noun};
    return {addr(i), s, noun};
}
static void free_obj(int i) { g_world.erase(addr(i)); }
static bool fake_alive(const mirror::Ref& r)
{
    auto it = g_world.find(r.p);
    return it != g_world.end() && it->second.first == r.serial && (!r.noun || it->second.second == r.noun);
}

struct GData {
    int hp = 0;
};
using Reg = mirror::Registry<uint16_t, GData>;

// ---------------------------------------------------------------- C1
static void registry_bind()
{
    g_world.clear();
    Reg reg("test", fake_alive);
    auto a = make_obj(1), b = make_obj(2);
    CHECK(reg.bind(10, a, true));
    CHECK(reg.find(10) && reg.find(10)->ref.p == a.p && reg.find(10)->made);
    uint16_t id = 0;
    CHECK(reg.id_of(a.p, id) && id == 10);
    // two ids for one pointer: refused, nothing changes (civ.cpp's g_gv_of[...] == id checks, BUG-0951)
    CHECK(!reg.bind(11, a, false));
    CHECK(reg.stats().refused == 1 && !reg.has(11));
    CHECK(reg.id_of(a.p, id) && id == 10);
    // the same id rebound to another object: the old pointer leaves the reverse index
    CHECK(reg.bind(10, b, false));
    CHECK(!reg.bound(a.p) && reg.bound(b.p));
    CHECK(reg.consistent());
    // an entry without an object (the host named a mirror that is not made yet: npc's proxy before its spawn)
    reg.at(12).data.hp = 5;
    CHECK(reg.has(12) && !reg.find(12)->ref && reg.get_live(12) == nullptr);
    reg.detach(10);
    CHECK(reg.has(10) && !reg.bound(b.p) && reg.consistent());
    reg.erase(12);
    CHECK(!reg.has(12));
    CHECK(!reg.bind(13, mirror::Ref{}, false)); // no object: nothing bound
}

// BUG-0844 / BUG-0842 / BUG-0951: another object built at a freed mirror's address is not the mirror
static void registry_liveness()
{
    g_world.clear();
    Reg reg("tribe.gm", fake_alive);
    auto a = make_obj(3);
    reg.bind(1, a, true);
    CHECK(reg.get_live(1) == a.p);
    free_obj(3);
    auto other = make_obj(3); // the game gives the block to the next citizen: same address, another serial
    CHECK(other.p == a.p);
    uint16_t id = 0;
    CHECK(!reg.id_of_live(other.p, id)); // never driven / removed as the mirror
    CHECK(reg.get_live(1) == nullptr);   // and the stale binding is forgotten (no game call)
    CHECK(reg.stats().stale >= 1 && reg.has(1) && !reg.bound(a.p));
    // a mirror rebound later works again
    CHECK(reg.bind(1, other, false) && reg.get_live(1) == other.p);
    // check_live: every dead object of the table at once (npc check_identity)
    auto c = make_obj(4);
    reg.bind(2, c, true);
    free_obj(4);
    CHECK(reg.check_live() == 1 && reg.find(2) && !reg.find(2)->ref);
    // the noun matters (a pointer listed as another noun is not it)
    auto d = make_obj(5, 9);
    mirror::Ref dn = d;
    dn.noun = 7;
    reg.bind(3, dn, false);
    CHECK(reg.get_live(3) == nullptr);
    size_t live = 0;
    reg.for_each_live([&](Reg::Entry&) { live++; });
    CHECK(live == 1);
    CHECK(reg.consistent());
}

// host tables (tribe g_hm, civ g_hv, npc g_host_npcs): an object of the game's lists keeps its id; another object
// at a known address gets a new one and the old id is retired first
static void registry_adopt()
{
    g_world.clear();
    Reg reg("tribe.hm", fake_alive);
    uint16_t next = 1;
    auto alloc = [&]() -> uint16_t { return next++; };
    std::vector<uint16_t> retired;
    auto on_reused = [&](uint16_t id) { retired.push_back(id); };
    auto a = make_obj(6);
    uint16_t id1 = 0, id2 = 0, id3 = 0;
    bool fresh = false;
    CHECK(reg.adopt(a, alloc, on_reused, id1, &fresh) && fresh && id1 == 1);
    CHECK(reg.adopt(a, alloc, on_reused, id2, &fresh) && !fresh && id2 == 1);
    free_obj(6);
    auto b = make_obj(6); // BUG-0951: a new citizen at a freed member's address
    CHECK(reg.adopt(b, alloc, on_reused, id3, &fresh) && fresh && id3 == 2);
    CHECK(retired.size() == 1 && retired[0] == 1 && !reg.has(1) && reg.stats().reused == 1);
    // no id free (alloc answers 0): nothing bound
    auto c = make_obj(7);
    uint16_t id4 = 0;
    CHECK(!reg.adopt(c, [] { return (uint16_t)0; }, on_reused, id4) && !reg.bound(c.p));
    CHECK(reg.consistent());
}

// the sweep after a complete snapshot: Remove calls the stage only for live objects; Keep stays; Defer waits in the
// deferred list until its hold lifts (civ BUG-0493: the planner, a cinematic)
static void registry_sweep()
{
    g_world.clear();
    Reg reg("civ.gv", fake_alive);
    auto a = make_obj(10), b = make_obj(11), c = make_obj(12), d = make_obj(13), e = make_obj(14);
    reg.bind(1, a, true);  // seen
    reg.bind(2, b, true);  // unseen, alive: removed
    reg.bind(3, c, true);  // unseen, dead: only forgotten
    reg.bind(4, d, true);  // unseen, held in a cinematic: kept
    reg.bind(5, e, false); // unseen, in the planner: deferred
    free_obj(12);
    std::vector<uint16_t> destroyed;
    size_t n = reg.sweep([](uint16_t id) { return id == 1; },
                         [](Reg::Entry& en, bool) {
                             return en.id == 4 ? mirror::Unseen::Keep : en.id == 5 ? mirror::Unseen::Defer : mirror::Unseen::Remove;
                         },
                         [&](Reg::Entry& en, bool alive) {
                             if (alive)
                                 destroyed.push_back(en.id);
                         });
    CHECK(n == 3);
    CHECK(destroyed.size() == 1 && destroyed[0] == 2);
    CHECK(reg.has(1) && !reg.has(2) && !reg.has(3) && reg.has(4) && !reg.has(5));
    CHECK(reg.deferred(e.p) && reg.deferred_count() == 1);
    CHECK(reg.stats().kept == 1 && reg.stats().deferred == 1 && reg.stats().removed == 2);
    // the hold holds, then lifts
    bool held = true;
    std::vector<void*> killed;
    reg.pump([&](const mirror::Ref&) { return held; }, [&](const mirror::Ref& r) { killed.push_back(r.p); });
    CHECK(killed.empty() && reg.deferred_count() == 1);
    held = false;
    reg.pump([&](const mirror::Ref&) { return held; }, [&](const mirror::Ref& r) { killed.push_back(r.p); });
    CHECK(killed.size() == 1 && killed[0] == e.p && reg.deferred_count() == 0);
    // a deferred object the game removed first is dropped without a call
    auto f = make_obj(15);
    reg.defer(f, false);
    free_obj(15);
    reg.pump([](const mirror::Ref&) { return false; }, [&](const mirror::Ref& r) { killed.push_back(r.p); });
    CHECK(killed.size() == 1 && reg.stats().deferred_gone == 1);
    // a deferred object bound as a mirror again is not destroyed (civ guest_tick: "a mirror again")
    auto g = make_obj(16);
    reg.defer(g, false);
    reg.bind(6, g, false);
    reg.pump([](const mirror::Ref&) { return false; }, [&](const mirror::Ref& r) { killed.push_back(r.p); });
    CHECK(killed.size() == 1 && reg.deferred_count() == 0 && reg.has(6));
    CHECK(reg.consistent());
}

// the save filter (AGENTS.md 2): tribe strips the mirrors it made (not the game's own members bound as mirrors),
// civ every bound vehicle and every deferred one (civ save_filter: g_gv_of or g_kill_later)
static void registry_save_filter()
{
    g_world.clear();
    Reg reg("save", fake_alive);
    auto made = make_obj(20), own = make_obj(21), later = make_obj(22), stranger = make_obj(23);
    reg.bind(1, made, true);
    reg.bind(2, own, false);
    reg.defer(later, false);
    CHECK(reg.ours(made.p, 7));
    CHECK(!reg.ours(own.p, 7));       // tribe: a member of the guest's own world stays in its save
    CHECK(reg.ours(own.p, 7, true));  // civ: every bound vehicle leaves the save
    CHECK(reg.ours(later.p, 7, true));
    CHECK(!reg.ours(later.p, 7));     // (not made by us, deferred: civ's rule only)
    CHECK(!reg.ours(stranger.p, 7, true));
    CHECK(!reg.ours(made.p, 8));      // another noun at that address is not ours
    CHECK(reg.stats().stripped == 3);
    // BUG-1826: the save can start before the next vehicle sweep. A new vehicle can have both
    // the same address and the same noun as a bound or deferred mirror.
    auto replacement = make_obj(20);
    make_obj(21);
    make_obj(22);
    CHECK(!reg.ours(replacement.p, 7));
    CHECK(!reg.ours(own.p, 7, true));
    CHECK(!reg.ours(later.p, 7, true));
    CHECK(reg.stats().stripped == 3);
    CHECK(reg.bind(1, replacement, true));
    CHECK(reg.ours(replacement.p, 7));
    reg.clear();
    CHECK(reg.empty() && reg.held() == 0 && reg.stats().bound == 3); // the counters stay
    CHECK(reg.status().find("save: n=0") == 0);
}

// BUG-1827: the guest's pack can outlive the proxy registry entry. Check ownership independently
// while the game saves or retires the old member, then explicitly recruit the replacement.
static void registry_guest_pack()
{
    g_world.clear();
    Reg pack("npc.guest_pack", fake_alive);
    auto first = make_obj(24);
    CHECK(pack.bind(7, first, true));
    CHECK(pack.ours(first.p, 7));
    free_obj(24);
    CHECK(!pack.ours(first.p, 7));
    auto next = make_obj(24);
    CHECK(!pack.ours(next.p, 7));
    CHECK(pack.get_live(7) == nullptr);
    pack.erase(7);
    CHECK(pack.bind(8, next, true));
    CHECK(pack.get_live(8) == next.p && pack.ours(next.p, 7));
    CHECK(pack.consistent());
}

// ---------------------------------------------------------------- C4
using Rx = net::SnapshotReceiver<uint16_t>;

static void rx_cycle(Rx& rx, uint16_t cycle, uint8_t chunk, uint8_t chunks, std::vector<uint16_t> ids, bool ok, bool* done,
                     bool* accepted = nullptr)
{
    bool a = rx.begin(cycle, chunk, chunks);
    if (accepted)
        *accepted = a;
    if (!a) {
        *done = false;
        return;
    }
    for (uint16_t id : ids)
        rx.saw(id);
    *done = rx.end(ok);
}

static void snapshot_tribe_civ()
{
    Rx rx; // tribe / civ: 255 chunks, half the range is older, the last chunk completes
    bool done = false, acc = false;
    rx_cycle(rx, 5, 0, 3, {1, 2}, true, &done);
    CHECK(!done);
    rx_cycle(rx, 5, 1, 3, {3}, true, &done);
    CHECK(!done);
    rx_cycle(rx, 5, 2, 3, {4}, true, &done);
    CHECK(done && rx.complete == 1 && rx.seen(1) && rx.seen(4) && !rx.seen(9));
    rx_cycle(rx, 5, 2, 3, {4}, true, &done); // a duplicate of the last chunk: no second sweep
    CHECK(!done && rx.complete == 1);
    // a lost chunk: the cycle never completes, nothing is removed; the next cycle starts empty (abandoned 1)
    rx_cycle(rx, 6, 0, 3, {1}, true, &done);
    rx_cycle(rx, 6, 2, 3, {4}, true, &done);
    CHECK(!done && rx.incomplete == 1);
    uint32_t gen = rx.generation;
    rx_cycle(rx, 7, 0, 1, {8}, true, &done);
    CHECK(done && rx.abandoned == 1 && rx.generation == gen + 1 && !rx.seen(1) && rx.seen(8));
    // BUG-0612: a late chunk of an older cycle is dropped, the newer cycle keeps its entries
    rx_cycle(rx, 6, 1, 3, {2}, true, &done, &acc);
    CHECK(!acc && rx.older == 1 && rx.seen(8) && !rx.seen(2));
    // a cut chunk (the reader failed in the middle) does not count: the cycle stays incomplete
    rx_cycle(rx, 8, 0, 2, {1}, true, &done);
    rx_cycle(rx, 8, 1, 2, {2}, false, &done);
    CHECK(!done && rx.cut == 1);
    // a header that cannot belong to a cycle (civ's fast state chunk 0xFE / chunks 0, squadron's shot list)
    CHECK(!rx.begin(9, 0xFE, 0) && !rx.begin(9, 3, 3) && rx.bad == 2);
    // the u16 counter wraps: 0 after 65535 is newer
    Rx w;
    rx_cycle(w, 65535, 0, 1, {1}, true, &done);
    rx_cycle(w, 0, 0, 1, {2}, true, &done, &acc);
    CHECK(acc && done && w.cur == 0 && w.older == 0);
    // net.cycle_order off (0.7.8): a late older chunk restarts that cycle
    Rx old(net::SnapshotPolicy{255, false, 0x8000, true, true});
    rx_cycle(old, 10, 0, 2, {1}, true, &done);
    rx_cycle(old, 9, 0, 2, {5}, true, &done, &acc);
    CHECK(acc && old.cur == 9 && !old.seen(1) && old.older == 0);
    // BUG-1051: after a session / world end the next host's counter (starting at 1 again) is taken
    rx.reset();
    rx_cycle(rx, 1, 0, 1, {3}, true, &done, &acc);
    CHECK(acc && done && rx.older == 1);
    CHECK(rx.held() == 2); // (the cycle and its one id)
    // UDP reordering: chunk 1 arrives before chunk 0 in default Tribe/Civ policy -> cycle still completes & sweeps
    Rx reord;
    rx_cycle(reord, 42, 1, 2, {10}, true, &done, &acc);
    CHECK(acc && !done && reord.incomplete == 1);
    // Mismatched total chunk count within the same cycle is rejected as bad
    CHECK(!reord.begin(42, 0, 3) && reord.bad == 1);
    rx_cycle(reord, 42, 0, 2, {11}, true, &done, &acc);
    CHECK(acc && done && reord.complete == 1 && reord.seen(10) && reord.seen(11));
    // Duplicate chunk after completion does not sweep twice
    rx_cycle(reord, 42, 1, 2, {10}, true, &done, &acc);
    CHECK(acc && !done && reord.complete == 1);
}

static void snapshot_squadron()
{
    // squadron: at most 31 chunks (its mask), 99 behind is older, farther is a restarted host; any chunk that fills
    // the set completes the cycle (a late chunk 0 after the last one)
    Rx rx(net::SnapshotPolicy{31, true, 99, true, false});
    bool done = false, acc = false;
    CHECK(!rx.begin(1, 0, 32));
    rx_cycle(rx, 200, 1, 2, {2}, true, &done);
    CHECK(!done && rx.incomplete == 1);
    rx_cycle(rx, 200, 0, 2, {1}, true, &done);
    CHECK(done && rx.seen(1) && rx.seen(2));
    rx_cycle(rx, 150, 0, 1, {7}, true, &done, &acc); // 50 behind: older, dropped
    CHECK(!acc && rx.older == 1);
    rx_cycle(rx, 50, 0, 1, {7}, true, &done, &acc); // 150 behind: a restarted host, a new cycle
    CHECK(acc && done && rx.cur == 50);
}

// C4 -> C1: only a complete cycle removes, and only what it did not name
static void snapshot_handoff()
{
    g_world.clear();
    Reg reg("tribe.gm", fake_alive);
    for (int i = 0; i < 4; i++)
        reg.bind((uint16_t)(i + 1), make_obj(30 + i), true);
    Rx rx;
    std::vector<uint16_t> removed;
    auto decide = [](Reg::Entry&, bool) { return mirror::Unseen::Remove; };
    auto remove = [&](Reg::Entry& e, bool) { removed.push_back(e.id); };
    rx.begin(1, 0, 2);
    rx.saw(1);
    rx.saw(2);
    CHECK(!rx.end(true));
    // chunk 1 of 2 lost: no sweep
    rx.begin(2, 0, 2);
    rx.saw(1);
    CHECK(!rx.end(true));
    rx.begin(2, 1, 2);
    rx.saw(3);
    CHECK(rx.end(true));
    CHECK(rx.finish(reg, decide, remove) == 2);
    CHECK(removed.size() == 2 && reg.has(1) && !reg.has(2) && reg.has(3) && !reg.has(4));
}

// ---------------------------------------------------------------- C2: world_id
static world_id::Frame fr(uint32_t mode, uint32_t count, uint32_t save = 0, const void* anchor = nullptr)
{
    return world_id::Frame{mode, count, save, anchor};
}

static void world_ids()
{
    using namespace stage_epoch;
    world_id::Tracker t;
    world_id::Id from;
    world_id::Why why;
    int x = 0, y = 0;
    CHECK(!t.step(fr(kTribe, 1, 0xAA, &x))); // the first frame only records (a hot reload)
    CHECK(t.cur.open() && t.cur.stage == 2 && t.cur.serial == 1);
    world_id::Id tribe1 = t.cur;
    // decision 2: an editor visit is the same world (kEditor, then Tribe with the same counter)
    CHECK(!t.step(fr(kEditor, 0)));
    CHECK(!t.step(fr(kEdit, 0)));
    CHECK(!t.step(fr(kTribe, 1, 0xAA, &x)));
    CHECK(t.cur == tribe1);
    // the save name read only now (it was 0): filled in, no change
    world_id::Tracker t2;
    t2.step(fr(kCiv, 3, 0));
    CHECK(!t2.step(fr(kCiv, 3, 0x55)) && t2.cur.save == 0x55);
    // another save in the stage (a reload that showed no other mode): a change
    CHECK(t.step(fr(kTribe, 1, 0xBB, &x), &from, &why) && why == world_id::Why::Save && from == tribe1);
    world_id::Id tribe2 = t.cur;
    CHECK(tribe2 != tribe1 && tribe2.serial > tribe1.serial);
    // another root object (the player tribe of a reloaded world at another address): a change
    CHECK(t.step(fr(kTribe, 1, 0xBB, &y), &from, &why) && why == world_id::Why::Anchor);
    // a frame without the root object (null) says nothing (BUG-0223: a frame without the city anchor)
    CHECK(!t.step(fr(kTribe, 1, 0xBB, nullptr)));
    // the galaxy menu: the world is closed; entered again (counter + 1): opened
    CHECK(t.step(fr(0x02CCD1D2, 0), &from, &why) && why == world_id::Why::Closed && !t.cur.open());
    CHECK(!t.step(fr(0x02CCD1D2, 0)));
    CHECK(t.step(fr(kTribe, 2, 0xBB, &y), &from, &why) && why == world_id::Why::Opened && !from.open());
    // the stage entered again without a frame outside it (the counter moved): a change
    CHECK(t.step(fr(kTribe, 3, 0xBB, &y), &from, &why) && why == world_id::Why::Count);
    // another stage
    CHECK(t.step(fr(kCiv, 1, 0xCC), &from, &why) && why == world_id::Why::Stage && from.stage == 2 && t.cur.stage == 3);
    // an editor of another stage is not this stage's editor... the editors keep every stage; kScenario keeps Space only
    CHECK(t.step(fr(kScenario, 0), &from, &why) && why == world_id::Why::Closed);
    world_id::Tracker s;
    s.step(fr(kSpace, 1, 0x11));
    CHECK(!s.step(fr(kScenario, 0)) && s.cur.open());
    CHECK(!s.step(fr(kSpace, 1, 0x11)));
    CHECK(t.changes == 7 && t.status().find("changes 7") != std::string::npos);
}

// ---------------------------------------------------------------- C2: lifecycle observers
static std::vector<std::string> g_log;
static void h_a(const lifecycle::Ctx&) { g_log.push_back("a"); }
static void h_b(const lifecycle::Ctx&) { g_log.push_back("b"); }
static void h_c(const lifecycle::Ctx&) { g_log.push_back("c"); }
static void h_game(const lifecycle::Ctx& c) { g_log.push_back(c.event == lifecycle::kWorldChange ? "game:w" : "game:s"); }
static void h_throw(const lifecycle::Ctx&)
{
    g_log.push_back("throw");
    throw std::runtime_error("a hook fails");
}
static void h_refire(const lifecycle::Ctx& c)
{
    g_log.push_back("refire");
    if (c.event == lifecycle::kSessionEnd) {
        lifecycle::Ctx w;
        w.event = lifecycle::kWorldChange;
        lifecycle::fire(w, true); // a session end that also ends the world: queued, not nested
        g_log.push_back("refire-after");
    }
}
static void h_join(const lifecycle::Ctx& c) { g_log.push_back("join" + std::to_string(c.player)); }
static void h_leave(const lifecycle::Ctx& c) { g_log.push_back("leave" + std::to_string(c.player)); }
static void h_leave_game(const lifecycle::Ctx& c) { g_log.push_back("leave_game" + std::to_string(c.player)); }
static bool g_state_on;
static void st_reset() { g_log.push_back("state"); }
static size_t st_held() { return 0; }
static bool faulty_runner(lifecycle::HookFn fn, const lifecycle::Ctx& c)
{
    if (fn == h_b)
        return false; // as a caught game fault (SEH) inside the hook
    fn(c);
    return true;
}

static void lifecycle_hooks()
{
    using namespace lifecycle;
    Fanout saved = fanout();
    auto saved_table = table();
    fanout() = Fanout{};
    table().clear();
    table().push_back({"t.state", kSession | kWorld, &g_state_on, st_reset, st_held});
    g_state_on = true;
    {
        HookReg r1("t.c", kSessionEnd, 5, h_c, false);
        HookReg r2("t.a", kSessionEnd | kWorldChange, -10, h_a, false);
        HookReg r3("t.b", kSessionEnd, -10, h_b, false);
        HookReg r4("t.game", kSessionEnd | kWorldChange, -5, h_game, true);
        HookReg r5("t.join", kPlayerJoin, 0, h_join, false);
    }
    Ctx s;
    s.event = kSessionEnd;
    // order: -10 (a, then b: registration order), -5, the state resets at 0, then 5
    g_log.clear();
    fire(s, true);
    CHECK((g_log == std::vector<std::string>{"a", "b", "game:s", "state", "c"}));
    CHECK(resets(kSession) == 1);
    // inside g_sess.update() (game_ok false): the game hook waits for pump_game, the rest runs now in order
    g_log.clear();
    fire(s, false);
    CHECK((g_log == std::vector<std::string>{"a", "b", "state", "c"}));
    CHECK(fanout().game_queue.size() == 1 && fanout().queued == 1);
    pump_game();
    CHECK(g_log.back() == "game:s" && fanout().game_queue.empty());
    // events: a join hook does not run for a session end, and gets the player
    g_log.clear();
    Ctx j;
    j.event = kPlayerJoin;
    j.player = 3;
    fire(j, true);
    CHECK((g_log == std::vector<std::string>{"join3"}));
    // BUG-1533: the session glue's player events (fire_player, inside g_sess.update(): game_ok false)
    {
        HookReg r8("t.leave", kPlayerLeave, 0, h_leave, false);
        HookReg r9("t.leave_game", kPlayerLeave, 1, h_leave_game, true);
    }
    g_log.clear();
    uint32_t fj = fanout().fired[event_slot(kPlayerJoin)], fl = fanout().fired[event_slot(kPlayerLeave)];
    CHECK(fire_player(true, kPlayerJoin, 2));
    CHECK(fire_player(true, kPlayerLeave, 5));
    CHECK((g_log == std::vector<std::string>{"join2", "leave5"})); // the game hook waits, no session / world hook runs
    CHECK(fanout().fired[event_slot(kPlayerJoin)] == fj + 1 && fanout().fired[event_slot(kPlayerLeave)] == fl + 1);
    CHECK(fanout().game_queue.size() == 1);
    pump_game();
    CHECK(g_log.back() == "leave_game5" && fanout().game_queue.empty());
    // the switch off (0.7.16.1): nothing fired, the caller makes its hand calls
    g_log.clear();
    CHECK(!fire_player(false, kPlayerJoin, 2) && !fire_player(false, kPlayerLeave, 5));
    CHECK(!fire_player(true, kSessionEnd, 5)); // only the two player events
    CHECK(g_log.empty() && fanout().fired[event_slot(kPlayerJoin)] == fj + 1);
    CHECK(hooks_status(kPlayerLeave).find("t.leave L calls=1") != std::string::npos);
    // a world change: only its hooks, its scope's resets
    g_log.clear();
    Ctx w;
    w.event = kWorldChange;
    fire(w, true);
    CHECK((g_log == std::vector<std::string>{"a", "game:w", "state"}));
    CHECK(resets(kWorld) == 1);
    // a hook that throws: counted, the fan-out goes on
    {
        HookReg r6("t.throw", kSessionEnd, -7, h_throw, false);
    }
    g_log.clear();
    fire(s, true);
    CHECK((g_log == std::vector<std::string>{"a", "b", "throw", "game:s", "state", "c"}));
    CHECK(fanout().faults == 1 && fanout().last_fault == "t.throw");
    // re-entrancy: a hook that fires another event: it runs after this fan-out, not inside it
    {
        HookReg r7("t.refire", kSessionEnd, 1, h_refire, false);
    }
    g_log.clear();
    fire(s, true);
    CHECK((g_log == std::vector<std::string>{"a", "b", "throw", "game:s", "state", "refire", "refire-after", "c", "a",
                                            "game:w", "state"}));
    CHECK(fanout().nested == 1 && !fanout().running);
    // a runner that reports a caught fault for one hook
    set_runner(faulty_runner);
    uint32_t f0 = fanout().faults;
    g_log.clear();
    fire(w, true);
    CHECK(fanout().faults == f0); // (b is not a world hook)
    fire(s, true);
    CHECK(fanout().faults >= f0 + 2 && fanout().hooks[2].faults == 1); // t.b (index 2) and t.throw
    set_runner(nullptr);
    // the registry's switch off: the state resets do not run, the hooks do
    fanout().state_resets = false;
    g_log.clear();
    fire(w, true);
    CHECK((g_log == std::vector<std::string>{"a", "game:w"}));
    CHECK(hooks_status(kSessionEnd).find("-10 t.a SW calls=") == 0);
    CHECK(hooks_status().find("t.game SW game calls=") != std::string::npos);
    // BUG-2218: left_entries splits each residual owner onto its own entry in both orders
    {
        auto saved_t = table();
        table().clear();
        table().push_back({"test.planted_leftover", kSession, nullptr, [] {}, []() -> size_t { return 7; }});
        table().push_back({"real.owner", kSession, nullptr, [] {}, []() -> size_t { return 3; }});
        reset(kSession, true);
        auto e1 = left_entries(kSession);
        CHECK((e1 == std::vector<std::string>{"test.planted_leftover 7", "real.owner 3"}));
        table().clear();
        table().push_back({"first.owner", kWorld, nullptr, [] {}, []() -> size_t { return 1; }});
        table().push_back({"second.owner", kWorld, nullptr, [] {}, []() -> size_t { return 2; }});
        reset(kWorld, true);
        auto e2 = left_entries(kWorld);
        CHECK((e2 == std::vector<std::string>{"first.owner 1", "second.owner 2"}));
        table().clear();
        reset(kSession, true);
        CHECK(left_entries(kSession).empty());
        table() = saved_t;
    }
    // BUG-2216: throwing state reset, held, or digest callbacks must never leave fanout().running stuck,
    // wedge pending events, strand subsequent state owners, or report a broken owner as clean.
    {
        Fanout saved_f = fanout();
        State saved_s = state();
        static int s_inj = 0;
        static int s_session_done = 0;
        static int s_late_world = 0;
        static int s_nested_join = 0;
        static size_t s_good_held = 0;
        auto run_case = [](int inj) {
            fanout() = Fanout{};
            state() = State{};
            s_inj = inj;
            s_session_done = 0;
            s_late_world = 0;
            s_nested_join = 0;
            s_good_held = 4;
            HookReg early("early", kWorldChange, -1,
                          [](const Ctx&) {
                              fire_player(true, kPlayerJoin, 7);
                              if (s_inj == 1)
                                  throw std::runtime_error("hook throw");
                          },
                          false);
            HookReg late("late", kWorldChange, 1, [](const Ctx&) { s_late_world++; }, false);
            HookReg on_join("on_join", kPlayerJoin, 0, [](const Ctx&) { s_nested_join++; }, false);
            HookReg on_sess("on_sess", kSessionEnd, 1, [](const Ctx&) { s_session_done++; }, false);
            lifecycle::Reg bad("owner.bad", kWorld, nullptr,
                    [] {
                        if (s_inj == 2)
                            throw std::runtime_error("reset throw");
                    },
                    []() -> size_t {
                        if (s_inj == 3)
                            throw std::runtime_error("held throw");
                        return 0;
                    });
            lifecycle::Reg good("owner.good", kWorld, nullptr, [] { s_good_held = 0; }, []() -> size_t { return s_good_held; });
            bool threw = false;
            try {
                Ctx wc;
                wc.event = kWorldChange;
                fire(wc, true);
            } catch (const std::runtime_error&) {
                threw = true;
            }
            s_inj = 0;
            Ctx se;
            se.event = kSessionEnd;
            fire(se, true);
            pump_game();
            CHECK(!threw);
            CHECK(!fanout().running);
            CHECK(fanout().pending.empty());
            CHECK(fanout().faults == 1);
            CHECK(s_good_held == 0);
            CHECK(s_late_world == 1);
            CHECK(s_nested_join == 1);
            CHECK(s_session_done == 1);
            CHECK(resets(kWorld) == 1);
            if (inj == 1) {
                CHECK(fanout().last_fault == "early");
                CHECK(left(kWorld).empty());
                CHECK(table()[0].faults == 0 && table()[1].faults == 0);
            } else {
                CHECK(fanout().last_fault == (inj == 2 ? "owner.bad:reset" : "owner.bad:held"));
                CHECK(left(kWorld).find("owner.bad 1\n") != std::string::npos);
                CHECK((left_entries(kWorld) == std::vector<std::string>{"owner.bad 1"}));
                CHECK(table()[0].faults == 1 && table()[1].faults == 0);
            }
        };
        run_case(1); // adjacent control: ordinary throwing hook recovers cleanly
        run_case(2); // regression: throwing state reset() must not wedge dispatcher or look clean
        run_case(3); // regression: throwing state held() must not wedge dispatcher or look clean

        // RAII RunGuard restores running=false on unexpected exception exit
        {
            bool running_flag = false;
            bool escaped = false;
            try {
                RunGuard guard(running_flag);
                CHECK(running_flag);
                throw std::runtime_error("unexpected");
            } catch (const std::runtime_error&) {
                escaped = true;
            }
            CHECK(escaped && !running_flag);
        }

        // Direct held(), residual(), and fingerprint() calls must also isolate throwing held()/digest()
        fanout() = Fanout{};
        state() = State{};
        s_inj = 3;
        s_good_held = 5;
        lifecycle::Reg bad_h("owner.bad_held", kWorld, nullptr, [] {},
                  []() -> size_t {
                      if (s_inj == 3)
                          throw std::runtime_error("held throw");
                      return 0;
                  });
        lifecycle::Reg bad_d("owner.bad_digest", kWorld, nullptr, [] {}, []() -> size_t { return 0; },
                  []() -> uint32_t {
                      if (s_inj == 3)
                          throw std::runtime_error("digest throw");
                      return 0;
                  });
        lifecycle::Reg good_h("owner.good_held", kWorld, nullptr, [] { s_good_held = 0; }, []() -> size_t { return s_good_held; });
        bool direct_threw = false;
        std::string h_out;
        std::vector<Residual> r_out;
        Fingerprint fp_out;
        try {
            h_out = held(kWorld);
            r_out = residual(kWorld);
            fp_out = fingerprint();
        } catch (const std::runtime_error&) {
            direct_threw = true;
        }
        CHECK(!direct_threw);
        CHECK(h_out.find("owner.bad_held 1\n") != std::string::npos);
        CHECK(h_out.find("owner.good_held 5\n") != std::string::npos);
        CHECK(r_out.size() == 2);
        CHECK(fp_out.holding == 3);
        CHECK(fp_out.lines.find("owner.bad_held ") != std::string::npos);
        CHECK(fp_out.lines.find("owner.bad_digest ") != std::string::npos);
        CHECK(fp_out.lines.find("owner.good_held 00000005\n") != std::string::npos);
        CHECK(fanout().faults == 4); // held() + residual() + fingerprint(bad_held) + fingerprint(bad_digest)
        s_inj = 0;
        fanout() = saved_f;
        state() = saved_s;
    }
    // BUG-2214: immediate fire() and deferred pump_game() must share the same FIFO pending queue
    // so nested events execute behind earlier queued transitions while preserving per-event game_ok
    // and stale-hook cancellation across leave-then-join and join-then-leave for one slot.
    {
        Fanout saved_f = fanout();
        State saved_s = state();

        // 1. Core 1, 2, 3 (and 2-level 1, 2, 3, 4, 5) FIFO parity between immediate and deferred dispatch
        static std::string s_seq;
        static bool s_deep;
        auto run_fifo = [](bool defer, bool deep) -> std::string {
            fanout() = Fanout{};
            state() = State{};
            s_seq.clear();
            s_deep = deep;
            HookReg start("start", kWorldChange, -1,
                          [](const Ctx&) {
                              fire_player(true, kPlayerJoin, 1);
                              fire_player(true, kPlayerJoin, 2);
                          },
                          true);
            HookReg reenter("reenter", kPlayerJoin, 1,
                            [](const Ctx& c) {
                                s_seq += char('0' + c.player);
                                if (c.player == 1) {
                                    fire_player(true, kPlayerJoin, 3);
                                    if (s_deep)
                                        fire_player(true, kPlayerJoin, 4);
                                } else if (s_deep && c.player == 2) {
                                    fire_player(true, kPlayerJoin, 5);
                                }
                            },
                            false);
            Ctx wc;
            wc.event = kWorldChange;
            fire(wc, !defer);
            pump_game();
            CHECK(fanout().pending.empty());
            CHECK(!fanout().running);
            return s_seq;
        };
        CHECK(run_fifo(false, false) == "123"); // control: immediate dispatch
        CHECK(run_fifo(true, false) == "123");  // regression: deferred dispatch (was "132")
        CHECK(run_fifo(false, true) == "12345");
        CHECK(run_fifo(true, true) == "12345");

        // 2. Per-event game_ok permission is preserved when draining queued nested events
        static std::vector<std::string> s_perm;
        for (bool defer : {false, true}) {
            fanout() = Fanout{};
            state() = State{};
            s_perm.clear();
            HookReg start("start", kWorldChange, -1,
                          [](const Ctx&) {
                              Ctx j1;
                              j1.event = kPlayerJoin;
                              j1.player = 1;
                              fire(j1, false); // needs_game must defer to next pump_game()
                              Ctx j2;
                              j2.event = kPlayerJoin;
                              j2.player = 2;
                              fire(j2, true); // needs_game must execute immediately during drain
                          },
                          true);
            HookReg j_sync("j.sync", kPlayerJoin, 0,
                           [](const Ctx& c) { s_perm.push_back("sync:" + std::to_string(c.player)); }, false);
            HookReg j_game("j.game", kPlayerJoin, 1,
                           [](const Ctx& c) { s_perm.push_back("game:" + std::to_string(c.player)); }, true);
            Ctx wc;
            wc.event = kWorldChange;
            fire(wc, !defer);
            if (defer)
                pump_game();
            // After initial drain: sync:1, sync:2, game:2 ran; game:1 is still queued (game_ok=false preserved)
            CHECK((s_perm == std::vector<std::string>{"sync:1", "sync:2", "game:2"}));
            CHECK(fanout().game_queue.size() == 1);
            CHECK(fanout().pending.empty() && !fanout().running);
            pump_game();
            CHECK((s_perm == std::vector<std::string>{"sync:1", "sync:2", "game:2", "game:1"}));
            CHECK(fanout().game_queue.empty());
        }

        // 3. Leave-then-join and join-then-leave for one slot with nested events in both immediate & deferred paths
        static std::vector<std::string> s_slot_log;
        static bool s_leave_first;
        for (bool leave_first : {true, false}) {
            for (bool defer : {false, true}) {
                fanout() = Fanout{};
                state() = State{};
                s_slot_log.clear();
                s_leave_first = leave_first;
                HookReg start("start", kWorldChange, -1,
                              [](const Ctx&) {
                                  if (s_leave_first) {
                                      fire_player(true, kPlayerLeave, 1);
                                      fire_player(true, kPlayerJoin, 1);
                                  } else {
                                      fire_player(true, kPlayerJoin, 1);
                                      fire_player(true, kPlayerLeave, 1);
                                  }
                              },
                              true);
                HookReg l_sync("l.sync", kPlayerLeave, 0,
                               [](const Ctx& c) {
                                   s_slot_log.push_back("leave_sync:" + std::to_string(c.player));
                                   if (s_leave_first && c.player == 1)
                                       fire_player(true, kPlayerLeave, 2);
                               },
                               false);
                HookReg l_game("l.game", kPlayerLeave, 1,
                               [](const Ctx& c) { s_slot_log.push_back("leave_game:" + std::to_string(c.player)); },
                               true);
                HookReg j_sync("j.sync", kPlayerJoin, 0,
                               [](const Ctx& c) {
                                   s_slot_log.push_back("join_sync:" + std::to_string(c.player));
                                   if (!s_leave_first && c.player == 1)
                                       fire_player(true, kPlayerJoin, 2);
                               },
                               false);
                HookReg j_game("j.game", kPlayerJoin, 1,
                               [](const Ctx& c) { s_slot_log.push_back("join_game:" + std::to_string(c.player)); },
                               true);
                Ctx wc;
                wc.event = kWorldChange;
                fire(wc, !defer);
                if (defer)
                    pump_game();
                // Next pump drains surviving needs_game hooks (superseded slot 1 hook must have been purged)
                pump_game();
                CHECK(fanout().game_queue.empty() && fanout().pending.empty() && !fanout().running);
                if (leave_first) {
                    CHECK((s_slot_log == std::vector<std::string>{"leave_sync:1", "join_sync:1", "leave_sync:2",
                                                                  "join_game:1", "leave_game:2"}));
                } else {
                    CHECK((s_slot_log == std::vector<std::string>{"join_sync:1", "leave_sync:1", "join_sync:2",
                                                                  "leave_game:1", "join_game:2"}));
                }
            }
        }

        // 4. Local slot incarnation (Ctx::join_serial) reaches both sync and deferred player hooks
        {
            static std::vector<std::pair<std::string, uint32_t>> s_ser_log;
            fanout() = Fanout{};
            state() = State{};
            s_ser_log.clear();
            HookReg js("j.ser_sync", kPlayerJoin, 0,
                       [](const Ctx& c) { s_ser_log.push_back({"j_sync:" + std::to_string(c.player), c.join_serial}); },
                       false);
            HookReg jg("j.ser_game", kPlayerJoin, 1,
                       [](const Ctx& c) { s_ser_log.push_back({"j_game:" + std::to_string(c.player), c.join_serial}); },
                       true);
            HookReg ls("l.ser_sync", kPlayerLeave, 0,
                       [](const Ctx& c) { s_ser_log.push_back({"l_sync:" + std::to_string(c.player), c.join_serial}); },
                       false);
            HookReg lg("l.ser_game", kPlayerLeave, 1,
                       [](const Ctx& c) { s_ser_log.push_back({"l_game:" + std::to_string(c.player), c.join_serial}); },
                       true);
            CHECK(!fire_player(false, kPlayerJoin, 2, 17u));
            CHECK(fire_player(true, kPlayerLeave, 1, 10u));
            CHECK(fire_player(true, kPlayerJoin, 1, 11u));
            CHECK(fire_player(true, kPlayerJoin, 2)); // default join_serial == 0
            pump_game();
            const std::vector<std::pair<std::string, uint32_t>> expect = {
                {"l_sync:1", 10u},
                {"j_sync:1", 11u},
                {"j_sync:2", 0u},
                {"j_game:1", 11u},
                {"j_game:2", 0u},
            };
            CHECK(s_ser_log == expect);
        }

        fanout() = saved_f;
        state() = saved_s;
    }
    fanout() = saved;
    table() = saved_table;
}

// ---------------------------------------------------------------- C3
using namespace busy_model;

static Reading stand(std::vector<std::pair<uint32_t, int>> reasons, bool modal = false, bool cine = false)
{
    Reading r;
    r.time_stands = true;
    r.reasons = std::move(reasons);
    r.modal_window = modal;
    r.cinematic = cine;
    return r;
}

static void busy_classify()
{
    Reading menu;
    menu.menu = true;
    CHECK(classify(menu).state == State::Away && classify(menu).why == kWhyMenu);
    Reading load;
    load.loading = true;
    CHECK(classify(load).state == State::Away && (classify(load).why & kWhyLoad));
    Reading ed;
    ed.editor = true;
    ed.time_stands = true; // (an editor stands the time too: it is the editor)
    CHECK(classify(ed).state == State::Editor);
    CHECK(classify(Reading{}).state == State::None && classify(Reading{}).why == 0);
    // the explicit pauses (lane 4, 2026-11-15: Creature, Tribe, Civ, Space): the pause menu 0x4BF38A4, P 0x4BF38A8
    CHECK(classify(stand({{kReasonMenu, 1}}, true)).state == State::Paused);
    CHECK(classify(stand({{kReasonMenu, 1}}, true)).why & kWhyPauseMenu);
    CHECK(classify(stand({{kReasonKeyP, 1}})).state == State::Paused);
    // a tutorial box: the UI-modal reason with a modal window
    CHECK(classify(stand({{kReasonModal, 1}}, true)).state == State::Paused);
    // the game's own stands are no pause: the Tribe entry (0x4BF38A7 without a window, BUG-0313), a caption's cinematic
    // pause
    Classified entry = classify(stand({{kReasonModal, 1}}));
    CHECK(entry.state == State::None && (entry.why & kWhyCaption));
    CHECK(classify(stand({{kReasonCine1, 1}}, false, true)).state == State::None);
    CHECK(classify(stand({{kReasonModal, 1}, {kReasonCine2, 1}}, true, true)).state == State::None); // the host's caption
    // the Sporepedia (lane 4: 0x4BF38A6, flags 1) is a pause; the same reason while an editor is coming is not
    CHECK(classify(stand({{kReasonEditor, 1}})).state == State::Paused);
    CHECK(classify(stand({{kReasonEditor, 1}})).why & kWhySporepedia);
    Reading coming = stand({{kReasonEditor, 1}});
    coming.editor_coming = true;
    CHECK(classify(coming).state == State::None && (classify(coming).why & kWhyCaption));
    // Cell (lane 4, 2026-11-15): its pause menu sets no time manager reason; its window is the sign
    Reading cell;
    cell.pause_menu_window = true;
    CHECK(classify(cell).state == State::Paused && classify(cell).why == kWhyPauseMenu);
    // P under a caption is still the player's pause
    CHECK(classify(stand({{kReasonCine1, 1}, {kReasonKeyP, 1}}, false, true)).state == State::Paused);
    // BUG-1217: the host's own save stands its game (the write, the "game saved" box): neither a caption nor a pause
    Reading save = stand({{kReasonModal, 1}}, true);
    save.saving = true;
    CHECK(classify(save).state == State::None && classify(save).why == 0);
    Reading save_bare = stand({});
    save_bare.saving = true;
    CHECK(classify(save_bare).state == State::None && classify(save_bare).why == 0);
    save_bare.saving = false; // (the same stand without the save: the game's own, told to Tribe)
    CHECK(classify(save_bare).why & kWhyCaption);
    // the explicit pause during a save is still the player's pause (the pause menu's own Save)
    Reading save_menu = stand({{kReasonMenu, 1}});
    save_menu.saving = true;
    CHECK(classify(save_menu).state == State::Paused && classify(save_menu).why == kWhyPauseMenu);
    CHECK(std::string(state_name(State::Paused)) == "paused");
}

static void busy_codec()
{
    Msg m{1, State::Paused, (uint16_t)(kWhyKeyP | kWhyStill), 0x1654C02, 0x9652F8AD, 0x0102};
    std::vector<uint8_t> b = encode(m);
    const uint8_t golden[kMsgSize] = {0x01, 0x01, 0x48, 0x00, 0x02, 0x4C, 0x65, 0x01, 0xAD, 0xF8, 0x52, 0x96, 0x02, 0x01};
    CHECK(b.size() == kMsgSize && memcmp(b.data(), golden, kMsgSize) == 0);
    Msg d;
    CHECK(decode(b.data(), b.size(), d) && d.state == State::Paused && d.why == m.why && d.mode == m.mode &&
          d.world == m.world && d.seq == m.seq);
    std::vector<uint8_t> longer = b;
    longer.push_back(0xEE); // a newer host's tail
    CHECK(decode(longer.data(), longer.size(), d));
    CHECK(!decode(b.data(), kMsgSize - 1, d)); // short
    std::vector<uint8_t> bad = b;
    bad[1] = 9; // a state this build does not know
    CHECK(!decode(bad.data(), bad.size(), d));
    bad = b;
    bad[0] = 0;
    CHECK(!decode(bad.data(), bad.size(), d));
}

static void busy_announcer()
{
    Announcer a;
    Msg m;
    Classified none;
    CHECK(a.step(0.0, none, 1, 2, &m) && m.state == State::None && m.seq == 1); // the first state of a session
    CHECK(!a.step(0.1, none, 1, 2, &m));
    Classified p{State::Paused, kWhyPauseMenu | kWhyStill};
    CHECK(!a.step(1.0, p, 1, 2, &m));
    CHECK(!a.step(1.9, p, 1, 2, &m)); // BUG-1086's second: a frame's stand is not told
    CHECK(a.step(2.05, p, 1, 2, &m) && m.state == State::Paused && m.seq == 2);
    CHECK(a.step(2.1, none, 1, 2, &m) && m.state == State::None); // the end at once
    // a short pause (0.5 s) is never told
    CHECK(!a.step(3.0, p, 1, 2, &m));
    CHECK(!a.step(3.5, none, 1, 2, &m));
    // an editor at once (the guests keep their own 4 s wait)
    CHECK(a.step(4.0, Classified{State::Editor, 0}, 0x1654C04, 2, &m) && m.state == State::Editor && m.mode == 0x1654C04);
    // BUG-1802: mode change (Civ City Planner -> Building Editor) must emit even if state & why are identical
    CHECK(a.step(4.1, Classified{State::Editor, 0}, 0xDBDBA1, 2, &m) && m.state == State::Editor && m.mode == 0xDBDBA1);
    CHECK(!a.step(4.2, Classified{State::Editor, 0}, 0xDBDBA1, 2, &m));
    // BUG-1802: classify() tags in-stage planner with kWhyPlanner
    {
        Reading pr;
        pr.mode = 0x1654C04;
        pr.editor = true;
        pr.planner = true;
        Classified pc = classify(pr);
        CHECK(pc.state == State::Editor && (pc.why & kWhyPlanner) != 0);
        CHECK(a.step(4.3, pc, 0x1654C04, 2, &m) && m.mode == 0x1654C04 && (m.why & kWhyPlanner) != 0);
    }
    // a guest that joins now gets the state as last told
    Msg j = a.current(1, 2);
    CHECK(j.state == State::Editor && j.seq == a.seq);
    a.reset();
    CHECK(a.step(5.0, none, 1, 2, &m) && m.seq == 1);
}

static std::vector<uint8_t> msg_bytes(State s, uint16_t seq, uint16_t why = 0)
{
    return encode(Msg{1, s, why, 0x1654C02, 7, seq});
}

// BUG-1419 (PR #216 by IltonBJSilva): the host tells "an editor's load is coming" at once (no debounce), and a guest waits longer for a
// host whose last told state is such a stand; the next state is told as usual
static void busy_long_wait()
{
    Announcer a;
    Msg m;
    CHECK(a.step(0.0, Classified{}, 0x1654C02, 7, &m) && m.seq == 1);
    Msg lw = a.announce({State::Editor, (uint16_t)kWhyLongWait}, 0x1654C02, 7);
    CHECK(lw.seq == 2 && lw.state == State::Editor && (lw.why & kWhyLongWait) && a.sent.state == State::Editor);
    // the editor is open a frame later (why 0): told, a newer seq
    Classified ed{State::Editor, 0};
    CHECK(a.step(1.0, ed, 0xDBDBA1, 7, &m) && m.seq == 3 && m.why == 0);
    CHECK(!a.step(1.1, ed, 0xDBDBA1, 7, &m)); // nothing new
    std::vector<uint8_t> b = encode(lw);
    Msg d;
    CHECK(decode(b.data(), b.size(), d) && (d.why & kWhyLongWait));
    // the guest's timeout
    CHECK(guest_timeout_ms(false, lw, 30000) == 30000); // nothing heard (an older host): the session's own
    CHECK(guest_timeout_ms(true, lw, 30000) == kLongWaitMs);
    CHECK(guest_timeout_ms(true, Msg{1, State::Editor, 0, 0, 0, 3}, 30000) == kLongWaitMs);
    CHECK(guest_timeout_ms(true, Msg{1, State::Away, (uint16_t)kWhyLoad, 0, 0, 4}, 30000) == kLongWaitMs);
    CHECK(guest_timeout_ms(true, Msg{1, State::Away, (uint16_t)kWhyMenu, 0, 0, 4}, 30000) == 30000);
    CHECK(guest_timeout_ms(true, Msg{1, State::Paused, (uint16_t)kWhyPauseMenu, 0, 0, 5}, 30000) == 30000);
    CHECK(guest_timeout_ms(true, Msg{1, State::None, 0, 0, 0, 6}, 30000) == 30000);
    CHECK(kLongWaitMs >= 120000); // longer than the 51.8 s seen (PR #216) with room
}

static void busy_host_view()
{
    HostView v;
    Fallback none;
    // decision 1: a guest's pause stops nobody: a busy message from a guest (id 2) is not taken
    auto g = msg_bytes(State::Paused, 1);
    CHECK(!v.on_message(2, g.data(), g.size()) && !v.heard && v.dropped == 1);
    // the host's pause: at once (the host held it 1 s)
    auto p = msg_bytes(State::Paused, 1, kWhyPauseMenu);
    CHECK(v.on_message(0, p.data(), p.size()));
    Edge e = v.step(10.0, none);
    CHECK(e.changed() && e.to == State::Paused);
    CHECK(note(e, "Alice", Act::Wait) == "Alice paused the game: yours waits until Alice goes on");
    // an older seq (reordered after a newer) is dropped
    auto old = msg_bytes(State::None, 0);
    CHECK(!v.on_message(0, old.data(), old.size()));
    auto go = msg_bytes(State::None, 2);
    CHECK(v.on_message(0, go.data(), go.size()));
    e = v.step(10.1, none);
    CHECK(e.from == State::Paused && e.to == State::None && note(e, "Alice", Act::On) == "Alice (host) goes on: so does your game");
    // the host's editor: after the 4 s of 0.7.14 (a vote's shared editor opening here a moment later is not away)
    auto ed = msg_bytes(State::Editor, 3);
    v.on_message(0, ed.data(), ed.size());
    CHECK(!v.step(11.0, none).changed());
    CHECK(!v.step(14.9, none).changed());
    e = v.step(15.1, none);
    CHECK(e.to == State::Editor && note(e, "Alice", Act::Local).find("is in an editor") != std::string::npos);
    // back: after 1 s
    auto back = msg_bytes(State::None, 4);
    v.on_message(0, back.data(), back.size());
    CHECK(!v.step(15.5, none).changed());
    e = v.step(16.6, none);
    CHECK(e.to == State::None && note(e, "Alice", Act::On) == "Alice (host) is back");

    // a 0.7.14 host (no MSG_HOST_BUSY): its PlayerState mode, as coop.cpp host_out_of_stage
    HostView o;
    Fallback menu{'m', false};
    CHECK(!o.step(0.0, menu).changed());
    CHECK(!o.step(1.4, menu).changed());
    e = o.step(1.6, menu);
    CHECK(e.to == State::Away && (e.why & kWhyMenu));
    CHECK(note(e, "Alice", Act::Local).find("left for the main menu") != std::string::npos);
    Fallback in{0, false};
    o.step(2.0, in);
    CHECK(o.step(3.1, in).to == State::None);
    // and Tribe's kind 21 (a 0.7.14 host in Tribe): its pause at once
    Fallback tp{0, true};
    CHECK(o.step(4.0, tp).to == State::Paused);
    // a passing load (3 s) is not away
    Fallback ld{'l', false};
    HostView q;
    q.step(0.0, ld);
    CHECK(!q.step(3.0, ld).changed());
    CHECK(!q.step(3.1, in).changed() && q.settled == State::None);
}

static void busy_rows()
{
    Edge paused{State::None, State::Paused, kWhyPauseMenu};
    Edge editor{State::None, State::Editor, 0};
    Edge away{State::None, State::Away, kWhyMenu};
    Edge caption{State::None, State::None, kWhyCaption};
    Edge none{State::None, State::None, 0};
    // decision 1: the host's explicit pause makes the guests wait in every stage ...
    for (int s = 0; s < stage_epoch::kStages; s++) {
        CHECK(act(s, paused, false) == Act::Wait);
        // ... but not in Rivals mode
        CHECK(act(s, paused, true) == Act::On);
        CHECK(act(s, none, false) == Act::On);
    }
    // host away / editor stay their own state: the guest plays on alone (Cell, Creature, Tribe, Civ: BUG-0151 /
    // BUG-0130 / BUG-0205); Space's modules keep their own rules
    for (int s = 0; s < 4; s++) {
        CHECK(act(s, editor, false) == Act::Local);
        CHECK(act(s, away, false) == Act::Local);
        CHECK(act(s, editor, true) == Act::Local);
    }
    CHECK(act(4, editor, false) == Act::On && act(4, away, false) == Act::On);
    // the game's own stand (a caption): Tribe waits as since BUG-1086, the others play on; Rivals never waits
    for (int s = 0; s < stage_epoch::kStages; s++)
        CHECK(act(s, caption, false) == (s == 2 ? Act::Wait : Act::On));
    CHECK(act(2, caption, true) == Act::On);
    // no stage (a menu of this guest): nothing
    CHECK(act(-1, paused, false) == Act::On && act(7, paused, false) == Act::On);
    // the held commands: Tribe and Civ (BUG-0693), Civ says the command waits
    CHECK(row_of(2)->hold_cmds && row_of(3)->hold_cmds && !row_of(0)->hold_cmds && !row_of(1)->hold_cmds);
    CHECK(row_of(3)->say_cmd_waits && !row_of(2)->say_cmd_waits);
    CHECK(std::string(row_of(4)->name) == "space");
    // BUG-1636: Space guests are not frozen by host UI modals, Colony Planner, or Sporepedia
    CHECK(space_hold_allowed(kWhyKeyP, true));
    CHECK(space_hold_allowed(kWhyPauseMenu, true));
    CHECK(!space_hold_allowed(kWhyModal, true));
    CHECK(!space_hold_allowed(kWhySporepedia, true));
    CHECK(space_hold_allowed(kWhyModal, false));
}

static void busy_pump()
{
    const Row& tribe = *row_of(2);
    const Row& civ = *row_of(3);
    const Row& cell = *row_of(0);
    HeldPump p;
    uint8_t cmd[3] = {1, 2, 3};
    CHECK(!p.hold(cell, 1, cmd, 3, 0xAA, 0.0)); // a row that does not hold: dropped as before
    CHECK(p.hold(tribe, 1, cmd, 3, 0xAA, 0.0) && p.hold(tribe, 2, cmd, 3, 0xAA, 0.1) && p.hold(tribe, 1, cmd, 2, 0xBB, 0.2));
    CHECK(p.held_of(1) == 2);
    std::vector<uint8_t> ran;
    auto run = [&](const net::HeldCommands::Cmd& c) { ran.push_back(c.from); };
    CHECK(p.tick(tribe, false, 0xAA, 1.0, run) == 0); // the stage does not run
    size_t early = 0;
    for (double t = 10.0; t < 12.95; t += 0.1) // it just came back: it settles kSettle s first (a tick per frame)
        early += p.tick(tribe, true, 0xAA, t, run);
    CHECK(early == 0);
    CHECK(p.tick(tribe, true, 0xAA, 13.1, run) == 2); // the two of this world; the one of another save is dropped
    CHECK(ran.size() == 2 && p.q.dropped == 1 && p.q.q.empty());
    // a gap of more than 1 s in the stage's ticks is a new settle (an editor visit in between)
    p.hold(tribe, 3, cmd, 3, 0xAA, 13.2);
    CHECK(p.tick(tribe, true, 0xAA, 20.0, run) == 0);
    // a leaver's held commands go with it (player_life.h)
    p.forget(3);
    CHECK(p.q.q.empty());
    // the guest's note: Civ only, at most every 5 s
    HeldPump g;
    CHECK(g.say_due(civ, 0.0) && !g.say_due(civ, 4.0) && g.say_due(civ, 5.1));
    CHECK(!g.say_due(tribe, 100.0));
}

// BUG-1336: the first Creature editor's vote after Cell waits for a guest whose arrival is quick (lab times: the host
// saves for the share ~2 s after the vote's start, a normal link sends the world in ~1 s, the guest loads it in ~5 s)
static void arrival_wait()
{
    using arrival_rule::waits_for;
    CHECK(waits_for(false, true, 0.1, 1e9));   // the vote starts before the host has asked for the share
    CHECK(waits_for(false, true, 4.0, 2.0));   // the share is being saved / sent
    CHECK(waits_for(false, false, 6.0, 4.0));  // acknowledged: the guest loads the world
    CHECK(waits_for(false, false, 30.0, 35.0));
    CHECK(!waits_for(false, true, 8.5, 6.0));  // BUG-1245: a slow link still sending after 8 s: not waited for
    CHECK(!waits_for(false, false, 45.0, 50.0)); // the world long out and no arrival: not waited for
    CHECK(!waits_for(false, false, 1.0, 1e9)); // no share at all (another world): not waited for
    CHECK(!waits_for(true, true, 0.1, 1e9));   // BUG-1239: in its own editor
    printf("  arrival_wait ok\n");
}

static void world_load_dispatch()
{
    share_logic::LoadDispatch loads;
    CHECK(!loads.pending() && !loads.cancel_share() && !loads.take(0));
    auto host = loads.post(true);
    CHECK(loads.pending() && loads.cancel_share() && !loads.pending());
    CHECK(!loads.take(host)); // Leave before the outside-frame callback
    auto local = loads.post(false);
    CHECK(!loads.cancel_share() && loads.pending()); // the player's own load survives Leave
    CHECK(!loads.take(host) && loads.take(local) && !loads.take(local));
    auto older = loads.post(true);
    auto newer = loads.post(true);
    CHECK(!loads.take(older) && loads.pending() && loads.take(newer));
    auto before_editor = loads.post(false);
    loads.supersede(); // another request must settle after the editor first
    CHECK(!loads.pending() && !loads.take(before_editor));
}

// ---------------------------------------------------------------- BUG-1434: the files of a share of one planet
struct ShareFile {
    std::string rel;
};
static void share_one_planet()
{
    using namespace share_logic;
    CHECK(is_planet("Szaros.spo") && is_planet("old.SPO") && !is_planet("snapshot.spo") && !is_planet("Snapshot.SPO"));
    CHECK(!is_planet("stars.db") && !is_planet("GGEUserData.dat") && !is_planet("sub/x.spo") && !is_planet(".spo"));
    CHECK(left_out("Afrincsia.spo", "Szaros.spo") && !left_out("szaros.SPO", "Szaros.spo"));
    CHECK(!left_out("snapshot.spo", "Szaros.spo") && !left_out("lastSave.pld", "Szaros.spo"));
    // the report's slot: the played planet, two old ones and the galaxy's files
    std::vector<ShareFile> f = {{"stars.db"}, {"Afrincsia.spo"}, {"planetRecords.pkp"}, {"Szaros.spo"},
                                {"GGEUserData.dat"}, {"snapshot.spo"}, {"Old.spo"}, {"lastSave.pld"}};
    CHECK(keep_played(f, "Szaros.spo") == 2);
    CHECK(f.size() == 6);
    bool played = false, old = false;
    for (auto& x : f) {
        played |= x.rel == "Szaros.spo";
        old |= x.rel == "Afrincsia.spo" || x.rel == "Old.spo";
    }
    CHECK(played && !old);
    // the played planet not in the list (a menu share, a planet not saved yet): the slot goes as it is
    std::vector<ShareFile> g = {{"stars.db"}, {"A.spo"}, {"B.spo"}};
    CHECK(keep_played(g, "C.spo") == 0 && g.size() == 3);
    CHECK(keep_played(g, "SaveGame") == 0 && keep_played(g, "") == 0 && g.size() == 3);
    // only to a guest with the world family 1.1 or newer and the same rev (an older guest: the whole slot)
    CHECK(peer_takes_one(true, true, 1, 1, 1) && peer_takes_one(true, true, 1, 2, 1));
    CHECK(!peer_takes_one(true, true, 1, 0, 1) && !peer_takes_one(false, false, 0, 0, 1) && !peer_takes_one(true, false, 0, 0, 1));
    CHECK(!peer_takes_one(true, true, 2, 1, 1));
    // the copy notice: a copy of one planet has no old planets
    CHECK(other_planets({"Szaros.spo", "stars.db", "snapshot.spo"}, "Szaros") == 0);
    CHECK(other_planets({"Szaros.spo", "Afrincsia.spo", "Old.spo"}, "Szaros") == 2);
    // BUG-1537: queued world load waits while minimized or D3D9 device lost / resetting
    CHECK(load_device_blocker(true, false, false, false, true, 10.0, 0.0) == nullptr);
    CHECK(load_device_blocker(true, true, false, false, true, 10.0, 0.0) != nullptr);
    CHECK(load_device_blocker(true, false, true, false, true, 10.0, 0.0) != nullptr);
    CHECK(load_device_blocker(true, false, false, true, true, 10.0, 0.0) != nullptr);
    CHECK(load_device_blocker(true, false, false, false, false, 10.0, 0.0) != nullptr);
    CHECK(load_device_blocker(true, false, false, false, true, 10.5, 10.0) != nullptr);
    CHECK(load_device_blocker(true, false, false, false, true, 12.0, 10.0) == nullptr);
    CHECK(load_device_blocker(false, true, true, true, false, 10.5, 10.0) == nullptr);
}

// BUG-1261: Creature interactive ornament fade-out and kGone sync rules (worldobj_orn.h)
static void ornament_fade_rules()
{
    using namespace wobj_orn;
    // Flag bit decoding (+0x238: bit 0 blocks Update, bit 1 fading, bit 2 hide instead of destroy)
    CHECK(!flags_fading_to_destroy(0u));
    CHECK(flags_fading_to_destroy(2u));
    CHECK(!flags_fading_to_destroy(3u)); // bit 0 set: Update skips fade
    CHECK(!flags_fading_to_destroy(6u)); // bit 2 set: hide mode, not destroy
    CHECK(flags_fading_to_destroy(0x102u));

    // State encoding (fix on vs off, wire-compatible with 0.7.15 bit 0)
    CHECK(encode_state(false, 0u, true) == 0u);
    CHECK(encode_state(true, 0u, true) == kUsed);
    CHECK(encode_state(false, 2u, true) == kFading);
    CHECK(encode_state(true, 2u, true) == (kUsed | kFading));
    CHECK(encode_state(true, 2u, false) == kUsed);
    CHECK(encode_state(false, 2u, false) == 0u);

    // Non-fading use (coop.wobj use without fade, wobj_ornament / wobj_ornament_model tests): never fades
    {
        Plan p = apply_plan(0u, kUsed, true);
        CHECK(p.use && !p.fade && behind(0u, kUsed, true));
        CHECK(!behind(kUsed, kUsed, true));
        CHECK(acted(0u, kUsed, 0u, true));
        CHECK(!acted(kUsed, kUsed, 0u, true));
    }

    // Real host dig (kUsed | kFading): guest runs use + fade once, never restarts fade
    {
        Plan p = apply_plan(0u, kUsed | kFading, true);
        CHECK(p.use && p.fade && behind(0u, kUsed | kFading, true));
        Plan p2 = apply_plan(kUsed, kUsed | kFading, true);
        CHECK(!p2.use && p2.fade && behind(kUsed, kUsed | kFading, true));
        CHECK(!behind(kUsed | kFading, kUsed | kFading, true));
        CHECK(!behind(kUsed | kFading, kGone, true));
        CHECK(!behind(kFading, kGone, true));
    }

    // Host TierBoneCleanup on-screen (kFading without kUsed): guest marks unclickable + fades, no echo back to host
    {
        Plan p = apply_plan(0u, kFading, true);
        CHECK(p.use && p.fade && behind(0u, kFading, true));
        CHECK(!acted(0u, kUsed | kFading, kFading, true));
    }

    // Host kGone (far dig, TierBoneCleanup off-screen, or old 0.7.15 host): guest marks unclickable + fades once
    {
        Plan p0 = apply_plan(0u, kGone, true);
        CHECK(p0.use && p0.fade && behind(0u, kGone, true));
        Plan p1 = apply_plan(kUsed, kGone, true);
        CHECK(!p1.use && p1.fade && behind(kUsed, kGone, true));
        // Switch off (0.7.15 behavior): kGone and kFading are ignored
        Plan off0 = apply_plan(0u, kGone, false);
        CHECK(!off0.use && !off0.fade && !behind(0u, kGone, false));
        Plan off1 = apply_plan(kUsed, kUsed | kFading, false);
        CHECK(!off1.use && !off1.fade && !behind(kUsed, kUsed | kFading, false));
    }

    // Real guest dig -> host act (including mid-dig Update -> Exit split and gone_acted fallback)
    {
        CHECK(acted(0u, kUsed | kFading, 0u, true));
        CHECK(acted(kUsed, kUsed | kFading, kUsed, true));
        CHECK(acted(kUsed | kFading, kUsed | kFading, kUsed, true));
        CHECK(!acted(kUsed | kFading, kUsed | kFading, kUsed | kFading, true));
        CHECK(acted(kUsed | kFading, kGone, kUsed, true));
        CHECK(!acted(0u, kGone, 0u, true));
        CHECK(!acted(kUsed, kGone, kUsed, true));
        CHECK(!acted(kUsed | kFading, kGone, kUsed, false));
    }

    // Invariant: behind(l, r, f) == (apply_plan(l, r, f).use || apply_plan(l, r, f).fade)
    const bool fixes[] = {false, true};
    const uint32_t locals[] = {0u, kUsed, kFading, kUsed | kFading};
    const uint32_t remotes[] = {0u, kUsed, kFading, kUsed | kFading, kGone};
    for (bool fix : fixes)
        for (uint32_t l : locals)
            for (uint32_t r : remotes) {
                Plan p = apply_plan(l, r, fix);
                CHECK(behind(l, r, fix) == (p.use || p.fade));
            }
    // the review's fixes (0.7.17): kGone only from a host of kFadeMinor, kGoneSettleS after it was away
    CHECK(gone_trusted(true, true, 100.0, 80.0));
    CHECK(!gone_trusted(true, true, 100.0, 95.0));
    CHECK(!gone_trusted(true, false, 100.0, 0.0));
    CHECK(!gone_trusted(false, true, 100.0, 0.0));
    // a guest under an old host reports uses only (acted called with fade_fix && host_new == false)
    CHECK(!acted(0u, kFading, 0u, false) && acted(0u, kUsed | kFading, 0u, false) && !acted(kUsed | kFading, kGone, kUsed, false));
    printf("  ornament_fade_rules ok\n");
}



// ---------------------------------------------------------------- WP-K1 (captain_logic.h): the per-player captain
static void be32(std::vector<uint8_t>& v, uint32_t x)
{
    for (int i = 3; i >= 0; i--)
        v.push_back((uint8_t)(x >> (8 * i)));
}
static void prop_head(std::vector<uint8_t>& v, uint32_t id, uint16_t type, uint16_t flags)
{
    be32(v, id);
    v.push_back((uint8_t)(type >> 8)), v.push_back((uint8_t)type);
    v.push_back((uint8_t)(flags >> 8)), v.push_back((uint8_t)flags);
}
// a captain's list as the game writes one: the item config (a key), the newer version link (a key), the name
// (string16), an array of unlocked item keys, a bool
static std::vector<uint8_t> captain_list(bool parent, bool newer)
{
    std::vector<uint8_t> v;
    be32(v, (parent ? 0x80000000u : 0u) | (newer ? 5u : 4u));
    if (parent)
        for (int i = 0; i < 3; i++)
            be32(v, 0x11111111u * (i + 1));
    prop_head(v, captain::kPropItems, 0x20, 0);
    for (int i = 0; i < 4; i++)
        be32(v, 0xA0 + i);
    if (newer) {
        prop_head(v, captain::kPropNewer, 0x20, 0);
        for (int i = 0; i < 4; i++)
            be32(v, 0xB0 + i);
    }
    prop_head(v, 0x75ED3A1C, 0x13, 0);
    be32(v, 3);
    for (char c : std::string("Bob"))
        v.push_back(0), v.push_back((uint8_t)c);
    prop_head(v, 0xBEAC70B6, 0x20, 0x30); // an array of 2 keys, item size 16
    be32(v, 2);
    be32(v, 16);
    for (int i = 0; i < 8; i++)
        be32(v, 0xC0 + i);
    prop_head(v, 0xC54C543B, 0x01, 0);
    v.push_back(1);
    return v;
}
static void captain_rules()
{
    using namespace captain;
    CHECK(prop_group(0x40626200u) == 0x4062E500u && is_prop_key(kPropType, 0x4062E500u) && !is_prop_key(kPropType, 0x40626200u));
    // the copy's key: 0x7A line, never 0x7A000000, the same on every game, another per owner and content
    CHECK(is_copy(copy_instance(1, 0x12345678)) && copy_instance(1, 0x12345678) == copy_instance(1, 0x12345678));
    CHECK(copy_instance(1, 0x12345678) != copy_instance(2, 0x12345678) && copy_instance(1, 1) != copy_instance(1, 2));
    CHECK(!is_copy(0x7C123456) && !is_copy(0x7A000000));
    for (bool parent : {false, true}) {
        std::vector<uint8_t> in = captain_list(parent, true), out;
        PropScan s;
        CHECK(strip_prop(in, kPropNewer, out, &s) && s.dropped && s.items && !s.newer && s.count == 4);
        CHECK(out.size() == in.size() - 24 && (out[0] & 0x80) == (parent ? 0x80 : 0) && out[3] == 4);
        std::vector<uint8_t> again;
        PropScan s2;
        CHECK(strip_prop(out, kPropNewer, again, &s2) && again == out && !s2.dropped && s2.items); // nothing more to drop
        std::vector<uint8_t> same;
        CHECK(strip_prop(in, 0, same) && same == in); // drop nothing: the bytes as they were
    }
    std::vector<uint8_t> out;
    std::vector<uint8_t> plain = captain_list(false, false);
    PropScan s;
    CHECK(strip_prop(plain, kPropNewer, out, &s) && !s.dropped && s.items);
    // bytes this code does not take: cut, a byte too many, type 0x11, flags 0x40, a huge count, a string past the end
    std::vector<uint8_t> cut(plain.begin(), plain.end() - 1), more = plain;
    more.push_back(0);
    CHECK(!strip_prop(cut, kPropNewer, out) && out.empty() && !strip_prop(more, kPropNewer, out));
    std::vector<uint8_t> bad;
    be32(bad, 1);
    prop_head(bad, 1, 0x11, 0);
    CHECK(!strip_prop(bad, 0, out));
    bad.clear();
    be32(bad, 1);
    prop_head(bad, 1, 0x09, 0x40);
    be32(bad, 0);
    CHECK(!strip_prop(bad, 0, out));
    bad.clear();
    be32(bad, 5000);
    CHECK(!strip_prop(bad, 0, out));
    bad.clear();
    be32(bad, 1);
    prop_head(bad, 1, 0x12, 0);
    be32(bad, 1000);
    CHECK(!strip_prop(bad, 0, out) && !strip_prop({}, 0, out));
    // BUG-1279: what a guest does with the host captain's list
    CHECK(host_prop(true, 7, false, 0, false, false) == HostProp::kRegister);
    CHECK(host_prop(true, 7, true, 7, true, true) == HostProp::kSame);
    CHECK(host_prop(true, 8, true, 7, true, false) == HostProp::kRegister); // a newer list of ours
    CHECK(host_prop(true, 7, false, 0, true, false) == HostProp::kSkipOwn);  // its own list of that key
    CHECK(host_prop(true, 7, false, 0, false, true) == HostProp::kSkipOwn);  // its own creation of that id (BUG-0278)
    CHECK(host_prop(false, 7, false, 0, false, false) == HostProp::kInvalid); // not a captain's list
    // the save guard
    CHECK(refuse_props_save(true, true, true, false, false));   // the host captain's list on a connected guest
    CHECK(!refuse_props_save(true, false, true, false, false)); // after the session: the game's
    CHECK(refuse_props_save(true, false, false, true, false));  // a creation of ours
    CHECK(!refuse_props_save(true, true, true, true, true));    // its own creation now under that id
    CHECK(!refuse_props_save(false, true, true, true, false));  // off: 0.7.16.1
    // BUG-1262: the puppet shows the copy only when baked here
    CHECK(puppet_shows_copy(true, true, 1) && !puppet_shows_copy(true, true, 0) && !puppet_shows_copy(true, true, -1));
    CHECK(!puppet_shows_copy(false, true, 1) && !puppet_shows_copy(true, false, 1));
    CHECK(captain_retry(0) == 2.0 && captain_retry(1) == 4.0 && captain_retry(3) == 16.0 && captain_retry(9) == 30.0);
    // BUG-1237: the swap waits for the bake, not longer than kWait, not without the fix
    CHECK(swap_waits(true, 0, 1.0) && swap_waits(true, -2, 3.0) && !swap_waits(true, 0, kWait));
    CHECK(!swap_waits(true, 1, 0.1) && !swap_waits(true, -1, 0.1) && !swap_waits(false, 0, 0.1));
    // BUG-1475: the own captain's steps (cur, mine, orig, want)
    CHECK(own_step(true, true, 6, 0x10, 0, 0x10, 0x20) == Own::kSet);
    CHECK(own_step(true, true, 4, 0x10, 0, 0x10, 0x20) == Own::kNone); // the world's own start first
    CHECK(own_step(false, true, 6, 0x10, 0, 0x10, 0x20) == Own::kNone && own_step(true, false, 6, 0x10, 0, 0x10, 0x20) == Own::kNone);
    CHECK(own_step(true, true, 6, 0x10, 0, 0x10, 0) == Own::kNone);     // nothing of its own
    CHECK(own_step(true, true, 6, 0, 0, 0, 0x20) == Own::kNone);        // no captain in the world: "Name Your Captain"
    CHECK(own_step(true, true, 6, 0x40, 0, 0, 0x20) == Own::kAdopt);    // the captain the player named there
    CHECK(own_step(true, true, 6, 0x20, 0x20, 0x10, 0x20) == Own::kHold);
    CHECK(own_step(true, true, 6, 0x10, 0x20, 0x10, 0x20) == Own::kSet); // the world's again: ours again
    CHECK(own_step(true, true, 6, 0, 0x20, 0x10, 0x20) == Own::kSet);
    CHECK(own_step(true, true, 6, 0x30, 0x20, 0x10, 0x20) == Own::kAdopt); // the outfitter's new captain
    CHECK(own_step(true, true, 6, 0x20, 0, 0x10, 0x20) == Own::kHold);
}

static void city_ornament_rules()
{
    using namespace wobj_corn;
    constexpr uint8_t kCiv = 4, kSpace = 8;
    // Stage activation: Space always, Civ only when civ.city_ornament is on (BUG-1456).
    CHECK(stage_active(kSpace, kCiv, true, kSpace));
    CHECK(stage_active(kSpace, kCiv, true, kCiv));
    CHECK(stage_active(kSpace, kCiv, false, kSpace));
    CHECK(!stage_active(kSpace, kCiv, false, kCiv));
    CHECK(!stage_active(0, 0, true, kCiv));

    // State encoding: variant when enabled, 0 when disabled or sentinel kGone.
    constexpr uint32_t kLamp = 0x6F8212CAu, kPlanter = 0x6F8212C8u;
    CHECK(encode_state(kLamp, true) == kLamp);
    CHECK(encode_state(kLamp, false) == 0u);
    CHECK(encode_state(0u, true) == 0u);
    CHECK(encode_state(kGone, true) == 0u);

    // Behind / model update decisions:
    // - kGone always triggers removal regardless of fix switch.
    CHECK(behind(kPlanter, kGone, true) && behind(kPlanter, kGone, false));
    CHECK(!should_set_model(kPlanter, kGone, true));
    // - Different non-zero host variant triggers SetModelKey when enabled, ignored when off.
    CHECK(behind(kPlanter, kLamp, true) && should_set_model(kPlanter, kLamp, true));
    CHECK(!behind(kPlanter, kLamp, false) && !should_set_model(kPlanter, kLamp, false));
    // - Same variant: no-op.
    CHECK(!behind(kLamp, kLamp, true) && !should_set_model(kLamp, kLamp, true));
    // - Older host sending state 0: no model overwrite (backwards compatible).
    CHECK(!behind(kPlanter, 0u, true) && !should_set_model(kPlanter, 0u, true));

    // ResourceKey builder matches SporeApp.exe 0x00E8F790 (+0x22C, 0, 0x9430ADD7).
    uint32_t key[3] = {1, 2, 3};
    model_key(kLamp, key);
    CHECK(key[0] == kLamp && key[1] == 0u && key[2] == kCityOrnGroup);
    printf("  city_ornament_rules ok\n");
}

static void deferred_bodies()
{
    using namespace game;
    DestroyQueue queue;
    DestroyPump pump;
    WorldToken token{addr(5), 10, 7};
    LiveRef proxy{addr(1), 0, 0x18EB45Eu}, local{addr(2), 13, proxy.noun}, ship{addr(3), 14, 0x18EBADCu};
    queue.entries[proxy.p] = {proxy, token, false, true};
    queue.entries[local.p] = {local, token, true, false};
    queue.entries[ship.p] = {ship, token, false, false};
    CHECK(!queue.find(proxy.p, 1)); // a queued serial of zero is not a wildcard
    CHECK(queue.cinematic_count() == 1 && queue.entries.size() == 3);
    void* members[]{local.p, proxy.p};
    void** end = members + 2;
    auto owned = [&](void* c) {
        auto* d = queue.find(c, c == local.p ? local.serial : proxy.serial);
        return d && d->proxy;
    };
    CHECK(savestrip::compact_ptr_span(members, end, owned) == 1);
    CHECK(end == members + 1 && members[0] == local.p);
    std::vector<LiveRef> bindings{ship, {ship.p, 15, ship.noun}};
    int destroyed = 0;
    auto world = [&] { return token; };
    auto drop = [&](const LiveRef& old) { forget_binding(bindings, old); };
    auto remove = [&](const LaterDestroy& d) {
        if (d.cinematic)
            return false;
        CHECK(d.ref.p == proxy.p && owned(proxy.p)); // still excluded during DestroyInstance
        ++destroyed;
        return true;
    };
    // The unload drain needs no posted callback. The old ship address is already reused.
    queue.drain(world, [&](LiveRef r) { return r.p != ship.p; }, drop, remove);
    CHECK(destroyed == 1 && queue.entries.size() == 1 && !owned(proxy.p));
    CHECK(bindings.size() == 1 && bindings.front().serial == 15);
    queue.entries[ship.p] = {ship, token, false, false};
    pump.scanned = token;
    pump.next_scan = 1.25;
    CHECK(!pump.due(token, true, 1.01) && pump.due(token, true, 1.26));
    CHECK(pump.due(token, false, 1.01));
    ++token.world_serial;
    CHECK(pump.due(token, true, 1.01));
    queue.drain(world, [](LiveRef) { return true; }, drop, remove);
    CHECK(queue.entries.empty() && destroyed == 1);
    static int detached, retired;
    queue.entries[proxy.p] = {proxy, token, true, true, [](void*) { ++detached; }};
    queue.entries[ship.p] = {ship, token, false, true, nullptr, [](void*) { ++retired; return true; }};
    for (int scan = 0; scan < 2; ++scan)
        queue.drain(world, [](LiveRef) { return true; }, drop, remove);
    CHECK(detached == 1 && retired == 1 && destroyed == 1);
    CHECK(queue.cinematic_count() == 1 && queue.entries.size() == 1);
    // baby_game can clear mpAvatar or replace it while the same cocoon proxy is still listed.
    auto live_proxy = [&](LiveRef r) { return r.p == proxy.p && r.serial == proxy.serial && r.noun == proxy.noun; };
    token.av = nullptr;
    queue.drain(world, live_proxy, drop, remove);
    CHECK(queue.find(proxy.p, proxy.serial) && queue.cinematic_count() == 1);
    token.av = addr(6);
    ++token.epoch;
    queue.drain(world, live_proxy, drop, remove);
    CHECK(owned(proxy.p) && detached == 1);
    queue.drain(world, live_proxy, drop, [&](const LaterDestroy&) { ++destroyed; return true; });
    CHECK(queue.entries.empty() && destroyed == 2);
    // Before a world serial exists, retain the conservative avatar and epoch checks.
    CHECK((WorldToken{addr(5), 10, 0} != WorldToken{nullptr, 10, 0}));
    CHECK((WorldToken{addr(5), 10, 0} != WorldToken{addr(5), 11, 0}));
    pump.queued = true;
    const auto ticket = pump.generation;
    pump.reset();
    CHECK(!pump.queued && pump.generation != ticket);
}

// Exercise the kit's real reload and unload commands with a fake DLL and task pumps.
struct SkMod {
    bool module = true;
    int generation = 1;
};

namespace sk {
static SkMod mod;
static game::DestroyQueue bodies;
static bool playing;
static uint32_t stage;
static int removed, unloads;
static std::function<void()> next_frame, outside;
static SkMod* find_mod(const std::string&) { return &mod; }
static bool ready_to_unload(SkMod*)
{
    if (bodies.blocks_unload(playing, stage))
        return false;
    bodies.drain([] { return game::WorldToken{}; }, [](auto) { return true; }, [](auto) {},
                 [](auto&) {
                     if (playing)
                         return false;
                     ++removed;
                     return true;
                 });
    return bodies.entries.empty();
}
static void unload_from(SkMod* m)
{
    ++unloads;
    m->module = false;
}
static bool mod_load(const std::string&, std::string&)
{
    mod.module = true;
    ++mod.generation;
    return true;
}
static void run_after_frames(int n, std::function<void()> f) { CHECK(n == 1); next_frame = f; }
static void run_outside_frame(std::function<void()> f) { outside = f; }
static void logf(SkMod*, int, const char*, ...) {}
} // namespace sk

#define SK_MOD_OPS_PORTABLE_ONLY
#include "../sporekit/mods.cpp"
#undef SK_MOD_OPS_PORTABLE_ONLY

static void cinematic_reload()
{
    using namespace sk;
    std::string error;
    playing = true;
    bodies.entries[addr(2)] = {{addr(2), 77, 0x18EB45E}, {}, true, true};
    CHECK(mod_reload("coop", error));
    CHECK(next_frame && !removed && !unloads && mod.generation == 1);
    for (int i = 0; i < 2 && next_frame; ++i) {
        playing = i == 0;
        std::exchange(next_frame, {})();
        CHECK(outside && !removed && !unloads);
        if (outside)
            std::exchange(outside, {})();
    }
    CHECK(removed == 1 && unloads == 1 && mod.generation == 2 && !next_frame);
    CHECK(mod_reload("coop", error) && mod.generation == 3);
    CHECK(mod_unload("coop", error) && !mod.module && unloads == 3);
    CHECK(!mod_unload("coop", error));
    CHECK(mod_reload("coop", error) && mod.module && mod.generation == 4);
    playing = true;
    bodies.entries[addr(3)] = {{addr(3), 78, 0x18EB45E}, {}, true, true};
    CHECK(mod_reload("coop", error) && mod_unload("coop", error));
    CHECK(next_frame && mod.module && unloads == 3);
    playing = false;
    if (next_frame)
        std::exchange(next_frame, {})();
    if (outside)
        std::exchange(outside, {})();
    CHECK(removed == 2 && !mod.module && unloads == 4 && !next_frame);

    // A manual reload can complete between two deferred requests for different images.
    CHECK(mod_reload("coop", error));
    playing = true;
    bodies.entries[addr(4)] = {{addr(4), 79, 0x18EB45E}, {}, true, true};
    CHECK(mod_reload("coop", error));
    auto stale = std::exchange(next_frame, {});
    playing = false;
    CHECK(mod_reload("coop", error) && mod.generation == 6);
    playing = true;
    bodies.entries[addr(5)] = {{addr(5), 80, 0x18EB45E}, {}, true, true};
    CHECK(mod_unload("coop", error));
    playing = false;
    if (stale)
        stale();
    if (outside)
        std::exchange(outside, {})();
    CHECK(mod.module && mod.generation == 6);
    if (next_frame)
        std::exchange(next_frame, {})();
    if (outside)
        std::exchange(outside, {})();
    CHECK(!mod.module && removed == 4 && unloads == 6);

    // The Tribe epic is still live. Only epic_session_end would queue it.
    CHECK(mod_reload("coop", error) && bodies.entries.empty());
    stage = stage_epoch::kTribe;
    playing = true;
    CHECK(mod_reload("coop", error));
    CHECK(next_frame && unloads == 6 && mod.generation == 7);
    playing = false;
    if (next_frame)
        std::exchange(next_frame, {})();
    if (outside)
        std::exchange(outside, {})();
    CHECK(!next_frame && unloads == 7 && mod.generation == 8);
    CHECK(!bodies.blocks_unload(true, stage_epoch::kCiv));
    CHECK(bodies.blocks_unload(true, stage_epoch::kCreature));
    bodies.entries[addr(3)] = {{addr(3), 78, 0x18EB45E}, {}, true, true};
    CHECK(bodies.blocks_unload(true, stage_epoch::kCiv));
    bodies.entries.clear();
}

static void frame_probe()
{
    static bool present;
    static int queries;
    SkHost host{};
    host.inside_frame = []() -> int { ++queries; return present; };
    host.size = offsetof(SkHost, inside_frame); // old ABI 1
    host.ui_winproc = [](SkMod*, SkUiMsgFn, void*, int) -> void* { return nullptr; };
    CHECK(sk_host_has(&host, ui_winproc)); // Native UI and F9 on the old ABI.
    CHECK(!sk_inside_frame(&host) && !queries);
    host.size = 204; // Original i686 prefix. Never read the tail, even on a wider test host.
    CHECK(!sk_inside_frame(&host) && !queries);
    {
        SkFrameScope frame;
        CHECK(sk_inside_frame(&host) && !queries);
        { SkFrameScope nested; }
        CHECK(sk_inside_frame(&host) && !queries);
    }
    int brain = 4, posse = 3, refreshes = 0;
    bool button = true;
    auto refresh = [&](int previous) {
        CHECK(previous != brain);
        posse = std::min(brain, 3);
        button = brain >= 4;
        ++refreshes;
        return true;
    };
    using game::BrainRefresh;
    CHECK(game::apply_brain_level(brain, 1, sk_inside_frame(&host), BrainRefresh::Immediate, refresh));
    CHECK(brain == 1 && posse == 1 && !button && refreshes == 1);
    CHECK(!game::apply_brain_level(brain, 4, true, BrainRefresh::Immediate, refresh));
    CHECK(brain == 1 && refreshes == 1);
    CHECK(game::apply_brain_level(brain, 4, false, BrainRefresh::Immediate, refresh));
    CHECK(brain == 4 && posse == 3 && button && refreshes == 2);
    CHECK(!game::apply_brain_level(brain, 2, false, BrainRefresh::Immediate, [](int) { return false; }));
    CHECK(brain == 4); // Handoff must still see the old level when the UI is not ready.
    CHECK(game::apply_brain_level(brain, 2, true, BrainRefresh::GuestRestore, refresh));
    CHECK(brain == 2 && refreshes == 2); // Guest restore queues its own refresh.
    host.size = sizeof(host);
    CHECK(!sk_inside_frame(&host) && queries == 1);
    present = true; // command pump, before the mod enters a LiveScope
    CHECK(sk_inside_frame(&host) && queries == 2);
    host.inside_frame = nullptr;
    CHECK(!sk_inside_frame(&host));
}

static void fields_host_cache_expiry_bug2137()
{
    // BUG-2137: host field snapshot cache must prune expired serial-keyed values at a bounded cadence
    // after all kinds while preserving full 32-bit serial matching and exact 4-second refresh semantics.
    struct RunResult {
        std::vector<uint8_t> wire_bytes;
        size_t packets = 0;
        size_t final_entries_p1 = 0;
        size_t peak_entries_p1 = 0;
        size_t prune_sweeps = 0;
        size_t pruned_entries = 0;
        double elapsed_ms = 0.0;
    };

    // Unpruned reference model (exact legacy wire behavior) to prove byte-for-byte wire equivalence.
    auto run_ref = [](bool churn, int passes) -> RunResult {
        std::map<uint8_t, fields::HostSentCache::PlayerMap> sent_by_player;
        RunResult out;
        const uint8_t guests[3] = {1, 2, 3};
        for (int pass = 0; pass < passes; ++pass) {
            const double now = 1.0 + fields::kSendEvery * pass;
            const uint32_t base_serial = churn ? (uint32_t(pass) << 16) : 0u;
            wobj::ScaleCensus census;
            std::vector<uint32_t> serials(56);
            for (int i = 0; i < 56; ++i) {
                serials[i] = base_serial + uint32_t(i);
                census.observe(uint16_t(serials[i]));
            }
            for (uint8_t pid : guests) {
                auto& sent = sent_by_player[pid];
                wobj::ScaleRows scales(fields::K_CIV_CITIZEN, fields::F_SCALE);
                for (uint32_t ser : serials) {
                    const float v = 1.0f;
                    const uint64_t k = fields::sent_key(ser, fields::K_CIV_CITIZEN, fields::F_SCALE);
                    auto it = sent.find(k);
                    const bool need = it == sent.end() || now - it->second.t >= fields::kRefresh ||
                                      fields_wire::differs(it->second.v, v, 0.02f * 0.5f);
                    if (!need)
                        continue;
                    scales.append(ser, v, census);
                    sent[k] = {v, now};
                }
                auto emit = [&](const fields_wire::Batch& rows) {
                    if (rows.ids.empty())
                        return;
                    for (auto& w : fields_wire::encode(rows)) {
                        out.packets++;
                        out.wire_bytes.insert(out.wire_bytes.end(), w.data.begin(), w.data.end());
                    }
                };
                emit(scales.normal);
                emit(scales.collisions);
            }
        }
        out.final_entries_p1 = sent_by_player[1].size();
        return out;
    };

    auto run_prod = [](bool churn, int passes) -> RunResult {
        fields::HostSentCache cache;
        RunResult out;
        const uint8_t guests[3] = {1, 2, 3};
        const auto t0 = std::chrono::steady_clock::now();
        for (int pass = 0; pass < passes; ++pass) {
            const double now = 1.0 + fields::kSendEvery * pass;
            const uint32_t base_serial = churn ? (uint32_t(pass) << 16) : 0u;
            wobj::ScaleCensus census;
            std::vector<uint32_t> serials(56);
            for (int i = 0; i < 56; ++i) {
                serials[i] = base_serial + uint32_t(i);
                census.observe(uint16_t(serials[i]));
            }
            for (uint8_t pid : guests) {
                auto& sent = cache.by_player[pid];
                wobj::ScaleRows scales(fields::K_CIV_CITIZEN, fields::F_SCALE);
                for (uint32_t ser : serials) {
                    const float v = 1.0f;
                    if (!fields::HostSentCache::field_needs_send(sent, ser, fields::K_CIV_CITIZEN, fields::F_SCALE,
                                                                 v, 0.02f, now))
                        continue;
                    scales.append(ser, v, census);
                    fields::HostSentCache::record_field(sent, ser, fields::K_CIV_CITIZEN, fields::F_SCALE, v, now);
                }
                auto emit = [&](const fields_wire::Batch& rows) {
                    if (rows.ids.empty())
                        return;
                    for (auto& w : fields_wire::encode(rows)) {
                        out.packets++;
                        out.wire_bytes.insert(out.wire_bytes.end(), w.data.begin(), w.data.end());
                    }
                };
                emit(scales.normal);
                emit(scales.collisions);
            }
            cache.finish_tick(now, [&](uint8_t pid) { return pid >= 1 && pid <= 3; });
            const size_t n1 = cache.player_entries(1);
            if (n1 > out.peak_entries_p1)
                out.peak_entries_p1 = n1;
        }
        const auto t1 = std::chrono::steady_clock::now();
        out.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        out.final_entries_p1 = cache.player_entries(1);
        out.prune_sweeps = cache.prune_sweeps;
        out.pruned_entries = cache.pruned_entries;
        return out;
    };

    // 1) Adjacent control: 56 stable objects over 600 passes (300 s), including 4-second periodic refreshes.
    const auto stable_ref = run_ref(false, 600);
    const auto stable_prod = run_prod(false, 600);
    CHECK(stable_prod.wire_bytes == stable_ref.wire_bytes);
    CHECK(stable_prod.packets == stable_ref.packets);
    CHECK(stable_prod.final_entries_p1 == 56);
    CHECK(stable_prod.peak_entries_p1 == 56);

    // 2) Regression: 56 churning objects (high 16 serial bits increment every 0.5 s) over 600 passes.
    //    Retained entries must plateau instead of growing to 56 * 600 = 33,600 per guest, while emitting
    //    the exact same bytes as the unpruned reference.
    const auto churn_ref = run_ref(true, 600);
    const auto churn_prod = run_prod(true, 600);
    CHECK(churn_ref.final_entries_p1 == 33600);
    CHECK(churn_prod.wire_bytes == churn_ref.wire_bytes);
    CHECK(churn_prod.packets == churn_ref.packets);
    CHECK(churn_prod.final_entries_p1 <= 896);
    CHECK(churn_prod.peak_entries_p1 <= 896);
    CHECK(churn_prod.prune_sweeps >= 70 && churn_prod.prune_sweeps <= 80);
    CHECK(churn_prod.pruned_entries > 0);
    printf("  fields_host_cache_bug2137: stable(entries=%zu sweeps=%zu %.2fms) "
           "churn(final=%zu peak=%zu sweeps=%zu pruned=%zu bytes=%zu %.2fms)\n",
           stable_prod.final_entries_p1, stable_prod.prune_sweeps, stable_prod.elapsed_ms,
           churn_prod.final_entries_p1, churn_prod.peak_entries_p1, churn_prod.prune_sweeps,
           churn_prod.pruned_entries, churn_prod.wire_bytes.size(), churn_prod.elapsed_ms);

    // 3) Full 32-bit serial distinction & exact 4.0 s refresh boundary (same low 16 bits, different high bits).
    {
        fields::HostSentCache c;
        const uint32_t s1 = 0x00010005u, s2 = 0x00020005u;
        auto& p1 = c.by_player[1];
        CHECK(fields::HostSentCache::field_needs_send(p1, s1, fields::K_CIV_CITIZEN, fields::F_SCALE, 1.0f, 0.02f, 10.0));
        fields::HostSentCache::record_field(p1, s1, fields::K_CIV_CITIZEN, fields::F_SCALE, 1.0f, 10.0);
        // Same low bits (0x0005) with different high bits must still send independently.
        CHECK(fields::HostSentCache::field_needs_send(p1, s2, fields::K_CIV_CITIZEN, fields::F_SCALE, 1.0f, 0.02f, 10.0));
        fields::HostSentCache::record_field(p1, s2, fields::K_CIV_CITIZEN, fields::F_SCALE, 1.0f, 10.0);
        c.finish_tick(10.0, [](uint8_t pid) { return pid == 1; });

        // Just before 4.0 s: neither needs refresh, neither is pruned.
        CHECK(!fields::HostSentCache::field_needs_send(p1, s1, fields::K_CIV_CITIZEN, fields::F_SCALE, 1.0f, 0.02f, 13.99));
        CHECK(!fields::HostSentCache::field_needs_send(p1, s2, fields::K_CIV_CITIZEN, fields::F_SCALE, 1.0f, 0.02f, 13.99));
        c.finish_tick(13.99, [](uint8_t pid) { return pid == 1; });
        CHECK(c.player_entries(1) == 2);

        // At exact 4.0 s boundary (14.0): refresh s1 only (s2 departed), then finish_tick prunes s2 and keeps s1.
        CHECK(fields::HostSentCache::field_needs_send(p1, s1, fields::K_CIV_CITIZEN, fields::F_SCALE, 1.0f, 0.02f, 14.0));
        fields::HostSentCache::record_field(p1, s1, fields::K_CIV_CITIZEN, fields::F_SCALE, 1.0f, 14.0);
        c.finish_tick(14.0, [](uint8_t pid) { return pid == 1; });
        CHECK(c.player_entries(1) == 1);
        CHECK(!fields::HostSentCache::field_needs_send(p1, s1, fields::K_CIV_CITIZEN, fields::F_SCALE, 1.0f, 0.02f, 14.5));
        CHECK(fields::HostSentCache::field_needs_send(p1, s2, fields::K_CIV_CITIZEN, fields::F_SCALE, 1.0f, 0.02f, 14.5));

        // After another 4.0 s with no active objects, s1 also expires and player map cleans out completely.
        c.finish_tick(18.0, [](uint8_t pid) { return pid == 1; });
        CHECK(c.player_entries(1) == 0);
        CHECK(c.by_player.empty());

        // Departed player control & clear() reset.
        fields::HostSentCache::record_field(c.by_player[2], s1, fields::K_NPC, fields::F_SCALE, 1.5f, 18.0);
        fields::HostSentCache::record_field(c.by_player[3], s1, fields::K_NPC, fields::F_MAX_HP, 100.f, 18.0);
        c.finish_tick(18.5, [](uint8_t pid) { return pid == 3; });
        CHECK(c.player_entries(2) == 0 && c.player_entries(3) == 1);
        c.clear();
        CHECK(c.by_player.empty() && !c.has_pruned);
    }
}

static void notify_repeat_after_eviction_bug2194()
{
    // BUG-2194: repeated co-op warnings must refresh an identical live card OR re-enqueue a still-valid
    // replacement when the earlier card was evicted, failed UI creation, or disappeared, while preserving
    // kMaxVisible waiting/visible limits and never reviving an invalid social_prompt.
    struct Card {
        std::string text;
        std::string kind;
        double t0 = 0.0;
        double life = 6.0;
    };
    struct Harness {
        notify::QueueState pending;
        std::vector<Card> visible;
        bool can_answer = true;
        bool fail_alloc = false;
        size_t built_count = 0;

        void show(const std::string& text, const char* kind, double now)
        {
            pending.enqueue(text, kind, now);
            CHECK(pending.queue.size() <= notify::kMaxVisible);
            CHECK(pending.refresh.size() <= notify::kMaxVisible);
        }

        void flush_build(double now)
        {
            std::deque<notify::Pending> q, ref;
            pending.take(q, ref);
            auto refresh_live = [&](const std::string& text) -> bool {
                for (auto& c : visible) {
                    if (c.text == text && now - c.t0 < c.life && !notify_text::expired(c.kind, can_answer)) {
                        c.t0 = std::max(c.t0, now - notify::kIn);
                        return true;
                    }
                }
                return false;
            };
            auto to_build = notify::resolve_build_batch(q, ref, can_answer, refresh_live);
            CHECK(to_build.size() <= notify::kMaxVisible);
            for (const auto& item : to_build) {
                if (notify_text::expired(item.kind, can_answer))
                    continue;
                if (refresh_live(item.text))
                    continue;
                while (visible.size() >= notify::kMaxVisible)
                    visible.erase(visible.begin());
                if (fail_alloc)
                    continue;
                std::string kind = item.kind.empty() ? std::string(notify_text::kind_of(item.text)) : item.kind;
                visible.push_back({item.text, kind, now, notify_text::life_of(kind)});
                built_count++;
            }
            CHECK(visible.size() <= notify::kMaxVisible);
        }

        void expire_pass(double now)
        {
            visible.erase(std::remove_if(visible.begin(), visible.end(),
                                         [&](const Card& c) {
                                             return notify_text::expired(c.kind, can_answer, now - c.t0,
                                                                         c.life + notify::kOut);
                                         }),
                          visible.end());
        }

        int count_visible(const std::string& text) const
        {
            int n = 0;
            for (const auto& c : visible)
                if (c.text == text)
                    ++n;
            return n;
        }

        const Card* find_visible(const std::string& text) const
        {
            for (const auto& c : visible)
                if (c.text == text)
                    return &c;
            return nullptr;
        }
    };

    // 1) Adjacent control: kMaxVisible - 1 newer notices leave "flock busy" in the window; 6 retries spaced 2 s apart
    //    refresh the live card (no duplicates, visible 6/6).
    {
        Harness h;
        h.show("flock busy", "danger", 1.0);
        for (size_t i = 0; i + 1 < notify::kMaxVisible; ++i)
            h.show("other " + std::to_string(i), "info", 1.0);
        h.flush_build(1.0);
        CHECK(h.count_visible("flock busy") == 1);
        const size_t built_after_initial = h.built_count;
        int hits = 0;
        for (int i = 1; i <= 6; ++i) {
            const double t = 1.0 + 2.0 * i;
            h.expire_pass(t);
            h.show("flock busy", "danger", t);
            h.flush_build(t);
            hits += h.count_visible("flock busy") == 1 ? 1 : 0;
        }
        CHECK(hits == 6);
        CHECK(h.built_count == built_after_initial); // refreshed in place, never duplicated
        const Card* c = h.find_visible("flock busy");
        CHECK(c && c->kind == "danger" && std::fabs(c->t0 - (13.0 - notify::kIn)) < 1e-6);
    }

    // 2) Regression: kMaxVisible newer notices evict "flock busy" from the waiting queue before build;
    //    retrying every 2 s (< 2.5 s dedup window) MUST return the warning once with preserved kind,
    //    then refresh in place on subsequent retries while keeping visible <= kMaxVisible.
    {
        Harness h;
        h.show("flock busy", "danger", 1.0);
        for (size_t i = 0; i < notify::kMaxVisible; ++i)
            h.show("other " + std::to_string(i), "info", 1.0);
        h.flush_build(1.0);
        CHECK(h.count_visible("flock busy") == 0);
        CHECK(h.visible.size() == notify::kMaxVisible);
        const size_t built_before_retry = h.built_count;
        int hits = 0;
        for (int i = 1; i <= 6; ++i) {
            const double t = 1.0 + 2.0 * i;
            h.expire_pass(t);
            h.show("flock busy", "danger", t);
            h.flush_build(t);
            CHECK(h.count_visible("flock busy") <= 1);
            hits += h.count_visible("flock busy") == 1 ? 1 : 0;
        }
        CHECK(hits == 6);
        CHECK(h.built_count == built_before_retry + 1); // rebuilt exactly once, refreshed on retries 2..6
        const Card* c = h.find_visible("flock busy");
        CHECK(c && c->kind == "danger");
    }

    // 3) Visible-card eviction + failed UI allocation recovery within dedup window.
    {
        Harness h;
        h.fail_alloc = true;
        h.show("retry after alloc fail", "vote", 10.0);
        h.flush_build(10.0);
        CHECK(h.count_visible("retry after alloc fail") == 0);
        h.fail_alloc = false;
        h.show("retry after alloc fail", "vote", 11.0);
        h.flush_build(11.0);
        CHECK(h.count_visible("retry after alloc fail") == 1);
        const Card* c = h.find_visible("retry after alloc fail");
        CHECK(c && c->kind == "vote");

        // Now evict the visible card with kMaxVisible newer notices, then retry 1 s later (< 2.5 s).
        for (size_t i = 0; i < notify::kMaxVisible; ++i)
            h.show("newer " + std::to_string(i), "info", 11.5);
        h.flush_build(11.5);
        CHECK(h.count_visible("retry after alloc fail") == 0);
        h.show("retry after alloc fail", "vote", 12.0);
        h.flush_build(12.0);
        CHECK(h.count_visible("retry after alloc fail") == 1);
        c = h.find_visible("retry after alloc fail");
        CHECK(c && c->kind == "vote");
    }

    // 4) Invalid social_prompt (can_answer == false) must NEVER return or refresh; valid prompt works.
    {
        Harness h;
        h.can_answer = true;
        h.show("Partner invites you to sing", "social_prompt", 30.0);
        h.flush_build(30.0);
        CHECK(h.count_visible("Partner invites you to sing") == 1);
        h.can_answer = false;
        h.expire_pass(30.5);
        CHECK(h.count_visible("Partner invites you to sing") == 0);
        // Repeated retries while invalid cannot bring it back.
        h.show("Partner invites you to sing", "social_prompt", 31.0);
        h.flush_build(31.0);
        CHECK(h.count_visible("Partner invites you to sing") == 0);
        // Even if text was previously in recent as info, a social_prompt retry while !can_answer cannot return.
        h.show("Same text", "info", 32.0);
        for (size_t i = 0; i < notify::kMaxVisible; ++i)
            h.show("flood " + std::to_string(i), "info", 32.0);
        h.flush_build(32.0);
        h.show("Same text", "social_prompt", 33.0);
        h.flush_build(33.0);
        CHECK(h.count_visible("Same text") == 0);
        // Valid again: prompt builds cleanly.
        h.can_answer = true;
        h.show("Partner invites you to sing", "social_prompt", 34.0);
        h.flush_build(34.0);
        CHECK(h.count_visible("Partner invites you to sing") == 1);
    }

    // 5) Refresh flood respects waiting and visible kMaxVisible limits.
    {
        Harness h;
        for (int i = 0; i < 10; ++i)
            h.show("burst " + std::to_string(i), "info", 50.0);
        h.flush_build(50.0);
        CHECK(h.visible.size() == notify::kMaxVisible);
        for (int i = 0; i < 10; ++i)
            h.show("burst " + std::to_string(i), "info", 51.0);
        CHECK(h.pending.queue.size() <= notify::kMaxVisible);
        CHECK(h.pending.refresh.size() <= notify::kMaxVisible);
        h.flush_build(51.0);
        CHECK(h.visible.size() == notify::kMaxVisible);
    }

    // 6) In-place category coalescing in QueueState prevents routine spam from flooding the queue.
    {
        notify::QueueState qs;
        qs.enqueue("+10 DNA from Bob's hunt", "good", 1.0);
        qs.enqueue("+15 DNA from your hunt", "good", 1.2);
        qs.enqueue("+8 DNA shared by Alice's pack", "good", 1.4);
        CHECK(qs.queue.size() == 1);
        CHECK(qs.queue.front().text == "+8 DNA shared by Alice's pack");
        qs.enqueue("Alice (host) paused the game", "info", 2.0);
        qs.enqueue("Alice (host) is back", "info", 2.2);
        CHECK(qs.queue.size() == 2);
        CHECK(qs.queue.back().text == "Alice (host) is back");
        // Critical kinds (chat, danger, vote) NEVER coalesce.
        qs.enqueue("<Alice> +10 DNA", "chat", 2.4);
        qs.enqueue("<Bob> +20 DNA", "chat", 2.5);
        CHECK(qs.queue.size() == 4);
    }
}

static void notify_covered_gap_bug2195()
{
    // BUG-2195: covered notifications must pause expiration by actual covered duration independently of
    // capped animation deltas (<= 1.0 s), only over the interval in which each card existed, without
    // pausing unrelated social_prompt invalidation.
    struct Card {
        std::string text;
        std::string kind;
        notify::ToastTiming timing;
    };
    struct AnimHarness {
        notify::CoverClock cover;
        std::vector<Card> toasts;
        double last_anim_at = 0.0;
        float cover_slide = 1.f;
        bool can_answer = true;

        void set_covered(bool next, double now) { cover.set(next, now); }

        void add_card(const std::string& text, const std::string& kind, double now)
        {
            Card c;
            c.text = text;
            c.kind = kind;
            c.timing.init(now, notify_text::life_of(kind), cover.total_covered(now));
            toasts.push_back(std::move(c));
        }

        void animate(double now)
        {
            if (toasts.empty()) {
                last_anim_at = 0.0;
                return;
            }
            const double step = last_anim_at > 0.0 ? std::clamp(now - last_anim_at, 0.0, 1.0) : 0.0;
            const bool covered = cover.covered;
            const double total_cov = cover.total_covered(now);
            const bool after_stall = !covered && last_anim_at > 0.0 && (now - last_anim_at) > 1.0;
            last_anim_at = now;
            if (covered)
                cover_slide = 0.f;
            else if (cover_slide < 1.f)
                cover_slide = std::min(1.f, cover_slide + (float)(step / notify::kIn));
            for (size_t i = 0; i < toasts.size();) {
                auto& t = toasts[i];
                (void)t.timing.apply_stall_snap(after_stall, now, total_cov);
                const double age = t.timing.age(now, total_cov);
                if (notify_text::expired(t.kind, can_answer, age, t.timing.life + notify::kOut)) {
                    toasts.erase(toasts.begin() + i);
                    continue;
                }
                if (age >= notify::kIn && age <= t.timing.life)
                    t.timing.slid_in = true;
                ++i;
            }
            if (toasts.empty())
                last_anim_at = 0.0;
        }

        double remaining_life(const std::string& text, double now) const
        {
            const double total_cov = cover.total_covered(now);
            for (const auto& t : toasts)
                if (t.text == text)
                    return t.timing.life - t.timing.age(now, total_cov);
            return -1.0;
        }
    };

    // 1) Regression + adjacent control: 8 s covered gap vs eighty 100 ms steps -> identical survival
    //    and equal remaining lifetime after uncover.
    const double info_life = notify_text::life_of("info");
    auto run_covered_8s = [](bool one_gap) -> double {
        AnimHarness h;
        h.set_covered(true, 20.0);
        h.add_card("new", "info", 20.0);
        h.animate(20.1);
        if (one_gap) {
            h.animate(28.1);
        } else {
            for (int i = 1; i <= 80; ++i)
                h.animate(20.1 + 0.1 * i);
        }
        h.set_covered(false, 28.1);
        h.animate(28.2);
        h.animate(28.6);
        return h.remaining_life("new", 28.6);
    };
    const double rem_steps = run_covered_8s(false);
    const double rem_gap = run_covered_8s(true);
    CHECK(rem_steps > info_life - 1.0 && rem_steps < info_life);
    CHECK(rem_gap > info_life - 1.0 && rem_gap < info_life);
    CHECK(std::fabs(rem_steps - rem_gap) < 1e-6);

    // 2) Card created BEFORE coverage (ages 2 s), then covered 8 s in one gap vs 80 steps ->
    //    retains exact (info_life - 2.1) s remaining lifetime upon uncover.
    auto run_precover = [](bool one_gap) -> double {
        AnimHarness h;
        h.add_card("pre", "info", 10.0);
        h.animate(10.5);
        h.animate(12.0); // age = 2.0, slid_in = true
        h.set_covered(true, 12.0);
        if (one_gap) {
            h.animate(20.0);
        } else {
            for (int i = 1; i <= 80; ++i)
                h.animate(12.0 + 0.1 * i);
        }
        h.set_covered(false, 20.0);
        h.animate(20.1); // uncovered for 0.1 s -> age = 2.1, remaining = info_life - 2.1
        return h.remaining_life("pre", 20.1);
    };
    const double pre_steps = run_precover(false);
    const double pre_gap = run_precover(true);
    CHECK(std::fabs(pre_steps - (info_life - 2.1)) < 1e-6);
    CHECK(std::fabs(pre_gap - (info_life - 2.1)) < 1e-6);

    // 3) Card created MID-COVERAGE only pauses the interval in which it existed (never gains lifetime
    //    from coverage before its creation), even with no animate() until after an 8 s covered gap.
    {
        AnimHarness h;
        h.set_covered(true, 100.0);
        h.add_card("early", "info", 100.0);
        h.animate(100.1);
        // 5 s later, still covered, another card is created before the next animate() at t=108.0.
        h.add_card("mid", "info", 105.0);
        h.animate(108.0);
        h.set_covered(false, 108.0);
        h.animate(108.5); // uncovered 0.5 s -> both early and mid must have info_life - 0.5 left
        const double rem_early = h.remaining_life("early", 108.5);
        const double rem_mid = h.remaining_life("mid", 108.5);
        CHECK(std::fabs(rem_early - (info_life - 0.5)) < 1e-6);
        CHECK(std::fabs(rem_mid - (info_life - 0.5)) < 1e-6);
        // After remaining + kOut + 0.05 s more uncovered, both expire normally.
        h.animate(108.5 + (info_life - 0.5) + notify::kOut + 0.05);
        CHECK(h.toasts.empty());
    }

    // 4) Cover -> 8 s gap -> uncover BEFORE animate() runs still preserves full covered interval.
    {
        AnimHarness h;
        h.add_card("covered_unseen", "info", 50.0);
        h.animate(51.0); // age = 1.0
        h.set_covered(true, 51.0);
        h.set_covered(false, 59.0); // 8 s covered with zero animate calls in between
        h.animate(59.5);            // uncovered 0.5 s -> total uncovered age = 1.5 s
        CHECK(std::fabs(h.remaining_life("covered_unseen", 59.5) - (info_life - 1.5)) < 1e-6);
    }

    // 5) Social prompt invalidation stays independent of visual lifetime pause while covered.
    {
        AnimHarness h;
        h.can_answer = true;
        h.set_covered(true, 200.0);
        h.add_card("Sing invite", "social_prompt", 200.0);
        h.add_card("Keep info", "info", 200.0);
        h.animate(208.0); // 8 s covered gap while valid: BOTH survive
        CHECK(h.toasts.size() == 2);
        h.can_answer = false;
        h.animate(208.1); // still covered, but prompt became invalid: prompt expires, info survives
        CHECK(h.toasts.size() == 1 && h.toasts[0].text == "Keep info");
    }

    // 6) Uncovered stall control: an 8 s uncovered gap expires a card that was already slid in,
    //    and snaps a fresh un-slid card to kIn rather than keeping it stuck off-screen.
    {
        AnimHarness h;
        h.add_card("old_slid", "info", 300.0);
        h.animate(301.0); // age = 1.0, slid_in = true
        h.add_card("fresh", "info", 301.0);
        h.animate(309.0); // 8 s uncovered gap: old_slid expires, fresh snaps to kIn
        CHECK(h.toasts.size() == 1 && h.toasts[0].text == "fresh");
        CHECK(std::fabs(h.remaining_life("fresh", 309.0) - (info_life - notify::kIn)) < 1e-6);
    }
}

int main()
{
    cinematic_reload();
    fields_host_cache_expiry_bug2137();
    notify_repeat_after_eviction_bug2194();
    notify_covered_gap_bug2195();
    frame_probe();
    deferred_bodies();
    ornament_fade_rules();
    city_ornament_rules();
    arrival_wait();
    registry_bind();
    registry_liveness();
    registry_adopt();
    registry_sweep();
    registry_save_filter();
    registry_guest_pack();
    snapshot_tribe_civ();
    snapshot_squadron();
    snapshot_handoff();
    world_ids();
    lifecycle_hooks();
    busy_classify();
    busy_codec();
    busy_long_wait();
    busy_announcer();
    busy_host_view();
    busy_rows();
    busy_pump();
    world_load_dispatch();
    share_one_planet();
    captain_rules();
    // BUG-1577: pause-menu / modal-dialog automatic share blocker
    {
        using namespace share_logic;
        CHECK(share_pause_blocker(true, 0) == nullptr);
        CHECK(share_pause_blocker(true, busy_model::kWhyStill) == nullptr);
        CHECK(share_pause_blocker(true, busy_model::kWhyStill | busy_model::kWhyKeyP) == nullptr);
        CHECK(share_pause_blocker(true, busy_model::kWhyStill | busy_model::kWhyCaption) == nullptr);
        CHECK(share_pause_blocker(true, busy_model::kWhyStill | busy_model::kWhyPauseMenu) != nullptr);
        CHECK(share_pause_blocker(true, busy_model::kWhyStill | busy_model::kWhyPauseMenu | busy_model::kWhyModal) != nullptr);
        CHECK(share_pause_blocker(true, busy_model::kWhyStill | busy_model::kWhySporepedia) != nullptr);
        CHECK(share_pause_blocker(false, busy_model::kWhyStill | busy_model::kWhyPauseMenu | busy_model::kWhyModal) == nullptr);
    }
    // BUG-1578: Space post-editor full-galaxy world reload skip
    {
        using namespace share_logic;
        constexpr uint32_t kSpace = 0x01654C05u, kCreature = 0x01654C01u;
        CHECK(skip_space_editor_reload(true, kSpace, true, false, false));
        CHECK(!skip_space_editor_reload(false, kSpace, true, false, false));
        CHECK(!skip_space_editor_reload(true, kCreature, true, false, false));
        CHECK(!skip_space_editor_reload(true, kSpace, false, false, false));
        CHECK(!skip_space_editor_reload(true, kSpace, true, true, false));  // Civ -> Space transition
        CHECK(!skip_space_editor_reload(true, kSpace, true, false, true));  // Host loaded another Space save
    }
    // BUG-1704: Paced world_species_out flow control against reliable send window
    {
        using namespace share_logic;
        CHECK(species_pace_window(-1) == kSpeciesWanWindow);
        CHECK(species_pace_window(0) == kSpeciesLanWindow);
        CHECK(species_pace_window(39) == kSpeciesLanWindow);
        CHECK(species_pace_window(40) == kSpeciesWanWindow);
        CHECK(species_pace_window(120) == kSpeciesWanWindow);
        // Switch off restores unbounded synchronous draining
        CHECK(species_can_send_more(false, 10000, 150, 100, 500));
        // On WAN (120 ms), stops once pending reaches 160 or per-tick bundle/scan cap is hit
        CHECK(species_can_send_more(true, 0, 120, 0, 0));
        CHECK(species_can_send_more(true, 159, 120, kSpeciesTickBundles - 1, kSpeciesTickScan - 1));
        CHECK(!species_can_send_more(true, 160, 120, 0, 0));
        CHECK(!species_can_send_more(true, 0, 120, kSpeciesTickBundles, 0));
        CHECK(!species_can_send_more(true, 0, 120, 0, kSpeciesTickScan));
        // On LAN (10 ms), allows up to 600 pending reliable packets
        CHECK(species_can_send_more(true, 599, 10, 0, 0));
        CHECK(!species_can_send_more(true, 600, 10, 0, 0));
        // Simulate 124 bundles of 80 chunks each on WAN (draining 40 chunks per tick):
        // pending backlog never approaches the old 10,050-packet / 11.2 MB burst.
        size_t remaining = 124, pending = 0, peak_pending = 0;
        int ticks = 0;
        while (remaining > 0 && ticks < 500) {
            int sent = 0, scanned = 0;
            while (remaining > 0 && species_can_send_more(true, pending, 100, sent, scanned)) {
                remaining--;
                pending += 80;
                sent++;
                scanned++;
                if (pending > peak_pending)
                    peak_pending = pending;
            }
            pending = pending > 40 ? pending - 40 : 0;
            ticks++;
        }
        CHECK(remaining == 0);
        CHECK(peak_pending <= kSpeciesWanWindow + 80);
    }
    // BUG-1579: Sticky Rivals lobby preset across 2+ new worlds without contaminating existing Together saves
    {
        using namespace settings;
        Values defaults;
        Values lobby_rivals = defaults;
        // GD-01, GD-02, GD-65 (BUG-1817): All rivals sets kCivOwnMoney=1, kSpaceRivals=1, kFriendlyFire=0,
        // keeps kSpaceAllies=1 and kSpaceFinale=1, and keeps Together co-op bonuses intact (suppressed per-stage via off_in_rivals).
        CHECK(apply_mode_preset_values(lobby_rivals, defaults, true) > 0);
        CHECK(lobby_rivals.v[kFriendlyFire] == 0 && lobby_rivals.v[kSwitchVote] == 1 &&
              lobby_rivals.v[kCivOwnMoney] == 1 && lobby_rivals.v[kSpaceContracts] == 1 &&
              lobby_rivals.v[kSpaceAllies] == 1 && lobby_rivals.v[kSpaceFinale] == 1);
        CHECK(suppressed_in_rivals(kSwitchVote, true) && suppressed_in_rivals(kSpaceContracts, true) &&
              !suppressed_in_rivals(kSpaceAllies, true) && !suppressed_in_rivals(kSpaceFinale, true));

        Values stored_together = defaults;
        stored_together.v[kFriendlyFire] = 0;
        stored_together.v[kSwitchVote] = 1;
        stored_together.v[kCivOwnMoney] = 0;
        stored_together.v[kSpaceContracts] = 1;

        // 1st new world (!has_stored) takes sticky lobby Rivals preset
        Values cur = lobby_rivals;
        CHECK(on_world_open_sticky(false, false, stored_together, defaults, true, lobby_rivals, cur) == Opened::Pending);
        CHECK(cur == lobby_rivals);

        // 2nd and 3rd new worlds (!has_stored, pending == false) KEEP sticky lobby Rivals preset (no reset to Together!)
        cur = defaults;
        CHECK(on_world_open_sticky(false, false, stored_together, defaults, true, lobby_rivals, cur) == Opened::Pending);
        CHECK(cur == lobby_rivals);
        cur = defaults;
        CHECK(on_world_open_sticky(false, false, stored_together, defaults, true, lobby_rivals, cur) == Opened::Pending);
        CHECK(cur == lobby_rivals);

        // Loading an existing Together save (has_stored == true, pending == false) loads its stored Together values cleanly!
        cur = lobby_rivals;
        CHECK(on_world_open_sticky(false, true, stored_together, defaults, true, lobby_rivals, cur) == Opened::Stored);
        CHECK(cur == stored_together);

        // 4th new world after closing the Together save STILL takes sticky lobby Rivals preset!
        CHECK(on_world_open_sticky(false, false, stored_together, defaults, true, lobby_rivals, cur) == Opened::Pending);
        CHECK(cur == lobby_rivals);

        // Switching lobby back to Together (sticky_lobby == false): new world opens with coop.ini defaults
        CHECK(on_world_open_sticky(false, false, stored_together, defaults, false, defaults, cur) == Opened::Defaults);
        CHECK(cur == defaults);

        // Explicit pending lobby tweak still overrides next opened world
        Values custom = defaults;
        custom.v[kPartyDifficulty] = 2;
        cur = custom;
        CHECK(on_world_open_sticky(true, true, stored_together, defaults, false, defaults, cur) == Opened::Pending);
        CHECK(cur == custom);
    }
    // BUG-1672 (#3): Guest console cheat guard policy
    {
        CHECK(world::cheat_first_word_lower("  MoreMoney 999999 ") == "moremoney");
        CHECK(world::cheat_first_word_lower("\tSetConsequenceTrait space_knight") == "setconsequencetrait");
        CHECK(world::cheat_first_word_lower("") == "");
        CHECK(world::cheat_first_word_lower(nullptr) == "");

        CHECK(world::cheat_blocked_for_guest("moreMoney"));
        CHECK(world::cheat_blocked_for_guest("  ADDDNA 500 "));
        CHECK(world::cheat_blocked_for_guest("spaceCreate"));
        CHECK(world::cheat_blocked_for_guest("unlockSuperWeapons"));
        CHECK(world::cheat_blocked_for_guest("refillMotives"));
        CHECK(world::cheat_blocked_for_guest("setConsequenceTrait cell_carnivore"));
        CHECK(world::cheat_blocked_for_guest("freedom on"));
        CHECK(world::cheat_blocked_for_guest("levels -unlock"));
        CHECK(world::cheat_blocked_for_guest("rename planet Foo"));

        // Safe visual/camera/help cheats remain allowed for guests
        CHECK(!world::cheat_blocked_for_guest("freeCam"));
        CHECK(!world::cheat_blocked_for_guest("styleFilter -filmNoir"));
        CHECK(!world::cheat_blocked_for_guest("help"));
        CHECK(!world::cheat_blocked_for_guest("clear"));
        CHECK(!world::cheat_blocked_for_guest("toggleCaptureUI"));
        CHECK(!world::cheat_blocked_for_guest("capturePlanetGIF"));
        CHECK(!world::cheat_blocked_for_guest(""));

        CHECK(world::cheat_is_consequence_trait("setConsequenceTrait space_bard"));
        CHECK(world::cheat_is_consequence_trait("  SETCONSEQUENCETRAIT  tribe_friendly"));
        CHECK(!world::cheat_is_consequence_trait("moreMoney"));
    }
    // BUG-1672 (#5): Release-mode LoadGame forced world_id epoch bump on same-stage same-save reload
    {
        world_id::Tracker tr;
        world_id::Id from;
        world_id::Why why = world_id::Why::None;
        world_id::Frame f{stage_epoch::kCiv, 1, 0x12345678u, (const void*)0x1000};
        CHECK(!tr.step(f, &from, &why)); // initial record
        CHECK(tr.cur.open());
        uint32_t s1 = tr.cur.serial;
        // Same frame: no change
        CHECK(!tr.step(f, &from, &why));
        // LoadGame hook arms tr.count = 0xFFFFFFFFu while open: next identical frame fires Why::Count
        tr.count = 0xFFFFFFFFu;
        CHECK(tr.step(f, &from, &why));
        CHECK(why == world_id::Why::Count && tr.cur.serial == s1 + 1);
        // Subsequent identical frame settles
        CHECK(!tr.step(f, &from, &why));
    }
    // BUG-1655 / BUG-1690 / BUG-1670: busy_model host pause/planner classification
    {
        // Cell HUD P pause (cCellGame+0x515C bit 0 -> kReasonKeyP + time_stands)
        busy_model::Reading rc{};
        rc.mode = stage_epoch::kCell;
        rc.time_stands = true;
        rc.reasons.push_back({busy_model::kReasonKeyP, 1});
        auto cc = busy_model::classify(rc);
        CHECK(cc.state == busy_model::State::Paused && (cc.why & busy_model::kWhyKeyP));

        // Cell Cellpedia/Help overlay (cCellGame+0x515C bit 1 -> kReasonModal + modal_window)
        busy_model::Reading rm{};
        rm.mode = stage_epoch::kCell;
        rm.time_stands = true;
        rm.modal_window = true;
        rm.reasons.push_back({busy_model::kReasonModal, 1});
        auto cm = busy_model::classify(rm);
        CHECK(cm.state == busy_model::State::Paused && (cm.why & busy_model::kWhyModal));

        // Civ City Planner open (editor + editor_coming in kCiv)
        busy_model::Reading rpl{};
        rpl.mode = stage_epoch::kCiv;
        rpl.editor = true;
        rpl.editor_coming = true;
        rpl.time_stands = true;
        auto cpl = busy_model::classify(rpl);
        CHECK(cpl.state == busy_model::State::Editor);

        // GA Play Mode pause (kReasonMenu in kScenario)
        busy_model::Reading rga{};
        rga.mode = stage_epoch::kScenario;
        rga.time_stands = true;
        rga.reasons.push_back({busy_model::kReasonMenu, 1});
        auto cga = busy_model::classify(rga);
        CHECK(cga.state == busy_model::State::Paused && (cga.why & busy_model::kWhyPauseMenu));
    }
    // BUG-1700: callguard Depth/Hold unwind recovery (models savestrip world_save_depth/hooks_ran SEH unwind)
    {
        static bool test_flag = false;
        static int test_depth = 0;
        static callguard::Reg r_flag("test.savestrip_flag", &test_flag);
        static callguard::Reg r_depth("test.savestrip_depth", &test_depth);
        (void)r_flag;
        (void)r_depth;
        CHECK(callguard::unwind("test.savestrip_flag", 1));
        CHECK(callguard::unwind("test.savestrip_depth", 1));
        {
            callguard::Hold h(test_flag);
            callguard::Depth d(test_depth);
            CHECK(test_flag && test_depth == 1);
        }
        // Simulated Win32 SEH unwind left both stuck until next frame reset
        CHECK(test_flag && test_depth == 1);
        CHECK(callguard::reset(true) >= 2);
        CHECK(!test_flag && test_depth == 0);
    }
    // BUG-1745 / BUG-1747 / BUG-1748: share pause guard, WAN pacing window, and MSG_WSTATE datagram splitting
    {
        CHECK(share_logic::share_pause_blocker(true, share_logic::kSharePauseMenuBit) != nullptr);
        CHECK(share_logic::share_pause_blocker(true, share_logic::kShareModalBit) != nullptr);
        CHECK(share_logic::share_pause_blocker(true, share_logic::kShareSporepediaBit) != nullptr);
        CHECK(share_logic::share_pause_blocker(true, 0) == nullptr);
        CHECK(share_logic::species_pace_window(10) == share_logic::kSpeciesLanWindow);
        CHECK(share_logic::species_pace_window(80) == share_logic::kSpeciesWanWindow);
        CHECK(!share_logic::species_can_send_more(true, share_logic::kSpeciesWanWindow, 80, 0, 0));
        // BUG-1748: simulate Tribe (12 tribes + 12 markers = 1248 B) and Civ (12 cities + 48 designs = 1247 B)
        // splitting into datagrams <= 1150 bytes (< 1165 max unreliable payload)
        auto split_sizes = [](const std::vector<size_t>& row_bytes) {
            constexpr size_t kMaxWstate = 1150;
            std::vector<size_t> pkts;
            size_t cur = 6;
            size_t cnt = 0;
            for (size_t rb : row_bytes) {
                if (cnt > 0 && cur + rb > kMaxWstate) {
                    pkts.push_back(cur);
                    cur = 6;
                    cnt = 0;
                }
                cur += rb;
                cnt++;
            }
            if (cnt > 0)
                pkts.push_back(cur);
            return pkts;
        };
        auto tribe_pkts = split_sizes({23, 11, 27, 31, 11, 31, 243, 263, 263, 339});
        CHECK(tribe_pkts.size() == 2);
        for (size_t sz : tribe_pkts)
            CHECK(sz <= 1150 && sz <= 1165);
        auto civ_pkts = split_sizes({23, 11, 27, 83, 83, 243, 771});
        CHECK(civ_pkts.size() == 2);
        for (size_t sz : civ_pkts)
            CHECK(sz <= 1150 && sz <= 1165);
    }
    // GD-03 & GD-68 (BUG-1817): Civ Rivals City Planner 60 s pause budget + 30 s cooldown, and Tribe/Civ editor notice
    {
        using namespace busy_model;
        RivalsPlannerBudget b;
        bool capped = false;
        CHECK(b.step(true, 100.0, &capped) && !capped);
        CHECK(b.step(true, 159.0, &capped) && !capped);
        CHECK(!b.step(true, 160.0, &capped) && capped);  // hits 60 s max hold -> forced cooldown
        CHECK(!b.step(true, 161.0, &capped) && !capped); // stays released while still open
        CHECK(!b.step(false, 170.0, &capped));           // Host closes planner
        CHECK(!b.step(true, 185.0, &capped));            // blocked during 30 s cooldown (160..190)
        CHECK(b.step(true, 190.0, &capped) && !capped);  // allowed again once 30 s cooldown ends

        // Rapid open/close spam cannot reset 60 s limit (55 s open, 1 s close drains 2 s -> 53 s, caps after 7 s)
        RivalsPlannerBudget spam;
        CHECK(spam.step(true, 100.0, &capped));
        CHECK(spam.step(true, 155.0, &capped));
        CHECK(!spam.step(false, 156.0, &capped));
        CHECK(spam.step(true, 157.0, &capped));
        CHECK(!spam.step(true, 165.0, &capped) && capped);

        // GD-68 & BUG-1858: Tribe uses Tribal Outfitter note, Civ clarifies city captures
        Edge ed{State::None, State::Editor, 0};
        CHECK(note(ed, "Host", Act::Local, 2).find("Tribal Outfitter") != std::string::npos);
        CHECK(note(ed, "Host", Act::Local, 3).find("village/city captures") != std::string::npos);
        CHECK(note(ed, "Host", Act::Local, 1).find("play on alone until Host is back") != std::string::npos);
    }
    // BUG-1866: species_ability_level_from_mag matches Data/PatchData.package 0x01B8346A magnitudes
    {
        using species::kMaxStarterCombatLevel;
        using species::species_ability_level_from_mag;
        // Strike (0x21): Lv1=3.0, Lv2=4.5 (starter allowed!), Lv3=6.0, Lv4=8.0, Lv5=9.0
        CHECK(species_ability_level_from_mag(0x21u, 3.0f) == 1);
        CHECK(species_ability_level_from_mag(0x21u, 4.5f) == 2);
        CHECK(species_ability_level_from_mag(0x21u, 6.0f) == 3);
        CHECK(species_ability_level_from_mag(0x21u, 8.0f) == 4);
        CHECK(species_ability_level_from_mag(0x21u, 9.0f) == 5);
        CHECK(species_ability_level_from_mag(0x21u, 3.0f) <= (int)kMaxStarterCombatLevel);
        CHECK(species_ability_level_from_mag(0x21u, 6.0f) > (int)kMaxStarterCombatLevel);
        // Bite (0x1E) & Charge (0x1F): Lv1=1.0, Lv2=1.5, Lv3=2.0 (caught!), Lv4=2.5, Lv5=3.0
        for (uint32_t t : {0x1Eu, 0x1Fu}) {
            CHECK(species_ability_level_from_mag(t, 1.0f) == 1);
            CHECK(species_ability_level_from_mag(t, 1.5f) == 2);
            CHECK(species_ability_level_from_mag(t, 2.0f) == 3);
            CHECK(species_ability_level_from_mag(t, 2.5f) == 4);
            CHECK(species_ability_level_from_mag(t, 3.0f) == 5);
            CHECK(species_ability_level_from_mag(t, 2.0f) > (int)kMaxStarterCombatLevel);
        }
        // Spit (0x20): Lv1=0.5, Lv2=1.0, Lv3=1.5 (caught!), Lv4=2.0 (caught!), Lv5=2.5
        CHECK(species_ability_level_from_mag(0x20u, 0.5f) == 1);
        CHECK(species_ability_level_from_mag(0x20u, 1.0f) == 2);
        CHECK(species_ability_level_from_mag(0x20u, 1.5f) == 3);
        CHECK(species_ability_level_from_mag(0x20u, 2.0f) == 4);
        CHECK(species_ability_level_from_mag(0x20u, 2.5f) == 5);
        CHECK(species_ability_level_from_mag(0x20u, 1.5f) > (int)kMaxStarterCombatLevel);
        // Social (0x22=Dance, 0x23=Pose, 0x24=Charm, 0x25=Sing): Lv1..5 = 1.0..5.0
        for (uint32_t t : {0x22u, 0x23u, 0x24u, 0x25u}) {
            CHECK(species_ability_level_from_mag(t, 1.0f) == 1);
            CHECK(species_ability_level_from_mag(t, 2.0f) == 2);
            CHECK(species_ability_level_from_mag(t, 3.0f) == 3);
            CHECK(species_ability_level_from_mag(t, 4.0f) == 4);
            CHECK(species_ability_level_from_mag(t, 5.0f) == 5);
        }
        // Wrongly assumed 0x31..0x34 (Roar/Siren/Flock/Traps) and invalid magnitudes return 0
        for (uint32_t t : {0x1Du, 0x31u, 0x32u, 0x33u, 0x34u, 0x3Bu})
            CHECK(species_ability_level_from_mag(t, 5.0f) == 0);
        CHECK(species_ability_level_from_mag(0x1Eu, 0.0f) == 0);
        CHECK(species_ability_level_from_mag(0x1Eu, -1.0f) == 0);
        CHECK(species_ability_level_from_mag(0x1Eu, 1e9f) == 0);
        CHECK(species_ability_level_from_mag(0x1Eu, std::numeric_limits<float>::quiet_NaN()) == 0);
    }
    // BUG-1989: Civ governor role cooldowns isolated per player_key (never inherited across reused slot IDs)
    // and Host <-> Client confirmation rolls back rejected picks without permanent desync.
    {
        using namespace role_logic;
        RoleTracker host;
        host.on_join(1, "t:playerA");
        int rem = 0;
        CHECK(host.try_change(1, "t:playerA", 1, 100.0, 1, &rem) && rem == 0);
        CHECK(host.role_of(1) == 1 && host.last_ack_of(1) == 1);
        host.on_leave(1);
        CHECK(host.held(1) == 0 && host.role_of(1) == 0);

        // Newcomer B reuses ID 1 after 10 s: MUST NOT inherit A's 110 s cooldown.
        host.on_join(1, "t:playerB");
        CHECK(host.role_of(1) == 0 && host.cooldown_left(1, 110.0) == 0);
        CHECK(host.try_change(1, "t:playerB", 2, 110.0, 1, &rem) && rem == 0);
        CHECK(host.role_of(1) == 2 && host.last_ack_of(1) == 1);

        // Returning player A on ID 2 after 15 s keeps A's own cooldown against switching roles,
        // while freely re-claiming their own pre-disconnect role (1).
        host.on_join(2, "t:playerA");
        CHECK(host.role_of(2) == 0 && host.cooldown_left(2, 115.0) == 105);
        CHECK(!host.try_change(2, "t:playerA", 2, 115.0, 7, &rem) && rem == 105);
        CHECK(host.role_of(2) == 0 && host.last_ack_of(2) == 7); // ACK recorded even on reject
        CHECK(host.try_change(2, "t:playerA", 1, 115.0, 8, &rem) && rem == 0);
        CHECK(host.role_of(2) == 1 && host.last_ack_of(2) == 8);
        // Switching again during cooldown is still blocked until t=220.
        CHECK(!host.try_change(2, "t:playerA", 3, 210.0, 9, &rem) && rem == 10);
        CHECK(host.try_change(2, "t:playerA", 3, 221.0, 10, &rem) && rem == 0);
        CHECK(host.role_of(2) == 3);

        // ClientRoleSync: stale lobby keeps pending, matching ACK confirms/rejects cleanly.
        ClientRoleSync cli;
        RoleCooldownRecord prev_cd{};
        uint16_t s1 = cli.begin_request(0, 2, prev_cd, 110.0);
        uint8_t out = 99;
        CHECK(cli.on_host_lobby(0, 0, true, 110.2, out) == ClientSyncOutcome::KeepPending && out == 2);
        CHECK(cli.on_host_lobby(0, s1, true, 110.3, out) == ClientSyncOutcome::Rejected && out == 0);
        CHECK(!cli.is_pending());

        uint16_t s2 = cli.begin_request(0, 2, prev_cd, 112.0);
        CHECK(cli.on_host_lobby(2, s2, true, 112.1, out) == ClientSyncOutcome::Confirmed && out == 2);
        CHECK(!cli.is_pending());

        // Legacy host without ACK trailer rolls back after timeout if rejected.
        cli.begin_request(0, 3, prev_cd, 120.0);
        CHECK(cli.on_host_lobby(0, 0, false, 120.5, out) == ClientSyncOutcome::KeepPending && out == 3);
        CHECK(cli.on_host_lobby(0, 0, false, 122.0, out) == ClientSyncOutcome::Rejected && out == 0);
    }
    // BUG-1995: LiveRef dual-endpoint LinkTable + Registry destroy & same-address reuse stress test.
    {
        struct PoolObj {
            uint32_t serial = 0;
            uint32_t noun = 0;
            bool live = false;
        };
        static PoolObj s_pool[32];
        static auto is_live = [](const mirror::Ref& r) -> bool {
            for (const auto& o : s_pool)
                if (&o == r.p)
                    return o.live && o.serial == r.serial && (r.noun == 0 || o.noun == r.noun);
            return false;
        };
        constexpr uint32_t kCit = 0x18EB4B7u, kTr = 0x18EB4B8u;
        mirror::LinkTable links(is_live);
        mirror::Registry<uint16_t> reg("stress", is_live);
        uint32_t next_serial = 1;
        uint32_t epoch = 1;

        for (int iter = 0; iter < 500; iter++) {
            int ci = iter % 16;
            int ti = 16 + (iter % 16);
            s_pool[ci] = {next_serial++, kCit, true};
            s_pool[ti] = {next_serial++, kTr, true};
            mirror::Ref cref{&s_pool[ci], s_pool[ci].serial, kCit};
            mirror::Ref tref{&s_pool[ti], s_pool[ti].serial, kTr};
            links.put(cref, tref, epoch);
            CHECK(links.resolve(&s_pool[ci], epoch) == &s_pool[ti]);

            // Destroy citizen and immediately reallocate a NEW object at the EXACT same address!
            s_pool[ci].live = false;
            s_pool[ci] = {next_serial++, kCit, true};
            CHECK(links.resolve(&s_pool[ci], epoch) == nullptr);

            // Re-link, then destroy the TRIBE and reallocate a different tribe at the exact same address!
            mirror::Ref cref2{&s_pool[ci], s_pool[ci].serial, kCit};
            links.put(cref2, tref, epoch);
            CHECK(links.resolve(&s_pool[ci], epoch) == &s_pool[ti]);
            s_pool[ti] = {next_serial++, kTr, true};
            CHECK(links.resolve(&s_pool[ci], epoch) == nullptr);

            // Verify mirror::Registry adopt() mints a fresh net id when an address is reused with a new serial.
            uint16_t id1 = 0, id2 = 0;
            uint16_t reused_hits = 0;
            static uint16_t next_net_id = 1;
            auto alloc_id = [&]() { return next_net_id++; };
            auto on_reuse = [&](uint16_t) { reused_hits++; };
            CHECK(reg.adopt(cref2, alloc_id, on_reuse, id1));
            s_pool[ci] = {next_serial++, kCit, true};
            mirror::Ref cref3{&s_pool[ci], s_pool[ci].serial, kCit};
            CHECK(reg.adopt(cref3, alloc_id, on_reuse, id2));
            CHECK(id1 != id2 && reused_hits == (iter < 16 ? 1 : 2) && reg.consistent());
        }
        CHECK(links.stale_pruned() >= 1000u);

        // World destroy / epoch bump invalidates every surviving link automatically.
        s_pool[0] = {next_serial++, kCit, true};
        s_pool[16] = {next_serial++, kTr, true};
        links.put({&s_pool[0], s_pool[0].serial, kCit}, {&s_pool[16], s_pool[16].serial, kTr}, epoch);
        CHECK(links.resolve(&s_pool[0], epoch) == &s_pool[16]);
        epoch++;
        CHECK(links.resolve(&s_pool[0], epoch) == nullptr);
        links.put({&s_pool[0], s_pool[0].serial, kCit}, {&s_pool[16], s_pool[16].serial, kTr}, epoch);
        links.on_world_destroy();
        CHECK(links.size() == 0);
    }
    // BUG-1996: Lossless full-minute frame histogram (120/240 FPS spike capture past frame 6000) & per-phase timing.
    {
        using namespace diag_perf;
        // Reproduce audit scenario: 7,200 measurements (120 FPS for 1 min) with a 55.0 ms spike after frame 6,000.
        MsHistogram h;
        for (int i = 0; i < 7200; i++)
            h.record(i == 6500 ? 55.0 : 1.5);
        Summary s = h.summarize();
        CHECK(s.count == 7200u);
        CHECK(std::fabs(s.max_ms - 55.0) < 0.001);
        CHECK(s.over50 == 1u && s.over200 == 0u);
        CHECK(s.p50_ms >= 1.4 && s.p50_ms <= 1.6);
        CHECK(s.p99_ms >= 1.4 && s.p99_ms <= 1.6);

        // 240 FPS (14,400 frames) with late 250.5 ms hitch + 2% 22 ms frames -> exact max & accurate P99.
        h.reset();
        for (int i = 0; i < 14400; i++) {
            double v = (i == 14200) ? 250.5 : ((i % 50 == 0) ? 22.0 : 4.16);
            h.record(v);
        }
        Summary s2 = h.summarize();
        CHECK(s2.count == 14400u);
        CHECK(std::fabs(s2.max_ms - 250.5) < 0.001);
        CHECK(s2.over50 == 1u && s2.over200 == 1u);
        CHECK(s2.p50_ms >= 4.0 && s2.p50_ms <= 4.3);
        CHECK(s2.p99_ms >= 21.0 && s2.p99_ms <= 23.0);

        // Per-phase on_frame() breakdown table & log formatting.
        PhaseTracker pt;
        for (int i = 0; i < 200; i++) {
            pt.record(Phase::Networking, i == 199 ? 1.2 : 0.12);
            pt.record(Phase::NPC, i == 199 ? 4.5 : 0.42);
            pt.record(Phase::Tribe, i == 199 ? 3.1 : 0.31);
            pt.record(Phase::UI, i == 199 ? 0.8 : 0.10);
        }
        CHECK(pt.any());
        Summary sn = pt.summary(Phase::Networking);
        CHECK(sn.count == 200u && std::fabs(sn.max_ms - 1.2) < 0.001 && sn.avg_ms > 0.1 && sn.avg_ms < 0.2);
        std::string line = pt.format_log_line();
        std::string tbl = pt.format_table();
        CHECK(line.find("net ") != std::string::npos && line.find("npc ") != std::string::npos &&
              line.find("tribe ") != std::string::npos && line.find("ui ") != std::string::npos);
        CHECK(tbl.find("Networking") != std::string::npos && tbl.find("Tribe") != std::string::npos);
        pt.reset();
        CHECK(!pt.any());
    }
    // BUG-1997: LobbyState centralizes ready/rtt/role per player with clean remove_player and reset semantics.
    {
        coop_core::LobbyState ls;
        ls.set_ready(1, true);
        ls.set_rtt(1, 42);
        ls.set_role(1, 2);
        ls.set_ready(2, true);
        ls.set_rtt(2, 85);
        CHECK(ls.is_ready(1) && ls.rtt_of(1) == 42 && ls.role_of(1) == 2);
        CHECK(ls.erase_ready_and_rtt(1) && !ls.is_ready(1) && ls.rtt_of(1) == -1 && ls.role_of(1) == 2);
        ls.erase_role(1);
        CHECK(ls.role_of(1) == 0);
        CHECK(ls.remove_player(2) && !ls.is_ready(2) && ls.rtt_of(2) == -1);
        ls.set_role(3, 1);
        ls.set_ready(3, true);
        ls.dirty = true;
        ls.last_sent = 12.0;
        ls.reset(false); // legacy g_role_fix=off preserves roles across reset while clearing ready/rtt
        CHECK(!ls.is_ready(3) && ls.role_of(3) == 1 && !ls.dirty && ls.last_sent == 0.0);
        ls.reset(true);
        CHECK(ls.players.empty() && ls.role_of(3) == 0);
    }
    // BUG-1998: lifecycle::residual() reports any state left non-empty after a reset and passes clean once cleared.
    {
        static size_t s_leaked = 0;
        static bool s_auto_clear = false;
        static lifecycle::Reg s_probe_reg("test.residual_probe", lifecycle::kSession, nullptr,
                                          [] {
                                              if (s_auto_clear)
                                                  s_leaked = 0;
                                          },
                                          []() -> size_t { return s_leaked; });
        (void)s_probe_reg;
        s_leaked = 3;
        s_auto_clear = false;
        lifecycle::reset(lifecycle::kSession, true);
        auto res1 = lifecycle::residual(lifecycle::kSession);
        bool saw = false;
        for (const auto& r : res1)
            if (!strcmp(r.name, "test.residual_probe") && r.count == 3)
                saw = true;
        CHECK(saw);
        s_auto_clear = true;
        lifecycle::reset(lifecycle::kSession, true);
        auto res2 = lifecycle::residual(lifecycle::kSession);
        bool still = false;
        for (const auto& r : res2)
            if (!strcmp(r.name, "test.residual_probe"))
                still = true;
        CHECK(!still);
    }
    // BUG-2002 (Stage 14): unified ChatState, reset-safe system dedup, player/system separation, cached UI wrap.
    {
        ChatState cs;
        // Audit repro: identical system notice 1 s after reset_lobby() MUST appear in the new lobby chat.
        CHECK(cs.push("* hosting on UDP port 27015", 0, 0xFF, 10.0, MessageType::System));
        CHECK(cs.size() == 1);
        // Duplicate system event within 2.5 s in the same lobby is suppressed.
        CHECK(!cs.push("* hosting on UDP port 27015", 0, 0xFF, 11.0, MessageType::System));
        CHECK(cs.size() == 1);
        // Reset clears both message history AND recent system dedup table.
        cs.reset();
        CHECK(cs.empty());
        CHECK(cs.push("* hosting on UDP port 27015", 0, 0xFF, 11.0, MessageType::System));
        CHECK(cs.size() == 1);
        // After >= 2.5 s in the same lobby, the same system notice is allowed again.
        CHECK(cs.push("* hosting on UDP port 27015", 0, 0xFF, 13.6, MessageType::System));
        CHECK(cs.size() == 2);
        // Player chat messages are never suppressed by system dedup, even when repeated immediately.
        CHECK(cs.push("Alice: ready", 0xFF55AAFFu, 1, 13.7, MessageType::Player));
        CHECK(cs.push("Alice: ready", 0xFF55AAFFu, 1, 13.8, MessageType::Player));
        CHECK(cs.size() == 4);
        CHECK(cs.messages[2].sender == 1 && cs.messages[2].color == 0xFF55AAFFu &&
              cs.messages[2].type == MessageType::Player && cs.messages[2].timestamp == 13.7);
        // Same text as a recent system notice sent as a Player message is not suppressed.
        CHECK(cs.push("* hosting on UDP port 27015", 0xFF00FF00u, 2, 13.9, MessageType::Player));
        CHECK(cs.size() == 5);
        // ChatWrapCache rebuilds only when revision or layout_fix changes.
        ChatWrapCache cache;
        auto wrap_split = [](const std::string& s) {
            std::vector<std::string> out;
            out.push_back(s);
            if (s.size() > 15)
                out.push_back("cont");
            return out;
        };
        const auto& v1 = cache.sync(cs.revision, true, cs.messages, 0xFFFFFFFFu, wrap_split);
        CHECK(cache.rebuilds == 1 && v1.size() == 8);
        CHECK(v1[0].color == 0xFFFFFFFFu); // default color for system message with color==0
        const auto& v2 = cache.sync(cs.revision, true, cs.messages, 0xFFFFFFFFu, wrap_split);
        CHECK(cache.rebuilds == 1 && &v2 == &v1); // zero rebuilds on unchanged revision
        const auto& v3 = cache.sync(cs.revision, false, cs.messages, 0xFFFFFFFFu, wrap_split);
        CHECK(cache.rebuilds == 2 && v3.size() == 8); // rebuilds when layout mode toggles
        // Cap at kMaxMessages (50) and verify reset clears cached UI view on next sync.
        for (int i = 0; i < 60; i++)
            CHECK(cs.push("msg " + std::to_string(i), 0xFF112233u, 0, 20.0 + i, MessageType::Player));
        CHECK(cs.size() == ChatState::kMaxMessages);
        CHECK(cs.messages.front().text == "msg 10" && cs.messages.back().text == "msg 59");
        cs.reset();
        const auto& v4 = cache.sync(cs.revision, false, cs.messages, 0xFFFFFFFFu, wrap_split);
        CHECK(v4.empty() && cache.rebuilds == 3);
    }
    // BUG-2034: multiplayer zero-pause policy & interleaving-safe PauseTracker.
    {
        namespace pg = pause_guard;
        pg::PauseContext sp{}; // single-player (mp_active = false): NEVER suppress any pause
        CHECK(!pg::should_suppress_pause(pg::kReasonUiToggle, sp));
        CHECK(!pg::should_suppress_pause(pg::kReasonTutorial, sp));
        CHECK(!pg::should_suppress_pause(pg::kReasonComm, sp));
        CHECK(!pg::should_suppress_pause(pg::kReasonAdvDialog, sp));
        CHECK(!pg::should_suppress_pause(pg::kReasonModalDialog, sp));
        CHECK(!pg::should_suppress_pause(pg::kReasonUserToggle, sp));
        CHECK(!pg::should_suppress_toggle(pg::kReasonUserToggle, 0, sp));
        CHECK(!pg::should_suppress_cell_pause(1, true, false, false, false));
        CHECK(!pg::should_suppress_cell_pause(2, true, false, false, false));

        pg::PauseContext mp{};
        mp.mp_active = true;
        // All pure UI / dialog / user pause reasons suppressed in MP
        CHECK(pg::should_suppress_pause(pg::kReasonUiToggle, mp));
        CHECK(pg::should_suppress_pause(pg::kReasonTutorial, mp));
        CHECK(pg::should_suppress_pause(pg::kReasonComm, mp));
        CHECK(pg::should_suppress_pause(pg::kReasonAdvDialog, mp));
        CHECK(pg::should_suppress_pause(pg::kReasonModalDialog, mp));
        CHECK(pg::should_suppress_pause(pg::kReasonUserToggle, mp));
        // Cinematics and raw kReasonEditor / kReasonGameplay NEVER blanket-suppressed
        CHECK(!pg::should_suppress_pause(pg::kReasonCine, mp));
        CHECK(!pg::should_suppress_pause(pg::kReasonCineAll, mp));
        CHECK(!pg::should_suppress_pause(pg::kReasonEditor, mp));
        CHECK(!pg::should_suppress_pause(pg::kReasonGameplay, mp));
        // Selective whitelists: Planners, Sporepedia, whitelisted gameplay UI modals
        pg::PauseContext mp_plan = mp;
        mp_plan.in_planner_enter = true;
        CHECK(pg::should_suppress_pause(pg::kReasonEditor, mp_plan));
        pg::PauseContext mp_sp = mp;
        mp_sp.in_sporepedia_open = true;
        CHECK(pg::should_suppress_pause(pg::kReasonEditor, mp_sp));
        pg::PauseContext mp_gui = mp;
        mp_gui.in_gameplay_ui = true;
        CHECK(pg::should_suppress_pause(pg::kReasonGameplay, mp_gui));
        // Engine-critical gates override suppression: SaveGame, leaving stage, menu/load
        pg::PauseContext mp_save = mp_gui;
        mp_save.in_save_game = true;
        CHECK(!pg::should_suppress_pause(pg::kReasonGameplay, mp_save));
        CHECK(!pg::should_suppress_pause(pg::kReasonUiToggle, mp_save));
        pg::PauseContext mp_leave = mp_plan;
        mp_leave.leaving_stage = true;
        CHECK(!pg::should_suppress_pause(pg::kReasonEditor, mp_leave));
        CHECK(!pg::should_suppress_pause(pg::kReasonUiToggle, mp_leave));
        pg::PauseContext mp_menu = mp;
        mp_menu.in_menu_or_load = true;
        CHECK(!pg::should_suppress_pause(pg::kReasonUiToggle, mp_menu));
        // Toggle blocks 0->1 pause, ALWAYS allows 1->0 unpause
        CHECK(pg::should_suppress_toggle(pg::kReasonUserToggle, 0, mp));
        CHECK(!pg::should_suppress_toggle(pg::kReasonUserToggle, 1, mp));
        // Cell pause bits: suppress set=true in MP (unless leaving/editor_coming), ALWAYS allow set=false
        CHECK(pg::should_suppress_cell_pause(1, true, true, false, false));
        CHECK(pg::should_suppress_cell_pause(2, true, true, false, false));
        CHECK(!pg::should_suppress_cell_pause(1, false, true, false, false));
        CHECK(!pg::should_suppress_cell_pause(2, false, true, false, false));
        CHECK(!pg::should_suppress_cell_pause(2, true, true, true, false));
        CHECK(!pg::should_suppress_cell_pause(2, true, true, false, true));

        // Interleaving-safe PauseTracker verification (all 6 cases)
        pg::PauseTracker tr;
        // 1. Suppressed Pause + matched Resume (even after disconnect)
        CHECK(tr.on_pause(pg::kReasonUiToggle, mp) == pg::Action::Suppress);
        CHECK(tr.suppressed_of(pg::kReasonUiToggle) == 1);
        CHECK(tr.on_resume(pg::kReasonUiToggle, 0, false) == pg::Action::Suppress);
        CHECK(tr.suppressed_of(pg::kReasonUiToggle) == 0 && tr.resumes_matched == 1 && tr.underflows_prevented == 0);
        // 2. Extra spurious Resume clamps at 0 (never underflows signed int to -1)
        CHECK(tr.on_resume(pg::kReasonUiToggle, 0, false) == pg::Action::Suppress);
        CHECK(tr.underflows_prevented == 1);
        // 3. Concurrent Planner (suppressed) + real SubmitEditorRequest (real=1):
        //    Planner Exit (from_suppressed_owner=true) consumes suppressed, preserving real=1!
        CHECK(tr.on_pause(pg::kReasonEditor, mp_plan) == pg::Action::Suppress);
        CHECK(tr.on_pause(pg::kReasonEditor, mp) == pg::Action::Pass); // real_count becomes 1
        CHECK(tr.on_resume(pg::kReasonEditor, 1, true) == pg::Action::Suppress); // Planner Exit -> consumes suppressed
        CHECK(tr.suppressed_of(pg::kReasonEditor) == 0);
        CHECK(tr.on_resume(pg::kReasonEditor, 1, false) == pg::Action::Pass); // real Editor return -> decrements real 1->0
        // 4. Reverse order: real Editor returns BEFORE Planner Exit (or Planner never resumes):
        //    Real Resume (from_suppressed_owner=false) decrements real=1 FIRST so game NEVER gets stuck paused!
        CHECK(tr.on_pause(pg::kReasonEditor, mp_plan) == pg::Action::Suppress);
        CHECK(tr.on_pause(pg::kReasonEditor, mp) == pg::Action::Pass); // real_count becomes 1
        CHECK(tr.on_resume(pg::kReasonEditor, 1, false) == pg::Action::Pass); // real decrements 1->0 immediately!
        CHECK(tr.on_resume(pg::kReasonEditor, 0, true) == pg::Action::Suppress); // later Planner Exit consumes suppressed cleanly
        CHECK(tr.suppressed_of(pg::kReasonEditor) == 0 && tr.underflows_prevented == 1);
        // 5. ClearAllPauses resets suppressed map cleanly
        CHECK(tr.on_pause(pg::kReasonComm, mp) == pg::Action::Suppress);
        CHECK(tr.total_suppressed() == 1);
        tr.clear_all();
        CHECK(tr.total_suppressed() == 0);

        // 6. Civ diplomacy comm liveness (CreateCivCommEvent leaves [ev+0x18] == 0xFFFFFFFF):
        //    never auto-close when tracked cCivilization* is alive with cities; close only when gone.
        pg::CivCommTargetState civ_ok{};
        civ_ok.has_civ = true;
        civ_ok.civ_listed = true;
        civ_ok.civ_has_cities = true;
        CHECK(!pg::should_close_civ_comm(civ_ok));
        pg::CivCommTargetState civ_empty = civ_ok;
        civ_empty.civ_has_cities = false;
        CHECK(pg::should_close_civ_comm(civ_empty));
        pg::CivCommTargetState civ_gone = civ_ok;
        civ_gone.civ_listed = false;
        CHECK(pg::should_close_civ_comm(civ_gone));
        pg::CivCommTargetState city_ok = civ_ok;
        city_ok.has_city = true;
        city_ok.city_listed = true;
        city_ok.city_owner_changed = false;
        CHECK(!pg::should_close_civ_comm(city_ok));
        pg::CivCommTargetState city_stolen = city_ok;
        city_stolen.city_owner_changed = true;
        CHECK(pg::should_close_civ_comm(city_stolen));
        // Untracked / unknown pointers fail open rather than closing live Civ screens on frame 2
        CHECK(!pg::should_close_civ_comm(pg::CivCommTargetState{}));

        // P1-01 / P1-02 / P1-03: GetPauseCount policy, 0x04BF38A7 UI census, and conditional Resume drains.
        // 1. P1-01: kReasonTutorial (0x064BEB65) reports real + suppressed so Tribe tutorial unlock (m110--)
        //    and Civ teardown while(GetPauseCount(0x64beb65) > 0) drain suppressed tutorial pauses cleanly.
        {
            pg::PauseTracker t;
            CHECK(t.on_pause(pg::kReasonTutorial, mp) == pg::Action::Suppress);
            CHECK(t.on_pause(pg::kReasonTutorial, mp) == pg::Action::Suppress);
            int real_tut = 0;
            CHECK(pg::effective_pause_count(pg::kReasonTutorial, real_tut, t.suppressed_of(pg::kReasonTutorial), 0x00CCE71Au) == 2);
            // Civ teardown drain loop terminates cleanly with 0 underflows
            int iters = 0;
            while (pg::effective_pause_count(pg::kReasonTutorial, real_tut, t.suppressed_of(pg::kReasonTutorial), 0x00CF7C4Eu) > 0) {
                CHECK(t.on_resume(pg::kReasonTutorial, real_tut, false) == pg::Action::Suppress);
                CHECK(++iters <= 4);
            }
            CHECK(iters == 2 && t.suppressed_of(pg::kReasonTutorial) == 0 && t.underflows_prevented == 0);
            // Mixed real + suppressed drain decrements real first, then suppressed
            real_tut = 1;
            CHECK(t.on_pause(pg::kReasonTutorial, mp) == pg::Action::Suppress);
            CHECK(pg::effective_pause_count(pg::kReasonTutorial, real_tut, t.suppressed_of(pg::kReasonTutorial), 0x00CDF29Du) == 2);
            CHECK(t.on_resume(pg::kReasonTutorial, real_tut, false) == pg::Action::Pass);
            real_tut = 0;
            CHECK(pg::effective_pause_count(pg::kReasonTutorial, real_tut, t.suppressed_of(pg::kReasonTutorial), 0x00CDF29Du) == 1);
            CHECK(t.on_resume(pg::kReasonTutorial, real_tut, false) == pg::Action::Suppress);
            CHECK(pg::effective_pause_count(pg::kReasonTutorial, real_tut, t.suppressed_of(pg::kReasonTutorial), 0x00CDF29Du) == 0);
        }
        // 2. P1-03: kReasonModalDialog (0x04BF38A9) reports real + suppressed so Tribe OnInput swallows hotkeys.
        {
            pg::PauseTracker t;
            CHECK(t.on_pause(pg::kReasonModalDialog, mp) == pg::Action::Suppress);
            CHECK(pg::effective_pause_count(pg::kReasonModalDialog, 0, t.suppressed_of(pg::kReasonModalDialog), 0x00CD77AAu) == 1);
            CHECK(t.on_resume(pg::kReasonModalDialog, 0, false) == pg::Action::Suppress);
            CHECK(pg::effective_pause_count(pg::kReasonModalDialog, 0, t.suppressed_of(pg::kReasonModalDialog), 0x00CD77AAu) == 0);
            // Other reasons (e.g. kReasonUiToggle / kReasonEditor) are never inflated in GetPauseCount
            CHECK(pg::effective_pause_count(pg::kReasonUiToggle, 0, 2, 0x00B19234u) == 0);
            CHECK(pg::effective_pause_count(pg::kReasonEditor, 0, 2, 0) == 0);
        }
        // 3. P1-02: kReasonGameplay (0x04BF38A7) non-critical UI allowlist vs critical engine pauses.
        {
            const uint32_t ui_pauses[] = {
                0x00BD93A5u, 0x00CD6C23u, 0x00CD6F15u, 0x00CD84A1u, 0x00CD85D3u, 0x00CD8685u, 0x00CD8CC0u,
                0x00CF5B47u, 0x00CF7691u, 0x00CF7B17u, 0x00CF866Bu, 0x00CF9F7Eu, 0x00CFA053u, 0x00CFDB34u,
                0x00CFDBF9u, 0x00CFE131u, 0x00D1375Au, 0x00D13AA6u, 0x00D431CFu, 0x00D4334Du, 0x00D434A0u,
                0x00D43548u, 0x00D43693u, 0x00D436FBu, 0x00DD17CFu, 0x00E09A0Au, 0x00E1DB56u, 0x00E3E6A2u,
                0x00EF737Cu, 0x00EFA8A9u, 0x00EFA8F7u, 0x00EFA945u, 0x00EFA993u, 0x00F0697Cu, 0x00F1ABC8u,
                0x00F1F98Du, 0x010749A4u,
            };
            for (uint32_t ret_va : ui_pauses) {
                CHECK(pg::is_noncritical_gameplay_ui_pause_ret(ret_va));
                pg::PauseContext c = mp;
                c.in_gameplay_ui = pg::is_noncritical_gameplay_ui_pause_ret(ret_va);
                CHECK(pg::should_suppress_pause(pg::kReasonGameplay, c));
                // Single-player and SaveGame/leaving_stage still NEVER suppress
                pg::PauseContext sp_c = sp;
                sp_c.in_gameplay_ui = true;
                CHECK(!pg::should_suppress_pause(pg::kReasonGameplay, sp_c));
                pg::PauseContext save_c = c;
                save_c.in_save_game = true;
                CHECK(!pg::should_suppress_pause(pg::kReasonGameplay, save_c));
            }
            const uint32_t critical_pauses[] = {
                0x00000000u, // external DLL caller (host_busy / adventure)
                0x00B29A3Bu, // SaveGame_MessageHandler
                0x00CDEEBAu, // Tribe PostGameModeTransition
                0x00CFDC48u, // Civ CVG_UnlockUFO
                0x00CFDCD6u, // Civ CVG_Lose
                0x00CFE36Eu, // Civ stage entry/editor return
                0x00D1C001u, // GameEditMode Enter
                0x00D45581u, // Creature PostGameModeTransition
                0x00E01D72u, // GlobalUI ShowTransition (Save&Quit/Quit)
                0x00E01EBFu, // GlobalUI OnModalWindowEnd
                0x00E01F84u, // GlobalUI OnModalWindowEnd
                0x00EF2543u, // GA PlayMode entry
                0x00F185C3u, // GA cSPUIProgress::Show
                0x00F1FCB8u, // GA outro fade
                0x00F1FE4Eu, // GA outro fade
                0x00FDF46Eu, // Space TransitionFromSolarToPlanet
                0x00FE0BA8u, // Space InitSpaceMode planet bake
            };
            for (uint32_t ret_va : critical_pauses) {
                CHECK(!pg::is_noncritical_gameplay_ui_pause_ret(ret_va));
            }
            // Paired UI resumes preserve concurrent real SaveGame pause (interleaving-safe)
            CHECK(pg::is_noncritical_gameplay_ui_resume_ret(0x00E3E731u)); // Timeline close
            CHECK(pg::is_noncritical_gameplay_ui_resume_ret(0x00DD1818u)); // BanningContent close
            CHECK(!pg::is_noncritical_gameplay_ui_resume_ret(0x00B29B19u)); // SaveGame Resume
            CHECK(!pg::is_noncritical_gameplay_ui_resume_ret(0x00CF5A2Eu)); // Civ-to-Space Resume
            CHECK(!pg::is_noncritical_gameplay_ui_resume_ret(0x00FE0C69u)); // Space planet bake Resume
            // Guardrail #1: NEVER whitelist 0x00F18F76 (GA outro DecPauseGate paired with real pause 0x00F185C3);
            // DO whitelist the 3 exact EP1 callers of GA step-hint tail-call 0x00EF8AD9.
            CHECK(!pg::is_noncritical_gameplay_ui_resume_ret(0x00F18F76u));
            CHECK(pg::is_noncritical_gameplay_ui_resume_ret(0x00EF9FBEu));
            CHECK(pg::is_noncritical_gameplay_ui_resume_ret(0x00EFA04Bu));
            CHECK(pg::is_noncritical_gameplay_ui_resume_ret(0x00EFBB33u));
            pg::PauseTracker t;
            pg::PauseContext ui_ctx = mp;
            ui_ctx.in_gameplay_ui = true;
            CHECK(t.on_pause(pg::kReasonGameplay, ui_ctx) == pg::Action::Suppress); // Timeline opens (sup=1, real=0)
            CHECK(t.on_pause(pg::kReasonGameplay, mp) == pg::Action::Pass);        // SaveGame starts (sup=1, real=1)
            // Timeline closes while SaveGame is active -> consumes suppressed, keeps SaveGame real pause!
            CHECK(t.on_resume(pg::kReasonGameplay, 1, pg::is_noncritical_gameplay_ui_resume_ret(0x00E3E731u)) ==
                  pg::Action::Suppress);
            CHECK(t.suppressed_of(pg::kReasonGameplay) == 0);
            // SaveGame finishes -> passes through to engine (real 1->0)
            CHECK(t.on_resume(pg::kReasonGameplay, 1, pg::is_noncritical_gameplay_ui_resume_ret(0x00B29B19u)) ==
                  pg::Action::Pass);
        }
        // 4. Guardrail #1 & conditional DecPauseGate sites:
        //    - GetPauseCount(0x04BF38A7) NEVER inflates at 0x00F18F66 (returns real_count only).
        //    - SPCityInputStrategy::HandleMessage (0x0154B4EE, mPauseFlags & 1).
        {
            CHECK(pg::effective_pause_count(pg::kReasonGameplay, 0, 1, pg::kEp1ProgressBarTickPauseCountRet) == 0);
            CHECK(pg::effective_pause_count(pg::kReasonGameplay, 1, 1, pg::kEp1ProgressBarTickPauseCountRet) == 1);
            CHECK(pg::effective_pause_count(pg::kReasonGameplay, 0, 1, 0x00F18EDAu) == 0);
            CHECK(pg::effective_pause_count(pg::kReasonGameplay, 0, 1, 0u) == 0);
            CHECK(pg::effective_pause_count(pg::kReasonGameplay, 1, 1, 0u) == 1);
            // SPCityInputStrategy 0x0154B4EE drain guard
            CHECK(pg::should_drain_conditional_gameplay_resume(false, false, 1));
            CHECK(!pg::should_drain_conditional_gameplay_resume(true, false, 1));  // native called DecPauseGate
            CHECK(!pg::should_drain_conditional_gameplay_resume(false, true, 1));  // already drained inside call
            CHECK(!pg::should_drain_conditional_gameplay_resume(false, false, 0)); // nothing suppressed
        }
        // 5. VA-P1-03: cCommunityEditor::Deactivate(1, 1) Planner -> Editor handoff must not leak kReasonEditor
        {
            pg::PauseTracker t;
            pg::PauseContext planner_ctx = mp;
            planner_ctx.in_planner_enter = true;
            // Open Planner in MP -> suppresses kReasonEditor (sup=1)
            CHECK(t.on_pause(pg::kReasonEditor, planner_ctx) == pg::Action::Suppress);
            CHECK(t.suppressed_of(pg::kReasonEditor) == 1);
            // Click Edit Building/Vehicle -> Deactivate(1, 1) skips DecPauseGate -> drain sup to 0 & mark handoff
            CHECK(t.on_planner_deactivate_handoff());
            CHECK(t.suppressed_of(pg::kReasonEditor) == 0);
            CHECK(t.planner_handoff_suppressed);
            // Subcase A: MP disconnects or city is lost before Planner returns -> solo Sporepedia/Planner close passes!
            CHECK(t.on_resume(pg::kReasonEditor, 1, true) == pg::Action::Pass);
            t.clear_all();
            CHECK(!t.planner_handoff_suppressed);
            // Subcase B: Planner returns from Editor in MP (mActivationMode == 1 skips IncPauseGate) -> re-credits sup=1
            CHECK(t.on_pause(pg::kReasonEditor, planner_ctx) == pg::Action::Suppress);
            CHECK(t.on_planner_deactivate_handoff());
            CHECK(t.on_planner_reactivate_handoff(true));
            CHECK(t.suppressed_of(pg::kReasonEditor) == 1);
            CHECK(!t.planner_handoff_suppressed);
            // Closing that Planner consumes the re-credited suppressed pause without disturbing a real kReasonEditor pause
            CHECK(t.on_resume(pg::kReasonEditor, 1, true) == pg::Action::Suppress);
            CHECK(t.suppressed_of(pg::kReasonEditor) == 0);
            // Subcase C: Fresh Planner activation (mActivationMode == 0) clears handoff without re-crediting
            CHECK(t.on_pause(pg::kReasonEditor, planner_ctx) == pg::Action::Suppress);
            CHECK(t.on_planner_deactivate_handoff());
            CHECK(!t.on_planner_reactivate_handoff(false));
            CHECK(t.suppressed_of(pg::kReasonEditor) == 0);
            CHECK(!t.planner_handoff_suppressed);
            // Subcase D: Deactivate handoff when no suppressed kReasonEditor exists is a no-op
            CHECK(!t.on_planner_deactivate_handoff());
            // Subcase E (BUG-2034): Suppressed Planner -> Editor -> Civ return causes GameCiv_Update (0x00CFE36E)
            // to fire real Pause(0x04BF38A7) while planner_handoff_suppressed is set. Track and consume cleanly.
            CHECK(t.on_pause(pg::kReasonEditor, planner_ctx) == pg::Action::Suppress);
            CHECK(t.on_planner_deactivate_handoff());
            // Unrelated 0x04BF38A7 pauses (e.g. SaveGame 0x00B29A3B) or other reasons must NOT arm the leak flag
            CHECK(!t.on_civ_editor_return_pause(pg::kReasonGameplay, 0x00B29A3Bu));
            CHECK(!t.on_civ_editor_return_pause(pg::kReasonEditor, pg::kEp1CivUpdatePauseRet));
            CHECK(!t.civ_editor_return_pause_leaked);
            // Exact 0x00CFE36E call during suppressed planner handoff arms civ_editor_return_pause_leaked
            CHECK(t.on_civ_editor_return_pause(pg::kReasonGameplay, pg::kEp1CivUpdatePauseRet));
            CHECK(t.civ_editor_return_pause_leaked);
            // Planner re-activation (mActivationMode == 1) re-credits suppressed kReasonEditor AND keeps leak armed
            CHECK(t.on_planner_reactivate_handoff(true));
            CHECK(t.suppressed_of(pg::kReasonEditor) == 1);
            CHECK(!t.planner_handoff_suppressed);
            CHECK(t.civ_editor_return_pause_leaked);
            // A concurrent SaveGame resume dropping real count 2->1 keeps leak armed; dropping to 0 clears it
            t.on_gameplay_resume_passed(1);
            CHECK(t.civ_editor_return_pause_leaked);
            // Consuming at state 10 with planner reopened clears only the leak flag, preserving sup[kReasonEditor]=1
            CHECK(t.consume_civ_editor_return_pause(true));
            CHECK(!t.civ_editor_return_pause_leaked);
            CHECK(t.suppressed_of(pg::kReasonEditor) == 1);
            CHECK(!t.consume_civ_editor_return_pause(true));
            CHECK(t.on_resume(pg::kReasonEditor, 0, true) == pg::Action::Suppress);
            CHECK(t.suppressed_of(pg::kReasonEditor) == 0);
            // Subcase F: Without a prior suppressed planner handoff (e.g. arrival editor / fresh Civ load),
            // 0x00CFE36E must NOT arm civ_editor_return_pause_leaked (preserves BUG-1323 twin).
            CHECK(!t.on_civ_editor_return_pause(pg::kReasonGameplay, pg::kEp1CivUpdatePauseRet));
            CHECK(!t.civ_editor_return_pause_leaked);
            // Subcase G: City lost during Editor (planner does NOT reopen by state 10): consuming clears both flags
            CHECK(t.on_pause(pg::kReasonEditor, planner_ctx) == pg::Action::Suppress);
            CHECK(t.on_planner_deactivate_handoff());
            CHECK(t.on_civ_editor_return_pause(pg::kReasonGameplay, pg::kEp1CivUpdatePauseRet));
            CHECK(t.consume_civ_editor_return_pause(false));
            CHECK(!t.civ_editor_return_pause_leaked && !t.planner_handoff_suppressed);
            // Subcase H: Native resume to 0 or leaving Civ cycle clears civ_editor_return_pause_leaked
            CHECK(t.on_pause(pg::kReasonEditor, planner_ctx) == pg::Action::Suppress);
            CHECK(t.on_planner_deactivate_handoff());
            CHECK(t.on_civ_editor_return_pause(pg::kReasonGameplay, pg::kEp1CivUpdatePauseRet));
            t.on_gameplay_resume_passed(0);
            CHECK(!t.civ_editor_return_pause_leaked);
            CHECK(t.on_civ_editor_return_pause(pg::kReasonGameplay, pg::kEp1CivUpdatePauseRet));
            t.on_leave_civ_editor_cycle();
            CHECK(!t.civ_editor_return_pause_leaked);
            t.clear_all();
        }
        // 6. VA-P0-02 (Tribe Planner exit) and VA-P0-04 (cCommManager::ReleaseSelected safety)
        {
            // A readable page after a small building can contain an unrelated pointer to the edited city.
            int edited, other;
            auto building = [&](uintptr_t off) { return off == 0x1F0u ? &edited : nullptr; };
            auto turret = [&](uintptr_t off) { return off == 0x688u ? &edited : &other; };
            for (uint32_t noun : {spacelogic::kHouseNoun, spacelogic::kFactoryNoun, spacelogic::kEntertainmentNoun,
                                  spacelogic::kCityHallNoun, spacelogic::kBuildingNoun}) {
                CHECK(pg::planner_city_owns(noun, &edited, building));
                CHECK(!pg::planner_city_owns(noun, &edited, turret));
            }
            CHECK(pg::planner_city_owns(spacelogic::kTurretNoun, &edited, turret));
            CHECK(!pg::planner_city_owns(spacelogic::kTurretNoun, &edited, building));
            int reads = 0;
            auto unrelated = [&](uintptr_t) { ++reads; return &edited; };
            CHECK(!pg::planner_city_owns(spacelogic::kVehicleNoun, &edited, unrelated));
            CHECK(!pg::planner_city_owns(0, &edited, unrelated));
            CHECK(reads == 0);

            CHECK(!pg::should_exit_tribe_planner(true, 0));
            CHECK(pg::should_exit_tribe_planner(false, 0));
            CHECK(pg::should_exit_tribe_planner(true, 1));
            CHECK(pg::should_exit_tribe_planner(false, 1));

            CHECK(pg::decide_comm_release(false, true, true) == pg::CommReleaseMode::None);
            CHECK(pg::decide_comm_release(true, true, true) == pg::CommReleaseMode::ReleaseSelected);
            CHECK(pg::decide_comm_release(true, true, false) == pg::CommReleaseMode::ReleaseSelected);
            CHECK(pg::decide_comm_release(true, false, true) == pg::CommReleaseMode::ClearAndRelease);
            CHECK(pg::decide_comm_release(true, false, false) == pg::CommReleaseMode::None);
        }
    }
    // Pass 2 Core/SaveStrip/UI/Audio pure helper tests (VA-P0-01, #303 P0 #1, #303 #5, #303 #10)
    {
        // SaveStrip: Cell key type 0x3D97A8E4 included in line key types
        CHECK(savestrip::is_line_key_type(0x2B978C46u)); // Creature
        CHECK(savestrip::is_line_key_type(0x24682294u)); // Vehicle
        CHECK(savestrip::is_line_key_type(0x2399BE55u)); // Building
        CHECK(savestrip::is_line_key_type(0x3D97A8E4u)); // Cell
        CHECK(!savestrip::is_line_key_type(0x00000000u));
        CHECK(!savestrip::is_line_key_type(0x2F7D0004u)); // PNG

        // SaveStrip: compact_ptr_span for cHerd::mHerd compaction & cHerd::Read null cleanup
        int a = 1, b = 2, c = 3, d = 4;
        void* buf[5] = {&a, nullptr, &b, &c, &d};
        void** end = buf + 5;
        size_t removed = savestrip::compact_ptr_span(buf, end, [&](void* p) { return p == nullptr || p == &b || p == &d; });
        CHECK(removed == 3);
        CHECK(end == buf + 2);
        CHECK(buf[0] == &a && buf[1] == &c);
        CHECK(buf[2] == nullptr && buf[3] == nullptr && buf[4] == nullptr);
        // Empty span is safe no-op
        void** empty_end = buf;
        CHECK(savestrip::compact_ptr_span(buf, empty_end, [](void*) { return true; }) == 0);
        CHECK(empty_end == buf);

        // Identical menu modes have no world to compare, unlike two players in Creature.
        constexpr uint32_t menu = 0x2CCD1D2u, creature = 0x1654C01u;
        CHECK(!coop_ui::can_compare_worlds(false, menu, menu));
        CHECK(!coop_ui::can_compare_worlds(false, 0, 0));
        CHECK(!coop_ui::can_compare_worlds(true, creature, menu));
        CHECK(coop_ui::can_compare_worlds(true, creature, creature));

        // A partner can start Quick Play while the host is in the galaxy menu (BUG-1789).
        for (int role : {1, 2}) {
            CHECK(coop_ui::show_adventure_join(role, false, true));
            CHECK(!coop_ui::show_adventure_join(role, true, true));
            CHECK(!coop_ui::show_adventure_join(role, false, false));
        }
        CHECK(!coop_ui::show_adventure_join(0, false, true));

        // A finished download moves to a queued and then an active load, without waiting again.
        using coop_ui::guest_world_status_key;
        CHECK(!strcmp(guest_world_status_key(false, false, false), "Waiting for the host's world..."));
        CHECK(!strcmp(guest_world_status_key(false, true, false), "Loading"));
        CHECK(!strcmp(guest_world_status_key(true, false, false), "Loading"));
        CHECK(!strcmp(guest_world_status_key(false, true, true), "Loading"));
        CHECK(!strcmp(guest_world_status_key(false, false, true),
                      "Left Space to the galaxy menu - load a Space save or ask the host to click Send my world"));

        // Coop UI: modal occlusion and edit suppression (including BUG-2240 IgnoreMouse click-through modals)
        CHECK(coop_ui::modal_rect_contains_point(150, 200, 100.f, 100.f, 300.f, 300.f));
        CHECK(coop_ui::modal_rect_contains_point(100, 100, 100.f, 100.f, 300.f, 300.f));
        CHECK(!coop_ui::modal_rect_contains_point(300, 200, 100.f, 100.f, 300.f, 300.f));
        CHECK(!coop_ui::modal_rect_contains_point(50, 200, 100.f, 100.f, 300.f, 300.f));
        CHECK(!coop_ui::modal_rect_contains_point(150, 200, 300.f, 100.f, 100.f, 300.f)); // invalid rect
        // BUG-2240: full-screen CRG_ClaimNest wrapper (fl=0x53: Visible|Enabled|IgnoreMouse|AlwaysInFront) must NOT occlude
        CHECK(!coop_ui::modal_window_occludes_point(720, 540, 0x53u, 0.f, 0.f, 1440.f, 1080.f));
        // Hidden modal (fl=0x42: Enabled|AlwaysInFront, !Visible) must NOT occlude
        CHECK(!coop_ui::modal_window_occludes_point(720, 540, 0x42u, 0.f, 0.f, 1440.f, 1080.f));
        // Real interactive modal ("game saved" fl=0x43: Visible|Enabled|AlwaysInFront, !IgnoreMouse) occludes inside only
        CHECK(coop_ui::modal_window_occludes_point(700, 540, 0x43u, 530.f, 532.f, 909.f, 548.f));
        CHECK(!coop_ui::modal_window_occludes_point(640, 692, 0x43u, 530.f, 532.f, 909.f, 548.f));
        CHECK(!coop_ui::should_suppress_locked_edit(false, false));
        CHECK(coop_ui::should_suppress_locked_edit(true, false));
        CHECK(coop_ui::should_suppress_locked_edit(false, true));
        CHECK(coop_ui::should_suppress_locked_edit(true, true));

        // Game: combat music underflow guard helpers
        CHECK(game::combat_music_should_block_dec(0));
        CHECK(game::combat_music_should_block_dec(-1));
        CHECK(game::combat_music_should_block_dec((int32_t)0xFFFFFFFFu));
        CHECK(!game::combat_music_should_block_dec(1));
        CHECK(!game::combat_music_should_block_dec(5));
        CHECK(game::combat_music_clamp_nonneg(0) == 0u);
        CHECK(game::combat_music_clamp_nonneg(-1) == 0u);
        CHECK(game::combat_music_clamp_nonneg(3) == 3u);
    }
    // Pass 3 Net/Core pure tests (NET-16, NET-27, NET-28, NET-31)
    {
        // NET-16: lifecycle::run_event purges stale queued game hooks on kSessionEnd and kWorldChange
        {
            static int s_leave_runs = 0, s_world_runs = 0, s_end_runs = 0;
            s_leave_runs = s_world_runs = s_end_runs = 0;
            auto& f = lifecycle::fanout();
            f = lifecycle::Fanout{};
            f.hooks.push_back({"test.leave", lifecycle::kPlayerLeave, 0,
                               [](const lifecycle::Ctx&) { s_leave_runs++; }, true});
            f.hooks.push_back({"test.world", lifecycle::kWorldChange, 0,
                               [](const lifecycle::Ctx&) { s_world_runs++; }, true});
            f.hooks.push_back({"test.end", lifecycle::kSessionEnd, 0,
                               [](const lifecycle::Ctx&) { s_end_runs++; }, true});
            // Queue kPlayerLeave while !game_ok, then end session while !game_ok -> kPlayerLeave must be purged
            lifecycle::Ctx e_leave;
            e_leave.event = lifecycle::kPlayerLeave;
            e_leave.player = 2;
            lifecycle::fire(e_leave, false);
            CHECK(f.game_queue.size() == 1);

            lifecycle::Ctx e_end;
            e_end.event = lifecycle::kSessionEnd;
            lifecycle::fire(e_end, false);
            CHECK(f.game_queue.size() == 1); // only kSessionEnd remains
            lifecycle::pump_game();
            CHECK(s_leave_runs == 0 && s_end_runs == 1);

            // Queue kPlayerLeave while !game_ok, then kWorldChange while !game_ok -> kPlayerLeave purged
            lifecycle::fire(e_leave, false);
            lifecycle::Ctx e_world;
            e_world.event = lifecycle::kWorldChange;
            lifecycle::fire(e_world, false);
            CHECK(f.game_queue.size() == 1);
            lifecycle::pump_game();
            CHECK(s_leave_runs == 0 && s_world_runs == 1);

            // EndPath::Unload style (game_ok=true) still drains synchronously
            lifecycle::fire(e_end, true);
            CHECK(f.game_queue.empty() && s_end_runs == 2);
            f = lifecycle::Fanout{};
        }

        // NET-04: lifecycle::run_event purges stale queued needs_game kPlayerLeave(id) when kPlayerJoin(id)
        // reuses the same slot (token rejoin / NAT replace / keepalive stall), preserving other slots.
        {
            static std::vector<std::string> s_events;
            static bool s_slot_active[4];
            s_events.clear();
            for (bool& b : s_slot_active)
                b = false;
            auto& f = lifecycle::fanout();
            f = lifecycle::Fanout{};
            f.hooks.push_back({"civ_rivals.lifecycle", lifecycle::kPlayerLeave, -20,
                               [](const lifecycle::Ctx& c) {
                                   s_events.push_back("leave_civ:" + std::to_string(c.player));
                                   if (c.player < 4)
                                       s_slot_active[c.player] = false;
                               },
                               true});
            f.hooks.push_back({"cocoon.player_leave", lifecycle::kPlayerLeave, 0,
                               [](const lifecycle::Ctx& c) {
                                   s_events.push_back("leave_cocoon:" + std::to_string(c.player));
                               },
                               true});
            f.hooks.push_back({"npc.guest_rings_leave", lifecycle::kPlayerLeave, 0,
                               [](const lifecycle::Ctx& c) {
                                   s_events.push_back("leave_rings:" + std::to_string(c.player));
                               },
                               true});
            f.hooks.push_back({"test.join_sync", lifecycle::kPlayerJoin, 0,
                               [](const lifecycle::Ctx& c) {
                                   s_events.push_back("join_sync:" + std::to_string(c.player));
                                   if (c.player < 4)
                                       s_slot_active[c.player] = true;
                               },
                               false});
            f.hooks.push_back({"test.join_game", lifecycle::kPlayerJoin, 10,
                               [](const lifecycle::Ctx& c) {
                                   s_events.push_back("join_game:" + std::to_string(c.player));
                               },
                               true});

            // Old occupant in slot 1 leaves and slot 2 leaves inside g_sess.update() (game_ok=false),
            // then slot 1 immediately rejoins before lifecycle::pump_game() runs.
            s_slot_active[1] = true;
            s_slot_active[2] = true;
            CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1));
            CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 2));
            CHECK(f.game_queue.size() == 6);
            CHECK(lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1));
            // 3 stale leave hooks for slot 1 purged; 3 leave hooks for slot 2 + 1 join_game for slot 1 remain
            CHECK(f.game_queue.size() == 4);
            lifecycle::pump_game();
            CHECK(s_slot_active[1] == true);  // rejoined slot 1 NOT torn down by stale leave
            CHECK(s_slot_active[2] == false); // unrelated slot 2 leave still ran cleanly
            CHECK(std::find(s_events.begin(), s_events.end(), "leave_civ:1") == s_events.end());
            CHECK(std::find(s_events.begin(), s_events.end(), "leave_cocoon:1") == s_events.end());
            CHECK(std::find(s_events.begin(), s_events.end(), "leave_rings:1") == s_events.end());
            CHECK(std::find(s_events.begin(), s_events.end(), "leave_civ:2") != s_events.end());
            CHECK(std::find(s_events.begin(), s_events.end(), "join_sync:1") != s_events.end());
            CHECK(std::find(s_events.begin(), s_events.end(), "join_game:1") != s_events.end());

            // Symmetric: stale queued needs_game kPlayerJoin(3) is purged if slot 3 leaves before pump_game()
            s_events.clear();
            CHECK(lifecycle::fire_player(true, lifecycle::kPlayerJoin, 3));
            CHECK(f.game_queue.size() == 1);
            CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 3));
            CHECK(f.game_queue.size() == 3); // join_game:3 purged, 3 leave hooks for slot 3 remain
            lifecycle::pump_game();
            CHECK(std::find(s_events.begin(), s_events.end(), "join_game:3") == s_events.end());
            CHECK(std::find(s_events.begin(), s_events.end(), "leave_civ:3") != s_events.end());

            // game_ok=true join also purges any prior queued kPlayerLeave for the same slot
            s_events.clear();
            CHECK(lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1));
            lifecycle::Ctx j1;
            j1.event = lifecycle::kPlayerJoin;
            j1.player = 1;
            lifecycle::fire(j1, true);
            CHECK(f.game_queue.empty());
            lifecycle::pump_game();
            CHECK(std::find(s_events.begin(), s_events.end(), "leave_civ:1") == s_events.end());
            CHECK(s_slot_active[1] == true);
            f = lifecycle::Fanout{};
        }

        // NET-27: ClientRoleSync double-click preserves pre-request cooldown & RoleTracker::total_held()
        {
            role_logic::ClientRoleSync crs;
            const role_logic::RoleCooldownRecord orig_cd{true, 1, 10.0};
            const role_logic::RoleCooldownRecord mut_cd{true, 2, 12.0};
            uint16_t seq1 = crs.begin_request(1, 2, orig_cd, 12.0);
            CHECK(crs.is_pending() && seq1 != 0);
            // Double-click before host replies must NOT overwrite original prev_cd (10.0)
            uint16_t seq2 = crs.begin_request(2, 3, mut_cd, 12.5);
            CHECK(seq2 != seq1);
            CHECK(crs.prev_cooldown().window_start == 10.0 && crs.prev_cooldown().last_role == 1);
            uint8_t out_role = 0;
            CHECK(crs.on_host_lobby(1, seq2, true, 12.6, out_role) == role_logic::ClientSyncOutcome::Rejected);
            CHECK(!crs.is_pending() && out_role == 1);
            CHECK(crs.prev_cooldown().window_start == 10.0);

            role_logic::RoleTracker rt;
            CHECK(rt.total_held() == 0);
            CHECK(rt.try_change(1, "pk1", 2, 100.0, 1));
            CHECK(rt.total_held() == 2); // 1 active slot + 1 saved_by_key_
            rt.reset();
            CHECK(rt.total_held() == 0);
        }

        // NET-28: MsHistogram >60000 ms overflow bucket + PhaseTracker per-frame nesting subtraction
        {
            diag_perf::MsHistogram h;
            h.record(75000.0);
            CHECK(h.count() == 1);
            CHECK(h.abs_max_ms() == 75000.0);
            auto hs = h.summarize();
            CHECK(hs.count == 1 && hs.max_ms == 75000.0 && hs.p99_ms == 60000.0 && hs.over200 == 1);

            diag_perf::PhaseTracker pt;
            pt.begin_frame();
            pt.enter_phase(diag_perf::Phase::World, 1.000);
            pt.enter_phase(diag_perf::Phase::NPC, 1.002);
            pt.leave_phase(diag_perf::Phase::NPC, 1.007);   // 5 ms NPC
            pt.leave_phase(diag_perf::Phase::World, 1.010); // 10 ms total - 5 ms NPC = 5 ms exclusive World
            pt.enter_phase(diag_perf::Phase::Networking, 1.010);
            pt.leave_phase(diag_perf::Phase::Networking, 1.013); // 3 ms
            pt.enter_phase(diag_perf::Phase::World, 1.013);
            pt.leave_phase(diag_perf::Phase::World, 1.015);      // +2 ms World -> 7 ms total this frame
            pt.enter_phase(diag_perf::Phase::Networking, 1.015);
            pt.leave_phase(diag_perf::Phase::Networking, 1.017); // +2 ms Networking -> 5 ms total this frame
            pt.commit_frame();

            auto w = pt.summary(diag_perf::Phase::World);
            auto n = pt.summary(diag_perf::Phase::NPC);
            auto netp = pt.summary(diag_perf::Phase::Networking);
            CHECK(w.count == 1 && w.avg_ms > 6.9 && w.avg_ms < 7.1);
            CHECK(n.count == 1 && n.avg_ms > 4.9 && n.avg_ms < 5.1);
            CHECK(netp.count == 1 && netp.avg_ms > 4.9 && netp.avg_ms < 5.1);
        }

        // NET-31: redact_ip_error labels, commas, short raw_addr safety, 5-language resolve prefixes, and kStrings coverage
        {
            std::string labeled = i18n::redact_ip_error(
                "Friends connect to: secret.home.dyndns.org:47810, backup.vpn.net:47810",
                "Friends connect to: secret.home.dyndns.org:47810, backup.vpn.net:47810");
            CHECK(labeled.find("Friends") != std::string::npos);
            CHECK(labeled.find("secret") == std::string::npos);
            CHECK(labeled.find("backup.vpn.net") == std::string::npos);
            CHECK(labeled.find(":47810") != std::string::npos);

            std::string short_safe = i18n::redact_ip_error("cannot connect (disconnected)", "co");
            CHECK(short_safe == "cannot connect (disconnected)");

            std::string label_bare = i18n::redact_ip_error("Connecting to my-private-vpn...", "Host address: my-private-vpn");
            CHECK(label_bare == "Connecting to ***.***.***.***...");

            // All 5 localized "cannot resolve " prefixes redact without raw_addr
            CHECK(i18n::redact_ip_error("cannot resolve secret.host (timeout)") ==
                  "cannot resolve ***.***.***.*** (timeout)");
            CHECK(i18n::redact_ip_error("не удалось найти адрес secret.host (DNS-сервер не отвечает)") ==
                  "не удалось найти адрес ***.***.***.*** (DNS-сервер не отвечает)");
            CHECK(i18n::redact_ip_error("nem oldható fel: secret.host (a névszerver nem válaszol)") ==
                  "nem oldható fel: ***.***.***.*** (a névszerver nem válaszol)");
            CHECK(i18n::redact_ip_error("no se puede resolver secret.host (sin respuesta)") ==
                  "no se puede resolver ***.***.***.*** (sin respuesta)");
            CHECK(i18n::redact_ip_error("无法解析地址 secret.host (域名服务器无响应)") ==
                  "无法解析地址 ***.***.***.*** (域名服务器无响应)");

            // Newly added 5-language kStrings entries translate across Ru/Hu/Es/Zh
            const char* added[] = {
                "CAPTAIN DOWN ",
                "%s nation declared war on you!",
                "Only the Host can advance the planet to the Space stage.",
                "the city was not bought: offer rejected",
                "City/Village Planner closed: target changed during live gameplay",
            };
            for (const char* k : added) {
                for (i18n::Lang l : {i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh}) {
                    std::string tr = i18n::tr_lang(l, k);
                    CHECK(!tr.empty() && tr != k);
                }
            }
        }

        // Stage E2: verify coop_core::run_frame_phases exact 9-phase order, diag_perf phase buckets,
        // prior-frame mode/world visibility in frame_receive, immediate urgent ACK without normal flush,
        // fresh state via net::state_due + single normal flush_now in frame_send_state, and unwind safety.
        {
            struct FrameHarness {
                struct FlushedBatch {
                    std::vector<std::string> msgs;
                    bool has_state = false;
                    uint32_t state_mode = 0;
                    uint32_t state_world = 0;
                    float state_x = 0.f;
                    float state_speed = 0.f;
                };

                diag_perf::PhaseTracker pt;
                double clock_s = 1.0;
                int enter_count = 0;
                int leave_count = 0;
                int begin_count = 0;
                int commit_count = 0;
                std::vector<std::string> steps;
                std::vector<diag_perf::Phase> top_buckets;

                // Simulated coop.cpp live state updated during frame_local_update
                uint32_t g_mode = 100u;
                uint32_t g_world = 10u;
                float local_x = 1.0f;
                float local_speed = 4.0f;
                // Incoming next-frame values committed in frame_local_update
                uint32_t next_mode = 100u;
                uint32_t next_world = 10u;
                float next_x = 1.0f;
                float next_speed = 4.0f;

                // Simulated net::Session receive/urgent-ACK/flush behavior
                bool incoming_triggers_urgent_ack = false;
                uint32_t rx_seen_mode = 0;
                uint32_t rx_seen_world = 0;
                int urgent_acks = 0;
                int normal_flushes = 0;
                int flushes_after_receive = -1;
                int flushes_before_drive = -1;
                std::vector<std::string> queued_msgs;
                bool queued_state = false;
                uint32_t queued_state_mode = 0;
                uint32_t queued_state_world = 0;
                float queued_state_x = 0.f;
                float queued_state_speed = 0.f;
                std::vector<FlushedBatch> flushed;

                // net::state_due tracking (matching frame_send_state)
                double last_send = 0.0;
                float sent_speed = 0.0f;
                int states_sent_this_frame = 0;

                // Optional fault injection for unwind test
                bool throw_in_world_ticks = false;

                void begin_frame()
                {
                    begin_count++;
                    steps.push_back("begin");
                    states_sent_this_frame = 0;
                    pt.begin_frame();
                }
                void enter_phase(diag_perf::Phase p)
                {
                    enter_count++;
                    top_buckets.push_back(p);
                    pt.enter_phase(p, clock_s);
                }
                void leave_phase(diag_perf::Phase p)
                {
                    leave_count++;
                    pt.leave_phase(p, clock_s);
                }
                void frame_observe(double)
                {
                    steps.push_back("frame_observe");
                    clock_s += 0.001; // 1 ms World
                }
                void frame_receive(double)
                {
                    steps.push_back("frame_receive");
                    // BUG-0231: frame_receive sees the previous frame's g_mode/g_world before frame_local_update
                    rx_seen_mode = g_mode;
                    rx_seen_world = g_world;
                    // Session::update_receive emits urgent ACK immediately when armed, without calling flush_now
                    if (incoming_triggers_urgent_ack) {
                        urgent_acks++;
                        steps.push_back("urgent_ack");
                    }
                    flushes_after_receive = normal_flushes;
                    clock_s += 0.002; // 2 ms Networking
                }
                void frame_votes_and_ui(double)
                {
                    steps.push_back("frame_votes_and_ui");
                    clock_s += 0.001; // 1 ms UI
                }
                void frame_world_ticks(double)
                {
                    steps.push_back("frame_world_ticks");
                    pt.enter_phase(diag_perf::Phase::NPC, clock_s);
                    clock_s += 0.002; // 2 ms nested NPC
                    pt.leave_phase(diag_perf::Phase::NPC, clock_s);
                    if (throw_in_world_ticks)
                        throw std::runtime_error("injected frame_world_ticks fault");
                    pt.enter_phase(diag_perf::Phase::Social, clock_s);
                    clock_s += 0.001; // 1 ms nested Social
                    pt.leave_phase(diag_perf::Phase::Social, clock_s);
                    queued_msgs.push_back("world_tick");
                    clock_s += 0.001; // 1 ms exclusive World
                }
                void frame_send_totals(double)
                {
                    steps.push_back("frame_send_totals");
                    queued_msgs.push_back("dna_total");
                    clock_s += 0.001; // 1 ms Networking
                }
                void frame_local_update(double)
                {
                    steps.push_back("frame_local_update");
                    g_mode = next_mode;
                    g_world = next_world;
                    local_x = next_x;
                    local_speed = next_speed;
                    clock_s += 0.001; // 1 ms exclusive World
                }
                void frame_stage_ticks(double)
                {
                    steps.push_back("frame_stage_ticks");
                    pt.enter_phase(diag_perf::Phase::Tribe, clock_s);
                    clock_s += 0.001; // 1 ms nested Tribe
                    pt.leave_phase(diag_perf::Phase::Tribe, clock_s);
                    pt.enter_phase(diag_perf::Phase::Civ, clock_s);
                    clock_s += 0.001; // 1 ms nested Civ
                    pt.leave_phase(diag_perf::Phase::Civ, clock_s);
                    pt.enter_phase(diag_perf::Phase::Space, clock_s);
                    clock_s += 0.001; // 1 ms nested Space
                    pt.leave_phase(diag_perf::Phase::Space, clock_s);
                    queued_msgs.push_back("stage_msg");
                    clock_s += 0.001; // 1 ms exclusive World
                }
                void frame_send_state(double now)
                {
                    steps.push_back("frame_send_state");
                    // Real net::state_due schedule + stop-at-once rule using fresh frame_local_update state
                    if (net::state_due(now, last_send, sent_speed, local_speed)) {
                        sent_speed = local_speed;
                        queued_state = true;
                        queued_state_mode = g_mode;
                        queued_state_world = g_world;
                        queued_state_x = local_x;
                        queued_state_speed = local_speed;
                        states_sent_this_frame++;
                        steps.push_back("send_state");
                    }
                    // Single normal flush at the end of frame_send_state carrying stage msgs + fresh state
                    normal_flushes++;
                    steps.push_back("flush_now");
                    FlushedBatch b;
                    b.msgs = std::move(queued_msgs);
                    queued_msgs.clear();
                    b.has_state = queued_state;
                    b.state_mode = queued_state_mode;
                    b.state_world = queued_state_world;
                    b.state_x = queued_state_x;
                    b.state_speed = queued_state_speed;
                    queued_state = false;
                    flushed.push_back(std::move(b));
                    clock_s += 0.002; // 2 ms Networking
                }
                void frame_drive(double)
                {
                    steps.push_back("frame_drive");
                    flushes_before_drive = normal_flushes;
                    clock_s += 0.001; // 1 ms World
                }
                void commit_frame()
                {
                    commit_count++;
                    steps.push_back("commit");
                    pt.commit_frame();
                }
            };

            // 1) Normal frame: verify exact 9-phase sequence, urgent ACK before flush, fresh state, single flush,
            //    and nesting-aware PhaseTracker totals.
            FrameHarness fh;
            fh.g_mode = 100u;
            fh.g_world = 10u;
            fh.next_mode = 200u;
            fh.next_world = 20u;
            fh.next_x = 42.5f;
            fh.next_speed = 5.0f;
            fh.incoming_triggers_urgent_ack = true;
            coop_core::run_frame_phases(fh, 1.000);

            const std::vector<std::string> expected_steps = {
                "begin",
                "frame_observe",
                "frame_receive",
                "urgent_ack",
                "frame_votes_and_ui",
                "frame_world_ticks",
                "frame_send_totals",
                "frame_local_update",
                "frame_stage_ticks",
                "frame_send_state",
                "send_state",
                "flush_now",
                "frame_drive",
                "commit",
            };
            CHECK(fh.steps == expected_steps);

            const std::vector<diag_perf::Phase> expected_buckets = {
                diag_perf::Phase::World,
                diag_perf::Phase::Networking,
                diag_perf::Phase::UI,
                diag_perf::Phase::World,
                diag_perf::Phase::Networking,
                diag_perf::Phase::World,
                diag_perf::Phase::Networking,
                diag_perf::Phase::World,
            };
            CHECK(fh.top_buckets == expected_buckets);
            CHECK(fh.enter_count == 8 && fh.leave_count == 8);
            CHECK(fh.begin_count == 1 && fh.commit_count == 1);

            // frame_receive saw prior-frame g_mode/g_world and emitted urgent ACK with 0 normal flushes
            CHECK(fh.rx_seen_mode == 100u && fh.rx_seen_world == 10u);
            CHECK(fh.urgent_acks == 1 && fh.flushes_after_receive == 0);
            // Exactly one normal flush in frame_send_state carrying totals + stage msgs + fresh state, before frame_drive
            CHECK(fh.normal_flushes == 1 && fh.flushes_before_drive == 1);
            CHECK(fh.flushed.size() == 1);
            CHECK(fh.flushed[0].has_state);
            CHECK(fh.flushed[0].state_mode == 200u && fh.flushed[0].state_world == 20u);
            CHECK(fh.flushed[0].state_x == 42.5f && fh.flushed[0].state_speed == 5.0f);
            CHECK(fh.flushed[0].msgs == (std::vector<std::string>{"world_tick", "dna_total", "stage_msg"}));

            // PhaseTracker exclusive sums: World = 1+1+1+1+1 = 5 ms, Net = 2+1+2 = 5 ms, UI = 1 ms,
            // NPC = 2 ms, Social = 1 ms, Tribe = 1 ms, Civ = 1 ms, Space = 1 ms
            auto sum_near = [](const diag_perf::Summary& s, double ms) {
                return s.count == 1 && s.avg_ms > ms - 0.15 && s.avg_ms < ms + 0.15;
            };
            CHECK(sum_near(fh.pt.summary(diag_perf::Phase::World), 5.0));
            CHECK(sum_near(fh.pt.summary(diag_perf::Phase::Networking), 5.0));
            CHECK(sum_near(fh.pt.summary(diag_perf::Phase::UI), 1.0));
            CHECK(sum_near(fh.pt.summary(diag_perf::Phase::NPC), 2.0));
            CHECK(sum_near(fh.pt.summary(diag_perf::Phase::Social), 1.0));
            CHECK(sum_near(fh.pt.summary(diag_perf::Phase::Tribe), 1.0));
            CHECK(sum_near(fh.pt.summary(diag_perf::Phase::Civ), 1.0));
            CHECK(sum_near(fh.pt.summary(diag_perf::Phase::Space), 1.0));

            // 2) Non-period frame (dt=16ms < 50ms) with stop transition (5.0 -> 0.0 m/s): net::state_due fires
            //    immediately and flushes fresh stopped state in the same single normal flush.
            fh.steps.clear();
            fh.incoming_triggers_urgent_ack = false;
            fh.next_x = 45.0f;
            fh.next_speed = 0.0f;
            coop_core::run_frame_phases(fh, 1.016);
            CHECK(fh.rx_seen_mode == 200u && fh.rx_seen_world == 20u);
            CHECK(fh.urgent_acks == 1);
            CHECK(fh.states_sent_this_frame == 1);
            CHECK(fh.normal_flushes == 2 && fh.flushed.size() == 2);
            CHECK(fh.flushed[1].has_state && fh.flushed[1].state_x == 45.0f && fh.flushed[1].state_speed == 0.0f);

            // 3) Steady non-period frame (dt=16ms, stopped -> stopped): no redundant state packet, still 1 flush_now
            //    for stage messages so stage work is not delayed by a frame.
            fh.steps.clear();
            coop_core::run_frame_phases(fh, 1.032);
            CHECK(fh.states_sent_this_frame == 0);
            CHECK(fh.normal_flushes == 3 && fh.flushed.size() == 3);
            CHECK(!fh.flushed[2].has_state);
            CHECK(fh.flushed[2].msgs == (std::vector<std::string>{"world_tick", "dna_total", "stage_msg"}));

            // 4) Exception guard & teardown safety: a throwing phase unwinds its Scope (leave_phase balanced),
            //    skips commit_frame and flush_now, and the following frame starts cleanly without stuck depth.
            fh.steps.clear();
            fh.throw_in_world_ticks = true;
            bool caught = false;
            try {
                coop_core::run_frame_phases(fh, 1.100);
            } catch (const std::runtime_error&) {
                caught = true;
            }
            CHECK(caught);
            CHECK(fh.enter_count == fh.leave_count); // RAII Scope unwound the throwing World phase
            CHECK(fh.commit_count == 3);             // partial frame was not committed
            CHECK(fh.normal_flushes == 3);           // no partial flush_now after throw

            fh.steps.clear();
            fh.throw_in_world_ticks = false;
            coop_core::run_frame_phases(fh, 1.150);
            CHECK(fh.enter_count == fh.leave_count);
            CHECK(fh.commit_count == 4);
            CHECK(fh.normal_flushes == 4);
            CHECK(fh.pt.summary(diag_perf::Phase::World).count == 4);
        }
        // BUG-2220: Disconnect extracts Creature cocoon effects before kSession reset and releases them once at pump
        {
            auto saved_fanout = lifecycle::fanout();
            auto saved_state = lifecycle::state();
            lifecycle::fanout() = {};
            lifecycle::state() = {};

            struct FakeFx {
                bool active = true;
                int stops = 0;
                int releases = 0;
            };
            struct FakeCocoon {
                void* puppet = nullptr;
                cocoon::FxHandle glow;
            };
            static FakeFx fx_glow, fx_shell;
            static int body = 0;
            static uint32_t cur_mode = 7, cur_world = 17;
            static std::map<uint8_t, FakeCocoon> active_c;
            static std::vector<cocoon::FxHandle> once_fx;
            static cocoon::FxDisposalQueue pending_fx;
            static int pose_unheld = 0;

            auto reset_scene = [&] {
                fx_glow = {true, 0, 0};
                fx_shell = {true, 0, 0};
                cur_mode = 7;
                cur_world = 17;
                active_c.clear();
                once_fx.clear();
                pending_fx.clear();
                pose_unheld = 0;
                lifecycle::fanout().game_queue.clear();
                lifecycle::fanout().pending.clear();
                active_c[1] = {&body, {&fx_glow, 7, 17, cocoon::kFxGlow}};
                once_fx.push_back({&fx_shell, 7, 17, cocoon::kFxShell});
            };

            auto extract_all = []() {
                for (auto& [id, c] : active_c) {
                    (void)id;
                    pending_fx.enqueue(c.glow);
                    if (c.puppet)
                        pose_unheld++;
                }
                pending_fx.enqueue_all(once_fx);
                active_c.clear();
            };

            auto flush_pending = []() {
                pending_fx.drain(
                    cur_mode, cur_world,
                    [](void* p) { return static_cast<FakeFx*>(p)->active; },
                    [](void* p) {
                        auto* f = static_cast<FakeFx*>(p);
                        f->stops++;
                        f->active = false;
                    },
                    [](void* p) { static_cast<FakeFx*>(p)->releases++; });
            };

            auto held_active = []() -> size_t { return active_c.size() + once_fx.size(); };

            lifecycle::HookReg h_ext("cocoon.session_extract",
                                     lifecycle::kSessionEnd | lifecycle::kWorldChange, -60,
                                     [](const lifecycle::Ctx&) {
                                         for (auto& [id, c] : active_c) {
                                             (void)id;
                                             pending_fx.enqueue(c.glow);
                                             if (c.puppet)
                                                 pose_unheld++;
                                         }
                                         pending_fx.enqueue_all(once_fx);
                                         active_c.clear();
                                     },
                                     false);
            lifecycle::HookReg h_end("cocoon.session_end_fx", lifecycle::kSessionEnd, -50,
                                     [](const lifecycle::Ctx&) {
                                         pending_fx.drain(
                                             cur_mode, cur_world,
                                             [](void* p) { return static_cast<FakeFx*>(p)->active; },
                                             [](void* p) {
                                                 auto* f = static_cast<FakeFx*>(p);
                                                 f->stops++;
                                                 f->active = false;
                                             },
                                             [](void* p) { static_cast<FakeFx*>(p)->releases++; });
                                     },
                                     true);
            lifecycle::Reg s_partners("cocoon.partners", lifecycle::kSession | lifecycle::kWorld, nullptr,
                                      []() {
                                          for (auto& [id, c] : active_c) {
                                              (void)id;
                                              pending_fx.enqueue(c.glow);
                                              if (c.puppet)
                                                  pose_unheld++;
                                          }
                                          pending_fx.enqueue_all(once_fx);
                                          active_c.clear();
                                      },
                                      held_active);
            (void)extract_all;
            (void)flush_pending;

            auto end_session_sim = [&](bool disconnect) {
                lifecycle::Ctx c;
                c.event = lifecycle::kSessionEnd;
                c.path = disconnect ? 2 : 0;
                lifecycle::fanout().state_resets = true;
                lifecycle::fire(c, !disconnect);
            };

            // 1. Control: Voluntary Leave (game_ok = true) stops & releases both effects immediately once.
            reset_scene();
            end_session_sim(false);
            CHECK(fx_glow.stops == 1 && fx_glow.releases == 1 && !fx_glow.active);
            CHECK(fx_shell.stops == 1 && fx_shell.releases == 1 && !fx_shell.active);
            CHECK(pose_unheld == 1);
            CHECK(held_active() == 0 && pending_fx.size() == 0 && lifecycle::left(lifecycle::kSession).empty());
            lifecycle::pump_game();
            end_session_sim(false); // repeat teardown is safe
            CHECK(fx_glow.stops == 1 && fx_glow.releases == 1 && fx_shell.stops == 1 && fx_shell.releases == 1);

            // 2. Regression (BUG-2220): Disconnect (game_ok = false) clears active state with 0 early game calls,
            //    tracks pending disposal separately, and stops & releases both effects once on pump_game().
            reset_scene();
            end_session_sim(true);
            CHECK(fx_glow.stops == 0 && fx_glow.releases == 0 && fx_shell.stops == 0 && fx_shell.releases == 0);
            CHECK(pose_unheld == 1);
            CHECK(held_active() == 0 && lifecycle::left(lifecycle::kSession).empty());
            CHECK(pending_fx.size() == 2);
            lifecycle::pump_game();
            CHECK(fx_glow.stops == 1 && fx_glow.releases == 1 && !fx_glow.active);
            CHECK(fx_shell.stops == 1 && fx_shell.releases == 1 && !fx_shell.active);
            CHECK(pending_fx.size() == 0 && held_active() == 0);
            // Repeat pump & repeat teardown produce zero extra stops/releases.
            lifecycle::pump_game();
            end_session_sim(true);
            lifecycle::pump_game();
            CHECK(fx_glow.stops == 1 && fx_glow.releases == 1 && fx_shell.stops == 1 && fx_shell.releases == 1);

            // 3. Control: Native world changed before pump_game -> drops stale handles with 0 stops/releases.
            reset_scene();
            end_session_sim(true);
            CHECK(pending_fx.size() == 2);
            cur_world = 18;
            lifecycle::pump_game();
            CHECK(fx_glow.stops == 0 && fx_glow.releases == 0 && fx_shell.stops == 0 && fx_shell.releases == 0);
            CHECK(pending_fx.size() == 0);

            // 4. Control: Disconnect followed by immediate Unload (game_ok = true) before pump still releases once.
            reset_scene();
            end_session_sim(true);
            CHECK(pending_fx.size() == 2 && fx_glow.releases == 0);
            end_session_sim(false);
            CHECK(fx_glow.stops == 1 && fx_glow.releases == 1 && !fx_glow.active);
            CHECK(fx_shell.stops == 1 && fx_shell.releases == 1 && !fx_shell.active);
            CHECK(pending_fx.size() == 0);

            lifecycle::fanout() = std::move(saved_fanout);
            lifecycle::state() = std::move(saved_state);
        }
        // BUG-2223: same-pass slot reuse clears departed Creature cocoon state synchronously and limits
        // relook preservation to the same slot incarnation (join_serial)
        {
            auto saved_fanout = lifecycle::fanout();
            auto saved_state = lifecycle::state();
            lifecycle::fanout() = {};
            lifecycle::state() = {};

            struct FakeFx {
                bool active = true;
                int stops = 0;
                int releases = 0;
            };
            struct FakeCocoon {
                void* puppet = nullptr;
                uint32_t owner_serial = 0;
                cocoon::FxHandle glow;
            };
            static FakeFx fx_glow;
            static int body_a = 0, body_a_rebuilt = 0, body_b = 0;
            static std::map<uint8_t, FakeCocoon> active_c;
            static cocoon::FxDisposalQueue pending_fx;
            static cocoon::SlotTable slots;
            static int wraps = 0;

            auto detach_slot = [](uint8_t id) {
                auto it = active_c.find(id);
                if (it == active_c.end())
                    return;
                pending_fx.enqueue(it->second.glow);
                active_c.erase(it);
            };
            auto flush_fx = []() {
                pending_fx.drain(
                    7u, 17u,
                    [](void* p) { return static_cast<FakeFx*>(p)->active; },
                    [](void* p) {
                        auto* f = static_cast<FakeFx*>(p);
                        f->stops++;
                        f->active = false;
                    },
                    [](void* p) { static_cast<FakeFx*>(p)->releases++; });
            };
            auto is_active = [](uint8_t id) {
                auto it = active_c.find(id);
                return it != active_c.end() && slots.matches(id, it->second.owner_serial);
            };
            auto puppet_gone = [&](uint8_t id, void* p, bool keep_state) {
                (void)p;
                auto it = active_c.find(id);
                if (it == active_c.end())
                    return;
                if (!slots.can_preserve_relook(id, it->second.owner_serial, keep_state)) {
                    pending_fx.enqueue(it->second.glow);
                    active_c.erase(it);
                    return;
                }
                // Preserve for same-incarnation visual rebuild; stop old glow so new body creates fresh one.
                cocoon::release_fx_handle(
                    it->second.glow, 7u, 17u, true,
                    [](void* ptr) { return static_cast<FakeFx*>(ptr)->active; },
                    [](void* ptr) {
                        auto* f = static_cast<FakeFx*>(ptr);
                        f->stops++;
                        f->active = false;
                    },
                    [](void* ptr) { static_cast<FakeFx*>(ptr)->releases++; });
                it->second.puppet = nullptr;
            };
            auto back_wrap = [&](uint8_t id, void* p) -> bool {
                auto it = active_c.find(id);
                if (it == active_c.end())
                    return false;
                if (!slots.matches(id, it->second.owner_serial)) {
                    detach_slot(id);
                    flush_fx();
                    return false;
                }
                if (it->second.puppet != p) {
                    it->second.puppet = p;
                    wraps++;
                }
                return true;
            };

            lifecycle::HookReg h_det("cocoon.player_leave",
                                     lifecycle::kPlayerLeave | lifecycle::kPlayerJoin, -40,
                                     [](const lifecycle::Ctx& c) {
                                         if (c.event == lifecycle::kPlayerLeave) {
                                             auto it = active_c.find(c.player);
                                             if (it != active_c.end()) {
                                                 pending_fx.enqueue(it->second.glow);
                                                 active_c.erase(it);
                                             }
                                             slots.on_leave(c.player, c.join_serial);
                                         } else if (c.event == lifecycle::kPlayerJoin) {
                                             slots.on_join(c.player, c.join_serial);
                                             auto it = active_c.find(c.player);
                                             if (it != active_c.end() &&
                                                 !slots.matches(c.player, it->second.owner_serial)) {
                                                 pending_fx.enqueue(it->second.glow);
                                                 active_c.erase(it);
                                             }
                                         }
                                     },
                                     false);
            lifecycle::HookReg h_fx("cocoon.player_fx",
                                    lifecycle::kPlayerLeave | lifecycle::kPlayerJoin, 0,
                                    [](const lifecycle::Ctx&) {
                                        pending_fx.drain(
                                            7u, 17u,
                                            [](void* p) { return static_cast<FakeFx*>(p)->active; },
                                            [](void* p) {
                                                auto* f = static_cast<FakeFx*>(p);
                                                f->stops++;
                                                f->active = false;
                                            },
                                            [](void* p) { static_cast<FakeFx*>(p)->releases++; });
                                    },
                                    true);

            auto seed_partner = [&](uint32_t join_serial) {
                fx_glow = {true, 0, 0};
                active_c.clear();
                pending_fx.clear();
                slots.reset();
                wraps = 0;
                lifecycle::fanout().game_queue.clear();
                lifecycle::fanout().pending.clear();
                uint32_t tok = join_serial ? slots.on_join(1u, join_serial) : slots.current_or_bind(1u);
                active_c[1] = {&body_a, tok, {&fx_glow, 7u, 17u, cocoon::kFxGlow}};
            };

            // 1. Regression (BUG-2223): Same-pass Leave(1) + Join(1) with relook=true before pump
            //    must clear cocoon state immediately, release old glow at pump, and create 0 wraps on replacement.
            seed_partner(10u);
            puppet_gone(1u, &body_a, true); // partner A's body was already being rebuilt
            CHECK(is_active(1u));
            fx_glow = {true, 0, 0};
            active_c[1].glow = {&fx_glow, 7u, 17u, cocoon::kFxGlow};
            lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1u, 10u);
            puppet_gone(1u, nullptr, true); // despawn forwards r.relook == true
            CHECK(!is_active(1u) && fx_glow.stops == 0 && fx_glow.releases == 0);
            lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1u, 11u);
            lifecycle::pump_game();
            CHECK(!is_active(1u));
            CHECK(fx_glow.stops == 1 && fx_glow.releases == 1 && !fx_glow.active);
            if (is_active(1u))
                back_wrap(1u, &body_b);
            CHECK(wraps == 0 && !back_wrap(1u, &body_b));

            // 2. Regression with fallback serial 0 (tests / callers passing join_serial == 0): still no wrap!
            seed_partner(0u);
            lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1u, 0u);
            puppet_gone(1u, &body_a, true);
            lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1u, 0u);
            lifecycle::pump_game();
            CHECK(!is_active(1u) && !back_wrap(1u, &body_b) && wraps == 0);
            CHECK(fx_glow.stops == 1 && fx_glow.releases == 1);

            // 3. Control: Intermediate pump between Leave(1) and Join(1) with relook=true -> 0 wraps, 1 release.
            seed_partner(10u);
            lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1u, 10u);
            puppet_gone(1u, &body_a, true);
            lifecycle::pump_game();
            lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1u, 11u);
            lifecycle::pump_game();
            CHECK(!is_active(1u) && !back_wrap(1u, &body_b) && wraps == 0);
            CHECK(fx_glow.stops == 1 && fx_glow.releases == 1);

            // 4. Control: Same-pass Leave(1) + Join(1) with relook=false -> 0 wraps, 1 release.
            seed_partner(10u);
            lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1u, 10u);
            puppet_gone(1u, &body_a, false);
            lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1u, 11u);
            lifecycle::pump_game();
            CHECK(!is_active(1u) && !back_wrap(1u, &body_b) && wraps == 0);
            CHECK(fx_glow.stops == 1 && fx_glow.releases == 1);

            // 5. Control: Real same-player visual rebuild (same incarnation, no departure) retains cocoon & wraps new body.
            seed_partner(10u);
            puppet_gone(1u, &body_a, true);
            CHECK(is_active(1u));
            CHECK(back_wrap(1u, &body_a_rebuilt));
            CHECK(wraps == 1 && active_c[1].puppet == &body_a_rebuilt);

            // 6. Control: Ghost-replacement Join(1, serial=11) without prior Leave(1) still clears old cocoon & releases fx.
            seed_partner(10u);
            puppet_gone(1u, &body_a, true);
            fx_glow = {true, 0, 0};
            active_c[1].glow = {&fx_glow, 7u, 17u, cocoon::kFxGlow};
            lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1u, 11u);
            lifecycle::pump_game();
            CHECK(!is_active(1u) && !back_wrap(1u, &body_b) && wraps == 0);
            CHECK(fx_glow.stops == 1 && fx_glow.releases == 1);

            lifecycle::fanout() = std::move(saved_fanout);
            lifecycle::state() = std::move(saved_state);
        }
        // BUG-2207: competing hit/world bursts must not discard keyed avatar stops in the callback queue;
        // preserve identity/pool/key coalescing, stop-then-restart order, and world fx reference handling.
        {
            printf("effects callback ring stop admission & ordering (BUG-2207)\n");
            struct SentKey {
                uint32_t key = 0;
                uint8_t pool = 0;
            };
            struct WirePkt {
                bool stop = false;
                uint8_t pool = 0;
                uint32_t id = 0;
                uint32_t key = 0;
            };
            int av = 0, npc_body = 0;
            auto make_local = [](void* c, uint32_t ser, effects::LocalFxEvent ev) {
                effects::Pending p;
                p.creature_ref = {c, ser, 0u};
                p.ev = ev;
                return p;
            };
            auto make_hit = [](uint32_t id) {
                effects::Pending p;
                p.hit = true;
                p.id = id;
                return p;
            };

            auto run_avatar_relay = [&](effects::PendingQueue& q, void* cur_av, uint32_t cur_ser,
                                        std::vector<SentKey>& sent_keys, std::vector<WirePkt>& wire,
                                        int& hits_seen, int& npc_stops_seen) {
                effects::Pending p;
                while (q.pop(p)) {
                    if (p.hit) {
                        hits_seen++;
                        continue;
                    }
                    if (p.world)
                        continue;
                    if (p.creature_ref.p == &npc_body && p.creature_ref.serial == 99u) {
                        if (p.ev.stop)
                            npc_stops_seen++;
                        continue;
                    }
                    if (p.creature_ref.p != cur_av || p.creature_ref.serial != cur_ser)
                        continue;
                    if (p.ev.stop) {
                        const uint8_t sp = effects::stop_pool_ns(p.ev.pool);
                        size_t i = 0;
                        while (i < sent_keys.size() && !(sent_keys[i].key == p.ev.key && sent_keys[i].pool == sp))
                            ++i;
                        if (i == sent_keys.size())
                            continue;
                        sent_keys[i] = sent_keys.back();
                        sent_keys.pop_back();
                        wire.push_back({true, p.ev.pool, p.ev.id, p.ev.key});
                    } else {
                        const uint32_t tk = (p.ev.pool == 3) ? p.ev.extra : p.ev.key;
                        const uint8_t tp = effects::stop_pool_ns(p.ev.pool);
                        if ((p.ev.pool == 1 || p.ev.pool == 2 || (p.ev.pool == 3 && p.ev.extra != 0)) && tk != 0) {
                            bool have = false;
                            for (const auto& sk : sent_keys)
                                have |= (sk.key == tk && sk.pool == tp);
                            if (!have && sent_keys.size() < 64)
                                sent_keys.push_back({tk, tp});
                        }
                        wire.push_back({false, p.ev.pool, p.ev.id, p.ev.key});
                    }
                }
            };

            // 1. Regression + control: 254, 255, and 256 competing hits BEFORE stop, SPLIT around stop, and
            //    around stop-then-restart; unrelated pool-3 key with same numeric key stays unaffected.
            for (int hits : {254, 255, 256}) {
                // 1a. All competing hits before Stop(key=7, pool=0), with pool-3 key=7 also active.
                {
                    effects::PendingQueue q;
                    std::vector<SentKey> sent_keys;
                    std::vector<WirePkt> wire;
                    int hits_seen = 0, npc_stops = 0;
                    CHECK(q.push(make_local(&av, 1u, {100u, 7u, 1u, false, 0u})));
                    CHECK(q.push(make_local(&av, 1u, {200u, 2u, 3u, false, 7u})));
                    run_avatar_relay(q, &av, 1u, sent_keys, wire, hits_seen, npc_stops);
                    CHECK(wire.size() == 2u && sent_keys.size() == 2u);
                    wire.clear();

                    for (int i = 0; i < hits; ++i)
                        q.push(make_hit((uint32_t)(1000 + i)));
                    CHECK(q.push(make_local(&av, 1u, {0u, 7u, 0u, true, 0u})));
                    run_avatar_relay(q, &av, 1u, sent_keys, wire, hits_seen, npc_stops);
                    CHECK(wire.size() == 1u && wire[0].stop && wire[0].pool == 0u && wire[0].key == 7u);
                    // Unrelated pool-3 key 7 remains active and can still be stopped later.
                    CHECK(sent_keys.size() == 1u && sent_keys[0].pool == 3u && sent_keys[0].key == 7u);
                    CHECK(q.push(make_local(&av, 1u, {0u, 7u, 3u, true, 0u})));
                    wire.clear();
                    run_avatar_relay(q, &av, 1u, sent_keys, wire, hits_seen, npc_stops);
                    CHECK(wire.size() == 1u && wire[0].stop && wire[0].pool == 3u && wire[0].key == 7u);
                    CHECK(sent_keys.empty());
                }

                // 1b. Competing hits before Stop(key=7) AND immediate restart Start(key=7) in the same frame,
                //     followed by more hits: stop executes ONCE before the new start, and the new start survives!
                {
                    effects::PendingQueue q;
                    std::vector<SentKey> sent_keys;
                    std::vector<WirePkt> wire;
                    int hits_seen = 0, npc_stops = 0;
                    CHECK(q.push(make_local(&av, 1u, {100u, 7u, 1u, false, 0u})));
                    run_avatar_relay(q, &av, 1u, sent_keys, wire, hits_seen, npc_stops);
                    wire.clear();

                    for (int i = 0; i < hits; ++i)
                        q.push(make_hit((uint32_t)(2000 + i)));
                    CHECK(q.push(make_local(&av, 1u, {0u, 7u, 0u, true, 0u})));
                    CHECK(q.push(make_local(&av, 1u, {0u, 7u, 0u, true, 0u}))); // duplicate stop coalesces
                    CHECK(q.push(make_local(&av, 1u, {101u, 7u, 1u, false, 0u})));
                    for (int i = 0; i < 10; ++i)
                        q.push(make_hit((uint32_t)(3000 + i)));
                    run_avatar_relay(q, &av, 1u, sent_keys, wire, hits_seen, npc_stops);
                    CHECK(wire.size() == 2u);
                    if (wire.size() == 2u) {
                        CHECK(wire[0].stop && wire[0].key == 7u);
                        CHECK(!wire[1].stop && wire[1].id == 101u && wire[1].key == 7u);
                    }
                    // New start survived and stays tracked for a later stop.
                    CHECK(sent_keys.size() == 1u && sent_keys[0].key == 7u && sent_keys[0].pool == 0u);
                }

                // 1c. Competing hits split around Stop(key=7) + Start(key=7) + Stop(key=7) in the same frame:
                //     coalescing the later stop must update causal order so the key ends stopped, not looping!
                {
                    effects::PendingQueue q;
                    std::vector<SentKey> sent_keys;
                    std::vector<WirePkt> wire;
                    int hits_seen = 0, npc_stops = 0;
                    CHECK(q.push(make_local(&av, 1u, {100u, 7u, 1u, false, 0u})));
                    run_avatar_relay(q, &av, 1u, sent_keys, wire, hits_seen, npc_stops);
                    wire.clear();

                    const int half = hits / 2;
                    for (int i = 0; i < half; ++i)
                        q.push(make_hit((uint32_t)(4000 + i)));
                    CHECK(q.push(make_local(&av, 1u, {0u, 7u, 0u, true, 0u})));
                    CHECK(q.push(make_local(&av, 1u, {102u, 7u, 1u, false, 0u})));
                    for (int i = half; i < hits; ++i)
                        q.push(make_hit((uint32_t)(4000 + i)));
                    CHECK(q.push(make_local(&av, 1u, {0u, 7u, 0u, true, 0u})));
                    run_avatar_relay(q, &av, 1u, sent_keys, wire, hits_seen, npc_stops);
                    CHECK(sent_keys.empty());
                    CHECK(!wire.empty() && wire.back().stop && wire.back().key == 7u);
                }
            }

            // 2. Identity & pool separation during coalescing: different creature, different serial, and
            //    different pool namespace (0 vs 3) must NOT coalesce with each other.
            {
                effects::PendingQueue q;
                std::vector<SentKey> sent_keys;
                std::vector<WirePkt> wire;
                int hits_seen = 0, npc_stops = 0;
                CHECK(q.push(make_local(&av, 1u, {100u, 9u, 1u, false, 0u})));
                CHECK(q.push(make_local(&av, 1u, {200u, 1u, 3u, false, 9u})));
                run_avatar_relay(q, &av, 1u, sent_keys, wire, hits_seen, npc_stops);
                wire.clear();

                for (int i = 0; i < 256; ++i)
                    q.push(make_hit((uint32_t)(5000 + i)));
                CHECK(q.push(make_local(&av, 1u, {0u, 9u, 0u, true, 0u})));
                CHECK(q.push(make_local(&av, 2u, {0u, 9u, 0u, true, 0u})));      // different serial
                CHECK(q.push(make_local(&av, 1u, {0u, 9u, 3u, true, 0u})));      // different pool namespace
                CHECK(q.push(make_local(&npc_body, 99u, {0u, 9u, 0u, true, 0u}))); // different creature
                run_avatar_relay(q, &av, 1u, sent_keys, wire, hits_seen, npc_stops);
                CHECK(wire.size() == 2u);
                CHECK(sent_keys.empty());
                CHECK(npc_stops == 1);
            }

            // 3. World fx reference accounting: 256 queued world effects release overflow immediately,
            //    stop still admitted on top of 255 queued world refs, clear(true) releases all 255 refs once,
            //    and clear(false) releases 0 (torn-down world).
            {
                effects::PendingQueue q;
                int fx_slots[260]{};
                int released = 0;
                int immediate_rejected = 0;
                for (int i = 0; i < 256; ++i) {
                    effects::Pending p;
                    p.world = true;
                    p.fx_ref = true;
                    p.fx = &fx_slots[i];
                    p.id = (uint32_t)(7000 + i);
                    if (!q.push(p)) {
                        immediate_rejected++;
                        released++;
                    }
                }
                CHECK(immediate_rejected == 1 && released == 1);
                CHECK(q.push(make_local(&av, 1u, {0u, 11u, 0u, true, 0u})));
                q.clear(true, [&](void* ptr) {
                    CHECK(ptr != nullptr);
                    released++;
                });
                CHECK(released == 256);
                effects::Pending dummy;
                CHECK(!q.pop(dummy));

                // Torn-down world: clear(false) drops without calling release callback.
                int torn_released = 0;
                effects::Pending wp;
                wp.world = true;
                wp.fx_ref = true;
                wp.fx = &fx_slots[0];
                wp.id = 7999u;
                CHECK(q.push(wp));
                q.clear(false, [&](void*) { torn_released++; });
                CHECK(torn_released == 0 && !q.pop(dummy));
            }

            // 4. ThreadSanitizer check: concurrent producer pushing hits + 24 distinct keyed stops while
            //    consumer pops must deliver all 24 stops with zero data races.
            {
                effects::PendingQueue q;
                std::atomic<bool> done{false};
                bool prod_ok = true;
                std::thread prod([&] {
                    for (uint32_t k = 1; k <= 24; ++k) {
                        for (int h = 0; h < 20; ++h)
                            q.push(make_hit(8000u + k * 32u + (uint32_t)h));
                        if (!q.push(make_local(&av, 1u, {0u, k, 0u, true, 0u})))
                            prod_ok = false;
                    }
                    done.store(true, std::memory_order_release);
                });
                uint32_t stop_mask = 0;
                int stops_popped = 0;
                effects::Pending item;
                for (;;) {
                    if (q.pop(item)) {
                        if (!item.hit && !item.world && item.ev.stop) {
                            stops_popped++;
                            if (item.ev.key >= 1 && item.ev.key <= 24)
                                stop_mask |= (1u << (item.ev.key - 1));
                        }
                    } else if (done.load(std::memory_order_acquire)) {
                        break;
                    }
                }
                prod.join();
                while (q.pop(item)) {
                    if (!item.hit && !item.world && item.ev.stop) {
                        stops_popped++;
                        if (item.ev.key >= 1 && item.ev.key <= 24)
                            stop_mask |= (1u << (item.ev.key - 1));
                    }
                }
                CHECK(prod_ok && stops_popped == 24 && stop_mask == ((1u << 24) - 1u));
            }
        }
        // BUG-2205: avatar FX guarantees stop capacity before relaying any keyed start (63/64/65 keys),
        // retires oldest key explicitly when full, preserves pool namespaces, and handles burst + avatar replacement.
        {
            printf("avatar fx keyed stop capacity & eviction (BUG-2205)\n");
            struct WirePkt {
                bool stop = false;
                uint8_t pool = 0;
                uint32_t id = 0;
                uint32_t key = 0;
                uint32_t extra = 0;
            };
            struct Harness {
                effects::PendingQueue q;
                effects::SentKeyTable keys;
                void* av = nullptr;
                uint32_t av_serial = 1;
                bool prev_av_alive = false;
                double tokens = 20.0;
                double tokens_at = 0.0;
                double now = 1.0;
                uint32_t rate_drops = 0;
                uint32_t evicted_stops = 0;
                std::vector<WirePkt> wire;
                std::map<std::pair<uint8_t, uint32_t>, int> partner_active; // (pool_ns, key) -> active count (0 or 1)

                bool take_token()
                {
                    if (tokens_at <= 0.0)
                        tokens_at = now;
                    tokens += (now - tokens_at) * 40.0;
                    if (tokens > 40.0)
                        tokens = 40.0;
                    tokens_at = now;
                    if (tokens < 1.0)
                        return false;
                    tokens -= 1.0;
                    return true;
                }

                void emit_wire(const WirePkt& pkt)
                {
                    wire.push_back(pkt);
                    if (pkt.stop) {
                        const uint8_t ns = effects::stop_pool_ns(pkt.pool);
                        partner_active.erase({ns, pkt.key});
                    } else {
                        const uint32_t tk = (pkt.pool == 3) ? pkt.extra : pkt.key;
                        const uint8_t ns = effects::stop_pool_ns(pkt.pool);
                        if ((pkt.pool == 1 || pkt.pool == 2 || (pkt.pool == 3 && pkt.extra != 0)) && tk != 0)
                            partner_active[{ns, tk}] = 1;
                    }
                }

                void push_local(void* c, uint32_t ser, effects::LocalFxEvent ev)
                {
                    effects::Pending p;
                    p.creature_ref = {c, ser, 0u};
                    p.ev = ev;
                    q.push(p);
                }

                void push_hit(uint32_t id)
                {
                    effects::Pending p;
                    p.hit = true;
                    p.id = id;
                    q.push(p);
                }

                void drain(bool hits_consume_tokens = false)
                {
                    keys.sync_avatar(av, av_serial, prev_av_alive, [&](uint32_t old_key, uint8_t old_pool) {
                        evicted_stops++;
                        emit_wire({true, old_pool, 0u, old_key, 0u});
                    });
                    effects::Pending p;
                    while (q.pop(p)) {
                        if (p.hit) {
                            if (hits_consume_tokens && !take_token())
                                rate_drops++;
                            continue;
                        }
                        if (p.world)
                            continue;
                        if (p.creature_ref.p != av || p.creature_ref.serial != av_serial)
                            continue;
                        if (p.ev.stop) {
                            if (!p.ev.key || !keys.take(p.ev.key, p.ev.pool))
                                continue;
                            take_token(); // BUG-1252: stop always goes even when empty
                            emit_wire({true, p.ev.pool, p.ev.id, p.ev.key, 0u});
                        } else {
                            if (!p.ev.id)
                                continue;
                            if (!take_token()) {
                                rate_drops++;
                                continue;
                            }
                            const uint32_t tk = (p.ev.pool == 3) ? p.ev.extra : p.ev.key;
                            const uint8_t tp = effects::stop_pool_ns(p.ev.pool);
                            if ((p.ev.pool == 1 || p.ev.pool == 2 || (p.ev.pool == 3 && p.ev.extra != 0)) && tk != 0) {
                                keys.track_start(tk, tp, [&](uint32_t old_key, uint8_t old_pool) {
                                    evicted_stops++;
                                    emit_wire({true, old_pool, 0u, old_key, 0u});
                                });
                            }
                            emit_wire({false, p.ev.pool, p.ev.id, p.ev.key, p.ev.extra});
                        }
                    }
                }
            };

            int av1 = 0, av2 = 0;

            // 1. 63, 64, and 65 active keys with an otherwise empty ring: every relayed start can stop,
            //    and partner_active ends completely empty after stopping all keys.
            for (uint32_t count : {63u, 64u, 65u}) {
                Harness h;
                h.av = &av1;
                h.av_serial = 1u;
                for (uint32_t k = 1; k <= count; ++k) {
                    h.now += 0.1;
                    h.push_local(&av1, 1u, {k, k, 1u, false, 0u});
                    h.drain();
                }
                CHECK(h.rate_drops == 0 && h.q.qdropped.load() == 0);
                CHECK(h.keys.n <= effects::SentKeyTable::kCap);
                CHECK(h.partner_active.size() <= effects::SentKeyTable::kCap);
                // Key `count` (the newest start, including key 65!) MUST be stoppable!
                h.now += 0.1;
                h.push_local(&av1, 1u, {0u, count, 0u, true, 0u});
                h.drain();
                CHECK(h.partner_active.count({0u, count}) == 0u);
                // Stopping every remaining key leaves 0 active effects on the partner.
                for (uint32_t k = 1; k < count; ++k) {
                    h.now += 0.1;
                    h.push_local(&av1, 1u, {0u, k, 0u, true, 0u});
                    h.drain();
                }
                CHECK(h.partner_active.empty() && h.keys.n == 0u);
                if (count == 65u)
                    CHECK(h.evicted_stops == 1u);
                else
                    CHECK(h.evicted_stops == 0u);
            }

            // 2. Independent key namespaces (pool 0 vs pool 3) + rate-limited 65th start does NOT evict.
            {
                Harness h;
                h.av = &av1;
                h.av_serial = 1u;
                // Fill 63 pool-1 keys (1..63) + 1 pool-3 keyed effect with key=1 (same numeric key, different pool!).
                for (uint32_t k = 1; k <= 63; ++k) {
                    h.now += 0.1;
                    h.push_local(&av1, 1u, {k, k, 1u, false, 0u});
                    h.drain();
                }
                h.now += 0.1;
                h.push_local(&av1, 1u, {900u, 2u, 3u, false, 1u}); // pool 3, extra=1
                h.drain();
                CHECK(h.keys.n == 64u && h.evicted_stops == 0u);
                CHECK(h.keys.contains(1u, 0u) && h.keys.contains(1u, 3u));

                // Rate-limited 65th start must NOT evict key 1 (BUG-1761 invariant).
                h.tokens = 0.0;
                h.tokens_at = h.now;
                h.push_local(&av1, 1u, {65u, 65u, 1u, false, 0u});
                h.drain();
                CHECK(h.rate_drops == 1u && h.evicted_stops == 0u && h.keys.contains(1u, 0u) && h.keys.contains(1u, 3u));

                // Now with token available, starting key 65 evicts oldest ({1, pool 0}), leaving {1, pool 3} intact!
                h.now += 0.1;
                h.push_local(&av1, 1u, {65u, 65u, 1u, false, 0u});
                h.drain();
                CHECK(h.evicted_stops == 1u);
                CHECK(!h.keys.contains(1u, 0u) && h.keys.contains(1u, 3u) && h.keys.contains(65u, 0u));
                CHECK(h.partner_active.count({0u, 1u}) == 0u && h.partner_active.count({3u, 1u}) == 1u);
                // Stop pool-3 key 1 and pool-0 key 65.
                h.push_local(&av1, 1u, {0u, 1u, 3u, true, 0u});
                h.push_local(&av1, 1u, {0u, 65u, 0u, true, 0u});
                h.drain();
                CHECK(!h.keys.contains(1u, 3u) && !h.keys.contains(65u, 0u));
                CHECK(h.partner_active.count({3u, 1u}) == 0u && h.partner_active.count({0u, 65u}) == 0u);
            }

            // 3. Combined: 64-key limit + 256 competing hit burst (both draining hits and rate exhaustion)
            //    + avatar replacement (new pointer AND same-address recycled serial).
            {
                Harness h;
                h.av = &av1;
                h.av_serial = 1u;
                for (uint32_t k = 1; k <= 64; ++k) {
                    h.now += 0.1;
                    h.push_local(&av1, 1u, {k, k, 1u, false, 0u});
                    h.drain();
                }
                CHECK(h.keys.n == 64u && h.partner_active.size() == 64u);

                // Start key 65 (evicts key 1 with explicit stop), then saturate ring with 256 hits + Stop(65)!
                h.now += 0.1;
                h.push_local(&av1, 1u, {65u, 65u, 1u, false, 0u});
                h.drain();
                CHECK(h.evicted_stops == 1u && h.partner_active.count({0u, 1u}) == 0u &&
                      h.partner_active.count({0u, 65u}) == 1u);

                for (int i = 0; i < 256; ++i)
                    h.push_hit((uint32_t)(9000 + i));
                h.push_local(&av1, 1u, {0u, 65u, 0u, true, 0u});
                h.drain(true); // hits exhaust rate limiter AND fill non-local cap!
                CHECK(h.partner_active.count({0u, 65u}) == 0u && !h.keys.contains(65u, 0u));
                CHECK(h.keys.n == 63u);

                // Replace avatar av1#1 -> av2#2 with 63 old keys still active and stale av1 stop queued.
                h.now += 1.0;
                h.push_local(&av1, 1u, {0u, 64u, 0u, true, 0u}); // stale stop from departing av1
                h.av = &av2;
                h.av_serial = 2u;
                h.prev_av_alive = false;
                for (int i = 0; i < 256; ++i)
                    h.push_hit((uint32_t)(9500 + i));
                h.push_local(&av2, 2u, {700u, 700u, 1u, false, 0u});
                h.push_local(&av2, 2u, {0u, 700u, 0u, true, 0u});
                h.drain(false);
                // All 63 keys of av1 were explicitly retired, stale av1 stop produced no extra work,
                // and av2's start+stop completed cleanly leaving 0 active effects on partner!
                CHECK(h.evicted_stops == 1u + 63u);
                CHECK(h.keys.n == 0u && h.partner_active.empty());

                // Same-address recycled serial replacement (av2#2 -> av2#3): retires active keys cleanly too!
                h.now += 0.1;
                h.push_local(&av2, 2u, {701u, 701u, 1u, false, 0u});
                h.drain();
                CHECK(h.keys.n == 1u && h.partner_active.count({0u, 701u}) == 1u);
                h.av_serial = 3u;
                h.now += 0.1;
                h.drain();
                CHECK(h.keys.n == 0u && h.partner_active.empty());
            }
        }
    }
    // BUG-2252: own-species Creature toast gate, Host pre-reload puppet suppression, and cinematic puppet hide
    {
        // own_world_creature_ready: ready only when out of cinematic, egg, hatchling wait, transfer, load queue, teardown
        CHECK(game::own_world_creature_ready(false, false, false, false, false, false));
        CHECK(!game::own_world_creature_ready(true, false, false, false, false, false));  // cinematic playing
        CHECK(!game::own_world_creature_ready(false, true, false, false, false, false));  // avatar in egg
        CHECK(!game::own_world_creature_ready(false, false, true, false, false, false));  // hatchling waiting
        CHECK(!game::own_world_creature_ready(false, false, false, true, false, false));  // world transfer receiving
        CHECK(!game::own_world_creature_ready(false, false, false, false, true, false));  // world load queued
        CHECK(!game::own_world_creature_ready(false, false, false, false, false, true));  // leaving stage

        // puppet_visible_on_host_load: Host hides non-echo guests while load_wait or share_in_flight is active
        CHECK(game::puppet_visible_on_host_load(true, false, false, false));
        CHECK(!game::puppet_visible_on_host_load(true, false, true, false));
        CHECK(!game::puppet_visible_on_host_load(true, false, false, true));
        CHECK(!game::puppet_visible_on_host_load(true, false, true, true));
        CHECK(game::puppet_visible_on_host_load(true, true, true, true));    // echo test remote unaffected
        CHECK(game::puppet_visible_on_host_load(false, false, true, true));  // guest role unaffected

        // should_hide_puppet_in_cinematic: Creature puppets hidden during Creature cinematics only when fix is enabled
        CHECK(game::should_hide_puppet_in_cinematic(true, true, true, true));
        CHECK(!game::should_hide_puppet_in_cinematic(false, true, true, true)); // switch off
        CHECK(!game::should_hide_puppet_in_cinematic(true, false, true, true)); // non-Creature stage
        CHECK(!game::should_hide_puppet_in_cinematic(true, true, false, true)); // no cinematic
        CHECK(!game::should_hide_puppet_in_cinematic(true, true, true, false)); // no creature puppet
    }
    // BUG-2255: Cell meal toast formatting never mislabels raw food as "(DNA)" and accumulates real DNA deltas
    {
        printf("dna_ledger meal toast formatting & dna_delta gathering (BUG-2255)\n");
        using namespace dna_ledger;
        CHECK(notice_text({Cause::Meal, 1, 84, 5}, "Bob", false) == "+84 food (+5 DNA) from Bob's meals");
        CHECK(notice_text({Cause::Meal, kPartners, 84, 5}, "", false) == "+84 food (+5 DNA) from your partners' meals");
        CHECK(notice_text({Cause::Meal, 1, 12, 0}, "Bob", false) == "+12 food from Bob's meals");
        CHECK(notice_text({Cause::Meal, kPartners, 12, 0}, "", false) == "+12 food from your partners' meals");
        // Legacy callers omitting dna_delta (-1) still never label raw food as "(DNA)"
        CHECK(notice_text({Cause::Meal, 1, 20}, "Bob", false) == "+20 food from Bob's meals");
        CHECK(notice_text({Cause::Meal, kPartners, 20}, "", false) == "+20 food from your partners' meals");

        // Gathering merges food and dna_delta across multiple small meals in the 15 s window
        Notices n;
        n.add(Cause::Meal, 1, 8.f, 0.0, 0);
        n.add(Cause::Meal, 1, 8.f, 3.0, 1);
        n.add(Cause::Meal, 1, 12.f, 6.0, 1);
        auto due = n.due(kGatherMeals);
        CHECK(due.size() == 1 && due[0].amount == 28.f && due[0].dna_delta == 2);
        CHECK(notice_text(due[0], "Bob", false) == "+28 food (+2 DNA) from Bob's meals");

        // Gathering only 0-DNA bites stays food-only
        n.add(Cause::Meal, 2, 5.f, 20.0, 0);
        n.add(Cause::Meal, 2, 4.f, 22.0, 0);
        auto due2 = n.due(20.0 + kGatherMeals);
        CHECK(due2.size() == 1 && due2[0].amount == 9.f && due2[0].dna_delta == 0);
        CHECK(notice_text(due2[0], "Carol", false) == "+9 food from Carol's meals");
    }
    // BUG-2257: Parameterized Swarm text effect filter covers all 9 cEffectText IDs across all stages
    // and never blocks ordinary creature/world effects or stops.
    {
        printf("effects: parameterized Swarm text effect filter (BUG-2257)\n");
        const uint32_t kTextParamIds[9] = {
            0xD7BE955Cu, // Creature DNA gain
            0xDBF1AE1Fu, // Tribe food "+N" / Civ Sporebucks "+N"
            0xD2BF5747u, // Tribe food "-N"
            0xB2B0AE6Au, // Space planet floating text
            0x92D2D44Fu, // Space system floating text
            0x3E43E2D6u, // Space galaxy floating text
            0x5D707C59u, // Cell DNA "+N"
            0x1BA66B3Du, // Cell DNA "-N"
            0xA0B518B8u, // Editor currency "+N"
        };
        for (uint32_t id : kTextParamIds) {
            CHECK(effects::text_param_effect(id));
            CHECK(!effects::text_param_effect(id ^ 1u));
            CHECK(!effects::text_param_effect(id + 1u));
        }
        const uint32_t kAllowedIds[] = {
            0u,
            0x02C4C076u, // pool key of DnaGainEffect (not an effect id)
            0xE1B24DDBu, // mating call
            0x4EC6CD85u, // mating reply
            0x8A71529Cu, // crg_seamonster_attack
            0xE699F6E4u, // brain upgrade cinematic effect
            0x59A93586u, // crg_cocoon_create
            0x6F02369Du, // crg_cocoon_hold
            0x7BA80147u, // SG_ufo_heal
            0xDB6F2233u, // kTribeHutBuyFx
        };
        for (uint32_t id : kAllowedIds)
            CHECK(!effects::text_param_effect(id));

        // Simulate TX/RX filter gating with fix on vs off (stops must always pass even if id matches).
        auto allow_tx_or_rx = [](bool fix_on, bool stop, uint32_t id) {
            return stop || !fix_on || !effects::text_param_effect(id);
        };
        CHECK(!allow_tx_or_rx(true, false, 0xD7BE955Cu));
        CHECK(allow_tx_or_rx(false, false, 0xD7BE955Cu));
        CHECK(allow_tx_or_rx(true, true, 0xD7BE955Cu));
        CHECK(allow_tx_or_rx(true, false, 0xE1B24DDBu));
    }
    // BUG-2259: Silent save (0x0689C9B9) confirmation & SaveReqTracker channel isolation
    {
        printf("world: silent save confirmation and SaveReqTracker channel isolation (BUG-2259)\n");
        // 1. save_confirmed() helper across legacy box, silent completion, stale previous timestamps, and unconfirmed saves.
        CHECK(world::save_confirmed(0, 0, 0));
        CHECK(!world::save_confirmed(5000, 0, 0));
        CHECK(!world::save_confirmed(5000, 4999, 4999));
        CHECK(world::save_confirmed(5000, 5000, 0));
        CHECK(world::save_confirmed(5000, 0, 5000));
        CHECK(world::save_confirmed(5000, 4500, 5120));
        CHECK(world::save_confirmed(5000, 5200, 4500));

        // 2. SaveReqTracker: silent autosave acceptance + on_host_save confirmation.
        world::SaveReqTracker tr;
        uint64_t popped = 0;
        tr.on_posted(11, 1000, true, true);
        CHECK(tr.on_handler(1020, false, popped, true) && popped == 11 && tr.active_req == 11);
        tr.on_host_save();
        tr.on_silent_finished(true);
        CHECK(tr.confirmed_req == 11 && tr.active_req == 0);

        // 3. Failed silent save clears active_req so a subsequent manual save cannot falsely confirm req=12.
        tr.on_posted(12, 2000, true, true);
        CHECK(tr.on_handler(2010, false, popped, true) && popped == 12 && tr.active_req == 12);
        tr.on_silent_finished(false);
        CHECK(tr.active_req == 0);
        CHECK(!tr.on_handler(2100, false, popped, false) && popped == 0 && tr.active_req == 0);
        tr.on_host_save();
        CHECK(tr.confirmed_req == 11);

        // 4. Channel isolation: a manual 0x1CD20F0 save arriving while a silent autosave (req=13) is queued
        //    must NOT pop or confirm req=13; req=13 still completes when the silent handler runs.
        tr.on_posted(13, 3000, true, true);
        CHECK(!tr.on_handler(3020, false, popped, false) && popped == 0 && tr.active_req == 0);
        tr.on_host_save();
        CHECK(tr.confirmed_req == 11);
        CHECK(tr.on_handler(3040, false, popped, true) && popped == 13 && tr.active_req == 13);
        tr.on_host_save();
        tr.on_silent_finished(true);
        CHECK(tr.confirmed_req == 13 && tr.active_req == 0);

        // 5. External 0x0689C9B9 (data == nullptr, e.g. quit-to-menu / leave-planet) never steals a queued
        //    silent autosave token (req=14) and clears any active_req on accepted external save.
        tr.on_posted(14, 4000, true, true);
        tr.on_external_handler(false);
        tr.on_host_save();
        CHECK(tr.confirmed_req == 13);
        // Queued req=14 still intact for abort or execution.
        CHECK(tr.on_handler(4050, true, popped, true) && popped == 14 && tr.active_req == 0);
        tr.on_silent_finished(false);
        CHECK(tr.confirmed_req == 13 && tr.queued.empty());

        // 6. Unhooked fallback path (handler_hooked == false): failed silent save clears active_req cleanly.
        tr.on_posted(15, 5000, false, true);
        CHECK(tr.active_req == 15);
        tr.on_silent_finished(false);
        CHECK(tr.active_req == 0);
        tr.on_host_save();
        CHECK(tr.confirmed_req == 13);
    }
    if (g_fail) {
        printf("core_tests: %d FAILED\n", g_fail);
        return 1;
    }
    printf("core_tests: all passed\n");
    return 0;
}
