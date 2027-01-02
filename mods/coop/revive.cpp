// Revive a downed player in the Creature stage (revive.h; WP-R1 of 0.7.17, BUG-1472). Ported from PR #214's
// creature_rescue.cpp by IltonBJSilva (its knockout, revive, party wipe, the pausing caption's kill_retries), on our
// pack rescue (teamplay.cpp stays the first line), with the price charged to the downed player (revive_logic.h
// price_for) and the old-peer guards of creature 1.3. docs/03-gameplay.md#gameplay-revive,
// docs/re/creature.md#creature-revive.
#include "revive.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>

#include "cocoon.h"
#include "creature_rivals.h"
#include "dna_own.h"
#include "fixes.h"
#include "game.h"
#include "give_up.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/interp.h"
#include "own_progress.h"
#include "revive_logic.h"
#include "rivals.h"
#include "settings.h"
#include "modsdk_hooks.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "sporekit_game.hpp"
#include "store.h"
#include "teamplay.h"
#include "world.h"

namespace coop_core {
char host_out_of_stage();
}

namespace revive {

// the 1 hp hold: a downed creature takes no hit, stays at 1 health and where it fell (off: only the downing hit is
// dropped; the next one kills it: the twin creature_revive_hold_off)
static bool g_hold_fix = true;
COOP_FIX("creature.revive_hold", "BUG-1472", g_hold_fix,
         "creature, creature.revive: a downed creature is held at 1 health where it fell and takes no hit until it is revived or its window ends");
// the price of a death after a knockout is the downed player's own (its wallet, the shared pool, its progress debt);
// off: PR #214's rule, 10 % of the host's DNA for every death
static bool g_own_price_fix = true;
COOP_FIX("creature.revive_debt", "BUG-1472", g_own_price_fix,
         "creature, creature.revive: a downed player who is not revived pays its own price (10 % of its own DNA, or a debt on its bar under own progress), not the host");
static bool g_cooldown_fix = true;
COOP_FIX("creature.revive_cooldown", "BUG-1632", g_cooldown_fix,
         "creature, creature.revive: after being revived, a per-player cooldown prevents infinite chain-reviving");
// BUG-2258 (W2-06): play collapse animation 0xF14FAA46 once on KO (-1, true) instead of replaying every 2.5 s;
// only re-assert native lying-corpse pose 0x05807346 (-1, true) if knocked out of {0xF14FAA46, 0x05807346}.
static bool g_down_pose_once_fix = true;
COOP_FIX("revive.down_pose_once", "BUG-2258", g_down_pose_once_fix,
         "creature, creature.revive: play collapse animation once on KO and hold lying pose instead of replaying every 2.5 s");

static const SkHost* H;
static SkMod* M;
static Ctx C;

// ---- this game's own creature
static game::LiveRef g_body;    // the own creature that is down
static uint32_t g_serial;       // the knockout numbers of this game (counting up)
static uint32_t g_local_id;     // the knockout of g_body (kept after a death until the host's verdict)
static net::Vec3 g_anchor;      // where it fell
static net::Quat g_facing;
static double g_local_start, g_last_request, g_protect_until, g_revive_cd_until, g_cd_note_at, g_unavail_note_at,
    g_test_give_up, g_give_up_sent;
static double g_local_window_s = kWindowS;
// BUG-2026 / BUG-2258: timestamp of initial KO collapse or last lying-pose re-assertion (revive_logic.h).
static double g_down_pose_at = -1.0;
// GD-07 (BUG-1808): cooldown persistence across disconnect/rejoin, down-time CD pause, and deferred Editor death fees.
static double g_prev_tick_at = -1.0;
static double g_seen_rescue_at = -1000.0;
static uint32_t g_revive_cd_world = 0;
static bool g_was_host = false;
static HostCooldowns g_host_cd_until;
static float g_host_last_creature_dna = 0.f;
static uint32_t g_host_last_dna_world = 0;
static float g_deferred_pool_charge = 0.f;
static uint32_t g_deferred_world = 0;
// PR #214's kill_retries: a verdict "not revived" while the game takes no damage (a caption that pauses the game, the
// brain upgrade's: the lethal hit did nothing on its lane D, 2026-11-20): held still, the hit again every second
static game::LiveRef g_kill_body;
static bool g_kill_was_baby;
static double g_kill_next, g_kill_until;
// ---- host
static std::array<Watch, kMaxPlayers> g_watch;
static std::array<double, kMaxPlayers> g_watch_window{};
static std::array<net::Vec3, kMaxPlayers> g_watch_pos{};
static double watch_window(uint8_t p)
{
    return (p < kMaxPlayers && g_watch_window[p] >= 1.0) ? g_watch_window[p] : kWindowS;
}
static std::array<std::array<double, kMaxPlayers>, kMaxPlayers> g_pvp_hit_at{}; // BUG-1685: [attacker][victim]
static double g_wipe_since = -1, g_lines_next;
static double g_host_no_avatar_since = -1; // BUG-1708 (CRE-13): brief nest-respawn grace when Host has no avatar
static bool g_lines_open;
// ---- guest: the host's lines
struct Remote {
    Line l;
    double until = 0;
};
static std::vector<Remote> g_remote;
// ---- tests (coop.revive)
static uint32_t g_downs, g_revives, g_expired, g_gave_up, g_died_other, g_wipes, g_blows_held, g_requests, g_lines_sent,
    g_lines_rx, g_lines_bad, g_results_rx, g_self_ended, g_kill_retries, g_old_refused, g_cd_skips;
static Verdict g_last_verdict; // the last verdict on this game's own knockout
static Price g_last_charge;    // host: the last price charged (anybody's)
static std::string g_last = "-";

static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client; }
static bool in_creature() { return game::mode_id() == modes::kCreature; }
static bool in_editor()
{
    const uint32_t m = game::mode_id();
    return m == modes::kEditor || m == modes::kEdit;
}
static uint8_t me() { return C.sess ? C.sess->my_id() : 0; }

bool on() { return settings::on(settings::kRevive) && !creature_rivals::active(); }

static void note(const std::string& text, bool everybody)
{
    g_last = text;
    H->log(M, SK_INFO, "revive: %s", text.c_str());
    if (everybody && C.notice)
        C.notice(text);
    else if (!everybody && C.feed)
        C.feed(text);
}

void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
}

// the host's mod reads MSG_RESCUE (creature 1.3): a guest goes down only then (an older host would never answer)
static bool host_reads()
{
    bool has = false;
    std::vector<net::FamilyRev> f;
    return C.sess && C.sess->host_families(has, f) && peer_reads(f, has);
}
static bool peer_reads_id(uint8_t id)
{
    bool has = false;
    std::vector<net::FamilyRev> f;
    return C.sess && C.sess->peer_families(id, has, f) && peer_reads(f, has);
}

static void send(uint8_t to, Kind kind, uint32_t id)
{
    net::Writer w;
    w.u8(kind);
    w.u32(modes::current_world());
    w.u32(id);
    C.sess->send_reliable_to(to, net::MSG_RESCUE, w);
}

static Price charge(uint8_t v);

static std::string player_cd_key(uint8_t id)
{
    std::string k = store::key_of(id);
    if (!k.empty())
        return k;
    if (C.sess) {
        std::string nm = C.sess->name_of(id);
        if (!nm.empty())
            return "name:" + nm;
    }
    return "id:" + std::to_string(id);
}

static void sync_pack_rescue_bump(double now)
{
    const double rt = teamplay::last_rescue_time();
    if (rt > g_seen_rescue_at) {
        g_seen_rescue_at = rt;
        bump_survival_cd_on_pack_rescue(g_revive_cd_until, now, g_cooldown_fix);
    }
}

static void clear_down_pose(bool refresh_idle)
{
    void* body = game::live(g_body);
    g_down_pose_at = -1.0;
    if (!body)
        return;
    game::hold_pose(body, false);
    if (refresh_idle && !game::is_dead(body) && !world::cinematic_playing())
        game::idle_refresh(body, true);
}

static void set_down_pose(void* body, double now)
{
    if (!knockout_target(g_body, body) || game::is_dead(body) || world::cinematic_playing())
        return;
    uint32_t cur_anim = 0;
    const bool have_cur =
        g_down_pose_at >= 0.0 && g_down_pose_once_fix && game::drawn_state(body, nullptr, &cur_anim);
    const DownPoseAction act = next_down_pose(g_down_pose_once_fix, g_down_pose_at, now, have_cur, cur_anim);
    if (act.start_hold)
        game::hold_pose(body, true);
    if (act.anim != 0)
        game::play_animation(body, act.anim, act.block, act.disable_blend);
}

static bool g_down_was_baby = false;
static bool g_local_was_dead = false;
static bool g_local_was_baby = false;       // Pass 3 (CC-35): track non-downed Sea Monster hatchling respawn
static uint32_t g_local_baby_world = 0;
static std::array<bool, kMaxPlayers> g_peer_was_dead{};

// Pass 3 (CC-04): defer Present()-originated lethal apply_damage and dna_set_raw mutations onto run_outside_frame.
static uint32_t g_defer_gen = 1;
static uint32_t g_pending_kill_epoch = 0;
static uint32_t g_pending_kill_gen = 0;
static bool g_kill_task_queued = false;
static float g_pending_dna_deduct = 0.f;
static uint32_t g_pending_dna_world = 0;
static uint32_t g_pending_dna_epoch = 0;
static uint32_t g_pending_dna_gen = 0;
static bool g_dna_deduct_queued = false;

static bool alive(void* c);

static bool has_avatar_hatching_egg(void* av)
{
    if (!av)
        return false;
    struct Q {
        void* av;
        bool found;
    } q{av, false};
    game::for_each_live_object(
        [](void* o, uint32_t noun, void* u) {
            auto* q = (Q*)u;
            if (noun != 0x02A034CDu || !skg::readable(o, 0x220))
                return true;
            if (skg::field<void*>(o, 0x218) == q->av) {
                q->found = true;
                return false;
            }
            return true;
        },
        &q);
    return q.found;
}

static bool avatar_sea_monster_respawned(void* body, bool was_baby)
{
    if (!body)
        return false;
    uint32_t fl = skg::readable((const uint8_t*)body + game::kFlagsOff, 4)
                      ? skg::field<uint32_t>(body, game::kFlagsOff)
                      : 0u;
    int32_t age = skg::readable((const uint8_t*)body + 0xB34, 4) ? skg::field<int32_t>(body, 0xB34) : 1;
    if (!was_baby)
        return sea_monster_respawned(fl, false, age);
    if ((fl & 0x800u) == 0)
        return false;
    const bool egg = has_avatar_hatching_egg(body);
    const float sc = game::scale(body);
    return sea_monster_respawned(fl, true, age, egg, sc);
}

static void apply_lethal_kill_task(void*)
{
    g_kill_task_queued = false;
    const uint32_t gen = g_pending_kill_gen;
    const uint32_t ep = g_pending_kill_epoch;
    if (gen != g_defer_gen || !in_creature() || game::leaving_stage())
        return;
    if (ep && game::world_epoch() != ep)
        return;
    void* body = knockout_target(g_kill_body, game::avatar());
    if (!body || !alive(body)) {
        g_kill_body = {};
        g_kill_was_baby = false;
        return;
    }
    // P1-17: use damageType = 2 (kMelee) instead of 0 (kExplosive), which launches corpses skyward with locoMode = 3.
    game::apply_damage(body, 1e6f, 2, nullptr);
    if (!game::alive(g_kill_body) || !alive(body)) {
        g_kill_body = {};
        g_kill_was_baby = false;
    }
}

static void queue_lethal_kill()
{
    g_pending_kill_epoch = game::world_epoch();
    g_pending_kill_gen = g_defer_gen;
    if (H && H->run_outside_frame) {
        if (!g_kill_task_queued) {
            g_kill_task_queued = true;
            H->run_outside_frame(apply_lethal_kill_task, nullptr);
        }
    } else {
        apply_lethal_kill_task(nullptr);
    }
}

static void apply_dna_deduct_task(void*)
{
    g_dna_deduct_queued = false;
    const float amt = g_pending_dna_deduct;
    const uint32_t w = g_pending_dna_world;
    const uint32_t ep = g_pending_dna_epoch;
    const uint32_t gen = g_pending_dna_gen;
    g_pending_dna_deduct = 0.f;
    if (!(amt > 0.f) || gen != g_defer_gen || !is_host() || !in_creature() || !game::avatar() || game::leaving_stage())
        return;
    if (w && modes::current_world() && modes::current_world() != w)
        return;
    if (ep && game::world_epoch() != ep)
        return;
    const float cur = game::dna();
    const float take = std::min(std::max(0.f, cur), amt);
    if (take > 0.f)
        game::dna_set_raw(cur - take);
}

static void queue_dna_deduct(float amt)
{
    if (!std::isfinite(amt) || !(amt > 0.f))
        return;
    const uint32_t w = modes::current_world();
    if (g_pending_dna_deduct > 0.f && g_pending_dna_world && w && g_pending_dna_world != w)
        g_pending_dna_deduct = 0.f;
    g_pending_dna_deduct += amt;
    g_pending_dna_world = w;
    g_pending_dna_epoch = game::world_epoch();
    g_pending_dna_gen = g_defer_gen;
    if (H && H->run_outside_frame) {
        if (!g_dna_deduct_queued) {
            g_dna_deduct_queued = true;
            H->run_outside_frame(apply_dna_deduct_task, nullptr);
        }
    } else {
        apply_dna_deduct_task(nullptr);
    }
}

static void forget(bool clear_cooldowns = true)
{
    clear_down_pose(false);
    ++g_defer_gen;
    g_kill_task_queued = false;
    g_pending_dna_deduct = 0.f;
    g_dna_deduct_queued = false;
    g_body = {};
    g_local_id = 0;
    g_down_was_baby = false;
    g_local_was_dead = false;
    g_local_was_baby = false;
    g_local_baby_world = 0;
    g_peer_was_dead = {};
    g_protect_until = 0;
    g_cd_note_at = 0;
    g_unavail_note_at = 0;
    g_test_give_up = 0;
    g_kill_body = {};
    g_kill_was_baby = false;
    g_watch = {};
    g_watch_window = {};
    g_local_window_s = kWindowS;
    g_pvp_hit_at = {};
    g_wipe_since = -1;
    g_host_no_avatar_since = -1;
    g_lines_open = false;
    g_remote.clear();
    g_prev_tick_at = -1.0;
    if (clear_cooldowns) {
        g_revive_cd_until = 0;
        g_revive_cd_world = 0;
        g_seen_rescue_at = -1000.0;
        g_host_cd_until.clear();
        g_host_last_creature_dna = 0.f;
        g_host_last_dna_world = 0;
        g_deferred_pool_charge = 0.f;
        g_deferred_world = 0;
    }
}
// GD-07 (BUG-1808): preserve local revive cooldown across Guest disconnect/rejoin on the same world;
// Host session end or any world change clears all cooldowns and deferred charges cleanly.
LIFECYCLE_HOOK("revive.session", lifecycle::kSessionEnd, -46,
               [](const lifecycle::Ctx&) {
                   bool was_h = g_was_host;
                   g_was_host = false;
                   forget(was_h);
               },
               false);
LIFECYCLE_HOOK("revive.world", lifecycle::kWorldChange, -46,
               [](const lifecycle::Ctx&) {
                   g_was_host = false;
                   forget(true);
               },
               false);

void note_player_state(uint8_t id, double received_at)
{
    if (id < kMaxPlayers)
        g_watch[id].state_received_at = received_at;
}

// registered below (kPlayerLeave, BUG-1533); with core.player_events off session_glue.cpp's leave callback calls it
void on_player_leave(uint8_t id)
{
    if (id < kMaxPlayers) {
        for (size_t i = 0; i < kMaxPlayers; ++i) {
            g_pvp_hit_at[id][i] = 0;
            g_pvp_hit_at[i][id] = 0;
        }
        // BUG-1708 (CRE-12): unconditionally reset g_watch[id] (including inactive w.id) so a newcomer
        // reusing slot id starting at g_serial=0 is never locked out by the departed player's old w.id.
        const Watch departed = g_watch[id];
        const double departed_win = watch_window(id);
        g_watch[id] = {};
        g_watch_window[id] = 0.0;
        const double now = H ? H->time_seconds() : 0.0;
        // BUG-1924: a timeout can arrive after the last position has already gone stale.
        if (departed.active || departed.awaiting_retry(now, departed_win)) {
            // GD-07 (BUG-1808): disconnecting while downed cannot escape death DNA fee or revive cooldown.
            const std::string& key = departed.guest.key; // BUG-1923: the slot no longer identifies its owner.
            if (now > 0.0)
                g_host_cd_until.extend(key, now + kCooldownS, now);
            if (is_host() && id != me() && on()) {
                const int mode = C.dna_mode ? C.dna_mode() : 0;
                const Price p = departure_price(departed.guest, modes::current_world(), mode, g_own_price_fix,
                                                dna_own::charge_departed_wallet, own_progress::charge_departed_debt,
                                                [id] { return charge(id); });
                g_last_charge = p;
                H->log(M, SK_INFO,
                       "revive: player %u left while down: charged price kind %u (%.0f DNA) and kept cooldown (GD-07)",
                       id, (unsigned)p.kind, p.amount);
            } else {
                H->log(M, SK_INFO, "revive: player %u left while down: kept cooldown (GD-07)", id);
            }
            g_lines_next = 0;
        } else if (now > 0.0) {
            g_host_cd_until.prune(now);
        }
    }
}

static int g_pvp_damage_depth = 0; // BUG-1773 (EARLY-10): > 0 while applying PvP damage to local avatar
CALL_GUARD_DEPTH("revive.pvp_damage", g_pvp_damage_depth);

void note_pvp_damage(uint8_t attacker, uint8_t victim)
{
    if (!H || attacker >= kMaxPlayers || victim >= kMaxPlayers || attacker == victim)
        return;
    g_pvp_hit_at[attacker][victim] = H->time_seconds();
}

bool pvp_damage_now() { return g_pvp_damage_depth > 0; }
void set_pvp_damage_now(bool on) { g_pvp_damage_depth = on ? std::max(1, g_pvp_damage_depth) : 0; }
int& pvp_damage_depth() { return g_pvp_damage_depth; }

static bool can_revive_pair(uint8_t helper, uint8_t victim, double now)
{
    bool war = creature_rivals::active() && rivals::at_war(helper, victim);
    double last_hit = (helper < kMaxPlayers && victim < kMaxPlayers) ? g_pvp_hit_at[helper][victim] : -1.0;
    return helper_allowed(helper, victim, war, now, last_hit);
}

bool is_down(uint8_t player)
{
    if (C.sess && C.sess->connected() && player == me())
        return down();
    if (is_host())
        return player < kMaxPlayers && g_watch[player].blocks_helper();
    return seconds_left_of(player) > 0.f;
}

bool recent_pvp_attacker(uint8_t attacker, uint8_t victim)
{
    if (!H || attacker >= kMaxPlayers || victim >= kMaxPlayers || attacker == victim)
        return false;
    double last_hit = g_pvp_hit_at[attacker][victim];
    if (last_hit <= 0.0)
        return false;
    return !helper_allowed(attacker, victim, false, H->time_seconds(), last_hit);
}

bool partner_can_help_name(const std::string& name)
{
    if (!C.sess || !C.sess->connected() || name.empty())
        return true;
    const uint8_t my = me();
    const double now = H ? H->time_seconds() : 0.0;
    for (const auto& pl : C.sess->players()) {
        if (pl.id == my || pl.name != name)
            continue;
        if (is_down(pl.id) || !can_revive_pair(pl.id, my, now))
            return false;
    }
    return true;
}
// BUG-1533: mod state only (no game call)
LIFECYCLE_HOOK("revive.player", lifecycle::kPlayerLeave, 10, [](const lifecycle::Ctx& c) { on_player_leave(c.player); }, false);

bool down() { return g_body || g_kill_body; }

int local_cooldown_seconds()
{
    if (!H || !on() || down())
        return 0;
    const double now = H->time_seconds();
    double eff_cd = g_revive_cd_until;
    if (is_host())
        eff_cd = std::max(eff_cd, g_host_cd_until.deadline_of(player_cd_key(me())));
    double rem = cooldown_left(now, eff_cd, g_cooldown_fix);
    return rem > 0.0 ? (int)std::ceil(rem) : 0;
}

bool pending()
{
    if (down())
        return true;
    for (const auto& w : g_watch)
        if (w.pending())
            return true;
    const double now = H ? H->time_seconds() : 0;
    for (const auto& x : g_remote)
        if (x.until > now)
            return true;
    return false;
}

static bool standing(const net::PlayerState& p) { return p.health > 0 && !(p.flags & net::PF_DEAD); }
static bool alive(void* c) { return c && game::health(c) > 0 && !game::is_dead(c); }

// ---- the own creature
static void hold(void* body, bool keep_health = true)
{
    if (!g_hold_fix)
        return;
    if (keep_health)
        game::set_health(body, kHoldHealth); // (the pack regen and the nest's heal would lift it)
    game::stop(body);
    // (not during a cinematic: the game places its actors itself, BUG-1173's class)
    if (!world::cinematic_playing() && net::dist(g_anchor, game::position(body)) > kAnchorM)
        game::teleport(body, g_anchor, g_facing);
    if (keep_health && H)
        set_down_pose(body, H->time_seconds());
}

static std::string price_text(const Price& p)
{
    char b[160];
    switch (p.kind) {
    case kPriceWallet:
        snprintf(b, sizeof b, i18n::tr("%.0f DNA of their own"), p.amount);
        break;
    case kPricePool:
        snprintf(b, sizeof b, i18n::tr("%.0f DNA of the shared pool"), p.amount);
        break;
    case kPriceDebt:
        snprintf(b, sizeof b, i18n::tr("a debt of %.0f DNA on their next gains"), p.amount);
        break;
    default:
        snprintf(b, sizeof b, "%s", i18n::tr("nothing (no DNA)"));
    }
    return b;
}

// the verdict on this game's own knockout (the host's, or the guest's own when no host answered)
static void resolve(const Verdict& v)
{
    const game::LiveRef held = g_body;
    clear_down_pose(v.result == R_REVIVED);
    g_body = {};
    g_local_id = 0;
    g_last_verdict = v;
    void* body = knockout_target(held, game::avatar());
    if (!body || !in_creature() || !alive(body))
        return; // (it died another way meanwhile: the game's death is done)
    if (v.result == R_REVIVED) {
        if (modsdk_hooks::has_hooks(SC_HOOK_CREATURE_KO_REVIVE)) {
            ScEvCreatureKoRevive ev{};
            ev.struct_size = static_cast<uint32_t>(sizeof(ev));
            ev.peer_id = static_cast<uint32_t>(me());
            ev.reviver_peer_id = SC_PEER_INVALID;
            ev.state = 2u; // revived
            ev.downed_timer_sec = 0.f;
            ev.is_host = is_host() ? 1u : 0u;
            modsdk_hooks::dispatch(SC_HOOK_CREATURE_KO_REVIVE, &ev);
        }
        const double now = H->time_seconds();
        game::set_health(body, std::max(1.f, game::max_health(body) * kUpHealth));
        if (skg::readable((const uint8_t*)body + game::kHungerOff, 4) && game::hunger(body) < 25.f)
            game::set_hunger(body, 25.f);
        g_protect_until = now + kProtectS;
        if (g_cooldown_fix) {
            g_revive_cd_until = now + kCooldownS;
            g_revive_cd_world = modes::current_world();
        }
        // BUG-2258 (W2-09): Guest increments g_revives on confirmed revive (Host already counted in host_tick).
        if (should_count_resolve_revive(is_host()))
            g_revives++;
        // GD-07 (BUG-1808): cross-trigger shared survival lockout so pack_rescue cannot chain right after revive.
        teamplay::on_revived(now);
        g_seen_rescue_at = teamplay::last_rescue_time();
        if (C.feed)
            C.feed(i18n::tr("You are back on your feet."));
        return;
    }
    if (modsdk_hooks::has_hooks(SC_HOOK_CREATURE_KO_REVIVE)) {
        ScEvCreatureKoRevive ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(me());
        ev.reviver_peer_id = SC_PEER_INVALID;
        ev.state = 3u; // respawned
        ev.downed_timer_sec = 0.f;
        ev.is_host = is_host() ? 1u : 0u;
        modsdk_hooks::dispatch(SC_HOOK_CREATURE_KO_REVIVE, &ev);
    }
    g_revive_cd_until = 0; // actual death clears the cooldown for the fresh respawn
    g_revive_cd_world = 0;
    // Pass 3 (CC-04): arm g_kill_body before deferring lethal apply_damage via run_outside_frame so down()
    // stays latched until apply_lethal_kill_task kills the avatar (no 1-frame race / no Present() mutation).
    g_kill_body = held;
    g_kill_was_baby = skg::readable((uint8_t*)body + 0xB34, 4) && skg::field<int>(body, 0xB34) == 0;
    g_kill_next = H->time_seconds() + 1;
    g_kill_until = H->time_seconds() + 120;
    queue_lethal_kill();
}

static void kill_tick(void* avatar, double now)
{
    if (!g_kill_body)
        return;
    // Stop if the creature actually died, timed out, or respawned into a fresh body / hatchling
    // (never cancel just because passive regen ticked health > 2 HP before the retry fired).
    if (!knockout_target(g_kill_body, avatar) || !alive(avatar) ||
        avatar_sea_monster_respawned(avatar, g_kill_was_baby) || now > g_kill_until) {
        g_kill_body = {};
        g_kill_was_baby = false;
        return;
    }
    hold(avatar, false); // (not its health: 1 every frame undid the game's death of the lethal hit, PR #214 lane D)
    if (world::cinematic_playing() || now < g_kill_next)
        return;
    g_kill_next = now + 1;
    g_kill_retries++;
    queue_lethal_kill();
}

bool guard(void* avatar, float& damage)
{
    if (!g_hold_fix || !avatar || damage <= 0 || !C.sess || !C.sess->connected())
        return false;
    if (knockout_target(g_body, avatar) || knockout_target(g_kill_body, avatar)) { // down: no hit lands
        damage = 0;
        g_blows_held++;
        return true;
    }
    if (H->time_seconds() < g_protect_until && avatar == game::avatar()) { // just revived
        damage = 0;
        g_blows_held++;
        return true;
    }
    return false;
}

bool down_now(void* avatar, float& damage)
{
    if (!on() || !C.sess || !C.sess->connected() || !avatar || damage <= 0 || g_body || g_kill_body)
        return false;
    if (game::cinematic_playing() || world::cinematic_playing() || game::is_dead(avatar))
        return false;
    if (skg::readable((const uint8_t*)avatar + game::kCombatOff + 0x34, 4) &&
        skg::field<int>(avatar, game::kCombatOff + 0x34) == 2)
        return false; // mDamageState == 2: already dead
    HitIn in;
    in.lethal = lethal(damage, game::health(avatar));
    if (!in.lethal || !in_creature() || avatar != game::avatar()) // (the common case: no partner list below)
        return false;
    const double now = H->time_seconds();
    sync_pack_rescue_bump(now);
    const uint32_t cur_world = modes::current_world();
    if (g_revive_cd_world != 0 && cur_world != 0 && g_revive_cd_world != cur_world) {
        g_revive_cd_until = 0;
        g_revive_cd_world = 0;
    }
    in.revive = true;
    in.partner_here = false;
    bool partner_too_far = false;
    bool partner_in_editor = false;
    if (C.peers) {
        const uint8_t my = me();
        const net::Vec3 my_pos = game::position(avatar);
        const bool my_pos_ok = std::isfinite(my_pos.x) && std::isfinite(my_pos.y) && std::isfinite(my_pos.z);
        for (const auto& p : C.peers()) {
            // BUG-1708 (CRE-13) / BUG-1773 (EARLY-11) / GD-26 (BUG-1808): require a standing, non-downed partner
            // within <= 60 m rescue range so a lethal hit far from partners does not stall death for 60 s.
            if (p.id != my && standing(p) && !is_down(p.id) && can_revive_pair(p.id, my, now)) {
                const bool in_ed = cocoon::active(p.id) ||
                                   (is_guest() && p.id == 0 && coop_core::host_out_of_stage() == 'e');
                if (in_ed) {
                    partner_in_editor = true;
                    continue;
                }
                const float d = my_pos_ok ? net::dist(my_pos, p.pos) : 0.f;
                if (partner_in_rescue_range(d)) {
                    in.partner_here = true;
                    break;
                }
                partner_too_far = true;
            }
        }
        if (!in.partner_here && !partner_in_editor && C.sess) {
            for (const auto& pl : C.sess->players()) {
                if (pl.id == my)
                    continue;
                if (cocoon::active(pl.id) || (is_guest() && pl.id == 0 && coop_core::host_out_of_stage() == 'e')) {
                    partner_in_editor = true;
                    break;
                }
            }
        }
    }
    in.host_reads = is_host() || host_reads();
    double eff_cd = g_revive_cd_until;
    if (is_host())
        eff_cd = std::max(eff_cd, g_host_cd_until.deadline_of(player_cd_key(me())));
    in.on_cooldown = on_cooldown(now, eff_cd, g_cooldown_fix);
    if (catch_hit(in) != Catch::Down) {
        if (in.partner_here && !in.host_reads)
            g_old_refused++; // an older host: the game's death, as before
        else if (in.partner_here && in.host_reads && in.on_cooldown) {
            g_cd_skips++;
            int left = std::max(1, (int)std::ceil(cooldown_left(now, eff_cd, g_cooldown_fix)));
            if (C.feed && now - g_cd_note_at > 1.5) {
                g_cd_note_at = now;
                C.feed(i18n::tr("Revive is on cooldown (") + std::to_string(left) + i18n::tr(" s left)"));
            }
            g_revive_cd_until = 0; // actual death clears the cooldown for the fresh respawn
            g_revive_cd_world = 0;
            if (is_host())
                g_host_cd_until.erase(player_cd_key(me()));
        } else if (!in.partner_here && in.revive && in.host_reads && !in.on_cooldown &&
                   (partner_in_editor || partner_too_far) && C.feed && now - g_unavail_note_at > 3.0) {
            // BUG-2026: tell the player why knockout did not trigger instead of silently dying outright.
            g_unavail_note_at = now;
            C.feed(partner_in_editor ? i18n::tr("Rescue unavailable: partner in editor")
                                     : i18n::tr("Rescue unavailable: partner too far"));
        }
        return false;
    }
    double win_s = kWindowS;
    if (modsdk_hooks::has_hooks(SC_HOOK_CREATURE_KO_REVIVE)) {
        ScEvCreatureKoRevive ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(me());
        ev.reviver_peer_id = SC_PEER_INVALID;
        ev.state = 1u; // knocked_out
        ev.downed_timer_sec = static_cast<float>(kWindowS);
        ev.is_host = is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_CREATURE_KO_REVIVE, &ev);
        if (rc == SC_HOOK_BLOCK)
            return false;
        if (rc == SC_HOOK_MODIFIED && std::isfinite(ev.downed_timer_sec))
            win_s = std::clamp(static_cast<double>(ev.downed_timer_sec), 1.0, 300.0);
    }
    g_local_window_s = win_s;
    // Bind once. Re-capturing the pointer at verdict time could target a recycled pool slot.
    g_body = game::live_ref(avatar, 0x18EB45Eu);
    if (!g_body)
        return false;
    if (++g_serial == 0)
        ++g_serial;
    g_local_id = g_serial;
    g_down_was_baby = skg::readable((const uint8_t*)avatar + 0xB34, 4) && skg::field<int32_t>(avatar, 0xB34) == 0;
    g_anchor = game::position(avatar);
    g_facing = game::orientation(avatar);
    g_local_start = now;
    g_last_request = now;
    const float hp = game::health(avatar), hit = damage;
    game::set_health(avatar, kHoldHealth);
    game::stop(avatar);
    set_down_pose(avatar, now); // BUG-2026: collapse/stun animation while knocked out
    damage = 0;
    g_downs++;
    char b[240];
    snprintf(b, sizeof b, i18n::tr("%s is down! Stand next to them within %d s to revive them."),
             C.sess->name_of(me()).c_str(), (int)std::lround(win_s));
    note(b, true);
    if (C.feed)
        C.feed(i18n::tr("You are down: a partner standing next to you revives you. Hold G to give up."));
    H->log(M, SK_INFO, "revive: own creature down (knockout %u, hit %.1f on %.1f health)", g_local_id, hit, hp);
    if (is_host()) {
        g_watch[me()] = {g_local_id, true, now, -1, false};
        g_watch_window[me()] = win_s;
        g_lines_next = 0;
    } else {
        send(0, K_DOWN, g_local_id);
        g_requests++;
    }
    return true;
}

// ---- host
static Price charge(uint8_t v)
{
    PriceIn in;
    in.own_price = g_own_price_fix;
    in.dna_mode = C.dna_mode ? C.dna_mode() : 0;
    const bool editor = in_editor();
    const uint32_t cur_world = modes::current_world();
    // GD-07 (BUG-1808): while Host is in Editor, game::dna() is the editor budget, not world DNA;
    // compute price from the last real Creature world DNA (minus queued deferred fees) and defer deduction.
    const float real_pool = editor
                                ? ((g_host_last_dna_world == cur_world)
                                       ? std::max(0.f, g_host_last_creature_dna - g_deferred_pool_charge)
                                       : 0.f)
                                : game::dna();
    in.pool_dna = real_pool;
    in.own_wallet = C.has_wallet && C.has_wallet(v);
    if (v == me())
        in.player_dna = real_pool;
    else if (in.dna_mode == 2) {
        float d = 0;
        in.player_dna = own_progress::live_dna(v, d) ? d : 0.f;
    } else if (in.own_wallet && C.wallet)
        in.player_dna = C.wallet(v);
    Price p = price_for(in);
    switch (p.kind) {
    case kPricePool:
        if (editor) {
            g_deferred_pool_charge += p.amount;
            g_deferred_world = cur_world;
            H->log(M, SK_INFO,
                   "revive: deferred %.0f DNA shared-pool death charge until host leaves editor (total %.0f, GD-07)",
                   p.amount, g_deferred_pool_charge);
            break;
        }
        queue_dna_deduct(p.amount); // Pass 3 (CC-04): defer dna_set_raw outside Present()
        break;
    case kPriceWallet:
        if (v == me()) {
            if (editor) {
                g_deferred_pool_charge += p.amount;
                g_deferred_world = cur_world;
                H->log(M, SK_INFO,
                       "revive: deferred %.0f DNA host-wallet death charge until host leaves editor (total %.0f, GD-07)",
                       p.amount, g_deferred_pool_charge);
                break;
            }
            queue_dna_deduct(p.amount); // Pass 3 (CC-04): defer dna_set_raw outside Present()
        } else if (C.charge_wallet)
            C.charge_wallet(v, -p.amount);
        break;
    case kPriceDebt:
        own_progress::charge_debt(v, p.amount);
        break;
    default:
        break;
    }
    g_last_charge = p;
    H->log(M, SK_INFO, "revive: the price of player %u's death: kind %u, %.0f DNA (mode %d, own price %d)", v,
           (unsigned)p.kind, p.amount, in.dna_mode, (int)g_own_price_fix);
    return p;
}

static void send_empty_lines()
{
    net::Writer wr;
    wr.u8(K_LINES);
    wr.u32(modes::current_world());
    write_lines(wr, {});
    for (const auto& p : C.sess->players()) // (only to peers that read MSG_RESCUE)
        if (p.id != me() && peer_reads_id(p.id))
            C.sess->send_reliable_to(p.id, net::MSG_RESCUE, wr);
    g_lines_sent++;
    g_lines_open = false;
}

static void send_lines(double now, bool any)
{
    std::vector<Line> lines;
    for (uint8_t p = 0; p < kMaxPlayers; ++p) {
        const Watch& w = g_watch[p];
        if (!w.active)
            continue;
        Line l;
        l.player = p;
        l.tenths = tenths_left(seconds_left(w, now, watch_window(p)));
        l.revive = (uint8_t)std::lround(revive_progress(w, now) * 100);
        lines.push_back(l);
    }
    net::Writer wr;
    wr.u8(K_LINES);
    wr.u32(modes::current_world());
    write_lines(wr, lines);
    for (const auto& p : C.sess->players()) // (only to peers that read MSG_RESCUE)
        if (p.id != me() && peer_reads_id(p.id))
            C.sess->send_reliable_to(p.id, net::MSG_RESCUE, wr);
    g_lines_sent++;
    g_lines_open = any;
}

static void send_verdict(uint8_t v, const Verdict& vd)
{
    net::Writer o;
    o.u8(K_RESULT);
    o.u32(modes::current_world());
    write_verdict(o, vd);
    C.sess->send_reliable_to(v, net::MSG_RESCUE, o);
}

static void host_tick(double now, void* avatar, const std::vector<net::PlayerState>& peers,
                      bool host_in_editor = false, bool host_respawn_grace = false, double dt = 0.0)
{
    // H10-C: when revive is disabled (setting off or Rivals active), close every active watch and clear remote tags
    if (!on()) {
        bool had_any = g_lines_open;
        for (auto& w : g_watch) {
            if (w.blocks_helper()) {
                w.cancel();
                had_any = true;
            }
        }
        g_wipe_since = -1;
        if (had_any)
            send_empty_lines();
        return;
    }
    auto peer = [&](uint8_t id) -> const net::PlayerState* {
        for (const auto& p : peers)
            if (p.id == id)
                return &p;
        return nullptr;
    };
    const uint8_t my = me();
    // Clear persistent host revive cooldown on a non-watched peer PF_DEAD rising edge (fresh respawn).
    for (uint8_t v = 0; v < kMaxPlayers; ++v) {
        if (v == my)
            continue;
        const net::PlayerState* ps = peer(v);
        const bool dead_now = ps && (ps->flags & net::PF_DEAD) != 0;
        if (dead_now && !g_peer_was_dead[v] && !g_watch[v].pending())
            g_host_cd_until.erase(player_cd_key(v));
        const Verdict retry = g_watch[v].observe_peer(now, dead_now, ps && standing(*ps) ? ps->health : 0.f);
        if (retry.id)
            send_verdict(v, retry);
        g_peer_was_dead[v] = dead_now;
    }
    // a watched guest can leave this world or merely miss state updates for two seconds.
    // Hide the tag without a price. Only a matching K_DOWN can resume the original deadline.
    for (uint8_t v = 0; v < kMaxPlayers; ++v)
        if (v != my && g_watch[v].active && !peer(v)) {
            g_watch[v].lose_state();
            g_lines_next = 0;
            H->log(M, SK_INFO, "revive: player %u has no fresh state in this world", v);
        }
    const bool host_standing = avatar && local_helper(g_watch[my].active, down(), alive(avatar));
    bool any = false, standing_any = host_counts_standing(host_standing, host_in_editor, host_respawn_grace);
    for (const auto& w : g_watch)
        any |= w.active;
    // Use the same standing peers throughout this tick. A verdict for an earlier slot
    // cannot turn its pre-verdict position into a helper for another player.
    std::array<bool, kMaxPlayers> helpers{};
    for (const auto& p : peers)
        if (p.id < kMaxPlayers && p.id != my && standing(p) && !g_watch[p.id].blocks_helper()) {
            helpers[p.id] = true;
            standing_any = true;
        }
    if (wipe_due(g_wipe_since, any, standing_any, now)) {
        for (uint8_t v = 0; v < kMaxPlayers; ++v)
            g_watch[v].party_wipe(now, watch_window(v));
        g_wipes++;
        note(i18n::tr("The whole party is down: everyone dies and respawns at the nest."), true);
    }
    for (uint8_t v = 0; v < kMaxPlayers; ++v) {
        Watch& w = g_watch[v];
        if (!w.active) {
            if (v != my && interrupted_expired(w, now, watch_window(v))) {
                const bool gave_up = w.gave_up;
                w.gave_up = false;
                (gave_up ? g_gave_up : g_expired)++;
                g_host_cd_until.erase(player_cd_key(v));
                Verdict vd;
                vd.id = w.id;
                vd.result = R_EXPIRED;
                vd.price = charge(v);
                w.finish(true, now, g_peer_was_dead[v], vd.price);
                const std::string who = C.sess->name_of(v);
                char b[256];
                snprintf(b, sizeof b,
                         gave_up ? i18n::tr("%s gave up: back at the nest. The price: %s.")
                                 : i18n::tr("%s was not revived: back at the nest. The price: %s."),
                         who.c_str(), price_text(vd.price).c_str());
                note(b, true);
                bool still_connected = false;
                for (const auto& pl : C.sess->players()) {
                    if (pl.id == v) {
                        still_connected = true;
                        break;
                    }
                }
                if (still_connected)
                    send_verdict(v, vd);
                g_lines_next = 0;
            }
            continue;
        }
        // GD-07 (BUG-1808): pause persistent per-player revive CD while player is downed.
        if (dt > 0.0)
            g_host_cd_until.pause_while_down(player_cd_key(v), dt, now);
        if (v == my && !w.gave_up && (give_up::held(H, now) || now < g_test_give_up)) {
            w.gave_up = true;
            g_test_give_up = 0;
        }
        net::Vec3 at = v == my ? (avatar ? game::position(avatar) : g_anchor) : peer(v)->pos;
        g_watch_pos[v] = at;
        // a standing player who is not down within reach: the host's own creature (a guest's window) or any partner
        // BUG-1685: exclude War rivals and recent PvP/friendly-fire attackers from proximity auto-revive.
        bool near = v != my && host_standing && can_revive_pair(my, v, now) &&
                    net::dist(game::position(avatar), at) <= kReachM;
        uint32_t reviver_id = near ? static_cast<uint32_t>(my) : SC_PEER_INVALID;
        for (const auto& p : peers)
            if (!near && p.id != v && p.id < kMaxPlayers && helpers[p.id] &&
                can_revive_pair(p.id, v, now) && net::dist(p.pos, at) <= kReachM) {
                near = true;
                reviver_id = static_cast<uint32_t>(p.id);
            }
        const bool gave_up = w.gave_up;
        const Step st = step(w, near, now, watch_window(v));
        if (st == Step::Waiting)
            continue;
        if (v != my && modsdk_hooks::has_hooks(SC_HOOK_CREATURE_KO_REVIVE)) {
            ScEvCreatureKoRevive ev{};
            ev.struct_size = static_cast<uint32_t>(sizeof(ev));
            ev.peer_id = static_cast<uint32_t>(v);
            ev.reviver_peer_id = (st == Step::Revived) ? reviver_id : SC_PEER_INVALID;
            ev.state = (st == Step::Revived) ? 2u : 3u;
            ev.downed_timer_sec = 0.f;
            ev.is_host = 1u;
            modsdk_hooks::dispatch(SC_HOOK_CREATURE_KO_REVIVE, &ev);
        }
        const std::string who = C.sess->name_of(v);
        Verdict vd;
        vd.id = w.id;
        if (st == Step::Revived) {
            g_revives++;
            vd.result = R_REVIVED;
            if (g_cooldown_fix)
                g_host_cd_until.set(player_cd_key(v), now + kCooldownS, now);
            note(who + i18n::tr(" was revived."), true);
        } else {
            (gave_up ? g_gave_up : g_expired)++;
            vd.result = R_EXPIRED;
            g_host_cd_until.erase(player_cd_key(v));
            vd.price = charge(v);
            char b[256];
            snprintf(b, sizeof b,
                     gave_up ? i18n::tr("%s gave up: back at the nest. The price: %s.")
                             : i18n::tr("%s was not revived: back at the nest. The price: %s."),
                     who.c_str(), price_text(vd.price).c_str());
            note(b, true);
        }
        w.finish(st == Step::Expired && v != my, now, g_peer_was_dead[v], vd.price);
        if (v == my)
            resolve(vd);
        else
            send_verdict(v, vd);
        g_lines_next = 0;
    }
    any = false;
    for (const auto& w : g_watch)
        any |= w.active;
    if (any ? now >= g_lines_next : g_lines_open) {
        g_lines_next = now + 1;
        send_lines(now, any);
    }
    g_host_cd_until.maybe_prune(now);
}

// ---- guest
static void guest_tick(double now)
{
    if (!g_body)
        return;
    if (now - g_last_request >= kRequestS) { // the first request may come before the host has this guest's state
        send(0, K_DOWN, g_local_id);
        g_last_request = now;
        g_requests++;
    }
    if ((give_up::held(H, now) || now < g_test_give_up) && now - g_give_up_sent > 2) {
        g_test_give_up = 0;
        g_give_up_sent = now;
        send(0, K_GIVE_UP, g_local_id);
        H->log(M, SK_INFO, "revive: this player gave up (knockout %u)", g_local_id);
    }
    if (now - g_local_start >= g_local_window_s + kNoHostS) { // the host never answered (it left this world)
        g_self_ended++;
        note(i18n::tr("Nobody revived you: back at the nest."), false);
        Verdict v;
        v.id = g_local_id;
        v.result = R_EXPIRED;
        resolve(v);
    }
}

// the game killed the downed creature another way (a path past the damage filter, the hold off): its window ends now
static void died_while_down()
{
    g_died_other++;
    H->log(M, SK_INFO, "revive: the downed creature died another way (knockout %u)", g_local_id);
    clear_down_pose(false);
    g_body = {};
    if (is_host())
        g_watch[me()].gave_up = true; // (the verdict charges the price; resolve leaves the dead creature to the game)
    else
        send(0, K_GIVE_UP, g_local_id);
}

void tick(double now)
{
    if (!H || !C.sess)
        return;
    if (!C.sess->connected()) {
        if (pending() || g_lines_open || !g_remote.empty())
            forget(false);
        g_prev_tick_at = -1.0;
        return;
    }
    g_was_host = is_host();
    const double dt = (g_prev_tick_at > 0.0 && now > g_prev_tick_at) ? std::min(now - g_prev_tick_at, 1.0) : 0.0;
    g_prev_tick_at = now;
    sync_pack_rescue_bump(now);
    if (down() && dt > 0.0) {
        // GD-07 (BUG-1808): pause both revive and pack_rescue cooldowns while downed so 58 s down recharges nothing.
        pause_cooldown_while_down(g_revive_cd_until, dt, now);
        teamplay::pause_rescue_cooldown(dt, now);
        g_seen_rescue_at = teamplay::last_rescue_time();
    }
    void* avatar = game::avatar();
    // BUG-1651: host in Creature Editor: clear host's own body and keep host_tick running with avatar=nullptr so
    // guests can still go down, see K_LINES, and revive each other while Host designs their creature.
    if (is_host() && in_editor()) {
        if (g_body) {
            clear_down_pose(false);
            g_body = {};
            g_local_id = 0;
            g_watch[me()] = {};
            g_lines_next = 0;
        }
        g_kill_body = {};
        g_kill_was_baby = false;
        const std::vector<net::PlayerState> peers = C.peers ? C.peers() : std::vector<net::PlayerState>{};
        host_tick(now, nullptr, peers, true, false, dt); // BUG-1708 (CRE-13): host alive in Editor does not trigger party wipe
        return;
    }
    // Host momentarily without an avatar in Creature stage (e.g. nest respawn): keep host_tick running for guests.
    if (is_host() && in_creature() && !avatar) {
        if (g_body) {
            clear_down_pose(false);
            g_body = {};
            g_local_id = 0;
            g_watch[me()] = {};
            g_lines_next = 0;
        }
        g_kill_body = {};
        g_kill_was_baby = false;
        if (g_host_no_avatar_since < 0)
            g_host_no_avatar_since = now;
        const bool respawn_grace = (now - g_host_no_avatar_since) < kHostRespawnGraceS;
        const std::vector<net::PlayerState> peers = C.peers ? C.peers() : std::vector<net::PlayerState>{};
        host_tick(now, nullptr, peers, false, respawn_grace, dt); // BUG-1708 (CRE-13): brief nest-respawn grace
        return;
    }
    g_host_no_avatar_since = -1;
    if (!in_creature() || !avatar) {
        if (is_host()) {
            const uint8_t my = me();
            bool had_any = g_lines_open;
            for (uint8_t v = 0; v < kMaxPlayers; ++v) {
                if (v != my && g_watch[v].pending()) {
                    send_verdict(v, {g_watch[v].id, R_EXPIRED, {}});
                    had_any = true;
                }
            }
            if (had_any)
                send_empty_lines();
        } else if (is_guest() && g_body && g_local_id) {
            send(0, K_CANCEL, g_local_id);
        }
        if (pending() || g_lines_open || !g_remote.empty())
            forget(false);
        return;
    }
    // GD-07 (BUG-1808): flush deferred Editor death DNA fees once Host returns to Creature stage, and track real DNA.
    if (is_host()) {
        const uint32_t cur_world = modes::current_world();
        if (g_deferred_pool_charge > 0.f) {
            if (g_deferred_world == 0 || g_deferred_world == cur_world) {
                const float take = std::min(std::max(0.f, game::dna()), g_deferred_pool_charge);
                if (take > 0.f)
                    queue_dna_deduct(take); // Pass 3 (CC-04): defer dna_set_raw outside Present()
                H->log(M, SK_INFO, "revive: queued deferred %.0f DNA death charge on editor return (GD-07/CC-04)",
                       take);
            }
            g_deferred_pool_charge = 0.f;
            g_deferred_world = 0;
        }
        g_host_last_creature_dna = game::dna();
        g_host_last_dna_world = cur_world;
    }
    if (g_body && !knockout_target(g_body, avatar)) { // another body (an editor, a load): the knockout is over (H10-A)
        const uint32_t old_id = g_local_id;
        clear_down_pose(false);
        g_body = {};
        g_local_id = 0;
        if (is_host()) {
            g_watch[me()] = {};
            g_lines_next = 0;
        } else if (is_guest() && old_id) {
            send(0, K_CANCEL, old_id);
        }
    }
    kill_tick(avatar, now);
    {
        const bool local_dead_now = game::is_dead(avatar);
        if (local_dead_now && !g_local_was_dead && !g_body) {
            g_revive_cd_until = 0;
            g_revive_cd_world = 0;
            if (is_host())
                g_host_cd_until.erase(player_cd_key(me()));
        }
        g_local_was_dead = local_dead_now;
        // Pass 3 (CC-35): clear local and Host revive cooldown when a non-downed player is eaten by cSeaMonsterEvent
        // (which respawns the avatar as an age-0 hatchling in the same world without setting mbDead/PF_DEAD).
        const int32_t cur_age =
            skg::readable((const uint8_t*)avatar + 0xB34, 4) ? skg::field<int32_t>(avatar, 0xB34) : 1;
        const uint32_t cur_w = modes::current_world();
        const bool same_w = (g_local_baby_world != 0 && cur_w != 0 && g_local_baby_world == cur_w);
        if (!g_body && !g_kill_body && non_downed_sea_monster_respawn(same_w, g_local_was_baby, cur_age)) {
            const bool had_cd = on_cooldown(now, g_revive_cd_until, g_cooldown_fix);
            g_revive_cd_until = 0;
            g_revive_cd_world = 0;
            if (is_host())
                g_host_cd_until.erase(player_cd_key(me()));
            else if (is_guest() && host_reads())
                send(0, K_CLEAR_CD, 1u);
            if (had_cd)
                H->log(M, SK_INFO, "revive: cleared revive cooldown on non-downed Sea Monster respawn (CC-35)");
        }
        if (cur_w != 0) {
            g_local_was_baby = (cur_age == 0);
            g_local_baby_world = cur_w;
        }
    }
    if (g_body) {
        if (!on()) { // switched off meanwhile: the creature is the game's again (H10-C)
            clear_down_pose(true);
            g_body = {};
            g_local_id = 0;
            g_down_was_baby = false;
            g_watch[me()] = {};
            g_lines_next = 0;
        } else if (!alive(avatar) || avatar_sea_monster_respawned(avatar, g_down_was_baby))
            died_while_down();
        else
            hold(avatar);
    }
    const std::vector<net::PlayerState> peers = C.peers ? C.peers() : std::vector<net::PlayerState>{};
    if (is_host())
        host_tick(now, avatar, peers, false, false, dt);
    else if (is_guest())
        guest_tick(now);
}

void on_message(uint8_t from, net::Reader& r)
{
    const uint8_t kind = r.u8();
    const uint32_t world = r.u32();
    const bool host_ed = is_host() && in_editor();
    if (!r.ok() || !C.sess || !C.sess->connected() || (!in_creature() && !host_ed) || world != modes::current_world())
        return;
    const double now = H->time_seconds();
    if (kind == K_LINES) {
        std::vector<Line> lines;
        if (from != 0 || !is_guest() || !read_lines(r, lines)) {
            g_lines_bad++;
            return;
        }
        g_lines_rx++;
        g_remote.clear();
        for (const auto& l : lines)
            g_remote.push_back({l, now + l.tenths / 10.0});
        return;
    }
    if (is_guest() && from == 0 && kind == K_RESULT) {
        Verdict v;
        if (!read_verdict(r, v) || v.id != g_local_id)
            return;
        g_results_rx++;
        if (v.result == R_EXPIRED && C.feed) {
            char b[256];
            snprintf(b, sizeof b, i18n::tr("Nobody revived you: back at the nest. Your price: %s."),
                     price_text(v.price).c_str());
            C.feed(b);
        }
        resolve(v);
        return;
    }
    const uint32_t id = r.u32();
    if (!r.ok() || !id || !is_host() || from == 0 || from >= kMaxPlayers)
        return;
    if (kind == K_DOWN) {
        Watch& w = g_watch[from];
        if (!begin_ok(w, id) && !(w.interrupted && w.id == id))
            return;
        if (!on() || !peer_reads_id(from)) { // (never from an older peer: it does not know the type)
            g_old_refused++;
            return;
        }
        // GD-07 (BUG-1808): Host-authoritative persistent cooldown check prevents disconnect/rejoin CD reset.
        const std::string pkey = player_cd_key(from);
        if (w.id == id) {
            bool has_peer = false;
            if (C.peers) {
                for (const auto& p : C.peers()) {
                    if (p.id == from) {
                        has_peer = true;
                        break;
                    }
                }
            }
            if (w.resume(id, pkey, world, now, has_peer, watch_window(from)))
                g_lines_next = 0;
            return;
        }
        if (g_host_cd_until.consume_if_active(pkey, now, g_cooldown_fix)) {
            g_cd_skips++;
            w = {};
            w.id = id;
            Verdict vd;
            vd.id = id;
            vd.result = R_EXPIRED;
            vd.price = charge(from);
            w.finish(true, now, false, vd.price);
            send_verdict(from, vd);
            H->log(M, SK_INFO, "revive: player %u knockout %u expired on persistent cooldown (GD-07)", from, id);
            return;
        }
        if (w.active)
            H->log(M, SK_INFO, "revive: player %u knockout %u replaced orphaned knockout %u (H10-A)", from, id, w.id);
        double win_s = kWindowS;
        if (modsdk_hooks::has_hooks(SC_HOOK_CREATURE_KO_REVIVE)) {
            ScEvCreatureKoRevive ev{};
            ev.struct_size = static_cast<uint32_t>(sizeof(ev));
            ev.peer_id = static_cast<uint32_t>(from);
            ev.reviver_peer_id = SC_PEER_INVALID;
            ev.state = 1u;
            ev.downed_timer_sec = static_cast<float>(kWindowS);
            ev.is_host = 1u;
            const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_CREATURE_KO_REVIVE, &ev);
            if (rc == SC_HOOK_MODIFIED && std::isfinite(ev.downed_timer_sec))
                win_s = std::clamp(static_cast<double>(ev.downed_timer_sec), 1.0, 300.0);
        }
        w = {id, true, now, -1, false, {pkey, world, C.has_wallet && C.has_wallet(from)}};
        g_watch_window[from] = win_s;
        g_lines_next = 0;
        H->log(M, SK_INFO, "revive: player %u down (knockout %u)", from, id);
    } else if (kind == K_GIVE_UP && g_watch[from].id == id && g_watch[from].blocks_helper()) {
        g_watch[from].give_up();
    } else if (kind == K_CANCEL && g_watch[from].id == id && g_watch[from].blocks_helper()) {
        g_watch[from].cancel();
        g_lines_next = 0;
        H->log(M, SK_INFO, "revive: player %u cancelled knockout %u without a price (H10-A)", from, id);
    } else if (kind == K_CLEAR_CD && !g_watch[from].pending()) {
        // K_CLEAR_CD carries no knockout ID and cannot acknowledge a lethal verdict.
        // Pass 3 (CC-35): non-downed Guest respawned via Sea Monster without PF_DEAD; clear persistent cooldown.
        g_host_cd_until.erase(player_cd_key(from));
        H->log(M, SK_INFO, "revive: cleared player %u cooldown on non-downed Sea Monster respawn (CC-35)", from);
    }
}

float seconds_left_of(uint8_t player)
{
    if (!H || !C.sess || !C.sess->connected() || !in_creature() || player >= kMaxPlayers)
        return 0;
    const double now = H->time_seconds();
    if (is_host())
        return g_watch[player].active ? (float)std::max(0.1, seconds_left(g_watch[player], now, watch_window(player))) : 0.f;
    for (const auto& x : g_remote)
        if (x.l.player == player && x.until > now)
            return (float)(x.until - now);
    return 0;
}

void for_each_downed(void (*fn)(void* body, uint8_t player, float seconds, float revive, void* user), void* user)
{
    if (!H || !C.sess || !C.sess->connected() || !in_creature())
        return;
    const double now = H->time_seconds();
    const uint8_t my = me();
    if (is_host()) {
        for (uint8_t p = 0; p < kMaxPlayers; ++p) {
            const Watch& w = g_watch[p];
            if (!w.active)
                continue;
            void* body = p == my ? game::live(g_body) : C.puppet_of ? C.puppet_of(p) : nullptr;
            if (body && game::creature_listed(body))
                fn(body, p, (float)seconds_left(w, now, watch_window(p)), revive_progress(w, now), user);
        }
        return;
    }
    for (const auto& x : g_remote) {
        if (x.until <= now)
            continue;
        void* body = x.l.player == my ? game::live(g_body) : C.puppet_of ? C.puppet_of(x.l.player) : nullptr;
        if (body && game::creature_listed(body))
            fn(body, x.l.player, (float)(x.until - now), x.l.revive / 100.f, user);
    }
}

std::string command(const std::vector<std::string>& a)
{
    if (a.size() >= 2 && a[1] == "giveup") {
        g_test_give_up = H->time_seconds() + 5;
        return "give up asked\n";
    }
    if (a.size() >= 3 && a[1] == "cd") { // tests (BUG-1632): set/clear revive cooldown remaining (seconds)
        double s = std::clamp(atof(a[2].c_str()), 0.0, 300.0);
        const double now = H->time_seconds();
        g_revive_cd_until = s > 0 ? now + s : 0;
        g_revive_cd_world = s > 0 ? modes::current_world() : 0;
        if (is_host()) {
            if (s > 0)
                g_host_cd_until.set(player_cd_key(me()), g_revive_cd_until, now);
            else
                g_host_cd_until.clear();
        }
        return "revive cd set\n";
    }
    if (a.size() >= 2 && a[1] == "down") { // tests: a lethal hit on the own creature through the game's damage path
        void* av = game::avatar();
        if (!av)
            return "no creature\n";
        game::hit(av, game::health(av) + 50.f, 0, nullptr);
        char b[80];
        snprintf(b, sizeof b, "hit: hp now %.1f, is_down=%d\n", game::health(av), (int)down());
        return b;
    }
    const double now = H->time_seconds();
    void* av = game::avatar();
    char b[700];
    snprintf(b, sizeof b,
             "revive: setting=%d hold=%d own_price=%d window=%.0fs cd=%.0fs is_down=%d knockout=%u left=%.1fs game_hp=%.2f "
             "game_dead=%d debt=%.1f\n  downs=%u revives=%u expired=%u gave_up=%u died_other=%u wipes=%u blows_held=%u "
             "requests=%u lines_sent=%u lines_rx=%u lines_bad=%u results_rx=%u self_ended=%u kill_retries=%u "
             "old_refused=%u cd_skips=%u\n  last_result=%u last_price_kind=%u last_price=%.1f charged_kind=%u charged=%.1f\n  last: %s\n",
             (int)on(), (int)g_hold_fix, (int)g_own_price_fix, g_local_window_s,
             cooldown_left(now, g_revive_cd_until, g_cooldown_fix), (int)down(), g_local_id,
             g_body ? std::max(0.0, g_local_start + g_local_window_s - now) : 0.0, av ? game::health(av) : -1.f,
             av ? (int)game::is_dead(av) : -1, own_progress::local_debt(), g_downs, g_revives, g_expired, g_gave_up,
             g_died_other, g_wipes, g_blows_held, g_requests, g_lines_sent, g_lines_rx, g_lines_bad, g_results_rx,
             g_self_ended, g_kill_retries, g_old_refused, g_cd_skips, (unsigned)g_last_verdict.result,
             (unsigned)g_last_verdict.price.kind, g_last_verdict.price.amount, (unsigned)g_last_charge.kind,
             g_last_charge.amount, g_last.c_str());
    std::string out = b;
    if (is_host())
        for (uint8_t p = 0; p < kMaxPlayers; ++p) {
            const Watch& w = g_watch[p];
            if (!w.active)
                continue;
            snprintf(b, sizeof b, "  player %u: knockout %u left=%.1fs revive=%.0f%% gave_up=%d at (%.1f %.1f %.1f)\n", p,
                     w.id, seconds_left(w, now, watch_window(p)), revive_progress(w, now) * 100, (int)w.gave_up,
                     g_watch_pos[p].x, g_watch_pos[p].y, g_watch_pos[p].z);
            out += b;
        }
    else
        for (const auto& x : g_remote) {
            snprintf(b, sizeof b, "  player %u left=%.1fs revive=%u%%\n", x.l.player, x.until - now, x.l.revive);
            out += b;
        }
    return out;
}

} // namespace revive
