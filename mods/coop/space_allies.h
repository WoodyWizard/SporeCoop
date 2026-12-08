#pragma once
// Pure portable Space allies/colonies helpers (safe to include from host unit tests)
// plus narrow cross-TU runtime declarations between space_allies, space_map, and civ.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace spaceallies {

// High bit of space_map::CityMsg::to marks a Host->Guests partner colony layout broadcast
// on K_KEPT_COLONY (m.to = 0x80 | owner_id). Legacy peer kept-colony restores use m.to < 0x80
// (my_id in 0..7), so older clients safely ignore partner broadcasts with zero wire version bump.
inline constexpr uint8_t kPartnerCityBroadcastFlag = 0x80u;
inline constexpr uint8_t kPartnerCityOwnerMask = 0x7Fu;

inline constexpr uint8_t encode_partner_city_to(uint8_t owner_id)
{
    return (uint8_t)(kPartnerCityBroadcastFlag | (owner_id & kPartnerCityOwnerMask));
}

inline constexpr bool is_partner_city_broadcast(uint8_t to, uint8_t& owner_out)
{
    if ((to & kPartnerCityBroadcastFlag) == 0)
        return false;
    owner_out = (uint8_t)(to & kPartnerCityOwnerMask);
    return true;
}

// Pure decision helper for restore_planet: whether civ[0..civ_before) on a mirrored host planet
// should be restored back to local player's political ID. Checking kept_host_home directly avoids
// leaving civ[0] stamped with a dead mirror ID when Rivals -> Allies switches mid-session.
inline constexpr bool should_restore_host_home_civ(bool kept_host_home, uint8_t mirror_id, bool relinquished_now,
                                                   size_t civ_before)
{
    return civ_before > 0 && (kept_host_home || (mirror_id == 0 && relinquished_now));
}

// Pure decision helper for restore_planet: only re-stamp loaded cPlanet political ID when the
// planet was originally owned by local player (never call SetPoliticalID(0xFFFFFFFFu), which runs
// ConvertPlanetOwner and corrupts star+0x54 and civ[0]+0x14).
inline constexpr bool restore_planet_pol_needed(bool own) { return own; }

// Runtime cross-TU notifications implemented in mods/coop/space_allies.cpp.
void on_partner_cities_updated(uint8_t owner, uint32_t planet);
std::string apply_shared_colony_cities(uint32_t planet, const std::vector<uint8_t>& blob);

} // namespace spaceallies

namespace spacemap {

// Implemented in mods/coop/space_map.cpp.
const std::vector<uint8_t>* partner_city_blob(uint8_t owner, uint32_t planet);
void sync_colony_cities_now(uint32_t edited_planet = 0);

} // namespace spacemap

namespace civ {

// Implemented in mods/coop/civ.cpp: clears held Space planner diffs once the target planet's
// city blob was persisted off-planet into cPlanetRecord.
void note_space_planet_persisted(uint8_t sender, uint32_t planet);

} // namespace civ
