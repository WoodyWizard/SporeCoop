// The guest as a player in the game's rules (P1 of 0.7.7, BUG-0418 / BUG-0420, docs/re/creature.md#creature-player-rules).
//
// In co-op one game decides what happens to the other player's creature: the host's game runs the NPCs, so an
// NPC's charge stuns the guest's puppet there; the guest's game runs its own avatar, so its charge stuns a proxy
// (an AI-less mirror of a host NPC). The game's rule lands on the wrong object and the player whose creature it is
// never gets it. This module is the one place where such a rule is carried to the creature it belongs to:
//
//   * stun (creature vt 0x94 = SporeCoop::CreatureStun 0xC02C70, the ability hit's effect kind 1 and the
//     counter of a charge): host: on a partner's puppet -> MSG_PLAYER_RULE kind 0 to that partner, its game
//     stuns its own avatar (BUG-0554); guest: on a proxy -> kind 1 to the host, the host stuns its NPC.
//   * flight (the attack node 0xD666B0 picks no melee ability against a creature in the air): host: a melee hit
//     (CreatureAttackTarget vt 0xB8 = 0xC02B40) on a puppet whose player is airborne carries no damage / stun to
//     the partner (BUG-0555).
//
// The predicates "is the player / the player's species" are answered for the partners in creature_hp.cpp
// (IsPlayerSpecies vt 0xD0, scoped to GetRelationship / CreatureSocialMode, BUG-0462); the list of the game's
// player checks and how the mod answers each is docs/re/creature.md#creature-player-rules.
#pragma once

#include <cstdint>

namespace player_rules {

// P1-20: Roar/Siren avatar check must test avatar-only bit 0x200 (not mLoco::IsPlayerOwned vt[0x58] = 0x300
// which also matches packmates 0x100 and wrongly spared War rival packmates).
inline bool roar_skip_by_avatar_flag(uint32_t creature_flags)
{
    return (creature_flags & 0x200u) != 0u;
}

// P1-20: Shared Roar / Siren Song target exclusion filter for Host roar_one and Guest siren_on_guest.
inline bool roar_should_skip_target(bool rivals_active, uint8_t caster, uint8_t target_owner, bool target_is_avatar,
                                    bool target_is_together_pack_or_home, bool allow_pvp)
{
    if (target_is_avatar)
        return true;
    if (!rivals_active)
        return target_is_together_pack_or_home;
    return target_owner != 255u && (target_owner == caster || !allow_pvp);
}

// VA-P1-29: Same-species skip in Roar/Siren must not spare War rival family/packmates in Creature Rivals.
inline bool roar_skip_by_same_species(bool rivals_active, uint8_t target_owner, bool allow_pvp,
                                      uint32_t roarer_sp, uint32_t target_sp)
{
    if (!roarer_sp || target_sp != roarer_sp)
        return false;
    return !(rivals_active && target_owner < 8u && allow_pvp);
}

// VA-P1-28: In Creature Rivals on Guest, resolve friendly status strictly by player ownership / alliance.
inline bool rivals_friendly_override(uint8_t my_id, uint8_t target_owner, bool allied)
{
    return target_owner == my_id ? true : allied;
}

// VA-P2-08: Match vanilla CreatureStage_CreatureObjContact thresholds (vel^2 > 25.0, dot(dir, vel) > 0, live victim,
// fruit or non-stick ornament with subtype != 6).
inline bool is_valid_throw_contact(uint32_t noun, uint32_t ornament_subtype, bool victim_dead,
                                   float vx, float vy, float vz, float dx, float dy, float dz)
{
    constexpr uint32_t kOrnamentNounId = 0x03A2511Eu;
    constexpr uint32_t kFruitNounId = 0x02C9CC91u;
    if (victim_dead)
        return false;
    const bool valid_noun = (noun == kFruitNounId) || (noun == kOrnamentNounId && ornament_subtype != 6u);
    if (!valid_noun)
        return false;
    const float vel_sq = vx * vx + vy * vy + vz * vz;
    const float dot = dx * vx + dy * vy + dz * vz;
    return vel_sq > 25.0f && dot > 0.0f;
}

// CC-21: EP1 CreatureAbilityHit Cone-Splash (0x00C20F29..0x00C20F71) skips a splash victim if:
//  (1) both attacker and victim have IsPlayerOwned() ((flags & 0x300) != 0),
//  (2) victim->GetPoliticalID() != primary_victim->GetPoliticalID() (pol == 2 iff (flags & 0x300) != 0), or
//  (3) victim->mpSpeciesProfile == attacker->mpSpeciesProfile.
// Direct War PvP cone-splash only targets War rivals that native Cone-Splash skipped, avoiding double-hits
// and avoiding any mutation of +0xB58 bit 0x100.
inline bool war_cone_splash_native_skipped(uint32_t att_flags, uint32_t primary_flags, uint32_t victim_flags,
                                           bool same_species_as_attacker)
{
    const bool att_pol2 = (att_flags & 0x300u) != 0u;
    const bool pri_pol2 = (primary_flags & 0x300u) != 0u;
    const bool vic_pol2 = (victim_flags & 0x300u) != 0u;
    return (att_pol2 && vic_pol2) || (vic_pol2 != pri_pol2) || same_species_as_attacker;
}

// CC-21: Return true when a Creature Rivals target owner should be protected from attacker_owner's attack/stun/spit.
// Preserved departed-player nests (254) are always protected; player-owned creatures (0..7) require War when
// attacker is player-owned.
inline bool rivals_target_protected(uint8_t att_owner, uint8_t vic_owner, bool allow_pvp)
{
    constexpr uint8_t kPreserved = 254u;
    constexpr uint8_t kMaxPl = 8u;
    if (vic_owner == kPreserved)
        return true;
    if (att_owner == kPreserved && vic_owner < kMaxPl)
        return true;
    if (att_owner < kMaxPl && vic_owner < kMaxPl)
        return (att_owner == vic_owner) || !allow_pvp;
    return false;
}

// CC-23: Receiver-side auto-release fallback after K_DROP when K_PUT never arrives (e.g. fruit eaten or object
// destroyed/unloaded within < 0.1 s).
inline bool carry_auto_release_due(bool held, bool dropped, double now, double dropped_at, double timeout_s = 0.5)
{
    return held && dropped && (now - dropped_at) >= timeout_s;
}

} // namespace player_rules

#ifndef PLAYER_RULES_PURE_HELPERS_ONLY

#include <functional>
#include <string>

#include "net/protocol.h"
#include "net/session.h"
#include "sporekit.h"

namespace player_rules {

struct Ctx {
    net::Session* sess = nullptr;
    std::function<void*(uint8_t id)> puppet_of; // the creature of player id in this game (host: a guest's puppet)
    // BUG-0426 class (L1): player id's Creature puppet only while it is the live object made for it (listed, its serial,
    // this frame's world); a Cell cell, a Tribe marker, a freed or reused one: null
    std::function<void*(uint8_t id)> puppet_live;
    std::function<bool(uint8_t id)> airborne;   // player id's latest state says its creature is in the air (PF_JUMPING)
};

void init(const SkHost* host, SkMod* mod, Ctx ctx);
void on_message(uint8_t type, uint8_t from, net::Reader& r); // MSG_PLAYER_RULE
std::string status();
void tick(double now); // once a frame: the host's drama UFOs to the guests, their mirrors on a guest (BUG-0558)
bool air_hit_now(); // host: inside a melee hit on an airborne partner's puppet: carry no damage to the partner (BUG-0555)
uint32_t hit_ability_type(); // the ability type (+8) of the creature ability hit running now, 0 none (BUG-0555)
void* hit_attacker();        // P1-18: the attacker of the CreatureAttackTarget call running now, or nullptr
// guest, MSG_DAMAGE: the hit of a melee ability from an NPC 1 m or more away while the own creature is in the air (BUG-0555)
bool guest_drops_air_hit(void* avatar, void* attacker, uint32_t ability);
// BUG-1282: host: its game started a meteor strike or a rain storm (drama.cpp): K_DRAMA to every guest
void drama_out(uint8_t kind);
// guest: the host's build relays its drama events (npc 1.2 or newer: 0.7.16, net/compat.h kNpcMinorWorldEvents); asked once a second
bool host_sends_drama();
// BUG-1658: true while inside CreatureStage_CreatureObjContact (0x00D3A0D0) for a locally thrown rock/stick/fruit
bool in_throw_contact();
// BUG-1650 / BUG-1659: guest sends a pack command (cPosseSimulator_Relay) to Host for Guest's recruited pack
void send_pack_cmd(uint32_t lo, uint32_t hi, uint16_t target_npc = 0xFFFF, uint8_t target_player = 0xFF);

} // namespace player_rules

#endif // PLAYER_RULES_PURE_HELPERS_ONLY
