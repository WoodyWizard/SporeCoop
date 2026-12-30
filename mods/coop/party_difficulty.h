// The difficulty for 3-4 players (WP-D1 of docs/plan-0.7.17.md item 5, BUG-1473): all.party_difficulty scales the
// fights between players and NPCs on the host (party_difficulty_logic.h has the rules and why). Host side only: a guest
// mirrors the host's NPCs and takes the hits the host sends it, already scaled; a guest's game never scales.
// `coop.fix core.party_tuning off`: every hit is the game's own (0.7.16.1), whatever the setting says.
#pragma once

#include "party_difficulty_logic.h"

namespace party {

// Galactic Adventures scaling percentage unified with adventure_logic.h::adventure_party_percent:
// - Suppressed (100%) in Space Rivals or when running GA solo (ga_players <= 1).
// - Under kAuto, applies +25% per extra active GA captain (2p=125%, 3p=150%, 4p=175%, cap 200%).
// - Fixed choices use party::percent(choice, ga_players).
inline int scenario_percent(int choice, int ga_players, bool space_rivals)
{
    if (space_rivals || ga_players <= 1)
        return 100;
    if (choice == kAuto)
        return std::min(kAutoMaxPercent, 100 + 25 * (ga_players - 1));
    return percent(choice, ga_players);
}

// Production scaling percentages used to build 5-locale Settings help text (BUG-2156).
struct HelpNumbers {
    int stage_auto[3]; // 2p, 3p, 4p ordinary Together stages
    int adv_auto[3];   // 2, 3, 4 active captains in Galactic Adventures
    int fixed[5];      // 125%, 150%, 200%, 250%, 300%
    int solo;          // solo / Rivals baseline (100%)
};

inline HelpNumbers help_numbers()
{
    return {
        {percent(kAuto, 2), percent(kAuto, 3), percent(kAuto, 4)},
        {scenario_percent(kAuto, 2, false), scenario_percent(kAuto, 3, false), scenario_percent(kAuto, 4, false)},
        {scenario_percent(k125, 2, false), scenario_percent(k150, 2, false), scenario_percent(k200, 2, false),
         scenario_percent(k250, 2, false), scenario_percent(k300, 2, false)},
        scenario_percent(kAuto, 1, false),
    };
}

} // namespace party

#ifndef PARTY_DIFFICULTY_PURE_HELPERS_ONLY

#include <cstdint>
#include <functional>
#include <string>

#include "net/session.h"
#include "sporekit.h"

namespace party {

void init(const SkHost* host, SkMod* mod, net::Session* sess, std::function<int()> scenario_players = {});

// the percentage in force on this game: the host's setting (auto: by the session's players); 100 on a guest, alone,
// with the switch off
int percent_now();
// SGA-21: true when the core.party_tuning fix switch is enabled on this game (works on both Host and Guests).
bool tuning_enabled();

// host: a player's hit on an NPC (an NPC victim, a player's attacker): the damage to apply
float player_hits_npc(float damage);
// host: an NPC's hit on a player (the host's own creature, ship, vehicle, member, or a guest's, forwarded to it)
float npc_hits_player(float damage);
// host: either, by the sides (the stages that know both sides at one place)
float hit(float damage, Side victim, Side attacker);

std::string status(); // `coop.party`

} // namespace party

#endif // PARTY_DIFFICULTY_PURE_HELPERS_ONLY
