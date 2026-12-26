// The game's random world events (Drama Manager: the visiting UFO, meteors, the sea monster, ...)
// in a session: a guest's own game does not start the ones that belong to the host's world
// (BUG-0486, BUG-0465; docs/re/creature.md#creature-drama-events).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "net/session.h"
#include "sporekit.h"

namespace drama {

void init(const SkHost* host, SkMod* mod, const net::Session* sess);
// coop.drama [start <kind> | mask <hex>]: the events seen, started and refused
std::string debug(const std::vector<std::string>& args);
// WP-K (BUG-1305 tests): the mate the game's drama manager picked near the nest (null: none)
void* mate();
// BUG-0736: a guest's own Summon Flock (event kind 8) is the host's to make
extern bool g_flock_relay;
// host: queue the game's summon event outside Present() with a partner's puppet as the avatar (false: rejected before queue)
bool summon_for(void* puppet, uint8_t owner = 0, std::function<void(bool)> on_done = {});
// BUG-1282: guest: the host started a meteor strike or a rain storm (player_rules K_DRAMA): the same kind starts here
void from_host(uint8_t kind);
// BUG-1985: true while a Creature-stage meteor strike event (kind 3) is actively running
bool meteor_active();
// VA-P2-11: true while cDramaManager::Update is running on this thread
bool in_update();

} // namespace drama
