// Rivals mode (docs/09-coop-design.md, Space 0.7 feature 10; game knowledge docs/re/space.md 11).
// A host option: every player is an empire of its own, with its own budget, and relations between
// the players (ally / neutral / war). Players at war damage each other's ships. The state lives in
// space_ext.h (`spaceext::rivals()`, `spaceext::relation(a, b)`); this file owns it.
#pragma once

#include <cstdint>
#include <tuple>
#include <vector>

namespace spaceext {
enum class Relation : uint8_t;
}

namespace rivalry {

// squadron.cpp's TakeDamage hook, for every hit while in space: `ufo` is the target cGameDataUFO,
// `attacker` the attacking cGameDataUFO (or null). True = the hit was ours on the ship of a player
// we are at war with: it is sent to that player (who applies it to its own ship) and the hook
// must not call the game on the puppet.
bool on_hit(void* ufo, void* attacker, float dmg, int type, const float* dir);

// true when rivals mode is on and this game's player is at war with player `id` (BUG-1032: the
// host's own NPC ships and that player's ship then hit each other)
bool at_war(uint8_t id);

// BUG-1414 (audit SPC-2): a guest whose switch to Allies is not merged yet (it was outside Space at the switch): its own
// budget is still in its game, shared.cpp holds the host's Space money totals until the merge's correction went out
// (false on the host and with `coop.fix space.merge_hold_totals off`; each true answer is counted as a held total)
bool merge_pending();

// BUG-1625: true once Space Rivals initial budget split / K_SET sync has settled for the local player
// (gates guest Civ -> Space draft cash payouts so K_SET cannot overwrite them back to the pre-payout split).
bool budget_known();

// WP-R1 (BUG-0794): synchronize Space rivals mode and player relations from the unified rivals module when in Space.
void sync_from_rivals(bool space_rivals, const std::vector<std::tuple<uint8_t, uint8_t, spaceext::Relation>>& rels);

} // namespace rivalry
