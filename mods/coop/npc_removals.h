// Guest Update hooks and the saved-stray scan may both request removal before Present returns.
// Coalesce repeated updates by address and keep the newest observed serial for that address.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "game.h"

namespace npc_rules {

// On host return, transfer temporary away-play members directly to the
// save-visible destroy queue. A session leave instead hands them to local AI.
template <class Members, class Enqueue>
void retire_away_pack(Members& members, bool remove, uint32_t noun, Enqueue enqueue, void (*detach)(void*))
{
    if (remove)
        for (const auto& m : members)
            if (game::alive({m.c, m.serial, noun}))
                enqueue(m.c, detach);
    members.clear();
}

struct RemovalEpoch {
    uint32_t mode, stage, world;
    bool operator==(const RemovalEpoch&) const = default;
};

class RemovalQueue {
    using Task = void (*)(void*);
    std::map<void*, game::LiveRef> pending;
    RemovalEpoch epoch{};
    uintptr_t ticket = 0;

public:
    void clear()
    {
        pending.clear();
        ++ticket;
    }
    std::size_t size() const { return pending.size(); }

    void submit(std::vector<game::LiveRef>& collected, RemovalEpoch current, void (*post)(Task, void*), Task drain)
    {
        if (collected.empty())
            return;
        if (epoch != current) {
            clear();
            epoch = current;
        }
        const bool schedule = pending.empty();
        for (const auto& ref : collected)
            pending[ref.p] = ref;
        collected.clear();
        if (schedule)
            post(drain, reinterpret_cast<void*>(++ticket));
    }

    template <typename Remove>
    void drain(void* scheduled, RemovalEpoch current, Remove remove)
    {
        if (reinterpret_cast<uintptr_t>(scheduled) != ticket)
            return;
        auto batch = std::exchange(pending, {});
        if (epoch != current)
            return;
        for (const auto& entry : batch) {
            if (reinterpret_cast<uintptr_t>(scheduled) != ticket)
                break; // a game callback cleared this session or world
            if (game::alive(entry.second))
                remove(entry.second);
        }
    }
};

} // namespace npc_rules
