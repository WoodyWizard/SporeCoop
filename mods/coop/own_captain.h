// BUG-1475 (#217 a, WP-K1 of docs/plan-0.7.17.md): a guest's own captain on its own game in Space (own_captain.cpp;
// the rules captain::own_step in captain_logic.h; docs/re/space.md#space-own-captain). Switch space.own_captain.
#pragma once

#include <cstdint>
#include <string>

#ifndef OWN_CAPTAIN_PORTABLE_ONLY
#include "creations.h"
#include "net/session.h"
#include "sporekit.h"
#endif

namespace own_captain {

inline constexpr bool is_ephemeral_captain_inst(uint32_t inst)
{
    uint32_t hi = inst & 0xFF000000u;
    return hi == 0x7A000000u || hi == 0x7B000000u || hi == 0x7C000000u || hi == 0x7D000000u;
}

// Decide whether cEmpire::mCaptainKey should be restored during save_start() or on_session_end().
// In Space Together, always restore non-ephemeral world captain orig_inst when cur_inst == mine_inst
// (or whenever cur_inst is ephemeral). In unified Space Rivals, keep non-ephemeral own captains,
// but ALWAYS restore ephemeral (0x7A..0x7D) captain keys to real_own_inst (or orig_inst fallback)
// so session-ephemeral packages never bake into .spo saves or unmount live under cEmpire+0xC4.
inline constexpr bool should_restore_captain_on_save_or_end(bool is_spacerivals, bool is_space_other,
                                                            uint32_t cur_inst, uint32_t mine_inst,
                                                            uint32_t orig_inst, uint32_t real_own_inst,
                                                            uint32_t& out_inst)
{
    out_inst = 0;
    const bool cur_eph = is_ephemeral_captain_inst(cur_inst);
    const bool orig_ok = orig_inst != 0 && !is_ephemeral_captain_inst(orig_inst);
    const bool real_ok = real_own_inst != 0 && !is_ephemeral_captain_inst(real_own_inst);
    if (is_space_other) {
        if (cur_eph && real_ok) {
            out_inst = real_own_inst;
            return true;
        }
        return false;
    }
    if (is_spacerivals) {
        if (!cur_eph)
            return false;
        if (real_ok) {
            out_inst = real_own_inst;
            return true;
        }
        if (orig_ok) {
            out_inst = orig_inst;
            return true;
        }
        return false;
    }
    if (mine_inst != 0 && cur_inst == mine_inst) {
        if (orig_ok) {
            out_inst = orig_inst;
            return true;
        }
        if (cur_eph && real_ok) {
            out_inst = real_own_inst;
            return true;
        }
        return false;
    }
    if (cur_eph) {
        if (orig_ok) {
            out_inst = orig_inst;
            return true;
        }
        if (real_ok) {
            out_inst = real_own_inst;
            return true;
        }
    }
    return false;
}

// Space modes across which own_captain state (g_epoch, g_world, g_orig, g_mine) must be preserved
// so visiting the Space Captain Outfitter or an adventure never wipes g_orig before adoption runs.
inline constexpr bool mode_keeps_captain_state(uint32_t mode)
{
    return mode == 0x01654C05u || mode == 0x00DBDBA1u || mode == 0x01654C06u || mode == 0x01654C10u;
}

// Eligibility for captain::own_step(): allow kAdopt after a Space Captain Outfitter edit even when
// want==0 and mine==0 (e.g. creature.mode host or no lobby pick), as long as cur is not Host's captain.
inline constexpr bool is_adopt_or_set_eligible(uint32_t want_i, uint32_t mine_i, bool orig_read,
                                               uint32_t cur_world_i, uint32_t orig_i, bool cur_is_host_cap)
{
    return want_i != 0 || mine_i != 0 ||
           (orig_read && cur_world_i != 0 && cur_world_i != orig_i && !cur_is_host_cap);
}

// Track live Host Space Outfitter updates pushed to Guest as the new world captain instead of adopting them.
inline constexpr bool should_track_host_captain_update(bool adopted, bool orig_read, uint32_t cur_world_i,
                                                       uint32_t orig_i, bool cur_is_host_cap)
{
    return !adopted && orig_read && cur_is_host_cap && cur_world_i != 0 && cur_world_i != orig_i;
}

// A per-world saved captain note (worlds.ini [captain]) always restores Guest's edited captain
// regardless of creature.mode or lobby creature selection.
inline constexpr bool note_overrides_mode_gates(uint32_t note) { return note != 0; }

#ifndef OWN_CAPTAIN_PORTABLE_ONLY
void init(const SkHost* host, SkMod* mod, net::Session* sess);
void tick(double now); // every frame, main thread (it acts twice a second)
creations::Key real_own_captain_for_shadow(const creations::Key& k);
creations::Key current_captain();
bool pick_captain(const creations::Key& key, std::string* err = nullptr);
std::string status();
#endif

} // namespace own_captain
