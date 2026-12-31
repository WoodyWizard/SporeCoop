// Portable decisions of the Cell stage sync (cellsync.cpp, modes.cpp), unit-tested in
// tests/cell_tests.cpp (make test). Each takes the switch of its fix (`coop.pool fix <name> 0|1`):
// false gives the old behaviour, so the unit test shows that it catches the bug.
#pragma once

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "party_difficulty_logic.h"

namespace cell_logic {

// Gameplay and diagnosis share this classification. A solid resource without AI is meat.
inline const char* resource_kind(int type, int ai)
{
    switch (type) {
    case 1: return "rock";
    case 3: return "plant";
    case 4: return "bubble";
    case 5: return "poison";
    case 6: return "part";
    case 7: return "nanite";
    case 2: return ai != 0 ? "creature" : "meat";
    default: return "other";
    }
}

// BUG-0083: a cell pool slot is live only in [0, highWater) and inside the allocation [0, capacity).
// The old test (`slot > highWater`) let slot == highWater through, one object past the used range.
inline bool slot_in_pool(uint32_t slot, uint32_t high_water, uint32_t capacity, bool fix)
{
    if (!fix)
        return slot <= high_water;
    return slot < high_water && slot < capacity;
}

// The full index includes the slot generation. The pool itself can be rebuilt
// at the very same address on an editor return, so cell_forget also retires its ticket.
struct CellRemovals {
    uintptr_t ticket = 0;
    uintptr_t pool = 0;
    uint32_t epoch = 0;
    std::unordered_set<uint32_t> indices;

    void reset()
    {
        ++ticket;
        indices.clear();
    }

    template<class Post, class Task>
    void request(uint32_t idx, uintptr_t base, uint32_t stage, Post post, Task drain)
    {
        if (pool != base || epoch != stage) {
            reset();
            pool = base;
            epoch = stage;
        }
        bool first = indices.empty();
        indices.insert(idx);
        if (first)
            post(drain, (void*)++ticket);
    }

    template<class Remove>
    void drain(void* arg, uintptr_t base, uint32_t stage, Remove remove)
    {
        if ((uintptr_t)arg != ticket)
            return;
        auto batch = std::exchange(indices, {});
        if (!base || base != pool || stage != epoch)
            return;
        for (auto idx : batch) {
            if ((uintptr_t)arg != ticket)
                break;
            remove(idx);
        }
    }
};

// BUG-0093: the slot argument of `coop.cell spawn <slot>`: a decimal number (no sign, nothing after
// it) of a slot inside the pool's live range [1, highWater) and below 4096. atoi took "99999" or
// "-1" and the command read a model pointer far outside the pool. The caller still checks that the
// slot holds a live cell (its index's low 16 bits are the slot).
inline bool parse_cell_slot(const char* s, uint32_t high_water, uint32_t* out)
{
    if (!s || !*s)
        return false;
    uint32_t v = 0;
    for (const char* p = s; *p; p++) {
        if (*p < '0' || *p > '9' || v > 100000)
            return false;
        v = v * 10 + (uint32_t)(*p - '0');
    }
    if (v == 0 || !slot_in_pool(v, high_water, 4096, true))
        return false;
    *out = v;
    return true;
}

// BUG-0032: the chunks of the host's state rounds (MSG_CELL_STATE {cycle, chunk, chunks}), unreliable.
// The guest removes the mirrors a round did not list only when it saw every chunk of that round; a
// chunk of an older round (reordered) is dropped instead of starting the round again.
struct Rounds {
    uint16_t cycle = 0xFFFF;
    bool started = false;
    std::bitset<256> got;

    enum Verdict { NEW_ROUND, SAME_ROUND, OLD_CHUNK };
    // a chunk arrived: which round it belongs to (the caller clears its "seen" set on NEW_ROUND)
    Verdict on_chunk(uint16_t c, uint8_t chunk, bool fix)
    {
        Verdict v = SAME_ROUND;
        if (!started || c != cycle) {
            // within 64 rounds behind (6 s at 10 Hz): a late chunk. Further back: the host started
            // counting again (a new session), take it as new.
            int16_t d = (int16_t)(uint16_t)(c - cycle);
            if (fix && started && d < 0 && d > -64)
                return OLD_CHUNK;
            cycle = c;
            started = true;
            got.reset();
            v = NEW_ROUND;
        }
        got.set(chunk);
        return v;
    }
    // the last chunk of the round arrived: may the unlisted mirrors be removed?
    bool complete(uint8_t chunks, bool fix) const
    {
        if (!fix)
            return true;
        for (unsigned i = 0; i < chunks; i++)
            if (!got.test(i))
                return false;
        return true;
    }
    void reset() { *this = Rounds{}; }
};

// BUG-0051: the guest's meals sent to the host and not yet in a total the host sent back.
// The host echoes the last meal number it applied (MSG_CELL_FOOD ack); the guest sets its total to
// host total + what is still on the way, instead of the host total alone (which took a fresh meal
// away again until the next total, a level down and up when the meal crossed a level line).
// BUG-0219: a host that sends no ack (0.7.2) never acknowledges a meal: the list is cleared instead
// of growing by one entry per meal for the whole session (also on the off side of pool.foodseq).
// false = the 0.7.3.0 code (coop.fix pool.meals_trim off, cell_tests --old-trim)
inline bool g_meals_trim = true;

struct Meals {
    uint32_t seq = 0;
    std::deque<std::pair<uint32_t, int>> unacked; // meal number, points

    uint32_t sent(int points)
    {
        if (++seq == 0)
            ++seq; // never emit 0 (legacy/unsequenced sentinel)
        if (points)
            unacked.push_back({seq, points});
        return seq;
    }
    // the change the guest applies to its own total for a host total (has_ack: a host that sends it)
    int diff(int host_total, bool has_ack, uint32_t ack, int pending, int local_total, bool fix)
    {
        if (!fix || !has_ack) {
            if (g_meals_trim)
                unacked.clear();
            return host_total - local_total;
        }
        while (!unacked.empty() && (int32_t)(ack - unacked.front().first) >= 0)
            unacked.pop_front();
        int on_way = pending;
        for (auto& m : unacked)
            on_way += m.second;
        return host_total + on_way - local_total;
    }
    // BUG-2147: drop stale unacked meals at world change while keeping per-connection seq monotonic.
    void clear_pending() { unacked.clear(); }
    void reset() { *this = Meals{}; }
};

// BUG-0041: the avatar's target size after a small respawn, scaled by the body factor (0.5 .. 1).
// `before` / `after`: the target size around the game's AddFoodPoints. A meal that crossed a level
// line made the game resize the avatar to the full size of the new level inside AddFoodPoints: the
// old code took that full size for the small one and divided it by the factor again (up to 2x).
struct Body {
    float factor;  // the new body factor (1: full size, nothing more to do)
    float target;  // the target size to write
};
inline Body regrow(float before, float after, float body, int amount, bool fix)
{
    bool resized = std::abs(after - before) > before * 0.01f;
    if (fix && resized)
        return {1.f, after}; // the game sized it for the new level: full size again
    if (amount <= 0 || body >= 1.f || after <= 0)
        return {body, after};
    float f = std::min(1.f, body + amount * 0.01f);
    float full = after / body;
    return {f, full * f};
}

// BUG-0061: a remote player's "knocked out" is refreshed every 0.25 s by its owner. Without a
// refresh for this long it is stale (the player left, its "up again" was lost).
constexpr double kKoStale = 2.0;
// BUG-0238: one late refresh (a retransmit under loss, a hitch) ended a running knockout after 2 s:
// the partner was drawn "up", counted as a helper, and the next refresh replayed the death effect.
// A knockout cannot outlive its own deadline (`left`, seconds still to run at the last refresh;
// the owner respawns when it runs out), so it is stale only after that plus a grace, never sooner
// than kKoStale. `left` is a byte of tenths (at most 25.5 s). grace off: the 2 s of BUG-0061.
constexpr double kKoGrace = 2.0;
inline bool ko_stale(double now, double refreshed, double left, bool fix, bool grace = true)
{
    if (!fix)
        return false;
    if (!grace)
        return now - refreshed > kKoStale;
    double l = std::clamp(std::isfinite(left) ? left : 0.0, 0.0, 25.5);
    return now - refreshed > std::max(kKoStale, l + kKoGrace);
}

// BUG-1630: large predators swallowing the player avatar whole (ExecuteInteraction kinds 9 / 10 with
// victim == avatar) bypassed DamageCell / KillCell and killed immediately without triggering knockout.
inline bool ko_victim_swallow_block(bool fix, bool in_cell, uint32_t kind, bool victim_is_avatar, bool att_is_puppet)
{
    return fix && in_cell && (kind == 9u || kind == 10u) && victim_is_avatar && !att_is_puppet;
}

// BUG-1631 / BUG-1807 (GD-04): per-player knockout cooldown after being revived (30 s) or timing out
// into a small respawn (45 s) in Cell Together mode so players cannot chain infinite revives or free
// timeout respawns; timeout respawns at half HP (3) and triggering KO requires a standing partner
// within kKoRescueMaxDist (80 m) to prevent cross-pool rescue teleports.
constexpr double kKoCooldown = 30.0;
constexpr double kKoTimeoutCooldown = 45.0;
constexpr int kKoRespawnHp = 3;
constexpr float kKoRescueMaxDist = 80.f;
inline bool ko_on_cooldown(double now, double cd_until, bool fix)
{
    return fix && std::isfinite(now) && std::isfinite(cd_until) && cd_until > 0.0 && now < cd_until;
}
inline double ko_cooldown_left(double now, double cd_until, bool fix)
{
    return ko_on_cooldown(now, cd_until, fix) ? (cd_until - now) : 0.0;
}
inline bool ko_partner_in_rescue_range(float dist)
{
    return std::isfinite(dist) && dist >= 0.f && dist <= kKoRescueMaxDist;
}
inline double ko_next_cooldown_until(double now, bool revived, bool fix)
{
    if (!fix || !std::isfinite(now))
        return 0.0;
    return now + (revived ? kKoCooldown : kKoTimeoutCooldown);
}

// BUG-1807 (GD-25): Cell proximity regeneration requires being out of combat for at least 5 s
// since the last damage taken and a standing helper partner within 8 m (tightened from 12 m).
constexpr double kRegenCombatCooldown = 5.0;
constexpr float kRegenRadius = 8.f;
inline bool regen_combat_ready(double now, double last_hurt_at)
{
    if (!std::isfinite(now))
        return false;
    if (!std::isfinite(last_hurt_at) || last_hurt_at <= 0.0)
        return true;
    double since = now - last_hurt_at;
    return since < 0.0 || since >= kRegenCombatCooldown;
}

// BUG-1685: exclude knocked-out partners, War enemies, and recent friendly-fire attackers from acting
// as proximity revive helpers (prevents killing a player in FF/Rivals melee from auto-reviving them).
constexpr double kFfReviveBlockSec = 15.0;
inline bool can_partner_revive(bool helper, bool partner_ko, bool at_war, double now, double last_ff_hit_at, bool fix)
{
    if (!helper)
        return true;
    if (partner_ko)
        return false;
    if (!fix)
        return true;
    if (at_war)
        return false;
    if (std::isfinite(now) && std::isfinite(last_ff_hit_at) && last_ff_hit_at > 0.0 &&
        (now - last_ff_hit_at) >= 0.0 && (now - last_ff_hit_at) < kFfReviveBlockSec)
        return false;
    return true;
}

// BUG-1685: while Knocked Out, block all aggressive/interactive ExecuteInteraction kinds where avatar is actor
// (downgraded to kind 1 contact push), keeping only kind 1 (push) and 0x11 (incoming poison tick).
inline bool ko_blocks_exec_inter(bool fix, bool downed, uint32_t kind, bool actor_is_avatar)
{
    if (!downed || !actor_is_avatar)
        return false;
    if (!fix)
        return kind == 9u || kind == 10u;
    return kind != 1u && kind != 0x11u;
}

// BUG-1686: preserve the player's plant/meat diet ratio when adjusting total food via set_food_total,
// instead of passing plant=false which shifts herbivores and omnivores toward Carnivore.
inline int preserve_plant_food(int cur_food, int cur_plant, int new_food, bool herb_only = false)
{
    if (new_food <= 0)
        return 0;
    if (cur_food > 0) {
        int clamped_plant = std::clamp(cur_plant, 0, cur_food);
        double ratio = (double)clamped_plant / (double)cur_food;
        int want = (int)std::lround(ratio * (double)new_food);
        return std::clamp(want, 0, new_food);
    }
    return herb_only ? new_food : 0;
}

// BUG-0160: a rotation matrix (row-major 3x3, a cell's +0x5C) as a quaternion. A zero or degenerate
// matrix (a cell whose rotation is not written yet) gave (0, 0, 0.5, 0): the other side's
// quat_to_mat drew the cell squashed to half its size. Fixed: the result is normalized, identity
// when there is nothing to normalize.
struct Quat {
    float x, y, z, w;
};
inline Quat mat_to_quat(const float* m, bool fix = true)
{
    if (fix) {
        float f = 0;
        for (int i = 0; i < 9; i++)
            f += m[i] * m[i];
        if (!std::isfinite(f) || f < 1e-6f)
            return {0, 0, 0, 1};
    }
    Quat q;
    float tr = m[0] + m[4] + m[8];
    if (tr > 0) {
        float s = std::sqrt(tr + 1.f) * 2;
        q = {(m[7] - m[5]) / s, (m[2] - m[6]) / s, (m[3] - m[1]) / s, 0.25f * s};
    } else if (m[0] > m[4] && m[0] > m[8]) {
        float s = std::sqrt(1.f + m[0] - m[4] - m[8]) * 2;
        q = {0.25f * s, (m[1] + m[3]) / s, (m[2] + m[6]) / s, (m[7] - m[5]) / s};
    } else if (m[4] > m[8]) {
        float s = std::sqrt(1.f + m[4] - m[0] - m[8]) * 2;
        q = {(m[1] + m[3]) / s, 0.25f * s, (m[5] + m[7]) / s, (m[2] - m[6]) / s};
    } else {
        float s = std::sqrt(1.f + m[8] - m[0] - m[4]) * 2;
        q = {(m[2] + m[6]) / s, (m[5] + m[7]) / s, 0.25f * s, (m[3] - m[1]) / s};
    }
    if (!fix)
        return q;
    float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!std::isfinite(n) || n < 1e-6f)
        return {0, 0, 0, 1};
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}

// BUG-0160: a cell's hp in the state's byte. A negative hp (an overkill bite) went out as 255 and
// the guest's mirror looked fully healthy until the dead flag came.
inline uint8_t hp_byte(int hp, bool fix = true) { return fix ? (uint8_t)std::clamp(hp, 0, 255) : (uint8_t)hp; }

// BUG-0160: where an off-screen marker's arrow goes on the screen edge. (dx, dy) is the target's
// screen position from the centre (cx, cy); (mx, my) the margins; (tx, ty) the smallest |dx| / |dy|
// that counts. A NaN position (world_to_screen of a NaN, a camera not set up) gave k = 1e9 and an
// out-of-range float-to-int conversion. Fixed: false for a non-finite position, the point is
// clamped to the screen.
inline bool edge_point(float cx, float cy, float dx, float dy, float mx, float my, float tx, float ty, float& x, float& y,
                       bool fix = true)
{
    if (fix && (!std::isfinite(dx) || !std::isfinite(dy)))
        return false;
    float k = std::min(std::fabs(dx) > tx ? (cx - mx) / std::fabs(dx) : 1e9f, std::fabs(dy) > ty ? (cy - my) / std::fabs(dy) : 1e9f);
    x = cx + dx * k;
    y = cy + dy * k;
    if (fix) {
        x = std::clamp(x, 0.f, 2 * cx);
        y = std::clamp(y, 0.f, 2 * cy);
    }
    return true;
}

// BUG-0174: the key PopulateTiles (0xE7D370) sorts its tile lists by: the layer, the level and the
// tile coordinates as bytes, compared as a signed int (docs/re/cell.md#cell-partner-tiles).
inline int32_t tile_key(int32_t layer, int32_t level, int32_t x, int32_t y)
{
    return (int32_t)(((uint32_t)layer << 24) | (((uint32_t)level & 0xFF) << 16) | (((uint32_t)x & 0xFF) << 8) |
                     ((uint32_t)y & 0xFF));
}

// BUG-0174: is `key` in a game tile list (a sorted vector of {key, tile object index} pairs between
// begin and end)? The host's list and the partners' lists must not populate the same tile twice.
inline bool tile_list_has(const int32_t* begin, const int32_t* end, int32_t key)
{
    if (!begin || !end || end <= begin || ((end - begin) & 1))
        return false;
    std::ptrdiff_t lo = 0, hi = (end - begin) / 2;
    while (lo < hi) {
        std::ptrdiff_t mid = (lo + hi) / 2;
        int32_t k = begin[mid * 2];
        if (k == key)
            return true;
        if (k < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return false;
}

// Class BUG-0420 (a world event on one cell acted on more than once): a once-only ledger of the cells
// a player's game already acted on, by pool index (generation included), for `ttl` seconds.
//  * BUG-0632: a guest's lethal bite (ACT_BREAK / ACT_KILL) arrives 2-3 times while the guest keeps
//    biting the mirror; the host's break does not set the dying flag until its animation ends, so the
//    second one broke the cell again (a second death, a second loot drop). The host applies a kill of
//    an index once, the guest sends it once.
//  * BUG-0636: the guest's mirror of a cell it ate was made again from the next state chunk before the
//    host's state dropped it, and eaten again. The guest keeps a tombstone of the host indices it ate
//    and makes no mirror of them until the host stops listing them (or the ttl ends).
// `first(key, now, fix)`: true the first time (records it); with fix false always true (the old code).
struct Once {
    double ttl = 5.0;
    std::unordered_map<uint32_t, double> at; // key -> when it was acted on

    explicit Once(double t = 5.0) : ttl(t) {}
    bool has(uint32_t key, double now) const
    {
        auto it = at.find(key);
        return it != at.end() && now - it->second < ttl;
    }
    bool first(uint32_t key, double now, bool fix)
    {
        if (!fix)
            return true;
        if (has(key, now))
            return false;
        at[key] = now;
        if (at.size() > 512)
            prune(now);
        return true;
    }
    void drop(uint32_t key) { at.erase(key); }
    void prune(double now)
    {
        for (auto it = at.begin(); it != at.end();)
            it = now - it->second >= ttl ? at.erase(it) : std::next(it);
    }
    void reset() { at.clear(); }
};

// BUG-0792: the spot of session player `id` next to the spawn anchor (the host's cell), so that 3-4 players placed
// after a load or a knockout respawn do not land on one spot: the host (0) at the anchor, guests 1-3 on a ring of
// `radius` at 0, 120 and 240 degrees, later ids on wider rings. Radius clamped to 3..20 (not finite: 4).
inline void player_spawn_offset(int id, float radius, float* dx, float* dy)
{
    if (!(radius == radius) || radius > 1e6f || radius < -1e6f)
        radius = 4.f;
    radius = radius < 3.f ? 3.f : radius > 20.f ? 20.f : radius;
    *dx = *dy = 0.f;
    if (id <= 0)
        return;
    int slot = (id - 1) % 3, ring = (id - 1) / 3;
    float r = radius * (1.f + 0.5f * (float)ring);
    static const float kC[3] = {1.f, -0.5f, -0.5f}, kS[3] = {0.f, 0.8660254f, -0.8660254f};
    *dx = r * kC[slot];
    *dy = r * kS[slot];
}

// BUG-2254: Spawn invulnerability duration (3 s) granted on fresh live avatar (RebuildLevel / respawn)
// and on join_after_load() / join_partner() teleports, enforced across DamageCell, EatChunk, Break, Swallow, and Zap.
constexpr double kSpawnInvulnSec = 3.0;

inline bool spawn_invuln_active(bool k_invuln_flag, double now, double invuln_until, bool fix = true)
{
    if (!fix)
        return k_invuln_flag;
    if (k_invuln_flag)
        return true;
    return std::isfinite(now) && std::isfinite(invuln_until) && invuln_until > 0.0 && now < invuln_until;
}

struct SpawnPoint2D {
    float x = 0.f;
    float y = 0.f;
};

constexpr float kSpawnThreatScanRadius = 12.f;
constexpr float kSpawnPeerMinDist = 4.5f;

// BUG-2254: Sample 8 angles around an anchor at the spawn radius and pick the point maximizing
// distance to the nearest hostile/carnivore/poison cell while preserving 3-4p peer slot spacing.
inline SpawnPoint2D pick_safe_spawn_offset(float anchor_x, float anchor_y, float base_dx, float base_dy,
                                           const SpawnPoint2D* threats, size_t n_threats,
                                           const SpawnPoint2D* peers = nullptr, size_t n_peers = 0,
                                           bool fix = true)
{
    if (!std::isfinite(base_dx) || !std::isfinite(base_dy))
        base_dx = 4.f, base_dy = 0.f;
    if (!fix || !threats || n_threats == 0 || !std::isfinite(anchor_x) || !std::isfinite(anchor_y))
        return {base_dx, base_dy};
    float r = std::hypot(base_dx, base_dy);
    if (!std::isfinite(r) || r < 1.f)
        r = 4.f;
    const float base_ang = std::atan2(base_dy, base_dx);
    constexpr float kStep = 6.28318530717958647692f / 8.f;

    auto eval = [&](float ox, float oy, bool& crowded_peer) -> float {
        const float px = anchor_x + ox;
        const float py = anchor_y + oy;
        float min_d2 = 1e30f;
        for (size_t i = 0; i < n_threats; ++i) {
            if (!std::isfinite(threats[i].x) || !std::isfinite(threats[i].y))
                continue;
            float dx = px - threats[i].x, dy = py - threats[i].y;
            float d2 = dx * dx + dy * dy;
            if (d2 < min_d2)
                min_d2 = d2;
        }
        crowded_peer = false;
        if (peers && n_peers > 0) {
            const float pmin2 = kSpawnPeerMinDist * kSpawnPeerMinDist;
            for (size_t i = 0; i < n_peers; ++i) {
                if (!std::isfinite(peers[i].x) || !std::isfinite(peers[i].y))
                    continue;
                float dx = px - peers[i].x, dy = py - peers[i].y;
                if (dx * dx + dy * dy < pmin2) {
                    crowded_peer = true;
                    break;
                }
            }
        }
        return min_d2;
    };

    SpawnPoint2D best_any{base_dx, base_dy};
    float best_any_d2 = -1.f;
    SpawnPoint2D best_free{base_dx, base_dy};
    float best_free_d2 = -1.f;
    bool have_free = false;
    for (int k = 0; k < 8; ++k) {
        float ox = (k == 0) ? base_dx : (r * std::cos(base_ang + (float)k * kStep));
        float oy = (k == 0) ? base_dy : (r * std::sin(base_ang + (float)k * kStep));
        bool crowded_peer = false;
        float d2 = eval(ox, oy, crowded_peer);
        if (d2 > best_any_d2 + 1e-4f) {
            best_any_d2 = d2;
            best_any = {ox, oy};
        }
        if (!crowded_peer && (!have_free || d2 > best_free_d2 + 1e-4f)) {
            have_free = true;
            best_free_d2 = d2;
            best_free = {ox, oy};
        }
    }
    if (have_free && (best_free_d2 >= 9.f || best_any_d2 < 9.f))
        return best_free;
    return best_any;
}

// BUG-0959: the word of the host's trace line for a guest's kill (MSG_CELL_EAT). A kill of a knocked-out guest is
// refused (BUG-0714 / BUG-0509) and says so; before, it said "applied" and then the next line refused it.
inline const char* kill_word(bool again, bool alive, bool knocked_out)
{
    return again ? "refused (killed here already)"
           : !alive ? "refused (gone or dying here)"
           : knocked_out ? "refused (knocked out)"
                         : "applied";
}

// BUG-0975: the number of tiles PopulateTiles 0xE7D370 would write for its active set (0xE5FA80: nine groups,
// layer 0 at levels base+2, +1, 0, -1 from the view box doubled, layer 1 at base+4 .. base from the background
// box, each group the tiles of size tile_sizes[level] / world_scale * step(level - level_of_food) * 0.85 that
// cover the box, 0xE5F610 / 0xE5FA00). The game writes them into a stack buffer of 511 entries without a
// bound: right after a fall of several levels at once (a guest at food 327 joining a host at food 0) the
// world scale G+0x514C is still the old level's (it eases to the new one over ~3 s) and the lowest levels'
// tiles are tiny: thousands of entries, the stack is overwritten up to its top (0xC0000005 at 0x00E5FA50).
// `vb`: Simulator::Cell::ViewBoxes (12 floats), `sizes`: the game's tile size table (>= 16 levels).
inline int level_of_food(int food) { return food >= 1000 ? 10 : food < 0 ? 1 : 1 + food / 100; }
// BUG-1771 (EARLY-03): GetScaleDifference (0xE57400) formula clamp(other_level - self_level + 2, 0, 4).
inline int scale_diff_levels(int self_level, int other_level)
{
    int d = other_level - self_level + 2;
    return d < 0 ? 0 : d > 4 ? 4 : d;
}
inline double active_tiles(int base, int food, float world_scale, const float* vb, const float* sizes, int n_sizes)
{
    if (!vb || !sizes || !(world_scale > 0.f) || !std::isfinite(world_scale))
        return 1e9;
    for (int i = 0; i < 12; i++)
        if (!std::isfinite(vb[i]))
            return 1e9;
    auto step = [](int d) { // 0xE51FD0
        return d <= -1 ? 1.0 : d == 0 ? 0.5 : d == 1 ? 0.25 : d == 2 ? 0.125 : d == 3 ? 0.0625 : 0.03125;
    };
    int lof = level_of_food(food);
    double total = 0;
    static const int kLayer0[4] = {2, 1, 0, -1}, kLayer1[5] = {4, 3, 2, 1, 0};
    for (int layer = 0; layer < 2; layer++) {
        double x0, y0, x1, y1;
        if (layer == 0) { // the visible box doubled about its centre
            double cx = (vb[0] + vb[3]) * 0.5, cy = (vb[1] + vb[4]) * 0.5, w = vb[3] - vb[0], h = vb[4] - vb[1];
            x0 = cx - w, x1 = cx + w, y0 = cy - h, y1 = cy + h;
        } else {
            x0 = vb[6], y0 = vb[7], x1 = vb[9], y1 = vb[10];
        }
        const int* offs = layer == 0 ? kLayer0 : kLayer1;
        for (int k = 0; k < (layer == 0 ? 4 : 5); k++) {
            int level = base + offs[k];
            if (level < 0 || level >= n_sizes)
                return 1e9;
            double size = (double)sizes[level] / world_scale * step(level - lof) * 0.85;
            if (!(size > 0))
                return 1e9;
            double f = 1.0 / size;
            double nx = std::ceil(f * x1) - std::floor(f * x0), ny = std::ceil(f * y1) - std::floor(f * y0);
            if (nx > 0 && ny > 0)
                total += nx * ny;
        }
    }
    return total;
}
constexpr int kActiveTileCap = 480; // the game's buffer holds 511 (0x27F4 bytes of 20-byte entries)

// BUG-1309: the host's Cell state to one guest, paced to what the guest's link carries. A round of the host's
// state (MSG_CELL_STATE, unreliable chunks of 14 cells, 63 bytes each) went out whole ten times a second: ~400 cells
// at level 1 are ~260 KB/s, and a 512 kbit/s link (64 KB/s) carries a quarter. A link's queue drops what does not
// fit; the chunks of a round go out in pool order every time, so the same first ~7 chunks arrived in every round
// and the rest never: the guest kept ~100 of the host's ~400 cells (spread over the whole pool, not the nearest)
// and removed the others a second after they came (lab evo_screens_switch_slow: "c: 247 missing on the guest").
// Now a guest's round is nearest first, and the host sends it no faster than its link carries:
//  * the rate (bytes/s of cell state) follows the connection's own loss counters (Connection::stats): a window
//    with over kCutLoss of the packets lost is congestion, the rate becomes what of the cell state got through
//    (sent x (1 - loss)) x kCutKeep; a window under kRaiseLoss while the state used its rate raises it by kRaise;
//    above kCeil it is unlimited again (whole rounds every tick, as before). A lossy link that is not full (random
//    loss of a few %) never reaches kCutLoss and keeps whole rounds;
//  * a round lists at most the nearest cells that its rate sends in kRoundSpan (the guest removes a mirror that no
//    complete round listed, or that was not listed for 1 s), and goes out over several ticks within its tokens
//    (a burst of at most kBurst seconds of the rate: a link's queue holds a few hundred ms).
struct LinkPace {
    static constexpr double kUnlimited = 1e12;
    static constexpr double kWindow = 0.5;     // s between two looks at the loss counters
    static constexpr double kCutLoss = 0.15;   // loss fraction of a window that is congestion
    static constexpr double kRaiseLoss = 0.03; // loss fraction under which the rate may grow
    static constexpr double kCutKeep = 0.85;   // the share of what got through that the new rate keeps
    static constexpr double kRaise = 1.15;     // per window without loss
    static constexpr double kHold = 1.5;       // s after a cut without another cut (the loss of before still counts in)
    static constexpr double kFloor = 12e3;     // bytes/s: never slower (a round of the nearest ~70 cells every 0.4 s)
    static constexpr double kCeil = 2e6;       // bytes/s: above this, unlimited
    static constexpr double kRoundSpan = 0.4;  // s: a round is at most this much of the rate
    static constexpr double kBurst = 0.25;     // s of the rate: the tokens a tick may hold
    static constexpr size_t kPerCell = 66;     // bytes on the wire per cell (63 + its share of the chunk and packet headers)

    double rate = kUnlimited;
    double tokens = 0;
    double win_at = -1, hold_until = -1;
    uint32_t win_sent = 0, win_lost = 0;
    uint64_t win_cell = 0;
    uint32_t cuts = 0, raises = 0;
    float last_loss = 0;

    bool limited() const { return rate < kUnlimited; }
    // the connection's packets sent / lost so far and the cell state bytes sent to this guest so far (all
    // monotonic); true when the rate was cut in this call
    bool observe(double now, uint32_t sent, uint32_t lost, uint64_t cell_bytes)
    {
        if (win_at < 0) {
            win_at = now;
            win_sent = sent;
            win_lost = lost;
            win_cell = cell_bytes;
            return false;
        }
        double dt = now - win_at;
        if (dt < kWindow)
            return false;
        uint32_t dp = sent - win_sent, dl = lost - win_lost;
        uint64_t dc = cell_bytes - win_cell;
        win_at = now;
        win_sent = sent;
        win_lost = lost;
        win_cell = cell_bytes;
        if (dp < 15)
            return false; // too few packets to tell
        double loss = std::min(1.0, (double)dl / dp);
        last_loss = (float)loss;
        double cell_rate = dc / dt;
        if (loss > kCutLoss) {
            if (now < hold_until)
                return false;
            double got = cell_rate * (1.0 - loss) * kCutKeep;
            double next = std::max(kFloor, std::min(rate, got));
            hold_until = now + kHold;
            if (next < rate) {
                rate = next;
                tokens = std::min(tokens, rate * kBurst);
                cuts++;
                return true;
            }
            return false;
        }
        if (loss < kRaiseLoss && limited() && cell_rate >= 0.7 * rate) { // the state used its rate: room for more?
            rate *= kRaise;
            raises++;
            if (rate > kCeil)
                rate = kUnlimited;
        }
        return false;
    }
    // a tick of dt s: the bytes it may send
    void refill(double dt)
    {
        if (!limited())
            return;
        tokens = std::min(tokens + rate * std::max(0.0, dt), rate * kBurst);
    }
    // the most cells a new round may list (of `want`)
    size_t round_cells(size_t want) const
    {
        if (!limited())
            return want;
        size_t n = (size_t)(rate * kRoundSpan / kPerCell);
        return std::min(want, std::max<size_t>(14, n));
    }
    // a chunk of `bytes` may go now (unlimited: always; else while the tokens last, one chunk over is fine)
    bool may_send() const { return !limited() || tokens > 0; }
    void spent(size_t bytes)
    {
        if (limited())
            tokens -= (double)bytes;
    }
};

// BUG-1333 (cellsync_kin.cpp): this game's own cell (the kind-5 answer S+0x10) as the population last saw it, and the
// one before. For `window` s after it changed, a partner whose cell is still the previous one is on its way to follow
// the change (a guest without a cell of its own, BUG-0508): its kin get the world's cell, not the one it is leaving.
struct OwnCellFollow {
    uint32_t now_key[3] = {}, prev_key[3] = {};
    double changed_at = -1e9;
    // the population sees `key` as this game's own cell at time t
    void seen(const uint32_t key[3], double t)
    {
        if (key[0] == now_key[0] && key[1] == now_key[1] && key[2] == now_key[2])
            return;
        if (now_key[0]) {
            std::copy(now_key, now_key + 3, prev_key);
            changed_at = t;
        }
        std::copy(key, key + 3, now_key);
    }
    // a partner with cell `k` at time t follows the change (gets the world's kin)
    bool follows(const uint32_t k[3], double t, double window) const
    {
        return prev_key[0] && k[0] == prev_key[0] && k[1] == prev_key[1] && k[2] == prev_key[2] && t - changed_at < window;
    }
};

// ---- the Cell audit fixes of 0.7.17 (BUG-1507..1514): their decisions (tests/cell_tests.cpp audit_0717) ----

// BUG-1507 (CELL-4): a guest's own editor spend the host keeps while it has no Cell game: it goes when the host left
// the Cell stage (no Cell game, no editor), or, back in Cell, when it came in another world
inline bool owed_drop(bool fix, bool cell_or_editor, bool in_cell, uint32_t owed_world, uint32_t world)
{
    return fix && (!cell_or_editor || (in_cell && owed_world && world && owed_world != world));
}

// BUG-2255: Bounded buffer for incoming guest meals arriving during the 1-2 s window after Host
// enters Cell Editor before Guest flips to solo pool. Applied via AddFoodPoints on return to Cell.
constexpr size_t kMaxEditorFoodBuf = 64;
struct EditorFoodEntry {
    uint8_t from = 0;
    int amount = 0;
    bool plant = false;
    bool has_meal = false;
    uint32_t meal = 0;
    uint32_t world = 0;
};

inline bool should_buffer_editor_food(bool fix, bool host_in_cell_session, bool in_editor, bool test_away,
                                      bool own_progress_on, bool rivals_on, bool peer_elsewhere, int amount)
{
    return fix && host_in_cell_session && in_editor && !test_away && !own_progress_on && !rivals_on &&
           !peer_elsewhere && amount > 0 && amount < 1000;
}

struct EditorFoodBuf {
    std::deque<EditorFoodEntry> entries;

    bool push(uint8_t from, int amount, bool plant, bool has_meal, uint32_t meal, uint32_t world)
    {
        if (amount <= 0 || amount >= 1000 || entries.size() >= kMaxEditorFoodBuf)
            return false;
        entries.push_back({from, amount, plant, has_meal, meal, world});
        return true;
    }

    void erase_player(uint8_t from)
    {
        entries.erase(std::remove_if(entries.begin(), entries.end(),
                                     [from](const EditorFoodEntry& e) { return e.from == from; }),
                      entries.end());
    }

    void drop_stale(bool cell_or_editor, bool in_cell, uint32_t cur_world)
    {
        if (!cell_or_editor) {
            entries.clear();
            return;
        }
        if (in_cell && cur_world != 0) {
            entries.erase(std::remove_if(entries.begin(), entries.end(),
                                         [cur_world](const EditorFoodEntry& e) {
                                             return e.world != 0 && e.world != cur_world;
                                         }),
                          entries.end());
        }
    }

    std::deque<EditorFoodEntry> take_all() { return std::exchange(entries, {}); }
    void clear() { entries.clear(); }
    bool empty() const { return entries.empty(); }
    size_t size() const { return entries.size(); }
};

// BUG-1510 (CELL-8): a list's entry of a tile holds its cells (a starved tile never; a shadow neither, with the fix)
inline bool tile_entry_populated(bool starved, bool shadow, bool fix) { return !starved && !(fix && shadow); }

// BUG-1511 (CELL-9): the game's break / swallow states (+0x18C, BreakOrSwallow): such a cell is dying
inline bool breaking_state(int st) { return st == 7 || st == 8 || st == 9; }

// BUG-2253: Cell Together Symbiosis KO helpers and spawn anchors must ignore stale Rivals War
// diplomacy unless Cell stage itself is running in Rivals mode.
inline bool effective_cell_war(bool rivals_active, bool at_war, bool fix = true)
{
    return fix ? (rivals_active && at_war) : at_war;
}

// BUG-2253: Mating / egg-laying animation IDs (+0x1B0) during which the avatar is in a protected cutscene.
inline bool is_mating_anim(uint32_t anim)
{
    return anim == 0x41u || anim == 0x42u || anim == 0x29u;
}

inline bool is_mating_or_cine_locked(bool lock_17c, bool lock_188, uint32_t anim)
{
    return lock_17c || lock_188 || is_mating_anim(anim);
}

// BUG-1956 / BUG-2253: zero HP, break state, invulnerability, and mating/cinematic locks (+0x17C, +0x188,
// mating/egg animations 0x41/0x42/0x29) reject incoming hits.
inline bool can_take_player_hit(int hp, bool invulnerable, bool dying, bool dead, int state,
                                bool lock_17c = false, bool lock_188 = false, uint32_t anim = 0,
                                bool fix_mating_lock = true)
{
    if (!(hp > 0 && !invulnerable && !dying && !dead && !breaking_state(state)))
        return false;
    if (fix_mating_lock && is_mating_or_cine_locked(lock_17c, lock_188, anim))
        return false;
    return true;
}

// BUG-1512 (CELL-11): the factor that brings a partner's pose (its world scale) into ours; 1 when either is not sane
inline float partner_scale_k(float theirs, float own)
{
    // BUG-1834: the observed range includes the entire last tier (docs/re/cell.md#cell-kin-test-units).
    // Bounding both operands also rejects non-finite values and keeps the ratio at most 30000.
    if (!(theirs >= 0.5f && theirs <= 15000.f && own >= 0.5f && own <= 15000.f))
        return 1.f;
    return theirs / own;
}

// BUG-1513 (CELL-13): the flags of one cell of MSG_CELL_STATE: 1 dying, 2 dead, 4 a player's product, 8 the receiver's
// own product (an older guest reads only 1, 2, 4); bit 7 (0x80, BUG-1649) marks a player's mate cell so guests never
// collide with, bite, chunk-eat or swallow another player's mate.
constexpr uint8_t kStateFlagMate = 0x80u;
inline uint8_t state_flags(bool dying, bool dead, bool product, bool own_product, bool is_mate = false)
{
    return (uint8_t)((dying ? 1 : 0) | (dead ? 2 : 0) | (product ? 4 : 0) | (product && own_product ? 8 : 0) |
                     (is_mate ? kStateFlagMate : 0));
}

// BUG-1514 (CELL-14): EatFood's shrink in place (0xE7DFDB): level L -> L - 1, target size times sizes[L-1] / sizes[L];
// false: not a one-level shrink of a level of the table (17 levels)
inline bool plant_shrink(int level, int new_level, const float* sizes, float& factor)
{
    if (!sizes || new_level != level - 1 || new_level < 0 || level > 16 || !(sizes[level] > 0.f))
        return false;
    factor = sizes[new_level] / sizes[level];
    return std::isfinite(factor) && factor > 0.f;
}

// BUG-1832: a shared plant can lose several levels between snapshots. Never grow back a
// locally predicted bite when an older snapshot arrives. A new pool generation starts fresh.
inline bool plant_level_decreased(int local, int host)
{
    return host >= 0 && host < local && local <= 16;
}

// BUG-1408: a guest's game made its tiles while its population was the host's (h_Populate refuses the gameplay
// markers while the guest mirrors the host): a guest that starts its own pool (the host away, a Cell world of its own)
// keeps those tile objects, and the game populates a tile only when it makes it, so they stay empty (the own pool held
// only the cells of the few tiles made later at the edge, and lost them all when those tiles went). The tiles whose
// population was refused are noted; the guest's own pool populates them again when it starts with none of the host's
// cells (no mirror released, or another world), a few per tile pass.
struct RefusedTiles {
    uintptr_t pool_id = 0;            // BUG-2244: active cCellGame* owning these tile pool indices
    std::unordered_set<uint32_t> idx; // tile objects (pool G+0x38 indices) made while the population was refused

    // BUG-2244 / BUG-1707: clear refused tile indices whenever the Cell game instance changes (or 0 on exit)
    // to prevent generation-1 tile-pool ABA across worlds without wiping fresh tiles recorded during RebuildLevel.
    bool bind_pool(uintptr_t cur_pool)
    {
        if (cur_pool == pool_id)
            return false;
        idx.clear();
        pool_id = cur_pool;
        return true;
    }

    // one PopulateTile call ended: `refused` when a gameplay marker of it was refused, else the tile has its own cells
    void on_populated(uint32_t tile, bool refused)
    {
        if (refused)
            idx.insert(tile);
        else
            idx.erase(tile);
    }
    bool has(uint32_t tile) const { return idx.count(tile) != 0; }
    // drop the indices `alive` refuses (tile objects freed since; the pool reuses slots)
    template <class Alive> void prune(Alive alive)
    {
        for (auto it = idx.begin(); it != idx.end();)
            it = alive(*it) ? std::next(it) : idx.erase(it);
    }
};

// BUG-1408 / B10.5: the solo start refills the refused tiles when the guest's pool has too few released mirrors or
// too few edible food cells (e.g. host entered Cell Editor with sparse mirrors near guest), or when playing another
// Cell world.
constexpr uint32_t kSoloRefillMinReleased = 8;
constexpr uint32_t kSoloRefillMinFood = 4;
inline bool solo_refill_due(bool fix, uint32_t released, bool elsewhere, uint32_t released_food = UINT32_MAX)
{
    return fix && (released < kSoloRefillMinReleased || released_food < kSoloRefillMinFood || elsewhere);
}

// B10.5: after exiting solo mode (host returns from Cell Editor), hold the stray purge briefly until the host sends
// a healthy set of nearby mirrors or the grace window expires, so local food does not vanish on an empty first packet.
constexpr double kPostSoloGraceSec = 2.0;
constexpr uint32_t kPostSoloHealthyMirrors = 6;
inline bool post_solo_purge_ready(double now, double grace_until, uint32_t near_mirrors)
{
    return grace_until <= 0.0 || now >= grace_until || near_mirrors >= kPostSoloHealthyMirrors;
}

// BUG-1408: how many refused tiles one tile pass populates: at most `per_pass`, none at or above the pool budget
inline uint32_t solo_refill_take(uint32_t pending, uint32_t per_pass, uint32_t live, uint32_t cap)
{
    if (live >= cap)
        return 0;
    return std::min(pending, per_pass);
}

// BUG-1538: Cell DNA is DNAForFood(food) - spent (S+0x2C). Clamping the upper bound `spent <= dna_for_food` guarantees
// DNA never goes negative (concurrent shared-pool editor spends, own-wallet expiry fallback, or a guest food drop after
// an un-acked meal is refused), while preserving negative `spent` from selling starting parts in the Cell editor.
inline int clamp_spent(int spent, int dna_for_food, bool fix)
{
    if (!fix || dna_for_food < 0)
        return spent;
    return std::min(spent, dna_for_food);
}

// BUG-1538: what spent count a guest wants to show from wsync's `cell_spent` (`host_spent`), `cell_spent_own`
// (`own_spent`, received `own_age` seconds ago; < 0 if never heard), and its own unacked editor spend (`pending`).
// Before BUG-1538, `own_spent` expired at 5.0 s while wsync cached `host_spent` for 6.0 s (kForget), so a 5-6 s gap
// (host in editor) added `pending` onto `host_spent` and drove DNA negative; with `fix_nonneg`, `own_spent` outlives
// wsync's cache (`max_age = 7.0`) and the result is capped at `dna_for_food`.
constexpr int kMinCellEditorSpend = -500;
constexpr int kMaxCellEditorSpend = 10000;

inline bool valid_cell_editor_spend(int spent)
{
    return spent != 0 && spent >= kMinCellEditorSpend && spent < kMaxCellEditorSpend;
}

inline int guest_want_spent(int host_spent, int own_spent, double own_age, int pending, bool fix_guest_spend,
                            bool fix_nonneg, int dna_for_food, bool* clamped = nullptr, bool own_known = false)
{
    const double max_age = fix_nonneg ? 7.0 : 5.0;
    int base = ((own_known || own_spent >= 0) && own_age < max_age) ? own_spent : host_spent;
    int raw = fix_guest_spend ? base + pending : base;
    int out = clamp_spent(raw, dna_for_food, fix_nonneg);
    if (clamped)
        *clamped = (out != raw);
    return out;
}

// BUG-1394: Cell_RescaleAbout (0x00E6DB70, docs/re/cell.md#cell-rescale-centre) shifts the whole world by a snapped
// recentering vector C whenever the local camera point cCellUI+0x48 has |p|^2 > 1e6 (1000 m from origin). In co-op
// each peer has its own camera, so one peer >1000 m from origin would shift its world origin while a partner near the
// origin stays at (0,0,0), splitting the shared coordinate frame. Holding cCellUI+0x48 at (0,0,0) across WorldScaleStep
// forces C = (0,0,0) for every connected peer, then restores cCellUI+0x48 scaled by (old_scale / new_scale).
constexpr float kRescaleOriginMaxR2 = 1e6f;

inline bool rescale_needs_origin_hold(bool fix, bool connected, bool moving, float cam_x, float cam_y, float cam_z)
{
    if (!fix || !connected || !moving)
        return false;
    if (!std::isfinite(cam_x) || !std::isfinite(cam_y) || !std::isfinite(cam_z))
        return false;
    float r2 = cam_x * cam_x + cam_y * cam_y + cam_z * cam_z;
    return r2 > kRescaleOriginMaxR2;
}

inline void rescale_restore_cam(const float saved[3], float old_scale, float new_scale, float out[3])
{
    float inv = (std::isfinite(old_scale) && std::isfinite(new_scale) && old_scale > 0.f && new_scale > 0.f)
                    ? (old_scale / new_scale)
                    : 1.f;
    out[0] = saved[0] * inv;
    out[1] = saved[1] * inv;
    out[2] = saved[2] * inv;
}

// BUG-0899: Cell friendly fire (PvP hits carried on MSG_CELL_HIT).
// Real cell pool indices have slot < 4096 and never collide with 0xFFFFFF00..0xFFFFFF07
// (or 0xFFFFFFFF, which host -> guest already uses for hurt_avatar).
constexpr uint32_t kPvpTargetBase = 0xFFFFFF00u;
constexpr uint32_t kPvpTargetMask = 0xFFFFFFF8u;
constexpr double kPvpCooldown = 0.45;

inline uint32_t encode_pvp_target(uint8_t player_id)
{
    return kPvpTargetBase | (uint32_t)(player_id & 7u);
}

inline bool decode_pvp_target(uint32_t idx, uint8_t* out_player)
{
    if ((idx & kPvpTargetMask) != kPvpTargetBase || idx == 0xFFFFFFFFu)
        return false;
    if (out_player)
        *out_player = (uint8_t)(idx & 7u);
    return true;
}

constexpr int kMaxPvpFfDmg = 10;

inline int pvp_damage(int raw)
{
    return std::clamp(raw <= 0 ? 1 : raw, 1, 255);
}

// BUG-1705: Host-authoritative cap for Together friendly-fire MSG_CELL_HIT damage.
inline int pvp_ff_damage(int raw)
{
    return std::clamp(raw <= 0 ? 1 : raw, 1, kMaxPvpFfDmg);
}

// BUG-1955: only tagged hits are unambiguously Together friendly fire. The older
// untagged format also carries NPC damage, which must still work with friendly fire off.
inline int forwarded_hit_damage(int raw, bool tagged, bool ff_on, bool rivals)
{
    if (!tagged)
        return raw;
    return ff_on && !rivals && raw > 0 ? pvp_ff_damage(raw) : 0;
}

inline bool pvp_hit_ready(double now, double last_hit)
{
    return last_hit <= 0.0 || (now - last_hit) >= kPvpCooldown;
}

// BUG-1705: Host-authoritative per-(attacker, target) PvP cooldown enforcement so spammed
// MSG_CELL_HIT / SK_PVP_HIT packets cannot one-shot a peer in a single frame.
struct HostPvpCooldown {
    double last[8][8] = {};

    bool ready_and_stamp(uint8_t attacker, uint8_t target, double now)
    {
        if (attacker >= 8 || target >= 8 || !std::isfinite(now))
            return false;
        if (!pvp_hit_ready(now, last[attacker][target]))
            return false;
        last[attacker][target] = now;
        return true;
    }

    void clear_player(uint8_t id)
    {
        if (id >= 8)
            return;
        for (int i = 0; i < 8; i++) {
            last[id][i] = 0.0;
            last[i][id] = 0.0;
        }
    }

    void clear()
    {
        for (int i = 0; i < 8; i++)
            for (int j = 0; j < 8; j++)
                last[i][j] = 0.0;
    }
};

// BUG-1705 (CELL-01): Spore's Cell_EpicWeakPart (0x00E732D0 -> 0x00E69F90) dereferences NULL
// unless vic+0x108 matches GetSpecialRes(0x14) with part_b in {6,7} or GetSpecialRes(0x18) with part_b in {8..13}.
inline bool epic_weak_part_valid(const void* vic_res, const void* res14, const void* res18, uint32_t part_b)
{
    if (!vic_res)
        return false;
    if (res14 && vic_res == res14 && (part_b == 6u || part_b == 7u))
        return true;
    if (res18 && vic_res == res18 && part_b >= 8u && part_b <= 13u)
        return true;
    return false;
}

// BUG-1705 (CELL-01): Clamp scaled hit_pos to [-1e5, 1e5] and normalize normal for MSG_CELL_MATE kind 3.
inline void sanitize_interact_vectors(float hit_pos[3], float normal[3], const float fallback_pos[3], float scale_ratio)
{
    constexpr float kMaxHitCoord = 1e5f;
    float k = (std::isfinite(scale_ratio) && scale_ratio > 0.f && scale_ratio < 1e4f) ? scale_ratio : 1.f;
    for (int i = 0; i < 3; i++) {
        float v = (std::isfinite(hit_pos[i])) ? (hit_pos[i] * k) : (fallback_pos && std::isfinite(fallback_pos[i]) ? fallback_pos[i] : 0.f);
        if (!std::isfinite(v))
            v = fallback_pos && std::isfinite(fallback_pos[i]) ? fallback_pos[i] : 0.f;
        hit_pos[i] = std::clamp(v, -kMaxHitCoord, kMaxHitCoord);
        if (!std::isfinite(normal[i]))
            normal[i] = 0.f;
    }
    float n2 = normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2];
    if (!std::isfinite(n2) || n2 < 1e-8f) {
        normal[0] = 1.f;
        normal[1] = 0.f;
        normal[2] = 0.f;
    } else {
        float inv = 1.f / std::sqrt(n2);
        normal[0] *= inv;
        normal[1] *= inv;
        normal[2] *= inv;
    }
}

// BUG-1705 (CELL-02): Validate ACT_GONE targets on Host (alive, not invulnerable, edible or swallowable non-epic).
// cell_type: 1=rock, 2=solid (ai==0 meat, ai!=0 creature), 3=plant, 4=bubble, 5=poison, 6=part, 7=nanite.
inline bool act_gone_target_valid(bool alive, bool invuln, bool locked17c, int cell_type, int ai_type, int scale_diff, int hp)
{
    if (!alive || invuln || locked17c)
        return false;
    if (cell_type == 3 || cell_type == 6 || cell_type == 7)
        return true;
    if (cell_type == 2) {
        if (ai_type == 0)
            return true; // meat
        return scale_diff <= 2 && hp <= 20; // small swallowable non-epic creature
    }
    return false;
}

// BUG-1705 (CELL-07): Validate MSG_CELL_KO wire header on Host and Guest.
inline bool cell_ko_msg_valid(bool rivals_on, bool is_host, uint8_t from, uint8_t id, uint8_t state, uint8_t max_players)
{
    if (rivals_on)
        return false;
    if (id >= max_players)
        return false;
    if (state > 3u) // KO_RESPAWNED == 3
        return false;
    if (is_host && id != from)
        return false;
    return true;
}

enum class PvpRoute : uint8_t { Refuse = 0, HurtHost = 1, ForwardGuest = 2 };

// Host routing for a guest's PvP MSG_CELL_HIT (sender `from` -> `target`).
inline PvpRoute route_pvp_hit(bool ff_on, bool sender_ko, uint8_t from, uint8_t target, bool target_present)
{
    if (!ff_on || sender_ko || target == from || target >= 8)
        return PvpRoute::Refuse;
    if (target == 0)
        return PvpRoute::HurtHost;
    return target_present ? PvpRoute::ForwardGuest : PvpRoute::Refuse;
}

// B10.6: smooth mirror quaternion slerp across frames (eliminates 10 Hz snap-rotations and sideways impales).
// Snaps directly only on non-finite input, non-positive dt, or a near-180-degree flip (> 170 deg).
constexpr float kMirrorRotRate = 12.0f;            // rad-blend exponential rate (~83 ms tau)
constexpr float kMirrorRotSnapRad = 2.9670597f;    // 170 degrees in radians

inline float wrap_angle_pi(float d)
{
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kTwoPi = 6.28318530717958647692f;
    if (!std::isfinite(d))
        return 0.f;
    while (d > kPi)
        d -= kTwoPi;
    while (d < -kPi)
        d += kTwoPi;
    return d;
}

inline Quat normalize_quat(Quat q)
{
    float n2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!std::isfinite(n2) || n2 <= 1e-12f)
        return {0.f, 0.f, 0.f, 1.f};
    float inv = 1.f / std::sqrt(n2);
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

inline Quat blend_mirror_rot(Quat cur, Quat target, float dt)
{
    target = normalize_quat(target);
    float cn2 = cur.x * cur.x + cur.y * cur.y + cur.z * cur.z + cur.w * cur.w;
    if (!std::isfinite(cn2) || cn2 <= 1e-12f || !std::isfinite(dt) || dt <= 0.f)
        return target;
    cur = normalize_quat(cur);
    float dot = cur.x * target.x + cur.y * target.y + cur.z * target.z + cur.w * target.w;
    if (dot < 0.f) {
        target.x = -target.x;
        target.y = -target.y;
        target.z = -target.z;
        target.w = -target.w;
        dot = -dot;
    }
    dot = std::min(1.f, std::max(0.f, dot));
    float theta = std::acos(dot);
    if (!std::isfinite(theta) || 2.f * theta > kMirrorRotSnapRad)
        return target;
    float alpha = 1.f - std::exp(-kMirrorRotRate * std::min(dt, 0.1f));
    if (alpha >= 0.999f)
        return target;
    if (dot > 0.9995f) {
        Quat q{cur.x + (target.x - cur.x) * alpha, cur.y + (target.y - cur.y) * alpha,
               cur.z + (target.z - cur.z) * alpha, cur.w + (target.w - cur.w) * alpha};
        return normalize_quat(q);
    }
    float inv_sin = 1.f / std::sin(theta);
    float w0 = std::sin((1.f - alpha) * theta) * inv_sin;
    float w1 = std::sin(alpha * theta) * inv_sin;
    return normalize_quat({w0 * cur.x + w1 * target.x, w0 * cur.y + w1 * target.y,
                           w0 * cur.z + w1 * target.z, w0 * cur.w + w1 * target.w});
}

// P0-05 & VA-P1-08: FUN_00e59e80 (EP1 0x00E59E80) runs memset(cell + 0x16C, 0, 0x44) every SimUpdate before
// SP_sUpdateCells -> FUN_00e7a190 (EP1 0x00E7A190), wiping kAiLock (+0x16C). FUN_00e7a190 also invokes
// FUN_00e76a80 (electric + poison step) BEFORE checking kDead (+0x112) and kAiLock (+0x16C).
// Policy for FUN_00e7a190:
//   SkipAll    - return immediately before FUN_00e76a80 (electric/poison) and the AI switch
//                (Host mate copies, Guest mirrors incl. mate mirrors, and partner puppets).
//   LockAiOnly - re-assert kAiLock (+0x16C) = 1 before orig (kept in enum for API compatibility).
//   RunNormal  - vanilla behavior (local avatar, Host NPCs, Guest solo pool).
enum class CellStepAction : uint8_t {
    RunNormal = 0,
    LockAiOnly = 1,
    SkipAll = 2,
};

inline CellStepAction cell_step_policy(bool in_cell, bool is_host, bool is_guest, bool solo,
                                       bool is_mate_copy_host, bool is_mirror, bool is_mirror_mate,
                                       bool is_puppet)
{
    if (!in_cell)
        return CellStepAction::RunNormal;
    if (is_host && is_mate_copy_host)
        return CellStepAction::SkipAll;
    if (is_guest && !solo && is_mirror) {
        (void)is_mirror_mate;
        return CellStepAction::SkipAll;
    }
    if (is_puppet)
        return CellStepAction::SkipAll;
    return CellStepAction::RunNormal;
}

// VA-P0-05: AddFoodPoints (EP1 0x00E7CE10) dereferences cell_at(G->mAvatarCellIndex) without a null check;
// never drain deferred food lambdas when not in Cell or while mAvatarCellIndex == 0.
inline bool can_drain_food_queue(bool in_cell, bool has_avatar, bool queue_empty, double now,
                                 double hold_until, bool late_only, double front_at)
{
    if (queue_empty || !in_cell || !has_avatar || !std::isfinite(now))
        return false;
    if (std::isfinite(hold_until) && now < hold_until)
        return false;
    if (late_only && (!std::isfinite(front_at) || (now - front_at) < 0.5))
        return false;
    return true;
}

// VA-P1-08: Only emit ACT_KILL for a Guest mirror when our local avatar/player caused the kill,
// preventing stray NPC/mirror poison or electric deaths from killing Host NPCs.
inline bool should_send_mirror_kill(bool by_player, uint32_t killer_idx, uint32_t avatar_idx, bool dying, bool dead)
{
    if (dying || dead)
        return false;
    return by_player || (avatar_idx != 0 && killer_idx == avatar_idx);
}

// VA-P1-09: Only scope Cell_IsDamageable puppet override during local avatar PvP paths,
// never globally (otherwise NPC electric cells zap War/FF puppets via sFindZapTargets 0x00E690C6).
inline bool should_scope_step_ai_ff(bool in_cell, bool is_avatar, bool can_pvp_any)
{
    return in_cell && is_avatar && can_pvp_any;
}

// VA-P1-12: UpdateCallWave (EP1 0x00E63BF0) uses "cell_call_mate" and clamps off-screen waves onto the
// screen-edge ellipse (0x00E5BD30) whenever *pCell != G->mAvatarCellIndex. Aliasing mAvatarCellIndex for
// partner puppets, Host mate copies, and Guest mate mirrors renders their waves at world position without
// clamping onto the local player's screen edge (while keeping the local player's own mate clamped).
inline bool should_alias_call_wave_as_avatar(bool in_cell, bool create, bool is_puppet,
                                             bool is_mate_copy, bool is_mirror_mate)
{
    return in_cell && create && (is_puppet || is_mate_copy || is_mirror_mate);
}

// VA-P2-03: Host guest_attack spawns the Epic leak attachment (sCreateLeakAttachment 0x00E76AF0) on
// non-lethal bite (4) or spike (5) hits against ScaleDiff >= 3 Epics, matching vanilla Bite/Spike.
inline bool should_spawn_epic_leak(bool lethal, bool hurt, bool died, int dmg_type, int scale_diff)
{
    return !lethal && hurt && !died && (dmg_type == 4 || dmg_type == 5) && scale_diff >= 3;
}

// VA-P2-05: Validate ExecuteInteraction sub_kind 0x15 (a_SpecialGrab) against GetSpecialRes(0x15),
// and downgrade 0x06/0x15 locally on Guest mirrors so Guest does not double-fire alongside Host relay.
inline bool special_grab_valid(const void* vres, const void* res15)
{
    return vres != nullptr && res15 != nullptr && vres == res15;
}

inline bool should_downgrade_guest_mirror_interact(uint32_t kind)
{
    return kind == 0x06u || kind == 0x15u;
}

// VA-P2-06: AvatarEat (EP1 0x00E7D1D0) sets S+0x69 (mHasMatingCall) when food reaches 150,
// while AddFoodPoints (0x00E7CE10) does not. Check on synced/restored food updates.
constexpr int kMatingCallFoodThreshold = 150;

inline bool should_unlock_mating_call(int food, bool already_has)
{
    return !already_has && food >= kMatingCallFoodThreshold;
}

// Pass 2C #6: Clamp optional post-1000 Cell diet overflow counters (S+0x24 / S+0x28).
constexpr int32_t kMaxExtraFoodCounter = 100000;

inline int32_t clamp_extra_food_counter(int32_t v)
{
    return std::clamp<int32_t>(v, 0, kMaxExtraFoodCounter);
}

// Pass 2C P2 #1: Pass puppet cell index (or 0 to skip cleanly in 0x00E5C8E0) to h_KillCell,
// never avatar_idx() which records a suicide entry in Cell History Timeline.
inline uint32_t kill_cell_attacker_idx(uint32_t puppet_idx, uint32_t avatar_idx)
{
    return (puppet_idx != 0 && puppet_idx != avatar_idx) ? puppet_idx : 0u;
}

// P0-06: Mating call heart wave (+0x18B) and animation (+0x18C = 0x43) TTL tracking.
// Matches EP1 FUN_00e53d50 durations: caller wave 4.0 s (0x0148531C), mate wave 8.0 s (0x01483EA4).
constexpr double kMatingCallCallerWaveTtl = 4.0;
constexpr double kMatingCallMateWaveTtl = 8.0;
constexpr double kMatingCallAnimMinSec = 0.5;
constexpr double kMatingCallAnimMaxSec = 4.0;
constexpr double kMatingCallAnimDefaultSec = 1.5;

struct MatingCallWave {
    double caller_wave_until = 0.0;
    double caller_anim_until = 0.0;
    double mate_wave_until = 0.0;

    static MatingCallWave start(double now, float anim_dur)
    {
        if (!std::isfinite(now))
            return {};
        double dur = (std::isfinite(anim_dur) && anim_dur > 0.0f)
                         ? std::clamp(static_cast<double>(anim_dur), kMatingCallAnimMinSec, kMatingCallAnimMaxSec)
                         : kMatingCallAnimDefaultSec;
        return {now + kMatingCallCallerWaveTtl, now + dur, now + kMatingCallMateWaveTtl};
    }

    bool caller_wave_active(double now) const { return std::isfinite(now) && now < caller_wave_until; }
    bool caller_anim_active(double now) const { return std::isfinite(now) && now < caller_anim_until; }
    bool mate_wave_active(double now) const { return std::isfinite(now) && now < mate_wave_until; }
    bool expired(double now) const { return !std::isfinite(now) || now >= mate_wave_until; }
};

// P0-07 & VA-P1-11: Prevent permanent sAttach glue-locks (+0x168/+0x36C/+0x370) on puppets and mate copies in
// ExecuteInteraction (kinds 9/10 swallow, 11/12/13 proboscis) and on early returns in chunk/eat/swallow/go_down.
inline bool should_downgrade_attach_inter(uint32_t kind, bool eater_is_puppet, bool eater_is_mate_copy,
                                          bool victim_is_puppet, bool victim_is_mate_copy)
{
    const bool is_swallow = (kind == 9u || kind == 10u);
    const bool is_proboscis = (kind == 11u || kind == 12u || kind == 13u);
    if (!is_swallow && !is_proboscis)
        return false;
    if (eater_is_mate_copy || victim_is_mate_copy)
        return true;
    if (is_swallow && (eater_is_puppet || victim_is_puppet))
        return true;
    if (is_proboscis && (eater_is_puppet || victim_is_puppet))
        return true;
    return false;
}

inline bool should_free_child_attachment(uint32_t child_att_handle, uint32_t child_parent_id,
                                         uint32_t other_id, bool match_any)
{
    if (child_att_handle == 0)
        return false;
    if (match_any)
        return true;
    return child_parent_id == 0 || (other_id != 0 && child_parent_id == other_id);
}

// Pass 3 (CC-05): non-eat DestroyCell callers on Guest mirrored cells (SoftBodyLod poison/unlocked-part cull
// 0x00E78C37, golden-cell mutual evictions 0x00E78C95 / 0x00E78CC6, or RemoveCellsOfOldScale level wipe) must never
// emit ACT_GONE even if Guest touched the mirror within the last 1 s.
inline bool guest_destroy_is_non_eat_cull(bool in_wipe, uintptr_t ra, uintptr_t poison_cull_ret,
                                          uintptr_t soft_lod_base)
{
    if (in_wipe)
        return true;
    if (poison_cull_ret && ra == poison_cull_ret)
        return true;
    if (soft_lod_base && (ra == soft_lod_base + 0x37u || ra == soft_lod_base + 0x95u || ra == soft_lod_base + 0xC6u))
        return true;
    return false;
}

// Pass 3 (CC-05): mask S->unlockedParts[unlockType] to 0 on Guest inside SoftBodyLod ONLY for mirrored type-6 part
// fragments so already-owned shared fragments still create a soft body and never trigger 0x00E78C25 DestroyCell.
inline bool should_mask_guest_mirrored_part(bool guest_cell, int cell_type, bool is_mirrored_host_cell, int unlock_type)
{
    return guest_cell && cell_type == 6 && is_mirrored_host_cell && unlock_type >= 0 && unlock_type < 13;
}

// BUG-2200: Classify player-owned poison cloud hits independently of Rivals kill attribution so Together
// friendly-fire partner poison clouds are excluded from NPC party difficulty scaling while keeping Rivals
// kill credit, FF revive exclusion, FF refusal, and NPC poison scaling intact.
struct PoisonCloudHit {
    bool allow = true;
    bool refuse_as_own = false;
    bool count_partner_taken = false;
    bool player_owned_poison = false;
    bool note_ff_revive_block = false;
    uint8_t ff_attacker = 255;
    bool rivals_pvp_kill = false;
    uint8_t rivals_killer = 255;
};

inline PoisonCloudHit classify_poison_cloud_hit(bool is_player_cloud, bool rivals_active, uint8_t my_id,
                                                bool has_owner, uint8_t cloud_owner, bool valid_rivals_owner,
                                                bool allow_poison, bool scale_diverged, bool fix_own_cloud)
{
    PoisonCloudHit out;
    if (!is_player_cloud)
        return out;
    if (allow_poison && rivals_active && has_owner && valid_rivals_owner && cloud_owner != my_id && scale_diverged) {
        out.allow = false;
        return out;
    }
    if (!allow_poison) {
        out.allow = false;
        out.refuse_as_own = has_owner && cloud_owner == my_id && fix_own_cloud;
        return out;
    }
    out.allow = true;
    out.count_partner_taken = true;
    out.player_owned_poison = true;
    if (has_owner && cloud_owner != my_id && cloud_owner < 8) {
        out.note_ff_revive_block = true;
        out.ff_attacker = cloud_owner;
    }
    if (rivals_active && has_owner && valid_rivals_owner && cloud_owner != my_id) {
        out.rivals_pvp_kill = true;
        out.rivals_killer = cloud_owner;
    }
    return out;
}

inline int cell_party_extra_damage(int lost, bool is_player_damage, bool downed, bool rivals_active,
                                   bool victim_is_avatar, bool has_other_attacker, bool attacker_is_puppet,
                                   int pct, float& carry)
{
    if (lost <= 0 || is_player_damage || downed || rivals_active || !victim_is_avatar || !has_other_attacker ||
        attacker_is_puppet || pct <= 100)
        return 0;
    int scaled = party::scale_int_accum(lost, party::Side::Player, party::Side::Npc, pct, carry);
    return std::max(0, scaled - lost);
}

// BUG-2256: Preserve finite motion cues (+0x90 velocity, +0x84 prev_pos, +0x1C4 smoothed thrust/accel)
// on Cell puppets so procedural flagella/cilia/body-bend animations drive smoothly without teleport spikes.
constexpr float kPuppetCueMaxSpeed = 40.f;
constexpr float kPuppetCueMaxStep = 1.5f;
constexpr float kPuppetCueMaxAccel = 12.f;

struct PuppetMotionCues {
    float vel[3] = {0.f, 0.f, 0.f};
    float prev_pos[3] = {0.f, 0.f, 0.f};
    float accel[3] = {0.f, 0.f, 0.f};
};

inline float clamp_puppet_cue_dt(float dt)
{
    if (!std::isfinite(dt) || dt <= 0.f)
        return 1.f / 60.f;
    return std::clamp(dt, 1.f / 120.f, 1.f / 20.f);
}

inline PuppetMotionCues compute_puppet_motion_cues(const float pos[3], const float raw_vel[3], bool moving,
                                                   float dt, const float prev_vel[3], const float prev_accel[3],
                                                   bool fix = true)
{
    PuppetMotionCues out;
    const float px = (pos && std::isfinite(pos[0])) ? pos[0] : 0.f;
    const float py = (pos && std::isfinite(pos[1])) ? pos[1] : 0.f;
    const float pz = (pos && std::isfinite(pos[2])) ? pos[2] : 0.f;
    out.prev_pos[0] = px;
    out.prev_pos[1] = py;
    out.prev_pos[2] = pz;
    if (!fix)
        return out;

    float vx = (raw_vel && std::isfinite(raw_vel[0])) ? raw_vel[0] : 0.f;
    float vy = (raw_vel && std::isfinite(raw_vel[1])) ? raw_vel[1] : 0.f;
    float vz = (raw_vel && std::isfinite(raw_vel[2])) ? raw_vel[2] : 0.f;
    float spd = std::sqrt(vx * vx + vy * vy + vz * vz);
    if (!std::isfinite(spd) || (!moving && spd < 0.05f)) {
        vx = vy = vz = 0.f;
        spd = 0.f;
    } else if (spd > kPuppetCueMaxSpeed) {
        const float s = kPuppetCueMaxSpeed / spd;
        vx *= s;
        vy *= s;
        vz *= s;
        spd = kPuppetCueMaxSpeed;
    }
    out.vel[0] = vx;
    out.vel[1] = vy;
    out.vel[2] = vz;

    const float cdt = clamp_puppet_cue_dt(dt);
    float step_x = vx * cdt, step_y = vy * cdt, step_z = vz * cdt;
    float step_len = std::sqrt(step_x * step_x + step_y * step_y + step_z * step_z);
    if (std::isfinite(step_len) && step_len > kPuppetCueMaxStep) {
        const float s = kPuppetCueMaxStep / step_len;
        step_x *= s;
        step_y *= s;
        step_z *= s;
    }
    out.prev_pos[0] = px - step_x;
    out.prev_pos[1] = py - step_y;
    out.prev_pos[2] = pz - step_z;

    const float pvx = (prev_vel && std::isfinite(prev_vel[0])) ? prev_vel[0] : 0.f;
    const float pvy = (prev_vel && std::isfinite(prev_vel[1])) ? prev_vel[1] : 0.f;
    const float pax = (prev_accel && std::isfinite(prev_accel[0])) ? prev_accel[0] : 0.f;
    const float pay = (prev_accel && std::isfinite(prev_accel[1])) ? prev_accel[1] : 0.f;
    float target_ax = 0.f, target_ay = 0.f;
    if (moving || spd >= 0.05f) {
        target_ax = vx * 2.0f + (vx - pvx) / cdt;
        target_ay = vy * 2.0f + (vy - pvy) / cdt;
        float tlen = std::hypot(target_ax, target_ay);
        if (std::isfinite(tlen) && tlen > kPuppetCueMaxAccel) {
            const float s = kPuppetCueMaxAccel / tlen;
            target_ax *= s;
            target_ay *= s;
        } else if (!std::isfinite(tlen)) {
            target_ax = target_ay = 0.f;
        }
    }
    const float alpha = 1.f - std::exp(-10.f * cdt);
    float ax = pax + (target_ax - pax) * alpha;
    float ay = pay + (target_ay - pay) * alpha;
    if (!std::isfinite(ax) || !std::isfinite(ay) || (!moving && spd < 0.05f && std::hypot(ax, ay) < 0.05f))
        ax = ay = 0.f;
    out.accel[0] = ax;
    out.accel[1] = ay;
    out.accel[2] = 0.f;
    return out;
}

// BUG-2256: Suppress Cell world-space HUD overlays during screen fades, death/mating/egg/evolve
// cutscenes, and post-respawn hatch fades.
constexpr double kHatchFadeSec = 2.0;

inline bool is_transition_anim(uint32_t anim)
{
    return anim == 0x29u || anim == 0x2Eu || anim == 0x41u || anim == 0x42u;
}

inline bool cell_screen_faded_or_transitioning(bool in_cell, bool ui_fade_936, bool has_avatar,
                                               bool dying, bool dead, bool lock_17c, uint32_t anim,
                                               double now, double hatch_fade_until)
{
    if (!in_cell)
        return false;
    if (ui_fade_936)
        return true;
    if (std::isfinite(now) && std::isfinite(hatch_fade_until) && hatch_fade_until > 0.0 && now < hatch_fade_until)
        return true;
    if (!has_avatar)
        return false;
    return dying || dead || lock_17c || is_transition_anim(anim);
}

} // namespace cell_logic
