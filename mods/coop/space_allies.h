#pragma once
// Pure portable Space allies/colonies helpers (safe to include from host unit tests)
// plus narrow cross-TU runtime declarations between space_allies, space_map, and civ.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "wire/space_map.h"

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

// Pass 3 (SGA-03): Never let mirror restore_star / restore_planet overwrite or free cCivData of a
// rival star/planet that the local player has conquered (cur_star_owner == my_pol != snap_star_owner).
inline constexpr bool should_skip_mirror_restore_for_owner(bool own_star_mirror, uint32_t cur_star_owner,
                                                           uint32_t snap_star_owner, uint32_t my_pol)
{
    return !own_star_mirror && my_pol != 0u && my_pol != 0xFFFFFFFFu && cur_star_owner == my_pol &&
           snap_star_owner != my_pol;
}

// Pure decision helper for space_map kept_tick(): wait up to wait_until while any planet in K_KEPT
// is still waiting for its K_KEPT_COLONY city blob to finish arriving before calling colonize_own().
inline constexpr bool should_wait_for_kept_cities(bool cities_on, bool any_missing_blob, double now, double wait_until)
{
    return cities_on && any_missing_blob && now < wait_until;
}

// Pure decision helper for space_map kept_tick(): drain late-arriving K_KEPT_COLONY blobs only after
// K_KEPT restore has completed for the current world (so normal K_KEPT_COLONY-before-K_KEPT ordering
// never drops blobs before colonize_own() creates the guest's cCivData).
inline constexpr bool should_drain_late_kept_cities(bool restore_on, bool has_restore_cities, bool cities_on,
                                                    bool in_space, bool from_host_world, bool restore_done_this_world,
                                                    bool emig_in_progress, bool own_save)
{
    return !restore_on && has_restore_cities && cities_on && in_space && from_host_world && restore_done_this_world &&
           !emig_in_progress && !own_save;
}

// Pure decision helper for space_allies cities_apply_into() / add_planet(): true only when a cCityData
// entry has a non-finite or near-zero position or quaternion (never clobber valid real city poses).
inline bool city_pose_needs_sanitize(float x, float y, float z, float qx, float qy, float qz, float qw)
{
    float p2 = x * x + y * y + z * z;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(p2) || p2 < 1.0f)
        return true;
    float q2 = qx * qx + qy * qy + qz * qz + qw * qw;
    return !std::isfinite(qx) || !std::isfinite(qy) || !std::isfinite(qz) || !std::isfinite(qw) ||
           !std::isfinite(q2) || q2 < 0.01f;
}

// Pure decision helper for space_allies apply()/add_planet(): reapply partner city blob whenever
// its hash changed or the mirrored planet's cCivData currently has 0 cities (e.g. T0 planets).
inline constexpr bool should_reapply_partner_cities(uint32_t blob_hash, uint32_t applied_hash, size_t existing_cities)
{
    return blob_hash != 0 && (blob_hash != applied_hash || existing_cities == 0);
}

// BUG-1635: keep allied partner mirror empires from falling into bad/hostile relations or being chosen
// as targets of third-party AI combat/capture missions (or emitting false mirror eco-disaster events).
inline constexpr bool should_boost_ally_score(bool fix, bool is_ally, float score)
{
    return fix && is_ally && (!std::isfinite(score) || score < 60.0f);
}

inline constexpr bool should_block_ally_mission(bool fix, bool is_raid, bool is_adv, bool rivals, bool is_event,
                                                uint32_t giver_pol, uint32_t target_pol, uint32_t my_pol,
                                                bool giver_is_ally_mirror, bool target_is_ally_mirror)
{
    if (!fix || is_raid || is_adv)
        return false;
    // BUG-1635 / BUG-1646: never allow synthetic partner mirror empires to originate missions or events
    // (prevents local mirror pol ID leaks over K_MISSION_CLAIM / K_MISSION and false eco-disaster alerts).
    if (giver_is_ally_mirror)
        return true;
    if (rivals)
        return false;
    if (!is_event && target_is_ally_mirror && giver_pol != 0 && giver_pol != 0xFFFFFFFFu &&
        giver_pol != target_pol && giver_pol != my_pol)
        return true; // block AI empires from assigning war/capture quests targeting an allied partner's colonies
    return false;
}

// Pure decision helper for live Space Together same-planet colony pod relay (K_PLACE_COLONY):
// broadcast only when the local player places a colony in Space Together (not Rivals) on a valid planet position.
inline bool should_relay_live_colony_place(bool fix, bool applying, bool connected, bool in_space, bool rivals,
                                           bool space_rivals, int ctx, uint32_t planet_id, float x, float y, float z)
{
    if (!fix || applying || !connected || !in_space || rivals || space_rivals || ctx != 0 || planet_id == 0)
        return false;
    float p2 = x * x + y * y + z * z;
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(p2) && p2 >= 1.0f;
}

// Pure decision helper for receiving K_PLACE_COLONY in Space Together:
// replay the native drop pod ONLY when landed on the exact same planet, the star is unowned, ours, or an unlanded
// partner mirror (never steal an unrelated NPC star), and there is not already a live city at the drop point.
inline constexpr bool should_apply_live_colony_drop(bool fix, bool in_space, bool rivals, bool space_rivals, int ctx,
                                                    uint32_t active_planet, uint32_t msg_planet, uint32_t star_owner,
                                                    uint32_t my_pol, bool owner_is_mirror, bool on_mirror_planet,
                                                    bool has_city_near)
{
    if (!fix || !in_space || rivals || space_rivals || ctx != 0 || msg_planet == 0 || active_planet != msg_planet)
        return false;
    if (has_city_near)
        return false;
    if (star_owner == 0xFFFFFFFFu || star_owner == my_pol)
        return true;
    return owner_is_mirror && !on_mirror_planet;
}

// Pure decision helper for take_npc_star() during kept-colony restore:
// allow taking over an NPC-owned star ONLY when the NPC has no other colonized (tech 5) planets on that star
// outside the guest's restore list (prevents stealing an NPC's unrelated colonies when the NPC expanded into the star).
inline constexpr bool should_allow_npc_star_takeover(size_t other_npc_tech5_planets)
{
    return other_npc_tech5_planets == 0;
}

// P2-11: Shrink a cPlanetCivData +0x3C cCityData* pointer array cleanly by freeing each
// truncated tail element before clearing its slot.
template <class FreeFn>
inline size_t shrink_city_ptrs(void** begin, size_t cur_count, size_t want_count, FreeFn&& free_fn)
{
    if (!begin || want_count >= cur_count)
        return cur_count;
    for (size_t i = want_count; i < cur_count; i++) {
        free_fn(begin[i]);
        begin[i] = nullptr;
    }
    return want_count;
}

// Pass 2 (#302 #6) + Pass 3 (PRB-02 / SGA-32): Extended city blob v2 carrying cCityData::mSummary[14]
// (+0x60..+0x7B) and cCityData::mOrnaments (+0x90, 0x34-byte POD entries) alongside the v1 City list.
// Gated on all connected peers supporting net::Family::space >= 1.13 (kCitiesV2SpaceMinor).
// When use_v2 == true, always emits v2 even with empty ornaments/mSummary so receivers clear stale extras;
// when use_v2 == false (any connected peer <= 1.12), emits legacy v1 for full v0.8.11 compatibility.
inline constexpr uint16_t kCitiesV2SpaceMinor = 13;
inline constexpr size_t kCitySummaryCount = 14;
inline constexpr size_t kCityOrnamentBytes = 0x34;
inline constexpr size_t kCityOrnamentMax = 64;

struct CityExtra {
    std::array<uint16_t, kCitySummaryCount> summary{};
    std::vector<std::array<uint8_t, kCityOrnamentBytes>> ornaments;
    bool operator==(const CityExtra&) const = default;
    bool has_data() const
    {
        if (!ornaments.empty())
            return true;
        for (uint16_t v : summary)
            if (v != 0)
                return true;
        return false;
    }
};

inline std::vector<uint8_t> put_cities_v2(const std::vector<wire::space_map::City>& cities,
                                          const std::vector<CityExtra>& extras, bool use_v2 = true)
{
    std::vector<uint8_t> v1 = wire::space_map::put_cities(cities);
    if (!use_v2 || v1.empty())
        return v1;
    size_t count = std::min(cities.size(), wire::space_map::kCityMax);
    net::Writer w;
    w.u8(2); // v2 container: v1 payload followed by per-city mSummary[14] + mOrnaments
    w.u32((uint32_t)v1.size());
    w.raw(v1.data(), v1.size());
    for (size_t i = 0; i < count; i++) {
        const CityExtra empty_extra{};
        const CityExtra& ex = i < extras.size() ? extras[i] : empty_extra;
        for (size_t s = 0; s < kCitySummaryCount; s++)
            w.u16(ex.summary[s]);
        size_t n_orn = std::min(ex.ornaments.size(), kCityOrnamentMax);
        w.u16((uint16_t)n_orn);
        for (size_t j = 0; j < n_orn; j++)
            w.raw(ex.ornaments[j].data(), kCityOrnamentBytes);
    }
    if (w.data.size() > wire::space_map::kBlobMax)
        return v1;
    return w.data;
}

inline bool get_cities_v2(const std::vector<uint8_t>& blob, std::vector<wire::space_map::City>& cities,
                          std::vector<CityExtra>& extras, bool* out_is_v2 = nullptr)
{
    cities.clear();
    extras.clear();
    if (out_is_v2)
        *out_is_v2 = false;
    if (blob.empty())
        return false;
    if (blob[0] == 1)
        return wire::space_map::get_cities(blob, cities);
    if (blob[0] != 2)
        return false;
    net::Reader r(blob.data(), blob.size());
    if (r.u8() != 2)
        return false;
    uint32_t v1_len = r.u32();
    if (!r.ok() || v1_len == 0 || v1_len > r.left() || v1_len > wire::space_map::kBlobMax)
        return false;
    std::vector<uint8_t> v1(v1_len);
    std::memcpy(v1.data(), r.cur(), v1_len);
    r.skip(v1_len);
    if (!r.ok() || !wire::space_map::get_cities(v1, cities)) {
        cities.clear();
        return false;
    }
    extras.resize(cities.size());
    for (size_t i = 0; i < cities.size(); i++) {
        for (size_t s = 0; s < kCitySummaryCount; s++)
            extras[i].summary[s] = r.u16();
        uint16_t n_orn = r.u16();
        if (!r.ok() || n_orn > kCityOrnamentMax || (size_t)n_orn * kCityOrnamentBytes > r.left()) {
            cities.clear();
            extras.clear();
            return false;
        }
        extras[i].ornaments.resize(n_orn);
        for (size_t j = 0; j < n_orn; j++) {
            std::memcpy(extras[i].ornaments[j].data(), r.cur(), kCityOrnamentBytes);
            r.skip(kCityOrnamentBytes);
        }
        if (!r.ok()) {
            cities.clear();
            extras.clear();
            return false;
        }
    }
    if (!r.ok() || r.left() != 0) {
        cities.clear();
        extras.clear();
        return false;
    }
    if (out_is_v2)
        *out_is_v2 = true;
    return true;
}

// Strip v2 city container down to its embedded v1 payload when relaying to a legacy (space <= 1.12) peer.
inline std::vector<uint8_t> downgrade_cities_to_v1(const std::vector<uint8_t>& blob)
{
    if (blob.size() < 6 || blob[0] != 2)
        return blob;
    uint32_t v1_len = 0;
    std::memcpy(&v1_len, blob.data() + 1, 4);
    if (v1_len == 0 || (size_t)v1_len > blob.size() - 5u || v1_len > wire::space_map::kBlobMax)
        return blob;
    return std::vector<uint8_t>(blob.begin() + 5, blob.begin() + 5 + v1_len);
}

// Runtime cross-TU notifications implemented in mods/coop/space_allies.cpp.
void free_city_data(void* c);
void on_partner_cities_updated(uint8_t owner, uint32_t planet);
// Pass 3 (SGA-03): Detach a conquered rival mirror star and its planets from mirror tables without
// restoring star/planet fields or freeing the winner's conquered cCivData.
void release_captured_mirror_star(uint32_t star_id, uint32_t new_pol);
// Pass 3 (PRB-02): True when all connected peers support net::Family::space >= 1.13 (v2 city blobs).
bool all_peers_support_cities_v2();
bool peer_supports_cities_v2(uint8_t peer_id);
std::string apply_shared_colony_cities(uint32_t planet, const std::vector<uint8_t>& blob);
bool is_ally_mirror_pol(uint32_t pol);
int owner_of_pol(uint32_t pol);
// BUG-1730: local mirror empire political ID for remote player `player_id`, or 0xFFFFFFFFu if none.
uint32_t mirror_pol_of(uint8_t player_id);
// BUG-1645: true when the local player has an active native pirate raid on `planet_id` (not a mirror colony).
bool own_raid_active_on(uint32_t planet_id);
// Pass 2 (#302 #12): true when the local player is landed on a partner's mirrored colony planet.
bool on_mirror_planet();
// Registers a predicate checking whether a delegated Guest Armada wave is active on `planet_id`
// so helper_raids() preserves it without depending directly on space_contracts.
void set_armada_planet_guard(bool (*fn)(uint32_t));

} // namespace spaceallies

namespace spacemap {

struct KeptMirrorInfo {
    std::string name;
    uint8_t id = 0xFF;
    bool restoring = false;
    std::vector<uint32_t> planets;
};

// Implemented in mods/coop/space_map.cpp.
const std::vector<uint8_t>* partner_city_blob(uint8_t owner, uint32_t planet);
const std::vector<uint8_t>* partner_city_blob_by_name(const std::string& name, uint32_t planet);
std::vector<KeptMirrorInfo> host_kept_colonies();
void sync_colony_cities_now(uint32_t edited_planet = 0);

} // namespace spacemap

namespace civ {

// Implemented in mods/coop/civ.cpp: clears held Space planner diffs once the target planet's
// city blob was persisted off-planet into cPlanetRecord.
void note_space_planet_persisted(uint8_t sender, uint32_t planet);

} // namespace civ
