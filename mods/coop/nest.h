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

// BUG-2247: defer Together nest migration while a local cinematic or avatar egg hatch is active,
// so JoinNestHerd does not orphan a frozen state-5 avatar egg in the old nest.
inline bool should_defer_nest_migrate(bool fix, bool cinematic_playing, bool avatar_in_egg)
{
    return fix && (cinematic_playing || avatar_in_egg);
}

// BUG-2247: pause the 60 s pending-migration TTL while local player is in Editor, cinematic, or egg.
inline bool should_pause_migrate_ttl(bool fix, bool in_editor, bool cinematic_playing, bool avatar_in_egg)
{
    return fix && (in_editor || cinematic_playing || avatar_in_egg);
}

enum class OrphanEggAction : uint8_t { None = 0, UnfreezeEgg = 1, ForceUnhideAvatar = 2 };

// BUG-2247: defense-in-depth watchdog decision when local avatar stays hidden/in-egg outside cinematics.
inline OrphanEggAction evaluate_orphaned_egg(bool fix, bool in_creature, bool cinematic_playing, bool avatar_in_egg,
                                             double stuck_s, bool found_egg, int32_t egg_time_to_hatch,
                                             bool egg_herd_disabled, bool egg_herd_differs, uint32_t av_flags_b58,
                                             uint8_t av_vis_135)
{
    if (!fix || !in_creature || cinematic_playing || !avatar_in_egg)
        return OrphanEggAction::None;
    if (found_egg) {
        if (stuck_s > 5.0 && (egg_time_to_hatch == 0x7FFFFFFF || egg_herd_disabled || egg_herd_differs))
            return OrphanEggAction::UnfreezeEgg;
        return OrphanEggAction::None;
    }
    if (stuck_s > 6.0 && (((av_flags_b58 & 0x800u) != 0) || av_vis_135 == 0))
        return OrphanEggAction::ForceUnhideAvatar;
    return OrphanEggAction::None;
}

// BUG-2248: in Creature Together, do not spawn heart FX or walk Host family members toward a calling
// Guest who plays a different species than Host's family nest herd.
inline bool mate_call_species_compatible(bool fix, bool rivals_active, uint32_t sender_species_inst,
                                         uint32_t guest_shared_species_inst, uint32_t target_herd_species_inst)
{
    if (!fix || rivals_active || target_herd_species_inst == 0)
        return true;
    if (sender_species_inst != 0 && sender_species_inst != target_herd_species_inst)
        return false;
    if (guest_shared_species_inst != 0 && guest_shared_species_inst != target_herd_species_inst)
        return false;
    return true;
}

// BUG-2249: validate a deferred outside-frame egg crack/eat mutation before executing it.
inline bool deferred_egg_eat_valid(bool gen_ok, bool connected, bool stage_ok, bool epoch_ok, bool slot_ok,
                                   bool egg_live, int cur_state, int target_state)
{
    if (!gen_ok || !connected || !stage_ok || !epoch_ok || !slot_ok || !egg_live)
        return false;
    if (!is_live_eatable_egg_state(cur_state))
        return false;
    if (target_state == 4)
        return true;
    if (target_state == 1 || target_state == 2)
        return cur_state != 2 && !(target_state == 1 && cur_state == 1);
    return false;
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
bool migrate_hatch_gate_enabled();     // BUG-2247: true when nest.migrate_hatch_gate fix switch is enabled
std::string status();

} // namespace nest

#endif // NEST_PURE_HELPERS_ONLY
