// BUG-1989: Civilization governor role state, per-player cooldowns keyed by stable player identity
// (net::Session::player_key) instead of temporary slot IDs alone, and Host <-> Client confirmation sync.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace role_logic {

static constexpr double kRoleCooldownSecs = 120.0;
static constexpr double kRoleCycleGraceSecs = 4.0;
static constexpr double kClientAckTimeoutSecs = 2.0;
static constexpr double kLegacyAckTimeoutSecs = 1.5;
static constexpr size_t kMaxSavedKeys = 64;
static constexpr uint16_t kMaxCooldownTenths = 1200; // 120.0 s in 0.1 s units (BUG-2163)

// Optional trailing per-player cooldown/reclaim metadata appended after net::write_lobby(..., write_acks=true).
// Uses relative remaining tenths-of-a-second so host and guest never compare absolute machine clocks.
struct LobbyRoleTail {
    uint16_t rem_tenths = 0;  // remaining tenths in the 120 s cooldown window (0 = no active window)
    uint8_t reclaim_role = 0; // verified prior role (1..3) reclaimable from role==0, else 0
};

template <class Writer>
inline void write_lobby_role_tail(Writer& w, const std::vector<LobbyRoleTail>& tail)
{
    for (const auto& e : tail) {
        w.u16(std::min(e.rem_tenths, kMaxCooldownTenths));
        w.u8(e.reclaim_role < 4 ? e.reclaim_role : (uint8_t)0);
    }
}

template <class Reader>
inline bool read_lobby_role_tail(Reader& r, size_t count, std::vector<LobbyRoleTail>& out)
{
    out.clear();
    if (count == 0 || r.left() < count * 3)
        return false;
    out.reserve(count);
    for (size_t i = 0; i < count; i++) {
        LobbyRoleTail e;
        e.rem_tenths = std::min(r.u16(), kMaxCooldownTenths);
        const uint8_t rr = r.u8();
        e.reclaim_role = rr < 4 ? rr : (uint8_t)0;
        out.push_back(e);
    }
    if (!r.ok()) {
        out.clear();
        return false;
    }
    return true;
}

struct RoleCooldownRecord {
    bool picked = false;
    uint8_t last_role = 0;
    double window_start = -1000.0;
};

struct PlayerRoleSlot {
    uint8_t role = 0;
    bool picked = false;
    uint8_t last_role = 0;
    double window_start = -1000.0;
    uint16_t last_ack = 0;
    std::string player_key;
};

// Host/local tracker unifying active slot role + cooldown timer, separating ephemeral uint8_t slot IDs
// from stable player identity (Session::player_key).
class RoleTracker {
  public:
    void reset()
    {
        slots_.clear();
        saved_by_key_.clear();
    }

    // Active slot joined (or ID reused by a newcomer). Clears any leftover slot state and only
    // restores cooldown history if the same stable player_key returns.
    void on_join(uint8_t id, const std::string& pkey)
    {
        PlayerRoleSlot s;
        s.player_key = pkey;
        if (!pkey.empty()) {
            if (auto it = saved_by_key_.find(pkey); it != saved_by_key_.end()) {
                s.picked = it->second.picked;
                s.last_role = it->second.last_role;
                s.window_start = it->second.window_start;
            }
        }
        slots_[id] = std::move(s);
    }

    // Active slot left. Persists cooldown for the departing player's stable key (so rejoining cannot
    // bypass the 120 s cooldown) and removes the slot entry so a different newcomer gets a clean slate.
    void on_leave(uint8_t id)
    {
        auto it = slots_.find(id);
        if (it == slots_.end())
            return;
        if (!it->second.player_key.empty() && it->second.picked) {
            if (saved_by_key_.size() >= kMaxSavedKeys && !saved_by_key_.count(it->second.player_key))
                saved_by_key_.erase(saved_by_key_.begin());
            saved_by_key_[it->second.player_key] = {it->second.picked, it->second.last_role, it->second.window_start};
        }
        slots_.erase(it);
    }

    size_t held(uint8_t id) const { return slots_.count(id); }
    size_t total_held() const { return slots_.size() + saved_by_key_.size(); }

    uint8_t role_of(uint8_t id) const
    {
        auto it = slots_.find(id);
        return it == slots_.end() ? 0 : it->second.role;
    }

    uint16_t last_ack_of(uint8_t id) const
    {
        auto it = slots_.find(id);
        return it == slots_.end() ? 0 : it->second.last_ack;
    }

    void set_role_raw(uint8_t id, uint8_t role)
    {
        if (role < 4)
            slots_[id].role = role;
    }

    void note_ack_only(uint8_t id, uint16_t req_seq)
    {
        if (req_seq != 0)
            slots_[id].last_ack = req_seq;
    }

    RoleCooldownRecord snapshot_cooldown(uint8_t id) const
    {
        auto it = slots_.find(id);
        if (it == slots_.end())
            return {};
        return {it->second.picked, it->second.last_role, it->second.window_start};
    }

    void restore_cooldown(uint8_t id, const RoleCooldownRecord& rec)
    {
        auto& s = slots_[id];
        s.picked = rec.picked;
        s.last_role = rec.last_role;
        s.window_start = rec.window_start;
        if (!s.player_key.empty()) {
            if (rec.picked)
                saved_by_key_[s.player_key] = rec;
            else
                saved_by_key_.erase(s.player_key);
        }
    }

    // Attempt to change player `id` (with stable key `pkey`) to `new_role` at `now`.
    // Always records `req_seq` as last_ack so the client receives confirmation of both accept and reject.
    bool try_change(uint8_t id, const std::string& pkey, uint8_t new_role, double now, uint16_t req_seq,
                    int* rem_secs_out = nullptr)
    {
        if (rem_secs_out)
            *rem_secs_out = 0;
        auto it = slots_.find(id);
        if (it == slots_.end() || (!pkey.empty() && !it->second.player_key.empty() && it->second.player_key != pkey)) {
            on_join(id, pkey);
            it = slots_.find(id);
        } else if (it->second.player_key.empty() && !pkey.empty()) {
            it->second.player_key = pkey;
            if (auto sit = saved_by_key_.find(pkey); sit != saved_by_key_.end() && !it->second.picked) {
                it->second.picked = sit->second.picked;
                it->second.last_role = sit->second.last_role;
                it->second.window_start = sit->second.window_start;
            }
        }
        auto& s = it->second;
        if (req_seq != 0)
            s.last_ack = req_seq;
        if (new_role >= 4)
            return false;
        if (new_role == s.role)
            return true;

        // First selection for a fresh player, or re-selecting their own pre-disconnect role after a rejoin.
        if (!s.picked && s.role == 0) {
            s.role = new_role;
            s.picked = true;
            s.last_role = new_role;
            s.window_start = now;
            save_key_(s);
            return true;
        }
        if (s.role == 0 && s.picked && new_role != 0 && new_role == s.last_role) {
            s.role = new_role;
            return true;
        }

        const double elapsed = now - s.window_start;
        if (elapsed >= 0.0 && elapsed <= kRoleCycleGraceSecs) {
            s.role = new_role;
            s.last_role = new_role;
            save_key_(s);
            return true;
        }
        if (elapsed >= 0.0 && elapsed < kRoleCooldownSecs) {
            if (rem_secs_out)
                *rem_secs_out = std::max(1, (int)std::ceil(kRoleCooldownSecs - elapsed));
            return false;
        }
        s.role = new_role;
        s.picked = true;
        s.last_role = new_role;
        s.window_start = now;
        save_key_(s);
        return true;
    }

    int cooldown_left(uint8_t id, double now) const
    {
        auto it = slots_.find(id);
        if (it == slots_.end() || !it->second.picked)
            return 0;
        const double elapsed = now - it->second.window_start;
        if (elapsed <= kRoleCycleGraceSecs || elapsed >= kRoleCooldownSecs)
            return 0;
        return std::max(1, (int)std::ceil(kRoleCooldownSecs - elapsed));
    }

    // Verified prior governor role (1..3) that a returning player currently at role==0 may reclaim immediately.
    uint8_t reclaim_role_of(uint8_t id) const
    {
        auto it = slots_.find(id);
        if (it == slots_.end())
            return 0;
        const auto& s = it->second;
        if (s.role == 0 && s.picked && s.last_role > 0 && s.last_role < 4)
            return s.last_role;
        return 0;
    }

    // Remaining tenths of a second in the full 120 s cooldown window (including the initial 4 s cycle grace).
    uint16_t window_remaining_tenths(uint8_t id, double now) const
    {
        auto it = slots_.find(id);
        if (it == slots_.end() || !it->second.picked)
            return 0;
        const double elapsed = now - it->second.window_start;
        if (elapsed < 0.0 || elapsed >= kRoleCooldownSecs)
            return 0;
        const double rem = kRoleCooldownSecs - elapsed;
        int tenths = (int)std::ceil(rem * 10.0 - 1e-6);
        if (tenths < 1)
            tenths = 1;
        if (tenths > (int)kMaxCooldownTenths)
            tenths = (int)kMaxCooldownTenths;
        return (uint16_t)tenths;
    }

    LobbyRoleTail lobby_tail_of(uint8_t id, double now) const
    {
        return {window_remaining_tenths(id, now), reclaim_role_of(id)};
    }

    // Synchronize a client slot's local cooldown window from host-authoritative relative remaining time (BUG-2163).
    void sync_from_host(uint8_t id, const std::string& pkey, uint8_t host_role, const LobbyRoleTail& tail, double now)
    {
        auto& s = slots_[id];
        if (!pkey.empty())
            s.player_key = pkey;
        s.role = host_role < 4 ? host_role : (uint8_t)0;
        const uint8_t rec = (s.role == 0 && tail.reclaim_role > 0 && tail.reclaim_role < 4) ? tail.reclaim_role : (uint8_t)0;
        const uint16_t clamped = std::min(tail.rem_tenths, kMaxCooldownTenths);
        if (clamped > 0) {
            const double rem = (double)clamped / 10.0;
            s.picked = true;
            s.last_role = (s.role != 0) ? s.role : rec;
            s.window_start = now - (kRoleCooldownSecs - rem);
        } else if (s.role != 0 || rec != 0) {
            s.picked = true;
            s.last_role = (s.role != 0) ? s.role : rec;
            s.window_start = now - kRoleCooldownSecs - 1.0;
        } else {
            s.picked = false;
            s.last_role = 0;
            s.window_start = now - kRoleCooldownSecs - 1.0;
        }
    }

  private:
    void save_key_(const PlayerRoleSlot& s)
    {
        if (s.player_key.empty() || !s.picked)
            return;
        if (saved_by_key_.size() >= kMaxSavedKeys && !saved_by_key_.count(s.player_key))
            saved_by_key_.erase(saved_by_key_.begin());
        saved_by_key_[s.player_key] = {s.picked, s.last_role, s.window_start};
    }

    std::map<uint8_t, PlayerRoleSlot> slots_;
    std::map<std::string, RoleCooldownRecord> saved_by_key_;
};

// Client-side confirmation tracker so optimistic local role picks never stay desynced from Host.
enum class ClientSyncOutcome { KeepPending, Confirmed, Rejected, Synced };

class ClientRoleSync {
  public:
    void reset()
    {
        pending_ = false;
        pending_role_ = 0;
        prev_role_ = 0;
        pending_seq_ = 0;
        pending_at_ = 0.0;
        prev_cd_ = {};
        host_cd_known_ = false;
        rejected_from_none_mask_ = 0;
    }

    bool host_cooldown_known() const { return host_cd_known_; }
    uint8_t rejected_from_none_mask() const { return rejected_from_none_mask_; }

    int effective_cooldown_left(const RoleTracker& tracker, uint8_t me, bool is_client, double now) const
    {
        if (is_client && !host_cd_known_)
            return 0;
        return tracker.cooldown_left(me, now);
    }

    // Validate and prepare a local role change request. On Host or a host-synced client, enforces local cooldown
    // (preserving the original timestamp on a verified reclaim). Against legacy hosts without a cooldown trailer,
    // defers cooldown enforcement to the host so a reconnecting guest is never locked out by a stale local timer.
    bool prepare_local_change(RoleTracker& tracker, uint8_t me, const std::string& pkey, uint8_t cur_role,
                              uint8_t new_role, bool is_client, double now, uint16_t& out_req_seq, int& out_rem_secs)
    {
        out_req_seq = 0;
        out_rem_secs = 0;
        if (new_role >= 4 || new_role == cur_role)
            return false;
        const auto prev_cd = tracker.snapshot_cooldown(me);
        if (is_client && !host_cd_known_) {
            tracker.set_role_raw(me, new_role);
            out_req_seq = begin_request(cur_role, new_role, prev_cd, now);
            return true;
        }
        if (!tracker.try_change(me, pkey, new_role, now, 0, &out_rem_secs))
            return false;
        if (is_client)
            out_req_seq = begin_request(cur_role, new_role, prev_cd, now);
        return true;
    }

    // Apply a decoded MSG_LOBBY row for this client, synchronizing host-authoritative cooldown when present.
    ClientSyncOutcome apply_lobby_update(RoleTracker& tracker, uint8_t me, const std::string& pkey, uint8_t host_role,
                                         uint16_t host_ack, bool has_acks, bool has_tail, const LobbyRoleTail& tail,
                                         double now, uint8_t& out_role)
    {
        const uint8_t attempted = pending_ ? pending_role_ : (uint8_t)0;
        const auto out = on_host_lobby(host_role, host_ack, has_acks, now, out_role);
        if (out == ClientSyncOutcome::KeepPending) {
            tracker.set_role_raw(me, out_role);
            return out;
        }
        host_cd_known_ = has_tail;
        if (has_tail) {
            rejected_from_none_mask_ = 0;
            tracker.sync_from_host(me, pkey, out_role, tail, now);
        } else {
            tracker.set_role_raw(me, out_role);
            if (out == ClientSyncOutcome::Rejected) {
                tracker.restore_cooldown(me, prev_cd_);
                if (out_role == 0 && attempted >= 1 && attempted <= 3) {
                    rejected_from_none_mask_ |= (uint8_t)(1u << attempted);
                    if ((rejected_from_none_mask_ & 0x0Eu) == 0x0Eu)
                        rejected_from_none_mask_ = 0;
                }
            }
            if (out_role != 0)
                rejected_from_none_mask_ = 0;
        }
        return out;
    }

    uint16_t begin_request(uint8_t prev_role, uint8_t want_role, const RoleCooldownRecord& prev_cd, double now)
    {
        next_seq_++;
        if (next_seq_ == 0)
            next_seq_ = 1;
        if (!pending_) {
            prev_role_ = prev_role;
            prev_cd_ = prev_cd;
        }
        pending_ = true;
        pending_role_ = want_role;
        pending_seq_ = next_seq_;
        pending_at_ = now;
        return pending_seq_;
    }

    bool is_pending() const { return pending_; }
    uint8_t pending_role() const { return pending_role_; }
    const RoleCooldownRecord& prev_cooldown() const { return prev_cd_; }

    ClientSyncOutcome on_host_lobby(uint8_t host_role, uint16_t host_ack, bool has_acks, double now, uint8_t& out_role)
    {
        if (!pending_) {
            out_role = host_role;
            return ClientSyncOutcome::Synced;
        }
        if (has_acks) {
            if (host_ack == pending_seq_) {
                pending_ = false;
                out_role = host_role;
                return (host_role == pending_role_) ? ClientSyncOutcome::Confirmed : ClientSyncOutcome::Rejected;
            }
            if (now - pending_at_ < kClientAckTimeoutSecs) {
                out_role = pending_role_;
                return ClientSyncOutcome::KeepPending;
            }
            pending_ = false;
            out_role = host_role;
            return (host_role == pending_role_) ? ClientSyncOutcome::Confirmed : ClientSyncOutcome::Rejected;
        }
        // Legacy host without role_ack trailer
        if (host_role == pending_role_) {
            pending_ = false;
            out_role = host_role;
            return ClientSyncOutcome::Confirmed;
        }
        if (now - pending_at_ < kLegacyAckTimeoutSecs) {
            out_role = pending_role_;
            return ClientSyncOutcome::KeepPending;
        }
        pending_ = false;
        out_role = host_role;
        return ClientSyncOutcome::Rejected;
    }

  private:
    bool pending_ = false;
    uint8_t pending_role_ = 0;
    uint8_t prev_role_ = 0;
    uint16_t pending_seq_ = 0;
    uint16_t next_seq_ = 0;
    double pending_at_ = 0.0;
    RoleCooldownRecord prev_cd_{};
    bool host_cd_known_ = false;
    uint8_t rejected_from_none_mask_ = 0;
};

// BUG-2164: F9 role arrow enablement and stepping so a returning Economic (or Military/Religious) governor
// can reclaim their verified pre-disconnect role during cooldown without getting trapped at None.
inline bool ui_role_arrows_enabled(uint8_t cur_role, int cooldown_left, uint8_t reclaim_role)
{
    return cooldown_left <= 0 || (cur_role == 0 && reclaim_role > 0 && reclaim_role < 4);
}

inline int ui_role_cycle_delta(uint8_t cur_role, int dir, uint8_t reclaim_role, bool cooldown_active,
                               uint8_t rejected_from_none_mask = 0)
{
    const int step = (dir < 0) ? -1 : 1;
    if (cur_role == 0) {
        if (cooldown_active && reclaim_role > 0 && reclaim_role < 4)
            return (int)reclaim_role;
        // Legacy host fallback (no reclaim_role metadata): skip roles already rejected from None.
        if (rejected_from_none_mask != 0) {
            int cand = (step + 4) % 4;
            for (int i = 0; i < 3; i++) {
                if (cand >= 1 && cand <= 3 && ((rejected_from_none_mask & (uint8_t)(1u << cand)) == 0))
                    return cand;
                cand = (cand + step + 4) % 4;
                if (cand == 0)
                    cand = (cand + step + 4) % 4;
            }
        }
    }
    return step;
}

} // namespace role_logic
