// D3 of docs/plan-0.7.15.md (audit STG-8, TST-9): the Tribe stage's rules as functions of plain inputs, so they are
// unit tested (tests/tribe_tests.cpp, `make test`) instead of only by the lab. tribe.cpp keeps the game calls and asks
// these functions what to do:
//
//   owner dealing    (host) the owner of a member the table meets first, the split when the players change, the
//                    even share of a newcomer (E1, BUG-1154: claims; BUG-0671: a member bought for a guest)
//   member hold      (host) an entry the tribes' member lists no longer have: its body is kept and sent while the
//                    game keeps it dead (BUG-0620), else it goes
//   snapshot apply   (guest) per entry of the host's snapshot: grow the mirror up (BUG-0857), make a mirror for it or
//                    not (a body: BUG-0665), which member of this game to bind (the nearest unbound within 6 m) or
//                    spawn; after the snapshot (BUG-0173): a dead mirror plays the death or is made again
//
// Portable (no Windows, no SporeKit, no game memory). docs/01-architecture.md#arch-mirror-registry (C1) and
// docs/re/tribe.md.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "game.h"
#include "net/protocol.h"

namespace tribe_logic {

constexpr uint8_t kNobody = 0xFE; // a member no player owns (an NPC tribe's, the player tribe's with no player)

// ---------------- owner dealing (host) ----------------

// the owner of a member the host's table meets for the first time.
//   player_tribe   it is a member of the player tribe (the others belong to nobody)
//   claim          its claim's holder (E1: the present player of its stable key, the host for an absent one), -1 none
//   players        the session's player ids (sorted), the host's own included
//   turn           the dealing counter: the player tribe's members without a claim go to the players in turns
//   born_for       the guest it was bought for (BUG-0671), -1 none; born_for_player: that guest is still a player
inline uint8_t new_owner(bool player_tribe, int claim, const std::vector<uint8_t>& players, uint32_t& turn, int born_for,
                         bool born_for_player, const std::map<uint8_t, size_t>* living_counts = nullptr)
{
    uint8_t owner = kNobody;
    if (claim >= 0) {
        owner = (uint8_t)claim;
    } else if (player_tribe && !players.empty()) {
        if (living_counts) {
            // BUG-1854: Assign fresh members to the player with the lowest current living member count
            // (preferring 0-member players), breaking ties by round-robin `turn`.
            size_t n = players.size();
            size_t start = (size_t)(turn % n);
            size_t best_cnt = (size_t)-1;
            uint8_t best_p = players[start];
            for (size_t k = 0; k < n; k++) {
                uint8_t p = players[(start + k) % n];
                auto it = living_counts->find(p);
                size_t cnt = it != living_counts->end() ? it->second : 0;
                if (cnt < best_cnt) {
                    best_cnt = cnt;
                    best_p = p;
                }
            }
            turn++;
            owner = best_p;
        } else {
            owner = players[turn++ % players.size()];
        }
    }
    if (born_for >= 0 && player_tribe && born_for_player)
        owner = (uint8_t)born_for;
    return owner;
}

// the players changed (a join, a leave, a new session): a member of the player tribe goes to its claim's holder, the
// others in turns
inline uint8_t resplit_owner(int claim, const std::vector<uint8_t>& players, uint32_t& turn)
{
    if (claim >= 0)
        return (uint8_t)claim;
    return players.empty() ? kNobody : players[turn++ % players.size()];
}

// E1 (BUG-1154): a player here without a member gets an even share (total / players) from the player with the most,
// one at a time, its plain members first (`plain(m)`: not born for its player, not a gift), never taking the giver
// below the share. `by`: owner -> its members in member order (updated); returns the moves (member, new owner).
// BUG-1450: `fixed(m)` members never move (the game's leader, the host's chief with the staff: the first plain member
// in member order, it went to a guest whose claims were lost at its rejoin); a giver with only fixed members left
// gives no more. The 4-argument form moves any member (0.7.16).
template <class M, class Plain, class Fixed>
std::vector<std::pair<M, uint8_t>> balance(std::map<uint8_t, std::vector<M>>& by, const std::vector<uint8_t>& players,
                                           size_t total, Plain plain, Fixed fixed)
{
    std::vector<std::pair<M, uint8_t>> moves;
    if (players.empty())
        return moves;
    size_t share = total / players.size();
    for (uint8_t p : players) {
        bool newcomer = by[p].empty();
        while (newcomer && by[p].size() < share) {
            uint8_t rich = p;
            for (uint8_t q : players)
                if (by[q].size() > by[rich].size())
                    rich = q;
            if (rich == p || by[rich].size() <= share)
                break;
            auto& v = by[rich];
            auto pick = v.end();
            for (auto it = v.begin(); it != v.end(); ++it)
                if (!fixed(*it) && plain(*it)) {
                    pick = it;
                    break;
                }
            for (auto it = v.begin(); pick == v.end() && it != v.end(); ++it)
                if (!fixed(*it))
                    pick = it;
            if (pick == v.end())
                break;
            M m = *pick;
            v.erase(pick);
            by[p].push_back(m);
            moves.push_back({m, p});
        }
    }
    return moves;
}
template <class M, class Plain>
std::vector<std::pair<M, uint8_t>> balance(std::map<uint8_t, std::vector<M>>& by, const std::vector<uint8_t>& players,
                                           size_t total, Plain plain)
{
    return balance(by, players, total, plain, [](const M&) { return false; });
}

// BUG-1854: When living member counts change (births/deaths), if any player has 0 living members and another player
// has >= 2 living members (including >= 1 non-fixed/non-leader member), transfer 1 non-fixed member to the 0-member player.
template <class M, class Plain, class Fixed>
std::vector<std::pair<M, uint8_t>> rebalance_zero_member_players(std::map<uint8_t, std::vector<M>>& living_by,
                                                                 const std::vector<uint8_t>& players, Plain plain,
                                                                 Fixed fixed)
{
    std::vector<std::pair<M, uint8_t>> moves;
    if (players.size() <= 1)
        return moves;
    for (uint8_t p : players) {
        if (!living_by[p].empty())
            continue;
        uint8_t rich = p;
        size_t best_sz = 1;
        for (uint8_t q : players) {
            if (q == p || living_by[q].size() <= best_sz)
                continue;
            bool has_movable = false;
            for (const auto& m : living_by[q])
                if (!fixed(m)) {
                    has_movable = true;
                    break;
                }
            if (has_movable) {
                rich = q;
                best_sz = living_by[q].size();
            }
        }
        if (rich == p)
            continue;
        auto& v = living_by[rich];
        auto pick = v.end();
        for (auto it = v.begin(); it != v.end(); ++it)
            if (!fixed(*it) && plain(*it)) {
                pick = it;
                break;
            }
        for (auto it = v.begin(); pick == v.end() && it != v.end(); ++it)
            if (!fixed(*it))
                pick = it;
        if (pick == v.end())
            continue;
        M m = *pick;
        v.erase(pick);
        living_by[p].push_back(m);
        moves.push_back({m, p});
    }
    return moves;
}

// BUG-1854 / BUG-1864: When total living tribe members < players.size(), allow a player with 0 living members of
// their own to share control of any player-owned living survivor (not just owner 0) until new tribe members are born.
inline bool allow_shared_chieftain(bool rivals, size_t total_living, size_t player_count, size_t own_living,
                                   uint8_t target_owner)
{
    return !rivals && player_count > 1 && total_living > 0 && total_living < player_count && own_living == 0 &&
           target_owner < kNobody;
}

// BUG-1854: Defer Host autosave during Tribal stage crises so a save is never overwritten mid-wipe.
inline const char* autosave_crisis_reason(bool gameover, bool in_combat, bool recent_damage, float hut_hp,
                                          float hut_max_hp, size_t living_members, size_t player_count, float food)
{
    if (gameover)
        return "tribe game over";
    if (in_combat)
        return "tribe in active combat";
    if (recent_damage)
        return "tribe took recent damage";
    if (std::isfinite(hut_hp) && std::isfinite(hut_max_hp) && hut_max_hp > 0.f && hut_hp < hut_max_hp * 0.40f)
        return "tribal hut below 40% HP";
    size_t min_pop = std::max<size_t>(1, player_count);
    if (living_members <= min_pop && std::isfinite(food) && food < 10.f)
        return "low tribe population and food";
    return nullptr;
}

// GD-56 (BUG-1810) / BUG-2030: Tribe Together minimum population quota per player: floor(pop_cap / players).
// When `buyer` already owns >= quota living members, allow spawning another baby only if enough free slots
// remain above the sum of deficits for all other present players currently below quota.
struct TogetherBabyQuotaInfo {
    bool allowed = true;
    int buyer_owned = 0;
    int quota = 0;
    int reserved_others = 0;
};

inline TogetherBabyQuotaInfo check_together_baby_quota(uint8_t buyer, const std::map<uint8_t, int>& owned_counts,
                                                       const std::vector<uint8_t>& players, int total_members,
                                                       int pop_cap)
{
    TogetherBabyQuotaInfo out{};
    if (players.size() <= 1 || pop_cap <= 0)
        return out;
    int free_slots = pop_cap - std::max(0, total_members);
    out.quota = pop_cap / (int)players.size();
    for (uint8_t p : players) {
        auto it = owned_counts.find(p);
        int cnt = (it != owned_counts.end() && it->second > 0) ? it->second : 0;
        if (p == buyer)
            out.buyer_owned = cnt;
        else if (out.quota > 0 && cnt < out.quota)
            out.reserved_others += (out.quota - cnt);
    }
    if (free_slots <= 0) {
        out.allowed = false;
        return out;
    }
    if (out.quota <= 0 || out.buyer_owned < out.quota) {
        out.allowed = true;
        return out;
    }
    out.allowed = free_slots > out.reserved_others;
    return out;
}

inline bool allow_together_baby_quota(uint8_t buyer, const std::map<uint8_t, int>& owned_counts,
                                      const std::vector<uint8_t>& players, int total_members, int pop_cap)
{
    return check_together_baby_quota(buyer, owned_counts, players, total_members, pop_cap).allowed;
}

// ---------------- member hold (host) ----------------

constexpr double kBodyMax = 60.0; // s: a body is sent at most this long (BUG-0620)
constexpr int kMaxTribes = 32;    // the snapshot's tribe table

// BUG-0620: an entry of the host's table that no tribe's member list has now. Kept (its body is sent with its last
// tribe, health 0) while its object is the member, alive in the game's list and dead, its last tribe is one of the
// snapshot's tribes and it lies there at most kBodyMax s; `since` is when its body was first seen (0: not yet)
struct BodyHold {
    bool keep = false;
    double since = 0;
};
inline BodyHold body_hold(bool alive, bool dead, int tribe_index, double since, double now, double body_max = kBodyMax)
{
    if (!alive || !dead || tribe_index < 0 || tribe_index >= kMaxTribes)
        return {false, since};
    if (since == 0)
        since = now;
    return {now - since <= body_max, since};
}

// ---------------- snapshot apply (guest) ----------------

// BUG-0857: a bound mirror still a baby whose host member is an adult grows up (the citizen's own GrowUp)
inline bool grow_up(bool fix, uint8_t host_age, bool body, uint8_t mirror_age, bool mirror_dead)
{
    return fix && host_age == 1 && !body && mirror_age == 0 && !mirror_dead;
}

// an entry without a mirror gets one; a body only with tribe.join_body (BUG-0665)
inline bool make_mirror(bool has_mirror, bool body, bool join_body_fix)
{
    return !has_mirror && (!body || join_body_fix);
}

// the member of this game a new mirror binds to: the nearest unbound member of the mapped tribe nearer than `max_d`
// (m) to the host's position; -1: none, a member is spawned
struct Candidate {
    float x = 0, y = 0, z = 0;
    bool bound = false; // a mirror of another host member already
    uint8_t age = 1;    // BUG-1856: 0 baby, 1 adult
};
constexpr float kBindMax = 6.f;
inline int pick_bind(const std::vector<Candidate>& v, float x, float y, float z, float max_d = kBindMax,
                     int want_age = -1)
{
    auto scan = [&](bool match_age) {
        int best = -1;
        float bd = max_d;
        for (size_t i = 0; i < v.size(); i++) {
            if (v[i].bound)
                continue;
            if (match_age && v[i].age != (uint8_t)want_age)
                continue;
            float dx = v[i].x - x, dy = v[i].y - y, dz = v[i].z - z;
            float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d < bd) {
                bd = d;
                best = (int)i;
            }
        }
        return best;
    };
    if (want_age >= 0) {
        int matched = scan(true);
        if (matched >= 0)
            return matched;
        // BUG-1856: Never bind an adult mirror (age 1) to a host baby (want_age == 0), since adults cannot shrink back.
        if (want_age == 0)
            return -1;
    }
    return scan(false);
}

// BUG-1856: Sync guest mirror HP by ratio against host/mirror max HP, refusing to overwrite when baby/adult ages
// disagree (prevents baby 58 HP from overwriting an adult mirror). Returns < 0 when HP should not be overwritten.
inline float mirror_sync_hp(float host_hp, float host_max_hp, float mirror_max_hp, uint8_t host_age, uint8_t mirror_age)
{
    if (!std::isfinite(host_hp) || host_hp <= 0.f)
        return -1.f;
    if (host_age != mirror_age)
        return -1.f;
    if (std::isfinite(host_max_hp) && host_max_hp > 0.f && std::isfinite(mirror_max_hp) && mirror_max_hp > 0.f) {
        float ratio = std::clamp(host_hp / host_max_hp, 0.f, 1.f);
        return std::max(1.f, ratio * mirror_max_hp);
    }
    return host_hp;
}

// BUG-0173 (tribe.ko): a mirror whose host member has no health plays the death (and stays a body); a mirror dead
// here whose host member is back on its feet is made again (the next snapshot binds or spawns it)
enum class Ko : uint8_t { None, Death, Replace };
inline Ko ko(bool fix, float host_hp, bool mirror_dead)
{
    if (!fix)
        return Ko::None;
    if (host_hp <= 0)
        return Ko::Death;
    return mirror_dead ? Ko::Replace : Ko::None;
}

// ---------------- own species (every game) ----------------

// BUG-1271 (WP-T1 of docs/plan-0.7.16.md): what a member of the player tribe needs on this game. `line` is its owner's
// own species key (0: none: the host, a player without an own creature, creature.mode host, the switch off), `cur` the
// member's species key (+0xB28), `slot` the tribe's (its species slot +0x504), `ours` the key the mod gave it last
// (0: never touched by the mod), `ready` the line's species can be built here now. A member the mod never touched keeps
// whatever species it has when it needs the slot's (a test's `coop.tribe setspecies`, the game's own).
enum class SpeciesAct : uint8_t { Keep, Apply, Revert, Wait };
inline SpeciesAct species_act(uint32_t line, uint32_t cur, uint32_t slot, uint32_t ours, bool ready)
{
    if (line && line != slot) {
        if (cur == line)
            return SpeciesAct::Keep;
        return ready ? SpeciesAct::Apply : SpeciesAct::Wait;
    }
    return ours && cur == ours && cur != slot ? SpeciesAct::Revert : SpeciesAct::Keep;
}

// ---------------- member mirror driving (guest) ----------------

// BUG-0619 / BUG-0651 / BUG-1235: WalkPlace::lead_speed of a walked member mirror, the body's own speed (0: no bound).
// What a frame draws is the placing's step plus the game's walk of the next frame at the walk speed `sp`; walk_place
// holds the placing to (2 x lead_speed + catch_up - sp) x dt, so a frame draws at most 2 x the body's own speed +
// catch_up. `lead_sp` is the raw lead's speed when the smoothed target drives the mirror (-1: the raw lead drives it),
// `late_rate` the late lead's catch-up rate (1: none). While the late lead catches up the raw lead's velocity runs at
// that rate (BUG-0650): 9 m/s x 1.5 = 13.4-13.7 m/s.
// * the raw lead (lead_sp < 0) while it catches up: sp / late_rate (drive.lead_keep, BUG-0651).
// * BUG-1235 (`coop.fix tribe.smooth_bound`): the smoothed target (lead_sp >= 0, after a walk start: the switch from the
//   interpolated stand goes through the smoothing until its offset is closed): lead_sp / late_rate. BUG-0619 bounded
//   this path by lead_sp; the BUG-0651 change (1fcf09b2) replaced that with the raw path's bound only, so a walk start
//   whose late state was caught up in the smoothed path walked at 13.4-13.7 m/s with the placing at (sp + 3 m/s) x dt
//   on top: 0.95 m frames at 30 fps (tribe_walk_player 20261121-003202 member 3 at 23.55 s, 20261119-214823 member 7
//   at 28.49 s, 20261117-154911 member 2: placing 0.52 m + walk 0.43 m; the test's limit 3 x 9 m/s x 32 ms = 0.86 m).
//   Off: no bound in the smoothed path (0.7.16 rc).
// * BUG-1451 (`coop.fix tribe.smooth_catch`, with smooth_bound): the bound follows the host body's speed NOW, so a copy
//   that started its walk late (a latency spike of the player network) and stands `lag` m behind its aim while the host
//   slows down was held to (2 x 1.6-5 + 3) m/s and crept 3.1-3.6 m behind for over 1 s (body_trail_tribe_player
//   20261122-194210 t1: 1.16 s over 2 m, limit 1.0). The bound is at least a catch-up speed that grows with the lag
//   (lag / kLagCatchTime), capped at kLagCatchMax: a frame then draws at most (2 x 9 + 3) m/s x dt, the bound BUG-1235
//   itself gives the lab's 9 m/s member, and its case (1-2 m behind: 2-4 m/s) keeps the body's own speed.
//   Off: the body's speed only (fbdd2510).
constexpr float kLagCatchTime = 0.5f; // s: the lag is closed in about this (on top of the walk)
constexpr float kLagCatchMax = 9.f;   // m/s: what BUG-1235's bound allows the lab's member (frames 0.67 m at 32 ms)
// * BUG-1235 / item 12 of docs/plan-0.7.17.md (`coop.fix drive.lead_cap`, `raw_fix`): the raw lead walked without its
//   late lead catching up had no bound (0): its catch_prop catch-up of a mirror that started late drew 0.86-0.93 m
//   frames (tribe_walk_player 20261123-023643, -071312, -075458); with the fix it is bounded by the body's own speed
//   too (sp: the raw lead runs at the body's speed then), walk_place_max_step (drive_plan.h) holds the frame.
//   Off: no bound there (0.7.16.1).
inline float mirror_lead_speed(bool keep_fix, bool smooth_bound_fix, float lead_sp, float sp, bool late_catching,
                               float late_rate, bool catch_fix = false, float lag = 0.f, bool raw_fix = false)
{
    const float rate = late_rate > 1.f ? late_rate : 1.f;
    if (lead_sp < 0) {
        if (keep_fix && late_catching)
            return std::max(sp / rate, 0.5f);
        return keep_fix && raw_fix ? std::max(sp, 0.5f) : 0.f;
    }
    if (!smooth_bound_fix)
        return 0.f;
    float v = std::max(lead_sp / rate, 0.5f);
    if (catch_fix && lag > 0.f)
        v = std::max(v, std::min(lag / kLagCatchTime, kLagCatchMax));
    return v;
}

// BUG-1451, second step (`coop.fix tribe.smooth_catch`): the first step's lead_speed floor alone had no proven effect
// (lab 20261123-111347 on 2/4 FAIL vs 20261123-121417 off 3/4 FAIL; 20261123-123958 with `coop.bodyrec diag` 4/4 FAIL).
// Three bottlenecks showed up in the diagnostic tracks:
// 1. walk_place holds placing to (2 x lead_speed + catch_up - walk_sp) x dt, assuming the game walks at walk_sp = sp.
//    During a late walk start at 2x catch-up, sp is 12-17 m/s while the game walks 0-0.8 m/s (walk start / keep_lost
//    teleports), starving placing to 1.5-6.7 m/s even when lag < 1 m (125053 t1: 0.7 m/s stall at lag 0.95 m).
// 2. When lagging >= 1 m behind the aim with game walk ~0 m/s, reserving walk_sp = 9 m/s leaves only 12 m/s placing
//    (+3 m/s net vs a 9 m/s host), taking > 0.8 s after a 0.35 s network spike. Lowering walk_speed towards kLagWalkCap
//    (5 m/s at lag >= 1.5 m) keeps walk gait active, hard-caps any one-frame game walk spike to <= 5 m/s, and shifts
//    up to 16 m/s into deterministic placing while keeping walk + placing <= 2 x v + 3 = 21 m/s (0.67 m at 32 ms, well
//    below tribe_walk_player's 0.864 m jump threshold).
// 3. During a second loss burst while lagging, extrapolation decay drops sp to 1-4 m/s and driver.h's (sp + catch_up)
//    clamped placing to 4.5-6 m/s (125710 t1, 125859 t7). Raising WalkPlace::catch_up to cover want_place - sp lets the
//    copy close at up to budget - walk (<= 18 m/s placing, <= 21 m/s total) even when sp decayed.
// Off: mirror_lead_speed's bound only, walk_speed -1, base catch_up unchanged (0.7.16).
constexpr float kLagCatchMin = 1.f;    // m behind its aim: start lag catch-up boost
constexpr float kLagWalkFull = 1.5f;   // m behind its aim: walk_speed cap reaches kLagWalkCap
constexpr float kLagWalkCap = 5.f;     // m/s: game walk cap while lagging >= 1.5 m (5 + 16 = 21 m/s ceiling)
constexpr float kLagCloseTime = 0.35f; // s: lag-based speed floor when target slowed/decayed (lag / 0.35 s, max 9 m/s)
constexpr float kLagCatchBase = 3.f;   // m/s: BUG-0619's base catch_up in the frame budget
struct CatchBound {
    float lead_speed; // WalkPlace::lead_speed (0: no bound)
    float walk_speed; // WalkPlace::walk_speed (-1: the target's speed)
    float catch_up;   // WalkPlace::catch_up (>= base_catch)
};
// `lead_speed` mirror_lead_speed's, `lead_sp` / `sp` / `late_rate` as there, `base_catch` / `catch_prop` / `lead_fix`
// WalkPlace's catch-up inputs, `lag` the mirror's distance to its aim.
inline CatchBound mirror_catch_bound(float lead_speed, bool catch_fix, float lead_sp, float sp, float late_rate,
                                     float base_catch, bool catch_prop, bool lead_fix, float lag)
{
    if (!catch_fix || !(sp > 0.f))
        return {lead_speed, -1.f, base_catch};
    const float rate = late_rate > 1.f ? late_rate : 1.f;
    const float body = lead_sp >= 0.f ? lead_sp / rate : sp;
    const float body_walk = std::min(sp, std::max(body, 0.5f));
    if (!(lag >= kLagCatchMin)) {
        if (lead_speed > 0.f && body_walk < sp)
            return {lead_speed, body_walk, base_catch};
        return {lead_speed, -1.f, base_catch};
    }
    const float max_v = std::max(body, kLagCatchMax);
    const float v = std::min(std::max(body, lag / kLagCloseTime), max_v);
    const float budget = 2.f * v + kLagCatchBase;
    const float t = std::min(1.f, (lag - kLagCatchMin) / (kLagWalkFull - kLagCatchMin));
    const float walk_cap = kLagCatchMax + t * (kLagWalkCap - kLagCatchMax);
    const float walk = std::min(body_walk, walk_cap);
    const float want_place = std::min(std::max(0.f, budget - walk), 2.f * max_v);
    const float old_cu =
        (catch_prop && lead_fix) ? std::max(base_catch, std::min(lag / 0.25f, sp + base_catch)) : base_catch;
    const float old_place =
        lead_speed > 0.f ? std::min(sp + old_cu, std::max(0.f, 2.f * lead_speed + old_cu - sp)) : (sp + old_cu);
    if (!(want_place > old_place + 0.05f) && !(walk < sp))
        return {lead_speed, -1.f, base_catch};
    const float new_base = std::max(base_catch, want_place - sp);
    float cu = new_base;
    if (catch_prop && lead_fix)
        cu = std::max(cu, std::min(lag / 0.25f, sp + new_base));
    const float want_ls = std::max(0.5f, 0.5f * (want_place + walk - cu));
    const float ls = lead_speed > 0.f ? std::max(want_ls, std::min(lead_speed, 0.5f * (budget - cu))) : want_ls;
    return {std::max(ls, 0.5f), walk < sp ? walk : -1.f, new_base};
}

// BUG-1460: a walking citizen whose tribe pointer (+0x1014) is null makes the game's make-way step
// (Creature_AskGroupToMakeWay 0xC28530) read that null tribe (0x00C8F6D3). `coop.fix tribe.makeway_null`: such a call
// asks nobody (the hook returns false without calling the game); everything else calls the game's function
inline bool makeway_skip(bool fix, bool citizen, const void* tribe) { return fix && citizen && !tribe; }
// BUG-1460 (`coop.fix tribe.body_still`): a dead member's mirror that was taken out of its tribe is not walked any more
// (its walk ended once, put where the host's body lies); off: driven on by mirror_step as a living mirror
inline bool body_still(bool fix, bool host_body, bool detached) { return fix && host_body && detached; }

// ---------------- audit 0.7.15.5 TR items and the save's taken members (0.7.17 WP-B1) ----------------

// BUG-1494 (TR-8, `coop.fix tribe.tree_mask`): a Flora tree has fruit left to gather: cTreeData +0x48 (`left`, a bit
// per fruit) is not 0. `slots` is +0x4C (every fruit slot: 0x07 small, 0x1F big, never 0). Off: the two read as one
// u64 (0.7.16.1), so every tree passed, an empty one too
inline bool tree_has_fruit(bool fix, uint32_t left, uint32_t slots)
{
    return fix ? left != 0 : ((uint64_t)slots << 32 | left) != 0;
}

// BUG-1493 (TR-7, `coop.fix tribe.air_release`): a member mirror's air hold (BUG-0946) goes when nothing places the
// mirror from the host's air list any more: the host is away or this guest elsewhere (`local`: its own game plays the
// mirror), or no snapshot came for 3 s (`stale`). Off: the hold stays (re-placed at the old height until the host is
// back)
inline bool air_release(bool fix, bool held, bool local, bool stale) { return fix && held && (local || stale); }

// BUG-1495 (TR-9 part 2, `coop.fix tribe.elsewhere_anims`): a MSG_TRIBE_ANIM / MSG_NPC_ANIM kind a guest that plays
// another world of the host's stage (`elsewhere`) drops: the host's theme music (4 play, 5 move) and party music (7
// play), and the host's game-over caption or pause going up (20 / 21 with `up`). Stops (6, 8) and a caption's or
// pause's end pass (they end only what the relay started, or a wait). Off: nothing dropped (0.7.16.1)
inline bool elsewhere_drops(bool fix, bool elsewhere, uint8_t kind, bool up)
{
    if (!fix || !elsewhere)
        return false;
    if (kind == 4 || kind == 5 || kind == 7)
        return true;
    return (kind == 20 || kind == 21) && up;
}

// BUG-1496 (TR-11, `coop.fix tribe.theme_end`): what happens to a theme slot the relay plays on this guest when the
// host stops it (kind 6) or the session ends. `in_tribe`: this game is in the Tribe stage with its theme manager.
// Now: stop it in Tribe; outside Tribe (an editor) keep it for the stop at the return. Off (0.7.16.1): a stop outside
// Tribe is lost, the session's end forgets the slots and stops nothing
enum class ThemeEnd { Stop, Later, Lost };
inline ThemeEnd theme_end(bool fix, bool in_tribe, bool session_end)
{
    if (!fix)
        return in_tribe && !session_end ? ThemeEnd::Stop : ThemeEnd::Lost;
    return in_tribe ? ThemeEnd::Stop : ThemeEnd::Later;
}

// BUG-1522: one stripped slot in a tribe's member/selectable list or a domestic herd.
// A selectable slot points to the spatial subobject, so retain the member's identity separately.
template <class Ref>
struct StrippedMember {
    Ref owner;
    Ref member;
    uintptr_t off;
    void* slot;
};

template <class Ref, class Alive, class Contains>
bool took_goes_back(bool fix, const StrippedMember<Ref>& entry, Alive alive, Contains contains)
{
    // Check both identities before reading a vector in a possibly recycled tribe or herd.
    return !fix || (alive(entry.owner) && alive(entry.member) && !contains(entry.owner.p, entry.off, entry.slot));
}

// ---------------- WP-F1 (0.7.99): BUG-1347 & BUG-1458 ----------------

// BUG-1347 (`coop.fix tribe.hold_track`): Citizen_SetHandheldItem's attach (0xC240E0) looks up the current animation
// via 0x9FF700, which scans pending (+0xF4C) and playing (+0xF0C) tracks in slot order without checking fade state
// (+0xC0). Binding to a pending (0) or fading-out (3) track makes the hold modifier tick (0xC11240) delete the hold on
// the very next frame. Handle formula verified at 0x9FF63C..0x9FF659 / 0x9FF79D..0x9FF7AE.
inline uint32_t track_handle(uint32_t slot, uint32_t gen)
{
    if (slot > 0xFu)
        return 0;
    return ((slot + 1u) & 0xFFu) | (gen << 8);
}

inline bool track_live_state(int state) { return state == 1 || state == 2; }

// A reattach binds a new modifier to the current animation. A restart can
// reuse the animation id, so compare the live track handle as well.
struct HandState {
    int item = 0, hand = 0;
    uint32_t animation = 0, track = 0;
    bool operator==(const HandState&) const = default;
};

enum class HandOp { Set, Repair, Bind, Retry, Restart };
struct HandChange {
    game::LiveRef ref;
    uint32_t epoch;
    HandState state;
    HandOp op;
    int item;
    uint16_t member = 0;
    uint32_t hold_anim = 0;
    double since = 0;
};

class HandQueue {
    using Task = void (*)(void*);
    std::map<void*, HandChange> pending;
    uintptr_t ticket = 0;

public:
    void clear()
    {
        pending.clear();
        ++ticket;
    }
    size_t size() const { return pending.size(); }
    void request(const HandChange& change, void (*post)(Task, void*), Task drain)
    {
        if (!change.ref)
            return;
        const bool first = pending.empty();
        pending[change.ref.p] = change;
        if (first)
            post(drain, reinterpret_cast<void*>(++ticket));
    }
    template <class Read, class Apply>
    void drain(void* scheduled, uint32_t epoch, Read read, Apply apply)
    {
        const auto gen = reinterpret_cast<uintptr_t>(scheduled);
        if (gen != ticket)
            return;
        auto batch = std::exchange(pending, {});
        for (const auto& [c, change] : batch) {
            if (gen != ticket)
                break;
            HandState current;
            if (change.epoch == epoch && game::alive(change.ref) && read(c, current) && current == change.state)
                apply(change);
        }
    }
};

enum class HoldRetryAction { None, Clear, Retry, RestartAndRetry };

// BUG-1347: decides what held_items_tick should do when a mirror has a bound host hold (`hold_bound`) whose modifier
// is missing (`!has_hold`). With `track_fix` on, retries run every 0.15 s (up to 4 times) and restart the bound anim
// if the mirror dropped back to idle while the host hold is still fresh (< 2.0 s).
inline HoldRetryAction hold_retry_action(bool retry_fix, bool track_fix, bool hold_bound, bool has_hold,
                                         double since_set, double since_hold, uint8_t retries, bool has_item,
                                         bool same_anim, bool slow_tick)
{
    if (!retry_fix || !hold_bound || has_hold || !has_item)
        return HoldRetryAction::None;
    const double interval = track_fix ? 0.15 : 0.30;
    const uint8_t max_retries = track_fix ? 4 : 2;
    if (!track_fix && !slow_tick)
        return HoldRetryAction::None;
    if (since_set < interval)
        return HoldRetryAction::None;
    if (retries >= max_retries)
        return HoldRetryAction::Clear;
    if (!same_anim) {
        if (track_fix && since_hold >= 0.0 && since_hold < 2.0)
            return HoldRetryAction::RestartAndRetry;
        return HoldRetryAction::Clear;
    }
    return HoldRetryAction::Retry;
}

// A queued restart is a request, not proof that the host's hold is still fresh.
inline bool retry_still_due(const HandChange& change, bool retry_fix, bool track_fix, bool bound, bool has_hold,
                            double now, double set_at, uint8_t retries, bool drawn)
{
    if (set_at <= 0)
        return false;
    const auto action = hold_retry_action(retry_fix, track_fix, bound, has_hold, now - set_at, now - change.since,
                                          retries, drawn && change.item > 0, change.state.animation == change.hold_anim, true);
    return change.op == HandOp::Restart ? action == HoldRetryAction::RestartAndRetry : action == HoldRetryAction::Retry;
}

template <class Attach, class Rescale>
void repair_hand(const HandChange& change, Attach attach, Rescale rescale)
{
    attach(change.ref.p, change.item);
    // The attachment has a new native scale even when the item id did not change.
    if (change.member && game::alive(change.ref))
        rescale(change.member, change.ref);
}

// BUG-1458 (`coop.fix tribe.hand_side`): Citizen_PickHandBone (0x00C24270) chooses a citizen's primary hand slot by
// `mObjectId % num_hands`, so a guest's mirror picks the opposite hand ~50% of the time (chief staff raised on the
// opposite side). Replicating the host's hand slot (1-based) lets the guest select the same limb slot and compute the
// matching secondary hand (+0xFC8) with the game's own opposite-side rule.
struct HandLimb {
    int bone = -1;
    uint8_t side = 0;
};

inline int find_hand_slot(const HandLimb* limbs, int n, int bone)
{
    if (!limbs || n <= 0)
        return -1;
    for (int i = 0; i < n; i++)
        if (limbs[i].bone == bone)
            return i;
    return -1;
}

inline int pick_secondary_slot(const HandLimb* limbs, int n, int primary)
{
    if (!limbs || n <= 0 || primary < 0 || primary >= n)
        return -1;
    int first = (primary + 1) % n;
    uint8_t pside = limbs[primary].side;
    for (int d = first; d != primary; d = (d + 1) % n)
        if (limbs[d].side != pside)
            return d;
    return first;
}

// ---------------- friendly fire (BUG-0899) ----------------

// True when `victim_owner` is a different player's member and Tribe friendly fire is enabled.
inline bool can_ff_target(bool ff_on, uint8_t my_id, uint8_t victim_owner)
{
    return ff_on && my_id < kNobody && victim_owner < kNobody && victim_owner != my_id;
}

enum class FfGate : uint8_t { Normal = 0, Allow = 1, Block = 2 };

// Cross-player damage gate inside the shared player tribe.
inline FfGate ff_damage_gate(bool ff_on, uint8_t att_owner, uint8_t vic_owner)
{
    if (att_owner < kNobody && vic_owner < kNobody && att_owner != vic_owner)
        return ff_on ? FfGate::Allow : FfGate::Block;
    return FfGate::Normal;
}

enum class FfStep : uint8_t { Wait = 0, Walk = 1, Hit = 2 };

// Host tick step for a friendly-fire attack order between two members of the shared player tribe.
constexpr float kFfMeleeRange = 4.0f;
inline FfStep ff_combat_step(float dist, double now, double next_walk, double next_hit)
{
    if (dist > kFfMeleeRange)
        return now >= next_walk ? FfStep::Walk : FfStep::Wait;
    return now >= next_hit ? FfStep::Hit : FfStep::Wait;
}

// ---------------- Tribe epic hostility (BUG-1542) & UFO mirror stage (BUG-1543) ----------------

// BUG-1542 (`coop.fix tribe.epic_hostile`): candidate species tier for the co-op epic in Tribe stage.
// Species table relation values (cSpeciesRelationshipManager::GetRelationship, 0xBA40E0):
//   0 = none/undiscovered, 1 = scared, 2 = aggressive, 3 = neutral, 4 = friendly, 5 = hostile, 6 = allied.
// Tiers (lower is preferred; ties broken by distance to the player village):
//   0 = wild, non-domesticated, non-friendly, and undiscovered (0) or hostile (2/5)
//   1 = wild, non-domesticated, non-friendly (e.g. neutral 3 or scared 1)
//   2 = wild, non-domesticated fallback (friendly/allied wild species only when no non-friendly wild exists)
//   3 = domesticated fallback (only when no non-domesticated species exists on the planet)
// Off: every non-player animal gets tier 0 (nearest wins regardless of domesticated/friendly state).
inline int epic_candidate_tier(bool fix, bool domesticated, bool herd_friendly, int species_rel)
{
    if (!fix)
        return 0;
    if (domesticated)
        return 3;
    const bool friendly = herd_friendly || species_rel == 4 || species_rel == 6;
    if (friendly)
        return 2;
    if (species_rel == 0 || species_rel == 2 || species_rel == 5)
        return 0;
    return 1;
}

// True when candidate (tier, dist) beats current best (best_tier, best_dist).
inline bool epic_candidate_better(int tier, float dist, int best_tier, float best_dist)
{
    return tier < best_tier || (tier == best_tier && dist < best_dist);
}

// True when the host should also update the picked species' cSpeciesRelationshipManager record to hostile (5):
// only for non-domesticated, non-friendly wild species (tier <= 1) whose current relation is not already hostile (2/5).
// Never overwrites a friendly/allied/domesticated species record (tier >= 2) if fallback had to pick one.
inline bool epic_should_force_species_hostile(bool fix, int picked_tier, int current_rel)
{
    return fix && picked_tier <= 1 && current_rel != 2 && current_rel != 5;
}

// BUG-1543 (`coop.fix tribe.ufo_mirror`): stages where the host mirrors drama UFOs to guests (K_UFO).
// Off: Creature stage only (0.7.16). On: Creature and Tribe stages.
inline bool ufo_mirror_stage(bool fix, uint32_t mode_id)
{
    constexpr uint32_t kCreatureMode = 0x1654C01u;
    constexpr uint32_t kTribeMode = 0x1654C02u;
    return mode_id == kCreatureMode || (fix && mode_id == kTribeMode);
}

// The last mirror leaves the registry before the outside-frame destroy pump runs.
inline bool strip_ufo_mirror(void* obj, const auto& mirrors, auto serial)
{
    if (game::proxy_destroy_pending(obj))
        return true;
    for (const auto& m : mirrors)
        if (m.ref.p == obj && m.ref.serial != 0 && m.ref.serial == serial(obj))
            return true;
    return false;
}

// ---------------- Tribe guest social befriending (BUG-1561) ----------------

constexpr uint8_t kCmdSocialPlay = 5;   // MSG_TRIBE_CMD sub-kind: guest plays instrument/weapon slot 0..5
constexpr uint8_t kAnimTribeSocial = 22; // MSG_TRIBE_ANIM sub-kind: host -> guest Tribal social session state sync
constexpr uint8_t kAnimPenEggs = 23;     // MSG_TRIBE_ANIM sub-kind: host -> guest domesticated pen + egg basket food (BUG-1660)
constexpr uint8_t kAnimToolPose = 24;    // MSG_TRIBE_ANIM sub-kind: host -> guest tool shack move/rotate pose (BUG-1662)
constexpr uint8_t kAnimTribeCombat = 25;     // MSG_TRIBE_ANIM sub-kind: host -> guest combat weapon status & real cooldowns (BUG-1683, BUG-1643)
constexpr uint8_t kAnimTribeTraps = 26;      // MSG_TRIBE_ANIM sub-kind: host -> guest visual trap positions (BUG-1643)
constexpr uint8_t kAnimTribeProjectile = 27; // MSG_TRIBE_ANIM sub-kind: host -> guest cosmetic spear/torch projectile (BUG-1855)
constexpr uint8_t kAnimTribeEvent = 28;      // MSG_TRIBE_ANIM sub-kind: host -> guest whitelisted Tribal event log alert (BUG-1855)
constexpr uint8_t kAnimTribeMaxHp = 29;      // MSG_TRIBE_ANIM sub-kind: host -> guest member max HP for ratio sync (BUG-1856)
constexpr uint8_t kAnimTribeSocialAudio = 30; // MSG_TRIBE_ANIM sub-kind: host -> guest Tribal social 0x03CDD1A9 audio prop (BUG-1986)
constexpr uint8_t kAnimBuildingHp = 31;       // MSG_TRIBE_ANIM sub-kind: host -> guest live hut & tool shack HP sync (BUG-2039)
constexpr uint8_t kAnimPlannerTotem = 32;     // MSG_TRIBE_ANIM sub-kind: host -> guest Village Planner tool unlocks, totem segments, Outfitter flags (BUG-2040)
constexpr uint8_t kAnimRosterUi = 33;         // MSG_TRIBE_ANIM sub-kind: host -> guest roster activity badge, in-combat glow, baby growth % (BUG-2041)

constexpr uint32_t kTribeSocialAudioWin = 0x203E9874u;  // victory stinger / win flag reset
constexpr uint32_t kTribeSocialAudioStop = 0x1C0EA007u; // stop social performance music

// BUG-1986: Exact 12 EA Snd procedural audio properties written by Tribal SocialSession BT
// (0x00DA2F30, 0x00DA0100, 0x00D9FE60) via AudioSystem command 0x03CDD1A9.
inline bool is_tribe_social_audio_prop(uint32_t prop_hash)
{
    switch (prop_hash) {
    case 0x3F9F7E1Au: // session pos.x
    case 0x3F9F7E1Bu: // session pos.y
    case 0x3F9F7E18u: // session pos.z
    case 0x40F3A3B0u: // maracas performer count
    case 0x71D8757Fu: // didgeridoo performer count
    case 0xE491E7A0u: // wooden horns performer count
    case 0x3415C241u: // maracas hit count
    case 0xE3F56950u: // didgeridoo hit count
    case 0x29E31A31u: // wooden horns hit count
    case 0x52FB8F90u: // matched instrument hit chime
    case kTribeSocialAudioWin:
    case kTribeSocialAudioStop:
        return true;
    default:
        return false;
    }
}

inline bool is_tribe_social_audio_end_prop(uint32_t prop_hash)
{
    return prop_hash == kTribeSocialAudioStop || prop_hash == kTribeSocialAudioWin;
}

// BUG-1991: Atomic two-step shutdown state machine for Tribal social performance audio (Stop + Win-flag reset).
// Decides once for the whole shutdown sequence and keeps the second reset step eligible even after leaving Tribe.
struct SocialAudioRelayState {
    bool host_active = false;
    bool host_win_reset_pending = false;
    bool guest_active = false;
    bool guest_win_reset_pending = false;

    bool host_should_send(bool in_tribe, uint32_t prop_hash, bool force_end = false) const
    {
        if (!is_tribe_social_audio_prop(prop_hash))
            return false;
        if (force_end)
            return true;
        if (in_tribe)
            return true;
        return is_tribe_social_audio_end_prop(prop_hash) && (host_active || host_win_reset_pending);
    }

    void host_note_sent(bool in_tribe, uint32_t prop_hash, float val, bool force_end = false)
    {
        if (force_end)
            return; // unified shutdown clears state once after both stop + win-reset complete
        if (prop_hash == kTribeSocialAudioStop && val >= 0.5f) {
            host_active = false;
            host_win_reset_pending = true;
        } else if (prop_hash == kTribeSocialAudioWin && val <= 0.0f) {
            host_win_reset_pending = false;
        } else if (in_tribe) {
            host_active = true;
            if (prop_hash == kTribeSocialAudioWin && val > 0.0f)
                host_win_reset_pending = true;
        }
    }

    bool host_needs_end() const { return host_active || host_win_reset_pending; }
    void host_mark_ended()
    {
        host_active = false;
        host_win_reset_pending = false;
    }

    bool guest_should_apply(bool in_tribe, uint32_t prop_hash) const
    {
        if (!is_tribe_social_audio_prop(prop_hash))
            return false;
        if (in_tribe)
            return true;
        return is_tribe_social_audio_end_prop(prop_hash) && (guest_active || guest_win_reset_pending);
    }

    void guest_note_applied(uint32_t prop_hash, float val)
    {
        if (prop_hash == kTribeSocialAudioStop && val >= 0.5f) {
            guest_active = false;
            guest_win_reset_pending = true;
        } else if (prop_hash == kTribeSocialAudioWin && val <= 0.0f) {
            guest_win_reset_pending = false;
        } else if (!is_tribe_social_audio_end_prop(prop_hash)) {
            guest_active = true;
        } else if (prop_hash == kTribeSocialAudioWin && val > 0.0f) {
            guest_active = true;
            guest_win_reset_pending = true;
        }
    }

    bool guest_needs_end() const { return guest_active || guest_win_reset_pending; }
    void guest_mark_ended()
    {
        guest_active = false;
        guest_win_reset_pending = false;
    }
};

// BUG-1987: Only notify about refused foreign selections when NO own members were selected in the same bulk click/box.
inline bool should_notify_foreign_selection(bool fix, unsigned own_selected_n, unsigned foreign_refused_n)
{
    return fix && own_selected_n == 0 && foreign_refused_n > 0;
}

// BUG-1855: Combat/ability animation starts (PlayAnimation how=1, PlayAnimTo how=2, or spear throw anim 0x02C39370)
// must be sent reliably and never suppressed by the 0.5 s hold_play_at / hold_at guards on Guest.
inline bool is_combat_anim_start(uint8_t how, uint32_t anim)
{
    return how == 1 || how == 2 || anim == 0x02C39370u;
}

// BUG-1855 / BUG-1864: Tribal stage cUIEventLog::ShowEvent (group 0x182CD6CE) raid and food-steal alerts.
// Relationship alerts (0x507C1213..0x507C1217) already fire locally via 0x00CDF4D0 on Guests, and 0xAF9432AB /
// 0x7C5B1068 are Timeline IDs never passed to ShowEvent.
constexpr uint32_t kTribeEventGroup = 0x182CD6CEu;
inline bool is_relayed_tribe_event(uint32_t group_id, uint32_t instance_id)
{
    if (group_id != kTribeEventGroup)
        return false;
    switch (instance_id) {
    case 0x166B09F6u: // NPC raid start
    case 0xB87901DEu: // food raid
    case 0xA52DEB66u: // food stolen
    case 0xE2DEF8B4u: // wild-animal food raid alert (cTribeFoodRaidEvent::TriggerEvent EP1 0x00D4F02C)
        return true;
    default:
        return false;
    }
}

// ChooseInputActionID (0xCCF130) returns 0x2B ("Select your Chieftain to socialize!") when clicking a neutral/friendly
// NPC villager in Social Mode if playerTribe->mpLeader (+0x11C) is not selected. In Together co-op, the host owns the
// single native mpLeader (or may give all members/leader away): allow any player who has living own members selected
// and either does not own mpLeader, is a guest, or (BUG-1986) has musicians / an active Together session to join.
inline int choose_social_override(bool fix, bool active, bool rivals, int raw_action, bool own_selected,
                                  bool owns_leader, bool is_guest, bool host_joint_musicians = false,
                                  bool has_tribe_leader = true)
{
    if (fix && active && !rivals && has_tribe_leader && raw_action == 0x2B && own_selected &&
        (!owns_leader || is_guest || host_joint_musicians))
        return 0x27;
    return raw_action;
}

// TribeAbilities (0x0169DE64) slots 0..5 -> cTribeTool specialized tool types 1..6:
//   0..2 = weapons (1=Flaming Torches, 2=Stone Axes, 3=Throwing Spears, BUG-1683, BUG-1873)
//   3..5 = instruments (4=Wooden Horns, 5=Maracas, 6=Didgeridoos, BUG-1561, BUG-1873)
inline int tribe_tool_for_ability_slot(uint32_t slot)
{
    return slot <= 5u ? (int)(slot + 1u) : 0;
}

inline int instrument_tool_for_slot(uint32_t slot)
{
    return slot == 3 ? 4 : slot == 4 ? 5 : slot == 5 ? 6 : 0;
}

inline int weapon_tool_for_slot(uint32_t slot)
{
    return slot <= 2u ? (int)(slot + 1u) : 0;
}

// BUG-1979: use unselected actors only when no selected actor has the requested tool (RTS-07).
// A selected actor on cooldown still matches. Return whether the tool exists, even if nobody can fire.
template <class Actor, class Eligible, class Selected>
inline bool ready_tool_users(const std::vector<Actor>& actors, int tool, Eligible eligible, Selected selected,
                             std::vector<uint16_t>& ready)
{
    ready.clear();
    bool match = false, selected_match = false;
    for (const auto& actor : actors) {
        if (actor.tool != tool || !eligible(actor.owner))
            continue;
        match = true;
        if (selected(actor.id)) {
            if (!selected_match)
                ready.clear(); // discard tentative unselected actors
            selected_match = true;
        } else if (selected_match) {
            continue;
        }
        if (actor.ready)
            ready.push_back(actor.id);
    }
    return match;
}

// BUG-1974: the guest has already chosen its fighters or musicians. If they died, left or changed owners
// in transit, a different member must not spend the same ability. Each live actor may fire only once.
template <class Resolve>
inline std::vector<void*> tool_ability_targets(const std::vector<uint16_t>& ids, Resolve resolve)
{
    std::vector<void*> targets;
    for (uint16_t id : ids) {
        void* actor = resolve(id);
        if (actor && std::find(targets.begin(), targets.end(), actor) == targets.end())
            targets.push_back(actor);
    }
    return targets;
}

// AbilityBar_Status (0xD49220 -> 0xD1FB30) return code for Tribe weapon slots 0..2 on a guest (BUG-1683):
// 0 = usable (in combat with matching weapon & ready), 0xF = in combat on cooldown, 0xE = no member in combat with weapon.
inline uint32_t tribe_weapon_ability_status(bool fix, bool has_in_combat_match, bool any_ready)
{
    if (!fix)
        return 1;
    if (!has_in_combat_match)
        return 0xEu;
    return any_ready ? 0u : 0xFu;
}

// AbilityBar_Status (0xD49220 -> 0xD1FB30) return code for Tribe instrument slots 3..5 on a guest during a synced
// Tribal social performance: 0 = usable, 0xF = wait for turn / cooling down, 0xE = no performer with that instrument.
inline uint32_t tribe_social_ability_status(bool fix, bool session_active, bool can_play, bool has_matching_performer,
                                            bool any_ready)
{
    if (!fix || !session_active)
        return 1;
    if (!can_play)
        return 0xFu;
    if (!has_matching_performer)
        return 0xEu;
    return any_ready ? 0u : 0xFu;
}

// BUG-1863: Accumulate SocialMeterUI pending progress queue deltas ([ui+0x10..0x14], {float delta, float rate})
// into an isolated session's progress float clamped to [0, 1].
inline float accumulate_social_progress(float current, float added_delta)
{
    float base = std::isfinite(current) ? current : 0.0f;
    float delta = std::isfinite(added_delta) ? added_delta : 0.0f;
    return std::clamp(base + delta, 0.0f, 1.0f);
}

inline float sum_social_progress_deltas(const float* deltas, size_t count)
{
    if (!deltas)
        return 0.0f;
    float sum = 0.0f;
    for (size_t i = 0; i < count; i++) {
        if (std::isfinite(deltas[i]))
            sum += deltas[i];
    }
    return sum;
}

// BUG-1863: Whether a Tribal SocialSession must use ScopedSocialUi + g_social_snaps instead of Host's live
// [TribeGameUI+0x50] meter (Rivals: any non-Host tribe; Together: any concurrent session != live HUD session).
inline bool should_isolate_social_session(bool rivals, bool is_host_tribe, bool has_live_together_session,
                                          bool is_live_together_session)
{
    if (rivals)
        return !is_host_tribe;
    return has_live_together_session && !is_live_together_session;
}

// BUG-1068 / BUG-1561 / BUG-1856: guest CitizenActions that should register the village's goal mission on the host
// (15 = raid, 7 = attack citizen, 9 = food gift, 26 = social performance).
inline bool guest_mission_action(int action, bool social_fix)
{
    return action == 15 || action == 7 || action == 9 || (social_fix && action == 26);
}

// ---------------- Tribe guest consequence abilities (BUG-1564) ----------------

constexpr uint8_t kCmdConsequenceAbility = 6; // MSG_TRIBE_CMD sub-kind: guest activates Tribe consequence ability (types 52..57)
constexpr uint8_t kCmdSellTool = 7;           // MSG_TRIBE_CMD sub-kind: Together guest sells tool shack (BUG-1642)
constexpr uint8_t kCmdMoveTool = 8;           // MSG_TRIBE_CMD sub-kind: guest moves/rotates tool shack in Planner (BUG-1662)
constexpr uint8_t kCmdStanceEmote = 9;        // MSG_TRIBE_CMD sub-kind: guest toggles stance cheer/threaten emote (BUG-1662)

// BUG-1642 / BUG-1662 / BUG-1873: Valid Tribe tool shack kinds (1..9: 1=Flaming Torches, 2=Stone Axes,
// 3=Throwing Spears, 4=Wooden Horns, 5=Maracas, 6=Didgeridoos, 7=Gathering Canes, 8=Fishing Spears, 9=Healing Rods).
inline bool valid_tribe_tool_kind(int kind) { return kind >= 1 && kind <= 9; }

// BUG-1662: Validate a tool shack move/rotate target position relative to its owning village center.
inline bool valid_tool_move_pos(float tx, float ty, float tz, float nx, float ny, float nz, float max_radius = 150.0f)
{
    if (!std::isfinite(tx) || !std::isfinite(ty) || !std::isfinite(tz) || !std::isfinite(nx) || !std::isfinite(ny) ||
        !std::isfinite(nz))
        return false;
    float dx = nx - tx, dy = ny - ty, dz = nz - tz;
    return (dx * dx + dy * dy + dz * dz) <= (max_radius * max_radius);
}

// BUG-1660: Sanitize replicated egg basket food value (cTribe+0x2C0) before writing on Guest.
inline float sanitize_pen_egg_food(float raw)
{
    if (!std::isfinite(raw) || raw < 0.0f)
        return 0.0f;
    return std::min(raw, 1000.0f);
}

// Native Tribe consequence ability types (cCreatureAbility +0x08, table 0x0169DE4C slots 0..5, verified GOG 2024):
//   52 (0x34) Traps            <- Cell Carnivore  (0xCFB01B93)
//   53 (0x35) Refreshing Storm <- Cell Herbivore  (0xA8EC6F99)
//   54 (0x36) Flying Fish      <- Cell Omnivore   (0x5ECE4770)
//   55 (0x37) Fire Bombs       <- Creature Aggressive (0x17E5EF84)
//   56 (0x38) Fireworks        <- Creature Social     (0xFD159D91)
//   57 (0x39) Beastmaster      <- Creature Adaptable  (0xB9DE15F2)
constexpr int kConsAbilityMin = 52;
constexpr int kConsAbilityMax = 57;
constexpr int kConsAbilitySlots = 6;
constexpr int kConsAbilityTraps = 52;
constexpr int kConsAbilityStorm = 53;
constexpr int kConsAbilityFlyingFish = 54;
constexpr int kConsAbilityFireBombs = 55;
constexpr int kConsAbilityFireworks = 56;
constexpr int kConsAbilityBeastmaster = 57;

constexpr uint32_t kCardCellCarnivore = 0xCFB01B93u;
constexpr uint32_t kCardCellHerbivore = 0xA8EC6F99u;
constexpr uint32_t kCardCellOmnivore = 0x5ECE4770u;
constexpr uint32_t kCardCreatureAggressive = 0x17E5EF84u;
constexpr uint32_t kCardCreatureSocial = 0xFD159D91u;
constexpr uint32_t kCardCreatureMixed = 0xB9DE15F2u;

inline bool is_consequence_ability_type(int ab_type)
{
    return ab_type >= kConsAbilityMin && ab_type <= kConsAbilityMax;
}

inline int consequence_ability_slot(int ab_type)
{
    return is_consequence_ability_type(ab_type) ? (ab_type - kConsAbilityMin) : -1;
}

// SetChieftain can attach a staff. Keep the entire command, including leader selection,
// outside Present and resolve its sender and target again before entering the engine.
struct ConsequenceTarget {
    game::LiveRef tribe;
    uint32_t epoch;
    bool rivals;
    std::string player;
};

class ConsequenceQueue {
    struct Request {
        uint8_t from;
        int type;
        ConsequenceTarget target;
    };
    using Task = void (*)(void*);
    std::map<uintptr_t, Request> pending;
    uintptr_t ticket = 0;

public:
    void clear() { pending.clear(); }
    void forget(uint8_t id) { std::erase_if(pending, [id](const auto& e) { return e.second.from == id; }); }
    size_t size() const { return pending.size(); }
    size_t held(uint8_t id) const
    {
        return std::count_if(pending.begin(), pending.end(), [id](const auto& e) { return e.second.from == id; });
    }

    bool request(uint8_t from, int type, ConsequenceTarget target, void (*post)(Task, void*), Task drain)
    {
        if (!target.tribe || !is_consequence_ability_type(type) || !post || held(from) >= kConsAbilitySlots)
            return false;
        pending.emplace(++ticket, Request{from, type, std::move(target)});
        post(drain, reinterpret_cast<void*>(ticket));
        return true;
    }

    template<class Resolve, class Execute>
    void drain(void* data, Resolve resolve, Execute execute)
    {
        auto node = pending.extract(reinterpret_cast<uintptr_t>(data));
        if (node.empty())
            return;
        const auto& [from, type, was] = node.mapped();
        const auto now = resolve(from);
        if (now.tribe.p == was.tribe.p && now.tribe.serial == was.tribe.serial && now.epoch == was.epoch &&
            now.rivals == was.rivals && now.player == was.player && game::alive(was.tribe))
            execute(from, type, now);
    }
};

inline const char* consequence_ability_name(int ab_type)
{
    switch (ab_type) {
    case kConsAbilityTraps: return "Traps";
    case kConsAbilityStorm: return "Refreshing Storm";
    case kConsAbilityFlyingFish: return "Flying Fish";
    case kConsAbilityFireBombs: return "Fire Bombs";
    case kConsAbilityFireworks: return "Fireworks";
    case kConsAbilityBeastmaster: return "Beastmaster";
    default: return "Unknown";
    }
}

// Returns the consequence card ID required for Tribe ability type `ab_type` (52..57),
// and writes the stage index (0 = Cell, 1 = Creature, -1 = invalid) to `out_stage`.
inline uint32_t required_card_for_ability(int ab_type, int& out_stage)
{
    switch (ab_type) {
    case kConsAbilityTraps:
        out_stage = 0;
        return kCardCellCarnivore;
    case kConsAbilityStorm:
        out_stage = 0;
        return kCardCellHerbivore;
    case kConsAbilityFlyingFish:
        out_stage = 0;
        return kCardCellOmnivore;
    case kConsAbilityFireBombs:
        out_stage = 1;
        return kCardCreatureAggressive;
    case kConsAbilityFireworks:
        out_stage = 1;
        return kCardCreatureSocial;
    case kConsAbilityBeastmaster:
        out_stage = 1;
        return kCardCreatureMixed;
    default:
        out_stage = -1;
        return 0;
    }
}

// Inverse lookup: returns Tribe consequence ability type (52..57) unlocked by Cell or Creature card, or 0.
inline int ability_for_consequence_card(uint32_t card)
{
    switch (card) {
    case kCardCellCarnivore: return kConsAbilityTraps;
    case kCardCellHerbivore: return kConsAbilityStorm;
    case kCardCellOmnivore: return kConsAbilityFlyingFish;
    case kCardCreatureAggressive: return kConsAbilityFireBombs;
    case kCardCreatureSocial: return kConsAbilityFireworks;
    case kCardCreatureMixed: return kConsAbilityBeastmaster;
    default: return 0;
    }
}

enum class ConsAbilityResult : uint8_t {
    Allow = 0,
    Disabled = 1,
    InvalidType = 2,
    CardMismatch = 3,
    OnCooldown = 4,
    NoTribe = 5,
    NoChieftain = 6,
};

inline ConsAbilityResult validate_consequence_ability(bool fix_on, int ab_type, uint32_t cell_card,
                                                      uint32_t creature_card, bool has_tribe, bool has_chieftain,
                                                      bool on_cooldown)
{
    if (!fix_on)
        return ConsAbilityResult::Disabled;
    int stage = -1;
    uint32_t req = required_card_for_ability(ab_type, stage);
    if (!req || stage < 0)
        return ConsAbilityResult::InvalidType;
    uint32_t have = (stage == 0) ? cell_card : creature_card;
    if (have != req)
        return ConsAbilityResult::CardMismatch;
    if (!has_tribe)
        return ConsAbilityResult::NoTribe;
    if (!has_chieftain)
        return ConsAbilityResult::NoChieftain;
    if (on_cooldown)
        return ConsAbilityResult::OnCooldown;
    return ConsAbilityResult::Allow;
}

// GD-13 (BUG-1810): Shared party cooldown scale in Tribe Together so 3-4 players cannot stack 4x abilities.
inline double together_shared_cd_factor(size_t player_count)
{
    if (player_count <= 2)
        return 1.0;
    if (player_count == 3)
        return 0.85;
    return 0.75;
}

// Per-player and persistent-key cooldown guard on host (bridges DoAction(22) to native cooldown, survives DC-rejoin,
// and enforces shared party-scaled cooldown in Tribe Together).
struct ConsCooldowns {
    static constexpr size_t kPlayers = 8;
    static constexpr double kMinGuardSec = 1.5;
    double ready_at[kPlayers][kConsAbilitySlots] = {};
    // GD-13 (BUG-1810): Persistent per-player-key cooldowns (never wiped on kPlayerLeave) and shared Together cooldown.
    std::map<std::string, std::array<double, kConsAbilitySlots>> ready_by_key;
    double shared_ready_at[kConsAbilitySlots] = {};

    void clear()
    {
        for (size_t p = 0; p < kPlayers; p++)
            for (int s = 0; s < kConsAbilitySlots; s++)
                ready_at[p][s] = 0.0;
        ready_by_key.clear();
        for (int s = 0; s < kConsAbilitySlots; s++)
            shared_ready_at[s] = 0.0;
    }

    // BUG-1674: Clear a disconnecting player's slot-indexed cooldowns (used by Guest local HUD; Host uses ready_by_key).
    void clear_player(uint8_t player)
    {
        if (player >= kPlayers)
            return;
        for (int s = 0; s < kConsAbilitySlots; s++)
            ready_at[player][s] = 0.0;
    }

    double remaining(uint8_t player, int ab_type, double now) const
    {
        int s = consequence_ability_slot(ab_type);
        if (player >= kPlayers || s < 0 || now >= ready_at[player][s])
            return 0.0;
        return ready_at[player][s] - now;
    }

    bool on_cooldown(uint8_t player, int ab_type, double now) const
    {
        int s = consequence_ability_slot(ab_type);
        if (player >= kPlayers || s < 0)
            return true;
        return now < ready_at[player][s];
    }

    void mark_used(uint8_t player, int ab_type, double now, double cooldown_sec = kMinGuardSec)
    {
        int s = consequence_ability_slot(ab_type);
        if (player >= kPlayers || s < 0)
            return;
        ready_at[player][s] = now + std::max(0.0, cooldown_sec);
    }

    double remaining_key(const std::string& key, int ab_type, double now) const
    {
        int s = consequence_ability_slot(ab_type);
        if (key.empty() || s < 0)
            return 0.0;
        auto it = ready_by_key.find(key);
        if (it == ready_by_key.end() || now >= it->second[s])
            return 0.0;
        return it->second[s] - now;
    }

    bool on_cooldown_key(const std::string& key, int ab_type, double now) const
    {
        int s = consequence_ability_slot(ab_type);
        if (s < 0)
            return true;
        return remaining_key(key, ab_type, now) > 0.0;
    }

    void mark_used_key(const std::string& key, int ab_type, double now, double cooldown_sec = kMinGuardSec)
    {
        int s = consequence_ability_slot(ab_type);
        if (key.empty() || s < 0)
            return;
        auto& arr = ready_by_key[key];
        double want = now + std::max(0.0, cooldown_sec);
        if (want > arr[s])
            arr[s] = want;
    }

    double shared_remaining(int ab_type, double now) const
    {
        int s = consequence_ability_slot(ab_type);
        if (s < 0 || now >= shared_ready_at[s])
            return 0.0;
        return shared_ready_at[s] - now;
    }

    bool shared_on_cooldown(int ab_type, double now) const
    {
        int s = consequence_ability_slot(ab_type);
        if (s < 0)
            return true;
        return now < shared_ready_at[s];
    }

    void mark_shared_used(int ab_type, double now, double cooldown_sec)
    {
        int s = consequence_ability_slot(ab_type);
        if (s < 0)
            return;
        double want = now + std::max(0.0, cooldown_sec);
        if (want > shared_ready_at[s])
            shared_ready_at[s] = want;
    }

    size_t active_entries() const
    {
        size_t n = 0;
        for (size_t p = 0; p < kPlayers; p++)
            for (int s = 0; s < kConsAbilitySlots; s++)
                if (ready_at[p][s] > 0.0)
                    n++;
        n += ready_by_key.size();
        for (int s = 0; s < kConsAbilitySlots; s++)
            if (shared_ready_at[s] > 0.0)
                n++;
        return n;
    }
};

// ---------------- BUG-1580: Outfitter baby guard, MSG_TRIBE_ANIM UDP chunking, native ability cooldown ----------------

// TribeStage_BabyBorn (0xCD74A0) has only two callers:
//  1) hut-buy message 0x63BBC42 (from_hut_msg = true, return address 0xCD8ED3)
//  2) TribeStage_Enter (0xCD7B21) when TribeStage+0x3A3 == 0 (returning from Outfitter or fresh stage start).
// Stage re-entry from Outfitter must NEVER send CMD_BABY on a guest or spawn an extra baby when the player tribe
// already has members (or in Tribe Rivals).
inline bool allow_baby_born_call(bool fix_on, bool is_guest, bool from_hut_msg, bool has_existing_members,
                                 bool rivals_active)
{
    if (!fix_on)
        return true;
    if (!from_hut_msg) {
        if (is_guest)
            return false;
        if (has_existing_members || rivals_active)
            return false;
    }
    return true;
}

// UDP payload budget for MSG_TRIBE_ANIM / MSG_NPC_ANIM (leaves >= 100 bytes headroom below net::kMaxPacket = 1200).
constexpr size_t kAnimMaxPayload = 1100;

// Fixed per-entry wire size for list-format MSG_TRIBE_ANIM sub-kinds (header = 2 bytes: u8 kind, u8 count).
// Returns 0 for non-list / variable-format sub-kinds.
inline size_t anim_list_entry_bytes(uint8_t kind)
{
    switch (kind) {
    case 2: return 12;  // MemberAnim: u16 id, u32 anim, u8 how, u8 a, u32 b
    case 3: return 6;   // anim snap: u16 id, u32 anim
    case 9: return 6;   // air: u16 id, f32 agl
    case 10: return 7;  // idle: u16 id, u32 anim, u8 how
    case 11: return 6;  // hold (no item): u16 id, u32 anim
    case 12: return 7;  // hold (with item): u16 id, u32 anim, u8 item
    case 14: return 10; // phase: u16 id, u32 anim, f32 t
    case 15: return 16; // phase2: u16 id, u32 anim, f32 t, f32 a0, u16 b0
    case 16: return 16; // phase_tracks: u16 id, u32 anim, f32 t, f32 a0, u16 b0
    default: return 0;
    }
}

// Splits an oversized list-format MSG_TRIBE_ANIM payload into chunks that each fit within `max_payload`.
// Non-list or already-fitting payloads are returned unchanged as a single chunk.
inline std::vector<std::vector<uint8_t>> split_anim_payload(const uint8_t* data, size_t len,
                                                            size_t max_payload = kAnimMaxPayload)
{
    std::vector<std::vector<uint8_t>> out;
    if (!data || len == 0)
        return out;
    if (len <= max_payload || len < 2) {
        out.emplace_back(data, data + len);
        return out;
    }
    uint8_t kind = data[0];
    size_t count = data[1];
    size_t esz = anim_list_entry_bytes(kind);
    if (esz == 0 || count == 0 || 2 + count * esz != len || max_payload < 2 + esz) {
        out.emplace_back(data, data + len);
        return out;
    }
    size_t per = std::min<size_t>(255, (max_payload - 2) / esz);
    if (per == 0)
        per = 1;
    for (size_t off = 0; off < count; off += per) {
        size_t n = std::min(per, count - off);
        std::vector<uint8_t> chunk;
        chunk.reserve(2 + n * esz);
        chunk.push_back(kind);
        chunk.push_back((uint8_t)n);
        const uint8_t* src = data + 2 + off * esz;
        chunk.insert(chunk.end(), src, src + n * esz);
        out.push_back(std::move(chunk));
    }
    return out;
}

// BUG-1580: Native cCreatureBase ability cooldown check (+0xC28..+0xC2C vector + bitmasks +0xBEC playing / +0xBF8
// recharging). Bounds-checks `ab_idx < cd_count` and requires the playing or recharging bit to actually be set so
// stale/uninitialized 0.0f entries (which cCreatureBase::Update 0xC15540 never recharges) cannot cause permanent false
// OnCooldown denials.
inline bool native_ability_on_cooldown(int ab_idx, size_t cd_count, uint32_t playing_word, uint32_t recharging_word,
                                       float pct)
{
    if (ab_idx < 0 || (size_t)ab_idx >= cd_count)
        return false;
    uint32_t bit = 1u << (ab_idx & 31);
    if (((playing_word | recharging_word) & bit) == 0)
        return false;
    return std::isfinite(pct) && pct < 0.999f;
}

inline double consequence_guard_cooldown(float native_recharge_sec)
{
    if (std::isfinite(native_recharge_sec) && native_recharge_sec >= 2.0f)
        return std::min<double>((double)native_recharge_sec, 300.0);
    return ConsCooldowns::kMinGuardSec;
}

// BUG-1677 / BUG-1660 / BUG-1643 / Pass 2 #278 #3 / #302 P2 #8: Citizen actions / BT nodes where a Guest rival
// tribe citizen on Host needs IsPlayerOwned spoofed to its own tribe (never during knockout 0x05CA7FA7 or death
// 0x04861814). Includes Fishing (1), Gathering (2), and PickLeader leader/tool emotes (0xB5399D36).
inline bool should_spoof_rivals_citizen_bt(int active_action, uint32_t bt_node)
{
    if (bt_node == 0x05CA7FA7u || bt_node == 0x04861814u) // chieftain knockout or citizen death: never spoof
        return false;
    if (active_action == 1 || active_action == 2 || active_action == 22 || active_action == 9 ||
        active_action == 15 || active_action == 7 || active_action == 10 || active_action == 27)
        return true;
    if (bt_node == 0x05218BB3u || bt_node == 0x0462855Eu || bt_node == 0xB5399D36u) // BT_Combat / BT_GiftFood / PickLeader
        return true;
    return false;
}

// BUG-1677: Realign hut state decision comparing Host and Guest kFlDown bits.
enum class HutRealignAction : uint8_t {
    None = 0,
    Fell = 1,       // Host down, Guest up -> fell hut (with neutral attacker in Tribe Rivals)
    RevertUp = 2,   // Host up, Guest down -> restore hut combat state 0 + health (Host reloaded save)
};

inline HutRealignAction decide_hut_realign(bool fix_hut_fall, bool host_down, bool local_down, bool is_player_hut,
                                           bool keep_own_hut)
{
    if (!fix_hut_fall)
        return HutRealignAction::None;
    if (host_down && !local_down)
        return (is_player_hut && keep_own_hut) ? HutRealignAction::None : HutRealignAction::Fell;
    if (!host_down && local_down)
        return HutRealignAction::RevertUp;
    return HutRealignAction::None;
}

// BUG-1716: Project 4 Flying Fish bundle offsets onto an orthonormal tangent basis around normalize(center)
// so bundles spawn along the planet surface rather than raw world XY (buried or floating).
struct FishPos3 {
    float x = 0.f, y = 0.f, z = 0.f;
};
inline std::vector<FishPos3> flying_fish_ring_positions(float cx, float cy, float cz, float radius = 2.5f)
{
    std::vector<FishPos3> out;
    out.reserve(4);
    float len = std::sqrt(cx * cx + cy * cy + cz * cz);
    if (!std::isfinite(len) || len < 1e-3f) {
        for (int k = 0; k < 4; k++) {
            float ang = (float)k * 1.5707963f;
            out.push_back({cx + std::cos(ang) * radius, cy + std::sin(ang) * radius, cz});
        }
        return out;
    }
    float nx = cx / len, ny = cy / len, nz = cz / len;
    // Reference axis least aligned with normal
    float ax = 0.f, ay = 0.f, az = 1.f;
    if (std::fabs(nz) >= 0.9f) {
        ax = 1.f;
        ay = 0.f;
        az = 0.f;
    }
    // u = normalize(cross(n, a))
    float ux = ny * az - nz * ay;
    float uy = nz * ax - nx * az;
    float uz = nx * ay - ny * ax;
    float ulen = std::sqrt(ux * ux + uy * uy + uz * uz);
    if (ulen > 1e-6f) {
        ux /= ulen;
        uy /= ulen;
        uz /= ulen;
    }
    // v = cross(n, u)
    float vx = ny * uz - nz * uy;
    float vy = nz * ux - nx * uz;
    float vz = nx * uy - ny * ux;
    for (int k = 0; k < 4; k++) {
        float ang = (float)k * 1.5707963f;
        float ca = std::cos(ang) * radius;
        float sa = std::sin(ang) * radius;
        out.push_back({cx + ux * ca + vx * sa, cy + uy * ca + vy * sa, cz + uz * ca + vz * sa});
    }
    return out;
}

// BUG-1716: Beastmaster 4-animal cap per player.
constexpr size_t kMaxBeastmasterAnimals = 4;
inline size_t beastmaster_cap_room(size_t existing_live, size_t max_animals = kMaxBeastmasterAnimals)
{
    return existing_live < max_animals ? (max_animals - existing_live) : 0;
}

// BUG-1716: Trap sync sends n=0 reliably once when transitioning from non-empty to empty so Guests clear proxies.
struct TrapSyncDecision {
    bool send = false;
    bool reliable = false;
};
inline TrapSyncDecision decide_trap_sync(size_t live_count, bool& had_any)
{
    if (live_count > 0) {
        had_any = true;
        return {true, false};
    }
    if (had_any) {
        had_any = false;
        return {true, true};
    }
    return {false, false};
}

// BUG-1718 & BUG-1777 (TRIBE-07) & BUG-2028: Preconditions for Host Action 25 DomesticateAnimal validation.
// Stock Spore species relation values: 4 = Friendly (needs FeedWild Action 20 first, 0x00CD13DF..0x00CD149D),
// 5 = Hostile (NEVER tameable!), 6 = Allied (ready for DomesticateAnimal + Action 25).
constexpr float kMaxDomesticateOrderDist = 80.0f;
constexpr uint32_t kTamePetBtNode = 0x05655019u;
constexpr int kTameBoneItem = 0xC;
constexpr int kActionFeedWild = 20;
constexpr int kActionTamePet = 25;

inline bool is_domesticate_species_rel_ok(int species_rel)
{
    return species_rel == 6;
}
inline bool can_domesticate_target(size_t valid_citizens, bool is_epic, int species_rel, float min_citizen_dist,
                                   float max_dist = kMaxDomesticateOrderDist)
{
    if (valid_citizens == 0 || is_epic || !is_domesticate_species_rel_ok(species_rel))
        return false;
    return std::isfinite(min_citizen_dist) && min_citizen_dist >= 0.0f && min_citizen_dist <= max_dist;
}
enum class DomesticateAction : uint8_t {
    Reject = 0,
    WalkOnly = 1,       // Allied (rel == 6) and >80m: walk toward target without calling DomesticateAnimal yet
    DomesticateNow = 2, // Allied (rel == 6) and <=80m: call DomesticateAnimal and issue DoAction(25) to 1 adult
    FeedWild = 3,       // Friendly (rel == 4): rewrite order to Action 20 (FeedWild, 0x00D9DC40) instead of taming
};
inline DomesticateAction decide_domesticate_order(size_t valid_citizens, bool is_epic, int species_rel,
                                                  float min_citizen_dist,
                                                  float max_dist = kMaxDomesticateOrderDist)
{
    if (valid_citizens == 0 || is_epic || !std::isfinite(min_citizen_dist) || min_citizen_dist < 0.0f)
        return DomesticateAction::Reject;
    if (species_rel == 4)
        return DomesticateAction::FeedWild;
    if (species_rel != 6)
        return DomesticateAction::Reject;
    return min_citizen_dist <= max_dist ? DomesticateAction::DomesticateNow : DomesticateAction::WalkOnly;
}

// BUG-2028: Recover citizens stuck in the infinite bone-licking taming loop (BT node 0x05655019 / bone item 0xC).
inline bool should_clear_tame_bone(uint32_t bt_node, int active_action, int held_item, bool being_overridden)
{
    if (being_overridden)
        return bt_node == kTamePetBtNode || active_action == kActionTamePet || held_item == kTameBoneItem;
    return held_item == kTameBoneItem && bt_node != kTamePetBtNode && active_action != kActionTamePet;
}

// BUG-1775 (TRIBE-02) & BUG-2029: Check whether a citizen can safely take temporary tribe+0x11C leadership
// for a consequence ability. With BUG-2029, armed citizens (tools 1..6) are allowed as fallback casters
// because ScopedTribeInt temporarily swaps kHeldToolOff to 0xB (staff, 1 tool slot) so GetAbilityCount
// (0x00C24DB0) returns species_count + 7 and GetAbility (0x00C24E40) never hits NULL+8.
inline bool can_temp_lead_for_consequence(int held_tool, int ab_idx, size_t cd_vec_count, bool allow_armed = true)
{
    if (!allow_armed && held_tool >= 1 && held_tool <= 6)
        return false;
    if (ab_idx < 0 || (size_t)ab_idx >= cd_vec_count)
        return false;
    return true;
}

// BUG-1864 & BUG-2029: cCreatureCitizen::GetAbilityCount (0x00C24DB0) returns species_count + tool_slots +
// (IsLeader ? 6 : 0), where tool_slots == 0 for {0, 7, 8, 10}, 2 for {1..6}, and 1 for {9, 0xB}.
// Temporarily swapping kHeldToolOff to 0xB whenever held != 9 && held != 0xB ensures tool_slots == 1,
// keeping Beastmaster (species_count + 6) in range and preventing armed (1..6) citizens from querying NULL
// at species_count + 7.
inline bool needs_staff_slot_for_consequence(int held_tool)
{
    return held_tool != 9 && held_tool != 0xB;
}

// BUG-2029: Choose the best consequence-ability caster: prefer unarmed/co-chief first, falling back to armed (1..6).
struct ConseqCasterCandidate {
    bool eligible = false;
    bool is_co_chief = false;
    int held_tool = 0;
};
inline int pick_conseq_caster(const std::vector<ConseqCasterCandidate>& cands)
{
    int best = -1;
    int best_rank = 99;
    for (size_t i = 0; i < cands.size(); i++) {
        const auto& c = cands[i];
        if (!c.eligible)
            continue;
        bool armed = (c.held_tool >= 1 && c.held_tool <= 6);
        int rank = (armed ? 2 : 0) + (c.is_co_chief ? 0 : 1);
        if (rank < best_rank) {
            best_rank = rank;
            best = (int)i;
            if (best_rank == 0)
                break;
        }
    }
    return best;
}

// BUG-1778 (TRIBE-14): kCmdMoveTool rate gate: bypass 50ms intermediate Rotate throttle on final Drop (`is_final`).
inline bool allow_move_tool_rx(double now, double last_rx, bool is_final, double min_gap = 0.05)
{
    if (is_final)
        return true;
    return !(now > 0.0 && now - last_rx < min_gap);
}

// BUG-1779 (VIS-12): Gate Tribe own_species SetSpecies swaps on model_baked == 1 (or -1 = no bake mgr),
// falling back after `timeout_sec` so a species that never reports baked cannot stall forever.
constexpr double kSpeciesBakeTimeoutSec = 10.0;
inline bool species_bake_ready(int bake_state, double waited_sec, double timeout_sec = kSpeciesBakeTimeoutSec)
{
    if (bake_state != 0)
        return true;
    return std::isfinite(waited_sec) && waited_sec >= timeout_sec;
}

// BUG-1779 (VIS-17 / TRIBE-19): In Tribe Rivals, a Guest only hears relayed fire-pit party music
// for their own village or an allied player's village (filtering unallied rivals and distant NPCs).
inline bool allow_rivals_party_audio(uint8_t me, uint8_t village_owner, bool allied_with_owner)
{
    if (village_owner >= 4)
        return false;
    return village_owner == me || allied_with_owner;
}

// BUG-1719: Together-mode chief rescue requires a live partner member with positive health within 15 m.
inline bool can_rescue_chief(uint8_t rescuer_owner, uint8_t chief_owner, bool rescuer_dead, float rescuer_hp, float dist)
{
    return rescuer_owner < kNobody && rescuer_owner != chief_owner && !rescuer_dead &&
           std::isfinite(rescuer_hp) && rescuer_hp > 0.f && std::isfinite(dist) && dist < 15.f;
}

// BUG-1720: Rate-limit + epsilon-gate for Tribe Planner drag-rotation pose sends.
inline bool should_send_rotate_pose(double now, double last_sent, float pos_delta, float abs_rot_dot,
                                    double min_gap = 0.10, float pos_eps = 0.05f, float rot_dot_eps = 0.9995f)
{
    if (!std::isfinite(pos_delta) || !std::isfinite(abs_rot_dot))
        return false;
    if (now - last_sent < min_gap)
        return false;
    return pos_delta > pos_eps || abs_rot_dot < rot_dot_eps;
}

// ---------------- BUG-1810: Tribe Together Gameplay Design (GD-11, GD-30, GD-31, GD-34, GD-56) ----------------

// GD-11: Prevent Tribe Together healer infinite food printer.
// Requires >= 25% max HP actually healed across cross-player ticks, excludes recent Friendly Fire damage,
// enforces a 35s per-patient cooldown, and caps party-wide bonus food at +20 per rolling 60s window.
struct HealerFoodLimiter {
    static constexpr float kMinHealFraction = 0.25f;
    static constexpr double kPatientCooldownSec = 35.0;
    static constexpr double kFfTaintSec = 60.0;
    static constexpr double kPartyWindowSec = 60.0;
    static constexpr int kBonusFood = 5;
    static constexpr int kPartyMaxFoodPerWindow = 20;
    static constexpr double kAccumResetSec = 15.0;

    struct PatientState {
        float healed_accum = 0.0f;
        double last_tick_at = -1e9;
        double last_payout_at = -1e9;
        double last_ff_at = -1e9;
    };

    std::map<uint16_t, PatientState> patients;
    std::vector<double> party_payout_times;

    void clear()
    {
        patients.clear();
        party_payout_times.clear();
    }

    void note_ff_damage(uint16_t patient_id, double now)
    {
        if (!patient_id || !std::isfinite(now))
            return;
        auto& st = patients[patient_id];
        st.last_ff_at = now;
        st.healed_accum = 0.0f;
    }

    int on_cross_player_heal_tick(uint16_t patient_id, float hp_before, float hp_after, float max_hp, double now)
    {
        if (!patient_id || !std::isfinite(hp_before) || !std::isfinite(hp_after) ||
            !std::isfinite(max_hp) || max_hp <= 0.0f || !std::isfinite(now))
            return 0;
        auto& st = patients[patient_id];
        if (now - st.last_tick_at > kAccumResetSec)
            st.healed_accum = 0.0f;
        st.last_tick_at = now;
        if (hp_after > hp_before) {
            float clamped_before = std::max(0.0f, std::min(hp_before, max_hp));
            float clamped_after = std::min(hp_after, max_hp);
            if (clamped_after > clamped_before)
                st.healed_accum += (clamped_after - clamped_before);
        }
        if (!(hp_before < max_hp && hp_after >= max_hp))
            return 0;
        float total_healed = st.healed_accum;
        st.healed_accum = 0.0f;
        if (total_healed + 1e-4f < max_hp * kMinHealFraction)
            return 0;
        if (now - st.last_ff_at < kFfTaintSec)
            return 0;
        if (now - st.last_payout_at < kPatientCooldownSec)
            return 0;
        party_payout_times.erase(
            std::remove_if(party_payout_times.begin(), party_payout_times.end(),
                           [&](double t) { return (now - t) >= kPartyWindowSec; }),
            party_payout_times.end());
        if ((int)party_payout_times.size() * kBonusFood + kBonusFood > kPartyMaxFoodPerWindow)
            return 0;
        st.last_payout_at = now;
        party_payout_times.push_back(now);
        return kBonusFood;
    }
};

// GD-30: Tribe Together duet bonus (+35% of real positive progress delta only, capped per tick; 0 with no notes).
constexpr float kDuetBonusMult = 0.35f;
constexpr float kDuetMaxBonusPerTick = 0.12f;
constexpr float kDuetCapProgress = 0.97f;

struct DuetStepResult {
    float new_progress = 0.0f;
    float bonus_added = 0.0f;
    bool boosted = false;
};

inline DuetStepResult step_duet_progress(float cur, float prev, bool has_prev, float mult = kDuetBonusMult,
                                         float max_bonus = kDuetMaxBonusPerTick, float cap = kDuetCapProgress)
{
    DuetStepResult r{cur, 0.0f, false};
    if (!std::isfinite(cur) || cur < 0.0f)
        return r;
    if (!has_prev || !std::isfinite(prev) || cur <= prev + 1e-4f || cur >= cap)
        return r;
    float delta = cur - prev;
    float bonus = std::min(max_bonus, delta * mult);
    if (bonus <= 0.0f)
        return r;
    float next = std::min(cap, cur + bonus);
    if (next > cur + 1e-5f) {
        r.new_progress = next;
        r.bonus_added = next - cur;
        r.boosted = true;
    }
    return r;
}

// GD-31: Together chief cheat-death rescue (keyed by owner, explicit heal to 30% HP floor + 1.5s invulnerability,
// and gift lockout for recently damaged members or chiefs on active rescue cooldown).
constexpr double kChiefRescueCooldownSec = 60.0;
constexpr double kChiefRescueInvulnSec = 1.5;
constexpr double kGiveDamageLockoutSec = 15.0;

struct ChiefRescueDecision {
    bool triggered = false;
    bool block_hit = false; // true during post-rescue invulnerability or when explicitly healing up to 30% floor
    float new_dmg = 0.0f;
    float set_hp = 0.0f;    // > 0 when victim HP must be explicitly set/healed to floor
};

inline ChiefRescueDecision decide_chief_rescue(bool already_invuln, float hp, float max_hp, float dmg, double now,
                                               double last_owner_rescue_at, bool partner_near)
{
    ChiefRescueDecision d;
    d.new_dmg = dmg;
    if (already_invuln) {
        d.block_hit = true;
        d.new_dmg = 0.0f;
        return d;
    }
    if (!partner_near || !(max_hp > 0.0f) || !(dmg >= hp))
        return d;
    if (now - last_owner_rescue_at <= kChiefRescueCooldownSec)
        return d;
    float floor_hp = max_hp * 0.3f;
    d.triggered = true;
    if (hp < floor_hp) {
        d.block_hit = true;
        d.new_dmg = 0.0f;
        d.set_hp = floor_hp;
    } else {
        d.block_hit = false;
        d.new_dmg = std::max(0.0f, hp - floor_hp);
    }
    return d;
}

inline bool can_give_member(bool is_chief_member, double now, double last_damaged_at, double owner_rescue_at,
                            double damage_lockout = kGiveDamageLockoutSec,
                            double rescue_cd = kChiefRescueCooldownSec)
{
    if (std::isfinite(last_damaged_at) && (now - last_damaged_at) < damage_lockout)
        return false;
    if (is_chief_member && std::isfinite(owner_rescue_at) && (now - owner_rescue_at) < rescue_cd)
        return false;
    return true;
}

// GD-34: Co-op Epic fairness (real player damage thresholds + 1.25x party_difficulty amp cap + 5-min save cooldown).
constexpr float kEpicSoloMinFrac = 0.20f;
constexpr float kEpicCoopPerPlayerMinFrac = 0.10f;
constexpr int kEpicSoloFood = 30;
constexpr int kEpicCoopFood = 80;
constexpr float kEpicPartyAmpCap = 1.25f;
constexpr double kEpicSaveStripCooldownSec = 300.0;
constexpr double kEpicOutfitterGraceSec = 10.0; // BUG-1864: allow slow saves / confirmation dialogs before Outfitter

inline int epic_reward_food(const std::map<uint8_t, float>& player_damage, float max_hp, bool died_in_world)
{
    if (!died_in_world || !std::isfinite(max_hp) || max_hp <= 0.0f)
        return 0;
    float total = 0.0f;
    int qualified = 0;
    const float per_min = max_hp * kEpicCoopPerPlayerMinFrac;
    for (const auto& [pid, dmg] : player_damage) {
        if (pid >= kNobody || !std::isfinite(dmg) || dmg <= 0.0f)
            continue;
        total += dmg;
        if (dmg + 1e-3f >= per_min)
            qualified++;
    }
    if (total + 1e-3f < max_hp * kEpicSoloMinFrac)
        return 0;
    return qualified >= 2 ? kEpicCoopFood : kEpicSoloFood;
}

inline float cap_epic_party_damage(float raw_dmg, float scaled_dmg, bool is_epic_attacker)
{
    if (!is_epic_attacker || !std::isfinite(raw_dmg) || !std::isfinite(scaled_dmg) || raw_dmg <= 0.0f)
        return scaled_dmg;
    return std::min(scaled_dmg, raw_dmg * kEpicPartyAmpCap);
}

// GD-56: Tool shack ownership in Tribe Together (Host always allowed; Guests only own shacks or departed owner's).
inline bool can_modify_together_tool_shack(uint8_t actor_id, const std::string& actor_key, uint8_t owner_id,
                                           const std::string& owner_key, bool owner_present)
{
    if (actor_id == 0)
        return true;
    if (!owner_present)
        return true;
    if (!owner_key.empty() && !actor_key.empty())
        return actor_key == owner_key;
    return actor_id == owner_id;
}

// BUG-1982: cCreatureBase::GetCombatTarget (0x00C0EFC0) returns cCombatant* from +0xE7C, not cCreatureBase*.
// Native AbilityBar_Status (0x00D1FCC4..0x00D1FCD9) and AbilityBar_Use (0x00D1FF8D..0x00D1FFA6) check
// cCombatant::GetState (0x008E8230, +0x34) != 2 (dead).
constexpr uintptr_t kCombatantStateOff = 0x34;
constexpr int kCombatantDeadState = 2;

inline bool combatant_state_alive(int state) { return state != kCombatantDeadState; }

// BUG-2030: TribeStage::mGoalProgressHistory (+0x40) holds 16-byte tTribeGoalData entries on 32-bit Windows
// ({vtable 0x01477434, int kind, cTribe* tribe, uint32_t processed}, verified at 0x00CDB520 / 0x00CDB130).
struct GoalProgressEntry32 {
    uint32_t vtable;
    int32_t kind;
    uint32_t tribe_ptr;
    uint32_t processed;
};
static_assert(sizeof(GoalProgressEntry32) == 16, "tTribeGoalData must be 16 bytes");

inline bool goal_history_has_tribe(const GoalProgressEntry32* begin, const GoalProgressEntry32* end,
                                   uint32_t target_tribe_ptr)
{
    if (!target_tribe_ptr || !begin || !end || end <= begin)
        return false;
    size_t n = (size_t)(end - begin);
    if (n > 64u)
        n = 64u;
    for (size_t i = 0; i < n; i++)
        if (begin[i].tribe_ptr == target_tribe_ptr)
            return true;
    return false;
}

// ---------------- BUG-2038..BUG-2042: Tribal UI sync & polish ----------------

// BUG-2038: Radial cooldown sweep progress [0..1] for AbilityBar consequence buttons (52..57) and
// packed 0..255 cooldown progress for weapon (1..3) & instrument (4..6) buttons.
inline float cooldown_sweep_progress(double rem_sec, double total_sec)
{
    if (!std::isfinite(rem_sec) || rem_sec <= 0.0)
        return 1.0f;
    if (!std::isfinite(total_sec) || total_sec <= 0.0)
        return 0.0f;
    double ratio = 1.0 - (rem_sec / total_sec);
    return std::clamp((float)ratio, 0.0f, 1.0f);
}

inline uint8_t pack_ability_cd_pct(float pct)
{
    if (!std::isfinite(pct))
        return 255u;
    float c = std::clamp(pct, 0.0f, 1.0f);
    long v = std::lround(c * 255.0f);
    return (uint8_t)std::clamp<long>(v, 0L, 255L);
}

inline float unpack_ability_cd_pct(uint8_t pct)
{
    return (float)pct / 255.0f;
}

// Compute max cooldown progress [0..1] across matching selected mirrors (falling back to unselected
// eligible mirrors only if no selected mirror matches, matching ready_tool_users RTS-07 priority).
template <class Actor, class Eligible, class Selected>
inline bool selected_tool_ability_cd(const std::vector<Actor>& actors, int tool, Eligible eligible, Selected selected,
                                     float& out_cd)
{
    bool has_sel = false;
    bool has_any = false;
    float sel_max = 0.0f;
    float any_max = 0.0f;
    for (const auto& actor : actors) {
        if (actor.tool != tool || !eligible(actor.owner))
            continue;
        float cd = unpack_ability_cd_pct(actor.cd_pct);
        if (selected(actor.id)) {
            if (!has_sel || cd > sel_max)
                sel_max = cd;
            has_sel = true;
        }
        if (!has_any || cd > any_max)
            any_max = cd;
        has_any = true;
    }
    if (has_sel) {
        out_cd = sel_max;
        return true;
    }
    if (has_any) {
        out_cd = any_max;
        return true;
    }
    return false;
}

// BUG-2039: Non-lethal Guest building HP clamping (Main Huts & Tool Shacks).
// Always clamps live buildings >= 1.0f so Guest never kills a hut/tool locally (destruction comes from fell_hut_by / remove_tool).
constexpr float kGuestBuildingMinHp = 1.0f;

inline float clamp_guest_building_hp(float host_hp, float host_max_hp, float local_max_hp)
{
    if (!std::isfinite(host_hp) || host_hp <= 0.0f)
        return kGuestBuildingMinHp;
    if (std::isfinite(host_max_hp) && host_max_hp > 0.0f && std::isfinite(local_max_hp) && local_max_hp > 0.0f) {
        float scaled = (host_hp / host_max_hp) * local_max_hp;
        float hi = std::max(kGuestBuildingMinHp, local_max_hp);
        return std::clamp(scaled, kGuestBuildingMinHp, hi);
    }
    return std::max(kGuestBuildingMinHp, host_hp);
}

inline float non_lethal_building_damage_delta(float cur_hp, float target_hp)
{
    if (!std::isfinite(cur_hp) || !std::isfinite(target_hp))
        return 0.0f;
    float safe_target = std::max(kGuestBuildingMinHp, target_hp);
    if (cur_hp <= safe_target + 0.5f || cur_hp <= kGuestBuildingMinHp)
        return 0.0f;
    float max_safe = std::max(0.0f, cur_hp - kGuestBuildingMinHp);
    return std::min(cur_hp - safe_target, max_safe);
}

inline bool building_hp_changed_enough(float prev_hp, float cur_hp, float threshold = 1.0f)
{
    if (!std::isfinite(cur_hp))
        return false;
    if (!std::isfinite(prev_hp))
        return true;
    return std::fabs(cur_hp - prev_hp) >= threshold;
}

// BUG-2040: Village Planner earned tool rack bitmask diff (kinds 1..9), 3D Totem Pole segment count diff, and Outfitter flags.
constexpr uint32_t kAllToolKindsMask = 0x1FFu;
constexpr size_t kMaxTotemSegments = 5;
constexpr uint32_t kOutfitterPropKeys[3] = {0x0575E6E1u, 0x0575E6E2u, 0x0575E6E3u};

inline uint32_t diff_tool_unlock_mask(uint32_t host_mask, uint32_t local_mask)
{
    return (host_mask & kAllToolKindsMask) & ~(local_mask & kAllToolKindsMask);
}

inline size_t totem_segments_to_add(size_t local_count, size_t host_count, size_t max_slots = kMaxTotemSegments)
{
    size_t capped_host = std::min(host_count, max_slots);
    return capped_host > local_count ? (capped_host - local_count) : 0u;
}

// BUG-2040 / Pass 2 #302 #22: 0x0575E6E1..3 are one-shot TRG_Upgrade cinematic trigger flags (consumed by
// 0x575116e..70), NOT persistent Outfitter unlock flags. Return 0 so we never inject bogus cinematic triggers.
inline uint8_t outfitter_flags_for_tier(uint32_t hut_tier)
{
    (void)hut_tier;
    return 0x00u;
}

// BUG-2041 / Pass 2 #302 #29: Tribal roster activity badge (4-bit), under-attack glow (bit 4), baby flag (bit 5),
// and chieftain KO ring flag (bit 6).
inline uint8_t pack_roster_ui_flags(int activity, bool in_combat, bool is_baby, bool is_ko = false)
{
    uint8_t act = (uint8_t)(std::clamp(activity, 0, 15) & 0x0F);
    return (uint8_t)(act | (in_combat ? 0x10u : 0u) | (is_baby ? 0x20u : 0u) | (is_ko ? 0x40u : 0u));
}

inline int unpack_roster_activity(uint8_t flags)
{
    return (int)(flags & 0x0Fu);
}

inline bool unpack_roster_in_combat(uint8_t flags)
{
    return (flags & 0x10u) != 0u;
}

inline bool unpack_roster_is_baby(uint8_t flags)
{
    return (flags & 0x20u) != 0u;
}

inline bool unpack_roster_is_ko(uint8_t flags)
{
    return (flags & 0x40u) != 0u;
}

inline uint8_t pack_baby_growth_pct(float progress)
{
    if (!std::isfinite(progress))
        return 0u;
    float c = std::clamp(progress, 0.0f, 1.0f);
    long v = std::lround(c * 255.0f);
    return (uint8_t)std::clamp<long>(v, 0L, 255L);
}

inline float unpack_baby_growth_pct(uint8_t pct)
{
    return (float)pct / 255.0f;
}

inline int roster_card_unselected_state(bool fix, bool in_combat)
{
    return (fix && in_combat) ? 2 : 0;
}

// Target ring order classification for Guest mirrors (BUG-0570 / BUG-2041).
// Returns 0 for combat/gather/eat/tame/heal target rings, or -1 if no order ring should be retained.
inline int ring_order_kind(bool fix, int action, uint32_t target_noun, bool has_spatial)
{
    constexpr uint32_t kCitizen = 0x18EB4B7u;
    constexpr uint32_t kAnimal = 0x18EB45Eu;
    constexpr uint32_t kHut = 0x1E4DAAEu;
    constexpr uint32_t kTool = 0x18C8F0Cu;
    if (!fix) {
        return (action == 7 && (target_noun == kCitizen || target_noun == kAnimal)) ? 0 : -1;
    }
    if (!has_spatial)
        return -1;
    // Attack (7), Hunt (10), RaidHuts (15): citizens, wild animals, huts, and tool shacks.
    if (action == 7 || action == 10 || action == 15) {
        if (target_noun == kCitizen || target_noun == kAnimal || target_noun == kHut || target_noun == kTool)
            return 0;
        return -1;
    }
    // Gather / Eat / Tame / Heal / Repair / FeedWild / RaidFood orders retain kind = 0 target rings.
    switch (action) {
    case 0:  // Eat
    case 2:  // Gather fruit
    case 5:  // Heal
    case 8:  // RaidFood
    case 13: // CollectEgg
    case 14: // Bundle
    case 20: // FeedWild
    case 24: // Repair
    case 25: // Tame
    case 27: // GatherMeat
        return 0;
    default:
        return -1;
    }
}

// BUG-2042: Tribal Social Performance Meter state transitions (open gate, fail-drain preservation, back-to-back reset).
constexpr uint8_t kSocialMeterMinOpenState = 4;

inline bool should_open_social_meter(bool fix, bool active, uint8_t state, double now, double end_at)
{
    bool hold = (end_at > 0.0 && now < end_at);
    if (!fix)
        return active || hold;
    return (active && state >= kSocialMeterMinOpenState) || hold;
}

inline bool should_overwrite_social_progress(bool fix, uint8_t ui_outcome)
{
    if (!fix)
        return true;
    return ui_outcome != 2u;
}

inline bool should_reset_social_meter_for_new_session(bool fix, bool ui_open, bool active, uint8_t state,
                                                      uint8_t incoming_outcome, uint8_t ui_outcome,
                                                      uint8_t incoming_rel_level, uint8_t ui_rel_level)
{
    if (!fix || !ui_open || !active || state < kSocialMeterMinOpenState)
        return false;
    if (incoming_outcome == 0u && ui_outcome != 0u)
        return true;
    if (incoming_rel_level != ui_rel_level)
        return true;
    return false;
}

// P0-11: Stable SocialBand pool slot indexing (gSocialBandPool stride 0x210, mBand at +4, handle low 30 bits).
constexpr uint32_t kNoSocialSession = 0xFFFFFFFFu;
constexpr uint32_t kSocialBandPoolMinCap = 16u;
constexpr uintptr_t kSocialBandStride = 0x210u;
constexpr uintptr_t kSocialBandMemberOff = 0x4u;

inline uint32_t social_band_index_from_handle(uint32_t handle)
{
    uint32_t idx = handle & 0x3FFFFFFFu;
    return idx == 0x3FFFFFFFu ? kNoSocialSession : idx;
}

inline uint32_t social_band_index_from_ptr(uintptr_t session_ptr, uintptr_t pool_begin, uintptr_t pool_end)
{
    if (!session_ptr || !pool_begin || pool_end <= pool_begin)
        return kNoSocialSession;
    if (session_ptr < pool_begin + kSocialBandMemberOff || session_ptr >= pool_end)
        return kNoSocialSession;
    uintptr_t rel = session_ptr - (pool_begin + kSocialBandMemberOff);
    if (rel % kSocialBandStride != 0)
        return kNoSocialSession;
    return (uint32_t)(rel / kSocialBandStride);
}

// P0-12: Host Action 26 (social performance) requires a non-null tribe+0x11C chieftain pointer so
// CommunityApproach::Start (NULL+0xC0) and SOCIAL_BAND_PLAY_Tick (NULL+0xB20) cannot crash.
inline bool can_dispatch_social_action(bool has_tribe_leader) { return has_tribe_leader; }

// P0-13: cTribeModeStrategy::HandleSimulationUpdate dereferences playerTribe->GetLeader() (+0x11C) without a null
// check whenever cTribeUI+0x94 (mEnchantedAnimals) is non-empty.
inline bool should_use_tribe_ui_bm_expiry(bool player_leader_live, size_t ui_pushed, size_t ui_cap, bool is_domesticated)
{
    return player_leader_live && !is_domesticated && ui_pushed < ui_cap;
}

inline bool should_isolate_beastmaster(bool is_host, bool rivals_on, uint8_t owner, bool player_leader_live)
{
    if (!is_host || owner == 0 || owner >= 8)
        return false;
    // Always isolate Guest Beastmaster in Rivals, and also isolate Guest Beastmaster in Together mode so Guest casts
    // never leave cTribeUI+0x94 populated while playerTribe+0x11C is null/dead or overwrite Host's Beastmaster list.
    (void)rivals_on;
    (void)player_leader_live;
    return true;
}

// Regression helper (Discord crash leandrocrl, v0.8.10.2): Guest only intercepts TribeBaby_GrowthProgress when the
// synced roster_ui record still marks the mirror as a baby; once grown up (is_baby == false), it falls through to
// o_BabyGrowth(mgr, baby) with the preserved __thiscall cNpcTribeController* ECX.
inline bool baby_growth_use_synced_value(bool fix, bool is_guest, bool active, bool local_play, bool in_tribe,
                                         bool has_entry, bool is_baby)
{
    return fix && is_guest && active && !local_play && in_tribe && has_entry && is_baby;
}

// P1-21: cTribeModeStrategy::IsObjectAllowed checks key presence in +0xA8 regardless of mValue ("NEW!" badge cleared
// to 0 on Planner close by ClearNodeField4).
inline bool is_unlocked_tool_map_key(int key) { return key >= 1 && key <= 9; }

// P1-22: Compute the {4=Horns, 5=Maracas, 6=Didgeridoos} instrument bitmask for a rival performing tribe so
// CommunityApproach::Start populates session->mCommands (+0x1E4) from that tribe's own tools instead of Host's +0xA8.
// Falls back to Maracas (bit 5, vanilla starting instrument) if empty so mCommands never softlocks mMode = -1.
inline uint32_t social_session_instrument_mask(uint32_t built_mask, uint32_t purchased_mask, uint32_t held_mask)
{
    constexpr uint32_t kSocialInstBits = (1u << 4) | (1u << 5) | (1u << 6);
    uint32_t mask = (built_mask | purchased_mask | held_mask) & kSocialInstBits;
    return mask != 0u ? mask : (1u << 5);
}

// P1-24: Decide whether Host should relay a Tribal social audio property to `peer_id` in Tribe Rivals or Together.
// Fixes the contradictory owner >= 8u guard on end props and avoids killing another peer's own live social session.
inline bool should_relay_social_audio_to_peer(bool rivals_on, bool force_end, uint8_t owner, uint8_t peer_id,
                                              bool allied_with_owner, bool is_end, bool peer_needs_end,
                                              bool peer_has_live_social)
{
    if (peer_id == 0 || peer_id >= 8u)
        return false;
    if (!rivals_on || force_end)
        return true;
    if (owner < 8u) {
        if (peer_id != owner && !allied_with_owner)
            return false;
        if (is_end && peer_id != owner && peer_has_live_social)
            return false;
        return true;
    }
    return is_end && peer_needs_end && !peer_has_live_social;
}

// P1-26: Decide whether Host's TribeAllianceCelebration should run in Tribe Rivals.
// When invoked from SocialBand_OrderNodeDestroy, `has_ending_perf` gives the exact session+0x08 performing tribe so
// Host keeps its celebration even if an NPC audience member exits last. For non-SocialBand callers (e.g. food gifts),
// allow Host or NPC last-exit when Host is Allied with target_tribe, while blocking other player-owned rival tribes.
inline bool should_allow_alliance_celebration(bool rivals_on, bool has_ending_perf, bool ending_perf_is_host,
                                              bool has_bt_tribe, bool bt_is_host, bool bt_is_other_player,
                                              bool host_allied_with_target)
{
    if (!rivals_on)
        return true;
    if (has_ending_perf)
        return ending_perf_is_host;
    if (!has_bt_tribe || bt_is_host)
        return true;
    if (bt_is_other_player)
        return false;
    return host_allied_with_target;
}

// P1-28: Decide whether h_TribeRosterSyncCard needs to post 0x03E41916 (TribeRoster_PostCardState) for an unselected
// foreign villager. Avoids 60 Hz message spam on idle/hover frames while clearing rogue card glow on refused clicks.
inline bool should_post_roster_card_clear(bool was_refused, bool has_prev, uint32_t prev_state, bool has_cur,
                                          uint32_t cur_state, uint32_t want_state)
{
    if (has_cur && cur_state != want_state)
        return true;
    if (was_refused && (!has_prev || prev_state == want_state))
        return true;
    return false;
}

// Pass 2 #278 P0 #1: Find nearest cCommunityLayout slot index (matching EP1 cCommunityLayout::FindSlotIndex 0x00AFAAF0)
// so synced/moved tool shacks reserve their matching slot and Village Planner StartObjectPlacement never hits mSlots[-1].
struct LayoutSlotPos {
    float x = 0.f, y = 0.f, z = 0.f;
};
inline int find_nearest_layout_slot(const std::vector<LayoutSlotPos>& slots, float x, float y, float z)
{
    if (slots.empty() || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
        return -1;
    int best = -1;
    float best_d2 = 1e30f;
    for (size_t i = 0; i < slots.size(); i++) {
        float dx = x - slots[i].x;
        float dy = y - slots[i].y;
        float dz = z - slots[i].z;
        float d2 = dx * dx + dy * dy + dz * dz;
        if (std::isfinite(d2) && d2 < best_d2) {
            best_d2 = d2;
            best = (int)i;
        }
    }
    return best;
}

// Pass 3 TC-01: Never blindly overwrite a layout slot occupied by another live tool (which orphans the evicted
// tool and causes EP1 StartObjectPlacement 0x00D0FE52 to underflow mSlots[-1]). Plan the full slot transition
// first: relocate an undragged occupant into the mover's vacated slot (or nearest free slot), never touch a
// dragged occupant (move the incoming tool to a free slot instead), and abort rather than evicting if full.
struct LayoutSlotState {
    float x = 0.f, y = 0.f, z = 0.f;
    bool occupied = false;
    bool is_self = false;
    bool is_live_other = false;
    bool other_dragged = false;
};

struct LayoutSyncPlan {
    bool valid = false;
    bool clear_self_old = false;
    bool clear_stale_occupant = false;
    int tool_dst_idx = -1;
    int relocate_other_from = -1;
    int relocate_other_to = -1;
};

inline LayoutSyncPlan plan_tool_layout_sync(const std::vector<LayoutSlotState>& slots, int target_idx, float pos_x,
                                            float pos_y, float pos_z)
{
    LayoutSyncPlan plan{};
    if (slots.empty() || target_idx < 0 || (size_t)target_idx >= slots.size() || !std::isfinite(pos_x) ||
        !std::isfinite(pos_y) || !std::isfinite(pos_z))
        return plan;

    int prev_idx = -1;
    size_t self_count = 0;
    for (size_t i = 0; i < slots.size(); i++) {
        if (slots[i].is_self) {
            if (prev_idx < 0)
                prev_idx = (int)i;
            self_count++;
        }
    }

    auto find_free = [&](int pref_idx, float rx, float ry, float rz, int exclude_idx) -> int {
        auto is_open = [&](size_t i) {
            return (int)i != exclude_idx && (!slots[i].occupied || slots[i].is_self);
        };
        if (pref_idx >= 0 && (size_t)pref_idx < slots.size() && is_open((size_t)pref_idx))
            return pref_idx;
        int best = -1;
        float best_d2 = 1e30f;
        for (size_t i = 0; i < slots.size(); i++) {
            if (!is_open(i))
                continue;
            float dx = rx - slots[i].x, dy = ry - slots[i].y, dz = rz - slots[i].z;
            float d2 = dx * dx + dy * dy + dz * dz;
            if (std::isfinite(d2) && d2 < best_d2) {
                best_d2 = d2;
                best = (int)i;
            }
        }
        if (best >= 0)
            return best;
        // Fallback: reuse a slot holding only a dead/stale non-live occupant.
        for (size_t i = 0; i < slots.size(); i++) {
            if ((int)i == exclude_idx || slots[i].is_live_other)
                continue;
            float dx = rx - slots[i].x, dy = ry - slots[i].y, dz = rz - slots[i].z;
            float d2 = dx * dx + dy * dy + dz * dz;
            if (std::isfinite(d2) && d2 < best_d2) {
                best_d2 = d2;
                best = (int)i;
            }
        }
        return best;
    };

    const auto& dst = slots[(size_t)target_idx];
    if (dst.is_self) {
        plan.valid = true;
        plan.tool_dst_idx = target_idx;
        plan.clear_self_old = self_count > 1;
        return plan;
    }
    if (!dst.occupied) {
        plan.valid = true;
        plan.clear_self_old = self_count > 0;
        plan.tool_dst_idx = target_idx;
        return plan;
    }
    if (!dst.is_live_other) {
        plan.valid = true;
        plan.clear_self_old = self_count > 0;
        plan.clear_stale_occupant = true;
        plan.tool_dst_idx = target_idx;
        return plan;
    }
    if (!dst.other_dragged) {
        int reloc = find_free(prev_idx, dst.x, dst.y, dst.z, target_idx);
        if (reloc < 0)
            return plan; // layout full: refuse to evict another live tool
        plan.valid = true;
        plan.clear_self_old = self_count > 0;
        plan.relocate_other_from = target_idx;
        plan.relocate_other_to = reloc;
        plan.tool_dst_idx = target_idx;
        return plan;
    }
    // Target slot holds a live tool currently being dragged: never touch it; place incoming tool in a free slot.
    int alt = find_free(prev_idx, pos_x, pos_y, pos_z, target_idx);
    if (alt < 0)
        return plan;
    plan.valid = true;
    plan.clear_self_old = self_count > 0;
    plan.tool_dst_idx = alt;
    return plan;
}

// Pass 3 TC-13: Compute a tangent-plane point `radius_m` away from village center (cx, cy, cz) on a spherical planet.
inline void village_surface_offset_point(float cx, float cy, float cz, int slot_idx, float radius_m, float& ox,
                                         float& oy, float& oz)
{
    ox = cx;
    oy = cy;
    oz = cz;
    float r = std::sqrt(cx * cx + cy * cy + cz * cz);
    if (!std::isfinite(r) || r < 1.0f || !std::isfinite(radius_m))
        return;
    float nx = cx / r, ny = cy / r, nz = cz / r;
    float rx = (std::fabs(ny) < 0.9f) ? 0.0f : 1.0f;
    float ry = (std::fabs(ny) < 0.9f) ? 1.0f : 0.0f;
    float rz = 0.0f;
    float e1x = ny * rz - nz * ry;
    float e1y = nz * rx - nx * rz;
    float e1z = nx * ry - ny * rx;
    float e1l = std::sqrt(e1x * e1x + e1y * e1y + e1z * e1z);
    if (e1l > 1e-4f) {
        e1x /= e1l;
        e1y /= e1l;
        e1z /= e1l;
    }
    float e2x = ny * e1z - nz * e1y;
    float e2y = nz * e1x - nx * e1z;
    float e2z = nx * e1y - ny * e1x;
    float ang = 1.5707963f * (float)(slot_idx & 3) + 0.4f;
    float cs = std::cos(ang) * radius_m, sn = std::sin(ang) * radius_m;
    ox = cx + e1x * cs + e2x * sn;
    oy = cy + e1y * cs + e2y * sn;
    oz = cz + e1z * cs + e2z * sn;
}

// Pass 3 TC-12: Drain a departing player's Beastmaster animal & chief refs into deferred unenchant queues without
// calling any native game functions (pure mod state, safe in PLAYER_STATE and kPlayerLeave hooks).
template <class AnimalRef, class TribeRef, class PendingItem>
inline bool drain_beastmaster_leave_refs(std::vector<AnimalRef>& animals, AnimalRef& chief, const TribeRef& tribe,
                                         std::vector<PendingItem>& pending_animals,
                                         std::vector<AnimalRef>& pending_chiefs)
{
    bool moved = false;
    for (const auto& a : animals) {
        if (a.p) {
            pending_animals.push_back({a, tribe});
            moved = true;
        }
    }
    if (chief.p) {
        pending_chiefs.push_back(chief);
        moved = true;
    }
    animals.clear();
    chief = AnimalRef{};
    return moved;
}

// Pass 2 #278 P0 #2: Guard temporary cTribe::mpLeader (+0x11C) swaps against dead/KO/death-BT citizens and balance
// EA::AutoRefCount AddRef/Release even if cTribe::SetLeader(nullptr) or SetLeader(other) ran inside the scope.
constexpr uint32_t kBtNodeCitizenDeath = 0x04861814u;
constexpr uint32_t kBtNodeChieftainKo = 0x05CA7FA7u;

inline bool should_swap_together_chief_in_bt(bool ac_together, bool rivals_on, bool is_self_leader, bool self_dead,
                                             float self_hp, bool self_ko, uint32_t bt_node)
{
    if (!ac_together || rivals_on || is_self_leader)
        return false;
    if (self_dead || !std::isfinite(self_hp) || self_hp <= 0.0f || self_ko)
        return false;
    if (bt_node == kBtNodeCitizenDeath || bt_node == kBtNodeChieftainKo)
        return false;
    return true;
}

struct LeaderSwapRestorePlan {
    bool write_prev = false;   // restore slot = prev (transfers guard's owned ref on prev back to slot)
    bool write_null = false;   // clear slot = nullptr (prev died/was removed while swapped out, Pass 3 TC-06)
    bool release_prev = false; // slot changed permanently or prev became invalid; release guard's owned ref on prev
    bool release_next = false; // slot still held next; release the extra AddRef guard placed on next
};

inline LeaderSwapRestorePlan decide_leader_swap_restore(const void* prev, const void* next, const void* cur,
                                                        bool prev_still_valid)
{
    LeaderSwapRestorePlan p{};
    if (cur == next) {
        if (prev != nullptr && !prev_still_valid) {
            // Pass 3 TC-06: cTribe::RemoveMember skips SetLeader(nullptr) when tribe+0x11C is swapped to next;
            // never resurrect a dead/removed prev back into tribe+0x11C.
            p.write_null = true;
            p.release_prev = true;
            p.release_next = (next != nullptr);
            return p;
        }
        p.write_prev = true;
        p.release_next = (next != nullptr);
        return p;
    }
    if (cur == nullptr) {
        // SetLeader(nullptr) already called next->Release(); never double-release next.
        if (prev != nullptr && prev_still_valid) {
            p.write_prev = true;
        } else {
            p.release_prev = (prev != nullptr);
        }
        return p;
    }
    // SetLeader(other) already released next and AddRef'd cur; leave cur intact and release our held ref on prev.
    p.release_prev = (prev != nullptr);
    return p;
}

// Pass 2 #280 VA-P1-04: UTFWin IWindow* (+0x04 WindowAreaLayout) stores mFlags at +0x28, visibility bit 0 (& 1u).
inline bool window_flag_visible(uint32_t mflags) { return (mflags & 1u) != 0u; }

// Pass 2 #278 P1 #7: Merge Host's cTribeUI+0x94 animals with Guest isolated Beastmaster animals in Together mode
// (preserving order and deduplicating pointers) for SOCIAL_BAND_Activate.
inline std::vector<void*> merge_together_beastmaster_animals(const std::vector<void*>& host_animals,
                                                             const std::vector<void*>& guest_animals)
{
    std::vector<void*> out;
    out.reserve(host_animals.size() + guest_animals.size());
    auto push_uniq = [&](void* a) {
        if (!a)
            return;
        for (void* e : out)
            if (e == a)
                return;
        out.push_back(a);
    };
    for (void* a : host_animals)
        push_uniq(a);
    for (void* a : guest_animals)
        push_uniq(a);
    return out;
}

// Pass 2 #302 P1 #31: cAnimalTrap starts armed at mState == 2, fires 3 charges (2->3->4->5), and is exhausted at >= 5.
// Never erase g_trap_owners on mp114->IsRunning() no-ops or triggers 1-2.
constexpr int kTribeTrapArmedState = 2;
constexpr int kTribeTrapExhaustedState = 5;

inline bool should_erase_tribe_trap_owner(bool trap_listed, int state_after)
{
    return !trap_listed || state_after >= kTribeTrapExhaustedState;
}

// Pass 2 #278 P2 #1: Clear damaged/fire mState (1 -> 0) at retail 0.9f threshold (SPTribeHut.cpp:1221),
// and send full-HP repair transitions reliably.
constexpr float kBuildingClearDamagedRatio = 0.9f;

inline bool should_clear_building_damaged_state(int cur_state, float healed_hp, float max_hp)
{
    if (cur_state != 1 || !std::isfinite(healed_hp) || !std::isfinite(max_hp) || max_hp <= 0.0f)
        return false;
    return healed_hp >= max_hp * kBuildingClearDamagedRatio;
}

inline bool is_building_full_repair_transition(float prev_hp, float cur_hp, float max_hp)
{
    if (!std::isfinite(prev_hp) || !std::isfinite(cur_hp) || !std::isfinite(max_hp) || max_hp <= 0.0f)
        return false;
    return (prev_hp < max_hp - 0.5f) && (cur_hp >= max_hp - 0.5f);
}

// Pass 2 #302 P2 #6: Never call DomesticateAnimal or dispatch Action 25 once pen has >= 3 live pets (EP1 0x00DB5EC5
// ret=1 bug when count >= 3), and always convert WalkOnly to walk regardless of existing pen.
constexpr size_t kMaxDomesticatedPets = 3;

inline bool can_domesticate_with_pen_count(size_t live_pen_pets)
{
    return live_pen_pets < kMaxDomesticatedPets;
}

// Pass 2 #302 P1 #29: Compute [0..1] chieftain KO respawn progress fraction for Guest roster portrait ring (0x00CCA180).
inline float chief_ko_progress_fraction(float remaining_sec, float total_sec)
{
    if (!std::isfinite(remaining_sec) || !std::isfinite(total_sec) || total_sec <= 0.0f)
        return 0.0f;
    return std::clamp((total_sec - remaining_sec) / total_sec, 0.0f, 1.0f);
}

// Pass 2 #280 P1 #4 & #320 P1 #5: Determine whether a Tribal theme/party sound in Tribe Rivals should be routed to
// a given peer mask when falling back to defending village owner.
inline uint8_t tribe_rivals_party_peer_mask(bool rivals_on, uint8_t firepit_owner, uint8_t connected_guest_mask)
{
    if (!rivals_on)
        return connected_guest_mask;
    if (firepit_owner >= 1u && firepit_owner < 8u)
        return (uint8_t)(connected_guest_mask & (uint8_t)(1u << firepit_owner));
    return 0u;
}

// ---------------- Tribe Together baby purchase pairing & fallback (BUG-0671 / BUG-0824 / BUG-2160) ----------------
constexpr int32_t kTogetherBabyCost = 10;
constexpr double kBabyPairWindow = 4.0;
constexpr float kBabyNearDist = 6.0f;
constexpr double kBuyKeepWindow = 12.0;
constexpr float kBuyNearDist = 25.0f;
constexpr size_t kBabySlotCount = 8;

inline bool baby_positions_near(const net::Vec3& a, const net::Vec3& b, float limit = kBabyNearDist)
{
    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz < limit * limit;
}

struct TogetherBabyBuy {
    uint8_t from = 0xFF;
    uint32_t incarnation = 0;
    net::Vec3 pos{};
    double t = 0.0;
    void* fx = nullptr;
    bool cancelled = false;
    bool paid = false;
    uint32_t buy_id = 0;
};

struct TogetherBabyAsk {
    uint8_t from = 0xFF;
    uint32_t incarnation = 0;
    net::Vec3 pos{};
    double t = 0.0;
    bool paid = false;
    uint32_t buy_id = 0;
};

struct TogetherBabyMade {
    void* c = nullptr;
    net::Vec3 pos{};
    double t = 0.0;
    uint32_t serial = 0;
    uint8_t buyer = 0xFF;
    uint32_t buyer_incarnation = 0;
};

struct TogetherBuyTake {
    bool matched = false;
    bool cancelled = false;
    bool paid = false;
    uint8_t buyer = 0xFF;
    uint32_t incarnation = 0;
    uint32_t buy_id = 0;
};

// Per-slot occupant incarnation tracking (BUG-2160): mirrors Ctx::join_serial with a monotonic local
// fallback when a caller passes serial == 0 (e.g., PLAYER_STATE or legacy core.player_events=off).
struct BabySlotIncarnation {
    uint32_t current = 0;
    uint32_t next_fallback = 1;

    uint32_t current_or_bind()
    {
        if (current == 0) {
            current = next_fallback++;
            if (current == 0)
                current = next_fallback++;
        }
        return current;
    }

    void on_leave(uint32_t leave_serial)
    {
        if (leave_serial != 0 && next_fallback <= leave_serial)
            next_fallback = leave_serial + 1;
        current = 0;
    }

    uint32_t on_join(uint32_t join_serial)
    {
        if (join_serial != 0) {
            current = join_serial;
            if (next_fallback <= join_serial)
                next_fallback = join_serial + 1;
            return current;
        }
        uint32_t tok = next_fallback++;
        if (tok == 0)
            tok = next_fallback++;
        current = tok;
        return current;
    }

    bool matches(uint32_t inc) const { return inc != 0 && current == inc; }
};

struct SettledBabyReceipt {
    uint8_t buyer = 0xFF;
    uint32_t incarnation = 0;
    uint32_t buy_id = 0;
};

// BUG-2160 / BUG-2166: Tribe Together baby purchase queue bound to buyer slot incarnation (join_serial)
// and per-purchase receipt deduplication. Pending buys, CMD_BABY asks, and unmatched newborn tags cannot
// transfer across slot reuse; departing buyers reconcile any already-paid cancelled request once before
// clearing slot state, and in-flight relayed hut effects are tombstoned so delayed callbacks suppress cleanly.
struct TogetherBabyState {
    static constexpr size_t kMaxSettledReceipts = 64;
    std::array<BabySlotIncarnation, kBabySlotCount> slots{};
    std::vector<TogetherBabyBuy> buys;
    std::vector<TogetherBabyAsk> asks;
    std::vector<TogetherBabyMade> made;
    std::vector<SettledBabyReceipt> settled_receipts;
    int32_t pending_departure_refund = 0;

    void on_world_change()
    {
        buys.clear();
        asks.clear();
        made.clear();
        settled_receipts.clear();
        pending_departure_refund = 0;
    }

    void on_session_end()
    {
        on_world_change();
        for (auto& s : slots)
            s = {};
    }

    uint32_t slot_incarnation(uint8_t id) { return id < kBabySlotCount ? slots[id].current_or_bind() : 0u; }

    bool slot_matches(uint8_t id, uint32_t inc) const
    {
        return id < kBabySlotCount && slots[id].matches(inc);
    }

    // Reconcile paid pending purchases for departing slot `id` once before clearing/tombstoning.
    // `consume_bound_paid(id, old_inc, max_food)` consumes up to `max_food` of unspent payment credit
    // bound to `(id, old_inc)` and returns the food amount consumed (multiple of kTogetherBabyCost);
    // passing `max_food < 0` discards any remaining unspent credits bound to `(id, old_inc)`.
    template <class ConsumePaidFn>
    int32_t on_player_leave(uint8_t id, uint32_t leave_serial, ConsumePaidFn&& consume_bound_paid)
    {
        uint32_t old_inc = (id < kBabySlotCount) ? slots[id].current : 0u;
        if (old_inc == 0 && leave_serial != 0)
            old_inc = leave_serial;

        size_t n_buys = 0, paid_buys = 0;
        for (auto& b : buys) {
            if (!b.cancelled && b.from == id) {
                n_buys++;
                if (b.paid)
                    paid_buys++;
                if (old_inc == 0 && b.incarnation != 0)
                    old_inc = b.incarnation;
                b.cancelled = true;
                b.from = 0xFF;
                b.incarnation = 0;
                b.paid = false;
            }
        }

        size_t n_asks = 0, paid_asks = 0;
        for (auto it = asks.begin(); it != asks.end();) {
            if (it->from == id) {
                n_asks++;
                if (it->paid)
                    paid_asks++;
                if (old_inc == 0 && it->incarnation != 0)
                    old_inc = it->incarnation;
                it = asks.erase(it);
            } else {
                ++it;
            }
        }

        // Unmatched newborns in `made` were already spawned into the tribe: never refund their food,
        // only strip their tag so a replacement occupant in slot `id` cannot claim them.
        made.erase(std::remove_if(made.begin(), made.end(),
                                  [&](const TogetherBabyMade& m) { return m.buyer == id; }),
                   made.end());
        settled_receipts.erase(
            std::remove_if(settled_receipts.begin(), settled_receipts.end(),
                           [&](const SettledBabyReceipt& r) { return r.buyer == id; }),
            settled_receipts.end());

        const size_t cancelled_purchases = std::max(n_buys, n_asks);
        const size_t already_paid = std::min(cancelled_purchases, std::max(paid_buys, paid_asks));
        int32_t refund = (int32_t)already_paid * kTogetherBabyCost;
        if (cancelled_purchases > already_paid) {
            const int32_t remain_need = (int32_t)(cancelled_purchases - already_paid) * kTogetherBabyCost;
            int32_t extra = consume_bound_paid(id, old_inc, remain_need);
            if (extra > 0)
                refund += std::min(extra, remain_need);
        }
        // Discard any leftover payment credits bound to the departing incarnation so slot reuse cannot inherit them.
        (void)consume_bound_paid(id, old_inc, -1);

        if (refund > 0)
            pending_departure_refund += refund;

        if (id < kBabySlotCount)
            slots[id].on_leave(leave_serial);
        return refund;
    }

    template <class ConsumePaidFn>
    void on_player_join(uint8_t id, uint32_t join_serial, ConsumePaidFn&& consume_bound_paid)
    {
        if (id >= kBabySlotCount)
            return;
        const bool replacing =
            (slots[id].current != 0 && slots[id].current != join_serial) || held_for(id) > 0;
        if (replacing)
            (void)on_player_leave(id, 0u, consume_bound_paid);
        (void)slots[id].on_join(join_serial);
    }

    int32_t take_pending_departure_refund()
    {
        int32_t r = pending_departure_refund;
        pending_departure_refund = 0;
        return r;
    }

    size_t held_for(uint8_t id) const
    {
        size_t n = 0;
        for (const auto& b : buys)
            if (!b.cancelled && b.from == id)
                n++;
        for (const auto& a : asks)
            if (a.from == id)
                n++;
        for (const auto& m : made)
            if (m.buyer == id)
                n++;
        return n;
    }

    bool record_buy(uint8_t from, const net::Vec3& pos, void* fx, double now, bool paid = false, uint32_t buy_id = 0)
    {
        buys.erase(std::remove_if(buys.begin(), buys.end(),
                                  [&](const TogetherBabyBuy& b) { return now - b.t > kBuyKeepWindow; }),
                   buys.end());
        for (const auto& b : buys)
            if (b.fx == fx && now - b.t < 1.0)
                return false;
        if (buys.size() >= 16)
            buys.erase(buys.begin());
        const uint32_t inc = slot_incarnation(from);
        buys.push_back({from, inc, pos, now, fx, false, paid, buy_id});
        return true;
    }

    // Bind a 10-food payment onto the oldest unpaid active guest buy when unambiguous (single active guest buyer).
    bool bind_payment_to_single_unpaid_buy(double now)
    {
        buys.erase(std::remove_if(buys.begin(), buys.end(),
                                  [&](const TogetherBabyBuy& b) { return now - b.t > kBuyKeepWindow; }),
                   buys.end());
        int target_idx = -1;
        uint8_t unique_buyer = 0xFF;
        for (size_t i = 0; i < buys.size(); i++) {
            const auto& b = buys[i];
            if (b.cancelled || b.paid || b.from == 0 || b.from == 0xFF || !slot_matches(b.from, b.incarnation))
                continue;
            if (unique_buyer == 0xFF) {
                unique_buyer = b.from;
                target_idx = (int)i;
            } else if (unique_buyer != b.from) {
                return false; // multiple distinct guests have unpaid buys: do not guess
            }
        }
        if (target_idx < 0)
            return false;
        buys[(size_t)target_idx].paid = true;
        return true;
    }

    TogetherBuyTake take_buy(const net::Vec3& pos, double now)
    {
        for (auto it = buys.begin(); it != buys.end(); ++it) {
            if (now - it->t <= kBuyKeepWindow && baby_positions_near(it->pos, pos, kBuyNearDist)) {
                TogetherBuyTake out;
                out.matched = true;
                out.cancelled = it->cancelled || (it->from != 0 && !slot_matches(it->from, it->incarnation));
                out.paid = out.cancelled ? false : it->paid;
                out.buyer = out.cancelled ? 0xFF : it->from;
                out.incarnation = out.cancelled ? 0u : it->incarnation;
                out.buy_id = it->buy_id;
                buys.erase(it);
                return out;
            }
        }
        return {};
    }

    bool pair_made_for_ask(uint8_t from, const net::Vec3& pos, bool baby_pair_fix, TogetherBabyMade& out)
    {
        const uint32_t cur_inc = slot_incarnation(from);
        auto m = std::find_if(made.begin(), made.end(), [&](const TogetherBabyMade& k) {
            if (baby_pair_fix && k.buyer != 0xFF)
                return k.buyer == from && k.buyer_incarnation == cur_inc;
            return k.buyer == 0xFF && baby_positions_near(k.pos, pos);
        });
        if (m == made.end())
            return false;
        out = *m;
        made.erase(m);
        return true;
    }

    bool queue_ask(uint8_t from, const net::Vec3& pos, double now, bool paid = false, uint32_t buy_id = 0)
    {
        if (asks.size() >= 16)
            return false;
        const uint32_t cur_inc = slot_incarnation(from);
        int from_asks = 0;
        for (const auto& a : asks)
            if (a.from == from && a.incarnation == cur_inc)
                from_asks++;
        if (from_asks >= 2)
            return false;
        asks.push_back({from, cur_inc, pos, now, paid, buy_id});
        return true;
    }

    bool erase_ask_for(uint8_t buyer, uint32_t inc, TogetherBabyAsk* out = nullptr)
    {
        auto a = std::find_if(asks.begin(), asks.end(), [&](const TogetherBabyAsk& k) {
            return k.from == buyer && (inc == 0 || k.incarnation == inc);
        });
        if (a == asks.end())
            return false;
        if (out)
            *out = *a;
        asks.erase(a);
        return true;
    }

    void erase_all_asks_for(uint8_t buyer, uint32_t inc)
    {
        asks.erase(std::remove_if(asks.begin(), asks.end(),
                                  [&](const TogetherBabyAsk& k) {
                                      return k.from == buyer && (inc == 0 || k.incarnation == inc);
                                  }),
                   asks.end());
    }

    void record_made(void* c, const net::Vec3& pos, double now, uint32_t serial, uint8_t buyer = 0xFF,
                     uint32_t buyer_inc = 0)
    {
        if (buyer != 0xFF && buyer_inc == 0)
            buyer_inc = slot_incarnation(buyer);
        made.push_back({c, pos, now, serial, buyer, buyer_inc});
    }

    std::vector<TogetherBabyAsk> pop_due_asks(double now)
    {
        made.erase(std::remove_if(made.begin(), made.end(),
                                  [&](const TogetherBabyMade& k) { return now - k.t > kBabyPairWindow; }),
                   made.end());
        std::vector<TogetherBabyAsk> due;
        for (size_t i = 0; i < asks.size();) {
            if (now - asks[i].t < kBabyPairWindow) {
                i++;
                continue;
            }
            due.push_back(asks[i]);
            asks.erase(asks.begin() + i);
        }
        return due;
    }

    // Check whether a non-zero receipt buy_id is already pending or already settled for (buyer, incarnation).
    bool is_receipt_known(uint8_t buyer, uint32_t inc, uint32_t buy_id) const
    {
        if (buy_id == 0 || buyer == 0xFF || inc == 0)
            return false;
        for (const auto& a : asks)
            if (a.from == buyer && a.incarnation == inc && a.buy_id == buy_id)
                return true;
        for (const auto& r : settled_receipts)
            if (r.buyer == buyer && r.incarnation == inc && r.buy_id == buy_id)
                return true;
        return false;
    }

    void record_settled_receipt(uint8_t buyer, uint32_t inc, uint32_t buy_id)
    {
        if (buy_id == 0 || buyer == 0xFF || inc == 0)
            return;
        for (const auto& r : settled_receipts)
            if (r.buyer == buyer && r.incarnation == inc && r.buy_id == buy_id)
                return;
        if (settled_receipts.size() >= kMaxSettledReceipts)
            settled_receipts.erase(settled_receipts.begin());
        settled_receipts.push_back({buyer, inc, buy_id});
    }

    // Bind a 10-food guest payment onto the oldest unpaid active guest purchase (buy or waiting ask) when
    // unambiguous (only one active guest buyer currently has an unpaid pending purchase).
    bool bind_payment_to_single_unpaid_purchase(double now)
    {
        buys.erase(std::remove_if(buys.begin(), buys.end(),
                                  [&](const TogetherBabyBuy& b) { return now - b.t > kBuyKeepWindow; }),
                   buys.end());
        uint8_t unique_buyer = 0xFF;
        int buy_idx = -1;
        int ask_idx = -1;
        for (size_t i = 0; i < buys.size(); i++) {
            const auto& b = buys[i];
            if (b.cancelled || b.paid || b.from == 0 || b.from == 0xFF || !slot_matches(b.from, b.incarnation))
                continue;
            if (unique_buyer == 0xFF) {
                unique_buyer = b.from;
                buy_idx = (int)i;
            } else if (unique_buyer != b.from) {
                return false;
            }
        }
        for (size_t i = 0; i < asks.size(); i++) {
            const auto& a = asks[i];
            if (a.paid || a.from == 0 || a.from == 0xFF || !slot_matches(a.from, a.incarnation))
                continue;
            if (unique_buyer == 0xFF) {
                unique_buyer = a.from;
                ask_idx = (int)i;
            } else if (unique_buyer != a.from) {
                return false;
            } else if (ask_idx < 0) {
                ask_idx = (int)i;
            }
        }
        if (buy_idx >= 0) {
            buys[(size_t)buy_idx].paid = true;
            return true;
        }
        if (ask_idx >= 0) {
            asks[(size_t)ask_idx].paid = true;
            return true;
        }
        return false;
    }
};

// Optional trailing backward-compatible receipt appended to MSG_TRIBE_CMD(CMD_BABY) after pos (BUG-2166).
constexpr uint32_t kBabyReceiptMagic = 0x52424254u; // "TBBR"
constexpr size_t kBabyReceiptBytes = 10;

struct BabyReceipt {
    bool present = false;
    uint32_t buy_id = 0;
    uint16_t paid_food = 0;
};

inline void write_baby_receipt(net::Writer& w, uint32_t buy_id, uint16_t paid_food)
{
    if (buy_id == 0)
        return;
    w.u32(kBabyReceiptMagic);
    w.u32(buy_id);
    w.u16(paid_food);
}

inline bool read_baby_receipt(net::Reader& r, BabyReceipt& out)
{
    out = {};
    if (r.left() < kBabyReceiptBytes)
        return true;
    net::Reader peek = r;
    const uint32_t magic = peek.u32();
    const uint32_t buy_id = peek.u32();
    const uint16_t paid_food = peek.u16();
    if (!peek.ok() || magic != kBabyReceiptMagic)
        return true;
    if (buy_id == 0)
        return false;
    r = peek;
    out.present = true;
    out.buy_id = buy_id;
    out.paid_food = paid_food;
    return true;
}

// Parse cumulative guest food totals ("from_guests=+<gained>/<spent>") from shared::status() for the
// "shared food=" line so Tribe Together separates guest spends from simultaneous guest/host food gains (BUG-2166).
inline bool parse_shared_food_totals(const std::string& status, double& gained, double& spent)
{
    size_t pos = 0;
    while (pos < status.size()) {
        size_t nl = status.find('\n', pos);
        const size_t end = (nl == std::string::npos) ? status.size() : nl;
        if (end - pos >= 12 && status.compare(pos, 12, "shared food=") == 0) {
            const size_t fg = status.find("from_guests=+", pos);
            if (fg == std::string::npos || fg >= end)
                return false;
            const char* p = status.c_str() + fg + 13;
            char* slash = nullptr;
            const double g = std::strtod(p, &slash);
            if (!slash || slash == p || *slash != '/')
                return false;
            char* after = nullptr;
            const double s = std::strtod(slash + 1, &after);
            if (!after || after == slash + 1)
                return false;
            if (!std::isfinite(g) || !std::isfinite(s) || g < -0.5 || s > 0.5)
                return false;
            gained = g < 0.0 ? 0.0 : g;
            spent = s > 0.0 ? 0.0 : s;
            return true;
        }
        if (nl == std::string::npos)
            break;
        pos = nl + 1;
    }
    return false;
}

struct TogetherFoodCredit {
    double t = 0.0;
    int32_t amount = 0;
    uint8_t buyer = 0xFF;     // 0xFF = unattributed guest spend; != 0xFF = bound to (buyer, incarnation)
    uint32_t incarnation = 0;
};

// BUG-2166: Separate guest food spends from simultaneous gains via cumulative shared guest totals, clamp
// against floor spoofing, bind unambiguous baby payments to buyer incarnation, and prevent cross-buyer reuse.
struct TogetherFoodTracker {
    static constexpr double kCreditKeepWindow = 20.0;
    int32_t last_food = -1;
    bool have_shared_totals = false;
    double last_shared_gained = 0.0;
    double last_shared_spent = 0.0;
    std::vector<TogetherFoodCredit> credits;

    void reset()
    {
        last_food = -1;
        have_shared_totals = false;
        last_shared_gained = 0.0;
        last_shared_spent = 0.0;
        credits.clear();
    }

    void sync_after_host_food_change(int32_t new_food) { last_food = new_food; }

    void prune(double now)
    {
        credits.erase(std::remove_if(credits.begin(), credits.end(),
                                     [&](const TogetherFoodCredit& d) {
                                         return d.amount <= 0 || now - d.t > kCreditKeepWindow;
                                     }),
                      credits.end());
    }

    void push_credit(int32_t amount, double now, uint8_t buyer, uint32_t incarnation)
    {
        if (amount <= 0)
            return;
        if (credits.size() >= 32)
            credits.erase(credits.begin());
        credits.push_back({now, amount, buyer, incarnation});
    }

    void note_guest_spend(uint8_t buyer, uint32_t incarnation, int32_t amount, double now)
    {
        if (amount >= 8 && buyer != 0 && buyer != 0xFF && incarnation != 0)
            push_credit(amount, now, buyer, incarnation);
        prune(now);
    }

    int32_t sample_food(int32_t cur_food, bool has_shared, double shared_gained, double shared_spent, double now,
                        TogetherBabyState* babies)
    {
        int32_t added = 0;
        if (has_shared) {
            if (!have_shared_totals) {
                have_shared_totals = true;
                last_shared_gained = shared_gained;
                last_shared_spent = shared_spent;
                last_food = cur_food;
                prune(now);
                return 0;
            }
            if (shared_gained < last_shared_gained - 0.5 || shared_spent > last_shared_spent + 0.5) {
                // External counter reset: re-baseline without creating spurious credits.
                last_shared_gained = shared_gained;
                last_shared_spent = shared_spent;
                last_food = cur_food;
                prune(now);
                return 0;
            }
            const double gained_d = std::max(0.0, shared_gained - last_shared_gained);
            const double spent_d = std::max(0.0, last_shared_spent - shared_spent);
            if (spent_d >= 0.5) {
                const int32_t base_food = last_food >= 0 ? last_food : cur_food;
                const int32_t max_payable = std::max<int32_t>(0, base_food + (int32_t)std::llround(gained_d));
                int32_t credit = std::min((int32_t)std::llround(spent_d), max_payable);
                if (credit >= 8) {
                    added = credit;
                    if (babies) {
                        while (credit >= kTogetherBabyCost && babies->bind_payment_to_single_unpaid_purchase(now))
                            credit -= kTogetherBabyCost;
                    }
                    if (credit > 0)
                        push_credit(credit, now, 0xFF, 0u);
                }
            }
            last_shared_gained = shared_gained;
            last_shared_spent = shared_spent;
            last_food = cur_food;
            prune(now);
            return added;
        }
        // Fallback when shared::status() is unavailable (only before shared totals have been baselined).
        if (!have_shared_totals && last_food >= 0 && cur_food < last_food) {
            int32_t drop = last_food - cur_food;
            if (drop >= 8) {
                added = drop;
                if (babies) {
                    while (drop >= kTogetherBabyCost && babies->bind_payment_to_single_unpaid_purchase(now))
                        drop -= kTogetherBabyCost;
                }
                if (drop > 0)
                    push_credit(drop, now, 0xFF, 0u);
            }
        }
        last_food = cur_food;
        prune(now);
        return added;
    }

    bool consume_for(uint8_t buyer, uint32_t incarnation, int32_t cost, double now, bool allow_unattributed = true)
    {
        if (cost <= 0)
            return true;
        prune(now);
        const bool match_bound = (buyer != 0xFF && incarnation != 0);
        int32_t avail = 0;
        for (const auto& d : credits) {
            if (d.amount <= 0)
                continue;
            if (match_bound && d.buyer == buyer && d.incarnation == incarnation)
                avail += d.amount;
            else if (allow_unattributed && d.buyer == 0xFF)
                avail += d.amount;
        }
        if (avail < cost)
            return false;
        int32_t need = cost;
        // Pass 1: consume credits strictly bound to (buyer, incarnation) first.
        if (match_bound) {
            for (auto it = credits.begin(); it != credits.end() && need > 0;) {
                if (it->buyer == buyer && it->incarnation == incarnation) {
                    int32_t take = std::min(it->amount, need);
                    it->amount -= take;
                    need -= take;
                    it = (it->amount <= 0) ? credits.erase(it) : std::next(it);
                } else {
                    ++it;
                }
            }
        }
        // Pass 2: consume unattributed guest credits (never another buyer's bound credits).
        if (need > 0 && allow_unattributed) {
            for (auto it = credits.begin(); it != credits.end() && need > 0;) {
                if (it->buyer == 0xFF) {
                    int32_t take = std::min(it->amount, need);
                    it->amount -= take;
                    need -= take;
                    it = (it->amount <= 0) ? credits.erase(it) : std::next(it);
                } else {
                    ++it;
                }
            }
        }
        return need == 0;
    }

    bool consume_unattributed_only(int32_t cost, double now) { return consume_for(0xFF, 0u, cost, now, true); }

    // For TogetherBabyState::on_player_leave: when max_food > 0, consume up to max_food from credits bound to
    // (buyer, incarnation) in kTogetherBabyCost multiples; when max_food < 0, discard all remaining bound credits.
    int32_t consume_or_retire_player(uint8_t buyer, uint32_t incarnation, int32_t max_food)
    {
        if (buyer == 0xFF || incarnation == 0)
            return 0;
        if (max_food < 0) {
            credits.erase(std::remove_if(credits.begin(), credits.end(),
                                         [&](const TogetherFoodCredit& d) {
                                             return d.buyer == buyer && d.incarnation == incarnation;
                                         }),
                          credits.end());
            return 0;
        }
        if (max_food < kTogetherBabyCost)
            return 0;
        int32_t avail = 0;
        for (const auto& d : credits)
            if (d.buyer == buyer && d.incarnation == incarnation && d.amount > 0)
                avail += d.amount;
        int32_t take_total = std::min(max_food, (avail / kTogetherBabyCost) * kTogetherBabyCost);
        int32_t need = take_total;
        for (auto it = credits.begin(); it != credits.end() && need > 0;) {
            if (it->buyer == buyer && it->incarnation == incarnation) {
                int32_t take = std::min(it->amount, need);
                it->amount -= take;
                need -= take;
                it = (it->amount <= 0) ? credits.erase(it) : std::next(it);
            } else {
                ++it;
            }
        }
        return take_total - need;
    }
};

// BUG-2242: Synthetic hut destruction from tribe::fell_hut_by (BUG-0777 guest sync and BUG-0879 host
// away-conquest replay) must bypass combat damage scaling (all.party_difficulty in Tribe Together and
// protected-NPC reduction in Tribe Rivals) so a conquered village's hut always falls cleanly to state 2.
inline bool should_bypass_hut_damage_scaling(bool felling_hut)
{
    return felling_hut;
}

} // namespace tribe_logic
