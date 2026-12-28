// D3 of docs/plan-0.7.15.md (audit STG-8, TST-9): the rules a guest applies to its proxies of the host's NPCs
// (npc.cpp guest_tick, update_filter), as functions of plain inputs: no game call, no SporeKit, so tests/npc_tests.cpp
// checks them natively. npc.cpp keeps the game calls (spawn, destroy, the driving) and asks these for the decisions.
//
//   stale        whether a proxy the host sent no state for is dropped (BUG-0009), kept while the states flow again
//                after a time without any (the thaw, BUG-0611), or fresh
//   remake       whether a proxy without a creature gets one this frame (a body the guest's game removed stays gone,
//                BUG-0383)
//   keep_locals  whether the guest's own NPCs stay (the update filter does not remove them): the host is away, or
//                the guest mirrors nothing while the host is not in this world (BUG-0412)
//   place        how the proxy is moved this frame: in the air (BUG-0550), walked on the host's path (BUG-0281,
//                BUG-0361), driven standing, or a corpse put where the host's lies
//   mound_lift   where a target inside this game's nest mound is put (BUG-0562)
//   editor_hold  the proxies stay through the host's editor visit (owner decision 2, BUG-1174)
// docs/01-architecture.md#arch-npc-proxy-rules.
#pragma once

#include <cstdint>
#include <set>

namespace npc {
bool respawn_pending(uint16_t id);
}

namespace npc_rules {

template <typename Entry, typename Resolve, typename Destroyed>
void* field_mirror(const Entry* it, Resolve resolve, Destroyed destroyed)
{
    // Even the destroyed byte belongs to the old object until the serial has been checked.
    void* c = it ? resolve(*it) : nullptr;
    return c && !destroyed(c) ? c : nullptr;
}

// One extra pass only when a sampled proxy needs a body. No registry entry or pose
// survives a frame boundary here. The second pass samples the current entries again.
class SpawnPass {
    using Task = void (*)(void*);
    uintptr_t ticket = 0;
    uint32_t mode = 0, stage = 0, world = 0;
    std::set<uint16_t> respawns; // belongs only to the currently posted ticket

public:
    bool pending = false;
    void clear()
    {
        pending = false;
        respawns.clear();
    }
    void watch_respawn(uint16_t id) { respawns.insert(id); }
    bool waiting(uint16_t id, uint32_t m, uint32_t s, uint32_t w) const
    {
        return pending && mode == m && stage == s && world == w && respawns.count(id);
    }
    void request(uint32_t m, uint32_t s, uint32_t w, void (*post)(Task, void*), Task task)
    {
        if (pending && mode == m && stage == s && world == w)
            return;
        clear();
        pending = true;
        mode = m;
        stage = s;
        world = w;
        post(task, reinterpret_cast<void*>(++ticket));
    }
    bool begin(void* scheduled, uint32_t m, uint32_t s, uint32_t w)
    {
        if (!pending || reinterpret_cast<uintptr_t>(scheduled) != ticket)
            return false;
        clear();
        return mode == m && stage == s && world == w;
    }
};

constexpr double kStaleAfter = 5.0;  // s without a state of its own: the host does not talk about it any more
constexpr double kStatesFlow = 0.5;  // s since the last complete state batch: the host sends states now
constexpr double kThaw = 5.0;        // s after the states flow again in which nothing is stale yet (BUG-0611)

// the host sends states (a complete batch within kStatesFlow): only then can a proxy be stale; a host that stands
// still (its pause menu, a caption) sends none and nothing is dropped
inline bool states_flow(double now, double last_batch) { return now - last_batch < kStatesFlow; }

enum class Stale : uint8_t { Fresh, Thaw, Drop };
// a proxy whose last state came at `last_rx`, while the states flow since `flow_since` (the first batch after a time
// without any). Thaw: it would be stale, but every proxy's last state is that old after a freeze (the first batch
// after it may not list it yet); counted, kept
inline Stale stale(double now, double last_rx, double flow_since)
{
    if (now - last_rx <= kStaleAfter)
        return Stale::Fresh;
    if (now - flow_since <= kThaw)
        return Stale::Thaw;
    return Stale::Drop;
}

// a proxy without a creature gets one, unless the host says its NPC is dead and this game made (and removed) one
// before: a body eaten or decayed here stays gone (BUG-0383; a body first seen dead is made, to play the death)
inline bool remake(bool host_dead, bool made_before) { return !(host_dead && made_before); }

// the guest's own NPCs stay this frame (the host owns NPCs otherwise: the update filter removes them)
inline bool keep_locals(bool host_away, bool proxies_empty, bool host_here_known, bool host_here)
{
    return host_away || (proxies_empty && host_here_known && !host_here);
}

enum class Place : uint8_t { Air, Walk, Stand, Corpse };
struct PlaceIn {
    bool killed = false;    // the proxy plays the host NPC's death (or lies dead)
    bool host_dead = false; // the state's NF_DEAD
    bool host_air = false;  // the state's NF_AIR: the host's NPC is off its ground
    // BUG-1357: NF_AIR with a height UNDER the host's terrain (agl < -drive::kUnderTol): the host's NPC is pressed into
    // its ground (a far NPC the host's game does not simulate), not in the air: placed on this game's ground instead
    bool host_under = false;
    bool stage = true;      // Creature, Tribe or Civ: the stages whose moving proxies are walked
    float speed = 0;        // m/s of the velocity the walk would use (after the stop and path rules)
    float off = 0;          // m between the proxy now and its target
};
constexpr float kWalkSpeed = 0.3f; // m/s: slower stands
constexpr float kWalkNear = 8.f;   // m: a proxy farther from its target is driven (teleported) first
inline Place place(const PlaceIn& in)
{
    if (!in.killed && in.host_air && !in.host_under && !in.host_dead)
        return Place::Air;
    if (!in.killed && in.stage && in.speed > kWalkSpeed && in.off < kWalkNear)
        return Place::Walk;
    return in.killed ? Place::Corpse : Place::Stand;
}

// owner decision 2 of docs/plan-0.7.15.md (BUG-1174): the host's editor visit is not a world change. While the host
// counts as away (`away`) because it is in an editor (`host_editor`), and after that until the away state ends (`held`:
// it held last frame; the host's mode is its stage again, the away state ends a second later), the guest keeps its
// proxies (held, frozen: no states come) instead of handing the planet over to its own NPCs. A host that goes on to
// the main menu or a load (`host_menu_or_load`) is away for real: the hand-over runs.
inline bool editor_hold(bool away, bool host_editor, bool held, bool host_menu_or_load)
{
    return away && !host_menu_or_load && (host_editor || held);
}

// Guest local play while the host is in an editor (BUG-1630 / BUG-1858): when `editor_away_play` is true
// in Creature stage, hand NPCs over to local AI via away_locals() instead of freezing proxies.
// Outside Creature stage (Tribe/Civ, where away_locals() does not run), hold proxies across the host's
// editor visit (e.g. Tribal Outfitter) so domesticated pets and Epic proxies are never wiped.
inline bool guest_editor_hold(bool away, bool host_editor, bool held, bool host_menu_or_load, bool editor_away_play,
                              bool in_creature_stage = true)
{
    return (!editor_away_play || !in_creature_stage) && editor_hold(away, host_editor, held, host_menu_or_load);
}

// BUG-0562: a standing proxy's target at radius `r` under this game's surface radius `sr` (the nest mound) by more
// than kMoundMin and less than kMoundMax, where that surface is over the plain terrain `g`, is put kMoundSink under
// the surface: the factor its position is scaled by (1: left where it is)
constexpr float kMoundMin = 0.1f, kMoundMax = 2.5f, kMoundSink = 0.05f;
inline float mound_lift(float r, float sr, float g)
{
    if (r < 1.f || sr <= 0.f || g <= 0.f || sr - r <= kMoundMin || sr - r >= kMoundMax || sr <= g + kMoundMin)
        return 1.f;
    return (sr - kMoundSink) / r;
}

// BUG-1821 / BUG-0512: whether pack_spares_partners should clear a creature's mpTarget (+0xE7C) when it points
// to a partner puppet (`target_peer`). Never clear when the target puppet is the creature's own owner (`c_owner`)
// or pack owner (`c_pack_owner`), because Guest packmates and family members legitimately target their own owner
// to follow and socialize; clearing it caused 60+ clears/sec (20,500+/session) and broke follow behavior.
inline constexpr bool should_clear_partner_target(uint8_t c_owner, uint8_t c_pack_owner, uint8_t target_peer,
                                                  bool war_with_peer, bool target_sneaking)
{
    if (target_peer == 255)
        return false;
    if (target_peer == c_owner || (c_pack_owner >= 1 && target_peer == c_pack_owner))
        return false;
    return !war_with_peer || target_sneaking;
}

// BUG-1823: deferred away_locals() callback stays valid only while the away generation counter matches and the
// guest is still in Creature stage with the host still away.
inline constexpr bool away_locals_generation_valid(uint32_t scheduled_gen, uint32_t current_gen, bool host_away,
                                                   bool is_guest, bool in_creature_stage)
{
    return scheduled_gen != 0 && scheduled_gen == current_gen && host_away && is_guest && in_creature_stage;
}

} // namespace npc_rules
