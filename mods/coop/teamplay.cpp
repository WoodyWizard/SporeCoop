#include "teamplay.h"

#include <cmath>
#include <cstdio>
#include <map>

#include "cocoon.h"
#include "creature_rivals.h"
#include "fixes.h"
#include "game.h"
#include "hunt_hits.h"
#include "i18n.h"
#include "lifecycle.h"
#include "net/interp.h"
#include "revive.h"
#include "revive_logic.h"
#include "settings.h"
#include "sporekit_game.hpp"
#include "trace.h"

namespace coop_core {
char host_out_of_stage();
}

namespace teamplay {

static const SkHost* H;
static Ctx C;
static bool g_on = true;
static double g_last_rescue = -1000, g_last_regen = 0, g_last_hurt_at = -1000;
static uint32_t g_joint_hits = 0, g_rescues = 0, g_revives = 0;
static uint32_t g_hits_host = 0, g_hits_partners = 0; // diagnostics: hits counted by on_player_hit (play_creature)

static HitTable g_hits(kHuntWindow); // target -> recent hits by players (BUG-0099)
COOP_FIX("team.hunt_hits", "BUG-0099", g_hits.fix, "creature: the joint-hunt hit table forgets old hits of every target");

void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    C = std::move(ctx);
    // the session settings creature.pack_rescue / pack_heal / joint_hunt decide each bonus (coop.ini teamplay is
    // their default); g_on is the console's switch for all of them (`coop.team off`)
}

bool enabled() { return g_on; }

void forget_target(void* target)
{
    if (g_hits.fix)
        g_hits.forget(target);
}

// BUG-0330: the rescue cooldown (kRescueCooldown) outlived the session and the world: a player that
// left and joined again (or loaded another world) within a minute of a rescue had none in the new
// session (the warm `team` runs failed "rescue counted (1 -> 1)", the guest died of the lethal hit).
// `coop.fix team.rescue_reset off`: the cooldown runs on (0.7.3.x).
static bool g_rescue_reset = true;
COOP_FIX("team.rescue_reset", "BUG-0330", g_rescue_reset, "creature: a new session or world starts with the pack's rescue ready");
// BUG-1885 (Pandize BUG-9126): hunger drips fractional HP continuously; without hysteresis, pack_heal
// topped off every tiny drip each second and replayed Spore's heal VFX/SFX endlessly. Start regen only
// below 95% HP and heal up to 100%, then clear the latch until HP drops below 95% again.
static bool g_regen_hysteresis_fix = true;
COOP_FIX("creature.regen_hysteresis", "BUG-1885", g_regen_hysteresis_fix,
         "creature: pack_heal starts below 95% HP and stops at full so hunger drip does not loop heal effects");
static bool g_regen_active = false;
static void* g_regen_avatar = nullptr;
LIFECYCLE_STATE("teamplay.regen", lifecycle::kSession | lifecycle::kWorld, &g_regen_hysteresis_fix,
                [] {
                    g_regen_active = false;
                    g_regen_avatar = nullptr;
                },
                []() -> size_t { return g_regen_active ? 1u : 0u; });

void reset(bool clear_cooldown)
{
    if (g_hits.fix)
        g_hits.clear();
    if (clear_cooldown && g_rescue_reset)
        g_last_rescue = -1000;
    g_last_hurt_at = -1000;
    g_regen_active = false;
    g_regen_avatar = nullptr;
    g_hits_host = 0;
    g_hits_partners = 0;
    g_joint_hits = 0;
    g_rescues = 0;
    g_revives = 0;
}

void on_revived(double now)
{
    if (!std::isfinite(now))
        return;
    // BUG-2258 (W2-09): count confirmed KO revives alongside pack rescues in F9 status.
    g_revives++;
    // GD-07 (BUG-1808): revive recovery locks pack_rescue for a full cooldown and resets combat regen delay.
    if (now > g_last_rescue)
        g_last_rescue = now;
    if (now > g_last_hurt_at)
        g_last_hurt_at = now;
}

void pause_rescue_cooldown(double dt, double now)
{
    if (!std::isfinite(dt) || dt <= 0.0 || !std::isfinite(now))
        return;
    // GD-07 (BUG-1808): lying down never ticks down pack_rescue cooldown.
    if (now - g_last_rescue < kRescueCooldown)
        g_last_rescue += dt;
}

double last_rescue_time() { return g_last_rescue; }

size_t hit_targets() { return g_hits.size(); }
void set_enabled(bool on) { g_on = on; }

float on_player_hit(void* target, uint8_t player, float damage)
{
    // GD-25 / GD-18 / GD-44: strictly guard Creature teamplay mechanics to Creature stage only.
    if (!g_on || !target || !game::in_creature_stage() || !settings::on(settings::kJointHunt) ||
        creature_rivals::active())
        return damage;
    bool joint = g_hits.hit(target, player, H->time_seconds());
    (player ? g_hits_partners : g_hits_host)++;
    // BUG-0618: every hit the joint table counted (support logs: "why no pack bonus"; the play bots' hunt timeline)
    trace::line("team", "hit %p by player %u dmg %.1f hp %.1f%s", target, (unsigned)player, damage, game::health(target),
                joint ? " joint" : "");
    if (!joint)
        return damage;
    g_joint_hits++;
    return damage * kHuntBonus;
}

static std::string nearest_partner(void* avatar, float max_dist, float* out_dist = nullptr)
{
    if (!C.partners || !avatar)
        return {};
    net::Vec3 me = game::position(avatar);
    std::string best;
    float bd = max_dist;
    for (auto& [name, p] : C.partners()) {
        // BUG-1773 (EARLY-10): exclude already-downed partners and recent FF/PvP attackers from rescue & pack regen.
        if (!revive::partner_can_help_name(name))
            continue;
        float d = net::dist(me, p);
        if (d <= bd) {
            bd = d;
            best = name;
        }
    }
    if (out_dist)
        *out_dist = bd;
    return best;
}

// the pack rescue first, the revive after it (WP-R1, BUG-1472; owner question 4 of docs/plan-0.7.17.md, provisional:
// the order of revive_logic.h catch_hit)
float on_own_damage(void* avatar, float damage, int damage_type)
{
    if (!avatar || damage <= 0 || !game::in_creature_stage())
        return damage;
    if (!revive::is_hp_damage_type(damage_type))
        return damage;
    if (game::cinematic_playing() || game::is_dead(avatar))
        return damage;
    if (skg::readable((const uint8_t*)avatar + game::kCombatOff + 0x34, 4) &&
        skg::field<int>(avatar, game::kCombatOff + 0x34) == 2)
        return damage; // mDamageState == 2: already dead
    if (revive::guard(avatar, damage)) // down, or just revived: no hit lands (creature.revive_hold)
        return damage;
    if (H)
        g_last_hurt_at = H->time_seconds(); // GD-25: real combat damage resets out-of-combat pack_heal timer
    if (pack_rescue(avatar, damage))
        return damage;
    revive::down_now(avatar, damage); // a lethal hit the pack did not take, a partner in the world: down (creature.revive)
    return damage;
}

// BUG-0099: a lethal hit next to a partner leaves 40 % health, once a minute; true: it saved us (damage changed)
bool pack_rescue(void* avatar, float& damage)
{
    if (!g_on || !avatar || damage <= 0 || !game::in_creature_stage() || !settings::on(settings::kPackRescue) ||
        creature_rivals::active() || revive::pvp_damage_now() || game::cinematic_playing() || game::is_dead(avatar))
        return false;
    if (skg::readable((const uint8_t*)avatar + game::kCombatOff + 0x34, 4) &&
        skg::field<int>(avatar, game::kCombatOff + 0x34) == 2)
        return false;
    float hp = game::health(avatar);
    if (hp <= 0 || hp - damage > 0)
        return false;
    double now = H->time_seconds();
    if (now - g_last_rescue < kRescueCooldown)
        return false;
    std::string partner = nearest_partner(avatar, kRescueDist);
    if (partner.empty())
        return false;
    g_last_rescue = now;
    g_rescues++;
    // the hit lands, but the pack pulls us up: 40 % health afterwards
    float mx = game::max_health(avatar), keep = 0.4f * mx;
    float before = std::fmin(mx, keep + damage);
    game::set_health(avatar, before);
    if (C.notice) {
        char b[200];
        snprintf(b, sizeof b, i18n::tr("%s saved %s from death"), partner.c_str(), C.my_name().c_str());
        C.notice(b);
    }
    damage = before - keep;
    return true;
}

void tick(void* avatar, double now)
{
    if (avatar != g_regen_avatar) {
        g_regen_avatar = avatar;
        g_regen_active = false;
    }
    if (!g_on || !avatar || !game::in_creature_stage() ||
        !settings::on(settings::kPackHeal) || revive::down() || creature_rivals::active()) {
        g_regen_active = false;
        return; // (a downed creature stays at 1 health: revive.cpp holds it)
    }
    if (now - g_last_regen < 1.0)
        return;
    // GD-25 (BUG-1808): gate pack_heal on >= 5.0 s out of combat since last real damage.
    if (now - g_last_hurt_at < kRegenCombatDelay) {
        g_regen_active = false;
        return;
    }
    g_last_regen = now;
    float hp = game::health(avatar), mx = game::max_health(avatar);
    if (hp <= 0 || mx <= 0 || hp >= mx || nearest_partner(avatar, kRegenDist).empty()) {
        g_regen_active = false;
        return;
    }
    if (g_regen_hysteresis_fix && !g_regen_active && hp >= 0.95f * mx)
        return; // BUG-1885: ignore tiny hunger drips >= 95% HP until real damage drops HP below 95%
    g_regen_active = true;
    float next_hp = std::fmin(mx, hp + kRegenPerSec * mx);
    game::set_health(avatar, next_hp);
    if (next_hp >= mx)
        g_regen_active = false;
}

static bool format_pack_fields(std::string& who_s, std::string& rsc_s)
{
    if (!g_on || creature_rivals::active() ||
        (!settings::on(settings::kJointHunt) && !settings::on(settings::kPackRescue) && !settings::on(settings::kPackHeal)))
        return false;
    void* av = game::avatar();
    float d = 0;
    std::string p = av ? nearest_partner(av, kRescueDist, &d) : std::string();
    float any_d = 1e9f;
    std::string any_p = av ? nearest_partner(av, 1e9f, &any_d) : std::string();
    bool partner_in_ed = (coop_core::host_out_of_stage() == 'e');
    if (!partner_in_ed) {
        for (uint8_t id = 0; id < 8; ++id) {
            if (cocoon::active(id)) {
                partner_in_ed = true;
                break;
            }
        }
    }
    double now = H->time_seconds();
    int cd = (int)(kRescueCooldown - (now - g_last_rescue));
    const bool heal_on = settings::on(settings::kPackHeal);
    const bool rescue_on = settings::on(settings::kPackRescue);
    who_s = p.empty() ? std::string(i18n::tr("alone"))
                      : (p + ((heal_on && d <= kRegenDist) ? i18n::tr(" close (regen)") : i18n::tr(" near")));
    // BUG-2026 / BUG-2258: report actual Pack Rescue readiness (15 m kRescueDist range, NoPartner, Editor).
    const auto rd = revive::rescue_readiness(rescue_on, cd, !any_p.empty(), any_d, partner_in_ed, kRescueDist);
    switch (rd) {
    case revive::RescueReadiness::Off:
        rsc_s = i18n::tr("off");
        break;
    case revive::RescueReadiness::Cooldown:
        rsc_s = std::to_string(cd) + i18n::tr("s");
        break;
    case revive::RescueReadiness::Ready:
        rsc_s = i18n::tr("ready");
        break;
    case revive::RescueReadiness::PartnerInEditor:
        rsc_s = i18n::tr("partner in editor");
        break;
    case revive::RescueReadiness::PartnerTooFar:
        rsc_s = i18n::tr("partner too far");
        break;
    case revive::RescueReadiness::NoPartner:
        // Translates "no partner" through i18n::tr() once kStrings[] includes it (BUG-2258 / W2-43).
        rsc_s = i18n::tr(revive::rescue_readiness_label(rd));
        break;
    }
    return true;
}

std::string status()
{
    std::string who_s, rsc_s;
    if (!format_pack_fields(who_s, rsc_s))
        return "";
    char b[320];
    snprintf(b, sizeof b,
             i18n::tr("Pack: %s  |  rescue %s  |  joint hits %u, rescues %u  |  hits host %u, partners %u"),
             who_s.c_str(), rsc_s.c_str(), g_joint_hits, g_rescues + g_revives, g_hits_host, g_hits_partners);
    return b;
}

std::string hud_status(bool has_partner)
{
    if (!has_partner)
        return "";
    std::string who_s, rsc_s;
    if (!format_pack_fields(who_s, rsc_s))
        return "";
    char b[220];
    snprintf(b, sizeof b, i18n::tr("Pack: %s | rescue %s"), who_s.c_str(), rsc_s.c_str());
    return b;
}

} // namespace teamplay
