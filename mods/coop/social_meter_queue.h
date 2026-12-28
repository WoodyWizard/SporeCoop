// Guest social meter work scheduled by network handlers for execution outside Present.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "social_logic.h"

namespace social {

struct MeterTask {
    int op; // 0 open, 1 bar, 2 win, 3 close, 4 anim step (BUG-2026), 5 fail drain (BUG-2036)
    int npc;
    float frac;
    int rounds;
    bool post_win_msg = true; // BUG-1712 (CRE-16): false on pack recruitment (CreatureSocialMode == 4 skips 0x60B4123)
    uint8_t bar_mask = 0x3;   // BUG-2036: bit 0 = bar 0 (NPC), bit 1 = bar 1 (player)
    uint8_t win_rel = 0;      // BUG-2036: authoritative post-win relation 1..6 (0 = local fallback)
};
// BUG-2026: smooth linear fill animation for social meter segments (~0.9 s) before calling a_MeterEndStep.
struct MeterAnim {
    bool active = false;
    bool finish_on_done = false;
    int npc = -1;
    double start_at = 0.0;
    double duration = social_logic::kMeterFillS;
    uint8_t bar_mask = 0x3; // BUG-2036: which bar(s) are currently animating
    uint8_t win_rel = 0;    // BUG-2036: post-win relation face for deferred Finish
};

struct MeterQueue {
    std::vector<MeterTask> tasks;
    MeterAnim anim;

    void reset()
    {
        std::erase_if(tasks, [](const MeterTask& t) { return t.op != 3; });
        anim = {};
    }

    std::size_t held() const
    {
        return std::count_if(tasks.begin(), tasks.end(), [](const MeterTask& t) { return t.op != 3; }) +
               (anim.active ? 1u : 0u);
    }

    template <typename Close>
    void finish(int open_npc, bool close_enabled, Close close)
    {
        if (close_enabled && open_npc >= 0)
            close(open_npc);
        // The world-change hook runs even when the session continues. Keep only the UI
        // close, never post a previous world's win event to a newly reused NPC id.
        reset();
    }
};

} // namespace social
