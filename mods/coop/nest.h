// Eggs at the creature stage's nests between players (BUG-0384, docs/re/creature.md#creature-nest-eggs).
#pragma once

#include <cstdint>

namespace nest {

// Pure predicates for cEgg state machine (EP1 SPNest.cpp).
// State 0=Fresh, 1=Cracked1, 2=Cracked2, 3=Hatched, 4=Broken/Eaten, 5=AvatarHatching, 6=Idle.
inline bool is_avatar_hatching_egg(bool has_creature_to_hatch, int state)
{
    return has_creature_to_hatch || state == 5;
}

inline bool is_live_eatable_egg_state(int state)
{
    return state == 0 || state == 1 || state == 2 || state == 6;
}

inline bool is_egg_crack_or_eat_state(int state)
{
    return state == 1 || state == 2 || state == 4;
}

inline bool is_syncable_egg_state_change(int prev_state, int cur_state)
{
    return cur_state != prev_state && (cur_state == 1 || cur_state == 2 || cur_state == 3 || cur_state == 4);
}

inline bool should_protect_egg_from_attacker(bool is_local_avatar_attack, bool is_protected_egg)
{
    return is_local_avatar_attack && is_protected_egg;
}

} // namespace nest

#ifndef NEST_PURE_HELPERS_ONLY

#include <functional>
#include <string>

#include "net/session.h"
#include "sporekit.h"

namespace nest {

struct Ctx {
    net::Session* sess = nullptr;
    std::function<bool(uint8_t id, net::Vec3& pos)> player_pos; // host: where guest `id` is (false: not in the world)
    std::function<bool(uint8_t id)> in_place;                   // host: guest `id` plays our world
    std::function<bool()> host_away;                            // guest: its own game runs its NPCs
    std::function<bool(net::Vec3& pos)> stage_center;           // Tribe: the player tribe's place (BUG-0474)
    std::function<void*(uint8_t id)> puppet_of;                 // BUG-1710: host: live Creature puppet of guest `id`
};

void init(const SkHost* host, SkMod* mod, const Ctx& ctx);
void tick(double now);                                // every frame
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_session_end();
void on_world_change();
bool in_relayed_migrate(); // BUG-1772 (EARLY-06): true while applying relayed Together nest migration
bool in_local_migrate();   // BUG-1847: true while running local JoinNestHerd (skip 1/N dna_pace cut on +25/+50 milestone)
bool consume_migrate_dna(float delta); // BUG-1847: matches deferred cGoal::GrantDna (+25/+50) arriving after CRG_ClaimNest
std::string status();

} // namespace nest

#endif // NEST_PURE_HELPERS_ONLY
