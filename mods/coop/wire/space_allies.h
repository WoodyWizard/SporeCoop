// MSG_SPACE payloads of space_allies.cpp (kinds 60..62, partner colonies as an allied empire). Rules: wire/common.h.
#pragma once

#include <cmath>
#include <utility>

#include "common.h"

namespace wire::space_allies {

constexpr size_t kMaxRaids = 50; // the sender's cut (the reader takes what the count says)

// K_RAIDS 60 (any): u8 n, n x {u32 PlanetID, u8 bombers}: the raids on the sender's colonies right now
struct Raids {
    std::vector<std::pair<uint32_t, uint8_t>> raids;
    // BUG-1977: optional suffix after the complete legacy list, one owner-assigned ID per raid.
    std::vector<uint32_t> announcements;
    void write(net::Writer& w) const
    {
        size_t n = raids.size() < kMaxRaids ? raids.size() : kMaxRaids;
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            w.u32(raids[i].first);
            w.u8(raids[i].second);
        }
        if (announcements.size() >= n)
            for (size_t i = 0; i < n; i++)
                w.u32(announcements[i]);
    }
    bool read(net::Reader& r)
    {
        raids.clear();
        announcements.clear();
        uint8_t n = r.u8();
        for (uint8_t i = 0; i < n && r.ok(); i++) {
            uint32_t p = r.u32();
            uint8_t b = r.u8();
            if (r.ok())
                raids.push_back({p, b});
        }
        if (r.ok() && r.left())
            for (size_t i = 0; i < n && r.ok(); i++)
                announcements.push_back(r.u32());
        if (!r.ok()) {
            raids.clear(); // a cut list: the receiver keeps the raids it knows
            announcements.clear();
        }
        return r.ok();
    }
};

// K_DEFENDED 61 (any): u8 owner id, u32 PlanetID: the sender beat the raid on the owner's colony
struct Defended {
    uint8_t owner = 0;
    uint32_t planet = 0;
    uint32_t announcement = 0; // absent on legacy replies

    bool answers(uint32_t current) const { return !announcement || announcement == current; }

    void write(net::Writer& w) const
    {
        w.u8(owner);
        w.u32(planet);
        if (announcement)
            w.u32(announcement);
    }
    bool read(net::Reader& r)
    {
        owner = r.u8();
        planet = r.u32();
        announcement = r.ok() && r.left() ? r.u32() : 0;
        return r.ok();
    }
};

// K_PLACE_COLONY 62 (any): u32 PlanetID, f32 pos[3]: live Space Together colony pod placement on the active planet
struct PlaceColony {
    uint32_t planet = 0;
    float pos[3] = {0.0f, 0.0f, 0.0f};
    void write(net::Writer& w) const
    {
        w.u32(planet);
        w.f32(pos[0]);
        w.f32(pos[1]);
        w.f32(pos[2]);
    }
    bool read(net::Reader& r)
    {
        planet = r.u32();
        pos[0] = r.f32();
        pos[1] = r.f32();
        pos[2] = r.f32();
        return r.ok() && std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2]);
    }
};

} // namespace wire::space_allies
