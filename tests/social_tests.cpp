// Native regressions for the Creature guest's social controls.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <set>
#include <tuple>
#include "game.h"
#include "lifecycle.h"
#include "player_life.h"
#include "social_logic.h"
#include "wire/creature_social.h"

#define NEST_PURE_HELPERS_ONLY
#include "nest.cpp"
#undef NEST_PURE_HELPERS_ONLY

static void test_meter_queue()
{
    using social_logic::lost_target;
    assert(!lost_target(false, false, true, 7, -1)); // body awaits the pump
    assert(lost_target(false, false, true, 7, 8));   // switched target
    assert(lost_target(false, false, false, 7, -1)); // despawn
    assert(lost_target(true, true, true, 7, 7));     // death wins
    assert(!lost_target(true, false, false, 7, 7));

    for (int op = 0; op <= 5; ++op) {
        social::MeterTask task{op, 7, 1.f, 1};
        task.epoch = 19;
        assert(task.can_run(19, true, false));
        assert(task.can_run(20, true, false) == (op == 3));
        assert(task.can_run(19, false, false) == (op == 3));
        assert(task.can_run(19, true, true) == (op == 3));
    }
    social::MeterQueue q;
    q.tasks = {{0, 7, 0, 2}, {2, 7, 1, 1}, {3, 7, 0, 1}};
    q.anim.active = true;
    assert(q.held() == 3);
    q.reset();
    assert(!q.anim.active && q.tasks.size() == 1 && q.tasks.front().op == 3);
    assert(q.held() == 0);
    q.reset();
    assert(q.tasks.size() == 1);
    q.tasks.clear();
    auto close = [&](int npc) { q.tasks.push_back({3, npc, 0, 1}); };
    q.finish(-1, true, close);
    q.finish(7, false, close);
    assert(q.tasks.empty());
    q.finish(7, true, close);
    assert(q.tasks.size() == 1 && q.tasks.front().op == 3 && q.tasks.front().npc == 7);

    // A world switch can happen before the UI pump sees the open and win. Proxy id 7
    // may already refer to a different animal when the deferred task finally runs.
    q.tasks = {{0, 7, 0, 2}, {2, 7, 1, 1}};
    q.anim = {true, true, 7};
    q.finish(-1, true, close);
    assert(social_logic::meter_effective_npc(-1, q.tasks) == -1);
    assert(q.tasks.empty() && !q.anim.active);
    q.tasks = {{1, 8, 0.5f, 1}, {2, 8, 1, 1}};
    q.finish(8, true, close);
    assert(q.tasks.size() == 1 && q.tasks.front().op == 3 && q.tasks.front().npc == 8);
    q.reset();
    assert(q.held() == 0 && q.tasks.size() == 1);
}

static void test_queued_reply()
{
    using social_logic::ReplyRetry;

    // BUG-1941: Dance is still blocked by the last animation. A resend of this round can
    // unblock the retry, but a new round, even one with the same move, needs a fresh key.
    ReplyRetry dance{3, 7, 0, 0x22, 2, 11.2};
    assert(dance.pending(7, 0, 10.7));
    assert(dance.pending(7, 0, 11.2));
    assert(!dance.pending(7, 0, 11.21));
    assert(!dance.pending(7, 1, 10.7));
    assert(!dance.pending(8, 0, 10.7));
    assert(!dance.pending(-1, 0, 10.7));
    assert(dance.matches(0x22, 2));
    assert(!dance.matches(0x23, 4));
    assert(!dance.matches(0x22, 0));
    assert(!dance.matches(0x27, 2));

    dance.round = -1;
    assert(!dance.pending(7, 0, 10.7));
    dance = {};
    assert(!dance.pending(7, 0, 10.7));
}

static void test_prompt_target()
{
    using social_logic::current_prompt;
    assert(current_prompt(7, 7, 0, 1));
    assert(current_prompt(7, 7, 1, 2));
    assert(!current_prompt(9, 7, 0, 1)); // switched to another NPC
    assert(!current_prompt(-1, 7, 0, 1)); // cancelled
    assert(!current_prompt(-1, 65535, 0, 1));
    assert(!current_prompt(7, 7, 0, 0));
    assert(!current_prompt(7, 7, 2, 2));
    assert(!current_prompt(7, 7, -1, 2));
}

static void test_solo_events_and_keep_own()
{
    using namespace social_logic;

    // solo_event: only 0 (adult killed), 3 (impressed), 5 (young killed)
    assert(solo_event(0));
    assert(solo_event(3));
    assert(solo_event(5));
    for (int ev : {-1, 1, 2, 4, 6, 99})
        assert(!solo_event(ev));

    // keep_own: true iff fix && guest && host_away && !mirror
    assert(keep_own(true, true, true, false));
    assert(!keep_own(false, true, true, false));
    assert(!keep_own(true, false, true, false));
    assert(!keep_own(true, true, false, false));
    assert(!keep_own(true, true, true, true));

    // enforce_now: host_away blocks; recent solo send holds until newer table or kSoloHoldS
    assert(enforce_now(false, true, 10.0, 9.0, 8.0));
    assert(!enforce_now(true, true, 10.0, -1.0, 10.0));
    assert(!enforce_now(true, false, 11.0, 10.0, 10.0));
    assert(enforce_now(true, false, 11.0, 10.0, 10.1));
    assert(enforce_now(true, false, 13.0, 10.0, 9.0));
    assert(enforce_now(true, false, 10.0, -1.0, 0.0));

    // SoloEvents add, dedupe, kSoloCountMax, kSoloMax, entry_ok
    SoloEvents se;
    assert(se.empty());
    uint32_t k1[3] = {0x1111u, 1u, 2u};
    assert(!se.add(k1, 2)); // invalid event
    assert(se.empty() && se.dropped == 0);
    for (int i = 0; i < (int)kSoloCountMax; i++)
        assert(se.add(k1, 3));
    assert(!se.add(k1, 3) && se.dropped == 1);
    assert(se.v.size() == 1 && se.v[0].count == kSoloCountMax);
    assert(entry_ok(se.v[0]));

    SoloEvent bad_zero{{0u, 1u, 2u}, 3, 1};
    SoloEvent bad_cnt{{1u, 1u, 2u}, 3, 0};
    SoloEvent bad_hi{{1u, 1u, 2u}, 3, (uint16_t)(kSoloCountMax + 1)};
    SoloEvent bad_ev{{1u, 1u, 2u}, 2, 1};
    assert(!entry_ok(bad_zero) && !entry_ok(bad_cnt) && !entry_ok(bad_hi) && !entry_ok(bad_ev));

    for (uint32_t i = 1; i < (uint32_t)kSoloMax; i++) {
        uint32_t ki[3] = {0x2000u + i, 1u, 2u};
        assert(se.add(ki, 0));
    }
    assert(se.v.size() == kSoloMax);
    uint32_t k_over[3] = {0x9999u, 1u, 2u};
    assert(!se.add(k_over, 5) && se.dropped == 2);
    se.clear();
    assert(se.empty());
}

static void test_pack_owners_and_recruit()
{
    using namespace social_logic;

    assert(pack_limit_for_brain(-1) == 0);
    assert(pack_limit_for_brain(0) == 0);
    assert(pack_limit_for_brain(2) == 2);
    assert(pack_limit_for_brain(5) == kMaxPackSize);

    assert(can_recruit(false, true, false, 0, 3) == RecruitFail::Disabled);
    assert(can_recruit(true, false, false, 0, 3) == RecruitFail::NotAllied);
    assert(can_recruit(true, true, true, 0, 3) == RecruitFail::AlreadyInPack);
    assert(can_recruit(true, true, false, 0, 0) == RecruitFail::PackFull);
    assert(can_recruit(true, true, false, 2, 2) == RecruitFail::PackFull);
    assert(can_recruit(true, true, false, 1, 2) == RecruitFail::Ok);

    PackOwners po;
    assert(po.owner_of(10) == kNoOwner && po.count_of(1) == 0);
    assert(!po.add(10, 0, 3)); // host id 0 invalid
    assert(!po.add(10, 8, 3)); // >= 8 invalid
    assert(!po.add(10, 1, 0)); // max_pack 0 rejected
    assert(po.add(10, 1, 2));
    assert(!po.add(10, 2, 2)); // duplicate npc id rejected
    assert(po.add(11, 1, 2));
    assert(!po.add(12, 1, 2)); // player 1 at cap 2
    assert(po.add(12, 2, 5));  // player 2 succeeds (cap clamped to 3)
    assert(po.owner_of(10) == 1 && po.owner_of(12) == 2 && po.count_of(1) == 2 && po.count_of(2) == 1);

    assert(po.remove(10) && !po.remove(10) && po.owner_of(10) == kNoOwner && po.count_of(1) == 1);
    auto rel1 = po.release_player(1);
    assert(rel1.size() == 1 && rel1[0] == 11 && po.count_of(1) == 0 && po.count_of(2) == 1);
    po.clear();
    assert(po.count_of(2) == 0 && po.owner_of(12) == kNoOwner);

    // BUG-2025: Together Own-Species recruit allows non-player adult nestmates from shared home nest, blocks babies/players
    assert(together_guest_can_recruit_target(false, true, false, false, 6, true, false));
    assert(together_guest_can_recruit_target(false, false, true, false, 0, true, false));
    assert(!together_guest_can_recruit_target(false, true, true, false, 6, false, false)); // baby blocked
    assert(!together_guest_can_recruit_target(false, true, true, false, 6, true, true));   // player avatar/puppet blocked
    assert(together_guest_can_recruit_target(false, false, false, true, 3));
    assert(together_guest_can_recruit_target(false, false, false, false, 6));
    assert(together_guest_can_recruit_target(true, true, true, false, 6));
    assert(!together_guest_can_recruit_target(false, false, false, false, 3));

    auto tc = reconcile_temp_count(2, 1, 5);
    assert(tc.clamped == 2 && tc.drifted);
    auto tc_ok = reconcile_temp_count(3, 2, 2);
    assert(tc_ok.clamped == 2 && !tc_ok.drifted);
    assert(should_rebind_pack_member(true, true, true, true, false));
    assert(!should_rebind_pack_member(true, true, true, true, true));
    assert(is_orphan_guest_temp(true, false, false, false, true, 0));
    assert(!is_orphan_guest_temp(true, false, false, false, true, 10));
    assert(should_block_host_posse_card(true, true, true, false, false));
    assert(!should_block_host_posse_card(true, false, true, true, true));
    assert(should_strip_pack_on_save(true, true, true, true));
    assert(should_strip_guest_pack_on_save(true, true, true, true));
    assert(keep_idle_guest_packmate(true, true, true, false, true, false));
    assert(!keep_idle_guest_packmate(true, true, true, true, true, false));
}

static void test_meter_seq_and_proxy_guards()
{
    using namespace social_logic;

    struct Task {
        int op;
        int npc;
    };
    std::vector<Task> tasks;
    assert(!meter_has_pending_open(tasks, 7));
    assert(meter_effective_npc(-1, tasks) == -1);

    tasks.push_back({0, 7}); // open 7
    assert(meter_has_pending_open(tasks, 7));
    assert(!meter_has_pending_open(tasks, 8));
    assert(meter_effective_npc(-1, tasks) == 7);

    tasks.push_back({3, 8}); // close unrelated npc 8 leaves 7 pending
    assert(meter_has_pending_open(tasks, 7));
    tasks.push_back({3, 7}); // close 7 cancels pending open
    assert(!meter_has_pending_open(tasks, 7));
    assert(meter_effective_npc(7, tasks) == -1);

    tasks.push_back({0, 7}); // re-open 7
    assert(meter_has_pending_open(tasks, 7));
    tasks.push_back({3, -1}); // wildcard close cancels all
    assert(!meter_has_pending_open(tasks, 7));

    assert(meter_close_due(false, 10.0, 10.1, 2.0));
    assert(meter_close_due(true, -1.0, 10.1, 2.0));
    assert(!meter_close_due(true, 10.0, 11.5, 2.0));
    assert(meter_close_due(true, 10.0, 12.0, 2.0));

    assert(std::fabs(meter_bar_delta(true, 0.2f, 0.8f) - 0.3f) < 1e-5f);
    assert(std::fabs(meter_bar_delta(false, 0.2f, 0.8f) - 0.6f) < 1e-5f);
    assert(meter_bar_delta(true, 0.5f, 0.504f) == 0.0f);

    // Sequence matching across prompt / progress / act / cancel / result
    assert(prompt_matches_engage_seq(0, 5));
    assert(prompt_matches_engage_seq(5, 0));
    assert(prompt_matches_engage_seq(5, 5));
    assert(!prompt_matches_engage_seq(4, 5));
    assert(progress_matches_engage_seq(3, 3) && !progress_matches_engage_seq(2, 3));
    assert(act_matches_game_seq(7, 7) && !act_matches_game_seq(6, 7));
    assert(cancel_matches_game_seq(9, 9) && !cancel_matches_game_seq(8, 9));
    assert(result_matches_engage_seq(false, false, 1, 2)); // not mine -> pass
    assert(result_matches_engage_seq(true, true, 1, 2));   // ok -> pass
    assert(!result_matches_engage_seq(true, false, 1, 2)); // stale failure -> drop
    assert(result_matches_engage_seq(true, false, 2, 2));  // current failure -> accept

    // Proxy anim suppression, guest status unblock, reclick-sing block, rounds, progress bytes, DNA sanity
    assert(should_suppress_proxy_anim(true, true, 7, 7, 20.0, 10.0, -100.0));
    assert(!should_suppress_proxy_anim(true, true, 7, 8, 20.0, 10.0, 19.0));
    assert(!should_suppress_proxy_anim(true, true, 7, 7, 90.0, 10.0, 70.0));
    assert(should_suppress_proxy_anim(true, true, 7, 7, 90.0, 10.0, 80.0));
    assert(!should_suppress_proxy_anim(false, true, 7, 7, 20.0, 10.0, 19.0));

    assert(unblock_guest_social_status(5, true, true, false, false, 7, false, 7, 1, true, true));
    assert(!unblock_guest_social_status(5, true, true, false, false, 7, false, 7, 1, true, false)); // answered prompt
    assert(!unblock_guest_social_status(5, true, true, false, false, 8, false, 7, 1, true, true));  // other proxy
    assert(!unblock_guest_social_status(0, true, true, false, false, 7, false, 7, 1, true, true));  // not status 5
    assert(unblock_guest_social_status(5, true, true, false, false, 7, false, -1, 1, false, true));

    assert(block_reclick_sing(false, true, true, 2, 1));
    assert(!block_reclick_sing(true, true, true, 2, 1));  // HUD/key always allowed
    assert(!block_reclick_sing(false, true, true, 1, 1)); // Sing prompt allows Sing
    assert(!block_reclick_sing(false, true, true, 2, 2)); // Dance during Dance prompt allowed

    assert(social_rounds_needed(3, true, false) == 3);
    assert(social_rounds_needed(3, true, true) == 4);
    assert(social_rounds_needed(3, false, true) == 2);
    assert(social_rounds_needed(1, false, false) == 1);

    uint8_t d = 0, n = 0;
    encode_progress_bytes(30.f, 35.f, false, d, n);
    assert(n == 255 && d > 0 && d < 255);
    encode_progress_bytes(35.f, 35.f, true, d, n);
    assert(n == 255 && d == 255);
    encode_progress_bytes(10.f, 10.f, false, d, n);
    assert(n == 100 && d == 99);

    assert(sane_result_dna(0.f) && sane_result_dna(250.f));
    assert(!sane_result_dna(-1.f) && !sane_result_dna(10000.f) && !sane_result_dna(std::numeric_limits<float>::quiet_NaN()));
    assert(should_materialize_rel(true, true, true, true, 0, 5));
    assert(!should_materialize_rel(true, true, true, true, 0, 6));
    assert(!should_materialize_rel(true, true, true, true, 3, 5));
    assert(social_kind_name(1)[0] == 'S' && social_kind_name(4)[0] == 'P' && social_kind_name(99)[0] == '\0');

    // BUG-2026: prevent 1/2 instant social win, smooth meter animation progress, and inter-round timeout gap
    assert(min_social_rounds_to_win(1) == 1);
    assert(min_social_rounds_to_win(2) == 2);
    assert(min_social_rounds_to_win(3) == 2);
    assert(min_social_rounds_to_win(4) == 3);
    {
        // Lv3 player (3 pts) vs 2-round Lv1 target (needed = 2.0, prompt[0]=1.0, prompt[1]=1.0): cannot win on round 1/2
        bool won = false;
        float s1 = apply_social_round_score(0.f, 3.f, 2.f, 1.f, 0, 2, won);
        assert(!won && s1 < 2.f && s1 >= 0.99f);
        float s2 = apply_social_round_score(s1, 3.f, 2.f, 2.f, 1, 2, won);
        assert(won && s2 >= 2.f);

        // 1-round social still wins in 1 round
        bool won1 = false;
        float r1 = apply_social_round_score(0.f, 2.f, 1.f, 1.f, 0, 1, won1);
        assert(won1 && r1 >= 1.f);

        // 3-round social requires at least 2 rounds even with Lv5 + pack bonus
        bool won3 = false;
        float t1 = apply_social_round_score(0.f, 8.f, 3.f, 1.f, 0, 3, won3);
        assert(!won3 && t1 < 3.f);
        float t2 = apply_social_round_score(t1, 8.f, 3.f, 2.f, 1, 3, won3);
        assert(won3 && t2 >= 3.f);
    }
    assert(meter_anim_t(10.0, 10.0, kMeterFillS) == 0.0f);
    assert(std::fabs(meter_anim_t(10.45, 10.0, kMeterFillS) - 0.5f) < 1e-4f);
    assert(meter_anim_t(11.0, 10.0, kMeterFillS) == 1.0f);
    assert(meter_anim_t(10.0, 10.0, 0.0) == 1.0f);
    assert(kPromptTimeoutGapS >= 0.8);

    // BUG-2036: K_PROMPT bar-0 target tail codec, K_RESULT post-win relation tail, and fail drain hold timer
    assert(encode_prompt_bar0_byte(1.0f, 3.0f) == 85);
    assert(encode_prompt_bar0_byte(2.0f, 3.0f) == 170);
    assert(encode_prompt_bar0_byte(3.0f, 3.0f) == 255);
    assert(encode_prompt_bar0_byte(5.0f, 3.0f) == 255);
    assert(encode_prompt_bar0_byte(0.001f, 100.0f) == 1);
    assert(encode_prompt_bar0_byte(0.0f, 3.0f) == 0);
    assert(encode_prompt_bar0_byte(1.0f, 0.0f) == 0);
    assert(encode_prompt_bar0_byte(std::numeric_limits<float>::quiet_NaN(), 3.0f) == 0);

    assert(std::fabs(decode_prompt_bar0_frac(85, 0, 3) - (85.0f / 255.0f)) < 1e-5f);
    assert(std::fabs(decode_prompt_bar0_frac(255, 2, 3) - 1.0f) < 1e-5f);
    // Legacy host (no trailing byte -> 0): falls back to (round_idx + 1) / total_rounds
    assert(std::fabs(decode_prompt_bar0_frac(0, 0, 3) - (1.0f / 3.0f)) < 1e-5f);
    assert(std::fabs(decode_prompt_bar0_frac(0, 1, 2) - 1.0f) < 1e-5f);
    assert(decode_prompt_bar0_frac(0, -1, 3) == 0.0f);
    assert(decode_prompt_bar0_frac(0, 0, 0) == 0.0f);

    // Backward-compatible K_PROMPT wire round-trip with trailing 1-byte bar0_pct for seq == 0 AND seq != 0
    for (uint16_t seq : {uint16_t(0), uint16_t(42)}) {
        net::Writer w;
        wire::creature_social::Prompt{17, 1, 3, 0x1111u, 2u, 0x2222u, seq}.write(w);
        w.u8(encode_prompt_bar0_byte(2.0f, 3.0f));
        net::Reader r(w.data.data(), w.data.size());
        uint8_t kind = r.u8();
        uint16_t nid = r.u16();
        wire::creature_social::Prompt decoded;
        assert(kind == wire::creature_social::K_PROMPT && decoded.read_body(nid, r));
        assert(decoded.id == 17 && decoded.index == 1 && decoded.count == 3 && decoded.seq == seq);
        assert(r.left() == 1);
        uint8_t tail_b0 = r.u8();
        assert(r.ok() && r.left() == 0 && tail_b0 == 170);
    }
    // Legacy K_PROMPT (no trailing byte): new guest sees r.left() == 0 and falls back cleanly
    {
        net::Writer w;
        wire::creature_social::Prompt{17, 0, 3, 0x1111u, 1u, 0x2222u, 0}.write(w);
        net::Reader r(w.data.data(), w.data.size());
        r.u8();
        uint16_t nid = r.u16();
        wire::creature_social::Prompt decoded;
        assert(decoded.read_body(nid, r) && decoded.seq == 0 && r.left() == 0);
    }

    // Backward-compatible K_RESULT wire round-trip with trailing 1-byte new_rel (1..6) for seq == 0 AND seq != 0
    for (uint16_t seq : {uint16_t(0), uint16_t(99)}) {
        net::Writer w;
        wire::creature_social::Result{19, 2, true, 0xABCDu, 25.0f, seq}.write(w);
        w.u8(sanitize_result_relation(6));
        net::Reader r(w.data.data(), w.data.size());
        uint8_t kind = r.u8();
        uint16_t nid = r.u16();
        wire::creature_social::Result decoded;
        assert(kind == wire::creature_social::K_RESULT && decoded.read_body(nid, r));
        assert(decoded.id == 19 && decoded.player == 2 && decoded.ok && decoded.seq == seq);
        assert(r.left() == 1);
        uint8_t rel = sanitize_result_relation(r.u8());
        assert(r.ok() && r.left() == 0 && rel == 6);
    }

    assert(sanitize_result_relation(0) == 0);
    assert(sanitize_result_relation(1) == 1 && sanitize_result_relation(6) == 6);
    assert(sanitize_result_relation(7) == 0 && sanitize_result_relation(-3) == 0);
    assert(effective_win_relation(true, 6, 3) == 6);
    assert(effective_win_relation(true, 0, 3) == 3);
    assert(effective_win_relation(false, 6, 3) == 3);

    // Fail drain hold timer (~0.85 s) and interaction with MeterTask op == 5
    assert(std::fabs(kFailHoldS - 0.85) < 1e-6);
    assert(meter_fail_close_due(false, 10.0, 10.1));
    assert(meter_fail_close_due(true, -1.0, 10.1));
    assert(!meter_fail_close_due(true, 10.0, 10.50));
    assert(!meter_fail_close_due(true, 10.0, 10.84));
    assert(meter_fail_close_due(true, 0.0, kFailHoldS));
    assert(meter_fail_close_due(true, 10.0, 10.86));
    assert(meter_fail_close_due(true, 10.0, 11.50));
    assert(meter_fail_close_due(true, std::numeric_limits<double>::quiet_NaN(), 10.5));
    {
        std::vector<Task> q = {{0, 7}, {5, 7}}; // open 7 then fail drain 7 (still open until close op 3)
        assert(meter_effective_npc(-1, q) == 7);
        assert(meter_has_pending_open(q, 7));
        q.push_back({3, 7});
        assert(meter_effective_npc(-1, q) == -1);
    }

    // P0-08: ApplyEvent(0/3/5) unconditionally dereferences animal->GetHerd() (+0x1674) at +0x85;
    // require a live herd and exclude recruited pack members.
    assert(species_event_creature_ok(true, false));
    assert(!species_event_creature_ok(false, false));
    assert(!species_event_creature_ok(true, true));
    assert(!species_event_creature_ok(false, true));
    assert(apply_event_needs_herd(0));
    assert(apply_event_needs_herd(3));
    assert(apply_event_needs_herd(5));
    assert(!apply_event_needs_herd(1));
    assert(!apply_event_needs_herd(2));
    assert(!apply_event_needs_herd(4));
    assert(!apply_event_needs_herd(6));

    // P1-13: Extinction threshold sanitization from cSpeciesArchetype +0x400 and rec[3] kill reset on event == 3
    assert(sanitize_extinction_kills(0u) == 3u);
    assert(sanitize_extinction_kills(5u) == 5u);
    assert(sanitize_extinction_kills(64u) == 64u);
    assert(sanitize_extinction_kills(65u) == 3u);
    assert(sanitize_extinction_kills(0x12345678u) == 3u); // garbage hash-map memory rejected
    {
        uint32_t rel = 0u, imp = 0u, kills = 0u;
        apply_species_record_step(0, 3u, rel, imp, kills);
        assert(kills == 1u && rel == 1u);
        apply_species_record_step(5, 3u, rel, imp, kills);
        assert(kills == 2u && rel == 5u); // CC-37: EP1 0x00BA4C96..0x00BA4CCC baby kill always flips relation to Hostile (5)
        // Impressing resets kills (rec[3] = 0), matching EP1 0x00BA4480
        apply_species_record_step(3, 3u, rel, imp, kills);
        assert(kills == 0u && imp == 1u && rel == 3u);
        apply_species_record_step(3, 3u, rel, imp, kills);
        apply_species_record_step(3, 3u, rel, imp, kills);
        assert(kills == 0u && imp == 3u && rel == 6u);
        // Subsequent kills reach extinction at ext_need == 2
        rel = 0u; imp = 0u; kills = 0u;
        apply_species_record_step(0, 2u, rel, imp, kills);
        assert(rel == 1u && kills == 1u);
        apply_species_record_step(0, 2u, rel, imp, kills);
        assert(rel == 5u && kills == 2u);

        // VA-P1-22: Full archetype thresholds (+0x404/+0x408/+0x40C), Friendly (4), rec[1]++, and Rogue 1-impress
        auto th_std = sanitize_species_thresholds(3u, 1u, 2u, 3u);
        uint32_t fcnt = 0u;
        rel = 5u; imp = 0u; kills = 2u; // Siren-Songed hostile species
        apply_species_record_step_ex(3, th_std, rel, fcnt, imp, kills);
        assert(kills == 0u && imp == 1u && rel == 3u && fcnt == 0u);
        apply_species_record_step_ex(3, th_std, rel, fcnt, imp, kills);
        assert(imp == 2u && rel == 4u && fcnt == 1u); // entered Friendly (4) -> rec[1]++
        apply_species_record_step_ex(3, th_std, rel, fcnt, imp, kills);
        assert(imp == 3u && rel == 6u && fcnt == 1u); // entered Allied (6) -> rec[1] unchanged

        // Rogue species: +0x404=0, +0x408=0, +0x40C=1 -> Allied (6) on 1st impress
        auto th_rogue = sanitize_species_thresholds(1u, 0u, 0u, 1u);
        rel = 3u; fcnt = 0u; imp = 0u; kills = 0u;
        apply_species_record_step_ex(3, th_rogue, rel, fcnt, imp, kills);
        assert(imp == 1u && rel == 6u && fcnt == 0u);
    }

    // P1-14: Siren Song timer floor (>= 1.0 s) and 2.0x social score multiplier
    assert(std::fabs(clamp_siren_song_timer(0.2f) - 1.0f) < 1e-6f);
    assert(std::fabs(clamp_siren_song_timer(-0.5f) - 1.0f) < 1e-6f);
    assert(std::fabs(clamp_siren_song_timer(std::numeric_limits<float>::quiet_NaN()) - 1.0f) < 1e-6f);
    assert(std::fabs(clamp_siren_song_timer(8.5f) - 8.5f) < 1e-6f);
    assert(std::fabs(apply_siren_song_score(3.0f, false, 2.0f) - 3.0f) < 1e-6f);
    assert(std::fabs(apply_siren_song_score(3.0f, true, 2.0f) - 6.0f) < 1e-6f);
    assert(std::fabs(apply_siren_song_score(3.0f, true, 0.0f) - 6.0f) < 1e-6f); // invalid mult falls back to 2.0
    assert(std::fabs(apply_siren_song_score(3.0f, true, std::numeric_limits<float>::quiet_NaN()) - 6.0f) < 1e-6f);

    // P1-15 / VA-P1-25: CanHunt suppression using player bitmask for 3-4p simultaneous socials on species X
    const uint32_t m_g1 = 1u << 1;
    const uint32_t m_g12 = (1u << 1) | (1u << 2);
    assert(!should_suppress_can_hunt(false, true, true, true, m_g1, false, 0u));  // not Host
    assert(!should_suppress_can_hunt(true, false, true, true, m_g1, false, 0u));  // not Creature stage
    assert(!should_suppress_can_hunt(true, true, false, true, m_g1, false, 0u));  // wild predator (not player/pack)
    assert(should_suppress_can_hunt(true, true, true, true, m_g1, false, 0u));    // exact social target in Together
    assert(should_suppress_can_hunt(true, true, true, false, m_g1, false, 0u));   // sibling of social species in Together
    assert(!should_suppress_can_hunt(true, true, true, false, 0u, false, 0u));    // unrelated species in Together
    assert(should_suppress_can_hunt(true, true, true, true, m_g1, true, 0u));     // exact held Guest social NPC in Rivals
    assert(should_suppress_can_hunt(true, true, true, false, m_g1, true, 1u));    // Guest 1 packmate skips Guest 1 social species
    assert(!should_suppress_can_hunt(true, true, true, false, m_g1, true, 0u));   // Host packmate can still hunt other herds in Rivals
    // 3-4p simultaneous socials by Guest 1 and Guest 2 on the same species: both masks match independently
    assert(should_suppress_can_hunt(true, true, true, false, m_g12, true, 1u));
    assert(should_suppress_can_hunt(true, true, true, false, m_g12, true, 2u));
    assert(!should_suppress_can_hunt(true, true, true, false, m_g12, true, 3u));
    assert(!should_suppress_can_hunt(true, true, true, false, m_g12, true, 0u));

    // Pass 3 (CC-19): unmask pack bit 0x100 across o_CanHunt ONLY for Guest packmates (1..7) on Host in Rivals
    assert(should_unmask_pack_for_can_hunt(true, true, true, 1u, true));
    assert(should_unmask_pack_for_can_hunt(true, true, true, 7u, true));
    assert(!should_unmask_pack_for_can_hunt(true, true, true, 0u, true));   // Host's own packmate MUST keep 0x100
    assert(!should_unmask_pack_for_can_hunt(true, true, true, 255u, true)); // wild NPC
    assert(!should_unmask_pack_for_can_hunt(true, false, true, 1u, true));  // Together mode untouched
    assert(!should_unmask_pack_for_can_hunt(false, true, true, 1u, true));  // Guest untouched
    assert(!should_unmask_pack_for_can_hunt(true, true, true, 1u, false));  // no 0x100 bit

    // Pass 3 (CC-37): mNumKillsForAngry (+0x3FC) transition and baby-kill hostile flip in fallback record step
    {
        auto th = sanitize_species_thresholds(3u, 1u, 2u, 3u, 2u);
        assert(th.ext_kills == 3u && th.angry_kills == 2u);
        uint32_t rel = 3u, fcnt = 0u, imp = 0u, kills = 0u;
        apply_species_record_step_ex(0, th, rel, fcnt, imp, kills); // 1st kill < angry(2): stays neutral (3)
        assert(kills == 1u && rel == 3u);
        apply_species_record_step_ex(0, th, rel, fcnt, imp, kills); // 2nd kill >= angry(2), fcnt<=1 -> scared (1)
        assert(kills == 2u && rel == 1u);
        apply_species_record_step_ex(0, th, rel, fcnt, imp, kills); // 3rd kill >= ext(3) -> hostile/extinct (5)
        assert(kills == 3u && rel == 5u);

        // When friendly_cnt > 1, crossing angry_kills flips straight to Hostile (5)
        rel = 6u; fcnt = 2u; imp = 3u; kills = 0u;
        auto th1 = sanitize_species_thresholds(3u, 1u, 2u, 3u, 1u);
        apply_species_record_step_ex(0, th1, rel, fcnt, imp, kills);
        assert(kills == 1u && rel == 5u);

        // Event 5 (baby kill) always flips straight to Hostile (5)
        rel = 3u; fcnt = 0u; imp = 0u; kills = 0u;
        apply_species_record_step_ex(5, th, rel, fcnt, imp, kills);
        assert(kills == 1u && rel == 5u);
    }
}

static void test_bug2142_deferred_migrate_slot_reuse()
{
    using namespace nest;
    const net::Vec3 target{200.f, 10.f, 10.f};
    g_migrate.reset_session(g_pending_migrate);

    // 1) Replace guest A (slot 1) with guest B (slot 1) BEFORE the nest streams in.
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1, 10);
    lifecycle::pump_game();
    const MigrateSlotToken tok_a = g_migrate.slots.bind_or_current(1);
    assert(tok_a.gen != 0 && tok_a.join_serial == 10);
    const DeferredMigrateTask t_init = g_migrate.enqueue(1, tok_a, target, 25.f, 10.0, false, 1);
    assert(t_init.id != 0);
    assert(g_migrate.take_valid(t_init, true, 1, g_pending_migrate));
    // Nest not yet streamed -> stash pending migration owned by A's incarnation.
    g_pending_migrate = {true, 1, target, 25.f, 10.0, 10.5, 0.0, tok_a};
    assert(player_life::held(1).find("nest.migration 1") != std::string::npos);

    // A leaves before streaming completes; waiting migration is cancelled immediately.
    player_life::forget_all(1);
    lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1, 10);
    lifecycle::pump_game();
    assert(!g_pending_migrate.active);
    assert(player_life::held(1).empty());

    // B joins slot 1 and the nest loads at t = 20 -> no pending migration remains for B.
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1, 11);
    lifecycle::pump_game();
    assert(!g_pending_migrate.active);
    assert(g_migrate.step_pending(g_pending_migrate, 20.0, true, false, true) == PendingTickAction::None);

    // 2) Replace guest A (slot 1) with guest B (slot 1) AFTER scheduling a detached callback.
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1, 20);
    lifecycle::pump_game();
    const MigrateSlotToken tok_a2 = g_migrate.slots.bind_or_current(1);
    const DeferredMigrateTask t_detached = g_migrate.enqueue(1, tok_a2, target, 25.f, 20.0, false, 1);
    assert(t_detached.id != 0);
    assert(player_life::held(1).find("nest.migration 1") != std::string::npos);
    // Before the detached callback executes, A leaves and B takes slot 1.
    lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1, 20);
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1, 21);
    lifecycle::pump_game();
    assert(!g_migrate.take_valid(t_detached, true, 1, g_pending_migrate));
    assert(player_life::held(1).empty());

    // Also test a detached retry callback (from_pending = true) invalidated by slot reuse.
    const MigrateSlotToken tok_b2 = g_migrate.slots.bind_or_current(1);
    g_pending_migrate = {true, 1, target, 25.f, 25.0, 25.5, 0.0, tok_b2};
    assert(g_migrate.step_pending(g_pending_migrate, 26.0, true, false, true) == PendingTickAction::Retry);
    const DeferredMigrateTask t_retry = g_migrate.enqueue(1, g_pending_migrate.owner, target, 25.f, 26.0, true, 1);
    assert(t_retry.id != 0 && g_migrate.has_pending_retry());
    // Join-only replacement (even without leave) changes slot incarnation and cancels queued work.
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1, 22);
    lifecycle::pump_game();
    assert(!g_pending_migrate.active);
    assert(!g_migrate.take_valid(t_retry, true, 1, g_pending_migrate));

    // 3) Replace guest during 2-second sender-position retry (sender_until > 0).
    const MigrateSlotToken tok_c = g_migrate.slots.bind_or_current(1);
    assert(g_pending_migrate.check_sender(false, 1, target, 25.f, 30.0, true, 250.f, tok_c) == SenderCheck::Retry);
    assert(g_pending_migrate.active && g_pending_migrate.sender_until == 32.0 && g_pending_migrate.owner == tok_c);
    lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1, 22);
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1, 23);
    lifecycle::pump_game();
    assert(!g_pending_migrate.active);

    // 4) Adjacent control: another player's waiting migration and detached callback survive slot 1 departure.
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 2, 40);
    lifecycle::pump_game();
    const MigrateSlotToken tok_p2 = g_migrate.slots.bind_or_current(2);
    g_pending_migrate = {true, 2, target, 25.f, 40.0, 40.5, 0.0, tok_p2};
    const DeferredMigrateTask t_p2 = g_migrate.enqueue(2, tok_p2, target, 25.f, 40.5, true, 1);
    assert(t_p2.id != 0);
    player_life::forget_all(1);
    lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1, 23);
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 1, 24);
    lifecycle::pump_game();
    assert(g_pending_migrate.active && g_pending_migrate.from == 2 && g_pending_migrate.owner == tok_p2);
    assert(g_migrate.take_valid(t_p2, true, 1, g_pending_migrate));
    g_pending_migrate = {};

    // 5) Adjacent control: same guest succeeds within 60 s, and original 60 s streaming timeout still expires.
    g_pending_migrate = {true, 2, target, 25.f, 10.0, 10.5, 0.0, tok_p2};
    assert(g_migrate.step_pending(g_pending_migrate, 70.0, true, false, true) == PendingTickAction::Retry);
    assert(g_pending_migrate.active);
    assert(g_migrate.step_pending(g_pending_migrate, 70.01, true, false, true) == PendingTickAction::Dropped);
    assert(!g_pending_migrate.active);

    // 6) Adjacent control: host-originated relay (from == 0) survives guest departure.
    const MigrateSlotToken tok_host = g_migrate.slots.bind_or_current(0);
    const DeferredMigrateTask t_host = g_migrate.enqueue(0, tok_host, target, 25.f, 80.0, false, 1);
    assert(t_host.id != 0);
    lifecycle::fire_player(true, lifecycle::kPlayerLeave, 1, 24);
    lifecycle::pump_game();
    assert(g_migrate.take_valid(t_host, true, 1, g_pending_migrate));

    // 7) World change clears pending/queued work while retaining connected slot incarnation;
    // session end clears incarnations monotonically so stale tasks never match after reconnect.
    const DeferredMigrateTask t_w = g_migrate.enqueue(2, tok_p2, target, 25.f, 85.0, false, 1);
    g_pending_migrate = {true, 2, target, 25.f, 85.0, 85.5, 0.0, tok_p2};
    g_migrate.reset_world(g_pending_migrate);
    assert(!g_pending_migrate.active && !g_migrate.take_valid(t_w, true, 1, g_pending_migrate));
    assert(g_migrate.slots.matches(2, tok_p2));
    const DeferredMigrateTask t_s = g_migrate.enqueue(2, tok_p2, target, 25.f, 90.0, false, 2);
    g_migrate.reset_session(g_pending_migrate);
    lifecycle::fire_player(true, lifecycle::kPlayerJoin, 2, 40); // same join_serial in a fresh session
    lifecycle::pump_game();
    assert(!g_migrate.take_valid(t_s, true, 2, g_pending_migrate));
    g_migrate.reset_session(g_pending_migrate);
}

static void test_bug2185_pending_solo_slot_reuse()
{
    using namespace social_logic;
    SlotTable slots;
    SoloPendingQueue q;
    const SoloEvent imp_a{{0x123u, 0x456u, 0x789u}, 3, 1};
    const SoloEvent imp_p2{{0xABCu, 0x456u, 0x789u}, 3, 2};

    // 1) Reuse slot 1 BEFORE drain: A's queued solo event must be retired on leave and reported in held before leave.
    const SlotToken tok_a = slots.on_join(1, 100);
    const SlotToken tok_p2 = slots.on_join(2, 101);
    assert(q.push(1, 7, tok_a, imp_a));
    assert(q.push(2, 7, tok_p2, imp_p2));
    assert(q.held_for(1) == 1u);
    assert(q.held_for(2) == 1u);

    // Player 1 leaves; player 2's queued event must survive while player 1's is retired.
    assert(q.forget_player(1) == 1u);
    slots.on_leave(1);
    assert(q.held_for(1) == 0u);
    assert(q.held_for(2) == 1u);
    // Replacement B joins slot 1 before drain.
    const SlotToken tok_b = slots.on_join(1, 102);
    (void)tok_b;
    auto batch1 = q.detach();
    size_t applied_1 = 0, applied_2 = 0;
    for (const auto& p : batch1) {
        if (!q.entry_valid(p, 7, slots, false))
            continue;
        if (p.from == 1)
            applied_1 += p.e.count;
        else if (p.from == 2)
            applied_2 += p.e.count;
    }
    assert(applied_1 == 0u && applied_2 == 2u);

    // 2) Reuse slot 1 AFTER detachment (batch already moved out before leave/join): neither empty slot nor B gets credited.
    const SlotToken tok_b2 = slots.bind_or_current(1);
    assert(q.push(1, 7, tok_b2, imp_a));
    assert(q.push(2, 7, tok_p2, imp_p2));
    auto detached = q.detach();
    // Slot 1 becomes empty -> peer_elsewhere(1) is false for an empty slot (host_world.h:187-190),
    // yet entry_valid must still reject detached entry for slot 1 while keeping slot 2.
    slots.on_leave(1);
    assert(!q.entry_valid(detached[0], 7, slots, false));
    assert(q.entry_valid(detached[1], 7, slots, false));
    // Replacement C takes slot 1 in the same world -> still rejected!
    slots.on_join(1, 103);
    assert(!q.entry_valid(detached[0], 7, slots, false));
    assert(q.entry_valid(detached[1], 7, slots, false));

    // 3) World teardown clears queued entries and invalidates detached batches while keeping active slots.
    const SlotToken tok_c = slots.bind_or_current(1);
    assert(q.push(1, 7, tok_c, imp_a));
    auto detached_w = q.detach();
    q.reset(); // world change
    assert(!q.entry_valid(detached_w[0], 7, slots, false));
    assert(!q.entry_valid(detached_w[0], 8, slots, false));
    assert(slots.matches(1, tok_c));
    assert(q.push(1, 8, tok_c, imp_a));
    assert(q.held_for(1) == 1u);

    // 4) Session teardown clears queued entries, bumps defer_gen, and invalidates active slot incarnations.
    auto detached_s = q.detach();
    q.reset();
    slots.clear_active();
    slots.on_join(1, 103); // same join_serial in a new session must not match old token
    assert(!q.entry_valid(detached_s[0], 8, slots, false));
    assert(q.held_for(1) == 0u);
}

static void test_bug2188_owed_goal_reporter_exemption()
{
    using namespace social_logic;

    // Helper simulating host_goal_pay deduplication + delayed OwedGoal payout.
    auto run_payout = [](const OwedGoalReporter& rep, const std::vector<uint8_t>& guests, const SlotTable& slots,
                         const std::map<uint8_t, std::string>& keys, const std::map<uint8_t, bool>& live,
                         const std::map<uint8_t, bool>& elsewhere, std::map<std::pair<uint64_t, int>, bool>& paid,
                         uint64_t sp_key, int outcome, int dna, std::map<uint8_t, int>& credited) {
        const bool rep_slot_elsewhere = elsewhere.count(rep.slot) ? elsewhere.at(rep.slot) : false;
        if (rep.same_occupant_elsewhere(slots, rep_slot_elsewhere))
            return false;
        auto gid = std::make_pair(sp_key, outcome);
        if (paid.count(gid))
            return false;
        paid[gid] = true;
        auto key_of = [&](uint8_t id) -> std::string {
            auto it = keys.find(id);
            return it != keys.end() ? it->second : std::string{};
        };
        auto is_else = [&](uint8_t id) -> bool {
            auto it = elsewhere.find(id);
            return it != elsewhere.end() && it->second;
        };
        auto has_live = [&](uint8_t id) -> bool {
            auto it = live.find(id);
            return it != live.end() && it->second;
        };
        const uint8_t exempt = rep.resolve_exempt_slot(guests, slots, key_of, is_else);
        for (uint8_t id : select_own_progress_goal_recipients(guests, exempt, has_live, is_else))
            credited[id] += dna;
        return true;
    };

    // 1) Replacement guest B takes slot 1 unreported: NO exemption for B, valid teammate 2 gets 25 once, peer 3 gets 0.
    {
        SlotTable slots;
        const SlotToken tok_a = slots.on_join(1, 10);
        slots.on_join(2, 11);
        slots.on_join(3, 12);
        OwedGoalReporter rep{1, tok_a, "tok:A"};

        // A leaves, replacement B joins slot 1 (unreported).
        slots.on_leave(1);
        slots.on_join(1, 13);
        std::map<uint8_t, std::string> keys{{1, "tok:B"}, {2, "tok:P2"}, {3, "tok:P3"}};
        std::map<uint8_t, bool> live{{1, false}, {2, true}, {3, false}};
        std::map<uint8_t, bool> elsewhere{};
        std::map<std::pair<uint64_t, int>, bool> paid;
        std::map<uint8_t, int> credited;
        assert(run_payout(rep, {1, 2, 3}, slots, keys, live, elsewhere, paid, 0x123u, 6, 25, credited));
        assert(credited[1] == 0 && credited[2] == 25 && credited[3] == 0);

        // Repeating the same goal pays no additional DNA.
        assert(!run_payout(rep, {1, 2, 3}, slots, keys, live, elsewhere, paid, 0x123u, 6, 25, credited));
        assert(credited[1] == 0 && credited[2] == 25 && credited[3] == 0);
    }

    // 2) Replacement guest B with empty keys (legacy/no-key): still NO exemption for B.
    {
        SlotTable slots;
        const SlotToken tok_a = slots.on_join(1, 20);
        slots.on_join(2, 21);
        OwedGoalReporter rep{1, tok_a, ""};
        slots.on_leave(1);
        slots.on_join(1, 22);
        std::map<uint8_t, std::string> keys;
        std::map<uint8_t, bool> live{{1, false}, {2, true}};
        std::map<uint8_t, bool> elsewhere;
        std::map<std::pair<uint64_t, int>, bool> paid;
        std::map<uint8_t, int> credited;
        assert(run_payout(rep, {1, 2}, slots, keys, live, elsewhere, paid, 0x222u, 6, 25, credited));
        assert(credited[1] == 0 && credited[2] == 25);
    }

    // 3) Replacement guest B in slot 1 is elsewhere: must NOT block valid team credit for live teammate 2.
    {
        SlotTable slots;
        const SlotToken tok_a = slots.on_join(1, 30);
        slots.on_join(2, 31);
        OwedGoalReporter rep{1, tok_a, "tok:A"};
        slots.on_leave(1);
        slots.on_join(1, 32);
        std::map<uint8_t, std::string> keys{{1, "tok:B"}, {2, "tok:P2"}};
        std::map<uint8_t, bool> live{{1, false}, {2, true}};
        std::map<uint8_t, bool> elsewhere{{1, true}, {2, false}};
        std::map<std::pair<uint64_t, int>, bool> paid;
        std::map<uint8_t, int> credited;
        assert(run_payout(rep, {1, 2}, slots, keys, live, elsewhere, paid, 0x333u, 6, 25, credited));
        assert(credited[1] == 0 && credited[2] == 25);
    }

    // 4) Genuine rejoin of reporter A in slot 1 (unreported after rejoin): A receives 25 once, teammate 2 gets 25 once.
    {
        SlotTable slots;
        const SlotToken tok_a = slots.on_join(1, 40);
        slots.on_join(2, 41);
        slots.on_join(3, 42);
        OwedGoalReporter rep{1, tok_a, "tok:A"};
        slots.on_leave(1);
        slots.on_join(1, 43); // A reconnects in slot 1
        std::map<uint8_t, std::string> keys{{1, "tok:A"}, {2, "tok:P2"}, {3, "tok:P3"}};
        std::map<uint8_t, bool> live{{1, false}, {2, true}, {3, false}};
        std::map<uint8_t, bool> elsewhere;
        std::map<std::pair<uint64_t, int>, bool> paid;
        std::map<uint8_t, int> credited;
        assert(run_payout(rep, {1, 2, 3}, slots, keys, live, elsewhere, paid, 0x444u, 6, 25, credited));
        assert(credited[1] == 25 && credited[2] == 25 && credited[3] == 0);
        assert(!run_payout(rep, {1, 2, 3}, slots, keys, live, elsewhere, paid, 0x444u, 6, 25, credited));
        assert(credited[1] == 25 && credited[2] == 25 && credited[3] == 0);
    }

    // 5) Genuine rejoin of reporter A into slot 3 while replacement B occupies slot 1: only A and teammate 2 get 25.
    {
        SlotTable slots;
        const SlotToken tok_a = slots.on_join(1, 50);
        slots.on_join(2, 51);
        OwedGoalReporter rep{1, tok_a, "tok:A"};
        slots.on_leave(1);
        slots.on_join(1, 52); // B takes slot 1
        slots.on_join(3, 53); // A rejoins in slot 3
        std::map<uint8_t, std::string> keys{{1, "tok:B"}, {2, "tok:P2"}, {3, "tok:A"}};
        std::map<uint8_t, bool> live{{1, false}, {2, true}, {3, false}};
        std::map<uint8_t, bool> elsewhere;
        std::map<std::pair<uint64_t, int>, bool> paid;
        std::map<uint8_t, int> credited;
        assert(run_payout(rep, {1, 2, 3}, slots, keys, live, elsewhere, paid, 0x555u, 6, 25, credited));
        assert(credited[1] == 0 && credited[2] == 25 && credited[3] == 25);
    }

    // 6) Reporter A stays connected (unreported) vs moves elsewhere (BUG-0420 preserved) vs stays disconnected.
    {
        SlotTable slots;
        const SlotToken tok_a = slots.on_join(1, 60);
        slots.on_join(2, 61);
        OwedGoalReporter rep{1, tok_a, "tok:A"};
        std::map<uint8_t, std::string> keys{{1, "tok:A"}, {2, "tok:P2"}};
        std::map<uint8_t, bool> live{{1, false}, {2, true}};
        std::map<uint8_t, bool> elsewhere_a{{1, true}, {2, false}};
        std::map<std::pair<uint64_t, int>, bool> paid;
        std::map<uint8_t, int> credited;
        // Same continuous reporter moved elsewhere -> skipped.
        assert(!run_payout(rep, {1, 2}, slots, keys, live, elsewhere_a, paid, 0x666u, 6, 25, credited));
        assert(credited[1] == 0 && credited[2] == 0);
        // Same continuous reporter in host world -> both A and live teammate 2 receive 25 once.
        std::map<uint8_t, bool> elsewhere_none;
        assert(run_payout(rep, {1, 2}, slots, keys, live, elsewhere_none, paid, 0x666u, 6, 25, credited));
        assert(credited[1] == 25 && credited[2] == 25);
        // Reporter disconnected completely -> live teammate 2 still receives team reward for a different goal.
        slots.on_leave(1);
        assert(run_payout(rep, {2}, slots, keys, live, elsewhere_none, paid, 0x777u, 5, 25, credited));
        assert(credited[1] == 25 && credited[2] == 50);
    }
}

static void test_bug2196_delayed_solo_handoff()
{
    using namespace social_logic;
    constexpr uint8_t kSoloKind = 6;
    const uint32_t sp[3] = {0x123u, 0x456u, 0x789u};

    // Helper: run a full Host <-> Guest delayed editor return at `delay` seconds after host returns.
    auto run_editor_return = [&](double delay) {
        SlotTable slots;
        HostSoloWindows host_win;
        GuestSoloHandoff guest;
        std::set<std::tuple<uint8_t, uint32_t, uint8_t>> dedup;
        slots.on_join(1, 10);

        // Host enters editor at t=50; guest kills 1 adult (event 0) and impresses 1 creature (event 3) while host away.
        host_win.step_host(true, 50.0, {1}, slots, [](uint8_t) { return true; });
        assert(guest.add(sp, 0) && guest.add(sp, 3));

        // Guest enters Creature Editor before host returns at t=60 (peer_here(1) == false while editing).
        assert(host_win.step_host(false, 60.0, {1}, slots, [](uint8_t) { return false; }));
        dedup.clear();

        // Guest stays editing until t = 60 + delay.
        const double ret = 60.0 + delay;
        host_win.step_host(false, ret - 0.5, {1}, slots, [](uint8_t) { return false; });
        std::vector<SoloEvent> tx;
        uint32_t bid = 0;
        assert(!guest.poll_send(false, false, true, ret - 0.5, 59.0, tx, bid));
        assert(guest.has_pending());

        // Guest exits editor at `ret`: submits batch while retaining it until host ACK.
        assert(guest.poll_send(true, false, true, ret, 59.0, tx, bid));
        assert(tx.size() == 2 && bid != 0);
        assert(guest.has_pending()); // Retained until confirmed accepted!
        assert(guest.hold_table(true, false, ret, 59.0));

        // Encode -> decode K_SOLO wire payload.
        net::Writer w;
        write_solo_batch(w, kSoloKind, tx, bid);
        net::Reader r(w.data.data(), w.data.size());
        assert(r.u8() == kSoloKind && r.u16() == 0);
        std::vector<SoloEvent> rx;
        uint32_t rx_bid = 0;
        assert(read_solo_batch_body(r, rx, rx_bid) && rx.size() == 2 && rx_bid == bid);

        // Host evaluates and accepts batch, queuing both hunt (0) and social (3) events once.
        const auto dec = host_win.evaluate_batch(1, ret, rx_bid, true, true, false, true, slots);
        assert(dec == SoloBatchDecision::Accept);
        int kills = 0, imps = 0;
        for (const auto& e : rx) {
            assert(entry_ok(e));
            assert(dedup.insert({1, e.key[0], e.event}).second);
            if (e.event == 0)
                kills += e.count;
            else if (e.event == 3)
                imps += e.count;
        }
        host_win.mark_accepted(1, rx_bid);
        assert(kills == 1 && imps == 1);

        // Host sends K_SOLO ACK Accepted; guest confirms and discards inflight batch.
        net::Writer aw;
        write_solo_ack(aw, kSoloKind, rx_bid, SoloAckStatus::Accepted);
        net::Reader ar(aw.data.data(), aw.data.size());
        assert(ar.u8() == kSoloKind);
        uint16_t ack_id = ar.u16();
        uint32_t ack_bid = 0;
        SoloAckStatus ack_st{};
        assert(read_solo_ack_body(ack_id, ar, ack_bid, ack_st));
        assert(ack_bid == bid && ack_st == SoloAckStatus::Accepted);
        assert(guest.on_ack(ack_bid, ack_st, ret + 0.05));
        assert(!guest.has_pending());
        // Guest holds old pre-replay table until fresh MSG_SPECIES arrives after acceptance.
        assert(guest.hold_table(true, false, ret + 0.1, 59.0));
        assert(!guest.hold_table(true, false, ret + 0.3, ret + 0.25));

        // Replaying the exact same batch_id returns DuplicateAck with zero double-credit.
        assert(host_win.evaluate_batch(1, ret + 0.2, rx_bid, true, true, false, true, slots) ==
               SoloBatchDecision::DuplicateAck);
        // Replaying a different batch_id in the same away period is rejected.
        assert(host_win.evaluate_batch(1, ret + 0.2, rx_bid + 1, true, true, false, true, slots) ==
               SoloBatchDecision::Reject);
    };

    // 1) Delayed editor return at 25.0 s, 25.01 s, and 60.0 s all succeed once on both cards.
    run_editor_return(25.0);
    run_editor_return(25.01);
    run_editor_return(60.0);

    // 2) Host transiently not ready when K_SOLO arrives -> RetryLater -> guest retains and retries cleanly.
    {
        SlotTable slots;
        HostSoloWindows host_win;
        GuestSoloHandoff guest;
        slots.on_join(1, 20);
        host_win.step_host(true, 10.0, {1}, slots, [](uint8_t) { return true; });
        assert(guest.add(sp, 0));
        std::vector<SoloEvent> tx;
        uint32_t bid = 0;
        assert(guest.poll_send(true, false, true, 20.0, 10.0, tx, bid));
        assert(host_win.evaluate_batch(1, 20.0, bid, false, true, false, true, slots) ==
               SoloBatchDecision::RetryLater);
        assert(guest.on_ack(bid, SoloAckStatus::RetryLater, 20.05));
        assert(guest.has_pending());
        assert(!guest.poll_send(true, false, true, 20.5, 10.0, tx, bid)); // respects 1 s retry backoff
        host_win.step_host(false, 21.0, {1}, slots, [](uint8_t) { return true; });
        assert(guest.poll_send(true, false, true, 21.1, 10.0, tx, bid));
        assert(host_win.evaluate_batch(1, 21.1, bid, true, true, false, true, slots) == SoloBatchDecision::Accept);
        host_win.mark_accepted(1, bid);
        assert(guest.on_ack(bid, SoloAckStatus::Accepted, 21.15));
        assert(!guest.has_pending());
    }

    // 3) Bounds still hold: active in Creature stage > 25 s expires, and total editing wait > 600 s expires.
    {
        SlotTable slots;
        HostSoloWindows host_win;
        slots.on_join(1, 30);
        slots.on_join(2, 31);
        host_win.step_host(true, 50.0, {1, 2}, slots, [](uint8_t) { return true; });
        host_win.step_host(false, 60.0, {1, 2}, slots, [](uint8_t id) { return id == 1; }); // 1 here, 2 editing
        host_win.step_host(false, 85.0, {1, 2}, slots, [](uint8_t id) { return id == 1; });
        assert(host_win.evaluate_batch(1, 85.0, 1, true, true, false, true, slots) == SoloBatchDecision::Accept);
        assert(host_win.evaluate_batch(1, 85.01, 1, true, true, false, true, slots) == SoloBatchDecision::Reject);
        // Guest 2 (still editing) is still accepted at 600 s, rejected at 600.01 s.
        assert(host_win.evaluate_batch(2, 660.0, 1, true, true, false, false, slots) == SoloBatchDecision::Accept);
        assert(host_win.evaluate_batch(2, 660.01, 1, true, true, false, false, slots) == SoloBatchDecision::Reject);
    }

    // 4) World change clears both guest retained batch and host windows; slot reuse grants no window to replacement.
    {
        SlotTable slots;
        HostSoloWindows host_win;
        GuestSoloHandoff guest;
        slots.on_join(1, 40);
        host_win.step_host(true, 10.0, {1}, slots, [](uint8_t) { return true; });
        assert(guest.add(sp, 3));
        host_win.step_host(false, 20.0, {1}, slots, [](uint8_t) { return false; });
        std::vector<SoloEvent> tx;
        uint32_t bid = 0;
        assert(guest.poll_send(true, false, true, 50.0, 10.0, tx, bid));
        // World change on guest drops inflight batch.
        guest.reset_world();
        assert(!guest.has_pending());
        // World change on host drops windows.
        host_win.reset();
        assert(host_win.evaluate_batch(1, 50.0, bid, true, true, false, true, slots) == SoloBatchDecision::Reject);
        // Slot replacement after host return gets no window.
        host_win.step_host(true, 60.0, {1}, slots, [](uint8_t) { return true; });
        host_win.step_host(false, 70.0, {1}, slots, [](uint8_t) { return false; });
        host_win.forget_player(1);
        slots.on_leave(1);
        slots.on_join(1, 41);
        assert(host_win.evaluate_batch(1, 75.0, 1, true, true, false, true, slots) == SoloBatchDecision::Reject);
    }

    // 5) Legacy peers in both directions:
    // 5a) Legacy 0.8.15 guest (no trailer, batch_id=0) -> new host at 60 s editing return succeeds cleanly.
    {
        SlotTable slots;
        HostSoloWindows host_win;
        slots.on_join(1, 50);
        host_win.step_host(true, 50.0, {1}, slots, [](uint8_t) { return true; });
        host_win.step_host(false, 60.0, {1}, slots, [](uint8_t) { return false; });
        net::Writer w;
        write_solo_batch(w, kSoloKind, {{{sp[0], sp[1], sp[2]}, 0, 1}}, 0); // legacy format (no trailer)
        net::Reader r(w.data.data(), w.data.size());
        assert(r.u8() == kSoloKind && r.u16() == 0);
        std::vector<SoloEvent> rx;
        uint32_t rx_bid = 99;
        assert(read_solo_batch_body(r, rx, rx_bid) && rx.size() == 1 && rx_bid == 0);
        assert(host_win.evaluate_batch(1, 120.0, rx_bid, true, true, false, true, slots) == SoloBatchDecision::Accept);
        host_win.mark_accepted(1, rx_bid);
        assert(host_win.evaluate_batch(1, 120.1, rx_bid, true, true, false, true, slots) == SoloBatchDecision::Reject);
    }
    // 5b) New guest (with trailer) -> legacy 0.8.15 host (ignores trailer, sends no ACK): legacy parser reads
    // exact entries and guest releases retained batch after fallback window without spamming retries.
    {
        GuestSoloHandoff guest;
        assert(guest.add(sp, 0) && guest.add(sp, 3));
        std::vector<SoloEvent> tx;
        uint32_t bid = 0;
        assert(guest.poll_send(true, false, true, 70.0, 60.0, tx, bid));
        assert(bid != 0 && guest.has_pending());
        // Simulate legacy 0.8.15 host parser stopping after n entries.
        net::Writer w;
        write_solo_batch(w, kSoloKind, tx, bid);
        net::Reader lr(w.data.data(), w.data.size());
        assert(lr.u8() == kSoloKind && lr.u16() == 0);
        uint8_t ln = lr.u8();
        assert(ln == 2);
        for (uint8_t i = 0; i < ln; ++i) {
            (void)lr.u8();
            (void)lr.u32();
            (void)lr.u32();
            (void)lr.u32();
            (void)lr.u16();
        }
        assert(lr.ok() && lr.left() == 6); // trailing magic + batch_id safely ignored by legacy host
        // Without ACK, guest does not spam retries and clears cleanly after kSoloLegacyAckFallbackS (3 s).
        assert(!guest.poll_send(true, false, true, 71.0, 60.0, tx, bid));
        assert(guest.has_pending());
        assert(!guest.poll_send(true, false, true, 73.0, 60.0, tx, bid));
        assert(!guest.has_pending());
        // Pre-1.3 host drops staged events immediately.
        assert(guest.add(sp, 0));
        bool dropped_old = false;
        assert(!guest.poll_send(true, false, false, 75.0, 60.0, tx, bid, &dropped_old));
        assert(dropped_old && !guest.has_pending());
    }
}

static void test_bug2202_species_snapshot_limit()
{
    using namespace social_logic;
    auto id_map = [](uint32_t inst, uint32_t, uint32_t) { return inst; };

    auto make_native = [](size_t count) {
        std::vector<SpeciesRow> rows;
        rows.reserve(count);
        // Little-endian memcmp compares low byte of key[0] first; keep low byte in 0x10..0xEF so we can place
        // a synthetic home key strictly before all native rows (low byte 0x01) or strictly after all (low byte 0xFF).
        for (size_t i = 0; i < count; ++i) {
            const uint32_t inst = (static_cast<uint32_t>(i + 1) << 8) | 0x20u;
            rows.push_back({{inst, 1u, 2u}, 3, 0, 0, 0});
        }
        return rows;
    };

    const uint32_t home_first[3] = {0x00000001u, 1u, 2u}; // sorts strictly before every native row
    const uint32_t home_last[3] = {0xFFFFFFFFu, 1u, 2u};  // sorts strictly after every native row

    // 1) 511 and 512 native rows plus missing home sorted FIRST and LAST on capable reader (513 limit).
    for (size_t n_native : {size_t(511), size_t(512)}) {
        for (const uint32_t* hk : {home_first, home_last}) {
            auto native = make_native(n_native);
            bool added = false;
            auto snap = build_species_snapshot(native, true, hk, &added);
            assert(added);
            assert(snap.size() == n_native + 1);
            assert(snap.size() <= kSpeciesSnapshotMax);
            if (hk == home_first)
                assert(snap.front().key[0] == hk[0] && snap.front().relation == 6);
            else
                assert(snap.back().key[0] == hk[0] && snap.back().relation == 6);

            net::Writer w;
            assert(write_species_table(w, snap, kSpeciesSnapshotMax));
            net::Reader r(w.data.data(), w.data.size());
            std::vector<SpeciesRow> decoded;
            assert(decode_species_table(r, decoded, id_map, kSpeciesSnapshotMax));
            assert(r.left() == 0); // full payload consumed
            assert(decoded == snap);
            const bool home_allied = std::any_of(decoded.begin(), decoded.end(), [&](const SpeciesRow& row) {
                return row.key[0] == hk[0] && row.relation == 6;
            });
            assert(home_allied);

            // Legacy 512-row reader: 512 rows succeed cleanly; 513 rows MUST be rejected (no silent partial table).
            net::Reader r_leg(w.data.data(), w.data.size());
            std::vector<SpeciesRow> leg_out;
            const bool leg_ok = decode_species_table(r_leg, leg_out, id_map, kSpeciesLegacyMax);
            if (n_native == 511) {
                assert(leg_ok && r_leg.left() == 0 && leg_out == snap);
            } else {
                assert(!leg_ok && leg_out.empty());
            }
        }
    }

    // 2) Host-side peer capability tracking prevents sending a 513-row table to a legacy 512-limit reader.
    {
        SpeciesPeerCaps caps;
        assert(caps.limit_for(1) == kSpeciesLegacyMax);
        assert(caps.can_send(1, 512));
        assert(!caps.can_send(1, 513)); // no silent partial legacy table!

        net::Writer cw;
        write_species_cap(cw, static_cast<uint16_t>(kSpeciesSnapshotMax));
        net::Reader cr(cw.data.data(), cw.data.size());
        assert(cr.u8() == kSocialKindCaps);
        const uint16_t cid = cr.u16();
        uint16_t advertised = 0;
        assert(read_species_cap_body(cid, cr, advertised) && advertised == kSpeciesSnapshotMax && cr.left() == 0);
        assert(caps.note_cap(1, advertised));
        assert(caps.limit_for(1) == kSpeciesSnapshotMax);
        assert(caps.can_send(1, 513));

        // Slot departure clears capability back to legacy default for next occupant.
        caps.forget(1);
        assert(caps.limit_for(1) == kSpeciesLegacyMax);
        assert(!caps.can_send(1, 513));
    }

    // 3) 512 native rows where home is ALREADY present updates relation=6 in place (stays 512 rows, works everywhere).
    {
        auto native = make_native(512);
        const uint32_t existing_home[3] = {native[250].key[0], native[250].key[1], native[250].key[2]};
        bool added = false;
        auto snap = build_species_snapshot(native, true, existing_home, &added);
        assert(added && snap.size() == 512);
        net::Writer w;
        assert(write_species_table(w, snap, kSpeciesLegacyMax));
        net::Reader r(w.data.data(), w.data.size());
        std::vector<SpeciesRow> decoded;
        assert(decode_species_table(r, decoded, id_map, kSpeciesLegacyMax));
        assert(r.left() == 0 && decoded.size() == 512);
    }

    // 4) Oversized (514), truncated, and trailing-garbage payloads are rejected without publishing partial data.
    {
        net::Writer w_over;
        w_over.u16(514);
        for (int i = 0; i < 514; ++i) {
            w_over.u32((uint32_t)(i + 1));
            w_over.u32(1);
            w_over.u32(2);
            w_over.u32(3);
            w_over.u32(0);
            w_over.u32(0);
            w_over.u32(0);
        }
        net::Reader r_over(w_over.data.data(), w_over.data.size());
        std::vector<SpeciesRow> out;
        assert(!decode_species_table(r_over, out, id_map, kSpeciesSnapshotMax) && out.empty());

        auto snap2 = build_species_snapshot(make_native(2), false, nullptr);
        net::Writer w_ok;
        assert(write_species_table(w_ok, snap2));
        // Truncated payload
        net::Reader r_trunc(w_ok.data.data(), w_ok.data.size() - 4);
        assert(!decode_species_table(r_trunc, out, id_map, kSpeciesSnapshotMax) && out.empty());
        // Trailing garbage byte
        w_ok.u8(0xAA);
        net::Reader r_trail(w_ok.data.data(), w_ok.data.size());
        assert(!decode_species_table(r_trail, out, id_map, kSpeciesSnapshotMax) && out.empty());
    }

    // 5) Guest local_species alias expansion preserves host key + local alias while consuming exact wire bytes.
    {
        auto snap = build_species_snapshot(make_native(512), true, home_last);
        net::Writer w;
        assert(write_species_table(w, snap, kSpeciesSnapshotMax));
        net::Reader r(w.data.data(), w.data.size());
        std::vector<SpeciesRow> decoded;
        auto map_one = [&](uint32_t inst, uint32_t, uint32_t) {
            return inst == home_last[0] ? 0x00DEAD01u : inst;
        };
        assert(decode_species_table(r, decoded, map_one, kSpeciesSnapshotMax));
        assert(r.left() == 0 && decoded.size() == 514); // 513 wire rows + 1 local alias
    }
}

int main()
{
    test_meter_queue();
    test_queued_reply();
    test_prompt_target();
    test_solo_events_and_keep_own();
    test_pack_owners_and_recruit();
    test_meter_seq_and_proxy_guards();
    test_bug2142_deferred_migrate_slot_reuse();
    test_bug2185_pending_solo_slot_reuse();
    test_bug2188_owed_goal_reporter_exemption();
    test_bug2196_delayed_solo_handoff();
    test_bug2202_species_snapshot_limit();
    // BUG-2247: migrate hatch gate, TTL pause while in Editor/cinematic/egg, and orphaned egg watchdog.
    {
        using namespace nest;
        // 1) Defer migration during cinematic or avatar egg hatch; allow once both end or with fix off.
        assert(should_defer_nest_migrate(true, true, false));
        assert(should_defer_nest_migrate(true, false, true));
        assert(should_defer_nest_migrate(true, true, true));
        assert(!should_defer_nest_migrate(true, false, false));
        assert(!should_defer_nest_migrate(false, true, true));

        // 2) Pause TTL during Editor, cinematic, or egg.
        assert(should_pause_migrate_ttl(true, true, false, false));
        assert(should_pause_migrate_ttl(true, false, true, false));
        assert(should_pause_migrate_ttl(true, false, false, true));
        assert(!should_pause_migrate_ttl(true, false, false, false));
        assert(!should_pause_migrate_ttl(false, true, true, true));

        // 3) PendingMigrate 60 s TTL stays paused for 120 s in Editor + cinematic + egg, then retries once hatched
        //    and still expires cleanly 60 s after resuming normal gameplay if the nest never streams.
        const net::Vec3 target{200.f, 10.f, 10.f};
        g_migrate.reset_session(g_pending_migrate);
        const MigrateSlotToken tok_host = g_migrate.slots.bind_or_current(0);
        g_pending_migrate = {true, 0, target, 25.f, 10.0, 10.5, 0.0, tok_host};
        // 90 s in Creature Editor (pause_ttl=true, can_retry=false): must NOT drop!
        assert(g_migrate.step_pending(g_pending_migrate, 50.0, true, false, false, nullptr, true) ==
               PendingTickAction::None);
        assert(g_migrate.step_pending(g_pending_migrate, 100.0, true, false, false, nullptr, true) ==
               PendingTickAction::None);
        assert(g_pending_migrate.active);
        // Back in Creature stage inside CRG_SpeciesMigrate cinematic & egg for another 30 s: still paused!
        assert(g_migrate.step_pending(g_pending_migrate, 130.0, true, false, false, nullptr, true) ==
               PendingTickAction::None);
        assert(g_pending_migrate.active);
        // Cinematic ends and avatar hatches at t = 131.0: immediately eligible to retry!
        assert(g_migrate.step_pending(g_pending_migrate, 131.0, true, false, true, nullptr, false) ==
               PendingTickAction::Retry);
        assert(g_pending_migrate.active);
        // If nest still never streams for 60 s of unpaused play (t = 190.5 -> 191.5), TTL expires cleanly.
        assert(g_migrate.step_pending(g_pending_migrate, 190.0, true, false, true, nullptr, false) ==
               PendingTickAction::Retry);
        assert(g_migrate.step_pending(g_pending_migrate, 190.5, true, false, true, nullptr, false) ==
               PendingTickAction::Dropped);
        assert(!g_pending_migrate.active);
        g_migrate.reset_session(g_pending_migrate);

        // 4) avatar_in_egg_state: bare +0xB58 camera fade is not in-egg; state-5 egg or +0x135==0 is.
        assert(game::avatar_in_egg_state(false, true, 1));
        assert(game::avatar_in_egg_state(false, false, 0));
        assert(!game::avatar_in_egg_state(false, false, 1));
        assert(!game::avatar_in_egg_state(true, true, 0));

        // 5) Orphaned-egg watchdog decisions.
        assert(evaluate_orphaned_egg(true, true, false, true, 4.9, true, 0x7FFFFFFF, false, false, 0x800u, 0) ==
               OrphanEggAction::None);
        assert(evaluate_orphaned_egg(true, true, true, true, 10.0, true, 0x7FFFFFFF, false, false, 0x800u, 0) ==
               OrphanEggAction::None); // never fire during cinematic
        assert(evaluate_orphaned_egg(false, true, false, true, 10.0, true, 0x7FFFFFFF, true, true, 0x800u, 0) ==
               OrphanEggAction::None); // fix switch off
        assert(evaluate_orphaned_egg(true, true, false, true, 5.1, true, 0x7FFFFFFF, false, false, 0x800u, 0) ==
               OrphanEggAction::UnfreezeEgg);
        assert(evaluate_orphaned_egg(true, true, false, true, 5.1, true, 5000, true, false, 0x800u, 0) ==
               OrphanEggAction::UnfreezeEgg);
        assert(evaluate_orphaned_egg(true, true, false, true, 5.1, true, 5000, false, true, 0x800u, 0) ==
               OrphanEggAction::UnfreezeEgg);
        assert(evaluate_orphaned_egg(true, true, false, true, 5.1, true, 5000, false, false, 0x800u, 0) ==
               OrphanEggAction::None); // normal un-orphaned egg still counting down
        assert(evaluate_orphaned_egg(true, true, false, true, 5.5, false, 0, false, false, 0x800u, 0) ==
               OrphanEggAction::None); // missing egg waits > 6 s
        assert(evaluate_orphaned_egg(true, true, false, true, 6.1, false, 0, false, false, 0x800u, 0) ==
               OrphanEggAction::ForceUnhideAvatar);
        assert(evaluate_orphaned_egg(true, true, false, true, 6.1, false, 0, false, false, 0u, 0) ==
               OrphanEggAction::ForceUnhideAvatar);
        assert(evaluate_orphaned_egg(true, true, false, true, 6.1, false, 0, false, false, 0u, 1) ==
               OrphanEggAction::None);
    }
    // BUG-2250: herd-level social protection against mpAvatar swap to non-attacking partner puppets
    {
        using social_logic::should_skip_partner_ai_swap_for_host_social_herd;
        // Neutral/scared/friendly/allied herdmate during Host social -> skip swap to peaceful partner.
        assert(should_skip_partner_ai_swap_for_host_social_herd(true, true, 0, false));
        assert(should_skip_partner_ai_swap_for_host_social_herd(true, true, 1, false));
        assert(should_skip_partner_ai_swap_for_host_social_herd(true, true, 3, false));
        assert(should_skip_partner_ai_swap_for_host_social_herd(true, true, 4, false));
        assert(should_skip_partner_ai_swap_for_host_social_herd(true, true, 6, false));
        // Hostile (rel == 2 or rel == 5) herd is NOT suppressed.
        assert(!should_skip_partner_ai_swap_for_host_social_herd(true, true, 2, false));
        assert(!should_skip_partner_ai_swap_for_host_social_herd(true, true, 5, false));
        // Attacking partner puppet is NOT protected (NPC can retaliate).
        assert(!should_skip_partner_ai_swap_for_host_social_herd(true, true, 3, true));
        // Not socializing with herd or fix switch off -> allow normal swap.
        assert(!should_skip_partner_ai_swap_for_host_social_herd(true, false, 3, false));
        assert(!should_skip_partner_ai_swap_for_host_social_herd(false, true, 3, false));
    }
    // BUG-2251: verify ApplyEvent(3) progression and guard kRelHostile (2) alongside kRelPredator (5)
    {
        using social_logic::impress_event_progressed;
        using social_logic::is_hostile_species_rel;
        using social_logic::social_blocked_by_hostility;

        assert(is_hostile_species_rel(2) && is_hostile_species_rel(5));
        assert(!is_hostile_species_rel(0) && !is_hostile_species_rel(1) && !is_hostile_species_rel(3) &&
               !is_hostile_species_rel(4) && !is_hostile_species_rel(6));

        // Together: rel 2 and rel 5 both blocked unless Siren Song active; off reverts to legacy rel==5 only.
        assert(social_blocked_by_hostility(true, false, 2, false));
        assert(social_blocked_by_hostility(true, false, 5, false));
        assert(!social_blocked_by_hostility(true, false, 2, true));
        assert(!social_blocked_by_hostility(true, false, 5, true));
        assert(!social_blocked_by_hostility(true, false, 3, false));
        assert(!social_blocked_by_hostility(false, false, 2, false));
        assert(social_blocked_by_hostility(false, false, 5, false));
        // Rivals: rel 2 and rel 5 always blocked without Siren Song.
        assert(social_blocked_by_hostility(false, true, 2, false));
        assert(social_blocked_by_hostility(true, true, 5, false));

        // ApplyEvent(3) progression check:
        assert(impress_event_progressed(true, true, 0u, true, 3u, 1u));   // rec[2] increased 0 -> 1
        assert(impress_event_progressed(true, true, 2u, true, 6u, 3u));   // rec[2] increased + Allied
        assert(impress_event_progressed(true, true, 3u, true, 6u, 3u));   // already Allied (rec[0] == 6)
        assert(!impress_event_progressed(true, true, 0u, true, 2u, 0u));  // silent no-op on Hostile (rel=2)
        assert(!impress_event_progressed(true, true, 0u, true, 5u, 0u));  // silent no-op on Predator (rel=5)
        assert(!impress_event_progressed(true, true, 1u, true, 3u, 1u));  // no increment and not Allied
        assert(!impress_event_progressed(true, true, 0u, false, 0u, 0u)); // missing record after call
        assert(impress_event_progressed(true, false, 0u, true, 4u, 1u));  // newly created record with imp=1
        assert(!impress_event_progressed(true, false, 0u, true, 2u, 0u)); // newly created record with no progress
        assert(impress_event_progressed(false, true, 0u, true, 2u, 0u));  // fix switch off preserves old behavior
    }
    // P1-11: Elevated SC_LIMIT_PACK_SIZE ceiling flows through can_recruit, PackOwners::add, and pack_limit_for_brain,
    // while keeping default cap = 3 when unraised.
    {
        using social_logic::can_recruit;
        using social_logic::kMaxPackSize;
        using social_logic::pack_limit_for_brain;
        using social_logic::PackOwners;
        using social_logic::RecruitFail;

        // Default ceiling (3): 4th recruit fails with PackFull even when guest reports max_pack >= 4.
        assert(pack_limit_for_brain(4) == kMaxPackSize);
        assert(can_recruit(true, true, false, 2, 4) == RecruitFail::Ok);
        assert(can_recruit(true, true, false, 3, 4) == RecruitFail::PackFull);

        // Elevated ceiling (>= 4): 4th recruit succeeds when guest max_pack >= 4, and 5th fails at max_pack == 4.
        assert(pack_limit_for_brain(4, 4) == 4);
        assert(pack_limit_for_brain(6, 5) == 5);
        assert(can_recruit(true, true, false, 3, 4, 4) == RecruitFail::Ok);
        assert(can_recruit(true, true, false, 3, 4, 8) == RecruitFail::Ok);
        assert(can_recruit(true, true, false, 4, 4, 4) == RecruitFail::PackFull);
        assert(can_recruit(true, true, false, 4, 4, 8) == RecruitFail::PackFull);
        // Guest whose own native posse cap is still 3 cannot exceed 3 even when hard_cap is raised.
        assert(can_recruit(true, true, false, 3, 3, 8) == RecruitFail::PackFull);

        // PackOwners::add enforces default 3 unless elevated hard_cap is threaded through.
        PackOwners po_default;
        assert(po_default.add(101, 1, 4));
        assert(po_default.add(102, 1, 4));
        assert(po_default.add(103, 1, 4));
        assert(!po_default.add(104, 1, 4)); // blocked at default ceiling 3
        assert(po_default.count_of(1) == 3);

        PackOwners po_elevated;
        assert(po_elevated.add(201, 1, 4, 4));
        assert(po_elevated.add(202, 1, 4, 4));
        assert(po_elevated.add(203, 1, 4, 4));
        assert(po_elevated.add(204, 1, 4, 4)); // 4th member succeeds with elevated cap 4
        assert(!po_elevated.add(205, 1, 4, 4)); // 5th blocked by max_pack 4
        assert(po_elevated.count_of(1) == 4);
    }
    // P1-12: Social DNA reward sanitization keeps hook-approved amounts within sane_result_dna() bounds.
    {
        using social_logic::sane_result_dna;
        using social_logic::sanitize_social_dna_reward;

        assert(sanitize_social_dna_reward(0.f) == 0.f && sane_result_dna(sanitize_social_dna_reward(0.f)));
        assert(sanitize_social_dna_reward(-25.f) == 0.f && sane_result_dna(sanitize_social_dna_reward(-25.f)));
        assert(sanitize_social_dna_reward(std::numeric_limits<float>::quiet_NaN()) == 0.f);
        assert(sanitize_social_dna_reward(std::numeric_limits<float>::infinity()) == 0.f);
        assert(sanitize_social_dna_reward(35.f) == 35.f && sane_result_dna(sanitize_social_dna_reward(35.f)));
        assert(sanitize_social_dna_reward(10000.f) == 9999.f && sane_result_dna(sanitize_social_dna_reward(10000.f)));
    }
    std::puts("social_tests: OK");
}
