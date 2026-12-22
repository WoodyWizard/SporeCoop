// MSG_SPACE payloads of space_planets.cpp (kinds 80..84: shared colony spice, star gen, star species, solar orbits). Rules: wire/common.h.
#pragma once

#include <cmath>
#include <utility>

#include "common.h"

namespace wire::space_planets {

constexpr size_t kMaxColonies = 48, kMaxCities = 16; // per K_SPICE part / per colony (space_planets.cpp)

// K_SPICE 80 (host): u32 empire pol, u8 n, n x {u32 PlanetID, u8 cities, cities x f32 stored spice}. The host sends
// at most kMaxColonies per part. Read as before: at most kMaxColonies colonies and kMaxCities values of each are taken;
// a colony with more values than that is not skipped (the next colony is read from the following bytes, as the hand
// parse did); the list keeps the order and repeats of the message (the handler appends a repeated planet's values).
struct Spice {
    uint32_t pol = 0;
    std::vector<std::pair<uint32_t, std::vector<float>>> colonies;
    void write(net::Writer& w) const
    {
        w.u32(pol);
        w.u8((uint8_t)colonies.size());
        for (auto& [id, v] : colonies) {
            w.u32(id);
            w.u8((uint8_t)v.size());
            for (float x : v)
                w.f32(x);
        }
    }
    bool read(net::Reader& r)
    {
        pol = r.u32();
        uint8_t n = r.u8();
        colonies.clear();
        for (int k = 0; k < n && k < (int)kMaxColonies; k++) {
            uint32_t id = r.u32();
            uint8_t m = r.u8();
            std::vector<float> v;
            for (int i = 0; i < m && i < (int)kMaxCities; i++) {
                float x = r.f32();
                if (!r.ok() || !std::isfinite(x)) {
                    colonies.clear();
                    return false;
                }
                v.push_back(x);
            }
            colonies.push_back({id, std::move(v)});
        }
        return r.ok();
    }
};

// K_SPICE_TAKEN 81 (guest): u32 empire pol, u32 PlanetID, u8 cities, cities x f32 what is left in the sender's game.
// At most kMaxCities values are taken (the rest of a longer list is left unread, as before).
struct SpiceTaken {
    uint32_t pol = 0, id = 0;
    std::vector<float> left;
    void write(net::Writer& w) const
    {
        w.u32(pol);
        w.u32(id);
        w.u8((uint8_t)left.size());
        for (float x : left)
            w.f32(x);
    }
    bool read(net::Reader& r)
    {
        pol = r.u32();
        id = r.u32();
        uint8_t n = r.u8();
        left.clear();
        for (int i = 0; i < n && i < (int)kMaxCities; i++) {
            float x = r.f32();
            if (!r.ok() || !std::isfinite(x)) {
                left.clear();
                return false;
            }
            left.push_back(x);
        }
        return r.ok();
    }
};

// K_STAR_GEN 82 (any, BUG-1614): u32 StarID, u8 flags (bit 0: has_tpl, bit 1: star +0x5C bit 0x1000),
// 3 x u32 RequirePlanetsForStar planet template (always 12 bytes for fixed 17-byte payload).
struct StarGen {
    uint32_t star = 0;
    uint8_t flags = 0;
    uint32_t tpl[3] = {};
    void write(net::Writer& w) const
    {
        w.u32(star);
        w.u8(flags);
        for (uint32_t x : tpl)
            w.u32(x);
    }
    bool read(net::Reader& r)
    {
        star = r.u32();
        flags = r.u8();
        for (uint32_t& x : tpl)
            x = r.u32();
        return r.ok();
    }
};

// K_STAR_SPECIES 83 (host): u32 StarID, wire::Key3 authoritative species key for a tech 2..5 star.
struct StarSpecies {
    uint32_t star = 0;
    wire::Key3 key;
    void write(net::Writer& w) const
    {
        w.u32(star);
        wire::put_key(w, key);
    }
    bool read(net::Reader& r)
    {
        star = r.u32();
        key = wire::get_key(r);
        return r.ok() && star != 0 && (key.v[0] != 0 || key.v[1] != 0 || key.v[2] != 0);
    }
};

constexpr size_t kMaxSolarPlanets = 32;

struct SolarPlanetPos {
    uint32_t planet = 0;
    float x = 0.f, y = 0.f, z = 0.f;
};

// K_SOLAR_ORBITS 84 (any): u32 StarID, u8 n (<= 32), n x {u32 PlanetID, f32 x, f32 y, f32 z}
struct SolarOrbits {
    uint32_t star = 0;
    std::vector<SolarPlanetPos> planets;
    void write(net::Writer& w) const
    {
        w.u32(star);
        size_t n = planets.size() < kMaxSolarPlanets ? planets.size() : kMaxSolarPlanets;
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            w.u32(planets[i].planet);
            w.f32(planets[i].x);
            w.f32(planets[i].y);
            w.f32(planets[i].z);
        }
    }
    bool read(net::Reader& r)
    {
        planets.clear();
        star = r.u32();
        uint8_t n = r.u8();
        if (!r.ok() || star == 0 || n > kMaxSolarPlanets || r.left() < (size_t)n * 16)
            return false;
        planets.reserve(n);
        for (uint8_t i = 0; i < n; i++) {
            SolarPlanetPos p;
            p.planet = r.u32();
            p.x = r.f32();
            p.y = r.f32();
            p.z = r.f32();
            if (!r.ok() || p.planet == 0 || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
                planets.clear();
                return false;
            }
            planets.push_back(p);
        }
        return r.ok();
    }
};

} // namespace wire::space_planets
