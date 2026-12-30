// Portable Space co-op contract & Armada wave runtime state and rules (BUG-2182, BUG-2177).
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include "space_logic.h"

namespace spacecontracts {

enum Type : uint8_t { T_NONE = 0, T_ARMADA = 1, T_SURVEY = 2 };
enum State : uint8_t { S_NONE = 0, S_OFFERED = 1, S_ACTIVE = 2, S_DONE = 3, S_FAILED = 4 };
enum Reason : uint8_t { R_NONE = 0, R_TIMEOUT = 1, R_EXPIRED = 2, R_LEFT = 3, R_CANCELLED = 4, R_PLUNDERED = 5 };

constexpr uint8_t kNeeded = 2;

struct Target {
    uint32_t star = 0;
    uint8_t done = 0;
    uint32_t planet = 0; // armada: the PlanetID of the colony
};

struct Contract {
    uint32_t id = 0;
    uint8_t type = T_NONE, state = S_NONE, reason = R_NONE, needed = kNeeded;
    uint32_t money = 0, tool = 0;
    double deadline = 0; // local clock; offered: offer end, active: time limit, done: page end
    std::vector<uint8_t> crew;
    std::vector<Target> targets; // armada: one star/colony
    uint8_t wave = 0, waves = 0, left = 0, up = 0;

    bool has(uint8_t who) const { return std::find(crew.begin(), crew.end(), who) != crew.end(); }
};

struct SeenShip {
    float hp = 0, max = 1;
    int state = 0;
};

struct PendingRaidAbort {
    uint32_t epoch = 0;
    void* mission = nullptr;
    uint32_t planet = 0;
};

struct PendingHostRaid {
    bool valid = false;
    uint32_t epoch = 0;
    uint32_t cid = 0;
    uint32_t place = 0;
    int bombers = 1;
};

struct PendingGuestArmada {
    bool valid = false;
    uint32_t epoch = 0;
    uint32_t cid = 0;
    uint32_t planet = 0;
    uint8_t wave = 0;
    uint8_t leader = 0xFF;
    uint8_t bombers = 1;
};

struct ArmadaStartPacket {
    uint32_t cid = 0;
    uint8_t leader = 0xFF;
    uint32_t planet = 0;
    uint8_t wave = 0;
    uint8_t bombers = 1;
};

struct ArmadaState {
    Contract contract;
    // Host local wave state
    std::map<void*, SeenShip> seen;
    std::vector<void*> alive;
    bool wave_on = false;
    bool wave_ships = false;
    double wave_t = 0.0;
    double last_alive = 0.0;
    uint32_t wave_place = 0;
    int wave_result = 0;
    void* wave_mission = nullptr;
    std::set<uint64_t> toughened;
    bool wave_resumed = false;
    int wave_away_result = 0;

    // Host delegation, pending launch, wave cooldown, and survey holds
    uint8_t remote_leader = 0xFF;
    double remote_start_t = 0.0;
    double next_wave = 0.0;
    PendingHostRaid pending_host_raid{};
    std::vector<double> hold;

    // Guest delegated wave & pending launch
    bool guest_wave_on = false;
    uint32_t guest_wave_cid = 0;
    uint32_t guest_wave_planet = 0;
    uint32_t guest_wave_epoch = 0;
    uint8_t guest_wave_num = 0;
    double guest_wave_t = 0.0;
    double guest_wave_last_alive = 0.0;
    double guest_wave_last_report = 0.0;
    bool guest_wave_ships = false;
    int guest_wave_result = 0;
    PendingGuestArmada pending_armada{};

    // Deferred SetState(7) mission aborts (run outside Present)
    std::vector<PendingRaidAbort> pending_aborts;
};

inline bool queue_raid_abort(ArmadaState& st, uint32_t cur_epoch, bool is_host, void* mission, uint32_t planet = 0)
{
    if (!mission)
        return false;
    if (planet == 0u) {
        if (!is_host && st.guest_wave_planet)
            planet = st.guest_wave_planet;
        else if (!st.contract.targets.empty())
            planet = st.contract.targets[0].planet;
    }
    st.pending_aborts.push_back({cur_epoch, mission, planet});
    return true;
}

inline void clear_guest_wave_fields(ArmadaState& st)
{
    st.guest_wave_on = false;
    st.guest_wave_cid = 0;
    st.guest_wave_planet = 0;
    st.guest_wave_epoch = 0;
    st.guest_wave_num = 0;
    st.guest_wave_t = 0.0;
    st.guest_wave_last_alive = 0.0;
    st.guest_wave_last_report = 0.0;
    st.guest_wave_ships = false;
    st.guest_wave_result = 0;
    st.pending_armada = {};
}

// Clear contract-scoped wave state, delegation, timers, and pending launches while preserving
// already-queued deferred mission aborts so previous raids still abort cleanly outside Present.
inline bool clear_contract_wave_state(ArmadaState& st, bool is_host, uint32_t cur_epoch, bool abort_mission)
{
    bool queued_abort = false;
    if (abort_mission && st.wave_mission)
        queued_abort = queue_raid_abort(st, cur_epoch, is_host, st.wave_mission);
    st.wave_on = false;
    st.wave_ships = false;
    st.wave_t = 0.0;
    st.last_alive = 0.0;
    st.wave_place = 0;
    st.wave_result = 0;
    st.wave_mission = nullptr;
    st.wave_resumed = false;
    st.wave_away_result = 0;
    st.seen.clear();
    st.alive.clear();
    st.toughened.clear();
    st.remote_leader = 0xFF;
    st.remote_start_t = 0.0;
    st.next_wave = 0.0;
    st.pending_host_raid = {};
    st.hold.clear();
    if (!is_host)
        clear_guest_wave_fields(st);
    return queued_abort;
}

// Pass 3 (SGA-31): Check whether the active contract still has zero objective progress so 3rd/4th
// players can join an S_ACTIVE contract before work begins (preserving GD-45 anti-freeloading).
inline bool contract_has_zero_progress(const ArmadaState& st, bool is_host)
{
    const Contract& g = st.contract;
    if (g.state == S_OFFERED)
        return true;
    if (g.state != S_ACTIVE)
        return false;
    if (g.type == T_ARMADA) {
        if (g.wave > 1 || g.up > 0 || g.left > 0)
            return false;
        if (is_host && (st.wave_on || st.remote_leader != 0xFF || st.wave_ships || st.wave_mission != nullptr ||
                        st.pending_host_raid.valid))
            return false;
        return true;
    }
    for (const auto& tg : g.targets)
        if (tg.done)
            return false;
    return true;
}

inline bool host_accept(ArmadaState& st, uint8_t who, double now, double limit)
{
    Contract& g = st.contract;
    if (!spacelogic::contract_accept_allowed(g.state, S_OFFERED, S_ACTIVE, contract_has_zero_progress(st, true)) ||
        g.has(who))
        return false;
    g.crew.push_back(who);
    if (g.state == S_OFFERED && g.crew.size() >= g.needed) {
        g.state = S_ACTIVE;
        g.deadline = now + limit;
        if (g.type == T_ARMADA)
            g.wave = 1;
    }
    return true;
}

// Returns true if a deferred raid abort was queued into st.pending_aborts.
inline bool host_finish(ArmadaState& st, bool ok, uint8_t reason, double now, double show_end, uint32_t cur_epoch)
{
    Contract& g = st.contract;
    g.state = ok ? S_DONE : S_FAILED;
    g.reason = reason;
    g.up = 0;
    g.left = 0;
    g.deadline = now + show_end;
    return clear_contract_wave_state(st, true, cur_epoch, true);
}

inline bool host_begin_offer(ArmadaState& st, Contract next, uint32_t cur_epoch)
{
    uint32_t prev_id = st.contract.id;
    bool queued_abort = clear_contract_wave_state(st, true, cur_epoch, true);
    if (next.id == prev_id)
        next.id = ((next.id + 1u) & 0x7FFFFFFFu) | 1u;
    st.contract = std::move(next);
    st.hold.assign(st.contract.targets.size(), 0);
    return queued_abort;
}

inline bool expire_finished_contract(ArmadaState& st, bool is_host, uint32_t cur_epoch)
{
    bool queued_abort = clear_contract_wave_state(st, is_host, cur_epoch, true);
    st.contract = Contract{};
    return queued_abort;
}

// Temporary host absence while a local wave is running: keep mission and ship-progress markers so
// returning resumes the raid and latecomers cannot freeload-join a started wave.
inline void host_leave_target_planet(ArmadaState& st, double now)
{
    st.wave_on = false;
    st.seen.clear();
    st.alive.clear();
    st.contract.up = 0;
    st.next_wave = now + 5.0;
}

inline bool host_try_delegate(ArmadaState& st, uint32_t host_place, uint8_t crew_lead, int target_crew, double now,
                              ArmadaStartPacket& out)
{
    const Contract& g = st.contract;
    if (g.targets.empty())
        return false;
    uint32_t target = g.targets[0].planet | 0x40000000u;
    if (!st.wave_on && !st.wave_mission && !st.wave_away_result && !st.pending_host_raid.valid &&
        host_place != target && st.remote_leader == 0xFF && crew_lead != 0xFF && crew_lead != 0 &&
        target_crew >= g.needed && now >= st.next_wave) {
        int bombers = std::min(4, 1 + (int)g.wave);
        st.remote_leader = crew_lead;
        st.remote_start_t = now;
        out = {g.id, crew_lead, g.targets[0].planet, g.wave, (uint8_t)bombers};
        return true;
    }
    return false;
}

inline void reset_runtime_all(ArmadaState& st)
{
    clear_contract_wave_state(st, false, 0, false);
    st.pending_aborts.clear();
    st.contract = Contract{};
}

// Query used by space_allies::helper_raids() so delegated Guest Armada waves on mirrored Host
// colonies are never aborted as orphan helper raids.
bool guest_armada_active_on(uint32_t planet);

} // namespace spacecontracts
