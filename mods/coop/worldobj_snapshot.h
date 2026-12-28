// MSG_WOBJ snapshot payload after the kind byte. The kind specifies the optional fields.
#pragma once

#include <cmath>
#include <map>
#include <utility>

#include "net/buffer.h"
#include "net/protocol.h"

namespace wobj {

struct Snap {
    net::Vec3 c{};
    float r = 0;
    double at = -100;
    struct Obj {
        net::Vec3 first; // position
        uint32_t second; // state
        uint32_t cls;    // class (kinds with `classes`)
        net::Vec3 aux;   // (kinds with `aux`)
    };
    std::map<uint32_t, Obj> objs; // host id -> object
};

inline bool read_snapshot(net::Reader& r, double now, int max_count, bool classes, bool has_aux, Snap& out)
{
    net::Vec3 c{r.f32(), r.f32(), r.f32()};
    float rad = r.f32();
    uint8_t n = r.u8();
    if (!r.ok() || n > max_count ||
        !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) ||
        !std::isfinite(rad) || rad < 0 || rad > 5000.f) // (Space vehicles: the whole planet, 2500 m)
        return false;
    Snap s;
    s.c = c;
    s.r = rad;
    s.at = now;
    for (int i = 0; i < n; i++) {
        uint32_t id = r.u32();
        net::Vec3 p{r.f32(), r.f32(), r.f32()};
        uint32_t st = r.u32();
        uint32_t cls = classes ? r.u32() : 0;
        net::Vec3 aux{};
        if (has_aux)
            aux = {r.f32(), r.f32(), r.f32()};
        if (!r.ok())
            return false;
        // Reconciliation treats missing ids as removals. Never publish a partial census.
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || p.x * p.x + p.y * p.y + p.z * p.z > 1e8f)
            return false;
        if (has_aux && (!std::isfinite(aux.x) || !std::isfinite(aux.y) || !std::isfinite(aux.z)))
            return false;
        s.objs[id] = {p, st, cls, aux};
    }
    out = std::move(s);
    return true;
}

} // namespace wobj
