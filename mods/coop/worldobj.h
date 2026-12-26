// World objects owned by the host (docs/sync-architecture-plan.md L1 + L2, class G4 / BUG-0421;
// docs/re/creature.md#creature-world-objects).
//
// One mechanism for every kind of world object the players can take or use in Creature and Tribe
// (fruit, the fruit on the trees, bones / skeletons that give parts, ...): the host's game owns them.
// A guest never keeps a copy of its own: the host sends, per kind, the objects near each guest with
// their replicated state (L2), the guest binds them to its own copies by position, applies the host's
// state with the game's own function and removes the copies the host does not have. When a player
// takes or uses an object in a guest's game, the guest asks the host (L1: one request path for every
// kind), the host runs the game's own function on its object and the result reaches every guest with
// the next snapshot. A kind is one row of the table in worldobj.cpp (enumerate, read, done, finish,
// act), not a message of its own.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#ifndef WOBJ_PORTABLE_ONLY
#include <functional>
#include <string>

#include "net/session.h"
#include "sporekit.h"
#endif

namespace wobj {

// Audit #316 #22: cap city_ornament relocation radius so decorations never teleport across planets/cities.
constexpr float kCityOrnMaxRelocate = 60.f;

inline bool city_ornament_relocate_ok(float dist_to_city)
{
    return std::isfinite(dist_to_city) && dist_to_city >= 0.f && dist_to_city <= kCityOrnMaxRelocate;
}

// Audit #316 P2 #6: pick a tree fruit slot for fruit_make(). Prefer an empty slot (already scale 0,
// zero visual impact on hanging fruit); only if all valid slots are occupied, use slot 0 and flag
// need_regrow so Tree_RegrowFruit restores its hanging fruit scale to 1.0f.
inline int pick_fruit_drop_slot(uint32_t lo, uint32_t hi, bool& need_regrow)
{
    int nslots = 0;
    uint32_t tmp = hi;
    while (tmp) {
        nslots += (int)(tmp & 1u);
        tmp >>= 1;
    }
    nslots = std::clamp(nslots, 1, 32);
    for (int s = 0; s < nslots; ++s) {
        if ((lo & (1u << s)) == 0) {
            need_regrow = false;
            return s;
        }
    }
    need_regrow = true;
    return 0;
}

#ifndef WOBJ_PORTABLE_ONLY
struct Ctx {
    net::Session* sess = nullptr;
    std::function<bool(uint8_t id, net::Vec3& pos)> player_pos; // host: where guest `id` is (false: not in the world)
    std::function<bool(uint8_t id)> in_place;                   // host: guest `id` plays our world
    std::function<bool()> host_away;                            // guest: its own game runs its world
    std::function<bool(net::Vec3& pos)> stage_center;           // Tribe: the player tribe's place
    std::function<bool(net::Vec3& pos)> civ_center;             // Civ: where a guest without a pointer looks (the capital)
    // Space (BUG-0490): this game's ship is on a planet; host: guest `id`'s ship is on our planet (its position)
    std::function<bool()> space_on_planet;
    std::function<bool(uint8_t id, net::Vec3& pos)> space_partner;
};

void init(const SkHost* host, SkMod* mod, const Ctx& ctx);
void tick(double now); // every frame
void on_message(uint8_t type, uint8_t from, net::Reader& r);
void on_session_end();
void on_world_change();
std::string status();
// BUG-1227 (tests, coop.bodyrec kinds z): the Civ citizens as drawn, keyed z<host id>; goals: a guest's walk goals y<id>;
// anims: each one's current animation a<id> = (low 16 bits, high 16 bits, 1)
void for_each_body(void (*row)(const char* key, const net::Vec3& p, void* u), void* u, bool goals, bool anims);
// BUG-0617 (census): where a food bundle (noun 0x18C431C) is: "ground" (the bundle manager's ground container),
// "carried" (a creature's or citizen's own container: *carrier set), "held" (another container: a food mat's ...)
const char* bundle_holder(void* bundle, void** carrier);
// CORE-01: callback hook so relocating an existing Tribe tool shack also syncs cTribe::mToolLayout
// (+0x3B4/+0x404) without duplicating MinHooks or evicting occupied layout slots.
using ToolLayoutSyncFn = bool (*)(void* tool, const net::Vec3& pos);
void set_tool_layout_sync_fn(ToolLayoutSyncFn fn);
#endif

} // namespace wobj
