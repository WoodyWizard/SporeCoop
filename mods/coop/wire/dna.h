// MSG_DNA is decoded identically for live totals and totals cached while a guest is away.
#pragma once

#include "../dna_ledger.h"
#include "../dna_own.h"

namespace wire::dna {

inline void write(net::Writer& w, float total, const std::vector<dna_ledger::Part>& parts,
                  uint8_t pace, const dna_own::Tail& tail)
{
    w.f32(total);
    w.u8((uint8_t)parts.size());
    for (const auto& part : parts) {
        w.u8((uint8_t)part.cause);
        w.u8(part.player);
        w.f32(part.amount);
    }
    w.u8(pace);
    tail.write(w);
}

enum class Target { Shared, Own, Ignore };

struct Total {
    float total = -1.f;
    std::vector<dna_ledger::Part> parts;
    int pace = 1;
    dna_own::Tail tail;

    bool read(net::Reader& r)
    {
        *this = {};
        total = r.f32();
        if (!r.ok() || !std::isfinite(total) || total < 0.f || total > dna_own::kMaxValue)
            return false;
        if (!r.left())
            return true;
        unsigned n = r.u8();
        if (r.left() < n * 6u)
            return false;
        for (unsigned i = 0; i < n; i++) {
            uint8_t cause = r.u8(), player = r.u8();
            float amount = r.f32();
            if (cause >= 1 && cause <= 4 && std::isfinite(amount) && std::fabs(amount) < 100000)
                parts.push_back({(dna_ledger::Cause)cause, player, amount});
        }
        if (r.left())
            pace = r.u8();
        if (r.left()) {
            tail = dna_own::Tail::read(r);
            if (!tail.has)
                return false;
        }
        return r.ok();
    }

    bool matches_world(uint32_t world) const { return !tail.world || !world || tail.world == world; }
    Target target(uint32_t world) const
    {
        if (!matches_world(world))
            return Target::Ignore;
        return tail.own() ? Target::Own : Target::Shared;
    }
};

} // namespace wire::dna
