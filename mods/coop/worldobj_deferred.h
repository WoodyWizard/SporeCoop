// Pending world changes. Only the outside-frame drain may resolve targets and apply them.
#pragma once

#include <cmath>
#include <cstring>
#include <deque>

#include "game_live_ref.h"
#include "net/interp.h"

namespace wobj {

constexpr uint32_t kGone = 0xFFFFFFFFu; // the state of an object the host's game no longer has

constexpr uint32_t kBundleCarried = 0x100; // class bit: carried by a creature (else on the ground)
inline float bundle_amt(uint32_t st)
{
    if (st == kGone)
        return 0.f;
    float a = 0.f;
    memcpy(&a, &st, 4);
    return (std::isfinite(a) && a >= 0.f && a <= 1000.f) ? a : 0.f;
}

struct DeferredOp {
    enum class Type : uint8_t {
        FruitEat,
        FruitPlace,
        TreeApply,
        TreeAct,
        FruitMake,
        OrnApply,
        HerdApply,
        ToolApply,
        ToolPlace,
        ToolAct,
        ToolMake,
        ToolBuy,
        BundleApply,
        BundleAct,
        BundleMake,
        CultPlace,
        CornPlace,
        CornApply,
        CornMake,
        CitizenPlace,
        SpaceCitizenPlace,
    } type{};
    uint32_t gen = 0;
    uint32_t epoch = 0;
    uint32_t mode = 0;
    game::LiveRef ref{};
    net::Vec3 pos{};
    net::Vec3 aux{};
    uint32_t a = 0;
    uint32_t b = 0;
    uint32_t c = 0;
    uint8_t from = 0;
};
static constexpr size_t kMaxDeferredOps = 256;

inline void queue_op(std::deque<DeferredOp>& ops, const DeferredOp& op)
{
    for (auto& existing : ops) {
        if (existing.type == op.type && existing.gen == op.gen && existing.epoch == op.epoch &&
            existing.mode == op.mode) {
            if (op.ref && existing.ref.p == op.ref.p && existing.ref.serial == op.ref.serial) {
                existing = op;
                return;
            }
            if (!op.ref && net::dist(existing.pos, op.pos) < 0.25f && existing.a == op.a && existing.b == op.b &&
                existing.from == op.from) {
                existing = op;
                return;
            }
        }
    }
    if (ops.size() >= kMaxDeferredOps)
        ops.pop_front();
    ops.push_back(op);
}

} // namespace wobj
