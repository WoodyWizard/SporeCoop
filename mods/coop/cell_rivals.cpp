// Cell stage Rivals mode (WP-R2 of 0.8.0, BUG-1546, docs/11-rivals.md 11.3.1, 11.5, 11.6).
// Per-player evolution bar & DNA, war-gated PvP bites with physical meat drops, Together-only KO/revive,
// no NPC diplomacy or influence, stage-end catch-up timer, and Cell part draft + escalating Creature DNA payout.
#include <cstdio>

#include "cellsync_internal.h"
#include "cell_rivals_logic.h"
#include "creature_rivals.h"
#include "i18n.h"
#include "notify.h"
#include "own_progress.h"
#include "rivals.h"
#include "settings.h"
#include "store.h"
#include "wire/rivals_faction.h"
#include "world_id.h"

namespace coop_core {
void feed(const std::string& s);
void dna_spend_sample();
void dna_spend_resync();
void dna_credit_guest_bonus(uint8_t pid, float amt);        // dna.cpp (BUG-1771 EARLY-01)
void dna_adjust_guest_own_wallet(uint8_t pid, float delta); // dna.cpp (Pass 3 CC-06)
uint32_t peer_mode(uint8_t id);
uint32_t host_save_known();
extern uint32_t g_mode, g_world;
}

namespace cellsync {

bool g_fix_cell_rivals = true;
COOP_FIX("rivals.cell", "BUG-1546", g_fix_cell_rivals,
         "cell: Rivals mode (per-player evolution bar and DNA, war-gated PvP bites with meat drops, no knockout/revive, catch-up timer and Cell part draft)");

bool g_fix_rivals_wscale_solo_safe = true;
COOP_FIX("cell.rivals_wscale_solo_safe", "BUG-1568", g_fix_rivals_wscale_solo_safe,
         "cell: skip over-scaled rival puppet collisions during Cell Rivals wscale divergence and clamp fluid grid viewbox float32 rounding overflow (0x00E4E384)");

// BUG-1603: persist each guest's Cell Rivals food & unlocked parts across disconnects/rejoins so rejoining guests do
// not lose their evolution bar progress back to the host's lower save state.
static bool g_fix_cell_rejoin_progress = true;
COOP_FIX("rivals.cell_rejoin_progress", "BUG-1603 BUG-1918 BUG-1919", g_fix_cell_rejoin_progress,
         "cell: remember each player's Cell Rivals food and unlocked parts across disconnects and restore on rejoin");

static bool g_fix_rivals_food_ack = true;
COOP_FIX("cell.rivals_food_ack", "BUG-1907 BUG-1912 BUG-1915 BUG-1916 BUG-1917", g_fix_rivals_food_ack,
         "cell: wait for rival meal rollbacks before accepting speculative race and rejoin progress");

// BUG-1822: in Cell Rivals on Host, keep spawning/preserving type-6 part fragments that any connected Guest
// still lacks even after Host unlocks those parts, and prevent Host from vacuuming Guest-needed fragments.
bool g_fix_rivals_peer_parts = true;
COOP_FIX("cell.rivals_peer_parts", "BUG-1822", g_fix_rivals_peer_parts,
         "cell: keep spawning and preserving Cell Rivals part fragments needed by connected Guests after Host unlocks them");

extern bool scale_solo_active();
extern float last_host_scale();
extern void note_avatar_hurt();
extern bool set_food_preserve_dna(int food);
extern bool cell_singletons_ready();

struct RivalPlayer {
    int32_t food = 0;
    int32_t dna = 0;
    uint16_t parts_mask = 0;
    uint16_t kills = 0;
    int32_t plant = -1; // BUG-1706: saved plant food for omnivore rejoin diet preservation
    std::optional<int32_t> spent; // BUG-1771 (EARLY-02): saved spent Cell DNA so rejoin does not refund spent DNA
    float scale = 0.f;  // BUG-1807 (GD-05): live world_scale reported by peer for symmetric scale guard
    bool reported = false;
    double prog_last_at = 0.0;
    double food_budget = 160.0;
    double parts_budget = 2.0;
    cell_rivals_logic::RollbackTracker rollback;
    cell_rivals_logic::EqualRestore equal_restore;
    cell_rivals_logic::ExactRejoinRestore exact_restore;
};

struct RivalsStats {
    uint32_t pvp_out = 0;
    uint32_t pvp_in = 0;
    uint32_t pvp_relayed = 0;
    uint32_t pvp_blocked = 0;
    uint32_t pvp_kills = 0;
    uint32_t meat_drops = 0;
    uint32_t meat_chunks = 0;
    uint32_t rollbacks_out = 0;
    uint32_t rollbacks_in = 0;
    uint32_t progress_tx = 0;
    uint32_t progress_rx = 0;
    uint32_t draft_starts = 0;
    uint32_t draft_unlocks_sent = 0;
    uint32_t draft_unlocks_applied = 0;
    uint32_t payouts_sent = 0;
    uint32_t payouts_applied = 0;
    uint32_t wscale_puppet_pairs_skipped = 0;
    uint32_t wscale_puppets_clamped = 0;
    uint32_t fluid_box_clamps = 0;
    uint32_t rejoin_restores_sent = 0;
    uint32_t rejoin_restores_applied = 0;
    uint32_t peer_part_masks = 0;
    uint32_t peer_part_vacuums_blocked = 0;
};

static RivalPlayer g_rp[rivals::kMaxPlayers];
static uint32_t g_rollback_serial = 0; // never reuse an outstanding serial when a player changes slots
static uint32_t g_applied_rollback = 0;
static cell_rivals_logic::PendingRollbacks g_pending_rollbacks;
static std::string g_slot_key[rivals::kMaxPlayers];
static double g_rejoin_window_until[rivals::kMaxPlayers] = {};
static double g_last_restore_tx[rivals::kMaxPlayers] = {};
static cell_rivals_logic::CellProgressMemory g_saved_prog;
static std::map<std::string, int32_t> g_saved_spent; // BUG-1771 (EARLY-02): persisted spent DNA per player key
static std::optional<int32_t> g_last_sent_spent;               // BUG-1771 (EARLY-02): guest last reported spent DNA
static float g_last_sent_scale = 0.f;                // BUG-1807 (GD-05): guest last reported world_scale
static RivalsStats g_rv;
static uint8_t g_overscaled_puppets_mask = 0;
static double g_last_prog_send = -100.0;
static cell_rivals_logic::ProgressMsg g_last_sent_prog{};
static bool g_sent_prog_once = false;
static double g_last_host_check = -100.0;
static bool g_host_prog_dirty[rivals::kMaxPlayers] = {};
static bool g_draft_started_for_race = false;
static bool g_race_end_handled = false;
static bool g_host_stage_end_unlocked = false;
static uint32_t g_meat_res_inst = 0;
static uint32_t g_meat_model_key[3] = {};
static uintptr_t a_CellCollect_rivals = 0;
static uintptr_t a_SyncCellCollectables = 0; // EP1 0x00E4FAA0: rebuild G+0x5164 cCollectableItems from S+0x34
static uintptr_t a_NounMgrGet = 0;
static uintptr_t a_NounMgrGetPlayer = 0;
static uintptr_t a_CollectIsUnlocked = 0;
static uintptr_t a_CollectUnlockPart = 0;
static uintptr_t a_CollectLockItem = 0;      // EP1 0x00596D70: cCollectableItems::LockItem(lo, hi)
static uintptr_t a_CollectClearNew = 0;      // EP1 0x005942E0: cCollectableItems::ClearNewFlags()
static uint32_t g_unlock_queue = 0;
static uint32_t g_relock_queue = 0;          // Pass 2C #7: Host-only parts to re-lock on exact rejoin restore
static bool g_unlock_scheduled = false;
static cell_rivals_logic::CreatureTransition g_transition;
static uint32_t g_transition_ticket = 0; // Never reset on a session or world boundary.
static cell_rivals_logic::DraftPayoutLedger g_payout_ledger;
// Pass 2C #8: Persist per-player final Cell parts_mask & leftover Cell DNA across Cell -> Creature.
static cell_rivals_logic::CellCarryoverLedger g_carryover_ledger;
static bool g_carryover_pending = false;
static bool g_carryover_applied = false;
static cell_rivals_logic::CellCarryoverMsg g_carryover_msg{};
static double g_war_pvp_last_hit[rivals::kMaxPlayers] = {};
static double g_last_pvp_hit_to[rivals::kMaxPlayers][rivals::kMaxPlayers] = {}; // host: [killer][victim] last valid hit time
static double g_last_pvp_kill_at[rivals::kMaxPlayers] = {};                     // host: per-victim kill rate limit
static cell_logic::HostPvpCooldown g_rivals_host_pvp_cd; // BUG-1705 (CELL-03): Host per-(from, victim) cooldown
static cell_rivals_logic::PvpMeatLimiter g_pvp_meat_limiter; // BUG-1807 (GD-24): per-(killer, victim) meat drop diminishing returns
static double g_last_war_hint_at = 0.0;
static double g_last_scale_hint_at = 0.0; // BUG-1807 (GD-05): throttled scale-divergence PvP HUD hint

// Pass 3 (CC-04 / PRB-08): defer Present()-originated PvP damage and physical meat spawns onto run_outside_frame.
// Use game::stage_epoch(modes::kCell) (game::world_epoch() only increments in Creature stage).
struct DeferredPvpHit {
    uint8_t attacker = 0;
    uint8_t dmg = 0;
    uint8_t type = 0;
    uint32_t cell_epoch = 0;
    uint32_t gen = 0;
};
struct DeferredMeatDrop {
    net::Vec3 pos{};
    int victim_level = 0;
    bool guest_local = false;
    int max_chunks = 0;
    uint32_t cell_epoch = 0;
    uint32_t gen = 0;
};
static std::vector<DeferredPvpHit> g_deferred_pvp_hits;
static bool g_deferred_pvp_scheduled = false;
static std::vector<DeferredMeatDrop> g_deferred_meat_drops;
static bool g_deferred_meat_scheduled = false;
static uint32_t g_deferred_gen = 1;

static void rivals_reset_world(bool clear_payouts)
{
    for (int i = 0; i < rivals::kMaxPlayers; i++) {
        g_rp[i] = RivalPlayer{};
        g_slot_key[i].clear();
        g_rejoin_window_until[i] = 0.0;
        g_last_restore_tx[i] = -100.0;
        g_host_prog_dirty[i] = false;
        g_war_pvp_last_hit[i] = 0.0;
        g_last_pvp_kill_at[i] = 0.0;
        for (int j = 0; j < rivals::kMaxPlayers; j++)
            g_last_pvp_hit_to[i][j] = 0.0;
    }
    g_rivals_host_pvp_cd.clear();
    g_pvp_meat_limiter.clear();
    g_saved_prog.clear();
    g_saved_spent.clear();
    g_last_sent_spent.reset();
    g_applied_rollback = 0;
    g_pending_rollbacks.clear();
    g_last_sent_scale = 0.f;
    g_last_prog_send = -100.0;
    g_last_sent_prog = {};
    g_sent_prog_once = false;
    g_last_host_check = -100.0;
    g_draft_started_for_race = false;
    g_race_end_handled = false;
    g_host_stage_end_unlocked = false;
    g_meat_res_inst = 0;
    g_meat_model_key[0] = g_meat_model_key[1] = g_meat_model_key[2] = 0;
    g_unlock_queue = 0;
    g_relock_queue = 0;
    g_unlock_scheduled = false;
    g_overscaled_puppets_mask = 0;
    g_last_war_hint_at = 0.0;
    g_last_scale_hint_at = 0.0;
    ++g_deferred_gen;
    g_deferred_pvp_hits.clear();
    g_deferred_pvp_scheduled = false;
    g_deferred_meat_drops.clear();
    g_deferred_meat_scheduled = false;
    g_transition.cancel_tasks();
    if (clear_payouts) {
        g_transition = {};
        g_payout_ledger.clear();
        g_carryover_ledger.clear();
        g_carryover_pending = false;
        g_carryover_applied = false;
        g_carryover_msg = {};
    }
}

static void rivals_reset_session()
{
    rivals_reset_world(true);
}

SESSION_STATE(
    "cell.rivals", nullptr, [] { rivals_reset_session(); },
    []() -> size_t {
        size_t n = (g_draft_started_for_race ? 1 : 0) + (g_race_end_handled ? 1 : 0) +
                   (g_host_stage_end_unlocked ? 1 : 0) + (g_unlock_queue ? 1 : 0) + (g_relock_queue ? 1 : 0) +
                   (g_transition.reward.queued > 0) + (g_carryover_pending ? 1 : 0) + (g_transition.world != 0) +
                   (g_transition.payout_ack != 0) + g_transition.carryover_ack.has_value() +
                   g_saved_prog.by_key.size() + g_payout_ledger.by_key.size() + g_carryover_ledger.by_key.size() +
                   g_pending_rollbacks.size() + g_deferred_pvp_hits.size() + g_deferred_meat_drops.size();
        for (int i = 0; i < rivals::kMaxPlayers; i++)
            if (g_rp[i].reported)
                n++;
        return n;
    });

// The target and unpaid amounts survive world changes. Only posted work belongs to the open world.
LIFECYCLE_STATE("cell.rivals.tasks", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] { g_transition.cancel_tasks(); }, [] { return g_transition.held(); });

// EARLY-04: clear per-world Cell Rivals progress on genuine world/save change (world_id never fires on editor visits),
// while preserving earned Creature DNA draft payouts across the Cell -> Creature transition.
LIFECYCLE_HOOK("cell.rivals.world", lifecycle::kWorldChange, 0,
               [](const lifecycle::Ctx& c) {
                   rivals_reset_world(g_transition.discard_on_change(c.to_stage, game::mode_id() == modes::kMenu));
               }, false);

bool rivals_active()
{
    return g_fix_cell_rivals && C.sess && C.sess->connected() &&
           cell_rivals_logic::active_for_stage(rivals::active_in_mode(modes::kCell), rivals::current_stage());
}

int rivals_reported_food(uint8_t id)
{
    if (!rivals_active() || id >= rivals::kMaxPlayers || !g_rp[id].reported)
        return -1;
    return g_rp[id].food;
}

// BUG-1807 (GD-05): resolve a peer's Cell world_scale symmetrically on both Host and Guest.
// Prefers exact live world_scale (last_host_scale on Guest for Host, trailing SK_PROGRESS / SK_PVP_HIT float
// for other peers), and falls back to relative food-tier scale for 0.8.6..0.8.8.1 peers and 3-4p sibling guests.
static float peer_scale_for(int pid, float own_sc)
{
    if (pid < 0 || pid >= rivals::kMaxPlayers)
        return 0.f;
    if (C.sess && C.sess->connected() && pid == (int)C.sess->my_id())
        return own_sc;
    if (pid == 0 && is_guest()) {
        float hs = last_host_scale();
        if (std::isfinite(hs) && hs > 1e-6f)
            return hs;
    }
    if (std::isfinite(g_rp[pid].scale) && g_rp[pid].scale > 1e-6f)
        return g_rp[pid].scale;
    int peer_food = -1;
    if (is_host() && g_rp[pid].reported) {
        peer_food = g_rp[pid].food;
    } else {
        const auto& pr = rivals::race_state().players[pid];
        if (pr.present && std::isfinite(pr.extra) && pr.extra >= 0.f)
            peer_food = (int)std::lround(pr.extra);
    }
    int own_food = -1;
    if (peer_food >= 0 && food_total(own_food) && std::isfinite(own_sc) && own_sc > 1e-6f) {
        float pf = cell_rivals_logic::approx_scale_for_food(peer_food);
        float of = cell_rivals_logic::approx_scale_for_food(own_food);
        if (of > 1e-6f)
            return own_sc * (pf / of);
    }
    return 0.f;
}

static bool rivals_pair_scale_diverged(uint8_t a, uint8_t b, float a_scale_override = 0.f)
{
    if (!rivals_active() || !rivals::valid_player(a) || !rivals::valid_player(b) || a == b)
        return false;
    uint8_t me = (C.sess && C.sess->connected()) ? C.sess->my_id() : 0;
    float own_sc = world_scale();
    bool solo_pair = is_guest() && scale_solo_active() && ((a == 0 && b == me) || (b == 0 && a == me));
    float sa = (std::isfinite(a_scale_override) && a_scale_override > 1e-6f) ? a_scale_override
                                                                             : peer_scale_for(a, own_sc);
    float sb = peer_scale_for(b, own_sc);
    if (!(sa > 1e-6f && sb > 1e-6f)) {
        auto food_of = [&](uint8_t pid) -> int {
            int f = -1;
            if (pid == me) {
                if (food_total(f))
                    return f;
            }
            if (is_host() && g_rp[pid].reported)
                return g_rp[pid].food;
            const auto& pr = rivals::race_state().players[pid];
            if (pr.present && std::isfinite(pr.extra) && pr.extra >= 0.f)
                return (int)std::lround(pr.extra);
            return -1;
        };
        int fa = food_of(a), fb = food_of(b);
        if (fa >= 0 && fb >= 0) {
            sa = cell_rivals_logic::approx_scale_for_food(fa);
            sb = cell_rivals_logic::approx_scale_for_food(fb);
        }
    }
    return cell_rivals_logic::pvp_scales_diverged(true, solo_pair, sa, sb);
}

bool rivals_peer_scale_diverged(uint8_t peer_id, float peer_scale_override = 0.f)
{
    if (!rivals_active() || !C.sess || !C.sess->connected())
        return false;
    return rivals_pair_scale_diverged(peer_id, C.sess->my_id(), peer_scale_override);
}

// BUG-1807 (GD-05): rate-limited localized HUD hint when PvP is disabled across diverged growth tiers.
void rivals_hint_scale_diverged(int target_id)
{
    if (!rivals_active() || !in_cell() || !C.sess || !C.sess->connected() || !H)
        return;
    uint8_t me = C.sess->my_id();
    if (target_id < 0 || target_id >= rivals::kMaxPlayers || target_id == (int)me)
        return;
    double now = H->time_seconds();
    if (!cell_rivals_logic::pvp_scale_hint_ready(now, g_last_scale_hint_at))
        return;
    g_last_scale_hint_at = now;
    notify::show(i18n::tr("Cell Rivals: rivals are at different growth tiers - PvP is disabled until scales match"),
                 "info");
}

// BUG-1568 / BUG-1807 (GD-05): detect scale-diverged or over-scaled rival puppets symmetrically on both Host and Guest.
bool rivals_wscale_puppet_unsafe(uint8_t* pup)
{
    if (!g_fix_rivals_wscale_solo_safe || !rivals_active() || !in_cell() || !pup || !modes::cell_is_puppet(pup))
        return false;
    int owner = C.puppet_owner ? C.puppet_owner(pup) : -1;
    if (owner >= 0 && owner < 8 && (g_overscaled_puppets_mask & (uint8_t)(1u << owner)))
        return true;
    uint8_t* av = avatar();
    float own_sz = av ? F<float>(av, kSize) : 0.55f;
    float pup_sz = std::max(F<float>(pup, kSize), F<float>(pup, kTargetSize));
    float own_sc = world_scale();
    float peer_sc = peer_scale_for(owner, own_sc);
    return cell_rivals_logic::puppet_scale_collision_unsafe(true, true, scale_solo_active(), owner == 0, own_sz, pup_sz,
                                                            peer_sc, own_sc);
}

void rivals_clamp_overscaled_puppets()
{
    g_overscaled_puppets_mask = 0;
    if (!g_fix_rivals_wscale_solo_safe || !rivals_active() || !in_cell() || !C.puppets)
        return;
    uint8_t* av = avatar();
    if (!av)
        return;
    float own_sz = F<float>(av, kSize);
    float own_sc = world_scale();
    bool solo = scale_solo_active();
    for (auto& p : C.puppets()) {
        if (p.id < 0 || p.id >= 8 || !p.cell)
            continue;
        uint8_t* pup = (uint8_t*)p.cell;
        if (!modes::cell_is_puppet(pup))
            continue;
        float raw_sz = F<float>(pup, kSize);
        float raw_tsz = F<float>(pup, kTargetSize);
        float max_sz = std::max(raw_sz, raw_tsz);
        float peer_sc = peer_scale_for(p.id, own_sc);
        if (!cell_rivals_logic::puppet_scale_collision_unsafe(true, true, solo, p.id == 0, own_sz, max_sz, peer_sc,
                                                              own_sc))
            continue;
        g_overscaled_puppets_mask |= (uint8_t)(1u << p.id);
        float clamped_sz = cell_rivals_logic::clamp_puppet_size_for_scale(own_sz, raw_sz);
        float clamped_tsz = cell_rivals_logic::clamp_puppet_size_for_scale(own_sz, raw_tsz);
        if (clamped_sz != raw_sz || clamped_tsz != raw_tsz) {
            F<float>(pup, kSize) = clamped_sz;
            F<float>(pup, kTargetSize) = clamped_tsz;
            g_rv.wscale_puppets_clamped++;
        }
    }
}

void rivals_note_puppet_pair_skip() { g_rv.wscale_puppet_pairs_skipped++; }
void rivals_note_fluid_box_clamp() { g_rv.fluid_box_clamps++; }
void rivals_note_peer_part_masked() { g_rv.peer_part_masks++; }
void rivals_note_peer_part_vacuum_blocked() { g_rv.peer_part_vacuums_blocked++; }

uint16_t rivals_peer_needed_parts_mask()
{
    if (!g_fix_rivals_peer_parts || !rivals_active() || !is_host() || !in_cell() || !C.sess || !C.sess->connected())
        return 0;
    int* st = part_states();
    if (!st)
        return 0;
    uint16_t host_mask = cell_rivals_logic::mask_from_states(st);
    if (!host_mask)
        return 0;
    uint16_t guest_masks[rivals::kMaxPlayers] = {};
    bool guest_present[rivals::kMaxPlayers] = {};
    bool guest_reported[rivals::kMaxPlayers] = {};
    for (const auto& p : C.sess->players()) {
        if (p.id == 0 || p.id >= rivals::kMaxPlayers)
            continue;
        guest_present[p.id] = true;
        guest_reported[p.id] = g_rp[p.id].reported;
        guest_masks[p.id] = g_rp[p.id].parts_mask;
    }
    return cell_rivals_logic::peer_needed_parts_mask(host_mask, guest_masks, guest_present, guest_reported,
                                                     rivals::kMaxPlayers);
}

static std::string player_name(uint8_t id)
{
    if (C.sess) {
        std::string n = C.sess->name_of(id);
        if (!n.empty())
            return n;
    }
    return "P" + std::to_string(id);
}

static bool read_local_progress(cell_rivals_logic::ProgressMsg& out)
{
    if (!in_cell() || !S())
        return false;
    int food = 0;
    if (!food_total(food))
        return false;
    int dna = editor_budget();
    if (dna < 0)
        dna = 0;
    int* st = part_states();
    uint16_t mask = cell_rivals_logic::mask_from_states(st);
    out.food = std::clamp(food, 0, cell_rivals_logic::kMaxFood);
    out.dna = std::clamp(dna, 0, cell_rivals_logic::kMaxDna);
    out.parts_mask = mask;
    uint8_t* s = S();
    out.plant = s ? std::clamp(F<int32_t>(s, 0x20), 0, out.food) : -1;
    return true;
}

// Pass 2C #7: Verified EP1 SyncCellPartsToCollectables at VA 0x00E4FAA0 (custom EDI = cCollectableItems*,
// [esp+4] = int* S+0x34, plain ret 0x00E4FB84, caller pops 4 bytes).
// Prologue: 55 8B 6C 24 08 56 8B CF E8 73 7F 74 FF.
static uintptr_t resolve_sync_cell_collectables()
{
    if (!H)
        return 0;
    const uintptr_t a = H->rebase(0x00E4FAA0u);
    if (!a || !skg::readable((const void*)a, 13))
        return 0;
    static constexpr uint8_t kHead[13] = {0x55, 0x8B, 0x6C, 0x24, 0x08, 0x56, 0x8B, 0xCF, 0xE8, 0x73, 0x7F, 0x74, 0xFF};
    if (memcmp((const void*)a, kHead, sizeof kHead) != 0)
        return 0;
    return a;
}

static void call_rebuild_cell_collectables(uintptr_t fn, void* collectables, int* table)
{
    if (!fn || !collectables || !table)
        return;
#if defined(__i386__)
    uintptr_t f = fn;
    int* t = table;
    __asm__ volatile(
        "pushl %2\n\t"
        "call *%1\n\t"
        "addl $4, %%esp\n\t"
        : "+D"(collectables), "+a"(f), "+c"(t)
        :
        : "edx", "cc", "memory");
#else
    (void)fn;
    (void)collectables;
    (void)table;
#endif
}

// Pass 2C #8: Verified EP1 cCollectableItems::LockItem at VA 0x00596D70 (thiscall void(u32 lo, u32 hi) ret 8).
// Prologue: 56 8B F1 8D 44 24 08 50 8D 8E 00 4D 00 00.
static uintptr_t resolve_collect_lock_item()
{
    if (!H)
        return 0;
    const uintptr_t a = H->rebase(0x00596D70u);
    if (!a || !skg::readable((const void*)a, 14))
        return 0;
    static constexpr uint8_t kHead[14] = {0x56, 0x8B, 0xF1, 0x8D, 0x44, 0x24, 0x08, 0x50,
                                          0x8D, 0x8E, 0x00, 0x4D, 0x00, 0x00};
    if (memcmp((const void*)a, kHead, sizeof kHead) != 0)
        return 0;
    return a;
}

// Pass 2C #8: Verified EP1 cCollectableItems::ClearNewFlags at VA 0x005942E0 (thiscall void() ret 0).
// Prologue: 8B 91 04 4D 00 00 8B 02 85 C0.
static uintptr_t resolve_collect_clear_new()
{
    if (!H)
        return 0;
    const uintptr_t a = H->rebase(0x005942E0u);
    if (!a || !skg::readable((const void*)a, 10))
        return 0;
    static constexpr uint8_t kHead[10] = {0x8B, 0x91, 0x04, 0x4D, 0x00, 0x00, 0x8B, 0x02, 0x85, 0xC0};
    if (memcmp((const void*)a, kHead, sizeof kHead) != 0)
        return 0;
    return a;
}

// ---- Native Cell part unlock & exact-rejoin re-lock ----
static void unlock_cell_parts_task(void*)
{
    g_unlock_scheduled = false;
    uint32_t q = g_unlock_queue;
    uint32_t rq = g_relock_queue;
    if ((!q && !rq) || !in_cell())
        return;
    int* st = part_states();
    if (!st)
        return;
    g_unlock_queue = 0;
    g_relock_queue = 0;
    int relocked = 0;
    if (rq) {
        for (int i = 0; i < cell_rivals_logic::kCellParts; i++) {
            if ((rq & (1u << i)) == 0 || !cell_rivals_logic::is_valid_part_slot(i))
                continue;
            if ((q & (1u << i)) != 0)
                continue;
            if (st[i] != 0) {
                st[i] = 0;
                relocked++;
            }
        }
        if (relocked > 0) {
            uint8_t* g = G();
            void* collectables = (g && skg::readable(g + 0x5164, 4)) ? F<void*>(g, 0x5164) : nullptr;
            if (a_SyncCellCollectables && collectables)
                call_rebuild_cell_collectables(a_SyncCellCollectables, collectables, st);
            g_sent_prog_once = false;
            H->log(M, SK_INFO, "cell_rivals: re-locked %d Host-only Cell part(s) on rejoin (mask=0x%X)", relocked, rq);
        }
    }
    int unlocked = 0;
    std::string last_name;
    if (q && a_CellCollect_rivals) {
        for (int i = 0; i < cell_rivals_logic::kCellParts; i++) {
            if ((q & (1u << i)) == 0 || !cell_rivals_logic::is_valid_part_slot(i))
                continue;
            if (st[i] == 0) {
                skg::cdecl_call<void>(a_CellCollect_rivals, i);
                unlocked++;
                g_rv.draft_unlocks_applied++;
                last_name = cell_rivals_logic::part_desc(i).name;
            }
        }
    }
    if (unlocked > 0) {
        g_sent_prog_once = false;
        H->log(M, SK_INFO, "cell_rivals: unlocked %d draft Cell part(s) (mask=0x%X)", unlocked, q);
        // BUG-1691: personal local unlock toast -> local feed, not broadcast C.notice
        std::string msg = unlocked == 1
                              ? ("Draft copy unlocked: " + last_name)
                              : ("Draft unlocked " + std::to_string(unlocked) + " Cell parts");
        coop_core::feed(msg);
    }
}

static void queue_local_part_unlock(int part_idx)
{
    if (!cell_rivals_logic::is_valid_part_slot(part_idx))
        return;
    g_relock_queue &= ~(1u << part_idx);
    g_unlock_queue |= (1u << part_idx);
    if (!g_unlock_scheduled && in_cell() && H) {
        g_unlock_scheduled = true;
        H->run_outside_frame(unlock_cell_parts_task, nullptr);
    }
}

static void queue_local_part_relock(int part_idx)
{
    if (!cell_rivals_logic::is_valid_part_slot(part_idx))
        return;
    g_unlock_queue &= ~(1u << part_idx);
    g_relock_queue |= (1u << part_idx);
    if (!g_unlock_scheduled && in_cell() && H) {
        g_unlock_scheduled = true;
        H->run_outside_frame(unlock_cell_parts_task, nullptr);
    }
}

static bool shared_creature_pool()
{
    return !own_progress::active() && !creature_rivals::use_own_progress() &&
           settings::get(settings::kSharedDna) == own_progress::kShared;
}

// The current file can change after the last frame's PlayerState and before the task runs.
static uint32_t creature_save()
{
    const auto& id = world_id::tracker().cur;
    if (!H || !g_fix_cell_rivals || !id.save || id.mode != modes::kCreature ||
        coop_core::g_mode != id.mode || coop_core::g_world != id.save ||
        game::mode_id() != modes::kCreature || game::leaving_stage() || !game::avatar() ||
        game::cinematic_playing() || modes::current_world() != id.save)
        return 0;
    return id.save;
}

static bool guest_delivery_ready(uint32_t save)
{
    return is_guest() && g_transition.matches(save, own_world::peer_here(0)) && own_progress::guest_synced();
}

// A repeated delivery can arrive while the guest is in an editor or a different save.
// Keep receipts until both players are back, without applying the same grant again.
static void flush_transition_acks()
{
    if (g_transition.carryover_ack || g_transition.payout_ack)
        g_transition.flush_acks(guest_delivery_ready(creature_save()), [](uint8_t kind, const net::Writer& body) {
            return rivals::send_faction_to(0, rivals::Stage::Cell, kind, body);
        });
}

// Pass 2C #8: Apply exact Cell->Creature gVerbTable twin unlock/lock delta and leftover Cell DNA carryover
// outside the D3D9 frame on Guest entry into Creature stage.
static void apply_cell_carryover_task(void* ticket)
{
    if (!g_transition.carryover.begin(ticket) || !g_carryover_pending || g_carryover_applied ||
        !guest_delivery_ready(creature_save()))
        return;
    using namespace cell_rivals_logic;
    void* nm = a_NounMgrGet ? skg::cdecl_call<void*>(a_NounMgrGet) : nullptr;
    void* pl = (nm && a_NounMgrGetPlayer) ? skg::thiscall<void*>(a_NounMgrGetPlayer, nm) : nullptr;
    void* items = (pl && skg::readable((const char*)pl + 0x10E8, 4)) ? skg::field<void*>(pl, 0x10E8) : nullptr;

    size_t n_unlocked = 0, n_locked = 0;
    if (items && a_CollectIsUnlocked && a_CollectUnlockPart && a_CollectLockItem) {
        uint16_t cur_bits = 0;
        for (size_t i = 0; i < kCellToCreatureTwinCount; i++) {
            if (skg::thiscall<bool>(a_CollectIsUnlocked, items, kCellToCreatureTwins[i].creature_inst,
                                    kCreaturePartGroup))
                cur_bits |= (uint16_t)(1u << i);
        }
        std::vector<uint32_t> to_unlock, to_lock;
        compute_creature_twin_deltas(g_carryover_msg.guest_parts_mask, cur_bits, to_unlock, to_lock);
        for (uint32_t inst : to_unlock) {
            skg::thiscall<bool>(a_CollectUnlockPart, items, inst, kCreaturePartGroup, 0);
            n_unlocked++;
        }
        for (uint32_t inst : to_lock) {
            skg::thiscall<void>(a_CollectLockItem, items, inst, kCreaturePartGroup);
            n_locked++;
        }
        if ((n_unlocked > 0 || n_locked > 0) && a_CollectClearNew)
            skg::thiscall<void>(a_CollectClearNew, items);
    }

    int32_t dna_delta = 0;
    const float cur_dna = game::dna();
    // Pass 3 (CC-06): in Shared Pool Creature Together (all.shared_dna == 1), players share one pool;
    // personal Cell carryover DNA adjustments apply only in Own Wallet / Own Progress / Creature Rivals.
    if (!shared_creature_pool()) {
        const float want_dna = compute_carryover_creature_dna(cur_dna, g_carryover_msg.guest_leftover_dna,
                                                              g_carryover_msg.host_leftover_dna, &dna_delta);
        if (dna_delta != 0 && std::isfinite(want_dna))
            set_transition_dna(want_dna, coop_core::dna_spend_sample, game::dna_set_raw,
                               coop_core::dna_spend_resync);
    }

    g_carryover_applied = true;
    g_carryover_pending = false;
    g_transition.carryover_ack = dna_delta;
    flush_transition_acks();
    H->log(M, SK_INFO,
           "cell_rivals: applied Cell->Creature carryover: unlocked=%zu locked=%zu parts_mask=0x%04X dna=%.0f->%.0f (%+d)",
           n_unlocked, n_locked, (unsigned)g_carryover_msg.guest_parts_mask, cur_dna, game::dna(), (int)dna_delta);
}

// ---- Physical meat drop on rival kill (host-authoritative) ----
static void cache_meat_resource()
{
    if (g_meat_res_inst != 0 || !in_cell())
        return;
    for_each_cell([&](uint8_t* c, uint32_t) {
        if (g_meat_res_inst != 0)
            return;
        if (modes::cell_is_puppet(c) || F<uint8_t>(c, kDead) || F<uint8_t>(c, kDying))
            return;
        if (strcmp(kind_of(c), "meat") != 0)
            return;
        void* ref = F<void*>(c, kRes);
        if (!ref)
            return;
        uint32_t inst = *(uint32_t*)ref;
        if (!inst)
            return;
        g_meat_res_inst = inst;
        memcpy(g_meat_model_key, c + kModelKey, sizeof g_meat_model_key);
    });
}

static int drop_rival_meat_pool(const net::Vec3& pos, int victim_level, bool guest_local,
                                int max_chunks = cell_rivals_logic::kPvpMeatChunks)
{
    int count = std::clamp(max_chunks, 0, cell_rivals_logic::kPvpMeatChunks);
    if (count <= 0 || !in_cell() || !avatar() || !fg_query())
        return 0;
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return 0;
    cache_meat_resource();
    int lvl = cell_rivals_logic::meat_drop_level(victim_level);
    int spawned = 0;
    uint32_t spawned_ids[16] = {};
    double now = H->time_seconds();

    if (g_meat_res_inst != 0 && a_RefCreate && a_Serializer) {
        cell_rivals_logic::MeatSpot spots[cell_rivals_logic::kPvpMeatChunks];
        cell_rivals_logic::meat_drop_spots(count, cell_rivals_logic::kMeatDropRadius, spots);
        for (int i = 0; i < count; i++) {
            void* ref = skg::cdecl_call<void*>(a_RefCreate, g_meat_res_inst, (void*)a_Serializer);
            if (!ref)
                continue;
            net::Vec3 p{pos.x + spots[i].dx, pos.y + spots[i].dy, pos.z};
            uint32_t idx = modes::cell_create(p, ref, lvl, g_meat_model_key, nullptr);
            if (uint8_t* mc = idx ? modes::cell_at(idx) : nullptr) {
                F<float>(mc, kVel) = spots[i].vx;
                F<float>(mc, kVel + 4) = spots[i].vy;
                g_loot_recent.push_back({idx, now});
                while (g_loot_recent.size() > 64)
                    g_loot_recent.pop_front();
                g_n.loot_cells++;
                if (spawned < 16)
                    spawned_ids[spawned] = idx;
                spawned++;
            }
        }
    } else if (o_SpawnLoot && a_GetData) {
        // Fallback if no live meat cell was seen in the pool yet: borrow a foreground creature's loot table
        uint8_t* donor = nullptr;
        for_each_cell([&](uint8_t* c, uint32_t) {
            if (!donor && !modes::cell_is_puppet(c) && !F<uint8_t>(c, kDead) && strcmp(kind_of(c), "creature") == 0 &&
                F<void*>(c, kRes))
                donor = c;
        });
        if (donor) {
            void* holder = nullptr;
            uint8_t* res = skg::cdecl_call<uint8_t*>(a_GetData, F<void*>(donor, kRes), &holder);
            void* loot_ref = (res && skg::readable(res + 0xD4, 4)) ? F<void*>(res, 0xD4) : nullptr;
            if (loot_ref && skg::readable(loot_ref, 0x10)) {
                float p3[3] = {pos.x, pos.y, pos.z};
                uint32_t buf[256] = {};
                int n = 0;
                o_SpawnLoot(F<void*>(donor, kRes), donor + kModelKey, fg_query(), p3,
                            std::max(0.5f, F<float>(donor, kSize)), lvl, loot_ref, 1.f / 30.f, buf, &n);
                // BUG-1807 (GD-24): trim fallback loot to the diminishing-returns chunk cap
                int keep = std::min(n, count);
                for (int i = keep; i < n && i < 256; i++)
                    if (buf[i])
                        modes::cell_destroy(buf[i]);
                spawned = keep;
                for (int i = 0; i < keep && i < 256; i++) {
                    g_loot_recent.push_back({buf[i], now});
                    g_n.loot_cells++;
                    if (i < 16)
                        spawned_ids[i] = buf[i];
                }
                while (g_loot_recent.size() > 64)
                    g_loot_recent.pop_front();
            }
            if (holder)
                --F<int>(holder, 0xC);
        }
    }

    if (guest_local && spawned > 0)
        note_rivals_local_loot(spawned_ids, std::min(spawned, 16), 30.0);

    if (spawned > 0) {
        g_rv.meat_drops++;
        g_rv.meat_chunks += (uint32_t)spawned;
    }
    H->log(M, SK_INFO, "cell_rivals: dropped %d physical meat chunk(s)%s at (%.1f %.1f) lvl=%d (cap=%d)", spawned,
           guest_local ? " (guest local)" : "", pos.x, pos.y, lvl, count);
    return spawned;
}

static void drain_rival_meat_drops_task(void*)
{
    g_deferred_meat_scheduled = false;
    std::vector<DeferredMeatDrop> batch;
    batch.swap(g_deferred_meat_drops);
    const uint32_t cur_epoch = game::stage_epoch(modes::kCell);
    for (const auto& d : batch) {
        if (d.gen != g_deferred_gen || !rivals_active() || !in_cell() || !avatar() || game::leaving_stage())
            continue;
        if (d.cell_epoch && cur_epoch != d.cell_epoch)
            continue;
        if (!d.guest_local && !is_host())
            continue;
        drop_rival_meat_pool(d.pos, d.victim_level, d.guest_local, d.max_chunks);
    }
}

static void queue_rival_meat_drop(const net::Vec3& pos, int victim_level, bool guest_local,
                                  int max_chunks = cell_rivals_logic::kPvpMeatChunks)
{
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) || max_chunks <= 0)
        return;
    if (g_deferred_meat_drops.size() >= 32)
        return;
    g_deferred_meat_drops.push_back(
        {pos, victim_level, guest_local, max_chunks, game::stage_epoch(modes::kCell), g_deferred_gen});
    if (H) {
        if (!g_deferred_meat_scheduled) {
            g_deferred_meat_scheduled = true;
            H->run_outside_frame(drain_rival_meat_drops_task, nullptr);
        }
    } else {
        drain_rival_meat_drops_task(nullptr);
    }
}

static int drop_rival_meat(const net::Vec3& pos, int victim_level,
                           int max_chunks = cell_rivals_logic::kPvpMeatChunks)
{
    if (!is_host())
        return 0;
    queue_rival_meat_drop(pos, victim_level, false, max_chunks);
    return std::clamp(max_chunks, 0, cell_rivals_logic::kPvpMeatChunks);
}

static std::string cell_player_key(uint8_t pid)
{
    std::string k = store::key_of(pid);
    if (!k.empty())
        return k;
    if (C.sess) {
        std::string nm = C.sess->name_of(pid);
        if (!nm.empty())
            return "name:" + nm;
    }
    return "";
}

static void push_player_progress_host(uint8_t pid)
{
    if (!is_host() || !rivals::valid_player(pid) || !g_rp[pid].reported)
        return;
    rivals::PlayerProgress prog{};
    prog.player_id = pid;
    prog.present = true;
    prog.primary = cell_rivals_logic::bar_fraction(g_rp[pid].food);
    prog.secondary = (float)g_rp[pid].dna;
    prog.stat_a = cell_rivals_logic::popcount16((uint16_t)(g_rp[pid].parts_mask & cell_rivals_logic::kValidPartsMask));
    prog.stat_b = g_rp[pid].kills;
    prog.extra = (float)g_rp[pid].food;
    rivals::set_player_progress(pid, prog);
    g_host_prog_dirty[pid] = false;
}

static void on_rival_killed_host(uint8_t killer, uint8_t victim, const net::Vec3& drop_pos, int victim_level,
                                 const cell_rivals_logic::PvpKillMsg* relay_km = nullptr)
{
    if (!is_host() || !rivals_active())
        return;
    g_rv.pvp_kills++;
    if (rivals::valid_player(killer)) {
        g_rp[killer].kills++;
        g_host_prog_dirty[killer] = true;
        push_player_progress_host(killer);
    }
    double now = H ? H->time_seconds() : 0.0;
    // BUG-1807 (GD-24): per-(killer, victim) diminishing returns (3 -> 1 -> 0 chunks within 60 s)
    int want_chunks = g_pvp_meat_limiter.chunks_for_kill(killer, victim, now, cell_player_key(killer),
                                                         cell_player_key(victim));
    float host_sc = world_scale();
    float kill_sc = (relay_km && std::isfinite(relay_km->scale) && relay_km->scale > 1e-6f)
                        ? relay_km->scale
                        : (host_sc > 0.f ? host_sc : 1.f);
    // Drop physical meat chunks in Host's shared pool only when Host is in Cell, chunks > 0, and scales match.
    bool host_can_spawn = in_cell() && want_chunks > 0 && !cell_rivals_logic::scale_diverged(kill_sc, host_sc);
    int chunks = host_can_spawn ? drop_rival_meat(drop_pos, victim_level, want_chunks) : 0;
    // BUG-1649 / BUG-1807 (GD-24): relay kSubPvpMeat ONLY when Host did not spawn chunks in the shared pool
    // or to guests playing in diverged local pools, never duplicating shared-pool chunks.
    bool relayed_solo = false;
    if (C.sess && want_chunks > 0) {
        cell_rivals_logic::PvpKillMsg km = relay_km
            ? *relay_km
            : cell_rivals_logic::PvpKillMsg{killer, drop_pos.x, drop_pos.y, drop_pos.z,
                                            host_sc > 0.f ? host_sc : 1.f,
                                            (uint8_t)std::clamp(victim_level, 0, 16)};
        for (const auto& pl : C.sess->players()) {
            float guest_sc = peer_scale_for(pl.id, host_sc);
            if (!cell_rivals_logic::should_relay_pvp_meat(want_chunks, chunks, pl.id, victim, in_cell(), host_sc,
                                                          guest_sc, kill_sc))
                continue;
            net::Writer mw;
            cell_rivals_logic::write_pvp_kill(mw, km);
            mw.u8((uint8_t)want_chunks); // BUG-1807 (GD-24): optional trailing chunk count (0.8.6..0.8.8.1 ignore)
            if (rivals::send_faction_to(pl.id, rivals::Stage::Cell, cell_rivals_logic::kSubPvpMeat, mw))
                relayed_solo = true;
        }
    }
    int shown_chunks = chunks > 0 ? chunks : (relayed_solo ? want_chunks : 0);
    if (C.notice) {
        char b[160];
        snprintf(b, sizeof b, "%s killed %s's cell (%d meat dropped)!", player_name(killer).c_str(),
                 player_name(victim).c_str(), shown_chunks);
        C.notice(b);
    }
}

// ---- Report lethal rival PvP kill (direct bite/spike/electric or poison cloud) for kill credit & meat drops ----
void rivals_report_pvp_kill(uint8_t killer, const net::Vec3& pos, float scale, int victim_level, uint8_t cause = 0)
{
    if (!rivals_active() || !rivals::valid_player(killer) || !C.sess || !C.sess->connected())
        return;
    uint8_t me = C.sess->my_id();
    if (killer == me || !rivals::at_war(killer, me))
        return;
    if (is_host()) {
        on_rival_killed_host(killer, 0, pos, victim_level);
    } else if (is_guest()) {
        net::Writer w;
        cell_rivals_logic::PvpKillMsg km{
            killer, pos.x, pos.y, pos.z,
            (std::isfinite(scale) && scale > 0.f) ? scale : 1.f,
            (uint8_t)std::clamp(victim_level, 0, 16),
        };
        cell_rivals_logic::write_pvp_kill(w, km);
        if (cause != cell_rivals_logic::kPvpKillCauseDirect)
            w.u8(cause); // Pass 2C P2 #4: optional trailing kill cause (1 = poison cloud)
        rivals::send_faction_to(0, rivals::Stage::Cell, cell_rivals_logic::kSubPvpKill, w);
    }
}

// ---- Apply real PvP damage on victim's machine (vanilla death on lethal, no KO/revive) ----
static void apply_rivals_pvp_damage(uint8_t attacker, int dmg, int type)
{
    uint8_t* a = in_cell() ? avatar() : nullptr;
    if (dmg <= 0 || !avatar_can_take_hit(a))
        return;
    note_avatar_hurt(); // BUG-1807 (GD-25)
    int old = F<int>(a, kHp);
    int hp = old - dmg;
    g_n.bites_taken++;
    g_n.damage_taken += std::min(old, dmg);
    if (hp > 0) {
        F<int>(a, kHp) = hp;
        if (cell_singletons_ready() && a_Rollover && F<uint32_t>(a, 0x248))
            skg::cdecl_call<void>(a_Rollover, a, old);
        uint32_t att_idx = 0;
        uint32_t att_res = (uint32_t)(uintptr_t)F<void*>(a, kRes);
        if (attacker < 8) {
            if (uint8_t* att = puppet_cell(attacker); att && skg::readable(att, kRes + 4)) {
                att_idx = F<uint32_t>(att, 0);
                att_res = (uint32_t)(uintptr_t)F<void*>(att, kRes);
            }
        }
        play_hurt_feedback(a, att_idx, att_res, true, type); // BUG-2035
        return;
    }
    // Lethal war PvP hit: drop physical meat on host and let victim die & respawn normally as in vanilla (no KO).
    rivals_report_pvp_kill(attacker, pos_of(a), world_scale(), F<int>(a, kLevel));
    F<int>(a, kHp) = 0;
    // Pass 2C P2 #1: pass attacker's puppet cell idx (0 fallback, never avatar_idx()) so 0x00E5C8E0 never logs suicide.
    uint32_t att_idx = 0;
    void* att_res = F<void*>(a, kRes);
    if (attacker < 8) {
        if (uint8_t* att = puppet_cell(attacker); att && skg::readable(att, kRes + 4)) {
            att_idx = F<uint32_t>(att, 0);
            att_res = F<void*>(att, kRes);
        }
    }
    h_KillCell(a, cell_logic::kill_cell_attacker_idx(att_idx, avatar_idx()), att_res, false, type, 0.f);
}

static void drain_rivals_pvp_damage_task(void*)
{
    g_deferred_pvp_scheduled = false;
    std::vector<DeferredPvpHit> batch;
    batch.swap(g_deferred_pvp_hits);
    const uint32_t cur_epoch = game::stage_epoch(modes::kCell);
    for (const auto& h : batch) {
        if (h.gen != g_deferred_gen || !rivals_active() || !in_cell() || !avatar() || game::leaving_stage())
            continue;
        if (h.cell_epoch && cur_epoch != h.cell_epoch)
            continue;
        if (!C.sess || !C.sess->connected() || !rivals::at_war(h.attacker, C.sess->my_id()))
            continue;
        apply_rivals_pvp_damage(h.attacker, h.dmg, h.type);
    }
}

static void queue_rivals_pvp_damage(uint8_t attacker, uint8_t dmg, uint8_t type)
{
    if (dmg == 0 || g_deferred_pvp_hits.size() >= 32)
        return;
    g_deferred_pvp_hits.push_back({attacker, dmg, type, game::stage_epoch(modes::kCell), g_deferred_gen});
    if (H) {
        if (!g_deferred_pvp_scheduled) {
            g_deferred_pvp_scheduled = true;
            H->run_outside_frame(drain_rivals_pvp_damage_task, nullptr);
        }
    } else {
        drain_rivals_pvp_damage_task(nullptr);
    }
}

// B10.2: show a clear rate-limited localized hint when a player tries to bite/attack a non-war rival in Cell Rivals.
void rivals_hint_declare_war(int target_id)
{
    if (!rivals_active() || !in_cell() || !C.sess || !C.sess->connected() || !H)
        return;
    uint8_t me = C.sess->my_id();
    if (target_id < 0 || target_id >= rivals::kMaxPlayers || target_id == (int)me)
        return;
    if (rivals::at_war(me, (uint8_t)target_id))
        return;
    double now = H->time_seconds();
    if (!cell_rivals_logic::pvp_war_hint_ready(now, g_last_war_hint_at))
        return;
    g_last_war_hint_at = now;
    if (rivals::allied(me, (uint8_t)target_id)) {
        notify::show(i18n::tr("Cell Rivals: break alliance in F9 -> Rivals to attack this ally"),
                     "info");
    } else {
        notify::show(i18n::tr("Cell Rivals: declare war in F9 -> Rivals to attack rivals"),
                     "info");
    }
}

bool rivals_send_pvp_hit(int target_id, int dmg, int type, bool bypass_cooldown)
{
    if (!rivals_active() || !in_cell() || !C.sess || !C.sess->connected())
        return false;
    uint8_t me = C.sess->my_id();
    if (target_id < 0 || target_id >= rivals::kMaxPlayers || target_id == (int)me)
        return false;
    if (!rivals::at_war(me, (uint8_t)target_id)) {
        g_rv.pvp_blocked++;
        g_n.pvp_refused++;
        rivals_hint_declare_war(target_id);
        return false;
    }
    // BUG-1807 (GD-05): symmetric PvP scale-divergence guard on outbound hits
    if (rivals_peer_scale_diverged((uint8_t)target_id)) {
        g_rv.pvp_blocked++;
        g_n.pvp_refused++;
        rivals_hint_scale_diverged(target_id);
        trace::ev("pvp", "rivals blocked", "war cell hit %u -> %d scale diverged", (unsigned)me, target_id);
        return false;
    }
    double now = H->time_seconds();
    if (!bypass_cooldown && !cell_logic::pvp_hit_ready(now, g_war_pvp_last_hit[target_id]))
        return false;
    g_war_pvp_last_hit[target_id] = now;
    int d = (int)cell_rivals_logic::clamp_pvp_hit_dmg(cell_logic::pvp_damage(dmg));
    net::Writer w;
    cell_rivals_logic::write_pvp_hit(w, {me, (uint8_t)target_id, (uint8_t)d, (uint8_t)type});
    float ws = world_scale();
    if (std::isfinite(ws) && ws > 1e-6f && ws < 1e9f)
        w.f32(ws); // BUG-1807 (GD-05): optional trailing attacker world_scale (0.8.6..0.8.8.1 peers ignore)
    uint8_t dest = is_host() ? (uint8_t)target_id : (uint8_t)0;
    if (!rivals::send_faction_to(dest, rivals::Stage::Cell, wire::rivals_faction::SK_PVP_HIT, w))
        return false;
    if (is_host() && target_id >= 0 && target_id < rivals::kMaxPlayers)
        g_last_pvp_hit_to[0][target_id] = now;
    g_rv.pvp_out++;
    g_n.pvp_out++;
    trace::ev("pvp", "rivals sent", "war cell hit %u -> %d dmg=%d type=%d", (unsigned)me, target_id, d, type);
    return true;
}

void rivals_on_late_food(uint8_t from, int food, bool plant)
{
    if (!is_host() || !rivals_active() || from == 0 || !rivals::valid_player(from) || food <= 0)
        return;
    auto& rollback = g_rp[from].rollback;
    // MSG_CELL_EAT precedes its SK_PROGRESS on the reliable channel. Keep the last accepted
    // pre-meal totals for updated guests. Legacy guests still use the BUG-1603 floor adjustment.
    if (g_fix_cell_rejoin_progress && (!g_fix_rivals_food_ack || !rollback.supports_ack))
        g_saved_prog.apply_rollback(g_slot_key[from], food, plant);
    uint32_t serial = 0;
    if (g_fix_rivals_food_ack) {
        if (++g_rollback_serial == 0)
            ++g_rollback_serial;
        serial = g_rollback_serial;
    }
    net::Writer w;
    cell_rivals_logic::write_food_rollback(w, -food, plant, serial, rollback.guest_world);
    if (rivals::send_faction_to(from, rivals::Stage::Cell, cell_rivals_logic::kSubFoodRollback, w)) {
        if (serial)
            rollback.sent(serial, H ? H->time_seconds() : 0.0, C.sess->timeout_ms);
        g_rv.rollbacks_out++;
    }
}

// ---- Draft payout delivery (EARLY-03: key payouts by stable player_key and keep until ACKed) ----
static void capture_pending_payout_host(uint8_t pid)
{
    if (!is_host() || !rivals::valid_player(pid))
        return;
    const auto& ds = rivals::draft_state();
    if (ds.active || ds.pending_payout[pid] <= 0)
        return;
    if (ds.pending_payout_stage[pid] != rivals::Stage::Cell && ds.pending_payout_stage[pid] != rivals::Stage::None)
        return;
    if (pid == 0) {
        int32_t pay = rivals::take_pending_draft_payout_for(rivals::Stage::Cell, 0);
        if (pay > 0) {
            g_transition.reward.queued += pay;
            H->log(M, SK_INFO, "cell_rivals: queued +%d Creature DNA draft payout for host", (int)pay);
        }
        return;
    }
    std::string pkey = !g_slot_key[pid].empty() ? g_slot_key[pid] : cell_player_key(pid);
    if (pkey.empty())
        return;
    int32_t pay = rivals::take_pending_draft_payout_for(rivals::Stage::Cell, pid);
    if (pay > 0) {
        g_payout_ledger.add(pkey, pay);
        H->log(M, SK_INFO, "cell_rivals: recorded +%d Creature DNA draft payout for player %u (%s)", (int)pay,
               (unsigned)pid, pkey.c_str());
    }
}

static int32_t deliver_payout_host(uint8_t pid, uint32_t save)
{
    if (!is_host() || !rivals::valid_player(pid))
        return 0;
    capture_pending_payout_host(pid);
    if (pid == 0)
        return g_transition.reward.queued;
    if (!net::is_player(*C.sess, pid) || !g_transition.matches(save, own_world::peer_here(pid)))
        return 0;
    std::string pkey = cell_player_key(pid);
    int32_t owed = g_payout_ledger.peek_delivery(pid, pkey);
    if (owed <= 0)
        return 0;
    net::Writer w;
    cell_rivals_logic::write_draft_apply(w, {cell_rivals_logic::kDraftOpPayout, (uint32_t)owed, save});
    if (rivals::send_faction_to(pid, rivals::Stage::Cell, wire::rivals_faction::SK_DRAFT_APPLY, w)) {
        g_payout_ledger.mark_sent(pid, pkey, owed);
        g_rv.payouts_sent++;
        H->log(M, SK_INFO, "cell_rivals: sent +%d Creature DNA draft payout to player %u (%s)", (int)owed, (unsigned)pid,
               pkey.c_str());
        return owed;
    }
    return 0;
}

// BUG-1912: the ordinary food queue is cleared in the editor and on warm resume.
// Keep the corrections in this Cell world until a step can actually apply them.
static void schedule_food_rollbacks()
{
    food_in_step([] {
        // VA-P0-05: AddFoodPoints crashes OOB when mAvatarCellIndex == 0.
        if (!is_guest() || !rivals_active() || !in_cell() || !avatar())
            return;
        uint8_t* s = S();
        if (!s)
            return;
        g_pending_rollbacks.drain([s](const cell_rivals_logic::FoodRollbackMsg& meal) {
            // Publish the receipt inside the same step as the food correction, including a clamp to zero.
            if (meal.serial) {
                g_applied_rollback = meal.serial;
                g_sent_prog_once = false;
            }
            int32_t cur = F<int32_t>(s, 0x1C);
            int32_t adj = cell_rivals_logic::clamp_food_rollback(cur, meal.delta);
            if (adj == 0)
                return;
            {
                callguard::Hold food_guard(g_food_guard);
                o_AddFood(adj, meal.plant); // BUG-1686: preserve diet axis on late food rollback
            }
            int32_t new_food = F<int32_t>(s, 0x1C);
            F<int32_t>(s, 0x20) = std::clamp(F<int32_t>(s, 0x20), 0, std::max(0, new_food));
            if (new_food < 1000) {
                F<int32_t>(s, 0x24) = 0;
                F<int32_t>(s, 0x28) = 0;
            }
            // BUG-1538 / BUG-1552: late food rollback cannot push Cell DNA below 0 (cap spent S+0x2C at DNAForFood)
            int cur_sp = F<int32_t>(s, 0x2C);
            set_spent_dna(cur_sp);
            int next_sp = F<int32_t>(s, 0x2C);
            if (next_sp != cur_sp)
                H->log(M, SK_INFO, "cell_rivals: food rollback (%+d) capped spent %d -> %d (BUG-1538)", (int)adj, cur_sp, next_sp);
            H->log(M, SK_INFO, "cell_rivals: food chunk eaten first by rival -> rolled back %+d food", (int)adj);
        });
    });
}

static bool apply_exact_parts(const cell_rivals_logic::RestoreProgressMsg& rm, int old_food, bool restored)
{
    using namespace cell_rivals_logic;
    const auto cur_mask = finish_exact_restore(rm, read_local_progress, queue_local_part_unlock, queue_local_part_relock);
    if (!cur_mask)
        return false;
    const uint16_t target_mask = rm.parts_mask & kValidPartsMask;
    if (restored || target_mask != *cur_mask) {
        g_sent_prog_once = false;
        g_rv.rejoin_restores_applied++;
        H->log(M, SK_INFO,
               "cell_rivals: exact rejoin restore applied: food %d -> %d, parts 0x%04X -> 0x%04X (Pass 2C #7)",
               old_food, (int)rm.food, (unsigned)*cur_mask, (unsigned)target_mask);
        char nb[128];
        snprintf(nb, sizeof nb, "Cell Rivals progress restored (%d/1000)", (int)rm.food);
        coop_core::feed(nb);
    }
    return true;
}

// ---- MSG_RIVALS_FACTION (81) Stage::Cell message handler ----
static void on_faction_message(uint8_t from, uint8_t subkind, net::Reader& r)
{
    if (!g_fix_cell_rivals || !C.sess || !C.sess->connected())
        return;
    using namespace cell_rivals_logic;
    if (subkind == wire::rivals_faction::SK_PROGRESS) {
        if (!is_host() || !rivals::valid_player(from) || from == 0 || !rivals_active() ||
            own_world::peer_elsewhere(from))
            return;
        ProgressMsg pm{};
        if (!read_progress(r, pm))
            return;
        pm.parts_mask &= kValidPartsMask;
        // BUG-1771 (EARLY-02) / BUG-1807 (GD-05): optional trailing spent DNA and live world_scale
        auto pm_spent = read_progress_spent(r);
        float pm_scale = 0.f;
        if (r.left() >= 4) {
            float sc = r.f32();
            if (r.ok() && std::isfinite(sc) && sc > 1e-6f && sc < 1e9f)
                pm_scale = sc;
        }
        g_rv.progress_rx++;
        std::string pkey = cell_player_key(from);
        if (!pkey.empty())
            g_slot_key[from] = pkey;
        auto& rp = g_rp[from];
        if (pm_scale > 0.f)
            rp.scale = pm_scale;
        double now = H ? H->time_seconds() : 0.0;
        bool reloaded = false;
        if (g_fix_rivals_food_ack) {
            std::optional<uint32_t> applied;
            if (r.left() >= 4)
                applied = r.u32();
            reloaded = rp.rollback.observe_world(r.left() >= 4 ? r.u32() : 0);
            if (!rp.rollback.accept(applied, now))
                return;
        }
        // Validate plausible food and part progression against elapsed play time so a peer cannot jump 0 -> 1000
        // food or claim an instant full parts mask on second 0, while preserving legitimate rejoins and eating streaks.
        {
            int32_t host_food = g_rp[0].reported ? g_rp[0].food : 0;
            if (!g_rp[0].reported) {
                int hf = 0;
                if (food_total(hf))
                    host_food = hf;
            }
            uint16_t host_parts = g_rp[0].reported ? (uint16_t)(g_rp[0].parts_mask & kValidPartsMask) : 0u;
            if (!g_rp[0].reported) {
                if (int* st = part_states())
                    host_parts = (uint16_t)(mask_from_states(st) & kValidPartsMask);
            }
            const SavedCellEntry* pre_saved =
                (g_fix_cell_rejoin_progress && !pkey.empty()) ? g_saved_prog.find(pkey) : nullptr;
            int32_t saved_food = pre_saved ? pre_saved->food : 0;
            uint16_t saved_parts = pre_saved ? (uint16_t)(pre_saved->parts_mask & kValidPartsMask) : 0u;

            const bool first_prog = !rp.reported || reloaded;
            if (first_prog) {
                int32_t init_food_cap = std::clamp(std::max(host_food, saved_food) + 120, 120, kMaxFood);
                bool food_clamped = pm.food > init_food_cap;
                if (food_clamped) {
                    if (H && M)
                        H->log(M, SK_WARN,
                               "cell_rivals: clamped implausible initial food from player %u (%d -> %d, host=%d saved=%d)",
                               (unsigned)from, (int)pm.food, (int)init_food_cap, (int)host_food, (int)saved_food);
                    pm.food = init_food_cap;
                }
                rp.food_budget = food_clamped ? 0.0 : 160.0;

                uint16_t base_parts = (uint16_t)((host_parts | saved_parts) & kValidPartsMask);
                uint16_t extra_parts = (uint16_t)(pm.parts_mask & ~base_parts);
                if (popcount16(extra_parts) > 3) {
                    if (H && M)
                        H->log(M, SK_WARN,
                               "cell_rivals: rejected implausible initial parts_mask 0x%04X from player %u (base=0x%04X)",
                               (unsigned)pm.parts_mask, (unsigned)from, (unsigned)base_parts);
                    pm.parts_mask = base_parts;
                    rp.parts_budget = 0.0;
                } else {
                    rp.parts_budget = 2.0;
                }
                rp.prog_last_at = now;
            } else {
                double dt = (rp.prog_last_at > 0.0 && now >= rp.prog_last_at)
                                ? std::min(now - rp.prog_last_at, 30.0)
                                : 0.0;
                rp.prog_last_at = now;
                rp.food_budget = std::min(160.0, rp.food_budget + dt * 45.0);
                rp.parts_budget = std::min(3.0, rp.parts_budget + dt * 0.5);

                if (pm.food > rp.food) {
                    int32_t delta = pm.food - rp.food;
                    int32_t allow = std::max<int32_t>(0, (int32_t)std::floor(rp.food_budget));
                    if (delta > allow) {
                        pm.food = rp.food + allow;
                        rp.food_budget = std::max(0.0, rp.food_budget - (double)allow);
                    } else {
                        rp.food_budget = std::max(0.0, rp.food_budget - (double)delta);
                    }
                }
                uint16_t added_parts = (uint16_t)(pm.parts_mask & ~rp.parts_mask);
                int n_added = (int)popcount16(added_parts);
                if (n_added > 0) {
                    int allow_p = std::max(0, (int)std::floor(rp.parts_budget));
                    if (n_added > allow_p) {
                        uint16_t keep = (uint16_t)(pm.parts_mask & rp.parts_mask);
                        int taken = 0;
                        for (int bit = 2; bit <= 11 && taken < allow_p; ++bit) {
                            uint16_t b = (uint16_t)(1u << bit);
                            if (added_parts & b) {
                                keep |= b;
                                taken++;
                            }
                        }
                        pm.parts_mask = keep;
                        rp.parts_budget = std::max(0.0, rp.parts_budget - (double)taken);
                    } else {
                        rp.parts_budget = std::max(0.0, rp.parts_budget - (double)n_added);
                    }
                }
            }
            if (pm.plant > pm.food)
                pm.plant = pm.food;
        }
        // BUG-1603 & Pass 2C #7: keep a 45 s post-join restore window so a rejoining guest that reports its old
        // or Host-cloned save state gets its exact saved food, diet, spent DNA, and parts restored (including
        // lowering food and re-locking Host-only parts when a trailing Guest rejoins a Host that is ahead).
        if (g_fix_cell_rejoin_progress && !pkey.empty()) {
            if (const auto* saved = g_saved_prog.begin_report(pkey, !rp.reported, rp.kills)) {
                // BUG-1918: a guest can report before the save loads. Restart the restore window
                // on the first report from the loaded world, without adding the saved kills again.
                const bool first = !rp.reported || reloaded;
                if (first) {
                    g_rejoin_window_until[from] = now + 45.0;
                    g_last_restore_tx[from] = -100.0;
                    rp.equal_restore = {};
                    rp.exact_restore.reset();
                }
                const bool in_win = now <= g_rejoin_window_until[from];
                const uint16_t saved_valid_parts = (uint16_t)(saved->parts_mask & kValidPartsMask);
                const uint16_t pm_valid_parts = (uint16_t)(pm.parts_mask & kValidPartsMask);
                const uint16_t missing_parts = (uint16_t)(saved_valid_parts & ~pm_valid_parts);
                const uint16_t extra_parts = (uint16_t)(pm_valid_parts & ~saved_valid_parts);
                auto sp_it = g_saved_spent.find(pkey);
                std::optional<int32_t> saved_sp =
                    (sp_it != g_saved_spent.end()) ? std::optional<int32_t>(sp_it->second) : std::nullopt;
                // BUG-1910: the optional rollback receipt identifies a guest that reads guarded restores.
                const bool equal = rp.rollback.supports_ack && saved_sp &&
                                   rp.equal_restore.needed(first, *saved, pm, pm_spent, *saved_sp);
                const bool exact = rp.rollback.supports_ack &&
                                   rp.exact_restore.evaluate(first, in_win, rp.rollback.guest_world, *saved, pm,
                                                             pm_spent, saved_sp);
                if (exact || (in_win && (saved->food > pm.food || missing_parts != 0 || equal))) {
                    const bool send_exact = should_send_exact_restore_flag(exact, saved->food, pm.food, missing_parts,
                                                                           extra_parts, equal);
                    int32_t target_food = exact ? saved->food : std::max(saved->food, pm.food);
                    uint16_t target_parts = exact ? saved_valid_parts : (uint16_t)(saved_valid_parts | pm_valid_parts);
                    int32_t target_plant = exact
                                               ? (saved->plant >= 0 ? saved->plant
                                                                    : (pm.plant >= 0 ? std::min(pm.plant, target_food) : 0))
                                               : ((saved->food >= pm.food) ? saved->plant : pm.plant);
                    auto target_spent = exact ? (saved_sp ? saved_sp : pm_spent)
                                              : ((saved->food >= pm.food && saved_sp) ? saved_sp : pm_spent);
                    rp.food = target_food;
                    rp.dna = pm.dna;
                    rp.parts_mask = target_parts;
                    rp.plant = target_plant;
                    if (target_spent)
                        rp.spent = target_spent;
                    rp.reported = true;
                    g_host_prog_dirty[from] = true;
                    push_player_progress_host(from);
                    if (now - g_last_restore_tx[from] >= 1.5) {
                        g_last_restore_tx[from] = now;
                        net::Writer rw;
                        write_restore_progress(rw, {target_food, target_parts, target_plant});
                        if (send_exact) {
                            write_progress_spent(rw, target_spent);
                            rw.u32(rp.rollback.guest_world);
                            rw.u8(kRestoreFlagExact);
                        } else {
                            if (target_plant >= 0 && target_spent) {
                                write_progress_spent(rw, target_spent);
                                if (rp.rollback.guest_world)
                                    rw.u32(rp.rollback.guest_world);
                            }
                            if (equal) {
                                rw.u32((uint32_t)pm.plant);
                                write_progress_spent(rw, pm_spent);
                            }
                        }
                        if (rivals::send_faction_to(from, rivals::Stage::Cell, kSubRestoreProgress, rw)) {
                            g_rv.rejoin_restores_sent++;
                            H->log(M, SK_INFO,
                                   "cell_rivals: restoring rejoined guest %u (%s) progress food %d -> %d plant=%d spent=%d parts=0x%04X -> 0x%04X%s",
                                   (unsigned)from, pkey.c_str(), (int)pm.food, (int)target_food, (int)target_plant,
                                   target_spent.value_or(-1), (unsigned)pm_valid_parts, (unsigned)target_parts,
                                   send_exact ? " (exact)" : "");
                        }
                    }
                    if (!rivals::race_state().stage_finished && bar_is_full(rp.food) &&
                        rivals::race_state().players[from].finish_rank == 0)
                        rivals::report_stage_complete(from);
                    return;
                }
            }
        }
        bool changed = !rp.reported || rp.food != pm.food || rp.dna != pm.dna || rp.parts_mask != pm.parts_mask;
        rp.food = pm.food;
        rp.dna = pm.dna;
        rp.parts_mask = pm.parts_mask;
        if (pm.plant >= 0)
            rp.plant = pm.plant;
        if (pm_spent)
            rp.spent = pm_spent;
        rp.reported = true;
        if (g_fix_cell_rejoin_progress && !pkey.empty()) {
            g_saved_prog.remember(pkey, rp.food, rp.parts_mask, rp.kills, rp.plant);
            if (rp.spent)
                g_saved_spent[pkey] = *rp.spent;
        }
        if (!pkey.empty())
            g_carryover_ledger.record_guest(pkey, rp.parts_mask, rp.dna);
        if (changed) {
            g_host_prog_dirty[from] = true;
            push_player_progress_host(from);
        }
        if (!rivals::race_state().stage_finished && bar_is_full(rp.food) &&
            rivals::race_state().players[from].finish_rank == 0)
            rivals::report_stage_complete(from);
        return;
    }
    if (subkind == wire::rivals_faction::SK_PVP_HIT) {
        PvpHitMsg hm{};
        if (!read_pvp_hit(r, hm))
            return;
        // BUG-1807 (GD-05): optional trailing attacker world_scale (0.8.6..0.8.8.1 peers omit it)
        float att_scale = 0.f;
        if (r.left() >= 4) {
            float sc = r.f32();
            if (r.ok() && std::isfinite(sc) && sc > 1e-6f && sc < 1e9f)
                att_scale = sc;
        }
        if (is_host()) {
            if (own_world::peer_elsewhere(from) || coop_core::peer_mode(from) != modes::kCell) {
                g_rv.pvp_blocked++;
                g_n.pvp_refused++;
                trace::ev("pvp", "rivals refused", "from %u -> %u dmg=%u (attacker not in host Cell)", (unsigned)from,
                          (unsigned)hm.victim, (unsigned)hm.dmg);
                return;
            }
            bool vic_present = hm.victim > 0 && net::is_player(*C.sess, hm.victim);
            bool war = rivals::at_war(from, hm.victim);
            auto act = route_war_pvp_hit(rivals_active(), war, from, hm.attacker, hm.victim, vic_present);
            double now = H ? H->time_seconds() : 0.0;
            if (act == WarHitAction::Refuse) {
                g_rv.pvp_blocked++;
                g_n.pvp_refused++;
                trace::ev("pvp", "rivals refused", "from %u -> %u dmg=%u (war=%d)", (unsigned)from, (unsigned)hm.victim,
                          (unsigned)hm.dmg, (int)war);
                return;
            }
            if (att_scale > 0.f)
                g_rp[from].scale = att_scale;
            if (rivals_pair_scale_diverged(from, hm.victim, att_scale)) {
                g_rv.pvp_blocked++;
                g_n.pvp_refused++;
                if (act == WarHitAction::HurtHost)
                    rivals_hint_scale_diverged(from);
                trace::ev("pvp", "rivals refused", "from %u -> %u dmg=%u (scale diverged)", (unsigned)from,
                          (unsigned)hm.victim, (unsigned)hm.dmg);
                return;
            }
            if (act == WarHitAction::HurtHost && !in_cell()) {
                g_rv.pvp_blocked++;
                g_n.pvp_refused++;
                return;
            }
            if (in_cell()) {
                uint8_t* att_pc = puppet_cell(from);
                uint8_t* vic_c = (act == WarHitAction::HurtHost) ? avatar() : puppet_cell(hm.victim);
                if (!att_pc || !vic_c || guest_knocked_out(from) ||
                    F<uint8_t>(att_pc, kDead) || F<uint8_t>(att_pc, kDying) ||
                    F<uint8_t>(vic_c, kDead) || F<uint8_t>(vic_c, kDying)) {
                    g_rv.pvp_blocked++;
                    g_n.pvp_refused++;
                    trace::ev("pvp", "rivals refused", "from %u -> %u dmg=%u (missing/dead cell)", (unsigned)from,
                              (unsigned)hm.victim, (unsigned)hm.dmg);
                    return;
                }
                net::Vec3 ap = pos_of(att_pc);
                net::Vec3 vp = pos_of(vic_c);
                float ra = F<float>(att_pc, kSize);
                float rv = F<float>(vic_c, kSize);
                ra = (std::isfinite(ra) && ra > 0.f) ? std::min(ra, 50.f) : 1.f;
                rv = (std::isfinite(rv) && rv > 0.f) ? std::min(rv, 50.f) : 1.f;
                float max_dist = (hm.type == 1) ? std::max(65.f, (ra + rv) * 4.0f + 30.f)
                                                : std::max(30.f, (ra + rv) * 4.0f + 15.f);
                float dist = net::dist(ap, vp);
                if (!std::isfinite(ap.x) || !std::isfinite(ap.y) || !std::isfinite(ap.z) ||
                    !std::isfinite(vp.x) || !std::isfinite(vp.y) || !std::isfinite(vp.z) ||
                    !std::isfinite(dist) || dist > max_dist) {
                    g_rv.pvp_blocked++;
                    g_n.pvp_refused++;
                    trace::ev("pvp", "rivals refused", "from %u -> %u dmg=%u (dist=%.1f > %.1f)", (unsigned)from,
                              (unsigned)hm.victim, (unsigned)hm.dmg, dist, max_dist);
                    return;
                }
            } else if (own_world::peer_elsewhere(hm.victim) || coop_core::peer_mode(hm.victim) != modes::kCell) {
                g_rv.pvp_blocked++;
                g_n.pvp_refused++;
                return;
            }
            if (!g_rivals_host_pvp_cd.ready_and_stamp(from, hm.victim, now)) {
                g_rv.pvp_blocked++;
                g_n.pvp_refused++;
                trace::ev("pvp", "rivals refused", "from %u -> %u dmg=%u (cooldown)", (unsigned)from,
                          (unsigned)hm.victim, (unsigned)hm.dmg);
                return;
            }
            if (act == WarHitAction::HurtHost) {
                g_rv.pvp_in++;
                g_n.pvp_in++;
                queue_rivals_pvp_damage(from, hm.dmg, hm.type);
            } else {
                net::Writer w;
                write_pvp_hit(w, {from, hm.victim, hm.dmg, hm.type});
                float relay_sc = att_scale > 0.f ? att_scale : peer_scale_for(from, world_scale());
                if (std::isfinite(relay_sc) && relay_sc > 1e-6f && relay_sc < 1e9f)
                    w.f32(relay_sc);
                if (rivals::send_faction_to(hm.victim, rivals::Stage::Cell, wire::rivals_faction::SK_PVP_HIT, w)) {
                    g_last_pvp_hit_to[from][hm.victim] = now;
                    g_rv.pvp_relayed++;
                    g_n.pvp_relayed++;
                }
            }
            return;
        }
        if (is_guest() && from == 0 && rivals_active() && hm.victim == C.sess->my_id()) {
            if (!rivals::at_war(hm.attacker, hm.victim)) {
                g_rv.pvp_blocked++;
                g_n.pvp_refused++;
                return;
            }
            if (att_scale > 0.f && rivals::valid_player(hm.attacker))
                g_rp[hm.attacker].scale = att_scale;
            if (rivals_peer_scale_diverged(hm.attacker, att_scale)) {
                g_rv.pvp_blocked++;
                g_n.pvp_refused++;
                rivals_hint_scale_diverged(hm.attacker);
                trace::ev("pvp", "rivals refused", "incoming %u -> %u dmg=%u (scale diverged)", (unsigned)hm.attacker,
                          (unsigned)hm.victim, (unsigned)hm.dmg);
                return;
            }
            g_rv.pvp_in++;
            g_n.pvp_in++;
            queue_rivals_pvp_damage(hm.attacker, hm.dmg, hm.type);
        }
        return;
    }
    if (subkind == kSubPvpKill) {
        if (!is_host() || !rivals_active() || from == 0 || !rivals::valid_player(from) ||
            own_world::peer_elsewhere(from))
            return;
        PvpKillMsg km{};
        if (!read_pvp_kill(r, km) || km.killer == from)
            return;
        // Pass 2C P2 #4: optional trailing cause byte (1 = poison cloud) from updated guests.
        const uint8_t kill_cause = (r.left() >= 1) ? r.u8() : kPvpKillCauseDirect;
        if (!rivals::at_war(km.killer, from) || (km.killer != 0 && !net::is_player(*C.sess, km.killer))) {
            g_rv.pvp_blocked++;
            return;
        }
        double now = H ? H->time_seconds() : 0.0;
        if (g_last_pvp_kill_at[from] > 0.0 && (now - g_last_pvp_kill_at[from]) >= 0.0 &&
            (now - g_last_pvp_kill_at[from]) < 5.0) {
            g_rv.pvp_blocked++;
            return;
        }
        double hit_at = g_last_pvp_hit_to[km.killer][from];
        bool recent_hit = hit_at > 0.0 && (now - hit_at) >= 0.0 && (now - hit_at) <= 10.0;
        uint8_t* pc = in_cell() ? puppet_cell(from) : nullptr;
        bool vic_dead_or_dying = pc && (F<uint8_t>(pc, kDying) || F<uint8_t>(pc, kDead) || F<int>(pc, kHp) <= 0);
        bool near_killer_cloud = false;
        if (!recent_hit && !vic_dead_or_dying && pc) {
            net::Vec3 pp = pos_of(pc);
            if (std::isfinite(pp.x) && std::isfinite(pp.y) && std::isfinite(pp.z)) {
                for_each_cell([&](uint8_t* c, uint32_t idx) {
                    if (near_killer_cloud || !F<uint8_t>(c, 0x110) || F<uint8_t>(c, kDead) || F<uint8_t>(c, kDying))
                        return;
                    auto it = g_partner_clouds.find(idx);
                    uint8_t owner = (it != g_partner_clouds.end()) ? it->second : (uint8_t)0;
                    if (owner != km.killer)
                        return;
                    float d = net::dist(pos_of(c), pp);
                    if (std::isfinite(d) && d <= 25.f)
                        near_killer_cloud = true;
                });
            }
        }
        // Pass 2C P2 #4: accept verified poison-cloud kills when Host is in Cell Editor (!in_cell()) or
        // scale-diverged from the victim (g_solo) so Guest-vs-Guest poison kills & meat relay still work.
        bool away_poison_ok = false;
        if (!recent_hit && !vic_dead_or_dying && !near_killer_cloud) {
            const bool host_in_cell = in_cell();
            const bool host_scale_div = host_in_cell && rivals_pair_scale_diverged(from, 0, km.scale);
            const bool killer_in_cell =
                (km.killer == 0)
                    ? (game::mode_id() == modes::kCell || game::mode_id() == modes::kEditor)
                    : (coop_core::peer_mode(km.killer) == modes::kCell && !own_world::peer_elsewhere(km.killer));
            const bool victim_in_cell = (coop_core::peer_mode(from) == modes::kCell);
            const bool kv_scale_div = rivals_pair_scale_diverged(from, km.killer, km.scale);
            uint16_t killer_parts = g_rp[km.killer].reported ? g_rp[km.killer].parts_mask : 0u;
            if (km.killer == 0 && killer_parts == 0) {
                if (int* st = part_states())
                    killer_parts = mask_from_states(st);
            }
            away_poison_ok = allow_pvp_kill_away_poison(kill_cause, host_in_cell, host_scale_div, km.killer, from,
                                                        killer_in_cell, victim_in_cell, kv_scale_div, killer_parts);
        }
        if (!recent_hit && !vic_dead_or_dying && !near_killer_cloud && !away_poison_ok) {
            g_rv.pvp_blocked++;
            trace::ev("pvp", "rivals kill refused", "victim %u claimed kill by %u without recent hit or death",
                      (unsigned)from, (unsigned)km.killer);
            return;
        }
        g_last_pvp_kill_at[from] = now;
        g_last_pvp_hit_to[km.killer][from] = 0.0;
        if (km.scale > 1e-6f)
            g_rp[from].scale = km.scale;
        net::Vec3 drop_pos{km.x, km.y, km.z};
        if (pc) {
            net::Vec3 pp = pos_of(pc);
            if (std::isfinite(pp.x) && std::isfinite(pp.y) && std::isfinite(pp.z))
                drop_pos = pp;
        } else {
            float hs = world_scale();
            drop_pos.x = convert_scale_coord(km.x, km.scale, hs);
            drop_pos.y = convert_scale_coord(km.y, km.scale, hs);
            drop_pos.z = convert_scale_coord(km.z, km.scale, hs);
        }
        on_rival_killed_host(km.killer, from, drop_pos, (int)km.level, &km);
        return;
    }
    if (subkind == kSubPvpMeat) {
        // BUG-1649 / BUG-1807 (GD-24) / Pass 2C P2 #4: Host only relays kSubPvpMeat when Host did not spawn chunks
        // in the shared pool (Host in Editor or scale-diverged) or this guest is in a diverged local pool.
        // Drop the stale !g_solo gate so kills during brief Host editor visits (before g_solo engages) still drop meat.
        if (!is_guest() || from != 0 || !rivals_active() || !in_cell() || !avatar())
            return;
        PvpKillMsg km{};
        if (!read_pvp_kill(r, km))
            return;
        int want_chunks = cell_rivals_logic::kPvpMeatChunks;
        if (r.left() >= 1) {
            uint8_t c = r.u8();
            if (r.ok())
                want_chunks = std::clamp((int)c, 0, cell_rivals_logic::kPvpMeatChunks);
        }
        if (want_chunks <= 0)
            return;
        float own_sc = world_scale();
        if (cell_rivals_logic::scale_diverged(km.scale, own_sc))
            return;
        net::Vec3 drop_pos{
            convert_scale_coord(km.x, km.scale, own_sc),
            convert_scale_coord(km.y, km.scale, own_sc),
            convert_scale_coord(km.z, km.scale, own_sc),
        };
        queue_rival_meat_drop(drop_pos, (int)km.level, true, want_chunks);
        return;
    }
    if (subkind == wire::rivals_faction::SK_DRAFT_APPLY) {
        if (!is_guest() || from != 0)
            return;
        DraftApplyMsg dm{};
        if (!read_draft_apply(r, dm))
            return;
        if (dm.op == kDraftOpUnlockPart) {
            queue_local_part_unlock((int)dm.value);
        } else if (dm.op == kDraftOpPayout) {
            if (!g_transition.bind(dm.world ? dm.world : coop_core::host_save_known(), true))
                return;
            int32_t already = g_transition.reward.queued + g_transition.reward.paid;
            if ((int32_t)dm.value > already) {
                int32_t add = (int32_t)dm.value - already;
                g_transition.reward.queued += add;
                H->log(M, SK_INFO, "cell_rivals: received +%d Creature DNA draft payout (queued=%d)", (int)add,
                       (int)g_transition.reward.queued);
                char b[200];
                snprintf(b, sizeof b, i18n::tr("Draft payout: +%d Creature DNA at Creature stage start"), (int)add);
                coop_core::feed(b);
            } else if (g_transition.reward.paid >= (int32_t)dm.value && dm.value > 0) {
                g_transition.payout_ack = dm.value;
            }
        }
        return;
    }
    if (subkind == kSubPayoutAck) {
        if (!is_host() || from == 0 || !rivals::valid_player(from))
            return;
        uint32_t applied = 0;
        if (!read_payout_ack(r, applied))
            return;
        if (!g_transition.matches(creature_save(), own_world::peer_here(from))) {
            g_payout_ledger.on_slot_disconnect(from); // retry the debt when the right save returns
            return;
        }
        // BUG-1829: match the current player to the exact delivery made by deliver_payout_host.
        const std::string pkey = cell_player_key(from);
        const int32_t credited = g_payout_ledger.ack(from, pkey, (int32_t)applied);
        if (credited > 0) {
            // BUG-1771 (EARLY-01): credit Host's Creature Together DNA ledger / shared pool so MSG_DNA does not wipe payout.
            coop_core::dna_credit_guest_bonus(from, (float)credited);
            H->log(M, SK_INFO, "cell_rivals: player %u (%s) ACKed +%u Creature DNA draft payout (EARLY-03/EARLY-01)",
                   (unsigned)from, pkey.c_str(), (unsigned)credited);
        }
        return;
    }
    if (subkind == kSubFoodRollback) {
        if (!is_guest() || from != 0 || !rivals_active())
            return;
        bool active = in_cell();
        if (!active) {
            const uint32_t mode = game::mode_id();
            if (!g_fix_rivals_food_ack || (mode != modes::kCell && !stage_epoch::keeps(0, mode)))
                return;
        }
        FoodRollbackMsg fm{};
        if (!read_food_rollback(r, fm) || !fm.applies_to(world_id::tracker().cur.serial))
            return;
        g_rv.rollbacks_in++;
        bool first = g_pending_rollbacks.empty();
        g_pending_rollbacks.push(fm);
        if (active && first)
            schedule_food_rollbacks();
        return;
    }
    if (subkind == kSubRestoreProgress) {
        if (!g_fix_cell_rejoin_progress || !is_guest() || from != 0 || !rivals_active() || !in_cell())
            return;
        RestoreProgressMsg rm{};
        if (!read_restore_progress(r, rm))
            return;
        // BUG-1771 (EARLY-02): optional trailing spent DNA (backwards-compat with older Host)
        auto rm_spent = read_progress_spent(r);
        // Updated hosts echo the recipient's world before either a 1-byte exact flag (left==5) or the
        // 8-byte equal-total guard (left==12).
        bool exact_restore = false;
        const uint32_t cur_world = world_id::tracker().cur.serial;
        if (r.left() == 4 || r.left() == 5 || r.left() == 12) {
            uint32_t target_world = r.u32();
            if (target_world != 0 && cur_world != 0 && target_world != cur_world)
                return;
            if (r.left() == 1)
                exact_restore = (r.u8() & kRestoreFlagExact) != 0;
        }
        ProgressMsg cur{};
        if (!read_local_progress(cur))
            return;
        bool restored = false;
        if (exact_restore) {
            int cur_sp = 0;
            const bool have_sp = spent_dna(cur_sp);
            const bool need_food = exact_restore_needs_food(rm, cur, rm_spent, have_sp, cur_sp);
            if (need_food && !avatar())
                return;
            g_transition.exact_restore.request(
                cur_world, need_food, food_in_step,
                [rm, rm_spent, cur_world] {
                    return is_guest() && rivals_active() && cur_world == world_id::tracker().cur.serial &&
                           apply_food_in_step(rm.food, rm_spent, rm.plant);
                },
                [rm, old_food = cur.food, need_food] { return apply_exact_parts(rm, old_food, need_food); });
            return;
        }
        if (r.left()) {
            int cur_sp = 0;
            if (rm_spent && spent_dna(cur_sp) && rm.matches_report(r, cur, cur_sp))
                restored = set_food_and_spent(cur.food, rm_spent, rm.plant);
        } else if (rm.food > cur.food) {
            restored = set_food_and_spent(rm.food, rm_spent, rm.plant);
        } else if (rm_spent) {
            int cur_sp = 0;
            if (spent_dna(cur_sp) && rm.needs_spent_restore(cur.food, cur_sp, rm_spent))
                restored = set_food_and_spent(cur.food, rm_spent, rm.plant);
        }
        uint16_t missing = (uint16_t)(rm.parts_mask & ~cur.parts_mask);
        for (int idx = 0; idx < kCellParts; idx++) {
            if (missing & (uint16_t)(1u << idx)) {
                queue_local_part_unlock(idx);
                restored = true;
            }
        }
        if (restored) {
            g_rv.rejoin_restores_applied++;
            H->log(M, SK_INFO,
                   "cell_rivals: restored own Cell Rivals progress after rejoin: food %d -> %d, parts 0x%04X -> 0x%04X (BUG-1603)",
                   (int)cur.food, (int)std::max(cur.food, rm.food), (unsigned)cur.parts_mask,
                   (unsigned)(cur.parts_mask | rm.parts_mask));
            // BUG-1691: personal rejoin restore message -> local feed, not broadcast C.notice
            char nb[128];
            snprintf(nb, sizeof nb, "Cell Rivals progress restored (%d/1000)", (int)std::max(cur.food, rm.food));
            coop_core::feed(nb);
        }
        return;
    }
    if (subkind == kSubCellCarryover) {
        if (!is_guest() || from != 0)
            return;
        CellCarryoverMsg cm{};
        if (!read_cell_carryover(r, cm) || !g_transition.bind(cm.world ? cm.world : coop_core::host_save_known(), true))
            return;
        if (g_carryover_applied) {
            g_transition.carryover_ack = g_carryover_msg.guest_leftover_dna - g_carryover_msg.host_leftover_dna;
            return;
        }
        g_carryover_msg = cm;
        g_carryover_pending = true;
        return;
    }
    if (subkind == kSubCellCarryoverAck) {
        if (!is_host() || from == 0 || !rivals::valid_player(from))
            return;
        if (!g_transition.matches(creature_save(), own_world::peer_here(from))) {
            g_carryover_ledger.on_slot_disconnect(from);
            return;
        }
        const std::string pkey = cell_player_key(from);
        if (auto delta = g_carryover_ledger.receive_ack(from, pkey, r)) {
            if (*delta != 0)
                coop_core::dna_adjust_guest_own_wallet(from, (float)*delta);
            H->log(M, SK_INFO, "cell_rivals: player %u (%s) ACKed Cell->Creature carryover (dna_delta=%+d)",
                   (unsigned)from, pkey.c_str(), (int)*delta);
        }
        return;
    }
}

// ---- StageHooks callbacks ----
static void on_cell_race_end(uint8_t winner)
{
    if (!is_host() || !rivals_active() || g_draft_started_for_race || !rivals::valid_player(winner))
        return;
    g_race_end_handled = true;
    g_transition.completed = true;
    // Refresh host's own parts mask before building the draft list
    cell_rivals_logic::ProgressMsg pm{};
    if (read_local_progress(pm)) {
        g_rp[0].food = pm.food;
        g_rp[0].dna = pm.dna;
        g_rp[0].parts_mask = pm.parts_mask;
        g_rp[0].reported = true;
    }
    uint16_t winner_mask = g_rp[winner].parts_mask;
    // BUG-1552: collect owned masks of reported non-winner pickers and offer union of missing winner parts
    uint16_t picker_masks[rivals::kMaxPlayers] = {};
    size_t picker_count = 0;
    if (C.sess) {
        for (const auto& p : C.sess->players()) {
            if (!rivals::valid_player(p.id) || p.id == winner || !g_rp[p.id].reported)
                continue;
            picker_masks[picker_count++] = g_rp[p.id].parts_mask;
        }
    }
    auto items = cell_rivals_logic::build_draft_items_for_pickers(winner_mask, picker_masks, picker_count);
    if (items.empty()) {
        H->log(M, SK_INFO, "cell_rivals: race ended (winner=%u) but no unowned winner Cell parts to draft",
               (unsigned)winner);
        return;
    }
    if (rivals::start_draft(winner, items)) {
        g_draft_started_for_race = true;
        g_rv.draft_starts++;
        H->log(M, SK_INFO, "cell_rivals: started Cell part draft for winner %u (%zu part(s) offered)", (unsigned)winner,
               items.size());
    }
}

static void on_cell_draft_pick(uint8_t actor, uint32_t item_id, uint8_t /*kind*/, const std::string& label)
{
    if (!is_host() || !g_fix_cell_rivals || !rivals::valid_player(actor))
        return;
    int part_idx = cell_rivals_logic::item_id_to_part_index(item_id);
    if (!cell_rivals_logic::is_valid_part_slot(part_idx))
        return;
    // BUG-1552: in 3-4p drafts a picker may pick a part they already own (offered because another picker lacked it);
    // resolve against the picker's known parts mask so picks are never wasted no-ops.
    int granted = part_idx;
    uint8_t winner = rivals::draft_state().winner;
    if (rivals::valid_player(winner) && g_rp[actor].reported) {
        granted = cell_rivals_logic::resolve_draft_pick(g_rp[winner].parts_mask, g_rp[actor].parts_mask, part_idx);
        if (granted < 0) {
            H->log(M, SK_INFO, "cell_rivals: player %u already owns all winner Cell parts (skipped no-op pick %d)",
                   (unsigned)actor, part_idx);
            return;
        }
        if (granted != part_idx) {
            H->log(M, SK_INFO, "cell_rivals: player %u already owned part %d (%s) -> substituted missing part %d (%s)",
                   (unsigned)actor, part_idx, label.c_str(), granted, cell_rivals_logic::part_desc(granted).name);
        }
        g_rp[actor].parts_mask |= (uint16_t)(1u << granted);
    }
    H->log(M, SK_INFO, "cell_rivals: player %u picked Cell part %d (%s) from draft", (unsigned)actor, granted,
           cell_rivals_logic::part_desc(granted).name);
    if (actor == 0) {
        queue_local_part_unlock(granted);
        g_carryover_ledger.record_host((uint16_t)(g_rp[0].parts_mask | (1u << granted)), g_rp[0].dna);
    } else {
        std::string pkey = !g_slot_key[actor].empty() ? g_slot_key[actor] : cell_player_key(actor);
        if (!pkey.empty())
            g_carryover_ledger.add_guest_part(pkey, granted);
        net::Writer w;
        cell_rivals_logic::write_draft_apply(w, {cell_rivals_logic::kDraftOpUnlockPart, (uint32_t)granted});
        if (rivals::send_faction_to(actor, rivals::Stage::Cell, wire::rivals_faction::SK_DRAFT_APPLY, w))
            g_rv.draft_unlocks_sent++;
    }
}

static std::vector<rivals::UiRow> on_cell_extra_ui_rows()
{
    std::vector<rivals::UiRow> rows;
    if (!rivals_active())
        return rows;
    uint32_t kGold = 0xFFF2D479, kGreen = 0xFF7BE882, kDim = 0xFFB0BEC8;
    rows.push_back({i18n::tr("Cell Rivals (war PvP, no KO, no NPC diplomacy)"),
                    "", nullptr, kGold});
    if (C.sess) {
        uint8_t me = C.sess->my_id();
        const auto& race = rivals::race_state();
        for (const auto& p : C.sess->players()) {
            if (!rivals::valid_player(p.id))
                continue;
            const auto& pr = race.players[p.id];
            int pct = (int)std::round(std::clamp(pr.primary, 0.0f, 1.0f) * 100.0f);
            bool show_private = cell_rivals_logic::show_private_ui_fields(me, p.id, rivals::allied(me, p.id));
            char b[224];
            if (show_private) {
                int food = (int)std::round(pr.extra);
                snprintf(b, sizeof b,
                         i18n::tr("  %s: bar %d%% (%d/1000) DNA %.0f parts=%u kills=%u"),
                         p.name.c_str(), pct, food, pr.secondary, (unsigned)pr.stat_a, (unsigned)pr.stat_b);
            } else {
                // BUG-1706 (CELL-04): hide exact food, DNA, and part count for non-allied rivals
                snprintf(b, sizeof b, i18n::tr("  %s: bar %d%% kills=%u"),
                         p.name.c_str(), pct, (unsigned)pr.stat_b);
            }
            rows.push_back({b, "", nullptr, pr.finish_rank == 1 ? kGreen : 0});
        }
    }
    if (g_transition.reward.queued > 0) {
        char b[160];
        snprintf(b, sizeof b,
                 i18n::tr("  Queued Creature DNA draft payout: +%d"),
                 (int)g_transition.reward.queued);
        rows.push_back({b, "", nullptr, kDim});
    }
    return rows;
}

void rivals_init()
{
    a_CellCollect_rivals = H ? H->sym("Simulator::Cell::CollectPart") : 0;
    a_SyncCellCollectables = resolve_sync_cell_collectables();
    a_NounMgrGet = H ? H->sym("Simulator::cGameNounManager::Get") : 0;
    a_NounMgrGetPlayer = H ? H->sym("SporeCoop::cGameNounManager_GetPlayer") : 0;
    a_CollectIsUnlocked = H ? H->sym("Simulator::cCollectableItems::IsUnlocked") : 0;
    a_CollectUnlockPart = H ? H->sym("Simulator::cCollectableItems::UnlockPart") : 0;
    a_CollectLockItem = resolve_collect_lock_item();
    a_CollectClearNew = resolve_collect_clear_new();
    rivals::register_faction_handler(rivals::Stage::Cell, on_faction_message);
    rivals::register_npc_influence_callback(
        rivals::Stage::Cell,
        [](rivals::Stage, rivals::InfluenceAction, uint8_t, uint32_t, uint8_t) -> bool {
            return false; // 11.3.1: no NPC diplomacy or influence in Cell stage
        });
    rivals::StageHooks hooks;
    hooks.on_buy_influence = [](uint8_t, int32_t, int32_t) -> bool {
        return false; // 11.3.1: no NPC diplomacy or influence in Cell stage
    };
    hooks.on_stage_race_end = on_cell_race_end;
    hooks.on_draft_pick = on_cell_draft_pick;
    hooks.on_extra_ui_rows = on_cell_extra_ui_rows;
    rivals::register_stage_hooks(rivals::Stage::Cell, std::move(hooks));
}

void rivals_on_player_leave(int id)
{
    if (id >= 0 && id < rivals::kMaxPlayers) {
        if (is_host()) {
            capture_pending_payout_host((uint8_t)id);
            g_payout_ledger.on_slot_disconnect((uint8_t)id);
            g_carryover_ledger.on_slot_disconnect((uint8_t)id);
        }
        if (g_fix_cell_rejoin_progress && g_rp[id].reported) {
            std::string pkey = !g_slot_key[id].empty() ? g_slot_key[id] : cell_player_key((uint8_t)id);
            if (!pkey.empty()) {
                g_saved_prog.remember(pkey, g_rp[id].food, g_rp[id].parts_mask, g_rp[id].kills, g_rp[id].plant);
                if (g_rp[id].spent)
                    g_saved_spent[pkey] = *g_rp[id].spent;
                if (H && M)
                    H->log(M, SK_INFO,
                           "cell_rivals: saved leaving player %d (%s) progress food=%d plant=%d spent=%d parts=0x%04X for rejoin (BUG-1603/BUG-1706/BUG-1771)",
                           id, pkey.c_str(), (int)g_rp[id].food, (int)g_rp[id].plant, g_rp[id].spent.value_or(-1),
                           (unsigned)g_rp[id].parts_mask);
            }
        }
        g_rivals_host_pvp_cd.clear_player((uint8_t)id); // BUG-1705
        g_rp[id] = RivalPlayer{};
        g_slot_key[id].clear();
        g_rejoin_window_until[id] = H ? H->time_seconds() + 45.0 : 45.0;
        g_last_restore_tx[id] = -100.0;
        g_host_prog_dirty[id] = false;
        g_war_pvp_last_hit[id] = 0.0;
        g_last_pvp_kill_at[id] = 0.0;
        for (int j = 0; j < rivals::kMaxPlayers; j++) {
            g_last_pvp_hit_to[id][j] = 0.0;
            g_last_pvp_hit_to[j][id] = 0.0;
        }
    }
}

static void apply_draft_reward(void* ticket)
{
    auto& reward = g_transition.reward;
    const uint32_t save = creature_save();
    const bool ready = is_host() ? g_transition.matches(save, true)
                                 : guest_delivery_ready(save) && !g_carryover_pending;
    const int32_t amt = reward.take(ticket, ready);
    if (amt <= 0)
        return;
    cell_rivals_logic::set_transition_dna(game::dna() + (float)amt, coop_core::dna_spend_sample,
                                          game::dna_set_raw, coop_core::dna_spend_resync);
    reward.paid += amt;
    g_rv.payouts_applied++;
    H->log(M, SK_INFO, "cell_rivals: applied +%d Creature DNA draft payout (now %.0f)", (int)amt, game::dna());
    if (is_guest()) {
        g_transition.payout_ack = (uint32_t)amt;
        flush_transition_acks();
    }
    char b[160];
    snprintf(b, sizeof b, i18n::tr("Cell draft payout: +%d Creature DNA!"), (int)amt);
    coop_core::feed(b);
}

void rivals_tick(double now)
{
    if (!H || !g_fix_cell_rivals || !C.sess || !C.sess->connected())
        return;

    // Capture any completed Cell draft payouts into stable-keyed ledger even before leaving Cell
    if (is_host() && !rivals::draft_state().active) {
        for (uint8_t pid = 0; pid < rivals::kMaxPlayers; pid++)
            capture_pending_payout_host(pid);
    }

    // A load followed by the menu can leave world_id closed across both frames.
    if (is_host() && !g_transition.world && g_transition.completed && game::mode_id() == modes::kMenu)
        rivals_reset_world(true);

    // Pin a completed race to its first playable Creature save, even while the guest is loading.
    const bool has_debt = g_transition.reward.queued > 0 || !g_payout_ledger.by_key.empty() ||
                          !g_carryover_ledger.by_key.empty();
    if (has_debt || g_carryover_pending) {
        const uint32_t save = creature_save();
        if (is_host() && g_transition.bind(save)) {
            for (const auto& pl : C.sess->players()) {
                if (pl.id == 0 || !rivals::valid_player(pl.id) ||
                    !g_transition.matches(save, own_world::peer_here(pl.id)))
                    continue;
                std::string pkey = cell_player_key(pl.id);
                cell_rivals_logic::CellCarryoverMsg cm{};
                if (g_carryover_ledger.peek_delivery(pl.id, pkey, cm)) {
                    net::Writer cw;
                    cm.world = save;
                    cell_rivals_logic::write_cell_carryover(cw, cm);
                    if (rivals::send_faction_to(pl.id, rivals::Stage::Cell, cell_rivals_logic::kSubCellCarryover, cw)) {
                        g_carryover_ledger.mark_sent(pl.id, pkey, shared_creature_pool());
                        H->log(M, SK_INFO,
                               "cell_rivals: sent Cell->Creature carryover to player %u (%s): parts=0x%04X (host=0x%04X) dna=%d (host=%d)",
                               (unsigned)pl.id, pkey.c_str(), (unsigned)cm.guest_parts_mask,
                               (unsigned)cm.host_parts_mask, (int)cm.guest_leftover_dna, (int)cm.host_leftover_dna);
                    }
                }
            }
            if (!rivals::draft_state().active) {
                for (uint8_t pid = 1; pid < rivals::kMaxPlayers; pid++)
                    deliver_payout_host(pid, save);
            }
            g_transition.reward.request(H, apply_draft_reward, g_transition_ticket);
        } else if (guest_delivery_ready(save)) {
            if (g_carryover_pending)
                g_transition.carryover.request(H, apply_cell_carryover_task, g_transition_ticket);
            else
                g_transition.reward.request(H, apply_draft_reward, g_transition_ticket);
        }
    }
    flush_transition_acks();

    if (!rivals_active())
        return;

    // Knockout & revive are Together-only (11.3.1): clear any active KO if Cell Rivals is turned on
    if (g_downed)
        reset_knockout();

    if (!in_cell() || !avatar())
        return;

    if ((g_unlock_queue != 0 || g_relock_queue != 0) && !g_unlock_scheduled) {
        g_unlock_scheduled = true;
        H->run_outside_frame(unlock_cell_parts_task, nullptr);
    }

    if (is_host()) {
        cache_meat_resource();
        const auto& race = rivals::race_state();
        const auto& draft = rivals::draft_state();
        g_transition.completed = race.stage == rivals::Stage::Cell && race.stage_finished;
        if (race.winner == 255) {
            g_draft_started_for_race = false;
            g_race_end_handled = false;
            g_host_stage_end_unlocked = false;
        }

        cell_rivals_logic::ProgressMsg pm{};
        if (read_local_progress(pm)) {
            auto& rp0 = g_rp[0];
            rp0.scale = world_scale();
            if (!rp0.reported || rp0.food != pm.food || rp0.dna != pm.dna || rp0.parts_mask != pm.parts_mask) {
                rp0.food = pm.food;
                rp0.dna = pm.dna;
                rp0.parts_mask = pm.parts_mask;
                rp0.reported = true;
                g_host_prog_dirty[0] = true;
            }
            g_carryover_ledger.record_host((uint16_t)(rp0.parts_mask | g_unlock_queue), rp0.dna);
        }

        // BUG-1552 / BUG-1807 (GD-53): if a guest won Cell first and both catch-up AND draft have completely finished
        // while host is still below 1000 food, unlock the host's local evolution bar to 1000 while preserving Host's
        // earned spendable DNA budget (absorbing the DNAForFood delta into S+0x2C spent) so losing Host gets no free DNA.
        if (g_rp[0].reported &&
            cell_rivals_logic::should_unlock_host_stage_end(true, true, g_race_end_handled, race.stage_finished,
                                                            race.catchup_active, draft.active, race.winner,
                                                            g_rp[0].food, g_host_stage_end_unlocked)) {
            g_host_stage_end_unlocked = true;
            set_food_preserve_dna(cell_rivals_logic::kCellFullFood);
            H->log(M, SK_INFO,
                   "cell_rivals: guest %u won Cell and catch-up/draft finished (host food=%d) -> unlocked host Cell->Creature bar (1000, DNA preserved)",
                   (unsigned)race.winner, (int)g_rp[0].food);
            if (C.notice)
                C.notice(i18n::tr("Cell Rivals race & draft finished! Evolve button unlocked to advance to Creature stage."));
        }

        // Check every player's Cell bar every second (and immediately if anyone just reached 1000)
        bool any_new_finish = false;
        if (!race.stage_finished) {
            for (int i = 0; i < rivals::kMaxPlayers; i++) {
                if (g_rp[i].reported && cell_rivals_logic::bar_is_full(g_rp[i].food) &&
                    race.players[i].finish_rank == 0) {
                    any_new_finish = true;
                }
            }
        }
        if (any_new_finish || now - g_last_host_check >= 1.0) {
            g_last_host_check = now;
            for (int i = 0; i < rivals::kMaxPlayers; i++) {
                if (g_host_prog_dirty[i])
                    push_player_progress_host((uint8_t)i);
                if (!rivals::race_state().stage_finished && g_rp[i].reported &&
                    cell_rivals_logic::bar_is_full(g_rp[i].food) &&
                    rivals::race_state().players[i].finish_rank == 0) {
                    rivals::report_stage_complete((uint8_t)i);
                }
            }
        }
    } else if (is_guest()) {
        cell_rivals_logic::ProgressMsg pm{};
        if (!g_pending_rollbacks.empty()) {
            // A long editor visit can outlast the host's receipt timeout.
            if (g_food_q.empty())
                schedule_food_rollbacks();
            return;
        }
        if (!read_local_progress(pm))
            return;
        int value = 0;
        std::optional<int32_t> cur_sp;
        if (spent_dna(value))
            cur_sp = value;
        float cur_sc = world_scale();
        bool scale_changed =
            (cur_sc > 1e-6f) && (g_last_sent_scale <= 1e-6f || std::fabs(cur_sc - g_last_sent_scale) > g_last_sent_scale * 0.05f);
        bool changed = !g_sent_prog_once || pm.food != g_last_sent_prog.food || pm.dna != g_last_sent_prog.dna ||
                       pm.parts_mask != g_last_sent_prog.parts_mask || cur_sp != g_last_sent_spent || scale_changed;
        if ((changed && now - g_last_prog_send >= 0.25) || now - g_last_prog_send >= 1.0) {
            net::Writer w;
            cell_rivals_logic::write_progress(w, pm);
            bool have_sc = std::isfinite(cur_sc) && cur_sc > 1e-6f && cur_sc < 1e9f;
            if (pm.plant >= 0 && (cur_sp || have_sc || g_fix_rivals_food_ack)) {
                cell_rivals_logic::write_progress_spent(w, cur_sp);
                if (have_sc || g_fix_rivals_food_ack)
                    w.f32(have_sc ? cur_sc : 0.f); // BUG-1807: reserved scale slot before the optional receipt
                if (g_fix_rivals_food_ack) {
                    w.u32(g_applied_rollback);
                    w.u32(world_id::tracker().cur.serial); // BUG-1916: echoed by updated hosts on denied meals
                }
            }
            if (rivals::send_faction_to(0, rivals::Stage::Cell, wire::rivals_faction::SK_PROGRESS, w)) {
                g_last_sent_prog = pm;
                g_last_sent_spent = cur_sp;
                g_last_sent_scale = cur_sc;
                g_sent_prog_once = true;
                g_last_prog_send = now;
                g_rv.progress_tx++;
            }
        }
    }
}

std::string rivals_status_line()
{
    cell_rivals_logic::ProgressMsg pm{};
    bool has = read_local_progress(pm);
    char b[460];
    snprintf(b, sizeof b,
             "cell_rivals: fix=%d active=%d food=%d bar=%.2f dna=%d parts=%04X pvp_out=%u pvp_in=%u pvp_blocked=%u "
             "pvp_kills=%u meat_drops=%u meat_chunks=%u rollbacks=%u/%u draft_starts=%u draft_unlocks=%u/%u "
             "queued_dna=%d paid_dna=%d wscale_safe=%d puppet_skips=%u puppets_clamped=%u fluid_clamps=%u "
             "peer_parts=%d masks=%u vac_blk=%u\n",
             (int)g_fix_cell_rivals, (int)rivals_active(), has ? pm.food : -1,
             has ? cell_rivals_logic::bar_fraction(pm.food) : 0.0f, has ? pm.dna : -1,
             has ? (unsigned)pm.parts_mask : 0u, g_rv.pvp_out, g_rv.pvp_in, g_rv.pvp_blocked, g_rv.pvp_kills,
             g_rv.meat_drops, g_rv.meat_chunks, g_rv.rollbacks_out, g_rv.rollbacks_in, g_rv.draft_starts,
             g_rv.draft_unlocks_sent, g_rv.draft_unlocks_applied, (int)g_transition.reward.queued, (int)g_transition.reward.paid,
             (int)g_fix_rivals_wscale_solo_safe, g_rv.wscale_puppet_pairs_skipped, g_rv.wscale_puppets_clamped,
             g_rv.fluid_box_clamps, (int)g_fix_rivals_peer_parts, g_rv.peer_part_masks,
             g_rv.peer_part_vacuums_blocked);
    return b;
}

std::string rivals_debug(const std::vector<std::string>& a)
{
    if (a.size() >= 4 && a[1] == "hit") {
        int tid = atoi(a[2].c_str());
        int dmg = atoi(a[3].c_str());
        bool ok = rivals_send_pvp_hit(tid, dmg, 4, true);
        return ok ? "rivals pvp hit sent\n" : "rivals pvp hit blocked\n";
    }
    if (a.size() >= 4 && a[1] == "tpabs") {
        uint8_t* av = in_cell() ? avatar() : nullptr;
        if (!av)
            return "no cell avatar\n";
        float x = (float)atof(a[2].c_str()), y = (float)atof(a[3].c_str());
        if (!std::isfinite(x) || !std::isfinite(y))
            return "invalid coords\n";
        stop_at(av, {x, y, 0.f});
        char b[96];
        snprintf(b, sizeof b, "moved to (%.1f %.1f)\n", x, y);
        return b;
    }
    if (a.size() >= 2 && a[1] == "payout") {
        if (!is_host())
            return "host only\n";
        uint8_t pid = a.size() >= 3 ? (uint8_t)atoi(a[2].c_str()) : rivals::draft_state().winner;
        int32_t pay = deliver_payout_host(pid, creature_save());
        char b[128];
        snprintf(b, sizeof b, "payout=%d queued_dna=%d paid_dna=%d\n", (int)pay, (int)g_transition.reward.queued,
                 (int)g_transition.reward.paid);
        return b;
    }
    std::string out = rivals_status_line();
    if (is_host()) {
        for (int i = 0; i < rivals::kMaxPlayers; i++) {
            if (!g_rp[i].reported)
                continue;
            char b[128];
            snprintf(b, sizeof b, "  p%d: food=%d bar=%.2f dna=%d parts=%04X kills=%u\n", i, g_rp[i].food,
                     cell_rivals_logic::bar_fraction(g_rp[i].food), g_rp[i].dna, (unsigned)g_rp[i].parts_mask,
                     (unsigned)g_rp[i].kills);
            out += b;
        }
    }
    return out;
}

} // namespace cellsync
