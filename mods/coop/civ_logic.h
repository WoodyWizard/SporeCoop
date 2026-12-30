// The rules of the Civ co-op (civ.cpp) as functions of plain inputs, so `make test` can check them (D3 of
// docs/plan-0.7.15.md, audit STG-8 / TST-9; tests/civ_tests.cpp). civ.cpp reads the game and calls these; no game call
// and no Windows here.
//
//   money    the shared money is the host's: a guest's own income is dropped (its spending still reaches the host
//            through the shared ledger, shared.cpp), a building or vehicle the mod pays for is not made when the money
//            does not cover it (BUG-0613: never below 0), a guest's building the host could not build gives its price
//            back within a bound (BUG-0807).
//   owners   who owns a vehicle of the host's table: a new vehicle of the player nation is the buyer's or the owner's of
//            the nearest player city (BUG-0031: never the shared capital, never nobody), an NPC nation's is nobody's;
//            the vehicles of a player who left go to a player who is here (BUG-0031); a guest orders only its own.
//   holds    what waits: a mirror the host no longer has is removed now, or waits while the city planner moves it or
//            a cinematic plays (BUG-0493, BUG-0478); a dead or reused one is only forgotten (BUG-0951); while the host is
//            away the guest plays locally (BUG-0151).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "civ_rivals_logic.h"
#include "game.h"
#include "net/buffer.h"
#include "net/held_cmds.h"

namespace civlogic {

constexpr uint8_t kNoOwner = 0xFF; // not in a table / no player
constexpr uint8_t kNpc = 0xFE;     // an NPC nation's vehicle
constexpr uint8_t kShared = 0xFD;  // the shared capital (a city everybody may use)

constexpr uint8_t kCmdOrder = 0;
constexpr uint8_t kCmdMove = 1;
constexpr uint8_t kCmdBuy = 2;
constexpr uint8_t kCmdGive = 4;

inline bool city_gift(const uint8_t* p, size_t n)
{
    return n >= 2 && p[0] == kCmdGive && p[1] != 0;
}

// MSG_CIV_STATE keeps reporting the old owner while the host holds the gift.
// Give the host time to drain the queue and send a fresh snapshot after a Planner visit.
struct LocalCityGifts {
    struct Gift {
        game::LiveRef city;
        double sent;
    };
    std::map<void*, Gift> pending;
    double last_held = 0;

    void update(double now, uint8_t me, bool held, auto owner)
    {
        if (held)
            last_held = now;
        std::erase_if(pending, [&](const auto& p) {
            const double sent = p.second.sent;
            return owner(p.first) != me || now - std::max(sent, last_held) > 10.0 ||
                   now - sent > net::HeldCommands::kMaxAge + net::HeldCommands::kSettle;
        });
    }

    bool blocks(void* city) const
    {
        auto it = pending.find(city);
        return it != pending.end() && game::alive(it->second.city);
    }
};

inline bool planner_edit_allowed(uint8_t owner, uint8_t player, bool transfer_pending)
{
    return (owner == player || owner == kShared) && !transfer_pending;
}

// Local guest Planner edits also allow unassigned cities (owner == 0xFF, e.g. right after a local NPC capture
// before the host's next MSG_CIV_OWNERS snapshot) unless a local city gift is in flight; host still checks owner.
inline bool guest_planner_edit_allowed(uint8_t owner, uint8_t player, bool gift_pending)
{
    return (owner == 0xFF || owner == player || owner == kShared) && !gift_pending;
}

inline auto held_for_player(uint8_t id)
{
    return [id](const net::HeldCommands::Cmd& c) {
        // A held vehicle or city gift also names a recipient whose slot can be reused before replay.
        const auto& b = c.bytes;
        return c.from == id || (b.size() >= 3 && b[0] == kCmdGive && b[2] == id);
    };
}

inline bool city_order(const uint8_t* p, size_t n)
{
    return (n && (p[0] == kCmdBuy || p[0] == civ_rivals_logic::kCmdPlannerSync)) || city_gift(p, n) ||
           (n >= 2 && p[0] == civ_rivals_logic::kCmdPieAction && p[1] == (uint8_t)civ_rivals_logic::PieOp::SellBuilding);
}

inline bool city_order_waiting(const net::HeldCommands& held)
{
    return std::any_of(held.q.begin(), held.q.end(), [](const auto& c) {
        return c.bytes.empty() || city_order(c.bytes.data(), c.bytes.size());
    });
}

// HeldPump refuses empty wire payloads. An empty entry marks the player's one
// pending specialty pick, keeping its place relative to purchases across a load.
inline bool hold_spec_pick(net::HeldCommands& held, uint8_t from, uint32_t world, double now, bool restore = false)
{
    auto& q = held.q;
    if (std::any_of(q.begin(), q.end(), [=](const auto& c) { return c.from == from && c.bytes.empty(); }))
        return true;
    if (q.size() >= net::HeldCommands::kMax)
        return false;
    if (restore) // A pick already posted before the editor opened predates all orders still held.
        q.push_front({from, world, now, {}});
    else
        q.push_back({from, world, now, {}});
    return true;
}

// While the host settles after an editor, a live order can beat the earlier orders held for that
// vehicle. Only accepted live commands supersede them. Replay passes no queue and stays FIFO.
inline void accepted_vehicle_order(net::HeldCommands* pending, uint8_t from, uint32_t world, uint16_t id)
{
    if (!pending)
        return;
    std::erase_if(pending->q, [&](const net::HeldCommands::Cmd& c) {
        if (c.from != from || c.world != world || c.bytes.size() < 3)
            return false;
        net::Reader r(c.bytes.data(), c.bytes.size());
        uint8_t kind = r.u8();
        return (kind == kCmdOrder || kind == kCmdMove) && r.u16() == id;
    });
}

template <class FreeVehicle>
inline bool planner_holds_order(net::Reader r, bool live, FreeVehicle&& free_vehicle)
{
    // A move only replaces this vehicle's route. Targeted orders can affect the edited city.
    if (!live || r.left() < 3 || r.u8() != kCmdMove)
        return true;
    return !free_vehicle(r.u16());
}

// Live and held orders share SporeKit's outside-frame FIFO. A transfer or a
// specialty pick must see the effects of earlier spawns, even across pump yields.
struct CityOrders {
    enum Kind { Buy, Transfer, Specialty };
    struct Order {
        game::LiveRef city;
        uint32_t epoch;
        uint8_t from, arg; // locomotion for Buy, recipient for Transfer
        Kind kind = Buy;
        bool allowed(uint8_t owner) const { return owner == from || (kind == Buy && owner == kShared); }
        bool involves(uint8_t id) const { return from == id || (kind == Transfer && arg == id); }
    };
    std::map<uintptr_t, Order> pending;
    uintptr_t next = 0;

    bool transfer_pending(void* city, uint32_t epoch) const
    {
        return std::any_of(pending.begin(), pending.end(), [&](const auto& p) {
            const auto& o = p.second;
            return o.kind == Transfer && o.city.p == city && o.epoch == epoch && game::alive(o.city);
        });
    }

    // Preserve admission checks while allowing the recipient of an earlier
    // transfer to queue a buy. Execution checks the actual owner again.
    bool may_queue(const Order& o, uint8_t owner) const
    {
        return o.allowed(owner) || std::any_of(pending.begin(), pending.end(), [&](const auto& p) {
            const auto& prev = p.second;
            return prev.kind == Transfer && prev.arg == o.from && prev.city.p == o.city.p &&
                   prev.city.serial == o.city.serial && prev.epoch == o.epoch;
        });
    }

    bool request(Order b, auto post)
    {
        if ((b.kind != Specialty && !b.city) || (b.kind == Buy && b.arg > 2) ||
            pending.size() >= net::HeldCommands::kMax)
            return false;
        pending.emplace(++next, b);
        post(reinterpret_cast<void*>(next));
        return true;
    }

    Order take(void* ticket, uint32_t epoch, bool playable = true)
    {
        auto node = pending.extract(reinterpret_cast<uintptr_t>(ticket));
        if (node.empty())
            return {};
        const auto& o = node.mapped();
        if (o.kind != Specialty && (!playable || o.epoch != epoch || !game::alive(o.city)))
            return {};
        return o;
    }

    void forget(uint8_t id) { std::erase_if(pending, [id](const auto& p) { return p.second.involves(id); }); }
    void clear() { pending.clear(); }
};

// ---------------- money ----------------

// a guest's AddMoney on the player civilization is its local economy (its copy of the derricks, the city income): the
// host's game earns the same, so the guest's gain is dropped (applying: a host message the mod runs, which may add)
inline bool guest_income_blocked(bool applying, bool guest, bool in_civ, bool player_civ, float amount)
{
    return !applying && guest && in_civ && player_civ && amount > 0;
}
// the money covers the cost (BUG-0613: the game's SpendMoney takes the money below 0); a NaN money or cost pays, as the
// game's own compare
inline bool can_pay(float money, float cost) { return !(money < cost); }
// BUG-0807: what a refund of `paid` gives back: the price the guest says it paid, never negative, never more than
// `max`, nothing for a value that is no number
inline float refund_amount(float paid, float max)
{
    if (!std::isfinite(paid))
        return 0.f;
    return std::min(std::max(paid, 0.f), max);
}

// ---------------- owners ----------------

// the owner the host's table gives a vehicle it lists for the first time. player_nation: its political id is the
// player civilization's; pending: the player the host is buying it for now (-1 none); nearest_city_owner: the owner
// of the nearest player city, kNpc when the host has no player city
inline uint8_t new_vehicle_owner(bool player_nation, int pending, uint8_t nearest_city_owner)
{
    if (!player_nation)
        return kNpc;
    uint8_t o = pending >= 0 ? (uint8_t)pending : nearest_city_owner;
    if (o == kNoOwner || o == kShared)
        o = 0; // built by the shared capital (or no city found): the host's
    return o;
}
inline bool present(const std::vector<uint8_t>& players_sorted, uint8_t id)
{
    return std::binary_search(players_sorted.begin(), players_sorted.end(), id);
}
// BUG-0031: a vehicle of a player who left (the roster changed) goes to the owner of the nearest player city when that
// player is here, else to the host. False: the owner stays (an NPC's, nobody's, or a present player's)
inline bool orphan_owner(uint8_t owner, const std::vector<uint8_t>& players_sorted, uint8_t nearest_city_owner,
                         uint8_t& out)
{
    if (owner >= kNpc || present(players_sorted, owner))
        return false;
    uint8_t o = nearest_city_owner;
    if (o == kNoOwner || o == kShared || !present(players_sorted, o))
        o = 0;
    out = o;
    return true;
}
// the host runs a guest's order or gift only on that player's own vehicle; a guest sends an order of its game only
// for a mirror it owns (its civ AI orders the other nations' mirrors every few frames)
inline bool owns(uint8_t owner, uint8_t player) { return owner == player; }

// ---------------- holds ----------------

// BUG-0493 / BUG-0478: a removal waits while the city planner moves the vehicle or a cinematic plays
inline bool hold_removal(bool planner_moves, bool movie) { return planner_moves || movie; }
// a mirror the host's complete cycle did not name: its vehicle is removed while it is the object bound
// (BUG-0951, BUG-2032: kVDead==1 vehicles must still pass to kill_local so Vehicle_Remove unlinks civ+0xB0/+0xD4);
// what the planner or a cinematic holds waits
enum class Unseen : uint8_t { Remove, Defer };
inline Unseen unseen_mirror(bool alive, bool dead, bool held) { return alive && !dead && held ? Unseen::Defer : Unseen::Remove; }
inline bool kill_unseen(bool alive, bool /*dead*/) { return alive; }
// BUG-1416 (audit CIV-1): a mirror a guest's save took out of a civilization's vehicle lists goes back at the save's
// end only when that civilization is still listed and the vehicle is still in the game's list as the same object (its
// serial): a host snapshot between the save's start and end may have removed it (freed a moment later)
inline bool took_goes_back(bool civ_listed, bool vehicle_listed, bool same_serial)
{
    return civ_listed && vehicle_listed && same_serial;
}
// BUG-2005 follow-up: save_end() runs on the frame after save_start() and may observe a non-kCiv
// transition mode (Editor-exit / Save & Quit). Scan live civilizations whenever g_took is non-empty
// and the noun manager is still alive, without gating on mode_id() == kCiv.
inline bool should_scan_civs_on_save_end(bool took_check_fix, bool took_empty, bool has_nm)
{
    return took_check_fix && !took_empty && has_nm;
}
// BUG-1417 (audit CIV-7): a guest's planner building goes to the host once the planner closed only when it is still in
// the city's building list (the same block, the same noun): a drop off a free plot adds it and takes it away again
inline bool planner_kept(bool city_listed, bool in_buildings, bool same_noun)
{
    return city_listed && in_buildings && same_noun;
}
// BUG-1532 / BUG-1581: both atomic sales and unsent palette returns require an editable Planner city.
inline bool planner_refund_passes(bool fix, bool eligible, bool ours_unsent, bool sync = false)
{
    return eligible && (sync || (fix && ours_unsent));
}
// BUG-1418 (audit CIV-6): the claim a city of the player civilization gets at the host's refresh. has_old/old: its claim
// now; old_absent: that claim's player is not here; owner_key: the key of its owner in the owner table ("" none, not a
// player); owner_shared: the shared capital; alone: the host plays alone (fix on): its own deal claims nothing.
// Returns "" for no claim.
inline std::string city_claim(bool has_old, const std::string& old, bool old_absent, bool owner_shared,
                              const std::string& owner_key, bool alone)
{
    if (has_old && old != "shared" && old_absent)
        return old; // an absent player's claim stays
    if (alone)
        return has_old ? old : std::string(); // the claim it has stays, the solo deal gives none
    if (owner_shared)
        return "shared";
    return owner_key;
}
// BUG-1418 (CIV-6 B): `coop.store adopt` gives the adopted player its claimed cities of the player civ at once, never the
// capital (dealt by host_assign_cities)
inline bool adopt_takes_city(bool listed, bool capital) { return listed && !capital; }
// BUG-1634: in Civ Together mode, host_assign_cities() must never leave any present player with 0 usable cities
// (e.g. after captures/recaptures when a free non-capital city is still owned by host and capital is not kShared).
// Returns true if any present player has no city in `owners` and the capital is not kShared.
inline bool any_player_cityless(const std::vector<uint8_t>& players, const std::vector<uint8_t>& owners)
{
    if (players.empty() || owners.empty())
        return false;
    if (owners[0] == kShared)
        return false;
    for (uint8_t p : players) {
        bool has_any = false;
        for (uint8_t o : owners)
            if (o == p) {
                has_any = true;
                break;
            }
        if (!has_any)
            return true;
    }
    return false;
}
// the waiting removals, once a frame: one the game removed first (not listed) is dropped, a held live one waits;
// BUG-2032: a vehicle marked kVDead==1 still listed in the game must still reach kill_local (Vehicle_Remove)
inline bool pump_waits(bool listed, bool dead, bool held) { return listed && !dead && held; }
inline bool pump_kills(bool listed, bool /*dead*/) { return listed; }
// BUG-0151: while the host is away (its main menu) a guest's vehicles run their own AI and its orders go to its game
inline bool local_play(bool fix, bool guest, bool host_away) { return fix && guest && host_away; }
// BUG-1478 (CIV-5, civ.local_play_gate): the guest hooks that hand the player civilization's income, the NPC growth and
// founding, the AI's vehicles, captures, city purchases and superweapons to the host's game hold only while the guest
// plays the host's Civ world: a guest in another Civ world of its own (BUG-0231) plays it with its own game. The host
// being away (its menu, BUG-0151) is not "elsewhere": those hooks still hold then (BUG-0878's held commands). Off: they
// hold in every Civ world (0.7.16.1).
inline bool guest_holds(bool gate_fix, bool guest, bool in_civ, bool elsewhere)
{
    return guest && in_civ && !(gate_fix && elsewhere);
}
// the host takes a guest's superweapon, city purchase or capture only from a guest in its world (gate on)
inline bool host_takes_world_cmd(bool gate_fix, bool peer_elsewhere) { return !(gate_fix && peer_elsewhere); }
// WP-C1 (BUG-1273): whose species line a city's citizens take: the owner's when it is a guest (a player id, not the
// host 0) and the session plays own creatures (creature.mode own); the host's cities, the shared capital (its founder's:
// the host's), NPC cities and cities of nobody keep the civilization's species (-1)
inline int citizen_line_owner(uint8_t owner, bool own_mode, int max_players)
{
    if (!own_mode || owner == 0 || owner >= max_players)
        return -1;
    return owner;
}

// ---------------- audit 0.7.15.5, WP-V1 of 0.7.17 ----------------

// BUG-1479 (audit CIV-10): the guest's answer to the host's specialty question reaches every city's listener with one
// data pointer. The first listener takes it (Take) and closes the question; the same data at the next listeners is
// dropped (Drop) whether the question is still open or not. Anything else is the game's (Pass). fix off (0.7.16.1):
// the repeat was dropped only while the question was open, so the next listeners passed it to the game's listener,
// which applied the stale capture type of the player civ's last captured city and resumed the box's pause again.
enum class SpecAnswer { Take, Drop, Pass };
inline SpecAnswer spec_answer(bool fix, bool open, bool same_data)
{
    if (same_data && (open || fix))
        return SpecAnswer::Drop;
    return open ? SpecAnswer::Take : SpecAnswer::Pass;
}
// BUG-1480 (audit CIV-11): a guest's CMD_SPACE_BUILD on a host outside Civ goes to the Space planner path (built now,
// or kept until this game is on that planet) by the command; fix off (0.7.16.1): only while the host's game is in
// Space, else into the Civ command hold, which runs only in Civ (the paid building never came). The command's first
// byte 5 is also a Civ guest's superweapon request (u8 5, u32 type, 3 x f32: 17 bytes), which must stay in the Civ hold
// while the host is in a Civ editor: outside Space the space build is told by its size (u8 5, u32 place, u32 noun,
// 6 x f32: 33 bytes).
constexpr size_t kSpaceBuildBytes = 1 + 4 + 4 + 6 * 4, kSuperRequestBytes = 1 + 4 + 3 * 4;
inline bool space_build_routed(bool fix, bool in_space, size_t bytes)
{
    return in_space || (fix && bytes == kSpaceBuildBytes);
}
// BUG-1481 (audit CIV-15 a): a local vehicle a host mirror waits to bind until the host's design answer comes (BUG-0647)
// is not one of this game's own extras: the sweep of a complete cycle spares it. fix off (0.7.16.1): removed, and a
// new mirror made on a later cycle
inline bool sweep_spares(bool fix, bool waits_design) { return fix && waits_design; }

// ---------------- vehicle burst kinematics (BUG-0438) ----------------
// 20 Hz kinematics stream for moving Civ vehicles (MSG_CIV_STATE chunk kVehKinChunk 0xF8, chunks 0, civ 1.3+) and
// loss-burst lead adaptation:
// - A packet-number gap (seq_gap) proves packet loss on the wire (distinct from a host hitch, where seq advances by 1)
//   and arms a burst window (kVehBurstHold s) during which extrapolation uses a longer knee/tau/cap.
// - Outside a burst window the tight kVehLead (0.30 s) and normal fall_time stay active so a host hitch never overshoots.
constexpr double kVehKinPeriod = 0.05;     // 20 Hz moving-vehicle kinematics rate
constexpr double kVehStopTail = 0.30;      // keep sending 0.3 s after a stop so vel=0 arrives promptly
constexpr double kVehBurstHold = 4.0;      // s: burst-loss window after a seq/cycle gap
constexpr double kVehBurstLead = 0.55;     // s: max extrapolation during a confirmed loss burst
constexpr double kVehBurstKnee = 0.35;     // s: full-speed horizon before exponential decay in a burst
constexpr double kVehBurstTau = 0.25;      // s: decay time constant in a burst

inline bool seq_gap(uint16_t prev, uint16_t cur)
{
    uint16_t d = (uint16_t)(cur - prev);
    return d > 1u && d < 64u;
}

// Compute vehicle extrapolation time (s) from state age, one-way latency, and normal horizon knee.
// `fall_on` is drive.lead_fall; `burst_fix` is civ.veh_burst; `in_burst` is true inside the gap-armed burst window.
inline double veh_extrap_time(double age, double latency, double knee, bool in_burst, bool burst_fix,
                              double max_ahead, double fall_tau, bool fall_on)
{
    double a0 = std::max(age + latency, 0.0);
    bool burst = burst_fix && in_burst;
    double eff_knee = (burst ? std::max(knee, kVehBurstKnee) : knee) + latency;
    double eff_tau = burst ? kVehBurstTau : fall_tau;
    double eff_cap = burst ? std::max(max_ahead, kVehBurstLead) : max_ahead;
    if (fall_on && a0 > eff_knee)
        a0 = eff_knee + eff_tau * (1.0 - std::exp(-(a0 - eff_knee) / eff_tau));
    return std::min(a0, eff_cap);
}

// Pick a clean host vehicle velocity: prefer cLocomotiveObject::mVelocity when finite, non-trivial, and within
// max_speed; else fall back to host-side finite-difference (pos - prev_pos) / dt (zero network jitter).
inline void veh_vel_pick(const float loco[3], const float pos[3], const float prev[3], bool have_prev, double dt,
                         float max_speed, float out[3])
{
    auto ok_vec = [&](const float v[3]) {
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))
            return false;
        float s2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
        return max_speed <= 0.f || s2 <= max_speed * max_speed;
    };
    float ls2 = loco[0] * loco[0] + loco[1] * loco[1] + loco[2] * loco[2];
    if (ok_vec(loco) && ls2 > 0.04f) { // > 0.2 m/s from locomotion
        out[0] = loco[0];
        out[1] = loco[1];
        out[2] = loco[2];
        return;
    }
    if (have_prev && dt > 0.005 && dt < 0.5) {
        float fd[3] = {(pos[0] - prev[0]) / (float)dt, (pos[1] - prev[1]) / (float)dt, (pos[2] - prev[2]) / (float)dt};
        if (ok_vec(fd)) {
            out[0] = fd[0];
            out[1] = fd[1];
            out[2] = fd[2];
            return;
        }
    }
    out[0] = out[1] = out[2] = 0.f;
}

// Whether a vehicle should be included in the 20 Hz kinematics packet: moving now, moved since last send, or just stopped.
inline bool veh_kin_send(const float vel[3], const float pos[3], const float last_pos[3], bool have_last,
                         double now, double last_moving_at)
{
    float v2 = vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2];
    if (v2 > 0.09f) // > 0.3 m/s
        return true;
    if (have_last) {
        float dx = pos[0] - last_pos[0], dy = pos[1] - last_pos[1], dz = pos[2] - last_pos[2];
        if (dx * dx + dy * dy + dz * dz > 0.0025f) // > 0.05 m
            return true;
    }
    return last_moving_at > 0.0 && now - last_moving_at <= kVehStopTail;
}

// ---------------- standing city citizen gestures (BUG-1231) ----------------
// On the host, standing city citizens play idle 0x02481DE5 or gestures (0x04A1DD75, 0x04A3442D, 0x050B5AB8, ...).
// A guest's bound copy plays none of those on its own; worldobj.cpp carries the host citizen's drawn animation in the
// citizen snapshot's u32 state field and mirrors standing gestures here.
constexpr uint32_t kCitizenRunAnim = 0x02481DB0u;
constexpr uint32_t kCitizenIdleAnim = 0x02481DE5u;
constexpr uint32_t kCitizenGoneState = ~0u;

inline bool is_citizen_gesture(uint32_t anim)
{
    return anim != 0 && anim != kCitizenGoneState && anim != kCitizenRunAnim && anim != kCitizenIdleAnim;
}

enum class CitizenAnimAction : uint8_t { Keep, PlayGesture, EndToIdle };

inline CitizenAnimAction citizen_gesture_step(bool fix, bool moving, uint32_t local_anim, uint32_t host_anim,
                                              uint32_t& last_gesture, double& gesture_at, double now,
                                              double repeat_gap = 1.5)
{
    if (moving) {
        last_gesture = 0;
        return CitizenAnimAction::Keep;
    }
    if (!fix || host_anim == 0 || host_anim == kCitizenGoneState)
        return CitizenAnimAction::Keep;
    if (is_citizen_gesture(host_anim)) {
        if (local_anim == host_anim)
            return CitizenAnimAction::Keep;
        if (host_anim != last_gesture || now - gesture_at >= repeat_gap) {
            last_gesture = host_anim;
            gesture_at = now;
            return CitizenAnimAction::PlayGesture;
        }
        return CitizenAnimAction::Keep;
    }
    last_gesture = 0;
    if (host_anim == kCitizenIdleAnim && is_citizen_gesture(local_anim))
        return CitizenAnimAction::EndToIdle;
    return CitizenAnimAction::Keep;
}

// ---------------- friendly fire (BUG-0899) ----------------

enum class FfGate : uint8_t { Normal = 0, Allow = 1, Block = 2 };

// Cross-player damage gate for vehicles and cities inside the shared player civilization.
inline FfGate ff_damage_gate(bool ff_on, uint8_t att_owner, uint8_t vic_owner, uint8_t max_players = 8)
{
    if (att_owner < max_players && vic_owner < max_players && att_owner != vic_owner)
        return ff_on ? FfGate::Allow : FfGate::Block;
    return FfGate::Normal;
}

// True when a military vehicle (purpose == 0) of `att_owner` may take an FF attack order against `vic_owner`.
inline bool can_ff_order(bool ff_on, uint8_t att_owner, uint8_t vic_owner, int purpose, uint8_t max_players = 8)
{
    return ff_on && purpose == 0 && att_owner < max_players && vic_owner < max_players && att_owner != vic_owner;
}

// ---------------- Space colony planner atomic sync (BUG-1627) ----------------
// Bidirectional Space colony city planner diff on MSG_CIV_CMD (zero wire protocol bump):
// syncs building removals, moves, additions (with raw ResourceKey model_key[3]), and turret removals/additions.
constexpr uint8_t kCmdSpacePlannerSync = 12;
constexpr size_t kSpacePlannerMaxItems = 32;
constexpr double kSpacePlannerLandGuard = 5.0;

struct SpaceVec3 {
    float x = 0.f, y = 0.f, z = 0.f;
};

struct SpaceSnapBuilding {
    uintptr_t token = 0;
    uint32_t noun = 0;
    SpaceVec3 pos{};
    uint32_t model_key[3] = {0, 0, 0};
};

struct SpaceSnapTurret {
    uintptr_t token = 0;
    SpaceVec3 pos{};
};

struct SpacePlannerRemoved {
    uint32_t noun = 0;
    SpaceVec3 pos{};
};

struct SpacePlannerMoved {
    uint32_t noun = 0;
    SpaceVec3 from{};
    SpaceVec3 to{};
};

struct SpacePlannerAdded {
    uint32_t noun = 0;
    SpaceVec3 pos{};
    uint32_t model_key[3] = {0, 0, 0};
};

struct SpacePlannerSyncMsg {
    uint32_t place = 0;
    SpaceVec3 city_pos{};
    std::vector<SpacePlannerRemoved> removed;
    std::vector<SpacePlannerMoved> moved;
    std::vector<SpacePlannerAdded> added;
    std::vector<SpaceVec3> removed_turrets;
    int8_t turret_delta = 0;

    bool empty() const
    {
        return removed.empty() && moved.empty() && added.empty() && removed_turrets.empty() && turret_delta == 0;
    }
};

inline bool space_finite(const SpaceVec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline float space_dist2(const SpaceVec3& a, const SpaceVec3& b)
{
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

inline SpacePlannerSyncMsg diff_space_planner(uint32_t place, const SpaceVec3& city_pos,
                                              const std::vector<SpaceSnapBuilding>& before_b,
                                              const std::vector<SpaceSnapBuilding>& after_b,
                                              const std::vector<SpaceSnapTurret>& before_t,
                                              const std::vector<SpaceSnapTurret>& after_t)
{
    SpacePlannerSyncMsg msg;
    msg.place = place;
    msg.city_pos = city_pos;

    for (const auto& ob : before_b) {
        const SpaceSnapBuilding* match = nullptr;
        for (const auto& nb : after_b) {
            if (nb.token == ob.token && nb.noun == ob.noun) {
                match = &nb;
                break;
            }
        }
        if (!match) {
            if (msg.removed.size() < kSpacePlannerMaxItems)
                msg.removed.push_back({ob.noun, ob.pos});
        } else if (space_dist2(ob.pos, match->pos) > 4.0f) {
            if (msg.moved.size() < kSpacePlannerMaxItems)
                msg.moved.push_back({ob.noun, ob.pos, match->pos});
        }
    }

    for (const auto& nb : after_b) {
        bool existed = false;
        for (const auto& ob : before_b) {
            if (ob.token == nb.token && ob.noun == nb.noun) {
                existed = true;
                break;
            }
        }
        if (!existed && msg.added.size() < kSpacePlannerMaxItems) {
            SpacePlannerAdded a;
            a.noun = nb.noun;
            a.pos = nb.pos;
            a.model_key[0] = nb.model_key[0];
            a.model_key[1] = nb.model_key[1];
            a.model_key[2] = nb.model_key[2];
            msg.added.push_back(a);
        }
    }

    for (const auto& ot : before_t) {
        bool still_in = false;
        for (const auto& nt : after_t) {
            if (nt.token == ot.token) {
                still_in = true;
                break;
            }
        }
        if (!still_in && msg.removed_turrets.size() < kSpacePlannerMaxItems)
            msg.removed_turrets.push_back(ot.pos);
    }

    int td = (int)after_t.size() - (int)before_t.size();
    msg.turret_delta = (int8_t)std::max(-32, std::min(32, td));
    return msg;
}

inline void write_space_planner_sync(net::Writer& w, const SpacePlannerSyncMsg& msg)
{
    w.u8(kCmdSpacePlannerSync);
    w.u32(msg.place);
    w.f32(msg.city_pos.x);
    w.f32(msg.city_pos.y);
    w.f32(msg.city_pos.z);

    uint8_t nr = (uint8_t)std::min(msg.removed.size(), kSpacePlannerMaxItems);
    w.u8(nr);
    for (uint8_t i = 0; i < nr; i++) {
        w.u32(msg.removed[i].noun);
        w.f32(msg.removed[i].pos.x);
        w.f32(msg.removed[i].pos.y);
        w.f32(msg.removed[i].pos.z);
    }

    uint8_t nm = (uint8_t)std::min(msg.moved.size(), kSpacePlannerMaxItems);
    w.u8(nm);
    for (uint8_t i = 0; i < nm; i++) {
        w.u32(msg.moved[i].noun);
        w.f32(msg.moved[i].from.x);
        w.f32(msg.moved[i].from.y);
        w.f32(msg.moved[i].from.z);
        w.f32(msg.moved[i].to.x);
        w.f32(msg.moved[i].to.y);
        w.f32(msg.moved[i].to.z);
    }

    uint8_t na = (uint8_t)std::min(msg.added.size(), kSpacePlannerMaxItems);
    w.u8(na);
    for (uint8_t i = 0; i < na; i++) {
        w.u32(msg.added[i].noun);
        w.f32(msg.added[i].pos.x);
        w.f32(msg.added[i].pos.y);
        w.f32(msg.added[i].pos.z);
        w.u32(msg.added[i].model_key[0]);
        w.u32(msg.added[i].model_key[1]);
        w.u32(msg.added[i].model_key[2]);
    }

    uint8_t nrt = (uint8_t)std::min(msg.removed_turrets.size(), kSpacePlannerMaxItems);
    w.u8(nrt);
    for (uint8_t i = 0; i < nrt; i++) {
        w.f32(msg.removed_turrets[i].x);
        w.f32(msg.removed_turrets[i].y);
        w.f32(msg.removed_turrets[i].z);
    }

    w.u8((uint8_t)msg.turret_delta);
}

// Reader expects caller to have already consumed the kCmdSpacePlannerSync command byte.
inline bool read_space_planner_sync(net::Reader& r, SpacePlannerSyncMsg& out)
{
    out = SpacePlannerSyncMsg{};
    out.place = r.u32();
    out.city_pos.x = r.f32();
    out.city_pos.y = r.f32();
    out.city_pos.z = r.f32();
    if (!r.ok() || (out.place & 0x40000000u) == 0 || !space_finite(out.city_pos))
        return false;

    uint8_t nr = r.u8();
    if (!r.ok() || nr > kSpacePlannerMaxItems)
        return false;
    out.removed.resize(nr);
    for (uint8_t i = 0; i < nr; i++) {
        out.removed[i].noun = r.u32();
        out.removed[i].pos.x = r.f32();
        out.removed[i].pos.y = r.f32();
        out.removed[i].pos.z = r.f32();
        if (!r.ok() || !space_finite(out.removed[i].pos))
            return false;
    }

    uint8_t nm = r.u8();
    if (!r.ok() || nm > kSpacePlannerMaxItems)
        return false;
    out.moved.resize(nm);
    for (uint8_t i = 0; i < nm; i++) {
        out.moved[i].noun = r.u32();
        out.moved[i].from.x = r.f32();
        out.moved[i].from.y = r.f32();
        out.moved[i].from.z = r.f32();
        out.moved[i].to.x = r.f32();
        out.moved[i].to.y = r.f32();
        out.moved[i].to.z = r.f32();
        if (!r.ok() || !space_finite(out.moved[i].from) || !space_finite(out.moved[i].to))
            return false;
    }

    uint8_t na = r.u8();
    if (!r.ok() || na > kSpacePlannerMaxItems)
        return false;
    out.added.resize(na);
    for (uint8_t i = 0; i < na; i++) {
        out.added[i].noun = r.u32();
        out.added[i].pos.x = r.f32();
        out.added[i].pos.y = r.f32();
        out.added[i].pos.z = r.f32();
        out.added[i].model_key[0] = r.u32();
        out.added[i].model_key[1] = r.u32();
        out.added[i].model_key[2] = r.u32();
        if (!r.ok() || !space_finite(out.added[i].pos))
            return false;
    }

    uint8_t nrt = r.u8();
    if (!r.ok() || nrt > kSpacePlannerMaxItems)
        return false;
    out.removed_turrets.resize(nrt);
    for (uint8_t i = 0; i < nrt; i++) {
        out.removed_turrets[i].x = r.f32();
        out.removed_turrets[i].y = r.f32();
        out.removed_turrets[i].z = r.f32();
        if (!r.ok() || !space_finite(out.removed_turrets[i]))
            return false;
    }

    int8_t td = (int8_t)r.u8();
    if (!r.ok() || td < -32 || td > 32)
        return false;
    out.turret_delta = td;
    return true;
}

enum class SpaceHoldAction : uint8_t { Wait = 0, Apply = 1, Drop = 2 };

inline SpaceHoldAction space_planner_hold_step(uint32_t item_world, uint32_t cur_world, uint32_t item_place,
                                               uint32_t cur_place, double since_land, bool planner_open, double now,
                                               double next_try)
{
    if (item_world != cur_world)
        return SpaceHoldAction::Drop;
    if ((cur_place & 0x40000000u) == 0 || cur_place != item_place)
        return SpaceHoldAction::Wait;
    if (since_land < kSpacePlannerLandGuard)
        return SpaceHoldAction::Wait;
    if (planner_open)
        return SpaceHoldAction::Wait;
    if (next_try > 0.0 && now < next_try)
        return SpaceHoldAction::Wait;
    return SpaceHoldAction::Apply;
}

enum class FfStep : uint8_t { Wait = 0, Move = 1, Fire = 2 };

inline FfStep ff_combat_step(float dist, float range, double now, double next_move, double next_fire)
{
    if (dist > range)
        return now >= next_move ? FfStep::Move : FfStep::Wait;
    return now >= next_fire ? FfStep::Fire : FfStep::Wait;
}

// ---------------- GD-58: Together trade pair fairness & Military Governor PvE vehicle bonus ----------------
struct TradePairCand {
    uint8_t owner_a = 0;
    uint8_t owner_b = 0;
    int city_a = 0;
    int city_b = 0;
    bool has_route = false;
};

// Select up to `max_pairs` cross-player city trade pairs deterministically, prioritizing pairs with active
// live trade routes and distributing round-robin across distinct (owner_a, owner_b) pairs so a city-rich
// player cannot starve other player pairs out of the cap.
inline std::vector<TradePairCand> select_fair_trade_pairs(std::vector<TradePairCand> cands, size_t max_pairs = 8)
{
    std::vector<TradePairCand> out;
    if (cands.empty() || max_pairs == 0)
        return out;
    for (auto& c : cands) {
        if (c.owner_a > c.owner_b) {
            std::swap(c.owner_a, c.owner_b);
            std::swap(c.city_a, c.city_b);
        }
    }
    std::sort(cands.begin(), cands.end(), [](const TradePairCand& x, const TradePairCand& y) {
        if (x.owner_a != y.owner_a)
            return x.owner_a < y.owner_a;
        if (x.owner_b != y.owner_b)
            return x.owner_b < y.owner_b;
        if (x.has_route != y.has_route)
            return x.has_route > y.has_route; // active route pairs first within each player pair
        if (x.city_a != y.city_a)
            return x.city_a < y.city_a;
        return x.city_b < y.city_b;
    });
    // Group sorted candidates into contiguous buckets per distinct (owner_a, owner_b) pair
    struct Bucket {
        size_t pos = 0;
        size_t end = 0;
    };
    std::vector<Bucket> buckets;
    for (size_t i = 0; i < cands.size();) {
        size_t j = i + 1;
        while (j < cands.size() && cands[j].owner_a == cands[i].owner_a && cands[j].owner_b == cands[i].owner_b)
            j++;
        buckets.push_back({i, j});
        i = j;
    }
    // Round-robin across buckets until max_pairs reached or all buckets exhausted
    bool progress = true;
    while (out.size() < max_pairs && progress) {
        progress = false;
        for (auto& b : buckets) {
            if (b.pos < b.end && out.size() < max_pairs) {
                out.push_back(cands[b.pos++]);
                progress = true;
            }
        }
    }
    return out;
}

// GD-58: apply Military Governor +25% vehicle damage bonus to both PvE and FF hits in Together mode.
inline float vehicle_military_damage(float dmg, bool rivals_active, uint8_t attacker_pid, int attacker_role,
                                     uint8_t max_players = 4)
{
    if (!rivals_active && attacker_pid < max_players && attacker_role == 1 && std::isfinite(dmg) && dmg > 0.0f)
        return dmg * 1.25f;
    return dmg;
}

// ---------------- GD-59: Together mode vehicle slot floor per present player ----------------
// Reserves floor(total_slots / num_players) slots for every present player when num_players > 1 so one
// player cannot buy 100% of the shared cap and lock teammates out.
inline int reserved_vehicle_slots_for_others(int total_slots, int num_players, int buyer_owned,
                                             const std::vector<int>& other_owned)
{
    if (num_players <= 1 || total_slots < num_players)
        return 0;
    int floor_per_player = total_slots / num_players;
    if (floor_per_player <= 0 || buyer_owned < floor_per_player)
        return 0;
    int reserved = 0;
    for (int o : other_owned)
        if (o < floor_per_player)
            reserved += (floor_per_player - o);
    return reserved;
}

inline bool vehicle_cap_floor_blocked(int total_slots, int slots_left, int num_players, int buyer_owned,
                                      const std::vector<int>& other_owned)
{
    if (slots_left <= 0)
        return true;
    int reserved = reserved_vehicle_slots_for_others(total_slots, num_players, buyer_owned, other_owned);
    return reserved > 0 && slots_left <= reserved;
}

// ---------------- GD-60: Together mode City Alarm cooldown & speed boost rules ----------------
constexpr double kAlarmCooldown = 60.0;      // GD-60: 60 s per-city alarm cooldown
constexpr double kAlarmBoostDuration = 20.0; // boost duration stays 20 s

// Returns the alarm speed multiplier for a vehicle within 600 m of the attacked city (0.0f = no boost):
// - NPC vehicles (when fix_players is on): 0.0f
// - Economic traders (purpose == 2): 0.0f (combat/armed vehicles only)
// - Defending city owner's own combat vehicles (owner != kShared && veh_owner == city_owner): 1.25f (+25%)
// - Teammates rushing to defend (or any player's combat vehicle when city_owner == kShared): 1.5f (+50%)
inline float alarm_speed_multiplier(uint8_t veh_owner, uint8_t city_owner, int purpose, bool fix_players)
{
    if (fix_players && veh_owner >= kNpc)
        return 0.0f;
    if (purpose == 2)
        return 0.0f;
    if (city_owner != kShared && veh_owner == city_owner)
        return 1.25f;
    return 1.5f;
}

// ---------------- BUG-2033: City Planner pause/resume toast debounce ----------------
// Keeps synchronous pause protection intact while suppressing pause/resume toast spam for brief (<1.5 s) peeks.
enum class PlannerToastEvent : uint8_t { None = 0, ShowPause = 1, ShowResume = 2 };

struct PlannerToastDebounce {
    static constexpr double kGraceSecs = 1.5;
    bool holding = false;
    bool shown = false;
    double started_at = 0.0;

    void reset()
    {
        holding = false;
        shown = false;
        started_at = 0.0;
    }

    PlannerToastEvent step(bool planner_holding, double now, bool emit_resume_allowed = true)
    {
        if (planner_holding) {
            if (!holding) {
                holding = true;
                shown = false;
                started_at = now;
                return PlannerToastEvent::None;
            }
            if (!shown && now - started_at >= kGraceSecs) {
                shown = true;
                return PlannerToastEvent::ShowPause;
            }
            return PlannerToastEvent::None;
        }
        if (holding) {
            bool was_shown = shown;
            reset();
            if (was_shown && emit_resume_allowed)
                return PlannerToastEvent::ShowResume;
        }
        return PlannerToastEvent::None;
    }
};

// ---------------- BUG-2043: Spice geyser capture progress & hostile derrick takeover codec ----------------
constexpr uint16_t kGeyserClaimDurationMs = 5000;

struct GeyserCaptureRow {
    uint8_t node_idx = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    uint8_t claiming_active = 0;
    uint32_t claiming_pol = 0xFFFFFFFFu;
    uint16_t claiming_veh_id = 0;
    uint16_t elapsed_ms = 0;
    uint32_t hostile_pol[3] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    float hostile_prog[3] = {0.0f, 0.0f, 0.0f};
};

inline float clamp_hostile_progress(float p)
{
    if (!std::isfinite(p) || p <= 0.0f)
        return 0.0f;
    if (p >= 1.0f)
        return 1.0f;
    return p;
}

inline uint16_t clamp_geyser_elapsed_ms(uint32_t ms)
{
    return ms > kGeyserClaimDurationMs ? kGeyserClaimDurationMs : (uint16_t)ms;
}

inline bool geyser_capture_row_active(const GeyserCaptureRow& row)
{
    if (row.claiming_active != 0)
        return true;
    for (int k = 0; k < 3; k++)
        if (clamp_hostile_progress(row.hostile_prog[k]) > 0.0001f)
            return true;
    return false;
}

inline void write_geyser_capture_row(net::Writer& w, const GeyserCaptureRow& row)
{
    w.u8(row.node_idx);
    w.f32(row.x);
    w.f32(row.y);
    w.f32(row.z);
    w.u8(row.claiming_active ? 1u : 0u);
    w.u32(row.claiming_active ? row.claiming_pol : 0xFFFFFFFFu);
    w.u16(row.claiming_active ? row.claiming_veh_id : 0u);
    w.u16(row.claiming_active ? clamp_geyser_elapsed_ms(row.elapsed_ms) : 0u);
    for (int k = 0; k < 3; k++) {
        float p = clamp_hostile_progress(row.hostile_prog[k]);
        w.u32(p > 0.0f ? row.hostile_pol[k] : 0xFFFFFFFFu);
        w.f32(p);
    }
}

inline bool read_geyser_capture_row(net::Reader& r, GeyserCaptureRow& out)
{
    out = GeyserCaptureRow{};
    out.node_idx = r.u8();
    out.x = r.f32();
    out.y = r.f32();
    out.z = r.f32();
    uint8_t ca = r.u8();
    out.claiming_active = ca ? 1u : 0u;
    out.claiming_pol = r.u32();
    out.claiming_veh_id = r.u16();
    out.elapsed_ms = clamp_geyser_elapsed_ms(r.u16());
    for (int k = 0; k < 3; k++) {
        out.hostile_pol[k] = r.u32();
        float raw = r.f32();
        if (!r.ok())
            return false;
        out.hostile_prog[k] = clamp_hostile_progress(raw);
        if (out.hostile_prog[k] <= 0.0f)
            out.hostile_pol[k] = 0xFFFFFFFFu;
    }
    if (!r.ok() || !std::isfinite(out.x) || !std::isfinite(out.y) || !std::isfinite(out.z))
        return false;
    if (!out.claiming_active) {
        out.claiming_pol = 0xFFFFFFFFu;
        out.claiming_veh_id = 0;
        out.elapsed_ms = 0;
    }
    return true;
}

// ---------------- BUG-2044: Civ vehicle roster owner filter & order-badge packing ----------------
// In Civ Together, skip adding right-rail roster tiles for vehicles owned by another player
// (and on Guest, defer unbound local vehicles with owner == kNoOwner until gv_bind assigns ownership).
inline bool roster_should_skip_tile(bool is_guest, uint8_t owner, uint8_t my_id)
{
    if (owner < kNpc && !owns(owner, my_id))
        return true;
    if (is_guest && owner == kNoOwner)
        return true;
    return false;
}

inline uint8_t pack_veh_roster_status(int order_type, bool under_attack)
{
    uint8_t ot = (order_type >= 0 && order_type <= 15) ? (uint8_t)order_type : 0u;
    return (uint8_t)((ot & 0x0Fu) | (under_attack ? 0x10u : 0u));
}

inline int unpack_veh_roster_order(uint8_t packed) { return (int)(packed & 0x0Fu); }

inline bool unpack_veh_roster_alert(uint8_t packed) { return (packed & 0x10u) != 0u; }

// Exact icon ID lookup matching cCivUI_UpdateVehicleOrderIcon (0x00CE95E0); returns 0 when idle/default.
inline uint32_t veh_order_icon_id(int order_type, int purpose)
{
    switch (order_type) {
    case 1:
        if (purpose == 0)
            return 0x05D68776u;
        if (purpose == 1)
            return 0x05D687F1u;
        if (purpose == 2)
            return 0x05D68802u;
        return 0x05D68816u;
    case 2:
        return 0x05D68851u;
    case 3:
        return 0x05D688BCu;
    case 4:
        return 0x05D68BB2u;
    case 5:
        return 0x06032276u;
    case 6:
        return 0x05D68C7Eu;
    case 7:
        return 0x05D68EEDu;
    case 8:
        return 0x05D68F22u;
    case 9:
    case 10:
    case 11:
        return 0x05D68C25u;
    default:
        return 0u;
    }
}

// ---------------- BUG-2045: Together SW global lock & floating vehicle HP rollover threshold ----------------
inline bool is_global_sw_type(int sw_type) { return sw_type == 2 || sw_type == 5 || sw_type == 8; }

inline bool veh_hp_rollover_triggered(float prev_hp, float new_hp)
{
    return std::isfinite(prev_hp) && std::isfinite(new_hp) && new_hp > 0.0f && (prev_hp - new_hp) > 0.5f;
}

// ---------------- BUG-2046: Civ Rivals NPC diplomacy comm alerts & Together Guest planet-won transition ----------------
enum class NpcAlertKind : uint8_t {
    None = 0,
    WarDeclared = 1,
    Peace = 2,
    Allied = 3,
    Hostile = 4,
    Custom = 5,
};

constexpr uint32_t kCivCommDialogFileID = 0xDBF385BFu;
// P0-14: Standard civ-level non-$city diplomacy/greeting dialog in 0xDBF385BF (verified _at_00ae0000.cpp:6148
// and _at_00bf0000.cpp:2109). Adapts to live relationship and works safely with either a valid cCity* or nullptr.
constexpr uint32_t kCivCommGreetingDialogID = 0x942BFB93u;

inline NpcAlertKind detect_npc_comm_alert(float old_rel, float new_rel)
{
    if (!std::isfinite(old_rel) || !std::isfinite(new_rel))
        return NpcAlertKind::None;
    if (old_rel > -5.0f && new_rel <= -5.0f)
        return NpcAlertKind::WarDeclared;
    if (old_rel <= -5.0f && new_rel > -4.0f)
        return NpcAlertKind::Peace;
    if (old_rel < 3.0f && new_rel >= 3.0f)
        return NpcAlertKind::Allied;
    if (old_rel >= -2.5f && new_rel <= -3.0f && new_rel > -5.0f)
        return NpcAlertKind::Hostile;
    return NpcAlertKind::None;
}

// P0-14: Dialog IDs in 0xDBF385BF that require a non-null topic cCity* (for $city token or DoCivCommAction
// city->GetCivilization() dereferences, SPCivComm.cpp:613..800). Never send these with target == nullptr.
inline bool is_city_topic_comm_dialog(uint32_t dialog_id)
{
    switch (dialog_id) {
    case 0x1583D650u: // post-action reply: hired war on $city
    case 0x92C5EBBCu: // post-action reply: alliance joined against $city
    case 0x16952A08u: // post-action reply: alliance against $city
    case 0x9C22B3AEu: // post-action reply: broke alliance against $city
    case 0x1C89B8DAu: // post-action reply: joined alliance against $city
    case 0x1AA5BFF0u: // NPC offer to attack $city
    case 0x18371572u: // NPC request to declare war on $city
    case 0x2FC95198u: // tribute/hire cost prompt for $city
    case 0x832B3AA4u: // incoming trade route proposal for $city
    case 0xE05D0481u: // city-buy negotiation for $city
        return true;
    default:
        return false;
    }
}

inline uint32_t npc_alert_dialog_id(NpcAlertKind kind)
{
    switch (kind) {
    case NpcAlertKind::WarDeclared:
    case NpcAlertKind::Peace:
    case NpcAlertKind::Allied:
    case NpcAlertKind::Hostile:
    case NpcAlertKind::Custom:
        return kCivCommGreetingDialogID;
    case NpcAlertKind::None:
    default:
        return 0u;
    }
}

// P0-14: Resolve a safe Guest comm dialog ID for an incoming NpcCommAlertMsg.
// Relation-transition alerts (War/Peace/Allied/Hostile) always use the civ-level greeting dialog (never legacy
// post-action $city reply IDs); custom alerts requiring a $city topic fall back when no valid cCity* is available.
inline uint32_t resolve_guest_npc_alert_dialog(NpcAlertKind kind, uint32_t wire_dialog_id, bool has_topic_city)
{
    if (kind == NpcAlertKind::None)
        return 0u;
    if (kind != NpcAlertKind::Custom)
        return kCivCommGreetingDialogID;
    if (wire_dialog_id == 0u)
        return kCivCommGreetingDialogID;
    if (is_city_topic_comm_dialog(wire_dialog_id) && !has_topic_city)
        return kCivCommGreetingDialogID;
    return wire_dialog_id;
}

struct NpcCommAlertMsg {
    uint32_t npc_pol = 0;
    uint8_t kind = 0;
    uint32_t file_id = kCivCommDialogFileID;
    uint32_t dialog_id = 0;
};

inline void write_npc_comm_alert(net::Writer& w, const NpcCommAlertMsg& m)
{
    w.u32(m.npc_pol);
    w.u8(m.kind);
    w.u32(m.file_id);
    w.u32(m.dialog_id);
}

inline bool read_npc_comm_alert(net::Reader& r, NpcCommAlertMsg& out)
{
    out = NpcCommAlertMsg{};
    out.npc_pol = r.u32();
    out.kind = r.u8();
    out.file_id = r.u32();
    out.dialog_id = r.u32();
    if (!r.ok() || !out.npc_pol || out.npc_pol == 0xFFFFFFFFu || out.kind == 0 ||
        out.kind > (uint8_t)NpcAlertKind::Custom)
        return false;
    return true;
}

inline bool guest_planet_won_transition(bool inited, bool prev_owned, bool cur_owned, bool already_shown)
{
    return inited && !prev_owned && cur_owned && !already_shown;
}

// F9 cannot give away a city mid-edit or fall through to off-screen selected vehicles.
enum class GiveKind : uint8_t { None = 0, Vehicles = 1, City = 2 };
struct GivePick {
    GiveKind kind = GiveKind::None;
    int city_idx = -1;
};

inline GivePick choose_give_target(bool planner_open, bool has_selected_vehicles, bool ui_city_mine, int ui_city_idx)
{
    if (planner_open)
        return {GiveKind::None, -1};
    if (has_selected_vehicles)
        return {GiveKind::Vehicles, -1};
    if (ui_city_mine && ui_city_idx >= 0)
        return {GiveKind::City, ui_city_idx};
    return {GiveKind::None, -1};
}

// BUG-2075: Civ building design IDs (City Hall, House, Factory, Entertainment).
inline bool is_civ_building_design(uint32_t did)
{
    return did == 0x99E92F05u || did == 0x4E3F7777u || did == 0x47C10953u || did == 0x72C49181u;
}

// BUG-2075: In Together mode, civ_own_designs only applies a guest's personal building designs to
// cities owned by that guest (owner == my_id), not to the shared capital (kShared) or host cities.
// Vehicles purchased by the guest always belong to the guest, so vehicle tiles still show guest designs.
inline bool should_override_planner_tile_with_own_design(bool rivals_active, uint32_t design_id,
                                                         uint8_t edited_city_owner, uint8_t my_id)
{
    if (rivals_active)
        return true;
    if (!is_civ_building_design(design_id))
        return true;
    return edited_city_owner == my_id;
}

// P1-35: Compute cCity::mConvertPercent (city+0x750) matching retail EP1 SPCity.cpp:12423-12430
// (clamped to [0.0f, 100.0f], capture threshold at 100.0f / EP1 0x00BEABAD).
inline float compute_convert_percent(bool has_converter, int conv_followers, int owner_followers)
{
    if (!has_converter || conv_followers <= 0 || owner_followers < 0)
        return 0.0f;
    int total = conv_followers + owner_followers;
    if (total <= 0)
        return 0.0f;
    float pct = 200.0f * (float)conv_followers / (float)total;
    return std::clamp(pct, 0.0f, 100.0f);
}

// P1-35: Authoritative Host near-threshold check for CMD_CAPTURE (military +0x748 and religious +0x750
// are both clamped to [0.0f, 100.0f], so both use >= 95.0f).
inline bool host_near_capture_threshold(float cap_pct, uint32_t cap_pol, float conv_pct, uint32_t conv_pol,
                                        uint32_t actor_pol)
{
    if (!actor_pol || actor_pol == 0xFFFFFFFFu)
        return false;
    bool mil_near = std::isfinite(cap_pct) && cap_pct >= 95.0f && cap_pol == actor_pol;
    bool rel_near = std::isfinite(conv_pct) && conv_pct >= 95.0f && conv_pol == actor_pol;
    return mil_near || rel_near;
}

// Pass 2 (#302 #5): Gate Advance-to-Space button (0x06453746 -> EP1 0x00CF82C0) BEFORE CVG_UnlockUFO
// increments mLockCount / pauses 0x04BF38A6:
// - Civ Together Guests (synced to Host) cannot advance the Host's planet to Space.
// - Civ Rivals players cannot advance while catch-up timer or Civ Draft is active (or on Guest).
inline bool advance_to_space_blocked(bool active, bool is_guest, bool local_play, bool rivals_active,
                                     bool rivals_blocked)
{
    if (!active)
        return false;
    if (rivals_active)
        return rivals_blocked;
    return is_guest && !local_play;
}

// Pass 2 (#280 VA-P1-07): Right-rail vehicle roster tile action when a Together vehicle changes owner
// (F9 Give, orphan reassignment, or reconnect reclaim).
enum class RosterTileAction : uint8_t { None = 0, Add = 1, Remove = 2 };

inline RosterTileAction roster_owner_change_action(bool rivals_active, uint8_t old_owner, uint8_t new_owner,
                                                   uint8_t my_id)
{
    if (rivals_active || old_owner == new_owner)
        return RosterTileAction::None;
    bool was_mine = owns(old_owner, my_id);
    bool is_mine = owns(new_owner, my_id);
    if (!was_mine && is_mine)
        return RosterTileAction::Add;
    if (was_mine && !is_mine)
        return RosterTileAction::Remove;
    return RosterTileAction::None;
}

// Pass 2 (#278 #11): Non-HP Civ damage types (cultural/conversion, debuff/duration, economic/bribe, DiploDervish)
// that must NOT be multiplied by Together Military Governor (*1.25f) or party::hit() difficulty scaling.
inline bool is_non_hp_civ_damage_type(int dmg_type)
{
    return dmg_type == 0x4 || dmg_type == 0xA || dmg_type == 0xB || dmg_type == 0xE || dmg_type == 0xF ||
           dmg_type == 0x10;
}

// Pass 2 (#302 P2 #7): Only cancel mid-claim cCommodityNode (mMineState == 1) on synced Guests, NEVER on Host
// (even during on_session_end after g_sess.leave() has cleared role() to None).
inline bool should_cancel_guest_claiming_nodes(bool is_guest_now, bool local_play_now, bool was_synced_guest,
                                               bool on_disconnect)
{
    if (is_guest_now && !local_play_now)
        return true;
    return on_disconnect && was_synced_guest;
}

// Pass 3 TC-08 / TC-11: Combined Guest Civ action gate (civlogic::guest_holds does NOT include !local_play()).
// Guest hooks intercepting world Pie Menu actions or city capture completion must pass through during both
// Guest's own Civ world (elsewhere) and Host-away local_play().
inline bool guest_holds_civ_action(bool gate_fix, bool is_guest, bool in_civ, bool elsewhere, bool is_local_play)
{
    return !is_local_play && guest_holds(gate_fix, is_guest, in_civ, elsewhere);
}

// Pass 3 TC-11: Retail cCity::MilitaryCapture (0x00BE9B04) and ReligiousCapture (0x00BEABB5) preserve capture
// and conversion meters strictly below 100.0f. Blocked Guest hooks must only clear meters at >= 100.0f.
inline bool should_clear_blocked_city_capture_meter(float pct)
{
    return std::isfinite(pct) && pct >= 100.0f;
}

// Pass 3 NET-13: Restore Space Together Guest UFO override on kSessionEnd only when NOT latched/live in Space
// Rivals and NOT in own_world::space_other().
inline bool should_restore_guest_ufo_on_session_end(bool latched_rivals, bool live_rivals, bool space_other,
                                                    bool applied, uint32_t orig_inst, uint32_t pending_inst,
                                                    bool in_space)
{
    if (latched_rivals || live_rivals || space_other)
        return false;
    return applied && orig_inst != 0u && pending_inst != 0u && in_space;
}

// BUG-2239 / BUG-1298: Tracks whether a guest's own Civ editor (design editor, outfitter, or
// arrival editor) is still in flight so an offline return after mid-editor disconnect stays owned
// by the guest, while a completed or settled return back in Civ clears cleanly before/at reset.
struct OwnEditorReturnGuard {
    bool open = false;
    bool saw_editor = false;
    bool return_handled = false;
    double opened_at = -100.0;
    double back_at = -1.0;

    void mark_opened(double now)
    {
        open = true;
        saw_editor = false;
        return_handled = false;
        opened_at = now;
        back_at = -1.0;
    }

    void clear()
    {
        open = false;
        saw_editor = false;
        return_handled = false;
        back_at = -1.0;
    }

    void mark_return_handled()
    {
        if (open)
            return_handled = true;
    }

    void tick(double now, bool in_editor, bool in_civ, bool in_load)
    {
        if (!open)
            return;
        if (in_editor) {
            saw_editor = true;
            back_at = -1.0;
            return;
        }
        if (in_civ && saw_editor) {
            if (return_handled) {
                clear();
                return;
            }
            if (back_at < 0.0)
                back_at = now;
            else if (now - back_at > 10.0)
                clear();
            return;
        }
        if ((!in_civ && !in_load) || now - opened_at > 30.0)
            clear();
    }

    void on_session_reset(bool keep_offline, double now)
    {
        if (!keep_offline) {
            clear();
            return;
        }
        if (open && saw_editor && (return_handled || (back_at >= 0.0 && now - back_at >= 1.0)))
            clear();
    }
};

// BUG-2148: FIFO queue for deferred Civ planner syncs keyed by live city identity (LiveRef) and stage epoch.
// Keeps newer planner updates behind older deferred updates for the same city and world across the closing frame
// (where frame_receive runs before frame_stage_ticks drains held planner syncs).
template <class Msg>
struct HeldPlannerQueue {
    static constexpr size_t kMax = 64;

    struct Entry {
        uint8_t from = 0;
        game::LiveRef city_ref{}; // BUG-1727: LiveRef instead of raw void* city to prevent address-reuse ABA
        uint32_t epoch = 0;
        Msg msg{};
    };

    std::vector<Entry> q;

    bool empty() const { return q.empty(); }
    size_t size() const { return q.size(); }
    void clear() { q.clear(); }

    void forget_player(uint8_t id)
    {
        std::erase_if(q, [id](const Entry& h) { return h.from == id; });
    }

    size_t held_of(uint8_t id) const
    {
        size_t n = 0;
        for (const auto& h : q)
            n += (h.from == id);
        return n;
    }

    bool has_pending_for(const game::LiveRef& cref, uint32_t epoch) const
    {
        if (!cref)
            return false;
        for (const auto& h : q)
            if (h.epoch == epoch && h.city_ref.p == cref.p && h.city_ref.serial == cref.serial &&
                h.city_ref.noun == cref.noun)
                return true;
        return false;
    }

    bool should_defer(bool from_held, bool planner_holds_city, const game::LiveRef& cref, uint32_t epoch) const
    {
        return !from_held && (planner_holds_city || has_pending_for(cref, epoch));
    }

    bool enqueue(uint8_t from, const game::LiveRef& cref, uint32_t epoch, const Msg& msg)
    {
        if (!cref || q.size() >= kMax)
            return false;
        q.push_back({from, cref, epoch, msg});
        return true;
    }

    template <class AliveFn, class ApplyFn>
    void drain(bool planner_open, uint32_t cur_epoch, AliveFn&& is_alive, ApplyFn&& apply)
    {
        if (q.empty() || planner_open)
            return;
        auto held = std::move(q);
        q.clear();
        for (const auto& h : held) {
            // BUG-1727 / BUG-2148: revalidate LiveRef serial + stage epoch on replay.
            if (h.epoch != cur_epoch || !is_alive(h.city_ref))
                continue;
            apply(h.from, h.city_ref.p, h.msg);
        }
    }
};

// BUG-2243: Together-mode shared-money spend pool backing verified failed-build refunds (BUG-0807/BUG-1581).
// Tracks host-observed external wealth drops (guest MSG_RES_ADD spending) minus verified built costs so
// failed-build refunds never mint money, while external wealth increases (shared income / coop.res add)
// never drive the pool negative below 0 and pure building sells never create phantom refund credit.
struct SharedSpendPool {
    static constexpr double kCap = 100000.0;
    double pool = 0.0;

    void reset() { pool = 0.0; }

    void note_external_drop(double ext_drop)
    {
        if (std::isfinite(ext_drop) && ext_drop > 0.5)
            pool = std::clamp(pool + ext_drop, -kCap, kCap);
    }

    void note_settled(double built_cost, double sell_refund, double failed_want = 0.0)
    {
        double built = (std::isfinite(built_cost) && built_cost > 0.0) ? built_cost : 0.0;
        double sell = (std::isfinite(sell_refund) && sell_refund > 0.0) ? sell_refund : 0.0;
        double failed = (std::isfinite(failed_want) && failed_want > 0.0) ? failed_want : 0.0;
        double sell_credit = std::min(sell, built + failed);
        pool = std::clamp(pool + sell_credit - built, -kCap, kCap);
    }

    double take_refund(double want)
    {
        if (!std::isfinite(want) || !(want > 0.5) || !(pool > 0.5))
            return 0.0;
        double pay = std::min(want, pool);
        pool -= pay;
        return pay;
    }
};
} // namespace civlogic
