// Golden-byte tests of the game modules' message payloads (mods/coop/wire/*.h, C6 of docs/plan-0.7.15.md;
// docs/04-netcode.md#netcode-wire-structs). make test; built with AddressSanitizer.
//
// Per message kind:
//   * golden(): a fixed value written by the struct is exactly the bytes in the test (hex), the bytes the feature's
//     hand-written writer produced before the struct existed (its Writer calls are copied here verbatim as `legacy`),
//     and they read back to the same value with nothing left over;
//   * the C6 behaviour changes (a malformed payload the old hand parse used and the struct refuses) as rejects().
// A changed byte here is a wire change: 0.7.14 and 0.7.15 must still play together.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "fields_wire.h"
#include "wire/cell.h"
#include "wire/civ.h"
#include "wire/common.h"
#include "wire/shared_res.h"
#include "wire/space_allies.h"
#include "wire/space_badges.h"
#include "wire/space_contracts.h"
#include "wire/space_core.h"
#include "wire/space_diplomacy.h"
#include "wire/space_finale.h"
#include "wire/space_map.h"
#include "wire/space_planets.h"
#include "wire/space_eco.h"
#include "wire/space_rivalry.h"
#include "wire/space_trade.h"
#include "wire/space_ufo.h"
#include "wire/creature_social.h"
#include "wire/tribe_anim.h"
#include "wire/tribe_cmd.h"
#define WSYNC_PORTABLE_ONLY
#include "wsync.h"
#undef WSYNC_PORTABLE_ONLY
#define VOTE_WIRE_ONLY
#include "vote.cpp"
#undef VOTE_WIRE_ONLY

static int g_fail = 0;
static int g_golden = 0;
#define CHECK(c, ...)                                                    \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s ", __FILE__, __LINE__, #c);         \
            printf(__VA_ARGS__);                                         \
            printf("\n");                                                \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

static std::string hex(const std::vector<uint8_t>& v)
{
    static const char* d = "0123456789abcdef";
    std::string s;
    for (uint8_t b : v) {
        s += d[b >> 4];
        s += d[b & 15];
    }
    return s;
}

template <class T>
static std::vector<uint8_t> enc(const T& x)
{
    net::Writer w;
    x.write(w);
    return w.data;
}

// `want`: the bytes as hex (spaces allowed between fields); `legacy`: the old hand-written writer's output for the
// same value (nullptr: the test only pins the hex)
template <class T>
static void golden(const char* name, const T& x, const char* want, const net::Writer* legacy)
{
    std::string w;
    for (const char* p = want; *p; p++)
        if (*p != ' ')
            w += *p;
    auto b = enc(x);
    CHECK(hex(b) == w, "%s: bytes %s, golden %s", name, hex(b).c_str(), w.c_str());
    if (legacy)
        CHECK(legacy->data == b, "%s: the old writer gave %s, the struct %s", name, hex(legacy->data).c_str(), hex(b).c_str());
    net::Reader r(b.data(), b.size());
    T y;
    CHECK(y.read(r), "%s: the golden bytes are rejected", name);
    CHECK(r.left() == 0, "%s: %zu bytes left", name, r.left());
    CHECK(enc(y) == b, "%s: read back and written again differs", name);
    g_golden++;
}

// a payload the struct refuses (a C6 behaviour change or an old check moved into read)
template <class T>
static void rejects(const char* name, const std::vector<uint8_t>& b)
{
    net::Reader r(b.data(), b.size());
    T y;
    CHECK(!y.read(r), "%s: accepted %s", name, hex(b).c_str());
}

// a payload the struct still takes (an older peer's shorter message, trailing bytes of a newer one)
template <class T>
static T accepts(const char* name, const std::vector<uint8_t>& b)
{
    net::Reader r(b.data(), b.size());
    T y;
    CHECK(y.read(r), "%s: rejected %s", name, hex(b).c_str());
    return y;
}

static std::vector<uint8_t> cut(std::vector<uint8_t> v, size_t n)
{
    v.resize(v.size() > n ? v.size() - n : 0);
    return v;
}

// ---------------------------------------------------------------- per feature
// (one function per wire header, in kind order)

// space_map.cpp: K_ROSTER 10, K_ROSTER_REQ 11, K_KEPT 12, K_KEPT_DONE 13
static void test_space_map()
{
    namespace m = wire::space_map;
    spacemap::Colony c;
    c.planet = 0x02001234;
    c.name = "Ab";
    c.star_name = "Sol";
    c.spice[0] = 0x11; c.spice[1] = 0x22; c.spice[2] = 0x33;
    c.spice_name = "Red";
    c.cities = 3;
    c.home = true;
    m::Roster ro;
    ro.version = 7; ro.part = 0; ro.parts = 2;
    ro.head.home_star = 0x1234; ro.head.home_planet = 0x01001234; ro.head.place = 0x80001234;
    ro.head.galaxy_pos = {1.f, 2.f, -3.f};
    ro.head.empire_name = "Emp"; ro.head.star_now_name = "S"; ro.head.color = 0xFF00FF00; ro.head.political_id = 0x99;
    ro.head.money = 5000;
    ro.colonies = {c};
    {
        // the old send_roster: body = put_head(with_pos) + u8 n + colonies; then u32 version, u8 part, u8 parts, body
        net::Writer body;
        body.u32(ro.head.home_star); body.u32(ro.head.home_planet); body.u32(ro.head.place);
        body.f32(ro.head.galaxy_pos.x); body.f32(ro.head.galaxy_pos.y); body.f32(ro.head.galaxy_pos.z);
        body.str8(ro.head.empire_name.substr(0, 64)); body.str8(ro.head.star_now_name.substr(0, 64));
        body.u32(ro.head.color); body.u32(ro.head.political_id); body.u32((uint32_t)ro.head.money);
        net::Writer cols;
        cols.u32(c.planet); cols.str8(c.name.substr(0, 64)); cols.str8(c.star_name.substr(0, 64));
        for (uint32_t k : c.spice) cols.u32(k);
        cols.str8(c.spice_name.substr(0, 32)); cols.u16(c.cities); cols.u8(c.home ? 1 : 0);
        body.u8(1);
        body.raw(cols.data.data(), cols.size());
        net::Writer w;
        w.u32(ro.version); w.u8(0); w.u8(2); w.raw(body.data.data(), body.size());
        golden("map K_ROSTER part 0", ro,
               "07000000 00 02 34120000 34120001 34120080 0000803f 00000040 000040c0 03456d70 0153 00ff00ff 99000000 88130000"
               " 01 34120002 024162 03536f6c 11000000 22000000 33000000 03526564 0300 01",
               &w);
        auto back = accepts<m::Roster>("map K_ROSTER star", w.data);
        CHECK(back.colonies.size() == 1 && back.colonies[0].star == 0x1234, "the colony's star from its planet id");
        // a cut part: not used, but its header is (the parts bookkeeping)
        net::Reader r(w.data.data(), w.data.size() - 1);
        m::Roster x;
        CHECK(!x.read(r) && x.head_ok && x.version == 7 && x.parts == 2, "a cut part keeps its header");
        rejects<m::Roster>("map K_ROSTER part >= parts", {7, 0, 0, 0, 2, 2, 0});
        rejects<m::Roster>("map K_ROSTER no parts", {7, 0, 0, 0, 0, 0, 0});
    }
    m::Roster r1;
    r1.version = 8; r1.part = 1; r1.parts = 2;
    {
        net::Writer w;
        w.u32(8); w.u8(1); w.u8(2); w.u8(0);
        golden("map K_ROSTER part 1", r1, "08000000 01 02 00", &w);
    }
    golden("map K_ROSTER_REQ", m::RosterReq{}, "", nullptr);
    m::Kept k;
    k.to = 2;
    k.planets = {0x01000005, 0x02000006};
    {
        net::Writer w; // the old send_kept
        w.u8(k.to);
        uint8_t n = (uint8_t)std::min<size_t>(k.planets.size(), 200);
        w.u8(n);
        for (uint8_t i = 0; i < n; i++)
            w.u32(k.planets[i]);
        golden("map K_KEPT", k, "02 02 05000001 06000002", &w);
    }
    m::Kept big;
    big.planets.assign(300, 1);
    CHECK(enc(big).size() == 2 + 200 * 4, "K_KEPT is cut at 200 colonies as before");
    m::KeptDone d;
    d.failed = {0x01000005};
    {
        net::Writer w; // the old kept_tick
        w.u8((uint8_t)d.failed.size());
        for (uint32_t p : d.failed)
            w.u32(p);
        golden("map K_KEPT_DONE", d, "01 05000001", &w);
        rejects<m::KeptDone>("map K_KEPT_DONE cut (C6)", cut(w.data, 1));
    }
    // BUG-2124 / BUG-2126 (space 1.14): optional tagged correlation suffix on K_KEPT and K_KEPT_DONE,
    // plus opt-in single-packet <=250 legacy K_KEPT encoding for 0.8.13/0.8.14 peers.
    {
        m::Kept kt;
        kt.to = 2;
        kt.planets = {0x01000005u, 0x02000006u};
        kt.has_tag = true;
        kt.transfer_id = 0x11223344u;
        kt.batch_index = 1;
        kt.total_batches = 2;
        golden("map K_KEPT (space 1.14 tagged)", kt, "02 02 05000001 06000002 4b54 01 44332211 0100 0200", nullptr);
        auto kt_bytes = enc(kt);
        auto kt_rt = accepts<m::Kept>("map K_KEPT tagged round-trip", kt_bytes);
        CHECK(kt_rt.has_tag && kt_rt.transfer_id == 0x11223344u && kt_rt.batch_index == 1 && kt_rt.total_batches == 2 &&
                  kt_rt.planets == kt.planets,
              "tagged K_KEPT fields round-trip");
        // Every truncated tag suffix (1..10 trailing bytes) must be rejected; 0 trailing bytes parses untagged.
        const size_t kt_base = kt_bytes.size() - m::kKeptTagBytes;
        auto kt_legacy = accepts<m::Kept>("map K_KEPT base untagged",
                                          std::vector<uint8_t>(kt_bytes.begin(), kt_bytes.begin() + kt_base));
        CHECK(!kt_legacy.has_tag && kt_legacy.planets == kt.planets, "untagged K_KEPT has_tag=false");
        for (size_t tail = 1; tail < m::kKeptTagBytes; tail++)
            rejects<m::Kept>("map K_KEPT truncated tag tail",
                             std::vector<uint8_t>(kt_bytes.begin(), kt_bytes.begin() + kt_base + tail));
        auto kt_extra = kt_bytes;
        kt_extra.push_back(0x00);
        rejects<m::Kept>("map K_KEPT extra trailing byte after tag", kt_extra);

        // Malformed tag tails (bad magic, bad ver, transfer_id=0, total_batches=0, batch_index>=total_batches)
        auto kt_bad = kt_bytes;
        kt_bad[kt_base] ^= 0x01;
        rejects<m::Kept>("map K_KEPT bad tag magic", kt_bad);
        kt_bad = kt_bytes;
        kt_bad[kt_base + 2] = 2;
        rejects<m::Kept>("map K_KEPT bad tag ver 2", kt_bad);
        kt_bad = kt_bytes;
        kt_bad[kt_base + 2] = 0;
        rejects<m::Kept>("map K_KEPT bad tag ver 0", kt_bad);
        m::Kept kt_z = kt;
        kt_z.transfer_id = 0;
        rejects<m::Kept>("map K_KEPT transfer_id=0", enc(kt_z));
        kt_z = kt;
        kt_z.total_batches = 0;
        rejects<m::Kept>("map K_KEPT total_batches=0", enc(kt_z));
        kt_z = kt;
        kt_z.batch_index = 2;
        kt_z.total_batches = 2;
        rejects<m::Kept>("map K_KEPT batch_index==total_batches", enc(kt_z));
        kt_z.batch_index = 3;
        rejects<m::Kept>("map K_KEPT batch_index>total_batches", enc(kt_z));

        // Tagged K_KEPT always caps at 200 planets per batch; opt-in allow_legacy_250 encodes up to 250 untagged
        m::Kept kt_many;
        kt_many.planets.assign(250, 7u);
        kt_many.has_tag = true;
        kt_many.transfer_id = 1;
        kt_many.batch_index = 0;
        kt_many.total_batches = 2;
        kt_many.allow_legacy_250 = true;
        CHECK(enc(kt_many).size() == 2 + 200 * 4 + m::kKeptTagBytes, "tagged K_KEPT stays capped at 200");

        m::Kept k250;
        k250.to = 1;
        k250.allow_legacy_250 = true;
        for (uint32_t i = 1; i <= 250; i++)
            k250.planets.push_back(i);
        auto b250 = enc(k250);
        CHECK(b250.size() == 2 + 250 * 4 && b250.size() + 2 <= 1163, "legacy 250-ID K_KEPT fits kMaxSingle (1163 B)");
        auto r250 = accepts<m::Kept>("map K_KEPT legacy 250 round-trip", b250);
        CHECK(!r250.has_tag && r250.planets.size() == 250 && r250.planets.front() == 1 && r250.planets.back() == 250,
              "legacy 250-ID K_KEPT decodes all 250 untagged");
        m::Kept k300;
        k300.allow_legacy_250 = true;
        k300.planets.assign(300, 1u);
        CHECK(enc(k300).size() == 2 + 250 * 4, "allow_legacy_250 caps at 250");

        // Tagged K_KEPT_DONE golden bytes, truncation, and malformed tag rejection
        m::KeptDone dt;
        dt.failed = {0x01000005u};
        dt.has_tag = true;
        dt.transfer_id = 0x11223344u;
        dt.batch_index = 1;
        dt.total_batches = 2;
        golden("map K_KEPT_DONE (space 1.14 tagged)", dt, "01 05000001 4b54 01 44332211 0100 0200", nullptr);
        auto dt_bytes = enc(dt);
        auto dt_rt = accepts<m::KeptDone>("map K_KEPT_DONE tagged round-trip", dt_bytes);
        CHECK(dt_rt.has_tag && dt_rt.transfer_id == 0x11223344u && dt_rt.batch_index == 1 && dt_rt.total_batches == 2 &&
                  dt_rt.failed == dt.failed,
              "tagged K_KEPT_DONE fields round-trip");
        const size_t dt_base = dt_bytes.size() - m::kKeptTagBytes;
        for (size_t tail = 1; tail < m::kKeptTagBytes; tail++)
            rejects<m::KeptDone>("map K_KEPT_DONE truncated tag tail",
                                 std::vector<uint8_t>(dt_bytes.begin(), dt_bytes.begin() + dt_base + tail));
        auto dt_extra = dt_bytes;
        dt_extra.push_back(0xAA);
        rejects<m::KeptDone>("map K_KEPT_DONE extra trailing byte after tag", dt_extra);
        m::KeptDone dt_bad = dt;
        dt_bad.transfer_id = 0;
        rejects<m::KeptDone>("map K_KEPT_DONE transfer_id=0", enc(dt_bad));
        dt_bad = dt;
        dt_bad.batch_index = 2;
        rejects<m::KeptDone>("map K_KEPT_DONE batch_index>=total", enc(dt_bad));

        // supports_kept_batches helper check
        CHECK(!m::supports_kept_batches(false, {{8, 1, 14}}), "unnegotiated peer does not support kept batches");
        CHECK(!m::supports_kept_batches(true, {{8, 1, 13}}), "space 1.13 does not support kept batches");
        CHECK(m::supports_kept_batches(true, {{8, 1, 14}}), "space 1.14 supports kept batches");
        CHECK(!m::supports_kept_batches(true, {{8, 2, 0}}), "different major rev does not match");
    }
    // BUG-1151: K_COLONY 14 / K_KEPT_COLONY 15, one part of a colony's cities
    m::ColonyPart cp;
    cp.to = 1; cp.planet = 0x01460035; cp.hash = 0xAABBCCDD; cp.total = 5; cp.offset = 2; cp.bytes = {7, 8, 9};
    golden("map K_COLONY part", cp, "01 35004601 ddccbbaa 0500 0200 0300 070809", nullptr);
    rejects<m::ColonyPart>("map K_COLONY part past its total", {1, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 2, 0, 7, 8});
    rejects<m::ColonyPart>("map K_COLONY part cut", {1, 0, 0, 0, 0, 0, 0, 0, 0, 5, 0, 0, 0, 3, 0, 7, 8});
    // the cities blob: round trip, its ranges
    m::City c1;
    c1.pos[0] = 1; c1.pos[1] = 2; c1.pos[2] = 3; c1.spice = 77; c1.size = 4; c1.max_size = 8; c1.turrets = 3;
    c1.income = 150; c1.happy = 0.5f; c1.specialty = 2; c1.wall = 0x280852F1; c1.name = "Bobton";
    c1.buildings.push_back(std::vector<uint8_t>(0x38, 0x11));
    m::City c2 = c1;
    c2.name = "\xD0\x91";
    c2.buildings.clear();
    std::vector<m::City> cs{c1, c2}, back;
    auto blob = m::put_cities(cs);
    CHECK(m::get_cities(blob, back) && back.size() == 2 && back[0] == c1 && back[1] == c2, "the cities blob round trip");
    CHECK(blob.size() == 2 + (57 + 1 + 6 + 1 + 0x38) + (57 + 1 + 2 + 1), "the cities blob's size (%zu)", blob.size());
    auto bad = blob;
    bad[0] = 2;
    CHECK(!m::get_cities(bad, back), "another blob version is refused");
    CHECK(!m::get_cities(cut(blob, 1), back), "a cut blob is refused");
    m::City nan = c1;
    nan.spice = -1;
    CHECK(!m::get_cities(m::put_cities({nan}), back), "a negative spice is refused");
    std::vector<m::City> many(20, c2);
    CHECK(m::get_cities(m::put_cities(many), back) && back.size() == m::kCityMax, "at most 16 cities");
}

// space_trade.cpp: K_TOOL 70 .. K_INV_DONE 79
static void test_space_trade()
{
    namespace t = wire::space_trade;
    wire::Key3 key;
    key.v[0] = 0xA; key.v[1] = 0xB; key.v[2] = 0xC;
    t::Tool tool;
    tool.to = 1; tool.id = 0x100; tool.key = key; tool.n = 5; tool.name = "Bomb";
    {
        net::Writer w; // the old give()
        w.u8(tool.to); w.u32(tool.id);
        for (uint32_t x : key.v) w.u32(x);
        w.u32((uint32_t)tool.n); w.str8(tool.name);
        golden("trade K_TOOL", tool, "01 00010000 0a000000 0b000000 0c000000 05000000 04426f6d62", &w);
        t::Tool z = tool;
        z.n = 0;
        rejects<t::Tool>("trade K_TOOL 0 charges", enc(z));
        z.n = 1000;
        rejects<t::Tool>("trade K_TOOL 1000 charges", enc(z));
    }
    t::ToolAck ta;
    ta.to = 2; ta.id = 0x100; ta.got = 3; ta.back = 2;
    {
        net::Writer w; // the old K_TOOL handler's answer
        w.u8(ta.to); w.u32(ta.id); w.u32((uint32_t)ta.got); w.u32((uint32_t)(ta.back));
        golden("trade K_TOOL_ACK", ta, "02 00010000 03000000 02000000", &w);
    }
    t::Sell sell;
    sell.to = 1; sell.id = 0x101; sell.planet = 0x01000007; sell.key = key; sell.n = 10; sell.price = 400; sell.name = "Red";
    {
        net::Writer w; // the old sell()
        w.u8(sell.to); w.u32(sell.id); w.u32(sell.planet);
        for (uint32_t x : key.v) w.u32(x);
        w.u32((uint32_t)sell.n); w.u32((uint32_t)sell.price); w.str8(sell.name);
        golden("trade K_SELL", sell, "01 01010000 07000001 0a000000 0b000000 0c000000 0a000000 90010000 03526564", &w);
        t::Offer of;
        static_cast<t::Sell&>(of) = sell;
        golden("trade K_OFFER", of, "01 01010000 07000001 0a000000 0b000000 0c000000 0a000000 90010000 03526564", &w);
        of.price = 0x7FFFFFFF;
        rejects<t::Offer>("trade K_OFFER n x price over an int", enc(of));
        t::Sell s2 = sell;
        s2.price = 0x7FFFFFFF;
        accepts<t::Sell>("trade K_SELL any price (as before)", enc(s2));
    }
    t::SellAck sa;
    sa.to = 2; sa.id = 0x101; sa.got = 10;
    {
        net::Writer w;
        w.u8(sa.to); w.u32(sa.id); w.u32((uint32_t)sa.got);
        golden("trade K_SELL_ACK", sa, "02 01010000 0a000000", &w);
    }
    t::OfferAck oa;
    oa.to = 2; oa.id = 0x102; oa.got = 0; oa.reason = 1;
    {
        net::Writer w; // the old answer_offer
        w.u8(oa.to); w.u32(oa.id); w.u32((uint32_t)oa.got); w.u8(oa.reason);
        golden("trade K_OFFER_ACK", oa, "02 02010000 00000000 01", &w);
    }
    t::OfferCancel oc;
    oc.to = 1; oc.id = 0x102;
    {
        net::Writer w;
        w.u8(oc.to); w.u32(oc.id);
        golden("trade K_OFFER_CANCEL", oc, "01 02010000", &w);
    }
    t::Inv inv;
    inv.slots = 6;
    inv.items = {{2, key, 1, 9}, {4, key, 7, -1}};
    t::InvMsg im;
    im.to = 0; im.id = 3; im.fresh = true; im.inv = inv;
    const char* hold = "0600 0200 02 0a000000 0b000000 0c000000 01000000 09000000 04 0a000000 0b000000 0c000000 07000000 ffffffff";
    auto put_inv_old = [](net::Writer& w, const t::Inv& v) { // the old put_inv
        w.u16((uint16_t)std::clamp(v.slots, 0, 0xFFFF));
        uint16_t n = (uint16_t)std::min<size_t>(v.items.size(), 250);
        w.u16(n);
        for (uint16_t i = 0; i < n; i++) {
            const t::InvItem& x = v.items[i];
            w.u8(x.type);
            for (uint32_t k : x.key.v) w.u32(k);
            w.u32((uint32_t)x.count);
            w.u32((uint32_t)x.ammo);
        }
    };
    {
        net::Writer w; // the old inv_tick
        w.u8(0); w.u32(3); w.u8(1); put_inv_old(w, inv);
        golden("trade K_INV", im, (std::string("00 03000000 01 ") + hold).c_str(), &w);
        t::Inv bad = inv;
        bad.items[0].count = 100001;
        t::InvMsg b = im;
        b.inv = bad;
        rejects<t::InvMsg>("trade K_INV count over 100000", enc(b));
        b.inv = inv;
        b.inv.items[0].ammo = -2;
        rejects<t::InvMsg>("trade K_INV ammo below -1", enc(b));
        net::Writer many; // 251 whole items (the writer cuts at 250)
        many.u8(0); many.u32(3); many.u8(1); many.u16(0); many.u16(251);
        for (int i = 0; i < 251; i++) {
            many.u8(2);
            for (uint32_t k : key.v) many.u32(k);
            many.u32(1); many.u32((uint32_t)-1);
        }
        rejects<t::InvMsg>("trade K_INV 251 items", many.data);
        many.data[8] = 250; // the same, 250 items: one item's bytes left over
        accepts<t::InvMsg>("trade K_INV 250 items", many.data);
    }
    t::InvKept ik;
    ik.to = 1; ik.id = 4; ik.have = true; ik.inv = inv;
    {
        net::Writer w; // the old send_kept_inv
        w.u8(1); w.u32(4); w.u8(1); put_inv_old(w, inv);
        golden("trade K_INV_KEPT", ik, (std::string("01 04000000 01 ") + hold).c_str(), &w);
    }
    t::InvKept none;
    none.to = 1; none.id = 0; none.have = false;
    {
        net::Writer w; // the old "nothing kept" answer
        w.u8(1); w.u32(0); w.u8(0);
        golden("trade K_INV_KEPT none", none, "01 00000000 00", &w);
    }
    t::InvDone dn;
    dn.to = 0; dn.id = 4; dn.restored = 0; dn.failed = 2;
    {
        net::Writer w; // the old K_INV_KEPT handler's answer
        w.u8(0); w.u32(4); w.u16(0); w.u16((uint16_t)2);
        golden("trade K_INV_DONE", dn, "00 04000000 0000 0200", &w);
        auto sh = accepts<t::InvDone>("trade K_INV_DONE without the counts (read as before)", {0, 4, 0, 0, 0});
        CHECK(!sh.has_counts && sh.id == 4, "short K_INV_DONE");
    }
}

// space_badges.cpp: K_BADGES 85, K_BADGES_KEPT 86, K_BADGES_DONE 87
static void test_space_badges()
{
    namespace b = wire::space_badges;
    b::Badges t;
    t.badge = {{0x58B78701, 1}, {0x1234, 2}};
    t.stage = {{0x58B78701, 1}};
    t.event = {{2, 7}};
    t.card = 0xC0DE;
    auto put_list_old = [](net::Writer& w, const std::vector<std::pair<uint32_t, int32_t>>& v) {
        uint16_t n = (uint16_t)std::min<size_t>(v.size(), 1000);
        w.u16(n);
        for (uint16_t i = 0; i < n; i++) {
            w.u32(v[i].first);
            w.u32((uint32_t)v[i].second);
        }
    };
    auto put_old = [&](net::Writer& w, const b::Badges& x) {
        put_list_old(w, x.badge); put_list_old(w, x.stage); put_list_old(w, x.event); w.u32(x.card);
    };
    const char* tables = "0200 0187b758 01000000 34120000 02000000 0100 0187b758 01000000 0100 02000000 07000000 dec00000";
    b::Table tb;
    tb.to = 0; tb.serial = 5; tb.fresh = true; tb.b = t;
    {
        net::Writer w; // the old tick
        w.u8(0); w.u32(5); w.u8(1); put_old(w, t);
        golden("badges K_BADGES", tb, (std::string("00 05000000 01 ") + tables).c_str(), &w);
        b::Table bad = tb;
        bad.b.badge[0].second = 17;
        rejects<b::Table>("badges K_BADGES state 17", enc(bad));
        net::Writer many; // 1001 whole counter entries (the writer cuts at 1000)
        many.u8(0); many.u32(5); many.u8(1);
        many.u16(0); many.u16(0); many.u16(1001);
        for (int i = 0; i < 1001; i++) { many.u32((uint32_t)i); many.u32(1); }
        many.u32(0);
        rejects<b::Table>("badges K_BADGES 1001 counters", many.data);
    }
    b::Kept kp;
    kp.to = 1; kp.serial = 6; kp.have = true; kp.b = t;
    {
        net::Writer w; // the old send_kept
        w.u8(1); w.u32(6); w.u8(1); put_old(w, t);
        golden("badges K_BADGES_KEPT", kp, (std::string("01 06000000 01 ") + tables).c_str(), &w);
    }
    b::Kept none;
    none.to = 1; none.serial = 0;
    {
        net::Writer w; // the old "nothing kept"
        w.u8(1); w.u32(0); w.u8(0);
        golden("badges K_BADGES_KEPT none", none, "01 00000000 00", &w);
    }
    b::Done dn;
    dn.to = 0; dn.serial = 6;
    {
        net::Writer w;
        w.u8(0); w.u32(6);
        golden("badges K_BADGES_DONE", dn, "00 06000000", &w);
    }
}

// space_rivalry.cpp: K_STATE 50 .. K_SET 57
static void test_space_rivalry()
{
    namespace v = wire::space_rivalry;
    v::State st;
    st.rivals = true; st.split = 3; st.total = 10000; st.share = 5000; st.merge = 1;
    st.credits = {{1, 7000}};
    st.rels = {{0, 1, 2}};
    st.props = {{1, 0, 2}};
    {
        net::Writer w; // the old host_broadcast
        w.u8(true); w.u16(3); w.u32((uint32_t)10000); w.u32((uint32_t)5000); w.u16(1);
        w.u8(1); w.u8(1); w.u32((uint32_t)7000);
        w.u8(1); w.u8(0); w.u8(1); w.u8((uint8_t)2);
        w.u8(1); w.u8(1); w.u8(0); w.u8(2);
        golden("rivalry K_STATE", st, "01 0300 10270000 88130000 0100 01 01 581b0000 01 00 01 02 01 01 00 02", &w);
        rejects<v::State>("rivalry K_STATE cut", cut(w.data, 1));
    }
    v::Req rq;
    rq.action = 5; rq.target = 0;
    {
        net::Writer w;
        w.u8(5); w.u8(0);
        golden("rivalry K_REQ", rq, "05 00", &w);
    }
    v::Event ev;
    ev.what = 5; ev.a = 1; ev.b = 0;
    {
        net::Writer w; // the old host_event
        w.u8(5); w.u8(1); w.u8(0);
        golden("rivalry K_EVENT", ev, "05 01 00", &w);
    }
    v::Hit h;
    h.victim = 1; h.dmg = 25.f; h.type = 3; h.dir[0] = 0; h.dir[1] = 0; h.dir[2] = 1;
    {
        net::Writer w; // the old on_hit
        w.u8(1); w.f32(25.f); w.u32((uint32_t)3); w.f32(0); w.f32(0); w.f32(1);
        golden("rivalry K_HIT", h, "01 0000c841 03000000 00000000 00000000 0000803f", &w);
        v::Hit z = h;
        z.dmg = 0;
        rejects<v::Hit>("rivalry K_HIT no damage", enc(z));
        z.dmg = 2e6f;
        rejects<v::Hit>("rivalry K_HIT damage over 1e6", enc(z));
        z.dmg = NAN;
        rejects<v::Hit>("rivalry K_HIT NaN damage", enc(z));
        z.dmg = 5;
        z.dir[1] = NAN;
        accepts<v::Hit>("rivalry K_HIT NaN direction (the receiver's to replace)", enc(z));
    }
    v::Money mo;
    mo.v = 7000;
    {
        net::Writer w;
        w.u32((uint32_t)7000);
        golden("rivalry K_MONEY", mo, "581b0000", &w);
        mo.v = -5;
        accepts<v::Money>("rivalry K_MONEY out of range (the receiver's check, BUG-1110)", enc(mo));
    }
    v::MergeFix mf;
    mf.d = -300;
    {
        net::Writer w;
        w.u32((uint32_t)-300);
        golden("rivalry K_MERGE_FIX", mf, "d4feffff", &w);
        mf.d = 100000000;
        rejects<v::MergeFix>("rivalry K_MERGE_FIX 1e8", enc(mf));
        mf.d = (int)0x80000000u;
        rejects<v::MergeFix>("rivalry K_MERGE_FIX -2^31 (C6)", enc(mf));
    }
    golden("rivalry K_ASK", v::Ask{}, "", nullptr);
    v::Set se;
    se.to = 1; se.have = 2; se.v = 0;
    {
        net::Writer w; // the old K_ASK answer
        w.u8(1); w.u8(2); w.u32((uint32_t)0);
        golden("rivalry K_SET", se, "01 02 00000000", &w);
    }
}

// spacecoop.cpp: K_DOWN 1 .. K_TERRA_REC 9
static void test_space_core()
{
    namespace c = wire::space_core;
    {
        net::Writer w; // the old down(): disabled for kDownTime (20 s)
        w.u8(1);
        w.u8((uint8_t)20);
        golden("core K_DOWN", c::Down{1, 20}, "01 14", &w);
        rejects<c::Down>("core K_DOWN cut", cut(w.data, 1));
    }
    {
        net::Writer w; // the old raid hook (a raid starts)
        uint32_t place = 0x03000042;
        w.u32(place);
        w.u8(3);
        golden("core K_RAID", c::Raid{place, 3}, "42000003 03", &w);
    }
    {
        c::Mission m;
        m.reward = 1.5f;
        wire::Key3 a, b;
        a.v[0] = 1; a.v[1] = 2; a.v[2] = 3;
        b.v[0] = 0x10; b.v[1] = 0x20; b.v[2] = 0x30;
        m.tools = {a, b};
        net::Writer w; // the old mission hook: f32 reward, u8 n, the keys
        w.f32(1.5f);
        w.u8((uint8_t)m.tools.size());
        for (auto& kk : m.tools)
            for (uint32_t v : kk.v)
                w.u32(v);
        golden("core K_MISSION", m, "0000c03f 02 01000000 02000000 03000000 10000000 20000000 30000000", &w);
        rejects<c::Mission>("core K_MISSION fewer bytes than its keys", cut(w.data, 1));
        rejects<c::Mission>("core K_MISSION no count", {0, 0, 0xc0, 0x3f});
        auto t = accepts<c::Mission>("core K_MISSION no tools", {0, 0, 0xc0, 0x3f, 0});
        CHECK(t.tools.empty() && t.mission_id == 0, "no tools, old peer omits mission_id");
        c::Mission mid = m;
        mid.mission_id = 0x398ACA5Eu;
        auto m2 = accepts<c::Mission>("core K_MISSION with mission_id (legacy 1.8)", enc(mid));
        CHECK(m2.mission_id == 0x398ACA5Eu && m2.tools.size() == 2 && m2.owner_pol == 0 && m2.source_planet == 0 &&
                  m2.mission_flags == 0,
              "optional trailing mission_id");
        c::Mission ext = mid;
        ext.owner_pol = 0x11223344u;
        ext.source_planet = 0x02000042u;
        ext.mission_flags = 0x00000088u;
        golden("core K_MISSION (1.9 ext)", ext,
               "0000c03f 02 01000000 02000000 03000000 10000000 20000000 30000000 5eca8a39 44332211 42000002 88000000",
               nullptr);
        c::Mission ext0 = m;
        ext0.owner_pol = 0x11223344u;
        auto m3 = accepts<c::Mission>("core K_MISSION ext with zero mission_id", enc(ext0));
        CHECK(m3.mission_id == 0 && m3.owner_pol == 0x11223344u && m3.source_planet == 0 && m3.mission_flags == 0,
              "optional trailing ext fields round-trip with mission_id=0");
    }
    {
        c::Terra t{0x01000009, {0.5f, -3.f, 10.f}};
        net::Writer w; // the old terra_tick
        w.u32(t.place);
        for (float v : t.v)
            w.f32(v);
        golden("core K_TERRA", t, "09000001 0000003f 000040c0 00002041", &w);
        golden("core K_TERRA_REC", c::TerraRec{0x01000009, {1.f, 2.f, 10.f}}, "09000001 0000803f 00000040 00002041", nullptr);
        auto nan = enc(t);
        memset(nan.data() + 4, 0xFF, 4); // not finite: read, the handler refuses it (apply_terra, as before)
        accepts<c::Terra>("core K_TERRA NaN read (the handler checks)", nan);
    }
    {
        c::Gift g;
        g.to = 2;
        g.key.v[0] = 0xAA; g.key.v[1] = 0xBB; g.key.v[2] = 0xCC;
        g.n = 7;
        net::Writer w; // the old give_spice
        w.u8(g.to);
        for (uint32_t v : g.key.v)
            w.u32(v);
        w.u32((uint32_t)g.n);
        golden("core K_GIFT", g, "02 aa000000 bb000000 cc000000 07000000", &w);
        golden("core K_GIFT_BACK", g, "02 aa000000 bb000000 cc000000 07000000", &w);
        c::Gift neg = g;
        neg.n = -1;
        accepts<c::Gift>("core K_GIFT count out of range read (the handler checks, space.gift_refund)", enc(neg));
    }
    {
        c::Sculpt sc;
        sc.place = 0x01000001;
        sc.effect = 0xDEADBEEF;
        for (size_t i = 0; i < sizeof sc.xf; i++)
            sc.xf[i] = (uint8_t)i;
        net::Writer w; // the old sculpt hook
        w.u32(sc.place);
        w.u32(sc.effect);
        w.raw(sc.xf, 0x38);
        std::string want = "01000001 efbeadde ";
        for (int i = 0; i < 0x38; i++) {
            char b[4];
            snprintf(b, sizeof b, "%02x", i);
            want += b;
        }
        golden("core K_SCULPT", sc, want.c_str(), &w);
        rejects<c::Sculpt>("core K_SCULPT cut", cut(w.data, 1));
    }
    {
        net::Writer w; // the old SetColors hook
        w.u32(0x01000001);
        w.u32((uint32_t)2);
        w.u32(0xFF112233);
        w.u32(0xFF445566);
        golden("core K_COLOUR", c::Colour{0x01000001, 2, 0xFF112233, 0xFF445566}, "01000001 02000000 332211ff 665544ff", &w);
    }
    {
        c::AdvMission am{0x11223344u, 0x55667788u, 0x01000010u, 0x02000020u, 0xAABBCCDDu};
        golden("core K_ADV_MISSION", am, "44332211 88776655 10000001 20000002 ddccbbaa", nullptr);
        rejects<c::AdvMission>("core K_ADV_MISSION cut", cut(enc(am), 1));
        rejects<c::AdvMission>("core K_ADV_MISSION zero mission_id",
                               enc(c::AdvMission{0u, am.owner_empire, am.owner_planet, am.target_planet, am.scenario_id}));
        rejects<c::AdvMission>("core K_ADV_MISSION zero target_planet",
                               enc(c::AdvMission{am.mission_id, am.owner_empire, am.owner_planet, 0u, am.scenario_id}));
        rejects<c::AdvMission>("core K_ADV_MISSION zero scenario_id",
                               enc(c::AdvMission{am.mission_id, am.owner_empire, am.owner_planet, am.target_planet, 0u}));
    }
    {
        c::MissionClaim cl{0x11223344u, 0x02000042u, 0x398ACA5Eu, 1u};
        golden("core K_MISSION_CLAIM", cl, "44332211 42000002 5eca8a39 01", nullptr);
        rejects<c::MissionClaim>("core K_MISSION_CLAIM cut", cut(enc(cl), 1));
        rejects<c::MissionClaim>("core K_MISSION_CLAIM zero owner_pol",
                                 enc(c::MissionClaim{0u, cl.source_planet, cl.mission_id, 1u}));
        rejects<c::MissionClaim>("core K_MISSION_CLAIM zero source_planet",
                                 enc(c::MissionClaim{cl.owner_pol, 0u, cl.mission_id, 1u}));
        auto bad_flag = enc(cl);
        bad_flag.back() = 2u;
        rejects<c::MissionClaim>("core K_MISSION_CLAIM bad claimed flag", bad_flag);
    }
}

// space_contracts.cpp: K_STATE 20, K_ACCEPT 21, K_RESULT 22
static void test_space_contracts()
{
    namespace c = wire::space_contracts;
    c::State st;
    st.id = 5; st.type = 1; st.state = 2; st.reason = 0; st.needed = 2;
    st.money = 10000; st.tool = 0x12345678; st.secs = 90;
    st.crew = {0, 1};
    st.targets = {{0x42, 1, 0x02000042}};
    st.wave = 1; st.waves = 3; st.left = 4; st.up = 4;
    {
        net::Writer w; // the old write_state (secs = the deadline from now)
        w.u32(st.id); w.u8(st.type); w.u8(st.state); w.u8(st.reason); w.u8(st.needed);
        w.u32(st.money); w.u32(st.tool); w.u32(st.secs);
        w.u8((uint8_t)st.crew.size());
        for (uint8_t id : st.crew)
            w.u8(id);
        w.u8((uint8_t)st.targets.size());
        for (auto& tg : st.targets) {
            w.u32(tg.star); w.u8(tg.done); w.u32(tg.planet);
        }
        w.u8(st.wave); w.u8(st.waves); w.u8(st.left); w.u8(st.up);
        golden("contracts K_STATE", st,
               "05000000 01 02 00 02 10270000 78563412 5a000000 02 00 01 01 42000000 01 42000002 01 03 04 04", &w);
        rejects<c::State>("contracts K_STATE cut", cut(w.data, 1));
    }
    c::State bad = st;
    bad.targets.clear();
    rejects<c::State>("contracts K_STATE armada without a target", enc(bad));
    bad = st;
    bad.type = 3;
    rejects<c::State>("contracts K_STATE unknown type", enc(bad));
    bad = st;
    bad.targets.assign(17, {1, 0, 1});
    rejects<c::State>("contracts K_STATE 17 targets", enc(bad));
    c::State none; // the host's "no contract"
    golden("contracts K_STATE none", none, "00000000 00 00 00 00 00000000 00000000 00000000 00 00 00 00 00 00", nullptr);
    {
        net::Writer w; // the old accept()
        w.u32(5);
        golden("contracts K_ACCEPT", c::Accept{5}, "05000000", &w);
    }
    {
        c::Result res{5, 1, 0, 10000, 0x12345678, 1, {0, 1}};
        net::Writer w; // the old finish()
        w.u32(res.id); w.u8(res.ok); w.u8(res.reason); w.u32(res.money); w.u32(res.tool); w.u8(res.type);
        w.u8((uint8_t)res.crew.size());
        for (uint8_t id : res.crew)
            w.u8(id);
        golden("contracts K_RESULT", res, "05000000 01 00 10270000 78563412 01 02 00 01", &w);
        rejects<c::Result>("contracts K_RESULT cut crew", cut(w.data, 1));
    }
}

// space_diplomacy.cpp: K_EVENT 30, K_STATE 31, K_SNAP 32, K_ASK 33, K_CONTACT 34
static void test_space_diplomacy()
{
    namespace d = wire::space_diplomacy;
    {
        d::Event e{0x0A0B0C0D, 1, 0x77, 0.5f, "Grox"};
        net::Writer w; // the old tick (K_EVENT)
        w.u32(e.npc); w.u8(e.first); w.u32(e.ev); w.f32(e.scale); w.str8(e.name);
        golden("diplomacy K_EVENT", e, "0d0c0b0a 01 77000000 0000003f 0447726f78", &w);
        rejects<d::Event>("diplomacy K_EVENT cut name", cut(w.data, 1));
    }
    {
        d::State st{0x0A0B0C0D, 0, 2, "Grox"};
        net::Writer w; // the old tick (K_STATE)
        w.u32(st.npc); w.u8(st.first); w.u8((uint8_t)st.what); w.str8(st.name);
        golden("diplomacy K_STATE", st, "0d0c0b0a 00 02 0447726f78", &w);
    }
    {
        d::Snap sn;
        sn.last = 1;
        sn.reply_to = 2;
        sn.recs = {{0x100, 0x31, {{7, 1.f}, {9, -3.f}}}, {0x200, 0, {}}};
        net::Writer b; // the old send_snapshot flush
        b.u8(sn.last); b.u8(sn.reply_to); b.u16((uint16_t)sn.recs.size());
        for (auto& r : sn.recs) {
            b.u32(r.npc); b.u32(r.flags);
            size_t k = std::min<size_t>(r.ev.size(), 100);
            b.u8((uint8_t)k);
            for (size_t i = 0; i < k; i++) {
                b.u32(r.ev[i].first);
                b.f32(r.ev[i].second);
            }
        }
        golden("diplomacy K_SNAP", sn,
               "01 02 0200 00010000 31000000 02 07000000 0000803f 09000000 000040c0 00020000 00000000 00", &b);
        rejects<d::Snap>("diplomacy K_SNAP cut chunk", cut(b.data, 1));
        d::Snap big;
        big.recs = {{1, 0, std::vector<std::pair<uint32_t, float>>(150, {1, 1.f})}};
        CHECK(enc(big).size() == 4 + 9 + 100 * 8, "K_SNAP is cut at 100 events per empire as before");
    }
    golden("diplomacy K_ASK", d::Ask{}, "", nullptr);
    {
        d::Contact ct{0x0A0B0C0D, 2, "Grox"};
        net::Writer w; // the old tick (K_CONTACT): u32 npc, u8 2 contacted / 1 met, name
        w.u32(ct.npc); w.u8(2); w.str8(ct.name);
        golden("diplomacy K_CONTACT", ct, "0d0c0b0a 02 0447726f78", &w);
    }
    {
        d::Tribute tr{0x0A0B0C0Du, d::Tribute::kPaid, "Grox"};
        golden("diplomacy K_TRIBUTE", tr, "0d0c0b0a 02 0447726f78", nullptr);
        rejects<d::Tribute>("diplomacy K_TRIBUTE cut", cut(enc(tr), 1));
        rejects<d::Tribute>("diplomacy K_TRIBUTE action 0", {0x0d, 0x0c, 0x0b, 0x0a, 0x00, 0x00});
        rejects<d::Tribute>("diplomacy K_TRIBUTE action 4", {0x0d, 0x0c, 0x0b, 0x0a, 0x04, 0x00});
        net::Writer big;
        big.u32(0x0A0B0C0Du);
        big.u8(d::Tribute::kStart);
        big.str8(std::string(d::Tribute::kMaxName + 1, 'a'));
        rejects<d::Tribute>("diplomacy K_TRIBUTE oversized name", big.data);
    }
}

// space_finale.cpp: K_STATE 40, K_WAIT 41, K_REACHED 42
static void test_space_finale()
{
    namespace f = wire::space_finale;
    f::State st{2, 5, 0x123, 0x456, 10.f};
    net::Writer w; // the old send_state
    w.u8(st.zone); w.u8(st.flags); w.u32(st.star); w.u32(st.prev); w.f32(st.dist);
    golden("finale K_STATE", st, "02 05 23010000 56040000 00002041", &w);
    rejects<f::State>("finale K_STATE cut", cut(w.data, 1));
    golden("finale K_WAIT", f::Wait{}, "", nullptr);
    golden("finale K_REACHED", f::Reached{}, "", nullptr);
}

// space_allies.cpp: K_RAIDS 60, K_DEFENDED 61, K_PLACE_COLONY 62
static void test_space_allies()
{
    namespace a = wire::space_allies;
    a::Raids rd;
    rd.raids = {{0x01000005, 3}, {0x02000006, 30}};
    {
        net::Writer w; // the old raids_tick
        w.u8((uint8_t)std::min<size_t>(rd.raids.size(), 50));
        for (size_t i = 0; i < rd.raids.size() && i < 50; i++) {
            w.u32(rd.raids[i].first);
            w.u8(rd.raids[i].second);
        }
        golden("allies K_RAIDS", rd, "02 05000001 03 06000002 1e", &w);
        rejects<a::Raids>("allies K_RAIDS cut list", cut(w.data, 1));
    }
    a::Raids many;
    many.raids.assign(60, {1, 1});
    CHECK(enc(many).size() == 1 + 50 * 5, "K_RAIDS is cut at 50 raids as before");
    {
        net::Writer w; // the old watch_raids win
        w.u8(1);
        w.u32(0x01000005);
        golden("allies K_DEFENDED", a::Defended{1, 0x01000005}, "01 05000001", &w);
        // BUG-1977: suffixes preserve all legacy offsets.
        rd.announcements = {0x1234, 0x4321};
        golden("allies numbered K_RAIDS", rd, "02 05000001 03 06000002 1e 34120000 21430000", nullptr);
        rejects<a::Raids>("allies K_RAIDS cut suffix", cut(enc(rd), 1));
        a::Defended reply{1, 0x01000005, 0x1234};
        golden("allies numbered K_DEFENDED", reply, "01 05000001 34120000", nullptr);
        rejects<a::Defended>("allies K_DEFENDED cut suffix", cut(enc(reply), 1));
        CHECK(reply.answers(0x1234) && !reply.answers(0x4321), "a delayed reply belongs to the first raid only");
        CHECK(accepts<a::Defended>("allies legacy K_DEFENDED", w.data).answers(0x4321),
              "an old peer can still report a matching planet");
    }
    {
        a::PlaceColony pc{0x02000010u, {100.0f, -200.0f, 300.0f}};
        auto bytes = enc(pc);
        a::PlaceColony got{};
        net::Reader r(bytes.data(), bytes.size());
        CHECK(got.read(r) && got.planet == pc.planet && got.pos[0] == 100.0f && got.pos[1] == -200.0f &&
                  got.pos[2] == 300.0f,
              "allies K_PLACE_COLONY round-trip");
        rejects<a::PlaceColony>("allies K_PLACE_COLONY cut", cut(bytes, 1));
    }
}

// space_planets.cpp: K_SPICE 80, K_SPICE_TAKEN 81
static void test_space_planets()
{
    namespace p = wire::space_planets;
    p::Spice sp;
    sp.pol = 0x77;
    sp.colonies = {{0x01000005, {1.f, 2.f}}, {0x02000006, {}}};
    {
        net::Writer w; // the old host_tick part
        w.u32(sp.pol);
        w.u8((uint8_t)sp.colonies.size());
        for (auto& [id, v] : sp.colonies) {
            w.u32(id);
            w.u8((uint8_t)v.size());
            for (float x : v)
                w.f32(x);
        }
        golden("planets K_SPICE", sp, "77000000 02 05000001 02 0000803f 00000040 06000002 00", &w);
        rejects<p::Spice>("planets K_SPICE cut", cut(w.data, 1));
    }
    // as the old parse: a colony with more than 16 values is not skipped: the next one starts after its 16th
    net::Writer w17;
    w17.u32(0x77); w17.u8(2); w17.u32(0x01000005); w17.u8(17);
    for (int i = 0; i < 16; i++)
        w17.f32(1.f);
    w17.u32(0x0000803f); // read as the 17th value by a correct parser, as the next planet id here
    w17.u8(0);
    auto s17 = accepts<p::Spice>("planets K_SPICE 17 values (old misparse kept)", w17.data);
    CHECK(s17.colonies.size() == 2 && s17.colonies[0].second.size() == 16 && s17.colonies[1].first == 0x0000803f,
          "the old parse of an over-long colony");
    {
        p::SpiceTaken t{0x77, 0x01000005, {0.5f}};
        net::Writer w; // the old guest_check
        w.u32(t.pol); w.u32(t.id); w.u8((uint8_t)t.left.size());
        for (float x : t.left)
            w.f32(x);
        golden("planets K_SPICE_TAKEN", t, "77000000 05000001 01 0000003f", &w);
        rejects<p::SpiceTaken>("planets K_SPICE_TAKEN cut", cut(w.data, 1));
    }
    {
        p::StarGen sg{0x008AC027u, 1u, {0x38u, 0x02u, 0x3Fu}};
        golden("planets K_STAR_GEN", sg, "27c08a00 01 38000000 02000000 3f000000", nullptr);
        rejects<p::StarGen>("planets K_STAR_GEN cut", cut(enc(sg), 1));
    }
    {
        p::StarSpecies ss{0x008AC027u, {{0x0654E276u, 0x2B978C46u, 0x40626200u}}};
        golden("planets K_STAR_SPECIES", ss, "27c08a00 76e25406 468c972b 00626240", nullptr);
        rejects<p::StarSpecies>("planets K_STAR_SPECIES cut", cut(enc(ss), 1));
        rejects<p::StarSpecies>("planets K_STAR_SPECIES zero star", enc(p::StarSpecies{0u, ss.key}));
        rejects<p::StarSpecies>("planets K_STAR_SPECIES zero key", enc(p::StarSpecies{0x008AC027u, {{0u, 0u, 0u}}}));
    }
    {
        p::SolarOrbits so{0x008AC027u, {{0x018AC027u, 1.f, -2.f, 0.5f}, {0x028AC027u, 0.f, 3.f, -0.5f}}};
        golden("planets K_SOLAR_ORBITS", so,
               "27c08a00 02 27c08a01 0000803f 000000c0 0000003f 27c08a02 00000000 00004040 000000bf", nullptr);
        rejects<p::SolarOrbits>("planets K_SOLAR_ORBITS cut", cut(enc(so), 1));
        rejects<p::SolarOrbits>("planets K_SOLAR_ORBITS zero star", enc(p::SolarOrbits{0u, so.planets}));
        p::SolarOrbits zero_pl = so;
        zero_pl.planets[0].planet = 0u;
        rejects<p::SolarOrbits>("planets K_SOLAR_ORBITS zero planet", enc(zero_pl));
        p::SolarOrbits nan_pos = so;
        nan_pos.planets[0].y = NAN;
        rejects<p::SolarOrbits>("planets K_SOLAR_ORBITS NaN pos", enc(nan_pos));
        p::SolarOrbits inf_pos = so;
        inf_pos.planets[1].z = INFINITY;
        rejects<p::SolarOrbits>("planets K_SOLAR_ORBITS Inf pos", enc(inf_pos));
        net::Writer over;
        over.u32(0x008AC027u);
        over.u8((uint8_t)(p::kMaxSolarPlanets + 1));
        for (size_t i = 0; i <= p::kMaxSolarPlanets; i++) {
            over.u32((uint32_t)(0x01000001u + i));
            over.f32(1.f);
            over.f32(2.f);
            over.f32(3.f);
        }
        rejects<p::SolarOrbits>("planets K_SOLAR_ORBITS > 32 planets", over.data);
    }
}

// space_eco.cpp: K_ECO 90 (new in 0.7.15, BUG-1148: no older writer)
static void test_space_eco()
{
    namespace e = wire::space_eco;
    e::Eco x;
    x.planet = 0x02460035;
    x.plants = {{{{0x8C9D0727, 0x438F6347, 0x40666200}}, {1.f, 2.f, -3.f}}};
    x.animals = {{{{0x0654E276, 0x2B978C46, 0x40626200}}, {0.f, 0.f, 0.f}},
                 {{{0x067C9377, 0x2B978C46, 0x40626200}}, {0.5f, 0.f, 0.f}}};
    golden("eco K_ECO", x,
           "35004602 01 27079d8c 47638f43 00626640 0000803f 00000040 000040c0 "
           "02 76e25406 468c972b 00626240 00000000 00000000 00000000 77937c06 468c972b 00626240 0000003f 00000000 00000000",
           nullptr);
    net::Writer w;
    x.write(w);
    rejects<e::Eco>("eco K_ECO cut", cut(w.data, 1));
    // a list over the game's limit, a non-finite position: no peer's
    net::Writer big;
    big.u32(1); big.u8((uint8_t)e::kMaxSpecies + 1);
    for (size_t i = 0; i < (e::kMaxSpecies + 1) * 6; i++) big.u32(0);
    big.u8(0);
    rejects<e::Eco>("eco K_ECO too many", big.data);
    e::Eco nan = x;
    nan.plants[0].pos[1] = NAN;
    rejects<e::Eco>("eco K_ECO NaN position", enc(nan));
    e::Eco empty;
    empty.planet = 0x00460035;
    golden("eco K_ECO empty", empty, "35004600 00 00", nullptr);
}

// shared.cpp: MSG_RES 25, MSG_RES_ADD 26 (the body after the type)
// C7 (BUG-1160): the Tribe member kinds, the same bytes under MSG_TRIBE_ANIM as under MSG_NPC_ANIM before (the old
// writers of tribe.cpp copied as `legacy`)
static void test_tribe_anim()
{
    namespace t = wire::tribe_anim;
    {
        net::Writer w; // gameover_host_tick's send(kind, v)
        w.u8(20);
        w.u8(3);
        golden("tribe K_GAMEOVER", t::Wait{t::K_GAMEOVER, 3}, "14 03", &w);
        net::Writer w2;
        w2.u8(21);
        w2.u8(1);
        golden("tribe K_HOST_PAUSE", t::Wait{t::K_HOST_PAUSE, 1}, "15 01", &w2);
        rejects<t::Wait>("tribe wait of another kind", {0x09, 0x01});
        rejects<t::Wait>("tribe wait cut", {0x14});
    }
    {
        std::vector<std::pair<uint16_t, float>> v = {{5, 3.0f}, {0x1234, 0.f}};
        net::Writer w; // send_member_air
        w.u8(9);
        w.u8((uint8_t)v.size());
        for (size_t i = 0; i < v.size(); i++) {
            w.u16(v[i].first);
            w.f32(v[i].second);
        }
        t::Air a;
        a.v = v;
        golden("tribe K_AIR", a, "09 02 0500 00004040 3412 00000000", &w);
        rejects<t::Air>("tribe air cut", {0x09, 0x02, 0x05, 0x00, 0x00, 0x00, 0x40, 0x40, 0x34});
    }
    {
        net::Writer w; // send_member_holds, a start with its item (BUG-0971)
        w.u8(12);
        w.u8(1);
        w.u16(7);
        w.u32(0x04C6CB02u);
        w.u8(3);
        t::Hold h;
        h.with_item = true;
        h.v.push_back({7, 0x04C6CB02u, 3});
        golden("tribe K_HOLD_ITEM", h, "0c 01 0700 02cbc604 03", &w);
        net::Writer w2; // ... and an end (reliable, no item)
        w2.u8(11);
        w2.u8(1);
        w2.u16(7);
        w2.u32(0);
        t::Hold e;
        e.v.push_back({7, 0, 0});
        golden("tribe K_HOLD end", e, "0b 01 0700 00000000", &w2);
        rejects<t::Hold>("tribe hold of another kind", {0x02, 0x00});
    }
}

static void test_shared_res()
{
    namespace s = wire::shared_res;
    s::Res r;
    r.id = 1;
    r.v = 100.0;
    r.has_acks = true;
    r.acks = {{1, 7}, {2, 9}};
    r.has_causes = true;
    r.causes = {{0, 3.0}, {2, -25.0}};
    {
        net::Writer w; // the old shared tick (host, floor fix and cause fix on)
        w.u8(r.id);
        w.f64(r.v);
        w.u8((uint8_t)r.acks.size());
        for (auto& [id, seq] : r.acks) {
            w.u8(id);
            w.u32(seq);
        }
        w.u8((uint8_t)std::min<size_t>(r.causes.size(), 16));
        size_t i = 0;
        for (auto& [id, c] : r.causes) {
            if (i++ >= 16)
                break;
            w.u8(id);
            w.f64(c);
        }
        golden("shared MSG_RES", r,
               "01 0000000000005940 02 01 07000000 02 09000000 02 00 0000000000000840 02 00000000000039c0", &w);
        // a cut ack list: refused, the head was fine (the handler rejects it after its ledger steps, as before)
        net::Writer acks;
        acks.u8(1); acks.f64(100.0); acks.u8(2); acks.u8(1); acks.u32(7); acks.u8(2);
        net::Reader rr(acks.data.data(), acks.data.size());
        s::Res x;
        CHECK(!x.read(rr) && x.head_ok && x.acks.size() == 1, "a cut ack list");
        // a cut cause list: the causes before the cut, the total taken (as before)
        auto c = accepts<s::Res>("shared MSG_RES cut cause list", cut(w.data, 1));
        CHECK(c.has_causes && c.causes.size() == 1 && c.v == 100.0, "the first cause of a cut list");
    }
    s::Res old; // an older host: no acks, no causes
    old.id = 2;
    old.v = 3.0;
    {
        net::Writer w;
        w.u8(2);
        w.f64(3.0);
        golden("shared MSG_RES (older host)", old, "02 0000000000000840", &w);
    }
    s::Res nocause = r; // floor fix on, no causes yet (the first total)
    nocause.has_causes = false;
    golden("shared MSG_RES (no causes)", nocause, "01 0000000000005940 02 01 07000000 02 09000000", nullptr);
    s::Res inf = old;
    inf.v = INFINITY;
    rejects<s::Res>("shared MSG_RES not finite", enc(inf));
    s::ResAdd a{1, -25.0, true, 42};
    {
        net::Writer w; // the old guest tick (floor fix on)
        w.u8(a.id);
        w.f64(a.v);
        w.u32(a.seq);
        golden("shared MSG_RES_ADD", a, "01 00000000000039c0 2a000000", &w);
        auto shortseq = accepts<s::ResAdd>("shared MSG_RES_ADD 3 bytes of a sequence: none", cut(w.data, 1));
        CHECK(!shortseq.has_seq, "no sequence number in 3 bytes");
    }
    golden("shared MSG_RES_ADD (older guest)", s::ResAdd{1, -25.0, false, 0}, "01 00000000000039c0", nullptr);
    s::ResAdd nan{1, NAN, false, 0};
    rejects<s::ResAdd>("shared MSG_RES_ADD not finite", enc(nan));
}

// fields_wire.h (MSG_FIELDS): one packet of encode() is what decode() reads
static void test_fields_wire()
{
    fields_wire::Batch b;
    b.kind = 3;
    b.fids = {1, 4};
    b.ids = {0x10, 0x20};
    b.vals = {1.f, 2.f, -3.f, 10.f};
    auto out = fields_wire::encode(b);
    std::string want = "03 02 0104 0200 1000 0000803f 00000040 2000 000040c0 00002041";
    want.erase(std::remove(want.begin(), want.end(), ' '), want.end());
    CHECK(out.size() == 1 && hex(out[0].data) == want,
          "MSG_FIELDS bytes %s", out.empty() ? "" : hex(out[0].data).c_str());
    net::Reader r(out[0].data.data(), out[0].size());
    fields_wire::Batch y;
    CHECK(fields_wire::decode(r, y) && y.ids == b.ids && y.vals == b.vals && y.fids == b.fids, "MSG_FIELDS read back");
    g_golden++;
}

// squadron.cpp: MSG_UFO_LEAD (id 78, space 1.3 of 0.7.17, BUG-1288; ported from the agy branch's id 74): K_STATE 0,
// K_HIT 1, K_DAMAGE 2, K_LEADS 3
static void test_space_ufo()
{
    namespace u = wire::space_ufo;
    {
        u::LeadState st;
        st.leader = 1;
        st.mode = 0x01654C05u;
        st.world = 0x80000042u;
        st.body = {0x07, 0x00, 0x00, 0x01, 0x00};
        golden("ufo K_STATE", st, "00 01 054c6501 42000080 0500 0700000100", nullptr);
        auto b = enc(st);
        uint8_t k = 0xFF;
        net::Reader rp(b.data(), b.size());
        CHECK(u::peek_kind(rp, k) && k == u::K_STATE && rp.left() == b.size(), "ufo peek_kind K_STATE");
        rejects<u::LeadState>("ufo K_STATE empty", {});
        rejects<u::LeadState>("ufo K_STATE cut body", cut(b, 1));
        rejects<u::LeadState>("ufo K_STATE cut header", cut(b, 6));
        auto bad = b;
        bad[0] = u::K_HIT;
        rejects<u::LeadState>("ufo K_STATE wrong kind", bad);
        u::LeadState z = st;
        z.leader = 0;
        rejects<u::LeadState>("ufo K_STATE host leader", enc(z));
        z = st;
        z.world = 0;
        rejects<u::LeadState>("ufo K_STATE world 0", enc(z));
        z = st;
        z.body.clear();
        rejects<u::LeadState>("ufo K_STATE empty body", enc(z));
        net::Writer big;
        big.u8(u::K_STATE); big.u8(1); big.u32(st.mode); big.u32(st.world);
        big.u16((uint16_t)(u::kMaxStateBody + 1));
        for (size_t i = 0; i <= u::kMaxStateBody; i++)
            big.u8(0);
        rejects<u::LeadState>("ufo K_STATE oversize body", big.data);
    }
    {
        u::LeadHit h;
        h.leader = 1;
        h.mode = 0x01654C05u;
        h.world = 0x80000042u;
        h.shooter = 2;
        h.ship_id = 5;
        h.dmg = 25.f;
        h.type = 3;
        h.dir[0] = 0.f; h.dir[1] = 0.f; h.dir[2] = 1.f;
        golden("ufo K_HIT", h, "01 01 054c6501 42000080 02 0500 0000c841 03000000 00000000 00000000 0000803f", nullptr);
        auto b = enc(h);
        rejects<u::LeadHit>("ufo K_HIT cut", cut(b, 1));
        auto bad = b;
        bad[0] = u::K_DAMAGE;
        rejects<u::LeadHit>("ufo K_HIT wrong kind", bad);
        u::LeadHit z = h;
        z.leader = 0;
        rejects<u::LeadHit>("ufo K_HIT host leader", enc(z));
        z = h;
        z.world = 0;
        rejects<u::LeadHit>("ufo K_HIT world 0", enc(z));
        z = h;
        z.shooter = 0;
        rejects<u::LeadHit>("ufo K_HIT host shooter", enc(z));
        z = h;
        z.shooter = z.leader;
        rejects<u::LeadHit>("ufo K_HIT self shooter", enc(z));
        z = h;
        z.dmg = -1.f;
        rejects<u::LeadHit>("ufo K_HIT negative damage", enc(z));
        z = h;
        z.dmg = u::kMaxDamage + 1.f;
        rejects<u::LeadHit>("ufo K_HIT huge damage", enc(z));
        z = h;
        z.dmg = NAN;
        rejects<u::LeadHit>("ufo K_HIT NaN damage", enc(z));
        z = h;
        z.dir[2] = INFINITY;
        rejects<u::LeadHit>("ufo K_HIT Inf dir", enc(z));
    }
    {
        u::LeadDamage d;
        d.leader = 1;
        d.mode = 0x01654C05u;
        d.world = 0x41000009u;
        d.victim = 3;
        d.dmg = 25.f;
        d.type = 0;
        d.dir[0] = 0.f; d.dir[1] = 0.f; d.dir[2] = 1.f;
        d.attacker = 7;
        golden("ufo K_DAMAGE", d, "02 01 054c6501 09000041 03 0000c841 00000000 00000000 00000000 0000803f 0700", nullptr);
        auto b = enc(d);
        rejects<u::LeadDamage>("ufo K_DAMAGE cut", cut(b, 1));
        u::LeadDamage z = d;
        z.leader = 0;
        rejects<u::LeadDamage>("ufo K_DAMAGE host leader", enc(z));
        z = d;
        z.world = 0;
        rejects<u::LeadDamage>("ufo K_DAMAGE world 0", enc(z));
        z = d;
        z.victim = 0;
        rejects<u::LeadDamage>("ufo K_DAMAGE host victim", enc(z));
        z = d;
        z.victim = z.leader;
        rejects<u::LeadDamage>("ufo K_DAMAGE self victim", enc(z));
        z = d;
        z.dmg = -0.5f;
        rejects<u::LeadDamage>("ufo K_DAMAGE negative damage", enc(z));
        z = d;
        z.dmg = NAN;
        rejects<u::LeadDamage>("ufo K_DAMAGE NaN damage", enc(z));
        z = d;
        z.dir[0] = NAN;
        rejects<u::LeadDamage>("ufo K_DAMAGE NaN dir", enc(z));
    }
    {
        u::Leads l;
        l.rows = {{0x01654C05u, 0x80000042u, 2}, {0x01654C05u, 0x41000009u, 3}};
        golden("ufo K_LEADS", l, "03 02 054c6501 42000080 02 054c6501 09000041 03", nullptr);
        auto b = enc(l);
        u::Leads back;
        net::Reader rb(b.data(), b.size());
        CHECK(back.read(rb) && back.rows.size() == 2 && back.rows[1].leader == 3 && back.rows[1].world == 0x41000009u,
              "ufo K_LEADS round trip");
        golden("ufo K_LEADS empty", u::Leads{}, "03 00", nullptr);
        rejects<u::Leads>("ufo K_LEADS cut", cut(b, 1));
        auto bad = b;
        bad[0] = u::K_STATE;
        rejects<u::Leads>("ufo K_LEADS wrong kind", bad);
        u::Leads z = l;
        z.rows[0].leader = 0;
        rejects<u::Leads>("ufo K_LEADS host leader", enc(z));
        z = l;
        z.rows[1].leader = 0xFF;
        rejects<u::Leads>("ufo K_LEADS no leader", enc(z));
        z = l;
        z.rows[0].world = 0;
        rejects<u::Leads>("ufo K_LEADS world 0", enc(z));
        net::Writer many;
        many.u8(u::K_LEADS);
        many.u8((uint8_t)(u::kMaxLeads + 1));
        for (int i = 0; i <= u::kMaxLeads; i++) {
            many.u32(0x01654C05u); many.u32(0x80000001u + i); many.u8(1);
        }
        rejects<u::Leads>("ufo K_LEADS too many rows", many.data);
    }
    // the families: a 0.7.16.1 peer (space 1.2, or no CAP_FAMILIES) is never sent MSG_UFO_LEAD
    std::vector<net::FamilyRev> old_fam = {{1, 1, 2}, {u::kFamily, 1, 2}};
    std::vector<net::FamilyRev> new_fam = {{1, 1, 2}, {u::kFamily, 1, u::kMinor}};
    std::vector<net::FamilyRev> future_minor = {{u::kFamily, 1, (uint16_t)(u::kMinor + 1)}};
    std::vector<net::FamilyRev> wrong_rev = {{u::kFamily, 2, u::kMinor}};
    CHECK(!u::supports(false, new_fam), "ufo supports requires CAP_FAMILIES");
    CHECK(!u::supports(true, old_fam), "ufo supports rejects space 1.2");
    CHECK(u::supports(true, new_fam), "ufo supports accepts space 1.3");
    CHECK(u::supports(true, future_minor), "ufo supports accepts space 1.4+");
    CHECK(!u::supports(true, wrong_rev), "ufo supports rejects space 2.x");
    uint8_t k = 0;
    net::Reader empty(nullptr, 0);
    CHECK(!u::peek_kind(empty, k), "ufo peek_kind rejects empty reader");
}

static void test_creature_social()
{
    namespace cs = wire::creature_social;
    // K_ENGAGE: legacy (no pack_limit) + modern (pack_limit + seq)
    {
        cs::Engage e;
        e.id = 0x1234;
        net::Writer l1;
        l1.u8(cs::K_ENGAGE); l1.u16(0x1234);
        golden("social K_ENGAGE legacy", e, "04 3412", &l1);
        e.has_pack_limit = true;
        e.pack_limit = 3;
        e.has_seq = true;
        e.seq = 7;
        net::Writer l2;
        l2.u8(cs::K_ENGAGE); l2.u16(0x1234); l2.u8(3); l2.u16(7);
        golden("social K_ENGAGE seq", e, "04 3412 03 0700", &l2);
        rejects<cs::Engage>("social K_ENGAGE cut", cut(enc(e), 4));
        auto bad = enc(e);
        bad[0] = cs::K_CANCEL;
        rejects<cs::Engage>("social K_ENGAGE wrong kind", bad);
    }
    // K_CANCEL: legacy + seq
    {
        cs::Cancel c{42, 0};
        net::Writer l1;
        l1.u8(cs::K_CANCEL); l1.u16(42);
        golden("social K_CANCEL legacy", c, "0b 2a00", &l1);
        c.seq = 9;
        net::Writer l2;
        l2.u8(cs::K_CANCEL); l2.u16(42); l2.u16(9);
        golden("social K_CANCEL seq", c, "0b 2a00 0900", &l2);
        rejects<cs::Cancel>("social K_CANCEL empty", {});
    }
    // K_ACT: legacy, details, details+seq, NaN pts rejection
    {
        cs::Act a{11, 0x00000002u, false, 0xFFFFFFFFu, 0.f, 0};
        net::Writer l1;
        l1.u8(cs::K_ACT); l1.u16(11); l1.u32(2);
        golden("social K_ACT legacy", a, "00 0b00 02000000", &l1);
        a.has_details = true;
        a.key = 3;
        a.pts = 2.f;
        a.seq = 5;
        net::Writer l2;
        l2.u8(cs::K_ACT); l2.u16(11); l2.u32(2); l2.u32(3); l2.f32(2.f); l2.u16(5);
        golden("social K_ACT seq", a, "00 0b00 02000000 03000000 00000040 0500", &l2);
        cs::Act bad = a;
        bad.pts = NAN;
        rejects<cs::Act>("social K_ACT NaN pts", enc(bad));
    }
    // K_PROMPT: with seq + out-of-range index rejection
    {
        cs::Prompt p{7, 1, 3, 0x11u, 0x22u, 0x33u, 12};
        net::Writer l1;
        l1.u8(cs::K_PROMPT); l1.u16(7); l1.u8(1); l1.u8(3); l1.u32(0x11u); l1.u32(0x22u); l1.u32(0x33u); l1.u16(12);
        golden("social K_PROMPT seq", p, "05 0700 01 03 11000000 22000000 33000000 0c00", &l1);
        cs::Prompt bad = p;
        bad.index = 3;
        rejects<cs::Prompt>("social K_PROMPT index >= count", enc(bad));
        bad = p;
        bad.count = 0;
        rejects<cs::Prompt>("social K_PROMPT count 0", enc(bad));
    }
    // K_PROGRESS: with seq + needed == 0 rejection
    {
        cs::Progress pr{9, 2, 4, 6};
        net::Writer l1;
        l1.u8(cs::K_PROGRESS); l1.u16(9); l1.u8(2); l1.u8(4); l1.u16(6);
        golden("social K_PROGRESS seq", pr, "01 0900 02 04 0600", &l1);
        cs::Progress bad = pr;
        bad.needed = 0;
        rejects<cs::Progress>("social K_PROGRESS needed 0", enc(bad));
    }
    // K_RESULT: with seq + bad DNA rejection
    {
        cs::Result res{15, 2, true, 0x05A5B7A1u, 25.f, 8};
        net::Writer l1;
        l1.u8(cs::K_RESULT); l1.u16(15); l1.u8(2); l1.u8(1); l1.u32(0x05A5B7A1u); l1.f32(25.f); l1.u16(8);
        golden("social K_RESULT seq", res, "02 0f00 02 01 a1b7a505 0000c841 0800", &l1);
        cs::Result bad = res;
        bad.dna = NAN;
        rejects<cs::Result>("social K_RESULT NaN dna", enc(bad));
        bad.dna = -1.f;
        rejects<cs::Result>("social K_RESULT negative dna", enc(bad));
        bad.dna = 10000.f;
        rejects<cs::Result>("social K_RESULT oversize dna", enc(bad));
    }
}

static void test_tribe_cmd()
{
    namespace tc = wire::tribe_cmd;
    // Standard CMD_ACTION
    {
        tc::Command cmd;
        cmd.kind = 0;
        cmd.ids = {1, 2};
        cmd.action = 26;
        cmd.target = {2, 0, 0x018EB4B7u, {1.f, 2.f, 3.f}};
        cmd.pos = {4.f, 5.f, 6.f};
        net::Writer l1;
        l1.u8(0); l1.u8(2); l1.u16(1); l1.u16(2); l1.u32(26);
        l1.u8(2); l1.u16(0); l1.u32(0x018EB4B7u); l1.f32(1.f); l1.f32(2.f); l1.f32(3.f);
        l1.f32(4.f); l1.f32(5.f); l1.f32(6.f);
        golden("tribe_cmd action", cmd,
               "00 02 0100 0200 1a000000 02 0000 b7b48e01 0000803f 00000040 00004040 00008040 0000a040 0000c040", &l1);
        rejects<tc::Command>("tribe_cmd cut", cut(enc(cmd), 1));
        tc::Command bad = cmd;
        bad.pos.x = NAN;
        rejects<tc::Command>("tribe_cmd NaN pos", enc(bad));
        bad = cmd;
        bad.target.pos.y = INFINITY;
        rejects<tc::Command>("tribe_cmd Inf target pos", enc(bad));
        // Over kMaxIds (64) rejected
        net::Writer many;
        many.u8(0);
        many.u8((uint8_t)(tc::kMaxIds + 1));
        for (size_t i = 0; i <= tc::kMaxIds; i++)
            many.u16((uint16_t)i);
        many.u32(0);
        tc::Target{}.write(many);
        many.f32(0); many.f32(0); many.f32(0);
        rejects<tc::Command>("tribe_cmd n > 64", many.data);
    }
    // kCmdMoveTool (kind 8) with quaternion + optional trailing is_final
    {
        tc::Command mv;
        mv.kind = tc::kKindMoveTool;
        mv.action = 3;
        mv.target = {2, 0, 0x018C8F0Cu, {1.f, 0.f, 0.f}};
        mv.pos = {2.f, 0.f, 0.f};
        mv.has_move_ext = true;
        mv.rot = {0.f, 0.f, 0.f, 1.f};
        mv.has_final = true;
        mv.is_final = true;
        net::Writer l1;
        l1.u8(8); l1.u8(0); l1.u32(3);
        l1.u8(2); l1.u16(0); l1.u32(0x018C8F0Cu); l1.f32(1.f); l1.f32(0.f); l1.f32(0.f);
        l1.f32(2.f); l1.f32(0.f); l1.f32(0.f);
        l1.f32(0.f); l1.f32(0.f); l1.f32(0.f); l1.f32(1.f); l1.u8(1);
        golden("tribe_cmd move_tool final", mv,
               "08 00 03000000 02 0000 0c8f8c01 0000803f 00000000 00000000 00000040 00000000 00000000 "
               "00000000 00000000 00000000 0000803f 01", &l1);
        tc::Command bad = mv;
        bad.rot.w = NAN;
        rejects<tc::Command>("tribe_cmd move_tool NaN rot", enc(bad));
        rejects<tc::Command>("tribe_cmd move_tool cut rot", cut(enc(mv), 5));
    }
}

// Cell family (BUG-2228): MSG_CELL_STATE (33), CELL_HIT (34), CELL_EAT (35), CELL_FOOD (36),
// CELL_KO (44), CELL_BITTEN (49), CELL_MATE (72).
static void test_cell()
{
    namespace c = wire::cell;
    // MSG_CELL_STATE (33): StateCell + StateChunk (legacy without scale and BUG-0511 with scale)
    {
        c::StateCell cell;
        cell.idx = 7;
        cell.inst = 0x11223344u;
        cell.model_key = {{0x01020304u, 0x05060708u, 0x090A0B0Cu}};
        cell.level = -1; // encodes as 0xFF
        cell.size = 1.5f;
        cell.pos = {1.0f, -2.5f, 3.75f};
        cell.vel[0] = 0.5f; cell.vel[1] = -0.5f;
        cell.rot = {0.f, 0.f, 0.f, 1.f};
        cell.hp = 80;
        cell.flags = 0x15;

        net::Writer lc; // legacy 0.8.15 cellsync_host.cpp cell record
        lc.u32(7); lc.u32(0x11223344u);
        lc.u32(0x01020304u); lc.u32(0x05060708u); lc.u32(0x090A0B0Cu);
        lc.u8(0xFFu);
        lc.f32(1.5f);
        lc.f32(1.0f); lc.f32(-2.5f); lc.f32(3.75f);
        lc.f32(0.5f); lc.f32(-0.5f);
        lc.f32(0.f); lc.f32(0.f); lc.f32(0.f); lc.f32(1.f);
        lc.u8(80); lc.u8(0x15);
        CHECK(lc.data.size() == c::kStateCellBytes, "StateCell must be 63 bytes");
        golden("cell StateCell", cell,
               "07000000 44332211 04030201 08070605 0c0b0a09 ff 0000c03f "
               "0000803f 000020c0 00007040 0000003f 000000bf "
               "00000000 00000000 00000000 0000803f 50 15",
               &lc);

        c::StateChunk chunk;
        chunk.cycle = 0x0123u;
        chunk.chunk = 0;
        chunk.chunks = 2;
        chunk.cells = {cell};
        chunk.has_scale = true;
        chunk.world_scale = 2.0f;

        net::Writer ls; // legacy 0.8.15 cellsync_host.cpp snapshot chunk
        ls.u16(0x0123u); ls.u8(0); ls.u8(2); ls.u8(1);
        ls.raw(lc.data.data(), lc.data.size());
        ls.f32(2.0f);
        golden("cell MSG_CELL_STATE", chunk,
               "2301 00 02 01 "
               "07000000 44332211 04030201 08070605 0c0b0a09 ff 0000c03f "
               "0000803f 000020c0 00007040 0000003f 000000bf "
               "00000000 00000000 00000000 0000803f 50 15 "
               "00000040",
               &ls);
        c::StateChunk no_scale = chunk;
        no_scale.has_scale = false;
        no_scale.world_scale = 0.f;
        auto ns_rx = accepts<c::StateChunk>("cell MSG_CELL_STATE legacy no scale", enc(no_scale));
        CHECK(!ns_rx.has_scale && ns_rx.cells.size() == 1 && ns_rx.cells[0].level == -1, "legacy StateChunk");
        rejects<c::StateChunk>("cell MSG_CELL_STATE truncated cell", cut(enc(no_scale), 1));
    }

    // MSG_CELL_HIT (34): legacy 6 B and BUG-1685 7 B with attacker
    {
        c::Hit h1{42u, 15u, 2u, false, 0u};
        net::Writer l1;
        l1.u32(42u); l1.u8(15u); l1.u8(2u);
        golden("cell MSG_CELL_HIT legacy", h1, "2a000000 0f 02", &l1);
        c::Hit h2{c::kHostHitSentinel, 20u, 1u, true, 3u};
        net::Writer l2;
        l2.u32(0xFFFFFFFFu); l2.u8(20u); l2.u8(1u); l2.u8(3u);
        golden("cell MSG_CELL_HIT attacker", h2, "ffffffff 14 01 03", &l2);
        rejects<c::Hit>("cell MSG_CELL_HIT cut", cut(enc(h1), 1));
    }

    // MSG_CELL_EAT (35): 4 B legacy, 11 B detail, 15 B with meal
    {
        c::Eat e0{9u, false, 0, 0, false, false, 0};
        net::Writer l0;
        l0.u32(9u);
        golden("cell MSG_CELL_EAT idx only", e0, "09000000", &l0);

        c::Eat e1{9u, true, 2u, 1u, 15, true, false, 0};
        net::Writer l1;
        l1.u32(9u); l1.u8(2u); l1.u8(1u); l1.u32(15u); l1.u8(1u);
        golden("cell MSG_CELL_EAT detail", e1, "09000000 02 01 0f000000 01", &l1);

        c::Eat e2 = e1;
        e2.has_meal = true;
        e2.meal = 0x00000044u;
        net::Writer l2 = l1;
        l2.u32(0x44u);
        golden("cell MSG_CELL_EAT meal", e2, "09000000 02 01 0f000000 01 44000000", &l2);
        rejects<c::Eat>("cell MSG_CELL_EAT cut", cut(enc(e0), 1));
    }

    // MSG_CELL_FOOD (36): host (21 B full + shorter legacy forms) and guest (5/9/13 B)
    {
        c::FoodHost fh;
        fh.food = 120; fh.plant = 30;
        fh.has_ack = true; fh.ack = 0x10203040u;
        fh.has_pace = true; fh.pace = 2;
        fh.has_extra = true; fh.extra_plant = 10; fh.extra_meat = 5;
        net::Writer lfh;
        lfh.u32(120u); lfh.u32(30u); lfh.u32(0x10203040u); lfh.u8(2u); lfh.u32(10u); lfh.u32(5u);
        golden("cell MSG_CELL_FOOD host", fh, "78000000 1e000000 40302010 02 0a000000 05000000", &lfh);
        auto fh_bare = accepts<c::FoodHost>("cell MSG_CELL_FOOD host bare 8 B", cut(enc(fh), 13));
        CHECK(fh_bare.food == 120 && fh_bare.plant == 30 && !fh_bare.has_ack, "bare FoodHost");
        rejects<c::FoodHost>("cell MSG_CELL_FOOD host cut", cut(enc(fh), 14));

        c::FoodGuest fg;
        fg.amount = -15; fg.plant = false;
        fg.has_meal = true; fg.meal = 77u;
        fg.has_spent = true; fg.spent = 25;
        net::Writer lfg;
        lfg.u32((uint32_t)-15); lfg.u8(0u); lfg.u32(77u); lfg.u32(25u);
        golden("cell MSG_CELL_FOOD guest", fg, "f1ffffff 00 4d000000 19000000", &lfg);
        auto fg_bare = accepts<c::FoodGuest>("cell MSG_CELL_FOOD guest bare 5 B", cut(enc(fg), 8));
        CHECK(fg_bare.amount == -15 && !fg_bare.plant && !fg_bare.has_meal, "bare FoodGuest");
        rejects<c::FoodGuest>("cell MSG_CELL_FOOD guest cut", cut(enc(fg), 9));
    }

    // MSG_CELL_KO (44) & MSG_CELL_BITTEN (49)
    {
        c::Ko ko{2u, 1u, 150u, 80u};
        net::Writer lko;
        lko.u8(2u); lko.u8(1u); lko.u8(150u); lko.u8(80u);
        golden("cell MSG_CELL_KO", ko, "02 01 96 50", &lko);
        rejects<c::Ko>("cell MSG_CELL_KO cut", cut(enc(ko), 1));

        c::Bitten bit{0x0000002Au};
        net::Writer lb;
        lb.u32(42u);
        golden("cell MSG_CELL_BITTEN", bit, "2a000000", &lb);
        rejects<c::Bitten>("cell MSG_CELL_BITTEN cut", cut(enc(bit), 1));
    }

    // MSG_CELL_MATE (72): kinds 0, 1, 2, 3
    {
        c::MatePose mp;
        mp.inst = 0xAABBCCDDu;
        mp.model_key = {{1u, 2u, 3u}};
        mp.level = 4;
        mp.size = 1.25f;
        mp.pos = {1.0f, 2.0f, -1.5f};
        mp.vel[0] = 0.25f; mp.vel[1] = -0.5f;
        mp.rot = {0.f, 0.f, 0.f, 1.f};
        mp.scale = 1.5f;
        net::Writer lmp;
        lmp.u8(0); lmp.u32(0xAABBCCDDu); lmp.u32(1u); lmp.u32(2u); lmp.u32(3u); lmp.u8(4);
        lmp.f32(1.25f); lmp.f32(1.0f); lmp.f32(2.0f); lmp.f32(-1.5f);
        lmp.f32(0.25f); lmp.f32(-0.5f);
        lmp.f32(0.f); lmp.f32(0.f); lmp.f32(0.f); lmp.f32(1.f);
        lmp.f32(1.5f);
        golden("cell MSG_CELL_MATE pose", mp,
               "00 ddccbbaa 01000000 02000000 03000000 04 0000a03f "
               "0000803f 00000040 0000c0bf 0000803e 000000bf "
               "00000000 00000000 00000000 0000803f 0000c03f",
               &lmp);
        c::MatePose bad = mp;
        bad.size = 0.f;
        rejects<c::MatePose>("cell MatePose size<=0", enc(bad));
        bad = mp; bad.pos.x = NAN;
        rejects<c::MatePose>("cell MatePose NaN pos", enc(bad));

        net::Writer lmg;
        lmg.u8(1);
        golden("cell MSG_CELL_MATE gone", c::MateGone{}, "01", &lmg);

        c::MateCallWave cw{2u};
        net::Writer lcw;
        lcw.u8(2); lcw.u8(2);
        golden("cell MSG_CELL_MATE call wave", cw, "02 02", &lcw);

        c::MateInteract mi{1u, 11u, 0x10u, 0x20u, {1.0f, 2.0f, 0.5f}, {0.f, 1.f, 0.f}, 1.5f};
        net::Writer lmi;
        lmi.u8(3); lmi.u8(1); lmi.u32(11u); lmi.u32(0x10u); lmi.u32(0x20u);
        lmi.f32(1.0f); lmi.f32(2.0f); lmi.f32(0.5f);
        lmi.f32(0.f); lmi.f32(1.f); lmi.f32(0.f);
        lmi.f32(1.5f);
        golden("cell MSG_CELL_MATE interact", mi,
               "03 01 0b000000 10000000 20000000 0000803f 00000040 0000003f 00000000 0000803f 00000000 0000c03f",
               &lmi);
    }
}

// Civ family (BUG-2228): MSG_CIV_STATE (37), CIV_CMD (38), CIV_BUILD (39),
// ROLE (46), CIV_ALARM (47), CIV_WALLET (74).
static void test_civ()
{
    namespace v = wire::civ;
    // MSG_CIV_WALLET (74): kinds 1..5
    {
        net::Writer lask; lask.u8(1);
        golden("civ WALLET ask", v::WalletOp{v::K_WALLET_ASK, 0, 0.0}, "01", &lask);

        v::WalletOp wset{v::K_WALLET_SET, 42u, 1250.5};
        net::Writer lset; lset.u8(2); lset.u32(42u); lset.f64(1250.5);
        golden("civ WALLET set", wset, "02 2a000000 00000000008a9340", &lset);

        v::WalletOp wadd{v::K_WALLET_ADD, 43u, -300.25};
        net::Writer ladd; ladd.u8(3); ladd.u32(43u); ladd.f64(-300.25);
        golden("civ WALLET add", wadd, "03 2b000000 0000000000c472c0", &ladd);

        v::WalletOp wrep{v::K_WALLET_REPORT, 44u, 2500.0};
        net::Writer lrep; lrep.u8(4); lrep.u32(44u); lrep.f64(2500.0);
        golden("civ WALLET report", wrep, "04 2c000000 000000000088a340", &lrep);
        rejects<v::WalletOp>("civ WALLET bad kind 6", {6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});

        v::WalletTransfer wt{2u, 500.0};
        net::Writer lwt; lwt.u8(5); lwt.u8(2u); lwt.f64(500.0);
        golden("civ WALLET transfer", wt, "05 02 0000000000407f40", &lwt);
    }

    // MSG_ROLE (46) & MSG_CIV_ALARM (47)
    {
        v::Role r0{2u, false, 0u};
        net::Writer lr0; lr0.u8(2u);
        golden("civ MSG_ROLE legacy", r0, "02", &lr0);

        v::Role r1{3u, true, 0x0102u};
        net::Writer lr1; lr1.u8(3u); lr1.u16(0x0102u);
        golden("civ MSG_ROLE seq", r1, "03 0201", &lr1);
        rejects<v::Role>("civ MSG_ROLE role=4", {4u});

        v::Alarm al{1u, 2u, 3u};
        net::Writer lal; lal.u8(1u); lal.u8(2u); lal.u8(3u);
        golden("civ MSG_CIV_ALARM", al, "01 02 03", &lal);
    }

    // MSG_CIV_BUILD (39): Build & RoadList
    {
        v::Build b{2u, 0x01020304u, {1.0f, -2.5f, 3.75f}};
        net::Writer lb;
        lb.u8(2u); lb.u32(0x01020304u); lb.f32(1.0f); lb.f32(-2.5f); lb.f32(3.75f);
        golden("civ MSG_CIV_BUILD", b, "02 04030201 0000803f 000020c0 00007040", &lb);

        v::RoadList rl{{{0, 1, 2}, {1, 3, 1}}};
        net::Writer lrl;
        lrl.u8(0xFEu); lrl.u8(2u); lrl.u8(0); lrl.u8(1); lrl.u8(2); lrl.u8(1); lrl.u8(3); lrl.u8(1);
        golden("civ MSG_CIV_BUILD roads", rl, "fe 02 00 01 02 01 03 01", &lrl);
        rejects<v::Build>("civ Build rejects 0xFE", enc(rl));
    }

    // MSG_CIV_CMD (38): every command kind
    {
        v::CmdOrder ord{5u, 10, 1, {2u, 7u, 0xAABBCCDDu, {1.0f, 0.5f, -0.5f}}};
        net::Writer lo;
        lo.u8(0); lo.u16(5u); lo.u32(10u); lo.u32(1u);
        lo.u8(2u); lo.u16(7u); lo.u32(0xAABBCCDDu); lo.f32(1.0f); lo.f32(0.5f); lo.f32(-0.5f);
        golden("civ CMD order", ord, "00 0500 0a000000 01000000 02 0700 ddccbbaa 0000803f 0000003f 000000bf", &lo);

        v::CmdMove mv{6u, {2.0f, 0.0f, 1.5f}, 3};
        net::Writer lmv; lmv.u8(1); lmv.u16(6u); lmv.f32(2.0f); lmv.f32(0.0f); lmv.f32(1.5f); lmv.u32(3u);
        golden("civ CMD move", mv, "01 0600 00000040 00000000 0000c03f 03000000", &lmv);

        v::CmdBuy buy{1u, 2u};
        net::Writer lby; lby.u8(2); lby.u8(1u); lby.u8(2u);
        golden("civ CMD buy", buy, "02 01 02", &lby);

        v::CmdBuild cb{1u, 0x11223344u, {1.0f, 2.0f, 0.5f}, true, 1000.0f};
        net::Writer lcb;
        lcb.u8(3); lcb.u8(1u); lcb.u32(0x11223344u); lcb.f32(1.0f); lcb.f32(2.0f); lcb.f32(0.5f); lcb.f32(1000.0f);
        golden("civ CMD build paid", cb, "03 01 44332211 0000803f 00000040 0000003f 00007a44", &lcb);

        v::CmdGive gv{0u, 2u, {11u, 12u}};
        net::Writer lgv; lgv.u8(4); lgv.u8(0u); lgv.u8(2u); lgv.u8(2u); lgv.u16(11u); lgv.u16(12u);
        golden("civ CMD give", gv, "04 00 02 02 0b00 0c00", &lgv);

        v::CmdSuper sup{2, {1.0f, 2.0f, 3.75f}};
        net::Writer lsup; lsup.u8(5); lsup.u32(2u); lsup.f32(1.0f); lsup.f32(2.0f); lsup.f32(3.75f);
        golden("civ CMD super", sup, "05 02000000 0000803f 00000040 00007040", &lsup);

        v::CmdSpaceBuild sb{0x02000042u, 0x55667788u, {1.0f, 0.f, 0.f}, {0.f, 2.0f, 0.f}};
        net::Writer lsb;
        lsb.u8(5); lsb.u32(0x02000042u); lsb.u32(0x55667788u);
        lsb.f32(1.0f); lsb.f32(0.f); lsb.f32(0.f); lsb.f32(0.f); lsb.f32(2.0f); lsb.f32(0.f);
        golden("civ CMD space build", sb,
               "05 42000002 88776655 0000803f 00000000 00000000 00000000 00000040 00000000", &lsb);

        v::CmdBuyCity bc{3u, 1500.0f};
        net::Writer lbc; lbc.u8(6); lbc.u8(3u); lbc.f32(1500.0f);
        golden("civ CMD buy city", bc, "06 03 0080bb44", &lbc);

        v::CmdCapture cap{3u, 1u};
        net::Writer lcap; lcap.u8(7); lcap.u8(3u); lcap.u8(1u);
        golden("civ CMD capture", cap, "07 03 01", &lcap);

        v::CmdSpecialtyAsk sa{2u, 1};
        net::Writer lsa; lsa.u8(8); lsa.u8(2u); lsa.u32(1u);
        golden("civ CMD specialty ask", sa, "08 02 01000000", &lsa);
        rejects<v::CmdSpecialtyAsk>("civ specialty ask type=3", {8, 2, 3, 0, 0, 0});

        v::CmdSpecialtyAnswer sans{2u, true, 1};
        net::Writer lsans; lsans.u8(8); lsans.u8(2u); lsans.u8(1u); lsans.u32(1u);
        golden("civ CMD specialty answer", sans, "08 02 01 01000000", &lsans);

        v::CmdSellVehicle sv{17u};
        net::Writer lsv; lsv.u8(21); lsv.u16(17u);
        golden("civ CMD sell vehicle", sv, "15 1100", &lsv);

        v::CmdVehicleStance vst{17u, 2u};
        net::Writer lvst; lvst.u8(22); lvst.u16(17u); lvst.u8(2u);
        golden("civ CMD vehicle stance", vst, "16 1100 02", &lvst);

        v::AnthemBlob ant;
        ant.drums = 1u; ant.bass = 2u;
        ant.pitches = {60}; ant.durs = {0.5f};
        ant.insts = {7}; ant.extra = {9u};
        v::CmdNameAnthemCiv nac{1u, 7u, "Cap", "Emp", ant};
        net::Writer lnac;
        lnac.u8(24); lnac.u8(0); lnac.u8(1u); lnac.u8(7u);
        lnac.str8("Cap"); lnac.str8("Emp");
        lnac.u32(1u); lnac.u32(2u); lnac.u8(1); lnac.u32(60u); lnac.f32(0.5f);
        lnac.u8(1); lnac.u32(7u); lnac.u8(1); lnac.u32(9u);
        golden("civ CMD name anthem civ", nac,
               "18 00 01 07 03 436170 03 456d70 01000000 02000000 01 3c000000 0000003f 01 07000000 01 09000000",
               &lnac);

        v::CmdNameAnthemSpaceColony nasc{0x02000042u, {1.0f, 0.0f, 0.0f}, "Col"};
        net::Writer lnasc;
        lnasc.u8(24); lnasc.u8(1); lnasc.u32(0x02000042u); lnasc.f32(1.0f); lnasc.f32(0.0f); lnasc.f32(0.0f); lnasc.str8("Col");
        golden("civ CMD name space colony", nasc, "18 01 42000002 0000803f 00000000 00000000 03 436f6c", &lnasc);

        v::CmdNameAnthemSpaceEmpire nase{"Star"};
        net::Writer lnase;
        lnase.u8(24); lnase.u8(2); lnase.str8("Star");
        golden("civ CMD name space empire", nase, "18 02 04 53746172", &lnase);

        v::CmdCommSurrender sur{0x00112233u};
        net::Writer lsur; lsur.u8(25); lsur.u32(0x00112233u);
        golden("civ CMD comm surrender", sur, "19 33221100", &lsur);
    }

    // MSG_CIV_STATE (37): main snapshot chunk + all 13 auxiliary chunks (0xFE..0xF1)
    {
        v::StateChunk st;
        st.hdr = {9u, 0u, 1u};
        st.total_cities = 1;
        st.city_start = 0;
        st.cities = {{{1.0f, 0.0f, 0.0f}, 0x10u, 0u, 0.5f, 0x20u}};
        st.nodes = {{{0.0f, 2.0f, 0.0f}, 0x10u}};
        st.bld_city = 0;
        st.buildings = {{0xAAu, {1.0f, 0.5f, 0.0f}, false}};
        st.vehicles = {{3u, 0u, 0x10u, 1u, 0u, {2.0f, 0.0f, 0.0f}, {0.f, 0.f, 0.f, 1.f}, 50.0f}};
        st.has_time = true; st.time_ms = 1000u;
        st.has_tops = true; st.top_speeds = {12.5f};
        net::Writer lst;
        lst.u16(9u); lst.u8(0u); lst.u8(1u);
        lst.u8(1u); lst.u8(0u); lst.u8(1u);
        lst.f32(1.0f); lst.f32(0.0f); lst.f32(0.0f); lst.u32(0x10u); lst.u8(0u); lst.f32(0.5f); lst.u32(0x20u);
        lst.u8(1u); lst.f32(0.0f); lst.f32(2.0f); lst.f32(0.0f); lst.u32(0x10u);
        lst.u8(0u); lst.u8(1u); lst.u32(0xAAu); lst.f32(1.0f); lst.f32(0.5f); lst.f32(0.0f); lst.u8(0u);
        lst.u8(1u); lst.u16(3u); lst.u8(0u); lst.u32(0x10u); lst.u8(1u); lst.u8(0u);
        lst.f32(2.0f); lst.f32(0.0f); lst.f32(0.0f); lst.f32(0.f); lst.f32(0.f); lst.f32(0.f); lst.f32(1.f); lst.f32(50.0f);
        lst.u32(1000u); lst.f32(12.5f);
        golden("civ STATE snapshot", st,
               "0900 00 01 01 00 01 0000803f 00000000 00000000 10000000 00 0000003f 20000000 "
               "01 00000000 00000040 00000000 10000000 "
               "00 01 aa000000 0000803f 0000003f 00000000 00 "
               "01 0300 00 10000000 01 00 00000040 00000000 00000000 00000000 00000000 00000000 0000803f 00004842 "
               "e8030000 00004841",
               &lst);

        v::ShotChunk sh;
        sh.counted = true;
        sh.rows = {{1u, 5u, {1.0f, 0.f, 0.f}, {0.f, 1.0f, 0.f}, 2u, 7u, 0x33u, {2.0f, 0.f, 0.f}, 4u, true}};
        net::Writer lsh;
        lsh.u16(0); lsh.u8(0xFCu); lsh.u8(0); lsh.u8(1u);
        lsh.u8(1u); lsh.u16(5u); lsh.f32(1.0f); lsh.f32(0.f); lsh.f32(0.f);
        lsh.f32(0.f); lsh.f32(1.0f); lsh.f32(0.f);
        lsh.u8(2u); lsh.u16(7u); lsh.u32(0x33u); lsh.f32(2.0f); lsh.f32(0.f); lsh.f32(0.f);
        lsh.u8(4u); lsh.u8(1u);
        golden("civ STATE 0xFC shot", sh,
               "0000 fc 00 01 01 0500 0000803f 00000000 00000000 00000000 0000803f 00000000 "
               "02 0700 33000000 00000040 00000000 00000000 04 01",
               &lsh);

        v::BuildingHpChunk bhp;
        bhp.city_idx = 2u;
        bhp.rows = {{0x44u, {1.0f, 0.f, 0.f}, 75.5f}};
        bhp.has_rots = true;
        bhp.rots = {{0, 0, 0, 32767}};
        net::Writer lbhp;
        lbhp.u16(0); lbhp.u8(0xFDu); lbhp.u8(0); lbhp.u8(2u); lbhp.u8(1u);
        lbhp.u32(0x44u); lbhp.f32(1.0f); lbhp.f32(0.f); lbhp.f32(0.f); lbhp.f32(75.5f);
        lbhp.u32(v::kHpRotMagic); lbhp.u16(0); lbhp.u16(0); lbhp.u16(0); lbhp.u16(32767u);
        golden("civ STATE 0xFD hp+rot", bhp,
               "0000 fd 00 02 01 44000000 0000803f 00000000 00000000 00009742 524f5431 0000 0000 0000 ff7f",
               &lbhp);

        v::TurretChunk tur;
        tur.city_idx = 1u;
        tur.positions = {{1.0f, 0.f, 0.f}};
        tur.has_hp = true;
        tur.hp = {100.0f};
        tur.ruined = {0u};
        net::Writer ltur;
        ltur.u16(0); ltur.u8(0xFBu); ltur.u8(0); ltur.u8(1u); ltur.u8(1u);
        ltur.f32(1.0f); ltur.f32(0.f); ltur.f32(0.f); ltur.u8(1u); ltur.f32(100.0f); ltur.u8(0u);
        golden("civ STATE 0xFB turret", tur, "0000 fb 00 01 01 0000803f 00000000 00000000 01 0000c842 00", &ltur);

        v::TribeChunk trb{{{1.0f, 2.0f, 0.f}}};
        net::Writer ltrb; ltrb.u16(0); ltrb.u8(0xFAu); ltrb.u8(0); ltrb.u8(1u); ltrb.f32(1.0f); ltrb.f32(2.0f); ltrb.f32(0.f);
        golden("civ STATE 0xFA tribe", trb, "0000 fa 00 01 0000803f 00000040 00000000", &ltrb);

        v::InfluenceChunk inf;
        inf.rows = {{0u, 0x10u, {{0x10u, 5}}, 0.5f, 0x20u, {{0x20u, 1000.0f}}}};
        net::Writer linf;
        linf.u16(0); linf.u8(0xF9u); linf.u8(0); linf.u8(1u);
        linf.u8(0u); linf.u32(0x10u); linf.u8(1u); linf.u32(0x10u); linf.u32(5u);
        linf.f32(0.5f); linf.u32(0x20u); linf.u8(1u); linf.u32(0x20u); linf.f32(1000.0f);
        golden("civ STATE 0xF9 influence", inf,
               "0000 f9 00 01 00 10000000 01 10000000 05000000 0000003f 20000000 01 20000000 00007a44", &linf);

        v::VehKinChunk kin;
        kin.seq = 12u; kin.time_ms = 500u;
        kin.rows = {{3u, {1.0f, 0.f, 0.f}, {0.f, 0.f, 0.f, 1.f}, {0.5f, 0.f, 0.f}, 10.0f}};
        net::Writer lkin;
        lkin.u16(12u); lkin.u8(0xF8u); lkin.u8(0); lkin.u32(500u); lkin.u8(1u);
        lkin.u16(3u); lkin.f32(1.0f); lkin.f32(0.f); lkin.f32(0.f);
        lkin.f32(0.f); lkin.f32(0.f); lkin.f32(0.f); lkin.f32(1.f);
        lkin.f32(0.5f); lkin.f32(0.f); lkin.f32(0.f); lkin.f32(10.0f);
        golden("civ STATE 0xF8 veh kin", kin,
               "0c00 f8 00 f4010000 01 0300 0000803f 00000000 00000000 "
               "00000000 00000000 00000000 0000803f 0000003f 00000000 00000000 00002041", &lkin);

        v::SwFxChunk sw{1u, 3u, {1.0f, 0.5f, 0.f}};
        net::Writer lsw; lsw.u16(0); lsw.u8(0xF7u); lsw.u8(0); lsw.u8(1u); lsw.u8(3u); lsw.f32(1.0f); lsw.f32(0.5f); lsw.f32(0.f);
        golden("civ STATE 0xF7 sw fx", sw, "0000 f7 00 01 03 0000803f 0000003f 00000000", &lsw);

        v::OrnamentChunk orn{2u, 0x55u, {{0x66u, {1.0f, 0.f, 0.f}}}};
        net::Writer lorn;
        lorn.u16(0); lorn.u8(0xF6u); lorn.u8(0); lorn.u8(2u); lorn.u32(0x55u); lorn.u8(1u);
        lorn.u32(0x66u); lorn.f32(1.0f); lorn.f32(0.f); lorn.f32(0.f);
        golden("civ STATE 0xF6 ornament", orn, "0000 f6 00 02 55000000 01 66000000 0000803f 00000000 00000000", &lorn);

        v::NameAnthemChunk na{0u, 0x10u, "A", "B", false, {}};
        net::Writer lna;
        lna.u16(0); lna.u8(0xF5u); lna.u8(0); lna.u8(0u); lna.u32(0x10u); lna.str8("A"); lna.str8("B"); lna.u8(0u);
        golden("civ STATE 0xF5 name anthem", na, "0000 f5 00 00 10000000 01 41 01 42 00", &lna);

        v::SpecialtyChunk sp{{0u, 1u, 2u}};
        net::Writer lsp; lsp.u16(0); lsp.u8(0xF4u); lsp.u8(0); lsp.u8(3u); lsp.u8(0u); lsp.u8(1u); lsp.u8(2u);
        golden("civ STATE 0xF4 specialty", sp, "0000 f4 00 03 00 01 02", &lsp);

        v::NodeCaptureRow ncr;
        ncr.node_idx = 1u; ncr.pos = {1.0f, 0.f, 0.f};
        ncr.claiming_active = 1u; ncr.claiming_pol = 0x10u; ncr.claiming_veh_id = 7u; ncr.elapsed_ms = 2500u;
        ncr.hostile_pol[0] = 0x20u; ncr.hostile_prog[0] = 0.5f;
        v::NodeCaptureChunk ncc{{ncr}};
        net::Writer lncc;
        lncc.u16(0); lncc.u8(0xF3u); lncc.u8(0); lncc.u8(1u);
        lncc.u8(1u); lncc.f32(1.0f); lncc.f32(0.f); lncc.f32(0.f);
        lncc.u8(1u); lncc.u32(0x10u); lncc.u16(7u); lncc.u16(2500u);
        lncc.u32(0x20u); lncc.f32(0.5f);
        lncc.u32(0xFFFFFFFFu); lncc.f32(0.f);
        lncc.u32(0xFFFFFFFFu); lncc.f32(0.f);
        golden("civ STATE 0xF3 node capture", ncc,
               "0000 f3 00 01 01 0000803f 00000000 00000000 01 10000000 0700 c409 "
               "20000000 0000003f ffffffff 00000000 ffffffff 00000000", &lncc);

        v::VehRosterChunk vrc{{{3u, 0x05u}, {4u, 0x82u}}};
        net::Writer lvrc; lvrc.u16(0); lvrc.u8(0xF2u); lvrc.u8(0); lvrc.u8(2u); lvrc.u16(3u); lvrc.u8(0x05u); lvrc.u16(4u); lvrc.u8(0x82u);
        golden("civ STATE 0xF2 veh roster", vrc, "0000 f2 00 02 0300 05 0400 82", &lvrc);

        v::TradeCashVfxChunk tcv{{1.0f, 2.0f, 0.f}, 0x10u, 0x20u};
        net::Writer ltcv; ltcv.u16(0); ltcv.u8(0xF1u); ltcv.u8(0); ltcv.f32(1.0f); ltcv.f32(2.0f); ltcv.f32(0.f); ltcv.u32(0x10u); ltcv.u32(0x20u);
        golden("civ STATE 0xF1 trade cash vfx", tcv, "0000 f1 00 0000803f 00000040 00000000 10000000 20000000", &ltcv);
    }
}

static void test_wsync_wire()
{
    // Legacy 0.8.15 WSTATE payload without trailer (exact legacy byte sequence).
    wsync::Entry e;
    e.key = 1u;
    e.v[0] = 20u;
    e.v[1] = 100u;
    wsync::Packet leg;
    leg.kind = 0;
    leg.mode = 0x1654C00u;
    leg.rows.push_back({6u, 2u, {e}});
    net::Writer lleg;
    lleg.u8(0);
    lleg.u32(0x1654C00u);
    lleg.u8(1);
    lleg.u8(6); lleg.u8(2); lleg.u8(1);
    lleg.u32(1u); lleg.u32(20u); lleg.u32(100u);
    golden("wsync WSTATE legacy", leg,
           "00 004c6501 01 06 02 01 01000000 14000000 64000000", &lleg);

    // Revisioned WSTATE payload with backward-compatible trailing (world_gen, rev) trailer (BUG-2230).
    wsync::Packet revp = leg;
    revp.has_rev = true;
    revp.world_gen = 2u;
    revp.rev = 7u;
    golden("wsync WSTATE rev trailer", revp,
           "00 004c6501 01 06 02 01 01000000 14000000 64000000 5357 01 01 02000000 07000000", nullptr);

    auto rb = enc(revp);
    // Truncated trailer and bad magic must be rejected.
    rejects<wsync::Packet>("wsync WSTATE trunc trailer", cut(rb, 1));
    rejects<wsync::Packet>("wsync WSTATE trunc header", cut(rb, 10));
    auto bad_magic = rb;
    bad_magic[lleg.size()] = 0x00;
    rejects<wsync::Packet>("wsync WSTATE bad trailer magic", bad_magic);

    // Paged marker continuation packet with rev + marker page trailer (BUG-2231).
    wsync::Entry me;
    me.key = 13u;
    me.v[0] = 1u; me.v[1] = 2u; me.v[2] = 3u;
    me.v[3] = 4u; me.v[4] = 5u; me.v[5] = 6u;
    wsync::Packet mp;
    mp.kind = 0;
    mp.mode = 0x1654C02u;
    mp.rows.push_back({wsync::kRowMarkerPage, 6u, {me}});
    mp.has_rev = true;
    mp.world_gen = 1u;
    mp.rev = 3u;
    mp.has_marker_page = true;
    mp.marker_page = {5u, 1u, 2u};
    golden("wsync WSTATE marker page trailer", mp,
           "00 024c6501 01 14 06 01 "
           "0d000000 01000000 02000000 03000000 04000000 05000000 06000000 "
           "5357 01 03 01000000 03000000 05000000 0100 0200", nullptr);
    auto mpb = enc(mp);
    rejects<wsync::Packet>("wsync WSTATE marker page trunc", cut(mpb, 2));
    // Invalid page_index >= page_count must be rejected.
    auto bad_pg = mpb;
    bad_pg[bad_pg.size() - 4] = 2u; // page_index = 2, page_count = 2
    rejects<wsync::Packet>("wsync WSTATE marker page oob", bad_pg);
    auto zero_pg = mpb;
    zero_pg[zero_pg.size() - 2] = 0u; // page_count = 0
    rejects<wsync::Packet>("wsync WSTATE marker page count zero", zero_pg);
}

static void test_vote_wire()
{
    // Legacy 0.8.15 MSG_VOTE payload (active, left, text, editor, flags, round; no next_stage).
    coop_core::VoteMsg leg;
    leg.active = true;
    leg.left = 60;
    leg.text = "Go";
    leg.has_editor = true;
    leg.editor = 0u;
    leg.has_flags = true;
    leg.flags = 2u;
    leg.has_round = true;
    leg.round = 1u;
    leg.has_next_stage = false;
    net::Writer lleg;
    lleg.u8(1); lleg.u8(60); lleg.str8("Go"); lleg.u32(0); lleg.u8(2); lleg.u32(1);
    golden("vote MSG_VOTE legacy 0.8.15", leg,
           "01 3c 02 476f 00000000 02 01000000", &lleg);

    // Extended MSG_VOTE with optional trailing u8 next_stage (BUG-2157).
    coop_core::VoteMsg ext = leg;
    ext.flags = 10u; // kVoteAction | kVoteResetReady
    ext.round = 2u;
    ext.has_next_stage = true;
    ext.next_stage = (uint8_t)rivals::Stage::Creature;
    golden("vote MSG_VOTE next_stage", ext,
           "01 3c 02 476f 00000000 0a 02000000 01", nullptr);

    // Offer packet (stops after flags, no round or next_stage).
    coop_core::VoteMsg offer;
    offer.active = false;
    offer.left = 90;
    offer.text = "Ev";
    offer.has_editor = true;
    offer.editor = 0x12345678u;
    offer.has_flags = true;
    offer.flags = 1u;
    offer.has_round = false;
    offer.has_next_stage = false;
    golden("vote MSG_VOTE offer", offer,
           "00 5a 02 4576 78563412 01", nullptr);

    // Truncated required header rejected.
    rejects<coop_core::VoteMsg>("vote MSG_VOTE trunc", {1, 60, 5, 'A'});
}

int main()
{
    printf("wire golden bytes\n");
    test_space_core();
    test_space_contracts();
    test_space_diplomacy();
    test_space_finale();
    test_space_allies();
    test_space_planets();
    test_space_eco();
    test_space_ufo();
    test_shared_res();
    test_fields_wire();
    test_space_map();
    test_space_trade();
    test_space_badges();
    test_space_rivalry();
    test_tribe_anim();
    test_creature_social();
    test_tribe_cmd();
    test_cell();
    test_civ();
    test_wsync_wire();
    test_vote_wire();
    printf(g_fail ? "wire_tests: FAILED (%d)\n" : "wire_tests: %d message kinds, ALL OK\n", g_fail ? g_fail : g_golden);
    return g_fail ? 1 : 0;
}
