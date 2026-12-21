// Portable payload structs for Creature stage social messages (MSG_SOCIAL, BUG-1999).
// Every struct preserves 100% byte-for-byte wire compatibility with 0.8.6..0.8.9, including
// optional trailing fields (pack_limit, ability details, and BUG-1984/BUG-1990 sequence ids).
// Rules of the wire structs: wire/common.h.
#pragma once

#include <cmath>
#include <cstdint>

#include "common.h"

namespace wire::creature_social {

enum Kind : uint8_t {
    K_ACT = 0,
    K_PROGRESS = 1,
    K_RESULT = 2,
    K_GOAL = 3,
    K_ENGAGE = 4,
    K_PROMPT = 5,
    K_SOLO = 6,
    K_PACK = 7,
    K_DISMISS = 8,
    K_INTERACT = 9,
    K_PRE_ENGAGE = 10,
    K_CANCEL = 11,
};

// K_ENGAGE: u8 kind, u16 id [, u8 pack_limit [, u16 seq]]
struct Engage {
    uint16_t id = 0;
    bool has_pack_limit = false;
    uint8_t pack_limit = 0;
    bool has_seq = false;
    uint16_t seq = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_ENGAGE);
        w.u16(id);
        if (has_pack_limit) {
            w.u8(pack_limit);
            if (has_seq)
                w.u16(seq);
        }
    }
    bool read_body(uint16_t npc_id, net::Reader& r)
    {
        id = npc_id;
        has_pack_limit = false;
        pack_limit = 0;
        has_seq = false;
        seq = 0;
        if (r.left() >= 1) {
            has_pack_limit = true;
            pack_limit = r.u8();
            if (r.left() >= 2) {
                has_seq = true;
                seq = r.u16();
            }
        }
        return r.ok();
    }
    bool read(net::Reader& r)
    {
        uint8_t k = r.u8();
        uint16_t npc_id = r.u16();
        if (!r.ok() || k != K_ENGAGE)
            return false;
        return read_body(npc_id, r);
    }
};

// K_CANCEL: u8 kind, u16 id [, u16 seq]
struct Cancel {
    uint16_t id = 0;
    uint16_t seq = 0; // non-zero written as optional trailing u16

    void write(net::Writer& w) const
    {
        w.u8(K_CANCEL);
        w.u16(id);
        if (seq != 0)
            w.u16(seq);
    }
    bool read_body(uint16_t npc_id, net::Reader& r)
    {
        id = npc_id;
        seq = r.left() >= 2 ? r.u16() : 0;
        return r.ok();
    }
    bool read(net::Reader& r)
    {
        uint8_t k = r.u8();
        uint16_t npc_id = r.u16();
        if (!r.ok() || k != K_CANCEL)
            return false;
        return read_body(npc_id, r);
    }
};

// K_ACT: u8 kind, u16 id, u32 ability_type [, u32 key, f32 pts [, u16 seq]]
struct Act {
    uint16_t id = 0;
    uint32_t ability_type = 0;
    bool has_details = false;
    uint32_t key = 0xFFFFFFFFu;
    float pts = 0.f;
    uint16_t seq = 0; // non-zero written as optional trailing u16 when has_details is true

    void write(net::Writer& w) const
    {
        w.u8(K_ACT);
        w.u16(id);
        w.u32(ability_type);
        if (has_details) {
            w.u32(key);
            w.f32(pts);
            if (seq != 0)
                w.u16(seq);
        }
    }
    bool read_body(uint16_t npc_id, net::Reader& r)
    {
        id = npc_id;
        ability_type = r.u32();
        has_details = false;
        key = 0xFFFFFFFFu;
        pts = 0.f;
        seq = 0;
        if (r.ok() && r.left() >= 8) {
            has_details = true;
            key = r.u32();
            pts = r.f32();
            if (!std::isfinite(pts))
                return false;
            if (r.left() >= 2)
                seq = r.u16();
        }
        return r.ok();
    }
    bool read(net::Reader& r)
    {
        uint8_t k = r.u8();
        uint16_t npc_id = r.u16();
        if (!r.ok() || k != K_ACT)
            return false;
        return read_body(npc_id, r);
    }
};

// K_PROMPT: u8 kind, u16 id, u8 index, u8 count, u32 type, u32 key, u32 anim [, u16 seq]
struct Prompt {
    uint16_t id = 0;
    uint8_t index = 0;
    uint8_t count = 0;
    uint32_t type = 0;
    uint32_t key = 0;
    uint32_t anim = 0;
    uint16_t seq = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_PROMPT);
        w.u16(id);
        w.u8(index);
        w.u8(count);
        w.u32(type);
        w.u32(key);
        w.u32(anim);
        if (seq != 0)
            w.u16(seq);
    }
    bool read_body(uint16_t npc_id, net::Reader& r)
    {
        id = npc_id;
        index = r.u8();
        count = r.u8();
        type = r.u32();
        key = r.u32();
        anim = r.u32();
        seq = r.left() >= 2 ? r.u16() : 0;
        return r.ok() && count > 0 && index < count;
    }
    bool read(net::Reader& r)
    {
        uint8_t k = r.u8();
        uint16_t npc_id = r.u16();
        if (!r.ok() || k != K_PROMPT)
            return false;
        return read_body(npc_id, r);
    }
};

// K_PROGRESS: u8 kind, u16 id, u8 done, u8 needed [, u16 seq]
struct Progress {
    uint16_t id = 0;
    uint8_t done = 0;
    uint8_t needed = 0;
    uint16_t seq = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_PROGRESS);
        w.u16(id);
        w.u8(done);
        w.u8(needed);
        if (seq != 0)
            w.u16(seq);
    }
    bool read_body(uint16_t npc_id, net::Reader& r)
    {
        id = npc_id;
        done = r.u8();
        needed = r.u8();
        seq = r.left() >= 2 ? r.u16() : 0;
        return r.ok() && needed > 0;
    }
    bool read(net::Reader& r)
    {
        uint8_t k = r.u8();
        uint16_t npc_id = r.u16();
        if (!r.ok() || k != K_PROGRESS)
            return false;
        return read_body(npc_id, r);
    }
};

// K_RESULT: u8 kind, u16 id, u8 player, u8 ok, u32 anim, f32 dna [, u16 seq]
struct Result {
    uint16_t id = 0;
    uint8_t player = 0;
    bool ok = false;
    uint32_t anim = 0;
    float dna = 0.f;
    uint16_t seq = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_RESULT);
        w.u16(id);
        w.u8(player);
        w.u8(ok ? 1u : 0u);
        w.u32(anim);
        w.f32(dna);
        if (seq != 0)
            w.u16(seq);
    }
    bool read_body(uint16_t npc_id, net::Reader& r)
    {
        id = npc_id;
        player = r.u8();
        ok = r.u8() != 0;
        anim = r.u32();
        dna = r.f32();
        seq = r.left() >= 2 ? r.u16() : 0;
        return r.ok() && std::isfinite(dna) && dna >= 0.f && dna < 10000.f;
    }
    bool read(net::Reader& r)
    {
        uint8_t k = r.u8();
        uint16_t npc_id = r.u16();
        if (!r.ok() || k != K_RESULT)
            return false;
        return read_body(npc_id, r);
    }
};

} // namespace wire::creature_social
