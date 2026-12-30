// Portable payload structs for the Cell stage family (cell, BUG-2228):
//   MSG_CELL_STATE (33), MSG_CELL_HIT (34), MSG_CELL_EAT (35), MSG_CELL_FOOD (36),
//   MSG_CELL_KO (44), MSG_CELL_BITTEN (49), MSG_CELL_MATE (72).
// Every struct is byte-identical to 0.8.15 on the wire. Rules: wire/common.h.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "common.h"
#include "../net/protocol.h"

namespace wire::cell {

constexpr size_t kStateCellBytes = 63;
constexpr size_t kMaxStateCellsPerChunk = 14;
constexpr uint32_t kHostHitSentinel = 0xFFFFFFFFu;

inline uint8_t encode_level(int level)
{
    return level < 0 ? (uint8_t)0xFFu : (uint8_t)std::clamp(level, 0, 19);
}

inline int decode_level(uint8_t raw)
{
    return raw == 0xFFu ? -1 : std::clamp<int>(raw, 0, 19);
}

// One cell record inside MSG_CELL_STATE (63 bytes).
struct StateCell {
    uint32_t idx = 0;
    uint32_t inst = 0;
    wire::Key3 model_key{};
    int level = 0;
    float size = 0.f;
    net::Vec3 pos{};
    float vel[2] = {};
    net::Quat rot{};
    uint8_t hp = 0;
    uint8_t flags = 0;

    void write(net::Writer& w) const
    {
        w.u32(idx);
        w.u32(inst);
        wire::put_key(w, model_key);
        w.u8(encode_level(level));
        w.f32(size);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        w.f32(vel[0]);
        w.f32(vel[1]);
        w.f32(rot.x);
        w.f32(rot.y);
        w.f32(rot.z);
        w.f32(rot.w);
        w.u8(hp);
        w.u8(flags);
    }

    bool read(net::Reader& r)
    {
        idx = r.u32();
        inst = r.u32();
        model_key = wire::get_key(r);
        level = decode_level(r.u8());
        size = r.f32();
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        vel[0] = r.f32();
        vel[1] = r.f32();
        rot.x = r.f32();
        rot.y = r.f32();
        rot.z = r.f32();
        rot.w = r.f32();
        hp = r.u8();
        flags = r.u8();
        return r.ok();
    }
};

// MSG_CELL_STATE (33, host -> guest, unreliable):
//   u16 cycle, u8 chunk, u8 chunks, u8 n, n x StateCell (63 B each)[, f32 world_scale (BUG-0511)].
struct StateChunk {
    uint16_t cycle = 0;
    uint8_t chunk = 0;
    uint8_t chunks = 0;
    std::vector<StateCell> cells;
    bool has_scale = false;
    float world_scale = 0.f;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(cells.size(), 255);
        w.u16(cycle);
        w.u8(chunk);
        w.u8(chunks);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++)
            cells[i].write(w);
        if (has_scale)
            w.f32(world_scale);
    }

    bool read(net::Reader& r)
    {
        cells.clear();
        has_scale = false;
        world_scale = 0.f;
        cycle = r.u16();
        chunk = r.u8();
        chunks = r.u8();
        uint8_t n = r.u8();
        if (!r.ok())
            return false;
        cells.reserve(n);
        for (uint8_t i = 0; i < n; i++) {
            StateCell c;
            if (!c.read(r)) {
                cells.clear();
                return false;
            }
            cells.push_back(c);
        }
        if (r.left() >= 4) {
            world_scale = r.f32();
            has_scale = r.ok();
        }
        return r.ok();
    }
};

// MSG_CELL_HIT (34, reliable, Any):
//   u32 idx (host cell index, PvP target tag, or 0xFFFFFFFF host->guest hit), u8 dmg, u8 type[, u8 attacker (BUG-1685)].
struct Hit {
    uint32_t idx = 0;
    uint8_t dmg = 0;
    uint8_t type = 0;
    bool has_attacker = false;
    uint8_t attacker = 0;

    void write(net::Writer& w) const
    {
        w.u32(idx);
        w.u8(dmg);
        w.u8(type);
        if (has_attacker)
            w.u8(attacker);
    }

    bool read(net::Reader& r)
    {
        idx = r.u32();
        dmg = r.u8();
        type = r.u8();
        has_attacker = false;
        attacker = 0;
        if (!r.ok())
            return false;
        if (r.left() >= 1) {
            attacker = r.u8();
            has_attacker = r.ok();
        }
        return r.ok();
    }
};

// MSG_CELL_EAT (35, reliable, guest -> host):
//   u32 idx[, u8 kind, u8 arg, i32 food, u8 plant[, u32 meal (BUG-0051)]].
struct Eat {
    uint32_t idx = 0;
    bool has_detail = true;
    uint8_t kind = 0;
    uint8_t arg = 0;
    int32_t food = 0;
    bool plant = false;
    bool has_meal = false;
    uint32_t meal = 0;

    void write(net::Writer& w) const
    {
        w.u32(idx);
        if (!has_detail)
            return;
        w.u8(kind);
        w.u8(arg);
        w.u32((uint32_t)food);
        w.u8(plant ? 1u : 0u);
        if (has_meal)
            w.u32(meal);
    }

    bool read(net::Reader& r)
    {
        idx = r.u32();
        has_detail = false;
        kind = 0;
        arg = 0;
        food = 0;
        plant = false;
        has_meal = false;
        meal = 0;
        if (!r.ok())
            return false;
        if (r.left() < 7)
            return true; // older guest: index only
        kind = r.u8();
        arg = r.u8();
        food = (int32_t)r.u32();
        plant = r.u8() != 0;
        has_detail = true;
        if (r.left() >= 4) {
            meal = r.u32();
            has_meal = r.ok();
        }
        return true;
    }
};

// MSG_CELL_FOOD (36, reliable, host -> guest):
//   i32 food, i32 plant[, u32 ack (BUG-0051)[, u8 pace (BUG-0510)[, i32 extra_plant, i32 extra_meat]]].
struct FoodHost {
    int32_t food = 0;
    int32_t plant = 0;
    bool has_ack = true;
    uint32_t ack = 0;
    bool has_pace = true;
    uint8_t pace = 1;
    bool has_extra = true;
    int32_t extra_plant = 0;
    int32_t extra_meat = 0;

    void write(net::Writer& w) const
    {
        w.u32((uint32_t)food);
        w.u32((uint32_t)plant);
        if (!has_ack)
            return;
        w.u32(ack);
        if (!has_pace)
            return;
        w.u8(pace);
        if (!has_extra)
            return;
        w.u32((uint32_t)extra_plant);
        w.u32((uint32_t)extra_meat);
    }

    bool read(net::Reader& r)
    {
        food = (int32_t)r.u32();
        plant = (int32_t)r.u32();
        has_ack = has_pace = has_extra = false;
        ack = 0;
        pace = 1;
        extra_plant = extra_meat = 0;
        if (!r.ok())
            return false;
        if (r.left() >= 4) {
            ack = r.u32();
            has_ack = r.ok();
        }
        if (has_ack && r.left() >= 1) {
            pace = r.u8();
            has_pace = r.ok();
        }
        if (has_pace && r.left() >= 8) {
            extra_plant = (int32_t)r.u32();
            extra_meat = (int32_t)r.u32();
            has_extra = r.ok();
        }
        return true;
    }
};

// MSG_CELL_FOOD (36, reliable, guest -> host):
//   i32 amount, u8 plant[, u32 meal[, i32 spent (BUG-1249)]].
struct FoodGuest {
    int32_t amount = 0;
    bool plant = false;
    bool has_meal = false;
    uint32_t meal = 0;
    bool has_spent = false;
    int32_t spent = 0;

    void write(net::Writer& w) const
    {
        w.u32((uint32_t)amount);
        w.u8(plant ? 1u : 0u);
        if (!has_meal)
            return;
        w.u32(meal);
        if (has_spent)
            w.u32((uint32_t)spent);
    }

    bool read(net::Reader& r)
    {
        amount = (int32_t)r.u32();
        plant = r.u8() != 0;
        has_meal = has_spent = false;
        meal = 0;
        spent = 0;
        if (!r.ok())
            return false;
        if (r.left() >= 4) {
            meal = r.u32();
            has_meal = r.ok();
        }
        if (has_meal && r.left() >= 4) {
            spent = (int32_t)r.u32();
            has_spent = r.ok();
        }
        return true;
    }
};

// MSG_CELL_KO (44, reliable, Any): u8 player, u8 state, u8 left_tenths, u8 hold_byte.
struct Ko {
    uint8_t player = 0;
    uint8_t state = 0;
    uint8_t left_tenths = 0;
    uint8_t hold_byte = 0;

    void write(net::Writer& w) const
    {
        w.u8(player);
        w.u8(state);
        w.u8(left_tenths);
        w.u8(hold_byte);
    }

    bool read(net::Reader& r)
    {
        player = r.u8();
        state = r.u8();
        left_tenths = r.u8();
        hold_byte = r.u8();
        return r.ok();
    }
};

// MSG_CELL_BITTEN (49, reliable, guest -> host): u32 host cell index.
struct Bitten {
    uint32_t idx = 0;

    void write(net::Writer& w) const { w.u32(idx); }
    bool read(net::Reader& r)
    {
        idx = r.u32();
        return r.ok();
    }
};

// MSG_CELL_MATE (72, RU, Any): u8 kind followed by kind-specific payload.
enum MateKind : uint8_t {
    K_MATE_POSE = 0,
    K_MATE_GONE = 1,
    K_MATE_CALL_WAVE = 2,
    K_MATE_INTERACT = 3,
};

// MSG_CELL_MATE kind 0 (unreliable, guest -> host): 62 bytes.
struct MatePose {
    uint32_t inst = 0;
    wire::Key3 model_key{};
    int level = 0;
    float size = 0.f;
    net::Vec3 pos{};
    float vel[2] = {};
    net::Quat rot{};
    float scale = 0.f;

    void write(net::Writer& w) const
    {
        w.u8(K_MATE_POSE);
        w.u32(inst);
        wire::put_key(w, model_key);
        w.u8(encode_level(level));
        w.f32(size);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        w.f32(vel[0]);
        w.f32(vel[1]);
        w.f32(rot.x);
        w.f32(rot.y);
        w.f32(rot.z);
        w.f32(rot.w);
        w.f32(scale);
    }

    bool read_body(net::Reader& r)
    {
        inst = r.u32();
        model_key = wire::get_key(r);
        level = decode_level(r.u8());
        size = r.f32();
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        vel[0] = r.f32();
        vel[1] = r.f32();
        rot.x = r.f32();
        rot.y = r.f32();
        rot.z = r.f32();
        rot.w = r.f32();
        scale = r.f32();
        return r.ok() && std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z) &&
               std::isfinite(vel[0]) && std::isfinite(vel[1]) && std::isfinite(size) && size > 0.f &&
               std::isfinite(rot.x) && std::isfinite(rot.y) && std::isfinite(rot.z) && std::isfinite(rot.w) &&
               std::isfinite(scale) && scale >= 0.f;
    }

    bool read(net::Reader& r)
    {
        return r.u8() == K_MATE_POSE && r.ok() && read_body(r);
    }
};

// MSG_CELL_MATE kind 1 (reliable, guest -> host): 1 byte.
struct MateGone {
    void write(net::Writer& w) const { w.u8(K_MATE_GONE); }
    bool read(net::Reader& r) { return r.u8() == K_MATE_GONE && r.ok(); }
};

// MSG_CELL_MATE kind 2 (reliable, Any): u8(2), u8 player.
struct MateCallWave {
    uint8_t player = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_MATE_CALL_WAVE);
        w.u8(player);
    }

    bool read_body(net::Reader& r)
    {
        player = r.u8();
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        return r.u8() == K_MATE_CALL_WAVE && r.ok() && read_body(r);
    }
};

// MSG_CELL_MATE kind 3 (reliable, guest -> host): ExecuteInteraction relay (42 bytes).
struct MateInteract {
    uint8_t sub_kind = 0;
    uint32_t hidx = 0;
    uint32_t part_a = 0;
    uint32_t part_b = 0;
    float hit_pos[3] = {};
    float normal[3] = {};
    float scale = 0.f;

    void write(net::Writer& w) const
    {
        w.u8(K_MATE_INTERACT);
        w.u8(sub_kind);
        w.u32(hidx);
        w.u32(part_a);
        w.u32(part_b);
        for (int i = 0; i < 3; i++)
            w.f32(std::isfinite(hit_pos[i]) ? hit_pos[i] : 0.f);
        for (int i = 0; i < 3; i++)
            w.f32(std::isfinite(normal[i]) ? normal[i] : 0.f);
        w.f32(scale);
    }

    bool read_body(net::Reader& r)
    {
        sub_kind = r.u8();
        hidx = r.u32();
        part_a = r.u32();
        part_b = r.u32();
        for (int i = 0; i < 3; i++)
            hit_pos[i] = r.f32();
        for (int i = 0; i < 3; i++)
            normal[i] = r.f32();
        scale = r.f32();
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        return r.u8() == K_MATE_INTERACT && r.ok() && read_body(r);
    }
};

} // namespace wire::cell
