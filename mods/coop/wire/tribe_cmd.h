// Portable payload structs for Tribe stage guest-to-host commands (MSG_TRIBE_CMD, BUG-1999).
// Preserves 100% byte-for-byte wire compatibility with 0.8.6..0.8.9, including the optional
// trailing rotation quaternion and final-drop flag used by kCmdMoveTool (BUG-1662 / BUG-1778).
// Rules of the wire structs: wire/common.h.
#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

#include "common.h"
#include "../net/protocol.h"

namespace wire::tribe_cmd {

constexpr size_t kMaxIds = 64;
constexpr uint8_t kKindMoveTool = 8; // matches tribe_logic::kCmdMoveTool

struct Target {
    uint8_t kind = 0; // 0 none, 1 member id, 2 world object (noun + pos)
    uint16_t id = 0;
    uint32_t noun = 0;
    net::Vec3 pos{};

    void write(net::Writer& w) const
    {
        w.u8(kind);
        w.u16(id);
        w.u32(noun);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
    }
    bool read(net::Reader& r)
    {
        kind = r.u8();
        id = r.u16();
        noun = r.u32();
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        return r.ok() && std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z);
    }
};

// MSG_TRIBE_CMD: u8 kind, u8 n, n x u16 ids, u32 action, Target target, Vec3 pos [, Quat rot [, u8 is_final]]
struct Command {
    uint8_t kind = 0;
    std::vector<uint16_t> ids;
    int32_t action = 0;
    Target target{};
    net::Vec3 pos{};
    bool has_move_ext = false; // present on kKindMoveTool
    net::Quat rot{};
    bool has_final = false;
    bool is_final = false;

    void write(net::Writer& w) const
    {
        w.u8(kind);
        const size_t n = ids.size() < kMaxIds ? ids.size() : kMaxIds;
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++)
            w.u16(ids[i]);
        w.u32((uint32_t)action);
        target.write(w);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        if (kind == kKindMoveTool && has_move_ext) {
            w.f32(rot.x);
            w.f32(rot.y);
            w.f32(rot.z);
            w.f32(rot.w);
            if (has_final)
                w.u8(is_final ? 1u : 0u);
        }
    }

    bool read(net::Reader& r)
    {
        ids.clear();
        has_move_ext = false;
        rot = {};
        has_final = false;
        is_final = false;

        kind = r.u8();
        uint8_t n = r.u8();
        if (!r.ok() || n > kMaxIds)
            return false;
        ids.reserve(n);
        for (uint8_t i = 0; i < n && r.ok(); i++)
            ids.push_back(r.u16());
        action = (int32_t)r.u32();
        if (!target.read(r))
            return false;
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        if (!r.ok() || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
            return false;

        if (kind == kKindMoveTool) {
            rot.x = r.f32();
            rot.y = r.f32();
            rot.z = r.f32();
            rot.w = r.f32();
            if (!r.ok() || !std::isfinite(rot.x) || !std::isfinite(rot.y) || !std::isfinite(rot.z) ||
                !std::isfinite(rot.w))
                return false;
            has_move_ext = true;
            if (r.left() >= 1) {
                has_final = true;
                is_final = r.u8() != 0;
            }
        }
        return r.ok();
    }
};

} // namespace wire::tribe_cmd
