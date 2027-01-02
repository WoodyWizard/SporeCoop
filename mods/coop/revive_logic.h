// Revive a downed player (WP-R1 of 0.7.17, BUG-1472; the rule header and the K_DOWN / K_RESULT / K_LINES flow ported
// from PR #214's creature_rescue_logic.h by IltonBJSilva, on our teamplay.cpp and own_progress). The game glue:
// revive.cpp; the design: docs/03-gameplay.md#gameplay-revive.
//
// * The first line is the pack rescue (teamplay.cpp, BUG-0099: a lethal hit next to a partner leaves 40 % health, once a
//   minute; owner question 4 of docs/plan-0.7.17.md, provisional). When it does not save the creature (on cooldown, no
//   partner within 15 m, creature.pack_rescue off) and a partner plays in the same world, the lethal hit downs it
//   instead: 1 health, held where it fell (stopped, put back, no hit lands), for kWindowS.
// * A standing partner within kReachM of it for kHoldS revives it at kUpHealth of its maximum health. The window runs out,
//   its player gives up (hold G) or the game kills it another way: it dies the game's way (the caption, the respawn at
//   the nest). Everyone down for kWipeAfterS: the party wipe (every window ends at once).
// * The price of a death after a knockout is the downed player's own (never #214's 10 % of the host's DNA):
//   kCostShare of its own DNA, from its own wallet (all.shared_dna own wallet), the shared pool (shared), or as a debt on
//   its evolution bar (own progress: the next gains pay it first; the `progress` record's debt column).
// * The host decides (it holds the NPCs' damage): it watches every knockout (its own, a guest's from K_DOWN), tells the
//   verdict (K_RESULT, with the price) and sends the windows every second (K_LINES: the "DOWN 55 s" tags and arrows).
// * Old peers: a guest only downs itself under a host of creature 1.3 (kMinor); the host ignores K_DOWN of an older
//   peer and sends its lines only to peers that read them. A 0.7.16.1 peer dies as before.
//
// Portable (no game, no Windows): tests/revive_tests.cpp.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "game.h"
#include "net/buffer.h"
#include "net/compat.h"

namespace revive {

constexpr size_t kMaxPlayers = 4;   // net::kMaxPlayers
constexpr double kWindowS = 60.0;   // how long a downed player waits for a partner (PR #214: a minute)
constexpr float kReachM = 6.f;      // a reviving partner's distance
constexpr double kHoldS = 1.5;      // how long the partner stays that close
constexpr float kHoldHealth = 1.f; // forced while downed
constexpr float kUpHealth = 0.55f;  // BUG-2026: revived creature gets up with 55 % of maximum health
constexpr double kProtectS = 4.5;   // BUG-2026: post-revive invulnerability window (attacker is usually still there)
constexpr double kCooldownS = 90.0; // BUG-1632 / GD-07 (BUG-1808): > kWindowS so alternating 2p revive+rescue loops cannot cycle
constexpr float kRescuePartnerMaxM = 60.f; // GD-26 (BUG-1808): require a standing partner within 60 m to enter downed state
constexpr float kPoolPriceCap = 25.f;      // GD-26 (BUG-1808): cap shared-pool death DNA fee to min(10% of pool, 25 DNA)
constexpr double kHostileBlockS = 15.0; // BUG-1685: recent PvP/friendly-fire attacker cannot auto-revive their victim
constexpr double kWipeAfterS = 2.0; // everybody down this long: the party wipe (not one frame between two states)
constexpr double kNoHostS = 10.0;   // a guest whose host never answered ends its own window this long after its end
constexpr double kRequestS = 1.0;   // a downed guest repeats its request this often (the host may have missed it)
constexpr float kAnchorM = 0.4f;    // a held creature further than this from where it fell is put back
constexpr uint32_t kDownPoseAnim = 0xF14FAA46u;  // collapse death animation (played once on KO)
constexpr uint32_t kDownLyingAnim = 0x05807346u; // native lying-corpse pose (EP1 0x00C071BE / 0x00D85DA4)
constexpr double kDownPoseRetryCdS = 0.5;        // minimum cooldown between lying-pose re-assertions
// the price of a death after a knockout: this share of the downed player's own DNA (owner question 4, provisional:
// "10 % of the downed player's own DNA"; the one constant)
constexpr float kCostShare = 0.10f;

// the creature family minor from which a peer reads MSG_RESCUE (WP-0 of 0.7.17: creature 1.3)
constexpr uint16_t kMinor = 3;
inline bool peer_reads(const std::vector<net::FamilyRev>& fams, bool has)
{
    return net::compat::has_minor(fams, has, (uint8_t)net::Family::creature, 1, kMinor);
}

inline bool lethal(float damage, float health)
{
    return std::isfinite(damage) && std::isfinite(health) && damage > 0 && health > 0 && damage >= health;
}

// ---- a lethal hit on the own creature: who catches it (teamplay::on_own_damage). The pack rescue first (owner
// question 4: "keep pack rescue as the first line and revive after it", provisional), then the knockout
enum class Catch : uint8_t { Pass, Pack, Down };
struct HitIn {
    bool lethal = false;
    bool pack = false;       // the pack rescue would save it now (on, ready, a partner within 15 m)
    bool revive = false;     // creature.revive on, in a session, the Creature stage, the own creature
    bool partner_here = false; // a partner plays in the same world (its creature in it, fresh)
    bool host_reads = true;  // a guest: its host reads MSG_RESCUE (creature 1.3); the host itself: true
    bool on_cooldown = false; // BUG-1632: player was recently revived and revive cooldown is still active
};
inline bool on_cooldown(double now, double cd_until, bool fix)
{
    return fix && std::isfinite(now) && std::isfinite(cd_until) && cd_until > 0.0 && now < cd_until;
}
inline double cooldown_left(double now, double cd_until, bool fix)
{
    return on_cooldown(now, cd_until, fix) ? (cd_until - now) : 0.0;
}
// GD-07 (BUG-1808): pause/shift survival cooldowns while downed so lying down 58 s never recharges them.
inline void pause_cooldown_while_down(double& cd_until, double dt, double now)
{
    if (std::isfinite(dt) && dt > 0.0 && std::isfinite(cd_until) && std::isfinite(now) && cd_until > now)
        cd_until += dt;
}
// BUG-2171: host-authoritative revive cooldown deadlines keyed by stable player key.
struct HostCooldowns {
    std::map<std::string, double> deadlines;
    double last_prune_at = -1.0;

    void clear()
    {
        deadlines.clear();
        last_prune_at = -1.0;
    }

    size_t size() const { return deadlines.size(); }
    bool empty() const { return deadlines.empty(); }

    size_t count_active(double now, bool fix = true) const
    {
        size_t n = 0;
        for (const auto& [_, until] : deadlines)
            if (on_cooldown(now, until, fix))
                ++n;
        return n;
    }

    size_t prune(double now)
    {
        if (!std::isfinite(now) || now <= 0.0)
            return 0;
        last_prune_at = now;
        return std::erase_if(deadlines, [now](const auto& kv) {
            return !on_cooldown(now, kv.second, true);
        });
    }

    size_t maybe_prune(double now, double cadence_s = kCooldownS)
    {
        if (deadlines.empty() || !std::isfinite(now) || now <= 0.0)
            return 0;
        if (last_prune_at >= 0.0 && now >= last_prune_at && now - last_prune_at < cadence_s)
            return 0;
        return prune(now);
    }

    void extend(const std::string& key, double until, double now)
    {
        prune(now);
        if (!key.empty() && on_cooldown(now, until, true)) {
            double& dst = deadlines[key];
            dst = std::max(dst, until);
        }
    }

    void set(const std::string& key, double until, double now)
    {
        prune(now);
        if (!key.empty() && on_cooldown(now, until, true))
            deadlines[key] = until;
    }

    double deadline_of(const std::string& key) const
    {
        auto it = deadlines.find(key);
        return it == deadlines.end() ? 0.0 : it->second;
    }

    bool active(const std::string& key, double now, bool fix) const
    {
        return on_cooldown(now, deadline_of(key), fix);
    }

    bool consume_if_active(const std::string& key, double now, bool fix)
    {
        prune(now);
        auto it = deadlines.find(key);
        if (it == deadlines.end() || !on_cooldown(now, it->second, fix))
            return false;
        deadlines.erase(it);
        return true;
    }

    void pause_while_down(const std::string& key, double dt, double now)
    {
        auto it = deadlines.find(key);
        if (it != deadlines.end())
            pause_cooldown_while_down(it->second, dt, now);
    }

    void erase(const std::string& key) { deadlines.erase(key); }
};
inline void pause_last_time_while_down(double& last_at, double cooldown_s, double dt, double now)
{
    if (std::isfinite(dt) && dt > 0.0 && std::isfinite(last_at) && std::isfinite(now) && now - last_at < cooldown_s)
        last_at += dt;
}
// GD-07 (BUG-1808): when a player already on survival CD triggers pack_rescue, extend survival lockout to kCooldownS.
inline void bump_survival_cd_on_pack_rescue(double& revive_cd_until, double now, bool fix)
{
    if (on_cooldown(now, revive_cd_until, fix))
        revive_cd_until = std::max(revive_cd_until, now + kCooldownS);
}
// GD-26 (BUG-1808): downed state requires a standing partner within kRescuePartnerMaxM (60 m).
inline bool partner_in_range(float dist_m, float max_range_m)
{
    return std::isfinite(dist_m) && std::isfinite(max_range_m) && dist_m >= 0.f && dist_m <= max_range_m;
}
inline bool partner_in_rescue_range(float dist_m)
{
    return partner_in_range(dist_m, kRescuePartnerMaxM);
}
// BUG-2026 / BUG-2258 (W2-43, W2-08): Real rescue readiness for F9 HUD status.
// max_range_m defaults to kRescuePartnerMaxM (60 m) for KO revive callers; teamplay::status() passes
// teamplay::kRescueDist (15 m) so Pack Rescue readiness matches pack_rescue()'s actual 15 m range.
enum class RescueReadiness : uint8_t {
    Off = 0,
    Cooldown = 1,
    Ready = 2,
    PartnerInEditor = 3,
    PartnerTooFar = 4,
    NoPartner = 5,
};
inline RescueReadiness rescue_readiness(bool rescue_on, int cooldown_s, bool has_partner, float nearest_dist_m,
                                        bool partner_in_editor, float max_range_m = kRescuePartnerMaxM)
{
    if (!rescue_on)
        return RescueReadiness::Off;
    if (cooldown_s > 0)
        return RescueReadiness::Cooldown;
    if (has_partner && partner_in_range(nearest_dist_m, max_range_m))
        return RescueReadiness::Ready;
    if (partner_in_editor)
        return RescueReadiness::PartnerInEditor;
    if (!has_partner)
        return RescueReadiness::NoPartner;
    return RescueReadiness::PartnerTooFar;
}
inline const char* rescue_readiness_label(RescueReadiness r)
{
    switch (r) {
    case RescueReadiness::Off:
        return "off";
    case RescueReadiness::Ready:
        return "ready";
    case RescueReadiness::PartnerInEditor:
        return "partner in editor";
    case RescueReadiness::PartnerTooFar:
        return "partner too far";
    case RescueReadiness::NoPartner:
        return "no partner";
    case RescueReadiness::Cooldown:
    default:
        return "";
    }
}
// BUG-2258 (W2-06): play collapse animation 0xF14FAA46 once on KO (-1, true); never replay on a 2.5 s loop.
// If current animation is knocked out of {0xF14FAA46, 0x05807346}, re-assert lying-corpse pose 0x05807346 (-1, true).
inline bool is_down_pose_anim(uint32_t anim)
{
    return anim == kDownPoseAnim || anim == kDownLyingAnim;
}
struct DownPoseAction {
    uint32_t anim = 0; // 0 = no animation call this tick
    int block = -1;
    bool disable_blend = true;
    bool start_hold = false;
};
inline DownPoseAction next_down_pose(bool fix_once, double& pose_at, double now, bool have_cur, uint32_t cur_anim)
{
    if (!std::isfinite(now))
        return {};
    if (pose_at < 0.0) {
        pose_at = now;
        if (fix_once)
            return {kDownPoseAnim, -1, true, true};
        return {kDownPoseAnim, 0, false, true};
    }
    if (!fix_once) {
        if (now - pose_at >= 2.5) {
            pose_at = now;
            return {kDownPoseAnim, 0, false, false};
        }
        return {};
    }
    if (!have_cur || cur_anim == 0 || is_down_pose_anim(cur_anim))
        return {};
    if (now - pose_at < kDownPoseRetryCdS)
        return {};
    pose_at = now;
    return {kDownLyingAnim, -1, true, false};
}
// BUG-2258 (W2-09): Host already increments g_revives in host_tick() when Step::Revived fires;
// Guests increment g_revives in resolve() when K_RESULT(R_REVIVED) succeeds.
inline bool should_count_resolve_revive(bool is_host_role) { return !is_host_role; }
// GD-25 (BUG-1808): pack_heal requires >= delay_s out of combat since last real damage.
inline bool regen_allowed_out_of_combat(double now, double last_hurt_at, double delay_s = 5.0)
{
    return std::isfinite(now) && (!std::isfinite(last_hurt_at) || last_hurt_at < 0.0 || now - last_hurt_at >= delay_s);
}
inline Catch catch_hit(const HitIn& in)
{
    if (!in.lethal)
        return Catch::Pass;
    if (in.pack)
        return Catch::Pack;
    if (in.revive && in.partner_here && in.host_reads && !in.on_cooldown)
        return Catch::Down;
    return Catch::Pass;
}

// BUG-1685: exclude War rivals and recent PvP/friendly-fire attackers from proximity auto-revive.
inline bool helper_allowed(uint8_t helper, uint8_t victim, bool war, double now, double last_ff_hit_at)
{
    if (helper == victim || war)
        return false;
    if (std::isfinite(now) && std::isfinite(last_ff_hit_at) && last_ff_hit_at > 0.0 && now >= last_ff_hit_at &&
        now - last_ff_hit_at < kHostileBlockS)
        return false;
    return true;
}

// The avatar still belongs to this knockout, both during the hold and when a verdict arrives.
inline void* knockout_target(const game::LiveRef& held, void* avatar)
{
    return held.p == avatar ? game::live(held) : nullptr;
}

// ---- one knockout, as the host watches it
// The transport removes the peer before firing the leave callback. Capture the identity while it is live.
struct GuestAccount {
    std::string key;
    uint32_t world = 0;
    bool own_wallet = false;
};

enum PriceKind : uint8_t {
    kPriceNone = 0,
    kPricePool = 1,   // the shared pool (the host's total: everybody's DNA)
    kPriceWallet = 2, // the downed player's own wallet (the host's own DNA, or a guest's book on the host)
    kPriceDebt = 3,   // own progress: a debt on its bar, paid from its next gains
};
struct Price {
    PriceKind kind = kPriceNone;
    float amount = 0;
};
enum Result : uint8_t { R_REVIVED = 1, R_EXPIRED = 2 };
struct Verdict {
    uint32_t id = 0;
    uint8_t result = 0;
    Price price;
};

struct Watch {
    uint32_t id = 0;        // the downed game's knockout number (it counts up)
    bool active = false;
    double begin = 0;       // the window's start (host time)
    double near_since = -1; // a standing partner is within reach since then (-1: none)
    bool gave_up = false;   // its player gave up (hold G, coop.revive giveup) or its game killed it another way
    GuestAccount guest{};
    bool interrupted = false;
    double retry_at = -1; // K_RESULT can lag behind a stream of held-HP updates.
    Price charged{};
    double state_received_at = -1; // Host time of the latest accepted PlayerState.
    double verdict_at = -1;
    bool wiped = false; // P1-10: explicit forced expiration from party_wipe() for any window length

    // A state gap hides the line, but the guest is still down until a verdict or cancellation.
    bool pending() const { return active || interrupted; }

    bool blocks_helper() const { return pending() || retry_at >= 0; }
    void death_confirmed() { retry_at = -1; }

    // Only fresh standing health or PF_DEAD can confirm recovery from this knockout.
    // Resend its original verdict at the guest request cadence, without charging twice.
    Verdict observe_peer(double now, bool dead, float standing_hp)
    {
        if (dead || (state_received_at > verdict_at && standing_hp > kHoldHealth + 1.f))
            death_confirmed();
        if (retry_at < 0 || now < retry_at || !(standing_hp > 0))
            return {};
        retry_at = now + kRequestS;
        return {id, R_EXPIRED, charged};
    }

    void give_up()
    {
        // A manual give-up can arrive while the guest is still down at 1 HP.
        if (pending())
            gave_up = true;
    }

    void party_wipe(double now, double window = kWindowS)
    {
        if (pending()) {
            wiped = true;
            begin = now - std::max(kWindowS, window);
        }
    }

    void finish(bool lethal, double now, bool dead = false, Price price = {})
    {
        active = interrupted = wiped = false;
        // now can be frame start, before this frame's receive phase. Exclude its cached state too.
        verdict_at = std::max(now, state_received_at);
        retry_at = lethal && !dead ? now + kRequestS : -1;
        charged = price;
    }

    // BUG-1924: a stale or missing position ends proximity credit only. A retry of this knockout
    // may resume the original timer until the guest's own fallback deadline.
    void lose_state()
    {
        active = false;
        interrupted = true;
        near_since = -1;
    }

    bool awaiting_retry(double now, double window = kWindowS) const
    {
        return interrupted && !wiped && now >= begin && now - begin < std::max(kWindowS, window) + kNoHostS;
    }

    bool resume(uint32_t retry, const std::string& key, uint32_t world, double now, bool has_peer = true,
                double window = kWindowS)
    {
        if (!has_peer || !awaiting_retry(now, window) || retry != id || guest.key != key || guest.world != world)
            return false;
        interrupted = false;
        active = true;
        return true;
    }

    void cancel()
    {
        death_confirmed();
        active = interrupted = gave_up = wiped = false;
        near_since = -1;
    }
};

// Non-HP damageType values in SPCombatant.cpp:839-864 do not subtract HP.
inline bool is_hp_damage_type(int type)
{
    switch (type) {
    case 3:
    case 4:
    case 10:
    case 11:
    case 12:
    case 14:
    case 15:
    case 16:
        return false;
    default:
        return true;
    }
}

// Pass 3 (CC-03): EP1 cCreatureCamera::Update (0x00D2600D) sets +0xB58 & 0x800 on ordinary camera proximity fade;
// never treat bare (flags_b58 & 0x800) as Sea Monster death. For adults, SetupHatchAtNest drops age to 0; for baby
// avatars, require +0xB58 & 0x800 AND a genuine hatching egg (mToHatch == avatar) / hatchling scale < 0.25f.
inline bool sea_monster_respawned(uint32_t flags_b58, bool was_baby, int32_t age_b34,
                                  bool has_hatching_egg = false, float scale = 1.0f)
{
    if (!was_baby)
        return age_b34 == 0;
    return ((flags_b58 & 0x800u) != 0) && (has_hatching_egg || (std::isfinite(scale) && scale > 0.f && scale < 0.25f));
}

// Pass 3 (CC-35): detect non-downed Sea Monster hatchling respawn (age drops to 0 on an adult in the same world).
inline bool non_downed_sea_monster_respawn(bool same_world, bool was_baby, int32_t age_b34)
{
    return same_world && !was_baby && age_b34 == 0;
}

inline bool interrupted_expired(const Watch& w, double now, double window)
{
    return w.interrupted && (w.gave_up || w.wiped || (now >= w.begin && now - w.begin >= window));
}
// a new knockout of that player starts (a repeated or older request does not; a strictly newer id replaces an orphaned active watch)
inline bool begin_ok(const Watch& w, uint32_t id) { return id && (!w.id || int32_t(id - w.id) > 0); }
enum class Step : uint8_t { Waiting, Revived, Expired };
inline Step step(Watch& w, bool helper_nearby, double now, double window)
{
    if (!w.active)
        return Step::Waiting;
    if (w.wiped)
        return Step::Expired;
    if (!helper_nearby)
        w.near_since = -1;
    else if (w.near_since < 0)
        w.near_since = now;
    const bool saved = !w.gave_up && helper_nearby && w.near_since + kHoldS <= std::min(now, w.begin + window);
    if (saved)
        return Step::Revived;
    if (w.gave_up || now - w.begin >= window)
        return Step::Expired;
    return Step::Waiting;
}
inline float revive_progress(const Watch& w, double now)
{
    if (!w.active || w.near_since < 0)
        return 0.f;
    return (float)std::clamp((now - w.near_since) / kHoldS, 0.0, 1.0);
}
inline double seconds_left(const Watch& w, double now, double window)
{
    return (w.active && !w.wiped) ? std::max(0.0, w.begin + window - now) : 0.0;
}

// BUG-1708 (CRE-01): Host in Creature Editor (kEditor/kEdit) matches Creature-stage guests in the same world.
inline bool peer_matches_revive_world(bool same_place, bool is_host, bool host_in_editor, bool peer_in_creature,
                                      uint32_t peer_world, uint32_t host_world)
{
    if (same_place)
        return true;
    return is_host && host_in_editor && peer_in_creature && host_world != 0 && peer_world == host_world;
}

inline bool local_helper(bool active, bool down, bool alive)
{
    return !active && !down && alive;
}

// BUG-1708 (CRE-13): Host in Creature Editor or brief nest-respawn grace counts as standing for wipe_due()
// so a downed Guest is not falsely party-wiped after 2 s while Host is alive in Editor or respawning.
constexpr double kHostRespawnGraceS = 15.0;
inline bool host_counts_standing(bool host_standing, bool host_in_editor, bool host_respawn_grace)
{
    return host_standing || host_in_editor || host_respawn_grace;
}

// ---- the party wipe: since = when nobody stood any more (-1: someone stands or nobody is down); true once: end every
// window now
inline bool wipe_due(double& since, bool any_down, bool anyone_standing, double now)
{
    if (!any_down || anyone_standing) {
        since = -1;
        return false;
    }
    if (since < 0) {
        since = now;
        return false;
    }
    if (now - since <= kWipeAfterS)
        return false;
    since = -1;
    return true;
}

// ---- the price (host): of the downed player's own DNA, rounded up, never more than it has
inline float dna_cost(float dna)
{
    return std::isfinite(dna) && dna >= 1 ? std::min(std::floor(dna), std::ceil(dna * kCostShare)) : 0.f;
}
struct PriceIn {
    bool own_price = true; // creature.revive_debt (off: #214's rule, kCostShare of the host's total for every death)
    int dna_mode = 0;      // own_progress::Mode as played: 0 own wallet, 1 shared, 2 own progress
    bool own_wallet = false; // the player has its own wallet now (the host itself in own wallet; a guest of creature 1.2+)
    float player_dna = 0;  // the downed player's own DNA (its wallet, its own progress DNA)
    float pool_dna = 0;    // the host's DNA (the shared pool in shared mode)
};
inline Price price_for(const PriceIn& in)
{
    Price p;
    if (!in.own_price) {
        p.kind = kPricePool;
        p.amount = dna_cost(in.pool_dna);
    } else if (in.dna_mode == 2) {
        p.kind = kPriceDebt;
        p.amount = dna_cost(in.player_dna);
    } else if (in.dna_mode == 0 && in.own_wallet) {
        p.kind = kPriceWallet;
        p.amount = dna_cost(in.player_dna);
    } else {
        p.kind = kPricePool;
        // GD-26 (BUG-1808): cap shared-pool fee to min(10% of pool, 25 DNA) so one player cannot drain a shared pool.
        p.amount = std::min(dna_cost(in.pool_dna), kPoolPriceCap);
    }
    if (p.amount <= 0)
        p.kind = kPriceNone;
    return p;
}

// BUG-1921 / BUG-1922: after a disconnect, private fees must use the existing record of the
// original player. A missing private record must never turn into a charge against the shared pool.
template <typename Wallet, typename Debt, typename Pool>
inline Price departure_price(const GuestAccount& guest, uint32_t world, int mode, bool own_price, Wallet wallet,
                             Debt debt, Pool pool)
{
    if (world != guest.world)
        return {};
    if (!own_price || (mode != 2 && !(mode == 0 && guest.own_wallet)))
        return pool();
    if (!world || guest.key.rfind("s:", 0) != 0)
        return {};
    const float amount = mode == 2 ? debt(guest.key, world) : wallet(guest.key, world);
    return amount > 0 ? Price{mode == 2 ? kPriceDebt : kPriceWallet, amount} : Price{};
}

// ---- the debt (own progress): a gain pays it first; returns what is left of the gain for the game (DNA and bar)
constexpr float kMaxDebt = 1.0e7f;
inline float pay_from_gain(float& debt, float gain)
{
    if (!(gain > 0) || !(debt > 0) || !std::isfinite(debt))
        return gain;
    const float pay = std::min(debt, gain);
    debt -= pay;
    if (debt < 0.01f)
        debt = 0;
    return gain - pay;
}
inline bool sane_debt(float d) { return std::isfinite(d) && d >= 0 && d <= kMaxDebt; }

// ---- MSG_RESCUE (77, family creature 1.3): u8 kind, u32 world (the sender's modes::current_world), then
//   K_DOWN    guest -> host: u32 knockout  (its own creature is down; repeated every second while it waits)
//   K_GIVE_UP guest -> host: u32 knockout  (its player gave up, or its game killed it another way)
//   K_CANCEL  guest -> host: u32 knockout  (its avatar changed / left without death: clear active watch with no price)
//   K_RESULT  host -> guest: u32 knockout, u8 result (1 revived, 2 expired), u8 price kind, f32 price
//   K_LINES   host -> guests: u8 n, n x {u8 player, u16 tenths left, u8 revive %}: every second while a window is
//             open and once with n = 0 when the last one closed (the "DOWN" tags over the downed creatures)
//   K_CLEAR_CD guest -> host: u32 1         (CC-35: non-downed Sea Monster hatchling respawn cleared local revive CD)
// A peer before creature 1.3 drops the type (unknown), and is sent none.
enum Kind : uint8_t { K_DOWN = 0, K_GIVE_UP = 1, K_RESULT = 2, K_LINES = 3, K_CANCEL = 4, K_CLEAR_CD = 5 };
constexpr uint16_t kMaxTenths = 600; // a minute

inline void write_verdict(net::Writer& w, const Verdict& v)
{
    w.u32(v.id);
    w.u8(v.result);
    w.u8(v.price.kind);
    w.f32(v.price.amount);
}
// after the kind and world; false: malformed
inline bool read_verdict(net::Reader& r, Verdict& out)
{
    Verdict v;
    v.id = r.u32();
    v.result = r.u8();
    const uint8_t k = r.u8();
    v.price.amount = r.f32();
    if (!r.ok() || !v.id || (v.result != R_REVIVED && v.result != R_EXPIRED) || k > kPriceDebt ||
        !std::isfinite(v.price.amount) || v.price.amount < 0 || v.price.amount > kMaxDebt)
        return false;
    v.price.kind = (PriceKind)k;
    out = v;
    return true;
}

struct Line {
    uint8_t player = 0;
    uint16_t tenths = 0;
    uint8_t revive = 0;
    bool operator==(const Line&) const = default;
};
inline uint16_t tenths_left(double seconds)
{
    const double t = std::ceil(seconds * 10);
    return (uint16_t)std::clamp(t, 0.0, (double)kMaxTenths);
}
inline void write_lines(net::Writer& w, const std::vector<Line>& lines)
{
    const size_t n = std::min(lines.size(), kMaxPlayers);
    w.u8((uint8_t)n);
    for (size_t i = 0; i < n; ++i) {
        w.u8(lines[i].player);
        w.u16(lines[i].tenths);
        w.u8(lines[i].revive);
    }
}
// false: malformed (the guest keeps what it had)
inline bool read_lines(net::Reader& r, std::vector<Line>& out)
{
    out.clear();
    const uint8_t n = r.u8();
    if (!r.ok() || n > kMaxPlayers)
        return false;
    for (uint8_t i = 0; i < n; ++i) {
        Line l;
        l.player = r.u8();
        l.tenths = r.u16();
        l.revive = r.u8();
        if (!r.ok() || l.player >= kMaxPlayers || l.tenths > kMaxTenths || l.revive > 100)
            return false;
        out.push_back(l);
    }
    return r.left() == 0;
}

} // namespace revive
