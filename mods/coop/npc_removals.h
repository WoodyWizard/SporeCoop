// Guest Update hooks and the saved-stray scan may both request removal before Present returns.
// Coalesce repeated updates by address and keep the newest observed serial for that address.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "game_live_ref.h"

namespace npc_rules {

class RemovalQueue {
    using Task = void (*)(void*);
    std::map<void*, game::LiveRef> pending;
    uint32_t epoch = 0;
    uintptr_t ticket = 0;

public:
    void clear()
    {
        pending.clear();
        ++ticket;
    }
    std::size_t size() const { return pending.size(); }

    void submit(std::vector<game::LiveRef>& collected, uint32_t world, void (*post)(Task, void*), Task drain)
    {
        if (collected.empty())
            return;
        if (epoch != world) {
            clear();
            epoch = world;
        }
        const bool schedule = pending.empty();
        for (const auto& ref : collected)
            pending[ref.p] = ref;
        collected.clear();
        if (schedule)
            post(drain, reinterpret_cast<void*>(++ticket));
    }

    template <typename Remove>
    void drain(void* scheduled, uint32_t world, Remove remove)
    {
        if (reinterpret_cast<uintptr_t>(scheduled) != ticket)
            return;
        auto batch = std::exchange(pending, {});
        if (epoch != world)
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
