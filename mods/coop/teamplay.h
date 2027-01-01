// Co-op mechanics that reward playing together (docs/09-coop-design.md):
//  - joint hunt: a hit on a target another player hit in the last seconds deals +25 %
//  - the pack protects: a lethal hit leaves 40 % health when a partner is close (once a minute)
//  - pack regen: health regenerates while a partner is close
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "net/protocol.h"
#include "sporekit.h"

namespace teamplay {

struct Ctx {
    // positions of the other players that are in the same place as we are
    std::function<std::vector<std::pair<std::string, net::Vec3>>()> partners;
    std::function<void(const std::string&)> notice; // shown to everybody
    std::function<std::string()> my_name;
};

void init(const SkHost* host, SkMod* mod, Ctx ctx);
// host: damage a player deals to an NPC; returns the damage to apply
float on_player_hit(void* target, uint8_t player, float damage);
// own avatar is about to take `damage`: returns the damage to apply (the pack may save us)
// (the pack rescue first, then the revive's knockout: revive.h, BUG-1472)
float on_own_damage(void* avatar, float damage, int damage_type = -1);
// the pack's one-off rescue alone: true = it saved us (damage lowered so that 40 % health is left)
bool pack_rescue(void* avatar, float& damage);
void tick(void* avatar, double now); // own avatar regen
std::string status();                        // full CLI diagnostic line (`coop.team`), "" if off
std::string hud_status(bool has_partner);    // compact gameplay HUD line (empty when solo)
// the target's object was freed or is another creature now: its hits do not count any more
void forget_target(void* target);
void reset(bool clear_cooldown = true); // a world change clears cooldowns; same-world disconnect keeps rescue CD (GD-07)
void on_revived(double now);            // GD-07 / BUG-2258: cross-trigger pack_rescue cooldown, combat delay, and revive counter
void pause_rescue_cooldown(double dt, double now); // GD-07: freeze pack_rescue CD while downed
double last_rescue_time();              // GD-07: timestamp of most recent pack_rescue or revive lockout
size_t hit_targets();
bool enabled();
void set_enabled(bool on);

constexpr float kHuntWindow = 6.f, kHuntBonus = 1.25f, kRescueDist = 15.f, kRescueCooldown = 60.f,
                kRegenDist = 10.f, kRegenPerSec = 0.02f;
constexpr double kRegenCombatDelay = 5.0; // GD-25 (BUG-1808): pack_heal requires >= 5 s out of combat

} // namespace teamplay
