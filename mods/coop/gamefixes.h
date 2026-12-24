// Workarounds for crashes of the game itself that co-op makes more likely (docs/stability-report.md).
#pragma once

#include <string>

#include "sporekit.h"

namespace gamefixes {

void init(const SkHost* host, SkMod* mod);
void shutdown(); // puts the original bytes back (hot reload)
std::string status();
// BUG-1073: the cinematic manager's enabled flag and the restores after loads (coop.cine); tests: set it as the
// game's own stage changes do (SetEnabled)
std::string cinematics_state();
std::string cinematics_set(bool on);
void frame(); // every frame: a one-time check of the save areas when the startup hook did not see the game's init
// tests (BUG-0270): the window manager `wm` gets a destroyed object as its modal window
std::string fake_dead_modal(void* wm);
std::string fake_dead_listed(void* wm); // tests (BUG-0956)
// Validate that a UTFWin::IWindow* (such as cWindowManager +0x82C modal) has a live executable vtable.
bool modal_alive(const void* w);
// tests (BUG-0310): the next citizen checked outside the Tribe mode gets +0xB54 = 0 (a cleaned-up one)
std::string arm_leave_walk();
// tests (BUG-0310): once armed, puts `citizen` through the guard in the first frame Tribe is left
bool leave_walk_tick(void* citizen);
bool leave_walk_armed(); // the stand-in is armed (the frame loop asks before walking the members)
// tests (BUG-0449): the next physics update gets a live body of kind 0 that no owner refers to and without an owner
std::string arm_physics_orphan();
std::string pools_report(); // tests (BUG-0719): the game's fixed pools' fill and the world's objects
// tests (BUG-0453): the next NPC whose attack animation plays has its target cleared (SetTarget(null), as the
// game does to every NPC aimed at a creature it destroys) right before its attack node ticks
std::string arm_attack_cut();
// tests (BUG-0582): the next spot lookup of a creature attack's attacker gets no record (as for a cell without one)
std::string arm_spot_cut();
// tests (BUG-0686): the ship model guard (BUG-0546) forgets the last known ship model (a session whose first ship
// is unknown: a Creature game has no own ship); also with no known default
std::string ufo_forget();
// tests (BUG-1363): the next n ship models asked for get a key no game has (a cache ship without its model)
std::string ufo_plant(unsigned n);
// BUG-0512: clears the stimuli of creature c whose sender is `sender` (or a sub-object of it), as the game's
// clear 0xBC9A60 does (masks, value, the sender released); returns how many
unsigned clear_stimuli_from(void* c, void* sender);
// BUG-0623: the one hook of cGameNounManager::DestroyInstance is gamefixes' (MinHook allows one per function: civ.cpp's
// own hook made the stale stimulus sender guard fail with MH_ERROR_ALREADY_CREATED since 0.7.5); other code listens
// here: fn(obj, return address of the game's call), called before the object is destroyed, on the caller's thread
using DestroyListener = void (*)(void* obj, uintptr_t ret);
void set_destroy_listener(DestroyListener fn);
// tests (BUG-0850): count the game's DestroyInstance calls of one object from now on (nullptr: stop); false: no hook
bool count_destroys(void* obj);
unsigned destroys_counted();
unsigned destroy_nulls(uintptr_t* from); // BUG-1325: destroys of a null object skipped (game.destroy_null), last caller
bool destroy_hooked(); // the DestroyInstance hook is in (game::listed keeps its frame's list exact through it)
// BUG-1616: whether EditorRigblock::Load missing-part runtime substitution guard is active
bool rigblock_part_guard_active();
// BUG-1800 (CORE-18): respect core.readable_cache switch in gamefixes::destroy_guard and modes::h_SimUpdate
void set_readable_cache_flag(const bool* enabled);
bool readable_cache_enabled();
// BUG-1821: true while App::cAppSystem::Update holds a frame-wide skg::ReadRegionScope on this thread
bool sim_readable_cache_active();

// BUG-1820: RAII scope for explicit PlantCargo_Template existence probes (space_eco, space_rivals, space_trade)
// so they receive true nullptr for missing flora instead of the crash-preventing fallback template.
struct PlantProbeGuard {
    PlantProbeGuard();
    ~PlantProbeGuard();
    PlantProbeGuard(const PlantProbeGuard&) = delete;
    PlantProbeGuard& operator=(const PlantProbeGuard&) = delete;
};

} // namespace gamefixes
