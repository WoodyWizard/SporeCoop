// Portable payload structs for the Civilization family (civ, BUG-2228):
//   MSG_CIV_STATE (37), MSG_CIV_CMD (38), MSG_CIV_BUILD (39),
//   MSG_ROLE (46), MSG_CIV_ALARM (47), MSG_CIV_WALLET (74).
// Every struct is byte-identical to 0.8.15 on the wire. Rules: wire/common.h.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "common.h"
#include "../net/protocol.h"

namespace wire::civ {

// ---------------- MSG_CIV_WALLET (74, reliable, Any) ----------------
enum WalletKind : uint8_t {
    K_WALLET_ASK = 1,
    K_WALLET_SET = 2,
    K_WALLET_ADD = 3,
    K_WALLET_REPORT = 4,
    K_WALLET_TRANSFER = 5,
};

// K_WALLET_ASK (1 B), K_WALLET_SET / K_WALLET_ADD / K_WALLET_REPORT (13 B: u8 kind, u32 seq, f64 v).
struct WalletOp {
    uint8_t kind = K_WALLET_ASK;
    uint32_t seq = 0;
    double v = 0.0;

    void write(net::Writer& w) const
    {
        w.u8(kind);
        if (kind != K_WALLET_ASK) {
            w.u32(seq);
            w.f64(v);
        }
    }

    bool read_body(uint8_t k, net::Reader& r)
    {
        kind = k;
        seq = 0;
        v = 0.0;
        if (kind == K_WALLET_ASK)
            return r.ok();
        if (kind != K_WALLET_SET && kind != K_WALLET_ADD && kind != K_WALLET_REPORT)
            return false;
        seq = r.u32();
        v = r.f64();
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        uint8_t k = r.u8();
        return r.ok() && read_body(k, r);
    }
};

// K_WALLET_TRANSFER (10 B: u8(5), u8 to, f64 amount).
struct WalletTransfer {
    uint8_t to = 0;
    double amount = 0.0;

    void write(net::Writer& w) const
    {
        w.u8(K_WALLET_TRANSFER);
        w.u8(to);
        w.f64(amount);
    }

    bool read_body(net::Reader& r)
    {
        to = r.u8();
        amount = r.f64();
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        return r.u8() == K_WALLET_TRANSFER && r.ok() && read_body(r);
    }
};

// ---------------- MSG_ROLE (46, reliable, guest -> host) ----------------
// u8 role (0..3)[, u16 req_seq (BUG-1989)].
struct Role {
    uint8_t role = 0;
    bool has_seq = false;
    uint16_t req_seq = 0;

    void write(net::Writer& w) const
    {
        w.u8(role);
        if (has_seq)
            w.u16(req_seq);
    }

    bool read(net::Reader& r)
    {
        role = r.u8();
        has_seq = false;
        req_seq = 0;
        if (!r.ok() || role >= 4)
            return false;
        if (r.left() >= 2) {
            req_seq = r.u16();
            has_seq = r.ok();
        }
        return r.ok();
    }
};

// ---------------- MSG_CIV_ALARM (47, reliable, host -> guests) ----------------
// u8 city_idx, u8 kind, u8 owner.
struct Alarm {
    uint8_t city_idx = 0;
    uint8_t kind = 0;
    uint8_t owner = 0;

    void write(net::Writer& w) const
    {
        w.u8(city_idx);
        w.u8(kind);
        w.u8(owner);
    }

    bool read(net::Reader& r)
    {
        city_idx = r.u8();
        kind = r.u8();
        owner = r.u8();
        return r.ok();
    }
};

// ---------------- MSG_CIV_BUILD (39, reliable, host -> guests) ----------------
constexpr uint8_t kNextCitySite = 0xFF;
constexpr uint8_t kRoadList = 0xFE;
constexpr uint32_t kFoundInstant = 1;

// Building placement (city_idx < 0xFE) or next city site (city_idx == 0xFF, noun 0 or 1, pos 0).
struct Build {
    uint8_t city_idx = 0;
    uint32_t noun = 0;
    net::Vec3 pos{};

    void write(net::Writer& w) const
    {
        w.u8(city_idx);
        w.u32(noun);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
    }

    bool read_body(uint8_t ci, net::Reader& r)
    {
        city_idx = ci;
        noun = r.u32();
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        uint8_t ci = r.u8();
        if (!r.ok() || ci == kRoadList)
            return false;
        return read_body(ci, r);
    }
};

// Trade routes list (u8(0xFE), u8 n, n x {u8 a, u8 b, u8 type}).
struct RoadList {
    std::vector<std::array<uint8_t, 3>> routes;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(routes.size(), 255);
        w.u8(kRoadList);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            w.u8(routes[i][0]);
            w.u8(routes[i][1]);
            w.u8(routes[i][2]);
        }
    }

    bool read_body(net::Reader& r)
    {
        routes.clear();
        uint8_t n = r.u8();
        if (!r.ok())
            return false;
        routes.reserve(n);
        for (uint8_t i = 0; i < n && r.ok(); i++) {
            uint8_t a = r.u8();
            uint8_t b = r.u8();
            uint8_t t = r.u8();
            if (r.ok())
                routes.push_back({a, b, t});
        }
        if (!r.ok())
            routes.clear();
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        return r.u8() == kRoadList && r.ok() && read_body(r);
    }
};

// ---------------- MSG_CIV_CMD (38, reliable, Any) ----------------
enum CmdKind : uint8_t {
    K_CMD_ORDER = 0,
    K_CMD_MOVE = 1,
    K_CMD_BUY = 2,
    K_CMD_BUILD = 3,
    K_CMD_GIVE = 4,
    K_CMD_SUPER = 5,
    K_CMD_SPACE_BUILD = 5,
    K_CMD_BUYCITY = 6,
    K_CMD_CAPTURE = 7,
    K_CMD_SPECIALTY = 8,
    K_CMD_SELL_VEHICLE = 21,
    K_CMD_VEHICLE_STANCE = 22,
    K_CMD_NAME_ANTHEM = 24,
    K_CMD_COMM_SURRENDER = 25,
};

struct Target {
    uint8_t kind = 0;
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
        return r.ok();
    }
};

struct CmdOrder {
    uint16_t id = 0;
    int32_t type = 0;
    int32_t flag = 0;
    Target target{};

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_ORDER);
        w.u16(id);
        w.u32((uint32_t)type);
        w.u32((uint32_t)flag);
        target.write(w);
    }

    bool read_body(net::Reader& r)
    {
        id = r.u16();
        type = (int32_t)r.u32();
        flag = (int32_t)r.u32();
        return target.read(r);
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_ORDER && r.ok() && read_body(r); }
};

struct CmdMove {
    uint16_t id = 0;
    net::Vec3 pos{};
    int32_t flag = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_MOVE);
        w.u16(id);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        w.u32((uint32_t)flag);
    }

    bool read_body(net::Reader& r)
    {
        id = r.u16();
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        flag = (int32_t)r.u32();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_MOVE && r.ok() && read_body(r); }
};

struct CmdBuy {
    uint8_t city_idx = 0;
    uint8_t loco = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_BUY);
        w.u8(city_idx);
        w.u8(loco);
    }

    bool read_body(net::Reader& r)
    {
        city_idx = r.u8();
        loco = r.u8();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_BUY && r.ok() && read_body(r); }
};

struct CmdBuild {
    uint8_t city_idx = 0;
    uint32_t noun = 0;
    net::Vec3 pos{};
    bool has_paid = false;
    float paid = 0.f;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_BUILD);
        w.u8(city_idx);
        w.u32(noun);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        if (has_paid)
            w.f32(paid);
    }

    bool read_body(net::Reader& r)
    {
        city_idx = r.u8();
        noun = r.u32();
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        has_paid = false;
        paid = 0.f;
        if (!r.ok())
            return false;
        if (r.left() >= 4) {
            paid = r.f32();
            has_paid = r.ok();
        }
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_BUILD && r.ok() && read_body(r); }
};

struct CmdGive {
    static constexpr size_t kMaxIds = 64;
    uint8_t what = 0; // 0 = vehicles, 1 = city
    uint8_t to = 0;
    std::vector<uint16_t> ids;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(ids.size(), kMaxIds);
        w.u8(K_CMD_GIVE);
        w.u8(what);
        w.u8(to);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++)
            w.u16(ids[i]);
    }

    bool read_body(net::Reader& r)
    {
        ids.clear();
        what = r.u8();
        to = r.u8();
        uint8_t n = r.u8();
        if (!r.ok())
            return false;
        ids.reserve(n);
        for (uint8_t i = 0; i < n && r.ok(); i++)
            ids.push_back(r.u16());
        if (!r.ok())
            ids.clear();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_GIVE && r.ok() && read_body(r); }
};

struct CmdSuper {
    int32_t type = 0;
    float pos[3] = {};

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_SUPER);
        w.u32((uint32_t)type);
        w.f32(pos[0]);
        w.f32(pos[1]);
        w.f32(pos[2]);
    }

    bool read_body(net::Reader& r)
    {
        type = (int32_t)r.u32();
        pos[0] = r.f32();
        pos[1] = r.f32();
        pos[2] = r.f32();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_SUPER && r.ok() && read_body(r); }
};

struct CmdSpaceBuild {
    uint32_t place = 0;
    uint32_t noun = 0;
    net::Vec3 city_pos{};
    net::Vec3 pos{};

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_SPACE_BUILD);
        w.u32(place);
        w.u32(noun);
        w.f32(city_pos.x);
        w.f32(city_pos.y);
        w.f32(city_pos.z);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
    }

    bool read_body(net::Reader& r)
    {
        place = r.u32();
        noun = r.u32();
        city_pos.x = r.f32();
        city_pos.y = r.f32();
        city_pos.z = r.f32();
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_SPACE_BUILD && r.ok() && read_body(r); }
};

struct CmdBuyCity {
    uint8_t city_idx = 0;
    float price = 0.f;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_BUYCITY);
        w.u8(city_idx);
        w.f32(price);
    }

    bool read_body(net::Reader& r)
    {
        city_idx = r.u8();
        price = r.f32();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_BUYCITY && r.ok() && read_body(r); }
};

struct CmdCapture {
    uint8_t city_idx = 0;
    uint8_t type = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_CAPTURE);
        w.u8(city_idx);
        w.u8(type);
    }

    bool read_body(net::Reader& r)
    {
        city_idx = r.u8();
        type = r.u8();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_CAPTURE && r.ok() && read_body(r); }
};

struct CmdSpecialtyAsk {
    uint8_t city_idx = 0;
    int32_t type = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_SPECIALTY);
        w.u8(city_idx);
        w.u32((uint32_t)type);
    }

    bool read_body(net::Reader& r)
    {
        city_idx = r.u8();
        type = (int32_t)r.u32();
        return r.ok() && type >= 0 && type <= 2;
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_SPECIALTY && r.ok() && read_body(r); }
};

struct CmdSpecialtyAnswer {
    uint8_t city_idx = 0;
    bool take = false;
    int32_t type = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_SPECIALTY);
        w.u8(city_idx);
        w.u8(take ? 1u : 0u);
        w.u32((uint32_t)type);
    }

    bool read_body(net::Reader& r)
    {
        city_idx = r.u8();
        take = r.u8() != 0;
        type = (int32_t)r.u32();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_SPECIALTY && r.ok() && read_body(r); }
};

struct CmdSellVehicle {
    uint16_t vid = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_SELL_VEHICLE);
        w.u16(vid);
    }

    bool read_body(net::Reader& r)
    {
        vid = r.u16();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_SELL_VEHICLE && r.ok() && read_body(r); }
};

struct CmdVehicleStance {
    uint16_t vid = 0;
    uint8_t stance = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_VEHICLE_STANCE);
        w.u16(vid);
        w.u8(stance);
    }

    bool read_body(net::Reader& r)
    {
        vid = r.u16();
        stance = r.u8();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_VEHICLE_STANCE && r.ok() && read_body(r); }
};

struct AnthemBlob {
    uint32_t drums = 0;
    uint32_t bass = 0;
    std::vector<int32_t> pitches;
    std::vector<float> durs;
    std::vector<int32_t> insts;
    std::vector<uint32_t> extra;

    void write(net::Writer& w) const
    {
        w.u32(drums);
        w.u32(bass);
        const size_t pn = std::min<size_t>(std::min(pitches.size(), durs.size()), 64);
        w.u8((uint8_t)pn);
        for (size_t i = 0; i < pn; i++) {
            w.u32((uint32_t)pitches[i]);
            w.f32(durs[i]);
        }
        const size_t in_n = std::min<size_t>(insts.size(), 16);
        w.u8((uint8_t)in_n);
        for (size_t i = 0; i < in_n; i++)
            w.u32((uint32_t)insts[i]);
        const size_t xn = std::min<size_t>(extra.size(), 32);
        w.u8((uint8_t)xn);
        for (size_t i = 0; i < xn; i++)
            w.u32(extra[i]);
    }

    bool read(net::Reader& r)
    {
        *this = AnthemBlob{};
        drums = r.u32();
        bass = r.u32();
        uint8_t pn = r.u8();
        if (!r.ok() || pn == 0 || pn > 64)
            return false;
        pitches.resize(pn);
        durs.resize(pn);
        for (uint8_t i = 0; i < pn; i++) {
            pitches[i] = (int32_t)r.u32();
            durs[i] = r.f32();
            if (!r.ok() || !std::isfinite(durs[i]) || durs[i] < 0.0f || durs[i] > 32.0f)
                return false;
        }
        uint8_t in_n = r.u8();
        if (!r.ok() || in_n > 16)
            return false;
        insts.resize(in_n);
        for (uint8_t i = 0; i < in_n; i++)
            insts[i] = (int32_t)r.u32();
        uint8_t xn = r.u8();
        if (!r.ok() || xn > 32)
            return false;
        extra.resize(xn);
        for (uint8_t i = 0; i < xn; i++)
            extra[i] = r.u32();
        return r.ok();
    }
};

struct CmdNameAnthemCiv {
    uint8_t city_idx = 0;
    uint8_t mask = 0;
    std::string city_name;
    std::string civ_name;
    AnthemBlob anthem{};

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_NAME_ANTHEM);
        w.u8(0);
        w.u8(city_idx);
        w.u8(mask);
        if (mask & 1u)
            w.str8(city_name);
        if (mask & 2u)
            w.str8(civ_name);
        if (mask & 4u)
            anthem.write(w);
    }

    bool read_sub_body(net::Reader& r)
    {
        city_idx = r.u8();
        mask = r.u8();
        city_name = (mask & 1u) ? r.str8() : std::string{};
        civ_name = (mask & 2u) ? r.str8() : std::string{};
        anthem = AnthemBlob{};
        if ((mask & 4u) && !anthem.read(r))
            return false;
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        return r.u8() == K_CMD_NAME_ANTHEM && r.u8() == 0 && r.ok() && read_sub_body(r);
    }
};

struct CmdNameAnthemSpaceColony {
    uint32_t place = 0;
    net::Vec3 city_pos{};
    std::string name;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_NAME_ANTHEM);
        w.u8(1);
        w.u32(place);
        w.f32(city_pos.x);
        w.f32(city_pos.y);
        w.f32(city_pos.z);
        w.str8(name);
    }

    bool read_sub_body(net::Reader& r)
    {
        place = r.u32();
        city_pos.x = r.f32();
        city_pos.y = r.f32();
        city_pos.z = r.f32();
        name = r.str8();
        return r.ok() && !name.empty() && std::isfinite(city_pos.x) && std::isfinite(city_pos.y) &&
               std::isfinite(city_pos.z);
    }

    bool read(net::Reader& r)
    {
        return r.u8() == K_CMD_NAME_ANTHEM && r.u8() == 1 && r.ok() && read_sub_body(r);
    }
};

struct CmdNameAnthemSpaceEmpire {
    std::string name;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_NAME_ANTHEM);
        w.u8(2);
        w.str8(name);
    }

    bool read_sub_body(net::Reader& r)
    {
        name = r.str8();
        return r.ok() && !name.empty() && name.size() <= 64;
    }

    bool read(net::Reader& r)
    {
        return r.u8() == K_CMD_NAME_ANTHEM && r.u8() == 2 && r.ok() && read_sub_body(r);
    }
};

struct CmdCommSurrender {
    uint32_t speaker_pol = 0;

    void write(net::Writer& w) const
    {
        w.u8(K_CMD_COMM_SURRENDER);
        w.u32(speaker_pol);
    }

    bool read_body(net::Reader& r)
    {
        speaker_pol = r.u32();
        return r.ok();
    }

    bool read(net::Reader& r) { return r.u8() == K_CMD_COMM_SURRENDER && r.ok() && read_body(r); }
};

// ---------------- MSG_CIV_STATE (37, unreliable/reliable, host -> guests) ----------------
enum StateChunkKind : uint8_t {
    K_CHUNK_TRADE_CASH_VFX = 0xF1,
    K_CHUNK_VEH_ROSTER = 0xF2,
    K_CHUNK_NODE_CAPTURE = 0xF3,
    K_CHUNK_SPECIALTY = 0xF4,
    K_CHUNK_NAME_ANTHEM = 0xF5,
    K_CHUNK_ORNAMENT = 0xF6,
    K_CHUNK_SW_FX = 0xF7,
    K_CHUNK_VEH_KIN = 0xF8,
    K_CHUNK_INFLUENCE = 0xF9,
    K_CHUNK_TRIBE = 0xFA,
    K_CHUNK_TURRET = 0xFB,
    K_CHUNK_SHOT_FIRED = 0xFC,
    K_CHUNK_HP = 0xFD,
    K_CHUNK_SHOT = 0xFE,
};

constexpr uint32_t kHpRotMagic = 0x31544F52u; // "ROT1"

struct StateHeader {
    uint16_t cycle = 0;
    uint8_t chunk = 0;
    uint8_t chunks = 0;

    void write(net::Writer& w) const
    {
        w.u16(cycle);
        w.u8(chunk);
        w.u8(chunks);
    }

    bool read(net::Reader& r)
    {
        cycle = r.u16();
        chunk = r.u8();
        chunks = r.u8();
        return r.ok();
    }
};

struct StateCity {
    net::Vec3 pos{};
    uint32_t pol = 0;
    uint8_t owner = 0xFF;
    float capture = 0.f;
    uint32_t capture_by = 0;

    void write(net::Writer& w) const
    {
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        w.u32(pol);
        w.u8(owner);
        w.f32(capture);
        w.u32(capture_by);
    }

    bool read(net::Reader& r)
    {
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        pol = r.u32();
        owner = r.u8();
        capture = r.f32();
        capture_by = r.u32();
        return r.ok() && std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z);
    }
};

struct StateNode {
    net::Vec3 pos{};
    uint32_t pol = 0;

    void write(net::Writer& w) const
    {
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        w.u32(pol);
    }

    bool read(net::Reader& r)
    {
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        pol = r.u32();
        return r.ok() && std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z);
    }
};

struct StateBuilding {
    uint32_t noun = 0;
    net::Vec3 pos{};
    bool ruined = false;

    void write(net::Writer& w) const
    {
        w.u32(noun);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        w.u8(ruined ? 1u : 0u);
    }

    bool read(net::Reader& r)
    {
        noun = r.u32();
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        ruined = r.u8() != 0;
        return r.ok() && std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z);
    }
};

struct StateVehicle {
    uint16_t id = 0;
    uint8_t owner = 0xFF;
    uint32_t pol = 0;
    uint8_t purpose = 0;
    uint8_t loco = 0;
    net::Vec3 pos{};
    net::Quat rot{};
    float hp = 0.f;

    void write(net::Writer& w) const
    {
        w.u16(id);
        w.u8(owner);
        w.u32(pol);
        w.u8(purpose);
        w.u8(loco);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        w.f32(rot.x);
        w.f32(rot.y);
        w.f32(rot.z);
        w.f32(rot.w);
        w.f32(hp);
    }

    bool read(net::Reader& r)
    {
        id = r.u16();
        owner = r.u8();
        pol = r.u32();
        purpose = r.u8();
        loco = r.u8();
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        rot.x = r.f32();
        rot.y = r.f32();
        rot.z = r.f32();
        rot.w = r.f32();
        hp = r.f32();
        return r.ok() && purpose <= 2 && loco <= 2 && std::isfinite(pos.x) && std::isfinite(pos.y) &&
               std::isfinite(pos.z) && std::isfinite(rot.x) && std::isfinite(rot.y) && std::isfinite(rot.z) &&
               std::isfinite(rot.w) && std::isfinite(hp);
    }
};

// Main MSG_CIV_STATE snapshot chunk (chunks > 0).
struct StateChunk {
    StateHeader hdr{};
    uint8_t total_cities = 0;
    uint8_t city_start = 0;
    std::vector<StateCity> cities;
    std::vector<StateNode> nodes;
    uint8_t bld_city = 0xFF;
    std::vector<StateBuilding> buildings;
    std::vector<StateVehicle> vehicles;
    bool has_time = false;
    uint32_t time_ms = 0;
    bool has_tops = false;
    std::vector<float> top_speeds;

    void write(net::Writer& w) const
    {
        hdr.write(w);
        w.u8(total_cities);
        w.u8(city_start);
        w.u8((uint8_t)cities.size());
        for (const auto& c : cities)
            c.write(w);
        w.u8((uint8_t)nodes.size());
        for (const auto& n : nodes)
            n.write(w);
        w.u8(bld_city);
        if (bld_city != 0xFF) {
            w.u8((uint8_t)buildings.size());
            for (const auto& b : buildings)
                b.write(w);
        }
        w.u8((uint8_t)vehicles.size());
        for (const auto& v : vehicles)
            v.write(w);
        if (has_time) {
            w.u32(time_ms);
            if (has_tops) {
                const size_t nv = std::min(vehicles.size(), top_speeds.size());
                for (size_t i = 0; i < nv; i++)
                    w.f32(top_speeds[i]);
            }
        }
    }

    bool read(net::Reader& r)
    {
        cities.clear();
        nodes.clear();
        buildings.clear();
        vehicles.clear();
        top_speeds.clear();
        has_time = has_tops = false;
        time_ms = 0;
        if (!hdr.read(r) || hdr.chunks == 0)
            return false;
        total_cities = r.u8();
        city_start = r.u8();
        uint8_t nc = r.u8();
        if (!r.ok() || (uint32_t)city_start + nc > total_cities)
            return false;
        cities.reserve(nc);
        for (uint8_t i = 0; i < nc; i++) {
            StateCity c;
            if (!c.read(r))
                return false;
            cities.push_back(c);
        }
        uint8_t nn = r.u8();
        if (!r.ok())
            return false;
        nodes.reserve(nn);
        for (uint8_t i = 0; i < nn; i++) {
            StateNode n;
            if (!n.read(r))
                return false;
            nodes.push_back(n);
        }
        bld_city = r.u8();
        if (!r.ok())
            return false;
        if (bld_city != 0xFF) {
            uint8_t nb = r.u8();
            if (!r.ok())
                return false;
            buildings.reserve(nb);
            for (uint8_t i = 0; i < nb; i++) {
                StateBuilding b;
                if (!b.read(r))
                    return false;
                buildings.push_back(b);
            }
        }
        uint8_t nv = r.u8();
        if (!r.ok())
            return false;
        vehicles.reserve(nv);
        for (uint8_t i = 0; i < nv; i++) {
            StateVehicle v;
            if (!v.read(r))
                return false;
            vehicles.push_back(v);
        }
        if (r.left() == 4) {
            time_ms = r.u32();
            has_time = r.ok();
        } else if (nv > 0 && r.left() == 4 + (size_t)nv * 4) {
            time_ms = r.u32();
            has_time = r.ok();
            top_speeds.resize(nv);
            for (uint8_t i = 0; i < nv; i++)
                top_speeds[i] = r.f32();
            has_tops = r.ok();
        }
        return r.ok();
    }
};

// MSG_CIV_STATE chunk 0xFE / 0xFC (shots).
struct ShotRow {
    uint8_t kind = 0;
    uint16_t id = 0;
    net::Vec3 at{};
    net::Vec3 aim{};
    uint8_t tkind = 0;
    uint16_t tid = 0;
    uint32_t tnoun = 0;
    net::Vec3 tpos{};
    uint8_t count = 0;
    bool stopped = false;

    void write(net::Writer& w, bool counted) const
    {
        w.u8(kind);
        w.u16(id);
        w.f32(at.x);
        w.f32(at.y);
        w.f32(at.z);
        w.f32(aim.x);
        w.f32(aim.y);
        w.f32(aim.z);
        w.u8(tkind);
        w.u16(tid);
        w.u32(tnoun);
        w.f32(tpos.x);
        w.f32(tpos.y);
        w.f32(tpos.z);
        if (counted) {
            w.u8(count);
            w.u8(stopped ? 1u : 0u);
        }
    }

    bool read(net::Reader& r, bool counted)
    {
        kind = r.u8();
        id = r.u16();
        at.x = r.f32();
        at.y = r.f32();
        at.z = r.f32();
        aim.x = r.f32();
        aim.y = r.f32();
        aim.z = r.f32();
        tkind = r.u8();
        tid = r.u16();
        tnoun = r.u32();
        tpos.x = r.f32();
        tpos.y = r.f32();
        tpos.z = r.f32();
        count = 0;
        stopped = false;
        if (counted) {
            count = r.u8();
            stopped = (r.u8() & 1u) != 0;
        }
        return r.ok() && (kind == 1 || kind == 3) && std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z) &&
               std::isfinite(aim.x) && std::isfinite(aim.y) && std::isfinite(aim.z) && std::isfinite(tpos.x) &&
               std::isfinite(tpos.y) && std::isfinite(tpos.z);
    }
};

struct ShotChunk {
    bool counted = true;
    std::vector<ShotRow> rows;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(rows.size(), 255);
        w.u16(0);
        w.u8(counted ? K_CHUNK_SHOT_FIRED : K_CHUNK_SHOT);
        w.u8(0);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++)
            rows[i].write(w, counted);
    }

    bool read_body(bool is_counted, net::Reader& r)
    {
        counted = is_counted;
        rows.clear();
        uint8_t n = r.u8();
        if (!r.ok())
            return false;
        rows.reserve(n);
        for (uint8_t i = 0; i < n; i++) {
            ShotRow row;
            if (!row.read(r, counted))
                return false;
            rows.push_back(row);
        }
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        if (!h.read(r) || h.chunks != 0 || (h.chunk != K_CHUNK_SHOT && h.chunk != K_CHUNK_SHOT_FIRED))
            return false;
        return read_body(h.chunk == K_CHUNK_SHOT_FIRED, r);
    }
};

// MSG_CIV_STATE chunk 0xFD (building HP + optional ROT1 orientation tail).
struct BuildingHpRow {
    uint32_t noun = 0;
    net::Vec3 pos{};
    float hp = 0.f;
};

struct BuildingHpChunk {
    uint8_t city_idx = 0;
    std::vector<BuildingHpRow> rows;
    bool has_rots = false;
    std::vector<std::array<int16_t, 4>> rots;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(rows.size(), 64);
        w.u16(0);
        w.u8(K_CHUNK_HP);
        w.u8(0);
        w.u8(city_idx);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            w.u32(rows[i].noun);
            w.f32(rows[i].pos.x);
            w.f32(rows[i].pos.y);
            w.f32(rows[i].pos.z);
            w.f32(rows[i].hp);
        }
        if (has_rots && n > 0 && rots.size() >= n) {
            w.u32(kHpRotMagic);
            for (size_t i = 0; i < n; i++) {
                w.u16((uint16_t)rots[i][0]);
                w.u16((uint16_t)rots[i][1]);
                w.u16((uint16_t)rots[i][2]);
                w.u16((uint16_t)rots[i][3]);
            }
        }
    }

    bool read_body(net::Reader& r)
    {
        rows.clear();
        rots.clear();
        has_rots = false;
        city_idx = r.u8();
        uint8_t n = r.u8();
        if (!r.ok() || n > 64)
            return false;
        rows.resize(n);
        for (uint8_t i = 0; i < n; i++) {
            rows[i].noun = r.u32();
            rows[i].pos.x = r.f32();
            rows[i].pos.y = r.f32();
            rows[i].pos.z = r.f32();
            rows[i].hp = r.f32();
        }
        if (!r.ok())
            return false;
        if (n > 0 && r.left() >= 4 + (size_t)n * 8) {
            net::Reader peek = r;
            if (peek.u32() == kHpRotMagic) {
                r.u32();
                rots.resize(n);
                for (uint8_t i = 0; i < n; i++) {
                    rots[i][0] = (int16_t)r.u16();
                    rots[i][1] = (int16_t)r.u16();
                    rots[i][2] = (int16_t)r.u16();
                    rots[i][3] = (int16_t)r.u16();
                }
                has_rots = r.ok();
            }
        }
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_HP && read_body(r);
    }
};

// MSG_CIV_STATE chunk 0xFB (turret positions + optional HP/ruin tail).
struct TurretChunk {
    uint8_t city_idx = 0;
    std::vector<net::Vec3> positions;
    bool has_hp = false;
    std::vector<float> hp;
    std::vector<uint8_t> ruined;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(positions.size(), 40);
        w.u16(0);
        w.u8(K_CHUNK_TURRET);
        w.u8(0);
        w.u8(city_idx);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            w.f32(positions[i].x);
            w.f32(positions[i].y);
            w.f32(positions[i].z);
        }
        if (has_hp && hp.size() >= n && ruined.size() >= n) {
            w.u8(1);
            for (size_t i = 0; i < n; i++) {
                w.f32(std::isfinite(hp[i]) ? hp[i] : 0.f);
                w.u8(ruined[i]);
            }
        }
    }

    bool read_body(net::Reader& r)
    {
        positions.clear();
        hp.clear();
        ruined.clear();
        has_hp = false;
        city_idx = r.u8();
        uint8_t n = r.u8();
        if (!r.ok() || n > 40)
            return false;
        positions.resize(n);
        for (uint8_t i = 0; i < n; i++) {
            positions[i].x = r.f32();
            positions[i].y = r.f32();
            positions[i].z = r.f32();
            if (!r.ok() || !std::isfinite(positions[i].x) || !std::isfinite(positions[i].y) ||
                !std::isfinite(positions[i].z))
                return false;
        }
        if (r.left() >= 1 && r.u8() == 1) {
            hp.resize(n);
            ruined.resize(n);
            for (uint8_t i = 0; i < n; i++) {
                hp[i] = r.f32();
                ruined[i] = r.u8();
            }
            if (r.ok())
                has_hp = true;
        }
        return true;
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_TURRET && read_body(r);
    }
};

// MSG_CIV_STATE chunk 0xFA (surviving Tribe-stage villages).
struct TribeChunk {
    std::vector<net::Vec3> positions;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(positions.size(), 80);
        w.u16(0);
        w.u8(K_CHUNK_TRIBE);
        w.u8(0);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            w.f32(positions[i].x);
            w.f32(positions[i].y);
            w.f32(positions[i].z);
        }
    }

    bool read_body(net::Reader& r)
    {
        positions.clear();
        uint8_t n = r.u8();
        if (!r.ok())
            return false;
        positions.resize(n);
        for (uint8_t i = 0; i < n; i++) {
            positions[i].x = r.f32();
            positions[i].y = r.f32();
            positions[i].z = r.f32();
            if (!r.ok() || !std::isfinite(positions[i].x) || !std::isfinite(positions[i].y) ||
                !std::isfinite(positions[i].z))
                return false;
        }
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_TRIBE && read_body(r);
    }
};

// MSG_CIV_STATE chunk 0xF9 (religious followers + economic buy meters/prices).
struct InfluenceRow {
    uint8_t city_idx = 0;
    uint32_t conv = 0;
    std::vector<std::pair<uint32_t, int32_t>> followers;
    float buy = 0.f;
    uint32_t buyer = 0;
    std::vector<std::pair<uint32_t, float>> prices;
};

struct InfluenceChunk {
    std::vector<InfluenceRow> rows;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(rows.size(), 255);
        w.u16(0);
        w.u8(K_CHUNK_INFLUENCE);
        w.u8(0);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            const auto& row = rows[i];
            w.u8(row.city_idx);
            w.u32(row.conv);
            const size_t nf = std::min<size_t>(row.followers.size(), 64);
            w.u8((uint8_t)nf);
            for (size_t j = 0; j < nf; j++) {
                w.u32(row.followers[j].first);
                w.u32((uint32_t)row.followers[j].second);
            }
            w.f32(row.buy);
            w.u32(row.buyer);
            const size_t np = std::min<size_t>(row.prices.size(), 64);
            w.u8((uint8_t)np);
            for (size_t j = 0; j < np; j++) {
                w.u32(row.prices[j].first);
                w.f32(row.prices[j].second);
            }
        }
    }

    bool read_body(net::Reader& r)
    {
        rows.clear();
        uint8_t n = r.u8();
        if (!r.ok())
            return false;
        rows.reserve(n);
        for (uint8_t k = 0; k < n && r.ok(); k++) {
            InfluenceRow x;
            x.city_idx = r.u8();
            x.conv = r.u32();
            uint8_t nf = r.u8();
            if (!r.ok() || nf > 64)
                return false;
            x.followers.reserve(nf);
            for (uint8_t j = 0; j < nf && r.ok(); j++) {
                uint32_t p = r.u32();
                int32_t v = (int32_t)r.u32();
                x.followers.push_back({p, v});
            }
            x.buy = r.f32();
            x.buyer = r.u32();
            uint8_t np = r.u8();
            if (!r.ok() || np > 64)
                return false;
            x.prices.reserve(np);
            for (uint8_t j = 0; j < np && r.ok(); j++) {
                uint32_t p = r.u32();
                float v = r.f32();
                x.prices.push_back({p, v});
            }
            rows.push_back(std::move(x));
        }
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_INFLUENCE && read_body(r);
    }
};

// MSG_CIV_STATE chunk 0xF8 (20 Hz moving-vehicle kinematics).
struct VehKinRow {
    uint16_t id = 0;
    net::Vec3 pos{};
    net::Quat rot{};
    net::Vec3 vel{};
    float top = 0.f;
};

struct VehKinChunk {
    uint16_t seq = 0;
    uint32_t time_ms = 0;
    std::vector<VehKinRow> rows;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(rows.size(), 32);
        w.u16(seq);
        w.u8(K_CHUNK_VEH_KIN);
        w.u8(0);
        w.u32(time_ms);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            const auto& row = rows[i];
            w.u16(row.id);
            w.f32(row.pos.x);
            w.f32(row.pos.y);
            w.f32(row.pos.z);
            w.f32(row.rot.x);
            w.f32(row.rot.y);
            w.f32(row.rot.z);
            w.f32(row.rot.w);
            w.f32(row.vel.x);
            w.f32(row.vel.y);
            w.f32(row.vel.z);
            w.f32(row.top);
        }
    }

    bool read(net::Reader& r)
    {
        rows.clear();
        StateHeader h;
        if (!h.read(r) || h.chunk != K_CHUNK_VEH_KIN || h.chunks != 0)
            return false;
        seq = h.cycle;
        time_ms = r.u32();
        uint8_t n = r.u8();
        if (!r.ok() || n > 32)
            return false;
        rows.resize(n);
        for (uint8_t i = 0; i < n; i++) {
            auto& row = rows[i];
            row.id = r.u16();
            row.pos.x = r.f32();
            row.pos.y = r.f32();
            row.pos.z = r.f32();
            row.rot.x = r.f32();
            row.rot.y = r.f32();
            row.rot.z = r.f32();
            row.rot.w = r.f32();
            row.vel.x = r.f32();
            row.vel.y = r.f32();
            row.vel.z = r.f32();
            row.top = r.f32();
            if (!r.ok())
                return false;
        }
        return r.ok();
    }
};

// MSG_CIV_STATE chunk 0xF7 (superweapon visual FX replay).
struct SwFxChunk {
    uint8_t city_idx = 0;
    uint8_t sw_type = 0;
    float pos[3] = {};

    void write(net::Writer& w) const
    {
        w.u16(0);
        w.u8(K_CHUNK_SW_FX);
        w.u8(0);
        w.u8(city_idx);
        w.u8(sw_type);
        w.f32(pos[0]);
        w.f32(pos[1]);
        w.f32(pos[2]);
    }

    bool read_body(net::Reader& r)
    {
        city_idx = r.u8();
        sw_type = r.u8();
        pos[0] = r.f32();
        pos[1] = r.f32();
        pos[2] = r.f32();
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_SW_FX && read_body(r);
    }
};

// MSG_CIV_STATE chunk 0xF6 (city ornaments & wall style).
struct OrnamentEntry {
    uint32_t prop = 0;
    net::Vec3 pos{};
};

struct OrnamentChunk {
    uint8_t city_idx = 0;
    uint32_t wall_style = 0;
    std::vector<OrnamentEntry> entries;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(entries.size(), 32);
        w.u16(0);
        w.u8(K_CHUNK_ORNAMENT);
        w.u8(0);
        w.u8(city_idx);
        w.u32(wall_style);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            w.u32(entries[i].prop);
            w.f32(entries[i].pos.x);
            w.f32(entries[i].pos.y);
            w.f32(entries[i].pos.z);
        }
    }

    bool read_body(net::Reader& r)
    {
        entries.clear();
        city_idx = r.u8();
        wall_style = r.u32();
        uint8_t n = r.u8();
        if (!r.ok() || n > 32)
            return false;
        entries.resize(n);
        for (uint8_t i = 0; i < n; i++) {
            entries[i].prop = r.u32();
            entries[i].pos.x = r.f32();
            entries[i].pos.y = r.f32();
            entries[i].pos.z = r.f32();
            if (!r.ok() || !std::isfinite(entries[i].pos.x) || !std::isfinite(entries[i].pos.y) ||
                !std::isfinite(entries[i].pos.z))
                return false;
        }
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_ORNAMENT && read_body(r);
    }
};

// MSG_CIV_STATE chunk 0xF5 (live city name, civ name, and anthem).
struct NameAnthemChunk {
    uint8_t city_idx = 0;
    uint32_t cpol = 0;
    std::string city_name;
    std::string civ_name;
    bool has_anthem = false;
    AnthemBlob anthem{};

    void write(net::Writer& w) const
    {
        w.u16(0);
        w.u8(K_CHUNK_NAME_ANTHEM);
        w.u8(0);
        w.u8(city_idx);
        w.u32(cpol);
        w.str8(city_name);
        w.str8(civ_name);
        w.u8(has_anthem ? 1u : 0u);
        if (has_anthem)
            anthem.write(w);
    }

    bool read_body(net::Reader& r)
    {
        city_idx = r.u8();
        cpol = r.u32();
        city_name = r.str8();
        civ_name = r.str8();
        has_anthem = r.u8() != 0;
        anthem = AnthemBlob{};
        if (!r.ok())
            return false;
        if (has_anthem && !anthem.read(r))
            return false;
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_NAME_ANTHEM && read_body(r);
    }
};

// MSG_CIV_STATE chunk 0xF4 (per-city specialties).
struct SpecialtyChunk {
    std::vector<uint8_t> specs;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(specs.size(), 250);
        w.u16(0);
        w.u8(K_CHUNK_SPECIALTY);
        w.u8(0);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++)
            w.u8(specs[i]);
    }

    bool read_body(net::Reader& r)
    {
        specs.clear();
        uint8_t n = r.u8();
        if (!r.ok() || n > 250)
            return false;
        specs.resize(n);
        for (uint8_t i = 0; i < n; i++)
            specs[i] = r.u8();
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_SPECIALTY && read_body(r);
    }
};

// MSG_CIV_STATE chunk 0xF3 (spice geyser capture & hostile derrick takeover bars).
struct NodeCaptureRow {
    uint8_t node_idx = 0;
    net::Vec3 pos{};
    uint8_t claiming_active = 0;
    uint32_t claiming_pol = 0xFFFFFFFFu;
    uint16_t claiming_veh_id = 0;
    uint16_t elapsed_ms = 0;
    uint32_t hostile_pol[3] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    float hostile_prog[3] = {0.f, 0.f, 0.f};

    static float clamp_prog(float p)
    {
        return (!std::isfinite(p) || p <= 0.f) ? 0.f : (p >= 1.f ? 1.f : p);
    }

    static uint16_t clamp_elapsed(uint32_t ms)
    {
        return ms > 5000u ? 5000u : (uint16_t)ms;
    }

    void write(net::Writer& w) const
    {
        w.u8(node_idx);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        w.u8(claiming_active ? 1u : 0u);
        w.u32(claiming_active ? claiming_pol : 0xFFFFFFFFu);
        w.u16(claiming_active ? claiming_veh_id : 0u);
        w.u16(claiming_active ? clamp_elapsed(elapsed_ms) : 0u);
        for (int k = 0; k < 3; k++) {
            float p = clamp_prog(hostile_prog[k]);
            w.u32(p > 0.f ? hostile_pol[k] : 0xFFFFFFFFu);
            w.f32(p);
        }
    }

    bool read(net::Reader& r)
    {
        *this = NodeCaptureRow{};
        node_idx = r.u8();
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        claiming_active = r.u8() ? 1u : 0u;
        claiming_pol = r.u32();
        claiming_veh_id = r.u16();
        elapsed_ms = clamp_elapsed(r.u16());
        for (int k = 0; k < 3; k++) {
            hostile_pol[k] = r.u32();
            float raw = r.f32();
            if (!r.ok())
                return false;
            hostile_prog[k] = clamp_prog(raw);
            if (hostile_prog[k] <= 0.f)
                hostile_pol[k] = 0xFFFFFFFFu;
        }
        if (!r.ok() || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
            return false;
        if (!claiming_active) {
            claiming_pol = 0xFFFFFFFFu;
            claiming_veh_id = 0;
            elapsed_ms = 0;
        }
        return true;
    }
};

struct NodeCaptureChunk {
    std::vector<NodeCaptureRow> rows;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(rows.size(), 64);
        w.u16(0);
        w.u8(K_CHUNK_NODE_CAPTURE);
        w.u8(0);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++)
            rows[i].write(w);
    }

    bool read_body(net::Reader& r)
    {
        rows.clear();
        uint8_t n = r.u8();
        if (!r.ok() || n == 0 || n > 64)
            return false;
        rows.reserve(n);
        for (uint8_t i = 0; i < n; i++) {
            NodeCaptureRow row;
            if (!row.read(r))
                return false;
            rows.push_back(row);
        }
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_NODE_CAPTURE && read_body(r);
    }
};

// MSG_CIV_STATE chunk 0xF2 (vehicle roster order badge & under-attack pulse).
struct VehRosterChunk {
    std::vector<std::pair<uint16_t, uint8_t>> rows;

    void write(net::Writer& w) const
    {
        const size_t n = std::min<size_t>(rows.size(), 240);
        w.u16(0);
        w.u8(K_CHUNK_VEH_ROSTER);
        w.u8(0);
        w.u8((uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            w.u16(rows[i].first);
            w.u8(rows[i].second);
        }
    }

    bool read_body(net::Reader& r)
    {
        rows.clear();
        uint8_t n = r.u8();
        if (!r.ok() || n > 240)
            return false;
        rows.reserve(n);
        for (uint8_t i = 0; i < n; i++) {
            uint16_t id = r.u16();
            uint8_t packed = r.u8();
            if (!r.ok())
                return false;
            rows.push_back({id, packed});
        }
        return r.ok();
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_VEH_ROSTER && read_body(r);
    }
};

// MSG_CIV_STATE chunk 0xF1 (trade delivery floating +Sporebucks VFX).
struct TradeCashVfxChunk {
    net::Vec3 pos{};
    uint32_t trader_pol = 0;
    uint32_t city_pol = 0;

    void write(net::Writer& w) const
    {
        w.u16(0);
        w.u8(K_CHUNK_TRADE_CASH_VFX);
        w.u8(0);
        w.f32(pos.x);
        w.f32(pos.y);
        w.f32(pos.z);
        w.u32(trader_pol);
        w.u32(city_pol);
    }

    bool read_body(net::Reader& r)
    {
        pos.x = r.f32();
        pos.y = r.f32();
        pos.z = r.f32();
        trader_pol = r.u32();
        city_pol = r.u32();
        return r.ok() && std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z);
    }

    bool read(net::Reader& r)
    {
        StateHeader h;
        return h.read(r) && h.chunks == 0 && h.chunk == K_CHUNK_TRADE_CASH_VFX && read_body(r);
    }
};

} // namespace wire::civ
