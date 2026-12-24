// Our objects never go into a save (AGENTS.md 2, BUG-0020, docs/re/creature.md#creature-save-strip).
//
// Every save of the game writes the world through the generic COM serializer: the roots (the noun
// manager's list of every live noun, the simulator subsystems) and then everything they refer to,
// each reference through COMSerializer::Write 0x6A05F0. The hook writes a null reference instead for
// objects of ours (partners' puppets, NPC proxies, the herds made for them), so they are never
// queued and never written; the world itself is not touched (nothing to restore after the save). A
// null entry in the noun list is skipped on load (cGameNounManager::Read 0xB1FBD0).
#pragma once

#include <cstddef>
#include <cstdint>

namespace savestrip {

constexpr uint32_t kCreatureResType = 0x2B978C46u;
constexpr uint32_t kVehicleResType  = 0x24682294u;
constexpr uint32_t kBuildingResType = 0x2399BE55u;
constexpr uint32_t kCellResType     = 0x3D97A8E4u;

// Resource types that may hold session-ephemeral species/design line keys in raw dword arrays or event logs.
// Includes Cell (0x3D97A8E4) so Cell avatar keys are rewritten alongside Creature/Vehicle/Building keys.
inline bool is_line_key_type(uint32_t t)
{
    return t == kCreatureResType || t == kVehicleResType || t == kBuildingResType || t == kCellResType;
}

// In-place null/predicate compaction for eastl::vector<T*> buffers (e.g. cHerd::mHerd +0x40..+0x44).
// Preserves pointer order and capacity, zeroes trailing slots, updates `end`, and returns removed count.
template <typename ShouldStripFn>
inline size_t compact_ptr_span(void** begin, void**& end, ShouldStripFn&& should_strip)
{
    if (!begin || !end || end <= begin)
        return 0;
    void** w = begin;
    size_t removed = 0;
    for (void** p = begin; p != end; ++p) {
        if (should_strip(*p)) {
            removed++;
        } else {
            *w++ = *p;
        }
    }
    for (void** p = w; p != end; ++p)
        *p = nullptr;
    end = w;
    return removed;
}

} // namespace savestrip

#ifndef SAVESTRIP_PURE_HELPERS_ONLY

#include <string>

#include "sporekit.h"

namespace savestrip {

bool init(const SkHost* host, SkMod* mod);
void tick(); // once per frame, on the main thread
// a mode's predicate: `obj` (a live game noun, `noun` its GetNounID) is one of ours and must not
// be saved. Asked once per save for every noun of the noun manager.
using Filter = bool (*)(void* obj, uint32_t noun);
void add_filter(Filter fn);
void set_enabled(bool on); // `coop.savestrip 0|1` (tests: 0 = the old behaviour)
bool enabled();
std::string status();
// BUG-0357: `f` runs when a save starts writing the world (main thread, once per serializer and
// frame), whether or not the strip is on: world.cpp notes where a Space save was really written
// (a save is posted as a message and written frames later).
void set_write_watch(void (*f)());
// BUG-0470: `start` runs when a save starts writing the world while the strip is on (main thread,
// before any object record is written), `end` on the next frame (the save is written within one
// frame): a mode takes its objects out of the lists that hold them and puts them back.
void add_save_hooks(void (*start)(), void (*end)());

// BUG-1315: every ResourceKey the game writes into a save stream goes through Stream_WriteResourceKey 0xAE2DC0 (the
// attribute writer of every key field of every class, and the direct writers). While a save of the world is written
// (main thread: from SaveGame's start, or from the save's first object reference, to the end of that frame) each key is
// offered to the filters: `key` is {instance, type, group}; a filter that rewrites it returns true and the save gets
// the new key (memory is not touched). The species line's filter writes the world's species for a guest's line key
// (the owner decision of 2026-11-18: the host's save holds the host's species only), whatever object holds it.
using KeyFilter = bool (*)(uint32_t key[3]);
void add_key_filter(KeyFilter fn);
// SaveGame 0xB29000 (BUG-1675: hooked directly in savestrip.cpp so every stage gets SaveGame
// stripping, store::after_save, and world::on_host_save even if Space symbols fail to resolve).
void world_save(bool begin);
bool save_game_hooked();
void add_save_game_hooks(void (*before)(), void (*after)(bool wrote));

} // namespace savestrip

#endif // SAVESTRIP_PURE_HELPERS_ONLY
