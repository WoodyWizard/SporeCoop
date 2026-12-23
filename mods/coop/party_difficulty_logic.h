// The difficulty for 3-4 players (WP-D1 of docs/plan-0.7.17.md item 5, BUG-1473): the session setting
// all.party_difficulty scales the fights between players and NPCs on the host, the game that simulates every NPC.
// Portable (no game calls): the rules are unit tested in tests/party_tests.cpp.
//
// Why our hit paths and not the game's difficulty tunings (docs/re/creature.md#creature-difficulty-tunings): the
// game's per-mode difficulty lists (cGameModeManager +0x3C, three per mode) hold AI attitudes, timers and Space's economy
// multipliers, no NPC health or NPC damage key; most readers copy their keys once into globals or objects at a mode's
// start. A factor on the fights themselves acts in every stage at once and at every moment, and leaves the economy alone.
//
//   * a player's hit on an NPC deals damage x 100 / percent (an NPC takes percent / 100 times the hits to fall);
//   * an NPC's hit on a player deals damage x percent / 100;
//   * every other hit (NPC on NPC, player on player, no attacker: a fall, the sea) is the game's own.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace party {

// the setting's values (all.party_difficulty, settings::kPartyDifficulty): a fixed percentage or "auto"
// Indices 0..4 are kept wire- and save-compatible; 5..6 add 250 % and 300 % tiers (BUG-2076).
enum Choice : int { k100 = 0, k125 = 1, k150 = 2, k200 = 3, kAuto = 4, k250 = 5, k300 = 6 };
constexpr int kChoiceMax = k300;
constexpr const char* kChoiceNames = "100 %|125 %|150 %|200 %|auto|250 %|300 %";

// BUG-2076: Default to `auto` so Together co-op scales challenge out of the box (2p=135%, 3p=170%, 4p=200%),
// while solo stays 100% and hosts can change all.party_difficulty live (100%..300% or auto) in F9 -> Settings.
constexpr int kDefaultChoice = kAuto;

constexpr int kAutoStepPercent = 35; // auto: per player over one (2p=135%, 3p=170%, 4p=200%)
constexpr int kAutoMaxPercent = 200;
constexpr int kMaxPercent = 300;

// the percentage in force: choice as set by the host, players = the session's players, the host counted
inline int percent(int choice, int players)
{
    switch (choice) {
    case k100: return 100;
    case k125: return 125;
    case k150: return 150;
    case k200: return 200;
    case kAuto: return std::min(kAutoMaxPercent, 100 + kAutoStepPercent * std::max(0, players - 1));
    case k250: return 250;
    case k300: return 300;
    default: return 100; // an unknown value (a newer host's table read by an older rule): solo balance
    }
}

// who is on each side of a hit
enum class Side { Other, Player, Npc };

// the damage dealt with the factor: a player's hit on an NPC is divided, an NPC's hit on a player multiplied
inline float scale(float damage, Side victim, Side attacker, int pct)
{
    if (!std::isfinite(damage) || damage <= 0 || pct == 100 || pct <= 0)
        return damage;
    if (victim == Side::Npc && attacker == Side::Player)
        return damage * 100.f / (float)pct;
    if (victim == Side::Player && attacker == Side::Npc)
        return damage * (float)pct / 100.f;
    return damage;
}

// BUG-2076: Deterministic fractional accumulator for integer-valued combat/conversion ticks
// (e.g. Cell bites and Civ religious conversion) so small ticks like 1 never stall at 0.
inline int scale_int_accum(int amount, Side victim, Side attacker, int pct, float& carry)
{
    if (amount <= 0 || pct == 100 || pct <= 0)
        return amount;
    if (!((victim == Side::Npc && attacker == Side::Player) || (victim == Side::Player && attacker == Side::Npc)))
        return amount;
    if (!std::isfinite(carry) || carry < 0.0f || carry >= 1.0f)
        carry = 0.0f;
    float total = scale((float)amount, victim, attacker, pct) + carry;
    int out = (int)std::floor(total + 1e-4f);
    carry = std::max(0.0f, total - (float)out);
    if (carry >= 1.0f - 1e-4f) {
        out += 1;
        carry = 0.0f;
    }
    return out;
}

// BUG-2076: Scale Cell stage NPC combat creatures' HP (base_hp >= 2; leaves 1-HP plants/food specks untouched).
constexpr int kCellNpcMaxScaledHp = 18;
inline int scale_cell_npc_hp(int base_hp, int pct)
{
    if (base_hp < 2 || pct <= 100)
        return base_hp;
    int scaled = (int)std::lround((double)base_hp * (double)pct / 100.0);
    return std::clamp(scaled, base_hp, kCellNpcMaxScaledHp);
}

// tests and the status line: how many hits of `damage` an NPC of `health` takes to fall at `pct`
inline int hits_to_kill(float health, float damage, int pct)
{
    float d = scale(damage, Side::Npc, Side::Player, pct);
    if (!(health > 0) || !(d > 0))
        return 0;
    return (int)std::ceil(health / d - 1e-4f);
}

// GD-65 (BUG-1817) + BUG-1850 + BUG-2076: Host scales all Together stages, and Guests also scale Cell
// (local NPC-on-avatar damage), Space, GA, and away-local-play combat whenever party_players > 1.
inline bool active_for_role(bool is_host, bool is_guest, int players, uint32_t mode,
                            uint32_t mode_space, uint32_t mode_scenario,
                            bool away_local_play = false, uint32_t mode_cell = 0)
{
    if (is_host)
        return true;
    return is_guest && players > 1 &&
           (mode == mode_space || mode == mode_scenario || away_local_play || (mode_cell != 0 && mode == mode_cell));
}

} // namespace party
