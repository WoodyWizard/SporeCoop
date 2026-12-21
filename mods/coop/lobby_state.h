// Portable lobby player state (ready flags, host-measured RTT, Civ governor roles, dirty/broadcast timing) (BUG-1997).
// Replaces five scattered globals (g_ready, g_roles, g_lobby_rtt, g_lobby_dirty, g_last_lobby) with one cohesive owner.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>

namespace coop_core {

struct LobbyPlayer {
    bool ready = false;
    int rtt = -1;
    uint8_t role = 0;
};

struct LobbyState {
    std::map<uint8_t, LobbyPlayer> players;
    bool dirty = false;
    double last_sent = 0.0;

    bool is_ready(uint8_t id) const
    {
        auto it = players.find(id);
        return it != players.end() && it->second.ready;
    }

    void set_ready(uint8_t id, bool on) { players[id].ready = on; }

    int rtt_of(uint8_t id) const
    {
        auto it = players.find(id);
        return it != players.end() ? it->second.rtt : -1;
    }

    void set_rtt(uint8_t id, int ms) { players[id].rtt = ms; }

    uint8_t role_of(uint8_t id) const
    {
        auto it = players.find(id);
        return it != players.end() ? it->second.role : (uint8_t)0;
    }

    void set_role(uint8_t id, uint8_t r) { players[id].role = r; }

    void erase_role(uint8_t id)
    {
        auto it = players.find(id);
        if (it != players.end())
            it->second.role = 0;
    }

    bool erase_ready_and_rtt(uint8_t id)
    {
        auto it = players.find(id);
        if (it == players.end())
            return false;
        bool had = it->second.ready || it->second.rtt >= 0;
        it->second.ready = false;
        it->second.rtt = -1;
        if (it->second.role == 0)
            players.erase(it);
        return had;
    }

    bool remove_player(uint8_t id) { return players.erase(id) > 0; }

    void clear_ready_and_rtt()
    {
        for (auto it = players.begin(); it != players.end();) {
            it->second.ready = false;
            it->second.rtt = -1;
            if (it->second.role == 0)
                it = players.erase(it);
            else
                ++it;
        }
    }

    void clear_roles()
    {
        for (auto it = players.begin(); it != players.end();) {
            it->second.role = 0;
            if (!it->second.ready && it->second.rtt < 0)
                it = players.erase(it);
            else
                ++it;
        }
    }

    void reset(bool clear_roles_flag = true)
    {
        if (clear_roles_flag)
            players.clear();
        else
            clear_ready_and_rtt();
        dirty = false;
        last_sent = 0.0;
    }
};

} // namespace coop_core
