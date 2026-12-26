// BUG-1989: Civilization governor role state, per-player cooldowns keyed by stable player identity
// (net::Session::player_key) instead of temporary slot IDs alone, and Host <-> Client confirmation sync.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>

namespace role_logic {

static constexpr double kRoleCooldownSecs = 120.0;
static constexpr double kRoleCycleGraceSecs = 4.0;
static constexpr double kClientAckTimeoutSecs = 2.0;
static constexpr double kLegacyAckTimeoutSecs = 1.5;
static constexpr size_t kMaxSavedKeys = 64;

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
};

} // namespace role_logic
