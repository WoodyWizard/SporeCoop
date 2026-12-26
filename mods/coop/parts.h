// The creature parts the players have collected, shared by the party (BUG-0401,
// docs/re/creations.md#creations-part-pickup).
//
// Rule (shared progress, docs/07-modes.md 7.1): the party has one set of collected parts, the union
// of what every player found. The host's game holds it: a part any player finds is unlocked in the
// host's game and then in every guest's game that plays the host's world. Nothing is ever locked.
#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#ifndef PARTS_PORTABLE_ONLY
#include <functional>
#include <string>

#include "net/session.h"
#include "sporekit.h"
#endif

namespace parts {

using Key = std::pair<uint32_t, uint32_t>; // the item's key as the game passes it (lo, hi)

// Audit #316 #8: exact 12-entry Cell part slot -> Creature twin part mapping verified against EP1
// TranslateCellToCreature (0x00E83910), gVerbTable (0x01485FE8..0x01486048), and 0x01483DD8.
constexpr uint32_t kCreaturePartGroup = 0x40626000u;
struct CellCreatureTwin {
    uint8_t cell_slot;
    uint32_t creature_part;
};
inline constexpr CellCreatureTwin kCellCreatureTwins[12] = {
    {11, 0x02B3EDDBu}, // Eyes twin 1
    {11, 0x7E262CF0u}, // Eyes twin 2
    {11, 0xBE830BDEu}, // Eyes twin 3
    {6,  0x4908E576u}, // Electric
    {5,  0xB70894B6u}, // Poison
    {7,  0xC5744537u}, // Spike
    {8,  0x1610AD94u}, // Cilia
    {10, 0x30E66572u}, // Jet
    {9,  0xDEF1C7FFu}, // Flagella
    {4,  0x32AC9620u}, // Proboscis
    {2,  0xFE534766u}, // Jaw
    {3,  0x3A3C49A5u}, // Filter Mouth
};

// Pure helper: partition the 12 Cell->Creature twin parts into keys to unlock vs lock for a given Cell parts_mask.
inline void partition_cell_creature_twins(uint32_t cell_parts_mask, std::vector<Key>& out_unlock,
                                          std::vector<Key>& out_lock)
{
    out_unlock.clear();
    out_lock.clear();
    for (const auto& t : kCellCreatureTwins) {
        if (cell_parts_mask & (1u << t.cell_slot))
            out_unlock.push_back({t.creature_part, kCreaturePartGroup});
        else
            out_lock.push_back({t.creature_part, kCreaturePartGroup});
    }
}

// Pure helper: native Cell->Creature leftover DNA carryover (EP1 0x00E6114F..0x00E61166: editor_budget + 50).
inline int cell_carryover_dna(int editor_budget)
{
    return std::max(0, editor_budget) + 50;
}

// Pure helper: decide whether parts.cpp should apply non-Rivals Cell->Creature carryover DNA (allows both
// raising and lowering DNA when own_progress is active so a Guest with less leftover DNA than Host does not
// inherit Host's surplus). Cell Rivals carryover is owned exclusively by cell_rivals.cpp.
inline bool should_apply_cell_carryover_dna(bool cell_rivals_on, bool own_progress_on, int brain_level,
                                            float cur_dna, int raw_target_dna, float& out_target)
{
    out_target = cur_dna;
    if (cell_rivals_on || !own_progress_on || brain_level != 0 || raw_target_dna <= 0)
        return false;
    float clamped = (float)std::clamp(raw_target_dna, 50, 500);
    float diff = clamped - cur_dna;
    if (diff < 0.f)
        diff = -diff;
    if (!(diff > 0.5f))
        return false;
    out_target = clamped;
    return true;
}

// CORE-11: In non-Rivals Own Progress (all.shared_dna == 2), skip syncing Host Creature parts on Guest
// (matching apply_cell_carryover_task, which isolates Guest's Cell->Creature twins).
inline bool should_sync_guest_creature_parts(bool block_shared_parts, bool own_progress_on)
{
    return !block_shared_parts && !own_progress_on;
}

// CORE-11: Clear stale Cell->Creature carryover on switches to Menu/Tribe/Civ/Space/Scenario or to a
// different Creature world, while keeping it across kCell -> kEditor -> kLoad -> kCreature graduation
// of the same world.
inline bool should_clear_cell_carryover(uint32_t mode, uint32_t carry_world, uint32_t cur_world)
{
    if (mode == 0u || mode == 0x01654C00u || mode == 0x00DBDBA1u || mode == 0x00DBDBA0u || mode == 0x01654C10u)
        return false;
    if (mode == 0x01654C01u)
        return carry_world != 0u && cur_world != 0u && cur_world != carry_world;
    return true;
}

#ifndef PARTS_PORTABLE_ONLY
struct Ctx {
    net::Session* sess = nullptr;
    std::function<void*()> items;              // the cPlayer's collected parts (cCollectableItems), or null
    std::function<bool()> guest_in_host_world; // guest: the host's world is the one this game plays
    std::function<uint32_t()> world;           // this game's world id (the save's CRC, 0 = unknown)
    std::function<void(const std::string&)> feed;
    // BUG-0467: the Cell stage's part states (cCellSerializableData +0x34, 13 ints: 0 locked, 1
    // unlocked, 2 collected and not seen in the editor yet), null outside a live Cell game
    std::function<int*()> cell_parts;
};

void init(const SkHost* host, SkMod* mod, const Ctx& ctx);
void tick(double now); // every frame
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_session_end();
void snapshot_cell_transition(); // Audit #316 #8: capture Guest Cell parts_mask & leftover DNA before leaving Cell

// over the unlockable items (the map at +0x1490 and, BUG-0441, the item states +0x4D04: the parts a
// live Cell -> Creature start added): how many are unlocked (IsUnlocked, the palette's own check), an
// order-free hash of their keys (the trace's parts= field), and optionally the locked / unlocked keys.
// items: a cCollectableItems (an editor request's), default the cPlayer's.
bool census(int& unlocked, uint32_t& hash, int& unlockable, std::vector<Key>* locked = nullptr,
            std::vector<Key>* unlocked_keys = nullptr, void* items = nullptr);
// tests: the game's own "a part was found" (a skeleton's reward): cCreatureModeStrategy's message
// 0x5371F11 {avatar, 0, level}. Outside the frame (it shows the goal card). Unlocked count after.
int find_part(int level);
// WP-R3 (BUG-1547): unlock a single Creature part key (cost 0) for Creature Rivals draft picks
bool unlock_key(Key k);
std::string status();
// tests (BUG-0467): the game's own "a Cell part token was collected" (0xE5D7B0) for part i, outside
// the frame; the part states as a 13-digit string
std::string cell_debug(const std::vector<std::string>& args);
// tests: "keys" the unlocked unlockable keys, "states" every state entry (key=state, u = IsUnlocked)
std::string dump(const std::string& what);
#endif

} // namespace parts
