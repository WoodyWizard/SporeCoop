// Portable unit tests for Cell stage Rivals mode logic and wire codecs (WP-R2 of 0.8.0, BUG-1546).
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <vector>

#include "cell_rivals_logic.h"
#include "space_rivals_logic.h"
#include "world_resume.h"
#include "wire/rivals_faction.h"

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg)                                           \
    do {                                                           \
        if (cond) {                                                \
            g_pass++;                                              \
        } else {                                                   \
            g_fail++;                                              \
            printf("FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
        }                                                          \
    } while (0)

static void test_cancelled_exact_restore()
{
    using namespace cell_rivals_logic;
    GuestRestore restore;
    std::vector<std::function<void()>> queue;
    int food = 600, parts = 7, finishes = 0;
    bool live = true;
    auto request = [&](bool need_food) {
        restore.request(42, need_food,
                        [&](auto step) { queue.push_back(step); },
                        [&] {
                            if (!live)
                                return false;
                            food = 150;
                            return true;
                        },
                        [&] {
                            parts = 3;
                            ++finishes;
                            return true;
                        });
    };
    request(true);
    queue.clear(); // An editor entry or warm resume discards the Cell step.
    CHECK(!restore.applied(42) && food == 600 && parts == 7 && !finishes,
          "cancelled food step cannot latch or partially restore inherited progress");
    request(true);
    live = false;
    for (auto& step : queue)
        step();
    queue.clear();
    CHECK(!restore.applied(42) && !finishes, "missing avatar at execution keeps exact restore retryable");
    live = true;
    request(true);
    request(true);
    for (auto& step : queue)
        step();
    queue.clear();
    CHECK(restore.applied(42) && food == 150 && parts == 3 && finishes == 1,
          "host retry restores food and parts exactly once");
    food += 5;
    request(true);
    CHECK(queue.empty() && food == 155 && finishes == 1, "late retry preserves the next meal");
    restore = {};
    request(false);
    CHECK(queue.empty() && restore.applied(42) && finishes == 2, "parts-only restore completes immediately");
}

static void test_transition_wallet_and_exact_parts()
{
    using namespace cell_rivals_logic;
    float dna = 120, last = dna, spent = 0;
    auto sample = [&] {
        spent += std::min(0.f, dna - last);
        last = dna;
    };
    auto set_wallet = [&](float total) {
        set_transition_dna(total, sample, [&](float amount) { dna = amount; }, [&] { last = dna; });
    };
    set_wallet(compute_carryover_creature_dna(dna, 20, 70));
    sample();
    CHECK(dna == 70 && spent == 0, "120 -> 70 carryover never sends a second -50 purchase");
    spent = 0;
    dna -= 12;
    set_wallet(dna + 100);
    sample();
    CHECK(dna == 158 && spent == -12, "draft payout preserves the preceding purchase");

    GuestRestore restore;
    RestoreProgressMsg target{};
    target.parts_mask = 1 << 3;
    ProgressMsg live{};
    live.parts_mask = target.parts_mask;
    std::function<void()> task;
    auto request = [&](bool readable) {
        restore.request(42, true, [&](auto step) { task = step; }, [] { return true; }, [&, readable] {
            return finish_exact_restore(target, [&](auto& p) { p = live; return readable; },
                                        [&](int part) { live.parts_mask |= 1 << part; },
                                        [&](int part) { live.parts_mask &= ~(1 << part); }).has_value();
        });
    };
    request(false);
    task();
    CHECK(!restore.applied(42), "an unreadable progress snapshot keeps the restore retryable");
    restore = {};
    request(true);
    live.parts_mask = 1 << 5; // a pickup and a relock between receipt and the food step
    task();
    CHECK(restore.applied(42) && live.parts_mask == target.parts_mask,
          "exact restore compares the live mask after the food step");
}

static void test_reward_dispatch()
{
    using namespace cell_rivals_logic;
    struct Host {
        void (*task)(void*) = nullptr;
        void* ctx = nullptr;
        int requests = 0;
        void run_outside_frame(void (*fn)(void*), void* arg)
        {
            task = fn;
            ctx = arg;
            ++requests;
        }
        void drain()
        {
            if (auto fn = std::exchange(task, nullptr))
                fn(ctx);
        }
    } host;
    static CreatureTransition transition;
    static auto& reward = transition.reward;
    uint32_t generation = 1;
    reward.queued = 250;
    auto apply = [](void* ctx) {
        reward.paid += reward.take(ctx, true);
    };
    reward.request(&host, apply, generation);
    reward.request(&host, apply, generation);
    CHECK(reward.queued == 250 && !reward.paid, "Present cannot apply or acknowledge Creature DNA");
    CHECK(host.requests == 1, "multiple frames schedule one draft payment");
    host.drain();
    CHECK(reward.paid == 250 && !reward.queued, "the outside-frame task consumes the full award");
    reward.request(&host, apply, generation);
    CHECK(!host.task, "a paid reward is not scheduled twice");
    reward.queued = 75;
    reward.request(&host, [](void* ctx) {
        reward.paid += reward.take(ctx, false);
    }, generation);
    auto editor = host;
    host.drain();
    CHECK(reward.queued == 75 && reward.paid == 250, "editor entry keeps an unpaid reward pending");
    reward.request(&host, apply, generation);
    editor.drain();
    CHECK(reward.scheduled && reward.queued == 75, "a previous editor ticket cannot clear the retry");
    host.drain();
    CHECK(reward.paid == 325 && !reward.queued, "return from editor retries the award once");
    reward.queued = 100;
    reward.request(&host, apply, generation);
    auto stale = host;
    transition = {};
    reward.queued = 50;
    reward.request(&host, apply, generation);
    stale.drain();
    CHECK(reward.queued == 50 && !reward.paid && reward.scheduled,
          "stale task after reset cannot consume a newly scheduled award");
    host.drain();
    CHECK(reward.paid == 50 && !reward.queued, "current generation pays once");

    transition.completed = true;
    CHECK(!transition.discard_on_change(-1, false) && !transition.discard_on_change(1, false),
          "completed race survives the load before Creature");
    CHECK(transition.discard_on_change(-1, true), "a menu return cancels an unbound race");
    CHECK(!transition.bind(0), "never bind a transition to an unknown save");
    CHECK(transition.bind(1), "bind to the intended Creature save");
    CHECK(!transition.matches(1, false), "do not send carryover or payout to an absent guest");
    CHECK(!transition.bind(2), "later worlds cannot take over existing awards");
    reward.queued = 25;
    reward.request(&host, [](void* ticket) {
        reward.paid += reward.take(ticket, transition.matches(2, true));
    }, generation);
    host.drain();
    CHECK(reward.queued == 25 && reward.paid == 50, "another save cannot consume or ACK the payout");
    transition.carryover.request(&host, [](void*) {}, generation);
    auto old_carry = host;
    transition.exact_restore.applied_world = 10;
    reward.request(&host, apply, generation);
    CHECK(transition.held() == 3, "all three transient entries are visible to lifecycle");
    transition.cancel_tasks();
    CHECK(!transition.held() && !transition.carryover.scheduled && !transition.exact_restore.applied_world,
          "world reset cancels transient state");
    CHECK(transition.matches(1, true) && reward.queued == 25, "return to the target world retains the debt");
    transition.carryover.request(&host, [](void*) {}, generation);
    CHECK(!transition.carryover.begin(old_carry.ctx) && transition.carryover.begin(host.ctx),
          "old carryover ticket cannot steal a rescheduled task");
    reward.request(&host, apply, generation);
    host.drain();
    CHECK(reward.paid == 75, "original save gets the outstanding payout once");

    transition.carryover_ack = 0; // shared pool
    transition.payout_ack = 75;
    int receipts = 0;
    auto send = [&](uint8_t kind, const net::Writer& w) {
        ++receipts;
        net::Reader r(w.data.data(), w.size());
        return r.u32() == (kind == kSubPayoutAck ? 75u : 0u) && r.ok();
    };
    transition.flush_acks(transition.matches(2, true), send);
    transition.flush_acks(transition.matches(1, false), send);
    CHECK(!receipts && transition.carryover_ack && transition.payout_ack,
          "wrong world and editor keep both receipts pending");
    transition.flush_acks(transition.matches(1, true), send);
    transition.flush_acks(transition.matches(1, true), send);
    CHECK(receipts == 2 && !transition.carryover_ack && !transition.payout_ack,
          "both receipts go out once after returning to the host save");

    net::Writer payout, carry;
    write_draft_apply(payout, {kDraftOpPayout, 250, 0xABC});
    write_cell_carryover(carry, {4, 8, 20, 70, 0xABC});
    DraftApplyMsg dm;
    CellCarryoverMsg cm;
    net::Reader p(payout.data.data(), payout.size()), c(carry.data.data(), carry.size());
    CHECK(read_draft_apply(p, dm) && dm.world == 0xABC, "payout identifies the target Creature save");
    CHECK(read_cell_carryover(c, cm) && cm.world == 0xABC, "carryover identifies the target Creature save");
    for (size_t n = 0; n < 4; ++n) {
        net::Reader dp(payout.data.data(), 5 + n), dc(carry.data.data(), 12 + n);
        CHECK(read_draft_apply(dp, dm) == (n == 0) && !dm.world, "only complete legacy payouts omit the world");
        CHECK(read_cell_carryover(dc, cm) == (n == 0) && !cm.world, "only complete legacy carryovers omit the world");
    }
}

static void test_unfinished_cell_exit()
{
    using namespace cell_rivals_logic;
    CreatureTransition transition;
    CellCarryoverLedger ledger;
    ledger.record_host(4, 70);
    ledger.record_guest("guest", 8, 20);
    transition.reward.queued = 25;
    transition.cancel_tasks(); // Cell A closed at the menu without completing the race.
    float dna = 120;
    uint16_t parts = 4;
    CellCarryoverMsg msg{};
    if (transition.bind(0xB) && ledger.peek_delivery(1, "guest", msg)) {
        dna = compute_carryover_creature_dna(dna, msg.guest_leftover_dna, msg.host_leftover_dna);
        parts = msg.guest_parts_mask;
    }
    CHECK(dna == 120 && parts == 4, "unfinished Cell A -> menu -> Creature B cannot replace DNA or parts");
    CHECK(!transition.matches(0xB, true), "unfinished Cell A cannot pay out to Creature B");
    CHECK(transition.discard_on_change(-1, true), "discard provisional snapshots when leaving Cell A");
    CHECK(transition.bind(0xA, true) && !transition.discard_on_change(-1, true),
          "a guest can accept an authoritative delivery and retain its bound receipt across the menu");
}

static void test_carryover_receipt()
{
    using namespace cell_rivals_logic;
    CellCarryoverLedger ledger;
    ledger.record_host(1u << 2, 70);
    ledger.record_guest("guest", 1u << 3, 20);
    auto receipt = [&](uint8_t pid, const char* key, int32_t delta) {
        net::Writer w;
        write_cell_carryover_ack(w, delta);
        net::Reader r(w.data.data(), w.data.size());
        return ledger.receive_ack(pid, key, r);
    };
    CHECK(!receipt(1, "guest", -50), "no carryover credit before delivery");
    ledger.mark_sent(1, "guest");
    CHECK(!receipt(2, "guest", -50), "carryover receipt must match receiving slot");
    CHECK(!receipt(1, "other", -50), "carryover receipt must match receiving player");
    net::Reader empty(nullptr, 0);
    CHECK(!ledger.receive_ack(1, "guest", empty), "truncated receipt does not consume delivery");
    // Every candidate is a valid signed wire amount. Only one matches the delivered balances.
    for (int32_t wrong : {50, -49, 0, 9000}) {
        auto outstanding = ledger;
        CHECK(!receipt(1, "guest", wrong), "wrong carryover delta cannot change the guest wallet");
        CHECK(ledger.by_key.count("guest") == 1, "wrong delta preserves the pending carryover");
        ledger = outstanding;
    }
    ledger.record_host(1u << 2, 90);
    CHECK(receipt(1, "guest", -50) == -50, "signed carryover uses balances frozen at send");
    CHECK(!receipt(1, "guest", -50), "duplicate receipt cannot debit twice");
    ledger.record_guest("guest", 1u << 3, 120);
    ledger.mark_sent(1, "guest");
    ledger.on_slot_disconnect(1);
    ledger.mark_sent(2, "guest");
    CHECK(!receipt(1, "guest", 30), "reconnecting invalidates the old slot receipt");
    CHECK(receipt(2, "guest", 30) == 30, "reissued carryover credits the new slot once");
    for (int32_t shared_ack : {0, 30}) {
        ledger.record_guest("guest", 1u << 3, 120);
        ledger.mark_sent(1, "guest", true);
        CHECK(!receipt(1, "guest", -30), "shared carryover rejects unrelated receipts");
        CHECK(receipt(1, "guest", shared_ack) == 0, "shared carryover never adjusts a personal wallet");
    }
    ledger.record_guest("guest", 1u << 3, 90);
    ledger.mark_sent(1, "guest");
    CHECK(!receipt(255, "guest", 0), "invalid receipt slot rejected before indexing");
    CHECK(receipt(1, "guest", 0) == 0, "equal personal balances consume a zero receipt");
}

static void test_progress_and_parts()
{
    printf("cell_rivals: progress bar, parts mask, food rollback\n");
    using namespace cell_rivals_logic;
    CHECK(bar_fraction(-10) == 0.0f, "negative food clamps to 0.0");
    CHECK(bar_fraction(0) == 0.0f, "0 food is 0.0");
    CHECK(std::fabs(bar_fraction(250) - 0.25f) < 1e-6f, "250 food is 0.25");
    CHECK(bar_fraction(1000) == 1.0f, "1000 food is 1.0");
    CHECK(bar_fraction(1500) == 1.0f, "over 1000 clamps to 1.0");
    CHECK(bar_percent(0) == 0 && bar_percent(500) == 50 && bar_percent(1000) == 100, "bar_percent exact");
    CHECK(!bar_is_full(999) && bar_is_full(1000) && bar_is_full(1200), "bar_is_full threshold at 1000");

    int states[kCellParts] = {1, 0, 2, 0, 1, 0, 2, 0, 0, 0, 0, 0, 1};
    uint16_t mask = mask_from_states(states);
    CHECK(mask == ((1u << 0) | (1u << 2) | (1u << 4) | (1u << 6) | (1u << 12)), "mask_from_states extracts non-zero slots");
    CHECK(popcount16(mask) == 5, "popcount16 matches unlocked count");
    CHECK(mask_from_states(nullptr) == 0, "null states returns 0");

    CHECK(clamp_food_rollback(50, -12) == -12, "rollback within current food");
    CHECK(clamp_food_rollback(5, -12) == -5, "rollback clamps at 0 food");
    CHECK(clamp_food_rollback(0, -12) == 0, "rollback at 0 food is 0");
    CHECK(clamp_food_rollback(50, 10) == 0, "positive delta ignored by rollback");

    // BUG-1538 / BUG-1552: spent-DNA clamp after late food rollback
    CHECK(clamp_spent_after_rollback(80, 60) == 60, "spent capped at DNAForFood after rollback");
    CHECK(clamp_spent_after_rollback(40, 60) == 40, "spent below DNAForFood unchanged");
    CHECK(clamp_spent_after_rollback(-15, 0) == -15, "negative spent (sold starting parts) preserved");
    CHECK(clamp_spent_after_rollback(50, -1) == 50, "invalid negative DNAForFood leaves spent untouched");
}

static void test_mixed_campaign()
{
    using namespace rivals;
    Config config;
    config.set_stage_mode(Stage::Cell, StageMode::Rivals);
    Stage last = Stage::None;
    auto cell_active = [&](uint32_t mode) {
        Stage current = spacerivals::resolve_rivals_stage(mode, last, false);
        return cell_rivals_logic::active_for_stage(config.stage_is_rivals(Stage::Cell), current);
    };
    CHECK(cell_active(kModeCell), "Cell Rivals owns Cell progress");
    CHECK(cell_active(spacerivals::kModeEditor), "Cell editor preserves independent progress");
    CHECK(cell_active(spacerivals::kModeLoad), "Cell loading retains the previous stage");
    CHECK(!cell_active(kModeCreature), "Cell Rivals must not force Own Progress in Creature Together");
    CHECK(!cell_active(spacerivals::kModeEdit), "Creature editor keeps Creature wallet rules");
    config.set_stage_mode(Stage::Creature, StageMode::Rivals);
    CHECK(!cell_active(kModeCreature), "Creature Rivals owns its own stage rules");
    CHECK(!cell_active(kModeTribe), "stale Cell progress cannot update a Tribe race");
    config.set_stage_mode(Stage::Cell, StageMode::Together);
    CHECK(!cell_active(kModeCell), "Cell Together keeps its configured progress mode");
}

static void test_policy_gates()
{
    printf("cell_rivals: policy gates (PvP war gate, KO, regen, parts, food, influence)\n");
    using namespace cell_rivals_logic;
    // Cell Rivals ON: Neutral/Allied blocked even if friendly_fire is ON; War allowed even if friendly_fire is OFF
    CHECK(!can_pvp_damage(true, false, false), "rivals neutral ff off -> no dmg");
    CHECK(!can_pvp_damage(true, false, true), "rivals neutral ff on -> no dmg (war-gated)");
    CHECK(can_pvp_damage(true, true, false), "rivals at war ff off -> dmg allowed");
    CHECK(can_pvp_damage(true, true, true), "rivals at war ff on -> dmg allowed");
    // Cell Rivals OFF (Together): follows friendly_fire
    CHECK(!can_pvp_damage(false, true, false), "together ff off -> no dmg");
    CHECK(can_pvp_damage(false, false, true), "together ff on -> dmg allowed");

    // Symbiosis KO, proximity regen, auto-shared parts, shared food, level clip, influence
    CHECK(!ko_allowed(true, true) && ko_allowed(false, true) && !ko_allowed(false, false), "KO is Together-only");
    CHECK(!regen_allowed(true, true) && regen_allowed(false, true), "regen is Together-only");
    CHECK(!parts_auto_share_allowed(true, true) && parts_auto_share_allowed(false, true), "parts auto-share paused in Cell Rivals");
    CHECK(!pool_food_shared(true, false) && !pool_food_shared(false, true) && pool_food_shared(false, false), "pool food unshared in Rivals");
    CHECK(!level_clip_allowed(true, true) && level_clip_allowed(false, true), "level_together clip disabled in Cell Rivals");
    CHECK(!influence_allowed_in_cell(true) && !influence_allowed_in_cell(false), "no influence in Cell stage");

    // B10.2: war-hint rate-limit cooldown
    CHECK(pvp_war_hint_ready(10.0, 0.0), "first war hint fires immediately");
    CHECK(!pvp_war_hint_ready(20.0, 10.0), "war hint suppressed during 20s cooldown");
    CHECK(pvp_war_hint_ready(30.0, 10.0), "war hint ready again after 20s cooldown");

    // B10.7: Cell Rivals stage-advance gate (blocks before anim 0x2E during catch-up, draft, or unfinished multi race)
    CHECK(can_advance_stage(false, true, true, true, false), "Together mode ignores Cell Rivals advance gate");
    CHECK(can_advance_stage(true, false, false, false, false), "solo Cell Rivals may advance");
    CHECK(!can_advance_stage(true, true, true, false, false), "catch-up active blocks advance");
    CHECK(!can_advance_stage(true, true, false, true, true), "active draft blocks advance");
    CHECK(!can_advance_stage(true, true, false, false, false), "unfinished multi race blocks advance before catch-up");
    CHECK(can_advance_stage(true, true, false, false, true), "finished race with no catch-up or draft allows advance");
}

static void test_war_pvp_routing()
{
    printf("cell_rivals: host-authoritative war PvP routing\n");
    using namespace cell_rivals_logic;
    CHECK(route_war_pvp_hit(false, true, 1, 1, 0, true) == WarHitAction::Refuse, "inactive rivals refuses");
    CHECK(route_war_pvp_hit(true, false, 1, 1, 0, true) == WarHitAction::Refuse, "not at war refuses");
    CHECK(route_war_pvp_hit(true, true, 1, 2, 0, true) == WarHitAction::Refuse, "spoofed attacker id refuses");
    CHECK(route_war_pvp_hit(true, true, 1, 1, 1, true) == WarHitAction::Refuse, "self-hit refuses");
    CHECK(route_war_pvp_hit(true, true, 1, 1, 0, true) == WarHitAction::HurtHost, "guest->host at war hurts host");
    CHECK(route_war_pvp_hit(true, true, 1, 1, 2, true) == WarHitAction::ForwardGuest, "guest->guest at war forwards");
    CHECK(route_war_pvp_hit(true, true, 1, 1, 2, false) == WarHitAction::Refuse, "absent guest victim refuses");
    CHECK(route_war_pvp_hit(true, true, 1, 1, 5, true) == WarHitAction::Refuse, "out-of-range player refuses");
}

static void test_meat_drop_and_scale()
{
    printf("cell_rivals: meat drop ring and world scale conversion\n");
    using namespace cell_rivals_logic;
    MeatSpot spots[kPvpMeatChunks];
    meat_drop_spots(kPvpMeatChunks, 2.0f, spots);
    for (int i = 0; i < kPvpMeatChunks; i++) {
        float r = std::hypot(spots[i].dx, spots[i].dy);
        CHECK(std::isfinite(r) && std::fabs(r - 2.0f) < 1e-4f, "meat chunk sits on drop radius");
        CHECK(std::isfinite(spots[i].vx) && std::isfinite(spots[i].vy), "meat outward velocity is finite");
    }
    // Non-finite radius/speed safely clamped to defaults
    meat_drop_spots(kPvpMeatChunks, std::numeric_limits<float>::quiet_NaN(), spots, -5.0f);
    CHECK(std::isfinite(spots[0].dx) && std::fabs(spots[0].dx - kMeatDropRadius) < 1e-4f, "NaN radius falls back to default");
    CHECK(meat_drop_level(0) == 0 && meat_drop_level(1) == 0 && meat_drop_level(3) == 2 && meat_drop_level(20) == 15,
          "meat_drop_level clamped to [0, 15]");
    CHECK(std::fabs(convert_scale_coord(10.0f, 2.0f, 4.0f) - 5.0f) < 1e-5f, "scale conversion scales coordinates");
    CHECK(convert_scale_coord(std::numeric_limits<float>::quiet_NaN(), 2.0f, 4.0f) == 0.0f, "NaN coordinate sanitizes to 0");
    CHECK(convert_scale_coord(10.0f, 0.0f, 4.0f) == 10.0f, "zero source scale leaves coord unchanged");
}

static void test_cell_part_draft_and_race_flow()
{
    printf("cell_rivals: Cell part draft items + full race -> catchup -> draft -> payout\n");
    using namespace cell_rivals_logic;
    // BUG-1865: Verify exact SporeApp.exe 0x01483DD8 (CollectPart 0x00E5D7B0) 13-slot table
    CHECK(!is_valid_part_slot(0) && part_desc(0).kind == kPartNone && part_desc(0).name[0] == '\0', "slot 0 unused");
    CHECK(!is_valid_part_slot(1) && part_desc(1).kind == kPartNone && part_desc(1).name[0] == '\0', "slot 1 unused");
    CHECK(is_valid_part_slot(2) && part_desc(2).kind == kPartMouth && std::string(part_desc(2).name) == "Jaw", "slot 2 Jaw");
    CHECK(is_valid_part_slot(3) && part_desc(3).kind == kPartMouth && std::string(part_desc(3).name) == "Filter Mouth", "slot 3 Filter Mouth");
    CHECK(is_valid_part_slot(4) && part_desc(4).kind == kPartMouth && std::string(part_desc(4).name) == "Proboscis", "slot 4 Proboscis");
    CHECK(is_valid_part_slot(5) && part_desc(5).kind == kPartWeapon && std::string(part_desc(5).name) == "Poison", "slot 5 Poison");
    CHECK(is_valid_part_slot(6) && part_desc(6).kind == kPartWeapon && std::string(part_desc(6).name) == "Electric", "slot 6 Electric");
    CHECK(is_valid_part_slot(7) && part_desc(7).kind == kPartWeapon && std::string(part_desc(7).name) == "Spike", "slot 7 Spike");
    CHECK(is_valid_part_slot(8) && part_desc(8).kind == kPartMovement && std::string(part_desc(8).name) == "Cilia", "slot 8 Cilia");
    CHECK(is_valid_part_slot(9) && part_desc(9).kind == kPartMovement && std::string(part_desc(9).name) == "Flagella", "slot 9 Flagella");
    CHECK(is_valid_part_slot(10) && part_desc(10).kind == kPartMovement && std::string(part_desc(10).name) == "Jet", "slot 10 Jet");
    CHECK(is_valid_part_slot(11) && part_desc(11).kind == kPartSensory && std::string(part_desc(11).name) == "Eyes", "slot 11 Eyes");
    CHECK(!is_valid_part_slot(12) && part_desc(12).kind == kPartNone && part_desc(12).name[0] == '\0', "slot 12 unused");

    // Unused slots (0, 1, 12) must never be offered by build_draft_items or picked by resolve_draft_pick
    uint16_t unused_only = (uint16_t)((1u << 0) | (1u << 1) | (1u << 12));
    CHECK(build_draft_items(unused_only, 0).empty(), "unused slots 0, 1, 12 never offered in draft");
    CHECK(resolve_draft_pick(unused_only, 0, 0) == -1, "resolve_draft_pick rejects unused-only mask");

    // Winner has unused bit 0 + 4 (Proboscis), 6 (Electric), 8 (Cilia); guest has bit 0 only
    uint16_t winner_mask = (uint16_t)((1u << 0) | (1u << 4) | (1u << 6) | (1u << 8));
    uint16_t common_mask = (uint16_t)(1u << 0);
    auto items = build_draft_items(winner_mask, common_mask);
    CHECK(items.size() == 3, "draft offers the 3 valid winner parts the picker lacks");
    CHECK(item_id_to_part_index(items[0].id) == 4 && items[0].kind == kPartMouth && items[0].label == "Proboscis",
          "part 4 (Proboscis / Mouth) offered first");
    CHECK(item_id_to_part_index(items[1].id) == 6 && items[1].kind == kPartWeapon && items[1].label == "Electric",
          "part 6 (Electric / Weapon) offered second");
    CHECK(item_id_to_part_index(items[2].id) == 8 && items[2].kind == kPartMovement && items[2].label == "Cilia",
          "part 8 (Cilia / Movement) offered third");
    CHECK(build_draft_items((uint16_t)(winner_mask | (1u << 1) | (1u << 12)), 0).size() == 3,
          "unused slots 0, 1, 12 skipped even when common_mask is 0");
    CHECK(item_id_to_part_index(0) == -1 && item_id_to_part_index(14) == -1, "invalid item IDs return -1");

    // End-to-end integration with rivals::State
    rivals::State st;
    st.config.set_stage_mode(rivals::Stage::Cell, rivals::StageMode::Rivals);
    st.config.catchup_secs = 60;
    st.config.draft_picks = 3;
    st.race.reset(rivals::Stage::Cell);

    rivals::PlayerProgress p0{}, p1{};
    p0.player_id = 0; p0.present = true; p0.primary = bar_fraction(1000); p0.secondary = 95.0f; p0.stat_a = 4;
    p1.player_id = 1; p1.present = true; p1.primary = bar_fraction(320); p1.secondary = 30.0f; p1.stat_a = 1;
    st.race.set_progress(0, p0);
    st.race.set_progress(1, p1);

    uint8_t rank = st.race.report_complete(0, 2, 60.0, 100.0);
    CHECK(rank == 1 && st.race.winner == 0 && st.race.catchup_active, "first to 1000 wins and starts catch-up");
    CHECK(!st.race.tick(130.0) && st.race.catchup_active, "catch-up still running at 30 s");
    CHECK(st.race.tick(161.0) && st.race.stage_finished, "catch-up expires at 60 s");

    uint8_t ranks[rivals::kMaxPlayers] = {1, 0, 0, 0};
    bool present[rivals::kMaxPlayers] = {true, true, false, false};
    CHECK(st.draft.start(rivals::Stage::Cell, 0, items, st.config.draft_picks, ranks, present, 161.0),
          "Cell part draft starts with winner parts");

    int32_t pay1 = 0, pay2 = 0;
    CHECK(st.draft.pick(1, part_index_to_item_id(6), &pay1).empty() && pay1 == 100, "1st pick unlocks part 6, pays 100");
    CHECK(st.draft.pick(1, part_index_to_item_id(8), &pay2).empty() && pay2 == 150, "2nd pick unlocks part 8, pays 150");
    CHECK(st.draft.take_pending_payout(0) == 250, "winner claims escalating next-stage DNA payout (250)");
    CHECK(st.draft.take_pending_payout(0) == 0, "payout cleared after claim");
}

static void test_wire_codecs()
{
    printf("cell_rivals: MSG_RIVALS_FACTION Stage::Cell wire codecs & fuzz safety\n");
    using namespace cell_rivals_logic;
    // Progress
    {
        net::Writer w;
        wire::rivals_faction::write_header(w, rivals::Stage::Cell, wire::rivals_faction::SK_PROGRESS);
        write_progress(w, {740, 85, 0x0154});
        net::Reader r(w.data.data(), w.data.size());
        rivals::Stage st = rivals::Stage::None;
        uint8_t sk = 0;
        ProgressMsg out{};
        CHECK(wire::rivals_faction::read_header(r, st, sk) && st == rivals::Stage::Cell &&
                  sk == wire::rivals_faction::SK_PROGRESS,
              "progress header round-trip");
        CHECK(read_progress(r, out) && out.food == 740 && out.dna == 85 && out.parts_mask == 0x0154,
              "progress payload round-trip");
    }
    // PvP hit
    {
        net::Writer w;
        write_pvp_hit(w, {1, 0, 3, 4});
        net::Reader r(w.data.data(), w.data.size());
        PvpHitMsg out{};
        CHECK(read_pvp_hit(r, out) && out.attacker == 1 && out.victim == 0 && out.dmg == 3 && out.type == 4,
              "pvp_hit round-trip");
        // Invalid self-hit rejected
        net::Writer bad;
        bad.u8(1); bad.u8(1); bad.u8(3); bad.u8(4);
        net::Reader rb(bad.data.data(), bad.data.size());
        CHECK(!read_pvp_hit(rb, out), "pvp_hit self-hit rejected");
    }
    // PvP kill
    {
        net::Writer w;
        write_pvp_kill(w, {0, 12.5f, -4.25f, 0.0f, 1.5f, 2});
        net::Reader r(w.data.data(), w.data.size());
        PvpKillMsg out{};
        CHECK(read_pvp_kill(r, out) && out.killer == 0 && std::fabs(out.x - 12.5f) < 1e-5f &&
                  std::fabs(out.y + 4.25f) < 1e-5f && out.level == 2,
              "pvp_kill round-trip");
        // NaN position rejected
        net::Writer bad;
        bad.u8(0); bad.f32(std::numeric_limits<float>::quiet_NaN()); bad.f32(0.0f); bad.f32(0.0f); bad.f32(1.0f); bad.u8(1);
        net::Reader rb(bad.data.data(), bad.data.size());
        CHECK(!read_pvp_kill(rb, out), "pvp_kill with NaN pos rejected");
    }
    // Draft apply
    {
        net::Writer w;
        write_draft_apply(w, {kDraftOpUnlockPart, 6});
        net::Reader r(w.data.data(), w.data.size());
        DraftApplyMsg out{};
        CHECK(read_draft_apply(r, out) && out.op == kDraftOpUnlockPart && out.value == 6, "draft unlock round-trip");

        net::Writer w2;
        write_draft_apply(w2, {kDraftOpPayout, 250});
        net::Reader r2(w2.data.data(), w2.data.size());
        CHECK(read_draft_apply(r2, out) && out.op == kDraftOpPayout && out.value == 250, "draft payout round-trip");

        net::Writer bad;
        bad.u8(kDraftOpUnlockPart); bad.u32(99);
        net::Reader rb(bad.data.data(), bad.data.size());
        CHECK(!read_draft_apply(rb, out), "draft unlock out-of-range part rejected");

        for (uint32_t unused_slot : {0u, 1u, 12u}) {
            net::Writer bu;
            bu.u8(kDraftOpUnlockPart); bu.u32(unused_slot);
            net::Reader rbu(bu.data.data(), bu.data.size());
            CHECK(!read_draft_apply(rbu, out), "draft unlock unused Spore slot rejected");
        }
    }
    // Food rollback
    {
        net::Writer w;
        write_food_rollback(w, -12);
        net::Reader r(w.data.data(), w.data.size());
        FoodRollbackMsg out{};
        CHECK(read_food_rollback(r, out) && out.delta == -12, "food rollback round-trip");

        net::Writer bad;
        bad.u32(50);
        net::Reader rb(bad.data.data(), bad.data.size());
        CHECK(!read_food_rollback(rb, out), "positive food rollback rejected");
    }
    // Truncated input safety
    {
        uint8_t tiny[2] = {1, 2};
        net::Reader r1(tiny, 2);
        ProgressMsg pm{};
        CHECK(!read_progress(r1, pm), "truncated progress rejected");
        net::Reader r2(tiny, 2);
        PvpHitMsg hm{};
        CHECK(!read_pvp_hit(r2, hm), "truncated pvp_hit rejected");
        net::Reader r3(tiny, 2);
        PvpKillMsg km{};
        CHECK(!read_pvp_kill(r3, km), "truncated pvp_kill rejected");
        net::Reader r4(tiny, 2);
        DraftApplyMsg dm{};
        CHECK(!read_draft_apply(r4, dm), "truncated draft_apply rejected");
        net::Reader r5(tiny, 2);
        FoodRollbackMsg fm{};
        CHECK(!read_food_rollback(r5, fm), "truncated food_rollback rejected");
    }
}

static void test_stage_tagged_payout_non_theft()
{
    printf("cell_rivals: stage-tagged draft payout non-theft (BUG-1552)\n");
    using namespace cell_rivals_logic;
    rivals::State st;
    st.config.draft_picks = 2;
    uint8_t ranks[rivals::kMaxPlayers] = {1, 2, 0, 0};
    bool present[rivals::kMaxPlayers] = {true, true, false, false};

    // Creature stage draft finishes while host is in Creature stage: Cell Rivals must NOT steal it!
    // GD-42 (BUG-1817): Creature->Tribe winner payout is capped at 150 Food (100 + 50 = 150).
    std::vector<rivals::Draft::Item> c_items = {{101, 1, "Bite L3"}, {102, 1, "Spit L3"}};
    CHECK(st.draft.start(rivals::Stage::Creature, 0, c_items, 2, ranks, present, 10.0), "Creature draft starts");
    int32_t pay = 0;
    CHECK(st.draft.pick(1, 101, &pay).empty() && pay == 100, "Creature draft pick 1 pays 100");
    CHECK(st.draft.pick(1, 102, &pay).empty() && pay == 50, "Creature draft pick 2 capped at 50 (150 total)");
    CHECK(!st.draft.active && st.draft.pending_payout[0] == 150 &&
              st.draft.pending_payout_stage[0] == rivals::Stage::Creature,
          "Creature payout tagged with Stage::Creature");
    CHECK(st.draft.take_pending_payout_for(rivals::Stage::Cell, 0) == 0,
          "Cell Rivals take_pending_payout_for(Stage::Cell) refuses Creature payout");
    CHECK(st.draft.pending_payout[0] == 150 && st.draft.pending_payout_stage[0] == rivals::Stage::Creature,
          "Creature payout remains intact for Tribe stage");
    CHECK(st.draft.take_pending_payout_for(rivals::Stage::Creature, 0) == 150,
          "Tribe stage claims Creature payout cleanly");
    CHECK(st.draft.take_pending_payout_for(rivals::Stage::Creature, 0) == 0, "Creature payout cleared once claimed");

    // Cell stage draft payout IS claimed by Stage::Cell
    uint8_t ranks_p1[rivals::kMaxPlayers] = {0, 1, 0, 0};
    auto cell_items = build_draft_items((uint16_t)((1u << 6) | (1u << 8)), 0);
    CHECK(st.draft.start(rivals::Stage::Cell, 1, cell_items, 2, ranks_p1, present, 20.0), "Cell draft starts for guest winner");
    CHECK(st.draft.pick(0, part_index_to_item_id(6), &pay).empty() && pay == 100, "host picks winner part 6");
    CHECK(st.draft.take_pending_payout_for(rivals::Stage::Creature, 1) == 0, "Creature refuses Cell payout");
    CHECK(st.draft.take_pending_payout_for(rivals::Stage::Cell, 1) == 100, "Cell claims Cell payout");
}

static void test_guest_wins_first_host_unlock()
{
    printf("cell_rivals: guest-wins-first host Cell->Creature unlock policy (BUG-1552)\n");
    using namespace cell_rivals_logic;
    // Only unlock on host, in Cell Rivals, AFTER race end handled, catch-up ended, draft ended, guest won, host < 1000
    CHECK(!should_unlock_host_stage_end(false, true, true, true, false, false, 1, 400, false), "guest never runs host unlock");
    CHECK(!should_unlock_host_stage_end(true, false, true, true, false, false, 1, 400, false), "inactive rivals never unlocks");
    CHECK(!should_unlock_host_stage_end(true, true, false, true, false, false, 1, 400, false), "waits for on_cell_race_end");
    CHECK(!should_unlock_host_stage_end(true, true, true, false, false, false, 1, 400, false), "waits for stage_finished");
    CHECK(!should_unlock_host_stage_end(true, true, true, true, true, false, 1, 400, false), "waits for catch-up to finish");
    CHECK(!should_unlock_host_stage_end(true, true, true, true, false, true, 1, 400, false), "waits for draft to finish");
    CHECK(!should_unlock_host_stage_end(true, true, true, true, false, false, 0, 400, false), "host-won race does not trigger");
    CHECK(!should_unlock_host_stage_end(true, true, true, true, false, false, 255, 400, false), "no winner does not trigger");
    CHECK(!should_unlock_host_stage_end(true, true, true, true, false, false, 1, 1000, false), "host already at 1000 skipped");
    CHECK(!should_unlock_host_stage_end(true, true, true, true, false, false, 1, 400, true), "one-shot guard prevents repeat");
    CHECK(should_unlock_host_stage_end(true, true, true, true, false, false, 1, 400, false),
          "guest winner + catch-up & draft done + host < 1000 unlocks host bar");
    CHECK(should_unlock_host_stage_end(true, true, true, true, false, false, 3, 0, false),
          "4p guest winner #3 + host at 0 unlocks host bar");
}

static void test_3p_4p_draft_filter_and_resolution()
{
    printf("cell_rivals: 3-4 player Cell draft filter & no-op pick prevention (BUG-1552)\n");
    using namespace cell_rivals_logic;
    // Winner P0 owns {0, 4, 6, 8}; P1 owns {0, 4}; P2 owns {0, 6}; P3 owns {0, 4, 6}
    uint16_t winner = (uint16_t)((1u << 0) | (1u << 4) | (1u << 6) | (1u << 8));
    uint16_t pickers[3] = {
        (uint16_t)((1u << 0) | (1u << 4)),
        (uint16_t)((1u << 0) | (1u << 6)),
        (uint16_t)((1u << 0) | (1u << 4) | (1u << 6)),
    };
    uint16_t mask = draft_missing_union_mask(winner, pickers, 3);
    CHECK(mask == ((1u << 4) | (1u << 6) | (1u << 8)), "union of missing excludes universally-owned part 0");

    auto items = build_draft_items_for_pickers(winner, pickers, 3);
    CHECK(items.size() == 3, "3 parts offered across 3 pickers");
    // Part 8 is missing on ALL 3 pickers -> prioritized first!
    CHECK(item_id_to_part_index(items[0].id) == 8, "universally-missing part 8 prioritized first");
    CHECK(item_id_to_part_index(items[1].id) == 4 && item_id_to_part_index(items[2].id) == 6,
          "remaining missing parts follow unlockable order");

    // When every picker already owns every winner part, draft list is empty (no pointless no-op draft)
    uint16_t all_owned[2] = {winner, (uint16_t)(winner | (1u << 9))};
    CHECK(draft_missing_union_mask(winner, all_owned, 2) == 0, "all pickers own all winner parts -> mask 0");
    CHECK(build_draft_items_for_pickers(winner, all_owned, 2).empty(), "empty draft when all pickers own all winner parts");
    CHECK(build_draft_items(winner, winner).empty(), "2-arg build_draft_items returns empty when common_mask covers winner");

    // Per-picker resolution prevents wasted no-op picks when picker clicks a part another picker lacked
    CHECK(picker_needs_part(pickers[0], 6) && !picker_needs_part(pickers[0], 4), "picker_needs_part checks ownership");
    CHECK(resolve_draft_pick(winner, pickers[0], 6) == 6, "P1 picking missing part 6 grants part 6");
    CHECK(resolve_draft_pick(winner, pickers[0], 4) == 6, "P1 picking already-owned part 4 substitutes first missing part 6");
    CHECK(resolve_draft_pick(winner, pickers[2], 4) == 8, "P3 picking already-owned part 4 substitutes only missing part 8");
    CHECK(resolve_draft_pick(winner, winner, 8) == -1, "picker owning all winner parts returns -1 (no-op skipped)");
}

static void test_poison_cloud_pvp_attribution()
{
    printf("cell_rivals: 3-4 player poison cloud owner flags & PvP attribution (BUG-1552)\n");
    using namespace cell_rivals_logic;
    // Flags round-trip for players 0..3 while preserving dying/dead/product/own bits (0..3)
    for (uint8_t owner = 0; owner < rivals::kMaxPlayers; owner++) {
        uint8_t base = 0x05u; // dying | product
        uint8_t fl = encode_cloud_owner_flags(base, owner);
        CHECK((fl & 0x0Fu) == base, "cloud owner encoding preserves low 4 state flags");
        uint8_t decoded = 255;
        CHECK(decode_cloud_owner_flags(fl, &decoded) && decoded == owner, "cloud owner decodes accurately");
    }
    // Legacy host without bit 4 set
    uint8_t legacy_owner = 99;
    CHECK(!decode_cloud_owner_flags(0x04u, &legacy_owner) && legacy_owner == 99, "legacy flags without bit 4 decode as unknown");

    // 3-4p Cell Rivals: P1 is at War with P2, Neutral with P0 (host)
    CHECK(!allow_poison_cloud_pvp(true, 1, true, 0, false, true, false),
          "neutral host P0 cloud blocked on P1 even though P1 is at war with P2");
    CHECK(allow_poison_cloud_pvp(true, 1, true, 2, true, true, false),
          "enemy P2 cloud allowed on P1 when at war");
    CHECK(!allow_poison_cloud_pvp(true, 1, true, 1, true, true, true),
          "own cloud never hurts self even if war flag true");
    CHECK(allow_poison_cloud_pvp(true, 1, false, 255, false, true, false),
          "legacy host without owner bits falls back to can_pvp_any");
    CHECK(!allow_poison_cloud_pvp(true, 1, false, 255, false, false, true),
          "legacy host with no wars blocks poison");
    // Together mode: follows together_allow
    CHECK(!allow_poison_cloud_pvp(false, 1, true, 0, true, true, false), "Together ff off blocks partner poison");
    CHECK(allow_poison_cloud_pvp(false, 1, true, 0, false, false, true), "Together ff on allows partner poison");
}

static void test_catchup_wscale_policy()
{
    printf("cell_rivals: catch-up wscale divergence & local pool hysteresis (BUG-1552 / BUG-1686)\n");
    using namespace cell_rivals_logic;
    // Extreme and 1-tier divergence: Spore scales ~3x per tier (0.5 -> 1.5 -> 5.0 -> 15.0);
    // BUG-1686 tightened divergence to >2.2x / <0.45x so a guest 1 full tier behind gets local-tier food/loot.
    CHECK(scale_diverged(15000.0f, 0.5f), "30,000x scale ratio triggers divergence");
    CHECK(scale_diverged(0.5f, 15000.0f), "1/30,000x scale ratio triggers divergence");
    CHECK(scale_diverged(1.5f, 0.5f), "1 growth tier apart (3.0x > 2.2x) triggers local tier pool (BUG-1686)");
    CHECK(scale_diverged(0.5f, 1.5f), "1 growth tier behind (0.33x < 0.45x) triggers local tier pool (BUG-1686)");
    CHECK(scale_diverged(5.0f, 0.5f), "2 growth tiers apart (10.0x) triggers divergence");
    CHECK(scale_diverged(0.5f, 5.0f), "2 growth tiers behind (0.10x) triggers divergence");
    CHECK(!scale_diverged(1.0f, 1.0f), "1x ratio is not diverged");
    CHECK(!scale_diverged(0.964f, 0.702f), "same-tier transition lag (1.37x) is not diverged");
    CHECK(!scale_diverged(2.2f, 1.0f), "exact 2.2x boundary is not diverged");
    CHECK(scale_diverged(2.3f, 1.0f), "above 2.2x is diverged");
    CHECK(!scale_diverged(0.45f, 1.0f), "exact 0.45x boundary is not diverged");
    CHECK(scale_diverged(0.44f, 1.0f), "below 0.45x is diverged");
    CHECK(!scale_diverged(0.0f, 1.0f) && !scale_diverged(1.0f, 0.0f), "zero scale does not trigger divergence");
    CHECK(!scale_diverged(std::numeric_limits<float>::quiet_NaN(), 1.0f), "NaN scale does not trigger divergence");

    // Hysteresis: enter at >2.2x / <0.45x, stay local in (1.5x, 2.2x], return to host pool at <=1.5x & >=0.67x
    CHECK(!should_use_local_pool(false, 15000.0f, 0.5f, false), "Together mode never switches to local pool");
    CHECK(should_use_local_pool(true, 1.5f, 0.5f, false), "1 tier apart (3x) enters local tier pool (BUG-1686)");
    CHECK(should_use_local_pool(true, 2.5f, 1.0f, false), "Rivals enters local pool past 2.2x divergence");
    CHECK(should_use_local_pool(true, 1.8f, 1.0f, true), "stays local at 1.8x (hysteresis)");
    CHECK(!should_use_local_pool(true, 1.8f, 1.0f, false), "does not enter local at 1.8x");
    CHECK(!should_use_local_pool(true, 1.5f, 1.0f, true), "rejoins host pool once converged to 1.5x");
    CHECK(should_use_local_pool(true, 0.55f, 1.0f, true), "stays local at 0.55x (hysteresis)");
    CHECK(!should_use_local_pool(true, 0.67f, 1.0f, true), "rejoins host pool once converged to 0.67x");

    // BUG-1686: FoodRollbackMsg preserves plant/meat diet flag (and defaults false for legacy 4-byte hosts)
    {
        net::Writer wp;
        write_food_rollback(wp, -20, true);
        net::Reader rp(wp.data.data(), wp.data.size());
        FoodRollbackMsg fm{};
        CHECK(read_food_rollback(rp, fm) && fm.delta == -20 && fm.plant, "plant food rollback preserves plant=true");

        net::Writer wlegacy;
        wlegacy.u32((uint32_t)-15);
        net::Reader rl(wlegacy.data.data(), wlegacy.data.size());
        FoodRollbackMsg fl{};
        CHECK(read_food_rollback(rl, fl) && fl.delta == -15 && !fl.plant, "legacy 4-byte rollback defaults plant=false");
    }
}

static void test_wscale_solo_safety_and_fluid_viewbox()
{
    printf("cell_rivals: wscale rival puppet collision guard & 0x00E4E384 fluid viewbox clamp (BUG-1568)\n");
    using namespace cell_rivals_logic;
    // Normal same-level (<= 2.2x) Cell Rivals War PvP remains allowed
    CHECK(!puppet_scale_collision_unsafe(true, true, false, true, 0.55f, 0.55f, 0.5f, 0.5f),
          "same-scale host puppet collision allowed");
    CHECK(!puppet_scale_collision_unsafe(true, true, false, true, 0.82f, 1.64f, 1.0f, 0.5f),
          "same-tier transition (2x) host puppet collision allowed");
    CHECK(puppet_scale_collision_unsafe(true, true, false, true, 0.82f, 2.46f, 1.5f, 0.5f),
          "1-tier-apart (3x > 2.2x) host puppet collision blocked as diverged (BUG-1686)");
    CHECK(puppet_scale_collision_unsafe(true, true, false, true, 0.82f, 3.2f, 2.0f, 0.5f),
          "diverged (4x > 2.2x) host puppet collision blocked (BUG-1686)");
    CHECK(puppet_scale_collision_unsafe(true, true, false, false, 0.82f, 0.273f, 0.5f, 1.5f),
          "1-tier-apart (0.33x < 0.45x) non-host guest puppet symmetrically blocked (BUG-1807 GD-05)");
    CHECK(!puppet_scale_collision_unsafe(true, true, false, false, 0.82f, 0.55f, 0.5f, 0.75f),
          "same-tier (0.67x) non-host guest puppet within size ratio allowed");

    // Fix OFF or Together mode never blocks
    CHECK(!puppet_scale_collision_unsafe(false, true, true, true, 0.55f, 500.0f, 15000.0f, 0.5f),
          "fix OFF disables puppet collision guard");
    CHECK(!puppet_scale_collision_unsafe(true, false, true, true, 0.55f, 500.0f, 15000.0f, 0.5f),
          "Together mode does not trigger Rivals puppet guard");

    // Diverged wscale / solo mode / giant puppet blocks collision
    CHECK(puppet_scale_collision_unsafe(true, true, true, true, 0.55f, 0.55f, 4.722f, 0.5f),
          "scale_solo blocks host puppet collision even if size already clamped");
    CHECK(puppet_scale_collision_unsafe(true, true, false, true, 0.55f, 1.0f, 4.722f, 0.5f),
          "diverged host_scale blocks host puppet collision before solo flips");
    CHECK(puppet_scale_collision_unsafe(true, true, false, false, 0.55f, 500.0f, 0.5f, 0.5f),
          "giant 500m non-host rival puppet blocked");
    CHECK(puppet_scale_collision_unsafe(true, true, false, false, 0.55f, 20.0f, 0.5f, 0.5f),
          "abs size > 15m rival puppet blocked");
    CHECK(puppet_scale_collision_unsafe(true, true, false, false, 0.55f, 5.0f, 0.5f, 0.5f),
          "size ratio > 8x rival puppet blocked");
    CHECK(puppet_scale_collision_unsafe(true, true, false, false, 0.83f, 0.05f, 0.5f, 0.5f),
          "size ratio < 0.125x microscopic rival puppet blocked");
    CHECK(puppet_scale_collision_unsafe(true, true, false, false, 0.55f, std::numeric_limits<float>::quiet_NaN(), 0.5f, 0.5f),
          "NaN puppet size blocked");

    // Clamping over-scaled puppet size
    CHECK(std::fabs(clamp_puppet_size_for_scale(0.55f, 500.0f) - 4.4f) < 1e-4f,
          "500m puppet clamped to 8x own_size (4.4m)");
    CHECK(std::fabs(clamp_puppet_size_for_scale(3.0f, 500.0f) - 15.0f) < 1e-4f,
          "large own_size still capped at kPuppetCollisionMaxAbsSize (15m)");
    CHECK(std::fabs(clamp_puppet_size_for_scale(0.55f, 0.55f) - 0.55f) < 1e-5f,
          "normal puppet size unchanged by clamp");

    // 0x00E4E384 fluid viewbox float32 rounding overflow clamp
    auto make_box = [](float cx, float cy, float& x0, float& x1, float& y0, float& y1) {
        x0 = cx - 10.0f;
        x1 = cx + 10.0f;
        y0 = cy - 7.5f;
        y1 = cy + 7.5f;
    };
    auto grid_cells = [](float x0, float x1, float y0, float y1) {
        const float eps = 1.52587890625e-5f;
        int rx = (int)std::ceil((x1 - x0) * 0.05000000074505806f - eps);
        int ry = (int)std::ceil((y1 - y0) * 0.06666667014360428f - eps);
        return (2 * rx + 1) * (2 * ry + 1);
    };

    // Normal coordinates untouched
    {
        float x0, x1, y0, y1;
        make_box(60.3f, 217.9f, x0, x1, y0, y1);
        CHECK(!sanitize_fluid_viewbox(x0, x1, y0, y1), "normal coords (60.3, 217.9) untouched");
        CHECK(grid_cells(x0, x1, y0, y1) == 9, "normal coords yield 9 grid cells");
    }
    // Exact crash coordinates from campaign_rivals (8187.9, 10249.0): raw overflows to 15 cells, sanitized stays <= 9
    {
        float x0, x1, y0, y1;
        make_box(8187.9f, 10249.0f, x0, x1, y0, y1);
        CHECK(grid_cells(x0, x1, y0, y1) == 15, "raw (8187.9, 10249.0) reproduces 15-cell overflow (0x0F)");
        CHECK(sanitize_fluid_viewbox(x0, x1, y0, y1), "sanitize clamps (8187.9, 10249.0)");
        CHECK((x1 - x0) <= 20.0f && (y1 - y0) <= 15.0f, "sanitized spans <= 20x15");
        CHECK(grid_cells(x0, x1, y0, y1) == 9, "sanitized (8187.9, 10249.0) fits 9-int stack buffer");
    }
    // Y-axis overflow near 4096 and extreme coordinates (1e6, -1e6)
    {
        float x0, x1, y0, y1;
        make_box(100.0f, 4088.7f, x0, x1, y0, y1);
        CHECK(grid_cells(x0, x1, y0, y1) == 15, "raw Y=4088.7 overflows to 15 cells");
        CHECK(sanitize_fluid_viewbox(x0, x1, y0, y1), "sanitize clamps Y=4088.7");
        CHECK(grid_cells(x0, x1, y0, y1) == 9, "sanitized Y=4088.7 fits 9 cells");
    }
    {
        float x0, x1, y0, y1;
        make_box(1000000.0f, -1000000.0f, x0, x1, y0, y1);
        sanitize_fluid_viewbox(x0, x1, y0, y1);
        CHECK((x1 - x0) <= 20.0f && (y1 - y0) <= 15.0f && grid_cells(x0, x1, y0, y1) <= 9,
              "extreme 1e6 coordinates stay within 9 cells");
    }
    // Non-finite input safely returns false
    {
        float x0 = std::numeric_limits<float>::quiet_NaN(), x1 = 10.0f, y0 = 0.0f, y1 = 15.0f;
        CHECK(!sanitize_fluid_viewbox(x0, x1, y0, y1), "NaN viewbox safely ignored");
    }
}

static void test_rivals_food_ack()
{
    using namespace cell_rivals_logic;
    RollbackTracker tracker;
    CHECK(tracker.accept(0, 5.0) && tracker.supports_ack, "BUG-1907: zero receipt advertises support");
    tracker.sent(8, 6.0, 30000);
    CHECK(!tracker.accept(0, 6.1), "BUG-1907: a crossing progress report cannot finish the race");
    tracker.sent(9, 6.2, 30000);
    CHECK(!tracker.accept(8, 6.3), "BUG-1907: a partial rollback cannot restore the disputed food");
    CHECK(tracker.accept(9, 6.4) && tracker.accept(9, 7.0), "BUG-1907: resume normal progress on the latest receipt");
    tracker.sent(10, 8.0, 30000);
    CHECK(tracker.accept(std::nullopt, 8.2) && !tracker.supports_ack,
          "BUG-1907: legacy clients can continue reporting without a receipt");
    tracker.sent(11, 9.0, 30000);
    CHECK(!tracker.accept(9, 24.0) && !tracker.accept(9, 38.0) && !tracker.accept(9, 39.0),
          "BUG-1915: keep crossed reports out for the entire session timeout");
    CHECK(tracker.accept(9, 39.1), "BUG-1907: a discarded step cannot block future progress forever");
    tracker.sent(11, 40.0, 60000);
    CHECK(!tracker.accept(9, 90.0) && tracker.accept(11, 90.1), "BUG-1915: loading can extend the timeout");

    RollbackTracker live;
    CHECK(!live.observe_world(14) && live.accept(0, 1.), "BUG-1916: first report opens a guest world");
    live.sent(10, 2., 30000);
    CHECK(!live.observe_world(14) && !live.accept(0, 77.), "BUG-1916: timeout alone cannot award a disputed finish");
    CHECK(live.accept(10, 78.), "BUG-1916: the late applied correction releases progress");
    live.sent(11, 79., 30000);
    CHECK(live.observe_world(15) && live.accept(0, 80.), "BUG-1917: a real reload releases the old wait");
    live.sent(12, 81., 30000);
    CHECK(!live.accept(0, 260.), "BUG-1916: world-tagged rollback still holds across long stalls");
    CHECK(live.accept(0, 262.), "bounded ceiling prevents permanent SK_PROGRESS freeze on dropped rollback");
    live.sent(13, 270., 30000);
    live = {};
    CHECK(!live.observe_world(15) && live.accept(0, 271.), "BUG-1917: a reused slot has no old receipt debt");

    net::Writer correction;
    write_food_rollback(correction, -6, true, 10, 14);
    net::Reader corrected(correction.data.data(), correction.data.size());
    FoodRollbackMsg old{};
    CHECK(read_food_rollback(corrected, old) && old.applies_to(14) && !old.applies_to(15) && old.delta == -6 &&
              old.plant && old.serial == 10 && !corrected.left(),
          "BUG-1917: only apply a tagged rollback in its original guest world");
    CHECK(FoodRollbackMsg{}.applies_to(15), "BUG-1917: old hosts can still send untagged rollbacks");

    PendingRollbacks pending;
    pending.push({-6, true, 12});
    int food = 1000, plant = 106;
    uint32_t receipt = 11;
    auto apply = [&](const FoodRollbackMsg& meal) {
        int adj = clamp_food_rollback(food, meal.delta);
        food += adj;
        if (meal.plant)
            plant += adj;
        receipt = meal.serial;
    };
    tracker.sent(12, 20.0, 10000);
    CHECK(!pending.empty() && !tracker.accept(receipt, 20.5), "BUG-1912: cancelled step leaves the meal pending");
    pending.drain(apply);
    pending.drain(apply);
    CHECK(pending.empty() && food == 994 && plant == 100 && !bar_is_full(food) && tracker.accept(receipt, 35.0),
          "BUG-1912: resume after 15 seconds with exactly one correction before reporting");
    pending.push({-1, true, 13});
    pending.push({-2, false, 14});
    pending.drain(apply);
    CHECK(food == 991 && plant == 99 && receipt == 14, "BUG-1912: resume two corrections in order");
    pending.push({-5, true, 15});
    pending.clear();
    pending.drain(apply);
    CHECK(food == 991 && plant == 99 && receipt == 14, "BUG-1912: discard an old world's corrections");

    for (uint32_t serial : {0u, 42u, UINT32_MAX}) {
        net::Writer w;
        write_food_rollback(w, -6, true, serial);
        net::Reader r(w.data.data(), w.data.size());
        FoodRollbackMsg fm{};
        CHECK(read_food_rollback(r, fm) && fm.serial == serial && fm.plant && fm.delta == -6 && !r.left(),
              "BUG-1907: old and extended rollbacks retain the meal and diet");
        CHECK(w.data.size() == (serial ? 9u : 5u), "BUG-1907: zero serial retains legacy wire layout");
    }
}

static void test_rejoin_progress_persistence()
{
    printf("cell_rivals: guest rejoin progress persistence & restore codec (BUG-1603)\n");
    using namespace cell_rivals_logic;
    CellProgressMemory mem;
    mem.remember("s:dave", 706, (uint16_t)((1u << 1) | (1u << 6)), 2);
    // Transient lower value from host save reload must NOT overwrite higher saved progress
    mem.remember("s:dave", 580, (uint16_t)(1u << 1), 0);
    const auto* e = mem.find("s:dave");
    CHECK(e != nullptr && e->food == 706 && e->parts_mask == ((1u << 1) | (1u << 6)) && e->kills == 2,
          "memory preserves max food, unioned parts_mask, and max kills");
    uint16_t kills = 0;
    mem.begin_report("s:dave", true, kills);
    CHECK(kills == 2, "BUG-1889: equal food and parts still restore host kill stats on first report");
    kills++;
    mem.begin_report("s:dave", false, kills);
    CHECK(kills == 3, "BUG-1889: next kill stacks and repeated reports do not replay the saved score");
    mem.remember("s:dave", 706, e->parts_mask, kills);
    kills = 1;
    mem.begin_report("s:dave", true, kills);
    CHECK(kills == 4, "BUG-1889: next connection includes kills earned before its first report");
    kills = 0;
    mem.begin_report("s:other", true, kills);
    CHECK(kills == 0, "BUG-1889: a different player in this slot starts at zero");

    RestoreProgressMsg late{220, 3, 100};
    CHECK(!late.needs_spent_restore(260, 5, 20), "BUG-1890: delayed restore cannot rewrite newer diet and spend");
    CHECK(late.needs_spent_restore(220, 5, 20), "BUG-1890: equal food still allows restoring lost spend");
    CHECK(!late.needs_spent_restore(220, 25, 20), "BUG-1890: preserve higher spend on an equal food total");
    CHECK(!late.needs_spent_restore(220, -20, std::nullopt), "BUG-1890: absent spend preserves editor refunds");

    SavedCellEntry saved{250, 1, 0, 100};
    ProgressMsg inherited{250, 80, 1, 35};
    CHECK(saved.restore_equal(true, inherited, -40, -40), "BUG-1910: equal food can mask a different diet");
    CHECK(saved.restore_equal(true, {250, 80, 1, 100}, 15, -40), "BUG-1910: equal diet can mask a lost refund");
    CHECK(!saved.restore_equal(false, inherited, 15, -40), "BUG-1910: later editor changes are legitimate");
    CHECK(!saved.restore_equal(true, inherited, std::nullopt, -40), "BUG-1910: no guessed spend on old reports");
    EqualRestore retry;
    CHECK(retry.needed(true, saved, inherited, 15, -40), "BUG-1919: start restoring inherited values");
    CHECK(retry.needed(false, saved, inherited, 15, -40), "BUG-1919: repeat until the correction arrives");
    CHECK(!retry.needed(false, saved, {250, 80, 1, 100}, -40, -40), "BUG-1919: saved values settle the attempt");
    CHECK(!retry.needed(false, saved, inherited, 15, -40), "BUG-1919: do not restore over later play");
    RollbackTracker reported;
    CHECK(!reported.observe_world(1) && !reported.observe_world(1), "BUG-1918: an editor keeps the same world");
    CHECK(retry.needed(reported.observe_world(2), saved, inherited, 15, -40),
          "BUG-1918: a loaded world starts a new comparison even after the first report");
    CHECK(!retry.needed(false, saved, inherited, 20, -40) && !retry.needed(false, saved, inherited, 15, -40),
          "BUG-1919: a new edit cancels the pending comparison");
    CHECK(retry.needed(true, saved, inherited, 15, -40) &&
              !retry.needed(false, saved, {256, 80, 1, 41}, 15, -40),
          "BUG-1919: a meal cancels the pending comparison");
    net::Writer expected;
    expected.u32(35);
    write_progress_spent(expected, 15);
    auto matches = [&](int food, int plant, int spend) {
        net::Reader r(expected.data.data(), expected.data.size());
        RestoreProgressMsg restore{250, 1, 100};
        return restore.matches_report(r, {food, 80, 1, plant}, spend);
    };
    CHECK(matches(250, 35, 15), "BUG-1910: accept the matching first report");
    CHECK(!matches(250, 35, -55) && !matches(250, 40, 15) && !matches(256, 35, 15),
          "BUG-1910: reject a stale reply after an edit, diet change or meal");
    expected.data.pop_back();
    CHECK(!matches(250, 35, 15), "BUG-1910: no restore with a truncated comparison");

    for (int32_t value : {-kMaxDna, -40, -1, 0, 1, kMaxDna}) {
        net::Writer w;
        write_progress_spent(w, value);
        w.f32(1.5f);
        net::Reader r(w.data.data(), w.data.size());
        CHECK(read_progress_spent(r) == value && r.f32() == 1.5f && !r.left(),
              "BUG-1903: signed editor results round-trip without shifting the following scale");
        net::Reader legacy(w.data.data(), w.data.size());
        int32_t sp = (int32_t)legacy.u32();
        CHECK((value < 0 ? sp < 0 : sp == value) && legacy.f32() == 1.5f,
              "BUG-1903: old clients ignore refunds and read positive spends and scale unchanged");
    }
    for (uint32_t invalid : {0xFFFFFFFFu, 0x80000000u, 0x80000001u + kMaxDna, (uint32_t)kMaxDna + 1}) {
        net::Writer w;
        w.u32(invalid);
        net::Reader r(w.data.data(), w.data.size());
        CHECK(!read_progress_spent(r) && r.ok(), "BUG-1903: missing and out-of-range spends are ignored");
    }
    net::Writer omitted;
    write_progress_spent(omitted, std::nullopt);
    net::Reader old(omitted.data.data(), omitted.data.size());
    CHECK(old.u32() == 0xFFFFFFFFu && !read_progress_spent(old) && old.ok(),
          "BUG-1903: an omitted spend keeps the legacy sentinel and absent trailing data is safe");

    // Higher progress updates cleanly and clamps to kCellFullFood (1000)
    mem.remember("s:dave", 1250, (uint16_t)(1u << 8), 3);
    e = mem.find("s:dave");
    CHECK(e != nullptr && e->food == kCellFullFood && e->parts_mask == ((1u << 1) | (1u << 6) | (1u << 8)) &&
              e->kills == 3,
          "memory clamps food to 1000 and merges newly unlocked parts");
    CHECK(mem.find("s:unknown") == nullptr && mem.find("") == nullptr, "missing/empty key returns nullptr");

    // Legitimate host food rollback lowers the saved floor without going below 0
    mem.apply_rollback("s:dave", 24);
    e = mem.find("s:dave");
    CHECK(e != nullptr && e->food == kCellFullFood - 24, "apply_rollback lowers saved food floor cleanly");
    mem.apply_rollback("s:dave", 5000);
    e = mem.find("s:dave");
    CHECK(e != nullptr && e->food == 0, "apply_rollback clamps at 0");

    // Wire codec round-trip & bounds validation
    net::Writer w;
    write_restore_progress(w, {834, (uint16_t)((1u << 2) | (1u << 7))});
    net::Reader r(w.data.data(), w.data.size());
    RestoreProgressMsg out{};
    CHECK(read_restore_progress(r, out) && out.food == 834 && out.parts_mask == ((1u << 2) | (1u << 7)),
          "restore_progress round-trips cleanly");

    net::Writer bad_w;
    bad_w.u32(1500); // > kCellFullFood
    bad_w.u16(0xFFFF);
    net::Reader bad_r(bad_w.data.data(), bad_w.data.size());
    CHECK(!read_restore_progress(bad_r, out), "out-of-range restore food rejected");
}

static void test_draft_payout_ledger_and_ack()
{
    printf("cell_rivals: draft payout ledger across disconnect/rejoin & ACK codec (EARLY-03)\n");
    using namespace cell_rivals_logic;
    DraftPayoutLedger ledger;
    ledger.add("key:bob", 75);
    CHECK(ledger.pending_for("key:bob") == 75, "payout stored by stable player_key");
    // BUG-1829: a valid wire amount is insufficient without a matching delivery.
    CHECK(!ledger.ack(1, "key:bob", 75) && ledger.pending_for("key:bob") == 75,
          "BUG-1829: an unsent payout cannot be acknowledged");
    CHECK(ledger.peek_delivery(1, "key:bob") == 75, "first delivery to slot 1 returns 75");
    ledger.mark_sent(1, "key:bob", 75);
    CHECK(ledger.peek_delivery(1, "key:bob") == 0, "does not spam on same connection before disconnect");
    CHECK(ledger.peek_delivery(2, "key:bob") == 0, "BUG-1829: only one delivery per winner at a time");

    // Bob disconnects before applying in Creature stage, then rejoins in slot 2
    ledger.on_slot_disconnect(1);
    CHECK(ledger.pending_for("key:bob") == 75, "payout preserved across disconnect without ACK");
    CHECK(!ledger.ack(1, "key:bob", 75), "BUG-1829: disconnected slot cannot acknowledge the old delivery");
    CHECK(ledger.peek_delivery(1, "key:carol") == 0, "new player Carol in slot 1 does not steal Bob's payout");
    CHECK(ledger.peek_delivery(2, "key:bob") == 75, "Bob rejoining in slot 2 receives full payout");
    ledger.mark_sent(2, "key:bob", 75);
    ledger.add("key:carol", 75);
    CHECK(!ledger.ack(2, "key:carol", 75) && ledger.pending_for("key:carol") == 75,
          "BUG-1829: another winner's equal payout cannot be claimed by the same slot");
    CHECK(!ledger.ack(1, "key:bob", 75) && !ledger.ack(255, "key:bob", 75),
          "BUG-1829: only the slot receiving the reissued payout can acknowledge it");
    for (int amount : {74, 76}) {
        CHECK(!ledger.ack(2, "key:bob", amount) && ledger.pending_for("key:bob") == 75,
              "BUG-1829: partial and excessive ACKs leave the exact payout pending");
    }

    // Bob applies in Creature stage and sends ACK
    CHECK(ledger.ack(2, "key:bob", 75) == 75, "ACK credits the exact host grant");
    CHECK(!ledger.ack(2, "key:bob", 75), "BUG-1829: duplicate ACK credits nothing");
    CHECK(ledger.pending_for("key:bob") == 0, "ledger cleared after ACK");
    ledger.on_slot_disconnect(2);
    CHECK(ledger.peek_delivery(2, "key:bob") == 0, "no duplicate payout on subsequent rejoin");
    ledger.mark_sent(2, "key:carol", 75);
    ledger.clear();
    ledger.add("key:carol", 75);
    CHECK(!ledger.ack(2, "key:carol", 75) && ledger.peek_delivery(2, "key:carol") == 75,
          "BUG-1829: session reset forgets deliveries even when slot and debt repeat");

    // Payout ACK wire codec round-trip & bounds
    net::Writer w;
    write_payout_ack(w, 75);
    net::Reader r(w.data.data(), w.data.size());
    uint32_t out = 0;
    CHECK(read_payout_ack(r, out) && out == 75, "payout_ack round-trips cleanly");

    net::Writer bad_zero;
    bad_zero.u32(0);
    net::Reader rz(bad_zero.data.data(), bad_zero.data.size());
    CHECK(!read_payout_ack(rz, out), "zero payout_ack rejected");

    net::Writer bad_hi;
    bad_hi.u32((uint32_t)kMaxDna + 1);
    net::Reader rh(bad_hi.data.data(), bad_hi.data.size());
    CHECK(!read_payout_ack(rh, out), "oversized payout_ack rejected");
}

static void test_pvp_hit_dmg_cap_and_warm_resume_tier()
{
    printf("cell_rivals: H13-4 read_pvp_hit dmg cap <= 10 & H3-2 warm resume tier divergence\n");
    using namespace cell_rivals_logic;

    // H13-4: dmg in 1..10 accepted, 0 and > 10 rejected
    {
        net::Writer w_ok;
        write_pvp_hit(w_ok, {0, 1, 10, 4});
        net::Reader r_ok(w_ok.data.data(), w_ok.data.size());
        PvpHitMsg out{};
        CHECK(read_pvp_hit(r_ok, out) && out.attacker == 0 && out.victim == 1 && out.dmg == 10,
              "H13-4: dmg=10 accepted");

        net::Writer w_zero;
        w_zero.u8(0);
        w_zero.u8(1);
        w_zero.u8(0);
        w_zero.u8(4);
        net::Reader r_zero(w_zero.data.data(), w_zero.data.size());
        CHECK(!read_pvp_hit(r_zero, out), "H13-4: dmg=0 rejected");

        net::Writer w_hi;
        w_hi.u8(0);
        w_hi.u8(1);
        w_hi.u8(11);
        w_hi.u8(4);
        net::Reader r_hi(w_hi.data.data(), w_hi.data.size());
        CHECK(!read_pvp_hit(r_hi, out), "H13-4: dmg=11 rejected");

        net::Writer w_max;
        w_max.u8(0);
        w_max.u8(1);
        w_max.u8(255);
        w_max.u8(4);
        net::Reader r_max(w_max.data.data(), w_max.data.size());
        CHECK(!read_pvp_hit(r_max, out), "H13-4: dmg=255 rejected");

        // Outbound clamping ensures high-damage war hits round-trip through read_pvp_hit
        CHECK(clamp_pvp_hit_dmg(0) == 1 && clamp_pvp_hit_dmg(-5) == 1, "clamp_pvp_hit_dmg floors at 1");
        CHECK(clamp_pvp_hit_dmg(7) == 7, "clamp_pvp_hit_dmg preserves in-range dmg");
        CHECK(clamp_pvp_hit_dmg(50) == kMaxPvpHitDmg && clamp_pvp_hit_dmg(255) == kMaxPvpHitDmg,
              "clamp_pvp_hit_dmg caps at kMaxPvpHitDmg");
        net::Writer w_clamped;
        write_pvp_hit(w_clamped, {0, 1, clamp_pvp_hit_dmg(50), 4});
        net::Reader r_clamped(w_clamped.data.data(), w_clamped.data.size());
        CHECK(read_pvp_hit(r_clamped, out) && out.dmg == kMaxPvpHitDmg,
              "clamped dmg=50 round-trips through read_pvp_hit");
    }

    // H3-2: HostLedger::validate refuses warm resume in Rivals when Cell food tier diverged by >= 2 levels
    {
        world_resume::HostLedger ledger;
        world_resume::HostEntry e;
        e.receipt = 0x123456789ABCDEF0ull;
        e.slot_key = "game0\\planet.spo";
        e.world_id = 0x11223344u;
        e.stage_epoch = 3;
        e.slot_mtime = 99999;
        e.save_gen = 1;
        e.food_total = 120; // tier 2
        e.transfer_world_id = 0xAABBCCDDu;
        ledger.record(e);

        world_resume::HostQuery q;
        q.enabled = true;
        q.mode = world_resume::kCellMode;
        q.slot_key = e.slot_key;
        q.world_id = e.world_id;
        q.stage_epoch = e.stage_epoch;
        q.slot_mtime = e.slot_mtime;
        q.save_gen = e.save_gen;
        q.save_in_flight = false;
        q.check_food_tier = true;
        q.cur_food_total = 250; // tier 3 (diff = 1 -> allowed)
        auto ok_res = ledger.validate(e.receipt, q);
        CHECK(ok_res.ok && ok_res.reason == world_resume::RejectReason::None,
              "H3-2: 1-tier food delta allows warm resume");

        q.cur_food_total = 550; // tier 6 (diff = 4 -> rejected)
        auto bad_res = ledger.validate(e.receipt, q);
        CHECK(!bad_res.ok && bad_res.reason == world_resume::RejectReason::TierDiverged,
              "H3-2: >=2-tier food delta rejects warm resume with TierDiverged");
    }
}

static void test_bug1807_rivals_gameplay()
{
    printf("cell_rivals: symmetric PvP scale guard (GD-05), meat kill-trade limiter & dedup (GD-24), Host unlock DNA cap (GD-53)\n");
    using namespace cell_rivals_logic;

    // GD-05: symmetric scale-divergence guard across Host<->Guest and Guest<->Guest
    CHECK(puppet_scale_collision_unsafe(true, true, false, false, 0.82f, 0.82f, 0.5f, 1.5f),
          "GD-05: Host at tier 2 (1.5) blocked from colliding with tier-1 Guest (0.5)");
    CHECK(puppet_scale_collision_unsafe(true, true, false, true, 0.82f, 0.82f, 1.5f, 0.5f),
          "GD-05: Guest at tier 1 (0.5) blocked from colliding with tier-2 Host (1.5)");
    CHECK(puppet_scale_collision_unsafe(true, true, false, false, 0.82f, 0.82f, 1.5f, 0.5f),
          "GD-05: Guest at tier 1 (0.5) blocked from colliding with tier-2 Guest (1.5)");
    CHECK(!puppet_scale_collision_unsafe(true, true, false, false, 0.82f, 0.82f, 0.8f, 0.5f),
          "GD-05: same-tier (1.6x) non-host rival collision allowed");
    CHECK(!puppet_scale_collision_unsafe(true, true, false, true, 0.82f, 0.82f, 0.5f, 0.8f),
          "GD-05: same-tier (0.625x) host rival collision allowed");

    CHECK(!pvp_scales_diverged(false, true, 1.5f, 0.5f), "GD-05: Together mode never triggers Rivals scale guard");
    CHECK(pvp_scales_diverged(true, true, 0.5f, 0.5f), "GD-05: active scale_solo pair blocks PvP");
    CHECK(pvp_scales_diverged(true, false, 1.5f, 0.5f), "GD-05: 3x scale gap blocks PvP");
    CHECK(pvp_scales_diverged(true, false, 0.5f, 1.5f), "GD-05: 0.33x scale gap symmetrically blocks PvP");
    CHECK(!pvp_scales_diverged(true, false, 0.8f, 0.5f), "GD-05: same-tier 1.6x allows PvP");
    // BUG-1830: both directions must use the same cutoff while the world scale changes.
    for (float ratio : {2.2f, std::nextafter(2.2f, 3.f), 2.21f, 2.3f}) {
        bool block = ratio > 2.2f;
        CHECK(pvp_scales_diverged(true, false, 1.f, ratio) == block &&
                  pvp_scales_diverged(true, false, ratio, 1.f) == block,
              "BUG-1830: both PvP hit directions agree at the growth threshold");
        CHECK(puppet_scale_collision_unsafe(true, true, false, false, 0.8f, 0.8f, ratio, 1.f) == block &&
                  puppet_scale_collision_unsafe(true, true, false, false, 0.8f, 0.8f, 1.f, ratio) == block,
              "BUG-1830: puppet collisions use the same cutoff as PvP hits");
    }

    CHECK(std::fabs(approx_scale_for_food(0) - 0.5f) < 1e-5f, "GD-05: food 0 -> 0.5");
    CHECK(std::fabs(approx_scale_for_food(99) - 0.5f) < 1e-5f, "GD-05: food 99 -> 0.5");
    CHECK(std::fabs(approx_scale_for_food(100) - 1.5f) < 1e-5f, "GD-05: food 100 -> 1.5");
    CHECK(std::fabs(approx_scale_for_food(199) - 1.5f) < 1e-5f, "GD-05: food 199 -> 1.5");
    CHECK(std::fabs(approx_scale_for_food(200) - 4.5f) < 1e-4f, "GD-05: food 200 -> 4.5");
    CHECK(std::fabs(approx_scale_for_food(-50) - 0.5f) < 1e-5f, "GD-05: negative food clamps to tier 0");
    CHECK(scale_diverged(approx_scale_for_food(150), approx_scale_for_food(60)),
          "GD-05: fallback food tier 2 (150) vs tier 1 (60) detects divergence");
    CHECK(approx_scale_for_food(900) == approx_scale_for_food(1000) &&
              approx_scale_for_food(900) == approx_scale_for_food(kMaxFood),
          "BUG-1830: the last growth tier spans food 900 through the full bar and beyond");
    CHECK(!pvp_scales_diverged(true, false, approx_scale_for_food(999), approx_scale_for_food(1000)) &&
              pvp_scales_diverged(true, false, approx_scale_for_food(899), approx_scale_for_food(1000)),
          "BUG-1830: a finisher shares a tier with a guest at 999 food but not at 899");

    CHECK(kPvpScaleHintCooldown == 15.0, "GD-05: scale hint cooldown is 15 s");
    CHECK(pvp_scale_hint_ready(10.0, 0.0), "GD-05: first scale hint fires immediately");
    CHECK(!pvp_scale_hint_ready(20.0, 10.0), "GD-05: scale hint throttled within 15 s");
    CHECK(!pvp_scale_hint_ready(24.9, 10.0), "GD-05: scale hint still throttled at 14.9 s");
    CHECK(pvp_scale_hint_ready(25.0, 10.0), "GD-05: scale hint fires again at 15 s");
    CHECK(!pvp_scale_hint_ready(std::numeric_limits<double>::quiet_NaN(), 10.0), "GD-05: NaN time suppresses hint");

    // GD-24: per-(killer, victim) PvP meat diminishing returns (3 -> 1 -> 0 within 60 s)
    {
        PvpMeatLimiter lim;
        CHECK(lim.chunks_for_kill(0, 1, 10.0) == 3, "GD-24: 1st kill drops 3 chunks");
        CHECK(lim.chunks_for_kill(0, 1, 25.0) == 1, "GD-24: 2nd kill within 60 s drops 1 chunk");
        CHECK(lim.chunks_for_kill(0, 1, 40.0) == 0, "GD-24: 3rd kill within 60 s drops 0 chunks");
        CHECK(lim.chunks_for_kill(0, 1, 55.0) == 0, "GD-24: 4th kill within 60 s drops 0 chunks");
        CHECK(lim.chunks_for_kill(0, 2, 40.0) == 3, "GD-24: different victim has independent counter");
        CHECK(lim.chunks_for_kill(1, 0, 40.0) == 3, "GD-24: reverse pair (victim->killer) is independent");
        // At t=70.0, t=10.0 expired (age=60) but 25, 40, 55 remain active -> still 0
        CHECK(lim.chunks_for_kill(0, 1, 70.0) == 0, "GD-24: still saturated while >=2 recent kills in window");
        // After full 60 s quiet window (t=135.0, all prior kills >= 65 s old) -> resets to 3 -> 1
        CHECK(lim.chunks_for_kill(0, 1, 135.0) == 3, "GD-24: full 60 s expiry resets back to 3 chunks");
        CHECK(lim.chunks_for_kill(0, 1, 150.0) == 1, "GD-24: 2nd kill in fresh window drops 1 chunk");
        // Invalid inputs
        CHECK(lim.chunks_for_kill(1, 1, 160.0) == 0, "GD-24: self-kill rejected");
        CHECK(lim.chunks_for_kill(4, 1, 160.0) == 0, "GD-24: out-of-range killer rejected");
        CHECK(lim.chunks_for_kill(0, 1, std::numeric_limits<double>::quiet_NaN()) == 0, "GD-24: NaN time rejected");
        lim.clear();
        CHECK(lim.chunks_for_kill(0, 1, 160.0) == 3, "GD-24: clear() resets limiter");

        CHECK(lim.chunks_for_kill(2, 0, 165.0, "A", "H") == 3, "BUG-1891: first kill drops three");
        CHECK(lim.chunks_for_kill(2, 0, 166.0, "B", "H") == 3, "BUG-1891: a new killer can reuse the slot");
        CHECK(lim.chunks_for_kill(3, 0, 167.0, "A", "H") == 1, "BUG-1891: moving slots keeps the penalty");
        CHECK(lim.chunks_for_kill(3, 1, 168.0, "A", "B") == 3, "BUG-1891: new victim gets a separate history");
        CHECK(lim.chunks_for_kill(3, 1, 169.0, "A", "C") == 3, "BUG-1891: a new victim can reuse the slot");
        CHECK(lim.chunks_for_kill(3, 2, 170.0, "A", "B") == 1, "BUG-1891: victim slot changes keep the penalty");
        CHECK(lim.chunks_for_kill(2, 3, 171.0, "B", "A") == 3, "BUG-1891: reverse direction is independent");
        CHECK(lim.chunks_for_kill(3, 2, 231.0, "A", "B") == 3 && lim.pairs.size() == 1,
              "BUG-1891: expire all idle identities when the last pair reaches 60 seconds");
    }

    // GD-24: shared-pool dedup for kSubPvpMeat relay
    CHECK(!should_relay_pvp_meat(3, 3, 1, 2, true, 0.5f, 0.5f, 0.5f),
          "GD-24: no relay when Host already spawned chunks in shared pool");
    CHECK(!should_relay_pvp_meat(3, 0, 2, 2, false, 0.5f, 0.5f, 0.5f),
          "GD-24: never relay meat to victim");
    CHECK(!should_relay_pvp_meat(3, 0, 0, 2, false, 0.5f, 0.5f, 0.5f),
          "GD-24: never relay meat to host slot 0");
    CHECK(!should_relay_pvp_meat(0, 0, 1, 2, false, 0.5f, 0.5f, 0.5f),
          "GD-24: 0 chunks never relayed");
    CHECK(should_relay_pvp_meat(3, 0, 1, 2, false, 0.5f, 0.5f, 0.5f),
          "GD-24: relay when Host is away/editor and guest scale matches kill");
    CHECK(!should_relay_pvp_meat(3, 0, 1, 2, false, 0.5f, 1.5f, 0.5f),
          "GD-24: no relay to scale-diverged guest when Host is away");
    CHECK(should_relay_pvp_meat(1, 0, 1, 2, true, 1.5f, 0.5f, 0.5f),
          "GD-24: relay when Host was scale-diverged from kill and spawned 0");
    CHECK(should_relay_pvp_meat(3, 3, 1, 2, true, 0.5f, 1.5f, 1.5f),
          "GD-24: relay to guest in diverged solo pool whose scale matches kill");
    CHECK(!should_relay_pvp_meat(3, 3, 1, 2, true, 0.5f, 1.5f, 0.5f),
          "GD-24: no relay to diverged guest whose scale does not match kill");

    // GD-53: losing-Host unlock to food=1000 absorbs unearned DNAForFood delta into spent ledger
    {
        int32_t sp = host_unlock_adjusted_spent(40, 100, 300);
        CHECK(sp == 240 && (300 - sp) == (100 - 40),
              "GD-53: normal Host unlock preserves exact spendable DNA budget (60)");

        int32_t sp_zero = host_unlock_adjusted_spent(0, 0, 300);
        CHECK(sp_zero == 300 && (300 - sp_zero) == 0,
              "GD-53: 0-food Host unlock grants 0 unearned spendable DNA");

        int32_t sp_sold = host_unlock_adjusted_spent(-15, 25, 300);
        CHECK(sp_sold == 260 && (300 - sp_sold) == (25 - (-15)),
              "GD-53: negative spent from sold starting parts preserves exact earned budget (40)");

        int32_t sp_over = host_unlock_adjusted_spent(120, 100, 300);
        CHECK(sp_over == 300 && (300 - sp_over) == 0,
              "GD-53: overspent Host caps adjusted spent at dna_after (budget 0, never negative)");

        CHECK(host_unlock_adjusted_spent(150, 300, 300) == 150,
              "GD-53: already-full Host spent is unchanged");
        CHECK(host_unlock_adjusted_spent(40, -1, 300) == 40,
              "GD-53: invalid dna_before leaves spent unchanged");
        CHECK(host_unlock_adjusted_spent(40, 300, 200) == 40,
              "GD-53: non-increasing DNA leaves spent unchanged");
    }
}

int main()
{
    test_progress_and_parts();
    test_unfinished_cell_exit();
    test_carryover_receipt();
    test_transition_wallet_and_exact_parts();
    test_reward_dispatch();
    test_cancelled_exact_restore();
    test_policy_gates();
    test_mixed_campaign();
    test_war_pvp_routing();
    test_meat_drop_and_scale();
    test_cell_part_draft_and_race_flow();
    test_wire_codecs();
    test_stage_tagged_payout_non_theft();
    test_guest_wins_first_host_unlock();
    test_3p_4p_draft_filter_and_resolution();
    test_poison_cloud_pvp_attribution();
    test_catchup_wscale_policy();
    test_wscale_solo_safety_and_fluid_viewbox();
    test_rivals_food_ack();
    test_rejoin_progress_persistence();
    test_draft_payout_ledger_and_ack();
    test_pvp_hit_dmg_cap_and_warm_resume_tier();
    test_bug1807_rivals_gameplay();
    // BUG-1706 (CELL-04, CELL-09): F9 privacy gate & omnivore rejoin plant food wire/memory preservation
    {
        using namespace cell_rivals_logic;
        CHECK(show_private_ui_fields(0, 0, false), "self sees own private fields");
        CHECK(show_private_ui_fields(0, 1, true), "ally sees allied private fields");
        CHECK(!show_private_ui_fields(0, 1, false), "non-ally rival hides exact food/DNA/parts");

        net::Writer pw;
        write_progress(pw, {400, 120, 0x0015u, 200});
        net::Reader pr(pw.data.data(), pw.data.size());
        ProgressMsg pout{};
        CHECK(read_progress(pr, pout) && pout.food == 400 && pout.plant == 200, "ProgressMsg round-trips plant");

        // Legacy peer omitting trailing plant byte still decodes cleanly with plant == -1
        net::Writer pw_old;
        pw_old.u32(400);
        pw_old.u32(120);
        pw_old.u16(0x0015u);
        net::Reader pr_old(pw_old.data.data(), pw_old.data.size());
        ProgressMsg pold{};
        CHECK(read_progress(pr_old, pold) && pold.food == 400 && pold.plant == -1, "legacy ProgressMsg compat");

        CellProgressMemory mem;
        mem.remember("omni", 400, 0x0015u, 2, 200);
        const auto* e = mem.find("omni");
        CHECK(e && e->food == 400 && e->plant == 200, "CellProgressMemory saves omnivore plant");
        mem.apply_rollback("omni", 25, true);
        e = mem.find("omni");
        CHECK(e && e->food == 375 && e->plant == 175, "rollback lowers plant food when plant chunk rolled back");

        net::Writer rw;
        write_restore_progress(rw, {e->food, e->parts_mask, e->plant});
        net::Reader rr(rw.data.data(), rw.data.size());
        RestoreProgressMsg rout{};
        CHECK(read_restore_progress(rr, rout) && rout.food == 375 && rout.plant == 175,
              "RestoreProgressMsg round-trips plant");
    }
    // BUG-1822 / BUG-1865: peer-needed Cell Rivals part fragments stay unmasked on Host & preserved on Guests
    {
        // True SporeApp.exe 0x01483DD8 slots: 9=Flagella, 7=Spike, 5=Poison
        uint16_t host_mask = (uint16_t)((1u << 9) | (1u << 7) | (1u << 5)); // Flagella + Spike + Poison
        uint16_t gmasks[4] = {0, (uint16_t)(1u << 9), (uint16_t)((1u << 9) | (1u << 7)), 0};
        bool present[4] = {false, true, true, false};
        bool reported[4] = {false, true, true, false};
        // Guest 1 lacks Spike (7) & Poison (5); Guest 2 lacks Poison (5); both have Flagella (9).
        uint16_t need = cell_rivals_logic::peer_needed_parts_mask(host_mask, gmasks, present, reported, 4);
        CHECK(need == (uint16_t)((1u << 7) | (1u << 5)), "BUG-1822: mask includes only Host parts missing on at least one Guest");
        // Host preserves Spike (7) & Poison (5) because Guests need them, not Flagella (9).
        CHECK(cell_rivals_logic::should_preserve_part_fragment(true, true, true, 7, need, host_mask),
              "BUG-1822: Host preserves Spike (7) needed by Guest 1");
        CHECK(!cell_rivals_logic::should_preserve_part_fragment(true, true, true, 9, need, host_mask),
              "BUG-1822: Host need not preserve Flagella (9) owned by all Guests");
        // BUG-1865: Guest with already-unlocked part (e.g. Flagella=9 or Spike=7) preserves shared fragment!
        CHECK(cell_rivals_logic::should_preserve_part_fragment(true, true, false, 9, 0, gmasks[1]),
              "BUG-1865: Guest owning Flagella (9) downgrades CollectPart to push");
        CHECK(!cell_rivals_logic::should_preserve_part_fragment(true, true, false, 7, 0, gmasks[1]),
              "BUG-1865: Guest lacking Spike (7) still collects fragment normally");
        CHECK(!cell_rivals_logic::should_preserve_part_fragment(true, false, false, 9, 0, gmasks[1]),
              "BUG-1865: Together mode does not block Guest CollectPart");
        CHECK(!cell_rivals_logic::should_preserve_part_fragment(false, true, false, 9, 0, gmasks[1]),
              "BUG-1865: cell.rivals_peer_parts off disables fragment preservation");
        // Once both Guests unlock Spike + Poison too, mask drops to 0.
        gmasks[1] = host_mask;
        gmasks[2] = host_mask;
        CHECK(cell_rivals_logic::peer_needed_parts_mask(host_mask, gmasks, present, reported, 4) == 0,
              "BUG-1822: mask becomes 0 once all connected Guests match Host parts");
        // Unreported connected Guest conservatively needs all parts Host has unlocked.
        reported[2] = false;
        CHECK(cell_rivals_logic::peer_needed_parts_mask(host_mask, gmasks, present, reported, 4) == host_mask,
              "BUG-1822: unreported Guest conservatively preserves all Host-unlocked part fragments");
        // No connected Guests -> 0.
        bool none_present[4] = {false, false, false, false};
        CHECK(cell_rivals_logic::peer_needed_parts_mask(host_mask, gmasks, none_present, reported, 4) == 0,
              "BUG-1822: no connected Guests -> 0");
    }
    // Pass 2C #7: Exact rejoin restore lowers food and re-locks Host-only parts when trailing Guest rejoins ahead Host
    {
        using namespace cell_rivals_logic;
        SavedCellEntry saved{150, (uint16_t)(1u << 3), 1, 100}; // Guest had 150 food, 100 plant, Filter Mouth only
        ProgressMsg host_clone{600, 120, (uint16_t)((1u << 2) | (1u << 5) | (1u << 6)), 0};
        CHECK(rejoin_progress_differs(saved, host_clone, 100, 30),
              "Pass 2C #7: trailing Guest inheriting Host save differs in food/parts/plant/spent");

        ExactRejoinRestore ex;
        // First report on world 50 arms exact restore
        CHECK(ex.evaluate(true, true, 50u, saved, host_clone, 100, 30) && ex.active,
              "Pass 2C #7: arms exact restore when saved < reported and extra Host parts present");
        // Retries before Guest applies restore stay armed even if Guest eats 1 speck on spawn
        ProgressMsg ate_speck = host_clone;
        ate_speck.food = 605;
        CHECK(ex.evaluate(false, true, 50u, saved, ate_speck, 100, 30),
              "Pass 2C #7: stays armed until Guest actually applies saved state");
        // Intermediate report where food restored (150) but parts still not re-locked stays armed
        ProgressMsg partial{150, 50, host_clone.parts_mask, 100};
        CHECK(ex.evaluate(false, true, 50u, saved, partial, 30, 30),
              "Pass 2C #7: stays armed while Host-only parts still need re-locking");
        // Once Guest reports exact saved food, plant, spent, and parts, exact restore settles cleanly
        ProgressMsg restored{150, 50, saved.parts_mask, 100};
        CHECK(!ex.evaluate(false, true, 50u, saved, restored, 30, 30) && !ex.active,
              "Pass 2C #7: settles once Guest reports exact saved values");
        // Subsequent legitimate meal after settle does NOT re-trigger restore
        ProgressMsg next_meal{170, 55, saved.parts_mask, 100};
        CHECK(!ex.evaluate(false, true, 50u, saved, next_meal, 30, 30),
              "Pass 2C #7: post-restore meals are accepted normally");
        // Window expiry disarms restore cleanly (legacy guest fallback)
        CHECK(ex.evaluate(true, true, 51u, saved, host_clone, 100, 30),
              "Pass 2C #7: re-arms exact restore on a new loaded world");
        CHECK(!ex.evaluate(false, false, 51u, saved, host_clone, 100, 30) && !ex.active,
              "Pass 2C #7: expired rejoin window disarms restore");

        // Review #342 Defect #1: exact restore must NOT latch world when set_food_and_spent fails (!avatar())
        {
            RestoreProgressMsg rm{150, saved.parts_mask, 100};
            CHECK(exact_restore_needs_food(rm, host_clone, 30, true, 100),
                  "Pass 2C #7: lower food + plant + spent requires set_food_and_spent");
            CHECK(!should_latch_exact_restore_world(true, false),
                  "Pass 2C #7: failed set_food_and_spent (!avatar()) must leave world unlatched for retry");
            CHECK(should_latch_exact_restore_world(true, true),
                  "Pass 2C #7: successful set_food_and_spent latches world");
            // Parts-only exact restore does not need set_food_and_spent and latches immediately
            RestoreProgressMsg rm_parts_only{600, saved.parts_mask, 0};
            CHECK(!exact_restore_needs_food(rm_parts_only, host_clone, 100, true, 100),
                  "Pass 2C #7: matching food/plant/spent does not need set_food_and_spent");
            CHECK(should_latch_exact_restore_world(false, true),
                  "Pass 2C #7: parts-only exact restore latches world");
            // Plant-only mismatch requires set_food_and_spent even when food & spent match
            RestoreProgressMsg rm_plant_only{600, host_clone.parts_mask, 240};
            CHECK(exact_restore_needs_food(rm_plant_only, host_clone, std::nullopt, true, 100),
                  "Pass 2C #7: plant-only mismatch requires set_food_and_spent even without spent");
        }

        // Review #342 Defect #2: Host sends kRestoreFlagExact for plant-only mismatch when !saved_sp (equal==false)
        {
            SavedCellEntry saved_herb{300, (uint16_t)(1u << 3), 0, 240};
            ProgressMsg guest_carn{300, 50, (uint16_t)(1u << 3), 60};
            ExactRejoinRestore ex_plant;
            CHECK(ex_plant.evaluate(true, true, 77u, saved_herb, guest_carn, std::nullopt, std::nullopt),
                  "Pass 2C #7: plant-only mismatch with !saved_sp arms exact restore");
            CHECK(should_send_exact_restore_flag(true, 300, 300, 0, 0, false),
                  "Pass 2C #7: plant-only exact restore with !saved_sp (equal=false) sends kRestoreFlagExact");
            // Wire round-trip for plant-only exact restore (10 + 4 + 4 + 1 = 19 bytes; left()==5 after spent)
            net::Writer rw;
            write_restore_progress(rw, {300, (uint16_t)(1u << 3), 240});
            write_progress_spent(rw, std::nullopt);
            rw.u32(77u);
            rw.u8(kRestoreFlagExact);
            net::Reader rr(rw.data.data(), rw.data.size());
            RestoreProgressMsg parsed{};
            CHECK(read_restore_progress(rr, parsed) && parsed.food == 300 && parsed.plant == 240 &&
                      !read_progress_spent(rr).has_value() && rr.left() == 5 && rr.u32() == 77u &&
                      rr.left() == 1 && (rr.u8() & kRestoreFlagExact) != 0 && !rr.left(),
                  "Pass 2C #7: plant-only exact restore wire payload decodes cleanly with kRestoreFlagExact");
            // Preserve v0.8.11 wire compat for equal, higher-food, missing-parts, and non-exact cases
            CHECK(!should_send_exact_restore_flag(false, 150, 600, 0, (uint16_t)(1u << 2), false),
                  "Pass 2C #7: exact=false never sends kRestoreFlagExact");
            CHECK(!should_send_exact_restore_flag(true, 300, 300, 0, 0, true),
                  "Pass 2C #7: guarded equal=true keeps v0.8.11 8-byte equal suffix");
            CHECK(!should_send_exact_restore_flag(true, 400, 300, 0, 0, false),
                  "Pass 2C #7: higher saved food keeps v0.8.11 compat wire format");
            CHECK(!should_send_exact_restore_flag(true, 300, 300, (uint16_t)(1u << 5), 0, false),
                  "Pass 2C #7: missing-parts-only keeps v0.8.11 compat wire format");
            // Lower food or extra Host-only parts always send kRestoreFlagExact
            CHECK(should_send_exact_restore_flag(true, 150, 600, 0, 0, false),
                  "Pass 2C #7: lower saved food sends kRestoreFlagExact");
            CHECK(should_send_exact_restore_flag(true, 400, 300, 0, (uint16_t)(1u << 6), false),
                  "Pass 2C #7: extra Host-only parts always sends kRestoreFlagExact even when saved_food > report_food");
        }
    }
    // Pass 2C #8: Cell->Creature carryover (12 EP1 0x01485FE8 twins, DNA delta, wire codec, ledger across disconnect/draft)
    {
        using namespace cell_rivals_logic;
        CHECK(kCellToCreatureTwinCount == 12, "Pass 2C #8: exactly 12 Cell->Creature twin entries");
        // Guest owns Jaw(2) + Electric(6) + Eyes(11); currently unlocked from Host save: Filter(3) + Poison(5) + Electric(6)
        uint16_t guest_mask = (uint16_t)((1u << 2) | (1u << 6) | (1u << 11));
        // Twin indices in kCellToCreatureTwins: 0..2=Eyes(11), 3=Electric(6), 4=Poison(5), 10=Jaw(2), 11=Filter(3)
        uint16_t host_twin_bits = (uint16_t)((1u << 3) | (1u << 4) | (1u << 11));
        std::vector<uint32_t> to_unlock, to_lock;
        compute_creature_twin_deltas(guest_mask, host_twin_bits, to_unlock, to_lock);
        CHECK(to_unlock.size() == 4, "Pass 2C #8: unlocks 3 Eyes twins + Jaw twin (Electric already unlocked)");
        CHECK(to_lock.size() == 2, "Pass 2C #8: locks Host-only Poison + Filter Mouth twins");
        CHECK(to_unlock[0] == 0x02B3EDDBu && to_unlock[1] == 0x7E262CF0u && to_unlock[2] == 0xBE830BDEu &&
                  to_unlock[3] == 0xFE534766u,
              "Pass 2C #8: exact EP1 0x01485FE8 unlock instance IDs");
        CHECK(to_lock[0] == 0xB70894B6u && to_lock[1] == 0x3A3C49A5u,
              "Pass 2C #8: exact EP1 0x01485FE8 lock instance IDs");

        // Leftover Cell DNA carryover replaces Host leftover with Guest leftover
        int32_t delta = 0;
        float cre_dna = compute_carryover_creature_dna(120.f, 95, 70, &delta);
        CHECK(delta == 25 && std::fabs(cre_dna - 145.f) < 1e-4f, "Pass 2C #8: higher Guest leftover adds +25");
        cre_dna = compute_carryover_creature_dna(120.f, 20, 70, &delta);
        CHECK(delta == -50 && std::fabs(cre_dna - 70.f) < 1e-4f, "Pass 2C #8: lower Guest leftover subtracts 50");
        cre_dna = compute_carryover_creature_dna(30.f, 0, 100, &delta);
        CHECK(delta == -100 && std::fabs(cre_dna - 0.f) < 1e-4f, "Pass 2C #8: Creature DNA clamps at 0");

        // Wire codec round-trip & bounds
        net::Writer cw;
        write_cell_carryover(cw, {guest_mask, (uint16_t)((1u << 3) | (1u << 5)), 95, 70});
        net::Reader cr(cw.data.data(), cw.data.size());
        CellCarryoverMsg cm{};
        CHECK(read_cell_carryover(cr, cm) && cm.guest_parts_mask == guest_mask && cm.guest_leftover_dna == 95 &&
                  cm.host_leftover_dna == 70 && !cr.left(),
              "Pass 2C #8: CellCarryoverMsg round-trip");

        net::Writer aw;
        write_cell_carryover_ack(aw, -50);
        net::Reader ar(aw.data.data(), aw.data.size());
        int32_t ack_delta = 0;
        CHECK(read_cell_carryover_ack(ar, ack_delta) && ack_delta == -50, "Pass 2C #8: signed carryover ACK round-trip");

        // Carryover ledger preserves draft-won parts against stale SK_PROGRESS and survives disconnect/rejoin
        CellCarryoverLedger led;
        led.record_host((uint16_t)(1u << 2), 70);
        led.record_guest("k:bob", (uint16_t)(1u << 3), 95);
        led.add_guest_part("k:bob", 6); // Bob won Electric in Cell draft
        led.record_guest("k:bob", (uint16_t)(1u << 3), 95); // Stale SK_PROGRESS before draft apply
        CellCarryoverMsg out{};
        CHECK(led.peek_delivery(1, "k:bob", out) && out.guest_parts_mask == ((1u << 3) | (1u << 6)) &&
                  out.host_parts_mask == (1u << 2) && out.guest_leftover_dna == 95 && out.host_leftover_dna == 70,
              "Pass 2C #8: ledger preserves draft-won part across stale progress report");
        led.mark_sent(1, "k:bob");
        CHECK(!led.peek_delivery(1, "k:bob", out), "Pass 2C #8: no duplicate send on same connection");
        led.on_slot_disconnect(1);
        CHECK(led.peek_delivery(2, "k:bob", out), "Pass 2C #8: redelivers to rejoined slot after disconnect");
        led.mark_sent(2, "k:bob");
        CHECK(!led.ack(1, "k:bob") && led.ack(2, "k:bob") && !led.peek_delivery(2, "k:bob", out),
              "Pass 2C #8: exact-slot ACK clears carryover entry");
    }
    // Pass 2C P2 #4: Guest-vs-Guest poison-cloud kSubPvpKill accepted when Host is in Editor or scale-diverged
    {
        using namespace cell_rivals_logic;
        const uint16_t has_poison = (uint16_t)(1u << 5);
        const uint16_t no_poison = (uint16_t)(1u << 2);
        // Host in Cell Editor (!host_in_cell) + Poison cause + killer owns Poison -> allowed
        CHECK(allow_pvp_kill_away_poison(kPvpKillCausePoison, false, false, 1, 2, true, true, false, has_poison),
              "Pass 2C P2 #4: Guest-vs-Guest poison kill accepted while Host is in Editor");
        // Host in Cell but scale-diverged (g_solo) + Poison cause + killer owns Poison -> allowed
        CHECK(allow_pvp_kill_away_poison(kPvpKillCausePoison, true, true, 1, 2, true, true, false, has_poison),
              "Pass 2C P2 #4: Guest-vs-Guest poison kill accepted while Host is scale-diverged");
        // Host in Cell at matching scale -> must use Host's own cloud proximity check (not away bypass)
        CHECK(!allow_pvp_kill_away_poison(kPvpKillCausePoison, true, false, 1, 2, true, true, false, has_poison),
              "Pass 2C P2 #4: away bypass disabled when Host shares the Cell scale");
        // Direct (non-poison) cause rejected without recent_hit
        CHECK(!allow_pvp_kill_away_poison(kPvpKillCauseDirect, false, false, 1, 2, true, true, false, has_poison),
              "Pass 2C P2 #4: direct kill cannot bypass recent_hit check");
        // Anti-spoof: killer without Poison part (slot 5) rejected
        CHECK(!allow_pvp_kill_away_poison(kPvpKillCausePoison, false, false, 1, 2, true, true, false, no_poison),
              "Pass 2C P2 #4: killer without Poison slot 5 rejected");
        // Killer & victim scale-diverged from each other -> rejected
        CHECK(!allow_pvp_kill_away_poison(kPvpKillCausePoison, false, false, 1, 2, true, true, true, has_poison),
              "Pass 2C P2 #4: scale-diverged killer/victim pair rejected");
        // Self-kill or non-Cell participant -> rejected
        CHECK(!allow_pvp_kill_away_poison(kPvpKillCausePoison, false, false, 1, 1, true, true, false, has_poison),
              "Pass 2C P2 #4: self-kill rejected");
        CHECK(!allow_pvp_kill_away_poison(kPvpKillCausePoison, false, false, 1, 2, false, true, false, has_poison),
              "Pass 2C P2 #4: killer outside Cell rejected");
    }
    printf("cell_rivals_tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
