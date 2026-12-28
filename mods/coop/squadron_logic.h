// Portable rules of the Space NPC fleet leaders (BUG-1288, WP-S1 of 0.7.17, switch fleet.leader): who simulates the
// NPC ships of a star system or planet that the host is not in, and what a role change does to a game's ships.
// No game or Windows headers: tests/space_tests.cpp runs it natively (ASan / UBSan).
//
// The host decides, per place, and announces the leaders (MSG_UFO_LEAD K_LEADS); the guests only read the table.
// So every guest agrees on the leader (an older guest is simply not in the table), and a leader keeps its place
// while it stays there: a player that arrives later never takes the lead (its game's natives are fresh, the
// leader's are the ones the place has been fighting), and a short zoom out to the galaxy keeps it too (kLeaderGrace).
// Direct MSG_UFO_STATE / HIT / DAMAGE packets may include a source place after the legacy payload.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "net/buffer.h"
#include "net/session.h"
#include "net/validate.h"
#include "wire/space_ufo.h"

namespace squadron_logic {

constexpr uint8_t kHostId = 0;
constexpr uint8_t kNoLeader = 0xFF;
constexpr uint32_t kSpaceMode = 0x1654C05u; // modes::kSpace (static_assert in squadron.cpp)
constexpr uint32_t kEditMode = 0x1654C06u;  // modes::kEdit (static_assert in squadron.cpp)
constexpr uint32_t kEditorMode = 0x00DBDBA1u; // modes::kEditor (static_assert in squadron.cpp)
inline bool is_editor_mode(uint32_t mode) { return mode == kEditorMode || mode == kEditMode; }
// a leader that is in no place (galaxy view: world 0, no state for a moment) keeps its place this long
constexpr double kLeaderGrace = 6.0;
constexpr size_t kMaxLeads = 16; // rows of one K_LEADS (4 players: at most 2 guest-led places)

// a place of Space: (mode, world) with world != 0, as puppets.cpp same_place (PlanetID | 0x40000000 on a planet,
// StarID | 0x80000000 in a solar system, 0 in the galaxy view)
struct Place {
    uint32_t mode = 0;
    uint32_t world = 0;
    bool valid() const { return mode == kSpaceMode && world != 0; }
    bool operator==(const Place& o) const { return mode == o.mode && world == o.world; }
    bool operator!=(const Place& o) const { return !(*this == o); }

    void write_suffix(net::Writer& w, bool extended) const
    {
        if (!extended)
            return;
        w.u32(mode);
        w.u32(world);
    }

    bool accepts_source(net::Reader& r) const
    {
        if (!r.ok() || !valid())
            return false;
        if (!r.left())
            return true; // legacy sender
        const Place source{r.u32(), r.u32()};
        return r.ok() && source == *this;
    }
};

constexpr uint8_t kShotChunk = 0xFE;

inline bool read_host_state(net::Reader& r, Place here)
{
    // Validate before enqueueing. Keep the legacy body intact for snapshot_time's exact length check.
    net::Reader tail = r;
    tail.u16(); // cycle
    const uint8_t chunk = tail.u8(), chunks = tail.u8(), count = tail.u8();
    const bool shots = chunk == kShotChunk && chunks == 0;
    if (!tail.skip(count * (shots ? 43u : 55u)))
        return false;
    if (!shots && tail.left())
        tail.u32(); // snapshot time, absent on the oldest senders
    const size_t prefix = r.left() - tail.left();
    if (!here.accepts_source(tail))
        return false;
    r = net::Reader(r.cur(), prefix);
    return true;
}

struct HostHit {
    uint16_t ship = 0;
    float damage = 0;
    int32_t type = 0;
    float dir[3] = {};

    void write(net::Writer& w, Place source, bool extended) const
    {
        w.u16(ship);
        w.f32(damage);
        w.u32((uint32_t)type);
        for (float v : dir)
            w.f32(v);
        source.write_suffix(w, extended);
    }

    bool read(net::Reader& r, Place here)
    {
        ship = r.u16();
        damage = r.f32();
        type = (int32_t)r.u32();
        for (float& v : dir)
            v = r.f32();
        return std::isfinite(damage) && net::finite3(dir) && here.accepts_source(r);
    }
};

// Only the guest sees every visit, including a round trip between two pose packets.
// Date the visit on the same clock as Session::send_state and keep a serial for deferred work.
struct FleetVisit {
    uint32_t serial = 0;
    uint32_t entered_ms = 0;

    void update(Place previous, Place here, uint32_t now_ms)
    {
        if (here != previous) {
            ++serial;
            entered_ms = now_ms;
        }
    }
};

// The same optional pose echo as HostDamage, on each negotiated fleet link.
// The relay must preserve the original time, never substitute a later pose.
struct RelayedDamage : wire::space_ufo::LeadDamage {
    std::optional<uint32_t> pose_ms;

    // Only the leader-to-host leg echoes a recycled slot's generation.
    // Zero keeps the original wire format for an unrecycled slot or an older host.
    void write(net::Writer& w, bool extended, uint32_t generation = 0) const
    {
        LeadDamage::write(w);
        if ((extended || generation) && pose_ms) {
            w.u32(*pose_ms);
            if (generation)
                w.u32(generation);
        }
    }

    bool read(net::Reader& r, const net::Session* relay = nullptr)
    {
        pose_ms.reset();
        if (!LeadDamage::read(r) || (r.left() && r.left() != 4 && !(relay && r.left() == 8)))
            return false;
        if (r.left())
            pose_ms = r.u32();
        // A legacy hit is ambiguous after the leader has seen this slot recycled.
        const uint32_t generation = r.left() ? r.u32() : 0;
        return !relay || generation == relay->pose_generation(leader, victim);
    }

    bool for_visit(const FleetVisit& visit) const
    {
        return !pose_ms || int32_t(*pose_ms - visit.entered_ms) >= 0;
    }
};

struct HostDamage {
    float damage = 0;
    int32_t type = 0;
    float dir[3] = {};
    uint16_t attacker = 0;

    void write(net::Writer& w, Place source, bool extended, uint32_t pose_ms) const
    {
        w.f32(damage);
        w.u32((uint32_t)type);
        for (float v : dir)
            w.f32(v);
        w.u16(attacker);
        // Legacy MSG_UFO_DAMAGE readers stop after the 22-byte prefix.
        source.write_suffix(w, extended);
        if (extended)
            w.u32(pose_ms); // echo the victim's pose at the hit, even if the reliable packet is delayed
    }

    bool read(net::Reader& r, Place here, uint32_t entered_ms)
    {
        damage = r.f32();
        type = (int32_t)r.u32();
        for (float& v : dir)
            v = r.f32();
        attacker = r.u16();
        if (!std::isfinite(damage) || !net::finite3(dir) || !here.accepts_source(r))
            return false;
        if (!r.left())
            return true; // legacy prefix or place-only sender
        return r.left() == 4 && int32_t(r.u32() - entered_ms) >= 0;
    }
};

// a player as one game sees it: its latest state's place; `capable`: it reads MSG_UFO_LEAD (space 1.3 or newer)
struct PeerPlace {
    uint8_t id = 0;
    uint32_t mode = 0;
    uint32_t world = 0;
    bool has_state = false;
    bool capable = true;
    bool generation_capable = true;
    bool recycled = false;
    Place place() const { return has_state ? Place{mode, world} : Place{}; }
};

// A generation belongs to a surviving link, not to the replacement's new connection.
inline void fleet_damage_links(net::Session& host, std::vector<PeerPlace>& peers)
{
    for (auto& p : peers) {
        if (p.id == kHostId || !p.capable)
            continue;
        const auto* link = host.conn_to(p.id);
        p.generation_capable = link && link->peer_seq32;
        p.recycled = std::any_of(peers.begin(), peers.end(), [&](const PeerPlace& other) {
            return other.capable && host.pose_generation(other.id, p.id) != 0;
        });
    }
}

inline bool in_place(const PeerPlace& p, const Place& target) { return target.valid() && p.place() == target; }

inline const PeerPlace* find_peer(const std::vector<PeerPlace>& v, uint8_t id)
{
    for (const auto& p : v)
        if (p.id == id)
            return &p;
    return nullptr;
}

// a row of the host's table: the leader of a place without the host
struct Lead {
    Place place;
    uint8_t leader = kNoLeader;
    uint8_t present = 0;      // capable guests in the place now (the leader included when it is there)
    double away_since = -1;   // the leader is in no place since then (grace), -1: it is there
    // announced only with somebody to mirror the leader: two players, or a follower while the
    // leader is in its grace. A place with one guest keeps its row (the first one there leads once another comes)
    bool active() const { return leader != kNoLeader && present + (away_since >= 0 ? 1 : 0) >= 2; }
};

inline const Lead* find_lead(const std::vector<Lead>& t, const Place& p)
{
    if (!p.valid())
        return nullptr;
    for (const auto& l : t)
        if (l.place == p)
            return &l;
    return nullptr;
}

// The host's table for this moment from the last one. `peers`: the host (id 0) and every guest, `capable` from its
// families. Off (`enabled` false: the switch off, or Rivals): no rows. Rules:
//  - a place counts when it is valid, the host is not in it and at least one capable guest is;
//  - its leader stays while it is there, or while it is in no place for less than kLeaderGrace (it left the session
//    or went to another place: a new one);
//  - a new leader is the lowest id of the capable guests there (on a first row: the only one, or the guests that
//    stayed when the host left).
inline std::vector<Lead> step_leads(const std::vector<Lead>& prev, const std::vector<PeerPlace>& peers, double now,
                                    bool enabled)
{
    std::vector<Lead> out;
    if (!enabled)
        return out;
    const PeerPlace* host = find_peer(peers, kHostId);
    Place hp = host ? host->place() : Place{};
    for (const auto& p : peers) {
        if (p.id == kHostId || !p.capable)
            continue;
        Place pl = p.place();
        if (!pl.valid() || pl == hp)
            continue;
        auto it = std::find_if(out.begin(), out.end(), [&](const Lead& l) { return l.place == pl; });
        if (it == out.end()) {
            out.push_back({pl, kNoLeader, 0, -1});
            it = out.end() - 1;
        }
        it->present++;
    }
    for (auto& l : out) {
        // Legacy guests still receive the table and can mirror a compatible
        // leader. Without one, leave native fleets active in this place.
        const bool needs_generation = std::any_of(peers.begin(), peers.end(), [&](const PeerPlace& p) {
            return p.capable && p.recycled && in_place(p, l.place);
        });
        auto eligible = [&](const PeerPlace& p) { return p.capable && (!needs_generation || p.generation_capable); };
        const Lead* old = find_lead(prev, l.place);
        if (old && old->leader != kNoLeader) {
            const PeerPlace* ld = find_peer(peers, old->leader);
            if (ld && eligible(*ld) && in_place(*ld, l.place)) {
                l.leader = old->leader;
                continue;
            }
            // Hand over immediately when the current leader enters a Space editor (no kLeaderGrace freeze).
            if (ld && eligible(*ld) && !ld->place().valid() && !is_editor_mode(ld->mode)) {
                double since = old->away_since >= 0 ? old->away_since : now;
                if (now - since < kLeaderGrace) {
                    l.leader = old->leader;
                    l.away_since = since;
                    continue;
                }
            }
        }
        for (const auto& p : peers)
            if (p.id != kHostId && eligible(p) && in_place(p, l.place) && p.id < l.leader)
                l.leader = p.id;
    }
    std::sort(out.begin(), out.end(), [](const Lead& a, const Lead& b) {
        return a.place.world != b.place.world ? a.place.world < b.place.world : a.place.mode < b.place.mode;
    });
    if (out.size() > kMaxLeads)
        out.resize(kMaxLeads);
    return out;
}

// what the guests are told: the rows with somebody to mirror the leader
inline std::vector<Lead> announced(const std::vector<Lead>& t)
{
    std::vector<Lead> v;
    for (const auto& l : t)
        if (l.active())
            v.push_back(l);
    return v;
}

// did the announced part of the table change (place, leader)? Counts do not matter to a guest
inline bool same_announced(const std::vector<Lead>& a, const std::vector<Lead>& b)
{
    auto x = announced(a), y = announced(b);
    if (x.size() != y.size())
        return false;
    for (size_t i = 0; i < x.size(); i++)
        if (x[i].place != y[i].place || x[i].leader != y[i].leader)
            return false;
    return true;
}

enum class FleetRole : uint8_t {
    None = 0,   // the game's own NPC ships, nobody else's (not in Space, the galaxy view, alone, the switch off)
    Leader = 1, // this game's NPC ships are the place's (the host always; a guest the host named)
    Mirror = 2, // this game shows the leader's NPC ships (its own NPC ships there are removed)
};

struct RoleChoice {
    FleetRole role = FleetRole::None;
    uint8_t leader = kNoLeader;
};

// Identity of the fleet that owned the ship ids at packet reception.
struct FleetDelivery {
    uint32_t epoch;
    Place place;
    uint8_t leader;
    uint32_t visit = 0;

    bool matches(uint32_t now, Place here, FleetRole role, uint8_t current, uint32_t current_visit = 0) const
    {
        return epoch == now && visit == current_visit && place.valid() && place == here &&
               role != FleetRole::None && leader == current;
    }
    bool for_mirror(uint32_t now, Place here, FleetRole role, uint8_t current, uint32_t current_visit = 0) const
    {
        return role == FleetRole::Mirror && matches(now, here, role, current, current_visit);
    }
};

// A game's role. `host_here`: the host is in this guest's place (squadron Ctx::with_host, the 0.7.16 rule: it always
// wins, so with the host there nothing differs from 0.7.16). `leads`: the host's announced table (a guest's copy).
// `fix_on` false or a host without space 1.3 (`host_capable`): the 0.7.16 roles (Mirror of the host or None).
inline RoleChoice local_role(bool is_host, uint8_t my_id, const Place& my_place, bool host_here, bool fix_on,
                             bool host_capable, const std::vector<Lead>& leads)
{
    if (is_host)
        return {FleetRole::Leader, kHostId};
    if (host_here)
        return {FleetRole::Mirror, kHostId};
    if (!fix_on || !host_capable || !my_place.valid())
        return {FleetRole::None, kNoLeader};
    const Lead* l = find_lead(leads, my_place);
    if (!l || l->leader == kNoLeader || l->leader == kHostId)
        return {FleetRole::None, kNoLeader};
    if (l->leader == my_id)
        return {FleetRole::Leader, my_id};
    return {FleetRole::Mirror, l->leader};
}

// ---- the host's relay checks (MSG_UFO_LEAD from a guest); `peers` as for step_leads ----
// Grace preserves the election only. Peer positions may have changed since the last election.
inline bool relay_leader(uint8_t id, const Place& place, const std::vector<Lead>& t,
                         const std::vector<PeerPlace>& peers)
{
    const Lead* l = find_lead(t, place);
    const PeerPlace* p = find_peer(peers, id);
    return id != kHostId && l && l->active() && l->away_since < 0 && l->leader == id &&
           p && p->capable && in_place(*p, place);
}
// K_STATE: from the leader of an active row of that place
inline bool can_forward_state(uint8_t sender, uint8_t claimed, const Place& place, const std::vector<Lead>& t,
                              const std::vector<PeerPlace>& peers)
{
    return claimed == sender && relay_leader(sender, place, t, peers);
}
// ... to every capable guest in that place but the leader
inline bool should_forward_state_to(const PeerPlace& target, const Place& place, uint8_t leader)
{
    return target.id != kHostId && target.id != leader && target.capable && in_place(target, place);
}
// K_HIT: from a capable guest in the place, to the place's leader (not itself)
inline bool can_forward_hit(uint8_t sender, uint8_t claimed, const Place& place, const std::vector<Lead>& t,
                            const std::vector<PeerPlace>& peers)
{
    if (sender == kHostId || claimed == sender || !relay_leader(claimed, place, t, peers))
        return false;
    const PeerPlace* s = find_peer(peers, sender);
    return s && s->capable && in_place(*s, place);
}
// K_DAMAGE: from the place's leader to a capable guest in the place (not the leader, not the host)
inline bool can_forward_damage(uint8_t sender, uint8_t claimed, uint8_t victim, const Place& place,
                               const std::vector<Lead>& t, const std::vector<PeerPlace>& peers)
{
    if (claimed != sender || victim == kHostId || victim == sender || !relay_leader(sender, place, t, peers))
        return false;
    const PeerPlace* v = find_peer(peers, victim);
    return v && v->capable && in_place(*v, place);
}

// What a role change does to this game's fleet tables (squadron.cpp apply_transition). No promotion of mirrors
// (the plan of 0.7.17, review of the agy branch): a follower that becomes the leader drops the mirrors, as every
// other follower does, and the place shows the new leader's ships (they pop once).
struct Transition {
    bool changed = false;
    bool drop_mirrors = false; // destroy the mirrors (no explosion)
    bool clear_shots = false;  // discard shots belonging to the previous fleet
    bool clear_leader = false; // forget the leader's ship ids and shot lists (a guest leader only)
    bool reset_rx = false;     // a new sender's cycles: the chunk receiver starts again
};

// A host-led transition keeps the host's ids and receiver as in 0.7.16. Discard queued shots
// on every mirror transition so the next tick cannot reschedule them under another fleet.
inline Transition step_role(FleetRole prev_role, uint8_t prev_leader, const Place& prev_place, FleetRole next_role,
                            uint8_t next_leader, const Place& next_place)
{
    Transition t;
    if (prev_role == next_role && prev_leader == next_leader && prev_place == next_place)
        return t;
    t.changed = true;
    t.clear_shots = prev_role == FleetRole::Mirror;
    bool guest_led_before = prev_role != FleetRole::None && prev_leader != kHostId && prev_leader != kNoLeader;
    bool guest_led_after = next_role != FleetRole::None && next_leader != kHostId && next_leader != kNoLeader;
    if (!guest_led_before && !guest_led_after)
        return t; // the host-led roles of 0.7.16
    if (prev_role == FleetRole::Mirror)
        t.drop_mirrors = true; // a guest leader's mirrors, or the host's mirrors when a guest takes over
    if (prev_role == FleetRole::Leader && prev_leader != kHostId)
        t.clear_leader = true;
    if (next_role == FleetRole::Leader && prev_role != FleetRole::Leader)
        t.clear_leader = true; // (nothing should be left; a clean start of the ids)
    if (prev_role == FleetRole::Mirror || next_role == FleetRole::Mirror)
        t.reset_rx = true;
    return t;
}

inline const char* role_name(FleetRole r)
{
    switch (r) {
    case FleetRole::Leader: return "leader";
    case FleetRole::Mirror: return "mirror";
    default: return "none";
    }
}

// GD-46 (BUG-1814): Cap per-player posse escort count in Space Together (3 for 2p, 2 for 3-4p).
// Returns 0 when uncapped (solo or Space Rivals).
inline constexpr int max_posse_per_player(bool space_rivals, int player_count)
{
    if (space_rivals || player_count < 2)
        return 0;
    return player_count == 2 ? 3 : 2;
}

inline constexpr bool allow_space_fleet_sync(bool is_host, bool space_other)
{
    return is_host || !space_other;
}

inline constexpr bool effective_with_host(bool same_place, bool space_other)
{
    return same_place && !space_other;
}

// Pass 2 (#278 P2 #3): Compute ammo refill count for cached cosmetic replay cSpaceToolData (+0x7C)
// from its mMaxAmmoCount (+0x78) so ammo weapons (Bombs, Missiles, etc.) never exhaust on puppets.
inline constexpr int fx_tool_refill_ammo(int max_ammo)
{
    return max_ammo > 0 ? max_ammo : 10;
}

// Pass 2 (#320 #3b): Encode/decode g_fx_tools map key (origin << 32 | tool_inst) and test player ownership.
inline constexpr uint64_t make_fx_tool_key(uint8_t origin, uint32_t tool_inst)
{
    return ((uint64_t)origin << 32) | (uint64_t)tool_inst;
}

inline constexpr bool fx_tool_belongs_to(uint64_t key, uint8_t player_id)
{
    return (uint8_t)(key >> 32) == player_id;
}

// Pass 3 (SGA-08): Allied posse UFOs (mUFOType == 3) carry their ally empire's mPoliticalID
// (verified in EP1 0x010015A0), not GetPlayerEmpireID(). Count local non-mirror/non-puppet/
// non-retired type == 3 posse UFOs as friendly for party_hit, Together friendly-fire immunity,
// and War escort hits.
inline constexpr bool is_friendly_ufo(bool friendly_fix_on, uint32_t ship_pol, uint32_t my_pol,
                                      bool is_local_posse)
{
    if (!friendly_fix_on)
        return false;
    if (my_pol != 0xFFFFFFFFu && my_pol != 0u && ship_pol == my_pol)
        return true;
    return is_local_posse;
}

} // namespace squadron_logic
