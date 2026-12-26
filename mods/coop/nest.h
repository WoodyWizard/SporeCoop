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

// Pass 3 (CC-17): egg damage protection across local avatar, packmates, Guest puppets, and null-attacker AoE.
// Wild NPC attackers (attacker_owner == 255) are always allowed; War rivals (war_allowed == true) can damage enemy
// War nests; own/Neutral/Allied/preserved (254) nests and Together family eggs are protected from player-side damage.
inline bool should_block_egg_damage(bool rivals_active, uint8_t attacker_owner, bool null_attacker_protected_aoe,
                                    uint8_t egg_owner, bool is_together_family_egg, bool war_allowed)
{
    if (rivals_active) {
        if (egg_owner == 255u)
            return false; // wild nest egg
        if (attacker_owner == 255u)
            return null_attacker_protected_aoe; // wild NPC allowed; protected null-attacker AoE blocked
        if (egg_owner == 254u)
            return true; // preserved disconnected player's nest: never attackable by any player
        return attacker_owner == egg_owner || !war_allowed;
    }
    if (!is_together_family_egg)
        return false;
    if (attacker_owner == 255u)
        return null_attacker_protected_aoe;
    return true; // Together family egg protected from all player avatars, packmates, and Guest puppets
}

// Pass 3 (CC-14): allow Host's a_GoalComplete migration DNA through dna.cpp when Guest sent wire_dna == 0.
inline bool relayed_migrate_should_drop_dna(bool is_guest, float wire_dna)
{
    return is_guest || wire_dna > 0.f;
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
bool in_relayed_migrate();          // BUG-1772 (EARLY-06): true while applying relayed Together nest migration
bool relayed_migrate_drops_dna();   // Pass 3 (CC-14): true when relayed migration already had DNA forwarded on wire
bool in_local_migrate();   // BUG-1847: true while running local JoinNestHerd (skip 1/N dna_pace cut on +25/+50 milestone)
bool consume_migrate_dna(float delta); // BUG-1847: matches deferred cGoal::GrantDna (+25/+50) arriving after CRG_ClaimNest
std::string status();

} // namespace nest

#endif // NEST_PURE_HELPERS_ONLY
