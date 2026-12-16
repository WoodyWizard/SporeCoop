// Eggs at the creature stage's nests between players (BUG-0384, docs/re/creature.md#creature-nest-eggs).
#pragma once

#include <cstdint>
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
