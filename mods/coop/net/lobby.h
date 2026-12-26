// The host's lobby table (MSG_LOBBY): ready flag, round trip time and civilization role of every
// player. Portable so that `make test` checks the write and read order (BUG-0079).
//
// Layout: u8 n, n x (u8 id, u8 ready, u16 rtt ms or 0xFFFF), then n x u8 role in the same order
// (older guests stop reading before the roles).
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "buffer.h"

namespace net {

struct LobbyEntry {
    uint8_t id = 0;
    bool ready = false;
    int rtt = -1; // ms, -1 unknown
    uint8_t role = 0;
    uint16_t role_ack = 0; // optional trailing ACK sequence for MSG_ROLE (BUG-1989)
};

// fix: the entries go out sorted by id (a guest of an older build reads the roles in id order).
// write_acks: appends optional trailing n x u16 role_ack (ignored by older guests, BUG-1989).
inline void write_lobby(Writer& w, std::vector<LobbyEntry> pl, bool fix, bool write_acks = false)
{
    if (fix)
        std::sort(pl.begin(), pl.end(), [](const LobbyEntry& a, const LobbyEntry& b) { return a.id < b.id; });
    w.u8((uint8_t)pl.size());
    for (auto& p : pl) {
        w.u8(p.id);
        w.u8(p.ready ? 1 : 0);
        w.u16((uint16_t)(p.rtt < 0 || p.rtt > 0xFFFE ? 0xFFFF : p.rtt));
    }
    for (auto& p : pl)
        w.u8(p.role);
    if (write_acks)
        for (auto& p : pl)
            w.u16(p.role_ack);
}

// false when the main table is cut short; has_roles false when the roles are missing (old host).
// fix: the roles belong to the ids in the order they were written; !fix reproduces the reading
// before BUG-0079 (roles taken in ascending id order, wrong after an id was reused).
inline bool read_lobby(Reader& r, std::vector<LobbyEntry>& out, bool& has_roles, bool fix, bool* has_acks_out = nullptr)
{
    out.clear();
    has_roles = false;
    if (has_acks_out)
        *has_acks_out = false;
    uint8_t n = r.u8();
    for (int i = 0; i < n && r.ok(); i++) {
        LobbyEntry e;
        e.id = r.u8();
        e.ready = r.u8() != 0;
        uint16_t t = r.u16();
        e.rtt = t == 0xFFFF ? -1 : t;
        out.push_back(e);
    }
    if (!r.ok())
        return false;
    if (r.left() < out.size())
        return true;
    has_roles = true;
    if (fix) {
        for (auto& e : out) {
            uint8_t rv = r.u8();
            e.role = rv < 4 ? rv : 0;
        }
        if (r.left() >= out.size() * 2) {
            for (auto& e : out)
                e.role_ack = r.u16();
            if (has_acks_out && r.ok())
                *has_acks_out = true;
        }
    } else {
        std::vector<LobbyEntry*> by_id;
        for (auto& e : out)
            by_id.push_back(&e);
        std::stable_sort(by_id.begin(), by_id.end(), [](LobbyEntry* a, LobbyEntry* b) { return a->id < b->id; });
        for (auto* e : by_id) {
            uint8_t rv = r.u8();
            e->role = rv < 4 ? rv : 0;
        }
    }
    return r.ok();
}

} // namespace net
