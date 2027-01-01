// Native tests for net/validate.h (make test; built with AddressSanitizer): the checks the
// message handlers of the mod use for what other players send.
#include <cmath>
#include <cstdio>
#include <fstream>
#include <regex>
#include <set>
#include <cstring>
#include <sstream>
#include <limits>
#include <memory>
#include <vector>

#include "net/buffer.h"
#include "net/give_target.h"
#include "net/validate.h"
#include "net/compat.h"
#include "net/manifest.h"
#include "manifest_golden.h"
#include "dna_route.h"
#include "dna_ledger.h"
#include "dna_pace.h"
#define DNA_SESSION_PURE_ONLY
#include "session_glue.cpp"
#undef DNA_SESSION_PURE_ONLY
#include "host_world.h"
#include "i18n.h"
#include "settings_core.h"
#include "find_core.h"
#include "net/shared_ledger.h"
#include "net/held_cmds.h"
#include "net/sreport.h"
#include <string>
#include <deque>
#include <functional>

#include "world_path.h"
#include "world_rx.h"
#define WSYNC_PORTABLE_ONLY
#include "wsync.h"
#undef WSYNC_PORTABLE_ONLY
#define VOTE_PURE_ONLY
#include "vote.cpp"
#undef VOTE_PURE_ONLY
#include "realign_rule.h"
#include "model_paint.h"
#define COOP_UI_PURE_HELPERS_ONLY
#include "coop_ui.h"
#include "actor_scope.h"
#include "history_logic.h"
#include "wire/history.h"
#include "../../sporekit/task_drop.h"
#include "../updater/sha256.cpp"
#include "../updater/pack.cpp"

using namespace net;

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

// a piece in a heap block of exactly its size (ASan sees reads past it)
static Chunk add(ChunkRx& rx, uint32_t id, uint32_t total, uint32_t off, size_t n, uint8_t fill, size_t chunk = 900)
{
    std::unique_ptr<uint8_t[]> p(new uint8_t[n ? n : 1]);
    for (size_t i = 0; i < n; i++)
        p[i] = (uint8_t)(fill + i);
    return chunk_add(rx, id, total, off, p.get(), n, chunk, 8u << 20);
}

// BUG-0693: a guest's command held while the host's stage is away runs once, in order, in the same world only
static void test_held_cmds()
{
    HeldCommands h;
    const uint8_t a[] = {2, 7}, b[] = {3, 9, 9};
    h.push(1, a, sizeof a, 5, 10.0);
    h.push(2, b, sizeof b, 5, 11.0);
    std::vector<uint8_t> ran;
    h.drain(5, 20.0, [&](const HeldCommands::Cmd& c) { ran.push_back(c.bytes[0]); });
    CHECK(ran.size() == 2 && ran[0] == 2 && ran[1] == 3 && h.q.empty() && h.run == 2);
    h.push(1, a, sizeof a, 5, 0.0);   // another world when back: dropped
    h.push(1, a, sizeof a, 6, 0.0);   // too old: dropped (past kMaxAge)
    h.push(2, a, sizeof a, 6, 300.0); // BUG-1804: 5-min editor visit still runs (within kMaxAge = 600 s)
    h.push(3, b, sizeof b, 6, HeldCommands::kMaxAge - 20.0); // the same world, in time: runs
    ran.clear();
    int drop_world = 0, drop_age = 0;
    h.drain(
        6, HeldCommands::kMaxAge + 30.0,
        [&](const HeldCommands::Cmd& c) { ran.push_back(c.from); },
        [&](const HeldCommands::Cmd&, bool wrong_world) {
            if (wrong_world)
                drop_world++;
            else
                drop_age++;
        });
    CHECK(ran.size() == 2 && ran[0] == 2 && ran[1] == 3 && h.dropped == 2 && drop_world == 1 && drop_age == 1);
    for (int i = 0; i < 40; i++)
        h.push(1, a, sizeof a, 1, 0.0);
    CHECK(h.q.size() == HeldCommands::kMax && h.dropped == 2 + 8);
    h.forget(1);
    CHECK(h.q.empty());
}

static void test_chunks()
{
    printf("chunk assembly\n");
    {   // a buffer in three pieces, in any order, repeats ignored
        ChunkRx rx;
        CHECK(add(rx, 7, 2000, 900, 900, 9) == Chunk::Partial);
        CHECK(add(rx, 7, 2000, 900, 900, 9) == Chunk::Partial);
        CHECK(add(rx, 7, 2000, 1800, 200, 18) == Chunk::Partial);
        CHECK(add(rx, 7, 2000, 0, 900, 0) == Chunk::Complete);
        CHECK(rx.data.size() == 2000 && rx.data[0] == 0 && rx.data[900] == 9 && rx.data[1999] == (uint8_t)(18 + 199));
    }
    {   // an empty buffer is one empty piece
        ChunkRx rx;
        CHECK(add(rx, 3, 0, 0, 0, 0) == Chunk::Complete);
        CHECK(rx.data.empty());
    }
    {   // id 0 starts a buffer like any other id
        ChunkRx rx;
        CHECK(add(rx, 0, 1000, 900, 100, 1) == Chunk::Partial);
        CHECK(rx.data.size() == 1000);
    }
    {   // later pieces of the same buffer with another total (larger) never write past it
        ChunkRx rx;
        CHECK(add(rx, 5, 1000, 900, 100, 0) == Chunk::Partial);
        CHECK(add(rx, 5, 1u << 20, 900 * 100, 900, 0) == Chunk::Drop);
        CHECK(add(rx, 5, 1u << 20, 900, 900, 0) == Chunk::Drop);
        CHECK(add(rx, 5, 1u << 20, 0, 900, 0) == Chunk::Drop);
        CHECK(rx.data.size() == 1000 && rx.have == 100);
    }
    {   // the first piece sets the size: a piece claiming a larger total is dropped, not written
        ChunkRx rx;
        CHECK(add(rx, 6, 1000, 0, 900, 0) == Chunk::Partial);
        CHECK(add(rx, 6, 4000, 1800, 900, 0) == Chunk::Drop);
        CHECK(rx.data.size() == 1000 && rx.have == 900);
    }
    {   // pieces that do not fit the buffer's layout
        ChunkRx rx;
        CHECK(add(rx, 1, 2000, 450, 900, 0) == Chunk::Drop);  // not at a piece start
        CHECK(add(rx, 1, 2000, 0, 899, 0) == Chunk::Drop);    // too short (a hole)
        CHECK(add(rx, 1, 2000, 0, 901, 0) == Chunk::Drop);    // too long
        CHECK(add(rx, 1, 2000, 1800, 300, 0) == Chunk::Drop); // past the end
        CHECK(add(rx, 1, 2000, 2700, 0, 0) == Chunk::Drop);   // beyond the buffer
        CHECK(add(rx, 1, 2000, 2000, 0, 0) == Chunk::Drop);   // an empty piece at the end
        CHECK(add(rx, 1, (8u << 20) + 1, 0, 900, 0) == Chunk::Drop);
        CHECK(!rx.started);
    }
    {   // a new id replaces an unfinished buffer
        ChunkRx rx;
        CHECK(add(rx, 1, 2000, 0, 900, 0) == Chunk::Partial);
        CHECK(add(rx, 2, 100, 0, 100, 0) == Chunk::Complete);
        CHECK(rx.id == 2 && rx.data.size() == 100);
    }
}

static bool g_nofix = false;

static void test_cycle()
{
    printf("snapshot chunk numbers\n");
    CHECK(cycle_chunk_ok(0, 1));
    CHECK(cycle_chunk_ok(2, 3));
    CHECK(!cycle_chunk_ok(0, 0));
    CHECK(!cycle_chunk_ok(3, 3));
    CHECK(!cycle_chunk_ok(255, 1));
    // BUG-0612 (net.cycle_order): a late chunk of an older cycle is dropped, the newer cycle completes
    CHECK(cycle_order(5, 4, true) == Cycle::Newer);
    CHECK(cycle_order(3, 4, true) == Cycle::Older);
    CHECK(cycle_order(4, 4, true) == Cycle::Same);
    CHECK(cycle_order(0, 0xFFFF, true) == Cycle::Newer); // the counter wraps
    CHECK(cycle_order(0xFFFF, 0, true) == Cycle::Older);
    CHECK(cycle_order(9, 0, false) == Cycle::Newer);
    const bool fix = !g_nofix;
    CycleTracker t;
    bool started = false;
    CHECK(t.begin(5, fix, &started) && started);
    t.add(0);
    CHECK(t.begin(5, fix, &started) && !started);
    t.add(1);
    bool late = t.begin(4, fix); // cycle 4's last chunk, late (behind cycle 5's first two)
    if (late)
        t.add(2);
    CHECK(!late);
    if (t.begin(5, fix))
        t.add(2);
    CHECK(t.complete(3));
    CHECK(t.older == (fix ? 1u : 0u));
    t.reset();
    CHECK(!t.have && t.count() == 0);
    t.begin(1, fix);
    t.add(200);
    CHECK(t.count() == 1 && !t.complete(2));
}

static void test_space_origin()
{
    printf("MSG_SPACE header\n");
    // host: a guest's message speaks for that guest
    CHECK(space_origin_ok(true, 2, 2, 1));
    CHECK(space_origin_ok(true, 2, 2, 21));  // contracts K_ACCEPT
    CHECK(!space_origin_ok(true, 2, 0, 1));  // as the host
    CHECK(!space_origin_ok(true, 2, 3, 10)); // as another guest
    CHECK(!space_origin_ok(true, 0, 0, 1));
    for (uint8_t k : {20, 22, 32, 50, 52, 57}) {
        CHECK(space_host_only(k));
        CHECK(!space_origin_ok(true, 2, 2, k)); // a guest never sends these
        CHECK(space_origin_ok(false, 0, 0, k));
        CHECK(!space_origin_ok(false, 0, 2, k)); // relayed from a guest
    }
    // guest: everything comes from the host; a relayed guest message keeps its origin
    CHECK(space_origin_ok(false, 0, 2, 10));
    CHECK(space_origin_ok(false, 0, 0, 1));
    CHECK(!space_origin_ok(false, 1, 1, 1));
    for (uint8_t k : {1, 2, 3, 4, 5, 6, 10, 11, 21, 30, 31, 33, 34, 40, 41, 42, 51, 53, 54, 55, 56, 60, 61, 70, 76})
        CHECK(!space_host_only(k));
}

// BUG-1041: one direction table (space_dir) for every MSG_SPACE kind; every kind declared in a space source file must
// be in it. --nofix: the old list of six host-only kinds
static void test_space_dir()
{
    printf("MSG_SPACE direction table (BUG-1041)\n");
    const bool fix = !g_nofix;
    int bad = 0;
    for (uint8_t k : {12, 78, 80, 86, 20, 22, 32, 50, 52, 57}) {
        bool host_only = space_host_only(k, fix), guest_blocked = !space_origin_ok(true, 2, 2, k, fix),
             relayed_blocked = !space_origin_ok(false, 0, 2, k, fix);
        if (!host_only || !guest_blocked || !relayed_blocked) {
            printf("  kind %u from a guest: host-only %d, refused by the host %d, refused relayed %d\n", k, host_only,
                   guest_blocked, relayed_blocked);
            bad++;
        }
        CHECK(space_origin_ok(false, 0, 0, k, fix)); // the host's own
    }
    // guest-only kinds never come with the host's origin; a guest's own (relayed) is fine
    for (uint8_t k : {13, 21, 33, 51, 55, 56, 77, 79, 81, 85, 87}) {
        if (space_origin_ok(false, 0, 0, k, fix)) {
            printf("  guest-only kind %u with the host's origin: taken\n", k);
            bad++;
        }
        CHECK(space_origin_ok(true, 2, 2, k, fix) && space_origin_ok(false, 0, 2, k, fix));
    }
    CHECK(bad == 0);
    // any-direction kinds pass both ways
    for (uint8_t k : {1, 5, 10, 11, 30, 40, 53, 54, 60, 70, 76})
        CHECK(space_dir(k) == SpaceDir::Any && space_origin_ok(true, 2, 2, k) && space_origin_ok(false, 0, 0, k) &&
              space_origin_ok(false, 0, 2, k));
    // every kind declared in the files that send MSG_SPACE (enum Kind values 1..99) has a direction
    int listed = 0, missing = 0;
    for (const char* f : {"spacecoop", "space_map", "space_contracts", "space_diplomacy", "space_finale", "space_rivalry",
                          "space_allies", "space_trade", "space_planets", "space_badges", "space_eco"}) {
        std::string src;
        for (std::string cand :
             {std::string("mods/coop/") + f + ".cpp", std::string("mods/coop/") + f + ".h",
              std::string("mods/coop/") + f + "_internal.h"}) {
            std::ifstream in(cand);
            if (!in)
                continue;
            std::stringstream ss;
            ss << in.rdbuf();
            std::string s = ss.str();
            if (s.find("enum Kind : uint8_t") != std::string::npos) {
                src = std::move(s);
                break;
            }
        }
        if (src.empty()) {
            printf("  %s.cpp: no enum Kind\n", f);
            missing++;
            continue;
        }
        // the enum of the kinds: the first `enum ... Kind : uint8_t {` .. `}` of the file
        size_t a = src.find("enum Kind : uint8_t");
        size_t e = a == std::string::npos ? a : src.find("};", a); // (the comments hold braces)
        if (a == std::string::npos || e == std::string::npos) {
            printf("  %s.cpp: no enum Kind\n", f);
            missing++;
            continue;
        }
        std::string body = src.substr(a, e - a);
        std::regex kre("K_[A-Z0-9_]+\\s*=\\s*([0-9]+)");
        for (std::sregex_iterator it(body.begin(), body.end(), kre), end; it != end; ++it) {
            int k = std::stoi((*it)[1]);
            listed++;
            if (k < 1 || k > 255 || space_dir((uint8_t)k) == SpaceDir::Unknown) {
                printf("  %s.cpp: kind %d has no direction in space_dir (net/validate.h)\n", f, k);
                missing++;
            }
        }
    }
    printf("  %d kinds in the space sources, %d without a direction\n", listed, missing);
    CHECK(listed >= 49 && missing == 0);
}

// BUG-1048: a received world effect (pool 5) with a scale of 0, below 0 or huge was created by the game. --nofix: the
// check before (finite numbers and the position only)
static void test_effect_xf()
{
    printf("received world effect transform (BUG-1048)\n");
    const bool fix = !g_nofix;
    auto xf = [](float scale) {
        std::vector<float> f(16, 0.f);
        f[0] = 10, f[1] = 20, f[2] = 30, f[3] = scale;
        f[4] = f[8] = f[12] = 1; // the matrix
        return f;
    };
    CHECK(effect_xf_ok(xf(1).data(), 1e5f, fix) && effect_xf_ok(xf(1000).data(), 1e5f, fix));
    int taken = 0;
    for (float sc : {0.f, -1.f, 1e30f, 1001.f})
        taken += effect_xf_ok(xf(sc).data(), 1e5f, fix);
    printf("  scales 0, -1, 1e30, 1001: %d of 4 taken\n", taken);
    CHECK(taken == 0);
    auto far = xf(1);
    far[1] = 2e5f;
    CHECK(!effect_xf_ok(far.data(), 1e5f, fix));
    auto nan = xf(1);
    nan[9] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!effect_xf_ok(nan.data(), 1e5f, fix));
}

static void test_numbers()
{
    printf("numbers from the wire\n");
    float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(sane_damage(12.5f, 100) == 12.5f);
    CHECK(sane_damage(-5, 100) == 0);
    CHECK(sane_damage(nan, 100) == 0);
    CHECK(sane_damage(inf, 100) == 0);
    CHECK(sane_damage(-inf, 100) == 0);
    CHECK(sane_damage(1e9f, 100) == 100);
    float ok3[3] = {1, 2, 3}, bad3[3] = {1, nan, 3};
    CHECK(finite3(ok3) && !finite3(bad3));
    int t = -1;
    CHECK(money_total(999, 1000, t) && t == 999000);
    CHECK(!money_total(999, 0x7FFFFFFF, t));
    CHECK(!money_total(3, 0x40000000, t));
    CHECK(!money_total(-1, 5, t) && !money_total(5, -1, t));
    CHECK(money_total(0, 0, t) && t == 0);
    // BUG-1110: reported budgets in the game's range, the merge sum in 64 bits and clamped once
    CHECK(money_in_range(0) && money_in_range(kMoneyMax) && !money_in_range(-1) && !money_in_range(kMoneyMax + 1ll));
    CHECK(!money_in_range(0x7FFFFFFF) && !money_in_range(-99999999));
    std::vector<int> big = {0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF};
    int wrapped = 0;
    for (int v : big)
        wrapped = (int)((unsigned)wrapped + (unsigned)v); // the 0.7.14 int sum (as the hardware wraps it)
    int s = money_sum(big.begin(), big.end());
    printf("  merge of three INT_MAX budgets: int sum %d, money_sum %d\n", wrapped, s);
    CHECK(s == kMoneyMax && !money_in_range(wrapped)); // the int sum is outside the game range (or negative)
    std::vector<int> mixed = {5000, -99999999, 7000};
    CHECK(money_sum(mixed.begin(), mixed.end()) == 0);
    std::vector<int> ok = {1000, 2000, 3000};
    CHECK(money_sum(ok.begin(), ok.end()) == 6000);
    CHECK(money_clamp(-5) == 0 && money_clamp(123) == 123 && money_clamp(1ll << 40) == kMoneyMax);
}

struct FakeSess {
    struct P {
        uint8_t id;
    };
    std::vector<P> v;
    std::vector<P> players() const { return v; }
};

static void test_players()
{
    printf("player ids\n");
    FakeSess s{{{0}, {2}}};
    CHECK(is_player(s, 0) && is_player(s, 2));
    CHECK(!is_player(s, 1) && !is_player(s, 0xFF));
}

static void test_give_target()
{
    printf("gift recipient (BUG-0075)\n");
    // three players, guest 2 picks guest 1: the gift goes to 1, not to the host
    CHECK(give_target({0, 1, 2}, 2, 1) == 1);
    CHECK(give_target({0, 1, 2}, 2, 1, false) == 0); // the old behaviour: always the first other player
    // nothing picked yet, or the pick left, or the pick is me: the first other player
    CHECK(give_target({0, 1, 2}, 2, kNoGiveTarget) == 0);
    CHECK(give_target({0, 2}, 2, 1) == 0);
    CHECK(give_target({0, 1, 2}, 0, 0) == 1);
    CHECK(give_target({2, 0, 1}, 0, kNoGiveTarget) == 1);
    CHECK(give_target({1}, 1, 0) == kNoGiveTarget); // alone
    // cycling goes through every other player and wraps
    CHECK(give_target_next({0, 1, 2, 3}, 1, kNoGiveTarget) == 2);
    CHECK(give_target_next({0, 1, 2, 3}, 1, 2) == 3);
    CHECK(give_target_next({0, 1, 2, 3}, 1, 3) == 0);
    CHECK(give_target_next({0, 1, 2, 3}, 1, 0) == 2);
    CHECK(give_target_next({0, 1}, 1, 0) == 0);
    CHECK(give_target_next({1}, 1, 0) == kNoGiveTarget);
}

// make test runs it with the fixes; `validate_tests --nofix` runs the checks of the wave 5 fixes
// with their switches off: they must fail

static void test_give_pick_leave()
{
    printf("gift pick after its player left (BUG-0234)\n");
    const bool fix = !g_nofix;
    // guest 2 picked guest 1; 1 leaves, a newcomer gets id 1: the gift goes to the first other player
    uint8_t pick = give_pick_after_leave(1, 1, fix);
    CHECK(give_target({0, 1, 2}, 2, pick) == 0);
    CHECK(give_pick_after_leave(3, 1, fix) == 3); // another player left: the pick stays
}

static void test_dna_ledger()
{
    printf("shared DNA tells where it came from (dna_ledger.h, the player request of 2026-11-01)\n");
    using namespace dna_ledger;
    // a guest's credited kill: the game's gains within kCreditSec are that guest's hunt
    Credit c;
    CHECK(c.gain(5, 10.0).cause == Cause::Host && c.gain(5, 10.0).player == 0);
    c.kill(2, 10.0);
    CHECK(c.gain(7, 10.1).cause == Cause::Hunt && c.gain(7, 10.1).player == 2);
    CHECK(c.gain(7, 10.0 + kCreditSec + 0.1).cause == Cause::Host);
    // the ledger text
    CHECK(causes_text({}) == "unknown");
    CHECK(causes_text({{Cause::Hunt, 1, 12}, {Cause::Host, 0, 5}}) == "hunt:1+12,host:0+5");
    // who sees a notice: the host only a guest's hunt; a guest every partner's gain and its own kill
    CHECK(worth_a_notice({Cause::Hunt, 1, 12}, 0) && !worth_a_notice({Cause::Host, 0, 12}, 0));
    CHECK(!worth_a_notice({Cause::Earned, 1, 12}, 0));
    CHECK(worth_a_notice({Cause::Host, 0, 12}, 1) && worth_a_notice({Cause::Hunt, 1, 12}, 1));
    CHECK(worth_a_notice({Cause::Earned, 2, 3}, 1) && !worth_a_notice({Cause::Earned, 1, 3}, 1));
    CHECK(!worth_a_notice({Cause::Host, 0, 0.4f}, 1) && !worth_a_notice({Cause::Host, 0, -10}, 1));
    // gathered: three kills of the pack in a row are one notice, then not again for kGap
    Notices n;
    n.add(Cause::Host, 0, 5, 1.0);
    n.add(Cause::Host, 0, 7, 1.5);
    n.add(Cause::Hunt, 2, 4, 1.6);
    CHECK(n.due(2.0).empty()); // still gathering
    auto d = n.due(2.6);
    CHECK(d.size() == 1 && d[0].cause == Cause::Host && d[0].amount == 12);
    n.add(Cause::Host, 0, 3, 3.0);
    CHECK(n.due(5.0).empty()); // the hunt is due, the gap is not over
    d = n.due(2.7 + kGap);
    CHECK(d.size() == 2);
    CHECK(notice_text({Cause::Hunt, 2, 12}, "Bob", false) == "+12 DNA from Bob's hunt");
    CHECK(notice_text({Cause::Hunt, 1, 9}, "Bob", true).rfind("+9 DNA from your hunt", 0) == 0);
    // Cell: a partner's meals, gathered longer (BUG-2255: raw food units are never mislabelled as "(DNA)")
    CHECK(notice_text({Cause::Meal, kPartners, 20}, "", false) == "+20 food from your partners' meals");
    CHECK(notice_text({Cause::Meal, 1, 84, 5}, "Bob", false) == "+84 food (+5 DNA) from Bob's meals");
    CHECK(notice_text({Cause::Meal, kPartners, 30, 2}, "", false) == "+30 food (+2 DNA) from your partners' meals");
    CHECK(notice_text({Cause::Meal, 1, 10, 0}, "Bob", false) == "+10 food from Bob's meals");
    CHECK(worth_a_notice({Cause::Meal, 1, 8}, 0) && worth_a_notice({Cause::Meal, kPartners, 8}, 1));
    Notices m;
    m.add(Cause::Meal, 1, 4, 0.0);
    m.add(Cause::Meal, 1, 4, 5.0);
    CHECK(m.due(10.0).empty() && m.due(kGatherMeals).size() == 1);
}

static void test_dna_pace()
{
    printf("the party's DNA grows at the single-player pace (dna_pace.h, BUG-0510)\n");
    using namespace dna_pace;
    CHECK(divisor(true, 2) == 2 && divisor(true, 0) == 1 && divisor(false, 4) == 1 && divisor(true, 999) == 255);
    CHECK(share(20, 2) == 10 && share(20, 1) == 20 && share(-25, 2) == -25 && share(0, 3) == 0);
    // two players, each earns 20: the shared total grows by 20 (one player's), not 40
    CHECK(share(20, 2) + share(20, 2) == 20);
    // integer meals keep the remainder: four meals of 3 points at N=2 give 1+2+1+2 = 6
    Carry c;
    int sum = 0;
    for (int i = 0; i < 4; i++)
        sum += c.take(3, 2);
    CHECK(sum == 6);
    Carry c3; // N=3, ten meals of 1: 3 points (and the rest kept, never lost)
    sum = 0;
    for (int i = 0; i < 10; i++)
        sum += c3.take(1, 3);
    CHECK(sum == 3 && c3.rest > 0.3f && c3.rest < 0.34f);
    CHECK(c.take(-5, 2) == -5 && c.take(7, 1) == 7); // a spend / the full sum: whole
}

static void test_dna_route()
{
    printf("DNA kept while the host was away stays in its stage and world (BUG-0233)\n");
    using namespace dna_route;
    const bool fix = !g_nofix;
    const uint32_t kCell = 0x1654C00, kCreature = 0x1654C01, kTribe = 0x1654C02, kCiv = 0x1654C04,
                   kSpace = 0x1654C05, kNoStage = 0; // a menu, an editor or a load
    const uint32_t stages[] = {kCreature, kTribe, kCiv};
    // an editor or a load counts as away in Creature, Tribe and Civ only
    CHECK(away_stage(kCreature, stages, 3) && away_stage(kTribe, stages, 3) && away_stage(kCiv, stages, 3));
    CHECK(!away_stage(kCell, stages, 3) && !away_stage(kSpace, stages, 3));
    // solo DNA at the end of the away: the host back in our world (row 9)
    CHECK(solo_end(fix, true, true, kCreature, kCreature) == SoloEnd::SendBack);
    // the host loaded another save of the stage, we followed (row 10, BUG-0151)
    CHECK(solo_end(fix, false, true, kCreature, kCreature) == SoloEnd::Send || !fix);
    // the host went on to Tribe while we were away in Creature (row 11): dropped, no "is back"
    CHECK(solo_end(fix, false, true, kTribe, kCreature) == SoloEnd::Drop);
    CHECK(solo_end(fix, false, false, kCreature, kCreature) == SoloEnd::Drop); // still loading
    // owed DNA on the host (rows 13-15): world 7 is where it was owed
    CHECK(owed(fix, kNoStage, false, false, 0, 7, kCreature) == Owed::Keep);       // a menu or an editor: wait
    CHECK(owed(fix, kCreature, true, true, 7, 7, kCreature) == Owed::Pay);         // back in that world
    CHECK(owed(fix, kCreature, true, false, 7, 7, kCreature) == Owed::Keep);       // no creature yet
    CHECK(owed(fix, kCreature, true, true, 9, 7, kCreature) == Owed::Clear);       // another Creature save
    CHECK(owed(fix, kTribe, true, false, 7, 7, kCreature) == Owed::Clear);         // the next stage
    CHECK(owed(fix, kSpace, true, true, 7, 7, kCreature) == Owed::Clear);          // a captain is no creature of that world
}

// BUG-0231 (GitHub #165): "is the host's world the one I play", the DNA rows it owns, the shared hold
static void test_host_world()
{
    printf("host_world: classify, DNA rows 1-8 and 12, the shared hold (BUG-0231)\n");
    using host_world::HostWorld;
    using host_world::classify;
    const uint32_t cr = host_world::kCreature, civ = host_world::kCiv, space = 0x1654C05, adv = 0x1654C10;
    // not a connected guest, Space, adventures, menus: never gated
    CHECK(classify(false, cr, 7, true, cr, 8, 0) == HostWorld::NotGated);
    CHECK(classify(true, space, 7, true, space, 8, 0) == HostWorld::NotGated);
    CHECK(classify(true, adv, 7, false, 0, 0, 0) == HostWorld::NotGated);
    CHECK(classify(true, 0x2CCD1D2, 7, true, cr, 7, 0) == HostWorld::NotGated);
    // the host in another stage: follow_phase pulls the guest along
    CHECK(classify(true, cr, 7, true, civ, 7, 7) == HostWorld::NotGated);
    // same stage: the state decides
    CHECK(classify(true, civ, 7, true, civ, 7, 0) == HostWorld::Same);
    CHECK(classify(true, civ, 7, true, civ, 8, 7) == HostWorld::Other); // the state wins over WELCOME
    // no state yet: WELCOME's world, 0 (older host) counts as Other
    CHECK(classify(true, cr, 7, false, 0, 0, 7) == HostWorld::Same);
    CHECK(classify(true, cr, 7, false, 0, 0, 0) == HostWorld::Other);
    CHECK(classify(true, cr, 7, false, 0, 0, 9) == HostWorld::Other);
    // this machine's world unknown: Other, never Same
    CHECK(classify(true, cr, 0, true, cr, 0, 0) == HostWorld::Other);
    CHECK(classify(true, cr, 0, false, 0, 0, 0) == HostWorld::Other);
    // the host names its world in WELCOME only in a gated stage
    CHECK(host_world::welcome_world(cr, 7) == 7 && host_world::welcome_world(space, 7) == 0);
    // BUG-0420: every message type has a class (an unlisted MsgType fails the build: -Werror=switch in host_world.h);
    // the host's world state is dropped while elsewhere, a type this build does not know too (default deny)
    // BUG-0709: another Space save than the host's (both known); unknown or another mode: not held.
    // Space-preserving submodes (Editor / Edit / Scenario) keep the host's Space save open so a guest
    // in its own Space save stays protected while the host visits an editor.
    CHECK(host_world::space_other(true, space, 5, true, space, 6));
    CHECK(host_world::space_other(true, space, 5, true, host_world::kEditor, 6));
    CHECK(host_world::space_other(true, space, 5, true, host_world::kEdit, 6));
    CHECK(host_world::space_other(true, space, 5, true, host_world::kScenario, 6));
    // BUG-2121: tri-state SpaceWorld decision preserves mismatch across kLoad and requires positive Same evidence
    using host_world::SpaceWorld;
    CHECK(host_world::space_other(true, space, 222, true, host_world::kLoad, 111));
    CHECK(!host_world::space_other(true, space, 111, true, host_world::kLoad, 111));
    CHECK(host_world::classify_space_world(true, space, 111, false, 0, 111) == SpaceWorld::Same);
    CHECK(host_world::classify_space_world(true, space, 222, false, 0, 111) == SpaceWorld::Other);
    CHECK(host_world::classify_space_world(true, space, 222, false, 0, 0) == SpaceWorld::Unresolved);
    CHECK(host_world::classify_space_world(true, space, 0, false, 0, 111) == SpaceWorld::Unresolved);
    CHECK(host_world::classify_space_world(true, space, 111, true, host_world::kSpace, 111) == SpaceWorld::Same);
    CHECK(host_world::classify_space_world(true, space, 111, true, host_world::kEdit, 111) == SpaceWorld::Same);
    CHECK(host_world::classify_space_world(true, space, 111, true, host_world::kEditor, 111) == SpaceWorld::Same);
    CHECK(host_world::classify_space_world(true, space, 111, true, host_world::kScenario, 111) == SpaceWorld::Same);
    CHECK(host_world::classify_space_world(true, space, 111, true, host_world::kLoad, 111) == SpaceWorld::Unresolved);
    CHECK(host_world::classify_space_world(true, space, 222, true, host_world::kLoad, 111) == SpaceWorld::Other);
    CHECK(host_world::classify_space_world(true, space, 222, true, host_world::kLoad, 0, true) == SpaceWorld::Other);
    CHECK(host_world::classify_space_world(true, space, 222, true, host_world::kSpace, 0) == SpaceWorld::Unresolved);
    CHECK(host_world::classify_space_world(true, space, 222, true, 0x2CCD1D2u, 111) == SpaceWorld::Unresolved);
    CHECK(host_world::classify_space_world(true, space, 222, true, cr, 111) == SpaceWorld::Unresolved);
    CHECK(host_world::classify_space_world(false, space, 111, true, space, 111) == SpaceWorld::Unresolved);
    {
        host_world::SpaceWorldTracker tr;
        CHECK(tr.step(true, space, 222, true, space, 111) == SpaceWorld::Other && tr.confirmed_other);
        CHECK(tr.step(true, space, 222, true, host_world::kEdit, 111) == SpaceWorld::Other && tr.confirmed_other);
        CHECK(tr.step(true, space, 222, true, host_world::kLoad, 111) == SpaceWorld::Other && tr.confirmed_other);
        CHECK(tr.step(true, space, 0, true, host_world::kLoad, 111) == SpaceWorld::Other && tr.confirmed_other);
        CHECK(tr.step(true, space, 222, true, host_world::kScenario, 111) == SpaceWorld::Other && tr.confirmed_other);
        // Host switches legitimately to save 222 via menu -> load -> space
        CHECK(tr.step(true, space, 222, true, 0x2CCD1D2u, 111) == SpaceWorld::Unresolved);
        CHECK(tr.step(true, space, 222, true, host_world::kLoad, 111) == SpaceWorld::Other);
        CHECK(tr.step(true, space, 222, true, host_world::kSpace, 222) == SpaceWorld::Same && !tr.confirmed_other);
        // Disconnect resets tracker cleanly
        CHECK(tr.step(true, space, 222, true, space, 111) == SpaceWorld::Other && tr.confirmed_other);
        CHECK(tr.step(false, space, 222, false, 0, 0) == SpaceWorld::Unresolved && !tr.confirmed_other);
    }
    CHECK(!host_world::space_other(true, space, 5, true, host_world::kEditor, 5));
    CHECK(!host_world::space_other(true, space, 5, true, host_world::kEdit, 5));
    CHECK(!host_world::space_other(true, space, 5, true, space, 5) && !host_world::space_other(true, space, 0, true, space, 6));
    CHECK(!host_world::space_other(true, space, 5, true, space, 0) && !host_world::space_other(true, space, 5, true, cr, 6));
    CHECK(!host_world::space_other(false, space, 5, true, space, 6) && !host_world::space_other(true, cr, 5, true, space, 6));
    CHECK(host_world::welcome_world(space, 7, 9) == 9 && host_world::welcome_world(cr, 7, 9) == 7);
    // BUG-0933: the host's save follows the host (its state in a gated stage, never 0); announced when it changed
    CHECK(host_world::host_save_now(5, true, cr, 6) == 6 && host_world::host_save_now(5, true, space, 6) == 5);
    CHECK(host_world::host_save_now(5, true, cr, 0) == 5 && host_world::host_save_now(5, false, cr, 6) == 5);
    CHECK(host_world::announce_world(6, 5) && !host_world::announce_world(6, 6) && !host_world::announce_world(0, 5));
    // O1 (BUG-0801, BUG-0809): the host's view of one guest is that guest's own classify()
    CHECK(host_world::peer_elsewhere(true, cr, 8, cr, 7) && host_world::peer_elsewhere(true, cr, 0, cr, 7));
    CHECK(!host_world::peer_elsewhere(true, cr, 7, cr, 7) && !host_world::peer_elsewhere(false, cr, 8, cr, 7));
    CHECK(!host_world::peer_elsewhere(true, 0x2CCD1D2, 8, cr, 7) && !host_world::peer_elsewhere(true, civ, 8, cr, 7));
    CHECK(host_world::peer_here(true, cr, 7, cr, 7) && !host_world::peer_here(true, cr, 8, cr, 7));
    CHECK(!host_world::peer_here(true, 0x2CCD1D2, 7, cr, 7) && !host_world::peer_here(true, cr, 0, cr, 0) &&
          !host_world::peer_here(false, cr, 7, cr, 7));
    // BUG-0797: the host in another stage (not a menu / editor / load)
    const uint32_t cell = host_world::kCell;
    CHECK(host_world::host_in_other_stage(true, cell, true, cr) && host_world::host_in_other_stage(true, cell, true, space));
    CHECK(!host_world::host_in_other_stage(true, cell, true, cell) && !host_world::host_in_other_stage(true, cell, true, 0x2CCD1D2));
    CHECK(!host_world::host_in_other_stage(false, cell, true, cr) && !host_world::host_in_other_stage(true, cell, false, cr) &&
          !host_world::host_in_other_stage(true, space, true, cr));
    CHECK(host_world::msg_class(net::MSG_HOST_WORLD) == host_world::MsgClass::Session);
    using host_world::MsgClass;
    using host_world::msg_class;
    using host_world::world_state_msg;
    CHECK(msg_class(net::MSG_CHAT) == MsgClass::Session && msg_class(net::MSG_VOTE) == MsgClass::Session);
    CHECK(msg_class(net::MSG_SPECIES) == MsgClass::HostWorld && msg_class(net::MSG_WSTATE) == MsgClass::HostWorld);
    CHECK(msg_class(net::MSG_NPC_STATE) == MsgClass::Module && msg_class(net::MSG_UFO_HIT) == MsgClass::Module);
    CHECK(msg_class(0) == MsgClass::Unknown && msg_class(200) == MsgClass::Unknown && msg_class(44 + 100) == MsgClass::Unknown);
    CHECK(world_state_msg(net::MSG_DNA, true, true) && world_state_msg(net::MSG_DNA, false, false));
    CHECK(world_state_msg(net::MSG_CIV_STATE, true, true) && !world_state_msg(net::MSG_CIV_STATE, true, false));
    CHECK(world_state_msg(250, true, true) && !world_state_msg(250, false, true)); // unknown: default deny when on
    CHECK(!world_state_msg(net::MSG_VOTE, true, true) && !world_state_msg(net::MSG_NPC_STATE, true, true));
    for (int t = 0; t < 256; t++) { // the old hand list of 0.7.10 is a subset of HostWorld
        bool old = t == net::MSG_DNA || t == net::MSG_WORLD_TIME || (t >= net::MSG_CELL_STATE && t <= net::MSG_CELL_FOOD) ||
                   t == net::MSG_CELL_KO || t == net::MSG_CELL_BITTEN || t == net::MSG_TRIBE_STATE || t == net::MSG_TRIBE_CMD ||
                   t == net::MSG_SPECIES || t == net::MSG_SOCIAL || t == net::MSG_NEST || t == net::MSG_PARTS ||
                   t == net::MSG_FIELDS || t == net::MSG_WSTATE || t == net::MSG_PLAYER_RULE || t == net::MSG_MIRROR_FX;
        CHECK(!old || msg_class((uint8_t)t) == MsgClass::HostWorld);
    }

    using namespace dna_route;
    CHECK(guest_gain(false, true, true, true) == Gain::Local);  // 1
    CHECK(guest_gain(true, false, true, true) == Gain::Local);  // 1 (a loss)
    CHECK(guest_gain(true, true, true, true) == Gain::Own);     // 2: before the away row
    CHECK(guest_gain(true, true, false, true) == Gain::Solo);   // 3
    CHECK(guest_gain(true, true, false, false) == Gain::Forward); // 4-5
    CHECK(host_total(true, false, true) == Total::Pending);     // 6
    CHECK(host_total(false, true, true) == Total::Drop);        // 7
    CHECK(host_total(false, false, false) == Total::Drop);      // 7
    CHECK(host_total(false, false, true) == Total::Apply);      // 8
    CHECK(host_add(true, true) == Add::Pay && host_add(false, true) == Add::Owe && host_add(false, false) == Add::Drop); // 12

    // the shared hold: pending and in-flight changes survive it, totals are ignored while held
    SharedLedger g;
    g.pending = -300; // a spend in the shared world, just before the guest loaded its own save
    uint32_t seq = g.send();
    g.pending = -20;  // another one, not sent yet
    g.pause();
    CHECK(g.held && !g.take_total(true) && g.held); // still elsewhere: the host's total is ignored
    CHECK(g.take_total(false) && !g.held);          // back: the first total ends the hold
    double shown = g.shown(1000, true, seq - 1);    // the host has not counted the -300 yet
    CHECK(std::fabs(shown - 680) < 1e-9 && std::fabs(g.pending + 20) < 1e-9 && g.in_flight.size() == 1);
}

// F3 of 0.7.12: the session settings (settings_core.h): who may set one, the wire and the file formats, a world's open
static void test_settings()
{
    using namespace settings;
    CHECK(host_world::msg_class(net::MSG_SETTINGS) == host_world::MsgClass::Session);
    for (int i = 0; i < kCount; i++) { // declared once, unique names, defaults in range
        CHECK(kDefs[i].key && find(kDefs[i].key) == i && kDefs[i].label && kDefs[i].help && kDefs[i].group);
        CHECK(kDefs[i].def >= kDefs[i].min && kDefs[i].def <= kDefs[i].max);
    }
    CHECK(kDefs[kCellRegen].scope == Scope::Live && kDefs[kCellRegen].def == 1);
    CHECK(kDefs[kPartnerArrows].scope == Scope::Live && !kDefs[kPartnerArrows].off_in_rivals);
    CHECK(std::string(kDefs[kDnaPace].ini) == "dna_pace" && std::string(kDefs[kNpcTargets].ini) == "npcs_target_partners");
    // WP-D (BUG-1291) + BUG-1850: own DNA by default; Rivals reads it as off (own); live between 0 (own wallet) and 1 (shared)
    CHECK(kDefs[kSharedDna].def == 0 && kDefs[kSharedDna].off_in_rivals && kDefs[kSharedDna].scope == Scope::Live);
    // WP-P1 / P2 of 0.7.17 (BUG-1469): three values, the key and ini key of 0.7.16; on / off stay shared / own wallet
    {
        int x = -1;
        CHECK(kDefs[kSharedDna].max == 2 && kDefs[kSharedDna].def == kSharedDnaDefault && !kDefs[kSharedDna].ini &&
              std::string(kDefs[kSharedDna].key) == "all.shared_dna");
        CHECK(value_text(kSharedDna, 0) == "own wallet" && value_text(kSharedDna, 1) == "shared" &&
              value_text(kSharedDna, 2) == "own progress");
        CHECK(parse_value(kSharedDna, "on", x) && x == 1 && parse_value(kSharedDna, "off", x) && x == 0);
        CHECK(parse_value(kSharedDna, "2", x) && x == 2 && parse_value(kSharedDna, "own_progress", x) && x == 2 &&
              parse_value(kSharedDna, "own progress", x) && x == 2 && !parse_value(kSharedDna, "3", x));
    }
    // who sets: a guest never; a session setting only before the start; a live one any time; shared_dna 2 is session-scoped
    CHECK(can_set(kCellRegen, false, false) == Refusal::Guest && can_set(kDnaPace, false, true) == Refusal::Guest);
    CHECK(can_set(kDnaPace, true, true) == Refusal::None && can_set(kDnaPace, true, false) == Refusal::None);
    CHECK(can_set(kSharedDna, true, true, 0, 1) == Refusal::None && can_set(kSharedDna, true, true, 1, 0) == Refusal::None);
    CHECK(can_set(kSharedDna, true, true, 0, 2) == Refusal::SessionStarted &&
          can_set(kSharedDna, true, true, 2, 0) == Refusal::SessionStarted);
    CHECK(can_set(kCreatureMode, true, true) == Refusal::SessionStarted &&
          can_set(kCreatureMode, true, false) == Refusal::None);
    CHECK(can_set(kCellRegen, true, true) == Refusal::None);
    int v = -1;
    CHECK(parse_value(kCellRegen, "off", v) && v == 0 && parse_value(kCellRegen, "default", v) && v == 1);
    CHECK(!parse_value(kCellRegen, "2", v) && !parse_value(kCellRegen, "x", v) && !parse_value(kCellRegen, "", v));
    // F3 step 3 (BUG-0768) + BUG-1558: defaults are 0.7.11's behaviour; friendly fire off and Live; 2..4 players; F5's named values
    CHECK(kDefs[kFriendlyFire].def == 0 && kDefs[kFriendlyFire].scope == Scope::Live);
    CHECK(can_set(kFriendlyFire, true, true) == Refusal::None && can_set(kFriendlyFire, false, false) == Refusal::Guest);
    CHECK(kDefs[kPlayerLimit].def == 4 && kDefs[kPlayerLimit].min == 2 && kDefs[kPlayerLimit].max == 4);
    CHECK(parse_value(kPlayerLimit, "3", v) && v == 3 && !parse_value(kPlayerLimit, "1", v) && !parse_value(kPlayerLimit, "5", v));
    CHECK(!parse_value(kPlayerLimit, "on", v) && value_text(kPlayerLimit, 3) == "3");
    CHECK(kDefs[kCreatureMode].def == 0 && value_text(kCreatureMode, 0) == "own" && value_text(kCreatureMode, 1) == "host");
    CHECK(parse_value(kCreatureMode, "host", v) && v == 1 && parse_value(kCreatureMode, "own", v) && v == 0);
    CHECK(parse_value(kCreatureMode, "on", v) && v == 1 && !parse_value(kCreatureMode, "hosts", v));
    CHECK(value_name(kCellRegen, 0).empty() && value_text(kCellRegen, 0) == "off");
    for (int i = kNameTags; i < kCount; i++) // every row of step 3 but friendly fire and the creature mode is on by default
        CHECK(kDefs[i].def == (i == kFriendlyFire || i == kCreatureMode ? 0 : i == kCivOwnMoney ? kCivOwnMoneyDefault
                               : i == kLineageCells ? kLineageCellsDefault
                               : i == kPlayerLimit ? 4 : i == kPartyDifficulty ? kPartyDifficultyDefault
                               : i == kAutosave ? 2 : 1));
    // BUG-1477: cell.lineage_cells, a session switch of the Cell group, off by default (the owner's decision of 2026-11-20)
    CHECK(std::string(kDefs[kLineageCells].key) == "cell.lineage_cells" && kDefs[kLineageCells].scope == Scope::Session &&
          std::string(kDefs[kLineageCells].group) == "Cell" && kDefs[kLineageCells].max == 1 && kLineageCellsDefault == 0);
    // BUG-1468: civ.own_money, a session switch of the Civilization group, provisional default off (owner question 1)
    CHECK(std::string(kDefs[kCivOwnMoney].key) == "civ.own_money" && kDefs[kCivOwnMoney].scope == Scope::Session &&
          std::string(kDefs[kCivOwnMoney].group) == "Civilization" && kDefs[kCivOwnMoney].max == 1 && kCivOwnMoneyDefault == 0);
    // WP-R1 (BUG-1472): creature.revive, a session switch of the Creature group, its provisional default (owner question 4)
    CHECK(std::string(kDefs[kRevive].key) == "creature.revive" && kDefs[kRevive].scope == Scope::Session &&
          std::string(kDefs[kRevive].group) == "Creature" && kDefs[kRevive].max == 1 && kDefs[kRevive].def == kReviveDefault &&
          kRevive == kPackRescue + 1 && !kDefs[kRevive].ini);
    // WP-D1 (BUG-1473) + BUG-2076: all.party_difficulty is a Live choice (0..6: 100%..300% + auto), auto by default.
    CHECK(std::string(kDefs[kPartyDifficulty].key) == "all.party_difficulty" && kDefs[kPartyDifficulty].scope == Scope::Live &&
          kPartyDifficulty == kPlayerLimit + 1 && kDefs[kPartyDifficulty].max == party::kChoiceMax &&
          kDefs[kPartyDifficulty].def == kPartyDifficultyDefault);
    // E2 (BUG-0864): the host's autosave: a choice of minutes, 10 by default, Live
    CHECK(kDefs[kAutosave].scope == Scope::Live && value_text(kAutosave, 2) == "10 min" && value_text(kAutosave, 0) == "off");
    CHECK(autosave_minutes(0) == 0 && autosave_minutes(2) == 10 && autosave_minutes(5) == 60 && autosave_minutes(9) == 10);
    CHECK(parse_value(kAutosave, "off", v) && v == 0 && parse_value(kAutosave, "30 min", v) && v == 4 &&
          !parse_value(kAutosave, "6", v));
    CHECK(kCount < 255); // MSG_SETTINGS: u8 n
    // the wire: the whole table round trips; a key this build does not know is skipped; a cut message applies nothing
    Values a;
    a.v[kCellRegen] = 0;
    a.v[kDnaPace] = 0;
    net::Writer w;
    write_msg(w, a, true);
    {
        net::Reader r(w.data.data(), w.size());
        Values got;
        bool sent[kCount], st = false;
        CHECK(read_msg(r, got, sent, st) && got == a && st);
        for (bool x : sent)
            CHECK(x);
    }
    {
        net::Writer n; // a newer host: one setting more, one of ours missing
        n.u8(0); n.u8(0); n.u8(2);
        n.str8("all.future_thing"); n.u32(7);
        n.str8("cell.regen"); n.u32(0);
        net::Reader r(n.data.data(), n.size());
        Values got;
        bool sent[kCount], st = true;
        CHECK(read_msg(r, got, sent, st) && got.v[kCellRegen] == 0 && sent[kCellRegen] && !sent[kDnaPace] && !st);
        CHECK(got.v[kDnaPace] == 1); // untouched
    }
    for (size_t cut = 0; cut < w.size(); cut++) {
        net::Reader r(w.data.data(), cut);
        Values got;
        bool sent[kCount], st = false;
        CHECK(!read_msg(r, got, sent, st) && got == Values());
    }
    {
        net::Writer k; // another kind: not applied
        k.u8(1); k.u8(0); k.u8(0);
        net::Reader r(k.data.data(), k.size());
        Values got;
        bool sent[kCount], st = false;
        CHECK(!read_msg(r, got, sent, st));
    }
    // the file: round trip; another world's file (a crc collision) is not this world's; bad lines skipped
    Values d, out;
    std::string f = format_file("planet.spo", a);
    CHECK(parse_file(f, "planet.spo", d, out) && out == a);
    CHECK(!parse_file(f, "other.spo", d, out) && out == d);
    CHECK(parse_file("world planet.spo\r\ncell.regen 0\r\nnope 1\r\nall.dna_pace 9\r\n", "planet.spo", d, out) &&
          out.v[kCellRegen] == 0 && out.v[kDnaPace] == 1);
    // a world opens: the lobby's choice wins, else the stored values, else the defaults (coop.ini)
    Values cur = a, stored, defs;
    stored.v[kPackRescue] = 0;
    CHECK(on_world_open(true, true, stored, defs, cur) == Opened::Pending && cur == a);
    CHECK(on_world_open(false, true, stored, defs, cur) == Opened::Stored && cur == stored);
    CHECK(on_world_open(false, false, stored, defs, cur) == Opened::Defaults && cur == defs);
    CHECK(diff_text(defs, Values()).empty() && diff_text(stored, Values()) == "creature.pack_rescue=0");

    // BUG-1558: Rivals vs Together mode presets (rivals_preset_value, apply_mode_preset_values)
    {
        // Every preset-managed value is within its setting's [min, max]
        for (int i = 0; i < kCount; i++) {
            int rv = rivals_preset_value((Id)i);
            CHECK(rv == -1 || (rv >= kDefs[i].min && rv <= kDefs[i].max));
        }
        // GD-01, GD-02, GD-65 (BUG-1817): Key Rivals values, dynamic off_in_rivals suppression, and preserved settings
        CHECK(rivals_preset_value(kCivOwnMoney) == 1 && rivals_preset_value(kSpaceRivals) == 1);
        CHECK(rivals_preset_value(kFriendlyFire) == 0 && rivals_preset_value(kCreatureMode) == 0);
        // Space allies/finale stay enabled in Rivals (GD-01), and Together-only co-op bonuses stay -1 in preset
        // because settings::get() dynamically suppresses them per-stage via off_in_rivals (GD-65)!
        CHECK(rivals_preset_value(kSpaceAllies) == -1 && rivals_preset_value(kSpaceFinale) == -1 &&
              rivals_preset_value(kDnaPace) == -1 && rivals_preset_value(kPartyDifficulty) == -1 &&
              rivals_preset_value(kSwitchVote) == -1 && rivals_preset_value(kCellRegen) == -1 &&
              rivals_preset_value(kPackRescue) == -1 && rivals_preset_value(kTribePincer) == -1 &&
              rivals_preset_value(kCivRoles) == -1 && rivals_preset_value(kSpaceContracts) == -1 &&
              rivals_preset_value(kAdventureShared) == -1);
        CHECK(is_off_in_rivals(kDnaPace) && is_off_in_rivals(kPartyDifficulty) && is_off_in_rivals(kSwitchVote) &&
              is_off_in_rivals(kCellRegen) && is_off_in_rivals(kCellKnockout) && is_off_in_rivals(kCellRespawn) &&
              is_off_in_rivals(kPackRescue) && is_off_in_rivals(kRevive) && is_off_in_rivals(kPackHeal) &&
              is_off_in_rivals(kJointHunt) && is_off_in_rivals(kTribePincer) && is_off_in_rivals(kTribeAura) &&
              is_off_in_rivals(kTribeDuet) && is_off_in_rivals(kTribeEpic) && is_off_in_rivals(kCivRoles) &&
              is_off_in_rivals(kCivSiege) && is_off_in_rivals(kCivSwVote) && is_off_in_rivals(kSpaceDisable) &&
              is_off_in_rivals(kSpaceContracts) && is_off_in_rivals(kSpaceDiplomacy));
        CHECK(!is_off_in_rivals(kSpaceAllies) && !is_off_in_rivals(kSpaceFinale) && !is_off_in_rivals(kAdventureShared));
        CHECK(suppressed_in_rivals(kTribePincer, true) && !suppressed_in_rivals(kTribePincer, false));
        CHECK(rivals_preset_value(kPlayerLimit) == -1 && rivals_preset_value(kAutosave) == -1 &&
              rivals_preset_value(kNameTags) == -1 && rivals_preset_value(kLateJoin) == -1 &&
              rivals_preset_value(kPartnerMap) == -1 && rivals_preset_value(kSharedDna) == -1 &&
              rivals_preset_value(kNpcTargets) == -1 &&
              rivals_preset_value(kLineageCells) == -1 && rivals_preset_value(kEditorNow) == -1 &&
              rivals_preset_value(kSpaceTrade) == -1);

        // Together -> Rivals -> Together round-trip with custom coop.ini defaults & custom user lobby knobs
        Values ini_defs;
        ini_defs.v[kDnaPace] = 0;   // custom coop.ini override
        ini_defs.v[kPackHeal] = 0;  // custom coop.ini override
        ini_defs.v[kPartyDifficulty] = 2; // 150 % Together default preserved for mixed Together stages
        Values m = ini_defs;
        m.v[kPlayerLimit] = 3;      // user-chosen lobby setting: must survive switches
        m.v[kAutosave] = 4;         // user-chosen lobby setting: must survive switches
        m.v[kNameTags] = 0;         // user-chosen general setting: must survive switches
        m.v[kFriendlyFire] = 1;     // turned on before switching to Rivals: Rivals resets FF to 0 (GD-02)
        m.v[kSpaceRivals] = 0;      // explicitly off before switching to Rivals: Rivals must re-enable it

        int ch1 = apply_mode_preset_values(m, ini_defs, true);
        CHECK(ch1 > 0);
        CHECK(m.v[kFriendlyFire] == 0 && m.v[kCivOwnMoney] == 1 && m.v[kSpaceRivals] == 1 && m.v[kCreatureMode] == 0);
        // Together co-op features, Space allies/finale, and GA remain preserved for mixed campaigns!
        CHECK(m.v[kDnaPace] == 0 && m.v[kPartyDifficulty] == 2 && m.v[kSwitchVote] == 1 && m.v[kCellRegen] == 1 &&
              m.v[kPartnerArrows] == 1 && m.v[kPackRescue] == 1 && m.v[kTribePincer] == 1 && m.v[kCivRoles] == 1 &&
              m.v[kSpaceContracts] == 1 && m.v[kSpaceAllies] == 1 && m.v[kSpaceFinale] == 1 &&
              m.v[kAdventureShared] == 1);
        // Preserved user settings untouched
        CHECK(m.v[kPlayerLimit] == 3 && m.v[kAutosave] == 4 && m.v[kNameTags] == 0);
        // Applying Rivals again is idempotent (0 changes)
        CHECK(apply_mode_preset_values(m, ini_defs, true) == 0);

        // Switching back to Together restores coop.ini defaults while preserving user settings
        int ch2 = apply_mode_preset_values(m, ini_defs, false);
        CHECK(ch2 > 0);
        CHECK(m.v[kFriendlyFire] == 0 && m.v[kCivOwnMoney] == kCivOwnMoneyDefault && m.v[kSpaceRivals] == 1);
        CHECK(m.v[kDnaPace] == 0 && m.v[kPackHeal] == 0 && m.v[kPartyDifficulty] == 2);
        CHECK(m.v[kCellRegen] == 1 && m.v[kPackRescue] == 1 && m.v[kTribePincer] == 1 && m.v[kCivRoles] == 1 &&
              m.v[kSpaceContracts] == 1 && m.v[kAdventureShared] == 1);
        CHECK(m.v[kPlayerLimit] == 3 && m.v[kAutosave] == 4 && m.v[kNameTags] == 0);
        CHECK(apply_mode_preset_values(m, ini_defs, false) == 0);
    }
}

// F2 of 0.7.12 (BUG-0764): the player colours, the arrow at the screen edge
static void test_label_layout() // BUG-0949
{
    using namespace findx;
    Box hud[2] = {{0, 900, 400, 1080}, {0, 1040, 1440, 1080}}; // a minimap and a bottom bar
    // two arrow labels at the same place on the left edge: the second slides along the edge, they do not touch
    LabelIn in[4];
    in[0].box = {50, 500, 250, 522}, in[0].ax = 46, in[0].ay = 511, in[0].slide = Slide::Vertical;
    in[1] = in[0];
    // a tag whose point is under the minimap: hidden; a tag right over the bar's top: moved up off it
    in[2].box = {100, 950, 160, 970}, in[2].ax = 130, in[2].ay = 960, in[2].anchor_rule = true;
    in[3].box = {700, 1030, 760, 1050}, in[3].ax = 730, in[3].ay = 1035, in[3].anchor_rule = true;
    LabelOut out[4];
    layout(in, 4, hud, 2, 1440, 1080, out);
    CHECK(!out[0].hidden && out[0].dx == 0 && out[0].dy == 0);
    CHECK(!out[1].hidden && out[1].dx == 0 && out[1].dy != 0);
    Box b0 = in[0].box, b1 = in[1].box;
    b1.y0 += out[1].dy, b1.y1 += out[1].dy;
    CHECK(!touch(b0, b1));
    CHECK(out[2].hidden && out[2].why == 1);
    CHECK(!out[3].hidden && out[3].dy < 0);
    Box b3 = in[3].box;
    b3.y0 += out[3].dy, b3.y1 += out[3].dy;
    CHECK(!touch(b3, hud[0]) && !touch(b3, hud[1]));
    // a label with no free place at all (the screen full of HUD): hidden, not drawn over it
    Box full{0, 0, 1440, 1080};
    LabelIn one;
    one.box = {600, 500, 700, 520}, one.ax = -10, one.ay = -10;
    LabelOut o;
    layout(&one, 1, &full, 1, 1440, 1080, &o);
    CHECK(o.hidden && o.why == 2);
    // the shifts: up first for tags
    CHECK(shift_of(0, 10, true) == 0 && shift_of(1, 10, true) == -10 && shift_of(2, 10, true) == 10 && shift_of(3, 10, true) == -20);
    // a top edge arrow slides sideways
    LabelIn t[2];
    t[0].box = {600, 40, 800, 62}, t[0].slide = Slide::Horizontal, t[0].ax = 700, t[0].ay = 46;
    t[1] = t[0];
    LabelOut to[2];
    layout(t, 2, nullptr, 0, 1440, 1080, to);
    CHECK(!to[1].hidden && to[1].dy == 0 && to[1].dx != 0);
}

static void test_find()
{
    using namespace findx;
    CHECK(host_world::msg_class(net::MSG_COLORS) == host_world::MsgClass::Session);
    CHECK(settings::kDefs[settings::kPartnerMap].scope == settings::Scope::Live && settings::kDefs[settings::kPartnerMap].def == 1);
    // the palette: distinct colours, names found
    for (int i = 0; i < kColors; i++) {
        CHECK(color_find(kPalette[i].key) == i);
        for (int j = 0; j < i; j++)
            CHECK(kPalette[i].argb != kPalette[j].argb);
    }
    CHECK(color_find("3") == 3 && color_find("8") == -1 && color_find("x") == -1);
    // four players get the first four colours, distinct; a leaver's colour goes to the next newcomer
    Colors t;
    CHECK(auto_pick(t, 0) == 0 && auto_pick(t, 1) == 1 && auto_pick(t, 2) == 2 && auto_pick(t, 3) == 3);
    CHECK(auto_pick(t, 1) == 1); // keeps its own
    t.c[2] = -1;
    CHECK(auto_pick(t, 5) == 2);
    // a pick: not another player's
    CHECK(can_take(t, 0, 1) == Refused::Taken && can_take(t, 0, 0) == Refused::None && can_take(t, 0, 6) == Refused::None);
    CHECK(can_take(t, 0, 8) == Refused::Range && can_take(t, 0, -1) == Refused::Range);
    // the wire: the table round trips; a cut one changes nothing
    net::Writer w;
    write_table(w, t);
    {
        net::Reader r(w.data.data(), w.size());
        Colors got;
        CHECK(r.u8() == 0 && read_table(r, got) && got == t);
    }
    {
        net::Reader r(w.data.data(), w.size() - 1);
        Colors got;
        got.c[9] = 4;
        r.u8();
        CHECK(!read_table(r, got) && got.c[9] == 4);
    }
    // the arrow: a partner to the right, outside the view: on the right edge, pointing right
    Arrow a;
    CHECK(arrow_place(true, false, 3000, 540, 1920, 1080, 46, 46, a) && !a.on_screen);
    CHECK(std::fabs(a.x - (1920 - 46)) < 0.5f && std::fabs(a.y - 540) < 0.5f && std::fabs(a.ang) < 1e-4f);
    // up-left: on the ray from the centre
    CHECK(arrow_place(true, false, -1000, -2000, 1920, 1080, 46, 46, a) && !a.on_screen);
    CHECK(angle_diff_deg(a.ang, std::atan2(-2000.f - 540, -1000.f - 960)) < 0.1f && std::fabs(a.y - 46) < 0.5f);
    // in the view: no arrow; behind with no direction: at the bottom
    CHECK(arrow_place(true, true, 500, 500, 1920, 1080, 46, 46, a) && a.on_screen);
    CHECK(arrow_place(false, false, 0, 0, 1920, 1080, 46, 46, a) && !a.on_screen && std::fabs(a.y - (1080 - 46)) < 0.5f);
    CHECK(!arrow_place(true, false, NAN, 1, 1920, 1080, 46, 46, a));
    float v[12];
    CHECK(arrow_tris(a, 22, 0, v) == 2 && std::fabs(v[0] - a.x) < 1e-3f && std::fabs(v[1] - a.y) < 1e-3f);
    CHECK(dist_text(80.4f) == "80 m" && dist_text(1520) == "1.5 km");
    CHECK(angle_diff_deg(3.1f, -3.1f) < 5.f);
    // BUG-0939: a place an arrow can point at: not the zero vector, not NaN, on the planet in a planet stage
    {
        float zero[3] = {0, 0, 0}, nan[3] = {1, NAN, 0}, chief[3] = {129.3f, -471.8f, -119.8f}, pool[3] = {3, -20, 8};
        float cell[3] = {100.06f, 100.24f, 0}, ship[3] = {-138.35f, 32.5f, 20.4f}, high[3] = {300, -900, -200};
        CHECK(!placed(zero, 0) && !placed(zero, 504) && !placed(nan, 0));
        CHECK(placed(chief, 504) && placed(high, 504)); // on the planet, over it
        CHECK(!placed(pool, 504) && placed(pool, 0));   // near the centre: no place on a planet, one without a planet
        CHECK(placed(cell, 0) && placed(ship, 0));
    }
}

// BUG-0767 (F4 of 0.7.12): the session report: the content check of a received report, the host's round, the zip
static std::vector<uint8_t> zip_of(const std::vector<std::pair<std::string, std::string>>& files)
{
    std::vector<uint8_t> z;
    sreport::ZipOut o;
    o.out = [&z](const uint8_t* p, size_t n) {
        z.insert(z.end(), p, p + n);
        return true;
    };
    for (auto& [n, d] : files)
        o.add(n, (const uint8_t*)d.data(), d.size());
    o.finish();
    return z;
}

static void test_sreport()
{
    using namespace sreport;
    // names of a SporeKit report archive pass; folders, "..", drive letters, backslashes, programs do not
    for (const char* ok : {"README.txt", "LEFT_OUT.txt", "report-20261108-101010-i21.txt", "crash-20261108-1.txt",
                           "logs/sporekit.log", "logs/sporekit.21.log", "previous/sporekit-20261107.log",
                           "crashes/crash-1.dmp", "crashes/crash-1.txt", "reports/report-1.txt", "shots/report-1.jpg",
                           "settings/coop.ini"})
        CHECK(allowed_name(ok));
    for (const char* bad : {"../evil.bat", "logs/../evil.log", "C:/x.txt", "C:\\x.txt", "logs\\sporekit.log",
                            "logs/a/b.log", "evil.exe", "logs/evil.exe", "shots/x.png", "/README.txt", "",
                            ".hidden.txt", "settings/.ini", "report-1.txt ", "other/x.txt", "README.txt/x.log",
                            "logs/sp\xC3\xA4.log", "settings/a:b.ini"})
        CHECK(!allowed_name(bad));
    // a real-shaped report passes the check; its names come back
    auto good = zip_of({{"README.txt", "SporeCoop problem report"}, {"report-1.txt", "== summary"},
                        {"logs/sporekit.log", std::string(5000, 'x')}, {"settings/coop.ini", "[coop]\nname=Bob\n"}});
    std::vector<std::string> names;
    std::string why;
    CHECK(check_zip(good.data(), good.size(), &why, &names) && names.size() == 4);
    // a name that climbs out, a second folder level, a program: refused
    auto bad = zip_of({{"README.txt", "x"}, {"../../evil.bat", "@echo off"}});
    CHECK(!check_zip(bad.data(), bad.size(), &why));
    auto bad2 = zip_of({{"logs/a/b.log", "x"}});
    CHECK(!check_zip(bad2.data(), bad2.size(), &why));
    // junk, a cut zip, a flipped byte in a stored entry, an entry twice, an empty archive
    std::vector<uint8_t> junk(4096);
    for (size_t i = 0; i < junk.size(); i++)
        junk[i] = (uint8_t)(i * 37 + 11);
    CHECK(!check_zip(junk.data(), junk.size(), &why));
    CHECK(!check_zip(good.data(), good.size() - 1, &why));
    for (size_t cut = 0; cut < good.size(); cut += 97) // every prefix: refused, no read outside it (ASan)
        CHECK(!check_zip(good.data(), cut, &why));
    auto flip = good;
    flip[60] ^= 0x20; // inside README.txt's data
    CHECK(!check_zip(flip.data(), flip.size(), &why));
    auto twice = zip_of({{"README.txt", "a"}, {"README.txt", "b"}});
    CHECK(!check_zip(twice.data(), twice.size(), &why));
    auto empty = zip_of({});
    CHECK(!check_zip(empty.data(), empty.size(), &why));
    // the entry names of the session zip: plain, unique
    std::set<std::string> taken;
    CHECK(entry_name("Host-", "Alice", 0, taken) == "Host-Alice.zip");
    CHECK(entry_name("Guest-", "Bob", 1, taken) == "Guest-Bob.zip");
    CHECK(entry_name("Guest-", "Bob", 2, taken) == "Guest-Bob-2.zip");
    CHECK(entry_name("Guest-", "../C:\\x y", 3, taken) == "Guest-C_x_y.zip");
    CHECK(entry_name("Guest-", "\xD0\x91\xD0\xBE\xD0\xB1", 4, taken) == "Guest-player4.zip");

    // a round: Bob sends, Carol says no, Dave announces too much, Eve overruns, Finn sends junk, Gus never answers
    Round r;
    r.id = 77;
    r.t0 = 0;
    const char* nm[] = {"Bob", "Carol", "Dave", "Eve", "Finn", "Gus", "Hal"};
    for (uint8_t i = 0; i < 7; i++) {
        Guest g;
        g.id = (uint8_t)(i + 1);
        g.name = nm[i];
        r.guests.push_back(g);
    }
    auto send_all = [&](uint8_t id, const std::vector<uint8_t>& d, uint32_t announce) {
        Answer a{77, 1, announce};
        Why w = r.on_answer(id, a, 1);
        for (size_t off = 0; off < d.size() && w == Why::None; off += kChunkBytes) {
            Piece p;
            p.round = 77;
            p.offset = (uint32_t)off;
            p.n = (uint16_t)std::min(kChunkBytes, d.size() - off);
            p.data = d.data() + off;
            w = r.on_piece(id, p, 2);
        }
        if (w == Why::None)
            w = r.on_done(id, Done{77, crc32(d.data(), d.size())}, 3);
        return w;
    };
    CHECK(send_all(1, good, (uint32_t)good.size()) == Why::None && r.guests[0].st == State::Sent &&
          r.guests[0].data == good);
    CHECK(r.on_answer(2, Answer{77, 0, 0}, 1) == Why::None && r.guests[1].st == State::NotSent);
    CHECK(r.on_answer(3, Answer{77, 1, kMaxReport + 1}, 1) == Why::TooBig && r.guests[2].st == State::Refused);
    auto over = good;
    over.resize(good.size() + 5000, 0x77);
    CHECK(send_all(4, over, (uint32_t)good.size()) == Why::TooBig && r.guests[3].st == State::Refused &&
          r.guests[3].data.empty()); // stopped at the announced size, nothing kept
    CHECK(send_all(5, junk, (uint32_t)junk.size()) == Why::Malformed && r.guests[4].st == State::Refused);
    // a piece out of order (Hal)
    CHECK(r.on_answer(7, Answer{77, 1, 3000}, 1) == Why::None);
    Piece p;
    p.round = 77;
    p.offset = 1000;
    p.n = 10;
    p.data = good.data();
    CHECK(r.on_piece(7, p, 2) == Why::Order && r.guests[6].st == State::Refused);
    // messages of another round or after the end: ignored
    CHECK(r.on_answer(2, Answer{78, 1, 100}, 1) == Why::None && r.guests[1].st == State::NotSent);
    CHECK(!r.finished());
    r.tick(kAnswerWait - 1);
    CHECK(r.guests[5].st == State::Asked);
    r.tick(kAnswerWait + 1);
    CHECK(r.guests[5].st == State::TimedOut && r.finished());
    CHECK(r.count(State::Sent) == 1 && r.count(State::Refused) == 4 && r.count(State::NotSent) == 1);
    CHECK(r.line_of(r.guests[2]) == "Dave: refused (too big)" && r.line_of(r.guests[1]) == "Carol: not sent");
    // a guest that leaves mid-transfer
    Round r2;
    r2.id = 5;
    Guest g;
    g.id = 1;
    g.name = "Bob";
    r2.guests.push_back(g);
    r2.on_answer(1, Answer{5, 1, 3000}, 1);
    r2.on_leave(1);
    CHECK(r2.guests[0].st == State::Left && r2.finished());
    // a stalled transfer times out
    Round r3;
    r3.id = 6;
    r3.guests.push_back(g);
    r3.on_answer(1, Answer{6, 1, 3000}, 10);
    r3.tick(10 + kStallWait - 1);
    CHECK(r3.guests[0].st == State::Receiving);
    r3.tick(10 + kStallWait + 1);
    CHECK(r3.guests[0].st == State::TimedOut);
    // the session zip is itself a valid zip with the reports stored as received
    auto sess = zip_of({{"Host-Alice.zip", std::string(good.begin(), good.end())},
                        {"Guest-Bob.zip", std::string(good.begin(), good.end())}, {"SESSION.txt", "x"}});
    size_t at = 0;
    for (size_t i = 0; i + good.size() <= sess.size(); i++)
        if (!memcmp(sess.data() + i, good.data(), good.size())) {
            at++;
            i += good.size() - 1;
        }
    CHECK(at == 2);
    // the messages read back; a piece longer than one packet or past its message does not
    net::Writer w;
    Piece q;
    q.round = 9;
    q.offset = 1000;
    q.n = 3;
    const uint8_t b3[3] = {1, 2, 3};
    q.data = b3;
    q.write(w);
    net::Reader rd(w.data.data(), w.data.size());
    Piece q2;
    CHECK(rd.u8() == kChunk && q2.read(rd) && q2.n == 3 && q2.own[2] == 3 && q2.offset == 1000);
    net::Reader rd2(w.data.data(), w.data.size() - 1);
    rd2.u8();
    Piece q3;
    CHECK(!q3.read(rd2));
}

// BUG-0785: a received world's file name that Windows opens as a device (con, nul, com1, lpt1.spo)
static void test_world_transfer()
{
    world_rx::Transfer rx;
    auto offer = [&](uint32_t bytes, uint16_t count) {
        Writer w;
        WorldOffer{42, bytes, count, "Home"}.write(w);
        Reader r(w.data.data(), w.size());
        return rx.begin(r, 100);
    };
    auto done = [&](Writer w) {
        Reader r(w.data.data(), w.size());
        world_resume::WorldDone d;
        return rx.read_done(r, d);
    };
    Writer legacy;
    legacy.u32(42);
    CHECK(!offer(slotfs::kMaxWorldBytes + 1, 1));
    CHECK(!offer(1, slotfs::kMaxWorldFiles + 1));
    CHECK(!offer(0, 0));

    CHECK(offer(0, 2));
    CHECK(rx.add_file({0, 0, "Data/Home.spo"}, true));
    CHECK(!rx.add_file({1, 0, "dATA\\home.SPO"}, true));
    CHECK(!rx.complete());
    CHECK(offer(0, 2));
    CHECK(rx.add_file({0, 0, "Data/Home.spo"}, true));
    CHECK(rx.add_file({1, 0, "Data/Other.spo"}, true) && rx.complete());

    CHECK(offer(3, 2));
    CHECK(rx.add_file({0, 3, "Home.spo"}, true));
    CHECK(rx.append({0, 0, {1, 2}}));
    CHECK(!rx.append({0, 2, {3, 4}}));
    CHECK(rx.append({0, 2, {3}}));
    CHECK(!rx.complete());
    CHECK(rx.add_file({1, 0, "empty"}, true));
    CHECK(rx.append({1, 0, {}})); // real sender emits an empty chunk
    CHECK(rx.received == 3 && rx.files.at(0).data == std::vector<uint8_t>({1, 2, 3}));
    CHECK(rx.complete() && done(legacy));
    Writer full;
    world_resume::WorldDone{42, true, 123, 0}.write(full);
    CHECK(done(full));
    Writer wrong;
    wrong.u32(43);
    CHECK(!done(wrong));
    CHECK(!done({}));
    Writer partial = legacy;
    partial.u8(1);
    CHECK(!done(partial));
    Writer ack;
    world_resume::WorldDone{42, true, 123, world_resume::kFlagResumed}.write(ack);
    CHECK(!done(ack));
    rx = {};
    CHECK(done(ack) && !done(legacy));

    // A file header cannot release budget while leaving the old allocation live.
    CHECK(offer(65536, 2));
    CHECK(rx.add_file({0, 65536, "Home.spo"}, true));
    CHECK(rx.files.at(0).data.capacity() == 0);
    CHECK(!rx.add_file({0, 0, "empty"}, true));
    CHECK(!rx.add_file({1, 65536, "other"}, true));

    // A reliable ordered stream can never skip bytes or deliver the same offset twice.
    CHECK(offer(4, 1));
    CHECK(rx.add_file({0, 4, "Home.spo"}, true));
    CHECK(!rx.append({0, 3, {4}}));
    CHECK(rx.received == 0 && rx.files.at(0).data.empty());
    CHECK(rx.append({0, 0, {1, 2}}));
    CHECK(!rx.append({0, 0, {3, 4}}));
    CHECK(rx.received == 2 && rx.files.at(0).data == std::vector<uint8_t>({1, 2}));
    CHECK(!rx.complete());
    CHECK(!rx.append({0, UINT32_MAX, {4}}));
    CHECK(!rx.append({1, 0, {4}}));
    CHECK(!rx.add_file({1, 0, "../bad"}, true));
}

static void test_world_path()
{
    printf("received file names: no device names (BUG-0785)\n");
    const bool fix = !g_nofix;
    using world_path::safe_rel;
    for (const char* bad : {"con", "Planets/nul.spo", "COM1.txt", "lpt9", "aux.dat", "Prn", "conin$", "CONOUT$.x", "con .txt",
                            "com\xC2\xB9", "Planets/LPT\xC2\xB3.spo", "nul.tar.gz"})
        CHECK(!safe_rel(bad, fix));
    for (const char* good : {"console.spo", "Planets/Bob's World!.spo", "com10.txt", "lpt.txt", "comma", "nullified.spo", "aux2",
                             "Game0/x.package", "connie"})
        CHECK(safe_rel(good, fix));
    // what safe_rel refused before stays refused
    for (const char* bad : {"", "../x", "a/./b", "a//b", "C:x", "a.", "a ", "x?", "a/b/c/d/e", "f:stream"})
        CHECK(!safe_rel(bad, fix) && !safe_rel(bad, false));
}

// BUG-0886: realign's planet list in chunks: a late chunk of an older cycle, duplicates
static void test_planet_rx()
{
    printf("realign planet list: a late chunk of an older cycle (BUG-0886)\n");
    const bool fix = !g_nofix;
    using realign::PlanetRx;
    auto part = [](uint8_t kind, float x) {
        realign::Obj o;
        o.x = x;
        return std::vector<PlanetRx::Item>{{kind, o}};
    };
    PlanetRx rx;
    CHECK(!rx.add(5, 0, 3, part(0, 50), fix));
    CHECK(!rx.add(5, 1, 3, part(0, 51), fix));
    bool late = rx.add(4, 2, 3, part(0, 42), fix); // the last chunk of cycle 4, late
    CHECK(!late);
    bool done = rx.add(5, 2, 3, part(0, 52), fix);
    printf("  cycle 5 after a late chunk of cycle 4: %s, %zu objects, older=%u incomplete=%u\n", done ? "complete" : "NOT complete",
           rx.objs.size(), rx.older, rx.incomplete);
    CHECK(done && rx.objs.size() == 3);
    if (done)
        CHECK(rx.objs[0].second.x == 50 && rx.objs[2].second.x == 52);
    CHECK(rx.older == 1 && rx.incomplete == 0);
    // a one-chunk older cycle never becomes the list
    PlanetRx r2;
    CHECK(!r2.add(9, 0, 2, part(1, 90), fix));
    bool old_one = r2.add(8, 0, 1, part(1, 80), fix);
    CHECK(!old_one);
    CHECK(r2.add(9, 1, 2, part(1, 91), fix) && r2.objs.size() == 2);
    // a chunk seen twice and a late duplicate of a complete cycle add nothing; the next cycle starts clean
    PlanetRx r3;
    CHECK(!r3.add(1, 0, 2, part(2, 10), fix));
    CHECK(!r3.add(1, 0, 2, part(2, 10), fix));
    CHECK(r3.add(1, 1, 2, part(2, 11), fix) && r3.objs.size() == 2);
    r3.objs.clear();
    CHECK(!r3.add(1, 1, 2, part(2, 11), fix));
    CHECK(!r3.add(2, 0, 1, {}, fix) || r3.objs.empty());
    CHECK(r3.incomplete == 0);
    // the counter wraps
    PlanetRx r4;
    CHECK(!r4.add(0xFFFF, 0, 2, part(0, 1), fix));
    CHECK(!r4.add(0, 0, 2, part(0, 2), fix));
    CHECK(!r4.add(0xFFFF, 1, 2, part(0, 3), fix));
    CHECK(r4.add(0, 1, 2, part(0, 4), fix) && r4.objs.size() == 2 && r4.objs[1].second.x == 4);
}

// BUG-0860: drop_tasks_in destroyed the queued tasks of an unloading mod under g_task_mu; a capture whose destructor
// queues a task (run_on_main locks the same non-recursive mutex) deadlocked. A mutex that records a lock taken while
// it is held by the same caller stands in for the deadlock.
struct ProbeMutex {
    bool held = false;
    int self_locks = 0;
    void lock()
    {
        if (held)
            self_locks++; // a real std::mutex: the thread waits for itself for ever
        held = true;
    }
    void unlock() { held = false; }
};
struct ProbeTask {
    std::function<void()> fn;
    const void* code = nullptr;
};
static void test_task_drop()
{
    printf("tasks of an unloaded mod are destroyed outside the task lock (BUG-0860)\n");
    const bool fix = !g_nofix;
    ProbeMutex mu;
    std::deque<ProbeTask> main_q, out_q;
    int queued_by_dtor = 0;
    struct Requeue { // a capture that queues a task when it is destroyed
        ProbeMutex* mu;
        std::deque<ProbeTask>* q;
        int* n;
        bool live = true;
        Requeue(ProbeMutex* m, std::deque<ProbeTask>* qq, int* nn) : mu(m), q(qq), n(nn) {}
        Requeue(Requeue&& o) noexcept : mu(o.mu), q(o.q), n(o.n), live(o.live) { o.live = false; }
        Requeue(const Requeue& o) : mu(o.mu), q(o.q), n(o.n), live(false) {}
        ~Requeue()
        {
            if (!live)
                return;
            std::lock_guard<ProbeMutex> lk(*mu);
            q->push_back({[] {}, nullptr});
            (*n)++;
        }
    };
    static const char mod_code[16] = {}, other_code[4] = {};
    {
        Requeue rq(&mu, &main_q, &queued_by_dtor);
        auto holder = std::make_shared<Requeue>(std::move(rq));
        main_q.push_back({[holder] {}, mod_code + 4});
    }
    out_q.push_back({[] {}, mod_code + 8});
    main_q.push_back({[] {}, other_code});
    auto lo = (uintptr_t)mod_code, hi = lo + sizeof mod_code;
    size_t n = sk::drop_tasks(mu, {&main_q, &out_q}, [&](const ProbeTask& t) { return (uintptr_t)t.code >= lo && (uintptr_t)t.code < hi; },
                              fix);
    printf("  dropped %zu, a destructor queued %d task(s), locks taken while held %d\n", n, queued_by_dtor, mu.self_locks);
    CHECK(n == 2);
    CHECK(mu.self_locks == 0);
    CHECK(queued_by_dtor == 1 && main_q.size() == 2 && out_q.empty());
}

// BUG-0852 (BUG-0727's untried case): a creature model whose coat and detail layers are 0 is written with a byte run
// across them (`00 FE 07`, as a landfall creature that kept its Cell paint): the paint reader must still give the base
// paint (the content check and the substitution see it) and say that only the base layer can be patched in place.
// --nofix: the strict reader of 0.7.12, which skipped the whole model.
static void test_model_paint_runs()
{
    const bool fix = !g_nofix;
    auto rd = [&](const std::vector<uint8_t>& m, uint32_t eff[3], size_t at[3], size_t len[3], bool patch[3]) {
        return model_paint::effects(m, eff, at, len, patch, fix);
    };
    const uint32_t base = 0x1EC77519; // Creepy & Cute: Frankenstein Monster Theme (a base layer paint)
    std::vector<uint8_t> m;
    for (int i = 0; i < 26; i++)
        m.push_back((uint8_t)(0x10 + i)); // the header before the paints, written byte by byte
    for (int i = 0; i < 4; i++)
        m.push_back((uint8_t)(base >> (8 * i)));
    m.push_back(0x00); // coat byte 0, then 7 more zeros: the rest of coat and all of detail
    m.push_back(0xFE);
    m.push_back(0x07);
    for (int i = 0; i < 20; i++)
        m.push_back((uint8_t)(0x40 + i)); // the rest of the model
    uint32_t eff[3] = {};
    size_t at[3] = {}, len[3] = {};
    bool patch[3] = {};
    bool ok = rd(m, eff, at, len, patch);
    CHECK(ok); // the 0.7.12 reader gave up here
    CHECK(eff[0] == base && eff[1] == 0 && eff[2] == 0);
    CHECK(patch[0] && !patch[1] && !patch[2]);
    CHECK(at[0] == 26 && len[0] == 4);
    // an unknown base paint inside a run (its last byte repeated into the coat) is read but not patchable
    std::vector<uint8_t> r;
    for (int i = 0; i < 26; i++)
        r.push_back((uint8_t)(0x10 + i));
    r.insert(r.end(), {0x19, 0x75, 0x75, 0xFE, 0x05}); // 19 75 75 75 | 75 75 75 75 (the coat 0x75757575)
    r.insert(r.end(), {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08});
    ok = rd(r, eff, at, len, patch);
    CHECK(ok);
    CHECK(eff[0] == 0x75757519u && eff[1] == 0x75757575u && eff[2] == 0x04030201u);
    CHECK(!patch[0] && !patch[1] && patch[2]);
    // a model written byte by byte reads the same with both readers, every layer patchable
    std::vector<uint8_t> p;
    for (int i = 0; i < 26; i++)
        p.push_back((uint8_t)(0x10 + i));
    for (int i = 0; i < 12; i++)
        p.push_back((uint8_t)(0xA0 + i));
    p.push_back(0xFE); // a literal 0xFE (FE 00) after the paints
    p.push_back(0x00);
    uint32_t e2[3];
    size_t a2[3], l2[3];
    bool p2[3];
    CHECK(model_paint::effects_strict(p, e2, a2, l2) && rd(p, eff, at, len, patch));
    CHECK(eff[0] == e2[0] && eff[1] == e2[1] && eff[2] == e2[2] && patch[0] && patch[1] && patch[2]);
    // a header shorter than the paints and a run with no byte before it are no model
    std::vector<uint8_t> shortm(m.begin(), m.begin() + 30), lead{0xFE, 0x10};
    CHECK(!rd(shortm, eff, at, len, patch));
    CHECK(!model_paint::effects_read(lead, eff, at, len, p2));
}

// CORE-8 (BUG-1504): a base layer written byte by byte whose top byte a run repeats into the coat and detail (`19 55 77
// 00 FE 08`: base 0x00775519, coat and detail 0) is not patchable: a substitute's top byte would be repeated by the run
static void test_model_paint_run_after()
{
    printf("paint: a layer followed by a run is not patched in place (BUG-1504)\n");
    std::vector<uint8_t> m;
    for (int i = 0; i < 26; i++)
        m.push_back((uint8_t)(0x10 + i));
    m.insert(m.end(), {0x19, 0x55, 0x77, 0x00, 0xFE, 0x08}); // base 00775519, then 8 more 00: coat 0, detail 0
    for (int i = 0; i < 8; i++)
        m.push_back((uint8_t)(0x40 + i));
    uint32_t eff[3] = {};
    size_t at[3] = {}, len[3] = {};
    bool patch[3] = {};
    CHECK(model_paint::effects_read(m, eff, at, len, patch, true));
    CHECK(eff[0] == 0x00775519u && eff[1] == 0 && eff[2] == 0);
    CHECK(!patch[0] && !patch[1] && !patch[2]); // the base's last byte is the run's byte
    bool old[3] = {};
    CHECK(model_paint::effects_read(m, eff, at, len, old, false));
    CHECK(old[0]); // 0.7.16.1: patched in place, the run then repeats the substitute's top byte
    // a literal 0xFE after the layer (FE 00) is no run: still patchable
    std::vector<uint8_t> f(m.begin(), m.begin() + 30);
    f.insert(f.end(), {0xFE, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B});
    CHECK(model_paint::effects_read(f, eff, at, len, patch, true) && patch[0]);
}

// B3 of 0.7.15 (BUG-1136): the message manifest (net/messages.def, net/space_kinds.def). Every type and kind listed
// once; the generated tables equal 0.7.14's (tests/manifest_golden.h: the wire values, the classes, the Space
// directions, the dispatch of every type on both roles); the host's direction gate drops exactly the host-only types;
// the space kinds of the manifest are the enums of the sources and the ranges the features register
// WP-0 of 0.7.17: the Actor scope's interface (actor_scope.h; WP-H1 and WP-P1 / P2 use it)
static void test_actor_scope()
{
    printf("actor scope: none outside, the inner scope wins, the outer one comes back, reset ends a lost one\n");
    CHECK(actor::current() == actor::kNone && !actor::active());
    {
        actor::Scope a(2);
        CHECK(actor::current() == 2 && actor::active());
        {
            actor::Scope b(1);
            CHECK(actor::current() == 1);
        }
        CHECK(actor::current() == 2);
    }
    CHECK(actor::current() == actor::kNone && !actor::reset());
    actor::g_current = 3; // a scope a caught fault unwound past (its destructor never ran)
    CHECK(actor::reset() && actor::current() == actor::kNone);
}

// WP-H1 of 0.7.17 (BUG-1470, BUG-1471): every player's own stage history (history_logic.h, wire/history.h)
static void test_history()
{
    printf("own stage history: seed, credit, the host's cards decide the done stages, store and wire codecs\n");
    using namespace history;
    const uint32_t kCarn = 0xCFB01B93, kHerb = 0xA8EC6F99, kAggr = 0x17E5EF84, kSoc = 0xFD159D91, kTribeAggr = 0x0CAC124D,
                   kTribeSoc = 0x60A78928, kCivMil = 0x0A35D0F5, kWarrior = 0xD9C806E4, kShaman = 0xCF6C2AB4;
    CHECK(valid_card(kCell, kCarn) && !valid_card(kCreature, kCarn) && !valid_card(kCell, 0) && card_ok(kCell, 0));
    CHECK(valid_card(kSpace, 0xA5656E84) && !valid_card(5, kCarn) && !valid_card(-1, kCarn));
    CHECK(archetype_index(kWarrior) == 9 && archetype_index(0xF966D429) == 18 && archetype_index(kCarn) == -1);
    // first sight: a copy of the host's (bad values dropped)
    const uint32_t host0[kStages] = {kCarn, 0, 0, 0, 0x12345678};
    Record r = seed(host0, 3.f, NAN);
    CHECK(r.cards[kCell] == kCarn && r.cards[kSpace] == 0 && r.social == 3.f && r.combat == 0 && r.cell_own == 0);
    // credit: a kill (combat), a social win; nonsense refused
    CHECK(credit(r, false, 7.f) && r.combat == 7.f && credit(r, true, 2.f) && r.social == 5.f);
    CHECK(!credit(r, false, NAN) && !credit(r, false, 0) && !credit(r, false, 2e6f) && r.combat == 7.f);
    r.combat = kMaxProgress;
    CHECK(!credit(r, false, 1.f) && r.combat == kMaxProgress);
    r.combat = 7.f;
    // the host's world in Creature, Cell done: nothing to decide
    int asked = 0;
    auto none = [&](int, const Record&) -> uint32_t { asked++; return 0; };
    CHECK(update(r, host0, none) == 0 && asked == 0 && r.cards[kCell] == kCarn);
    // the host's Creature end: the guest's own card by the rule (asked once), kept afterwards
    uint32_t host1[kStages] = {kCarn, kSoc, 0, 0, 0};
    auto rule = [&](int stage, const Record&) -> uint32_t { asked++; return stage == kCreature ? kAggr : 0; };
    CHECK(update(r, host1, rule) == (1u << kCreature) && asked == 1 && r.cards[kCreature] == kAggr);
    CHECK(update(r, host1, rule) == 0 && asked == 1);
    // a candidate that is no card of the stage: the host's card
    Record q = seed(host0, 0, 0);
    auto bad = [&](int, const Record&) -> uint32_t { return kCarn; };
    CHECK(update(q, host1, bad) == (1u << kCreature) && q.cards[kCreature] == kSoc);
    // Tribe and Civ: always the host's (one tribe, one nation), even over a card of the record
    uint32_t host2[kStages] = {kCarn, kSoc, kTribeAggr, kCivMil, 0};
    r.cards[kTribe] = kTribeSoc;
    CHECK(update(r, host2, none) == (1u << kTribe | 1u << kCiv) && r.cards[kTribe] == kTribeAggr &&
          r.cards[kCiv] == kCivMil && r.cards[kCreature] == kAggr);
    // Space: decided from the record's four cards (already updated in the same pass)
    uint32_t host3[kStages] = {kCarn, kSoc, kTribeAggr, kCivMil, kShaman};
    Record s = seed(host1, 0, 0);
    s.cards[kCreature] = 0;
    uint32_t seen_creature = 0;
    auto space = [&](int stage, const Record& x) -> uint32_t {
        if (stage == kCreature)
            return kAggr;
        if (stage == kSpace) {
            seen_creature = x.cards[kCreature];
            return kWarrior;
        }
        return 0;
    };
    CHECK(update(s, host3, space) == (1u << kCreature | 1u << kTribe | 1u << kCiv | 1u << kSpace) &&
          seen_creature == kAggr && s.cards[kSpace] == kWarrior);
    // a reload of an earlier save (the host has no Space, no Creature card): nobody has them
    uint32_t host4[kStages] = {kCarn, 0, 0, 0, 0};
    CHECK(update(s, host4, space) == (1u << kCreature | 1u << kTribe | 1u << kCiv | 1u << kSpace) &&
          s.cards[kCreature] == 0 && s.cards[kSpace] == 0 && s.cards[kCell] == kCarn);
    // a game started after Cell has no cards at all (#218's note): the guest's history is empty too
    uint32_t empty[kStages] = {};
    Record e = r;
    update(e, empty, none);
    for (uint32_t c : e.cards)
        CHECK(c == 0);
    // the Cell card: the guest's own report, else the host's
    Record c1 = seed(empty, 0, 0);
    c1.cell_own = kHerb;
    auto cell = [&](int stage, const Record& x) -> uint32_t { return stage == kCell ? x.cell_own : 0; };
    CHECK(update(c1, host0, cell) == 1u && c1.cards[kCell] == kHerb);
    Record c2 = seed(empty, 0, 0);
    CHECK(update(c2, host0, cell) == 1u && c2.cards[kCell] == kCarn);
    // BUG-1875: portable Creature consequence card with own Cell bias (0x00D386A0 / 0x00D38780) and Rivals seeding
    CHECK(kPropCreatureConseqLo == 0x05FF7927u && kPropCreatureConseqHi == 0x05FF7928u &&
          kPropTribeConseqLo == 0x05FF7BAFu && kPropTribeConseqHi == 0x05FF7BB6u);
    CHECK(creature_card_from_progress(0.f, 0.f, kCarn) == kAggr);
    CHECK(creature_card_from_progress(0.f, 0.f, kCellOmnivore) == kCreatureMixed);
    CHECK(creature_card_from_progress(0.f, 0.f, kHerb) == kSoc);
    CHECK(creature_card_from_progress(0.f, 0.f, 0u) == kCreatureMixed);
    // Overcoming Cell bias with Creature progress (denom=1000, bias=+/-0.55, thresholds +/-1/3)
    CHECK(creature_card_from_progress(0.f, 900.f, kHerb) == kAggr);     // +0.90 - 0.55 = +0.35 >= +1/3
    CHECK(creature_card_from_progress(0.f, 500.f, kHerb) == kCreatureMixed); // +0.50 - 0.55 = -0.05
    CHECK(creature_card_from_progress(900.f, 0.f, kCarn) == kSoc);      // -0.90 + 0.55 = -0.35 < -1/3
    CHECK(creature_card_from_progress(NAN, 0.f, kHerb) == 0u);
    CHECK(creature_card_from_progress(0.f, 0.f, kHerb, 0.f, -1.f) == kSoc); // invalid denom/clamp -> defaults
    {
        Record rt = seed_for_mode(host0, 420.f, 180.f, false);
        CHECK(rt.social == 420.f && rt.combat == 180.f && rt.cards[kCell] == kCarn);
        Record rr = seed_for_mode(host0, 420.f, 180.f, true);
        CHECK(rr.social == 0.f && rr.combat == 0.f && rr.cards[kCell] == kCarn && !has_own_stage(rr, kCreature));
    }
    // guest: what to write, the archetype gate
    uint32_t mine[kStages] = {kCarn, kSoc, 0, 0, 0};
    CHECK(card_diff(mine, r) == (1u << kCreature | 1u << kTribe | 1u << kCiv));
    CHECK(!progress_differs(r.social + 0.005f, r.combat, r) && progress_differs(r.social, r.combat + 1, r) &&
          progress_differs(NAN, r.combat, r));
    // GD-40 (BUG-1817): SpaceGame_SetArchetype is invoked AT MOST ONCE per campaign (any non-zero applied blocks further calls)
    CHECK(archetype_due(kWarrior, kWarrior, 12, 0) && !archetype_due(kWarrior, kShaman, 12, 0) &&
          !archetype_due(kWarrior, kWarrior, 9, 0) && !archetype_due(kWarrior, kWarrior, 12, kWarrior) &&
          !archetype_due(kWarrior, kWarrior, 12, kShaman) && !archetype_due(0, 0, 12, 0));
    // who plays it: the switch and creature.mode own; a peer of session 1.3
    CHECK(active(true, false) && !active(false, false) && !active(true, true));
    CHECK(peer_reads(true, true, 1, 3, 1) && peer_reads(true, true, 1, 4, 1) && !peer_reads(true, true, 1, 2, 1) &&
          !peer_reads(false, true, 1, 3, 1) && !peer_reads(true, false, 1, 3, 1) && !peer_reads(true, true, 2, 3, 1));
    CHECK(net::family_info((uint8_t)net::Family::session)->minor >= kSessionMinor);
    // the store record v1: round trip, a cut or damaged one is none
    r.cell_own = kHerb;
    auto d = encode(r);
    Record back;
    CHECK(d.size() == 32 && decode(d, back) && back == r);
    auto cut = d;
    cut.pop_back();
    CHECK(!decode(cut, back));
    auto bad_card = d;
    bad_card[0] ^= 1;
    CHECK(!decode(bad_card, back));
    // the book: the store's records replace ours, ours it lacks stay in the same world only, another world starts empty
    pstore::Store st;
    st.reset("game1/a.spo");
    st.put("s:0000000000000001", "Bob", kStoreFeature, kStoreVersion, encode(r), 10);
    st.put("s:0000000000000002", "Eve", kStoreFeature, 9, encode(r), 10); // a version we do not know
    Book b;
    b.recs["s:0000000000000003"] = q;
    CHECK(b.load(st, "game1/a.spo") == 1 && b.recs.size() == 1 && b.recs.count("s:0000000000000001"));
    b.recs["s:0000000000000003"] = q;
    b.recs["s:0000000000000001"] = c1;
    CHECK(b.load(st, "game1/a.spo") == 1 && b.recs.size() == 2 && b.recs["s:0000000000000001"] == r &&
          b.recs["s:0000000000000003"] == q);
    pstore::Store other;
    other.reset("game2/b.spo");
    CHECK(b.load(other, "game2/b.spo") == 0 && b.recs.empty());
    b.recs["s:0000000000000001"] = r;
    CHECK(b.adopt("s:0000000000000001", "s:0000000000000004") && b.recs.count("s:0000000000000004") &&
          !b.recs.count("s:0000000000000001") && !b.adopt("s:0000000000000009", "s:0000000000000004"));
    // the wire: K_RECORD and K_CELL round trip, a cut or not finite record refused
    wire::history::Record m;
    m.flags = wire::history::kFlagOwn;
    for (int i = 0; i < kStages; i++)
        m.cards[i] = r.cards[i];
    m.social = 5;
    m.combat = 7;
    net::Writer w;
    m.write(w);
    CHECK(w.size() == 29);
    {
        net::Reader rd(w.data.data(), w.size());
        wire::history::Record m2;
        CHECK(m2.read(rd) && m2.flags == 1 && m2.cards[kCreature] == kAggr && m2.social == 5 && m2.combat == 7);
        net::Reader cutr(w.data.data(), w.size() - 1);
        CHECK(!m2.read(cutr));
    }
    m.social = INFINITY;
    net::Writer w2;
    m.write(w2);
    {
        net::Reader rd(w2.data.data(), w2.size());
        wire::history::Record m2;
        CHECK(!m2.read(rd));
    }
    net::Writer w3;
    wire::history::Cell{kHerb}.write(w3);
    net::Reader rd3(w3.data.data(), w3.size());
    wire::history::Cell c3;
    CHECK(w3.size() == 4 && c3.read(rd3) && c3.card == kHerb);
}

static void test_manifest()
{
    printf("message manifest: every type once, the 0.7.14 tables, the direction gate (BUG-1136)\n");
    // the wire values: the 67 types of 0.7.14 with their names, and the types added since (a 0.7.14 peer ignores an
    // unknown type): 71 TRIBE_ANIM (C7, BUG-1160)
    int known = 0;
    for (int t = 0; t < 256; t++)
        known += msg_info((uint8_t)t).known;
    // types added after 0.7.14 (a 0.7.14 peer ignores them, B6): MSG_HOST_BUSY 70 (BUG-1142), MSG_TRIBE_ANIM 71 (C7,
    // BUG-1160), MSG_CELL_MATE 72 (BUG-1246), MSG_SPECIES_LINE 73 (WP-0 of 0.7.16, BUG-1270)
    // MSG_CIV_WALLET 74 (WP-M1 of 0.7.17, BUG-1468), MSG_PLAYER_HISTORY 75 (WP-H1, BUG-1470), MSG_PROGRESS 76 (WP-P1 / P2,
    // BUG-1469), MSG_RESCUE 77 (WP-R1, BUG-1472), MSG_UFO_LEAD 78 (WP-S1 of 0.7.17, BUG-1288),
    // MSG_ADVENTURE 79 (WP-A of 0.7.99, BUG-1474 / BUG-0793), MSG_RIVALS 80 (WP-R1, BUG-0794),
    // MSG_RIVALS_FACTION 81 (Wave 2, BUG-1546..1550), MSG_ADV_EDITOR 82 (WP-AE, BUG-0863),
    // MSG_MOD_MANIFEST 83, MSG_MOD_NET 84, MSG_MOD_SYNC 85, MSG_MOD_BLOB 86 (Modding SDK Family 11)
    const std::set<int> added_types = {70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86};
    CHECK(known == (int)(sizeof golden0714::kTypes / sizeof golden0714::kTypes[0] + added_types.size()));
    CHECK(MSG_HOST_BUSY == 70 && msg_info(70).known && msg_dir(70) == MsgDir::Any &&
          host_world::msg_class(70) == host_world::MsgClass::Session && dispatch_route(70, false) == Route::HostBusy &&
          dispatch_route(70, true) == Route::HostBusy);
    CHECK(MSG_TRIBE_ANIM == 71 && std::string(msg_info(71).name) == "TRIBE_ANIM" && msg_info(71).family == Family::tribe &&
          msg_dir(71) == MsgDir::Host && host_world::msg_class(71) == host_world::MsgClass::Module &&
          dispatch_route(71, false) == Route::Tribe && dispatch_route(71, true) == Route::None);
    CHECK(MSG_CELL_MATE == 72 && std::string(msg_info(72).name) == "CELL_MATE" && msg_info(72).family == Family::cell &&
          msg_dir(72) == MsgDir::Any && host_world::msg_class(72) == host_world::MsgClass::HostWorld &&
          dispatch_route(72, true) == Route::Cell && dispatch_route(72, false) == Route::Cell);
    CHECK(MSG_SPECIES_LINE == 73 && std::string(msg_info(73).name) == "SPECIES_LINE" &&
          msg_info(73).family == Family::creations && msg_dir(73) == MsgDir::Any &&
          host_world::msg_class(73) == host_world::MsgClass::Session && dispatch_route(73, true) == Route::SpeciesLine &&
          dispatch_route(73, false) == Route::SpeciesLine);
    // WP-M1 (BUG-1468): own Civ money, both directions, gated at dispatch for a guest elsewhere (HostWorld), the civ family
    CHECK(MSG_CIV_WALLET == 74 && std::string(msg_info(74).name) == "CIV_WALLET" && msg_info(74).family == Family::civ &&
          msg_dir(74) == MsgDir::Any && host_world::msg_class(74) == host_world::MsgClass::HostWorld &&
          dispatch_route(74, true) == Route::CivWallet && dispatch_route(74, false) == Route::CivWallet &&
          reserved_msg(74) && std::string(reserved_msg(74)->name) == "CIV_WALLET");
    CHECK(MSG_PLAYER_HISTORY == 75 && std::string(msg_info(75).name) == "PLAYER_HISTORY" &&
          msg_info(75).family == Family::session && msg_dir(75) == MsgDir::Any &&
          host_world::msg_class(75) == host_world::MsgClass::Session && dispatch_route(75, true) == Route::History &&
          dispatch_route(75, false) == Route::History);
    CHECK(MSG_UFO_LEAD == 78 && std::string(msg_info(78).name) == "UFO_LEAD" && msg_info(78).family == Family::space &&
          msg_dir(78) == MsgDir::Any && host_world::msg_class(78) == host_world::MsgClass::Module &&
          dispatch_route(78, true) == Route::Squadron && dispatch_route(78, false) == Route::Squadron);
    CHECK(MSG_PROGRESS == 76 && std::string(msg_info(76).name) == "PROGRESS" && msg_info(76).family == Family::creature &&
          msg_dir(76) == MsgDir::Any && host_world::msg_class(76) == host_world::MsgClass::HostWorld &&
          dispatch_route(76, true) == Route::Progress && dispatch_route(76, false) == Route::Progress);
    // WP-R1 (BUG-1472): the revive, both directions, a guest elsewhere drops it at dispatch (HostWorld), creature 1.3
    CHECK(MSG_RESCUE == 77 && std::string(msg_info(77).name) == "RESCUE" && msg_info(77).family == Family::creature &&
          msg_dir(77) == MsgDir::Any && host_world::msg_class(77) == host_world::MsgClass::HostWorld &&
          dispatch_route(77, true) == Route::Rescue && dispatch_route(77, false) == Route::Rescue &&
          reserved_msg(77) && std::string(reserved_msg(77)->name) == "RESCUE");
    // WP-A of 0.7.99 (BUG-1474 / BUG-0793): co-op Galactic Adventures, Module-gated by mission key, creature 1.4
    CHECK(MSG_ADVENTURE == 79 && std::string(msg_info(79).name) == "ADVENTURE" && msg_info(79).family == Family::creature &&
          msg_dir(79) == MsgDir::Any && host_world::msg_class(79) == host_world::MsgClass::Module &&
          dispatch_route(79, true) == Route::Adventure && dispatch_route(79, false) == Route::Adventure &&
          reserved_msg(79) && std::string(reserved_msg(79)->name) == "ADVENTURE");
    // WP-R1 of 0.8.0 (BUG-0794): Rivals shared systems, Session class, session 1.4
    CHECK(MSG_RIVALS == 80 && std::string(msg_info(80).name) == "RIVALS" && msg_info(80).family == Family::session &&
          msg_dir(80) == MsgDir::Any && host_world::msg_class(80) == host_world::MsgClass::Session &&
          dispatch_route(80, true) == Route::Rivals && dispatch_route(80, false) == Route::Rivals &&
          reserved_msg(80) && std::string(reserved_msg(80)->name) == "RIVALS");
    // Wave 2 of 0.8.0 (BUG-1546..1550): per-stage Rivals faction/diplomacy/emigration envelope, Module class, npc 1.3
    CHECK(MSG_RIVALS_FACTION == 81 && std::string(msg_info(81).name) == "RIVALS_FACTION" &&
          msg_info(81).family == Family::npc && msg_dir(81) == MsgDir::Any &&
          host_world::msg_class(81) == host_world::MsgClass::Module &&
          dispatch_route(81, true) == Route::RivalsFaction && dispatch_route(81, false) == Route::RivalsFaction &&
          reserved_msg(81) && std::string(reserved_msg(81)->name) == "RIVALS_FACTION");
    // WP-AE of 0.8.0 (BUG-0863): shared Adventure Editor, Module-gated by draft key, creature 1.5
    CHECK(MSG_ADV_EDITOR == 82 && std::string(msg_info(82).name) == "ADV_EDITOR" && msg_info(82).family == Family::creature &&
          msg_dir(82) == MsgDir::Any && host_world::msg_class(82) == host_world::MsgClass::Module &&
          dispatch_route(82, true) == Route::AdvEditor && dispatch_route(82, false) == Route::AdvEditor &&
          reserved_msg(82) && std::string(reserved_msg(82)->name) == "ADV_EDITOR");
    // Modding SDK Family 11 (mods 1.1): Session class, Both roles
    CHECK(family_info((uint8_t)Family::mods) != nullptr && family_info((uint8_t)Family::mods)->rev == 1 &&
          family_info((uint8_t)Family::mods)->minor == 1);
    CHECK(MSG_MOD_MANIFEST == 83 && std::string(msg_info(83).name) == "MOD_MANIFEST" && msg_info(83).family == Family::mods &&
          msg_dir(83) == MsgDir::Any && host_world::msg_class(83) == host_world::MsgClass::Session &&
          dispatch_route(83, true) == Route::ModManifest && dispatch_route(83, false) == Route::ModManifest);
    CHECK(MSG_MOD_NET == 84 && std::string(msg_info(84).name) == "MOD_NET" && msg_info(84).family == Family::mods &&
          msg_dir(84) == MsgDir::Any && host_world::msg_class(84) == host_world::MsgClass::Session &&
          dispatch_route(84, true) == Route::ModNet && dispatch_route(84, false) == Route::ModNet);
    CHECK(MSG_MOD_SYNC == 85 && std::string(msg_info(85).name) == "MOD_SYNC" && msg_info(85).family == Family::mods &&
          msg_dir(85) == MsgDir::Host && host_world::msg_class(85) == host_world::MsgClass::Session &&
          dispatch_route(85, true) == Route::ModSync && dispatch_route(85, false) == Route::ModSync);
    CHECK(MSG_MOD_BLOB == 86 && std::string(msg_info(86).name) == "MOD_BLOB" && msg_info(86).family == Family::mods &&
          msg_dir(86) == MsgDir::Any && host_world::msg_class(86) == host_world::MsgClass::Session &&
          dispatch_route(86, true) == Route::ModBlob && dispatch_route(86, false) == Route::ModBlob);
    for (int t : added_types)
        for (auto& g : golden0714::kTypes)
            CHECK(g.id != t);
    for (auto& g : golden0714::kTypes)
        CHECK(msg_info(g.id).known && std::string(msg_info(g.id).name) == g.name);
    CHECK(MSG_HELLO == 1 && MSG_SPACE == 48 && MSG_NPC_ANIM == 59 && MSG_HOST_WORLD == 69);
    // WP-0 of 0.7.17 + 0.7.99 + 0.8.0: the ids 74-82 are reserved; one is unknown, or known under its reserved name and family
    {
        std::set<int> rids;
        for (auto& r : kReservedMsgs) {
            CHECK(rids.insert(r.id).second && r.id >= 74 && r.id <= 82 && reserved_msg(r.id) == &r);
            MsgInfo m = msg_info(r.id);
            CHECK(!m.known || (std::string(m.name) == r.name && (r.family == Family::None || m.family == r.family)));
            if (r.family != Family::None)
                CHECK(family_info((uint8_t)r.family) != nullptr);
        }
        CHECK(rids.size() == 9 && !reserved_msg(73) && !reserved_msg(83));
    }
    // the classes, the Space directions, the dispatch
    int bad = 0;
    for (int t = 0; t < 256; t++) {
        uint8_t u = (uint8_t)t;
        bool added_type = added_types.count(t) == 1; // (its class and route checked above)
        if (!added_type && host_world::msg_class(u) != golden0714::msg_class(u)) {
            printf("  type %d: class %d, 0.7.14 %d\n", t, (int)host_world::msg_class(u), (int)golden0714::msg_class(u));
            bad++;
        }
        // kinds added after 0.7.14 (unknown there: a 0.7.14 peer passes them on and ignores them): K_ECO 90 (BUG-1148),
        // K_COLONY 14 / K_KEPT_COLONY 15 (BUG-1151), K_STAR_GEN 82 (BUG-1614), K_TRIBUTE 35 / K_STAR_SPECIES 83 (0.8.5.4),
        // K_SOLAR_ORBITS 84 / K_ADV_MISSION 95 / K_MISSION_CLAIM 96 (0.8.5.6), K_PLACE_COLONY 62 (0.8.6),
        // K_ARMADA_WAVE 23 / K_KEPT_MIRRORS 63 / K_ESCORT_STATE 102 (0.8.7)
        bool added = (t == 90 || t == 14 || t == 15 || t == 82 || t == 35 || t == 83 || t == 84 || t == 95 || t == 96 ||
                      t == 62 || t == 23 || t == 63 || t == 97 || t == 98 || t == 99 || t == 100 || t == 101 ||
                      t == 102 || t == 36 || t == 37 || t == 38 || t == 88 || t == 91) &&
                     golden0714::space_dir(u) == SpaceDir::Unknown;
        if (space_dir(u) != golden0714::space_dir(u) && !added) {
            printf("  space kind %d: direction %d, 0.7.14 %d\n", t, (int)space_dir(u), (int)golden0714::space_dir(u));
            bad++;
        }
        for (bool host : {false, true})
            if (!added_type && dispatch_route(u, host) != golden0714::route(u, host)) {
                printf("  type %d on the %s: route %d, 0.7.14 %d\n", t, host ? "host" : "guest", (int)dispatch_route(u, host),
                       (int)golden0714::route(u, host));
                bad++;
            }
        // the world gate moved before every route: in 0.7.14 the routes before it took only types it never drops
        for (bool cls : {false, true})
            for (bool civ : {false, true})
                if (golden0714::before_gate(golden0714::route(u, false)) && host_world::world_state_msg(u, cls, civ)) {
                    printf("  type %d: routed before the gate in 0.7.14 but the gate drops it\n", t);
                    bad++;
                }
    }
    CHECK(bad == 0);
    // the direction gate: exactly the types only the host sends (the sender inventory of the B3 review), off: none
    const std::set<int> host_only = {2, 3, 4, 5, 9, 13, 14, 15, 16, 17, 19, 20, 22, 23, 25, 29, 31, 33, 37, 39, 40, 42, 43, 47,
                                     50, 56, 59, 62, 64, 66, 69, 71, 85};
    for (int t = 0; t < 256; t++) {
        CHECK(dir_gate_drops((uint8_t)t) == (host_only.count(t) == 1));
        CHECK(!dir_gate_drops((uint8_t)t, false));
        CHECK(msg_info((uint8_t)t).known == (msg_dir((uint8_t)t) != MsgDir::Unknown));
    }
    // families: unique ids, every type in one, names as on the wire
    std::set<int> fids;
    for (auto& f : kFamilies)
        CHECK(fids.insert((int)f.id).second && f.rev >= 1 && f.stages != 0);
    for (auto& g : golden0714::kTypes)
        CHECK(family_info((uint8_t)msg_info(g.id).family) != nullptr);
    CHECK(kFamilyCount >= (int)compat::kBaseFamilies);
    // the space kinds: FEATURE ranges disjoint, every KIND inside its feature's range
    struct Feat {
        const char* name;
        int lo, hi;
    };
    const Feat feats[] = {
#define FEATURE(name, lo, hi) {#name, lo, hi},
#include "net/space_kinds.def"
    };
    struct Kind {
        int id;
        const char* feature;
        const char* name;
    };
    const Kind kinds[] = {
#define KIND(id, feature, name, dir) {id, #feature, #name},
#include "net/space_kinds.def"
    };
    for (auto& a : feats)
        for (auto& b : feats)
            CHECK(&a == &b || a.hi < b.lo || b.hi < a.lo);
    for (auto& k : kinds) {
        bool in = !strcmp(k.feature, "spacecoop") && k.id >= 95 && k.id <= 119;
        for (auto& f : feats)
            in = in || (!strcmp(f.name, k.feature) && k.id >= f.lo && k.id <= f.hi);
        if (!in)
            printf("  space kind %d (%s) is outside its feature's range\n", k.id, k.feature);
        CHECK(in);
    }
    // ... and the sources: every `enum Kind` value is a row of its feature with the same name, every row is in its
    // feature's enum, and each feature registers its FEATURE range (spaceext::add kind_lo / kind_hi)
    int missing = 0, rows_seen = 0;
    for (auto& f : feats) {
        std::string stem = std::string("mods/coop/") + (strcmp(f.name, "spacecoop") ? "space_" : "") +
                           (strcmp(f.name, "spacecoop") ? f.name : "spacecoop");
        std::string file = stem + ".cpp";
        std::ifstream in(file);
        if (!in) {
            printf("  (no %s: run from the repository root)\n", file.c_str());
            missing++;
            continue;
        }
        std::stringstream ss;
        ss << in.rdbuf();
        std::string src = ss.str();
        std::string enum_src = src;
        size_t a = enum_src.find("enum Kind : uint8_t");
        if (a == std::string::npos) {
            for (const std::string& hpath : {stem + ".h", stem + "_internal.h"}) {
                std::ifstream hin(hpath);
                if (!hin)
                    continue;
                std::stringstream hss;
                hss << hin.rdbuf();
                enum_src = hss.str();
                a = enum_src.find("enum Kind : uint8_t");
                if (a != std::string::npos)
                    break;
            }
        }
        size_t e = a == std::string::npos ? a : enum_src.find("};", a);
        if (a == std::string::npos || e == std::string::npos) {
            printf("  %s: no enum Kind\n", file.c_str());
            missing++;
            continue;
        }
        std::string body = enum_src.substr(a, e - a);
        std::regex kre("K_([A-Z0-9_]+)\\s*=\\s*([0-9]+)");
        std::set<int> in_enum;
        for (std::sregex_iterator it(body.begin(), body.end(), kre), end; it != end; ++it) {
            int id = std::stoi((*it)[2]);
            in_enum.insert(id);
            bool row = false;
            for (auto& k : kinds)
                row = row || (k.id == id && !strcmp(k.feature, f.name) && (*it)[1] == k.name);
            if (!row) {
                printf("  %s: K_%s = %d is no row of space_kinds.def\n", file.c_str(), std::string((*it)[1]).c_str(), id);
                missing++;
            }
        }
        for (auto& k : kinds)
            if (!strcmp(k.feature, f.name)) {
                rows_seen++;
                if (!in_enum.count(k.id)) {
                    printf("  space_kinds.def: kind %d (%s) is not in %s's enum Kind\n", k.id, k.name, file.c_str());
                    missing++;
                }
            }
        if (strcmp(f.name, "spacecoop")) { // spacecoop.cpp handles 1..9 itself, it registers no range
            std::smatch m;
            std::regex rre("\\.kind_lo\\s*=\\s*([0-9]+),\\s*\\.kind_hi\\s*=\\s*([0-9]+)");
            if (!std::regex_search(src, m, rre) || std::stoi(m[1]) != f.lo || std::stoi(m[2]) != f.hi) {
                printf("  %s registers another kind range than space_kinds.def (%d..%d)\n", file.c_str(), f.lo, f.hi);
                missing++;
            }
        }
    }
    CHECK(missing == 0 && rows_seen == (int)(sizeof kinds / sizeof kinds[0]));
}

// B6 (BUG-1137): which revisions conflict, in which stage; the texts name both versions
static void test_compat()
{
    printf("message family revisions: conflicts by stage, older peers, texts (BUG-1137)\n");
    using namespace compat;
    constexpr uint32_t kCell = 0x1654C00, kCreature = 0x1654C01, kTribe = 0x1654C02, kCiv = 0x1654C04, kSpace = 0x1654C05,
                       kScenario = 0x1654C10, kMenu = 0x2CCD1D2;
    auto mine = my_families();
    CHECK(!conflict(mine, mine, true, kCreature).any && !conflict(mine, {}, false, kSpace, true).any); // 0.7.15 = base
    auto bump = [&](Family f, uint16_t rev) {
        auto v = mine;
        for (auto& x : v)
            if (x.family == (uint8_t)f)
                x.rev = rev;
        return v;
    };
    // a family of one stage: a conflict only there (an adventure counts as Creature)
    auto sp = bump(Family::space, 2);
    CHECK(conflict(sp, mine, true, kSpace).any && !conflict(sp, mine, true, kCell).any &&
          !conflict(sp, mine, true, kCreature).any && !conflict(sp, mine, true, kTribe).any &&
          !conflict(sp, mine, true, kCiv).any && !conflict(sp, mine, true, kMenu).any);
    Conflict c = conflict(sp, mine, true, kSpace);
    CHECK(c.family == (uint8_t)Family::space && c.mine == 2 && c.theirs == 1);
    auto ce = bump(Family::cell, 2);
    CHECK(conflict(ce, mine, true, kCell).any && !conflict(ce, mine, true, kCreature).any &&
          !conflict(ce, mine, true, kTribe).any && !conflict(ce, mine, true, kCiv).any &&
          !conflict(ce, mine, true, kSpace).any && !conflict(ce, mine, true, kMenu).any);
    auto tr = bump(Family::tribe, 2);
    CHECK(conflict(tr, mine, true, kTribe).any && !conflict(tr, mine, true, kCell).any &&
          !conflict(tr, mine, true, kCreature).any && !conflict(tr, mine, true, kCiv).any &&
          !conflict(tr, mine, true, kSpace).any && !conflict(tr, mine, true, kMenu).any);
    auto sh = bump(Family::shared, 2);
    CHECK(!conflict(sh, mine, true, kCell).any && !conflict(sh, mine, true, kCreature).any &&
          conflict(sh, mine, true, kTribe).any && conflict(sh, mine, true, kCiv).any &&
          conflict(sh, mine, true, kSpace).any && !conflict(sh, mine, true, kMenu).any);
    // BUG-2224: cross-stage gameplay families cover every stage where their messages actively fire
    // (creature: VOTE/PROGRESS/EFFECT/WORLD_TIME; npc: WSTATE/RIVALS_FACTION/WOBJ), while menus stay exempt.
    auto cr = bump(Family::creature, 3);
    CHECK(conflict(cr, mine, true, kCell).any && conflict(cr, mine, true, kCreature).any &&
          conflict(cr, mine, true, kScenario).any && conflict(cr, mine, true, kTribe).any &&
          conflict(cr, mine, true, kCiv).any && conflict(cr, mine, true, kSpace).any &&
          !conflict(cr, mine, true, kMenu).any && !conflict(cr, mine, true, 0).any);
    auto np = bump(Family::npc, 2);
    CHECK(conflict(np, mine, true, kCell).any && conflict(np, mine, true, kCreature).any &&
          conflict(np, mine, true, kScenario).any && conflict(np, mine, true, kTribe).any &&
          conflict(np, mine, true, kCiv).any && conflict(np, mine, true, kSpace).any &&
          !conflict(np, mine, true, kMenu).any && !conflict(np, mine, true, 0).any);
    auto civ = bump(Family::civ, 2); // Civilization's messages run in Space too (the planner)
    CHECK(conflict(civ, mine, true, kCiv).any && conflict(civ, mine, true, kSpace).any &&
          !conflict(civ, mine, true, kCell).any && !conflict(civ, mine, true, kCreature).any &&
          !conflict(civ, mine, true, kTribe).any && !conflict(civ, mine, true, kMenu).any);
    // an always-used family (including READY in session): in every stage and in the menus
    auto se = bump(Family::session, 2);
    CHECK(conflict(se, mine, true, kMenu).any && conflict(se, mine, true, 0).any &&
          conflict(se, mine, true, kCell).any && conflict(se, mine, true, kSpace).any);
    // an older peer (no revisions): rev 1 of the base families; a minor never conflicts
    CHECK(conflict(cr, {}, false, kCreature).any && conflict(cr, {}, false, kCell).any &&
          conflict(np, {}, false, kCell).any && conflict(np, {}, false, kSpace).any &&
          !conflict(mine, {}, false, kCreature).any);
    auto mn = mine;
    for (auto& x : mn)
        if (x.family == (uint8_t)Family::session || x.family == (uint8_t)Family::creature || x.family == (uint8_t)Family::npc)
            x.minor += 7;
    CHECK(!conflict(mn, mine, true, kMenu).any && !conflict(mn, mine, true, kCell).any &&
          !conflict(mn, mine, true, kSpace).any);
    // a family one side does not know is no conflict (new types the other side ignores)
    std::vector<FamilyRev> fewer(mine.begin() + 1, mine.end()), extra = mine;
    extra.push_back({200, 9, 0});
    CHECK(!conflict(se, fewer, true, kMenu).any && !conflict(extra, mine, true, kMenu, true).any);
    // texts
    CHECK(short_version("coop 0.7.13, SporeKit 0.7.13, GOG 2024 dc04aee5") == "0.7.13" && short_version("").empty());
    CHECK(warn_text("Bob", "coop 0.7.13, SporeKit 0.7.13, x", "coop 0.7.15, SporeKit 0.7.15, x") ==
          "Bob plays SporeCoop 0.7.13; you have SporeCoop 0.7.15: some things may not match");
    CHECK(warn_text("Old", "", "coop 0.7.15, x") == "Old plays an older SporeCoop (before 0.7.4); you have SporeCoop 0.7.15: "
                                                   "some things may not match");
    std::string r = refuse_text("Alice", "coop 0.7.16, x", "coop 0.7.15, x", (uint8_t)Family::space, 2, 1);
    CHECK(r.find("Alice plays SporeCoop 0.7.16; you have SporeCoop 0.7.15: the Space messages") == 0 &&
          r.find("revision 2 there, 1 here") != std::string::npos);
    CHECK(families_text({{1, 1, 0}, {8, 2, 3}}) == "session 1.0, space 2.3" && families_text({}, false).find("none sent") == 0);
    // BUG-1282 / BUG-1283: the gate of the host's drama relay and alpha bit. 0.7.15.2 ships npc 1.1 (its messages.def):
    // that host relays nothing, a guest must keep its own events and its proxies' own alpha bits
    const std::vector<FamilyRev> v07152 = {{1, 1, 1}, {2, 1, 0}, {3, 1, 1}, {4, 1, 1}, {5, 1, 1},
                                           {6, 1, 1}, {7, 1, 0}, {8, 1, 2}, {9, 1, 0}, {10, 1, 0}};
    CHECK(!host_relays_world_events(v07152, true));
    CHECK(!host_relays_world_events({}, false) && !host_relays_world_events(mine, false)); // before 0.7.15: no revisions
    CHECK(host_relays_world_events(mine, true)); // this build (0.7.16: npc 1.2)
    // BUG-1878: read_families rejects family == 0, rev == 0, and duplicate family ids without advancing Reader
    {
        auto roundtrip_ok = [](const std::vector<FamilyRev>& in, std::vector<FamilyRev>& out) {
            Writer w;
            write_families(w, in);
            Reader rd(w.data.data(), w.data.size());
            size_t before = rd.left();
            bool ok = read_families(rd, out);
            if (!ok)
                CHECK(rd.left() == before);
            else
                CHECK(rd.left() == 0);
            return ok;
        };
        std::vector<FamilyRev> out;
        CHECK(roundtrip_ok({{1, 1, 0}, {3, 2, 5}, {8, 1, 1}}, out) && out.size() == 3);
        CHECK(roundtrip_ok({}, out) && out.empty());
        CHECK(!roundtrip_ok({{0, 1, 0}}, out));             // family 0
        CHECK(!roundtrip_ok({{1, 0, 0}}, out));             // rev 0
        CHECK(!roundtrip_ok({{2, 1, 0}, {2, 1, 1}}, out));  // duplicate family id
        CHECK(!roundtrip_ok({{1, 1, 0}, {5, 1, 0}, {1, 2, 0}}, out)); // non-adjacent duplicate
    }
    auto npc2 = bump(Family::npc, 2); // another npc revision: not this wire
    CHECK(!host_relays_world_events(npc2, true));
    std::vector<FamilyRev> no_npc(v07152.begin(), v07152.begin() + 3);
    CHECK(!host_relays_world_events(no_npc, true));
    CHECK(has_minor(v07152, true, (uint8_t)Family::civ, 1, 0) && !has_minor(v07152, true, (uint8_t)Family::civ, 1, 1));

    // BUG-2124 / BUG-2126: space 1.14 batch-correlation capability negotiates cleanly against 0.8.13/0.8.14 (space 1.13)
    const FamilyInfo* sp_info = family_info((uint8_t)Family::space);
    CHECK(sp_info && sp_info->rev == 1 && sp_info->minor >= 14);
    auto v0814 = mine;
    for (auto& f : v0814)
        if (f.family == (uint8_t)Family::space)
            f.minor = 13;
    CHECK(!conflict(mine, v0814, true, kSpace).any);
    CHECK(!conflict(v0814, mine, true, kSpace).any);
    CHECK(!has_minor(v0814, true, (uint8_t)Family::space, 1, 14));
    CHECK(!has_minor({}, false, (uint8_t)Family::space, 1, 14));
    CHECK(has_minor(mine, true, (uint8_t)Family::space, 1, 14));
    CHECK(space_dir(12) == SpaceDir::Host && space_dir(13) == SpaceDir::Guest);
}

static void test_i18n_and_privacy()
{
    printf("i18n 5-language table & IP privacy masking (BUG-1572, BUG-1575)\n");
    using namespace i18n;
    // Language parsing and Windows primary LANGID mapping
    Lang l = Lang::En;
    bool is_a = false;
    CHECK(parse_lang("en", l, is_a) && l == Lang::En && !is_a);
    CHECK(parse_lang("RU", l, is_a) && l == Lang::Ru && !is_a);
    CHECK(parse_lang("hu", l, is_a) && l == Lang::Hu && !is_a);
    CHECK(parse_lang("es", l, is_a) && l == Lang::Es && !is_a);
    CHECK(parse_lang("zh", l, is_a) && l == Lang::Zh && !is_a);
    CHECK(parse_lang("zh-CN", l, is_a) && l == Lang::Zh && !is_a);
    CHECK(parse_lang("auto", l, is_a) && is_a);
    CHECK(!parse_lang("zz", l, is_a));
    CHECK(lang_from_win_primary(0x19) == Lang::Ru);
    CHECK(lang_from_win_primary(0x0E) == Lang::Hu);
    CHECK(lang_from_win_primary(0x0A) == Lang::Es);
    CHECK(lang_from_win_primary(0x04) == Lang::Zh);
    CHECK(lang_from_win_primary(0x09) == Lang::En);

    // IP address masking preserves port(s) and hides host/IPv4/IPv6
    CHECK(mask_ip_address("192.168.1.5:47810") == "***.***.***.***:47810");
    CHECK(mask_ip_address("192.168.1.5") == "***.***.***.***");
    CHECK(mask_ip_address("192.168.1.5:47810, 10.0.0.2:47810") == "***.***.***.***:47810");
    CHECK(mask_ip_address("[::1]:47810") == "***.***.***.***:47810");
    CHECK(mask_ip_address("sporecoop.local:47810") == "***.***.***.***:47810");
    CHECK(mask_ip_address("").empty());

    // Key translation spot checks across all 5 languages
    CHECK(std::string(tr_lang(Lang::Ru, "live")) == "на лету");
    CHECK(std::string(tr_lang(Lang::Hu, "Settings")) == "Beállítások");
    CHECK(std::string(tr_lang(Lang::Es, "Settings")) == "Ajustes");
    CHECK(std::string(tr_lang(Lang::Zh, "Settings")) == "设置");
    CHECK(std::string(tr_lang(Lang::En, "Hide IP (streamer mode)")) == "Hide IP (streamer mode)");
    CHECK(std::string(tr_lang(Lang::Ru, "Hide IP (streamer mode)")) != "Hide IP (streamer mode)");

    // Every setting in settings::kSpecs must have a translation entry for RU, HU, ES, ZH
    const std::string em_dash = "\xE2\x80\x94";
    for (int i = 0; i < settings::kCount; i++) {
        const auto& sp = settings::kDefs[i];
        auto it = setting_map().find(sp.key);
        CHECK(it != setting_map().end());
        if (it == setting_map().end())
            continue;
        for (int li = 0; li < 4; li++) {
            const char* lbl = it->second->label[li];
            const char* hlp = it->second->help[li];
            CHECK(lbl && *lbl);
            CHECK(hlp && *hlp);
            if (lbl)
                CHECK(std::string(lbl).find(em_dash) == std::string::npos);
            if (hlp)
                CHECK(std::string(hlp).find(em_dash) == std::string::npos);
        }
    }
    // Every UI string entry must be non-empty in all 5 languages and free of U+2014 em dashes
    for (const auto& e : strings()) {
        const char* all[5] = {e.en, e.ru, e.hu, e.es, e.zh};
        for (const char* s : all) {
            CHECK(s && *s);
            if (s)
                CHECK(std::string(s).find(em_dash) == std::string::npos);
        }
    }

    // BUG-2021 (preserving BUG-1680 / GD-65): off_in_rivals settings (including party_difficulty) preserve their
    // Together value in settings::Values when the Rivals preset is applied, while value_text(id, 0) provides the
    // effective disabled/neutral display label shown in both Lobby and active Rivals stages.
    {
        using namespace settings;
        CHECK(kDefs[kPartyDifficulty].off_in_rivals);
        CHECK(kDefs[kDnaPace].off_in_rivals);
        CHECK(kDefs[kSharedDna].off_in_rivals);
        CHECK(kDefs[kPackHeal].off_in_rivals);
        CHECK(kDefs[kCivRoles].off_in_rivals);
        CHECK(kDefs[kSpaceContracts].off_in_rivals);
        CHECK(value_text(kPartyDifficulty, 0) == "100 %");
        CHECK(value_text(kPartyDifficulty, 3) == "200 %");
        CHECK(value_text(kPackHeal, 0) == "off");
        CHECK(value_text(kSharedDna, 0) == "own wallet");
        Values defs;
        Values cur = defs;
        cur.v[kPartyDifficulty] = 3; // 200 % kept for Together
        cur.v[kPackHeal] = 1;
        apply_mode_preset_values(cur, defs, true);
        CHECK(cur.v[kPartyDifficulty] == 3); // preserved for Together tooltip & switch-back
        CHECK(cur.v[kPackHeal] == 1);
        CHECK(cur.v[kCivOwnMoney] == 1 && cur.v[kSpaceRivals] == 1);
    }
}

static void test_updater_security_and_semver()
{
    printf("updater: SemVer prereleases, JSON/Atom hardening, URL pinning, PE bounds (BUG-1764/1766)\n");
    // 1. SemVer prerelease ordering
    CHECK(upd::compare_versions("0.9.0-alpha.1", "0.9.0-beta.1") == -1);
    CHECK(upd::compare_versions("0.9.0-beta.1", "0.9.0-beta.2") == -1);
    CHECK(upd::compare_versions("0.9.0-beta.2", "0.9.0-beta.10") == -1);
    CHECK(upd::compare_versions("0.9.0-beta.1", "0.9.0-rc1") == -1);
    CHECK(upd::compare_versions("0.9.0-rc1", "0.9.0-rc2") == -1);
    CHECK(upd::compare_versions("0.9.0-rc1", "0.9.0") == -1);
    CHECK(upd::compare_versions("0.9.0", "0.9.0-rc1") == 1);
    CHECK(upd::compare_versions("v0.9.0-RC1", "0.9.0-rc1") == 0);
    CHECK(upd::compare_versions("0.9.0-rc", "0.9.0-rc.1") == -1);
    CHECK(upd::compare_versions("0.9.0-1", "0.9.0-alpha") == -1);
    CHECK(upd::compare_versions("0.9.0+build1", "0.9.0+build2") == 0);
    CHECK(upd::pick_pack({"SporeCoop-0.9.0-rc1.pack", "SporeCoop-0.9.0.pack"}) == "SporeCoop-0.9.0.pack");
    CHECK(upd::pick_pack({"SporeCoop-0.9.0-alpha.1.pack", "SporeCoop-0.9.0-rc1.pack"}) == "SporeCoop-0.9.0-rc1.pack");

    // 2. JSON state-machine parsing: null values, escaped quotes, body injection, nesting
    const std::string gh_api = "https://api.github.com/repos/WoodyWizard/SporeCoop/releases/latest";
    upd::Release r;
    CHECK(!upd::parse_release(R"({"tag_name": null, "name": "v9.9.9"})", r, gh_api));
    const char* injected = R"({
      "tag_name": "v0.9.0",
      "prerelease": false,
      "html_url": "https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.9.0",
      "assets": [
        {"browser_download_url": "https://github.com/WoodyWizard/SporeCoop/releases/download/v0.9.0/SporeCoop-0.9.0.pack"},
        {"browser_download_url": "https://github.com/WoodyWizard/SporeCoop/releases/download/v0.9.0/SHA256SUMS.txt"},
        {"browser_download_url": "https://github.com/OtherOwner/OtherRepo/releases/download/v0.9.0/SporeCoop-0.9.0.pack"},
        {"browser_download_url": "http://127.0.0.1:8080/SporeCoop-0.9.0.pack"}
      ],
      "body": "Notes with \"browser_download_url\":\"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.9.0/evil.pack\" and \"tag_name\":\"v9.9.9\""
    })";
    CHECK(upd::parse_release(injected, r, gh_api));
    CHECK(r.version == "0.9.0" && !r.prerelease);
    CHECK(r.pack_url == "https://github.com/WoodyWizard/SporeCoop/releases/download/v0.9.0/SporeCoop-0.9.0.pack");
    CHECK(r.sums_url == "https://github.com/WoodyWizard/SporeCoop/releases/download/v0.9.0/SHA256SUMS.txt");

    // A dropped chunked response may end after a tag or even after all assets.
    // Partial metadata must not suppress the updater's release-page fallback.
    const std::string one = injected;
    const std::string list = "[" + one + "]";
    std::vector<upd::Release> releases;
    CHECK(upd::parse_releases(list, releases, gh_api) && releases.size() == 1);
    CHECK(!upd::parse_release(R"({"tag_name":"v0.9.0",)", r, gh_api));
    CHECK(!upd::parse_release(one.substr(0, one.find("SHA256SUMS.txt")), r, gh_api));
    CHECK(!upd::parse_release(one.substr(0, one.size() - 1), r, gh_api));
    CHECK(r.tag.empty() && r.pack_url.empty() && r.sums_url.empty());
    CHECK(!upd::parse_releases(list.substr(0, list.size() - 1), releases, gh_api));
    CHECK(!upd::parse_releases("[" + one + ",{", releases, gh_api));
    CHECK(releases.empty());

    // Body-only fake download URL must not produce any pack_url
    const char* body_only = R"({
      "tag_name": "v0.9.0",
      "assets": [],
      "body": "\"browser_download_url\": \"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.9.0/SporeCoop-0.9.0.pack\""
    })";
    CHECK(upd::parse_release(body_only, r, gh_api) && r.pack_url.empty());

    // Deep nesting must not crash
    std::string deep = "{\"tag_name\":\"v1.0\",\"x\":" + std::string(200, '[') + std::string(200, ']') + "}";
    upd::parse_release(deep, r, gh_api);

    // 3. URL origin pinning
    CHECK(upd::download_url_prefix(gh_api) == "https://github.com/WoodyWizard/SporeCoop/releases/download/");
    CHECK(upd::download_url_prefix("http://127.0.0.1:47999/repos/o/r/releases/latest") == "http://127.0.0.1:47999/");
    CHECK(upd::download_url_prefix("http://127.0.0.1:47999/latest") == "http://127.0.0.1:47999/");
    CHECK(upd::download_url_prefix("https://evil.example/repos/a/b/releases/latest").empty());
    CHECK(upd::allowed_download_url("https://github.com/WoodyWizard/SporeCoop/releases/download/v1/a.pack", gh_api));
    CHECK(!upd::allowed_download_url("https://github.com/Evil/Repo/releases/download/v1/a.pack", gh_api));
    CHECK(!upd::allowed_download_url("http://127.0.0.1:47999/a.pack", gh_api));
    CHECK(!upd::allowed_download_url("http://127.0.0.1:47999/a.pack"));
    CHECK(upd::allowed_download_url("http://127.0.0.1:47999/download/a.pack", "http://127.0.0.1:47999/latest"));
    CHECK(!upd::allowed_download_url("http://127.0.0.1:48000/download/a.pack", "http://127.0.0.1:47999/latest"));

    // 4. Atom <content> filtering & redirect repo validation
    const std::string web = "https://github.com/WoodyWizard/SporeCoop/releases/latest";
    const char* atom = R"(<?xml version="1.0"?><feed>
      <entry>
        <link rel="alternate" href="https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.9.0-rc1"/>
        <content type="html">See https://github.com/Other/Repo/releases/tag/v9.9.9 and https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.0.1</content>
        <summary>Also https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.0.2</summary>
      </entry>
      <entry>
        <link rel="alternate" href="https://github.com/Other/Repo/releases/tag/v8.8.8"/>
        <link rel="alternate" href="https://evil.example/WoodyWizard/SporeCoop/releases/tag/v7.7.7"/>
      </entry>
      <entry>
        <link rel="alternate" href="https://github.com/WoodyWizard/SporeCoop/releases/tag/v0.8.7.2"/>
      </entry>
    </feed>)";
    std::vector<upd::Release> atom_rels;
    CHECK(upd::parse_releases_atom(web, atom, atom_rels));
    CHECK(atom_rels.size() == 2 && atom_rels[0].version == "0.9.0-rc1" && atom_rels[1].version == "0.8.7.2");
    // A quoted '>' does not end a self-closing entry or make a regular entry self-closing.
    for (const char* attrs : {R"(<entry title="a > b"/>)", "<entry title='a > b'/>"}) {
        std::string feed(atom);
        feed.replace(feed.find("<entry>"), 7, std::string(attrs) + R"(<entry title="a /> b">)");
        CHECK(upd::parse_releases_atom(web, feed, atom_rels) && atom_rels.size() == 2);
    }
    std::string truncated(atom);
    truncated.resize(truncated.find("</entry>") + 8); // Only the RC made it over the network.
    CHECK(!upd::parse_releases_atom(web, truncated, atom_rels) && atom_rels.empty());
    CHECK(!upd::parse_releases_atom(web, std::string(atom).substr(0, strlen(atom) - 1), atom_rels) && atom_rels.empty());
    for (const char* tail : {"<![CDATA[</feed>", "<!-- </feed>", "<entry></feed>",
                             "<entry><content><![CDATA[</entry>]]></content></feed>",
                             "<entry><!-- </entry> --></feed>", "<entry</feed>"})
        CHECK(!upd::parse_releases_atom(web, truncated + tail, atom_rels) && atom_rels.empty());
    CHECK(upd::parse_releases_atom(web, truncated + "<!-- </feed> --><![CDATA[</entry>]]></feed>", atom_rels)
          && atom_rels.size() == 1);
    CHECK(upd::parse_releases_atom(web, std::string(atom) + "\r\n", atom_rels) && atom_rels.size() == 2);
    CHECK(!upd::release_from_redirect(web, "https://github.com/Other/Repo/releases/tag/v1.0", r));
    CHECK(!upd::release_from_redirect(web, "/Other/Repo/releases/tag/v1.0", r));
    CHECK(!upd::release_from_redirect(web, "/releases/tag/v1.0", r));
    CHECK(upd::release_from_redirect(web, "/WoodyWizard/SporeCoop/releases/tag/v0.9.0-rc1", r) && r.version == "0.9.0-rc1");

    // 5. Pack path safety
    CHECK(!upd::allowed_path("SporebinEP1/mods/coop.dll.sporecoop-tmp"));
    CHECK(!upd::allowed_path("SporebinEP1/mods/coop.dll.sporecoop-old"));
    CHECK(!upd::allowed_path("SporebinEP1/mods/coop.dll.new"));
    CHECK(!upd::allowed_path("SporebinEP1/mods/sporecoop.pending"));
    CHECK(upd::allowed_path("SporebinEP1/mods/coop.dll"));

    // 6. PE pe_code_sha() overflow safety (BUG-1766)
    auto put32 = [](std::vector<uint8_t>& v, size_t o, uint32_t x) {
        for (int k = 0; k < 4; k++)
            v[o + k] = (uint8_t)(x >> (8 * k));
    };
    auto put16 = [](std::vector<uint8_t>& v, size_t o, uint16_t x) {
        v[o] = (uint8_t)x;
        v[o + 1] = (uint8_t)(x >> 8);
    };
    // Build minimal PE32 with 1 section whose raw+n overflows 32-bit unsigned
    std::vector<uint8_t> bad_pe(0x200, 0);
    put16(bad_pe, 0, 0x5A4D);     // MZ
    put32(bad_pe, 0x3C, 0x80);    // pe offset
    put32(bad_pe, 0x80, 0x4550);  // PE\0\0
    put16(bad_pe, 0x80 + 6, 1);   // nsec = 1
    put16(bad_pe, 0x80 + 20, 96); // opt_sz = 96
    put16(bad_pe, 0x80 + 24, 0x10B); // PE32 magic
    size_t sec = 0x80 + 24 + 96;
    memcpy(&bad_pe[sec], ".text\0\0\0", 8);
    put32(bad_pe, sec + 8, 0x20);        // vsize
    put32(bad_pe, sec + 16, 0x20);       // rsize
    put32(bad_pe, sec + 20, 0xFFFFFFF0); // raw -> raw + n wraps 32-bit!
    CHECK(upd::pe_code_sha(bad_pe).empty());
    // Valid section returns 64-hex SHA-256
    put32(bad_pe, sec + 20, 0x180);
    std::string sha = upd::pe_code_sha(bad_pe);
    CHECK(sha.size() == 64);
    // Overflowing pe offset
    put32(bad_pe, 0x3C, 0xFFFFFFF0);
    CHECK(upd::pe_code_sha(bad_pe).empty());
}

static void test_shared_food_deferral()
{
    printf("shared: Host Tribe food deferral & concurrent MSG_RES_ADD accumulation\n");
    // Pure gating helpers: only Tribe food (res_id == 1) defers/accumulates when food_pending_active is true
    CHECK(should_defer_res_broadcast(1, true));
    CHECK(!should_defer_res_broadcast(1, false));
    CHECK(!should_defer_res_broadcast(2, true));
    CHECK(!should_defer_res_broadcast(3, true));
    CHECK(host_food_add_mode(1, true) == HostFoodAddMode::AccumulateOwed);
    CHECK(host_food_add_mode(1, false) == HostFoodAddMode::ApplyDirect);
    CHECK(host_food_add_mode(2, true) == HostFoodAddMode::ApplyDirect);
    CHECK(host_food_add_mode(3, true) == HostFoodAddMode::ApplyDirect);

    // Simulate Host Tribe with 0 bundles:
    // 1. tick() pays r.owed = 10 -> defers cTribe_AddFood (food_pending_active = true, v still reads 0)
    // 2. Concurrent MSG_RES_ADD(+15) arrives from guest 2 while food_pending_active == true
    // 3. Deferred task completes -> v becomes 10, food_pending_active = false
    // 4. Next tick() pays accumulated r.owed = 15 -> v becomes 25, broadcast runs with host_own_cause == 0
    double v = 0.0, synced = 0.0, applied = 0.0, owed = 10.0, pending_target = 0.0;
    bool food_pending_active = false;
    std::map<uint8_t, double> causes{{1, 10.0}};
    bool broadcast_ran = false;

    // Step 1: tick pays owed = 10, defers AddFood, must defer broadcast
    if (!should_defer_res_broadcast(1, food_pending_active)) {
        double target = shared_add(v, owed, true);
        pending_target = target;
        food_pending_active = true;
        applied += (target - v);
        owed = 0.0;
        if (!should_defer_res_broadcast(1, food_pending_active)) {
            broadcast_ran = true;
        }
    }
    CHECK(food_pending_active && !broadcast_ran && std::fabs(pending_target - 10.0) < 1e-9);
    CHECK(std::fabs(applied - 10.0) < 1e-9 && std::fabs(synced) < 1e-9);

    // Step 2: guest 2 sends MSG_RES_ADD(+15) while food_pending_active is true
    if (host_food_add_mode(1, food_pending_active) == HostFoodAddMode::AccumulateOwed) {
        owed += 15.0;
        causes[2] += 15.0;
    }
    CHECK(std::fabs(pending_target - 10.0) < 1e-9 && std::fabs(owed - 15.0) < 1e-9);

    // Step 3: deferred cTribe_AddFood finishes outside Present()
    v = pending_target;
    food_pending_active = false;

    // Step 4: next tick() pays accumulated r.owed = 15 and broadcasts cleanly
    CHECK(!should_defer_res_broadcast(1, food_pending_active));
    if (owed != 0.0) {
        double target = shared_add(v, owed, true);
        v = target; // bundles now exist -> applied synchronously
        applied += 15.0;
        owed = 0.0;
    }
    CHECK(!should_defer_res_broadcast(1, food_pending_active));
    double own = host_own_cause(v, synced, applied, 0.0);
    CHECK(std::fabs(v - 25.0) < 1e-9 && std::fabs(own) < 1e-9);
    CHECK(std::fabs(causes[1] - 10.0) < 1e-9 && std::fabs(causes[2] - 15.0) < 1e-9);
}

// P0-24 / P1-50 / P1-51: exact .bem and CreatureData ReadRLE/WriteRLE (2048-byte chunk framing,
// persistent lastByte/fill across chunks, blockCount == 254, boundary-straddling part IDs, 0xFE paint bytes).
static void test_bem_rle_and_creature_data()
{
    printf("bem RLE: multi-chunk >2048, blockCount==254, boundary-straddling parts, 0xFE paints, CreatureData\n");

    // 1. Multi-chunk >2048-byte .bem with boundary-straddling part IDs and cross-chunk persistent lastByte/fill
    {
        model_paint::BemModel bem;
        bem.version = 5;
        bem.block_count = 20;
        bem.unk = 0;
        bem.payload.fill(0);
        model_paint::put_u32_le(bem.payload.data() + 0, 0x00000001u);
        uint32_t init_paints[3] = {0xFE112233u, 0x44FE5566u, 0x778899FEu};
        model_paint::bem_set_effects(bem, init_paints);
        bem.blocks.assign((size_t)bem.block_count * model_paint::kBemBlockBytes, 0);

        const uint32_t kCreaturePartGrp = 0x40626000u;
        std::vector<uint32_t> expected_ids;
        for (uint32_t i = 0; i < bem.block_count; i++) {
            size_t off = (size_t)i * model_paint::kBemBlockBytes;
            // Fill interior of each block with non-repeating pseudo-random bytes so compressed size exceeds 2048 bytes
            // and blocks straddle multiple 2048-byte chunk boundaries.
            uint32_t rng = 0x9E3779B9u ^ (i * 0x85EBCA6Bu);
            for (size_t j = 16; j < model_paint::kBemBlockBytes; j++) {
                rng = rng * 1664525u + 1013904223u;
                bem.blocks[off + j] = (uint8_t)((rng >> 24) & 0xFDu); // avoid long runs so chunks stay dense
            }
            // Inject specific tricky part IDs: repeated bytes (0x3E3A3A37), 0xFE bytes, leading 0x40
            uint32_t pid = 0x10000001u + i * 0x01020304u;
            if (i == 4)
                pid = 0x3E3A3A37u;
            else if (i == 5)
                pid = 0xFE12FE34u;
            else if (i == 6)
                pid = 0x78BBEE40u;
            else if (i == 10)
                pid = 0xFEFEFEFEu;
            model_paint::put_u32_le(bem.blocks.data() + off + 0, kCreaturePartGrp);
            model_paint::put_u32_le(bem.blocks.data() + off + 4, pid);
            model_paint::put_u32_le(bem.blocks.data() + off + 8, i == 0 ? 0xFFFFFFFFu : i - 1);
            model_paint::put_u32_le(bem.blocks.data() + off + 12, 0xFFFFFFFFu);
            expected_ids.push_back(pid);
        }

        // Place a run of identical bytes near the end of block 4 (past the 2048-byte chunk boundary,
        // without clobbering block 5's mBlockID header) to exercise RLE runs inside multi-chunk blocks.
        for (size_t k = 0; k < 20; k++)
            bem.blocks[4 * model_paint::kBemBlockBytes + model_paint::kBemBlockBytes - 30 + k] = 0x77u;

        // Also zero out a controlled run in block 4 so block 5's mBlockID[1] (bytes 2364..2367, 0xFE12FE34)
        // literally straddles the 2048-byte chunk-0/chunk-1 boundary (asserted below).
        for (size_t k = 64; k < 362; k++)
            bem.blocks[4 * model_paint::kBemBlockBytes + k] = 0x00u;

        std::vector<uint8_t> encoded;
        CHECK(model_paint::encode_bem(bem, encoded));
        // Verify multi-chunk framing (>2048 bytes of compressed block data -> multiple chunks)
        CHECK(encoded.size() > 4096u);
        size_t pos = model_paint::kBemHeaderBytes;
        uint8_t tmp_pay[model_paint::kBemPayloadV5] = {};
        CHECK(model_paint::read_rle(encoded.data(), encoded.size(), pos, tmp_pay, sizeof tmp_pay));
        size_t blocks_start = pos;
        int chunk_count = 0;
        while (pos < encoded.size()) {
            CHECK(pos + 2 <= encoded.size());
            uint16_t clen = model_paint::read_u16_le(encoded.data() + pos);
            CHECK(clen >= 1 && clen <= model_paint::kRleChunkMax);
            pos += 2 + clen;
            chunk_count++;
        }
        CHECK(pos == encoded.size());
        CHECK(chunk_count >= 3 && blocks_start > model_paint::kBemHeaderBytes);
        // Verify chunk 0 of mBlocks literally ends INSIDE block 5's mBlockID[1] ([2364..2368))
        {
            uint16_t clen0 = model_paint::read_u16_le(encoded.data() + blocks_start);
            size_t dec_ch0 = 0;
            size_t ci = blocks_start + 2, ce = ci + clen0;
            while (ci < ce) {
                uint8_t b = encoded[ci++];
                if (b == 0xFE) {
                    uint8_t n = encoded[ci++];
                    dec_ch0 += (n == 0) ? 1u : (size_t)n;
                } else {
                    dec_ch0++;
                }
            }
            const size_t b5_id_lo = 5u * model_paint::kBemBlockBytes + 4u;
            const size_t b5_id_hi = b5_id_lo + 4u;
            CHECK(dec_ch0 > b5_id_lo && dec_ch0 < b5_id_hi);
        }

        // Decode and verify exact byte-for-byte recovery of payload, paints, and all 20 parts
        model_paint::BemModel dec;
        CHECK(model_paint::decode_bem(encoded, dec));
        CHECK(dec.version == 5 && dec.block_count == 20 && dec.unk == 0);
        CHECK(dec.payload == bem.payload);
        CHECK(dec.blocks == bem.blocks);
        auto parts = model_paint::bem_parts(dec, kCreaturePartGrp);
        CHECK(parts.size() == 20u);
        for (size_t i = 0; i < parts.size(); i++)
            CHECK(parts[i].id == expected_ids[i] && parts[i].block_idx == i);

        // Verify effects_read handles 0xFE paint bytes inside a real .bem
        uint32_t eff[3] = {};
        size_t at[3] = {}, len[3] = {};
        bool patch[3] = {};
        CHECK(model_paint::effects_read(encoded, eff, at, len, patch, true));
        CHECK(eff[0] == 0xFE112233u && eff[1] == 0x44FE5566u && eff[2] == 0x778899FEu);
        CHECK(patch[0] && patch[1] && patch[2]);

        // Substitute boundary-straddling and 0xFE part IDs with IDs having DIFFERENT 0xFE counts, then re-encode
        for (uint32_t i : {4u, 5u, 6u, 10u, 19u}) {
            uint32_t new_id = (i == 5u) ? 0x11223344u : 0xFE55AA00u + i;
            model_paint::put_u32_le(dec.blocks.data() + (size_t)i * model_paint::kBemBlockBytes + 4, new_id);
            expected_ids[i] = new_id;
        }
        uint32_t new_paints[3] = {0x12345678u, 0u, 0u}; // coat+detail = 0 -> RLE-packed run
        model_paint::bem_set_effects(dec, new_paints);
        std::vector<uint8_t> reenc;
        CHECK(model_paint::encode_bem(dec, reenc));
        model_paint::BemModel dec2;
        CHECK(model_paint::decode_bem(reenc, dec2));
        CHECK(dec2.blocks == dec.blocks);
        uint32_t eff2[3] = {};
        model_paint::bem_effects(dec2, eff2);
        CHECK(eff2[0] == 0x12345678u && eff2[1] == 0u && eff2[2] == 0u);
        auto parts2 = model_paint::bem_parts(dec2, kCreaturePartGrp);
        CHECK(parts2.size() == 20u);
        for (size_t i = 0; i < parts2.size(); i++)
            CHECK(parts2[i].id == expected_ids[i]);
    }

    // 2. Exact boundary-straddling part ID: construct raw uncompressed block stream so mBlockID[1] straddles
    //    bytes [2046..2049] of chunk 0 / chunk 1 (testing both chunk_len preservation and persistent lastByte).
    {
        std::vector<uint8_t> raw(2500);
        for (size_t i = 0; i < raw.size(); i++)
            raw[i] = (uint8_t)((i * 73u + 19u) & 0xFDu); // non-repeating bytes, never 0xFE -> 1:1 literal size
        // At index 2047 (the exact last byte of a 2048-byte chunk), place 0x55 followed by 10 more 0x55 bytes so
        // chunk 0 ends with literal 0x55 and chunk 1 begins immediately with `0xFE 0x0A` (using persistent lastByte!).
        raw[2047] = 0x55u;
        for (size_t k = 1; k <= 10; k++)
            raw[2047 + k] = 0x55u;
        std::vector<uint8_t> rle;
        CHECK(model_paint::write_rle(raw.data(), raw.size(), rle));
        // Chunk 0 must flush before `dst + 2 > 2048`, so chunk 0 has len == 2047 or 2048 and chunk 1 starts with 0xFE
        uint16_t len0 = model_paint::read_u16_le(rle.data());
        CHECK(len0 == 2047u || len0 == 2048u);
        std::vector<uint8_t> out(raw.size(), 0);
        size_t pos = 0;
        CHECK(model_paint::read_rle(rle.data(), rle.size(), pos, out.data(), out.size()));
        CHECK(pos == rle.size());
        CHECK(out == raw);
    }

    // 3. P1-50: blockCount == 254 (0xFE in raw header byte 8) AND chunk_len == 254 (0xFE in raw header byte 16)
    {
        model_paint::BemModel bem;
        bem.version = 5;
        bem.block_count = 254; // 0xFE low byte! Old model_paint.h treated header bytes 8..9 as an RLE escape!
        bem.unk = 0;
        bem.payload.fill(0);
        uint32_t paints[3] = {0x1EC77519u, 0xFE010203u, 0u};
        model_paint::bem_set_effects(bem, paints);
        bem.blocks.assign((size_t)bem.block_count * model_paint::kBemBlockBytes, 0);
        model_paint::put_u32_le(bem.blocks.data() + 253u * model_paint::kBemBlockBytes + 0, 0x40626000u);
        model_paint::put_u32_le(bem.blocks.data() + 253u * model_paint::kBemBlockBytes + 4, 0xCAFEBABEu);
        std::vector<uint8_t> enc;
        CHECK(model_paint::encode_bem(bem, enc));
        CHECK(enc[8] == 0xFEu && enc[9] == 0x00u);

        uint32_t eff[3] = {};
        size_t at[3] = {}, len[3] = {};
        bool patch[3] = {};
        CHECK(model_paint::effects_read(enc, eff, at, len, patch, true));
        CHECK(eff[0] == 0x1EC77519u && eff[1] == 0xFE010203u && eff[2] == 0u);
        CHECK(patch[0] && patch[1]);
        CHECK(at[0] >= 18u); // RLE started at byte 18, never inside raw header 0..17

        model_paint::BemModel dec;
        CHECK(model_paint::decode_bem(enc, dec));
        CHECK(dec.block_count == 254u);
        auto parts = model_paint::bem_parts(dec, 0x40626000u);
        CHECK(parts.size() == 1u && parts[0].id == 0xCAFEBABEu && parts[0].block_idx == 253u);
    }
    {
        // Crafted valid ReadRLE .bem whose payload chunk_len at bytes 16..17 is literally 254 (0x00FE):
        // 126 literal 0xFE bytes (`FE 00` x 126 = 252 bytes) + 2 non-0xFE bytes = 254 bytes -> 128 decoded bytes!
        std::vector<uint8_t> m;
        model_paint::write_u32_le(m, model_paint::kBemMagic);
        model_paint::write_u32_le(m, 5);
        model_paint::write_u32_le(m, 0); // 0 blocks
        model_paint::write_u32_le(m, 0);
        model_paint::write_u16_le(m, 254); // chunk_len == 0x00FE!
        for (int i = 0; i < 8; i++) {
            m.push_back(0xFE);
            m.push_back(0x00);
        }
        // bytes 8..19 (mSkinEffect[3]): base = 0xFEFE2211 (2 non-FE + 2 FE), coat = 0xFEFEFEFE, detail = 0xFEFEFEFE
        m.push_back(0x11);
        m.push_back(0x22);
        for (int i = 10; i < 128; i++) {
            m.push_back(0xFE);
            m.push_back(0x00);
        }
        CHECK(m.size() == 18u + 254u);
        uint32_t eff[3] = {};
        size_t at[3] = {}, len[3] = {};
        bool patch[3] = {};
        CHECK(model_paint::effects_read(m, eff, at, len, patch, true));
        CHECK(eff[0] == 0xFEFE2211u && eff[1] == 0xFEFEFEFEu && eff[2] == 0xFEFEFEFEu);
        CHECK(patch[0] && patch[1] && patch[2]);
        CHECK(model_paint::effects_strict(m, eff, at, len));
        CHECK(eff[0] == 0xFEFE2211u && eff[1] == 0xFEFEFEFEu && eff[2] == 0xFEFEFEFEu);
        model_paint::BemModel dec;
        CHECK(model_paint::decode_bem(m, dec));
        uint32_t eff2[3] = {};
        model_paint::bem_effects(dec, eff2);
        CHECK(eff2[0] == 0xFEFE2211u && eff2[1] == 0xFEFEFEFEu && eff2[2] == 0xFEFEFEFEu);
    }

    // 4. Malformed RLE rejection
    {
        uint8_t dst[16] = {};
        size_t pos = 0;
        uint8_t zero_len[] = {0x00, 0x00, 0x01};
        CHECK(!model_paint::read_rle(zero_len, sizeof zero_len, pos, dst, sizeof dst));
        pos = 0;
        uint8_t too_big[] = {0x01, 0x08, 0x01}; // chunk_len == 2049 > 2048
        CHECK(!model_paint::read_rle(too_big, sizeof too_big, pos, dst, sizeof dst));
        pos = 0;
        uint8_t trunc_fe[] = {0x01, 0x00, 0xFE}; // 0xFE at end of chunk with missing count byte
        CHECK(!model_paint::read_rle(trunc_fe, sizeof trunc_fe, pos, dst, sizeof dst));
        pos = 0;
        uint8_t over_run[] = {0x03, 0x00, 0x41, 0xFE, 0x20}; // 1 + 32 > 16
        CHECK(!model_paint::read_rle(over_run, sizeof over_run, pos, dst, sizeof dst));
    }

    // 5. P1-51: CreatureData (0x0F43029A) v10 & v9 RLE mPayload paint patching + uncompressed mElements preservation
    for (uint32_t ver : {9u, 10u}) {
        std::vector<uint8_t> cd_raw;
        model_paint::write_u32_le(cd_raw, model_paint::kCreatureDataMagic);
        model_paint::write_u32_le(cd_raw, ver);
        model_paint::write_u32_le(cd_raw, 1u); // mNumElements
        model_paint::write_u32_le(cd_raw, 0u); // mNumValues
        model_paint::write_u32_le(cd_raw, 0u); // mNumFloats
        if (ver >= 10u)
            model_paint::write_u32_le(cd_raw, 0u); // mNumBones

        std::array<uint8_t, model_paint::kBemPayloadV5> pay{};
        pay[0] = 0x5Au;
        // base has 0xFE byte; coat & detail are 0 -> RLE-compressed `00 FE 07` (raw std::search could never find it!)
        model_paint::put_u32_le(pay.data() + 0x08, 0xFE223344u);
        model_paint::put_u32_le(pay.data() + 0x0C, 0u);
        model_paint::put_u32_le(pay.data() + 0x10, 0u);
        model_paint::write_rle(pay.data(), pay.size(), cd_raw);

        // Append uncompressed 0x8C-byte element with {0x40626000, 0xDEADBEEF} at +0x84 plus mFlags (4 bytes)
        std::vector<uint8_t> tail(model_paint::kCreatureDataElementBytes + 4, 0x33u);
        model_paint::put_u32_le(tail.data() + model_paint::kCreatureDataElementGroupOff, 0x40626000u);
        model_paint::put_u32_le(tail.data() + model_paint::kCreatureDataElementGroupOff + 4, 0xDEADBEEFu);
        cd_raw.insert(cd_raw.end(), tail.begin(), tail.end());

        model_paint::CreatureDataDoc doc;
        CHECK(model_paint::decode_creature_data(cd_raw, doc));
        CHECK(doc.version == ver && doc.num_elements == 1u);
        uint32_t ce[3] = {};
        model_paint::creature_data_effects(doc, ce);
        CHECK(ce[0] == 0xFE223344u && ce[1] == 0u && ce[2] == 0u);

        // Patch paint to a substitute with different RLE byte length (no 0xFE, non-zero coat/detail)
        uint32_t sub_e[3] = {0x11223344u, 0x55667788u, 0x99AABBCCu};
        model_paint::creature_data_set_effects(doc, sub_e);
        std::vector<uint8_t> patched;
        CHECK(model_paint::encode_creature_data(doc, cd_raw, patched));

        model_paint::CreatureDataDoc doc2;
        CHECK(model_paint::decode_creature_data(patched, doc2));
        uint32_t ce2[3] = {};
        model_paint::creature_data_effects(doc2, ce2);
        CHECK(ce2[0] == 0x11223344u && ce2[1] == 0x55667788u && ce2[2] == 0x99AABBCCu);
        CHECK(doc2.payload[0] == 0x5Au);
        // Verify uncompressed tail (mElements + mFlags) is preserved byte-for-byte
        CHECK(patched.size() - doc2.tail_off == tail.size());
        CHECK(std::memcmp(patched.data() + doc2.tail_off, tail.data(), tail.size()) == 0);
    }
}

// Discord #help UX bug (leandrocrl): Guest starter-tier creation warning in Lobby (kMenu) must ONLY
// display when Host's current stage mode can block starter-tier creations (Cell for ck==1; Menu/Creature
// for ck==0; never Tribe/Civ/Space/Adventure/Editor/Load/unknown).
static void test_starter_warn_host_mode()
{
    printf("coop_ui: starter-tier warning gated on Host's current stage mode (Discord #help)\n");
    constexpr uint32_t kMenu = 0x2CCD1D2u;
    constexpr uint32_t kCell = 0x1654C00u;
    constexpr uint32_t kCreature = 0x1654C01u;
    constexpr uint32_t kTribe = 0x1654C02u;
    constexpr uint32_t kCiv = 0x1654C04u;
    constexpr uint32_t kSpace = 0x1654C05u;
    constexpr uint32_t kScenario = 0x1654C10u;
    constexpr uint32_t kEdit = 0x1654C06u;
    constexpr uint32_t kLoad = 0x1654C08u;

    // ck == 0 (Creature): Menu and Creature only
    CHECK(coop_ui::starter_warn_host_mode_allows(kMenu, 0));
    CHECK(coop_ui::starter_warn_host_mode_allows(kCreature, 0));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kCell, 0));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kTribe, 0));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kCiv, 0));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kSpace, 0));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kScenario, 0));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kEdit, 0));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kLoad, 0));
    CHECK(!coop_ui::starter_warn_host_mode_allows(0u, 0));

    // ck == 1 (Cell): Cell only
    CHECK(coop_ui::starter_warn_host_mode_allows(kCell, 1));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kMenu, 1));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kCreature, 1));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kTribe, 1));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kCiv, 1));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kSpace, 1));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kScenario, 1));
    CHECK(!coop_ui::starter_warn_host_mode_allows(0u, 1));

    // ck == 2 (UFO): never
    CHECK(!coop_ui::starter_warn_host_mode_allows(kMenu, 2));
    CHECK(!coop_ui::starter_warn_host_mode_allows(kSpace, 2));
}

// BUG-2213: out-of-order and duplicate PlayerState packets must not change guest pack stance
// or reset Space Rivals emigration before SnapshotBuffer rejects them; fresh transitions and
// 32-bit sender timestamp wrap must still apply.
static void test_bug2213_pose_acceptance_order()
{
    printf("accepted-sample gating for pose-derived stance and Space emigration (BUG-2213)\n");
    constexpr uint32_t kCreature = 0x1654C01u, kCiv = 0x1654C04u, kSpace = 0x1654C05u, kMenu = 0x2CCD1D2u;
    struct ConsumerState {
        net::SnapshotBuffer buf;
        uint8_t stance_mask = 0; // bit 0 = sneak, bit 1 = sprint (mirrors npc::on_player_state)
        int stance_changes = 0;
        bool emig_applied = true;
        int menu_resets = 0;
        int hp_refreshes = 0;
        int civ_exits = 0;
        int host_world_obs = 0;
        double now = 1.0;

        bool deliver(uint8_t id, uint32_t time_ms, uint32_t mode, uint8_t flags, bool is_host = true)
        {
            net::PlayerState s{};
            s.id = id;
            s.time_ms = time_ms;
            s.mode = mode;
            s.flags = flags;
            now += 0.05;
            return coop_core::apply_player_state(
                buf, s, now, is_host, kMenu, kCiv,
                [&](uint8_t) {
                    emig_applied = false;
                    menu_resets++;
                },
                [&](const net::PlayerState& ps) {
                    const bool active = (ps.mode == kCreature) && (ps.flags & net::PF_IN_WORLD) &&
                                        !(ps.flags & net::PF_DEAD);
                    const uint8_t want = (active && (ps.flags & net::PF_SNEAKING) ? 1u : 0u) |
                                         (active && (ps.flags & net::PF_RUNNING) ? 2u : 0u);
                    if ((want & 1u) != (stance_mask & 1u))
                        stance_changes++;
                    if ((want & 2u) != (stance_mask & 2u))
                        stance_changes++;
                    stance_mask = want;
                },
                [&](uint8_t, double) { hp_refreshes++; },
                [&](uint8_t) { civ_exits++; },
                [&]() { host_world_obs++; });
        }
    };

    // 1. Creature pack stance: older and duplicate poses after a fresh standing pose must not toggle sprint/sneak.
    {
        ConsumerState c;
        CHECK(c.deliver(1, 200, kCreature, net::PF_IN_WORLD));
        CHECK(c.buf.latest().time_ms == 200 && c.stance_mask == 0 && c.stance_changes == 0 && c.hp_refreshes == 1);
        CHECK(!c.deliver(1, 150, kCreature, net::PF_IN_WORLD | net::PF_RUNNING | net::PF_SNEAKING));
        CHECK(c.buf.latest().time_ms == 200 && c.stance_mask == 0 && c.stance_changes == 0 && c.hp_refreshes == 1);
        CHECK(!c.deliver(1, 200, kCreature, net::PF_IN_WORLD | net::PF_RUNNING));
        CHECK(c.buf.latest().time_ms == 200 && c.stance_mask == 0 && c.stance_changes == 0 && c.hp_refreshes == 1);
        // Control: fresh sprint then fresh standing transitions still apply.
        CHECK(c.deliver(1, 250, kCreature, net::PF_IN_WORLD | net::PF_RUNNING));
        CHECK(c.buf.latest().time_ms == 250 && c.stance_mask == 2 && c.stance_changes == 1 && c.hp_refreshes == 2);
        CHECK(c.deliver(1, 300, kCreature, net::PF_IN_WORLD));
        CHECK(c.buf.latest().time_ms == 300 && c.stance_mask == 0 && c.stance_changes == 2 && c.hp_refreshes == 3);
    }

    // 2. Space Rivals emigration: older and duplicate menu poses after a fresh Space pose must not clear applied.
    {
        ConsumerState c;
        CHECK(c.deliver(2, 300, kSpace, net::PF_IN_WORLD));
        CHECK(c.emig_applied && c.menu_resets == 0 && c.hp_refreshes == 1);
        CHECK(!c.deliver(2, 250, kMenu, 0));
        CHECK(c.buf.latest().time_ms == 300 && c.buf.latest().mode == kSpace);
        CHECK(c.emig_applied && c.menu_resets == 0 && c.hp_refreshes == 1);
        CHECK(!c.deliver(2, 300, kMenu, 0));
        CHECK(c.emig_applied && c.menu_resets == 0 && c.hp_refreshes == 1);
        // Control: fresh menu transition resets emigration once.
        CHECK(c.deliver(2, 350, kMenu, 0));
        CHECK(!c.emig_applied && c.menu_resets == 1 && c.hp_refreshes == 2);
    }

    // 3. 32-bit sender timestamp wrap: fresh post-wrap pose applies, delayed pre-wrap pose is rejected.
    {
        ConsumerState c;
        CHECK(c.deliver(1, 0xFFFFFF9Cu, kCreature, net::PF_IN_WORLD));
        CHECK(c.stance_mask == 0 && c.hp_refreshes == 1);
        CHECK(c.deliver(1, 0x00000064u, kCreature, net::PF_IN_WORLD | net::PF_RUNNING));
        CHECK(c.buf.latest().time_ms == 0x00000064u && c.stance_mask == 2 && c.hp_refreshes == 2);
        // Delayed pre-wrap menu/standing state (-50 ms before wrap < +100 ms after wrap): must be rejected.
        CHECK(!c.deliver(1, 0xFFFFFFCEu, kMenu, 0));
        CHECK(c.buf.latest().time_ms == 0x00000064u && c.stance_mask == 2 && c.emig_applied && c.menu_resets == 0 &&
              c.hp_refreshes == 2);
        // Duplicate post-wrap state: must be rejected.
        CHECK(!c.deliver(1, 0x00000064u, kMenu, 0));
        CHECK(c.stance_mask == 2 && c.emig_applied && c.menu_resets == 0);
        // Fresh post-wrap standing state: clears sprint.
        CHECK(c.deliver(1, 0x000000C8u, kCreature, net::PF_IN_WORLD));
        CHECK(c.buf.latest().time_ms == 0x000000C8u && c.stance_mask == 0 && c.hp_refreshes == 3);
    }

    // 4. Control: first state at time_ms == 0 accepted, duplicate 0 rejected, fresh 50 accepted.
    {
        ConsumerState c;
        CHECK(c.deliver(1, 0, kCreature, net::PF_IN_WORLD));
        CHECK(c.hp_refreshes == 1 && c.stance_mask == 0);
        CHECK(!c.deliver(1, 0, kMenu, net::PF_IN_WORLD | net::PF_RUNNING));
        CHECK(c.hp_refreshes == 1 && c.stance_mask == 0 && c.emig_applied && c.menu_resets == 0);
        CHECK(c.deliver(1, 50, kCreature, net::PF_IN_WORLD | net::PF_RUNNING));
        CHECK(c.hp_refreshes == 2 && c.stance_mask == 2);
    }

    // 5. Control: Civ world exit and guest-side host-world observation also obey the same acceptance result.
    {
        ConsumerState civ;
        CHECK(civ.deliver(1, 400, kCiv, net::PF_IN_WORLD));
        CHECK(civ.civ_exits == 0);
        CHECK(!civ.deliver(1, 350, kMenu, 0));
        CHECK(civ.civ_exits == 0 && civ.menu_resets == 0);
        CHECK(civ.deliver(1, 450, kCreature, net::PF_IN_WORLD));
        CHECK(civ.civ_exits == 1);

        ConsumerState guest;
        CHECK(guest.deliver(0, 100, kCreature, net::PF_IN_WORLD, false));
        CHECK(guest.host_world_obs == 1 && guest.hp_refreshes == 0 && guest.menu_resets == 0);
        CHECK(!guest.deliver(0, 50, kMenu, 0, false));
        CHECK(!guest.deliver(0, 100, kMenu, 0, false));
        CHECK(guest.host_world_obs == 1 && guest.hp_refreshes == 0 && guest.menu_resets == 0);
        CHECK(guest.deliver(0, 150, kCreature, net::PF_IN_WORLD, false));
        CHECK(guest.host_world_obs == 2);
    }
}

// BUG-2151: downstream interpolation buffer and clock offset reset once per confirmed slot
// generation change so an earlier occupant's +120 s clock lead cannot lock out the replacement.
static void test_bug2151_downstream_generation_reset()
{
    printf("downstream SnapshotBuffer and clock reset on pose generation change (BUG-2151)\n");
    net::SnapshotBuffer buf;
    uint32_t seen_gen = 0;

    net::PlayerState a{};
    a.id = 2;
    a.time_ms = 125000u; // A has a +120 s clock lead
    a.pos = {111.f, 15.f, 5.f};
    a.flags = net::PF_IN_WORLD;
    CHECK(!coop_core::sync_pose_generation(buf, seen_gen, 0));
    buf.push(a, 5.0);
    CHECK(!buf.empty() && buf.latest().pos.x == 111.f);

    // Steady generation does not clear the buffer.
    CHECK(!coop_core::sync_pose_generation(buf, seen_gen, 0));
    CHECK(!buf.empty() && buf.latest().pos.x == 111.f);

    // Confirmed replacement advances generation 0 -> 1: clears buffer & ClockOffset exactly once.
    CHECK(coop_core::sync_pose_generation(buf, seen_gen, 1));
    CHECK(buf.empty() && seen_gen == 1);

    for (int i = 0; i < 6; i++) {
        CHECK(!coop_core::sync_pose_generation(buf, seen_gen, 1));
        net::PlayerState b{};
        b.id = 2;
        b.time_ms = (uint32_t)(5000 + i * 50); // far behind A's 125000 ms clock
        b.pos = {(float)(200 + i), 15.f, 5.f};
        b.flags = net::PF_IN_WORLD;
        buf.push(b, 5.1 + i * 0.05);
    }
    CHECK(!buf.empty() && buf.latest().pos.x == 205.f && buf.latest().time_ms == 5250u);
    net::PlayerState sampled{};
    CHECK(buf.sample(5.35, sampled) && sampled.pos.x >= 200.f && sampled.pos.x <= 206.f);
}

// BUG-2230: unit verification of WSTATE trailer backward compatibility with 0.8.15 legacy readers/senders,
// per-row freshness, merged herd_evo freshness, and immediate callback gating (cell_spend_ack / cell_spent_own).
static void test_bug2230_wsync_freshness_units()
{
    printf("WSTATE freshness and legacy wire interop (BUG-2230)\n");
    constexpr uint32_t kCell = 0x1654C00u;

    // 1. New host packet with trailer is readable by a simulated 0.8.15 legacy reader that stops after n rows.
    wsync::HostSeq hseq;
    wsync::Table t10;
    wsync::Entry e10;
    e10.key = 1; e10.v[0] = 10; e10.v[1] = 50;
    t10.push_back(e10);
    auto b1 = wsync::build_batches(kCell, {{6, 2, 0, &t10}}, hseq);
    CHECK(b1.size() == 1 && b1[0].pkt.has_rev);
    net::Writer w1;
    b1[0].pkt.write(w1);
    {
        net::Reader legacy_r(w1.data.data(), w1.size());
        CHECK(legacy_r.u8() == 0);
        CHECK(legacy_r.u32() == kCell);
        CHECK(legacy_r.u8() == 1);
        CHECK(legacy_r.u8() == 6 && legacy_r.u8() == 2 && legacy_r.u8() == 1);
        CHECK(legacy_r.u32() == 1 && legacy_r.u32() == 10 && legacy_r.u32() == 50);
        CHECK(legacy_r.ok());
        // Trailer sits strictly after the legacy rows so 0.8.15 stops before it.
        CHECK(legacy_r.left() > 0);
    }

    // 2. Round-trip decoded packet preserves rev & rejects older replacement row on the same world.
    wsync::Table t20 = t10;
    t20[0].v[0] = 20;
    auto b2 = wsync::build_batches(kCell, {{6, 2, 0, &t20}}, hseq);
    CHECK(b2.size() == 1 && b2[0].pkt.has_rev && b2[0].pkt.world_gen == b1[0].pkt.world_gen);
    net::Writer w2;
    b2[0].pkt.write(w2);

    wsync::Packet d1, d2;
    net::Reader r1(w1.data.data(), w1.size()), r2(w2.data.data(), w2.size());
    CHECK(d1.read(r1) && d1.has_rev && r1.left() == 0);
    CHECK(d2.read(r2) && d2.has_rev && r2.left() == 0);

    wsync::GuestRowState g;
    CHECK(wsync::accept_replace_row(g, d2.mode, 1.4, wsync::Table(d2.rows[0].entries),
                                    d2.has_rev, d2.world_gen, d2.rev));
    CHECK(!wsync::accept_replace_row(g, d1.mode, 1.5, wsync::Table(d1.rows[0].entries),
                                     d1.has_rev, d1.world_gen, d1.rev));
    CHECK(g.want.size() == 1 && g.want[0].v[0] == 20u && g.received == 1);

    // 3. Truncated or malformed trailer is cleanly rejected by Packet::read.
    if (w2.size() > 2) {
        net::Reader trunc(w2.data.data(), w2.size() - 2);
        wsync::Packet bad;
        CHECK(!bad.read(trunc));
    }
}

// BUG-2231: legacy 0.8.15 guest interop for multi-page markers (continuation row_id 20 skipped,
// page 0 keeps all 12 markers without false release) and legacy host fallback (<12 complete, ==12 partial).
static void test_bug2231_marker_paging_and_completeness()
{
    printf("WSTATE marker paging legacy interop and completeness (BUG-2231)\n");
    constexpr uint32_t kTribe = 0x1654C02u;

    std::vector<wsync::SpotRecordInput> spots;
    for (uint32_t k = 1; k <= 13; k++) {
        wsync::SpotRecordInput s;
        s.key = k;
        s.has_marker = true;
        s.has_asked = true;
        s.pos_bits[0] = k;
        s.asked_bits[0] = k;
        spots.push_back(s);
    }
    wsync::Table m13;
    wsync::collect_eligible_markers(spots, m13);
    CHECK(m13.size() == 13);

    wsync::HostSeq hseq;
    auto batches = wsync::build_batches(kTribe, {{wsync::kRowMarker, 6, 0, &m13}}, hseq);
    CHECK(batches.size() == 2);
    if (batches.size() >= 2) {
        CHECK(batches[0].pkt.has_marker_page && batches[0].pkt.marker_page.page_index == 0 &&
              batches[0].pkt.marker_page.page_count == 2 && batches[0].pkt.rows.size() == 1 &&
              batches[0].pkt.rows[0].id == wsync::kRowMarker && batches[0].pkt.rows[0].entries.size() == 12);
        CHECK(batches[1].pkt.has_marker_page && batches[1].pkt.marker_page.page_index == 1 &&
              batches[1].pkt.marker_page.page_count == 2 && batches[1].pkt.rows.size() == 1 &&
              batches[1].pkt.rows[0].id == wsync::kRowMarkerPage && batches[1].pkt.rows[0].entries.size() == 1);
    }

    // Simulated legacy 0.8.15 guest parser: recognizes only row_id 15, ignores row_id 20 and trailer.
    // Must keep 12 entries from page 0 and never clobber them with page 1's 1 entry!
    wsync::Table legacy_guest_want;
    for (const auto& b : batches) {
        net::Writer w;
        b.pkt.write(w);
        net::Reader r(w.data.data(), w.size());
        CHECK(r.u8() == 0 && r.u32() == kTribe);
        int nr = r.u8();
        for (int k = 0; k < nr; k++) {
            uint8_t id = r.u8();
            int nv = r.u8();
            int ne = r.u8();
            CHECK(r.ok() && nv <= wsync::kMaxV && ne <= wsync::kMaxN);
            wsync::Table t;
            for (int e = 0; e < ne; e++) {
                wsync::Entry x;
                x.key = r.u32();
                for (int j = 0; j < nv; j++)
                    x.v[j] = r.u32();
                t.push_back(x);
            }
            if (id == wsync::kRowMarker && nv == 6)
                legacy_guest_want = std::move(t);
        }
        CHECK(r.ok());
    }
    CHECK(legacy_guest_want.size() == 12);

    // Legacy 0.8.15 host sending 12 markers (no page trailer) -> treated as possibly partial (complete=false);
    // sending 11 markers (no page trailer) -> treated as complete (complete=true).
    {
        wsync::GuestRowState g;
        wsync::Table t12(m13.begin(), m13.begin() + std::min<size_t>(12, m13.size()));
        CHECK(wsync::accept_marker_row(g, kTribe, 1.0, wsync::kRowMarker, std::move(t12),
                                       false, 0, 0, false, {}));
        CHECK(!g.marker.complete);
        wsync::Table t11(m13.begin(), m13.begin() + std::min<size_t>(11, m13.size()));
        CHECK(wsync::accept_marker_row(g, kTribe, 2.0, wsync::kRowMarker, std::move(t11),
                                       false, 0, 0, false, {}));
        CHECK(g.marker.complete);
    }
}

// BUG-2157: cross-locale MSG_VOTE target stage & banner rendering across all 5x5 language pairs,
// ready-reset after mode toggle, non-transition votes, and legacy 0.8.15 senders.
static void test_bug2157_vote_next_stage_cross_locale()
{
    printf("MSG_VOTE stable destination across all 5x5 locales (BUG-2157)\n");
    const i18n::Lang saved_lang = i18n::lang();
    const bool saved_auto = i18n::is_auto();

    constexpr uint8_t kVoteAction = 2;
    constexpr uint8_t kVoteSuperweapon = 4;
    constexpr uint8_t kVoteResetReady = 8;

    // 1. All 25 ordered (host, guest) pairs across all 5 locales for Cell -> Creature (initial + after ready reset).
    for (bool reset_ready : {false, true}) {
        for (int h = 0; h < (int)i18n::Lang::Count; h++) {
            for (int g = 0; g < (int)i18n::Lang::Count; g++) {
                i18n::set_lang((i18n::Lang)h);
                coop_core::VoteMsg tx;
                tx.active = true;
                tx.left = 60;
                tx.text = std::string("Host") + i18n::tr(" wants to move on to the Creature stage");
                tx.editor = 0;
                tx.flags = (uint8_t)(kVoteAction | (reset_ready ? kVoteResetReady : 0));
                tx.round = reset_ready ? 2u : 1u;
                tx.has_next_stage = true;
                tx.next_stage = (uint8_t)rivals::Stage::Creature;

                net::Writer w;
                tx.write(w);

                // Guest receives in its own locale.
                i18n::set_lang((i18n::Lang)g);
                net::Reader r(w.data.data(), w.size());
                coop_core::VoteMsg rx;
                CHECK(rx.read(r));
                CHECK(rx.has_next_stage && rx.next_stage == (uint8_t)rivals::Stage::Creature);
                const uint8_t ns = coop_core::resolve_vote_next_stage(
                    rx.active, rx.has_next_stage, rx.next_stage, rivals::kModeCell, false, false, rx.text);
                CHECK(ns == (uint8_t)rivals::Stage::Creature);

                // Banner must render stage & next mode in the guest's local language (not raw host fallback text).
                const rivals::StageMode m = reset_ready ? rivals::StageMode::Rivals : rivals::StageMode::Together;
                const std::string banner =
                    coop_core::format_vote_banner("Host", ns, rx.text, true, m, 1, 2, rx.left);
                const char* loc_stage = i18n::tr(rivals::stage_name(rivals::Stage::Creature, false),
                                                 rivals::stage_name(rivals::Stage::Creature, true));
                const char* loc_mode = i18n::tr(rivals::mode_name(m, false), rivals::mode_name(m, true));
                CHECK(banner.find(loc_stage) != std::string::npos);
                CHECK(banner.find(std::string("[") + loc_mode + "]") != std::string::npos);
            }
        }
    }

    // 2. Non-transition votes (action/superweapon/regular editor) carry Stage::None and never misclassify,
    //    even if custom text mentions a stage name.
    {
        i18n::set_lang(i18n::Lang::Ru);
        coop_core::VoteMsg tx;
        tx.active = true;
        tx.left = 60;
        tx.text = "Host wants to fire superweapon (Creature stage test)";
        tx.editor = 0;
        tx.flags = kVoteAction | kVoteSuperweapon;
        tx.round = 3u;
        tx.has_next_stage = true;
        tx.next_stage = (uint8_t)rivals::Stage::None;
        net::Writer w;
        tx.write(w);

        i18n::set_lang(i18n::Lang::En);
        net::Reader r(w.data.data(), w.size());
        coop_core::VoteMsg rx;
        CHECK(rx.read(r) && rx.has_next_stage && rx.next_stage == (uint8_t)rivals::Stage::None);
        const uint8_t ns = coop_core::resolve_vote_next_stage(
            rx.active, rx.has_next_stage, rx.next_stage, rivals::kModeCiv, false, false, rx.text);
        CHECK(ns == (uint8_t)rivals::Stage::None);
        const std::string banner =
            coop_core::format_vote_banner("Host", ns, rx.text, true, rivals::StageMode::Rivals, 1, 2, rx.left);
        CHECK(banner.find(rx.text) != std::string::npos);
    }

    // 3. Legacy 0.8.15 sender (no trailing next_stage byte) retains text & editor fallbacks,
    //    and legacy non-transition votes still resolve Stage::None.
    {
        net::Writer lw;
        lw.u8(1);
        lw.u8(55);
        lw.str8("Host wants to move on to the Creature stage");
        lw.u32(0);
        lw.u8(kVoteAction);
        lw.u32(4u);
        net::Reader lr(lw.data.data(), lw.size());
        coop_core::VoteMsg rx;
        CHECK(rx.read(lr) && !rx.has_next_stage);
        i18n::set_lang(i18n::Lang::Ru);
        CHECK(coop_core::resolve_vote_next_stage(rx.active, rx.has_next_stage, rx.next_stage,
                                                 rivals::kModeCell, false, false, rx.text) ==
              (uint8_t)rivals::Stage::Creature);

        // Legacy non-transition vote keeps Stage::None.
        net::Writer lw2;
        lw2.u8(1);
        lw2.u8(50);
        lw2.str8("Host wants to test an action");
        lw2.u32(0);
        lw2.u8(kVoteAction);
        lw2.u32(5u);
        net::Reader lr2(lw2.data.data(), lw2.size());
        coop_core::VoteMsg rx2;
        CHECK(rx2.read(lr2) && !rx2.has_next_stage);
        CHECK(coop_core::resolve_vote_next_stage(rx2.active, rx2.has_next_stage, rx2.next_stage,
                                                 rivals::kModeCell, false, false, rx2.text) ==
              (uint8_t)rivals::Stage::None);
    }

    // 4. Legacy 0.8.15 guest reader ignores trailing next_stage byte cleanly.
    {
        coop_core::VoteMsg tx;
        tx.active = true;
        tx.left = 45;
        tx.text = "Host wants to move on to the Creature stage";
        tx.editor = 0;
        tx.flags = kVoteAction | kVoteResetReady;
        tx.round = 9u;
        tx.has_next_stage = true;
        tx.next_stage = (uint8_t)rivals::Stage::Creature;
        net::Writer w;
        tx.write(w);

        net::Reader leg(w.data.data(), w.size());
        CHECK(leg.u8() == 1 && leg.u8() == 45 && leg.str8() == tx.text);
        CHECK(leg.u32() == 0 && leg.u8() == (kVoteAction | kVoteResetReady) && leg.u32() == 9u);
        CHECK(leg.ok() && leg.left() == 1);
    }

    // 5. All four stage transitions (Creature, Tribe, Civ, Space), out-of-range normalization, and inactive clear.
    {
        for (uint8_t s = 1; s < (uint8_t)rivals::kStages; s++) {
            coop_core::VoteMsg tx;
            tx.active = true;
            tx.left = 60;
            tx.text = "Opaque";
            tx.editor = 0;
            tx.flags = kVoteAction;
            tx.round = 10u + s;
            tx.has_next_stage = true;
            tx.next_stage = s;
            net::Writer w;
            tx.write(w);
            net::Reader r(w.data.data(), w.size());
            coop_core::VoteMsg rx;
            CHECK(rx.read(r) && rx.has_next_stage && rx.next_stage == s);
            CHECK(coop_core::resolve_vote_next_stage(rx.active, rx.has_next_stage, rx.next_stage,
                                                     rivals::kModeCell, false, false, rx.text) == s);
        }
        // Invalid stage value normalizes to Stage::None; inactive vote returns Stage::None.
        CHECK(coop_core::resolve_vote_next_stage(true, true, 99u, rivals::kModeCell, false, false,
                                                 "Host wants to move on to the Creature stage") ==
              (uint8_t)rivals::Stage::None);
        CHECK(coop_core::resolve_vote_next_stage(false, true, (uint8_t)rivals::Stage::Creature,
                                                 rivals::kModeCell, false, false,
                                                 "Host wants to move on to the Creature stage") ==
              (uint8_t)rivals::Stage::None);
        // Legacy Russian host (no next_stage byte) with English guest also resolves cleanly via fallback.
        i18n::set_lang(i18n::Lang::Ru);
        const std::string ru_text = std::string("Host") + i18n::tr(" wants to move on to the Creature stage");
        i18n::set_lang(i18n::Lang::En);
        CHECK(coop_core::resolve_vote_next_stage(true, false, (uint8_t)rivals::Stage::None,
                                                 rivals::kModeCell, false, false, ru_text) ==
              (uint8_t)rivals::Stage::Creature);
    }

    i18n::set_lang(saved_lang, saved_auto);
}

int main(int argc, char** argv)
{
    g_nofix = argc > 1 && std::string(argv[1]) == "--nofix";
    test_give_pick_leave();
    test_dna_route();
    test_dna_pace();
    test_dna_ledger();
    test_host_world();
    test_settings();
    test_i18n_and_privacy();
    test_find();
    test_label_layout();
    test_held_cmds();
    test_chunks();
    test_cycle();
    test_space_origin();
    test_space_dir();
    test_actor_scope();
    test_history();
    test_manifest();
    test_compat();
    test_effect_xf();
    test_numbers();
    test_players();
    test_give_target();
    test_sreport();
    test_world_path();
    test_world_transfer();
    test_planet_rx();
    test_task_drop();
    test_model_paint_runs();
    test_model_paint_run_after();
    test_bem_rle_and_creature_data();
    test_starter_warn_host_mode();
    test_updater_security_and_semver();
    test_shared_food_deferral();
    test_bug2213_pose_acceptance_order();
    test_bug2151_downstream_generation_reset();
    test_bug2230_wsync_freshness_units();
    test_bug2231_marker_paging_and_completeness();
    test_bug2157_vote_next_stage_cross_locale();
    if (g_fail) {
        printf("%d FAILED\n", g_fail);
        return 1;
    }
    printf("validate tests OK\n");
    return 0;
}
