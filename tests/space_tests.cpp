// Native tests for the portable Space co-op decisions (space_logic.h): the co-op jump's target
// (BUG-0072) and the aborted-raid set (BUG-0136); the kept state of a rejoining guest (space_kept.h, C5)
// (make test; built with AddressSanitizer).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <set>

#include "captain_logic.h"
#include "net/interp.h"
#include "net/session.h"
#include "modes.h"
#define OWN_CAPTAIN_PORTABLE_ONLY
#include "own_captain.h"
#include "player_store.h"
#include "rejoin_kept.h"
#include "ship_editor_logic.h"
#include "space_allies.h"
#include "space_contracts.h"
#include "space_diplomacy.h"
#define SPACE_DISPATCH_PORTABLE_ONLY
#include "space_dispatch_internal.h"
#include "space_finale.h"
#include "space_kept.h"
#include "space_logic.h"
#include "space_rivals_logic.h"
#include "space_trade.h"
#include "squadron_logic.h"
#include "wire/space_contracts.h"
#include "wire/space_core.h"
#include "wire/space_diplomacy.h"
#include "wire/space_planets.h"
#include "wire/space_trade.h"
#include "world_id.h"
#include "worldobj_space.h"
#include <string>

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

using spacelogic::JumpPartner;

static void test_jump_target()
{
    printf("jump target\n");
    const uint32_t mine = 0x100, other = 0x200;
    // three players: the first partner is in my system, the second in another one
    std::vector<JumpPartner> v{{0, mine}, {2, other}};
    uint8_t id = 0xEE;
    uint32_t star = 0;
    // the button (can_jump) names partner 2 ...
    CHECK(spacelogic::pick_jump_target(v, mine, 0xFF, true, id, star) && id == 2 && star == other);
    // ... the old jump(0xFF) went to partner 0, in my own system: "already in the partner's system"
    CHECK(spacelogic::pick_jump_target(v, mine, 0xFF, false, id, star) && id == 0 && star == mine);
    // a chosen partner is found even in my system (the jump refuses it with its own message)
    CHECK(spacelogic::pick_jump_target(v, mine, 0, false, id, star) && id == 0);
    // partners whose star is not known are passed over; none left: no target
    std::vector<JumpPartner> w{{1, 0}, {3, mine}};
    CHECK(!spacelogic::pick_jump_target(w, mine, 0xFF, true, id, star));
    CHECK(spacelogic::pick_jump_target(w, other, 0xFF, true, id, star) && id == 3);
}

static void test_jump_rivals()
{
    printf("jump target in Space Rivals (BUG-1562)\n");
    const uint32_t mine = 0x100, other1 = 0x200, other2 = 0x300;
    uint8_t id = 0xEE;
    uint32_t star = 0;
    bool blocked = false;

    // 1. Single Neutral/War rival in another star
    std::vector<JumpPartner> rival_only{{1, other1, false}};
    // Space Rivals OFF (or fix off): rival is allowed for both any-partner and explicit jump
    CHECK(spacelogic::pick_jump_target(rival_only, mine, 0xFF, true, id, star, false, &blocked) && id == 1 &&
          star == other1 && !blocked);
    CHECK(spacelogic::pick_jump_target(rival_only, mine, 1, false, id, star, false, &blocked) && id == 1 &&
          star == other1 && !blocked);
    // Space Rivals ON: both any-partner and explicit jump are blocked with blocked_rival=true
    id = 0xEE;
    star = 0;
    CHECK(!spacelogic::pick_jump_target(rival_only, mine, 0xFF, true, id, star, true, &blocked) && blocked && star == 0);
    CHECK(!spacelogic::pick_jump_target(rival_only, mine, 1, false, id, star, true, &blocked) && blocked && star == 0);

    // 2. Rival with unknown star (galaxy view): explicit jump still reports blocked_rival=true
    std::vector<JumpPartner> rival_unknown{{1, 0, false}};
    CHECK(!spacelogic::pick_jump_target(rival_unknown, mine, 1, false, id, star, true, &blocked) && blocked);

    // 3. Allied partner in another star: allowed for both any-partner and explicit jump
    std::vector<JumpPartner> ally_only{{1, other1, true}};
    CHECK(spacelogic::pick_jump_target(ally_only, mine, 0xFF, true, id, star, true, &blocked) && id == 1 &&
          star == other1 && !blocked);
    CHECK(spacelogic::pick_jump_target(ally_only, mine, 1, false, id, star, true, &blocked) && id == 1 &&
          star == other1 && !blocked);

    // 4. Mixed roster: non-allied rival first, allied partner second -> any-partner skips rival and picks ally
    std::vector<JumpPartner> mixed{{1, other1, false}, {2, other2, true}};
    CHECK(spacelogic::pick_jump_target(mixed, mine, 0xFF, true, id, star, true, &blocked) && id == 2 && star == other2);
    // Explicit jump to rival 1 is still refused; explicit jump to ally 2 succeeds
    star = 0;
    CHECK(!spacelogic::pick_jump_target(mixed, mine, 1, false, id, star, true, &blocked) && blocked && star == 0);
    CHECK(spacelogic::pick_jump_target(mixed, mine, 2, false, id, star, true, &blocked) && !blocked && id == 2 &&
          star == other2);

    // 5. Rival in another star + ally in my own star: skip_mine=true fails (can_jump false), skip_mine=false finds ally
    std::vector<JumpPartner> ally_here{{1, other1, false}, {2, mine, true}};
    star = 0;
    CHECK(!spacelogic::pick_jump_target(ally_here, mine, 0xFF, true, id, star, true, &blocked) && blocked && star == 0);
    CHECK(spacelogic::pick_jump_target(ally_here, mine, 0xFF, false, id, star, true, &blocked) && id == 2 &&
          star == mine);

    // 6. Allied partner with unknown star: returns false with blocked_rival=false (not a rival refusal)
    std::vector<JumpPartner> ally_unknown{{2, 0, true}};
    CHECK(!spacelogic::pick_jump_target(ally_unknown, mine, 0xFF, true, id, star, true, &blocked) && !blocked);
    CHECK(!spacelogic::pick_jump_target(ally_unknown, mine, 2, false, id, star, true, &blocked) && !blocked);
}

// space_allies watch_raids with one raid address the allocator gives twice: an accepted raid
// aborted before it was watched, then a new raid at the same address that is watched and won
static bool second_raid_counts_as_won(bool prune)
{
    std::set<void*> aborted;
    std::map<void*, int> watched;
    int mission;
    void* addr = &mission;
    aborted.insert(addr); // helper_raids aborts it in state 2: never watched
    if (prune)
        spacelogic::prune_aborted(aborted, watched); // the next watch_raids
    // later: a raid at the recycled address, watched while active, then won (gone from the list)
    watched[addr] = 3;
    if (prune)
        spacelogic::prune_aborted(aborted, watched);
    bool was_aborted = aborted.erase(addr) != 0; // watch_raids: "aborted", the win is skipped
    watched.erase(addr);
    return !was_aborted;
}

static void test_aborted()
{
    printf("aborted raids\n");
    CHECK(!second_raid_counts_as_won(false)); // the code before BUG-0136
    CHECK(second_raid_counts_as_won(true));
    // an aborted raid that is watched stays until watch_raids handles its end
    std::set<void*> aborted;
    std::map<void*, int> watched;
    int a, b;
    aborted.insert(&a);
    aborted.insert(&b);
    watched[&a] = 1;
    spacelogic::prune_aborted(aborted, watched);
    CHECK(aborted.size() == 1 && aborted.count(&a));

    // BUG-1977: the old planet-only lookup completed a later raid, even after expiry.
    using spacelogic::ColonyRaid;
    ColonyRaid announced{12, &a, 51};
    CHECK(announced.accepts_defense(announced, 0, true));
    CHECK(announced.accepts_defense(announced, 300, true));
    CHECK(!announced.accepts_defense(announced, 301, true));
    CHECK(!announced.accepts_defense(announced, 1, false)); // switched to Rivals
    CHECK(!announced.accepts_defense({13, &a, 51}, 1, true)); // another galaxy
    CHECK(!announced.accepts_defense({12, &b, 51}, 1, true)); // new mission
    CHECK(!announced.accepts_defense({12, &a, 52}, 1, true)); // recycled address
    CHECK(!ColonyRaid{}.accepts_defense({}, 1, true));
}

// BUG-0227: the armada wave on the host's return
static void test_wave_return()
{
    using spacelogic::WaveReturn;
    for (bool running : {false, true}) {
        CHECK(spacelogic::wave_on_return(6, running) == WaveReturn::Fail);
        CHECK(spacelogic::wave_on_return(5, running) == WaveReturn::Won);
    }
    CHECK(spacelogic::wave_on_return(0, true) == WaveReturn::Resume);
    CHECK(spacelogic::wave_on_return(0, false) == WaveReturn::NewRaid);
    // the "raised once" key: by serial a new ship at an old address is new; the kinds never match
    std::set<uint64_t> raised;
    raised.insert(spacelogic::tough_key(0x1234560, 0, false)); // a pointer key (the reuse simulation)
    CHECK(raised.insert(spacelogic::tough_key(0x1234560, 77, true)).second);   // by serial: raised
    CHECK(!raised.insert(spacelogic::tough_key(0x1234560, 77, true)).second);  // the same ship: once
    CHECK(raised.insert(spacelogic::tough_key(0x1234560, 78, true)).second);   // a new object there
    CHECK(!raised.insert(spacelogic::tough_key(0x1234560, 99, false)).second); // by pointer: not raised
    CHECK(spacelogic::tough_key(77, 0, false) != spacelogic::tough_key(0, 77, true));
}

// BUG-0225 (#159): where an owed refund is paid (the whole owed_action table)
static void test_owed_action()
{
    printf("owed action\n");
    using spacelogic::OwedAction;
    using spacelogic::WorldLedger;
    const std::string A = "c:\\games\\game0\\madas.spo", A2 = "c:\\games\\game1\\madas.spo",
                      B = "c:\\games\\game2\\other.spo";
    {   // the same world in memory: paid, saved or not, whatever game key now
        WorldLedger l;
        auto t = l.tag(5, A);
        CHECK(spacelogic::owed_action(l, t, 5, A) == OwedAction::Pay);
        CHECK(spacelogic::owed_action(l, t, 5, "") == OwedAction::Pay);
    }
    {   // the same file loaded again, not saved since the take: the reloaded game still has it
        WorldLedger l;
        auto t = l.tag(5, A);
        CHECK(spacelogic::owed_action(l, t, 6, A) == OwedAction::Drop);
        // a save made BEFORE the take does not count
        WorldLedger l2;
        l2.note_save(5, A);
        auto t2 = l2.tag(5, A);
        CHECK(spacelogic::owed_action(l2, t2, 6, A) == OwedAction::Drop);
    }
    {   // saved after the take (that world), then loaded again: the file lacks it
        WorldLedger l;
        auto t = l.tag(5, A);
        l.note_save(5, A);
        CHECK(spacelogic::owed_action(l, t, 6, A) == OwedAction::Pay);
        // a save of a reload of that file (epoch 6, which still had the items) does not count
        WorldLedger l2;
        auto t2 = l2.tag(5, A);
        l2.note_save(6, A);
        CHECK(spacelogic::owed_action(l2, t2, 7, A) == OwedAction::Drop);
        // a save of another game does not count (the 0.7.3.0 save counter did)
        WorldLedger l3;
        auto t3 = l3.tag(5, A);
        l3.note_save(6, B);
        CHECK(spacelogic::owed_action(l3, t3, 7, A) == OwedAction::Drop);
    }
    {   // a failed save marks nothing: the caller does not call note_save; unknown keys are ignored
        WorldLedger l;
        auto t = l.tag(5, A);
        l.note_save(5, "");
        l.note_save(0, A);
        CHECK(spacelogic::owed_action(l, t, 6, A) == OwedAction::Drop);
    }
    {   // another game now: kept (also when that game was saved), paid later in its own game
        WorldLedger l;
        auto t = l.tag(5, A);
        l.note_save(5, A);
        CHECK(spacelogic::owed_action(l, t, 6, B) == OwedAction::Keep);
        CHECK(spacelogic::owed_action(l, t, 6, A2) == OwedAction::Keep); // same planet, other slot
        CHECK(spacelogic::owed_action(l, t, 6, "") == OwedAction::Keep); // unknown now
        CHECK(spacelogic::owed_action(l, t, 7, A) == OwedAction::Pay);
    }
    {   // the tag's game is unknown: dropped once the world changed
        WorldLedger l;
        auto t = l.tag(5, "");
        CHECK(spacelogic::owed_action(l, t, 5, A) == OwedAction::Pay);
        CHECK(spacelogic::owed_action(l, t, 6, A) == OwedAction::Drop);
        CHECK(spacelogic::owed_action(l, t, 6, "") == OwedAction::Drop);
    }
    {   // a received world replaced the slot: dropped, even when saved after the take
        WorldLedger l;
        auto t = l.tag(5, A);
        l.note_save(5, A);
        l.note_replaced(spacelogic::game_dir(A));
        CHECK(spacelogic::owed_action(l, t, 6, A) == OwedAction::Drop);
        CHECK(spacelogic::owed_action(l, t, 6, B) == OwedAction::Drop);
        // a replacement BEFORE the take, or of another slot, does not count
        WorldLedger l2;
        l2.note_replaced(spacelogic::game_dir(A));
        auto t2 = l2.tag(5, A);
        l2.note_replaced(spacelogic::game_dir(B));
        l2.note_save(5, A);
        CHECK(spacelogic::owed_action(l2, t2, 6, A) == OwedAction::Pay);
    }
    CHECK(spacelogic::game_dir("c:\\x\\y.spo") == "c:\\x" && spacelogic::game_dir("y.spo").empty());
}

// C5 (space_kept.h): the host's store and the guest's window, through the cases of BUG-0195, 0678, 0786, 0810, 1029,
// 1034 and 1107
using spacekept::KeptStore;
using spacekept::RestoreWindow;

// the host's side of one feature as space_trade / space_badges drive it: a report (fresh: the first of a world the
// guest loaded from the host) either is kept or, for a player with a kept state, makes the store send that back
struct HostSim {
    KeptStore<int> st;
    std::vector<std::pair<uint8_t, int>> out; // (to, value) sent back
    // false: not kept (a restore is running or started)
    bool report(const std::string& key, uint8_t id, bool fresh, int v, double now)
    {
        auto& e = st.bind(key, id, key, true);
        if (fresh && e.have) {
            st.begin(e, now);
            out.push_back({id, e.value});
            return false;
        }
        return st.keep(e, v);
    }
};

static void test_kept_store()
{
    printf("kept store\n");
    HostSim h;
    CHECK(!h.st.world(0) && h.st.world(5) && !h.st.world(5));
    // a first join: nothing kept, the fresh report is the player's state
    CHECK(h.report("tokA", 1, true, 100, 0) && h.out.empty());
    CHECK(h.report("tokA", 1, false, 120, 1) && h.st.find("tokA")->value == 120);
    // the guest leaves (the per-frame check), rejoins as id 2: its fresh report (the host's copy, 999) brings the
    // kept 120 back and is not kept itself
    h.st.tick(2, [](uint8_t) { return false; }, [](auto&) {});
    CHECK(h.st.entries()["tokA"].id == spacekept::kNoId);
    CHECK(!h.report("tokA", 2, true, 999, 3) && h.out.size() == 1 && h.out[0] == std::make_pair((uint8_t)2, 120));
    // while the restore runs a report is the old copy
    CHECK(!h.report("tokA", 2, false, 999, 4) && h.st.find("tokA")->value == 120);
    // an answer with another serial, or from another player, does not end it
    uint32_t serial = h.st.entries()["tokA"].serial;
    CHECK(!h.st.done(2, serial + 1, true) && !h.st.done(3, serial, true));
    // no answer for 10 s: sent again (and only then)
    int resent = 0;
    auto here = [](uint8_t) { return true; };
    auto again = [&](spacekept::Entry<int>& e) { resent++; h.st.begin(e, 20); };
    h.st.tick(12.9, here, again);
    CHECK(resent == 0);
    h.st.tick(13.1, here, again);
    CHECK(resent == 1 && h.st.entries()["tokA"].serial != serial);
    CHECK(!h.st.done(2, serial, true)); // the first one's answer: old
    CHECK(h.st.done(2, h.st.entries()["tokA"].serial, true));
    CHECK(h.report("tokA", 2, false, 130, 21) && h.st.find("tokA")->value == 130);
    CHECK(h.st.sent_back() == 2 && h.st.answered() == 1);

    // BUG-1107: another game of the same name has another key: it gets nothing of tokA's, and tokA's stays
    CHECK(h.report("tokB", 3, true, 50, 22) && h.out.size() == 1);
    CHECK(h.st.find("tokA")->value == 130 && h.st.find("tokB")->value == 50);

    // session end in the middle of a restore: nobody bound, nobody restoring; the values stay for the next session
    h.st.tick(23, [](uint8_t id) { return id != 2; }, [](auto&) {});
    CHECK(!h.report("tokA", 1, true, 999, 24) && h.st.entries()["tokA"].restoring);
    h.st.session_end();
    CHECK(!h.st.entries()["tokA"].restoring && h.st.bound(1) == 0 && h.st.find("tokA")->value == 130);
    CHECK(!h.report("tokA", 1, true, 999, 30) && h.out.size() == 3 && h.out[2].second == 130);

    // a rejoin into another Space world: the old world's state is not this one's
    CHECK(h.st.world(6) && h.st.size() == 0);
    CHECK(h.report("tokA", 1, true, 999, 31) && h.st.find("tokA")->value == 999);
}

// BUG-1833: no tick sees the slot empty between the leave and the new HELLO.
static void test_kept_slot_reuse()
{
    for (bool leave_event : {true, false}) {
        HostSim h;
        CHECK(h.report("old", 1, true, 321, 0));
        CHECK(!h.report("old", 1, true, 999, 1));
        auto* old = h.st.find("old");
        CHECK(old && old->restoring);
        int resent = 0;
        auto tick = [&] { h.st.tick(12, [](uint8_t id) { return id == 1; }, [&](auto&) { resent++; }); };
        if (leave_event) {
            h.st.leave(1); // PLAYER_STATE: stop retries even before the new guest sends its first report
            tick();
            CHECK(resent == 0);
        }
        CHECK(h.report("next", 1, true, 47, 12)); // exclusive bind also retires a missed leave
        tick();
        CHECK(resent == 0 && h.st.bound(1) == 1);
        CHECK(old && old->id == spacekept::kNoId && !old->restoring && old->value == 321);
        CHECK(h.st.find("next")->value == 47);
        CHECK(!h.report("old", 2, true, 999, 15));
        CHECK(h.out.back() == std::make_pair((uint8_t)2, 321));
    }
}

// space_map: the roster's own colonies; the first roster after a join brings the kept ones back; a crash rejoin
// that keeps the player id (BUG-0810) needs the session's leave
static bool map_crash_rejoin_restores(bool leave_fix)
{
    KeptStore<std::vector<uint32_t>> st;
    int sent = 0;
    auto roster = [&](const std::string& key, uint8_t id, std::vector<uint32_t> own) {
        bool first = false;
        auto& e = st.bind(key, id, key, true, &first);
        if (first && !e.value.empty()) {
            st.begin(e, 0);
            sent++;
            return;
        }
        if (!e.restoring)
            e.value = std::move(own);
    };
    roster("tok", 1, {0x01000005});
    if (leave_fix)
        st.leave(1); // PLAYER_LEAVE and the new HELLO in one message: the same id again
    roster("tok", 1, {}); // the rejoined guest's first roster: the host's world, without its colony
    return sent == 1 && st.entries()["tok"].value == std::vector<uint32_t>{0x01000005};
}

static void test_kept_map()
{
    printf("kept colonies\n");
    CHECK(map_crash_rejoin_restores(true));
    CHECK(!map_crash_rejoin_restores(false)); // the code before BUG-0810: the empty roster became the kept list
    // exclusive: a newcomer with a departed player's id does not find that player's entry bound to it
    KeptStore<std::vector<uint32_t>> st;
    st.bind("old", 1, "Bob", true);
    bool first = false;
    st.bind("new", 1, "Bob", true, &first);
    CHECK(first && st.entries()["old"].id == spacekept::kNoId && st.entries()["new"].id == 1);
    // the answer names the colonies the guest could not take: the host drops them (done() without a serial)
    auto& e = st.entries()["new"];
    e.value = {1, 2, 3};
    st.begin(e, 0);
    auto* d = st.done(1, 0, false);
    CHECK(d == &e && !e.restoring);
    std::vector<uint32_t> failed{2};
    std::erase_if(d->value, [&](uint32_t p) { return p == failed[0]; });
    CHECK((e.value == std::vector<uint32_t>{1, 3}));
    CHECK(!st.done(1, 0, false)); // no restore running
}

// space_rivalry: keyed budgets (K_MONEY puts, K_ASK finds; a newcomer starts with 0, BUG-1029)
static void test_kept_rivals()
{
    printf("kept budgets\n");
    KeptStore<int> st;
    CHECK(!st.find("a"));
    st.put("a", 7000);
    st.put("a", 6500);
    CHECK(st.find("a") && st.find("a")->value == 6500 && !st.find("b"));
    st.put("b", 0); // a newcomer
    CHECK(st.find("b")->value == 0 && st.size() == 2);
    st.clear(); // the mode switch / the session end
    CHECK(!st.find("a") && st.size() == 0);
}

// the guest's window (space_trade's inv_restore_pending, space_badges, space_map) and the queue of BUG-1034
static void test_restore_window()
{
    printf("restore window\n");
    RestoreWindow w;
    // joined while its own Space world (3) ran: that world's state is its own, never replaced
    w.joined(true, 3);
    w.joined(true, 4); // only the first frame counts
    CHECK(w.join == 3 && !w.from_host(3) && !w.from_host(0) && w.from_host(4));
    CHECK(!w.open(3) && !w.pending(3, 0, 20) && !w.may_apply(3));
    // the host's world (4) loaded: open until the restore; the fresh report goes, 20 s at most without an answer
    CHECK(w.open(4) && w.pending(4, 0, 20) && w.is_fresh(4));
    w.sent(4, true, 100);
    CHECK(!w.is_fresh(4) && w.pending(4, 119.9, 20) && !w.pending(4, 120.1, 20));
    // BUG-1836: the 10 s resend is evidence that an actual restore is still coming.
    RestoreWindow retry = w;
    retry.received(3, 109);
    CHECK(!retry.pending(4, 120.1, 20)); // wrong world
    retry.received(4, 110);
    CHECK(retry.pending(4, 120.1, 20));
    retry.sent(4, false, 126); // routine reports cannot extend the timeout
    CHECK(!retry.pending(4, 130, 20));
    retry.received(4, 130);
    CHECK(retry.pending(4, 131, 20));
    retry.applied = 4;
    retry.received(4, 132);
    CHECK(!retry.pending(4, 132, 20));
    // gifts and sales inside the window wait, in order, at most 64
    spacekept::HeldQueue q;
    uint8_t body[3] = {1, 2, 3};
    for (int i = 0; i < 70; i++)
        if (w.pending(4, 105, 20) && q.hold(4, 70, (uint8_t)i, body, 3)) {
        }
    CHECK(q.size() == spacekept::HeldQueue::kMax && q.held() == spacekept::HeldQueue::kMax);
    // the kept copy written: settled; what waited is handled now, in order
    CHECK(w.may_apply(4));
    w.applied = 4;
    CHECK(!w.open(4) && !w.pending(4, 105, 20) && !w.may_apply(4));
    auto held = q.take();
    CHECK(held.size() == 64 && held[0].epoch == 4 && held[0].origin == 0 && held[63].origin == 63 && held[5].payload.size() == 3 && q.empty());
    // "nothing kept for you": settled too
    w.sent(5, true, 200);
    CHECK(w.pending(5, 201, 20));
    w.none = 5;
    CHECK(!w.pending(5, 201, 20));
    // a new session: a new join (outside Space: every Space world after it is the host's); what was applied stays
    w.session_end();
    w.joined(false, 7);
    CHECK(w.join == 0 && w.from_host(7) && w.is_fresh(4) && w.applied == 4 && w.none == 0);
}

// BUG-1135: the tokens of clean leaves on disk: same host and name only, no readable host or name, expiry, bound
static void test_rejoin_kept()
{
    printf("rejoin kept file\n");
    using rejoin::KeptFile;
    const int64_t t0 = 1'800'000'000;
    KeptFile f;
    CHECK(f.find("127.0.0.1:47820", "Bob", t0) == 0); // no salt yet: nothing, and put does nothing either
    f.put("127.0.0.1:47820", "Bob", 0x1111, t0);
    CHECK(f.size() == 0);
    f.ensure_salt(0xABCDEF0123456789ull);
    f.put("127.0.0.1:47820", "Bob", 0x1111, t0);
    f.put("127.0.0.1:47820", "Carol", 0x2222, t0);
    f.put("10.0.0.5:47820", "Bob", 0x3333, t0);
    CHECK(f.find("127.0.0.1:47820", "Bob", t0 + 60) == 0x1111);
    CHECK(f.find("127.0.0.1:47820", "Carol", t0 + 60) == 0x2222);
    CHECK(f.find("10.0.0.5:47820", "Bob", t0 + 60) == 0x3333); // another host: its own token, never Bob's of the first
    CHECK(f.find("127.0.0.1:47820", "bob", t0) == 0);         // another name (case matters, as the session's names)
    CHECK(f.find("127.0.0.1:47821", "Bob", t0) == 0);         // another port is another host address
    CHECK(f.find("127.0.0.1:47820", "Bo", t0) == 0 && f.find("127.0.0.1:47820B", "ob", t0) == 0); // no shifted split
    // the text holds no host address, no name and no port
    std::string t = f.text();
    CHECK(t.find("127.0.0.1") == std::string::npos && t.find("Bob") == std::string::npos &&
          t.find("47820") == std::string::npos && t.find("10.0.0.5") == std::string::npos);
    // round trip
    KeptFile g;
    CHECK(g.parse(t) && g.size() == 3 && g.find("127.0.0.1:47820", "Bob", t0 + 1) == 0x1111);
    // another salt (another PC, a new file): the same pair has another key
    KeptFile h;
    h.ensure_salt(0x1234);
    CHECK(h.key("127.0.0.1:47820", "Bob") != f.key("127.0.0.1:47820", "Bob"));
    // the pair's newer leave replaces its token
    f.put("127.0.0.1:47820", "Bob", 0x4444, t0 + 100);
    CHECK(f.size() == 3 && f.find("127.0.0.1:47820", "Bob", t0 + 101) == 0x4444);
    // expiry: a day
    CHECK(f.find("127.0.0.1:47820", "Carol", t0 + KeptFile::kTtl) == 0x2222);
    CHECK(f.find("127.0.0.1:47820", "Carol", t0 + KeptFile::kTtl + 1) == 0);
    CHECK(f.find("127.0.0.1:47820", "Carol", t0 - 10) == 0); // a clock set back: not used
    CHECK(f.expire(t0 + KeptFile::kTtl + 50) && f.size() == 1 && f.find("127.0.0.1:47820", "Bob", t0 + KeptFile::kTtl + 50) == 0x4444);
    // bounded: the oldest go
    KeptFile b;
    b.ensure_salt(7);
    for (int i = 0; i < 40; i++)
        b.put("h", "p" + std::to_string(i), 100 + i, t0 + i);
    CHECK(b.size() == KeptFile::kMax);
    CHECK(b.find("h", "p0", t0 + 40) == 0 && b.find("h", "p39", t0 + 40) == 139 && b.find("h", "p24", t0 + 40) == 124);
    CHECK(b.find("h", "p23", t0 + 40) == 0);
    // a damaged or foreign file is an empty store; a truncated line is skipped
    KeptFile d;
    CHECK(!d.parse("garbage\n0123 4567 8\n") && d.size() == 0);
    CHECK(!d.parse("") && d.size() == 0);
    CHECK(d.parse("sporecoop-rejoin 1 00000000000000ff\n00000000000000aa 00000000000000bb 5\nzz\n") && d.size() == 1);
    // more lines than the bound: only kMax are read
    std::string big = "sporecoop-rejoin 1 0000000000000001\n";
    for (int i = 1; i <= 50; i++)
        big += std::to_string(1000 + i) + " " + std::to_string(2000 + i) + " 5\n";
    CHECK(d.parse(big) && d.size() == KeptFile::kMax);
}

// NET-2 (BUG-1498): the slot's token counts only for the host and name it was written for
static void test_rejoin_slot_pair()
{
    printf("rejoin slot pair (BUG-1498)\n");
    using rejoin::SlotLine;
    const uint64_t a = SlotLine::pair_of("127.0.0.1:47820", "Bob"), b = SlotLine::pair_of("10.0.0.5:47820", "Bob");
    CHECK(a && b && a != b && a != SlotLine::pair_of("127.0.0.1:47820", "Carol"));
    CHECK(a == SlotLine::pair_of("127.0.0.1:47820", "Bob")); // stable: a restart after a crash finds it
    std::string t = SlotLine::text(0x1234, a);
    CHECK(t.find("127.0.0.1") == std::string::npos && t.find("Bob") == std::string::npos);
    SlotLine s;
    CHECK(s.parse(t) && s.token == 0x1234 && s.pair == a);
    CHECK(s.usable_for(a, true));  // the same host and name (a crash rejoin): the token goes again
    CHECK(!s.usable_for(b, true)); // another host (a failed join, a crash then another host): not sent
    CHECK(s.usable_for(b, false)); // net.rejoin_slot_pair off: as 0.7.16.1, any join
    // a slot an older version wrote (the token alone): any join, as before
    SlotLine o;
    CHECK(o.parse("0000000000abcdef\n") && o.token == 0xabcdef && o.pair == 0 && o.usable_for(b, true));
    // an empty or damaged slot: no token
    SlotLine e;
    CHECK(!e.parse("") && !e.parse("xyz") && !e.parse("0000000000000000 0000000000000001\n") && !e.usable_for(a, true));
    CHECK(SlotLine::text(0, a).empty());
}

// BUG-1288 (WP-S1 of 0.7.17): the host's table of guest leaders and the roles (squadron_logic.h)
static void test_deferred_rescue()
{
    using namespace spacelogic;
    CHECK(resolve_down_end(true, false, true, false, true) == DownAction::Repair);
    CHECK(resolve_down_end(false, true, true, false, true) == DownAction::Destroy);
    CHECK(resolve_down_end(false, true, true, true, true) == DownAction::Wait);
    CHECK(resolve_down_end(false, false, true, false, true) == DownAction::Cancel);
    CHECK(resolve_down_end(false, true, false, false, true) == DownAction::Cancel);
    CHECK(resolve_down_end(true, false, false, false, true) == DownAction::Cancel);
    // BUG-0229: the twin with space.down_world off finishes on the replacement ship.
    CHECK(resolve_down_end(false, true, true, false, false, true) == DownAction::Cancel);
    CHECK(resolve_down_end(false, true, true, false, false, false) == DownAction::Destroy);
    CHECK(resolve_down_end(true, false, true, false, false, false) == DownAction::Repair);
    CHECK(resolve_down_end(false, true, false, false, false, false) == DownAction::Cancel);
    // Same save and current ship address, but a different pool serial.
    CHECK(resolve_down_end(false, true, true, false, false) == DownAction::Cancel);
    CHECK(resolve_down_end(false, true, true, true, false) == DownAction::Cancel);
    CHECK(resolve_down_end(true, false, true, false, false) == DownAction::Cancel);
}

static void test_host_damage_place()
{
    using namespace squadron_logic;
    const Place A{kSpaceMode, 0x80000011u}, B{kSpaceMode, 0x80000022u};
    net::Writer w;
    HostDamage{42.f, 9, {1.f, 2.f, 3.f}, 17}.write(w, A, true, 100);
    HostDamage hit;
    net::Reader same(w.data.data(), w.size());
    CHECK(hit.read(same, A, 100) && hit.damage == 42.f && hit.type == 9 && hit.dir[2] == 3.f && hit.attacker == 17);
    net::Reader jumped(w.data.data(), w.size());
    CHECK(!hit.read(jumped, B, 100)); // the receiver jumped before the packet arrived

    // Legacy receivers stop after the attacker. A legacy sender omits the place entirely.
    net::Reader old(w.data.data(), w.size());
    CHECK(old.f32() == 42.f && old.u32() == 9 && old.f32() == 1.f && old.f32() == 2.f && old.f32() == 3.f);
    CHECK(old.u16() == 17 && old.ok());
    const size_t prefix = w.size() - old.left();
    CHECK(prefix == 22 && old.left() == 12);
    net::Reader legacy(w.data.data(), prefix);
    CHECK(hit.read(legacy, A, 100) && hit.attacker == 17);
    for (size_t n = prefix + 1; n < w.size(); ++n) {
        net::Reader truncated(w.data.data(), n);
        if (n == prefix + 8)
            CHECK(hit.read(truncated, A, 100)); // place-only sender
        else
            CHECK(!hit.read(truncated, A, 100));
    }
}

static void test_host_damage_return()
{
    using namespace squadron_logic;
    const Place A{kSpaceMode, 0x80000011u}, B{kSpaceMode, 0x80000022u};
    HostDamage hit{42.f, 9, {1.f, 2.f, 3.f}, 17};
    FleetVisit visit;
    visit.update({}, A, 100);
    net::Writer first;
    hit.write(first, A, true, 105);
    net::Reader same(first.data.data(), first.size());
    CHECK(hit.read(same, A, visit.entered_ms));
    FleetDelivery queued{3, A, kHostId, visit.serial};
    visit.update(A, A, 110);
    CHECK(queued.for_mirror(3, A, FleetRole::Mirror, kHostId, visit.serial));
    visit.update(A, B, 120);
    CHECK(!queued.for_mirror(3, B, FleetRole::Mirror, kHostId, visit.serial));
    // Same save, place and leader again. Reject both in-flight and already queued damage.
    visit.update(B, A, 130);
    net::Reader delayed(first.data.data(), first.size());
    CHECK(!hit.read(delayed, A, visit.entered_ms));
    CHECK(!queued.for_mirror(3, A, FleetRole::Mirror, kHostId, visit.serial));
    net::Writer next;
    hit.write(next, A, true, 135);
    net::Reader fresh(next.data.data(), next.size());
    CHECK(hit.read(fresh, A, visit.entered_ms) && hit.damage == 42.f);

    // The pose clock wraps every 49 days.
    net::Reader after_wrap(next.data.data(), next.size());
    CHECK(hit.read(after_wrap, A, UINT32_MAX - 5));
    net::Writer before;
    hit.write(before, A, true, UINT32_MAX - 5);
    net::Reader before_wrap(before.data.data(), before.size());
    CHECK(!hit.read(before_wrap, A, 10));
}

static void test_legacy_fleet_interpolation()
{
    using namespace squadron_logic;
    const Place A{kSpaceMode, 0x80000011u};
    net::VelocityEstimate ship;
    for (int i = 0; i <= 21; ++i) {
        net::Writer w;
        w.u16(i);
        w.u8(0);
        w.u8(1);
        w.u8(1);
        w.data.resize(5 + 55);
        w.u32(50000 + i * 100);
        const size_t body = w.size();
        A.write_suffix(w, true);
        CHECK(w.size() == body + 8);
        w.data.resize(body);
        A.write_suffix(w, false);
        // Legacy readers look for exactly four bytes after the last ship, even in a mixed session.
        net::Reader old(w.data.data(), w.size());
        old.skip(5);
        double sent = net::snapshot_time(old, 55);
        ship.update({i * 10.f, 0, 0}, 1 + i * 0.1 + (i == 20 ? 0.075 : 0), sent);
        if (i == 21)
            CHECK(w.size() == body && sent == 52.1);
    }
    printf("  legacy ship speed after jitter: %.1f\n", ship.vel.x);
    CHECK(std::fabs(ship.vel.x - 100.f) < 0.01f);
    net::Writer hit;
    HostHit{9, 42.f, 7, {1.f, 2.f, 3.f}}.write(hit, A, false);
    CHECK(hit.size() == 22);
    net::Writer damage;
    HostDamage{42.f, 7, {1.f, 2.f, 3.f}, 9}.write(damage, A, false, 0);
    CHECK(damage.size() == 22);
}

static void test_direct_fleet_jump()
{
    using namespace squadron_logic;
    const Place A{kSpaceMode, 0x80000011u}, B{kSpaceMode, 0x80000022u};
    // Both ends jumped to B before the host's snapshot and shot list from A arrived.
    for (bool shots : {false, true}) {
        net::Writer w;
        w.u16(17);
        w.u8(shots ? kShotChunk : 0);
        w.u8(shots ? 0 : 1);
        w.u8(1);
        w.u16(9);
        w.u8(1);
        w.data.resize(5 + (shots ? 43 : 55));
        if (!shots) {
            net::Reader oldest(w.data.data(), w.size());
            CHECK(read_host_state(oldest, B)); // snapshots before the optional timestamp
            w.u32(123000);
        }
        const size_t prefix = w.size();
        A.write_suffix(w, true);
        net::Reader same(w.data.data(), w.size()), jumped(w.data.data(), w.size()), legacy(w.data.data(), prefix);
        CHECK(!read_host_state(jumped, B));
        CHECK(read_host_state(legacy, B) && legacy.left() == prefix);
        CHECK(read_host_state(same, A) && same.left() == prefix);
        if (!shots) {
            same.skip(5);
            CHECK(net::snapshot_time(same, 55) == 123.0);
        }
        for (size_t n = prefix + 1; n < w.size(); ++n) {
            net::Reader partial(w.data.data(), n);
            CHECK(!read_host_state(partial, A));
        }
    }

    // The same numeric ship id in B does not make a guest's old hit applicable.
    net::Writer w;
    HostHit{9, 42.f, 7, {1.f, 2.f, 3.f}}.write(w, A, true);
    HostHit hit;
    net::Reader same(w.data.data(), w.size()), jumped(w.data.data(), w.size()), legacy(w.data.data(), 22);
    CHECK(!hit.read(jumped, B));
    CHECK(hit.read(same, A) && hit.ship == 9 && hit.damage == 42.f && hit.type == 7 && hit.dir[2] == 3.f);
    CHECK(hit.read(legacy, B) && hit.ship == 9 && legacy.left() == 0);
    CHECK(w.size() == 30);
    for (size_t n = 23; n < w.size(); ++n) {
        net::Reader partial(w.data.data(), n);
        CHECK(!hit.read(partial, A));
    }
}

static void test_fleet_leads()
{
    printf("fleet leaders (BUG-1288)\n");
    using namespace squadron_logic;
    const uint32_t S = kSpaceMode;
    const Place A{S, 0x80000011u}, B{S, 0x80000022u}, galaxy{S, 0};
    auto peer = [](uint8_t id, const Place& p, bool capable = true) {
        return PeerPlace{id, p.mode, p.world, true, capable};
    };
    // a place with the host has no row; one guest alone has an inactive row (not announced)
    std::vector<PeerPlace> v{peer(0, A), peer(1, A), peer(2, B)};
    auto t = step_leads({}, v, 0, true);
    CHECK(t.size() == 1 && t[0].place == B && t[0].leader == 2 && !t[0].active() && announced(t).empty());
    // a second guest comes later with a lower id: the first one there keeps the lead (sticky, not the lowest id)
    v = {peer(0, A), peer(1, B), peer(2, B)};
    auto t2 = step_leads(t, v, 1, true);
    CHECK(t2.size() == 1 && t2[0].leader == 2 && t2[0].active() && announced(t2).size() == 1);
    CHECK(!same_announced(t, t2) && same_announced(t2, step_leads(t2, v, 2, true)));
    // the host leaves A, both guests there: a new row, the lowest id leads
    v = {peer(0, B), peer(1, A), peer(2, A)};
    auto t3 = step_leads({}, v, 0, true);
    CHECK(t3.size() == 1 && t3[0].place == A && t3[0].leader == 1 && t3[0].active());
    // A recycled follower can take over from a legacy leader, even during
    // grace. The old leader still receives the announcement and mirrors it.
    auto recycled = v;
    recycled[1].generation_capable = false;
    recycled[2].recycled = true;
    auto takeover = step_leads(t3, recycled, 1, true);
    CHECK(can_forward_damage(2, 2, 1, A, takeover, recycled));
    CHECK(local_role(false, 1, A, false, true, true, announced(takeover)).role == FleetRole::Mirror);
    CHECK(same_announced(takeover, step_leads({}, recycled, 1, true)));
    recycled[1].world = 0;
    CHECK(announced(step_leads(t3, recycled, 1, true)).empty());
    recycled[1].world = A.world;
    recycled[2].world = B.world;
    recycled.push_back(peer(3, A));
    CHECK(can_forward_damage(1, 1, 3, A, step_leads(t3, recycled, 2, true), recycled));
    // the host comes back to A: no row (the host leads, 0.7.16)
    v = {peer(0, A), peer(1, A), peer(2, A)};
    CHECK(step_leads(t3, v, 1, true).empty());
    // the leader zooms out (galaxy view): it keeps the place for kLeaderGrace, then the follower leads
    v = {peer(0, A), peer(1, galaxy), peer(2, B)};
    std::vector<Lead> lb{{B, 1, 2, -1}};
    auto g1 = step_leads(lb, v, 10, true);
    CHECK(g1.size() == 1 && g1[0].leader == 1 && g1[0].away_since == 10 && g1[0].active() && g1[0].present == 1);
    CHECK(!can_forward_state(1, 1, B, g1, v));
    CHECK(!can_forward_hit(2, 1, B, g1, v));
    CHECK(!can_forward_damage(1, 1, 2, B, g1, v));
    auto g2 = step_leads(g1, v, 10 + kLeaderGrace - 0.5, true);
    CHECK(g2.size() == 1 && g2[0].leader == 1 && g2[0].away_since == 10);
    auto g3 = step_leads(g2, v, 10 + kLeaderGrace + 0.1, true);
    CHECK(g3.size() == 1 && g3[0].leader == 2 && g3[0].away_since < 0 && !g3[0].active());
    // ... back within the grace: still the leader, no longer away
    v = {peer(0, A), peer(1, B), peer(2, B)};
    auto g4 = step_leads(g2, v, 13, true);
    CHECK(g4.size() == 1 && g4[0].leader == 1 && g4[0].away_since < 0);
    CHECK(can_forward_state(1, 1, B, g4, v));
    CHECK(can_forward_hit(2, 1, B, g4, v));
    CHECK(can_forward_damage(1, 1, 2, B, g4, v));
    // the leader went to another valid place, or left the session: a new leader at once
    v = {peer(0, A), peer(1, A), peer(2, B), peer(3, B)};
    auto n1 = step_leads(lb, v, 0, true);
    CHECK(n1.size() == 1 && n1[0].leader == 2);
    v = {peer(0, A), peer(2, B), peer(3, B)};
    CHECK(step_leads(lb, v, 0, true)[0].leader == 2);
    // an older guest (space 1.2) is never named and never counts
    v = {peer(0, A), peer(1, B, false), peer(2, B)};
    auto o1 = step_leads({}, v, 0, true);
    CHECK(o1.size() == 1 && o1[0].leader == 2 && !o1[0].active());
    v = {peer(0, A), peer(1, B, false), peer(2, B, false)};
    CHECK(step_leads({}, v, 0, true).empty());
    // a guest without a state, the galaxy view, another mode: no place
    v = {peer(0, A), {1, S, B.world, false, true}, peer(2, galaxy), peer(3, Place{0x1654C04u, 0x1234})};
    CHECK(step_leads({}, v, 0, true).empty());
    // the switch off (or Rivals): no rows at all
    v = {peer(0, A), peer(1, B), peer(2, B)};
    CHECK(step_leads(t2, v, 0, false).empty());
    // two guest-led places at once (4 players: host elsewhere, two pairs)
    v = {peer(0, galaxy), peer(1, A), peer(2, B), peer(3, A)};
    auto two = step_leads({{B, 2, 1, -1}}, v, 0, true);
    CHECK(two.size() == 2 && find_lead(two, A) && find_lead(two, A)->leader == 1 && find_lead(two, A)->active() &&
          find_lead(two, B)->leader == 2 && !find_lead(two, B)->active());

    // the roles: the host always leads; with the host here a guest mirrors it (0.7.16), whatever the table says
    std::vector<Lead> ann{{B, 2, 2, -1}};
    auto r = local_role(true, 0, A, false, true, true, ann);
    CHECK(r.role == FleetRole::Leader && r.leader == 0);
    r = local_role(false, 1, B, true, true, true, ann);
    CHECK(r.role == FleetRole::Mirror && r.leader == 0);
    r = local_role(false, 1, B, false, true, true, ann);
    CHECK(r.role == FleetRole::Mirror && r.leader == 2);
    r = local_role(false, 2, B, false, true, true, ann);
    CHECK(r.role == FleetRole::Leader && r.leader == 2);
    // the switch off, an older host, the galaxy view, a place without a row: None (0.7.16 away from the host)
    CHECK(local_role(false, 1, B, false, false, true, ann).role == FleetRole::None);
    CHECK(local_role(false, 1, B, false, true, false, ann).role == FleetRole::None);
    CHECK(local_role(false, 1, galaxy, false, true, true, ann).role == FleetRole::None);
    CHECK(local_role(false, 1, A, false, true, true, ann).role == FleetRole::None);
    CHECK(local_role(false, 1, A, true, false, false, {}).role == FleetRole::Mirror); // fix off with the host: 0.7.16

    FleetDelivery remote{3, B, 2}, host{3, B, kHostId};
    CHECK(remote.for_mirror(3, B, FleetRole::Mirror, 2));
    CHECK(!remote.for_mirror(3, A, FleetRole::Mirror, 2));
    CHECK(!remote.for_mirror(3, B, FleetRole::Mirror, 1));
    CHECK(host.for_mirror(3, B, FleetRole::Mirror, kHostId));
    CHECK(!host.for_mirror(4, B, FleetRole::Mirror, kHostId));
    CHECK(remote.matches(3, B, FleetRole::Leader, 2));
    CHECK(!remote.matches(4, B, FleetRole::Leader, 2));

    // A jump or a handover keeps the same Space save serial.
    CHECK(!host.for_mirror(3, A, FleetRole::Mirror, kHostId));
    CHECK(!host.for_mirror(3, B, FleetRole::Mirror, 2));
    CHECK(!host.matches(3, A, FleetRole::Leader, kHostId));
    CHECK(!remote.matches(3, A, FleetRole::Mirror, 2));
    CHECK(!remote.matches(3, B, FleetRole::Mirror, 1));
    CHECK(!remote.matches(3, B, FleetRole::None, kNoLeader));
    CHECK(remote.matches(3, B, FleetRole::Mirror, 2));
    CHECK(host.matches(3, B, FleetRole::Leader, kHostId));

    // the relay checks: only the named leader's state, a follower's hit to the leader, the leader's damage to a follower
    std::vector<PeerPlace> pp{peer(0, A), peer(1, B), peer(2, B), peer(3, A)};
    std::vector<Lead> tab{{B, 2, 2, -1}};
    CHECK(can_forward_state(2, 2, B, tab, pp));
    CHECK(!can_forward_state(1, 1, B, tab, pp) && !can_forward_state(2, 1, B, tab, pp) &&
          !can_forward_state(2, 2, A, tab, pp));
    CHECK(!can_forward_state(2, 2, B, {{B, 2, 1, -1}}, pp)); // an inactive row: nobody to send to
    CHECK(should_forward_state_to(pp[1], B, 2) && !should_forward_state_to(pp[2], B, 2) &&
          !should_forward_state_to(pp[0], B, 2) && !should_forward_state_to(pp[3], B, 2));
    CHECK(!should_forward_state_to(peer(1, B, false), B, 2)); // an older guest never gets MSG_UFO_LEAD
    // The peer list can update before the next lead election.
    auto moved = pp;
    moved[2] = peer(2, A);
    CHECK(!can_forward_state(2, 2, B, tab, moved));
    CHECK(!can_forward_hit(1, 2, B, tab, moved));
    CHECK(!can_forward_damage(2, 2, 1, B, tab, moved));
    CHECK(can_forward_hit(1, 2, B, tab, pp));
    CHECK(!can_forward_hit(3, 2, B, tab, pp) && !can_forward_hit(1, 1, B, tab, pp) && !can_forward_hit(2, 2, B, tab, pp) &&
          !can_forward_hit(0, 2, B, tab, pp) && !can_forward_hit(1, 2, A, tab, pp));
    CHECK(can_forward_damage(2, 2, 1, B, tab, pp));
    CHECK(!can_forward_damage(1, 1, 2, B, tab, pp) && !can_forward_damage(2, 2, 3, B, tab, pp) &&
          !can_forward_damage(2, 2, 0, B, tab, pp) && !can_forward_damage(2, 2, 2, B, tab, pp) &&
          !can_forward_damage(2, 1, 1, B, tab, pp));

    // A jump with the same leader keeps the host mirror table, but no shots can be
    // fired or rescheduled from the previous system, even though mirror_here() is true.
    FleetDelivery fire{3, A, kHostId};
    CHECK(fire.for_mirror(3, A, FleetRole::Mirror, kHostId));
    CHECK(!fire.for_mirror(3, B, FleetRole::Mirror, kHostId));
    CHECK(!fire.for_mirror(3, A, FleetRole::Mirror, 2));
    CHECK(!step_role(FleetRole::Mirror, 0, A, FleetRole::Mirror, 0, A).clear_shots);
    auto tr = step_role(FleetRole::Mirror, 0, A, FleetRole::None, kNoLeader, galaxy);
    CHECK(tr.changed && !tr.drop_mirrors && !tr.clear_leader && !tr.reset_rx);
    tr = step_role(FleetRole::Mirror, 0, A, FleetRole::Mirror, 0, B);
    CHECK(tr.changed && !tr.drop_mirrors && !tr.reset_rx);
    CHECK(tr.clear_shots);
    tr = step_role(FleetRole::Leader, 0, A, FleetRole::Leader, 0, B); // the host's ids are never cleared
    CHECK(tr.changed && !tr.clear_leader);
    // no promotion: the host leaves, a follower becomes the leader and drops its mirrors (2 players never get here:
    // a guest alone has no announced row)
    tr = step_role(FleetRole::Mirror, 0, A, FleetRole::Leader, 1, A);
    CHECK(tr.drop_mirrors && tr.clear_leader && tr.reset_rx);
    tr = step_role(FleetRole::Mirror, 0, A, FleetRole::Mirror, 1, A);
    CHECK(tr.drop_mirrors && !tr.clear_leader && tr.reset_rx);
    CHECK(tr.clear_shots);
    tr = step_role(FleetRole::Mirror, 2, B, FleetRole::Leader, 1, B);
    CHECK(tr.drop_mirrors && tr.clear_leader && tr.reset_rx);
    // the host arrives where a guest led: the leader's ids go, the followers' mirrors of it go
    tr = step_role(FleetRole::Leader, 2, B, FleetRole::Mirror, 0, B);
    CHECK(!tr.drop_mirrors && tr.clear_leader && tr.reset_rx);
    tr = step_role(FleetRole::Mirror, 2, B, FleetRole::Mirror, 0, B);
    CHECK(tr.drop_mirrors && tr.reset_rx);
    tr = step_role(FleetRole::Leader, 2, B, FleetRole::None, kNoLeader, galaxy);
    CHECK(tr.clear_leader && !tr.drop_mirrors && !tr.reset_rx);
    CHECK(!step_role(FleetRole::Mirror, 2, B, FleetRole::Mirror, 2, B).changed);
}

// WP-X1 of 0.7.17 (audit SPC-3, 6, 11, 15, 17): BUG-1482, 1485, 1486, 1489, 1491
static void test_audit_0717()
{
    printf("audit 0.7.17 (space)\n");
    using namespace spacelogic;
    // BUG-1485: a payment goes into the game now only in Space, in the world the spice came from
    CHECK(sale_pays_now(true, true, 4, 4));
    CHECK(!sale_pays_now(true, true, 4, 5));  // another Space world (a load, an own save)
    CHECK(!sale_pays_now(false, true, 4, 4)); // loading, an editor
    CHECK(sale_pays_now(true, false, 4, 5));  // no world tags (space.owed_id off): as before
    // BUG-1486: the host's colony only
    const uint32_t me = 0x10, npc = 0x22;
    CHECK(host_colony(5, {me}, me, false));
    CHECK(host_colony(5, {npc, me}, me, false));
    CHECK(!host_colony(5, {npc}, me, false));    // an NPC empire's colony
    CHECK(!host_colony(5, {}, me, false));       // no civilization data
    CHECK(!host_colony(4, {me}, me, false));     // not a colony
    CHECK(!host_colony(5, {me}, me, true));      // a partner's own-star mirror colony (my pol)
    CHECK(!host_colony(5, {0xFFFFFFFFu}, 0xFFFFFFFFu, false)); // no empire
    // BUG-1489: non-finite deltas refused, finite ones clamped
    float o = 7;
    CHECK(terra_delta(0.05f, o) && o == 0.05f);
    CHECK(terra_delta(-0.2f, o) && o == -0.2f);
    CHECK(terra_delta(1e30f, o) && o == kTerraDeltaMax);
    CHECK(terra_delta(-5.f, o) && o == -kTerraDeltaMax);
    o = 7;
    CHECK(!terra_delta(std::nanf(""), o) && o == 7);
    CHECK(!terra_delta(INFINITY, o) && !terra_delta(-INFINITY, o));
    // BUG-1482: the adopted budget's hold
    AdoptHold h;
    CHECK(h.report(123) && !h.due(0)); // no hold: every report is the budget
    h.start(9000, 100);
    CHECK(h.due(100) && !h.due(101) && h.due(102.5)); // resent every 2 s
    CHECK(!h.report(0));                              // the guest's money before the K_SET: not its budget
    CHECK(h.on && h.report(9000) && !h.on);           // its report of the adopted budget ends the hold
    CHECK(h.report(8000) && !h.due(200));
    h.start(5, 0);
    CHECK(h.due(0) && !h.due(kAdoptGiveUp + 1) && !h.on && h.report(1)); // never confirmed: given up
    // BUG-1491: an offer with no answer after the receiver's own life plus the slack comes back
    CHECK(!offer_unanswered(10, 10 + 120 + kOfferAnswerSlack - 1, 120));
    CHECK(offer_unanswered(10, 10 + 120 + kOfferAnswerSlack + 1, 120));
}

static void test_colonize_mission()
{
    printf("space colonize tutorial mission (BUG-1539)\n");
    using namespace spacelogic;
    // Target planet colonized by an allied partner advances state 0 and state 1
    CHECK(colonize_mission_done_by_partner(true, true, true, false, 3, 0, kColonizeTutorialId, true, false));
    CHECK(colonize_mission_done_by_partner(true, true, true, false, 3, 1, 0x12345678u, true, false));
    // Initial tutorial completed by partner advances 0x398ACA5E even on another planet, not arbitrary missions
    CHECK(colonize_mission_done_by_partner(true, true, true, false, 3, 0, kColonizeTutorialId, false, true));
    CHECK(!colonize_mission_done_by_partner(true, true, true, false, 3, 0, 0x12345678u, false, true));
    // Guards: fix off, rivals mode, not active, or already at objective state 2
    CHECK(!colonize_mission_done_by_partner(false, true, true, false, 3, 0, kColonizeTutorialId, true, true));
    CHECK(!colonize_mission_done_by_partner(true, true, true, true, 3, 0, kColonizeTutorialId, true, true));
    CHECK(!colonize_mission_done_by_partner(true, true, true, false, 5, 0, kColonizeTutorialId, true, true));
    CHECK(!colonize_mission_done_by_partner(true, true, true, false, 3, 2, kColonizeTutorialId, true, true));
    CHECK(!colonize_mission_done_by_partner(true, false, true, false, 3, 0, kColonizeTutorialId, true, true));
    CHECK(!colonize_mission_done_by_partner(true, true, false, false, 3, 0, kColonizeTutorialId, true, true));
}

static void test_space_citizen_lead()
{
    printf("space citizen lead (BUG-1404)\n");
    using namespace wobj_space;
    // Tick cadence and velocity min-dt switch cleanly with space.citizen_lead
    CHECK(std::fabs(citizen_tick_every(true) - 0.25) < 1e-9);
    CHECK(std::fabs(citizen_tick_every(false) - 0.50) < 1e-9);
    CHECK(std::fabs(citizen_vel_min_dt(true) - 0.15) < 1e-9);
    CHECK(std::fabs(citizen_vel_min_dt(false) - 0.30) < 1e-9);

    // Steady-state lead with latency: adds one-way latency below the knee
    CHECK(std::fabs(citizen_extrap_time(0.10, 0.05, true) - 0.15) < 1e-9);
    // Negative / excessive one_way latency is clamped cleanly
    CHECK(std::fabs(citizen_extrap_time(-0.20, -0.10, true) - 0.0) < 1e-9);
    CHECK(citizen_extrap_time(0.10, 5.0, true) <= kLeadMax + 1e-9);

    // Past the knee (0.30 s): damped and capped at kLeadMax (0.50 s) instead of 1.0 s linear overshoot
    double damped = citizen_extrap_time(0.80, 0.04, true);
    double old_lin = citizen_extrap_time(0.80, 0.04, false);
    CHECK(damped > kLeadKnee && damped <= kLeadMax + 1e-9);
    CHECK(std::fabs(old_lin - 0.80) < 1e-9);
    CHECK(std::fabs(citizen_extrap_time(2.0, 0.0, false) - kOldMax) < 1e-9);
    CHECK(std::fabs(citizen_extrap_time(2.0, 0.0, true) - (kLeadKnee + kLeadTau)) < 1e-4);
    CHECK(std::fabs(citizen_extrap_time(2.0, 0.10, true) - kLeadMax) < 1e-9);

    // On a 5 m/s runner that stopped 0.8 s ago, OFF overshoots by 4.0 m while ON stays <= 2.5 m
    net::Vec3 hp{10.f, 20.f, 30.f}, vel{5.f, 0.f, 0.f};
    net::Vec3 t_on = citizen_target(hp, vel, 0.80, 0.04, true);
    net::Vec3 t_off = citizen_target(hp, vel, 0.80, 0.04, false);
    CHECK(t_on.x - hp.x <= 2.5f + 1e-4f);
    CHECK(t_off.x - hp.x >= 3.99f);
    CHECK(t_on.y == hp.y && t_on.z == hp.z);
}

static void test_tutorial_drive_sync()
{
    printf("space tutorial & drive sync (BUG-1559, BUG-1570)\n");
    using namespace spacelogic;

    // Pack / unpack round-trip of all 6 bits
    TutorialState full{true, true, true, true, true, true};
    uint8_t m_full = tutorial_pack(full);
    CHECK(m_full == kTutAllBits);
    TutorialState u = tutorial_unpack(m_full);
    CHECK(u.first_comm && u.flight_school && u.mission201 && u.has_interstellar && u.has_interplanetary && u.has_starter_kit);
    CHECK(tutorial_pack({}) == 0);

    // Synthetic mission_id sentinel never collides with real Spore mission IDs
    uint8_t out_mask = 0xFF;
    CHECK(!is_tutorial_sync_mission_id(0, out_mask));
    CHECK(!is_tutorial_sync_mission_id(kColonizeTutorialId, out_mask));
    CHECK(!is_tutorial_sync_mission_id(0x7BDBB97Du, out_mask)); // Story201
    uint32_t sid = tutorial_sync_mission_id(kTutFlightSchool | kTutMission201 | kTutInterstellarDrive | kTutStarterKit);
    CHECK(is_tutorial_sync_mission_id(sid, out_mask));
    CHECK(out_mask == (kTutFlightSchool | kTutMission201 | kTutInterstellarDrive | kTutStarterKit));

    // Guest missing unlocks + drives + starter tools receives all host unlocks monotonically
    TutorialState guest_empty{};
    auto a = tutorial_sync_decide(true, false, true, true, false, false, false, true, true, m_full, guest_empty);
    CHECK(a.set_first_comm && a.set_flight_school && a.set_mission201);
    CHECK(a.grant_interstellar && a.grant_interplanetary);
    CHECK(a.grant_scan && a.grant_laser && a.grant_abduct && a.grant_drop_cargo && a.grant_health && a.grant_energy);

    // BUG-1570: starter_fix OFF leaves starter tools ungranted while keeping BUG-1559 flags + drives
    auto a_no_starter =
        tutorial_sync_decide(true, false, true, true, false, false, false, true, true, m_full, guest_empty, false);
    CHECK(a_no_starter.any_flag() && a_no_starter.any_drive() && !a_no_starter.any_starter());

    // BUG-1570 backward compat: old host sending only kTutFlightSchool (no bit 5) still grants starter tools
    auto a_old_host =
        tutorial_sync_decide(true, false, true, true, false, false, false, true, true, kTutFlightSchool, guest_empty, true);
    CHECK(a_old_host.set_flight_school && a_old_host.grant_scan && a_old_host.grant_laser && a_old_host.grant_abduct &&
          a_old_host.grant_drop_cargo && a_old_host.grant_health && a_old_host.grant_energy);

    // Fix OFF -> no flags, no drives, no starters
    auto a_off = tutorial_sync_decide(false, false, true, true, false, false, false, true, true, m_full, guest_empty);
    CHECK(!a_off.any());

    // BUG-1731: Host ALSO applies received peer tutorial unlocks in Space Together (bidirectional sync)
    auto a_host = tutorial_sync_decide(true, true, true, true, false, false, false, true, true, m_full, guest_empty);
    CHECK(a_host.set_first_comm && a_host.set_flight_school && a_host.set_mission201);
    CHECK(a_host.grant_interstellar && a_host.grant_interplanetary && a_host.grant_scan);
    // Outside Space / disconnected / elsewhere / space_other -> no-op
    CHECK(!tutorial_sync_decide(true, false, false, true, false, false, false, true, true, m_full, guest_empty).any());
    CHECK(!tutorial_sync_decide(true, false, true, false, false, false, false, true, true, m_full, guest_empty).any());
    CHECK(!tutorial_sync_decide(true, false, true, true, true, false, false, true, true, m_full, guest_empty).any());
    CHECK(!tutorial_sync_decide(true, false, true, true, false, true, false, true, true, m_full, guest_empty).any());

    // Monotonicity: already-unlocked guest with all tools never downgrades or re-grants
    TutorialState guest_done{true, true, true, true, true, true, true, true, true, true, true, true};
    CHECK(!tutorial_sync_decide(true, false, true, true, false, false, false, true, true, m_full, guest_done).any());
    CHECK(!tutorial_sync_decide(true, false, true, true, false, false, false, true, true, 0, guest_done).any());
    // Guest already has flight_school, interplanetary, and starter tools, lacks m201 & interstellar -> grants only what is missing
    TutorialState guest_mid{false, true, false, false, true, true, true, true, true, true, true, true};
    auto a_mid = tutorial_sync_decide(true, false, true, true, false, false, false, true, true,
                                      kTutFlightSchool | kTutMission201 | kTutInterstellarDrive | kTutInterplanetaryDrive,
                                      guest_mid);
    CHECK(!a_mid.set_first_comm && !a_mid.set_flight_school && a_mid.set_mission201);
    CHECK(a_mid.grant_interstellar && !a_mid.grant_interplanetary && !a_mid.any_starter());

    // hold_grants (kept cargo hold restore window) delays drive & starter grants while still allowing tutorial flags
    auto a_hold = tutorial_sync_decide(true, false, true, true, false, false, true, true, true, m_full, guest_empty);
    CHECK(a_hold.any_flag() && !a_hold.any_drive() && !a_hold.any_starter());

    // Missing pointers only apply the available subsystem
    auto a_no_inv = tutorial_sync_decide(true, false, true, true, false, false, false, true, false, m_full, guest_empty);
    CHECK(a_no_inv.any_flag() && !a_no_inv.any_drive() && !a_no_inv.any_starter());
    auto a_no_mm = tutorial_sync_decide(true, false, true, true, false, false, false, false, true, m_full, guest_empty);
    CHECK(!a_no_mm.any_flag() && a_no_mm.any_drive() && a_no_mm.any_starter());

    // BUG-1570: kept-hold restore protection (`keep_starter_in_restore`)
    std::vector<uint32_t> empty_want;
    CHECK(keep_starter_in_restore(true, kToolScan, empty_want));
    CHECK(keep_starter_in_restore(true, kToolLaser1, empty_want));
    CHECK(keep_starter_in_restore(true, kToolAbduct, empty_want));
    CHECK(keep_starter_in_restore(true, kToolDropCargo, empty_want));
    CHECK(keep_starter_in_restore(true, kToolHealth1, empty_want));
    CHECK(keep_starter_in_restore(true, kToolEnergy1, empty_want));
    CHECK(keep_starter_in_restore(true, kToolInterplanetaryDrive, empty_want));
    CHECK(keep_starter_in_restore(true, kToolInterstellarDrive, empty_want));
    // Non-starter tools (e.g., Antimatter Bomb, Laser tier 2) are NOT protected
    CHECK(!keep_starter_in_restore(true, 0x144DF50Au, empty_want));
    CHECK(!keep_starter_in_restore(true, kToolLaser2, empty_want));
    CHECK(!keep_starter_in_restore(true, kToolHealth2, empty_want));
    // Starter fix OFF disables protection
    CHECK(!keep_starter_in_restore(false, kToolScan, empty_want));
    CHECK(!keep_starter_in_restore(false, kToolLaser1, empty_want));
    CHECK(!keep_starter_in_restore(false, kToolAbduct, empty_want));
    // Upgraded guest keeps its upgrade without forcing tier-1 base tools to stay
    std::vector<uint32_t> upgraded_want = {kToolLaser2, kToolHealth3, kToolEnergy2, kToolInterstellarUp4};
    CHECK(!keep_starter_in_restore(true, kToolLaser1, upgraded_want));
    CHECK(!keep_starter_in_restore(true, kToolHealth1, upgraded_want));
    CHECK(!keep_starter_in_restore(true, kToolEnergy1, upgraded_want));
    CHECK(!keep_starter_in_restore(true, kToolInterstellarDrive, upgraded_want));
    CHECK(keep_starter_in_restore(true, kToolScan, upgraded_want));
    CHECK(keep_starter_in_restore(true, kToolAbduct, upgraded_want));

    // Host send trigger rules
    CHECK(!tutorial_sync_should_send(false, true, true, true, m_full, 0, 1, 0, 2, 0));   // fix off
    CHECK(!tutorial_sync_should_send(true, false, true, true, m_full, 0, 1, 0, 2, 0));   // guest
    CHECK(!tutorial_sync_should_send(true, true, false, true, m_full, 0, 1, 0, 2, 0));   // not in space
    CHECK(!tutorial_sync_should_send(true, true, true, false, m_full, 0, 1, 0, 2, 0));   // disconnected
    CHECK(!tutorial_sync_should_send(true, true, true, true, 0, 0, 1, 0, 2, 0));         // zero mask
    CHECK(!tutorial_sync_should_send(true, true, true, true, m_full, 0, 1, 0, 0, 0));    // no peers in space
    CHECK(tutorial_sync_should_send(true, true, true, true, m_full, 0, 1, 0, 2, 0));     // initial send
    CHECK(!tutorial_sync_should_send(true, true, true, true, m_full, m_full, 1, 1, 2, 2)); // steady state
    CHECK(tutorial_sync_should_send(true, true, true, true, m_full, kTutFlightSchool, 1, 1, 2, 2)); // mask changed
    CHECK(tutorial_sync_should_send(true, true, true, true, m_full, m_full, 2, 1, 2, 2));           // epoch changed
    CHECK(tutorial_sync_should_send(true, true, true, true, m_full, m_full, 1, 1, 6, 2));           // new peer joined
    CHECK(!tutorial_sync_should_send(true, true, true, true, m_full, m_full, 1, 1, 2, 6));          // peer left
}

static void test_kept_reload_in_session()
{
    printf("space kept reload in-session (BUG-1578)\n");
    using namespace spacekept;
    // Modes that tear down Space vs modes that keep the Space world in memory
    CHECK(!mode_tears_down_space(0));            // unknown
    CHECK(!mode_tears_down_space(0x01654C05u));  // kSpace
    CHECK(!mode_tears_down_space(0x01654C06u));  // kEdit
    CHECK(!mode_tears_down_space(0x00DBDBA1u));  // kEditor
    CHECK(!mode_tears_down_space(0x01654C10u));  // kScenario (Galactic Adventure)
    CHECK(mode_tears_down_space(0x02CCD1D2u));   // kMenu (Galaxy menu)
    CHECK(mode_tears_down_space(0x01654C08u));   // kLoad (Loading screen)
    CHECK(mode_tears_down_space(0x01654C04u));   // kCiv (another stage)

    // Simulate guest keeping 2 colonies, then mid-session world reload (kMenu -> kLoad -> kSpace, same id=1)
    KeptStore<std::vector<uint32_t>> s;
    s.world(1);
    bool first = false;
    auto& e = s.bind("tok-guest", 1, "Akasaka", true, &first);
    CHECK(first && !e.have);
    CHECK(s.keep(e, {0x0052E018u, 0x0152E099u}));
    CHECK(e.value.size() == 2);

    // Entering an editor does NOT tear down Space or unbind the guest
    CHECK(!mode_tears_down_space(0x00DBDBA1u));
    auto& e_ed = s.bind("tok-guest", 1, "Akasaka", true, &first);
    CHECK(!first && e_ed.value.size() == 2);

    // Mid-session MSG_WORLD reload sends guest through kMenu -> host unbinds via leave(1)
    CHECK(mode_tears_down_space(0x02CCD1D2u));
    CHECK(s.leave(1) == 1);
    CHECK(s.bound(1) == 0);

    // Guest returns to Space with same id=1 and sends empty fresh roster: bind() reports first==true -> host restores!
    auto& e_re = s.bind("tok-guest", 1, "Akasaka", true, &first);
    CHECK(first && e_re.value.size() == 2 && e_re.value[0] == 0x0052E018u && e_re.value[1] == 0x0152E099u);
    s.begin(e_re, 100.0);
    // Empty roster arriving while restoring must NOT overwrite kept colonies
    CHECK(!s.keep(e_re, {}));
    CHECK(e_re.value.size() == 2);
    CHECK(s.done(1, 0, false) == &e_re);
    CHECK(!e_re.restoring && e_re.value.size() == 2);
}

static void test_personal_contract_rewards()
{
    printf("contract rewards after the guest's inventory and rank settle (BUG-1828)\n");
    // BUG-1835: a queued payment belongs to the role at completion, even if the next
    // session starts as host with a different slot before the callback.
    std::vector<uint8_t> crew{1};
    const auto guest = spacelogic::contract_recipient(crew, 1, false, false);
    const auto host = spacelogic::contract_recipient(crew, 0, true, false);
    const auto rival = spacelogic::contract_recipient(crew, 1, false, true);
    const auto outsider = spacelogic::contract_recipient(crew, 0, true, true);
    crew = {0};
    CHECK(guest.mine && !guest.pay && guest.shared);
    CHECK(!host.mine && host.pay && host.shared);
    CHECK(rival.mine && rival.pay && !rival.shared);
    CHECK(!outsider.mine && !outsider.pay && !outsider.shared);
    constexpr uint32_t shield = 0x4542380A, cloak = 0x44808DE7;
    struct Tool { uint32_t hash; };
    constexpr Tool survey[] = {{shield}, {cloak}};
    std::set<uint32_t> cargo;
    int reads = 0;
    auto choose = [&](uint32_t proposed, int rank) {
        return spacelogic::contract_tool_plan(survey, proposed, rank, [&](uint32_t h) {
            reads++;
            return cargo.count(h);
        });
    };
    CHECK(choose(0, -1).wait && choose(shield, -1).wait && reads == 0);
    CHECK(!choose(shield, 0).wait && !choose(shield, 0).hash && reads == 0);
    CHECK(choose(0, 3).hash == shield); // the host already has every tool
    CHECK(choose(cloak, 3).hash == shield); // the guest has a lower rank
    CHECK(choose(cloak, 4).hash == cloak); // prefer the proposed reward when eligible
    CHECK(choose(spacelogic::kToolLaser2, 4).hash == shield); // outside this contract's tool list
    cargo.insert(shield);
    CHECK(choose(shield, 4).hash == cloak); // the restored hold already contains the offered tool
    cargo.insert(cloak);
    CHECK(!choose(0, 4).hash && !choose(0, 4).wait);
}

static void test_contracts_rivals_world_and_puppet_pol()
{
    printf("space contracts rivals suppression, world reset, and rival puppet pol (BUG-1582)\n");
    using namespace spacelogic;

    // Co-op contracts auto-offer: allowed in Space co-op, blocked in Space Rivals and legacy Rivals
    CHECK(contract_auto_offer_allowed(true, true, true, 600.0, false, false));
    CHECK(!contract_auto_offer_allowed(true, true, true, 600.0, true, false));  // Space Rivals active
    CHECK(!contract_auto_offer_allowed(true, true, true, 600.0, false, true));  // legacy Rivals active
    CHECK(!contract_auto_offer_allowed(true, true, true, 600.0, true, true));   // both active
    CHECK(!contract_auto_offer_allowed(true, false, true, 600.0, false, false)); // not in space
    CHECK(!contract_auto_offer_allowed(true, true, false, 600.0, false, false)); // no partners
    CHECK(!contract_auto_offer_allowed(true, true, true, 0.0, false, false));    // period disabled
    CHECK(contract_auto_offer_allowed(false, true, true, 600.0, true, true));    // fix off -> legacy behavior

    // World change resets stale contracts across saves
    CHECK(contract_should_reset_on_world_change(true, 1u, 2u, true));
    CHECK(!contract_should_reset_on_world_change(true, 2u, 2u, true));   // same world
    CHECK(!contract_should_reset_on_world_change(true, 1u, 2u, false));  // no active/pending contract
    CHECK(!contract_should_reset_on_world_change(true, 0u, 2u, true));   // unknown contract epoch
    CHECK(!contract_should_reset_on_world_change(false, 1u, 2u, true));  // fix off

    // Rival puppet political ID: prefers rival's mirror empire pol over pirate sentinel 0xFFFFFFFF
    constexpr uint32_t kMine = 0x80000001u;
    constexpr uint32_t kMirror = 0x80000042u;
    CHECK(rival_puppet_pol(true, true, true, kMine, kMirror) == kMirror);
    CHECK(rival_puppet_pol(true, true, true, kMine, 0u) == 0xFFFFFFFFu);          // no mirror yet -> fallback
    CHECK(rival_puppet_pol(true, true, true, kMine, 0xFFFFFFFFu) == 0xFFFFFFFFu); // sentinel -> fallback
    CHECK(rival_puppet_pol(true, true, true, kMine, kMine) == 0xFFFFFFFFu);       // never use own pol at war
    CHECK(rival_puppet_pol(true, true, false, kMine, kMirror) == kMine);          // neutral/ally -> friendly
    CHECK(rival_puppet_pol(true, false, true, kMine, kMirror) == kMine);          // not rivals -> friendly
    CHECK(rival_puppet_pol(false, true, true, kMine, kMirror) == 0xFFFFFFFFu);    // fix off -> legacy pirate pol
}

static void test_star_gen_sync()
{
    printf("space star gen template & flag 0x1000 sync (BUG-1614)\n");
    using namespace spacelogic;
    StarGenCache c;
    StarGenParams sg{0x008AC027u, 1u, {0x38u, 0x02u, 0x3Fu}}; // has_tpl=1, flag_1000=0
    CHECK(c.note(1, sg));
    CHECK(!c.note(1, sg)); // duplicate is a no-op

    // Normal travel caller (p3 == nullptr, star +0x5C still has 0x1000 set): synced template & cleared 0x1000 applied
    uint32_t flags = 0x00003000u;
    uint32_t out_tpl[3] = {0, 0, 0};
    bool use_tpl = false;
    CHECK(c.apply_to_call(1, 0x008AC027u, false, flags, out_tpl, use_tpl));
    CHECK((flags & 0x1000u) == 0 && (flags & 0x2000u) != 0);
    CHECK(use_tpl && out_tpl[0] == 0x38u && out_tpl[1] == 0x02u && out_tpl[2] == 0x3Fu);

    // Caller with its own p3 template is left untouched
    flags = 0x00003000u;
    CHECK(!c.apply_to_call(1, 0x008AC027u, true, flags, out_tpl, use_tpl));
    CHECK(flags == 0x00003000u);

    // Epoch change clears stale star-gen entries from previous Space world
    CHECK(!c.apply_to_call(2, 0x008AC027u, false, flags, out_tpl, use_tpl));
    StarGenParams sg2{0x008AB005u, 3u, {0x11u, 0x22u, 0x33u}}; // has_tpl=1, flag_1000=1
    CHECK(c.note(2, sg2));
    flags = 0x00002000u;
    CHECK(c.apply_to_call(2, 0x008AB005u, false, flags, out_tpl, use_tpl));
    CHECK((flags & 0x1000u) != 0 && use_tpl && out_tpl[0] == 0x11u);
}

static void test_spice_and_name_seed()
{
    using namespace spacelogic;
    // BUG-1615 (GitHub #224): spice_seed and planet_name_seed are deterministic, odd (non-zero LCG state),
    // and distinct across planets, name call indices, and name kinds.
    uint32_t s1 = spice_seed(0x0139D018u);
    uint32_t s2 = spice_seed(0x0239D018u);
    CHECK(s1 == spice_seed(0x0139D018u));
    CHECK((s1 & 1u) == 1u && (s2 & 1u) == 1u);
    CHECK(s1 != s2);
    CHECK((spice_seed(0) & 1u) == 1u);

    uint32_t n1 = planet_name_seed(0x441B3FAFu, 1, 0x07E1310Au);
    uint32_t n2 = planet_name_seed(0x441B3FAFu, 2, 0x07E1310Au);
    uint32_t n3 = planet_name_seed(0x441B3FAFu, 1, 0x055EA490u);
    uint32_t n4 = planet_name_seed(0xD26D14C5u, 1, 0x07E1310Au);
    CHECK(n1 == planet_name_seed(0x441B3FAFu, 1, 0x07E1310Au));
    CHECK((n1 & 1u) == 1u && (n2 & 1u) == 1u && (n3 & 1u) == 1u && (n4 & 1u) == 1u);
    CHECK(n1 != n2 && n1 != n3 && n1 != n4);

    // sort_spice_keys canonicalizes any FillNPCStore-shuffled spice vector identically.
    SpiceKey a[4] = {{0x1CA01565u, 1u, 2u}, {0x1CA01560u, 1u, 2u}, {0x1CA01566u, 1u, 2u}, {0x1CA01560u, 0u, 2u}};
    SpiceKey b[4] = {{0x1CA01566u, 1u, 2u}, {0x1CA01560u, 0u, 2u}, {0x1CA01565u, 1u, 2u}, {0x1CA01560u, 1u, 2u}};
    sort_spice_keys(a, a + 4);
    sort_spice_keys(b, b + 4);
    for (int i = 0; i < 4; i++)
        CHECK(a[i].i == b[i].i && a[i].t == b[i].t && a[i].g == b[i].g);
    CHECK(a[0].i == 0x1CA01560u && a[0].t == 0u);
    CHECK(a[1].i == 0x1CA01560u && a[1].t == 1u);
    CHECK(a[2].i == 0x1CA01565u && a[3].i == 0x1CA01566u);
}

static void test_partner_city_broadcast_and_restore_rules()
{
    printf("partner_city_broadcast_and_restore_rules (BUG-1626/BUG-1627)\n");
    // High bit 0x80 distinguishes Host->Guests partner colony layout broadcasts on K_KEPT_COLONY
    // from legacy peer kept-colony restores (m.to = my_id < 0x80).
    for (uint8_t owner = 0; owner < 8; owner++) {
        uint8_t encoded = spaceallies::encode_partner_city_to(owner);
        CHECK((encoded & 0x80u) != 0);
        uint8_t decoded = 0xFF;
        CHECK(spaceallies::is_partner_city_broadcast(encoded, decoded));
        CHECK(decoded == owner);
        // Legacy peer restore target (0..7) must never be misclassified as a partner broadcast.
        uint8_t dummy = 0xAA;
        CHECK(!spaceallies::is_partner_city_broadcast(owner, dummy));
        CHECK(dummy == 0xAA);
    }

    // BUG-1626: restore_planet must restore civ[0] political ID whenever kept_host_home was recorded,
    // even if Rivals -> Allies switched mid-session (relinquished_now == false).
    CHECK(spaceallies::should_restore_host_home_civ(true, 0, false, 1));
    CHECK(spaceallies::should_restore_host_home_civ(false, 0, true, 1));
    CHECK(!spaceallies::should_restore_host_home_civ(true, 0, true, 0));
    CHECK(!spaceallies::should_restore_host_home_civ(false, 1, true, 1));
    CHECK(!spaceallies::should_restore_host_home_civ(false, 0, false, 1));

    // BUG-1626: only re-stamp loaded cPlanet political ID for own planets (never call SetPoliticalID(0xFFFFFFFFu)).
    CHECK(spaceallies::restore_planet_pol_needed(true));
    CHECK(!spaceallies::restore_planet_pol_needed(false));
}

static void test_kept_colony_restore_and_pose_rules()
{
    printf("kept colony restore wait/late-drain, pose sanitize, and T0 partner reapply\n");
    using namespace spaceallies;

    // Wait up to wait_until while K_KEPT_COLONY chunks are still arriving for K_KEPT planets.
    CHECK(should_wait_for_kept_cities(true, true, 10.0, 12.5));
    CHECK(!should_wait_for_kept_cities(true, false, 10.0, 12.5));  // all blobs arrived: proceed immediately
    CHECK(!should_wait_for_kept_cities(true, true, 12.5, 12.5));   // deadline reached: proceed
    CHECK(!should_wait_for_kept_cities(false, true, 10.0, 12.5));  // space.colony_cities off

    // Late K_KEPT_COLONY drain only runs after K_KEPT restore finished for this world (so normal
    // K_KEPT_COLONY-before-K_KEPT ordering is never discarded before colonize_own creates cCivData).
    CHECK(should_drain_late_kept_cities(false, true, true, true, true, true, false, false));
    CHECK(!should_drain_late_kept_cities(true, true, true, true, true, true, false, false));   // restore active
    CHECK(!should_drain_late_kept_cities(false, false, true, true, true, true, false, false)); // nothing pending
    CHECK(!should_drain_late_kept_cities(false, true, true, true, true, false, false, false)); // before K_KEPT done
    CHECK(!should_drain_late_kept_cities(false, true, true, true, false, true, false, false)); // not from host world
    CHECK(!should_drain_late_kept_cities(false, true, true, true, true, true, true, false));   // emigration in progress
    CHECK(!should_drain_late_kept_cities(false, true, true, true, true, true, false, true));   // own Space save

    // Never clobber real finite non-zero city positions/rotations; only sanitize zero/NaN poses.
    CHECK(!city_pose_needs_sanitize(120.0f, -80.0f, 65.0f, 0.0f, 0.0f, 0.0f, 1.0f));
    CHECK(!city_pose_needs_sanitize(2.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f, 0.5f));
    CHECK(city_pose_needs_sanitize(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f));
    CHECK(city_pose_needs_sanitize(NAN, 100.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f));
    CHECK(city_pose_needs_sanitize(120.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f));
    CHECK(city_pose_needs_sanitize(120.0f, 0.0f, 0.0f, NAN, 0.0f, 0.0f, 1.0f));

    // Reapply partner city blob whenever hash changed OR mirrored planet still has 0 cities (T0 planet).
    CHECK(should_reapply_partner_cities(0x1234u, 0u, 1));
    CHECK(should_reapply_partner_cities(0x1234u, 0x5678u, 1));
    CHECK(!should_reapply_partner_cities(0x1234u, 0x1234u, 1));
    CHECK(should_reapply_partner_cities(0x1234u, 0x1234u, 0)); // T0 planet had 0 cities: must reapply
    CHECK(!should_reapply_partner_cities(0u, 0u, 0));
}

static void test_own_captain_outfitter_and_restore_rules()
{
    printf("own_captain outfitter adoption and restore eligibility\n");
    using namespace own_captain;
    using captain::Own;

    // Visiting Space Captain Outfitter (kEditor / kEdit) or an adventure (kScenario) must preserve state.
    CHECK(mode_keeps_captain_state(0x01654C05u));  // kSpace
    CHECK(mode_keeps_captain_state(0x00DBDBA1u));  // kEditor (Captain Outfitter)
    CHECK(mode_keeps_captain_state(0x01654C06u));  // kEdit
    CHECK(mode_keeps_captain_state(0x01654C10u));  // kScenario
    CHECK(!mode_keeps_captain_state(0x02CCD1D2u)); // kMenu
    CHECK(!mode_keeps_captain_state(0x01654C04u)); // kCiv
    CHECK(!mode_keeps_captain_state(0u));

    constexpr uint32_t kHostCap1 = 0x10000001u;
    constexpr uint32_t kHostCap2 = 0x10000002u;
    constexpr uint32_t kGuestEdit = 0x20000099u;

    // 1. Guest under creature.mode host (want=0, mine=0) before Outfitter edit: not eligible -> kNone.
    bool elig = is_adopt_or_set_eligible(0, 0, true, kHostCap1, kHostCap1, true);
    CHECK(!elig);
    CHECK(captain::own_step(true, elig, 10.0, kHostCap1, 0, kHostCap1, 0) == Own::kNone);

    // 2. Host edits Host's own captain and pushes kHostCap2 to Guest: tracked as new g_orig, never adopted.
    CHECK(should_track_host_captain_update(false, true, kHostCap2, kHostCap1, true));
    CHECK(!is_adopt_or_set_eligible(0, 0, true, kHostCap2, kHostCap1, true));
    CHECK(!should_track_host_captain_update(true, true, kHostCap2, kHostCap1, true)); // already adopted guest cap

    // 3. Guest edits captain in Captain Outfitter (want=0, mine=0, cur=kGuestEdit != orig, !host_cap): kAdopt!
    CHECK(!should_track_host_captain_update(false, true, kGuestEdit, kHostCap2, false));
    elig = is_adopt_or_set_eligible(0, 0, true, kGuestEdit, kHostCap2, false);
    CHECK(elig);
    CHECK(captain::own_step(true, elig, 10.0, kGuestEdit, 0, kHostCap2, 0) == Own::kAdopt);

    // 4. After rehost/rejoin, saved world_note overrides creature.mode host / no lobby pick -> kSet restores kGuestEdit!
    CHECK(note_overrides_mode_gates(kGuestEdit));
    CHECK(!note_overrides_mode_gates(0));
    elig = is_adopt_or_set_eligible(kGuestEdit, 0, true, kHostCap2, kHostCap2, true);
    CHECK(elig);
    CHECK(captain::own_step(true, elig, 10.0, kHostCap2, 0, kHostCap2, kGuestEdit) == Own::kSet);

    // The adopted captain may be temporarily unavailable while its saved key is being resolved.
    elig = is_adopt_or_set_eligible(0, kGuestEdit, true, kHostCap2, kHostCap2, true);
    CHECK(elig);
    CHECK(captain::own_step(true, elig, 11, kHostCap2, kGuestEdit, kHostCap2, 0) == Own::kNone);
    CHECK(captain::own_step(true, elig, 11, 0, kGuestEdit, kHostCap2, 0) == Own::kNone);
    CHECK(captain::own_step(true, elig, 11, kGuestEdit, kGuestEdit, kHostCap2, 0) == Own::kHold);
    CHECK(captain::own_step(true, elig, 11, kGuestEdit + 1, kGuestEdit, kHostCap2, 0) == Own::kAdopt);
    CHECK(captain::own_step(true, elig, 12, kHostCap2, kGuestEdit, kHostCap2, kGuestEdit) == Own::kSet);
}

// Run the production guest tick with a fake empire and no native editor or filesystem.
namespace coop_core {
static bool g_ship_fix = true;
static uint32_t mode, saved_ship, saved_world;
static spacelogic::GuestUfoWorld here{};
static spacelogic::GuestUfoKey empire_ship{};
struct {
    bool connected() const { return true; }
    net::Role role() const { return net::Role::Client; }
} g_sess;
namespace game { static uint32_t mode_id() { return mode; } }
namespace own_world { static bool space_other() { return false; } }
namespace world { static bool load_queued() { return false; } }
namespace spaceext { static bool rivals() { return false; } }
namespace spacerivals { static bool active() { return false; } }
namespace creations {
constexpr int kUfo = 1;
static bool explicitly_chosen(int) { return false; }
static bool key_known(spacelogic::GuestUfoKey) { return true; }
static uint32_t world_note(const char*, uint32_t world) { return world == saved_world ? saved_ship : 0; }
static void world_note_set(const char*, uint32_t world, uint32_t key)
{
    saved_world = world;
    saved_ship = key;
}
}
static bool mode_switch_pending() { return false; }
static auto current_guest_world() { return here; }
static uint8_t* guest_player_empire() { return reinterpret_cast<uint8_t*>(&empire_ship); }
static auto read_empire_ufo(uint8_t*) { return empire_ship; }
static void guest_ufo_apply_task(void*) {}
struct {
    void run_outside_frame(void (*task)(void*), void*) { CHECK(task == guest_ufo_apply_task); }
} host, *H = &host;
} // namespace coop_core
#define GUEST_UFO_TICK_ONLY
#define LOG(...) ((void)0)
#include "civ_arrival.cpp"
#undef LOG
#undef GUEST_UFO_TICK_ONLY

static void test_guest_ship_editor_load()
{
    using namespace coop_core;
    const GuestUfoKey original{17, 1, 2}, guest{42, 1, 2}, edited{55, 1, 2};
    here = {3, 0xAA};
    mode = modes::kSpace;
    empire_ship = original;
    g_pending_guest_ufo = guest;
    guest_ufo_tick(1);
    empire_ship = guest;
    guest_ufo_tick(4);
    CHECK(g_guest_ufo_applied && g_guest_ufo_orig == original);
    mode = modes::kEdit;
    guest_ufo_tick(5);
    mode = modes::kLoad;
    guest_ufo_tick(6);
    mode = modes::kSpace;
    empire_ship = edited;
    here = {4, 0}; // The filename may become available a frame after the new epoch.
    guest_ufo_tick(7);
    here.save = 0xAA;
    guest_ufo_tick(8);
    guest_ufo_tick(11);
    CHECK(g_guest_ufo_epoch == 4 && g_guest_ufo_orig == original);
    CHECK(g_pending_guest_ufo == edited && saved_ship == edited.i && !g_guest_ufo_apply_queued);
    mode = modes::kEdit;
    guest_ufo_tick(12);
    mode = modes::kLoad;
    guest_ufo_tick(13);
    mode = modes::kSpace;
    here = {5, 0xBB};
    empire_ship = {77, 1, 2};
    guest_ufo_tick(14);
    CHECK(g_guest_ufo_orig == empire_ship && !g_pending_guest_ufo.i && !g_guest_adopt_after_editor);
}

static void test_guest_ship_cancel_before_apply()
{
    using namespace coop_core;
    const GuestUfoKey original{17, 1, 2}, guest{42, 0x476A98C7u, 0x40656200u};
    here = {6, 0xCC};
    mode = modes::kSpace;
    empire_ship = original;
    creations::world_note_set(kGuestUfoNote, here.save, guest.i);
    guest_ufo_tick(15);
    CHECK(g_pending_guest_ufo == guest && !g_guest_ufo_applied);
    auto return_with_original = [&](double t) {
        mode = modes::kEdit;
        guest_ufo_tick(t);
        mode = modes::kLoad;
        guest_ufo_tick(t + 1);
        mode = modes::kSpace;
        ++here.epoch;
        empire_ship = original;
        guest_ufo_tick(t + 2);
        guest_ufo_tick(t + 5);
    };
    return_with_original(16); // cancel before the guest ship was ever applied
    CHECK(saved_ship == 42 && g_pending_guest_ufo == guest && g_guest_ufo_apply_queued);
    g_guest_ufo_apply_queued = false;
    empire_ship = guest;
    guest_ufo_tick(22);
    CHECK(g_guest_ufo_applied);
    return_with_original(23); // deliberate revert after the override took effect
    CHECK(!saved_ship && !g_pending_guest_ufo.i && !g_guest_ufo_apply_queued);
}

static void test_guest_ship_world_switch()
{
    using spacelogic::GuestUfoKey;
    using spacelogic::GuestUfoWorld;
    const GuestUfoWorld A{3, 0xAA}, B{4, 0xBB};
    const GuestUfoKey original{17, 1, 2}, guest{42, 1, 2};
    GuestUfoKey ship = guest;
    CHECK(A.changed(B) && A.changed({3, B.save}) && A.changed({4, A.save}));
    CHECK(!A.changed(A) && !A.changed({3, 0})); // a missing filename during loading is inconclusive
    CHECK(!A.swap_ship({3, 0}, ship, guest, original));
    // B happens to fly the same design before the next guest tick. Neither save-start nor disconnect
    // may put A's original into B, even if the save filename changed before the epoch advanced.
    CHECK(!A.swap_ship({3, B.save}, ship, guest, original));
    CHECK(ship == guest);
    ship = guest;
    CHECK(!A.swap_ship(B, ship, guest, original));
    CHECK(ship == guest);
    // A save started on A, then the world switched before save-end.
    ship = guest;
    CHECK(A.swap_ship(A, ship, guest, original) && ship == original);
    CHECK(!A.swap_ship(B, ship, original, guest));
    CHECK(ship == original);
    CHECK(!A.swap_ship({4, A.save}, ship, original, guest)); // a reload of the same file
    CHECK(A.swap_ship(A, ship, original, guest) && ship == guest);
    CHECK(!A.swap_ship(A, ship, original, guest));
}

static void test_guest_ship_persistence()
{
    using namespace ship_editor;
    constexpr uint32_t world = 0x9F4D4804u;
    constexpr uint32_t other = 0x85214A12u, ship = 0x1234u;
    CHECK(spacelogic::keep_guest_ufo(ship, 0, world));     // first Civ -> Space
    CHECK(spacelogic::keep_guest_ufo(ship, world, world)); // editor return
    CHECK(spacelogic::keep_guest_ufo(ship, world, 0));     // still loading
    // The pending ship from A must neither be saved to B nor suppress B's own ship.
    uint32_t pending = spacelogic::keep_guest_ufo(ship, world, other) ? ship : 0;
    CHECK(!pending);
    CHECK(should_restore_saved_guest_ufo(pending, other, false, 0x4321u));
    for (uint32_t key : {0x7A000000u, 0x7B000001u, 0x7C123456u, 0x7DFFFFFFu}) {
        CHECK(!is_persistable_guest_ufo(key));
        CHECK(!should_restore_saved_guest_ufo(0, world, false, key));
    }
    for (uint32_t key : {0x79FFFFFFu, 0x7E000000u}) {
        CHECK(is_persistable_guest_ufo(key));
        CHECK(should_restore_saved_guest_ufo(0, world, false, key));
    }
}

int main()
{
    test_guest_ship_editor_load();
    test_guest_ship_cancel_before_apply();
    test_guest_ship_world_switch();
    test_guest_ship_persistence();
    test_jump_target();
    test_jump_rivals();
    test_aborted();
    test_wave_return();
    test_owed_action();
    test_kept_store();
    test_kept_slot_reuse();
    test_kept_map();
    test_kept_rivals();
    test_restore_window();
    test_rejoin_kept();
    test_rejoin_slot_pair();
    test_deferred_rescue();
    test_host_damage_place();
    test_host_damage_return();
    test_direct_fleet_jump();
    test_legacy_fleet_interpolation();
    test_fleet_leads();
    test_audit_0717();
    test_colonize_mission();
    test_space_citizen_lead();
    test_tutorial_drive_sync();
    test_kept_reload_in_session();
    test_contracts_rivals_world_and_puppet_pol();
    test_personal_contract_rewards();
    test_star_gen_sync();
    test_spice_and_name_seed();
    test_partner_city_broadcast_and_restore_rules();
    test_kept_colony_restore_and_pose_rules();
    test_own_captain_outfitter_and_restore_rules();
    // BUG-1635: partner mirror empire friendly score boost & AI mission guard
    {
        CHECK(spaceallies::should_boost_ally_score(true, true, 0.0f));
        CHECK(spaceallies::should_boost_ally_score(true, true, -40.0f));
        CHECK(spaceallies::should_boost_ally_score(true, true, 59.9f));
        CHECK(!spaceallies::should_boost_ally_score(true, true, 80.0f));
        CHECK(!spaceallies::should_boost_ally_score(true, false, -50.0f)); // rivals/war: never boost
        CHECK(!spaceallies::should_boost_ally_score(false, true, -50.0f));
        // Third-party AI empire combat/capture quest targeting an allied partner's mirror empire -> blocked
        CHECK(spaceallies::should_block_ally_mission(true, false, false, false, false, 0x200u, 0x300u, 0x100u, false, true));
        // False eco-disaster event from an allied partner's mirror empire -> blocked
        CHECK(spaceallies::should_block_ally_mission(true, false, false, false, true, 0x300u, 0x300u, 0x100u, true, true));
        // Legitimate raid on a partner's mirror colony -> NEVER blocked
        CHECK(!spaceallies::should_block_ally_mission(true, true, false, false, true, 0x300u, 0x300u, 0x100u, true, true));
        // Adventure mission -> NEVER blocked
        CHECK(!spaceallies::should_block_ally_mission(true, false, true, false, false, 0x200u, 0x300u, 0x100u, false, true));
        // Rivals mode -> NEVER blocked
        CHECK(!spaceallies::should_block_ally_mission(true, false, false, true, false, 0x200u, 0x300u, 0x100u, false, true));
        // Normal AI quest targeting another AI empire -> NEVER blocked
        CHECK(!spaceallies::should_block_ally_mission(true, false, false, false, false, 0x200u, 0x400u, 0x100u, false, false));
    }
    // BUG-1638: live Space Together colony placement relay + NPC star takeover guard
    {
        CHECK(spaceallies::should_relay_live_colony_place(true, false, true, true, false, false, 0, 0x01000005u, 100.f,
                                                          0.f, 0.f));
        CHECK(!spaceallies::should_relay_live_colony_place(true, true, true, true, false, false, 0, 0x01000005u, 100.f,
                                                           0.f, 0.f)); // re-entrancy guard
        CHECK(!spaceallies::should_relay_live_colony_place(true, false, true, true, true, false, 0, 0x01000005u, 100.f,
                                                           0.f, 0.f)); // rivals mode
        CHECK(!spaceallies::should_relay_live_colony_place(true, false, true, true, false, true, 0, 0x01000005u, 100.f,
                                                           0.f, 0.f)); // space rivals mode
        CHECK(!spaceallies::should_relay_live_colony_place(true, false, true, true, false, false, 1, 0x01000005u, 100.f,
                                                           0.f, 0.f)); // not landed on planet
        CHECK(!spaceallies::should_relay_live_colony_place(true, false, true, true, false, false, 0, 0x01000005u, 0.f,
                                                           0.f, 0.f)); // invalid zero position

        // Receiver on exact same planet: unowned, own star, or unlanded mirror -> apply; NPC star / other planet / duplicate -> skip
        CHECK(spaceallies::should_apply_live_colony_drop(true, true, false, false, 0, 0x01000005u, 0x01000005u,
                                                         0xFFFFFFFFu, 0x100u, false, false, false));
        CHECK(spaceallies::should_apply_live_colony_drop(true, true, false, false, 0, 0x01000005u, 0x01000005u,
                                                         0x100u, 0x100u, false, false, false));
        CHECK(spaceallies::should_apply_live_colony_drop(true, true, false, false, 0, 0x01000005u, 0x01000005u,
                                                         0x200u, 0x100u, true, false, false));
        CHECK(!spaceallies::should_apply_live_colony_drop(true, true, false, false, 0, 0x01000005u, 0x01000005u,
                                                          0x200u, 0x100u, true, true, false)); // landed on mirror planet
        CHECK(!spaceallies::should_apply_live_colony_drop(true, true, false, false, 0, 0x01000005u, 0x01000005u,
                                                          0x300u, 0x100u, false, false, false)); // unrelated NPC star
        CHECK(!spaceallies::should_apply_live_colony_drop(true, true, false, false, 0, 0x01000006u, 0x01000005u,
                                                          0xFFFFFFFFu, 0x100u, false, false, false)); // different planet
        CHECK(!spaceallies::should_apply_live_colony_drop(true, true, false, false, 0, 0x01000005u, 0x01000005u,
                                                          0xFFFFFFFFu, 0x100u, false, false, true)); // city already near

        // NPC star takeover guard: allow only when NPC has 0 other colonized planets on that star
        CHECK(spaceallies::should_allow_npc_star_takeover(0));
        CHECK(!spaceallies::should_allow_npc_star_takeover(1));
        CHECK(!spaceallies::should_allow_npc_star_takeover(2));
    }
    // BUG-1646: block ALL non-raid missions offered by partner mirror empires (even non-eco quests targeting NPCs)
    {
        // Partner mirror offering a generic quest targeting an unrelated NPC -> blocked
        CHECK(spaceallies::should_block_ally_mission(true, false, false, false, false, 0x300u, 0x400u, 0x100u, true, false));
        // Partner mirror offering an eco-disaster event targeting itself -> blocked
        CHECK(spaceallies::should_block_ally_mission(true, false, false, false, true, 0x300u, 0x300u, 0x100u, true, true));
        // Legitimate raid on partner mirror colony -> still allowed
        CHECK(!spaceallies::should_block_ally_mission(true, true, false, false, false, 0x300u, 0x300u, 0x100u, true, true));
        // Unrelated NPC offering a mission targeting another unrelated NPC -> still allowed
        CHECK(!spaceallies::should_block_ally_mission(true, false, false, false, false, 0x400u, 0x500u, 0x100u, false, false));
    }
    // BUG-1695 / BUG-1699 / BUG-1702: Space wire validation, weapon FX filter, capped maps, and epoch-tagged queues
    {
        // Weapon FX filter: allow combat weapon strategies, reject non-weapon strategies and superweapons
        CHECK(spacelogic::is_broadcastable_player_fx_tool(0x2FD3EB55u, 0x12345678u)); // DefaultProjectileWeapon
        CHECK(spacelogic::is_broadcastable_player_fx_tool(0xFC20C32Du, 0x12345678u)); // DefaultBeamTool
        CHECK(spacelogic::is_broadcastable_player_fx_tool(0x6CB0B689u, 0x12345678u)); // DefaultAoETool
        CHECK(spacelogic::is_broadcastable_player_fx_tool(0x8A8B6F35u, 0x12345678u)); // ArtilleryWeaponStrategy
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0xF58C1654u, 0x12345678u)); // Abduct
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0xFE8FA3D3u, 0x12345678u)); // Scan
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0x733B280Cu, 0x12345678u)); // PlaceColony
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0xEC439B3Fu, 0x12345678u)); // PlaceObject
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0x72E076A7u, 0x12345678u)); // Genesis
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0x3E5E4A39u, 0x12345678u)); // MindErase
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0xB0DA49D9u, 0x12345678u)); // Default non-weapon
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0x2FD3EB55u, 0x05475298u)); // Planet Buster
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0x6CB0B689u, 0x1CC65FA3u)); // Fanatical Frenzy
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0x6CB0B689u, 0xA43B6F38u)); // Gravitation Wave
        CHECK(!spacelogic::is_broadcastable_player_fx_tool(0x2FD3EB55u, 0u));          // zero tool id

        // 56-byte Transform float validation (+0x04..+0x37)
        uint8_t xf[0x38] = {};
        xf[0] = 0xFF; xf[1] = 0xFF; xf[2] = 0xFF; xf[3] = 0xFF; // flags word is not a float
        float one = 1.0f;
        std::memcpy(xf + 0x10, &one, 4);
        CHECK(spacelogic::finite_transform(xf));
        CHECK(!spacelogic::finite_transform(nullptr));
        float bad_nan = std::numeric_limits<float>::quiet_NaN();
        float bad_inf = std::numeric_limits<float>::infinity();
        for (size_t off = 4; off < 0x38; off += 4) {
            uint8_t bad[0x38];
            std::memcpy(bad, xf, sizeof bad);
            std::memcpy(bad + off, &bad_nan, 4);
            CHECK(!spacelogic::finite_transform(bad));
            std::memcpy(bad + off, &bad_inf, 4);
            CHECK(!spacelogic::finite_transform(bad));
        }

        // WC_DAMAGE strict (noun, offset) whitelist
        CHECK(spacelogic::is_valid_world_combat_target(spacelogic::kCityHallNoun, 0x120));
        CHECK(spacelogic::is_valid_world_combat_target(spacelogic::kHouseNoun, 0x120));
        CHECK(spacelogic::is_valid_world_combat_target(spacelogic::kCityNoun, 0x120));
        CHECK(spacelogic::is_valid_world_combat_target(spacelogic::kTurretNoun, 0x588));
        CHECK(spacelogic::is_valid_world_combat_target(spacelogic::kCreatureNoun, 0x5A8));
        CHECK(spacelogic::is_valid_world_combat_target(spacelogic::kCitizenNoun, 0x5A8));
        CHECK(!spacelogic::is_valid_world_combat_target(spacelogic::kUfoNoun, 0x508));
        CHECK(!spacelogic::is_valid_world_combat_target(spacelogic::kUfoNoun, 0x120));
        CHECK(!spacelogic::is_valid_world_combat_target(spacelogic::kTurretNoun, 0x120));  // wrong offset
        CHECK(!spacelogic::is_valid_world_combat_target(spacelogic::kCityHallNoun, 0x588)); // wrong offset
        CHECK(!spacelogic::is_valid_world_combat_target(spacelogic::kCityHallNoun, 0x04));  // hostile arbitrary offset
        CHECK(!spacelogic::is_valid_world_combat_target(0x02446194u, 0x120));               // dead noun
        CHECK(!spacelogic::is_valid_world_combat_target(0x018C90E8u, 0x120));               // dead noun

        // WC_DESTROY_CITY, WC_COLONY_OP, and TFX_ABDUCT noun whitelists
        CHECK(spacelogic::is_valid_destroy_city_noun(spacelogic::kCityNoun));
        CHECK(!spacelogic::is_valid_destroy_city_noun(0x02446194u));
        CHECK(!spacelogic::is_valid_destroy_city_noun(spacelogic::kUfoNoun));

        CHECK(spacelogic::is_valid_colony_op(spacelogic::kColonyOpRepairHall, spacelogic::kCityHallNoun));
        CHECK(!spacelogic::is_valid_colony_op(spacelogic::kColonyOpRepairHall, spacelogic::kUfoNoun));
        CHECK(spacelogic::is_valid_colony_op(spacelogic::kColonyOpSell, spacelogic::kTurretNoun));
        CHECK(spacelogic::is_valid_colony_op(spacelogic::kColonyOpDemolish, spacelogic::kCityNoun));
        CHECK(spacelogic::is_valid_colony_op(spacelogic::kColonyOpDemolish, spacelogic::kCityHallNoun));
        CHECK(!spacelogic::is_valid_colony_op(spacelogic::kColonyOpDemolish, spacelogic::kUfoNoun));
        CHECK(!spacelogic::is_valid_colony_op(0xDEADBEEFu, spacelogic::kCityNoun));

        CHECK(spacelogic::is_abductable_noun(spacelogic::kCreatureNoun));
        CHECK(spacelogic::is_abductable_noun(spacelogic::kCitizenNoun));
        CHECK(spacelogic::is_abductable_noun(spacelogic::kVehicleNoun));
        CHECK(spacelogic::is_abductable_noun(spacelogic::kPlanetaryArtifactNoun));
        CHECK(!spacelogic::is_abductable_noun(spacelogic::kUfoNoun));
        CHECK(!spacelogic::is_abductable_noun(spacelogic::kCityNoun));
        CHECK(!spacelogic::is_abductable_noun(spacelogic::kCityHallNoun));
        CHECK(!spacelogic::is_abductable_noun(0x018C90E8u));

        // Capped map insertion never creates empty entries past max_keys (BUG-1699)
        std::map<uint32_t, std::vector<int>> pm;
        CHECK(spacelogic::try_push_capped_map(pm, 1u, 10, 2, 2));
        CHECK(spacelogic::try_push_capped_map(pm, 2u, 20, 2, 2));
        CHECK(!spacelogic::try_push_capped_map(pm, 3u, 30, 2, 2));
        CHECK(pm.size() == 2 && pm.count(3u) == 0);
        CHECK(spacelogic::try_push_capped_map(pm, 1u, 11, 2, 2));
        CHECK(!spacelogic::try_push_capped_map(pm, 1u, 12, 2, 2));
        CHECK(pm[1u].size() == 2);

        // EpochQueue and EpochSet cap and world_epoch invalidation (BUG-1699)
        spacelogic::EpochQueue<int> eq;
        eq.push(0, 99, 4);
        CHECK(eq.empty());
        eq.push(1, 10, 2);
        eq.push(1, 20, 2);
        eq.push(1, 30, 2); // evicts oldest (10)
        CHECK(eq.size() == 2);
        auto wrong = eq.take_if_epoch(2); // stale world drops entries
        CHECK(wrong.empty() && eq.empty());
        eq.push(2, 40, 2);
        eq.push(2, 50, 2);
        auto right = eq.take_if_epoch(2);
        CHECK(right.size() == 2 && right[0] == 40 && right[1] == 50 && eq.empty());

        spacelogic::EpochSet es;
        CHECK(!es.insert(0, 1u, 2));
        CHECK(es.insert(1, 100u, 2));
        CHECK(es.insert(1, 200u, 2));
        CHECK(!es.insert(1, 300u, 2)); // cap reached
        CHECK(es.size() == 2);
        CHECK(es.drop_if_stale(2)); // stale world clears set
        CHECK(es.empty());
        CHECK(es.insert(2, 300u, 2));
        CHECK(!es.drop_if_stale(2) && es.size() == 1);
    }
    // BUG-1730 / BUG-1731 / BUG-1733 / BUG-1734: Rivals attack pol, AoE FX strategy, eco LRU desync safety,
    // trade leave refund guard, badge whitelist, bounded CityAsmTable, and Space wire decoder bounds.
    {
        using namespace spacelogic;
        constexpr uint32_t kMyPol = 0x80000001u;
        constexpr uint32_t kRivalMirror = 0x80000022u;
        constexpr uint32_t kNpcPol = 0x80000099u;
        constexpr uint32_t kPirate = 0xFFFFFFFFu;

        // BUG-1730: remote_attack_pol never blames receiver's empire in Space Rivals
        CHECK(remote_attack_pol(false, kMyPol, kRivalMirror, kNpcPol, false) == kMyPol);
        CHECK(remote_attack_pol(false, kMyPol, kRivalMirror, kMyPol, true) == kPirate);
        CHECK(remote_attack_pol(true, kMyPol, kRivalMirror, kNpcPol, false) == kRivalMirror);
        CHECK(remote_attack_pol(true, kMyPol, kRivalMirror, kMyPol, true) == kRivalMirror);
        CHECK(remote_attack_pol(true, kMyPol, kPirate, kNpcPol, false) == kPirate);
        CHECK(remote_attack_pol(true, kMyPol, 0u, kMyPol, true) == kPirate);
        CHECK(remote_attack_pol(true, kMyPol, kPirate, kPirate, false) == kMyPol); // pirates: avoid -1 vs -1 drop
        CHECK(remote_attack_pol(true, kMyPol, kRivalMirror, kPirate, false) == kRivalMirror);

        // BUG-1730: AoE player FX strategies
        CHECK(is_aoe_player_fx_strategy(0x6CB0B689u)); // DefaultAoETool
        CHECK(is_aoe_player_fx_strategy(0x8A8B6F35u)); // ArtilleryWeaponStrategy
        CHECK(!is_aoe_player_fx_strategy(0xFC20C32Du)); // DefaultBeamTool

        // BUG-1731: eco_lru_evict handles empty/desynchronized g_kept_t without dereferencing end()
        std::map<uint32_t, int> kept;
        std::map<uint32_t, double> kept_t;
        for (uint32_t i = 1; i <= 70; i++)
            kept[i] = (int)i;
        kept_t[1] = 1.0;
        kept_t[2] = 2.0; // deliberately fewer timestamps than kept entries
        eco_lru_evict(kept, kept_t, 64);
        CHECK(kept.size() == 64);
        CHECK(kept.count(1) == 0 && kept.count(2) == 0);
        // Empty kept_t still evicts cleanly
        kept_t.clear();
        eco_lru_evict(kept, kept_t, 10);
        CHECK(kept.size() == 10);

        // BUG-1733: tick_pending refund guard matches on_session_end BUG-0542
        CHECK(!should_refund_on_peer_leave(true, true, false));  // delivered K_TOOL / K_SELL -> NO refund
        CHECK(should_refund_on_peer_leave(true, true, true));    // K_OFFER -> refund (waited for click)
        CHECK(should_refund_on_peer_leave(true, false, false));  // undelivered -> refund
        CHECK(should_refund_on_peer_leave(false, true, false));  // fix off -> legacy refund

        // BUG-1734 / BUG-1869: K_BADGE_PROGRESS whitelist verified against SporeApp.exe BadgeManager_GetEventCount
        // (0x00FE5440..0x00FE58A8): excludes Joker (0x1D), BadgePoints (0x0C), OOB, and state-synced events
        // (0x00 Colonist, 0x01 Diplomat, 0x03 Terra-Wrangler, 0x04 Traveler, 0x05 Warmonger, 0x0E Missionista,
        // 0x19 Trader, 0x1A Economist, 0x1B Conqueror), while allowing 0x07 Gopher, 0x08 Cleaner, 0x09 Eco Hero,
        // 0x0A Zoologist, and combat/exploration/discovery events.
        CHECK(!is_syncable_badge_event(0x1Du)); // Joker cheat flag!
        CHECK(!is_syncable_badge_event(0x0Cu)); // BadgePoints aggregate
        CHECK(!is_syncable_badge_event(0x00u)); // Colonist - Planets Colonized
        CHECK(!is_syncable_badge_event(0x01u)); // Diplomat - Alliances Formed
        CHECK(!is_syncable_badge_event(0x03u)); // Terra-Wrangler - Planets Terraformed
        CHECK(!is_syncable_badge_event(0x04u)); // Traveler - Empires Met
        CHECK(!is_syncable_badge_event(0x05u)); // Warmonger - Wars Started
        CHECK(!is_syncable_badge_event(0x0Eu)); // Missionista - Missions Completed (K_MISSION)
        CHECK(!is_syncable_badge_event(0x19u)); // Trader - Trade Routes Established (K_TRADE_ROUTE)
        CHECK(!is_syncable_badge_event(0x1Au)); // Economist - Systems Bought (K_STAR_OWNER)
        CHECK(!is_syncable_badge_event(0x1Bu)); // Conqueror - Planets Conquered (K_STAR_OWNER)
        CHECK(!is_syncable_badge_event(0x28u)); // out of range
        CHECK(!is_syncable_badge_event(0xFFFFFFFFu));
        CHECK(is_syncable_badge_event(0x02u));  // Exploration / Stars
        CHECK(is_syncable_badge_event(0x06u));  // Combat / Exploration
        CHECK(is_syncable_badge_event(0x07u));  // Gopher - Delivery Missions
        CHECK(is_syncable_badge_event(0x08u));  // Cleaner - Eradication Missions
        CHECK(is_syncable_badge_event(0x09u));  // Eco Hero - Eco Disasters Averted
        CHECK(is_syncable_badge_event(0x0Au));  // Zoologist - Ecosystems Filled
        CHECK(is_syncable_badge_event(0x0Bu));  // RaresFound
        CHECK(is_syncable_badge_event(0x0Du));  // valid combat/exploration event
        CHECK(is_syncable_badge_event(0x0Fu));  // valid combat/exploration event
        CHECK(is_syncable_badge_event(0x10u));  // valid combat/exploration event

        // BUG-1734: CityAsmTable cap (64), TTL (30s), duplicate chunk dedup, and hash check
        CityAsmTable tbl;
        std::vector<uint8_t> blob(2000);
        for (size_t i = 0; i < blob.size(); i++)
            blob[i] = (uint8_t)(i * 37u + 11u);
        uint32_t bh = CityAsmTable::fnv1a(blob);
        std::vector<uint8_t> out;
        // Sending chunk 0 three times must NOT complete the 3-chunk blob (duplicate offset dedup!)
        CHECK(!tbl.take(1, 0x100, bh, 2000, 0, blob.data(), 900, 10.0, out));
        CHECK(!tbl.take(1, 0x100, bh, 2000, 0, blob.data(), 900, 10.1, out));
        CHECK(!tbl.take(1, 0x100, bh, 2000, 0, blob.data(), 900, 10.2, out));
        // Unaligned offset rejected
        CHECK(!tbl.take(1, 0x100, bh, 2000, 450, blob.data() + 450, 900, 10.3, out));
        // Out-of-order chunk 2 then chunk 1 completes cleanly
        CHECK(!tbl.take(1, 0x100, bh, 2000, 1800, blob.data() + 1800, 200, 10.4, out));
        CHECK(tbl.take(1, 0x100, bh, 2000, 900, blob.data() + 900, 900, 10.5, out));
        CHECK(out == blob && tbl.size() == 0);
        // Cap at 64 entries under flood + TTL eviction
        for (uint32_t p = 1; p <= 100; p++)
            CHECK(!tbl.take(2, p, bh, 2000, 0, blob.data(), 900, 20.0 + (double)p * 0.01, out));
        CHECK(tbl.size() == CityAsmTable::kMaxEntries);
        tbl.evict_expired(100.0);
        CHECK(tbl.size() == 0);

        // BUG-1734: Space wire validation helpers for K_SCULPT, K_COLOUR, K_EVENT, and K_SNAP
        {
            wire::space_core::Sculpt sc;
            sc.place = 0x40000001u;
            sc.effect = 0x12345678u;
            float nanv = std::numeric_limits<float>::quiet_NaN();
            std::memcpy(sc.xf + 4, &nanv, 4);
            net::Writer w;
            sc.write(w);
            net::Reader rd(w.data.data(), w.data.size());
            wire::space_core::Sculpt sc2;
            CHECK(sc2.read(rd) && !spacelogic::finite_transform(sc2.xf)); // NaN in transform rejected at receive
        }
        {
            CHECK(spacelogic::is_valid_planet_colour(12u, 3u, 0xFFFFFFFFu));
            CHECK(spacelogic::is_valid_planet_colour(0xFFFFFFFFu, 0u, 15u));
            CHECK(spacelogic::is_valid_planet_colour(64u, 0u, 0u));
            CHECK(!spacelogic::is_valid_planet_colour(65u, 0u, 0u));  // ramp > 64 rejected
            CHECK(!spacelogic::is_valid_planet_colour(1u, 16u, 0u));  // colour index >= 16 rejected
            CHECK(!spacelogic::is_valid_planet_colour(1u, 0u, 99u));  // colour index >= 16 rejected
        }
        {
            CHECK(spacelogic::is_valid_dip_event_scale(1.0f));
            CHECK(!spacelogic::is_valid_dip_event_scale(std::numeric_limits<float>::infinity()));
            CHECK(!spacelogic::is_valid_dip_event_scale(std::numeric_limits<float>::quiet_NaN()));
            CHECK(spacelogic::is_valid_dip_snap_counts(512));
            CHECK(!spacelogic::is_valid_dip_snap_counts(513));
        }
    }
    // BUG-1769 / BUG-1785 / BUG-1787 / BUG-1788: StarType 4..16, Guest-leader editor exit, EpochSet buster ledger,
    // KeptStore::session_end, and RestoreWindow none-completion for K_BADGES_KEPT
    {
        // SPACE-11: StarType filter rejects core (1), black hole (2), proto-disk (3), >16; accepts single (4..6) & binary (7..16)
        spacerivals::CandidatePlanet cp;
        cp.star_id = 100;
        cp.planet_id = 0x01000064u;
        cp.planet_type = 3; // T1 planet
        cp.tech_level = 0;
        cp.dist_from_host = 25.0f;
        std::set<uint32_t> empty_res;
        for (int st : {0, 1, 2, 3, 17, 99, -1}) {
            cp.star_type = st;
            CHECK(!spacerivals::is_suitable_emigration_planet(cp, 1, empty_res));
        }
        for (int st : {4, 5, 6, 7, 8, 12, 16}) {
            cp.star_type = st;
            CHECK(spacerivals::is_suitable_emigration_planet(cp, 1, empty_res));
        }

        // SPACE-13: Guest Leader entering editor causes Mirror(1) -> None/Leader(2) with drop_mirrors=true in same place
        squadron_logic::Place pl{squadron_logic::kSpaceMode, 0x40000042u};
        auto tr1 = squadron_logic::step_role(squadron_logic::FleetRole::Mirror, 1, pl,
                                             squadron_logic::FleetRole::None, squadron_logic::kNoLeader, pl);
        CHECK(tr1.changed && tr1.drop_mirrors);
        auto tr2 = squadron_logic::step_role(squadron_logic::FleetRole::Mirror, 1, pl,
                                             squadron_logic::FleetRole::Leader, 2, pl);
        CHECK(tr2.changed && tr2.drop_mirrors && tr2.clear_leader);

        // SPACE-02: Destroyed planet EpochSet deduplicates, bounds, and drops across world epochs
        spacelogic::EpochSet destroyed;
        CHECK(destroyed.insert(5, 0x01000010u, 2));
        CHECK(!destroyed.insert(5, 0x01000010u, 2)); // duplicate
        CHECK(destroyed.insert(5, 0x02000010u, 2));
        CHECK(!destroyed.insert(5, 0x03000010u, 2)); // cap=2
        CHECK(destroyed.items.size() == 2);
        CHECK(destroyed.drop_if_stale(6) && destroyed.empty());

        // SPACE-18: KeptStore::session_end() unbinds peer IDs and clears restoring while keeping persisted entries
        spacekept::KeptStore<std::vector<uint32_t>> ks;
        auto& e = ks.bind("player_a", 1, "Alice", false);
        ks.keep(e, std::vector<uint32_t>{0x01000005u});
        ks.begin(e, 10.0);
        CHECK(e.restoring && e.id == 1);
        ks.session_end();
        CHECK(!e.restoring && e.id == spacekept::kNoId && e.have);

        // SPACE-12: RestoreWindow::pending() closes when K_BADGES_KEPT(have=false) marks win.none = epoch
        spacekept::RestoreWindow rw;
        rw.joined(true, 1);
        rw.sent(2, true, 10.0);
        CHECK(rw.pending(2, 12.0, 20.0));
        rw.none = 2;
        CHECK(!rw.pending(2, 12.0, 20.0));
    }
    // BUG-1814 / BUG-1815: Space Stage Gameplay Design tests (GD-01, GD-19, GD-20, GD-45, GD-46, GD-47, GD-62)
    {
        printf("BUG-1814 / BUG-1815 Space Stage Gameplay Design\n");

        // GD-01: feature_allowed_for_space allows allies/finale in Space Rivals even if Rivals preset turns them off
        CHECK(spacelogic::feature_allowed_for_space(false, true, true));
        CHECK(!spacelogic::feature_allowed_for_space(false, true, false));
        CHECK(!spacelogic::feature_allowed_for_space(false, false, true));
        CHECK(spacelogic::feature_allowed_for_space(true, false, false));

        // GD-19 / BUG-1869: Global per-colony spice demand tracker enforces kDemand across all sellers, window expiry,
        // and 3p/4p third-party K_SELL_ACK reconciliation for failed/partial sales.
        spacelogic::ColonyDemandTracker dem;
        CHECK(dem.left(0x01000010u, 100.0) == 30);
        CHECK(dem.take(0x01000010u, 10, 100.0) == 10);
        dem.note(0x01000010u, 15, 110.0); // peer seller's sale tracked globally
        CHECK(dem.left(0x01000010u, 120.0) == 5);
        CHECK(dem.take(0x01000010u, 10, 120.0) == 5); // clamped to remaining global demand
        CHECK(dem.take(0x01000010u, 10, 125.0) == 0); // full demand blocks further sales
        dem.undo(0x01000010u, 5, 120.0);
        CHECK(dem.left(0x01000010u, 130.0) == 5);
        CHECK(dem.left(0x01000010u, 701.0) == 30); // window expires after 600s

        // BUG-1869: 3p/4p third-party observer reconciles K_SELL_ACK unfilled portion (n - got)
        spacelogic::ColonyDemandTracker obs;
        obs.note_observed_sell(1, 0, 42, 0x01000020u, 25, 200.0); // Guest 1 tries to sell 25 to Host
        CHECK(obs.left(0x01000020u, 201.0) == 5);
        CHECK(obs.reconcile_observed_ack(0, 1, 42, 10) == 15);    // Host only accepted 10 -> undo 15
        CHECK(obs.left(0x01000020u, 202.0) == 20);
        CHECK(obs.reconcile_observed_ack(0, 1, 42, 0) == 0);      // duplicate ACK is a no-op
        obs.note_observed_sell(2, 1, 43, 0x01000020u, 20, 205.0); // Guest 2 tries to sell 20 to Guest 1
        CHECK(obs.left(0x01000020u, 206.0) == 0);
        CHECK(obs.reconcile_observed_ack(1, 2, 43, 0) == 20);     // Fully rejected -> undo all 20
        CHECK(obs.left(0x01000020u, 207.0) == 20);

        // A delayed refusal of an old sale must not undo purchases in the next window.
        spacelogic::ColonyDemandTracker late;
        late.note(10, 10, 0);
        late.note_observed_sell(1, 0, 51, 10, 10, 599);
        CHECK(late.take(10, 8, 601) == 8);
        late.reconcile_observed_ack(0, 1, 51, 0);
        CHECK(late.left(10, 602) == 22);
        late.undo(10, 6, 598);
        CHECK(late.left(10, 602) == 22);
        // Reusing a seller and transaction ID must not release that stale reservation either.
        late.note(11, 10, 0);
        late.note_observed_sell(1, 0, 52, 11, 10, 599);
        CHECK(late.take(11, 9, 601) == 9);
        late.note_observed_sell(1, 0, 52, 11, 5, 602);
        CHECK(late.left(11, 603) == 16);
        late.reconcile_observed_ack(0, 1, 52, 2);
        CHECK(late.left(11, 604) == 19);

        // GD-20: Co-op Space bonuses strictly Space Together only (blocked in Rivals even for Allies)
        CHECK(spacelogic::coop_space_bonus_allowed(false, false, false));
        CHECK(!spacelogic::coop_space_bonus_allowed(true, false, false));
        CHECK(!spacelogic::coop_space_bonus_allowed(false, true, false));
        CHECK(!spacelogic::coop_space_bonus_allowed(false, false, true));

        // GD-45: Rank-gated contract tool rewards & accept lock after S_ACTIVE
        CHECK(!spacelogic::contract_tool_allowed_for_rank(0x4542380Au, 0)); // Shield blocked at Rank 0
        CHECK(!spacelogic::contract_tool_allowed_for_rank(0x4542380Au, 2)); // Shield blocked at Rank 2
        CHECK(spacelogic::contract_tool_allowed_for_rank(0x4542380Au, 3));  // Shield allowed at Rank 3
        CHECK(!spacelogic::contract_tool_allowed_for_rank(0x44808DE7u, 3)); // Cloak blocked at Rank 3
        CHECK(spacelogic::contract_tool_allowed_for_rank(0x44808DE7u, 4));  // Cloak allowed at Rank 4
        CHECK(!spacelogic::contract_tool_allowed_for_rank(0x931426A0u, 3)); // Atmo Gen blocked at Rank 3
        CHECK(spacelogic::contract_tool_allowed_for_rank(0x931426A0u, 4));  // Atmo Gen allowed at Rank 4
        CHECK(!spacelogic::contract_tool_allowed_for_rank(0x6DB0189Au, 1)); // Laser 2 blocked at Rank 1
        CHECK(spacelogic::contract_tool_allowed_for_rank(0x6DB0189Au, 2));  // Laser 2 allowed at Rank 2
        CHECK(!spacelogic::contract_tool_allowed_for_rank(0xFC22027Au, 4)); // Proton Missile 3 blocked at Rank 4
        CHECK(spacelogic::contract_tool_allowed_for_rank(0xFC22027Au, 5));  // Proton Missile 3 allowed at Rank 5
        CHECK(!spacelogic::contract_tool_allowed_for_rank(0x4542380Au, -1)); // uninitialized rank rejected
        CHECK(spacelogic::contract_accept_allowed(1, 1));  // S_OFFERED allowed
        CHECK(!spacelogic::contract_accept_allowed(2, 1)); // S_ACTIVE locked

        // GD-46: AOE Repair 1.0s / 7% throttle, disabled-ship damping, and Space Together posse cap
        CHECK(std::fabs(spacelogic::kAoeRepairCooldownSecs - 1.0) < 1e-6);
        CHECK(std::fabs(spacelogic::kAoeRepairHealFrac - 0.07f) < 1e-6f);
        CHECK(!spacelogic::aoe_repair_ready(10.0, 10.5));
        CHECK(spacelogic::aoe_repair_ready(10.0, 11.0));
        float prev_p[3] = {100.f, 0.f, 0.f};
        float cur_p[3] = {110.f, 0.f, 0.f};
        float out_p[3] = {};
        spacelogic::damp_disabled_ship_pos(prev_p, cur_p, out_p);
        CHECK(out_p[0] > 100.f && out_p[0] < 102.f); // damped heavily from +10 step
        float far_p[3] = {500.f, 0.f, 0.f};
        spacelogic::damp_disabled_ship_pos(prev_p, far_p, out_p);
        CHECK(std::fabs(out_p[0] - 500.f) < 1e-3f); // large transition snaps cleanly
        CHECK(squadron_logic::max_posse_per_player(false, 1) == 0);
        CHECK(squadron_logic::max_posse_per_player(false, 2) == 3);
        CHECK(squadron_logic::max_posse_per_player(false, 3) == 2);
        CHECK(squadron_logic::max_posse_per_player(false, 4) == 2);
        CHECK(squadron_logic::max_posse_per_player(true, 4) == 0); // Rivals uncapped

        // GD-47: Space Together Guest diplomacy & Galactic Code superweapon gate
        CHECK(spacelogic::guest_together_diplo_blocked(true, true, false, false));
        CHECK(!spacelogic::guest_together_diplo_blocked(true, true, true, false));  // Host allowed
        CHECK(!spacelogic::guest_together_diplo_blocked(true, true, false, true));  // Rivals independent
        CHECK(spacelogic::guest_together_superweapon_blocked(true, true, false, false, spacelogic::kToolPlanetBuster,
                                                             0x80000002u, 0x80000001u));
        CHECK(spacelogic::guest_together_superweapon_blocked(true, true, false, false, spacelogic::kToolFanaticalFrenzy,
                                                             0x80000002u, 0x80000001u));
        CHECK(!spacelogic::guest_together_superweapon_blocked(true, true, false, false, spacelogic::kToolPlanetBuster,
                                                              0xFFFFFFFFu, 0x80000001u)); // unowned planet allowed
        CHECK(!spacelogic::guest_together_superweapon_blocked(true, true, true, false, spacelogic::kToolPlanetBuster,
                                                              0x80000002u, 0x80000001u)); // Host allowed
        CHECK(!spacelogic::guest_together_superweapon_blocked(true, true, false, true, spacelogic::kToolPlanetBuster,
                                                              0x80000002u, 0x80000001u)); // Rivals allowed

        // GD-62 / BUG-1869: Tool gift deny list (Staff of Life in Rivals, tier-3 superweapons in Rivals or Rank < 5;
        // all 14 normal buyable Space ammo consumables remain giftable)
        CHECK(spacelogic::is_gift_denied_tool(spacelogic::kToolStaffOfLife, true, 10));
        CHECK(!spacelogic::is_gift_denied_tool(spacelogic::kToolStaffOfLife, false, 1));
        CHECK(spacelogic::is_gift_denied_tool(spacelogic::kToolPlanetBuster, false, 4));
        CHECK(!spacelogic::is_gift_denied_tool(spacelogic::kToolPlanetBuster, false, 5));
        CHECK(spacelogic::is_gift_denied_tool(spacelogic::kToolPlanetBuster, true, 10));
        CHECK(spacelogic::is_gift_denied_tool(spacelogic::kToolMonolith, false, 2));
        CHECK(!spacelogic::is_gift_denied_tool(spacelogic::kToolMonolith, false, 5));
        CHECK(spacelogic::is_gift_denied_tool(spacelogic::kToolUberTurret, false, 3));
        CHECK(spacelogic::is_gift_denied_tool(spacelogic::kToolFanaticalFrenzy, false, 0));
        CHECK(!spacelogic::is_gift_denied_tool(0x144DF50Au, false, 0)); // Antimatter Bomb remains giftable
        for (uint32_t normal_consumable : {
                 0xF06A8152u, // Anti-Matter Missile
                 0xE463F2FCu, // Energy Pack
                 0xBDE7AB7Eu, // Energy Mega Pack
                 0xF5B4B113u, // Repair Pack
                 0xB1C81165u, // Repair Mega Pack
                 0x4E71BFA6u, // AOE Repair
                 0x3AAB4C0Eu, // Embassy
                 0x405DC1DFu, // Wildlife Sanctuary
                 0xCACA744Au, // Global Mind Erase
                 0x39D77A0Cu, // Planet Scan
                 0x957260CEu, // Create Creature
                 0x6A913B86u, // Creature Tweaker
                 0x1E180798u, // Supersizer
                 0x45C3D5E9u, // Species Eradicator
             }) {
            CHECK(!spacelogic::is_gift_denied_tool(normal_consumable, false, 0));
            CHECK(!spacelogic::is_gift_denied_tool(normal_consumable, true, 0));
        }

        // BUG-1869: Shared edited planet dirty flag clears only after leaving the edited planet
        CHECK(!spacelogic::should_clear_edited_shared_planet(true, 0x01000010u, 0x01000010u));
        CHECK(spacelogic::should_clear_edited_shared_planet(true, 0x01000010u, 0u));
        CHECK(spacelogic::should_clear_edited_shared_planet(true, 0x01000010u, 0x02000010u));
        CHECK(!spacelogic::should_clear_edited_shared_planet(false, 0x01000010u, 0u));

        // BUG-1825: Space diplomacy tribute clear gate suppresses idle no-op ClearTributeDemand calls
        CHECK(!spacelogic::should_send_tribute_clear(false, false, false)); // idle per-frame clear -> drop
        CHECK(spacelogic::should_send_tribute_clear(true, false, false));   // explicit kPaid -> send
        CHECK(spacelogic::should_send_tribute_clear(false, true, false));   // timer byte [emp+0x140] was running -> send
        CHECK(spacelogic::should_send_tribute_clear(false, false, true));   // tracked active NPC -> send
        CHECK(spacelogic::should_send_tribute_clear(true, true, true));     // paid active tribute -> send

        // BUG-2048: Backward-compatible K_RAID optional tail (event_kind + remaining), K_MISSION_CLAIM optional
        // target waypoint tail, Rivals FoW filtering, and raid/eco-disaster HUD counter formatting.
        {
            // 1. Legacy 5-byte K_RAID payload decodes with defaults (raid, 0 remaining).
            net::Writer wl;
            wire::space_core::Raid{0x41000042u, 3u}.write(wl);
            net::Reader rl(wl.data.data(), wl.data.size());
            wire::space_core::Raid r_out;
            CHECK(r_out.read(rl));
            CHECK(r_out.place == 0x41000042u && r_out.state == 3u && rl.left() == 0);
            uint8_t ev_kind = rl.left() >= 1 ? rl.u8() : 0u;
            uint16_t rem = rl.left() >= 2 ? rl.u16() : 0u;
            CHECK(ev_kind == 0u && rem == 0u);

            // 2. Extended 8-byte K_RAID eco-disaster payload remains readable by legacy peers and exposes tail.
            net::Writer we;
            wire::space_core::Raid{0x42000099u, 3u}.write(we);
            we.u8(1u); // event_kind: eco_disaster
            we.u16(7u);
            net::Reader re_legacy(we.data.data(), we.data.size());
            wire::space_core::Raid r_legacy;
            CHECK(r_legacy.read(re_legacy) && r_legacy.place == 0x42000099u && r_legacy.state == 3u);
            CHECK(re_legacy.left() == 3u);
            uint8_t k2 = re_legacy.u8();
            uint16_t rem2 = re_legacy.u16();
            CHECK(re_legacy.ok() && k2 == 1u && rem2 == 7u && re_legacy.left() == 0);

            // 3. Extended K_MISSION_CLAIM optional 9-byte target star/planet/kind tail roundtrips backward-compatibly.
            net::Writer wm;
            wire::space_core::MissionClaim{0x80000011u, 0x01000010u, 0x12345678u, 1u}.write(wm);
            wm.u32(0x00000055u); // target_star
            wm.u32(0x02000055u); // target_planet
            wm.u8(2u);           // kind: partner_mission
            net::Reader rm(wm.data.data(), wm.data.size());
            wire::space_core::MissionClaim cl_out;
            CHECK(cl_out.read(rm) && cl_out.claimed == 1u && rm.left() == 9u);
            uint32_t tstar = rm.u32(), tplanet = rm.u32();
            uint8_t mkind = rm.u8();
            CHECK(rm.ok() && tstar == 0x00000055u && tplanet == 0x02000055u && mkind == 2u && rm.left() == 0);

            // 4. Rivals FoW mission waypoint filter: allow in Space Together or for Allies; block Neutral/War Rivals.
            auto allow_beacon = [](bool rivals_fow, bool is_ally, uint8_t origin, uint8_t me, uint32_t star) {
                return origin != me && star != 0 && (!rivals_fow || is_ally);
            };
            CHECK(allow_beacon(false, false, 1, 0, 0x55u));
            CHECK(allow_beacon(true, true, 1, 0, 0x55u));
            CHECK(!allow_beacon(true, false, 1, 0, 0x55u));
            CHECK(!allow_beacon(false, true, 0, 0, 0x55u));
            CHECK(!allow_beacon(false, true, 1, 0, 0u));

            // 5. Raid & eco-disaster HUD line formatting with live counts.
            auto fmt_event_hud = [](int kind, const std::string& owner, uint16_t count) -> std::string {
                char hb[160];
                if (kind == 0) {
                    if (!owner.empty() && count > 0)
                        snprintf(hb, sizeof hb, "RAID DEFENSE (%s): %u raiders left", owner.c_str(), (unsigned)count);
                    else if (count > 0)
                        snprintf(hb, sizeof hb, "RAID DEFENSE: %u raiders left", (unsigned)count);
                    else
                        snprintf(hb, sizeof hb, "RAID DEFENSE IN PROGRESS");
                } else {
                    if (!owner.empty() && count > 0)
                        snprintf(hb, sizeof hb, "ECO-DISASTER (%s): %u infected left", owner.c_str(), (unsigned)count);
                    else if (count > 0)
                        snprintf(hb, sizeof hb, "ECO-DISASTER: %u infected left", (unsigned)count);
                    else
                        snprintf(hb, sizeof hb, "ECO-DISASTER IN PROGRESS");
                }
                return hb;
            };
            CHECK(fmt_event_hud(0, "", 4) == "RAID DEFENSE: 4 raiders left");
            CHECK(fmt_event_hud(0, "Alice", 2) == "RAID DEFENSE (Alice): 2 raiders left");
            CHECK(fmt_event_hud(1, "", 6) == "ECO-DISASTER: 6 infected left");
            CHECK(fmt_event_hud(1, "Bob", 3) == "ECO-DISASTER (Bob): 3 infected left");
            CHECK(fmt_event_hud(1, "", 0) == "ECO-DISASTER IN PROGRESS");
        }
    }

    // Bugs #9-#13, #15: Solo-save Space isolation, trade session-end, and squadron sync guards
    {
        printf("solo space isolation & session-end\n");
        // Outbound & inbound MSG_SPACE isolation matrix
        for (uint8_t k = 1; k <= 102; k++) {
            bool out_ok = spacelogic::space_msg_allowed_in_other_save(k, true);
            bool in_ok = spacelogic::space_msg_allowed_in_other_save(k, false);
            if ((k >= 1 && k <= 4) || (k >= 7 && k <= 9) || k == 10 || k == 11 || k == 14 || k == 20 || k == 21 ||
                k == 23 || (k >= 30 && k <= 49) || (k >= 60 && k <= 69) || k == 76 || (k >= 80 && k <= 84) ||
                k == 88 || (k >= 90 && k <= 102)) {
                CHECK(!out_ok && !in_ok);
            } else if (k == 5 || k == 22 || k == 70 || k == 72 || k == 74) {
                CHECK(!out_ok && in_ok);
            } else {
                CHECK(out_ok && in_ok);
            }
        }

        // space_map helper
        CHECK(spacelogic::spacemap_allows_roster_and_cities(true, false));
        CHECK(spacelogic::spacemap_allows_roster_and_cities(true, true));
        CHECK(spacelogic::spacemap_allows_roster_and_cities(false, false));
        CHECK(!spacelogic::spacemap_allows_roster_and_cities(false, true));

        // Bug #11: Together guest diplo & superweapon blocks lift in guest's solo Space save
        CHECK(spacelogic::guest_together_diplo_blocked(true, true, false, false));
        CHECK(!spacelogic::guest_together_diplo_blocked(true, true, false, false, true));
        CHECK(spacelogic::guest_together_superweapon_blocked(true, true, false, false,
                                                             spacelogic::kToolPlanetBuster, 0x1111u, 0x2222u));
        CHECK(!spacelogic::guest_together_superweapon_blocked(true, true, false, false,
                                                              spacelogic::kToolPlanetBuster, 0x1111u, 0x2222u, true));
        CHECK(!spacelogic::guest_together_superweapon_blocked(true, true, false, false,
                                                              spacelogic::kToolGravitationWave, 0x1111u, 0x2222u, true));

        // Bug #13: Session-end pending trade queue reconciliation
        CHECK(spacelogic::session_end_pending_action(true, 71, false, true, false) ==
              spacelogic::SessionEndPendingAction::SettleAck);
        CHECK(spacelogic::session_end_pending_action(false, 70, true, false, true) ==
              spacelogic::SessionEndPendingAction::ToolDeliver);
        CHECK(spacelogic::session_end_pending_action(false, 72, true, false, true) ==
              spacelogic::SessionEndPendingAction::SaleDemand);
        CHECK(spacelogic::session_end_pending_action(false, 70, false, false, true) ==
              spacelogic::SessionEndPendingAction::Drop);
        CHECK(spacelogic::session_end_pending_action(false, 70, true, true, true) ==
              spacelogic::SessionEndPendingAction::Drop);
        CHECK(spacelogic::session_end_pending_action(false, 72, true, false, false) ==
              spacelogic::SessionEndPendingAction::Drop);

        // Bug #13 post-teardown capture + out-of-Space Tier-3 ToolDeliver deferral
        // Pre-captured solo_guest / allowed=false (e.g., War/Neutral rival) drops even after globals reset:
        CHECK(spacelogic::session_end_pending_action(false, 70, true, /*pm.solo_guest=*/true, /*pm.allowed=*/true) ==
              spacelogic::SessionEndPendingAction::Drop);
        CHECK(spacelogic::session_end_pending_action(false, 70, true, /*pm.solo_guest=*/false, /*pm.allowed=*/false) ==
              spacelogic::SessionEndPendingAction::Drop);
        // Out of Space (in_space == false -> rank_denied_in_space not consulted yet): defer to Owed (check_rank=true)
        CHECK(spacelogic::classify_end_tool_deliver(true, false, false, false, false, true, true) ==
              spacelogic::EndToolDeliverAction::DeferOwed);
        // Back in Space: Rank 10 Together succeeds, Rank <5 or Rivals drops
        CHECK(spacelogic::classify_end_tool_deliver(true, false, false, true, true, true,
                                                  spacelogic::is_gift_denied_tool(spacelogic::kToolPlanetBuster, false, 10)) ==
              spacelogic::EndToolDeliverAction::ApplyNow);
        CHECK(spacelogic::classify_end_tool_deliver(true, false, false, true, true, true,
                                                  spacelogic::is_gift_denied_tool(spacelogic::kToolPlanetBuster, false, 2)) ==
              spacelogic::EndToolDeliverAction::Drop);
        CHECK(spacelogic::classify_end_tool_deliver(true, false, false, true, true, true,
                                                  spacelogic::is_gift_denied_tool(spacelogic::kToolPlanetBuster, true, 10)) ==
              spacelogic::EndToolDeliverAction::Drop);
        CHECK(spacelogic::classify_end_tool_deliver(false, false, false, false, false, true, false) ==
              spacelogic::EndToolDeliverAction::Drop);

        // Bug #9: Pre-Space K_STAR_SPECIES replay is never promoted or run while solo space_other is true
        CHECK(!spacelogic::should_promote_pre_space_star_species(0u, 1u, true, true));
        CHECK(spacelogic::should_promote_pre_space_star_species(0u, 1u, false, true));
        CHECK(!spacelogic::should_run_star_species_tick(false, true));
        CHECK(spacelogic::should_run_star_species_tick(false, false));
        CHECK(spacelogic::should_run_star_species_tick(true, true));

        // Bug #15: Squadron fleet sync & role transitions under space_other
        CHECK(squadron_logic::allow_space_fleet_sync(true, false));
        CHECK(squadron_logic::allow_space_fleet_sync(false, false));
        CHECK(!squadron_logic::allow_space_fleet_sync(false, true));
        CHECK(squadron_logic::effective_with_host(true, false));
        CHECK(!squadron_logic::effective_with_host(true, true));
        CHECK(!squadron_logic::effective_with_host(false, false));

        const squadron_logic::Place star_p{squadron_logic::kSpaceMode, 0x80000100u};
        const std::vector<squadron_logic::Lead> leads{{star_p, 2, 2, -1}};
        auto in_coop = squadron_logic::local_role(false, 1, star_p, false, true, true, leads);
        CHECK(in_coop.role == squadron_logic::FleetRole::Mirror && in_coop.leader == 2);
        auto tr_leave = squadron_logic::step_role(in_coop.role, in_coop.leader, star_p,
                                                  squadron_logic::FleetRole::None, squadron_logic::kNoLeader, star_p);
        CHECK(tr_leave.changed && tr_leave.drop_mirrors && tr_leave.reset_rx);

        // P0-16: Space ship respawn recovery (BUG-1618) selects direct ExitToSpace when cin == 0
        using spacelogic::RespawnRecoveryAction;
        CHECK(spacelogic::choose_respawn_recovery(true, false, 2, 0x12345678u, 0.0f, 1500.0f) ==
              RespawnRecoveryAction::PostRetryMsg);
        CHECK(spacelogic::choose_respawn_recovery(true, false, 2, 0u, 0.0f, 1500.0f) ==
              RespawnRecoveryAction::DirectExitToSpace);
        CHECK(spacelogic::choose_respawn_recovery(true, false, 0, 0u, 0.0f, 1500.0f) ==
              RespawnRecoveryAction::DirectExitToSpace);
        CHECK(spacelogic::choose_respawn_recovery(true, true, 0, 0u, 0.0f, 1500.0f) ==
              RespawnRecoveryAction::None); // disabled ship awaiting partner rescue
        CHECK(spacelogic::choose_respawn_recovery(true, false, 0, 0u, 500.0f, 1500.0f) ==
              RespawnRecoveryAction::None); // healthy ship
        CHECK(spacelogic::choose_respawn_recovery(false, false, 2, 0u, 0.0f, 1500.0f) ==
              RespawnRecoveryAction::None); // fix toggled off: only state==2 && cin!=0 retries
        CHECK(spacelogic::choose_respawn_recovery(false, false, 2, 0x1111u, 0.0f, 1500.0f) ==
              RespawnRecoveryAction::PostRetryMsg);

        // P0-18: Kept-hold prerequisite chain builder, cargo slot target, and Armada reward filtering
        {
            using namespace spacelogic;
            std::map<uint32_t, uint32_t> prereqs = {
                {kToolLaser2, kToolLaser1},
                {kToolLaser3, kToolLaser2},
                {kToolInterstellarUp1, kToolInterstellarDrive},
                {kToolInterstellarUp2, kToolInterstellarUp1},
                {kToolInterstellarUp3, kToolInterstellarUp2},
                {kToolInterstellarUp4, kToolInterstellarUp3},
                {kToolInterstellarUp5, kToolInterstellarUp4},
                {0xAAAA0001u, 0xAAAA0002u}, // cycle guard test
                {0xAAAA0002u, 0xAAAA0001u},
            };
            std::set<uint32_t> owned;
            auto has_t = [&](uint32_t h) { return owned.count(h) != 0; };
            auto get_p = [&](uint32_t h) {
                auto it = prereqs.find(h);
                return it == prereqs.end() ? 0u : it->second;
            };
            // Empty inventory restoring Tier-5 Interstellar Drive must build full base-to-target chain
            auto c5 = build_tool_prereq_chain(kToolInterstellarUp5, has_t, get_p);
            CHECK(c5.size() == 6);
            CHECK(c5[0] == kToolInterstellarDrive && c5[1] == kToolInterstellarUp1 && c5[2] == kToolInterstellarUp2 &&
                  c5[3] == kToolInterstellarUp3 && c5[4] == kToolInterstellarUp4 && c5[5] == kToolInterstellarUp5);
            // When intermediate tier is already owned, stop at owned tier
            owned.insert(kToolInterstellarUp3);
            auto c_part = build_tool_prereq_chain(kToolInterstellarUp5, has_t, get_p);
            CHECK(c_part.size() == 2 && c_part[0] == kToolInterstellarUp4 && c_part[1] == kToolInterstellarUp5);
            // Already owned target produces empty chain
            owned.insert(kToolInterstellarUp5);
            CHECK(build_tool_prereq_chain(kToolInterstellarUp5, has_t, get_p).empty());
            // Standalone tool (no prerequisite) produces single-element chain
            auto c_root = build_tool_prereq_chain(kToolScan, has_t, get_p);
            CHECK(c_root.size() == 1 && c_root[0] == kToolScan);
            // Cycle terminates cleanly without infinite loop
            auto c_cyc = build_tool_prereq_chain(0xAAAA0001u, has_t, get_p);
            CHECK(c_cyc.size() == 2);

            // Cargo slot reconciliation target after tool restoration (prevents +5/rejoin inflation)
            CHECK(restore_target_cargo_slots(20, 15, true) == 20);
            CHECK(restore_target_cargo_slots(15, 25, true) == 15);
            CHECK(restore_target_cargo_slots(15, 25, false) == 25); // still trims tool-inflated slots above 25
            CHECK(restore_target_cargo_slots(20, 15, false) == 20);
            CHECK(restore_target_cargo_slots(-1, 15, true) == -1);

            // Armada contract rewards: require owned immediate prerequisite and exclude already-upgraded tiers
            struct ArmadaTool { uint32_t hash; };
            constexpr ArmadaTool armada[] = {
                {kToolLaser2}, {kToolPulse2}, {kToolProton2},
                {kToolLaser3}, {kToolPulse3}, {kToolProton3},
            };
            std::set<uint32_t> inv_tools;
            std::set<uint32_t> upgraded_ids;
            auto owns_a = [&](uint32_t h) { return inv_tools.count(h) != 0; };
            auto upg_a = [&](uint32_t h) { return upgraded_ids.count(h) != 0; };

            // Owning no base weapons -> no Armada tool is eligible (AddToInventory would drop them)
            CHECK(contract_tool_plan(armada, kToolLaser2, 5, owns_a, upg_a).hash == 0u);
            // Owning Laser 1 only -> Laser 2 eligible at rank >= 2, Pulse 2 / Proton 2 / Laser 3 NOT eligible
            inv_tools = {kToolLaser1};
            CHECK(contract_tool_plan(armada, 0, 5, owns_a, upg_a).hash == kToolLaser2);
            CHECK(contract_tool_plan(armada, kToolPulse2, 5, owns_a, upg_a).hash == kToolLaser2);
            CHECK(contract_tool_plan(armada, kToolLaser3, 5, owns_a, upg_a).hash == kToolLaser2);
            // Owning Laser 2 (upgraded from Laser 1) without Pulse 1 or Proton 1 -> Laser 3 eligible at rank >= 4, NOT Pulse 2!
            inv_tools = {kToolLaser2};
            upgraded_ids = {kToolLaser1};
            CHECK(contract_tool_plan(armada, 0, 3, owns_a, upg_a).hash == 0u); // rank 3 too low for Laser 3 (min 4)
            CHECK(contract_tool_plan(armada, 0, 4, owns_a, upg_a).hash == kToolLaser3);
            CHECK(contract_tool_plan(armada, kToolPulse2, 5, owns_a, upg_a).hash == kToolLaser3);
            // Owning Laser 3 (without Pulse 1 / Proton 1): Laser 2 must NEVER be re-offered even if mUpgradedToolIds empty!
            inv_tools = {kToolLaser3};
            upgraded_ids.clear();
            CHECK(contract_tool_plan(armada, kToolLaser2, 5, owns_a, upg_a).hash == 0u);
            // Also excluded via mUpgradedToolIds even if higher tier isn't in inv_tools
            inv_tools = {kToolLaser1};
            upgraded_ids = {kToolLaser2};
            CHECK(contract_tool_plan(armada, kToolLaser2, 5, owns_a, upg_a).hash == 0u);
            // Owning Pulse 1 and Proton 2 (rank 5) -> proposed Proton 3 succeeds; without proposal picks Pulse 2
            inv_tools = {kToolPulse1, kToolProton2};
            upgraded_ids = {kToolProton1};
            CHECK(contract_tool_plan(armada, kToolProton3, 5, owns_a, upg_a).hash == kToolProton3);
            CHECK(contract_tool_plan(armada, 0, 5, owns_a, upg_a).hash == kToolPulse2);
            // Rank 4 too low for Proton 3 (min 5) -> falls back to Pulse 2
            CHECK(contract_tool_plan(armada, kToolProton3, 4, owns_a, upg_a).hash == kToolPulse2);
        }

        // P0-19: Colony op post-condition checks before broadcasting WC_COLONY_OP
        {
            using namespace spacelogic;
            // Repair Hall: succeeds only when pre_dmg_state == 2 -> post_alive && post_dmg_state != 2
            CHECK(colony_op_succeeded(kColonyOpRepairHall, true, 2, true, 0));
            CHECK(!colony_op_succeeded(kColonyOpRepairHall, true, 2, true, 2));  // insufficient Sporebucks
            CHECK(!colony_op_succeeded(kColonyOpRepairHall, true, 0, true, 0));  // wasn't damaged
            CHECK(!colony_op_succeeded(kColonyOpRepairHall, true, 2, false, 0)); // destroyed instead
            // Sell / Demolish / DestroyHall: succeed only when pre_alive && !post_alive
            CHECK(colony_op_succeeded(kColonyOpSell, true, -1, false, -1));
            CHECK(!colony_op_succeeded(kColonyOpSell, true, -1, true, -1)); // ruined building sell rejected natively
            CHECK(colony_op_succeeded(kColonyOpDestroyHall, true, -1, false, -1));
            CHECK(!colony_op_succeeded(kColonyOpDestroyHall, true, -1, true, -1));
            CHECK(colony_op_succeeded(kColonyOpDemolish, true, -1, false, -1));
            CHECK(!colony_op_succeeded(kColonyOpDemolish, false, -1, false, -1));
        }

        // P0-20: Deferred BuyStar transfer promotion (TryPurchaseOffer -> CommManager::OnShutdown0)
        {
            spacelogic::PendingStarPurchase p;
            constexpr uint32_t kStar = 0x00123456u, kOtherStar = 0x00654321u;
            constexpr uint32_t kMyPol = 0x80000001u, kNpcPol = 0x80000099u;
            // Nothing pending -> mode stays 0
            CHECK(p.promote_transfer_mode(0, kStar, 1, kMyPol, kMyPol) == 0);
            p.record(kStar, 1);
            // Wrong star, wrong epoch, or wrong new owner does NOT consume or promote
            CHECK(p.promote_transfer_mode(0, kOtherStar, 1, kMyPol, kMyPol) == 0);
            CHECK(p.promote_transfer_mode(0, kStar, 2, kMyPol, kMyPol) == 0);
            CHECK(p.promote_transfer_mode(0, kStar, 1, kNpcPol, kMyPol) == 0);
            // Non-zero mode (e.g. CaptureSystem mode=1) is untouched and does not consume
            CHECK(p.promote_transfer_mode(1, kStar, 1, kMyPol, kMyPol) == 1);
            // Matching deferred TransferStarOwnership (mode=0) promotes to mode=2 and clears
            CHECK(p.promote_transfer_mode(0, kStar, 1, kMyPol, kMyPol) == 2);
            // Second call no longer promotes (one-shot)
            CHECK(p.promote_transfer_mode(0, kStar, 1, kMyPol, kMyPol) == 0);
        }

        // P1-38: Preserve negative sentinel mWaterScore (cPlanetRecord +0xB8 < 0.0f) instead of clamping to 0.0f
        {
            float out[3] = {};
            const float untouched[3] = {0.5f, 0.4f, -1.0f};
            CHECK(spacelogic::sanitize_terra_rec(untouched, out));
            CHECK(out[0] == 0.5f && out[1] == 0.4f && out[2] == -1.0f);

            const float neg_clamp[3] = {-0.2f, 1.5f, -42.0f};
            CHECK(spacelogic::sanitize_terra_rec(neg_clamp, out));
            CHECK(out[0] == 0.0f && out[1] == 1.0f && out[2] == -1.0f);

            const float zero_water[3] = {0.2f, 0.3f, 0.0f};
            CHECK(spacelogic::sanitize_terra_rec(zero_water, out));
            CHECK(out[2] == 0.0f);

            const float over_water[3] = {0.2f, 0.3f, 2.5f};
            CHECK(spacelogic::sanitize_terra_rec(over_water, out));
            CHECK(out[2] == 1.0f);

            const float bad_nan[3] = {0.2f, 0.3f, std::numeric_limits<float>::quiet_NaN()};
            CHECK(!spacelogic::sanitize_terra_rec(bad_nan, out));
        }

        // P1-39: AbductTracker tracks beamed targets across ticks, preserves ground pos, and emits on collection
        {
            spacelogic::AbductTracker tr;
            const float ground_p[3] = {10.f, 20.f, 30.f};
            const float air_p[3] = {10.f, 45.f, 30.f};
            const float p2[3] = {-5.f, 12.f, 8.f};
            tr.note(0x1001u, 10u, 0x01000100u, 7u, spacelogic::kCreatureNoun, ground_p, 1.0);
            // Subsequent beam ticks while ascending must NOT overwrite initial ground position
            tr.note(0x1001u, 10u, 0x01000100u, 7u, spacelogic::kCreatureNoun, air_p, 1.5);
            tr.note(0x1002u, 11u, 0x01000100u, 7u, spacelogic::kPlanetaryArtifactNoun, p2, 1.2);
            CHECK(tr.entries.size() == 2);
            CHECK(tr.entries[0].pos[1] == 20.f);

            std::vector<spacelogic::AbductCandidate> emitted;
            // At t=2.0: both alive, target 1 still beamed, target 2 released
            tr.step(
                0x01000100u, 7u, 2.0, [](const auto&) { return true; },
                [](const auto& e) { return e.ptr == 0x1001u; },
                [&](const auto& e) { emitted.push_back(e); });
            CHECK(emitted.empty() && tr.entries.size() == 1 && tr.entries[0].ptr == 0x1001u);

            // At t=2.4: target 1 collected (removed) -> emits TFX_ABDUCT with original ground pos
            tr.step(
                0x01000100u, 7u, 2.4, [](const auto&) { return false; },
                [](const auto&) { return false; },
                [&](const auto& e) { emitted.push_back(e); });
            CHECK(emitted.size() == 1 && emitted[0].ptr == 0x1001u && emitted[0].pos[0] == 10.f &&
                  emitted[0].pos[1] == 20.f && emitted[0].pos[2] == 30.f && tr.entries.empty());

            // Planet switch drops pending entries without emitting
            tr.note(0x2001u, 20u, 0x01000100u, 7u, spacelogic::kCreatureNoun, ground_p, 5.0);
            tr.step(
                0x02000100u, 7u, 5.1, [](const auto&) { return false; },
                [](const auto&) { return false; },
                [&](const auto& e) { emitted.push_back(e); });
            CHECK(emitted.size() == 1 && tr.entries.empty());
        }

        // P1-40: Peace reset recontact folding and K_STATE W_RESET/W_RESET_RECONTACT wire roundtrip
        {
            CHECK(spacelogic::should_merge_peace_recontact(31, 5, 0x80001234u, 31, 5, 0x80001234u, 1));
            CHECK(!spacelogic::should_merge_peace_recontact(31, 5, 0x80001234u, 31, 5, 0x80001234u, 0));
            CHECK(!spacelogic::should_merge_peace_recontact(31, 3, 0x80001234u, 31, 5, 0x80001234u, 1));
            CHECK(!spacelogic::should_merge_peace_recontact(31, 5, 0x80009999u, 31, 5, 0x80001234u, 1));
            CHECK(!spacelogic::should_merge_peace_recontact(31, 5, 0u, 31, 5, 0u, 1));

            net::Writer w;
            wire::space_diplomacy::State{0x80001234u, 0, 6, "Grox"}.write(w);
            net::Reader r(w.data.data(), w.data.size());
            wire::space_diplomacy::State dec;
            CHECK(dec.read(r) && dec.npc == 0x80001234u && dec.what == 6 && dec.name == "Grox");
        }

        // P1-41: Pending adventure mission waits until locally installed, then accepts or drops without PickRandomAsset
        {
            using spacelogic::PendingAdvAction;
            CHECK(spacelogic::classify_pending_adv_mission(true, 0.0) == PendingAdvAction::Accept);
            CHECK(spacelogic::classify_pending_adv_mission(true, 25.0) == PendingAdvAction::Accept);
            CHECK(spacelogic::classify_pending_adv_mission(false, 0.0) == PendingAdvAction::Wait);
            CHECK(spacelogic::classify_pending_adv_mission(false, 19.9) == PendingAdvAction::Wait);
            CHECK(spacelogic::classify_pending_adv_mission(false, 20.0) == PendingAdvAction::DropMissing);
        }

        // P1-42: Monolith pos validation, mPlanetObjects deduplication, and backward-compatible wire framing
        {
            const float zero_p[3] = {0.f, 0.f, 0.f};
            const float ok_p[3] = {100.f, 50.f, 25.f};
            const float near_p[3] = {100.5f, 50.f, 25.f};
            const float far_p[3] = {-100.f, 50.f, 25.f};
            CHECK(!spacelogic::is_valid_monolith_pos(zero_p));
            CHECK(spacelogic::is_valid_monolith_pos(ok_p));

            // Synthetic cPlanetRecord::mPlanetObjects buffer (2 x 0x2C entries): one animal (0x04), one monolith (0x80)
            uint8_t objs[2 * 0x2C] = {};
            memcpy(objs + 0x04, ok_p, 12);
            objs[0x28] = 0x04u; // non-monolith flag
            CHECK(!spacelogic::has_monolith_planet_obj(objs, objs + 0x2C, ok_p));

            memcpy(objs + 0x2C + 0x04, ok_p, 12);
            objs[0x2C + 0x28] = 0x80u; // eToolObjectFlags(7) monolith bit 7
            CHECK(spacelogic::has_monolith_planet_obj(objs, objs + sizeof(objs), ok_p));
            CHECK(spacelogic::has_monolith_planet_obj(objs, objs + sizeof(objs), near_p));
            CHECK(!spacelogic::has_monolith_planet_obj(objs, objs + sizeof(objs), far_p));

            // Backward-compatible SW_MONOLITH framing: legacy 17-byte vs extended 29-byte with species_key
            net::Writer w_old;
            w_old.u8(4); w_old.u32(0x01000022u); w_old.f32(100.f); w_old.f32(50.f); w_old.f32(25.f);
            net::Reader r_old(w_old.data.data(), w_old.data.size());
            uint8_t op_o = r_old.u8();
            uint32_t pid_o = r_old.u32();
            float po[3] = {r_old.f32(), r_old.f32(), r_old.f32()};
            CHECK(r_old.ok() && op_o == 4 && pid_o == 0x01000022u && po[0] == 100.f && r_old.left() == 0);

            net::Writer w_new;
            w_new.u8(4); w_new.u32(0x01000022u); w_new.f32(100.f); w_new.f32(50.f); w_new.f32(25.f);
            w_new.u32(0x11223344u); w_new.u32(0x2B978C46u); w_new.u32(0x40626200u);
            net::Reader r_new(w_new.data.data(), w_new.data.size());
            (void)r_new.u8(); (void)r_new.u32(); (void)r_new.f32(); (void)r_new.f32(); (void)r_new.f32();
            CHECK(r_new.ok() && r_new.left() == 12);
            uint32_t sk[3] = {r_new.u32(), r_new.u32(), r_new.u32()};
            CHECK(r_new.ok() && sk[0] == 0x11223344u && sk[1] == 0x2B978C46u && sk[2] == 0x40626200u);
        }

        // P2-07: Teleport preflight blocks paused and same-star calls before SpaceTeleportTo
        {
            using spacelogic::TeleportPreflight;
            CHECK(spacelogic::check_teleport_preflight(true, false) == TeleportPreflight::Paused);
            CHECK(spacelogic::check_teleport_preflight(true, true) == TeleportPreflight::Paused);
            CHECK(spacelogic::check_teleport_preflight(false, true) == TeleportPreflight::SameStar);
            CHECK(spacelogic::check_teleport_preflight(false, false) == TeleportPreflight::Ok);
        }

        // Pass 2 (#302 #1 P0): PO_BUILDING health upper bound accommodates GetColonyObjectHealth (10000.0f)
        {
            CHECK(10000.0f <= spacelogic::kPoBuildingMaxHealth);
            CHECK(1000000.0f <= spacelogic::kPoBuildingMaxHealth);
            CHECK(!(1000001.0f <= spacelogic::kPoBuildingMaxHealth));
        }

        // Pass 2 (#311 #1 P0) + Pass 3 (SGA-04): SaveStrip mirror noun filter covers cCivilization +
        // companion city/wall/territory/ornament/citizen nouns while NEVER stripping cCommodityNode,
        // wild creatures, or planetary artifacts. 1-hop mpGameDataOwner resolves unset +0x30 only.
        {
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kCivilizationNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kCityNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kCityHallNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kHouseNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kFactoryNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kEntertainmentNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kBuildingNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kTurretNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kVehicleNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kUfoNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kCityWallsNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kCityTerritoryNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kOrnamentNoun));
            CHECK(spacelogic::is_mirror_save_strip_noun(spacelogic::kCitizenNoun));
            CHECK(!spacelogic::is_mirror_save_strip_noun(spacelogic::kCommodityNodeNoun));
            CHECK(!spacelogic::is_mirror_save_strip_noun(spacelogic::kCreatureNoun));
            CHECK(!spacelogic::is_mirror_save_strip_noun(spacelogic::kPlanetaryArtifactNoun));
            // Own pol wins when set; 0xFFFFFFFF falls back to 1-hop owner pol; unowned stays 0xFFFFFFFF.
            CHECK(spacelogic::resolve_mirror_strip_pol(0x80000010u, 0x80000099u) == 0x80000010u);
            CHECK(spacelogic::resolve_mirror_strip_pol(0xFFFFFFFFu, 0x80000099u) == 0x80000099u);
            CHECK(spacelogic::resolve_mirror_strip_pol(0xFFFFFFFFu, 0xFFFFFFFFu) == 0xFFFFFFFFu);
        }

        // Pass 2 (#278 #15, #278 #19): AbductTracker artifact metadata, has_artifact_entry, has_tool_object_entry
        {
            spacelogic::AbductTracker tr;
            const float p[3] = {12.f, 34.f, 56.f};
            const uint32_t akey[3] = {0xABCDEF01u, 0x00B1B104u, 0x30608F0Bu};
            tr.note(0x5000u, 99u, 0x01000222u, 4u, spacelogic::kPlanetaryArtifactNoun, p, 1.0, akey, 0x0042u);
            std::vector<spacelogic::AbductCandidate> out;
            tr.step(
                0x01000222u, 4u, 1.5, [](const auto&) { return false; },
                [](const auto&) { return false; }, [&](const auto& e) { out.push_back(e); });
            CHECK(out.size() == 1 && out[0].art_key[0] == 0xABCDEF01u && out[0].art_flag638 == 0x0042u);

            uint8_t pobj[2 * 0x2C] = {};
            uint32_t inst = 0x11223344u;
            uint16_t flg = 7u;
            memcpy(pobj + 0x00, &inst, 4);
            memcpy(pobj + 0x04, p, 12);
            memcpy(pobj + 0x10, &flg, 2);
            pobj[0x28] = 0x28u; // artifact bit 0x20 set
            CHECK(spacelogic::has_artifact_entry(pobj, pobj + 0x2C, inst, flg));
            CHECK(!spacelogic::has_artifact_entry(pobj, pobj + 0x2C, inst, 8u));
            CHECK(!spacelogic::has_tool_object_entry(pobj, pobj + 0x2C, inst, p, true));

            uint32_t bprop = 0x55667788u;
            memcpy(pobj + 0x2C + 0x00, &bprop, 4);
            memcpy(pobj + 0x2C + 0x04, p, 12);
            pobj[0x2C + 0x28] = 0x01u; // tool object bit 0x01 set
            const float near_p[3] = {12.5f, 34.f, 56.f};
            const float far_p[3] = {90.f, 34.f, 56.f};
            CHECK(spacelogic::has_tool_object_entry(pobj, pobj + sizeof(pobj), bprop, near_p, true));
            CHECK(!spacelogic::has_tool_object_entry(pobj, pobj + sizeof(pobj), bprop, far_p, true));
            CHECK(spacelogic::has_tool_object_entry(pobj, pobj + sizeof(pobj), bprop, far_p, false));
        }

        // Pass 2 (#278 #20): Space Stage .adventure DBPF chunk reassembler
        {
            spacelogic::AdvDbpfAsm assem;
            std::vector<uint8_t> payload(2050);
            for (size_t i = 0; i < payload.size(); i++)
                payload[i] = (uint8_t)((i * 37u + 13u) & 0xFFu);
            uint32_t h = spacelogic::AdvDbpfAsm::fnv1a(payload.data(), payload.size());
            std::vector<uint8_t> done;
            // Deliver chunks out of order (chunk 2, chunk 0, duplicate chunk 0, chunk 1)
            CHECK(!assem.add_chunk(0x1234u, 0x408A0000u, h, (uint32_t)payload.size(), 1800,
                                   payload.data() + 1800, 250, 1.0, done));
            CHECK(!assem.add_chunk(0x1234u, 0x408A0000u, h, (uint32_t)payload.size(), 0,
                                   payload.data(), 900, 1.1, done));
            CHECK(!assem.add_chunk(0x1234u, 0x408A0000u, h, (uint32_t)payload.size(), 0,
                                   payload.data(), 900, 1.2, done));
            CHECK(assem.add_chunk(0x1234u, 0x408A0000u, h, (uint32_t)payload.size(), 900,
                                  payload.data() + 900, 900, 1.3, done));
            CHECK(done == payload && assem.entries.empty());
            // Bad hash rejected
            CHECK(!assem.add_chunk(0x9999u, 0x408A0000u, h ^ 1u, 100, 0, payload.data(), 100, 2.0, done));
            CHECK(done.empty());
            // Pass 3 (PRB-01): Incremental buffering (no upfront total-size allocation DoS).
            CHECK(!assem.add_chunk(0x7777u, 0x408A0000u, 0x12345678u, (uint32_t)spacelogic::AdvDbpfAsm::kMaxBytes, 0,
                                   payload.data(), spacelogic::AdvDbpfAsm::kChunkBytes, 3.0, done));
            CHECK(assem.buffered_bytes() == spacelogic::AdvDbpfAsm::kChunkBytes);
            // Unaligned offset rejected
            CHECK(!assem.add_chunk(0x9999u, 0x408A0000u, h, 2000, 10, payload.data(), 900, 2.0, done));
        }

        // Pass 2 (#278 #21, #302 #12): Badge posse cap computation & MirrorProtectorDedup
        {
            CHECK(spacelogic::compute_max_posse_size(0, 0) == 0);
            CHECK(spacelogic::compute_max_posse_size(3, 1) == 4);
            CHECK(spacelogic::compute_max_posse_size(5, 2) == 5);
            CHECK(spacelogic::compute_max_posse_size(-1, -2) == 0);

            spacelogic::MirrorProtectorDedup dd;
            bool sup_loc = false, sup_bc = false;
            // Local victory on mirror planet then remote owner broadcast -> remote suppressed
            dd.on_local(10.0, true, 1, sup_loc, sup_bc);
            CHECK(!sup_loc && sup_bc);
            CHECK(dd.on_remote(11.0, true, 1) == 0);
            // Remote owner broadcast first then local victory on mirror planet -> local suppressed
            CHECK(dd.on_remote(20.0, true, 1) == 1);
            dd.on_local(21.0, true, 1, sup_loc, sup_bc);
            CHECK(sup_loc && sup_bc);
            // Off-mirror defense is never suppressed
            dd.on_local(30.0, false, 1, sup_loc, sup_bc);
            CHECK(!sup_loc && !sup_bc);
            CHECK(dd.on_remote(31.0, false, 1) == 1);
        }

        // Pass 2 (#278 #22, #278 #23): Trade route progress [0..100] & GD-47 comm action keys
        {
            CHECK(spacelogic::valid_trade_route_progress(0.0f));
            CHECK(spacelogic::valid_trade_route_progress(50.0f));
            CHECK(spacelogic::valid_trade_route_progress(100.0f));
            CHECK(!spacelogic::valid_trade_route_progress(-0.1f));
            CHECK(!spacelogic::valid_trade_route_progress(100.1f));
            CHECK(!spacelogic::valid_trade_route_progress(std::numeric_limits<float>::quiet_NaN()));
            CHECK(spacelogic::clamp_trade_route_progress(150.0f) == 100.0f);
            CHECK(spacelogic::clamp_trade_route_progress(-5.0f) == 0.0f);
            CHECK(spacelogic::clamp_trade_route_progress(42.5f) == 42.5f);

            CHECK(spacelogic::is_gd47_restricted_comm_action(0x4C113574u));
            CHECK(spacelogic::is_gd47_restricted_comm_action(0xD95019BDu));
            CHECK(spacelogic::is_gd47_restricted_comm_action(0x8A43C6D9u));
            CHECK(spacelogic::is_gd47_restricted_comm_action(0x2125A82Au)); // Pass 3 (SGA-17): Insult / Declare War
            CHECK(spacelogic::is_gd47_restricted_comm_action(0x1A771205u)); // Pass 3 (SGA-17): Refuse Tribute
            CHECK(!spacelogic::is_gd47_restricted_comm_action(0x39A2E1BCu));
            CHECK(spacelogic::is_gd47_restricted_diplo_event(0x05F62736u)); // Insult event
            CHECK(spacelogic::is_gd47_restricted_diplo_event(0x0594AFFFu)); // Refuse Tribute event
            CHECK(!spacelogic::is_gd47_restricted_diplo_event(0x0526E51Fu)); // Normal event allowed
        }

        // Pass 2 (#278 #26, #302 P2 #4): All 7 cSPRaidEvent mission IDs
        {
            const uint32_t raids[7] = {0xA4B0A2DFu, 0xC4956AA7u, 0xD646C543u, 0x77184BAEu,
                                       0x56AFE39Du, 0x25089345u, 0xBBAE6B99u};
            for (uint32_t id : raids)
                CHECK(spacelogic::is_raid_mission_id(id));
            CHECK(!spacelogic::is_raid_mission_id(0u));
            CHECK(!spacelogic::is_raid_mission_id(0x398ACA5Eu));
        }

        // Pass 2 (#302 #1): Interstellar Drive tiers 1-5 check for Galactic Core finale
        {
            for (uint32_t d : spacelogic::kInterstellarDriveTools) {
                CHECK(spacelogic::has_any_interstellar_drive([d](uint32_t q) { return q == d; }));
            }
            CHECK(!spacelogic::has_any_interstellar_drive([](uint32_t) { return false; }));
        }

        // Pass 2 (#302 #2, #302 #5): Terraforming diplomacy suppression event IDs
        {
            CHECK(spacelogic::is_terra_diplo_event(0x0526E531u));
            CHECK(spacelogic::is_terra_diplo_event(0x0526E535u));
            CHECK(!spacelogic::is_terra_diplo_event(0x0526E51Fu));
        }

        // Pass 2 (#302 #3): Cargo capacity check prevents 99-stack overflow clamping
        {
            CHECK(spacelogic::cargo_can_fit_exact(0, 1, 99));
            CHECK(!spacelogic::cargo_can_fit_exact(0, 0, 1));
            CHECK(!spacelogic::cargo_can_fit_exact(0, 5, 100));
            CHECK(spacelogic::cargo_can_fit_exact(90, 0, 9));
            CHECK(!spacelogic::cargo_can_fit_exact(90, 5, 10)); // AddItem clamps to 99 instead of spilling
            CHECK(!spacelogic::cargo_can_fit_exact(99, 5, 1));
            CHECK(!spacelogic::cargo_can_fit_exact(0, 5, 0));
        }

        // Pass 2 (#302 #6): Extended city blob v2 roundtrip (mSummary[14] + mOrnaments) & v1 compatibility
        {
            wire::space_map::City c;
            c.name = "Solaria";
            c.spice = 12.5f;
            c.size = 5;
            c.income = 300;
            c.wall = 0x11223344u;
            spaceallies::CityExtra ex;
            ex.summary = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
            std::array<uint8_t, spaceallies::kCityOrnamentBytes> orn{};
            for (size_t i = 0; i < orn.size(); i++)
                orn[i] = (uint8_t)(i + 1);
            ex.ornaments.push_back(orn);

            auto blob = spaceallies::put_cities_v2({c}, {ex}, true);
            CHECK(!blob.empty() && blob[0] == 2);
            std::vector<wire::space_map::City> out_c;
            std::vector<spaceallies::CityExtra> out_ex;
            bool is_v2 = false;
            CHECK(spaceallies::get_cities_v2(blob, out_c, out_ex, &is_v2));
            CHECK(is_v2 && out_c.size() == 1 && out_c[0] == c);
            CHECK(out_ex.size() == 1 && out_ex[0] == ex);

            // Pass 3 (SGA-32): When peer supports v2 (space >= 1.13), empty extras STILL emit v2
            // so receivers clear stale mSummary / mOrnaments.
            auto empty_v2 = spaceallies::put_cities_v2({c}, {{}}, true);
            CHECK(!empty_v2.empty() && empty_v2[0] == 2);
            CHECK(spaceallies::get_cities_v2(empty_v2, out_c, out_ex, &is_v2) && is_v2 && out_c.size() == 1 &&
                  out_ex.size() == 1 && !out_ex[0].has_data());

            // Pass 3 (PRB-02): When any connected peer is <= space 1.12, use_v2=false emits legacy v1
            // even when ornaments/mSummary are present, and downgrade_cities_to_v1 strips v2 cleanly.
            auto legacy_v1 = spaceallies::put_cities_v2({c}, {ex}, false);
            CHECK(!legacy_v1.empty() && legacy_v1[0] == 1);
            CHECK(spaceallies::get_cities_v2(legacy_v1, out_c, out_ex, &is_v2) && !is_v2 && out_c.size() == 1 &&
                  out_ex.empty());
            auto downgraded = spaceallies::downgrade_cities_to_v1(blob);
            CHECK(!downgraded.empty() && downgraded[0] == 1);
            CHECK(wire::space_map::get_cities(downgraded, out_c) && out_c.size() == 1 && out_c[0] == c);
            CHECK(spaceallies::kCitiesV2SpaceMinor == 13);

            // Truncated v2 blob refused
            auto bad = blob;
            bad.pop_back();
            CHECK(!spaceallies::get_cities_v2(bad, out_c, out_ex));
        }

        // Pass 2 (#302 #7): WC_DAMAGE accepts cToolObject & cVehicle at +0x508 while rejecting cGameDataUFO
        {
            CHECK(spacelogic::is_valid_world_combat_target(spacelogic::kToolObjectNoun, 0x508u));
            CHECK(spacelogic::is_valid_world_combat_target(spacelogic::kVehicleNoun, 0x508u));
            CHECK(!spacelogic::is_valid_world_combat_target(spacelogic::kUfoNoun, 0x508u));
            CHECK(!spacelogic::is_valid_world_combat_target(spacelogic::kCityNoun, 0x508u));
        }

        // Pass 2 (#302 #11, #302 #14, #302 P2 #3): Missionista award, Terraform 101 partner check, Flight101 eco exclusion
        {
            CHECK(spacelogic::should_award_missionista_badge(false, 0x12345678u));
            CHECK(!spacelogic::should_award_missionista_badge(true, 0x12345678u));
            CHECK(!spacelogic::should_award_missionista_badge(false, 0u));
            CHECK(!spacelogic::should_award_missionista_badge(false, spacelogic::kTutorialSyncMagic | 1u));

            CHECK(spacelogic::terraform_mission_partner_eligible(true, true, true, false, 3, 3u,
                                                                 spacelogic::kTerraform101MissionId, true));
            CHECK(!spacelogic::terraform_mission_partner_eligible(true, true, true, true, 3, 3u,
                                                                  spacelogic::kTerraform101MissionId, true));
            CHECK(!spacelogic::terraform_mission_partner_eligible(true, true, true, false, 3, 2u,
                                                                  spacelogic::kTerraform101MissionId, true));
            CHECK(!spacelogic::terraform_mission_partner_eligible(true, true, true, false, 3, 3u, 0x1234u, true));

            CHECK(!spacelogic::is_eco_disaster_mission_allowed(0x02F99994u, 0x389683F8u, 0x509CC23Fu));
            CHECK(spacelogic::is_eco_disaster_mission_allowed(0x02F99994u, 0x389683F8u, 0x11223344u));
            CHECK(spacelogic::is_eco_disaster_mission_allowed(0x0437444Bu, 0u, 0x11223344u));
        }

        // Pass 2 (#303 #9, #278 P2 #3, #278 P2 #5, #311 #5, #320 #3b): Transit UI gate, posse attacker, sanctuary erase, FX keys
        {
            CHECK(!spacelogic::space_transit_ui_blocked(false, false, false));
            CHECK(spacelogic::space_transit_ui_blocked(true, false, false));
            CHECK(spacelogic::space_transit_ui_blocked(false, true, false));
            CHECK(spacelogic::space_transit_ui_blocked(false, false, true));

            CHECK(spacelogic::is_own_empire_or_posse_attacker(false, 0x80000001u, 0x80000001u, true, 6));
            CHECK(spacelogic::is_own_empire_or_posse_attacker(false, 0x80000099u, 0x80000001u, true, 3));
            CHECK(!spacelogic::is_own_empire_or_posse_attacker(false, 0x80000099u, 0x80000001u, true, 6));
            CHECK(!spacelogic::is_own_empire_or_posse_attacker(true, 0x80000001u, 0x80000001u, true, 3));

            // Pass 3 (SGA-10): find_sanctuary_species_obj compares full 12-byte ResourceKey at +0x1C/+0x20/+0x24.
            uint8_t sbuf[3 * 0x2C] = {};
            const uint32_t sp1[3] = {0xAAAABBBBu, 0x2B978C46u, 0x40626200u};
            const uint32_t sp2[3] = {0xCCCCDDDDu, 0x2B978C46u, 0x40626200u};
            const uint32_t sp2_wrong_grp[3] = {0xCCCCDDDDu, 0x2B978C46u, 0x40636200u};
            const uint32_t zero_key[3] = {0u, 0u, 0u};
            memcpy(sbuf + 0x1C, sp1, 12);
            sbuf[0x28] = 0x04u; // non-sanctuary bit
            memcpy(sbuf + 0x2C + 0x00, &sp2[0], 4); // stale +0x00 object type must NOT match
            sbuf[0x2C + 0x28] = 0x40u;
            memcpy(sbuf + 2 * 0x2C + 0x1C, sp2, 12);
            sbuf[2 * 0x2C + 0x28] = 0x40u; // Wildlife Sanctuary species bit + key at +0x1C
            CHECK(spacelogic::find_sanctuary_species_obj(sbuf, sbuf + sizeof(sbuf), sp1) == -1);
            CHECK(spacelogic::find_sanctuary_species_obj(sbuf, sbuf + sizeof(sbuf), sp2) == 2 * 0x2C);
            CHECK(spacelogic::find_sanctuary_species_obj(sbuf, sbuf + sizeof(sbuf), sp2_wrong_grp) == -1);
            CHECK(spacelogic::find_sanctuary_species_obj(sbuf, sbuf + sizeof(sbuf), zero_key) == -1);

            CHECK(squadron_logic::fx_tool_refill_ammo(5) == 5);
            CHECK(squadron_logic::fx_tool_refill_ammo(0) == 10);
            uint64_t fk = squadron_logic::make_fx_tool_key(3, 0x12345678u);
            CHECK(squadron_logic::fx_tool_belongs_to(fk, 3));
            CHECK(!squadron_logic::fx_tool_belongs_to(fk, 2));
        }

        // Pass 3 (SGA-03, SGA-06, SGA-08, SGA-26, SGA-27, SGA-29, SGA-31): Core Space & Squadron helpers
        {
            // SGA-03: Conquered rival mirror star skips restore_star/restore_planet
            CHECK(spaceallies::should_skip_mirror_restore_for_owner(false, 0x80000001u, 0xFFFFFFFFu, 0x80000001u));
            CHECK(!spaceallies::should_skip_mirror_restore_for_owner(false, 0x80000099u, 0xFFFFFFFFu, 0x80000001u));
            CHECK(!spaceallies::should_skip_mirror_restore_for_owner(true, 0x80000001u, 0x80000001u, 0x80000001u));

            // SGA-06: PO_BUILDING off-planet health defaults to 10000.0f when <= 0 or non-finite
            CHECK(spacelogic::sanitize_tool_object_health(0.0f) == 10000.0f);
            CHECK(spacelogic::sanitize_tool_object_health(-50.0f) == 10000.0f);
            CHECK(spacelogic::sanitize_tool_object_health(std::numeric_limits<float>::quiet_NaN()) == 10000.0f);
            CHECK(spacelogic::sanitize_tool_object_health(5000.0f) == 5000.0f);
            CHECK(spacelogic::sanitize_tool_object_health(5000000.0f) == spacelogic::kPoBuildingMaxHealth);

            // SGA-08: Local type == 3 allied posse UFOs are friendly even with ally empire mPoliticalID
            CHECK(squadron_logic::is_friendly_ufo(true, 0x80000099u, 0x80000001u, true));
            CHECK(!squadron_logic::is_friendly_ufo(true, 0x80000099u, 0x80000001u, false));
            CHECK(squadron_logic::is_friendly_ufo(true, 0x80000001u, 0x80000001u, false));
            CHECK(!squadron_logic::is_friendly_ufo(false, 0x80000001u, 0x80000001u, true));

            // SGA-26: Mind Erase broadcasts only on real bubble count delta and caps receiver pushes
            CHECK(!spacelogic::should_broadcast_mind_erase(true, 3, 3));
            CHECK(spacelogic::should_broadcast_mind_erase(true, 3, 4));
            CHECK(!spacelogic::should_broadcast_mind_erase(false, 3, 4));
            CHECK(spacelogic::allow_mind_erase_bubble_push(0));
            CHECK(spacelogic::allow_mind_erase_bubble_push(spacelogic::kMaxCityMindEraseBubbles - 1));
            CHECK(!spacelogic::allow_mind_erase_bubble_push(spacelogic::kMaxCityMindEraseBubbles));

            // SGA-27: Off-planet K_TERRA_REC only clears species vectors at new_t == 0
            CHECK(spacelogic::should_clear_offplanet_species_on_terra(1, 0, false));
            CHECK(spacelogic::should_clear_offplanet_species_on_terra(3, 0, false));
            CHECK(!spacelogic::should_clear_offplanet_species_on_terra(3, 2, false));
            CHECK(!spacelogic::should_clear_offplanet_species_on_terra(2, 1, false));
            CHECK(!spacelogic::should_clear_offplanet_species_on_terra(1, 0, true));

            // SGA-29: Trade K_INV settle wait hoisted outside rec_key check (+ 5s Rivals home-star wait)
            CHECK(spacelogic::should_wait_trade_inv_settle(true, 0.5, false, false));
            CHECK(!spacelogic::should_wait_trade_inv_settle(true, 2.1, false, false));
            CHECK(spacelogic::should_wait_trade_inv_settle(true, 3.5, true, false));
            CHECK(!spacelogic::should_wait_trade_inv_settle(true, 3.5, true, true));
            CHECK(!spacelogic::should_wait_trade_inv_settle(true, 5.1, true, false));
            CHECK(!spacelogic::should_wait_trade_inv_settle(false, 0.5, true, false));

            // SGA-31: 3rd/4th players can join S_ACTIVE contracts while zero progress occurred
            CHECK(spacelogic::contract_accept_allowed(1, 1, 2, false));  // S_OFFERED always allowed
            CHECK(spacelogic::contract_accept_allowed(2, 1, 2, true));   // S_ACTIVE with 0 progress allowed
            CHECK(!spacelogic::contract_accept_allowed(2, 1, 2, false)); // S_ACTIVE locked once progress starts
            CHECK(!spacelogic::contract_accept_allowed(3, 1, 2, true));  // S_DONE/S_FAILED never allowed
        }

        // Rejoin disk read guard (BUG-2113), multi-part city store packing (BUG-2114), and >200 kept batching (BUG-2116)
        {
            CHECK(rejoin::disk_put_may_write(rejoin::DiskRead::Ok));
            CHECK(rejoin::disk_put_may_write(rejoin::DiskRead::Missing));
            CHECK(rejoin::disk_put_may_write(rejoin::DiskRead::Corrupt));
            CHECK(!rejoin::disk_put_may_write(rejoin::DiskRead::Unreadable));

            // 160 planets (3 cities x 8 buildings -> ~1630 bytes each) fit in 1 record ("space.cities");
            // 161..249 planets overflow cleanly into "space.cities.1" without dropping any planet!
            CHECK(spacelogic::city_record_name(0) == "space.cities");
            CHECK(spacelogic::city_record_name(1) == "space.cities.1");
            std::vector<uint32_t> planets;
            std::map<uint32_t, std::vector<uint8_t>> cities;
            for (uint32_t i = 1; i <= 249; i++) {
                planets.push_back(0x01000000u + i);
                cities[0x01000000u + i].assign(1630, (uint8_t)(i & 0xFFu));
            }
            auto parts160 = spacelogic::pack_city_records(std::vector<uint32_t>(planets.begin(), planets.begin() + 160),
                                                          cities, 256u * 1024u);
            CHECK(parts160.size() == 1 && parts160[0].size() <= 256u * 1024u);
            auto parts249 = spacelogic::pack_city_records(planets, cities, 256u * 1024u);
            CHECK(parts249.size() == 2 && parts249[0].size() <= 256u * 1024u && parts249[1].size() <= 256u * 1024u);
            std::map<uint32_t, std::vector<uint8_t>> decoded;
            for (const auto& rec : parts249)
                spacelogic::unpack_city_record(rec, 60000u, decoded);
            CHECK(decoded.size() == 249u && decoded[0x01000001u].size() == 1630u && decoded[0x01000000u + 249u][0] == 249u);

            // Multi-batch kept colony restore for 199, 200, 201, and 249 colonies
            auto b0 = spacelogic::kept_batch_slice(planets, 0);
            auto b1 = spacelogic::kept_batch_slice(planets, 200);
            auto b2 = spacelogic::kept_batch_slice(planets, 400);
            CHECK(b0.size() == 200u && b1.size() == 49u && b2.empty());
            CHECK(b0.front() == 0x01000001u && b0.back() == 0x01000000u + 200u);
            CHECK(b1.front() == 0x01000000u + 201u && b1.back() == 0x01000000u + 249u);

            std::set<uint32_t> restored(b0.begin(), b0.end());
            CHECK(!spacelogic::kept_batch_has_unrestored(b0, restored)); // duplicate retry of batch 0 short-circuits
            CHECK(spacelogic::kept_batch_has_unrestored(b1, restored));  // batch 1 (201..249) must NOT short-circuit
            restored.insert(b1.begin(), b1.end());
            CHECK(!spacelogic::kept_batch_has_unrestored(b1, restored));
        }

        // BUG-2128 (C1) & E4: Reconcile first Space spice pickup after reload + batch city indexing & wire equivalence
        {
            using namespace spaceplanets_logic;
            auto make_col = [](uint32_t id, float* a, float* b, float* c) {
                ColonyView cv;
                cv.id = id;
                cv.count = 3;
                cv.cities[0] = a;
                cv.cities[1] = b;
                cv.cities[2] = c;
                return cv;
            };
            auto build_idx = [](const std::vector<ColonyView>& raw) {
                ColonyBatchIndex idx;
                auto copy = raw;
                idx.build_from(copy);
                return idx;
            };
            auto apply_host_taken = [](std::vector<ColonyView>& host_cols, const TakenMsg& t,
                                       bool delta_fix = true) {
                for (auto& c : host_cols) {
                    if (c.id != t.id || c.count != t.count)
                        continue;
                    (void)spacelogic::apply_spice_taken_cities(c.cities, c.count, t.left, t.count, t.has_delta,
                                                               t.has_delta ? t.delta : nullptr,
                                                               t.has_delta ? t.count : 0u, delta_fix, kEps);
                }
            };
            struct EmittedPart {
                uint8_t target = 0;
                uint32_t pol = 0;
                std::vector<ColonyValues> items;
            };
            auto emit_collect = [](std::vector<EmittedPart>& dst) {
                return [&dst](uint8_t target, uint32_t pol, const ColonyValues* items, size_t n) {
                    EmittedPart p;
                    p.target = target;
                    p.pol = pol;
                    if (items && n)
                        p.items.assign(items, items + n);
                    dst.push_back(std::move(p));
                };
            };
            auto deliver_batch = [&](GuestSpiceState& gs, uint32_t pol, uint32_t wep,
                                     const std::vector<EmittedPart>& parts, const std::vector<ColonyView>& gcols,
                                     double now, bool fix_on, std::vector<TakenMsg>& taken_out) {
                for (const auto& part : parts) {
                    if (part.pol != pol)
                        continue;
                    gs.stage_part(pol, wep, part.items.empty() ? nullptr : part.items.data(), part.items.size());
                }
                auto idx = build_idx(gcols);
                gs.flush_staged(pol, wep, idx, now, true, fix_on, taken_out);
                idx.clear();
            };

            // 1. Baseline FAIL vs C1 PASS: reload after 1s, 3 cities, 12 in first, collect 10 before first update
            auto run_reload_case = [&](bool changed_neighbor, bool fix_on, bool delay_host_baseline,
                                       float& guest_final, float& host_final, size_t& epoch2_parts, size_t& taken_sent) {
                HostSpiceState hs;
                GuestSpiceState gs;
                float h_city[3] = {12.f, 3.f, 3.f};
                float g_city[3] = {12.f, 3.f, 3.f};
                std::vector<ColonyView> hcols = {make_col(1u, &h_city[0], &h_city[1], &h_city[2])};
                std::vector<ColonyView> gcols = {make_col(1u, &g_city[0], &g_city[1], &g_city[2])};
                std::vector<uint8_t> guests = {1u};
                std::vector<EmittedPart> sent_parts;
                std::vector<TakenMsg> pickups;

                // Epoch 1 sync at t = 0
                hs.tick(0.0, 1u, 1u, hcols, guests, fix_on, emit_collect(sent_parts));
                gs.fresh(1u, false, true);
                deliver_batch(gs, 1u, 1u, sent_parts, gcols, 0.0, fix_on, pickups);
                sent_parts.clear();
                CHECK(gs.gc.size() == 1u && gs.gc[1u].synced);

                // Reload into Epoch 2 at t = 1.0 s
                gs.fresh(2u, false, true);
                CHECK(gs.gc.empty());
                if (changed_neighbor) {
                    h_city[1] = 4.f;
                    g_city[1] = 4.f;
                }
                if (delay_host_baseline) {
                    auto idx = build_idx(gcols);
                    gs.check_index(1u, idx, 1.0, true, fix_on, pickups);
                    g_city[0] -= 10.f;
                    gs.check_index(1u, idx, 1.1, true, fix_on, pickups);
                }
                hs.tick(1.0, 2u, 1u, hcols, guests, fix_on, emit_collect(sent_parts));
                epoch2_parts = sent_parts.size();
                if (!delay_host_baseline) {
                    deliver_batch(gs, 1u, 2u, sent_parts, gcols, 1.0, fix_on, pickups);
                    g_city[0] -= 10.f;
                } else {
                    deliver_batch(gs, 1u, 2u, sent_parts, gcols, 1.2, fix_on, pickups);
                }
                sent_parts.clear();
                taken_sent = pickups.size();
                for (const auto& t : pickups) {
                    apply_host_taken(hcols, t);
                    hs.last_send = -100.0;
                    hs.dirty = true;
                }
                pickups.clear();

                // Simulate 9 seconds (540 frames) so periodic 10s host sync also runs
                for (int f = 1; f <= 540; f++) {
                    double t = 1.2 + f / 60.0;
                    if (t - gs.last_check >= kCheckEvery) {
                        gs.last_check = t;
                        auto idx = build_idx(gcols);
                        gs.check_index(1u, idx, t, true, fix_on, pickups);
                    }
                    for (const auto& tk : pickups) {
                        taken_sent++;
                        apply_host_taken(hcols, tk);
                        hs.last_send = -100.0;
                        hs.dirty = true;
                    }
                    pickups.clear();
                    hs.tick(t, 2u, 1u, hcols, guests, fix_on, emit_collect(sent_parts));
                    if (!sent_parts.empty()) {
                        deliver_batch(gs, 1u, 2u, sent_parts, gcols, t, fix_on, pickups);
                        sent_parts.clear();
                    }
                }
                guest_final = g_city[0];
                host_final = h_city[0];
            };

            float gf = 0.f, hf = 0.f;
            size_t e2 = 0, sent = 0;
            // Pre-fix baseline FAIL proof (fix_on=false): unchanged world reverts to 12, changed neighbor gets 2
            run_reload_case(false, false, false, gf, hf, e2, sent);
            CHECK(e2 == 0u && sent == 0u && std::fabs(gf - 12.f) < 0.01f && std::fabs(hf - 12.f) < 0.01f);
            run_reload_case(true, false, false, gf, hf, e2, sent);
            CHECK(e2 == 1u && sent == 1u && std::fabs(gf - 2.f) < 0.01f && std::fabs(hf - 2.f) < 0.01f);

            // C1 fix PASS: unchanged world, changed neighbor, AND delayed host baseline all converge to 2 once!
            run_reload_case(false, true, false, gf, hf, e2, sent);
            CHECK(e2 == 1u && sent == 1u && std::fabs(gf - 2.f) < 0.01f && std::fabs(hf - 2.f) < 0.01f);
            run_reload_case(true, true, false, gf, hf, e2, sent);
            CHECK(e2 == 1u && sent == 1u && std::fabs(gf - 2.f) < 0.01f && std::fabs(hf - 2.f) < 0.01f);
            run_reload_case(false, true, true, gf, hf, e2, sent);
            CHECK(e2 == 1u && sent == 1u && std::fabs(gf - 2.f) < 0.01f && std::fabs(hf - 2.f) < 0.01f);

            // 2. Joining / reloading guest on unchanged Host epoch gets complete unicast baseline
            {
                HostSpiceState hs;
                float h_city[3] = {12.f, 3.f, 3.f};
                std::vector<ColonyView> hcols = {make_col(1u, &h_city[0], &h_city[1], &h_city[2])};
                std::vector<EmittedPart> out;
                hs.tick(0.0, 1u, 1u, hcols, {1u}, true, emit_collect(out));
                CHECK(out.size() == 1u && out[0].target == 0u);
                out.clear();
                hs.tick(0.5, 1u, 1u, hcols, {1u}, true, emit_collect(out));
                CHECK(out.empty());
                hs.tick(1.0, 1u, 1u, hcols, {1u, 2u}, true, emit_collect(out));
                CHECK(out.size() == 1u && out[0].target == 2u);
                out.clear();
                hs.tick(1.2, 1u, 1u, hcols, {2u}, true, emit_collect(out));
                CHECK(out.empty());
                hs.tick(1.4, 1u, 1u, hcols, {1u, 2u}, true, emit_collect(out));
                CHECK(out.size() == 1u && out[0].target == 1u);
            }

            // 3. Already-reflected pickup, repeated parts, out-of-order multipart, missing baseline, reconnect, second pickup
            {
                GuestSpiceState gs;
                float c1[3] = {12.f, 3.f, 3.f};
                float c2[3] = {5.f, 5.f, 5.f};
                std::vector<ColonyView> gcols = {
                    make_col(1u, &c1[0], &c1[1], &c1[2]),
                    make_col(60u, &c2[0], &c2[1], &c2[2]),
                };
                auto make_cv = [](uint32_t id, float a, float b, float c) {
                    ColonyValues cv;
                    cv.id = id;
                    cv.count = 3;
                    cv.vals[0] = a; cv.vals[1] = b; cv.vals[2] = c;
                    return cv;
                };
                std::vector<TakenMsg> taken;

                // Already-reflected pickup: guest observes 12->2, host baseline already says 2 -> 0 K_SPICE_TAKEN!
                gs.fresh(3u, false, true);
                auto idx = build_idx(gcols);
                gs.check_index(1u, idx, 1.0, true, true, taken);
                c1[0] = 2.f;
                gs.check_index(1u, idx, 1.1, true, true, taken);
                CHECK(taken.empty());
                ColonyValues cv_ref = make_cv(1u, 2.f, 3.f, 3.f);
                gs.stage_part(1u, 3u, &cv_ref, 1);
                gs.flush_staged(1u, 3u, idx, 1.2, true, true, taken);
                CHECK(taken.empty() && std::fabs(c1[0] - 2.f) < 0.01f && gs.gc[1u].synced);

                // Out-of-order multipart + repeated parts in SAME batch + second pickup:
                c1[0] = 12.f; c2[0] = 5.f;
                gs.fresh(4u, false, true);
                gs.check_index(1u, idx, 2.0, true, true, taken);
                c1[0] = 2.f;
                gs.check_index(1u, idx, 2.1, true, true, taken);
                ColonyValues cv_p2 = make_cv(60u, 7.f, 5.f, 5.f);
                gs.stage_part(1u, 4u, &cv_p2, 1);
                gs.flush_staged(1u, 4u, idx, 2.2, true, true, taken);
                CHECK(taken.empty() && std::fabs(c2[0] - 7.f) < 0.01f && !gs.gc[1u].synced &&
                      std::fabs(gs.gc[1u].pre_taken[0] - 10.f) < 0.01f);
                // Stage part 1 AND a duplicate stale part 1 in the SAME batch -> reconciles once, no double-charge!
                ColonyValues cv_p1 = make_cv(1u, 12.f, 3.f, 3.f);
                gs.stage_part(1u, 4u, &cv_p1, 1);
                gs.stage_part(1u, 4u, &cv_p1, 1);
                gs.flush_staged(1u, 4u, idx, 2.3, true, true, taken);
                CHECK(taken.size() == 1u && taken[0].id == 1u && std::fabs(taken[0].delta[0] - 10.f) < 0.01f &&
                      std::fabs(c1[0] - 2.f) < 0.01f && gs.gc[1u].synced);
                taken.clear();
                // Second pickup after reconciliation (2 -> 0)
                c1[0] = 0.f;
                gs.check_index(1u, idx, 3.0, true, true, taken);
                CHECK(taken.size() == 1u && taken[0].id == 1u && std::fabs(taken[0].delta[0] - 2.f) < 0.01f);
                taken.clear();

                // Missing baseline (host away): guest keeps 2 locally; when baseline arrives at t=20s, reconciles cleanly!
                c1[0] = 12.f;
                gs.fresh(5u, false, true);
                gs.check_index(1u, idx, 4.0, true, true, taken);
                c1[0] = 2.f;
                gs.check_index(1u, idx, 4.5, true, true, taken);
                CHECK(taken.empty() && std::fabs(c1[0] - 2.f) < 0.01f);
                gs.stage_part(1u, 5u, &cv_p1, 1);
                gs.flush_staged(1u, 5u, idx, 20.0, true, true, taken);
                CHECK(taken.size() == 1u && std::fabs(taken[0].delta[0] - 10.f) < 0.01f &&
                      std::fabs(c1[0] - 2.f) < 0.01f);
                taken.clear();

                // Reconnect without double-charging & staged batch invalidation on world change
                gs.stage_part(1u, 5u, &cv_p1, 1);
                gs.fresh(6u, false, true);
                CHECK(gs.staged.empty());
                gs.reset();
                gs.fresh(5u, false, true);
                gs.check_index(1u, idx, 25.0, true, true, taken);
                gs.stage_part(1u, 5u, &cv_ref, 1);
                gs.flush_staged(1u, 5u, idx, 25.1, true, true, taken);
                CHECK(taken.empty() && std::fabs(c1[0] - 2.f) < 0.01f);
            }

            // 4. BUG-1039 preservation: Rivals -> Allies never subtracts prior-world cached 3.0 against new 0.5!
            {
                GuestSpiceState gs;
                float c1[3] = {3.f, 3.f, 3.f};
                std::vector<ColonyView> gcols = {make_col(1u, &c1[0], &c1[1], &c1[2])};
                auto idx = build_idx(gcols);
                std::vector<TakenMsg> taken;
                gs.fresh(1u, false, true);
                ColonyValues cv3{1u, 3, {3.f, 3.f, 3.f}};
                gs.stage_part(1u, 1u, &cv3, 1);
                gs.flush_staged(1u, 1u, idx, 0.0, true, true, taken);
                gs.fresh(1u, true, true);
                CHECK(gs.gc.empty());
                c1[0] = c1[1] = c1[2] = 0.5f;
                gs.fresh(1u, false, true);
                gs.check_index(1u, idx, 5.0, true, true, taken);
                CHECK(taken.empty());
                ColonyValues cv45{1u, 3, {4.5f, 4.5f, 4.5f}};
                gs.stage_part(1u, 1u, &cv45, 1);
                gs.flush_staged(1u, 1u, idx, 5.5, true, true, taken);
                CHECK(taken.empty() && std::fabs(c1[0] - 4.5f) < 0.01f && std::fabs(c1[1] - 4.5f) < 0.01f);
            }

            // 5. E4 wire-ordering & multi-colony batch convergence check across 0, 1, 200, 250, 1000 colonies
            for (size_t n : std::vector<size_t>{0, 1, 200, 250, 1000}) {
                std::vector<std::array<float, 3>> hs_vals(n, {3.f, 3.f, 3.f});
                std::vector<std::array<float, 3>> gs_vals(n, {1.f, 1.f, 1.f});
                std::vector<ColonyView> hcols, gcols;
                // Insert host colonies in reverse ID order to prove ascending PlanetID wire order is preserved
                for (size_t i = n; i > 0; i--)
                    hcols.push_back(make_col((uint32_t)i, &hs_vals[i - 1][0], &hs_vals[i - 1][1], &hs_vals[i - 1][2]));
                for (size_t i = 0; i < n; i++)
                    gcols.push_back(make_col((uint32_t)(i + 1), &gs_vals[i][0], &gs_vals[i][1], &gs_vals[i][2]));
                HostSpiceState hs;
                GuestSpiceState gs;
                std::vector<EmittedPart> parts;
                hs.tick(0.0, 1u, 7u, hcols, {1u}, true, emit_collect(parts));
                size_t expect_parts = n == 0 ? 1u : (n + kMaxColonies - 1) / kMaxColonies;
                CHECK(parts.size() == expect_parts);
                uint32_t prev_id = 0;
                for (const auto& p : parts) {
                    for (const auto& cv : p.items) {
                        CHECK(cv.id > prev_id);
                        prev_id = cv.id;
                    }
                }
                gs.fresh(1u, false, true);
                std::vector<TakenMsg> taken;
                deliver_batch(gs, 7u, 1u, parts, gcols, 1.0, true, taken);
                CHECK(taken.empty());
                for (size_t i = 0; i < n; i++)
                    CHECK(std::fabs(gs_vals[i][0] - 3.f) < 0.01f && std::fabs(gs_vals[i][2] - 3.f) < 0.01f);
            }

            // 6. E4 wire-byte equivalence: flat ColonyValues serialization matches wire::space_planets::Spice byte-for-byte
            {
                std::vector<ColonyValues> items(2);
                items[0].id = 0x01000010u; items[0].count = 3; items[0].vals[0] = 12.f; items[0].vals[1] = 3.5f; items[0].vals[2] = 0.f;
                items[1].id = 0x01000020u; items[1].count = 1; items[1].vals[0] = 7.25f;
                net::Writer w_flat;
                w_flat.u32(0x80000001u);
                w_flat.u8((uint8_t)items.size());
                for (const auto& cv : items) {
                    w_flat.u32(cv.id);
                    w_flat.u8(cv.count);
                    for (uint8_t i = 0; i < cv.count; i++)
                        w_flat.f32(cv.vals[i]);
                }
                wire::space_planets::Spice ref;
                ref.pol = 0x80000001u;
                ref.colonies.push_back({0x01000010u, {12.f, 3.5f, 0.f}});
                ref.colonies.push_back({0x01000020u, {7.25f}});
                net::Writer w_ref;
                ref.write(w_ref);
                CHECK(w_flat.data == w_ref.data);

                wire::space_planets::Spice decoded;
                net::Reader r(w_flat.data.data(), w_flat.data.size());
                CHECK(decoded.read(r) && decoded.pol == ref.pol && decoded.colonies == ref.colonies);
            }

            // 6. BUG-2141: Partial pickup in city 0 of a multi-city colony emits deltas [3, 0].
            // While in flight, receiver produces +0.125 in city 1 -> host and observer guest must both
            // end at [1.0, 1.125] (zero delta must NOT fall through to legacy absolute overwrite),
            // while genuine untagged legacy reports retain absolute-value behavior.
            {
                auto run_partial_pickup = [&](bool tagged, float growth_b, float collect_b, bool observer_peer,
                                              float expect_a, float expect_b) {
                    float guest_buf[2] = {4.0f, 1.0f};
                    float recv_buf[2] = {4.0f, 1.0f};
                    ColonyView gv;
                    gv.id = 101u;
                    gv.count = 2;
                    gv.cities[0] = &guest_buf[0];
                    gv.cities[1] = &guest_buf[1];
                    ColonyView rv = gv;
                    rv.cities[0] = &recv_buf[0];
                    rv.cities[1] = &recv_buf[1];

                    GuestSpiceState sender;
                    sender.fresh(1u, false, true);
                    ColonyValues sync;
                    sync.id = 101u;
                    sync.count = 2;
                    sync.vals[0] = 4.0f;
                    sync.vals[1] = 1.0f;
                    std::vector<TakenMsg> tx;
                    sender.stage_part(12u, 1u, &sync, 1u);
                    auto gidx = build_idx({gv});
                    sender.flush_staged(12u, 1u, gidx, 0.0, tagged, true, tx);
                    CHECK(tx.empty());

                    // Observer guest starts synchronized at [4, 1] as well.
                    GuestSpiceState observer;
                    if (observer_peer) {
                        observer.fresh(1u, false, true);
                        std::vector<TakenMsg> obs_tx;
                        observer.stage_part(12u, 1u, &sync, 1u);
                        auto oidx = build_idx({rv});
                        observer.flush_staged(12u, 1u, oidx, 0.0, tagged, true, obs_tx);
                        CHECK(obs_tx.empty());
                    }

                    // Sender collects 3 from city 0 (and `collect_b` from city 1).
                    guest_buf[0] -= 3.0f;
                    guest_buf[1] -= collect_b;
                    sender.check_index(12u, gidx, 0.6, tagged, true, tx);
                    CHECK(tx.size() == 1u);
                    CHECK(tx[0].has_delta == tagged);
                    if (tagged)
                        CHECK(std::fabs(tx[0].delta[0] - 3.0f) < 1e-5f &&
                              std::fabs(tx[0].delta[1] - collect_b) < 1e-5f);

                    // Encode onto wire (matching emit_taken_msgs) and decode (matching read_taken).
                    net::Writer w;
                    w.u32(tx[0].pol);
                    w.u32(tx[0].id);
                    w.u8(tx[0].count);
                    for (uint8_t i = 0; i < tx[0].count; i++)
                        w.f32(tx[0].left[i]);
                    if (tagged && tx[0].has_delta) {
                        w.u8(spacelogic::kSpiceDeltaTag);
                        for (uint8_t i = 0; i < tx[0].count; i++)
                            w.f32(tx[0].delta[i]);
                    }
                    net::Reader rd(w.data.data(), w.data.size());
                    wire::space_planets::SpiceTaken wire_msg;
                    CHECK(wire_msg.read(rd));
                    bool dec_has_delta = false;
                    std::vector<float> dec_delta;
                    CHECK(spacelogic::read_spice_taken_delta_tail(rd, wire_msg.left.size(), dec_has_delta, dec_delta));
                    CHECK(rd.left() == 0 && dec_has_delta == tagged);

                    // Receiver produces fresh spice in city 1 while K_SPICE_TAKEN is in flight.
                    recv_buf[1] += growth_b;
                    if (observer_peer) {
                        std::vector<TakenMsg> obs_tx;
                        auto oidx = build_idx({rv});
                        observer.check_index(12u, oidx, 0.7, tagged, true, obs_tx);
                        CHECK(obs_tx.empty());
                    }

                    (void)spacelogic::apply_spice_taken_cities(
                        rv.cities, rv.count, wire_msg.left.data(), wire_msg.left.size(), dec_has_delta,
                        dec_delta.empty() ? nullptr : dec_delta.data(), dec_delta.size(), true, kEps);
                    if (observer_peer) {
                        observer.note_remote_taken(rv.id, rv);
                        std::vector<TakenMsg> obs_after;
                        auto oidx = build_idx({rv});
                        observer.check_index(12u, oidx, 1.5, tagged, true, obs_after);
                        CHECK(obs_after.empty()); // observer must not echo remote deduction as its own pickup
                    }
                    CHECK(std::fabs(recv_buf[0] - expect_a) < 1e-5f);
                    CHECK(std::fabs(recv_buf[1] - expect_b) < 1e-5f);
                };

                // Control: no fresh production in city 1 -> [1, 1]
                run_partial_pickup(true, 0.0f, 0.0f, false, 1.0f, 1.0f);
                // Regression (host): take 3 in city 0, +0.125 in city 1 -> MUST be [1.0, 1.125]
                run_partial_pickup(true, 0.125f, 0.0f, false, 1.0f, 1.125f);
                // Regression (second guest observer): take 3 in city 0, +0.125 in city 1 -> MUST be [1.0, 1.125]
                run_partial_pickup(true, 0.125f, 0.0f, true, 1.0f, 1.125f);
                // Control: collecting 1 from city 1 as well with +0.125 leaves 0.125
                run_partial_pickup(true, 0.125f, 1.0f, false, 1.0f, 0.125f);
                run_partial_pickup(true, 0.125f, 1.0f, true, 1.0f, 0.125f);
                // Control: untagged legacy report preserves absolute fallback -> [1.0, 1.0]
                run_partial_pickup(false, 0.125f, 0.0f, false, 1.0f, 1.0f);

                // 3-city partial pickup + delta_fix switch off + malformed 0xD1 tail rejection
                {
                    float c3[3] = {5.0f, 2.25f, 1.5f};
                    float* ptrs[3] = {&c3[0], &c3[1], &c3[2]};
                    const float left[3] = {2.0f, 2.0f, 1.0f};
                    const float delta[3] = {3.0f, 0.0f, 0.0f};
                    float took = spacelogic::apply_spice_taken_cities(ptrs, 3, left, 3, true, delta, 3, true, kEps);
                    CHECK(std::fabs(took - 3.0f) < 1e-5f);
                    CHECK(std::fabs(c3[0] - 2.0f) < 1e-5f && std::fabs(c3[1] - 2.25f) < 1e-5f &&
                          std::fabs(c3[2] - 1.5f) < 1e-5f);

                    // With delta_fix disabled, message uses legacy absolute fallback once for all cities
                    float c3_leg[3] = {5.0f, 2.25f, 1.5f};
                    float* ptrs_leg[3] = {&c3_leg[0], &c3_leg[1], &c3_leg[2]};
                    (void)spacelogic::apply_spice_taken_cities(ptrs_leg, 3, left, 3, true, delta, 3, false, kEps);
                    CHECK(std::fabs(c3_leg[0] - 2.0f) < 1e-5f && std::fabs(c3_leg[1] - 2.0f) < 1e-5f &&
                          std::fabs(c3_leg[2] - 1.0f) < 1e-5f);

                    // Truncated 0xD1 tail rejected instead of falling back to stale absolute values
                    net::Writer w_trunc;
                    w_trunc.u8(spacelogic::kSpiceDeltaTag);
                    w_trunc.f32(3.0f); // missing 2nd float
                    net::Reader r_trunc(w_trunc.data.data(), w_trunc.data.size());
                    bool hd = false;
                    std::vector<float> dd;
                    CHECK(!spacelogic::read_spice_taken_delta_tail(r_trunc, 2u, hd, dd) && !hd);

                    // Negative / NaN delta in 0xD1 tail rejected instead of falling back to stale absolute values
                    net::Writer w_neg;
                    w_neg.u8(spacelogic::kSpiceDeltaTag);
                    w_neg.f32(3.0f);
                    w_neg.f32(-0.5f);
                    net::Reader r_neg(w_neg.data.data(), w_neg.data.size());
                    CHECK(!spacelogic::read_spice_taken_delta_tail(r_neg, 2u, hd, dd) && !hd);

                    // Unknown future extension tag preserves legacy prefix without error
                    net::Writer w_unk;
                    w_unk.u8(0xD2);
                    w_unk.u32(0);
                    net::Reader r_unk(w_unk.data.data(), w_unk.data.size());
                    CHECK(spacelogic::read_spice_taken_delta_tail(r_unk, 2u, hd, dd) && !hd);
                }
            }
        }

        // Pass 4 (SGA-01, SGA-02, SGA-06, SGA-07, SGA-11): Space mirror SaveGame/colonize & delegated Armada rules
        {
            using namespace spacerivals;

            // SGA-01: Force reapply of landed mirror planet after SaveGame even if dropped from m.wanted while landed
            CHECK(should_force_reapply_landed_mirror(true, 0x01000010u, false, true));
            CHECK(!should_force_reapply_landed_mirror(false, 0x01000010u, false, true)); // not SaveGame reapply
            CHECK(!should_force_reapply_landed_mirror(true, 0u, false, true));          // no landed planet recorded
            CHECK(!should_force_reapply_landed_mirror(true, 0x01000010u, true, true));  // already in want
            CHECK(!should_force_reapply_landed_mirror(true, 0x01000010u, false, false));// not in m.planets

            // SGA-02: Refuse to unapply mirror m in colonize() while landed on ANY planet belonging to m
            CHECK(should_wait_colonize_mirror_unapply(0, 0x01000001u, true));  // landed on planet A of mirror m
            CHECK(!should_wait_colonize_mirror_unapply(0, 0x01000001u, false));// landed on unrelated planet
            CHECK(!should_wait_colonize_mirror_unapply(1, 0x01000001u, true)); // in solar system, not landed
            CHECK(!should_wait_colonize_mirror_unapply(2, 0x01000001u, true)); // in galaxy view
            CHECK(!should_wait_colonize_mirror_unapply(0, 0u, true));          // no active planet record

            // SGA-06: Strip live my_pol() colony nouns (NEVER player kUfoNoun) when saving landed on own_star mirror
            constexpr uint32_t kMyPol = 0x80000001u;
            constexpr uint32_t kMirPol = 0x80000099u;
            // Normal save (not on own_star mirror): my_pol() nouns kept, mirror_pol() nouns stripped
            CHECK(!should_strip_mirror_noun_pol(spacelogic::kCityNoun, kMyPol, kMyPol, false, false, spacelogic::kUfoNoun));
            CHECK(!should_strip_mirror_noun_pol(spacelogic::kUfoNoun, kMyPol, kMyPol, false, false, spacelogic::kUfoNoun));
            CHECK(should_strip_mirror_noun_pol(spacelogic::kCityNoun, kMirPol, kMyPol, true, false, spacelogic::kUfoNoun));
            CHECK(should_strip_mirror_noun_pol(spacelogic::kUfoNoun, kMirPol, kMyPol, true, false, spacelogic::kUfoNoun));
            // Own-star mirror save: my_pol() colony nouns ARE stripped, player kUfoNoun is NEVER stripped
            CHECK(should_strip_mirror_noun_pol(spacelogic::kCivilizationNoun, kMyPol, kMyPol, false, true, spacelogic::kUfoNoun));
            CHECK(should_strip_mirror_noun_pol(spacelogic::kCityNoun, kMyPol, kMyPol, false, true, spacelogic::kUfoNoun));
            CHECK(should_strip_mirror_noun_pol(spacelogic::kBuildingNoun, kMyPol, kMyPol, false, true, spacelogic::kUfoNoun));
            CHECK(should_strip_mirror_noun_pol(spacelogic::kTurretNoun, kMyPol, kMyPol, false, true, spacelogic::kUfoNoun));
            CHECK(should_strip_mirror_noun_pol(spacelogic::kCitizenNoun, kMyPol, kMyPol, false, true, spacelogic::kUfoNoun));
            CHECK(!should_strip_mirror_noun_pol(spacelogic::kUfoNoun, kMyPol, kMyPol, false, true, spacelogic::kUfoNoun));
            // Unowned / sentinel pol never stripped even during own_star mirror save
            CHECK(!should_strip_mirror_noun_pol(spacelogic::kOrnamentNoun, 0u, kMyPol, false, true, spacelogic::kUfoNoun));
            CHECK(!should_strip_mirror_noun_pol(spacelogic::kOrnamentNoun, 0xFFFFFFFFu, kMyPol, false, true, spacelogic::kUfoNoun));

            // SGA-11: Keep delegated Guest Armada raid alive on mirrored Host colony & never treat SetState(7) as a win
            CHECK(should_keep_helper_raid_for_armada(0x01000055u, 0x01000055u, true));
            CHECK(!should_keep_helper_raid_for_armada(0x01000055u, 0x01000055u, false));
            CHECK(!should_keep_helper_raid_for_armada(0x01000055u, 0x01000066u, true));
            CHECK(!should_keep_helper_raid_for_armada(0u, 0u, true));

            // SetState(7) (aborted) ALWAYS returns 3 (cancel/retry), even when ships were seen & alive is empty!
            CHECK(classify_guest_armada_outcome(7, true, true, 25.0, 40.0) == 3u);
            CHECK(classify_guest_armada_outcome(7, false, true, 0.0, 2.0) == 3u);
            CHECK(classify_guest_armada_outcome(5, true, true, 1.0, 10.0) == 1u);
            CHECK(classify_guest_armada_outcome(6, true, true, 1.0, 10.0) == 2u);
            CHECK(classify_guest_armada_outcome(0, false, true, 31.0, 31.0) == 3u);
            CHECK(classify_guest_armada_outcome(0, true, true, 21.0, 25.0) == 1u);
            CHECK(classify_guest_armada_outcome(0, true, false, 0.0, 15.0) == 0u);
            CHECK(classify_guest_armada_outcome(0, false, true, 0.0, 10.0) == 0u);
        }

        // BUG-2127 (B1): Full Space colonies + city layouts slot-switch & BUG-2111 persistence check
        {
            struct ColonyDiskBackend {
                const char* feature = "space.colonies";
                uint16_t ver = 1;
                uint32_t serial = 0;
                uint32_t read = 0, skipped = 0, written = 0;
                std::string world;
                uint32_t epoch = 0;
                std::vector<uint8_t> encode(const std::vector<uint32_t>& v) const
                {
                    pstore::Out o;
                    for (uint32_t p : v)
                        o.u32(p);
                    return o.d;
                }
                bool decode(const std::vector<uint8_t>& d, std::vector<uint32_t>& v) const
                {
                    if (d.size() % 4 || d.size() > 4 * 2000)
                        return false;
                    pstore::In in(d);
                    v.clear();
                    while (in.ok && in.p < d.size())
                        v.push_back(in.u32());
                    return in.end();
                }
            };

            const std::string gkey = "s:0123456789abcdef";
            const std::string slot_a = "game3/example.spo";
            const std::string slot_b = "game4/example.spo";

            auto make_layout = [](const char* city_name) {
                wire::space_map::City c;
                c.name = city_name;
                c.max_size = 12;
                c.size = 6;
                return spaceallies::put_cities_v2({c}, {}, true);
            };
            const auto blob_a = make_layout("AlphaTown");
            const auto blob_b = make_layout("BetaTown");

            auto seed_world = [&](std::map<std::string, std::string>& disk, const std::string& slot, uint32_t planet,
                                  const std::vector<uint8_t>& blob) {
                pstore::Store s;
                s.reset(slot);
                pstore::Out o;
                o.u32(planet);
                s.put(gkey, "Guest", "space.colonies", 1, o.d, 100);
                auto parts = spacelogic::pack_city_records({planet}, {{planet, blob}}, pstore::kMaxRecordBytes);
                CHECK(parts.size() == 1u);
                s.put(gkey, "Guest", spacelogic::city_record_name(0), 1, parts[0], 100);
                disk[slot] = s.text();
            };

            auto decode_slot = [&](const std::map<std::string, std::string>& disk, const std::string& slot,
                                   uint32_t& out_planet, std::string& out_city_name) {
                out_planet = 0;
                out_city_name.clear();
                auto it = disk.find(slot);
                if (it == disk.end())
                    return false;
                pstore::Store s;
                if (s.parse(it->second, slot) != pstore::Parsed::Ok)
                    return false;
                const pstore::Record* rc = s.get(gkey, "space.colonies");
                if (!rc || rc->data.size() != 4)
                    return false;
                pstore::In in(rc->data);
                out_planet = in.u32();
                std::map<uint32_t, std::vector<uint8_t>> cities;
                for (size_t pi = 0; pi < spacelogic::kCityStoreMaxParts; pi++)
                    if (const pstore::Record* cr = s.get(gkey, spacelogic::city_record_name(pi)); cr && cr->ver == 1)
                        spacelogic::unpack_city_record(cr->data, wire::space_map::kBlobMax, cities);
                auto cit = cities.find(out_planet);
                if (cit == cities.end())
                    return false;
                std::vector<wire::space_map::City> parsed_cities;
                std::vector<spaceallies::CityExtra> extras;
                if (!spaceallies::get_cities_v2(cit->second, parsed_cities, extras) || parsed_cities.empty())
                    return false;
                out_city_name = parsed_cities[0].name;
                return true;
            };

            std::map<std::string, std::string> disk;
            seed_world(disk, slot_a, 111u, blob_a);
            seed_world(disk, slot_b, 222u, blob_b);

            world_id::Tracker tracker;
            pstore::StoreHost sh;
            spacekept::KeptStore<std::vector<uint32_t>> ks;
            ColonyDiskBackend db;
            std::map<std::string, std::map<uint32_t, std::vector<uint8_t>>> cities_mem;
            uint32_t cities_serial = 0;
            std::string cities_world;
            int anchors[3]{};

            auto sync_step = [&](int anchor_idx, const std::string& slot, double now) {
                tracker.step({stage_epoch::kSpace, 1u, 1u, &anchors[anchor_idx]});
                sh.tick(slot, "example.spo", false, false, now, true,
                        [&](const std::string& w, std::string& txt) {
                            auto it = disk.find(w);
                            if (it == disk.end())
                                return pstore::Got::Missing;
                            txt = it->second;
                            return pstore::Got::Text;
                        },
                        [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, pstore::Parsed) {},
                        [](const std::string&, bool, pstore::Parsed) {});
                uint32_t ep = tracker.cur.serial;
                bool emptied = ks.world(ep);
                auto out = spacekept::disk_sync_from(db, ks, sh.open ? &sh.cur : nullptr, sh.serial, emptied, true, ep);
                if (emptied || out == spacekept::SyncOutcome::SwitchedSlot) {
                    cities_mem.clear();
                    cities_serial = 0;
                    cities_world.clear();
                }
                if (sh.open && db.serial && db.serial == sh.serial && !db.world.empty() &&
                    (cities_serial != db.serial || cities_world != db.world)) {
                    cities_serial = db.serial;
                    cities_world = db.world;
                    for (size_t pi = 0; pi < spacelogic::kCityStoreMaxParts; pi++) {
                        std::string feat = spacelogic::city_record_name(pi);
                        for (auto& k : sh.cur.keys_with(feat))
                            if (const pstore::Record* r = sh.cur.get(k, feat); r && r->ver == 1)
                                spacelogic::unpack_city_record(r->data, wire::space_map::kBlobMax, cities_mem[k]);
                    }
                }
            };
            auto save_step = [&](const std::string& slot, double now) {
                sh.after_save(
                    slot, "example.spo", false, false, now, true,
                    [&](const std::string& w, std::string& txt) {
                        auto it = disk.find(w);
                        if (it == disk.end())
                            return pstore::Got::Missing;
                        txt = it->second;
                        return pstore::Got::Text;
                    },
                    [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, pstore::Parsed) {},
                    [](const std::string&, bool, pstore::Parsed) {}, [&]() {},
                    [&]() {
                        if (!spacekept::disk_save_to(db, ks, sh.cur, sh.open ? &sh.cur : nullptr, sh.serial, 500, true))
                            return;
                        if (cities_serial != sh.serial || cities_world != sh.cur.world)
                            return;
                        for (auto& [k, e] : ks.entries()) {
                            if (!e.have)
                                continue;
                            auto parts = spacelogic::pack_city_records(e.value, cities_mem[k], pstore::kMaxRecordBytes);
                            for (size_t pi = 0; pi < parts.size(); pi++)
                                sh.cur.put_checked(k, e.name, spacelogic::city_record_name(pi), 1, parts[pi], 500, true);
                            for (size_t pi = parts.size(); pi < spacelogic::kCityStoreMaxParts; pi++)
                                sh.cur.erase(k, spacelogic::city_record_name(pi));
                        }
                    },
                    [&]() {
                        std::string enc;
                        if (sh.prepare_write(false, true, 500, enc) == pstore::StoreHost::WritePrep::Ready)
                            disk[sh.cur.world] = enc;
                        return true;
                    });
            };

            // Open slot A, switch to slot B at 0.2 s, save twice -> both IDs AND layouts remain intact!
            sync_step(0, slot_a, 10.0);
            CHECK(ks.find(gkey)->value == std::vector<uint32_t>{111u} && cities_mem[gkey].count(111u));
            sync_step(1, slot_b, 10.2);
            CHECK(ks.find(gkey)->value == std::vector<uint32_t>{222u} && cities_mem[gkey].count(222u) &&
                  !cities_mem[gkey].count(111u));
            save_step(slot_b, 12.5);
            save_step(slot_b, 13.0);

            // BUG-2111 reload of slot B with unchanged open serial (new anchor 2, same slot_b), save twice
            uint32_t ser_b = sh.serial;
            sync_step(2, slot_b, 13.2);
            CHECK(sh.serial == ser_b && ks.find(gkey)->value == std::vector<uint32_t>{222u} &&
                  cities_mem[gkey].count(222u));
            save_step(slot_b, 14.0);
            save_step(slot_b, 14.5);

            uint32_t pa = 0, pb = 0;
            std::string ca, cb;
            CHECK(decode_slot(disk, slot_a, pa, ca) && pa == 111u && ca == "AlphaTown");
            CHECK(decode_slot(disk, slot_b, pb, cb) && pb == 222u && cb == "BetaTown");
        }

        // BUG-2123 (B2): Full-roster layout cache (199/200/201/249/250), staging + reconciliation,
        // 200 -> 1 replacement, reordered/duplicate/missing parts, restoring guard, multi-player,
        // explicit >16 parts & 256 KiB / 8 MiB atomic staging refusal + recovery.
        {
            const std::string k1 = "s:0000000000000001";
            const std::string k2 = "s:0000000000000002";
            auto make_planet_blob = [](uint32_t planet) {
                wire::space_map::City c;
                c.name = "City_" + std::to_string(planet);
                c.max_size = 12;
                c.size = 8;
                c.buildings.assign(8, std::vector<uint8_t>(wire::space_map::kBuildingBytes, (uint8_t)(planet & 0xFFu)));
                return spaceallies::put_cities_v2({c, c, c}, {}, true);
            };
            auto encode_colonies = [](const std::vector<uint32_t>& v) {
                pstore::Out o;
                for (uint32_t p : v)
                    o.u32(p);
                return o.d;
            };
            auto decode_cities_from_store = [](const pstore::Store& s, const std::string& key) {
                std::map<uint32_t, std::vector<uint8_t>> out;
                for (size_t pi = 0; pi < spacelogic::kCityStoreMaxParts; pi++)
                    if (const pstore::Record* r = s.get(key, spacelogic::city_record_name(pi)); r && r->ver == 1)
                        spacelogic::unpack_city_record(r->data, wire::space_map::kBlobMax, out);
                return out;
            };
            auto first_city_name = [](const std::vector<uint8_t>& blob) -> std::string {
                std::vector<wire::space_map::City> cs;
                std::vector<spaceallies::CityExtra> ex;
                if (!spaceallies::get_cities_v2(blob, cs, ex) || cs.empty())
                    return "";
                return cs[0].name;
            };

            // 1. 199, 200, 201, 249, 250 distinct colonies admitted through ColonyLayoutCache + atomic commit
            for (int n : {199, 200, 201, 249, 250}) {
                spacekept::KeptStore<std::vector<uint32_t>> ks;
                spacelogic::ColonyLayoutCache cache;
                pstore::Store s;
                s.reset("game3/colonies.spo");
                std::vector<uint32_t> planets;
                for (int i = 1; i <= n; i++) {
                    uint32_t pid = 1000u + (uint32_t)i;
                    planets.push_back(pid);
                    // Arrive BEFORE roster (exercises bounded staging -> reconcile promotion)
                    CHECK(cache.admit(k1, pid, make_planet_blob(pid), false, nullptr, wire::space_map::kBlobMax));
                }
                ks.put(k1, planets);
                cache.reconcile_roster(k1, planets);
                CHECK(cache.active_for(k1) && cache.active_for(k1)->size() == (size_t)n);
                CHECK(cache.staged_for(k1) && cache.staged_for(k1)->empty());

                auto res = spacelogic::stage_commit_space_colonies(s, ks, cache, encode_colonies, 100,
                                                                   pstore::kMaxRecordBytes);
                CHECK(res.ok());
                pstore::Store reloaded;
                CHECK(reloaded.parse(s.text(), s.world) == pstore::Parsed::Ok);
                CHECK(reloaded.get(k1, "space.colonies")->data.size() / 4 == (size_t)n);
                auto cities = decode_cities_from_store(reloaded, k1);
                CHECK(cities.size() == (size_t)n);
                CHECK(first_city_name(cities[1001u]) == "City_1001");
                CHECK(first_city_name(cities[1000u + (uint32_t)n]) == "City_" + std::to_string(1000 + n));
            }

            // 2. Replace full 200-entry (and 250-entry!) roster with 1 new planet in the same epoch -> 1 matching layout!
            for (int old_n : {200, 250}) {
                spacekept::KeptStore<std::vector<uint32_t>> ks;
                spacelogic::ColonyLayoutCache cache;
                pstore::Store s;
                s.reset("game3/replace.spo");
                std::vector<uint32_t> old_planets;
                for (int i = 1; i <= old_n; i++) {
                    uint32_t pid = 1000u + (uint32_t)i;
                    old_planets.push_back(pid);
                    CHECK(cache.admit(k1, pid, make_planet_blob(pid), false, nullptr, wire::space_map::kBlobMax));
                }
                ks.put(k1, old_planets);
                cache.reconcile_roster(k1, old_planets);
                CHECK(spacelogic::stage_commit_space_colonies(s, ks, cache, encode_colonies, 100,
                                                              pstore::kMaxRecordBytes)
                          .ok());

                // New planet 5001 layout arrives while active cache still holds old_n planets!
                const uint32_t new_pid = 5001u;
                CHECK(cache.admit(k1, new_pid, make_planet_blob(new_pid), false, &ks.find(k1)->value,
                                  wire::space_map::kBlobMax));
                // Before complete roster arrives: old planets remain active, 5001 is in bounded staging
                CHECK(cache.active_for(k1)->size() == (size_t)old_n && cache.staged_for(k1)->count(new_pid) == 1u);

                // Complete replacement roster {5001} arrives -> prunes all old_n and promotes 5001!
                ks.put(k1, {new_pid});
                cache.reconcile_roster(k1, {new_pid});
                CHECK(cache.active_for(k1)->size() == 1u && cache.active_for(k1)->count(new_pid) == 1u);
                CHECK(cache.staged_for(k1)->empty());

                CHECK(spacelogic::stage_commit_space_colonies(s, ks, cache, encode_colonies, 110,
                                                              pstore::kMaxRecordBytes)
                          .ok());
                pstore::Store reloaded;
                CHECK(reloaded.parse(s.text(), s.world) == pstore::Parsed::Ok);
                CHECK(reloaded.get(k1, "space.colonies")->data.size() / 4 == 1u);
                auto cities = decode_cities_from_store(reloaded, k1);
                CHECK(cities.size() == 1u && cities.count(new_pid) == 1u &&
                      first_city_name(cities[new_pid]) == "City_5001");
                // Stale overflow part "space.cities.1" was also erased!
                CHECK(reloaded.get(k1, spacelogic::city_record_name(1)) == nullptr);
            }

            // 3. Reordered/duplicate layouts, restoring guard, missing last roster part, empty roster, and multi-player
            {
                spacekept::KeptStore<std::vector<uint32_t>> ks;
                spacelogic::ColonyLayoutCache cache;
                auto& e1 = ks.bind(k1, 1, "Guest1", true);
                ks.keep(e1, {10u, 20u});
                CHECK(cache.admit(k1, 20u, make_planet_blob(20u), false, &e1.value, wire::space_map::kBlobMax));
                CHECK(cache.admit(k1, 10u, make_planet_blob(10u), false, &e1.value, wire::space_map::kBlobMax));
                // Duplicate layout update replaces in place
                CHECK(cache.admit(k1, 10u, make_planet_blob(10u), false, &e1.value, wire::space_map::kBlobMax));
                CHECK(cache.active_for(k1)->size() == 2u);

                // While restoring: admission blocked and shorter roster cannot overwrite or prune!
                ks.begin(e1, 1.0);
                CHECK(!cache.admit(k1, 30u, make_planet_blob(30u), e1.restoring, &e1.value, wire::space_map::kBlobMax));
                CHECK(!ks.keep(e1, {10u}));
                CHECK(e1.value.size() == 2u && cache.active_for(k1)->size() == 2u);
                CHECK(ks.done(1, 0, false) == &e1);

                // Player 2 independent of Player 1
                auto& e2 = ks.bind(k2, 2, "Guest2", true);
                std::vector<uint32_t> p2_list;
                for (uint32_t i = 1; i <= 250; i++) {
                    uint32_t pid = 9000u + i;
                    p2_list.push_back(pid);
                    CHECK(cache.admit(k2, pid, make_planet_blob(pid), false, nullptr, wire::space_map::kBlobMax));
                }
                CHECK(ks.keep(e2, p2_list));
                cache.reconcile_roster(k2, e2.value);
                CHECK(cache.active_for(k1)->size() == 2u && cache.active_for(k2)->size() == 250u);

                // Legitimate empty roster for player 1 prunes all of player 1's active layouts without touching player 2
                CHECK(ks.keep(e1, {}));
                cache.reconcile_roster(k1, e1.value);
                CHECK(cache.active_for(k1)->empty() && cache.active_for(k2)->size() == 250u);
            }

            // 4. Explicit partial packing refusal (>16 parts & >256 KiB single entry) + atomic live_store rollback
            {
                // Exact 256 KiB record boundary: 2 + 8 + blob.size() == 262144 -> Ok; +1 -> RecordLimitExceeded
                const uint32_t pid = 777u;
                std::map<uint32_t, std::vector<uint8_t>> m_ok{{pid, std::vector<uint8_t>(pstore::kMaxRecordBytes - 10, 1)}};
                auto r_ok = spacelogic::pack_city_records_checked({pid}, m_ok, pstore::kMaxRecordBytes);
                CHECK(r_ok.ok() && r_ok.parts.size() == 1u && r_ok.parts[0].size() == pstore::kMaxRecordBytes);

                std::map<uint32_t, std::vector<uint8_t>> m_big{
                    {pid, std::vector<uint8_t>(pstore::kMaxRecordBytes - 9, 1)}};
                auto r_big = spacelogic::pack_city_records_checked({pid}, m_big, pstore::kMaxRecordBytes);
                CHECK(r_big.status == spacelogic::CityPackStatus::RecordLimitExceeded && r_big.parts.empty() &&
                      r_big.failed_planet == pid);

                // 16 parts vs 17 parts explicit refusal (never silently stops at 16!)
                std::vector<uint32_t> p16, p17;
                std::map<uint32_t, std::vector<uint8_t>> m17;
                for (uint32_t i = 1; i <= 17; i++) {
                    p17.push_back(i);
                    if (i <= 16)
                        p16.push_back(i);
                    m17[i].assign(200u * 1024u, (uint8_t)i);
                }
                auto rp16 = spacelogic::pack_city_records_checked(p16, m17, pstore::kMaxRecordBytes);
                CHECK(rp16.ok() && rp16.parts.size() == 16u && rp16.packed_planets == 16u);
                auto rp17 = spacelogic::pack_city_records_checked(p17, m17, pstore::kMaxRecordBytes);
                CHECK(rp17.status == spacelogic::CityPackStatus::TooManyParts && rp17.parts.empty() &&
                      rp17.failed_planet == 17u && rp17.skipped_planets == 1u);

                // Atomic snapshot staging: if player 2 overflows 16 parts, player 1's staged update is NOT committed!
                pstore::Store live;
                live.reset("game3/atomic.spo");
                spacekept::KeptStore<std::vector<uint32_t>> ks;
                spacelogic::ColonyLayoutCache cache;
                ks.put(k1, {101u});
                CHECK(cache.admit(k1, 101u, make_planet_blob(101u), false, &ks.find(k1)->value, wire::space_map::kBlobMax));
                CHECK(spacelogic::stage_commit_space_colonies(live, ks, cache, encode_colonies, 100,
                                                              pstore::kMaxRecordBytes)
                          .ok());
                const std::string before_text = live.text();

                // Mutate player 1 validly, and give player 2 an invalid >16-part layout set -> whole commit refused!
                ks.put(k1, {101u, 102u});
                CHECK(cache.admit(k1, 102u, make_planet_blob(102u), false, &ks.find(k1)->value, wire::space_map::kBlobMax));
                ks.put(k2, p17);
                cache.max_bytes_per_player = 8u * 1024u * 1024u; // allow staging 17 x 200 KiB to test pack limit
                for (uint32_t p : p17)
                    CHECK(cache.admit(k2, p, m17[p], false, &ks.find(k2)->value, 256u * 1024u));
                auto fail_res = spacelogic::stage_commit_space_colonies(live, ks, cache, encode_colonies, 200,
                                                                        pstore::kMaxRecordBytes);
                CHECK(!fail_res.ok() && fail_res.status == spacelogic::SnapshotCommitStatus::TooManyParts);
                CHECK(live.text() == before_text); // zero torn state: player 1 was NOT partially updated!

                // Shrink player 2 back to 1 valid colony -> later valid save succeeds!
                ks.put(k2, {201u});
                cache.reconcile_roster(k2, {201u});
                CHECK(cache.admit(k2, 201u, make_planet_blob(201u), false, &ks.find(k2)->value, wire::space_map::kBlobMax));
                auto ok_res = spacelogic::stage_commit_space_colonies(live, ks, cache, encode_colonies, 300,
                                                                      pstore::kMaxRecordBytes);
                CHECK(ok_res.ok());
                CHECK(live.get(k1, "space.colonies")->data.size() / 4 == 2u);
                CHECK(live.get(k2, "space.colonies")->data.size() / 4 == 1u);
            }
        }

        // BUG-2125 (B3): Resumable guest colony restore without replaying completed planets or losing earlier failures
        {
            using spacelogic::GuestRestoreState;
            using spacelogic::RestoreBatchKey;

            // 1. 200-ID batch: 20 failed + 10 waiting -> complete 10 -> final reply reports ALL 20 failures!
            {
                GuestRestoreState st;
                st.sync_scope(1u, 1u, "game3/madas.spo");
                std::vector<uint32_t> batch;
                for (uint32_t i = 1; i <= 200; i++)
                    batch.push_back(i);

                std::set<uint32_t> will_fail, will_wait;
                for (uint32_t i = 1; i <= 20; i++)
                    will_fail.insert(i); // 20 permanent failures
                for (uint32_t i = 21; i <= 30; i++)
                    will_wait.insert(i); // 10 temporary waits

                GuestRestoreState::CompletedReply cached;
                CHECK(st.on_kept_request(RestoreBatchKey{}, batch, 1.0, 2.5, cached) ==
                      GuestRestoreState::AcceptResult::Started);

                // Duplicate while active is suppressed without wiping progress
                CHECK(st.on_kept_request(RestoreBatchKey{}, batch, 1.5, 2.5, cached) ==
                      GuestRestoreState::AcceptResult::SuppressActiveDup);

                int attempts = 0;
                std::map<uint32_t, int> success_effects;
                int ok_cb = 0, fail_cb = 0;
                GuestRestoreState::CompletedReply reply;
                auto run_pass = [&]() {
                    return st.step(
                        [&](uint32_t p, const std::set<uint32_t>& rset) -> std::string {
                            CHECK(rset.size() == 200u); // immutable full input set preserved across retry ticks
                            attempts++;
                            if (will_wait.count(p))
                                return "wait";
                            if (will_fail.count(p))
                                return "star owned by rival";
                            success_effects[p]++;
                            return "";
                        },
                        [](uint32_t) -> std::string { return ""; },
                        [&](uint32_t) { ok_cb++; },
                        [&](uint32_t, const std::string&) { fail_cb++; },
                        reply);
                };

                // Pass 1: 170 succeed, 20 fail, 10 wait
                CHECK(!run_pass());
                CHECK(attempts == 200 && success_effects.size() == 170u && st.task.waiting.size() == 10u);
                CHECK(st.task.failed.size() == 20u && st.handled_in_scope.size() == 190u);

                // Duplicate while partially completed & still waiting -> suppressed, zero replays!
                CHECK(st.on_kept_request(RestoreBatchKey{}, batch, 2.0, 2.5, cached) ==
                      GuestRestoreState::AcceptResult::SuppressActiveDup);
                CHECK(st.task.waiting.size() == 10u && st.task.failed.size() == 20u);

                // Pass 2: clear waits -> ONLY the 10 waiting IDs run; all 20 earlier failures survive in final reply!
                will_wait.clear();
                CHECK(run_pass());
                CHECK(attempts == 210); // 200 + 10 waiting ONLY (zero replays of 170 ok or 20 failed!)
                CHECK(success_effects.size() == 180u && ok_cb == 180 && fail_cb == 20);
                for (const auto& [p, cnt] : success_effects)
                    CHECK(cnt == 1); // every succeeded planet had strictly 1 effect
                CHECK(reply.failed.size() == 20u);
                std::set<uint32_t> got_fail(reply.failed.begin(), reply.failed.end());
                CHECK(got_fail == will_fail);
                CHECK(st.handled_in_scope.size() == 200u && !st.task.active);

                // Duplicate AFTER completion returns cached final reply with all 20 failures and 0 extra calls!
                int attempts_before_dup = attempts;
                GuestRestoreState::CompletedReply dup_reply;
                CHECK(st.on_kept_request(RestoreBatchKey{}, batch, 3.0, 2.5, dup_reply) ==
                      GuestRestoreState::AcceptResult::ReturnCachedReply);
                CHECK(attempts == attempts_before_dup);
                CHECK(std::set<uint32_t>(dup_reply.failed.begin(), dup_reply.failed.end()) == will_fail);
            }

            // 2. Wait alone + 201-ID multi-batch with replay of batch 1 during batch 2 -> 201 distinct effects!
            {
                GuestRestoreState st;
                st.sync_scope(2u, 1u, "game3/madas.spo");
                std::vector<uint32_t> b1, b2{201u};
                for (uint32_t i = 1; i <= 200; i++)
                    b1.push_back(i);

                uint32_t wait_pid = 10u;
                int attempts = 0;
                std::map<uint32_t, int> distinct_effects;
                GuestRestoreState::CompletedReply rep;

                // Batch 1 (1..200) with planet 10 waiting on pass 1, succeeding on pass 2
                CHECK(st.on_kept_request(RestoreBatchKey{}, b1, 1.0, 2.5, rep) ==
                      GuestRestoreState::AcceptResult::Started);
                auto step_once = [&]() {
                    return st.step(
                        [&](uint32_t p, const std::set<uint32_t>&) -> std::string {
                            attempts++;
                            if (p == wait_pid)
                                return "wait";
                            distinct_effects[p]++;
                            return "";
                        },
                        [](uint32_t) -> std::string { return ""; },
                        [](uint32_t) {}, [](uint32_t, const std::string&) {}, rep);
                };
                CHECK(!step_once() && attempts == 200 && distinct_effects.size() == 199u);
                wait_pid = 0u;
                CHECK(step_once() && attempts == 201 && distinct_effects.size() == 200u && rep.failed.empty());
                CHECK(st.handled_in_scope.size() == 200u); // ALL 200 tracked (old code lost 199!)

                // Start Batch 2 (201), make planet 201 wait
                wait_pid = 201u;
                CHECK(st.on_kept_request(RestoreBatchKey{}, b2, 2.0, 2.5, rep) ==
                      GuestRestoreState::AcceptResult::Started);
                CHECK(!step_once() && st.task.active && st.task.waiting == std::vector<uint32_t>{201u});

                // Replay of Batch 1 arrives WHILE Batch 2 is active -> returns cached Batch 1 reply without disturbing Batch 2!
                GuestRestoreState::CompletedReply b1_cached;
                CHECK(st.on_kept_request(RestoreBatchKey{}, b1, 2.5, 2.5, b1_cached) ==
                      GuestRestoreState::AcceptResult::ReturnCachedReply);
                CHECK(b1_cached.failed.empty() && st.task.active && st.task.waiting == std::vector<uint32_t>{201u});

                // Complete planet 201 -> strictly 201 distinct successful effects (not 401!)
                wait_pid = 0u;
                CHECK(step_once() && rep.failed.empty());
                CHECK(distinct_effects.size() == 201u && attempts == 203); // 200 + 1 wait(10) + 1 wait(201) + 1 ok(201)
                for (uint32_t i = 1; i <= 201; i++)
                    CHECK(distinct_effects[i] == 1);
            }

            // 3. All-success 201-ID transfer without waits -> exactly 201 attempts and 201 distinct effects,
            // plus city-apply wait resumes ONLY city application without re-calling colonize_own!
            {
                GuestRestoreState st;
                st.sync_scope(3u, 1u, "game3/madas.spo");
                std::vector<uint32_t> b1, b2{201u};
                for (uint32_t i = 1; i <= 200; i++)
                    b1.push_back(i);
                int colonize_calls = 0, city_apply_calls = 0, cities_applied = 0;
                bool city_wait_201 = true;
                GuestRestoreState::CompletedReply rep;

                CHECK(st.on_kept_request(RestoreBatchKey{}, b1, 1.0, 2.5, rep) ==
                      GuestRestoreState::AcceptResult::Started);
                CHECK(st.step(
                    [&](uint32_t, const std::set<uint32_t>&) -> std::string { colonize_calls++; return ""; },
                    [&](uint32_t) -> std::string { city_apply_calls++; cities_applied++; return ""; },
                    [](uint32_t) {}, [](uint32_t, const std::string&) {}, rep));
                CHECK(colonize_calls == 200 && cities_applied == 200);

                CHECK(st.on_kept_request(RestoreBatchKey{}, b2, 2.0, 2.5, rep) ==
                      GuestRestoreState::AcceptResult::Started);
                CHECK(!st.step(
                    [&](uint32_t, const std::set<uint32_t>&) -> std::string { colonize_calls++; return ""; },
                    [&](uint32_t p) -> std::string {
                        city_apply_calls++;
                        if (p == 201u && city_wait_201)
                            return "wait";
                        cities_applied++;
                        return "";
                    },
                    [](uint32_t) {}, [](uint32_t, const std::string&) {}, rep));
                CHECK(colonize_calls == 201 && cities_applied == 200);

                city_wait_201 = false;
                CHECK(st.step(
                    [&](uint32_t, const std::set<uint32_t>&) -> std::string { colonize_calls++; return ""; },
                    [&](uint32_t) -> std::string { city_apply_calls++; cities_applied++; return ""; },
                    [](uint32_t) {}, [](uint32_t, const std::string&) {}, rep));
                CHECK(colonize_calls == 201 && cities_applied == 201 && city_apply_calls == 202);
            }

            // 4. Bounded reply history (16) + invalidation on epoch, slot, owner, session change + pre-load preservation
            {
                GuestRestoreState st;
                // Pre-load arrival (epoch 0 -> epoch 5): task survives first host epoch bind!
                GuestRestoreState::CompletedReply rep;
                CHECK(st.on_kept_request(RestoreBatchKey{}, {42u}, 1.0, 2.5, rep) ==
                      GuestRestoreState::AcceptResult::Started);
                CHECK(!st.sync_scope(5u, 1u, "game3/a.spo") && st.task.active && st.scope.epoch == 5u);

                // Complete 20 distinct batches -> reply_history bounded at kMaxReplyHistory (16)
                CHECK(st.step([](uint32_t, const std::set<uint32_t>&) { return std::string(); },
                              [](uint32_t) { return std::string(); }, [](uint32_t) {},
                              [](uint32_t, const std::string&) {}, rep));
                for (uint32_t i = 1; i <= 20; i++) {
                    RestoreBatchKey tk{true, i, 0, 1};
                    CHECK(st.on_kept_request(tk, {1000u + i}, 2.0 + i, 2.5, rep) ==
                          GuestRestoreState::AcceptResult::Started);
                    CHECK(st.step([](uint32_t, const std::set<uint32_t>&) { return std::string(); },
                                  [](uint32_t) { return std::string(); }, [](uint32_t) {},
                                  [](uint32_t, const std::string&) {}, rep));
                }
                CHECK(st.reply_history.size() == GuestRestoreState::kMaxReplyHistory);

                // Epoch change invalidates everything
                CHECK(st.sync_scope(6u, 1u, "game3/a.spo"));
                CHECK(!st.task.active && st.handled_in_scope.empty() && st.reply_history.empty());

                // Owner change invalidates
                CHECK(st.on_kept_request(RestoreBatchKey{}, {55u}, 1.0, 2.5, rep) ==
                      GuestRestoreState::AcceptResult::Started);
                CHECK(st.sync_scope(6u, 2u, "game3/a.spo") && !st.task.active);

                // Slot change invalidates
                CHECK(st.on_kept_request(RestoreBatchKey{}, {56u}, 1.0, 2.5, rep) ==
                      GuestRestoreState::AcceptResult::Started);
                CHECK(st.sync_scope(6u, 2u, "game4/a.spo") && !st.task.active);

                // Session reset invalidates and bumps session_gen
                uint32_t sg = st.scope.session_gen;
                CHECK(st.on_kept_request(RestoreBatchKey{}, {57u}, 1.0, 2.5, rep) ==
                      GuestRestoreState::AcceptResult::Started);
                st.reset_session();
                CHECK(!st.task.active && st.scope.session_gen == sg + 1 && st.scope.epoch == 0);
            }
        }

        // BUG-2124 & BUG-2126 (B4): Correlated Space restore batches (space 1.14) and mixed-version compatibility
        {
            using spacelogic::GuestRestoreState;
            using spacelogic::HostKeptTransfer;
            using spacelogic::RestoreBatchKey;
            namespace wsm = wire::space_map;

            auto make_ids = [](size_t n) {
                std::vector<uint32_t> v;
                v.reserve(n);
                for (size_t i = 1; i <= n; i++)
                    v.push_back((uint32_t)i);
                return v;
            };
            auto encode_kept_wire = [](const HostKeptTransfer::OutBatch& ob) {
                wsm::Kept m;
                m.to = ob.to;
                m.planets = ob.planets;
                m.has_tag = ob.has_tag;
                m.transfer_id = ob.transfer_id;
                m.batch_index = ob.batch_index;
                m.total_batches = ob.total_batches;
                m.allow_legacy_250 = ob.allow_legacy_250;
                net::Writer w;
                m.write(w);
                return w.data;
            };
            auto decode_kept_wire = [](const std::vector<uint8_t>& bytes, wsm::Kept& out) {
                net::Reader r(bytes.data(), bytes.size());
                return out.read(r) && r.left() == 0;
            };
            auto encode_done_wire = [](const std::vector<uint32_t>& failed, const RestoreBatchKey& key) {
                wsm::KeptDone d;
                d.failed = failed;
                d.has_tag = key.tagged;
                d.transfer_id = key.transfer_id;
                d.batch_index = key.batch_index;
                d.total_batches = key.total_batches;
                net::Writer w;
                d.write(w);
                return w.data;
            };
            auto decode_done_wire = [](const std::vector<uint8_t>& bytes, wsm::KeptDone& out) {
                net::Reader r(bytes.data(), bytes.size());
                return out.read(r) && r.left() == 0;
            };

            // 1. Exact BUG-2124 scenario (checks/batches.cpp): 201 planets, 9.95s batch-0 finish + 10.01s host retry
            //    + planet 201 wait + partial 200-ID roster + save/reload BEFORE 201 finishes -> 201 IDs preserved!
            {
                const std::string gkey = "s:0000000000002124";
                const std::string slot = "game3/madas.spo";
                const uint32_t ep = 1u;
                std::vector<uint32_t> all201 = make_ids(201);

                spacekept::KeptStore<std::vector<uint32_t>> hstore;
                spacelogic::ColonyLayoutCache hcities;
                HostKeptTransfer htx;
                GuestRestoreState gst;
                gst.sync_scope(ep, 1u, slot);

                hstore.put(gkey, all201);
                for (uint32_t p : all201) {
                    wire::space_map::City c;
                    c.name = "C" + std::to_string(p);
                    CHECK(hcities.admit(gkey, p, spaceallies::put_cities_v2({c}, {}, true), false,
                                        &hstore.find(gkey)->value, wsm::kBlobMax));
                }

                bool first = false;
                auto& entry = hstore.bind(gkey, 1u, "Guest", true, &first);
                CHECK(first && entry.value.size() == 201u);

                HostKeptTransfer::OutBatch ob0;
                CHECK(htx.begin_transfer(gkey, 1u, ep, slot, entry.value, true, 0.0, ob0) ==
                      HostKeptTransfer::BeginOutcome::SentBatch);
                hstore.begin(entry, 0.0);
                CHECK(ob0.has_tag && ob0.transfer_id == 1u && ob0.batch_index == 0u && ob0.total_batches == 2u &&
                      ob0.planets.size() == 200u);
                auto w_b0 = encode_kept_wire(ob0);

                // Guest receives batch 0 and finishes at t = 9.95 s (reply enters flight, not yet delivered)
                wsm::Kept gm0;
                CHECK(decode_kept_wire(w_b0, gm0) && gm0.has_tag && gm0.transfer_id == 1u && gm0.batch_index == 0u);
                RestoreBatchKey gk0{gm0.has_tag, gm0.transfer_id, gm0.batch_index, gm0.total_batches};
                GuestRestoreState::CompletedReply rep0;
                CHECK(gst.on_kept_request(gk0, gm0.planets, 0.05, 2.5, rep0) ==
                      GuestRestoreState::AcceptResult::Started);
                std::map<uint32_t, int> guest_effects;
                uint32_t wait_pid = 201u;
                CHECK(gst.step(
                    [&](uint32_t p, const std::set<uint32_t>&) -> std::string {
                        if (p == wait_pid)
                            return "wait";
                        guest_effects[p]++;
                        return "";
                    },
                    [](uint32_t) { return std::string(); }, [](uint32_t) {}, [](uint32_t, const std::string&) {},
                    rep0));
                CHECK(rep0.failed.empty() && rep0.key.tagged && rep0.key.transfer_id == 1u && rep0.key.batch_index == 0u);
                auto w_done0_first = encode_done_wire(rep0.failed, rep0.key);

                // At t = 10.01 s host retries batch 0 -> ONLY sent_at & retries change (same tid, batch_index, roster!)
                std::vector<HostKeptTransfer::OutBatch> resent;
                htx.tick_retries(
                    10.01, [](uint8_t) { return true; },
                    [&](const std::string&, const HostKeptTransfer::OutBatch& p) { resent.push_back(p); },
                    [](const std::string&, const HostKeptTransfer::Active&) { CHECK(false); });
                CHECK(resent.size() == 1u && resent[0].transfer_id == 1u && resent[0].batch_index == 0u &&
                      resent[0].total_batches == 2u && resent[0].planets == ob0.planets);
                CHECK(htx.find(gkey)->retries == 1u && htx.find(gkey)->sent_at == 10.01);
                auto w_b0_retry = encode_kept_wire(resent[0]);

                // t = 10.02 s: first batch-0 reply reaches host -> host advances and sends batch 1 ({201}, batch=1/2)
                wsm::KeptDone hd0;
                CHECK(decode_done_wire(w_done0_first, hd0) && hd0.has_tag && hd0.batch_index == 0u);
                std::string out_key;
                HostKeptTransfer::OutBatch ob1;
                std::vector<uint32_t> final_roster;
                CHECK(htx.on_kept_done(1u, ep, slot, hd0.has_tag, hd0.transfer_id, hd0.batch_index, hd0.total_batches,
                                       hd0.failed, 10.02, out_key, ob1, final_roster) ==
                      HostKeptTransfer::DoneOutcome::SentNextBatch);
                CHECK(out_key == gkey && ob1.has_tag && ob1.transfer_id == 1u && ob1.batch_index == 1u &&
                      ob1.total_batches == 2u && ob1.planets == std::vector<uint32_t>{201u});
                auto w_b1 = encode_kept_wire(ob1);

                // t = 10.03 s: retried batch-0 reaches guest -> returns cached reply for batch 0 (0 replays!)
                wsm::Kept gm0_dup;
                CHECK(decode_kept_wire(w_b0_retry, gm0_dup));
                GuestRestoreState::CompletedReply cached0;
                CHECK(gst.on_kept_request({gm0_dup.has_tag, gm0_dup.transfer_id, gm0_dup.batch_index,
                                           gm0_dup.total_batches},
                                          gm0_dup.planets, 10.03, 2.5, cached0) ==
                      GuestRestoreState::AcceptResult::ReturnCachedReply);
                CHECK(cached0.key.tagged && cached0.key.transfer_id == 1u && cached0.key.batch_index == 0u);
                auto w_done0_dup = encode_done_wire(cached0.failed, cached0.key);

                // t = 10.04 s: batch 1 ({201}) reaches guest -> planet 201 waits
                wsm::Kept gm1;
                CHECK(decode_kept_wire(w_b1, gm1));
                GuestRestoreState::CompletedReply rep1;
                CHECK(gst.on_kept_request({gm1.has_tag, gm1.transfer_id, gm1.batch_index, gm1.total_batches},
                                          gm1.planets, 10.04, 2.5, rep1) == GuestRestoreState::AcceptResult::Started);
                CHECK(!gst.step(
                    [&](uint32_t p, const std::set<uint32_t>&) -> std::string {
                        if (p == wait_pid)
                            return "wait";
                        guest_effects[p]++;
                        return "";
                    },
                    [](uint32_t) { return std::string(); }, [](uint32_t) {}, [](uint32_t, const std::string&) {},
                    rep1));
                CHECK(gst.task.active && gst.task.waiting == std::vector<uint32_t>{201u});

                // t = 10.05 s: duplicate batch-0 reply reaches host -> REJECTED! (BUG-2124 fixed!)
                wsm::KeptDone hd0_dup;
                CHECK(decode_done_wire(w_done0_dup, hd0_dup));
                CHECK(htx.on_kept_done(1u, ep, slot, hd0_dup.has_tag, hd0_dup.transfer_id, hd0_dup.batch_index,
                                       hd0_dup.total_batches, hd0_dup.failed, 10.05, out_key, ob1, final_roster) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.is_protected(gkey) && entry.restoring);

                // t = 10.10 s: partial 200-ID guest roster arrives -> blocked by protection, 201 IDs intact!
                CHECK(!hstore.keep(entry, make_ids(200)));
                CHECK(entry.value.size() == 201u);

                // t = 10.20 s: host saves and reloads BEFORE planet 201 finishes -> 201 IDs & 201 layouts persisted!
                auto encode_cols = [](const std::vector<uint32_t>& v) {
                    pstore::Out o;
                    for (uint32_t p : v)
                        o.u32(p);
                    return o.d;
                };
                pstore::Store disk_store;
                disk_store.reset(slot);
                CHECK(spacelogic::stage_commit_space_colonies(disk_store, hstore, hcities, encode_cols, 100,
                                                              pstore::kMaxRecordBytes)
                          .ok());
                pstore::Store reloaded;
                CHECK(reloaded.parse(disk_store.text(), slot) == pstore::Parsed::Ok);
                CHECK(reloaded.get(gkey, "space.colonies")->data.size() / 4 == 201u);
                std::map<uint32_t, std::vector<uint8_t>> reloaded_cities;
                for (size_t pi = 0; pi < spacelogic::kCityStoreMaxParts; pi++)
                    if (const pstore::Record* cr = reloaded.get(gkey, spacelogic::city_record_name(pi)); cr && cr->ver == 1)
                        spacelogic::unpack_city_record(cr->data, wsm::kBlobMax, reloaded_cities);
                CHECK(reloaded_cities.size() == 201u && reloaded_cities.count(201u) == 1u);

                // t = 11.00 s: planet 201 finishes wait -> tagged batch-1 reply confirms completion with 201 IDs!
                wait_pid = 0u;
                CHECK(gst.step(
                    [&](uint32_t p, const std::set<uint32_t>&) -> std::string {
                        guest_effects[p]++;
                        return "";
                    },
                    [](uint32_t) { return std::string(); }, [](uint32_t) {}, [](uint32_t, const std::string&) {},
                    rep1));
                auto w_done1 = encode_done_wire(rep1.failed, rep1.key);
                wsm::KeptDone hd1;
                CHECK(decode_done_wire(w_done1, hd1));
                CHECK(htx.on_kept_done(1u, ep, slot, hd1.has_tag, hd1.transfer_id, hd1.batch_index, hd1.total_batches,
                                       hd1.failed, 11.00, out_key, ob1, final_roster) ==
                      HostKeptTransfer::DoneOutcome::Completed);
                CHECK(final_roster == all201 && !htx.is_protected(gkey));
                CHECK(hstore.done(1u, 0, false) == &entry);
                entry.value = final_roster;
                CHECK(guest_effects.size() == 201u);
                for (uint32_t p : all201)
                    CHECK(guest_effects[p] == 1);
            }

            // 2. Host correlation validation, failure filtering, scope checks, disconnect, and timeout retention
            {
                const std::string gkey = "s:0000000000002125";
                const std::string slot_a = "game3/a.spo";
                const std::string slot_b = "game4/b.spo";
                HostKeptTransfer htx;
                HostKeptTransfer::OutBatch pkt, next_pkt;
                std::string ok_key;
                std::vector<uint32_t> fin;
                auto ids202 = make_ids(202);

                // First-save slot binding ("" -> slot_a in same epoch/session) accepted; real slot switch rejected!
                CHECK(htx.begin_transfer(gkey, 2u, 5u, "", ids202, true, 0.0, pkt) ==
                      HostKeptTransfer::BeginOutcome::SentBatch);
                const uint32_t tid = pkt.transfer_id;
                // Wrong peer, wrong epoch, wrong tid, wrong batch_index, wrong total_batches, untagged -> Ignored
                CHECK(htx.on_kept_done(3u, 5u, slot_a, true, tid, 0, 2, {}, 1.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.on_kept_done(2u, 6u, slot_a, true, tid, 0, 2, {}, 1.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, tid + 99, 0, 2, {}, 1.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, tid, 1, 2, {}, 1.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, tid, 0, 3, {}, 1.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.on_kept_done(2u, 5u, slot_a, false, 0, 0, 0, {}, 1.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                // Out-of-batch planet ID (201 is in batch 1, not batch 0) and duplicate failed ID -> Ignored!
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, tid, 0, 2, {201u}, 1.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, tid, 0, 2, {10u, 10u}, 1.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                // Valid batch 0 reply with {10, 20} failed binds slot "" -> slot_a and advances to batch 1
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, tid, 0, 2, {10u, 20u}, 1.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::SentNextBatch);
                CHECK(next_pkt.batch_index == 1 && next_pkt.planets == std::vector<uint32_t>({201u, 202u}));
                // Now slot_a is bound: slot_b or empty slot MUST be rejected!
                CHECK(htx.on_kept_done(2u, 5u, slot_b, true, tid, 1, 2, {}, 2.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.on_kept_done(2u, 5u, "", true, tid, 1, 2, {}, 2.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                // Valid batch 1 reply with {202} failed -> Completed with 199 IDs (drops strictly 10, 20, 202)
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, tid, 1, 2, {202u}, 2.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Completed);
                CHECK(fin.size() == 199u && std::find(fin.begin(), fin.end(), 10u) == fin.end() &&
                      std::find(fin.begin(), fin.end(), 20u) == fin.end() &&
                      std::find(fin.begin(), fin.end(), 201u) != fin.end() &&
                      std::find(fin.begin(), fin.end(), 202u) == fin.end());

                // Timeout after kMaxRetries retains full roster protection
                CHECK(htx.begin_transfer(gkey, 2u, 5u, slot_a, ids202, true, 0.0, pkt) ==
                      HostKeptTransfer::BeginOutcome::SentBatch);
                int resend_cnt = 0, timeout_cnt = 0;
                double t = 0.0;
                for (int i = 0; i <= (int)HostKeptTransfer::kMaxRetries + 2; i++) {
                    t += HostKeptTransfer::kRetryInterval + 0.1;
                    htx.tick_retries(
                        t, [](uint8_t) { return true; },
                        [&](const std::string&, const HostKeptTransfer::OutBatch&) { resend_cnt++; },
                        [&](const std::string&, const HostKeptTransfer::Active& a) {
                            timeout_cnt++;
                            CHECK(a.immutable_roster.size() == 202u);
                        });
                }
                CHECK(resend_cnt == (int)HostKeptTransfer::kMaxRetries && timeout_cnt == 1);
                CHECK(htx.is_protected(gkey)); // still protected after retry expiry!
                // Wrong tag / wrong batch / untagged replies after retry expiry stay rejected (BUG-2133)
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, pkt.transfer_id + 1u, 0, 2, {}, t + 0.5, ok_key, next_pkt,
                                       fin) == HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, pkt.transfer_id, 1, 2, {}, t + 0.5, ok_key, next_pkt,
                                       fin) == HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.on_kept_done(2u, 5u, slot_a, false, 0, 0, 0, {}, t + 0.5, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.is_protected(gkey));
                // Exact late tagged reply after retry expiry recovers and advances to batch 1 (BUG-2133)
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, pkt.transfer_id, 0, 2, {}, t + 1.0, ok_key, next_pkt,
                                       fin) == HostKeptTransfer::DoneOutcome::SentNextBatch);
                CHECK(next_pkt.transfer_id == pkt.transfer_id && next_pkt.batch_index == 1u);
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, pkt.transfer_id, 1, 2, {}, t + 2.0, ok_key, next_pkt,
                                       fin) == HostKeptTransfer::DoneOutcome::Completed);
                CHECK(fin.size() == 202u && !htx.is_protected(gkey));

                // Disconnect during retry cancels transfer cleanly; late reply ignored; rejoin gets fresh transfer_id
                CHECK(htx.begin_transfer(gkey, 2u, 5u, slot_a, ids202, true, 100.0, pkt) ==
                      HostKeptTransfer::BeginOutcome::SentBatch);
                uint32_t old_tid = pkt.transfer_id;
                htx.tick_retries(
                    111.0, [](uint8_t) { return false; },
                    [](const std::string&, const HostKeptTransfer::OutBatch&) { CHECK(false); },
                    [](const std::string&, const HostKeptTransfer::Active&) { CHECK(false); });
                CHECK(!htx.is_protected(gkey) && htx.find(gkey) == nullptr);
                CHECK(htx.on_kept_done(2u, 5u, slot_a, true, old_tid, 0, 2, {}, 112.0, ok_key, next_pkt, fin) ==
                      HostKeptTransfer::DoneOutcome::Ignored);
                CHECK(htx.begin_transfer(gkey, 2u, 5u, slot_a, ids202, true, 120.0, pkt) ==
                      HostKeptTransfer::BeginOutcome::SentBatch);
                CHECK(pkt.transfer_id != old_tid);
            }

            // 3. Mixed-version compatibility matrix (BUG-2126, checks/mixed.cpp):
            //    Model actual 0.8.13 guest (epoch-wide short-circuit on 2nd K_KEPT, legacy get_u32s8 <=255),
            //    actual 0.8.14 guest (per-planet done set, untagged), and space 1.14 guest across 200/201/249/250/251.
            {
                struct SimGuest0813 {
                    uint32_t done_epoch = 0;
                    std::set<uint32_t> restored;
                    std::vector<uint8_t> on_kept(uint32_t ep, const std::vector<uint8_t>& wire_bytes,
                                                 const std::set<uint32_t>& fail_set = {})
                    {
                        // Real 0.8.13 decoder: u8 to, u8 n, n x u32 planets (no tag awareness)
                        net::Reader r(wire_bytes.data(), wire_bytes.size());
                        (void)r.u8();
                        std::vector<uint32_t> planets;
                        CHECK(wire::get_u32s8(r, planets) && r.left() == 0);
                        std::vector<uint32_t> failed;
                        if (done_epoch != ep) {
                            done_epoch = ep;
                            for (uint32_t p : planets) {
                                if (fail_set.count(p))
                                    failed.push_back(p);
                                else
                                    restored.insert(p);
                            }
                        }
                        net::Writer w;
                        wire::put_u32s8(w, failed);
                        return w.data;
                    }
                };

                struct SimGuest0814 {
                    uint32_t done_epoch = 0;
                    std::set<uint32_t> done_in_epoch;
                    std::set<uint32_t> restored;
                    std::vector<uint8_t> on_kept(uint32_t ep, const std::vector<uint8_t>& wire_bytes)
                    {
                        net::Reader r(wire_bytes.data(), wire_bytes.size());
                        (void)r.u8();
                        std::vector<uint32_t> planets;
                        CHECK(wire::get_u32s8(r, planets) && r.left() == 0);
                        if (done_epoch != ep) {
                            done_epoch = ep;
                            done_in_epoch.clear();
                        }
                        if (spacelogic::kept_batch_has_unrestored(planets, done_in_epoch)) {
                            for (uint32_t p : planets) {
                                restored.insert(p);
                                done_in_epoch.insert(p);
                            }
                        }
                        net::Writer w;
                        wire::put_u32s8(w, {});
                        return w.data;
                    }
                };

                const std::string gkey = "s:0000000000002126";
                const std::string slot = "game3/mix.spo";

                // 3a. New Host (1.14) <-> 0.8.13 Guest (1.13) AND 0.8.14 Guest (1.13) for 200, 201, 249, 250, 251
                for (size_t n : std::vector<size_t>{200, 201, 249, 250, 251}) {
                    auto roster = make_ids(n);
                    for (int old_ver : {13, 14}) {
                        spacekept::KeptStore<std::vector<uint32_t>> hs;
                        HostKeptTransfer htx;
                        hs.put(gkey, roster);
                        auto& ent = hs.bind(gkey, 1u, "OldGuest", true);
                        HostKeptTransfer::OutBatch pkt;
                        auto bo = htx.begin_transfer(gkey, 1u, 1u, slot, ent.value, false, 0.0, pkt);
                        if (n <= 250) {
                            CHECK(bo == HostKeptTransfer::BeginOutcome::SentBatch && !pkt.has_tag &&
                                  pkt.planets.size() == n);
                            hs.begin(ent, 0.0);
                            auto wb = encode_kept_wire(pkt);
                            CHECK(wb.size() == 2 + n * 4 && wb.size() + 2 <= 1163u); // fits Connection::kMaxSingle!
                            std::vector<uint8_t> done_wire;
                            if (old_ver == 13) {
                                SimGuest0813 g13;
                                done_wire = g13.on_kept(1u, wb);
                                CHECK(g13.restored.size() == n);
                            } else {
                                SimGuest0814 g14;
                                done_wire = g14.on_kept(1u, wb);
                                CHECK(g14.restored.size() == n);
                            }
                            wsm::KeptDone kd;
                            CHECK(decode_done_wire(done_wire, kd) && !kd.has_tag && kd.failed.empty());
                            std::string ok_key;
                            HostKeptTransfer::OutBatch next_pkt;
                            std::vector<uint32_t> fin;
                            CHECK(htx.on_kept_done(1u, 1u, slot, kd.has_tag, kd.transfer_id, kd.batch_index,
                                                   kd.total_batches, kd.failed, 1.0, ok_key, next_pkt, fin) ==
                                  HostKeptTransfer::DoneOutcome::Completed);
                            CHECK(fin.size() == n && !htx.is_protected(gkey));
                        } else {
                            // n == 251: unsafe to split for <= 1.13 peer -> BlockedOldPeer protects full 251 roster!
                            CHECK(bo == HostKeptTransfer::BeginOutcome::BlockedOldPeer);
                            hs.begin(ent, 0.0);
                            CHECK(htx.is_protected(gkey) && ent.restoring);
                            CHECK(!hs.keep(ent, make_ids(200))); // shorter guest roster cannot truncate host!
                            CHECK(ent.value.size() == 251u);
                        }
                    }
                }

                // 3b. 250-ID full failure reply from 0.8.13 guest fits Connection::kMaxSingle (1003 <= 1163 B)
                {
                    auto roster250 = make_ids(250);
                    HostKeptTransfer htx;
                    HostKeptTransfer::OutBatch pkt;
                    CHECK(htx.begin_transfer(gkey, 1u, 1u, slot, roster250, false, 0.0, pkt) ==
                          HostKeptTransfer::BeginOutcome::SentBatch);
                    SimGuest0813 g13;
                    std::set<uint32_t> all_fail(roster250.begin(), roster250.end());
                    auto done_wire = g13.on_kept(1u, encode_kept_wire(pkt), all_fail);
                    CHECK(done_wire.size() == 1 + 250 * 4 && done_wire.size() + 2 <= 1163u);
                    wsm::KeptDone kd;
                    CHECK(decode_done_wire(done_wire, kd) && kd.failed.size() == 250u);
                    std::string ok_key;
                    HostKeptTransfer::OutBatch next_pkt;
                    std::vector<uint32_t> fin;
                    CHECK(htx.on_kept_done(1u, 1u, slot, kd.has_tag, kd.transfer_id, kd.batch_index, kd.total_batches,
                                           kd.failed, 1.0, ok_key, next_pkt, fin) ==
                          HostKeptTransfer::DoneOutcome::Completed);
                    CHECK(fin.empty());
                }

                // 3c. Simultaneous mixed session on New Host: peer 1 (0.8.13, 249), peer 2 (1.14, 251), peer 3 (0.8.13, 251)
                {
                    HostKeptTransfer htx;
                    HostKeptTransfer::OutBatch p1, p2, p3, next_p2;
                    std::string ok_key;
                    std::vector<uint32_t> fin1, fin2;
                    CHECK(htx.begin_transfer("s:peer1", 1u, 7u, slot, make_ids(249), false, 0.0, p1) ==
                          HostKeptTransfer::BeginOutcome::SentBatch);
                    CHECK(htx.begin_transfer("s:peer2", 2u, 7u, slot, make_ids(251), true, 0.0, p2) ==
                          HostKeptTransfer::BeginOutcome::SentBatch);
                    CHECK(htx.begin_transfer("s:peer3", 3u, 7u, slot, make_ids(251), false, 0.0, p3) ==
                          HostKeptTransfer::BeginOutcome::BlockedOldPeer);
                    CHECK(!p1.has_tag && p1.planets.size() == 249u);
                    CHECK(p2.has_tag && p2.planets.size() == 200u && p2.total_batches == 2u);
                    CHECK(htx.is_protected("s:peer3"));

                    // Peer 1 (0.8.13) finishes in 1 shot; Peer 2 (1.14) finishes in 2 tagged batches; Peer 3 stays protected
                    SimGuest0813 g1;
                    wsm::KeptDone d1;
                    CHECK(decode_done_wire(g1.on_kept(7u, encode_kept_wire(p1)), d1));
                    CHECK(htx.on_kept_done(1u, 7u, slot, d1.has_tag, d1.transfer_id, d1.batch_index, d1.total_batches,
                                           d1.failed, 1.0, ok_key, next_p2, fin1) ==
                          HostKeptTransfer::DoneOutcome::Completed);
                    CHECK(ok_key == "s:peer1" && fin1.size() == 249u);

                    CHECK(htx.on_kept_done(2u, 7u, slot, true, p2.transfer_id, 0, 2, {}, 1.0, ok_key, next_p2, fin2) ==
                          HostKeptTransfer::DoneOutcome::SentNextBatch);
                    CHECK(next_p2.planets.size() == 51u && next_p2.batch_index == 1u);
                    CHECK(htx.on_kept_done(2u, 7u, slot, true, p2.transfer_id, 1, 2, {}, 2.0, ok_key, next_p2, fin2) ==
                          HostKeptTransfer::DoneOutcome::Completed);
                    CHECK(ok_key == "s:peer2" && fin2.size() == 251u);
                    CHECK(htx.is_protected("s:peer3"));
                }

                // 3d. Old 0.8.14 Host (untagged 200-ID batches) & Old 0.8.13 Host (200-ID single) <-> New Guest (1.14)
                for (size_t n : std::vector<size_t>{200, 201, 249, 250}) {
                    GuestRestoreState ng;
                    ng.sync_scope(9u, 1u, slot);
                    auto full = make_ids(n);
                    std::map<uint32_t, int> effects;
                    for (size_t off = 0; off < full.size(); off += spacelogic::kKeptBatchMax) {
                        auto slice = spacelogic::kept_batch_slice(full, off);
                        wsm::Kept legacy_msg;
                        legacy_msg.to = 1u;
                        legacy_msg.planets = slice;
                        net::Writer w;
                        legacy_msg.write(w);
                        wsm::Kept decoded;
                        CHECK(decode_kept_wire(w.data, decoded) && !decoded.has_tag);

                        GuestRestoreState::CompletedReply rep;
                        CHECK(ng.on_kept_request({}, decoded.planets, 1.0 + (double)off, 2.5, rep) ==
                              GuestRestoreState::AcceptResult::Started);
                        CHECK(ng.step(
                            [&](uint32_t p, const std::set<uint32_t>&) -> std::string {
                                effects[p]++;
                                return "";
                            },
                            [](uint32_t) { return std::string(); }, [](uint32_t) {},
                            [](uint32_t, const std::string&) {}, rep));
                        CHECK(!rep.key.tagged && rep.failed.empty());

                        // Exact replay from old host returns cached untagged reply with 0 replays!
                        GuestRestoreState::CompletedReply dup_rep;
                        CHECK(ng.on_kept_request({}, decoded.planets, 2.0 + (double)off, 2.5, dup_rep) ==
                              GuestRestoreState::AcceptResult::ReturnCachedReply);
                        CHECK(!dup_rep.key.tagged && dup_rep.failed.empty());
                    }
                    CHECK(effects.size() == n);
                    for (uint32_t p : full)
                        CHECK(effects[p] == 1);
                }
            }
        }
    }
    // Stage E1: read-only galaxy-map overlay event input (spacecoop -> space_ext -> space_map)
    {
        spacelogic::MapOverlayInput empty_in;
        CHECK(!empty_in.events_and_eco_ui && empty_in.map_events.empty());

        spacelogic::MapOverlayInput in;
        in.events_and_eco_ui = true;
        in.map_events.push_back({1u, 0u, 0x101u, 0x01000101u, 30u}); // own raid -> hidden
        in.map_events.push_back({2u, 0u, 0u, 0x01000102u, 30u});     // star==0 -> hidden
        in.map_events.push_back({2u, 0u, 0x102u, 0x01000102u, 15u}); // partner raid -> visible
        in.map_events.push_back({3u, 1u, 0x103u, 0x01000103u, 4u});  // partner eco -> visible
        in.map_events.push_back({4u, 2u, 0x104u, 0x01000104u, 0u});  // partner mission -> visible

        // Space Together (no rivals FoW): partner events with non-zero star show, self/zero-star suppressed
        std::vector<uint8_t> together_shown;
        for (const auto& ev : in.map_events)
            if (spacelogic::map_event_beacon_visible(ev, 1u, false, false))
                together_shown.push_back(ev.origin);
        CHECK(together_shown == (std::vector<uint8_t>{2u, 3u, 4u}));

        // Space Rivals FoW: only allied partners (can_jump_partner == true) show
        std::vector<uint8_t> rivals_shown;
        for (const auto& ev : in.map_events)
            if (spacelogic::map_event_beacon_visible(ev, 1u, true, ev.origin == 3u))
                rivals_shown.push_back(ev.origin);
        CHECK(rivals_shown == (std::vector<uint8_t>{3u}));
    }
    // BUG-2071 + BUG-1488: proactive host K_KEPT delivery on solo-save Space join & own-save restore gate
    {
        CHECK(spacelogic::should_host_send_unbound_kept_in_space(true, true, true, true, true, true));
        CHECK(!spacelogic::should_host_send_unbound_kept_in_space(false, true, true, true, true, true));
        CHECK(!spacelogic::should_host_send_unbound_kept_in_space(true, false, true, true, true, true));
        CHECK(!spacelogic::should_host_send_unbound_kept_in_space(true, true, false, true, true, true));
        CHECK(!spacelogic::should_host_send_unbound_kept_in_space(true, true, true, false, true, true));
        CHECK(!spacelogic::should_host_send_unbound_kept_in_space(true, true, true, true, false, true));
        CHECK(!spacelogic::should_host_send_unbound_kept_in_space(true, true, true, true, true, false));

        // Guest solo-save blocks city/roster upload while g_restore_own_fix controls K_KEPT hold vs apply
        CHECK(!spacelogic::spacemap_allows_roster_and_cities(false, true));
        CHECK(spacelogic::should_hold_kept_restore_in_own_save(true, true));
        CHECK(!spacelogic::should_hold_kept_restore_in_own_save(false, true)); // space.kept_own_save off
        CHECK(!spacelogic::should_hold_kept_restore_in_own_save(true, false)); // host's world
    }
    // BUG-2212: deferred Space Give action must validate recipient identity, slot/session generation,
    // world epoch, and live trade eligibility before deducting charges or sending K_TOOL.
    {
        printf("deferred Space Give recipient/world/eligibility validation (BUG-2212)\n");
        struct RosterEntry {
            uint8_t id = 0;
            std::string name;
            std::string kept_key;
            bool allied = true;
        };
        struct GiveHarness {
            spacetrade::SlotGenerations gens;
            std::vector<RosterEntry> roster;
            uint32_t world_epoch = 7;
            bool rivals = false;
            bool trade_disabled = false;
            bool in_space = true;
            bool connected = true;
            bool solo_other_space = false;
            bool hold_outgoing_cargo = false;
            wire::Key3 tool_key{{0x10203040u, 0x00000002u, 0x00000003u}};
            int ammo = 12;
            bool has_tool = true;
            int sends = 0;
            uint8_t sent_to = 0xFF;
            std::string sent_recipient_key;
            std::string last_error;

            const RosterEntry* find_slot(uint8_t id) const
            {
                for (const auto& p : roster)
                    if (p.id == id)
                        return &p;
                return nullptr;
            }

            void leave_slot(uint8_t id)
            {
                roster.erase(std::remove_if(roster.begin(), roster.end(),
                                            [id](const RosterEntry& p) { return p.id == id; }),
                             roster.end());
                gens.on_player_event(id);
            }

            void join_slot(RosterEntry p)
            {
                gens.on_player_event(p.id);
                roster.push_back(std::move(p));
            }

            // Models space_trade.cpp::rows() capturing a GiveButton and returning its deferred on_click.
            std::function<void()> capture_give_button(uint8_t id, int n)
            {
                const RosterEntry* p = find_slot(id);
                CHECK(p != nullptr);
                spacetrade::GiveButton shown{
                    gens.session_gen, world_epoch, rivals, id, gens.current_slot_gen(id),
                    p ? p->kept_key : std::string{}, p ? p->name : std::string{}, tool_key, n};
                return [this, shown]() {
                    commit_give(shown.tool_key, shown.n, shown.to, &shown);
                };
            }

            spacetrade::GiveReject commit_give(const wire::Key3& key, int n, uint8_t to,
                                               const spacetrade::GiveButton* shown)
            {
                const RosterEntry* p = find_slot(to);
                spacetrade::GiveCommitState st;
                st.trade_disabled = trade_disabled;
                st.in_space = in_space;
                st.connected = connected;
                st.solo_other_space = solo_other_space;
                st.hold_outgoing_cargo = hold_outgoing_cargo;
                st.partner_here = (p != nullptr);
                st.partner_allied = (p != nullptr && p->allied);
                st.session_gen = gens.session_gen;
                st.world_epoch = world_epoch;
                st.rivals = rivals;
                st.slot_gen = gens.current_slot_gen(to);
                st.partner_key = p ? p->kept_key : std::string{};
                st.partner_name = p ? p->name : std::string{};

                spacetrade::GiveReject r = spacetrade::validate_give_target(key, n, to, st, shown);
                if (r == spacetrade::GiveReject::Ok) {
                    st.has_tool = has_tool;
                    st.tool_ammo = ammo;
                    r = spacetrade::validate_give_commit(key, n, to, st, shown);
                }
                if (r != spacetrade::GiveReject::Ok) {
                    last_error = spacetrade::give_reject_message(r);
                    return r;
                }
                ammo -= n;
                wire::space_trade::Tool msg;
                msg.to = to;
                msg.id = 1;
                msg.key = key;
                msg.n = n;
                msg.name = "Pack";
                net::Writer w;
                msg.write(w);
                wire::space_trade::Tool decoded;
                net::Reader rd(w.data.data(), w.data.size());
                CHECK(decoded.read(rd) && rd.ok() && decoded.to == to && decoded.n == n && decoded.key == key);
                sends++;
                sent_to = to;
                sent_recipient_key = p->kept_key;
                last_error.clear();
                return spacetrade::GiveReject::Ok;
            }
        };

        // 1. Valid transfer control: same player in slot 1 -> deducts 5 (12 -> 7) and sends to original recipient.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            deferred();
            CHECK(h.ammo == 7 && h.sends == 1 && h.sent_to == 1 && h.sent_recipient_key == "t:aaaa1111aaaa1111");
            CHECK(h.last_error.empty());
        }

        // 2. Empty slot control: partner leaves slot 1 -> no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.leave_slot(1);
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && !h.last_error.empty());
        }

        // 3. Replacement in a different slot (slot 2) -> no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.leave_slot(1);
            h.join_slot({2, "Replacement", "t:bbbb2222bbbb2222", true});
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && !h.last_error.empty());
        }

        // 4. Regression (different name, same slot 1): replacement in slot 1 -> no debit, no send, stale feedback.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.leave_slot(1);
            h.join_slot({1, "Replacement", "t:bbbb2222bbbb2222", true});
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "the recipient changed, try again");
        }

        // 5. Regression (IDENTICAL display name, same slot 1, host token differs): no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.leave_slot(1);
            h.join_slot({1, "First", "t:cccc3333cccc3333", true});
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "the recipient changed, try again");
        }

        // 6. Regression (IDENTICAL display name, same slot 1, guest/legacy view where kept_key is "n:First" for both):
        // slot_gen still increments on leave+join so replacement is rejected without debit or send!
        {
            GiveHarness h;
            h.join_slot({1, "First", "n:First", true});
            auto deferred = h.capture_give_button(1, 5);
            h.leave_slot(1);
            h.join_slot({1, "First", "n:First", true});
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "the recipient changed, try again");
        }

        // 7. Regression (partner key changed without player_forget event, e.g. core.player_forget off on Host):
        // partner_key check alone still blocks the swap!
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.roster[0].kept_key = "t:dddd4444dddd4444";
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "the recipient changed, try again");
        }

        // 8. Regression (session ended and restarted with identical name and key in slot 1): no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.gens.on_session_end();
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "the recipient changed, try again");
        }

        // 9. Regression (Space world changed before commit): no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.world_epoch = 8;
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "the world changed, try again");
        }

        // 10. Regression (Rivals/Together mode flipped between capture and commit): no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.rivals = true;
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "the recipient changed, try again");
        }

        // 11. Control: depleted charges (< 5 left) -> no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.ammo = 4;
            deferred();
            CHECK(h.ammo == 4 && h.sends == 0 && h.last_error == "not enough charges");
        }

        // 12. Control: alliance broken before commit -> no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.roster[0].allied = false;
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "not allied with that partner");
        }

        // 13. Control: cargo hold restore pending -> no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.hold_outgoing_cargo = true;
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "your cargo hold is being restored");
        }

        // 14. Control: trade disabled -> no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.trade_disabled = true;
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "trading is disabled");
        }

        // 15. Control: guest switched to solo Space save -> no debit, no send.
        {
            GiveHarness h;
            h.join_slot({1, "First", "t:aaaa1111aaaa1111", true});
            auto deferred = h.capture_give_button(1, 5);
            h.solo_other_space = true;
            deferred();
            CHECK(h.ammo == 12 && h.sends == 0 && h.last_error == "in solo space save");
        }
    }
    // BUG-2182: Space Armada must reset wave state, delegation, timers, and pending host launches on
    // terminal contract transitions while preserving deferred aborts for the previous raid and keeping
    // temporary host absence semantics intact.
    {
        printf("Space Armada terminal contract reset and host absence semantics (BUG-2182)\n");
        using namespace spacecontracts;
        constexpr uint32_t kStar = 0x000017u;
        constexpr uint32_t kPlanet = 0x01000017u;
        constexpr uint32_t kPlace = 0x40000000u | kPlanet;
        constexpr uint32_t kEpoch = 5u;

        auto make_offer = [&](uint32_t id, double now) {
            Contract c;
            c.id = id;
            c.type = T_ARMADA;
            c.state = S_OFFERED;
            c.needed = 2;
            c.deadline = now + 180.0;
            c.targets.push_back({kStar, 0, kPlanet});
            c.waves = 2;
            return c;
        };

        // 1. Control: cancellation before any wave gives a clean 3-player crew and one START on contract B.
        {
            ArmadaState st;
            CHECK(!host_begin_offer(st, make_offer(100, 10.0), kEpoch));
            CHECK(host_accept(st, 1, 10.0, 600.0));
            CHECK(host_accept(st, 2, 10.0, 600.0));
            CHECK(st.contract.state == S_ACTIVE && st.contract.wave == 1 && st.contract.crew.size() == 2);
            CHECK(!host_finish(st, false, R_CANCELLED, 11.0, 60.0, kEpoch));
            CHECK(!host_begin_offer(st, make_offer(101, 12.0), kEpoch));
            CHECK(host_accept(st, 1, 12.0, 600.0));
            CHECK(host_accept(st, 2, 12.0, 600.0));
            CHECK(contract_has_zero_progress(st, true));
            CHECK(host_accept(st, 3, 12.0, 600.0));
            CHECK(st.contract.crew.size() == 3);
            ArmadaStartPacket pkt{};
            CHECK(host_try_delegate(st, 0u, 1, 2, 12.0, pkt));
            CHECK(pkt.cid == 101 && pkt.leader == 1 && pkt.planet == kPlanet && pkt.wave == 1);
        }

        // 2. Regression: local wave observed ships and active raid mission in A -> finish A, start B on
        // same target before pending aborts drain -> B has clean progress (3rd player can join, B delegates),
        // and A's raid mission is queued to abort exactly once.
        {
            ArmadaState st;
            int fake_mission_a = 0;
            CHECK(!host_begin_offer(st, make_offer(200, 10.0), kEpoch));
            CHECK(host_accept(st, 1, 10.0, 600.0));
            CHECK(host_accept(st, 2, 10.0, 600.0));
            st.wave_on = true;
            st.wave_ships = true;
            st.wave_mission = &fake_mission_a;
            st.wave_place = kPlace;
            st.wave_result = 5;
            st.contract.wave = 2;
            st.contract.up = 3;
            st.contract.left = 3;
            CHECK(host_finish(st, true, R_NONE, 20.0, 60.0, kEpoch));
            CHECK(st.pending_aborts.size() == 1 && st.pending_aborts[0].mission == &fake_mission_a &&
                  st.pending_aborts[0].planet == kPlanet && st.pending_aborts[0].epoch == kEpoch);
            CHECK(!st.wave_ships && !st.wave_on && st.wave_mission == nullptr && st.contract.left == 0);

            // Start contract B on the exact same target before pending_aborts drain.
            CHECK(!host_begin_offer(st, make_offer(201, 21.0), kEpoch));
            CHECK(st.pending_aborts.size() == 1 && st.pending_aborts[0].mission == &fake_mission_a);
            CHECK(host_accept(st, 1, 21.0, 600.0));
            CHECK(host_accept(st, 2, 21.0, 600.0));
            CHECK(contract_has_zero_progress(st, true));
            CHECK(host_accept(st, 3, 21.0, 600.0));
            CHECK(st.contract.crew.size() == 3);
            ArmadaStartPacket pkt{};
            CHECK(host_try_delegate(st, 0u, 1, 2, 21.0, pkt));
            CHECK(pkt.cid == 201 && pkt.leader == 1);
        }

        // 3. Regression: delegated wave in A, then A cancels/times out/partner leaves -> B on same target
        // must clear old delegation so 3rd player can join and B sends a fresh START immediately.
        for (uint8_t reason : {R_CANCELLED, R_TIMEOUT, R_LEFT}) {
            ArmadaState st;
            CHECK(!host_begin_offer(st, make_offer(300 + reason, 10.0), kEpoch));
            CHECK(host_accept(st, 1, 10.0, 600.0));
            CHECK(host_accept(st, 2, 10.0, 600.0));
            ArmadaStartPacket pkt_a{};
            CHECK(host_try_delegate(st, 0u, 1, 2, 10.0, pkt_a));
            CHECK(st.remote_leader == 1);

            CHECK(!host_finish(st, false, reason, 15.0, 60.0, kEpoch));
            CHECK(st.remote_leader == 0xFF && st.remote_start_t == 0.0);

            CHECK(!host_begin_offer(st, make_offer(400 + reason, 16.0), kEpoch));
            CHECK(host_accept(st, 1, 16.0, 600.0));
            CHECK(host_accept(st, 2, 16.0, 600.0));
            CHECK(contract_has_zero_progress(st, true));
            CHECK(host_accept(st, 3, 16.0, 600.0));
            CHECK(st.contract.crew.size() == 3);
            ArmadaStartPacket pkt_b{};
            CHECK(host_try_delegate(st, 0u, 1, 2, 16.0, pkt_b));
            CHECK(pkt_b.cid == 400u + reason && pkt_b.leader == 1 && pkt_b.wave == 1);
        }

        // 4. Regression: stale next_wave timer and pending_host_raid from A must not leak into B.
        {
            ArmadaState st;
            CHECK(!host_begin_offer(st, make_offer(500, 10.0), kEpoch));
            CHECK(host_accept(st, 1, 10.0, 600.0));
            CHECK(host_accept(st, 2, 10.0, 600.0));
            st.next_wave = 50.0;
            st.pending_host_raid = {true, kEpoch, 500, kPlace, 2};
            CHECK(!host_finish(st, false, R_CANCELLED, 15.0, 60.0, kEpoch));
            CHECK(!st.pending_host_raid.valid && st.next_wave == 0.0);

            CHECK(!host_begin_offer(st, make_offer(501, 16.0), kEpoch));
            CHECK(host_accept(st, 1, 16.0, 600.0));
            CHECK(host_accept(st, 2, 16.0, 600.0));
            ArmadaStartPacket pkt{};
            CHECK(host_try_delegate(st, 0u, 1, 2, 16.0, pkt));
            CHECK(pkt.cid == 501);
        }

        // 5. Regression + Control: temporary host absence during a live wave must keep wave_mission and
        // ship progress, reject a 4th latecomer, and MUST NOT delegate/restart the live wave while the
        // host's raid mission is still running.
        {
            ArmadaState st;
            int live_mission = 0;
            CHECK(!host_begin_offer(st, make_offer(600, 10.0), kEpoch));
            CHECK(host_accept(st, 0, 10.0, 600.0));
            CHECK(host_accept(st, 1, 10.0, 600.0));
            CHECK(host_accept(st, 2, 10.0, 600.0));
            st.wave_on = true;
            st.wave_ships = true;
            st.wave_mission = &live_mission;
            st.wave_place = kPlace;

            host_leave_target_planet(st, 20.0);
            CHECK(!st.wave_on);
            CHECK(st.wave_mission == &live_mission);
            CHECK(st.wave_ships);
            CHECK(st.pending_aborts.empty());
            CHECK(!contract_has_zero_progress(st, true));
            CHECK(!host_accept(st, 3, 21.0, 600.0));
            CHECK(st.contract.crew.size() == 3);

            // Even after next_wave cooldown passes, guests on site must NOT receive a duplicate START
            // while the host's live raid mission is still active.
            ArmadaStartPacket pkt{};
            CHECK(!host_try_delegate(st, 0u, 1, 2, 30.0, pkt));
            CHECK(st.remote_leader == 0xFF);
        }

        // 6. Control: a genuinely running second contract wave STILL prevents additional sign-ups, and
        // result expiry cleans up finished state without dropping pending aborts.
        {
            ArmadaState st;
            int mission_a = 0;
            CHECK(!host_begin_offer(st, make_offer(700, 10.0), kEpoch));
            CHECK(host_accept(st, 1, 10.0, 600.0));
            CHECK(host_accept(st, 2, 10.0, 600.0));
            st.wave_on = true;
            st.wave_ships = true;
            st.wave_mission = &mission_a;
            CHECK(host_finish(st, true, R_NONE, 15.0, 60.0, kEpoch));
            CHECK(st.pending_aborts.size() == 1);
            CHECK(!expire_finished_contract(st, true, kEpoch));
            CHECK(st.contract.state == S_NONE && !st.wave_ships && st.remote_leader == 0xFF);
            CHECK(st.pending_aborts.size() == 1);

            // Fresh contract B starts and genuinely begins a wave -> guest 3 is rejected.
            CHECK(!host_begin_offer(st, make_offer(701, 80.0), kEpoch));
            CHECK(host_accept(st, 1, 80.0, 600.0));
            CHECK(host_accept(st, 2, 80.0, 600.0));
            ArmadaStartPacket pkt{};
            CHECK(host_try_delegate(st, 0u, 1, 2, 80.0, pkt));
            CHECK(!contract_has_zero_progress(st, true));
            CHECK(!host_accept(st, 3, 81.0, 600.0));
            CHECK(st.contract.crew.size() == 2);
        }
    }
    // BUG-2177: Space Armada guest must validate pending delegated wave launches separately from
    // running waves by world, contract, wave, target, and leader, and recheck at callback execution.
    {
        printf("Space Armada delegated wave pending-launch validation and callback ordering (BUG-2177)\n");
        using namespace spacecontracts;
        constexpr uint32_t kStar = 0x000017u;
        constexpr uint32_t kPlanet = 0x01000017u;
        constexpr uint32_t kOtherPlanet = 0x01000022u;
        constexpr uint32_t kPlace = 0x40000000u | kPlanet;
        constexpr uint32_t kEpoch = 9u;

        auto make_active = [&](uint32_t id, uint8_t wave = 1, uint32_t planet = kPlanet,
                               std::vector<uint8_t> crew = {1, 2}, uint8_t state = S_ACTIVE) {
            Contract c;
            c.id = id;
            c.type = T_ARMADA;
            c.state = state;
            c.needed = 2;
            c.deadline = 220.0;
            c.crew = std::move(crew);
            c.targets.push_back({kStar, 0, planet});
            c.wave = wave;
            c.waves = 2;
            return c;
        };

        // Round-trip K_STATE through the real wire::space_contracts::State codec.
        auto wire_roundtrip_state = [](const Contract& src, double now) {
            wire::space_contracts::State wmsg;
            wmsg.id = src.id;
            wmsg.type = src.type;
            wmsg.state = src.state;
            wmsg.reason = src.reason;
            wmsg.needed = src.needed;
            wmsg.money = src.money;
            wmsg.tool = src.tool;
            wmsg.secs = (uint32_t)std::max(0, (int)std::ceil(src.deadline - now));
            wmsg.crew = src.crew;
            for (const auto& tg : src.targets)
                wmsg.targets.push_back({tg.star, tg.done, tg.planet});
            wmsg.wave = src.wave;
            wmsg.waves = src.waves;
            wmsg.left = src.left;
            wmsg.up = src.up;
            net::Writer w;
            wmsg.write(w);
            wire::space_contracts::State rmsg;
            net::Reader r(w.data.data(), w.data.size());
            CHECK(rmsg.read(r) && r.ok());
            Contract out;
            out.id = rmsg.id;
            out.type = rmsg.type;
            out.state = rmsg.state;
            out.reason = rmsg.reason;
            out.needed = rmsg.needed;
            out.money = rmsg.money;
            out.tool = rmsg.tool;
            out.deadline = now + rmsg.secs;
            out.crew = std::move(rmsg.crew);
            for (const auto& tg : rmsg.targets)
                out.targets.push_back({tg.star, tg.done, tg.planet});
            out.wave = rmsg.wave;
            out.waves = rmsg.waves;
            out.left = rmsg.left;
            out.up = rmsg.up;
            return out;
        };

        struct GuestNode {
            uint8_t id = 1;
            uint32_t epoch = kEpoch;
            bool in_space = true;
            bool connected = true;
            uint32_t place = kPlace;
            uint32_t host_place = 0;
            bool raid_succeeds = true;
            bool callback_queued = false;
            int raids = 0;
            int left_reports = 0;
            int fake_mission = 0;
            ArmadaState st;

            void recv_state(const Contract& c) { guest_on_state_snapshot(st, c, epoch, id); }

            void recv_start(const ArmadaStartPacket& pkt)
            {
                bool aborted = false;
                auto act = guest_on_armada_start(st, pkt, epoch, id, in_space, place, host_place, aborted);
                if (act == GuestStartAction::ReportLeft)
                    left_reports++;
                else if (act == GuestStartAction::QueueCallback)
                    callback_queued = true;
            }

            void recv_cancel(uint32_t cid, uint8_t leader, uint8_t wave)
            {
                guest_on_armada_cancel(st, cid, leader, wave, epoch, id);
            }

            void flush(double now)
            {
                if (!callback_queued)
                    return;
                callback_queued = false;
                PendingGuestArmada pa;
                auto act = guest_prepare_pending_start(st, false, connected, epoch, id, in_space, place, host_place,
                                                       pa);
                if (act == GuestFlushAction::None)
                    return;
                if (act == GuestFlushAction::ReportLeft) {
                    left_reports++;
                    return;
                }
                if (raid_succeeds) {
                    raids++;
                    st.wave_mission = &fake_mission;
                    guest_commit_started_wave(st, pa, now);
                } else {
                    left_reports++;
                }
            }
        };

        // 1. Control: START -> flush -> matching K_STATE produces 1 raid and stays active on repeat K_STATE.
        {
            ArmadaState host_st;
            host_st.contract = make_active(17);
            ArmadaStartPacket pkt{};
            CHECK(host_try_delegate(host_st, 0u, 1, 2, 35.0, pkt));
            Contract snap = wire_roundtrip_state(host_st.contract, 35.0);

            GuestNode g1;
            g1.st.contract = make_active(17);
            g1.recv_start(pkt);
            CHECK(g1.st.pending_armada.valid && g1.callback_queued);
            g1.flush(35.0);
            CHECK(g1.raids == 1 && g1.st.guest_wave_on && g1.st.guest_wave_cid == 17 && g1.left_reports == 0);
            g1.recv_state(snap);
            g1.recv_state(snap);
            CHECK(g1.raids == 1 && g1.st.guest_wave_on && g1.st.pending_aborts.empty());
        }

        // 2. Regression (Order A): Host sends START + matching K_STATE + repeat K_STATE before callback
        // flushes -> pending launch survives matching states, flushes into 1 raid, no duplicate on repeat.
        {
            ArmadaState host_st;
            host_st.contract = make_active(17);
            ArmadaStartPacket pkt{};
            CHECK(host_try_delegate(host_st, 0u, 1, 2, 35.0, pkt));
            Contract snap = wire_roundtrip_state(host_st.contract, 35.0);

            GuestNode g1;
            g1.st.contract = make_active(17);
            g1.recv_start(pkt);
            g1.recv_state(snap);
            CHECK(g1.st.pending_armada.valid);
            g1.recv_state(snap);
            CHECK(g1.st.pending_armada.valid);
            g1.flush(35.0);
            CHECK(g1.raids == 1 && g1.st.guest_wave_on && g1.st.guest_wave_cid == 17 && g1.left_reports == 0);

            // Repeat K_STATE and duplicate START after launch must not spawn a second raid.
            g1.recv_state(snap);
            g1.recv_start(pkt);
            g1.flush(36.0);
            CHECK(g1.raids == 1 && g1.st.guest_wave_on && g1.st.pending_aborts.empty());
        }

        // 3. Regression (Order B): matching K_STATE -> START -> repeat K_STATE -> flush produces 1 raid.
        {
            ArmadaState host_st;
            host_st.contract = make_active(18);
            ArmadaStartPacket pkt{};
            CHECK(host_try_delegate(host_st, 0u, 1, 2, 40.0, pkt));
            Contract snap = wire_roundtrip_state(host_st.contract, 40.0);

            GuestNode g1;
            g1.st.contract = make_active(18, 0, kPlanet, {1}, S_OFFERED);
            g1.recv_state(snap);
            g1.recv_start(pkt);
            CHECK(g1.st.pending_armada.valid && g1.callback_queued);
            g1.recv_state(snap);
            CHECK(g1.st.pending_armada.valid);
            g1.flush(40.0);
            CHECK(g1.raids == 1 && g1.st.guest_wave_on && g1.st.guest_wave_cid == 18 && g1.left_reports == 0);
        }

        // 4. Two on-site guests: both receive START + K_STATE in one batch; only selected leader launches.
        {
            ArmadaState host_st;
            host_st.contract = make_active(19);
            ArmadaStartPacket pkt{};
            CHECK(host_try_delegate(host_st, 0u, 1, 2, 45.0, pkt));
            Contract snap = wire_roundtrip_state(host_st.contract, 45.0);

            GuestNode g1{1}, g2{2};
            g1.st.contract = snap;
            g2.st.contract = snap;
            g1.recv_start(pkt);
            g1.recv_state(snap);
            g2.recv_start(pkt);
            g2.recv_state(snap);
            g1.flush(45.0);
            g2.flush(45.0);
            CHECK(g1.raids == 1 && g1.st.guest_wave_on && g1.left_reports == 0);
            CHECK(g2.raids == 0 && !g2.st.guest_wave_on && !g2.st.pending_armada.valid && g2.left_reports == 0);
        }

        // 5. Takeover cases: (a) Host CANCEL before flush, (b) Host arrives on planet before flush,
        // (c) Host reassigns START to Guest 2 before Guest 1 flushes, (d) Host CANCEL after flush.
        {
            // 5a: op 3 CANCEL before flush cancels pending launch cleanly.
            GuestNode g1{1};
            Contract c = make_active(20);
            g1.st.contract = c;
            g1.recv_start({20, 1, kPlanet, 1, 2});
            g1.recv_state(c);
            g1.recv_cancel(20, 1, 1);
            CHECK(!g1.st.pending_armada.valid);
            g1.flush(50.0);
            CHECK(g1.raids == 0 && !g1.st.guest_wave_on);

            // 5b: Host arrives on target planet before callback executes -> no raid, reports left/status=3.
            GuestNode g1b{1};
            g1b.st.contract = c;
            g1b.recv_start({20, 1, kPlanet, 1, 2});
            g1b.recv_state(c);
            g1b.host_place = kPlace;
            g1b.flush(50.0);
            CHECK(g1b.raids == 0 && !g1b.st.guest_wave_on && g1b.left_reports == 1);

            // 5c: Re-delegation to Guest 2 cancels Guest 1's pending launch before flush.
            GuestNode g1c{1}, g2c{2};
            g1c.st.contract = c;
            g2c.st.contract = c;
            g1c.recv_start({20, 1, kPlanet, 1, 2});
            g1c.recv_state(c);
            CHECK(g1c.st.pending_armada.valid);
            g1c.recv_start({20, 2, kPlanet, 1, 2});
            g2c.recv_start({20, 2, kPlanet, 1, 2});
            g2c.recv_state(c);
            CHECK(!g1c.st.pending_armada.valid);
            g1c.flush(50.0);
            g2c.flush(50.0);
            CHECK(g1c.raids == 0 && !g1c.st.guest_wave_on);
            CHECK(g2c.raids == 1 && g2c.st.guest_wave_on);

            // 5d: op 3 CANCEL after flush aborts running wave mission once.
            g2c.recv_cancel(20, 2, 1);
            CHECK(!g2c.st.guest_wave_on && g2c.st.pending_aborts.size() == 1 &&
                  g2c.st.pending_aborts[0].mission == &g2c.fake_mission);
        }

        // 6. Failure, contract replacement, wave/target/crew mismatch, raid start failure, and departure.
        {
            Contract c = make_active(21);
            // 6a: FAILED state cancels pending launch.
            GuestNode ga{1};
            ga.st.contract = c;
            ga.recv_start({21, 1, kPlanet, 1, 2});
            ga.recv_state(make_active(21, 1, kPlanet, {1, 2}, S_FAILED));
            CHECK(!ga.st.pending_armada.valid);
            ga.flush(60.0);
            CHECK(ga.raids == 0 && ga.left_reports == 0);

            // 6b: Replaced contract ID cancels pending launch.
            GuestNode gb{1};
            gb.st.contract = c;
            gb.recv_start({21, 1, kPlanet, 1, 2});
            gb.recv_state(make_active(22));
            CHECK(!gb.st.pending_armada.valid);
            gb.flush(60.0);
            CHECK(gb.raids == 0);

            // 6c: Wave mismatch cancels pending launch.
            GuestNode gc{1};
            gc.st.contract = c;
            gc.recv_start({21, 1, kPlanet, 1, 2});
            gc.recv_state(make_active(21, 2));
            CHECK(!gc.st.pending_armada.valid);
            gc.flush(60.0);
            CHECK(gc.raids == 0);

            // 6d: Target planet mismatch cancels pending launch.
            GuestNode gd{1};
            gd.st.contract = c;
            gd.recv_start({21, 1, kPlanet, 1, 2});
            gd.recv_state(make_active(21, 1, kOtherPlanet));
            CHECK(!gd.st.pending_armada.valid);
            gd.flush(60.0);
            CHECK(gd.raids == 0);

            // 6e: Leader removed from crew cancels pending launch.
            GuestNode ge{1};
            ge.st.contract = c;
            ge.recv_start({21, 1, kPlanet, 1, 2});
            ge.recv_state(make_active(21, 1, kPlanet, {2, 3}));
            CHECK(!ge.st.pending_armada.valid);
            ge.flush(60.0);
            CHECK(ge.raids == 0);

            // 6f: Native start_raid() failure reports status=3 once (BUG-1733 control).
            GuestNode gf{1};
            gf.st.contract = c;
            gf.raid_succeeds = false;
            gf.recv_start({21, 1, kPlanet, 1, 2});
            gf.recv_state(c);
            gf.flush(60.0);
            CHECK(gf.raids == 0 && !gf.st.guest_wave_on && gf.left_reports == 1);

            // 6g: Guest leaves target planet before callback executes -> no raid, reports status=3 once.
            GuestNode gg{1};
            gg.st.contract = c;
            gg.recv_start({21, 1, kPlanet, 1, 2});
            gg.recv_state(c);
            gg.place = 0u;
            gg.flush(60.0);
            CHECK(gg.raids == 0 && !gg.st.guest_wave_on && gg.left_reports == 1);
        }

        // 7. World replacement: epoch advances before flush or before state refresh -> no raid, no status.
        {
            Contract c = make_active(25);
            GuestNode g1{1};
            g1.st.contract = c;
            g1.recv_start({25, 1, kPlanet, 1, 2});
            g1.recv_state(c);
            CHECK(g1.st.pending_armada.valid);
            g1.epoch = kEpoch + 1u;
            g1.flush(70.0);
            CHECK(g1.raids == 0 && !g1.st.guest_wave_on && g1.left_reports == 0);

            // Also verify matching state arriving after world replacement invalidates old pending launch.
            GuestNode g2{1};
            g2.st.contract = c;
            g2.recv_start({25, 1, kPlanet, 1, 2});
            g2.epoch = kEpoch + 1u;
            g2.recv_state(c);
            CHECK(!g2.st.pending_armada.valid);
            g2.flush(70.0);
            CHECK(g2.raids == 0 && !g2.st.guest_wave_on && g2.left_reports == 0);
        }
    }
    // BUG-2206: Space finale must keep an earned Together Staff of Life gift as an obligation of the
    // recipient's world when the only Core visitor departs during cargo restoration or cinematic/UI
    // busyness, consume it only on confirmed tool flag, and reject slot reuse, world replacement,
    // solo Space saves, and Rivals mode.
    {
        printf("Space finale pending Staff of Life across visitor departure (BUG-2206)\n");
        using namespace spacefinale;
        struct FinaleRecipient {
            uint8_t my_id = 2;
            uint32_t epoch = 5;
            bool is_rivals = false;
            bool in_space = true;
            bool has_player = true;
            bool has_msg_mgr = true;
            bool has_entered_flag = false;
            bool has_core_tools = false;
            bool local_entered = false;
            bool busy = false;
            int context = 1;
            bool enter_pending = false;
            bool hold_grants = false;
            bool solo_other_save = false;
            bool msg_sets_flag = true;
            bool callback_queued = false;
            int tool_messages = 0;
            int achievements = 0;
            std::string last_from;
            CoreRewardState st;

            void recv_core_entry(uint8_t peer_id, const std::string& name)
            {
                if (solo_other_save) {
                    if (!has_entered_flag)
                        st.reward_other_save++;
                    return;
                }
                on_partner_core_entry(st, peer_id, name, epoch, is_rivals, solo_other_save, has_entered_flag,
                                      has_core_tools);
            }

            void peer_leaves(uint8_t peer_id) { forget_peer(st, peer_id); }

            void tick_once(double now)
            {
                RewardTickInput in;
                in.now = now;
                in.world_epoch = epoch;
                in.my_id = my_id;
                in.is_rivals = is_rivals;
                in.in_space = in_space;
                in.has_staff_flag = has_core_tools;
                in.has_entered_flag = has_entered_flag;
                in.local_entered_this_session = local_entered;
                in.busy = busy;
                in.context = context;
                in.enter_pending = enter_pending;
                in.hold_grants = hold_grants;
                in.gate_solo_save = true;
                in.solo_other_save = solo_other_save;
                std::string from;
                if (evaluate_reward_tick(st, in, from))
                    callback_queued = true;
            }

            void flush()
            {
                if (!callback_queued)
                    return;
                callback_queued = false;
                GiveRewardInput in;
                in.world_epoch = epoch;
                in.in_space = in_space;
                in.has_player = has_player;
                in.is_rivals = is_rivals;
                in.busy = busy;
                in.context = context;
                in.gate_solo_save = true;
                in.solo_other_save = solo_other_save;
                in.hold_grants = hold_grants;
                in.has_core_tools = has_core_tools;
                in.has_msg_mgr = has_msg_mgr;
                auto act = begin_give_reward(st, in);
                if (act != GiveRewardAction::SendToolMessage)
                    return;
                tool_messages++;
                achievements++;
                last_from = st.reward_from;
                if (msg_sets_flag)
                    has_core_tools = true;
                finish_give_reward(st, has_core_tools);
            }

            void run_ticks(int from_t, int to_t)
            {
                for (int t = from_t; t <= to_t; ++t) {
                    tick_once((double)t);
                    flush();
                }
            }
        };

        // 1. Control: ready immediately -> 1 tool message, 1 achievement, consumed cleanly.
        {
            FinaleRecipient r;
            r.recv_core_entry(1, "Visitor");
            r.run_ticks(10, 50);
            CHECK(r.tool_messages == 1 && r.achievements == 1 && r.has_core_tools && !r.st.pending_gift.active);
            CHECK(r.last_from == "Visitor");
        }

        // 2. Control: cargo restore with visitor still present -> 0 early, 1 grant after restore ends.
        {
            FinaleRecipient r;
            r.hold_grants = true;
            r.recv_core_entry(1, "Visitor");
            r.tick_once(10.0);
            r.flush();
            CHECK(r.tool_messages == 0);
            r.hold_grants = false;
            r.run_ticks(11, 50);
            CHECK(r.tool_messages == 1 && r.achievements == 1 && r.has_core_tools && !r.st.pending_gift.active);
        }

        // 3. Regression: 3-player Together, only Core visitor leaves during cargo restoration ->
        // remaining player receives Staff of Life and Achievement 42 exactly once when restore finishes.
        {
            FinaleRecipient r;
            r.hold_grants = true;
            r.recv_core_entry(1, "Visitor");
            CHECK(r.st.pending_gift.active && r.st.pending_gift.world_epoch == 5);
            r.tick_once(10.0);
            r.flush();
            CHECK(r.tool_messages == 0);
            r.peer_leaves(1);
            CHECK(r.st.reached_by.empty());
            CHECK(r.st.pending_gift.active);
            r.hold_grants = false;
            r.run_ticks(11, 50);
            CHECK(r.tool_messages == 1 && r.achievements == 1 && r.has_core_tools);
            CHECK(!r.st.pending_gift.active && r.last_from == "Visitor");
        }

        // 4. Regression: only Core visitor leaves while cinematic/UI is active (busy=true) ->
        // remaining player receives Staff of Life once when cinematic ends.
        {
            FinaleRecipient r;
            r.busy = true;
            r.recv_core_entry(1, "Visitor");
            r.tick_once(10.0);
            r.flush();
            CHECK(r.tool_messages == 0);
            r.peer_leaves(1);
            CHECK(r.st.reached_by.empty());
            r.busy = false;
            r.run_ticks(11, 50);
            CHECK(r.tool_messages == 1 && r.achievements == 1 && r.has_core_tools);
            CHECK(!r.st.pending_gift.active && r.last_from == "Visitor");
        }

        // 5. Regression: unconfirmed tool flag keeps obligation alive for retry; consumed once confirmed.
        {
            FinaleRecipient r;
            r.hold_grants = true;
            r.msg_sets_flag = false;
            r.recv_core_entry(1, "Visitor");
            r.tick_once(10.0);
            r.flush();
            r.peer_leaves(1);
            r.hold_grants = false;
            r.tick_once(13.0);
            r.flush();
            CHECK(r.tool_messages == 1 && !r.has_core_tools && r.st.reward_fails == 1 && r.st.pending_gift.active);
            r.msg_sets_flag = true;
            r.run_ticks(14, 50);
            CHECK(r.tool_messages == 2 && r.has_core_tools && r.st.rewards == 1 && !r.st.pending_gift.active);
        }

        // 6. Slot reuse isolation: Visitor leaves slot 1, Newcomer joins slot 1.
        // Recipient does not retain departed slot 1 in reached_by and gets gift once crediting Visitor;
        // Newcomer in reused slot 1 receives nothing from departed Visitor.
        {
            FinaleRecipient recipient;
            recipient.hold_grants = true;
            recipient.recv_core_entry(1, "Visitor");
            recipient.peer_leaves(1);
            CHECK(recipient.st.reached_by.count(1) == 0);
            recipient.hold_grants = false;
            recipient.run_ticks(11, 50);
            CHECK(recipient.tool_messages == 1 && recipient.last_from == "Visitor" && !recipient.st.pending_gift.active);
            CHECK(recipient.st.reached_by.count(1) == 0);

            FinaleRecipient newcomer;
            newcomer.my_id = 1;
            newcomer.run_ticks(11, 50);
            CHECK(newcomer.tool_messages == 0 && !newcomer.has_core_tools && !newcomer.st.pending_gift.active);
        }

        // 7. World replacement invalidates the pending gift (both via hook and via epoch mismatch before callback).
        {
            FinaleRecipient r1;
            r1.hold_grants = true;
            r1.recv_core_entry(1, "Visitor");
            r1.peer_leaves(1);
            r1.epoch = 6;
            r1.hold_grants = false;
            r1.run_ticks(11, 50);
            CHECK(r1.tool_messages == 0 && !r1.has_core_tools && !r1.st.pending_gift.active);

            // World replaced AFTER reward_tick scheduled give_reward but BEFORE callback executes.
            FinaleRecipient r2;
            r2.recv_core_entry(1, "Visitor");
            r2.tick_once(10.0);
            CHECK(r2.callback_queued);
            r2.epoch = 6;
            r2.flush();
            CHECK(r2.tool_messages == 0 && !r2.has_core_tools && !r2.st.pending_gift.active);
        }

        // 8. Controls: solo Space save and Space Rivals mode never grant shared Staff of Life.
        {
            FinaleRecipient solo;
            solo.solo_other_save = true;
            solo.recv_core_entry(1, "Visitor");
            solo.run_ticks(10, 50);
            CHECK(solo.tool_messages == 0 && !solo.has_core_tools && !solo.st.pending_gift.active);
            CHECK(solo.st.reward_other_save == 1);

            // Switching to solo save before deferred callback executes also blocks grant.
            FinaleRecipient solo_late;
            solo_late.recv_core_entry(1, "Visitor");
            solo_late.tick_once(10.0);
            solo_late.solo_other_save = true;
            solo_late.flush();
            CHECK(solo_late.tool_messages == 0 && !solo_late.has_core_tools);

            // Space Rivals mode: no Together gift obligation and 0 Staff grants across 40 ticks.
            FinaleRecipient rivals_r;
            rivals_r.is_rivals = true;
            rivals_r.recv_core_entry(1, "Visitor");
            rivals_r.run_ticks(10, 50);
            CHECK(rivals_r.tool_messages == 0 && !rivals_r.has_core_tools && !rivals_r.st.pending_gift.active);

            // Mode switch from Together to Rivals while gift is pending cancels/suppresses grant.
            FinaleRecipient flipped;
            flipped.hold_grants = true;
            flipped.recv_core_entry(1, "Visitor");
            flipped.peer_leaves(1);
            flipped.is_rivals = true;
            flipped.hold_grants = false;
            flipped.run_ticks(11, 50);
            CHECK(flipped.tool_messages == 0 && !flipped.has_core_tools && !flipped.st.pending_gift.active);
        }
    }
    // BUG-2132: Space keep-colony restore must partition tagged batches by whole star, freeze batch
    // membership/tags/retries, protect unresolved claims, and reject takeovers with unrelated NPC colonies.
    {
        printf("Space kept restore whole-star batch partitioning (BUG-2132)\n");
        using Ids = std::vector<uint32_t>;
        using H = spacelogic::HostKeptTransfer;
        using G = spacelogic::GuestRestoreState;
        using Cities = spacelogic::ColonyLayoutCache;
        using HS = spacekept::KeptStore<Ids>;
        namespace wsm = wire::space_map;

        const std::string key = "s:0000000000002132";
        const std::string slot = "game2/star_split.spo";
        const uint32_t A = 0x0100a500u;
        const uint32_t B = 0x0200a500u;
        const uint32_t Z = 0x0300a500u;
        auto encode_ids = [](const Ids& v) {
            pstore::Out o;
            for (uint32_t n : v)
                o.u32(n);
            return o.d;
        };
        auto roundtrip = [&](HS& hs, Cities& cities, pstore::Store& live) -> std::pair<size_t, size_t> {
            auto res = spacelogic::stage_commit_space_colonies(live, hs, cities, encode_ids, 1234,
                                                               pstore::kMaxRecordBytes);
            CHECK(res.ok());
            pstore::Store reload;
            CHECK(reload.parse(live.text(), slot) == pstore::Parsed::Ok);
            const auto* r = reload.get(key, "space.colonies");
            size_t n = r ? r->data.size() / 4 : 0;
            std::map<uint32_t, std::vector<uint8_t>> layouts;
            for (size_t pi = 0; pi < spacelogic::kCityStoreMaxParts; pi++) {
                const auto* rec = reload.get(key, spacelogic::city_record_name(pi));
                if (rec)
                    spacelogic::unpack_city_record(rec->data, wsm::kBlobMax, layouts);
            }
            return {n, layouts.size()};
        };

        auto run_case = [&](size_t idx_a, size_t idx_b, bool tagged, bool has_non_guest, bool force_wait,
                            bool trigger_retry, size_t expect_after, size_t expect_failed, size_t expect_batches) {
            Ids roster(201);
            for (size_t i = 0; i < roster.size(); i++)
                roster[i] = (uint32_t)(i + 1u);
            roster[idx_a] = A;
            roster[idx_b] = B;

            HS store;
            store.put(key, roster);
            auto& entry = store.bind(key, 1u, "Guest", true);
            Cities cities;
            for (uint32_t id : roster) {
                wsm::City c;
                c.name = "City" + std::to_string(id);
                CHECK(cities.admit(key, id, spaceallies::put_cities_v2({c}, {}, true), false, &entry.value,
                                   wsm::kBlobMax));
            }
            pstore::Store disk;
            disk.reset(slot);
            auto before = roundtrip(store, cities, disk);
            CHECK(before.first == 201u && before.second == 201u);

            H h;
            G g;
            g.sync_scope(1u, 1u, slot);
            H::OutBatch b;
            CHECK(h.begin_transfer(key, 1u, 1u, slot, roster, tagged, 0.0, b) == H::BeginOutcome::SentBatch);
            store.begin(entry, 0.0);

            bool npc = true;
            size_t nbad = 0;
            size_t npack = 0;
            bool wait = force_wait;
            double now = 0.0;
            for (;;) {
                npack++;
                wsm::Kept m;
                m.to = b.to;
                m.planets = b.planets;
                m.has_tag = b.has_tag;
                m.transfer_id = b.transfer_id;
                m.batch_index = b.batch_index;
                m.total_batches = b.total_batches;
                m.allow_legacy_250 = b.allow_legacy_250;
                net::Writer w;
                m.write(w);
                net::Reader rd(w.data.data(), w.data.size());
                wsm::Kept p;
                CHECK(p.read(rd) && rd.left() == 0);
                CHECK(p.has_tag == tagged);

                G::CompletedReply reply;
                CHECK(g.on_kept_request({p.has_tag, p.transfer_id, p.batch_index, p.total_batches}, p.planets,
                                        now + 0.1, 2.5, reply) == G::AcceptResult::Started);

                auto colonize = [&](uint32_t id, const std::set<uint32_t>& batch) -> std::string {
                    if (wait && id == B)
                        return "wait";
                    if ((id != A && id != B) || !npc)
                        return "";
                    unsigned other_npc = 0;
                    for (uint32_t tech5 : {A, B, Z}) {
                        if (tech5 == Z && !has_non_guest)
                            continue;
                        if (id == tech5 || batch.count(tech5))
                            continue;
                        other_npc++;
                    }
                    if (!spaceallies::should_allow_npc_star_takeover(other_npc))
                        return "another empire has other colonies in this star system";
                    npc = false;
                    return "";
                };
                auto step = [&]() {
                    return g.step(colonize, [](uint32_t) { return std::string{}; }, [](uint32_t) {},
                                  [&](uint32_t, const std::string&) { nbad++; }, reply);
                };
                if (!step()) {
                    CHECK(wait);
                    CHECK(h.is_protected(key));
                    CHECK(!store.keep(entry, {}));
                    CHECK(roundtrip(store, cities, disk) == before);
                    if (trigger_retry) {
                        now += H::kRetryInterval + 0.2;
                        H::OutBatch resent;
                        int resent_n = 0;
                        h.tick_retries(
                            now, [](uint8_t) { return true; },
                            [&](const std::string&, const H::OutBatch& rp) {
                                resent = rp;
                                resent_n++;
                            },
                            [](const std::string&, const H::Active&) { CHECK(false); });
                        CHECK(resent_n == 1);
                        CHECK(resent.planets == b.planets);
                        CHECK(resent.has_tag == b.has_tag && resent.transfer_id == b.transfer_id &&
                              resent.batch_index == b.batch_index && resent.total_batches == b.total_batches);
                        G::CompletedReply dup_unused;
                        CHECK(g.on_kept_request({resent.has_tag, resent.transfer_id, resent.batch_index,
                                                 resent.total_batches},
                                                resent.planets, now, 2.5, dup_unused) ==
                              G::AcceptResult::SuppressActiveDup);
                    }
                    wait = false;
                    CHECK(step());
                }

                wsm::KeptDone m2;
                m2.has_tag = reply.key.tagged;
                m2.transfer_id = reply.key.transfer_id;
                m2.batch_index = reply.key.batch_index;
                m2.total_batches = reply.key.total_batches;
                m2.failed = reply.failed;
                net::Writer w2;
                m2.write(w2);
                net::Reader rd2(w2.data.data(), w2.data.size());
                wsm::KeptDone d;
                CHECK(d.read(rd2) && rd2.left() == 0);

                H::OutBatch next;
                std::string who;
                Ids final_roster;
                now += 1.0;
                auto outcome = h.on_kept_done(1u, 1u, slot, d.has_tag, d.transfer_id, d.batch_index, d.total_batches,
                                              d.failed, now, who, next, final_roster);
                if (outcome == H::DoneOutcome::SentNextBatch) {
                    b = std::move(next);
                    continue;
                }
                CHECK(outcome == H::DoneOutcome::Completed);
                CHECK(!h.is_protected(key));
                CHECK(who == key);
                auto* e = store.done(1u, 0, false);
                CHECK(e != nullptr);
                e->value = std::move(final_roster);
                e->have = true;
                cities.reconcile_roster(who, e->value);
                break;
            }
            auto after = roundtrip(store, cities, disk);
            auto after2 = roundtrip(store, cities, disk);
            CHECK(after == after2);
            CHECK(npack == expect_batches);
            CHECK(nbad == expect_failed);
            CHECK(after.first == expect_after && after.second == expect_after);
        };

        // 199/200 (1-based) tagged: both survive (201/201)
        run_case(198, 199, true, false, false, false, 201u, 0u, 2u);
        // 200/201 (1-based) tagged: must NOT split star across batches -> both survive (201/201)
        run_case(199, 200, true, false, false, false, 201u, 0u, 2u);
        // Non-adjacent siblings (1st and 201st) tagged: grouped onto one star -> both survive (201/201)
        run_case(0, 200, true, false, false, false, 201u, 0u, 2u);
        // Legacy untagged single-packet format (200/201): 1 batch, all 201 survive
        run_case(199, 200, false, false, false, false, 201u, 0u, 1u);
        // Control: unrelated third NPC colony on the same star still prevents takeover (199/199)
        run_case(198, 199, true, true, false, false, 199u, 2u, 2u);
        run_case(199, 200, true, true, false, false, 199u, 2u, 2u);
        // Wait + retry at boundary 200/201: frozen batch membership/tags/retry and protected unresolved claims
        run_case(199, 200, true, false, true, true, 201u, 0u, 2u);

        // Exact frozen batch partition shape at boundary 200/201: batch 0 = 199, batch 1 = {A, B}
        {
            Ids roster(201);
            for (size_t i = 0; i < roster.size(); i++)
                roster[i] = (uint32_t)(i + 1u);
            roster[199] = A;
            roster[200] = B;
            auto part = spacelogic::partition_kept_batches_by_star(roster, spacelogic::kKeptBatchMax);
            CHECK(part.ok && part.batches.size() == 2u);
            CHECK(part.batches[0].size() == 199u && part.batches[1] == Ids({A, B}));
        }

        // Oversize single-star group (> 200 distinct planets on one star):
        // - Tagged 1.14 peer: explicitly blocked, full roster + layouts protected on host, no partial overwrite
        // - Legacy <= 1.13 peer (<= 250): single untagged packet carries the whole star without splitting
        {
            const uint32_t big_star = 0x0000BEEFu;
            Ids oversize(201);
            for (uint32_t i = 0; i < 201u; i++)
                oversize[i] = ((i + 1u) << 24) | big_star;
            Ids oversize_mixed = oversize;
            oversize_mixed.push_back(0x01001234u);
            oversize_mixed.push_back(0x02001234u);

            auto part_bad = spacelogic::partition_kept_batches_by_star(oversize_mixed, spacelogic::kKeptBatchMax);
            CHECK(!part_bad.ok && part_bad.oversize_star == big_star && part_bad.oversize_count == 201u);

            HS store;
            store.put(key, oversize_mixed);
            auto& entry = store.bind(key, 1u, "Guest", true);
            Cities cities;
            for (uint32_t id : oversize_mixed) {
                wsm::City c;
                c.name = "Big" + std::to_string(id >> 24);
                CHECK(cities.admit(key, id, spaceallies::put_cities_v2({c}, {}, true), false, &entry.value,
                                   wsm::kBlobMax));
            }
            pstore::Store disk;
            disk.reset(slot);
            auto before = roundtrip(store, cities, disk);
            CHECK(before.first == 203u && before.second == 203u);

            H h;
            H::OutBatch pkt, next;
            CHECK(h.begin_transfer(key, 1u, 1u, slot, entry.value, true, 0.0, pkt) ==
                  H::BeginOutcome::BlockedOversizeGroup);
            store.begin(entry, 0.0);
            CHECK(h.is_protected(key) && h.find(key)->mode == H::Mode::BlockedOversizeGroup);
            CHECK(h.find(key)->oversize_star == big_star && h.find(key)->oversize_count == 201u);
            CHECK(!store.keep(entry, {0x01001234u}));
            // Retries do not emit or time out a BlockedOversizeGroup entry; stray done replies are ignored.
            h.tick_retries(
                100.0, [](uint8_t) { return true; },
                [](const std::string&, const H::OutBatch&) { CHECK(false); },
                [](const std::string&, const H::Active&) { CHECK(false); });
            std::string who;
            Ids fin;
            CHECK(h.on_kept_done(1u, 1u, slot, true, h.find(key)->transfer_id, 0, 1, {}, 101.0, who, next, fin) ==
                  H::DoneOutcome::Ignored);
            CHECK(h.is_protected(key));
            CHECK(roundtrip(store, cities, disk) == before);

            // Legacy <= 1.13 peer with 201 planets on one star fits in LegacySingle250 without splitting!
            H h_leg;
            H::OutBatch lpkt;
            CHECK(h_leg.begin_transfer(key, 1u, 1u, slot, oversize, false, 0.0, lpkt) == H::BeginOutcome::SentBatch);
            CHECK(!lpkt.has_tag && lpkt.allow_legacy_250 && lpkt.planets.size() == 201u);
            CHECK(h_leg.on_kept_done(1u, 1u, slot, false, 0, 0, 0, {}, 1.0, who, next, fin) ==
                  H::DoneOutcome::Completed);
            CHECK(fin.size() == 201u && !h_leg.is_protected(key));
        }
    }
    // BUG-2133: Separate retry expiry from abandonment so exact late tagged/untagged replies and
    // explicit protected resync recover cleanly while stale/wrong-tag/old-connection replies stay rejected.
    {
        printf("Space kept restore late reply & recovery after retry expiry (BUG-2133)\n");
        using Ids = std::vector<uint32_t>;
        using H = spacelogic::HostKeptTransfer;
        using G = spacelogic::GuestRestoreState;
        using Cities = spacelogic::ColonyLayoutCache;
        using HS = spacekept::KeptStore<Ids>;
        namespace wsm = wire::space_map;

        const std::string key = "s:0000000000002133";
        const std::string slot = "game2/late_reply.spo";
        auto encode_ids = [](const Ids& v) {
            pstore::Out o;
            for (uint32_t n : v)
                o.u32(n);
            return o.d;
        };
        auto roundtrip = [&](HS& hs, Cities& cities, pstore::Store& live) -> std::pair<size_t, size_t> {
            auto res = spacelogic::stage_commit_space_colonies(live, hs, cities, encode_ids, 1234,
                                                               pstore::kMaxRecordBytes);
            CHECK(res.ok());
            pstore::Store reload;
            CHECK(reload.parse(live.text(), slot) == pstore::Parsed::Ok);
            const auto* r = reload.get(key, "space.colonies");
            size_t n = r ? r->data.size() / 4 : 0;
            std::map<uint32_t, std::vector<uint8_t>> layouts;
            for (size_t pi = 0; pi < spacelogic::kCityStoreMaxParts; pi++) {
                const auto* rec = reload.get(key, spacelogic::city_record_name(pi));
                if (rec)
                    spacelogic::unpack_city_record(rec->data, wsm::kBlobMax, layouts);
            }
            return {n, layouts.size()};
        };

        auto run_delayed = [&](unsigned intervals, bool tagged, bool correct_tag, size_t expect_after,
                               bool expect_accepted) {
            HS hs;
            hs.put(key, {10u});
            auto& e = hs.bind(key, 1u, "Guest", true);
            Cities cities;
            wsm::City c;
            c.name = "City10";
            auto blob = spaceallies::put_cities_v2({c}, {}, true);
            CHECK(cities.admit(key, 10u, blob, false, &e.value, wsm::kBlobMax));
            pstore::Store disk;
            disk.reset(slot);
            const auto before = roundtrip(hs, cities, disk);
            CHECK(before.first == 1u && before.second == 1u);

            H h;
            G g;
            g.sync_scope(1u, 1u, slot);
            H::OutBatch b;
            CHECK(h.begin_transfer(key, 1u, 1u, slot, e.value, tagged, 0.0, b) == H::BeginOutcome::SentBatch);
            hs.begin(e, 0.0);
            auto accept_req = [&](const H::OutBatch& req, double now) {
                G::CompletedReply unused;
                return g.on_kept_request({req.has_tag, req.transfer_id, req.batch_index, req.total_batches},
                                         req.planets, now, 2.5, unused);
            };
            CHECK(accept_req(b, 0.0) == G::AcceptResult::Started);

            bool waiting = true;
            G::CompletedReply d;
            auto step = [&]() {
                return g.step([&](uint32_t, const std::set<uint32_t>&) { return std::string(waiting ? "wait" : ""); },
                              [](uint32_t) { return std::string(); }, [](uint32_t) {},
                              [](uint32_t, const std::string&) {}, d);
            };

            unsigned timeouts = 0;
            unsigned retries = 0;
            double t = 0.0;
            for (unsigned i = 0; i < intervals; i++) {
                CHECK(!step());
                t += 10.1;
                h.tick_retries(
                    t, [](uint8_t) { return true; },
                    [&](const std::string&, const H::OutBatch& req) {
                        CHECK(accept_req(req, t) == G::AcceptResult::SuppressActiveDup);
                        retries++;
                    },
                    [&](const std::string&, const H::Active&) { timeouts++; });
            }
            CHECK(retries == std::min<unsigned>(intervals, H::kMaxRetries));
            CHECK(timeouts == (intervals > H::kMaxRetries ? 1u : 0u));
            CHECK(h.is_protected(key));
            CHECK(roundtrip(hs, cities, disk) == before);

            waiting = false;
            CHECK(step());
            CHECK(d.failed.empty() && g.succeeded_in_scope.size() == 1u);

            std::string owner;
            Ids final_roster;
            H::OutBatch next;
            bool send_has_tag = tagged ? d.key.tagged : !correct_tag;
            uint32_t send_tid = tagged ? (d.key.transfer_id + (correct_tag ? 0u : 1u)) : (correct_tag ? 0u : 1u);
            uint16_t send_bidx = tagged ? d.key.batch_index : 0u;
            uint16_t send_btot = tagged ? d.key.total_batches : (correct_tag ? 0u : 1u);
            auto verdict = h.on_kept_done(1u, 1u, slot, send_has_tag, send_tid, send_bidx, send_btot, d.failed,
                                          t + 0.05, owner, next, final_roster);
            CHECK((verdict == H::DoneOutcome::Completed) == expect_accepted);
            if (verdict == H::DoneOutcome::Completed) {
                auto* k = hs.done(1u, 0, false);
                CHECK(k != nullptr);
                k->value = std::move(final_roster);
                k->have = true;
                cities.reconcile_roster(owner, k->value);
            }

            bool locked = e.restoring || h.is_protected(key);
            CHECK(locked == !expect_accepted);
            bool accepted_roster = !locked && hs.keep(e, {10u, 11u});
            if (accepted_roster)
                cities.reconcile_roster(key, e.value);
            bool accepted_city = cities.admit(key, 11u, blob, locked, &e.value, wsm::kBlobMax);
            CHECK(accepted_roster == expect_accepted);
            CHECK(accepted_city == expect_accepted);
            auto after = roundtrip(hs, cities, disk);
            CHECK(after == roundtrip(hs, cities, disk));
            CHECK(after.first == expect_after && after.second == expect_after);
        };

        // 60.6 s (6 intervals, before retry expiry): exact reply succeeds, wrong tag rejected
        run_delayed(6u, true, true, 2u, true);
        run_delayed(6u, true, false, 1u, false);
        // 70.7 s (7 intervals, right across retry expiry): exact late tagged reply MUST recover -> 2/2 persisted!
        run_delayed(7u, true, true, 2u, true);
        // Control at 70.7 s: wrong tag stays rejected -> 1/1 protected
        run_delayed(7u, true, false, 1u, false);
        // 90.9 s (9 intervals, well past retry expiry): exact late tagged reply still recovers, timeout fired once
        run_delayed(9u, true, true, 2u, true);
        // Untagged <= 1.13 peer across retry expiry (70.7 s): exact untagged reply recovers; tagged reply rejected
        run_delayed(7u, false, true, 2u, true);
        run_delayed(7u, false, false, 1u, false);

        // Multi-batch across retry expiry + rejection of stale batch, wrong epoch/slot, and old connection
        {
            Ids roster201(201);
            for (size_t i = 0; i < 201u; i++)
                roster201[i] = (uint32_t)(i + 1u);
            H h;
            H::OutBatch b0, b1, next;
            std::string who;
            Ids fin;
            CHECK(h.begin_transfer(key, 1u, 3u, slot, roster201, true, 0.0, b0) == H::BeginOutcome::SentBatch);
            double t = 0.0;
            unsigned to0 = 0;
            for (int i = 0; i < 8; i++) {
                t += 10.1;
                h.tick_retries(t, [](uint8_t) { return true; },
                               [](const std::string&, const H::OutBatch&) {},
                               [&](const std::string&, const H::Active&) { to0++; });
            }
            CHECK(to0 == 1u && h.is_protected(key));
            // Wrong batch_index / wrong total / wrong epoch / wrong slot / untagged all rejected after expiry
            CHECK(h.on_kept_done(1u, 3u, slot, true, b0.transfer_id, 1, 2, {}, t + 0.1, who, next, fin) ==
                  H::DoneOutcome::Ignored);
            CHECK(h.on_kept_done(1u, 3u, slot, true, b0.transfer_id, 0, 3, {}, t + 0.1, who, next, fin) ==
                  H::DoneOutcome::Ignored);
            CHECK(h.on_kept_done(1u, 4u, slot, true, b0.transfer_id, 0, 2, {}, t + 0.1, who, next, fin) ==
                  H::DoneOutcome::Ignored);
            CHECK(h.on_kept_done(1u, 3u, "game2/other.spo", true, b0.transfer_id, 0, 2, {}, t + 0.1, who, next, fin) ==
                  H::DoneOutcome::Ignored);
            CHECK(h.on_kept_done(1u, 3u, slot, false, 0, 0, 0, {}, t + 0.1, who, next, fin) ==
                  H::DoneOutcome::Ignored);
            // Exact late batch-0 reply advances cleanly to batch 1 with a fresh retry budget!
            CHECK(h.on_kept_done(1u, 3u, slot, true, b0.transfer_id, 0, 2, {}, t + 0.2, who, b1, fin) ==
                  H::DoneOutcome::SentNextBatch);
            CHECK(b1.transfer_id == b0.transfer_id && b1.batch_index == 1u && b1.total_batches == 2u);
            // Expire batch 1 too
            unsigned r1 = 0, to1 = 0;
            for (int i = 0; i < 8; i++) {
                t += 10.1;
                h.tick_retries(t, [](uint8_t) { return true; },
                               [&](const std::string&, const H::OutBatch&) { r1++; },
                               [&](const std::string&, const H::Active&) { to1++; });
            }
            CHECK(r1 == H::kMaxRetries && to1 == 1u && h.is_protected(key));
            // Stale batch-0 reply cannot finish timed-out batch 1!
            CHECK(h.on_kept_done(1u, 3u, slot, true, b0.transfer_id, 0, 2, {}, t + 0.1, who, next, fin) ==
                  H::DoneOutcome::Ignored);
            // Exact late batch-1 reply finishes cleanly and unlocks protection
            CHECK(h.on_kept_done(1u, 3u, slot, true, b1.transfer_id, 1, 2, {}, t + 0.2, who, next, fin) ==
                  H::DoneOutcome::Completed);
            CHECK(fin == roster201 && !h.is_protected(key));

            // Old connection / disconnect / reconnect cannot finish a timed-out transfer
            H::OutBatch old_pkt, new_pkt;
            CHECK(h.begin_transfer(key, 1u, 3u, slot, {10u}, true, 0.0, old_pkt) == H::BeginOutcome::SentBatch);
            t = 0.0;
            for (int i = 0; i < 7; i++) {
                t += 10.1;
                h.tick_retries(t, [](uint8_t) { return true; },
                               [](const std::string&, const H::OutBatch&) {},
                               [](const std::string&, const H::Active&) {});
            }
            h.cancel_peer(1u);
            CHECK(!h.is_protected(key));
            CHECK(h.on_kept_done(1u, 3u, slot, true, old_pkt.transfer_id, 0, 1, {}, t + 0.1, who, next, fin) ==
                  H::DoneOutcome::Ignored);
            // Reconnect starts a fresh transfer_id; reply with old_pkt.transfer_id is rejected
            CHECK(h.begin_transfer(key, 1u, 3u, slot, {10u}, true, t + 1.0, new_pkt) == H::BeginOutcome::SentBatch);
            CHECK(new_pkt.transfer_id != old_pkt.transfer_id);
            CHECK(h.on_kept_done(1u, 3u, slot, true, old_pkt.transfer_id, 0, 1, {}, t + 1.1, who, next, fin) ==
                  H::DoneOutcome::Ignored);
            CHECK(h.is_protected(key));
        }

        // Explicit protected resync recovery for both tagged (1.14) and untagged (<= 1.13) links:
        // e.g. guest missed earlier sends or already finished and needs a cached reply prompt.
        for (bool tagged : {true, false}) {
            HS hs;
            hs.put(key, {10u});
            auto& e = hs.bind(key, 1u, "Guest", true);
            Cities cities;
            wsm::City c;
            c.name = "City10";
            auto blob = spaceallies::put_cities_v2({c}, {}, true);
            CHECK(cities.admit(key, 10u, blob, false, &e.value, wsm::kBlobMax));
            pstore::Store disk;
            disk.reset(slot);
            auto before = roundtrip(hs, cities, disk);

            H h;
            G g;
            g.sync_scope(1u, 1u, slot);
            H::OutBatch b0, resync_pkt, next;
            CHECK(h.begin_transfer(key, 1u, 1u, slot, e.value, tagged, 0.0, b0) == H::BeginOutcome::SentBatch);
            hs.begin(e, 0.0);

            // Simulate all initial retries lost/missed before guest entered Space; retry budget expires at 70.7 s.
            double t = 0.0;
            unsigned to_cnt = 0;
            for (int i = 0; i < 7; i++) {
                t += 10.1;
                h.tick_retries(t, [](uint8_t) { return true; },
                               [](const std::string&, const H::OutBatch&) {},
                               [&](const std::string&, const H::Active&) { to_cnt++; });
            }
            CHECK(to_cnt == 1u && h.is_protected(key) && h.find(key)->timed_out);
            // Periodic resync respects cooldown and rejects wrong peer / epoch / slot while keeping protection.
            CHECK(!h.resync_timed_out(key, 1u, 1u, slot, t + 5.0, false, resync_pkt));
            CHECK(!h.resync_timed_out(key, 2u, 1u, slot, t + 40.0, true, resync_pkt));
            CHECK(!h.resync_timed_out(key, 1u, 2u, slot, t + 40.0, true, resync_pkt));
            CHECK(!h.resync_timed_out(key, 1u, 1u, "game2/other.spo", t + 40.0, true, resync_pkt));
            CHECK(h.is_protected(key));
            // Periodic resync after cooldown emits the exact outstanding batch without dropping protection.
            CHECK(h.resync_timed_out(key, 1u, 1u, slot, t + H::kResyncCooldown + 1.0, false, resync_pkt));
            CHECK(h.is_protected(key) && !h.find(key)->timed_out && h.find(key)->resyncs == 1u);
            CHECK(resync_pkt.has_tag == tagged && resync_pkt.transfer_id == b0.transfer_id &&
                  resync_pkt.planets == b0.planets);
            CHECK(roundtrip(hs, cities, disk) == before);

            // Guest receives the resync batch, restores planet 10, replies, and new progress (planet 11) persists.
            G::CompletedReply rep;
            CHECK(g.on_kept_request({resync_pkt.has_tag, resync_pkt.transfer_id, resync_pkt.batch_index,
                                     resync_pkt.total_batches},
                                    resync_pkt.planets, t + 31.1, 2.5, rep) == G::AcceptResult::Started);
            CHECK(g.step([](uint32_t, const std::set<uint32_t>&) { return std::string(); },
                         [](uint32_t) { return std::string(); }, [](uint32_t) {},
                         [](uint32_t, const std::string&) {}, rep));
            std::string who;
            Ids fin;
            CHECK(h.on_kept_done(1u, 1u, slot, rep.key.tagged, rep.key.transfer_id, rep.key.batch_index,
                                 rep.key.total_batches, rep.failed, t + 31.2, who, next, fin) ==
                  H::DoneOutcome::Completed);
            auto* k = hs.done(1u, 0, false);
            CHECK(k != nullptr);
            k->value = std::move(fin);
            k->have = true;
            cities.reconcile_roster(who, k->value);
            CHECK(!h.is_protected(key) && !e.restoring);
            CHECK(hs.keep(e, {10u, 11u}));
            cities.reconcile_roster(key, e.value);
            CHECK(cities.admit(key, 11u, blob, false, &e.value, wsm::kBlobMax));
            auto after = roundtrip(hs, cities, disk);
            CHECK(after.first == 2u && after.second == 2u);
        }
    }
    // BUG-2143: Resolve current city layout by owner, shared planet, and session when paced replay sends;
    // avoid replaying stale owner-specific partner cache over a newer host shared edit while preserving
    // unapplied pending guest edits, non-shared private colonies, peer isolation, and owner departure cleanup.
    {
        printf("Space shared city paced replay resolution & partner isolation (BUG-2143)\n");
        using Blob = std::vector<uint8_t>;
        using spacelogic::PacedCityReplayQueue;
        namespace wsm = wire::space_map;

        auto mk_layout = [](unsigned n) -> Blob {
            wsm::City c;
            c.name = "Colony";
            c.size = (int32_t)n;
            c.max_size = 10;
            c.buildings.resize(n, Blob(wsm::kBuildingBytes));
            return spaceallies::put_cities_v2({c}, {}, true);
        };
        auto bldg_count = [](const Blob& b) -> unsigned {
            std::vector<wsm::City> v;
            std::vector<spaceallies::CityExtra> ex;
            CHECK(spaceallies::get_cities_v2(b, v, ex) && v.size() == 1u);
            return (unsigned)v[0].buildings.size();
        };
        auto layout_hash = [](const Blob& d) -> uint32_t {
            std::vector<wsm::City> v;
            std::vector<spaceallies::CityExtra> ex;
            bool is_v2 = false;
            Blob norm = (spaceallies::get_cities_v2(d, v, ex, &is_v2) && !v.empty())
                            ? [&] {
                                  for (auto& c : v)
                                      c.spice = 0.0f;
                                  return spaceallies::put_cities_v2(v, ex, is_v2);
                              }()
                            : d;
            uint32_t h = 0x811C9DC5u;
            for (uint8_t c : norm)
                h = (h ^ c) * 0x01000193u;
            return h;
        };

        struct SimHost {
            static uint32_t layout_hash(const Blob& d)
            {
                std::vector<wsm::City> v;
                std::vector<spaceallies::CityExtra> ex;
                bool is_v2 = false;
                Blob norm = (spaceallies::get_cities_v2(d, v, ex, &is_v2) && !v.empty())
                                ? [&] {
                                      for (auto& c : v)
                                          c.spice = 0.0f;
                                      return spaceallies::put_cities_v2(v, ex, is_v2);
                                  }()
                                : d;
                uint32_t h = 0x811C9DC5u;
                for (uint8_t c : norm)
                    h = (h ^ c) * 0x01000193u;
                return h;
            }
            bool shared_mode = true;
            bool in_space = true;
            uint32_t epoch = 1u;
            std::set<uint8_t> here{0u, 1u, 2u};
            std::map<uint8_t, uint32_t> backlog;
            std::map<uint32_t, Blob> host_live;
            std::map<std::pair<uint8_t, uint32_t>, Blob> partner_cache;
            std::map<uint32_t, std::pair<uint8_t, Blob>> pending_shared;
            uint32_t pending_epoch = 0u;
            std::map<uint32_t, uint32_t> host_sent_hash;
            std::map<std::pair<uint8_t, uint32_t>, uint32_t> partner_sent_hash;
            PacedCityReplayQueue q;

            struct Packet {
                uint8_t peer = 0; // 0 = broadcast
                uint8_t to = 0;
                uint32_t planet = 0;
                Blob blob;
            };
            std::vector<Packet> sent;

            bool has_host_col(uint32_t p) const { return host_live.count(p) != 0; }

            void on_guest_colony(uint8_t origin, uint32_t planet, const Blob& blob)
            {
                if (shared_mode && has_host_col(planet)) {
                    std::erase_if(partner_cache,
                                  [&](const auto& kv) { return kv.first.first != 0 && kv.first.second == planet; });
                    std::erase_if(partner_sent_hash,
                                  [&](const auto& kv) { return kv.first.first != 0 && kv.first.second == planet; });
                    uint32_t h = layout_hash(blob);
                    if (host_sent_hash[planet] != h) {
                        host_sent_hash[planet] = h;
                        sent.push_back({0u, spaceallies::encode_partner_city_to(origin), planet, blob});
                    }
                    if (pending_epoch != epoch) {
                        pending_shared.clear();
                        pending_epoch = epoch;
                    }
                    pending_shared[planet] = {origin, blob};
                    return;
                }
                partner_cache[{origin, planet}] = blob;
                uint32_t h = layout_hash(blob);
                if (partner_sent_hash[{origin, planet}] != h) {
                    partner_sent_hash[{origin, planet}] = h;
                    sent.push_back({0u, spaceallies::encode_partner_city_to(origin), planet, blob});
                }
            }

            void flush_shared(bool landed_wait = false)
            {
                if (!in_space || pending_epoch != epoch)
                    return;
                auto todo = std::move(pending_shared);
                pending_shared.clear();
                for (auto& entry : todo) {
                    uint32_t planet = entry.first;
                    auto& item = entry.second;
                    if (landed_wait) {
                        pending_shared[planet] = std::move(item);
                        continue;
                    }
                    host_live[planet] = item.second;
                    std::erase_if(partner_cache,
                                  [planet](const auto& kv) { return kv.first.first != 0 && kv.first.second == planet; });
                    std::erase_if(partner_sent_hash,
                                  [planet](const auto& kv) { return kv.first.first != 0 && kv.first.second == planet; });
                    host_sent_hash.erase(planet);
                }
            }

            void host_edit(uint32_t planet, const Blob& blob)
            {
                host_live[planet] = blob;
                host_sent_hash.erase(planet);
                pending_shared.erase(planet);
            }

            void on_roster_req(uint8_t origin)
            {
                for (const auto& [p, _] : host_live) {
                    if (in_space || (shared_mode && pending_epoch == epoch && epoch != 0 && pending_shared.count(p)))
                        q.enqueue(origin, 0u, p, epoch, shared_mode);
                }
                if (shared_mode && pending_epoch == epoch && epoch != 0) {
                    for (const auto& [p, _] : pending_shared)
                        q.enqueue(origin, 0u, p, epoch, true);
                }
                for (const auto& [k, blob] : partner_cache) {
                    if (k.first == 0 || k.first == origin || blob.empty())
                        continue;
                    if (shared_mode && has_host_col(k.second))
                        continue;
                    q.enqueue(origin, k.first, k.second, epoch, false);
                }
            }

            void on_peer_leave(uint8_t id)
            {
                here.erase(id);
                std::erase_if(partner_cache, [&](const auto& kv) { return kv.first.first == id; });
                std::erase_if(partner_sent_hash, [&](const auto& kv) { return kv.first.first == id; });
                q.on_peer_leave(id);
            }

            void tick(bool periodic_due = true)
            {
                q.drain(
                    epoch, [&](uint8_t id) { return here.count(id) != 0; },
                    [&](uint8_t id) { return backlog[id]; },
                    [&](const PacedCityReplayQueue::Ref& ref, uint8_t& out_owner, Blob& out_blob) {
                        return spacelogic::resolve_paced_city_ref(
                            ref, shared_mode, in_space, epoch, pending_epoch,
                            [&](uint32_t p) { return has_host_col(p); },
                            [&](uint32_t p) {
                                auto it = host_live.find(p);
                                return it == host_live.end() ? Blob{} : it->second;
                            },
                            [&](uint32_t p, uint8_t& sender, Blob& b) {
                                auto it = pending_shared.find(p);
                                if (it == pending_shared.end() || it->second.second.empty())
                                    return false;
                                sender = it->second.first;
                                b = it->second.second;
                                return true;
                            },
                            [&](uint8_t o, uint32_t p, Blob& b) {
                                auto it = partner_cache.find({o, p});
                                if (it == partner_cache.end() || it->second.empty())
                                    return false;
                                b = it->second;
                                return true;
                            },
                            out_owner, out_blob);
                    },
                    [&](uint8_t peer, uint8_t send_owner, uint32_t planet, const Blob& blob) {
                        sent.push_back({peer, spaceallies::encode_partner_city_to(send_owner), planet, blob});
                    });
                if (!periodic_due || !in_space)
                    return;
                for (const auto& [p, blob] : host_live) {
                    if (shared_mode && pending_epoch == epoch && epoch != 0 && pending_shared.count(p))
                        continue;
                    uint32_t h = layout_hash(blob);
                    if (host_sent_hash[p] == h)
                        continue;
                    host_sent_hash[p] = h;
                    sent.push_back({0u, spaceallies::encode_partner_city_to(0u), p, blob});
                }
                for (const auto& [k, blob] : partner_cache) {
                    if (k.first == 0 || blob.empty() || (shared_mode && has_host_col(k.second)))
                        continue;
                    uint32_t h = layout_hash(blob);
                    if (partner_sent_hash[k] == h)
                        continue;
                    partner_sent_hash[k] = h;
                    sent.push_back({0u, spaceallies::encode_partner_city_to(k.first), k.second, blob});
                }
            }
        };

        auto replay_to_guest2 = [&](const std::vector<SimHost::Packet>& pkts, uint32_t shared_p, Blob guest_local,
                                    std::vector<unsigned>& order_out,
                                    std::map<std::pair<uint8_t, uint32_t>, unsigned>& partner_seen) -> unsigned {
            order_out.clear();
            partner_seen.clear();
            std::map<uint32_t, uint32_t> seen_shared_hash;
            Blob pending_apply;
            bool has_pending = false;
            for (const auto& pkt : pkts) {
                if (pkt.peer != 0 && pkt.peer != 2u)
                    continue;
                uint8_t owner = 0;
                CHECK(spaceallies::is_partner_city_broadcast(pkt.to, owner));
                if (owner == 2u)
                    continue;
                // Roundtrip through ColonyPart wire framing + CityAsmTable to match production path.
                wsm::ColonyPart part;
                part.to = pkt.to;
                part.planet = pkt.planet;
                part.total = (uint16_t)pkt.blob.size();
                part.offset = 0;
                part.bytes = pkt.blob;
                net::Writer w;
                part.write(w);
                net::Reader rd(w.data.data(), w.data.size());
                wsm::ColonyPart dec;
                CHECK(dec.read(rd) && rd.left() == 0);

                unsigned cnt = bldg_count(dec.bytes);
                if (dec.planet != shared_p) {
                    partner_seen[{owner, dec.planet}] = cnt;
                    continue;
                }
                order_out.push_back(cnt);
                uint32_t lh = layout_hash(dec.bytes);
                auto prev = seen_shared_hash.find(dec.planet);
                bool changed = (prev != seen_shared_hash.end() && prev->second != lh);
                bool first_diff = (prev == seen_shared_hash.end() &&
                                   (owner != 0 || lh != layout_hash(guest_local)));
                seen_shared_hash[dec.planet] = lh;
                if (changed || first_diff) {
                    pending_apply = dec.bytes;
                    has_pending = true;
                }
            }
            if (has_pending)
                guest_local = pending_apply;
            return bldg_count(guest_local);
        };

        const uint32_t P_SHARED = 0x010000ADu;
        const uint32_t P_PRIVATE = 0x020000BCu;

        // 1. Regression (prior_guest): Guest 1 edits shared colony to 1, host applies, host edits to 2 ->
        //    Guest 2 joins and receives ONLY [2] (never [2, 1]), ends at 2; 3 later passes emit 0 extra.
        {
            SimHost h;
            h.host_live[P_SHARED] = mk_layout(0);
            h.on_guest_colony(1u, P_SHARED, mk_layout(1));
            h.flush_shared(false);
            CHECK(bldg_count(h.host_live[P_SHARED]) == 1u && h.partner_cache.empty());
            h.tick(true);
            h.sent.clear();
            h.host_edit(P_SHARED, mk_layout(2));
            h.tick(true);
            h.sent.clear();
            h.on_roster_req(2u);
            h.tick(true);
            size_t after_join = h.sent.size();
            h.tick(true);
            h.tick(true);
            h.tick(true);
            CHECK(after_join == 1u && h.sent.size() == after_join);
            std::vector<unsigned> order;
            std::map<std::pair<uint8_t, uint32_t>, unsigned> priv;
            unsigned g2 = replay_to_guest2(h.sent, P_SHARED, mk_layout(0), order, priv);
            CHECK(order == std::vector<unsigned>{2u} && g2 == 2u);
        }

        // 2. Controls: host_only (2 -> 2) and prior_guest_unchanged (1 -> 1)
        {
            SimHost h1;
            h1.host_live[P_SHARED] = mk_layout(2);
            h1.tick(true);
            h1.sent.clear();
            h1.on_roster_req(2u);
            h1.tick(true);
            std::vector<unsigned> order;
            std::map<std::pair<uint8_t, uint32_t>, unsigned> priv;
            CHECK(replay_to_guest2(h1.sent, P_SHARED, mk_layout(0), order, priv) == 2u);
            CHECK(order == std::vector<unsigned>{2u});

            SimHost h2;
            h2.host_live[P_SHARED] = mk_layout(0);
            h2.on_guest_colony(1u, P_SHARED, mk_layout(1));
            h2.flush_shared(false);
            h2.tick(true);
            h2.sent.clear();
            h2.on_roster_req(2u);
            h2.tick(true);
            CHECK(replay_to_guest2(h2.sent, P_SHARED, mk_layout(0), order, priv) == 1u);
            CHECK(order == std::vector<unsigned>{1u});
        }

        // 3. Regression (delayed paced queue under backpressure > 256): request at 1 bldg, host edits to 2
        //    while backlog=257 (broadcast goes out), backlog drops to 0 -> drain resolves current 2 (never 1)!
        {
            for (uint32_t initial_backlog : {0u, 257u}) {
                SimHost h;
                h.host_live[P_SHARED] = mk_layout(1);
                h.tick(true);
                h.sent.clear();
                h.on_roster_req(2u);
                h.backlog[2u] = initial_backlog;
                h.host_edit(P_SHARED, mk_layout(2));
                h.tick(true);
                h.backlog[2u] = 0u;
                h.tick(true);
                std::vector<unsigned> order;
                std::map<std::pair<uint8_t, uint32_t>, unsigned> priv;
                unsigned g2 = replay_to_guest2(h.sent, P_SHARED, mk_layout(1), order, priv);
                CHECK(g2 == 2u && !order.empty() && order.back() == 2u);
                for (unsigned v : order)
                    CHECK(v == 2u); // stale 1-building layout is never replayed after edit to 2
            }
        }

        // 4. Unapplied pending guest edit (host landed/wait or in Editor) preserved even if editor guest departs!
        {
            SimHost h;
            h.host_live[P_SHARED] = mk_layout(0);
            h.tick(true);
            h.sent.clear();
            h.in_space = false; // Host in Editor: Guest 1's shared edit stays pending
            h.on_guest_colony(1u, P_SHARED, mk_layout(1));
            h.sent.clear(); // Suppose Guest 2 joins AFTER the initial relay
            h.on_peer_leave(1u); // Guest 1 departs while shared edit is still pending on host
            h.on_roster_req(2u);
            h.tick(true);
            std::vector<unsigned> order;
            std::map<std::pair<uint8_t, uint32_t>, unsigned> priv;
            unsigned g2 = replay_to_guest2(h.sent, P_SHARED, mk_layout(0), order, priv);
            CHECK(order == std::vector<unsigned>{1u} && g2 == 1u);

            // Periodic tick while landed (wait) also must not broadcast stale pre-edit host layout over pending edit.
            h.in_space = true;
            h.flush_shared(true); // landed on P_SHARED -> stays pending
            h.sent.clear();
            h.host_sent_hash.erase(P_SHARED);
            h.tick(true);
            CHECK(h.sent.empty());

            // Once host leaves planet, applies pending edit, and edits to 2 -> next join sees 2.
            h.flush_shared(false);
            h.host_edit(P_SHARED, mk_layout(2));
            h.tick(true);
            h.sent.clear();
            h.on_roster_req(2u);
            h.tick(true);
            CHECK(replay_to_guest2(h.sent, P_SHARED, mk_layout(1), order, priv) == 2u);
            CHECK(order == std::vector<unsigned>{2u});
        }

        // 5. Private non-shared partner colony vs owner departure, adoption, peer isolation, and epoch/session change
        {
            SimHost h;
            h.here = {0u, 1u, 2u, 3u};
            h.host_live[P_SHARED] = mk_layout(2);
            h.on_guest_colony(1u, P_PRIVATE, mk_layout(1));
            h.tick(true);
            h.sent.clear();

            // Peer 2 backpressured, Peer 3 clear: Peer 3 drains immediately while Peer 2 waits (peer isolation).
            h.backlog[2u] = 300u;
            h.backlog[3u] = 0u;
            h.on_roster_req(2u);
            h.on_roster_req(3u);
            // Guest 1 updates its private colony from 1 -> 3 while Peer 2 is backpressured.
            h.on_guest_colony(1u, P_PRIVATE, mk_layout(3));
            h.sent.clear();
            h.tick(false); // drains up to 2 refs for Peer 3, skips Peer 2
            CHECK(h.sent.size() == 2u);
            for (const auto& pkt : h.sent)
                CHECK(pkt.peer == 3u);
            // Now unblock Peer 2: receives latest private colony layout (3, not stale 1) + shared layout (2).
            h.sent.clear();
            h.backlog[2u] = 0u;
            h.tick(false);
            std::vector<unsigned> order;
            std::map<std::pair<uint8_t, uint32_t>, unsigned> priv;
            CHECK(replay_to_guest2(h.sent, P_SHARED, mk_layout(0), order, priv) == 2u);
            CHECK((priv.size() == 1u && priv[{1u, P_PRIVATE}] == 3u));

            // Owner departure: Guest 1 departs while Peer 2 has a queued ref for Guest 1's private planet -> dropped!
            h.backlog[2u] = 300u;
            h.on_roster_req(2u);
            CHECK(h.q.count_for_peer(1u) == 1u);
            h.on_peer_leave(1u);
            CHECK(h.q.count_for_peer(1u) == 0u);
            h.sent.clear();
            h.backlog[2u] = 0u;
            h.tick(false);
            CHECK(replay_to_guest2(h.sent, P_SHARED, mk_layout(0), order, priv) == 2u);
            CHECK(priv.empty()); // departed owner's private colony not replayed!

            // Private colony adopted by host as shared before drain -> stale private partner ref dropped!
            h.here.insert(1u);
            h.on_guest_colony(1u, P_PRIVATE, mk_layout(1));
            h.backlog[2u] = 300u;
            h.on_roster_req(2u);
            h.host_live[P_PRIVATE] = mk_layout(4); // host adopted & edited P_PRIVATE
            h.sent.clear();
            h.backlog[2u] = 0u;
            h.tick(false);
            // Only P_SHARED (2) sent; stale non-shared ref {1, P_PRIVATE} rejected because P_PRIVATE is now shared.
            for (const auto& pkt : h.sent)
                CHECK(pkt.planet != P_PRIVATE);

            // Epoch change & session reset drop queued refs without emitting anything.
            h.backlog[2u] = 300u;
            h.on_roster_req(2u);
            CHECK(!h.q.empty());
            h.epoch = 2u;
            h.backlog[2u] = 0u;
            h.sent.clear();
            h.tick(false);
            CHECK(h.sent.empty() && h.q.empty());

            h.backlog[2u] = 300u;
            h.on_roster_req(2u);
            CHECK(!h.q.empty());
            h.q.reset_session();
            CHECK(h.q.empty());
        }
    }
    {
        printf("Space partner ship UFO flags single path, LiveRef replacement, and cancellation (BUG-2136)\n");
        struct SimShip {
            uint32_t serial = 1;
            uint16_t mask = 0;
        };
        struct SimHarness {
            spacecoop::PartnerUfoFlagSync sync;
            SimShip ship{};
            bool present = true;
            bool ready = true;
            uint32_t epoch = 2;
            uint32_t my_place = 22;
            int setter_calls = 0;
            std::vector<uint32_t> queued_tokens;

            game::LiveRef resolve(uint8_t id)
            {
                if (id != 1u || !present)
                    return {};
                return game::LiveRef{&ship, ship.serial, spacelogic::kUfoNoun};
            }

            void post(uint32_t tok) { queued_tokens.push_back(tok); }

            void on_msg(uint8_t peer, uint32_t place, uint8_t bit, bool on)
            {
                if (sync.on_flag_update(peer, bit, on) && place == my_place) {
                    sync.sync_peer(
                        peer, epoch, [&](uint8_t id) { return resolve(id); },
                        [&](uint32_t tok) { post(tok); });
                }
            }

            void tick()
            {
                sync.sync_all(
                    epoch, [&](uint8_t id) { return resolve(id); },
                    [&](uint32_t tok) { post(tok); });
            }

            size_t flush_all()
            {
                auto toks = std::move(queued_tokens);
                queued_tokens.clear();
                size_t total = 0;
                for (uint32_t tok : toks) {
                    total += sync.flush(
                        tok, ready, epoch, [&](uint8_t id) { return resolve(id); },
                        [&](void* p, uint32_t bit, uint8_t on) {
                            auto* s = static_cast<SimShip*>(p);
                            ++setter_calls;
                            if (on)
                                s->mask |= (uint16_t)(1u << bit);
                            else
                                s->mask &= (uint16_t)~(1u << bit);
                        });
                }
                return total;
            }
        };

        // 1. Single bit change + tick before flush gives exactly ONE setter call.
        {
            SimHarness h;
            h.on_msg(1u, 22u, 1u, true);
            h.tick();
            CHECK(h.queued_tokens.size() == 1u);
            CHECK(h.setter_calls == 0 && h.ship.mask == 0u);
            CHECK(!h.sync.peers.at(1u).has_applied);
            CHECK(h.flush_all() == 1u);
            CHECK(h.setter_calls == 1 && h.ship.mask == 2u);
            CHECK(h.sync.peers.at(1u).has_applied && h.sync.peers.at(1u).applied_mask == 2u);
            // Subsequent ticks do not re-apply.
            h.tick();
            CHECK(h.queued_tokens.empty());
            CHECK(h.flush_all() == 0u && h.setter_calls == 1);

            // 2. Replace ship at the SAME address with new serial and NO intervening empty frame -> receives mask 2 once.
            h.setter_calls = 0;
            h.ship.serial = 2u;
            h.ship.mask = 0u;
            h.tick();
            CHECK(h.queued_tokens.size() == 1u);
            CHECK(h.flush_all() == 1u);
            CHECK(h.setter_calls == 1 && h.ship.mask == 2u);
            CHECK(h.sync.peers.at(1u).applied_ship.serial == 2u && h.sync.peers.at(1u).applied_mask == 2u);

            // 3. Adjacent control: intervening empty frame resets applied state and re-applies once on return.
            h.setter_calls = 0;
            h.present = false;
            h.tick();
            CHECK(!h.sync.peers.at(1u).has_applied);
            h.present = true;
            h.ship.mask = 0u; // simulate freshly spawned puppet even if serial matches
            h.tick();
            CHECK(h.flush_all() == 1u);
            CHECK(h.setter_calls == 1 && h.ship.mask == 2u);

            // Turning bit off applies once and commits confirmed mask 0.
            h.setter_calls = 0;
            h.on_msg(1u, 22u, 1u, false);
            h.tick();
            CHECK(h.flush_all() == 1u);
            CHECK(h.setter_calls == 1 && h.ship.mask == 0u && h.sync.peers.at(1u).applied_mask == 0u);
        }

        // 4. Cancellation (brief !in_space() exit before flush) leaves confirmed unset and retries cleanly.
        {
            SimHarness h;
            h.on_msg(1u, 22u, 1u, true);
            h.tick();
            h.ready = false;
            CHECK(h.flush_all() == 0u);
            CHECK(h.setter_calls == 0 && h.ship.mask == 0u);
            CHECK(!h.sync.peers.at(1u).has_applied && !h.sync.peers.at(1u).pending);
            h.ready = true;
            h.tick();
            CHECK(h.flush_all() == 1u);
            CHECK(h.setter_calls == 1 && h.ship.mask == 2u);
        }

        // 5. External cancellation (dropped callback + stale token ignored) retries cleanly.
        {
            SimHarness h;
            h.on_msg(1u, 22u, 1u, true);
            uint32_t stale_tok = h.queued_tokens.back();
            h.sync.cancel_pending();
            // Stale token executes late -> ignored, no write.
            CHECK(h.sync.flush(
                      stale_tok, true, h.epoch, [&](uint8_t id) { return h.resolve(id); },
                      [&](void*, uint32_t, uint8_t) { ++h.setter_calls; }) == 0u);
            CHECK(h.setter_calls == 0 && h.ship.mask == 0u);
            h.queued_tokens.clear();
            h.tick();
            CHECK(h.flush_all() == 1u);
            CHECK(h.setter_calls == 1 && h.ship.mask == 2u);
        }

        // 6. Ship replaced BEFORE flush executes -> stale pending rejected, next tick retries on new ship once.
        {
            SimHarness h;
            h.on_msg(1u, 22u, 1u, true);
            h.ship.serial = 2u;
            h.ship.mask = 0u;
            CHECK(h.flush_all() == 0u);
            CHECK(h.setter_calls == 0 && h.ship.mask == 0u && !h.sync.peers.at(1u).has_applied);
            h.tick();
            CHECK(h.flush_all() == 1u);
            CHECK(h.setter_calls == 1 && h.ship.mask == 2u);
        }

        // 7. Player slot reuse before flush: departed player's queued flag never touches replacement ship.
        {
            SimHarness h;
            h.on_msg(1u, 22u, 1u, true);
            h.tick();
            h.sync.on_player_leave(1u);
            CHECK(h.sync.held(1u) == 0u);
            h.sync.on_player_join(1u);
            h.ship.serial = 2u;
            h.ship.mask = 0u;
            CHECK(h.flush_all() == 0u);
            CHECK(h.setter_calls == 0 && h.ship.mask == 0u);

            // Replacement player toggling bit 2 before flush applies only bit 2 once.
            h.on_msg(1u, 22u, 1u, true);
            h.sync.on_player_leave(1u);
            h.sync.on_player_join(1u);
            h.ship.serial = 3u;
            h.ship.mask = 0u;
            h.on_msg(1u, 22u, 2u, true);
            CHECK(h.flush_all() == 1u);
            CHECK(h.setter_calls == 1 && h.ship.mask == 4u);
        }

        // 8. Coalescing before flush (toggle ON then OFF = 0 calls; two bits ON = 2 calls) + world/session reset.
        {
            SimHarness h;
            h.on_msg(1u, 22u, 1u, true);
            h.on_msg(1u, 22u, 1u, false);
            CHECK(h.flush_all() == 0u && h.setter_calls == 0 && h.ship.mask == 0u);

            h.on_msg(1u, 22u, 1u, true);
            h.on_msg(1u, 22u, 2u, true);
            CHECK(h.flush_all() == 2u && h.setter_calls == 2 && h.ship.mask == 6u);

            // World change invalidates applied + old flush token, then re-applies on new epoch.
            h.setter_calls = 0;
            h.sync.on_world_change();
            h.epoch = 3u;
            h.ship.serial = 4u;
            h.ship.mask = 0u;
            h.tick();
            CHECK(h.flush_all() == 2u && h.setter_calls == 2 && h.ship.mask == 6u);

            // Session end clears all state.
            h.sync.on_session_end();
            CHECK(h.sync.empty() && h.sync.held(1u) == 0u);
        }
    }
    {
        printf("Space diplomacy causal snapshot vs delta replay ordering (BUG-2191)\n");
        using namespace diplo;
        namespace wdip = wire::space_diplomacy;

        struct SimDiplo {
            CausalInbox inbox;
            uint32_t epoch = 5;
            uint8_t my_id = 1;
            double now = 40.0;
            uint32_t dropped = 0;
            uint32_t snaps_applied = 0;
            uint32_t states_applied = 0;
            uint32_t resets_applied = 0;
            std::map<uint32_t, uint32_t> flags;
            std::map<uint32_t, double> recent;
            std::string calls;

            void feed_state(uint8_t origin, const wdip::State& st)
            {
                net::Writer w;
                st.write(w);
                net::Reader r(w.data.data(), w.data.size());
                wdip::State dec;
                CHECK(dec.read(r) && !r.left());
                inbox.push_msg(epoch, origin, Out{K_STATE, dec.npc, dec.first, dec.what, 0.f, dec.name}, dropped);
            }

            bool feed_snap(const wdip::Snap& sn)
            {
                net::Writer w;
                sn.write(w);
                net::Reader r(w.data.data(), w.data.size());
                wdip::Snap dec;
                if (!dec.read(r) || !spacelogic::is_valid_dip_snap_counts(dec.recs.size())) {
                    inbox.clear_partial_snap();
                    return false;
                }
                return inbox.push_snap_chunk(epoch, dec, dropped);
            }

            void drain()
            {
                auto items = inbox.take_stream(epoch, dropped);
                for (const auto& item : items) {
                    if (item.is_snapshot) {
                        const bool asked = item.snap.reply_to == my_id;
                        for (const auto& rec : item.snap.recs) {
                            auto rit = recent.find(rec.npc);
                            if (recent_local_action_guards_reconcile(asked, rit != recent.end(), now,
                                                                     rit != recent.end() ? rit->second : 0.0)) {
                                continue;
                            }
                            uint32_t& lf = flags[rec.npc];
                            uint32_t hf = rec.flags & 3u;
                            if ((lf & 2u) && !(hf & 2u)) {
                                lf &= ~2u;
                                calls += "B";
                            }
                            if ((lf & 1u) && !(hf & 1u)) {
                                lf &= ~1u;
                                calls += "P";
                            }
                            if ((hf & 1u) && !(lf & 1u)) {
                                lf |= 1u;
                                calls += "W";
                            }
                            if ((hf & 2u) && !(lf & 2u)) {
                                lf |= 2u;
                                calls += "A";
                            }
                        }
                        ++snaps_applied;
                    } else if (item.msg.kind == K_STATE) {
                        uint32_t& lf = flags[item.msg.npc];
                        if (item.msg.ev == W_WAR) {
                            lf |= 1u;
                            calls += "W";
                            ++states_applied;
                        } else if (item.msg.ev == W_PEACE) {
                            lf &= ~1u;
                            calls += "P";
                            ++states_applied;
                        } else if (item.msg.ev == W_RESET || item.msg.ev == W_RESET_RECONTACT) {
                            lf &= ~3u;
                            calls += "R";
                            ++resets_applied;
                        }
                    }
                }
            }
        };

        constexpr uint32_t kNpc = 17u;
        // 1. Neutral baseline: snapshot(neutral) then war before drain -> war wins (no opposing P).
        {
            SimDiplo d;
            d.flags[kNpc] = 0u;
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet, {}}}}));
            d.feed_state(0, wdip::State{kNpc, 0, W_WAR, "Empire"});
            d.drain();
            CHECK(d.snaps_applied == 1u && d.states_applied == 1u);
            CHECK(d.flags[kNpc] == 1u && d.calls == "W");
        }
        // 2. Neutral baseline: war then correcting snapshot(neutral) before drain -> snapshot wins.
        {
            SimDiplo d;
            d.flags[kNpc] = 0u;
            d.feed_state(0, wdip::State{kNpc, 0, W_WAR, "Empire"});
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet, {}}}}));
            d.drain();
            CHECK(d.snaps_applied == 1u && d.states_applied == 1u);
            CHECK(d.flags[kNpc] == 0u && d.calls == "WP");
        }
        // 3. Wartime baseline (peace variant A): snapshot(war) then W_PEACE before drain -> peace wins.
        {
            SimDiplo d;
            d.flags[kNpc] = 1u;
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet | 1u, {}}}}));
            d.feed_state(0, wdip::State{kNpc, 0, W_PEACE, "Empire"});
            d.drain();
            CHECK(d.snaps_applied == 1u && d.states_applied == 1u);
            CHECK(d.flags[kNpc] == 0u && d.calls == "P");
        }
        // 4. Wartime baseline (peace variant B): W_PEACE then correcting snapshot(war) before drain -> war wins.
        {
            SimDiplo d;
            d.flags[kNpc] = 1u;
            d.feed_state(0, wdip::State{kNpc, 0, W_PEACE, "Empire"});
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet | 1u, {}}}}));
            d.drain();
            CHECK(d.snaps_applied == 1u && d.states_applied == 1u);
            CHECK(d.flags[kNpc] == 1u && d.calls == "PW");
        }
        // 5. TryPeaceOffer reset variant (W_RESET_RECONTACT) in both orders before drain.
        {
            SimDiplo d;
            d.flags[kNpc] = 1u;
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet | 1u, {}}}}));
            d.feed_state(0, wdip::State{kNpc, 0, W_RESET_RECONTACT, "Empire"});
            d.drain();
            CHECK(d.flags[kNpc] == 0u && d.calls == "R" && d.resets_applied == 1u);

            SimDiplo d2;
            d2.flags[kNpc] = 1u;
            d2.feed_state(0, wdip::State{kNpc, 0, W_RESET_RECONTACT, "Empire"});
            CHECK(d2.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet | 1u, {}}}}));
            d2.drain();
            CHECK(d2.flags[kNpc] == 1u && d2.calls == "RW" && d2.resets_applied == 1u);
        }
        // 6. Adjacent control: separate drains preserve the later update identically.
        {
            SimDiplo d;
            d.flags[kNpc] = 0u;
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet, {}}}}));
            d.drain();
            d.feed_state(0, wdip::State{kNpc, 0, W_WAR, "Empire"});
            d.drain();
            CHECK(d.flags[kNpc] == 1u && d.calls == "W");
        }
        // 7. Partial chunks stay outside the causal stream and survive an intermediate drain.
        {
            SimDiplo d;
            d.flags[kNpc] = 0u;
            d.flags[18u] = 0u;
            CHECK(!d.feed_snap(wdip::Snap{0, 0xFF, {{18u, kMet | 2u, {}}}}));
            CHECK(d.inbox.empty() && d.inbox.partial_snap.size() == 1u);
            // Intervening drain does NOT apply or discard the partial chunk.
            d.drain();
            CHECK(d.snaps_applied == 0u && d.inbox.partial_snap.size() == 1u);
            // Complete the multi-chunk snapshot, then queue W_WAR before drain -> war wins, ally from chunk 1 kept.
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet, {}}}}));
            d.feed_state(0, wdip::State{kNpc, 0, W_WAR, "Empire"});
            CHECK(d.inbox.partial_snap.empty() && d.inbox.size() == 2u);
            d.drain();
            CHECK(d.snaps_applied == 1u && d.flags[18u] == 2u && d.flags[kNpc] == 1u && d.calls == "AW");

            // Bad/oversized chunk clears only partial assembly, not already-completed queued snapshots.
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet, {}}}}));
            CHECK(d.inbox.size() == 1u);
            CHECK(!d.feed_snap(wdip::Snap{0, 0xFF, {{18u, kMet, {}}}}));
            CHECK(d.inbox.partial_snap.size() == 1u);
            wdip::Snap bad;
            bad.last = 0;
            bad.reply_to = 0xFF;
            bad.recs.resize(kMaxSnapIn + 1u);
            CHECK(!d.inbox.push_snap_chunk(d.epoch, bad, d.dropped));
            CHECK(d.inbox.partial_snap.empty() && d.inbox.partial_snap_aborted && d.inbox.size() == 1u);
            // Trailing `last=1` chunk of the aborted snapshot must be discarded (never promoted as a truncated snap).
            CHECK(!d.feed_snap(wdip::Snap{1, 0xFF, {{19u, kMet, {}}}}));
            CHECK(!d.inbox.partial_snap_aborted && !d.inbox.partial_snap_active && d.inbox.size() == 1u);
            // A subsequent valid multi-chunk snapshot after the aborted one completes normally, even across an
            // away-from-Space prune_other_epochs(same_epoch) pass between chunk 1 and chunk 2.
            CHECK(!d.feed_snap(wdip::Snap{0, 0xFF, {{20u, kMet | 1u, {}}}}));
            CHECK(d.inbox.prune_other_epochs(d.epoch) == 0u && d.inbox.partial_snap.size() == 1u);
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{21u, kMet | 2u, {}}}}));
            CHECK(d.inbox.size() == 2u && d.inbox.stream.back().snap.recs.size() == 2u);
        }
        // 8. Local-action guard and per-snapshot reply_to isolation in the same receive pass.
        {
            SimDiplo d;
            d.flags[kNpc] = 1u;
            d.recent[kNpc] = 36.0; // 4s ago (< 8s guard)
            // Periodic snapshot (reply_to = 0xFF) arrives first, then asked Resync snapshot (reply_to = my_id=1).
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet, {}}}}));
            d.drain();
            CHECK(d.flags[kNpc] == 1u && d.calls.empty()); // periodic guarded!

            // Batch periodic (neutral, guarded) then asked Resync (neutral, overrides guard).
            CHECK(d.feed_snap(wdip::Snap{1, 0xFF, {{kNpc, kMet, {}}}}));
            CHECK(d.feed_snap(wdip::Snap{1, d.my_id, {{kNpc, kMet, {}}}}));
            CHECK(d.inbox.size() == 2u);
            CHECK(d.inbox.stream[0].snap.reply_to == 0xFF && d.inbox.stream[1].snap.reply_to == d.my_id);
            d.drain();
            CHECK(d.flags[kNpc] == 0u && d.calls == "P");
        }
        // 9. Caps (kMaxSnapIn = 512, kKeepMax = 512) and per-item world epoch isolation.
        {
            SimDiplo d;
            wdip::Snap big1{0, 0xFF, {}}, big2{1, 0xFF, {}};
            for (uint32_t i = 1; i <= 300; i++)
                big1.recs.push_back({i, kMet, {}});
            for (uint32_t i = 301; i <= 600; i++)
                big2.recs.push_back({i, kMet, {}});
            CHECK(!d.inbox.push_snap_chunk(d.epoch, big1, d.dropped));
            CHECK(d.inbox.push_snap_chunk(d.epoch, big2, d.dropped));
            CHECK(d.inbox.stream.back().snap.recs.size() == kMaxSnapIn);

            // kKeepMax = 512 cap evicts oldest stream items cleanly.
            d.inbox.clear_all();
            d.dropped = 0;
            for (uint32_t i = 0; i < kKeepMax + 10; i++)
                d.feed_state(0, wdip::State{kNpc + i, 0, W_WAR, "E"});
            CHECK(d.inbox.size() == kKeepMax && d.dropped == 10u);

            // Epoch change drops stale stream items and stale partial chunks.
            CHECK(!d.feed_snap(wdip::Snap{0, 0xFF, {{999u, kMet | 1u, {}}}}));
            CHECK(d.inbox.partial_snap.size() == 1u);
            d.epoch = 6u;
            uint32_t before_drop = d.dropped;
            d.drain();
            CHECK(d.dropped == before_drop + kKeepMax && d.inbox.empty() && d.inbox.partial_snap.empty());
        }
    }
    {
        printf("Space paced terraforming and entity-rename replay send-time resolution (BUG-2199)\n");
        struct SimTerra {
            float v[3]{};
        };
        struct WireMsg {
            bool is_rename = false;
            uint8_t is_star = 0;
            uint32_t id = 0;
            SimTerra terra{};
            std::string name;
        };

        auto run_live_vs_drain = [&](bool delayed) {
            spacecoop::PacedWorldReplay r;
            std::unordered_map<uint32_t, SimTerra> kept;
            std::vector<WireMsg> tx;
            uint32_t ep = 1u;

            for (uint32_t i = 1; i <= 5; i++) {
                r.put_terra(ep, i, SimTerra{{0.25f, 0.5f, 0.125f}}, kept);
                r.put_rename(ep, 1u, i, "Old", kept);
            }
            r.enqueue_terra(ep, 1u, 0u, kept);
            r.enqueue_renames(ep, 1u, kept);

            // First paced tick sends 4 of each, leaving 1 queued (both first and last remaining).
            auto drain_tick = [&]() {
                r.drain_terra_peer(ep, 1u, kept, [&](uint32_t pid, const SimTerra& tv) {
                    tx.push_back(WireMsg{false, 0u, pid, tv, {}});
                });
                r.drain_renames_peer(ep, 1u, kept, [&](uint8_t is_star, uint32_t id, const std::string& nm) {
                    tx.push_back(WireMsg{true, is_star, id, {}, nm});
                });
            };
            drain_tick();
            CHECK(r.peers.at(1u).terra.size() == 1u && r.peers.at(1u).renames.size() == 1u);
            const uint32_t rem_pid = r.peers.at(1u).terra.order.front();
            const uint32_t rem_sid = spacecoop::PacedWorldReplay::rename_id(r.peers.at(1u).renames.order.front());

            if (!delayed)
                drain_tick();
            // Live updates to remaining planet & star.
            r.put_terra(ep, rem_pid, SimTerra{{0.75f, 0.5f, 0.125f}}, kept);
            tx.push_back(WireMsg{false, 0u, rem_pid, SimTerra{{0.75f, 0.5f, 0.125f}}, {}});
            r.put_rename(ep, 1u, rem_sid, "New", kept);
            tx.push_back(WireMsg{true, 1u, rem_sid, {}, "New"});
            if (delayed)
                drain_tick();

            // Apply wire stream in delivery order on off-planet guest.
            std::map<uint32_t, float> guest_atmo;
            std::map<std::pair<uint8_t, uint32_t>, std::string> guest_names;
            for (const auto& m : tx) {
                if (m.is_rename)
                    guest_names[{m.is_star, m.id}] = m.name;
                else
                    guest_atmo[m.id] = m.terra.v[0];
            }
            CHECK(std::fabs(guest_atmo[rem_pid] - 0.75f) < 1e-6f);
            CHECK((guest_names[{1u, rem_sid}] == "New"));
        };
        // 1. Adjacent control (drain before live) + regression (live before drain): neither rolls back.
        run_live_vs_drain(false);
        run_live_vs_drain(true);

        // 2. Supersede BOTH the first AND the last queued entries across multiple paced batches.
        {
            spacecoop::PacedWorldReplay r;
            std::unordered_map<uint32_t, SimTerra> kept;
            std::vector<WireMsg> tx;
            uint32_t ep = 1u;

            for (uint32_t i = 1; i <= 10; i++) {
                r.put_terra(ep, i, SimTerra{{0.1f, 0.2f, 0.3f}}, kept);
                r.put_rename(ep, 1u, i, "Old_" + std::to_string(i), kept);
            }
            r.enqueue_terra(ep, 1u, 0u, kept);
            r.enqueue_renames(ep, 1u, kept);
            const uint32_t first_pid = r.peers.at(1u).terra.order.front();
            const uint32_t last_pid = r.peers.at(1u).terra.order.back();
            const uint32_t first_sid = spacecoop::PacedWorldReplay::rename_id(r.peers.at(1u).renames.order.front());
            const uint32_t last_sid = spacecoop::PacedWorldReplay::rename_id(r.peers.at(1u).renames.order.back());
            CHECK(first_pid != last_pid && first_sid != last_sid);

            // Live update both first and last queued entries BEFORE draining.
            r.put_terra(ep, first_pid, SimTerra{{0.81f, 0.2f, 0.3f}}, kept);
            tx.push_back(WireMsg{false, 0u, first_pid, SimTerra{{0.81f, 0.2f, 0.3f}}, {}});
            r.put_terra(ep, last_pid, SimTerra{{0.92f, 0.2f, 0.3f}}, kept);
            tx.push_back(WireMsg{false, 0u, last_pid, SimTerra{{0.92f, 0.2f, 0.3f}}, {}});
            r.put_rename(ep, 1u, first_sid, "FirstNew", kept);
            tx.push_back(WireMsg{true, 1u, first_sid, {}, "FirstNew"});
            r.put_rename(ep, 1u, last_sid, "LastNew", kept);
            tx.push_back(WireMsg{true, 1u, last_sid, {}, "LastNew"});

            while (!r.peers.at(1u).terra.empty() || !r.peers.at(1u).renames.empty()) {
                r.drain_terra_peer(ep, 1u, kept, [&](uint32_t pid, const SimTerra& tv) {
                    tx.push_back(WireMsg{false, 0u, pid, tv, {}});
                });
                r.drain_renames_peer(ep, 1u, kept, [&](uint8_t is_star, uint32_t id, const std::string& nm) {
                    tx.push_back(WireMsg{true, is_star, id, {}, nm});
                });
            }
            std::map<uint32_t, float> guest_atmo;
            std::map<uint32_t, std::string> guest_star;
            for (const auto& m : tx) {
                if (m.is_rename)
                    guest_star[m.id] = m.name;
                else
                    guest_atmo[m.id] = m.terra.v[0];
            }
            CHECK(std::fabs(guest_atmo[first_pid] - 0.81f) < 1e-6f);
            CHECK(std::fabs(guest_atmo[last_pid] - 0.92f) < 1e-6f);
            CHECK(guest_star[first_sid] == "FirstNew");
            CHECK(guest_star[last_sid] == "LastNew");
        }

        // 3. Equal numeric star and planet IDs stay isolated by entity kind in rename keys.
        {
            spacecoop::PacedWorldReplay r;
            std::unordered_map<uint32_t, SimTerra> kept;
            uint32_t ep = 1u;
            constexpr uint32_t kSharedNumericId = 0x00012345u;
            r.put_rename(ep, 1u, kSharedNumericId, "StarOld", kept);
            r.put_rename(ep, 0u, kSharedNumericId, "PlanetOld", kept);
            r.enqueue_renames(ep, 1u, kept);
            CHECK(r.peers.at(1u).renames.size() == 2u);

            // Live-update only the star; planet with identical numeric ID must keep PlanetOld.
            r.put_rename(ep, 1u, kSharedNumericId, "StarNew", kept);
            std::map<std::pair<uint8_t, uint32_t>, std::string> got;
            r.drain_renames_peer(ep, 1u, kept, [&](uint8_t is_star, uint32_t id, const std::string& nm) {
                got[{is_star, id}] = nm;
            });
            CHECK(got.size() == 2u);
            CHECK((got[{1u, kSharedNumericId}] == "StarNew"));
            CHECK((got[{0u, kSharedNumericId}] == "PlanetOld"));
        }

        // 4. Over 256 rename entries + >64 terra entries: LRU eviction never revives obsolete values,
        //    and live-updated entries cannot be rolled back even if subsequently evicted.
        {
            spacecoop::PacedWorldReplay r;
            std::unordered_map<uint32_t, SimTerra> kept;
            uint32_t ep = 1u;
            for (uint32_t i = 1; i <= 256; i++)
                r.put_rename(ep, 1u, i, "Old_" + std::to_string(i), kept);
            for (uint32_t i = 1; i <= 64; i++)
                r.put_terra(ep, i, SimTerra{{0.2f, 0.2f, 0.2f}}, kept);
            CHECK(r.renames.size() == 256u && kept.size() == 64u);

            r.enqueue_renames(ep, 1u, kept);
            r.enqueue_terra(ep, 1u, 0u, kept);
            CHECK(r.peers.at(1u).renames.size() == 256u && r.peers.at(1u).terra.size() == 64u);

            // Live-update entry #1 to New_1 / 0.85, then push 260 more renames and 70 more terra records
            // so even entry #1 is evicted after the live broadcast.
            std::map<uint32_t, std::string> guest_star;
            std::map<uint32_t, float> guest_atmo;
            r.put_rename(ep, 1u, 1u, "New_1", kept);
            guest_star[1u] = "New_1"; // live broadcast received by peer 1
            r.put_terra(ep, 1u, SimTerra{{0.85f, 0.2f, 0.2f}}, kept);
            guest_atmo[1u] = 0.85f;   // live broadcast received by peer 1

            for (uint32_t i = 257; i <= 520; i++) {
                uint64_t ev = r.put_rename(ep, 1u, i, "Fresh_" + std::to_string(i), kept);
                CHECK(ev != 0u);
                guest_star[i] = "Fresh_" + std::to_string(i);
            }
            for (uint32_t i = 65; i <= 140; i++) {
                uint32_t ev = r.put_terra(ep, i, SimTerra{{0.6f, 0.6f, 0.6f}}, kept);
                CHECK(ev != 0u);
                guest_atmo[i] = 0.6f;
            }
            CHECK(r.renames.size() == 256u && kept.size() == 64u);

            // Drain peer 1's remaining queues: evicted old entries must NOT be emitted or revive Old_1 / 0.2.
            size_t emitted_ren = 0, emitted_ter = 0;
            while (!r.peers.at(1u).renames.empty() || !r.peers.at(1u).terra.empty()) {
                emitted_ren += r.drain_renames_peer(
                    ep, 1u, kept, [&](uint8_t, uint32_t id, const std::string& nm) { guest_star[id] = nm; });
                emitted_ter += r.drain_terra_peer(
                    ep, 1u, kept, [&](uint32_t pid, const SimTerra& tv) { guest_atmo[pid] = tv.v[0]; });
            }
            CHECK(emitted_ren == 0u && emitted_ter == 0u);
            CHECK(guest_star[1u] == "New_1");
            CHECK(std::fabs(guest_atmo[1u] - 0.85f) < 1e-6f);

            // A newly joining peer 2 receives the latest 256 renames (including 520) and 64 terra records (140).
            r.enqueue_renames(ep, 2u, kept);
            r.enqueue_terra(ep, 2u, 0u, kept);
            CHECK(r.peers.at(2u).renames.size() == 256u && r.peers.at(2u).terra.size() == 64u);
            std::map<uint32_t, std::string> p2_star;
            std::map<uint32_t, float> p2_terra;
            while (!r.peers.at(2u).renames.empty() || !r.peers.at(2u).terra.empty()) {
                r.drain_renames_peer(ep, 2u, kept,
                                     [&](uint8_t, uint32_t id, const std::string& nm) { p2_star[id] = nm; });
                r.drain_terra_peer(ep, 2u, kept,
                                   [&](uint32_t pid, const SimTerra& tv) { p2_terra[pid] = tv.v[0]; });
            }
            CHECK(p2_star.size() == 256u && p2_star[520u] == "Fresh_520" && !p2_star.count(1u));
            CHECK(p2_terra.size() == 64u && std::fabs(p2_terra[140u] - 0.6f) < 1e-6f && !p2_terra.count(1u));
        }

        // 5. World reset (epoch change & clear_all) wipes retained caches and all queued peer replays.
        {
            spacecoop::PacedWorldReplay r;
            std::unordered_map<uint32_t, SimTerra> kept;
            r.put_terra(1u, 10u, SimTerra{{0.5f, 0.5f, 0.5f}}, kept);
            r.put_rename(1u, 1u, 10u, "World1", kept);
            r.enqueue_terra(1u, 1u, 0u, kept);
            r.enqueue_renames(1u, 1u, kept);
            CHECK(!kept.empty() && !r.renames.empty() && !r.peers.empty());

            // Advancing epoch to 2 during drain drops everything without emitting a single stale packet.
            size_t stale_sent = 0;
            stale_sent += r.drain_terra_peer(2u, 1u, kept, [&](uint32_t, const SimTerra&) {});
            stale_sent += r.drain_renames_peer(2u, 1u, kept, [&](uint8_t, uint32_t, const std::string&) {});
            CHECK(stale_sent == 0u && kept.empty() && r.renames.empty() && r.peers.empty() && r.epoch == 2u);

            // Explicit clear_all on world/session reset also resets epoch and state cleanly.
            r.put_rename(2u, 0u, 20u, "World2", kept);
            r.enqueue_renames(2u, 1u, kept);
            r.clear_all(kept);
            CHECK(kept.empty() && r.renames.empty() && r.peers.empty() && r.epoch == 0u);
        }
    }
    // Space partner map-events single-owner table (63/64/65 cap, update-in-place, player/mission erase, expiry)
    {
        struct FakeEv {
            uint8_t origin = 0;
            uint8_t kind = 0;
            uint32_t source_planet = 0;
            double updated_at = 0.0;
            uint16_t remaining = 0;
        };
        spacelogic::PartnerEventsTable<FakeEv> tbl;
        for (uint64_t k = 1; k <= 63; k++)
            CHECK(tbl.upsert(k, FakeEv{(uint8_t)(k % 3), (uint8_t)(k % 3), (uint32_t)k, 100.0, (uint16_t)k}));
        CHECK(tbl.size() == 63u);
        // 64th distinct key fits at exact cap.
        CHECK(tbl.upsert(64, FakeEv{1, 2, 64, 200.0, 64}));
        CHECK(tbl.size() == 64u);
        // 65th distinct key is rejected while full.
        CHECK(!tbl.upsert(65, FakeEv{2, 0, 65, 200.0, 65}));
        CHECK(tbl.size() == 64u);
        // Updating an existing key while at 64 succeeds in place.
        CHECK(tbl.upsert(64, FakeEv{1, 2, 64, 250.0, 99}));
        CHECK(tbl.size() == 64u && tbl.entries.at(64).remaining == 99u);
        // Erasing one key frees a slot for key 65.
        CHECK(tbl.erase(1) == 1u);
        CHECK(tbl.upsert(65, FakeEv{2, 0, 65, 300.0, 65}));
        CHECK(tbl.size() == 64u);
        // Mission-specific erase removes only matching (origin, kind==2, source_planet).
        CHECK(tbl.erase_if([](uint64_t, const FakeEv& ev) {
            return ev.origin == 1 && ev.kind == 2 && ev.source_planet == 64u;
        }) == 1u);
        CHECK(!tbl.entries.count(64));
        // Player leave erase removes all entries owned by origin 2.
        size_t p2_removed = tbl.erase_if([](uint64_t, const FakeEv& ev) { return ev.origin == 2; });
        CHECK(p2_removed > 0u);
        for (const auto& [k, ev] : tbl.entries)
            CHECK(ev.origin != 2);
        // 600 s TTL expiry keeps entries with now - updated_at <= 600 and removes strictly older ones.
        tbl.clear();
        CHECK(tbl.upsert(1, FakeEv{1, 0, 10, 100.0, 1}));
        CHECK(tbl.upsert(2, FakeEv{1, 0, 20, 100.5, 2}));
        CHECK(tbl.expire(700.5, 600.0) == 1u); // key 1 delta=600.5 > 600 expired; key 2 delta=600.0 kept
        CHECK(tbl.size() == 1u && tbl.entries.count(2) == 1u);
    }
    // BUG-2241: K_TERRA_REC intake classifies away receivers into synchronous pending queue
    // without passing through defer_world_op (which drops tasks while !in_space).
    {
        using spacelogic::TerraRecIntake;
        using spacelogic::classify_terra_rec_intake;
        CHECK(classify_terra_rec_intake(false, true, true, true) == TerraRecIntake::RejectInvalid);
        CHECK(classify_terra_rec_intake(false, false, true, true) == TerraRecIntake::RejectInvalid);
        CHECK(classify_terra_rec_intake(true, true, true, true) == TerraRecIntake::DeferApplyInSpace);
        CHECK(classify_terra_rec_intake(true, true, true, false) == TerraRecIntake::DeferApplyInSpace);
        CHECK(classify_terra_rec_intake(true, false, true, true) == TerraRecIntake::QueueAwayPending);
        CHECK(classify_terra_rec_intake(true, false, true, false) == TerraRecIntake::DropAwaySkipped);
        CHECK(classify_terra_rec_intake(true, false, false, true) == TerraRecIntake::DropAwaySkipped);
        CHECK(classify_terra_rec_intake(true, false, false, false) == TerraRecIntake::DropAwaySkipped);
    }
    printf(g_fail ? "space_tests: %d FAILED\n" : "space_tests: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
